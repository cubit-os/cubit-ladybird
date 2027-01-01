/*
 * CuBit Ladybird port — musl compatibility macros for glibc-only idioms.
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef CUBIT_LADYBIRD_MUSL_COMPAT_H
#define CUBIT_LADYBIRD_MUSL_COMPAT_H

#include <errno.h>

#ifndef TEMP_FAILURE_RETRY
#    define TEMP_FAILURE_RETRY(expression) \
        (__extension__({ \
            long int __result; \
            do \
                __result = (long int)(expression); \
            while (__result == -1L && errno == EINTR); \
            __result; \
        }))
#endif

#endif
