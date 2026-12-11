# GBA10 - gpSP for BlackBerry 10, command-line build (no Momentics).
# Builds the BlackBerry SDL 1.2 port (vendor/SDL, "emulate" branch) and TouchControlOverlay
# (vendor/TCO) as static archives and links them into a single executable, so the BAR needs
# no extra shared libraries. Usage (QNX env set): make Device-Release
# Linked -nopie (fixed-address EXEC): gpSP's hand-written ARM stubs use absolute addresses (would be
# text relocations in a PIE) and its dynarec branches from the translation cache at 0x08400000
# straight into the executable, which must therefore sit at a known, nearby address.

QCC      = qcc -Vgcc_ntoarmv7le
QXX      = qcc -Vgcc_ntoarmv7le -lang-c++
OUT      = Device-Release
OBJ      = build

COMMON   = -O2 -fno-strict-aliasing -D__PLAYBOOK__ -D__QNXNTO__ -D_FORTIFY_SOURCE=2
SDL_INC  = -Ivendor/SDL/include
TCO_INC  = -Ivendor/TCO/public -Ivendor/TCO/inc

# ---- SDL 1.2 (file list = SDL's .cproject source set for PlayBook/BB10)
SDL_SRC  = $(shell cat vendor/SDL/files.txt)
SDL_OBJ  = $(patsubst %.c,$(OBJ)/sdl/%.o,$(SDL_SRC))
SDL_CFLAGS = $(COMMON) -Wc,-std=gnu99 $(SDL_INC) $(TCO_INC) -Ivendor/SDL/src -Ivendor/SDL/src/video \
             -Ivendor/SDL/src/events -Ivendor/SDL/src/audio -Ivendor/SDL/src/thread -Ivendor/SDL/src/timer

# ---- TouchControlOverlay
TCO_SRC  = $(wildcard vendor/TCO/src/*.cpp)
TCO_OBJ  = $(patsubst vendor/TCO/src/%.cpp,$(OBJ)/tco/%.o,$(TCO_SRC))

# ---- gpSP core + BB10 frontend
GP_C     = src/main.c src/cpu.c src/memory.c src/video.c src/input.c src/sound.c src/gui.c \
           src/cheats.c src/zip.c src/cpu_threaded.c src/arm/warm.c \
           src/bb10/bb10.c src/bb10/config.c src/bb10/gles_video.c src/bb10/gba10_ui.c \
           src/bb10/mya_draw.c src/bb10/mya_lib.c src/bb10/mya_core.c src/bb10/mya_java.c
GP_S     = src/arm/arm_stub.S src/arm/video_blend.S
GP_CPP   = src/bb10/bbDialog.cpp src/bb10/bbHelper.cpp src/bb10/romlisting.cpp
GP_OBJ   = $(patsubst src/%.c,$(OBJ)/gp/%.o,$(GP_C)) $(patsubst src/%.S,$(OBJ)/gp/%.o,$(GP_S)) \
           $(patsubst src/%.cpp,$(OBJ)/gp/%.o,$(GP_CPP))
# -marm: the BB10 gcc defaults to Thumb-2, but gpSP's dynarec emits ARM code that calls the C
# memory/IO handlers with plain ARM BL/branches -> SIGILL in Thumb functions. Core must be ARM.
GP_CFLAGS = $(COMMON) -Wc,-marm -DBB10_BUILD -DARM_ARCH -fgnu89-inline -Wno-unused-variable -Wno-unused-label \
            $(SDL_INC) $(TCO_INC)

LIBS     = -lbps -lscreen -lEGL -lGLESv2 -lGLESv1_CM -lasound -lxml2 -lpng14 -lz -lm -lsocket

.PHONY: Device-Release clean
Device-Release: $(OUT)/gpsp

$(OUT)/gpsp: $(GP_OBJ) $(OBJ)/libSDL12.a $(OBJ)/libTCO.a
	@mkdir -p $(OUT)
	$(QXX) -nopie -Wl,-z,relro -Wl,-z,now -o $@ $(GP_OBJ) $(OBJ)/libSDL12.a $(OBJ)/libTCO.a $(LIBS)

$(OBJ)/libSDL12.a: $(SDL_OBJ)
	ntoarmv7-ar rcs $@ $^

$(OBJ)/libTCO.a: $(TCO_OBJ)
	ntoarmv7-ar rcs $@ $^

$(OBJ)/sdl/%.o: vendor/SDL/src/%.c
	@mkdir -p $(dir $@)
	$(QCC) -c $(SDL_CFLAGS) -o $@ $<

$(OBJ)/tco/%.o: vendor/TCO/src/%.cpp
	@mkdir -p $(dir $@)
	$(QXX) -c $(COMMON) $(TCO_INC) -o $@ $<

# MYA Games UI / libretro host: C99 (stb headers), ARM like the rest
$(OBJ)/gp/bb10/mya_%.o: src/bb10/mya_%.c
	@mkdir -p $(dir $@)
	$(QCC) -c $(COMMON) -Wc,-std=gnu99 -Wc,-marm -DBB10_BUILD $(SDL_INC) -o $@ $<

$(OBJ)/gp/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(QCC) -c $(GP_CFLAGS) -o $@ $<

$(OBJ)/gp/%.o: src/%.S
	@mkdir -p $(dir $@)
	$(QCC) -c $(GP_CFLAGS) -o $@ $<

$(OBJ)/gp/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(QXX) -c $(COMMON) -DBB10_BUILD $(SDL_INC) $(TCO_INC) -o $@ $<

clean:
	rm -rf $(OBJ) $(OUT)
