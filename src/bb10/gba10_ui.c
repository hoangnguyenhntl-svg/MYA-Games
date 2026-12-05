/*
 * MYA Games user interface (ex GBA10), styled like MYA Comics: white screens, Be Vietnam Pro,
 * orange accent, rounded pills. Drawn in software (mya_draw.c) into RGB565 canvases at the real
 * screen resolution (Q20 720x720, Passport 1440x1440) and shown through gles_video.c.
 *  - game list: Trang chủ (carousel), Thư viện (search + grid), Gần đây, Cài đặt; tabs per system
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

enum { SCR_HOME = 0, SCR_LIB = 1, SCR_RECENT = 3, SCR_SET = 4 };

static MyaCanvas scr;
static int screen = SCR_HOME;
static int filter = 0;                 /* 0 = all, 1.. = system + 1 */
static int home_cur = 0, lib_sel = 0, lib_top_row = 0;
static char query[48] = "";
static int searching = 0;
static int list[1024], list_n = 0;
static char toast[128] = "";
static u32 toast_until = 0;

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
	if (lib_sel >= list_n) lib_sel = list_n ? list_n - 1 : 0;
}

static MyaGame *sel_game(void)
{
	if (!list_n) return 0;
	return mya_lib_game(list[screen == SCR_HOME ? home_cur : lib_sel]);
}

/* the game the orange button plays: the selected one, or on Cài đặt the last one played */
static MyaGame *nav_game(void)
{
	int j, best = -1;
	if (screen != SCR_SET && list_n) return sel_game();
	for (j = 0; j < mya_lib_count(); j++)
		if (mya_lib_game(j)->last && (best < 0 || mya_lib_game(j)->last > mya_lib_game(best)->last)) best = j;
	return best < 0 ? 0 : mya_lib_game(best);
}

static void say(const char *t)
{
	snprintf(toast, sizeof(toast), "%s", t);
	toast_until = SDL_GetTicks() + 2800;
}

/* hit areas for touch (screen pixels) */
typedef struct { int x, y, w, h, kind, val; } Hit;
enum { HIT_TAB = 1, HIT_NAV, HIT_PLAY, HIT_CARD, HIT_CELL, HIT_SEARCH, HIT_READ };
static Hit hits[96];
static int nhits;
static void hit(int x, int y, int w, int h, int kind, int val)
{
	if (nhits < 96) { hits[nhits].x = x; hits[nhits].y = y; hits[nhits].w = w; hits[nhits].h = h; hits[nhits].kind = kind; hits[nhits].val = val; nhits++; }
}

static void draw_header(MyaCanvas *c)
{
	int x = U(22);
	if (logo.rgba) mya_image_draw(c, &logo, x, U(18), U(40), U(40), U(9));
	x += U(52);
	x += mya_text(c, MYA_SEMI, U(22), x, U(23), "MYA", C_INK, 0) + U(8);
	mya_text(c, MYA_LIGHT, U(22), x, U(23), "Games", C_ORANGE, 0);
}

static void draw_tabs(MyaCanvas *c, int y)
{
	int i, x = U(22);
	for (i = 0; i <= SYS_COUNT; i++) {
		const char *t = tab_label(i);
		int w;
		if (i == filter) w = pill(c, x, y, U(40), U(16), t, MYA_SEMI, U(16), C_INK, C_WHITE, 0);
		else { w = mya_text_width(MYA_LIGHT, U(16), t) + U(20); mya_text(c, MYA_LIGHT, U(16), x + U(10), y + U(9), t, C_GREY, 0); }
		hit(x, y, w, U(40), HIT_TAB, i);
		x += w + U(6);
	}
}

static void draw_nav(MyaCanvas *c)
{
	static const char *names[5] = { "Trang chủ", "Thư viện", "", "Gần đây", "Cài đặt" };
	int i, y = c->h - U(70);
	mya_rect(c, 0, y, c->w, U(70), C_WHITE, 255);
	mya_rect(c, 0, y, c->w, 1 > U(1) ? 1 : U(1), C_LINE, 255);
	for (i = 0; i < 5; i++) {
		int cx = U(72 + i * 144);
		if (i == 2) continue;
		mya_text_center(c, i == screen ? MYA_SEMI : MYA_LIGHT, U(13), cx, y + U(26), names[i], i == screen ? C_INK : C_GREY, 0);
		hit(cx - U(60), y, U(120), U(70), HIT_NAV, i);
	}
	/* the one play button: the selected game, "CHƠI" if never played, "CHƠI TIẾP" otherwise */
	{
		MyaGame *g = nav_game();
		mya_circle(c, U(360), c->h - U(65), U(43), C_HALO, 255);
		mya_circle(c, U(360), c->h - U(65), U(37), C_ORANGE, 255);
		if (g && g->last) {
			mya_text_center(c, MYA_SEMI, U(13), U(360), c->h - U(84), "CHƠI", C_WHITE, 0);
			mya_text_center(c, MYA_SEMI, U(13), U(360), c->h - U(66), "TIẾP", C_WHITE, 0);
		} else mya_text_center(c, MYA_SEMI, U(13), U(360), c->h - U(75), "CHƠI", C_WHITE, 0);
		hit(U(316), c->h - U(110), U(88), U(90), HIT_READ, 0);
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
	if (g->saved && big) pill(c, x + U(12), y + U(12), U(26), U(10), "Đã lưu", MYA_SEMI, U(12), MYA_RGB(0x2A, 0x2A, 0x30), C_WHITE, 0);
}

static const char *library_empty_title(void)
{
	return mya_lib_count() ? "Không có game ở mục này" : "Chưa có game nào";
}

static void render_home(MyaCanvas *c)
{
	MyaGame *g;
	char a[64], b[64], line[200];
	int k;
	draw_tabs(c, U(76));
	if (!list_n) {
		mya_text(c, MYA_SEMI, U(24), U(40), U(150), library_empty_title(), C_INK, U(640));
		return;
	}
	/* neighbours peek in from the edges, the current game in the middle */
	for (k = -1; k <= 1; k += 2) {
		int i = home_cur + k;
		if (i < 0 || i >= list_n) continue;
		draw_card(c, mya_lib_game(list[i]), U(236 + k * 392 + 19), U(150), U(210), U(306), U(20), 0, 0);
		hit(k < 0 ? 0 : U(600), U(150), U(120), U(306), HIT_CARD, k);
	}
	g = mya_lib_game(list[home_cur]);
	draw_card(c, g, U(236), U(130), U(248), U(346), U(22), 1, 1);
	hit(U(236), U(130), U(248), U(346), HIT_CARD, 0);
	{   /* title + badge */
		int tw = mya_text_width(MYA_SEMI, U(22), g->name), bw = mya_text_width(MYA_SEMI, U(12), mya_systems[g->sys].label) + U(20), x;
		if (tw > U(560)) tw = U(560);
		x = U(360) - (tw + U(10) + bw) / 2;
		mya_text(c, MYA_SEMI, U(22), x, U(490), g->name, C_INK, U(560));
		pill(c, x + tw + U(10), U(494), U(24), U(10), mya_systems[g->sys].label, MYA_SEMI, U(12), mya_systems[g->sys].badge, C_WHITE, 0);
	}
	fmt_when(g->last, a, sizeof(a));
	if (g->secs) { fmt_time(g->secs, b, sizeof(b)); snprintf(line, sizeof(line), "%s  •  %s%s", a, b, g->saved ? "  •  Có bản lưu" : ""); }
	else snprintf(line, sizeof(line), "%s", a);
	mya_text_center(c, MYA_LIGHT, U(14), U(360), U(528), line, C_GREY, U(660));
}

static void render_grid(MyaCanvas *c, int top_y)
{
	int i, rows_vis, sel_row = lib_sel / 4;
	int cell_h = U(268);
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
		if (i == lib_sel) mya_round(c, x - U(5), y - U(5), U(168), U(216), U(18), C_ORANGE, 255);
		draw_card(c, g, x, y, U(158), U(206), U(14), 0, 0);
		mya_text_center(c, MYA_SEMI, U(15), x + U(79), y + U(88), mya_systems[g->sys].label, C_WHITE, U(150));
		mya_text(c, MYA_REGULAR, U(13), x, y + U(214), g->name, C_INK, U(158));
		if (g->secs) { char t[32]; fmt_time(g->secs, t, sizeof(t)); snprintf(sub, sizeof(sub), "%s%s", g->saved ? "Đã lưu · " : "", t); }
		else snprintf(sub, sizeof(sub), "Chưa chơi");
		mya_text(c, MYA_LIGHT, U(12), x, y + U(234), sub, C_GREY, U(158));
		hit(x, y, U(158), U(250), HIT_CELL, i);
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
	for (s = 0; s < SYS_COUNT; s++) {
		pill(c, U(22), y, U(26), U(10), mya_systems[s].label, MYA_SEMI, U(12), mya_systems[s].badge, C_WHITE, U(64));
		snprintf(t, sizeof(t), "misc/roms/%s  ·  %d game", mya_systems[s].id, n[s]);
		mya_text(c, MYA_REGULAR, U(14), U(100), y + U(3), t, C_INK, U(600));
		y += U(34);
	}
	y += U(8);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, gba10_bios_ok ? "BIOS GBA: đã có (misc/roms/gba/gba_bios.bin)" : "BIOS GBA: chưa có - chép gba_bios.bin vào misc/roms/gba để chơi GBA", gba10_bios_ok ? C_GREY : C_ORANGE, U(676));
	y += U(34);
	mya_text(c, MYA_SEMI, U(16), U(22), y, "Phím", C_INK, 0);
	y += U(26);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, "Menu: Q / P đổi tab · A / D chọn · Enter chơi · 1-4 đổi màn · F tìm", C_SOFT, U(676)); y += U(22);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, "Trong game: W A S D · L = A · K = B · O / I = X / Y · Q / P = L / R", C_SOFT, U(676)); y += U(22);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, "Space = Start · Enter = Select · Z lưu · X tải · 1-5 ô lưu · 0 về menu", C_SOFT, U(676)); y += U(34);
	mya_text(c, MYA_LIGHT, U(12), U(22), y, "MYA Games 2.0 · gpSP, Gambatte, FCEUmm, Snes9x 2010, Genesis Plus GX · font Be Vietnam Pro (OFL)", MYA_RGB(0xB0, 0xB0, 0xB6), U(676));
}

static void render(int in_game)
{
	MyaCanvas *c = &scr;
	nhits = 0;
	mya_clear(c, C_WHITE);
	draw_header(c);
	switch (screen) {
	case SCR_HOME:
		render_home(c);
		if (!list_n) {
			int y = U(200);
			mya_text(c, MYA_LIGHT, U(15), U(40), y, "Chép game vào misc/roms trong bộ nhớ máy hoặc thẻ nhớ:", C_SOFT, U(640)); y += U(30);
			mya_text(c, MYA_LIGHT, U(15), U(40), y, "gba (.gba)  ·  gbc (.gb .gbc)  ·  nes (.nes)", C_SOFT, U(640)); y += U(26);
			mya_text(c, MYA_LIGHT, U(15), U(40), y, "snes (.smc .sfc)  ·  sega (.md .gen .bin .sms .gg)", C_SOFT, U(640));
		}
		break;
	case SCR_LIB: render_library(c); break;
	case SCR_RECENT: render_recent(c); break;
	default: render_settings(c); break;
	}
	if (toast[0] && SDL_GetTicks() < toast_until) {
		int tw = mya_text_width(MYA_REGULAR, U(14), toast) + U(36);
		if (tw > U(680)) tw = U(680);
		mya_round(c, (c->w - tw) / 2, c->h - U(150), tw, U(40), U(20), C_INK, 235);
		mya_text_center(c, MYA_REGULAR, U(14), c->w / 2, c->h - U(140), toast, C_WHITE, U(640));
	}
	if (in_game) mya_text(c, MYA_LIGHT, U(12), c->w - U(170), U(30), "K quay lại game", C_GREY, 0);
	draw_nav(c);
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
		}
		SDL_PauseAudio(1);   /* gpSP audio is back (init_sound) - keep it quiet while the list is shown */
		session_start = 0;
		panel_dirty = 1;
	}
	return 0;
}

static void set_screen(int s)
{
	if (s == 2) return;
	screen = s;
	searching = 0;
	lib_top_row = 0;
	build_list();
}

/* Shows the game list; returns 1 with out[] = a GBA game to run in gpSP, 0 = back to the game. */
int gba10_pick_rom(char *out, int in_game)
{
	int result = -1, dirty = 1, sw, sh;
	u32 last_draw = 0;
	SDL_Event ev;

	out[0] = 0;
	ui_init();
	if (in_game) gba_session_end();
	video_get_screen(&sw, &sh);
	K = sw / 720.0f;
	mya_canvas_alloc(&scr, sw, sh);
	mya_lib_scan();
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
				if (k == SDLK_q) { filter = (filter + SYS_COUNT) % (SYS_COUNT + 1); home_cur = lib_sel = lib_top_row = 0; build_list(); }
				else if (k == SDLK_p) { filter = (filter + 1) % (SYS_COUNT + 1); home_cur = lib_sel = lib_top_row = 0; build_list(); }
				else if (k == SDLK_1) set_screen(SCR_HOME);
				else if (k == SDLK_2) set_screen(SCR_LIB);
				else if (k == SDLK_3) set_screen(SCR_RECENT);
				else if (k == SDLK_4) set_screen(SCR_SET);
				else if (k == SDLK_f && screen == SCR_LIB) searching = 1;
				else if (k == SDLK_a || k == SDLK_LEFT) { if (screen == SCR_HOME) { if (home_cur > 0) home_cur--; } else if (grid && lib_sel > 0) lib_sel--; }
				else if (k == SDLK_d || k == SDLK_RIGHT) { if (screen == SCR_HOME) { if (home_cur < list_n - 1) home_cur++; } else if (grid && lib_sel < list_n - 1) lib_sel++; }
				else if (k == SDLK_w || k == SDLK_UP) { if (grid && lib_sel >= 4) lib_sel -= 4; }
				else if (k == SDLK_s || k == SDLK_DOWN) { if (grid && lib_sel + 4 < list_n) lib_sel += 4; }
				else if (k == SDLK_RETURN || k == SDLK_l || k == SDLK_SPACE || k == SDLK_KP_ENTER) {
					if (screen != SCR_SET && play(sel_game(), out)) result = 1;
				}
				else if (k == SDLK_k || k == SDLK_ESCAPE || k == SDLK_BACKSPACE) { if (in_game) result = 0; }
			}
			else if (ev.type == SDL_MOUSEBUTTONDOWN) {
				int i, x = ev.button.x, y = ev.button.y;
				dirty = 1;
				for (i = nhits - 1; i >= 0; i--) {
					Hit *h = &hits[i];
					if (x < h->x || y < h->y || x >= h->x + h->w || y >= h->y + h->h) continue;
					switch (h->kind) {
					case HIT_TAB: filter = h->val; home_cur = lib_sel = lib_top_row = 0; build_list(); break;
					case HIT_NAV: set_screen(h->val); break;
					case HIT_SEARCH: searching = !searching; break;
					case HIT_PLAY: if (play(sel_game(), out)) result = 1; break;
					case HIT_READ: {   /* orange button: the selected game */
						MyaGame *g = nav_game();
						if (!g) say("Chưa có game nào để chơi");
						else if (play(g, out)) result = 1;
						break;
					}
					case HIT_CARD:   /* a tap on a cover never starts the game: only the Chơi button does */
						if (h->val == 0) { /* centre cover: nothing, the orange button plays */ }
						else { home_cur += h->val; if (home_cur < 0) home_cur = 0; if (home_cur >= list_n) home_cur = list_n - 1; }
						break;
					case HIT_CELL:   /* first tap selects, a second tap opens the game's card on Trang chủ */
						if (lib_sel == h->val && list_n) {
							int gi = list[lib_sel], j;
							set_screen(SCR_HOME);
							for (j = 0; j < list_n; j++) if (list[j] == gi) home_cur = j;
						} else lib_sel = h->val;
						break;
					}
					break;
				}
			}
		}
		if (result >= 0) break;
		if (toast[0] && toast_until && SDL_GetTicks() >= toast_until) { toast[0] = 0; toast_until = 0; dirty = 1; }

		if (dirty || SDL_GetTicks() - last_draw > 500) {
			if (dirty) render(in_game);
			video_begin_frame();
			video_draw_ui(scr.px, scr.w, scr.h, dirty, 1);
			SDL_GL_SwapBuffers();
			last_draw = SDL_GetTicks();
			dirty = 0;
		} else SDL_Delay(16);
	}

	SDL_EnableUNICODE(0);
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
