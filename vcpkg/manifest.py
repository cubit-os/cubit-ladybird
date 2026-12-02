#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The vcpkg manifest of one CuBit Ladybird build: Ladybird's own vcpkg.json
cut down to the named ports, with its baseline, the same versions
(overrides) and features. Only what the targets being built link is built
for CuBit; configure-stubs.py stands in for the rest at configure time.

    manifest.py LADYBIRD_VCPKG_JSON OUTPUT_DIR PORT... [--system PORT...]
                [--drop-feature PORT:FEATURE...]

Ports after --system are ones Ladybird's own Linux build takes from the
host system instead of vcpkg (ncurses, which libedit needs): they come at
vcpkg's baseline version, since Ladybird pins none. Features after
--drop-feature are left out of a port's list (CuBit has no use for them
yet: curl's http3 needs UDP sockets, skia's and ffmpeg's vulkan a Vulkan
loader); a port Ladybird names twice for other platforms keeps its Linux
entry only.
"""
import json
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) < 4:
        print(__doc__, file=sys.stderr)
        return 2
    upstream = json.loads(Path(sys.argv[1]).read_text())
    groups = {"": [], "--system": [], "--drop-feature": []}
    group = ""
    for argument in sys.argv[3:]:
        if argument in groups:
            group = argument
        else:
            groups[group].append(argument)
    wanted = set(groups[""])
    system = groups["--system"]
    dropped = {}
    for entry in groups["--drop-feature"]:
        port, _, feature = entry.partition(":")
        dropped.setdefault(port, set()).add(feature)
    dependencies = []
    for dependency in upstream["dependencies"]:
        name = dependency if isinstance(dependency, str) else dependency["name"]
        if name not in wanted:
            continue
        if isinstance(dependency, dict):
            platform = dependency.get("platform", "")
            # Entries for other platforms only (osx, windows, android).
            if platform and "linux" not in platform and not platform.startswith("!"):
                continue
            dependency = {k: v for k, v in dependency.items() if k != "platform"}
            if name in dropped and "features" in dependency:
                dependency["features"] = [
                    f for f in dependency["features"]
                    if (f if isinstance(f, str) else f["name"]) not in dropped[name]]
        dependencies.append(dependency)
    found = {d if isinstance(d, str) else d["name"] for d in dependencies}
    missing = wanted - found
    if missing:
        print(f"manifest.py: not in Ladybird's vcpkg.json: {sorted(missing)}", file=sys.stderr)
        return 1
    manifest = {
        "name": "cubit-ladybird",
        "version-string": "0",
        "builtin-baseline": upstream["builtin-baseline"],
        "dependencies": dependencies + sorted(system),
        # All of Ladybird's version pins: they hold for the ports these
        # depend on too (harfbuzz 10.2.0 and freetype 2.13.3 under skia,
        # dav1d, nghttp2); a pin outside the graph is ignored.
        "overrides": upstream.get("overrides", []),
    }
    output = Path(sys.argv[2])
    output.mkdir(parents=True, exist_ok=True)
    text = json.dumps(manifest, indent=2) + "\n"
    target = output / "vcpkg.json"
    if not target.exists() or target.read_text() != text:
        target.write_text(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
