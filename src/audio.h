/* SPDX-License-Identifier: MPL-2.0
 * Hardware side of a playback on HDMI0: registers, DMA channel, DMA interrupt. Shared by HDMITest and the driver.
 */
#ifndef AUDIO_H
#define AUDIO_H
#include <exec/tasks.h>
#include <exec/types.h>
#include "board.h"

#define AUDIO_SAVED 10u
struct audio_saved {
    ULONG address[AUDIO_SAVED], value[AUDIO_SAVED];
    ULONG slot[AUDIO_SLOT_WORDS];
    ULONG slot_on, ctl, gate;
};

/* The interrupt server's data. The server counts the segments sent and signals the task. */
struct dma_irq {
    ULONG channel, timer;
    ULONG blocks, segments;  /* the ring: its first control block, how many */
    struct Task *task;
    ULONG mask;
    volatile ULONG stopping; /* to be set before dma_stop(): the server no longer starts the channel again */
    ULONG segment;           /* the one being played */
    volatile ULONG count, calls, stuck, stamp, error, shortest, longest;
    volatile ULONG missed;   /* segments whose end had no interrupt of its own: in `count` all the same */
};

/* Why HDMI0 cannot play now, NULL if it can. Writes nothing. To be called before anything else here. */
const char *audio_refusal(const struct board *b, const struct port *p, unsigned silicon);
ULONG audio_now(void); /* microseconds */
ULONG audio_tmds(const struct port *p);

/* save, setup, play, restore. setup and restore return 0 if the packet engine did not follow (restore: or if a
 * register does not read as before). */
void audio_save(const struct board *b, const struct port *p, struct audio_saved *s);
int audio_setup(const struct board *b, const struct port *p, unsigned silicon);
int audio_restore(const struct board *b, const struct port *p, const struct audio_saved *s);

/* A playback that nobody ended: AmigaOS restarted alone, the DMA did not. Stops its channel, then the audio. Only for a
 * caller who knows that no program of this session plays. 1 if it stopped one, 0 if there was none, -1 if it goes on. */
int audio_recover(const struct board *b, const struct port *p);
/* HDMITest's public port while it plays: what it plays was not left behind. */
#define AUDIO_TEST_PORT "HDMITest"

/* Fast RAM the DMA reaches at its 68k address, on 64 bytes. Free it with FreeMem(). */
APTR dma_alloc(const struct board *b, ULONG size);
APTR dma_alloc_in(ULONG first, ULONG last, ULONG size); /* from `first` up to `last` */
/* Takes an idle channel by giving it its first control block. Its number, or -1. */
int dma_take(const struct board *b, ULONG block);
void dma_start(ULONG channel);
/* 0 if the channel did not stop: its memory must then stay allocated. */
int dma_stop(ULONG channel);
/* Leaves no interrupt flag up: after dma_stop(), before the server is removed. */
void dma_clear(ULONG channel);
ULONG dma_irq_server(register struct dma_irq *q __asm("a1"));
#endif
