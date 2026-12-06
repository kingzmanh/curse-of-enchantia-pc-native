# Curse of Enchantia - PC native.   mingw32-make -j8
# src/gen = the game's code recompiled from CURSE.EXE (tools/recompmz.py); src/rt = the PC runtime.
CC = gcc
B  = build
CFLAGS_GEN = -std=gnu11 -O1 -g0 -fwrapv -fno-strict-aliasing -w -Isrc/rt
CFLAGS_RT  = -std=gnu11 -O2 -g -Wall -Wno-unused-function -Wno-unused-variable -fwrapv -fno-strict-aliasing -Isrc/rt
GEN = $(wildcard src/gen/*.c)
RT  = $(wildcard src/rt/*.c)
OBJS = $(patsubst src/%.c,$(B)/%.o,$(GEN) $(RT))

all: enchantia.exe
enchantia.exe: $(OBJS) $(B)/res.o
	$(CC) -o $@ $^ -static -mwindows -lwinmm -lgdi32 -lopengl32 -lcomdlg32 -lm
$(B)/gen/%.o: src/gen/%.c src/rt/cpu.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_GEN) -c $< -o $@
$(B)/rt/%.o: src/rt/%.c $(wildcard src/rt/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_RT) -c $< -o $@
$(B)/res.o: src/rt/enchantia.rc src/rt/enchantia.ico
	@mkdir -p $(B)
	windres -i src/rt/enchantia.rc -o $@ --include-dir src/rt
gen:
	python tools/recompmz.py game/CURSE.EXE src/gen
.PHONY: all gen
