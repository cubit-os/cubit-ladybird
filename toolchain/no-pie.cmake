# CMAKE_USER_MAKE_RULES_OVERRIDE for both CuBit Ladybird toolchains: CuBit
# programs are static and not position independent (cubit.ld, the CuBit
# start code), and the hosted twin matches them. Ladybird turns on
# CMAKE_POSITION_INDEPENDENT_CODE wherever the linker accepts -pie; this
# runs after CMake's platform files and makes "position independent" mean
# the code CuBit links.
set(CMAKE_C_COMPILE_OPTIONS_PIE "-fno-pie")
set(CMAKE_CXX_COMPILE_OPTIONS_PIE "-fno-pie")
set(CMAKE_C_COMPILE_OPTIONS_PIC "-fno-pie")
set(CMAKE_CXX_COMPILE_OPTIONS_PIC "-fno-pie")
set(CMAKE_C_LINK_OPTIONS_PIE "-no-pie")
set(CMAKE_CXX_LINK_OPTIONS_PIE "-no-pie")

# Every program's libraries in one link group. Ladybird's static libraries
# and its Rust crates' archives call each other both ways (LibGfx's C++
# serves libgfx_rust's ladybird_gfx_* imports, and the crate serves
# LibGfx), and GNU ld, unlike the lld or mold upstream links with, takes
# an archive's members only for symbols already wanted when it reaches it.
# A group searches them all until nothing more resolves.
set(CMAKE_C_LINK_EXECUTABLE
    "<CMAKE_C_COMPILER> <FLAGS> <CMAKE_C_LINK_FLAGS> <LINK_FLAGS> <OBJECTS> -o <TARGET> -Wl,--start-group <LINK_LIBRARIES> -Wl,--end-group")
set(CMAKE_CXX_LINK_EXECUTABLE
    "<CMAKE_CXX_COMPILER> <FLAGS> <CMAKE_CXX_LINK_FLAGS> <LINK_FLAGS> <OBJECTS> -o <TARGET> -Wl,--start-group <LINK_LIBRARIES> -Wl,--end-group")
