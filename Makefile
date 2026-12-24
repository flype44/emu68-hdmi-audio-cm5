# HDMI audio for the BCM2712 (CM5, Pi 5) under Emu68. Built with bebbo's m68k-amigaos-gcc, from WSL.
AMIGA ?= $(HOME)/amiga-gcc/bin
CC = $(AMIGA)/m68k-amigaos-gcc
SFDC = $(AMIGA)/sfdc
# -fno-peephole2, -fno-if-conversion: gcc 6.5.0b 250215183648 merges two clears of different sizes into one
# (wrong bytes cleared), and tests a long long against 0 by its high half only.
CFLAGS = -std=gnu99 -O2 -m68020 -noixemul -fno-peephole2 -fno-if-conversion -Wall -Wextra -Werror \
	-Wno-pointer-sign -Ibuild/include -Isdk/include
GEN = build/include
HEADERS = src/board.h src/hdmi.h src/dma40.h src/window.h src/iec958.h src/tone.h src/audio.h

.PHONY: all test dist clean
all: build/HDMIProbe build/HDMITest build/AHITest build/AHIUnitTest build/RingCheck build/RamCheck \
	build/emu68hdmi5.audio build/EMU68HDMI5

build/HDMIProbe: src/probe.c src/board.c $(HEADERS) $(GEN)/proto/devicetree.h
	$(CC) $(CFLAGS) src/probe.c src/board.c -o $@

build/HDMITest: src/test.c src/audio.c src/board.c $(HEADERS) $(GEN)/proto/devicetree.h
	$(CC) $(CFLAGS) src/test.c src/audio.c src/board.c -o $@

build/AHITest: tools/ahitest.c src/tone.h driver/status.h
	mkdir -p build
	$(CC) $(CFLAGS) tools/ahitest.c -o $@

build/AHIUnitTest: tools/unittest.c src/tone.h
	mkdir -p build
	$(CC) $(CFLAGS) tools/unittest.c -o $@

build/RingCheck: tools/ringcheck.c src/audio.c src/board.c $(HEADERS) $(GEN)/proto/devicetree.h
	$(CC) $(CFLAGS) tools/ringcheck.c src/audio.c src/board.c -o $@

build/RamCheck: tools/ramcheck.c src/audio.c src/board.c $(HEADERS) $(GEN)/proto/devicetree.h
	$(CC) $(CFLAGS) tools/ramcheck.c src/audio.c src/board.c -o $@

# No C library: a driver has no startup code. The loops of runtime.c must not become calls to themselves.
build/emu68hdmi5.audio: driver/entry.S driver/driver.c driver/runtime.c src/audio.c src/board.c driver/pcm.h \
		driver/ring.h driver/status.h $(HEADERS) $(GEN)/proto/devicetree.h
	$(CC) $(CFLAGS) -fno-builtin -fno-tree-loop-distribute-patterns -nostdlib driver/entry.S driver/driver.c \
		driver/runtime.c src/audio.c src/board.c -lgcc -o $@

build/EMU68HDMI5: driver/modefile.py
	mkdir -p build
	python3 driver/modefile.py $@

$(GEN)/proto/devicetree.h: sdk/devicetree_lib.sfd
	mkdir -p $(GEN)/clib $(GEN)/proto $(GEN)/inline
	$(SFDC) $< --mode=clib --output=$(GEN)/clib/devicetree_protos.h
	$(SFDC) $< --mode=macros --output=$(GEN)/inline/devicetree.h
	$(SFDC) $< --mode=proto --output=$@

# What is installed, with the paths it is installed to. Only made when the host tests pass.
dist: test build/emu68hdmi5.audio build/EMU68HDMI5
	rm -rf dist
	mkdir -p dist/Devs/AHI dist/Devs/AudioModes
	cp build/emu68hdmi5.audio dist/Devs/AHI/
	cp build/EMU68HDMI5 dist/Devs/AudioModes/
	cp packaging/README.txt LICENSE dist/

test:
	mkdir -p build
	cc -std=gnu99 -Wall -Wextra -Werror -fsanitize=undefined,address tests/core_test.c -o build/core_test
	./build/core_test

clean:
	rm -rf build
