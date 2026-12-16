# compat/: the CuBit side of the Ladybird port

Ladybird stays untouched (patches: 0). What CuBit needs at its seams lives
here. It is linked into Ladybird's programs only, never into CuBit's libc.

| Piece | What it is |
|---|---|
| `wraps.txt` | Link-time wraps (`VARIANT:SOURCE:SYMBOL`), read by every build script |
| `cubit/shared-file-mappings.cpp` | `mmap`: a read-only `MAP_SHARED` file mapping becomes a private copy (ICU's data) |
| `cubit/icu-data-parameter.cpp` | `getenv`: answered from the typed Ladybird_Parameters (`LADYBIRD_ICU_DATA`, `HOME`, `XDG_*`, `XDG_RUNTIME_DIR` = profile/run (a stopgap, below), `TZ`, `FONTCONFIG_FILE` = install_root/fonts/fonts.conf); everything else is NULL. Places on the system volume are answered in their Unix spelling (`/x` for `@system/x`) |
| `identity.sh` | `CUBIT_REPO=... bash compat/identity.sh OUTDIR` writes `OUTDIR/ladybird-parameters-identity.h`; compat objects compile with `-I OUTDIR` |
| `mimalloc-cualloc/` | mimalloc's interface over the libc allocator (CuAlloc) |
| `linux-musl/main-thread-stack.cpp` | The hosted twin only: `pthread_getattr_np` for the main thread |
| `cubit-overlay.cmake`, `overlay/` | Port files swapped in at configure time, each guarded by its upstream file's SHA-256 (`overlay/replacements.txt`) |
| `launch/LadybirdLaunch.h`, `.cpp`, `LadybirdParameters.cpp` | Starting a Ladybird program, getting its launch channel, and reading its typed parameters (in LibCore) |
| `launch/CoreLaunch.h`, `.cpp` | `Core::Process::spawn` as a manifest launch (compiled into LibCore) |
| `ipc/` | LibIPC on CuBit: `TransportCuBit.cpp` (for `Transport.cpp`), `Attachment.cpp`, `TransportHandle.cpp`, `StartupTransport.cpp` |
| `overlay/include/LibIPC/` | `Forward.h`, `Transport.h`, `Attachment.h`, `TransportHandle.h` (replacements), `TransportCuBit.h` (new) |
| `overlay/rust/`, `overlay/stage-rust-workspace.py` | Hash-guarded Rust crate overlays: pure-Rust CuBit channel transport in `libipc_rust` (`transport_socket.rs`, stub `poller.rs`), and CuBit `requestserver_service` (`lib.rs` launch-channel takeover + HTTP DiskCache off until FS-036, `socket.rs` `poll(2)`-compatible `WatchedSocket` via `mio` `IoSourceState`) |
| `core/Process.cpp`, `webview/Process.cpp` | LibCore's and LibWebView's spawning without fork, sockets or SOCKET_TAKEOVER |
| `cubit/self-executable.cpp` | `readlink("/proc/self/exe")`: install_root/bin/<manifest name>, so resources are install_root/share/Lagom |
| `ipc/PipeBridge.cpp` | A pipe's read end across processes, pumped through a channel |
| `sandbox/SandboxCuBit.cpp` | The helpers' CuBit sandbox, swapped for upstream's `SandboxLinux.cpp` / `RendererSandboxLinux.cpp` (cmake/CMakeLists.txt `cubit_source_swaps`, hash-guarded): a fail-closed check of what the helper holds (`<cubit/confinement.h>`) against its kind's table (below) |
| `webview/SystemProbeCuBit.cpp` | `SystemProbeClient::launch` (link-time wrap in LibWebView): in a build without Vulkan nothing reads the probe's report, so SystemProbe is not staged and the wrap reports empty facts |
| `CMakeLists.txt`, `tests/` | `TestConnection` (upstream's, unmodified), `ladybird-ipc-peer` (two processes) and `ladybird-sandbox-check` (the sandbox refuses extra grants) |

## Launching a program and getting its transport

`launch/LadybirdLaunch.h` (namespace `CuBitPort`) is the one call that
starts a Ladybird program on CuBit. It replaces upstream's socketpair,
`Core::Process::spawn` with `SOCKET_TAKEOVER`, and
`IPC::Transport(LocalSocket)`. The UI uses it to start the Hub, and the Hub
uses it for WebContent, RequestServer and ImageDecoder.

```cpp
ErrorOr<CuBitPort::LaunchedProgram> CuBitPort::launch_program(
    StringView program,                          // a manifest name the launcher may launch
    CuBitPort::LadybirdParameters const&,        // { icu_data, certificate, install_root, profile, time_zone }
    ReadonlySpan<ByteString> arguments = {},     // argv after argv[0]: only what its manifest maps
    ReadonlySpan<CuBitPort::DelegatedPlace> places = {}); // places delegated to it (read or read/write)

struct LaunchedProgram {
    NonnullOwnPtr<IPC::Transport> transport;     // the launcher's end of a fresh CuBit channel
    ChildProcess process;                        // exit_code_if_ended, wait_for_exit, request_stop, kill
};

// In the started program:
ErrorOr<NonnullOwnPtr<IPC::Transport>> CuBitPort::take_launch_transport();
ErrorOr<CuBitPort::LadybirdParameters> CuBitPort::own_parameters();
```

- **Capabilities.** A program can do only what its manifest declares
  (network, files, display, its own launches) and what its launcher may
  grant. WebContent's manifest declares channels only.
- **Manifests.** A launched program declares `(service "launcher"
  "launcher")` (its way to its launcher, which brokers its channels) and
  `(Request.Offerable_Self "self-offer")` (so its launcher can introduce it
  to its siblings); the launcher declares the offerable self too.
- **Transport.** `IPC::Transport` is `TransportCuBit`: messages over a
  CuBit channel (`<cubit/channels.h>`), a TransportHandle is the far end of
  a channel (attached here, or exported as a ticket and met at the
  launcher). An AnonymousBuffer crosses as one grant of its region (one received is passed on once, as a read-only child of that grant, released when the receiver reports it mapped), a
  pipe's read end or a socket pair's end as a channel (one way: the
  receiver's writes are not carried; a close crosses both ways), a regular file open read-only as a sealed
  copy of its bytes (shared memory); a file open for writing does not
  cross yet (`ENOTSUP`).
  Each attachment travels as a record inside its own message's frame
  (header, records, payload), written whole under the send lock, so
  attachments are never matched to messages by count; a grant a record
  names is mapped only from the channel's peer (the kernel checks its
  owner). A frame naming what its peer never made, or declaring more
  records than it carries, ends the transport (`compat/tests/ipc-peer.cpp`).
- **The sandbox** (`sandbox/SandboxCuBit.cpp`). A helper holds only what its
  manifest requested and its launcher delegated; apply_sandbox reads both
  (every startup table entry, by binding name and kind; every filesystem
  scope filesystem.svc enforces for it) and refuses to run with anything
  more. WebContent, ImageDecoder, Compositor: no network, no place to write,
  no profile; read-only the bundle and ICU's data. RequestServer: also the
  network, its certificates' place, and read-write `<profile>/cache` only.
  Unknown entries and kinds refuse; so does a view that cannot be read. One
  line on the helper's own stderr says what it verified or what it refused
  (logstore records it under the helper's identity, in its last words when
  it ends). Not covered yet: capabilities that arrive later over IPC; the
  service role behind an endpoint binding. `--disable-sandbox` cannot reach
  a helper (no manifest maps it). Regression: `compat/tests/sandbox-check.cpp`.
- **Parameters.** One record for every Ladybird program
  (`manifests/js.ccl`): icu_data, certificate, install_root (the bundle,
  read-only), profile (read-write; "" for page processes), time_zone (IANA,
  "" is UTC). The Hub gives its helpers the bundle, ICU's data, and only
  RequestServer the profile's cache/ (compat/webview/Process.cpp), and
  tells RequestServer to verify TLS against the certificate bundle
  (`--certificate=`, upstream's option, in its Unix spelling) unless
  upstream already named one. Verification is never turned off.
- **Place names, and their Unix spelling.** The parameters carry CuBit
  place names (`"@system/ladybird"`), and places are delegated exactly as
  written: procmgr checks a delegated place against the launcher's scopes
  by name, and no code converts one on the way. Ladybird's POSIX code takes
  only a leading `/` as absolute (LexicalPath joins anything else to the
  working directory; fontconfig looks a relative `FONTCONFIG_FILE` up in
  its own path), so the shims alone give Ladybird the Unix spelling:
  `cubit_ladybird_unix_spelling` answers `"@system/x"` as `"/x"`, which
  CuBit's libc reads as `@system/x` (getenv's path answers in
  `cubit/icu-data-parameter.cpp`, `readlink("/proc/self/exe")` in
  `cubit/self-executable.cpp`). Unix spelling stays inside the port.
  **Open:** only places on the system volume can be spelled. A profile or
  bundle on another volume (`@nvme:1/...`) is answered as written, and
  Ladybird then treats it as relative, until the libc's `/` can name other
  volumes (or Ladybird's paths stop needing a leading `/`).
- **The runtime directory is a stopgap.** `XDG_RUNTIME_DIR` is
  <profile>/run: it persists, where a runtime directory should be
  per-session and gone when the session ends. A CuBit session-scratch place
  replaces it; until then Ladybird's profile code creates it in the profile.
- **Status (2026-11-26).** Works: headless `ladybird-ipc` (CuBit branch
  `ladybird`) runs `ladybird-ipc-peer` between two processes and all 14
  of TestConnection's cases. Phase d (headless pages, CuBit branch
  `ladybird-headless`, test `ladybird-page`): see
  `scripts/stage-headless.sh` and `scripts/headless-twin.sh`.
