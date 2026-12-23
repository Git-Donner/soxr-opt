/* SoX Resampler Library
 * Licence for this file: LGPL v2.1                  See LICENCE for details. */

/* This translation unit alone is built with SVE. Keep the compiler's vector
 * length scalable so the worker-thread svcntb() checks cannot fold to true. */
#include <arm_sve.h>
#include <assert.h>
#include <string.h>
#include <stdlib.h>
#include "internal.h"
#include "cr.h"

#if defined(SOXR_ARM_DFT3) && WITH_CR64S
#define D3_SVE
#define D3_STAGE dft3_sve64
#include "arm-dft3.h"
#undef D3_SVE

stage_fn_t _soxr_sve_dft3(void)
{
  return svcntb() == 32? dft3_sve64 : NULL;
}
#endif

#define SOXR_SVE_KERNEL
#define SIMD_INLINE(T) static __inline T __attribute__((always_inline))
#define COEFS ((sample_t const *)p->shared->poly_fir_coefs)

/* SVE1 has a horizontal reduction for each of the two independent sums. */
#define arm_store_pair(out,a,b) do { \
  (out)[0] = vSum(a); \
  (out)[1] = vSum(b); \
} while (0)

#if WITH_CR32S
/* For order zero the four-tap groups are contiguous. A final group of
 * four needs predication on BOTH loads, including the last phase/flush. */
SIMD_INLINE(svfloat32_t) sve_dot32(float const * in, float const * h, int groups)
{
  svbool_t all = svptrue_b32();
  svbool_t half = svptrue_pat_b32(SV_VL4);
  svbool_t first = groups == 1? half : all;
  svfloat32_t s0 = svmul_f32_x(all, svld1_f32(first, in), svld1_f32(first, h));
  svfloat32_t s1;
  int j;
  if (groups <= 2) return s0;
  first = groups == 3? half : all;
  /* For 12 or 16 taps the independent chains are across outputs. Fold
   * the second vector directly into its own output's accumulator. */
  if (groups <= 4)
    return svmla_f32_m(first, s0, svld1_vnum_f32(first, in, 1),
        svld1_vnum_f32(first, h, 1));
  s1 = svmul_f32_x(all, svld1_vnum_f32(all, in, 1), svld1_vnum_f32(all, h, 1));
  for (j = 4; j + 4 <= groups; j += 4) {
    int k = 4*j;
    s0 = svmla_f32_m(all, s0, svld1_f32(all, in+k), svld1_f32(all, h+k));
    s1 = svmla_f32_m(all, s1, svld1_f32(all, in+k+8), svld1_f32(all, h+k+8));
  }
  if (j + 2 <= groups) {
    s0 = svmla_f32_m(all, s0, svld1_f32(all, in+4*j), svld1_f32(all, h+4*j));
    j += 2;
  }
  if (j < groups) {
    s1 = svmla_f32_m(half, s1, svld1_f32(half, in+4*j), svld1_f32(half, h+4*j));
  }
  return svadd_f32_x(all, s0, s1);
}

#define sample_t float
#define arm_vec_t svfloat32_t
#define vSum(a) svaddv_f32(svptrue_b32(),a)
#define ARM_DOT sve_dot32
#define FUNCTION sve32_0
#define FIR_LENGTH p->n
#include "poly-fir0.h"
#undef ARM_DOT
#undef vSum
#undef arm_vec_t
#undef sample_t
#endif

#if WITH_CR64S
/* Four doubles per vector match the existing coef4 layout for all orders. */
typedef double sample_t;
typedef svfloat64_t arm_vec_t;
#define ARM_LANES 4
#define vZero()      svdup_f64(0)
#define vMul(a,b)    svmul_f64_x(svptrue_b64(),a,b)
#define vAdd(a,b)    svadd_f64_x(svptrue_b64(),a,b)
#define vMac(a,b,c)  svmla_f64_m(svptrue_b64(),c,a,b)
#define vLds(a)      svdup_f64(a)
#define vLd(a)       svld1_f64(svptrue_b64(),a)
#define vSum(a)      svaddv_f64(svptrue_b64(),a)
#include "arm-fir.h"

#define FUNCTION sve64_0
#define FIR_LENGTH p->n
#include "poly-fir0.h"

#define FUNCTION sve64_1
#define COEF_INTERP 1
#define PHASE_BITS p->phase_bits
#define FIR_LENGTH p->n
#include "poly-fir.h"

#define FUNCTION sve64_2
#define COEF_INTERP 2
#define PHASE_BITS p->phase_bits
#define FIR_LENGTH p->n
#include "poly-fir.h"

#define FUNCTION sve64_3
#define COEF_INTERP 3
#define PHASE_BITS p->phase_bits
#define FIR_LENGTH p->n
#include "poly-fir.h"
#endif

stage_fn_t _soxr_sve_poly(bool is_double, int order)
{
  if (svcntb() != 32) return NULL;
#if WITH_CR64S
  if (is_double) {
    static stage_fn_t const filters[] = {sve64_0, sve64_1, sve64_2, sve64_3};
    return filters[order];
  }
#endif
#if WITH_CR32S
  /* Interpolated FP32 coefficients are interleaved in groups of four;
   * use NEON to avoid shuffling the different powers together. */
  if (!is_double && !order) return sve32_0;
#endif
  return NULL;
}
