/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Replaces Ladybird's Libraries/LibIPC/TransportHandle.cpp on CuBit: see
 * compat/overlay/include/LibIPC/TransportHandle.h.
 */
#include <AK/StdLibExtras.h>
#include <LibIPC/Decoder.h>
#include <LibIPC/Encoder.h>
#include <LibIPC/Transport.h>
#include <LibIPC/TransportHandle.h>
#include <cubit/channels.h>

namespace IPC {

// How long an import waits for its meeting. The other end was exported
// before its ticket was sent, so the meeting waits only for the brokers'
// answers; this bounds a broker that has gone.
static constexpr u64 IMPORT_DEADLINE_MS = 10'000;

static ErrorOr<void> encode_unprocessed(Encoder& encoder, ByteBuffer const& bytes, Vector<Attachment>& attachments)
{
    TRY(encoder.encode(bytes));
    TRY(encoder.encode_size(attachments.size()));
    for (auto& attachment : attachments)
        TRY(encoder.append_attachment(move(attachment)));
    attachments.clear();
    return {};
}

static ErrorOr<void> decode_unprocessed(Decoder& decoder, ByteBuffer& bytes, Vector<Attachment>& attachments)
{
    bytes = TRY(decoder.decode<ByteBuffer>());
    auto attachment_count = TRY(decoder.decode_size());
    if (attachment_count > decoder.attachments().size())
        return Error::from_string_literal("TransportHandle::decode: Missing attachments");
    TRY(attachments.try_ensure_capacity(attachment_count));
    for (size_t i = 0; i < attachment_count; ++i)
        attachments.unchecked_append(decoder.attachments().dequeue());
    return {};
}

TransportHandle::TransportHandle(cubit_channel* remote_end)
    : m_end(remote_end)
{
}

TransportHandle::TransportHandle(cubit_channel* remote_end, ByteBuffer unprocessed_bytes, Vector<Attachment> unprocessed_attachments)
    : m_end(remote_end)
    , m_unprocessed_bytes(move(unprocessed_bytes))
    , m_unprocessed_attachments(move(unprocessed_attachments))
{
}

TransportHandle::TransportHandle(ChannelTicket ticket)
    : m_ticket(ticket)
{
}

TransportHandle::TransportHandle(TransportHandle&& other)
    : m_end(exchange(other.m_end, nullptr))
    , m_ticket(exchange(other.m_ticket, {}))
    , m_unprocessed_bytes(move(other.m_unprocessed_bytes))
    , m_unprocessed_attachments(move(other.m_unprocessed_attachments))
{
}

TransportHandle& TransportHandle::operator=(TransportHandle&& other)
{
    if (this != &other) {
        if (m_end)
            cubit_channel_close(m_end);
        m_end = exchange(other.m_end, nullptr);
        m_ticket = exchange(other.m_ticket, {});
        m_unprocessed_bytes = move(other.m_unprocessed_bytes);
        m_unprocessed_attachments = move(other.m_unprocessed_attachments);
    }
    return *this;
}

TransportHandle::~TransportHandle()
{
    // An end that never left: its peer sees the channel end.
    if (m_end)
        cubit_channel_close(m_end);
}

static Error channel_error(int status)
{
    switch (status) {
    case CUBIT_CHANNEL_NO_MEMORY:
        return Error::from_errno(ENOMEM);
    case CUBIT_CHANNEL_TIMED_OUT:
        return Error::from_errno(ETIMEDOUT);
    case CUBIT_CHANNEL_NOT_HERE:
    case CUBIT_CHANNEL_NO_LAUNCHER:
        return Error::from_errno(ENOTSUP);
    case CUBIT_CHANNEL_INVALID:
        return Error::from_errno(EINVAL);
    default:
        return Error::from_errno(ECONNREFUSED);
    }
}

ErrorOr<NonnullOwnPtr<Transport>> TransportHandle::create_transport() const
{
    if (m_end) {
        auto* end = exchange(m_end, nullptr);
        if (int status = cubit_channel_attach(end); status != 0) {
            cubit_channel_close(end);
            return channel_error(status);
        }
        return Transport::adopt_channel(end, move(m_unprocessed_bytes));
    }
    if (m_ticket.has_value()) {
        cubit_channel_ticket ticket;
        static_assert(sizeof ticket.words == sizeof m_ticket->words);
        __builtin_memcpy(ticket.words, m_ticket->words, sizeof ticket.words);
        m_ticket.clear();
        cubit_channel* end = nullptr;
        if (int status = cubit_channel_import(&ticket, &end, cubit_channel_now() + IMPORT_DEADLINE_MS); status != 0)
            return channel_error(status);
        return Transport::adopt_channel(end, move(m_unprocessed_bytes));
    }
    return Error::from_errno(EBADF);
}

ErrorOr<TransportHandlePair> TransportHandle::create_pair()
{
    cubit_channel_ticket first, second;
    if (int status = cubit_channel_introduce(&first, &second); status != 0)
        return channel_error(status);
    ChannelTicket a, b;
    __builtin_memcpy(a.words, first.words, sizeof a.words);
    __builtin_memcpy(b.words, second.words, sizeof b.words);
    return TransportHandlePair { TransportHandle { a }, TransportHandle { b } };
}

template<>
ErrorOr<void> encode(Encoder& encoder, TransportHandle const& handle)
{
    if (handle.m_end) {
        TRY(encoder.append_attachment(Attachment::from_channel(exchange(handle.m_end, nullptr))));
        return encode_unprocessed(encoder, handle.m_unprocessed_bytes, handle.m_unprocessed_attachments);
    }
    if (handle.m_ticket.has_value()) {
        auto ticket = *handle.m_ticket;
        handle.m_ticket.clear();
        TRY(encoder.append_attachment(Attachment::from_ticket(ticket)));
        return encode_unprocessed(encoder, handle.m_unprocessed_bytes, handle.m_unprocessed_attachments);
    }
    return Error::from_string_literal("TransportHandle::encode: an empty handle");
}

template<>
ErrorOr<TransportHandle> decode(Decoder& decoder)
{
    auto& attachments = decoder.attachments();
    if (attachments.is_empty())
        return Error::from_string_literal("TransportHandle::decode: Missing attachment");
    auto attachment = attachments.dequeue();
    if (attachment.kind() == Attachment::Kind::Ticket) {
        TransportHandle handle { attachment.ticket() };
        TRY(decode_unprocessed(decoder, handle.m_unprocessed_bytes, handle.m_unprocessed_attachments));
        return handle;
    }
    if (attachment.kind() == Attachment::Kind::Channel) {
        TransportHandle handle { attachment.release_channel() };
        TRY(decode_unprocessed(decoder, handle.m_unprocessed_bytes, handle.m_unprocessed_attachments));
        return handle;
    }
    return Error::from_string_literal("TransportHandle::decode: The attachment is not a channel");
}

}
