/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Replaces Libraries/LibIPC/Rust/src/poller.rs on CuBit
 * (compat/overlay/replacements.txt).
 *
 * CuBit's libipc_rust transport uses CuBit channels (<cubit/channels.h>
 * cubit_channel_wait) directly, so no epoll/eventfd poller is compiled or
 * linked into any CuBit binary.
 */
