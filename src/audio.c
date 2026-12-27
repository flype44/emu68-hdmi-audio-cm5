/* SPDX-License-Identifier: MPL-2.0 */
#include <exec/execbase.h>
#include <exec/memory.h>
#include <proto/exec.h>
#include "audio.h"
#include "dma40.h"

static ULONG timer;

ULONG audio_now(void) { return reg_read(timer + 4); }

ULONG audio_tmds(const struct port *p)
{
    return hdmi_tmds(reg_read(p->rm + RM_OFFSET), reg_read(p->phy + PHY_DIVIDER));
}

const char *audio_refusal(const struct board *b, const struct port *p, unsigned silicon)
{
    timer = b->timer;
    if (!hdmi_thresholds(silicon)) return "unknown silicon revision";
    if (!(reg_read(p->core + HDMI_HOTPLUG) & HOTPLUG_CONNECTED)) return "no display on HDMI0";
    if (!(reg_read(p->core + HDMI_SCHEDULER) & SCHEDULER_ACTIVE)) return "HDMI0 is in DVI mode, without audio";
    if (!(reg_read(p->core + HDMI_PACKET_CONFIG) & PACKETS_ENABLED)) return "the packet engine is off";
    if (!audio_tmds(p)) return "the TMDS clock cannot be read";
    if (reg_read(p->mai + MAI_CTL) & (MAI_ENABLE | MAI_BUSY)) return "HDMI0 audio is in use";
    return NULL;
}

/* Polls until (register & mask) == value, 100 ms at most. */
static int wait_for(ULONG address, ULONG mask, ULONG value)
{
    ULONG start = audio_now(), spins;
    for (spins = 0; spins < 4000000; ++spins) {
        if ((reg_read(address) & mask) == value) return 1;
        if (audio_now() - start >= 100000) break;
    }
    return 0;
}

/* AllocMem() cannot be asked for an address range: look for a free chunk in it. */
APTR dma_alloc_in(ULONG first, ULONG last, ULONG size)
{
    struct MemHeader *mh;
    APTR found = NULL;
    Forbid();
    for (mh = (struct MemHeader *)SysBase->MemList.lh_Head; mh->mh_Node.ln_Succ && !found;
         mh = (struct MemHeader *)mh->mh_Node.ln_Succ) {
        struct MemChunk *chunk;
        if (!(mh->mh_Attributes & MEMF_FAST)) continue;
        for (chunk = mh->mh_First; chunk && !found; chunk = chunk->mc_Next) {
            ULONG start = (ULONG)chunk, end = start + chunk->mc_Bytes;
            if (end > last) end = last;
            if (start < first) start = first;
            start = (start + 63) & ~63ul;
            if (end > start && end - start >= size) found = AllocAbs(size, (APTR)start);
        }
    }
    Permit();
    return found;
}

APTR dma_alloc(const struct board *b, ULONG size)
{
    APTR found = NULL;
    ULONG i;
    for (i = 0; i < b->ram_count && !found; ++i)
        found = dma_alloc_in(b->ram[i].first, b->ram[i].first + b->ram[i].bytes, size);
    return found;
}

/* Only the audio slot's bit changes: the other packets belong to the display driver. */
static int slot_switch(const struct port *p, int on)
{
    ULONG config = reg_read(p->core + HDMI_PACKET_CONFIG);
    reg_write(p->core + HDMI_PACKET_CONFIG, on ? config | AUDIO_SLOT_BIT : config & ~AUDIO_SLOT_BIT);
    return wait_for(p->core + HDMI_PACKET_STATUS, AUDIO_SLOT_BIT, on ? AUDIO_SLOT_BIT : 0);
}

void audio_save(const struct board *b, const struct port *p, struct audio_saved *s)
{
    static const UWORD core[7] = {HDMI_MAI_CONFIG, HDMI_CHANNEL_MAP, HDMI_AUDIO_PACKET, HDMI_CTS0, HDMI_CTS1,
                                  HDMI_CRP, 0};
    unsigned i;
    for (i = 0; core[i]; ++i) s->address[i] = p->core + core[i];
    s->address[i++] = p->mai + MAI_SMP;
    s->address[i++] = p->mai + MAI_FMT;
    s->address[i++] = p->mai + MAI_THR;
    s->address[i] = 0;
    for (i = 0; s->address[i]; ++i) s->value[i] = reg_read(s->address[i]);
    for (i = 0; i < AUDIO_SLOT_WORDS; ++i) s->slot[i] = reg_read(p->packet + AUDIO_SLOT_OFFSET + i * 4);
    s->slot_on = reg_read(p->core + HDMI_PACKET_CONFIG) & AUDIO_SLOT_BIT;
    s->ctl = reg_read(p->mai + MAI_CTL);
    s->gate = reg_read(b->dvp + DVP_GATE) & DVP_GATE_AUDIO(0);
}

/* 0 if the packet engine did not follow. */
static int audio_silence(const struct port *p)
{
    int ok = slot_switch(p, 0);
    reg_write(p->mai + MAI_CTL, MAI_DLATE | MAI_ERRORE | MAI_ERRORF);
    reg_write(p->mai + MAI_CTL, MAI_RESET);
    reg_write(p->mai + MAI_CTL, MAI_ERRORF);
    reg_write(p->mai + MAI_CTL, MAI_FLUSH);
    return ok;
}

int audio_restore(const struct board *b, const struct port *p, const struct audio_saved *s)
{
    unsigned i;
    int ok = audio_silence(p);
    for (i = 0; s->address[i]; ++i) reg_write(s->address[i], s->value[i]);
    reg_write(p->mai + MAI_CTL, s->ctl & MAI_CHANNELS_MASK);
    if (ok) { /* never write a slot that is still being sent */
        for (i = 0; i < AUDIO_SLOT_WORDS; ++i) reg_write(p->packet + AUDIO_SLOT_OFFSET + i * 4, s->slot[i]);
        if (s->slot_on) ok = slot_switch(p, 1);
    }
    if (s->gate) reg_write(b->dvp + DVP_GATE, reg_read(b->dvp + DVP_GATE) | DVP_GATE_AUDIO(0));
    for (i = 0; s->address[i]; ++i)
        if (reg_read(s->address[i]) != s->value[i]) ok = 0;
    for (i = 0; i < AUDIO_SLOT_WORDS; ++i)
        if (reg_read(p->packet + AUDIO_SLOT_OFFSET + i * 4) != s->slot[i]) ok = 0;
    return ok;
}

int audio_setup(const struct board *b, const struct port *p, unsigned silicon)
{
    ULONG cts = hdmi_cts(audio_tmds(p));
    unsigned i;
    reg_write(b->dvp + DVP_GATE, reg_read(b->dvp + DVP_GATE) & ~DVP_GATE_AUDIO(0));
    if (!slot_switch(p, 0)) return 0;
    reg_write(p->mai + MAI_CTL, MAI_CTL_RESET);
    reg_write(p->mai + MAI_SMP, MAI_SMP_48K);
    reg_write(p->mai + MAI_CTL, MAI_CTL_RUN);
    reg_write(p->mai + MAI_FMT, MAI_FMT_PCM_48K);
    reg_write(p->mai + MAI_THR, hdmi_thresholds(silicon));
    reg_write(p->core + HDMI_MAI_CONFIG, MAI_CONFIG_STEREO);
    reg_write(p->core + HDMI_CHANNEL_MAP, CHANNEL_MAP_STEREO);
    reg_write(p->core + HDMI_AUDIO_PACKET, AUDIO_PACKET_STEREO);
    reg_write(p->core + HDMI_CRP, CRP_48K);
    reg_write(p->core + HDMI_CTS0, cts);
    reg_write(p->core + HDMI_CTS1, cts);
    reg_write(p->packet + AUDIO_SLOT_OFFSET, AUDIO_INFOFRAME_0);
    reg_write(p->packet + AUDIO_SLOT_OFFSET + 4, AUDIO_INFOFRAME_1);
    for (i = 2; i < AUDIO_SLOT_WORDS; ++i) reg_write(p->packet + AUDIO_SLOT_OFFSET + i * 4, 0);
    return slot_switch(p, 1);
}

/* CS and CB of the channels the 68k may use. */
static void dma_read(const struct board *b, uint32_t cs[DMA40_COUNT], uint32_t cb[DMA40_COUNT])
{
    unsigned i;
    for (i = 0; i < DMA40_COUNT; ++i) {
        ULONG channel = b->dma + i * 0x100;
        int ours = (b->dma_mask >> (i + DMA40_FIRST)) & 1;
        cs[i] = ours ? reg_read(channel + DMA40_CS) : 0;
        cb[i] = ours ? reg_read(channel + DMA40_CB) : 0;
    }
}

int dma_take(const struct board *b, ULONG block)
{
    uint32_t cs[DMA40_COUNT], cb[DMA40_COUNT];
    int n;
    Forbid();
    dma_read(b, cs, cb);
    n = dma40_choose(b->dma_mask, cs, cb);
    if (n >= 0) reg_write(b->dma + DMA40_CHANNEL(n) + DMA40_CB, block >> 5); /* no longer idle: it is ours */
    Permit();
    return n;
}

void dma_start(ULONG channel) { reg_write(channel + DMA40_CS, DMA40_CS_POLICY | DMA40_CS_ACTIVE); }

void dma_clear(ULONG channel) { reg_write(channel + DMA40_CS, (3ul << 8) | DMA40_CS_INT | DMA40_CS_END); }

/* Linux's bcm2835_dma_abort(): pause, let the transfers end, reset. 0 if the channel did not stop. */
int dma_stop(ULONG channel)
{
    if (reg_read(channel + DMA40_CB)) {
        reg_write(channel + DMA40_CS, reg_read(channel + DMA40_CS) & ~DMA40_CS_ACTIVE);
        wait_for(channel + DMA40_CS, DMA40_CS_TRANSACTIONS, 0);
        reg_write(channel + DMA40_CS, 3ul << 8);
        reg_write(channel + DMA40_DEBUG, reg_read(channel + DMA40_DEBUG) | DMA40_DEBUG_RESET);
        if (!wait_for(channel + DMA40_CB, 0xffffffff, 0)) return 0;
    }
    return dma40_idle(reg_read(channel + DMA40_CS), reg_read(channel + DMA40_CB));
}

int audio_recover(const struct board *b, const struct port *p)
{
    uint32_t cs[DMA40_COUNT], cb[DMA40_COUNT];
    int n, stopped;
    timer = b->timer;
    if (!(reg_read(p->mai + MAI_CTL) & MAI_ENABLE)) return 0;
    dma_read(b, cs, cb);
    n = dma40_left(b->dma_mask, cs, cb);
    if (n < 0) return 0;
    stopped = dma_stop(b->dma + DMA40_CHANNEL(n));
    dma_clear(b->dma + DMA40_CHANNEL(n));
    audio_silence(p);
    reg_write(p->mai + MAI_CTL, 0);
    wait_for(p->mai + MAI_CTL, MAI_ENABLE | MAI_BUSY, 0);
    return stopped ? 1 : -1;
}

#define SOON_US 8000 /* half a segment */

/* Called by gic400.library's dispatcher. The line is level triggered: INT must be cleared here, or the
 * interrupt comes back for ever. If it does not clear, the channel is reset: that ends it too. */
ULONG dma_irq_server(register struct dma_irq *q __asm("a1"))
{
    ULONG cs = reg_read(q->channel + DMA40_CS), time, gap, passed;
    ++q->calls;
    if (!(cs & DMA40_CS_INT)) return 0;
    if (cs & DMA40_CS_ERROR) q->error = cs;
    reg_write(q->channel + DMA40_CS, DMA40_CS_POLICY | DMA40_CS_INT |
              (q->error || q->stopping ? 0 : DMA40_CS_ACTIVE));
    if (!(reg_read(q->channel + DMA40_CS) & DMA40_CS_INT)) q->stuck = 0;
    else if (++q->stuck > 8) {
        q->error = cs;
        reg_write(q->channel + DMA40_DEBUG, reg_read(q->channel + DMA40_DEBUG) | DMA40_DEBUG_RESET);
    }
    time = reg_read(q->timer + 4);
    gap = time - q->stamp;
    passed = dma40_passed(reg_read(q->channel + DMA40_CB), q->blocks, q->segments, &q->segment,
                          q->count && gap < SOON_US);
    if (!passed) return 0;
    if (q->count) {
        if (gap < q->shortest) q->shortest = gap;
        if (gap > q->longest) q->longest = gap;
    }
    q->stamp = time;
    q->count += passed;
    q->missed += passed - 1;
    Signal(q->task, q->mask);
    return 0;
}
