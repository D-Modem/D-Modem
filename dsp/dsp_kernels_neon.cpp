/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dsp_kernels_neon.cpp - the loops of dsp_kernels.h for the "neon"
 *    set (32-bit ARM, Cortex-A8 and later: vec4 on NEON, vec2d on the
 *    VFP).  dsp/CMakeLists.txt compiles this file with -mfpu=neon,
 *    whatever the FPU of the build.  dsp_kernels.cpp calls it only on a
 *    CPU that has NEON.  Empty where the build has one set.
 */

#define DSPK_NEON_FILE 1
#include "dsp_kernels.h"

#if defined(DMODEM_KERNEL_DISPATCH) && defined(__arm__)

/* (-mfpu=neon on this file only: the loops take no vectors as
   arguments, thus the calls from the base set stay the same) */
#if !defined(__ARM_NEON)
#error "compile this file with -mfpu=neon (dsp/CMakeLists.txt)"
#endif

#include "simd.h"
#define DSPK_NS kern_neon
#define DSPK_FN static
#define DSPK_NAME "neon"
#include "dsp_kernels_impl.h"

#include "dsp_kernels_table.h"

#endif
