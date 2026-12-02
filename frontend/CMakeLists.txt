# The CuBit browser window's C++ half (frontend/core): the Hub client that
# the toolkit window (frontend/app, Ada) drives through cubit_browser.h.
#
# Two ways in:
#  - As a subdirectory of the port's Qt-free Ladybird project (cmake/,
#    which adds this file when it exists): Ladybird's targets are there.
#  - Standalone, against an existing Ladybird build tree (the hosted Linux
#    build): scripts/build-frontend.sh runs cmake/ladybird-tree.py on the
#    tree and passes -DLADYBIRD_TREE_FILE=... ; the tree's own compile
#    options and libraries are used, so types have Ladybird's layouts.
#
# Either way it builds cubit_browser_core (a static library), the core's
# headless smoke test, and link-arguments.txt: what the window's final link
# (gprbuild) adds to link the core.
#
# Copyright (C) 2026 Jon Andrew
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.25)

if (NOT TARGET LibWebView)
    project(CuBitBrowser LANGUAGES C CXX)
    if (NOT LADYBIRD_TREE_FILE)
        message(FATAL_ERROR "Standalone: pass -DLADYBIRD_TREE_FILE= (cmake/ladybird-tree.py's output)")
    endif()
    include(${LADYBIRD_TREE_FILE})
    add_library(cubit_browser_ladybird INTERFACE)
    target_compile_options(cubit_browser_ladybird INTERFACE ${LADYBIRD_COMPILE_OPTIONS})
    target_link_libraries(cubit_browser_ladybird INTERFACE ${LADYBIRD_LINK_LIBRARIES})
    target_link_options(cubit_browser_ladybird INTERFACE ${LADYBIRD_LINK_OPTIONS})
    set(CUBIT_BROWSER_LADYBIRD cubit_browser_ladybird)
    set(HUB_ENDPOINT_DIR "${LADYBIRD_BUILD_DIR}/Services/Hub")
else()
    set(CUBIT_BROWSER_LADYBIRD LibWebView LibIPC LibCore LibGfx LibURL LibWebCommon LibDatabase LibFileSystem hubipc)
    if (NOT HUB_ENDPOINT_DIR)
        set(HUB_ENDPOINT_DIR "${CMAKE_BINARY_DIR}/Services/Hub")
    endif()
endif()

# Which system the core is for: CuBit builds are static Linux/musl programs
# too (CMAKE_SYSTEM_NAME is Linux), so the port's variant decides
# (cmake/README.md): cubit, or linux-musl, the hosted twin. Standalone, an
# unset variant is the hosted one.
if (NOT CUBIT_LADYBIRD_VARIANT)
    set(CUBIT_LADYBIRD_VARIANT linux-musl)
endif()
if (CUBIT_LADYBIRD_VARIANT STREQUAL "cubit")
    set(CUBIT_BROWSER_HUB_LAUNCH core/HubLaunchCuBit.cpp)
elseif (CUBIT_LADYBIRD_VARIANT STREQUAL "linux-musl")
    set(CUBIT_BROWSER_HUB_LAUNCH core/HubLaunchLinux.cpp)
else()
    message(FATAL_ERROR "CUBIT_LADYBIRD_VARIANT is cubit or linux-musl, not '${CUBIT_LADYBIRD_VARIANT}'")
endif()

# The HubClient messages the window ignores, from the generated endpoint.
set(ignored "${CMAKE_CURRENT_BINARY_DIR}/generated/HubLinkIgnored.inc")
add_custom_command(
    OUTPUT "${ignored}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/core/gen-hub-stubs.py"
            "${HUB_ENDPOINT_DIR}/HubClientEndpoint.h" "${CMAKE_CURRENT_SOURCE_DIR}/core/HubLink.h" "${ignored}"
    DEPENDS "${HUB_ENDPOINT_DIR}/HubClientEndpoint.h" core/HubLink.h core/gen-hub-stubs.py
    COMMENT "Generating the ignored Hub messages"
    VERBATIM)

# Ladybird's bookmark store has no Qt in it, but lives under UI/Qt: built
# here from the checkout, unchanged.
if (NOT EXISTS "${LADYBIRD_SOURCE_DIR}/UI/Qt/BookmarkStore.cpp")
    message(FATAL_ERROR "LADYBIRD_SOURCE_DIR must name the Ladybird checkout (got '${LADYBIRD_SOURCE_DIR}')")
endif()

add_library(cubit_browser_core STATIC
    core/BrowserCore.cpp
    core/HubLink.cpp
    core/KeyCodes.cpp
    core/Latency.cpp
    core/Stores.cpp
    core/WebUIPages.cpp
    "${LADYBIRD_SOURCE_DIR}/UI/Qt/BookmarkStore.cpp"
    ${CUBIT_BROWSER_HUB_LAUNCH}
    "${ignored}")
target_include_directories(cubit_browser_core PUBLIC core "${LADYBIRD_SOURCE_DIR}" PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
if (CUBIT_LADYBIRD_VARIANT STREQUAL "cubit")
    # compat/launch/LadybirdLaunch.h, the port's CuBit launch (agent 1's).
    target_include_directories(cubit_browser_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
endif()
target_link_libraries(cubit_browser_core PUBLIC ${CUBIT_BROWSER_LADYBIRD})
set_target_properties(cubit_browser_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_executable(cubit-browser-smoke tests/hub_smoke.cpp)
target_link_libraries(cubit-browser-smoke PRIVATE cubit_browser_core)

# The window on CuBit (phase c2): the Ada half (native/browser_ui.gpr: the
# window, its view and CuBit's toolkit, a standalone library on CuBit's user
# runtime) built with CuBit's own gprbuild configuration, and the program
# `ladybird` (upstream's UI name; frontend/native/main.cpp) linking it with
# the core. Needs, in $CUBIT_REPO, the user runtime, the libc and the
# toolkit's native fonts (make -C kernel user_runtime libc ui-fonts-native;
# scripts/stage-frontend.sh makes them).
if (TARGET LibWebView AND CUBIT_LADYBIRD_VARIANT STREQUAL "cubit")
    set(cubit_repo "$ENV{CUBIT_REPO}")
    if (NOT EXISTS "${cubit_repo}/userspace/lib/ui/cubit-ui.ads")
        message(FATAL_ERROR "CUBIT_REPO must name a CuBit checkout for the window (got '${cubit_repo}')")
    endif()
    execute_process(
        COMMAND make -s --no-print-directory -C "${cubit_repo}/kernel" print-native-gprbuild-config
        OUTPUT_VARIABLE cubit_gprbuild_config OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    separate_arguments(cubit_gprbuild_config UNIX_COMMAND "${cubit_gprbuild_config}")
    set(ui_out "${CMAKE_CURRENT_BINARY_DIR}/browser-ui")
    set(ui_library "${ui_out}/lib/libcubit_browser_ui.a")
    file(GLOB ui_sources CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/native/*.ad?" "${CMAKE_CURRENT_SOURCE_DIR}/app/*.ad?"
        "${cubit_repo}/userspace/lib/ui/*.ad?" "${cubit_repo}/userspace/lib/compositor/*.ad?")
    add_custom_command(
        OUTPUT "${ui_library}"
        COMMAND "${CMAKE_COMMAND}" -E env "GPR_PROJECT_PATH=${cubit_repo}/userspace/lib/ui"
                alr exec -- gprbuild ${cubit_gprbuild_config} -p -q -j8
                -P "${CMAKE_CURRENT_SOURCE_DIR}/native/browser_ui.gpr" "-XCUBIT=${cubit_repo}" "-XOUT=${ui_out}"
        WORKING_DIRECTORY "${cubit_repo}/kernel"
        DEPENDS ${ui_sources} "${CMAKE_CURRENT_SOURCE_DIR}/native/browser_ui.gpr"
        COMMENT "Building the browser window's Ada half (CuBit's toolkit)"
        VERBATIM)
    add_custom_target(cubit_browser_ui DEPENDS "${ui_library}")
    add_executable(ladybird native/main.cpp)
    # Where build-browser.sh collects programs.
    set_target_properties(ladybird PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    add_dependencies(ladybird cubit_browser_ui ${ladybird_helper_processes})
    target_compile_definitions(ladybird PRIVATE LADYBIRD_HUB_IN_OWN_PROCESS)
    target_link_libraries(ladybird PRIVATE cubit_browser_core "${ui_library}"
        "${cubit_repo}/userspace/rust/build/font-native/libcubit_fonts.a"
        "${cubit_repo}/userspace/runtime/adalib/libgnat-user.a")
    # The Ada secondary stack of the window's thread (browser_secondary_stack.ads).
    target_link_options(ladybird PRIVATE "LINKER:--wrap=__gnat_get_secondary_stack")
endif()

# The CuBit Compositor's latch scheduler (compositor/), against a stand-in
# publication: hosted only, where the Compositor's own headers are at hand.
# (In the CuBit build the port's CMake puts it in the Compositor itself,
# for the cubit variant only.)
if (NOT TARGET LibWebView AND CUBIT_LADYBIRD_VARIANT STREQUAL "linux-musl")
    add_executable(cubit-vsync-test tests/vsync_scheduler_test.cpp ../compositor/VSyncSchedulerCuBit.cpp)
    target_link_libraries(cubit-vsync-test PRIVATE cubit_browser_ladybird)
endif()

# What the window's gprbuild link adds: the core and what it links.
if (NOT TARGET LibWebView)
    list(JOIN LADYBIRD_LINK_LIBRARIES "\n" libraries)
    list(JOIN LADYBIRD_LINK_OPTIONS "\n" options)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/link-arguments.txt"
        CONTENT "$<TARGET_FILE:cubit_browser_core>\n${libraries}\n${options}\n-lstdc++\n-lm\n-pthread\n")
endif()
