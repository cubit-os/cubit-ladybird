/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Replaces Ladybird's Libraries/LibIPC/Attachment.h on CuBit
 * (compat/overlay/replacements.txt). Upstream's attachment is a file
 * descriptor (or a Mach port). On CuBit what crosses processes is a
 * capability, never a descriptor, so an attachment is one of:
 * - a descriptor of this process (File, AnonymousBuffer: what upstream's
 *   encoders make; TransportCuBit refuses to send one until shared memory
 *   and files cross processes);
 * - a channel end of this process not yet anywhere (an IPC::TransportHandle
 *   from create_paired), which the transport sending it exports;
 * - a ticket for a channel end, which a transport sends as it is and
 *   TransportHandle::create_transport imports.
 * The descriptor interface (from_fd, to_fd, fd) is upstream's.
 */
#pragma once

#include <AK/Error.h>
#include <AK/Noncopyable.h>
#include <AK/Platform.h>
#include <AK/Types.h>

struct cubit_channel;

namespace IPC {

// <cubit/channels.h> cubit_channel_ticket, as bytes.
struct ChannelTicket {
    u64 words[3] { 0, 0, 0 };
};

class Attachment {
    AK_MAKE_NONCOPYABLE(Attachment);

public:
    enum class Kind : u8 {
        None,
        Descriptor,
        Channel,
        Ticket,
    };

    Attachment() = default;
    Attachment(Attachment&&);
    Attachment& operator=(Attachment&&);
    ~Attachment();

    static Attachment from_fd(int fd);
    int to_fd();
    int fd() const { return m_kind == Kind::Descriptor ? m_fd : -1; }

    static Attachment from_channel(cubit_channel*);
    static Attachment from_ticket(ChannelTicket);

    Kind kind() const { return m_kind; }
    cubit_channel* release_channel();
    ChannelTicket const& ticket() const { return m_ticket; }

private:
    void release();

    Kind m_kind { Kind::None };
    int m_fd { -1 };
    cubit_channel* m_channel { nullptr };
    ChannelTicket m_ticket;
};

}
