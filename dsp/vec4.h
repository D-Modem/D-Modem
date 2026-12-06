/*
 *    A vector of four floats for loops with four partial sums.
 *
 *    With GCC and Clang, the type uses the vector extension of the
 *    compiler.  The compiler then uses the vector instructions of the
 *    target (SSE2, NEON ...) when it has them, and scalar instructions
 *    when it does not.  With other compilers (or with DMODEM_VEC4_SCALAR
 *    defined, to test that form), the type is a plain array.
 *    Each operation is done on each element on its own, thus the two
 *    forms give the same results bit for bit.
 */

#ifndef DSP_VEC4_H
#define DSP_VEC4_H

#include <string.h>

namespace dsp {

#if (defined(__GNUC__) || defined(__clang__)) && !defined(DMODEM_VEC4_SCALAR)

typedef float vec4 __attribute__((vector_size(16)));

/* returns the four floats at p (p needs no alignment) */
static inline vec4 vec4_load(const float *p)
{
	vec4 v;
	memcpy(&v, p, sizeof(v));
	return v;
}

/* returns a vector with x in each element */
static inline vec4 vec4_splat(float x)
{
	vec4 v = { x, x, x, x };
	return v;
}

/* returns element i of v */
static inline float vec4_get(vec4 v, int i)
{
	return v[i];
}

/* stores v to the four floats at p */
static inline void vec4_store(float *p, vec4 v)
{
	memcpy(p, &v, sizeof(v));
}

/* returns p[0], p[-1], p[-2] and p[-3] */
static inline vec4 vec4_load_rev(const float *p)
{
	vec4 v = vec4_load(p - 3);
#if defined(__clang__) || __GNUC__ >= 12
	return __builtin_shufflevector(v, v, 3, 2, 1, 0);
#else
	vec4 r = { v[3], v[2], v[1], v[0] };
	return r;
#endif
}

/* the eight floats at p, dealt in two: *even gets p[0], p[2], p[4] and
   p[6], *odd gets p[1], p[3], p[5] and p[7] (the real and the imaginary
   parts of four complex values) */
static inline void vec4_load2(const float *p, vec4 *even, vec4 *odd)
{
	vec4 a = vec4_load(p), b = vec4_load(p + 4);
#if defined(__clang__) || __GNUC__ >= 12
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
#if defined(__clang__) || __GNUC__ >= 12
	return __builtin_shufflevector(v, v, 1, 0, 3, 2);
#else
	vec4 r = { v[1], v[0], v[3], v[2] };
	return r;
#endif
}

#else

struct vec4 {
	float v[4];
};

/* returns the four floats at p */
static inline vec4 vec4_load(const float *p)
{
	vec4 r;
	memcpy(r.v, p, sizeof(r.v));
	return r;
}

/* returns a vector with x in each element */
static inline vec4 vec4_splat(float x)
{
	vec4 r = { { x, x, x, x } };
	return r;
}

/* returns element i of v */
static inline float vec4_get(vec4 v, int i)
{
	return v.v[i];
}

/* returns the sum of a and b, element by element */
static inline vec4 operator+(vec4 a, vec4 b)
{
	vec4 r;
	for (int i = 0; i < 4; i++)
		r.v[i] = a.v[i] + b.v[i];
	return r;
}

/* returns the difference of a and b, element by element */
static inline vec4 operator-(vec4 a, vec4 b)
{
	vec4 r;
	for (int i = 0; i < 4; i++)
		r.v[i] = a.v[i] - b.v[i];
	return r;
}

/* returns the product of a and b, element by element */
static inline vec4 operator*(vec4 a, vec4 b)
{
	vec4 r;
	for (int i = 0; i < 4; i++)
		r.v[i] = a.v[i] * b.v[i];
	return r;
}

/* stores v to the four floats at p */
static inline void vec4_store(float *p, vec4 v)
{
	memcpy(p, v.v, sizeof(v.v));
}

/* returns p[0], p[-1], p[-2] and p[-3] */
static inline vec4 vec4_load_rev(const float *p)
{
	vec4 r = { { p[0], p[-1], p[-2], p[-3] } };
	return r;
}

/* the eight floats at p, dealt in two: *even gets p[0], p[2], p[4] and
   p[6], *odd gets p[1], p[3], p[5] and p[7] (the real and the imaginary
   parts of four complex values) */
static inline void vec4_load2(const float *p, vec4 *even, vec4 *odd)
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

#endif

/* returns (v0 + v1) + (v2 + v3) */
static inline float vec4_sum(vec4 v)
{
	return (vec4_get(v, 0) + vec4_get(v, 1)) +
	       (vec4_get(v, 2) + vec4_get(v, 3));
}

} // namespace dsp

#endif
