/* SPDX-License-Identifier: MPL-2.0
 * From AHI's mixing buffers (blocks of any size, 16 or 32-bit stereo) to IEC958 words in the DMA's segments.
 * Pure C, tested on the host against src/iec958.h.
 */
#ifndef PCM_H
#define PCM_H
#include <stdint.h>
#include "../src/dma40.h"
#include "../src/iec958.h"

#define PCM_UNITY 0x10000u /* AHI's Fixed 1.0 */
#define PCM_SLEW 64u       /* volume change per frame: 0 to full in 21 ms, without clicks */

/* One program's input */
struct pcm {
    const void *samples;  /* what is left of the mixer's block */
    unsigned left;        /* frames */
    unsigned hifi;        /* 32-bit samples */
    unsigned volume;      /* now, moving to the target */
    unsigned target;
};

/* Gives the next block in pcm->samples and pcm->left. 0 to stop. */
typedef int (*pcm_source)(void *context, struct pcm *pcm);

/* iec958() for the frames that carry no channel status and start no block (40 to 191), which are most. */
static inline uint32_t pcm_word(int32_t sample, uint32_t tag)
{
    uint32_t v = ((uint32_t)sample & 0xffffffu) << 4, p = v ^ v >> 16;
    p ^= p >> 8;
    p ^= p >> 4;
    return v | tag | (0x6996u >> (p & 15u) & 1u) << 31;
}

static inline int32_t pcm_scale(int32_t sample, unsigned volume)
{
    return (int32_t)(((int64_t)sample * (int32_t)volume) >> 16);
}

/* 24-bit signed samples */
static inline int32_t pcm_get(const struct pcm *c, unsigned i)
{
    return c->hifi ? ((const int32_t *)c->samples)[i] >> 8 : ((const int16_t *)c->samples)[i] * 256;
}

/* Adds `frames` of one program to `sum` (24-bit samples: 32 bits hold 128 programs), asking for as many blocks as
 * it takes. The rest of the last one is kept. 0 if the source stopped: what it gave is in the sum. */
static inline int pcm_mix(struct pcm *c, int32_t *sum, unsigned frames, pcm_source source, void *context)
{
    while (frames) {
        unsigned n, i;
        if (!c->left && (!source(context, c) || !c->left)) return 0;
        n = c->left < frames ? c->left : frames;
        for (i = 0; i < n; ++i) {
            int32_t l = pcm_get(c, i * 2u), r = pcm_get(c, i * 2u + 1u);
            if (c->volume != c->target) {
                if (c->volume < c->target)
                    c->volume = c->target - c->volume > PCM_SLEW ? c->volume + PCM_SLEW : c->target;
                else c->volume = c->volume - c->target > PCM_SLEW ? c->volume - PCM_SLEW : c->target;
            }
            if (c->volume != PCM_UNITY) {
                l = pcm_scale(l, c->volume);
                r = pcm_scale(r, c->volume);
            }
            *sum++ += l;
            *sum++ += r;
        }
        c->samples = (const char *)c->samples + n * (c->hifi ? 8u : 4u);
        c->left -= n;
        frames -= n;
    }
    return 1;
}

static inline int32_t pcm_clip(int32_t v) { return v > 0x7fffff ? 0x7fffff : v < -0x800000 ? -0x800000 : v; }

/* The sum to IEC958 words. It starts on an IEC958 block. */
static inline void pcm_pack(const int32_t *sum, uint32_t *out, unsigned frames)
{
    unsigned i, frame = 0;
    for (i = 0; i < frames; ++i) {
        int32_t l = pcm_clip(*sum++), r = pcm_clip(*sum++);
        if (frame < 40u) {
            *out++ = le32(iec958(l, frame, 0));
            *out++ = le32(iec958(r, frame, 1));
        } else {
            *out++ = le32(pcm_word(l, IEC958_TAG_M));
            *out++ = le32(pcm_word(r, IEC958_TAG_W));
        }
        if (++frame == IEC958_FRAMES) frame = 0;
    }
}

static inline void pcm_silence(uint32_t *out, unsigned frames)
{
    unsigned i;
    for (i = 0; i < frames; ++i) {
        *out++ = le32(iec958(0, i % IEC958_FRAMES, 0));
        *out++ = le32(iec958(0, i % IEC958_FRAMES, 1));
    }
}
#endif
