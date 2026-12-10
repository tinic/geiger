# Geiger, a sampling profiler for AmigaOS/m68k.
#
#   make                      Geiger, geigerspin and libgeiger.a in build/
#   make CROSS=/opt/amiga/bin/m68k-amigaos-
#
# Needs only an m68k-amigaos toolchain with libnix and the NDK headers, such as
# the AmigaPorts one (github.com/AmigaPorts/m68k-amigaos-gcc).  One binary runs
# on every CPU from the 68000 to the 68060: vector.S hand-encodes MOVEC so it
# assembles for the 68000, and the sampler reads the CPU at run time.
#
# SPDX-License-Identifier: MIT

CROSS   ?= m68k-amigaos-
CC      := $(CROSS)gcc
AR      := $(CROSS)ar
STRIP   := $(CROSS)strip
B       := build

CPU     ?= -m68000
CFLAGS  ?= -Os
CFLAGS  += $(CPU) -noixemul -Wall -Wextra
# The integer-only printf family, when this toolchain's libnix has it.
HAVE_SNIPRINTF := $(shell printf '\043include <stdio.h>\nint main(void){char b[4];return sniprintf(b,4,"x");}\n' | \
	$(CC) -noixemul -Werror=implicit-function-declaration -x c - -o /dev/null 2>/dev/null && echo yes)
CFLAGS  += $(if $(HAVE_SNIPRINTF),-DGEIGER_HAVE_SNIPRINTF)
ASFLAGS := $(CPU)
# --gc-sections is required for correctness, not size.  The toolchain's crt0.o
# and libc.a carry DWARF, ld's amiga backend gives every .debug_* section a
# loadable hunk, and an executable that has one comes out with no HUNK_RELOC32:
# LoadSeg() relocates nothing and the program jumps into low memory before
# main().  -Wl,-s does not prevent it; --gc-sections does.
LDFLAGS += $(CPU) -noixemul -Wl,--gc-sections

LIB_OBJ := $(B)/obj/sampler.o $(B)/obj/vector.o

all: $(B)/Geiger $(B)/geigerspin $(B)/geigerexit $(B)/geigerchain $(B)/geigerchain-nofp $(B)/geigerstate $(B)/geigerburn $(B)/geigerwide $(B)/libgeiger.a

$(B)/obj/%.o: src/%.c src/sampler.h src/symbols.h src/compat.h | $(B)/obj
	$(CC) $(CFLAGS) -c $< -o $@
$(B)/obj/%.o: src/%.S | $(B)/obj
	$(CC) $(ASFLAGS) -c $< -o $@
$(B)/obj/geigerspin.o: test/geigerspin.c | $(B)/obj
	$(CC) $(CFLAGS) -c $< -o $@
# Frame pointers and no inlining: the chains are what is being tested.
$(B)/obj/geigerchain.o: test/geigerchain.c | $(B)/obj
	$(CC) $(CFLAGS) -O1 -fno-omit-frame-pointer -fno-inline -fno-optimize-sibling-calls -c $< -o $@
# The same chains with no frame pointer, as release builds are: CALLSCAN= has
# to find them without one.
$(B)/obj/geigerchain-nofp.o: test/geigerchain.c | $(B)/obj
	$(CC) $(CFLAGS) -O1 -fomit-frame-pointer -fno-inline -fno-optimize-sibling-calls -c $< -o $@
$(B)/obj/geigerwide.o: test/geigerwide.c | $(B)/obj
	$(CC) $(CFLAGS) -c $< -o $@
$(B)/obj/geigerburn.o: test/geigerburn.c | $(B)/obj
	$(CC) $(CFLAGS) -c $< -o $@
$(B)/obj/geigerstate.o: test/geigerstate.c | $(B)/obj
	$(CC) $(CFLAGS) -c $< -o $@
$(B)/obj/geigerexit.o: test/geigerexit.c | $(B)/obj
	$(CC) $(CFLAGS) -c $< -o $@
$(B)/obj/geigerspin_s.o: test/geigerspin.S | $(B)/obj
	$(CC) $(ASFLAGS) -c $< -o $@

$(B)/libgeiger.a: $(LIB_OBJ)
	$(AR) rcs $@.new $^ && mv $@.new $@

# Each program keeps its symbols and its linker map: geiger-report needs both,
# and geigerspin is the program the self-test resolves.
$(B)/Geiger: $(B)/obj/geiger.o $(B)/obj/symbols.o $(B)/libgeiger.a
	$(CC) $(LDFLAGS) -Wl,-Map=$@.map -o $@ $(B)/obj/geiger.o $(B)/obj/symbols.o -L$(B) -lgeiger
$(B)/geigerspin: $(B)/obj/geigerspin.o $(B)/obj/geigerspin_s.o
	$(CC) $(LDFLAGS) -Wl,-Map=$@.map -o $@ $^
$(B)/geigerchain: $(B)/obj/geigerchain.o
	$(CC) $(LDFLAGS) -Wl,-Map=$@.map -o $@ $^
$(B)/geigerchain-nofp: $(B)/obj/geigerchain-nofp.o
	$(CC) $(LDFLAGS) -Wl,-Map=$@.map -o $@ $^
$(B)/geigerwide: $(B)/obj/geigerwide.o
	$(CC) $(LDFLAGS) -Wl,-Map=$@.map -o $@ $^
$(B)/geigerburn: $(B)/obj/geigerburn.o
	$(CC) $(LDFLAGS) -Wl,-Map=$@.map -o $@ $^
$(B)/geigerstate: $(B)/obj/geigerstate.o
	$(CC) $(LDFLAGS) -Wl,-Map=$@.map -o $@ $^
$(B)/geigerexit: $(B)/obj/geigerexit.o
	$(CC) $(LDFLAGS) -Wl,-Map=$@.map -o $@ $^

$(B)/obj:
	mkdir -p $@

# The host report against profiles recorded on a real 68060; no Amiga needed.
check:
	NM=$(CROSS)nm test/check-host.sh

clean:
	rm -rf build

.PHONY: all check clean
