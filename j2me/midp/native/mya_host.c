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
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <SDL.h>

void mya_sound_shutdown(void);

JNIEXPORT void JNICALL
Java_mya_Host_nleave(JNIEnv *env, jclass cls, jstring jhost)
{
    const char *host = jhost ? (*env)->GetStringUTFChars(env, jhost, NULL) : NULL;
    FILE *f = fopen("data/j2me_session.txt", "a");
    if (f) {
        fprintf(f, "%ld\n", (long) time(NULL));
        fclose(f);
    }
    mya_sound_shutdown();          /* or the music would play on after the exec */
    printf("[mya] leaving the game%s\n", host ? ", back to the menu" : "");
    fflush(stdout);
    if (host) {
        sigset_t none;
        SDL_Quit();                /* closes our window; MYA Games opens its own */
        sigemptyset(&none);        /* the VM blocks signals; the menu must not inherit that */
        sigprocmask(SIG_SETMASK, &none, NULL);
        execl(host, "gpsp", (char *) NULL);
        printf("[mya] execl(%s) failed: %s\n", host, strerror(errno));
        fflush(stdout);
    }
    _exit(0);
}
