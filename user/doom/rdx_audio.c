/* rdx_audio.c - Doom's sound effects: up to 16 at once, each as loud on
   either side as Doom says. The music is in rdx_music.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i_sound.h"
#include "memio.h"
#include "mus2mid.h"
#include "rdx_port.h"
#include "w_wad.h"
#include "z_zone.h"

int use_libsamplerate;
float libsamplerate_scale = 0.65f;

typedef struct {
    int length, rate;
    unsigned char *samples;
} Effect;

#define CHANNELS 16
static struct {
    const Effect *effect; /* NULL: free */
    unsigned long long at, step; /* in samples of the effect, 32 bits after the point */
    float left, right, now_left, now_right;
} channels[CHANNELS];

/* ---------------------------------------------------------------- effects */

static Effect *load(sfxinfo_t *sfx) {
    if (sfx->driver_data) return sfx->driver_data;
    if (sfx->lumpnum < 0) return NULL;
    int size = W_LumpLength(sfx->lumpnum);
    unsigned char *lump = W_CacheLumpNum(sfx->lumpnum, PU_STATIC);
    Effect *e = NULL;
    if (size > 8 && lump[0] == 3 && lump[1] == 0) {
        int rate = lump[2] | lump[3] << 8, length = lump[4] | lump[5] << 8 | lump[6] << 16 | lump[7] << 24;
        if (length > size - 8) length = size - 8;
        if (length > 32 && rate > 1000) { /* (the first and last 16 only fill up) */
            e = malloc(sizeof(*e));
            e->length = length - 32;
            e->rate = rate;
            e->samples = malloc(e->length + 1);
            memcpy(e->samples, lump + 24, e->length);
            e->samples[e->length] = 128;
        }
    }
    W_ReleaseLumpNum(sfx->lumpnum);
    sfx->driver_data = e;
    return e;
}

static boolean fx_init(boolean use_prefix) { return port_has_sound(); }
static void fx_shutdown(void) {
    port_lock();
    memset(channels, 0, sizeof(channels));
    port_unlock();
}

static int fx_lump(sfxinfo_t *sfx) {
    char name[16];
    if (sfx->link) sfx = sfx->link;
    snprintf(name, sizeof(name), "ds%s", sfx->name);
    return W_CheckNumForName(name);
}

static void fx_params(int c, int volume, int side) {
    if (c < 0 || c >= CHANNELS) return;
    channels[c].left = (float)((254 - side) * volume) / (127 * 254);
    channels[c].right = (float)(side * volume) / (127 * 254);
}

static int fx_start(sfxinfo_t *sfx, int c, int volume, int side) {
    if (c < 0 || c >= CHANNELS) return -1;
    if (sfx->link) sfx->link->lumpnum = sfx->lumpnum, sfx = sfx->link;
    const Effect *e = load(sfx);
    port_lock();
    channels[c].effect = e;
    channels[c].at = 0;
    channels[c].step = e ? ((unsigned long long)e->rate << 32) / PORT_RATE : 0;
    fx_params(c, volume, side);
    channels[c].now_left = channels[c].left;
    channels[c].now_right = channels[c].right;
    port_unlock();
    return c;
}

static void fx_stop(int c) {
    if (c < 0 || c >= CHANNELS) return;
    port_lock();
    channels[c].effect = NULL;
    port_unlock();
}

static boolean fx_playing(int c) { return c >= 0 && c < CHANNELS && channels[c].effect != NULL; }
static void fx_update(void) {}
static void fx_cache(sfxinfo_t *sounds, int n) {}

static snddevice_t effect_devices[] = {SNDDEVICE_SB, SNDDEVICE_PAS, SNDDEVICE_GUS, SNDDEVICE_WAVEBLASTER, SNDDEVICE_SOUNDCANVAS, SNDDEVICE_AWE32};
sound_module_t DG_sound_module = {
    effect_devices, 6, fx_init, fx_shutdown, fx_lump, fx_update, fx_params, fx_start, fx_stop, fx_playing, fx_cache,
};

/* ---------------------------------------------------------------- music */

static boolean mu_init(void) {
    int lump = W_CheckNumForName("GENMIDI");
    if (!port_has_sound() || lump < 0) return false;
    int size = W_LumpLength(lump);
    int ok = music_load(W_CacheLumpNum(lump, PU_STATIC), size) == 0;
    W_ReleaseLumpNum(lump);
    return ok;
}

typedef struct { unsigned char *data; int size; } Song;

/* A game's music is in Doom's own format (MUS), or MIDI as it is. */
static void *mu_register(void *data, int size) {
    Song *song = calloc(1, sizeof(Song));
    if (size > 4 && !memcmp(data, "MUS\x1a", 4)) {
        MEMFILE *in = mem_fopen_read(data, size), *out = mem_fopen_write();
        void *made;
        size_t n;
        if (!mus2mid(in, out)) {
            mem_get_buf(out, &made, &n);
            song->data = malloc(n);
            memcpy(song->data, made, n);
            song->size = (int)n;
        }
        mem_fclose(in);
        mem_fclose(out);
    } else {
        song->data = malloc(size);
        memcpy(song->data, data, size);
        song->size = size;
    }
    return song;
}

static void mu_unregister(void *handle) {
    Song *song = handle;
    if (!song) return;
    free(song->data);
    free(song);
}

static void mu_stop(void) {
    port_lock();
    music_stop();
    port_unlock();
}

static void mu_play(void *handle, boolean loop) {
    Song *song = handle;
    if (!song || !song->data) return;
    port_lock();
    if (music_play(song->data, song->size, loop)) printf("music: this lump is no music\n");
    port_unlock();
}

static void mu_volume(int v) { music_volume(v); }
static void mu_pause(void) { music_pause(1); }
static void mu_resume(void) { music_pause(0); }
static boolean mu_playing(void) { return music_playing(); }

static snddevice_t music_devices[] = {SNDDEVICE_ADLIB, SNDDEVICE_SB, SNDDEVICE_PAS, SNDDEVICE_GUS, SNDDEVICE_WAVEBLASTER, SNDDEVICE_SOUNDCANVAS, SNDDEVICE_GENMIDI, SNDDEVICE_AWE32};
music_module_t DG_music_module = {
    music_devices, 8, mu_init, mu_stop, mu_volume, mu_pause, mu_resume, mu_register, mu_unregister, mu_play, mu_stop, mu_playing, NULL,
};

/* ---------------------------------------------------------------- mixing (the sound thread, with the lock held) */

void audio_mix(short *stereo, int frames) {
    static float mix[2 * 1024];
    if (frames > 1024) frames = 1024;
    memset(mix, 0, (size_t)frames * 8);
    for (int c = 0; c < CHANNELS; c++) {
        const Effect *e = channels[c].effect;
        if (!e) continue;
        float l = channels[c].now_left, r = channels[c].now_right;
        float dl = (channels[c].left - l) / frames, dr = (channels[c].right - r) / frames; /* (no steps in the loudness) */
        unsigned long long at = channels[c].at;
        for (int i = 0; i < frames; i++) {
            int k = (int)(at >> 32);
            if (k >= e->length) {
                channels[c].effect = NULL;
                break;
            }
            float part = (float)(unsigned)at * (1.0f / 4294967296.0f);
            float v = ((float)e->samples[k] - 128 + ((float)e->samples[k + 1] - (float)e->samples[k]) * part) * (1.0f / 128);
            mix[2 * i] += v * l;
            mix[2 * i + 1] += v * r;
            l += dl;
            r += dr;
            at += channels[c].step;
        }
        channels[c].at = at;
        channels[c].now_left = channels[c].left;
        channels[c].now_right = channels[c].right;
    }
    music_mix(mix, frames);
    static float middle[2]; /* (some of the music's waves only go one way) */
    for (int i = 0; i < 2 * frames; i++) {
        middle[i & 1] += (mix[i] - middle[i & 1]) * 0.002f;
        float v = (mix[i] - middle[i & 1]) * 0.7f;
        if (v > 0.8f) v = 1 - 0.04f / (v - 0.6f); /* (very loud: bent, not cut) */
        else if (v < -0.8f) v = -1 + 0.04f / (-v - 0.6f);
        stereo[i] = (short)(v * 32767);
    }
}
