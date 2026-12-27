#include "np_types.h"
#include "np_gfx.h"
#include "np_pad.h"
#include "np_net.h"
#include "np_ime.h"
#include "np_audio.h"
#include "np_lang.h"
#include "np_qr_codes.h"

/* Feature flag: set to 1 in a future update to re-enable "Download / Save to Disk" */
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
extern int _fstatfs(int fd, struct statfs *buf);

__attribute__((used, visibility("default"))) size_t sceLibcHeapSize = 128 * 1024 * 1024;
__attribute__((used, visibility("default"))) unsigned int sceLibcHeapExtendedAlloc = 1;

static const char *k_cats[] = {
    "All", "Action", "Adventure", "Racing", "Sports", "Installed"
};
static const int k_cat_count = 6;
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
static float g_tile_scroll_x = 0.0f;

/* Static BSS ping-pong full-HD 1920x740 Hero Backdrop buffers (ZERO heap usage, 60 FPS memcpy!) */
#define NP_HERO_H 740
static uint32_t g_hero_slots[2][NP_SCREEN_W * NP_HERO_H];
static volatile int g_hero_active_slot = -1;
static char g_hero_slot_id[2][32] = { "", "" };
static char g_hero_loaded_id[32] = "";

static LocalPkg g_local_pkgs[NP_MAX_LOCAL_PKGS];
static int g_local_pkg_count = 0;
static double g_local_pkg_total_gb = 0.0;
static bool g_usb_connected = false;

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

static void scan_dir_pkgs(const char *dir_path, const char *drive_lbl) {
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && g_local_pkg_count < NP_MAX_LOCAL_PKGS) {
        if (e->d_name[0] == '.') continue;
        size_t len = strlen(e->d_name);
        if (len < 5 || strcasecmp(e->d_name + len - 4, ".pkg") != 0) continue;
        char full[320];
        snprintf(full, sizeof(full), "%s/%s", dir_path, e->d_name);
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        LocalPkg *lp = &g_local_pkgs[g_local_pkg_count++];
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

static void refresh_storage_and_pkgs(void) {
    struct stat st;
    g_usb_connected = (stat("/mnt/usb0", &st) == 0 && S_ISDIR(st.st_mode));

    g_local_pkg_count = 0;
    g_local_pkg_total_gb = 0.0;
    scan_dir_pkgs(NP_PKG_DIR, "Internal (/data/pkg)");
    if (g_usb_connected) {
        scan_dir_pkgs("/mnt/usb0", "USB Drive 0");
    }
    uint64_t total_bytes = 0;
    for (int i = 0; i < g_local_pkg_count; i++) total_bytes += g_local_pkgs[i].size_bytes;
    g_local_pkg_total_gb = (double)total_bytes / (1024.0 * 1024.0 * 1024.0);

    /* Query live Internal (/data) & USB (/mnt/usb0) free/used disk space via libkernel _fstatfs */
    {
        struct statfs sf;
        int fd = open("/data", O_RDONLY);
        if (fd >= 0) {
            memset(&sf, 0, sizeof(sf));
            if (_fstatfs(fd, &sf) == 0 && sf.f_blocks > 0 && sf.f_bsize > 0) {
                double bsz = (double)sf.f_bsize;
                g_int_total_gb = ((double)sf.f_blocks * bsz) / (1024.0 * 1024.0 * 1024.0);
                g_int_free_gb  = ((double)(sf.f_bavail > 0 ? sf.f_bavail : 0) * bsz) / (1024.0 * 1024.0 * 1024.0);
                g_int_used_gb  = g_int_total_gb - g_int_free_gb;
                if (g_int_used_gb < 0.0) g_int_used_gb = 0.0;
            }
            close(fd);
        }
        g_usb_total_gb = g_usb_free_gb = g_usb_used_gb = 0.0;
        if (g_usb_connected) {
            int ufd = open("/mnt/usb0", O_RDONLY);
            if (ufd >= 0) {
                memset(&sf, 0, sizeof(sf));
                if (_fstatfs(ufd, &sf) == 0 && sf.f_blocks > 0 && sf.f_bsize > 0) {
                    double bsz = (double)sf.f_bsize;
                    g_usb_total_gb = ((double)sf.f_blocks * bsz) / (1024.0 * 1024.0 * 1024.0);
                    g_usb_free_gb  = ((double)(sf.f_bavail > 0 ? sf.f_bavail : 0) * bsz) / (1024.0 * 1024.0 * 1024.0);
                    g_usb_used_gb  = g_usb_total_gb - g_usb_free_gb;
                    if (g_usb_used_gb < 0.0) g_usb_used_gb = 0.0;
                }
                close(ufd);
            }
        }
    }

    if (g_app.dl_sel >= g_local_pkg_count) {
        g_app.dl_sel = g_local_pkg_count > 0 ? g_local_pkg_count - 1 : 0;
    }
    if (g_app.dl_sel < 0) g_app.dl_sel = 0;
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

static void rebuild_filter(void) {
    g_app.filtered_count = 0;
    for (int i = 0; i < g_app.game_count; i++) {
        const NpGame *g = &g_app.games[i];
        bool ok = true;
        if (g_app.page == NP_PAGE_BROWSE) {
            if (g_app.browse_cat == 5) ok = g->installed;
            else if (g_app.browse_cat > 0) ok = (strcasecmp(g->category, k_cats[g_app.browse_cat]) == 0);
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

static NpGame *active_game(void) {
    if (g_app.page == NP_PAGE_DISCOVER) {
        if (g_app.game_count <= 0) return NULL;
        return &g_app.games[g_app.disc_idx];
    }
    if (g_app.filtered_count <= 0) return NULL;
    int idx = g_app.filtered_idx[g_app.grid_sel];
    if (idx < 0 || idx >= g_app.game_count) return NULL;
    return &g_app.games[idx];
}

static void clear_image_cache(void) {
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
    g_hero_loaded_id[0] = '\0';
    g_hero_slot_id[0][0] = '\0';
    g_hero_slot_id[1][0] = '\0';
    show_toast("Image cache cleared", false);
}

static volatile int g_install_busy = 0;

static void *smart_install_thread(void *arg) {
    NpGame *g = (NpGame *)arg;
    char err[256] = {0};
    if (np_dpi_install_pkg(g, err, sizeof(err))) {
        np_pad_set_lightbar(0, 235, 130);
    } else {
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
    if (np_dpi_install_patch(g, err, sizeof(err))) {
        np_pad_set_lightbar(0, 220, 255);
        show_toast("Update queued in PS5 Downloads/Copies!", false);
    } else {
        ui_feedback_error();
        show_toast(err[0] ? err : "Update queue failed", true);
    }
    free(g);
    g_install_busy = 0;
    return NULL;
}

static void trigger_install_worker(NpGame *g, void *(*fn)(void *)) {
    if (!g) return;
    if (g_install_busy) return;
    NpGame *copy = (NpGame *)malloc(sizeof(NpGame));
    if (!copy) return;
    memcpy(copy, g, sizeof(NpGame));
    copy->icon.pixels = NULL;
    copy->bg.pixels = NULL;

    g_install_busy = 1;
    ui_feedback_install();
    g_app.modal = NP_MODAL_NONE;

    pthread_t th;
    if (pthread_create(&th, NULL, fn, copy) == 0) {
        pthread_detach(th);
    } else {
        free(copy);
        g_install_busy = 0;
        ui_feedback_error();
        show_toast("Failed to start install task", true);
    }
}

static void trigger_smart_install(NpGame *g) {
    trigger_install_worker(g, smart_install_thread);
}

static void trigger_patch_install(NpGame *g) {
    trigger_install_worker(g, smart_patch_thread);
}

static void handle_game_activate(NpGame *g) {
    if (!g) return;
    /* Re-check live so an already-installed game (or already-applied update) cannot be re-queued */
    np_refresh_game_install_state(g);
    if (g->installed) {
        if (g->update_available && g->patch_url[0]) {
            if (g_app.pkg_dl_mode == 1) {
                trigger_patch_install(g);
            } else {
                g_app.detail_btn = 0;
                g_app.modal = NP_MODAL_DETAIL;
                ui_feedback_select();
            }
            return;
        }
        ui_feedback_back();
        if (g->patch_url[0] && g->patch_version[0]) {
            char msg[128];
            snprintf(msg, sizeof(msg), "Already up to date (v%s)", g->patch_version);
            show_toast(msg, false);
        } else {
            show_toast("Already installed on PS5 — delete from Home to reinstall", false);
        }
        return;
    }
    if (g_app.pkg_dl_mode == 1) {
        trigger_smart_install(g);
#if NP_ENABLE_DISK_DOWNLOAD
    } else if (g_app.pkg_dl_mode == 2) {
        if (np_start_pkg_download(&g_app, g)) {
            ui_feedback_install();
            show_toast("Downloading in background! You can keep browsing.", false);
            g_app.modal = NP_MODAL_NONE;
            g_app.page = NP_PAGE_DOWNLOADS;
            refresh_storage_and_pkgs();
            update_page_lightbar();
        } else {
            ui_feedback_error();
            show_toast("A download is already running or network failed", true);
        }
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
        /* Disk for Downloads: 0=Internal, 1=USB Drive 0 */
        g_app.dl_disk = (g_app.dl_disk + 1) % 2;
        np_save_config(&g_app);
        ui_feedback_select();
    } else if (idx == 3) {
        /* Delete PKGs after installing: On / Off */
        g_app.delete_pkg_after = !g_app.delete_pkg_after;
        np_save_config(&g_app);
        ui_feedback_select();
    } else if (idx == 4) {
        /* Music: On (100) / Off (0) */
        g_app.bgm_volume = (g_app.bgm_volume > 0) ? 0 : 100;
        np_audio_set_volume(g_app.bgm_volume);
        np_save_config(&g_app);
        ui_feedback_select();
    }
}

static void *force_update_thread(void *arg) {
    (void)arg;
    char msg[256] = {0};
    bool ok = np_check_app_update(true, msg, sizeof(msg));
    strncpy(g_app.force_update_msg,
            msg[0] ? msg : (ok ? "Updated! Please restart NextPort Store." : "Update failed — update via Prospero Store or GitHub."),
            sizeof(g_app.force_update_msg) - 1);
    if (ok) {
        g_app.force_update_done = 1;
        np_pad_set_lightbar(0, 235, 130);
    } else {
        ui_feedback_error();
    }
    g_app.force_update_busy = 0;
    return NULL;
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
        } else if (!g_app.force_update_required && !g_app.force_update_busy &&
                   !g_app.force_update_done && (pad->pressed & NP_BTN_CIRCLE)) {
            g_app.update_popup_open = false;
            ui_feedback_back();
        }
        return;
    }
    if (g_app.modal == NP_MODAL_DOWNLOADING) {
        if (g_app.dl.status == NP_DL_RUNNING) {
            if (pad->pressed & NP_BTN_CROSS) {
                g_app.dl.pause_requested = !g_app.dl.pause_requested;
                ui_feedback_select();
            } else if (pad->pressed & NP_BTN_CIRCLE) {
                g_app.dl.pause_requested = 0;
                g_app.dl.cancel_requested = 1;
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
                    if (np_start_pkg_download(&g_app, g)) {
                        ui_feedback_install();
                        show_toast(L->toast_dl_bg, false);
                        g_app.modal = NP_MODAL_NONE;
                        g_app.page = NP_PAGE_DOWNLOADS;
                        refresh_storage_and_pkgs();
                        update_page_lightbar();
                    } else {
                        ui_feedback_error();
                        show_toast(L->toast_dl_busy, true);
                    }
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
        } else if (pad->pressed & NP_BTN_CROSS) {
            handle_game_activate(active_game());
        }
    } else if (g_app.page == NP_PAGE_BROWSE) {
        if (pad->pressed & (NP_BTN_L2 | NP_BTN_R2 | NP_BTN_SQUARE)) {
            if (pad->pressed & NP_BTN_L2) g_app.browse_cat = (g_app.browse_cat + k_cat_count - 1) % k_cat_count;
            else g_app.browse_cat = (g_app.browse_cat + 1) % k_cat_count;
            g_app.grid_sel = 0;
            rebuild_filter();
            ui_feedback_move();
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
            } else if (pad->pressed & NP_BTN_CROSS) {
                handle_game_activate(active_game());
            }
        }
    } else if (g_app.page == NP_PAGE_DOWNLOADS) {
        if ((pad->pressed & NP_BTN_CROSS) && g_app.dl.status == NP_DL_RUNNING) {
            g_app.dl.pause_requested = !g_app.dl.pause_requested;
            ui_feedback_select();
            show_toast(g_app.dl.pause_requested ? L->toast_dl_paused : L->toast_dl_resumed, false);
            return;
        }
        if ((pad->pressed & NP_BTN_CIRCLE) && g_app.dl.status == NP_DL_RUNNING) {
            g_app.dl.pause_requested = 0;
            g_app.dl.cancel_requested = 1;
            ui_feedback_back();
            show_toast(L->toast_dl_cancelling, false);
            return;
        }
        if ((pad->pressed & NP_BTN_CIRCLE) &&
            (g_app.dl.status == NP_DL_DONE || g_app.dl.status == NP_DL_ERROR || g_app.dl.status == NP_DL_CANCELLED)) {
            g_app.dl.status = NP_DL_IDLE;
            ui_feedback_back();
            refresh_storage_and_pkgs();
            return;
        }
        if (pad->pressed & NP_BTN_SQUARE) {
            refresh_storage_and_pkgs();
            ui_feedback_select();
            show_toast(L->toast_refreshed, false);
        } else if (g_local_pkg_count > 0) {
            if (pad->repeated & NP_BTN_UP) {
                if (g_app.dl_sel > 0) { g_app.dl_sel--; ui_feedback_move(); }
            } else if (pad->repeated & NP_BTN_DOWN) {
                if (g_app.dl_sel + 1 < g_local_pkg_count) { g_app.dl_sel++; ui_feedback_move(); }
            } else if (pad->pressed & NP_BTN_CROSS) {
                char msg[160] = {0};
                if (np_install_local_pkg(g_local_pkgs[g_app.dl_sel].full_path, g_app.delete_pkg_after, msg, sizeof(msg))) {
                    ui_feedback_install();
                    show_toast(msg, false);
                    refresh_storage_and_pkgs();
                } else {
                    ui_feedback_error();
                    show_toast(msg, true);
                }
            } else if (pad->pressed & NP_BTN_TRIANGLE) {
                if (unlink(g_local_pkgs[g_app.dl_sel].full_path) == 0) {
                    ui_feedback_back();
                    show_toast(L->toast_deleted_pkg, false);
                    refresh_storage_and_pkgs();
                } else {
                    ui_feedback_error();
                    show_toast("Could not delete file", true);
                }
            }
        }
    } else if (g_app.page == NP_PAGE_SETTINGS) {
        const int total_items = 6;
        if (pad->repeated & NP_BTN_UP) {
            g_app.settings_btn = (g_app.settings_btn + total_items - 1) % total_items;
            ui_feedback_move();
        } else if (pad->repeated & NP_BTN_DOWN) {
            g_app.settings_btn = (g_app.settings_btn + 1) % total_items;
            ui_feedback_move();
        } else if (pad->repeated & NP_BTN_LEFT) {
            if (g_app.settings_btn <= 4) adjust_setting(g_app.settings_btn, -1);
        } else if (pad->repeated & NP_BTN_RIGHT) {
            if (g_app.settings_btn <= 4) adjust_setting(g_app.settings_btn, 1);
        } else if (pad->pressed & NP_BTN_CROSS) {
            if (g_app.settings_btn <= 4) {
                adjust_setting(g_app.settings_btn, 1);
            }
        } else if (pad->pressed & NP_BTN_TRIANGLE) {
            char umsg[160] = {0};
            bool updated = np_check_app_update(true, umsg, sizeof(umsg));
            if (updated) ui_feedback_install();
            else ui_feedback_select();
            show_toast(umsg[0] ? umsg : "Update check complete", false);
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
    np_gfx_clear(np_rgba(8, 12, 22, 255));

    /* Keep showing the current Full-HD hero slot for the ~20ms while the next hero decodes — zero default_bg flash! */
    int slot = g_hero_active_slot;
    bool slot_valid = (slot >= 0 && slot <= 1);
    if (g_app.page == NP_PAGE_DISCOVER) {
        if (slot_valid) {
            np_gfx_blit_hero_bg(g_hero_slots[slot], NP_HERO_H);
        } else if (g_app.default_bg.pixels) {
            np_gfx_draw_img(&g_app.default_bg, 0, 0, NP_SCREEN_W, NP_HERO_H, 255);
        }
        np_gfx_vgrad(0, 0, NP_SCREEN_W, 160, np_rgba(6, 10, 20, 195), np_rgba(6, 10, 20, 0));
        np_gfx_hgrad(0, 0, 1140, NP_HERO_H, np_rgba(8, 12, 22, 232), np_rgba(8, 12, 22, 0));
        np_gfx_vgrad(320, 350, NP_SCREEN_W - 320, 390, np_rgba(8, 12, 22, 0), np_rgba(8, 12, 22, 255));
        np_gfx_vgrad(0, 440, 320, 300, np_rgba(8, 12, 22, 0), np_rgba(8, 12, 22, 255));
        /* Deep ambient sapphire floor beneath the glass dock */
        np_gfx_vgrad(0, NP_HERO_H, NP_SCREEN_W, NP_SCREEN_H - NP_HERO_H,
                     np_rgba(8, 12, 22, 255), np_rgba(12, 20, 38, 255));
    } else {
        /* Subtle ambient hero color bleeding through frosted glass panels on all tabs */
        if (slot_valid) {
            np_gfx_blit_hero_bg(g_hero_slots[slot], NP_HERO_H);
        } else if (g_app.default_bg.pixels) {
            np_gfx_draw_img(&g_app.default_bg, 0, 0, NP_SCREEN_W, NP_HERO_H, 255);
        }
        np_gfx_vgrad(0, 0, NP_SCREEN_W, NP_HERO_H, np_rgba(10, 17, 32, 205), np_rgba(8, 13, 25, 250));
        np_gfx_vgrad(0, NP_HERO_H, NP_SCREEN_W, NP_SCREEN_H - NP_HERO_H,
                     np_rgba(8, 13, 25, 255), np_rgba(12, 20, 38, 255));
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
        int bw = np_gfx_measure_ps_btn("TRI", "Retry");
        draw_glass_panel(cx + (cw - (bw + 48)) / 2, cy + 168, bw + 48, 52, 26,
                         np_rgba(45, 165, 255, 195), np_rgba(20, 95, 195, 210),
                         np_rgba(185, 232, 255, 175), true);
        np_gfx_draw_ps_btn(cx + (cw - bw) / 2, cy + 176, "TRI", "Retry");
        return;
    }

    const NpGame *sel = &g_app.games[g_app.disc_idx];
    int hx = 84;
    int by = 376;

    /* PS5 badge kept cleanly as original */
    np_gfx_round_rect(hx, by, 68, 28, 6, np_rgba(255, 255, 255, 250));
    np_text_draw(hx + 14, by + 4, "PS5", 18, true, np_rgba(10, 13, 20, 255));

    /* Version in its own individual glass pill (show latest patched version if available) */
    char ver_s[32];
    const char *disp_ver = (sel->patch_url[0] && sel->patch_version[0]) ? sel->patch_version : sel->version;
    snprintf(ver_s, sizeof(ver_s), "v%s", disp_ver);
    int vx = hx + 80;
    int vw = np_text_measure(ver_s, 18, false) + 32;
    draw_glass_panel(vx, by - 2, vw, 32, 16,
                     np_rgba(255, 255, 255, 28), np_rgba(16, 26, 48, 138),
                     np_rgba(215, 235, 255, 98), true);
    np_text_draw(vx + 16, by + 3, ver_s, 18, false, np_rgba(240, 248, 255, 248));

    /* Size in its own individual glass pill */
    int sx = vx + vw + 12;
    int sw = np_text_measure(sel->size_str, 18, false) + 32;
    draw_glass_panel(sx, by - 2, sw, 32, 16,
                     np_rgba(255, 255, 255, 28), np_rgba(16, 26, 48, 138),
                     np_rgba(215, 235, 255, 98), true);
    np_text_draw(sx + 16, by + 3, sel->size_str, 18, false, np_rgba(240, 248, 255, 248));

    int next_x = sx + sw + 12;
    if (sel->installed) {
        int iw = np_text_measure(L->installed_badge, 15, true) + 32;
        draw_glass_panel(next_x, by - 2, iw, 32, 16,
                         np_rgba(40, 235, 145, 205), np_rgba(16, 155, 95, 210),
                         np_rgba(185, 255, 222, 165), true);
        np_text_draw(next_x + 16, by + 5, L->installed_badge, 15, true, np_rgba(255, 255, 255, 255));
        next_x += iw + 12;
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
    }

    draw_shadow_text(hx, by + 44, 1080, sel->title, 50, np_rgba(255, 255, 255, 255));

    const char *sub = sel->features[0] ? sel->features : sel->description;
    if (sub && *sub) {
        np_text_draw_clipped(hx, by + 112, 980, sub, 22, false, np_rgba(220, 232, 248, 240));
    }

    /* Live PS5 BGFT download progress bar for the active game */
    if (g_app.bgft_active && g_app.bgft_total > 0 && strcmp(sel->id, g_app.bgft_active_tid) == 0) {
        int px = hx, py = by + 154, pw = 560, ph = 64;
        draw_glass_panel(px, py, pw, ph, 18,
                         np_rgba(24, 46, 86, 195), np_rgba(10, 18, 38, 225),
                         np_rgba(110, 205, 255, 165), true);
        double pct = (double)g_app.bgft_downloaded * 100.0 / (double)g_app.bgft_total;
        if (pct > 100.0) pct = 100.0;
        double dl_gb = (double)g_app.bgft_downloaded / (1024.0 * 1024.0 * 1024.0);
        double tot_gb = (double)g_app.bgft_total / (1024.0 * 1024.0 * 1024.0);
        char ptxt[128];
        if (g_app.bgft_remain_sec > 0) {
            snprintf(ptxt, sizeof(ptxt), "Downloading  %.0f%%  |  %.2f / %.2f GB  |  %um %02us",
                     pct, dl_gb, tot_gb, g_app.bgft_remain_sec / 60u, g_app.bgft_remain_sec % 60u);
        } else {
            snprintf(ptxt, sizeof(ptxt), "Downloading  %.0f%%  |  %.2f / %.2f GB", pct, dl_gb, tot_gb);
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
        int gx = 84 + i * stride - (int)g_tile_scroll_x;
        if (gx + tile_sz < -40 || gx > NP_SCREEN_W + 40) continue;

        bool is_sel = (i == g_app.disc_idx);
        int gy = base_y - (is_sel ? 10 : 0);
        const NpGame *g = &g_app.games[i];

        if (is_sel) {
            draw_crystal_active(gx - 10, gy - 10, tile_sz + 20, tile_sz + 20, 27);
        }

        if (g->icon.pixels) {
            np_gfx_draw_img_rounded(&g->icon, gx, gy, tile_sz, tile_sz, 20, 255);
        } else {
            draw_glass_panel(gx, gy, tile_sz, tile_sz, 20,
                             np_rgba(36, 52, 82, 180), np_rgba(16, 24, 42, 215),
                             np_rgba(190, 220, 255, 70), true);
            np_text_draw_clipped(gx + 20, gy + 112, tile_sz - 40, g->id, 22, true, np_rgba(175, 205, 245, 235));
        }

        np_text_draw_clipped(gx + 4, gy + tile_sz + 18, tile_sz - 8, g->title, 20, is_sel,
                             is_sel ? np_rgba(255, 255, 255, 255) : np_rgba(195, 210, 232, 225));
    }
}

static int count_games_in_cat(int cat) {
    if (cat == 0) return g_app.game_count;
    int c = 0;
    for (int i = 0; i < g_app.game_count; i++) {
        if (cat == 5) {
            if (g_app.games[i].installed) c++;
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
        int col = i % cols;
        int row = i / cols;
        int gx = 84 + col * (card_w + gap_x);
        int gy = top_y + row * (card_h + gap_y) - (int)g_app.grid_scroll_y;
        if (gy + card_h < top_y - 20 || gy > 990) continue;

        bool is_sel = (i == g_app.grid_sel);
        const NpGame *g = &g_app.games[g_app.filtered_idx[i]];

        if (is_sel) {
            np_gfx_round_rect_outline(gx - 9, gy - 9, card_w + 18, card_h + 18, 29, 3,
                                      np_rgba(120, 205, 255, 145));
            np_gfx_round_rect_outline(gx - 5, gy - 5, card_w + 10, card_h + 10, 25, 3,
                                      np_rgba(255, 255, 255, 250));
        }

        draw_glass_panel(gx, gy, card_w, card_h, 22,
                         is_sel ? np_rgba(44, 66, 108, 175) : np_rgba(30, 44, 72, 148),
                         is_sel ? np_rgba(16, 26, 48, 210) : np_rgba(12, 18, 34, 195),
                         is_sel ? np_rgba(225, 242, 255, 145) : np_rgba(200, 225, 255, 68),
                         true);

        if (g->bg.pixels) {
            np_gfx_draw_img_rounded(&g->bg, gx + 10, gy + 10, card_w - 20, 226, 15, 255);
        } else if (g->icon.pixels) {
            np_gfx_draw_img_rounded(&g->icon, gx + 10, gy + 10, card_w - 20, 226, 15, 255);
        }
        if (g->icon.pixels && g->bg.pixels) {
            np_gfx_draw_img_rounded(&g->icon, gx + 20, gy + 154, 70, 70, 12, 255);
            np_gfx_round_rect_outline(gx + 20, gy + 154, 70, 70, 12, 2, np_rgba(255, 255, 255, 200));
        }
        if (g->installed) {
            int bw = np_text_measure(L->installed_badge, 15, true) + 28;
            draw_glass_panel(gx + 22, gy + 22, bw, 28, 14,
                             np_rgba(36, 232, 142, 220), np_rgba(16, 155, 95, 225),
                             np_rgba(190, 255, 225, 150), false);
            np_text_draw(gx + 36, gy + 26, L->installed_badge, 15, true, np_rgba(255, 255, 255, 255));
        }

        np_text_draw_clipped(gx + 18, gy + 248, card_w - 36, g->title, 21, true, np_rgba(255, 255, 255, 255));
        char meta[96];
        const char *disp_ver = (g->patch_url[0] && g->patch_version[0]) ? g->patch_version : g->version;
        snprintf(meta, sizeof(meta), "%s  |  %s  |  v%s", g->category, g->size_str, disp_ver);
        np_text_draw_clipped(gx + 18, gy + 284, card_w - 36, meta, 17, false, np_rgba(182, 202, 230, 240));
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

        /* Crisp DualSense Action Buttons inside Download Card (Pause/Resume + Cancel) */
        if (g_app.dl.status == NP_DL_RUNNING) {
            const char *p_lbl = paused ? L->dl_btn_resume : L->dl_btn_pause;
            int w_p = np_gfx_measure_ps_btn("X", p_lbl) + 30;
            int w_c = np_gfx_measure_ps_btn("O", L->dl_btn_cancel) + 30;
            int cx_btn = lx + lw - 28 - w_c;
            int px_btn = cx_btn - 12 - w_p;
            draw_glass_panel(px_btn, y + 136, w_p, 46, 23,
                             np_rgba(255, 255, 255, 30), np_rgba(18, 30, 56, 155),
                             np_rgba(215, 238, 255, 110), true);
            np_gfx_draw_ps_btn(px_btn + 15, y + 141, "X", p_lbl);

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

    if (g_local_pkg_count == 0) {
        if (g_app.dl.status == NP_DL_IDLE) {
            draw_glass_panel(lx, y, lw, 190, 26,
                             np_rgba(30, 44, 72, 145), np_rgba(12, 18, 34, 185),
                             np_rgba(200, 225, 255, 76), true);
            int tw1 = np_text_measure(L->dl_no_local, 24, true);
            int tw2 = np_text_measure(L->dl_no_local_sub, 19, false);
            np_text_draw(lx + (lw - tw1) / 2, y + 60, L->dl_no_local, 24, true, np_rgba(245, 250, 255, 250));
            np_text_draw(lx + (lw - tw2) / 2, y + 104, L->dl_no_local_sub, 19, false, np_rgba(185, 205, 232, 238));
        }
    } else {
        char hdr[128];
        snprintf(hdr, sizeof(hdr), "%s (%d  |  %.2f GB)", L->dl_local_pkgs, g_local_pkg_count, g_local_pkg_total_gb);
        np_text_draw(lx + 4, y, hdr, 20, true, np_rgba(205, 224, 250, 245));
        y += 38;
        int max_rows = (g_app.dl.status != NP_DL_IDLE) ? 4 : 6;
        int start = 0;
        if (g_app.dl_sel >= max_rows) start = g_app.dl_sel - (max_rows - 1);
        for (int i = start; i < g_local_pkg_count && (i - start) < max_rows; i++) {
            const LocalPkg *lp = &g_local_pkgs[i];
            bool sel = (i == g_app.dl_sel);
            if (sel) {
                np_gfx_round_rect_vgrad(lx, y, lw, 86, 20,
                                        np_rgba(255, 255, 255, 248), np_rgba(218, 234, 255, 238));
                np_gfx_round_rect_outline(lx, y, lw, 86, 20, 1, np_rgba(255, 255, 255, 255));
            } else {
                draw_glass_panel(lx, y, lw, 86, 20,
                                 np_rgba(30, 44, 72, 145), np_rgba(12, 18, 34, 185),
                                 np_rgba(200, 225, 255, 65), false);
            }

            uint32_t title_col = sel ? np_rgba(10, 14, 24, 255) : np_rgba(255, 255, 255, 255);
            uint32_t sub_col   = sel ? np_rgba(40, 58, 88, 245) : np_rgba(165, 192, 230, 240);
            np_text_draw_clipped(lx + 28, y + 15, lw - 260, lp->name, 21, true, title_col);

            char sz[96];
            double gb = (double)lp->size_bytes / (1024.0 * 1024.0 * 1024.0);
            if (gb >= 1.0) snprintf(sz, sizeof(sz), "%.2f GB   |   %s", gb, lp->drive_label);
            else snprintf(sz, sizeof(sz), "%.1f MB   |   %s", (double)lp->size_bytes / (1024.0 * 1024.0), lp->drive_label);
            np_text_draw(lx + 28, y + 49, sz, 17, false, sub_col);

            if (sel) {
                int aw = np_text_measure(L->dl_press_install, 18, true);
                np_text_draw(lx + lw - 28 - aw, y + 32, L->dl_press_install, 18, true, np_rgba(15, 95, 215, 255));
            }
            y += 98;
        }
    }

    /* ==================== RIGHT COLUMN (x=1252..1836, w=584): Live STORAGE + Attractive Support QR ==================== */
    int rx = 1252, rw = 584, ry = 186;

    /* 1. Live Storage Card (Internal + USB Drive 0 with usage bars) */
    draw_glass_panel(rx, ry, rw, 276, 26,
                     np_rgba(34, 52, 86, 160), np_rgba(14, 22, 40, 200),
                     np_rgba(205, 230, 255, 88), true);
    np_text_draw(rx + 28, ry + 22, L->dl_storage, 18, true, np_rgba(150, 205, 255, 255));

    /* Internal Storage Bar */
    int iy = ry + 62;
    draw_glass_panel(rx + 24, iy, rw - 48, 92, 18,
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
    np_text_draw(rx + 42, iy + 63, used_s, 16, false, np_rgba(195, 215, 242, 238));

    /* USB Drive 0 Bar */
    int uy = ry + 168;
    draw_glass_panel(rx + 24, uy, rw - 48, 86, 18,
                     np_rgba(255, 255, 255, 20), np_rgba(14, 22, 42, 150),
                     np_rgba(195, 220, 255, 65), false);
    np_text_draw(rx + 42, uy + 14, L->dl_usb_lbl, 19, true, np_rgba(240, 248, 255, 248));
    if (g_usb_connected && g_usb_total_gb > 0.1) {
        snprintf(free_s, sizeof(free_s), "%.1f GB %s", g_usb_free_gb, L->dl_free);
        int fw_u = np_text_measure(free_s, 18, true);
        np_text_draw(rx + rw - 42 - fw_u, uy + 15, free_s, 18, true, np_rgba(95, 245, 175, 255));
        np_gfx_round_rect(bar_x, uy + 45, bar_w, 10, 5, np_rgba(255, 255, 255, 34));
        double uratio = g_usb_used_gb / g_usb_total_gb;
        if (uratio > 1.0) uratio = 1.0;
        int ufill = (int)(bar_w * uratio);
        if (ufill > 8) {
            np_gfx_round_rect_hgrad(bar_x, uy + 45, ufill, 10, 5, np_rgba(36, 220, 145, 255), np_rgba(170, 255, 220, 255));
        }
        snprintf(used_s, sizeof(used_s), "%.1f GB / %.1f GB %s", g_usb_used_gb, g_usb_total_gb, L->dl_used_of);
        np_text_draw(rx + 42, uy + 60, used_s, 16, false, np_rgba(185, 208, 236, 235));
    } else {
        int nw = np_text_measure(L->dl_not_connected, 17, false);
        np_text_draw(rx + rw - 42 - nw, uy + 15, L->dl_not_connected, 17, false, np_rgba(165, 185, 215, 220));
        np_gfx_round_rect(bar_x, uy + 48, bar_w, 8, 4, np_rgba(255, 255, 255, 20));
    }

    /* 2. Distinctive, Attractive "Buy me a coffee" (Ko-fi) Support Card */
    int sy = ry + 292;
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

    const char *s_titles[6] = {
        L->set_language,
        L->set_pkg_downloads,
        L->set_disk,
        L->set_delete_after,
        L->set_music,
        L->set_support
    };
    char lang_val[64];
    if (g_app.language == 0) {
        snprintf(lang_val, sizeof(lang_val), "%s (%s)", L->set_console_lang, L->code);
    } else {
        snprintf(lang_val, sizeof(lang_val), "%s", L->name);
    }
    const char *s_vals[6];
    s_vals[0] = lang_val;
    s_vals[1] = (g_app.pkg_dl_mode == 0) ? L->val_ask
#if NP_ENABLE_DISK_DOWNLOAD
              : (g_app.pkg_dl_mode == 1) ? L->val_direct_queue : L->val_save_disk;
#else
              : L->val_direct_queue;
#endif
    s_vals[2] = (g_app.dl_disk == 0) ? L->dl_internal : L->dl_usb;
    s_vals[3] = g_app.delete_pkg_after ? L->val_on : L->val_off;
    s_vals[4] = (g_app.bgm_volume > 0) ? L->val_on : L->val_off;
    s_vals[5] = "@youss17x  |  GitHub";

    /* Frosted Glass Left Sidebar (x=84..660, 6 clean items) */
    int sy = 188;
    for (int i = 0; i < 6; i++) {
        bool sel = (i == g_app.settings_btn);
        if (sel) {
            np_gfx_round_rect_vgrad(84, sy, 576, 86, 20,
                                    np_rgba(255, 255, 255, 248), np_rgba(218, 234, 255, 238));
            np_gfx_round_rect_outline(84, sy, 576, 86, 20, 1, np_rgba(255, 255, 255, 255));
        } else {
            draw_glass_panel(84, sy, 576, 86, 20,
                             np_rgba(30, 44, 72, 145), np_rgba(12, 18, 34, 185),
                             np_rgba(200, 225, 255, 65), false);
        }
        np_text_draw_clipped(112, sy + 16, 520, s_titles[i], 21, true,
                             sel ? np_rgba(10, 14, 24, 255) : np_rgba(255, 255, 255, 255));
        np_text_draw_clipped(112, sy + 48, 520, s_vals[i], 17, false,
                             sel ? np_rgba(25, 90, 195, 255) : np_rgba(170, 194, 228, 240));
        sy += 102;
    }

    /* Grand Frosted Glass Right Detail Panel (x=700..1836) */
    int rx = 700, ry = 188, rw = 1136, rh = 656;
    draw_glass_panel(rx, ry, rw, rh, 28,
                     np_rgba(34, 50, 82, 155), np_rgba(12, 18, 34, 198),
                     np_rgba(205, 230, 255, 88), true);

    int idx = g_app.settings_btn;
    if (idx < 0 || idx >= 6) idx = 0;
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
        for (int o = 0; o < 3; o++) {
            int oy = ry + 142 + o * 86;
            bool is_soon = (!NP_ENABLE_DISK_DOWNLOAD && o == 2);
            bool act = is_soon ? false
                     : (NP_ENABLE_DISK_DOWNLOAD ? (g_app.pkg_dl_mode == o)
                                                : ((o == 0 && g_app.pkg_dl_mode == 0) || (o == 1 && g_app.pkg_dl_mode != 0)));
            if (act) {
                np_gfx_round_rect_vgrad(rx + 44, oy, 780, 68, 18,
                                        np_rgba(255, 255, 255, 248), np_rgba(218, 234, 255, 236));
            } else {
                draw_glass_panel(rx + 44, oy, 780, 68, 18,
                                 np_rgba(255, 255, 255, is_soon ? 12 : 24), np_rgba(16, 26, 46, is_soon ? 95 : 130),
                                 np_rgba(200, 225, 255, is_soon ? 32 : 55), false);
            }
            if (is_soon) {
                draw_glass_panel(rx + 44 + 780 - 108, oy + 18, 86, 32, 16,
                                 np_rgba(56, 152, 238, 165), np_rgba(28, 92, 178, 185),
                                 np_rgba(160, 220, 255, 165), true);
                int sw = np_text_measure("SOON", 14, true);
                np_text_draw(rx + 44 + 780 - 108 + (86 - sw) / 2, oy + 25, "SOON", 14, true, np_rgba(255, 255, 255, 255));
            }
            np_gfx_round_rect(rx + 66, oy + 23, 22, 22, 11,
                              act ? np_rgba(25, 135, 255, 255) : np_rgba(255, 255, 255, 55));
            np_text_draw(rx + 106, oy + 22, opt_lbl[o], 21, true,
                         act ? np_rgba(10, 14, 24, 255) : np_rgba(235, 244, 255, 245));
        }
    } else if (idx == 2) {
        np_text_draw(rx + 44, ry + 82, L->set_disk_desc, 20, false, np_rgba(195, 212, 238, 240));
        char d_lbl[2][128];
        snprintf(d_lbl[0], sizeof(d_lbl[0]), "%s  (%.1f GB %s)", L->dl_internal, g_int_free_gb, L->dl_free);
        if (g_usb_connected && g_usb_total_gb > 0.1) {
            snprintf(d_lbl[1], sizeof(d_lbl[1]), "%s  (%.1f GB %s)", L->dl_usb, g_usb_free_gb, L->dl_free);
        } else {
            snprintf(d_lbl[1], sizeof(d_lbl[1]), "%s  -  %s", L->dl_usb, L->dl_not_connected);
        }
        for (int o = 0; o < 2; o++) {
            int oy = ry + 146 + o * 88;
            bool act = (g_app.dl_disk == o);
            if (act) {
                np_gfx_round_rect_vgrad(rx + 44, oy, 820, 70, 18,
                                        np_rgba(255, 255, 255, 248), np_rgba(218, 234, 255, 236));
            } else {
                draw_glass_panel(rx + 44, oy, 820, 70, 18,
                                 np_rgba(255, 255, 255, 24), np_rgba(16, 26, 46, 130),
                                 np_rgba(200, 225, 255, 55), false);
            }
            np_gfx_round_rect(rx + 66, oy + 24, 22, 22, 11,
                              act ? np_rgba(25, 135, 255, 255) : np_rgba(255, 255, 255, 55));
            np_text_draw(rx + 106, oy + 23, d_lbl[o], 21, true,
                         act ? np_rgba(10, 14, 24, 255) : np_rgba(235, 244, 255, 245));
        }
    } else if (idx == 3) {
        np_text_draw(rx + 44, ry + 82, L->set_del_desc, 20, false, np_rgba(195, 212, 238, 240));
        const char *opt_lbl[2] = { L->set_del_opt0, L->set_del_opt1 };
        for (int o = 0; o < 2; o++) {
            int oy = ry + 146 + o * 88;
            bool act = ((o == 0) == g_app.delete_pkg_after);
            if (act) {
                np_gfx_round_rect_vgrad(rx + 44, oy, 780, 70, 18,
                                        np_rgba(255, 255, 255, 248), np_rgba(218, 234, 255, 236));
            } else {
                draw_glass_panel(rx + 44, oy, 780, 70, 18,
                                 np_rgba(255, 255, 255, 24), np_rgba(16, 26, 46, 130),
                                 np_rgba(200, 225, 255, 55), false);
            }
            np_gfx_round_rect(rx + 66, oy + 24, 22, 22, 11,
                              act ? np_rgba(25, 135, 255, 255) : np_rgba(255, 255, 255, 55));
            np_text_draw(rx + 106, oy + 23, opt_lbl[o], 21, true,
                         act ? np_rgba(10, 14, 24, 255) : np_rgba(235, 244, 255, 245));
        }
    } else if (idx == 4) {
        /* Music: On / Off (second to last) */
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
    } else {
        /* Clean 2-Card Accounts Showcase (X @youss17x & GitHub ONLY — no Ko-fi duplication!) */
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
    np_text_draw(rx + 116, ry + rh - 63, "NEXTPORT STORE  v" NP_APP_VERSION, 23, true, np_rgba(255, 255, 255, 255));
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
        if (g_app.dl.status == NP_DL_RUNNING) {
            draw_footer_glass_btn(&x, y, "X", g_app.dl.pause_requested ? L->dl_btn_resume : L->dl_btn_pause);
            draw_footer_glass_btn(&x, y, "O", L->dl_btn_cancel);
            draw_footer_glass_btn(&x, y, "L1/R1", L->btn_switch_tab);
        } else {
            draw_footer_glass_btn(&x, y, "X", L->dl_btn_install_pkg);
            draw_footer_glass_btn(&x, y, "TRI", L->dl_btn_delete_pkg);
            draw_footer_glass_btn(&x, y, "SQR", L->dl_btn_refresh);
            draw_footer_glass_btn(&x, y, "L1/R1", L->btn_switch_tab);
        }
    } else if (g_app.page == NP_PAGE_SETTINGS) {
        draw_footer_glass_btn(&x, y, "X", L->btn_change_apply);
        draw_footer_glass_btn(&x, y, "TRI", "Check Update");
        draw_footer_glass_btn(&x, y, "L1/R1", L->btn_switch_tab);
    } else {
        NpGame *sel = active_game();
        const char *x_lbl = L->btn_install;
        if (sel && sel->installed) {
            x_lbl = (sel->update_available && sel->patch_url[0]) ? "Update" : L->installed_badge;
        }
        draw_footer_glass_btn(&x, y, "X", x_lbl);
        draw_footer_glass_btn(&x, y, "L1/R1", L->btn_switch_tab);
        if (g_app.page == NP_PAGE_BROWSE) {
            draw_footer_glass_btn(&x, y, "L2/R2", L->btn_category);
        }
        draw_footer_glass_btn(&x, y, "OPT", L->btn_settings);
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
    const char *btns[2] = { primary_lbl, L->btn_download };
    const int bw = 268, bh = 66, gap = 28;
    int start_x = mx + (mw - (bw * 2 + gap)) / 2;
    int by = my + 92;
    for (int i = 0; i < 2; i++) {
        int bx = start_x + i * (bw + gap);
        bool is_soon = (!NP_ENABLE_DISK_DOWNLOAD && i == 1);
        bool sel = is_soon ? false : (NP_ENABLE_DISK_DOWNLOAD ? (i == g_app.detail_btn) : (i == 0));
        if (sel) {
            draw_crystal_active(bx, by, bw, bh, 33);
            int tw = np_text_measure(btns[i], 23, true);
            np_text_draw(bx + (bw - tw) / 2, by + 19, btns[i], 23, true, np_rgba(255, 255, 255, 255));
        } else if (is_soon) {
            draw_glass_panel(bx, by, bw, bh, 33,
                             np_rgba(255, 255, 255, 14), np_rgba(14, 22, 42, 120),
                             np_rgba(180, 210, 245, 52), false);
            int tw = np_text_measure(btns[i], 21, true);
            np_text_draw(bx + 24, by + 20, btns[i], 21, true, np_rgba(175, 195, 222, 165));
            draw_glass_panel(bx + bw - 88, by + 18, 70, 30, 15,
                             np_rgba(56, 152, 238, 175), np_rgba(28, 92, 178, 195),
                             np_rgba(160, 220, 255, 175), true);
            int sw = np_text_measure("SOON", 13, true);
            np_text_draw(bx + bw - 88 + (70 - sw) / 2, by + 25, "SOON", 13, true, np_rgba(255, 255, 255, 255));
            (void)tw;
        } else {
            draw_glass_panel(bx, by, bw, bh, 33,
                             np_rgba(255, 255, 255, 26), np_rgba(18, 28, 52, 145),
                             np_rgba(215, 235, 255, 92), true);
            int tw = np_text_measure(btns[i], 23, true);
            np_text_draw(bx + (bw - tw) / 2, by + 19, btns[i], 23, true, np_rgba(235, 245, 255, 240));
        }
    }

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
                int next_slot = (g_hero_active_slot == 0) ? 1 : 0;
                if (np_load_hero_bg_into(sel, g_hero_slots[next_slot], NP_SCREEN_W, NP_HERO_H)) {
                    strncpy(g_hero_slot_id[next_slot], target_id, sizeof(g_hero_slot_id[next_slot]) - 1);
                    g_hero_slot_id[next_slot][sizeof(g_hero_slot_id[next_slot]) - 1] = '\0';
                    __sync_synchronize();
                    /* Only switch active slot if user is still on this game (prevents stale bg flash) */
                    NpGame *cur = active_game();
                    if (cur && strcmp(cur->id, target_id) == 0) {
                        g_hero_active_slot = next_slot;
                        strncpy(g_hero_loaded_id, target_id, sizeof(g_hero_loaded_id) - 1);
                        g_hero_loaded_id[sizeof(g_hero_loaded_id) - 1] = '\0';
                    }
                    fail_id[0] = '\0';
                    fail_cooldown = 0;
                } else {
                    /* Retry after brief cooldown instead of permanently locking out this game's hero bg */
                    strncpy(fail_id, target_id, sizeof(fail_id) - 1);
                    fail_id[sizeof(fail_id) - 1] = '\0';
                    fail_cooldown = 60; /* ~1.8s */
                }
                did_work = true;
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
        if (!did_work) usleep(30000);
    }
    return NULL;
}

static void render_force_update_gate(void) {
    bool mandatory = g_app.force_update_required;
    np_gfx_rect(0, 0, NP_SCREEN_W, NP_SCREEN_H, np_rgba(4, 8, 18, mandatory ? 222 : 185));
    int mw = 980, mh = 510;
    int mx = (NP_SCREEN_W - mw) / 2;
    int my = (NP_SCREEN_H - mh) / 2;
    draw_glass_panel(mx, my, mw, mh, 32,
                     np_rgba(44, 72, 122, 206), np_rgba(14, 22, 44, 236),
                     g_app.force_update_done ? np_rgba(45, 235, 145, 225) : np_rgba(95, 195, 255, 215), true);

    char hdr[128];
    snprintf(hdr, sizeof(hdr), "%s — NextPort Store v%s",
             mandatory ? "Update Required" : "New Update Available",
             g_app.force_update_ver[0] ? g_app.force_update_ver : "Latest");
    int hw = np_text_measure(hdr, 31, true);
    draw_shadow_text(mx + (mw - hw) / 2, my + 38, mw - 80, hdr, 31, np_rgba(255, 255, 255, 255));

    const char *sub = g_app.force_update_done
        ? "Update installed! Close and reopen NextPort Store to apply."
        : (mandatory
            ? "This version is outdated. Please update to continue using NextPort Store."
            : "A newer version is ready. Update now or press O to continue.");
    int sw = np_text_measure(sub, 19, false);
    np_text_draw(mx + (mw - sw) / 2, my + 90, sub, 19, false, np_rgba(205, 225, 250, 240));

    /* What's New changelog glass box (supports '|' or '\n' separated bullet lines) */
    int bx0 = mx + 54, by0 = my + 132, bw0 = mw - 108, bh0 = 200;
    draw_glass_panel(bx0, by0, bw0, bh0, 20,
                     np_rgba(12, 22, 42, 175), np_rgba(8, 14, 28, 205),
                     np_rgba(155, 205, 255, 85), false);
    np_text_draw(bx0 + 24, by0 + 16, "What's New:", 19, true, np_rgba(130, 215, 255, 255));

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
        const char *lbl = g_app.force_update_busy ? "Updating..." : "Update Now (X)";
        if (mandatory) {
            int bw = 340, bh = 66;
            int bx = mx + (mw - bw) / 2;
            draw_crystal_active(bx, by, bw, bh, 33);
            int tw = np_text_measure(lbl, 22, true);
            np_text_draw(bx + (bw - tw) / 2, by + 20, lbl, 22, true, np_rgba(255, 255, 255, 255));
        } else {
            int bw1 = 310, bw2 = 240, gap = 28, bh = 66;
            int bx1 = mx + (mw - (bw1 + gap + bw2)) / 2;
            int bx2 = bx1 + bw1 + gap;
            draw_crystal_active(bx1, by, bw1, bh, 33);
            int tw1 = np_text_measure(lbl, 22, true);
            np_text_draw(bx1 + (bw1 - tw1) / 2, by + 20, lbl, 22, true, np_rgba(255, 255, 255, 255));

            draw_glass_panel(bx2, by, bw2, bh, 33,
                             np_rgba(255, 255, 255, 26), np_rgba(18, 28, 48, 160),
                             np_rgba(210, 232, 255, 95), false);
            const char *lat = "Later (O)";
            int tw2 = np_text_measure(lat, 21, true);
            np_text_draw(bx2 + (bw2 - tw2) / 2, by + 21, lat, 21, true, np_rgba(230, 240, 255, 240));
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
    g_app.delete_pkg_after = true;

    if (!np_gfx_init()) return 1;
    (void)np_pad_init();
    (void)np_audio_start("/app0/assets/bgm.pcm");

    (void)np_img_load_file("/app0/assets/bg.jpg", &g_app.default_bg, 960, 540);
    (void)np_img_load_file("/app0/assets/logo.png", &g_app.logo, 128, 128);

    np_gfx_begin_frame();
    render_ps5_base(NULL);
    render_ps5_topbar();
    np_text_draw(84, 340, "Loading NextPort Store...", 38, true, np_rgba(255, 255, 255, 255));
    np_gfx_end_frame();

    (void)sceSystemServiceParamGetInt(1, &g_ps5_sys_lang);
    (void)np_net_init();
    np_load_config(&g_app);
    np_audio_set_volume(g_app.bgm_volume);
    (void)np_check_mandatory_update(&g_app);
    if (!g_app.force_update_required) {
        (void)np_fetch_catalog(&g_app);
    }
    rebuild_filter();
    refresh_storage_and_pkgs();
    update_page_lightbar();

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
        handle_input(&pad);

        if (g_app.modal == NP_MODAL_DOWNLOADING && g_app.dl.status == NP_DL_RUNNING) {
            uint8_t b = (uint8_t)(160 + 95 * sinf(g_app.pulse_t * 5.0f));
            np_pad_set_lightbar(0, (uint8_t)(b / 2), b);
        }

        NpGame *sel = active_game();

        np_gfx_begin_frame();
        render_ps5_base(sel);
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
        else if (g_app.modal == NP_MODAL_DETAIL) render_detail_modal(sel);
        else if (g_app.modal == NP_MODAL_DOWNLOADING) render_download_modal();
        render_toast();
        np_gfx_end_frame();
    }
    return 0;
}
