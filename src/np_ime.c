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

static bool g_ime_tried = false;
static fn_ime_init_t   p_ime_init   = NULL;
static fn_ime_status_t p_ime_status = NULL;
static fn_ime_result_t p_ime_result = NULL;
static fn_ime_term_t   p_ime_term   = NULL;

static bool load_ime(void) {
    if (g_ime_tried) return p_ime_init != NULL;
    g_ime_tried = true;

    const uint16_t mod_id = 0x0096; /* SCE_SYSMODULE_IME_DIALOG */
    (void)sceSysmoduleLoadModule(mod_id);
    int h = -1;
    if (sceSysmoduleGetModuleHandleInternal(mod_id, &h) != 0 || h < 0) {
        (void)sceSysmoduleGetModuleHandleInternal(0x80000000u | mod_id, &h);
    }
    if (h < 0) return false;

    (void)sceKernelDlsym(h, "sceImeDialogInit", (void **)&p_ime_init);
    (void)sceKernelDlsym(h, "sceImeDialogGetStatus", (void **)&p_ime_status);
    (void)sceKernelDlsym(h, "sceImeDialogGetResult", (void **)&p_ime_result);
    (void)sceKernelDlsym(h, "sceImeDialogTerm", (void **)&p_ime_term);
    return p_ime_init && p_ime_status && p_ime_result && p_ime_term;
}

static void ascii_to_utf16(const char *src, uint16_t *dst, size_t max_chars) {
    size_t i = 0;
    if (src) {
        for (; src[i] && i + 1 < max_chars; i++) {
            dst[i] = (uint16_t)(unsigned char)src[i];
        }
    }
    dst[i] = 0;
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

    uint16_t wtitle[128];
    uint16_t wtext[512];
    ascii_to_utf16(title ? title : "Enter Text", wtitle, 128);
    ascii_to_utf16(initial_text ? initial_text : "", wtext, 512);

    int32_t uid = 0x10000000;
    (void)sceUserServiceGetInitialUser(&uid);

    SceImeDialogParam p;
    memset(&p, 0, sizeof(p));
    p.userId = uid;
    p.type = 4; /* SCE_IME_TYPE_URL */
    p.enterLabel = 0;
    p.maxTextLength = (uint32_t)(out_cap > 511 ? 511 : out_cap - 1);
    p.inputTextBuffer = wtext;
    p.posx = 1920.0f * 0.5f;
    p.posy = 1080.0f * 0.5f;
    p.horizontalAlignment = 1;
    p.verticalAlignment = 1;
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
