# SPDX-License-Identifier: GPL-3.0-or-later
# Ladybird for CuBit: the top level of Ladybird's own build without its Qt UI.
#
# Upstream builds its helper processes (Services/) only with
# ENABLE_GUI_TARGETS, and that also adds UI/Qt on every platform but Android.
# CuBit has its own UI (frontend/, when present), so this project does what
# Ladybird's top-level CMakeLists.txt does, in the same order, from the
# pinned, unmodified checkout (LADYBIRD_SOURCE_DIR), and leaves out UI/:
# AK, Libraries, Utilities, Tests (BUILD_TESTING), Services, the resource
# files the UI's build would copy, and then ../frontend. See README.md for
# what frontend/ can rely on.
#
# It mirrors one upstream file, so it records that file's hash: an
# upstream bump that changes it stops the configure here, and this file is
# brought up to date with the change before the hash is.
cmake_minimum_required(VERSION 3.25)

set(LADYBIRD_SOURCE_DIR "" CACHE PATH "The pinned Ladybird checkout (scripts/checkout.sh)")
if (NOT EXISTS "${LADYBIRD_SOURCE_DIR}/Meta/CMake/environment.cmake")
    message(FATAL_ERROR "LADYBIRD_SOURCE_DIR must name a Ladybird checkout (got '${LADYBIRD_SOURCE_DIR}')")
endif()
set(CUBIT_LADYBIRD_VARIANT "" CACHE STRING "cubit (the CuBit libc) or linux-musl (the hosted twin)")
if (NOT CUBIT_LADYBIRD_VARIANT MATCHES "^(cubit|linux-musl)$")
    message(FATAL_ERROR "CUBIT_LADYBIRD_VARIANT must be cubit or linux-musl (got '${CUBIT_LADYBIRD_VARIANT}')")
endif()
set(mirrored_top_level_sha256 5a9ba66224f37fbd9256e4cfbe99e3d6926d8d7956df3d337c7187da64a218bf)
file(SHA256 "${LADYBIRD_SOURCE_DIR}/CMakeLists.txt" upstream_top_level_sha256)
if (NOT upstream_top_level_sha256 STREQUAL mirrored_top_level_sha256)
    message(FATAL_ERROR "Ladybird's top-level CMakeLists.txt is not the one cmake/CMakeLists.txt mirrors "
        "(sha256 ${upstream_top_level_sha256}, mirrored ${mirrored_top_level_sha256}): bring this file up to date with it.")
endif()

# Upstream's code takes the source directory for Ladybird's own: the
# environment (environment.cmake) and ladybird_SOURCE_DIR name Ladybird's
# tree here. CMAKE_SOURCE_DIR stays this directory (CMake sets it afresh in
# every subdirectory anyway). Two upstream uses see that: rust_crate.cmake's
# crates depend on ${CMAKE_SOURCE_DIR}/rust-toolchain.toml, so Ladybird's is
# copied here (git-ignored), and Utilities' version string takes `git
# rev-parse HEAD` there, which is this repository's commit (it pins
# Ladybird's, UPSTREAM).
configure_file("${LADYBIRD_SOURCE_DIR}/rust-toolchain.toml" "${CMAKE_CURRENT_SOURCE_DIR}/rust-toolchain.toml" COPYONLY)
set(ENV{LADYBIRD_SOURCE_DIR} "${LADYBIRD_SOURCE_DIR}")
include("${LADYBIRD_SOURCE_DIR}/Meta/CMake/environment.cmake")
include("${LADYBIRD_SOURCE_DIR}/Meta/CMake/use_linker.cmake")
if (CMAKE_TOOLCHAIN_FILE MATCHES "vcpkg.cmake$")
    set(CMAKE_PROJECT_ladybird_INCLUDE_BEFORE "${LADYBIRD_SOURCE_DIR}/Meta/CMake/vcpkg/generate_vcpkg_toolchain_variables.cmake")
endif()

project(ladybird
    VERSION 0.1.0
    LANGUAGES C CXX
    DESCRIPTION "Ladybird Web Browser for CuBit"
    HOMEPAGE_URL "https://ladybird.org"
)
set(CUBIT_LADYBIRD_PORT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(ladybird_SOURCE_DIR "${LADYBIRD_SOURCE_DIR}")
set(PROJECT_SOURCE_DIR "${LADYBIRD_SOURCE_DIR}")

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if (POLICY CMP0174)
    cmake_policy(SET CMP0174 NEW)
endif()

list(APPEND CMAKE_MODULE_PATH "${LADYBIRD_SOURCE_DIR}/Meta/CMake")

# Ladybird's browser libraries (LibWeb, LibWebView ...) and helpers are its
# "GUI targets", and with them on its dependency check looks for Qt
# (check_for_dependencies.cmake), which only UI/Qt uses. Nothing here builds
# UI/Qt, so that lookup finds an empty package: Qt6 6.10 whose components
# are interface targets with no headers and no libraries. Anything that did
# link one would fail to compile or link; nothing can link Qt by accident.
set(ENABLE_GUI_TARGETS ON CACHE BOOL "Ladybird's browser libraries and helper processes" FORCE)
set(no_qt "${CMAKE_BINARY_DIR}/cubit-no-qt")
file(WRITE "${no_qt}/Qt6ConfigVersion.cmake" [[
set(PACKAGE_VERSION 6.10.0)
set(PACKAGE_VERSION_COMPATIBLE TRUE)
]])
file(WRITE "${no_qt}/Qt6Config.cmake" [[
# Written by cubit-ladybird cmake/CMakeLists.txt: Qt for the dependency check only.
set(Qt6_FOUND TRUE)
foreach(component IN LISTS Qt6_FIND_COMPONENTS)
    set(Qt6${component}_FOUND TRUE)
    set(Qt6_${component}_FOUND TRUE)
    if (NOT TARGET Qt6::${component})
        add_library(Qt6::${component} INTERFACE IMPORTED)
    endif()
endforeach()
]])
set(Qt6_DIR "${no_qt}" CACHE PATH "" FORCE)

include(cmake_options)
include(compile_options)
# musl's struct msghdr has padding members (__pad1, __pad2) that glibc's has
# not, so upstream's designated initializers of it leave fields out, which
# -Wextra warns about and upstream's -Werror makes fatal. Kept as a warning.
add_compile_options(-Wno-error=missing-field-initializers)
# On CuBit (static builds, no dlopen of .so), LibMediaCodecs links the static
# FFmpeg archives directly rather than probing for libavcodec-ladybird.so.
set(mirrored_check_deps_sha256 eede432775bf705944efc30c2676b49a824c93770e86ef27d12064df50fb7520)
file(SHA256 "${LADYBIRD_SOURCE_DIR}/Meta/CMake/check_for_dependencies.cmake" upstream_check_deps_sha256)
if (NOT upstream_check_deps_sha256 STREQUAL mirrored_check_deps_sha256)
    message(FATAL_ERROR "Ladybird's Meta/CMake/check_for_dependencies.cmake changed (sha256 ${upstream_check_deps_sha256}, "
        "mirrored ${mirrored_check_deps_sha256}): review static FFmpeg handling in cmake/CMakeLists.txt.")
endif()
file(READ "${LADYBIRD_SOURCE_DIR}/Meta/CMake/check_for_dependencies.cmake" _check_deps_text)
string(REPLACE
    "include(\"\${CMAKE_CURRENT_LIST_DIR}/find_program.cmake\")"
    "include(\"${LADYBIRD_SOURCE_DIR}/Meta/CMake/find_program.cmake\")"
    _check_deps_text "${_check_deps_text}")
string(REPLACE
    "if (LINUX AND NOT ANDROID)\n    foreach (library IN ITEMS AVCODEC LIBSWRESAMPLE)"
    "if (FALSE)\n    foreach (library IN ITEMS AVCODEC LIBSWRESAMPLE)"
    _check_deps_text "${_check_deps_text}")
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/cubit-cmake")
file(WRITE "${CMAKE_BINARY_DIR}/cubit-cmake/check_for_dependencies.cmake" "${_check_deps_text}")
list(PREPEND CMAKE_MODULE_PATH "${CMAKE_BINARY_DIR}/cubit-cmake")

include(check_for_dependencies)
include(ladybird_helper_processes)
include(revision)

if (ENABLE_ALL_THE_DEBUG_MACROS)
    include(all_the_debug_macros)
endif()

include(setup_ccache)

if (ENABLE_COMPILETIME_FORMAT_CHECK)
    add_compile_definitions(ENABLE_COMPILETIME_FORMAT_CHECK)
endif()

# GCC: no Clang plugins (upstream adds them for Clang host builds only).
add_library(JSClangPlugin INTERFACE)
add_library(GenericClangPlugin INTERFACE)

set(ORIGINAL_CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS}")
set(ORIGINAL_CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS}")
set(ORIGINAL_CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${LINKER_FLAGS}")
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} ${LINKER_FLAGS}")
set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} ${LINKER_FLAGS}")

include_directories(${LADYBIRD_SOURCE_DIR})
include_directories(${LADYBIRD_SOURCE_DIR}/Libraries)
include_directories(${LADYBIRD_SOURCE_DIR}/Services)
include_directories(${CMAKE_BINARY_DIR})
include_directories(${CMAKE_BINARY_DIR}/Libraries)
include_directories(${CMAKE_BINARY_DIR}/Services)

include(lagom_install)
# Shadow Meta/CMake/rust_crate.cmake (SHA-256 guarded) so:
# - On CuBit builds, Cargo reads manifests from CUBIT_RUST_WORKSPACE_DIR
#   (staged by cubit-overlay.cmake) while leaving Ladybird's checkout unmodified.
# - On both CuBit and linux-musl builds, host-executed Rust build tools
#   (build_rust_binary, e.g. ua_stylesheet_compiler) link with musl-rust-linker
#   (static Linux musl + libgcc_eh) so they run on the build host.
set(mirrored_rust_crate_sha256 4117d17a0dabbbb23d4225e48cf9bc63beeba32da645920f5df7e316a332c395)
file(SHA256 "${LADYBIRD_SOURCE_DIR}/Meta/CMake/rust_crate.cmake" upstream_rust_crate_sha256)
if (NOT upstream_rust_crate_sha256 STREQUAL mirrored_rust_crate_sha256)
    message(FATAL_ERROR "Ladybird's Meta/CMake/rust_crate.cmake changed (sha256 ${upstream_rust_crate_sha256}, "
        "mirrored ${mirrored_rust_crate_sha256}): review Rust overlay wiring in cmake/CMakeLists.txt.")
endif()
file(READ "${LADYBIRD_SOURCE_DIR}/Meta/CMake/rust_crate.cmake" _rust_crate_text)
string(REPLACE
    "\${CMAKE_CURRENT_FUNCTION_LIST_DIR}"
    "${LADYBIRD_SOURCE_DIR}/Meta/CMake"
    _rust_crate_text "${_rust_crate_text}")
string(REPLACE
    "set(manifest_path \"\${CMAKE_CURRENT_SOURCE_DIR}/\${ARG_MANIFEST_PATH}\")"
    "set(manifest_path \"\${CMAKE_CURRENT_SOURCE_DIR}/\${ARG_MANIFEST_PATH}\")\n    if (DEFINED CUBIT_RUST_WORKSPACE_DIR AND NOT \"\${CUBIT_RUST_WORKSPACE_DIR}\" STREQUAL \"\")\n        file(RELATIVE_PATH _cubit_manifest_rel \"\${LADYBIRD_SOURCE_DIR}\" \"\${manifest_path}\")\n        if (NOT _cubit_manifest_rel MATCHES \"^\\\\.\\\\.\")\n            set(manifest_path \"\${CUBIT_RUST_WORKSPACE_DIR}/\${_cubit_manifest_rel}\")\n        endif()\n    endif()"
    _rust_crate_text "${_rust_crate_text}")
string(REPLACE
    "    set(cargo_env\n        \"CC_\${target_underscore}=\${CMAKE_C_COMPILER}\"\n        \"CXX_\${target_underscore}=\${CMAKE_CXX_COMPILER}\"\n        \"CARGO_BUILD_RUSTC=\${RUST_RUSTC}\"\n    )"
    "    if (ARG_BINARY)\n        set(_cubit_rust_cc \"${CMAKE_CURRENT_SOURCE_DIR}/../toolchain/musl-cc\")\n        set(_cubit_rust_cxx \"${CMAKE_CURRENT_SOURCE_DIR}/../toolchain/musl-c++\")\n        set(_cubit_rust_linker \"${CMAKE_CURRENT_SOURCE_DIR}/../toolchain/musl-rust-linker\")\n    else()\n        set(_cubit_rust_cc \"\${CMAKE_C_COMPILER}\")\n        set(_cubit_rust_cxx \"\${CMAKE_CXX_COMPILER}\")\n        set(_cubit_rust_linker \"\${CMAKE_C_COMPILER}\")\n    endif()\n    set(cargo_env\n        \"CC_\${target_underscore}=\${_cubit_rust_cc}\"\n        \"CXX_\${target_underscore}=\${_cubit_rust_cxx}\"\n        \"CARGO_BUILD_RUSTC=\${RUST_RUSTC}\"\n    )"
    _rust_crate_text "${_rust_crate_text}")
string(REPLACE
    "            \"CARGO_TARGET_\${target_upper}_LINKER=\${CMAKE_C_COMPILER}\""
    "            \"CARGO_TARGET_\${target_upper}_LINKER=\${_cubit_rust_linker}\""
    _rust_crate_text "${_rust_crate_text}")
file(WRITE "${CMAKE_BINARY_DIR}/cubit-cmake/rust_crate.cmake" "${_rust_crate_text}")
set(LADYBIRD_CARGO_REPLAY OFF CACHE BOOL "Build Rust crates with cargo directly for CuBit overlay workspace" FORCE)
include(rust_crate)
if (LINUX AND HAS_FONTCONFIG AND ENABLE_GUI_TARGETS)
    include(noto_emoji)
endif()
# With -DENABLE_JS_JIT=OFF, upstream's libjs_rust has a JIT-only helper
# (clear_call_caches) that warns on dead_code. Dropping -Dwarnings keeps
# dead_code at warn (so #[expect(dead_code)] in libweb_rust stays fulfilled)
# without failing the build.
string(REPLACE "-Dwarnings " "" RUSTC_TARGET_FLAGS "${RUSTC_TARGET_FLAGS}")
string(REPLACE "-Dwarnings" "" RUSTC_TARGET_FLAGS "${RUSTC_TARGET_FLAGS}")
string(REPLACE "-Dwarnings " "" RUSTC_BINARY_TARGET_FLAGS "${RUSTC_BINARY_TARGET_FLAGS}")
string(REPLACE "-Dwarnings" "" RUSTC_BINARY_TARGET_FLAGS "${RUSTC_BINARY_TARGET_FLAGS}")
set(RUSTC_BINARY_TARGET_FLAGS "${RUSTC_BINARY_TARGET_FLAGS} -Clink-self-contained=no")
# On CuBit, run Tokio/mio on mio's built-in POSIX poll(2) selector and
# self-pipe waker rather than duplicating Linux epoll/eventfd in CuBit libc.
if (CUBIT_LADYBIRD_VARIANT STREQUAL "cubit")
    set(RUSTC_TARGET_FLAGS "${RUSTC_TARGET_FLAGS} --cfg mio_unsupported_force_poll_poll --cfg mio_unsupported_force_waker_pipe")
    set(RUSTC_BINARY_TARGET_FLAGS "${RUSTC_BINARY_TARGET_FLAGS} --cfg mio_unsupported_force_poll_poll --cfg mio_unsupported_force_waker_pipe")
endif()
include(licenses)
include(targets)

add_lagom_library_install_rules(GenericClangPlugin)
add_lagom_library_install_rules(JSClangPlugin)

# Agent 1's CuBit overlay (CuBit builds only): the IPC transport, the
# spawner and the startup-table takeover in LibIPC, LibCore and LibWebView.
# Included before Ladybird's directories, so that its overlay include
# directory comes ahead of Ladybird's for every target; it swaps its sources
# in once every target exists (cmake_language(DEFER) on this directory),
# marking the upstream files they replace HEADER_FILE_ONLY. It carries its
# own guard hashes (README.md lists both kinds of replacement).
if (CUBIT_LADYBIRD_VARIANT STREQUAL "cubit" AND EXISTS "${CUBIT_LADYBIRD_PORT_DIR}/compat/cubit-overlay.cmake")
    include("${CUBIT_LADYBIRD_PORT_DIR}/compat/cubit-overlay.cmake")
endif()

add_subdirectory("${LADYBIRD_SOURCE_DIR}/AK" AK)
add_subdirectory("${LADYBIRD_SOURCE_DIR}/Libraries" Libraries)

# Static FFmpeg linking for LibMediaCodecs on CuBit (no dlopen of .so).
if (TARGET LibMediaCodecs)
    get_target_property(_mc_defs LibMediaCodecs COMPILE_DEFINITIONS)
    if (_mc_defs)
        list(FILTER _mc_defs EXCLUDE REGEX "^LADYBIRD_BUNDLED_(LIBAVCODEC|LIBSWRESAMPLE)=")
        set_target_properties(LibMediaCodecs PROPERTIES COMPILE_DEFINITIONS "${_mc_defs}")
    endif()
    target_link_libraries(LibMediaCodecs PRIVATE PkgConfig::AVCODEC PkgConfig::AVUTIL PkgConfig::LIBSWRESAMPLE)
endif()

add_subdirectory("${LADYBIRD_SOURCE_DIR}/Utilities" Utilities)
include(CTest)
if (BUILD_TESTING)
    add_subdirectory("${LADYBIRD_SOURCE_DIR}/Tests" Tests)
endif()

# Mirror Ladybird's Services/CMakeLists.txt without CameraServer (which requires
# PipeWire on Linux; CuBit has no PipeWire daemon). Guarded by SHA-256 so any
# new upstream helper triggers a deliberate review.
set(mirrored_services_sha256 ad6d68c39f733922ab221c8799ffc58170aea995b65424c30f45f5daf4b52735)
file(SHA256 "${LADYBIRD_SOURCE_DIR}/Services/CMakeLists.txt" upstream_services_sha256)
if (NOT upstream_services_sha256 STREQUAL mirrored_services_sha256)
    message(FATAL_ERROR "Ladybird's Services/CMakeLists.txt changed (sha256 ${upstream_services_sha256}, "
        "mirrored ${mirrored_services_sha256}): update the Services list in cmake/CMakeLists.txt.")
endif()
list(REMOVE_ITEM ladybird_helper_processes CameraServer CrashSymbolizer ScreenCaptureServer)
foreach (service IN ITEMS AudioServer Compositor Hub ImageDecoder MediaServer
        RequestServer SystemProbe VideoDecoderServer WebContent WebDriver WebRTCClient)
    add_subdirectory("${LADYBIRD_SOURCE_DIR}/Services/${service}" "Services/${service}")
endforeach()
if (LINUX)
    foreach (helper IN LISTS ladybird_helper_processes)
        target_sources(${helper} PRIVATE "${LADYBIRD_SOURCE_DIR}/Services/LeakSanitizer.cpp")
    endforeach()
endif()

# What UI/CMakeLists.txt does for every UI: the resource files, copied where
# the helpers look for them (target ladybird_build_resource_files, which the
# test tools depend on), and the helpers in libexec/.
include("${LADYBIRD_SOURCE_DIR}/UI/cmake/ResourceFiles.cmake")
add_custom_target(ladybird_resources)
copy_resources_to_build("${CMAKE_BINARY_DIR}/${IN_BUILD_PREFIX}${CMAKE_INSTALL_DATADIR}/Lagom" ladybird_resources)
add_custom_target(ladybird_build_resource_files DEPENDS ladybird_resources)
set_target_properties(${ladybird_helper_processes} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/${IN_BUILD_PREFIX}${CMAKE_INSTALL_LIBEXECDIR}")

# Where musl's headers differ from glibc's: glibc's <sys/ioctl.h> brings in
# the kernel's <asm/ioctl.h> (_IOC_TYPEMASK ...), which LibSandbox's seccomp
# filter uses; musl's does not. Similarly glibc's <unistd.h> provides
# TEMP_FAILURE_RETRY, which LibCore/Zygote.cpp uses; musl's does not.
target_compile_options(LibSandbox PRIVATE -include asm/ioctl.h)
target_compile_options(LibCore PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/../compat/musl-compat.h")

# Upstream Ladybird 2026.50+ handles musl's TIOCGWINSZ and pwritev2 directly in
# Libraries/LibSandbox/Seccomp.cpp, so twin-seccomp.cmake is no longer needed.

# Source swaps at Ladybird's platform seams, CuBit builds only (the hosted
# twin keeps upstream's files). Each names the upstream file it replaces,
# that file's SHA-256 and the target compiling it: a rename, a move or a
# change upstream stops the configure, so an upstream bump looks at the
# replacement again (README.md).
#   Compositor's create_vsync_scheduler(): on demand, aligned to Desktop's
#   latch deadline (agent 2's compositor/VSyncSchedulerCuBit.cpp), instead
#   of upstream's fixed timer grid.
#   The helpers' sandbox: CuBit's fail-closed confinement check (the
#   phase e agent's compat/sandbox/SandboxCuBit.cpp, one file; each target's
#   CUBIT_SANDBOX_* definition below picks its entry point) instead of
#   upstream's Linux one (Landlock, seccomp). Never SandboxUnimplemented.cpp.
set(cubit_source_swaps
    "compositorservice|Services/Compositor/VSyncScheduler.cpp|831cb2ff89245279b0c5c0cf8970ae53f3ef21838571f26a994ec8284f4209e4|compositor/VSyncSchedulerCuBit.cpp"
    "RequestServer|Services/RequestServer/SandboxLinux.cpp|946613f8b87828e675bb38235c3990fdef1803ed163716f3b640a7e080d4f269|compat/sandbox/SandboxCuBit.cpp"
    "WebContent|Services/RendererSandboxLinux.cpp|16dcdab0c7ccd36020e4011e5c098f5d984354620b0b23e49cf9c27bab84c4ed|compat/sandbox/SandboxCuBit.cpp"
    "ImageDecoder|Services/ImageDecoder/SandboxLinux.cpp|b949297fa6e67bba8064428741a08b06451e3784139c5caaa315f82192f07eb1|compat/sandbox/SandboxCuBit.cpp"
    "Compositor|Services/Compositor/SandboxLinux.cpp|b5c519a2cc12d4da357a0a01e2bf7f47a2f19f06d2c15b01887e2c7cda4e223b|compat/sandbox/SandboxCuBit.cpp"
    "MediaServer|Services/MediaServer/SandboxLinux.cpp|433511dc8307d1e0a35de2a11f8b1467b0117e41c5dd7f3dc981b1246045d1ee|compat/sandbox/SandboxCuBit.cpp"
    "AudioServer|Services/AudioServer/SandboxLinux.cpp|9e1d011f1683ea4d49ca402f130c4da43fe9140a7242596fb687c9679cfcff95|compat/sandbox/SandboxCuBit.cpp"
    "VideoDecoderServer|Services/VideoDecoderServer/SandboxLinux.cpp|e1a5ad0dce9eaaaa0879a601aa058848a95e5100d4044b7a34d76b1165657e07|compat/sandbox/SandboxCuBit.cpp"
    "audioserverservice|Services/AudioServer/PlatformAudio.cpp|ba54cd196ad6ca66984ecc4aaff970013a153355bf31b96d2e5185dae2f95e41|compat/audioserver/PlatformAudioCuBit.cpp")
foreach (swap IN LISTS cubit_source_swaps)
    string(REPLACE "|" ";" swap "${swap}")
    list(GET swap 0 swap_target)
    list(GET swap 1 swap_upstream)
    list(GET swap 2 swap_sha256)
    list(GET swap 3 swap_replacement)
    set(upstream_file "${LADYBIRD_SOURCE_DIR}/${swap_upstream}")
    if (NOT EXISTS "${upstream_file}")
        message(FATAL_ERROR "The CuBit source swap for ${swap_upstream} names a file upstream no longer has")
    endif()
    file(SHA256 "${upstream_file}" upstream_sha256)
    if (NOT upstream_sha256 STREQUAL swap_sha256)
        message(FATAL_ERROR "${swap_upstream} changed upstream (sha256 ${upstream_sha256}): check "
            "${swap_replacement} against it, then the hash in cmake/CMakeLists.txt")
    endif()
    get_target_property(swap_sources ${swap_target} SOURCES)
    get_filename_component(swap_name "${swap_upstream}" NAME)
    set(swap_found FALSE)
    set(kept_sources)
    foreach (source IN LISTS swap_sources)
        get_filename_component(source_name "${source}" NAME)
        if (source_name STREQUAL swap_name)
            set(swap_found TRUE)
        else()
            list(APPEND kept_sources "${source}")
        endif()
    endforeach()
    if (NOT swap_found)
        message(FATAL_ERROR "${swap_target} no longer compiles ${swap_upstream}: update the CuBit source swap")
    endif()
    if (CUBIT_LADYBIRD_VARIANT STREQUAL "cubit" AND NOT EXISTS "${CUBIT_LADYBIRD_PORT_DIR}/${swap_replacement}")
        # Until its owner adds it: said loudly, never silently.
        message(WARNING "${swap_replacement} is not in the port yet: this CuBit build's ${swap_target} "
            "compiles upstream's ${swap_upstream}")
    elseif (CUBIT_LADYBIRD_VARIANT STREQUAL "cubit")
        set_property(TARGET ${swap_target} PROPERTY SOURCES ${kept_sources})
        target_sources(${swap_target} PRIVATE "${CUBIT_LADYBIRD_PORT_DIR}/${swap_replacement}")
        # The replacement includes its neighbours' headers as upstream's file does.
        get_filename_component(swap_directory "${upstream_file}" DIRECTORY)
        target_include_directories(${swap_target} PRIVATE "${swap_directory}")
    endif()
endforeach()
if (CUBIT_LADYBIRD_VARIANT STREQUAL "cubit")
    target_compile_definitions(RequestServer PRIVATE CUBIT_SANDBOX_REQUESTSERVER)
    target_compile_definitions(WebContent PRIVATE CUBIT_SANDBOX_WEBCONTENT)
    target_compile_definitions(ImageDecoder PRIVATE CUBIT_SANDBOX_IMAGEDECODER)
    target_compile_definitions(Compositor PRIVATE CUBIT_SANDBOX_COMPOSITOR)
    target_compile_definitions(MediaServer PRIVATE CUBIT_SANDBOX_MEDIASERVER)
    target_compile_definitions(AudioServer PRIVATE CUBIT_SANDBOX_AUDIOSERVER)
    target_compile_definitions(VideoDecoderServer PRIVATE CUBIT_SANDBOX_VIDEODECODERSERVER)
endif()

# CuBit builds only: Desktop's display timing page for the Compositor's
# VSync scheduler (compositor/VSyncSchedulerCuBit.cpp, agent 2's), which
# calls cubit_display_timing_page() when it is linked (a weak reference;
# without it the page is null and the scheduler falls back). The function is
# CuBit's userspace/lib/compositor/display_timing_page.adb, over the user
# runtime's CuBit.Service_Publications: compiled here with CuBit's GNAT and
# user runtime as CuBit's Mesa service compiles its Ada units, and linked
# with the runtime's archive. No binder runs, so the unit must have no
# elaboration code; the build refuses one that has.
set(cubit_display_timing_source "$ENV{CUBIT_REPO}/userspace/lib/compositor/display_timing_page.adb")
set(cubit_user_runtime "$ENV{CUBIT_REPO}/userspace/runtime")
if (CUBIT_LADYBIRD_VARIANT STREQUAL "cubit" AND EXISTS "${cubit_display_timing_source}")
    set(timing_directory "${CMAKE_BINARY_DIR}/cubit-display-timing")
    get_filename_component(binary_real "${CMAKE_BINARY_DIR}" REALPATH)
    set(timing_object "${timing_directory}/display_timing_page.o")
    file(MAKE_DIRECTORY "${timing_directory}")
    add_custom_command(
        OUTPUT "${timing_object}"
        COMMAND gnatmake -q -c -gnatA -gnat2022 -gnatp -O2 -mno-red-zone -fno-pic
                "-ffile-prefix-map=$ENV{CUBIT_REPO}=/ladybird/cubit"
                "-ffile-prefix-map=${CMAKE_BINARY_DIR}=/ladybird/build"
                "-ffile-prefix-map=${binary_real}=/ladybird/build"
                "--RTS=${cubit_user_runtime}" "${cubit_display_timing_source}"
        COMMAND sh -c "! nm --defined-only display_timing_page.o | grep -q ___elab || { echo 'display_timing_page needs elaboration, which never runs' >&2; exit 1; }"
        WORKING_DIRECTORY "${timing_directory}"
        DEPENDS "${cubit_display_timing_source}" "${cubit_user_runtime}/adalib/libgnat-user.a"
        COMMENT "Compiling CuBit's display timing page reader"
        VERBATIM)
    add_custom_target(cubit_display_timing DEPENDS "${timing_object}")
    add_dependencies(Compositor cubit_display_timing)
    target_link_libraries(Compositor PRIVATE "${timing_object}" "${cubit_user_runtime}/adalib/libgnat-user.a")
    # The reference is weak, which takes no archive member: ask for it.
    target_link_options(Compositor PRIVATE "LINKER:--undefined=cubit_display_timing_page")
elseif (CUBIT_LADYBIRD_VARIANT STREQUAL "cubit")
    message(WARNING "${cubit_display_timing_source} is not in this CuBit checkout: the Compositor's "
        "VSync scheduler gets no display timing page")
endif()

# CuBit builds only: AudioServer's CuBit.Audio mixer bridge (zero elaboration,
# same pattern as display_timing_page.adb above).
set(cubit_audio_bridge_source "${CUBIT_LADYBIRD_PORT_DIR}/compat/audioserver/cubit_audio_bridge.adb")
if (CUBIT_LADYBIRD_VARIANT STREQUAL "cubit" AND EXISTS "${cubit_audio_bridge_source}")
    set(audio_bridge_dir "${CMAKE_BINARY_DIR}/cubit-audio-bridge")
    get_filename_component(binary_real "${CMAKE_BINARY_DIR}" REALPATH)
    set(audio_bridge_object "${audio_bridge_dir}/cubit_audio_bridge.o")
    file(MAKE_DIRECTORY "${audio_bridge_dir}")
    add_custom_command(
        OUTPUT "${audio_bridge_object}"
        COMMAND gnatmake -q -c -gnatA -gnat2022 -gnatp -O2 -mno-red-zone -fno-pic
                "-ffile-prefix-map=$ENV{CUBIT_REPO}=/ladybird/cubit"
                "-ffile-prefix-map=${CMAKE_BINARY_DIR}=/ladybird/build"
                "-ffile-prefix-map=${binary_real}=/ladybird/build"
                "--RTS=${cubit_user_runtime}" "${cubit_audio_bridge_source}"
        COMMAND sh -c "! nm --defined-only cubit_audio_bridge.o | grep -q ___elab || { echo 'cubit_audio_bridge needs elaboration, which never runs' >&2; exit 1; }"
        WORKING_DIRECTORY "${audio_bridge_dir}"
        DEPENDS "${cubit_audio_bridge_source}" "${CUBIT_LADYBIRD_PORT_DIR}/compat/audioserver/cubit_audio_bridge.ads"
                "${cubit_user_runtime}/adalib/libgnat-user.a"
        COMMENT "Compiling CuBit's AudioServer mixer bridge"
        VERBATIM)
    add_custom_target(cubit_audio_bridge DEPENDS "${audio_bridge_object}")
    add_dependencies(AudioServer cubit_audio_bridge)
    target_link_libraries(AudioServer PRIVATE "${audio_bridge_object}" "${cubit_user_runtime}/adalib/libgnat-user.a")
    target_link_options(AudioServer PRIVATE "LINKER:--undefined=cubit_audio_open")
endif()

# The port's own directories, each when it has a CMakeLists.txt, after
# every upstream target exists: compat/ (CuBit's files at Ladybird's
# platform seams, which may add sources to upstream targets), net/ (the
# networking checks), and frontend/ (CuBit's UI).
foreach (port_directory IN ITEMS compat net frontend)
    if (EXISTS "${CUBIT_LADYBIRD_PORT_DIR}/${port_directory}/CMakeLists.txt")
        add_subdirectory("${CUBIT_LADYBIRD_PORT_DIR}/${port_directory}" "port-${port_directory}")
    endif()
endforeach()

# Only the Compositor links Skia (upstream's check, on the helpers and WebDriver).
include(check_skia_confinement)
set(processes_without_skia ${ladybird_helper_processes} WebDriver)
list(REMOVE_ITEM processes_without_skia Compositor)
if (TARGET ladybird)
    list(APPEND processes_without_skia ladybird)
endif()
ladybird_check_skia_confinement(${processes_without_skia})

include(packaging)
