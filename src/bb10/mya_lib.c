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
	{ "ps1",  "PS1",  "pcsx_rearmed_libretro_qnx.so",     ";cue;pbp;chd;m3u;ccd;iso;img;bin;",  0x5C6F86, 0x232A36, 0x4A6488 },
	{ "arcade", "Arcade", "fbneo_libretro_qnx.so",        ";zip;7z;",                          0xF2A33A, 0xA8401C, 0xE07A22 },
	{ "j2me", "Java", 0,                                   ";jar;",                             0x2AA5A0, 0x0F4C5C, 0x1F8F8A },
};

#define BASE      "/accounts/1000/shared/misc"
#define SDBASE    "/accounts/1000/removable/sdcard/misc"
#define STATS     BASE "/" MYA_DATA "/stats.txt"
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

static int file_exists(const char *dir, const char *name, int len, const char *ext)
{
	char p[600];
	struct stat st;
	snprintf(p, sizeof(p), "%s/%.*s.%s", dir, len, name, ext);
	return stat(p, &st) == 0;
}

/* PS1: one entry per game - a .bin / .img next to its .cue / .ccd is part of that disc, the BIOS
   files (scph*.bin, *bios*) are not games */
static int ps1_listed(const char *dir, const char *name)
{
	const char *ext = ext_of(name);
	int len = (int)(ext - name) - 1;
	char low[256];
	int i;
	for (i = 0; name[i] && i < 255; i++) low[i] = (char)tolower((unsigned char)name[i]);
	low[i] = 0;
	if (!strncmp(low, "scph", 4) || strstr(low, "bios") || strstr(low, "psxonpsp")) return 0;
	if (!strcasecmp(ext, "bin") || !strcasecmp(ext, "img")) {
		if (strstr(low, "(track ")) return 0;    /* multi-track disc: listed through its .cue */
		if (file_exists(dir, name, len, "cue") || file_exists(dir, name, len, "CUE") ||
		    file_exists(dir, name, len, "ccd") || file_exists(dir, name, len, "CCD")) return 0;
	}
	return 1;
}

/* Arcade: BIOS / device sets that sit next to the games but cannot be played on their own */
static int arcade_bios(const char *name)
{
	static const char *bios[] = { "neogeo", "neocdz", "pgm", "decocass", "isgsm", "midssio", "nmk004",
		"ym2608", "cchip", "bubsys", "namcoc69", "namcoc70", "namcoc75", "qsound", "skns", "hng64",
		"cpzn1", "cpzn2", "coh1000c", "coh1000t", "konamigx", "taitofx1", "stvbios", "sys246",
		"naomi", "awbios", "megaplay", "megatech", "playch10", "nss", "fdsbios", "spec128", "msx",
		"coleco", "channelf", "sgx", "segacd", "spectrum", 0 };
	char low[64];
	const char *dot = strrchr(name, '.');
	int i, len = dot ? (int)(dot - name) : (int)strlen(name);
	if (len >= (int)sizeof(low)) return 0;
	for (i = 0; i < len; i++) low[i] = (char)tolower((unsigned char)name[i]);
	low[len] = 0;
	for (i = 0; bios[i]; i++) if (!strcmp(low, bios[i])) return 1;
	return 0;
}

/* Arcade zips are short set names ("sf2ce.zip"): the title comes from arcade_names.txt
   (name TAB title, made from FinalBurn Neo's gamelist), loaded on first use */
static char *arcade_names;

static int arcade_title(const char *file, char *out, int n)
{
	char key[72];
	const char *dot = strrchr(file, '.'), *p;
	int len = dot ? (int)(dot - file) : (int)strlen(file), i;
	if (!arcade_names) {
		const char *home = getenv("HOME");
		char path[512];
		FILE *f;
		long sz;
		snprintf(path, sizeof(path), "%s/../app/native/arcade_names.txt", home ? home : ".");
		f = fopen(path, "rb");
		if (!f) { arcade_names = (char *)calloc(1, 2); return 0; }
		fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
		arcade_names = (char *)malloc(sz + 2);
		if (!arcade_names) { fclose(f); return 0; }
		arcade_names[0] = '\n';
		sz = (long)fread(arcade_names + 1, 1, sz, f);
		arcade_names[sz + 1] = 0;
		fclose(f);
	}
	if (len <= 0 || len > 60) return 0;
	key[0] = '\n';
	for (i = 0; i < len; i++) key[i + 1] = (char)tolower((unsigned char)file[i]);
	key[len + 1] = '\t'; key[len + 2] = 0;
	p = strstr(arcade_names, key);
	if (!p) return 0;
	p += len + 2;
	for (i = 0; p[i] && p[i] != '\n' && p[i] != '\r' && i < n - 1; i++) out[i] = p[i];
	out[i] = 0;
	return i > 0;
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
		if (sys == SYS_PS1 && !ps1_listed(dir, e->d_name)) continue;
		if (sys == SYS_ARCADE && arcade_bios(e->d_name)) continue;
		g = &games[ngames++];
		memset(g, 0, sizeof(*g));
		snprintf(g->path, sizeof(g->path), "%s/%s", dir, e->d_name);
		if (sys != SYS_ARCADE || !arcade_title(e->d_name, g->name, sizeof(g->name)))
			clean_name(e->d_name, g->name, sizeof(g->name));
		snprintf(g->key, sizeof(g->key), "%s/%s", mya_systems[sys].id, e->d_name);
		g->sys = sys;
	}
	closedir(d);
}

/* stats lines of games not in the current scan (SD card unmounted, file moved): written back
   unchanged so they are not lost */
static char *stats_extra;
static size_t stats_extra_len;

static void extra_add(const char *line)
{
	size_t n = strlen(line);
	char *p = (char *)realloc(stats_extra, stats_extra_len + n + 2);
	if (!p) return;
	stats_extra = p;
	memcpy(stats_extra + stats_extra_len, line, n);
	stats_extra_len += n;
	if (!n || line[n - 1] != '\n') stats_extra[stats_extra_len++] = '\n';
	stats_extra[stats_extra_len] = 0;
}

static void stats_load(void)
{
	FILE *f = fopen(STATS, "r");
	char line[640], orig[640];
	free(stats_extra); stats_extra = 0; stats_extra_len = 0;
	if (!f) return;
	while (fgets(line, sizeof(line), f)) {
		char *t1 = strchr(line, '\t'), *t2, *t3;
		int i, found = 0;
		if (!t1) continue;
		memcpy(orig, line, sizeof(orig));
		*t1++ = 0;
		t2 = strchr(t1, '\t'); if (!t2) continue; *t2++ = 0;
		t3 = strchr(t2, '\t'); if (!t3) continue; *t3++ = 0;
		for (i = 0; i < ngames; i++)
			if (!strcmp(games[i].key, line)) {
				games[i].last = atol(t1); games[i].secs = atol(t2); games[i].saved = atoi(t3);
				found = 1;
				break;
			}
		if (!found) extra_add(orig);
	}
	fclose(f);
}

static void stats_save(void)
{
	FILE *f = fopen(STATS ".tmp", "w");
	int i, ok;
	if (!f) return;
	for (i = 0; i < ngames; i++)
		if (games[i].last || games[i].secs || games[i].saved)
			fprintf(f, "%s\t%ld\t%ld\t%d\n", games[i].key, games[i].last, games[i].secs, games[i].saved);
	if (stats_extra_len) fwrite(stats_extra, 1, stats_extra_len, f);
	ok = !ferror(f);
	if (fclose(f) != 0) ok = 0;
	if (ok) rename(STATS ".tmp", STATS); else remove(STATS ".tmp");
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
		if (!MYA_SYS_SHOWN(s)) continue;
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
	snprintf(buf, sizeof(buf), BASE "/" MYA_DATA "/%s", what);
	mkdir(buf, 0777);
	snprintf(buf, sizeof(buf), BASE "/" MYA_DATA "/%s/%s", what, mya_systems[sys].id);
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
	char path[512], tmp[520];
	FILE *f;
	int i, j, sc, tw, th, ok;
	uint16_t wh[2], *row;
	if (!g || !px || w <= 0 || h <= 0) return;
	/* small copy (cards are ~250 px): integer step, a plain pick */
	sc = (w + 255) / 256; if (sc < 1) sc = 1;
	tw = w / sc; th = h / sc;
	if (tw <= 0 || th <= 0) return;
	row = (uint16_t *)malloc((size_t)tw * 2);
	if (!row) return;
	thumb_path(g, path, sizeof(path));
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	f = fopen(tmp, "wb");
	if (!f) { free(row); return; }
	wh[0] = (uint16_t)tw; wh[1] = (uint16_t)th;
	fwrite("MYT1", 1, 4, f);
	fwrite(wh, 2, 2, f);
	for (j = 0; j < th; j++) {
		const uint16_t *s = px + (size_t)(j * sc) * pitch_px;
		for (i = 0; i < tw; i++) row[i] = s[i * sc];
		fwrite(row, 2, tw, f);
	}
	free(row);
	ok = !ferror(f);
	if (fclose(f) != 0) ok = 0;
	if (ok) rename(tmp, path); else remove(tmp);
	{   /* drop the cached copy so the card shows the new picture */
		int i;
		for (i = 0; i < ngames; i++) if (&games[i] == g) { free(thumbs[i]); thumbs[i] = 0; thumb_tried[i] = 0; }
	}
}

static void cover_path(const MyaGame *g, char *out, int n)
{
	const char *file = strrchr(g->key, '/');
	snprintf(out, n, "%s/%s.cover", mya_lib_dir("covers", g->sys), file ? file + 1 : g->key);
}

/* reads a "MYT1" w h RGB565 file */
static uint16_t *load_myt(const char *path, int *w, int *h)
{
	char magic[4];
	uint16_t wh[2], *px = 0;
	FILE *f = fopen(path, "rb");
	if (!f) return 0;
	if (fread(magic, 1, 4, f) == 4 && !memcmp(magic, "MYT1", 4) && fread(wh, 2, 2, f) == 2 &&
	    wh[0] > 0 && wh[1] > 0 && wh[0] <= 1024 && wh[1] <= 1024) {
		px = (uint16_t *)malloc((size_t)wh[0] * wh[1] * 2);
		if (px && fread(px, 2, (size_t)wh[0] * wh[1], f) != (size_t)wh[0] * wh[1]) { free(px); px = 0; }
		*w = wh[0]; *h = wh[1];
	}
	fclose(f);
	return px;
}

/* the card picture: the cover the player chose, else the last screenshot */
const uint16_t *mya_lib_thumb(MyaGame *g, int *w, int *h)
{
	int i = (int)(g - games);
	if (i < 0 || i >= ngames) return 0;
	if (!thumb_tried[i]) {
		char path[512];
		thumb_tried[i] = 1;
		cover_path(g, path, sizeof(path));
		thumbs[i] = load_myt(path, &thumb_w[i], &thumb_h[i]);
		if (!thumbs[i]) {
			thumb_path(g, path, sizeof(path));
			thumbs[i] = load_myt(path, &thumb_w[i], &thumb_h[i]);
		}
	}
	if (!thumbs[i]) return 0;
	*w = thumb_w[i]; *h = thumb_h[i];
	return thumbs[i];
}

int mya_lib_set_cover(MyaGame *g, const uint16_t *px, int w, int h)
{
	char path[512], tmp[520];
	uint16_t wh[2];
	FILE *f;
	int ok;
	if (!g || !px || w <= 0 || h <= 0 || w > 1024 || h > 1024) return 0;
	cover_path(g, path, sizeof(path));
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	f = fopen(tmp, "wb");
	if (!f) return 0;
	wh[0] = (uint16_t)w; wh[1] = (uint16_t)h;
	fwrite("MYT1", 1, 4, f);
	fwrite(wh, 2, 2, f);
	fwrite(px, 2, (size_t)w * h, f);
	ok = !ferror(f);
	if (fclose(f) != 0) ok = 0;
	if (ok) ok = rename(tmp, path) == 0;
	if (!ok) remove(tmp);
	mya_lib_drop_thumb(g);
	return ok;
}

void mya_lib_clear_cover(MyaGame *g)
{
	char path[512];
	if (!g) return;
	cover_path(g, path, sizeof(path));
	remove(path);
	mya_lib_drop_thumb(g);
}

void mya_lib_drop_thumb(MyaGame *g)
{
	int i = (int)(g - games);
	if (i < 0 || i >= ngames) return;
	free(thumbs[i]); thumbs[i] = 0; thumb_tried[i] = 0;
}
