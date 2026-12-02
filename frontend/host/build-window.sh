#!/usr/bin/env bash
# The hosted browser window (frontend/host), after build-frontend.sh built
# the core: build-window.sh CUBIT OUT. CUBIT is a CuBit checkout (its
# toolkit, the runtime units the toolkit names, and the hosted font
# library userspace/rust/build/font-host, made by `make -C userspace/rust
# fonts-host`); OUT is build-frontend.sh's output directory.
#
# Copyright (C) 2026 Jon Andrew
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
cubit=${1:?usage: build-window.sh CUBIT OUT}
out=${2:?usage: build-window.sh CUBIT OUT}
fonts=$cubit/userspace/rust/build/font-host/libcubit_fonts.a
[ -f "$fonts" ] || { echo "build-window.sh: no $fonts (make -C userspace/rust fonts-host)" >&2; exit 1; }
# The runtime units the toolkit names: read-only copies, as the hosted
# Files and Text builds take them (never rebuilt there).
mkdir -p "$out/source"
for unit in cubit.ads cubit-filesystems.ads cubit-filesystems.adb cubit-directory_paths.ads \
            cubit-directory_paths.adb cubit-memory_grants.ads cubit-memory_grants.adb \
            cubit-messages.ads cubit-messages.adb cubit-process_ids.ads cubit-process_ids.adb \
            cubit-grant_references.ads cubit-kernel_abi.ads cubit-filesystem_queues.ads \
            cubit-submission_queues.ads cubit-submission_queues.adb cubit-slot_rings.ads \
            cubit-slot_rings.adb cubit-channel_rings.ads cubit-channel_rings.adb \
            cubit-channel_contracts.ads cubit-channel_contracts.adb cubit-protocols.ads \
            cubit-directory_pages.ads cubit-directory_pages.adb cubit-failures.ads cubit-failures.adb \
            cubit-filesystem_events.ads cubit-filesystem_events.adb cubit-volume_descriptions.ads \
            cubit-volume_descriptions.adb cubit-file_access.ads cubit-file_access.adb \
            cubit-published_clock.ads cubit-published_clock.adb cubit-kernel_calls.ads \
            cubit-kernel_calls.adb; do
    cmp -s "$cubit/userspace/runtime/gnat/$unit" "$out/source/$unit" ||
        cp "$cubit/userspace/runtime/gnat/$unit" "$out/source/"
done
for unit in clock_publication.ads clock_publication.adb clock_publication-sample.ads clock_publication-sample.adb; do
    cmp -s "$cubit/shared/time/$unit" "$out/source/$unit" || cp "$cubit/shared/time/$unit" "$out/source/"
done
# gprbuild relinks for its own sources only: a core rebuilt since the last
# link goes in through a fresh one.
for program in browser_script browser_window; do
    [ "$out/$program" -nt "$out/core/libcubit_browser_core.a" ] || rm -f "$out/$program"
done
export GPR_PROJECT_PATH=$cubit/userspace/allocator${GPR_PROJECT_PATH:+:$GPR_PROJECT_PATH}
gprbuild -p -j"$(nproc)" -P "$here/frontend_host.gpr" -XCUBIT="$cubit" -XFRONTEND_BUILD="$out" \
    -largs "@$out/core/link-arguments.txt" "$fonts" -lSDL2
