/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dsp_kernels_sse.cpp - the loops of dsp_kernels.h for the "sse"
 *    set (Pentium III and Athlon XP: vec4 on SSE, vec2d on the x87).  The compiler makes
 *    the code of this file for sse (a target attribute on each
 *    function), whatever the target of the build.  dsp_kernels.cpp
 *    calls it only on a CPU that has sse.  Empty where the build has
 *    one set.
 */

#include "dsp_kernels.h"

#if defined(DMODEM_KERNEL_DISPATCH) && \
	(defined(__i386__) || defined(__x86_64__))

/* (the headers of the C library before the target attribute: their
   inline functions stay as the build makes them) */
#include <string.h>

#if defined(__clang__)
#pragma clang attribute push(__attribute__((target("sse"))), \
			     apply_to = function)
#else
#pragma GCC push_options
#pragma GCC target("sse")
#endif

#include "simd.h"
#define DSPK_NS kern_sse
#define DSPK_FN static
#define DSPK_NAME "sse"
#include "dsp_kernels_impl.h"

#if defined(__clang__)
#pragma clang attribute pop
#else
#pragma GCC pop_options
#endif

#include "dsp_kernels_table.h"

#endif
