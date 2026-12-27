# emu68hdmi5.audio

AHI driver for the HDMI output of the Raspberry Pi 5 and Compute Module 5 (BCM2712), for a PiStorm under Emu68 and
AmigaOS 3.x. Version 4.6 (27.12.2026).

| Audio ID | Mode | Latency |
|---|---|---|
| `001F0510` | 16 bit stereo 48 kHz | 192 ms |
| `001F0511` | HiFi 24 bit stereo 48 kHz | 192 ms |
| `001F0512` | 16 bit stereo 48 kHz (low latency) | 48 ms |
| `001F0513` | HiFi 24 bit stereo 48 kHz (low latency) | 48 ms |

- HDMI0 only, 48 kHz only, no recording. No sound in DVI mode: the driver refuses to start.
- Up to four programs play at once, each with its own mode and volume; the sum is clipped. While a low latency one
  plays, all of them have 48 ms. Programs on the same AHI unit count as one here: AHI mixes them, on the unit's
  channels, so the unit needs more than one.
- 5 seconds of silence are played after the last program stops. The hardware is given back after that.
- About 1 to 1.5 % of the 68k for one program in HiFi on a CM5, AHI's mixing included.

It needs: an Emu68 with `/emu68/bcm2712-mmio` in its device tree, `devicetree.resource`, `gic400.library`, AHI 4 or
later. It does not use `mailbox.resource`.

## Install

    copy dist/Devs/AHI/emu68hdmi5.audio DEVS:AHI/
    copy dist/Devs/AudioModes/EMU68HDMI5 DEVS:AudioModes/
    AddAudioModes DEVS:AudioModes/EMU68HDMI5

Then choose a "Pi5 HDMI" mode in AHI's preferences. To replace a loaded driver: quit the programs that use AHI (some
keep it open while stopped), wait 5 seconds, copy the file, `Avail FLUSH`. `Version emu68hdmi5.audio` tells which one
is in memory.

## State

Tried on one machine only: CM5 with D0 silicon and 2 GB, PiStorm32-lite, Emu68 1.1.0-beta.2 (up to 4.5) and 26.0 (4.6),
AmigaOS 3.2, AHI 6.6.

| | |
|---|---|
| Heard | the test tones at 1080p60; LumiAMP alone; LumiAMP and AmigaAMP together on one unit and on two (4.2); 720p60 (4.2); an internet radio in LumiAMP with Emu68 26.0 (4.6) |
| Checked by counters and by the DMA's data | four programs at once, a fifth refused, both latencies mixed, 80 quick starts and stops (4.2); two programs, 20 starts, unloading (4.3); a cold reboot while playing (4.4); the four modes, two programs, seven hardware stops, unloading (4.5); `001F0510` with Emu68 26.0 (4.6) |
| Not tried | with 4.6: the other modes under Emu68 26.0, an older Emu68; since 4.5: a cold reboot, the restart after a fault; a game, playback for hours, C1 silicon, a Pi 5, more than 2 GB, HDMI1, other physical modes than 1080p60 and 720p60, AHI 4 and 5 |

Known problems:

- Up to 4.5, the driver refuses to start with Emu68 26.0 ("HDMI0 registers"): the "ranges" of the SoC bus changed there. Fixed
  in 4.6 (`docs/STUDY.md`, step 11).
- Up to 4.3, `ColdReboot()` while a program plays leaves the DMA running in the next AmigaOS session: the last sounds
  loop, the DMA follows overwritten memory, and the driver refuses to start. Fixed in 4.4. After a crash the DMA still
  runs until the next program plays.
- Up to 4.4, an interrupt held off for more than 16 ms left the driver one segment behind the DMA until the hardware was
  given back, and `late` did not show it. Since 4.5 the position comes from the DMA itself, and `missed` counts them.
- After a DMA fault the hardware is started again once (4.5). After a second one the programs are silent, and one that
  waits for AHI can wait for ever, until any program starts to play.
- Up to 4.4, low latency missed a segment (a glitch) at each large deletion in `RAM:`: its handler has priority 10, the
  driver's process had 5. It has 11 since 4.5 (`docs/STUDY.md`, step 10). The other modes were not affected.
- One late segment per session was counted with LumiAMP (4.2). Not seen with 4.3 in 15 minutes, read without disturbing
  the driver: probably caused by the measurement (see `docs/STUDY.md`, step 8), not proved.
- Once, with 4.1, programs were silent although registers and data were right; a reboot cured it. The suspect is the
  80 starts and stops made just before, each of which cut the audio packets. Since 4.2 they no longer do.
- 640x480 at 50 Hz may have a TMDS clock under the 25 MHz that `hdmi_tmds()` accepts: the driver would refuse.

Next, in no fixed order: a game in low latency, a long run, HDMI1, other sample rates.

## Build

From WSL or Linux, with bebbo's m68k-amigaos-gcc and its `sfdc` in `~/amiga-gcc` (`make AMIGA=<bin directory>`
otherwise), Python 3, and the host's `cc` for the tests:

    make            # everything, in build/
    make test       # the pure headers on the host, with the address and undefined behaviour sanitizers
    make dist       # the tests, then dist/: the installation tree, kept in git. Run it after a change of the driver

Built with gcc 6.5.0b 250215183648. The Makefile's `-fno-peephole2` and `-fno-if-conversion` avoid wrong code from
that build: keep them. For the same reason the flag arguments of `driver_start()` and `driver_stop()` are `volatile`.

## Layout

| | |
|---|---|
| `src/board.[ch]` | every address, DMA channel, interrupt and RAM block, from the device tree; `reg_read()`, `reg_write()` |
| `src/audio.[ch]` | HDMI audio registers (save, set up, restore), DMA channel, interrupt server, `dma_alloc()` |
| `src/hdmi.h` `dma40.h` `window.h` `iec958.h` `tone.h` | pure C, tested on the host: register values, control blocks, address translation, sample words, test tone |
| `driver/driver.c` | the AHI side: clients, the playing process, the library |
| `driver/pcm.h` `ring.h` | pure C, tested on the host: mixing and packing, how far ahead to write |
| `driver/status.h` | the driver's counters and fault codes |
| `driver/entry.S` `runtime.c` | AHI's register calls to C; the few C library functions needed |
| `driver/modefile.py` | makes the `DEVS:AudioModes` file |
| `tests/core_test.c` | the host tests |
| `dist/` | made by `make dist`, never edited; its text is `packaging/README.txt` |
| `sdk/` | headers of others, see Licence |
| `docs/STUDY.md` | hardware facts, traps, measurements, and the history of each step |
| `docs/RESETGUARD.md` | why the DMA outlived a reboot of AmigaOS, and what 4.4 does about it |

How it plays: the first `AHIsub_Start()` creates a process that takes a free DMA channel and starts an endless ring of
12 segments of 16 ms. The channel interrupts after each segment; the process mixes the clients into the next one. Only
the number of segments written ahead changes (12, or 3 with a low latency client): the hardware does not restart.

AmigaOS can restart without the Pi. Two things keep the DMA from outliving it: the first start of the hardware puts
`reboot_entry` (`entry.S`) in front of `ColdReboot()`, which stops the DMA and restores the registers; and each start
first stops a channel left playing by a session that crashed (`audio_recover()`: HDMI0's audio runs without an owner,
and one busy channel has the driver's priorities; its other registers cannot be trusted). So one
driver at a time may use HDMI0's audio; `HDMITest` shows a public port while it plays, to be left alone. The driver stays
in memory if another program replaced `ColdReboot()` after it. Ctrl-Amiga-Amiga resets the whole Pi: nothing to do.

## Tools

- `HDMIProbe`: the hardware's state, read only. Its `HDMI1` switch was never tried: reading a block without its clock
  may hang the machine.
- `HDMITest [IRQ] [TREEDREQ]`: a tone without AHI. It refuses while the driver holds the hardware. `TREEDREQ` was never
  tried.
- `AHITest [MODE=<id>] [SECONDS=<n>] [VOLUME=<percent>] [REPEAT=<n>] [FREQ=<48000: 440 Hz>]`: a tone through AHI, then
  the driver's counters. Run several at once to test the mixing.
- `AHIUnitTest [UNIT] [PRI=<n>]`: the tone written to an `ahi.device` unit, as players do.
- `RingCheck`: while the driver plays, whether the DMA sees what the 68k wrote.
- `RamCheck`: whether the DMA reads all the RAM of the device tree at its 68k address.

A change is checked with: `make test`; `AHITest` in the four modes, with `late`, `FIFO errors` and `fault` at 0; two
`AHITest` at once with different `FREQ`; `HDMIProbe` 6 seconds later (DMA channels idle, audio FIFO idle);
`Avail FLUSH` unloads the driver. Counters do not prove that it is heard: someone has to listen.

## Rules for a change

- Addresses come from the device tree, never from a constant, and never through `mailbox.resource`.
- The device tree is wrong in one place: it gives DREQ 10 for HDMI0, and D0 silicon needs 12. `hdmi_dreq()` chooses by
  the silicon. The `status` of the HDMI nodes says `disabled` on a working output: do not test it.
- Peripheral registers are little-endian. Never read `MAI_DATA`.
- Packet slot 4 belongs to the firmware's SPD infoframe: it is borrowed, saved and restored.
- The interrupt is level triggered: the server must clear it, or the machine hangs.
- The process has priority 11 since 4.5, above the `RAM:` handler's 10 (`docs/STUDY.md`, step 10); games were not tried with it.
- Opening the driver to read its counters while it starts causes a late segment by itself.
- On the CM5, `ColdReboot()` hung once with this Emu68; `C:Emu68Reboot DISKFLUSH COLDREBOOT` worked each time on
  2026-12-24. `config.txt` is only read again after a full reset or a power cycle.

## Licence

MPL-2.0, as Emu68: see `LICENSE`. In `sdk/`, gic400.library's and devicetree.resource's interfaces are MPL-2.0 too (Michal
Schulz and contributors); the AHI headers are (C) Martin Blom, from the AHI developer kit, under their own terms.

The code is new. Mixing several programs in the driver is an idea of arczi84's emu68-hdmi-audio 4.18, the driver for the
Pi 4, which is GPL-3.0-or-later: do not copy code from it, nor from Linux, into this one.
