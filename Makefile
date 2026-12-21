# Applix 1616 emulator
CC      ?= cc
BUILD   := build
MUS     := vendor/musashi
SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
SDL_LIBS   := $(shell pkg-config --libs sdl2 2>/dev/null)

# Musashi is configured from the command line so the vendored sources stay untouched.
MUSFLAGS := -DM68K_EMULATE_010=1 -DM68K_EMULATE_EC020=0 -DM68K_EMULATE_020=0 \
	-DM68K_EMULATE_030=0 -DM68K_EMULATE_040=0 -DM68K_EMULATE_PMMU=0 \
	-DM68K_EMULATE_FC=0 -DM68K_EMULATE_PREFETCH=0 \
	-DM68K_EMULATE_ADDRESS_ERROR=1 -DM68K_EMULATE_INT_ACK=2 \
	'-DM68K_INT_ACK_CALLBACK(A)=cpu_int_ack(A)' \
	-DM68K_EMULATE_RESET=2 '-DM68K_RESET_CALLBACK()=cpu_reset_instr()' \
	-DM68K_INSTRUCTION_HOOK=2 '-DM68K_INSTRUCTION_CALLBACK(pc)=cpu_instr_hook(pc)'

CFLAGS  ?= -O2 -g
CFLAGS  += -Wall -Wextra -std=gnu11 $(SDL_CFLAGS) -I$(MUS) -Isrc
MUSCFLAGS := -O2 -g -w -I$(MUS) -include src/musashi_hooks.h $(MUSFLAGS)

SRCS := main bus via6522 scc8530 crtc6845 video serial gui audio ssdcc ncr5380 control crt mouse smartwatch
OBJS := $(SRCS:%=$(BUILD)/%.o)
MUSOBJS := $(BUILD)/m68kcpu.o $(BUILD)/m68kops.o $(BUILD)/m68kdasm.o $(BUILD)/softfloat.o

all: $(BUILD)/emu1616

# The CRT simulation does per-pixel float work on every changed frame; -O3 makes it about 30% faster.
$(BUILD)/crt.o: CFLAGS += -O3

$(BUILD)/emu1616: $(OBJS) $(MUSOBJS)
	$(CC) -o $@ $^ $(SDL_LIBS) -lm

$(BUILD)/%.o: src/%.c src/emu.h Makefile | $(BUILD)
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

test: all
	tests/run.sh

.PHONY: all clean test
