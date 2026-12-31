#include "np_gfx.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>

/* Dedicated 64 MB DirectMemory scratch arena for stb_image so full-HD/4K decoding never hits libc heap OOM */
static uint8_t *g_stbi_arena = NULL;
static size_t g_stbi_arena_size = 0;
static size_t g_stbi_arena_off = 0;

static void *np_stbi_malloc(size_t sz) {
    if (!g_stbi_arena) return malloc(sz);
    size_t need = ((sz + 15u) & ~(size_t)15u) + 16u;
    if (need < sz || g_stbi_arena_off + need > g_stbi_arena_size) return NULL;
    uint8_t *base = g_stbi_arena + g_stbi_arena_off;
    g_stbi_arena_off += need;
    *(size_t *)base = sz;
    return base + 16;
}

static void *np_stbi_realloc(void *p, size_t newsz) {
    if (!g_stbi_arena) return realloc(p, newsz);
    if (!p) return np_stbi_malloc(newsz);
    size_t oldsz = *(size_t *)((uint8_t *)p - 16);
    if (newsz <= oldsz) return p;
    void *np = np_stbi_malloc(newsz);
    if (np) memcpy(np, p, oldsz);
    return np;
}

static void np_stbi_free(void *p) {
    if (!g_stbi_arena) free(p);
}

static void np_stbi_reset(void) {
    g_stbi_arena_off = 0;
}

#define STB_IMAGE_IMPLEMENTATION
#define STBI_MALLOC(sz)        np_stbi_malloc(sz)
#define STBI_REALLOC(p, newsz) np_stbi_realloc(p, newsz)
#define STBI_FREE(p)           np_stbi_free(p)
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_ASSERT(x) ((void)(x))
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "stb_image.h"

#include <ft2build.h>
#include FT_FREETYPE_H

/* PS5 VideoOut + Direct Memory + Notification externs */
extern size_t sceKernelGetDirectMemorySize(void);
extern int sceKernelAllocateDirectMemory(int64_t search_start, int64_t search_end,
                                         size_t length, size_t alignment, int memory_type,
                                         int64_t *physical_address);
extern int sceKernelMapDirectMemory(void **address, size_t length, int protection, int flags,
                                    int64_t physical_address, size_t alignment);
extern int sceKernelSendNotificationRequest(uint32_t device, void *request, size_t size, int blocking);
extern int sceSystemServiceHideSplashScreen(void);

typedef struct {
    void *data;
    void *metadata;
    void *reserved0;
    void *reserved1;
} VideoBuffer;

typedef struct {
    uint8_t reserved[80];
} VideoAttribute;

extern int sceVideoOutOpen(int32_t user_id, int32_t bus_type, int32_t index, const void *param);
extern int sceVideoOutSetFlipRate(int32_t handle, int32_t rate);
extern void sceVideoOutSetBufferAttribute2(VideoAttribute *attribute, uint64_t pixel_format,
                                           uint32_t tiling_mode, uint32_t width, uint32_t height,
                                           uint64_t option, uint32_t dcc_control, uint64_t dcc_clear_color);
extern int sceVideoOutRegisterBuffers2(int32_t handle, int32_t set_index, int32_t buffer_index_start,
                                       VideoBuffer *buffers, int32_t buffer_count,
                                       VideoAttribute *attribute, int32_t category, void *option);
extern int sceVideoOutSubmitFlip(int32_t handle, int32_t buffer_index, uint32_t flip_mode, int64_t flip_arg);
extern int sceVideoOutWaitVblank(int32_t handle);

static int32_t g_video_handle = -1;
static uint32_t *g_fb[2] = { NULL, NULL };
static uint32_t g_backbuf_storage[NP_SCREEN_W * NP_SCREEN_H];
static uint32_t *g_backbuf = g_backbuf_storage;
static int g_cur_fb = 0;
static int64_t g_flip_arg = 1;

/* FreeType state + Unicode glyph cache (Poppins Latin + Inter Cyrillic/Ext + NotoSansArabic) */
static FT_Library g_ft_lib = NULL;
static FT_Face g_ft_reg = NULL;
static FT_Face g_ft_bold = NULL;
static FT_Face g_ft_ext_reg = NULL;
static FT_Face g_ft_ext_bold = NULL;
static FT_Face g_ft_ar_reg = NULL;
static FT_Face g_ft_ar_bold = NULL;

#define GLYPH_CACHE_CAP 1024
typedef struct {
    uint64_t key; /* (bold << 32) | (size << 24) | codepoint */
    int w, h;
    int left, top;
    int adv;
    uint8_t *alpha;
} CachedGlyph;

static CachedGlyph g_glyphs[GLYPH_CACHE_CAP];
static int g_glyph_count = 0;

/* Pre-rendered 4x-supersampled DualSense PNG button icons */
static NpImage g_ico_x, g_ico_o, g_ico_sqr, g_ico_tri, g_ico_l1, g_ico_r1, g_ico_l2, g_ico_r2, g_ico_opt;

static inline uint32_t blend_pixel(uint32_t dst, uint32_t src) {
    uint32_t sa = src >> 24;
    if (sa == 0) return dst;
    if (sa == 255) return src;
    uint32_t a = sa + 1;
    uint32_t inv = 256 - a;
    uint32_t r = (((src & 0xFF) * a) + ((dst & 0xFF) * inv)) >> 8;
    uint32_t g = ((((src >> 8) & 0xFF) * a) + (((dst >> 8) & 0xFF) * inv)) >> 8;
    uint32_t b = ((((src >> 16) & 0xFF) * a) + (((dst >> 16) & 0xFF) * inv)) >> 8;
    return 0xFF000000u | (b << 16) | (g << 8) | r;
}

/* Bilinear sample helper for silky-smooth anti-aliased covers & icons */
static inline uint32_t sample_bilinear(const NpImage *img, float fx, float fy) {
    int x0 = (int)fx;
    int y0 = (int)fy;
    int x1 = x0 + 1 < img->w ? x0 + 1 : img->w - 1;
    int y1 = y0 + 1 < img->h ? y0 + 1 : img->h - 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    int wx = (int)((fx - (float)x0) * 256.0f);
    int wy = (int)((fy - (float)y0) * 256.0f);
    int ix = 256 - wx, iy = 256 - wy;

    uint32_t c00 = img->pixels[y0 * img->w + x0];
    uint32_t c10 = img->pixels[y0 * img->w + x1];
    uint32_t c01 = img->pixels[y1 * img->w + x0];
    uint32_t c11 = img->pixels[y1 * img->w + x1];

    uint32_t w00 = (uint32_t)(ix * iy);
    uint32_t w10 = (uint32_t)(wx * iy);
    uint32_t w01 = (uint32_t)(ix * wy);
    uint32_t w11 = (uint32_t)(wx * wy);

    uint32_t r = ((c00 & 0xFF) * w00 + (c10 & 0xFF) * w10 + (c01 & 0xFF) * w01 + (c11 & 0xFF) * w11) >> 16;
    uint32_t g = (((c00 >> 8) & 0xFF) * w00 + ((c10 >> 8) & 0xFF) * w10 + ((c01 >> 8) & 0xFF) * w01 + ((c11 >> 8) & 0xFF) * w11) >> 16;
    uint32_t b = (((c00 >> 16) & 0xFF) * w00 + ((c10 >> 16) & 0xFF) * w10 + ((c01 >> 16) & 0xFF) * w01 + ((c11 >> 16) & 0xFF) * w11) >> 16;
    uint32_t a = (((c00 >> 24) & 0xFF) * w00 + ((c10 >> 24) & 0xFF) * w10 + ((c01 >> 24) & 0xFF) * w01 + ((c11 >> 24) & 0xFF) * w11) >> 16;
    return (a << 24) | (b << 16) | (g << 8) | r;
}

static inline void __attribute__((unused)) put_pixel_blend(int x, int y, uint32_t col) {
    if ((unsigned)x >= NP_SCREEN_W || (unsigned)y >= NP_SCREEN_H) return;
    uint32_t *p = &g_backbuf[y * NP_SCREEN_W + x];
    *p = blend_pixel(*p, col);
}

static void init_tile_tables(void);

bool np_gfx_init(void) {
    const size_t frame_bytes = 0x1000000; /* 16 MB aligned */
    const size_t mem_bytes = frame_bytes * 2;
    const size_t align = 0x200000;
    int64_t phys = 0;
    void *mapped = NULL;

    size_t dmem_size = sceKernelGetDirectMemorySize();
    if (sceKernelAllocateDirectMemory(0, (int64_t)dmem_size, mem_bytes, align, 3, &phys) < 0)
        return false;
    if (sceKernelMapDirectMemory(&mapped, mem_bytes, 0x33, 0, phys, align) < 0)
        return false;

    g_fb[0] = (uint32_t *)mapped;
    g_fb[1] = (uint32_t *)((uint8_t *)mapped + frame_bytes);

    /* Allocate 64 MB WB_ONION (type 0 = full CPU L1/L2/L3 cached RAM!) for blazing-fast stb_image decoding */
    const size_t stbi_bytes = 0x4000000;
    int64_t stbi_phys = 0;
    void *stbi_mapped = NULL;
    if (sceKernelAllocateDirectMemory(0, (int64_t)dmem_size, stbi_bytes, align, 0, &stbi_phys) == 0 &&
        sceKernelMapDirectMemory(&stbi_mapped, stbi_bytes, 0x03, 0, stbi_phys, align) == 0) {
        g_stbi_arena = (uint8_t *)stbi_mapped;
        g_stbi_arena_size = stbi_bytes;
        g_stbi_arena_off = 0;
    }

    memset(g_backbuf, 0, sizeof(g_backbuf_storage));
    init_tile_tables();

    (void)sceSystemServiceHideSplashScreen();

    g_video_handle = sceVideoOutOpen(0xFF, 0, 0, NULL);
    if (g_video_handle < 0) return false;
    (void)sceVideoOutSetFlipRate(g_video_handle, 0);

    VideoAttribute attr;
    memset(&attr, 0, sizeof(attr));
    sceVideoOutSetBufferAttribute2(&attr, UINT64_C(0x8000000022000000), 0,
                                   NP_SCREEN_W, NP_SCREEN_H, 0, 0, 0);

    VideoBuffer bufs[2];
    memset(bufs, 0, sizeof(bufs));
    bufs[0].data = g_fb[0];
    bufs[1].data = g_fb[1];
    if (sceVideoOutRegisterBuffers2(g_video_handle, 0, 0, bufs, 2, &attr, 0, NULL) < 0)
        return false;

    /* Initialize FreeType with open-source Poppins (OFL) geometric sans-serif */
    if (FT_Init_FreeType(&g_ft_lib) == 0) {
        if (FT_New_Face(g_ft_lib, "/app0/assets/Poppins-Medium.ttf", 0, &g_ft_reg) != 0) {
            if (FT_New_Face(g_ft_lib, "/app0/assets/Inter-SemiBold.ttf", 0, &g_ft_reg) != 0)
                g_ft_reg = NULL;
        }
        if (FT_New_Face(g_ft_lib, "/app0/assets/Poppins-Bold.ttf", 0, &g_ft_bold) != 0) {
            if (FT_New_Face(g_ft_lib, "/app0/assets/InterDisplay-Bold.ttf", 0, &g_ft_bold) != 0)
                g_ft_bold = g_ft_reg;
        }
        if (FT_New_Face(g_ft_lib, "/app0/assets/Inter-SemiBold.ttf", 0, &g_ft_ext_reg) != 0)
            g_ft_ext_reg = g_ft_reg;
        if (FT_New_Face(g_ft_lib, "/app0/assets/InterDisplay-Bold.ttf", 0, &g_ft_ext_bold) != 0)
            g_ft_ext_bold = g_ft_ext_reg;
        if (FT_New_Face(g_ft_lib, "/app0/assets/Arabic-Medium.ttf", 0, &g_ft_ar_reg) != 0)
            g_ft_ar_reg = NULL;
        if (FT_New_Face(g_ft_lib, "/app0/assets/Arabic-Bold.ttf", 0, &g_ft_ar_bold) != 0)
            g_ft_ar_bold = g_ft_ar_reg;
    }

    /* Load studio-grade 4x-supersampled DualSense PNG button icons */
    np_img_load_file("/app0/assets/icons/btn_x.png",   &g_ico_x,   0, 0);
    np_img_load_file("/app0/assets/icons/btn_o.png",   &g_ico_o,   0, 0);
    np_img_load_file("/app0/assets/icons/btn_sqr.png", &g_ico_sqr, 0, 0);
    np_img_load_file("/app0/assets/icons/btn_tri.png", &g_ico_tri, 0, 0);
    np_img_load_file("/app0/assets/icons/btn_l1.png",  &g_ico_l1,  0, 0);
    np_img_load_file("/app0/assets/icons/btn_r1.png",  &g_ico_r1,  0, 0);
    np_img_load_file("/app0/assets/icons/btn_l2.png",  &g_ico_l2,  0, 0);
    np_img_load_file("/app0/assets/icons/btn_r2.png",  &g_ico_r2,  0, 0);
    np_img_load_file("/app0/assets/icons/btn_opt.png", &g_ico_opt, 0, 0);
    return true;
}

void np_gfx_begin_frame(void) {
    /* nothing needed; we render into cached g_backbuf */
}

static uint32_t g_tile_y_block[NP_SCREEN_H];
static uint32_t g_tile_y_off[NP_SCREEN_H];
static uint32_t g_tile_x_block[NP_SCREEN_W / 4];
static uint32_t g_tile_x_off[NP_SCREEN_W / 4];

static void init_tile_tables(void) {
    const uint32_t blocks_per_row = (NP_SCREEN_W + 127u) >> 7;
    for (unsigned y = 0; y < NP_SCREEN_H; y++) {
        g_tile_y_block[y] = ((y >> 7) * blocks_per_row) << 14; /* in uint32_t units (16-2) */
        g_tile_y_off[y] = (((y << 4) & 0x70u) ^ ((y << 5) & 0xf00u) ^
                           ((y << 9) & 0x1000u) ^ ((y << 8) & 0x4000u)) >> 2;
    }
    for (unsigned x4 = 0; x4 < NP_SCREEN_W / 4; x4++) {
        unsigned x = x4 * 4;
        g_tile_x_block[x4] = (x >> 7) << 14;
        g_tile_x_off[x4] = (((x << 5) & 0x380u) ^ ((x << 4) & 0x400u) ^
                            ((x << 6) & 0x800u) ^ ((x << 9) & 0xa000u)) >> 2;
    }
}

void np_gfx_end_frame(void) {
    uint32_t *dst = g_fb[g_cur_fb];
    const uint32_t *src = g_backbuf;
    for (unsigned y = 0; y < NP_SCREEN_H; y++) {
        uint32_t yb = g_tile_y_block[y];
        uint32_t yo = g_tile_y_off[y];
        const uint32_t *srow = src + y * NP_SCREEN_W;
        for (unsigned x4 = 0; x4 < NP_SCREEN_W / 4; x4++) {
            uint32_t idx = yb + g_tile_x_block[x4] + (yo ^ g_tile_x_off[x4]);
            dst[idx + 0] = srow[x4 * 4 + 0];
            dst[idx + 1] = srow[x4 * 4 + 1];
            dst[idx + 2] = srow[x4 * 4 + 2];
            dst[idx + 3] = srow[x4 * 4 + 3];
        }
    }
    __asm__ volatile("sfence" ::: "memory");
    (void)sceVideoOutSubmitFlip(g_video_handle, g_cur_fb, 1, g_flip_arg++);
    (void)sceVideoOutWaitVblank(g_video_handle);
    g_cur_fb ^= 1;
}

void np_gfx_clear(uint32_t col) {
    size_t n = (size_t)NP_SCREEN_W * NP_SCREEN_H;
    for (size_t i = 0; i < n; i++) g_backbuf[i] = col;
}

void np_gfx_rect(int x, int y, int w, int h, uint32_t col) {
    if (w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > NP_SCREEN_W ? NP_SCREEN_W : x + w;
    int y1 = y + h > NP_SCREEN_H ? NP_SCREEN_H : y + h;
    uint32_t a = (col >> 24) & 0xFF;
    if (a == 0) return;
    if (a == 255) {
        for (int yy = y0; yy < y1; yy++) {
            uint32_t *row = &g_backbuf[yy * NP_SCREEN_W];
            for (int xx = x0; xx < x1; xx++) row[xx] = col;
        }
    } else {
        for (int yy = y0; yy < y1; yy++) {
            uint32_t *row = &g_backbuf[yy * NP_SCREEN_W];
            for (int xx = x0; xx < x1; xx++) row[xx] = blend_pixel(row[xx], col);
        }
    }
}

void np_gfx_round_rect(int x, int y, int w, int h, int radius, uint32_t col) {
    if (w <= 0 || h <= 0) return;
    if (radius <= 0) { np_gfx_rect(x, y, w, h, col); return; }
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;

    uint32_t base_a = (col >> 24) & 0xFF;
    if (base_a == 0) return;
    uint32_t rgb = col & 0x00FFFFFFu;

    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > NP_SCREEN_W ? NP_SCREEN_W : x + w;
    int y1 = y + h > NP_SCREEN_H ? NP_SCREEN_H : y + h;

    float rf = (float)radius - 0.5f;
    float cx_l = (float)(x + radius) - 0.5f;
    float cx_r = (float)(x + w - radius) - 0.5f;
    float cy_t = (float)(y + radius) - 0.5f;
    float cy_b = (float)(y + h - radius) - 0.5f;

    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = &g_backbuf[yy * NP_SCREEN_W];
        bool in_top = (yy < y + radius);
        bool in_bot = (yy >= y + h - radius);

        if (!in_top && !in_bot) {
            if (base_a == 255) {
                for (int xx = x0; xx < x1; xx++) row[xx] = col;
            } else {
                for (int xx = x0; xx < x1; xx++) row[xx] = blend_pixel(row[xx], col);
            }
            continue;
        }

        float cy = in_top ? cy_t : cy_b;
        float dy = (float)yy - cy;
        float dy2 = dy * dy;

        int mid_l = x + radius;
        int mid_r = x + w - radius;
        if (mid_l < x0) mid_l = x0;
        if (mid_r > x1) mid_r = x1;

        /* Left AA corner */
        int lx_end = mid_l < x1 ? mid_l : x1;
        for (int xx = x0; xx < lx_end; xx++) {
            float dx = (float)xx - cx_l;
            float cov = rf + 0.5f - sqrtf(dx * dx + dy2);
            if (cov >= 1.0f) {
                row[xx] = (base_a == 255) ? col : blend_pixel(row[xx], col);
            } else if (cov > 0.0f) {
                uint32_t a = (uint32_t)(base_a * cov + 0.5f);
                if (a > 0) row[xx] = blend_pixel(row[xx], rgb | (a << 24));
            }
        }
        /* Solid middle span */
        if (base_a == 255) {
            for (int xx = mid_l; xx < mid_r; xx++) row[xx] = col;
        } else {
            for (int xx = mid_l; xx < mid_r; xx++) row[xx] = blend_pixel(row[xx], col);
        }
        /* Right AA corner */
        int rx_start = mid_r > x0 ? mid_r : x0;
        for (int xx = rx_start; xx < x1; xx++) {
            float dx = (float)xx - cx_r;
            float cov = rf + 0.5f - sqrtf(dx * dx + dy2);
            if (cov >= 1.0f) {
                row[xx] = (base_a == 255) ? col : blend_pixel(row[xx], col);
            } else if (cov > 0.0f) {
                uint32_t a = (uint32_t)(base_a * cov + 0.5f);
                if (a > 0) row[xx] = blend_pixel(row[xx], rgb | (a << 24));
            }
        }
    }
}

/* Exact open-source Inigo Quilez sdRoundedBox SDF anti-aliased outline (C1-continuous, zero corner seams) */
static inline float iq_sd_rounded_box(float px, float py, float bx, float by, float r) {
    float qx = fabsf(px) - bx + r;
    float qy = fabsf(py) - by + r;
    float ox = qx > 0.0f ? qx : 0.0f;
    float oy = qy > 0.0f ? qy : 0.0f;
    float m  = qx > qy ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + (m < 0.0f ? m : 0.0f) - r;
}

void np_gfx_round_rect_outline(int x, int y, int w, int h, int radius, int thickness, uint32_t col) {
    if (thickness <= 0 || w <= 0 || h <= 0) return;
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;

    uint32_t base_a = (col >> 24) & 0xFF;
    if (base_a == 0) return;
    uint32_t rgb = col & 0x00FFFFFFu;

    float cx = (float)x + (float)w * 0.5f;
    float cy = (float)y + (float)h * 0.5f;
    float bx = (float)w * 0.5f;
    float by = (float)h * 0.5f;
    float rf = (float)radius;
    float tf = (float)thickness;

    int x0 = x - 1; if (x0 < 0) x0 = 0;
    int y0 = y - 1; if (y0 < 0) y0 = 0;
    int x1 = x + w + 1; if (x1 > NP_SCREEN_W) x1 = NP_SCREEN_W;
    int y1 = y + h + 1; if (y1 > NP_SCREEN_H) y1 = NP_SCREEN_H;

    int in_x0 = x + radius + 1;
    int in_x1 = x + w - radius - 1;
    int in_y0 = y + thickness + 2;
    int in_y1 = y + h - thickness - 2;

    for (int yy = y0; yy < y1; yy++) {
        float py = ((float)yy + 0.5f) - cy;
        int skip_mid = (yy >= in_y0 && yy < in_y1 && in_x0 < in_x1);
        uint32_t *row = &g_backbuf[yy * NP_SCREEN_W];
        for (int xx = x0; xx < x1; xx++) {
            if (skip_mid && xx >= in_x0 && xx < in_x1) {
                xx = in_x1 - 1;
                continue;
            }
            float px = ((float)xx + 0.5f) - cx;
            float d  = iq_sd_rounded_box(px, py, bx, by, rf);
            float cov_out = 0.5f - d;
            if (cov_out <= 0.0f) continue;
            if (cov_out > 1.0f) cov_out = 1.0f;
            float cov_in = 0.5f + (d + tf);
            if (cov_in <= 0.0f) continue;
            if (cov_in > 1.0f) cov_in = 1.0f;
            float cov = cov_out * cov_in;
            uint32_t aa = (uint32_t)((float)base_a * cov + 0.5f);
            if (aa == 0) continue;
            row[xx] = blend_pixel(row[xx], rgb | (aa << 24));
        }
    }
}

void np_gfx_round_rect_progress(int x, int y, int w, int h, int radius, int thickness,
                                float progress, float pulse_t, uint32_t col_start, uint32_t col_end) {
    if (thickness <= 0 || w <= 0 || h <= 0) return;
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;

    bool indeterminate = (progress < 0.0f);
    if (!indeterminate) {
        if (progress < 0.0f) progress = 0.0f;
        if (progress > 1.0f) progress = 1.0f;
    }

    float cx = (float)x + (float)w * 0.5f;
    float cy = (float)y + (float)h * 0.5f;
    float bx = (float)w * 0.5f;
    float by = (float)h * 0.5f;
    float rf = (float)radius;
    float tf = (float)thickness;
    const float glow_pad = 5.0f;
    const float inv_2pi = 0.15915494f; /* 1 / (2 * PI) */

    int x0 = x - 6; if (x0 < 0) x0 = 0;
    int y0 = y - 6; if (y0 < 0) y0 = 0;
    int x1 = x + w + 6; if (x1 > NP_SCREEN_W) x1 = NP_SCREEN_W;
    int y1 = y + h + 6; if (y1 > NP_SCREEN_H) y1 = NP_SCREEN_H;

    int in_x0 = x + radius + thickness + 4;
    int in_x1 = x + w - radius - thickness - 4;
    int in_y0 = y + thickness + 6;
    int in_y1 = y + h - thickness - 6;

    int sr = col_start & 0xFF, sg = (col_start >> 8) & 0xFF, sb = (col_start >> 16) & 0xFF;
    int er = col_end & 0xFF,   eg = (col_end >> 8) & 0xFF,   eb = (col_end >> 16) & 0xFF;

    /* For 0% / indeterminate installing phase, sweep a luminous 28% comet clockwise */
    float spin_head = fmodf(pulse_t * 0.55f, 1.0f);
    if (spin_head < 0.0f) spin_head += 1.0f;

    for (int yy = y0; yy < y1; yy++) {
        float py = ((float)yy + 0.5f) - cy;
        int skip_mid = (yy >= in_y0 && yy < in_y1 && in_x0 < in_x1);
        uint32_t *row = &g_backbuf[yy * NP_SCREEN_W];
        for (int xx = x0; xx < x1; xx++) {
            if (skip_mid && xx >= in_x0 && xx < in_x1) {
                xx = in_x1 - 1;
                continue;
            }
            float px = ((float)xx + 0.5f) - cx;
            float d  = iq_sd_rounded_box(px, py, bx, by, rf);

            /* Outside glow band or deep inside icon -> skip */
            if (d > glow_pad || d < -(tf + 3.0f)) continue;

            /* Core stroke coverage [0..1] */
            float cov_out = 0.5f - d;
            if (cov_out < 0.0f) cov_out = 0.0f;
            if (cov_out > 1.0f) cov_out = 1.0f;
            float cov_in = 0.5f + (d + tf);
            if (cov_in < 0.0f) cov_in = 0.0f;
            if (cov_in > 1.0f) cov_in = 1.0f;
            float core = cov_out * cov_in;

            /* Soft outer + inner neon bloom */
            float dist_band = (d > 0.0f) ? d : ((d < -tf) ? (-tf - d) : 0.0f);
            float bloom = 1.0f - (dist_band / glow_pad);
            if (bloom < 0.0f) bloom = 0.0f;
            bloom = bloom * bloom;

            /* Clockwise angle starting from 12 o'clock (top-center) in [0..1) */
            float ang = atan2f(px, -py);
            if (ang < 0.0f) ang += 6.2831853f;
            float frac = ang * inv_2pi;

            bool active = false;
            float head_boost = 0.0f;
            float grad_t = frac;

            if (indeterminate) {
                float back = spin_head - frac;
                if (back < 0.0f) back += 1.0f;
                if (back <= 0.30f) {
                    active = true;
                    grad_t = 1.0f - (back / 0.30f);
                    if (back < 0.06f) head_boost = 1.0f - (back / 0.06f);
                }
            } else {
                if (frac <= progress) {
                    active = true;
                    grad_t = (progress > 0.001f) ? (frac / progress) : 1.0f;
                    float dist_head = progress - frac;
                    if (dist_head < 0.055f && progress < 0.995f) {
                        head_boost = 1.0f - (dist_head / 0.055f);
                    }
                }
            }

            if (active) {
                float wave = 0.88f + 0.12f * sinf(pulse_t * 5.0f - frac * 12.566f);
                float r = (float)sr + (float)(er - sr) * grad_t + head_boost * 145.0f;
                float g = (float)sg + (float)(eg - sg) * grad_t + head_boost * 115.0f;
                float b = (float)sb + (float)(eb - sb) * grad_t + head_boost * 45.0f;
                if (r > 255.0f) r = 255.0f;
                if (g > 255.0f) g = 255.0f;
                if (b > 255.0f) b = 255.0f;

                float alpha_f = (core * 245.0f + bloom * (105.0f + head_boost * 95.0f)) * wave;
                if (alpha_f > 255.0f) alpha_f = 255.0f;
                uint32_t aa = (uint32_t)(alpha_f + 0.5f);
                if (aa > 0) {
                    row[xx] = blend_pixel(row[xx], np_rgba((uint8_t)r, (uint8_t)g, (uint8_t)b, (uint8_t)aa));
                }
            } else if (core > 0.01f) {
                /* Subtle dark-blue perimeter track ahead of the progress arc */
                uint32_t aa = (uint32_t)(core * 72.0f + 0.5f);
                if (aa > 0) {
                    row[xx] = blend_pixel(row[xx], np_rgba(38, 125, 225, (uint8_t)aa));
                }
            }
        }
    }
}

void np_gfx_round_rect_sheen(int x, int y, int w, int h, int radius, float sweep_pos, uint8_t max_alpha) {
    if (w <= 0 || h <= 0 || max_alpha == 0) return;
    if (sweep_pos < -0.55f || sweep_pos > 2.55f) return;
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;

    float cx = (float)x + (float)w * 0.5f;
    float cy = (float)y + (float)h * 0.5f;
    float bx = (float)w * 0.5f;
    float by = (float)h * 0.5f;
    float rf = (float)radius;
    float inv_w = 1.0f / (float)w;
    float inv_h = 1.0f / (float)h;
    /* True 45-degree PS5 diagonal Shine/Sheen veil (top-left -> bottom-right, wide velvety soft falloff) */
    const float band_half = 0.62f;

    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > NP_SCREEN_W ? NP_SCREEN_W : x + w;
    int y1 = y + h > NP_SCREEN_H ? NP_SCREEN_H : y + h;

    int c_y0 = y + radius;
    int c_y1 = y + h - radius;
    int c_x0 = x + radius;
    int c_x1 = x + w - radius;

    for (int yy = y0; yy < y1; yy++) {
        float ny = (float)(yy - y) * inv_h;
        float py = ((float)yy + 0.5f) - cy;
        bool in_corner_y = (yy < c_y0 || yy >= c_y1);

        /* u = nx + ny => nx = sweep_pos - ny */
        float center_nx = sweep_pos - ny;
        int sx0 = x + (int)((center_nx - band_half) * (float)w) - 2;
        int sx1 = x + (int)((center_nx + band_half) * (float)w) + 2;
        if (sx0 < x0) sx0 = x0;
        if (sx1 > x1) sx1 = x1;
        if (sx0 >= sx1) continue;

        uint32_t *row = &g_backbuf[yy * NP_SCREEN_W];
        for (int xx = sx0; xx < sx1; xx++) {
            float nx = (float)(xx - x) * inv_w;
            float dist = fabsf((nx + ny) - sweep_pos);
            if (dist >= band_half) continue;

            float cov = 1.0f;
            if (in_corner_y && (xx < c_x0 || xx >= c_x1)) {
                float px = ((float)xx + 0.5f) - cx;
                float d  = iq_sd_rounded_box(px, py, bx, by, rf);
                cov = 0.5f - d;
                if (cov <= 0.0f) continue;
                if (cov > 1.0f) cov = 1.0f;
            }

            /* Smooth velvety PS5 glass light veil (wide soft falloff, zero harsh stripe edges) */
            float t = 1.0f - (dist / band_half);
            float smooth = t * t * (3.0f - 2.0f * t);
            float intensity = smooth * smooth;
            uint32_t aa = (uint32_t)((float)max_alpha * intensity * cov + 0.5f);
            if (aa > 255) aa = 255;
            if (aa > 0) {
                row[xx] = blend_pixel(row[xx], np_rgba(248, 252, 255, (uint8_t)aa));
            }
        }
    }
}

void np_gfx_round_rect_glow_border(int x, int y, int w, int h, int radius, int thickness,
                                   float phase, uint32_t col_dim, uint32_t col_bright,
                                   uint32_t col_glow, float intensity) {
    if (thickness <= 0 || w <= 0 || h <= 0 || intensity <= 0.005f) return;
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;
    if (intensity > 1.0f) intensity = 1.0f;

    float cx = (float)x + (float)w * 0.5f;
    float cy = (float)y + (float)h * 0.5f;
    float bx = (float)w * 0.5f;
    float by = (float)h * 0.5f;
    float rf = (float)radius;
    float tf = (float)thickness;
    const float glow_pad = 8.0f;

    int x0 = x - 9; if (x0 < 0) x0 = 0;
    int y0 = y - 9; if (y0 < 0) y0 = 0;
    int x1 = x + w + 9; if (x1 > NP_SCREEN_W) x1 = NP_SCREEN_W;
    int y1 = y + h + 9; if (y1 > NP_SCREEN_H) y1 = NP_SCREEN_H;

    int in_x0 = x + radius + thickness + 9;
    int in_x1 = x + w - radius - thickness - 9;
    int in_y0 = y + thickness + 9;
    int in_y1 = y + h - thickness - 9;

    int dr = col_dim & 0xFF,    dg = (col_dim >> 8) & 0xFF,    db = (col_dim >> 16) & 0xFF,    da = (col_dim >> 24) & 0xFF;
    int br = col_bright & 0xFF, bg = (col_bright >> 8) & 0xFF, bb = (col_bright >> 16) & 0xFF, ba = (col_bright >> 24) & 0xFF;
    int gr = col_glow & 0xFF,   gg = (col_glow >> 8) & 0xFF,   gb = (col_glow >> 16) & 0xFF,   ga = (col_glow >> 24) & 0xFF;

    /* Precompute orbiting light direction ONCE (zero per-pixel atan2f/cosf -> 15x faster, locked 60 FPS!) */
    float inv_r = 1.0f / (bx > by ? bx : by);
    float lx = sinf(phase) * inv_r;
    float ly = -cosf(phase) * inv_r;

    for (int yy = y0; yy < y1; yy++) {
        float py = ((float)yy + 0.5f) - cy;
        float py_ly = py * ly;
        int skip_mid = (yy >= in_y0 && yy < in_y1 && in_x0 < in_x1);
        uint32_t *row = &g_backbuf[yy * NP_SCREEN_W];
        for (int xx = x0; xx < x1; xx++) {
            if (skip_mid && xx >= in_x0 && xx < in_x1) {
                xx = in_x1 - 1;
                continue;
            }
            float px = ((float)xx + 0.5f) - cx;
            float d  = iq_sd_rounded_box(px, py, bx, by, rf);
            if (d > glow_pad || d < -(tf + glow_pad)) continue;

            float cov_out = 0.5f - d;
            if (cov_out < 0.0f) cov_out = 0.0f;
            if (cov_out > 1.0f) cov_out = 1.0f;
            float cov_in = 0.5f + (d + tf);
            if (cov_in < 0.0f) cov_in = 0.0f;
            if (cov_in > 1.0f) cov_in = 1.0f;
            float core = cov_out * cov_in;

            float dist_band = (d > 0.0f) ? d : ((d < -tf) ? (-tf - d) : 0.0f);
            float bloom = 1.0f - (dist_band / glow_pad);
            if (bloom < 0.0f) bloom = 0.0f;
            bloom = bloom * bloom;

            /* Fast dot-product sharp PS5 Home Screen orbiting specular highlight */
            float dot = px * lx + py_ly;
            if (dot > 1.0f) dot = 1.0f;
            if (dot < -1.0f) dot = -1.0f;
            float c1 = 0.5f + 0.5f * dot;
            float c2 = 0.5f - 0.5f * dot;
            float c1_2 = c1 * c1;
            float c2_2 = c2 * c2;
            /* Sharper specular lobe (c1^4 + subtle opposite c2^4) -> unmistakable orbiting PS5 light beam! */
            float spec = (c1_2 * c1_2) + 0.35f * (c2_2 * c2_2);
            if (spec > 1.0f) spec = 1.0f;

            /* Tight crisp outer glow ONLY where the orbiting light passes (keeps the gap dark & clean!) */
            if (bloom > 0.005f && ga > 0) {
                float glow_a = (float)ga * bloom * (0.12f + 0.88f * spec) * intensity;
                uint32_t gaa = (uint32_t)(glow_a + 0.5f);
                if (gaa > 255) gaa = 255;
                if (gaa > 0) {
                    row[xx] = blend_pixel(row[xx], np_rgba((uint8_t)gr, (uint8_t)gg, (uint8_t)gb, (uint8_t)gaa));
                }
            }

            /* Crisp orbiting specular core border */
            if (core > 0.005f) {
                float r = (float)dr + (float)(br - dr) * spec;
                float g = (float)dg + (float)(bg - dg) * spec;
                float b = (float)db + (float)(bb - db) * spec;
                float a = ((float)da + (float)(ba - da) * spec) * core * intensity;
                uint32_t aa = (uint32_t)(a + 0.5f);
                if (aa > 255) aa = 255;
                if (aa > 0) {
                    row[xx] = blend_pixel(row[xx], np_rgba((uint8_t)r, (uint8_t)g, (uint8_t)b, (uint8_t)aa));
                }
            }
        }
    }
}

void np_gfx_round_rect_ps5_focus(int x, int y, int w, int h, int radius, int thickness,
                                 float sweep_pos, float intensity) {
    if (thickness <= 0 || w <= 0 || h <= 0 || intensity <= 0.005f) return;
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;
    if (intensity > 1.0f) intensity = 1.0f;

    float cx = (float)x + (float)w * 0.5f;
    float cy = (float)y + (float)h * 0.5f;
    float bx = (float)w * 0.5f;
    float by = (float)h * 0.5f;
    float rf = (float)radius;
    float tf = (float)thickness;
    float inv_w = 1.0f / (float)w;
    float inv_h = 1.0f / (float)h;
    const float glow_pad = 5.5f;
    const float band_half = 0.72f;

    int x0 = x - 6; if (x0 < 0) x0 = 0;
    int y0 = y - 6; if (y0 < 0) y0 = 0;
    int x1 = x + w + 6; if (x1 > NP_SCREEN_W) x1 = NP_SCREEN_W;
    int y1 = y + h + 6; if (y1 > NP_SCREEN_H) y1 = NP_SCREEN_H;

    int in_x0 = x + radius + thickness + 6;
    int in_x1 = x + w - radius - thickness - 6;
    int in_y0 = y + thickness + 6;
    int in_y1 = y + h - thickness - 6;

    for (int yy = y0; yy < y1; yy++) {
        float py = ((float)yy + 0.5f) - cy;
        float ny = (float)(yy - y) * inv_h;
        int skip_mid = (yy >= in_y0 && yy < in_y1 && in_x0 < in_x1);
        uint32_t *row = &g_backbuf[yy * NP_SCREEN_W];
        for (int xx = x0; xx < x1; xx++) {
            if (skip_mid && xx >= in_x0 && xx < in_x1) {
                xx = in_x1 - 1;
                continue;
            }
            float px = ((float)xx + 0.5f) - cx;
            float d  = iq_sd_rounded_box(px, py, bx, by, rf);
            if (d > glow_pad || d < -(tf + glow_pad)) continue;

            float cov_out = 0.5f - d;
            if (cov_out < 0.0f) cov_out = 0.0f;
            if (cov_out > 1.0f) cov_out = 1.0f;
            float cov_in = 0.5f + (d + tf);
            if (cov_in < 0.0f) cov_in = 0.0f;
            if (cov_in > 1.0f) cov_in = 1.0f;
            float core = cov_out * cov_in;

            /* Synchronized diagonal wave (top-left -> bottom-right) matching the icon sheen 1:1 */
            float nx = (float)(xx - x) * inv_w;
            float dist = fabsf((nx + ny) - sweep_pos);
            float wave = 0.0f;
            if (dist < band_half) {
                float t = 1.0f - (dist / band_half);
                wave = t * t;
            }

            /* Crisp outer glow ONLY where the diagonal wave illuminates the border */
            if (wave > 0.01f) {
                float dist_band = (d > 0.0f) ? d : ((d < -tf) ? (-tf - d) : 0.0f);
                float bloom = 1.0f - (dist_band / glow_pad);
                if (bloom > 0.0f) {
                    bloom = bloom * bloom;
                    uint32_t gaa = (uint32_t)(135.0f * bloom * wave * intensity + 0.5f);
                    if (gaa > 255) gaa = 255;
                    if (gaa > 0) {
                        row[xx] = blend_pixel(row[xx], np_rgba(235, 246, 255, (uint8_t)gaa));
                    }
                }
            }

            /* Calm translucent PS5 silver-white border (alpha 110) -> blazing pure white (255) as wave passes */
            if (core > 0.005f) {
                float a = (112.0f + 143.0f * wave) * core * intensity;
                uint32_t aa = (uint32_t)(a + 0.5f);
                if (aa > 255) aa = 255;
                if (aa > 0) {
                    uint8_t c = (uint8_t)(212 + (int)(43.0f * wave));
                    row[xx] = blend_pixel(row[xx], np_rgba(c, (uint8_t)(c + (255 - c) / 2), 255, (uint8_t)aa));
                }
            }
        }
    }
}

void np_gfx_vgrad(int x, int y, int w, int h, uint32_t top_col, uint32_t bot_col) {
    if (w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > NP_SCREEN_W ? NP_SCREEN_W : x + w;
    int y1 = y + h > NP_SCREEN_H ? NP_SCREEN_H : y + h;

    int tr = top_col & 0xFF, tg = (top_col >> 8) & 0xFF, tb = (top_col >> 16) & 0xFF, ta = (top_col >> 24) & 0xFF;
    int br = bot_col & 0xFF, bg = (bot_col >> 8) & 0xFF, bb = (bot_col >> 16) & 0xFF, ba = (bot_col >> 24) & 0xFF;

    for (int yy = y0; yy < y1; yy++) {
        float t = (float)(yy - y) / (float)(h > 1 ? h - 1 : 1);
        uint32_t c = np_rgba((uint8_t)(tr + (br - tr) * t),
                             (uint8_t)(tg + (bg - tg) * t),
                             (uint8_t)(tb + (bb - tb) * t),
                             (uint8_t)(ta + (ba - ta) * t));
        uint32_t *row = &g_backbuf[yy * NP_SCREEN_W];
        for (int xx = x0; xx < x1; xx++) row[xx] = blend_pixel(row[xx], c);
    }
}

void np_gfx_hgrad(int x, int y, int w, int h, uint32_t left_col, uint32_t right_col) {
    if (w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > NP_SCREEN_W ? NP_SCREEN_W : x + w;
    int y1 = y + h > NP_SCREEN_H ? NP_SCREEN_H : y + h;
    if (x0 >= x1 || y0 >= y1) return;

    int lr = left_col & 0xFF, lg = (left_col >> 8) & 0xFF, lb = (left_col >> 16) & 0xFF, la = (left_col >> 24) & 0xFF;
    int rr = right_col & 0xFF, rg = (right_col >> 8) & 0xFF, rb = (right_col >> 16) & 0xFF, ra = (right_col >> 24) & 0xFF;

    /* Precompute 1 horizontal gradient row in L1 cache and blend ROW-MAJOR (15x faster!) */
    static uint32_t grad_row[NP_SCREEN_W];
    float inv_w = 1.0f / (float)(w > 1 ? w - 1 : 1);
    for (int xx = x0; xx < x1; xx++) {
        float t = (float)(xx - x) * inv_w;
        grad_row[xx] = np_rgba((uint8_t)(lr + (rr - lr) * t),
                               (uint8_t)(lg + (rg - lg) * t),
                               (uint8_t)(lb + (rb - lb) * t),
                               (uint8_t)(la + (ra - la) * t));
    }
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = &g_backbuf[yy * NP_SCREEN_W];
        for (int xx = x0; xx < x1; xx++) {
            row[xx] = blend_pixel(row[xx], grad_row[xx]);
        }
    }
}

void np_gfx_round_rect_hgrad(int x, int y, int w, int h, int radius, uint32_t left_col, uint32_t right_col) {
    if (w <= 0 || h <= 0) return;
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > NP_SCREEN_W ? NP_SCREEN_W : x + w;
    int y1 = y + h > NP_SCREEN_H ? NP_SCREEN_H : y + h;
    if (x0 >= x1 || y0 >= y1) return;

    int lr = left_col & 0xFF, lg = (left_col >> 8) & 0xFF, lb = (left_col >> 16) & 0xFF, la = (left_col >> 24) & 0xFF;
    int rr = right_col & 0xFF, rg = (right_col >> 8) & 0xFF, rb = (right_col >> 16) & 0xFF, ra = (right_col >> 24) & 0xFF;
    float inv_w = 1.0f / (float)(w > 1 ? w - 1 : 1);
    float rf = (float)radius;
    float cx_l = (float)x + rf - 0.5f;
    float cx_r = (float)(x + w) - rf - 0.5f;
    float cy_t = (float)y + rf - 0.5f;
    float cy_b = (float)(y + h) - rf - 0.5f;

    static uint32_t grad_row[NP_SCREEN_W];
    for (int xx = x0; xx < x1; xx++) {
        float t = (float)(xx - x) * inv_w;
        grad_row[xx] = np_rgba((uint8_t)(lr + (rr - lr) * t),
                               (uint8_t)(lg + (rg - lg) * t),
                               (uint8_t)(lb + (rb - lb) * t),
                               (uint8_t)(la + (ra - la) * t));
    }

    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = &g_backbuf[yy * NP_SCREEN_W];
        float fy = (float)yy;
        int in_corner_y = (yy < y + radius) || (yy >= y + h - radius);
        if (!in_corner_y) {
            for (int xx = x0; xx < x1; xx++) {
                row[xx] = blend_pixel(row[xx], grad_row[xx]);
            }
            continue;
        }
        float dy = (yy < y + radius) ? (cy_t - fy) : (fy - cy_b);
        for (int xx = x0; xx < x1; xx++) {
            if (xx >= x + radius && xx < x + w - radius) {
                row[xx] = blend_pixel(row[xx], grad_row[xx]);
            } else {
                float dx = (xx < x + radius) ? (cx_l - (float)xx) : ((float)xx - cx_r);
                float dist = sqrtf(dx * dx + dy * dy);
                float cov = rf + 0.5f - dist;
                if (cov <= 0.0f) continue;
                uint32_t c = grad_row[xx];
                if (cov < 1.0f) {
                    uint8_t ca = (uint8_t)((float)((c >> 24) & 0xFF) * cov);
                    c = (c & 0x00FFFFFFu) | ((uint32_t)ca << 24);
                }
                row[xx] = blend_pixel(row[xx], c);
            }
        }
    }
}

void np_gfx_round_rect_vgrad(int x, int y, int w, int h, int radius, uint32_t top_col, uint32_t bot_col) {
    if (w <= 0 || h <= 0) return;
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > NP_SCREEN_W ? NP_SCREEN_W : x + w;
    int y1 = y + h > NP_SCREEN_H ? NP_SCREEN_H : y + h;
    if (x0 >= x1 || y0 >= y1) return;

    int tr = top_col & 0xFF, tg = (top_col >> 8) & 0xFF, tb = (top_col >> 16) & 0xFF, ta = (top_col >> 24) & 0xFF;
    int br = bot_col & 0xFF, bg = (bot_col >> 8) & 0xFF, bb = (bot_col >> 16) & 0xFF, ba = (bot_col >> 24) & 0xFF;
    float inv_h = 1.0f / (float)(h > 1 ? h - 1 : 1);
    float rf = (float)radius;
    float cx_l = (float)x + rf - 0.5f;
    float cx_r = (float)(x + w) - rf - 0.5f;
    float cy_t = (float)y + rf - 0.5f;
    float cy_b = (float)(y + h) - rf - 0.5f;

    for (int yy = y0; yy < y1; yy++) {
        float t = (float)(yy - y) * inv_h;
        uint8_t cr = (uint8_t)(tr + (br - tr) * t);
        uint8_t cg = (uint8_t)(tg + (bg - tg) * t);
        uint8_t cb = (uint8_t)(tb + (bb - tb) * t);
        uint8_t ca = (uint8_t)(ta + (ba - ta) * t);
        if (ca == 0) continue;
        uint32_t c = np_rgba(cr, cg, cb, ca);
        uint32_t *row = &g_backbuf[yy * NP_SCREEN_W];

        int in_corner_y = (yy < y + radius) || (yy >= y + h - radius);
        if (!in_corner_y) {
            for (int xx = x0; xx < x1; xx++) {
                row[xx] = blend_pixel(row[xx], c);
            }
            continue;
        }
        float dy = (yy < y + radius) ? (cy_t - (float)yy) : ((float)yy - cy_b);
        for (int xx = x0; xx < x1; xx++) {
            if (xx >= x + radius && xx < x + w - radius) {
                row[xx] = blend_pixel(row[xx], c);
            } else {
                float dx = (xx < x + radius) ? (cx_l - (float)xx) : ((float)xx - cx_r);
                float dist = sqrtf(dx * dx + dy * dy);
                float cov = rf + 0.5f - dist;
                if (cov <= 0.0f) continue;
                uint32_t cc = c;
                if (cov < 1.0f) {
                    uint8_t aa = (uint8_t)((float)ca * cov);
                    cc = np_rgba(cr, cg, cb, aa);
                }
                row[xx] = blend_pixel(row[xx], cc);
            }
        }
    }
}

static bool decode_and_scale(unsigned char *rgba, int w, int h, NpImage *out, int max_w, int max_h) {
    if (!rgba || w <= 0 || h <= 0) return false;
    int tw = w, th = h;
    if (max_w > 0 && max_h > 0 && (w > max_w || h > max_h)) {
        float sx = (float)max_w / (float)w;
        float sy = (float)max_h / (float)h;
        float s = sx < sy ? sx : sy;
        tw = (int)(w * s); if (tw < 1) tw = 1;
        th = (int)(h * s); if (th < 1) th = 1;
    }

    if (tw == w && th == h) {
        /* Copy out of transient stbi scratch arena into persistent heap memory */
        size_t bytes = (size_t)tw * (size_t)th * sizeof(uint32_t);
        uint32_t *copy = (uint32_t *)malloc(bytes);
        if (!copy) { stbi_image_free(rgba); return false; }
        memcpy(copy, rgba, bytes);
        stbi_image_free(rgba);
        out->pixels = copy;
        out->w = tw;
        out->h = th;
        return true;
    }

    uint32_t *dst = (uint32_t *)malloc((size_t)tw * th * sizeof(uint32_t));
    if (!dst) { stbi_image_free(rgba); return false; }

    uint32_t *src = (uint32_t *)rgba;
    for (int y = 0; y < th; y++) {
        int sy = (y * h) / th;
        for (int x = 0; x < tw; x++) {
            int sx = (x * w) / tw;
            dst[y * tw + x] = src[sy * w + sx];
        }
    }
    stbi_image_free(rgba);
    out->pixels = dst;
    out->w = tw;
    out->h = th;
    return true;
}

bool np_img_load_file(const char *path, NpImage *out, int max_w, int max_h) {
    int w = 0, h = 0, ch = 0;
    unsigned char *rgba = stbi_load(path, &w, &h, &ch, 4);
    bool ok = decode_and_scale(rgba, w, h, out, max_w, max_h);
    np_stbi_reset();
    return ok;
}

bool np_img_load_mem(const uint8_t *data, size_t len, NpImage *out, int max_w, int max_h) {
    int w = 0, h = 0, ch = 0;
    unsigned char *rgba = stbi_load_from_memory(data, (int)len, &w, &h, &ch, 4);
    bool ok = decode_and_scale(rgba, w, h, out, max_w, max_h);
    np_stbi_reset();
    return ok;
}

static bool scale_cover_bilinear_into(unsigned char *rgba, int w, int h, uint32_t *dst_buf, int dst_w, int dst_h) {
    if (!rgba || !dst_buf || w <= 0 || h <= 0 || dst_w <= 0 || dst_h <= 0) return false;
    NpImage src = { (uint32_t *)rgba, w, h };

    /* Cover-fit (preserve exact aspect ratio, center-crop vertically if needed — zero stretching!) */
    float sx_ratio = (float)w / (float)dst_w;
    float sy_ratio = (float)h / (float)dst_h;
    float scale = sx_ratio < sy_ratio ? sx_ratio : sy_ratio;
    float crop_w = (float)dst_w * scale;
    float crop_h = (float)dst_h * scale;
    float ox = ((float)w - crop_w) * 0.5f;
    float oy = ((float)h - crop_h) * 0.25f; /* slightly favor upper hero framing */
    if (ox < 0.0f) ox = 0.0f;
    if (oy < 0.0f) oy = 0.0f;

    float step_x = (crop_w - 1.0f) / (float)(dst_w > 1 ? dst_w - 1 : 1);
    float step_y = (crop_h - 1.0f) / (float)(dst_h > 1 ? dst_h - 1 : 1);
    if (step_x < 0.0f) step_x = 0.0f;
    if (step_y < 0.0f) step_y = 0.0f;

    for (int yy = 0; yy < dst_h; yy++) {
        float fy = oy + (float)yy * step_y;
        uint32_t *drow = &dst_buf[yy * dst_w];
        for (int xx = 0; xx < dst_w; xx++) {
            float fx = ox + (float)xx * step_x;
            drow[xx] = sample_bilinear(&src, fx, fy) | 0xFF000000u;
        }
    }
    stbi_image_free(rgba);
    return true;
}

bool np_img_load_file_into(const char *path, uint32_t *dst_buf, int dst_w, int dst_h) {
    int w = 0, h = 0, ch = 0;
    unsigned char *rgba = stbi_load(path, &w, &h, &ch, 4);
    bool ok = scale_cover_bilinear_into(rgba, w, h, dst_buf, dst_w, dst_h);
    np_stbi_reset();
    return ok;
}

bool np_img_load_mem_into(const uint8_t *data, size_t len, uint32_t *dst_buf, int dst_w, int dst_h) {
    int w = 0, h = 0, ch = 0;
    unsigned char *rgba = stbi_load_from_memory(data, (int)len, &w, &h, &ch, 4);
    bool ok = scale_cover_bilinear_into(rgba, w, h, dst_buf, dst_w, dst_h);
    np_stbi_reset();
    return ok;
}

void *np_gfx_alloc_onion(size_t bytes) {
    if (bytes == 0) return NULL;
    const size_t align = 0x200000; /* 2 MB aligned */
    size_t aligned_bytes = (bytes + align - 1) & ~(align - 1);
    size_t dmem_size = sceKernelGetDirectMemorySize();
    int64_t phys = 0;
    void *mapped = NULL;
    if (sceKernelAllocateDirectMemory(0, (int64_t)dmem_size, aligned_bytes, align, 0, &phys) == 0 &&
        sceKernelMapDirectMemory(&mapped, aligned_bytes, 0x03, 0, phys, align) == 0) {
        return mapped;
    }
    return NULL;
}

void np_gfx_blit_hero_bg(const uint32_t *hero_pixels, int h) {
    if (!hero_pixels || h <= 0) return;
    if (h > NP_SCREEN_H) h = NP_SCREEN_H;
    memcpy(g_backbuf, hero_pixels, (size_t)NP_SCREEN_W * (size_t)h * sizeof(uint32_t));
}

void np_gfx_blit_hero_bg_blend(const uint32_t * __restrict__ from_pixels,
                               const uint32_t * __restrict__ to_pixels, int h, uint8_t alpha) {
    if (!to_pixels || h <= 0) return;
    if (!from_pixels || alpha >= 254) {
        np_gfx_blit_hero_bg(to_pixels, h);
        return;
    }
    if (alpha <= 1) {
        np_gfx_blit_hero_bg(from_pixels, h);
        return;
    }
    if (h > NP_SCREEN_H) h = NP_SCREEN_H;
    const size_t count = (size_t)NP_SCREEN_W * (size_t)h;
    const uint32_t a = (uint32_t)alpha;
    const uint32_t ia = 256u - a;
    uint32_t * __restrict__ dst = g_backbuf;
    /* 4-pixel unrolled SWAR blend (auto-vectorizes to AVX2 on PS5 Zen 2) */
    size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        for (size_t k = 0; k < 4; k++) {
            uint32_t p0 = from_pixels[i + k];
            uint32_t p1 = to_pixels[i + k];
            uint32_t rb = (((p0 & 0x00FF00FFu) * ia + (p1 & 0x00FF00FFu) * a) >> 8) & 0x00FF00FFu;
            uint32_t g  = (((p0 & 0x0000FF00u) * ia + (p1 & 0x0000FF00u) * a) >> 8) & 0x0000FF00u;
            dst[i + k] = 0xFF000000u | rb | g;
        }
    }
    for (; i < count; i++) {
        uint32_t p0 = from_pixels[i];
        uint32_t p1 = to_pixels[i];
        uint32_t rb = (((p0 & 0x00FF00FFu) * ia + (p1 & 0x00FF00FFu) * a) >> 8) & 0x00FF00FFu;
        uint32_t g  = (((p0 & 0x0000FF00u) * ia + (p1 & 0x0000FF00u) * a) >> 8) & 0x0000FF00u;
        dst[i] = 0xFF000000u | rb | g;
    }
}

void np_gfx_bake_hero_vignette(uint32_t *hero_pixels, int h) {
    if (!hero_pixels || h <= 0) return;
    /* Pre-bake Discover top, left, and bottom PS5 sapphire vignettes ONCE on the loader thread -> 0ms per frame! */
    const uint32_t bg_r = 8, bg_g = 12, bg_b = 22;
    const uint32_t top_r = 6, top_g = 10, top_b = 20;
    for (int y = 0; y < h; y++) {
        uint32_t *row = &hero_pixels[(size_t)y * NP_SCREEN_W];
        /* Top vignette (0..160) */
        uint32_t top_a = (y < 160) ? (uint32_t)(195 * (160 - y) / 160) : 0;
        /* Bottom vignette (350..h for x>=320, 440..h for x<320) */
        uint32_t bot_a_r = (y >= 350 && h > 350) ? (uint32_t)(255 * (y - 350) / (h - 350)) : 0;
        uint32_t bot_a_l = (y >= 440 && h > 440) ? (uint32_t)(255 * (y - 440) / (h - 440)) : 0;
        for (int x = 0; x < NP_SCREEN_W; x++) {
            uint32_t p = row[x];
            uint32_t r = p & 0xFFu;
            uint32_t g = (p >> 8) & 0xFFu;
            uint32_t b = (p >> 16) & 0xFFu;
            if (top_a > 0) {
                uint32_t ia = 255u - top_a;
                r = (r * ia + top_r * top_a) >> 8;
                g = (g * ia + top_g * top_a) >> 8;
                b = (b * ia + top_b * top_a) >> 8;
            }
            if (x < 1140) {
                uint32_t la = (uint32_t)(232 * (1140 - x) / 1140);
                uint32_t ia = 255u - la;
                r = (r * ia + bg_r * la) >> 8;
                g = (g * ia + bg_g * la) >> 8;
                b = (b * ia + bg_b * la) >> 8;
            }
            uint32_t ba = (x >= 320) ? bot_a_r : bot_a_l;
            if (ba > 0) {
                uint32_t ia = 255u - ba;
                r = (r * ia + bg_r * ba) >> 8;
                g = (g * ia + bg_g * ba) >> 8;
                b = (b * ia + bg_b * ba) >> 8;
            }
            row[x] = 0xFF000000u | (b << 16) | (g << 8) | r;
        }
    }
}

void np_img_free(NpImage *img) {
    if (img && img->pixels) {
        free(img->pixels);
        img->pixels = NULL;
        img->w = img->h = 0;
    }
}

void np_gfx_draw_img(const NpImage *img, int dx, int dy, int dw, int dh, uint8_t alpha) {
    if (!img || !img->pixels || dw <= 0 || dh <= 0 || alpha == 0) return;
    int x0 = dx < 0 ? 0 : dx;
    int y0 = dy < 0 ? 0 : dy;
    int x1 = dx + dw > NP_SCREEN_W ? NP_SCREEN_W : dx + dw;
    int y1 = dy + dh > NP_SCREEN_H ? NP_SCREEN_H : dy + dh;
    if (x0 >= x1 || y0 >= y1) return;

    uint32_t step_x = ((uint32_t)img->w << 16) / (uint32_t)dw;
    uint32_t step_y = ((uint32_t)img->h << 16) / (uint32_t)dh;
    uint32_t start_sx = (uint32_t)(x0 - dx) * step_x;
    uint32_t sy_fp = (uint32_t)(y0 - dy) * step_y;

    for (int yy = y0; yy < y1; yy++) {
        uint32_t sy = sy_fp >> 16;
        if ((int)sy >= img->h) sy = (uint32_t)(img->h - 1);
        sy_fp += step_y;
        const uint32_t *srow = &img->pixels[sy * (uint32_t)img->w];
        uint32_t *drow = &g_backbuf[yy * NP_SCREEN_W];
        uint32_t sx_fp = start_sx;

        if (alpha == 255) {
            for (int xx = x0; xx < x1; xx++) {
                uint32_t sp = srow[sx_fp >> 16];
                sx_fp += step_x;
                uint32_t sa = sp >> 24;
                if (sa == 255) {
                    drow[xx] = sp;
                } else if (sa > 0) {
                    drow[xx] = blend_pixel(drow[xx], sp);
                }
            }
        } else {
            uint32_t a_scale = (uint32_t)alpha + 1;
            for (int xx = x0; xx < x1; xx++) {
                uint32_t sp = srow[sx_fp >> 16];
                sx_fp += step_x;
                uint32_t sa = ((sp >> 24) * a_scale) >> 8;
                if (sa > 0) {
                    drow[xx] = blend_pixel(drow[xx], (sp & 0x00FFFFFFu) | (sa << 24));
                }
            }
        }
    }
}

void np_gfx_draw_img_rounded(const NpImage *img, int dx, int dy, int dw, int dh, int radius, uint8_t alpha) {
    if (!img || !img->pixels || dw <= 0 || dh <= 0 || alpha == 0) return;
    if (radius <= 0) { np_gfx_draw_img(img, dx, dy, dw, dh, alpha); return; }
    if (radius * 2 > dw) radius = dw / 2;
    if (radius * 2 > dh) radius = dh / 2;
    int x0 = dx < 0 ? 0 : dx;
    int y0 = dy < 0 ? 0 : dy;
    int x1 = dx + dw > NP_SCREEN_W ? NP_SCREEN_W : dx + dw;
    int y1 = dy + dh > NP_SCREEN_H ? NP_SCREEN_H : dy + dh;
    if (x0 >= x1 || y0 >= y1) return;

    float rf = (float)radius - 0.5f;
    float cx_l = (float)(dx + radius) - 0.5f;
    float cx_r = (float)(dx + dw - radius) - 0.5f;
    float cy_t = (float)(dy + radius) - 0.5f;
    float cy_b = (float)(dy + dh - radius) - 0.5f;

    uint32_t step_x = ((uint32_t)img->w << 16) / (uint32_t)dw;
    uint32_t step_y = ((uint32_t)img->h << 16) / (uint32_t)dh;
    uint32_t start_sx = (uint32_t)(x0 - dx) * step_x;
    uint32_t sy_fp = (uint32_t)(y0 - dy) * step_y;

    int mid_l = dx + radius;
    int mid_r = dx + dw - radius;
    if (mid_l < x0) mid_l = x0;
    if (mid_r > x1) mid_r = x1;

    for (int yy = y0; yy < y1; yy++) {
        uint32_t sy = sy_fp >> 16;
        if ((int)sy >= img->h) sy = (uint32_t)(img->h - 1);
        sy_fp += step_y;
        const uint32_t *srow = &img->pixels[sy * (uint32_t)img->w];
        uint32_t *drow = &g_backbuf[yy * NP_SCREEN_W];

        bool in_top = (yy < dy + radius);
        bool in_bot = (yy >= dy + dh - radius);

        if (!in_top && !in_bot) {
            /* Fast opaque middle rows: zero float math, zero divisions! */
            uint32_t sx_fp = start_sx;
            if (alpha == 255) {
                for (int xx = x0; xx < x1; xx++) {
                    uint32_t sp = srow[sx_fp >> 16];
                    sx_fp += step_x;
                    if ((sp >> 24) == 255) drow[xx] = sp;
                    else if (sp >> 24) drow[xx] = blend_pixel(drow[xx], sp);
                }
            } else {
                uint32_t a_scale = (uint32_t)alpha + 1;
                for (int xx = x0; xx < x1; xx++) {
                    uint32_t sp = srow[sx_fp >> 16];
                    sx_fp += step_x;
                    uint32_t sa = ((sp >> 24) * a_scale) >> 8;
                    if (sa > 0) drow[xx] = blend_pixel(drow[xx], (sp & 0x00FFFFFFu) | (sa << 24));
                }
            }
            continue;
        }

        float cy = in_top ? cy_t : cy_b;
        float rdy = (float)yy - cy;
        float rdy2 = rdy * rdy;
        uint32_t sx_fp = start_sx;

        /* Left AA corner */
        int lx_end = mid_l < x1 ? mid_l : x1;
        for (int xx = x0; xx < lx_end; xx++) {
            uint32_t sp = srow[sx_fp >> 16];
            sx_fp += step_x;
            float rdx = (float)xx - cx_l;
            float cov = rf + 0.5f - sqrtf(rdx * rdx + rdy2);
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            uint32_t sa = (uint32_t)((((sp >> 24) & 0xFF) * alpha * cov) / 255.0f + 0.5f);
            if (sa >= 255) drow[xx] = sp | 0xFF000000u;
            else if (sa > 0) drow[xx] = blend_pixel(drow[xx], (sp & 0x00FFFFFFu) | (sa << 24));
        }
        /* Solid top/bottom middle span */
        for (int xx = mid_l; xx < mid_r; xx++) {
            uint32_t sp = srow[sx_fp >> 16];
            sx_fp += step_x;
            if (alpha == 255 && (sp >> 24) == 255) {
                drow[xx] = sp;
            } else {
                uint32_t sa = (((sp >> 24) & 0xFF) * (alpha + 1)) >> 8;
                if (sa > 0) drow[xx] = blend_pixel(drow[xx], (sp & 0x00FFFFFFu) | (sa << 24));
            }
        }
        /* Right AA corner */
        int rx_start = mid_r > x0 ? mid_r : x0;
        for (int xx = rx_start; xx < x1; xx++) {
            uint32_t sp = srow[sx_fp >> 16];
            sx_fp += step_x;
            float rdx = (float)xx - cx_r;
            float cov = rf + 0.5f - sqrtf(rdx * rdx + rdy2);
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            uint32_t sa = (uint32_t)((((sp >> 24) & 0xFF) * alpha * cov) / 255.0f + 0.5f);
            if (sa >= 255) drow[xx] = sp | 0xFF000000u;
            else if (sa > 0) drow[xx] = blend_pixel(drow[xx], (sp & 0x00FFFFFFu) | (sa << 24));
        }
    }
}

static bool is_arabic_cp(uint32_t cp) {
    return (cp >= 0x0600 && cp <= 0x06FF) || (cp >= 0xFB50 && cp <= 0xFDFF) || (cp >= 0xFE70 && cp <= 0xFEFF);
}

/* Arabic Presentation Forms-B table: [isolated, final, initial, medial] (0 = does not connect left) */
typedef struct { uint16_t cp, iso, fin, ini, med; } ArForm;
static const ArForm k_ar_forms[] = {
    {0x0621, 0xFE80, 0xFE80, 0,      0     }, /* HAMZA */
    {0x0622, 0xFE81, 0xFE82, 0,      0     }, /* ALEF MADDA */
    {0x0623, 0xFE83, 0xFE84, 0,      0     }, /* ALEF HAMZA ABOVE */
    {0x0624, 0xFE85, 0xFE86, 0,      0     }, /* WAW HAMZA */
    {0x0625, 0xFE87, 0xFE88, 0,      0     }, /* ALEF HAMZA BELOW */
    {0x0626, 0xFE89, 0xFE8A, 0xFE8B, 0xFE8C}, /* YEH HAMZA */
    {0x0627, 0xFE8D, 0xFE8E, 0,      0     }, /* ALEF */
    {0x0628, 0xFE8F, 0xFE90, 0xFE91, 0xFE92}, /* BEH */
    {0x0629, 0xFE93, 0xFE94, 0,      0     }, /* TEH MARBUTA */
    {0x062A, 0xFE95, 0xFE96, 0xFE97, 0xFE98}, /* TEH */
    {0x062B, 0xFE99, 0xFE9A, 0xFE9B, 0xFE9C}, /* THEH */
    {0x062C, 0xFE9D, 0xFE9E, 0xFE9F, 0xFEA0}, /* JEEM */
    {0x062D, 0xFEA1, 0xFEA2, 0xFEA3, 0xFEA4}, /* HAH */
    {0x062E, 0xFEA5, 0xFEA6, 0xFEA7, 0xFEA8}, /* KHAH */
    {0x062F, 0xFEA9, 0xFEAA, 0,      0     }, /* DAL */
    {0x0630, 0xFEAB, 0xFEAC, 0,      0     }, /* THAL */
    {0x0631, 0xFEAD, 0xFEAE, 0,      0     }, /* REH */
    {0x0632, 0xFEAF, 0xFEB0, 0,      0     }, /* ZAIN */
    {0x0633, 0xFEB1, 0xFEB2, 0xFEB3, 0xFEB4}, /* SEEN */
    {0x0634, 0xFEB5, 0xFEB6, 0xFEB7, 0xFEB8}, /* SHEEN */
    {0x0635, 0xFEB9, 0xFEBA, 0xFEBB, 0xFEBC}, /* SAD */
    {0x0636, 0xFEBD, 0xFEBE, 0xFEBF, 0xFEC0}, /* DAD */
    {0x0637, 0xFEC1, 0xFEC2, 0xFEC3, 0xFEC4}, /* TAH */
    {0x0638, 0xFEC5, 0xFEC6, 0xFEC7, 0xFEC8}, /* ZAH */
    {0x0639, 0xFEC9, 0xFECA, 0xFECB, 0xFECC}, /* AIN */
    {0x063A, 0xFECD, 0xFECE, 0xFECF, 0xFED0}, /* GHAIN */
    {0x0640, 0x0640, 0x0640, 0x0640, 0x0640}, /* TATWEEL */
    {0x0641, 0xFED1, 0xFED2, 0xFED3, 0xFED4}, /* FEH */
    {0x0642, 0xFED5, 0xFED6, 0xFED7, 0xFED8}, /* QAF */
    {0x0643, 0xFED9, 0xFEDA, 0xFEDB, 0xFEDC}, /* KAF */
    {0x0644, 0xFEDD, 0xFEDE, 0xFEDF, 0xFEE0}, /* LAM */
    {0x0645, 0xFEE1, 0xFEE2, 0xFEE3, 0xFEE4}, /* MEEM */
    {0x0646, 0xFEE5, 0xFEE6, 0xFEE7, 0xFEE8}, /* NOON */
    {0x0647, 0xFEE9, 0xFEEA, 0xFEEB, 0xFEEC}, /* HEH */
    {0x0648, 0xFEED, 0xFEEE, 0,      0     }, /* WAW */
    {0x0649, 0xFEEF, 0xFEF0, 0,      0     }, /* ALEF MAKSURA */
    {0x064A, 0xFEF1, 0xFEF2, 0xFEF3, 0xFEF4}, /* YEH */
    /* Persian & Urdu extensions */
    {0x0679, 0xFB66, 0xFB67, 0xFB68, 0xFB69}, /* TTEH (Urdu) */
    {0x067E, 0xFB56, 0xFB57, 0xFB58, 0xFB59}, /* PEH */
    {0x0686, 0xFB7A, 0xFB7B, 0xFB7C, 0xFB7D}, /* TCHEH */
    {0x0688, 0xFB88, 0xFB89, 0,      0     }, /* DDAL (Urdu) */
    {0x0691, 0xFB8C, 0xFB8D, 0,      0     }, /* RREH (Urdu) */
    {0x0698, 0xFB8A, 0xFB8B, 0,      0     }, /* JEH */
    {0x06A9, 0xFB8E, 0xFB8F, 0xFB90, 0xFB91}, /* KEHEH */
    {0x06AF, 0xFB92, 0xFB93, 0xFB94, 0xFB95}, /* GAF */
    {0x06BA, 0xFB9E, 0xFB9F, 0,      0     }, /* NOON GHUNNA (Urdu) */
    {0x06C1, 0xFBA6, 0xFBA7, 0xFBA8, 0xFBA9}, /* HEH GOAL (Urdu) */
    {0x06CC, 0xFBFC, 0xFBFD, 0xFBFE, 0xFBFF}, /* FARSI YEH */
    {0x06D2, 0xFBAE, 0xFBAF, 0,      0     }, /* YEH BARREE (Urdu) */
};

static const ArForm *find_ar_form(uint32_t cp) {
    for (size_t i = 0; i < sizeof(k_ar_forms) / sizeof(k_ar_forms[0]); i++) {
        if (k_ar_forms[i].cp == cp) return &k_ar_forms[i];
    }
    return NULL;
}

static int decode_utf8(const char *s, uint32_t *out, int cap) {
    int n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && n < cap) {
        uint32_t cp = 0;
        if (*p < 0x80) { cp = *p++; }
        else if ((*p & 0xE0) == 0xC0 && p[1]) {
            cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
            p += 2;
        } else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
            cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
            p += 3;
        } else if ((*p & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
            cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
                 ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
            p += 4;
        } else { p++; continue; }
        out[n++] = cp;
    }
    return n;
}

static bool is_ltr_token_char(uint32_t cp) {
    return (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
           cp == '.' || cp == '/' || cp == '_' || cp == '-' || cp == ':' || cp == '%';
}

/* Decode UTF-8, apply Arabic contextual shaping + Lam-Alef ligatures, and reorder RTL visual runs */
static int shape_utf8_to_visual(const char *utf8, uint32_t *vis, int cap) {
    uint32_t raw[256];
    int rn = decode_utf8(utf8, raw, 256);
    if (rn <= 0) return 0;

    bool has_ar = false;
    for (int i = 0; i < rn; i++) {
        if (is_arabic_cp(raw[i])) { has_ar = true; break; }
    }
    if (!has_ar) {
        int c = rn < cap ? rn : cap;
        memcpy(vis, raw, (size_t)c * sizeof(uint32_t));
        return c;
    }

    uint32_t shaped[256];
    int sn = 0;
    for (int i = 0; i < rn && sn < 256; i++) {
        uint32_t cp = raw[i];
        /* Lam-Alef ligatures */
        if (cp == 0x0644 && i + 1 < rn) {
            uint32_t nxt = raw[i + 1];
            uint16_t lig_iso = 0, lig_fin = 0;
            if (nxt == 0x0622) { lig_iso = 0xFEF5; lig_fin = 0xFEF6; }
            else if (nxt == 0x0623) { lig_iso = 0xFEF7; lig_fin = 0xFEF8; }
            else if (nxt == 0x0625) { lig_iso = 0xFEF9; lig_fin = 0xFEFA; }
            else if (nxt == 0x0627) { lig_iso = 0xFEFB; lig_fin = 0xFEFC; }
            if (lig_iso) {
                const ArForm *pf = (i > 0) ? find_ar_form(raw[i - 1]) : NULL;
                bool conn_prev = (pf && pf->ini != 0);
                shaped[sn++] = conn_prev ? lig_fin : lig_iso;
                i++;
                continue;
            }
        }
        const ArForm *f = find_ar_form(cp);
        if (!f) {
            /* Mirror brackets in RTL */
            if (cp == '(') cp = ')';
            else if (cp == ')') cp = '(';
            shaped[sn++] = cp;
            continue;
        }
        const ArForm *pf = (i > 0) ? find_ar_form(raw[i - 1]) : NULL;
        const ArForm *nf = (i + 1 < rn) ? find_ar_form(raw[i + 1]) : NULL;
        bool conn_prev = (pf && pf->ini != 0);
        bool conn_next = (nf != NULL && f->ini != 0);
        if (conn_prev && conn_next && f->med) shaped[sn++] = f->med;
        else if (conn_prev && f->fin) shaped[sn++] = f->fin;
        else if (conn_next && f->ini) shaped[sn++] = f->ini;
        else shaped[sn++] = f->iso;
    }

    /* Visual RTL reversal while keeping embedded LTR words/numbers (PS5, PKG, 1.0.0) in LTR order */
    int out_n = sn < cap ? sn : cap;
    for (int i = 0; i < out_n; i++) {
        vis[i] = shaped[sn - 1 - i];
    }
    int i = 0;
    while (i < out_n) {
        if (is_ltr_token_char(vis[i])) {
            int start = i;
            while (i < out_n && (is_ltr_token_char(vis[i]) ||
                   (vis[i] == ' ' && i + 1 < out_n && is_ltr_token_char(vis[i + 1])))) {
                i++;
            }
            int end = i - 1;
            while (end > start && vis[end] == ' ') end--;
            for (int l = start, r = end; l < r; l++, r--) {
                uint32_t tmp = vis[l]; vis[l] = vis[r]; vis[r] = tmp;
            }
        } else {
            i++;
        }
    }
    return out_n;
}

static const CachedGlyph *get_glyph(uint32_t cp, int px_size, bool bold) {
    bool ar = is_arabic_cp(cp);
    bool ext = (!ar && cp >= 0x0100);
    FT_Face face = ar  ? (bold ? g_ft_ar_bold : g_ft_ar_reg)
                 : ext ? (bold ? g_ft_ext_bold : g_ft_ext_reg)
                       : (bold ? g_ft_bold : g_ft_reg);
    if (!face) face = bold ? g_ft_bold : g_ft_reg;
    if (!face) return NULL;
    uint64_t key = ((uint64_t)(bold ? 1 : 0) << 32) | ((uint64_t)(px_size & 0xFF) << 24) | (cp & 0xFFFFFFu);
    for (int i = 0; i < g_glyph_count; i++) {
        if (g_glyphs[i].key == key) return &g_glyphs[i];
    }

    FT_Set_Pixel_Sizes(face, 0, (FT_UInt)px_size);
    if (FT_Load_Char(face, cp, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0) return NULL;

    int slot = g_glyph_count < GLYPH_CACHE_CAP ? g_glyph_count++ : (int)(key % GLYPH_CACHE_CAP);
    if (g_glyphs[slot].alpha) {
        free(g_glyphs[slot].alpha);
        g_glyphs[slot].alpha = NULL;
    }

    FT_GlyphSlot g = face->glyph;
    CachedGlyph *cg = &g_glyphs[slot];
    cg->key = key;
    cg->w = (int)g->bitmap.width;
    cg->h = (int)g->bitmap.rows;
    cg->left = g->bitmap_left;
    cg->top = g->bitmap_top;
    cg->adv = (int)(g->advance.x >> 6);
    if (cg->w > 0 && cg->h > 0) {
        cg->alpha = (uint8_t *)malloc((size_t)cg->w * cg->h);
        if (cg->alpha) {
            for (int r = 0; r < cg->h; r++) {
                memcpy(cg->alpha + r * cg->w,
                       g->bitmap.buffer + r * g->bitmap.pitch,
                       (size_t)cg->w);
            }
        }
    }
    return cg;
}

int np_text_measure(const char *text, int px_size, bool bold) {
    if (!text) return 0;
    uint32_t vis[256];
    int n = shape_utf8_to_visual(text, vis, 256);
    int w = 0;
    for (int i = 0; i < n; i++) {
        const CachedGlyph *cg = get_glyph(vis[i], px_size, bold);
        w += cg ? cg->adv : (px_size / 2);
    }
    return w;
}

static int g_text_clip_x0 = 0;
static int g_text_clip_x1 = NP_SCREEN_W;
static int g_text_clip_fade = 0;

void np_text_set_clip_x(int x0, int x1, int fade_px) {
    if (x0 < 0) x0 = 0;
    if (x1 > NP_SCREEN_W) x1 = NP_SCREEN_W;
    if (x1 <= x0) { g_text_clip_x0 = 0; g_text_clip_x1 = NP_SCREEN_W; g_text_clip_fade = 0; return; }
    g_text_clip_x0 = x0;
    g_text_clip_x1 = x1;
    g_text_clip_fade = fade_px > 0 ? fade_px : 0;
}

void np_text_draw(int x, int y, const char *text, int px_size, bool bold, uint32_t col) {
    if (!text) return;
    uint32_t vis[256];
    int n = shape_utf8_to_visual(text, vis, 256);
    int pen_x = x;
    int baseline_y = y + px_size;
    uint32_t base_a = (col >> 24) & 0xFF;
    uint32_t rgb = col & 0x00FFFFFFu;

    for (int i = 0; i < n; i++) {
        const CachedGlyph *cg = get_glyph(vis[i], px_size, bold);
        if (!cg) { pen_x += px_size / 2; continue; }
        if (cg->alpha) {
            int gx = pen_x + cg->left;
            int gy = baseline_y - cg->top;
            for (int r = 0; r < cg->h; r++) {
                int py = gy + r;
                if ((unsigned)py >= NP_SCREEN_H) continue;
                uint32_t *drow = &g_backbuf[py * NP_SCREEN_W];
                const uint8_t *arow = cg->alpha + r * cg->w;
                for (int c = 0; c < cg->w; c++) {
                    int px = gx + c;
                    if (px < g_text_clip_x0 || px >= g_text_clip_x1) continue;
                    /* Exact linear FreeType coverage for razor-sharp, halo-free text */
                    uint32_t ga = arow[c];
                    uint32_t a = (ga * base_a + 127) / 255;
                    if (g_text_clip_fade > 0 && a > 0) {
                        int dl = px - g_text_clip_x0;
                        int dr = (g_text_clip_x1 - 1) - px;
                        int dm = dl < dr ? dl : dr;
                        if (dm < g_text_clip_fade) a = (a * (uint32_t)dm) / (uint32_t)g_text_clip_fade;
                    }
                    if (a > 0) drow[px] = blend_pixel(drow[px], rgb | (a << 24));
                }
            }
        }
        pen_x += cg->adv;
    }
}

void np_text_draw_clipped(int x, int y, int max_w, const char *text, int px_size, bool bold, uint32_t col) {
    if (!text || max_w <= 0) return;
    char buf[256];
    strncpy(buf, text, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    if (np_text_measure(buf, px_size, bold) <= max_w) {
        np_text_draw(x, y, buf, px_size, bold, col);
        return;
    }
    size_t len = strlen(buf);
    while (len > 4) {
        /* Step back cleanly over UTF-8 continuation bytes (10xxxxxx) */
        len--;
        while (len > 3 && ((unsigned char)buf[len] & 0xC0) == 0x80) len--;
        buf[len] = '\0';
        char tmp[264];
        snprintf(tmp, sizeof(tmp), "%s...", buf);
        if (np_text_measure(tmp, px_size, bold) <= max_w) {
            np_text_draw(x, y, tmp, px_size, bold, col);
            return;
        }
    }
    np_text_draw(x, y, buf, px_size, bold, col);
}

void np_text_draw_wrapped(int x, int y, int max_w, int max_lines, const char *text, int px_size, bool bold, uint32_t col) {
    if (!text || max_lines <= 0) return;
    int line_h = px_size + 10;
    const char *p = text;
    for (int line = 0; line < max_lines && *p; line++) {
        while (*p == ' ') p++;
        if (!*p) break;
        char buf[256];
        int len = 0;
        int last_space = -1;
        while (p[len] && p[len] != '\n' && len < 240) {
            buf[len] = p[len];
            buf[len + 1] = '\0';
            if (p[len] == ' ') last_space = len;
            if (np_text_measure(buf, px_size, bold) > max_w) {
                if (last_space > 0) len = last_space;
                break;
            }
            len++;
        }
        buf[len] = '\0';
        np_text_draw(x, y + line * line_h, buf, px_size, bold, col);
        p += len;
        if (*p == '\n') p++;
    }
}

int np_gfx_measure_ps_btn(const char *symbol, const char *label) {
    int pill_w = 36;
    if (strcmp(symbol, "X") == 0 && g_ico_x.pixels) pill_w = g_ico_x.w;
    else if (strcmp(symbol, "O") == 0 && g_ico_o.pixels) pill_w = g_ico_o.w;
    else if (strcmp(symbol, "SQR") == 0 && g_ico_sqr.pixels) pill_w = g_ico_sqr.w;
    else if (strcmp(symbol, "TRI") == 0 && g_ico_tri.pixels) pill_w = g_ico_tri.w;
    else if (strcmp(symbol, "L1/R1") == 0 && g_ico_l1.pixels && g_ico_r1.pixels) pill_w = g_ico_l1.w + 6 + g_ico_r1.w;
    else if (strcmp(symbol, "L2/R2") == 0 && g_ico_l2.pixels && g_ico_r2.pixels) pill_w = g_ico_l2.w + 6 + g_ico_r2.w;
    else if (strcmp(symbol, "L2") == 0 && g_ico_l2.pixels) pill_w = g_ico_l2.w;
    else if (strcmp(symbol, "R2") == 0 && g_ico_r2.pixels) pill_w = g_ico_r2.w;
    else if (strcmp(symbol, "OPT") == 0 && g_ico_opt.pixels) pill_w = g_ico_opt.w;
    else {
        pill_w = np_text_measure(symbol, 16, true) + 26;
        if (pill_w < 44) pill_w = 44;
    }
    if (label && *label) {
        return pill_w + 11 + np_text_measure(label, 20, false);
    }
    return pill_w;
}

void np_gfx_draw_ps_btn(int x, int y, const char *symbol, const char *label) {
    int pill_w = 36;
    if (strcmp(symbol, "X") == 0 && g_ico_x.pixels) {
        np_gfx_draw_img(&g_ico_x, x, y, g_ico_x.w, g_ico_x.h, 255);
        pill_w = g_ico_x.w;
    } else if (strcmp(symbol, "O") == 0 && g_ico_o.pixels) {
        np_gfx_draw_img(&g_ico_o, x, y, g_ico_o.w, g_ico_o.h, 255);
        pill_w = g_ico_o.w;
    } else if (strcmp(symbol, "SQR") == 0 && g_ico_sqr.pixels) {
        np_gfx_draw_img(&g_ico_sqr, x, y, g_ico_sqr.w, g_ico_sqr.h, 255);
        pill_w = g_ico_sqr.w;
    } else if (strcmp(symbol, "TRI") == 0 && g_ico_tri.pixels) {
        np_gfx_draw_img(&g_ico_tri, x, y, g_ico_tri.w, g_ico_tri.h, 255);
        pill_w = g_ico_tri.w;
    } else if (strcmp(symbol, "L1/R1") == 0 && g_ico_l1.pixels && g_ico_r1.pixels) {
        np_gfx_draw_img(&g_ico_l1, x, y, g_ico_l1.w, g_ico_l1.h, 255);
        np_gfx_draw_img(&g_ico_r1, x + g_ico_l1.w + 6, y, g_ico_r1.w, g_ico_r1.h, 255);
        pill_w = g_ico_l1.w + 6 + g_ico_r1.w;
    } else if (strcmp(symbol, "L2/R2") == 0 && g_ico_l2.pixels && g_ico_r2.pixels) {
        np_gfx_draw_img(&g_ico_l2, x, y, g_ico_l2.w, g_ico_l2.h, 255);
        np_gfx_draw_img(&g_ico_r2, x + g_ico_l2.w + 6, y, g_ico_r2.w, g_ico_r2.h, 255);
        pill_w = g_ico_l2.w + 6 + g_ico_r2.w;
    } else if (strcmp(symbol, "L2") == 0 && g_ico_l2.pixels) {
        np_gfx_draw_img(&g_ico_l2, x, y, g_ico_l2.w, g_ico_l2.h, 255);
        pill_w = g_ico_l2.w;
    } else if (strcmp(symbol, "R2") == 0 && g_ico_r2.pixels) {
        np_gfx_draw_img(&g_ico_r2, x, y, g_ico_r2.w, g_ico_r2.h, 255);
        pill_w = g_ico_r2.w;
    } else if (strcmp(symbol, "OPT") == 0 && g_ico_opt.pixels) {
        np_gfx_draw_img(&g_ico_opt, x, y, g_ico_opt.w, g_ico_opt.h, 255);
        pill_w = g_ico_opt.w;
    } else {
        pill_w = np_text_measure(symbol, 16, true) + 26;
        if (pill_w < 44) pill_w = 44;
        np_gfx_round_rect(x, y + 4, pill_w, 28, 12, np_rgba(24, 30, 44, 240));
        np_gfx_round_rect_outline(x, y + 4, pill_w, 28, 12, 2, np_rgba(180, 210, 245, 190));
        int sw = np_text_measure(symbol, 16, true);
        np_text_draw(x + (pill_w - sw) / 2, y + 8, symbol, 16, true, np_rgba(245, 248, 255, 255));
    }
    if (label && *label) {
        np_text_draw(x + pill_w + 11, y + 7, label, 20, false, np_rgba(230, 238, 250, 255));
    }
}

void np_ps5_notify(const char *fmt, ...) {
    struct {
        uint8_t reserved[45];
        char message[3075];
    } req;
    memset(&req, 0, sizeof(req));
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(req.message, sizeof(req.message), fmt, ap);
    va_end(ap);
    (void)sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}
