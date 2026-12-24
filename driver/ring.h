/* SPDX-License-Identifier: MPL-2.0
 * Who may write which segment of the DMA's ring. Both counts only grow (and may wrap):
 *   sent     segments the DMA has finished: it is playing segment `sent`
 *   written  segments prepared: the next one to write is `written`
 */
#ifndef RING_H
#define RING_H
#include <stdint.h>

#define RING_SEGMENTS 12u               /* of 16 ms */
#define RING_FRAMES (4u * 192u)         /* whole IEC958 blocks */
#define RING_AHEAD RING_SEGMENTS        /* music: 192 ms */
#define RING_AHEAD_LOW 3u               /* games: 48 ms */
#define RING_AHEAD_IDLE 6u              /* silence, waiting for the next program */

/* How many segments to keep written ahead of the DMA. The latency changes with it, the ring does not: going down,
 * the writer waits until the DMA has used what is ahead. A program that was never mixed (`fresh`) is mixed as early
 * as the ring allows: Emu68 translates the mixer then, which can take most of the 48 ms. */
static inline unsigned ring_ahead(unsigned playing, unsigned fresh, unsigned low)
{
    return fresh ? RING_AHEAD : low ? RING_AHEAD_LOW : playing ? RING_AHEAD : RING_AHEAD_IDLE;
}

/* The next segment is to be written now: the DMA has left it, and less than `ahead` are ready. Signed: the DMA may
 * be ahead of the writer. */
static inline int ring_free(uint32_t written, uint32_t sent, unsigned ahead)
{
    return (int32_t)(written - sent) < (int32_t)ahead;
}

/* The DMA caught up with the writer and is replaying old segments. */
static inline int ring_late(uint32_t written, uint32_t sent) { return (int32_t)(written - sent) <= 0; }

/* Where to go on after that: past the segment being played. */
static inline uint32_t ring_resume(uint32_t sent) { return sent + 1u; }
#endif
