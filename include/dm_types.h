/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dm_types.h - numbers of a fixed width, by their short names: u8,
 *                 u16, u32, u64 unsigned and s8, s16, s32, s64 signed
 *                 (s16 is also a 16 bit linear sample).  Every width-
 *                 sensitive integer in the tree is one of these, so the
 *                 code means the same where int is 16 bits.
 *
 *    size_t and ptrdiff_t (stddef.h) come with them: what uses one of
 *    these short names nearly always sizes something too.
 *
 *    f32 and f64 are the floating point numbers: IEEE 754's binary32
 *    and binary64 (IEC 60559), which float and double are on every
 *    system we build for.  The header does not compile where they are
 *    not, so that no build computes with another format without anyone
 *    knowing.  The format alone does not make the results the same bit
 *    for bit on every system: see docs/floating-point.md.
 *
 *    C linkage; the header is valid C as well as C++.  The public
 *    libdmodem header (frontend/dmodemd/dmodem.h) keeps the <stdint.h>
 *    names, so that programs using it don't get these short names.
 *
 */

#ifndef DM_TYPES_H
#define DM_TYPES_H

#include <stddef.h>
#include <stdint.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t   s8;
typedef int16_t  s16;
typedef int32_t  s32;
typedef int64_t  s64;

#include <float.h>

typedef float    f32;
typedef double   f64;

#if FLT_RADIX != 2 || FLT_MANT_DIG != 24 || FLT_MAX_EXP != 128 || \
	FLT_MIN_EXP != -125
#error "float is not IEEE 754 binary32: f32 needs another type here"
#endif
#if DBL_MANT_DIG != 53 || DBL_MAX_EXP != 1024 || DBL_MIN_EXP != -1021
#error "double is not IEEE 754 binary64: f64 needs another type here"
#endif
/* (their sizes: an array of -1 elements does not compile) */
typedef char dm_types_f32_is_4_octets[sizeof(f32) == 4 ? 1 : -1];
typedef char dm_types_f64_is_8_octets[sizeof(f64) == 8 ? 1 : -1];

#endif
