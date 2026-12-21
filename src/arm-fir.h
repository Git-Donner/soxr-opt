/* SoX Resampler Library
 * Licence for this file: LGPL v2.1                  See LICENCE for details. */

/* AArch64 NEON and SVE256 FP64. Return the vector partial sums so that
 * two outputs can be accumulated independently before either is reduced. */

#define ARM_DOT(in,h,groups) arm_fir(in,h,groups,0,0)

SIMD_INLINE(arm_vec_t) arm_load(sample_t const * p, int j)
{
#if defined SOXR_SVE_KERNEL && (defined __GNUC__ || defined __clang__)
  /* With 256-bit vectors each SVE load covers four doubles. LD1D can
   * encode a small constant offset, so share a base across eight loads.
   * For run-time tap counts use ordinary pointer arithmetic below. */
  if (__builtin_constant_p(j))
    return svld1_vnum_f64(svptrue_b64(), p + (j & ~7) * 4, j & 7);
#endif
  return vLd(p + j * ARM_LANES);
}

#if !defined SOXR_SVE_KERNEL
SIMD_INLINE(void) arm_store_pair(sample_t * out, arm_vec_t a, arm_vec_t b)
{
#if ARM_LANES == 4
  float32x4_t ab = vpaddq_f32(a, b);
  vst1_f32(out, vpadd_f32(vget_low_f32(ab), vget_high_f32(ab)));
#else
  vst1q_f64(out, vpaddq_f64(a, b));
#endif
}
#endif

/* Each coefficient group contains four taps, highest power first. Only
 * NEON FP64 needs two vector loads per power. Order is constant per kernel. */
SIMD_INLINE(arm_vec_t) arm_coef(sample_t const * h, int j, arm_vec_t x, int order)
{
  arm_vec_t r;
  int const step = 4 / ARM_LANES;
  if (!order) return arm_load(h, j);
  /* Skip the other powers stored with each preceding tap group. */
  j += (j / step) * step * order;
  r = vMac(arm_load(h,j), x, arm_load(h,j+step));
  if (order >= 2) r = vMac(r, x, arm_load(h,j+2*step));
  if (order == 3) r = vMac(r, x, arm_load(h,j+3*step));
  return r;
}

SIMD_INLINE(arm_vec_t) arm_fir(sample_t const * in, sample_t const * h,
    int groups, sample_t frac, int order)
{
  int const n = groups * (4 / ARM_LANES);
  int j = 2;
  arm_vec_t x = vLds(frac);
#define PRODUCT(k) vMul(arm_load(in,k), arm_coef(h,k,x,order))
#define ACCUM(s,k) s = vMac(arm_load(in,k), arm_coef(h,k,x,order), s)
  arm_vec_t s0 = PRODUCT(0), s1;
  arm_vec_t s2 = vZero(), s3 = vZero();
  if (n == 1) return s0;
  s1 = PRODUCT(1);

  /* Use four independent chains for longer filters. The common short
   * filters use two per output to limit register pressure and reductions. */
  if (n >= 8) {
    s2 = PRODUCT(2);
    s3 = PRODUCT(3);
    for (j = 4; j + 4 <= n; j += 4) {
      ACCUM(s0, j);
      ACCUM(s1, j+1);
      ACCUM(s2, j+2);
      ACCUM(s3, j+3);
    }
  }
  for (; j + 2 <= n; j += 2) {
    ACCUM(s0, j);
    ACCUM(s1, j+1);
  }
  if (j < n) ACCUM(s0, j);
  if (n >= 8) {
    s0 = vAdd(s0, s2);
    s1 = vAdd(s1, s3);
  }
  return vAdd(s0, s1);
#undef PRODUCT
#undef ACCUM
}

#if !WITH_FLOAT_STD_PREC_CLOCK
SIMD_INLINE(arm_vec_t) arm_interp_at(sample_t const * in, sample_t const * h,
    int64p_t at, int phase_bits, int groups, int order)
{
  uint32_t const frac = at.parts.ls;
  int const phase = (int)(frac >> (32 - phase_bits));
  sample_t const x = (sample_t)(frac << phase_bits) * (sample_t)(1 / MULT32);
  return arm_fir(in + at.parts.ms, h + (order+1)*4*groups*phase,
      groups, x, order);
}

/* Standard 32.32 clock. Check the second position before reading either
 * window. Two cubic NEON FP64 outputs need too many live registers, so
 * accumulate one output at a time in that case. */
SIMD_INLINE(int) arm_interp_block(stage_t * p, sample_t const * input,
    sample_t const * h, sample_t * output, int num_in, int groups, int order)
{
  int const phase_bits = p->phase_bits;
  int64_t const step = p->step.whole;
  int64p_t at;
  int i = 0;
  at.all = p->at.whole;
  if (groups >= 2 && groups <= 6 && !(ARM_LANES == 2 && order == 3)) {
    int64p_t second;
    second.all = at.all + step;
    for (; second.parts.ms < num_in; i += 2) {
      arm_vec_t sum0 = arm_interp_at(input, h, at, phase_bits, groups, order);
      arm_vec_t sum1 = arm_interp_at(input, h, second, phase_bits, groups, order);
      arm_store_pair(output + i, sum0, sum1);
      at.all = second.all + step;
      second.all = at.all + step;
    }
  }
  for (; at.parts.ms < num_in; ++i, at.all += step)
    output[i] = vSum(arm_interp_at(input, h, at, phase_bits, groups, order));
  fifo_read(&p->fifo, at.parts.ms, NULL);
  p->at.whole = at.parts.ls;
  return i;
}
#endif
