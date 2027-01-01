/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Replaces Ladybird's Libraries/LibIPC/TransportHandle.h on CuBit
 * (compat/overlay/replacements.txt). Upstream's handle is a socket
 * descriptor (or Mach ports). On CuBit it is the far end of a channel
 * (<cubit/channels.h>): either still in this process (create_paired's
 * remote end; create_transport attaches it here, encoding exports it), or a
 * ticket for an end met at a broker (create_pair's two ends, or one that
 * arrived in a message; create_transport imports it, encoding passes it on).
 * The public interface is upstream's, without the descriptor constructors.
 */
#pragma once

#include <AK/ByteBuffer.h>
#include <AK/Error.h>
#include <AK/Function.h>
#include <AK/Noncopyable.h>
#include <AK/NonnullOwnPtr.h>
#include <AK/Optional.h>
#include <AK/Platform.h>
#include <AK/Vector.h>
#include <LibIPC/Attachment.h>
#include <LibIPC/File.h>
#include <LibIPC/Forward.h>

struct cubit_channel;
struct LadybirdIPCTransportHandle;

namespace IPC {

struct TransportHandlePair;

class TransportHandle {
    AK_MAKE_NONCOPYABLE(TransportHandle);

public:
    AK_ALLOC_WITH_KMALLOC;

    TransportHandle() = default;
    TransportHandle(TransportHandle&&);
    TransportHandle& operator=(TransportHandle&&);
    ~TransportHandle();

    // The far end of a channel, still in this process (taken over).
    explicit TransportHandle(cubit_channel* remote_end);
    TransportHandle(cubit_channel* remote_end, ByteBuffer unprocessed_bytes, Vector<Attachment> unprocessed_attachments);
    TransportHandle(File, ByteBuffer unprocessed_bytes, Vector<Attachment> unprocessed_attachments);
    explicit TransportHandle(ChannelTicket);

    ErrorOr<NonnullOwnPtr<Transport>> create_transport() const;

    // Gives what the handle owns to Rust: the callback takes ownership of it, and copies what it reads through the
    // structure before it returns. See TransportHandleFFI.h.
    ErrorOr<void> hand_over_to_rust(Function<void(LadybirdIPCTransportHandle)> const&) const;

    // Extracts the channel ticket a newly spawned helper should import as its startup transport.
    ErrorOr<ChannelTicket> take_startup_ticket(cubit_channel* via_launch_channel) const;

    // Both ends of a new channel, for a process that connects two others without touching the channel itself.
    static ErrorOr<TransportHandlePair> create_pair();

private:
    mutable cubit_channel* m_end { nullptr };
    mutable Optional<ChannelTicket> m_ticket;
    mutable ByteBuffer m_unprocessed_bytes;
    mutable Vector<Attachment> m_unprocessed_attachments;

    template<typename U>
    friend ErrorOr<void> encode(Encoder&, U const&);

    template<typename U>
    friend ErrorOr<U> decode(Decoder&);
};

struct TransportHandlePair {
    TransportHandle first;
    TransportHandle second;
};

}
