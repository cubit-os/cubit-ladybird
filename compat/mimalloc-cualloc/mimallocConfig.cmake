# The `mimalloc` package Ladybird's configure asks for (find_package(mimalloc
# CONFIG REQUIRED); AK links the target `mimalloc`), as a header-only
# interface over the libc allocator, which on CuBit is CuAlloc
# (mimalloc.h). Pass this directory as mimalloc_DIR.
set(mimalloc_FOUND TRUE)
set(mimalloc_VERSION 2.2.7)
if (NOT TARGET mimalloc)
    add_library(mimalloc INTERFACE IMPORTED)
    set_target_properties(mimalloc PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_LIST_DIR}")
endif()
if (NOT TARGET mimalloc-static)
    add_library(mimalloc-static INTERFACE IMPORTED)
    set_target_properties(mimalloc-static PROPERTIES INTERFACE_LINK_LIBRARIES mimalloc)
endif()
