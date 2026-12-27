/* SPDX-License-Identifier: MPL-2.0
 * Counters since the first program started to play, for tools: AHIsub_HardwareControl(HDMI5_STATUS, 0, NULL) returns their address
 * (valid while the driver is open).
 */
#ifndef STATUS_H
#define STATUS_H
#include <exec/types.h>

#define HDMI5_STATUS 0x9f510001ul

struct hdmi5_status {
    ULONG size;       /* of this structure */
    ULONG playing;    /* the hardware runs, with or without a program */
    ULONG fault;      /* why the last playback stopped or did not start: HDMI5_* */
    ULONG detail;     /* fault: a register's value */
    ULONG segments, segment_frames;
    ULONG interrupts, refills; /* interrupts: segments played, the missed ones included */
    ULONG late;       /* times the DMA caught up with the mixer: heard as a glitch */
    ULONG wake_us;    /* interrupt to task, the worst */
    ULONG fill_us;    /* one segment made, the worst but for fill_start_us; other tasks' time included */
    ULONG skipped;    /* segments AHI asked not to mix, to spare the CPU */
    ULONG fifo;       /* MAI_ERRORE | MAI_ERRORF seen */
    ULONG not_restored;
    /* 4.2 */
    ULONG clients, active; /* programs that allocated the driver, that play */
    ULONG ahead;           /* segments kept ready now */
    ULONG starts;          /* times the hardware was started since the driver was loaded */
    ULONG fill_start_us;   /* fill_us, in the second after a program started */
    ULONG fill_slow;       /* segments that took more than 8 ms, half of what they last */
    ULONG fill_total_us;   /* all of them (it wraps): divide by refills */
    /* 4.4 */
    ULONG recovered;       /* 1: a DMA channel left playing by a previous AmigaOS session was stopped at this start */
    /* 4.5 */
    ULONG missed;          /* segments that ended without an interrupt of their own: interrupts were held off */
    ULONG irq_gap_us;      /* between two interrupts, the longest: 16000 is right */
    ULONG restarted;       /* 1: the hardware was started again after a fault; `detail` is that fault's */
};

enum {
    HDMI5_OK, HDMI5_BOARD, HDMI5_REFUSED, HDMI5_MEMORY, HDMI5_TIMER, HDMI5_CHANNEL, HDMI5_INTERRUPT, HDMI5_SETUP,
    HDMI5_DMA_ERROR, HDMI5_LOST_INTERRUPT, HDMI5_MIXER, HDMI5_STUCK, HDMI5_PROCESS
};
#endif
