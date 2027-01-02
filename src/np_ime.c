#include "np_ime.h"
#include <stdint.h>
#include <string.h>

extern int sceSysmoduleLoadModule(uint16_t id);
extern int sceSysmoduleGetModuleHandleInternal(uint32_t id, int *handle);
extern int sceKernelDlsym(int handle, const char *symbol, void **addr);
extern int sceUserServiceGetInitialUser(int32_t *user_id);
extern int sceKernelUsleep(uint32_t usec);

typedef struct {
    int32_t userId;
    uint32_t type;
    uint64_t supportedLanguages;
    uint32_t enterLabel;
    uint32_t inputMethod;
    void *filter;
    uint32_t option;
    uint32_t maxTextLength;
    uint16_t *inputTextBuffer;
    float posx;
    float posy;
    uint32_t horizontalAlignment;
    uint32_t verticalAlignment;
    const uint16_t *placeholder;
    const uint16_t *title;
    int8_t reserved[16];
} SceImeDialogParam;

typedef struct {
    int32_t endstatus;
    int8_t reserved[12];
} SceImeDialogResult;

typedef int32_t (*fn_ime_init_t)(const SceImeDialogParam *, const void *);
typedef int32_t (*fn_ime_status_t)(void);
typedef int32_t (*fn_ime_result_t)(SceImeDialogResult *);
typedef int32_t (*fn_ime_term_t)(void);
typedef int32_t (*fn_common_init_t)(void);

static bool g_ime_tried = false;
static fn_ime_init_t    p_ime_init    = NULL;
static fn_ime_status_t  p_ime_status  = NULL;
static fn_ime_result_t  p_ime_result  = NULL;
static fn_ime_term_t    p_ime_term    = NULL;
static fn_common_init_t p_common_init = NULL;

static bool load_ime(void) {
    if (g_ime_tried) return p_ime_init != NULL;
    g_ime_tried = true;

    /* Load libSceCommonDialog (0x0080) and libSceImeDialog (0x0096) */
    const uint16_t cd_id  = 0x0080;
    const uint16_t mod_id = 0x0096; /* SCE_SYSMODULE_IME_DIALOG */
    (void)sceSysmoduleLoadModule(cd_id);
    (void)sceSysmoduleLoadModule(mod_id);

    int ch = -1;
    if (sceSysmoduleGetModuleHandleInternal(cd_id, &ch) != 0 || ch < 0)
        (void)sceSysmoduleGetModuleHandleInternal(0x80000000u | cd_id, &ch);
    if (ch >= 0)
        (void)sceKernelDlsym(ch, "sceCommonDialogInitialize", (void **)&p_common_init);

    int h = -1;
    if (sceSysmoduleGetModuleHandleInternal(mod_id, &h) != 0 || h < 0) {
        (void)sceSysmoduleGetModuleHandleInternal(0x80000000u | mod_id, &h);
    }
    if (h < 0) return false;

    (void)sceKernelDlsym(h, "sceImeDialogInit", (void **)&p_ime_init);
    (void)sceKernelDlsym(h, "sceImeDialogGetStatus", (void **)&p_ime_status);
    (void)sceKernelDlsym(h, "sceImeDialogGetResult", (void **)&p_ime_result);
    (void)sceKernelDlsym(h, "sceImeDialogTerm", (void **)&p_ime_term);
    if (!p_common_init)
        (void)sceKernelDlsym(h, "sceCommonDialogInitialize", (void **)&p_common_init);
    return p_ime_init && p_ime_status && p_ime_result && p_ime_term;
}

static void utf8_to_utf16(const char *src, uint16_t *dst, size_t max_chars) {
    size_t o = 0;
    if (src) {
        const unsigned char *p = (const unsigned char *)src;
        while (*p && o + 1 < max_chars) {
            uint32_t cp;
            if (*p < 0x80) { cp = *p++; }
            else if ((*p & 0xE0) == 0xC0 && p[1]) { cp = ((*p & 0x1Fu) << 6) | (p[1] & 0x3Fu); p += 2; }
            else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) { cp = ((*p & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu); p += 3; }
            else { cp = '?'; p++; }
            if (cp <= 0xFFFF) dst[o++] = (uint16_t)cp;
        }
    }
    dst[o] = 0;
}

static void utf16_to_ascii(const uint16_t *src, char *dst, size_t cap) {
    size_t i = 0;
    for (; src[i] && i + 1 < cap; i++) {
        uint16_t c = src[i];
        dst[i] = (c < 128) ? (char)c : '?';
    }
    dst[i] = '\0';
}

bool np_ime_prompt(const char *title, const char *initial_text, char *out_buf, size_t out_cap) {
    if (!load_ime()) return false;
    if (p_common_init) (void)p_common_init();

    uint16_t wtitle[128];
    uint16_t wtext[512];
    utf8_to_utf16(title ? title : "Enter Text", wtitle, 128);
    utf8_to_utf16(initial_text ? initial_text : "", wtext, 512);

    int32_t uid = -1;
    (void)sceUserServiceGetInitialUser(&uid);

    SceImeDialogParam p;
    memset(&p, 0, sizeof(p));
    p.userId = uid;
    p.type = 0; /* SCE_IME_TYPE_DEFAULT (supports email @, ., codes, etc.) */
    p.enterLabel = 0;
    p.maxTextLength = (uint32_t)(out_cap > 511 ? 511 : out_cap - 1);
    p.inputTextBuffer = wtext;
    p.posx = 960.0f;
    p.posy = 1040.0f;
    p.horizontalAlignment = 1;
    p.verticalAlignment = 2;
    p.title = wtitle;

    if (p_ime_init(&p, NULL) < 0) return false;

    for (;;) {
        int32_t st = p_ime_status();
        if (st == 2 || st <= 0) break;
        sceKernelUsleep(16000);
    }

    SceImeDialogResult res;
    memset(&res, 0, sizeof(res));
    (void)p_ime_result(&res);
    (void)p_ime_term();

    if (res.endstatus == 0) {
        utf16_to_ascii(wtext, out_buf, out_cap);
        return true;
    }
    return false;
}
