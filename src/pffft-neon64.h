/* SoX Resampler Library. Licence: LGPL v2.1. See LICENCE for details. */

#ifndef soxr_pffft_neon64_included
#define soxr_pffft_neon64_included

#include "dev64s.h"

/* Implement PFFFT's existing four-lane interface using the FIR vector type. */
typedef v4_t v4sf;
#define SIMD_SZ 4
#define VZERO()       vZero()
#define VMUL(a,b)     vMul(a,b)
#define VADD(a,b)     vAdd(a,b)
#define VMADD(a,b,c)  vMac(a,b,c)
#define LD_PS1(p)     vLds(p)
#define VALIGNED(ptr) (((size_t)(ptr) & 15) == 0)
#define VSWAPHL(a,b)  vPair((b).lo, (a).hi)

SIMD_INLINE(v4sf) VSUB(v4sf a, v4sf b) {
  return vPair(vsubq_f64(a.lo, b.lo), vsubq_f64(a.hi, b.hi));
}

/* PFFFT also calls these operations in place. Take all inputs by value. */
SIMD_INLINE(void) interleave2_f64(v4sf a, v4sf b, v4sf * x, v4sf * y) {
  *x = vPair(vzip1q_f64(a.lo, b.lo), vzip2q_f64(a.lo, b.lo));
  *y = vPair(vzip1q_f64(a.hi, b.hi), vzip2q_f64(a.hi, b.hi));
}

SIMD_INLINE(void) uninterleave2_f64(v4sf a, v4sf b, v4sf * x, v4sf * y) {
  *x = vPair(vuzp1q_f64(a.lo, a.hi), vuzp1q_f64(b.lo, b.hi));
  *y = vPair(vuzp2q_f64(a.lo, a.hi), vuzp2q_f64(b.lo, b.hi));
}

SIMD_INLINE(void) transpose4_f64(v4sf * x0, v4sf * x1, v4sf * x2, v4sf * x3) {
  v4sf a = *x0, b = *x1, c = *x2, d = *x3;
  *x0 = vPair(vzip1q_f64(a.lo, b.lo), vzip1q_f64(c.lo, d.lo));
  *x1 = vPair(vzip2q_f64(a.lo, b.lo), vzip2q_f64(c.lo, d.lo));
  *x2 = vPair(vzip1q_f64(a.hi, b.hi), vzip1q_f64(c.hi, d.hi));
  *x3 = vPair(vzip2q_f64(a.hi, b.hi), vzip2q_f64(c.hi, d.hi));
}

#define INTERLEAVE2(a,b,x,y)   interleave2_f64(a,b,&(x),&(y))
#define UNINTERLEAVE2(a,b,x,y) uninterleave2_f64(a,b,&(x),&(y))
#define VTRANSPOSE4(a,b,c,d)   transpose4_f64(&(a),&(b),&(c),&(d))

#endif
