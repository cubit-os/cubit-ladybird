#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The dependency report of a build-deps.sh run, as tab-separated lines:
port, version, licence (SPDX, as its vcpkg port declares it), the size of
its installed static libraries, and how long vcpkg took to build it.

    deps-report.py INSTALLED_DIR TRIPLET BUILD_LOG

Ports of the host triplet (build tools: gperf, meson ...) are left out.
"""
import json
import re
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    installed, triplet, log = Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3])
    times = {}
    for match in re.finditer(r"Elapsed time to handle ([\w.-]+):([\w-]+): ([\d.]+ \w+)",
                             log.read_text(errors="replace") if log.exists() else ""):
        if match.group(2) == triplet:
            times[match.group(1)] = match.group(3)
    print("port\tversion\tlicence\tlibraries\tbuild time")
    total = 0
    for listing in sorted((installed / "vcpkg" / "info").glob(f"*_{triplet}.list")):
        name, version = listing.stem.split("_")[0], listing.stem.split("_")[1]
        spdx = installed / triplet / "share" / name / "vcpkg.spdx.json"
        licence = "?"
        if spdx.exists():
            packages = json.loads(spdx.read_text()).get("packages", [])
            if packages:
                licence = packages[0].get("licenseConcluded", "?")
        size = 0
        for line in listing.read_text().splitlines():
            path = installed / line
            if line.endswith(".a") and path.is_file():
                size += path.stat().st_size
        total += size
        print(f"{name}\t{version}\t{licence}\t{size / 1048576:.1f} MiB\t{times.get(name, '-')}")
    print(f"total\t\t\t{total / 1048576:.1f} MiB\t")
    return 0


if __name__ == "__main__":
    sys.exit(main())
