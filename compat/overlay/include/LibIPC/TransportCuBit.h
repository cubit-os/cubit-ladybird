/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * IPC::Transport on CuBit: Ladybird's messages over a CuBit channel
 * (<cubit/channels.h>), modelled on upstream's TransportWindows. A channel
 * is two halves of shared memory, one per end, each written only by its
 * owner; nothing is a descriptor. An IO thread per transport reads the
 * channel, parses whole messages and hands them to the owner's event loop,
 * as TransportSocket's does; posting writes the frame into the ring at once
 * (waiting only for room), so there is no send queue to flush.
 *
 * Attachments (compat/overlay/include/LibIPC/Attachment.h):
 * - a channel end (an IPC::TransportHandle) leaves as a ticket, met at a
 *   broker (the launcher of one of the two processes): no handle broker
 *   holds anything, and nobody but the two ends ever maps the channel;
 * - a ticket that arrived here is sent on unchanged (the Hub passing
 *   RequestServer's end to WebContent);
 * - shared memory (an AnonymousBuffer's memfd) crosses as a grant of its
 *   region; a region this process received is passed on, once, as a
 *   read-only child of its grant, released once the peer has mapped it
 *   (the peer's mapping keeps it from then on);
 * - a pipe's read end crosses as a channel, a regular file open read-only
 *   as a sealed copy; other descriptors are refused (ENOTSUP).
 */
#pragma once

#include <AK/Atomic.h>
#include <AK/ByteBuffer.h>
#include <AK/ConditionVariable.h>
#include <AK/Function.h>
#include <AK/HashTable.h>
#include <AK/Mutex.h>
#include <AK/NonnullOwnPtr.h>
#include <AK/Optional.h>
#include <AK/Queue.h>
#include <AK/RefPtr.h>
#include <AK/Time.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <LibCore/Forward.h>
#include <LibCore/Handle.h>
#include <LibIPC/Attachment.h>
#include <LibIPC/Forward.h>
#include <LibIPC/ReceivedMessageBytes.h>
#include <LibIPC/TransportHandle.h>
#include <LibThreading/Forward.h>

struct cubit_channel;

namespace IPC {

class TransportCuBit {
    AK_MAKE_NONCOPYABLE(TransportCuBit);
    AK_MAKE_NONMOVABLE(TransportCuBit);

public:
    AK_ALLOC_WITH_KMALLOC;

    struct Paired {
        NonnullOwnPtr<TransportCuBit> local;
        TransportHandle remote_handle;
    };
    static ErrorOr<Paired> create_paired();

    // Takes over an open channel end, with any partial frame bytes read by a previous owner.
    static ErrorOr<NonnullOwnPtr<TransportCuBit>> adopt_channel(cubit_channel*, ByteBuffer unprocessed_bytes = {});

    // There are no sockets or descriptors between CuBit processes: these
    // fail (ENOTSUP), so that a Unix-only path fails where it starts.
    static ErrorOr<NonnullOwnPtr<TransportCuBit>> from_socket(NonnullOwnPtr<Core::LocalSocket>);
    static ErrorOr<NonnullOwnPtr<TransportCuBit>> adopt_socket(Core::SocketHandle, ByteBuffer unprocessed_bytes = {}, Vector<Attachment> unprocessed_attachments = {});
    static ErrorOr<NonnullOwnPtr<TransportCuBit>> adopt_fd(int, ByteBuffer unprocessed_bytes = {}, Vector<Attachment> unprocessed_attachments = {});
    // A closed transport (upstream's Unix spawn path constructs one from a
    // socket; on CuBit that path is never taken: compat/launch).
    explicit TransportCuBit(NonnullOwnPtr<Core::LocalSocket>);

    ~TransportCuBit();

    void set_up_read_hook(Function<void()>);
    void set_incoming_message_observer(Function<void(ReadonlyBytes)>);

    bool is_open() const;
    void close();
    // Posting writes the whole frame before it returns: closing now loses nothing.
    void close_after_sending_all_pending_messages() { close(); }

    void set_disconnects_when_peer_stops_reading(bool) { }

    // Returns at the deadline as well, if one is given.
    void wait_until_readable(Optional<MonotonicTime> deadline = {});
    void interrupt_wait_until_readable();

    // Posting has no queue: nothing to flush.
    void flush(Optional<MonotonicTime> = {}) { }
    // Waits until the IO thread has read everything the peer had written.
    void wait_until_incoming_is_current();

    ErrorOr<void> post_message(MessageDataType, Vector<Attachment>& attachments);

    enum class ShouldShutdown {
        No,
        Yes,
    };
    struct Message {
        AK_ALLOC_WITH_KMALLOC;

        ReceivedMessageBytes bytes;
        Queue<Attachment> attachments;
    };
    ShouldShutdown read_as_many_messages_as_possible_without_blocking(Function<void(Message&&)>&&);

    // Stops the IO thread and hands this end (plus any unparsed bytes) back as a TransportHandle.
    ErrorOr<TransportHandle> release_for_transfer();

private:
    explicit TransportCuBit(cubit_channel*, ByteBuffer unprocessed_bytes = {});
    struct ReadHookRelay;

    intptr_t io_thread_loop();
    // Reads what has arrived and parses whole messages; false at the end.
    bool read_and_parse(Vector<NonnullOwnPtr<Message>>&);
    void notify_read_hook();
    void notify_incoming_message_observer(ReadonlyBytes);
    ErrorOr<void> write_all(ReadonlyBytes);
    // Memory is shared on a channel once it has met (CUBIT_CHANNEL_MET).
    ErrorOr<void> wait_until_met();
    // Tells the peer which children it passed on are mapped here, so it
    // can release them. Blocking: for a sender holding m_send_mutex.
    ErrorOr<void> send_mapped_loans_locked();
    // The same from the IO thread, only if the send lock and the ring's
    // room are there at once; true when nothing is left to tell.
    bool try_send_mapped_loans();
    void release_loan(u64 child);

    cubit_channel* m_end { nullptr };
    Atomic<bool> m_is_open { false };
    Atomic<bool> m_peer_has_ended { false };
    Atomic<bool> m_stopping { false };
    Mutex m_send_mutex;

    RefPtr<Threading::Thread> m_io_thread;
    Vector<u8> m_unprocessed_bytes; // the IO thread's only

    Mutex m_incoming_mutex;
    ConditionVariable m_incoming_cv { m_incoming_mutex };
    Vector<NonnullOwnPtr<Message>> m_incoming_messages;
    bool m_incoming_has_ended { false };
    bool m_wait_interrupted { false };
    u64 m_reads_done { 0 };      // read passes the IO thread finished
    u64 m_reads_wanted { 0 };    // wait_until_incoming_is_current's request

    Mutex m_incoming_message_observer_mutex;
    Function<void(ReadonlyBytes)> m_incoming_message_observer;

    // Shared memory passed on (cubit_channel_derive): the children sent and
    // not yet reported mapped by the peer, released when reported or when
    // the transport closes; and children received and mapped here, not yet
    // reported to the peer.
    Mutex m_loans_mutex;
    HashTable<u64> m_loans_sent;
    Vector<u64> m_loans_mapped;

    Function<void()> m_on_read_hook;
    RefPtr<Core::WeakEventLoopReference> m_owner_event_loop;
    RefPtr<ReadHookRelay> m_read_hook_relay;
};

}
