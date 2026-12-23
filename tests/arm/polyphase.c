/* SoX Resampler Library
 * Licence for this file: LGPL v2.1                  See LICENCE for details. */

/* Compare scalar, NEON and automatic dispatch using identical coefficient
 * interpolation settings. Exercise short blocks, phase carry and flushing. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <soxr.h>

#define FRAMES 8195
#define CAPACITY (FRAMES * 2)
#define CHANNELS 2
static double input[CHANNELS * FRAMES];
static double reference[CHANNELS * CAPACITY], result[CHANNELS * CAPACITY];

typedef struct {
  unsigned in_rate, out_rate, recipe, flags, interp;
} test_t;

static test_t const cases[] = {
  /* Exercise both L/3 stages and the ordinary FFT path in each precision. */
  {48000, 16000, SOXR_HQ, 0, 0},
  {24000, 16000, SOXR_HQ, 0, 0},
  {8000, 16000, SOXR_HQ, 0, 0},
  {32000, 16000, SOXR_HQ, 0, 0},
  {48000, 16000, SOXR_VHQ, 0, 0},
  {24000, 16000, SOXR_VHQ, 0, 0},
  {8000, 16000, SOXR_VHQ, 0, 0},
  {32000, 16000, SOXR_VHQ, 0, 0},
  /* Short rational filters with a carry on one or both phase steps. */
  {44100, 16000, SOXR_HQ, 0, 0},
  {44100, 16000, SOXR_VHQ, 0, 0},
  {96000, 44100, SOXR_VHQ, 0, 0},
  {44100, 48000, SOXR_HQ, 0, 0},
  {48000, 44100, SOXR_HQ, 0, 0},
  {44100, 48000, SOXR_VHQ, 0, 0},
  {48000, 44100, SOXR_VHQ, 0, 0},
  {50000, 34000, SOXR_HQ, 0, 0}, /* Three groups, masked SVE FP32 tail. */
  {44100, 48000, SOXR_LQ, 0, 0}, /* Long filter, including a partial vector. */
  /* Default interpolation orders and both directions of the 32.32 clock. */
  {44100, 65537, SOXR_HQ, 0, 0},
  {65537, 44100, SOXR_HQ, 0, 0},
  {44100, 65537, SOXR_VHQ, 0, 0},
  {65537, 44100, SOXR_VHQ, 0, 0},
  {44100, 65537, SOXR_HQ, 0, SOXR_COEF_INTERP_LOW},
  {65537, 44100, SOXR_HQ, SOXR_HI_PREC_CLOCK, SOXR_COEF_INTERP_HIGH},
  {65537, 44100, SOXR_HQ, SOXR_DOUBLE_PRECISION, SOXR_COEF_INTERP_LOW},
  {65537, 44100, SOXR_VHQ, 0, SOXR_COEF_INTERP_LOW},
  {44100, 65537, SOXR_VHQ, SOXR_HI_PREC_CLOCK, SOXR_COEF_INTERP_HIGH}
};

static int convert(test_t const * t, int mode, int dbl, double * output)
{
  soxr_io_spec_t io = soxr_io_spec(SOXR_FLOAT64_I, SOXR_FLOAT64_I);
  soxr_quality_spec_t q = soxr_quality_spec(t->recipe, t->flags);
  soxr_runtime_spec_t r = soxr_runtime_spec(1);
  soxr_error_t error;
  soxr_t p;
  size_t in = 0, out = 0, used, produced;
  size_t expected = (size_t)((double)FRAMES * t->out_rate / t->in_rate + .5);
  char const * engine = dbl? (mode? "cr64s" : "cr64") : (mode? "cr32s" : "cr32");

  r.flags = t->interp;
  /* Check default engine selection independently of forced SIMD. */
  if (mode == 3) {
    if (unsetenv("SOXR_USE_SIMD") || unsetenv("SOXR_USE_SVE")) return 1;
  }
  else if (setenv("SOXR_USE_SIMD", mode? "1" : "0", 1) ||
      setenv("SOXR_USE_SVE", mode == 2? "1" : "0", 1)) return 1;
  p = soxr_create(t->in_rate, t->out_rate, CHANNELS, &error, &io, &q, &r);
  if (!p || error || strcmp(soxr_engine(p), engine)) {
    fprintf(stderr, "Expected engine %s, got %s, error %s\n", engine,
        p? soxr_engine(p) : "(none)", soxr_strerror(error));
    soxr_delete(p);
    return 1;
  }
  for (;;) {
    size_t n = FRAMES - in, avail = CAPACITY - out;
    /* Vary block sizes independently of the reference conversion. */
    size_t const block = mode == 3? 31 : 113;
    size_t const space = mode == 3? 16 : 97;
    if (n > block) n = block;
    if (avail > space) avail = space;
    if (!avail) break;
    error = soxr_process(p, n? input + CHANNELS*in : NULL, n, &used,
        output + CHANNELS*out, avail, &produced);
    if (error || (!used && !produced)) break;
    in += used;
    out += produced;
  }
  soxr_delete(p);
  return error || in != FRAMES || out != expected;
}

int main(void)
{
  unsigned seed = 7;
  size_t i, j;
  int mode;
  unsetenv("SOXR_COEF_INTERP");
  unsetenv("SOXR_USE_SIMD32");
  unsetenv("SOXR_USE_SIMD64");
  for (i = 0; i < CHANNELS * FRAMES; ++i) {
    seed = seed * 1664525u + 1013904223u;
    input[i] = (double)seed / 4294967296. - .5;
  }
  for (i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
    test_t const * t = cases + i;
    int dbl = t->recipe == SOXR_VHQ || (t->flags & SOXR_DOUBLE_PRECISION);
    double limit = dbl? 1e-12 : 1e-6;
    size_t n = (size_t)((double)FRAMES * t->out_rate / t->in_rate + .5);
    int dft3 = t->out_rate == 16000 &&
        (t->in_rate == 48000 || t->in_rate == 24000);
    if (unsetenv("SOXR_DFT3_SIZE")) return 1;
    for (mode = 0; mode <= (dft3? 4 : 3); ++mode) {
      double peak = 0;
      /* Run the same L/3 inputs through the full-length FFT as well. */
      if (mode == 4 && setenv("SOXR_DFT3_SIZE", "0", 1)) return 1;
      if (convert(t, mode, dbl, mode? result : reference)) {
        fprintf(stderr, "Conversion failed for case %u mode %d\n", (unsigned)i, mode);
        return 1;
      }
      if (!mode) continue;
      for (j = 0; j < CHANNELS * n; ++j) {
        double diff = fabs(result[j] - reference[j]);
        if (!(diff <= limit)) {
          fprintf(stderr, "Case %u mode %d sample %u error %g\n",
              (unsigned)i, mode, (unsigned)j, diff);
          return 1;
        }
        if (diff > peak) peak = diff;
      }
      printf("%u -> %u, FP%d, mode %d, peak %g\n",
          t->in_rate, t->out_rate, dbl? 64 : 32, mode, peak);
    }
  }
  return 0;
}
