/* SoX Resampler Library. Licence: LGPL v2.1. See LICENCE for details. */

#ifndef soxr_arm_included
#define soxr_arm_included

/* AArch64 compilers generally do not define the AArch32 macro __arm__. */
#if defined(__aarch64__) || defined(__arm64__) || defined(_M_ARM64)
  #define SOXR_ARM64 1
#else
  #define SOXR_ARM64 0
#endif

#if defined(_MSC_VER) && defined(_M_ARM64) && !defined(__clang__)
  #define SOXR_NEON_HEADER <arm64_neon.h>
#else
  #define SOXR_NEON_HEADER <arm_neon.h>
#endif

#endif
