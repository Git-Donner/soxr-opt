/* SoX Resampler Library. Licence: LGPL v2.1. See LICENCE for details.
 * AArch64 forward real radix-4 helpers. Included inside pffft.c after
 * selecting the single- or double-precision SIMD interface. */

#if PFFFT_DOUBLE
typedef float64x2_t radf4_twiddle;
#define RADF4_LOAD_PAIR vld1q_f64
#else
typedef float32x2_t radf4_twiddle;
#define RADF4_LOAD_PAIR vld1_f32
#endif

/* Multiply (r + i*j) by the conjugate of [cos, sin]. The same coefficient
 * pair serves both 128-bit halves of the FP64 PFFFT vector. */
static ALWAYS_INLINE(void) radf4_rotate(v4sf r, v4sf i, radf4_twiddle w,
    v4sf *re, v4sf *im)
{
#if PFFFT_DOUBLE
  *re = vPair(vfmaq_laneq_f64(vmulq_laneq_f64(i.lo,w,1), r.lo,w,0),
              vfmaq_laneq_f64(vmulq_laneq_f64(i.hi,w,1), r.hi,w,0));
  *im = vPair(vfmsq_laneq_f64(vmulq_laneq_f64(i.lo,w,0), r.lo,w,1),
              vfmsq_laneq_f64(vmulq_laneq_f64(i.hi,w,0), r.hi,w,1));
#else
  *re = vfmaq_lane_f32(vmulq_lane_f32(i,w,1), r,w,0);
  *im = vfmsq_lane_f32(vmulq_lane_f32(i,w,0), r,w,1);
#endif
}

static ALWAYS_INLINE(void) radf4_first(const v4sf *x, v4sf *y, int stride, int ido)
{
  v4sf a = x[0], b = x[stride], c = x[2*stride], d = x[3*stride];
  v4sf t = VADD(b,d), u = VADD(a,c);
  y[0] = VADD(t,u);
  y[2*ido-1] = VSUB(a,c);
  y[2*ido] = VSUB(d,b);
  y[4*ido-1] = VSUB(u,t);
}

/* One pair of output bins, with the reflected stream moving backwards. */
static ALWAYS_INLINE(void) radf4_pair(const v4sf *x, int stride,
    v4sf *forward, v4sf *reflected, int gap, radf4_twiddle w1,
    radf4_twiddle w2, radf4_twiddle w3)
{
  v4sf r1, i1, r2, i2, r3, i3;
  v4sf a, b, c, d, e, f, g, h;
  radf4_rotate(x[stride],   x[stride+1],   w1, &r1, &i1);
  radf4_rotate(x[2*stride], x[2*stride+1], w2, &r2, &i2);
  radf4_rotate(x[3*stride], x[3*stride+1], w3, &r3, &i3);
  a = VADD(r1,r3); b = VSUB(r3,r1);
  c = VADD(x[0],r2); d = VSUB(x[0],r2);
  e = VADD(i1,i3); f = VSUB(i1,i3);
  g = VADD(x[1],i2); h = VSUB(x[1],i2);
  forward[0] = VADD(a,c);
  forward[1] = VADD(e,g);
  reflected[0] = VSUB(d,f);
  reflected[1] = VSUB(b,h);
  forward[gap] = VADD(f,d);
  forward[gap+1] = VADD(b,h);
  reflected[gap] = VSUB(c,a);
  reflected[gap+1] = VSUB(e,g);
}

/* ido=4 has just one complex pair per row. Keep all three twiddles
 * outside the loop and produce all 16 output vectors in a single pass. */
static ALWAYS_INLINE(void) radf4_four(const v4sf * RESTRICT x,
    v4sf * RESTRICT y, int rows, const float *wa1, const float *wa2,
    const float *wa3, float minus_hsqt2)
{
  int k, stride = 4*rows;
  radf4_twiddle w1 = RADF4_LOAD_PAIR(wa1), w2 = RADF4_LOAD_PAIR(wa2);
  radf4_twiddle w3 = RADF4_LOAD_PAIR(wa3);
  for (k = 0; k < rows; ++k, x += 4, y += 16) {
    v4sf a, b, c, d, ti, tr;
    radf4_first(x, y, stride, 4);
    radf4_pair(x+1, stride, y+1, y+5, 8, w1,w2,w3);
    a = x[stride+3]; b = x[3*stride+3];
    c = x[3]; d = x[2*stride+3];
    ti = SVMUL(minus_hsqt2, VADD(a,b));
    tr = SVMUL(minus_hsqt2, VSUB(b,a));
    y[3] = VADD(tr,c);
    y[4] = VSUB(ti,d);
    y[11] = VSUB(c,tr);
    y[12] = VADD(ti,d);
  }
}

/* Combine ido=1 and ido=4. Each of the four inputs to the second
 * butterfly comes from a different quarter of the first stage. */
static NEVER_INLINE(void) radf4_join(int rows, const v4sf * RESTRICT x,
    v4sf * RESTRICT y, const float *wa)
{
  int k;
#if PFFFT_DOUBLE
  /* Each lane is independent. Process one native FP64 half at a time
   * so that all 16 first-stage results fit in the vector registers. */
  for (k = 0; k < 2*rows; ++k) {
    const double *in = (const double *)x + 2*k;
    double *out = (double *)y + (k/2)*64 + (k%2)*2;
    v4sf a[16], t[16], u[16];
    int j;
    /* Only the low result is consumed. Mirroring the lane lets the
     * inlined four-wide helpers use the same native value in both halves. */
    for (j = 0; j < 16; ++j) {
      float64x2_t v = vld1q_f64(in + 4*rows*j);
      a[j] = vPair(v,v);
    }
    radf4_first(a,   t,    4, 1);
    radf4_first(a+1, t+4,  4, 1);
    radf4_first(a+2, t+8,  4, 1);
    radf4_first(a+3, t+12, 4, 1);
    radf4_four(t, u, 1, wa, wa+4, wa+8, (float)-0.7071067811865475);
    for (j = 0; j < 16; ++j)
      vst1q_f64(out + 4*j, u[j].lo);
  }
#else
  for (k = 0; k < rows; ++k) {
    v4sf t[16];
    radf4_first(x + k,          t,    4*rows, 1);
    radf4_first(x + k + rows,   t+4,  4*rows, 1);
    radf4_first(x + k + 2*rows, t+8,  4*rows, 1);
    radf4_first(x + k + 3*rows, t+12, 4*rows, 1);
    radf4_four(t, y + 16*k, 1, wa, wa+4, wa+8, (float)-0.7071067811865475);
  }
#endif
}

static ALWAYS_INLINE(void) radf4_middle(const v4sf * RESTRICT cc,
    v4sf * RESTRICT ch, int stride, int ido, const float *wa1,
    const float *wa2, const float *wa3)
{
  int k, i;
  for (k = 0; k < stride; k += ido) {
    const v4sf *x = cc + k + 1;
    v4sf *a = ch + 4*k + 1, *b = ch + 4*k + 2*ido-3;
    /* Adjacent butterflies have independent complex products. Keep the
     * final pair separate so coefficients never need padding. */
    for (i = 0; i+4 < ido; i += 4) {
      radf4_twiddle u1 = RADF4_LOAD_PAIR(wa1+i), v1 = RADF4_LOAD_PAIR(wa1+i+2);
      radf4_twiddle u2 = RADF4_LOAD_PAIR(wa2+i), v2 = RADF4_LOAD_PAIR(wa2+i+2);
      radf4_twiddle u3 = RADF4_LOAD_PAIR(wa3+i), v3 = RADF4_LOAD_PAIR(wa3+i+2);
      radf4_pair(x+i, stride, a+i, b-i, 2*ido, u1,u2,u3);
      radf4_pair(x+i+2, stride, a+i+2, b-i-2, 2*ido, v1,v2,v3);
    }
    if (i+2 < ido)
      radf4_pair(x+i, stride, a+i, b-i, 2*ido, RADF4_LOAD_PAIR(wa1+i),
          RADF4_LOAD_PAIR(wa2+i), RADF4_LOAD_PAIR(wa3+i));
  }
}

#undef RADF4_LOAD_PAIR
