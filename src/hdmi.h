/* SPDX-License-Identifier: MPL-2.0
 * HDMI audio registers of the BCM2712. Pure C: shared by the tools, the driver and the host tests.
 * Offsets and bits: Linux drivers/gpu/drm/vc4 (vc4_hdmi_regs.h, vc4_hdmi.c). See docs/STUDY.md.
 */
#ifndef HDMI_H
#define HDMI_H
#include <stdint.h>

#define HDMI_PORTS 2u

/* Low nibble of an IEC958 subframe in memory: block start, left, right (the values of Linux and alsa-lib). */
#define IEC958_TAG_B 8ul
#define IEC958_TAG_M 2ul
#define IEC958_TAG_W 4ul
#define IEC958_FRAMES 192u /* one block */

/* Silicon revision: low byte of the HVS version register. */
#define HVS_C1 0x53u
#define HVS_D0 0x54u

/* "hdmi" block */
#define HDMI_CHANNEL_MAP   0x0a4u
#define HDMI_MAI_CONFIG    0x0a8u
#define HDMI_AUDIO_PACKET  0x0c0u
#define HDMI_PACKET_CONFIG 0x0c4u
#define HDMI_PACKET_STATUS 0x0ccu
#define HDMI_CRP           0x0d0u
#define HDMI_CTS0          0x0d4u
#define HDMI_CTS1          0x0d8u
#define HDMI_SCHEDULER     0x0e8u
#define HDMI_HOTPLUG       0x1c8u
#define HDMI_CORE_BYTES    0x1ccu

#define PACKETS_ENABLED (1ul << 16)
#define SCHEDULER_ACTIVE (1ul << 1)
#define HOTPLUG_CONNECTED 1ul

/* "packet" block: slot 4 of nine words. The firmware keeps its own infoframe there. */
#define AUDIO_SLOT 4u
#define AUDIO_SLOT_BIT (1ul << AUDIO_SLOT)
#define AUDIO_SLOT_WORDS 9u
#define AUDIO_SLOT_OFFSET (AUDIO_SLOT * AUDIO_SLOT_WORDS * 4u)

/* "phy" and "rm" blocks */
#define PHY_DIVIDER 0x2cu
#define RM_OFFSET   0x18u

/* "hd" block, shared: one MAI per port */
#define MAI_BASE(port) (0x10u + (port) * 0x20u)
#define MAI_CTL  0x00u
#define MAI_THR  0x04u
#define MAI_FMT  0x08u
#define MAI_DATA 0x0cu
#define MAI_SMP  0x10u
#define MAI_RESET  (1ul << 0)
#define MAI_ERRORF (1ul << 1) /* written while full; write 1 to clear */
#define MAI_ERRORE (1ul << 2) /* read while empty; write 1 to clear */
#define MAI_ENABLE (1ul << 3)
#define MAI_CHANNELS_MASK (15ul << 4)
#define MAI_FLUSH  (1ul << 9)
#define MAI_WHOLE_SAMPLE  (1ul << 12)
#define MAI_CHANNEL_ALIGN (1ul << 13)
#define MAI_BUSY   (1ul << 14)
#define MAI_DLATE  (1ul << 15)
#define MAI_CTL_RESET (MAI_RESET | MAI_FLUSH | MAI_DLATE | MAI_ERRORE | MAI_ERRORF)
#define MAI_CTL_RUN   ((2ul << 4) | MAI_WHOLE_SAMPLE | MAI_CHANNEL_ALIGN | MAI_ENABLE)

/* Stereo PCM at 48 kHz, two channels in the first two slots */
#define MAI_FMT_PCM_48K     ((2ul << 16) | (9ul << 8))
#define MAI_CONFIG_STEREO   ((1ul << 27) | (1ul << 26) | 3ul) /* format and bit reverse, channels 0 and 1 */
#define CHANNEL_MAP_STEREO  0x10ul
/* Zero the data on flat samples and unused channels. Bits 10 to 13 are the preamble tag that starts an
 * IEC958 block: IEC958_TAG_B. */
#define AUDIO_PACKET_STEREO ((1ul << 29) | (1ul << 24) | (IEC958_TAG_B << 10) | 3ul)
#define CRP_48K             ((1ul << 24) | AUDIO_N) /* CTS given by the CTS registers */

/* Audio infoframe: type 84, version 1, 10 bytes; checksum, two channels, the rest "as in the stream". */
#define AUDIO_INFOFRAME_0 0x000a0184ul
#define AUDIO_INFOFRAME_1 0x00000170ul

/* DVP clock controller: the port's audio clock is stopped while its bit is set. */
#define DVP_GATE 0x08u
#define DVP_GATE_AUDIO(port) (1ul << (3u + (port)))

/* DMA request of the port's audio FIFO, 0 = unknown silicon. The device tree cannot be trusted: it
 * gives the C1 numbers on D0 silicon too, unless a D0 tree or overlay was loaded. */
static inline unsigned hdmi_dreq(unsigned silicon, unsigned port)
{
    if (port >= HDMI_PORTS) return 0;
    if (silicon == HVS_C1) return port ? 17u : 10u;
    if (silicon == HVS_D0) return port ? 13u : 12u;
    return 0;
}

/* MAI_THR: panic high and low 0x10, DREQ high and low 0x1c. The fields moved on D0. 0 = unknown silicon. */
static inline uint32_t hdmi_thresholds(unsigned silicon)
{
    if (silicon == HVS_C1) return 0x10101c1cul;
    if (silicon == HVS_D0) return (0x10ul << 23) | (0x10ul << 15) | (0x1cul << 7) | 0x1cul;
    return 0;
}

/* TMDS clock in Hz from RM_OFFSET (Q9.22 multiplier of 54 MHz) and PHY_DIVIDER, 0 if out of range. */
static inline uint32_t hdmi_tmds(uint32_t rm_offset, uint32_t phy_divider)
{
    uint32_t multiplier = rm_offset & 0x7ffffffful, divider = (phy_divider & 0x3fful) * 5u;
    uint64_t scaled, hz;
    if (!divider) return 0;
    scaled = (uint64_t)divider << 22;
    hz = ((uint64_t)multiplier * 54000000u + scaled / 2u) / scaled;
    return hz < 25000000u || hz > 600000000u ? 0 : (uint32_t)hz;
}

/* Clock recovery at 48 kHz: CTS = tmds * N / (128 * rate), with N = 6144. */
#define AUDIO_RATE 48000u
#define AUDIO_N 6144u
static inline uint32_t hdmi_cts(uint32_t tmds) { return (tmds + 500u) / 1000u; }

/* MAI_SMP: the 108 MHz MAI clock over 48 kHz is exactly 2250; N in the upper 24 bits, M - 1 = 0 below. */
#define MAI_SMP_48K (2250ul << 8)
#endif
