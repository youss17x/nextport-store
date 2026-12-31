#include "np_audio.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <pthread.h>
#include <unistd.h>

extern int sceAudioOutInit(void);
extern int sceAudioOutOpen(int32_t user_id, int32_t type, int32_t index,
                           uint32_t len, uint32_t freq, uint32_t param);
extern int sceAudioOutOutput(int32_t handle, const void *ptr);
extern int sceAudioOutSetVolume(int32_t handle, uint32_t flag, int32_t *vol);
extern int sceUserServiceGetInitialUser(int32_t *user_id);

#define NP_AUDIO_GRAIN 512
#define NP_SFX_GRAIN   256
#define NP_SFX_MAX_SAMPLES 8192

#define SCE_AUDIO_OUT_PORT_TYPE_MAIN   0
#define SCE_AUDIO_OUT_PORT_TYPE_PADSPK 4

static char g_bgm_path[256];
static volatile bool g_muted = false;
static volatile bool g_padspk_bgm_enabled = true;
static volatile int g_bgm_vol_pct = 100;
static volatile float g_haptic_bass = 0.0f;
static volatile float g_haptic_high = 0.0f;

void np_audio_set_padspk_bgm(bool enabled) {
    g_padspk_bgm_enabled = enabled;
}

void np_audio_get_haptics(float *out_bass, float *out_high) {
    if (out_bass) *out_bass = g_haptic_bass;
    if (out_high) *out_high = g_haptic_high;
}

/* Pre-synthesized crystalline PS5 UI SFX buffers (48 kHz mono S16) */
static int16_t g_sfx_move[2400];
static int     g_sfx_move_len = 0;
static int16_t g_sfx_select[4400];
static int     g_sfx_select_len = 0;
static int16_t g_sfx_back[3200];
static int     g_sfx_back_len = 0;
static int16_t g_sfx_install[7600];
static int     g_sfx_install_len = 0;
static int16_t g_sfx_error[4200];
static int     g_sfx_error_len = 0;

static volatile int g_pending_sfx = NP_SFX_NONE;

/* Lock-free mono 48 kHz ring buffer streaming faded BGM into the DualSense built-in speaker */
#define NP_PADSPK_RING_SZ 8192
static int16_t           g_padspk_ring[NP_PADSPK_RING_SZ];
static volatile uint32_t g_padspk_wpos = 0;
static volatile uint32_t g_padspk_rpos = 0;

void np_audio_set_muted(bool muted) { g_muted = muted; }
bool np_audio_is_muted(void) { return g_muted || g_bgm_vol_pct <= 0; }

void np_audio_set_volume(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    g_bgm_vol_pct = percent;
    g_muted = (percent == 0);
}

int np_audio_get_volume(void) {
    return g_muted ? 0 : g_bgm_vol_pct;
}

void np_audio_play_sfx(NpSfx sfx) {
    if (sfx != NP_SFX_NONE) {
        g_pending_sfx = (int)sfx;
    }
}

static float soft_decay(float u) {
    if (u <= 0.0f) return 1.0f;
    if (u >= 1.0f) return 0.0f;
    float d = 1.0f - u;
    return d * d * d;
}

static void synth_ui_sfx(void) {
    const float sr = 48000.0f;
    const float two_pi = 6.2831853f;

    /* 1. MOVE: crisp 45ms crystalline PS5 navigation tick */
    g_sfx_move_len = 2160;
    float phase = 0.0f;
    for (int i = 0; i < g_sfx_move_len; i++) {
        float u = (float)i / (float)g_sfx_move_len;
        float env = soft_decay(u) * (i < 48 ? (float)i / 48.0f : 1.0f);
        float freq = 1220.0f + 340.0f * u;
        phase += two_pi * freq / sr;
        float s = (0.72f * sinf(phase) + 0.28f * sinf(phase * 2.0f)) * env * 13500.0f;
        g_sfx_move[i] = (int16_t)s;
    }

    /* 2. SELECT: warm 88ms Sony two-tone crystalline confirm chime */
    g_sfx_select_len = 4224;
    float p1 = 0.0f, p2 = 0.0f;
    for (int i = 0; i < g_sfx_select_len; i++) {
        float t = (float)i / sr;
        float env1 = soft_decay(t / 0.075f) * (i < 60 ? (float)i / 60.0f : 1.0f);
        float env2 = (t > 0.018f) ? soft_decay((t - 0.018f) / 0.070f) : 0.0f;
        p1 += two_pi * 880.0f / sr;
        p2 += two_pi * 1318.5f / sr;
        float s = (sinf(p1) * env1 * 0.65f + sinf(p2) * env2 * 0.75f) * 15000.0f;
        g_sfx_select[i] = (int16_t)s;
    }

    /* 3. BACK: gentle 64ms descending chime */
    g_sfx_back_len = 3072;
    phase = 0.0f;
    for (int i = 0; i < g_sfx_back_len; i++) {
        float u = (float)i / (float)g_sfx_back_len;
        float env = soft_decay(u) * (i < 48 ? (float)i / 48.0f : 1.0f);
        float freq = 860.0f - 290.0f * u;
        phase += two_pi * freq / sr;
        float s = sinf(phase) * env * 13000.0f;
        g_sfx_back[i] = (int16_t)s;
    }

    /* 4. INSTALL: celebratory 155ms 3-note ascending PS5 chord */
    g_sfx_install_len = 7440;
    float pa = 0.0f, pb = 0.0f, pc = 0.0f;
    for (int i = 0; i < g_sfx_install_len; i++) {
        float t = (float)i / sr;
        float ea = soft_decay(t / 0.110f) * (i < 64 ? (float)i / 64.0f : 1.0f);
        float eb = (t > 0.032f) ? soft_decay((t - 0.032f) / 0.110f) : 0.0f;
        float ec = (t > 0.064f) ? soft_decay((t - 0.064f) / 0.095f) : 0.0f;
        pa += two_pi * 659.25f / sr;
        pb += two_pi * 880.0f / sr;
        pc += two_pi * 1318.5f / sr;
        float s = (sinf(pa) * ea * 0.50f + sinf(pb) * eb * 0.55f + sinf(pc) * ec * 0.65f) * 15500.0f;
        g_sfx_install[i] = (int16_t)s;
    }

    /* 5. ERROR: soft 85ms low double-tap */
    g_sfx_error_len = 4080;
    phase = 0.0f;
    for (int i = 0; i < g_sfx_error_len; i++) {
        float t = (float)i / sr;
        float e1 = soft_decay(t / 0.040f);
        float e2 = (t > 0.042f) ? soft_decay((t - 0.042f) / 0.043f) : 0.0f;
        phase += two_pi * 310.0f / sr;
        float s = sinf(phase) * (e1 + e2) * 13000.0f;
        g_sfx_error[i] = (int16_t)s;
    }
}

static int32_t g_audio_uid = 0x10000000;

static void *padspk_thread_main(void *arg) {
    (void)arg;
    /* Open DualSense built-in speaker (PORT_TYPE_PADSPK = 4, S16_MONO = 0, 48 kHz) */
    int32_t h = sceAudioOutOpen(g_audio_uid, SCE_AUDIO_OUT_PORT_TYPE_PADSPK, 0, NP_SFX_GRAIN, 48000, 0);
    if (h < 0) return NULL;

    int32_t vol[8] = { 16000, 16000, 16000, 16000, 16000, 16000, 16000, 16000 };
    (void)sceAudioOutSetVolume(h, 0x1, vol);

    const int16_t *cur_buf = NULL;
    int cur_len = 0;
    int cur_pos = 0;
    int16_t out[NP_SFX_GRAIN];

    for (;;) {
        int req = g_pending_sfx;
        if (req != NP_SFX_NONE) {
            g_pending_sfx = NP_SFX_NONE;
            cur_pos = 0;
            switch ((NpSfx)req) {
                case NP_SFX_MOVE:    cur_buf = g_sfx_move;    cur_len = g_sfx_move_len;    break;
                case NP_SFX_SELECT:  cur_buf = g_sfx_select;  cur_len = g_sfx_select_len;  break;
                case NP_SFX_BACK:    cur_buf = g_sfx_back;    cur_len = g_sfx_back_len;    break;
                case NP_SFX_INSTALL: cur_buf = g_sfx_install; cur_len = g_sfx_install_len; break;
                case NP_SFX_ERROR:   cur_buf = g_sfx_error;   cur_len = g_sfx_error_len;   break;
                default:             cur_buf = NULL;          cur_len = 0;                 break;
            }
        }

        uint32_t avail = g_padspk_wpos - g_padspk_rpos;
        bool has_bgm = (g_padspk_bgm_enabled && !g_muted && g_bgm_vol_pct > 0 && avail >= NP_SFX_GRAIN);
        bool has_sfx = (cur_buf && cur_pos < cur_len);

        if (has_bgm || has_sfx) {
            /* Keep ring buffer tightly synced to TV audio (never lag > 40ms) */
            if (avail > NP_SFX_GRAIN * 4u) {
                g_padspk_rpos = g_padspk_wpos - NP_SFX_GRAIN;
            }
            for (int i = 0; i < NP_SFX_GRAIN; i++) {
                int32_t mix = 0;
                if (has_bgm) {
                    int16_t bs = g_padspk_ring[g_padspk_rpos & (NP_PADSPK_RING_SZ - 1u)];
                    g_padspk_rpos++;
                    mix += (bs * 14) / 100; /* cozy, whisper-soft ambient BGM in DualSense speaker */
                }
                if (has_sfx && cur_pos < cur_len) {
                    mix += cur_buf[cur_pos++];
                }
                if (mix > 32767) mix = 32767;
                if (mix < -32768) mix = -32768;
                out[i] = (int16_t)mix;
            }
            if (cur_buf && cur_pos >= cur_len) { cur_buf = NULL; cur_len = 0; }
            (void)sceAudioOutOutput(h, out);
        } else {
            usleep(3000);
        }
    }
    return NULL;
}

static void *audio_thread_main(void *arg) {
    (void)arg;
    FILE *fp = fopen(g_bgm_path, "rb");
    if (!fp) return NULL;

    int32_t handle = sceAudioOutOpen(g_audio_uid, SCE_AUDIO_OUT_PORT_TYPE_MAIN, 0, NP_AUDIO_GRAIN, 48000, 1);
    if (handle < 0) handle = sceAudioOutOpen(0xFF, SCE_AUDIO_OUT_PORT_TYPE_MAIN, 0, NP_AUDIO_GRAIN, 48000, 1);
    if (handle < 0) {
        fclose(fp);
        return NULL;
    }

    int32_t vol[8] = { 28000, 28000, 28000, 28000, 28000, 28000, 28000, 28000 };
    (void)sceAudioOutSetVolume(handle, 0x3, vol);

    int16_t mono[NP_AUDIO_GRAIN];
    int16_t stereo[NP_AUDIO_GRAIN * 2];
    int16_t silence[NP_AUDIO_GRAIN * 2];
    memset(silence, 0, sizeof(silence));

    /* Gentle 5.0-second fade-in at 48 kHz (240,000 samples) + dynamic-variance 95 Hz sub-bass beat detector */
    const uint32_t fade_total = 48000u * 5u;
    uint32_t fade_pos = 0;
    bool was_muted = false;
    float lp1 = 0.0f;
    float lp2 = 0.0f;
    float hist[32];
    for (int k = 0; k < 32; k++) hist[k] = 0.015f;
    int   hist_idx = 0;
    float prev_bass = 0.0f;
    float beat_pulse = 0.0f;
    float shimmer_pulse = 0.0f;
    int   beat_cooldown = 0;

    for (;;) {
        int pct = g_muted ? 0 : g_bgm_vol_pct;
        if (pct <= 0) {
            was_muted = true;
            beat_pulse = 0.0f;
            shimmer_pulse = 0.0f;
            beat_cooldown = 0;
            g_haptic_bass = 0.0f;
            g_haptic_high = 0.0f;
            (void)sceAudioOutOutput(handle, silence);
            continue;
        }
        if (was_muted) {
            /* Soft 1.0s fade-in when unmuting so audio never pops */
            was_muted = false;
            if (fade_pos > fade_total - 48000u) fade_pos = fade_total - 48000u;
        }
        size_t n = fread(mono, sizeof(int16_t), NP_AUDIO_GRAIN, fp);
        if (n < NP_AUDIO_GRAIN) {
            if (n == 0) { fseek(fp, 0, SEEK_SET); continue; }
            memset(mono + n, 0, (NP_AUDIO_GRAIN - n) * sizeof(int16_t));
            fseek(fp, 0, SEEK_SET);
        }

        float sum_bass = 0.0f;
        const float vol_scale = (float)pct * 0.01f;

        for (int i = 0; i < NP_AUDIO_GRAIN; i++) {
            float fade_gain = 1.0f;
            if (fade_pos < fade_total) {
                float u = (float)fade_pos / (float)fade_total;
                fade_gain = 0.12f + 0.88f * u; /* audible gentle 5-second rise */
                fade_pos++;
            }
            float s_f = (float)mono[i] * vol_scale * fade_gain;
            int32_t sample = (int32_t)s_f;
            if (sample > 32767) sample = 32767;
            if (sample < -32768) sample = -32768;
            stereo[i * 2 + 0] = (int16_t)sample;
            stereo[i * 2 + 1] = (int16_t)sample;
            g_padspk_ring[g_padspk_wpos & (NP_PADSPK_RING_SZ - 1u)] = (int16_t)sample;
            g_padspk_wpos++;

            /* 2-pole ~95 Hz low-pass isolates pure kick drum sub-bass (rejects vocals, synth pads, hi-hats) */
            float norm = s_f * (1.0f / 32768.0f);
            lp1 += 0.012f * (norm - lp1);
            lp2 += 0.012f * (lp1 - lp2);
            sum_bass += lp2 * lp2;
        }

        /* Pro dynamic-variance beat detector (32-grain ~340ms sliding window mean + 1.45*stddev) */
        float bass_e = sqrtf(sum_bass / (float)NP_AUDIO_GRAIN);
        float mean = 0.0f;
        for (int k = 0; k < 32; k++) mean += hist[k];
        mean *= (1.0f / 32.0f);
        float var = 0.0f;
        for (int k = 0; k < 32; k++) {
            float d = hist[k] - mean;
            var += d * d;
        }
        float std = sqrtf(var * (1.0f / 32.0f));
        hist[hist_idx] = bass_e;
        hist_idx = (hist_idx + 1) & 31;

        if (beat_cooldown > 0) beat_cooldown--;

        float dyn_thresh = mean + std * 1.45f;
        if (dyn_thresh < mean * 1.38f) dyn_thresh = mean * 1.38f;
        if (dyn_thresh < 0.016f) dyn_thresh = 0.016f;

        if (beat_cooldown == 0 && bass_e > prev_bass * 1.14f && bass_e > dyn_thresh) {
            float hit = (bass_e - mean) * 20.0f;
            if (hit > 1.0f) hit = 1.0f;
            if (hit > 0.18f) {
                beat_pulse = hit;
                shimmer_pulse = hit * 0.45f;
                beat_cooldown = 24; /* ~256ms refractory period: clean 1-to-1 sync with real kick drums */
            }
        } else {
            beat_pulse *= 0.65f;     /* crisp ~40ms pillowy tap decay back to 0 */
            shimmer_pulse *= 0.60f;
            if (beat_pulse < 0.06f) beat_pulse = 0.0f;
            if (shimmer_pulse < 0.06f) shimmer_pulse = 0.0f;
        }
        prev_bass = bass_e;

        g_haptic_bass = beat_pulse;
        g_haptic_high = shimmer_pulse;

        if (sceAudioOutOutput(handle, stereo) < 0) usleep(10000);
    }

    fclose(fp);
    return NULL;
}

bool np_audio_start(const char *pcm_path) {
    synth_ui_sfx();
    (void)sceAudioOutInit();
    g_audio_uid = 0x10000000;
    (void)sceUserServiceGetInitialUser(&g_audio_uid);

    /* Start DualSense controller speaker UI SFX thread */
    pthread_t sfx_th;
    if (pthread_create(&sfx_th, NULL, padspk_thread_main, NULL) == 0) {
        pthread_detach(sfx_th);
    }

    if (!pcm_path || !*pcm_path) return false;
    strncpy(g_bgm_path, pcm_path, sizeof(g_bgm_path) - 1);
    g_bgm_path[sizeof(g_bgm_path) - 1] = '\0';

    pthread_t th;
    if (pthread_create(&th, NULL, audio_thread_main, NULL) != 0) return false;
    pthread_detach(th);
    return true;
}
