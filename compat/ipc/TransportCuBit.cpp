/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * IPC::TransportCuBit (compat/overlay/include/LibIPC/TransportCuBit.h),
 * compiled into LibIPC in place of Libraries/LibIPC/TransportSocket.cpp
 * (compat/overlay/replacements.txt).
 *
 * A frame on the channel: a FrameHeader, attachment_count WireAttachment
 * records, then payload_size bytes. The peer is not trusted: every count is
 * checked against upstream's limits (LibIPC/Limits.h) before anything is
 * allocated for it, and a frame that breaks them ends the transport.
 */
#include <AK/AtomicRefCounted.h>
#include <AK/ByteBuffer.h>
#include <AK/Checked.h>
#include <AK/Debug.h>
#include <AK/ScopeGuard.h>
#include <AK/StdLibExtras.h>
#include <LibCore/EventLoop.h>
#include <LibCore/Socket.h>
#include <LibIPC/Limits.h>
#include <LibIPC/PipeBridge.h>
#include <LibIPC/TransportCuBit.h>
#include <LibIPC/TransportHandle.h>
#include <LibThreading/Thread.h>
#include <cubit/channels.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>

// compat/cubit/shared-memory.cpp (linked into every CuBit program).
extern "C" int cubit_port_memory_of(int fd, void** base, size_t* size, u64* received_grant);
extern "C" void cubit_port_memory_keep(int fd);
extern "C" int cubit_port_memory_adopt(void* base, size_t size, u64 grant, int read_only);
extern "C" int cubit_port_memory_snapshot(int fd);
extern "C" int cubit_port_memory_clone(int fd);

namespace IPC {

namespace {

struct FrameHeader {
    u32 payload_size { 0 };
    u32 attachment_count { 0 };
};

enum class WireKind : u32 {
    Ticket = 1,
    // words (grant, size, SharedMemoryFlags): a shared memory descriptor's
    // region, granted to the peer (compat/cubit/shared-memory.cpp); grant 0
    // for size 0.
    SharedMemory = 2,
    // words: a ticket for a channel the sender's pipe is pumped into
    // (compat/ipc/PipeBridge.h); the receiver gets a pipe's read end.
    PipeReader = 3,
    // words (child): a child of shared memory the peer passed on is mapped
    // here, so the peer may release it (the mapping keeps it from then on).
    // Frames of these alone carry no message.
    LoanMapped = 4,
};

// SharedMemory's third word.
enum SharedMemoryFlags : u64 {
    // The region is this process's own, granted writable (Ladybird's memfd
    // semantics: both sides may write).
    SHARED_MEMORY_OWN = 0,
    // A read-only child of a grant this process received (passed on).
    SHARED_MEMORY_READ_ONLY = 1,
    // The receiver reports it mapped (LoanMapped), and the sender then
    // releases it.
    SHARED_MEMORY_LOANED = 2,
    SHARED_MEMORY_KNOWN_FLAGS = SHARED_MEMORY_READ_ONLY | SHARED_MEMORY_LOANED,
};

// PipeReader's flags field.
enum PipeReaderFlags : u32 {
    PIPE_READER_NONE = 0,
    PIPE_READER_NONBLOCK = 1,
    PIPE_READER_KNOWN_FLAGS = PIPE_READER_NONBLOCK,
};

struct WireAttachment {
    WireKind kind { WireKind::Ticket };
    u32 flags { 0 };
    u64 words[3] { 0, 0, 0 };
};

static_assert(sizeof(FrameHeader) == 8);
static_assert(sizeof(WireAttachment) == 32);

constexpr size_t PAGE_BYTES = 4096;

// A send that waits for room waits in slices this long (as TransportWindows).
constexpr u64 SEND_WAIT_SLICE_MS = 100;

// What the IO thread takes from the ring at a time.
constexpr size_t READ_CHUNK_BYTES = 64 * KiB;

// The most unparsed bytes kept for one message in progress: a frame header,
// its attachments and the largest payload upstream allows a message.
constexpr size_t MAX_UNPROCESSED_BYTES = sizeof(FrameHeader) + MAX_MESSAGE_FD_COUNT * sizeof(WireAttachment) + MAX_MESSAGE_PAYLOAD_SIZE;

Error channel_error(long status)
{
    switch (status) {
    case CUBIT_CHANNEL_ENDED:
        return Error::from_errno(EPIPE);
    case CUBIT_CHANNEL_NO_MEMORY:
        return Error::from_errno(ENOMEM);
    case CUBIT_CHANNEL_TIMED_OUT:
        return Error::from_errno(ETIMEDOUT);
    case CUBIT_CHANNEL_INTERRUPTED:
        return Error::from_errno(EINTR);
    case CUBIT_CHANNEL_NOT_HERE:
    case CUBIT_CHANNEL_NO_LAUNCHER:
        return Error::from_errno(ENOTSUP);
    default:
        return Error::from_errno(EINVAL);
    }
}

struct ChannelRelay {
    cubit_channel* a { nullptr };
    cubit_channel* b { nullptr };
    Atomic<bool> stopping { false };
    Atomic<int> refs { 2 };
};

struct RelaySide {
    ChannelRelay* relay { nullptr };
    bool forward { true };
};

bool relay_write_all(cubit_channel* dst, u8 const* data, size_t len, Atomic<bool>& stopping)
{
    while (len > 0) {
        if (stopping.load(AK::MemoryOrder::memory_order_acquire))
            return false;
        long sent = cubit_channel_send(dst, data, len);
        if (sent < 0)
            return false;
        if (sent == 0) {
            int woke = cubit_channel_wait(dst, CUBIT_CHANNEL_WRITABLE, cubit_channel_now() + SEND_WAIT_SLICE_MS);
            if (woke == CUBIT_CHANNEL_ENDED || (woke < 0 && woke != CUBIT_CHANNEL_TIMED_OUT && woke != CUBIT_CHANNEL_INTERRUPTED))
                return false;
            continue;
        }
        data += sent;
        len -= static_cast<size_t>(sent);
    }
    return true;
}

void* channel_relay_thread(void* arg)
{
    auto* side = static_cast<RelaySide*>(arg);
    auto* relay = side->relay;
    cubit_channel* src = side->forward ? relay->a : relay->b;
    cubit_channel* dst = side->forward ? relay->b : relay->a;
    delete side;

    u8 buf[READ_CHUNK_BYTES];
    for (;;) {
        if (relay->stopping.load(AK::MemoryOrder::memory_order_acquire))
            break;
        long got = cubit_channel_receive(src, buf, sizeof buf);
        if (got > 0) {
            if (!relay_write_all(dst, buf, static_cast<size_t>(got), relay->stopping))
                break;
            continue;
        }
        if (got < 0)
            break;
        int woke = cubit_channel_wait(src, CUBIT_CHANNEL_READABLE, CUBIT_CHANNEL_FOREVER);
        if (woke == CUBIT_CHANNEL_ENDED || (woke < 0 && woke != CUBIT_CHANNEL_INTERRUPTED))
            break;
    }

    relay->stopping.store(true, AK::MemoryOrder::memory_order_release);
    cubit_channel_interrupt(dst);
    if (relay->refs.fetch_sub(1, AK::MemoryOrder::memory_order_acq_rel) == 1) {
        cubit_channel_close(relay->a);
        cubit_channel_close(relay->b);
        delete relay;
    }
    return nullptr;
}

ErrorOr<ChannelTicket> export_channel_relay(cubit_channel* existing, cubit_channel* via)
{
    cubit_channel* local = nullptr;
    cubit_channel* remote = nullptr;
    if (int status = cubit_channel_open(&local, &remote); status != 0) {
        cubit_channel_close(existing);
        return channel_error(status);
    }
    cubit_channel_ticket ticket {};
    if (int status = cubit_channel_export(remote, via, &ticket); status != 0) {
        cubit_channel_close(remote);
        cubit_channel_close(local);
        cubit_channel_close(existing);
        return channel_error(status);
    }
    auto* relay = new ChannelRelay { existing, local };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t t1, t2;
    auto* s1 = new RelaySide { relay, true };
    auto* s2 = new RelaySide { relay, false };
    bool ok1 = pthread_create(&t1, &attr, channel_relay_thread, s1) == 0;
    if (!ok1)
        delete s1;
    bool ok2 = ok1 && pthread_create(&t2, &attr, channel_relay_thread, s2) == 0;
    if (!ok2)
        delete s2;
    pthread_attr_destroy(&attr);
    if (!ok1) {
        cubit_channel_close(existing);
        cubit_channel_close(local);
        delete relay;
        return Error::from_errno(EAGAIN);
    }
    if (!ok2) {
        relay->stopping.store(true, AK::MemoryOrder::memory_order_release);
        cubit_channel_interrupt(existing);
        if (relay->refs.fetch_sub(1, AK::MemoryOrder::memory_order_acq_rel) == 1) {
            cubit_channel_close(relay->a);
            cubit_channel_close(relay->b);
            delete relay;
        }
        return Error::from_errno(EAGAIN);
    }
    ChannelTicket result;
    __builtin_memcpy(result.words, ticket.words, sizeof result.words);
    return result;
}

}

// Lets the IO thread call the read hook on the owner's thread, as long as the transport is there.
struct TransportCuBit::ReadHookRelay : public AtomicRefCounted<ReadHookRelay> {
    TransportCuBit* transport { nullptr };
    Atomic<bool> is_pending { false };
};

ErrorOr<TransportCuBit::Paired> TransportCuBit::create_paired()
{
    cubit_channel* local = nullptr;
    cubit_channel* remote = nullptr;
    if (int status = cubit_channel_open(&local, &remote); status != 0)
        return channel_error(status);
    auto transport = adopt_own(*new TransportCuBit(local));
    return Paired { move(transport), TransportHandle { remote } };
}

ErrorOr<NonnullOwnPtr<TransportCuBit>> TransportCuBit::adopt_channel(cubit_channel* end, ByteBuffer unprocessed_bytes)
{
    if (!end)
        return Error::from_errno(EBADF);
    return adopt_own(*new TransportCuBit(end, move(unprocessed_bytes)));
}

ErrorOr<NonnullOwnPtr<TransportCuBit>> TransportCuBit::from_socket(NonnullOwnPtr<Core::LocalSocket>)
{
    return Error::from_errno(ENOTSUP);
}

ErrorOr<NonnullOwnPtr<TransportCuBit>> TransportCuBit::adopt_socket(Core::SocketHandle, ByteBuffer, Vector<Attachment>)
{
    return Error::from_errno(ENOTSUP);
}

ErrorOr<NonnullOwnPtr<TransportCuBit>> TransportCuBit::adopt_fd(int, ByteBuffer, Vector<Attachment>)
{
    return Error::from_errno(ENOTSUP);
}

TransportCuBit::TransportCuBit(NonnullOwnPtr<Core::LocalSocket>)
{
    dbgln("TransportCuBit: a socket is no CuBit channel; this transport is closed");
}

TransportCuBit::TransportCuBit(cubit_channel* end, ByteBuffer unprocessed_bytes)
    : m_end(end)
    , m_is_open(true)
{
    if (!unprocessed_bytes.is_empty())
        MUST(m_unprocessed_bytes.try_append(unprocessed_bytes.data(), unprocessed_bytes.size()));
    m_read_hook_relay = adopt_ref(*new ReadHookRelay);
    m_read_hook_relay->transport = this;
    m_io_thread = Threading::Thread::construct("IPC IO"sv, [this] { return io_thread_loop(); });
    m_io_thread->start();
}

TransportCuBit::~TransportCuBit()
{
    close();
}

void TransportCuBit::set_up_read_hook(Function<void()> hook)
{
    VERIFY(is_open());
    m_owner_event_loop = Core::EventLoop::current_weak();
    m_on_read_hook = move(hook);
    // Messages may have arrived before there was a hook.
    bool has_messages = false;
    {
        MutexLocker locker(m_incoming_mutex);
        has_messages = !m_incoming_messages.is_empty() || m_incoming_has_ended;
    }
    if (has_messages)
        notify_read_hook();
}

void TransportCuBit::set_incoming_message_observer(Function<void(ReadonlyBytes)> observer)
{
    MutexLocker locker(m_incoming_message_observer_mutex);
    m_incoming_message_observer = move(observer);
}

void TransportCuBit::notify_incoming_message_observer(ReadonlyBytes bytes)
{
    MutexLocker locker(m_incoming_message_observer_mutex);
    if (m_incoming_message_observer)
        m_incoming_message_observer(bytes);
}

bool TransportCuBit::is_open() const
{
    return m_is_open.load(AK::MemoryOrder::memory_order_relaxed) && !m_peer_has_ended.load(AK::MemoryOrder::memory_order_relaxed);
}

void TransportCuBit::close()
{
    if (!m_end)
        return;
    m_is_open.store(false, AK::MemoryOrder::memory_order_relaxed);
    m_stopping.store(true);
    cubit_channel_interrupt(m_end);
    if (m_io_thread) {
        (void)m_io_thread->join();
        m_io_thread = nullptr;
    }
    if (m_read_hook_relay)
        m_read_hook_relay->transport = nullptr;
    MutexLocker locker(m_send_mutex);
    {
        // Children never reported mapped go now; one the peer mapped lives
        // on until its unmap, or its exit.
        MutexLocker loans_locker(m_loans_mutex);
        for (auto child : m_loans_sent)
            cubit_channel_unshare(child);
        m_loans_sent.clear();
    }
    cubit_channel_close(exchange(m_end, nullptr));
    MutexLocker incoming_locker(m_incoming_mutex);
    m_incoming_has_ended = true;
    m_incoming_cv.broadcast();
}

void TransportCuBit::wait_until_readable(Optional<MonotonicTime> deadline)
{
    MutexLocker locker(m_incoming_mutex);
    while (m_incoming_messages.is_empty() && !m_incoming_has_ended && !m_wait_interrupted) {
        if (!deadline.has_value()) {
            m_incoming_cv.wait();
            continue;
        }
        auto remaining = *deadline - MonotonicTime::now();
        if (remaining <= AK::Duration::zero())
            break;
        (void)m_incoming_cv.wait_for(remaining);
    }
    m_wait_interrupted = false;
}

void TransportCuBit::interrupt_wait_until_readable()
{
    MutexLocker locker(m_incoming_mutex);
    m_wait_interrupted = true;
    m_incoming_cv.broadcast();
}

void TransportCuBit::wait_until_incoming_is_current()
{
    MutexLocker locker(m_incoming_mutex);
    if (m_incoming_has_ended || !m_end)
        return;
    // A read pass that starts after now has read all the peer had written.
    u64 wanted = m_reads_done + 1;
    m_reads_wanted = max(m_reads_wanted, wanted);
    cubit_channel_interrupt(m_end);
    while (m_reads_done < wanted && !m_incoming_has_ended)
        m_incoming_cv.wait();
}

void TransportCuBit::notify_read_hook()
{
    if (!m_owner_event_loop || m_read_hook_relay->is_pending.exchange(true))
        return;
    auto event_loop = m_owner_event_loop->take();
    if (!event_loop.is_alive()) {
        m_read_hook_relay->is_pending.store(false);
        return;
    }
    event_loop->deferred_invoke([relay = m_read_hook_relay] {
        relay->is_pending.store(false);
        if (relay->transport && relay->transport->m_on_read_hook)
            relay->transport->m_on_read_hook();
    });
    event_loop->wake();
}

intptr_t TransportCuBit::io_thread_loop()
{
    for (;;) {
        if (m_stopping.load(AK::MemoryOrder::memory_order_acquire))
            return 0;
        u64 pass;
        {
            MutexLocker locker(m_incoming_mutex);
            pass = m_reads_done + 1;
        }
        Vector<NonnullOwnPtr<Message>> batch;
        bool const has_ended = !read_and_parse(batch);

        for (auto const& message : batch)
            notify_incoming_message_observer(message->bytes.bytes());
        if (has_ended)
            notify_incoming_message_observer({});

        bool more_wanted = false;
        {
            MutexLocker locker(m_incoming_mutex);
            m_incoming_messages.extend(move(batch));
            if (has_ended)
                m_incoming_has_ended = true;
            m_reads_done = pass;
            more_wanted = m_reads_wanted > m_reads_done;
            m_incoming_cv.broadcast();
        }
        notify_read_hook();

        if (has_ended || m_stopping.load())
            return 0;
        if (more_wanted)
            continue;
        // Mapped children not yet reported (no room, or a sender had the
        // ring, and it reports them before its own frame): look again in a
        // slice at the latest. Their release can wait that long.
        bool const reports_waiting = !try_send_mapped_loans();
        auto woke = cubit_channel_wait(m_end, CUBIT_CHANNEL_READABLE,
            reports_waiting ? cubit_channel_now() + SEND_WAIT_SLICE_MS : CUBIT_CHANNEL_FOREVER);
        if (m_stopping.load())
            return 0;
        // READABLE, ENDED (read what is left, then end) or INTERRUPTED (look again).
        (void)woke;
    }
}

bool TransportCuBit::read_and_parse(Vector<NonnullOwnPtr<Message>>& batch)
{
    bool ended = false;
    for (;;) {
        u8 chunk[READ_CHUNK_BYTES];
        long received = cubit_channel_receive(m_end, chunk, sizeof chunk);
        if (received == 0)
            break;
        if (received < 0) {
            ended = true;
            break;
        }
        if (m_unprocessed_bytes.size() + static_cast<size_t>(received) > MAX_UNPROCESSED_BYTES
            || m_unprocessed_bytes.try_append(chunk, static_cast<size_t>(received)).is_error()) {
            dbgln("TransportCuBit: the peer's message is too large to keep; ending the transport");
            ended = true;
            break;
        }
    }

    size_t index = 0;
    while (index + sizeof(FrameHeader) <= m_unprocessed_bytes.size()) {
        FrameHeader header;
        __builtin_memcpy(&header, m_unprocessed_bytes.data() + index, sizeof header);
        if (header.attachment_count > MAX_MESSAGE_FD_COUNT) {
            dbgln("TransportCuBit: rejecting a message with {} attachments", header.attachment_count);
            ended = true;
            break;
        }
        Checked<size_t> frame_size = sizeof(FrameHeader);
        frame_size += static_cast<size_t>(header.attachment_count) * sizeof(WireAttachment);
        frame_size += header.payload_size;
        if (frame_size.has_overflow() || frame_size.value() > MAX_UNPROCESSED_BYTES) {
            ended = true;
            break;
        }
        if (frame_size.value() > m_unprocessed_bytes.size() - index)
            break;

        auto message = make<Message>();
        bool valid = true;
        u32 loan_reports = 0;
        auto const* records = m_unprocessed_bytes.data() + index + sizeof(FrameHeader);
        for (u32 i = 0; i < header.attachment_count; ++i) {
            WireAttachment record;
            __builtin_memcpy(&record, records + i * sizeof(WireAttachment), sizeof record);
            if (record.kind == WireKind::Ticket) {
                ChannelTicket ticket;
                __builtin_memcpy(ticket.words, record.words, sizeof ticket.words);
                message->attachments.enqueue(Attachment::from_ticket(ticket));
            } else if (record.kind == WireKind::SharedMemory) {
                // The peer's region, mapped here, behind a descriptor of this
                // process: writable as the peer's own, read-only when passed on.
                u64 grant = record.words[0];
                size_t size = record.words[1];
                u64 flags = record.words[2];
                if ((flags & ~static_cast<u64>(SHARED_MEMORY_KNOWN_FLAGS)) != 0) {
                    dbgln("TransportCuBit: rejecting shared memory with unknown flags {:#x}", flags);
                    valid = false;
                    break;
                }
                bool const read_only = (flags & SHARED_MEMORY_READ_ONLY) != 0;
                void* base = nullptr;
                size_t pages = (size + PAGE_BYTES - 1) / PAGE_BYTES;
                if (pages > 0) {
                    int map_rc = cubit_channel_map(m_end, grant, pages, read_only ? CUBIT_CHANNEL_SHARE_READ_ONLY : CUBIT_CHANNEL_SHARE_WRITABLE, &base);
                    if (map_rc != 0) {
                        dbgln("TransportCuBit: cubit_channel_map failed (rc={}, grant={:#x}, pages={}, ro={})", map_rc, grant, pages, read_only);
                        valid = false;
                        break;
                    }
                }
                int fd = cubit_port_memory_adopt(base, size, pages > 0 ? grant : 0, read_only);
                if (fd < 0) {
                    dbgln("TransportCuBit: cubit_port_memory_adopt failed (size={}, grant={:#x})", size, grant);
                    if (pages > 0)
                        cubit_channel_unmap(grant);
                    valid = false;
                    break;
                }
                if (pages > 0 && (flags & SHARED_MEMORY_LOANED)) {
                    MutexLocker loans_locker(m_loans_mutex);
                    m_loans_mapped.append(grant);
                }
                message->attachments.enqueue(Attachment::from_fd(fd));
            } else if (record.kind == WireKind::LoanMapped) {
                release_loan(record.words[0]);
                ++loan_reports;
            } else if (record.kind == WireKind::PipeReader) {
                if ((record.flags & ~PIPE_READER_KNOWN_FLAGS) != 0) {
                    dbgln("TransportCuBit: rejecting PipeReader with unknown flags {:#x}", record.flags);
                    valid = false;
                    break;
                }
                ChannelTicket ticket;
                __builtin_memcpy(ticket.words, record.words, sizeof ticket.words);
                auto mode = (record.flags & PIPE_READER_NONBLOCK) != 0
                    ? PipeBlockingMode::NonBlocking
                    : PipeBlockingMode::Blocking;
                auto fd = import_pipe_reader(ticket, mode);
                if (fd.is_error()) {
                    dbgln("TransportCuBit: import_pipe_reader failed: {}", fd.error());
                    valid = false;
                    break;
                }
                message->attachments.enqueue(Attachment::from_fd(fd.value()));
            } else {
                dbgln("TransportCuBit: rejecting unknown attachment kind {}", static_cast<u32>(record.kind));
                valid = false;
                break;
            }
        }
        if (!valid) {
            dbgln("TransportCuBit: rejecting a message with an unknown attachment");
            ended = true;
            break;
        }
        if (loan_reports == header.attachment_count && header.payload_size == 0) {
            // Reports only: no message.
            index += frame_size.value();
            continue;
        }
        auto const* payload = records + header.attachment_count * sizeof(WireAttachment);
        Vector<u8> payload_bytes;
        if (payload_bytes.try_append(payload, header.payload_size).is_error()) {
            dbgln("TransportCuBit: no memory for a payload of {} bytes", header.payload_size);
            ended = true;
            break;
        }
        auto* owned = new Vector<u8>(move(payload_bytes));
        message->bytes = ReceivedMessageBytes::adopt_foreign_storage(
            owned->span(), owned, [](void* owner) { delete static_cast<Vector<u8>*>(owner); });
        batch.append(move(message));
        index += frame_size.value();
    }
    if (index == m_unprocessed_bytes.size())
        m_unprocessed_bytes.clear_with_capacity();
    else if (index > 0)
        m_unprocessed_bytes.remove(0, index);

    if (ended)
        m_peer_has_ended.store(true, AK::MemoryOrder::memory_order_relaxed);
    return !ended;
}

TransportCuBit::ShouldShutdown TransportCuBit::read_as_many_messages_as_possible_without_blocking(Function<void(Message&&)>&& callback)
{
    Vector<NonnullOwnPtr<Message>> messages;
    bool has_ended = false;
    {
        MutexLocker locker(m_incoming_mutex);
        messages = move(m_incoming_messages);
        has_ended = m_incoming_has_ended;
    }
    for (auto& message : messages)
        callback(move(*message));
    return has_ended ? ShouldShutdown::Yes : ShouldShutdown::No;
}

ErrorOr<void> TransportCuBit::write_all(ReadonlyBytes bytes)
{
    while (!bytes.is_empty()) {
        if (!m_end || !m_is_open.load(AK::MemoryOrder::memory_order_relaxed))
            return Error::from_string_literal("Transport closed during send");
        long sent = cubit_channel_send(m_end, bytes.data(), bytes.size());
        if (sent < 0) {
            if (sent == CUBIT_CHANNEL_ENDED)
                m_peer_has_ended.store(true, AK::MemoryOrder::memory_order_relaxed);
            return channel_error(sent);
        }
        if (sent == 0) {
            // In slices, so that closing the transport ends the wait.
            int woke = cubit_channel_wait(m_end, CUBIT_CHANNEL_WRITABLE, cubit_channel_now() + SEND_WAIT_SLICE_MS);
            if (woke == CUBIT_CHANNEL_ENDED) {
                m_peer_has_ended.store(true, AK::MemoryOrder::memory_order_relaxed);
                return channel_error(woke);
            }
            // TIMED_OUT (a slice) or room: look again.
            continue;
        }
        bytes = bytes.slice(static_cast<size_t>(sent));
    }
    return {};
}

ErrorOr<void> TransportCuBit::post_message(MessageDataType bytes, Vector<Attachment>& attachments)
{
    VERIFY(bytes.size() <= MAX_MESSAGE_PAYLOAD_SIZE);
    VERIFY(attachments.size() <= MAX_MESSAGE_FD_COUNT);

    MutexLocker locker(m_send_mutex);
    if (!m_end)
        return Error::from_string_literal("Transport is closed");
    TRY(send_mapped_loans_locked());

    Vector<u8> head;
    TRY(head.try_resize(sizeof(FrameHeader) + attachments.size() * sizeof(WireAttachment)));
    FrameHeader header {
        .payload_size = static_cast<u32>(bytes.size()),
        .attachment_count = static_cast<u32>(attachments.size()),
    };
    __builtin_memcpy(head.data(), &header, sizeof header);
    for (size_t i = 0; i < attachments.size(); ++i) {
        auto& attachment = attachments[i];
        WireAttachment record;
        switch (attachment.kind()) {
        case Attachment::Kind::Channel: {
            // This process's end leaves: met at the broker this channel leads to.
            // If it is already met with a remote peer (second-hop transfer of a
            // live transport), bridge it bidirectionally through a fresh channel.
            auto* end = attachment.release_channel();
            cubit_channel_ticket ticket;
            int status = cubit_channel_export(end, m_end, &ticket);
            if (status == CUBIT_CHANNEL_INVALID) {
                auto bridged = TRY(export_channel_relay(end, m_end));
                __builtin_memcpy(record.words, bridged.words, sizeof record.words);
                break;
            }
            if (status != 0) {
                cubit_channel_close(end);
                return channel_error(status);
            }
            __builtin_memcpy(record.words, ticket.words, sizeof record.words);
            break;
        }
        case Attachment::Kind::Ticket:
            __builtin_memcpy(record.words, attachment.ticket().words, sizeof record.words);
            break;
        case Attachment::Kind::Descriptor: {
            void* base = nullptr;
            size_t size = 0;
            u64 received = 0;
            if (!cubit_port_memory_of(attachment.fd(), &base, &size, &received)) {
                struct stat status;
                if (fstat(attachment.fd(), &status) == 0 && (S_ISFIFO(status.st_mode) || S_ISSOCK(status.st_mode))) {
                    // A pipe's read end, or a socket pair's end: pumped into
                    // a channel of its own, and read by the peer as a pipe's
                    // read end (compat/ipc/PipeBridge.cpp). ONE WAY: what the
                    // receiver writes back is not carried (upstream never
                    // writes into either: RequestServer streams a response
                    // body through a socket pair, RequestPipe, and signals
                    // an exported response's end by closing one). A close
                    // crosses both ways.
                    int src_fd = attachment.to_fd();
                    int src_flags = fcntl(src_fd, F_GETFL);
                    u32 wire_flags = (src_flags >= 0 && (src_flags & O_NONBLOCK) != 0)
                        ? PIPE_READER_NONBLOCK
                        : PIPE_READER_NONE;
                    auto ticket = TRY(export_pipe_reader(src_fd, m_end));
                    record.kind = WireKind::PipeReader;
                    record.flags = wire_flags;
                    __builtin_memcpy(record.words, ticket.words, sizeof record.words);
                    break;
                }
                // A regular file open read-only (a font, a file: URL's
                // file): a sealed copy of its bytes crosses as shared
                // memory, and the peer reads it as a sealed memfd.
                int snapshot = cubit_port_memory_snapshot(attachment.fd());
                if (snapshot < 0) {
                    // FIXME: files open for writing (filesystem scopes).
                    dbgln("TransportCuBit: only shared memory, pipes, socket pair ends (one way) and read-only files cross CuBit processes yet");
                    return Error::from_errno(errno);
                }
                // The copy takes the file's place in the message.
                attachment = Attachment::from_fd(snapshot);
                (void)cubit_port_memory_of(attachment.fd(), &base, &size, &received);
            }
            u64 grant = 0;
            u64 flags = SHARED_MEMORY_OWN;
            size_t pages = (size + PAGE_BYTES - 1) / PAGE_BYTES;
            if (pages > 0)
                TRY(wait_until_met());
            if (pages > 0 && received != 0) {
                // Received from another process (the Compositor's backing
                // stores, which the Hub passes to the window; the window's
                // theme, which it passes to WebContent): passed on as a
                // child of that grant, read-only, which the kernel lets no
                // one pass on again. Released once the peer reports it
                // mapped (LoanMapped), or when this transport closes.
                // If the kernel refuses derivation (e.g. a second-hop terminal
                // child grant), fall back to cloning the readable bytes into a
                // fresh forwardable read-only grant so multi-hop IPC succeeds.
                int status = cubit_channel_derive(m_end, received, pages, CUBIT_CHANNEL_SHARE_READ_ONLY, &grant);
                if (status == CUBIT_CHANNEL_REFUSED) {
                    int cloned = cubit_port_memory_clone(attachment.fd());
                    if (cloned >= 0) {
                        attachment = Attachment::from_fd(cloned);
                        (void)cubit_port_memory_of(attachment.fd(), &base, &size, &received);
                        status = cubit_channel_share_forwardable(m_end, base, pages, CUBIT_CHANNEL_SHARE_READ_ONLY, &grant);
                        if (status == 0)
                            cubit_port_memory_keep(attachment.fd());
                    }
                }
                if (status != 0) {
                    dbgln("TransportCuBit: shared memory received from another process could not be passed on ({})", status);
                    return channel_error(status);
                }
                flags = SHARED_MEMORY_READ_ONLY | SHARED_MEMORY_LOANED;
                MutexLocker loans_locker(m_loans_mutex);
                m_loans_sent.set(grant);
            } else if (pages > 0) {
                // This process's own memory, writable for the peer as a
                // memfd is. Forwardable: the peer may pass it on once,
                // read-only, and nobody past that (the kernel's children
                // are terminal), which is what the Hub's place between the
                // Compositor and the window, the window and WebContent, and
                // VideoDecoderServer -> MediaServer -> Compositor need.
                // Mark it loaned so the sender releases its creator handle and
                // Shared_Mems slot once the peer reports it mapped (LoanMapped);
                // otherwise streaming frames (e.g. VideoDecoderServer's 8-slot
                // pool at 30 fps) leaks one kernel CAP_MEMORY per frame until
                // Per_Process_Objects (256) is exhausted after ~8-10 seconds.
                if (int status = cubit_channel_share_forwardable(m_end, base, pages, CUBIT_CHANNEL_SHARE_WRITABLE, &grant); status != 0)
                    return channel_error(status);
                cubit_port_memory_keep(attachment.fd());
                flags = SHARED_MEMORY_OWN | SHARED_MEMORY_LOANED;
                MutexLocker loans_locker(m_loans_mutex);
                m_loans_sent.set(grant);
            }
            record.kind = WireKind::SharedMemory;
            record.words[0] = grant;
            record.words[1] = size;
            record.words[2] = flags;
            break;
        }
        case Attachment::Kind::None:
            return Error::from_errno(EBADF);
        }
        __builtin_memcpy(head.data() + sizeof(FrameHeader) + i * sizeof(WireAttachment), &record, sizeof record);
    }
    attachments.clear();

    // Coalesce header + payload for typical small/medium IPC messages so the
    // peer receives the entire frame in a single channel wakeup instead of two.
    constexpr size_t INLINE_COALESCE_BYTES = 4096;
    if (head.size() + bytes.size() <= INLINE_COALESCE_BYTES) {
        u8 inline_frame[INLINE_COALESCE_BYTES];
        __builtin_memcpy(inline_frame, head.data(), head.size());
        if (!bytes.is_empty())
            __builtin_memcpy(inline_frame + head.size(), bytes.data(), bytes.size());
        TRY(write_all(ReadonlyBytes { inline_frame, head.size() + bytes.size() }));
    } else {
        TRY(write_all(head.span()));
        TRY(write_all(bytes.span()));
    }
    return {};
}

ErrorOr<void> TransportCuBit::wait_until_met()
{
    // A new helper's launch channel meets when the helper takes it: until
    // then bytes may be sent (into this end's own half), memory not. In
    // slices, so that closing the transport ends the wait.
    for (;;) {
        if (!m_end || !m_is_open.load(AK::MemoryOrder::memory_order_relaxed))
            return Error::from_string_literal("Transport closed during send");
        int woke = cubit_channel_wait(m_end, CUBIT_CHANNEL_MET, cubit_channel_now() + SEND_WAIT_SLICE_MS);
        if (woke > 0 && (woke & CUBIT_CHANNEL_MET))
            return {};
        if (woke == CUBIT_CHANNEL_ENDED) {
            m_peer_has_ended.store(true, AK::MemoryOrder::memory_order_relaxed);
            return channel_error(woke);
        }
        if (woke != CUBIT_CHANNEL_TIMED_OUT && woke != CUBIT_CHANNEL_INTERRUPTED)
            return channel_error(woke);
    }
}

void TransportCuBit::release_loan(u64 child)
{
    MutexLocker loans_locker(m_loans_mutex);
    // Only a child this transport passed on: a peer cannot release others.
    if (!m_loans_sent.remove(child)) {
        dbgln("TransportCuBit: the peer reported a child it was not given ({:x}); ignored", child);
        return;
    }
    cubit_channel_unshare(child);
}

// One frame of LoanMapped records (at most MAX_MESSAGE_FD_COUNT), taken
// from m_loans_mapped; empty when there is nothing to report.
static Vector<u8> loan_report_frame(Vector<u64>& mapped)
{
    Vector<u8> frame;
    size_t const count = min(mapped.size(), static_cast<size_t>(MAX_MESSAGE_FD_COUNT));
    if (count == 0)
        return frame;
    frame.resize(sizeof(FrameHeader) + count * sizeof(WireAttachment));
    FrameHeader header { .payload_size = 0, .attachment_count = static_cast<u32>(count) };
    __builtin_memcpy(frame.data(), &header, sizeof header);
    for (size_t i = 0; i < count; ++i) {
        WireAttachment record;
        record.kind = WireKind::LoanMapped;
        record.words[0] = mapped[i];
        __builtin_memcpy(frame.data() + sizeof header + i * sizeof record, &record, sizeof record);
    }
    mapped.remove(0, count);
    return frame;
}

ErrorOr<void> TransportCuBit::send_mapped_loans_locked()
{
    for (;;) {
        Vector<u8> frame;
        {
            MutexLocker loans_locker(m_loans_mutex);
            frame = loan_report_frame(m_loans_mapped);
        }
        if (frame.is_empty())
            return {};
        TRY(write_all(frame.span()));
    }
}

bool TransportCuBit::try_send_mapped_loans()
{
    {
        MutexLocker loans_locker(m_loans_mutex);
        if (m_loans_mapped.is_empty())
            return true;
    }
    // Never wait here: a sender holding the lock may wait for the peer,
    // whose IO thread may be waiting for this one.
    if (!m_send_mutex.try_lock())
        return false;
    ScopeGuard unlock = [this] { m_send_mutex.unlock(); };
    if (!m_end)
        return true;
    for (;;) {
        Vector<u64> taken;
        Vector<u8> frame;
        {
            MutexLocker loans_locker(m_loans_mutex);
            if (m_loans_mapped.is_empty())
                return true;
            taken = m_loans_mapped;
            frame = loan_report_frame(m_loans_mapped);
            long room = cubit_channel_writable(m_end);
            if (room < 0 || static_cast<size_t>(room) < frame.size()) {
                m_loans_mapped = move(taken);
                return false;
            }
        }
        // It fits whole, and only senders holding the lock write: no wait.
        if (write_all(frame.span()).is_error())
            return true;
    }
}

ErrorOr<TransportHandle> TransportCuBit::release_for_transfer()
{
    if (!m_end)
        return Error::from_errno(ENOTCONN);
    m_is_open.store(false, AK::MemoryOrder::memory_order_relaxed);
    m_stopping.store(true, AK::MemoryOrder::memory_order_release);
    cubit_channel_interrupt(m_end);
    if (m_io_thread) {
        (void)m_io_thread->join();
        m_io_thread = nullptr;
    }
    if (m_read_hook_relay)
        m_read_hook_relay->transport = nullptr;
    MutexLocker locker(m_send_mutex);
    if (!m_end)
        return Error::from_errno(ENOTCONN);
    (void)send_mapped_loans_locked();
    auto unprocessed = TRY(ByteBuffer::copy(m_unprocessed_bytes));
    m_unprocessed_bytes.clear();
    return TransportHandle { exchange(m_end, nullptr), move(unprocessed), {} };
}

}
