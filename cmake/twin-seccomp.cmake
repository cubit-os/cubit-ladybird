# The hosted twin only (linux-musl): LibSandbox's seccomp filter, extended
# where musl's system calls differ from glibc's. Included by CMakeLists.txt.
#
# Upstream's filter is written against glibc. Under it, the twin's helpers
# die of SIGSYS on two musl calls that glibc does not make (counted on a WPT
# sample of 390 tests, sandbox on):
#   - isatty(): musl asks ioctl(fd, TIOCGWINSZ), glibc asks TCGETS, which the
#     filter allows. 532 times in WebContent, 46 in RequestServer.
#   - pwrite(): musl 1.2.6 tries pwritev2 (RWF_NOAPPEND) first and falls back
#     to pwrite64, which the filter allows, only on ENOSYS. 871 times in
#     RequestServer, 2 in WebContent.
#
# The extension is counted edits: each inserts rules before an anchor that
# must occur exactly once in upstream's file, whose SHA-256 is pinned here.
# A change upstream stops the configure. The edited copy is generated in the
# build tree and LibSandbox compiles it instead of upstream's file. Upstream's
# tree is untouched, and CuBit builds (no seccomp) never see it.
#
# What the edits allow: TIOCGWINSZ reads a terminal's window size, beside the
# TCGETS the filter already allows; pwritev2 is refused with ENOSYS, as if
# the kernel lacked it, so musl's pwrite takes the pwrite64 path the filter
# already allows. Nothing new is written or opened.

set(twin_seccomp_upstream "${LADYBIRD_SOURCE_DIR}/Libraries/LibSandbox/Seccomp.cpp")
set(twin_seccomp_sha256 "368de88db35ccb7d50b8003321af8e4d48bd55b3c4b7ce4c888d596496db53e8")

# Each edit: an anchor in upstream's file, then the text inserted before it.
set(twin_seccomp_anchor_1 [=[#ifdef TCGETS2
    append(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_ioctl, 0, 5));]=])
set(twin_seccomp_insert_1 [=[    // CuBit's hosted twin (cmake/twin-seccomp.cmake): musl's isatty() asks TIOCGWINSZ, glibc's TCGETS.
    append(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_ioctl, 0, 5));
    append(SECCOMP_LOAD_ARGUMENT(1));
    append(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, TIOCGWINSZ, 0, 1));
    append(SECCOMP_ALLOW);
    append(SECCOMP_LOAD_SYSCALL_NR);
    append(BPF_STMT(BPF_ALU | BPF_ADD | BPF_K, 0));

]=])
set(twin_seccomp_anchor_2 [=[    SECCOMP_APPEND_ALLOW_SYSCALL_IF_DEFINED(*this, sendfile);]=])
set(twin_seccomp_insert_2 [=[#ifdef __NR_pwritev2
    // CuBit's hosted twin (cmake/twin-seccomp.cmake): musl's pwrite() tries pwritev2 first and takes
    // pwrite64, allowed above, on ENOSYS.
    append(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_pwritev2, 0, 1));
    append(SECCOMP_ERRNO(ENOSYS));
#endif
]=])
set(twin_seccomp_edits 1 2)

if (NOT EXISTS "${twin_seccomp_upstream}")
    message(FATAL_ERROR "cmake/twin-seccomp.cmake names Libraries/LibSandbox/Seccomp.cpp, which upstream no longer has")
endif()
file(SHA256 "${twin_seccomp_upstream}" twin_seccomp_found_sha256)
if (NOT twin_seccomp_found_sha256 STREQUAL twin_seccomp_sha256)
    message(FATAL_ERROR "Libraries/LibSandbox/Seccomp.cpp changed upstream (sha256 ${twin_seccomp_found_sha256}): "
        "check cmake/twin-seccomp.cmake's edits against it (does musl still need them?), then its hash")
endif()
file(READ "${twin_seccomp_upstream}" twin_seccomp_text)
foreach (edit IN LISTS twin_seccomp_edits)
    set(anchor "${twin_seccomp_anchor_${edit}}")
    string(FIND "${twin_seccomp_text}" "${anchor}" first)
    string(FIND "${twin_seccomp_text}" "${anchor}" last REVERSE)
    if (first EQUAL -1 OR NOT first EQUAL last)
        message(FATAL_ERROR "cmake/twin-seccomp.cmake: edit ${edit}'s anchor is not in Seccomp.cpp exactly once")
    endif()
    string(REPLACE "${anchor}" "${twin_seccomp_insert_${edit}}${anchor}" twin_seccomp_text "${twin_seccomp_text}")
endforeach()

set(twin_seccomp_directory "${CMAKE_BINARY_DIR}/cubit-twin-seccomp")
file(MAKE_DIRECTORY "${twin_seccomp_directory}")
# Replaced only when its text changes, so a reconfigure does not recompile it.
file(WRITE "${twin_seccomp_directory}/Seccomp.cpp.new" "${twin_seccomp_text}")
file(COPY_FILE "${twin_seccomp_directory}/Seccomp.cpp.new" "${twin_seccomp_directory}/Seccomp.cpp" ONLY_IF_DIFFERENT)
file(REMOVE "${twin_seccomp_directory}/Seccomp.cpp.new")

get_target_property(twin_seccomp_sources LibSandbox SOURCES)
set(twin_seccomp_kept)
set(twin_seccomp_swapped FALSE)
foreach (source IN LISTS twin_seccomp_sources)
    get_filename_component(source_name "${source}" NAME)
    if (source_name STREQUAL "Seccomp.cpp")
        set(twin_seccomp_swapped TRUE)
    else()
        list(APPEND twin_seccomp_kept "${source}")
    endif()
endforeach()
if (NOT twin_seccomp_swapped)
    message(FATAL_ERROR "LibSandbox no longer compiles Seccomp.cpp: update cmake/twin-seccomp.cmake")
endif()
set_property(TARGET LibSandbox PROPERTY SOURCES ${twin_seccomp_kept})
target_sources(LibSandbox PRIVATE "${twin_seccomp_directory}/Seccomp.cpp")
# The copy includes its neighbours' headers as upstream's file does.
target_include_directories(LibSandbox PRIVATE "${LADYBIRD_SOURCE_DIR}/Libraries/LibSandbox")
