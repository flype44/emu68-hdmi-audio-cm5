# HDMI audio on the BCM2712 (CM5, Pi 5): study

An AHI driver for the HDMI outputs of a PiStorm on a Compute Module 5: a new code base, inspired by
emu68-hdmi-audio (BCM2711, Pi 4 / CM4), and a separate driver with its own name and AudioIDs.

Marks: **[read]** read on the CM5 on 2026-12-24, without writing anything; **[source]** taken from published source
code; **[to test]** an expectation.

## Verdict

Feasible. Every block needed is reachable from the 68k through the windows of `/emu68/bcm2712-mmio`, and no mailbox
is needed. The AHI side works as in the older driver; the discovery, the
register map and the DMA engine differ.

## The machine read

- CM5, D0 silicon (HVS version register `0x54`) **[read]**
- HDMI0 is connected and active, 148.5 MHz TMDS (1080p60) **[read, computed]**
- MAI off, packet engine on, HDMI0 audio clock not gated **[read]**
- DMA channels 7 to 11: no control block, not active **[read]**
- `gic400.library` 1.10, its dispatcher installed **[read]**; HDMI1 was not read

## Addresses

68k address = window + (CPU address - window's CPU base). Always computed from the device tree; the values are here
to check against. Registers are little-endian: swap every longword.

| Block | HDMI0 CPU | HDMI0 68k | HDMI1 CPU |
|---|---|---|---|
| core | `10_7C701400` | `F4701400` | `10_7C706400` |
| phy | `10_7C701D00` | `F4701D00` | `10_7C706D00` |
| rate manager | `10_7C702000` | `F4702000` | `10_7C707000` |
| packet RAM | `10_7C703800` | `F4703800` | `10_7C708800` |
| MAI (in the shared `hd` block) | `10_7C720010` | `F4720010` | `10_7C720030` |
| audio clock gate, active low | `10_7C700008` bit 3 | `F4700008` | same register, bit 4 |
| DMA channel n (6..11) | `10_00010600 + (n-6)*100` | `F6010600 + ...` | - |
| system timer, 1 MHz | `10_7C003004` | `F4003004` | - |

## What changes from the BCM2711

| | BCM2711 | BCM2712 |
|---|---|---|
| Core offsets: map, config, audio packet | `9C A0 B8` | `A4 A8 C0` |
| Core offsets: packet config, status | `BC C4` | `C4 CC` |
| Core offsets: CRP, CTS0, CTS1 | `C8 CC D0` | `D0 D4 D8` |
| MAI CTL THR FMT DATA SMP | same order, same spacing | same |
| MAI clock | 108 MHz | 108 MHz: 48 kHz stays `2250 << 8` |
| CTS | mailbox, BVB clock | computed from the PHY, see below |
| DMA | legacy channels 0..6, 32-bit, bus alias `C0000000` | 40-bit channels 7..11, physical addresses, no alias |
| DMA control block | TI, source, destination, length, stride, next | TI, SRC, SRCI, DEST, DESTI, LEN, NEXT >> 5 |
| Channel mask | mailbox | `brcm,dma-channel-mask` of `/axi/dma@10600` (`F80`) |
| Interrupt | SPI from the tree | SPI from the tree: `56`h + (n-6), GIC id = SPI + 32 (channel 10: 122) |

## Traps

1. **The DREQ in the device tree is wrong for D0 silicon.** The tree the Amiga sees gives 10 (HDMI0) and 17 (HDMI1)
   **[read]**: the C1 values. Raspberry Pi's D0 device tree gives **12 and 13** **[source: bcm2712d0-rpi-5-b.dts,
   bcm2712d0-overlay.dts]**. Choose by the HVS version: `53` = C1, `54` = D0. With the wrong one the DMA waits for
   ever or feeds the FIFO at the wrong time.
2. **The threshold register has another layout on D0.** C1: 8-bit fields, `1010 1C1C`. D0: fields at bits 23, 15, 7
   and 0, `08080E1C` **[source: vc4_hdmi.c, VC4_GEN_6_D]**. The idle value read, `00808081`, is a 1 in each of those
   four fields: it agrees.
3. **Packet slot 4 is in use.** The firmware keeps its SPD infoframe there ("RPi", type `83`) and it is enabled
   **[read]**. Borrow it for the audio infoframe, save and restore its nine words and its enable bit.
4. **Do not require mailbox.resource**: not present on this machine.

## TMDS clock without the mailbox

    m    = RM_OFFSET & 7FFFFFFF           multiplier, 22 fraction bits
    div  = PHY[2C] & 3FF
    tmds = 54 MHz * m / 2^22 / (5 * div)
    CTS  = tmds * N / (128 * 48000)       N = 6144, so CTS = tmds / 1000

Read: `RM_OFFSET = 98100000`, `PHY[2C] = 407`: m = 96.25, div = 7, tmds = 148.5 MHz, CTS = 148500. Read it at each
start: the physical mode set at boot decides it (an Amiga screen mode does not change it, see step 6).

## Reuse

The code is new; the older driver is the reference for what it solved on the AHI side: IEC958 packing (`pcm.h`),
refill and pacing (`refill.h`, `pacing.h`), segment counting (`ring.h`), the subdriver entry points, the mode file.

Licence: MPL-2.0, as Emu68 (emu68-hdmi-audio is GPL-3.0-or-later: its code must not be copied here). Facts above marked [source] also come from
pectin (MIT, github.com/Cosmo/pectin); copying its code would require keeping its notice.

## Steps

1. Done: host-tested headers (`src/hdmi.h`, `dma40.h`, `window.h`), device tree discovery (`src/board.c`).
2. Done, run on the CM5 on 2026-12-24: `HDMIProbe`, read-only: the outputs, the clock, the DREQ chosen, the DMA
   channels. HDMI1 only with the `HDMI1` switch, not tried: a block without its clocks could stall the bus.
3. Done, run on the CM5 on 2026-12-24: `HDMITest`, 3 seconds of tone on HDMI0, polled. 1152000 bytes in 3004 ms, no
   DMA or FIFO error, registers identical afterwards, heard on the display's jack output. `TREEDREQ` tries the device
   tree's DREQ instead (not tried).
4. Done, run on the CM5 on 2026-12-24: `HDMITest IRQ`, a ring of 4 segments of 16 ms refilled at each interrupt (GIC
   id 122, gic400.library 1.10). 188 interrupts for 188 segments, 15968 to 16032 us apart; the task woke 2951 us after
   the interrupt at worst, a segment took 479 us at worst.
5. Done, 4.1, installed on the CM5 on 2026-12-24: `emu68hdmi5.audio`. Its four modes play; 82 starts and stops, a
   second user refused, a screen shot and disk reads during low latency playback (task woken 2325 us after the
   interrupt at worst): no late segment, no FIFO error, registers as before, no memory lost once unloaded.
   Heard with LumiAMP (a web radio) on unit 0, HiFi, after a full reboot: 5 minutes, no FIFO error.
   **Not explained:** before that reboot, AmigaAMP and LumiAMP were silent on the display, although the ring held the
   music as valid IEC958 words, the DMA read the same words (`RingCheck`) and the registers were as they are now that
   it plays. So the fault was past them: the link or the display. Suspected, not proved: the 80 quick starts and stops
   just before (each one stops the audio packets and swaps the infoframe).
   1 late refill, moment not known. The process has priority 5, LumiAMP had 6 then.
   Priorities: LumiAMP runs one above its Playback setting; the driver stays at 5.
6. Done, 4.2, on the CM5 on 2026-12-24: up to four programs, after the idea of arczi84's Pi 4 driver 4.18. One ring of
   12 segments of 16 ms; only the number of segments written ahead changes (12, or 3 with a low latency program), so
   the hardware does not restart. The volume is per program. 5 s of silence before the hardware is given back.
   Checked in the DMA's ring by the amplitude of each tone: four programs of both sample sizes at 440, 880, 1320 (half
   volume) and 1760 Hz, one leaving; a fifth refused; `ahi.device` unit 0 beside another program; 80 starts and stops
   alone and over another program, without one hardware restart; a full screen shot and a copy of SYS:Libs meanwhile.
   No FIFO error, registers as before once idle.
   **Known limit:** in low latency, 1 late segment in each of two runs with copies to and deletions from RAM: (15 ms
   and more before the task ran). One came with `Delete RAM:... ALL` of SYS:Libs; the other's moment is not known.
   Not proved what holds the CPU (the RAM: handler's priority, or a Forbid()). The 192 ms of the normal modes absorb it.
   Real programs: LumiAMP (a web radio, unit 0) and AmigaAMP (an MP3, unit 1), both HiFi, mixed by the driver and heard
   together; before that, both on unit 0, where AHI mixes them. 10 minutes: 1 late segment in the first 6 (moment and
   cause not known), none since; a segment made in 5.6 ms at worst, 0.31 ms on average with two programs; no clipping in
   the samples read. 4.1's 43.9 ms for one segment did not come back.
   AmigaAMP keeps AHI open (`KeepAHIOpen`): a change of its unit was only taken after it was restarted.
   Other resolutions: an Amiga screen of 640x480 or 1280x720 in front, while two programs play, leaves the TMDS clock at
   148.5 MHz (the picture is scaled). The physical mode is set at boot: `dtoverlay=vc5-hdmi,width=1280,height=720,refresh=60`
   in config.txt gives 74.25 MHz, and the driver sets CTS 74250 by itself: two programs, no late segment, no FIFO error
   (by the counters). Not tried: the other modes; 640x480 at 50 Hz may be under the 25 MHz that hdmi_tmds() accepts.
7. Not done: HDMI1, other rates.
   The display used (AOC C27G42ZE, its EDID read on 2026-12-24): two-channel PCM at 32, 44.1 and 48 kHz, in 16, 20 and
   24 bits, and nothing else.
8. 4.3: the RAM the DMA reaches comes from the device tree (`/memory@0/reg`, kept when `/axi/dma-ranges` maps it one to
   one) instead of a constant taken over from the Pi 4. On the CM5 with 2 GB: 01000000 to 3CE00000 and 42000000 to
   79000000. `RamCheck` had the DMA read 4 KB in each 64 MB of both, which were what the 68k had written (31 places).
   Checked with 4.3: two programs of both latencies, the DMA's view of the ring, 20 quick starts, registers as before,
   unloading. CPU, with LumiAMP in HiFi (4.2): 1.1 % of the 68k by sampling, AHI's mixer included; 1.45 % by
   `fill_total_us`, which counts the tasks that interrupt it.
   **Measuring disturbs:** a call from a remote debugger to the driver's status (it opens the library by name) while the
   driver is being loaded and started gives 1 late segment, 3 times out of 3, and none without it, 3 out of 3. Read the
   counters from memory, at an address taken before, or let `AHITest` print them.
   Read that way, LumiAMP on unit 0 in HiFi with 4.3: 944 s, no late segment, no FIFO error, 1.7 ms for a segment at
   worst, 0.18 ms on average.
9. 4.4: AmigaOS restarted alone. With 4.3, `C:Emu68Reboot DISKFLUSH COLDREBOOT` while `AHITest` plays leaves channel 10
   busy in the next session, CS 01FA000F, CB, SRC and DEST D0D0DEAD (overwritten control blocks), the FIFO enabled: seen
   twice. 4.4 recovered it both times and played, no late segment, no FIFO error. The same reboot while 4.4 plays: channel
   10 and the FIFO idle in the next session (twice: `AHITest`, then LumiAMP
   with the final build). Another program had already replaced `ColdReboot()` there: the chain went through both, and
   unloading the driver put that vector back. While a segment is sent DEST does not read as the FIFO's address
   (7C721604 for 7C72001C), so it cannot tell whose channel it is. Not tried: a real crash, a refused unloading.
10. 4.5, after a review of the whole driver:
    - The interrupt server takes the DMA's position from CB (`dma40_passed()`). Counting interrupts loses a segment when
      one is held off for longer than 16 ms, since INT is one flag. New counters: `missed`, `irq_gap_us`.
    - A fault while programs play starts the hardware again, once: they had no way to know that nobody mixed them.
    - The server no longer sets ACTIVE once `dma_stop()` has begun.
    - A reboot during the start (see `RESETGUARD.md`).
    Emu68 1.1.0-beta.2 of 2026-12-26 (`801354e`), its device tree read on the CM5: every node used here is as before, and
    HDMIProbe finds the same addresses. The DREQ is still the C1 one. RAM is now 01000000 to 38E00000 and 42000000 to
    74000000. New in `/emu68`: `bcm2712-mbox`, not needed. `/emu68/bcm2712-hvs/version` holds the version register.
    Run on the CM5 on 2026-12-26, with that Emu68: `HDMITest IRQ` (188 interrupts, 15965 to 16038 us apart, none missed);
    `RamCheck` (28 places, none wrong); the four modes; two programs of both latencies, `RingCheck` without a
    difference; seven real stops, each after five quick starts for six of them; idle registers as before; unloading. No
    FIFO error, no fault. A segment is made in 0.14 to 0.15 ms on average with one program (`AHITest`).
    **No interrupt was ever missed**, 16264 us at most between two under load: the shift was possible, not seen.
    **Low latency and RAM: explained.** Copies and deletions of SYS:Libs (24 MB, 139 files) in RAM: give 1 late segment a
    round, 5 out of 5 with 4.4 and with 4.5. Copies alone: none. Deletions alone: 3 for 3. The same with the driver's
    process at priority 11 instead of 5: none for 3, the task woken after 0.5 ms at worst instead of 12.6. So the RAM:
    handler, at priority 10, keeps the CPU; it is not a Forbid(). The 192 ms modes had none.
    Transfers of 8 MB to RAM: by rxnet do the same: 5 and 6 late segments in 9 s at priority 5, none twice at 11, and the
    transfers take as long. **The priority is 11 since then.** AHI has no setting for it.
    Not tried: a cold reboot, a real program, the restart after a fault.

## Settled, and still to test

- DREQ 12 is confirmed: the FIFO paced the DMA at exactly 48 kHz. The IEC958 tags are
  Linux's (B 8, M 2, W 4) and AUDIO_PACKET bits 10-13 hold the B tag; the BCM2711 driver used `F` in both places.
- Cache flushes: DMA reads physical RAM. 68k and physical addresses are equal in the RAM of the device
  tree, which is where the buffers are taken (step 8).
- C1 silicon (no such board here).
11. 4.6: Emu68 26.0 (`bbed838`). Its commit 9147b82 rewrites the "ranges" of `/soc@107c000000`: 7C000000 is now at 0:F4000000,
    the 68k address, where it was at 10:7C000000, the CPU's. No window of `/emu68/bcm2712-mmio` holds that one, so 4.5 found no
    register and refused to start. `window_cpu()` takes it back to the CPU's address, which the DMA's destination needs, and the
    rest is as before. `/axi` (the DMA) has not changed.
    Run on the CM5 on 2026-12-27 with Emu68 26.0, before the version number changed: `AHITest` in `001F0510` for 3 s, 189
    interrupts, none missed, no late segment, no FIFO error; an internet radio in LumiAMP, heard. The `HDMIProbe` of 4.5 says
    "HDMI0 registers" there. Not tried: the other modes, an older Emu68 (its address is left as it is, by the host test).
