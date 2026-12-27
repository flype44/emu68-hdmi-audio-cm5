/* SPDX-License-Identifier: MPL-2.0
 * emu68hdmi5.audio: AHI subdriver for the HDMI output of the BCM2712 (Raspberry Pi 5, CM5) under Emu68.
 *
 * AHI mixes (AHISF_MIXING | AHISF_TIMING) for each program, the driver adds up to four of them. The first
 * AHIsub_Start() creates a process that owns the hardware: the DMA goes round a ring of segments and interrupts after
 * each one, the process refills it. It plays silence for a while after the last AHIsub_Stop(), so that programs that
 * stop and start do not make the display lose the sound.
 */
#include <devices/ahi.h>
#include <devices/timer.h>
#include <dos/dostags.h>
#include <exec/execbase.h>
#include <exec/interrupts.h>
#include <exec/memory.h>
#include <exec/resident.h>
#include <exec/semaphores.h>
#include <libraries/ahi_sub.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <proto/gic400.h>
#include <proto/utility.h>
#include <string.h>
#include "../src/audio.h"
#include "../src/dma40.h"
#include "pcm.h"
#include "ring.h"
#include "status.h"

#define NAME "emu68hdmi5.audio"
#define VERSION 4 /* the AHI version whose features are used: PreTimer and PostTimer */
#define REVISION 6
#define IDENT NAME " 4.6 (27.12.2026)"

struct ExecBase *SysBase;
struct DosLibrary *DOSBase;
struct Library *UtilityBase, *GIC400_Base;

static const char name[] = NAME;
static const char ident[] = IDENT "\r\n";
const char VersionTag[] = "$VER: " IDENT;

struct DriverBase {
    struct Library lib;
    BPTR segments;
};

#define CLIENTS_MAX 4u
#define SEGMENT_BYTES (RING_FRAMES * 8u)
#define SEGMENT_US 16000u
#define RING_DATA ((RING_SEGMENTS * DMA40_BLOCK_BYTES + 63u) & ~63u)
#define RING_BYTES (RING_DATA + RING_SEGMENTS * SEGMENT_BYTES)
#define LINGER_SEGMENTS 313u /* 5 s of silence after the last program */
#define START_SEGMENTS 63u   /* 1 s: hdmi5_status.fill_start_us */
#define WATCH_US 250000
#define PRIORITY 11 /* above the RAM: handler and the file systems (10), which can keep the CPU for longer than 48 ms */

/* One per AHIsub_AllocAudio(). The flags change under Forbid(). */
struct client {
    struct AHIAudioCtrlDrv *ctrl;
    ULONG low;                 /* a low latency mode */
    volatile ULONG active;     /* between AHIsub_Start() and AHIsub_Stop() */
    volatile ULONG busy;       /* the process is in its hooks or its buffer */
    ULONG fresh;               /* not mixed yet */
    ULONG failed;              /* its hooks answered nonsense: silent until the next AHIsub_Start() */
    struct Task *waiter;       /* in AHIsub_Stop(), on SIGF_SINGLE */
    ULONG *mix;
    ULONG skip;                /* AHI asked to spare the CPU */
    volatile ULONG volume;     /* AHIC_OutputVolume of this program */
    struct pcm pcm;
};

/* The hardware and its process. */
static struct {
    struct Task *process;      /* set by the process itself */
    struct Task *waiter;       /* in AHIsub_Start(), on SIGF_SINGLE */
    volatile ULONG running;    /* from before the process is created until its last instruction of ours */
    volatile ULONG ready;
    volatile ULONG closing;    /* no program can join any more */
    ULONG again;               /* a fault while programs play: perform() is to run once more */
    ULONG retried;             /* it did: only once */
    ULONG first_interrupt;     /* irq.count when the counters were cleared */
    ULONG settle;              /* segments left of the second after a program started */
    struct Interrupt server;
    struct dma_irq irq;
    struct audio_saved saved;
    volatile ULONG owned;      /* what reboot_prepare() has to undo: OWNS_* */
} hw;
enum { OWNS_NOTHING, OWNS_CHANNEL, OWNS_AUDIO /* and the channel */ };

static struct SignalSemaphore gate; /* one AHIsub_AllocAudio(), Start(), Stop() or FreeAudio() at a time */
static struct client *clients[CLIENTS_MAX];
static struct board board;
static ULONG board_ok;
static volatile ULONG master = PCM_UNITY;
static struct hdmi5_status status = {.size = sizeof status};
static int32_t sum[RING_FRAMES * 2];
APTR old_reboot;                 /* ColdReboot()'s vector before ours, NULL: not replaced. entry.S goes on to it */
static volatile ULONG rebooting; /* ColdReboot() was called: nothing starts any more */

extern ULONG call_timer(APTR function, struct AHIAudioCtrlDrv *ctrl);

/* ---- ColdReboot() ----
 * It restarts the 68k alone: the DMA would go on reading, for ever, memory that the next session gives to others.
 * Ctrl-Amiga-Amiga resets the whole Pi and needs nothing. */

#define LVO_COLDREBOOT (-726)
extern ULONG reboot_entry();

/* Called by reboot_entry in the context of whoever reboots: no Wait(), no memory, no DOS. */
void reboot_prepare(void)
{
    Disable(); /* the interrupt server would start the channel again */
    rebooting = 1;
    if (hw.owned) {
        dma_stop(hw.irq.channel);
        dma_clear(hw.irq.channel);
        if (hw.owned == OWNS_AUDIO) audio_restore(&board, &board.ports[0], &hw.saved);
    }
    Enable();
}

/* Under Forbid(). */
static void reboot_hook(void)
{
    if (!old_reboot) old_reboot = SetFunction((struct Library *)SysBase, LVO_COLDREBOOT, reboot_entry);
}

/* Under Forbid(). 0 if this code must stay: somebody replaced the vector after us, or a reboot is going through it. */
static int reboot_unhook(void)
{
    if (!old_reboot) return 1;
    if (rebooting || *(APTR *)((char *)SysBase + LVO_COLDREBOOT + 2) != (APTR)reboot_entry) return 0;
    SetFunction((struct Library *)SysBase, LVO_COLDREBOOT, (ULONG (*)())old_reboot);
    old_reboot = NULL;
    return 1;
}

/* ---- The playing process ---- */

/* AHI's next block: the player, then the mixer. Under Forbid(), as AHIsub_Disable() promises to keep them out. */
static int next_block(void *context, struct pcm *pcm)
{
    struct client *p = context;
    struct AHIAudioCtrlDrv *c = p->ctrl;
    ULONG frame_bytes = pcm->hifi ? 8 : 4;
    int ok = 0;
    Forbid();
    if (p->active) {
        CallHookPkt(c->ahiac_PlayerFunc, c, NULL);
        if (c->ahiac_BuffType != (pcm->hifi ? AHIST_S32S : AHIST_S16S) || !c->ahiac_BuffSamples ||
            c->ahiac_BuffSamples > c->ahiac_BuffSize / frame_bytes) {
            status.fault = HDMI5_MIXER;
            p->failed = 1;
        } else {
            if (p->skip) memset(p->mix, 0, c->ahiac_BuffSamples * frame_bytes);
            else CallHookPkt(c->ahiac_MixerFunc, c, p->mix);
            pcm->samples = p->mix;
            pcm->left = c->ahiac_BuffSamples;
            ok = 1;
        }
    }
    Permit();
    return ok;
}

/* Adds one program. AHI measures its CPU load between ahiac_PreTimer and ahiac_PostTimer, against the time between
 * two calls: when several segments are made in a row only the first one is `timed`, or AHI would see an overload. */
static void mix_client(struct client *p, int timed)
{
    struct AHIAudioCtrlDrv *c = p->ctrl;
    p->skip = timed && c->ahiac_PreTimer && (call_timer((APTR)c->ahiac_PreTimer, c) & 0xffff);
    if (p->skip) ++status.skipped;
    p->pcm.target = (ULONG)pcm_scale((LONG)p->volume, master);
    pcm_mix(&p->pcm, sum, RING_FRAMES, next_block, p);
    if (timed && c->ahiac_PostTimer) call_timer((APTR)c->ahiac_PostTimer, c);
}

static void fill_segment(ULONG *segment, int timed)
{
    ULONG length = SEGMENT_BYTES, start = audio_now(), time;
    unsigned i;
    memset(sum, 0, sizeof sum);
    for (i = 0; i < CLIENTS_MAX; ++i) {
        struct client *p;
        Forbid();
        p = clients[i];
        if (p && p->active && !p->failed) p->busy = 1;
        else p = NULL;
        Permit();
        if (!p) continue;
        mix_client(p, timed);
        Forbid();
        p->fresh = p->busy = 0;
        if (p->waiter) Signal(p->waiter, SIGF_SINGLE);
        Permit();
    }
    pcm_pack(sum, (uint32_t *)segment, RING_FRAMES);
    CachePreDMA(segment, &length, DMA_ReadFromRAM);
    time = audio_now() - start;
    if (hw.settle) {
        --hw.settle;
        if (time > status.fill_start_us) status.fill_start_us = time;
    } else if (time > status.fill_us) status.fill_us = time;
    if (time > SEGMENT_US / 2) ++status.fill_slow;
    status.fill_total_us += time;
    ++status.refills;
}

/* Counts the programs that play, and says how far ahead to write. */
static unsigned look_ahead(void)
{
    unsigned i, playing = 0, fresh = 0, low = 0;
    Forbid();
    for (i = 0; i < CLIENTS_MAX; ++i) {
        const struct client *p = clients[i];
        if (!p || !p->active || p->failed) continue;
        ++playing;
        fresh |= p->fresh;
        low |= p->low;
    }
    Permit();
    status.active = playing;
    return status.ahead = ring_ahead(playing, fresh, low);
}

static void watch_again(struct timerequest *watch)
{
    watch->tr_node.io_Command = TR_ADDREQUEST;
    watch->tr_time.tv_secs = 0;
    watch->tr_time.tv_micro = WATCH_US;
    SendIO((struct IORequest *)watch);
}

/* Until no program has played for a while, or a fault. `written` segments are ready. */
static void play(const struct port *port, ULONG *data, struct timerequest *watch, ULONG written)
{
    ULONG watch_mask = 1ul << watch->tr_node.io_Message.mn_ReplyPort->mp_SigBit;
    ULONG seen = 0, signals, time, last_used = 0;
    for (;;) {
        int timed = 1;
        if (hw.irq.error) {
            status.fault = HDMI5_DMA_ERROR;
            status.detail = hw.irq.error;
            return;
        }
        while (ring_free(written, hw.irq.count, look_ahead())) {
            if (ring_late(written, hw.irq.count)) {
                ++status.late;
                written = ring_resume(hw.irq.count);
            }
            fill_segment(data + written % RING_SEGMENTS * (SEGMENT_BYTES / 4), timed);
            timed = 0;
            ++written;
        }
        if (status.active) last_used = hw.irq.count;
        else if (hw.irq.count - last_used > LINGER_SEGMENTS) {
            Forbid();
            look_ahead();
            if (!status.active) hw.closing = 1;
            Permit();
            if (hw.closing) return;
        }

        /* SIGBREAKF_CTRL_D: a program has just started */
        signals = Wait(hw.irq.mask | watch_mask | SIGBREAKF_CTRL_D);
        if (signals & hw.irq.mask) {
            time = audio_now() - hw.irq.stamp;
            if (time > status.wake_us) status.wake_us = time;
        }
        status.interrupts = hw.irq.count - hw.first_interrupt;
        status.missed = hw.irq.missed;
        status.irq_gap_us = hw.irq.longest;
        if (signals & watch_mask) {
            WaitIO((struct IORequest *)watch);
            watch_again(watch);
            if (hw.irq.count == seen) {
                status.fault = HDMI5_LOST_INTERRUPT;
                status.detail = reg_read(hw.irq.channel + DMA40_CS);
                return;
            }
            seen = hw.irq.count;
            status.fifo |= reg_read(port->mai + MAI_CTL) & (MAI_ERRORE | MAI_ERRORF);
        }
    }
}

/* After play(). A fault is not the programs' doing, and AHI has no way to tell them: they would wait for ever. The
 * hardware is started again for them, once. Otherwise nobody can join any more. */
static void after_play(void)
{
    Forbid();
    if (!hw.closing) {
        look_ahead();
        if (status.active && !hw.retried && !rebooting) hw.again = hw.retried = 1;
        else hw.closing = 1;
    }
    Permit();
}

/* Sets everything up, plays, puts everything back. */
static void perform(void)
{
    const struct port *port = &board.ports[0];
    ULONG length = RING_BYTES;
    unsigned silicon = reg_read(board.hvs) & 0xff, i;
    struct MsgPort *reply = CreateMsgPort();
    struct timerequest *watch = reply ? (struct timerequest *)CreateIORequest(reply, sizeof *watch) : NULL;
    BYTE signal = AllocSignal(-1);
    ULONG *ring = NULL, *data, irq = 0;
    int timer = 0, added = 0, channel = -1, stopped = 1, tested, started = 0;

    status.fault = HDMI5_TIMER;
    if (!watch || signal < 0) goto done;
    timer = !OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_VBLANK, (struct IORequest *)watch, 0);
    if (!timer) goto done;

    /* The hardware is ours alone in this session, but for HDMITest: what plays now was left by the previous one. */
    Forbid();
    tested = FindPort((CONST_STRPTR)AUDIO_TEST_PORT) != NULL;
    Permit();
    if (!tested) {
        int found = audio_recover(&board, port);
        status.fault = HDMI5_STUCK;
        if (found < 0) goto done;
        status.recovered = found;
    }

    status.fault = HDMI5_REFUSED;
    if (audio_refusal(&board, port, silicon)) goto done;

    status.fault = HDMI5_MEMORY;
    ring = dma_alloc(&board, RING_BYTES);
    if (!ring) goto done;
    data = ring + RING_DATA / 4;
    for (i = 0; i < RING_SEGMENTS; ++i) pcm_silence((uint32_t *)data + i * RING_FRAMES * 2, RING_FRAMES);
    dma40_ring(ring, (ULONG)ring, (ULONG)data, SEGMENT_BYTES, RING_SEGMENTS, port->fifo_hi, port->fifo_lo,
               hdmi_dreq(silicon, 0));
    if (CachePreDMA(ring, &length, DMA_ReadFromRAM) != (APTR)ring || length != RING_BYTES) goto done;

    /* The first run of the mixer, which Emu68 has to translate, is slow: before the DMA starts. */
    for (i = 0; i < RING_AHEAD_LOW; ++i) fill_segment(data + i * (SEGMENT_BYTES / 4), i == 0);

    status.fault = HDMI5_CHANNEL;
    channel = dma_take(&board, (ULONG)ring);
    if (channel < 0) goto done;

    status.fault = HDMI5_INTERRUPT;
    hw.irq.channel = board.dma + DMA40_CHANNEL(channel);
    Disable(); /* reboot_prepare() undoes what is owned: nothing may be done after it */
    if (!rebooting) hw.owned = OWNS_CHANNEL;
    Enable();
    if (!hw.owned) goto done;
    hw.irq.timer = board.timer;
    hw.irq.blocks = (ULONG)ring;
    hw.irq.segments = RING_SEGMENTS;
    hw.irq.task = FindTask(NULL);
    hw.irq.mask = 1ul << signal;
    hw.server.is_Node.ln_Type = NT_INTERRUPT;
    hw.server.is_Node.ln_Name = (char *)name;
    hw.server.is_Data = &hw.irq;
    hw.server.is_Code = (void (*)())dma_irq_server;
    irq = board.dma_irq[channel - DMA40_FIRST];
    added = irq && AddIntServerEx(irq, 0, FALSE, &hw.server) == 0;
    if (!added) goto done;

    status.fault = HDMI5_SETUP;
    audio_save(&board, port, &hw.saved);
    hw.owned = OWNS_AUDIO;
    if (!rebooting && audio_setup(&board, port, silicon)) {
        Disable();
        if (!rebooting) {
            dma_start(hw.irq.channel);
            started = 1;
        }
        Enable();
    }
    if (started) { /* else the registers are put back at once, for the next session if this one reboots */
        status.fault = HDMI5_OK;
        watch_again(watch);
        Forbid();
        status.playing = 1;
        ++status.starts;
        hw.ready = 1;
        if (hw.waiter) Signal(hw.waiter, SIGF_SINGLE);
        Permit();
        play(port, data, watch, RING_AHEAD_LOW);
        after_play();
        AbortIO((struct IORequest *)watch);
        WaitIO((struct IORequest *)watch);
        status.playing = 0;
    }
    hw.irq.stopping = 1;
    stopped = dma_stop(hw.irq.channel);
    channel = -1;
    dma_clear(hw.irq.channel);
    if (!audio_restore(&board, port, &hw.saved)) ++status.not_restored;

done:
    if (channel >= 0) stopped = dma_stop(board.dma + DMA40_CHANNEL(channel)); /* taken, never started */
    hw.owned = OWNS_NOTHING;
    if (!started || !stopped) hw.closing = 1;
    if (added) RemIntServerEx(irq, &hw.server);
    if (!stopped) status.fault = HDMI5_STUCK; /* the DMA may still read the ring: it is lost */
    else if (ring) {
        length = RING_BYTES;
        CachePostDMA(ring, &length, DMA_ReadFromRAM);
        FreeMem(ring, RING_BYTES);
    }
    if (timer) CloseDevice((struct IORequest *)watch);
    if (watch) DeleteIORequest((struct IORequest *)watch);
    if (reply) DeleteMsgPort(reply);
    if (signal >= 0) FreeSignal(signal);
}

static void process_entry(void)
{
    hw.process = FindTask(NULL);
    perform();
    if (hw.again && status.fault != HDMI5_STUCK) {
        Forbid();
        memset(&hw.irq, 0, sizeof hw.irq);
        hw.first_interrupt = 0;
        hw.settle = START_SEGMENTS;
        status.restarted = 1;
        Permit();
        perform();
    }
    /* Nothing of ours may run once the waiter does: this Forbid() ends with the process, in dos.library. */
    Forbid();
    hw.running = 0;
    if (hw.waiter) Signal(hw.waiter, SIGF_SINGLE);
}

/* ---- AHI's calls ---- */

/* The audio ID: bits 0 to 4 are the mode, 10 to 13 hexadecimal. 12 and 13 are the low latency ones. */
static int mode_low(struct TagItem *tags)
{
    return tags && (GetTagData(AHIDB_AudioID, 0, tags) & 0x1f) >= 0x12;
}

ULONG driver_alloc(struct TagItem *tags, struct AHIAudioCtrlDrv *ctrl)
{
    struct client *p;
    unsigned i;
    if (!(ctrl->ahiac_Flags & AHIACF_STEREO) || (ctrl->ahiac_Flags & (AHIACF_MULTICHANNEL | AHIACF_RECORD)))
        return AHISF_ERROR;
    p = AllocVec(sizeof *p, MEMF_PUBLIC | MEMF_CLEAR);
    if (!p) return AHISF_ERROR;
    p->ctrl = ctrl;
    p->low = mode_low(tags);
    p->volume = PCM_UNITY;
    ObtainSemaphore(&gate);
    if (!board_ok && !board_find(&board)) board_ok = 1;
    if (board_ok && !GIC400_Base) GIC400_Base = OpenLibrary((CONST_STRPTR)"gic400.library", 1);
    if (!GIC400_Base) status.fault = HDMI5_BOARD;
    for (i = 0; i < CLIENTS_MAX && clients[i]; ++i) ;
    if (GIC400_Base && i < CLIENTS_MAX) {
        Forbid();
        clients[i] = p;
        ++status.clients;
        Permit();
        ctrl->ahiac_DriverData = p;
        ctrl->ahiac_MixFreq = AUDIO_RATE;
        p = NULL;
    }
    ReleaseSemaphore(&gate);
    if (p) {
        FreeVec(p);
        return AHISF_ERROR;
    }
    return AHISF_MIXING | AHISF_TIMING | AHISF_KNOWSTEREO | AHISF_KNOWHIFI;
}

/* gcc 6.5.0b can test the wrong byte of a flag word passed on the stack, unless it is volatile. */
void driver_stop(volatile ULONG flags, struct AHIAudioCtrlDrv *ctrl)
{
    struct client *p = ctrl->ahiac_DriverData;
    if (!p || !(flags & AHISF_PLAY)) return;
    ObtainSemaphore(&gate);
    Forbid();
    p->active = 0;
    SetSignal(0, SIGF_SINGLE);
    p->waiter = FindTask(NULL);
    while (p->busy) Wait(SIGF_SINGLE);
    p->waiter = NULL;
    Permit();
    FreeVec(p->mix);
    p->mix = NULL;
    ReleaseSemaphore(&gate);
}

/* Under Forbid(): the counters start again with the first program. */
static void clear_status(void)
{
    ULONG allocated = status.clients, starts = status.starts;
    memset(&status, 0, sizeof status);
    status.size = sizeof status;
    status.segments = RING_SEGMENTS;
    status.segment_frames = RING_FRAMES;
    status.clients = allocated;
    status.starts = starts;
    status.playing = hw.running;
}

/* Creates the process and waits until it plays. Under Forbid(), which its waits break. 0 if it could not. */
static int start_hardware(void)
{
    if (rebooting) return 0;
    reboot_hook();
    memset(&hw, 0, sizeof hw);
    hw.waiter = FindTask(NULL);
    hw.settle = START_SEGMENTS;
    SetSignal(0, SIGF_SINGLE);
    hw.running = 1;
    if (!CreateNewProcTags(NP_Entry, (ULONG)process_entry, NP_Name, (ULONG)name, NP_Priority, PRIORITY,
                           NP_StackSize, 32768, NP_CopyVars, FALSE, NP_WindowPtr, -1,
                           NP_CurrentDir, 0, NP_HomeDir, 0, TAG_DONE)) {
        status.fault = HDMI5_PROCESS;
        hw.running = 0;
    }
    while (hw.running && !hw.ready) Wait(SIGF_SINGLE);
    hw.waiter = NULL;
    return hw.ready;
}

ULONG driver_start(volatile ULONG flags, struct AHIAudioCtrlDrv *ctrl)
{
    struct client *p = ctrl->ahiac_DriverData;
    unsigned i, others = 0;
    int ok = 1;
    if (!p || (flags & AHISF_RECORD)) return AHIE_UNKNOWN;
    if (!(flags & AHISF_PLAY)) return AHIE_OK;
    driver_stop(AHISF_PLAY, ctrl); /* AHI may start twice */
    if ((ctrl->ahiac_BuffType != AHIST_S16S && ctrl->ahiac_BuffType != AHIST_S32S) || !ctrl->ahiac_BuffSize ||
        !ctrl->ahiac_PlayerFunc || !ctrl->ahiac_MixerFunc) return AHIE_UNKNOWN;
    ObtainSemaphore(&gate);
    p->mix = AllocVec(ctrl->ahiac_BuffSize, MEMF_PUBLIC | MEMF_CLEAR);
    if (!p->mix) {
        ReleaseSemaphore(&gate);
        return AHIE_NOMEM;
    }
    memset(&p->pcm, 0, sizeof p->pcm);
    p->pcm.hifi = ctrl->ahiac_BuffType == AHIST_S32S;
    p->pcm.volume = p->pcm.target = (ULONG)pcm_scale((LONG)p->volume, master);
    p->failed = 0;
    p->fresh = 1;

    Forbid();
    /* The process may be on its way out: let it go. */
    if (hw.closing && hw.running) {
        SetSignal(0, SIGF_SINGLE);
        hw.waiter = FindTask(NULL);
        while (hw.running) Wait(SIGF_SINGLE);
        hw.waiter = NULL;
    }
    for (i = 0; i < CLIENTS_MAX; ++i) others += clients[i] && clients[i]->active;
    if (!others || !hw.running) clear_status();
    p->active = 1;
    if (hw.running) {
        if (!others) {
            hw.first_interrupt = hw.irq.count;
            hw.irq.missed = hw.irq.longest = 0;
        }
        hw.settle = START_SEGMENTS;
        Signal(hw.process, SIGBREAKF_CTRL_D);
    } else ok = start_hardware();
    Permit();

    ReleaseSemaphore(&gate);
    if (!ok) driver_stop(AHISF_PLAY, ctrl);
    return ok ? AHIE_OK : AHIE_UNKNOWN;
}

void driver_free(struct AHIAudioCtrlDrv *ctrl)
{
    struct client *p = ctrl->ahiac_DriverData;
    unsigned i;
    if (!p) return;
    driver_stop(AHISF_PLAY, ctrl);
    ObtainSemaphore(&gate);
    ctrl->ahiac_DriverData = NULL;
    Forbid();
    for (i = 0; i < CLIENTS_MAX; ++i)
        if (clients[i] == p) clients[i] = NULL;
    --status.clients;
    Permit();
    ReleaseSemaphore(&gate);
    FreeVec(p);
}

LONG driver_attr(ULONG attribute, LONG argument, LONG fallback, struct TagItem *tags, struct AHIAudioCtrlDrv *ctrl)
{
    switch (attribute) {
    case AHIDB_Bits:
        return (ctrl && (ctrl->ahiac_Flags & AHIACF_HIFI)) || (tags && GetTagData(AHIDB_HiFi, 0, tags)) ? 24 : 16;
    case AHIDB_Frequencies: return 1;
    case AHIDB_Frequency:   return argument == 0 ? (LONG)AUDIO_RATE : fallback;
    case AHIDB_Index:       return 0;
    case AHIDB_Author:      return (LONG)"Philippe CARPENTIER";
    case AHIDB_Copyright:   return (LONG)"MPL-2.0";
    case AHIDB_Version:     return (LONG)ident;
    case AHIDB_Record:      return FALSE;
    /* AHI's preferences hide the modes that are not "realtime" from units 0 to 3. The normal modes are not:
     * they say so here only to be offered there. */
    case AHIDB_Realtime:    return TRUE;
    /* What is ahead of the DMA, one segment more for a program that joins, and the block being mixed. A low latency
     * program keeps the ring short for as long as it plays, whatever the others are. */
    case AHIDB_MaxPlaySamples:
        return (LONG)((mode_low(tags) ? RING_AHEAD_LOW + 1 : RING_AHEAD) * RING_FRAMES +
                      (ctrl ? ctrl->ahiac_MaxBuffSamples : 65535));
    case AHIDB_MinOutputVolume: return 0x41; /* -60 dB: the preferences show it in dB */
    case AHIDB_MaxOutputVolume: return PCM_UNITY;
    case AHIDB_Outputs:     return 1;
    case AHIDB_Output:      return (LONG)"HDMI0";
    case AHIDB_Inputs:      return 0;
    }
    return fallback;
}

/* With an audio control, the volume is that program's (AHI sets it from the unit's preferences). Without one, it is
 * the master volume. */
LONG driver_control(ULONG attribute, LONG argument, struct AHIAudioCtrlDrv *ctrl)
{
    struct client *p = ctrl ? ctrl->ahiac_DriverData : NULL;
    volatile ULONG *volume = p ? &p->volume : &master;
    switch (attribute) {
    case AHIC_OutputVolume:
        if (ctrl && !p) return FALSE;
        *volume = argument < 0 ? 0 : argument > (LONG)PCM_UNITY ? PCM_UNITY : (ULONG)argument;
        return TRUE;
    case AHIC_OutputVolume_Query: return (LONG)*volume;
    case AHIC_Output:       return argument == 0;
    case AHIC_Output_Query: return 0;
    case HDMI5_STATUS:      return (LONG)&status;
    }
    return FALSE;
}

/* ---- The library ---- */

static void close_all(void)
{
    if (GIC400_Base) CloseLibrary(GIC400_Base);
    if (UtilityBase) CloseLibrary(UtilityBase);
    if (DOSBase) CloseLibrary((struct Library *)DOSBase);
}

static void free_base(struct DriverBase *base)
{
    FreeMem((char *)base - base->lib.lib_NegSize, base->lib.lib_NegSize + base->lib.lib_PosSize);
}

struct DriverBase *driver_init(struct DriverBase *base, BPTR segments, struct ExecBase *exec)
{
    SysBase = exec;
    DOSBase = (struct DosLibrary *)OpenLibrary((CONST_STRPTR)"dos.library", 37);
    UtilityBase = OpenLibrary((CONST_STRPTR)"utility.library", 37);
    if (!DOSBase || !UtilityBase) {
        close_all();
        free_base(base);
        return NULL;
    }
    InitSemaphore(&gate);
    base->segments = segments;
    base->lib.lib_Node.ln_Type = NT_LIBRARY;
    base->lib.lib_Node.ln_Name = (char *)name;
    base->lib.lib_Flags = LIBF_SUMUSED | LIBF_CHANGED;
    base->lib.lib_Version = VERSION;
    base->lib.lib_Revision = REVISION;
    base->lib.lib_IdString = (APTR)ident;
    return base;
}

struct DriverBase *driver_open(struct DriverBase *base)
{
    ++base->lib.lib_OpenCnt;
    base->lib.lib_Flags &= ~LIBF_DELEXP;
    return base;
}

BPTR driver_expunge(struct DriverBase *base)
{
    BPTR segments = base->segments;
    if (base->lib.lib_OpenCnt || status.clients || hw.running || !reboot_unhook()) {
        base->lib.lib_Flags |= LIBF_DELEXP;
        return 0;
    }
    Remove((struct Node *)base);
    close_all();
    free_base(base);
    return segments;
}

BPTR driver_close(struct DriverBase *base)
{
    if (base->lib.lib_OpenCnt) --base->lib.lib_OpenCnt;
    return !base->lib.lib_OpenCnt && (base->lib.lib_Flags & LIBF_DELEXP) ? driver_expunge(base) : 0;
}

extern void lvo_init(void), lvo_open(void), lvo_close(void), lvo_expunge(void), lvo_null(void), lvo_alloc(void),
    lvo_free(void), lvo_disable(void), lvo_enable(void), lvo_start(void), lvo_stop(void), lvo_unknown(void),
    lvo_attr(void), lvo_control(void);

static const APTR vectors[] = {
    lvo_open, lvo_close, lvo_expunge, lvo_null,
    lvo_alloc, lvo_free, lvo_disable, lvo_enable, lvo_start,
    lvo_null, /* Update: the player and the block size are read at every block */
    lvo_stop,
    lvo_unknown, lvo_unknown, lvo_unknown, lvo_unknown, /* SetVol, SetFreq, SetSound, SetEffect */
    lvo_unknown, lvo_unknown,                           /* LoadSound, UnloadSound */
    lvo_attr, lvo_control, (APTR)-1
};
static const APTR init_table[] = {(APTR)sizeof(struct DriverBase), (APTR)vectors, NULL, lvo_init};
extern char _etext;
const struct Resident resident = {
    RTC_MATCHWORD, (struct Resident *)&resident, &_etext, RTF_AUTOINIT, VERSION, NT_LIBRARY, 0,
    (char *)name, (char *)ident, (APTR)init_table
};
