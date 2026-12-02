# SPDX-License-Identifier: GPL-3.0-or-later
# The networking checks of the CuBit Ladybird build (cmake/CMakeLists.txt
# adds this directory): ladybird-request-check, RequestServer's resolver,
# curl and TLS set-up, driven on a Core::EventLoop without its IPC.
add_executable(ladybird-request-check request-check.cpp)
target_include_directories(ladybird-request-check PRIVATE
    ${LADYBIRD_SOURCE_DIR}/Services ${CMAKE_BINARY_DIR}/Services)
target_link_libraries(ladybird-request-check PRIVATE
    requestserverservice LibCore LibDNS LibMain LibURL CURL::libcurl OpenSSL::SSL OpenSSL::Crypto)
