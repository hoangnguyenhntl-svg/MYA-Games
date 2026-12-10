/* MYA Games: minimal libretro frontend for the BlackBerry 10 build.
   Cores are shared objects in app/native/lib, dlopen'd once and kept loaded (some cores do not
   survive dlclose / re-dlopen). Video goes through gles_video.c (same game area as the GBA),
   audio through an SDL ring buffer with linear resampling to the device rate (the ring also paces
   emulation), input from the Q20 / Passport keyboard with the same keys as the GBA. */
#include "mya_core.h"
#include "mya_lib.h"
#include "gles_video.h"
#include "gba10_ui.h"
#include "libretro.h"
#include "SDL.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include <sys/stat.h>
#include "../logging.h"

extern unsigned int savestate_slot;      /* gpSP's slot (0..4), shared with the GBA */
extern void sound_exit(void);
extern void init_sound(int need_reset);
extern void quit(void);                  /* gpSP: update_backup_force + sound_exit + SDL_Quit + exit */
static void quit_app(void) { quit(); }

static char err_text[256];
const char *mya_core_error(void) { return err_text; }

/* ------------------------------------------------------------------ core symbols */
typedef struct {
	void *dl;
	void (*init)(void);
	void (*deinit)(void);
	void (*set_environment)(retro_environment_t);
	void (*set_video_refresh)(retro_video_refresh_t);
	void (*set_audio_sample)(retro_audio_sample_t);
	void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
	void (*set_input_poll)(retro_input_poll_t);
	void (*set_input_state)(retro_input_state_t);
	void (*get_system_info)(struct retro_system_info *);
	void (*get_system_av_info)(struct retro_system_av_info *);
	void (*set_controller_port_device)(unsigned, unsigned);
	void (*run)(void);
	size_t (*serialize_size)(void);
	bool (*serialize)(void *, size_t);
	bool (*unserialize)(const void *, size_t);
	bool (*load_game)(const struct retro_game_info *);
	void (*unload_game)(void);
	void *(*get_memory_data)(unsigned);
	size_t (*get_memory_size)(unsigned);
} Core;

static Core cores[SYS_COUNT];

static char native_dir[384];
static const char *app_native(void)
{
	if (!native_dir[0]) {
		const char *home = getenv("HOME");   /* <sandbox>/data -> <sandbox>/app/native */
		snprintf(native_dir, sizeof(native_dir), "%s/../app/native", home ? home : ".");
	}
	return native_dir;
}

/* a missing symbol closes the library again, so a later attempt does not find a half-filled Core */
#define SYM(name) do { *(void **)&c->name = dlsym(c->dl, "retro_" #name); if (!c->name) { snprintf(err_text, sizeof(err_text), "Lõi thiếu hàm retro_%s", #name); dlclose(c->dl); memset(c, 0, sizeof(*c)); return -1; } } while (0)

static int core_open(int sys)
{
	Core *c = &cores[sys];
	char path[512];
	if (c->dl) return 0;
	snprintf(path, sizeof(path), "%s/lib/%s", app_native(), mya_systems[sys].core);
	c->dl = dlopen(path, RTLD_NOW | RTLD_LOCAL);
	if (!c->dl) {
		snprintf(err_text, sizeof(err_text), "Không nạp được lõi %s", mya_systems[sys].label);
		SLOG("[CORE] dlopen %s failed: %s", path, dlerror());
		return -1;
	}
	SYM(init); SYM(deinit); SYM(set_environment); SYM(set_video_refresh); SYM(set_audio_sample);
	SYM(set_audio_sample_batch); SYM(set_input_poll); SYM(set_input_state); SYM(get_system_info);
	SYM(get_system_av_info); SYM(set_controller_port_device); SYM(run); SYM(serialize_size);
	SYM(serialize); SYM(unserialize); SYM(load_game); SYM(unload_game); SYM(get_memory_data);
	SYM(get_memory_size);
	SLOG("[CORE] loaded %s", path);
	return 0;
}

/* ------------------------------------------------------------------ state of the running game */
static Core *cur;
static int cur_sys;
static MyaGame *cur_game;
static enum retro_pixel_format pixfmt = RETRO_PIXEL_FORMAT_0RGB1555;
static struct retro_system_av_info av;
static char sys_dir[256], save_dir[256];

static uint16_t *frame565;            /* last frame, converted */
static uint16_t *rot565;              /* the same, turned upright (vertical arcade games) */
static unsigned rotation = 0;          /* RETRO_ENVIRONMENT_SET_ROTATION: 90-degree steps counter-clockwise */
static int fw, fh, fpitch;            /* pixels */
static uint16_t joy;                  /* RETRO_DEVICE_ID_JOYPAD_* bits */

static double in_rate = 44100.0;      /* core audio rate */
static double frame_ms = 1000.0 / 60; /* core frame time */
static void timing_from_av(void)
{
	in_rate = av.timing.sample_rate > 1000 ? av.timing.sample_rate : 44100.0;
	frame_ms = 1000.0 / (av.timing.fps > 10 ? av.timing.fps : 60.0);
}

static void log_cb(enum retro_log_level level, const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	if (level < RETRO_LOG_INFO) return;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	SLOG("[CORE] %s", buf);
}

static bool environment(unsigned cmd, void *data)
{
	switch (cmd) {
	case RETRO_ENVIRONMENT_GET_CAN_DUPE: *(bool *)data = true; return true;
	case RETRO_ENVIRONMENT_SET_ROTATION: rotation = *(const unsigned *)data & 3; return true;
	case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
		enum retro_pixel_format f = *(const enum retro_pixel_format *)data;
		if (f != RETRO_PIXEL_FORMAT_RGB565 && f != RETRO_PIXEL_FORMAT_XRGB8888 && f != RETRO_PIXEL_FORMAT_0RGB1555) return false;
		pixfmt = f;
		return true;
	}
	case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: *(const char **)data = sys_dir; return true;
	case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char **)data = save_dir; return true;
	case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: ((struct retro_log_callback *)data)->log = log_cb; return true;
	case RETRO_ENVIRONMENT_GET_VARIABLE:                                /* core defaults */
		if (data) ((struct retro_variable *)data)->value = NULL;
		return false;
	case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *(bool *)data = false; return true;
	case RETRO_ENVIRONMENT_SET_VARIABLES: return true;
	case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION: *(unsigned *)data = 0; return true;
	case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
		av = *(const struct retro_system_av_info *)data;
		timing_from_av();
		return true;
	case RETRO_ENVIRONMENT_SET_GEOMETRY: av.geometry = *(const struct retro_game_geometry *)data; return true;
	case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE: if (data) *(int *)data = 3; return true;
	case RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL:
	case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
	case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
	case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
	case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
	case RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS:
	case RETRO_ENVIRONMENT_SET_SUBSYSTEM_INFO:
	case RETRO_ENVIRONMENT_SET_CONTENT_INFO_OVERRIDE:
		return true;
	case RETRO_ENVIRONMENT_SET_MESSAGE: {
		const struct retro_message *m = (const struct retro_message *)data;
		if (m && m->msg) SLOG("[CORE] message: %s", m->msg);
		return true;
	}
	default:
		return false;
	}
}

/* frame565 (fw x fh) turned by `rotation` quarter turns counter-clockwise into rot565; fw / fh and
   frame565 then describe the upright picture */
static void rotate_frame(void)
{
	static size_t rcap = 0;
	int w = fw, h = fh, x, y;
	size_t n = (size_t)w * h;
	if (n == 0) return;
	if (!rot565 || n > rcap) {
		free(rot565);
		rot565 = (uint16_t *)malloc(n * 2 + 64);
		rcap = rot565 ? n : 0;
		if (!rot565) return;
	}
	for (y = 0; y < h; y++) {
		const uint16_t *s = frame565 + (size_t)y * w;
		for (x = 0; x < w; x++) {
			switch (rotation) {
			case 1: rot565[(size_t)(w - 1 - x) * h + y] = s[x]; break;              /* 90 ccw */
			case 2: rot565[(size_t)(h - 1 - y) * w + (w - 1 - x)] = s[x]; break;    /* 180 */
			default: rot565[(size_t)x * h + (h - 1 - y)] = s[x]; break;             /* 270 ccw */
			}
		}
	}
	if (rotation != 2) { fw = h; fh = w; fpitch = fw; }
	memcpy(frame565, rot565, n * 2);       /* frame565 holds n pixels already */
}

static void video_cb(const void *data, unsigned width, unsigned height, size_t pitch)
{
	unsigned i, j;
	static size_t cap = 0;
	if (!data) return;   /* dupe: keep the previous frame */
	if (!frame565 || (size_t)width * height > cap) {
		free(frame565);
		cap = (size_t)width * height;
		frame565 = (uint16_t *)malloc(cap * 2 + 64);
		if (!frame565) { cap = 0; fw = fh = 0; return; }
	}
	fw = width; fh = height; fpitch = width;
	if (pixfmt == RETRO_PIXEL_FORMAT_RGB565) {
		for (j = 0; j < height; j++) memcpy(frame565 + j * width, (const uint8_t *)data + j * pitch, width * 2);
	} else if (pixfmt == RETRO_PIXEL_FORMAT_XRGB8888) {
		for (j = 0; j < height; j++) {
			const uint32_t *s = (const uint32_t *)((const uint8_t *)data + j * pitch);
			uint16_t *d = frame565 + j * width;
			for (i = 0; i < width; i++) { uint32_t p = s[i]; d[i] = (uint16_t)(((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x1F)); }
		}
	} else {
		for (j = 0; j < height; j++) {
			const uint16_t *s = (const uint16_t *)((const uint8_t *)data + j * pitch);
			uint16_t *d = frame565 + j * width;
			for (i = 0; i < width; i++) { uint16_t p = s[i]; d[i] = (uint16_t)(((p & 0x7C00) << 1) | ((p & 0x03E0) << 1) | ((p >> 4) & 0x20) | (p & 0x1F)); }
		}
	}
	if (rotation) rotate_frame();
}

/* ------------------------------------------------------------------ audio: ring + resampler */
#define RING 16384                          /* stereo frames */
static int16_t ring[RING * 2];
static volatile unsigned ring_w, ring_r;
static int out_rate = 44100;
static double rs_pos = 0.0;
static int16_t rs_last[2];
static int audio_ok = 0;

static void sdl_audio(void *ud, Uint8 *stream, int len)
{
	int16_t *out = (int16_t *)stream;
	int n = len / 4, i;
	(void)ud;
	unsigned w = ring_w;
	__sync_synchronize();     /* samples written before ring_w moved are visible (dual-core) */
	for (i = 0; i < n; i++) {
		if (ring_r != w) {
			unsigned k = ring_r % RING;
			out[i * 2] = ring[k * 2]; out[i * 2 + 1] = ring[k * 2 + 1];
			ring_r++;
		} else { out[i * 2] = out[i * 2 + 1] = 0; }
	}
}

static unsigned ring_fill(void) { return ring_w - ring_r; }

static size_t audio_batch(const int16_t *data, size_t frames)
{
	/* linear resampling in_rate -> out_rate */
	double step = in_rate / out_rate;
	size_t i;
	if (!audio_ok) return frames;
	for (i = 0; i < frames; i++) {
		int16_t l = data[i * 2], r = data[i * 2 + 1];
		while (rs_pos < 1.0) {
			if (ring_fill() < RING - 1) {
				unsigned k = ring_w % RING;
				ring[k * 2] = (int16_t)(rs_last[0] + (l - rs_last[0]) * rs_pos);
				ring[k * 2 + 1] = (int16_t)(rs_last[1] + (r - rs_last[1]) * rs_pos);
				__sync_synchronize();
				ring_w++;
			}
			rs_pos += step;
		}
		rs_pos -= 1.0;
		rs_last[0] = l; rs_last[1] = r;
	}
	return frames;
}

static void audio_sample(int16_t l, int16_t r) { int16_t s[2]; s[0] = l; s[1] = r; audio_batch(s, 1); }

static void audio_open(void)
{
	SDL_AudioSpec want, got;
	memset(&want, 0, sizeof(want));
	want.freq = 44100; want.format = AUDIO_S16; want.channels = 2; want.samples = 1024; want.callback = sdl_audio;
	ring_w = ring_r = 0; rs_pos = 0; rs_last[0] = rs_last[1] = 0;
	if (SDL_OpenAudio(&want, &got) < 0) { audio_ok = 0; SLOG("[CORE] audio open failed: %s", SDL_GetError()); return; }
	out_rate = got.freq;
	audio_ok = 1;
	SDL_PauseAudio(0);
	SLOG("[CORE] audio %d Hz, core %.1f Hz", out_rate, in_rate);
}

static void audio_close(void)
{
	if (!audio_ok) return;
	SDL_PauseAudio(1);
	SDL_CloseAudio();
	audio_ok = 0;
}

/* ------------------------------------------------------------------ input */
static void input_poll(void) {}

static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
	(void)index;
	if (port != 0 || (device != RETRO_DEVICE_JOYPAD) || id > 15) return 0;
	return (joy >> id) & 1;
}

/* same layout as the GBA: W/A/S/D pad, L = A, K = B, Q/P = L/R, Space = Start, Enter = Select;
   SNES X/Y and Sega's third button on O / I */
static int key_bit(SDLKey k)
{
	switch (k) {
	case SDLK_w: case SDLK_UP:    return RETRO_DEVICE_ID_JOYPAD_UP;
	case SDLK_s: case SDLK_DOWN:  return RETRO_DEVICE_ID_JOYPAD_DOWN;
	case SDLK_a: case SDLK_LEFT:  return RETRO_DEVICE_ID_JOYPAD_LEFT;
	case SDLK_d: case SDLK_RIGHT: return RETRO_DEVICE_ID_JOYPAD_RIGHT;
	case SDLK_l: return RETRO_DEVICE_ID_JOYPAD_A;
	case SDLK_k: return RETRO_DEVICE_ID_JOYPAD_B;
	case SDLK_o: return RETRO_DEVICE_ID_JOYPAD_X;
	case SDLK_i: return RETRO_DEVICE_ID_JOYPAD_Y;
	case SDLK_q: return RETRO_DEVICE_ID_JOYPAD_L;
	case SDLK_p: return RETRO_DEVICE_ID_JOYPAD_R;
	case SDLK_e: return RETRO_DEVICE_ID_JOYPAD_L2;    /* PS1 */
	case SDLK_u: return RETRO_DEVICE_ID_JOYPAD_R2;
	case SDLK_SPACE: case SDLK_BACKSPACE: return RETRO_DEVICE_ID_JOYPAD_START;
	case SDLK_RETURN: return RETRO_DEVICE_ID_JOYPAD_SELECT;
	default: return -1;
	}
}

/* ------------------------------------------------------------------ files */
static void file_base(char *out, int n, const char *what, const char *ext)
{
	const char *f = strrchr(cur_game->key, '/');
	snprintf(out, n, "%s/%s%s", mya_lib_dir(what, cur_sys), f ? f + 1 : cur_game->key, ext);
}

/* write to <path>.tmp, then rename over the real file: a kill mid-write keeps the old save */
static int write_atomic(const char *path, const void *data, size_t sz)
{
	char tmp[540];
	FILE *f;
	int ok;
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	f = fopen(tmp, "wb");
	if (!f) return 0;
	ok = fwrite(data, 1, sz, f) == sz;
	if (fclose(f) != 0) ok = 0;
	if (ok && rename(tmp, path) == 0) return 1;
	remove(tmp);
	return 0;
}

/* battery RAM (.srm) and the cartridge clock (.rtc, GBC MBC3 games such as Pokémon Gold/Crystal) */
static const struct { unsigned id; const char *ext; } battery[2] = {
	{ RETRO_MEMORY_SAVE_RAM, ".srm" }, { RETRO_MEMORY_RTC, ".rtc" } };
static uint8_t *sram_copy[2];          /* last written contents, to notice changes */
static size_t sram_copy_sz[2];

static void sram_load(void)
{
	int b;
	for (b = 0; b < 2; b++) {
		char path[512];
		void *mem = cur->get_memory_data(battery[b].id);
		size_t sz = cur->get_memory_size(battery[b].id);
		FILE *f;
		free(sram_copy[b]); sram_copy[b] = 0; sram_copy_sz[b] = 0;
		if (!mem || !sz) continue;
		file_base(path, sizeof(path), "saves", battery[b].ext);
		if ((f = fopen(path, "rb"))) { if (fread(mem, 1, sz, f)) {} fclose(f); }
		if ((sram_copy[b] = (uint8_t *)malloc(sz))) { memcpy(sram_copy[b], mem, sz); sram_copy_sz[b] = sz; }
	}
}

/* writes only what changed since the last write (called every ~30 s and at the end) */
static void sram_flush(void)
{
	int b;
	for (b = 0; b < 2; b++) {
		char path[512];
		void *mem = cur->get_memory_data(battery[b].id);
		size_t sz = cur->get_memory_size(battery[b].id);
		if (!mem || !sz) continue;
		if (sram_copy[b] && sram_copy_sz[b] == sz && !memcmp(sram_copy[b], mem, sz)) continue;
		file_base(path, sizeof(path), "saves", battery[b].ext);
		if (!write_atomic(path, mem, sz)) { SLOG("[CORE] could not write %s", path); continue; }
		if (sram_copy[b] && sram_copy_sz[b] == sz) memcpy(sram_copy[b], mem, sz);
	}
}

static int state_io(int write)
{
	char path[512], ext[8];
	size_t sz = cur->serialize_size();
	void *buf;
	FILE *f;
	int ok = 0;
	if (!sz) return 0;
	snprintf(ext, sizeof(ext), ".st%u", savestate_slot + 1);
	file_base(path, sizeof(path), "states", ext);
	buf = malloc(sz);
	if (!buf) return 0;
	if (write) {
		if (cur->serialize(buf, sz)) ok = write_atomic(path, buf, sz);
	} else if ((f = fopen(path, "rb"))) {
		size_t n = fread(buf, 1, sz, f);
		fclose(f);
		ok = n > 0 && cur->unserialize(buf, n);
	}
	free(buf);
	return ok;
}

/* ------------------------------------------------------------------ run */
int mya_core_run(MyaGame *g)
{
	struct retro_system_info si;
	struct retro_game_info gi;
	void *rom = 0;
	long rom_size = 0;
	time_t start, last_flush;
	int quit = 0, saved = 0;
	double next_tick;

	err_text[0] = 0;
	if (!g || !mya_systems[g->sys].core) return -1;
	if (core_open(g->sys) != 0) return -1;
	cur = &cores[g->sys]; cur_sys = g->sys; cur_game = g;
	snprintf(sys_dir, sizeof(sys_dir), "/accounts/1000/shared/misc/roms/%s", mya_systems[g->sys].id);
	snprintf(save_dir, sizeof(save_dir), "%s", mya_lib_dir("saves", g->sys));
	pixfmt = RETRO_PIXEL_FORMAT_0RGB1555;
	rotation = 0;
	fw = fh = 0;

	cur->set_environment(environment);
	cur->init();
	cur->set_video_refresh(video_cb);
	cur->set_audio_sample(audio_sample);
	cur->set_audio_sample_batch(audio_batch);
	cur->set_input_poll(input_poll);
	cur->set_input_state(input_state);

	memset(&si, 0, sizeof(si));
	cur->get_system_info(&si);
	memset(&gi, 0, sizeof(gi));
	gi.path = g->path;
	if (!si.need_fullpath) {
		FILE *f = fopen(g->path, "rb");
		if (!f) { snprintf(err_text, sizeof(err_text), "Không mở được file game"); cur->deinit(); return -1; }
		fseek(f, 0, SEEK_END); rom_size = ftell(f); fseek(f, 0, SEEK_SET);
		rom = malloc(rom_size > 0 ? rom_size : 1);
		if (!rom || fread(rom, 1, rom_size, f) != (size_t)rom_size) { fclose(f); free(rom); snprintf(err_text, sizeof(err_text), "Không đọc được file game"); cur->deinit(); return -1; }
		fclose(f);
		gi.data = rom; gi.size = rom_size;
	}
	if (!cur->load_game(&gi)) {
		snprintf(err_text, sizeof(err_text), "Lõi %s không chạy được game này", mya_systems[g->sys].label);
		free(rom); cur->deinit(); return -1;
	}
	cur->set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
	memset(&av, 0, sizeof(av));
	cur->get_system_av_info(&av);
	timing_from_av();
	SLOG("[CORE] %s %s: %ux%u %.2f fps %.0f Hz", si.library_name, g->name, av.geometry.base_width, av.geometry.base_height, av.timing.fps, av.timing.sample_rate);
	sram_load();

	sound_exit();          /* borrow the audio device from gpSP */
	audio_open();
	gba10_panel_set_game(g->path);
	joy = 0;
	start = last_flush = time(0);
	next_tick = SDL_GetTicks();

	while (!quit) {
		SDL_Event e;
		while (SDL_PollEvent(&e)) {
			if (e.type == SDL_QUIT) { quit = 2; break; }
			if (e.type == SDL_MOUSEBUTTONDOWN) {   /* panel buttons: menu, quick save / load, slots */
				int tap = gba10_panel_tap(e.button.x, e.button.y);
				joy = 0; next_tick = SDL_GetTicks();     /* the guide may have paused the game */
				if (!tap) continue;
				e.type = SDL_KEYDOWN;
				e.key.keysym.sym = (SDLKey)tap;
			}
			if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_h) {   /* the guide sheet (pauses) */
				int r = gba10_guide();
				joy = 0;                                 /* keys held before the pause are let go */
				next_tick = SDL_GetTicks();
				if (!r) continue;
				e.key.keysym.sym = (SDLKey)r;
			}
			if (e.type == SDL_KEYDOWN) {
				SDLKey k = e.key.keysym.sym;
				int b = key_bit(k);
				if (b >= 0) joy |= (uint16_t)(1 << b);
				else if (k == SDLK_0 || k == SDLK_ESCAPE) quit = 1;
				else if (k == SDLK_z) { if (state_io(1)) { saved = 1; mya_lib_mark_saved(g); gba10_panel_message("Đã lưu"); } else gba10_panel_message("Không lưu được"); }
				else if (k == SDLK_x) gba10_panel_message(state_io(0) ? "Đã tải lại bản lưu" : "Ô này chưa có bản lưu");
				else if (k == SDLK_n) gba10_next_slot();
				else if (k >= SDLK_1 && k <= SDLK_5) gba10_set_slot(k - SDLK_1);
			} else if (e.type == SDL_KEYUP) {
				int b = key_bit(e.key.keysym.sym);
				if (b >= 0) joy &= (uint16_t)~(1 << b);
			}
		}
		if (quit) break;

		cur->run();

		video_begin_frame();
		if (frame565) gba10_panel_game_size(fw, fh);
		gba10_frame_under();                         /* the in-game frame, under the picture */
		if (frame565) video_draw_core(frame565, fw, fh, fpitch);
		gba10_panel_draw();
		SDL_GL_SwapBuffers();

		/* pacing: by the audio ring when sound works (keeps ~3 frames queued), else by the clock */
		if (audio_ok) {
			unsigned target = (unsigned)(out_rate / 20);
			int guard = 0;
			while (ring_fill() > target && guard++ < 40) SDL_Delay(1);
		} else {
			double now = SDL_GetTicks();
			next_tick += frame_ms;     /* fractional: 16.67 ms stays 16.67 ms */
			if (next_tick > now) SDL_Delay((Uint32)(next_tick - now)); else next_tick = now;
		}

		/* battery save written while playing, so a crash or a kill does not lose the session */
		if (time(0) - last_flush >= 30) { last_flush = time(0); sram_flush(); }
	}

	audio_close();
	sram_flush();
	if (frame565 && fw > 0) mya_lib_save_thumb(g, frame565, fw, fh, fpitch);
	mya_lib_session(g, (long)(time(0) - start), saved);
	cur->unload_game();
	cur->deinit();
	free(rom);
	init_sound(0);         /* give the audio device back to gpSP */
	SLOG("[CORE] back to the menu (%s)", quit == 2 ? "quit" : "0");
	if (quit == 2) quit_app();   /* gpSP's quit(): flushes a paused GBA game's save, cleans up */
	return 0;
}
