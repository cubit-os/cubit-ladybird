# cmake/: Ladybird's build, for CuBit, without the Qt UI

`cmake/CMakeLists.txt` is the top level of the CuBit build of the whole
browser. It is Ladybird's own top-level `CMakeLists.txt`, mirrored step by
step over the pinned, unmodified checkout, minus `UI/`:

1. AK, Libraries, Utilities, then Tests (when `BUILD_TESTING` is on), then
   Services (every helper process);
2. the resource files that `UI/CMakeLists.txt` would copy;
3. this repository's `compat/`, `net/` and **`frontend/`**, in that order,
   each when it has a `CMakeLists.txt`;
4. upstream's check that only the Compositor links Skia.

The configure stops if Ladybird's top-level file is not the one mirrored
(its SHA-256 is recorded in `cmake/CMakeLists.txt`). On an upstream bump,
bring the mirror up to date with the change, then the hash.

## Every upstream file a CuBit build replaces

CuBit-only replacements are made in two places, both in
`cmake/CMakeLists.txt` for `CUBIT_LADYBIRD_VARIANT=cubit` only, and applied
once every upstream target exists. The hosted twin keeps upstream's files.

1. **`cubit_source_swaps`** in `cmake/CMakeLists.txt`: one port file in
   place of one upstream file of one target (table below).
2. **`compat/cubit-overlay.cmake`** (agent 1's, included before Ladybird's
   directories so that its overlay headers come first; its source swaps are
   deferred to the end of the top directory): LibIPC's transport,
   LibCore's spawner and the startup-table takeover in LibIPC, LibCore and
   LibWebView. It marks the upstream files it replaces HEADER_FILE_ONLY, puts
   an overlay include directory ahead of Ladybird's, and checks each
   replaced file against its own recorded hash. The list of those files is
   in that module.

## Source swaps at Ladybird's seams (CuBit builds only)

Where upstream keeps one file per platform behind one function, the CuBit
build compiles the port's file instead. The hosted twin keeps upstream's.
`cubit_source_swaps` in `cmake/CMakeLists.txt` lists each swap with the
target, the upstream file and that file's SHA-256, next to the top-level
hash guard. If the upstream file is renamed, moved or changed, or the target
no longer compiles it, the configure stops. On an upstream bump, check the
replacement against the change, then update the hash.

| Target | Upstream file | Replaced by (owner) | Seam |
|---|---|---|---|
| `compositorservice` | `Services/Compositor/VSyncScheduler.cpp` | `compositor/VSyncSchedulerCuBit.cpp` (agent 2) | `create_vsync_scheduler()`: on demand, aligned to Desktop's latch deadline, not a fixed timer grid |

The replacement is compiled as part of the target, with the upstream file's
directory on its include path.

The CuBit Compositor also links CuBit's
`userspace/lib/compositor/display_timing_page.adb`. That file provides
`cubit_display_timing_page()`, which VSyncSchedulerCuBit.cpp calls through a
weak reference. It is compiled with CuBit's GNAT and user runtime, as
CuBit's Mesa service compiles its Ada units, and linked with
`libgnat-user.a`. A unit with elaboration code is refused. Without that file
in the CuBit checkout, the configure warns and the page is null.

## The hosted twin's seccomp filter (linux-musl builds only)

Upstream's seccomp filter is written against glibc. musl makes two calls it
traps:
- `isatty()` asks `ioctl(fd, TIOCGWINSZ)`, where glibc asks `TCGETS`;
- `pwrite()` tries `pwritev2` first, and takes `pwrite64` only on ENOSYS.

`cmake/twin-seccomp.cmake` makes two counted edits of upstream's
`Libraries/LibSandbox/Seccomp.cpp`. One allows TIOCGWINSZ beside TCGETS; the
other answers pwritev2 with ENOSYS. The file's SHA-256 is pinned. Each edit
inserts before an anchor that must occur exactly once. The edited copy is
generated in the build tree and LibSandbox compiles it in the twin only. On an
upstream bump, check whether musl still needs each edit, then update the hash.

`scripts/build-browser.sh cubit|linux-musl` configures and builds it (the
dependencies come from `scripts/build-deps.sh`). Don't configure it by hand.

## The frontend hook: what `frontend/CMakeLists.txt` can rely on

`frontend/` is added with `add_subdirectory(<port>/frontend port-frontend)`
after Services, compat/ and net/, so everything below is already defined
when it is read. Its binary directory is `${CMAKE_BINARY_DIR}/port-frontend`.

**Targets**, under upstream's own names:
- `LibWebView`, `LibIPC`, `LibCore`, `LibGfx`, `LibURL`, `LibWebCommon`,
  `LibMain`, `LibThreading`, `LibRequests`, `LibHTTP`, `LibWakeLock`,
  `LibGamepad`, `LibDatabase` (with SQLite, statically linked),
  `LibFileSystem`, `AK`, and every other `Lib*` under `Libraries/`. UI/Qt's
  Qt-free files, such as `BookmarkStore.cpp`, build from
  `${LADYBIRD_SOURCE_DIR}/UI/Qt/`. SQLite needs nothing at run time beyond
  the database's writable place. Its temporary files, for large sorts, go
  where the program's temporary directory is.
- `hubipc`, the generated Hub messages. `Hub/HubClientEndpoint.h` and
  `Hub/HubServerEndpoint.h` are in `${CMAKE_BINARY_DIR}/Services`, which is
  on every target's include path. Linking `hubipc` orders the compile after
  their generation.
- the helpers `Hub`, `WebContent`, `RequestServer`, `ImageDecoder`,
  `Compositor` and the rest of `${ladybird_helper_processes}`. Their
  binaries go to `${CMAKE_BINARY_DIR}/libexec`.
- `ladybird_build_resource_files`, the resources in
  `${CMAKE_BINARY_DIR}/share/Lagom`.
- `OpenSSL::SSL` and `OpenSSL::Crypto`, which upstream's UI links.

**Include directories** on every target: `${LADYBIRD_SOURCE_DIR}`,
`${LADYBIRD_SOURCE_DIR}/Libraries`, `${LADYBIRD_SOURCE_DIR}/Services`,
`${CMAKE_BINARY_DIR}`, `${CMAKE_BINARY_DIR}/Libraries` and
`${CMAKE_BINARY_DIR}/Services`, as upstream sets them.

**Variables:**
- `LADYBIRD_SOURCE_DIR`, the pinned Ladybird checkout. `CMAKE_SOURCE_DIR`,
  `ladybird_SOURCE_DIR` and `PROJECT_SOURCE_DIR` also name it, because
  upstream's helpers assume them.
- `CUBIT_LADYBIRD_PORT_DIR`, this repository.
- `CUBIT_LADYBIRD_VARIANT`, either `cubit` or `linux-musl` (the hosted twin).
- `ladybird_helper_processes` and `IN_BUILD_PREFIX`, as upstream.

**Functions:** upstream's, as UI/Qt uses them: `compile_ipc`,
`ladybird_lib`, `import_rust_crate`, `lagom_generate_export_header`,
`copy_resources_to_build` and the rest of `Meta/CMake/*.cmake`.

**Conventions:**
- Name the UI executable `ladybird`. Upstream's UI does, the Skia
  confinement check then covers it, and `add_dependencies(ladybird
  ${ladybird_helper_processes})` builds the helpers with it.
- Leave Hub in its own process, as upstream's Linux UI does: define
  `LADYBIRD_HUB_IN_OWN_PROCESS` on the UI target, and don't link
  `hubservice`.
- Don't use Qt. `Qt6::*` exist only as empty targets for upstream's
  dependency check, so anything that links one fails to compile or link.

## Variants

- **`cubit`** links with the CuBit libc (`toolchain/cubit.cmake`).
- **`linux-musl`** links the same objects against musl, so it runs on Linux
  (`toolchain/linux-musl.cmake`).

Both variants link one set of dependencies, `deps/installed/x64-linux-musl`.
