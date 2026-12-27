/* SPDX-License-Identifier: MPL-2.0
 * HDMITest: three seconds of tone on HDMI0 (left, right, both) by DMA. One buffer without interrupts, or with
 * IRQ a ring of short segments refilled at each DMA interrupt, as a driver does it.
 * It saves the registers it changes and puts them back. Ctrl-C stops it.
 */
#include <dos/dos.h>
#include <dos/rdargs.h>
#include <devices/timer.h>
#include <exec/interrupts.h>
#include <exec/memory.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <proto/gic400.h>
#include <stdio.h>
#include <string.h>
#include "audio.h"
#include "dma40.h"
#include "iec958.h"
#include "tone.h"

const char VersionTag[] = "$VER: HDMITest 0.4 (26.12.2026)";

#define TONE_BYTES (TONE_FRAMES * 8u)
#define SILENCE_BYTES (IEC958_FRAMES * 8u)
#define DATA_OFFSET 64u /* after the two control blocks, on a cache line */
#define PLAN_BYTES (DATA_OFFSET + TONE_BYTES + SILENCE_BYTES)

/* The ring: 64 ms, an interrupt every 16 ms */
#define SEGMENTS 4u
#define SEGMENT_FRAMES (4u * IEC958_FRAMES)
#define SEGMENT_BYTES (SEGMENT_FRAMES * 8u)
#define RING_OFFSET (SEGMENTS * DMA40_BLOCK_BYTES)
#define TONE_SEGMENTS ((TONE_FRAMES + SEGMENT_FRAMES - 1u) / SEGMENT_FRAMES)

struct Library *GIC400_Base;
static struct MsgPort mark; /* tells the driver that this playback has an owner */

/* The tone from frame `first`, then silence. */
static void fill(ULONG *out, unsigned first, unsigned frames)
{
    unsigned i;
    for (i = first; i < first + frames; ++i) {
        unsigned frame = i % IEC958_FRAMES;
        *out++ = le32(iec958(i < TONE_FRAMES ? tone_sample(i, 0) : 0, frame, 0));
        *out++ = le32(iec958(i < TONE_FRAMES ? tone_sample(i, 1) : 0, frame, 1));
    }
}

/* Follows the DMA until it reaches the silence. The time taken says who paced it: 3 s if the FIFO did. */
static int play(const struct port *p, ULONG channel, ULONG tone)
{
    ULONG start = audio_now(), elapsed, source, cs, ctl, errors = 0, moved = 0;
    int result = RETURN_FAIL;
    dma_start(channel);
    for (;;) {
        Delay(1);
        elapsed = audio_now() - start;
        cs = reg_read(channel + DMA40_CS);
        source = reg_read(channel + DMA40_SRC);
        ctl = reg_read(p->mai + MAI_CTL);
        errors |= ctl & (MAI_ERRORE | MAI_ERRORF);
        if (cs & DMA40_CS_ERROR) { puts("DMA error."); break; }
        if (source >= tone + TONE_BYTES) { result = RETURN_OK; break; }
        if (source > tone) moved = source - tone;
        if (elapsed > 500000 && moved < 4096) { puts("The DMA does not move: wrong DMA request?"); break; }
        if (elapsed > 5000000) { puts("Too slow: stopped after 5 seconds."); break; }
        if (CheckSignal(SIGBREAKF_CTRL_C)) { puts("Stopped."); result = RETURN_WARN; break; }
    }
    printf("DMA: %u bytes in %u ms (3000 ms expected for %u)\n",
           result == RETURN_OK ? TONE_BYTES : moved, elapsed / 1000, TONE_BYTES);
    printf("     cs %08x  cb %08x  source %08x  debug %08x\n", cs, reg_read(channel + DMA40_CB), source,
           reg_read(channel + DMA40_DEBUG));
    printf("FIFO: ctl %08x%s%s\n", ctl, errors & MAI_ERRORE ? "  ran empty" : "",
           errors & MAI_ERRORF ? "  overflowed" : "");
    if (result == RETURN_OK && (elapsed < 2900000 || elapsed > 3200000)) {
        puts("Wrong speed.");
        result = RETURN_ERROR;
    }
    return result;
}

/* Plays the ring. The interrupts count the segments sent; the task keeps the others filled. */
static int play_ring(const struct port *p, ULONG channel, ULONG *data, struct dma_irq *q, struct timerequest *watch)
{
    ULONG written = SEGMENTS, seen = 0, start, elapsed, late = 0, work = 0, signals, length, errors = 0, t;
    ULONG watch_mask = 1ul << watch->tr_node.io_Message.mn_ReplyPort->mp_SigBit;
    int result = RETURN_OK;
    watch->tr_node.io_Command = TR_ADDREQUEST;
    watch->tr_time.tv_secs = 0;
    watch->tr_time.tv_micro = 250000;
    SendIO((struct IORequest *)watch);
    start = audio_now();
    dma_start(channel);
    while (q->count < TONE_SEGMENTS) {
        signals = Wait(q->mask | watch_mask | SIGBREAKF_CTRL_C);
        if (signals & SIGBREAKF_CTRL_C) { puts("Stopped."); result = RETURN_WARN; break; }
        if (q->error) { printf("DMA error, cs %08x.\n", q->error); result = RETURN_FAIL; break; }
        if (signals & watch_mask) {
            WaitIO((struct IORequest *)watch);
            if (q->count == seen) { puts("No interrupt for 250 ms."); result = RETURN_FAIL; }
            seen = q->count;
            watch->tr_time.tv_secs = 0;
            watch->tr_time.tv_micro = 250000;
            SendIO((struct IORequest *)watch);
            if (result) break;
        }
        if (signals & q->mask) {
            t = audio_now() - q->stamp;
            if (t > late) late = t;
        }
        errors |= reg_read(p->mai + MAI_CTL) & (MAI_ERRORE | MAI_ERRORF);
        if (q->count >= written) { puts("The DMA overtook the refill."); result = RETURN_ERROR; break; }
        while (written - q->count < SEGMENTS) {
            ULONG *segment = data + written % SEGMENTS * (SEGMENT_BYTES / 4);
            t = audio_now();
            fill(segment, written * SEGMENT_FRAMES, SEGMENT_FRAMES);
            length = SEGMENT_BYTES;
            CachePreDMA(segment, &length, DMA_ReadFromRAM);
            t = audio_now() - t;
            if (t > work) work = t;
            ++written;
        }
    }
    elapsed = audio_now() - start;
    AbortIO((struct IORequest *)watch);
    WaitIO((struct IORequest *)watch);
    printf("Ring: %u segments of %u bytes in %u ms (%u ms expected)\n", q->count, SEGMENT_BYTES, elapsed / 1000,
           TONE_SEGMENTS * SEGMENT_FRAMES / 48);
    printf("Interrupts: %u, missed %u, server calls %u, %u to %u us apart (16000 expected)\n", q->count - q->missed,
           q->missed, q->calls, q->count > 1 ? q->shortest : 0, q->longest);
    printf("Task: woken %u us after the interrupt at worst, a segment made in %u us at worst\n", late, work);
    printf("FIFO: ctl %08x%s%s\n", reg_read(p->mai + MAI_CTL), errors & MAI_ERRORE ? "  ran empty" : "",
           errors & MAI_ERRORF ? "  overflowed" : "");
    return result;
}

int main(void)
{
    LONG args[2] = {0, 0};
    struct dma_irq q;
    struct Interrupt server;
    struct MsgPort *port = NULL;
    struct timerequest *watch = NULL;
    ULONG irq_id = 0;
    BYTE signal = -1;
    int timer_open = 0, added = 0;
    struct RDArgs *rd = ReadArgs((CONST_STRPTR)"IRQ/S,TREEDREQ/S", args, NULL);
    struct board b;
    struct audio_saved s;
    const struct port *p = &b.ports[0];
    const char *missing;
    ULONG channel, *plan, plan_address, length = PLAN_BYTES, physical, tone;
    unsigned silicon, dreq;
    int n, stopped, result;

    if (!rd) {
        PrintFault(IoErr(), (CONST_STRPTR)"HDMITest");
        return RETURN_ERROR;
    }
    FreeArgs(rd);
    missing = board_find(&b);
    if (missing) {
        printf("HDMITest: not found: %s.\n", missing);
        return RETURN_FAIL;
    }
    silicon = reg_read(b.hvs) & 0xff;
    dreq = args[1] ? p->tree_dreq : hdmi_dreq(silicon, 0);
    missing = audio_refusal(&b, p, silicon);
    if (missing) {
        printf("HDMITest: %s. Nothing was changed.\n", missing);
        return RETURN_FAIL;
    }
    result = RETURN_FAIL;
    if (args[0]) {
        GIC400_Base = OpenLibrary((CONST_STRPTR)"gic400.library", 1);
        port = CreateMsgPort();
        watch = port ? (struct timerequest *)CreateIORequest(port, sizeof *watch) : NULL;
        timer_open = watch && !OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_VBLANK, (struct IORequest *)watch, 0);
        signal = AllocSignal(-1);
        if (!GIC400_Base || !timer_open || signal < 0) {
            puts("HDMITest: gic400.library or timer.device is missing. Nothing was changed.");
            goto done;
        }
    }
    plan = dma_alloc(&b, PLAN_BYTES);
    if (!plan) {
        puts("HDMITest: no memory the DMA can reach. Nothing was changed.");
        goto done;
    }
    plan_address = (ULONG)plan;
    tone = plan_address + DATA_OFFSET;
    if (args[0]) {
        fill(plan + RING_OFFSET / 4, 0, SEGMENTS * SEGMENT_FRAMES);
        dma40_ring(plan, plan_address, plan_address + RING_OFFSET, SEGMENT_BYTES, SEGMENTS, p->fifo_hi, p->fifo_lo,
                   dreq);
    } else {
        fill(plan + DATA_OFFSET / 4, 0, TONE_FRAMES + IEC958_FRAMES);
        dma40_block(plan, tone, TONE_BYTES, plan_address + DMA40_BLOCK_BYTES, p->fifo_hi, p->fifo_lo, dreq, 0);
        /* the silence repeats until the channel is stopped */
        dma40_block(plan + DMA40_BLOCK_WORDS, tone + TONE_BYTES, SILENCE_BYTES, plan_address + DMA40_BLOCK_BYTES,
                    p->fifo_hi, p->fifo_lo, dreq, 0);
    }
    physical = (ULONG)CachePreDMA(plan, &length, DMA_ReadFromRAM);
    if (physical != plan_address || length != PLAN_BYTES) {
        printf("HDMITest: buffer %08x is at %08x for the DMA, %u bytes. Nothing was changed.\n", plan_address,
               physical, length);
        CachePostDMA(plan, &length, DMA_ReadFromRAM);
        FreeMem(plan, PLAN_BYTES);
        goto done;
    }
    mark.mp_Node.ln_Type = NT_MSGPORT;
    mark.mp_Node.ln_Name = (char *)AUDIO_TEST_PORT;
    mark.mp_Flags = PA_IGNORE;
    AddPort(&mark);
    n = dma_take(&b, plan_address);
    if (n < 0) {
        puts("HDMITest: no free DMA channel. Nothing was changed.");
        CachePostDMA(plan, &length, DMA_ReadFromRAM);
        FreeMem(plan, PLAN_BYTES);
        goto done;
    }
    channel = b.dma + DMA40_CHANNEL(n);
    printf("HDMI0, TMDS %u Hz, DMA channel %d, request %u, buffer %08x\n", audio_tmds(p), n, dreq, plan_address);
    fflush(stdout);

    audio_save(&b, p, &s);
    if (args[0]) {
        memset(&q, 0, sizeof q);
        q.channel = channel;
        q.timer = b.timer;
        q.blocks = plan_address;
        q.segments = SEGMENTS;
        q.task = FindTask(NULL);
        q.mask = 1ul << signal;
        q.shortest = 0xffffffff;
        memset(&server, 0, sizeof server);
        server.is_Node.ln_Type = NT_INTERRUPT;
        server.is_Node.ln_Name = (char *)"HDMITest";
        server.is_Data = &q;
        server.is_Code = (void (*)())dma_irq_server;
        irq_id = b.dma_irq[n - DMA40_FIRST];
        added = irq_id && AddIntServerEx(irq_id, 0, FALSE, &server) == 0;
    }
    if (args[0] && !added) puts("gic400.library refused the interrupt server.");
    else if (audio_setup(&b, p, silicon)) {
        result = args[0] ? play_ring(p, channel, plan + RING_OFFSET / 4, &q, watch) : play(p, channel, tone);
    } else puts("The audio infoframe did not start.");
    q.stopping = 1;
    stopped = dma_stop(channel);
    if (added) {
        dma_clear(channel);
        RemIntServerEx(irq_id, &server);
    }
    if (audio_restore(&b, p, &s)) puts("Registers restored.");
    else {
        puts("The registers could not all be restored: reboot before another test.");
        result = RETURN_FAIL;
    }
    if (stopped) {
        length = PLAN_BYTES;
        CachePostDMA(plan, &length, DMA_ReadFromRAM);
        FreeMem(plan, PLAN_BYTES);
    } else {
        puts("The DMA channel did not stop: its buffer stays allocated. Reboot before another test.");
        result = RETURN_FAIL;
    }
done:
    if (mark.mp_Node.ln_Name) RemPort(&mark);
    if (signal >= 0) FreeSignal(signal);
    if (timer_open) CloseDevice((struct IORequest *)watch);
    if (watch) DeleteIORequest((struct IORequest *)watch);
    if (port) DeleteMsgPort(port);
    if (GIC400_Base) CloseLibrary(GIC400_Base);
    return result;
}
