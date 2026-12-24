# SPDX-License-Identifier: MPL-2.0
"""Writes the audio mode file of emu68hdmi5.audio (AHI's IFF AHIM form): modefile.py <file>"""
import struct
import sys

DRIVER = b"emu68hdmi5"  # DEVS:AHI/<this>.audio
AUDIO_ID, VOLUME, PANNING, STEREO, HIFI = 0x80000064, 0x80000067, 0x80000068, 0x80000069, 0x8000006A
NAME = 0x8000806D  # its value is an offset into the chunk, which AHI turns into an address

MODES = [  # the last two digits choose the ring in driver.c, mode_geometry()
    (0x001F0510, 0, b"Pi5 HDMI:16 bit stereo 48 kHz"),
    (0x001F0511, 1, b"Pi5 HDMI:HiFi 24 bit stereo 48 kHz"),
    (0x001F0512, 0, b"Pi5 HDMI:16 bit stereo 48 kHz (low latency)"),
    (0x001F0513, 1, b"Pi5 HDMI:HiFi 24 bit stereo 48 kHz (low latency)"),
]


def chunk(kind, data):
    return kind + struct.pack(">I", len(data)) + data + b"\0" * (len(data) & 1)


def mode(audio_id, hifi, name):
    tags = [(AUDIO_ID, audio_id), (VOLUME, 1), (PANNING, 1), (STEREO, 1), (HIFI, hifi)]
    tags.append((NAME, (len(tags) + 1) * 8 + 4))  # after the tags and TAG_DONE
    return chunk(b"AUDM", b"".join(struct.pack(">II", *t) for t in tags) + struct.pack(">I", 0) + name + b"\0")


with open(sys.argv[1], "wb") as f:
    f.write(chunk(b"FORM", b"AHIM" + chunk(b"AUDN", DRIVER + b"\0") + b"".join(mode(*m) for m in MODES)))
