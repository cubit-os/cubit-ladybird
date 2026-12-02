#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The WEB-001 measure of a wpt-hosted.sh run: per subset, the tests run,
the tests fully passing (the test's own status OK or PASS and every one of
its subtests PASS), and the subtests passing, from wptreport JSON.

    wpt-summary.py RUN_DIRECTORY SUBSET... [--baselines FILE]

With --baselines (scripts/wpt-baselines.txt), each subset's fully-passing
count is compared with its baseline, and the exit status is 1 when one falls
below it.
"""
import json
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__, file=sys.stderr)
        return 2
    arguments = sys.argv[2:]
    baselines = {}
    if "--baselines" in arguments:
        at = arguments.index("--baselines")
        for line in Path(arguments[at + 1]).read_text().splitlines():
            fields = line.split()
            if fields and not fields[0].startswith("#"):
                baselines[fields[0]] = int(fields[2])
        arguments = arguments[:at] + arguments[at + 2:]
    run = Path(sys.argv[1])
    below = []
    print("subset\ttests\tfully passing\t%\tsubtests\tsubtests passing\t%\tbaseline")
    totals = [0, 0, 0, 0]
    for subset in arguments:
        report = run / f"{subset}.json"
        if not report.exists() or report.stat().st_size == 0:
            print(f"{subset}\t-\t-\t-\t-\t-\t- (no report)")
            continue
        results = json.loads(report.read_text()).get("results", [])
        tests = len(results)
        full = 0
        subtests = passing = 0
        for result in results:
            subs = result.get("subtests", [])
            subtests += len(subs)
            passing += sum(1 for s in subs if s.get("status") == "PASS")
            if result.get("status") in ("OK", "PASS") and all(s.get("status") == "PASS" for s in subs):
                full += 1
        for index, value in enumerate((tests, full, subtests, passing)):
            totals[index] += value
        baseline = baselines.get(subset)
        verdict = "-" if baseline is None else (f"{baseline} PASS" if full >= baseline else f"{baseline} BELOW")
        if baseline is not None and full < baseline:
            below.append(subset)
        print(f"{subset}\t{tests}\t{full}\t{100 * full / max(tests, 1):.1f}\t{subtests}\t{passing}\t"
              f"{100 * passing / max(subtests, 1):.1f}\t{verdict}")
    tests, full, subtests, passing = totals
    print(f"total\t{tests}\t{full}\t{100 * full / max(tests, 1):.1f}\t{subtests}\t{passing}\t"
          f"{100 * passing / max(subtests, 1):.1f}")
    return 1 if below else 0


if __name__ == "__main__":
    sys.exit(main())
