#!/usr/bin/env bash
# The hosted (Linux) run of ladybird-request-check, the Linux/musl twin of
# the CuBit program (scripts/build-browser.sh linux-musl
# ladybird-request-check): a Linux-hosted demonstration of RequestServer's
# network path, not CuBit. Against an HTTPS fixture on 127.0.0.1 whose
# certificate (IP:127.0.0.1, from a throw-away test CA) is trusted only
# through --certificate:
#   1. without --certificate the fetch must fail verification;
#   2. with the pinned root bundle plus the test CA it must pass;
#   3. with SITES (space-separated URLs; needs the internet), real sites by
#      name through the system resolver.
#   LADYBIRD_WORK=... net/hosted-check.sh [SITES...]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
port=$(cd "$here/.." && pwd)
work=$(realpath -m "${LADYBIRD_WORK:-$port/build}")
check=$work/out/browser-linux-musl/ladybird-request-check
[ -x "$check" ] || { echo "hosted-check.sh: no $check (build-browser.sh linux-musl ladybird-request-check)" >&2; exit 1; }
pki=$work/net-hosted-pki
mkdir -p "$pki"
cd "$pki"
openssl ecparam -name prime256v1 -genkey -noout -out ca.key
openssl req -new -x509 -key ca.key -sha256 -days 2 -subj "/CN=hosted-check CA" \
    -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign" -out ca.pem 2>/dev/null
openssl ecparam -name prime256v1 -genkey -noout -out server.key
openssl req -new -key server.key -subj "/CN=127.0.0.1" -out server.csr
printf 'basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName=IP:127.0.0.1\n' > leaf.cnf
openssl x509 -req -in server.csr -CA ca.pem -CAkey ca.key -CAcreateserial -sha256 -days 1 \
    -extfile leaf.cnf -out server.pem 2>/dev/null
cat "$work/deps/files/"cacert-*.pem ca.pem > roots.pem
mkdir -p www
echo '<!DOCTYPE html><h1>Ladybird RequestServer hosted check</h1>' > www/index.html
port_number=18462
python3 -I - "$pki" "$port_number" <<'PY' &
import http.server, ssl, sys, functools
root, port = sys.argv[1], int(sys.argv[2])
handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=root + "/www")
server = http.server.ThreadingHTTPServer(("127.0.0.1", port), handler)
context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
context.load_cert_chain(root + "/server.pem", root + "/server.key")
server.socket = context.wrap_socket(server.socket, server_side=True)
server.serve_forever()
PY
server=$!
trap 'kill $server 2>/dev/null' EXIT
sleep 1
url=https://127.0.0.1:$port_number/index.html
status=0
echo "== 1. no roots given: must fail"
if output=$("$check" --expect "hosted check" "$url"); then
    echo "$output"; echo "hosted-check: FAIL (verified without the CA)"; status=1
elif echo "$output" | grep -q "request-check: $url FAIL curl: SSL peer certificate"; then
    echo "$output"; echo "hosted-check: refused as it must"
else
    echo "$output"; echo "hosted-check: FAIL (it failed, but not on the certificate)"; status=1
fi
echo "== 2. the pinned bundle plus the test CA: must pass"
"$check" --certificate "$pki/roots.pem" --expect "hosted check" "$url" || status=1
if [ $# -gt 0 ]; then
    echo "== 3. real sites by name"
    "$check" --certificate "$pki/roots.pem" "$@" || status=1
fi
echo "hosted-check: $([ $status = 0 ] && echo PASS || echo FAIL)"
exit $status
