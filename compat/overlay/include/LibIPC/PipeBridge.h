/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A pipe's read end across CuBit processes, for TransportCuBit: CuBit's
 * pipes stay in their process, so the sender promotes its local pipe or
 * socketpair directly onto a fresh channel (<cubit/channels.h>) once the
 * winning consumer demands it, and the receiver reads straight from the
 * channel through a poll-integrated Channel_Read descriptor.
 */
#pragma once

#include <AK/Error.h>
#include <LibIPC/Attachment.h>

struct cubit_channel;

namespace IPC {

enum class PipeBlockingMode : u8 {
    Blocking,
    NonBlocking,
};

// fd is a pipe's read end (S_ISFIFO) or socket pair end (S_ISSOCK): taken over,
// promoted directly onto a new channel whose far end leaves over via as a ticket.
ErrorOr<ChannelTicket> export_pipe_reader(int fd, cubit_channel* via);

// Returns a poll-integrated Channel_Read descriptor backed directly by the
// channel named by ticket, preserving the sender's blocking mode.
ErrorOr<int> import_pipe_reader(ChannelTicket const&, PipeBlockingMode = PipeBlockingMode::Blocking);

}
