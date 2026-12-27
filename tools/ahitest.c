/* SPDX-License-Identifier: MPL-2.0
 * AHITest: plays the test tone through ahi.device (left, right, both) in a mode of emu68hdmi5.audio, and prints
 * the driver's counters. Ctrl-C stops it.
 */
#include <devices/ahi.h>
#include <dos/dos.h>
#include <dos/rdargs.h>
#include <exec/memory.h>
#include <libraries/ahi_sub.h>
#include <proto/ahi.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <utility/hooks.h>
#include "../driver/status.h"
#include "../src/tone.h"

const char VersionTag[] = "$VER: AHITest 0.2 (24.12.2026)";

struct Library *AHIBase;
static volatile ULONG player_calls;

static ULONG player(void) { ++player_calls; return 0; }

/* AHIsub_HardwareControl() of the driver in memory: d0 attribute, d1 argument, a2 audio control */
static const struct hdmi5_status *driver_status(struct Library *driver)
{
    register ULONG d0 __asm("d0") = HDMI5_STATUS;
    register LONG d1 __asm("d1") = 0;
    register APTR a2 __asm("a2") = NULL;
    register struct Library *a6 __asm("a6") = driver;
    __asm__ volatile ("jsr a6@(-114:W)" : "+r"(d0), "+r"(d1) : "r"(a2), "r"(a6) : "a0", "a1", "cc", "memory");
    return (const struct hdmi5_status *)d0;
}

static ULONG ticks(void)
{
    struct DateStamp now;
    DateStamp(&now);
    return now.ds_Minute * 60 * TICKS_PER_SECOND + now.ds_Tick;
}

static void show(const struct hdmi5_status *s)
{
    printf("Driver: %s, fault %u (%08x), ring %u x %u frames\n", s->playing ? "playing" : "stopped", s->fault,
           s->detail, s->segments, s->segment_frames);
    printf("  interrupts %u, segments refilled %u, late %u, not mixed %u, FIFO errors %u, not restored %u\n",
           s->interrupts, s->refills, s->late, s->skipped, s->fifo, s->not_restored);
    printf("  worst: task woken after %u us, segment made in %u us (it lasts %u us)\n", s->wake_us, s->fill_us,
           s->segment_frames * 1000 / 48);
    printf("  in the second after a start %u us; mean %u us; over 8 ms: %u\n", s->fill_start_us,
           s->refills ? s->fill_total_us / s->refills : 0, s->fill_slow);
    printf("  programs: %u allocated, %u playing; %u segments ahead; hardware started %u times\n", s->clients,
           s->active, s->ahead, s->starts);
    if (s->size >= sizeof *s) {
        printf("  DMA channels left by a previous session, stopped: %u\n", s->recovered);
        printf("  interrupts missed %u, at most %u us apart; restarted after a fault: %u\n", s->missed, s->irq_gap_us,
               s->restarted);
    }
}

int main(void)
{
    LONG args[5] = {0, 0, 0, 0, 0};
    struct RDArgs *rd = ReadArgs((CONST_STRPTR)"MODE/K,SECONDS/N,VOLUME/K/N,REPEAT/K/N,FREQ/K/N", args, NULL);
    struct MsgPort *port = CreateMsgPort();
    struct AHIRequest *request = port ? (struct AHIRequest *)CreateIORequest(port, sizeof *request) : NULL;
    struct AHIAudioCtrl *audio = NULL;
    struct AHISampleInfo sample = {AHIST_S16S, NULL, TONE_FRAMES};
    struct Hook hook;
    struct Library *driver = NULL;
    ULONG mode = 0x001f0510, seconds = 3, repeat = 0, error, start;
    WORD *data = NULL;
    int result = RETURN_FAIL, device = 0;
    unsigned i;

    if (!rd) {
        PrintFault(IoErr(), (CONST_STRPTR)"AHITest");
        goto done;
    }
    if (args[0]) mode = strtoul((const char *)args[0], NULL, 16);
    if (args[1]) seconds = *(LONG *)args[1];
    if (args[3]) repeat = *(LONG *)args[3];
    if (!request) goto done;
    request->ahir_Version = 4;
    device = !OpenDevice((CONST_STRPTR)AHINAME, AHI_NO_UNIT, (struct IORequest *)request, 0);
    if (!device) { puts("No ahi.device V4."); goto done; }
    AHIBase = (struct Library *)request->ahir_Std.io_Device;

    data = AllocVec(TONE_FRAMES * 4, MEMF_PUBLIC);
    if (!data) goto done;
    for (i = 0; i < TONE_FRAMES; ++i) {
        data[i * 2] = tone_sample(i, 0) >> 8;
        data[i * 2 + 1] = tone_sample(i, 1) >> 8;
    }
    sample.ahisi_Address = data;
    memset(&hook, 0, sizeof hook);
    hook.h_Entry = (ULONG (*)())player;
    audio = AHI_AllocAudio(AHIA_AudioID, mode, AHIA_MixFreq, 48000, AHIA_Channels, 1, AHIA_Sounds, 1,
                           AHIA_PlayerFunc, (ULONG)&hook, AHIA_PlayerFreq, 50 << 16,
                           AHIA_MinPlayerFreq, 50 << 16, AHIA_MaxPlayerFreq, 50 << 16, TAG_DONE);
    if (!audio) { printf("AHI cannot allocate mode %08x.\n", mode); goto done; }
    driver = OpenLibrary((CONST_STRPTR)"emu68hdmi5.audio", 4); /* in memory: AHI has just opened it */
    error = AHI_LoadSound(0, AHIST_SAMPLE, &sample, audio);
    if (error) { printf("AHI_LoadSound: error %u\n", error); goto done; }
    if (args[2]) AHI_ControlAudio(audio, AHIC_OutputVolume, *(LONG *)args[2] * 65536 / 100, TAG_DONE);
    /* start and stop, as fast as it goes */
    for (; repeat; --repeat) {
        error = AHI_ControlAudio(audio, AHIC_Play, TRUE, TAG_DONE);
        if (!error && (repeat & 1)) Delay(1);
        if (!error) error = AHI_ControlAudio(audio, AHIC_Play, FALSE, TAG_DONE);
        if (error) { printf("AHI cannot start, %u starts before the end: error %u\n", repeat, error); goto done; }
    }
    error = AHI_ControlAudio(audio, AHIC_Play, TRUE, TAG_DONE);
    if (error) printf("AHI cannot start: error %u\n", error);
    else {
        AHI_SetFreq(0, args[4] ? *(LONG *)args[4] : 48000, audio, AHISF_IMM);
        AHI_SetVol(0, 0x10000, 0x8000, audio, AHISF_IMM);
        AHI_SetSound(0, 0, 0, 0, audio, AHISF_IMM);
        printf("Mode %08x, %u s\n", mode, seconds);
        fflush(stdout);
        player_calls = 0;
        start = ticks();
        result = RETURN_OK;
        while (ticks() - start < seconds * TICKS_PER_SECOND) {
            Delay(1);
            if (CheckSignal(SIGBREAKF_CTRL_C)) { result = RETURN_WARN; break; }
        }
        printf("AHI's player called %u times (50 per second)\n", player_calls);
        if (driver) show(driver_status(driver));
        AHI_ControlAudio(audio, AHIC_Play, FALSE, TAG_DONE);
    }
    if (driver) show(driver_status(driver));
    if (args[2]) AHI_ControlAudio(audio, AHIC_OutputVolume, 0x10000, TAG_DONE);
done:
    if (driver) CloseLibrary(driver);
    if (audio) AHI_FreeAudio(audio);
    FreeVec(data);
    if (device) CloseDevice((struct IORequest *)request);
    if (request) DeleteIORequest((struct IORequest *)request);
    if (port) DeleteMsgPort(port);
    if (rd) FreeArgs(rd);
    return result;
}
