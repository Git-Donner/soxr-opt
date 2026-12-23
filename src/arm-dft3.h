/* SoX Resampler Library. Licence: LGPL v2.1. See LICENCE for details.
 *
 * Real, unordered PFFFT convolution for L/3, L = 1 or 2. Instantiate once
 * per NEON precision and separately for SVE256 FP64 in arm-sve.c. */

#if defined D3_SVE
  #define D3_T double
  #define D3_V svfloat64_t
  #define D3_WIDTH 4
  #define D3_LOAD(p) svld1_f64(pg, p)
  #define D3_STORE(p,v) svst1_f64(pg, p, v)
  #define D3_MUL(a,b) svmul_f64_x(pg, a, b)
  #define D3_ADD(s,a,b) svmla_f64_x(pg, s, a, b)
  #define D3_SUB(s,a,b) svmls_f64_x(pg, s, a, b)
#elif defined D3_DOUBLE
  #define D3_T double
  #define D3_V float64x2_t
  #define D3_WIDTH 2
  #define D3_LOAD vld1q_f64
  #define D3_STORE vst1q_f64
  #define D3_MUL vmulq_f64
  #define D3_ADD vfmaq_f64
  #define D3_SUB vfmsq_f64
#else
  #define D3_T float
  #define D3_V float32x4_t
  #define D3_WIDTH 4
  #define D3_LOAD vld1q_f32
  #define D3_STORE vst1q_f32
  #define D3_MUL vmulq_f32
  #define D3_ADD vfmaq_f32
  #define D3_SUB vfmsq_f32
#endif

static void D3_STAGE(stage_t * p, fifo_t * output_fifo)
{
  fn_t const * const RDFT_CB = p->rdft_cb;
  dft_filter_t const * f = &p->shared->dft_filter[p->dft_filter_num];
  int const n = f->dft_length, count = f->dft3_block, L = p->L;
  D3_T const * h = (D3_T const *)f->coefs;
  D3_T * x = (D3_T *)p->dft_out, * out;
  D3_T const * in;
  D3_T dc[2], nyquist[2];
  int i, j, s;

#if defined D3_SVE
  svbool_t pg = svptrue_b64();
  if (svcntb() != 32) {
    p->neon_fn(p, output_fifo);
    return;
  }
#endif
  if (fifo_occupancy(&p->fifo) < 3*n) return;

  /* Each hop consumes whole triples, so the next block starts on phase 0.
   * All transform lengths are powers of two and multiples of four. */
  in = (D3_T const *)fifo_read_ptr(&p->fifo);
  for (i = 0; i < n; i += D3_WIDTH) {
#if defined D3_SVE
    svfloat64x3_t v = svld3_f64(pg, in + 3*i);
    D3_STORE(x + i, svget3_f64(v, 0));
    D3_STORE(x + n + i, svget3_f64(v, 1));
    D3_STORE(x + 2*n + i, svget3_f64(v, 2));
#else
  #if defined D3_DOUBLE
    float64x2x3_t v = vld3q_f64(in + 3*i);
  #else
    float32x4x3_t v = vld3q_f32(in + 3*i);
  #endif
    D3_STORE(x + i, v.val[0]);
    D3_STORE(x + n + i, v.val[1]);
    D3_STORE(x + 2*n + i, v.val[2]);
#endif
  }
  fifo_read(&p->fifo, 3*count, NULL);
  for (i = 0; i < 3; ++i)
    rdft_forward(n, f->dft_forward_setup, x + i*n, p->dft_scratch);

  /* PFFFT packs two independent real bins into the first complex slot. */
  for (s = 0; s < L; ++s) {
    D3_T const * b = h + s*3*n;
    dc[s] = x[0]*b[0] + x[n]*b[n] + x[2*n]*b[2*n];
    nyquist[s] = x[4]*b[4] + x[n+4]*b[n+4] + x[2*n+4]*b[2*n+4];
  }

  /* For each bin, Y_s = sum_r X_r H_sr. Read all inputs first so Y can
   * reuse the X buffers. The packed spectrum has four reals, then four
   * imaginaries regardless of the width of a native NEON register. */
  for (i = 0; i < n; i += 8) {
    for (j = i; j < i+4; j += D3_WIDTH) {
      D3_V x0 = D3_LOAD(x+j),     y0 = D3_LOAD(x+j+4);
      D3_V x1 = D3_LOAD(x+j+n),   y1 = D3_LOAD(x+j+n+4);
      D3_V x2 = D3_LOAD(x+j+2*n), y2 = D3_LOAD(x+j+2*n+4);
      for (s = 0; s < L; ++s) {
        D3_T const * b = h + j + s*3*n;
        D3_V r0 = D3_LOAD(b),     i0 = D3_LOAD(b+4);
        D3_V r1 = D3_LOAD(b+n),   i1 = D3_LOAD(b+n+4);
        D3_V r2 = D3_LOAD(b+2*n), i2 = D3_LOAD(b+2*n+4);
        D3_V re = D3_SUB(D3_MUL(x0,r0), y0,i0);
        D3_V im = D3_ADD(D3_MUL(x0,i0), y0,r0);
        re = D3_SUB(D3_ADD(re,x1,r1), y1,i1);
        im = D3_ADD(D3_ADD(im,x1,i1), y1,r1);
        re = D3_SUB(D3_ADD(re,x2,r2), y2,i2);
        im = D3_ADD(D3_ADD(im,x2,i2), y2,r2);
        D3_STORE(x + j + s*n, re);
        D3_STORE(x + j + s*n + 4, im);
      }
    }
  }
  for (s = 0; s < L; ++s) {
    x[s*n] = dc[s];
    x[s*n+4] = nyquist[s];
    rdft_backward(n, f->dft_backward_setup, x + s*n, p->dft_scratch);
  }
  out = (D3_T *)fifo_reserve(output_fifo, L*count);
  if (L == 1)
    memcpy(out, x, (size_t)count * sizeof(*out));
  else {
    for (i = 0; i + D3_WIDTH <= count; i += D3_WIDTH) {
#if defined D3_SVE
      svst2_f64(pg, out + 2*i, svcreate2_f64(D3_LOAD(x+i), D3_LOAD(x+n+i)));
#else
  #if defined D3_DOUBLE
      float64x2x2_t v;
  #else
      float32x4x2_t v;
  #endif
      v.val[0] = D3_LOAD(x+i);
      v.val[1] = D3_LOAD(x+n+i);
  #if defined D3_DOUBLE
      vst2q_f64(out + 2*i, v);
  #else
      vst2q_f32(out + 2*i, v);
  #endif
#endif
    }
    for (; i < count; ++i) {
      out[2*i] = x[i];
      out[2*i+1] = x[n+i];
    }
  }
}

#undef D3_T
#undef D3_V
#undef D3_WIDTH
#undef D3_LOAD
#undef D3_STORE
#undef D3_MUL
#undef D3_ADD
#undef D3_SUB
#undef D3_STAGE
