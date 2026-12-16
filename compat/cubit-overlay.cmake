# CuBit Ladybird port
# Copyright (C) 2026 Jon Andrew
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The port files: CuBit's own implementations at Ladybird's seams (the IPC
# transport, process spawning, the startup-table takeover), swapped in at
# configure time with Ladybird's tree untouched (zero patches). Included
# for CuBit builds only, from the top level, after the source swaps and
# before compat/, net/ and frontend/.
#
# compat/overlay/replacements.txt lists each swap, one per line:
#   source TARGET UPSTREAM_PATH UPSTREAM_SHA256 REPLACEMENT_PATH
#     REPLACEMENT_PATH (relative to the port repository) is compiled into
#     TARGET instead of UPSTREAM_PATH (relative to Ladybird's tree), which
#     stays in the target but is not compiled (HEADER_FILE_ONLY).
#   header UPSTREAM_PATH UPSTREAM_SHA256 OVERLAY_PATH
#     OVERLAY_PATH (relative to compat/overlay/include) shadows the header
#     UPSTREAM_PATH: the overlay include directory comes before Ladybird's.
#   rust CRATE_PATH UPSTREAM_PATH UPSTREAM_SHA256 REPLACEMENT_PATH
#     The same for a file of one of Ladybird's Rust crates (applied by the
#     crate's build, compat/overlay/rust).
# Every UPSTREAM_SHA256 is checked before anything is swapped: an upstream
# change to a replaced file refuses the configure, naming the file, so each
# rebase hazard becomes one file to review. Replace whole files only where
# a seam forces it.

if(NOT DEFINED LADYBIRD_SOURCE_DIR)
    message(FATAL_ERROR "cubit-overlay: LADYBIRD_SOURCE_DIR is not set")
endif()

set(CUBIT_PORT_DIR "${CMAKE_CURRENT_LIST_DIR}/.." CACHE INTERNAL "The CuBit Ladybird port repository")
cmake_path(NORMAL_PATH CUBIT_PORT_DIR)
set(CUBIT_OVERLAY_INCLUDE_DIR "${CMAKE_CURRENT_LIST_DIR}/overlay/include")
set(_cubit_overlay_list "${CMAKE_CURRENT_LIST_DIR}/overlay/replacements.txt")

set(CUBIT_OVERLAY_SOURCES "")
set(CUBIT_OVERLAY_HEADERS 0)
set(CUBIT_OVERLAY_RUST "")
set(_cubit_overlay_stale "")

if(EXISTS "${_cubit_overlay_list}")
    file(STRINGS "${_cubit_overlay_list}" _cubit_overlay_lines)
    foreach(_line IN LISTS _cubit_overlay_lines)
        string(STRIP "${_line}" _line)
        if(_line STREQUAL "" OR _line MATCHES "^#")
            continue()
        endif()
        string(REGEX REPLACE "[ \t]+" ";" _fields "${_line}")
        list(GET _fields 0 _kind)
        if(_kind STREQUAL "source" OR _kind STREQUAL "rust")
            list(LENGTH _fields _count)
            if(NOT _count EQUAL 5)
                message(FATAL_ERROR "cubit-overlay: malformed line: ${_line}")
            endif()
            list(GET _fields 2 _upstream)
            list(GET _fields 3 _hash)
        elseif(_kind STREQUAL "header")
            list(LENGTH _fields _count)
            if(NOT _count EQUAL 4)
                message(FATAL_ERROR "cubit-overlay: malformed line: ${_line}")
            endif()
            list(GET _fields 1 _upstream)
            list(GET _fields 2 _hash)
        else()
            message(FATAL_ERROR "cubit-overlay: unknown kind '${_kind}': ${_line}")
        endif()
        set(_path "${LADYBIRD_SOURCE_DIR}/${_upstream}")
        if(NOT EXISTS "${_path}")
            list(APPEND _cubit_overlay_stale "${_upstream} (gone upstream)")
            continue()
        endif()
        file(SHA256 "${_path}" _actual)
        if(NOT _actual STREQUAL _hash)
            list(APPEND _cubit_overlay_stale "${_upstream} (now ${_actual})")
            continue()
        endif()
        if(_kind STREQUAL "source")
            list(APPEND CUBIT_OVERLAY_SOURCES "${_line}")
        elseif(_kind STREQUAL "header")
            math(EXPR CUBIT_OVERLAY_HEADERS "${CUBIT_OVERLAY_HEADERS} + 1")
        else()
            list(APPEND CUBIT_OVERLAY_RUST "${_line}")
        endif()
    endforeach()
endif()

if(_cubit_overlay_stale)
    list(JOIN _cubit_overlay_stale "\n  " _stale_text)
    message(FATAL_ERROR
        "cubit-overlay: upstream changed files the port replaces; review each "
        "against its replacement, then record the new hash in "
        "compat/overlay/replacements.txt:\n  ${_stale_text}")
endif()

# Shadowing headers: before Ladybird's include directories, for every
# target defined from here on.
if(CUBIT_OVERLAY_HEADERS GREATER 0)
    include_directories(BEFORE "${CUBIT_OVERLAY_INCLUDE_DIR}")
endif()

# Rust crate overlays: stage a symlink-shadowed Cargo workspace view in the
# build directory so Cargo compiles CuBit's SHA-256-guarded replacements while
# Ladybird's own checkout stays 100% unmodified.
set(CUBIT_RUST_WORKSPACE_DIR "")
if(CUBIT_OVERLAY_RUST)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(CUBIT_RUST_WORKSPACE_DIR "${CMAKE_BINARY_DIR}/cubit-rust-workspace")
    set(_cubit_rust_stage_args
        --upstream "${LADYBIRD_SOURCE_DIR}"
        --port "${CUBIT_PORT_DIR}"
        --out "${CUBIT_RUST_WORKSPACE_DIR}")
    foreach(_line IN LISTS CUBIT_OVERLAY_RUST)
        string(REGEX REPLACE "[ \t]+" ";" _fields "${_line}")
        list(GET _fields 2 _upstream)
        list(GET _fields 4 _replacement)
        list(APPEND _cubit_rust_stage_args --replace "${_upstream}=${_replacement}")
    endforeach()
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/overlay/stage-rust-workspace.py"
            ${_cubit_rust_stage_args}
        RESULT_VARIABLE _cubit_rust_stage_rc)
    if(NOT _cubit_rust_stage_rc EQUAL 0)
        message(FATAL_ERROR "cubit-overlay: stage-rust-workspace.py failed (${_cubit_rust_stage_rc})")
    endif()
endif()

# Port files added to an upstream target (not replacing anything): the CuBit
# launch (compat/launch/LadybirdLaunch.cpp), which LibIPC's startup
# transport and the UI's Hub launch call. Each "TARGET SOURCE".
set(CUBIT_PORT_SOURCES
    "LibIPC compat/launch/LadybirdLaunch.cpp"
    "LibIPC compat/ipc/PipeBridge.cpp"
    "LibCore compat/launch/CoreLaunch.cpp"
    "LibCore compat/launch/LadybirdParameters.cpp")

# Source swaps, once every target exists (the end of the top directory).
function(_cubit_overlay_apply)
    foreach(_entry IN LISTS CUBIT_PORT_SOURCES)
        string(REPLACE " " ";" _fields "${_entry}")
        list(GET _fields 0 _target)
        list(GET _fields 1 _source)
        if(NOT TARGET ${_target})
            message(FATAL_ERROR "cubit-overlay: no target ${_target} for ${_source}")
        endif()
        target_sources(${_target} PRIVATE "${CUBIT_PORT_DIR}/${_source}")
        # <compat/launch/LadybirdLaunch.h>, as frontend/ includes it.
        target_include_directories(${_target} PRIVATE "${CUBIT_PORT_DIR}")
    endforeach()
    foreach(_line IN LISTS CUBIT_OVERLAY_SOURCES)
        string(REGEX REPLACE "[ \t]+" ";" _fields "${_line}")
        list(GET _fields 1 _target)
        list(GET _fields 2 _upstream)
        list(GET _fields 4 _replacement)
        if(NOT TARGET ${_target})
            message(FATAL_ERROR "cubit-overlay: no target ${_target} for ${_upstream}")
        endif()
        get_target_property(_target_dir ${_target} SOURCE_DIR)
        set_source_files_properties("${LADYBIRD_SOURCE_DIR}/${_upstream}"
            DIRECTORY "${_target_dir}" PROPERTIES HEADER_FILE_ONLY ON)
        target_sources(${_target} PRIVATE "${CUBIT_PORT_DIR}/${_replacement}")
        target_include_directories(${_target} PRIVATE "${CUBIT_PORT_DIR}")
    endforeach()
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _cubit_overlay_apply)

list(LENGTH CUBIT_OVERLAY_SOURCES _source_count)
list(LENGTH CUBIT_OVERLAY_RUST _rust_count)
message(STATUS "cubit-overlay: ${_source_count} replacement sources, ${CUBIT_OVERLAY_HEADERS} "
               "overlay headers, ${_rust_count} Rust replacements (Ladybird patches: 0)")
