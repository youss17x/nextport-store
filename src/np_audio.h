#ifndef NP_AUDIO_H
#define NP_AUDIO_H

#include <stdbool.h>

typedef enum {
    NP_SFX_NONE = 0,
    NP_SFX_MOVE,
    NP_SFX_SELECT,
    NP_SFX_BACK,
    NP_SFX_INSTALL,
    NP_SFX_ERROR
} NpSfx;

bool np_audio_start(const char *pcm_path);
void np_audio_set_muted(bool muted);
bool np_audio_is_muted(void);
void np_audio_set_volume(int percent); /* 0, 25, 50, 75, 100 */
int  np_audio_get_volume(void);
void np_audio_set_padspk_bgm(bool enabled);
void np_audio_get_haptics(float *out_bass, float *out_high);
void np_audio_play_sfx(NpSfx sfx);

#endif /* NP_AUDIO_H */
