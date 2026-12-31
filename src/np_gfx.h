#ifndef NP_GFX_H
#define NP_GFX_H

#include "np_types.h"

bool np_gfx_init(void);
void np_gfx_begin_frame(void);
void np_gfx_end_frame(void);

void np_gfx_clear(uint32_t col);
void np_gfx_rect(int x, int y, int w, int h, uint32_t col);
void np_gfx_round_rect(int x, int y, int w, int h, int radius, uint32_t col);
void np_gfx_round_rect_outline(int x, int y, int w, int h, int radius, int thickness, uint32_t col);
void np_gfx_round_rect_progress(int x, int y, int w, int h, int radius, int thickness,
                                float progress, float pulse_t, uint32_t col_start, uint32_t col_end);
void np_gfx_round_rect_glow_border(int x, int y, int w, int h, int radius, int thickness,
                                   float phase, uint32_t col_dim, uint32_t col_bright,
                                   uint32_t col_glow, float intensity);
void np_gfx_round_rect_ps5_focus(int x, int y, int w, int h, int radius, int thickness,
                                 float sweep_pos, float intensity);
void np_gfx_round_rect_sheen(int x, int y, int w, int h, int radius, float sweep_pos, uint8_t max_alpha);
void np_gfx_vgrad(int x, int y, int w, int h, uint32_t top_col, uint32_t bot_col);
void np_gfx_hgrad(int x, int y, int w, int h, uint32_t left_col, uint32_t right_col);
void np_gfx_round_rect_hgrad(int x, int y, int w, int h, int radius, uint32_t left_col, uint32_t right_col);
void np_gfx_round_rect_vgrad(int x, int y, int w, int h, int radius, uint32_t top_col, uint32_t bot_col);

/* Image loading & drawing */
bool np_img_load_file(const char *path, NpImage *out, int max_w, int max_h);
bool np_img_load_mem(const uint8_t *data, size_t len, NpImage *out, int max_w, int max_h);
bool np_img_load_file_into(const char *path, uint32_t *dst_buf, int dst_w, int dst_h);
bool np_img_load_mem_into(const uint8_t *data, size_t len, uint32_t *dst_buf, int dst_w, int dst_h);
void np_img_free(NpImage *img);
void np_gfx_blit_hero_bg(const uint32_t *hero_pixels, int h);
void np_gfx_blit_hero_bg_blend(const uint32_t *from_pixels, const uint32_t *to_pixels, int h, uint8_t alpha);
void np_gfx_bake_hero_vignette(uint32_t *hero_pixels, int h);
void *np_gfx_alloc_onion(size_t bytes);
void np_gfx_draw_img(const NpImage *img, int dx, int dy, int dw, int dh, uint8_t alpha);
void np_gfx_draw_img_rounded(const NpImage *img, int dx, int dy, int dw, int dh, int radius, uint8_t alpha);

/* Crisp FreeType text rendering */
int  np_text_measure(const char *text, int px_size, bool bold);
void np_text_draw(int x, int y, const char *text, int px_size, bool bold, uint32_t col);
void np_text_set_clip_x(int x0, int x1, int fade_px);
void np_text_draw_clipped(int x, int y, int max_w, const char *text, int px_size, bool bold, uint32_t col);
void np_text_draw_wrapped(int x, int y, int max_w, int max_lines, const char *text, int px_size, bool bold, uint32_t col);

/* PlayStation DualSense button pill */
int  np_gfx_measure_ps_btn(const char *symbol, const char *label);
void np_gfx_draw_ps_btn(int x, int y, const char *symbol, const char *label);

/* PS5 System Toast Notification */
void np_ps5_notify(const char *fmt, ...);

#endif /* NP_GFX_H */
