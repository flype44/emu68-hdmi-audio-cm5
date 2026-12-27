emu68hdmi5.audio 4.6 (27.12.2026)
=================================

AHI driver for the HDMI output of the Raspberry Pi 5 and Compute Module 5,
for a PiStorm under Emu68 and AmigaOS 3.x.

It needs: a recent Emu68 (/emu68/bcm2712-mmio in its device tree),
gic400.library, AHI 4 or later (tried with AHI 6.6 only), a display with
sound on HDMI0.

INSTALLATION, from a Shell, in this drawer

  Copy Devs/AHI/emu68hdmi5.audio DEVS:AHI/
  Copy Devs/AudioModes/EMU68HDMI5 DEVS:AudioModes/
  AddAudioModes DEVS:AudioModes/EMU68HDMI5

Then choose a "Pi5 HDMI" mode for the units in AHI's preferences. Give a
unit more than one channel if several programs play on it.

To replace an older version: quit the programs that use AHI and wait 5
seconds first, then after the copy: Avail FLUSH (or reboot).

MODES, all 48 kHz stereo

  001F0510  16 bit                192 ms of latency
  001F0511  HiFi 24 bit           192 ms
  001F0512  16 bit, low latency    48 ms, for games
  001F0513  HiFi, low latency      48 ms

Up to four programs play at once. No sound if the display is driven in DVI
mode, nor on HDMI1.

REMOVAL

  Choose other modes in AHI's preferences, then delete
  DEVS:AHI/emu68hdmi5.audio and DEVS:AudioModes/EMU68HDMI5, and reboot.

With Emu68 26.0, version 4.6 or later is needed: an older one plays nothing.

Tried on one machine only (CM5, 2 GB, D0 silicon).
Licence: Mozilla Public License 2.0, see LICENSE.
