/* SPDX-License-Identifier: MPL-2.0
 * What the device tree says of the HDMI audio hardware, as 68k addresses.
 */
#ifndef BOARD_H
#define BOARD_H
#include <exec/types.h>
#include <stdint.h>
#include "hdmi.h"
#include "window.h"

struct port {
    ULONG core, phy, rm, packet, mai; /* 68k addresses, 0 if the port is not described */
    uint32_t fifo_hi, fifo_lo;        /* CPU address of MAI_DATA, the DMA's destination */
    ULONG tree_dreq;                  /* the DREQ of the device tree: shown, never used (see hdmi_dreq()) */
};

struct board {
    struct port ports[HDMI_PORTS];
    ULONG hvs, dvp, dma, timer;
    ULONG dma_mask;     /* channels the 68k may use */
    struct ram ram[4];  /* RAM the DMA reaches at its 68k address */
    ULONG ram_count;
    ULONG dma_irq[6];   /* GIC ids of channels 6 to 11, 0 if unknown */
};

/* Fills *b from the device tree, touching no register. NULL, or what is missing. */
const char *board_find(struct board *b);

/* The peripherals are little-endian. */
static inline ULONG reg_read(ULONG address)
{
    return __builtin_bswap32(*(volatile ULONG *)address);
}
static inline void reg_write(ULONG address, ULONG value)
{
    *(volatile ULONG *)address = __builtin_bswap32(value);
    __asm__ volatile ("nop" ::: "memory"); /* Emu68 ends the write before going on */
}
#endif
