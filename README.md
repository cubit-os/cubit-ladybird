# Ladybird for CuBit (`cubit-ladybird`)

Out-of-tree build, compatibility layer, native CuBit Desktop frontend, and least-privilege CCL manifests for running the [Ladybird](https://ladybird.org/) browser on CuBit (`WEB-006`).

Upstream Ladybird is checked out verbatim at the commit pinned in `UPSTREAM` and built with **zero patches** to upstream source files. All CuBit integration lives in this repository behind hash-checked platform seams.

## Architecture & Seam Surface

CuBit-specific code touches upstream Ladybird through two explicit, SHA-256-guarded mechanisms. If an upstream bump modifies any replaced file, CMake stops at configure time with the file name and new SHA-256 so nothing drifts silently.

### 1. Overlay replacements (`compat/cubit-overlay.cmake`, `compat/overlay/replacements.txt`)
- **4 overlay headers** (`compat/overlay/include/LibIPC/`): `Forward.h`, `Transport.h`, `Attachment.h`, `TransportHandle.h` (plus port-only headers `TransportCuBit.h`, `PipeBridge.h`).
- **6 replacement sources**:
  - `Libraries/LibIPC/TransportSocket.cpp` → `compat/ipc/TransportCuBit.cpp` (IPC over CuBit channels `<cubit/channels.h>`, with direct channel-backed `PipeBridge` and `O_NONBLOCK` propagation)
  - `Libraries/LibIPC/Attachment.cpp` → `compat/ipc/Attachment.cpp`
  - `Libraries/LibIPC/TransportHandle.cpp` → `compat/ipc/TransportHandle.cpp`
  - `Libraries/LibIPC/StartupTransport.cpp` → `compat/ipc/StartupTransport.cpp`
  - `Libraries/LibWebView/Process.cpp` → `compat/webview/Process.cpp` (manifest-based helper launches and per-helper least-privilege place delegation)
  - `Libraries/LibCore/Process.cpp` → `compat/core/Process.cpp` (`procmgr` manifest launches; no `fork`/`exec`)

### 2. Platform seam swaps (`cmake/CMakeLists.txt` `cubit_source_swaps`)
- `Services/Compositor/VSyncScheduler.cpp` → `compositor/VSyncSchedulerCuBit.cpp` (aligned to CuBit Desktop's `display-timing` publication)
- `Services/AudioServer/PlatformAudio.cpp` → `compat/audioserver/PlatformAudioCuBit.cpp` + zero-elaboration Ada bridge `compat/audioserver/cubit_audio_bridge.{ads,adb}` (48 kHz stereo PCM over `CuBit.Audio` → `mixer.svc` → `hda.drv`, with automatic `NullPlaybackStream` fallback when `mixer` is absent)
- All 7 helper Linux sandboxes (`RequestServer`, `WebContent` (`RendererSandboxLinux.cpp`), `ImageDecoder`, `Compositor`, `MediaServer`, `AudioServer`, `VideoDecoderServer`) → `compat/sandbox/SandboxCuBit.cpp` (fail-closed `<cubit/confinement.h>` verification)

### 3. Native frontend & manifests
- `frontend/`: native CuBit Desktop browser window (`ladybird-browser.app`) and Linux/SDL host harness (`frontend/host/`).
- `manifests/`: least-privilege CCL manifests for every shipped helper:
  - `ImageDecoder`, `MediaServer`, `VideoDecoderServer`: `@system/ladybird/data` (read-only) only — no network, no profile, no writes, no display, no audio.
  - `AudioServer`: `@system/ladybird/data` (read-only) + optional `mixer` endpoint only.
  - `WebContent`, `Compositor`: `@system/ladybird/data` + `@system/ladybird` (read-only, needed for `realpath` font discovery; `Compositor` also holds read-only `display-timing`) — no network, no profile, no writes.
  - `RequestServer`: `@system/ladybird/data` (read-only), `@system/ladybird/certs` (read-only), `@system/ladybird-profile/cache` (read+write+create), and outbound TCP (`network`) only.
  - `Hub`: process broker (`may_launch` for the 7 helpers, shared network/filesystem/optional `mixer` delegation, no display).

## Building & Staging

Run inside CuBit's Nix development shell (`nix develop /path/to/cubit`):

```bash
# Build & stage the graphical browser + all 8 helpers (signed for CuBit)
CUBIT_REPO=/path/to/cubit \
CUBIT_SIGNING=/path/to/signing \
LADYBIRD_WORK=/path/to/work \
  bash scripts/stage-frontend.sh /path/to/stage/cubit

# Build & stage both CuBit and the Linux-hosted musl twin (for pixel-comparison & sandbox tests)
CUBIT_REPO=/path/to/cubit \
CUBIT_SIGNING=/path/to/signing \
LADYBIRD_WORK=/path/to/work \
  bash scripts/stage-headless.sh /path/to/stage

# Build & stage the LibIPC TestConnection + peer benchmark/regression binaries
CUBIT_REPO=/path/to/cubit \
CUBIT_SIGNING=/path/to/signing \
LADYBIRD_WORK=/path/to/work \
  bash scripts/stage-browser.sh /path/to/stage/ipc TestConnection ladybird-ipc-peer
```

## Upgrading Upstream Ladybird

Because upstream Ladybird carries **0 patches**, most releases are a straightforward, bounded checklist:

1. **Pin the new upstream commits in `UPSTREAM`**:
   - Update `ladybird` to the new release commit/tag.
   - Update `vcpkg` to match the new Ladybird `vcpkg.json` `builtin-baseline` (`scripts/checkout.sh` checks that they agree).
2. **Refresh offline dependencies**:
   - Run `scripts/build-deps.sh --fetch` (fetches updated vcpkg ports, Rust crates, HSTS/CA caches, and rebuilds static musl deps for both CuBit and the Linux-musl twin).
   - If ICU bumped versions, check that `icudt*l.dat` paths in `frontend/native/manifest.ccl` and `manifests/*.ccl` match the staged filename.
3. **Configure & reconcile hash-guarded seams**:
   - Run `scripts/build-browser.sh cubit`.
   - For any SHA-256 mismatch reported by `compat/cubit-overlay.cmake` or `cmake/CMakeLists.txt`:
     - Diff the old vs. new upstream file (`git -C "$LADYBIRD_WORK/ladybird" diff OLD..NEW -- <path>`).
     - Port any signature or behavioral changes into the corresponding file in `compat/` or `compositor/`.
     - Update the pinned SHA-256 in `compat/overlay/replacements.txt` or `cmake/CMakeLists.txt`.
   - Expect `compat/ipc/TransportCuBit.cpp` and `compat/webview/Process.cpp` to be the two widest seams when upstream refactors `LibIPC::Transport` or `WebView::Process`.
4. **Check for new helper processes**:
   - If upstream introduces a new helper under `Services/<Helper>/`:
     1. Add a least-privilege manifest `manifests/<Helper>.ccl` (start with `@system/ladybird/data` read-only only; grant more only when proven necessary).
     2. Add `(Launch "ladybird-<helper>.app")` to `manifests/Hub.ccl`.
     3. Add its `SandboxLinux.cpp` SHA-256 swap + `CUBIT_SANDBOX_<HELPER>` definition in `cmake/CMakeLists.txt`, and wire it into `compat/sandbox/SandboxCuBit.cpp`.
     4. Add its least-privilege place delegation rule in `compat/webview/Process.cpp`.
     5. Add `<Helper>` to `scripts/build-browser.sh`, `scripts/stage-frontend.sh`, and `scripts/stage-headless.sh`.
5. **Check for new POSIX/Linux syscalls or libc requirements**:
   - Test on the Linux-hosted musl twin first (`scripts/stage-headless.sh`), then boot on CuBit KVM. Any missing syscall or `ioctl`/`fcntl` flag will surface immediately in serial logs (`report_unsupported` / `errno=38`).
6. **Verify before landing**:
   - Rebuild stages (`stage-headless.sh` + `stage-browser.sh ... TestConnection ladybird-ipc-peer`).
   - Run CuBit's KVM regressions (`--accel kvm`): `ladybird-ipc`, `ladybird-sandbox`, `ladybird-page` (pixel-identical against the Linux-hosted twin), `ladybird-https`, `ladybird-browser`, and `ladybird-menu`.
   - Smoke-test live HTTPS + HTML5 `<video>` + `AudioServer` (`mixer.svc` zero-underrun playback) under KVM.
