#!/usr/bin/env python3
"""
Stage a symlink-shadowed Cargo workspace view of Ladybird's tree with CuBit's
Rust overlay files substituted in, leaving Ladybird's checkout 100% unmodified.

All relative paths (workspace Cargo.toml / Cargo.lock, path dependencies, and
#[path = "../../../../Libraries/..."] attributes) resolve identically to
upstream while Cargo builds the SHA-256-guarded CuBit replacements.
"""

import argparse
import os
import pathlib
import shutil


def ensure_symlink(link_path: pathlib.Path, target: pathlib.Path) -> None:
    target_str = str(target)
    if link_path.is_symlink():
        if os.readlink(link_path) == target_str:
            return
        link_path.unlink()
    elif link_path.exists():
        if link_path.is_dir():
            shutil.rmtree(link_path)
        else:
            link_path.unlink()
    os.symlink(target_str, link_path)


def sync_dir(
    upstream_root: pathlib.Path,
    out_root: pathlib.Path,
    rel_dir: pathlib.Path,
    materialized_dirs: set[pathlib.Path],
    replacements: dict[pathlib.Path, pathlib.Path],
) -> None:
    src_dir = upstream_root / rel_dir
    dst_dir = out_root / rel_dir

    if dst_dir.is_symlink():
        dst_dir.unlink()
    dst_dir.mkdir(parents=True, exist_ok=True)

    expected_names = set()
    for entry in sorted(src_dir.iterdir(), key=lambda p: p.name):
        if rel_dir == pathlib.Path(".") and entry.name == ".git":
            continue
        expected_names.add(entry.name)
        child_rel = entry.relative_to(upstream_root)
        dst_child = dst_dir / entry.name

        if child_rel in replacements:
            ensure_symlink(dst_child, replacements[child_rel])
        elif child_rel in materialized_dirs:
            sync_dir(upstream_root, out_root, child_rel, materialized_dirs, replacements)
        else:
            ensure_symlink(dst_child, entry)

    for existing in list(dst_dir.iterdir()):
        if existing.name not in expected_names:
            if existing.is_symlink() or not existing.is_dir():
                existing.unlink()
            else:
                shutil.rmtree(existing)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--upstream", required=True)
    parser.add_argument("--port", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--replace", action="append", default=[])
    args = parser.parse_args()

    upstream_root = pathlib.Path(args.upstream).resolve()
    port_root = pathlib.Path(args.port).resolve()
    out_root = pathlib.Path(args.out).resolve()

    replacements: dict[pathlib.Path, pathlib.Path] = {}
    materialized_dirs: set[pathlib.Path] = set()
    for spec in args.replace:
        upstream_rel_str, replacement_rel_str = spec.split("=", 1)
        upstream_rel = pathlib.Path(upstream_rel_str)
        replacement_abs = (port_root / replacement_rel_str).resolve()
        if not replacement_abs.exists():
            raise SystemExit(f"stage-rust-workspace: missing replacement {replacement_abs}")
        replacements[upstream_rel] = replacement_abs
        parent = upstream_rel.parent
        while parent != pathlib.Path("."):
            materialized_dirs.add(parent)
            parent = parent.parent

    sync_dir(upstream_root, out_root, pathlib.Path("."), materialized_dirs, replacements)


if __name__ == "__main__":
    main()
