/* SPDX-License-Identifier: MPL-2.0
 * The test tone: 440 Hz, one second left, one second right, one second on both. Integers only.
 */
#ifndef TONE_H
#define TONE_H
#include <stdint.h>

#define TONE_SECOND 48000u
#define TONE_FRAMES (3u * TONE_SECOND)
#define TONE_FADE 960u       /* 20 ms at both ends of each second */
#define TONE_PEAK 0x100000   /* 24-bit samples: -18 dB */
#define TONE_CYCLE 1200u     /* 11 periods of 440 Hz are 1200 frames exactly */

static inline int32_t tone_sample(unsigned frame, unsigned channel)
{
    unsigned second = frame / TONE_SECOND, at = frame % TONE_SECOND, end = TONE_SECOND - 1u - at;
    unsigned phase = at * 11u % TONE_CYCLE, x = phase % (TONE_CYCLE / 2u);
    /* Bhaskara's approximation of sin(pi x / 600), exact at 0, 1/6, 1/2 */
    int32_t p = (int32_t)(x * (600u - x)), v = (int32_t)((int64_t)TONE_PEAK * 16 * p / (5 * 360000 - 4 * p));
    unsigned edge = at < end ? at : end;
    if (second < 2u && second != channel) return 0;
    if (edge < TONE_FADE) v = (int32_t)((int64_t)v * edge / TONE_FADE);
    return phase < TONE_CYCLE / 2u ? v : -v;
}
#endif
