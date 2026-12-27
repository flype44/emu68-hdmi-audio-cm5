/* SPDX-License-Identifier: MPL-2.0
 * CPU physical address -> 68k address, through the windows Emu68 lists in /emu68/bcm2712-mmio.
 * Each window is four cells: CPU address high, CPU address low, 68k address, size.
 */
#ifndef WINDOW_H
#define WINDOW_H
#include <stdint.h>

struct window { uint32_t cpu_hi, cpu_lo, m68k, size; };

/* The 68k address of `length` bytes at the CPU address, 0 if no window holds them all. */
static inline uint32_t window_map(const struct window *w, unsigned count, uint32_t hi, uint32_t lo, uint32_t length)
{
    for (; count; --count, ++w) {
        uint32_t offset = lo - w->cpu_lo;
        if (hi == w->cpu_hi && lo >= w->cpu_lo && offset < w->size && length <= w->size - offset)
            return w->m68k + offset;
    }
    return 0;
}

/* The CPU address of a 68k address in a window. Since Emu68 26.0 the SoC bus' "ranges" give the 68k address, where they
 * gave the CPU's: the DMA still needs that one. Any other address is left as it is. */
static inline void window_cpu(const struct window *w, unsigned count, uint32_t *hi, uint32_t *lo)
{
    for (; count && !*hi; --count, ++w) {
        uint32_t offset = *lo - w->m68k;
        if (*lo < w->m68k || offset >= w->size) continue;
        *lo = w->cpu_lo + offset;
        *hi = w->cpu_hi + (*lo < offset);
        return;
    }
}

/* The RAM of a device tree's /memory node that the DMA reaches at the address the CPU uses. */
struct ram { uint32_t first, bytes; };

/* `reg`: <address size>, `ranges`: the bus' "dma-ranges" <child parent size>, two cells each. Keeps the blocks below
 * 4 GB that lie in one range mapped one to one. Returns how many, `most` at most. */
static inline unsigned ram_blocks(const uint32_t *reg, unsigned cells, const uint32_t *ranges, unsigned range_cells,
                                  struct ram *out, unsigned most)
{
    unsigned i, k, n = 0;
    for (i = 0; i + 4u <= cells && n < most; i += 4u) {
        uint64_t first = (uint64_t)reg[i] << 32 | reg[i + 1u], bytes = (uint64_t)reg[i + 2u] << 32 | reg[i + 3u];
        if (!bytes || first + bytes > 0xffffffffull || first + bytes < first) continue;
        for (k = 0; k + 6u <= range_cells; k += 6u) {
            uint64_t child = (uint64_t)ranges[k] << 32 | ranges[k + 1u];
            uint64_t parent = (uint64_t)ranges[k + 2u] << 32 | ranges[k + 3u];
            uint64_t size = (uint64_t)ranges[k + 4u] << 32 | ranges[k + 5u];
            if (child != parent || first < child || first - child >= size || size - (first - child) < bytes) continue;
            out[n].first = (uint32_t)first;
            out[n++].bytes = (uint32_t)bytes;
            break;
        }
    }
    return n;
}
#endif
