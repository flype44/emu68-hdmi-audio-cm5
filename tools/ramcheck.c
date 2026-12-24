/* SPDX-License-Identifier: MPL-2.0
 * RamCheck: does the DMA read, at a 68k address, what the 68k wrote there? In every free part of the RAM the device
 * tree describes. The DMA only reads there; it writes to a buffer between
 * 08000000 and 3CE00000, where that was seen to work.
 */
#include <dos/dos.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <stdio.h>
#include <string.h>
#include "../src/audio.h"
#include "../src/dma40.h"

const char VersionTag[] = "$VER: RamCheck 0.1 (24.12.2026)";
#define BYTES 4096u
#define ZONE 0x04000000ul /* one try in each 64 MB */

int main(void)
{
    struct board b;
    const char *missing = board_find(&b);
    struct MemHeader *mh;
    ULONG *copy, i, zone, tried = 0, wrong = 0;
    if (missing) { printf("Not found: %s\n", missing); return RETURN_FAIL; }
    audio_refusal(&b, &b.ports[0], reg_read(b.hvs) & 0xff); /* for its clock */
    Forbid();
    for (mh = (struct MemHeader *)SysBase->MemList.lh_Head; mh->mh_Node.ln_Succ;
         mh = (struct MemHeader *)mh->mh_Node.ln_Succ)
        printf("AmigaOS memory %08x to %08x, attributes %04x\n", (ULONG)mh->mh_Lower, (ULONG)mh->mh_Upper,
               mh->mh_Attributes);
    Permit();
    copy = dma_alloc_in(0x08000000, 0x3ce00000, BYTES + 64);
    if (!copy) { puts("No memory."); return RETURN_FAIL; }
    for (i = 0; i < b.ram_count; ++i) {
        ULONG last = b.ram[i].first + b.ram[i].bytes;
        printf("Device tree RAM %08x to %08x\n", b.ram[i].first, last);
        for (zone = b.ram[i].first; zone < last; zone = (zone & ~(ZONE - 1)) + ZONE) {
            ULONG end = (zone & ~(ZONE - 1)) + ZONE, *from, *block = copy + BYTES / 4, k, length, channel, differ = 0;
            int n;
            from = dma_alloc_in(zone, end < last ? end : last, BYTES);
            if (!from) { printf("  %08x nothing free\n", zone); continue; }
            for (k = 0; k < BYTES / 4; ++k) from[k] = ((ULONG)from + k * 4) * 2654435761ul ^ 0x5a5a1234;
            memset(copy, 0xee, BYTES);
            memset(block, 0, 64);
            block[0] = le32(DMA40_TI_WAIT_RESP);
            block[1] = le32((ULONG)from);
            block[2] = block[4] = le32(DMA40_INFO_INC | DMA40_INFO_SIZE_128);
            block[3] = le32((ULONG)copy);
            block[5] = le32(BYTES);
            length = BYTES;
            CachePreDMA(from, &length, DMA_ReadFromRAM);
            length = BYTES + 64;
            CachePreDMA(copy, &length, 0);
            n = dma_take(&b, (ULONG)block);
            if (n < 0) { puts("No free channel."); FreeMem(from, BYTES); break; }
            channel = b.dma + DMA40_CHANNEL(n);
            reg_write(channel + DMA40_CS, (3ul << 8) | DMA40_CS_ACTIVE);
            for (k = 0; k < 100000 && reg_read(channel + DMA40_CB); ++k) ;
            if (!dma_stop(channel)) { puts("The DMA did not stop: reboot."); return RETURN_FAIL; }
            dma_clear(channel);
            length = BYTES + 64;
            CachePostDMA(copy, &length, 0);
            for (k = 0; k < BYTES / 4; ++k) differ += copy[k] != from[k];
            ++tried;
            if (differ) ++wrong;
            printf("  %08x %s\n", (ULONG)from, differ ? "DIFFERENT" : "same");
            FreeMem(from, BYTES);
        }
    }
    FreeMem(copy, BYTES + 64);
    printf("%u places tried, %u wrong\n", tried, wrong);
    return wrong ? RETURN_ERROR : RETURN_OK;
}
