# GBUC — Gamebuino Classic (GBUC) libretro core
#
# MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
# See LICENSE, NOTICE, THIRD-PARTY.md.
#
# plan.md §8 build contract:
#   host:  make -j$(nproc)            -> build/gbuc_libretro.so (+ tests/smoke when it exists)
#   cross: ./build.sh tg5040          -> build/cross/tg5040/gbuc_libretro.so + §8 audits
#   gates: -Wall -Wextra with zero warnings; libc+libm only; no GPL code (§4)
#
# Flags: CFLAGS/CC/LDFLAGS use ?= so a command line can override them; pass extra
# flags through EXTRA_CFLAGS so the warning set survives an override.

NAME      := gbuc
TAG       := GBUC
BUILDDIR  ?= build
OBJDIR    := $(BUILDDIR)/obj
TARGET    := $(BUILDDIR)/$(NAME)_libretro.so

CC        ?= cc
STD       ?= -std=c11
WARN      ?= -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes \
            -Wnested-externs -Wcast-align -Wpointer-arith -Wwrite-strings
CFLAGS    ?= -O2 -g $(STD) $(WARN) -D_GNU_SOURCE -fPIC -MMD -MP -Isrc -Ibios
CFLAGS    += $(EXTRA_CFLAGS) $(GBUC_EXTRA_CFLAGS)   # GBUC_EXTRA_CFLAGS: device-experiment knobs, e.g. -DGBUC_SEED_F1=1 (plan2-port §F14 addendum 6)
LDFLAGS   ?= -shared -Wl,-O1
LDLIBS    ?= -lm

SRCS      := $(notdir $(wildcard src/*.c))
OBJS      := $(patsubst %.c,$(OBJDIR)/%.o,$(SRCS))
DEPS      := $(OBJS:.o=.d)
SMOKE_C   := tests/smoke.c
SMOKE_OBJS:= $(filter-out $(OBJDIR)/libretro.o,$(OBJS))
IHTEST_C  := tests/ihex_test.c
HOSTVIEW_C := tests/hostview.c

.PHONY: all libretro smoke hostview audit cross_all tg5040 tg5050 h700 my355 clean distclean

all: $(TARGET) $(if $(wildcard $(SMOKE_C)),tests/smoke,)

# name used by the plan.md §8 cross-build snippet
libretro: $(TARGET)

$(TARGET): $(OBJS) | $(BUILDDIR)
	$(CC) $(OBJS) $(LDFLAGS) $(LDLIBS) -o $@

$(OBJDIR)/%.o: src/%.c | $(OBJDIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILDDIR) $(OBJDIR):
	mkdir -p $@

# Headless harness (plan.md §10.1). Built only once tests/smoke.c exists (M1).
ifneq ($(wildcard $(SMOKE_C)),)
all: tests/smoke
tests/smoke: $(SMOKE_C) $(SMOKE_OBJS) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ $(SMOKE_C) $(SMOKE_OBJS) $(LDLIBS)
endif

# Intel HEX loader unit test (plan.md §6.1). Only ihex.o: the loader has no
# dependencies beyond libc, which is the point of keeping it engine-agnostic.
ifneq ($(wildcard $(IHTEST_C)),)
all: tests/ihex_test
tests/ihex_test: $(IHTEST_C) $(OBJDIR)/ihex.o | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ $(IHTEST_C) $(OBJDIR)/ihex.o $(LDLIBS)
endif

# CPU engine self-check (plan.md §6.2, T12). Links the whole engine plus
# ihex.o (the corpus stage loads real games through the §6.1 loader).
ifneq ($(wildcard tests/cpu_test.c),)
all: tests/cpu_test
tests/cpu_test: tests/cpu_test.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/cpu_test.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Board glue self-check (plan.md §6.3 ioport + pull-ups/R5, §6.9 input mapping,
# §5 frame budget). Whole engine minus the libretro glue, like cpu_test.
ifneq ($(wildcard tests/board_test.c),)
all: tests/board_test
tests/board_test: tests/board_test.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/board_test.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# PCD8544 panel self-check (plan.md §6.4 command/addressing/composition, the §2
# RST/CE/DC lines, the §6.2 SPI wiring through board.c and the §9 M1 "1-bit
# picture" bar on the corpus). Whole engine minus the libretro glue.
ifneq ($(wildcard tests/lcd_test.c),)
all: tests/lcd_test
tests/lcd_test: tests/lcd_test.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/lcd_test.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Read-only SD card model unit stage (plan2-port §4 P4b, tests/sd_test.c): drives
# src/sd.c through gbuc_sd_mosi() on a real ctx + SPI model — CS gate, response queue,
# command decoder, image read, MISO publisher — with no CPU and no game. Gate member.
ifneq ($(wildcard tests/sd_test.c),)
all: tests/sd_test
tests/sd_test: tests/sd_test.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/sd_test.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# TWI/I2C master unit stage (plan.md §12 OD-28, tests/twi_test.c): the Table 20-7 answers with no
# subscriber, the self-clearing TWSTA/TWSTO the B-Rally Wire loop polls, the TWSR ownership split,
# the TWI vector through src/cpu.c's row, and the GBUC_TWI = 0 side (plain storage, the pin F22
# measures). Gate member; the other knob side is `rm -rf build/obj && make
# EXTRA_CFLAGS=-DGBUC_TWI=0 tests/twi_test`.
ifneq ($(wildcard tests/twi_test.c),)
all: tests/twi_test
tests/twi_test: tests/twi_test.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/twi_test.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# The generated header is checked in (the cross image has no avr binutils, plan.md §8), and it is
# regenerable from the source we ship: the rule below is how a change to bios/gbuc_boot_shim.S becomes
# the bytes src/board.c installs.
src/boot_shim_bytes.h: bios/gbuc_boot_shim.S bios/gen-boot-shim.sh
	./bios/gen-boot-shim.sh

# Self-programming unit stage (plan.md §12 OD-26, tests/spm_test.c): our own boot-section routine
# (bios/) executed by the engine's SPM model on a synthetic app — page erase/load/commit, the 4.6 ms
# stall, the privilege, the SPMEE rule and the 4-cycle self-timeout. Gate member.
ifneq ($(wildcard tests/spm_test.c),)
all: tests/spm_test
tests/spm_test: tests/spm_test.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) src/boot_shim_bytes.h | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/spm_test.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only SD session census probe (tests/probe_sdcensus.c): per PB2-CS session, the
# SPDR bytes the card model and the panel each heard on the one SPI bus. Outside `all`,
# never a gate.
ifneq ($(wildcard tests/probe_sdcensus.c),)
tests/probe_sdcensus: tests/probe_sdcensus.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_sdcensus.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only halt trace probe (NOT part of `all`, never a gate): runs the board on
# one .hex and prints the last N steps (PC/opcode/SP/SREG), register and timer
# state, or a full trace (`trace` as argv[4]) / state dumps at given PCs. This is
# how the T15 stack-layout and interrupt-vector bugs were found; it is the only
# tool that shows the engine's per-instruction behaviour. Kept out of the gates so
# a probe can never weaken one.
ifneq ($(wildcard tests/probe_halt.c),)
tests/probe_halt: tests/probe_halt.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_halt.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only stall probe (tests/probe_stall.c): finds a guest busy-wait the same way
# probe_halt found the stack-layout bug, for the freeze shape (panel frozen, CPU
# healthy) that src/diag.c reports from a device log. Outside `all`, never a gate.
ifneq ($(wildcard tests/probe_stall.c),)
tests/probe_stall: tests/probe_stall.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_stall.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only drawing-call probe (tests/probe_draw.c): the braverats freeze is not a
# register busy-wait (no halt, no stall counters), the PC sits in the library's
# drawPixel/line-fill code, so the question is what the guest is drawing and with
# which arguments. Traces calls at guest PCs given on the command line. Outside
# `all`, never a gate.
ifneq ($(wildcard tests/probe_draw.c),)
tests/probe_draw: tests/probe_draw.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_draw.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only panel-mode stream probe (tests/probe_panelstream.c): which byte decides the
# panel MODE at the end of each frame. The owner's 101STARS device report ("empty screen,
# blinking every 5 s", gbuc_loader=shim) is a one-frame mode flip inside a long blank
# stretch (doc/device-logs/GBUC-2026-11-26-101stars-notitle-new-emu2.txt: 505 blank rows,
# 2 normal rows). Reads struct gbuc_lcd's own P0.6 census counters per frame, so it adds no
# engine API. Outside `all`, never a gate.
ifneq ($(wildcard tests/probe_panelstream.c),)
tests/probe_panelstream: tests/probe_panelstream.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_panelstream.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only frame-buffer store probe (tests/probe_fbwatch.c): §F14's content axis. The golden
# twin golden_trace.js --streambytes=1 locates the panel page in SRAM 0x50D and --frange names
# its writers, so this samples the same range after every step here and prints the store count,
# the writer PCs and the first (addr,old>new,pc) triples. Outside `all`, never a gate.
ifneq ($(wildcard tests/probe_fbwatch.c),)
tests/probe_fbwatch: tests/probe_fbwatch.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_fbwatch.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only LCD control-line probe (tests/probe_lcdpins.c): the a2k shape - CPU
# healthy, MOSI bytes sent, every one of them dropped by src/lcd.c's CE gate.
# Traces every PORTC/DDRC/PORTB/SPDR/SPSR/SPCR write with its PC plus the panel's
# line state, so the guest's CS toggles can be named with avr-objdump. Outside
# `all`, never a gate.
ifneq ($(wildcard tests/probe_lcdpins.c),)
tests/probe_lcdpins: tests/probe_lcdpins.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_lcdpins.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only interrupt census probe (tests/probe_irq.c): which source takes a vector, on
# which flag/enable bytes, and what the timer wiring is at that instant - the shape of
# 101STARS.HEX (frames with 276/772 interrupts, then a vector landing in __bad_interrupt
# = `jmp 0`). Census + register writes only, no engine API. Outside `all`, never a gate.
ifneq ($(wildcard tests/probe_irq.c),)
tests/probe_irq: tests/probe_irq.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_irq.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only step-batch speed/fidelity probe (tests/probe_batchspeed.c): plan.md §12 OD-9 (b)
# asks WHICH batch value to ship; the §6.10 menu carries only 1/8/32/64 (src/options.c's
# batch_n[] rejects anything else) and tests/probe_restart never enters the batched path, so
# this probe is the only instrument that measures the curve at 1..256 on the board path.
# Outside `all`, never a gate.
ifneq ($(wildcard tests/probe_batchspeed.c),)
tests/probe_batchspeed: tests/probe_batchspeed.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_batchspeed.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only reset-vector probe (tests/probe_restart.c): the blocks.hex symptom -
# title shown, press A, blink, title again (doc/device-logs/GBUC-blocks.txt) - is
# the boot sequence running twice, so the CPU reached PC 0. This probe names the
# instruction and the SP/stack words behind every landing in the reset/vector
# area, which is the same mechanism as the stage-8 PC=0x3FFE halts. Outside
# `all`, never a gate.
ifneq ($(wildcard tests/probe_restart.c),)
tests/probe_restart: tests/probe_restart.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_restart.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only decode-table cross-check probe (tests/probe_table.c): compares the engine's
# table row (mnemonic + size) for every word of a block against a binutils disassembly
# of the same words (tests/expected9.inc, from avr-as ".word" + avr-objdump -d). The
# 0x9000..0x9FFF block is where LDS/STS, ld/st, LPM, PUSH/POP and the ".word" holes
# overlap. Outside `all`, never a gate.
ifneq ($(wildcard tests/probe_table.c),)
tests/probe_table: tests/probe_table.c tests/expected9.inc $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_table.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only single-instruction probe (tests/probe_instr.c): runs hand-built words from
# a 64-word flash image with registers/SP pinned, so one instruction's effect on the
# register file and SP is measured, not inferred (the F14 `in r28,SPL` leg). Outside
# `all`, never a gate.
ifneq ($(wildcard tests/probe_instr.c),)
tests/probe_instr: tests/probe_instr.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_instr.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only register-file / SFR-window layout probe (tests/probe_union.c) and
# Arduino pin-table LPM probe (tests/probe_lpm.c): both measure engine addressing,
# both print measurements only. Outside `all`, never a gate.
ifneq ($(wildcard tests/probe_union.c),)
tests/probe_union: tests/probe_union.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_union.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif
ifneq ($(wildcard tests/probe_lpm.c),)
tests/probe_lpm: tests/probe_lpm.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_lpm.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only Timer2/OCR2B sound-path census probe (tests/probe_audio.c): plan2-port
# §4 P3 must be built from the OCR2B write stream, and nothing in src/ has ever
# watched those five registers. Counts the writes, the value distribution, the write
# cadence and the writing PCs per title — and, since P3 unit 1, runs the shipped model
# on every frame of the same run (`--audio=0` is the machine-side A/B) and prints the
# sample range/mean/rms/peak/clip of the stream it produces. Outside `all`, never a gate.
ifneq ($(wildcard tests/probe_audio.c),)
tests/probe_audio: tests/probe_audio.c $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ tests/probe_audio.c \
	    $(filter-out $(OBJDIR)/libretro.o,$(OBJS)) $(LDLIBS)
endif

# Dev-only host preview harness: dlopen the core, render the M0 test card to PPM
# frames, then tools/host-view.sh turns them into an MP4/GIF. NOT part of `all`
# (the default gate surface stays host build + test loop + audits); dlopen-only,
# it does not link the core.
hostview: tests/hostview
tests/hostview: $(HOSTVIEW_C) src/libretro.h | $(BUILDDIR)
	$(CC) $(CFLAGS) -o $@ $(HOSTVIEW_C) $(LDLIBS) -ldl

# §8 audits against the freshly built host object.
# The GLIBC_2.17 symbol gate applies to the tg5040 artifact (build.sh tg5040);
# the host .so is audited with `host`, which reports its symbol versions.
audit: $(TARGET)
	./tools/audit-so.sh $(TARGET) host

# Cross builds (plan.md §8): each target runs ./build.sh <platform>, i.e. the docker toolchain
# image + the GLIBC_2.17 audit. cross_all builds every supported device in one serial run:
# one docker build at a time (the images are GB-sized; -j buys nothing here).
CROSS_TARGETS := tg5040 tg5050 my355 h700

cross_all:
	for p in $(CROSS_TARGETS); do ./build.sh $$p || exit 1; done

tg5040:
	./build.sh tg5040

tg5050:
	./build.sh tg5050

h700:
	./build.sh h700

my355:
	./build.sh my355

clean:
	rm -rf $(BUILDDIR) tests/smoke tests/ihex_test tests/cpu_test tests/board_test \
	       tests/lcd_test tests/sd_test tests/twi_test tests/spm_test tests/hostview tests/probe_halt tests/probe_stall \
	       tests/probe_draw tests/probe_lcdpins tests/probe_union tests/probe_lpm \
	       tests/probe_restart tests/probe_audio tests/probe_batchspeed \
	       tests/probe_sdcensus

distclean: clean
	rm -rf out tests/games

-include $(DEPS)
