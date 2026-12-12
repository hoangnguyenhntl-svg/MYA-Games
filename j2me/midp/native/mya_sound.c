/*
 * MYA Games: MMAPI sound for Java games on BB10.
 *
 * A J2ME game hands us a whole media file as bytes. Three kinds of player:
 *   MIDI  - synthesised here with TinySoundFont (vendor/tsf, MIT) and a General MIDI instrument
 *           set (app/native/midp/gm.sf2). 0.2.7 gave MIDI to the system media renderer and
 *           nothing was heard, so we do not depend on it for MIDI any more.
 *   WAV   - plain PCM, decoded and resampled here.
 *   other - (MP3, AMR, compressed WAV ...) saved under data/snd/ and handed to the BB10 media
 *           renderer, one renderer context per player.
 * MIDI and WAV players are mixed in one SDL audio callback (22050 Hz, stereo, 16 bit).
 * Linked into libsdljava.so; called from org.thenesis.midpath.mmedia.MyaPlayer.
 */
#include <jni.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sched.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/strm.h>
#include <mm/renderer.h>
#include <mm/renderer/events.h>
#include <SDL.h>

#define TSF_IMPLEMENTATION
#define TSF_STATIC
#include "tsf.h"
#define TML_IMPLEMENTATION
#define TML_STATIC
#include "tml.h"

#define MAX_SND   24
#define RATE      22050
#define SOUNDFONT "app/native/midp/gm.sf2"
#define BLOCK     64          /* frames rendered between two looks at the MIDI event list */

enum { K_NONE = 0, K_MIDI, K_PCM, K_MMR };

typedef struct {
    int kind;
    int state;          /* 0 not playing, 1 playing, 2 paused */
    int ended;          /* reached the end (or failed) since the last poll */
    int loop;           /* repeat for ever without reporting the end */
    int gain;           /* 0 .. 256 */
    int pos_ms;
    /* MIDI */
    tsf *synth;
    tml_message *first, *msg;
    double t_ms;
    /* PCM */
    int16_t *pcm;       /* interleaved */
    int pcm_ch, pcm_rate;
    uint32_t pcm_frames;
    uint64_t pcm_pos;   /* 32.32 fixed point, in source frames */
    /* media renderer */
    mmr_context_t *ctx;
    int out;
    char path[300];
} snd_t;

static snd_t snd[MAX_SND];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static tsf *font;               /* the instrument set, shared by every MIDI player */
static int font_tried;
static int audio_open, audio_tried;
static mmr_connection_t *conn;
static int serial;

static void say(const char *what, snd_t *s) {
    const mmr_error_info_t *e = (s && s->ctx) ? mmr_error_info(s->ctx) : NULL;
    if (e)
        printf("[mya] sound: %s failed, mmr error %d (%s), errno %d\n", what, (int) e->error_code, e->extra_text, errno);
    else
        printf("[mya] sound: %s failed, errno %d\n", what, errno);
    fflush(stdout);
}

static snd_t *get(jint h) {
    return (h >= 0 && h < MAX_SND && snd[h].kind != K_NONE) ? &snd[h] : NULL;
}

/* ---------------------------------------------------------------- mixing (audio thread) */

static void midi_event(snd_t *s, tml_message *m, int notes) {
    switch (m->type) {
    case TML_PROGRAM_CHANGE:
        tsf_channel_set_presetnumber(s->synth, m->channel, m->program, m->channel == 9);
        break;
    case TML_NOTE_ON:
        if (notes) tsf_channel_note_on(s->synth, m->channel, m->key, m->velocity / 127.0f);
        break;
    case TML_NOTE_OFF:
        if (notes) tsf_channel_note_off(s->synth, m->channel, m->key);
        break;
    case TML_PITCH_BEND:
        tsf_channel_set_pitchwheel(s->synth, m->channel, m->pitch_bend);
        break;
    case TML_CONTROL_CHANGE:
        tsf_channel_midi_control(s->synth, m->channel, m->control, m->control_value);
        break;
    }
}

static void add(int16_t *out, const int16_t *in, int n, int gain) {
    int i;
    for (i = 0; i < n; i++) {
        int v = out[i] + ((in[i] * gain) >> 8);
        out[i] = (int16_t) (v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
    }
}

static void mix_midi(snd_t *s, int16_t *out, int frames) {
    int16_t tmp[BLOCK * 2];
    while (frames > 0 && s->state == 1) {
        int n = frames < BLOCK ? frames : BLOCK;
        s->t_ms += n * (1000.0 / RATE);
        while (s->msg && s->t_ms >= s->msg->time) {
            midi_event(s, s->msg, 1);
            s->msg = s->msg->next;
        }
        tsf_render_short(s->synth, tmp, n, 0);
        add(out, tmp, n * 2, s->gain);
        out += n * 2;
        frames -= n;
        if (!s->msg) {                       /* end of the piece */
            if (s->loop) {
                s->msg = s->first;           /* notes still ringing fade out by themselves */
                s->t_ms = 0;
            } else {
                tsf_note_off_all(s->synth);
                s->state = 0;
                s->ended = 1;
            }
        }
    }
    s->pos_ms = (int) s->t_ms;
}

static void mix_pcm(snd_t *s, int16_t *out, int frames) {
    uint64_t step = ((uint64_t) s->pcm_rate << 32) / RATE;
    int i;
    for (i = 0; i < frames; i++) {
        uint32_t p = (uint32_t) (s->pcm_pos >> 32);
        int l, r, v;
        if (p >= s->pcm_frames) {
            if (s->loop && s->pcm_frames) { s->pcm_pos = 0; p = 0; }
            else { s->state = 0; s->ended = 1; break; }
        }
        if (s->pcm_ch == 2) { l = s->pcm[p * 2]; r = s->pcm[p * 2 + 1]; }
        else l = r = s->pcm[p];
        v = out[i * 2] + ((l * s->gain) >> 8);
        out[i * 2] = (int16_t) (v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
        v = out[i * 2 + 1] + ((r * s->gain) >> 8);
        out[i * 2 + 1] = (int16_t) (v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
        s->pcm_pos += step;
    }
    s->pos_ms = (int) ((s->pcm_pos >> 32) * 1000 / (s->pcm_rate ? s->pcm_rate : 1));
}

static int64_t cb_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t) ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

/* how the audio thread is doing (0.4.0: music stuttered): callbacks, late ones, time spent */
static int st_calls, st_late, st_max_gap_ms, st_report;
static int64_t st_last, st_work_us;

static void audio_cb(void *user, Uint8 *stream, int len) {
    int i, frames = len / 4;
    int64_t t0 = cb_now();
    static int prio_set;
    if (!prio_set) {            /* the game's Java threads are busy: sound goes first */
        struct sched_param sp;
        int pol;
        prio_set = 1;
        if (pthread_getschedparam(pthread_self(), &pol, &sp) == 0) {
            sp.sched_priority += 2;
            pthread_setschedparam(pthread_self(), pol, &sp);
        }
    }
    if (st_last) {
        int gap = (int) ((t0 - st_last) / 1000), period = frames * 1000 / RATE;
        if (gap > st_max_gap_ms) st_max_gap_ms = gap;
        if (gap > period * 2) st_late++;
    }
    st_last = t0;
    memset(stream, 0, len);
    pthread_mutex_lock(&lock);
    for (i = 0; i < MAX_SND; i++) {
        snd_t *s = &snd[i];
        if (s->state != 1) continue;
        if (s->kind == K_MIDI) mix_midi(s, (int16_t *) stream, frames);
        else if (s->kind == K_PCM) mix_pcm(s, (int16_t *) stream, frames);
    }
    pthread_mutex_unlock(&lock);
    st_work_us += cb_now() - t0;
    if (++st_calls >= 256) st_report = 1;
}

/* called with the lock held */
static int open_audio(void) {
    SDL_AudioSpec want;
    if (audio_open) return 1;
    if (audio_tried) return 0;
    audio_tried = 1;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
        printf("[mya] sound: SDL audio init failed: %s\n", SDL_GetError());
        return 0;
    }
    memset(&want, 0, sizeof(want));
    want.freq = RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 2048;       /* 93 ms: fewer gaps when the game hogs the processor */
    want.callback = audio_cb;
    if (SDL_OpenAudio(&want, NULL) < 0) {       /* NULL: SDL converts to exactly this format */
        printf("[mya] sound: SDL_OpenAudio failed: %s\n", SDL_GetError());
        return 0;
    }
    SDL_PauseAudio(0);
    audio_open = 1;
    printf("[mya] sound: audio device open, %d Hz stereo\n", RATE);
    return 1;
}

/* ---------------------------------------------------------------- opening a player */

static int open_midi(snd_t *s, const unsigned char *d, int len) {
    int off;
    for (off = 0; off + 4 <= len && off < 64; off++)      /* RIFF "RMID" wraps a plain MIDI file */
        if (!memcmp(d + off, "MThd", 4)) break;
    if (off + 4 > len || off >= 64) return 0;
    if (!font && !font_tried) {
        font_tried = 1;
        font = tsf_load_filename(SOUNDFONT);
        if (!font) printf("[mya] sound: instrument set %s not loaded\n", SOUNDFONT);
        else printf("[mya] sound: instrument set loaded, %d presets\n", tsf_get_presetcount(font));
    }
    if (!font) return 0;
    s->first = tml_load_memory(d + off, len - off);
    if (!s->first) { printf("[mya] sound: not a readable MIDI file\n"); return 0; }
    s->synth = tsf_copy(font);
    if (!s->synth) { tml_free(s->first); s->first = NULL; return 0; }
    tsf_set_output(s->synth, TSF_STEREO_INTERLEAVED, RATE, -7.0f);   /* headroom: dense pieces clipped */
    tsf_set_max_voices(s->synth, 48);                      /* allocated now, not in the callback */
    tsf_channel_set_bank_preset(s->synth, 9, 128, 0);     /* channel 10 = drums */
    s->msg = s->first;
    s->t_ms = 0;
    s->kind = K_MIDI;
    return 1;
}

static unsigned rd32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned) p[3] << 24); }
static unsigned rd16(const unsigned char *p) { return p[0] | (p[1] << 8); }

/* plain PCM WAV only (8 or 16 bit); anything else goes to the media renderer */
static int open_wav(snd_t *s, const unsigned char *d, int len) {
    int pos = 12, fmt = 0, ch = 0, rate = 0, bits = 0;
    if (len < 44 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) return 0;
    while (pos + 8 <= len) {
        unsigned size = rd32(d + pos + 4);
        const unsigned char *body = d + pos + 8;
        if (size > (unsigned) (len - pos - 8)) size = (unsigned) (len - pos - 8);
        if (!memcmp(d + pos, "fmt ", 4) && size >= 16) {
            fmt = rd16(body); ch = rd16(body + 2); rate = (int) rd32(body + 4); bits = rd16(body + 14);
        } else if (!memcmp(d + pos, "data", 4)) {
            uint32_t frames, i, n;
            if (fmt != 1 || (ch != 1 && ch != 2) || (bits != 8 && bits != 16) || rate < 2000 || rate > 96000) return 0;
            frames = size / (unsigned) (ch * bits / 8);
            n = frames * (unsigned) ch;
            s->pcm = (int16_t *) malloc(n ? n * sizeof(int16_t) : sizeof(int16_t));
            if (!s->pcm) return 0;
            for (i = 0; i < n; i++)
                s->pcm[i] = bits == 8 ? (int16_t) ((body[i] - 128) << 8) : (int16_t) rd16(body + i * 2);
            s->pcm_ch = ch; s->pcm_rate = rate; s->pcm_frames = frames; s->pcm_pos = 0;
            s->kind = K_PCM;
            return 1;
        }
        pos += 8 + (int) size + (int) (size & 1);
    }
    return 0;
}

static void mmr_release(snd_t *s) {
    if (s->ctx) {
        mmr_stop(s->ctx);
        mmr_input_detach(s->ctx);
        mmr_context_destroy(s->ctx);
        s->ctx = NULL;
    }
    if (s->path[0]) { unlink(s->path); s->path[0] = 0; }
}

static int open_mmr(snd_t *s, const unsigned char *d, int len, const char *ext) {
    char cwd[200], name[64], url[340];
    FILE *f;
    int n = ++serial;
    if (!conn) {
        conn = mmr_connect(NULL);
        if (!conn) { say("mmr_connect", NULL); return 0; }
        mkdir("data/snd", 0777);
    }
    if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, ".");
    snprintf(s->path, sizeof(s->path), "%s/data/snd/p%d_%d.%s", cwd, (int) getpid(), n, ext);
    f = fopen(s->path, "wb");
    if (!f || fwrite(d, 1, (size_t) len, f) != (size_t) len) {
        if (f) fclose(f);
        say("writing the media file", NULL);
        unlink(s->path); s->path[0] = 0;
        return 0;
    }
    fclose(f);
    snprintf(name, sizeof(name), "myaj2me_%d_%d", (int) getpid(), n);
    s->ctx = mmr_context_create(conn, name, 0, S_IRWXU | S_IRWXG | S_IRWXO);
    if (!s->ctx) { say("mmr_context_create", NULL); mmr_release(s); return 0; }
    s->out = mmr_output_attach(s->ctx, "audio:default", "audio");
    if (s->out < 0) { say("mmr_output_attach", s); mmr_release(s); return 0; }
    snprintf(url, sizeof(url), "file://%s", s->path);
    if (mmr_input_attach(s->ctx, url, "track") < 0) { say("mmr_input_attach", s); mmr_release(s); return 0; }
    s->kind = K_MMR;
    return 1;
}

/* read every pending renderer event of this context */
static void mmr_drain(snd_t *s) {
    int i;
    for (i = 0; i < 64; i++) {
        const mmr_event_t *ev = mmr_event_get(s->ctx);
        if (!ev || ev->type == MMR_EVENT_NONE) break;
        if (ev->type == MMR_EVENT_STATUS && ev->pos_str) s->pos_ms = atoi(ev->pos_str);
        if (ev->type == MMR_EVENT_ERROR) {          /* the end of the file also arrives this way */
            if (s->state != 0) {
                int code = (int) ev->details.error.info.error_code;
                if (code != MMR_ERROR_NONE)
                    printf("[mya] sound: playback stopped, mmr error %d (%s)\n", code, ev->details.error.info.extra_text);
                s->ended = 1; s->state = 0;
            }
        } else if (ev->type == MMR_EVENT_STATE && ev->state == MMR_STATE_STOPPED
                   && ev->details.state.oldstate == MMR_STATE_PLAYING && s->state != 0) {
            s->ended = 1; s->state = 0;
        }
    }
}

static void release(snd_t *s) {
    s->state = 0;
    if (s->synth) tsf_close(s->synth);
    if (s->first) tml_free(s->first);
    if (s->pcm) free(s->pcm);
    mmr_release(s);
    memset(s, 0, sizeof(*s));
}

/* returns a handle >= 0, or -1 */
JNIEXPORT jint JNICALL
Java_org_thenesis_midpath_mmedia_MyaPlayer_nopen(JNIEnv *env, jclass cls, jbyteArray jdata, jint len, jstring jext)
{
    int h = -1, i, ok = 0;
    snd_t *s;
    jbyte *b;
    const char *ext;
    if (!jdata || len <= 0 || len > (*env)->GetArrayLength(env, jdata))
        return -1;
    b = (*env)->GetByteArrayElements(env, jdata, NULL);
    if (!b) return -1;
    ext = jext ? (*env)->GetStringUTFChars(env, jext, NULL) : NULL;

    pthread_mutex_lock(&lock);
    for (i = 0; i < MAX_SND; i++)
        if (snd[i].kind == K_NONE) { h = i; break; }
    if (h < 0) {
        printf("[mya] sound: more than %d players open\n", MAX_SND);
    } else {
        s = &snd[h];
        memset(s, 0, sizeof(*s));
        s->gain = 256;
        if (len >= 4 && (!memcmp(b, "MThd", 4) || (!memcmp(b, "RIFF", 4) && len >= 12 && !memcmp(b + 8, "RMID", 4))))
            ok = open_midi(s, (const unsigned char *) b, len);
        else if (len >= 12 && !memcmp(b, "RIFF", 4))
            ok = open_wav(s, (const unsigned char *) b, len);
        if (ok)
            ok = open_audio();
        else if (!s->synth && !s->pcm)
            ok = open_mmr(s, (const unsigned char *) b, len, ext ? ext : "mid");
        if (!ok) { release(s); h = -1; }
        else printf("[mya] sound: player %d = %s\n", h, s->kind == K_MIDI ? "MIDI synth" : s->kind == K_PCM ? "PCM" : "media renderer");
    }
    pthread_mutex_unlock(&lock);
    fflush(stdout);

    if (ext) (*env)->ReleaseStringUTFChars(env, jext, ext);
    (*env)->ReleaseByteArrayElements(env, jdata, b, JNI_ABORT);
    return h;
}

/* play from the current position (after the end: from the beginning). 0 = ok */
JNIEXPORT jint JNICALL
Java_org_thenesis_midpath_mmedia_MyaPlayer_nstart(JNIEnv *env, jclass cls, jint h, jint loop)
{
    int r = -1;
    pthread_mutex_lock(&lock);
    snd_t *s = get(h);
    if (s && s->kind == K_MMR) {
        mmr_drain(s);
        if (s->state == 2) { r = mmr_speed_set(s->ctx, 1000); if (r < 0) say("mmr_speed_set", s); }
        else if (s->state == 1) r = 0;
        else { r = mmr_play(s->ctx); if (r < 0) say("mmr_play", s); }
        if (r >= 0) { s->state = 1; s->ended = 0; r = 0; }
    } else if (s) {
        if (s->state == 0) {                 /* stopped at the end: start over */
            if (s->kind == K_MIDI && !s->msg) { s->msg = s->first; s->t_ms = 0; }
            if (s->kind == K_PCM && (uint32_t) (s->pcm_pos >> 32) >= s->pcm_frames) s->pcm_pos = 0;
        }
        s->loop = loop;
        s->ended = 0;
        s->state = 1;
        r = 0;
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
        if (s->kind == K_MMR) {
            if (mmr_speed_set(s->ctx, 0) < 0) say("pause", s);
            else s->state = 2;
        } else {
            if (s->kind == K_MIDI) tsf_note_off_all(s->synth);
            s->state = 2;
        }
    }
    pthread_mutex_unlock(&lock);
}

JNIEXPORT void JNICALL
Java_org_thenesis_midpath_mmedia_MyaPlayer_nseek(JNIEnv *env, jclass cls, jint h, jint ms)
{
    pthread_mutex_lock(&lock);
    snd_t *s = get(h);
    if (ms < 0) ms = 0;
    if (s && s->kind == K_MMR) {
        if (s->state != 0) {
            char pos[24];
            snprintf(pos, sizeof(pos), "%d", ms);
            if (mmr_seek(s->ctx, pos) < 0) say("mmr_seek", s);
        }
        s->pos_ms = ms;
    } else if (s && s->kind == K_MIDI) {
        tml_message *m;
        tsf_note_off_all(s->synth);
        for (m = s->first; m && m->time < (unsigned) ms; m = m->next)
            midi_event(s, m, 0);             /* instruments and controllers, no notes */
        s->msg = m ? m : s->first;
        s->t_ms = m ? ms : 0;
        s->pos_ms = (int) s->t_ms;
    } else if (s && s->kind == K_PCM) {
        uint64_t f = (uint64_t) ms * (unsigned) s->pcm_rate / 1000;
        if (f > s->pcm_frames) f = s->pcm_frames;
        s->pcm_pos = f << 32;
        s->pos_ms = ms;
    }
    pthread_mutex_unlock(&lock);
}

/* 0 .. 100 */
JNIEXPORT void JNICALL
Java_org_thenesis_midpath_mmedia_MyaPlayer_nvolume(JNIEnv *env, jclass cls, jint h, jint level)
{
    pthread_mutex_lock(&lock);
    snd_t *s = get(h);
    if (level < 0) level = 0;
    if (level > 100) level = 100;
    if (s && s->kind == K_MMR) {
        char v[8];
        strm_dict_t *d = strm_dict_new();
        snprintf(v, sizeof(v), "%d", level);
        if (d) d = strm_dict_set(d, "volume", v);
        if (d && mmr_output_parameters(s->ctx, (unsigned) s->out, d) < 0)   /* consumes d */
            say("volume", s);
    } else if (s) {
        s->gain = level * 256 / 100;
    }
    pthread_mutex_unlock(&lock);
}

/* 1 once after playback reached the end (or failed), else 0 */
JNIEXPORT jint JNICALL
Java_org_thenesis_midpath_mmedia_MyaPlayer_nended(JNIEnv *env, jclass cls, jint h)
{
    int r = 0;
    if (st_report) {
        printf("[mya] sound: %d callbacks, %d late, longest gap %d ms, mixing %d us each\n", st_calls, st_late, st_max_gap_ms, st_calls ? (int) (st_work_us / st_calls) : 0);
        fflush(stdout);
        st_calls = st_late = st_max_gap_ms = 0; st_work_us = 0; st_report = 0;
    }
    pthread_mutex_lock(&lock);
    snd_t *s = get(h);
    if (s) {
        if (s->kind == K_MMR) mmr_drain(s);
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
        if (s->kind == K_MMR) mmr_drain(s);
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
    int i, was_open;
    pthread_mutex_lock(&lock);
    for (i = 0; i < MAX_SND; i++)
        if (snd[i].kind != K_NONE)
            release(&snd[i]);
    if (conn) {
        mmr_disconnect(conn);
        conn = NULL;
    }
    was_open = audio_open;
    audio_open = 0;
    pthread_mutex_unlock(&lock);
    if (was_open)
        SDL_CloseAudio();          /* outside the lock: it waits for the audio thread */
}
