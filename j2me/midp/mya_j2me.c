/*
 * MYA J2ME (step 2a): starts a MIDP game on BB10.
 *
 *   phoneME CVM (app/native/bin/cvm) + MIDPath (app/native/midp/dist/*.jar, GPL MIDP 2.0)
 *   + its SDL backend through libsdljava.so (app/native/midp/lib).
 *
 * The game is the first .jar in /accounts/1000/shared/misc/roms/j2me (alphabetical); with none
 * there, the built-in key / picture test (app/native/midp/keytest.jar) runs.
 *
 * This program REPLACES itself with cvm (execv): on BB10 the window must belong to the process
 * the navigator started, a child process would stay invisible.
 *
 * Everything cvm and the game print goes to /accounts/1000/shared/misc/j2me/log.txt.
 * Screen size: 240x320 unless misc/roms/j2me/<game>.size holds "WIDTH HEIGHT" (e.g. "176 220").
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SHARED   "/accounts/1000/shared/misc"
#define ROM_DIR  SHARED "/roms/j2me"
#define LOG_DIR  SHARED "/j2me"
#define LOG_PATH LOG_DIR "/log.txt"
#define CVM      "app/native/bin/cvm"
#define MIDP     "app/native/midp"
#define CONF_TPL MIDP "/configuration/com/sun/midp/configuration/configuration.cfg"
#define CONF_DIR "data/conf"
#define CONF_OUT CONF_DIR "/com/sun/midp/configuration/configuration.cfg"
#define RMS_DIR  "data/rms"

static const char *const kJars[] = {
    "mya-patch.jar",           /* our SDLBackend (keys, BB10 event thread) - must come first */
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

static int ends_with(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && strcasecmp(s + a - b, suffix) == 0;
}

/* first .jar of ROM_DIR in alphabetical order -> out; 0 when there is none */
static int find_game(char *out, size_t n)
{
    DIR *d = opendir(ROM_DIR);
    struct dirent *e;
    char best[256] = "";
    if (!d) return 0;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' || !ends_with(e->d_name, ".jar")) continue;
        if (!best[0] || strcasecmp(e->d_name, best) < 0) snprintf(best, sizeof best, "%s", e->d_name);
    }
    closedir(d);
    if (!best[0]) return 0;
    snprintf(out, n, "%s/%s", ROM_DIR, best);
    return 1;
}

#define RUN_JAR "data/game.jar"

static int copy_file(const char *from, const char *to)
{
    char buf[16384];
    FILE *in = fopen(from, "rb"), *out;
    size_t got;
    long total = 0;
    if (!in) { printf("copy: %s: %s\n", from, strerror(errno)); return -1; }
    out = fopen(to, "wb");
    if (!out) { printf("copy: %s: %s\n", to, strerror(errno)); fclose(in); return -1; }
    while ((got = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, got, out) != got) { printf("copy: write %s: %s\n", to, strerror(errno)); fclose(in); fclose(out); return -1; }
        total += (long)got;
    }
    fclose(in);
    fclose(out);
    chmod(to, 0666);
    printf("copied %ld bytes -> %s\n", total, to);
    return 0;
}

/* copy the packaged configuration with our values: screen size, storage folder, backends */
static int write_config(int w, int h)
{
    static const char *const kSet[][2] = {
        { "javax.microedition.lcdui.screenWidth", 0 },      /* filled below */
        { "javax.microedition.lcdui.screenHeight", 0 },
        { "com.sun.midp.io.backend", "J2SE" },               /* java.io of CVM: no native file library */
        { "com.sun.midp.rms.rootPath", RMS_DIR "/" },
        { "org.thenesis.midpath.sound.engine", "MYA" },      /* MyaPlayer: BB10 media renderer */
        { "org.thenesis.midpath.sound.backend", "NULL" },
        { "org.thenesis.microbackend.ui.backend", "SDL" },
        { "org.thenesis.microbackend.ui.sdl.bitsPerPixel", "32" },
        { 0, 0 }
    };
    char line[1024], wbuf[16], hbuf[16];
    FILE *in = fopen(CONF_TPL, "r"), *out;
    int i;
    if (!in) { printf("config template %s: %s\n", CONF_TPL, strerror(errno)); return -1; }
    mkdirs(CONF_DIR "/com/sun/midp/configuration");
    out = fopen(CONF_OUT, "w");
    if (!out) { printf("config %s: %s\n", CONF_OUT, strerror(errno)); fclose(in); return -1; }
    snprintf(wbuf, sizeof wbuf, "%d", w);
    snprintf(hbuf, sizeof hbuf, "%d", h);
    while (fgets(line, sizeof line, in)) {
        int replaced = 0;
        for (i = 0; kSet[i][0]; i++) {
            size_t k = strlen(kSet[i][0]);
            if (strncmp(line, kSet[i][0], k) == 0 && line[k] == ':') {
                const char *v = i == 0 ? wbuf : i == 1 ? hbuf : kSet[i][1];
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

int main(int argc, char **argv)
{
    static char game[512], cp[4096], bootcp[4200], libpath[256], size_path[600];
    char cwd[512] = "";
    time_t now = time(NULL);
    int fd, i, w = 240, h = 320, builtin = 0;
    size_t n = 0;
    FILE *f;
    (void)argc; (void)argv;

    mkdirs(LOG_DIR);
    mkdirs(ROM_DIR);
    fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) fd = open("logs/mya_j2me.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); close(fd); }
    setvbuf(stdout, NULL, _IONBF, 0);

    getcwd(cwd, sizeof cwd);
    printf("=== MYA J2ME (step 2a: MIDPath + SDL) ===\n");
    printf("time: %s", ctime(&now));
    printf("cwd:  %s\n", cwd);

    if (!find_game(game, sizeof game)) {
        snprintf(game, sizeof game, "%s/keytest.jar", MIDP);
        builtin = 1;
    }
    printf("game: %s%s\n", game, builtin ? "  (no .jar in " ROM_DIR " - built-in test)" : "");

    /* screen size: "..._360x640.jar" style file names carry it (0.2.2: such a game on 240x320
       drew itself turned sideways) */
    {
        const char *base = strrchr(game, '/'), *p;
        for (p = base ? base + 1 : game; *p; p++) {
            int a = 0, b = 0, n1 = 0;
            if (*p < '0' || *p > '9' || (p > game && p[-1] >= '0' && p[-1] <= '9')) continue;
            if (sscanf(p, "%d%*[xX]%d%n", &a, &b, &n1) == 2 && a >= 96 && a <= 800 && b >= 96 && b <= 800) {
                w = a; h = b;
                break;
            }
        }
    }
    /* optional "<game>.size" next to the jar: "WIDTH HEIGHT" (wins over the name) */
    snprintf(size_path, sizeof size_path, "%s", game);
    if (ends_with(size_path, ".jar")) strcpy(size_path + strlen(size_path) - 4, ".size");
    if ((f = fopen(size_path, "r")) != NULL) {
        int a = 0, b = 0;
        if (fscanf(f, "%d %d", &a, &b) == 2 && a >= 96 && a <= 800 && b >= 96 && b <= 800) { w = a; h = b; }
        fclose(f);
    }
    printf("screen: %dx%d\n", w, h);

    mkdirs(RMS_DIR);
    if (write_config(w, h) != 0) return 1;

    /* MIDPath opens the jar read-write (RandomAccessFile) and app/native is read-only (0.2.0:
       "Permission denied"): run a private copy from the writable data folder */
    if (copy_file(game, RUN_JAR) != 0) return 1;
    snprintf(game, sizeof game, "%s", RUN_JAR);

    /* boot class path: our config folder, the jars, the packaged config (l10n, properties), the game */
    n = snprintf(cp, sizeof cp, "%s", CONF_DIR);
    for (i = 0; kJars[i]; i++) n += snprintf(cp + n, sizeof cp - n, ":%s/dist/%s", MIDP, kJars[i]);
    n += snprintf(cp + n, sizeof cp - n, ":%s/configuration:%s", MIDP, game);
    snprintf(bootcp, sizeof bootcp, "-Xbootclasspath/p:%s", cp);
    snprintf(libpath, sizeof libpath, "-Dsun.boot.library.path=%s/%s/lib", cwd, MIDP);

    printf("--- cvm output ---\n");
    /* misc/j2me/keylog (any file of that name) turns the per-key log lines on */
    if (access(LOG_DIR "/keylog", F_OK) == 0)
        execl(CVM, "cvm", "-Xms8m", "-Xmx48m", libpath, bootcp, "-Dmya.keylog=1",
              "org.thenesis.midpath.main.MIDletLauncherSE", "-jar", game, (char *)NULL);
    else
        execl(CVM, "cvm", "-Xms8m", "-Xmx48m", libpath, bootcp,
              "org.thenesis.midpath.main.MIDletLauncherSE", "-jar", game, (char *)NULL);
    printf("execl(%s) failed: %s\n", CVM, strerror(errno));
    return 127;
}
