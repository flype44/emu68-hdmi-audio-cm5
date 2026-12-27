/* SPDX-License-Identifier: MPL-2.0 */
#include <proto/exec.h>
#include <proto/devicetree.h>
#include <string.h>
#include "board.h"
#include "dma40.h"
#include "window.h"

#define MAX_WINDOWS 8u

APTR DeviceTreeBase;

struct tree {
    struct window windows[MAX_WINDOWS];
    unsigned count;
};

static const ULONG *cells(APTR key, const char *name, ULONG *count)
{
    APTR p = DT_FindProperty(key, (CONST_STRPTR)name);
    *count = p ? DT_GetPropLen(p) / 4 : 0;
    return *count ? DT_GetPropValue(p) : NULL;
}

/* Position of a string in a string list, -1 if it is not there. */
static LONG list_index(APTR key, const char *name, const char *wanted)
{
    APTR p = DT_FindProperty(key, (CONST_STRPTR)name);
    const char *s;
    ULONG left;
    LONG i;
    if (!p) return -1;
    s = DT_GetPropValue(p);
    left = DT_GetPropLen(p);
    for (i = 0; left; ++i) {
        const char *end = memchr(s, 0, left);
        if (!end) return -1;
        if (!strcmp(s, wanted)) return i;
        left -= end + 1 - s;
        s = end + 1;
    }
    return -1;
}

static APTR child_compatible(APTR parent, const char *compatible)
{
    APTR key = NULL;
    while ((key = DT_GetChild(parent, key)))
        if (list_index(key, "compatible", compatible) >= 0) return key;
    return NULL;
}

/* Every property of /emu68/bcm2712-mmio that has the form of a window. */
static void read_windows(struct tree *t)
{
    APTR key = DT_OpenKey((CONST_STRPTR)"/emu68/bcm2712-mmio"), p = NULL;
    t->count = 0;
    if (!key) return;
    while (t->count < MAX_WINDOWS && (p = DT_GetProperty(key, p)))
        if (DT_GetPropLen(p) == sizeof(struct window))
            memcpy(&t->windows[t->count++], DT_GetPropValue(p), sizeof(struct window));
    DT_CloseKey(key);
}

/* CPU address of entry `index` of a child of the SoC bus: <address size>, translated by the bus' "ranges"
 * <child, CPU high, CPU low, size>. */
static int soc_address(const struct tree *t, APTR soc, APTR key, LONG index, uint32_t *hi, uint32_t *lo, ULONG *size)
{
    ULONG count, ranges, i;
    const ULONG *reg = cells(key, "reg", &count), *r = cells(soc, "ranges", &ranges);
    if (index < 0 || !reg || !r || (ULONG)index * 2 + 2 > count) return 0;
    reg += index * 2;
    for (i = 0; i + 4 <= ranges; i += 4, r += 4) {
        ULONG offset = reg[0] - r[0];
        if (reg[0] < r[0] || offset >= r[3]) continue;
        *lo = r[2] + offset;
        *hi = r[1] + (*lo < offset);
        window_cpu(t->windows, t->count, hi, lo);
        *size = reg[1];
        return 1;
    }
    return 0;
}

static ULONG soc_map(const struct tree *t, APTR soc, APTR key, LONG index, ULONG bytes)
{
    uint32_t hi, lo;
    ULONG size;
    if (!key || !soc_address(t, soc, key, index, &hi, &lo, &size) || size < bytes) return 0;
    return window_map(t->windows, t->count, hi, lo, bytes);
}

static void find_port(const struct tree *t, APTR soc, unsigned n, struct port *p)
{
    static const char *const names[HDMI_PORTS] = {"brcm,bcm2712-hdmi0", "brcm,bcm2712-hdmi1"};
    APTR key = child_compatible(soc, names[n]);
    uint32_t hi, lo;
    const ULONG *dmas;
    ULONG size, count;
    LONG hd;
    if (!key) return;
    p->core = soc_map(t, soc, key, list_index(key, "reg-names", "hdmi"), HDMI_CORE_BYTES);
    p->phy = soc_map(t, soc, key, list_index(key, "reg-names", "phy"), PHY_DIVIDER + 4);
    p->rm = soc_map(t, soc, key, list_index(key, "reg-names", "rm"), RM_OFFSET + 4);
    p->packet = soc_map(t, soc, key, list_index(key, "reg-names", "packet"),
                        AUDIO_SLOT_OFFSET + AUDIO_SLOT_WORDS * 4);
    hd = list_index(key, "reg-names", "hd");
    p->mai = soc_map(t, soc, key, hd, MAI_BASE(n) + MAI_SMP + 4);
    if (p->mai && soc_address(t, soc, key, hd, &hi, &lo, &size)) {
        p->mai += MAI_BASE(n);
        p->fifo_hi = hi;
        p->fifo_lo = lo + MAI_BASE(n) + MAI_DATA;
    }
    dmas = cells(key, "dmas", &count);
    if (dmas && count == 2) p->tree_dreq = dmas[1] & 31;
}

/* The DMA controller that holds channel 10. /axi maps its children one to one, with two-cell addresses. */
static void find_dma(const struct tree *t, APTR axi, struct board *b)
{
    APTR key = NULL;
    while ((key = DT_GetChild(axi, key))) {
        ULONG count, i;
        const ULONG *c;
        LONG first = list_index(key, "interrupt-names", "dma6");
        if (first < 0 || list_index(key, "compatible", "brcm,bcm2712-dma") < 0) continue;
        c = cells(key, "reg", &count);
        if (!c || count < 4 || c[3] < DMA40_COUNT * 0x100u) continue;
        b->dma = window_map(t->windows, t->count, c[0], c[1], DMA40_COUNT * 0x100u);
        c = cells(key, "brcm,dma-channel-mask", &count);
        if (c) b->dma_mask = c[0];
        c = cells(key, "interrupts", &count); /* <type number flags>, a SPI (type 0) has GIC id number + 32 */
        for (i = 0; c && i < DMA40_COUNT && (first + i) * 3 + 2 < count; ++i)
            if (c[(first + i) * 3] == 0) b->dma_irq[i] = c[(first + i) * 3 + 1] + 32;
        return;
    }
}

/* RAM: /memory@0, seen by the DMA through /axi's "dma-ranges". */
static void find_ram(APTR axi, struct board *b)
{
    APTR key = DT_OpenKey((CONST_STRPTR)"/memory@0");
    ULONG count = 0, range_count = 0;
    const ULONG *reg, *ranges = cells(axi, "dma-ranges", &range_count);
    if (!key) return;
    reg = cells(key, "reg", &count);
    if (reg && ranges)
        b->ram_count = ram_blocks((const uint32_t *)reg, count, (const uint32_t *)ranges, range_count, b->ram,
                                  sizeof b->ram / sizeof *b->ram);
    DT_CloseKey(key);
}

const char *board_find(struct board *b)
{
    struct tree t;
    APTR root, soc, axi, hvs;
    const ULONG *c;
    ULONG count;
    unsigned n;
    const char *missing = NULL;

    memset(b, 0, sizeof *b);
    DeviceTreeBase = OpenResource((CONST_STRPTR)"devicetree.resource");
    if (!DeviceTreeBase) return "devicetree.resource";
    root = DT_OpenKey((CONST_STRPTR)"/");
    if (!root) return "device tree root";
    if (list_index(root, "compatible", "brcm,bcm2712") < 0) {
        DT_CloseKey(root);
        return "BCM2712 (Raspberry Pi 5, CM5)";
    }
    DT_CloseKey(root);
    read_windows(&t);
    if (!t.count) return "/emu68/bcm2712-mmio (needs a newer Emu68)";

    soc = DT_OpenKey((CONST_STRPTR)"/soc@107c000000");
    axi = DT_OpenKey((CONST_STRPTR)"/axi");
    hvs = DT_OpenKey((CONST_STRPTR)"/emu68/bcm2712-hvs");
    if (soc) {
        for (n = 0; n < HDMI_PORTS; ++n) find_port(&t, soc, n, &b->ports[n]);
        b->dvp = soc_map(&t, soc, child_compatible(soc, "brcm,brcm2711-dvp"), 0, DVP_GATE + 4);
        b->timer = soc_map(&t, soc, child_compatible(soc, "brcm,bcm2835-system-timer"), 0, 8);
        DT_CloseKey(soc);
    }
    if (axi) {
        find_dma(&t, axi, b);
        find_ram(axi, b);
        DT_CloseKey(axi);
    }
    if (hvs) { /* Emu68 gives this one as a 68k address */
        c = cells(hvs, "reg", &count);
        if (c && count >= 2) b->hvs = c[0];
        DT_CloseKey(hvs);
    }
    if (!b->ports[0].core || !b->ports[0].phy || !b->ports[0].rm || !b->ports[0].packet || !b->ports[0].mai)
        missing = "HDMI0 registers";
    else if (!b->dvp) missing = "DVP clock controller";
    else if (!b->timer) missing = "system timer";
    else if (!b->dma || !b->dma_mask) missing = "40-bit DMA controller";
    else if (!b->ram_count) missing = "/memory@0";
    else if (!b->hvs) missing = "/emu68/bcm2712-hvs";
    return missing;
}
