/* SPDX-License-Identifier: MPL-2.0
 * HDMIProbe: prints the state of the BCM2712's HDMI audio hardware. It reads registers and writes none.
 */
#include <dos/dos.h>
#include <dos/rdargs.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <stdio.h>
#include "board.h"
#include "dma40.h"

const char VersionTag[] = "$VER: HDMIProbe 0.1 (24.12.2026)";

static const char *yes_no(ULONG value) { return value ? "yes" : "no"; }

static void show_port(const struct board *b, unsigned n, unsigned silicon)
{
    const struct port *p = &b->ports[n];
    ULONG rm, divider, tmds, config, ctl, word;
    unsigned i;

    printf("\nHDMI%u  core %08x  phy %08x  rm %08x  packet %08x  mai %08x\n", n,
           p->core, p->phy, p->rm, p->packet, p->mai);
    if (!p->core || !p->phy || !p->rm || !p->packet || !p->mai) {
        puts("  not described by the device tree");
        return;
    }
    rm = reg_read(p->rm + RM_OFFSET);
    divider = reg_read(p->phy + PHY_DIVIDER);
    tmds = hdmi_tmds(rm, divider);
    config = reg_read(p->core + HDMI_PACKET_CONFIG);
    ctl = reg_read(p->mai + MAI_CTL);
    printf("  connected        %s\n", yes_no(reg_read(p->core + HDMI_HOTPLUG) & HOTPLUG_CONNECTED));
    printf("  HDMI mode active %s\n", yes_no(reg_read(p->core + HDMI_SCHEDULER) & SCHEDULER_ACTIVE));
    printf("  TMDS clock       %u Hz, CTS %u  (rm %08x, divider %08x)\n", tmds, hdmi_cts(tmds), rm, divider);
    printf("  audio clock      %s\n", reg_read(b->dvp + DVP_GATE) & DVP_GATE_AUDIO(n) ? "stopped" : "running");
    printf("  packet engine    %s  (config %08x, status %08x)\n", config & PACKETS_ENABLED ? "on" : "off",
           config, reg_read(p->core + HDMI_PACKET_STATUS));
    printf("  packet slot %u    %s ", AUDIO_SLOT, config & AUDIO_SLOT_BIT ? "sent" : "off");
    for (i = 0; i < AUDIO_SLOT_WORDS; ++i) {
        word = reg_read(p->packet + AUDIO_SLOT_OFFSET + i * 4);
        printf(" %08x", word);
    }
    printf("\n  audio FIFO       %s  (ctl %08x, thr %08x, fmt %08x, smp %08x)\n",
           ctl & (MAI_ENABLE | MAI_BUSY) ? "in use" : "idle", ctl, reg_read(p->mai + MAI_THR),
           reg_read(p->mai + MAI_FMT), reg_read(p->mai + MAI_SMP));
    printf("  FIFO address     %02x_%08x\n", p->fifo_hi, p->fifo_lo);
    printf("  DMA request      %u  (the device tree says %u)\n", hdmi_dreq(silicon, n), p->tree_dreq);
}

static void show_dma(const struct board *b)
{
    uint32_t cs[DMA40_COUNT], cb[DMA40_COUNT];
    unsigned i;
    printf("\nDMA channels at %08x, mask %03x\n", b->dma, b->dma_mask);
    for (i = 0; i < DMA40_COUNT; ++i) {
        ULONG base = b->dma + i * 0x100;
        cs[i] = cb[i] = 0;
        if (!(b->dma_mask & (1ul << (i + DMA40_FIRST)))) continue;
        cs[i] = reg_read(base + DMA40_CS);
        cb[i] = reg_read(base + DMA40_CB);
        printf("  %2u  %s  cs %08x  cb %08x  debug %08x  GIC id %u\n", i + DMA40_FIRST,
               dma40_idle(cs[i], cb[i]) ? "idle" : "busy", cs[i], cb[i],
               reg_read(base + DMA40_DEBUG), b->dma_irq[i]);
        if (cb[i]) printf("      from %02x_%08x to %02x_%08x\n", reg_read(base + DMA40_SRC + 4) & 0xff,
                          reg_read(base + DMA40_SRC), reg_read(base + DMA40_DESTI) & 0xff, reg_read(base + DMA40_DEST));
    }
    printf("  the driver would take channel %d\n", dma40_choose(b->dma_mask, cs, cb));
}

int main(void)
{
    LONG args[1] = {0};
    struct RDArgs *rd = ReadArgs((CONST_STRPTR)"HDMI1/S", args, NULL);
    struct board b;
    const char *missing;
    ULONG version, before, after;
    unsigned silicon;

    if (!rd) {
        PrintFault(IoErr(), (CONST_STRPTR)"HDMIProbe");
        return RETURN_ERROR;
    }
    FreeArgs(rd);
    missing = board_find(&b);
    if (missing) {
        printf("HDMIProbe: not found: %s. No register was read.\n", missing);
        return RETURN_FAIL;
    }
    version = reg_read(b.hvs);
    silicon = version & 0xff;
    printf("Silicon   %s  (HVS version %08x)\n",
           silicon == HVS_D0 ? "D0" : silicon == HVS_C1 ? "C1" : "unknown", version);
    printf("MAI_THR   %08x for this silicon\n", hdmi_thresholds(silicon));
    before = reg_read(b.timer + 4);
    Delay(5);
    after = reg_read(b.timer + 4);
    printf("Timer     %08x, %u us in 5 ticks\n", b.timer, after - before);
    show_port(&b, 0, silicon);
    /* Reading a port whose clocks are off could stall the bus: only when asked. */
    if (args[0]) show_port(&b, 1, silicon);
    show_dma(&b);
    return RETURN_OK;
}
