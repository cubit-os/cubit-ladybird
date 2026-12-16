# SPDX-License-Identifier: GPL-3.0-or-later
# The CuBit compatibility layer's programs (cmake/CMakeLists.txt adds this
# directory after Services). CuBit builds only.
#
# TestConnection: Ladybird's own Tests/LibIPC/TestConnection.cpp,
# unmodified, built against LibIPC with TransportCuBit (phase b).
# Upstream's TestLibIPC suite also holds TestTransportSocket and
# TestRustEchoServer, which test the Unix socket transport CuBit does not
# have, and TestDecoder, which opens /dev/null and memfd descriptors CuBit
# does not have (yet: shared memory over grants), so this target takes
# TestConnection.cpp only.
if (NOT CUBIT_LADYBIRD_VARIANT STREQUAL "cubit")
    return()
endif()

ladybird_test("${LADYBIRD_SOURCE_DIR}/Tests/LibIPC/TestConnection.cpp" LibIPC
    NAME TestConnection NO_TEST LIBS LibIPC LibThreading)

# ladybird-ipc-peer (compat/tests/ipc-peer.cpp): LibIPC between two CuBit
# processes, through launch_program and TransportHandles both ways.
add_executable(ladybird-ipc-peer tests/ipc-peer.cpp)
target_include_directories(ladybird-ipc-peer PRIVATE "${CUBIT_LADYBIRD_PORT_DIR}")
target_link_libraries(ladybird-ipc-peer PRIVATE LibIPC LibCore LibMain LibThreading)

# LibWebView's profile coordination (BrowserProcess::connect: a Unix socket
# and a PID file in the profile's runtime directory) is replaced at link
# time by compat/webview/BrowserProcessCuBit.cpp: every Hub is the main
# process of its profile. The wrap is on LibWebView's interface, so every
# program linking it takes it; the source refers to the upstream function by
# the same mangled name (__real_), so a rename upstream fails the link. The
# name is also in BrowserProcessCuBit.cpp.
set(cubit_browser_process_connect
    "_ZN7WebView14BrowserProcess7connectERKN2AK6VectorINS1_10ByteStringELm0ELNS1_14FastLastAccessE0EEENS_9NewWindowENS1_10StringViewES9_NS1_8OptionalIiEENSA_INS1_12UnixDateTimeEEE")
target_sources(LibWebView PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/webview/BrowserProcessCuBit.cpp")
target_link_options(LibWebView INTERFACE "LINKER:--wrap=${cubit_browser_process_connect}")

# ladybird-sandbox-check (compat/tests/sandbox-check.cpp): the helpers'
# CuBit sandbox refuses a WebContent holding more than its own, and lets one
# through that holds only that.
add_executable(ladybird-sandbox-check tests/sandbox-check.cpp)
target_include_directories(ladybird-sandbox-check PRIVATE "${CUBIT_LADYBIRD_PORT_DIR}")
target_link_libraries(ladybird-sandbox-check PRIVATE LibIPC LibCore LibMain)

# The Hub's system probe (compat/webview/SystemProbeCuBit.cpp): in a build
# that neither paints nor decodes video through Vulkan, nothing reads its
# report, so the SystemProbe helper is not staged and the wrap reports the
# empty facts it would. A Vulkan build gets upstream's launch unchanged.
set(cubit_system_probe_launch
    "_ZN7WebView17SystemProbeClient6launchERKN2AK8OptionalIN3Gfx17GpuDeviceIdentityEEENS1_8FunctionIFvRKN16PlatformFeatures11SystemFactsEEEE")
target_sources(LibWebView PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/webview/SystemProbeCuBit.cpp")
target_link_options(LibWebView INTERFACE "LINKER:--wrap=${cubit_system_probe_launch}")

# RequestServer's HTTP disk cache is disabled directly inside our CuBit Rust
# overlay (compat/overlay/rust/requestserver_service/lib.rs) until FS-036
# cross-process file locks land.

# Core::File::open_regular_file_or_directory walks from "/" using O_PATH +
# openat(), which CuBit's least-privilege filesystem scopes rightly refuse
# (helpers hold @system/ladybird-profile, not "/"). Wrap it on LibCore's
# interface so direct canonical-path open + fstat check runs on CuBit.
set(cubit_open_regular_file_or_dir "_ZN4Core4File30open_regular_file_or_directoryEN2AK10StringViewE")
target_sources(LibCore PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core/OpenRegularFileCuBit.cpp")
target_link_options(LibCore INTERFACE "LINKER:--wrap=${cubit_open_regular_file_or_dir}")
