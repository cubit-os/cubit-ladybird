/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Replaces Libraries/LibIPC/Rust/src/transport_socket.rs on CuBit
 * (compat/overlay/replacements.txt).
 *
 * Pure-Rust IPC transport over CuBit channels (<cubit/channels.h>),
 * wire-compatible with compat/ipc/TransportCuBit.cpp so pure-Rust services
 * (RequestServer) and C++ services (Hub, WebContent, Compositor, ...) speak
 * the exact same framed channel protocol without Unix domain sockets,
 * SCM_RIGHTS, epoll, or eventfd.
 *
 * Wire frame format (identical to TransportCuBit.cpp):
 *   FrameHeader      { payload_size: u32, attachment_count: u32 }  (8 bytes, LE)
 *   WireAttachment[] { kind: u32, flags: u32, words: [u64; 3] }    (32 bytes each, LE)
 *   payload          [u8; payload_size]
 */

#![allow(unsafe_code)]

use std::collections::{HashMap, HashSet};
use std::ffi::{c_int, c_long, c_uint, c_void};
use std::io;
use std::os::fd::{AsRawFd, FromRawFd, IntoRawFd, OwnedFd, RawFd};
use std::os::unix::net::UnixStream;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::thread::JoinHandle;

use ak::time::MonotonicTime;

use crate::attachment::Attachment;
pub use crate::receive_queue::{PayloadBytes, ReceivedMessage};
use crate::transport::{
    ArrivalListener, Inbox, IncomingMessageObserver, OutgoingPayload, lock,
};
use crate::{MAX_MESSAGE_ATTACHMENT_COUNT, MAX_MESSAGE_PAYLOAD_SIZE};

// ---- <cubit/channels.h> and compat/cubit/shared-memory.cpp FFI ----

#[repr(C)]
pub struct CubitChannel {
    _private: [u8; 0],
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct CubitChannelTicket {
    words: [u64; 3],
}

const CUBIT_CHANNEL_ENDED: c_int = -1;
const CUBIT_CHANNEL_NO_MEMORY: c_int = -2;
const CUBIT_CHANNEL_REFUSED: c_int = -3;
const CUBIT_CHANNEL_TIMED_OUT: c_int = -4;
const CUBIT_CHANNEL_NO_LAUNCHER: c_int = -5;
const CUBIT_CHANNEL_NOT_HERE: c_int = -6;
const CUBIT_CHANNEL_INVALID: c_int = -7;
const CUBIT_CHANNEL_INTERRUPTED: c_int = -8;

const CUBIT_CHANNEL_NOW: u64 = 0;
const CUBIT_CHANNEL_FOREVER: u64 = u64::MAX;

const CUBIT_CHANNEL_READABLE: c_uint = 1;
const CUBIT_CHANNEL_WRITABLE: c_uint = 2;
const CUBIT_CHANNEL_MET: c_uint = 4;

const CUBIT_CHANNEL_SHARE_READ_ONLY: c_int = 0;
const CUBIT_CHANNEL_SHARE_WRITABLE: c_int = 1;

unsafe extern "C" {
    fn cubit_channel_now() -> u64;
    fn cubit_channel_open(local: *mut *mut CubitChannel, remote: *mut *mut CubitChannel) -> c_int;
    fn cubit_channel_open_poll(local: *mut *mut CubitChannel, remote: *mut *mut CubitChannel) -> c_int;
    fn cubit_channel_attach(remote: *mut CubitChannel) -> c_int;
    fn cubit_channel_export(
        remote: *mut CubitChannel,
        via: *const CubitChannel,
        ticket: *mut CubitChannelTicket,
    ) -> c_int;
    fn cubit_channel_import(
        ticket: *const CubitChannelTicket,
        end: *mut *mut CubitChannel,
        deadline: u64,
    ) -> c_int;
    fn cubit_channel_launcher(end: *mut *mut CubitChannel, deadline: u64) -> c_int;
    fn cubit_channel_send(end: *mut CubitChannel, bytes: *const c_void, length: usize) -> c_long;
    fn cubit_channel_receive(end: *mut CubitChannel, bytes: *mut c_void, maximum: usize) -> c_long;
    fn cubit_channel_writable(end: *mut CubitChannel) -> c_long;
    fn cubit_channel_wait(end: *mut CubitChannel, events: c_uint, deadline: u64) -> c_int;
    fn cubit_channel_interrupt(end: *mut CubitChannel);
    fn cubit_channel_close(end: *mut CubitChannel);
    fn cubit_channel_share_forwardable(
        end: *mut CubitChannel,
        address: *mut c_void,
        pages: usize,
        writable: c_int,
        grant: *mut u64,
    ) -> c_int;
    fn cubit_channel_derive(
        end: *mut CubitChannel,
        received: u64,
        pages: usize,
        writable: c_int,
        child: *mut u64,
    ) -> c_int;
    fn cubit_channel_map(
        end: *mut CubitChannel,
        grant: u64,
        pages: usize,
        writable: c_int,
        address: *mut *mut c_void,
    ) -> c_int;
    fn cubit_channel_unmap(grant: u64) -> c_int;
    fn cubit_channel_unshare(grant: u64) -> c_int;
    fn cubit_fd_channel_import(ticket: *const CubitChannelTicket, flags: c_int) -> c_int;
    fn cubit_fd_bind_channel(reader_fd: c_int, local: *mut CubitChannel) -> c_int;
    fn cubit_fd_channel_ensure_started(fd: c_int);

    // compat/cubit/shared-memory.cpp (linked into every CuBit program).
    fn cubit_port_memory_of(
        fd: c_int,
        base: *mut *mut c_void,
        size: *mut usize,
        received_grant: *mut u64,
    ) -> c_int;
    fn cubit_port_memory_keep(fd: c_int);
    fn cubit_port_memory_adopt(base: *mut c_void, size: usize, grant: u64, read_only: c_int) -> c_int;
    fn cubit_port_memory_snapshot(fd: c_int) -> c_int;
    fn cubit_port_memory_clone(fd: c_int) -> c_int;
}

// ---- Wire constants (matching compat/ipc/TransportCuBit.cpp) ----

const FRAME_HEADER_BYTES: usize = 8;
const WIRE_ATTACHMENT_BYTES: usize = 32;

const WIRE_KIND_TICKET: u32 = 1;
const WIRE_KIND_SHARED_MEMORY: u32 = 2;
const WIRE_KIND_PIPE_READER: u32 = 3;
const WIRE_KIND_LOAN_MAPPED: u32 = 4;

const SHARED_MEMORY_OWN: u64 = 0;
const SHARED_MEMORY_READ_ONLY: u64 = 1;
const SHARED_MEMORY_LOANED: u64 = 2;
const SHARED_MEMORY_KNOWN_FLAGS: u64 = SHARED_MEMORY_READ_ONLY | SHARED_MEMORY_LOANED;

const PIPE_READER_NONE: u32 = 0;
const PIPE_READER_NONBLOCK: u32 = 1;
const PIPE_READER_KNOWN_FLAGS: u32 = PIPE_READER_NONBLOCK;

const PAGE_BYTES: usize = 4096;
const SEND_WAIT_SLICE_MS: u64 = 100;
const READ_CHUNK_BYTES: usize = 64 * 1024;
const LAUNCH_DEADLINE_MS: u64 = 30_000;
const IMPORT_DEADLINE_MS: u64 = 10_000;
const PIPE_MEETING_DEADLINE_MS: u64 = 30_000;
const PIPE_CLOSE_CHECK_MS: c_int = 50;

const MAX_UNPROCESSED_BYTES: usize =
    FRAME_HEADER_BYTES + MAX_MESSAGE_ATTACHMENT_COUNT * WIRE_ATTACHMENT_BYTES + MAX_MESSAGE_PAYLOAD_SIZE;

fn channel_error(status: c_long) -> io::Error {
    let errno = match status as c_int {
        CUBIT_CHANNEL_ENDED => libc::EPIPE,
        CUBIT_CHANNEL_NO_MEMORY => libc::ENOMEM,
        CUBIT_CHANNEL_TIMED_OUT => libc::ETIMEDOUT,
        CUBIT_CHANNEL_INTERRUPTED => libc::EINTR,
        CUBIT_CHANNEL_NOT_HERE | CUBIT_CHANNEL_NO_LAUNCHER => libc::ENOTSUP,
        _ => libc::EINVAL,
    };
    io::Error::from_raw_os_error(errno)
}

#[derive(Clone, Copy)]
struct ChannelPtr(*mut CubitChannel);

// SAFETY: A cubit_channel supports concurrent reader + writer and any-thread
// interrupt; ownership and closing are serialized under send_mutex after the
// IO thread has joined.
unsafe impl Send for ChannelPtr {}
unsafe impl Sync for ChannelPtr {}

// ---- Token table mapping CuBit Channel / Ticket attachments onto OwnedFd ----

enum TokenEntry {
    Channel(ChannelPtr),
    AttachedChannel(ChannelPtr),
    Ticket([u64; 3]),
}

static TOKENS: OnceLock<Mutex<HashMap<RawFd, TokenEntry>>> = OnceLock::new();
static TOKEN_COUNT: AtomicUsize = AtomicUsize::new(0);

fn tokens() -> &'static Mutex<HashMap<RawFd, TokenEntry>> {
    TOKENS.get_or_init(|| Mutex::new(HashMap::new()))
}

fn alloc_token(entry: TokenEntry) -> io::Result<OwnedFd> {
    let mut fds = [-1 as c_int; 2];
    if unsafe { libc::pipe2(fds.as_mut_ptr(), libc::O_CLOEXEC) } != 0 {
        if let TokenEntry::Channel(ch) | TokenEntry::AttachedChannel(ch) = entry {
            unsafe { cubit_channel_close(ch.0) };
        }
        return Err(io::Error::last_os_error());
    }
    unsafe { libc::close(fds[1]) };
    let fd = fds[0];
    {
        let mut map = lock(tokens());
        map.insert(fd, entry);
        TOKEN_COUNT.fetch_add(1, Ordering::Release);
    }
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

fn take_token(fd: OwnedFd) -> Result<TokenEntry, OwnedFd> {
    if TOKEN_COUNT.load(Ordering::Acquire) == 0 {
        return Err(fd);
    }
    let raw = fd.as_raw_fd();
    let removed = {
        let mut map = lock(tokens());
        let entry = map.remove(&raw);
        if entry.is_some() {
            TOKEN_COUNT.fetch_sub(1, Ordering::Release);
        }
        entry
    };
    match removed {
        Some(entry) => {
            // Entry already removed from the map, so dropping `fd` simply closes the token pipe fd.
            drop(fd);
            Ok(entry)
        }
        None => Err(fd),
    }
}

/// Weakly invoked by compat/ipc/TransportHandle.cpp when Rust hands a
/// `LadybirdIPCTransportHandle` back to C++ (`transport_handle_from_ffi`).
/// Returns 1 if `fd` was a channel token (`*channel_out` populated), 2 if it
/// was a ticket token (`ticket_out[0..3]` populated), or 0 if not a token.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn cubit_port_rust_token_take(
    fd: c_int,
    channel_out: *mut *mut CubitChannel,
    ticket_out: *mut u64,
) -> c_int {
    if fd < 0 || TOKEN_COUNT.load(Ordering::Acquire) == 0 {
        return 0;
    }
    let Some(table) = TOKENS.get() else {
        return 0;
    };
    let removed = {
        let mut map = lock(table);
        let entry = map.remove(&fd);
        if entry.is_some() {
            TOKEN_COUNT.fetch_sub(1, Ordering::Release);
        }
        entry
    };
    match removed {
        Some(TokenEntry::Channel(ch) | TokenEntry::AttachedChannel(ch)) => {
            if !channel_out.is_null() {
                unsafe { *channel_out = ch.0 };
            }
            1
        }
        Some(TokenEntry::Ticket(words)) => {
            if !ticket_out.is_null() {
                unsafe {
                    *ticket_out.add(0) = words[0];
                    *ticket_out.add(1) = words[1];
                    *ticket_out.add(2) = words[2];
                }
            }
            2
        }
        None => 0,
    }
}

/// Weakly invoked by compat/cubit/shared-memory.cpp's `__wrap_close` so a
/// dropped Rust `OwnedFd` holding an unconsumed channel/ticket token never
/// leaks its `cubit_channel*`.
#[unsafe(no_mangle)]
pub extern "C" fn cubit_port_rust_token_close(fd: c_int) {
    if fd < 0 || TOKEN_COUNT.load(Ordering::Acquire) == 0 {
        return;
    }
    let Some(table) = TOKENS.get() else {
        return;
    };
    let removed = {
        let mut map = lock(table);
        let entry = map.remove(&fd);
        if entry.is_some() {
            TOKEN_COUNT.fetch_sub(1, Ordering::Release);
        }
        entry
    };
    if let Some(TokenEntry::Channel(ch) | TokenEntry::AttachedChannel(ch)) = removed {
        unsafe { cubit_channel_close(ch.0) };
    }
}

/// Allocates a Rust token fd wrapping a `cubit_channel*` for `TransportHandle::hand_over_to_rust`.
#[unsafe(no_mangle)]
pub extern "C" fn cubit_port_rust_token_alloc_channel(channel: *mut CubitChannel) -> c_int {
    if channel.is_null() {
        return -1;
    }
    match alloc_token(TokenEntry::Channel(ChannelPtr(channel))) {
        Ok(fd) => fd.into_raw_fd(),
        Err(_) => -1,
    }
}

/// Allocates a Rust token fd wrapping a 3-word channel ticket for `TransportHandle::hand_over_to_rust`.
#[unsafe(no_mangle)]
pub extern "C" fn cubit_port_rust_token_alloc_ticket(w0: u64, w1: u64, w2: u64) -> c_int {
    match alloc_token(TokenEntry::Ticket([w0, w1, w2])) {
        Ok(fd) => fd.into_raw_fd(),
        Err(_) => -1,
    }
}

// ---- Bidirectional channel relay for second-hop live channel transfer ----

struct ChannelRelay {
    a: ChannelPtr,
    b: ChannelPtr,
    stopping: AtomicBool,
    refs: AtomicUsize,
}

fn relay_write_all(dst: *mut CubitChannel, mut data: &[u8], stopping: &AtomicBool) -> bool {
    while !data.is_empty() {
        if stopping.load(Ordering::Acquire) {
            return false;
        }
        let sent = unsafe { cubit_channel_send(dst, data.as_ptr().cast(), data.len()) };
        if sent < 0 {
            return false;
        }
        if sent == 0 {
            let deadline = unsafe { cubit_channel_now() }.saturating_add(SEND_WAIT_SLICE_MS);
            let woke = unsafe { cubit_channel_wait(dst, CUBIT_CHANNEL_WRITABLE, deadline) };
            if woke == CUBIT_CHANNEL_ENDED
                || (woke < 0 && woke != CUBIT_CHANNEL_TIMED_OUT && woke != CUBIT_CHANNEL_INTERRUPTED)
            {
                return false;
            }
            continue;
        }
        data = &data[sent as usize..];
    }
    true
}

fn run_relay_side(relay: Arc<ChannelRelay>, forward: bool) {
    let src = if forward { relay.a.0 } else { relay.b.0 };
    let dst = if forward { relay.b.0 } else { relay.a.0 };
    let mut buf = vec![0u8; READ_CHUNK_BYTES];
    loop {
        if relay.stopping.load(Ordering::Acquire) {
            break;
        }
        let got = unsafe { cubit_channel_receive(src, buf.as_mut_ptr().cast(), buf.len()) };
        if got > 0 {
            if !relay_write_all(dst, &buf[..got as usize], &relay.stopping) {
                break;
            }
            continue;
        }
        if got < 0 {
            break;
        }
        let woke = unsafe { cubit_channel_wait(src, CUBIT_CHANNEL_READABLE, CUBIT_CHANNEL_FOREVER) };
        if woke == CUBIT_CHANNEL_ENDED || (woke < 0 && woke != CUBIT_CHANNEL_INTERRUPTED) {
            break;
        }
    }
    relay.stopping.store(true, Ordering::Release);
    unsafe { cubit_channel_interrupt(dst) };
    if relay.refs.fetch_sub(1, Ordering::AcqRel) == 1 {
        unsafe {
            cubit_channel_close(relay.a.0);
            cubit_channel_close(relay.b.0);
        }
    }
}

fn export_channel_relay(existing: *mut CubitChannel, via: *const CubitChannel) -> io::Result<[u64; 3]> {
    let mut local: *mut CubitChannel = std::ptr::null_mut();
    let mut remote: *mut CubitChannel = std::ptr::null_mut();
    let status = unsafe { cubit_channel_open(&raw mut local, &raw mut remote) };
    if status != 0 {
        unsafe { cubit_channel_close(existing) };
        return Err(channel_error(status as c_long));
    }
    let mut ticket = CubitChannelTicket::default();
    let status = unsafe { cubit_channel_export(remote, via, &raw mut ticket) };
    if status != 0 {
        unsafe {
            cubit_channel_close(remote);
            cubit_channel_close(local);
            cubit_channel_close(existing);
        }
        return Err(channel_error(status as c_long));
    }
    let relay = Arc::new(ChannelRelay {
        a: ChannelPtr(existing),
        b: ChannelPtr(local),
        stopping: AtomicBool::new(false),
        refs: AtomicUsize::new(2),
    });
    let r1 = Arc::clone(&relay);
    let t1 = std::thread::Builder::new()
        .name("IPC relay".to_owned())
        .spawn(move || run_relay_side(r1, true));
    if t1.is_err() {
        unsafe {
            cubit_channel_close(existing);
            cubit_channel_close(local);
        }
        return Err(io::Error::from_raw_os_error(libc::EAGAIN));
    }
    let r2 = Arc::clone(&relay);
    let t2 = std::thread::Builder::new()
        .name("IPC relay".to_owned())
        .spawn(move || run_relay_side(r2, false));
    if t2.is_err() {
        relay.stopping.store(true, Ordering::Release);
        unsafe { cubit_channel_interrupt(existing) };
        if relay.refs.fetch_sub(1, Ordering::AcqRel) == 1 {
            unsafe {
                cubit_channel_close(relay.a.0);
                cubit_channel_close(relay.b.0);
            }
        }
        return Err(io::Error::from_raw_os_error(libc::EAGAIN));
    }
    Ok(ticket.words)
}

// ---- Direct channel-backed streaming pipes (matching compat/ipc/PipeBridge.cpp) ----

fn pipe_send_all(end: *mut CubitChannel, mut bytes: &[u8]) -> bool {
    while !bytes.is_empty() {
        let sent = unsafe { cubit_channel_send(end, bytes.as_ptr().cast(), bytes.len()) };
        if sent < 0 {
            return false;
        }
        if sent == 0 {
            if unsafe { cubit_channel_wait(end, CUBIT_CHANNEL_WRITABLE, CUBIT_CHANNEL_FOREVER) } < 0 {
                return false;
            }
            continue;
        }
        bytes = &bytes[sent as usize..];
    }
    true
}

fn pipe_peer_ended(end: *mut CubitChannel) -> bool {
    unsafe { cubit_channel_wait(end, CUBIT_CHANNEL_READABLE, CUBIT_CHANNEL_NOW) == CUBIT_CHANNEL_ENDED }
}

fn export_pipe_reader(fd: OwnedFd, via: *const CubitChannel) -> io::Result<[u64; 3]> {
    let mut local: *mut CubitChannel = std::ptr::null_mut();
    let mut remote: *mut CubitChannel = std::ptr::null_mut();
    if unsafe { cubit_channel_open_poll(&raw mut local, &raw mut remote) } != 0 {
        return Err(io::Error::from_raw_os_error(libc::ENOMEM));
    }
    let mut ticket = CubitChannelTicket::default();
    if unsafe { cubit_channel_export(remote, via, &raw mut ticket) } != 0 {
        unsafe {
            cubit_channel_close(remote);
            cubit_channel_close(local);
        }
        return Err(io::Error::from_raw_os_error(libc::ENOTSUP));
    }
    let local_ptr = ChannelPtr(local);
    let spawned = std::thread::Builder::new()
        .name("IPC pipe".to_owned())
        .spawn(move || {
            let local_ptr = local_ptr;
            let end = local_ptr.0;
            let raw_fd = fd.as_raw_fd();
            let mut demanded = false;
            let mut met = false;
            let meet_deadline = unsafe { cubit_channel_now() }.saturating_add(PIPE_MEETING_DEADLINE_MS);
            loop {
                let mut go: u8 = 0;
                let got = unsafe { cubit_channel_receive(end, (&raw mut go).cast(), 1) };
                if got > 0 {
                    demanded = true;
                    break;
                }
                if got < 0 {
                    break;
                }
                if !met {
                    let waited = unsafe {
                        cubit_channel_wait(end, CUBIT_CHANNEL_MET | CUBIT_CHANNEL_READABLE, meet_deadline)
                    };
                    if waited == CUBIT_CHANNEL_ENDED || waited == CUBIT_CHANNEL_TIMED_OUT || waited < 0 {
                        break;
                    }
                    if (waited as c_uint & CUBIT_CHANNEL_MET) != 0 {
                        met = true;
                    }
                    continue;
                }
                let waited = unsafe { cubit_channel_wait(end, CUBIT_CHANNEL_READABLE, CUBIT_CHANNEL_FOREVER) };
                if waited == CUBIT_CHANNEL_ENDED || waited < 0 {
                    break;
                }
            }

            if demanded {
                // Fast path: promote local pipe/socketpair directly onto `end` (0 pump threads).
                let bound = unsafe { cubit_fd_bind_channel(raw_fd, end) };
                if bound == 0 {
                    drop(fd);
                    return;
                }
                if bound == -2 {
                    // Non-local fd (e.g. relaying an imported Channel_Read fd): direct relay.
                    unsafe { cubit_fd_channel_ensure_started(raw_fd) };
                    let flags = unsafe { libc::fcntl(raw_fd, libc::F_GETFL) };
                    if flags >= 0 {
                        unsafe { libc::fcntl(raw_fd, libc::F_SETFL, flags | libc::O_NONBLOCK) };
                    }
                    let mut buf = vec![0u8; READ_CHUNK_BYTES];
                    loop {
                        let got = unsafe { libc::read(raw_fd, buf.as_mut_ptr().cast(), buf.len()) };
                        if got > 0 {
                            if !pipe_send_all(end, &buf[..got as usize]) {
                                break;
                            }
                            continue;
                        }
                        if got == 0 {
                            break;
                        }
                        let err = io::Error::last_os_error();
                        if err.raw_os_error() == Some(libc::EAGAIN) {
                            let mut watched = libc::pollfd {
                                fd: raw_fd,
                                events: libc::POLLIN,
                                revents: 0,
                            };
                            if unsafe { libc::poll(&raw mut watched, 1, PIPE_CLOSE_CHECK_MS) } == 0
                                && pipe_peer_ended(end)
                            {
                                break;
                            }
                            continue;
                        }
                        if err.raw_os_error() != Some(libc::EINTR) {
                            break;
                        }
                    }
                }
            }

            drop(fd);
            unsafe { cubit_channel_close(end) };
        });

    if spawned.is_err() {
        unsafe { cubit_channel_close(local) };
        return Err(io::Error::from_raw_os_error(libc::EAGAIN));
    }
    Ok(ticket.words)
}

fn import_pipe_reader(words: [u64; 3], nonblocking: bool) -> io::Result<OwnedFd> {
    let ticket = CubitChannelTicket { words };
    let flags = libc::O_CLOEXEC | if nonblocking { libc::O_NONBLOCK } else { 0 };
    let fd = unsafe { cubit_fd_channel_import(&raw const ticket, flags) };
    if fd < 0 {
        let err = io::Error::last_os_error();
        return Err(if err.raw_os_error().unwrap_or(0) != 0 {
            err
        } else {
            io::Error::from_raw_os_error(libc::ENOMEM)
        });
    }
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

// ---- Wire serialization helpers ----

fn encode_frame_header(payload_size: u32, attachment_count: u32) -> [u8; FRAME_HEADER_BYTES] {
    let mut out = [0u8; FRAME_HEADER_BYTES];
    out[0..4].copy_from_slice(&payload_size.to_le_bytes());
    out[4..8].copy_from_slice(&attachment_count.to_le_bytes());
    out
}

fn decode_frame_header(bytes: &[u8]) -> (u32, u32) {
    let payload_size = u32::from_le_bytes(bytes[0..4].try_into().unwrap());
    let attachment_count = u32::from_le_bytes(bytes[4..8].try_into().unwrap());
    (payload_size, attachment_count)
}

fn encode_wire_attachment(kind: u32, flags: u32, words: [u64; 3]) -> [u8; WIRE_ATTACHMENT_BYTES] {
    let mut out = [0u8; WIRE_ATTACHMENT_BYTES];
    out[0..4].copy_from_slice(&kind.to_le_bytes());
    out[4..8].copy_from_slice(&flags.to_le_bytes());
    out[8..16].copy_from_slice(&words[0].to_le_bytes());
    out[16..24].copy_from_slice(&words[1].to_le_bytes());
    out[24..32].copy_from_slice(&words[2].to_le_bytes());
    out
}

fn decode_wire_attachment(bytes: &[u8]) -> (u32, u32, [u64; 3]) {
    let kind = u32::from_le_bytes(bytes[0..4].try_into().unwrap());
    let flags = u32::from_le_bytes(bytes[4..8].try_into().unwrap());
    let w0 = u64::from_le_bytes(bytes[8..16].try_into().unwrap());
    let w1 = u64::from_le_bytes(bytes[16..24].try_into().unwrap());
    let w2 = u64::from_le_bytes(bytes[24..32].try_into().unwrap());
    (kind, flags, [w0, w1, w2])
}

// ---- SocketHandle (drop-in compatible with upstream libipc_rust::transport::SocketHandle) ----

pub struct SocketHandle {
    pub socket: OwnedFd,
    pub unprocessed_bytes: Vec<u8>,
    pub unprocessed_attachments: Vec<Attachment>,
}

impl SocketHandle {
    pub fn new(socket: OwnedFd) -> Self {
        Self {
            socket,
            unprocessed_bytes: Vec::new(),
            unprocessed_attachments: Vec::new(),
        }
    }
}

impl From<UnixStream> for SocketHandle {
    fn from(socket: UnixStream) -> Self {
        Self::new(socket.into())
    }
}

// ---- TransportSocket (CuBit channel implementation) ----

#[derive(Default)]
struct ReceiveBarrier {
    reads_done: u64,
    reads_wanted: u64,
}

struct Loans {
    sent: HashSet<u64>,
    mapped: Vec<u64>,
}

struct Shared {
    // Only accessed while holding `send_mutex` (or by the IO thread before `close` joins it).
    end: ChannelPtr,
    is_open: AtomicBool,
    peer_has_ended: AtomicBool,
    stopping: AtomicBool,
    send_mutex: Mutex<()>,
    loans: Mutex<Loans>,
    unprocessed_bytes: Mutex<Vec<u8>>,
    inbox: Inbox<ReceiveBarrier>,
}

impl Shared {
    fn write_all_locked(&self, bytes: &[u8]) -> io::Result<()> {
        self.write_all_impl(bytes, true)
    }

    fn write_all_impl(&self, mut bytes: &[u8], require_open: bool) -> io::Result<()> {
        while !bytes.is_empty() {
            if require_open && !self.is_open.load(Ordering::Acquire) {
                return Err(io::Error::from_raw_os_error(libc::EPIPE));
            }
            let sent = unsafe { cubit_channel_send(self.end.0, bytes.as_ptr().cast(), bytes.len()) };
            if sent < 0 {
                if sent as c_int == CUBIT_CHANNEL_ENDED {
                    self.peer_has_ended.store(true, Ordering::Release);
                }
                return Err(channel_error(sent));
            }
            if sent == 0 {
                let deadline = unsafe { cubit_channel_now() }.saturating_add(SEND_WAIT_SLICE_MS);
                let woke = unsafe { cubit_channel_wait(self.end.0, CUBIT_CHANNEL_WRITABLE, deadline) };
                if woke == CUBIT_CHANNEL_ENDED {
                    self.peer_has_ended.store(true, Ordering::Release);
                    return Err(channel_error(woke as c_long));
                }
                continue;
            }
            bytes = &bytes[sent as usize..];
        }
        Ok(())
    }

    fn wait_until_met(&self) -> io::Result<()> {
        loop {
            if !self.is_open.load(Ordering::Acquire) {
                return Err(io::Error::from_raw_os_error(libc::EPIPE));
            }
            let deadline = unsafe { cubit_channel_now() }.saturating_add(SEND_WAIT_SLICE_MS);
            let woke = unsafe { cubit_channel_wait(self.end.0, CUBIT_CHANNEL_MET, deadline) };
            if woke > 0 && (woke as c_uint & CUBIT_CHANNEL_MET) != 0 {
                return Ok(());
            }
            if woke == CUBIT_CHANNEL_ENDED {
                self.peer_has_ended.store(true, Ordering::Release);
                return Err(channel_error(woke as c_long));
            }
            if woke != CUBIT_CHANNEL_TIMED_OUT && woke != CUBIT_CHANNEL_INTERRUPTED {
                return Err(channel_error(woke as c_long));
            }
        }
    }

    fn release_loan(&self, child: u64) {
        let mut loans = lock(&self.loans);
        if !loans.sent.remove(&child) {
            ak::warnln!("TransportCuBit(Rust): peer reported unknown loan {child:#x}; ignored");
            return;
        }
        drop(loans);
        unsafe { cubit_channel_unshare(child) };
    }

    fn loan_report_frame(mapped: &mut Vec<u64>) -> Vec<u8> {
        let count = mapped.len().min(MAX_MESSAGE_ATTACHMENT_COUNT);
        if count == 0 {
            return Vec::new();
        }
        let mut frame = Vec::with_capacity(FRAME_HEADER_BYTES + count * WIRE_ATTACHMENT_BYTES);
        frame.extend_from_slice(&encode_frame_header(0, count as u32));
        for grant in mapped.drain(..count) {
            frame.extend_from_slice(&encode_wire_attachment(WIRE_KIND_LOAN_MAPPED, 0, [grant, 0, 0]));
        }
        frame
    }

    fn send_mapped_loans_locked(&self, require_open: bool) -> io::Result<()> {
        loop {
            let frame = {
                let mut loans = lock(&self.loans);
                Self::loan_report_frame(&mut loans.mapped)
            };
            if frame.is_empty() {
                return Ok(());
            }
            self.write_all_impl(&frame, require_open)?;
        }
    }

    fn try_send_mapped_loans(&self) -> bool {
        {
            if lock(&self.loans).mapped.is_empty() {
                return true;
            }
        }
        let Ok(_send_guard) = self.send_mutex.try_lock() else {
            return false;
        };
        if !self.is_open.load(Ordering::Acquire) {
            return true;
        }
        loop {
            let frame = {
                let mut loans = lock(&self.loans);
                if loans.mapped.is_empty() {
                    return true;
                }
                let count = loans.mapped.len().min(MAX_MESSAGE_ATTACHMENT_COUNT);
                let needed = FRAME_HEADER_BYTES + count * WIRE_ATTACHMENT_BYTES;
                let room = unsafe { cubit_channel_writable(self.end.0) };
                if room < 0 || (room as usize) < needed {
                    return false;
                }
                Self::loan_report_frame(&mut loans.mapped)
            };
            if self.write_all_locked(&frame).is_err() {
                return true;
            }
        }
    }

    fn read_and_parse(&self, chunk: &mut [u8], batch: &mut Vec<ReceivedMessage>) -> bool {
        let mut unprocessed = lock(&self.unprocessed_bytes);
        let mut ended = false;
        loop {
            let received = unsafe { cubit_channel_receive(self.end.0, chunk.as_mut_ptr().cast(), chunk.len()) };
            if received == 0 {
                break;
            }
            if received < 0 {
                ended = true;
                break;
            }
            let received = received as usize;
            if unprocessed.len().saturating_add(received) > MAX_UNPROCESSED_BYTES {
                ak::warnln!("TransportCuBit(Rust): peer message too large; ending transport");
                ended = true;
                break;
            }
            unprocessed.extend_from_slice(&chunk[..received]);
        }

        let mut index = 0usize;
        while index + FRAME_HEADER_BYTES <= unprocessed.len() {
            let (payload_size, attachment_count) = decode_frame_header(&unprocessed[index..]);
            let attachment_count_usize = attachment_count as usize;
            let payload_size_usize = payload_size as usize;
            if attachment_count_usize > MAX_MESSAGE_ATTACHMENT_COUNT {
                ak::warnln!("TransportCuBit(Rust): rejecting message with {attachment_count} attachments");
                ended = true;
                break;
            }
            let Some(attachments_bytes) = attachment_count_usize.checked_mul(WIRE_ATTACHMENT_BYTES) else {
                ended = true;
                break;
            };
            let Some(frame_size) = FRAME_HEADER_BYTES
                .checked_add(attachments_bytes)
                .and_then(|n| n.checked_add(payload_size_usize))
            else {
                ended = true;
                break;
            };
            if frame_size > MAX_UNPROCESSED_BYTES {
                ended = true;
                break;
            }
            if frame_size > unprocessed.len() - index {
                break;
            }

            let mut attachments = Vec::with_capacity(attachment_count_usize);
            let mut valid = true;
            let mut loan_reports = 0u32;
            let records_start = index + FRAME_HEADER_BYTES;
            for i in 0..attachment_count_usize {
                let offset = records_start + i * WIRE_ATTACHMENT_BYTES;
                let (kind, flags, words) = decode_wire_attachment(&unprocessed[offset..offset + WIRE_ATTACHMENT_BYTES]);
                match kind {
                    WIRE_KIND_TICKET => match alloc_token(TokenEntry::Ticket(words)) {
                        Ok(fd) => attachments.push(Attachment::from(fd)),
                        Err(_) => {
                            valid = false;
                            break;
                        }
                    },
                    WIRE_KIND_SHARED_MEMORY => {
                        let grant = words[0];
                        let size = words[1] as usize;
                        let shm_flags = words[2];
                        if (shm_flags & !SHARED_MEMORY_KNOWN_FLAGS) != 0 {
                            ak::warnln!("TransportCuBit(Rust): unknown shared memory flags {shm_flags:#x}");
                            valid = false;
                            break;
                        }
                        let read_only = (shm_flags & SHARED_MEMORY_READ_ONLY) != 0;
                        let mut base: *mut c_void = std::ptr::null_mut();
                        let pages = size.saturating_add(PAGE_BYTES - 1) / PAGE_BYTES;
                        if pages > 0 {
                            let rc = unsafe {
                                cubit_channel_map(
                                    self.end.0,
                                    grant,
                                    pages,
                                    if read_only {
                                        CUBIT_CHANNEL_SHARE_READ_ONLY
                                    } else {
                                        CUBIT_CHANNEL_SHARE_WRITABLE
                                    },
                                    &raw mut base,
                                )
                            };
                            if rc != 0 {
                                ak::warnln!("TransportCuBit(Rust): cubit_channel_map failed (rc={rc})");
                                valid = false;
                                break;
                            }
                        }
                        let fd = unsafe {
                            cubit_port_memory_adopt(
                                base,
                                size,
                                if pages > 0 { grant } else { 0 },
                                if read_only { 1 } else { 0 },
                            )
                        };
                        if fd < 0 {
                            if pages > 0 {
                                unsafe { cubit_channel_unmap(grant) };
                            }
                            valid = false;
                            break;
                        }
                        if pages > 0 && (shm_flags & SHARED_MEMORY_LOANED) != 0 {
                            lock(&self.loans).mapped.push(grant);
                        }
                        attachments.push(Attachment::from(unsafe { OwnedFd::from_raw_fd(fd) }));
                    }
                    WIRE_KIND_LOAN_MAPPED => {
                        self.release_loan(words[0]);
                        loan_reports += 1;
                    }
                    WIRE_KIND_PIPE_READER => {
                        if (flags & !PIPE_READER_KNOWN_FLAGS) != 0 {
                            ak::warnln!("TransportCuBit(Rust): unknown PipeReader flags {flags:#x}");
                            valid = false;
                            break;
                        }
                        let nonblocking = (flags & PIPE_READER_NONBLOCK) != 0;
                        match import_pipe_reader(words, nonblocking) {
                            Ok(fd) => attachments.push(Attachment::from(fd)),
                            Err(err) => {
                                ak::warnln!("TransportCuBit(Rust): import_pipe_reader failed: {err}");
                                valid = false;
                                break;
                            }
                        }
                    }
                    other => {
                        ak::warnln!("TransportCuBit(Rust): unknown attachment kind {other}");
                        valid = false;
                        break;
                    }
                }
            }
            if !valid {
                ended = true;
                break;
            }
            if loan_reports == attachment_count && payload_size == 0 {
                index += frame_size;
                continue;
            }
            let payload_start = records_start + attachments_bytes;
            let payload = unprocessed[payload_start..payload_start + payload_size_usize].to_vec();
            batch.push(ReceivedMessage {
                bytes: PayloadBytes::Inline(payload),
                attachments,
            });
            index += frame_size;
        }
        if index == unprocessed.len() {
            unprocessed.clear();
        } else if index > 0 {
            unprocessed.drain(..index);
        }
        if ended {
            self.peer_has_ended.store(true, Ordering::Release);
        }
        !ended
    }

    fn io_thread_loop(self: Arc<Self>) {
        let mut chunk = vec![0u8; READ_CHUNK_BYTES];
        loop {
            if self.stopping.load(Ordering::Acquire) {
                self.inbox.end_local_io();
                return;
            }
            let pass = self.inbox.lock().barrier.reads_done + 1;
            let mut batch = Vec::new();
            let has_ended = !self.read_and_parse(&mut chunk, &mut batch);

            if !batch.is_empty() {
                self.inbox
                    .notify_incoming_message_observer(batch.iter().map(ReceivedMessage::bytes));
            }
            let mut more_wanted = false;
            if has_ended {
                self.inbox.deliver_with_peer_eof(batch, |incoming| {
                    incoming.barrier.reads_done = pass;
                });
                return;
            } else {
                self.inbox.deliver(batch, |incoming| {
                    incoming.barrier.reads_done = pass;
                    more_wanted = incoming.barrier.reads_wanted > incoming.barrier.reads_done;
                });
            }

            if self.stopping.load(Ordering::Acquire) {
                self.inbox.end_local_io();
                return;
            }
            if more_wanted {
                continue;
            }
            let reports_waiting = !self.try_send_mapped_loans();
            let deadline = if reports_waiting {
                unsafe { cubit_channel_now() }.saturating_add(SEND_WAIT_SLICE_MS)
            } else {
                CUBIT_CHANNEL_FOREVER
            };
            let _ = unsafe { cubit_channel_wait(self.end.0, CUBIT_CHANNEL_READABLE, deadline) };
            if self.stopping.load(Ordering::Acquire) {
                self.inbox.end_local_io();
                return;
            }
        }
    }
}

pub struct TransportSocket {
    shared: Arc<Shared>,
    io_thread: Mutex<Option<JoinHandle<()>>>,
    closed: AtomicBool,
}

impl TransportSocket {
    /// Takes over this process's CuBit launch channel (<cubit/channels.h> cubit_channel_launcher).
    pub fn take_launch_channel_token() -> io::Result<OwnedFd> {
        let mut end: *mut CubitChannel = std::ptr::null_mut();
        let deadline = unsafe { cubit_channel_now() }.saturating_add(LAUNCH_DEADLINE_MS);
        let status = unsafe { cubit_channel_launcher(&raw mut end, deadline) };
        if status != 0 || end.is_null() {
            return Err(channel_error(status as c_long));
        }
        alloc_token(TokenEntry::AttachedChannel(ChannelPtr(end)))
    }

    pub fn take_launch_channel() -> io::Result<Self> {
        let mut end: *mut CubitChannel = std::ptr::null_mut();
        let deadline = unsafe { cubit_channel_now() }.saturating_add(LAUNCH_DEADLINE_MS);
        let status = unsafe { cubit_channel_launcher(&raw mut end, deadline) };
        if status != 0 || end.is_null() {
            return Err(channel_error(status as c_long));
        }
        Self::adopt_channel(end, Vec::new(), None)
    }

    fn adopt_channel(
        end: *mut CubitChannel,
        unprocessed_bytes: Vec<u8>,
        read_notification_pipe: Option<OwnedFd>,
    ) -> io::Result<Self> {
        if end.is_null() {
            return Err(io::Error::from_raw_os_error(libc::EBADF));
        }
        let shared = Arc::new(Shared {
            end: ChannelPtr(end),
            is_open: AtomicBool::new(true),
            peer_has_ended: AtomicBool::new(false),
            stopping: AtomicBool::new(false),
            send_mutex: Mutex::new(()),
            loans: Mutex::new(Loans {
                sent: HashSet::new(),
                mapped: Vec::new(),
            }),
            unprocessed_bytes: Mutex::new(unprocessed_bytes),
            inbox: Inbox::new(read_notification_pipe.map(std::fs::File::from)),
        });
        let thread_shared = Arc::clone(&shared);
        let handle = std::thread::Builder::new()
            .name("IPC IO".to_owned())
            .spawn(move || thread_shared.io_thread_loop())?;
        Ok(Self {
            shared,
            io_thread: Mutex::new(Some(handle)),
            closed: AtomicBool::new(false),
        })
    }

    pub fn create_paired() -> io::Result<(Self, SocketHandle)> {
        let mut local: *mut CubitChannel = std::ptr::null_mut();
        let mut remote: *mut CubitChannel = std::ptr::null_mut();
        let status = unsafe { cubit_channel_open(&raw mut local, &raw mut remote) };
        if status != 0 {
            return Err(channel_error(status as c_long));
        }
        let token = match alloc_token(TokenEntry::Channel(ChannelPtr(remote))) {
            Ok(fd) => fd,
            Err(err) => {
                unsafe { cubit_channel_close(local) };
                return Err(err);
            }
        };
        let transport = match Self::adopt_channel(local, Vec::new(), None) {
            Ok(t) => t,
            Err(err) => {
                unsafe { cubit_channel_close(local) };
                drop(token);
                return Err(err);
            }
        };
        Ok((transport, SocketHandle::new(token)))
    }

    pub fn new(socket: OwnedFd) -> io::Result<Self> {
        Self::from_handle(SocketHandle::new(socket))
    }

    pub fn from_handle(handle: SocketHandle) -> io::Result<Self> {
        Self::with_read_notification_pipe(handle, None)
    }

    pub fn with_read_notification_pipe(
        handle: SocketHandle,
        read_notification_pipe: Option<OwnedFd>,
    ) -> io::Result<Self> {
        let SocketHandle {
            socket,
            unprocessed_bytes,
            unprocessed_attachments: _,
        } = handle;
        match take_token(socket) {
            Ok(TokenEntry::AttachedChannel(ch)) => {
                Self::adopt_channel(ch.0, unprocessed_bytes, read_notification_pipe)
            }
            Ok(TokenEntry::Channel(ch)) => {
                let status = unsafe { cubit_channel_attach(ch.0) };
                if status != 0 {
                    unsafe { cubit_channel_close(ch.0) };
                    return Err(channel_error(status as c_long));
                }
                Self::adopt_channel(ch.0, unprocessed_bytes, read_notification_pipe)
            }
            Ok(TokenEntry::Ticket(words)) => {
                let ticket = CubitChannelTicket { words };
                let mut end: *mut CubitChannel = std::ptr::null_mut();
                let deadline = unsafe { cubit_channel_now() }.saturating_add(IMPORT_DEADLINE_MS);
                let status = unsafe { cubit_channel_import(&raw const ticket, &raw mut end, deadline) };
                if status != 0 || end.is_null() {
                    return Err(channel_error(status as c_long));
                }
                Self::adopt_channel(end, unprocessed_bytes, read_notification_pipe)
            }
            Err(_non_token_fd) => Err(io::Error::from_raw_os_error(libc::ENOTSUP)),
        }
    }

    pub fn post_message_with_any_number_of_attachments(
        &self,
        payload: OutgoingPayload<'_>,
        attachments: Vec<Attachment>,
    ) -> io::Result<()> {
        let bytes = payload.bytes();
        crate::validate_message_size(bytes.len(), attachments.len())?;

        let _send_guard = lock(&self.shared.send_mutex);
        if !self.is_open() {
            return Err(io::ErrorKind::NotConnected.into());
        }
        self.shared.send_mapped_loans_locked(true)?;

        let mut head = Vec::with_capacity(FRAME_HEADER_BYTES + attachments.len() * WIRE_ATTACHMENT_BYTES);
        head.extend_from_slice(&encode_frame_header(bytes.len() as u32, attachments.len() as u32));

        for attachment in attachments {
            let fd = attachment.into_fd()?;
            let record = match take_token(fd) {
                Ok(TokenEntry::Channel(ch) | TokenEntry::AttachedChannel(ch)) => {
                    let mut ticket = CubitChannelTicket::default();
                    let status = unsafe { cubit_channel_export(ch.0, self.shared.end.0, &raw mut ticket) };
                    let words = if status == CUBIT_CHANNEL_INVALID {
                        export_channel_relay(ch.0, self.shared.end.0)?
                    } else if status != 0 {
                        unsafe { cubit_channel_close(ch.0) };
                        return Err(channel_error(status as c_long));
                    } else {
                        ticket.words
                    };
                    encode_wire_attachment(WIRE_KIND_TICKET, 0, words)
                }
                Ok(TokenEntry::Ticket(words)) => encode_wire_attachment(WIRE_KIND_TICKET, 0, words),
                Err(mut fd) => {
                    let mut base: *mut c_void = std::ptr::null_mut();
                    let mut size: usize = 0;
                    let mut received: u64 = 0;
                    let is_shm = unsafe {
                        cubit_port_memory_of(fd.as_raw_fd(), &raw mut base, &raw mut size, &raw mut received) != 0
                    };
                    if !is_shm {
                        let mut st: libc::stat = unsafe { std::mem::zeroed() };
                        let st_ok = unsafe { libc::fstat(fd.as_raw_fd(), &raw mut st) == 0 };
                        let mode = st.st_mode & libc::S_IFMT;
                        if st_ok && (mode == libc::S_IFIFO || mode == libc::S_IFSOCK) {
                            let src_flags = unsafe { libc::fcntl(fd.as_raw_fd(), libc::F_GETFL) };
                            let wire_flags = if src_flags >= 0 && (src_flags & libc::O_NONBLOCK) != 0 {
                                PIPE_READER_NONBLOCK
                            } else {
                                PIPE_READER_NONE
                            };
                            let words = export_pipe_reader(fd, self.shared.end.0)?;
                            head.extend_from_slice(&encode_wire_attachment(
                                WIRE_KIND_PIPE_READER,
                                wire_flags,
                                words,
                            ));
                            continue;
                        }
                        // Regular file opened read-only -> sealed shared-memory snapshot.
                        let snapshot = unsafe { cubit_port_memory_snapshot(fd.as_raw_fd()) };
                        if snapshot < 0 {
                            return Err(io::Error::last_os_error());
                        }
                        fd = unsafe { OwnedFd::from_raw_fd(snapshot) };
                        unsafe {
                            cubit_port_memory_of(fd.as_raw_fd(), &raw mut base, &raw mut size, &raw mut received);
                        }
                    }

                    let mut grant: u64 = 0;
                    let mut flags: u64 = SHARED_MEMORY_OWN;
                    let pages = size.saturating_add(PAGE_BYTES - 1) / PAGE_BYTES;
                    if pages > 0 {
                        self.shared.wait_until_met()?;
                    }
                    if pages > 0 && received != 0 {
                        let mut status = unsafe {
                            cubit_channel_derive(
                                self.shared.end.0,
                                received,
                                pages,
                                CUBIT_CHANNEL_SHARE_READ_ONLY,
                                &raw mut grant,
                            )
                        };
                        if status == CUBIT_CHANNEL_REFUSED {
                            let cloned = unsafe { cubit_port_memory_clone(fd.as_raw_fd()) };
                            if cloned >= 0 {
                                fd = unsafe { OwnedFd::from_raw_fd(cloned) };
                                unsafe {
                                    cubit_port_memory_of(
                                        fd.as_raw_fd(),
                                        &raw mut base,
                                        &raw mut size,
                                        &raw mut received,
                                    );
                                }
                                status = unsafe {
                                    cubit_channel_share_forwardable(
                                        self.shared.end.0,
                                        base,
                                        pages,
                                        CUBIT_CHANNEL_SHARE_READ_ONLY,
                                        &raw mut grant,
                                    )
                                };
                                if status == 0 {
                                    unsafe { cubit_port_memory_keep(fd.as_raw_fd()) };
                                }
                            }
                        }
                        if status != 0 {
                            return Err(channel_error(status as c_long));
                        }
                        flags = SHARED_MEMORY_READ_ONLY | SHARED_MEMORY_LOANED;
                        lock(&self.shared.loans).sent.insert(grant);
                    } else if pages > 0 {
                        let status = unsafe {
                            cubit_channel_share_forwardable(
                                self.shared.end.0,
                                base,
                                pages,
                                CUBIT_CHANNEL_SHARE_WRITABLE,
                                &raw mut grant,
                            )
                        };
                        if status != 0 {
                            return Err(channel_error(status as c_long));
                        }
                        unsafe { cubit_port_memory_keep(fd.as_raw_fd()) };
                        flags = SHARED_MEMORY_OWN | SHARED_MEMORY_LOANED;
                        lock(&self.shared.loans).sent.insert(grant);
                    }
                    drop(fd);
                    encode_wire_attachment(WIRE_KIND_SHARED_MEMORY, 0, [grant, size as u64, flags])
                }
            };
            head.extend_from_slice(&record);
        }

        const INLINE_COALESCE_BYTES: usize = 4096;
        let total = head.len() + bytes.len();
        if total <= INLINE_COALESCE_BYTES {
            let mut inline_frame = [0u8; INLINE_COALESCE_BYTES];
            inline_frame[..head.len()].copy_from_slice(&head);
            inline_frame[head.len()..total].copy_from_slice(bytes);
            self.shared.write_all_locked(&inline_frame[..total])
        } else {
            self.shared.write_all_locked(&head)?;
            self.shared.write_all_locked(bytes)
        }
    }

    pub fn pending_message_count(&self) -> usize {
        0
    }

    pub fn flush(&self) {}

    pub fn is_open(&self) -> bool {
        self.shared.is_open.load(Ordering::Acquire) && !self.shared.peer_has_ended.load(Ordering::Acquire)
    }

    pub fn receive(&self) -> Option<ReceivedMessage> {
        self.shared.inbox.receive()
    }

    pub fn take_incoming(&self) -> (Vec<ReceivedMessage>, bool) {
        self.shared.inbox.take_incoming()
    }

    pub fn wait_until_readable(&self, deadline: Option<MonotonicTime>) {
        self.shared.inbox.wait_until_readable(deadline);
    }

    pub(crate) fn take_first_incoming_matching(
        &self,
        matches: impl FnMut(&[u8]) -> bool,
        deadline: Option<MonotonicTime>,
    ) -> Result<ReceivedMessage, crate::response_router::WaitError> {
        self.shared.inbox.take_first_matching(matches, deadline)
    }

    pub(crate) fn has_incoming_messages(&self) -> bool {
        self.shared.inbox.has_messages()
    }

    pub(crate) fn has_incoming_waiters(&self) -> bool {
        self.shared.inbox.has_waiters()
    }

    pub fn interrupt_wait_until_readable(&self) {
        self.shared.inbox.interrupt_wait_until_readable();
    }

    pub fn wait_until_incoming_is_current(&self) {
        let mut incoming = self.shared.inbox.lock();
        if incoming.local_io_is_over || self.shared.inbox.peer_eof() {
            return;
        }
        let wanted = incoming.barrier.reads_done + 1;
        if wanted > incoming.barrier.reads_wanted {
            incoming.barrier.reads_wanted = wanted;
        }
        unsafe { cubit_channel_interrupt(self.shared.end.0) };
        while incoming.barrier.reads_done < wanted && !incoming.local_io_is_over && !self.shared.inbox.peer_eof() {
            incoming = self.shared.inbox.wait(incoming);
        }
    }

    pub fn set_arrival_listener(&self, listener: ArrivalListener) {
        self.shared.inbox.set_arrival_listener(listener);
    }

    pub(crate) fn set_response_router(&self, response_router: Arc<crate::response_router::ResponseRouter>) {
        self.shared.inbox.set_response_router(response_router);
    }

    pub fn set_incoming_message_observer(
        &self,
        observer: Option<IncomingMessageObserver>,
    ) -> Option<IncomingMessageObserver> {
        self.shared.inbox.set_incoming_message_observer(observer)
    }

    pub fn acknowledge_read_notification(&self) {
        self.shared.inbox.acknowledge_read_notification();
    }

    pub fn schedule_read_notification_if_readable(&self) {
        self.shared.inbox.schedule_read_notification_if_readable();
    }

    pub fn close_after_sending_all_pending_messages(&self) {
        self.close();
    }

    pub fn close(&self) {
        if self.closed.swap(true, Ordering::AcqRel) {
            return;
        }
        self.shared.is_open.store(false, Ordering::Release);
        self.shared.stopping.store(true, Ordering::Release);
        unsafe { cubit_channel_interrupt(self.shared.end.0) };
        if let Some(handle) = lock(&self.io_thread).take() {
            let _ = handle.join();
        }
        let _send_guard = lock(&self.shared.send_mutex);
        {
            let mut loans = lock(&self.shared.loans);
            for child in loans.sent.drain() {
                unsafe { cubit_channel_unshare(child) };
            }
        }
        unsafe { cubit_channel_close(self.shared.end.0) };
        self.shared.inbox.close_read_notification_pipe();
        self.shared.inbox.end_local_io();
    }

    pub fn release_for_transfer(&self) -> io::Result<SocketHandle> {
        if self.closed.swap(true, Ordering::AcqRel) {
            return Err(io::ErrorKind::NotConnected.into());
        }
        self.shared.is_open.store(false, Ordering::Release);
        self.shared.stopping.store(true, Ordering::Release);
        unsafe { cubit_channel_interrupt(self.shared.end.0) };
        if let Some(handle) = lock(&self.io_thread).take() {
            let _ = handle.join();
        }
        let _send_guard = lock(&self.shared.send_mutex);
        let _ = self.shared.send_mapped_loans_locked(false);
        let unprocessed_bytes = std::mem::take(&mut *lock(&self.shared.unprocessed_bytes));
        self.shared.inbox.close_read_notification_pipe();
        self.shared.inbox.end_local_io();
        let token = alloc_token(TokenEntry::Channel(self.shared.end))?;
        Ok(SocketHandle {
            socket: token,
            unprocessed_bytes,
            unprocessed_attachments: Vec::new(),
        })
    }
}

impl Drop for TransportSocket {
    fn drop(&mut self) {
        self.close();
    }
}
