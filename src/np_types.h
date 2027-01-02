#ifndef NP_TYPES_H
#define NP_TYPES_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define NP_SCREEN_W 1920
#define NP_SCREEN_H 1080
#define NP_MAX_GAMES 64
#define NP_MAX_STR 256
#define NP_MAX_URL 512
#define NP_MAX_DESC 512

#define NP_DATA_DIR "/data/nextport"
#define NP_PKG_DIR  "/data/pkg"
#define NP_CFG_PATH "/data/nextport/config.json"
#define NP_FAV_PATH "/data/nextport/favorites.json"
#define NP_CACHE_CATALOG "/data/nextport/catalog_cache.json"

/* Default online URLs (Cloudflare Worker primary + multi-CDN catalog fallback mirrors) */
#define NP_APP_VERSION           "1.2.3"
#define NP_DEFAULT_CATALOG_URL   "https://nextport-dl.a-fzc17.workers.dev/catalog.json"
#define NP_DEFAULT_BACKUP_URL    "https://cdn.jsdelivr.net/gh/youss17x/nextport-store@main/server/catalog.json"
#define NP_DEFAULT_BACKUP_URL_2  "https://raw.githubusercontent.com/youss17x/nextport-store/main/server/catalog.json"
#define NP_UPDATE_MANIFEST_URL   "https://nextport-dl.a-fzc17.workers.dev/updates.json"

/* UI Colors (0xAABBGGRR for PS5 RGBA8 little-endian framebuffer) */
static inline uint32_t np_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

typedef struct {
    uint32_t *pixels; /* RGBA8 */
    int w;
    int h;
} NpImage;

#define NP_MAX_MODS 64
#define NP_MAX_PATCHES 8

typedef struct {
    char from_ver[24];  /* e.g. "1.00" or "1.03" */
    char to_ver[24];    /* e.g. "1.03" or "1.04" */
    char size_str[24];  /* e.g. "113 MB" */
    char url[NP_MAX_URL];
} NpPatchStep;

typedef struct {
    char id[48];
    char name[96];
    char type[24];         /* Faces, Graphics, Audio, Gameplay, Patch */
    char format[12];       /* "pkg" or "zip" */
    char version[24];
    char size_str[24];
    char description[192];
    char url[NP_MAX_URL];
    char install_dir[160]; /* for "zip": e.g. /data/pes2013/mods/... */
    bool installed;
} NpMod;

typedef struct {
    char id[32];            /* e.g. PPSA13020 */
    char title[128];        /* e.g. Prince of Persia: The Forgotten Sands */
    char version[32];       /* e.g. 1.0.0 */
    char category[32];      /* Action, Adventure, Racing, Sports */
    char size_str[32];      /* e.g. 5.47 GB */
    uint64_t size_bytes;
    char description[NP_MAX_DESC];
    char features[NP_MAX_STR];
    char changelog[512];
    char fw_note[160];
    char data_dir[64];
    char pkg_url[NP_MAX_URL];
    char patch_url[NP_MAX_URL];
    char patch_version[32]; /* e.g. 1.01 */
    char patch_size[32];    /* e.g. 111 MB */
    char icon_url[NP_MAX_URL];
    char bg_url[NP_MAX_URL];
    bool installed;
    bool update_available;
    bool coming_soon;
    int64_t release_ts;     /* Optional Unix UTC timestamp when Install auto-unlocks (0 = none) */
    char installed_ver[32]; /* e.g. 01.001.000 from /user/appmeta/<id>/param.json */
    bool favorite;
    bool icon_loaded;
    bool bg_loaded;
    NpImage icon;
    NpImage bg;
    NpMod mods[NP_MAX_MODS];
    int mod_count;
    NpPatchStep patches[NP_MAX_PATCHES];
    int patch_count;
} NpGame;

typedef enum {
    NP_DL_IDLE = 0,
    NP_DL_RUNNING,
    NP_DL_INSTALLING,
    NP_DL_DONE,
    NP_DL_ERROR,
    NP_DL_CANCELLED
} NpDlStatus;

typedef struct {
    volatile NpDlStatus status;
    volatile int cancel_requested;
    volatile int pause_requested;
    volatile uint64_t downloaded;
    volatile uint64_t total;
    volatile double speed_mbps;
    char game_title[128];
    char title_id[32];
    char dest_path[256];
    char status_msg[256];
} NpDownloadState;

typedef enum {
    NP_PAGE_DISCOVER = 0,
    NP_PAGE_BROWSE,
    NP_PAGE_DOWNLOADS,
    NP_PAGE_SETTINGS,
    NP_PAGE_COUNT
} NpPage;

typedef enum {
    NP_MODAL_NONE = 0,
    NP_MODAL_DETAIL,
    NP_MODAL_DOWNLOADING,
    NP_MODAL_INFO,
    NP_MODAL_DIAG,
    NP_MODAL_SEARCH,
    NP_MODAL_MANAGE,
    NP_MODAL_LOG,
    NP_MODAL_MODS,
    NP_MODAL_DEL_CONFIRM,
    NP_MODAL_DL_DEST,
    NP_MODAL_VIP_INPUT,
    NP_MODAL_DEV_NOTE
} NpModal;

#define NP_MAX_BGFT_TRACK 8
typedef struct {
    char     tid[32];
    char     cid[64];
    char     title[128];
    char     status[32];
    uint64_t downloaded;
    uint64_t total;
    uint32_t remain_sec;
    bool     active;
} NpBgftTrack;

typedef struct {
    volatile int running;
    bool         done;
    bool         cf_ok;
    int          cf_status;
    int          cf_ms;
    bool         mirror_ok;
    int          mirror_status;
    int          mirror_ms;
    bool         helper_ok;
    bool         elfldr_ok;
    bool         dpi_ok;
} NpNetDiag;

typedef struct {
    char store_name[64];
    char store_subtitle[128];
    char catalog_url[NP_MAX_URL];
    char backup_url[NP_MAX_URL];
    char search_query[128];

    NpGame games[NP_MAX_GAMES];
    int game_count;

    int filtered_idx[NP_MAX_GAMES];
    int filtered_count;

    NpPage page;
    NpModal modal;

    /* Discover page state */
    int disc_idx;        /* selected game index in games[] (0..game_count-1) */
    int disc_focus;      /* 0 = left rail, 1 = Hero "Install" btn, 2 = Hero "Favorite" btn */
    float disc_scroll_y;

    /* Browse / Search / Favorites grid state */
    int browse_cat;      /* 0=All, 1=Action, 2=Adventure, 3=Racing, 4=Sports, 5=Installed */
    int grid_sel;
    float grid_scroll_y;

    /* Detail & Settings state */
    int detail_btn;      /* 0=Direct Install (BGFT), 1=Download to Disk, 2=Back */
    int manage_sel;      /* 0=Clear Cache, 1=Uninstall, 2=Uninstall+Keep Saves, 3=Full Clean */
    int settings_btn;    /* 0..6 in 2-column Pro Settings */
    int dl_sel;          /* selected local .pkg in Downloads page */

    /* Persistent Store Settings */
    int  bgm_volume;        /* 0=Off, 100=On */
    bool dualsense_haptics; /* true=On (DualSense speaker BGM + beat-locked vibration), false=Off */
    int  language;          /* 0=EN, 1=AR, 2=FR, 3=ES, 4=DE, 5=IT, 6=PT */
    int  pkg_dl_mode;      /* 0=Ask, 1=Direct PS5 Queue, 2=Save to Disk */
    int  dl_disk;          /* 0=Ask, 1=Internal (/data/pkg), 2=USB Drive (/mnt/usb0) */
    bool delete_pkg_after; /* true=Delete local .pkg after successful install */

    float pulse_t;
    NpDownloadState dl;

    char toast_msg[256];
    int toast_frames;
    bool toast_is_error;

    bool online_ok;
    bool bgm_muted;
    char net_status[128];
    int  catalog_http_status;

    /* Live PS5 BGFT download/install progress (polled in background) */
    char     bgft_active_tid[32];
    char     bgft_active_status[32];
    uint64_t bgft_downloaded;
    uint64_t bgft_total;
    uint32_t bgft_remain_sec;
    bool     bgft_active;
    NpBgftTrack bgft_tracks[NP_MAX_BGFT_TRACK];
    int         bgft_track_count;

    /* Remote announcement banner & dynamic Hall of Fame supporters from catalog.json */
    char     banner[256];
    char     supporters[24][40];
    int      supporter_count;

    /* VIP Early Access & Supporter Membership (verified live against Cloudflare /vip-check?v=2) */
    char     vip_key[96];
    bool     vip_active;
    char     vip_name[48];
    char     vip_tier[32];
    int      vip_days_left;
    char     vip_reason[24];
    bool     hide_dev_note;

    /* Network diagnostics state (Settings -> Square Test Connection) */
    NpNetDiag net_diag;

    /* PS5 Firmware string & Crash Log Viewer / Reporter */
    char         ps5_fw[32];
    char         log_buf[4096];
    char         log_status[160];
    bool         log_has_file;
    volatile int log_sending;

    /* Mods & Add-ons modal state */
    int          mod_sel;
    int          mod_cat;
    volatile int mod_busy;
    char         mod_status[160];

    /* Startup Update Notification & Mandatory Update Gate (driven by Cloudflare updates.json) */
    bool force_update_required;
    bool update_popup_open;
    volatile int force_update_busy;
    volatile int force_update_done;
    char force_update_ver[32];
    char force_update_notes[512];
    char force_update_msg[256];

    NpImage default_bg;
    NpImage logo;
} NpApp;

#endif /* NP_TYPES_H */
