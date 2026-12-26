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
static volatile int g_bgm_vol_pct = 100;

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

    int32_t vol[8] = { 28000, 28000, 28000, 28000, 28000, 28000, 28000, 28000 };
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

        if (cur_buf && cur_pos < cur_len) {
            int rem = cur_len - cur_pos;
            int n = rem < NP_SFX_GRAIN ? rem : NP_SFX_GRAIN;
            memcpy(out, cur_buf + cur_pos, (size_t)n * sizeof(int16_t));
            if (n < NP_SFX_GRAIN) {
                memset(out + n, 0, (size_t)(NP_SFX_GRAIN - n) * sizeof(int16_t));
            }
            cur_pos += n;
            if (cur_pos >= cur_len) { cur_buf = NULL; cur_len = 0; }
            (void)sceAudioOutOutput(h, out);
        } else {
            /* Keep DualSense speaker idle with minimal CPU usage */
            usleep(4000);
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

    int32_t vol[8] = { 17000, 17000, 17000, 17000, 17000, 17000, 17000, 17000 };
    (void)sceAudioOutSetVolume(handle, 0x3, vol);

    int16_t mono[NP_AUDIO_GRAIN];
    int16_t stereo[NP_AUDIO_GRAIN * 2];
    int16_t silence[NP_AUDIO_GRAIN * 2];
    memset(silence, 0, sizeof(silence));

    for (;;) {
        int pct = g_muted ? 0 : g_bgm_vol_pct;
        if (pct <= 0) {
            (void)sceAudioOutOutput(handle, silence);
            continue;
        }
        size_t n = fread(mono, sizeof(int16_t), NP_AUDIO_GRAIN, fp);
        if (n < NP_AUDIO_GRAIN) {
            if (n == 0) { fseek(fp, 0, SEEK_SET); continue; }
            memset(mono + n, 0, (NP_AUDIO_GRAIN - n) * sizeof(int16_t));
            fseek(fp, 0, SEEK_SET);
        }
        for (int i = 0; i < NP_AUDIO_GRAIN; i++) {
            int32_t sample = ((int32_t)mono[i] * pct) / 100;
            stereo[i * 2 + 0] = (int16_t)sample;
            stereo[i * 2 + 1] = (int16_t)sample;
        }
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
