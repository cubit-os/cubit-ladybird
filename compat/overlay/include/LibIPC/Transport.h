/*
 * Copyright (c) 2024, Andrew Kaster <andrew@ladybird.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * CuBit Ladybird port: Ladybird's Libraries/LibIPC/Transport.h for CuBit,
 * where the transport is TransportCuBit. Every transport has an IO thread
 * of its own, so ScopedSharedIOThread does nothing (as on Windows and
 * macOS upstream). Kept under the upstream file's license.
 */

#pragma once

#include <AK/Platform.h>
#include <LibCore/Socket.h>
#include <LibIPC/TransportCuBit.h>

namespace IPC {

// Has the transports that this thread creates during the lifetime of this share one IO thread, where the platform can.
class ScopedSharedIOThread {
    AK_MAKE_NONCOPYABLE(ScopedSharedIOThread);
    AK_MAKE_NONMOVABLE(ScopedSharedIOThread);

public:
    ScopedSharedIOThread() = default;
    // NB: User-provided, so that clang does not see a scope guard as an unused variable.
    ~ScopedSharedIOThread() { }
};

}
