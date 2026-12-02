#!/usr/bin/env bash
# WPT subsets, hosted, as the compatibility baseline the CuBit port's engine
# is measured against (WEB-006), Linux-hosted (not CuBit):
#   CUBIT_REPO=<CuBit checkout> LADYBIRD_UI_INSTALL=<upstream install> \
#       wpt-hosted.sh [SUBSET...]            (default: dom html css fetch url encoding)
#
# The browser is upstream's own Linux (glibc) build at the pinned Ladybird
# commit (LADYBIRD_UI_INSTALL, a `cmake --install` tree with bin/Ladybird and
# bin/WebDriver; its COMMIT file must name the pin), with Ladybird's
# sandbox on, as for every browser survey: never with --disable-sandbox.
# The twin's own engine joins only once the twin's helpers run under the
# sandbox, through a port-side, counted extension of its seccomp allowlist
# for musl's system calls; without one, musl's calls die of SIGSYS there.
#
# WPT runs in a container (WPT_IMAGE, default the port's Ladybird CI image,
# which the upstream install was built in), as root there: wptserve's host
# names go into the container's /etc/hosts, and fonts are installed, as
# Meta/WPT.sh does; nothing on the host changes. Qt runs offscreen there.
# WPT itself is pinned (UPSTREAM: wpt). Results go to
# $LADYBIRD_WORK/wpt/<time>/: wptreport JSON and a log per subset, and
# summary.tsv, the WEB-001 measure: tests fully passing (the test's status
# and every subtest PASS), and subtests passing.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
port=$(cd "$here/.." && pwd)
repo=$(cd "${CUBIT_REPO:?CUBIT_REPO names the CuBit checkout}" && pwd)
export CUBIT_REPO=$repo
install=$(cd "${LADYBIRD_UI_INSTALL:?LADYBIRD_UI_INSTALL names an upstream Linux install at the pinned commit}" && pwd)
image=${WPT_IMAGE:-cubit-ladybird-ci:2026.47.8}
processes=${WPT_PROCESSES:-16}
work=$(realpath -m "${LADYBIRD_WORK:-$port/build}")
subsets=("$@")
[ ${#subsets[@]} -gt 0 ] || subsets=(dom html css fetch url encoding)

ladybird_commit=$(awk '$1 == "ladybird" { print $2 }' "$port/UPSTREAM")
if [ "$(cat "$install/COMMIT" 2>/dev/null)" != "$ladybird_commit" ]; then
    echo "wpt-hosted.sh: $install is not an install of Ladybird $ladybird_commit (its COMMIT file)" >&2
    exit 1
fi
bash "$here/checkout.sh" wpt "$work/wpt-src"

out=$work/wpt/$(date -u +%Y%m%dT%H%M%SZ)
mkdir -p "$out"
printf '%s\n' "browser: $install (upstream Linux build, Ladybird $ladybird_commit), sandbox on" \
    "WPT: $(git -C "$work/wpt-src" rev-parse HEAD)" "subsets: ${subsets[*]}" > "$out/about.txt"
for subset in "${subsets[@]}"; do
    echo "wpt-hosted.sh: $subset"
    docker run --rm --shm-size=2g \
        -v "$work/wpt-src:/wpt" -v "$install:/ladybird:ro" -v "$out:/out" \
        -e WPT_SUBSET="$subset" -e WPT_PROCESSES="$processes" -e HOST_IDS="$(id -u):$(id -g)" \
        -e QT_QPA_PLATFORM=offscreen -e WPT_BROWSER_VERSION="1.0-${ladybird_commit:0:9}" \
        "$image" bash -c '
            set -uo pipefail
            cd /wpt
            ./wpt make-hosts-file >> /etc/hosts
            ./wpt run -f --processes="$WPT_PROCESSES" --install-fonts --browser-version="$WPT_BROWSER_VERSION" \
                --binary=/ladybird/bin/Ladybird --webdriver-binary=/ladybird/bin/WebDriver \
                --webdriver-arg=--headless --webdriver-arg=--force-cpu-painting \
                --webdriver-arg=--default-time-zone=UTC --webdriver-arg=--expose-experimental-interfaces \
                --webdriver-arg=--certificate=tools/certs/cacert.pem \
                --no-pause-after-test --no-restart-on-new-group --no-restart-on-unexpected \
                --no-fail-on-unexpected --test-types testharness reftest \
                --log-wptreport "/out/$WPT_SUBSET.json" --log-mach "/out/$WPT_SUBSET.log" \
                ladybird "$WPT_SUBSET"
            status=$?
            chown -R "$HOST_IDS" /out /wpt
            exit $status' > "$out/$subset.run.log" 2>&1 || echo "wpt-hosted.sh: $subset exited $?" >> "$out/about.txt"
done
status=0
python3 "$here/wpt-summary.py" "$out" "${subsets[@]}" --baselines "$here/wpt-baselines.txt" > "$out/summary.tsv" || status=1
cat "$out/summary.tsv"
echo "wpt-hosted.sh: $out"
exit $status
