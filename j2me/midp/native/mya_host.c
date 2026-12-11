/*
 * MYA Games: leaving a Java game.
 *
 * The Java VM is the app process (MYA Games exec'ed it, see src/bb10/mya_java.c). To go back to
 * the menu this process execs MYA Games again; closing the app just exits. Either way the end
 * time is added to data/j2me_session.txt so MYA Games can count the play time.
 * Linked into libsdljava.so; called from mya.Host.
 */
#include <jni.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <SDL.h>

void mya_sound_shutdown(void);

JNIEXPORT void JNICALL
Java_mya_Host_nleave(JNIEnv *env, jclass cls, jstring jhost)
{
    static char host[300];
    const char *h = jhost ? (*env)->GetStringUTFChars(env, jhost, NULL) : NULL;
    FILE *f = fopen("data/j2me_session.txt", "a");
    if (f) {
        fprintf(f, "%ld\n", (long) time(NULL));
        fclose(f);
    }
    if (h) snprintf(host, sizeof(host), "%s", h);
    mya_sound_shutdown();          /* or the music would play on after the exec */
    printf("[mya] leaving the game%s\n", h ? ", back to the menu" : "");
    fflush(stdout);
    if (h) {
        sigset_t none;
        int me = pthread_self(), t;
        /* no SDL_Quit(): it hung in the other direction (0.3.0). Close-on-exec on every
           descriptor makes the system drop our window when the menu program takes over. */
        for (t = 3; t < 1024; t++) fcntl(t, F_SETFD, FD_CLOEXEC);
        sigemptyset(&none);        /* the VM blocks signals; the menu must not inherit that */
        sigprocmask(SIG_SETMASK, &none, NULL);
        execl(host, "gpsp", (char *) NULL);
        /* QNX may refuse exec while other threads exist: end them and try again */
        printf("[mya] exec %s failed: %s (errno %d); ending the other threads and retrying\n", host, strerror(errno), errno);
        fflush(stdout);
        for (t = 1; t < 1024; t++)
            if (t != me) ThreadDestroy(t, -1, 0);
        execl(host, "gpsp", (char *) NULL);
        printf("[mya] exec failed again: %s (errno %d)\n", strerror(errno), errno);
        fflush(stdout);
    }
    _exit(0);
}
