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
#include "mya_java.h"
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
static int  game_fw = 240, game_fh = 160;     /* size of the running game picture */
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
	if (game_sys == SYS_GBA) { game_fw = 240; game_fh = 160; }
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

/* ---- 2.4 in-game screen (approved layout A, app style): a full-screen frame picture drawn under
   the game - system tile, game name, time played, clock + date on top; the game in an ink border;
   "Hướng dẫn" and "Home" below. "Hướng dẫn" (or H) pauses and opens the guide sheet: save slots,
   quick save / load, display mode, the system's keys. Display modes per system: Vừa khung (frame),
   Kéo giãn (stretch to the screen), Phóng to (fill the screen, sides cut); in the last two only two
   small round buttons stay, bottom right. */

/* keys of each system: "caps|action" entries, caps separated by spaces */
static const char *const *guide_keys(int sys, int *n)
{
	static const char *const gba[]  = { "W A S D|Di chuyển", "L K|Nút A · B", "Q P|Vai L · R", "Space|Start", "Enter|Select" };
	static const char *const snes[] = { "W A S D|Di chuyển", "L K|Nút A · B", "O I|Nút X · Y", "Q P|Vai L · R", "Space|Start", "Enter|Select" };
	static const char *const sega[] = { "W A S D|Di chuyển", "I K L|Nút A · B · C", "Space|Start" };
	static const char *const ps1[]  = { "W A S D|Di chuyển", "L K|Tròn · X", "O I|Tam giác · Vuông", "Q P|L1 · R1", "E U|L2 · R2", "Space|Start", "Enter|Select" };
	static const char *const arc[]  = { "W A S D|Di chuyển", "L K O I|Nút 1 - 4", "Enter|Bỏ xu", "Space|Start" };
	static const char *const dflt[] = { "W A S D|Di chuyển", "L K|Nút A · B", "Space|Start", "Enter|Select" };
	static const char *const java[] = { "W E R S D F X C V|Phím số 1 - 9", "I J N L|Lên · Trái · Xuống · Phải", "Space|Chọn", "Q P|Phím mềm trái · phải", "A G Z|Phím * · # · 0", "M|Về menu" };
	switch (sys) {
	case SYS_GBA:    *n = 5; return gba;
	case SYS_SNES:   *n = 6; return snes;
	case SYS_SEGA:   *n = 3; return sega;
	case SYS_PS1:    *n = 7; return ps1;
	case SYS_ARCADE: *n = 4; return arc;
	case SYS_JAVA:   { const char *const *k = mya_java_guide_keys(n); if (k) return k; } *n = 6; return java;
	default:         *n = 4; return dflt;
	}
}

/* display mode per system, misc/gbaemu/view.txt (one digit per system) */
#define VIEW_CFG "/accounts/1000/shared/misc/" MYA_DATA "/view.txt"
static char view_of[SYS_COUNT];
static int  view_loaded = 0;
static void view_load(void)
{
	FILE *f;
	int i;
	if (view_loaded) return;
	view_loaded = 1;
	f = fopen(VIEW_CFG, "r");
	if (!f) return;
	for (i = 0; i < SYS_COUNT; i++) { int ch = fgetc(f); if (ch >= '0' && ch <= '2') view_of[i] = (char)(ch - '0'); }
	fclose(f);
}
static void view_save(void)
{
	FILE *f = fopen(VIEW_CFG, "w");
	int i;
	if (!f) return;
	for (i = 0; i < SYS_COUNT; i++) fputc('0' + view_of[i], f);
	fputc('\n', f);
	fclose(f);
}
static int cur_view(void) { view_load(); return view_of[game_sys]; }

void gba10_panel_game_size(int w, int h)
{
	if (w > 0 && h > 0 && (w != game_fw || h != game_fh)) { game_fw = w; game_fh = h; panel_dirty = 1; }
}

/* touch areas while a game runs (screen pixels) */
enum { PT_MENU = 1, PT_GUIDE };
typedef struct { int x, y, w, h, kind, val; } PanelHit;
static PanelHit phits[8];
static int nphits;
static void phit(int x, int y, int w, int h, int kind, int val)
{
	if (nphits < 8) { PanelHit *p = &phits[nphits++]; p->x = x; p->y = y; p->w = w; p->h = h; p->kind = kind; p->val = val; }
}

/* small vector icons in app style */
static void icon_house(MyaCanvas *c, int cx, int cy, int s, uint32_t rgb)
{
	int j, roof = s * 45 / 100, bw = s * 70 / 100, bh = s * 42 / 100, top = cy - s / 2;
	for (j = 0; j < roof; j++) {   /* roof: a triangle, one row at a time */
		int w = s * j / roof;
		mya_rect(c, cx - w / 2, top + j, w, 1, rgb, 255);
	}
	mya_rect(c, cx - bw / 2, top + roof, bw, bh, rgb, 255);
}
static void icon_door(MyaCanvas *c, int cx, int cy, int s, uint32_t bg)
{
	int top = cy - s / 2, roof = s * 45 / 100, bh = s * 42 / 100;
	mya_rect(c, cx - s / 10, top + roof + bh - s * 24 / 100, s / 5, s * 24 / 100, bg, 255);
}

/* "?" in a circle */
static void icon_help(MyaCanvas *c, int cx, int cy, int r, uint32_t bg, uint32_t fg)
{
	mya_circle(c, cx, cy, r, bg, 255);
	mya_text_center(c, MYA_SEMI, r * 13 / 10, cx, cy - r * 85 / 100, "?", fg, 0);
}

static void game_info(char *sub, int n)
{
	char t[48] = "vừa vào game";
	if (session_start) {
		long s = (long)(time(0) - session_start);
		if (s >= 3600) snprintf(t, sizeof(t), "đã chơi %ld giờ %ld phút", s / 3600, (s / 60) % 60);
		else if (s >= 60) snprintf(t, sizeof(t), "đã chơi %ld phút", s / 60);
	}
	snprintf(sub, n, "%s  ·  Ô lưu %d", t, (int)(savestate_slot % SLOT_COUNT) + 1);
}

/* the frame picture (whole screen) */
static void panel_render(int pw, int ph)
{
	MyaCanvas *c = &panel_c;
	float k = pw / 720.0f;
	int x, w, r[4], b;
	char buf[96];
	const MyaSystem *ms = &mya_systems[game_sys];
	time_t now = time(0);
	struct tm tmv;
	static const char *wd[7] = { "Chủ nhật", "Thứ hai", "Thứ ba", "Thứ tư", "Thứ năm", "Thứ sáu", "Thứ bảy" };
#define P(v) ((int)((v) * k + 0.5f))
	mya_canvas_alloc(c, pw, ph);
	mya_clear(c, C_WHITE);
	nphits = 0;

	/* top: system tile, name, time played; clock + date on the right */
	mya_round(c, P(22), P(18), P(58), P(58), P(16), ms->badge, 255);
	mya_text_center(c, MYA_SEMI, P(15), P(51), P(36), ms->label, C_WHITE, P(54));
	localtime_r(&now, &tmv);
	snprintf(buf, sizeof(buf), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
	w = mya_text_width(MYA_SEMI, P(32), buf);
	mya_text(c, MYA_SEMI, P(32), pw - P(24) - w, P(12), buf, C_INK, 0);
	snprintf(buf, sizeof(buf), "%s, %02d/%02d/%d", wd[tmv.tm_wday], tmv.tm_mday, tmv.tm_mon + 1, tmv.tm_year + 1900);
	b = mya_text_width(MYA_LIGHT, P(14), buf);
	mya_text(c, MYA_LIGHT, P(14), pw - P(24) - b, P(56), buf, C_GREY, 0);
	if (b < w) b = w;
	mya_text(c, MYA_SEMI, P(23), P(94), P(18), game_title[0] ? game_title : MYA_APP_NAME, C_INK, pw - P(94) - P(40) - b);
	game_info(buf, sizeof(buf));
	mya_text(c, MYA_LIGHT, P(14), P(95), P(54), buf, C_GREY, pw - P(95) - P(40) - b);

	/* the game's place: an ink border around the rectangle the GPU will fill */
	video_set_game_area(P(22), P(96), pw - P(44), P(508));
	video_game_rect(game_fw, game_fh, r);
	mya_round(c, r[0] - P(8), r[1] - P(8), r[2] + P(16), r[3] + P(16), P(16), C_INK, 255);

	/* bottom: message or hint on the left, Hướng dẫn + Home on the right */
	{
		int by = P(632), bh = P(56), hw, gw;
		const char *home = "Home", *guide = "Hướng dẫn";
		hw = P(56) + mya_text_width(MYA_SEMI, P(16), home) + P(22);
		gw = P(56) + mya_text_width(MYA_SEMI, P(16), guide) + P(22);
		x = pw - P(22) - hw;
		mya_round(c, x, by, hw, bh, bh / 2, C_INK, 255);
		icon_house(c, x + P(30), by + bh / 2, P(22), C_WHITE);
		icon_door(c, x + P(30), by + bh / 2, P(22), C_INK);
		mya_text(c, MYA_SEMI, P(16), x + P(50), by + (bh - P(16) * 13 / 10) / 2, home, C_WHITE, 0);
		phit(x - P(6), by - P(10), hw + P(12), bh + P(20), PT_MENU, 0);
		x -= gw + P(12);
		mya_round(c, x, by, gw, bh, bh / 2, C_FIELD, 255);
		icon_help(c, x + P(30), by + bh / 2, P(14), C_INK, C_WHITE);
		mya_text(c, MYA_SEMI, P(16), x + P(52), by + (bh - P(16) * 13 / 10) / 2, guide, C_INK, 0);
		phit(x - P(6), by - P(10), gw + P(12), bh + P(20), PT_GUIDE, 0);
		if (panel_msg[0] && SDL_GetTicks() < panel_msg_until)
			pill(c, P(22), by + P(8), P(40), P(18), panel_msg, MYA_SEMI, P(14), C_ORANGE, C_WHITE, 0);
		else
			mya_text(c, MYA_LIGHT, P(13), P(24), by + P(18), "H  hướng dẫn  ·  Z lưu  ·  X tải", C_GREY, x - P(40));
	}
#undef P
}

/* round buttons for the full-screen modes (blended layer) + a message pill */
#define LAYER_TRAY 12
#define LAYER_MSG  13
static int tray_w = 0, tray_h = 0, tray_ready = 0;
static int msg_w = 0, msg_h = 0;
static char msg_shown[96] = "";

/* colour canvas + coverage mask (white = opaque) -> RGBA layer */
static void upload_rgba(int id, const MyaCanvas *col, const MyaCanvas *mask)
{
	static uint8_t *buf = 0;
	static int bufn = 0;
	int i, n = col->w * col->h;
	if (!col->px || !mask->px || mask->w != col->w || mask->h != col->h) return;
	if (bufn < n) { free(buf); buf = (uint8_t *)malloc((size_t)n * 4); bufn = buf ? n : 0; if (!buf) return; }
	for (i = 0; i < n; i++) {
		uint16_t p = col->px[i], m = mask->px[i];
		buf[i * 4 + 0] = (uint8_t)(((p >> 11) & 31) * 255 / 31);
		buf[i * 4 + 1] = (uint8_t)(((p >> 5) & 63) * 255 / 63);
		buf[i * 4 + 2] = (uint8_t)((p & 31) * 255 / 31);
		buf[i * 4 + 3] = (uint8_t)(((m >> 5) & 63) * 255 / 63);
	}
	video_layer_upload_rgba(id, buf, col->w, col->h);
}

static MyaCanvas tray_c, tray_m;
static void tray_build(void)
{
	int s = (int)(64 * K + 0.5f), gap = (int)(10 * K + 0.5f);
	tray_w = s * 2 + gap; tray_h = s;
	mya_canvas_alloc(&tray_c, tray_w, tray_h); mya_canvas_alloc(&tray_m, tray_w, tray_h);
	if (!tray_c.px || !tray_m.px) return;
	mya_clear(&tray_c, C_INK); mya_clear(&tray_m, 0);
	mya_circle(&tray_m, s / 2, s / 2, s / 2, C_WHITE, 205);
	mya_circle(&tray_m, s + gap + s / 2, s / 2, s / 2, C_WHITE, 205);
	mya_text_center(&tray_c, MYA_SEMI, s / 2, s / 2, s / 2 - s * 36 / 100, "?", C_WHITE, 0);
	icon_house(&tray_c, s + gap + s / 2, s / 2, s * 40 / 100, C_WHITE);
	icon_door(&tray_c, s + gap + s / 2, s / 2, s * 40 / 100, C_INK);
	/* the icons must stay opaque on the 80 % tray */
	mya_text_center(&tray_m, MYA_SEMI, s / 2, s / 2, s / 2 - s * 36 / 100, "?", C_WHITE, 0);
	icon_house(&tray_m, s + gap + s / 2, s / 2, s * 40 / 100, C_WHITE);
	upload_rgba(LAYER_TRAY, &tray_c, &tray_m);
	tray_ready = 1;
}

static MyaCanvas msg_c, msg_m;
static void msg_build(const char *t)
{
	int h = (int)(44 * K + 0.5f), fs = (int)(15 * K + 0.5f);
	msg_w = mya_text_width(MYA_SEMI, fs, t) + h; msg_h = h;
	mya_canvas_alloc(&msg_c, msg_w, msg_h); mya_canvas_alloc(&msg_m, msg_w, msg_h);
	if (!msg_c.px || !msg_m.px) return;
	mya_clear(&msg_c, C_ORANGE); mya_clear(&msg_m, 0);
	mya_round(&msg_m, 0, 0, msg_w, msg_h, msg_h / 2, C_WHITE, 255);
	mya_text(&msg_c, MYA_SEMI, fs, h / 2, (h - fs * 13 / 10) / 2, t, C_WHITE, 0);
	upload_rgba(LAYER_MSG, &msg_c, &msg_m);
	snprintf(msg_shown, sizeof(msg_shown), "%s", t);
}

/* under the game: the frame (frame mode) - called by the video code after clearing the screen */
void gba10_frame_under(void)
{
	int sw, sh, upload = 0;
	video_get_screen(&sw, &sh);
	if (sw <= 0 || sh <= 0) return;
	ui_init();
	K = sw / 720.0f;
	video_set_view_mode(cur_view());
	if (cur_view() != 0) { video_set_game_area(0, 0, 0, 0); return; }
	if (panel_msg[0] && panel_msg_until && SDL_GetTicks() >= panel_msg_until) {
		panel_msg[0] = 0; panel_msg_until = 0; panel_dirty = 1;
	}
	{   /* the clock and the minutes played change once a minute */
		long m = (long)(time(0) / 60);
		if (m != last_clock) { last_clock = m; panel_dirty = 1; }
	}
	if (panel_dirty || panel_c.w != sw || panel_c.h != sh) {
		panel_render(sw, sh);
		panel_dirty = 0;
		upload = 1;
	}
	video_draw_ui(panel_c.px, panel_c.w, panel_c.h, upload, 1);
}

/* over the game: the two round buttons + messages in the full-screen modes */
void gba10_panel_draw(void)
{
	int sw, sh;
	if (cur_view() == 0) return;
	video_get_screen(&sw, &sh);
	ui_init();
	K = sw / 720.0f;
	if (!tray_ready) tray_build();
	nphits = 0;
	{
		int x = sw - tray_w - (int)(14 * K), y = sh - tray_h - (int)(14 * K), s = tray_h;
		video_layer_draw(LAYER_TRAY, x, y, tray_w, tray_h);
		phit(x - (int)(8 * K), y - (int)(8 * K), s + (int)(12 * K), s + (int)(16 * K), PT_GUIDE, 0);
		phit(x + tray_w - s - (int)(4 * K), y - (int)(8 * K), s + (int)(12 * K), s + (int)(16 * K), PT_MENU, 0);
	}
	if (panel_msg[0] && SDL_GetTicks() < panel_msg_until) {
		if (strcmp(msg_shown, panel_msg)) msg_build(panel_msg);
		video_layer_draw(LAYER_MSG, (sw - msg_w) / 2, (int)(20 * K), msg_w, msg_h);
	}
}

/* ---- the guide sheet (game paused) */
enum { GH_CLOSE = 1, GH_SLOT, GH_SAVE, GH_LOAD, GH_VIEW, GH_MENU };
static PanelHit ghits[24];
static int nghits;
static void ghit(int x, int y, int w, int h, int kind, int val)
{
	if (nghits < 24) { PanelHit *p = &ghits[nghits++]; p->x = x; p->y = y; p->w = w; p->h = h; p->kind = kind; p->val = val; }
}

static int keycap(MyaCanvas *c, int x, int y, const char *t)
{
	int h = U(32), w = mya_text_width(MYA_SEMI, U(14), t) + U(18);
	if (w < h) w = h;
	mya_round(c, x, y, w, h, U(8), MYA_RGB(0xDA, 0xDA, 0xDF), 255);
	mya_round(c, x, y, w, h - U(3), U(8), C_FIELD, 255);
	mya_text_center(c, MYA_SEMI, U(14), x + w / 2, y + (h - U(3) - U(14) * 13 / 10) / 2, t, C_INK, 0);
	return w;
}

static MyaCanvas guide_c;
static void guide_render(void)
{
	MyaCanvas *c = &guide_c;
	const MyaSystem *ms = &mya_systems[game_sys];
	int i, x, y, n, w, sy = U(132);
	char buf[96];
	const char *const *keys;
	static const char *views[3] = { "Vừa khung", "Kéo giãn", "Phóng to" };
	nghits = 0;
	mya_clear(c, C_DARK);
	/* paused game: name on the dark top */
	mya_text(c, MYA_LIGHT, U(14), U(28), U(24), "Đang tạm dừng", C_GREY, 0);
	w = mya_text(c, MYA_SEMI, U(26), U(28), U(46), game_title[0] ? game_title : MYA_APP_NAME, C_WHITE, U(560));
	pill(c, U(28), U(92), U(26), U(10), ms->label, MYA_SEMI, U(12), ms->badge, C_WHITE, 0);
	game_info(buf, sizeof(buf));
	mya_text(c, MYA_LIGHT, U(14), U(28) + mya_text_width(MYA_SEMI, U(12), ms->label) + U(32), U(95), buf, C_GREY, U(560));
	(void)w;

	/* the sheet */
	mya_round(c, U(14), sy, c->w - U(28), c->h - sy - U(14), U(26), C_WHITE, 255);
	mya_circle(c, c->w - U(56), sy + U(40), U(24), C_FIELD, 255);
	mya_text_center(c, MYA_SEMI, U(20), c->w - U(56), sy + U(26), "×", C_INK, 0);
	ghit(c->w - U(96), sy, U(82), U(80), GH_CLOSE, 0);

	y = sy + U(22);
	if (game_sys == SYS_JAVA) {   /* Java games save by themselves: no slots, no quick save / load */
		x = U(38);
		w = pill_outline(c, x, y + U(8), U(44), U(22), "Về menu", U(15), MYA_RGB(0xDA, 0xDA, 0xDF), C_INK);
		ghit(x - U(4), y + U(2), w + U(8), U(56), GH_MENU, 0);
		y += U(8);
		goto views_row;
	}
	mya_text(c, MYA_LIGHT, U(13), U(38), y, "Ô lưu", C_GREY, 0);
	y += U(26); x = U(38);
	for (i = 0; i < SLOT_COUNT; i++) {
		int on = (int)(savestate_slot % SLOT_COUNT) == i;
		snprintf(buf, sizeof(buf), "Ô %d", i + 1);
		w = pill(c, x, y, U(44), U(22), buf, on ? MYA_SEMI : MYA_REGULAR, U(15), on ? C_ORANGE : C_FIELD, on ? C_WHITE : C_SOFT, U(76));
		ghit(x - U(4), y - U(6), w + U(8), U(56), GH_SLOT, i);
		x += w + U(10);
	}
	y += U(56); x = U(38);
	w = pill(c, x, y, U(44), U(24), "Lưu nhanh", MYA_SEMI, U(15), C_INK, C_WHITE, 0);
	ghit(x - U(4), y - U(6), w + U(8), U(56), GH_SAVE, 0); x += w + U(10);
	w = pill(c, x, y, U(44), U(24), "Tải nhanh", MYA_SEMI, U(15), C_INK, C_WHITE, 0);
	ghit(x - U(4), y - U(6), w + U(8), U(56), GH_LOAD, 0); x += w + U(10);
	w = pill_outline(c, x, y, U(44), U(22), "Về menu", U(15), MYA_RGB(0xDA, 0xDA, 0xDF), C_INK);
	ghit(x - U(4), y - U(6), w + U(8), U(56), GH_MENU, 0);

views_row:
	y += U(66);
	mya_text(c, MYA_LIGHT, U(13), U(38), y, "Kiểu hiển thị", C_GREY, 0);
	y += U(26); x = U(38);
	for (i = 0; i < 3; i++) {
		int on = cur_view() == i;
		w = pill(c, x, y, U(42), U(20), views[i], on ? MYA_SEMI : MYA_REGULAR, U(14), on ? C_ORANGE : C_FIELD, on ? C_WHITE : C_SOFT, U(120));
		ghit(x - U(4), y - U(6), w + U(8), U(54), GH_VIEW, i);
		x += w + U(10);
	}
	y += U(62);
	mya_rect(c, U(38), y, c->w - U(76), U(1) > 1 ? U(1) : 1, C_LINE, 255);
	y += U(14);
	mya_text(c, MYA_LIGHT, U(13), U(38), y, "Phím điều khiển", C_GREY, 0);
	y += U(28);
	keys = guide_keys(game_sys, &n);
	{
		/* system keys, then the common ones, in two columns */
		static const char *const common[] = { "Z X|Lưu · Tải nhanh", "1 - 5|Chọn ô lưu", "H|Hướng dẫn", "0|Về menu" };
		static const char *const common_java[] = { "H|Hướng dẫn" };
		int ncommon = game_sys == SYS_JAVA ? 1 : 4;
		int total = n + ncommon, rows = (total + 1) / 2, row_h = U(40);
		for (i = 0; i < total; i++) {
			const char *e = i < n ? keys[i] : (game_sys == SYS_JAVA ? common_java : common)[i - n];
			char caps[48], *tok, *save, *bar;
			int cx = U(38) + (i / rows) * U(330), cy = y + (i % rows) * row_h;
			snprintf(caps, sizeof(caps), "%s", e);
			bar = strchr(caps, '|');
			if (!bar) continue;
			*bar = 0;
			for (tok = strtok_r(caps, " ", &save); tok; tok = strtok_r(0, " ", &save))
				if (strcmp(tok, "-")) cx += keycap(c, cx, cy, tok) + U(5);
				else { mya_text(c, MYA_LIGHT, U(14), cx, cy + U(5), "-", C_GREY, 0); cx += U(12); }
			mya_text(c, MYA_REGULAR, U(14), cx + U(6), cy + U(6), strchr(e, '|') + 1, C_SOFT, U(330) - U(10));
		}
	}
	mya_text_center(c, MYA_LIGHT, U(13), c->w / 2, c->h - U(48), "Chạm × hoặc bấm phím bất kỳ để chơi tiếp", C_GREY, 0);
}

void (*gba10_guide_hook)(int open) = 0;

/* returns the key the sheet stands for: SDLK_z / SDLK_x (quick save / load), SDLK_0 (menu) or 0 */
int gba10_guide(void)
{
	int sw, sh, ret = -1, dirty = 1;
	SDL_Event ev;
	video_get_screen(&sw, &sh);
	if (sw <= 0 || sh <= 0) return 0;
	ui_init();
	K = sw / 720.0f;
	mya_canvas_alloc(&guide_c, sw, sh);
	if (!guide_c.px) return 0;
	SDL_PauseAudio(1);
	if (gba10_guide_hook) gba10_guide_hook(1);   /* Java: freezes the game process */
	while (ret < 0) {
		while (SDL_PollEvent(&ev)) {
			if (ev.type == SDL_QUIT) { ret = 0; break; }
			if (ev.type == SDL_KEYDOWN) {
				SDLKey k = ev.key.keysym.sym;
				if (game_sys == SYS_JAVA) { ret = k == SDLK_m ? SDLK_0 : 0; break; }   /* M = menu, any other key: back */
				if (k == SDLK_z || k == SDLK_x || k == SDLK_0) { ret = k; break; }
				if (k >= SDLK_1 && k <= SDLK_5) { savestate_slot = (u32)(k - SDLK_1); dirty = 1; continue; }
				if (k == SDLK_n) { savestate_slot = (savestate_slot + 1) % SLOT_COUNT; dirty = 1; continue; }
				ret = 0;   /* any other key: back to the game */
				break;
			}
			if (ev.type == SDL_MOUSEBUTTONDOWN) {
				int i, x = ev.button.x, y = ev.button.y;
				for (i = nghits - 1; i >= 0; i--) {
					PanelHit *h = &ghits[i];
					if (x < h->x || y < h->y || x >= h->x + h->w || y >= h->y + h->h) continue;
					switch (h->kind) {
					case GH_CLOSE: ret = 0; break;
					case GH_SLOT: savestate_slot = (u32)h->val; dirty = 1; break;
					case GH_SAVE: ret = SDLK_z; break;
					case GH_LOAD: ret = SDLK_x; break;
					case GH_MENU: ret = SDLK_0; break;
					case GH_VIEW:
						view_of[game_sys] = (char)h->val; view_save(); dirty = 1;
						video_set_view_mode(h->val);
						break;
					}
					break;
				}
			}
		}
		if (ret >= 0) break;
		if (dirty) {
			guide_render();
			video_begin_frame();
			video_draw_ui(guide_c.px, guide_c.w, guide_c.h, 1, 1);
			SDL_GL_SwapBuffers();
			dirty = 0;
		} else SDL_Delay(16);
	}
	if (gba10_guide_hook) gba10_guide_hook(0);
	SDL_PauseAudio(0);
	panel_dirty = 1;
	return ret;
}

/* a touch on the screen while a game runs: returns the key it stands for (SDLK_0 = menu,
   SDLK_z / SDLK_x = quick save / load from the guide), or 0 */
int gba10_panel_tap(int sx, int sy)
{
	int i;
	for (i = nphits - 1; i >= 0; i--) {
		PanelHit *h = &phits[i];
		if (sx < h->x || sy < h->y || sx >= h->x + h->w || sy >= h->y + h->h) continue;
		if (h->kind == PT_MENU) return SDLK_0;
		if (h->kind == PT_GUIDE) return gba10_guide();
	}
	return 0;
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

#define HOME_CFG   "/accounts/1000/shared/misc/" MYA_DATA "/home.txt"
#define HOME_CACHE "/accounts/1000/shared/misc/" MYA_DATA "/home_bg.565"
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

/* 2.4 top bar on every list screen: HOME · PLAY LIST · THƯ VIỆN · GẦN ĐÂY (orange underline on the
   open one), clock and settings gear on the right; on_image = white text over a picture */
static void draw_header(MyaCanvas *c, int on_image)
{
	static const char *names[4] = { "HOME", "PLAY LIST", "THƯ VIỆN", "GẦN ĐÂY" };
	static const int scr_of[4] = { SCR_HOME, SCR_PLAY, SCR_LIB, SCR_RECENT };
	int i, x = U(24), active = screen == SCR_BG ? (pick_cover ? SCR_PLAY : SCR_HOME) : screen;
	uint32_t on_c = on_image ? C_WHITE : C_INK, off_c = on_image ? MYA_RGB(0xC9, 0xC9, 0xD3) : C_GREY;
	char t[8];
	time_t now = time(0);
	struct tm tmv;
	for (i = 0; i < 4; i++) {
		int on = scr_of[i] == active, w = mya_text_width(MYA_SEMI, U(15), names[i]);
		mya_text(c, MYA_SEMI, U(15), x, U(26), names[i], on ? on_c : off_c, 0);
		if (on) mya_round(c, x, U(54), w, U(4), U(2), C_ORANGE, 255);
		hit(x - U(12), U(4), w + U(24), U(64), HIT_NAV, scr_of[i]);
		x += w + U(26);
	}
	localtime_r(&now, &tmv);
	snprintf(t, sizeof(t), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
	mya_text(c, MYA_REGULAR, U(15), c->w - U(78) - mya_text_width(MYA_REGULAR, U(15), t), U(26), t, on_c, 0);
	/* settings: gear, top right */
	mya_circle(c, c->w - U(41), U(37), U(19), on_image ? C_INK : C_FIELD, on_image ? 150 : 255);
	if (on_image ? gear_w.rgba : gear_d.rgba) mya_image_draw(c, on_image ? &gear_w : &gear_d, c->w - U(52), U(26), U(22), U(22), 0);
	hit(c->w - U(70), U(4), U(64), U(64), HIT_GEAR, 0);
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

static void draw_tabs(MyaCanvas *c, int y) { draw_tabs_at(c, U(22), y, filter, HIT_TAB, MYA_TABS, 0); }

/* the game the orange button plays */
static MyaGame *nav_game(void)
{
	if (screen == SCR_HOME) return fav_game(fav_sel);
	if (screen == SCR_PLAY || screen == SCR_LIB || screen == SCR_RECENT) return sel_game();
	return last_played();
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

/* ---- 2.4 Play list (approved mockup G:/MYA-Games-Playlist-Mockup-2.png): the selected game's cover,
   blurred and darkened, fills the screen; big title + stats; a row of square covers (the middle one
   bigger, a white focus ring); key hints at the bottom. The covers are blended GPU layers that slide;
   the background and the text are redrawn in software when the selection settles. */
#define PL_CY     410                  /* centre line of the cover row (layout units) */
#define PL_BIG    240
#define PL_SMALL  180
#define PL_STEP   228                  /* centre to centre */
#define CARD_SLOTS 8                   /* GPU layers 0..7 = covers */
#define LAYER_RING 9

/* indices of the cards in view, farthest first (the middle one is drawn last, on top) */
static void play_order(int *order, int *no)
{
	int k, a, b, lo = (int)floorf(anim_pos) - 3, hi = (int)ceilf(anim_pos) + 3;
	*no = 0;
	for (k = lo; k <= hi; k++) if (k >= 0 && k < list_n && fabsf(k - anim_pos) < 2.8f && *no < 7) order[(*no)++] = k;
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

/* cover position for a card d places from the middle (d may be fractional while sliding) */
static void play_geom(float d, int *x, int *y, int *s)
{
	float t = fabsf(d) < 1.0f ? fabsf(d) : 1.0f;
	*s = U(PL_BIG - (PL_BIG - PL_SMALL) * t);
	*x = (int)(U(360) + d * U(PL_STEP) + 0.5f) - *s / 2;
	*y = U(PL_CY) - *s / 2;
}

/* blurred, darkened cover of g over the whole canvas (cached for the last game) */
static MyaCanvas plbg;
static const MyaGame *plbg_game = 0;
#define BLUR_N 24
static void play_bg(MyaCanvas *c, MyaGame *g)
{
	float gr[BLUR_N][BLUR_N][3], tmp[BLUR_N][BLUR_N][3];
	int i, j, x, y, tw, th, pass;
	const uint16_t *t;
	if (plbg_game == g && plbg.w == c->w && plbg.h == c->h && plbg.px) { memcpy(c->px, plbg.px, (size_t)c->w * c->h * 2); return; }
	t = mya_lib_thumb(g, &tw, &th);
	for (j = 0; j < BLUR_N; j++)
		for (i = 0; i < BLUR_N; i++) {
			if (t) {   /* average a 3x3 sample patch of the (centre-cropped) cover per cell */
				int side = tw < th ? tw : th, ox = (tw - side) / 2, oy = (th - side) / 2, a, b, n = 0;
				float r = 0, gg = 0, bb = 0;
				for (b = 0; b < 3; b++)
					for (a = 0; a < 3; a++) {
						int sx = ox + (i * 3 + a) * side / (BLUR_N * 3), sy = oy + (j * 3 + b) * side / (BLUR_N * 3);
						uint16_t p = t[sy * tw + sx];
						r += ((p >> 11) & 31) * 255.0f / 31; gg += ((p >> 5) & 63) * 255.0f / 63; bb += (p & 31) * 255.0f / 31; n++;
					}
				gr[j][i][0] = r / n; gr[j][i][1] = gg / n; gr[j][i][2] = bb / n;
			} else {   /* no picture: the system's colours */
				const MyaSystem *ms = &mya_systems[g->sys];
				float f = (i + j) / (2.0f * (BLUR_N - 1));
				gr[j][i][0] = ((ms->c1 >> 16) & 255) * (1 - f) + ((ms->c2 >> 16) & 255) * f;
				gr[j][i][1] = ((ms->c1 >> 8) & 255) * (1 - f) + ((ms->c2 >> 8) & 255) * f;
				gr[j][i][2] = (ms->c1 & 255) * (1 - f) + (ms->c2 & 255) * f;
			}
		}
	for (pass = 0; pass < 3; pass++) {   /* soften: 3x3 box blur, three times */
		for (j = 0; j < BLUR_N; j++)
			for (i = 0; i < BLUR_N; i++) {
				int a, b, n = 0, ch;
				float s[3] = { 0, 0, 0 };
				for (b = -1; b <= 1; b++)
					for (a = -1; a <= 1; a++) {
						int ii = i + a, jj = j + b;
						if (ii < 0 || jj < 0 || ii >= BLUR_N || jj >= BLUR_N) continue;
						for (ch = 0; ch < 3; ch++) s[ch] += gr[jj][ii][ch];
						n++;
					}
				for (ch = 0; ch < 3; ch++) tmp[j][i][ch] = s[ch] / n;
			}
		memcpy(gr, tmp, sizeof(gr));
	}
	mya_canvas_alloc(&plbg, c->w, c->h);
	if (!plbg.px) return;
	{
		/* top ~2/3: the cover itself, sharp (bilinear from the centre-cropped thumbnail), a little
		   darkened for the white text; then it melts into the blurred colours; the bottom third is
		   blurred and dark under the cover row and the hints (like the reference) */
		int side = t ? (tw < th ? tw : th) : 0, ox = t ? (tw - side) / 2 : 0, oy = t ? (th - side) / 2 : 0;
		for (y = 0; y < c->h; y++) {
			float fy = (float)y * (BLUR_N - 1) / (c->h - 1), wy;
			int j0 = (int)fy, j1 = j0 + 1 < BLUR_N ? j0 + 1 : j0;
			float yy = (float)y / c->h;
			float sharp = !t ? 0.0f : yy < 0.52f ? 1.0f : yy < 0.74f ? 1.0f - (yy - 0.52f) / 0.22f : 0.0f;
			float shade = yy < 0.52f ? 0.66f - 0.08f * yy / 0.52f : 0.58f - 0.40f * (yy - 0.52f) / 0.48f;
			float sy = t ? (oy + (float)y * (side - 1) / (c->h - 1)) : 0, wsy;
			int sy0 = (int)sy, sy1 = t && sy0 + 1 < th ? sy0 + 1 : sy0;
			uint16_t *row = plbg.px + y * c->w;
			wy = fy - j0; wsy = sy - sy0;
			sharp = sharp * sharp * (3 - 2 * sharp);   /* smooth step */
			for (x = 0; x < c->w; x++) {
				float fx = (float)x * (BLUR_N - 1) / (c->w - 1), wx;
				int i0 = (int)fx, i1 = i0 + 1 < BLUR_N ? i0 + 1 : i0, ch;
				int v[3];
				float sv[3] = { 0, 0, 0 };
				wx = fx - i0;
				if (sharp > 0.0f) {
					float sx = ox + (float)x * (side - 1) / (c->w - 1), wsx = sx - (int)sx;
					int sx0 = (int)sx, sx1 = sx0 + 1 < tw ? sx0 + 1 : sx0;
					uint16_t p00 = t[sy0 * tw + sx0], p01 = t[sy0 * tw + sx1], p10 = t[sy1 * tw + sx0], p11 = t[sy1 * tw + sx1];
#define CH(p, k) ((k) == 0 ? ((p) >> 11 & 31) * 8.226f : (k) == 1 ? ((p) >> 5 & 63) * 4.048f : ((p) & 31) * 8.226f)
					for (ch = 0; ch < 3; ch++)
						sv[ch] = (CH(p00, ch) * (1 - wsx) + CH(p01, ch) * wsx) * (1 - wsy) + (CH(p10, ch) * (1 - wsx) + CH(p11, ch) * wsx) * wsy;
#undef CH
				}
				for (ch = 0; ch < 3; ch++) {
					float top = gr[j0][i0][ch] * (1 - wx) + gr[j0][i1][ch] * wx;
					float bot = gr[j1][i0][ch] * (1 - wx) + gr[j1][i1][ch] * wx;
					float blur = top * (1 - wy) + bot * wy;
					v[ch] = (int)((sv[ch] * sharp + blur * (1 - sharp)) * shade + 8);   /* + a little navy lift */
				}
				v[2] += 10;
				row[x] = (uint16_t)(((v[0] > 255 ? 255 : v[0]) >> 3) << 11 | ((v[1] > 255 ? 255 : v[1]) >> 2) << 5 | ((v[2] > 255 ? 255 : v[2]) >> 3));
			}
		}
	}
	plbg_game = g;
	memcpy(c->px, plbg.px, (size_t)c->w * c->h * 2);
}

/* white key cap + label (hints row); returns the width used */
static int hint(MyaCanvas *c, int x, int y, const char *key, const char *label)
{
	int kw = mya_text_width(MYA_SEMI, U(12), key) + U(16), h = U(26);
	if (kw < h) kw = h;
	mya_round(c, x, y, kw, h, h / 2, C_WHITE, 255);
	mya_text_center(c, MYA_SEMI, U(12), x + kw / 2, y + (h - U(12) * 13 / 10) / 2, key, C_INK, 0);
	return kw + U(8) + mya_text(c, MYA_SEMI, U(13), x + kw + U(8), y + (h - U(13) * 13 / 10) / 2, label, C_WHITE, 0);
}

static void render_play(MyaCanvas *c, int in_game)
{
	MyaGame *g;
	char a[64], b[64], line[200];
	int i, x, y, k, w;
	if (!list_n) {
		draw_header(c, 0);
		draw_tabs(c, U(84));
		y = U(160);
		mya_text(c, MYA_SEMI, U(24), U(40), y, library_empty_title(), C_INK, U(640)); y += U(50);
		if (!mya_lib_count()) {
			mya_text(c, MYA_LIGHT, U(15), U(40), y, "Chép game vào misc/roms trong bộ nhớ máy hoặc thẻ nhớ:", C_SOFT, U(640)); y += U(30);
			mya_text(c, MYA_LIGHT, U(15), U(40), y, "gba (.gba)  ·  gbc (.gb .gbc)  ·  nes (.nes)", C_SOFT, U(640)); y += U(26);
			mya_text(c, MYA_LIGHT, U(15), U(40), y, "snes (.smc .sfc)  ·  sega (.md .gen .bin .sms .gg)", C_SOFT, U(640));
		}
		return;
	}
	k = play_nearest();
	g = mya_lib_game(list[k]);
	play_bg(c, g);
	draw_header(c, 1);

	/* system filter: white pill on the chosen one */
	x = U(24); y = U(82);
	for (i = 0; i < MYA_TABS; i++) {
		const char *t = tab_label(i);
		if (i == filter) w = pill(c, x, y, U(32), U(14), t, MYA_SEMI, U(13), C_WHITE, C_INK, 0);
		else { w = mya_text_width(MYA_REGULAR, U(13), t) + U(20); mya_text(c, MYA_REGULAR, U(13), x + U(10), y + U(7), t, MYA_RGB(0xC9, 0xC9, 0xD3), 0); }
		hit(x, y - U(6), w, U(44), HIT_TAB, i);
		x += w + U(4);
	}

	/* title + stats */
	mya_text(c, MYA_SEMI, U(44), U(24), U(132), g->name, C_WHITE, U(672));
	w = pill(c, U(26), U(202), U(26), U(10), mya_systems[g->sys].label, MYA_SEMI, U(12), mya_systems[g->sys].badge, C_WHITE, 0);
	fmt_when(g->last, a, sizeof(a));
	if (g->secs) { fmt_time(g->secs, b, sizeof(b)); snprintf(line, sizeof(line), "%s  ·  đã chơi %s%s", a, b, g->saved ? "  ·  có bản lưu" : ""); }
	else snprintf(line, sizeof(line), "%s", a);
	mya_text(c, MYA_REGULAR, U(15), U(26) + w + U(12), U(204), line, MYA_RGB(0xE4, 0xE4, 0xEC), U(640) - w);

	/* position in the list */
	snprintf(line, sizeof(line), "%d / %d", k + 1, list_n);
	mya_text_center(c, MYA_REGULAR, U(13), U(360), U(PL_CY + PL_BIG / 2 + 28), line, MYA_RGB(0xC9, 0xC9, 0xD3), 0);

	/* hints (the cover one is a button too) */
	x = U(24); y = c->h - U(58);
	x += hint(c, x, y, "Enter", "CHƠI") + U(22);
	x += hint(c, x, y, "A D", "CHỌN GAME") + U(22);
	w = hint(c, x, y, "C", "ĐỔI ẢNH BÌA");
	hit(x - U(8), y - U(12), w + U(16), U(50), HIT_COVER, 0);
	x += w + U(22);
	if (in_game) hint(c, x, y, "K", "VỀ GAME");

	hit(0, U(PL_CY - PL_BIG / 2 - 10), c->w, U(PL_BIG + 20), HIT_CARD, 0);   /* tap middle = play, sides = move, swipe = drag */
	if (sheet_slot < 0) return;                  /* covers are GPU layers (play_composite) */
	{   /* under the "Gắn game" sheet: drawn in software, still */
		int order[7], no = 0, j, cx, cy, s;
		play_order(order, &no);
		for (j = 0; j < no; j++) {
			play_geom(order[j] - anim_pos, &cx, &cy, &s);
			draw_card(c, mya_lib_game(list[order[j]]), cx, cy, s, s, U(18), 1, 0);
		}
	}
}

/* ---- the covers on the GPU: each is drawn once into its own blended layer */
static int card_slot_idx[CARD_SLOTS] = { -1, -1, -1, -1, -1, -1, -1, -1 };
static MyaCanvas card_c, card_m;
static int ring_ready = 0;

static void card_cache_reset(void)
{
	int i;
	for (i = 0; i < CARD_SLOTS; i++) card_slot_idx[i] = -1;
	ring_ready = 0;
	plbg_game = 0;
}

/* layer holding list[idx]'s cover, drawing + uploading it if needed (render = 0: only look up) */
static int card_layer(int idx, int render)
{
	int i, far = 0, s = U(PL_BIG);
	float worst = -1.0f;
	for (i = 0; i < CARD_SLOTS; i++) if (card_slot_idx[i] == idx) return i;
	if (!render) return -1;
	for (i = 0; i < CARD_SLOTS; i++) {   /* free slot, else the card farthest from view */
		float dist = card_slot_idx[i] < 0 ? 1e9f : fabsf(card_slot_idx[i] - anim_pos);
		if (dist > worst) { worst = dist; far = i; }
	}
	mya_canvas_alloc(&card_c, s, s); mya_canvas_alloc(&card_m, s, s);
	if (!card_c.px || !card_m.px) return -1;
	mya_clear(&card_c, C_INK); mya_clear(&card_m, 0);
	draw_card(&card_c, mya_lib_game(list[idx]), 0, 0, s, s, U(20), 1, 0);
	mya_round(&card_m, 0, 0, s, s, U(20), C_WHITE, 255);
	upload_rgba(far, &card_c, &card_m);
	card_slot_idx[far] = idx;
	return far;
}

/* white focus ring around the middle cover */
static void ring_build(void)
{
	int pad = U(7), s = U(PL_BIG) + 2 * pad;
	mya_canvas_alloc(&card_c, s, s); mya_canvas_alloc(&card_m, s, s);
	if (!card_c.px || !card_m.px) return;
	mya_clear(&card_c, C_WHITE); mya_clear(&card_m, 0);
	mya_round(&card_m, 0, 0, s, s, U(26), C_WHITE, 255);
	mya_round(&card_m, U(5), U(5), s - U(10), s - U(10), U(22), 0, 255);
	upload_rgba(LAYER_RING, &card_c, &card_m);
	ring_ready = 1;
}

static void play_composite(void)
{
	int order[7], no = 0, a;
	play_order(order, &no);
	for (a = 0; a < no; a++) {
		int x, y, s, layer = card_layer(order[a], 1);
		play_geom(order[a] - anim_pos, &x, &y, &s);
		if (layer >= 0) video_layer_draw(layer, x, y, s, s);
	}
	if (!ring_ready) ring_build();
	{
		int pad = U(7), s = U(PL_BIG) + 2 * pad;
		video_layer_draw(LAYER_RING, U(360) - s / 2, U(PL_CY) - s / 2, s, s);
	}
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
	rows_vis = (c->h - U(10) - top_y) / cell_h + 1;
	if (sel_row < lib_top_row) lib_top_row = sel_row;
	if (sel_row > lib_top_row + (rows_vis > 1 ? rows_vis - 2 : 0)) lib_top_row = sel_row - (rows_vis > 1 ? rows_vis - 2 : 0);
	if (lib_top_row < 0) lib_top_row = 0;
	for (i = lib_top_row * 4; i < list_n; i++) {
		int col = i % 4, row = i / 4 - lib_top_row;
		int x = U(22 + col * 172), y = top_y + row * cell_h;
		MyaGame *g = mya_lib_game(list[i]);
		char sub[64];
		if (y > c->h - U(10)) break;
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
	for (s = 0; s < SYS_COUNT; s++) {   /* two columns */
#ifdef MYA_JAVA_ONLY
		int cx = U(22), cy = y;
		if (!MYA_SYS_SHOWN(s)) continue;
#else
		int cx = U(s % 2 ? 372 : 22), cy = y + (s / 2) * U(34);
#endif
		pill(c, cx, cy, U(26), U(10), mya_systems[s].label, MYA_SEMI, U(12), mya_systems[s].badge, C_WHITE, U(72));
		snprintf(t, sizeof(t), "roms/%s  ·  %d game", mya_systems[s].id, n[s]);
		mya_text(c, MYA_REGULAR, U(14), cx + U(82), cy + U(3), t, C_INK, U(260));
	}
#ifdef MYA_JAVA_ONLY
	y += U(34);
#else
	y += ((SYS_COUNT + 1) / 2) * U(34);
#endif
	y += U(8);
#ifndef MYA_JAVA_ONLY
	mya_text(c, MYA_LIGHT, U(13), U(22), y, gba10_bios_ok ? "BIOS GBA: đã có (misc/roms/gba/gba_bios.bin)" : "BIOS GBA: chưa có - chép gba_bios.bin vào misc/roms/gba để chơi GBA", gba10_bios_ok ? C_GREY : C_ORANGE, U(676));
	y += U(24);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, ps1_bios() ? "BIOS PS1: đã có (misc/roms/ps1)" : "BIOS PS1: chưa có - nhiều game vẫn chạy; chép scph5501.bin vào misc/roms/ps1 để chạy chuẩn hơn", C_GREY, U(676));
#endif
	y += U(34);
	mya_text(c, MYA_SEMI, U(16), U(22), y, "Phím", C_INK, 0);
	y += U(26);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, "Menu: 1-5 đổi màn · Q / P đổi tab · A / D chọn · Enter chơi · F tìm · K quay lại", C_SOFT, U(676)); y += U(22);
#ifdef MYA_JAVA_ONLY
	mya_text(c, MYA_LIGHT, U(13), U(22), y, "Trong game: W E R · S D F · X C V = phím số 1 - 9 · Z = 0 · I J N L = lên trái xuống phải · Space chọn", C_GREY, U(676)); y += U(20);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, "Q / P = phím mềm trái / phải · Del = quay lại · A = * · G = # · M = về menu · đổi phím: misc/j2me/keys.txt", C_GREY, U(676)); y += U(30);
	mya_text(c, MYA_LIGHT, U(12), U(22), y, "MYA Java 0.4 · phoneME CVM, MIDPath, TinySoundFont (GPL) · Giao diện MYA Games", C_GREY, U(676));
#else
	mya_text(c, MYA_LIGHT, U(13), U(22), y, "Trong game: W A S D · L = A · K = B · O / I = X / Y · Q / P = L / R · E / U = L2 / R2", C_SOFT, U(676)); y += U(22);
	mya_text(c, MYA_LIGHT, U(13), U(22), y, "Space = Start · Enter = Select · Z lưu · X tải · chạm “Về menu” để thoát", C_SOFT, U(676)); y += U(34);
	mya_text(c, MYA_LIGHT, U(12), U(22), y, "MYA Games 2.3 · gpSP, Gambatte, FCEUmm, Snes9x 2010, Genesis Plus GX, PCSX ReARMed, FinalBurn Neo", MYA_RGB(0xB0, 0xB0, 0xB6), U(676));
#endif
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
	draw_tabs_at(c, U(26), top + U(78), sheet_filter, HIT_STAB, MYA_TABS, tabs);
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
	if (screen != SCR_HOME && screen != SCR_PLAY) draw_header(c, 0);   /* those two draw it on their picture */
	switch (screen) {
	case SCR_HOME: render_home(c); break;
	case SCR_PLAY: render_play(c, in_game); break;
	case SCR_LIB: render_library(c); break;
	case SCR_RECENT: render_recent(c); break;
	case SCR_BG: render_bg(c); break;
	default: render_settings(c); break;
	}
	if (in_game && screen != SCR_PLAY) {   /* (Play list shows it among its hints) */
		const char *t = "K  quay lại game";
		int w = mya_text_width(MYA_REGULAR, U(13), t) + U(32);
		mya_round(c, c->w - U(20) - w, c->h - U(56), w, U(36), U(18), C_INK, 220);
		mya_text(c, MYA_REGULAR, U(13), c->w - U(20) - w + U(16), c->h - U(56) + (U(36) - U(13) * 13 / 10) / 2, t, C_WHITE, 0);
	}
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
		if (g->sys == SYS_JAVA) {   /* the Java VM runs as a child process, see mya_java.c */
			if (mya_java_run(g) != 0) say(mya_java_error()[0] ? mya_java_error() : "Không chạy được game Java này");
		} else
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
	{ static int java_checked; if (!java_checked) { java_checked = 1; mya_java_returned(); mya_lib_scan(); } }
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
					else if (k == SDLK_q) { sheet_filter = (sheet_filter + MYA_TABS - 1) % MYA_TABS; sheet_sel = sheet_top = 0; sheet_build(); }
					else if (k == SDLK_p) { sheet_filter = (sheet_filter + 1) % MYA_TABS; sheet_sel = sheet_top = 0; sheet_build(); }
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
				else if (k == SDLK_q) { filter = (filter + MYA_TABS - 1) % MYA_TABS; home_cur = lib_sel = lib_top_row = 0; build_list(); }
				else if (k == SDLK_p) { filter = (filter + 1) % MYA_TABS; home_cur = lib_sel = lib_top_row = 0; build_list(); }
				else if (k == SDLK_f && screen == SCR_LIB) searching = 1;
				else if (k == SDLK_c && screen == SCR_PLAY && list_n) { MyaGame *g = mya_lib_game(list[home_cur]); snprintf(cover_key, sizeof(cover_key), "%s", g->key); pick_cover = 1; set_screen(SCR_BG); }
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
						if (swipe_x0 < U(240)) { if (home_cur > 0) home_cur--; }
						else if (swipe_x0 > U(480)) { if (home_cur < list_n - 1) home_cur++; }
						else if (anim_pos == (float)home_cur) play_button(out, &result);   /* the middle cover: play */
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
					anim_pos = swipe_p0 - (float)dx / U(PL_STEP);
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
						else if (fav_sel == h->val) play_button(out, &result);   /* second tap plays (no play button any more) */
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
		{   /* the clock in the top bar */
			static long shown_min = -1;
			long m = (long)(time(0) / 60);
			if (m != shown_min) { shown_min = m; dirty = 1; }
		}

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
