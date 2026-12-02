# vcpkg host triplet for CuBit Ladybird builds: the tools that ports build
# and run during the build (ICU's icupkg and data tools). Their C++ runtime
# is linked in, since the Nix compiler's libstdc++ is not on the loader's
# path outside the Nix shell's own programs.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME Linux)
set(VCPKG_BUILD_TYPE release)
set(VCPKG_LINKER_FLAGS "-static-libstdc++ -static-libgcc")
