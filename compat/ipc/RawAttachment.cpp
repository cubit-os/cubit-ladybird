/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Replaces Ladybird's Libraries/LibIPC/RawAttachment.cpp on CuBit
 * (compat/overlay/replacements.txt).
 *
 * Rust's libipc_rust::Attachment on non-Apple Unix holds an OwnedFd (int >= 0)
 * and closes it on Drop. On CuBit an IPC::Attachment can carry a cubit_channel*
 * or a ChannelTicket as well as a descriptor. To cross the C++ <-> Rust FFI
 * boundary without modifying upstream Rust crates, Channel and Ticket
 * attachments are assigned a real libc token fd (read end of a closed pipe,
 * matching compat/cubit/shared-memory.cpp). adopt_raw_attachments restores the
 * original Channel or Ticket and closes the token fd; if Rust drops the
 * OwnedFd without handing it back, __wrap_close calls
 * cubit_port_raw_attachment_close() to clean up the slot and close any
 * unexported cubit_channel*.
 */
#include <LibIPC/Message.h>
#include <LibIPC/RawAttachment.h>
#include <cubit/channels.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>

namespace {

constexpr size_t MAXIMUM_SLOTS = 2048;
constexpr int MAXIMUM_DESCRIPTOR = 65536;

struct RawSlot {
    bool used { false };
    IPC::Attachment::Kind kind { IPC::Attachment::Kind::None };
    cubit_channel* channel { nullptr };
    IPC::ChannelTicket ticket {};
};

pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
RawSlot g_slots[MAXIMUM_SLOTS];
// 0 = not a raw-attachment token; otherwise (slot_index + 1).
uint16_t g_slot_of_fd[MAXIMUM_DESCRIPTOR];

int alloc_token(IPC::Attachment& attachment)
{
    int pipe_ends[2];
    if (pipe2(pipe_ends, O_CLOEXEC) != 0)
        return -1;
    close(pipe_ends[1]);
    int fd = pipe_ends[0];
    if (fd < 0 || fd >= MAXIMUM_DESCRIPTOR) {
        close(fd);
        return -1;
    }

    pthread_mutex_lock(&g_lock);
    int found = -1;
    for (size_t i = 0; i < MAXIMUM_SLOTS; ++i) {
        if (!g_slots[i].used) {
            g_slots[i].used = true;
            g_slots[i].kind = attachment.kind();
            if (attachment.kind() == IPC::Attachment::Kind::Channel) {
                g_slots[i].channel = attachment.release_channel();
                g_slots[i].ticket = {};
            } else {
                g_slots[i].channel = nullptr;
                g_slots[i].ticket = attachment.ticket();
            }
            __atomic_store_n(&g_slot_of_fd[fd], static_cast<uint16_t>(i + 1), __ATOMIC_RELEASE);
            found = static_cast<int>(i);
            break;
        }
    }
    pthread_mutex_unlock(&g_lock);

    if (found < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

bool take_token(int fd, IPC::Attachment& out)
{
    if (fd < 0 || fd >= MAXIMUM_DESCRIPTOR)
        return false;
    if (__atomic_load_n(&g_slot_of_fd[fd], __ATOMIC_ACQUIRE) == 0)
        return false;

    RawSlot taken {};
    pthread_mutex_lock(&g_lock);
    uint16_t entry = g_slot_of_fd[fd];
    if (entry != 0) {
        __atomic_store_n(&g_slot_of_fd[fd], static_cast<uint16_t>(0), __ATOMIC_RELEASE);
        size_t index = static_cast<size_t>(entry - 1);
        taken = g_slots[index];
        g_slots[index] = RawSlot {};
    }
    pthread_mutex_unlock(&g_lock);

    if (!taken.used)
        return false;

    close(fd);
    if (taken.kind == IPC::Attachment::Kind::Channel)
        out = IPC::Attachment::from_channel(taken.channel);
    else if (taken.kind == IPC::Attachment::Kind::Ticket)
        out = IPC::Attachment::from_ticket(taken.ticket);
    return true;
}

}

extern "C" void cubit_port_raw_attachment_close(int fd);
extern "C" void cubit_port_raw_attachment_close(int fd)
{
    if (fd < 0 || fd >= MAXIMUM_DESCRIPTOR)
        return;
    if (__atomic_load_n(&g_slot_of_fd[fd], __ATOMIC_ACQUIRE) == 0)
        return;

    cubit_channel* to_close = nullptr;
    pthread_mutex_lock(&g_lock);
    uint16_t entry = g_slot_of_fd[fd];
    if (entry != 0) {
        __atomic_store_n(&g_slot_of_fd[fd], static_cast<uint16_t>(0), __ATOMIC_RELEASE);
        size_t index = static_cast<size_t>(entry - 1);
        if (g_slots[index].used && g_slots[index].kind == IPC::Attachment::Kind::Channel)
            to_close = g_slots[index].channel;
        g_slots[index] = RawSlot {};
    }
    pthread_mutex_unlock(&g_lock);

    if (to_close)
        cubit_channel_close(to_close);
}

namespace IPC {

Vector<Attachment> adopt_raw_attachments(ReadonlySpan<RawAttachment> raw_attachments)
{
    Vector<Attachment> attachments;
    for (auto const& raw : raw_attachments) {
        Attachment restored;
        if (take_token(raw.value, restored))
            attachments.append(move(restored));
        else
            attachments.append(Attachment::from_fd(raw.value));
    }
    return attachments;
}

Vector<RawAttachment> release_raw_attachments(Vector<Attachment> attachments)
{
    Vector<RawAttachment> raw;
    for (auto& attachment : attachments) {
        switch (attachment.kind()) {
        case Attachment::Kind::Descriptor:
            raw.append({ attachment.to_fd(), 0 });
            break;
        case Attachment::Kind::Channel:
        case Attachment::Kind::Ticket:
            raw.append({ alloc_token(attachment), 0 });
            break;
        case Attachment::Kind::None:
            raw.append({ -1, 0 });
            break;
        }
    }
    return raw;
}

MessageBuffer adopt_encoded_message(ReadonlyBytes bytes, ReadonlySpan<RawAttachment> attachments)
{
    MessageDataType data;
    MUST(data.try_append(bytes.data(), bytes.size()));
    return { move(data), adopt_raw_attachments(attachments) };
}

}
