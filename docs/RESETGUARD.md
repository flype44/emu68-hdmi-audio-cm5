# AmigaOS restarts, the DMA does not

What 4.4 does so that the audio DMA never outlives the AmigaOS session that started it. Tried on 2026-12-24 on a CM5
(D0 silicon), Emu68 1.1.0-beta.2, AmigaOS 3.2.

## Symptom

With 4.3 and before, `ColdReboot()` (for example `C:Emu68Reboot DISKFLUSH COLDREBOOT`) while a program plays:

- the last sounds loop in the new session, without end;
- no program can play through the driver: it finds HDMI0's audio in use and refuses to start;
- only a reset of the whole Pi, or a power cycle, cures it.

## Cause

`ColdReboot()` restarts the 68k alone. The Pi's peripherals are not reset, and the DMA plays a ring of control blocks
that has no end: it needs nobody to go on.

The ring was in memory allocated by the session that is over. The new one takes that memory for free and writes over it.
The DMA then loads whatever is there as its next control block, source and destination included. Read on the CM5 after
such a reboot, on channel 10:

    CS 01fa000f   CB d0d0dead   source ad_d0d0dead   destination ad_d0d0dead

So this is more than a noise: the DMA may write to any address.

Ctrl-Amiga-Amiga is not concerned: under Emu68 it resets the whole Pi (according to `reset_guard.h`, see below; not
tried here).

## Solution

Two independent parts:

1. **Before the reboot**, the driver stops its DMA and puts the HDMI registers back.
2. **When the hardware starts**, the driver first stops a channel left by a previous session. This is for the reboots
   that do not go through `ColdReboot()`, a crash for example.

### Why not `reset_guard`

[`reset_guard`](https://github.com/rondoval/emu68-common/blob/dev-pi5/src/reset_guard.c) (rondoval, emu68-common) does
the first part for any driver. It gave the idea; the code here is our own:

- its second half, a `keyboard.device` reset handler, is for Ctrl-Amiga-Amiga, which needs nothing here;
- it needs other files of its project;
- both replace the vector with `SetFunction()` and go on to the previous one, so drivers with either of them stack.

It remains the better choice if several drivers are to share one piece of code.

## Implementation

### Before the reboot

| | |
|---|---|
| `reboot_hook()`, `driver/driver.c` | puts `reboot_entry` in front of `ColdReboot()` (LVO -726), when the hardware first starts |
| `reboot_entry`, `driver/entry.S` | calls `reboot_prepare()`, then jumps to the previous vector with the caller's registers and stack |
| `reboot_prepare()`, `driver/driver.c` | stops the channel, clears its interrupt, restores the HDMI registers |
| `reboot_unhook()`, `driver/driver.c` | puts the previous vector back when the driver is unloaded |

- `reboot_prepare()` runs in the context of whoever reboots: no `Wait()`, no memory allocation, no DOS. Its waits on the
  hardware are bounded, 100 ms each.
- It runs under `Disable()`: the interrupt server writes ACTIVE to the channel, and would start it again.
- `hw.owned` says what there is to undo: nothing, the channel, or the channel and the audio registers.
- Since 4.5 a reboot during the start is also undone: `rebooting` is tested before the channel is owned, before the
  registers are set and before the DMA starts. If it is set, the process puts the registers back at once. Until 4.4 that
  took 250 ms, and a reset meanwhile left the audio FIFO enabled without a channel, which `audio_recover()` does not undo.
- `rebooting` is set for good: another driver's code may still run before the reset, and nothing must start meanwhile.
- The driver refuses to be unloaded if another program replaced `ColdReboot()` after it, since that program's code jumps
  into ours, or once a reboot has begun.

### When the hardware starts

`audio_recover()` (`src/audio.c`) runs before the driver's other checks. It acts only if all of this is true:

- the driver's process is only starting, and `HDMITest` does not play (it shows a public port while it does): nobody in
  this session owns the audio;
- HDMI0's audio FIFO is enabled all the same;
- exactly one busy channel, among those the device tree leaves to the 68k, has the priorities this driver gives (`FA` in
  bits 16 to 23 of CS): `dma40_left()`, `src/dma40.h`.

It then stops that channel and the audio, and the start goes on as usual. If the channel does not stop, the driver
refuses to start (`HDMI5_STUCK`). If there is a doubt it touches nothing, and the driver refuses as 4.3 did.

**The channel's addresses cannot be used to recognise it.** The first version looked for the FIFO's address in DEST. That
fails twice: DEST is garbage once the control blocks are overwritten, and while a segment is sent it reads further than
the FIFO (`7c721604` for `7c72001c`). The priorities in CS are not loaded from the control blocks: they survive.

`hdmi5_status.recovered` is 1 when a start stopped such a channel. `AHITest` prints it.

## Result

| Test on the CM5 | Channel 10 and the audio FIFO afterwards |
|---|---|
| 4.3, `AHITest` plays, `ColdReboot()` | still busy, control blocks overwritten |
| 4.4 plays in the session after that (twice, the first time with a build before the final one) | recovered; no late segment, no FIFO error |
| 4.4, `AHITest` plays, `ColdReboot()` (build before the final one) | idle |
| 4.4, LumiAMP plays, `ColdReboot()` (final build) | idle |

Also checked with the final build:

- the four modes, two programs at once and ten quick starts: no late segment, no FIFO error;
- stacking: another program had already replaced `ColdReboot()`, and the reboot went through both;
- `Avail FLUSH` unloads the driver, and the previous vector is back.

## Limits

- After a crash the DMA runs, on memory that is not its own, until a program next plays through the driver.
- Recovery assumes one driver at a time on HDMI0's audio. It would stop another one that uses the same priorities.
- If another program's patch refuses the reboot after ours ran, the driver plays nothing more and stays loaded until the
  next one.
- With 4.5, not tried: a cold reboot, while playing or during the start.
- Not tried: a real crash while playing, a refused unloading, two channels left behind.

To repeat the test: play, `C:Emu68Reboot DISKFLUSH COLDREBOOT`, then `HDMIProbe` before anything plays. All the channels
must be idle, and the audio FIFO too.
