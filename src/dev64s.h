/* SoX Resampler Library      Copyright (c) 2007-16 robs@users.sourceforge.net
 * Licence for this file: LGPL v2.1                  See LICENCE for details. */

#if !defined soxr_dev64s_included
#define soxr_dev64s_included

#include "soxr-arm.h"

#if defined __GNUC__
  #define SIMD_INLINE(T) static __inline T __attribute__((always_inline))
  #define vAlign __attribute__((aligned (32)))
#elif defined _MSC_VER
  #define SIMD_INLINE(T) static __forceinline T
  #define vAlign __declspec(align(32))
#else
  #define SIMD_INLINE(T) static __inline T
#endif

#if defined __x86_64__ || defined _M_X64 || defined i386 || defined _M_IX86

#include <immintrin.h>

#if defined __AVX__

#define vZero()      _mm256_setzero_pd()
#define vSet1(a)     _mm256_set_pd(0,0,0,a)
#define vMul(a,b)    _mm256_mul_pd(a,b)
#define vAdd(a,b)    _mm256_add_pd(a,b)
#define vMac(a,b,c)  vAdd(vMul(a,b),c) /* Note: gcc -mfma will `fuse' these */
#define vLds(a)      _mm256_set1_pd(a)
#define vLd(a)       _mm256_load_pd(a)
#define vLdu(a)      _mm256_loadu_pd(a)

typedef __m256d v4_t;

SIMD_INLINE(void) vStorSum(double * a, v4_t b) {
  b = _mm256_hadd_pd(b, _mm256_permute2f128_pd(b,b,1));
  _mm_store_sd(a, _mm256_castpd256_pd128(_mm256_hadd_pd(b,b)));}

#endif

#elif SOXR_ARM64

#include SOXR_NEON_HEADER

#if defined SOXR_NEON_POLY
/* Consume each group of four FIR taps as two independent native vectors. */
typedef float64x2_t arm_vec_t;
#define ARM_LANES    2
#define vZero()      vdupq_n_f64(0)
#define vMul(a,b)    vmulq_f64(a,b)
#define vAdd(a,b)    vaddq_f64(a,b)
#define vMac(a,b,c)  vfmaq_f64(c,a,b)
#define vLds(a)      vdupq_n_f64(a)
#define vLd(a)       vld1q_f64(a)
#define vSum(a)      vaddvq_f64(a)
#else
/* PFFFT uses a four-double vector, in memory order. */
typedef struct
#if defined __GNUC__
  __attribute__((__may_alias__))
#endif
  {float64x2_t lo, hi;} v4_t;

SIMD_INLINE(v4_t) vPair(float64x2_t lo, float64x2_t hi) {
  v4_t v;
  v.lo = lo;
  v.hi = hi;
  return v;
}

SIMD_INLINE(v4_t) vLds(double x) {
  return vPair(vdupq_n_f64(x), vdupq_n_f64(x));
}

SIMD_INLINE(v4_t) vLd(double const * p) {
  return vPair(vld1q_f64(p), vld1q_f64(p + 2));
}

SIMD_INLINE(v4_t) vAdd(v4_t a, v4_t b) {
  return vPair(vaddq_f64(a.lo, b.lo), vaddq_f64(a.hi, b.hi));
}

SIMD_INLINE(v4_t) vMul(v4_t a, v4_t b) {
  return vPair(vmulq_f64(a.lo, b.lo), vmulq_f64(a.hi, b.hi));
}

#define vZero()      vLds(0.)
#define vLdu(a)      vLd(a)
SIMD_INLINE(v4_t) vMac(v4_t a, v4_t b, v4_t c) {
  return vPair(vfmaq_f64(c.lo, a.lo, b.lo), vfmaq_f64(c.hi, a.hi, b.hi));
}

SIMD_INLINE(void) vStorSum(double * a, v4_t b) {
  *a = vaddvq_f64(b.lo) + vaddvq_f64(b.hi);
}

#endif /* SOXR_NEON_POLY */

#endif

#endif
