# Applix 1616 emulator
CC      ?= cc
BUILD   := build
MUS     := vendor/musashi
SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
SDL_LIBS   := $(shell pkg-config --libs sdl2 2>/dev/null)
ZLIB_CFLAGS := $(shell pkg-config --cflags zlib 2>/dev/null)
ZLIB_LIBS   := $(shell pkg-config --libs zlib 2>/dev/null || echo -lz)

# Musashi is configured from the command line so the vendored sources stay untouched.
MUSFLAGS := -DM68K_EMULATE_010=1 -DM68K_EMULATE_EC020=0 -DM68K_EMULATE_020=0 \
	-DM68K_EMULATE_030=0 -DM68K_EMULATE_040=0 -DM68K_EMULATE_PMMU=0 \
	-DM68K_EMULATE_FC=0 -DM68K_EMULATE_PREFETCH=0 \
	-DM68K_EMULATE_ADDRESS_ERROR=1 -DM68K_EMULATE_INT_ACK=2 \
	'-DM68K_INT_ACK_CALLBACK(A)=cpu_int_ack(A)' \
	-DM68K_EMULATE_RESET=2 '-DM68K_RESET_CALLBACK()=cpu_reset_instr()' \
	-DM68K_INSTRUCTION_HOOK=2 '-DM68K_INSTRUCTION_CALLBACK(pc)=cpu_instr_hook(pc)'

CFLAGS  ?= -O2 -g
LDFLAGS ?=
# The version (tools/version.sh): VERSION, or the git tag and commit.
VERSION := $(shell tools/version.sh)
CFLAGS  += -Wall -Wextra -std=gnu11 $(SDL_CFLAGS) $(ZLIB_CFLAGS) -I$(MUS) -Isrc
MUSCFLAGS := -O2 -g -w -I$(MUS) -include src/musashi_hooks.h $(MUSFLAGS)

SRCS := main bus archive via6522 scc8530 crtc6845 video serial gui leds ledband audio ssdcc ssdcc_z80 wd1772 ncr5380 control bridge crt mouse smartwatch config live hostdir

# The window's settings panel (docs/emulator-design.md, "Front ends"):
# nuklear (vendor/nuklear), or none for a build without one.
PANEL ?= nuklear
SRCS += panel_$(PANEL)
PANEL_OBJS := $(if $(filter nuklear,$(PANEL)),$(BUILD)/nk_impl.o)
OBJS := $(SRCS:%=$(BUILD)/%.o)
MUSOBJS := $(BUILD)/m68kcpu.o $(BUILD)/m68kops.o $(BUILD)/m68kdasm.o $(BUILD)/softfloat.o

all: $(BUILD)/emu1616

# The CRT simulation does per-pixel float work on every changed frame; -O3 makes it about 30% faster.
$(BUILD)/crt.o: CFLAGS += -O3

$(BUILD)/panel_nuklear.o: CFLAGS += -Ivendor/nuklear
$(BUILD)/panel_nuklear.o: src/nk_config.h

# Nuklear itself, without the project's warnings.
$(BUILD)/nk_impl.o: src/nk_impl.c src/nk_config.h Makefile | $(BUILD)
	$(CC) -O2 -g -w $(SDL_CFLAGS) -Ivendor/nuklear -c -o $@ $<

# The SSDCC's Z80 (vendor/z80, superzazu/z80), without the project's warnings.
$(BUILD)/ssdcc_z80.o: CFLAGS += -Ivendor/z80
$(BUILD)/z80.o: vendor/z80/z80.c vendor/z80/z80.h Makefile | $(BUILD)
	$(CC) -O2 -g -w -c -o $@ $<

$(BUILD)/emu1616: $(OBJS) $(MUSOBJS) $(PANEL_OBJS) $(BUILD)/z80.o $(BUILD)/romdata.o $(BUILD)/version.o
	$(CC) $(LDFLAGS) -o $@ $^ $(SDL_LIBS) $(ZLIB_LIBS) -lm

# Rewritten only when the version changes, so it relinks only then.
$(BUILD)/version.c: FORCE | $(BUILD)
	@printf 'const char emu_version[] = "%s";\n' '$(VERSION)' > $@.tmp
	@if cmp -s $@.tmp $@; then rm $@.tmp; else mv $@.tmp $@; fi

$(BUILD)/version.o: $(BUILD)/version.c
	$(CC) -c -o $@ $<

FORCE:
.PHONY: all clean test dist FORCE

# The Linux binary bundle in dist/ (tools/mkdist.sh).
dist:
	tools/mkdist.sh

# The built-in ROM: 1616/OS V4.7x (builtin-rom/README.md), as C arrays made by
# tools/bin2c.
BUILTIN_ROM := builtin-rom/1616_U25H.rom builtin-rom/1616_U26L.rom

$(BUILD)/bin2c: tools/bin2c.c | $(BUILD)
	$(CC) -O2 -o $@ $<

$(BUILD)/romdata.c: $(BUILD)/bin2c $(BUILTIN_ROM)
	$(BUILD)/bin2c builtin_rom_h builtin-rom/1616_U25H.rom > $@.tmp
	$(BUILD)/bin2c builtin_rom_l builtin-rom/1616_U26L.rom >> $@.tmp
	mv $@.tmp $@

$(BUILD)/romdata.o: $(BUILD)/romdata.c
	$(CC) -c -o $@ $<

$(BUILD)/%.o: src/%.c src/emu.h src/config.h src/panel.h Makefile | $(BUILD)
	$(CC) $(CFLAGS) $(MUSFLAGS) -c -o $@ $<

$(BUILD)/m68kmake: $(MUS)/m68kmake.c | $(BUILD)
	$(CC) -w -o $@ $<

$(BUILD)/m68kops.h $(BUILD)/m68kops.c: $(BUILD)/m68kmake $(MUS)/m68k_in.c
	$(BUILD)/m68kmake $(BUILD) $(MUS)/m68k_in.c

$(BUILD)/m68kops.o: $(BUILD)/m68kops.c Makefile
	$(CC) $(MUSCFLAGS) -I$(BUILD) -c -o $@ $<

$(BUILD)/m68kcpu.o: $(MUS)/m68kcpu.c $(BUILD)/m68kops.h Makefile
	$(CC) $(MUSCFLAGS) -I$(BUILD) -c -o $@ $<

$(BUILD)/m68kdasm.o: $(MUS)/m68kdasm.c Makefile
	$(CC) $(MUSCFLAGS) -c -o $@ $<

$(BUILD)/softfloat.o: $(MUS)/softfloat/softfloat.c
	$(CC) $(MUSCFLAGS) -c -o $@ $<

$(BUILD):
	mkdir -p $(BUILD)

clean:
	rm -rf $(BUILD)

# The suite on the built-in V4.7x, then on V4.5a (the reference its screens were
# recorded with) if its ROM halves are in rom/ (not distributed).
test: all
	tests/run.sh
	@if [ -f rom/1616_U25H.rom ] && [ -f rom/1616_U26L.rom ]; then \
		tests/run.sh --rom-h rom/1616_U25H.rom --rom-l rom/1616_U26L.rom; \
	else echo "skip V4.5a reference run (rom/1616_U25H.rom, rom/1616_U26L.rom not present)"; fi

