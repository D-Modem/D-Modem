/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    simd.h - small vectors for the loops of the pumps: vec4 (four f32)
 *    and vec2d (two f64).  A loop that uses them keeps one partial sum
 *    in each element.  Each operation is done on each element on its
 *    own, thus all the forms below give the same results bit for bit,
 *    and the order of a sum is the order that the loop gives, not the
 *    order of a form.
 *
 *    The forms, in the order of choice:
 *
 *    1. GCC and Clang: the vector extension of the compiler.  The
 *       compiler uses the vector unit of the target (SSE, SSE2, NEON,
 *       AltiVec, VSX ...) when the target has one.  When the target has
 *       none (i486, PowerPC G3), the compiler uses the FPU.
 *       GCC on 32-bit ARM with NEON: vec4 on the NEON intrinsics
 *       (DMODEM_SIMD_NEON), because GCC does not make NEON code from
 *       vectors of floats without -funsafe-math-optimizations.  vec2d
 *       stays on the vector extension (NEON has no f64 on 32-bit ARM).
 *    2. Microsoft's compiler on x86 and x64: the SSE and SSE2
 *       intrinsics.  DMODEM_SIMD_INTRIN selects this form with GCC and
 *       Clang too (on x86), to test it.
 *    3. All other compilers and targets: arrays and the FPU.
 *       DMODEM_SIMD_SCALAR selects this form everywhere, to test it.
 *       (DMODEM_VEC4_SCALAR, the old name, also selects it.)
 *
 *    DMODEM_SIMD_FORM is the name of the form that the build uses
 *    ("vector", "neon", "intrin" or "scalar"), for the logs and the
 *    benchmark.
 */

#ifndef DSP_SIMD_H
#define DSP_SIMD_H

#include <string.h>

#include "dm_types.h"

#if defined(DMODEM_VEC4_SCALAR) && !defined(DMODEM_SIMD_SCALAR)
#define DMODEM_SIMD_SCALAR
#endif

#if defined(DMODEM_SIMD_SCALAR)
#define DMODEM_SIMD_ARRAY 1
#elif defined(DMODEM_SIMD_INTRIN) || \
	(defined(_MSC_VER) && !defined(__clang__) && \
	 (defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)))
#define DMODEM_SIMD_SSE 1
#if defined(DMODEM_SIMD_INTRIN) && (defined(__GNUC__) || defined(__clang__)) && \
	!defined(__SSE2__)
#error "DMODEM_SIMD_INTRIN needs a target with SSE2"
#endif
#include <emmintrin.h>
#elif defined(__GNUC__) || defined(__clang__)
#define DMODEM_SIMD_GNU 1
#else
#define DMODEM_SIMD_ARRAY 1
#endif

/* (GCC, 32-bit ARM with NEON: Clang makes NEON code from the vector
   extension, GCC does not) */
#if defined(DMODEM_SIMD_GNU) && !defined(__clang__) && defined(__arm__) && \
	defined(__ARM_NEON)
#define DMODEM_SIMD_NEON 1
#include <arm_neon.h>
#endif

#if defined(DMODEM_SIMD_NEON)
#define DMODEM_SIMD_FORM "neon"
#elif defined(DMODEM_SIMD_GNU)
#define DMODEM_SIMD_FORM "vector"
#elif defined(DMODEM_SIMD_SSE)
#define DMODEM_SIMD_FORM "intrin"
#else
#define DMODEM_SIMD_FORM "scalar"
#endif

/* (shufflevector: Clang, and GCC 12 and later) */
#if defined(DMODEM_SIMD_GNU) && (defined(__clang__) || __GNUC__ >= 12)
#define DMODEM_SIMD_SHUFFLE 1
#endif

namespace dsp {

/*
 *    The array form: one template for each element type and length.
 *    The FPU does each operation.
 */

/* N elements of T, each operation done on each element in turn */
template <typename T, int N>
struct varr {
	T v[N];
};

/* returns the sum of a and b, element by element */
template <typename T, int N>
static inline varr<T, N> operator+(varr<T, N> a, varr<T, N> b)
{
	varr<T, N> r;
	for (int i = 0; i < N; i++)
		r.v[i] = a.v[i] + b.v[i];
	return r;
}

/* returns the difference of a and b, element by element */
template <typename T, int N>
static inline varr<T, N> operator-(varr<T, N> a, varr<T, N> b)
{
	varr<T, N> r;
	for (int i = 0; i < N; i++)
		r.v[i] = a.v[i] - b.v[i];
	return r;
}

/* returns the product of a and b, element by element */
template <typename T, int N>
static inline varr<T, N> operator*(varr<T, N> a, varr<T, N> b)
{
	varr<T, N> r;
	for (int i = 0; i < N; i++)
		r.v[i] = a.v[i] * b.v[i];
	return r;
}

/* returns the N values at p (p needs no alignment) */
template <typename V, typename T>
static inline V varr_load(const T *p)
{
	V r;
	memcpy(r.v, p, sizeof(r.v));
	return r;
}

/* returns a vector with x in each element */
template <typename V, typename T>
static inline V varr_splat(T x)
{
	V r;
	for (auto &e : r.v)
		e = x;
	return r;
}

/*
 *    vec4: four f32
 */

#if defined(DMODEM_SIMD_NEON)

/* four f32 in one NEON register */
struct vec4 {
	float32x4_t v;
};

/* returns the sum of a and b, element by element */
static inline vec4 operator+(vec4 a, vec4 b) { return { vaddq_f32(a.v, b.v) }; }

/* returns the difference of a and b, element by element */
static inline vec4 operator-(vec4 a, vec4 b) { return { vsubq_f32(a.v, b.v) }; }

/* returns the product of a and b, element by element */
static inline vec4 operator*(vec4 a, vec4 b) { return { vmulq_f32(a.v, b.v) }; }

/* returns the four floats at p (p needs no alignment) */
static inline vec4 vec4_load(const f32 *p) { return { vld1q_f32(p) }; }

/* returns a vector with x in each element */
static inline vec4 vec4_splat(f32 x) { return { vdupq_n_f32(x) }; }

/* returns element i of v (i need not be a constant) */
static inline f32 vec4_get(vec4 v, int i)
{
	f32 e[4];
	vst1q_f32(e, v.v);
	return e[i];
}

/* stores v to the four floats at p */
static inline void vec4_store(f32 *p, vec4 v) { vst1q_f32(p, v.v); }

/* returns p[0], p[-1], p[-2] and p[-3] */
static inline vec4 vec4_load_rev(const f32 *p)
{
	/* (p[-2], p[-3], p[0], p[-1], then the halves changed over) */
	const float32x4_t r = vrev64q_f32(vld1q_f32(p - 3));
	return { vcombine_f32(vget_high_f32(r), vget_low_f32(r)) };
}

/* the eight floats at p, dealt in two: *even gets p[0], p[2], p[4] and
   p[6], *odd gets p[1], p[3], p[5] and p[7] (the real and the imaginary
   parts of four complex values) */
static inline void vec4_load2(const f32 *p, vec4 *even, vec4 *odd)
{
	const float32x4x2_t t = vld2q_f32(p);
	even->v = t.val[0];
	odd->v = t.val[1];
}

/* returns v1, v0, v3 and v2 (the parts of two complex values changed
   over) */
static inline vec4 vec4_swap2(vec4 v) { return { vrev64q_f32(v.v) }; }

#elif defined(DMODEM_SIMD_GNU)

typedef f32 vec4 __attribute__((vector_size(16)));

/* returns the four floats at p (p needs no alignment) */
static inline vec4 vec4_load(const f32 *p)
{
	vec4 v;
	memcpy(&v, p, sizeof(v));
	return v;
}

/* returns a vector with x in each element */
static inline vec4 vec4_splat(f32 x)
{
	vec4 v = { x, x, x, x };
	return v;
}

/* returns element i of v */
static inline f32 vec4_get(vec4 v, int i)
{
	return v[i];
}

/* stores v to the four floats at p */
static inline void vec4_store(f32 *p, vec4 v)
{
	memcpy(p, &v, sizeof(v));
}

/* returns p[0], p[-1], p[-2] and p[-3] */
static inline vec4 vec4_load_rev(const f32 *p)
{
	vec4 v = vec4_load(p - 3);
#ifdef DMODEM_SIMD_SHUFFLE
	return __builtin_shufflevector(v, v, 3, 2, 1, 0);
#else
	vec4 r = { v[3], v[2], v[1], v[0] };
	return r;
#endif
}

/* the eight floats at p, dealt in two: *even gets p[0], p[2], p[4] and
   p[6], *odd gets p[1], p[3], p[5] and p[7] (the real and the imaginary
   parts of four complex values) */
static inline void vec4_load2(const f32 *p, vec4 *even, vec4 *odd)
{
	vec4 a = vec4_load(p), b = vec4_load(p + 4);
#ifdef DMODEM_SIMD_SHUFFLE
	*even = __builtin_shufflevector(a, b, 0, 2, 4, 6);
	*odd = __builtin_shufflevector(a, b, 1, 3, 5, 7);
#else
	vec4 e = { a[0], a[2], b[0], b[2] }, o = { a[1], a[3], b[1], b[3] };
	*even = e;
	*odd = o;
#endif
}

/* returns v1, v0, v3 and v2 (the parts of two complex values changed
   over) */
static inline vec4 vec4_swap2(vec4 v)
{
#ifdef DMODEM_SIMD_SHUFFLE
	return __builtin_shufflevector(v, v, 1, 0, 3, 2);
#else
	vec4 r = { v[1], v[0], v[3], v[2] };
	return r;
#endif
}

/* the parts of two complex values v, each part twice: *re gets v0, v0,
   v2 and v2, *im gets v1, v1, v3 and v3 */
static inline void vec4_dup2(vec4 v, vec4 *re, vec4 *im)
{
#ifdef DMODEM_SIMD_SHUFFLE
	*re = __builtin_shufflevector(v, v, 0, 0, 2, 2);
	*im = __builtin_shufflevector(v, v, 1, 1, 3, 3);
#else
	vec4 r = { v[0], v[0], v[2], v[2] }, i = { v[1], v[1], v[3], v[3] };
	*re = r;
	*im = i;
#endif
}

#elif defined(DMODEM_SIMD_SSE)

/* four f32 in one SSE register */
struct vec4 {
	__m128 v;
};

/* returns the sum of a and b, element by element */
static inline vec4 operator+(vec4 a, vec4 b) { return { _mm_add_ps(a.v, b.v) }; }

/* returns the difference of a and b, element by element */
static inline vec4 operator-(vec4 a, vec4 b) { return { _mm_sub_ps(a.v, b.v) }; }

/* returns the product of a and b, element by element */
static inline vec4 operator*(vec4 a, vec4 b) { return { _mm_mul_ps(a.v, b.v) }; }

/* returns the four floats at p (p needs no alignment) */
static inline vec4 vec4_load(const f32 *p) { return { _mm_loadu_ps(p) }; }

/* returns a vector with x in each element */
static inline vec4 vec4_splat(f32 x) { return { _mm_set1_ps(x) }; }

/* returns element i of v */
static inline f32 vec4_get(vec4 v, int i)
{
	f32 e[4];
	_mm_storeu_ps(e, v.v);
	return e[i];
}

/* stores v to the four floats at p */
static inline void vec4_store(f32 *p, vec4 v) { _mm_storeu_ps(p, v.v); }

/* returns p[0], p[-1], p[-2] and p[-3] */
static inline vec4 vec4_load_rev(const f32 *p)
{
	const __m128 v = _mm_loadu_ps(p - 3);
	return { _mm_shuffle_ps(v, v, _MM_SHUFFLE(0, 1, 2, 3)) };
}

/* the eight floats at p, dealt in two: *even gets p[0], p[2], p[4] and
   p[6], *odd gets p[1], p[3], p[5] and p[7] (the real and the imaginary
   parts of four complex values) */
static inline void vec4_load2(const f32 *p, vec4 *even, vec4 *odd)
{
	const __m128 a = _mm_loadu_ps(p), b = _mm_loadu_ps(p + 4);
	even->v = _mm_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0));
	odd->v = _mm_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1));
}

/* returns v1, v0, v3 and v2 (the parts of two complex values changed
   over) */
static inline vec4 vec4_swap2(vec4 v)
{
	return { _mm_shuffle_ps(v.v, v.v, _MM_SHUFFLE(2, 3, 0, 1)) };
}

/* the parts of two complex values v, each part twice: *re gets v0, v0,
   v2 and v2, *im gets v1, v1, v3 and v3 */
static inline void vec4_dup2(vec4 v, vec4 *re, vec4 *im)
{
	re->v = _mm_shuffle_ps(v.v, v.v, _MM_SHUFFLE(2, 2, 0, 0));
	im->v = _mm_shuffle_ps(v.v, v.v, _MM_SHUFFLE(3, 3, 1, 1));
}

#else

/* four f32 in an array */
typedef varr<f32, 4> vec4;

/* returns the four floats at p */
static inline vec4 vec4_load(const f32 *p) { return varr_load<vec4>(p); }

/* returns a vector with x in each element */
static inline vec4 vec4_splat(f32 x) { return varr_splat<vec4>(x); }

/* returns element i of v */
static inline f32 vec4_get(vec4 v, int i) { return v.v[i]; }

/* stores v to the four floats at p */
static inline void vec4_store(f32 *p, vec4 v) { memcpy(p, v.v, sizeof(v.v)); }

/* returns p[0], p[-1], p[-2] and p[-3] */
static inline vec4 vec4_load_rev(const f32 *p)
{
	vec4 r = { { p[0], p[-1], p[-2], p[-3] } };
	return r;
}

/* the eight floats at p, dealt in two: *even gets p[0], p[2], p[4] and
   p[6], *odd gets p[1], p[3], p[5] and p[7] (the real and the imaginary
   parts of four complex values) */
static inline void vec4_load2(const f32 *p, vec4 *even, vec4 *odd)
{
	for (int i = 0; i < 4; i++) {
		even->v[i] = p[2 * i];
		odd->v[i] = p[2 * i + 1];
	}
}

/* returns v1, v0, v3 and v2 (the parts of two complex values changed
   over) */
static inline vec4 vec4_swap2(vec4 v)
{
	vec4 r = { { v.v[1], v.v[0], v.v[3], v.v[2] } };
	return r;
}

/* the parts of two complex values v, each part twice: *re gets v0, v0,
   v2 and v2, *im gets v1, v1, v3 and v3 */
static inline void vec4_dup2(vec4 v, vec4 *re, vec4 *im)
{
	vec4 r = { { v.v[0], v.v[0], v.v[2], v.v[2] } };
	vec4 i = { { v.v[1], v.v[1], v.v[3], v.v[3] } };
	*re = r;
	*im = i;
}

#endif

/* returns (v0 + v1) + (v2 + v3) */
static inline f32 vec4_sum(vec4 v)
{
	return (vec4_get(v, 0) + vec4_get(v, 1)) +
	       (vec4_get(v, 2) + vec4_get(v, 3));
}

/*
 *    vec2d: two f64
 */

#if defined(DMODEM_SIMD_GNU)

typedef f64 vec2d __attribute__((vector_size(16)));

/* returns the two doubles at p (p needs no alignment) */
static inline vec2d vec2d_load(const f64 *p)
{
	vec2d v;
	memcpy(&v, p, sizeof(v));
	return v;
}

/* returns a vector with x in each element */
static inline vec2d vec2d_splat(f64 x)
{
	vec2d v = { x, x };
	return v;
}

/* returns a vector of x and y */
static inline vec2d vec2d_make(f64 x, f64 y)
{
	vec2d v = { x, y };
	return v;
}

/* returns element i of v */
static inline f64 vec2d_get(vec2d v, int i)
{
	return v[i];
}

/* stores v to the two doubles at p */
static inline void vec2d_store(f64 *p, vec2d v)
{
	memcpy(p, &v, sizeof(v));
}

#elif defined(DMODEM_SIMD_SSE)

/* two f64 in one SSE2 register */
struct vec2d {
	__m128d v;
};

/* returns the sum of a and b, element by element */
static inline vec2d operator+(vec2d a, vec2d b) { return { _mm_add_pd(a.v, b.v) }; }

/* returns the difference of a and b, element by element */
static inline vec2d operator-(vec2d a, vec2d b) { return { _mm_sub_pd(a.v, b.v) }; }

/* returns the product of a and b, element by element */
static inline vec2d operator*(vec2d a, vec2d b) { return { _mm_mul_pd(a.v, b.v) }; }

/* returns the two doubles at p (p needs no alignment) */
static inline vec2d vec2d_load(const f64 *p) { return { _mm_loadu_pd(p) }; }

/* returns a vector with x in each element */
static inline vec2d vec2d_splat(f64 x) { return { _mm_set1_pd(x) }; }

/* returns a vector of x and y */
static inline vec2d vec2d_make(f64 x, f64 y) { return { _mm_set_pd(y, x) }; }

/* stores v to the two doubles at p */
static inline void vec2d_store(f64 *p, vec2d v) { _mm_storeu_pd(p, v.v); }

/* returns element i of v */
static inline f64 vec2d_get(vec2d v, int i)
{
	return i ? _mm_cvtsd_f64(_mm_unpackhi_pd(v.v, v.v)) :
		   _mm_cvtsd_f64(v.v);
}

#else

/* two f64 in an array */
typedef varr<f64, 2> vec2d;

/* returns the two doubles at p */
static inline vec2d vec2d_load(const f64 *p) { return varr_load<vec2d>(p); }

/* returns a vector with x in each element */
static inline vec2d vec2d_splat(f64 x) { return varr_splat<vec2d>(x); }

/* returns a vector of x and y */
static inline vec2d vec2d_make(f64 x, f64 y)
{
	vec2d r = { { x, y } };
	return r;
}

/* returns element i of v */
static inline f64 vec2d_get(vec2d v, int i) { return v.v[i]; }

/* stores v to the two doubles at p */
static inline void vec2d_store(f64 *p, vec2d v) { memcpy(p, v.v, sizeof(v.v)); }

#endif

/* returns v0 + v1 */
static inline f64 vec2d_sum(vec2d v)
{
	return vec2d_get(v, 0) + vec2d_get(v, 1);
}

} // namespace dsp

#endif
