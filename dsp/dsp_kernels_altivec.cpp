/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dsp_kernels_altivec.cpp - the loops of dsp_kernels.h for the "altivec"
 *    set (PowerPC G4 and G5: vec4 on AltiVec, vec2d on the FPU).  The compiler makes
 *    the code of this file for altivec (a target attribute on each
 *    function), whatever the target of the build.  dsp_kernels.cpp
 *    calls it only on a CPU that has altivec.  Empty where the build has
 *    one set.
 */

#define DSPK_ALTIVEC_FILE 1
#include "dsp_kernels.h"

#if defined(DMODEM_KERNEL_DISPATCH) && (defined(__powerpc__) || defined(__ppc__))

/* (the headers of the C library before the target attribute: their
   inline functions stay as the build makes them) */
#include <string.h>

/* (GCC refuses the target pragma for AltiVec on 32-bit PowerPC: it
   changes the ABI.  dsp/CMakeLists.txt gives this file -maltivec
   there.  The loops take no vectors as arguments, thus the ABI of the
   calls stays the same) */
#if defined(__clang__)
#pragma clang attribute push(__attribute__((target("altivec"))), \
			     apply_to = function)
#elif !defined(__ALTIVEC__)
#error "GCC: compile this file with -maltivec (dsp/CMakeLists.txt)"
#endif

#include "simd.h"
#define DSPK_NS kern_altivec
#define DSPK_FN static
#define DSPK_NAME "altivec"
#include "dsp_kernels_impl.h"

#if defined(__clang__)
#pragma clang attribute pop
#endif

#include "dsp_kernels_table.h"

#endif
