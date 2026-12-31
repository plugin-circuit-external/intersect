/* The few names PFFFT takes from ARM's arm_neon.h, for WebAssembly: it means emscripten's there, which the module's compiler doesn't have. */

#pragma once

typedef float float32x4_t __attribute__ ((__vector_size__ (16)));
typedef float float32x2_t __attribute__ ((__vector_size__ (8)));
typedef struct { float32x4_t val[2]; } float32x4x2_t;

static inline float32x4_t vdupq_n_f32 (float x) { return (float32x4_t) { x, x, x, x }; }
static inline float32x4_t vld1q_dup_f32 (const float* x) { return vdupq_n_f32 (*x); }
static inline float32x4_t vmulq_f32 (float32x4_t a, float32x4_t b) { return a * b; }
static inline float32x4_t vaddq_f32 (float32x4_t a, float32x4_t b) { return a + b; }
static inline float32x4_t vsubq_f32 (float32x4_t a, float32x4_t b) { return a - b; }
static inline float32x4_t vmlaq_f32 (float32x4_t a, float32x4_t b, float32x4_t c) { return a + b * c; }
static inline float32x2_t vget_low_f32 (float32x4_t a) { return __builtin_shufflevector (a, a, 0, 1); }
static inline float32x2_t vget_high_f32 (float32x4_t a) { return __builtin_shufflevector (a, a, 2, 3); }
static inline float32x4_t vcombine_f32 (float32x2_t a, float32x2_t b) { return __builtin_shufflevector (a, b, 0, 1, 2, 3); }

static inline float32x4x2_t vzipq_f32 (float32x4_t a, float32x4_t b)
{
    return (float32x4x2_t) { { __builtin_shufflevector (a, b, 0, 4, 1, 5), __builtin_shufflevector (a, b, 2, 6, 3, 7) } };
}

static inline float32x4x2_t vuzpq_f32 (float32x4_t a, float32x4_t b)
{
    return (float32x4x2_t) { { __builtin_shufflevector (a, b, 0, 2, 4, 6), __builtin_shufflevector (a, b, 1, 3, 5, 7) } };
}
