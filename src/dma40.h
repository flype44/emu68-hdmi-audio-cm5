/* SPDX-License-Identifier: MPL-2.0
 * 40-bit DMA channels of the BCM2712 (/axi/dma@10600, channels 6 to 11).
 * Registers and bits: Linux drivers/dma/bcm2835-dma.c (BCM2711_DMA40_*).
 */
#ifndef DMA40_H
#define DMA40_H
#include <stdint.h>

#define DMA40_FIRST 6u
#define DMA40_COUNT 6u
#define DMA40_CHANNEL(n) (((n) - DMA40_FIRST) * 0x100u)

#define DMA40_CS    0x00u
#define DMA40_CB    0x04u /* control block address >> 5 */
#define DMA40_DEBUG 0x0cu
#define DMA40_SRC   0x14u
#define DMA40_DEST  0x1cu
#define DMA40_DESTI 0x20u /* bits 0 to 7: the address above 4 GB */

#define DMA40_CS_ACTIVE       (1ul << 0)
#define DMA40_CS_END          (1ul << 1)
#define DMA40_CS_INT          (1ul << 2)
#define DMA40_CS_ERROR        (1ul << 10)
#define DMA40_CS_TRANSACTIONS (1ul << 25)
/* Protection 3, AXI priority 10, panic priority 15: the values of the HDMI nodes' "dmas" property. */
#define DMA40_CS_POLICY ((3ul << 8) | (10ul << 16) | (15ul << 20))
#define DMA40_CS_PRIORITIES (0xfful << 16)
#define DMA40_DEBUG_ERRORS 0x0ful
#define DMA40_DEBUG_RESET (1ul << 23)

#define DMA40_TI_INTEN     (1ul << 0)
#define DMA40_TI_WAIT_RESP (1ul << 2)
#define DMA40_TI_DREQ(n)   ((uint32_t)(n) << 9)
#define DMA40_TI_D_DREQ    (1ul << 15)
#define DMA40_INFO_INC      (1ul << 12)
#define DMA40_INFO_SIZE_128 (2ul << 13)

#define DMA40_BLOCK_BYTES 32u
#define DMA40_BLOCK_WORDS 8u

static inline uint32_t le32(uint32_t v)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap32(v);
#else
    return v;
#endif
}

static inline int dma40_idle(uint32_t cs, uint32_t cb)
{
    return cb == 0 && !(cs & (DMA40_CS_ACTIVE | DMA40_CS_TRANSACTIONS | DMA40_CS_ERROR));
}

/* The channel out of `allowed` that a session that is over left playing, -1 if there is none or a doubt: the only busy
 * one with the priorities we give. For when the audio still runs without an owner. CB, SRC and DEST cannot tell: the
 * control blocks may be overwritten by then (seen on the CM5), and DEST does not read as the FIFO's address while a
 * block is sent. cs[] and cb[] start at channel 6. */
static inline int dma40_left(uint32_t allowed, const uint32_t cs[DMA40_COUNT], const uint32_t cb[DMA40_COUNT])
{
    unsigned i;
    int left = -1;
    for (i = 0; i < DMA40_COUNT; ++i) {
        if (!(allowed & (1ul << (i + DMA40_FIRST))) || !cb[i]) continue;
        if ((cs[i] & DMA40_CS_PRIORITIES) != (DMA40_CS_POLICY & DMA40_CS_PRIORITIES)) continue;
        if (left >= 0) return -1;
        left = (int)(i + DMA40_FIRST);
    }
    return left;
}

/* An idle channel out of `allowed`, -1 if there is none. cs[] and cb[] start at channel 6. */
static inline int dma40_choose(uint32_t allowed, const uint32_t cs[DMA40_COUNT], const uint32_t cb[DMA40_COUNT])
{
    static const uint8_t order[] = {10, 9, 8, 7, 11, 6};
    unsigned i;
    for (i = 0; i < sizeof order; ++i) {
        unsigned n = order[i];
        if ((allowed & (1ul << n)) && dma40_idle(cs[n - DMA40_FIRST], cb[n - DMA40_FIRST])) return (int)n;
    }
    return -1;
}

/* How many of a ring's segments ended since the last call, for the interrupt server. INT is one flag: when interrupts
 * are held off for longer than a segment, two ends raise it once. CB, read after INT was cleared, tells where the DMA
 * is. `segment` is where it was, and is moved on. `soon`: the last end was counted much less than a segment ago, so a
 * CB that did not move means an end already counted; otherwise it means one that CB does not show yet. */
static inline unsigned dma40_passed(uint32_t cb, uint32_t blocks, unsigned segments, uint32_t *segment, int soon)
{
    uint32_t at = cb - (blocks >> 5), passed = 1;
    if (at < segments) { /* else not in the ring: only the interrupt is known */
        passed = at >= *segment ? at - *segment : at + segments - *segment;
        if (!passed && !soon) passed = 1;
    }
    *segment += passed;
    if (*segment >= segments) *segment -= segments;
    return passed;
}

/* One control block, stored little-endian: `bytes` of memory at `data` to the FIFO, then the block at `next`.
 * `data` and `next` are physical addresses below 4 GB. */
static inline void dma40_block(uint32_t *out, uint32_t data, uint32_t bytes, uint32_t next,
                               uint32_t fifo_hi, uint32_t fifo_lo, unsigned dreq, uint32_t flags)
{
    out[0] = le32(flags | DMA40_TI_WAIT_RESP | DMA40_TI_DREQ(dreq) | DMA40_TI_D_DREQ);
    out[1] = le32(data);
    out[2] = le32(DMA40_INFO_INC | DMA40_INFO_SIZE_128);
    out[3] = le32(fifo_lo);
    out[4] = le32(fifo_hi); /* one 32-bit register: no increment */
    out[5] = le32(bytes);
    out[6] = le32(next >> 5);
    out[7] = 0;
}

/* An endless ring: control block i sends segment i to the FIFO, interrupts, and goes on to the next one.
 * `blocks` is on 32 bytes, `data` and `bytes` on 16.
 * Returns 0, and writes nothing, if an argument cannot be used. */
static inline int dma40_ring(uint32_t *out, uint32_t blocks, uint32_t data, uint32_t bytes, unsigned segments,
                             uint32_t fifo_hi, uint32_t fifo_lo, unsigned dreq)
{
    unsigned i;
    if (!segments || !bytes || bytes > 0x3ffffffful || !dreq || dreq > 31u) return 0;
    if ((blocks & 31u) || (data & 15u) || (bytes & 15u) || (fifo_lo & 3u) || fifo_hi > 0xffu) return 0;
    if ((uint64_t)data + (uint64_t)bytes * segments > 0x100000000ull) return 0;
    if ((uint64_t)blocks + (uint64_t)segments * DMA40_BLOCK_BYTES > 0x100000000ull) return 0;
    for (i = 0; i < segments; ++i)
        dma40_block(out + i * DMA40_BLOCK_WORDS, data + i * bytes, bytes,
                    blocks + (i + 1u < segments ? i + 1u : 0) * DMA40_BLOCK_BYTES,
                    fifo_hi, fifo_lo, dreq, DMA40_TI_INTEN);
    return 1;
}
#endif
