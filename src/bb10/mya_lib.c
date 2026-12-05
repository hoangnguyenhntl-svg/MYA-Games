/* MYA Games game list - see mya_lib.h */
#include "mya_lib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include "../logging.h"

const MyaSystem mya_systems[SYS_COUNT] = {
	{ "gba",  "GBA",  0,                                  ";gba;zip;",                         0x6B4FD8, 0x2B1F6B, 0x6B4FD8 },
	{ "gbc",  "GBC",  "gambatte_libretro_qnx.so",         ";gb;gbc;sgb;",                      0x3CC35A, 0x1E6E3A, 0x2FA34B },
	{ "nes",  "NES",  "fceumm_libretro_qnx.so",           ";nes;fds;unf;unif;",                0xE8384A, 0x7A1420, 0xE8384A },
	{ "snes", "SNES", "snes9x2010_libretro_qnx.so",       ";smc;sfc;swc;fig;",                 0x8A9AE0, 0x3A3F86, 0x7C8BD6 },
	{ "sega", "Sega", "genesis_plus_gx_libretro_qnx.so",  ";md;gen;smd;bin;sms;gg;sg;mdx;68k;", 0x3A3A44, 0x0E0E12, 0x2E2E36 },
};

#define BASE      "/accounts/1000/shared/misc"
#define SDBASE    "/accounts/1000/removable/sdcard/misc"
#define STATS     BASE "/gbaemu/stats.txt"
#define MAX_GAMES 1024

static MyaGame games[MAX_GAMES];
static int ngames = 0;
static uint16_t *thumbs[MAX_GAMES];
static int thumb_w[MAX_GAMES], thumb_h[MAX_GAMES];
static signed char thumb_tried[MAX_GAMES];

static const char *ext_of(const char *name)
{
	const char *d = strrchr(name, '.');
	return d ? d + 1 : "";
}

static int ext_in(const char *ext, const char *list)
{
	char e[16];
	int i;
	if (!*ext || strlen(ext) > 10) return 0;
	e[0] = ';';
	for (i = 0; ext[i]; i++) e[i + 1] = (char)tolower((unsigned char)ext[i]);
	e[i + 1] = ';'; e[i + 2] = 0;
	return strstr(list, e) != 0;
}

/* "Some Game (U) [!].smc" -> "Some Game" */
static void clean_name(const char *file, char *out, int n)
{
	char tmp[256];
	const char *dot = strrchr(file, '.');
	int len = dot ? (int)(dot - file) : (int)strlen(file), i, o = 0, depth = 0;
	if (len > 250) len = 250;
	memcpy(tmp, file, len); tmp[len] = 0;
	for (i = 0; tmp[i] && o < n - 1; i++) {
		char ch = tmp[i];
		if (ch == '(' || ch == '[') { depth++; continue; }
		if (ch == ')' || ch == ']') { if (depth) depth--; continue; }
		if (depth) continue;
		out[o++] = ch == '_' ? ' ' : ch;
	}
	out[o] = 0;
	while (o > 0 && out[o - 1] == ' ') out[--o] = 0;
	if (!out[0]) snprintf(out, n, "%.*s", len, file);
}

static void scan_dir(const char *dir, int sys)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	if (!d) return;
	while ((e = readdir(d)) && ngames < MAX_GAMES) {
		MyaGame *g;
		if (e->d_name[0] == '.') continue;
		if (!ext_in(ext_of(e->d_name), mya_systems[sys].exts)) continue;
		if (sys == SYS_SEGA && !strcasecmp(ext_of(e->d_name), "bin") && strstr(e->d_name, "bios")) continue;
		g = &games[ngames++];
		memset(g, 0, sizeof(*g));
		snprintf(g->path, sizeof(g->path), "%s/%s", dir, e->d_name);
		clean_name(e->d_name, g->name, sizeof(g->name));
		snprintf(g->key, sizeof(g->key), "%s/%s", mya_systems[sys].id, e->d_name);
		g->sys = sys;
	}
	closedir(d);
}

static void stats_load(void)
{
	FILE *f = fopen(STATS, "r");
	char line[640];
	if (!f) return;
	while (fgets(line, sizeof(line), f)) {
		char *t1 = strchr(line, '\t'), *t2, *t3;
		int i;
		if (!t1) continue;
		*t1++ = 0;
		t2 = strchr(t1, '\t'); if (!t2) continue; *t2++ = 0;
		t3 = strchr(t2, '\t'); if (!t3) continue; *t3++ = 0;
		for (i = 0; i < ngames; i++)
			if (!strcmp(games[i].key, line)) {
				games[i].last = atol(t1); games[i].secs = atol(t2); games[i].saved = atoi(t3);
				break;
			}
	}
	fclose(f);
}

static void stats_save(void)
{
	FILE *f = fopen(STATS, "w");
	int i;
	if (!f) return;
	for (i = 0; i < ngames; i++)
		if (games[i].last || games[i].secs || games[i].saved)
			fprintf(f, "%s\t%ld\t%ld\t%d\n", games[i].key, games[i].last, games[i].secs, games[i].saved);
	fclose(f);
}

static int cmp_game(const void *a, const void *b)
{
	const MyaGame *x = (const MyaGame *)a, *y = (const MyaGame *)b;
	if (x->last != y->last) return y->last > x->last ? 1 : -1;     /* recently played first */
	return strcasecmp(x->name, y->name);
}

int mya_lib_scan(void)
{
	int s, i;
	char dir[256];
	for (i = 0; i < ngames; i++) { free(thumbs[i]); thumbs[i] = 0; thumb_tried[i] = 0; }
	ngames = 0;
	mkdir(BASE "/roms", 0777);
	for (s = 0; s < SYS_COUNT; s++) {
		snprintf(dir, sizeof(dir), "%s/roms/%s", BASE, mya_systems[s].id);
		mkdir(dir, 0777);
		scan_dir(dir, s);
		snprintf(dir, sizeof(dir), "%s/roms/%s", SDBASE, mya_systems[s].id);
		scan_dir(dir, s);
	}
	stats_load();
	qsort(games, ngames, sizeof(MyaGame), cmp_game);
	SLOG("[LIB] %d games", ngames);
	return ngames;
}

int mya_lib_count(void) { return ngames; }
MyaGame *mya_lib_game(int i) { return (i >= 0 && i < ngames) ? &games[i] : 0; }

MyaGame *mya_lib_find(const char *path)
{
	int i;
	for (i = 0; i < ngames; i++) if (!strcmp(games[i].path, path)) return &games[i];
	return 0;
}

int mya_lib_system_of(const char *path)
{
	int s;
	char frag[32];
	for (s = 0; s < SYS_COUNT; s++) {
		snprintf(frag, sizeof(frag), "/roms/%s/", mya_systems[s].id);
		if (strstr(path, frag)) return s;
	}
	for (s = 0; s < SYS_COUNT; s++) if (ext_in(ext_of(path), mya_systems[s].exts)) return s;
	return -1;
}

void mya_lib_session(MyaGame *g, long secs, int saved)
{
	if (!g) return;
	g->last = (long)time(0);
	if (secs > 0) g->secs += secs;
	if (saved) g->saved = 1;
	stats_save();
}

void mya_lib_mark_saved(MyaGame *g) { if (g && !g->saved) { g->saved = 1; stats_save(); } }

const char *mya_lib_dir(const char *what, int sys)
{
	static char buf[256];
	snprintf(buf, sizeof(buf), BASE "/gbaemu/%s", what);
	mkdir(buf, 0777);
	snprintf(buf, sizeof(buf), BASE "/gbaemu/%s/%s", what, mya_systems[sys].id);
	mkdir(buf, 0777);
	return buf;
}

static void thumb_path(const MyaGame *g, char *out, int n)
{
	const char *file = strrchr(g->key, '/');
	snprintf(out, n, "%s/%s.thumb", mya_lib_dir("shots", g->sys), file ? file + 1 : g->key);
}

/* file: "MYT1" w h (u16 each) + RGB565 pixels */
void mya_lib_save_thumb(const MyaGame *g, const uint16_t *px, int w, int h, int pitch_px)
{
	char path[512];
	FILE *f;
	int j;
	uint16_t wh[2];
	if (!g || !px || w <= 0 || h <= 0) return;
	thumb_path(g, path, sizeof(path));
	f = fopen(path, "wb");
	if (!f) return;
	wh[0] = (uint16_t)w; wh[1] = (uint16_t)h;
	fwrite("MYT1", 1, 4, f);
	fwrite(wh, 2, 2, f);
	for (j = 0; j < h; j++) fwrite(px + j * pitch_px, 2, w, f);
	fclose(f);
	{   /* drop the cached copy so the card shows the new picture */
		int i;
		for (i = 0; i < ngames; i++) if (&games[i] == g) { free(thumbs[i]); thumbs[i] = 0; thumb_tried[i] = 0; }
	}
}

const uint16_t *mya_lib_thumb(MyaGame *g, int *w, int *h)
{
	int i = (int)(g - games);
	if (i < 0 || i >= ngames) return 0;
	if (!thumb_tried[i]) {
		char path[512], magic[4];
		uint16_t wh[2];
		FILE *f;
		thumb_tried[i] = 1;
		thumb_path(g, path, sizeof(path));
		f = fopen(path, "rb");
		if (f) {
			if (fread(magic, 1, 4, f) == 4 && !memcmp(magic, "MYT1", 4) && fread(wh, 2, 2, f) == 2 &&
			    wh[0] > 0 && wh[1] > 0 && wh[0] <= 1024 && wh[1] <= 1024) {
				thumbs[i] = (uint16_t *)malloc((size_t)wh[0] * wh[1] * 2);
				if (fread(thumbs[i], 2, (size_t)wh[0] * wh[1], f) != (size_t)wh[0] * wh[1]) { free(thumbs[i]); thumbs[i] = 0; }
				thumb_w[i] = wh[0]; thumb_h[i] = wh[1];
			}
			fclose(f);
		}
	}
	if (!thumbs[i]) return 0;
	*w = thumb_w[i]; *h = thumb_h[i];
	return thumbs[i];
}

void mya_lib_drop_thumb(MyaGame *g)
{
	int i = (int)(g - games);
	if (i < 0 || i >= ngames) return;
	free(thumbs[i]); thumbs[i] = 0; thumb_tried[i] = 0;
}
