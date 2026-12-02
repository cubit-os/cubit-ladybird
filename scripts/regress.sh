#!/usr/bin/env bash
# The browser's regression suite, one command:
#   CUBIT_REPO=<CuBit checkout> CUBIT_SIGNING=<signing directory> \
#       regress.sh [--no-build] [--only TEST...]
# Run it in CuBit's Nix shell, on a host with KVM (Chungus), holding the
# CuBit checkout's build lock when that checkout is shared.
#
# 1. Build, incrementally: the dependencies (build-deps.sh), the JS tools
#    and test262 (stage.sh into $CUBIT_REPO/kernel/build/ladybird), the
#    browser's programs (stage-browser.sh into kernel/build/ladybird-net),
#    the app bundle (stage-bundle.sh into $LADYBIRD_WORK/bundle), the Linux
#    twin's network check, and CuBit's world.
# 2. Run every test below and compare each one's number with its recorded
#    baseline (scripts/regress-baselines.txt). A test passes when it ran,
#    reported success, and its number is at least the baseline; one above
#    it is reported, so the baseline can be raised (a ratchet).
# Every bug fix adds a case here (and a baseline line).
#
# The CuBit checkout is what the tests run on. Ladybird's js and test262
# need large reservations (MEM-007), so until that lands it is the
# `ladybird` branch with ladybird-mem-exp's kernel merged in (locally,
# never landed), plus the ladybird-net and ladybird-image branches.
#
# REGRESS_SITES (URLs) adds real sites by name to the network checks, on
# the twin and on CuBit (needs the internet). LADYBIRD_TEST262_REFERENCE
# (the same build's per-file Linux results, test262-reference.sh) makes
# test262 also compare result by result.
#
# Writes $LADYBIRD_WORK/regress/<time>/: one log per step and test, the
# serial logs, and summary.txt (the table it prints last).
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
port=$(cd "$here/.." && pwd)
repo=$(cd "${CUBIT_REPO:?CUBIT_REPO names the CuBit checkout}" && pwd)
export CUBIT_REPO=$repo
: "${CUBIT_SIGNING:?CUBIT_SIGNING names the signing directory}"
work=$(realpath -m "${LADYBIRD_WORK:-$port/build}")
export LADYBIRD_WORK=$work
build=1
only=()
while [ $# -gt 0 ]; do
    case $1 in
        --no-build) build=0; shift ;;
        --only) shift; while [ $# -gt 0 ] && [ "${1#--}" = "$1" ]; do only+=("$1"); shift; done ;;
        *) echo "usage: regress.sh [--no-build] [--only TEST...]" >&2; exit 2 ;;
    esac
done
out=$work/regress/$(date -u +%Y%m%dT%H%M%SZ)
mkdir -p "$out"
summary=$out/summary.txt
failed=0

note() { echo "regress: $*" | tee -a "$out/steps.txt"; }
step() {
    local name=$1; shift
    local started=$(date +%s)
    if "$@" > "$out/$name.log" 2>&1; then
        note "$name ok ($(( $(date +%s) - started )) s)"
    else
        note "$name FAILED ($(( $(date +%s) - started )) s): $out/$name.log"
        failed=1
        return 1
    fi
}

if [ $build = 1 ]; then
    # The libc and user runtime first: every staged program links them
    # statically (the stages would otherwise take a stale libc; see
    # build-environment.sh).
    step libc make -C "$repo/kernel" libc user_runtime || true
    step deps bash "$here/build-deps.sh" || true
    step stage-js bash "$here/stage.sh" "$repo/kernel/build/ladybird" || true
    step stage-browser bash "$here/stage-browser.sh" "$repo/kernel/build/ladybird-net" || true
    step stage-bundle bash "$here/stage-bundle.sh" "$work/bundle" || true
    step twin bash "$here/build-browser.sh" linux-musl ladybird-request-check || true
    step world make -C "$repo/kernel" world || true
fi

# The tests: name, how long a run may take, and how its number is read.
headless() {
    local test=$1 timeout=$2
    shift 2
    (cd "$repo" && env "$@" bash tests/headless/run.sh --test "$test" --accel kvm --timeout "$timeout" \
        --keep-logs --serial "$out/$test.serial")
}
sites_env=()
[ -n "${REGRESS_SITES:-}" ] && sites_env=(LADYBIRD_NET_SITES="$REGRESS_SITES")
declare -A status number
run_test() {
    local test=$1
    if [ ${#only[@]} -gt 0 ] && ! printf '%s\n' "${only[@]}" | grep -qx "$test"; then
        return
    fi
    case $test in
        ladybird-js)
            headless ladybird-js 180 > "$out/$test.log" 2>&1
            status[$test]=$?
            number[$test]=$(grep -ac 'ladybird-js-check: js unix.stdout: "ladybird-js: .* PASS"' "$out/$test.serial" 2>/dev/null) ;;
        ladybird-test262)
            headless ladybird-test262 1500 QEMU_MEMORY=2G \
                ${LADYBIRD_TEST262_REFERENCE:+LADYBIRD_TEST262_REFERENCE=$LADYBIRD_TEST262_REFERENCE} \
                > "$out/$test.log" 2>&1
            status[$test]=$?
            number[$test]=$(grep -ao 'ladybird-test262: tests [0-9]*, passed [0-9]*' "$out/$test.serial" 2>/dev/null |
                tail -1 | sed 's/.*passed //') ;;
        ladybird-net)
            headless ladybird-net 180 LADYBIRD_NET_STAGE="$repo/kernel/build/ladybird-net" "${sites_env[@]}" \
                > "$out/$test.log" 2>&1
            status[$test]=$?
            number[$test]=$(grep -ao 'request-check: https://10\.0\.2\.2:[^ ]* ok status=200' "$out/$test.serial" 2>/dev/null | sort -u | wc -l)
            if [ -n "${REGRESS_SITES:-}" ]; then
                status[$test-sites]=${status[$test]}
                number[$test-sites]=$(grep -ao 'request-check: [^ ]* ok status=200' "$out/$test.serial" 2>/dev/null |
                    grep -v '10\.0\.2\.2' | sort -u | wc -l)
            fi ;;
        hosted-net)
            # Linux-hosted (the twin), not CuBit.
            bash "$port/net/hosted-check.sh" ${REGRESS_SITES:-} > "$out/$test.log" 2>&1
            status[$test]=$?
            number[$test]=$(grep -c 'request-check: https://127\.0\.0\.1:[^ ]* ok status=200' "$out/$test.log")
            if [ -n "${REGRESS_SITES:-}" ]; then
                status[$test-sites]=${status[$test]}
                number[$test-sites]=$(grep 'ok status=200' "$out/$test.log" | grep -vc 'https://127\.0\.0\.1:')
            fi ;;
    esac
}
tests=(ladybird-js ladybird-test262 ladybird-net hosted-net)
for test in "${tests[@]}"; do
    run_test "$test"
done

# The table, in this shell (a pipeline's subshell would lose failed).
: > "$summary"
{
    printf '%-18s %-8s %10s %10s  %s\n' test result number baseline note
    while read -r test metric baseline _; do
        case $test in ''|'#'*) continue ;; esac
        [ -n "${status[$test]+set}" ] || continue
        value=${number[$test]:-0}
        result=PASS note=$metric
        if [ "${status[$test]}" != 0 ]; then
            result=FAIL note="$metric; exit ${status[$test]} ($out/$test.log)"
        elif [ "$value" -lt "$baseline" ]; then
            result=FAIL note="$metric below the baseline"
        elif [ "$value" -gt "$baseline" ]; then
            note="$metric above the baseline: raise it in scripts/regress-baselines.txt"
        fi
        [ $result = PASS ] || failed=1
        printf '%-18s %-8s %10s %10s  %s\n' "$test" "$result" "$value" "$baseline" "$note"
    done < "$here/regress-baselines.txt"
} > "$summary"
cat "$summary"
echo "regress: $([ $failed = 0 ] && echo PASS || echo FAIL); $out"
exit $failed
