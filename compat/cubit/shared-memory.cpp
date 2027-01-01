/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Shared memory descriptors for Ladybird on CuBit (Core::AnonymousBuffer's
 * memfd), linked into Ladybird's CuBit programs only (-Wl,--wrap; never
 * into CuBit's libc). CuBit has no memfd: memory crosses processes as a
 * grant to one recipient, over a channel (<cubit/channels.h>
 * cubit_channel_share). Ladybird's code holds a descriptor for its buffer,
 * so this gives it one:
 *
 * - memfd_create returns a token descriptor (the read end of a pipe of this
 *   process, so that the number is the libc's own and nothing else takes
 *   it) that names a region of this process's memory;
 * - ftruncate gives the region its size; read and write move through it
 *   from the descriptor's offset (a write past the end grows it, unless
 *   sealed or mapped); mmap(MAP_SHARED) of the token
 *   returns the region itself, every time; fstat, pread and the memfd
 *   seals (fcntl) answer as Linux does for a sealed memfd; dup,
 *   fcntl(F_DUPFD*) and close count the region's descriptors; the memory goes with the last
 *   descriptor and mapping;
 * - TransportCuBit sends a token as a grant of the region to the
 *   channel's peer (cubit_port_memory_of), and the peer's TransportCuBit
 *   turns the mapped grant into a token of its own
 *   (cubit_port_memory_adopt).
 * - a region this process received is passed on as a read-only child of
 *   its grant (TransportCuBit, cubit_channel_derive), once: the peer's
 *   token for it is read-only, and a mapping of it for writing gets the
 *   read-only pages (a write faults; logged once).
 * - a regular file opened read-only crosses as a snapshot: TransportCuBit
 *   asks for a sealed token holding a copy of its bytes
 *   (cubit_port_memory_snapshot), and the peer reads it as Linux's sealed
 *   memfd reads (read, pread, mmap, fstat). Ladybird sends such files for
 *   fonts (the Hub's font service) and file: URLs (the Hub opens them for
 *   WebContent). A file open for writing does not cross.
 * Every other descriptor goes to the libc unchanged.
 *
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

extern "C" {
int __real_close(int);
int __real_dup(int);
int __real_ftruncate(int, off_t);
int __real_fstat(int, struct stat*);
int __real_fcntl(int, int, ...);
ssize_t __real_pread(int, void*, size_t, off_t);
ssize_t __real_read(int, void*, size_t);
ssize_t __real_write(int, void const*, size_t);
int __real_munmap(void*, size_t);
void* __real_mmap(void*, size_t, int, int, int, off_t);

int __wrap_close(int);
int __wrap_dup(int);
int __wrap_ftruncate(int, off_t);
int __wrap_fstat(int, struct stat*);
int __wrap_fcntl(int, int, ...);
ssize_t __wrap_pread(int, void*, size_t, off_t);
ssize_t __wrap_read(int, void*, size_t);
ssize_t __wrap_write(int, void const*, size_t);
int __wrap_munmap(void*, size_t);
int __wrap_memfd_create(char const*, unsigned);

// For compat/cubit/shared-file-mappings.cpp's mmap wrap: a mapping of a
// token, or MAP_FAILED when the descriptor is not one (*handled false).
void* cubit_port_memory_mmap(size_t length, int protection, int flags, int fd, off_t offset, int* handled);
// For TransportCuBit: the region a token names (1), or 0 when fd is no
// token. *received_grant: the grant this process got the region as (a
// mapping of it), or 0 for its own memory. Sending its own keeps it (it is
// granted from then on).
int cubit_port_memory_of(int fd, void** base, size_t* size, uint64_t* received_grant);
void cubit_port_memory_keep(int fd);
// For TransportCuBit: a sealed token holding a copy of the regular file
// open read-only at fd, or -1 (errno ENOTSUP for any other descriptor).
int cubit_port_memory_snapshot(int fd);
// For TransportCuBit: a fresh sealed token holding a copy of an existing
// shared-memory token's bytes (fallback when the kernel refuses to derive
// a grandchild from a terminal grant).
int cubit_port_memory_clone(int fd);
// A token for a mapped grant of size bytes at base, or -1; read_only: the
// grant was mapped read-only.
int cubit_port_memory_adopt(void* base, size_t size, uint64_t grant, int read_only);
}

// <cubit/channels.h>: gives a received mapping back or closes a channel end.
extern "C" int cubit_channel_unmap(uint64_t grant);
extern "C" void cubit_channel_close(void* end);

extern "C" {
int cubit_port_rust_token_alloc_channel(void* channel);
int cubit_port_rust_token_alloc_attached_channel(void* channel);
int cubit_port_rust_token_alloc_ticket(uint64_t w0, uint64_t w1, uint64_t w2);
int cubit_port_rust_token_take(int fd, void** channel_out, uint64_t* ticket_out);
void cubit_port_rust_token_close(int fd);
}

namespace {

constexpr size_t PAGE = 4096;
// Regions alive at once, and descriptors naming them, in this process.
constexpr size_t MAXIMUM_REGIONS = 4096;
constexpr int MAXIMUM_DESCRIPTOR = 65536;
constexpr int ALL_SEALS = F_SEAL_SEAL | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE;

struct Region {
    bool used { false };
    void* base { nullptr };
    size_t size { 0 };       // as ftruncate set it
    size_t capacity { 0 };   // the bytes allocated (whole pages)
    unsigned descriptors { 0 };
    unsigned mappings { 0 };
    uint64_t grant { 0 };    // received: the grant it maps (0: own memory)
    bool read_only { false }; // received read-only (a child passed on)
    int seals { 0 };
};

pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
Region regions[MAXIMUM_REGIONS];
// For each descriptor number, 1 + the index of the region it names.
uint16_t region_of_descriptor[MAXIMUM_DESCRIPTOR];
// For each token descriptor, where its next read or write starts. (Linux
// shares one offset between a descriptor and its dups; here each has its
// own.)
size_t read_offset_of_descriptor[MAXIMUM_DESCRIPTOR];

struct Locker {
    Locker() { pthread_mutex_lock(&lock); }
    ~Locker() { pthread_mutex_unlock(&lock); }
};

Region* region_for(int fd)
{
    if (fd < 0 || fd >= MAXIMUM_DESCRIPTOR || region_of_descriptor[fd] == 0)
        return nullptr;
    return &regions[region_of_descriptor[fd] - 1];
}

size_t round_to_pages(size_t bytes) { return (bytes + PAGE - 1) / PAGE * PAGE; }

// A fresh token descriptor naming region index, or -1.
int new_token(size_t index)
{
    int pipe_ends[2];
    if (pipe2(pipe_ends, O_CLOEXEC) != 0)
        return -1;
    __real_close(pipe_ends[1]);
    if (pipe_ends[0] >= MAXIMUM_DESCRIPTOR) {
        __real_close(pipe_ends[0]);
        errno = EMFILE;
        return -1;
    }
    region_of_descriptor[pipe_ends[0]] = static_cast<uint16_t>(index + 1);
    read_offset_of_descriptor[pipe_ends[0]] = 0;
    regions[index].descriptors++;
    return pipe_ends[0];
}

int new_region()
{
    for (size_t i = 0; i < MAXIMUM_REGIONS; ++i) {
        if (!regions[i].used) {
            regions[i] = Region {};
            regions[i].used = true;
            return static_cast<int>(i);
        }
    }
    errno = ENFILE;
    return -1;
}

void release_if_unused(Region& region)
{
    if (region.descriptors != 0 || region.mappings != 0)
        return;
    if (region.grant != 0)
        cubit_channel_unmap(region.grant);
    else if (region.base)
        __real_munmap(region.base, region.capacity);
    region = Region {};
}

}

extern "C" int __wrap_memfd_create(char const*, unsigned)
{
    Locker locker;
    int index = new_region();
    if (index < 0)
        return -1;
    int fd = new_token(static_cast<size_t>(index));
    if (fd < 0)
        regions[index] = Region {};
    return fd;
}

extern "C" int __wrap_ftruncate(int fd, off_t length)
{
    {
        Locker locker;
        if (auto* region = region_for(fd)) {
            if (length < 0) {
                errno = EINVAL;
                return -1;
            }
            size_t wanted = static_cast<size_t>(length);
            if (region->grant != 0 || (region->seals & (F_SEAL_GROW | F_SEAL_SHRINK)) || region->mappings != 0) {
                if (wanted == region->size)
                    return 0;
                errno = EPERM;
                return -1;
            }
            size_t capacity = round_to_pages(wanted);
            void* base = nullptr;
            if (capacity > 0) {
                base = __real_mmap(nullptr, capacity, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                if (base == MAP_FAILED)
                    return -1;
            }
            if (region->base) {
                memcpy(base, region->base, region->size < wanted ? region->size : wanted);
                __real_munmap(region->base, region->capacity);
            }
            region->base = base;
            region->size = wanted;
            region->capacity = capacity;
            return 0;
        }
    }
    return __real_ftruncate(fd, length);
}

// A read-only region mapped for writing is said once: Ladybird maps every
// AnonymousBuffer PROT_READ | PROT_WRITE (Core::AnonymousBuffer), also
// where it only reads one (a backing store in the window, the system theme
// in WebContent), so refusing would refuse every one passed on.
bool told_read_only_mapping = false;

extern "C" void* cubit_port_memory_mmap(size_t length, int protection, int flags, int fd, off_t offset, int* handled)
{
    Locker locker;
    auto* region = region_for(fd);
    *handled = region != nullptr;
    if (!region)
        return MAP_FAILED;
    bool const private_immutable_read =
        (flags & MAP_TYPE) == MAP_PRIVATE
        && (protection & PROT_WRITE) == 0
        && (region->read_only || (region->seals & F_SEAL_WRITE) != 0);
    if (((flags & MAP_TYPE) != MAP_SHARED && !private_immutable_read) || (flags & MAP_FIXED) || offset < 0
        || static_cast<size_t>(offset) % PAGE != 0
        || static_cast<size_t>(offset) + length > region->capacity) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    if (region->read_only && (protection & PROT_WRITE) && !told_read_only_mapping) {
        // Named by address, so that a later fault there is easy to place:
        // the kernel's record is "USER-MEMORY-FAULT: pid N address A
        // kind=write-protection", with A in a region like this one.
        told_read_only_mapping = true;
        char note[256];
        int length = snprintf(note, sizeof note,
            "compat: shared memory passed on read-only (%p, %zu bytes; others like it may follow) is mapped for writing: "
            "it stays read-only, and a write there faults (USER-MEMORY-FAULT kind=write-protection)\n",
            region->base, region->capacity);
        if (length > 0)
            (void)write(STDERR_FILENO, note, static_cast<size_t>(length) < sizeof note ? static_cast<size_t>(length) : sizeof note - 1);
    }
    region->mappings++;
    return static_cast<char*>(region->base) + offset;
}

extern "C" int __wrap_munmap(void* address, size_t length)
{
    {
        Locker locker;
        for (auto& region : regions) {
            if (!region.used || region.mappings == 0 || !region.base)
                continue;
            auto start = reinterpret_cast<uintptr_t>(region.base);
            auto at = reinterpret_cast<uintptr_t>(address);
            if (at >= start && at < start + region.capacity) {
                region.mappings--;
                release_if_unused(region);
                return 0;
            }
        }
    }
    return __real_munmap(address, length);
}

// Optional hook provided by LibIPC (compat/ipc/RawAttachment.cpp) to release
// CuBit raw attachment token fds when Rust drops an OwnedFd.
extern "C" void cubit_port_raw_attachment_close(int fd) __attribute__((weak));

extern "C" int __wrap_close(int fd)
{
    if (cubit_port_raw_attachment_close)
        cubit_port_raw_attachment_close(fd);
    cubit_port_rust_token_close(fd);
    {
        Locker locker;
        if (auto* region = region_for(fd)) {
            region_of_descriptor[fd] = 0;
            read_offset_of_descriptor[fd] = 0;
            region->descriptors--;
            release_if_unused(*region);
        }
    }
    return __real_close(fd);
}

extern "C" int __wrap_dup(int fd)
{
    int copy = __real_dup(fd);
    if (copy < 0)
        return copy;
    {
        Locker locker;
        if (fd >= 0 && fd < MAXIMUM_DESCRIPTOR && region_of_descriptor[fd] != 0) {
            if (copy >= MAXIMUM_DESCRIPTOR) {
                __real_close(copy);
                errno = EMFILE;
                return -1;
            }
            region_of_descriptor[copy] = region_of_descriptor[fd];
            read_offset_of_descriptor[copy] = 0;
            regions[region_of_descriptor[fd] - 1].descriptors++;
            return copy;
        }
    }
    return copy;
}

extern "C" int __wrap_fstat(int fd, struct stat* status)
{
    {
        Locker locker;
        if (auto* region = region_for(fd)) {
            memset(status, 0, sizeof *status);
            status->st_mode = S_IFREG | 0600;
            status->st_size = static_cast<off_t>(region->size);
            status->st_blksize = PAGE;
            status->st_nlink = 1;
            return 0;
        }
    }
    return __real_fstat(fd, status);
}

extern "C" int __wrap_fcntl(int fd, int command, ...)
{
    va_list arguments;
    va_start(arguments, command);
    long argument = va_arg(arguments, long);
    va_end(arguments);
    if (command == F_DUPFD || command == F_DUPFD_CLOEXEC) {
        // Core::System::dup: a copy names the same region.
        int copy = __real_fcntl(fd, command, argument);
        if (copy < 0)
            return copy;
        {
            Locker locker;
            if (fd >= 0 && fd < MAXIMUM_DESCRIPTOR && region_of_descriptor[fd] != 0) {
                if (copy >= MAXIMUM_DESCRIPTOR) {
                    __real_close(copy);
                    errno = EMFILE;
                    return -1;
                }
                region_of_descriptor[copy] = region_of_descriptor[fd];
                read_offset_of_descriptor[copy] = 0;
                regions[region_of_descriptor[fd] - 1].descriptors++;
                return copy;
            }
        }
        return copy;
    }
    {
        Locker locker;
        if (auto* region = region_for(fd)) {
            switch (command) {
            case F_GET_SEALS:
                // A received region is as sealed as memory another process owns.
                return region->grant != 0 ? ALL_SEALS : region->seals;
            case F_ADD_SEALS:
                if (region->seals & F_SEAL_SEAL) {
                    errno = EPERM;
                    return -1;
                }
                region->seals |= static_cast<int>(argument) & ALL_SEALS;
                return 0;
            default:
                break;
            }
        }
    }
    return __real_fcntl(fd, command, argument);
}

extern "C" ssize_t __wrap_pread(int fd, void* buffer, size_t count, off_t offset)
{
    {
        Locker locker;
        if (auto* region = region_for(fd)) {
            if (offset < 0) {
                errno = EINVAL;
                return -1;
            }
            if (static_cast<size_t>(offset) >= region->size)
                return 0;
            size_t available = region->size - static_cast<size_t>(offset);
            size_t taken = count < available ? count : available;
            memcpy(buffer, static_cast<char const*>(region->base) + offset, taken);
            return static_cast<ssize_t>(taken);
        }
    }
    return __real_pread(fd, buffer, count, offset);
}

extern "C" ssize_t __wrap_read(int fd, void* buffer, size_t count)
{
    // Every read in the program comes here: one without a token takes no lock.
    if (fd < 0 || fd >= MAXIMUM_DESCRIPTOR || __atomic_load_n(&region_of_descriptor[fd], __ATOMIC_RELAXED) == 0)
        return __real_read(fd, buffer, count);
    {
        Locker locker;
        if (auto* region = region_for(fd)) {
            size_t offset = read_offset_of_descriptor[fd];
            if (offset >= region->size)
                return 0;
            size_t available = region->size - offset;
            size_t taken = count < available ? count : available;
            memcpy(buffer, static_cast<char const*>(region->base) + offset, taken);
            read_offset_of_descriptor[fd] = offset + taken;
            return static_cast<ssize_t>(taken);
        }
    }
    return __real_read(fd, buffer, count);
}

extern "C" ssize_t __wrap_write(int fd, void const* buffer, size_t count)
{
    // Every write in the program comes here: one without a token takes no lock.
    if (fd < 0 || fd >= MAXIMUM_DESCRIPTOR || __atomic_load_n(&region_of_descriptor[fd], __ATOMIC_RELAXED) == 0)
        return __real_write(fd, buffer, count);
    size_t offset = 0;
    {
        Locker locker;
        auto* region = region_for(fd);
        if (!region)
            return __real_write(fd, buffer, count);
        if (region->grant != 0 || (region->seals & F_SEAL_WRITE)) {
            errno = EPERM;
            return -1;
        }
        offset = read_offset_of_descriptor[fd];
        if (offset + count <= region->size) {
            memcpy(static_cast<char*>(region->base) + offset, buffer, count);
            read_offset_of_descriptor[fd] = offset + count;
            return static_cast<ssize_t>(count);
        }
    }
    // Past the end: grow the region first, as a memfd's file grows.
    if (__wrap_ftruncate(fd, static_cast<off_t>(offset + count)) != 0)
        return -1;
    Locker locker;
    auto* region = region_for(fd);
    if (!region || offset + count > region->size) {
        errno = EIO;
        return -1;
    }
    memcpy(static_cast<char*>(region->base) + offset, buffer, count);
    read_offset_of_descriptor[fd] = offset + count;
    return static_cast<ssize_t>(count);
}

extern "C" int cubit_port_memory_snapshot(int fd)
{
    struct stat status;
    if (__real_fstat(fd, &status) != 0)
        return -1;
    int access = __real_fcntl(fd, F_GETFL, 0);
    if (access < 0)
        return -1;
    if (!S_ISREG(status.st_mode) || (access & O_ACCMODE) != O_RDONLY || status.st_size < 0) {
        errno = ENOTSUP;
        return -1;
    }
    size_t size = static_cast<size_t>(status.st_size);
    int token = __wrap_memfd_create("snapshot", 0);
    if (token < 0)
        return -1;
    if (__wrap_ftruncate(token, static_cast<off_t>(size)) != 0) {
        __wrap_close(token);
        return -1;
    }
    void* base = nullptr;
    {
        Locker locker;
        base = region_for(token)->base;
    }
    size_t copied = 0;
    while (copied < size) {
        ssize_t got = __real_pread(fd, static_cast<char*>(base) + copied, size - copied, static_cast<off_t>(copied));
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0) {
            // A file that shrank under the copy, or failed to read.
            if (got == 0)
                errno = EIO;
            __wrap_close(token);
            return -1;
        }
        copied += static_cast<size_t>(got);
    }
    {
        Locker locker;
        region_for(token)->seals = ALL_SEALS;
    }
    return token;
}

extern "C" int cubit_port_memory_clone(int fd)
{
    void const* src_base = nullptr;
    size_t size = 0;
    size_t src_index = 0;
    {
        Locker locker;
        auto* region = region_for(fd);
        if (!region) {
            errno = ENOTSUP;
            return -1;
        }
        src_base = region->base;
        size = region->size;
        src_index = static_cast<size_t>(region_of_descriptor[fd] - 1);
        region->mappings++;
    }
    int token = __wrap_memfd_create("clone", 0);
    if (token >= 0) {
        if (__wrap_ftruncate(token, static_cast<off_t>(size)) != 0) {
            __wrap_close(token);
            token = -1;
        } else {
            void* dst_base = nullptr;
            {
                Locker locker;
                dst_base = region_for(token)->base;
            }
            if (size > 0 && src_base && dst_base)
                memcpy(dst_base, src_base, size);
            {
                Locker locker;
                region_for(token)->seals = ALL_SEALS;
            }
        }
    }
    {
        Locker locker;
        regions[src_index].mappings--;
        release_if_unused(regions[src_index]);
    }
    return token;
}

extern "C" int cubit_port_memory_of(int fd, void** base, size_t* size, uint64_t* received_grant)
{
    Locker locker;
    auto* region = region_for(fd);
    if (!region)
        return 0;
    *base = region->base;
    *size = region->size;
    *received_grant = region->grant;
    return 1;
}

extern "C" int cubit_port_memory_adopt(void* base, size_t size, uint64_t grant, int read_only)
{
    Locker locker;
    int index = new_region();
    if (index < 0)
        return -1;
    regions[index].base = base;
    regions[index].size = size;
    regions[index].capacity = round_to_pages(size);
    regions[index].grant = grant;
    regions[index].read_only = read_only != 0;
    regions[index].seals = ALL_SEALS;
    int fd = new_token(static_cast<size_t>(index));
    if (fd < 0)
        regions[index] = Region {};
    return fd;
}

extern "C" void cubit_port_memory_keep(int)
{
    // Kernel CAP_MEMORY (Wrap_Owned_Label -> buildPinned) pins every physical
    // frame via Frame_Pins for the lifetime of the CAP_MEMORY object and all
    // peer mappings, so the sender can safely unmap its own owned region as
    // soon as its local descriptors and mappings drop; Frame_Pins defers
    // reclamation until the last peer calls cubit_channel_unmap().
}

// ---- Process-global token table for Rust <-> C++ CuBit channel / ticket handoff ----
// Kept in one C++ translation unit (shared-memory.cpp) rather than inside
// libipc_rust because Ladybird links multiple independent Rust staticlibs
// (libgfx_rust, libweb_rust, compositor_core, hub_service, ...) into one
// process; a Rust `static` would be duplicated per staticlib.

namespace {

constexpr size_t MAXIMUM_RUST_TOKENS = 4096;

enum class RustTokenKind : uint8_t {
    Empty = 0,
    Channel = 1,
    Ticket = 2,
    AttachedChannel = 3,
};

struct RustToken {
    RustTokenKind kind { RustTokenKind::Empty };
    void* channel { nullptr };
    uint64_t ticket[3] { 0, 0, 0 };
};

pthread_mutex_t rust_token_lock = PTHREAD_MUTEX_INITIALIZER;
RustToken rust_tokens[MAXIMUM_RUST_TOKENS];
uint16_t rust_token_of_fd[MAXIMUM_DESCRIPTOR];

struct RustTokenLocker {
    RustTokenLocker() { pthread_mutex_lock(&rust_token_lock); }
    ~RustTokenLocker() { pthread_mutex_unlock(&rust_token_lock); }
};

int alloc_rust_token(RustToken entry)
{
    int pipe_ends[2];
    if (pipe2(pipe_ends, O_CLOEXEC) != 0) {
        if (entry.channel)
            cubit_channel_close(entry.channel);
        return -1;
    }
    __real_close(pipe_ends[1]);
    int fd = pipe_ends[0];
    if (fd < 0 || fd >= MAXIMUM_DESCRIPTOR) {
        __real_close(fd);
        if (entry.channel)
            cubit_channel_close(entry.channel);
        errno = EMFILE;
        return -1;
    }
    RustTokenLocker locker;
    for (size_t i = 0; i < MAXIMUM_RUST_TOKENS; ++i) {
        if (rust_tokens[i].kind == RustTokenKind::Empty) {
            rust_tokens[i] = entry;
            rust_token_of_fd[fd] = static_cast<uint16_t>(i + 1);
            return fd;
        }
    }
    __real_close(fd);
    if (entry.channel)
        cubit_channel_close(entry.channel);
    errno = ENFILE;
    return -1;
}

}

extern "C" int cubit_port_rust_token_alloc_channel(void* channel)
{
    if (!channel) {
        errno = EINVAL;
        return -1;
    }
    RustToken entry {};
    entry.kind = RustTokenKind::Channel;
    entry.channel = channel;
    return alloc_rust_token(entry);
}

extern "C" int cubit_port_rust_token_alloc_attached_channel(void* channel)
{
    if (!channel) {
        errno = EINVAL;
        return -1;
    }
    RustToken entry {};
    entry.kind = RustTokenKind::AttachedChannel;
    entry.channel = channel;
    return alloc_rust_token(entry);
}

extern "C" int cubit_port_rust_token_alloc_ticket(uint64_t w0, uint64_t w1, uint64_t w2)
{
    RustToken entry {};
    entry.kind = RustTokenKind::Ticket;
    entry.ticket[0] = w0;
    entry.ticket[1] = w1;
    entry.ticket[2] = w2;
    return alloc_rust_token(entry);
}

extern "C" int cubit_port_rust_token_take(int fd, void** channel_out, uint64_t* ticket_out)
{
    if (fd < 0 || fd >= MAXIMUM_DESCRIPTOR)
        return 0;
    RustToken entry {};
    {
        RustTokenLocker locker;
        uint16_t slot = rust_token_of_fd[fd];
        if (slot == 0)
            return 0;
        rust_token_of_fd[fd] = 0;
        entry = rust_tokens[slot - 1];
        rust_tokens[slot - 1] = RustToken {};
    }
    if (entry.kind == RustTokenKind::Channel || entry.kind == RustTokenKind::AttachedChannel) {
        if (channel_out)
            *channel_out = entry.channel;
        return static_cast<int>(entry.kind);
    }
    if (entry.kind == RustTokenKind::Ticket) {
        if (ticket_out) {
            ticket_out[0] = entry.ticket[0];
            ticket_out[1] = entry.ticket[1];
            ticket_out[2] = entry.ticket[2];
        }
        return static_cast<int>(entry.kind);
    }
    return 0;
}

extern "C" void cubit_port_rust_token_close(int fd)
{
    if (fd < 0 || fd >= MAXIMUM_DESCRIPTOR)
        return;
    void* channel_to_close = nullptr;
    {
        RustTokenLocker locker;
        uint16_t slot = rust_token_of_fd[fd];
        if (slot == 0)
            return;
        rust_token_of_fd[fd] = 0;
        auto& entry = rust_tokens[slot - 1];
        if (entry.kind == RustTokenKind::Channel || entry.kind == RustTokenKind::AttachedChannel)
            channel_to_close = entry.channel;
        entry = RustToken {};
    }
    if (channel_to_close)
        cubit_channel_close(channel_to_close);
}
