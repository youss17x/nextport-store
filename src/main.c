#include "np_types.h"
#include "np_gfx.h"
#include "np_pad.h"
#include "np_net.h"
#include "np_ime.h"
#include "np_audio.h"
#include "np_lang.h"
#include "np_qr_codes.h"
#include "np_badge_ps5.h"
#include "np_tabs_bg.h"
static uint32_t *g_tabs_bg_onion = NULL;

/* Feature flag: 0 = Direct PS5 Install only (Download button permanently removed) */
#define NP_ENABLE_DISK_DOWNLOAD 0

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/mount.h>
#include <unistd.h>

extern int sceSystemServiceParamGetInt(int32_t param_id, int32_t *value);
extern int sceSystemServiceLoadExec(const char *path, char *const argv[]);
extern int _fstatfs(int fd, struct statfs *buf);

__attribute__((used, visibility("default"))) size_t sceLibcHeapSize = 128 * 1024 * 1024;
__attribute__((used, visibility("default"))) unsigned int sceLibcHeapExtendedAlloc = 1;

static const char *k_cats[] = {
    "All", "Action", "Adventure", "Racing", "Sports", "Installed", "Updates", "Favorites"
};
static const int k_cat_count = 8;
static int32_t g_ps5_sys_lang = 1; /* Default EN-US if syscall unavailable */

/* Real live PS5 disk space metrics (populated via statvfs) */
static double g_int_total_gb = 0.0, g_int_free_gb = 0.0, g_int_used_gb = 0.0;
static double g_usb_total_gb = 0.0, g_usb_free_gb = 0.0, g_usb_used_gb = 0.0;

#define NP_MAX_LOCAL_PKGS 32
typedef struct {
    char name[128];
    char full_path[320];
    char drive_label[32];
    uint64_t size_bytes;
} LocalPkg;

static NpApp g_app;
static NpImage g_ps5_badge;
static float g_tile_scroll_x = 0.0f;
static float g_exit_hold = 0.0f; /* 0..1 progress while holding Circle to exit */
static float g_disc_anim[NP_MAX_GAMES];
static float g_grid_anim[NP_MAX_GAMES];

/* Returns true if game is currently downloading or installing (either PS5 BGFT queue or direct disk download).
   Sets *out_pct in [0.0f..1.0f], or -1.0f when indeterminate (starting / installing phase). */
static bool get_game_install_progress(const NpGame *g, float *out_pct) {
    if (!g || !g->id[0]) return false;
    for (int i = 0; i < g_app.bgft_track_count; i++) {
        const NpBgftTrack *t = &g_app.bgft_tracks[i];
        if (t->active && strcmp(g->id, t->tid) == 0) {
            if (t->total > 0) {
                float p = (float)((double)t->downloaded / (double)t->total);
                if (p < 0.0f) p = 0.0f;
                if (p > 1.0f) p = 1.0f;
                *out_pct = (p < 0.01f) ? -1.0f : p;
            } else {
                *out_pct = -1.0f;
            }
            return true;
        }
    }
    if ((g_app.dl.status == NP_DL_RUNNING || g_app.dl.status == NP_DL_INSTALLING) &&
        g_app.dl.title_id[0] && strcmp(g->id, g_app.dl.title_id) == 0) {
        if (g_app.dl.status == NP_DL_INSTALLING) {
            *out_pct = -1.0f;
        } else if (g_app.dl.total > 0) {
            float p = (float)((double)g_app.dl.downloaded / (double)g_app.dl.total);
            if (p < 0.0f) p = 0.0f;
            if (p > 1.0f) p = 1.0f;
            *out_pct = (p < 0.01f) ? -1.0f : p;
        } else {
            *out_pct = -1.0f;
        }
        return true;
    }
    return false;
}

/* Static BSS 3-slot full-HD 1920x740 Hero Backdrop cache (ZERO heap usage, instant reuse + silky 60 FPS cross-fade!) */
#define NP_HERO_H 740
#define NP_HERO_SLOTS 16
static uint32_t g_hero_fallback_slots[3][NP_SCREEN_W * NP_HERO_H];
static uint32_t *g_hero_slots[NP_HERO_SLOTS];
static uint32_t *g_hero_onion_pool = NULL;
static bool g_hero_pool_init = false;
static uint32_t g_hero_slot_tick[NP_HERO_SLOTS];
static uint32_t g_hero_lru_clock = 0;
static volatile int g_hero_active_slot = -1;
static volatile int g_hero_prev_slot = -1;
static volatile uint32_t g_hero_seq = 0;
static float g_hero_fade = 1.0f;
static uint32_t g_hero_seen_seq = 0;
static char g_hero_slot_id[NP_HERO_SLOTS][32];
static char g_hero_loaded_id[32] = "";

static LocalPkg g_local_pkgs[NP_MAX_LOCAL_PKGS];
static int g_local_pkg_count = 0;
static double g_local_pkg_total_gb = 0.0;
static bool g_usb_connected = false;
static int g_del_confirm_btn = 0; /* 0 = No / Cancel (safe default), 1 = Yes / Delete */
static int g_dl_dest_btn = 0;     /* 0 = Internal SSD, 1 = External USB */

/* Always-on subtle DualSense haptic pulse + DualSense controller speaker UI SFX */
static void ui_feedback_move(void) {
    np_pad_rumble_tick(14, 0, 2);
    np_audio_play_sfx(NP_SFX_MOVE);
}

static void ui_feedback_select(void) {
    np_pad_rumble_tick(24, 0, 3);
    np_audio_play_sfx(NP_SFX_SELECT);
}

static void ui_feedback_back(void) {
    np_pad_rumble_tick(18, 0, 2);
    np_audio_play_sfx(NP_SFX_BACK);
}

static void ui_feedback_install(void) {
    np_pad_rumble_tick(45, 18, 5);
    np_audio_play_sfx(NP_SFX_INSTALL);
}

static void ui_feedback_error(void) {
    np_pad_rumble_tick(60, 28, 6);
    np_audio_play_sfx(NP_SFX_ERROR);
}

static void show_toast(const char *msg, bool is_error) {
    strncpy(g_app.toast_msg, msg, sizeof(g_app.toast_msg) - 1);
    g_app.toast_msg[sizeof(g_app.toast_msg) - 1] = '\0';
    g_app.toast_frames = 210;
    g_app.toast_is_error = is_error;
}

static void scan_dir_pkgs_into(const char *dir_path, const char *drive_lbl, LocalPkg *out, int *out_count) {
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && *out_count < NP_MAX_LOCAL_PKGS) {
        if (e->d_name[0] == '.') continue;
        size_t len = strlen(e->d_name);
        if (len < 5 || strcasecmp(e->d_name + len - 4, ".pkg") != 0) continue;
        char full[320];
        snprintf(full, sizeof(full), "%s/%s", dir_path, e->d_name);
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        LocalPkg *lp = &out[(*out_count)++];
        strncpy(lp->name, e->d_name, sizeof(lp->name) - 1);
        lp->name[sizeof(lp->name) - 1] = '\0';
        strncpy(lp->full_path, full, sizeof(lp->full_path) - 1);
        lp->full_path[sizeof(lp->full_path) - 1] = '\0';
        strncpy(lp->drive_label, drive_lbl, sizeof(lp->drive_label) - 1);
        lp->drive_label[sizeof(lp->drive_label) - 1] = '\0';
        lp->size_bytes = (uint64_t)st.st_size;
    }
    closedir(d);
}

static volatile int g_storage_scan_busy = 0;
static volatile int g_storage_scan_pending = 0;

static void *storage_refresh_worker(void *arg) {
    (void)arg;
    for (;;) {
        g_storage_scan_pending = 0;

        struct stat st;
        bool usb_ok = (stat("/mnt/usb0", &st) == 0 && S_ISDIR(st.st_mode));

        LocalPkg tmp_pkgs[NP_MAX_LOCAL_PKGS];
        int tmp_count = 0;
        memset(tmp_pkgs, 0, sizeof(tmp_pkgs));
        scan_dir_pkgs_into(NP_PKG_DIR, "Internal (/data/pkg)", tmp_pkgs, &tmp_count);
        if (usb_ok) {
            scan_dir_pkgs_into("/mnt/usb0", "USB Drive 0", tmp_pkgs, &tmp_count);
        }
        uint64_t total_bytes = 0;
        for (int i = 0; i < tmp_count; i++) total_bytes += tmp_pkgs[i].size_bytes;
        double tmp_total_gb = (double)total_bytes / (1024.0 * 1024.0 * 1024.0);

        double int_tot = g_int_total_gb, int_free = g_int_free_gb, int_used = g_int_used_gb;
        double usb_tot = 0.0, usb_free = 0.0, usb_used = 0.0;

        /* Query live Internal (/data) & USB (/mnt/usb0) free/used disk space via libkernel _fstatfs */
        {
            struct statfs sf;
            int fd = open("/data", O_RDONLY);
            if (fd >= 0) {
                memset(&sf, 0, sizeof(sf));
                if (_fstatfs(fd, &sf) == 0 && sf.f_blocks > 0 && sf.f_bsize > 0) {
                    double bsz = (double)sf.f_bsize;
                    int_tot  = ((double)sf.f_blocks * bsz) / (1024.0 * 1024.0 * 1024.0);
                    int_free = ((double)(sf.f_bavail > 0 ? sf.f_bavail : 0) * bsz) / (1024.0 * 1024.0 * 1024.0);
                    int_used = int_tot - int_free;
                    if (int_used < 0.0) int_used = 0.0;
                }
                close(fd);
            }
            if (usb_ok) {
                int ufd = open("/mnt/usb0", O_RDONLY);
                if (ufd >= 0) {
                    memset(&sf, 0, sizeof(sf));
                    if (_fstatfs(ufd, &sf) == 0 && sf.f_blocks > 0 && sf.f_bsize > 0) {
                        double bsz = (double)sf.f_bsize;
                        usb_tot  = ((double)sf.f_blocks * bsz) / (1024.0 * 1024.0 * 1024.0);
                        usb_free = ((double)(sf.f_bavail > 0 ? sf.f_bavail : 0) * bsz) / (1024.0 * 1024.0 * 1024.0);
                        usb_used = usb_tot - usb_free;
                        if (usb_used < 0.0) usb_used = 0.0;
                    }
                    close(ufd);
                }
            }
        }

        /* Publish results cleanly */
        g_usb_connected = usb_ok;
        g_int_total_gb  = int_tot;
        g_int_free_gb   = int_free;
        g_int_used_gb   = int_used;
        g_usb_total_gb  = usb_tot;
        g_usb_free_gb   = usb_free;
        g_usb_used_gb   = usb_used;
        g_local_pkg_total_gb = tmp_total_gb;
        memcpy(g_local_pkgs, tmp_pkgs, (size_t)tmp_count * sizeof(LocalPkg));
        g_local_pkg_count = tmp_count;

        if (!g_storage_scan_pending) break;
    }
    g_storage_scan_busy = 0;
    return NULL;
}

static void refresh_storage_and_pkgs(void) {
    if (__sync_lock_test_and_set(&g_storage_scan_busy, 1) != 0) {
        g_storage_scan_pending = 1;
        return;
    }
    pthread_t th;
    if (pthread_create(&th, NULL, storage_refresh_worker, NULL) == 0) {
        pthread_detach(th);
    } else {
        g_storage_scan_busy = 0;
    }
}

static void update_page_lightbar(void) {
    switch (g_app.page) {
        case NP_PAGE_DISCOVER:  np_pad_set_lightbar(0, 145, 255); break;  /* Official PS5 Blue */
        case NP_PAGE_BROWSE:    np_pad_set_lightbar(30, 115, 255); break;
        case NP_PAGE_DOWNLOADS: np_pad_set_lightbar(25, 225, 140); break;
        case NP_PAGE_SETTINGS:  np_pad_set_lightbar(180, 195, 220); break;
        default: break;
    }
}

static bool contains_ci(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return true;
    if (!hay || !hay[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        if (strncasecmp(p, needle, nlen) == 0) return true;
    }
    return false;
}

static void rebuild_filter(void) {
    g_app.filtered_count = 0;
    for (int i = 0; i < g_app.game_count; i++) {
        const NpGame *g = &g_app.games[i];
        bool ok = true;
        if (g_app.page == NP_PAGE_BROWSE) {
            if (g_app.browse_cat == 5) ok = g->installed;
            else if (g_app.browse_cat == 6) ok = (g->patch_url[0] != '\0');
            else if (g_app.browse_cat == 7) ok = g->favorite;
            else if (g_app.browse_cat > 0) ok = (strcasecmp(g->category, k_cats[g_app.browse_cat]) == 0);
            if (ok && g_app.search_query[0]) {
                ok = contains_ci(g->title, g_app.search_query) || contains_ci(g->id, g_app.search_query);
            }
        }
        if (ok) g_app.filtered_idx[g_app.filtered_count++] = i;
    }
    if (g_app.grid_sel >= g_app.filtered_count) {
        g_app.grid_sel = g_app.filtered_count > 0 ? g_app.filtered_count - 1 : 0;
    }
    if (g_app.grid_sel < 0) g_app.grid_sel = 0;
    if (g_app.disc_idx >= g_app.game_count) {
        g_app.disc_idx = g_app.game_count > 0 ? g_app.game_count - 1 : 0;
    }
}

static int library_game_count(void) {
    int n = 0;
    for (int i = 0; i < g_app.game_count; i++) {
        if (g_app.games[i].installed) n++;
    }
    return n;
}

static NpGame *library_game_at(int pos) {
    int n = 0;
    for (int i = 0; i < g_app.game_count; i++) {
        if (g_app.games[i].installed) {
            if (n == pos) return &g_app.games[i];
            n++;
        }
    }
    return NULL;
}

static NpGame *active_game(void) {
    if (g_app.page == NP_PAGE_DISCOVER) {
        if (g_app.game_count <= 0) return NULL;
        return &g_app.games[g_app.disc_idx];
    }
    if (g_app.page == NP_PAGE_DOWNLOADS) {
        int cnt = library_game_count();
        if (cnt <= 0) return NULL;
        if (g_app.dl_sel < 0) g_app.dl_sel = 0;
        if (g_app.dl_sel >= cnt) g_app.dl_sel = cnt - 1;
        return library_game_at(g_app.dl_sel);
    }
    if (g_app.filtered_count <= 0) return NULL;
    int idx = g_app.filtered_idx[g_app.grid_sel];
    if (idx < 0 || idx >= g_app.game_count) return NULL;
    return &g_app.games[idx];
}

static void __attribute__((unused)) clear_image_cache(void) {
    DIR *d = opendir(NP_DATA_DIR "/cache");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.') continue;
            char p[512];
            snprintf(p, sizeof(p), "%s/cache/%s", NP_DATA_DIR, e->d_name);
            unlink(p);
        }
        closedir(d);
    }
    for (int i = 0; i < g_app.game_count; i++) {
        np_img_free(&g_app.games[i].icon);
        np_img_free(&g_app.games[i].bg);
        g_app.games[i].icon_loaded = false;
        g_app.games[i].bg_loaded = false;
    }
    g_hero_active_slot = -1;
    g_hero_prev_slot = -1;
    g_hero_loaded_id[0] = '\0';
    for (int s = 0; s < NP_HERO_SLOTS; s++) {
        g_hero_slot_id[s][0] = '\0';
        g_hero_slot_tick[s] = 0;
    }
    show_toast("Image cache cleared", false);
}

static volatile int g_install_busy = 0;
static char         g_install_tid[32] = {0};
static char         g_last_queue_tid[32] = {0};
static time_t       g_last_queue_ts = 0;

static bool game_is_actively_downloading(const char *tid) {
    if (!tid || !tid[0]) return false;
    if (g_install_busy && strcmp(g_install_tid, tid) == 0) return true;
    if (g_last_queue_tid[0] && strcmp(g_last_queue_tid, tid) == 0 && (time(NULL) - g_last_queue_ts) < 8)
        return true;
    if ((g_app.dl.status == NP_DL_RUNNING || g_app.dl.status == NP_DL_INSTALLING) &&
        g_app.dl.title_id[0] && strcmp(g_app.dl.title_id, tid) == 0)
        return true;
    for (int i = 0; i < g_app.bgft_track_count; i++) {
        if (g_app.bgft_tracks[i].active && strcmp(g_app.bgft_tracks[i].tid, tid) == 0)
            return true;
    }
    return false;
}

static bool url_is_hb_zip(const char *u) {
    if (!u || !u[0]) return false;
    const char *q = strchr(u, '?');
    size_t n = q ? (size_t)(q - u) : strlen(u);
    return (n >= 4 && strncasecmp(u + n - 4, ".zip", 4) == 0);
}

static void hb_dl_begin(const NpGame *g) {
    memset(&g_app.dl, 0, sizeof(g_app.dl));
    strncpy(g_app.dl.title_id, g->id, sizeof(g_app.dl.title_id) - 1);
    strncpy(g_app.dl.game_title, g->title, sizeof(g_app.dl.game_title) - 1);
    g_app.dl.total = g->size_bytes;
    g_app.dl.status = NP_DL_RUNNING;
    snprintf(g_app.dl.status_msg, sizeof(g_app.dl.status_msg), "Downloading...");
    np_set_hb_dl_sink(&g_app.dl);
}

static void hb_dl_end(const char *tid, bool ok) {
    np_set_hb_dl_sink(NULL);
    g_app.dl.status = NP_DL_IDLE;
    if (ok && tid && tid[0]) {
        for (int i = 0; i < g_app.game_count; i++) {
            if (strcmp(g_app.games[i].id, tid) == 0) {
                np_refresh_game_install_state(&g_app.games[i]);
                break;
            }
        }
        rebuild_filter();
    }
}

static void *smart_install_thread(void *arg) {
    NpGame *g = (NpGame *)arg;
    char err[256] = {0};
    bool is_zip = url_is_hb_zip(g->pkg_url);
    if (is_zip) hb_dl_begin(g);
    bool ok = np_dpi_install_pkg(g, err, sizeof(err));
    if (is_zip) hb_dl_end(g->id, ok);
    if (ok) {
        np_pad_set_lightbar(0, 235, 130);
        if (is_zip) show_toast("Port installed! Ready via ShadowMount+", false);
    } else {
        g_last_queue_tid[0] = '\0';
        g_last_queue_ts = 0;
        g_install_tid[0] = '\0';
        ui_feedback_error();
        show_toast(err[0] ? err : "Direct PS5 Queue failed", true);
    }
    free(g);
    g_install_busy = 0;
    return NULL;
}

static void *smart_patch_thread(void *arg) {
    NpGame *g = (NpGame *)arg;
    char err[256] = {0};
    bool is_zip = url_is_hb_zip(g->patch_url);
    if (is_zip) hb_dl_begin(g);
    bool ok = np_dpi_install_patch(g, err, sizeof(err));
    if (is_zip) hb_dl_end(g->id, ok);
    if (ok) {
        np_pad_set_lightbar(0, 220, 255);
        show_toast(is_zip ? "Port updated successfully!" : "Update queued in PS5 Downloads/Copies!", false);
    } else {
        g_last_queue_tid[0] = '\0';
        g_last_queue_ts = 0;
        g_install_tid[0] = '\0';
        ui_feedback_error();
        show_toast(err[0] ? err : "Update queue failed", true);
    }
    free(g);
    g_install_busy = 0;
    return NULL;
}

static void trigger_install_worker(NpGame *g, void *(*fn)(void *)) {
    if (!g) return;
    bool is_ar = (strcmp(np_lang_get(g_app.language, g_ps5_sys_lang)->code, "AR") == 0);
    if (game_is_actively_downloading(g->id)) {
        ui_feedback_back();
        show_toast(is_ar ? "هذه اللعبة قيد التحميل بالفعل!" : "Already downloading this game!", false);
        return;
    }
    if (g_install_busy || g_app.mod_busy) {
        ui_feedback_back();
        show_toast(is_ar ? "جاري تجهيز تحميل آخر، انتظر لحظة..." : "Preparing another download, please wait...", false);
        return;
    }
    NpGame *copy = (NpGame *)malloc(sizeof(NpGame));
    if (!copy) return;
    memcpy(copy, g, sizeof(NpGame));
    copy->icon.pixels = NULL;
    copy->bg.pixels = NULL;

    strncpy(g_install_tid, g->id, sizeof(g_install_tid) - 1);
    g_install_tid[sizeof(g_install_tid) - 1] = '\0';
    strncpy(g_last_queue_tid, g->id, sizeof(g_last_queue_tid) - 1);
    g_last_queue_tid[sizeof(g_last_queue_tid) - 1] = '\0';
    g_last_queue_ts = time(NULL);

    g_install_busy = 1;
    ui_feedback_install();
    show_toast(is_ar ? "جاري بدء التحميل..." : "Starting download...", false);
    g_app.modal = NP_MODAL_NONE;

    pthread_t th;
    if (pthread_create(&th, NULL, fn, copy) == 0) {
        pthread_detach(th);
    } else {
        free(copy);
        g_install_busy = 0;
        g_install_tid[0] = '\0';
        ui_feedback_error();
        show_toast("Failed to start install task", true);
    }
}

static bool np_check_free_space_for_game(const NpGame *g, bool use_usb, char *err_buf, size_t err_cap) {
    if (!g || g->size_bytes == 0) return true;
    double free_gb = use_usb ? g_usb_free_gb : g_int_free_gb;
    /* Don't false-block if background storage scan hasn't populated yet */
    if (free_gb <= 0.05) return true;
    double need_gb = (double)g->size_bytes / (1024.0 * 1024.0 * 1024.0);
    double req_gb  = need_gb + 0.5; /* 500 MB safety headroom */
    if (free_gb < req_gb) {
        if (err_buf && err_cap) {
            const NpLangV7 *V7 = np_lang_v7_get(g_app.language, g_ps5_sys_lang);
            const NpStrings *L = np_lang_get(g_app.language, g_ps5_sys_lang);
            snprintf(err_buf, err_cap, V7->err_no_space,
                     use_usb ? L->dl_usb : L->dl_internal, req_gb, free_gb);
        }
        return false;
    }
    return true;
}

static bool np_game_fw_badge(const NpGame *g, char *out, size_t cap) {
    if (!g || !out || cap < 8) return false;
    bool supports_1442 = (strstr(g->fw_note, "14.42") != NULL ||
                          strstr(g->fw_note, "14.40") != NULL ||
                          strstr(g->changelog, "14.42") != NULL ||
                          strstr(g->changelog, "14.40") != NULL);
    bool user_is_14xx = (g_app.ps5_fw[0] == '1' && g_app.ps5_fw[1] == '4' && g_app.ps5_fw[2] == '.');
    if (user_is_14xx && !supports_1442 && !g->coming_soon) {
        snprintf(out, cap, "FW 14.xx Pending");
        return false; /* amber warning */
    }
    if (g_app.ps5_fw[0]) {
        snprintf(out, cap, "FW %s OK", g_app.ps5_fw);
    } else if (supports_1442) {
        snprintf(out, cap, "FW 1.00-14.42");
    } else {
        snprintf(out, cap, "FW Ready");
    }
    return true; /* green OK */
}

static void trigger_smart_install(NpGame *g) {
    char serr[160] = {0};
    if (!np_check_free_space_for_game(g, false, serr, sizeof(serr))) {
        ui_feedback_error();
        show_toast(serr, true);
        return;
    }
    trigger_install_worker(g, smart_install_thread);
}

static void trigger_patch_install(NpGame *g) {
    trigger_install_worker(g, smart_patch_thread);
}

#if NP_ENABLE_DISK_DOWNLOAD
static void start_disk_download_now(NpGame *g) {
    if (!g) return;
    bool use_usb = (g_app.dl_disk == 2 && g_usb_connected);
    char serr[160] = {0};
    if (!np_check_free_space_for_game(g, use_usb, serr, sizeof(serr))) {
        ui_feedback_error();
        show_toast(serr, true);
        return;
    }
    if (np_start_pkg_download(&g_app, g)) {
        ui_feedback_install();
        show_toast(np_lang_get(g_app.language, g_ps5_sys_lang)->toast_dl_bg, false);
        g_app.modal = NP_MODAL_NONE;
        g_app.page = NP_PAGE_DOWNLOADS;
        refresh_storage_and_pkgs();
        update_page_lightbar();
    } else {
        ui_feedback_error();
        show_toast(np_lang_get(g_app.language, g_ps5_sys_lang)->toast_dl_busy, true);
    }
}

static void start_disk_download_flow(NpGame *g) {
    if (!g) return;
    refresh_storage_and_pkgs();
    if (g_app.dl_disk == 0 && g_usb_connected && access("/mnt/usb0", W_OK) == 0) {
        g_dl_dest_btn = 0;
        g_app.modal = NP_MODAL_DL_DEST;
        ui_feedback_select();
    } else {
        start_disk_download_now(g);
    }
}
#endif

static int64_t game_release_remaining(const NpGame *g) {
    if (!g || g->release_ts <= 0) return 0;
    int64_t rem = g->release_ts - (int64_t)time(NULL);
    return rem > 0 ? rem : 0;
}

static void format_countdown_short(int64_t rem, char *out, size_t cap) {
    int64_t d = rem / 86400;
    int64_t h = (rem % 86400) / 3600;
    int64_t m = (rem % 3600) / 60;
    int64_t s = rem % 60;
    if (d > 0) snprintf(out, cap, "%lldd %02lldh", (long long)d, (long long)h);
    else snprintf(out, cap, "%02lld:%02lld:%02lld", (long long)h, (long long)m, (long long)s);
}

static void handle_game_activate(NpGame *g) {
    if (!g) return;
    if (g_app.mod_busy) {
        ui_feedback_back();
        bool is_ar = (strcmp(np_lang_get(g_app.language, g_ps5_sys_lang)->code, "AR") == 0);
        show_toast(is_ar ? "انتظر حتى يكتمل تثبيت الإضافة الحالية"
                         : "Wait for the active Add-on install to finish", false);
        return;
    }
    if (game_is_actively_downloading(g->id)) {
        ui_feedback_back();
        bool is_ar = (strcmp(np_lang_get(g_app.language, g_ps5_sys_lang)->code, "AR") == 0);
        show_toast(is_ar ? "هذه اللعبة قيد التحميل بالفعل!"
                         : "Already downloading this game!", false);
        return;
    }
    if (g->coming_soon) {
        int64_t rem = game_release_remaining(g);
        if (g_app.modal == NP_MODAL_INFO) {
            ui_feedback_select();
            if (rem > 0) {
                int64_t d = rem / 86400, h = (rem % 86400) / 3600, m = (rem % 3600) / 60, s = rem % 60;
                bool is_ar = (strcmp(np_lang_get(g_app.language, g_ps5_sys_lang)->code, "AR") == 0);
                char msg[128];
                if (is_ar) snprintf(msg, sizeof(msg), "يُفتح التثبيت خلال  %lldd %02lld:%02lld:%02lld",
                                    (long long)d, (long long)h, (long long)m, (long long)s);
                else snprintf(msg, sizeof(msg), "Unlocks in  %lldd %02lld:%02lld:%02lld",
                              (long long)d, (long long)h, (long long)m, (long long)s);
                show_toast(msg, false);
            } else {
                show_toast(np_lang_v6_get(g_app.language, g_ps5_sys_lang)->toast_coming_soon, false);
            }
        } else {
            g_app.modal = NP_MODAL_INFO;
            ui_feedback_select();
        }
        return;
    }
    /* Re-check live so an already-installed game (or already-applied update) cannot be re-queued */
    np_refresh_game_install_state(g);
    if (g->installed) {
        if (g->update_available && g->patch_url[0]) {
            if (g_app.pkg_dl_mode != 0) {
                trigger_patch_install(g);
            } else {
                g_app.detail_btn = 0;
                g_app.modal = NP_MODAL_DETAIL;
                ui_feedback_select();
            }
            return;
        }
        char lerr[128] = {0};
        if (np_launch_game(g->id, lerr, sizeof(lerr))) {
            ui_feedback_install();
            char msg[160];
            snprintf(msg, sizeof(msg), "Launching %s...", g->title);
            show_toast(msg, false);
            /* Clean Sony PS5 exit (zero crash dialog) so SceLncService launches the game cleanly */
            usleep(100000);
            (void)sceSystemServiceLoadExec("exit", NULL);
        } else {
            ui_feedback_error();
            show_toast(lerr[0] ? lerr : "Could not launch game", true);
        }
        return;
    }
    if (g_app.pkg_dl_mode == 1) {
        trigger_smart_install(g);
#if NP_ENABLE_DISK_DOWNLOAD
    } else if (g_app.pkg_dl_mode == 2) {
        start_disk_download_flow(g);
#else
    } else if (g_app.pkg_dl_mode == 2) {
        trigger_smart_install(g);
#endif
    } else {
        g_app.detail_btn = 0;
        g_app.modal = NP_MODAL_DETAIL;
        ui_feedback_select();
    }
}

static inline const NpStrings *cur_lang(void) {
    return np_lang_get(g_app.language, g_ps5_sys_lang);
}

static inline const NpLangExtra *cur_lang_ex(void) {
    return np_lang_extra_get(g_app.language, g_ps5_sys_lang);
}

static inline const NpLangManage *cur_lang_mg(void) {
    return np_lang_manage_get(g_app.language, g_ps5_sys_lang);
}

static inline const NpLangV6 *cur_lang_v6(void) {
    return np_lang_v6_get(g_app.language, g_ps5_sys_lang);
}

static const char *lang_page_name(const NpStrings *L, int page) {
    switch (page) {
        case NP_PAGE_DISCOVER:  return L->tab_discover;
        case NP_PAGE_BROWSE:    return L->tab_browse;
        case NP_PAGE_DOWNLOADS: return L->tab_downloads;
        case NP_PAGE_SETTINGS:  return L->tab_settings;
        default: return L->tab_discover;
    }
}

static const char *lang_cat_name(const NpStrings *L, int cat) {
    switch (cat) {
        case 0: return L->cat_all;
        case 1: return L->cat_action;
        case 2: return L->cat_adventure;
        case 3: return L->cat_racing;
        case 4: return L->cat_sports;
        case 5: return L->cat_installed;
        case 6: return cur_lang_ex()->cat_updates;
        case 7: return cur_lang_v6()->cat_favorites;
        default: return L->cat_all;
    }
}

static void adjust_setting(int idx, int dir) {
    if (idx == 0) {
        /* Language: 0=Console language, 1..15=Explicit */
        g_app.language = (g_app.language + dir + NP_LANG_CHOICE_COUNT) % NP_LANG_CHOICE_COUNT;
        np_save_config(&g_app);
        ui_feedback_select();
    } else if (idx == 1) {
        /* PKG Downloads: 0=Ask, 1=Direct PS5 Queue (, 2=Save to Disk when enabled) */
#if NP_ENABLE_DISK_DOWNLOAD
        g_app.pkg_dl_mode = (g_app.pkg_dl_mode + dir + 3) % 3;
#else
        g_app.pkg_dl_mode = (g_app.pkg_dl_mode == 0) ? 1 : 0;
#endif
        np_save_config(&g_app);
        ui_feedback_select();
    } else if (idx == 2) {
        /* Music: On (100) / Off (0) */
        g_app.bgm_volume = (g_app.bgm_volume > 0) ? 0 : 100;
        np_audio_set_volume(g_app.bgm_volume);
        np_save_config(&g_app);
        ui_feedback_select();
    } else if (idx == 3) {
        /* DualSense Music & Haptics: On / Off (independent of TV Music) */
        g_app.dualsense_haptics = !g_app.dualsense_haptics;
        np_audio_set_padspk_bgm(g_app.dualsense_haptics);
        if (!g_app.dualsense_haptics) np_pad_set_music_haptics(0.0f, 0.0f, 0);
        np_save_config(&g_app);
        ui_feedback_select();
    }
}

static void *delayed_self_restart_thread(void *arg) {
    (void)arg;
    usleep(1200000);
    (void)sceSystemServiceLoadExec("/app0/eboot.bin", NULL);
    /* Fallback if LoadExec returns on a non-reexecable mount */
    if (g_app.force_update_done) {
        snprintf(g_app.force_update_msg, sizeof(g_app.force_update_msg),
                 "Updated! Close and reopen NextPort Store to apply.");
    }
    return NULL;
}

static void trigger_self_restart_after_update(void) {
    pthread_t th;
    if (pthread_create(&th, NULL, delayed_self_restart_thread, NULL) == 0) {
        pthread_detach(th);
    }
}

static void *force_update_thread(void *arg) {
    (void)arg;
    char msg[256] = {0};
    bool ok = np_check_app_update(true, msg, sizeof(msg));
    if (ok) {
        snprintf(g_app.force_update_msg, sizeof(g_app.force_update_msg),
                 "Updated to v%s! Restarting NextPort Store...",
                 g_app.force_update_ver[0] ? g_app.force_update_ver : "latest");
        g_app.force_update_done = 1;
        np_pad_set_lightbar(0, 235, 130);
        trigger_self_restart_after_update();
    } else {
        strncpy(g_app.force_update_msg,
                msg[0] ? msg : "Update failed — update via Prospero Store or GitHub.",
                sizeof(g_app.force_update_msg) - 1);
        ui_feedback_error();
    }
    g_app.force_update_busy = 0;
    return NULL;
}

static void *net_diag_thread(void *arg) {
    (void)arg;
    np_run_net_diag(&g_app.net_diag);
    g_app.net_diag.running = 0;
    return NULL;
}

static void start_net_diag(void) {
    if (g_app.net_diag.running) return;
    memset(&g_app.net_diag, 0, sizeof(g_app.net_diag));
    g_app.net_diag.running = 1;
    g_app.modal = NP_MODAL_DIAG;
    pthread_t th;
    if (pthread_create(&th, NULL, net_diag_thread, NULL) == 0) {
        pthread_detach(th);
    } else {
        g_app.net_diag.running = 0;
        g_app.net_diag.done = true;
    }
}

static int g_kb_row = 1;
static int g_kb_col = 0;

static const char *const k_kb_keys[4][10] = {
    { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0" },
    { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" },
    { "A", "S", "D", "F", "G", "H", "J", "K", "L", "-" },
    { "Z", "X", "C", "V", "B", "N", "M", "SPC", "DEL", "OK" }
};

static void kb_append_char(char c) {
    size_t len = strlen(g_app.search_query);
    if (len + 1 < sizeof(g_app.search_query)) {
        g_app.search_query[len] = c;
        g_app.search_query[len + 1] = '\0';
        g_app.grid_sel = 0;
        rebuild_filter();
    }
}

static void kb_backspace(void) {
    size_t len = strlen(g_app.search_query);
    if (len > 0) {
        g_app.search_query[len - 1] = '\0';
        g_app.grid_sel = 0;
        rebuild_filter();
    }
}

static void *send_report_thread(void *arg) {
    const NpGame *g = (const NpGame *)arg;
    char rmsg[160] = {0};
    bool ok = np_send_crash_report(g, g_app.ps5_fw, g_app.log_buf, rmsg, sizeof(rmsg));
    strncpy(g_app.log_status, rmsg[0] ? rmsg : (ok ? "Report sent!" : "Report failed"), sizeof(g_app.log_status) - 1);
    g_app.log_status[sizeof(g_app.log_status) - 1] = '\0';
    show_toast(g_app.log_status, !ok);
    if (ok) ui_feedback_install();
    else ui_feedback_error();
    g_app.log_sending = 0;
    return NULL;
}

static void start_send_report(const NpGame *g) {
    if (!g || g_app.log_sending) return;
    g_app.log_sending = 1;
    snprintf(g_app.log_status, sizeof(g_app.log_status), "Sending crash report (PS5 FW %s)...", g_app.ps5_fw);
    pthread_t th;
    if (pthread_create(&th, NULL, send_report_thread, (void *)g) == 0) {
        pthread_detach(th);
    } else {
        g_app.log_sending = 0;
        snprintf(g_app.log_status, sizeof(g_app.log_status), "Could not start report thread");
    }
}

static void *send_store_log_thread(void *arg) {
    (void)arg;
    char rmsg[160] = {0};
    bool ok = np_send_store_log_report(g_app.ps5_fw, &g_app.net_diag, rmsg, sizeof(rmsg));
    strncpy(g_app.log_status, rmsg[0] ? rmsg : (ok ? "Store log sent!" : "Send failed"), sizeof(g_app.log_status) - 1);
    g_app.log_status[sizeof(g_app.log_status) - 1] = '\0';
    if (ok) ui_feedback_install();
    else ui_feedback_error();
    g_app.log_sending = 0;
    return NULL;
}

static void __attribute__((unused)) start_send_store_log(void) {
    if (g_app.log_sending) return;
    g_app.log_sending = 1;
    snprintf(g_app.log_status, sizeof(g_app.log_status), "Sending download & network log...");
    pthread_t th;
    if (pthread_create(&th, NULL, send_store_log_thread, NULL) == 0) {
        pthread_detach(th);
    } else {
        g_app.log_sending = 0;
        snprintf(g_app.log_status, sizeof(g_app.log_status), "Could not start report thread");
    }
}

typedef struct {
    NpGame *game;
    int     mod_idx;
    bool    remove;
} ModTaskArg;

static void *mod_action_thread(void *arg) {
    ModTaskArg *ta = (ModTaskArg *)arg;
    char msg[160] = {0};
    bool ok = false;
    bool mirror_dl = false;
    if (ta && ta->game && ta->mod_idx >= 0 && ta->mod_idx < ta->game->mod_count) {
        NpMod *m = &ta->game->mods[ta->mod_idx];
        if (ta->remove) {
            ok = np_remove_mod(ta->game, m, msg, sizeof(msg));
        } else {
            if (strcasecmp(m->format, "pkg") != 0) {
                hb_dl_begin(ta->game);
                strncpy(g_app.dl.game_title, m->name, sizeof(g_app.dl.game_title) - 1);
                g_app.dl.game_title[sizeof(g_app.dl.game_title) - 1] = '\0';
                g_app.dl.total = 0;
                mirror_dl = true;
            }
            ok = np_install_mod(ta->game, m, msg, sizeof(msg));
            if (mirror_dl) hb_dl_end(NULL, false);
        }
    }
    free(ta);
    strncpy(g_app.mod_status, msg[0] ? msg : (ok ? "Done!" : "Mod operation failed"), sizeof(g_app.mod_status) - 1);
    g_app.mod_status[sizeof(g_app.mod_status) - 1] = '\0';
    show_toast(g_app.mod_status, !ok);
    if (ok) ui_feedback_install();
    else ui_feedback_error();
    g_app.mod_busy = 0;
    return NULL;
}

static void start_mod_action(NpGame *g, int idx, bool remove) {
    if (!g || idx < 0 || idx >= g->mod_count || g_app.mod_busy) return;
    if (!remove) {
        np_refresh_game_install_state(g);
        if (!g->installed) {
            ui_feedback_back();
            bool is_ar = (strcmp(cur_lang()->code, "AR") == 0);
            show_toast(is_ar ? "ثبّت اللعبة أولاً قبل تثبيت الإضافة"
                             : "Install the base game first before installing add-ons", true);
            return;
        }
    }
    if (!remove && (g_install_busy || g_app.dl.status == NP_DL_RUNNING)) {
        ui_feedback_back();
        bool is_ar = (strcmp(cur_lang()->code, "AR") == 0);
        show_toast(is_ar ? "يوجد تحميل آخر قيد التنفيذ حالياً"
                         : "Another download is already in progress", false);
        return;
    }
    ModTaskArg *ta = (ModTaskArg *)malloc(sizeof(ModTaskArg));
    if (!ta) return;
    ta->game = g;
    ta->mod_idx = idx;
    ta->remove = remove;
    g_app.mod_busy = 1;
    snprintf(g_app.mod_status, sizeof(g_app.mod_status),
             remove ? "Removing %s..." : "Installing %s...", g->mods[idx].name);
    pthread_t th;
    if (pthread_create(&th, NULL, mod_action_thread, ta) == 0) {
        pthread_detach(th);
    } else {
        free(ta);
        g_app.mod_busy = 0;
        snprintf(g_app.mod_status, sizeof(g_app.mod_status), "Could not start mod task");
    }
}

static int mod_collect_cats(const NpGame *g, const char *cats[8], int counts[8]) {
    if (!g || g->mod_count <= 5) return 0;
    int nc = 0;
    for (int i = 0; i < g->mod_count; i++) {
        const char *t = g->mods[i].type[0] ? g->mods[i].type : "Add-on";
        int found = -1;
        for (int c = 0; c < nc; c++) {
            if (strcasecmp(cats[c], t) == 0) { found = c; break; }
        }
        if (found >= 0) {
            counts[found]++;
        } else if (nc < 8) {
            cats[nc] = t;
            counts[nc] = 1;
            nc++;
        }
    }
    return (nc >= 2) ? nc : 0;
}

static int mod_visible_list(const NpGame *g, int cat_idx, int out_idx[NP_MAX_MODS]) {
    if (!g) return 0;
    const char *cats[8];
    int counts[8];
    int nc = mod_collect_cats(g, cats, counts);
    int n = 0;
    if (nc == 0) {
        for (int i = 0; i < g->mod_count && n < NP_MAX_MODS; i++) out_idx[n++] = i;
        return n;
    }
    if (cat_idx < 0 || cat_idx >= nc) cat_idx = 0;
    for (int i = 0; i < g->mod_count && n < NP_MAX_MODS; i++) {
        const char *t = g->mods[i].type[0] ? g->mods[i].type : "Add-on";
        if (strcasecmp(t, cats[cat_idx]) == 0) out_idx[n++] = i;
    }
    return n;
}

static void handle_input(const NpPadState *pad) {
    const NpStrings *L = cur_lang();
    if (g_app.force_update_required || g_app.update_popup_open) {
        if (!g_app.force_update_busy && !g_app.force_update_done && (pad->pressed & NP_BTN_CROSS)) {
            g_app.force_update_busy = 1;
            snprintf(g_app.force_update_msg, sizeof(g_app.force_update_msg),
                     "Downloading NextPort Store v%s...", g_app.force_update_ver);
            ui_feedback_install();
            pthread_t th;
            if (pthread_create(&th, NULL, force_update_thread, NULL) == 0) {
                pthread_detach(th);
            } else {
                g_app.force_update_busy = 0;
                snprintf(g_app.force_update_msg, sizeof(g_app.force_update_msg),
                         "Failed to start updater — update via Prospero Store.");
            }
        } else if ((!g_app.force_update_required || strstr(g_app.force_update_msg, ".exfat") != NULL) &&
                   !g_app.force_update_busy && !g_app.force_update_done && (pad->pressed & NP_BTN_CIRCLE)) {
            g_app.force_update_required = false;
            g_app.update_popup_open = false;
            ui_feedback_back();
        }
        return;
    }
    if (g_app.modal == NP_MODAL_DL_DEST) {
#if NP_ENABLE_DISK_DOWNLOAD
        NpGame *g = active_game();
        if (!g) { g_app.modal = NP_MODAL_NONE; return; }
        if (pad->repeated & (NP_BTN_LEFT | NP_BTN_RIGHT)) {
            g_dl_dest_btn = (g_dl_dest_btn + 1) % 2;
            ui_feedback_move();
        } else if (pad->pressed & NP_BTN_CIRCLE) {
            g_app.modal = NP_MODAL_NONE;
            ui_feedback_back();
        } else if (pad->pressed & NP_BTN_CROSS) {
            int saved_disk = g_app.dl_disk;
            g_app.dl_disk = (g_dl_dest_btn == 1) ? 2 : 1;
            start_disk_download_now(g);
            g_app.dl_disk = saved_disk;
        }
#else
        g_app.modal = NP_MODAL_NONE;
#endif
        return;
    }

    if (g_app.modal == NP_MODAL_DEL_CONFIRM) {
        if (pad->repeated & (NP_BTN_LEFT | NP_BTN_RIGHT)) {
            g_del_confirm_btn = (g_del_confirm_btn + 1) % 2;
            ui_feedback_move();
        } else if (pad->pressed & NP_BTN_CIRCLE) {
            g_app.modal = NP_MODAL_NONE;
            ui_feedback_back();
        } else if (pad->pressed & NP_BTN_CROSS) {
            if (g_del_confirm_btn == 1 && g_app.dl_sel >= 0 && g_app.dl_sel < g_local_pkg_count) {
                if (unlink(g_local_pkgs[g_app.dl_sel].full_path) == 0) {
                    ui_feedback_back();
                    show_toast(L->toast_deleted_pkg, false);
                    refresh_storage_and_pkgs();
                } else {
                    ui_feedback_error();
                    show_toast("Could not delete file", true);
                }
            } else {
                ui_feedback_back();
            }
            g_app.modal = NP_MODAL_NONE;
        }
        return;
    }

    if (g_app.modal == NP_MODAL_DEV_NOTE) {
        if (pad->pressed & (NP_BTN_CROSS | NP_BTN_CIRCLE)) {
            g_app.modal = NP_MODAL_NONE;
            ui_feedback_select();
        } else if (pad->pressed & NP_BTN_TRIANGLE) {
            g_app.modal = NP_MODAL_NONE;
            g_app.page = NP_PAGE_SETTINGS;
            g_app.settings_btn = 5;
            ui_feedback_install();
        } else if (pad->pressed & NP_BTN_SQUARE) {
            g_app.hide_dev_note = true;
            np_save_config(&g_app);
            g_app.modal = NP_MODAL_NONE;
            ui_feedback_select();
        }
        return;
    }

    if (g_app.modal == NP_MODAL_VIP_INPUT) {
        static const char *const k_vip_keys[5][10] = {
            { "1","2","3","4","5","6","7","8","9","0" },
            { "Q","W","E","R","T","Y","U","I","O","P" },
            { "A","S","D","F","G","H","J","K","L","-" },
            { "Z","X","C","V","B","N","M","@",".","_" },
            { "@GMAIL","@OUTLK","@ICLD",".COM",".NET","+","CLR","DEL","OK","OK" }
        };
        if (pad->repeated & NP_BTN_LEFT)  {
            g_kb_col = (g_kb_col + 9) % 10;
            if (g_kb_row == 4 && g_kb_col == 9) g_kb_col = 8;
            ui_feedback_move();
        } else if (pad->repeated & NP_BTN_RIGHT) {
            if (g_kb_row == 4 && g_kb_col == 8) g_kb_col = 0;
            else g_kb_col = (g_kb_col + 1) % 10;
            ui_feedback_move();
        } else if (pad->repeated & NP_BTN_UP)    { g_kb_row = (g_kb_row + 4) % 5; if (g_kb_row == 4 && g_kb_col == 9) g_kb_col = 8; ui_feedback_move(); }
        else if (pad->repeated & NP_BTN_DOWN)    { g_kb_row = (g_kb_row + 1) % 5; if (g_kb_row == 4 && g_kb_col == 9) g_kb_col = 8; ui_feedback_move(); }
        else if (pad->pressed & NP_BTN_SQUARE) {
            size_t len = strlen(g_app.vip_key);
            if (len > 0) g_app.vip_key[len - 1] = '\0';
            ui_feedback_back();
        } else if (pad->pressed & NP_BTN_L2) {
            g_app.vip_key[0] = '\0';
            ui_feedback_back();
        } else if (pad->pressed & NP_BTN_CIRCLE) {
            g_app.modal = NP_MODAL_NONE;
            ui_feedback_back();
        } else if ((pad->pressed & NP_BTN_R2) ||
                   ((pad->pressed & NP_BTN_CROSS) && strcmp(k_vip_keys[g_kb_row][g_kb_col], "OK") == 0)) {
            const NpLangVip *VP = np_lang_vip_get(g_app.language, g_ps5_sys_lang);
            g_app.modal = NP_MODAL_NONE;
            if (!g_app.vip_key[0]) {
                g_app.vip_active = false;
                g_app.vip_name[0] = '\0';
                g_app.vip_tier[0] = '\0';
                g_app.vip_days_left = 0;
                np_save_config(&g_app);
                show_toast(VP->toast_cleared, false);
            } else if (np_verify_vip_key(&g_app, g_app.vip_key)) {
                g_app.vip_active = true;
                np_save_config(&g_app);
                for (int gi = 0; gi < g_app.game_count; gi++) {
                    if (g_app.games[gi].coming_soon && g_app.games[gi].pkg_url[0]) {
                        g_app.games[gi].coming_soon = false;
                    }
                }
                ui_feedback_install();
                char vmsg[128];
                if (g_app.vip_days_left >= 9000) {
                    snprintf(vmsg, sizeof(vmsg), "★ %s (Lifetime)!",
                             g_app.vip_tier[0] ? g_app.vip_tier : "VIP");
                } else {
                    snprintf(vmsg, sizeof(vmsg), "★ %s (%dd)!",
                             g_app.vip_tier[0] ? g_app.vip_tier : "VIP", g_app.vip_days_left);
                }
                show_toast(vmsg, false);
            } else {
                g_app.vip_active = false;
                ui_feedback_back();
                if (strcmp(g_app.vip_reason, "expired") == 0) {
                    show_toast(VP->toast_expired, true);
                } else if (strcmp(g_app.vip_reason, "device_limit") == 0) {
                    show_toast(VP->toast_dev_limit, true);
                } else {
                    show_toast(VP->toast_invalid, true);
                }
            }
        } else if (pad->pressed & NP_BTN_CROSS) {
            const char *k = k_vip_keys[g_kb_row][g_kb_col];
            if (strcmp(k, "DEL") == 0) {
                size_t len = strlen(g_app.vip_key);
                if (len > 0) g_app.vip_key[len - 1] = '\0';
                ui_feedback_back();
            } else if (strcmp(k, "CLR") == 0) {
                g_app.vip_key[0] = '\0';
                ui_feedback_back();
            } else {
                const char *ins = k;
                if (strcmp(k, "@GMAIL") == 0)      ins = "@gmail.com";
                else if (strcmp(k, "@OUTLK") == 0) ins = "@outlook.com";
                else if (strcmp(k, "@ICLD") == 0)  ins = "@icloud.com";
                else if (strcmp(k, ".COM") == 0)   ins = ".com";
                else if (strcmp(k, ".NET") == 0)   ins = ".net";
                size_t len = strlen(g_app.vip_key);
                size_t ilen = strlen(ins);
                if (len + ilen < sizeof(g_app.vip_key)) {
                    memcpy(g_app.vip_key + len, ins, ilen + 1);
                }
                ui_feedback_select();
            }
        }
        return;
    }

    if (g_app.modal == NP_MODAL_SEARCH) {
        if (pad->repeated & NP_BTN_LEFT)  { g_kb_col = (g_kb_col + 9) % 10; ui_feedback_move(); }
        else if (pad->repeated & NP_BTN_RIGHT) { g_kb_col = (g_kb_col + 1) % 10; ui_feedback_move(); }
        else if (pad->repeated & NP_BTN_UP)    { g_kb_row = (g_kb_row + 3) % 4;  ui_feedback_move(); }
        else if (pad->repeated & NP_BTN_DOWN)  { g_kb_row = (g_kb_row + 1) % 4;  ui_feedback_move(); }
        else if (pad->pressed & NP_BTN_SQUARE) { kb_backspace(); ui_feedback_back(); }
        else if (pad->pressed & NP_BTN_L2) {
            g_app.search_query[0] = '\0';
            g_app.grid_sel = 0;
            rebuild_filter();
            ui_feedback_back();
        } else if (pad->pressed & (NP_BTN_R2 | NP_BTN_TRIANGLE | NP_BTN_CIRCLE)) {
            g_app.modal = NP_MODAL_NONE;
            ui_feedback_select();
        } else if (pad->pressed & NP_BTN_CROSS) {
            const char *k = k_kb_keys[g_kb_row][g_kb_col];
            if (strcmp(k, "SPC") == 0) { kb_append_char(' '); ui_feedback_select(); }
            else if (strcmp(k, "DEL") == 0) { kb_backspace(); ui_feedback_back(); }
            else if (strcmp(k, "OK") == 0) { g_app.modal = NP_MODAL_NONE; ui_feedback_install(); }
            else { kb_append_char(k[0]); ui_feedback_select(); }
        }
        return;
    }
    if (g_app.modal == NP_MODAL_MANAGE) {
        NpGame *g = active_game();
        if (pad->repeated & NP_BTN_UP) {
            g_app.manage_sel = (g_app.manage_sel + 6) % 7;
            ui_feedback_move();
        } else if (pad->repeated & NP_BTN_DOWN) {
            g_app.manage_sel = (g_app.manage_sel + 1) % 7;
            ui_feedback_move();
        } else if (pad->pressed & NP_BTN_CIRCLE) {
            g_app.modal = NP_MODAL_NONE;
            ui_feedback_back();
        } else if ((pad->pressed & NP_BTN_CROSS) && g) {
            if (g_app.manage_sel == 0) {
                /* Verify Install & Quick Fix */
                np_refresh_game_install_state(g);
                if (g->update_available && g->patch_url[0]) {
                    g_app.modal = NP_MODAL_NONE;
                    trigger_patch_install(g);
                    return;
                }
                char cmsg[192] = {0};
                (void)np_clear_game_cache(g->data_dir, cmsg, sizeof(cmsg));
                const NpLangV7 *V7 = np_lang_v7_get(g_app.language, g_ps5_sys_lang);
                char vmsg[224];
                snprintf(vmsg, sizeof(vmsg), V7->toast_verified,
                         g->installed_ver[0] ? g->installed_ver : "OK");
                ui_feedback_install();
                show_toast(vmsg, false);
                g_app.modal = NP_MODAL_NONE;
                return;
            }
            if (g_app.manage_sel == 1) {
                if (g_app.log_sending) return;
                const NpLangV6 *V = cur_lang_v6();
                g_app.log_status[0] = '\0';
                g_app.log_has_file = np_read_game_log(g->data_dir, g_app.log_buf, sizeof(g_app.log_buf));
                if (!g_app.log_has_file) {
                    show_toast(V->toast_no_log, true);
                    ui_feedback_error();
                } else {
                    show_toast(V->toast_sending, false);
                    ui_feedback_select();
                    start_send_report(g);
                }
                return;
            }
            char msg[192] = {0};
            bool ok = false;
            if (g_app.manage_sel == 2) {
                ok = np_repair_game(g->data_dir, msg, sizeof(msg));
            } else if (g_app.manage_sel == 3) {
                ok = np_enable_safe_dxvk(g->data_dir, msg, sizeof(msg));
            } else {
                int mode = g_app.manage_sel - 4; /* 0=app only, 1=keep saves, 2=full clean */
                ok = np_uninstall_game(g->id, mode, g->data_dir, msg, sizeof(msg));
                if (ok) {
                    np_refresh_game_install_state(g);
                    rebuild_filter();
                    refresh_storage_and_pkgs();
                    int lcnt = library_game_count();
                    if (g_app.dl_sel >= lcnt) g_app.dl_sel = (lcnt > 0) ? (lcnt - 1) : 0;
                }
            }
            if (ok) {
                ui_feedback_install();
                show_toast(msg[0] ? msg : "Done!", false);
                g_app.modal = NP_MODAL_NONE;
            } else {
                ui_feedback_error();
                show_toast(msg[0] ? msg : "Operation failed", true);
            }
        }
        return;
    }
    if (g_app.modal == NP_MODAL_MODS) {
        NpGame *g = active_game();
        if (!g || g->mod_count <= 0) { g_app.modal = NP_MODAL_NONE; return; }
        const char *mcats[8];
        int mcounts[8];
        int nc = mod_collect_cats(g, mcats, mcounts);
        if (nc > 0 && (g_app.mod_cat < 0 || g_app.mod_cat >= nc)) g_app.mod_cat = 0;
        int vis[NP_MAX_MODS];
        int vcnt = mod_visible_list(g, g_app.mod_cat, vis);
        if (vcnt <= 0) { g_app.modal = NP_MODAL_NONE; return; }
        if (g_app.mod_sel < 0 || g_app.mod_sel >= vcnt) g_app.mod_sel = 0;
        int real_idx = vis[g_app.mod_sel];

        if (pad->pressed & NP_BTN_CIRCLE) {
            if (!g_app.mod_busy) g_app.mod_status[0] = '\0';
            g_app.modal = NP_MODAL_NONE;
            ui_feedback_back();
        } else if (!g_app.mod_busy && nc >= 2 && (pad->pressed & (NP_BTN_L1 | NP_BTN_LEFT))) {
            g_app.mod_cat = (g_app.mod_cat + nc - 1) % nc;
            g_app.mod_sel = 0;
            ui_feedback_move();
        } else if (!g_app.mod_busy && nc >= 2 && (pad->pressed & (NP_BTN_R1 | NP_BTN_RIGHT))) {
            g_app.mod_cat = (g_app.mod_cat + 1) % nc;
            g_app.mod_sel = 0;
            ui_feedback_move();
        } else if (!g_app.mod_busy && (pad->repeated & NP_BTN_UP)) {
            g_app.mod_sel = (g_app.mod_sel + vcnt - 1) % vcnt;
            ui_feedback_move();
        } else if (!g_app.mod_busy && (pad->repeated & NP_BTN_DOWN)) {
            g_app.mod_sel = (g_app.mod_sel + 1) % vcnt;
            ui_feedback_move();
        } else if (!g_app.mod_busy && (pad->pressed & NP_BTN_CROSS)) {
            if (g->mods[real_idx].installed) {
                ui_feedback_back();
                bool is_ar = (strcmp(cur_lang()->code, "AR") == 0);
                show_toast(is_ar
                           ? "مثبتة بالفعل — اضغط مثلث للإزالة أولاً"
                           : "Already installed — press Triangle to remove first", false);
            } else {
                ui_feedback_select();
                start_mod_action(g, real_idx, false);
            }
        } else if (!g_app.mod_busy && (pad->pressed & NP_BTN_TRIANGLE)) {
            if (g->mods[real_idx].installed) {
                ui_feedback_select();
                start_mod_action(g, real_idx, true);
            }
        }
        return;
    }
    if (g_app.modal == NP_MODAL_INFO) {
        NpGame *g = active_game();
        if (pad->pressed & NP_BTN_CIRCLE) {
            g_app.modal = NP_MODAL_NONE;
            ui_feedback_back();
        } else if ((pad->pressed & NP_BTN_SQUARE) && g) {
            g->favorite = !g->favorite;
            np_save_favorites(&g_app);
            rebuild_filter();
            ui_feedback_select();
            show_toast(g->favorite ? cur_lang_v6()->btn_fav_add : cur_lang_v6()->btn_fav_rem, false);
        }
        return;
    }
    if (g_app.modal == NP_MODAL_DIAG) {
        if (!g_app.net_diag.running && (pad->pressed & NP_BTN_CIRCLE)) {
            g_app.log_status[0] = '\0';
            g_app.modal = NP_MODAL_NONE;
            ui_feedback_back();
        } else if (!g_app.net_diag.running && (pad->pressed & NP_BTN_CROSS)) {
            g_app.log_status[0] = '\0';
            ui_feedback_select();
            start_net_diag();
        }
        return;
    }
    if (g_app.modal == NP_MODAL_DOWNLOADING) {
        if (g_app.dl.status == NP_DL_RUNNING) {
            if (pad->pressed & NP_BTN_CROSS) {
                g_app.dl.pause_requested = !g_app.dl.pause_requested;
                np_pause_mod_stream(g_app.dl.pause_requested != 0);
                ui_feedback_select();
            } else if (pad->pressed & NP_BTN_CIRCLE) {
                g_app.dl.pause_requested = 0;
                g_app.dl.cancel_requested = 1;
                np_cancel_mod_stream();
                ui_feedback_back();
            }
        } else if (g_app.dl.status != NP_DL_INSTALLING) {
            if (pad->pressed & (NP_BTN_CROSS | NP_BTN_CIRCLE)) {
                g_app.modal = NP_MODAL_NONE;
                ui_feedback_back();
                update_page_lightbar();
                for (int i = 0; i < g_app.game_count; i++) {
                    g_app.games[i].installed = np_check_game_installed(g_app.games[i].id);
                }
                rebuild_filter();
                refresh_storage_and_pkgs();
            }
        }
        return;
    }

    if (g_app.modal == NP_MODAL_DETAIL) {
        NpGame *g = active_game();
        if (!g) { g_app.modal = NP_MODAL_NONE; return; }

        if (pad->repeated & (NP_BTN_UP | NP_BTN_DOWN | NP_BTN_LEFT | NP_BTN_RIGHT)) {
#if NP_ENABLE_DISK_DOWNLOAD
            g_app.detail_btn = (g_app.detail_btn + 1) % 2;
            ui_feedback_move();
#endif
        } else if (pad->pressed & NP_BTN_CIRCLE) {
            g_app.modal = NP_MODAL_NONE;
            ui_feedback_back();
        } else if (pad->pressed & NP_BTN_CROSS) {
            if (g->installed && g->update_available && g->patch_url[0]) {
                trigger_patch_install(g);
            } else {
#if NP_ENABLE_DISK_DOWNLOAD
                if (g_app.detail_btn == 0) {
                    trigger_smart_install(g);
                } else {
                    start_disk_download_flow(g);
                }
#else
                trigger_smart_install(g);
#endif
            }
        }
        return;
    }

    /* Global L1 / R1 tab switching */
    if (pad->pressed & NP_BTN_L1) {
        g_app.page = (NpPage)((g_app.page + NP_PAGE_COUNT - 1) % NP_PAGE_COUNT);
        g_app.grid_sel = 0;
        rebuild_filter();
        if (g_app.page == NP_PAGE_DOWNLOADS || g_app.page == NP_PAGE_SETTINGS) refresh_storage_and_pkgs();
        update_page_lightbar();
        ui_feedback_move();
        return;
    }
    if (pad->pressed & NP_BTN_R1) {
        g_app.page = (NpPage)((g_app.page + 1) % NP_PAGE_COUNT);
        g_app.grid_sel = 0;
        rebuild_filter();
        if (g_app.page == NP_PAGE_DOWNLOADS || g_app.page == NP_PAGE_SETTINGS) refresh_storage_and_pkgs();
        update_page_lightbar();
        ui_feedback_move();
        return;
    }
    if (pad->pressed & NP_BTN_OPTIONS) {
        g_app.page = NP_PAGE_SETTINGS;
        refresh_storage_and_pkgs();
        update_page_lightbar();
        ui_feedback_select();
        return;
    }

    if (g_app.page == NP_PAGE_DISCOVER) {
        if (g_app.game_count <= 0) {
            if (pad->pressed & NP_BTN_TRIANGLE) {
                ui_feedback_select();
                show_toast("Retrying catalog...", false);
                if (np_fetch_catalog(&g_app)) {
                    np_load_favorites(&g_app);
                    rebuild_filter();
                    show_toast("Catalog loaded!", false);
                } else {
                    ui_feedback_error();
                    show_toast(g_app.catalog_http_status == 429
                                   ? "Server busy (HTTP 429) — try again shortly"
                                   : "Could not reach server", true);
                }
            }
            return;
        }
        if (pad->repeated & NP_BTN_LEFT) {
            if (g_app.disc_idx > 0) { g_app.disc_idx--; ui_feedback_move(); }
        } else if (pad->repeated & NP_BTN_RIGHT) {
            if (g_app.disc_idx + 1 < g_app.game_count) { g_app.disc_idx++; ui_feedback_move(); }
        } else if (pad->pressed & NP_BTN_SQUARE) {
            if (active_game()) {
                g_app.modal = NP_MODAL_INFO;
                ui_feedback_select();
            }
        } else if (pad->pressed & NP_BTN_TRIANGLE) {
            NpGame *g = active_game();
            if (g && g->mod_count > 0) {
                np_refresh_game_mods_state(g);
                g_app.mod_sel = 0;
                g_app.mod_cat = 0;
                g_app.mod_status[0] = '\0';
                g_app.modal = NP_MODAL_MODS;
                ui_feedback_select();
            }
        } else if (pad->pressed & NP_BTN_CROSS) {
            handle_game_activate(active_game());
        }
    } else if (g_app.page == NP_PAGE_BROWSE) {
        if (pad->pressed & (NP_BTN_L2 | NP_BTN_R2)) {
            if (pad->pressed & NP_BTN_L2) g_app.browse_cat = (g_app.browse_cat + k_cat_count - 1) % k_cat_count;
            else g_app.browse_cat = (g_app.browse_cat + 1) % k_cat_count;
            g_app.grid_sel = 0;
            rebuild_filter();
            ui_feedback_move();
            return;
        }
        if (pad->pressed & NP_BTN_TRIANGLE) {
            g_app.modal = NP_MODAL_SEARCH;
            ui_feedback_select();
            return;
        }
        if ((pad->pressed & NP_BTN_CIRCLE) && g_app.search_query[0]) {
            g_app.search_query[0] = '\0';
            g_app.grid_sel = 0;
            rebuild_filter();
            ui_feedback_back();
            return;
        }
        if (g_app.filtered_count > 0) {
            const int cols = 4;
            if (pad->repeated & NP_BTN_LEFT) {
                if (g_app.grid_sel > 0) { g_app.grid_sel--; ui_feedback_move(); }
            } else if (pad->repeated & NP_BTN_RIGHT) {
                if (g_app.grid_sel + 1 < g_app.filtered_count) { g_app.grid_sel++; ui_feedback_move(); }
            } else if (pad->repeated & NP_BTN_UP) {
                if (g_app.grid_sel >= cols) { g_app.grid_sel -= cols; ui_feedback_move(); }
            } else if (pad->repeated & NP_BTN_DOWN) {
                if (g_app.grid_sel + cols < g_app.filtered_count) { g_app.grid_sel += cols; ui_feedback_move(); }
            } else if (pad->pressed & NP_BTN_SQUARE) {
                if (active_game()) {
                    g_app.modal = NP_MODAL_INFO;
                    ui_feedback_select();
                }
            } else if (pad->pressed & NP_BTN_CROSS) {
                handle_game_activate(active_game());
            }
        }
    } else if (g_app.page == NP_PAGE_DOWNLOADS) {
        if ((pad->pressed & NP_BTN_R2) && g_app.dl.status == NP_DL_RUNNING) {
            g_app.dl.pause_requested = !g_app.dl.pause_requested;
            np_pause_mod_stream(g_app.dl.pause_requested != 0);
            ui_feedback_select();
            show_toast(g_app.dl.pause_requested ? "Download paused" : "Download resumed", false);
        } else if ((pad->pressed & NP_BTN_CIRCLE) && g_app.dl.status == NP_DL_RUNNING) {
            g_app.dl.pause_requested = 0;
            g_app.dl.cancel_requested = 1;
            np_cancel_mod_stream();
            ui_feedback_back();
            show_toast("Cancelling download...", false);
        } else if ((pad->pressed & NP_BTN_CIRCLE) && g_app.dl.status != NP_DL_IDLE && g_app.dl.status != NP_DL_INSTALLING) {
            g_app.dl.status = NP_DL_IDLE;
            ui_feedback_back();
        }
        int lcnt = library_game_count();
        if (g_app.dl_sel >= lcnt) g_app.dl_sel = (lcnt > 0) ? (lcnt - 1) : 0;
        if (lcnt > 0) {
            if (pad->repeated & NP_BTN_UP) {
                if (g_app.dl_sel > 0) { g_app.dl_sel--; ui_feedback_move(); }
            } else if (pad->repeated & NP_BTN_DOWN) {
                if (g_app.dl_sel + 1 < lcnt) { g_app.dl_sel++; ui_feedback_move(); }
            } else if (pad->pressed & NP_BTN_CROSS) {
                NpGame *g = library_game_at(g_app.dl_sel);
                if (g) handle_game_activate(g);
            } else if (pad->pressed & NP_BTN_TRIANGLE) {
                NpGame *g = library_game_at(g_app.dl_sel);
                if (g) {
                    g_app.manage_sel = 0;
                    g_app.modal = NP_MODAL_MANAGE;
                    ui_feedback_select();
                }
            } else if (pad->pressed & NP_BTN_SQUARE) {
                if (library_game_at(g_app.dl_sel)) {
                    g_app.modal = NP_MODAL_INFO;
                    ui_feedback_select();
                }
            }
        } else if (pad->pressed & NP_BTN_SQUARE) {
            for (int gi = 0; gi < g_app.game_count; gi++) np_refresh_game_install_state(&g_app.games[gi]);
            refresh_storage_and_pkgs();
            ui_feedback_select();
            show_toast(L->toast_refreshed, false);
        }
    } else if (g_app.page == NP_PAGE_SETTINGS) {
        const int total_items = 7;
        if (pad->repeated & NP_BTN_UP) {
            g_app.settings_btn = (g_app.settings_btn + total_items - 1) % total_items;
            ui_feedback_move();
        } else if (pad->repeated & NP_BTN_DOWN) {
            g_app.settings_btn = (g_app.settings_btn + 1) % total_items;
            ui_feedback_move();
        } else if (pad->repeated & NP_BTN_LEFT) {
            if (g_app.settings_btn <= 3) adjust_setting(g_app.settings_btn, -1);
        } else if (pad->repeated & NP_BTN_RIGHT) {
            if (g_app.settings_btn <= 3) adjust_setting(g_app.settings_btn, 1);
        } else if (pad->pressed & NP_BTN_CROSS) {
            if (g_app.settings_btn <= 3) {
                adjust_setting(g_app.settings_btn, 1);
            } else if (g_app.settings_btn == 4) {
                bool is_ar = (strcmp(L->code, "AR") == 0);
                if (g_app.dl.status == NP_DL_RUNNING || g_app.dl.status == NP_DL_INSTALLING || g_app.bgft_track_count > 0) {
                    ui_feedback_back();
                    show_toast(is_ar ? "انتظر انتهاء التحميل الجاري أولاً"
                                     : "Wait for active downloads to finish first", true);
                } else {
                    ui_feedback_select();
                    int cleaned = np_clean_leftover_game_data(g_app.games, g_app.game_count);
                    refresh_storage_and_pkgs();
                    if (cleaned < 0) {
                        show_toast(is_ar ? "المساعد غير جاهز (تأكد من تفعيل elfldr 9021)"
                                         : "Helper not ready (enable elfldr on port 9021)", true);
                    } else if (cleaned == 0) {
                        show_toast(is_ar ? "لا توجد بقايا لألعاب محذوفة"
                                         : "No leftover game data found", false);
                    } else {
                        char tmsg[128];
                        snprintf(tmsg, sizeof(tmsg),
                                 is_ar ? "تم تنظيف بقايا %d لعبة محذوفة بنجاح!"
                                       : "Cleaned %d leftover game folder(s)!", cleaned);
                        show_toast(tmsg, false);
                    }
                }
            } else if (g_app.settings_btn == 5) {
                g_kb_row = 0;
                g_kb_col = 0;
                g_app.modal = NP_MODAL_VIP_INPUT;
                ui_feedback_select();
            }
        } else if (pad->pressed & NP_BTN_SQUARE) {
            ui_feedback_select();
            start_net_diag();
        } else if (pad->pressed & NP_BTN_TRIANGLE) {
            char umsg[160] = {0};
            bool updated = np_check_app_update(true, umsg, sizeof(umsg));
            if (updated) {
                ui_feedback_install();
                show_toast("Updated! Restarting NextPort Store...", false);
                trigger_self_restart_after_update();
            } else {
                ui_feedback_select();
                show_toast(umsg[0] ? umsg : "Update check complete", false);
            }
        }
    }
}

/* ==================== OFFICIAL SONY PLAYSTATION 5 STORE UI ==================== */

static void draw_shadow_text(int x, int y, int max_w, const char *txt, int px, uint32_t col) {
    np_text_draw_clipped(x + 2, y + 2, max_w, txt, px, true, np_rgba(0, 0, 0, 190));
    np_text_draw_clipped(x, y, max_w, txt, px, true, col);
}

/* Luxury Liquid-Glass / Frosted Glassmorphism Panel (SDF anti-aliased, locked 59.4 FPS) */
static void draw_glass_panel(int x, int y, int w, int h, int r,
                             uint32_t top_col, uint32_t bot_col,
                             uint32_t rim_col, bool with_sheen) {
    np_gfx_round_rect(x + 1, y + 4, w, h, r, np_rgba(0, 4, 14, 72));
    np_gfx_round_rect_vgrad(x, y, w, h, r, top_col, bot_col);
    if (with_sheen && h >= 32) {
        int sh = h / 2;
        if (sh > 48) sh = 48;
        np_gfx_round_rect_vgrad(x + 1, y + 1, w - 2, sh, r > 1 ? r - 1 : r,
                                np_rgba(255, 255, 255, 34), np_rgba(255, 255, 255, 0));
    }
    np_gfx_round_rect_outline(x, y, w, h, r, 1, rim_col);
}

/* Active Crystal-Glass Pill (replaces opaque solid-white active pills with translucent crystal glass) */
static void draw_crystal_active(int x, int y, int w, int h, int r) {
    np_gfx_round_rect_outline(x - 3, y - 3, w + 6, h + 6, r + 3, 2, np_rgba(145, 215, 255, 95));
    np_gfx_round_rect_vgrad(x, y, w, h, r, np_rgba(255, 255, 255, 96), np_rgba(155, 205, 255, 62));
    int sh = h / 2;
    if (sh > 36) sh = 36;
    np_gfx_round_rect_vgrad(x + 1, y + 1, w - 2, sh, r > 1 ? r - 1 : r,
                            np_rgba(255, 255, 255, 58), np_rgba(255, 255, 255, 0));
    np_gfx_round_rect_outline(x, y, w, h, r, 2, np_rgba(255, 255, 255, 235));
}

static void render_ps5_base(const NpGame *hero) {
    (void)hero;
    int slot = g_hero_active_slot;
    int prev = g_hero_prev_slot;
    uint32_t seq = g_hero_seq;
    if (seq != g_hero_seen_seq) {
        g_hero_seen_seq = seq;
        g_hero_fade = (prev >= 0 && prev < NP_HERO_SLOTS && prev != slot) ? 0.0f : 1.0f;
    }
    bool slot_valid = (slot >= 0 && slot < NP_HERO_SLOTS && g_hero_slots[slot] != NULL);
    bool prev_valid = (prev >= 0 && prev < NP_HERO_SLOTS && prev != slot && g_hero_slots[prev] != NULL);

    /* Advance silky cubic-out cross-fade (~0.16s) on main thread only (100% race-free) */
    if (g_hero_fade < 1.0f) {
        g_hero_fade += 0.105f;
        if (g_hero_fade >= 1.0f) g_hero_fade = 1.0f;
    }
    float fade = g_hero_fade;

    if (g_app.page == NP_PAGE_DISCOVER) {
        if (slot_valid) {
            if (prev_valid && fade < 0.995f) {
                float eased = 1.0f - (1.0f - fade) * (1.0f - fade);
                np_gfx_blit_hero_bg_blend(g_hero_slots[prev], g_hero_slots[slot], NP_HERO_H,
                                          (uint8_t)(eased * 255.0f + 0.5f));
            } else {
                /* Vignettes are pre-baked on the loader thread -> single memcpy, ZERO per-frame overdraw! */
                np_gfx_blit_hero_bg(g_hero_slots[slot], NP_HERO_H);
            }
        } else if (g_app.default_bg.pixels) {
            np_gfx_draw_img(&g_app.default_bg, 0, 0, NP_SCREEN_W, NP_HERO_H, 255);
            np_gfx_vgrad(0, 0, NP_SCREEN_W, 160, np_rgba(6, 10, 20, 195), np_rgba(6, 10, 20, 0));
            np_gfx_hgrad(0, 0, 1140, NP_HERO_H, np_rgba(8, 12, 22, 232), np_rgba(8, 12, 22, 0));
            np_gfx_vgrad(320, 350, NP_SCREEN_W - 320, 390, np_rgba(8, 12, 22, 0), np_rgba(8, 12, 22, 255));
            np_gfx_vgrad(0, 440, 320, 300, np_rgba(8, 12, 22, 0), np_rgba(8, 12, 22, 255));
        } else {
            np_gfx_rect(0, 0, NP_SCREEN_W, NP_HERO_H, np_rgba(8, 12, 22, 255));
        }
        /* Deep ambient sapphire floor beneath the floating tiles (no full-screen clear needed!) */
        np_gfx_vgrad(0, NP_HERO_H, NP_SCREEN_W, NP_SCREEN_H - NP_HERO_H,
                     np_rgba(8, 12, 22, 255), np_rgba(12, 20, 38, 255));
    } else {
        /* Signature youss17x luxury sapphire wallpaper pre-decoded in WB_ONION Direct Memory (0.3ms memcpy!) */
        if (g_tabs_bg_onion) {
            np_gfx_blit_hero_bg(g_tabs_bg_onion, NP_SCREEN_H);
        } else {
            np_gfx_vgrad(0, 0, NP_SCREEN_W, 420,
                         np_rgba(18, 34, 66, 255), np_rgba(8, 13, 25, 255));
            np_gfx_vgrad(0, 420, NP_SCREEN_W, NP_SCREEN_H - 420,
                         np_rgba(8, 13, 25, 255), np_rgba(12, 21, 40, 255));
        }
    }
}

static void render_ps5_topbar(void) {
    const NpStrings *L = cur_lang();
    if (g_app.logo.pixels) {
        np_gfx_round_rect_outline(82, 32, 48, 48, 12, 1, np_rgba(255, 255, 255, 90));
        np_gfx_draw_img_rounded(&g_app.logo, 84, 34, 44, 44, 10, 255);
    }
    draw_shadow_text(142, 42, 180, "NEXTPORT", 24, np_rgba(245, 250, 255, 255));

    /* Individual separate crystal-glass pills for each tab (no outer combined bar) */
    int tx = 340;
    for (int i = 0; i < NP_PAGE_COUNT; i++) {
        bool active = (i == (int)g_app.page);
        char tab_lbl[64];
        if (i == NP_PAGE_DOWNLOADS && g_app.dl.status == NP_DL_RUNNING) {
            int pct = (g_app.dl.total > 0) ? (int)((g_app.dl.downloaded * 100) / g_app.dl.total) : 0;
            if (pct > 100) pct = 100;
            snprintf(tab_lbl, sizeof(tab_lbl), "%s %d%%", L->tab_downloads, pct);
        } else {
            snprintf(tab_lbl, sizeof(tab_lbl), "%s", lang_page_name(L, i));
        }
        int tw = np_text_measure(tab_lbl, 21, true);
        int pw = tw + 46;
        if (active) {
            draw_crystal_active(tx, 34, pw, 44, 22);
            np_text_draw(tx + 23, 43, tab_lbl, 21, true, np_rgba(255, 255, 255, 255));
        } else {
            draw_glass_panel(tx, 34, pw, 44, 22,
                             np_rgba(255, 255, 255, 26), np_rgba(16, 26, 48, 130),
                             np_rgba(210, 235, 255, 88), true);
            np_text_draw(tx + 23, 43, tab_lbl, 21, false, np_rgba(225, 236, 252, 235));
        }
        tx += pw + 16;
    }

    if (g_app.vip_active) {
        const char *vl = "★ VIP";
        int vw = np_text_measure(vl, 19, true) + 34;
        draw_glass_panel(tx + 4, 36, vw, 40, 20,
                         np_rgba(180, 128, 28, 195), np_rgba(68, 44, 12, 225),
                         np_rgba(255, 220, 120, 220), true);
        np_text_draw(tx + 21, 44, vl, 19, true, np_rgba(255, 236, 165, 255));
    }

    if (g_app.banner[0]) {
        /* Luxury animated PS5 glass marquee ticker aligned in top-right header bar */
        int bpx = tx + 24;
        if (bpx < 1080) bpx = 1080;
        int bpw = (NP_SCREEN_W - 84) - bpx;
        int bpy = 34, bph = 44;
        if (bpw >= 320) {
            float pulse = 0.5f + 0.5f * sinf(g_app.pulse_t * 2.4f);
            uint8_t rim_a = (uint8_t)(125 + (int)(85.0f * pulse));
            uint8_t glow_a = (uint8_t)(28 + (int)(36.0f * pulse));

            np_gfx_round_rect_outline(bpx - 2, bpy - 2, bpw + 4, bph + 4, 24, 2,
                                      np_rgba(70, 195, 255, glow_a));
            draw_glass_panel(bpx, bpy, bpw, bph, 22,
                             np_rgba(24, 52, 102, 188), np_rgba(10, 20, 44, 218),
                             np_rgba(135, 218, 255, rim_a), true);

            /* Gliding specular light sweep along top glass rim */
            float sweep_t = fmodf(g_app.pulse_t * 0.28f, 1.0f);
            int sw_w = 150;
            int sw_x = bpx + 24 + (int)(sweep_t * (float)(bpw - 48 - sw_w));
            np_gfx_round_rect_hgrad(sw_x, bpy + 1, sw_w / 2, 2, 1,
                                    np_rgba(180, 235, 255, 0), np_rgba(220, 246, 255, 165));
            np_gfx_round_rect_hgrad(sw_x + sw_w / 2, bpy + 1, sw_w / 2, 2, 1,
                                    np_rgba(220, 246, 255, 165), np_rgba(180, 235, 255, 0));

            /* Left luminous NEWS badge + pulsing live dot */
            const char *news_lbl = cur_lang_v6()->badge_news;
            int nlw = np_text_measure(news_lbl, 14, true);
            int badge_x = bpx + 8, badge_y = bpy + 7, badge_w = nlw + 42, badge_h = 30;
            if (badge_w < 84) badge_w = 84;
            np_gfx_round_rect_hgrad(badge_x, badge_y, badge_w, badge_h, 15,
                                    np_rgba(28, 130, 255, 235), np_rgba(75, 198, 255, 240));
            uint8_t dot_a = (uint8_t)(140 + (int)(115.0f * pulse));
            np_gfx_round_rect(badge_x + 11, badge_y + 10, 10, 10, 5, np_rgba(255, 255, 255, dot_a));
            np_text_draw(badge_x + 28, badge_y + 6, news_lbl, 14, true, np_rgba(255, 255, 255, 255));

            /* Smooth 60 FPS continuous marquee text with 24px feathered alpha fade on both edges */
            int clip_x0 = badge_x + badge_w + 12;
            int clip_x1 = bpx + bpw - 16;
            char ticker[320];
            snprintf(ticker, sizeof(ticker), "%s     •     ", g_app.banner);
            int span = np_text_measure(ticker, 17, true);
            if (span < 120) span = 120;
            int off = (int)fmodf(g_app.pulse_t * 60.0f, (float)span);

            np_text_set_clip_x(clip_x0, clip_x1, 24);
            for (int mx = clip_x0 - off; mx < clip_x1; mx += span) {
                np_text_draw(mx, bpy + 12, ticker, 17, true, np_rgba(238, 248, 255, 252));
            }
            np_text_set_clip_x(0, NP_SCREEN_W, 0);
        }
    }
}

static void render_featured_page(void) {
    const NpStrings *L = cur_lang();
    if (g_app.game_count <= 0) {
        int cw = 880, ch = 260;
        int cx = (NP_SCREEN_W - cw) / 2, cy = 330;
        draw_glass_panel(cx, cy, cw, ch, 28,
                         np_rgba(44, 66, 108, 185), np_rgba(14, 22, 44, 220),
                         np_rgba(195, 225, 255, 130), true);
        const char *title = (g_app.catalog_http_status == 429)
            ? "Server busy — daily limit reached (HTTP 429)"
            : (g_app.catalog_http_status > 0
                ? "Could not load catalog from server"
                : "Could not connect to NextPort server");
        int tw = np_text_measure(title, 28, true);
        draw_shadow_text(cx + (cw - tw) / 2, cy + 44, cw - 60, title, 28, np_rgba(255, 255, 255, 255));
        const char *hint = (g_app.catalog_http_status == 429)
            ? "Please try again shortly or update NextPort Store to the latest version."
            : "Check your PS5 internet connection and press Triangle to retry.";
        int hw = np_text_measure(hint, 19, false);
        np_text_draw(cx + (cw - hw) / 2, cy + 104, hint, 19, false, np_rgba(200, 222, 248, 235));
        const NpLangExtra *E = cur_lang_ex();
        int bw = np_gfx_measure_ps_btn("TRI", E->btn_retry);
        draw_glass_panel(cx + (cw - (bw + 48)) / 2, cy + 168, bw + 48, 52, 26,
                         np_rgba(45, 165, 255, 195), np_rgba(20, 95, 195, 210),
                         np_rgba(185, 232, 255, 175), true);
        np_gfx_draw_ps_btn(cx + (cw - bw) / 2, cy + 176, "TRI", E->btn_retry);
        return;
    }

    const NpGame *sel = &g_app.games[g_app.disc_idx];
    int hx = 84;
    int by = 376;

    /* Official pure-white Sony PS5 badge (identical to PS5 Home Screen) */
    int next_x = hx + 80;
    if (g_ps5_badge.pixels) {
        np_gfx_draw_img(&g_ps5_badge, hx, by - 2, 82, 32, 255);
        next_x = hx + 94;
    } else {
        np_gfx_round_rect(hx, by, 68, 28, 6, np_rgba(255, 255, 255, 255));
        np_text_draw(hx + 14, by + 4, "PS5", 18, true, np_rgba(26, 30, 38, 255));
    }
    if (sel->coming_soon) {
        const char *cs = cur_lang_v6()->badge_coming_soon;
        int csw = np_text_measure(cs, 15, true) + 34;
        draw_glass_panel(next_x, by - 2, csw, 32, 16,
                         np_rgba(168, 85, 247, 220), np_rgba(105, 40, 195, 230),
                         np_rgba(232, 195, 255, 195), true);
        np_text_draw(next_x + 17, by + 5, cs, 15, true, np_rgba(255, 255, 255, 255));
        next_x += csw + 12;
    } else {
        /* Version in its own individual glass pill (show latest patched version if available) */
        char ver_s[32];
        const char *disp_ver = (sel->patch_url[0] && sel->patch_version[0]) ? sel->patch_version : sel->version;
        snprintf(ver_s, sizeof(ver_s), "v%s", disp_ver);
        int vw = np_text_measure(ver_s, 18, false) + 32;
        draw_glass_panel(next_x, by - 2, vw, 32, 16,
                         np_rgba(255, 255, 255, 28), np_rgba(16, 26, 48, 138),
                         np_rgba(215, 235, 255, 98), true);
        np_text_draw(next_x + 16, by + 3, ver_s, 18, false, np_rgba(240, 248, 255, 248));
        next_x += vw + 12;

        /* Size in its own individual glass pill */
        int sw = np_text_measure(sel->size_str, 18, false) + 32;
        draw_glass_panel(next_x, by - 2, sw, 32, 16,
                         np_rgba(255, 255, 255, 28), np_rgba(16, 26, 48, 138),
                         np_rgba(215, 235, 255, 98), true);
        np_text_draw(next_x + 16, by + 3, sel->size_str, 18, false, np_rgba(240, 248, 255, 248));
        next_x += sw + 12;

        if (sel->installed) {
            int iw = np_text_measure(L->installed_badge, 15, true) + 32;
            draw_glass_panel(next_x, by - 2, iw, 32, 16,
                             np_rgba(40, 235, 145, 205), np_rgba(16, 155, 95, 210),
                             np_rgba(185, 255, 222, 165), true);
            np_text_draw(next_x + 16, by + 5, L->installed_badge, 15, true, np_rgba(255, 255, 255, 255));
            next_x += iw + 12;
        }
    }
    if (sel->patch_url[0] && (!sel->installed || sel->update_available)) {
        char pbadge[48];
        if (sel->patch_version[0])
            snprintf(pbadge, sizeof(pbadge), "UPDATE v%s", sel->patch_version);
        else
            snprintf(pbadge, sizeof(pbadge), "UPDATE");
        int pw = np_text_measure(pbadge, 15, true) + 32;
        draw_glass_panel(next_x, by - 2, pw, 32, 16,
                         np_rgba(45, 175, 255, 210), np_rgba(20, 105, 210, 220),
                         np_rgba(185, 232, 255, 175), true);
        np_text_draw(next_x + 16, by + 5, pbadge, 15, true, np_rgba(255, 255, 255, 255));
        next_x += pw + 12;
    }
    if (!sel->coming_soon) {
        char fwb[48];
        bool fw_ok = np_game_fw_badge(sel, fwb, sizeof(fwb));
        int fww = np_text_measure(fwb, 15, true) + 30;
        draw_glass_panel(next_x, by - 2, fww, 32, 16,
                         fw_ok ? np_rgba(32, 190, 130, 195) : np_rgba(225, 148, 28, 210),
                         fw_ok ? np_rgba(14, 125, 85, 210) : np_rgba(165, 92, 14, 220),
                         fw_ok ? np_rgba(165, 255, 218, 165) : np_rgba(255, 226, 155, 185), true);
        np_text_draw(next_x + 15, by + 5, fwb, 15, true, np_rgba(255, 255, 255, 255));
    }

    draw_shadow_text(hx, by + 44, 1080, sel->title, 50, np_rgba(255, 255, 255, 255));

    const char *sub = sel->features[0] ? sel->features : sel->description;
    if (sub && *sub) {
        np_text_draw_clipped(hx, by + 112, 980, sub, 22, false, np_rgba(220, 232, 248, 240));
    }

    /* PlayStation Store-style Live Release Countdown (like GTA 6 pre-order unlock) */
    int64_t rel_rem = sel->coming_soon ? game_release_remaining(sel) : 0;
    if (rel_rem > 0) {
        int64_t d = rel_rem / 86400;
        int64_t h = (rel_rem % 86400) / 3600;
        int64_t m = (rel_rem % 3600) / 60;
        int64_t s = rel_rem % 60;
        bool is_ar = (strcmp(L->code, "AR") == 0);
        const char *hdr = is_ar ? "يُفتح التثبيت خلال" : "UNLOCKS IN";
        int px = hx, py = by + 148;
        int hdr_w = np_text_measure(hdr, 14, true) + 28;
        draw_glass_panel(px, py + 16, hdr_w, 32, 16,
                         np_rgba(148, 72, 245, 215), np_rgba(88, 34, 178, 228),
                         np_rgba(225, 190, 255, 190), true);
        np_text_draw(px + 14, py + 23, hdr, 14, true, np_rgba(255, 255, 255, 255));

        int bx = px + hdr_w + 16;
        int vals[4] = { (int)d, (int)h, (int)m, (int)s };
        const char *units_en[4] = { "DAYS", "HRS", "MIN", "SEC" };
        const char *units_ar[4] = { "يوم", "ساعة", "دقيقة", "ثانية" };
        for (int k = 0; k < 4; k++) {
            draw_glass_panel(bx, py, 74, 64, 16,
                             np_rgba(36, 48, 86, 205), np_rgba(14, 20, 42, 232),
                             np_rgba(175, 215, 255, 160), true);
            char nb[12];
            snprintf(nb, sizeof(nb), "%02d", vals[k]);
            int nw = np_text_measure(nb, 26, true);
            np_text_draw(bx + (74 - nw) / 2, py + 8, nb, 26, true, np_rgba(255, 255, 255, 255));
            const char *u = is_ar ? units_ar[k] : units_en[k];
            int uw = np_text_measure(u, 11, true);
            np_text_draw(bx + (74 - uw) / 2, py + 41, u, 11, true, np_rgba(170, 208, 255, 235));
            bx += 74;
            if (k < 3) {
                np_text_draw(bx + 5, py + 14, ":", 24, true, np_rgba(200, 225, 255, 210));
                bx += 18;
            }
        }
    }

    /* Live PS5 BGFT download progress bar for the hovered game (supports multi-download tracking) */
    const NpBgftTrack *ht = NULL;
    for (int i = 0; i < g_app.bgft_track_count; i++) {
        if (g_app.bgft_tracks[i].active && g_app.bgft_tracks[i].total > 0 &&
            strcmp(sel->id, g_app.bgft_tracks[i].tid) == 0) {
            ht = &g_app.bgft_tracks[i];
            break;
        }
    }
    if (ht) {
        int px = hx, py = by + 154, pw = 560, ph = 64;
        draw_glass_panel(px, py, pw, ph, 18,
                         np_rgba(24, 46, 86, 195), np_rgba(10, 18, 38, 225),
                         np_rgba(110, 205, 255, 165), true);
        double pct = (double)ht->downloaded * 100.0 / (double)ht->total;
        if (pct > 100.0) pct = 100.0;
        double dl_gb = (double)ht->downloaded / (1024.0 * 1024.0 * 1024.0);
        double tot_gb = (double)ht->total / (1024.0 * 1024.0 * 1024.0);
        const NpLangExtra *E = cur_lang_ex();
        char ptxt[128];
        if (ht->remain_sec > 0) {
            double rem_mb = (ht->total > ht->downloaded)
                ? ((double)(ht->total - ht->downloaded) / (1024.0 * 1024.0))
                : 0.0;
            double mbps = rem_mb / (double)ht->remain_sec;
            if (mbps >= 0.1 && mbps < 500.0) {
                snprintf(ptxt, sizeof(ptxt), "%s  %.0f%%  |  %.2f / %.2f GB  |  %.1f MB/s  |  %um %02us",
                         E->lbl_downloading, pct, dl_gb, tot_gb, mbps, ht->remain_sec / 60u, ht->remain_sec % 60u);
            } else {
                snprintf(ptxt, sizeof(ptxt), "%s  %.0f%%  |  %.2f / %.2f GB  |  %um %02us",
                         E->lbl_downloading, pct, dl_gb, tot_gb, ht->remain_sec / 60u, ht->remain_sec % 60u);
            }
        } else {
            snprintf(ptxt, sizeof(ptxt), "%s  %.0f%%  |  %.2f / %.2f GB", E->lbl_downloading, pct, dl_gb, tot_gb);
        }
        np_text_draw_clipped(px + 18, py + 10, pw - 36, ptxt, 17, true, np_rgba(230, 245, 255, 255));
        int bar_x = px + 18, bar_y = py + 40, bar_w = pw - 36, bar_h = 12;
        np_gfx_round_rect(bar_x, bar_y, bar_w, bar_h, 6, np_rgba(255, 255, 255, 32));
        int fill_w = (int)((double)bar_w * (pct / 100.0));
        if (fill_w > 0) {
            if (fill_w < 12) fill_w = 12;
            if (fill_w > bar_w) fill_w = bar_w;
            np_gfx_round_rect(bar_x, bar_y, fill_w, bar_h, 6, np_rgba(45, 185, 255, 255));
        }
    } else if ((g_app.dl.status == NP_DL_RUNNING || g_app.dl.status == NP_DL_INSTALLING) &&
               g_app.dl.title_id[0] && strcmp(sel->id, g_app.dl.title_id) == 0) {
        int px = hx, py = by + 154, pw = 560, ph = 64;
        draw_glass_panel(px, py, pw, ph, 18,
                         np_rgba(24, 46, 86, 195), np_rgba(10, 18, 38, 225),
                         np_rgba(110, 205, 255, 165), true);
        double pct = (g_app.dl.status == NP_DL_INSTALLING) ? 100.0
                   : (g_app.dl.total > 0 ? (double)g_app.dl.downloaded * 100.0 / (double)g_app.dl.total : 0.0);
        if (pct > 100.0) pct = 100.0;
        const NpLangExtra *E = cur_lang_ex();
        char ptxt[128];
        if (g_app.dl.status == NP_DL_INSTALLING) {
            snprintf(ptxt, sizeof(ptxt), "%s", g_app.dl.status_msg[0] ? g_app.dl.status_msg : "Installing...");
        } else if (g_app.dl.pause_requested) {
            if (g_app.dl.total >= 1024ULL * 1024ULL * 1024ULL) {
                double dl_gb = (double)g_app.dl.downloaded / (1024.0 * 1024.0 * 1024.0);
                double tot_gb = (double)g_app.dl.total / (1024.0 * 1024.0 * 1024.0);
                snprintf(ptxt, sizeof(ptxt), "%s  %.0f%%  |  %.2f / %.2f GB", L->toast_dl_paused, pct, dl_gb, tot_gb);
            } else {
                double dl_mb = (double)g_app.dl.downloaded / (1024.0 * 1024.0);
                double tot_mb = (double)g_app.dl.total / (1024.0 * 1024.0);
                snprintf(ptxt, sizeof(ptxt), "%s  %.0f%%  |  %.0f / %.0f MB", L->toast_dl_paused, pct, dl_mb, tot_mb);
            }
        } else {
            uint32_t eta_sec = 0;
            if (g_app.dl.speed_mbps >= 0.1 && g_app.dl.total > g_app.dl.downloaded) {
                double rem_mb = (double)(g_app.dl.total - g_app.dl.downloaded) / (1024.0 * 1024.0);
                double sec = rem_mb / g_app.dl.speed_mbps;
                if (sec >= 1.0 && sec < 86400.0) eta_sec = (uint32_t)sec;
            }
            if (g_app.dl.total >= 1024ULL * 1024ULL * 1024ULL) {
                double dl_gb = (double)g_app.dl.downloaded / (1024.0 * 1024.0 * 1024.0);
                double tot_gb = (double)g_app.dl.total / (1024.0 * 1024.0 * 1024.0);
                if (eta_sec > 0)
                    snprintf(ptxt, sizeof(ptxt), "%s  %.0f%%  |  %.2f / %.2f GB  |  %.1f MB/s  |  %um %02us",
                             E->lbl_downloading, pct, dl_gb, tot_gb, g_app.dl.speed_mbps, eta_sec / 60u, eta_sec % 60u);
                else
                    snprintf(ptxt, sizeof(ptxt), "%s  %.0f%%  |  %.2f / %.2f GB  |  %.1f MB/s",
                             E->lbl_downloading, pct, dl_gb, tot_gb, g_app.dl.speed_mbps);
            } else {
                double dl_mb = (double)g_app.dl.downloaded / (1024.0 * 1024.0);
                double tot_mb = (double)g_app.dl.total / (1024.0 * 1024.0);
                if (eta_sec > 0)
                    snprintf(ptxt, sizeof(ptxt), "%s  %.0f%%  |  %.0f / %.0f MB  |  %.1f MB/s  |  %um %02us",
                             E->lbl_downloading, pct, dl_mb, tot_mb, g_app.dl.speed_mbps, eta_sec / 60u, eta_sec % 60u);
                else
                    snprintf(ptxt, sizeof(ptxt), "%s  %.0f%%  |  %.0f / %.0f MB  |  %.1f MB/s",
                             E->lbl_downloading, pct, dl_mb, tot_mb, g_app.dl.speed_mbps);
            }
        }
        np_text_draw_clipped(px + 18, py + 10, pw - 36, ptxt, 17, true, np_rgba(230, 245, 255, 255));
        int bar_x = px + 18, bar_y = py + 40, bar_w = pw - 36, bar_h = 12;
        np_gfx_round_rect(bar_x, bar_y, bar_w, bar_h, 6, np_rgba(255, 255, 255, 32));
        int fill_w = (int)((double)bar_w * (pct / 100.0));
        if (fill_w > 0) {
            if (fill_w < 12) fill_w = 12;
            if (fill_w > bar_w) fill_w = bar_w;
            np_gfx_round_rect(bar_x, bar_y, fill_w, bar_h, 6, np_rgba(45, 185, 255, 255));
        }
    }

    /* Game tiles float freely with NO background dock; selected tile gets crystal-glass frame */
    const int tile_sz = 252;
    const int tile_gap = 36;
    const int stride = tile_sz + tile_gap;
    const int base_y = 656;

    float target_x = (float)(g_app.disc_idx * stride) - 620.0f;
    float max_x = (float)(g_app.game_count * stride - (NP_SCREEN_W - 168));
    if (max_x < 0.0f) max_x = 0.0f;
    if (target_x < 0.0f) target_x = 0.0f;
    if (target_x > max_x) target_x = max_x;
    g_tile_scroll_x += (target_x - g_tile_scroll_x) * 0.22f;

    for (int i = 0; i < g_app.game_count; i++) {
        bool is_sel = (i == g_app.disc_idx);
        float target_a = is_sel ? 1.0f : 0.0f;
        g_disc_anim[i] += (target_a - g_disc_anim[i]) * 0.24f;
        if (fabsf(target_a - g_disc_anim[i]) < 0.002f) g_disc_anim[i] = target_a;
        float anim = g_disc_anim[i];

        int base_gx = 84 + i * stride - (int)g_tile_scroll_x;
        if (base_gx + tile_sz < -60 || base_gx > NP_SCREEN_W + 60) continue;

        /* PS5 Home Screen smooth scale-up (+24px) & lift (-14px) */
        int grow = (int)(anim * 24.0f + 0.5f);
        int cur_sz = tile_sz + grow;
        int gx = base_gx - grow / 2;
        int gy = base_y - (int)(anim * 14.0f + 0.5f) - grow / 2;
        int rad = 20 + (int)(anim * 4.0f + 0.5f);
        const NpGame *g = &g_app.games[i];

        float dl_pct = 0.0f;
        bool in_prog = get_game_install_progress(g, &dl_pct);

        /* Soft PS5 drop shadow beneath focused tile */
        if (anim > 0.05f) {
            uint8_t sh_a = (uint8_t)(anim * 95.0f);
            np_gfx_round_rect(gx + 4, gy + 12, cur_sz, cur_sz, rad + 4, np_rgba(0, 6, 18, sh_a));
        }

        /* Advance synchronized PS5 Home Screen diagonal Shine wave (top-left -> bottom-right every ~3.2s) */
        float ps5_sweep = -2.0f;
        if (is_sel) {
            static int s_last_disc = -1;
            static float s_sheen_t = 0.0f;
            if (g_app.disc_idx != s_last_disc) {
                s_last_disc = g_app.disc_idx;
                s_sheen_t = 0.0f;
            } else {
                s_sheen_t += (1.0f / 60.0f);
                if (s_sheen_t >= 4.4f) s_sheen_t = 0.0f;
            }
            if (s_sheen_t < 1.95f) {
                float u = s_sheen_t / 1.95f;
                float eased = u * u * (3.0f - 2.0f * u);
                ps5_sweep = -0.65f + eased * 3.30f; /* calm, luxurious PS5 glide from top-left to bottom-right */
            }
        }

        /* Restore the luminous orbiting PS5 focus border on focused tile only (zero dual-tile sqrt stutter) */
        if (is_sel && anim > 0.05f) {
            int gap = in_prog ? 10 : (g->installed ? 9 : 7);
            np_gfx_round_rect_glow_border(gx - gap, gy - gap, cur_sz + gap * 2, cur_sz + gap * 2,
                                          rad + gap, 3, g_app.pulse_t * 2.15f,
                                          np_rgba(175, 190, 212, 62),
                                          np_rgba(255, 255, 255, 255),
                                          np_rgba(235, 246, 255, 135),
                                          anim);
        }

        if (g->icon.pixels) {
            np_gfx_draw_img_rounded(&g->icon, gx, gy, cur_sz, cur_sz, rad, 255);
        } else {
            draw_glass_panel(gx, gy, cur_sz, cur_sz, rad,
                             np_rgba(36, 52, 82, 180), np_rgba(16, 24, 42, 215),
                             np_rgba(190, 220, 255, 70), true);
            np_text_draw_clipped(gx + 20, gy + cur_sz / 2 - 12, cur_sz - 40, g->id, 22, true, np_rgba(175, 205, 245, 235));
        }

        /* Synchronized velvety PS5 diagonal light veil gliding across the icon from top-left to bottom-right */
        if (anim > 0.35f && ps5_sweep > -1.0f) {
            np_gfx_round_rect_sheen(gx, gy, cur_sz, cur_sz, rad, ps5_sweep, (uint8_t)(anim * 98.0f));
        }

        /* Active download/install: luminous PS5 Electric Blue progress ring sweeping clockwise around icon */
        if (in_prog) {
            np_gfx_round_rect_progress(gx - 3, gy - 3, cur_sz + 6, cur_sz + 6, rad + 3, 5,
                                       dl_pct, g_app.pulse_t,
                                       np_rgba(0, 114, 255, 255), np_rgba(68, 236, 255, 255));
            char pbadge[16];
            if (dl_pct < 0.0f) snprintf(pbadge, sizeof(pbadge), "...");
            else snprintf(pbadge, sizeof(pbadge), "%d%%", (int)(dl_pct * 100.0f + 0.5f));
            int pbw = np_text_measure(pbadge, 15, true) + 22;
            int pbx = gx + cur_sz - pbw - 10;
            int pby = gy + cur_sz - 38;
            draw_glass_panel(pbx, pby, pbw, 28, 14,
                             np_rgba(12, 128, 255, 238), np_rgba(6, 72, 195, 245),
                             np_rgba(145, 235, 255, 230), true);
            np_text_draw(pbx + 11, pby + 4, pbadge, 15, true, np_rgba(255, 255, 255, 255));
        } else if (g->installed) {
            /* Installed game distinction: fast luminous neon Emerald Green border (zero stutter) */
            float gp = 0.78f + 0.22f * sinf(g_app.pulse_t * 2.8f);
            if (is_sel) {
                np_gfx_round_rect_glow_border(gx - 2, gy - 2, cur_sz + 4, cur_sz + 4, rad + 2, 4,
                                              g_app.pulse_t * 2.2f,
                                              np_rgba(16, 215, 115, 175),
                                              np_rgba(185, 255, 225, 255),
                                              np_rgba(28, 255, 145, 210),
                                              gp);
            } else {
                np_gfx_round_rect_outline(gx - 5, gy - 5, cur_sz + 10, cur_sz + 10, rad + 5, 4,
                                          np_rgba(28, 255, 145, (uint8_t)(72.0f * gp)));
                np_gfx_round_rect_outline(gx - 2, gy - 2, cur_sz + 4, cur_sz + 4, rad + 2, 3,
                                          np_rgba(48, 255, 158, (uint8_t)(235.0f * gp)));
            }
        }

        if (g->coming_soon) {
            char sn_buf[32];
            int64_t rem = game_release_remaining(g);
            const char *sn = cur_lang_v6()->badge_soon;
            if (rem > 0) {
                format_countdown_short(rem, sn_buf, sizeof(sn_buf));
                sn = sn_buf;
            }
            int sbw = np_text_measure(sn, 14, true) + 24;
            draw_glass_panel(gx + 14, gy + 14, sbw, 28, 14,
                             np_rgba(168, 85, 247, 225), np_rgba(105, 40, 195, 235),
                             np_rgba(235, 200, 255, 190), true);
            np_text_draw(gx + 26, gy + 18, sn, 14, true, np_rgba(255, 255, 255, 255));
        } else if (g->installed && g->update_available && g->patch_url[0]) {
            const char *ub = cur_lang_v6()->badge_update;
            int ubw = np_text_measure(ub, 14, true) + 24;
            draw_glass_panel(gx + 14, gy + 14, ubw, 28, 14,
                             np_rgba(24, 155, 255, 235), np_rgba(14, 92, 215, 240),
                             np_rgba(185, 235, 255, 210), true);
            np_text_draw(gx + 26, gy + 18, ub, 14, true, np_rgba(255, 255, 255, 255));
        }
        if (g->favorite) {
            draw_glass_panel(gx + cur_sz - 42, gy + 14, 28, 28, 14,
                             np_rgba(245, 185, 40, 235), np_rgba(195, 125, 15, 240),
                             np_rgba(255, 240, 180, 215), true);
            np_text_draw(gx + cur_sz - 35, gy + 17, "*", 19, true, np_rgba(255, 255, 255, 255));
        }

        np_text_draw_clipped(base_gx + 4, base_y + tile_sz + 24, tile_sz - 8, g->title, 20, is_sel,
                             is_sel ? np_rgba(255, 255, 255, 255) : np_rgba(195, 210, 232, 225));
    }
}

static int count_games_in_cat(int cat) {
    if (cat == 0) return g_app.game_count;
    int c = 0;
    for (int i = 0; i < g_app.game_count; i++) {
        if (cat == 5) {
            if (g_app.games[i].installed) c++;
        } else if (cat == 6) {
            if (g_app.games[i].patch_url[0]) c++;
        } else if (cat == 7) {
            if (g_app.games[i].favorite) c++;
        } else if (strcasecmp(g_app.games[i].category, k_cats[cat]) == 0) {
            c++;
        }
    }
    return c;
}

static void render_browse_page(void) {
    const NpStrings *L = cur_lang();
    int top_y = 122;
    int cx = 84;
    /* Show L2 trigger icon clearly on the left of categories */
    np_gfx_draw_ps_btn(cx, top_y + 3, "L2", NULL);
    cx += np_gfx_measure_ps_btn("L2", NULL) + 14;
    for (int i = 0; i < k_cat_count; i++) {
        bool act = (i == g_app.browse_cat);
        char clbl[64];
        snprintf(clbl, sizeof(clbl), "%s (%d)", lang_cat_name(L, i), count_games_in_cat(i));
        int tw = np_text_measure(clbl, 19, true);
        int pw = tw + 38;
        if (act) {
            draw_crystal_active(cx, top_y, pw, 42, 21);
            np_text_draw(cx + 19, top_y + 10, clbl, 19, true, np_rgba(255, 255, 255, 255));
        } else {
            draw_glass_panel(cx, top_y, pw, 42, 21,
                             np_rgba(255, 255, 255, 26), np_rgba(18, 28, 50, 145),
                             np_rgba(210, 232, 255, 80), true);
            np_text_draw(cx + 19, top_y + 10, clbl, 19, false, np_rgba(220, 232, 248, 235));
        }
        cx += pw + 12;
    }
    /* Show R2 trigger icon clearly on the right of categories */
    np_gfx_draw_ps_btn(cx, top_y + 3, "R2", NULL);
    if (g_app.search_query[0]) {
        char sq[160];
        snprintf(sq, sizeof(sq), "Search: \"%s\"  (O Clear)", g_app.search_query);
        int sw = np_text_measure(sq, 18, true) + 34;
        int sx = NP_SCREEN_W - 84 - sw;
        draw_glass_panel(sx, top_y, sw, 42, 21,
                         np_rgba(40, 125, 220, 185), np_rgba(18, 62, 135, 210),
                         np_rgba(165, 225, 255, 165), true);
        np_text_draw(sx + 17, top_y + 10, sq, 18, true, np_rgba(255, 255, 255, 255));
    }
    top_y += 72;

    if (g_app.filtered_count <= 0) {
        np_text_draw(84, top_y + 40, L->no_games_cat, 26, true, np_rgba(195, 208, 228, 235));
        return;
    }

    const int cols = 4;
    const int card_w = 414;
    const int card_h = 338;
    const int gap_x = 32;
    const int gap_y = 32;

    int sel_row = g_app.grid_sel / cols;
    float target_y = (float)(sel_row * (card_h + gap_y)) - 100.0f;
    if (target_y < 0.0f) target_y = 0.0f;
    g_app.grid_scroll_y += (target_y - g_app.grid_scroll_y) * 0.22f;

    for (int i = 0; i < g_app.filtered_count; i++) {
        bool is_sel = (i == g_app.grid_sel);
        float target_a = is_sel ? 1.0f : 0.0f;
        g_grid_anim[i] += (target_a - g_grid_anim[i]) * 0.24f;
        if (fabsf(target_a - g_grid_anim[i]) < 0.002f) g_grid_anim[i] = target_a;
        float anim = g_grid_anim[i];

        int col = i % cols;
        int row = i / cols;
        int grow = (int)(anim * 10.0f + 0.5f);
        int cw = card_w + grow;
        int ch = card_h + grow;
        int gx = 84 + col * (card_w + gap_x) - grow / 2;
        int gy = top_y + row * (card_h + gap_y) - (int)g_app.grid_scroll_y - (int)(anim * 6.0f + 0.5f) - grow / 2;
        if (gy + ch < top_y - 20 || gy > 990) continue;

        const NpGame *g = &g_app.games[g_app.filtered_idx[i]];
        float dl_pct = 0.0f;
        bool in_prog = get_game_install_progress(g, &dl_pct);

        if (is_sel && anim > 0.05f) {
            int gap = in_prog ? 9 : (g->installed ? 8 : 6);
            np_gfx_round_rect_glow_border(gx - gap, gy - gap, cw + gap * 2, ch + gap * 2,
                                          22 + gap, 3, g_app.pulse_t * 1.75f,
                                          np_rgba(185, 200, 218, 108),
                                          np_rgba(255, 255, 255, 255),
                                          np_rgba(215, 238, 255, 118),
                                          anim);
        }

        draw_glass_panel(gx, gy, cw, ch, 22,
                         is_sel ? np_rgba(44, 66, 108, 175) : np_rgba(30, 44, 72, 148),
                         is_sel ? np_rgba(16, 26, 48, 210) : np_rgba(12, 18, 34, 195),
                         is_sel ? np_rgba(225, 242, 255, 145) : np_rgba(200, 225, 255, 68),
                         is_sel);

        if (g->bg.pixels) {
            np_gfx_draw_img_rounded(&g->bg, gx + 10, gy + 10, cw - 20, 226, 15, 255);
        } else if (g->icon.pixels) {
            np_gfx_draw_img_rounded(&g->icon, gx + 10, gy + 10, cw - 20, 226, 15, 255);
        }
        if (anim > 0.35f) {
            static int s_last_grid = -1;
            static float s_grid_sheen_t = 0.0f;
            if (g_app.grid_sel != s_last_grid) {
                s_last_grid = g_app.grid_sel;
                s_grid_sheen_t = 0.0f;
            } else {
                s_grid_sheen_t += (1.0f / 60.0f);
                if (s_grid_sheen_t >= 4.4f) s_grid_sheen_t = 0.0f;
            }
            if (s_grid_sheen_t < 1.95f) {
                float u = s_grid_sheen_t / 1.95f;
                float eased = u * u * (3.0f - 2.0f * u);
                float sweep = -0.65f + eased * 3.30f;
                np_gfx_round_rect_sheen(gx + 10, gy + 10, cw - 20, 226, 15, sweep, (uint8_t)(anim * 98.0f));
            }
        }
        if (g->icon.pixels && g->bg.pixels) {
            np_gfx_draw_img_rounded(&g->icon, gx + 20, gy + 154, 70, 70, 12, 255);
            if (in_prog) {
                np_gfx_round_rect_progress(gx + 18, gy + 152, 74, 74, 14, 4,
                                           dl_pct, g_app.pulse_t,
                                           np_rgba(0, 114, 255, 255), np_rgba(68, 236, 255, 255));
            } else if (g->installed) {
                /* Ultra-fast 60 FPS neon emerald outline on Browse mini-icons */
                np_gfx_round_rect_outline(gx + 19, gy + 153, 72, 72, 13, 2, np_rgba(48, 255, 158, 240));
            } else {
                np_gfx_round_rect_outline(gx + 20, gy + 154, 70, 70, 12, 2, np_rgba(255, 255, 255, 200));
            }
        }

        if (in_prog) {
            np_gfx_round_rect_progress(gx - 2, gy - 2, cw + 4, ch + 4, 24, 5,
                                       dl_pct, g_app.pulse_t,
                                       np_rgba(0, 114, 255, 255), np_rgba(68, 236, 255, 255));
            char pbadge[16];
            if (dl_pct < 0.0f) snprintf(pbadge, sizeof(pbadge), "...");
            else snprintf(pbadge, sizeof(pbadge), "%d%%", (int)(dl_pct * 100.0f + 0.5f));
            int pbw = np_text_measure(pbadge, 15, true) + 22;
            int pbx = gx + cw - pbw - 18;
            int pby = gy + 200;
            draw_glass_panel(pbx, pby, pbw, 28, 14,
                             np_rgba(12, 128, 255, 238), np_rgba(6, 72, 195, 245),
                             np_rgba(145, 235, 255, 230), false);
            np_text_draw(pbx + 11, pby + 4, pbadge, 15, true, np_rgba(255, 255, 255, 255));
        } else if (g->installed) {
            float gp = 0.78f + 0.22f * sinf(g_app.pulse_t * 2.8f);
            if (is_sel) {
                np_gfx_round_rect_outline(gx - 4, gy - 4, cw + 8, ch + 8, 26, 4,
                                          np_rgba(28, 255, 145, (uint8_t)(72.0f * gp)));
            }
            np_gfx_round_rect_outline(gx - 1, gy - 1, cw + 2, ch + 2, 23, 3,
                                      np_rgba(48, 255, 158, (uint8_t)(235.0f * gp)));
        }

        if (g->coming_soon) {
            char cs_buf[32];
            int64_t rem = game_release_remaining(g);
            const char *cs = cur_lang_v6()->badge_coming_soon;
            if (rem > 0) {
                format_countdown_short(rem, cs_buf, sizeof(cs_buf));
                cs = cs_buf;
            }
            int bw = np_text_measure(cs, 14, true) + 28;
            draw_glass_panel(gx + 22, gy + 22, bw, 28, 14,
                             np_rgba(168, 85, 247, 225), np_rgba(105, 40, 195, 235),
                             np_rgba(235, 200, 255, 190), false);
            np_text_draw(gx + 36, gy + 26, cs, 14, true, np_rgba(255, 255, 255, 255));
        } else if (g->installed && g->update_available && g->patch_url[0]) {
            const char *ub = cur_lang_v6()->badge_update;
            int bw = np_text_measure(ub, 14, true) + 28;
            draw_glass_panel(gx + 22, gy + 22, bw, 28, 14,
                             np_rgba(24, 155, 255, 235), np_rgba(14, 92, 215, 240),
                             np_rgba(185, 235, 255, 210), false);
            np_text_draw(gx + 36, gy + 26, ub, 14, true, np_rgba(255, 255, 255, 255));
        } else if (g->installed) {
            int bw = np_text_measure(L->installed_badge, 15, true) + 28;
            draw_glass_panel(gx + 22, gy + 22, bw, 28, 14,
                             np_rgba(36, 232, 142, 220), np_rgba(16, 155, 95, 225),
                             np_rgba(190, 255, 225, 150), false);
            np_text_draw(gx + 36, gy + 26, L->installed_badge, 15, true, np_rgba(255, 255, 255, 255));
        }
        if (g->favorite) {
            draw_glass_panel(gx + cw - 50, gy + 22, 28, 28, 14,
                             np_rgba(245, 185, 40, 235), np_rgba(195, 125, 15, 240),
                             np_rgba(255, 240, 180, 215), false);
            np_text_draw(gx + cw - 43, gy + 25, "*", 19, true, np_rgba(255, 255, 255, 255));
        }

        np_text_draw_clipped(gx + 18, gy + 248, cw - 36, g->title, 21, true, np_rgba(255, 255, 255, 255));
        char meta[96];
        if (g->coming_soon) {
            snprintf(meta, sizeof(meta), "%s  |  %s", g->category, cur_lang_v6()->lbl_coming_soon);
        } else {
            const char *disp_ver = (g->patch_url[0] && g->patch_version[0]) ? g->patch_version : g->version;
            snprintf(meta, sizeof(meta), "%s  |  %s  |  v%s", g->category, g->size_str, disp_ver);
        }
        np_text_draw_clipped(gx + 18, gy + 284, cw - 36, meta, 17, false, np_rgba(182, 202, 230, 240));
    }
}

/* Draw a crisp scannable QR code on a white rounded card */
static void draw_qr_box(int qx, int qy, const char *const *rows, int n, int cell, int pad) {
    int box = n * cell + pad * 2;
    np_gfx_round_rect(qx, qy, box, box, 12, np_rgba(255, 255, 255, 255));
    for (int r = 0; r < n; r++) {
        for (int c = 0; c < n; c++) {
            if (rows[r][c] == '#') {
                np_gfx_rect(qx + pad + c * cell, qy + pad + r * cell, cell, cell, np_rgba(10, 14, 24, 255));
            }
        }
    }
}

static void render_downloads_page(void) {
    const NpStrings *L = cur_lang();
    draw_shadow_text(84, 124, 650, L->dl_title, 36, np_rgba(255, 255, 255, 255));

    /* ==================== LEFT COLUMN (x=84..1220, w=1136): Active Download + Local PKGs ==================== */
    int lx = 84, lw = 1136;
    int y = 186;

    /* Live PS5 BGFT Active Downloads (multi-download tracker) */
    for (int i = 0; i < g_app.bgft_track_count; i++) {
        const NpBgftTrack *t = &g_app.bgft_tracks[i];
        if (!t->active || t->total == 0) continue;
        draw_glass_panel(lx, y, lw, 118, 22,
                         np_rgba(30, 56, 98, 185), np_rgba(12, 22, 44, 215),
                         np_rgba(110, 205, 255, 185), true);
        np_text_draw_clipped(lx + 26, y + 16, lw - 240, t->title, 22, true, np_rgba(255, 255, 255, 255));
        np_text_draw(lx + lw - 190, y + 18, t->tid, 17, false, np_rgba(155, 210, 255, 220));
        double pct = (double)t->downloaded * 100.0 / (double)t->total;
        if (pct > 100.0) pct = 100.0;
        double dl_gb = (double)t->downloaded / (1024.0 * 1024.0 * 1024.0);
        double tot_gb = (double)t->total / (1024.0 * 1024.0 * 1024.0);
        char bstat[160];
        if (t->remain_sec > 0) {
            snprintf(bstat, sizeof(bstat), "PS5 Queue  •  %.0f%%  |  %.2f / %.2f GB  |  %um %02us left",
                     pct, dl_gb, tot_gb, t->remain_sec / 60u, t->remain_sec % 60u);
        } else {
            snprintf(bstat, sizeof(bstat), "PS5 Queue  •  %.0f%%  |  %.2f / %.2f GB", pct, dl_gb, tot_gb);
        }
        np_text_draw_clipped(lx + 26, y + 48, lw - 52, bstat, 17, false, np_rgba(205, 230, 255, 240));
        int bx = lx + 26, by = y + 80, bw = lw - 52, bh = 16;
        np_gfx_round_rect(bx, by, bw, bh, 8, np_rgba(255, 255, 255, 28));
        int fw = (int)((double)bw * (pct / 100.0));
        if (fw > 0) {
            if (fw < 14) fw = 14;
            if (fw > bw) fw = bw;
            np_gfx_round_rect_hgrad(bx, by, fw, bh, 8, np_rgba(45, 185, 255, 255), np_rgba(175, 238, 255, 255));
        }
        y += 132;
    }

    if (g_app.dl.status != NP_DL_IDLE) {
        bool paused = (g_app.dl.status == NP_DL_RUNNING && g_app.dl.pause_requested);
        uint32_t rim = (g_app.dl.status == NP_DL_DONE) ? np_rgba(65, 245, 155, 210)
                     : paused ? np_rgba(255, 205, 85, 220)
                              : np_rgba(115, 210, 255, 210);
        draw_glass_panel(lx, y, lw, 206, 24,
                         np_rgba(38, 60, 102, 175), np_rgba(16, 26, 48, 210),
                         rim, true);
        np_text_draw_clipped(lx + 30, y + 22, lw - 240, g_app.dl.game_title, 25, true, np_rgba(255, 255, 255, 255));
        if (paused) {
            int pbw = np_text_measure(L->dl_paused_badge, 16, true) + 32;
            draw_glass_panel(lx + lw - 28 - pbw, y + 20, pbw, 34, 17,
                             np_rgba(245, 175, 35, 225), np_rgba(185, 115, 15, 230),
                             np_rgba(255, 230, 160, 190), true);
            np_text_draw(lx + lw - 28 - pbw + 16, y + 26, L->dl_paused_badge, 16, true, np_rgba(255, 255, 255, 255));
        }
        np_text_draw_clipped(lx + 30, y + 58, lw - 60,
                             paused ? L->toast_dl_paused : g_app.dl.status_msg,
                             19, false, np_rgba(195, 218, 248, 245));

        int bx = lx + 30, by = y + 96, bw = lw - 60, bh = 22;
        np_gfx_round_rect(bx, by, bw, bh, 11, np_rgba(255, 255, 255, 28));
        np_gfx_round_rect_outline(bx, by, bw, bh, 11, 1, np_rgba(210, 235, 255, 65));
        double pct = 0.0;
        if (g_app.dl.total > 0) {
            pct = (double)g_app.dl.downloaded / (double)g_app.dl.total;
            if (pct > 1.0) pct = 1.0;
        } else if (g_app.dl.status == NP_DL_DONE) {
            pct = 1.0;
        }
        int fw = (int)(bw * pct);
        if (fw > 12) {
            if (g_app.dl.status == NP_DL_DONE) {
                np_gfx_round_rect_hgrad(bx, by, fw, bh, 11, np_rgba(30, 210, 130, 255), np_rgba(115, 255, 195, 255));
            } else if (paused) {
                np_gfx_round_rect_hgrad(bx, by, fw, bh, 11, np_rgba(245, 165, 35, 255), np_rgba(255, 225, 125, 255));
            } else {
                np_gfx_round_rect_hgrad(bx, by, fw, bh, 11, np_rgba(56, 189, 248, 255), np_rgba(235, 248, 255, 255));
            }
        }

        char stats[192];
        double dl_gb = (double)g_app.dl.downloaded / (1024.0 * 1024.0 * 1024.0);
        double tot_gb = (double)g_app.dl.total / (1024.0 * 1024.0 * 1024.0);
        if (g_app.dl.status == NP_DL_RUNNING && !paused && g_app.dl.speed_mbps > 0.05 && g_app.dl.total > g_app.dl.downloaded) {
            double rem_mb = (double)(g_app.dl.total - g_app.dl.downloaded) / (1024.0 * 1024.0);
            int eta_sec = (int)(rem_mb / g_app.dl.speed_mbps);
            if (eta_sec < 0) eta_sec = 0;
            snprintf(stats, sizeof(stats), "%.2f / %.2f GB (%.0f%%) | %.1f MB/s | %02d:%02d",
                     dl_gb, tot_gb, pct * 100.0, g_app.dl.speed_mbps, eta_sec / 60, eta_sec % 60);
        } else {
            snprintf(stats, sizeof(stats), "%.2f / %.2f GB (%.0f%%) | %.1f MB/s",
                     dl_gb, tot_gb, pct * 100.0, paused ? 0.0 : g_app.dl.speed_mbps);
        }
        np_text_draw_clipped(lx + 30, y + 144, lw - 380, stats, 19, true, np_rgba(240, 248, 255, 255));

        /* Crisp DualSense Action Buttons inside Download Card (R2 Pause/Resume + O Cancel) */
        if (g_app.dl.status == NP_DL_RUNNING) {
            const char *p_lbl = paused ? L->dl_btn_resume : L->dl_btn_pause;
            int w_p = np_gfx_measure_ps_btn("R2", p_lbl) + 30;
            int w_c = np_gfx_measure_ps_btn("O", L->dl_btn_cancel) + 30;
            int cx_btn = lx + lw - 28 - w_c;
            int px_btn = cx_btn - 12 - w_p;
            draw_glass_panel(px_btn, y + 136, w_p, 46, 23,
                             np_rgba(255, 255, 255, 30), np_rgba(18, 30, 56, 155),
                             np_rgba(215, 238, 255, 110), true);
            np_gfx_draw_ps_btn(px_btn + 15, y + 141, "R2", p_lbl);

            draw_glass_panel(cx_btn, y + 136, w_c, 46, 23,
                             np_rgba(255, 255, 255, 24), np_rgba(32, 18, 34, 155),
                             np_rgba(255, 180, 190, 105), true);
            np_gfx_draw_ps_btn(cx_btn + 15, y + 141, "O", L->dl_btn_cancel);
        } else if (g_app.dl.status != NP_DL_INSTALLING) {
            int w_d = np_gfx_measure_ps_btn("O", L->dl_btn_dismiss) + 30;
            int dx_btn = lx + lw - 28 - w_d;
            draw_glass_panel(dx_btn, y + 136, w_d, 46, 23,
                             np_rgba(255, 255, 255, 26), np_rgba(16, 26, 48, 150),
                             np_rgba(210, 235, 255, 95), true);
            np_gfx_draw_ps_btn(dx_btn + 15, y + 141, "O", L->dl_btn_dismiss);
        }
        y += 224;
    }

    int lcnt = library_game_count();
    if (g_app.dl_sel >= lcnt) g_app.dl_sel = (lcnt > 0) ? (lcnt - 1) : 0;

    if (lcnt == 0) {
        if (g_app.bgft_track_count == 0) {
            draw_glass_panel(lx, y, lw, 190, 26,
                             np_rgba(30, 44, 72, 145), np_rgba(12, 18, 34, 185),
                             np_rgba(200, 225, 255, 76), true);
            bool is_ar = (strcmp(L->code, "AR") == 0);
            const char *empty_t = is_ar ? "لا توجد ألعاب مثبتة بعد" : "No installed games yet";
            int tw1 = np_text_measure(empty_t, 24, true);
            int tw2 = np_text_measure(L->dl_no_local_sub, 19, false);
            np_text_draw(lx + (lw - tw1) / 2, y + 60, empty_t, 24, true, np_rgba(245, 250, 255, 250));
            np_text_draw(lx + (lw - tw2) / 2, y + 104, L->dl_no_local_sub, 19, false, np_rgba(185, 205, 232, 238));
        }
    } else {
        const NpLangExtra *E = cur_lang_ex();
        const NpLangManage *M = cur_lang_mg();
        int hdr_y = y;
        y += 38;
        int avail_h = 984 - y;
        int max_rows = avail_h / 104;
        if (max_rows < 1) max_rows = 1;
        if (max_rows > 7) max_rows = 7;
        int start = 0;
        if (g_app.dl_sel >= max_rows) start = g_app.dl_sel - (max_rows - 1);
        int end = start + max_rows;
        if (end > lcnt) end = lcnt;
        char hdr[128];
        if (lcnt > max_rows)
            snprintf(hdr, sizeof(hdr), "%s (%d)   •   %d-%d / %d", L->cat_installed, lcnt, start + 1, end, lcnt);
        else
            snprintf(hdr, sizeof(hdr), "%s (%d)", L->cat_installed, lcnt);
        np_text_draw(lx + 4, hdr_y, hdr, 20, true, np_rgba(205, 224, 250, 245));
        for (int i = start; i < end; i++) {
            NpGame *g = library_game_at(i);
            if (!g) break;
            bool sel = (i == g_app.dl_sel);
            if (sel) {
                np_gfx_round_rect_vgrad(lx, y, lw, 92, 20,
                                        np_rgba(255, 255, 255, 248), np_rgba(218, 234, 255, 238));
                np_gfx_round_rect_outline(lx, y, lw, 92, 20, 1, np_rgba(255, 255, 255, 255));
            } else {
                draw_glass_panel(lx, y, lw, 92, 20,
                                 np_rgba(30, 44, 72, 145), np_rgba(12, 18, 34, 185),
                                 np_rgba(200, 225, 255, 65), false);
            }

            /* Game thumbnail icon (68x68 rounded) */
            int ix = lx + 16, iy = y + 12, isz = 68;
            if (g->icon_loaded && g->icon.pixels) {
                np_gfx_draw_img_rounded(&g->icon, ix, iy, isz, isz, 12, 255);
            } else {
                np_gfx_round_rect(ix, iy, isz, isz, 12,
                                  sel ? np_rgba(28, 46, 82, 220) : np_rgba(255, 255, 255, 24));
            }

            uint32_t title_col = sel ? np_rgba(10, 14, 24, 255) : np_rgba(255, 255, 255, 255);
            uint32_t sub_col   = sel ? np_rgba(40, 58, 88, 245) : np_rgba(165, 192, 230, 240);
            int tx = ix + isz + 18;
            int max_tw = sel ? (lw - (tx - lx) - 430) : (lw - (tx - lx) - 180);
            np_text_draw_clipped(tx, y + 18, max_tw, g->title, 22, true, title_col);

            char sub[144];
            const char *ver = g->installed_ver[0] ? g->installed_ver : g->version;
            snprintf(sub, sizeof(sub), "%s   •   %s   •   %s",
                     g->id, ver[0] ? ver : "v1.00", g->size_str[0] ? g->size_str : "PS5");
            np_text_draw_clipped(tx, y + 52, max_tw, sub, 17, false, sub_col);

            if (sel) {
                const char *x_act = (g->update_available && g->patch_url[0]) ? E->btn_update : E->btn_launch;
                int w_tri = np_gfx_measure_ps_btn("TRI", M->btn_manage) + 32;
                int w_x   = np_gfx_measure_ps_btn("X", x_act) + 32;
                int bx_tri = lx + lw - 18 - w_tri;
                int bx_x   = bx_tri - 12 - w_x;
                int py_btn = y + 22;
                int ph_btn = 48;
                /* Blue pill for X Launch / Update */
                np_gfx_round_rect_vgrad(bx_x, py_btn, w_x, ph_btn, 24,
                                        np_rgba(26, 124, 240, 250), np_rgba(14, 76, 185, 252));
                np_gfx_round_rect_outline(bx_x, py_btn, w_x, ph_btn, 24, 1, np_rgba(155, 218, 255, 190));
                np_gfx_draw_ps_btn(bx_x + 16, py_btn + 6, "X", x_act);
                /* Dark crimson pill for TRI Manage / Delete */
                np_gfx_round_rect_vgrad(bx_tri, py_btn, w_tri, ph_btn, 24,
                                        np_rgba(155, 38, 58, 245), np_rgba(95, 20, 34, 250));
                np_gfx_round_rect_outline(bx_tri, py_btn, w_tri, ph_btn, 24, 1, np_rgba(255, 165, 180, 175));
                np_gfx_draw_ps_btn(bx_tri + 16, py_btn + 6, "TRI", M->btn_manage);
            } else if (g->update_available && g->patch_url[0]) {
                char ubadge[32];
                snprintf(ubadge, sizeof(ubadge), "UPDATE v%s",
                         g->patch_version[0] ? g->patch_version : "NEW");
                int ubw = np_text_measure(ubadge, 14, true) + 24;
                draw_glass_panel(lx + lw - 22 - ubw, y + 30, ubw, 32, 16,
                                 np_rgba(35, 165, 255, 220), np_rgba(18, 95, 195, 235),
                                 np_rgba(165, 230, 255, 195), true);
                np_text_draw(lx + lw - 22 - ubw + 12, y + 37, ubadge, 14, true, np_rgba(255, 255, 255, 255));
            }
            y += 104;
        }
    }

    /* ==================== RIGHT COLUMN (x=1252..1836, w=584): Live STORAGE + Attractive Support QR ==================== */
    int rx = 1252, rw = 584, ry = 186;

    /* 1. Live Storage Card (Internal storage usage bar) */
    draw_glass_panel(rx, ry, rw, 178, 26,
                     np_rgba(34, 52, 86, 160), np_rgba(14, 22, 40, 200),
                     np_rgba(205, 230, 255, 88), true);
    np_text_draw(rx + 28, ry + 22, L->dl_storage, 18, true, np_rgba(150, 205, 255, 255));

    /* Internal Storage Bar */
    int iy = ry + 60;
    draw_glass_panel(rx + 24, iy, rw - 48, 94, 18,
                     np_rgba(55, 95, 165, 115), np_rgba(22, 38, 72, 165),
                     np_rgba(165, 215, 255, 95), false);
    np_text_draw(rx + 42, iy + 14, L->dl_internal_lbl, 19, true, np_rgba(255, 255, 255, 255));
    char free_s[64], used_s[96];
    snprintf(free_s, sizeof(free_s), "%.1f GB %s", g_int_free_gb, L->dl_free);
    int fw_i = np_text_measure(free_s, 18, true);
    np_text_draw(rx + rw - 42 - fw_i, iy + 15, free_s, 18, true, np_rgba(120, 235, 255, 255));

    int bar_x = rx + 42, bar_w = rw - 84, bar_y = iy + 46;
    np_gfx_round_rect(bar_x, bar_y, bar_w, 10, 5, np_rgba(255, 255, 255, 34));
    double iratio = (g_int_total_gb > 0.1) ? (g_int_used_gb / g_int_total_gb) : 0.0;
    if (iratio > 1.0) iratio = 1.0;
    int ifill = (int)(bar_w * iratio);
    if (ifill > 8) {
        np_gfx_round_rect_hgrad(bar_x, bar_y, ifill, 10, 5, np_rgba(56, 189, 248, 255), np_rgba(220, 245, 255, 255));
    }
    snprintf(used_s, sizeof(used_s), "%.1f GB / %.1f GB %s", g_int_used_gb, g_int_total_gb, L->dl_used_of);
    np_text_draw(rx + 42, iy + 64, used_s, 16, false, np_rgba(195, 215, 242, 238));

    /* 2. Distinctive, Attractive "Buy me a coffee" (Ko-fi) Support Card */
    int sy = ry + 196;
    draw_glass_panel(rx, sy, rw, 228, 26,
                     np_rgba(78, 56, 118, 175), np_rgba(22, 24, 54, 215),
                     np_rgba(255, 192, 130, 145), true);

    /* Subtle warm amber/coral accent top badge */
    draw_glass_panel(rx + 26, sy + 18, 145, 30, 15,
                     np_rgba(255, 108, 92, 225), np_rgba(218, 62, 74, 230),
                     np_rgba(255, 205, 185, 175), true);
    int b1w = np_text_measure("KO-FI", 14, true);
    np_text_draw(rx + 26 + (145 - b1w) / 2, sy + 24, "KO-FI", 14, true, np_rgba(255, 255, 255, 255));

    /* Crisp scannable Ko-fi QR Code on left (25*5 + 20 = 145x145) */
    draw_qr_box(rx + 26, sy + 60, NP_QR_KOFI, NP_QR_KOFI_N, 5, 10);

    /* Right side text: "Buy me a coffee" + ko-fi.com/youss17x + scan hint */
    int tx = rx + 194;
    np_text_draw(tx, sy + 56, "Buy me a coffee", 25, true, np_rgba(255, 255, 255, 255));
    np_text_draw_clipped(tx, sy + 92, rw - 220, L->set_support_title, 17, false, np_rgba(255, 215, 175, 245));
    draw_glass_panel(tx, sy + 126, rw - 220, 42, 14,
                     np_rgba(12, 18, 36, 190), np_rgba(8, 12, 26, 220),
                     np_rgba(255, 195, 140, 115), false);
    np_text_draw(tx + 16, sy + 137, "ko-fi.com/youss17x", 18, true, np_rgba(255, 222, 168, 255));
    np_text_draw(tx, sy + 178, L->set_support_scan, 15, false, np_rgba(210, 224, 248, 230));

    /* 3. Official Telegram Channel Card (https://t.me/NextPortPS5) */
    int ty = sy + 244;
    draw_glass_panel(rx, ty, rw, 228, 26,
                     np_rgba(24, 98, 168, 175), np_rgba(14, 28, 58, 215),
                     np_rgba(115, 205, 255, 150), true);

    draw_glass_panel(rx + 26, ty + 18, 145, 30, 15,
                     np_rgba(42, 171, 238, 230), np_rgba(28, 138, 212, 235),
                     np_rgba(175, 230, 255, 185), true);
    int b2w = np_text_measure("TELEGRAM", 14, true);
    np_text_draw(rx + 26 + (145 - b2w) / 2, ty + 24, "TELEGRAM", 14, true, np_rgba(255, 255, 255, 255));

    /* Crisp scannable Telegram QR Code (25*5 + 20 = 145x145) */
    draw_qr_box(rx + 26, ty + 60, NP_QR_TELEGRAM, NP_QR_TELEGRAM_N, 5, 10);

    np_text_draw(tx, ty + 56, "NextPort Support", 25, true, np_rgba(255, 255, 255, 255));
    np_text_draw_clipped(tx, ty + 92, rw - 220, "Report Bugs, Issues & Feedback", 17, false, np_rgba(175, 228, 255, 245));
    draw_glass_panel(tx, ty + 126, rw - 220, 42, 14,
                     np_rgba(12, 18, 36, 190), np_rgba(8, 12, 26, 220),
                     np_rgba(115, 205, 255, 120), false);
    np_text_draw(tx + 16, ty + 137, "t.me/NextPortPS5", 18, true, np_rgba(145, 224, 255, 255));
    np_text_draw(tx, ty + 178, L->set_support_scan, 15, false, np_rgba(210, 224, 248, 230));
}

static void render_settings_page(void) {
    const NpStrings *L = cur_lang();
    draw_shadow_text(84, 124, 500, L->set_title, 36, np_rgba(255, 255, 255, 255));

    bool is_ar = (strcmp(L->code, "AR") == 0);
    const char *ds_title = is_ar ? "اهتزاز وسماعة DualSense" : "DualSense Haptics";
    const char *ds_desc  = is_ar ? "تشغيل أو إيقاف اهتزاز الإيقاع والموسيقى في يد DualSense بشكل مستقل عن موسيقى التلفاز."
                                 : "Enable or disable beat-synced DualSense vibration and speaker music independently from TV music.";
    const char *cl_title = is_ar ? "تنظيف بقايا الألعاب المحذوفة" : "Clean Leftover Game Data";
    const char *cl_val   = is_ar ? "اضغط X لتنظيف /data" : "Press X to clean orphaned /data";
    const char *cl_desc  = is_ar ? "يمسح تلقائياً بقايا /data للألعاب التي حذفتها من واجهة PS5 (لا يلمس أي لعبة مثبتة حالياً). استخدمه قبل إعادة تثبيت أي لعبة لا تعمل."
                                 : "Safely removes leftover /data folders from games deleted via the PS5 Home Screen (never touches installed games). Use before reinstalling a game that won't launch.";
    const char *sup_title = is_ar ? "لوحة الداعمين (VIP)" : "Supporters (Hall of Fame)";
    const char *sup_val   = is_ar ? "ko-fi.com/youss17x  •  وصول مبكر" : "ko-fi.com/youss17x  •  Early Access";

    const char *s_titles[7] = {
        L->set_language,
        L->set_pkg_downloads,
        L->set_music,
        ds_title,
        cl_title,
        sup_title,
        L->set_support
    };
    char lang_val[64];
    if (g_app.language == 0) {
        snprintf(lang_val, sizeof(lang_val), "%s (%s)", L->set_console_lang, L->code);
    } else {
        snprintf(lang_val, sizeof(lang_val), "%s", L->name);
    }
    const char *s_vals[7];
    s_vals[0] = lang_val;
    s_vals[1] = (g_app.pkg_dl_mode == 0) ? L->val_ask
#if NP_ENABLE_DISK_DOWNLOAD
              : (g_app.pkg_dl_mode == 1) ? L->val_direct_queue : L->val_save_disk;
#else
              : L->val_direct_queue;
#endif
    s_vals[2] = (g_app.bgm_volume > 0) ? L->val_on : L->val_off;
    s_vals[3] = g_app.dualsense_haptics ? L->val_on : L->val_off;
    s_vals[4] = cl_val;
    s_vals[5] = sup_val;
    s_vals[6] = "@youss17x  |  GitHub";

    /* Frosted Glass Left Sidebar (x=84..660, 7 clean items) */
    int sy = 188;
    for (int i = 0; i < 7; i++) {
        bool sel = (i == g_app.settings_btn);
        if (sel) {
            np_gfx_round_rect_vgrad(84, sy, 576, 76, 18,
                                    np_rgba(255, 255, 255, 248), np_rgba(218, 234, 255, 238));
            np_gfx_round_rect_outline(84, sy, 576, 76, 18, 1, np_rgba(255, 255, 255, 255));
        } else {
            draw_glass_panel(84, sy, 576, 76, 18,
                             np_rgba(30, 44, 72, 145), np_rgba(12, 18, 34, 185),
                             np_rgba(200, 225, 255, 65), false);
        }
        np_text_draw_clipped(112, sy + 13, 520, s_titles[i], 19, true,
                             sel ? np_rgba(10, 14, 24, 255) : np_rgba(255, 255, 255, 255));
        np_text_draw_clipped(112, sy + 42, 520, s_vals[i], 15, false,
                             sel ? np_rgba(25, 90, 195, 255) : np_rgba(170, 194, 228, 240));
        sy += 88;
    }

    /* Grand Frosted Glass Right Detail Panel (x=700..1836) */
    int rx = 700, ry = 188, rw = 1136, rh = 656;
    draw_glass_panel(rx, ry, rw, rh, 28,
                     np_rgba(34, 50, 82, 155), np_rgba(12, 18, 34, 198),
                     np_rgba(205, 230, 255, 88), true);

    int idx = g_app.settings_btn;
    if (idx < 0 || idx >= 7) idx = 0;
    np_text_draw(rx + 44, ry + 34, s_titles[idx], 32, true, np_rgba(255, 255, 255, 255));

    if (idx == 0) {
        /* Language Selector: Console language (Auto) + 15 languages in clean 2-column grid */
        np_text_draw(rx + 44, ry + 80, L->set_lang_desc, 19, false, np_rgba(195, 212, 238, 240));
        for (int o = 0; o < NP_LANG_CHOICE_COUNT; o++) {
            int col = o % 2;
            int row = o / 2;
            int ox = rx + 44 + col * 524;
            int oy = ry + 122 + row * 52;
            bool act = (g_app.language == o);
            if (act) {
                np_gfx_round_rect_vgrad(ox, oy, 504, 44, 14,
                                        np_rgba(255, 255, 255, 248), np_rgba(218, 234, 255, 236));
            } else {
                draw_glass_panel(ox, oy, 504, 44, 14,
                                 np_rgba(255, 255, 255, 22), np_rgba(16, 26, 46, 128),
                                 np_rgba(200, 225, 255, 52), false);
            }
            const char *code = (o == 0) ? "AUTO" : k_lang_table[o - 1].code;
            const char *name = (o == 0) ? L->set_console_lang : k_lang_table[o - 1].name;
            np_gfx_round_rect(ox + 12, oy + 9, 58, 26, 8,
                              act ? np_rgba(25, 130, 255, 255) : np_rgba(255, 255, 255, 34));
            int cw = np_text_measure(code, 13, true);
            np_text_draw(ox + 12 + (58 - cw) / 2, oy + 14, code, 13, true, np_rgba(255, 255, 255, 255));
            np_text_draw_clipped(ox + 84, oy + 11, 404, name, 19, act,
                                 act ? np_rgba(10, 14, 24, 255) : np_rgba(235, 244, 255, 245));
        }
    } else if (idx == 1) {
        np_text_draw(rx + 44, ry + 82, L->set_pkg_desc, 20, false, np_rgba(195, 212, 238, 240));
        const char *opt_lbl[3] = { L->set_pkg_opt0, L->set_pkg_opt1, L->set_pkg_opt2 };
        int opt_cnt = NP_ENABLE_DISK_DOWNLOAD ? 3 : 2;
        for (int o = 0; o < opt_cnt; o++) {
            int oy = ry + 142 + o * 86;
            bool act = NP_ENABLE_DISK_DOWNLOAD
                     ? (g_app.pkg_dl_mode == o)
                     : ((o == 0 && g_app.pkg_dl_mode == 0) || (o == 1 && g_app.pkg_dl_mode != 0));
            if (act) {
                np_gfx_round_rect_vgrad(rx + 44, oy, 780, 68, 18,
                                        np_rgba(255, 255, 255, 248), np_rgba(218, 234, 255, 236));
            } else {
                draw_glass_panel(rx + 44, oy, 780, 68, 18,
                                 np_rgba(255, 255, 255, 24), np_rgba(16, 26, 46, 130),
                                 np_rgba(200, 225, 255, 55), false);
            }
            np_gfx_round_rect(rx + 66, oy + 23, 22, 22, 11,
                              act ? np_rgba(25, 135, 255, 255) : np_rgba(255, 255, 255, 55));
            np_text_draw(rx + 106, oy + 22, opt_lbl[o], 21, true,
                         act ? np_rgba(10, 14, 24, 255) : np_rgba(235, 244, 255, 245));
        }
    } else if (idx == 2) {
        /* Music: On / Off */
        np_text_draw(rx + 44, ry + 82, L->set_music_desc, 20, false, np_rgba(195, 212, 238, 240));
        const char *opt_lbl[2] = { L->val_on, L->val_off };
        for (int o = 0; o < 2; o++) {
            int oy = ry + 146 + o * 88;
            bool act = ((o == 0) == (g_app.bgm_volume > 0));
            if (act) {
                np_gfx_round_rect_vgrad(rx + 44, oy, 640, 70, 18,
                                        np_rgba(255, 255, 255, 248), np_rgba(218, 234, 255, 236));
            } else {
                draw_glass_panel(rx + 44, oy, 640, 70, 18,
                                 np_rgba(255, 255, 255, 24), np_rgba(16, 26, 46, 130),
                                 np_rgba(200, 225, 255, 55), false);
            }
            np_gfx_round_rect(rx + 66, oy + 24, 22, 22, 11,
                              act ? np_rgba(25, 135, 255, 255) : np_rgba(255, 255, 255, 55));
            np_text_draw(rx + 106, oy + 22, opt_lbl[o], 22, true,
                         act ? np_rgba(10, 14, 24, 255) : np_rgba(235, 244, 255, 245));
        }
    } else if (idx == 3) {
        /* DualSense Haptics & Speaker Music: On / Off (independent of TV Music) */
        np_text_draw_wrapped(rx + 44, ry + 82, rw - 88, 2, ds_desc, 20, false, np_rgba(195, 212, 238, 240));
        const char *opt_lbl[2] = { L->val_on, L->val_off };
        for (int o = 0; o < 2; o++) {
            int oy = ry + 162 + o * 88;
            bool act = ((o == 0) == g_app.dualsense_haptics);
            if (act) {
                np_gfx_round_rect_vgrad(rx + 44, oy, 640, 70, 18,
                                        np_rgba(255, 255, 255, 248), np_rgba(218, 234, 255, 236));
            } else {
                draw_glass_panel(rx + 44, oy, 640, 70, 18,
                                 np_rgba(255, 255, 255, 24), np_rgba(16, 26, 46, 130),
                                 np_rgba(200, 225, 255, 55), false);
            }
            np_gfx_round_rect(rx + 66, oy + 24, 22, 22, 11,
                              act ? np_rgba(25, 135, 255, 255) : np_rgba(255, 255, 255, 55));
            np_text_draw(rx + 106, oy + 22, opt_lbl[o], 22, true,
                         act ? np_rgba(10, 14, 24, 255) : np_rgba(235, 244, 255, 245));
        }
    } else if (idx == 4) {
        /* Clean Leftover Game Data (Orphaned /data folders of uninstalled games) */
        np_text_draw_wrapped(rx + 44, ry + 86, rw - 88, 3, cl_desc, 20, false, np_rgba(195, 212, 238, 240));
        const char *btn_lbl = is_ar ? "تنظيف بقايا الألعاب المحذوفة الآن" : "Clean Leftover Data Now";
        int bw = np_gfx_measure_ps_btn("X", btn_lbl) + 64;
        if (bw < 420) bw = 420;
        np_gfx_round_rect_vgrad(rx + 44, ry + 220, bw, 72, 22,
                                np_rgba(26, 124, 240, 250), np_rgba(14, 76, 185, 252));
        np_gfx_round_rect_outline(rx + 44, ry + 220, bw, 72, 22, 1, np_rgba(155, 218, 255, 205));
        np_gfx_draw_ps_btn(rx + 74, ry + 238, "X", btn_lbl);
    } else if (idx == 5) {
        /* Supporters & Hall of Fame (Ko-fi Membership QR + Dynamic Supporter Wall from catalog.json) */
        const NpLangVip *VP = np_lang_vip_get(g_app.language, g_ps5_sys_lang);
        np_text_draw_wrapped(rx + 44, ry + 80, rw - 88, 2, VP->sup_desc, 19, false, np_rgba(210, 226, 248, 240));

        int cy = ry + 148, ch = 368;
        /* Left Card: Ko-fi QR (380px) */
        int lx1 = rx + 44, lw1 = 370;
        draw_glass_panel(lx1, cy, lw1, ch, 24,
                         np_rgba(130, 44, 58, 175), np_rgba(28, 16, 36, 215),
                         np_rgba(255, 195, 145, 155), true);
        draw_qr_box(lx1 + (lw1 - 195) / 2, cy + 18, NP_QR_KOFI, NP_QR_KOFI_N, 7, 10);
        int k1w = np_text_measure(VP->kofi_hdr, 20, true);
        np_text_draw(lx1 + (lw1 - k1w) / 2, cy + 226, VP->kofi_hdr, 20, true, np_rgba(255, 255, 255, 255));
        int ktw = np_text_measure(VP->vip_tier_lbl, 15, true);
        np_text_draw(lx1 + (lw1 - ktw) / 2, cy + 256, VP->vip_tier_lbl, 15, true, np_rgba(255, 220, 145, 255));
        int k2w = np_text_measure("ko-fi.com/youss17x", 16, false);
        np_text_draw(lx1 + (lw1 - k2w) / 2, cy + 282, "ko-fi.com/youss17x", 16, false, np_rgba(195, 220, 248, 235));
        if (g_app.vip_active) {
            char k3buf[96];
            if (g_app.vip_days_left >= 9000)
                snprintf(k3buf, sizeof(k3buf), "★ %s", g_app.vip_tier[0] ? g_app.vip_tier : "Lifetime VIP");
            else
                snprintf(k3buf, sizeof(k3buf), "★ %s • %dd", g_app.vip_tier[0] ? g_app.vip_tier : "VIP", g_app.vip_days_left);
            int k3w = np_text_measure(k3buf, 16, true);
            np_text_draw(lx1 + (lw1 - k3w) / 2, cy + 318, k3buf, 16, true, np_rgba(110, 255, 175, 255));
        } else {
            int vbw = np_gfx_measure_ps_btn("X", VP->vip_enter_btn);
            np_gfx_draw_ps_btn(lx1 + (lw1 - vbw) / 2, cy + 312, "X", VP->vip_enter_btn);
        }

        /* Right Card: Dynamic Hall of Fame Wall (650px) */
        int rx2 = lx1 + lw1 + 28, rw2 = rw - 88 - lw1 - 28;
        draw_glass_panel(rx2, cy, rw2, ch, 24,
                         np_rgba(52, 46, 86, 165), np_rgba(14, 20, 42, 212),
                         np_rgba(255, 218, 128, 145), true);
        const char *ht = is_ar ? "أبطال وداعمو NextPort" : "NextPort Hall of Fame";
        np_text_draw(rx2 + 28, cy + 22, ht, 23, true, np_rgba(255, 224, 130, 255));
        np_gfx_rect(rx2 + 28, cy + 58, rw2 - 56, 1, np_rgba(255, 218, 128, 65));

        if (g_app.supporter_count <= 0) {
            const char *e1 = is_ar ? "كن أول داعم يظهر اسمه هنا!" : "Be the first supporter to appear here!";
            const char *e2 = is_ar ? "امسح رمز Ko-fi وشاركنا اسمك في الرسالة" : "Scan the Ko-fi QR and include your name in the note";
            int e1w = np_text_measure(e1, 22, true);
            int e2w = np_text_measure(e2, 17, false);
            np_text_draw(rx2 + (rw2 - e1w) / 2, cy + 150, e1, 22, true, np_rgba(245, 250, 255, 245));
            np_text_draw(rx2 + (rw2 - e2w) / 2, cy + 190, e2, 17, false, np_rgba(195, 215, 245, 225));
        } else {
            int max_show = g_app.supporter_count < 16 ? g_app.supporter_count : 16;
            int col_w = (rw2 - 72) / 2;
            for (int si = 0; si < max_show; si++) {
                int col = si % 2, row_i = si / 2;
                int sx = rx2 + 28 + col * (col_w + 16);
                int sy2 = cy + 72 + row_i * 35;
                char sline[56];
                snprintf(sline, sizeof(sline), "★  %s", g_app.supporters[si]);
                np_text_draw_clipped(sx, sy2, col_w, sline, 18, true, np_rgba(255, 242, 200, 250));
            }
        }
    } else {
        np_text_draw(rx + 44, ry + 82, L->set_support_desc, 20, false, np_rgba(195, 212, 238, 240));

        const int cw = 496, ch = 372, cgap = 44;
        int cy = ry + 136;

        /* Card 1: X / Twitter (@youss17x) */
        int cx1 = rx + 44;
        draw_glass_panel(cx1, cy, cw, ch, 26,
                         np_rgba(46, 68, 115, 155), np_rgba(16, 24, 46, 202),
                         np_rgba(165, 222, 255, 125), true);
        draw_qr_box(cx1 + (cw - 199) / 2, cy + 28, NP_QR_X, NP_QR_X_N, 7, 12);
        int t1 = np_text_measure(L->set_support_x, 23, true);
        np_text_draw(cx1 + (cw - t1) / 2, cy + 248, L->set_support_x, 23, true, np_rgba(255, 255, 255, 255));
        int u1 = np_text_measure("@youss17x", 22, true);
        np_text_draw(cx1 + (cw - u1) / 2, cy + 286, "@youss17x", 22, true, np_rgba(125, 225, 255, 255));
        int s1 = np_text_measure("x.com/youss17x", 17, false);
        np_text_draw(cx1 + (cw - s1) / 2, cy + 324, "x.com/youss17x", 17, false, np_rgba(195, 220, 248, 230));

        /* Card 2: GitHub (github.com/youss17x) */
        int cx2 = cx1 + cw + cgap;
        draw_glass_panel(cx2, cy, cw, ch, 26,
                         np_rgba(46, 68, 115, 155), np_rgba(16, 24, 46, 202),
                         np_rgba(205, 232, 255, 118), true);
        draw_qr_box(cx2 + (cw - 198) / 2, cy + 28, NP_QR_GITHUB, NP_QR_GITHUB_N, 6, 12);
        int t2 = np_text_measure(L->set_support_github, 23, true);
        np_text_draw(cx2 + (cw - t2) / 2, cy + 248, L->set_support_github, 23, true, np_rgba(255, 255, 255, 255));
        int u2 = np_text_measure("github.com/youss17x", 21, true);
        np_text_draw(cx2 + (cw - u2) / 2, cy + 286, "github.com/youss17x", 21, true, np_rgba(185, 224, 255, 255));
        int s2 = np_text_measure(L->set_support_scan, 17, false);
        np_text_draw(cx2 + (cw - s2) / 2, cy + 324, L->set_support_scan, 17, false, np_rgba(195, 220, 248, 230));
    }

    /* Clean NextPort Store Version-Only Footer inside Right Glass Panel */
    np_gfx_rect(rx + 44, ry + rh - 96, rw - 88, 1, np_rgba(210, 235, 255, 45));
    if (g_app.logo.pixels) {
        np_gfx_draw_img_rounded(&g_app.logo, rx + 44, ry + rh - 80, 56, 56, 14, 255);
    }
    char ver_footer[96];
    snprintf(ver_footer, sizeof(ver_footer), "NEXTPORT STORE  v" NP_APP_VERSION "   •   PS5 FW %s",
             g_app.ps5_fw[0] ? g_app.ps5_fw : "?");
    np_text_draw(rx + 116, ry + rh - 63, ver_footer, 23, true, np_rgba(255, 255, 255, 255));
}

static void draw_footer_glass_btn(int *px, int y, const char *sym, const char *lbl) {
    int cw = np_gfx_measure_ps_btn(sym, lbl);
    int pad_x = 20;
    int pw = cw + pad_x * 2;
    /* PS button icons are 36px tall; pill height 50px at y-7 gives exact 7px top & 7px bottom padding */
    draw_glass_panel(*px, y - 7, pw, 50, 25,
                     np_rgba(255, 255, 255, 26), np_rgba(16, 24, 46, 140),
                     np_rgba(210, 235, 255, 95), true);
    np_gfx_draw_ps_btn(*px + pad_x, y, sym, lbl);
    *px += pw + 14;
}

static void render_ps5_footer(void) {
    const NpStrings *L = cur_lang();
    int x = 84, y = 1012;
    if (g_app.page == NP_PAGE_DOWNLOADS) {
        const NpLangExtra *E = cur_lang_ex();
        const NpLangManage *M = cur_lang_mg();
        NpGame *sel = active_game();
        if (sel) {
            const char *x_lbl = (sel->update_available && sel->patch_url[0]) ? E->btn_update : E->btn_launch;
            draw_footer_glass_btn(&x, y, "X", x_lbl);
            draw_footer_glass_btn(&x, y, "TRI", M->btn_manage);
            draw_footer_glass_btn(&x, y, "SQR", E->btn_info);
        } else {
            draw_footer_glass_btn(&x, y, "SQR", L->dl_btn_refresh);
        }
        draw_footer_glass_btn(&x, y, "L1/R1", L->btn_switch_tab);
    } else if (g_app.page == NP_PAGE_SETTINGS) {
        const NpLangExtra *E = cur_lang_ex();
        draw_footer_glass_btn(&x, y, "X", L->btn_change_apply);
        draw_footer_glass_btn(&x, y, "TRI", E->btn_check_update);
        draw_footer_glass_btn(&x, y, "SQR", E->btn_test_conn);
        draw_footer_glass_btn(&x, y, "L1/R1", L->btn_switch_tab);
    } else {
        const NpLangExtra *E = cur_lang_ex();
        NpGame *sel = active_game();
        const char *x_lbl = L->btn_install;
        if (sel && sel->coming_soon) {
            x_lbl = cur_lang_v6()->lbl_coming_soon;
        } else if (sel && sel->installed) {
            x_lbl = (sel->update_available && sel->patch_url[0]) ? E->btn_update : E->btn_launch;
        }
        draw_footer_glass_btn(&x, y, "X", x_lbl);
        if (sel) draw_footer_glass_btn(&x, y, "SQR", E->btn_info);
        if (g_app.page == NP_PAGE_DISCOVER && sel && sel->mod_count > 0) {
            draw_footer_glass_btn(&x, y, "TRI", cur_lang_v6()->btn_mods);
        }
        if (g_app.page == NP_PAGE_BROWSE) {
            draw_footer_glass_btn(&x, y, "TRI", E->btn_search);
            draw_footer_glass_btn(&x, y, "L2/R2", L->btn_category);
        }
        draw_footer_glass_btn(&x, y, "L1/R1", L->btn_switch_tab);
        draw_footer_glass_btn(&x, y, "OPT", L->btn_settings);
    }

    /* Right-aligned Hold-Circle (O) Exit button — pixel-matched to draw_footer_glass_btn (50px tall at y-7) */
    if (g_app.modal == NP_MODAL_NONE && !g_app.force_update_required && !g_app.update_popup_open) {
        bool is_ar = (strcmp(L->code, "AR") == 0);
        const char *exit_lbl = is_ar ? "إغلاق (مطولاً)" : "Hold to Exit";
        int iw = np_gfx_measure_ps_btn("O", exit_lbl);
        int pad_x = 20;
        int pw = iw + pad_x * 2;
        int ph = 50;
        int ex = NP_SCREEN_W - 84 - pw;
        int ey = y - 7;
        float h = g_exit_hold;

        uint8_t top_r = (uint8_t)(255 - (int)(20.0f * h));
        uint8_t top_g = (uint8_t)(255 - (int)(185.0f * h));
        uint8_t top_b = (uint8_t)(255 - (int)(170.0f * h));
        uint8_t top_a = (uint8_t)(26 + (int)(155.0f * h));
        uint8_t bot_r = (uint8_t)(16 + (int)(135.0f * h));
        uint8_t bot_g = (uint8_t)(24 + (int)(4.0f * h));
        uint8_t bot_b = (uint8_t)(46 + (int)(14.0f * h));
        uint8_t rim_r = (uint8_t)(210 + (int)(45.0f * h));
        uint8_t rim_g = (uint8_t)(235 - (int)(120.0f * h));
        uint8_t rim_b = (uint8_t)(255 - (int)(125.0f * h));

        draw_glass_panel(ex, ey, pw, ph, 25,
                         np_rgba(top_r, top_g, top_b, top_a),
                         np_rgba(bot_r, bot_g, bot_b, (uint8_t)(140 + (int)(85.0f * h))),
                         np_rgba(rim_r, rim_g, rim_b, (uint8_t)(95 + (int)(135.0f * h))), true);

        np_gfx_draw_ps_btn(ex + pad_x, y, "O", exit_lbl);

        if (h > 0.01f) {
            /* Sweeping luminous coral-red ring dead-centered on the 36x36 O icon and around the 50px Exit pill */
            np_gfx_round_rect_progress(ex + pad_x - 2, y - 2, 40, 40, 20, 4, h, g_app.pulse_t,
                                       np_rgba(255, 68, 92, 255), np_rgba(255, 195, 205, 255));
            np_gfx_round_rect_progress(ex - 2, ey - 2, pw + 4, ph + 4, 27, 3, h, g_app.pulse_t,
                                       np_rgba(255, 58, 86, 255), np_rgba(255, 175, 190, 255));
        }
    }
}

static void render_detail_modal(const NpGame *g) {
    if (!g) return;
    const NpStrings *L = cur_lang();
    np_gfx_rect(0, 0, NP_SCREEN_W, NP_SCREEN_H, np_rgba(4, 8, 18, 155));

    int mw = 656, mh = 236;
    int mx = (NP_SCREEN_W - mw) / 2;
    int my = (NP_SCREEN_H - mh) / 2;
    draw_glass_panel(mx, my, mw, mh, 32,
                     np_rgba(48, 70, 112, 175), np_rgba(16, 24, 46, 212),
                     np_rgba(225, 242, 255, 145), true);

    int title_w = np_text_measure(g->title, 25, true);
    int max_tw = mw - 80;
    int tx = (title_w < max_tw) ? (mx + (mw - title_w) / 2) : (mx + 40);
    draw_shadow_text(tx, my + 28, max_tw, g->title, 25, np_rgba(255, 255, 255, 255));

    bool is_patch_only = (g->installed && g->update_available && g->patch_url[0]);
    if (g->patch_url[0]) {
        char pinfo[96];
        if (is_patch_only) {
            snprintf(pinfo, sizeof(pinfo), "Update v%s%s%s",
                     g->patch_version[0] ? g->patch_version : "1.01",
                     g->patch_size[0] ? "  •  " : "",
                     g->patch_size);
        } else {
            snprintf(pinfo, sizeof(pinfo), "Includes Update v%s%s%s",
                     g->patch_version[0] ? g->patch_version : "1.01",
                     g->patch_size[0] ? " (" : "",
                     g->patch_size[0] ? g->patch_size : "");
            if (g->patch_size[0]) strncat(pinfo, ")", sizeof(pinfo) - strlen(pinfo) - 1);
        }
        int piw = np_text_measure(pinfo, 16, false);
        np_text_draw(mx + (mw - piw) / 2, my + 62, pinfo, 16, false, np_rgba(145, 222, 255, 240));
    }

    char primary_lbl[48];
    if (is_patch_only) {
        if (g->patch_version[0]) snprintf(primary_lbl, sizeof(primary_lbl), "Update v%s", g->patch_version);
        else snprintf(primary_lbl, sizeof(primary_lbl), "Update");
    } else {
        strncpy(primary_lbl, L->btn_install, sizeof(primary_lbl) - 1);
        primary_lbl[sizeof(primary_lbl) - 1] = '\0';
    }
#if NP_ENABLE_DISK_DOWNLOAD
    const char *btns[2] = { primary_lbl, L->btn_download };
    const int bw = 268, bh = 66, gap = 28;
    int start_x = mx + (mw - (bw * 2 + gap)) / 2;
    int by = my + 92;
    for (int i = 0; i < 2; i++) {
        int bx = start_x + i * (bw + gap);
        bool sel = (i == g_app.detail_btn);
        if (sel) {
            draw_crystal_active(bx, by, bw, bh, 33);
            int tw = np_text_measure(btns[i], 23, true);
            np_text_draw(bx + (bw - tw) / 2, by + 19, btns[i], 23, true, np_rgba(255, 255, 255, 255));
        } else {
            draw_glass_panel(bx, by, bw, bh, 33,
                             np_rgba(255, 255, 255, 26), np_rgba(18, 28, 52, 145),
                             np_rgba(215, 235, 255, 92), true);
            int tw = np_text_measure(btns[i], 23, true);
            np_text_draw(bx + (bw - tw) / 2, by + 19, btns[i], 23, true, np_rgba(235, 245, 255, 240));
        }
    }
#else
    const int bw = 310, bh = 66;
    int bx = mx + (mw - bw) / 2;
    int by = my + 92;
    draw_crystal_active(bx, by, bw, bh, 33);
    int tw = np_text_measure(primary_lbl, 23, true);
    np_text_draw(bx + (bw - tw) / 2, by + 19, primary_lbl, 23, true, np_rgba(255, 255, 255, 255));
#endif

    int back_w = np_gfx_measure_ps_btn("O", L->btn_back);
    np_gfx_draw_ps_btn(mx + (mw - back_w) / 2, my + mh - 50, "O", L->btn_back);
}

static void render_download_modal(void) {
    const NpStrings *L = cur_lang();
    np_gfx_rect(0, 0, NP_SCREEN_W, NP_SCREEN_H, np_rgba(4, 8, 18, 185));
    int mw = 1000, mh = 400;
    int mx = (NP_SCREEN_W - mw) / 2;
    int my = (NP_SCREEN_H - mh) / 2;
    bool paused = (g_app.dl.status == NP_DL_RUNNING && g_app.dl.pause_requested);
    draw_glass_panel(mx, my, mw, mh, 32,
                     np_rgba(44, 66, 106, 180), np_rgba(14, 22, 42, 218),
                     paused ? np_rgba(255, 205, 85, 210) : np_rgba(220, 240, 255, 135), true);

    draw_shadow_text(mx + 48, my + 44, mw - 96, g_app.dl.game_title, 36, np_rgba(255, 255, 255, 255));
    np_text_draw(mx + 48, my + 100, paused ? L->toast_dl_paused : g_app.dl.status_msg, 23, false, np_rgba(198, 220, 248, 245));

    int bx = mx + 48, by = my + 168, bw = mw - 96, bh = 30;
    np_gfx_round_rect(bx, by, bw, bh, 15, np_rgba(255, 255, 255, 28));
    np_gfx_round_rect_outline(bx, by, bw, bh, 15, 1, np_rgba(210, 235, 255, 75));

    double pct = 0.0;
    if (g_app.dl.total > 0) {
        pct = (double)g_app.dl.downloaded / (double)g_app.dl.total;
        if (pct > 1.0) pct = 1.0;
    } else if (g_app.dl.status == NP_DL_DONE) {
        pct = 1.0;
    }
    int fill_w = (int)(bw * pct);
    if (fill_w > 12) {
        if (g_app.dl.status == NP_DL_DONE) {
            np_gfx_round_rect_hgrad(bx, by, fill_w, bh, 15, np_rgba(30, 215, 135, 255), np_rgba(120, 255, 200, 255));
        } else if (paused) {
            np_gfx_round_rect_hgrad(bx, by, fill_w, bh, 15, np_rgba(245, 165, 35, 255), np_rgba(255, 225, 125, 255));
        } else {
            np_gfx_round_rect_hgrad(bx, by, fill_w, bh, 15, np_rgba(56, 189, 248, 255), np_rgba(235, 248, 255, 255));
        }
    }

    char stats[192];
    double dl_gb = (double)g_app.dl.downloaded / (1024.0 * 1024.0 * 1024.0);
    double tot_gb = (double)g_app.dl.total / (1024.0 * 1024.0 * 1024.0);
    if (g_app.dl.status == NP_DL_RUNNING && !paused && g_app.dl.speed_mbps > 0.05 && g_app.dl.total > g_app.dl.downloaded) {
        double rem_mb = (double)(g_app.dl.total - g_app.dl.downloaded) / (1024.0 * 1024.0);
        int eta_sec = (int)(rem_mb / g_app.dl.speed_mbps);
        if (eta_sec < 0) eta_sec = 0;
        snprintf(stats, sizeof(stats), "%.2f GB / %.2f GB (%.1f%%)  |  %.1f MB/s  |  ETA %02d:%02d",
                 dl_gb, tot_gb, pct * 100.0, g_app.dl.speed_mbps, eta_sec / 60, eta_sec % 60);
    } else {
        snprintf(stats, sizeof(stats), "%.2f GB / %.2f GB (%.1f%%)  |  %.1f MB/s",
                 dl_gb, tot_gb, pct * 100.0, paused ? 0.0 : g_app.dl.speed_mbps);
    }
    np_text_draw(bx, by + 56, stats, 23, true, np_rgba(240, 248, 255, 255));

    if (g_app.dl.status == NP_DL_RUNNING) {
        const char *pl = paused ? L->dl_btn_resume : L->dl_btn_pause;
        np_gfx_draw_ps_btn(bx, my + mh - 76, "X", pl);
        int pw = np_gfx_measure_ps_btn("X", pl);
        np_gfx_draw_ps_btn(bx + pw + 36, my + mh - 76, "O", L->dl_btn_cancel);
    } else if (g_app.dl.status != NP_DL_INSTALLING) {
        np_gfx_draw_ps_btn(bx, my + mh - 76, "X", L->btn_close);
    }
}

static void render_dl_dest_modal(const NpGame *g) {
    if (!g) return;
    np_gfx_rect(0, 0, NP_SCREEN_W, NP_SCREEN_H, np_rgba(4, 10, 26, 175));
    const int mw = 780, mh = 290;
    const int mx = (NP_SCREEN_W - mw) / 2;
    const int my = (NP_SCREEN_H - mh) / 2;
    draw_glass_panel(mx, my, mw, mh, 32,
                     np_rgba(14, 48, 128, 245), np_rgba(8, 28, 86, 248),
                     np_rgba(120, 195, 255, 190), true);

    const char *title = "Choose Download Location";
    int ttw = np_text_measure(title, 30, true);
    np_text_draw(mx + (mw - ttw) / 2, my + 32, title, 30, true, np_rgba(255, 255, 255, 255));

    char sub[192];
    snprintf(sub, sizeof(sub), "%.48s  (%s)", g->title, g->size_str[0] ? g->size_str : "PKG");
    int stw = np_text_measure(sub, 21, false);
    np_text_draw(mx + (mw - stw) / 2, my + 82, sub, 21, false, np_rgba(195, 220, 255, 235));

    const char *titles[2] = { "Internal SSD", "External USB" };
    char infos[2][64];
    snprintf(infos[0], sizeof(infos[0]), "%.1f GB free (/data/pkg)", g_int_free_gb);
    snprintf(infos[1], sizeof(infos[1]), "%.1f GB free (/mnt/usb0)", g_usb_free_gb);

    const int bw = 320, bh = 92, gap = 36;
    int sx = mx + (mw - (bw * 2 + gap)) / 2;
    int by = my + 142;
    for (int i = 0; i < 2; i++) {
        int bx = sx + i * (bw + gap);
        bool sel = (i == g_dl_dest_btn);
        if (sel) {
            draw_crystal_active(bx, by, bw, bh, 26);
        } else {
            draw_glass_panel(bx, by, bw, bh, 26,
                             np_rgba(24, 66, 152, 185), np_rgba(14, 42, 112, 195),
                             np_rgba(120, 175, 255, 130), false);
        }
        int tw1 = np_text_measure(titles[i], 24, true);
        np_text_draw(bx + (bw - tw1) / 2, by + 18, titles[i], 24, true, np_rgba(255, 255, 255, 255));
        int tw2 = np_text_measure(infos[i], 18, false);
        np_text_draw(bx + (bw - tw2) / 2, by + 54, infos[i], 18, false, np_rgba(210, 232, 255, 235));
    }
}

static void render_del_confirm_modal(void) {
    if (g_app.dl_sel < 0 || g_app.dl_sel >= g_local_pkg_count) return;
    const LocalPkg *lp = &g_local_pkgs[g_app.dl_sel];

    np_gfx_rect(0, 0, NP_SCREEN_W, NP_SCREEN_H, np_rgba(4, 10, 26, 175));
    const int mw = 740, mh = 270;
    const int mx = (NP_SCREEN_W - mw) / 2;
    const int my = (NP_SCREEN_H - mh) / 2;
    draw_glass_panel(mx, my, mw, mh, 32,
                     np_rgba(14, 48, 128, 245), np_rgba(8, 28, 86, 248),
                     np_rgba(120, 195, 255, 190), true);

    const char *title = "Delete Downloaded PKG?";
    int ttw = np_text_measure(title, 30, true);
    np_text_draw(mx + (mw - ttw) / 2, my + 34, title, 30, true, np_rgba(255, 255, 255, 255));

    char sub[220];
    double sz_mb = (double)lp->size_bytes / (1024.0 * 1024.0);
    if (sz_mb >= 1024.0) {
        snprintf(sub, sizeof(sub), "%.48s  (%.2f GB)", lp->name, sz_mb / 1024.0);
    } else {
        snprintf(sub, sizeof(sub), "%.48s  (%.1f MB)", lp->name, sz_mb);
    }
    int stw = np_text_measure(sub, 21, false);
    np_text_draw(mx + (mw - stw) / 2, my + 86, sub, 21, false, np_rgba(195, 220, 255, 235));

    const char *btns[2] = { "No (Cancel)", "Yes (Delete)" };
    const int bw = 250, bh = 64, gap = 36;
    int sx = mx + (mw - (bw * 2 + gap)) / 2;
    int by = my + 152;
    for (int i = 0; i < 2; i++) {
        int bx = sx + i * (bw + gap);
        bool sel = (i == g_del_confirm_btn);
        if (sel) {
            if (i == 1) {
                draw_glass_panel(bx, by, bw, bh, 32,
                                 np_rgba(215, 45, 70, 250), np_rgba(165, 24, 48, 250),
                                 np_rgba(255, 175, 185, 245), true);
            } else {
                draw_crystal_active(bx, by, bw, bh, 32);
            }
            int ltw = np_text_measure(btns[i], 23, true);
            np_text_draw(bx + (bw - ltw) / 2, by + 18, btns[i], 23, true, np_rgba(255, 255, 255, 255));
        } else {
            draw_glass_panel(bx, by, bw, bh, 32,
                             np_rgba(24, 66, 152, 185), np_rgba(14, 42, 112, 195),
                             np_rgba(120, 175, 255, 130), false);
            int ltw = np_text_measure(btns[i], 22, false);
            np_text_draw(bx + (bw - ltw) / 2, by + 19, btns[i], 22, false, np_rgba(215, 230, 255, 230));
        }
    }
}

static void render_toast(void) {
    if (g_app.toast_frames <= 0) return;
    g_app.toast_frames--;
    int tw = np_text_measure(g_app.toast_msg, 22, true) + 68;
    int tx = (NP_SCREEN_W - tw) / 2;
    int ty = 104;
    if (g_app.toast_is_error) {
        draw_glass_panel(tx, ty, tw, 50, 25,
                         np_rgba(225, 50, 75, 210), np_rgba(145, 22, 42, 225),
                         np_rgba(255, 175, 185, 150), false);
    } else {
        draw_glass_panel(tx, ty, tw, 50, 25,
                         np_rgba(32, 205, 138, 205), np_rgba(16, 130, 88, 220),
                         np_rgba(180, 255, 225, 150), false);
    }
    np_text_draw(tx + 34, ty + 13, g_app.toast_msg, 22, true, np_rgba(255, 255, 255, 255));
}

static int g_hero_slot_cap = 3;

static void hero_init_pool_once(void) {
    if (g_hero_pool_init) return;
    g_hero_pool_init = true;
    const size_t slot_px = (size_t)NP_SCREEN_W * (size_t)NP_HERO_H;
    const size_t total_bytes = (size_t)NP_HERO_SLOTS * slot_px * sizeof(uint32_t);
    g_hero_onion_pool = (uint32_t *)np_gfx_alloc_onion(total_bytes);
    if (g_hero_onion_pool) {
        for (int s = 0; s < NP_HERO_SLOTS; s++) {
            g_hero_slots[s] = g_hero_onion_pool + (size_t)s * slot_px;
        }
        g_hero_slot_cap = NP_HERO_SLOTS;
    } else {
        for (int s = 0; s < 3; s++) {
            g_hero_slots[s] = g_hero_fallback_slots[s];
        }
        g_hero_slot_cap = 3;
    }
}

static int hero_pick_slot(void) {
    hero_init_pool_once();
    for (int s = 0; s < g_hero_slot_cap; s++) {
        if (!g_hero_slot_id[s][0] && s != g_hero_active_slot && s != g_hero_prev_slot) {
            return s;
        }
    }
    int best = -1;
    uint32_t oldest = 0xFFFFFFFFu;
    for (int s = 0; s < g_hero_slot_cap; s++) {
        if (s == g_hero_active_slot || s == g_hero_prev_slot) continue;
        if (best < 0 || g_hero_slot_tick[s] < oldest) {
            oldest = g_hero_slot_tick[s];
            best = s;
        }
    }
    return (best >= 0) ? best : 0;
}

static bool hero_ensure_slot_mem(int s) {
    hero_init_pool_once();
    return (s >= 0 && s < g_hero_slot_cap && g_hero_slots[s] != NULL);
}

static void *art_loader_thread(void *arg) {
    (void)arg;
    char fail_id[32] = "";
    int fail_cooldown = 0;
    for (;;) {
        bool did_work = false;
        NpGame *sel = active_game();
        if (sel && sel->id[0] && strcmp(sel->id, g_hero_loaded_id) != 0) {
            bool skip_fail = (fail_cooldown > 0 && strcmp(sel->id, fail_id) == 0);
            if (!skip_fail) {
                char target_id[32];
                strncpy(target_id, sel->id, sizeof(target_id) - 1);
                target_id[sizeof(target_id) - 1] = '\0';

                /* Instant 0ms reuse if this game's hero is already cached in one of the 16 RAM slots! */
                int cached_slot = -1;
                for (int s = 0; s < NP_HERO_SLOTS; s++) {
                    if (g_hero_slots[s] && g_hero_slot_id[s][0] && strcmp(g_hero_slot_id[s], target_id) == 0) {
                        cached_slot = s;
                        break;
                    }
                }
                if (cached_slot >= 0) {
                    g_hero_slot_tick[cached_slot] = ++g_hero_lru_clock;
                    if (cached_slot != g_hero_active_slot) {
                        g_hero_prev_slot = g_hero_active_slot;
                        g_hero_active_slot = cached_slot;
                        __sync_synchronize();
                        g_hero_seq++;
                    }
                    strncpy(g_hero_loaded_id, target_id, sizeof(g_hero_loaded_id) - 1);
                    g_hero_loaded_id[sizeof(g_hero_loaded_id) - 1] = '\0';
                    did_work = true;
                } else {
                    int next_slot = hero_pick_slot();
                    if (hero_ensure_slot_mem(next_slot) &&
                        np_load_hero_bg_into(sel, g_hero_slots[next_slot], NP_SCREEN_W, NP_HERO_H)) {
                        /* Pre-bake Discover vignettes once on background thread -> 0ms render cost! */
                        np_gfx_bake_hero_vignette(g_hero_slots[next_slot], NP_HERO_H);
                        strncpy(g_hero_slot_id[next_slot], target_id, sizeof(g_hero_slot_id[next_slot]) - 1);
                        g_hero_slot_id[next_slot][sizeof(g_hero_slot_id[next_slot]) - 1] = '\0';
                        g_hero_slot_tick[next_slot] = ++g_hero_lru_clock;
                        __sync_synchronize();
                        NpGame *cur = active_game();
                        if (cur && strcmp(cur->id, target_id) == 0) {
                            g_hero_prev_slot = g_hero_active_slot;
                            g_hero_active_slot = next_slot;
                            __sync_synchronize();
                            g_hero_seq++;
                            strncpy(g_hero_loaded_id, target_id, sizeof(g_hero_loaded_id) - 1);
                            g_hero_loaded_id[sizeof(g_hero_loaded_id) - 1] = '\0';
                        }
                        fail_id[0] = '\0';
                        fail_cooldown = 0;
                    } else {
                        strncpy(fail_id, target_id, sizeof(fail_id) - 1);
                        fail_id[sizeof(fail_id) - 1] = '\0';
                        fail_cooldown = 60;
                    }
                    did_work = true;
                }
            }
        }
        if (fail_cooldown > 0) fail_cooldown--;
        if (!did_work) {
            for (int i = 0; i < g_app.game_count; i++) {
                if (!g_app.games[i].icon_loaded) {
                    np_load_game_icon(&g_app.games[i]);
                    did_work = true;
                    break;
                }
            }
        }
        if (!did_work) {
            for (int i = 0; i < g_app.game_count; i++) {
                if (!g_app.games[i].bg_loaded) {
                    np_load_game_bg(&g_app.games[i]);
                    did_work = true;
                    break;
                }
            }
        }
        /* Pre-warm ALL remaining catalog hero backgrounds into RAM slots so scrolling is 0ms stutter-free! */
        if (!did_work && g_app.game_count > 0) {
            static bool prewarm_tried[NP_HERO_SLOTS];
            int limit = g_app.game_count < NP_HERO_SLOTS ? g_app.game_count : NP_HERO_SLOTS;
            for (int i = 0; i < limit; i++) {
                if (prewarm_tried[i]) continue;
                NpGame *gg = &g_app.games[i];
                if (!gg->id[0] || !gg->bg_url[0]) { prewarm_tried[i] = true; continue; }
                bool cached = false;
                for (int s = 0; s < NP_HERO_SLOTS; s++) {
                    if (g_hero_slots[s] && g_hero_slot_id[s][0] && strcmp(g_hero_slot_id[s], gg->id) == 0) {
                        cached = true;
                        break;
                    }
                }
                if (cached) { prewarm_tried[i] = true; continue; }
                prewarm_tried[i] = true;
                int slot = hero_pick_slot();
                if (hero_ensure_slot_mem(slot) &&
                    np_load_hero_bg_into(gg, g_hero_slots[slot], NP_SCREEN_W, NP_HERO_H)) {
                    np_gfx_bake_hero_vignette(g_hero_slots[slot], NP_HERO_H);
                    strncpy(g_hero_slot_id[slot], gg->id, sizeof(g_hero_slot_id[slot]) - 1);
                    g_hero_slot_id[slot][sizeof(g_hero_slot_id[slot]) - 1] = '\0';
                    g_hero_slot_tick[slot] = ++g_hero_lru_clock;
                    __sync_synchronize();
                }
                usleep(12000); /* yield nicely so 60 FPS UI stays silky smooth */
                did_work = true;
                break;
            }
        }
        if (!did_work) usleep(8000);
    }
    return NULL;
}

static void render_info_modal(const NpGame *g) {
    if (!g) return;
    const NpStrings *L = cur_lang();
    const NpLangExtra *E = cur_lang_ex();
    const NpLangManage *M = cur_lang_mg();
    const NpLangV6 *V = cur_lang_v6();

    const char *fav_lbl = g->favorite ? V->btn_fav_rem : V->btn_fav_add;
    int bwf = np_gfx_measure_ps_btn("SQR", fav_lbl) + 44;
    if (bwf < 185) bwf = 185;
    int bw2 = np_gfx_measure_ps_btn("O", L->btn_back) + 44;
    if (bw2 < 165) bw2 = 165;
    (void)M;
    int gap = 22, bh = 60;
    int total_bw = bwf + gap + bw2;

    np_gfx_rect(0, 0, NP_SCREEN_W, NP_SCREEN_H, np_rgba(4, 8, 18, 185));
    int mw = 980, mh = 540;
    if (total_bw + 88 > mw) mw = total_bw + 88;
    if (mw > 1540) mw = 1540;
    int mx = (NP_SCREEN_W - mw) / 2;
    int my = (NP_SCREEN_H - mh) / 2;
    draw_glass_panel(mx, my, mw, mh, 32,
                     np_rgba(42, 68, 118, 205), np_rgba(14, 22, 44, 236),
                     np_rgba(160, 218, 255, 195), true);

    draw_shadow_text(mx + 44, my + 34, mw - 88, g->title, 32, np_rgba(255, 255, 255, 255));

    const char *latest_v = (g->patch_url[0] && g->patch_version[0]) ? g->patch_version : g->version;
    char meta[192];
    if (g->installed) {
        snprintf(meta, sizeof(meta), "%s  •  %s  •  %s  •  Installed: %s  |  Latest: v%s",
                 g->id, g->category, g->size_str,
                 g->installed_ver[0] ? g->installed_ver : "Yes", latest_v);
    } else {
        snprintf(meta, sizeof(meta), "%s  •  %s  •  %s  •  Latest: v%s",
                 g->id, g->category, g->size_str, latest_v);
    }
    np_text_draw_clipped(mx + 44, my + 82, mw - 88, meta, 18, false, np_rgba(155, 220, 255, 240));

    if (g->features[0]) {
        np_text_draw_clipped(mx + 44, my + 118, mw - 88, g->features, 19, true, np_rgba(230, 242, 255, 245));
    }

    int bx0 = mx + 44, by0 = my + 158, bw0 = mw - 88, bh0 = 266;
    draw_glass_panel(bx0, by0, bw0, bh0, 20,
                     np_rgba(12, 22, 42, 175), np_rgba(8, 14, 28, 208),
                     np_rgba(155, 205, 255, 85), false);

    const char *notes = g->changelog[0] ? g->changelog : g->description;
    np_text_draw(bx0 + 24, by0 + 18, g->changelog[0] ? E->lbl_changelog : E->lbl_about_port,
                 19, true, np_rgba(130, 215, 255, 255));

    if (notes && notes[0]) {
        const char *p = notes;
        int line = 0;
        if (strchr(notes, '|') || strchr(notes, '\n')) {
            while (*p && line < 6) {
                while (*p == ' ' || *p == '|' || *p == '\n' || *p == '\r') p++;
                if (!*p) break;
                const char *end = p;
                while (*end && *end != '|' && *end != '\n' && *end != '\r') end++;
                size_t n = (size_t)(end - p);
                while (n > 0 && p[n - 1] == ' ') n--;
                if (n > 0) {
                    char item[200];
                    if (n > sizeof(item) - 6) n = sizeof(item) - 6;
                    snprintf(item, sizeof(item), "• %.*s", (int)n, p);
                    np_text_draw_clipped(bx0 + 24, by0 + 52 + line * 32, bw0 - 48, item,
                                         18, false, np_rgba(225, 238, 255, 240));
                    line++;
                }
                p = end;
            }
        } else {
            /* Word-wrap plain description across up to 5 lines (~78 chars per line) */
            while (*p && line < 5) {
                while (*p == ' ') p++;
                if (!*p) break;
                size_t rem = strlen(p);
                size_t take = (rem <= 78) ? rem : 78;
                if (rem > 78) {
                    size_t sp = take;
                    while (sp > 20 && p[sp] != ' ') sp--;
                    if (p[sp] == ' ') take = sp;
                }
                char seg[128];
                if (take >= sizeof(seg)) take = sizeof(seg) - 1;
                memcpy(seg, p, take);
                seg[take] = '\0';
                np_text_draw_clipped(bx0 + 24, by0 + 54 + line * 34, bw0 - 48, seg,
                                     19, false, np_rgba(225, 238, 255, 240));
                p += take;
                line++;
            }
        }
    }

    int next_bx = mx + (mw - total_bw) / 2;
    int by = my + mh - 84;
    draw_glass_panel(next_bx, by, bwf, bh, 30,
                     g->favorite ? np_rgba(195, 138, 25, 185) : np_rgba(255, 255, 255, 28),
                     g->favorite ? np_rgba(115, 74, 12, 205) : np_rgba(18, 28, 48, 165),
                     g->favorite ? np_rgba(255, 228, 135, 175) : np_rgba(210, 232, 255, 105), true);
    int cwf = np_gfx_measure_ps_btn("SQR", fav_lbl);
    np_gfx_draw_ps_btn(next_bx + (bwf - cwf) / 2, by + 12, "SQR", fav_lbl);
    next_bx += bwf + gap;

    draw_glass_panel(next_bx, by, bw2, bh, 30,
                     np_rgba(255, 255, 255, 26), np_rgba(18, 28, 48, 160),
                     np_rgba(210, 232, 255, 95), false);
    int cw2 = np_gfx_measure_ps_btn("O", L->btn_back);
    np_gfx_draw_ps_btn(next_bx + (bw2 - cw2) / 2, by + 12, "O", L->btn_back);
}

static void render_mods_modal(const NpGame *g) {
    if (!g) return;
    const NpStrings *L = cur_lang();
    const NpLangV6 *V = cur_lang_v6();
    np_gfx_rect(0, 0, NP_SCREEN_W, NP_SCREEN_H, np_rgba(4, 8, 18, 205));

    const char *mcats[8];
    int mcounts[8];
    int nc = mod_collect_cats(g, mcats, mcounts);
    int cur_cat = (nc > 0 && g_app.mod_cat >= 0 && g_app.mod_cat < nc) ? g_app.mod_cat : 0;
    int vis[NP_MAX_MODS];
    int vcnt = mod_visible_list(g, cur_cat, vis);
    int vsel = (g_app.mod_sel >= 0 && g_app.mod_sel < vcnt) ? g_app.mod_sel : 0;

    int mw = (nc >= 2) ? 1060 : 1040;
    int mh = (nc >= 2) ? 692 : 640;
    int mx = (NP_SCREEN_W - mw) / 2;
    int my = (NP_SCREEN_H - mh) / 2;
    draw_glass_panel(mx, my, mw, mh, 32,
                     np_rgba(44, 52, 112, 215), np_rgba(14, 18, 42, 242),
                     np_rgba(185, 175, 255, 195), true);

    int max_vis = 5;
    int start_i = 0;
    if (vsel >= max_vis) start_i = vsel - max_vis + 1;
    int end_i = start_i + max_vis;
    if (end_i > vcnt) end_i = vcnt;

    char hdr[192];
    if (vcnt > max_vis)
        snprintf(hdr, sizeof(hdr), "%s — %s   (%d-%d / %d)", V->btn_mods, g->title, start_i + 1, end_i, vcnt);
    else
        snprintf(hdr, sizeof(hdr), "%s — %s", V->btn_mods, g->title);
    draw_shadow_text(mx + 44, my + 24, mw - 88, hdr, 26, np_rgba(255, 255, 255, 255));

    int list_y0 = my + 82;
    if (nc >= 2) {
        int tx = mx + 44, ty = my + 70;
        for (int c = 0; c < nc; c++) {
            char clbl[48];
            snprintf(clbl, sizeof(clbl), "%s (%d)", mcats[c], mcounts[c]);
            int cw = np_text_measure(clbl, 16, true) + 34;
            if (tx + cw > mx + mw - 44) break;
            bool act = (c == cur_cat);
            if (act) {
                np_gfx_round_rect_vgrad(tx, ty, cw, 38, 19,
                                        np_rgba(255, 255, 255, 248), np_rgba(218, 234, 255, 236));
            } else {
                draw_glass_panel(tx, ty, cw, 38, 19,
                                 np_rgba(255, 255, 255, 24), np_rgba(16, 26, 50, 160),
                                 np_rgba(200, 225, 255, 70), false);
            }
            np_text_draw(tx + 17, ty + 10, clbl, 16, true,
                         act ? np_rgba(10, 14, 26, 255) : np_rgba(225, 238, 255, 240));
            tx += cw + 12;
        }
        list_y0 = my + 124;
    }

    for (int vi = 0; vi < max_vis && (start_i + vi) < vcnt; vi++) {
        int i = vis[start_i + vi];
        const NpMod *m = &g->mods[i];
        int ry = list_y0 + vi * 86;
        bool sel = ((start_i + vi) == vsel);
        if (sel) {
            draw_crystal_active(mx + 44, ry, mw - 88, 76, 18);
        } else {
            draw_glass_panel(mx + 44, ry, mw - 88, 76, 18,
                             np_rgba(18, 26, 54, 180), np_rgba(10, 15, 34, 210),
                             np_rgba(185, 210, 255, 76), false);
        }
        np_text_draw_clipped(mx + 66, ry + 12, mw - 380, m->name, 20, true, np_rgba(255, 255, 255, 255));
        char sub[256];
        snprintf(sub, sizeof(sub), "%s  •  v%s  •  %s  —  %s",
                 m->type, m->version[0] ? m->version : "1.0",
                 m->size_str[0] ? m->size_str : "Mod", m->description);
        np_text_draw_clipped(mx + 66, ry + 43, mw - 160, sub, 15, false,
                             sel ? np_rgba(235, 246, 255, 245) : np_rgba(182, 206, 238, 222));

        /* Right badges: format (PKG/ZIP) + INSTALLED if installed */
        int rx = mx + mw - 62;
        if (m->installed) {
            int iw = np_text_measure(L->installed_badge, 13, true) + 22;
            rx -= iw;
            draw_glass_panel(rx, ry + 12, iw, 26, 13,
                             np_rgba(36, 232, 142, 225), np_rgba(16, 155, 95, 230),
                             np_rgba(190, 255, 225, 160), false);
            np_text_draw(rx + 11, ry + 17, L->installed_badge, 13, true, np_rgba(255, 255, 255, 255));
            rx -= 10;
        }
        const char *flbl = (strcasecmp(m->format, "pkg") == 0) ? "PKG" :
                           (strcasecmp(m->format, "npak") == 0) ? "PACK" : "ZIP";
        int fw = np_text_measure(flbl, 13, true) + 20;
        rx -= fw;
        draw_glass_panel(rx, ry + 12, fw, 26, 13,
                         np_rgba(128, 72, 220, 210), np_rgba(72, 34, 155, 220),
                         np_rgba(218, 195, 255, 165), false);
        np_text_draw(rx + 10, ry + 17, flbl, 13, true, np_rgba(255, 255, 255, 255));
    }

    NpModProgress mp;
    np_get_mod_progress(&mp);
    if (g_app.mod_busy && (mp.phase == 1 || mp.phase == 2 || mp.phase == 3)) {
        char pline[160];
        int bx = mx + 64, bw = mw - 128, by = my + mh - 98, bh = 14;
        np_gfx_round_rect(bx, by, bw, bh, 7, np_rgba(18, 28, 56, 220));
        if (mp.phase == 1 || mp.phase == 3) {
            const char *verb = (mp.phase == 3) ? "Downloading & Extracting" : "Downloading";
            double dl_mb = (double)mp.downloaded / (1024.0 * 1024.0);
            double spd_mb = (double)mp.speed_kbps / 1024.0;
            float frac = 0.0f;
            if (mp.total > 0) {
                double tot_mb = (double)mp.total / (1024.0 * 1024.0);
                frac = (float)((double)mp.downloaded / (double)mp.total);
                if (frac > 1.0f) frac = 1.0f;
                int pct = (int)(frac * 100.0f + 0.5f);
                snprintf(pline, sizeof(pline), "%s: %.0f / %.0f MB (%d%%)  •  %.1f MB/s",
                         verb, dl_mb, tot_mb, pct, spd_mb);
            } else {
                snprintf(pline, sizeof(pline), "%s: %.0f MB  •  %.1f MB/s", verb, dl_mb, spd_mb);
                frac = 0.25f + 0.2f * sinf(g_app.pulse_t * 3.0f);
            }
            int fw2 = (int)(bw * frac);
            if (fw2 < 14 && mp.downloaded > 0) fw2 = 14;
            if (fw2 > 0) {
                np_gfx_round_rect_vgrad(bx, by, fw2, bh, 7,
                                        mp.phase == 3 ? np_rgba(70, 245, 195, 255) : np_rgba(90, 215, 255, 255),
                                        mp.phase == 3 ? np_rgba(20, 175, 235, 255) : np_rgba(25, 130, 255, 255));
            }
        } else {
            if (mp.downloaded > 0) {
                double ext_gb = (double)mp.downloaded / (1024.0 * 1024.0 * 1024.0);
                snprintf(pline, sizeof(pline), "Extracting to PS5 storage: %.2f GB unpacked (%llu files)...",
                         ext_gb, (unsigned long long)mp.total);
            } else {
                snprintf(pline, sizeof(pline), "Extracting add-on to PS5 storage... Please wait");
            }
            int sw2 = bw / 3;
            float p = fmodf(g_app.pulse_t * 0.65f, 1.0f);
            int sx = bx + (int)((bw - sw2) * p);
            np_gfx_round_rect_vgrad(sx, by, sw2, bh, 7,
                                    np_rgba(70, 245, 180, 255), np_rgba(20, 185, 125, 255));
        }
        int sw = np_text_measure(pline, 17, true);
        np_text_draw(mx + (mw - sw) / 2, by - 28, pline, 17, true, np_rgba(165, 232, 255, 255));
    } else if (g_app.mod_status[0]) {
        int sw = np_text_measure(g_app.mod_status, 18, true);
        np_text_draw(mx + (mw - sw) / 2, my + mh - 114, g_app.mod_status, 18, true, np_rgba(145, 225, 255, 255));
    }

    int fx = mx + 52, fy = my + mh - 62;
    int real_sel = (vcnt > 0) ? vis[vsel] : -1;
    bool sel_mod_inst = (real_sel >= 0 && real_sel < g->mod_count && g->mods[real_sel].installed);
    if (!g_app.mod_busy && !sel_mod_inst) {
        np_gfx_draw_ps_btn(fx, fy, "X", V->btn_install_mod);
        fx += np_gfx_measure_ps_btn("X", V->btn_install_mod) + 28;
    }
    if (!g_app.mod_busy && sel_mod_inst) {
        np_gfx_draw_ps_btn(fx, fy, "TRI", V->btn_remove_mod);
        fx += np_gfx_measure_ps_btn("TRI", V->btn_remove_mod) + 28;
    }
    if (!g_app.mod_busy && nc >= 2) {
        np_gfx_draw_ps_btn(fx, fy, "L1R1", L->btn_switch_tab);
        fx += np_gfx_measure_ps_btn("L1R1", L->btn_switch_tab) + 28;
    }
    np_gfx_draw_ps_btn(fx, fy, "O", L->btn_back);
}

static void render_manage_modal(const NpGame *g) {
    if (!g) return;
    const NpStrings *L = cur_lang();
    const NpLangManage *M = cur_lang_mg();
    np_gfx_rect(0, 0, NP_SCREEN_W, NP_SCREEN_H, np_rgba(4, 8, 18, 200));
    int mw = 980, mh = 690;
    int mx = (NP_SCREEN_W - mw) / 2;
    int my = (NP_SCREEN_H - mh) / 2;
    draw_glass_panel(mx, my, mw, mh, 32,
                     np_rgba(42, 64, 110, 212), np_rgba(14, 20, 40, 240),
                     np_rgba(165, 215, 255, 190), true);

    char hdr[192];
    snprintf(hdr, sizeof(hdr), "%s — %s", M->title_manage, g->title);
    draw_shadow_text(mx + 44, my + 24, mw - 88, hdr, 26, np_rgba(255, 255, 255, 255));

    /* Live Health Status line */
    const NpLangV7 *V7 = np_lang_v7_get(g_app.language, g_ps5_sys_lang);
    char health[224];
    const char *latest_v = (g->patch_url[0] && g->patch_version[0]) ? g->patch_version : g->version;
    if (g->update_available && g->patch_url[0]) {
        snprintf(health, sizeof(health), V7->status_upd_avail,
                 g->installed_ver[0] ? g->installed_ver : "Base", latest_v);
    } else {
        snprintf(health, sizeof(health), V7->status_healthy,
                 g->installed_ver[0] ? g->installed_ver : "OK", latest_v);
    }
    np_text_draw_clipped(mx + 44, my + 58, mw - 88, health, 16, true,
                         g->update_available ? np_rgba(120, 215, 255, 245) : np_rgba(110, 245, 175, 245));

    const NpLangV6 *V = cur_lang_v6();
    const char *titles[7] = {
        g->update_available ? V7->opt_verify_update : V7->opt_verify,
        g_app.log_sending ? V->opt_sending_report : V->opt_send_report,
        V->opt_repair,
        V->opt_safe_dxvk,
        M->opt_uninst_only,
        M->opt_uninst_keep,
        M->opt_uninst_full
    };
    const char *subs[7] = {
        g->update_available ? V7->opt_verify_upd_sub : V7->opt_verify_sub,
        V->opt_send_report_sub,
        V->opt_repair_sub,
        V->opt_safe_dxvk_sub,
        M->opt_uninst_only_sub,
        M->opt_uninst_keep_sub,
        M->opt_uninst_full_sub
    };

    for (int i = 0; i < 7; i++) {
        int ry = my + 90 + i * 74;
        bool sel = (i == g_app.manage_sel);
        bool danger = (i == 6);
        if (sel) {
            if (danger) {
                draw_glass_panel(mx + 44, ry, mw - 88, 64, 18,
                                 np_rgba(195, 42, 62, 225), np_rgba(120, 18, 32, 235),
                                 np_rgba(255, 195, 205, 235), true);
            } else {
                draw_crystal_active(mx + 44, ry, mw - 88, 64, 18);
            }
        } else {
            draw_glass_panel(mx + 44, ry, mw - 88, 64, 18,
                             np_rgba(18, 28, 52, 175), np_rgba(10, 16, 34, 205),
                             danger ? np_rgba(255, 120, 135, 95) : np_rgba(185, 215, 255, 72), false);
        }
        np_text_draw_clipped(mx + 66, ry + 10, mw - 132, titles[i], 19, true, np_rgba(255, 255, 255, 255));
        np_text_draw_clipped(mx + 66, ry + 37, mw - 132, subs[i], 15, false,
                             sel ? np_rgba(235, 246, 255, 245) : np_rgba(180, 205, 235, 220));
    }

    int fx = mx + 52, fy = my + mh - 54;
    np_gfx_draw_ps_btn(fx, fy, "X", L->btn_change_apply);
    fx += np_gfx_measure_ps_btn("X", L->btn_change_apply) + 32;
    np_gfx_draw_ps_btn(fx, fy, "O", L->btn_back);
}

static void render_diag_modal(void) {
    const NpStrings *L = cur_lang();
    const NpLangExtra *E = cur_lang_ex();
    const NpLangV6 *V = cur_lang_v6();
    np_gfx_rect(0, 0, NP_SCREEN_W, NP_SCREEN_H, np_rgba(4, 8, 18, 195));
    int mw = 920, mh = 566;
    int mx = (NP_SCREEN_W - mw) / 2;
    int my = (NP_SCREEN_H - mh) / 2;
    draw_glass_panel(mx, my, mw, mh, 32,
                     np_rgba(40, 66, 114, 205), np_rgba(14, 22, 44, 236),
                     np_rgba(140, 210, 255, 195), true);

    int hw = np_text_measure(E->lbl_net_diag, 30, true);
    draw_shadow_text(mx + (mw - hw) / 2, my + 30, mw - 80, E->lbl_net_diag, 30, np_rgba(255, 255, 255, 255));

    const NpNetDiag *d = &g_app.net_diag;
    if (d->running || !d->done) {
        const char *st = "...";
        int sw = np_text_measure(st, 28, true);
        np_text_draw(mx + (mw - sw) / 2, my + 240, st, 28, true, np_rgba(185, 225, 255, 240));
        return;
    }

    const char *labels[5] = {
        E->lbl_primary_srv,
        E->lbl_fallback_mir,
        E->lbl_bg_helper,
        "ELF Loader (port 9021)",
        "etaHEN DPI v2 (port 12800)"
    };
    bool oks[5] = { d->cf_ok, d->mirror_ok, d->helper_ok, d->elfldr_ok, d->dpi_ok };
    char vals[5][96];
    if (d->cf_ok) snprintf(vals[0], sizeof(vals[0]), "OK  •  %d ms", d->cf_ms);
    else if (d->cf_status == 429) snprintf(vals[0], sizeof(vals[0]), "BUSY  •  HTTP 429");
    else if (d->cf_status > 0) snprintf(vals[0], sizeof(vals[0]), "ERROR  •  HTTP %d", d->cf_status);
    else snprintf(vals[0], sizeof(vals[0]), "BLOCKED / OFFLINE");

    if (d->mirror_ok) snprintf(vals[1], sizeof(vals[1]), "OK  •  %d ms", d->mirror_ms);
    else if (d->mirror_status > 0) snprintf(vals[1], sizeof(vals[1]), "ERROR  •  HTTP %d", d->mirror_status);
    else snprintf(vals[1], sizeof(vals[1]), "UNREACHABLE");

    snprintf(vals[2], sizeof(vals[2]), "%s", d->helper_ok ? "READY" : "NOT RUNNING");
    snprintf(vals[3], sizeof(vals[3]), "%s", d->elfldr_ok ? "READY" : "OFF");
    snprintf(vals[4], sizeof(vals[4]), "%s", d->dpi_ok    ? "READY" : "OFF");

    for (int i = 0; i < 5; i++) {
        int ry = my + 94 + i * 66;
        draw_glass_panel(mx + 46, ry, mw - 92, 56, 18,
                         np_rgba(14, 24, 46, 175), np_rgba(10, 16, 32, 205),
                         oks[i] ? np_rgba(65, 235, 145, 140) : np_rgba(255, 105, 115, 155), false);
        np_text_draw(mx + 70, ry + 16, labels[i], 19, true, np_rgba(235, 245, 255, 245));
        int vw = np_text_measure(vals[i], 18, true);
        np_text_draw(mx + mw - 70 - vw, ry + 17, vals[i], 18, true,
                     oks[i] ? np_rgba(80, 248, 165, 255) : np_rgba(255, 130, 135, 255));
    }

    if (g_app.log_status[0]) {
        int sw = np_text_measure(g_app.log_status, 18, true);
        bool ok_s = (strstr(g_app.log_status, "sent") != NULL || strstr(g_app.log_status, "saved") != NULL);
        bool err_s = (strstr(g_app.log_status, "limit") != NULL || strstr(g_app.log_status, "failed") != NULL);
        uint32_t col = ok_s ? np_rgba(75, 245, 165, 255)
                            : (err_s ? np_rgba(255, 140, 140, 255) : np_rgba(145, 220, 255, 255));
        np_text_draw(mx + (mw - sw) / 2, my + 438, g_app.log_status, 18, true, col);
    }

    (void)V;
    int bw1 = np_gfx_measure_ps_btn("X", E->btn_retest) + 48;
    if (bw1 < 195) bw1 = 195;
    int bw2 = np_gfx_measure_ps_btn("O", L->btn_close) + 48;
    if (bw2 < 185) bw2 = 185;
    int gap = 24, bh = 58;
    int bx1 = mx + (mw - (bw1 + gap + bw2)) / 2;
    int bx2 = bx1 + bw1 + gap;
    int by = my + mh - 80;
    draw_crystal_active(bx1, by, bw1, bh, 29);
    int cw1 = np_gfx_measure_ps_btn("X", E->btn_retest);
    np_gfx_draw_ps_btn(bx1 + (bw1 - cw1) / 2, by + 11, "X", E->btn_retest);

    draw_glass_panel(bx2, by, bw2, bh, 29,
                     np_rgba(255, 255, 255, 26), np_rgba(18, 28, 48, 160),
                     np_rgba(210, 232, 255, 95), false);
    int cw2 = np_gfx_measure_ps_btn("O", L->btn_close);
    np_gfx_draw_ps_btn(bx2 + (bw2 - cw2) / 2, by + 11, "O", L->btn_close);
}

static void render_dev_note_modal(void) {
    const NpLangDevNote *DN = np_lang_dev_note_get(g_app.language, g_ps5_sys_lang);
    np_gfx_rect(0, 0, NP_SCREEN_W, NP_SCREEN_H, np_rgba(3, 6, 14, 218));
    int mw = 1280, mh = 720;
    int mx = (NP_SCREEN_W - mw) / 2;
    int my = (NP_SCREEN_H - mh) / 2;

    draw_glass_panel(mx, my, mw, mh, 34,
                     np_rgba(32, 48, 86, 224), np_rgba(10, 15, 30, 246),
                     np_rgba(255, 215, 120, 210), true);

    /* Top Gold Badge */
    int bw = np_text_measure(DN->badge, 24, true);
    int pill_w = bw + 64;
    draw_glass_panel(mx + (mw - pill_w) / 2, my + 24, pill_w, 46, 23,
                     np_rgba(130, 92, 24, 175), np_rgba(46, 32, 12, 215),
                     np_rgba(255, 215, 120, 200), false);
    np_text_draw(mx + (mw - bw) / 2, my + 34, DN->badge, 24, true, np_rgba(255, 232, 158, 255));

    /* Heartfelt Body Paragraphs (Right-aligned RTL lines for AR/FA/UR, Left-aligned for LTR) */
    int tx = mx + 64, tw = mw - 128;
    if (DN->is_rtl && DN->p2b && DN->p3b) {
        const char *rtl_lines[5] = { DN->p1, DN->p2, DN->p2b, DN->p3, DN->p3b };
        const int rtl_y[5]    = { my + 98,  my + 158, my + 194, my + 260, my + 296 };
        const int rtl_sz[5]   = { 22,       21,       21,       21,       21       };
        const bool rtl_b[5]   = { true,     false,    false,    true,     true     };
        const uint32_t rtl_c[5] = {
            np_rgba(242, 248, 255, 255),
            np_rgba(212, 226, 248, 245),
            np_rgba(212, 226, 248, 245),
            np_rgba(155, 240, 200, 255),
            np_rgba(155, 240, 200, 255)
        };
        for (int li = 0; li < 5; li++) {
            int lw2 = np_text_measure(rtl_lines[li], rtl_sz[li], rtl_b[li]);
            int lx  = mx + (mw - lw2) / 2;
            if (lx < tx) lx = tx;
            np_text_draw(lx, rtl_y[li], rtl_lines[li], rtl_sz[li], rtl_b[li], rtl_c[li]);
        }
    } else {
        np_text_draw_wrapped(tx, my + 94,  tw, 2, DN->p1, 22, true,  np_rgba(242, 248, 255, 255));
        np_text_draw_wrapped(tx, my + 168, tw, 3, DN->p2, 21, false, np_rgba(212, 226, 248, 245));
        np_text_draw_wrapped(tx, my + 278, tw, 3, DN->p3, 21, true,  np_rgba(155, 240, 200, 255));
    }

    /* Highlighted Golden Quote Box */
    int qx = mx + 110, qw = mw - 220, qy = my + 392, qh = 104;
    draw_glass_panel(qx, qy, qw, qh, 20,
                     np_rgba(92, 66, 22, 130), np_rgba(24, 18, 12, 190),
                     np_rgba(255, 215, 120, 170), false);
    int q1w = np_text_measure(DN->quote, 24, true);
    int q2w = np_text_measure(DN->thanks, 19, false);
    np_text_draw(mx + (mw - q1w) / 2, qy + 18, DN->quote, 24, true,  np_rgba(255, 228, 140, 255));
    np_text_draw(mx + (mw - q2w) / 2, qy + 58, DN->thanks, 19, false, np_rgba(232, 242, 255, 245));

    /* Official Channels Line */
    const char *links = "Telegram: @NextPortPS5   •   X: @Youss17x";
    int lw = np_text_measure(links, 18, true);
    np_text_draw(mx + (mw - lw) / 2, my + 526, links, 18, true, np_rgba(145, 215, 255, 235));

    /* Bottom PS5 Action Bar */
    int fy = my + mh - 66;
    int w1 = np_gfx_measure_ps_btn("X", DN->btn_continue);
    int w2 = np_gfx_measure_ps_btn("TRI", DN->btn_support);
    int w3 = np_gfx_measure_ps_btn("SQR", DN->btn_hide);
    int total_w = w1 + w2 + w3 + 96;
    int fx = mx + (mw - total_w) / 2;
    np_gfx_draw_ps_btn(fx, fy, "X", DN->btn_continue);
    fx += w1 + 48;
    np_gfx_draw_ps_btn(fx, fy, "TRI", DN->btn_support);
    fx += w2 + 48;
    np_gfx_draw_ps_btn(fx, fy, "SQR", DN->btn_hide);
}

static void render_vip_input_modal(void) {
    static const char *const k_vip_keys[5][10] = {
        { "1","2","3","4","5","6","7","8","9","0" },
        { "Q","W","E","R","T","Y","U","I","O","P" },
        { "A","S","D","F","G","H","J","K","L","-" },
        { "Z","X","C","V","B","N","M","@",".","_" },
        { "@GMAIL","@OUTLK","@ICLD",".COM",".NET","+","CLR","DEL","OK","OK" }
    };
    const NpLangVip *VP = np_lang_vip_get(g_app.language, g_ps5_sys_lang);
    np_gfx_rect(0, 0, NP_SCREEN_W, NP_SCREEN_H, np_rgba(4, 8, 18, 200));
    int mw = 980, mh = 590;
    int mx = (NP_SCREEN_W - mw) / 2;
    int my = (NP_SCREEN_H - mh) / 2;
    draw_glass_panel(mx, my, mw, mh, 32,
                     np_rgba(68, 48, 24, 215), np_rgba(14, 18, 36, 242),
                     np_rgba(255, 215, 120, 200), true);

    int hw = np_text_measure(VP->kb_title, 23, true);
    draw_shadow_text(mx + (mw - hw) / 2, my + 26, mw - 60, VP->kb_title, 23, np_rgba(255, 232, 165, 255));

    int ix = mx + 44, iy = my + 72, iw = mw - 88, ih = 58;
    draw_glass_panel(ix, iy, iw, ih, 18,
                     np_rgba(10, 16, 32, 215), np_rgba(6, 10, 22, 235),
                     np_rgba(255, 215, 120, 185), false);
    char disp[128];
    snprintf(disp, sizeof(disp), "%s_", g_app.vip_key);
    np_text_draw_clipped(ix + 22, iy + 16, iw - 44, disp, 24, true, np_rgba(255, 255, 255, 255));

    int kw = 78, kh = 56, kgx = 10, kgy = 10;
    int total_kw = 10 * kw + 9 * kgx;
    int kx0 = mx + (mw - total_kw) / 2;
    int ky0 = my + 150;
    for (int r = 0; r < 5; r++) {
        for (int c = 0; c < 10; c++) {
            if (r == 4 && c == 9) continue; /* Merged into single wide green OK key */
            int kx = kx0 + c * (kw + kgx);
            int ky = ky0 + r * (kh + kgy);
            int bw2 = (r == 4 && c == 8) ? (kw * 2 + kgx) : kw;
            bool sel = (r == g_kb_row && (c == g_kb_col || (r == 4 && c == 8 && g_kb_col == 9)));
            const char *k = k_vip_keys[r][c];
            if (sel) {
                draw_crystal_active(kx, ky, bw2, kh, 14);
            } else if (strcmp(k, "OK") == 0) {
                draw_glass_panel(kx, ky, bw2, kh, 14,
                                 np_rgba(40, 130, 82, 185), np_rgba(18, 64, 42, 215),
                                 np_rgba(110, 255, 175, 180), false);
            } else {
                draw_glass_panel(kx, ky, bw2, kh, 14,
                                 np_rgba(255, 255, 255, 24), np_rgba(16, 26, 48, 165),
                                 np_rgba(200, 225, 255, 72), false);
            }
            int fsz = (strlen(k) > 3) ? 14 : 20;
            int tw = np_text_measure(k, fsz, true);
            np_text_draw(kx + (bw2 - tw) / 2, ky + (kh - fsz) / 2 - 2, k, fsz, true,
                         sel ? np_rgba(255, 255, 255, 255) : np_rgba(232, 242, 255, 245));
        }
    }

    int fy = my + mh - 54;
    const char *l1 = "DEL";
    int sw1 = np_gfx_measure_ps_btn("SQR", l1);
    int sw2 = np_gfx_measure_ps_btn("L2",  VP->kb_clear);
    int sw3 = np_gfx_measure_ps_btn("R2",  VP->kb_verify);
    int sw4 = np_gfx_measure_ps_btn("O",   VP->kb_cancel);
    int fx = mx + (mw - (sw1 + sw2 + sw3 + sw4 + 96)) / 2;
    np_gfx_draw_ps_btn(fx, fy, "SQR", l1);           fx += sw1 + 32;
    np_gfx_draw_ps_btn(fx, fy, "L2",  VP->kb_clear); fx += sw2 + 32;
    np_gfx_draw_ps_btn(fx, fy, "R2",  VP->kb_verify);fx += sw3 + 32;
    np_gfx_draw_ps_btn(fx, fy, "O",   VP->kb_cancel);
}

static void render_search_modal(void) {
    const NpLangExtra *E = cur_lang_ex();
    np_gfx_rect(0, 0, NP_SCREEN_W, NP_SCREEN_H, np_rgba(4, 8, 18, 195));
    int mw = 960, mh = 510;
    int mx = (NP_SCREEN_W - mw) / 2;
    int my = (NP_SCREEN_H - mh) / 2;
    draw_glass_panel(mx, my, mw, mh, 32,
                     np_rgba(40, 66, 114, 210), np_rgba(14, 22, 44, 238),
                     np_rgba(145, 215, 255, 195), true);

    int hw = np_text_measure(E->lbl_search_title, 26, true);
    draw_shadow_text(mx + (mw - hw) / 2, my + 28, mw - 80, E->lbl_search_title, 26, np_rgba(255, 255, 255, 255));

    /* Live search input box + match count */
    int ix = mx + 44, iy = my + 74, iw = mw - 88, ih = 58;
    draw_glass_panel(ix, iy, iw, ih, 18,
                     np_rgba(10, 18, 36, 200), np_rgba(6, 12, 24, 225),
                     np_rgba(110, 205, 255, 175), false);
    char disp[160];
    snprintf(disp, sizeof(disp), "%s_", g_app.search_query);
    np_text_draw_clipped(ix + 22, iy + 16, iw - 180, disp, 24, true, np_rgba(255, 255, 255, 255));
    char mcnt[48];
    snprintf(mcnt, sizeof(mcnt), "(%d)", g_app.filtered_count);
    int mcw = np_text_measure(mcnt, 20, true);
    np_text_draw(ix + iw - 22 - mcw, iy + 18, mcnt, 20, true, np_rgba(130, 220, 255, 235));

    /* 4x10 Glass QWERTY + Digits Keyboard */
    int kw = 78, kh = 58, kgx = 10, kgy = 10;
    int total_kw = 10 * kw + 9 * kgx;
    int kx0 = mx + (mw - total_kw) / 2;
    int ky0 = my + 154;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 10; c++) {
            int kx = kx0 + c * (kw + kgx);
            int ky = ky0 + r * (kh + kgy);
            bool sel = (r == g_kb_row && c == g_kb_col);
            const char *k = k_kb_keys[r][c];
            if (sel) {
                draw_crystal_active(kx, ky, kw, kh, 14);
            } else {
                draw_glass_panel(kx, ky, kw, kh, 14,
                                 np_rgba(255, 255, 255, 24), np_rgba(16, 26, 48, 165),
                                 np_rgba(200, 225, 255, 72), false);
            }
            int tw = np_text_measure(k, 20, true);
            np_text_draw(kx + (kw - tw) / 2, ky + 17, k, 20, true,
                         sel ? np_rgba(255, 255, 255, 255) : np_rgba(225, 238, 255, 240));
        }
    }

    /* Bottom quick shortcuts with PS5 icons */
    int fx = mx + 48, fy = my + mh - 56;
    np_gfx_draw_ps_btn(fx, fy, "SQR", "DEL");
    fx += np_gfx_measure_ps_btn("SQR", "DEL") + 28;
    np_gfx_draw_ps_btn(fx, fy, "L2", E->btn_clear);
    fx += np_gfx_measure_ps_btn("L2", E->btn_clear) + 28;
    np_gfx_draw_ps_btn(fx, fy, "R2", E->btn_done);
}

static void render_force_update_gate(void) {
    const NpLangExtra *E = cur_lang_ex();
    bool mandatory = g_app.force_update_required;
    np_gfx_rect(0, 0, NP_SCREEN_W, NP_SCREEN_H, np_rgba(4, 8, 18, mandatory ? 222 : 185));
    int mw = 980, mh = 510;
    int mx = (NP_SCREEN_W - mw) / 2;
    int my = (NP_SCREEN_H - mh) / 2;
    draw_glass_panel(mx, my, mw, mh, 32,
                     np_rgba(44, 72, 122, 206), np_rgba(14, 22, 44, 236),
                     g_app.force_update_done ? np_rgba(45, 235, 145, 225) : np_rgba(95, 195, 255, 215), true);

    char hdr[160];
    snprintf(hdr, sizeof(hdr), "%s — NextPort Store v%s",
             mandatory ? E->lbl_update_req : E->lbl_update_avail,
             g_app.force_update_ver[0] ? g_app.force_update_ver : "Latest");
    int hw = np_text_measure(hdr, 31, true);
    draw_shadow_text(mx + (mw - hw) / 2, my + 38, mw - 80, hdr, 31, np_rgba(255, 255, 255, 255));

    const char *sub = g_app.force_update_done
        ? "Update installed! Restarting NextPort Store..."
        : (mandatory
            ? "This version is outdated. Please update to continue using NextPort Store."
            : "A newer version is ready.");
    int sw = np_text_measure(sub, 19, false);
    np_text_draw(mx + (mw - sw) / 2, my + 90, sub, 19, false, np_rgba(205, 225, 250, 240));

    /* What's New changelog glass box (supports '|' or '\n' separated bullet lines) */
    int bx0 = mx + 54, by0 = my + 132, bw0 = mw - 108, bh0 = 200;
    draw_glass_panel(bx0, by0, bw0, bh0, 20,
                     np_rgba(12, 22, 42, 175), np_rgba(8, 14, 28, 205),
                     np_rgba(155, 205, 255, 85), false);
    np_text_draw(bx0 + 24, by0 + 16, E->lbl_whats_new, 19, true, np_rgba(130, 215, 255, 255));

    if (g_app.force_update_notes[0]) {
        const char *p = g_app.force_update_notes;
        int line = 0;
        while (*p && line < 5) {
            while (*p == ' ' || *p == '|' || *p == '\n' || *p == '\r') p++;
            if (!*p) break;
            const char *end = p;
            while (*end && *end != '|' && *end != '\n' && *end != '\r') end++;
            size_t n = (size_t)(end - p);
            while (n > 0 && p[n - 1] == ' ') n--;
            if (n > 0) {
                char item[200];
                if (n > sizeof(item) - 6) n = sizeof(item) - 6;
                snprintf(item, sizeof(item), "• %.*s", (int)n, p);
                np_text_draw_clipped(bx0 + 26, by0 + 48 + line * 28, bw0 - 52, item,
                                     18, false, np_rgba(225, 238, 255, 240));
                line++;
            }
            p = end;
        }
    } else {
        np_text_draw(bx0 + 26, by0 + 52, "• Performance improvements and bug fixes.",
                     18, false, np_rgba(210, 226, 248, 230));
    }

    if (g_app.force_update_msg[0]) {
        int mw2 = np_text_measure(g_app.force_update_msg, 20, true);
        uint32_t col = g_app.force_update_done ? np_rgba(75, 245, 165, 255) : np_rgba(140, 218, 255, 255);
        np_text_draw(mx + (mw - mw2) / 2, my + 354, g_app.force_update_msg, 20, true, col);
    }

    if (!g_app.force_update_done) {
        int by = my + 408;
        const char *lbl = g_app.force_update_busy ? "..." : E->btn_update_now;
        if (mandatory) {
            int bw = 340, bh = 66;
            int bx = mx + (mw - bw) / 2;
            draw_crystal_active(bx, by, bw, bh, 33);
            if (g_app.force_update_busy) {
                int tw = np_text_measure(lbl, 22, true);
                np_text_draw(bx + (bw - tw) / 2, by + 20, lbl, 22, true, np_rgba(255, 255, 255, 255));
            } else {
                int cw = np_gfx_measure_ps_btn("X", lbl);
                np_gfx_draw_ps_btn(bx + (bw - cw) / 2, by + 15, "X", lbl);
            }
        } else {
            int bw1 = 310, bw2 = 240, gap = 28, bh = 66;
            int bx1 = mx + (mw - (bw1 + gap + bw2)) / 2;
            int bx2 = bx1 + bw1 + gap;
            draw_crystal_active(bx1, by, bw1, bh, 33);
            if (g_app.force_update_busy) {
                int tw1 = np_text_measure(lbl, 22, true);
                np_text_draw(bx1 + (bw1 - tw1) / 2, by + 20, lbl, 22, true, np_rgba(255, 255, 255, 255));
            } else {
                int cw1 = np_gfx_measure_ps_btn("X", lbl);
                np_gfx_draw_ps_btn(bx1 + (bw1 - cw1) / 2, by + 15, "X", lbl);
            }

            draw_glass_panel(bx2, by, bw2, bh, 33,
                             np_rgba(255, 255, 255, 26), np_rgba(18, 28, 48, 160),
                             np_rgba(210, 232, 255, 95), false);
            int cw2 = np_gfx_measure_ps_btn("O", E->btn_later);
            np_gfx_draw_ps_btn(bx2 + (bw2 - cw2) / 2, by + 15, "O", E->btn_later);
        }
    }
}

static void *bgft_status_thread(void *arg) {
    (void)arg;
    for (;;) {
        sleep(1);
        (void)np_poll_bgft_status(&g_app);
    }
    return NULL;
}

int main(void) {
    memset(&g_app, 0, sizeof(g_app));
    strcpy(g_app.store_name, "NextPort Store");
    g_app.bgm_volume = 100;
    g_app.dualsense_haptics = true;
    g_app.delete_pkg_after = true;

    if (!np_gfx_init()) return 1;
    (void)np_pad_init();

    (void)np_img_load_file("/app0/assets/bg.jpg", &g_app.default_bg, 960, 540);
    (void)np_img_load_file("/app0/assets/logo.png", &g_app.logo, 128, 128);
    if (!np_img_load_file("/app0/assets/icons/badge_ps5.png", &g_ps5_badge, 0, 0)) {
        (void)np_img_load_mem(k_badge_ps5_png, sizeof(k_badge_ps5_png), &g_ps5_badge, 0, 0);
    }
    /* Pre-decode embedded native 1920x1080 youss17x signature wallpaper (3x 1920x360 strips -> 1:1 pixel sharp!) */
    {
        g_tabs_bg_onion = (uint32_t *)np_gfx_alloc_onion((size_t)NP_SCREEN_W * (size_t)NP_SCREEN_H * sizeof(uint32_t));
        if (g_tabs_bg_onion) {
            const uint8_t *s_ptrs[3] = { k_np_tabs_bg_0_jpg, k_np_tabs_bg_1_jpg, k_np_tabs_bg_2_jpg };
            const size_t   s_lens[3] = { k_np_tabs_bg_0_len, k_np_tabs_bg_1_len, k_np_tabs_bg_2_len };
            bool all_ok = true;
            for (int si = 0; si < 3; si++) {
                NpImage strip;
                memset(&strip, 0, sizeof(strip));
                if (np_img_load_mem(s_ptrs[si], s_lens[si], &strip, NP_SCREEN_W, 360) && strip.pixels &&
                    strip.w == NP_SCREEN_W && strip.h == 360) {
                    memcpy(g_tabs_bg_onion + (size_t)(si * 360) * (size_t)NP_SCREEN_W,
                           strip.pixels,
                           (size_t)NP_SCREEN_W * 360u * sizeof(uint32_t));
                    np_img_free(&strip);
                } else {
                    np_img_free(&strip);
                    all_ok = false;
                    break;
                }
            }
            if (!all_ok) g_tabs_bg_onion = NULL;
        }
    }

    np_gfx_begin_frame();
    render_ps5_base(NULL);
    render_ps5_topbar();
    np_text_draw(84, 340, "Loading NextPort Store...", 38, true, np_rgba(255, 255, 255, 255));
    np_gfx_end_frame();

    (void)sceSystemServiceParamGetInt(1, &g_ps5_sys_lang);
    np_get_ps5_fw(g_app.ps5_fw, sizeof(g_app.ps5_fw));
    (void)np_net_init();
    np_load_config(&g_app);
    (void)np_check_mandatory_update(&g_app);
    if (!g_app.force_update_required) {
        (void)np_fetch_catalog(&g_app);
        if (g_app.vip_key[0] && np_verify_vip_key(&g_app, g_app.vip_key)) {
            g_app.vip_active = true;
            for (int gi = 0; gi < g_app.game_count; gi++) {
                if (g_app.games[gi].coming_soon && g_app.games[gi].pkg_url[0]) {
                    g_app.games[gi].coming_soon = false;
                }
            }
        }
        /* Show developer welcome note on launch unless user opted out with Square */
        if (g_app.modal == NP_MODAL_NONE && !g_app.hide_dev_note) {
            g_app.modal = NP_MODAL_DEV_NOTE;
        }
        np_load_favorites(&g_app);
    }
    rebuild_filter();
    refresh_storage_and_pkgs();
    update_page_lightbar();

    /* Start BGM with gentle 5-second fade-in right as the store interface appears */
    np_audio_set_volume(g_app.bgm_volume);
    np_audio_set_padspk_bgm(g_app.dualsense_haptics);
    (void)np_audio_start("/app0/assets/bgm.pcm");

    pthread_t art_th;
    if (pthread_create(&art_th, NULL, art_loader_thread, NULL) == 0) {
        pthread_detach(art_th);
    }
    pthread_t st_th;
    if (pthread_create(&st_th, NULL, bgft_status_thread, NULL) == 0) {
        pthread_detach(st_th);
    }

    NpPadState pad;
    memset(&pad, 0, sizeof(pad));

    for (;;) {
        g_app.pulse_t += 1.0f / 60.0f;
        np_pad_poll(&pad);
        np_pad_update_rumble();
        {
            float h_bass = 0.0f, h_high = 0.0f;
            np_audio_get_haptics(&h_bass, &h_high);
            np_pad_set_music_haptics(h_bass, h_high, (g_app.bgm_volume > 0 && g_app.dualsense_haptics) ? 8 : 0);
        }
        handle_input(&pad);

        /* Auto-unlock any scheduled Coming Soon game the exact second its countdown reaches 00:00:00! */
        {
            static int64_t s_last_unlock_chk = 0;
            int64_t now_ts = (int64_t)time(NULL);
            if (now_ts != s_last_unlock_chk) {
                s_last_unlock_chk = now_ts;
                for (int i = 0; i < g_app.game_count; i++) {
                    NpGame *gg = &g_app.games[i];
                    if (gg->coming_soon && gg->release_ts > 0 && now_ts >= gg->release_ts && gg->pkg_url[0]) {
                        gg->coming_soon = false;
                        ui_feedback_install();
                        bool is_ar = (strcmp(np_lang_get(g_app.language, g_ps5_sys_lang)->code, "AR") == 0);
                        char umsg[160];
                        if (is_ar) snprintf(umsg, sizeof(umsg), "%s — متاحة للتثبيت الآن!", gg->title);
                        else snprintf(umsg, sizeof(umsg), "%s — Now Available to Install!", gg->title);
                        show_toast(umsg, false);
                        np_ps5_notify("%s", umsg);
                    }
                }
            }
        }

        /* Hold Circle (O) for ~1.1s on main screens to exit cleanly with animated ring feedback */
        bool can_exit_hold = (g_app.modal == NP_MODAL_NONE &&
                              !g_app.force_update_required &&
                              !g_app.update_popup_open &&
                              !(g_app.page == NP_PAGE_BROWSE && g_app.search_query[0]) &&
                              !(g_app.page == NP_PAGE_DOWNLOADS && g_app.dl.status == NP_DL_RUNNING));
        if (can_exit_hold && (pad.buttons & NP_BTN_CIRCLE)) {
            float prev_h = g_exit_hold;
            g_exit_hold += (1.0f / 66.0f); /* ~1.1 seconds at 60 FPS */
            if ((prev_h < 0.05f && g_exit_hold >= 0.05f) ||
                (prev_h < 0.40f && g_exit_hold >= 0.40f) ||
                (prev_h < 0.75f && g_exit_hold >= 0.75f)) {
                np_pad_rumble_tick(16, 8, 2);
            }
            if (g_exit_hold >= 1.0f) {
                g_exit_hold = 1.0f;
                np_audio_play_sfx(NP_SFX_BACK);
                np_pad_set_music_haptics(0.0f, 0.0f, 0);
                np_audio_set_muted(true);
                usleep(120000);
                /* Official PS5 SystemService clean exit (zero CE-108255-1 crash screen!) */
                (void)sceSystemServiceLoadExec("exit", NULL);
                for (;;) usleep(100000);
            }
        } else if (g_exit_hold > 0.0f) {
            g_exit_hold -= 0.08f;
            if (g_exit_hold < 0.0f) g_exit_hold = 0.0f;
        }

        if (g_app.modal == NP_MODAL_DOWNLOADING && g_app.dl.status == NP_DL_RUNNING) {
            uint8_t b = (uint8_t)(160 + 95 * sinf(g_app.pulse_t * 5.0f));
            np_pad_set_lightbar(0, (uint8_t)(b / 2), b);
        }

        NpGame *sel = active_game();

        np_gfx_begin_frame();
        render_ps5_base(g_app.page == NP_PAGE_DISCOVER ? sel : NULL);
        render_ps5_topbar();

        switch (g_app.page) {
            case NP_PAGE_DISCOVER:  render_featured_page(); break;
            case NP_PAGE_BROWSE:    render_browse_page(); break;
            case NP_PAGE_DOWNLOADS: render_downloads_page(); break;
            case NP_PAGE_SETTINGS:  render_settings_page(); break;
            default: break;
        }

        render_ps5_footer();
        if (g_app.force_update_required || g_app.update_popup_open) render_force_update_gate();
        else if (g_app.modal == NP_MODAL_DL_DEST) render_dl_dest_modal(sel);
        else if (g_app.modal == NP_MODAL_DEL_CONFIRM) render_del_confirm_modal();
        else if (g_app.modal == NP_MODAL_SEARCH) render_search_modal();
        else if (g_app.modal == NP_MODAL_VIP_INPUT) render_vip_input_modal();
        else if (g_app.modal == NP_MODAL_DEV_NOTE) render_dev_note_modal();
        else if (g_app.modal == NP_MODAL_MODS) render_mods_modal(sel);
        else if (g_app.modal == NP_MODAL_MANAGE) render_manage_modal(sel);
        else if (g_app.modal == NP_MODAL_INFO) render_info_modal(sel);
        else if (g_app.modal == NP_MODAL_DIAG) render_diag_modal();
        else if (g_app.modal == NP_MODAL_DETAIL) render_detail_modal(sel);
        else if (g_app.modal == NP_MODAL_DOWNLOADING) render_download_modal();
        render_toast();
        np_gfx_end_frame();
    }
    return 0;
}
