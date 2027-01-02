#ifndef NP_NET_H
#define NP_NET_H

#include "np_types.h"

bool np_net_init(void);

/* HTTP(S) GET into a malloc'd buffer (caller frees *out_buf). Supports HTTP/1.1, HTTP/2, HTTPS, redirects. */
bool np_http_get_mem(const char *url, uint8_t **out_buf, size_t *out_len, int *out_status);

/* Send PKG URL + Title + Icon to BGFT / helper / etaHEN DPI (auto-queues patch_url too if present). */
bool np_dpi_install_pkg(const NpGame *game, char *err_buf, size_t err_cap);

/* Send ONLY the game's Update/Patch PKG (patch_url) to BGFT / helper / etaHEN DPI. */
bool np_dpi_install_patch(const NpGame *game, char *err_buf, size_t err_cap);
void np_set_hb_dl_sink(NpDownloadState *dl);

/* Start background thread to download .pkg to selected disk and trigger install. */
bool np_start_pkg_download(NpApp *app, const NpGame *game);

/* Install a local .pkg file directly via libSceAppInstUtil (optionally deleting after install). */
bool np_install_local_pkg(const char *pkg_path, bool delete_after, char *msg_buf, size_t msg_cap);
bool np_install_local_pkg_ex(const char *pkg_path, const char *title, const char *icon_url,
                             bool delete_after, char *msg_buf, size_t msg_cap);

/* Check if a Title ID is installed on the PS5 (uses dynamic libSceAppInstUtil or /user/app fallback). */
bool np_check_game_installed(const char *title_id);

/* Refresh g->installed, g->installed_ver (from appmeta/param.json), and g->update_available. */
void np_refresh_game_install_state(NpGame *g);

/* Poll live PS5 BGFT download/install progress for all queued titles. */
bool np_poll_bgft_status(NpApp *app);

/* Launch an installed PS5 game directly by Title ID (e.g. PPSA13018). */
bool np_launch_game(const char *title_id, char *err_buf, size_t err_cap);

/* Clear a port's DXVK shader cache & logs (/data/<data_dir>/cache, logs, dxvk.conf). */
bool np_clear_game_cache(const char *data_dir, char *msg_buf, size_t msg_cap);

/* Uninstall a PS5 game: mode 0=app only, 1=app+data (keep saves), 2=full clean wipe. */
bool np_uninstall_game(const char *title_id, int mode, const char *data_dir, char *msg_buf, size_t msg_cap);

/* Read real PS5 system firmware version (e.g. "13.60"). */
void np_get_ps5_fw(char *out, size_t cap);

/* Read tail of a port's latest log from /data/<data_dir>/logs/. */
bool np_read_game_log(const char *data_dir, char *out_buf, size_t out_cap);

/* Repair a port's Wine prefix & cache while preserving drive_c/users saves. */
bool np_repair_game(const char *data_dir, char *msg_buf, size_t msg_cap);

/* Write Safe DXVK Mode dxvk.conf (low compiler threads / async) + clear shader cache. */
bool np_enable_safe_dxvk(const char *data_dir, char *msg_buf, size_t msg_cap);

/* Send crash report (game + FW + log tail) to NextPort server & GitHub Issues. */
bool np_send_crash_report(const NpGame *game, const char *ps5_fw, const char *log_txt,
                          char *msg_buf, size_t msg_cap);

/* Send store/BGFT download & network diagnostics log to NextPort server & GitHub Issues. */
bool np_send_store_log_report(const char *ps5_fw, const NpNetDiag *diag,
                              char *msg_buf, size_t msg_cap);

/* Run quick network & helper diagnostics (Cloudflare Worker, jsDelivr Mirror, BGFT Helper). */
void np_run_net_diag(NpNetDiag *out);

/* Install / Remove a game Mod (.pkg via BGFT, .zip or multi-GB .npak extracted into /data/<game>/ with manifest). */
typedef struct {
    int      phase;       /* 0 = idle, 1 = downloading, 2 = extracting */
    uint64_t downloaded;
    uint64_t total;
    uint32_t speed_kbps;
} NpModProgress;

void np_get_mod_progress(NpModProgress *out);
bool np_install_mod(const NpGame *g, NpMod *m, char *msg_buf, size_t msg_cap);
void np_cancel_mod_stream(void);
void np_pause_mod_stream(bool pause);
int  np_clean_leftover_game_data(NpGame *games, int count);
bool np_remove_mod(const NpGame *g, NpMod *m, char *msg_buf, size_t msg_cap);
void np_refresh_game_mods_state(NpGame *g);

/* Load/Save config.json and favorites.json */
void np_load_config(NpApp *app);
void np_save_config(const NpApp *app);
bool np_verify_vip_key(NpApp *app, const char *code);
void np_load_favorites(NpApp *app);
void np_save_favorites(const NpApp *app);

/* Load catalog from network (with cache fallback to /data/nextport/catalog_cache.json). */
bool np_fetch_catalog(NpApp *app);

/* Check updates.json on Cloudflare; if apply_if_newer is true, atomically update /data/homebrew/PPSA13099/. */
bool np_check_app_update(bool apply_if_newer, char *msg_buf, size_t msg_cap);

/* Check updates.json at startup for min_version / force=true; populates app->force_update_*. */
bool np_check_mandatory_update(NpApp *app);

/* Download and decode a game's icon / background into RAM (with disk cache in /data/nextport/cache/). */
void np_load_game_icon(NpGame *g);
void np_load_game_bg(NpGame *g);
bool np_load_hero_bg_into(const NpGame *g, uint32_t *dst_buf, int dst_w, int dst_h);

#endif /* NP_NET_H */
