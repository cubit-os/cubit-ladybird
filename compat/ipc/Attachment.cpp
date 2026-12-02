/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Replaces Ladybird's Libraries/LibIPC/Attachment.cpp on CuBit: see
 * compat/overlay/include/LibIPC/Attachment.h.
 */
#include <AK/StdLibExtras.h>
#include <LibCore/System.h>
#include <LibIPC/Attachment.h>
#include <cubit/channels.h>

namespace IPC {

Attachment::Attachment(Attachment&& other)
    : m_kind(exchange(other.m_kind, Kind::None))
    , m_fd(exchange(other.m_fd, -1))
    , m_channel(exchange(other.m_channel, nullptr))
    , m_ticket(other.m_ticket)
{
}

Attachment& Attachment::operator=(Attachment&& other)
{
    if (this != &other) {
        release();
        m_kind = exchange(other.m_kind, Kind::None);
        m_fd = exchange(other.m_fd, -1);
        m_channel = exchange(other.m_channel, nullptr);
        m_ticket = other.m_ticket;
    }
    return *this;
}

Attachment::~Attachment()
{
    release();
}

// What this attachment holds goes: a descriptor is closed, a channel end
// that never left is closed (its peer sees the channel end). A ticket is
// bytes: dropping it leaves the meeting at its broker unmet.
void Attachment::release()
{
    if (m_kind == Kind::Descriptor && m_fd != -1)
        (void)Core::System::close(m_fd);
    if (m_kind == Kind::Channel && m_channel)
        cubit_channel_close(m_channel);
    m_kind = Kind::None;
    m_fd = -1;
    m_channel = nullptr;
}

Attachment Attachment::from_fd(int fd)
{
    Attachment attachment;
    attachment.m_kind = Kind::Descriptor;
    attachment.m_fd = fd;
    return attachment;
}

int Attachment::to_fd()
{
    if (m_kind != Kind::Descriptor)
        return -1;
    m_kind = Kind::None;
    return exchange(m_fd, -1);
}

Attachment Attachment::from_channel(cubit_channel* channel)
{
    Attachment attachment;
    attachment.m_kind = Kind::Channel;
    attachment.m_channel = channel;
    return attachment;
}

Attachment Attachment::from_ticket(ChannelTicket ticket)
{
    Attachment attachment;
    attachment.m_kind = Kind::Ticket;
    attachment.m_ticket = ticket;
    return attachment;
}

cubit_channel* Attachment::release_channel()
{
    if (m_kind != Kind::Channel)
        return nullptr;
    m_kind = Kind::None;
    return exchange(m_channel, nullptr);
}

}
