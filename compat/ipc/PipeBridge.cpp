/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * compat/ipc/PipeBridge.h. Compiled into LibIPC for CuBit builds
 * (compat/cubit-overlay.cmake).
 *
 * Direct channel-backed streaming pipes:
 * - Receiver (import_pipe_reader) returns a native CuBit Channel_Read fd
 *   backed directly by a poll-integrated cubit_channel (no receiver pipe2,
 *   no receiver pump thread, 1 copy straight from the 256 KiB CAP_MEMORY
 *   ring into the caller's read() buffer).
 * - Sender (export_pipe_reader) waits for the winning consumer's 1-byte 'G'
 *   demand signal (preserving cross-site dup() / export_response() handoff),
 *   then promotes the local pipe/socketpair's Ring_Object directly onto the
 *   cubit_channel via cubit_fd_bind_channel() and exits immediately (0 pump
 *   threads during streaming, 1 copy straight from write()/send() into the
 *   256 KiB CAP_MEMORY ring). Only non-local fds (e.g. relaying an imported
 *   Channel_Read fd directly) fall back to the direct read->channel relay.
 */
#include <AK/ByteBuffer.h>
#include <AK/Format.h>
#include <AK/StdLibExtras.h>
#include <LibIPC/PipeBridge.h>
#include <cubit/channels.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

namespace IPC {

namespace {

constexpr size_t RELAY_BYTES = 64 * 1024;
constexpr u64 MEETING_DEADLINE_MS = 30'000;
constexpr int CLOSE_CHECK_MS = 50;

bool peer_ended(cubit_channel* end)
{
    return cubit_channel_wait(end, CUBIT_CHANNEL_READABLE, CUBIT_CHANNEL_NOW) == CUBIT_CHANNEL_ENDED;
}

struct Pump {
    int fd { -1 };
    cubit_channel* end { nullptr };
};

bool start(void* (*body)(void*), Pump* pump)
{
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    pthread_t thread;
    bool started = pthread_create(&thread, &attributes, body, pump) == 0;
    pthread_attr_destroy(&attributes);
    return started;
}

bool send_all(cubit_channel* end, u8 const* bytes, size_t length)
{
    while (length > 0) {
        long sent = cubit_channel_send(end, bytes, length);
        if (sent < 0)
            return false;
        if (sent == 0) {
            if (cubit_channel_wait(end, CUBIT_CHANNEL_WRITABLE, CUBIT_CHANNEL_FOREVER) < 0)
                return false;
            continue;
        }
        bytes += sent;
        length -= static_cast<size_t>(sent);
    }
    return true;
}

void* pipe_to_channel(void* argument)
{
    auto* pump = static_cast<Pump*>(argument);
    bool demanded = false;
    bool met = false;
    u64 const meet_deadline = cubit_channel_now() + MEETING_DEADLINE_MS;
    for (;;) {
        u8 go = 0;
        long got = cubit_channel_receive(pump->end, &go, 1);
        if (got > 0) {
            demanded = true;
            break;
        }
        if (got < 0)
            break;
        if (!met) {
            int waited = cubit_channel_wait(pump->end, CUBIT_CHANNEL_MET | CUBIT_CHANNEL_READABLE, meet_deadline);
            if (waited == CUBIT_CHANNEL_ENDED || waited == CUBIT_CHANNEL_TIMED_OUT || waited < 0)
                break;
            if ((waited & CUBIT_CHANNEL_MET) != 0)
                met = true;
            continue;
        }
        int waited = cubit_channel_wait(pump->end, CUBIT_CHANNEL_READABLE, CUBIT_CHANNEL_FOREVER);
        if (waited == CUBIT_CHANNEL_ENDED || waited < 0)
            break;
    }

    if (demanded) {
        // Fast path: promote a local pipe/socketpair directly onto pump->end.
        // Ownership of pump->end transfers to the Ring_Object; this thread
        // closes its reader fd and exits immediately with zero active pump threads.
        int bound = cubit_fd_bind_channel(pump->fd, pump->end);
        if (bound == 0) {
            close(pump->fd);
            delete pump;
            return nullptr;
        }
        if (bound == -2) {
            // Non-local fd (e.g. relaying an imported Channel_Read fd): direct relay.
            cubit_fd_channel_ensure_started(pump->fd);
            auto* buffer = static_cast<u8*>(malloc(RELAY_BYTES));
            int flags = fcntl(pump->fd, F_GETFL);
            if (flags >= 0)
                (void)fcntl(pump->fd, F_SETFL, flags | O_NONBLOCK);
            for (; buffer;) {
                ssize_t got = read(pump->fd, buffer, RELAY_BYTES);
                if (got > 0) {
                    if (!send_all(pump->end, buffer, static_cast<size_t>(got)))
                        break;
                    continue;
                }
                if (got == 0)
                    break;
                if (errno == EAGAIN) {
                    pollfd watched { pump->fd, POLLIN, 0 };
                    if (poll(&watched, 1, CLOSE_CHECK_MS) == 0 && peer_ended(pump->end))
                        break;
                    continue;
                }
                if (errno != EINTR)
                    break;
            }
            free(buffer);
        }
    }

    close(pump->fd);
    cubit_channel_close(pump->end);
    delete pump;
    return nullptr;
}

}

ErrorOr<ChannelTicket> export_pipe_reader(int fd, cubit_channel* via)
{
    cubit_channel* local = nullptr;
    cubit_channel* remote = nullptr;
    if (cubit_channel_open_poll(&local, &remote) != 0)
        return Error::from_errno(ENOMEM);
    cubit_channel_ticket ticket;
    if (cubit_channel_export(remote, via, &ticket) != 0) {
        cubit_channel_close(remote);
        cubit_channel_close(local);
        return Error::from_errno(ENOTSUP);
    }
    auto* pump = new Pump { fd, local };
    if (!start(pipe_to_channel, pump)) {
        cubit_channel_close(local);
        delete pump;
        return Error::from_errno(EAGAIN);
    }
    ChannelTicket result;
    __builtin_memcpy(result.words, ticket.words, sizeof result.words);
    return result;
}

ErrorOr<int> import_pipe_reader(ChannelTicket const& ticket, PipeBlockingMode blocking_mode)
{
    cubit_channel_ticket t {};
    __builtin_memcpy(t.words, ticket.words, sizeof t.words);
    int flags = O_CLOEXEC | (blocking_mode == PipeBlockingMode::NonBlocking ? O_NONBLOCK : 0);
    int fd = cubit_fd_channel_import(&t, flags);
    if (fd < 0)
        return Error::from_errno(errno != 0 ? errno : ENOMEM);
    return fd;
}

}
