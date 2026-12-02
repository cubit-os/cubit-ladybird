/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ladybird-ipc-peer: LibIPC between two CuBit processes (phase b). Run with
 * no argument, it launches itself ("child") with launch_program and its own
 * Ladybird_Parameters, then over the launch channel's IPC::Transport:
 *   - a message there and back;
 *   - a 3 MiB message (it streams through the 256 KiB ring);
 *   - an IPC::TransportHandle it makes (create_paired) sent down, which the
 *     child turns into a transport and answers on;
 *   - one the child makes sent up, which it turns into a transport;
 *   - an AnonymousBuffer sent down, and one the child passes on to a
 *     process of its own ("grandchild"), read-only, more times than the
 *     kernel lets a grant's children live at once (each is released);
 *   - two threads sending messages with an AnonymousBuffer each at once:
 *     every message reaches the child with its own buffer (an attachment is
 *     carried in its frame's own records, never matched by count);
 *   - the end: it closes, the child sees the transport shut down and exits
 *     with 0, and wait_for_exit says so;
 *   - forged frames from a peer of its own ("forger-short", "forger-grant",
 *     "forger-kind": raw frames on its launch channel, past TransportCuBit):
 *     a frame declaring more attachments than it carries, one naming a grant
 *     the peer never made, and one of an unknown kind. Each is refused: the
 *     transport ends, the message before it was delivered, nothing after.
 * Verdicts go to the kernel console; the last line is
 * LADYBIRD-IPC-PEER: PASS or LADYBIRD-IPC-PEER: FAIL.
 */
#include <AK/ByteBuffer.h>
#include <AK/ByteString.h>
#include <AK/MemoryStream.h>
#include <AK/StringBuilder.h>
#include <cubit/channels.h>
#include <pthread.h>
#include <LibCore/AnonymousBuffer.h>
#include <LibCore/EventLoop.h>
#include <LibCore/MappedFile.h>
#include <LibIPC/Decoder.h>
#include <LibIPC/Encoder.h>
#include <LibIPC/File.h>
#include <unistd.h>
#include <fcntl.h>
#include <LibIPC/Message.h>
#include <LibIPC/Transport.h>
#include <LibIPC/TransportHandle.h>
#include <LibMain/Main.h>
#include <compat/launch/LadybirdLaunch.h>
#include <cubit/debug.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>

namespace {

int failures = 0;
StringView who = "ladybird-ipc-peer"sv;

void say(StringView name, bool ok)
{
    auto line = ByteString::formatted("{}: {} {}\n", who, name, ok ? "PASS" : "FAIL");
    cubit_debug_write(line.characters(), line.length());
    if (!ok)
        ++failures;
}

ErrorOr<void> post(IPC::Transport& transport, ReadonlyBytes bytes, Optional<IPC::TransportHandle> handle = {},
    Optional<Core::AnonymousBuffer> shared = {})
{
    IPC::MessageBuffer buffer;
    IPC::Encoder encoder { buffer };
    TRY(encoder.encode(TRY(ByteBuffer::copy(bytes))));
    TRY(encoder.encode(handle.has_value()));
    if (handle.has_value())
        TRY(encoder.encode(*handle));
    TRY(encoder.encode(shared.has_value()));
    if (shared.has_value())
        TRY(encoder.encode(*shared));
    return buffer.transfer_message(transport);
}

struct Received {
    ByteBuffer bytes;
    Optional<IPC::TransportHandle> handle;
    Optional<Core::AnonymousBuffer> buffer;
    bool malformed { false };
};

Received decode(IPC::Transport::Message& message)
{
    FixedMemoryStream stream { message.bytes.bytes() };
    IPC::Decoder decoder { stream, message.attachments };
    Received received;
    auto bytes = decoder.decode<ByteBuffer>();
    auto has_handle = decoder.decode<bool>();
    if (bytes.is_error() || has_handle.is_error()) {
        received.malformed = true;
        return received;
    }
    received.bytes = bytes.release_value();
    if (has_handle.value()) {
        auto handle = decoder.decode<IPC::TransportHandle>();
        if (handle.is_error())
            received.malformed = true;
        else
            received.handle = handle.release_value();
    }
    auto has_buffer = decoder.decode<bool>();
    if (has_buffer.is_error()) {
        received.malformed = true;
    } else if (has_buffer.value()) {
        auto shared = decoder.decode<Core::AnonymousBuffer>();
        if (shared.is_error())
            received.malformed = true;
        else
            received.buffer = shared.release_value();
    }
    return received;
}

// The next message, waiting for it; empty once the transport has shut down.
Optional<Received> receive(IPC::Transport& transport, Vector<Received>& queue)
{
    for (;;) {
        if (!queue.is_empty()) {
            auto received = queue.take_first();
            if (received.malformed)
                return {};
            return received;
        }
        auto shutdown = transport.read_as_many_messages_as_possible_without_blocking([&](auto&& message) {
            queue.append(decode(message));
        });
        if (!queue.is_empty())
            continue;
        if (shutdown == IPC::Transport::ShouldShutdown::Yes)
            return {};
        transport.wait_until_readable();
    }
}

// The next message's bytes (post's layout), for a message received after
// raw ones; empty at the end.
ByteString receive_raw_text(IPC::Transport& transport)
{
    Vector<Received> queue;
    auto received = receive(transport, queue);
    return received.has_value() ? ByteString { StringView { received->bytes.bytes() } } : ByteString {};
}

// The socket pair case: a response body's size (RequestServer's bodies
// stream through a socket pair), its bytes, and how long a close may take
// to reach the other side.
constexpr size_t SOCKET_BODY_BYTES = 16 * MiB;
constexpr size_t SOCKET_CHUNK_BYTES = 64 * KiB;
constexpr int CLOSE_SIGNAL_LIMIT_MS = 10'000;
constexpr u64 NANOSECONDS_PER_SECOND = 1'000'000'000ULL;
constexpr u64 NANOSECONDS_PER_MICROSECOND = 1'000ULL;
u8 socket_pattern(size_t index) { return static_cast<u8>((index * 31 + 7) & 0xff); }

u64 monotonic_ns()
{
    timespec now {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<u64>(now.tv_sec) * NANOSECONDS_PER_SECOND + static_cast<u64>(now.tv_nsec);
}

// A descriptor as its own raw message (IPC::File).
void send_fd(IPC::Transport& transport, int fd)
{
    IPC::MessageBuffer message;
    IPC::Encoder encoder { message };
    (void)encoder.encode(IPC::File::adopt_fd(fd));
    (void)message.transfer_message(transport);
}

// The next descriptor sent with send_fd (in order), or -1 at the end.
int receive_fd(IPC::Transport& transport)
{
    static Vector<int> pending;
    while (pending.is_empty()) {
        auto shutdown = transport.read_as_many_messages_as_possible_without_blocking([&](auto&& message) {
            FixedMemoryStream stream { message.bytes.bytes() };
            IPC::Decoder decoder { stream, message.attachments };
            if (auto file = decoder.decode<IPC::File>(); !file.is_error())
                pending.append(file.value().take_fd());
        });
        if (!pending.is_empty())
            break;
        if (shutdown == IPC::Transport::ShouldShutdown::Yes)
            return -1;
        transport.wait_until_readable();
    }
    return pending.take_first();
}

// FNV-1a, for a file's bytes on both sides.
constexpr u64 FNV_OFFSET = 1469598103934665603ULL;
constexpr u64 FNV_PRIME = 1099511628211ULL;
u64 hash_of(ReadonlyBytes bytes, u64 hash = FNV_OFFSET)
{
    for (auto byte : bytes) {
        hash ^= byte;
        hash *= FNV_PRIME;
    }
    return hash;
}

// A read-only file's size and hash as "SIZE HASH", read with read() to
// its end and, for the mapped hash, as Core::MappedFile maps it (the font
// service's way); "" when either fails.
ByteString describe_received_file(int fd)
{
    static constexpr size_t CHUNK_BYTES = 64 * KiB;
    struct stat status;
    if (fstat(fd, &status) != 0)
        return {};
    int copy = dup(fd);
    if (copy < 0)
        return {};
    auto mapped = Core::MappedFile::map_from_fd_and_close(copy, "received file"sv);
    if (mapped.is_error())
        return {};
    auto mapped_hash = hash_of(mapped.value()->bytes());
    auto chunk = MUST(ByteBuffer::create_uninitialized(CHUNK_BYTES));
    u64 read_hash = FNV_OFFSET;
    size_t total = 0;
    for (ssize_t n; (n = read(fd, chunk.data(), chunk.size())) != 0;) {
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return {};
        }
        read_hash = hash_of(chunk.bytes().slice(0, static_cast<size_t>(n)), read_hash);
        total += static_cast<size_t>(n);
    }
    if (read_hash != mapped_hash || total != static_cast<size_t>(status.st_size))
        return {};
    return ByteString::formatted("{} {}", total, read_hash);
}

// The same "SIZE HASH" of a file read with pread() alone: the sender's
// side, which reads the file it is about to send as the libc gives it.
ByteString describe_file_read(int fd)
{
    static constexpr size_t CHUNK_BYTES = 64 * KiB;
    auto chunk = MUST(ByteBuffer::create_uninitialized(CHUNK_BYTES));
    u64 hash = FNV_OFFSET;
    size_t total = 0;
    for (ssize_t n; (n = pread(fd, chunk.data(), chunk.size(), static_cast<off_t>(total))) != 0;) {
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return {};
        }
        hash = hash_of(chunk.bytes().slice(0, static_cast<size_t>(n)), hash);
        total += static_cast<size_t>(n);
    }
    return ByteString::formatted("{} {}", total, hash);
}

ByteBuffer pattern(size_t size, u8 seed = 3)
{
    auto bytes = MUST(ByteBuffer::create_uninitialized(size));
    for (size_t i = 0; i < size; ++i)
        bytes[i] = static_cast<u8>((i * 7 + seed) % 251);
    return bytes;
}

// The buffer the child passes on: its size and its bytes' seed.
constexpr size_t FORWARDED_BYTES = 64 * KiB;
constexpr u8 FORWARDED_SEED = 5;
// More than the kernel's children of one grant alive at once
// (Memory_Grants.Loans.Maximum_Children, 16): each must be released.
constexpr size_t FORWARDS = 24;

bool holds_forwarded_pattern(Core::AnonymousBuffer const& buffer)
{
    auto expected = pattern(FORWARDED_BYTES, FORWARDED_SEED);
    auto bytes = buffer.bytes();
    return bytes.size() == expected.size() && __builtin_memcmp(bytes.data(), expected.data(), expected.size()) == 0;
}

// The child's child: checks each buffer passed on to it, answers, and
// lets it go; exits when its launcher closes.
int grandchild()
{
    who = "ladybird-ipc-peer grandchild"sv;
    auto transport_or_error = CuBitPort::take_launch_transport();
    if (transport_or_error.is_error())
        return 1;
    auto transport = transport_or_error.release_value();
    Vector<Received> queue;
    for (;;) {
        auto received = receive(*transport, queue);
        if (!received.has_value())
            break;
        bool intact = received->buffer.has_value() && holds_forwarded_pattern(*received->buffer);
        (void)post(*transport, intact ? "seen"sv.bytes() : "garbled"sv.bytes());
    }
    return 0;
}

// The child's part: a buffer from its parent, passed on to a process of
// its own FORWARDS times; "forwarded N" for the N its child saw whole.
ByteString pass_on(Core::AnonymousBuffer const& buffer)
{
    auto parameters = CuBitPort::own_parameters();
    if (parameters.is_error())
        return "no parameters"sv;
    Vector<ByteString> arguments { "grandchild"sv };
    Vector<CuBitPort::DelegatedPlace> places;
    auto const& icu_data = parameters.value().icu_data;
    if (auto slash = icu_data.find_last('/'); slash.has_value() && *slash > 0)
        places.append({ icu_data.substring(0, *slash), CuBitPort::DelegatedPlace::Access::Read });
    auto launched = CuBitPort::launch_program("ladybird-ipc-peer.app"sv, parameters.value(), arguments.span(), places.span());
    if (launched.is_error())
        return ByteString::formatted("no grandchild: {}", launched.error());
    auto program = launched.release_value();
    Vector<Received> queue;
    size_t seen = 0;
    for (size_t i = 0; i < FORWARDS; ++i) {
        if (auto sent = post(*program.transport, "forwarded"sv.bytes(), {}, buffer); sent.is_error()) {
            dbgln("ladybird-ipc-peer child: passing the buffer on failed: {}", sent.error());
            break;
        }
        auto answer = receive(*program.transport, queue);
        if (!answer.has_value() || StringView { answer->bytes.bytes() } != "seen"sv)
            break;
        ++seen;
    }
    program.transport->close();
    (void)program.process.wait_for_exit();
    return ByteString::formatted("forwarded {}", seen);
}

// The concurrent case: two threads, MESSAGES_PER_SENDER messages each, at
// once; each message's bytes name it ("<sender> <index>"), and so does its
// AnonymousBuffer's content.
constexpr size_t CONCURRENT_SENDERS = 2;
constexpr size_t MESSAGES_PER_SENDER = 32;
constexpr size_t TAG_BUFFER_BYTES = 4096;

ByteString message_tag(size_t sender, size_t index)
{
    return ByteString::formatted("{} {}", sender, index);
}

struct Sender {
    IPC::Transport* transport { nullptr };
    size_t sender { 0 };
    size_t sent { 0 };
};

void* send_tagged(void* argument)
{
    auto& sender = *static_cast<Sender*>(argument);
    for (size_t index = 0; index < MESSAGES_PER_SENDER; ++index) {
        auto tag = message_tag(sender.sender, index);
        auto buffer = Core::AnonymousBuffer::create_with_size(TAG_BUFFER_BYTES);
        if (buffer.is_error())
            break;
        __builtin_memcpy(buffer.value().data<void>(), tag.characters(), tag.length() + 1);
        if (post(*sender.transport, tag.bytes(), {}, buffer.release_value()).is_error())
            break;
        ++sender.sent;
    }
    return nullptr;
}

// The child's side: every message's buffer names the message.
ByteString receive_tagged(IPC::Transport& transport, Vector<Received>& queue)
{
    size_t matched = 0;
    size_t total = 0;
    while (total < CONCURRENT_SENDERS * MESSAGES_PER_SENDER) {
        auto received = receive(transport, queue);
        if (!received.has_value())
            break;
        ++total;
        if (received->buffer.has_value() && received->buffer->size() >= TAG_BUFFER_BYTES) {
            auto const* content = received->buffer->data<char>();
            if (StringView { content, __builtin_strlen(content) } == StringView { received->bytes.bytes() })
                ++matched;
        }
    }
    return ByteString::formatted("{} {}", matched, total);
}

// A forger's frames, as TransportCuBit.cpp lays them out (its FrameHeader
// and WireAttachment): written raw on the launch channel.
struct ForgedHeader {
    u32 payload_size { 0 };
    u32 attachment_count { 0 };
};
struct ForgedAttachment {
    u32 kind { 0 };
    u32 reserved { 0 };
    u64 words[3] { 0, 0, 0 };
};
static_assert(sizeof(ForgedHeader) == 8);
static_assert(sizeof(ForgedAttachment) == 32);
// TransportCuBit.cpp's WireKind::SharedMemory, and a kind it does not know.
constexpr u32 FORGED_SHARED_MEMORY = 2;
constexpr u32 FORGED_UNKNOWN_KIND = 0x7fff;
// A grant word this peer never made (grants are the kernel's, owned by
// their maker: the receiver's map names the peer as owner).
constexpr u64 FORGED_GRANT = 0x5eed'0000'1000;
constexpr size_t FORGED_GRANT_BYTES = 4096;
constexpr u64 FORGER_DEADLINE_MS = 30'000;

ErrorOr<ByteBuffer> encoded_text(StringView text)
{
    IPC::MessageBuffer buffer;
    IPC::Encoder encoder { buffer };
    TRY(encoder.encode(TRY(ByteBuffer::copy(text.bytes()))));
    TRY(encoder.encode(false));
    TRY(encoder.encode(false));
    return ByteBuffer::copy(buffer.data().span());
}

bool send_raw(cubit_channel* end, ReadonlyBytes bytes)
{
    while (!bytes.is_empty()) {
        long sent = cubit_channel_send(end, bytes.data(), bytes.size());
        if (sent < 0)
            return false;
        if (sent == 0 && cubit_channel_wait(end, CUBIT_CHANNEL_WRITABLE, cubit_channel_now() + FORGER_DEADLINE_MS) < 0)
            return false;
        bytes = bytes.slice(static_cast<size_t>(sent));
    }
    return true;
}

bool send_frame(cubit_channel* end, ReadonlySpan<ForgedAttachment> records, u32 declared_records, ReadonlyBytes payload)
{
    ForgedHeader header { .payload_size = static_cast<u32>(payload.size()), .attachment_count = declared_records };
    if (!send_raw(end, { reinterpret_cast<u8 const*>(&header), sizeof header }))
        return false;
    for (auto const& record : records) {
        if (!send_raw(end, { reinterpret_cast<u8 const*>(&record), sizeof record }))
            return false;
    }
    return send_raw(end, payload);
}

// A peer that writes one good frame and then a forged one, and waits for
// its launcher to end the channel.
int forger(StringView mode)
{
    who = "ladybird-ipc-peer forger"sv;
    cubit_channel* end = nullptr;
    if (cubit_channel_launcher(&end, cubit_channel_now() + FORGER_DEADLINE_MS) != 0)
        return 1;
    auto before = encoded_text("before"sv);
    auto after = encoded_text("after"sv);
    if (before.is_error() || after.is_error() || !send_frame(end, {}, 0, before.value().bytes()))
        return 1;
    ForgedAttachment record;
    bool sent = false;
    if (mode == "forger-short"sv) {
        // Two declared, one carried, and the channel ends.
        record.kind = FORGED_SHARED_MEMORY;
        sent = send_frame(end, { &record, 1 }, 2, {});
        cubit_channel_close(end);
        return sent ? 0 : 1;
    }
    if (mode == "forger-grant"sv) {
        record.kind = FORGED_SHARED_MEMORY;
        record.words[0] = FORGED_GRANT;
        record.words[1] = FORGED_GRANT_BYTES;
        sent = send_frame(end, { &record, 1 }, 1, after.value().bytes());
    } else {
        record.kind = FORGED_UNKNOWN_KIND;
        sent = send_frame(end, { &record, 1 }, 1, after.value().bytes());
    }
    // A last good frame, which must not be delivered either.
    sent = sent && send_frame(end, {}, 0, after.value().bytes());
    while (sent && cubit_channel_wait(end, CUBIT_CHANNEL_READABLE, cubit_channel_now() + FORGER_DEADLINE_MS) > 0) {
        u8 discard[64];
        if (cubit_channel_receive(end, discard, sizeof discard) < 0)
            break;
    }
    cubit_channel_close(end);
    return sent ? 0 : 1;
}

// The parent's side of a forger: the good message, then the end, and
// nothing between.
void check_forger(StringView mode, Vector<CuBitPort::DelegatedPlace> const& places)
{
    auto parameters = CuBitPort::own_parameters();
    if (parameters.is_error()) {
        say(ByteString::formatted("reads its own Ladybird_Parameters for a {}", mode), false);
        return;
    }
    Vector<ByteString> arguments { mode };
    auto launched = CuBitPort::launch_program("ladybird-ipc-peer.app"sv, parameters.value(), arguments.span(), places.span());
    if (launched.is_error()) {
        say(ByteString::formatted("launches a {}", mode), false);
        return;
    }
    auto program = launched.release_value();
    auto& transport = *program.transport;
    Vector<ByteString> delivered;
    bool malformed = false;
    bool ended = false;
    auto deadline = MonotonicTime::now() + AK::Duration::from_milliseconds(FORGER_DEADLINE_MS);
    while (!ended && MonotonicTime::now() < deadline) {
        auto shutdown = transport.read_as_many_messages_as_possible_without_blocking([&](auto&& message) {
            auto received = decode(message);
            if (received.malformed)
                malformed = true;
            else
                delivered.append(ByteString { StringView { received.bytes.bytes() } });
        });
        if (shutdown == IPC::Transport::ShouldShutdown::Yes)
            ended = true;
        else
            transport.wait_until_readable(deadline);
    }
    bool refused = ended && !malformed && delivered.size() == 1 && delivered[0] == "before"sv;
    if (!refused)
        dbgln("ladybird-ipc-peer: {}: ended {}, malformed {}, {} delivered", mode, ended, malformed, delivered.size());
    say(ByteString::formatted("{}'s forged frame is refused: the transport ends after the message before it, nothing after", mode), refused);
    transport.close();
    auto code = program.process.wait_for_exit();
    say(ByteString::formatted("the {} exits with 0", mode), !code.is_error() && code.value() == 0);
}

int child()
{
    who = "ladybird-ipc-peer child"sv;
    auto transport_or_error = CuBitPort::take_launch_transport();
    say("takes its launch transport"sv, !transport_or_error.is_error());
    if (transport_or_error.is_error())
        return 1;
    auto transport = transport_or_error.release_value();
    Vector<Received> queue;

    // There and back; the large message, answered with its size.
    if (auto ping = receive(*transport, queue); ping.has_value())
        (void)post(*transport, StringView { ping->bytes.bytes() } == "ping"sv ? "pong"sv.bytes() : "what"sv.bytes());
    if (auto large = receive(*transport, queue); large.has_value()) {
        auto size = ByteString::number(large->bytes == pattern(3 * MiB) ? large->bytes.size() : 0);
        (void)post(*transport, size.bytes());
    }
    // A handle from the parent: answer on the transport it makes.
    if (auto down = receive(*transport, queue); down.has_value() && down->handle.has_value()) {
        auto made = down->handle->create_transport();
        say("makes a transport of the handle its parent sent"sv, !made.is_error());
        if (!made.is_error())
            (void)post(*made.value(), "down"sv.bytes());
    } else {
        say("receives a handle from its parent"sv, false);
    }
    // A handle up: its own end answers once the parent has met it.
    auto paired = IPC::Transport::create_paired();
    say("makes a pair to send up"sv, !paired.is_error());
    if (!paired.is_error()) {
        auto pair = paired.release_value();
        (void)post(*transport, "handle"sv.bytes(), move(pair.remote_handle));
        Vector<Received> up_queue;
        auto from_parent = receive(*pair.local, up_queue);
        say("hears its parent on the channel it sent up"sv, from_parent.has_value() && StringView { from_parent->bytes.bytes() } == "up"sv);
    }
    // Shared memory: check the parent's bytes, write a mark it can see.
    if (auto shared = receive(*transport, queue); shared.has_value() && shared->buffer.has_value()) {
        auto bytes = shared->buffer->bytes();
        auto expected = pattern(64 * KiB);
        bool intact = bytes.size() == expected.size() && __builtin_memcmp(bytes.data(), expected.data(), expected.size()) == 0;
        say("maps the AnonymousBuffer its parent sent, with its bytes"sv, intact);
        shared->buffer->data<u8>()[0] = 0xAB;
        (void)post(*transport, intact ? "mapped"sv.bytes() : "garbled"sv.bytes());
    } else {
        say("receives an AnonymousBuffer from its parent"sv, false);
    }
    // Shared memory passed on: A -> B -> C.
    if (auto forward = receive(*transport, queue); forward.has_value() && forward->buffer.has_value()) {
        auto outcome = pass_on(*forward->buffer);
        say("passes an AnonymousBuffer from its parent on to a child of its own"sv, outcome == ByteString::formatted("forwarded {}", FORWARDS));
        (void)post(*transport, outcome.bytes());
    } else {
        say("receives an AnonymousBuffer to pass on"sv, false);
    }
    // A pipe's read end: everything its writer wrote, then its end.
    {
        bool got_file = false;
        ByteString text;
        for (;;) {
            auto shutdown = transport->read_as_many_messages_as_possible_without_blocking([&](auto&& message) {
                FixedMemoryStream stream { message.bytes.bytes() };
                IPC::Decoder decoder { stream, message.attachments };
                if (auto file = decoder.decode<IPC::File>(); !file.is_error()) {
                    got_file = true;
                    int fd = file.value().take_fd();
                    StringBuilder builder;
                    char chunk[256];
                    for (ssize_t n; (n = read(fd, chunk, sizeof chunk)) != 0;) {
                        if (n < 0) {
                            if (errno == EINTR || errno == EAGAIN)
                                continue;
                            break;
                        }
                        builder.append({ chunk, static_cast<size_t>(n) });
                    }
                    close(fd);
                    text = builder.to_byte_string();
                }
            });
            if (got_file || shutdown == IPC::Transport::ShouldShutdown::Yes)
                break;
            transport->wait_until_readable();
        }
        if (text != "through a pipe"sv)
            dbgln("ladybird-ipc-peer child: the pipe gave {} bytes: '{}' (a file came: {})", text.length(), text, got_file);
        say("reads to its end a pipe its parent sent"sv, got_file && text == "through a pipe"sv);
        (void)post(*transport, text.bytes());
    }
    // A socket pair's end (RequestServer's response body, RequestPipe):
    // every byte its writer wrote, then its end; and one closed here
    // (an exported response's status socket), which its writer must see.
    {
        auto data = receive_fd(*transport);
        size_t count = 0;
        bool intact = data >= 0;
        u64 started_ns = 0;
        if (data >= 0) {
            auto* chunk = static_cast<u8*>(malloc(SOCKET_CHUNK_BYTES));
            for (ssize_t n; chunk && (n = read(data, chunk, SOCKET_CHUNK_BYTES)) != 0;) {
                if (n < 0) {
                    if (errno == EINTR || errno == EAGAIN)
                        continue;
                    intact = false;
                    break;
                }
                if (count == 0)
                    started_ns = monotonic_ns();
                for (ssize_t k = 0; k < n; ++k)
                    intact = intact && chunk[k] == socket_pattern(count + static_cast<size_t>(k));
                count += static_cast<size_t>(n);
            }
            free(chunk);
            close(data);
        }
        u64 elapsed_ns = monotonic_ns() - started_ns;
        say("reads to its end a socket pair's end its parent sent, every byte as written"sv, intact && count == SOCKET_BODY_BYTES);
        auto status = receive_fd(*transport);
        if (status >= 0)
            close(status);
        say("closes a socket pair's end its parent sent"sv, status >= 0);
        auto report = ByteString::formatted("{} {}", count, elapsed_ns / 1'000'000);
        (void)post(*transport, report.bytes());
    }
    // Demand-driven PipeBridge handoff (Request::export_response site-swap
    // regression): receive a dup of a populated socketpair, sleep without
    // reading/polling, close it, then receive the second dup and read 100% of
    // the bytes intact.
    {
        int paused = receive_fd(*transport);
        if (paused >= 0) {
            usleep(50'000);
            close(paused);
        }
        (void)post(*transport, "paused-closed"sv.bytes());
        int handed = receive_fd(*transport);
        StringBuilder received_swap;
        if (handed >= 0) {
            char buf[64];
            for (;;) {
                ssize_t n = read(handed, buf, sizeof buf);
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0)
                    break;
                received_swap.append({ buf, static_cast<size_t>(n) });
            }
            close(handed);
        }
        auto text = received_swap.to_byte_string();
        say("receives an unread dup'd socketpair body intact after discarding the first dup"sv,
            text == "site-swap-body-intact"sv);
        (void)post(*transport, text.bytes());
    }
    // A regular file open read-only (a font, a file: URL's file): its
    // bytes, read and mapped.
    {
        ByteString description;
        bool got_file = false;
        for (;;) {
            auto shutdown = transport->read_as_many_messages_as_possible_without_blocking([&](auto&& message) {
                FixedMemoryStream stream { message.bytes.bytes() };
                IPC::Decoder decoder { stream, message.attachments };
                if (auto file = decoder.decode<IPC::File>(); !file.is_error()) {
                    got_file = true;
                    int fd = file.value().take_fd();
                    description = describe_received_file(fd);
                    close(fd);
                }
            });
            if (got_file || shutdown == IPC::Transport::ShouldShutdown::Yes)
                break;
            transport->wait_until_readable();
        }
        say("reads and maps a read-only file its parent sent"sv, got_file && !description.is_empty());
        (void)post(*transport, description.bytes());
    }
    // Shared memory written through its descriptor and sealed (the Hub's
    // font catalog): its bytes, read and mapped.
    {
        ByteString description;
        bool got_file = false;
        for (;;) {
            auto shutdown = transport->read_as_many_messages_as_possible_without_blocking([&](auto&& message) {
                FixedMemoryStream stream { message.bytes.bytes() };
                IPC::Decoder decoder { stream, message.attachments };
                if (auto file = decoder.decode<IPC::File>(); !file.is_error()) {
                    got_file = true;
                    int fd = file.value().take_fd();
                    description = describe_received_file(fd);
                    close(fd);
                }
            });
            if (got_file || shutdown == IPC::Transport::ShouldShutdown::Yes)
                break;
            transport->wait_until_readable();
        }
        say("reads and maps sealed memory its parent wrote"sv, got_file && !description.is_empty());
        (void)post(*transport, description.bytes());
    }
    // Two senders at once: each message with its own buffer.
    auto tagged = receive_tagged(*transport, queue);
    (void)post(*transport, tagged.bytes());
    // The end.
    auto end = receive(*transport, queue);
    say("sees its launcher close the launch transport"sv, !end.has_value());
    return failures == 0 ? 0 : 1;
}

int parent()
{
    auto parameters = CuBitPort::own_parameters();
    say("reads its own Ladybird_Parameters"sv, !parameters.is_error());
    if (parameters.is_error())
        return 1;
    Vector<ByteString> arguments { "child"sv };
    // The place holding ICU's data, which the child loads at start too.
    Vector<CuBitPort::DelegatedPlace> places;
    auto const& icu_data = parameters.value().icu_data;
    if (auto slash = icu_data.find_last('/'); slash.has_value() && *slash > 0)
        places.append({ icu_data.substring(0, *slash), CuBitPort::DelegatedPlace::Access::Read });
    auto launched = CuBitPort::launch_program("ladybird-ipc-peer.app"sv, parameters.value(), arguments.span(), places.span());
    say("launches itself with launch_program"sv, !launched.is_error());
    if (launched.is_error()) {
        dbgln("launch_program: {}", launched.error());
        return 1;
    }
    auto program = launched.release_value();
    auto& transport = *program.transport;
    Vector<Received> queue;

    (void)post(transport, "ping"sv.bytes());
    auto pong = receive(transport, queue);
    say("a message reaches the child and its answer comes back"sv, pong.has_value() && StringView { pong->bytes.bytes() } == "pong"sv);

    // Timed: from the post until the answer, the message filling the ring
    // about twelve times (each full ring a wait for room).
    auto large = pattern(3 * MiB);
    u64 large_started_ns = monotonic_ns();
    (void)post(transport, large.bytes());
    auto size = receive(transport, queue);
    u64 large_ns = monotonic_ns() - large_started_ns;
    say("3 MiB arrives whole"sv, size.has_value() && StringView { size->bytes.bytes() } == ByteString::number(3 * MiB));
    auto large_time = ByteString::formatted("ladybird-ipc-peer: a 3 MiB message and its answer: {} us\n",
        large_ns / NANOSECONDS_PER_MICROSECOND);
    cubit_debug_write(large_time.characters(), large_time.length());

    auto paired = IPC::Transport::create_paired();
    if (!paired.is_error()) {
        auto pair = paired.release_value();
        (void)post(transport, "handle"sv.bytes(), move(pair.remote_handle));
        Vector<Received> down_queue;
        auto down = receive(*pair.local, down_queue);
        say("a transport handle sent down carries the child's answer"sv, down.has_value() && StringView { down->bytes.bytes() } == "down"sv);
    } else {
        say("makes a pair to send down"sv, false);
    }

    auto up = receive(transport, queue);
    if (up.has_value() && up->handle.has_value()) {
        auto made = up->handle->create_transport();
        say("makes a transport of the handle its child sent up"sv, !made.is_error());
        if (!made.is_error())
            (void)post(*made.value(), "up"sv.bytes());
    } else {
        say("receives a handle from its child"sv, false);
    }

    auto shared = Core::AnonymousBuffer::create_with_size(64 * KiB);
    say("makes an AnonymousBuffer"sv, !shared.is_error());
    if (!shared.is_error()) {
        auto buffer = shared.release_value();
        auto bytes = pattern(64 * KiB);
        __builtin_memcpy(buffer.data<u8>(), bytes.data(), bytes.size());
        (void)post(transport, "buffer"sv.bytes(), {}, buffer);
        auto mapped = receive(transport, queue);
        say("an AnonymousBuffer sent down reaches the child whole"sv, mapped.has_value() && StringView { mapped->bytes.bytes() } == "mapped"sv);
        say("the child's write into it shows here"sv, buffer.data<u8>()[0] == 0xAB);
    }

    auto forwarded = Core::AnonymousBuffer::create_with_size(FORWARDED_BYTES);
    if (!forwarded.is_error()) {
        auto buffer = forwarded.release_value();
        auto bytes = pattern(FORWARDED_BYTES, FORWARDED_SEED);
        __builtin_memcpy(buffer.data<u8>(), bytes.data(), bytes.size());
        (void)post(transport, "forward"sv.bytes(), {}, buffer);
        auto outcome = receive(transport, queue);
        auto expected = ByteString::formatted("forwarded {}", FORWARDS);
        if (outcome.has_value() && StringView { outcome->bytes.bytes() } != expected.view())
            dbgln("ladybird-ipc-peer: the child says '{}'", StringView { outcome->bytes.bytes() });
        say(ByteString::formatted("an AnonymousBuffer the child passes on reaches its own child whole, {} times (each released)", FORWARDS),
            outcome.has_value() && StringView { outcome->bytes.bytes() } == expected.view());
    } else {
        say("makes an AnonymousBuffer to pass on"sv, false);
    }

    int ends[2];
    if (pipe2(ends, O_CLOEXEC) == 0) {
        (void)write(ends[1], "through a pipe", 14);
        close(ends[1]);
        IPC::MessageBuffer message;
        IPC::Encoder encoder { message };
        (void)encoder.encode(IPC::File::adopt_fd(ends[0]));
        (void)message.transfer_message(transport);
        auto echoed = receive_raw_text(transport);
        say("a pipe's read end sent down carries its bytes and its end"sv, echoed == "through a pipe"sv);
    } else {
        say("makes a pipe"sv, false);
    }

    // A socket pair's end sent down: SOCKET_BODY_BYTES written here reach
    // the child as written, then their end; and the child's close of a
    // second one reaches this end (POLLHUP or end of file).
    int data[2];
    int status[2];
    if (socketpair(AF_LOCAL, SOCK_STREAM, 0, data) == 0 && socketpair(AF_LOCAL, SOCK_STREAM, 0, status) == 0) {
        send_fd(transport, data[1]);
        auto* body = static_cast<u8*>(malloc(SOCKET_BODY_BYTES));
        bool written = body != nullptr;
        for (size_t k = 0; body && k < SOCKET_BODY_BYTES; ++k)
            body[k] = socket_pattern(k);
        for (size_t done = 0; body && done < SOCKET_BODY_BYTES;) {
            ssize_t n = write(data[0], body + done, SOCKET_BODY_BYTES - done);
            if (n < 0) {
                if (errno == EINTR || errno == EAGAIN)
                    continue;
                written = false;
                break;
            }
            done += static_cast<size_t>(n);
        }
        free(body);
        close(data[0]);
        send_fd(transport, status[1]);
        pollfd watched { status[0], POLLIN, 0 };
        bool closed = false;
        if (poll(&watched, 1, CLOSE_SIGNAL_LIMIT_MS) > 0) {
            char ignored;
            closed = (watched.revents & POLLHUP) != 0 || read(status[0], &ignored, 1) == 0;
        }
        close(status[0]);
        auto report = receive_raw_text(transport);
        size_t count = 0;
        u64 milliseconds = 0;
        if (auto parts = report.split(' '); parts.size() == 2) {
            count = parts[0].to_number<size_t>().value_or(0);
            milliseconds = parts[1].to_number<u64>().value_or(0);
        }
        say("a socket pair's end sent down carries every byte and its end"sv, written && count == SOCKET_BODY_BYTES);
        say("the child's close of a socket pair's end reaches its writer"sv, closed);
        auto rate = ByteString::formatted("ladybird-ipc-peer: socket pair bridge: {} bytes in {} ms ({} MiB/s)\n",
            count, milliseconds, milliseconds > 0 ? (count / MiB) * 1000 / milliseconds : 0);
        cubit_debug_write(rate.characters(), rate.length());
    } else {
        say("makes two socket pairs"sv, false);
    }

    // Demand-driven PipeBridge handoff (Request::export_response site-swap
    // regression): send dup(reader) to a paused receiver that closes it
    // unread, then send reader itself; the second receiver must see 100% of
    // the written body.
    {
        int swap_pair[2];
        if (socketpair(AF_LOCAL, SOCK_STREAM, 0, swap_pair) == 0) {
            static constexpr StringView swap_body = "site-swap-body-intact"sv;
            (void)write(swap_pair[0], swap_body.characters_without_null_termination(), swap_body.length());
            close(swap_pair[0]);
            int first_dup = dup(swap_pair[1]);
            send_fd(transport, first_dup);
            auto ack = receive_raw_text(transport);
            send_fd(transport, swap_pair[1]);
            auto echoed = receive_raw_text(transport);
            say("a paused unread PipeBridge dup does not drain bytes before export_response handoff"sv,
                ack == "paused-closed"sv && echoed == swap_body);
        } else {
            say("makes a socketpair for site-swap handoff check"sv, false);
        }
    }

    // A regular file open read-only crosses as a sealed copy of its bytes
    // (compat/cubit/shared-memory.cpp, cubit_port_memory_snapshot): ICU's
    // data file, in the place both hold.
    int file = open(icu_data.characters(), O_RDONLY | O_CLOEXEC);
    if (file >= 0) {
        auto expected = describe_file_read(file);
        // Core::MappedFile of a large file, as Ladybird maps fonts, ICU's
        // data and resources (by path: CuBit's libc does not dup a regular
        // file's descriptor, EOPNOTSUPP).
        {
            auto mapped = Core::MappedFile::map(icu_data);
            auto mapped_description = mapped.is_error() ? ByteString::formatted("error: {}", mapped.error())
                                                        : ByteString::formatted("{} {}", mapped.value()->bytes().size(), hash_of(mapped.value()->bytes()));
            if (mapped_description != expected)
                dbgln("ladybird-ipc-peer: the mapped file is '{}', pread reads '{}'", mapped_description, expected);
            say("maps a large file whole (Core::MappedFile)"sv, !expected.is_empty() && mapped_description == expected);
        }
        IPC::MessageBuffer message;
        IPC::Encoder encoder { message };
        (void)encoder.encode(IPC::File::adopt_fd(file));
        auto sent = message.transfer_message(transport);
        say("sends a read-only file"sv, !sent.is_error());
        auto described = receive_raw_text(transport);
        if (described != expected)
            dbgln("ladybird-ipc-peer: the child saw '{}', the file is '{}'", described, expected);
        say("a read-only file sent down reaches the child whole, read and mapped"sv, !expected.is_empty() && described == expected);
    } else {
        say("opens ICU's data file"sv, false);
    }

    // Shared memory written through its descriptor, then sealed, as
    // LibWebView's FontService makes its catalog (anon_create, write,
    // F_ADD_SEALS): write on a memfd (compat/cubit/shared-memory.cpp).
    {
        static constexpr size_t WRITTEN_BYTES = 100 * KiB + 7;
        auto bytes = pattern(WRITTEN_BYTES);
        int memory = memfd_create("written", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        bool written = memory >= 0 && ftruncate(memory, 0) == 0;
        size_t half = WRITTEN_BYTES / 2;
        // Two writes: the second grows it past its size.
        written = written && write(memory, bytes.data(), half) == static_cast<ssize_t>(half)
            && write(memory, bytes.data() + half, WRITTEN_BYTES - half) == static_cast<ssize_t>(WRITTEN_BYTES - half)
            && fcntl(memory, F_ADD_SEALS, F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_WRITE | F_SEAL_SEAL) == 0
            && write(memory, bytes.data(), 1) < 0;
        say("writes shared memory through its descriptor, grows and seals it"sv, written);
        if (written) {
            auto expected = ByteString::formatted("{} {}", WRITTEN_BYTES, hash_of(bytes.bytes()));
            IPC::MessageBuffer message;
            IPC::Encoder encoder { message };
            (void)encoder.encode(IPC::File::adopt_fd(memory));
            (void)message.transfer_message(transport);
            auto described = receive_raw_text(transport);
            if (described != expected)
                dbgln("ladybird-ipc-peer: the child saw '{}', the memory is '{}'", described, expected);
            say("written shared memory sent down reaches the child whole, read and mapped"sv, described == expected);
        }
    }

    // Two threads sending at once, each message with its own buffer.
    {
        Sender senders[CONCURRENT_SENDERS];
        pthread_t threads[CONCURRENT_SENDERS];
        bool started = true;
        for (size_t i = 0; i < CONCURRENT_SENDERS; ++i) {
            senders[i] = { &transport, i, 0 };
            started = started && pthread_create(&threads[i], nullptr, send_tagged, &senders[i]) == 0;
        }
        size_t sent = 0;
        for (size_t i = 0; i < CONCURRENT_SENDERS; ++i) {
            (void)pthread_join(threads[i], nullptr);
            sent += senders[i].sent;
        }
        auto report = receive_raw_text(transport);
        auto expected = ByteString::formatted("{} {}", CONCURRENT_SENDERS * MESSAGES_PER_SENDER, CONCURRENT_SENDERS * MESSAGES_PER_SENDER);
        if (report != expected)
            dbgln("ladybird-ipc-peer: concurrent senders: the child matched '{}' of {} sent", report, sent);
        say("two threads sending at once: every message reaches the child with its own buffer"sv,
            started && sent == CONCURRENT_SENDERS * MESSAGES_PER_SENDER && report == expected);
    }

    transport.close();
    auto code = program.process.wait_for_exit();
    say("the child exits with 0"sv, !code.is_error() && code.value() == 0);

    // Forged frames, each from a forger of its own.
    for (auto mode : { "forger-short"sv, "forger-grant"sv, "forger-kind"sv })
        check_forger(mode, places);
    return failures == 0 ? 0 : 1;
}

}

ErrorOr<int> ladybird_main(Main::Arguments arguments)
{
    Core::EventLoop loop;
    auto mode = arguments.strings.size() > 1 ? arguments.strings[1] : ""sv;
    int result = mode == "child"sv ? child()
        : mode == "grandchild"sv   ? grandchild()
        : mode.starts_with("forger-"sv) ? forger(mode)
                                   : parent();
    if (who == "ladybird-ipc-peer"sv) {
        auto verdict = failures == 0 ? "LADYBIRD-IPC-PEER: PASS\n"sv : "LADYBIRD-IPC-PEER: FAIL\n"sv;
        cubit_debug_write(verdict.characters_without_null_termination(), verdict.length());
    }
    return result;
}
