#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Configure-only placeholder packages for a CuBit Ladybird build.

Ladybird's configure (Meta/CMake/check_for_dependencies.cmake) requires the
whole browser's dependencies, even when only some targets are built. A
build of the JavaScript tools (phase a) links none of the packages below,
so instead of cross-building them for CuBit, this writes empty stand-ins:
config packages whose imported targets carry no headers and no libraries,
and pkg-config files with no flags. A target that did use one would fail to
compile or link (missing headers or symbols); nothing can silently link a
placeholder. A placeholder target linked into a program fails its link (no symbols).

    configure-stubs.py OUTPUT_DIR

Writes, for each package, both a find module,
OUTPUT_DIR/modules/Find<Package>.cmake (OUTPUT_DIR/modules goes first on
CMAKE_MODULE_PATH, ahead of CMake's own modules), and a config package,
OUTPUT_DIR/cmake/<Package>/<Package>Config.cmake (for CONFIG-mode finds; each
passed as <Package>_DIR); OUTPUT_DIR/cmake-args.txt lists those arguments.
And OUTPUT_DIR/pkgconfig/*.pc (for PKG_CONFIG_LIBDIR).
"""
import sys
from pathlib import Path

# Package -> the imported targets Ladybird's CMake files name.
CONFIG_PACKAGES = {
    "harfbuzz": ["harfbuzz::harfbuzz"],
    "JPEG": ["JPEG::JPEG"],
    "LIBAVIF": ["avif"],
    "PNG": ["PNG::PNG"],
    "WebP": ["WebP::webp", "WebP::webpdecoder", "WebP::webpdemux", "WebP::libwebpmux"],
    "Fontconfig": ["Fontconfig::Fontconfig"],
    "CURL": ["CURL::libcurl"],
    "LibXml2": ["LibXml2::LibXml2"],
    "OpenSSL": ["OpenSSL::SSL", "OpenSSL::Crypto"],
    "SDL3": ["SDL3::SDL3"],
    "SQLite3": ["SQLite::SQLite3", "SQLite3::SQLite3"],
    "unofficial-angle": ["unofficial::angle::libEGL", "unofficial::angle::libGLESv2"],
    "unofficial-skia": ["unofficial::skia::skia"],
}

PKGCONFIG_MODULES = [
    "libwoff2dec",
    "libavcodec-ladybird",
    "libavutil-ladybird",
    "libswresample-ladybird",
    "libpsl",
]

HEADER = "# Configure-only placeholder (cubit-ladybird scripts/configure-stubs.py): no headers, no libraries.\n"


def write(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    output = Path(sys.argv[1]).resolve()
    arguments = []
    for package, targets in CONFIG_PACKAGES.items():
        lines = [HEADER, f"set({package}_FOUND TRUE)\n"]
        for target in targets:
            lines.append(f"if (NOT TARGET {target})\n    add_library({target} INTERFACE IMPORTED)\nendif()\n")
        directory = output / "cmake" / package
        write(directory / f"{package}Config.cmake", "".join(lines))
        write(output / "modules" / f"Find{package}.cmake", "".join(lines))
        arguments.append(f"-D{package}_DIR={directory}")
    arguments.append(f"-DCMAKE_MODULE_PATH={output / 'modules'}")
    for module in PKGCONFIG_MODULES:
        write(output / "pkgconfig" / f"{module}.pc",
              HEADER + f"Name: {module}\nDescription: placeholder\nVersion: 0\n")
    write(output / "cmake-args.txt", "\n".join(arguments) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
