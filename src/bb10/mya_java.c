/* MYA Games: Java (J2ME) games - see mya_java.h
 *
 * A Java game runs on phoneME CVM (app/native/bin/cvm) + MIDPath (app/native/midp), built by
 * j2me/build_cvm.sh and j2me/build_midp.sh. On BB10 the window must belong to the process the
 * navigator started, so MYA Games REPLACES itself with cvm (execl). When the player leaves the
 * game (key M), the Java side execs this program again (j2me/midp/native/mya_host.c) and the
 * menu comes back. The session is noted in data/j2me_session.txt so the play time is counted.
 */
#include "mya_java.h"
#include "SDL.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/neutrino.h>
#include "../logging.h"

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
#define SESSION  "data/j2me_session.txt"

extern void update_backup_force(void);   /* gpSP */
extern void sound_exit(void);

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

int mya_java_run(MyaGame *g)
{
	static char cp[4096], bootcp[4200], libpath[700], rms[300], title[300];
	char cwd[512] = "";
	int w, h, i, fd;
	size_t n;
	FILE *f;
	time_t now = time(0);

	err[0] = 0;
	if (!g) return -1;
	if (to_sandbox() != 0 || !getcwd(cwd, sizeof cwd)) { snprintf(err, sizeof err, "Không tìm thấy thư mục ứng dụng"); return -1; }
	if (access(CVM, F_OK) != 0) { snprintf(err, sizeof err, "Bản này chưa kèm máy ảo Java"); return -1; }

	game_size(g->path, &w, &h);
	/* each game keeps its own saves (record stores) */
	snprintf(rms, sizeof rms, RMS_ROOT "/%.150s/", g->key);
	for (i = (int)strlen(RMS_ROOT) + 1; rms[i + 1]; i++)
		if (rms[i] == '/' || rms[i] == ' ' || (unsigned char)rms[i] >= 0x80) rms[i] = '_';
	mkdirs(rms);
	if (write_config(w, h, rms) != 0) { snprintf(err, sizeof err, "Không ghi được cấu hình Java"); return -1; }
	/* MIDPath opens the jar read-write: run a private copy from the writable data folder */
	if (copy_file(g->path, RUN_JAR) != 0) { snprintf(err, sizeof err, "Không đọc được file game"); return -1; }

	/* the session: start time + game; the Java side adds the end time when the player leaves */
	if ((f = fopen(SESSION, "w")) != NULL) {
		fprintf(f, "%ld\n%s\n", (long)now, g->path);
		fclose(f);
	}

	n = snprintf(cp, sizeof cp, "%s", CONF_DIR);
	for (i = 0; kJars[i]; i++) n += snprintf(cp + n, sizeof cp - n, ":%s/dist/%s", MIDP, kJars[i]);
	snprintf(cp + n, sizeof cp - n, ":%s/configuration:%s", MIDP, RUN_JAR);
	snprintf(bootcp, sizeof bootcp, "-Xbootclasspath/p:%s", cp);
	snprintf(libpath, sizeof libpath, "-Dsun.boot.library.path=%s/%s/lib", cwd, MIDP);
	snprintf(title, sizeof title, "-Dmya.title=%.200s", g->name);

	SLOG("[java] starting %s (%dx%d)", g->path, w, h);
	/* from here on everything is logged to misc/j2me/log.txt, step by step */
	mkdirs(LOG_DIR);
	fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0666);
	if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); close(fd); }
	setvbuf(stdout, NULL, _IONBF, 0);
	printf("=== MYA Games: Java ===\ntime: %sgame: %s\nscreen: %dx%d\ncwd: %s\n", ctime(&now), g->path, w, h, cwd);

	/* leave cleanly: battery saves, audio device, window - the Java VM opens its own */
	printf("[host] saving\n");
	update_backup_force();
	SDL_PauseAudio(1);
	/* 0.3.0 hung in SDL_Quit() here (its log ended at "closing the window"). Do not tear the
	   window down ourselves: mark every descriptor close-on-exec, so the system drops the old
	   screen context, window and audio device at the moment the Java VM replaces this program. */
	{
		int d;
		for (d = 3; d < 1024; d++) fcntl(d, F_SETFD, FD_CLOEXEC);
	}

	{
		const char *argv[16];
		int a = 0;
		argv[a++] = "cvm"; argv[a++] = "-Xms8m"; argv[a++] = "-Xmx48m";
		argv[a++] = libpath; argv[a++] = bootcp; argv[a++] = title;
		argv[a++] = "-Dmya.host=app/native/gpsp";
		if (access(LOG_DIR "/keylog", F_OK) == 0) argv[a++] = "-Dmya.keylog=1";
		argv[a++] = "org.thenesis.midpath.main.MIDletLauncherSE"; argv[a++] = "-jar"; argv[a++] = RUN_JAR;
		argv[a] = 0;
		printf("[host] exec %s\n--- cvm output ---\n", CVM);
		execv(CVM, (char *const *)argv);
		/* QNX may refuse exec while other threads exist: end them and try again */
		printf("[host] exec failed: %s (errno %d); ending the other threads and retrying\n", strerror(errno), errno);
		{
			int me = pthread_self(), t;
			for (t = 1; t < 512; t++) if (t != me) ThreadDestroy(t, -1, 0);
		}
		execv(CVM, (char *const *)argv);
		printf("[host] exec failed again: %s (errno %d)\n", strerror(errno), errno);
	}
	/* the window is already gone, so start MYA Games over */
	execl("app/native/gpsp", "gpsp", (char *)NULL);
	exit(1);
	return -1;
}

void mya_java_returned(void)
{
	char path[512] = "", here[512] = "";
	long start = 0, end = 0;
	FILE *f;
	const char *home = getenv("HOME");
	if (!home) return;
	snprintf(here, sizeof here, "%s/j2me_session.txt", home);
	f = fopen(here, "r");
	if (!f) return;
	if (fscanf(f, "%ld\n", &start) == 1 && fgets(path, sizeof path, f)) {
		size_t l = strlen(path);
		while (l && (path[l - 1] == '\n' || path[l - 1] == '\r')) path[--l] = 0;
		if (fscanf(f, "%ld", &end) != 1) end = 0;
	}
	fclose(f);
	unlink(here);
	if (start > 0 && path[0]) {
		MyaGame *g = mya_lib_find(path);
		long secs = end > start ? end - start : 0;     /* no end time: the game died, count nothing */
		if (secs > 24 * 3600) secs = 0;
		if (g) mya_lib_session(g, secs, 0);
		SLOG("[java] back from %s after %ld s", path, secs);
	}
}
