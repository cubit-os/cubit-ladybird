/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Replaces Libraries/LibIPC/Rust/src/startup_transport.rs on CuBit
 * (compat/overlay/replacements.txt): takes over this process's CuBit launch
 * channel (<cubit/channels.h> cubit_channel_launcher) instead of reading
 * INHERITED_HANDLES=ipc:socket:<fd>.
 */

#![allow(unsafe_code)]

use std::os::fd::OwnedFd;

use crate::transport::Transport;

#[cfg(all(unix, not(target_vendor = "apple")))]
pub unsafe fn take_over_startup_socket() -> Result<OwnedFd, String> {
    Transport::take_launch_channel_token()
        .map_err(|error| format!("could not take CuBit launch channel: {error}"))
}

#[cfg(all(unix, not(target_vendor = "apple")))]
pub fn take_over_startup_transport(_: &str) -> Result<Transport, String> {
    Transport::take_launch_channel()
        .map_err(|error| format!("could not take CuBit launch channel: {error}"))
}
