/*
 * MYA Games: MMAPI sound through the BB10 media renderer (mm-renderer).
 *
 * A J2ME game hands us a whole media file (MIDI, WAV, MP3, AMR ...) as bytes. We save it under
 * data/snd/ and let the system renderer play it: one renderer context per Player. No synthesiser
 * or instrument set has to ship with the app.
 * Linked into libsdljava.so; called from org.thenesis.midpath.mmedia.MyaPlayer.
 */
#include <jni.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/strm.h>
#include <mm/renderer.h>
#include <mm/renderer/events.h>

#define MAX_SND 24

typedef struct {
    int used;
    mmr_context_t *ctx;
    int out;            /* audio output id */
    int state;          /* 0 not playing, 1 playing, 2 paused */
    int ended;          /* reached the end (or failed) since the last poll */
    int pos_ms;
    char path[300];
} snd_t;

static snd_t snd[MAX_SND];
static mmr_connection_t *conn;
static int serial;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static void say(const char *what, snd_t *s) {
    const mmr_error_info_t *e = (s && s->ctx) ? mmr_error_info(s->ctx) : NULL;
    if (e)
        printf("[mya] sound: %s failed, mmr error %d (%s), errno %d\n", what, (int) e->error_code, e->extra_text, errno);
    else
        printf("[mya] sound: %s failed, errno %d\n", what, errno);
    fflush(stdout);
}

static snd_t *get(jint h) {
    return (h >= 0 && h < MAX_SND && snd[h].used) ? &snd[h] : NULL;
}

/* read every pending renderer event of this context */
static void drain(snd_t *s) {
    int i;
    for (i = 0; i < 64; i++) {
        const mmr_event_t *ev = mmr_event_get(s->ctx);
        if (!ev || ev->type == MMR_EVENT_NONE)
            break;
        if (ev->type == MMR_EVENT_STATUS && ev->pos_str)
            s->pos_ms = atoi(ev->pos_str);
        if (ev->type == MMR_EVENT_ERROR) {
            /* the end of the file also arrives as an "error" event */
            if (s->state != 0) {
                int code = (int) ev->details.error.info.error_code;
                if (code != MMR_ERROR_NONE)
                    printf("[mya] sound: playback stopped, mmr error %d (%s)\n", code, ev->details.error.info.extra_text);
                s->ended = 1;
                s->state = 0;
            }
        } else if (ev->type == MMR_EVENT_STATE && ev->state == MMR_STATE_STOPPED
                   && ev->details.state.oldstate == MMR_STATE_PLAYING && s->state != 0) {
            s->ended = 1;
            s->state = 0;
        }
    }
}

static void release(snd_t *s) {
    if (s->ctx) {
        mmr_stop(s->ctx);
        mmr_input_detach(s->ctx);
        mmr_context_destroy(s->ctx);
    }
    if (s->path[0])
        unlink(s->path);
    memset(s, 0, sizeof(*s));
}

/* returns a handle >= 0, or -1 */
JNIEXPORT jint JNICALL
Java_org_thenesis_midpath_mmedia_MyaPlayer_nopen(JNIEnv *env, jclass cls, jbyteArray jdata, jint len, jstring jext)
{
    int h = -1, i;
    if (!jdata || len <= 0 || len > (*env)->GetArrayLength(env, jdata))
        return -1;
    pthread_mutex_lock(&lock);
    if (!conn) {
        conn = mmr_connect(NULL);
        if (!conn) {
            say("mmr_connect", NULL);
            pthread_mutex_unlock(&lock);
            return -1;
        }
        mkdir("data/snd", 0777);
    }
    for (i = 0; i < MAX_SND; i++)
        if (!snd[i].used) { h = i; break; }
    if (h < 0) {
        printf("[mya] sound: more than %d players open\n", MAX_SND);
        pthread_mutex_unlock(&lock);
        return -1;
    }
    snd_t *s = &snd[h];
    memset(s, 0, sizeof(*s));

    char cwd[200], name[64], url[340];
    const char *ext = jext ? (*env)->GetStringUTFChars(env, jext, NULL) : NULL;
    if (!getcwd(cwd, sizeof(cwd)))
        strcpy(cwd, ".");
    int n = ++serial;
    snprintf(s->path, sizeof(s->path), "%s/data/snd/p%d_%d.%s", cwd, (int) getpid(), n, ext ? ext : "mid");
    if (ext)
        (*env)->ReleaseStringUTFChars(env, jext, ext);

    FILE *f = fopen(s->path, "wb");
    if (f) {
        jbyte *b = (*env)->GetByteArrayElements(env, jdata, NULL);
        size_t w = b ? fwrite(b, 1, (size_t) len, f) : 0;
        if (b)
            (*env)->ReleaseByteArrayElements(env, jdata, b, JNI_ABORT);
        fclose(f);
        if (w != (size_t) len) { unlink(s->path); f = NULL; }
    }
    if (!f) {
        say("writing the media file", NULL);
        memset(s, 0, sizeof(*s));
        pthread_mutex_unlock(&lock);
        return -1;
    }

    snprintf(name, sizeof(name), "myaj2me_%d_%d", (int) getpid(), n);
    s->ctx = mmr_context_create(conn, name, 0, S_IRWXU | S_IRWXG | S_IRWXO);
    if (!s->ctx) {
        say("mmr_context_create", NULL);
        release(s);
        pthread_mutex_unlock(&lock);
        return -1;
    }
    s->out = mmr_output_attach(s->ctx, "audio:default", "audio");
    if (s->out < 0) {
        say("mmr_output_attach", s);
        release(s);
        pthread_mutex_unlock(&lock);
        return -1;
    }
    snprintf(url, sizeof(url), "file://%s", s->path);
    if (mmr_input_attach(s->ctx, url, "track") < 0) {
        say("mmr_input_attach", s);
        release(s);
        pthread_mutex_unlock(&lock);
        return -1;
    }
    s->used = 1;
    pthread_mutex_unlock(&lock);
    return h;
}

/* play from the current position (after the end: from the beginning). 0 = ok */
JNIEXPORT jint JNICALL
Java_org_thenesis_midpath_mmedia_MyaPlayer_nstart(JNIEnv *env, jclass cls, jint h)
{
    int r = -1;
    pthread_mutex_lock(&lock);
    snd_t *s = get(h);
    if (s) {
        drain(s);
        if (s->state == 2) {
            r = mmr_speed_set(s->ctx, 1000);
            if (r < 0) say("mmr_speed_set", s);
        } else if (s->state == 1) {
            r = 0;
        } else {
            r = mmr_play(s->ctx);
            if (r < 0) say("mmr_play", s);
        }
        if (r >= 0) { s->state = 1; s->ended = 0; r = 0; }
    }
    pthread_mutex_unlock(&lock);
    return r;
}

JNIEXPORT void JNICALL
Java_org_thenesis_midpath_mmedia_MyaPlayer_npause(JNIEnv *env, jclass cls, jint h)
{
    pthread_mutex_lock(&lock);
    snd_t *s = get(h);
    if (s && s->state == 1) {
        if (mmr_speed_set(s->ctx, 0) < 0) say("pause", s);
        else s->state = 2;
    }
    pthread_mutex_unlock(&lock);
}

JNIEXPORT void JNICALL
Java_org_thenesis_midpath_mmedia_MyaPlayer_nseek(JNIEnv *env, jclass cls, jint h, jint ms)
{
    pthread_mutex_lock(&lock);
    snd_t *s = get(h);
    if (s) {
        if (s->state != 0) {
            char pos[24];
            snprintf(pos, sizeof(pos), "%d", ms < 0 ? 0 : ms);
            if (mmr_seek(s->ctx, pos) < 0) say("mmr_seek", s);
        }
        s->pos_ms = ms < 0 ? 0 : ms;
    }
    pthread_mutex_unlock(&lock);
}

/* 0 .. 100 */
JNIEXPORT void JNICALL
Java_org_thenesis_midpath_mmedia_MyaPlayer_nvolume(JNIEnv *env, jclass cls, jint h, jint level)
{
    pthread_mutex_lock(&lock);
    snd_t *s = get(h);
    if (s) {
        char v[8];
        snprintf(v, sizeof(v), "%d", level < 0 ? 0 : (level > 100 ? 100 : level));
        strm_dict_t *d = strm_dict_new();
        if (d) d = strm_dict_set(d, "volume", v);
        if (d && mmr_output_parameters(s->ctx, (unsigned) s->out, d) < 0)   /* consumes d */
            say("volume", s);
    }
    pthread_mutex_unlock(&lock);
}

/* 1 once after playback reached the end (or failed), else 0 */
JNIEXPORT jint JNICALL
Java_org_thenesis_midpath_mmedia_MyaPlayer_nended(JNIEnv *env, jclass cls, jint h)
{
    int r = 0;
    pthread_mutex_lock(&lock);
    snd_t *s = get(h);
    if (s) {
        drain(s);
        r = s->ended;
        s->ended = 0;
    }
    pthread_mutex_unlock(&lock);
    return r;
}

JNIEXPORT jint JNICALL
Java_org_thenesis_midpath_mmedia_MyaPlayer_nposition(JNIEnv *env, jclass cls, jint h)
{
    int r = -1;
    pthread_mutex_lock(&lock);
    snd_t *s = get(h);
    if (s) {
        drain(s);
        r = s->pos_ms;
    }
    pthread_mutex_unlock(&lock);
    return r;
}

JNIEXPORT void JNICALL
Java_org_thenesis_midpath_mmedia_MyaPlayer_nclose(JNIEnv *env, jclass cls, jint h)
{
    pthread_mutex_lock(&lock);
    snd_t *s = get(h);
    if (s)
        release(s);
    pthread_mutex_unlock(&lock);
}

/* stop and free every player (the process is about to exec or exit) */
void mya_sound_shutdown(void)
{
    int i;
    pthread_mutex_lock(&lock);
    for (i = 0; i < MAX_SND; i++)
        if (snd[i].used)
            release(&snd[i]);
    if (conn) {
        mmr_disconnect(conn);
        conn = NULL;
    }
    pthread_mutex_unlock(&lock);
}
