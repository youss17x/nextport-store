#include "np_pad.h"
#include <string.h>

typedef struct {
    uint32_t buttons;
    uint8_t lx, ly, rx, ry;
    uint8_t l2, r2;
    uint8_t pad_rest[120];
} ScePadDataRaw;

typedef struct {
    uint8_t r, g, b, reserved;
} ScePadLightBarParam;

typedef struct {
    uint8_t large_motor;
    uint8_t small_motor;
} ScePadVibrationParam;

extern int sceUserServiceInitialize(const void *param);
extern int sceUserServiceGetInitialUser(int32_t *user_id);
extern int scePadInit(void);
extern int scePadOpen(int32_t user_id, int32_t type, int32_t index, const void *param);
extern int scePadReadState(int32_t handle, ScePadDataRaw *data);
extern int scePadSetLightBar(int32_t handle, const ScePadLightBarParam *param);
extern int scePadSetVibrationMode(int32_t handle, int32_t mode);
extern int scePadSetVibration(int32_t handle, const ScePadVibrationParam *param);

#define NP_PAD_VIBRATION_MODE_COMPATIBLE 2

static int32_t g_pad_handle = -1;
static int g_rumble_frames = 0;
static uint8_t g_last_large = 0;
static uint8_t g_last_small = 0;

bool np_pad_init(void) {
    int32_t uid = 0x10000000;
    (void)sceUserServiceInitialize(NULL);
    (void)sceUserServiceGetInitialUser(&uid);
    (void)scePadInit();
    g_pad_handle = scePadOpen(uid, 0, 0, NULL);
    if (g_pad_handle < 0) {
        g_pad_handle = scePadOpen(0xFF, 0, 0, NULL);
    }
    if (g_pad_handle >= 0) {
        (void)scePadSetVibrationMode(g_pad_handle, NP_PAD_VIBRATION_MODE_COMPATIBLE);
        np_pad_set_lightbar(0, 195, 255); /* NextPort Signature Cyan */
        return true;
    }
    return false;
}

void np_pad_poll(NpPadState *st) {
    ScePadDataRaw raw;
    memset(&raw, 0, sizeof(raw));
    uint32_t cur = 0;

    if (g_pad_handle >= 0 && scePadReadState(g_pad_handle, &raw) == 0) {
        cur = raw.buttons;
        if (raw.lx < 64)  cur |= NP_BTN_LEFT;
        if (raw.lx > 192) cur |= NP_BTN_RIGHT;
        if (raw.ly < 64)  cur |= NP_BTN_UP;
        if (raw.ly > 192) cur |= NP_BTN_DOWN;
    }

    st->prev_buttons = st->buttons;
    st->buttons = cur;
    st->pressed = cur & ~st->prev_buttons;

    uint32_t nav = cur & (NP_BTN_LEFT | NP_BTN_RIGHT | NP_BTN_UP | NP_BTN_DOWN);
    st->repeated = st->pressed;
    if (nav != 0 && nav == st->repeat_mask) {
        st->repeat_frames++;
        if (st->repeat_frames > 18 && (st->repeat_frames % 5) == 0) {
            st->repeated |= nav;
        }
    } else {
        st->repeat_mask = nav;
        st->repeat_frames = 0;
    }
}

void np_pad_set_lightbar(uint8_t r, uint8_t g, uint8_t b) {
    if (g_pad_handle < 0) return;
    ScePadLightBarParam p = { r, g, b, 0 };
    (void)scePadSetLightBar(g_pad_handle, &p);
}

void np_pad_rumble_tick(uint8_t small_motor, uint8_t large_motor, int frames) {
    if (g_pad_handle < 0) return;
    ScePadVibrationParam v = { large_motor, small_motor };
    (void)scePadSetVibration(g_pad_handle, &v);
    g_last_large = large_motor;
    g_last_small = small_motor;
    g_rumble_frames = frames;
}

void np_pad_update_rumble(void) {
    if (g_rumble_frames > 0) {
        g_rumble_frames--;
        if (g_rumble_frames == 0 && g_pad_handle >= 0) {
            ScePadVibrationParam v = { 0, 0 };
            (void)scePadSetVibration(g_pad_handle, &v);
            g_last_large = 0;
            g_last_small = 0;
        }
    }
}

void np_pad_set_music_haptics(float bass, float high, int strength_pct) {
    if (g_pad_handle < 0 || g_rumble_frames > 0) return;
    uint8_t large = 0, small = 0;
    if (strength_pct > 0) {
        /* Ultra-light whisper tap on real bass kicks only (0 between beats, max 16/255 on peak kick) */
        int lv = (bass > 0.06f) ? (int)((6.0f + bass * 10.0f) + 0.5f) : 0;
        int sv = (high > 0.06f) ? (int)((3.0f + high * 5.0f) + 0.5f) : 0;
        if (lv > 16) lv = 16;
        if (sv > 8)  sv = 8;
        large = (uint8_t)lv;
        small = (uint8_t)sv;
    }
    if (large != g_last_large || small != g_last_small) {
        ScePadVibrationParam v = { large, small };
        (void)scePadSetVibration(g_pad_handle, &v);
        g_last_large = large;
        g_last_small = small;
    }
}
