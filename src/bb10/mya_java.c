/* MYA Games / MYA Java: Java (J2ME) games - see mya_java.h
 *
 * A Java game runs on phoneME CVM (app/native/bin/cvm) + MIDPath (app/native/midp), built by
 * j2me/build_cvm.sh and j2me/build_midp.sh.
 *
 * The VM is a CHILD process without a window. This program keeps the window and does what it
 * does for every other system: it shows the game's picture inside the in-game frame (the VM
 * draws into a shared, memory-mapped file), sends the keys and touches down a pipe (the VM's
 * stdin), and ends the VM when the player goes back to the menu.
 * (0.3.0 / 0.3.1 replaced this program with the VM by exec: BB10 closed the app as soon as the
 * menu's window was gone.)
 */
#include "mya_java.h"
#include "gles_video.h"
#include "gba10_ui.h"
#include "SDL.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "../logging.h"

extern char **environ;
extern void sound_exit(void);            /* gpSP */
extern void init_sound(int need_reset);
extern void quit(void);
static void quit_app(void) { quit(); }
#define SHARED   "/accounts/1000/shared/misc"
#define LOG_DIR  SHARED "/j2me"
#define LOG_PATH LOG_DIR "/log.txt"
#define CVM      "app/native/bin/cvm"
#define MIDP     "app/native/midp"
#define CONF_TPL MIDP "/configuration/com/sun/midp/configuration/configuration.cfg"
#define CONF_DIR "data/conf"
#define CONF_OUT CONF_DIR "/com/sun/midp/configuration/configuration.cfg"
#define RMS_ROOT "data/rms"
#define RUN_JAR  "data/game.jar"


static char err[160];
const char *mya_java_error(void) { return err; }

static const char *const kJars[] = {
	"mya-patch.jar",           /* our classes - must come first */
	"midpath.jar", "kxml2-2.3.0.jar", "microbackend.jar", "jlayerme-cldc.jar", "jorbis-cldc.jar",
	"escher-cldc.jar", "sdljava-cldc.jar", "avetanabt-cldc.jar", "jsr172-jaxp.jar",
	"jsr172-jaxrpc.jar", "jsr179-location.jar", "jsr184-m3g.jar", "jsr205-messaging.jar",
	"jsr226-svg-core.jar", "jsr226-svg-midp2.jar", "jsr239-opengles-core.jar",
	"jsr239-opengles-jgl.jar", "jsr239-opengles-nio.jar", "jgl-cldc.jar", "nokia.jar",
	"cldc1.1.jar", 0
};

static void mkdirs(const char *path)
{
	char buf[512];
	char *p;
	snprintf(buf, sizeof buf, "%s", path);
	for (p = buf + 1; *p; p++)
		if (*p == '/') { *p = 0; mkdir(buf, 0777); *p = '/'; }
	mkdir(buf, 0777);
}

/* relative paths below are relative to the sandbox root (HOME is <sandbox>/data) */
static int to_sandbox(void)
{
	const char *home = getenv("HOME");
	char root[512];
	if (!home) return -1;
	snprintf(root, sizeof root, "%s/..", home);
	return chdir(root);
}

static int copy_file(const char *from, const char *to)
{
	char buf[16384];
	FILE *in = fopen(from, "rb"), *out;
	size_t got;
	if (!in) return -1;
	out = fopen(to, "wb");
	if (!out) { fclose(in); return -1; }
	while ((got = fread(buf, 1, sizeof buf, in)) > 0)
		if (fwrite(buf, 1, got, out) != got) { fclose(in); fclose(out); return -1; }
	fclose(in);
	fclose(out);
	chmod(to, 0666);
	return 0;
}

/* the packaged configuration with our values: screen size, storage folder, backends */
static int write_config(int w, int h, const char *rms)
{
	static const char *const kSet[][2] = {
		{ "javax.microedition.lcdui.screenWidth", 0 },      /* filled below */
		{ "javax.microedition.lcdui.screenHeight", 0 },
		{ "com.sun.midp.rms.rootPath", 0 },
		{ "com.sun.midp.io.backend", "J2SE" },               /* java.io of CVM */
		{ "org.thenesis.midpath.sound.engine", "MYA" },      /* MyaPlayer: BB10 media renderer */
		{ "org.thenesis.midpath.sound.backend", "NULL" },
		{ "org.thenesis.microbackend.ui.backend", "SDL" },
		{ "org.thenesis.microbackend.ui.sdl.bitsPerPixel", "32" },
		{ 0, 0 }
	};
	char line[1024], wbuf[16], hbuf[16];
	FILE *in = fopen(CONF_TPL, "r"), *out;
	int i;
	if (!in) return -1;
	mkdirs(CONF_DIR "/com/sun/midp/configuration");
	out = fopen(CONF_OUT, "w");
	if (!out) { fclose(in); return -1; }
	snprintf(wbuf, sizeof wbuf, "%d", w);
	snprintf(hbuf, sizeof hbuf, "%d", h);
	while (fgets(line, sizeof line, in)) {
		int replaced = 0;
		for (i = 0; kSet[i][0]; i++) {
			size_t k = strlen(kSet[i][0]);
			if (strncmp(line, kSet[i][0], k) == 0 && line[k] == ':') {
				const char *v = i == 0 ? wbuf : i == 1 ? hbuf : i == 2 ? rms : kSet[i][1];
				fprintf(out, "%s:%s\n", kSet[i][0], v);
				replaced = 1;
				break;
			}
		}
		if (!replaced) fputs(line, out);
	}
	fclose(in);
	fclose(out);
	return 0;
}

/* screen size of a game: "<game>.size" next to the jar ("WIDTH HEIGHT"), else a "360x640" in
   the file name, else 240x320 */
static void game_size(const char *path, int *w, int *h)
{
	const char *base = strrchr(path, '/'), *p;
	char size_path[600];
	FILE *f;
	*w = 240; *h = 320;
	for (p = base ? base + 1 : path; *p; p++) {
		int a = 0, b = 0;
		if (*p < '0' || *p > '9' || (p > path && p[-1] >= '0' && p[-1] <= '9')) continue;
		if (sscanf(p, "%d%*[xX]%d", &a, &b) == 2 && a >= 96 && a <= 800 && b >= 96 && b <= 800) { *w = a; *h = b; break; }
	}
	snprintf(size_path, sizeof size_path, "%s", path);
	if (strlen(size_path) > 4) strcpy(size_path + strlen(size_path) - 4, ".size");
	if ((f = fopen(size_path, "r")) != NULL) {
		int a = 0, b = 0;
		if (fscanf(f, "%d %d", &a, &b) == 2 && a >= 96 && a <= 800 && b >= 96 && b <= 800) { *w = a; *h = b; }
		fclose(f);
	}
}

/* ------------------------------------------------------------------ keys
   Which BlackBerry key is which phone key: misc/j2me/keys.txt (written with the defaults when
   missing, so it can be edited), or "<game>.keys" next to the jar for one game.
   A line is "BlackBerry key = phone key":
     left:  a letter or digit, SPACE, ENTER, DEL
     right: 0 - 9, *, #, UP, DOWN, LEFT, RIGHT, OK, SOFT1, SOFT2, NONE
   M (menu) and H (guide) are taken. The Java side gets the phone key as the SDL key it already
   understands (digits, arrows, Return, F1 / F2, '*', '#'). */
#define KEYS_PATH LOG_DIR "/keys.txt"
static int keymap[SDLK_LAST];

static const char kDefaultKeys[] =
	"# MYA Java - bang phim: phim BlackBerry = phim dien thoai\n"
	"# Ben trai: chu cai / chu so, SPACE, ENTER, DEL\n"
	"# Ben phai: 0-9, *, #, UP, DOWN, LEFT, RIGHT, OK, SOFT1 (phim mem trai), SOFT2 (phim mem phai), NONE\n"
	"# M = ve menu, H = huong dan (khong doi duoc). Rieng mot game: dat file <ten game>.keys canh file .jar\n"
	/* the owner's layout (2026-12-12) */
	"W = 1\nE = 2\nR = 3\nS = 4\nD = 5\nF = 6\nX = 7\nC = 8\nV = 9\nZ = 0\nA = *\nG = #\n"
	"I = UP\nN = DOWN\nJ = LEFT\nL = RIGHT\n"
	"SPACE = OK\nENTER = OK\n"
	"Q = SOFT1\nP = SOFT2\nDEL = SOFT2\n";

static int bb_key(const char *s)
{
	if (!strcasecmp(s, "SPACE")) return SDLK_SPACE;
	if (!strcasecmp(s, "ENTER")) return SDLK_RETURN;
	if (!strcasecmp(s, "DEL") || !strcasecmp(s, "BACKSPACE")) return SDLK_BACKSPACE;
	if (s[0] && !s[1]) {
		int ch = (unsigned char)s[0];
		if (ch >= 'A' && ch <= 'Z') ch += 32;
		if (ch > 32 && ch < 127) return ch;      /* SDL key codes of printable keys are ASCII */
	}
	return 0;
}

static int phone_key(const char *s)
{
	if (s[0] >= '0' && s[0] <= '9' && !s[1]) return SDLK_0 + (s[0] - '0');
	if (!strcmp(s, "*")) return SDLK_ASTERISK;
	if (!strcmp(s, "#")) return SDLK_HASH;
	if (!strcasecmp(s, "UP")) return SDLK_UP;
	if (!strcasecmp(s, "DOWN")) return SDLK_DOWN;
	if (!strcasecmp(s, "LEFT")) return SDLK_LEFT;
	if (!strcasecmp(s, "RIGHT")) return SDLK_RIGHT;
	if (!strcasecmp(s, "OK") || !strcasecmp(s, "FIRE")) return SDLK_RETURN;
	if (!strcasecmp(s, "SOFT1")) return SDLK_F1;
	if (!strcasecmp(s, "SOFT2")) return SDLK_F2;
	if (!strcasecmp(s, "NONE")) return -1;
	return 0;
}

static void keys_parse(const char *text, FILE *lg, const char *what)
{
	char line[128];
	const char *p = text;
	while (*p) {
		char l[48], r[48];
		int n = 0, bk, pk;
		while (*p && *p != '\n' && n < (int)sizeof(line) - 1) line[n++] = *p++;
		line[n] = 0;
		while (*p && *p != '\n') p++;
		if (*p == '\n') p++;
		if (line[0] == '#' || sscanf(line, " %40[^= \t\r] = %40[^ \t\r\n]", l, r) != 2) continue;
		bk = bb_key(l); pk = phone_key(r);
		if (!bk || !pk || bk == SDLK_m || bk == SDLK_h) { if (lg) fprintf(lg, "[host] %s: line not understood: %s\n", what, line); continue; }
		keymap[bk] = pk < 0 ? 0 : pk;
	}
}

static void keys_file(const char *path, FILE *lg)
{
	static char buf[4096];
	FILE *f = fopen(path, "r");
	size_t n;
	if (!f) return;
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = 0;
	keys_parse(buf, lg, path);
	if (lg) fprintf(lg, "[host] keys from %s\n", path);
}

static void keys_load(const char *jar, FILE *lg)
{
	char own[600];
	struct stat st;
	memset(keymap, 0, sizeof keymap);
	keys_parse(kDefaultKeys, 0, "defaults");
	/* real arrow / digit / symbol keys always mean themselves */
	keymap[SDLK_UP] = SDLK_UP; keymap[SDLK_DOWN] = SDLK_DOWN; keymap[SDLK_LEFT] = SDLK_LEFT; keymap[SDLK_RIGHT] = SDLK_RIGHT;
	keymap[SDLK_ASTERISK] = SDLK_ASTERISK; keymap[SDLK_HASH] = SDLK_HASH;
	if (stat(KEYS_PATH, &st) != 0) {             /* first run: leave the table where it can be edited */
		FILE *f = fopen(KEYS_PATH, "w");
		if (f) { fputs(kDefaultKeys, f); fclose(f); }
	} else keys_file(KEYS_PATH, lg);
	snprintf(own, sizeof own, "%s", jar);
	if (strlen(own) > 4) { strcpy(own + strlen(own) - 4, ".keys"); keys_file(own, lg); }
}

static const char *cap_name(int k)
{
	static char one[8][4];
	static int slot;
	if (k == SDLK_SPACE) return "Space";
	if (k == SDLK_RETURN) return "Enter";
	if (k == SDLK_BACKSPACE) return "Del";
	slot = (slot + 1) & 7;
	one[slot][0] = (char)(k >= 'a' && k <= 'z' ? k - 32 : k); one[slot][1] = 0;
	return one[slot];
}

/* the BlackBerry key (first found, letters before others) that gives a phone key, 0 = none */
static int key_for(int phone)
{
	int k;
	for (k = 'a'; k <= 'z'; k++) if (keymap[k] == phone) return k;
	for (k = 33; k < 127; k++) if (keymap[k] == phone && (k < 'a' || k > 'z')) return k;
	if (keymap[SDLK_SPACE] == phone) return SDLK_SPACE;
	if (keymap[SDLK_RETURN] == phone) return SDLK_RETURN;
	if (keymap[SDLK_BACKSPACE] == phone) return SDLK_BACKSPACE;
	return 0;
}

/* the guide sheet's key rows ("caps|action"), from the table in use; 0 before the first game */
const char *const *mya_java_guide_keys(int *n)
{
	static char rows[8][64];
	static const char *out[8];
	static const int digits[] = { SDLK_1, SDLK_2, SDLK_3, SDLK_4, SDLK_5, SDLK_6, SDLK_7, SDLK_8, SDLK_9 };
	static const int dirs[] = { SDLK_UP, SDLK_LEFT, SDLK_DOWN, SDLK_RIGHT };
	int c = 0, i, len, any = 0, k;
	for (i = 0; i < SDLK_LAST; i++) if (keymap[i]) { any = 1; break; }
	if (!any) return 0;
#define ROW_BEGIN() (len = 0, rows[c][0] = 0)
#define ROW_CAP(key) do { k = key_for(key); if (k && len < 40) len += snprintf(rows[c] + len, sizeof(rows[c]) - len, "%s%s", len ? " " : "", cap_name(k)); } while (0)
#define ROW_END(text) do { if (len) { snprintf(rows[c] + len, sizeof(rows[c]) - len, "|%s", text); out[c] = rows[c]; c++; } } while (0)
	ROW_BEGIN(); for (i = 0; i < 9; i++) ROW_CAP(digits[i]); ROW_END("Phím số 1 - 9");
	ROW_BEGIN(); for (i = 0; i < 4; i++) ROW_CAP(dirs[i]); ROW_END("Lên · Trái · Xuống · Phải");
	ROW_BEGIN(); ROW_CAP(SDLK_RETURN); ROW_END("Chọn");
	ROW_BEGIN(); ROW_CAP(SDLK_F1); ROW_CAP(SDLK_F2); ROW_END("Phím mềm trái · phải");
	ROW_BEGIN(); ROW_CAP(SDLK_ASTERISK); ROW_CAP(SDLK_HASH); ROW_CAP(SDLK_0); ROW_END("Phím * · # · 0");
	snprintf(rows[c], sizeof(rows[c]), "M|Về menu"); out[c] = rows[c]; c++;
	*n = c;
	return out;
}

/* the guide sheet is open: freeze the game process (picture, logic and sound) */
static pid_t game_pid;
static void guide_hook(int open)
{
	if (game_pid > 0) kill(game_pid, open ? SIGSTOP : SIGCONT);
}

/* ------------------------------------------------------------------ the shared picture
   data/j2me_fb.bin, mapped by both sides: a 64-byte header, then two w*h ARGB buffers. The Java
   side draws into the buffer that is NOT current, then publishes it by adding 1 to seq. */
typedef struct {
	uint32_t magic;          /* 'MYAJ' */
	uint32_t w, h;
	volatile uint32_t seq;   /* frames published; the current buffer is seq & 1 */
	uint32_t pad[12];
} JavaFb;
#define FB_MAGIC 0x4D59414Au
#define FB_PATH  "data/j2me_fb.bin"

static void put32(unsigned char *p, int v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }

/* one input record for the Java side: four big-endian ints (DataInputStream.readInt) */
static void send_ev(int fd, int type, int a, int b, int c)
{
	unsigned char m[16];
	put32(m, type); put32(m + 4, a); put32(m + 8, b); put32(m + 12, c);
	if (fd >= 0 && write(fd, m, sizeof m) < 0) { /* the game is gone: the loop notices */ }
}
enum { EV_KEY_DOWN = 1, EV_KEY_UP, EV_PTR_DOWN, EV_PTR_UP, EV_PTR_MOVE, EV_QUIT };

int mya_java_run(MyaGame *g)
{
	static char cp[4096], bootcp[4200], libpath[700], rms[300];
	char cwd[512] = "", old_cwd[512] = "";
	const char *argv[16];
	int w, h, i, a = 0, logfd, fbfd, pfd[2] = { -1, -1 }, fd_map[3];
	int quit = 0, pressed = 0, child_gone = 0, redraw = 1;
	Uint32 last_draw = 0;
	size_t n, fb_size;
	JavaFb *fb;
	uint16_t *frame565;
	uint32_t seen = 0;
	pid_t pid;
	struct inheritance inh;
	time_t start = time(0);
	FILE *lg;

	err[0] = 0;
	if (!g) return -1;
	if (!getcwd(old_cwd, sizeof old_cwd)) old_cwd[0] = 0;
	if (to_sandbox() != 0 || !getcwd(cwd, sizeof cwd)) { snprintf(err, sizeof err, "Không tìm thấy thư mục ứng dụng"); return -1; }
#define FAIL(msg) do { snprintf(err, sizeof err, "%s", msg); if (old_cwd[0]) chdir(old_cwd); return -1; } while (0)
	if (access(CVM, F_OK) != 0) FAIL("Bản này chưa kèm máy ảo Java");

	game_size(g->path, &w, &h);
	/* each game keeps its own saves (record stores) */
	snprintf(rms, sizeof rms, RMS_ROOT "/%.150s/", g->key);
	for (i = (int)strlen(RMS_ROOT) + 1; rms[i + 1]; i++)
		if (rms[i] == '/' || rms[i] == ' ' || (unsigned char)rms[i] >= 0x80) rms[i] = '_';
	mkdirs(rms);
	if (write_config(w, h, rms) != 0) FAIL("Không ghi được cấu hình Java");
	/* MIDPath opens the jar read-write: run a private copy from the writable data folder */
	if (copy_file(g->path, RUN_JAR) != 0) FAIL("Không đọc được file game");

	/* the shared picture */
	fb_size = sizeof(JavaFb) + (size_t)w * h * 4 * 2;
	fbfd = open(FB_PATH, O_RDWR | O_CREAT | O_TRUNC, 0666);
	if (fbfd < 0 || ftruncate(fbfd, (off_t)fb_size) != 0) { if (fbfd >= 0) close(fbfd); FAIL("Không tạo được vùng hình chung"); }
	fb = (JavaFb *)mmap(0, fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
	close(fbfd);
	if (fb == MAP_FAILED) FAIL("Không tạo được vùng hình chung");
	memset(fb, 0, sizeof(JavaFb));
	fb->magic = FB_MAGIC; fb->w = (uint32_t)w; fb->h = (uint32_t)h;
	frame565 = (uint16_t *)calloc((size_t)w * h, 2);

	mkdirs(LOG_DIR);
	logfd = open(LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0666);
	lg = logfd >= 0 ? fdopen(dup(logfd), "w") : 0;
	if (lg) {
		setvbuf(lg, NULL, _IONBF, 0);
		fprintf(lg, "=== MYA Java ===\ntime: %sgame: %s\nscreen: %dx%d\ncwd: %s\n", ctime(&start), g->path, w, h, cwd);
	}
	keys_load(g->path, lg);

	n = snprintf(cp, sizeof cp, "%s", CONF_DIR);
	for (i = 0; kJars[i]; i++) n += snprintf(cp + n, sizeof cp - n, ":%s/dist/%s", MIDP, kJars[i]);
	snprintf(cp + n, sizeof cp - n, ":%s/configuration:%s", MIDP, RUN_JAR);
	snprintf(bootcp, sizeof bootcp, "-Xbootclasspath/p:%s", cp);
	snprintf(libpath, sizeof libpath, "-Dsun.boot.library.path=%s/%s/lib", cwd, MIDP);
	argv[a++] = "cvm"; argv[a++] = "-Xms8m"; argv[a++] = "-Xmx48m";
	argv[a++] = libpath; argv[a++] = bootcp;
	argv[a++] = "-Dmya.pipe=1";                       /* picture to FB_PATH, input from stdin */
	if (access(LOG_DIR "/keylog", F_OK) == 0) argv[a++] = "-Dmya.keylog=1";
	argv[a++] = "org.thenesis.midpath.main.MIDletLauncherSE"; argv[a++] = "-jar"; argv[a++] = RUN_JAR;
	argv[a] = 0;

	/* The game is a CHILD process: this program keeps the window (BB10 closes an app whose
	   window goes away - 0.3.1 was closed right after the exec), shows the game's picture and
	   sends it the keys. stdin = our pipe, stdout / stderr = the log. */
	if (pipe(pfd) != 0 || frame565 == 0) {
		if (lg) fclose(lg);
		if (logfd >= 0) close(logfd);
		munmap(fb, fb_size); free(frame565);
		FAIL("Không tạo được kênh điều khiển");
	}
	sound_exit();          /* the game opens the audio device itself */
	fd_map[0] = pfd[0]; fd_map[1] = logfd >= 0 ? logfd : 1; fd_map[2] = fd_map[1];
	memset(&inh, 0, sizeof inh);
	if (lg) fprintf(lg, "[host] starting %s as a child process\n--- cvm output ---\n", CVM);
	pid = spawn(CVM, 3, fd_map, &inh, (char *const *)argv, environ);
	if (pid < 0 && lg) fprintf(lg, "[host] spawn failed: %s (errno %d)\n", strerror(errno), errno);
	close(pfd[0]);
	if (logfd >= 0) close(logfd);
	if (old_cwd[0]) chdir(old_cwd);
	if (pid < 0) {
		close(pfd[1]);
		if (lg) fclose(lg);
		munmap(fb, fb_size); free(frame565);
		init_sound(0);
		snprintf(err, sizeof err, "Không khởi động được máy ảo Java");
		return -1;
	}
	signal(SIGPIPE, SIG_IGN);
	game_pid = pid;
	gba10_guide_hook = guide_hook;
	SLOG("[java] %s (%dx%d) pid %d", g->path, w, h, (int)pid);

	gba10_panel_set_game(g->path);
	gba10_panel_game_size(w, h);

	while (!quit) {
		SDL_Event e;
		int st;
		while (SDL_PollEvent(&e)) {
			redraw = 1;
			if (e.type == SDL_QUIT) { quit = 2; break; }
			if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP || (e.type == SDL_MOUSEMOTION && pressed)) {
				int sx = e.type == SDL_MOUSEMOTION ? e.motion.x : e.button.x;
				int sy = e.type == SDL_MOUSEMOTION ? e.motion.y : e.button.y;
				int r[4], gx, gy;
				if (e.type == SDL_MOUSEBUTTONDOWN) {   /* frame buttons first: Hướng dẫn, Home */
					int tap = gba10_panel_tap(sx, sy);
					if (tap == SDLK_0) { quit = 1; break; }
					if (tap) continue;                 /* the guide was open; save / load do not apply */
				}
				video_game_rect(w, h, r);
				if (r[2] <= 0 || r[3] <= 0) continue;
				gx = (sx - r[0]) * w / r[2]; gy = (sy - r[1]) * h / r[3];
				if (e.type == SDL_MOUSEBUTTONDOWN) {
					if (gx < 0 || gy < 0 || gx >= w || gy >= h) continue;
					pressed = 1;
					send_ev(pfd[1], EV_PTR_DOWN, gx, gy, 0);
				} else {
					if (!pressed) continue;
					if (gx < 0) gx = 0; if (gy < 0) gy = 0; if (gx >= w) gx = w - 1; if (gy >= h) gy = h - 1;
					if (e.type == SDL_MOUSEBUTTONUP) { pressed = 0; send_ev(pfd[1], EV_PTR_UP, gx, gy, 0); }
					else send_ev(pfd[1], EV_PTR_MOVE, gx, gy, 0);
				}
				continue;
			}
			if (e.type == SDL_KEYDOWN) {
				SDLKey k = e.key.keysym.sym;
				if (k == SDLK_m || k == SDLK_ESCAPE) { quit = 1; break; }   /* back to the menu */
				if (k == SDLK_h) { if (gba10_guide() == SDLK_0) { quit = 1; break; } continue; }
				if ((int)k >= 0 && (int)k < SDLK_LAST && keymap[k]) send_ev(pfd[1], EV_KEY_DOWN, keymap[k], 0, 0);
			} else if (e.type == SDL_KEYUP) {
				SDLKey k = e.key.keysym.sym;
				if (k != SDLK_m && k != SDLK_h && k != SDLK_ESCAPE && (int)k >= 0 && (int)k < SDLK_LAST && keymap[k]) send_ev(pfd[1], EV_KEY_UP, keymap[k], 0, 0);
			}
		}
		if (quit) break;
		if (waitpid(pid, &st, WNOHANG) == pid) {       /* the game ended by itself (or died) */
			if (lg) fprintf(lg, "[host] the game process ended (status 0x%x)\n", st);
			child_gone = 1;
			break;
		}

		{   /* newest finished picture -> RGB565 for the game texture */
			uint32_t s = fb->seq;
			if (s != seen && s > 0) {
				const uint32_t *src = (const uint32_t *)((const unsigned char *)fb + sizeof(JavaFb)) + (size_t)(s & 1) * w * h;
				int cnt = w * h, j;
				for (j = 0; j < cnt; j++) {
					uint32_t p = src[j];
					frame565[j] = (uint16_t)(((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x001F));
				}
				seen = s;
				redraw = 1;
			} else SDL_Delay(4);
		}
		if (!redraw && SDL_GetTicks() - last_draw < 500) continue;
		redraw = 0; last_draw = SDL_GetTicks();
		video_begin_frame();
		gba10_frame_under();                         /* the in-game frame, under the picture */
		if (seen) video_draw_core(frame565, w, h, w);
		gba10_panel_draw();
		SDL_GL_SwapBuffers();
	}

	/* end the game: ask, wait a little, then make sure */
	if (!child_gone) {
		int st, t;
		send_ev(pfd[1], EV_QUIT, 0, 0, 0);
		close(pfd[1]); pfd[1] = -1;
		for (t = 0; t < 40 && waitpid(pid, &st, WNOHANG) != pid; t++) SDL_Delay(25);
		if (t == 40) { kill(pid, SIGKILL); waitpid(pid, &st, 0); if (lg) fprintf(lg, "[host] game process killed\n"); }
	}
	game_pid = 0;
	gba10_guide_hook = 0;
	if (pfd[1] >= 0) close(pfd[1]);
	if (lg) { fprintf(lg, "[host] back to the menu after %ld s, %u pictures\n", (long)(time(0) - start), (unsigned)seen); fclose(lg); }
	if (seen) mya_lib_save_thumb(g, frame565, w, h, w);
	mya_lib_session(g, (long)(time(0) - start), 0);
	munmap(fb, fb_size);
	free(frame565);
	init_sound(0);         /* the audio device back to gpSP */
	SLOG("[java] back to the menu (%s)", quit == 2 ? "quit" : child_gone ? "game ended" : "menu");
	if (quit == 2) quit_app();
	return 0;
}

void mya_java_returned(void) { }
