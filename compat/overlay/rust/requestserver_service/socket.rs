/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Replaces Services/RequestServer/Rust/src/socket.rs on CuBit
 * (compat/overlay/replacements.txt).
 *
 * On CuBit, Tokio runs on mio's built-in POSIX poll(2) selector and self-pipe
 * waker (--cfg mio_unsupported_force_poll_poll --cfg mio_unsupported_force_waker_pipe),
 * avoiding duplicating Linux epoll/eventfd in CuBit's Ada libc.
 *
 * mio's poll(2) selector clears triggered bits from pollfd.events on each
 * select() and relies on mio's IoSourceState::do_io to re-arm them on
 * WouldBlock. Unlike tokio::io::unix::AsyncFd (which wraps raw SourceFd and
 * never re-arms mio's poll selector on clear_ready()), tokio::net::TcpStream
 * wraps mio::net::TcpStream (IoSourceState), so try_io(..., WouldBlock) both
 * clears Tokio's readiness and re-arms mio's pollfd.events cleanly.
 */

//! Platform-specific socket helpers, and waiting for a socket to become ready.

use std::io;

use socket2::SockRef;
pub use socket2::Socket;
use tokio::io::{Interest, Ready};

use crate::curl_sys::curl_socket_t;

/// Makes two stream sockets that are connected to each other, and that do not block.
pub fn pair() -> io::Result<(Socket, Socket)> {
    let (first, second) = std::os::unix::net::UnixStream::pair()?;
    first.set_nonblocking(true)?;
    second.set_nonblocking(true)?;
    Ok((
        Socket::from(std::os::fd::OwnedFd::from(first)),
        Socket::from(std::os::fd::OwnedFd::from(second)),
    ))
}

/// Makes a datagram socket that is connected to an address.
pub fn connected_datagram_socket(address: std::net::SocketAddr) -> io::Result<std::net::UdpSocket> {
    let socket = Socket::new(socket2::Domain::for_address(address), socket2::Type::DGRAM, None)?;
    socket.connect(&address.into())?;
    Ok(socket.into())
}

/// Makes another socket for what a socket of libcurl is connected to, which stays open however long libcurl keeps its
/// own open.
///
/// # Safety
/// `socket` must be open.
pub unsafe fn duplicate_raw(socket: curl_socket_t) -> io::Result<Socket> {
    // SAFETY: The caller gave a socket that is open.
    Ok(Socket::from(
        unsafe { std::os::fd::BorrowedFd::borrow_raw(socket) }.try_clone_to_owned()?,
    ))
}

/// Closes a socket that libcurl opened and has asked to have closed.
///
/// # Safety
/// `socket` must be open, and nothing may use it after this.
pub unsafe fn close_raw(socket: curl_socket_t) {
    use std::os::fd::{FromRawFd, OwnedFd};
    // SAFETY: The caller gave a socket that is open and that nothing uses after this.
    drop(unsafe { OwnedFd::from_raw_fd(socket) });
}

/// Makes another socket for what a socket is connected to.
pub fn duplicate(socket: &Socket) -> io::Result<Socket> {
    socket.try_clone()
}

/// Asks the system whether the socket is ready for any of `interest` right now.
pub fn is_ready(socket: &Socket, interest: Interest) -> bool {
    use std::os::fd::AsRawFd;

    let mut events = 0;
    if interest.is_readable() {
        events |= libc::POLLIN;
    }
    if interest.is_writable() {
        events |= libc::POLLOUT;
    }
    let mut poll_fd = libc::pollfd {
        fd: socket.as_raw_fd(),
        events,
        revents: 0,
    };
    // SAFETY: This polls the one descriptor that `poll_fd` describes.
    unsafe { libc::poll(&raw mut poll_fd, 1, 0) > 0 }
}

/// A non-blocking socket whose readiness the thread's runtime reports.
pub struct WatchedSocket {
    // NB: Wrapping through tokio::net::TcpStream gives us mio's IoSourceState,
    //     so Readiness::clear() re-arms mio's poll(2) selector cleanly on CuBit.
    //     Nothing is read or written through the TcpStream itself.
    socket: tokio::net::TcpStream,
}

impl WatchedSocket {
    /// Starts watching a socket, which must happen inside the runtime.
    pub fn new(socket: Socket, interest: Interest) -> io::Result<Self> {
        let _ = interest;
        let _ = socket.set_nonblocking(true);
        Ok(Self {
            socket: tokio::net::TcpStream::from_std(std::net::TcpStream::from(socket))?,
        })
    }

    pub fn socket(&self) -> SockRef<'_> {
        SockRef::from(&self.socket)
    }

    /// Waits until the runtime considers the socket ready for any of `interest`. It keeps considering it ready until
    /// the returned readiness is cleared, which the caller must do once it finds that the socket would block.
    pub async fn ready(&self, interest: Interest) -> io::Result<Readiness<'_>> {
        Ok(Readiness {
            ready: self.socket.ready(interest).await?,
            socket: &self.socket,
        })
    }

    /// Waits until the system reports the socket as ready for any of `interest`.
    pub async fn wait_until_ready(&self, interest: Interest) -> io::Result<()> {
        loop {
            let readiness = self.ready(interest).await?;
            // NB: The runtime's readiness is stale if whoever last found the socket to block did not clear it.
            if is_ready(&self.socket(), interest) {
                return Ok(());
            }
            readiness.clear();
        }
    }
}

/// What a watched socket was found to be ready for.
pub struct Readiness<'a> {
    ready: Ready,
    socket: &'a tokio::net::TcpStream,
}

impl Readiness<'_> {
    pub fn ready(&self) -> Ready {
        self.ready
    }

    /// Tells the runtime that the socket would block now, so that it waits for the next readiness event.
    pub fn clear(self) {
        // NB: Calling try_io with WouldBlock clears Tokio's readiness and drives
        //     mio's IoSourceState::do_io to reregister the fd in poll(2).
        let would_block = || Err::<(), io::Error>(io::ErrorKind::WouldBlock.into());
        if self.ready.is_readable() || self.ready.is_read_closed() || self.ready.is_error() {
            let _ = self.socket.try_io(Interest::READABLE, would_block);
        }
        if self.ready.is_writable() || self.ready.is_write_closed() || self.ready.is_error() {
            let _ = self.socket.try_io(Interest::WRITABLE, would_block);
        }
    }
}
