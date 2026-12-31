// Achievement unlock sound playback: TotK standalone BWAV (DSP-ADPCM) from the player's RomFS,
// custom WAV fallback, and synthesized Korok-style sine jingle fallback.
//
// Adapted from SavageWindRecomp's runtime/achievements_bars.c, runtime/achievements_sound.c and
// runtime/achievements_synth.c (MIT License, Copyright (c) 2026 Revivedx and the Savage Wind Recomp contributors,
// Copyright (c) 2026 Peiikai). BWAV decoding added for Tears of the Kingdom's Sound/Resource/Stream/*.bwav files.
#include <SDL3/SDL.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ach_sound.h"
#include "cfg.h"
#include "fs.h"
#include "host.h"
#include "platform/platform.h"
#include "sdl_init.h"

#define KOROK_BWAV "Sound/Resource/Stream/NV_Korogu_Man_Young_Normal00_HiddenKorok_Appear00.bwav"
#define FINAL_BWAV "Sound/Resource/Stream/Sys_Challenge_Complete.bwav"

typedef struct {
    SDL_AudioStream *stream;
    Uint8 *pcm;
    Uint32 len;
    int is_sdl_buf;
} Sound;

static PlatMutex snd_lock = PLAT_MUTEX_INIT;
static Sound usual, final_snd;
static int loaded, audio_init;

static uint16_t rd16le(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static int fits(size_t n, size_t off, size_t len) { return off <= n && len <= n - off; }

// Decode a Switch BWAV file (DSP-ADPCM, codec 1) into mono or stereo signed 16-bit interleaved PCM.
static int16_t *bwav_decode(const uint8_t *b, size_t n, int *rate_out, int *ch_out, size_t *samples_out) {
    if (!b || !fits(n, 0, 0x10) || memcmp(b, "BWAV", 4)) return NULL;
    if (rd16le(b + 4) != 0xFEFF) return NULL;   // little-endian only
    uint16_t ch_n = rd16le(b + 0x0E);
    if (!ch_n || ch_n > 2 || !fits(n, 0x10, (size_t)ch_n * 0x4C)) return NULL;

    uint16_t codec = rd16le(b + 0x10);
    uint32_t sr = rd32le(b + 0x14);
    uint32_t samples = rd32le(b + 0x18);
    if (codec != 1 || !sr || sr > 96000 || !samples || samples > 30u * sr) return NULL;

    size_t frames = ((size_t)samples + 13) / 14;
    size_t byte_len = frames * 8;
    int16_t coef[2][16];
    uint32_t ch_off[2] = {0, 0};
    for (unsigned c = 0; c < ch_n; c++) {
        const uint8_t *ci = b + 0x10 + (size_t)c * 0x4C;
        if (rd16le(ci) != 1 || rd32le(ci + 4) != sr || rd32le(ci + 8) < samples) return NULL;
        for (int i = 0; i < 16; i++) coef[c][i] = (int16_t)rd16le(ci + 0x10 + (size_t)i * 2);
        ch_off[c] = rd32le(ci + 0x30);
        if (!fits(n, ch_off[c], byte_len)) return NULL;
    }

    int16_t *out = malloc((size_t)samples * (size_t)ch_n * sizeof *out);
    if (!out) return NULL;

    for (unsigned c = 0; c < ch_n; c++) {
        int h1 = 0, h2 = 0;
        const uint8_t *src = b + ch_off[c];
        for (size_t k = 0, f = 0; f < frames; f++) {
            const uint8_t *fr = src + f * 8;
            int scale = 1 << (fr[0] & 0xF);
            int idx = (fr[0] >> 4) & 7;
            int c1 = coef[c][idx * 2], c2 = coef[c][idx * 2 + 1];
            for (int j = 0; j < 14 && k < samples; j++, k++) {
                int nib = (j & 1) ? (fr[1 + j / 2] & 0xF) : (fr[1 + j / 2] >> 4);
                if (nib >= 8) nib -= 16;
                int s = ((nib * scale) << 11) + 1024 + c1 * h1 + c2 * h2;
                s >>= 11;
                if (s < -32768) s = -32768;
                if (s > 32767) s = 32767;
                out[k * ch_n + c] = (int16_t)s;
                h2 = h1;
                h1 = s;
            }
        }
    }
    *rate_out = (int)sr;
    *ch_out = (int)ch_n;
    *samples_out = (size_t)samples * (size_t)ch_n;
    return out;
}

// Original short "ya-ha-ha!" chime from sine harmonics (SavageWindRecomp achievements_synth.c, MIT).
static size_t synth_jingle(int16_t *out, size_t max, int rate) {
    typedef struct { float f0, f1, len, breath, gain; } Syl;
    static const Syl syl[] = {
        {700, 930, 0.13f, 0.000f, 0.80f},
        {880, 780, 0.09f, 0.025f, 0.65f},
        {960, 840, 0.11f, 0.020f, 0.70f},
        {1060, 900, 0.20f, 0.020f, 0.85f},
    };
    const double tau = 6.283185307179586;
    size_t pos = 0;
    uint32_t rng = 0x1234567u;
    double phase = 0;
    for (size_t k = 0; k < sizeof syl / sizeof syl[0]; k++) {
        const Syl *s = &syl[k];
        size_t nb = (size_t)(s->breath * (float)rate);
        size_t nv = (size_t)(s->len * (float)rate);
        size_t gap = (size_t)(0.018 * (double)rate);
        if (pos + nb + nv + gap > max) break;
        for (size_t i = 0; i < nb; i++) {
            rng = rng * 1664525u + 1013904223u;
            double noise = ((double)(rng >> 8) / 8388608.0 - 1.0) * 0.18 * s->gain *
                           (1.0 - fabs(2.0 * (double)i / (double)nb - 1.0));
            out[pos++] = (int16_t)(noise * 32000.0);
        }
        for (size_t i = 0; i < nv; i++) {
            double t = (double)i / (double)nv, secs = (double)i / (double)rate;
            double f = (double)s->f0 + ((double)s->f1 - (double)s->f0) * t;
            phase += tau * f * (1.0 + 0.015 * sin(tau * 6.5 * secs)) / (double)rate;
            double v = (sin(phase) + 0.45 * sin(2 * phase) + 0.2 * sin(3 * phase)) / 1.65;
            double attack = (double)i / (0.012 * (double)rate);
            double env = (attack < 1.0 ? attack : 1.0) * (t < 0.55 ? 1.0 : 1.0 - (t - 0.55) / 0.45);
            out[pos++] = (int16_t)(v * env * s->gain * 0.55 * 32767.0);
        }
        for (size_t i = 0; i < gap; i++) out[pos++] = 0;
    }
    return pos;
}

static bool load_romfs_bwav(const char *rel, SDL_AudioSpec *spec, Sound *out) {
    size_t sz = 0, n = 0;
    uint8_t *raw = romfs_load(rel, &sz, "achievement sound uses fallback jingle");
    if (!raw) return false;
    int rate = 0, ch = 0;
    int16_t *pcm = bwav_decode(raw, sz, &rate, &ch, &n);
    free(raw);
    if (!pcm) return false;
    spec->format = SDL_AUDIO_S16;
    spec->channels = ch;
    spec->freq = rate;
    out->pcm = (Uint8 *)pcm;
    out->len = (Uint32)(n * sizeof *pcm);
    out->is_sdl_buf = 0;
    return true;
}

static void open_stream(Sound *s, const SDL_AudioSpec *spec) {
    s->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, spec, NULL, NULL);
    if (s->stream) SDL_ResumeAudioStreamDevice(s->stream);
}

static void ensure_loaded_locked(void) {
    if (loaded) return;
    loaded = 1;
    const char *audio = cfg_get("TOTK_AUDIO");
    if (audio && !strcmp(audio, "none")) return;
    if (!sdl_init_subsystem(SDL_INIT_AUDIO)) {
        rt_log("ach_sound: SDL audio init failed (%s)", SDL_GetError());
        return;
    }
    audio_init = 1;

    SDL_AudioSpec spec = {SDL_AUDIO_S16, 1, 48000};
    if (load_romfs_bwav(KOROK_BWAV, &spec, &usual)) {
        rt_log("ach_sound: loaded %s (%d Hz, %d ch)", KOROK_BWAV, spec.freq, spec.channels);
    } else {
        const char *prof = rt_config()->profile;
        if (prof && *prof) {
            char wav[1200];
            snprintf(wav, sizeof wav, "%s/achievements/achievement.wav", prof);
            SDL_AudioSpec ws;
            Uint8 *buf = NULL;
            Uint32 len = 0;
            if (SDL_LoadWAV(wav, &ws, &buf, &len)) {
                spec = ws;
                usual.pcm = buf;
                usual.len = len;
                usual.is_sdl_buf = 1;
                rt_log("ach_sound: loaded custom %s", wav);
            }
        }
    }
    if (!usual.pcm) {
        int16_t *pcm = malloc(48000 * sizeof *pcm);
        if (pcm) {
            size_t n = synth_jingle(pcm, 48000, 48000);
            usual.pcm = (Uint8 *)pcm;
            usual.len = (Uint32)(n * sizeof *pcm);
            usual.is_sdl_buf = 0;
            rt_log("ach_sound: using synthesized fallback jingle");
        }
    }
    if (usual.pcm) open_stream(&usual, &spec);

    SDL_AudioSpec fspec = {SDL_AUDIO_S16, 2, 48000};
    if (load_romfs_bwav(FINAL_BWAV, &fspec, &final_snd)) {
        open_stream(&final_snd, &fspec);
        rt_log("ach_sound: loaded %s (%d Hz, %d ch)", FINAL_BWAV, fspec.freq, fspec.channels);
    }
}

static float ach_gain(void) {
    double pct = cfg_double("TOTK_VOLUME");
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    return (float)(pct / 100.0);
}

void ach_sound_prewarm(void) {
    if (!cfg_bool("TOTK_ACH_SOUND")) return;
    const char *audio = cfg_get("TOTK_AUDIO");
    if (audio && !strcmp(audio, "none")) return;
    plat_mutex_lock(&snd_lock);
    ensure_loaded_locked();
    plat_mutex_unlock(&snd_lock);
}

void ach_sound_play(int major) {
    if (!cfg_bool("TOTK_ACH_SOUND")) return;
    const char *audio = cfg_get("TOTK_AUDIO");
    if (audio && !strcmp(audio, "none")) return;
    plat_mutex_lock(&snd_lock);
    ensure_loaded_locked();
    Sound *s = (major && final_snd.stream && final_snd.pcm) ? &final_snd : &usual;
    if (s->stream && s->pcm && s->len) {
        SDL_ClearAudioStream(s->stream);
        SDL_SetAudioStreamGain(s->stream, ach_gain() * 0.85f);
        SDL_PutAudioStreamData(s->stream, s->pcm, (int)s->len);
        SDL_FlushAudioStream(s->stream);
    }
    plat_mutex_unlock(&snd_lock);
}

static void free_sound(Sound *s) {
    if (s->stream) {
        SDL_DestroyAudioStream(s->stream);
        s->stream = NULL;
    }
    if (s->pcm) {
        if (s->is_sdl_buf) SDL_free(s->pcm);
        else free(s->pcm);
        s->pcm = NULL;
        s->len = 0;
    }
}

void ach_sound_shutdown(void) {
    plat_mutex_lock(&snd_lock);
    free_sound(&usual);
    free_sound(&final_snd);
    if (audio_init) {
        sdl_quit_subsystem(SDL_INIT_AUDIO);
        audio_init = 0;
    }
    loaded = 0;
    plat_mutex_unlock(&snd_lock);
}
