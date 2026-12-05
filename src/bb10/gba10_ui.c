/*
 * MYA Games user interface (ex GBA10), styled like MYA Comics: white screens, Be Vietnam Pro,
 * orange accent, rounded pills. Drawn in software (mya_draw.c) into RGB565 canvases at the real
 * screen resolution (Q20 720x720, Passport 1440x1440) and shown through gles_video.c.
 *  - game list: Home (your background + 4 favourites), Play list (carousel), Thư viện (search +
 *    grid), Gần đây, Cài đặt (gear); tabs per system; one orange Chơi / Chơi tiếp button
 *  - GBA games return to gpSP (as before); GBC / NES / SNES / Sega run in mya_core.c from here
 *  - in-game panel under the game: title, system badge, 5 save slots, key hints, messages
 * The public functions keep the GBA10 names (gba10_ui.h) so gpSP's code paths are unchanged.
 *
 * gpSP is GPL; this file is part of the same build and under the same licence.
 */

#include "../common.h"
#include "gles_video.h"
#include "gba10_ui.h"
#include "mya_draw.h"
#include "mya_lib.h"
#include "mya_core.h"
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <sys/stat.h>
#include <dirent.h>
#include <strings.h>
#include <math.h>
#include "../logging.h"

extern u32 savestate_slot;
extern int gba10_bios_ok;                       /* main.c */
extern const uint16_t *gba10_gba_frame(void);   /* bb10.c, 240x160 RGB565 */

#define SLOT_COUNT 5

#define C_INK    MYA_RGB(0x12, 0x12, 0x14)
#define C_GREY   MYA_RGB(0x8A, 0x8A, 0x90)
#define C_SOFT   MYA_RGB(0x55, 0x55, 0x5C)
#define C_LINE   MYA_RGB(0xE6, 0xE6, 0xEA)
#define C_FIELD  MYA_RGB(0xF1, 0xF1, 0xF4)
#define C_ORANGE MYA_RGB(0xEE, 0x52, 0x23)
#define C_HALO   MYA_RGB(0xFD, 0xE3, 0xDA)
#define C_WHITE  MYA_RGB(0xFF, 0xFF, 0xFF)
#define C_DARK   MYA_RGB(0x12, 0x12, 0x14)

/* ------------------------------------------------------------------ shared */

static int ui_ready = 0;
static MyaImage logo;
static float K = 1.0f;                      /* screen px per 720-layout unit */
#define U(x) ((int)((x) * K + 0.5f))

static const char *native_path(const char *rel)
{
	static char buf[512];
	const char *home = getenv("HOME");
	snprintf(buf, sizeof(buf), "%s/../app/native/%s", home ? home : ".", rel);
	return buf;
}

static void ui_init(void)
{
	if (ui_ready) return;
	if (mya_draw_init(native_path("fonts")) != 0) SLOG("[UI] fonts not found at %s", native_path("fonts"));
	if (mya_image_load(&logo, native_path("logo.png")) != 0) SLOG("[UI] logo not found");
	ui_ready = 1;
}

static void fmt_time(long secs, char *out, int n)
{
	if (secs < 60) snprintf(out, n, "dưới 1 phút");
	else if (secs < 3600) snprintf(out, n, "%ld phút", secs / 60);
	else snprintf(out, n, "%ld giờ %ld phút", secs / 3600, (secs % 3600) / 60);
}

static void fmt_when(long t, char *out, int n)
{
	long days;
	time_t now = time(0);
	struct tm a, b;
	if (!t) { snprintf(out, n, "Chưa chơi"); return; }
	localtime_r(&now, &a);
	{ time_t tt = (time_t)t; localtime_r(&tt, &b); }
	days = (long)((now - t) / 86400);
	if (a.tm_yday == b.tm_yday && a.tm_year == b.tm_year) snprintf(out, n, "Chơi lần cuối hôm nay");
	else if (days <= 1) snprintf(out, n, "Chơi lần cuối hôm qua");
	else snprintf(out, n, "Chơi lần cuối %ld ngày trước", days);
}

/* pill with text centred; returns its width */
static int pill(MyaCanvas *c, int x, int y, int h, int padx, const char *t, int weight, int size, uint32_t bg, uint32_t fg, int minw)
{
	int tw = mya_text_width(weight, size, t), w = tw + padx * 2;
	if (w < minw) w = minw;
	mya_round(c, x, y, w, h, h / 2, bg, 255);
	mya_text(c, weight, size, x + (w - tw) / 2, y + (h - size * 13 / 10) / 2, t, fg, 0);
	return w;
}

static int pill_outline(MyaCanvas *c, int x, int y, int h, int padx, const char *t, int size, uint32_t line, uint32_t fg)
{
	int tw = mya_text_width(MYA_REGULAR, size, t), w = tw + padx * 2, b = h > 30 ? 2 : 1;
	mya_round(c, x, y, w, h, h / 2, line, 255);
	mya_round(c, x + b, y + b, w - 2 * b, h - 2 * b, h / 2 - b, C_WHITE, 255);
	mya_text(c, MYA_REGULAR, size, x + padx, y + (h - size * 13 / 10) / 2, t, fg, 0);
	return w;
}

/* ------------------------------------------------------------------ in-game panel */

static MyaCanvas panel_c;
static int  panel_dirty = 1;
static char game_title[160] = "";
static int  game_sys = SYS_GBA;
static char panel_msg[96] = "";
static u32  panel_msg_until = 0;
static time_t session_start = 0;
static long last_clock = -1;

/* GBA session bookkeeping (gpSP runs the game outside this file) */
static char gba_path[512] = "";

void gba10_panel_set_game(const char *path)
{
	MyaGame *g;
	int s = mya_lib_system_of(path);
	game_sys = s < 0 ? SYS_GBA : s;
	if (!mya_lib_count()) mya_lib_scan();
	g = mya_lib_find(path);
	if (g) snprintf(game_title, sizeof(game_title), "%s", g->name);
	else {
		const char *f = strrchr(path, '/');
		snprintf(game_title, sizeof(game_title), "%s", f ? f + 1 : path);
	}
	session_start = time(0);
	if (game_sys == SYS_GBA) snprintf(gba_path, sizeof(gba_path), "%s", path);
	panel_dirty = 1;
}

void gba10_panel_message(const char *msg)
{
	/* old gpSP messages are ASCII-folded Vietnamese: translate the common ones */
	if (!strcmp(msg, "Da luu nhanh")) msg = "Đã lưu nhanh";
	else if (!strcmp(msg, "Da tai lai ban luu")) msg = "Đã tải lại bản lưu";
	snprintf(panel_msg, sizeof(panel_msg), "%s", msg);
	panel_msg_until = SDL_GetTicks() + 2500;
	panel_dirty = 1;
	if (!strcmp(msg, "Đã lưu nhanh") && game_sys == SYS_GBA && gba_path[0]) mya_lib_mark_saved(mya_lib_find(gba_path));
}

void gba10_panel_refresh(void) { panel_dirty = 1; }

static const char *keys_for(int sys)
{
	switch (sys) {
	case SYS_SNES: return "L / K  A · B|O / I  X · Y|Q / P  L · R";
	case SYS_SEGA: return "I / K / L  A · B · C|Space  Start";
	case SYS_PS1:  return "L / K  Tròn · X|O / I  Tam giác · Vuông|Q P  L1 R1|E U  L2 R2";
	case SYS_ARCADE: return "L K O I  nút 1-4|Enter  bỏ xu|Space  Start";
	case SYS_GBA:  return "L / K  A · B|Q / P  L · R";
	default:       return "L / K  A · B|Space  Start";
	}
}

/* touch areas of the panel (panel pixels): the Passport has no number row, so the menu, quick
   save / load and the slots are buttons too */
enum { PT_MENU = 1, PT_SAVE, PT_LOAD, PT_SLOT };
typedef struct { int x, y, w, h, kind, val; } PanelHit;
static PanelHit phits[12];
static int nphits;
static void phit(int x, int y, int w, int h, int kind, int val)
{
	if (nphits < 12) { PanelHit *p = &phits[nphits++]; p->x = x; p->y = y; p->w = w; p->h = h; p->kind = kind; p->val = val; }
}

static void panel_render(int pw, int ph)
{
	MyaCanvas *c = &panel_c;
	float k = pw / 720.0f;
	int x, y, i, w, sys = game_sys;
	char buf[64], keys[96], *tok, *save;
	const MyaSystem *ms = &mya_systems[sys];
#define P(v) ((int)((v) * k + 0.5f))
	mya_canvas_alloc(c, pw, ph);
	mya_clear(c, C_DARK);
	mya_round(c, 0, 0, pw, ph + P(40), P(26), C_WHITE, 255);
	nphits = 0;

	/* back-to-menu button, top right */
	w = mya_text_width(MYA_SEMI, P(15), "Về menu") + P(36);
	pill(c, pw - P(20) - w, P(12), P(38), P(18), "Về menu", MYA_SEMI, P(15), C_INK, C_WHITE, 0);
	phit(pw - P(20) - w - P(16), 0, w + P(36), P(60), PT_MENU, 0);

	/* title + system badge + clock */
	x = P(24); y = P(16);
	x += mya_text(c, MYA_SEMI, P(20), x, y, game_title[0] ? game_title : "MYA Games", C_INK, pw - w - P(260)) + P(10);
	x += pill(c, x, y + P(2), P(24), P(10), ms->label, MYA_SEMI, P(12), ms->badge, C_WHITE, 0) + P(10);
	if (session_start) {   /* minutes only: the panel is redrawn once a minute, not every second (no hitch in game) */
		long s = (long)(time(0) - session_start);
		if (s < 60) snprintf(buf, sizeof(buf), "vừa vào game"); else if (s < 3600) snprintf(buf, sizeof(buf), "%ld phút", s / 60); else snprintf(buf, sizeof(buf), "%ld giờ %ld phút", s / 3600, (s / 60) % 60);
		if (x + mya_text_width(MYA_LIGHT, P(13), buf) < pw - w - P(30))
			mya_text(c, MYA_LIGHT, P(13), x, y + P(6), buf, C_GREY, 0);
	}

	/* save slots (tap to choose) */
	x = P(24); y = P(62);
	for (i = 0; i < SLOT_COUNT; i++) {
		int on = (int)(savestate_slot % SLOT_COUNT) == i;
		snprintf(buf, sizeof(buf), "Ô %d", i + 1);
		w = pill(c, x, y, P(40), P(18), buf, on ? MYA_SEMI : MYA_REGULAR, P(14), on ? C_ORANGE : C_FIELD, on ? C_WHITE : C_SOFT, P(96));
		phit(x - P(4), y - P(8), w + P(8), P(56), PT_SLOT, i);
		x += w + P(8);
	}

	/* quick save / load buttons (or a message) + key hints */
	x = P(24); y = P(114);
	if (panel_msg[0] && SDL_GetTicks() < panel_msg_until) {
		x += pill(c, x, y, P(34), P(14), panel_msg, MYA_SEMI, P(13), C_ORANGE, C_WHITE, 0) + P(8);
	} else {
		w = pill(c, x, y, P(34), P(14), "Lưu nhanh (Z)", MYA_REGULAR, P(13), C_INK, C_WHITE, 0);
		phit(x - P(4), y - P(6), w + P(8), P(46), PT_SAVE, 0);
		x += w + P(8);
		w = pill(c, x, y, P(34), P(14), "Tải nhanh (X)", MYA_REGULAR, P(13), C_INK, C_WHITE, 0);
		phit(x - P(4), y - P(6), w + P(8), P(46), PT_LOAD, 0);
		x += w + P(8);
	}
	x += pill_outline(c, x, y, P(34), P(12), "W A S D di chuyển", P(13), MYA_RGB(0xDA, 0xDA, 0xDF), C_SOFT) + P(8);
	snprintf(keys, sizeof(keys), "%s", keys_for(sys));
	y = P(156); x = P(24);
	for (tok = strtok_r(keys, "|", &save); tok; tok = strtok_r(0, "|", &save))
		x += pill_outline(c, x, y, P(30), P(12), tok, P(13), MYA_RGB(0xDA, 0xDA, 0xDF), C_SOFT) + P(8);
#undef P
}

/* a touch on the screen while a game runs: returns the key it stands for (SDLK_0 = menu,
   SDLK_z / SDLK_x = quick save / load), or 0 (slot chosen here, or not on a button) */
int gba10_panel_tap(int sx, int sy)
{
	int sw, sh, pw, ph, i, px, py;
	video_get_screen(&sw, &sh);
	video_panel_size(&pw, &ph);
	if (pw <= 0 || ph <= 0) return 0;
	px = sx; py = sy - (sh - ph);          /* the panel is the bottom strip of the screen */
	if (py < 0) return 0;
	for (i = nphits - 1; i >= 0; i--) {
		PanelHit *h = &phits[i];
		if (px < h->x || py < h->y || px >= h->x + h->w || py >= h->y + h->h) continue;
		switch (h->kind) {
		case PT_MENU: return SDLK_0;
		case PT_SAVE: return SDLK_z;
		case PT_LOAD: return SDLK_x;
		case PT_SLOT: gba10_set_slot(h->val); return 0;
		}
	}
	return 0;
}

void gba10_panel_draw(void)
{
	int upload = 0, pw, ph;
	video_panel_size(&pw, &ph);
	if (pw <= 0 || ph <= 0) return;
	ui_init();
	if (panel_msg[0] && panel_msg_until && SDL_GetTicks() >= panel_msg_until) {
		panel_msg[0] = 0; panel_msg_until = 0; panel_dirty = 1;
	}
	if (session_start) {
		long now = (long)(time(0) - session_start) / 60;
		if (now != last_clock) { last_clock = now; panel_dirty = 1; }
	}
	if (panel_dirty || panel_c.w != pw || panel_c.h != ph) {
		panel_render(pw, ph);
		panel_dirty = 0;
		upload = 1;
	}
	video_draw_ui(panel_c.px, panel_c.w, panel_c.h, upload, 0);
}

/* ------------------------------------------------------------------ save slots */

void gba10_set_slot(int slot)
{
	char msg[48];
	savestate_slot = (u32)(slot % SLOT_COUNT);
	snprintf(msg, sizeof(msg), "Đã chọn ô lưu %d", (int)savestate_slot + 1);
	gba10_panel_message(msg);
}

void gba10_next_slot(void) { gba10_set_slot((int)(savestate_slot % SLOT_COUNT) + 1); }

int gba10_rom_count(void) { return mya_lib_scan(); }

/* ------------------------------------------------------------------ game list screens */

/* Home = your background picture + 4 favourite games; Play list = the carousel (was "Trang chủ");
   SCR_BG = choosing the Home background (opened from Home) */
enum { SCR_HOME = 0, SCR_PLAY = 1, SCR_LIB = 2, SCR_RECENT = 3, SCR_SET = 4, SCR_BG = 5 };

static MyaCanvas scr;
static int screen = SCR_HOME;
static int filter = 0;                 /* 0 = all, 1.. = system + 1 */
static int home_cur = 0, lib_sel = 0, lib_top_row = 0;
static float anim_pos = 0.0f;           /* Play list carousel position (eases towards home_cur) */
static void card_cache_reset(void);
static char query[48] = "";
static int searching = 0;
static int list[1024], list_n = 0;
static char toast[128] = "";
static u32 toast_until = 0;
static MyaImage gear_w, gear_d;

static const char *tab_label(int i) { return i == 0 ? "Tất cả" : mya_systems[i - 1].label; }

static int lower_contains(const char *hay, const char *needle)
{
	char a[160], b[64];
	int i;
	if (!needle[0]) return 1;
	for (i = 0; hay[i] && i < 159; i++) a[i] = (char)tolower((unsigned char)hay[i]);
	a[i] = 0;
	for (i = 0; needle[i] && i < 63; i++) b[i] = (char)tolower((unsigned char)needle[i]);
	b[i] = 0;
	return strstr(a, b) != 0;
}

static void build_list(void)
{
	int i, n = mya_lib_count();
	list_n = 0;
	for (i = 0; i < n && list_n < 1024; i++) {
		MyaGame *g = mya_lib_game(i);
		if (filter && g->sys != filter - 1) continue;
		if (screen == SCR_RECENT && !g->last) continue;
		if (screen == SCR_LIB && !lower_contains(g->name, query)) continue;
		list[list_n++] = i;
	}
	if (home_cur >= list_n) home_cur = list_n ? list_n - 1 : 0;
	anim_pos = (float)home_cur;          /* new list: no slide */
	card_cache_reset();
	if (lib_sel >= list_n) lib_sel = list_n ? list_n - 1 : 0;
}

static MyaGame *sel_game(void)
{
	if (!list_n) return 0;
	return mya_lib_game(list[screen == SCR_PLAY ? home_cur : lib_sel]);
}

static MyaGame *last_played(void)
{
	int j, best = -1;
	for (j = 0; j < mya_lib_count(); j++)
		if (mya_lib_game(j)->last && (best < 0 || mya_lib_game(j)->last > mya_lib_game(best)->last)) best = j;
	return best < 0 ? 0 : mya_lib_game(best);
}

static void say(const char *t)
{
	snprintf(toast, sizeof(toast), "%s", t);
	toast_until = SDL_GetTicks() + 2800;
}

/* hit areas for touch (screen pixels); the last one added wins */
typedef struct { int x, y, w, h, kind, val; } Hit;
enum { HIT_TAB = 1, HIT_NAV, HIT_CARD, HIT_CELL, HIT_SEARCH, HIT_READ, HIT_GEAR,
       HIT_FAV, HIT_FDEL, HIT_FEDIT, HIT_BGBTN,
       HIT_SCLOSE, HIT_SNOP, HIT_STAB, HIT_SROW, HIT_SPIN,
       HIT_BTAB, HIT_BTHUMB, HIT_BUSE, HIT_BDEF, HIT_COVER };
static Hit hits[128];
static int nhits;
static void hit(int x, int y, int w, int h, int kind, int val)
{
	if (nhits < 128) { hits[nhits].x = x; hits[nhits].y = y; hits[nhits].w = w; hits[nhits].h = h; hits[nhits].kind = kind; hits[nhits].val = val; nhits++; }
}

/* ------------------------------------------------------------------ Home: favourites + background */

#define HOME_CFG   "/accounts/1000/shared/misc/gbaemu/home.txt"
#define HOME_CACHE "/accounts/1000/shared/misc/gbaemu/home_bg.565"
#define FAVS 4

static char fav_key[FAVS][160];        /* MyaGame.key ("gbc/file.gbc"), "" = empty */
static char bg_src[512];               /* chosen picture, "" = the built-in one */
static int  home_loaded = 0;
static int  fav_sel = 0, fav_edit = 0;
static uint16_t *bg_px;                /* background at screen size */
static int  bg_w, bg_h, bg_tried = 0;

static void home_load(void)
{
	FILE *f;
	char line[600];
	int n = 0;
	if (home_loaded) return;
	home_loaded = 1;
	f = fopen(HOME_CFG, "r");
	if (!f) return;
	while (fgets(line, sizeof(line), f)) {
		size_t l = strlen(line);
		while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
		if (n == 0) snprintf(bg_src, sizeof(bg_src), "%s", line);
		else if (n <= FAVS) snprintf(fav_key[n - 1], sizeof(fav_key[0]), "%s", line);
		n++;
	}
	fclose(f);
}

static void home_save(void)
{
	FILE *f = fopen(HOME_CFG ".tmp", "w");
	int i, ok;
	if (!f) return;
	fprintf(f, "%s\n", bg_src);
	for (i = 0; i < FAVS; i++) fprintf(f, "%s\n", fav_key[i]);
	ok = !ferror(f);
	if (fclose(f) != 0) ok = 0;
	if (ok) rename(HOME_CFG ".tmp", HOME_CFG); else remove(HOME_CFG ".tmp");
}

static MyaGame *fav_game(int i)
{
	int j;
	if (i < 0 || i >= FAVS || !fav_key[i][0]) return 0;
	for (j = 0; j < mya_lib_count(); j++) if (!strcmp(mya_lib_game(j)->key, fav_key[i])) return mya_lib_game(j);
	return 0;                          /* not found (SD card out?): shown as empty, key kept */
}

static int fav_count(void)
{
	int i, n = 0;
	for (i = 0; i < FAVS; i++) if (fav_game(i)) n++;
	return n;
}

static void bg_cache_write(const uint16_t *px, int w, int h)
{
	FILE *f = fopen(HOME_CACHE ".tmp", "wb");
	uint16_t wh[2];
	int ok;
	if (!f) return;
	wh[0] = (uint16_t)w; wh[1] = (uint16_t)h;
	fwrite("MYT1", 1, 4, f);
	fwrite(wh, 2, 2, f);
	fwrite(px, 2, (size_t)w * h, f);
	ok = !ferror(f);
	if (fclose(f) != 0) ok = 0;
	if (ok) rename(HOME_CACHE ".tmp", HOME_CACHE); else remove(HOME_CACHE ".tmp");
}

/* the chosen picture is converted once to the screen size and kept in home_bg.565 */
static void bg_load(int w, int h)
{
	if (bg_px && bg_w == w && bg_h == h) return;
	if (bg_tried) return;
	bg_tried = 1;
	free(bg_px); bg_px = 0;
	if (bg_src[0]) {
		FILE *f = fopen(HOME_CACHE, "rb");
		if (f) {
			char magic[4];
			uint16_t wh[2];
			if (fread(magic, 1, 4, f) == 4 && !memcmp(magic, "MYT1", 4) && fread(wh, 2, 2, f) == 2 && wh[0] == w && wh[1] == h) {
				bg_px = (uint16_t *)malloc((size_t)w * h * 2);
				if (bg_px && fread(bg_px, 2, (size_t)w * h, f) != (size_t)w * h) { free(bg_px); bg_px = 0; }
			}
			fclose(f);
		}
		if (!bg_px) {
			bg_px = mya_image_load565(bg_src, w, h);
			if (bg_px) bg_cache_write(bg_px, w, h);
			else SLOG("[UI] background %s unreadable, using the default", bg_src);
		}
	}
	if (!bg_px) bg_px = mya_image_load565(native_path("home_bg.jpg"), w, h);
	bg_w = w; bg_h = h;
}

/* ------------------------------------------------------------------ "Gắn game" sheet */

static int sheet_slot = -1;            /* favourite slot being filled, -1 = closed */
static int sheet_filter = 0, sheet_sel = 0, sheet_top = 0;
static int sheet_list[1024], sheet_n = 0;

static void sheet_build(void)
{
	int i;
	sheet_n = 0;
	for (i = 0; i < mya_lib_count() && sheet_n < 1024; i++)
		if (!sheet_filter || mya_lib_game(i)->sys == sheet_filter - 1) sheet_list[sheet_n++] = i;
	if (sheet_sel >= sheet_n) sheet_sel = sheet_n ? sheet_n - 1 : 0;
}

static void sheet_open(int slot)
{
	int i;
	if (!mya_lib_count()) { say("Chưa có game nào: chép ROM vào misc/roms"); return; }
	sheet_slot = slot; sheet_filter = 0; sheet_sel = 0; sheet_top = 0;
	sheet_build();
	if (fav_game(slot))   /* replacing: start on the current game */
		for (i = 0; i < sheet_n; i++) if (mya_lib_game(sheet_list[i]) == fav_game(slot)) sheet_sel = i;
}

static void sheet_pin(void)
{
	int i;
	MyaGame *g;
	if (sheet_slot < 0 || !sheet_n) return;
	g = mya_lib_game(sheet_list[sheet_sel]);
	for (i = 0; i < FAVS; i++) if (i != sheet_slot && !strcmp(fav_key[i], g->key)) fav_key[i][0] = 0;   /* no duplicates */
	snprintf(fav_key[sheet_slot], sizeof(fav_key[0]), "%s", g->key);
	fav_sel = sheet_slot;
	home_save();
	sheet_slot = -1;
}

static int sheet_rows_visible(void) { int n = (scr.h - U(214)) / U(64); return n < 1 ? 1 : n; }

static void sheet_clamp(void)
{
	int vis = sheet_rows_visible();
	if (sheet_sel < sheet_top) sheet_top = sheet_sel;
	if (sheet_sel >= sheet_top + vis) sheet_top = sheet_sel - vis + 1;
	if (sheet_top > sheet_n - vis) sheet_top = sheet_n - vis;
	if (sheet_top < 0) sheet_top = 0;
}

/* ------------------------------------------------------------------ background picker */

#define MAX_PICS 400
typedef struct { char path[256]; long mtime; } Pic;
static Pic pics[MAX_PICS];
static int pic_n = 0, pic_sel = 0, pic_tab = 0;
static uint16_t *pic_thumb[MAX_PICS];
static uint16_t *pic_full;             /* selected picture at screen size (what Home would show) */
static int pic_full_idx = -1;
static int pic_fw, pic_fh;           /* size of pic_full */
static int pick_cover = 0;             /* the picker is choosing a game cover, not the Home background */
static char cover_key[160];            /* MyaGame.key of that game */
static void card_cache_reset(void);
static const char *bg_tab_names[4] = { "Ảnh", "Camera", "Tải về", "Thẻ nhớ" };
static const char *bg_tab_dirs[4][3] = {
	{ "/accounts/1000/shared/photos", 0, 0 },
	{ "/accounts/1000/shared/camera", 0, 0 },
	{ "/accounts/1000/shared/downloads", 0, 0 },
	{ "/accounts/1000/removable/sdcard/photos", "/accounts/1000/removable/sdcard/camera", "/accounts/1000/removable/sdcard/downloads" } };

static int is_picture(const char *name)
{
	const char *e = strrchr(name, '.');
	if (!e) return 0;
	return !strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg") || !strcasecmp(e, ".png");
}

static void pics_scan_dir(const char *dir, int depth)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	if (!d) return;
	while ((e = readdir(d)) && pic_n < MAX_PICS) {
		char p[512];
		struct stat st;
		if (e->d_name[0] == '.') continue;
		snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
		if (stat(p, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) { if (depth < 2) pics_scan_dir(p, depth + 1); continue; }
		if (!is_picture(e->d_name) || strlen(p) >= sizeof(pics[0].path) || st.st_size < 1024) continue;
		snprintf(pics[pic_n].path, sizeof(pics[0].path), "%s", p);
		pics[pic_n].mtime = (long)st.st_mtime;
		pic_n++;
	}
	closedir(d);
}

static int cmp_pic(const void *a, const void *b)
{
	const Pic *x = (const Pic *)a, *y = (const Pic *)b;
	return y->mtime > x->mtime ? 1 : (y->mtime < x->mtime ? -1 : 0);   /* newest first */
}

static void pics_free(void)
{
	int i;
	for (i = 0; i < MAX_PICS; i++) { free(pic_thumb[i]); pic_thumb[i] = 0; }
	free(pic_full); pic_full = 0; pic_full_idx = -1;
}

static void pics_scan(int tab)
{
	int i;
	pics_free();
	pic_n = 0; pic_sel = 0; pic_tab = tab;
	for (i = 0; i < 3; i++) if (bg_tab_dirs[tab][i]) pics_scan_dir(bg_tab_dirs[tab][i], 0);
	qsort(pics, pic_n, sizeof(Pic), cmp_pic);
	SLOG("[UI] %d pictures in %s", pic_n, bg_tab_names[tab]);
}

static int strip_first(void)
{
	int f = pic_sel - 2;
	if (f > pic_n - 5) f = pic_n - 5;
	if (f < 0) f = 0;
	return f;
}

/* one slow step per frame (decoding a camera photo takes a moment): the selected picture first,
   then the visible thumbnails. Returns 1 when something was decoded (redraw). */
static int pics_work(void)
{
	int i, f;
	if (screen != SCR_BG || !pic_n) return 0;
	if (pic_full_idx != pic_sel) {
		free(pic_full);
		pic_fw = pick_cover ? U(300) : scr.w; pic_fh = pick_cover ? U(300) : scr.h;   /* cover = the big (square) card */
		pic_full = mya_image_load565(pics[pic_sel].path, pic_fw, pic_fh);
		pic_full_idx = pic_sel;
		if (!pic_full) say("Không mở được ảnh này");
		return 1;
	}
	f = strip_first();
	for (i = 0; i < pic_n; i++)   /* keep memory small: only thumbnails near the strip */
		if (pic_thumb[i] && (i < f - 5 || i > f + 10)) { free(pic_thumb[i]); pic_thumb[i] = 0; }
	for (i = f; i < f + 5 && i < pic_n; i++)
		if (!pic_thumb[i]) {
			pic_thumb[i] = mya_image_load565(pics[i].path, U(124), U(92));
			if (!pic_thumb[i]) pic_thumb[i] = (uint16_t *)calloc((size_t)U(124) * U(92), 2);   /* unreadable: grey box */
			return 1;
		}
	return 0;
}

static void bg_use(void)
{
	if (pick_cover || !pic_full || pic_full_idx != pic_sel) return;
	free(bg_px);
	bg_px = pic_full; bg_w = scr.w; bg_h = scr.h; bg_tried = 1;
	pic_full = 0; pic_full_idx = -1;
	snprintf(bg_src, sizeof(bg_src), "%s", pics[pic_sel].path);
	bg_cache_write(bg_px, bg_w, bg_h);
	home_save();
}

static void bg_default(void)
{
	free(bg_px); bg_px = 0; bg_tried = 0;
	bg_src[0] = 0;
	remove(HOME_CACHE);
	home_save();
}

/* ------------------------------------------------------------------ drawing helpers */

static void draw_header(MyaCanvas *c, int on_image)
{
	int x = U(22);
	if (logo.rgba) mya_image_draw(c, &logo, x, U(18), U(40), U(40), U(9));
	x += U(52);
	x += mya_text(c, MYA_SEMI, U(22), x, U(23), "MYA", on_image ? C_WHITE : C_INK, 0) + U(8);
	mya_text(c, MYA_LIGHT, U(22), x, U(23), "Games", on_image ? MYA_RGB(0xFF, 0xB4, 0x9A) : C_ORANGE, 0);
	/* settings: gear, top right */
	mya_circle(c, c->w - U(41), U(39), U(19), on_image ? C_INK : C_FIELD, on_image ? 150 : 255);
	if (on_image ? gear_w.rgba : gear_d.rgba) mya_image_draw(c, on_image ? &gear_w : &gear_d, c->w - U(52), U(28), U(22), U(22), 0);
	hit(c->w - U(70), U(10), U(60), U(60), HIT_GEAR, 0);
}

static void draw_tabs_at(MyaCanvas *c, int x, int y, int cur, int kind, int n, const char **names)
{
	int i;
	for (i = 0; i < n; i++) {
		const char *t = names ? names[i] : tab_label(i);
		int w;
		if (i == cur) w = pill(c, x, y, U(40), U(16), t, MYA_SEMI, U(16), C_INK, C_WHITE, 0);
		else { w = mya_text_width(MYA_LIGHT, U(16), t) + U(20); mya_text(c, MYA_LIGHT, U(16), x + U(10), y + U(9), t, C_GREY, 0); }
		hit(x, y, w, U(40), kind, i);
		x += w + U(6);
	}
}

static void draw_tabs(MyaCanvas *c, int y) { draw_tabs_at(c, U(22), y, filter, HIT_TAB, SYS_COUNT + 1, 0); }

/* the game the orange button plays */
static MyaGame *nav_game(void)
{
	if (screen == SCR_HOME) return fav_game(fav_sel);
	if (screen == SCR_PLAY || screen == SCR_LIB || screen == SCR_RECENT) return sel_game();
	return last_played();
}

static void draw_play_triangle(MyaCanvas *c, int x, int y, int h, uint32_t rgb)
{
	int j;
	for (j = 0; j < h; j++) {
		int w = (j < h / 2 ? j : h - 1 - j) * 2 * 9 / 10;
		if (w > 0) mya_rect(c, x, y + j, w, 1, rgb, 255);
	}
}

/* bottom bar (mẫu A): Home · Play list · [Chơi / Chơi tiếp] · Thư viện · Gần đây */
static void draw_nav(MyaCanvas *c)
{
	static const char *names[4] = { "Home", "Play list", "Thư viện", "Gần đây" };
	static const int scr_of[4] = { SCR_HOME, SCR_PLAY, SCR_LIB, SCR_RECENT };
	static const int cx_of[4] = { 72, 196, 524, 648 };
	int i, y = c->h - U(70), active = screen == SCR_BG ? (pick_cover ? SCR_PLAY : SCR_HOME) : screen;
	MyaGame *g = nav_game();
	const char *label = g && g->last ? "Chơi tiếp" : "Chơi";
	mya_rect(c, 0, y, c->w, U(70), C_WHITE, 255);
	mya_rect(c, 0, y, c->w, 1 > U(1) ? 1 : U(1), C_LINE, 255);
	for (i = 0; i < 4; i++) {
		int on = scr_of[i] == active, cx = U(cx_of[i]);
		mya_text_center(c, on ? MYA_SEMI : MYA_LIGHT, U(13), cx, y + U(26), names[i], on ? C_INK : C_GREY, 0);
		hit(cx - U(60), y, U(120), U(70), HIT_NAV, scr_of[i]);
	}
	/* the one play button: rounded rectangle in the middle */
	{
		int bw = U(170), bh = U(50), bx = U(360) - bw / 2, by = y + (U(70) - bh) / 2;
		int tw = mya_text_width(MYA_SEMI, U(16), label), th = U(14), gx;
		mya_shadow(c, bx, by, bw, bh, U(14), U(6), 50);
		mya_round(c, bx, by, bw, bh, U(14), C_ORANGE, 255);
		gx = bx + (bw - (th * 9 / 10 + U(10) + tw)) / 2;
		draw_play_triangle(c, gx, by + (bh - th) / 2, th, C_WHITE);
		mya_text(c, MYA_SEMI, U(16), gx + th * 9 / 10 + U(10), by + (bh - U(16) * 13 / 10) / 2, label, C_WHITE, 0);
		hit(bx - U(6), y, bw + U(12), U(70), HIT_READ, 0);
	}
}

static void draw_card(MyaCanvas *c, MyaGame *g, int x, int y, int w, int h, int r, int big, int shadow)
{
	const MyaSystem *ms = &mya_systems[g->sys];
	int tw, th;
	const uint16_t *th565 = mya_lib_thumb(g, &tw, &th);
	if (shadow) mya_shadow(c, x, y, w, h, r, U(10), 70);
	mya_round_vgrad(c, x, y, w, h, r, ms->c1, ms->c2);
	if (th565) mya_blit565_cover(c, th565, tw, th, x, y, w, h, r);
	else {
		int i;
		for (i = 0; i < w; i += U(16))   /* soft pixel stripes in the lower part */
			mya_rect(c, x + i, y + h * 58 / 100, U(8), h * 42 / 100 - r / 2, C_WHITE, 26);
		if (big) mya_text_center(c, MYA_SEMI, h / 8, x + w / 2, y + h * 34 / 100, ms->label, C_WHITE, w - U(20));
	}
	if (g->saved && big && h > U(250)) pill(c, x + U(12), y + U(12), U(26), U(10), "Đã lưu", MYA_SEMI, U(12), MYA_RGB(0x2A, 0x2A, 0x30), C_WHITE, 0);
}

static const char *library_empty_title(void)
{
	return mya_lib_count() ? "Không có game ở mục này" : "Chưa có game nào";
}

static void game_sub(const MyaGame *g, char *sub, int n)
{
	if (g->secs) { char t[32]; fmt_time(g->secs, t, sizeof(t)); snprintf(sub, n, "%s%s", g->saved ? "Đã lưu · " : "", t); }
	else snprintf(sub, n, "Chưa chơi");
}

/* ------------------------------------------------------------------ screens */

static void render_home(MyaCanvas *c)
{
	int i, j, x, y;
	char t[64];
	time_t now = time(0);
	struct tm tmv;
	bg_load(c->w, c->h);
	if (bg_px) mya_blit565_cover(c, bg_px, bg_w, bg_h, 0, 0, c->w, c->h, 0);
	else mya_round_vgrad(c, 0, 0, c->w, c->h, 0, MYA_RGB(0x6B, 0x4F, 0xD8), MYA_RGB(0xEE, 0x52, 0x23));
	for (j = 0; j < U(250); j += 2)   /* dark top for the white text */
		mya_rect(c, 0, j, c->w, 2, MYA_RGB(10, 10, 20), 150 * (U(250) - j) / U(250));
	draw_header(c, 1);

	localtime_r(&now, &tmv);
	mya_text(c, MYA_LIGHT, U(14), U(26), U(92), tmv.tm_hour < 11 ? "Chào buổi sáng" : (tmv.tm_hour < 18 ? "Chào buổi chiều" : "Chào buổi tối"), C_WHITE, 0);
	mya_text(c, MYA_SEMI, U(30), U(26), U(112), "Góc game của Mya", C_WHITE, U(660));
	{   /* Đổi ảnh nền */
		int w = mya_text_width(MYA_SEMI, U(14), "Đổi ảnh nền") + U(36);
		mya_round(c, U(24), U(176), w, U(40), U(20), C_INK, 160);
		mya_text(c, MYA_SEMI, U(14), U(24) + U(18), U(176) + (U(40) - U(14) * 13 / 10) / 2, "Đổi ảnh nền", C_WHITE, 0);
		hit(U(24), U(170), w, U(52), HIT_BGBTN, 0);
	}

	/* favourites card */
	mya_round(c, U(20), U(340), U(680), U(270), U(26), C_WHITE, 242);
	snprintf(t, sizeof(t), "Game yêu thích · %d/%d", fav_count(), FAVS);
	mya_circle(c, U(48), U(370), U(6), C_ORANGE, 255);
	mya_text(c, MYA_SEMI, U(18), U(62), U(358), t, C_INK, 0);
	{
		const char *e = fav_edit ? "Xong" : "Sửa";
		int w = mya_text_width(MYA_REGULAR, U(14), e);
		mya_text(c, MYA_REGULAR, U(14), U(678) - w, U(361), e, C_ORANGE, 0);
		hit(U(678) - w - U(24), U(344), w + U(40), U(48), HIT_FEDIT, 0);
	}
	for (i = 0; i < FAVS; i++) {
		MyaGame *g = fav_game(i);
		x = U(42 + i * 160); y = U(398);
		if (g) {
			char sub[64], num[4];
			if (i == fav_sel && !fav_edit) mya_round(c, x - U(4), y - U(4), U(154), U(154), U(17), C_ORANGE, 255);
			draw_card(c, g, x, y, U(146), U(146), U(14), 1, 0);
			snprintf(num, sizeof(num), "%d", i + 1);
			mya_text(c, MYA_SEMI, U(24), x + U(10), y + U(4), num, C_WHITE, 0);
			mya_text(c, MYA_REGULAR, U(13), x, y + U(154), g->name, C_INK, U(146));
			game_sub(g, sub, sizeof(sub));
			mya_text(c, MYA_LIGHT, U(12), x, y + U(173), sub, C_GREY, U(146));
			hit(x, y, U(146), U(194), HIT_FAV, i);
			if (fav_edit) {   /* × to remove */
				mya_circle(c, x + U(128), y + U(18), U(14), C_INK, 220);
				mya_text_center(c, MYA_SEMI, U(16), x + U(128), y + U(7), "×", C_WHITE, 0);
				hit(x + U(96), y, U(50), U(50), HIT_FDEL, i);
			}
		} else {
			mya_round(c, x, y, U(146), U(146), U(14), MYA_RGB(0xCF, 0xCF, 0xD6), 255);
			mya_round(c, x + U(2), y + U(2), U(142), U(142), U(12), MYA_RGB(0xFA, 0xFA, 0xFB), 255);
			mya_text_center(c, MYA_LIGHT, U(30), x + U(73), y + U(34), "+", C_GREY, 0);
			mya_text_center(c, MYA_LIGHT, U(14), x + U(73), y + U(84), "Gắn game", C_GREY, 0);
			hit(x, y, U(146), U(194), HIT_FAV, i);
		}
	}
}

/* indices of the cards in view, farthest first (the middle one is drawn last, on top) */
static void play_order(int *order, int *no)
{
	int k, a, b, lo = (int)floorf(anim_pos) - 2, hi = (int)ceilf(anim_pos) + 2;
	*no = 0;
	for (k = lo; k <= hi; k++) if (k >= 0 && k < list_n && fabsf(k - anim_pos) < 1.9f && *no < 6) order[(*no)++] = k;
	for (a = 0; a < *no; a++)
		for (b = a + 1; b < *no; b++)
			if (fabsf(order[b] - anim_pos) > fabsf(order[a] - anim_pos)) { int t = order[a]; order[a] = order[b]; order[b] = t; }
}

static int play_nearest(void)
{
	int k = (int)floorf(anim_pos + 0.5f);
	if (k >= list_n) k = list_n - 1;
	if (k < 0) k = 0;
	return k;
}

/* title + badge + stats under the middle card; dy shifts it (title strip canvas) */
static void draw_play_title(MyaCanvas *c, MyaGame *g, int dy)
{
	char a[64], b[64], line[200];
	int tw = mya_text_width(MYA_SEMI, U(22), g->name), bw = mya_text_width(MYA_SEMI, U(12), mya_systems[g->sys].label) + U(20), x;
	if (tw > U(560)) tw = U(560);
	x = U(360) - (tw + U(10) + bw) / 2;
	mya_text(c, MYA_SEMI, U(22), x, U(500) + dy, g->name, C_INK, U(560));
	pill(c, x + tw + U(10), U(504) + dy, U(24), U(10), mya_systems[g->sys].label, MYA_SEMI, U(12), mya_systems[g->sys].badge, C_WHITE, 0);
	fmt_when(g->last, a, sizeof(a));
	if (g->secs) { fmt_time(g->secs, b, sizeof(b)); snprintf(line, sizeof(line), "%s  •  %s%s", a, b, g->saved ? "  •  Có bản lưu" : ""); }
	else snprintf(line, sizeof(line), "%s", a);
	mya_text_center(c, MYA_LIGHT, U(14), U(360), U(540) + dy, line, C_GREY, U(660));
}

static void render_play(MyaCanvas *c)
{
	int k;
	draw_tabs(c, U(76));
	if (!list_n) {
		int y = U(150);
		mya_text(c, MYA_SEMI, U(24), U(40), y, library_empty_title(), C_INK, U(640)); y += U(50);
		if (!mya_lib_count()) {
			mya_text(c, MYA_LIGHT, U(15), U(40), y, "Chép game vào misc/roms trong bộ nhớ máy hoặc thẻ nhớ:", C_SOFT, U(640)); y += U(30);
			mya_text(c, MYA_LIGHT, U(15), U(40), y, "gba (.gba)  ·  gbc (.gb .gbc)  ·  nes (.nes)", C_SOFT, U(640)); y += U(26);
			mya_text(c, MYA_LIGHT, U(15), U(40), y, "snes (.smc .sfc)  ·  sega (.md .gen .bin .sms .gg)", C_SOFT, U(640));
		}
		return;
	}
	hit(0, U(140), c->w, U(320), HIT_CARD, 0);   /* tap left / right side = previous / next, swipe = drag */
	{   /* change the cover of the game in the middle */
		int w = mya_text_width(MYA_REGULAR, U(13), "Đổi ảnh bìa") + U(40);
		pill_outline(c, U(360) - w / 2, U(580), U(34), U(20), "Đổi ảnh bìa", U(13), MYA_RGB(0xDA, 0xDA, 0xDF), C_SOFT);
		hit(U(360) - w / 2 - U(10), U(574), w + U(20), U(46), HIT_COVER, 0);
	}
	if (sheet_slot < 0) return;                  /* cards + title are GPU layers (play_composite) */
	/* under the "Gắn game" sheet: drawn in software, still */
	{
		int order[6], no = 0, a, b;
		play_order(order, &no);
		for (a = 0; a < no; a++) {
			float d = order[a] - anim_pos, t = fabsf(d) < 1.0f ? fabsf(d) : 1.0f;
			int w = U(300 - 48 * t), h = w, cx = U(360 + d * 392);
			(void)b;
			draw_card(c, mya_lib_game(list[order[a]]), cx - w / 2, U(150 + 24 * t), w, h, U(22 - 2 * t), t < 0.5f, t < 0.35f);
		}
	}
	k = play_nearest();
	draw_play_title(c, mya_lib_game(list[k]), 0);
}

/* ---- Play list on the GPU: every card is drawn once into its own texture (card + shadow on white),
   the title strip too; a frame is then only the background texture plus a few scaled quads. */
#define CARD_PAD   14                  /* layout units of white around a card (room for its shadow) */
#define CARD_SLOTS 8                   /* GPU layers 0..7 = cards, 8 = title strip */
#define LAYER_TITLE 8
static int card_slot_idx[CARD_SLOTS] = { -1, -1, -1, -1, -1, -1, -1, -1 };
static MyaCanvas card_c, title_c;
static int title_idx = -1;

static void card_cache_reset(void)
{
	int i;
	for (i = 0; i < CARD_SLOTS; i++) card_slot_idx[i] = -1;
	title_idx = -1;
}

/* layer holding list[idx]'s card, drawing + uploading it if needed (render = 0: only look up) */
static int card_layer(int idx, int render)
{
	int i, far = 0;
	float worst = -1.0f;
	for (i = 0; i < CARD_SLOTS; i++) if (card_slot_idx[i] == idx) return i;
	if (!render) return -1;
	for (i = 0; i < CARD_SLOTS; i++) {   /* free slot, else the card farthest from view */
		float dist = card_slot_idx[i] < 0 ? 1e9f : fabsf(card_slot_idx[i] - anim_pos);
		if (dist > worst) { worst = dist; far = i; }
	}
	mya_canvas_alloc(&card_c, U(300 + 2 * CARD_PAD), U(300 + 2 * CARD_PAD));
	if (!card_c.px) return -1;
	mya_clear(&card_c, C_WHITE);
	draw_card(&card_c, mya_lib_game(list[idx]), U(CARD_PAD), U(CARD_PAD), U(300), U(300), U(22), 1, 1);
	video_layer_upload(far, card_c.px, card_c.w, card_c.h);
	card_slot_idx[far] = idx;
	return far;
}

static void play_composite(void)
{
	int order[6], no = 0, a, k;
	play_order(order, &no);
	for (a = 0; a < no; a++) {
		float d = order[a] - anim_pos, t = fabsf(d) < 1.0f ? fabsf(d) : 1.0f;
		float s = 1.0f - 0.16f * t;    /* 300 -> 252 */
		int layer = card_layer(order[a], 1);
		int w = (int)(U(300 + 2 * CARD_PAD) * s + 0.5f), h = w;
		int cx = (int)(U(360) + d * U(392) + 0.5f), top = U(150 + 24 * t) - (int)(U(CARD_PAD) * s);
		if (layer >= 0) video_layer_draw(layer, cx - w / 2, top, w, h);
	}
	k = play_nearest();
	if (title_idx != k) {   /* title + stats of the card in the middle */
		mya_canvas_alloc(&title_c, scr.w, U(80));
		if (title_c.px) {
			mya_clear(&title_c, C_WHITE);
			draw_play_title(&title_c, mya_lib_game(list[k]), -U(492));
			video_layer_upload(LAYER_TITLE, title_c.px, title_c.w, title_c.h);
			title_idx = k;
		}
	}
	video_layer_draw(LAYER_TITLE, 0, U(492), title_c.w, title_c.h);
}

/* idle: draw the next card a swipe could bring in, so it is ready (one per call) */
static int play_prefetch(void)
{
	static const int off[4] = { 1, -1, 2, -2 };
	int i;
	for (i = 0; i < 4; i++) {
		int idx = home_cur + off[i];
		if (idx < 0 || idx >= list_n || card_layer(idx, 0) >= 0) continue;
		card_layer(idx, 1);
		return 1;
	}
	return 0;
}

static void render_grid(MyaCanvas *c, int top_y)
{
	int i, rows_vis, sel_row = lib_sel / 4;
	int cell_h = U(220);
	rows_vis = (c->h - U(70) - top_y) / cell_h + 1;
	if (sel_row < lib_top_row) lib_top_row = sel_row;
	if (sel_row > lib_top_row + (rows_vis > 1 ? rows_vis - 2 : 0)) lib_top_row = sel_row - (rows_vis > 1 ? rows_vis - 2 : 0);
	if (lib_top_row < 0) lib_top_row = 0;
	for (i = lib_top_row * 4; i < list_n; i++) {
		int col = i % 4, row = i / 4 - lib_top_row;
		int x = U(22 + col * 172), y = top_y + row * cell_h;
		MyaGame *g = mya_lib_game(list[i]);
		char sub[64];
		if (y > c->h - U(70)) break;
		if (i == lib_sel) mya_round(c, x - U(5), y - U(5), U(168), U(168), U(18), C_ORANGE, 255);
		draw_card(c, g, x, y, U(158), U(158), U(14), 0, 0);
		{ int tw_, th_; if (!mya_lib_thumb(g, &tw_, &th_)) mya_text_center(c, MYA_SEMI, U(15), x + U(79), y + U(64), mya_systems[g->sys].label, C_WHITE, U(150)); }   /* label only on plain cards */
		mya_text(c, MYA_REGULAR, U(13), x, y + U(166), g->name, C_INK, U(158));
		game_sub(g, sub, sizeof(sub));
		mya_text(c, MYA_LIGHT, U(12), x, y + U(186), sub, C_GREY, U(158));
		hit(x, y, U(158), U(202), HIT_CELL, i);
	}
	if (!list_n)
		mya_text(c, MYA_LIGHT, U(16), U(22), top_y + U(16),
		         screen == SCR_RECENT ? "Chưa chơi game nào" : (query[0] ? "Không tìm thấy game" : "Không có game ở mục này"), C_GREY, 0);
}

static void render_library(MyaCanvas *c)
{
	int y = U(72);
	mya_round(c, U(22), y, U(676), U(44), U(22), searching ? C_HALO : C_FIELD, 255);
	if (query[0] || searching) {
		char t[64];
		snprintf(t, sizeof(t), "%s%s", query, searching ? "|" : "");
		mya_text(c, MYA_REGULAR, U(15), U(44), y + U(11), t, C_INK, U(620));
	} else mya_text(c, MYA_LIGHT, U(15), U(44), y + U(11), "Tìm game…  (F để gõ)", C_GREY, 0);
	hit(U(22), y, U(676), U(44), HIT_SEARCH, 0);
	draw_tabs(c, U(128));
	render_grid(c, U(184));
}

static void render_recent(MyaCanvas *c)
{
	mya_text(c, MYA_SEMI, U(24), U(22), U(76), "Gần đây", C_INK, 0);
	render_grid(c, U(130));
}

/* a PlayStation BIOS in misc/roms/ps1 (PCSX ReARMed runs many games without one) */
static int ps1_bios(void)
{
	static const char *names[] = { "scph5501.bin", "scph1001.bin", "scph7001.bin", "scph5500.bin", "scph5502.bin", "scph101.bin", "psxonpsp660.bin", 0 };
	char p[256];
	struct stat st;
	int i;
	for (i = 0; names[i]; i++) {
		snprintf(p, sizeof(p), "/accounts/1000/shared/misc/roms/ps1/%s", names[i]);
		if (stat(p, &st) == 0) return 1;
	}
	return 0;
}

static void render_settings(MyaCanvas *c)
{
	int s, y = U(76), n[SYS_COUNT], i;
	char t[160];
	memset(n, 0, sizeof(n));
	for (i = 0; i < mya_lib_count(); i++) n[mya_lib_game(i)->sys]++;
	mya_text(c, MYA_SEMI, U(24), U(22), y, "Cài đặt", C_INK, 0);
	y += U(48);
	mya_text(c, MYA_SEMI, U(16), U(22), y, "Thư mục game", C_INK, 0);
	y += U(26);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, "Chép ROM vào misc/roms/<hệ máy> trong máy hoặc trên thẻ nhớ.", C_GREY, U(676));
	y += U(28);
	for (s = 0; s < SYS_COUNT; s++) {   /* two columns: 7 systems */
		int cx = U(s % 2 ? 372 : 22), cy = y + (s / 2) * U(34);
		pill(c, cx, cy, U(26), U(10), mya_systems[s].label, MYA_SEMI, U(12), mya_systems[s].badge, C_WHITE, U(72));
		snprintf(t, sizeof(t), "roms/%s  ·  %d game", mya_systems[s].id, n[s]);
		mya_text(c, MYA_REGULAR, U(14), cx + U(82), cy + U(3), t, C_INK, U(260));
	}
	y += ((SYS_COUNT + 1) / 2) * U(34);
	y += U(8);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, gba10_bios_ok ? "BIOS GBA: đã có (misc/roms/gba/gba_bios.bin)" : "BIOS GBA: chưa có - chép gba_bios.bin vào misc/roms/gba để chơi GBA", gba10_bios_ok ? C_GREY : C_ORANGE, U(676));
	y += U(24);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, ps1_bios() ? "BIOS PS1: đã có (misc/roms/ps1)" : "BIOS PS1: chưa có - nhiều game vẫn chạy; chép scph5501.bin vào misc/roms/ps1 để chạy chuẩn hơn", C_GREY, U(676));
	y += U(34);
	mya_text(c, MYA_SEMI, U(16), U(22), y, "Phím", C_INK, 0);
	y += U(26);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, "Menu: 1-5 đổi màn · Q / P đổi tab · A / D chọn · Enter chơi · F tìm · K quay lại", C_SOFT, U(676)); y += U(22);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, "Trong game: W A S D · L = A · K = B · O / I = X / Y · Q / P = L / R · E / U = L2 / R2", C_SOFT, U(676)); y += U(22);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, "Space = Start · Enter = Select · Z lưu · X tải · chạm “Về menu” để thoát", C_SOFT, U(676)); y += U(34);
	mya_text(c, MYA_LIGHT, U(12), U(22), y, "MYA Games 2.3 · gpSP, Gambatte, FCEUmm, Snes9x 2010, Genesis Plus GX, PCSX ReARMed, FinalBurn Neo", MYA_RGB(0xB0, 0xB0, 0xB6), U(676));
}

static void render_bg(MyaCanvas *c)
{
	int i, f, x, y = U(176);
	char t[64];
	MyaGame *cg = 0;
	if (pick_cover) {
		int j;
		for (j = 0; j < mya_lib_count(); j++) if (!strcmp(mya_lib_game(j)->key, cover_key)) cg = mya_lib_game(j);
	}
	mya_text(c, MYA_SEMI, U(22), U(26), U(78), pick_cover ? "Chọn ảnh bìa" : "Chọn ảnh nền", C_INK, 0);
	draw_tabs_at(c, U(22), U(118), pic_tab, HIT_BTAB, 4, bg_tab_names);
	if (!pic_n) {
		mya_round(c, U(22), y, U(676), U(250), U(18), C_FIELD, 255);
		mya_text_center(c, MYA_LIGHT, U(15), U(360), y + U(100), "Không có ảnh JPG / PNG trong thư mục này", C_GREY, U(640));
	} else if (pick_cover) {   /* the cover is shown in the card's own shape, the game beside it */
		mya_round(c, U(18), y - U(4), U(258), U(258), U(21), C_ORANGE, 255);
		if (pic_full && pic_full_idx == pic_sel) mya_blit565_cover(c, pic_full, pic_fw, pic_fh, U(22), y, U(250), U(250), U(18));
		else {
			mya_round(c, U(22), y, U(250), U(250), U(18), C_FIELD, 255);
			mya_text_center(c, MYA_LIGHT, U(14), U(147), y + U(110), "Đang mở ảnh…", C_GREY, 0);
		}
		mya_text(c, MYA_LIGHT, U(14), U(302), y + U(20), "Ảnh bìa cho", C_GREY, 0);
		mya_text(c, MYA_SEMI, U(22), U(302), y + U(44), cg ? cg->name : "", C_INK, U(390));
		if (cg) pill(c, U(302), y + U(84), U(26), U(10), mya_systems[cg->sys].label, MYA_SEMI, U(12), mya_systems[cg->sys].badge, C_WHITE, 0);
		mya_text(c, MYA_LIGHT, U(13), U(302), y + U(128), "Ảnh được cắt vừa khung thẻ game (vuông).", C_SOFT, U(390));
		mya_text(c, MYA_LIGHT, U(13), U(302), y + U(150), "Chạm ảnh nhỏ bên dưới để xem trước.", C_SOFT, U(390));
	} else {
		mya_round(c, U(18), y - U(4), U(684), U(258), U(21), C_ORANGE, 255);
		if (pic_full && pic_full_idx == pic_sel) mya_blit565_cover(c, pic_full, pic_fw, pic_fh, U(22), y, U(676), U(250), U(18));
		else {
			mya_round(c, U(22), y, U(676), U(250), U(18), C_FIELD, 255);
			mya_text_center(c, MYA_LIGHT, U(15), U(360), y + U(110), "Đang mở ảnh…", C_GREY, 0);
		}
	}
	if (pic_n) {
		{
			const char *nm = strrchr(pics[pic_sel].path, '/');
			snprintf(t, sizeof(t), "%d / %d  ·  %s", pic_sel + 1, pic_n, nm ? nm + 1 : pics[pic_sel].path);
			i = mya_text_width(MYA_REGULAR, U(12), t) + U(24);
			if (i > U(400)) i = U(400);
			mya_round(c, U(684) - i, y + U(206), i, U(30), U(15), C_INK, 160);
			mya_text(c, MYA_REGULAR, U(12), U(684) - i + U(12), y + U(212), t, C_WHITE, i - U(24));
		}
		f = strip_first();
		for (i = f; i < f + 5 && i < pic_n; i++) {
			x = U(22 + (i - f) * 134);
			if (i == pic_sel) mya_round(c, x - U(3), U(439), U(130), U(98), U(14), C_ORANGE, 255);
			if (pic_thumb[i]) mya_blit565_cover(c, pic_thumb[i], U(124), U(92), x, U(442), U(124), U(92), U(12));
			else mya_round(c, x, U(442), U(124), U(92), U(12), C_FIELD, 255);
			hit(x, U(436), U(124), U(104), HIT_BTHUMB, i);
		}
	}
	pill(c, U(22), U(556), U(48), U(10), "Dùng ảnh này", MYA_SEMI, U(16), pic_n ? C_INK : C_FIELD, pic_n ? C_WHITE : C_GREY, U(330));
	hit(U(22), U(550), U(330), U(60), HIT_BUSE, 0);
	pill(c, U(368), U(556), U(48), U(10), pick_cover ? "Bìa mặc định" : "Ảnh mặc định", MYA_REGULAR, U(16), C_FIELD, C_SOFT, U(330));
	hit(U(368), U(550), U(330), U(60), HIT_BDEF, 0);
}

static void render_sheet(MyaCanvas *c)
{
	static const char *tabs[SYS_COUNT + 1];
	int i, vis, y, top = U(110);
	char t[64];
	nhits = 0;   /* the sheet takes all touches; a tap above it closes it */
	hit(0, 0, c->w, c->h, HIT_SCLOSE, 0);
	for (i = 0; i <= SYS_COUNT; i++) tabs[i] = tab_label(i);
	mya_rect(c, 0, 0, c->w, c->h, MYA_RGB(10, 10, 20), 140);
	mya_round(c, 0, top, c->w, c->h - top + U(40), U(26), C_WHITE, 255);
	hit(0, top, c->w, c->h - top, HIT_SNOP, 0);
	mya_round(c, U(332), top + U(14), U(56), U(5), U(3), MYA_RGB(0xD8, 0xD8, 0xDE), 255);
	snprintf(t, sizeof(t), "Gắn game vào ô %d", sheet_slot + 1);
	mya_text(c, MYA_SEMI, U(20), U(26), top + U(34), t, C_INK, 0);
	i = mya_text_width(MYA_LIGHT, U(14), "Đóng");
	mya_text(c, MYA_LIGHT, U(14), U(694) - i, top + U(38), "Đóng", C_GREY, 0);
	hit(U(694) - i - U(30), top + U(20), i + U(50), U(50), HIT_SCLOSE, 0);
	draw_tabs_at(c, U(26), top + U(78), sheet_filter, HIT_STAB, SYS_COUNT + 1, tabs);
	vis = sheet_rows_visible();
	sheet_clamp();
	y = U(214) + U(20);
	if (!sheet_n) mya_text(c, MYA_LIGHT, U(15), U(26), y + U(10), "Không có game ở mục này", C_GREY, 0);
	for (i = sheet_top; i < sheet_n && i < sheet_top + vis; i++, y += U(64)) {
		MyaGame *g = mya_lib_game(sheet_list[i]);
		const MyaSystem *ms = &mya_systems[g->sys];
		char sub[64];
		int bw, bx;
		if (y + U(64) > c->h) break;
		if (i == sheet_sel) mya_rect(c, 0, y, c->w, U(64), MYA_RGB(0xFF, 0xF3, 0xEE), 255);
		else mya_rect(c, U(26), y + U(63), U(668), 1, MYA_RGB(0xEE, 0xEE, 0xF1), 255);
		draw_card(c, g, U(26), y + U(9), U(46), U(46), U(8), 0, 0);
		mya_text(c, MYA_REGULAR, U(16), U(82), y + U(10), g->name, C_INK, U(420));
		game_sub(g, sub, sizeof(sub));
		mya_text(c, MYA_LIGHT, U(12), U(82), y + U(36), sub, C_GREY, U(420));
		bx = U(694);
		if (i == sheet_sel) {
			bw = pill(c, bx - U(80), y + U(15), U(34), U(16), "Gắn", MYA_SEMI, U(13), C_INK, C_WHITE, U(80));
			hit(bx - U(90), y, U(100), U(64), HIT_SPIN, i);
			bx -= bw + U(10);
		}
		bw = mya_text_width(MYA_SEMI, U(11), ms->label) + U(18);
		pill(c, bx - bw, y + U(21), U(22), U(9), ms->label, MYA_SEMI, U(11), ms->badge, C_WHITE, 0);
		hit(0, y, i == sheet_sel ? c->w - U(100) : c->w, U(64), HIT_SROW, i);
	}
}

static void render(int in_game)
{
	MyaCanvas *c = &scr;
	nhits = 0;
	mya_clear(c, C_WHITE);
	if (screen != SCR_HOME) draw_header(c, 0);
	switch (screen) {
	case SCR_HOME: render_home(c); break;
	case SCR_PLAY: render_play(c); break;
	case SCR_LIB: render_library(c); break;
	case SCR_RECENT: render_recent(c); break;
	case SCR_BG: render_bg(c); break;
	default: render_settings(c); break;
	}
	if (in_game) {
		const char *t = "K quay lại game";
		mya_text(c, MYA_LIGHT, U(12), c->w - U(76) - mya_text_width(MYA_LIGHT, U(12), t), U(32), t, screen == SCR_HOME ? C_WHITE : C_GREY, 0);
	}
	draw_nav(c);
	if (sheet_slot >= 0) render_sheet(c);
	if (toast[0] && SDL_GetTicks() < toast_until) {
		int tw = mya_text_width(MYA_REGULAR, U(14), toast) + U(36);
		if (tw > U(680)) tw = U(680);
		mya_round(c, (c->w - tw) / 2, c->h - U(150), tw, U(40), U(20), C_INK, 235);
		mya_text_center(c, MYA_REGULAR, U(14), c->w / 2, c->h - U(140), toast, C_WHITE, U(640));
	}
}

/* GBA leaving its game (0 pressed in gpSP): record play time + a picture for the card */
static void gba_session_end(void)
{
	MyaGame *g;
	if (!gba_path[0]) return;
	mya_lib_scan();
	g = mya_lib_find(gba_path);
	if (g) {
		const uint16_t *f = gba10_gba_frame();
		if (f) mya_lib_save_thumb(g, f, 240, 160, 240);
		mya_lib_session(g, session_start ? (long)(time(0) - session_start) : 0, 0);
	}
	session_start = 0;
}

/* returns 1 = a GBA game was chosen (out = path), 0 = back / nothing */
static int play(MyaGame *g, char *out)
{
	if (!g) return 0;
	if (g->sys == SYS_GBA) {
		if (!gba10_bios_ok) { say("Thiếu BIOS GBA: chép gba_bios.bin vào misc/roms/gba"); return 0; }
		snprintf(out, 512, "%s", g->path);
		gba10_panel_set_game(out);
		return 1;
	}
	{
		char path[512];
		snprintf(path, sizeof(path), "%s", g->path);
		if (mya_core_run(g) != 0) say(mya_core_error()[0] ? mya_core_error() : "Không chạy được game này");
		mya_lib_scan();
		build_list();
		{   /* keep the selection on the game just played (the list is re-sorted by last played) */
			int i;
			for (i = 0; i < list_n; i++) if (!strcmp(mya_lib_game(list[i])->path, path)) { home_cur = i; lib_sel = i; }
			anim_pos = (float)home_cur;
		}
		SDL_PauseAudio(1);   /* gpSP audio is back (init_sound) - keep it quiet while the list is shown */
		session_start = 0;
		panel_dirty = 1;
	}
	return 0;
}

static void set_screen(int s)
{
	if (screen == SCR_BG && s != SCR_BG) pics_free();
	if (s == SCR_BG) pics_scan(pic_tab);
	if (s != SCR_HOME) fav_edit = 0;
	if (s != SCR_BG) pick_cover = 0;
	screen = s;
	searching = 0;
	lib_top_row = 0;
	build_list();
}

/* ---- picker buttons: Home background or a game cover */
static MyaGame *cover_game(void)
{
	int j;
	for (j = 0; j < mya_lib_count(); j++) if (!strcmp(mya_lib_game(j)->key, cover_key)) return mya_lib_game(j);
	return 0;
}

static void pick_back(void) { set_screen(pick_cover ? SCR_PLAY : SCR_HOME); }

static void pick_use(void)
{
	if (!pic_n || !pic_full || pic_full_idx != pic_sel) return;   /* still opening the picture */
	if (pick_cover) {
		if (mya_lib_set_cover(cover_game(), pic_full, pic_fw, pic_fh)) say("Đã đổi ảnh bìa");
		else say("Không lưu được ảnh bìa");
		card_cache_reset();
	} else { bg_use(); say("Đã đổi ảnh nền"); }
	pick_back();
}

static void pick_default(void)
{
	if (pick_cover) { mya_lib_clear_cover(cover_game()); card_cache_reset(); say("Đã dùng bìa mặc định"); }
	else { bg_default(); say("Đã dùng ảnh nền mặc định"); }
	pick_back();
}

static void play_button(char *out, int *result)
{
	MyaGame *g = nav_game();
	if (g) { if (play(g, out)) *result = 1; }
	else if (screen == SCR_HOME) say(fav_count() ? "Chạm một game yêu thích để chọn" : "Chạm ô “Gắn game” để thêm game yêu thích");
	else say("Chưa có game nào để chơi");
}

/* Shows the game list; returns 1 with out[] = a GBA game to run in gpSP, 0 = back to the game. */
int gba10_pick_rom(char *out, int in_game)
{
	int result = -1, dirty = 1, sw, sh, drag = 0, down = 0;
	int swipe_on = 0, swipe_moved = 0, swipe_x0 = 0, moving = 0, gpu = 0;
	float swipe_p0 = 0.0f;
	u32 last_draw = 0, anim_tick = 0;
	SDL_Event ev;

	out[0] = 0;
	ui_init();
	if (!gear_w.rgba) { mya_image_load(&gear_w, native_path("ic_gear_w.png")); mya_image_load(&gear_d, native_path("ic_gear_d.png")); }
	if (in_game) gba_session_end();
	video_get_screen(&sw, &sh);
	K = sw / 720.0f;
	mya_canvas_alloc(&scr, sw, sh);
	mya_lib_scan();
	home_load();
	if (screen == SCR_BG) set_screen(SCR_HOME);
	sheet_slot = -1;
	build_list();
	SDL_EnableUNICODE(1);
	SDL_PauseAudio(1);
	SLOG("[UI] game list: %d games, screen %dx%d", mya_lib_count(), sw, sh);

	while (result < 0) {
		while (SDL_PollEvent(&ev)) {
			if (ev.type == SDL_QUIT) { quit(); exit(0); }
			else if (ev.type == SDL_KEYDOWN) {
				SDLKey k = ev.key.keysym.sym;
				int grid = screen == SCR_LIB || screen == SCR_RECENT;
				dirty = 1;
				if (searching) {
					unsigned uc = ev.key.keysym.unicode;
					if (k == SDLK_RETURN || k == SDLK_ESCAPE) searching = 0;
					else if (k == SDLK_BACKSPACE) { int l = (int)strlen(query); if (l) query[l - 1] = 0; }
					else if (uc >= 32 && uc < 127 && strlen(query) < sizeof(query) - 1) { int l = (int)strlen(query); query[l] = (char)uc; query[l + 1] = 0; }
					lib_sel = 0; build_list();
					continue;
				}
				if (sheet_slot >= 0) {   /* "Gắn game" sheet */
					if (k == SDLK_k || k == SDLK_ESCAPE || k == SDLK_BACKSPACE) sheet_slot = -1;
					else if (k == SDLK_w || k == SDLK_UP) { if (sheet_sel > 0) sheet_sel--; }
					else if (k == SDLK_s || k == SDLK_DOWN) { if (sheet_sel < sheet_n - 1) sheet_sel++; }
					else if (k == SDLK_q) { sheet_filter = (sheet_filter + SYS_COUNT) % (SYS_COUNT + 1); sheet_sel = sheet_top = 0; sheet_build(); }
					else if (k == SDLK_p) { sheet_filter = (sheet_filter + 1) % (SYS_COUNT + 1); sheet_sel = sheet_top = 0; sheet_build(); }
					else if (k == SDLK_RETURN || k == SDLK_l || k == SDLK_SPACE || k == SDLK_KP_ENTER) sheet_pin();
					continue;
				}
				if (k == SDLK_1) set_screen(SCR_HOME);
				else if (k == SDLK_2) set_screen(SCR_PLAY);
				else if (k == SDLK_3) set_screen(SCR_LIB);
				else if (k == SDLK_4) set_screen(SCR_RECENT);
				else if (k == SDLK_5) set_screen(SCR_SET);
				else if (screen == SCR_HOME) {
					if (k == SDLK_a || k == SDLK_LEFT) { if (fav_sel > 0) fav_sel--; }
					else if (k == SDLK_d || k == SDLK_RIGHT) { if (fav_sel < FAVS - 1) fav_sel++; }
					else if (k == SDLK_e) fav_edit = !fav_edit;
					else if (k == SDLK_RETURN || k == SDLK_l || k == SDLK_SPACE || k == SDLK_KP_ENTER) {
						if (fav_game(fav_sel) && !fav_edit) play_button(out, &result); else sheet_open(fav_sel);
					}
					else if (k == SDLK_k || k == SDLK_ESCAPE || k == SDLK_BACKSPACE) { if (fav_edit) fav_edit = 0; else if (in_game) result = 0; }
				}
				else if (screen == SCR_BG) {
					if (k == SDLK_a || k == SDLK_LEFT) { if (pic_sel > 0) pic_sel--; }
					else if (k == SDLK_d || k == SDLK_RIGHT) { if (pic_sel < pic_n - 1) pic_sel++; }
					else if (k == SDLK_q) pics_scan((pic_tab + 3) % 4);
					else if (k == SDLK_p) pics_scan((pic_tab + 1) % 4);
					else if (k == SDLK_RETURN || k == SDLK_l || k == SDLK_SPACE || k == SDLK_KP_ENTER) {
						pick_use();
					}
					else if (k == SDLK_k || k == SDLK_ESCAPE || k == SDLK_BACKSPACE) pick_back();
				}
				else if (k == SDLK_q) { filter = (filter + SYS_COUNT) % (SYS_COUNT + 1); home_cur = lib_sel = lib_top_row = 0; build_list(); }
				else if (k == SDLK_p) { filter = (filter + 1) % (SYS_COUNT + 1); home_cur = lib_sel = lib_top_row = 0; build_list(); }
				else if (k == SDLK_f && screen == SCR_LIB) searching = 1;
				else if (k == SDLK_a || k == SDLK_LEFT) { if (screen == SCR_PLAY) { if (home_cur > 0) home_cur--; dirty = 0; } else if (grid && lib_sel > 0) lib_sel--; }
				else if (k == SDLK_d || k == SDLK_RIGHT) { if (screen == SCR_PLAY) { if (home_cur < list_n - 1) home_cur++; dirty = 0; } else if (grid && lib_sel < list_n - 1) lib_sel++; }
				else if (k == SDLK_w || k == SDLK_UP) { if (grid && lib_sel >= 4) lib_sel -= 4; }
				else if (k == SDLK_s || k == SDLK_DOWN) { if (grid && lib_sel + 4 < list_n) lib_sel += 4; }
				else if (k == SDLK_RETURN || k == SDLK_l || k == SDLK_SPACE || k == SDLK_KP_ENTER) {
					if (screen != SCR_SET) play_button(out, &result);
				}
				else if (k == SDLK_k || k == SDLK_ESCAPE || k == SDLK_BACKSPACE) { if (in_game) result = 0; }
			}
			else if (ev.type == SDL_MOUSEBUTTONUP) {
				down = 0;
				if (swipe_on) {   /* carousel: a tap moves one card, a swipe snaps to the nearest card */
					int dx = ev.button.x - swipe_x0, target;
					swipe_on = 0; moving = 1;   /* GPU only: no software redraw while sliding */
					if (!swipe_moved) {
						if (swipe_x0 < U(210) && home_cur > 0) home_cur--;
						else if (swipe_x0 > U(510) && home_cur < list_n - 1) home_cur++;
					} else {
						target = (int)floorf(anim_pos + 0.5f);
						if (target == home_cur && dx < -U(50)) target++;        /* a short flick still turns */
						else if (target == home_cur && dx > U(50)) target--;
						if (target < 0) target = 0;
						if (target > list_n - 1) target = list_n - 1;
						home_cur = target;
					}
				}
			}
			else if (ev.type == SDL_MOUSEMOTION && down && swipe_on) {   /* the cards follow the finger */
				int dx = ev.motion.x - swipe_x0;
				if (abs(dx) > U(14)) swipe_moved = 1;
				if (swipe_moved) {
					anim_pos = swipe_p0 - (float)dx / U(392);
					if (anim_pos < -0.35f) anim_pos = -0.35f;
					if (anim_pos > list_n - 0.65f) anim_pos = list_n - 0.65f;
					moving = 1;
				}
			}
			else if (ev.type == SDL_MOUSEMOTION && down && sheet_slot >= 0) {   /* drag the sheet's list */
				drag += ev.motion.yrel;
				while (drag <= -U(64)) { drag += U(64); if (sheet_top < sheet_n - sheet_rows_visible()) { sheet_top++; if (sheet_sel < sheet_top) sheet_sel = sheet_top; dirty = 1; } }
				while (drag >= U(64)) { drag -= U(64); if (sheet_top > 0) { sheet_top--; if (sheet_sel >= sheet_top + sheet_rows_visible()) sheet_sel = sheet_top + sheet_rows_visible() - 1; dirty = 1; } }
			}
			else if (ev.type == SDL_MOUSEBUTTONDOWN) {
				int i, x = ev.button.x, y = ev.button.y;
				dirty = 1; down = 1; drag = 0;
				for (i = nhits - 1; i >= 0; i--) {
					Hit *h = &hits[i];
					if (x < h->x || y < h->y || x >= h->x + h->w || y >= h->y + h->h) continue;
					switch (h->kind) {
					case HIT_TAB: filter = h->val; home_cur = lib_sel = lib_top_row = 0; build_list(); break;
					case HIT_NAV: set_screen(h->val); break;
					case HIT_GEAR: set_screen(SCR_SET); break;
					case HIT_SEARCH: searching = !searching; break;
					case HIT_READ: play_button(out, &result); break;
					case HIT_CARD:   /* decided on release: tap = one card, swipe = drag (never starts the game) */
						swipe_on = 1; swipe_moved = 0; swipe_x0 = x; swipe_p0 = anim_pos;
						dirty = 0;
						break;
					case HIT_CELL:   /* first tap selects, a second tap opens the game's card on Play list */
						if (lib_sel == h->val && list_n) {
							int gi = list[lib_sel], j;
							set_screen(SCR_PLAY);
							for (j = 0; j < list_n; j++) if (list[j] == gi) home_cur = j;
							anim_pos = (float)home_cur;
						} else lib_sel = h->val;
						break;
					case HIT_FAV:
						if (!fav_game(h->val) || fav_edit) sheet_open(h->val);
						else fav_sel = h->val;
						break;
					case HIT_FDEL: fav_key[h->val][0] = 0; home_save(); break;
					case HIT_FEDIT: fav_edit = !fav_edit; break;
					case HIT_BGBTN: pick_cover = 0; set_screen(SCR_BG); break;
					case HIT_SCLOSE: sheet_slot = -1; break;
					case HIT_SNOP: break;
					case HIT_STAB: sheet_filter = h->val; sheet_sel = sheet_top = 0; sheet_build(); break;
					case HIT_SROW: if (sheet_sel == h->val) sheet_pin(); else sheet_sel = h->val; break;
					case HIT_SPIN: sheet_sel = h->val; sheet_pin(); break;
					case HIT_BTAB: pics_scan(h->val); break;
					case HIT_BTHUMB: pic_sel = h->val; break;
					case HIT_BUSE:
						pick_use();
						break;
					case HIT_BDEF: pick_default(); break;
					case HIT_COVER: {
						MyaGame *g = list_n ? mya_lib_game(list[home_cur]) : 0;
						if (g) { snprintf(cover_key, sizeof(cover_key), "%s", g->key); pick_cover = 1; set_screen(SCR_BG); }
						break;
					}
					}
					break;
				}
			}
		}
		if (result >= 0) break;
		if (toast[0] && toast_until && SDL_GetTicks() >= toast_until) { toast[0] = 0; toast_until = 0; dirty = 1; }

		/* Play list slide: ease the carousel towards the chosen card (time based, so a slow frame
		   on the Passport still ends on time: ~90% of the way in 140 ms) */
		{
			u32 now = SDL_GetTicks();
			float dt = anim_tick ? (float)(now - anim_tick) : 16.0f;
			anim_tick = now;
			if (screen == SCR_PLAY && !swipe_on && anim_pos != (float)home_cur) {
				float tgt = (float)home_cur;
				if (dt > 60.0f) dt = 60.0f;
				anim_pos += (tgt - anim_pos) * (1.0f - expf(-dt / 60.0f));
				if (fabsf(tgt - anim_pos) < 0.004f) { anim_pos = tgt; dirty = 1; }   /* stopped: refresh the Chơi button label */
				moving = 1;
			}
		}

		gpu = screen == SCR_PLAY && sheet_slot < 0 && list_n > 0;
		if (dirty || moving || SDL_GetTicks() - last_draw > 500) {
			if (dirty) render(in_game);
			video_begin_frame();
			video_draw_ui(scr.px, scr.w, scr.h, dirty, 1);
			if (gpu) play_composite();   /* Play list cards + title as GPU layers */
			SDL_GL_SwapBuffers();
			last_draw = SDL_GetTicks();
			dirty = 0; moving = 0;
			if (pics_work()) dirty = 1;   /* background picker: decode the next picture after showing the frame */
		} else if (!(gpu && !swipe_on && anim_pos == (float)home_cur && play_prefetch()))   /* idle: get the next cards ready */
			SDL_Delay(16);
	}

	SDL_EnableUNICODE(0);
	if (screen == SCR_BG) set_screen(SCR_HOME);
	sheet_slot = -1;
	if (result == 1) SLOG("[UI] GBA game: %s", out);
	/* back to the paused GBA game: a core game played meanwhile replaced the panel's title / system,
	   and gba_session_end() stopped the clock - restore both */
	if (in_game && result != 1 && gba_path[0]) {
		char p[512];
		snprintf(p, sizeof(p), "%s", gba_path);
		gba10_panel_set_game(p);
	}
	SDL_PauseAudio(0);
	panel_dirty = 1;
	return out[0] != 0;
}
