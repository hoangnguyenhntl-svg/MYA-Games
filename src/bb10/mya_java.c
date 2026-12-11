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
	int quit = 0, pressed = 0, child_gone = 0;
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
	SLOG("[java] %s (%dx%d) pid %d", g->path, w, h, (int)pid);

	gba10_panel_set_game(g->path);
	gba10_panel_game_size(w, h);

	while (!quit) {
		SDL_Event e;
		int st;
		while (SDL_PollEvent(&e)) {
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
				send_ev(pfd[1], EV_KEY_DOWN, (int)k, 0, 0);
			} else if (e.type == SDL_KEYUP) {
				SDLKey k = e.key.keysym.sym;
				if (k != SDLK_m && k != SDLK_h && k != SDLK_ESCAPE) send_ev(pfd[1], EV_KEY_UP, (int)k, 0, 0);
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
			} else SDL_Delay(5);
		}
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
