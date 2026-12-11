/*
 * MYA Java: the game side of the link to the menu program (src/bb10/mya_java.c).
 *
 * In "pipe" mode the Java VM is a child process without a window. Its picture goes into a
 * memory-mapped file shared with the menu program, which shows it inside the in-game frame:
 *   data/j2me_fb.bin = 64-byte header { 'MYAJ', w, h, seq, ... } + two w*h ARGB buffers.
 * We draw into the buffer that is not current and publish it by adding 1 to seq.
 * Linked into libsdljava.so; called from mya.Host.
 */
#include <jni.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>

void mya_sound_shutdown(void);

typedef struct {
    uint32_t magic;
    uint32_t w, h;
    volatile uint32_t seq;
    uint32_t pad[12];
} JavaFb;
#define FB_MAGIC 0x4D59414Au
#define FB_PATH  "data/j2me_fb.bin"

static JavaFb *fb;
static int fb_tried;

/* 0 = shown, -1 = no shared picture (wrong size, file missing) */
JNIEXPORT jint JNICALL
Java_mya_Host_npresent(JNIEnv *env, jclass cls, jintArray jpx, jint w, jint h)
{
    if (!fb && !fb_tried) {
        struct stat st;
        int fd = open(FB_PATH, O_RDWR);
        fb_tried = 1;
        if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size >= (off_t) sizeof(JavaFb)) {
            void *m = mmap(0, (size_t) st.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (m != MAP_FAILED) {
                JavaFb *f = (JavaFb *) m;
                if (f->magic == FB_MAGIC && (uint64_t) sizeof(JavaFb) + (uint64_t) f->w * f->h * 8 <= (uint64_t) st.st_size)
                    fb = f;
                else
                    munmap(m, (size_t) st.st_size);
            }
        }
        if (fd >= 0) close(fd);
        printf(fb ? "[mya] shared picture %ux%u mapped\n" : "[mya] shared picture %s not usable\n", fb ? fb->w : 0, fb ? fb->h : 0);
        fflush(stdout);
    }
    if (!fb || !jpx || w != (jint) fb->w || h != (jint) fb->h || (*env)->GetArrayLength(env, jpx) < w * h)
        return -1;
    {
        uint32_t next = fb->seq + 1;
        uint32_t *dst = (uint32_t *) ((unsigned char *) fb + sizeof(JavaFb)) + (size_t) (next & 1) * w * h;
        (*env)->GetIntArrayRegion(env, jpx, 0, w * h, (jint *) dst);
        fb->seq = next;
    }
    return 0;
}

/* ends the game process (the menu program asked, or its pipe closed) */
JNIEXPORT void JNICALL
Java_mya_Host_nleave(JNIEnv *env, jclass cls)
{
    mya_sound_shutdown();
    printf("[mya] leaving the game\n");
    fflush(stdout);
    _exit(0);
}
