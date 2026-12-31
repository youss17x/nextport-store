#ifndef NP_PAD_H
#define NP_PAD_H

#include <stdint.h>
#include <stdbool.h>

enum {
    NP_BTN_L3       = (1u << 1),
    NP_BTN_R3       = (1u << 2),
    NP_BTN_OPTIONS  = (1u << 3),
    NP_BTN_UP       = (1u << 4),
    NP_BTN_RIGHT    = (1u << 5),
    NP_BTN_DOWN     = (1u << 6),
    NP_BTN_LEFT     = (1u << 7),
    NP_BTN_L2       = (1u << 8),
    NP_BTN_R2       = (1u << 9),
    NP_BTN_L1       = (1u << 10),
    NP_BTN_R1       = (1u << 11),
    NP_BTN_TRIANGLE = (1u << 12),
    NP_BTN_CIRCLE   = (1u << 13),
    NP_BTN_CROSS    = (1u << 14),
    NP_BTN_SQUARE   = (1u << 15),
    NP_BTN_TOUCHPAD = (1u << 20)
};

typedef struct {
    uint32_t buttons;
    uint32_t prev_buttons;
    uint32_t pressed;
    uint32_t repeated;
    int repeat_frames;
    uint32_t repeat_mask;
} NpPadState;

bool np_pad_init(void);
void np_pad_poll(NpPadState *st);
void np_pad_set_lightbar(uint8_t r, uint8_t g, uint8_t b);
void np_pad_rumble_tick(uint8_t small_motor, uint8_t large_motor, int frames);
void np_pad_update_rumble(void);
void np_pad_set_music_haptics(float bass, float high, int strength_pct);

#endif /* NP_PAD_H */
