/* SPDX-License-Identifier: MPL-2.0
 * RingCheck: while the driver plays, copies its ring with a second DMA channel and compares that with what the
 * 68k reads there. They differ if the cache was not written back: the display then gets something else than the
 * mixer made.
 */
#include <dos/dos.h>
#include <exec/memory.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <stdio.h>
#include <string.h>
#include "../src/audio.h"
#include "../src/dma40.h"

const char VersionTag[] = "$VER: RingCheck 0.1 (24.12.2026)";

static ULONG peak(const ULONG *words, ULONG count)
{
    ULONG top = 0;
    for (; count; --count) {
        LONG v = (LONG)(le32(*words++) << 4) >> 8;
        if (v < 0) v = -v;
        if ((ULONG)v > top) top = v;
    }
    return top;
}

int main(void)
{
    struct board b;
    const char *missing = board_find(&b);
    ULONG playing = 0, *ring, *copy, *before, bytes, length, i, round;
    int n = -1, result = RETURN_FAIL;
    if (missing) { printf("Not found: %s\n", missing); return RETURN_FAIL; }
    audio_refusal(&b, &b.ports[0], reg_read(b.hvs) & 0xff); /* for its clock */
    for (i = 0; i < DMA40_COUNT; ++i) {
        ULONG channel = b.dma + i * 0x100;
        if (!(b.dma_mask & (1ul << (i + DMA40_FIRST)))) continue;
        if (!(reg_read(channel + DMA40_CS) & DMA40_CS_ACTIVE)) continue;
        ring = (ULONG *)(reg_read(channel + DMA40_CB) << 5);
        if (ring && TypeOfMem(ring) && le32(ring[3]) == b.ports[0].fifo_lo) playing = channel;
    }
    if (!playing) { puts("Nothing is playing."); return RETURN_WARN; }
    ring = (ULONG *)le32(((ULONG *)(reg_read(playing + DMA40_CB) << 5))[1]); /* the segment being played */
    bytes = 2 * 6144;
    copy = dma_alloc(&b, bytes + 64);
    before = AllocVec(bytes, MEMF_PUBLIC);
    if (!copy || !before) goto done;
    printf("Ring data at %08x\n", (ULONG)ring);
    for (round = 0; round < 5; ++round) {
        ULONG *block = copy + bytes / 4, differ = 0, channel;
        memset(copy, 0xee, bytes);
        memset(block, 0, 64);
        block[0] = le32(DMA40_TI_WAIT_RESP);
        block[1] = le32((ULONG)ring);
        block[2] = le32(DMA40_INFO_INC | DMA40_INFO_SIZE_128);
        block[3] = le32((ULONG)copy);
        block[4] = block[2];
        block[5] = le32(bytes);
        length = bytes + 64;
        CachePreDMA(copy, &length, 0);
        Forbid();
        n = dma_take(&b, (ULONG)block);
        if (n < 0) { Permit(); puts("No free channel."); goto done; }
        channel = b.dma + DMA40_CHANNEL(n);
        memcpy(before, ring, bytes);
        reg_write(channel + DMA40_CS, (3ul << 8) | DMA40_CS_ACTIVE);
        for (i = 0; i < 100000 && reg_read(channel + DMA40_CB); ++i) ;
        Permit();
        if (!dma_stop(channel)) { puts("The copy did not stop: reboot."); return RETURN_FAIL; }
        dma_clear(channel);
        length = bytes + 64;
        CachePostDMA(copy, &length, 0);
        for (i = 0; i < bytes / 4; ++i) differ += copy[i] != before[i];
        printf("%u words, %u differ; peak seen by the 68k %u, by the DMA %u\n", bytes / 4, differ,
               peak(before, bytes / 4), peak(copy, bytes / 4));
        Delay(13);
    }
    result = RETURN_OK;
done:
    if (copy) FreeMem(copy, bytes + 64);
    FreeVec(before);
    return result;
}
