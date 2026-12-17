/* SoX Resampler Library
 * Licence for this file: LGPL v2.1                  See LICENCE for details. */

/* AArch64 NEON and 256-bit SVE FP64. The coefficient packing unit is always
 * four taps, even for the two-lane NEON double-precision implementation.
 * Use explicit loads: a sliding input window need not be vector aligned. */

#define ARM_DOT arm_dot

SIMD_INLINE(sample_t) arm_dot(sample_t const * in, sample_t const * h, int groups)
{
  int const n = groups * (4 / ARM_LANES);
  int j = 2;
  arm_vec_t s0 = vMul(vLd(in), vLd(h)), s1;
  arm_vec_t s2 = vZero(), s3 = vZero();
  if (n == 1) return vSum(s0);
  s1 = vMul(vLd(in+ARM_LANES), vLd(h+ARM_LANES));

  /* Four chains for longer dot products. Avoid the extra reductions on
   * short filters, particularly the usual four and five group cases. */
  if (n >= 8) {
    s2 = vMul(vLd(in+2*ARM_LANES), vLd(h+2*ARM_LANES));
    s3 = vMul(vLd(in+3*ARM_LANES), vLd(h+3*ARM_LANES));
    for (j = 4; j + 4 <= n; j += 4) {
      int k = j * ARM_LANES;
      s0 = vMac(vLd(in+k),             vLd(h+k),             s0);
      s1 = vMac(vLd(in+k+ARM_LANES),   vLd(h+k+ARM_LANES),   s1);
      s2 = vMac(vLd(in+k+2*ARM_LANES), vLd(h+k+2*ARM_LANES), s2);
      s3 = vMac(vLd(in+k+3*ARM_LANES), vLd(h+k+3*ARM_LANES), s3);
    }
  }
  for (; j + 2 <= n; j += 2) {
    int k = j * ARM_LANES;
    s0 = vMac(vLd(in+k),           vLd(h+k),           s0);
    s1 = vMac(vLd(in+k+ARM_LANES), vLd(h+k+ARM_LANES), s1);
  }
  if (j < n)
    s0 = vMac(vLd(in+j*ARM_LANES), vLd(h+j*ARM_LANES), s0);
  if (n >= 8) {
    s0 = vAdd(s0, s2);
    s1 = vAdd(s1, s3);
  }
  return vSum(vAdd(s0, s1));
}

/* coef4 stores the highest power first. Order is a compile-time constant
 * in each instantiation of poly-fir.h. */
SIMD_INLINE(arm_vec_t) arm_horner(sample_t const * h, arm_vec_t x, int order)
{
  arm_vec_t r = vMac(vLd(h), x, vLd(h+4));
  if (order >= 2) r = vMac(r, x, vLd(h+8));
  if (order == 3) r = vMac(r, x, vLd(h+12));
  return r;
}

SIMD_INLINE(sample_t) arm_interp(sample_t const * in, sample_t const * h,
    int groups, sample_t frac, int order)
{
  int const stride = (order + 1) * 4;
  arm_vec_t x = vLds(frac), s0 = vZero(), s1 = vZero();
  int j;
  /* Two independent polynomial evaluations. In NEON FP64 the two loads
   * come from different halves of one group, otherwise from adjacent groups. */
#if ARM_LANES == 2
  int const offset = 2, step = 1;
#else
  int const offset = stride, step = 2;
#endif
  for (j = 0; j + step <= groups; j += step) {
    sample_t const * c = h + j * stride;
    arm_vec_t a0 = arm_horner(c, x, order);
    arm_vec_t a1 = arm_horner(c + offset, x, order);
    s0 = vMac(a0, vLd(in+j*4), s0);
    s1 = vMac(a1, vLd(in+j*4+ARM_LANES), s1);
  }
#if ARM_LANES == 4
  if (j < groups)
    s0 = vMac(arm_horner(h+j*stride, x, order), vLd(in+j*4), s0);
#endif
  return vSum(vAdd(s0, s1));
}
