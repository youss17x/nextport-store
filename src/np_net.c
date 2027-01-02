#include "np_net.h"
#include "np_gfx.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/mount.h>
extern int _fstatfs(int fd, struct statfs *buf);
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <time.h>

/* Guaranteed preloaded PS5 externs */
extern int sceNetInit(void);
extern int sceNetPoolCreate(const char *name, int size, int flags);
extern int sceKernelIsInSandbox(void);
extern const char *sceKernelGetFsSandboxRandomWord(void);
extern int sceKernelLoadStartModule(const char *path, size_t args, const void *argp, uint32_t flags, const void *opt, int *res);
extern int sceKernelDlsym(int handle, const char *symbol, void **addr);
extern int sceSysmoduleLoadModule(uint16_t id);
extern int sceSysmoduleLoadModuleInternal(uint32_t id);
extern int sceSysmoduleGetModuleHandleInternal(uint32_t id, int *handle);

/* Direct Sony PS5 SSL + HTTP2 imports (NID-resolved by dynamic linker) */
extern int sceSslInit(size_t pool_size);
extern int sceHttp2Init(int libnet_mem_id, int libssl_ctx_id, size_t pool_size, int max_concurrent);
extern int sceHttp2CreateTemplate(int ctx_id, const char *user_agent, int http_ver, int is_auto_proxy);
extern int sceHttp2SetAutoRedirect(int tmpl_id, int is_enable);
extern int sceHttp2SetConnectTimeOut(int tmpl_id, uint32_t usec);
extern int sceHttp2SetRecvTimeOut(int tmpl_id, uint32_t usec);
extern int sceHttp2CreateRequestWithURL(int tmpl_id, const char *method, const char *url, uint64_t content_len);
extern int sceHttp2AddRequestHeader(int req_id, const char *name, const char *value, uint32_t mode);
extern int sceHttp2SendRequest(int req_id, const void *post_data, size_t size);
extern int sceHttp2GetStatusCode(int req_id, int *status_code);
extern int sceHttp2GetResponseContentLength(int req_id, int *result, uint64_t *content_len);
extern int sceHttp2GetAllResponseHeaders(int req_id, char **header, size_t *header_size);
extern int sceHttp2ReadData(int req_id, void *data, size_t size);
extern int sceHttp2DeleteRequest(int req_id);
extern int sceHttp2DeleteTemplate(int tmpl_id);

#define p_ssl_init           sceSslInit
#define p_http2_init         sceHttp2Init
#define p_http2_create_tmpl  sceHttp2CreateTemplate
#define p_http2_set_redirect sceHttp2SetAutoRedirect
#define p_http2_set_conn_to  sceHttp2SetConnectTimeOut
#define p_http2_set_recv_to  sceHttp2SetRecvTimeOut
#define NP_WORKER_HOST       "nextport-dl.a-fzc17.workers.dev"
#if defined(__has_include)
#if __has_include("np_worker_key_gen.h")
#include "np_worker_key_gen.h"
#define NP_HAS_OBF_KEY 1
#endif
#endif

static void np_wipe_buf(void *p, size_t n) {
    volatile uint8_t *vp = (volatile uint8_t *)p;
    for (size_t i = 0; i < n; i++) vp[i] = 0;
}

__attribute__((noinline))
static bool np_decode_worker_key(char *out, size_t cap) {
#ifdef NP_HAS_OBF_KEY
    const volatile uint8_t *enc = k_np_wkey_enc;
    volatile size_t len = k_np_wkey_len;
    if (len == 0 || len + 1 > cap) return false;
    for (size_t i = 0; i < len; i++) {
        uint8_t mask = (uint8_t)(0x5Au ^ (uint8_t)((i * 0x2Du + 0x13u) & 0xFFu));
        out[i] = (char)(enc[i] ^ mask);
    }
    out[len] = '\0';
    return true;
#else
    (void)out; (void)cap;
    return false;
#endif
}

static char g_vip_header_val[128] = "";
static char g_device_id[40] = "";
static bool np_data_fs_safe(void);
static void ensure_dirs(void);
static bool helper_read_np_file(const char *name, char *out, size_t cap);
static bool helper_write_np_file(const char *name, const char *compact_json);

static const char *np_get_device_id(void) {
    if (g_device_id[0]) return g_device_id;
    char buf[64] = {0};
    bool loaded = false;
    if (!np_data_fs_safe()) {
        if (helper_read_np_file(".device_id", buf, sizeof(buf))) loaded = true;
    } else {
        FILE *f = fopen(NP_DATA_DIR "/.device_id", "rb");
        if (f) {
            size_t n = fread(buf, 1, sizeof(buf) - 1, f);
            fclose(f);
            buf[n] = '\0';
            loaded = (n >= 8);
        }
    }
    if (loaded) {
        size_t j = 0;
        for (size_t i = 0; buf[i] && j + 1 < sizeof(g_device_id); i++) {
            unsigned char c = (unsigned char)buf[i];
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')
                g_device_id[j++] = (char)c;
        }
        g_device_id[j] = '\0';
    }
    if (!g_device_id[0]) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        uint64_t a = ((uint64_t)ts.tv_sec * 6364136223846793005ULL) ^ ((uint64_t)ts.tv_nsec << 17) ^ ((uint64_t)(uintptr_t)&g_device_id);
        uint64_t b = a ^ ((uint64_t)getpid() * 1442695040888963407ULL) ^ 0x9E3779B97F4A7C15ULL;
        a ^= a >> 33; a *= 0xff51afd7ed558ccdULL; a ^= a >> 33;
        b ^= b >> 33; b *= 0xc4ceb9fe1a85ec53ULL; b ^= b >> 33;
        snprintf(g_device_id, sizeof(g_device_id), "PS5-%08X%08X", (unsigned)(a & 0xFFFFFFFFu), (unsigned)(b & 0xFFFFFFFFu));
        if (!np_data_fs_safe()) {
            (void)helper_write_np_file(".device_id", g_device_id);
        } else {
            ensure_dirs();
            FILE *f = fopen(NP_DATA_DIR "/.device_id", "wb");
            if (f) { fputs(g_device_id, f); fclose(f); }
        }
    }
    return g_device_id;
}

static int np_http2_create_req_auth(int tmpl_id, const char *method, const char *url, uint64_t clen) {
    int req = sceHttp2CreateRequestWithURL(tmpl_id, method, url, clen);
    if (req >= 0 && url && strstr(url, NP_WORKER_HOST) != NULL) {
        char wkey[64];
        if (np_decode_worker_key(wkey, sizeof(wkey))) {
            (void)sceHttp2AddRequestHeader(req, "X-NextPort-Key", wkey, 0);
            np_wipe_buf(wkey, sizeof(wkey));
        }
        if (g_vip_header_val[0]) {
            (void)sceHttp2AddRequestHeader(req, "X-NextPort-Vip", g_vip_header_val, 0);
            (void)sceHttp2AddRequestHeader(req, "X-NextPort-Device", np_get_device_id(), 0);
        }
    }
    return req;
}

#define p_http2_create_req   np_http2_create_req_auth
#define p_http2_add_hdr      sceHttp2AddRequestHeader
#define p_http2_send_req     sceHttp2SendRequest
#define p_http2_status       sceHttp2GetStatusCode
#define p_http2_clen         sceHttp2GetResponseContentLength
#define p_http2_read         sceHttp2ReadData
#define p_http2_del_req      sceHttp2DeleteRequest

typedef struct {
    char content_id[0x30];
    int  content_type;
    int  content_platform;
} NpAppInstallPkgInfo;

typedef struct {
    const char *uri;                /* +0x00 */
    const char *ex_uri;             /* +0x08 */
    const char *playgo_scenario_id; /* +0x10 */
    const char *content_id;         /* +0x18 */
    const char *content_name;       /* +0x20 */
    const char *icon_url;           /* +0x28 */
    uint32_t    slot;               /* +0x30 */
    uint8_t     flag;               /* +0x34 */
    uint8_t     pad[3];             /* +0x35..0x37 -> 0x38 bytes */
} NpBgftMetaInfo;

typedef struct {
    uint8_t raw[0x3000];
} NpPlayGoInfo;

typedef struct {
    void  *heap;
    size_t heapSize;
} NpBgftInitParams;

/* Direct Sony PS5 AppInstUtil imports (NID-resolved by dynamic linker after sceSysmoduleLoadModuleInternal) */
extern int sceAppInstUtilInitialize(void);
extern int sceAppInstUtilAppExists(const char *title_id, int *exists);
extern int sceAppInstUtilAppInstallPkg(const char *pkg_path, int reserved);
extern int sceAppInstUtilInstallByPackage(NpBgftMetaInfo *meta, NpAppInstallPkgInfo *pkg_info, NpPlayGoInfo *playgo);

typedef int (*fn_app_inst_init_t)(void);
typedef int (*fn_app_exists_t)(const char *title_id, int *exists);
typedef int (*fn_app_install_pkg_t)(const char *pkg_path, int reserved);
typedef int (*fn_install_by_pkg_t)(NpBgftMetaInfo *meta, NpAppInstallPkgInfo *pkg_info, NpPlayGoInfo *playgo);
typedef int (*fn_bgft_init_t)(NpBgftInitParams *params);
typedef int (*fn_bgft_term_t)(void);
typedef int (*fn_bgft_start_task_t)(int task_id);

static fn_app_exists_t      g_fn_app_exists = NULL;
static fn_app_install_pkg_t g_fn_app_install_pkg = NULL;
static fn_install_by_pkg_t  g_fn_install_by_pkg = NULL;
static NpPlayGoInfo         g_playgo_info;

static fn_bgft_init_t       g_fn_bgft_init = NULL;
static fn_bgft_term_t       g_fn_bgft_term = NULL;
static void                *g_fn_bgft_reg_storage = NULL;
static void                *g_fn_bgft_reg_task = NULL;
static fn_bgft_start_task_t g_fn_bgft_start_task = NULL;
static void                *g_bgft_heap = NULL;

static int g_net_pool = -1;
static int g_ssl_ctx  = -1;
static int g_http_ctx = -1;
static int g_tmpl_id  = -1;
static bool g_http2_ready = false;

static int  g_data_fs_safe = -1; /* -1=unchecked, 0=sandbox/tmpfs (DO NOT WRITE), 1=real /data */

static bool np_data_fs_safe(void) {
    if (g_data_fs_safe == 1) return true;
    /* Never write to /data when it points to the tiny PS5 sandbox tmpfs!
     * Filling sandbox tmpfs causes CE-105733-9 for ALL apps on the PS5.
     * Note: after helper JAILBREAK (rootvnode swap), sceKernelIsInSandbox()
     * may still return 1 even though /data is real UFS/nullfs, so check
     * _fstatfs("/data") directly (tmpfs vs real >256 MB SSD). */
    int dfd = open("/data", O_RDONLY);
    if (dfd < 0) {
        g_data_fs_safe = 0;
        return false;
    }
    struct statfs sf;
    memset(&sf, 0, sizeof(sf));
    int ok = (_fstatfs(dfd, &sf) == 0 && sf.f_bsize > 0);
    close(dfd);
    if (!ok) {
        g_data_fs_safe = 0;
        return false;
    }
    if (strcmp(sf.f_fstypename, "tmpfs") == 0) {
        g_data_fs_safe = 0;
        return false;
    }
    uint64_t total_mb = ((uint64_t)sf.f_blocks * (uint64_t)sf.f_bsize) / (1024ULL * 1024ULL);
    if (total_mb < 256) {
        g_data_fs_safe = 0;
        return false;
    }
    g_data_fs_safe = 1;
    return true;
}

static void ensure_dirs(void) {
    if (!np_data_fs_safe()) return;
    mkdir("/data", 0777);
    mkdir(NP_DATA_DIR, 0777);
    mkdir(NP_DATA_DIR "/cache", 0777);
    mkdir(NP_PKG_DIR, 0777);
}

static int load_sysmod_handle(uint16_t id, const char *sprx_path) {
    (void)sceSysmoduleLoadModule(id);
    (void)sceSysmoduleLoadModuleInternal(0x80000000u | (uint32_t)id);
    int h = -1;
    if (sceSysmoduleGetModuleHandleInternal(0x80000000u | (uint32_t)id, &h) == 0 && h >= 0)
        return h;
    if (sceSysmoduleGetModuleHandleInternal(id, &h) == 0 && h >= 0)
        return h;
    if (sprx_path) {
        h = sceKernelLoadStartModule(sprx_path, 0, NULL, 0, NULL, NULL);
        if (h >= 0) return h;
    }
    return -1;
}

static int  g_in_sandbox = -1;
static char g_sandbox_word[64] = {0};

#define NP_BGFT_HELPER_PORT 12840
#define NP_ELFLDR_PORT      9021

static int  g_helper_ready = 0;
static int  g_helper_deploy_rc = -1;
static int  g_self_jb_ok = 0;

static bool tcp_send_recv_timeout(uint16_t port, const char *req, size_t req_len, char *resp, size_t resp_cap, int timeout_sec);
static bool tcp_send_recv(uint16_t port, const char *req, size_t req_len, char *resp, size_t resp_cap);

static bool np_bgft_helper_ping(void) {
    char resp[64];
    if (!tcp_send_recv(NP_BGFT_HELPER_PORT, "PING\n", 5, resp, sizeof(resp)))
        return false;
    return strstr(resp, "PONG") != NULL;
}

static bool np_bgft_helper_ping_v3(void) {
    char resp[64];
    if (!tcp_send_recv(NP_BGFT_HELPER_PORT, "PING\n", 5, resp, sizeof(resp)))
        return false;
    if (strstr(resp, "PONG v27") != NULL) return true;
    if (strstr(resp, "PONG v") != NULL) {
        /* Older resident helper (v2-v26) supports QUIT — cleanly reload v27 in RAM without PS5 reboot! */
        char qresp[32];
        (void)tcp_send_recv(NP_BGFT_HELPER_PORT, "QUIT\n", 5, qresp, sizeof(qresp));
        usleep(250000);
        return false;
    }
    /* Very old helper (v1.0.9 or earlier without QUIT): keep using it so we don't break anything */
    return strstr(resp, "PONG") != NULL;
}

static bool np_bgft_helper_deploy_via_elfldr(void) {
    const char *paths[2] = {
        "/app0/assets/np_bgft_helper.elf",
        "/data/homebrew/PPSA13099/assets/np_bgft_helper.elf"
    };
    FILE *f = NULL;
    for (int i = 0; i < 2; i++) {
        f = fopen(paths[i], "rb");
        if (f) break;
    }
    if (!f) {
        g_helper_deploy_rc = -2;
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 64 || sz > 2 * 1024 * 1024) {
        fclose(f);
        g_helper_deploy_rc = -3;
        return false;
    }
    uint8_t *elf = (uint8_t *)malloc((size_t)sz);
    if (!elf) {
        fclose(f);
        g_helper_deploy_rc = -4;
        return false;
    }
    size_t rn = fread(elf, 1, (size_t)sz, f);
    fclose(f);
    if (rn != (size_t)sz) {
        free(elf);
        g_helper_deploy_rc = -5;
        return false;
    }

    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        free(elf);
        g_helper_deploy_rc = -6;
        return false;
    }
    struct timeval tv = { 3, 0 };
    (void)setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(NP_ELFLDR_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(s);
        free(elf);
        g_helper_deploy_rc = -7;
        return false;
    }

    size_t sent = 0;
    while (sent < (size_t)sz) {
        ssize_t n = send(s, elf + sent, (size_t)sz - sent, 0);
        if (n <= 0) {
            close(s);
            free(elf);
            g_helper_deploy_rc = -8;
            return false;
        }
        sent += (size_t)n;
    }
    (void)shutdown(s, SHUT_WR);
    close(s);
    free(elf);
    g_helper_deploy_rc = 0;

    for (int ms = 0; ms < 2000; ms += 100) {
        usleep(100000);
        if (np_bgft_helper_ping()) return true;
    }
    g_helper_deploy_rc = -9;
    return false;
}

static bool np_bgft_helper_ensure_started(void) {
    if (np_bgft_helper_ping_v3()) {
        g_helper_ready = 1;
        return true;
    }
    if (np_bgft_helper_deploy_via_elfldr()) {
        g_helper_ready = 1;
        return true;
    }
    if (np_bgft_helper_ping()) {
        g_helper_ready = 1;
        return true;
    }
    g_helper_ready = 0;
    return false;
}

static void sanitize_pipe_field(const char *src, char *dst, size_t cap) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 1 < cap; i++) {
        char c = src[i];
        if (c == '|' || c == '\r' || c == '\n') c = ' ';
        dst[j++] = c;
    }
    dst[j] = '\0';
}

static char g_last_bgft_tid[32];
static char g_last_bgft_cid[64];
static bool helper_read_np_file(const char *name, char *out, size_t cap);
static bool helper_write_np_file(const char *name, const char *compact_json);

static bool np_bgft_helper_install_url(const char *url, const char *title, const char *icon_url,
                                       char *err_buf, size_t err_cap) {
    if (!np_bgft_helper_ensure_started()) return false;
    char s_url[1024], s_title[256], s_icon[1024];
    sanitize_pipe_field(url, s_url, sizeof(s_url));
    sanitize_pipe_field(title && title[0] ? title : "NextPort Game", s_title, sizeof(s_title));
    sanitize_pipe_field(icon_url ? icon_url : "", s_icon, sizeof(s_icon));

    char req[2560];
    int rlen = snprintf(req, sizeof(req), "URL|%s|%s|%s\n", s_url, s_title, s_icon);
    if (rlen <= 0 || (size_t)rlen >= sizeof(req)) return false;

    char resp[192];
    if (!tcp_send_recv_timeout(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp), 30))
        return false;
    if (strncmp(resp, "OK", 2) == 0) {
        char rc_tok[32] = {0}, cid_tok[64] = {0};
        if (sscanf(resp + 2, "%31s %63s", rc_tok, cid_tok) == 2 && cid_tok[0]) {
            strncpy(g_last_bgft_cid, cid_tok, sizeof(g_last_bgft_cid) - 1);
            g_last_bgft_cid[sizeof(g_last_bgft_cid) - 1] = '\0';
        }
        return true;
    }
    if (err_buf && err_cap) {
        snprintf(err_buf, err_cap, "BGFT Helper: %s", resp);
    }
    return false;
}

static bool __attribute__((unused)) np_bgft_helper_install_pkg(const char *pkg_path, char *err_buf, size_t err_cap) {
    if (!pkg_path || !*pkg_path) return false;
    if (!np_bgft_helper_ensure_started()) return false;
    char s_path[512];
    sanitize_pipe_field(pkg_path, s_path, sizeof(s_path));

    char req[640];
    int rlen = snprintf(req, sizeof(req), "PKG|%s\n", s_path);
    if (rlen <= 0 || (size_t)rlen >= sizeof(req)) return false;

    char resp[128];
    if (!tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp)))
        return false;
    if (strncmp(resp, "OK", 2) == 0) return true;
    if (err_buf && err_cap) {
        snprintf(err_buf, err_cap, "BGFT Helper: %s", resp);
    }
    return false;
}

static int g_appinst_mod = -1;
static int g_appinst_sys_rc = -1;
static int g_appinst_init_rc = -1;
static char g_appinst_src[96] = "none";

static int g_bgft_mod = -1;
static int g_bgft_sys_rc = -1;
static int g_bgft_init_rc = -1;
static int g_bgft_dlsym_int_rc = -1;
static int g_bgft_dlsym_svc_rc = -1;
static int g_bgft_dlsym_pub_rc = -1;
static int g_bgft_dlsym_reg_rc = -1;
static int g_bgft_dlsym_start_rc = -1;
static char g_bgft_src[96] = "none";

static void probe_sandbox_env(void) {
    g_in_sandbox = sceKernelIsInSandbox();
    const char *rw = sceKernelGetFsSandboxRandomWord();
    if (rw && rw[0]) {
        strncpy(g_sandbox_word, rw, sizeof(g_sandbox_word) - 1);
        g_sandbox_word[sizeof(g_sandbox_word) - 1] = '\0';
    } else {
        strcpy(g_sandbox_word, "<none>");
    }
}

static bool np_bgft_helper_jailbreak_self(void) {
    if (geteuid() == 0) {
        g_self_jb_ok = 1;
        return true;
    }
    if (!np_bgft_helper_ensure_started()) return false;
    /* Clone private ucred before kernel helper modifies it. */
    (void)seteuid(geteuid());

    char req[64];
    int rlen = snprintf(req, sizeof(req), "JAILBREAK|%d\n", (int)getpid());
    if (rlen <= 0 || (size_t)rlen >= sizeof(req)) return false;

    char resp[128];
    if (!tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp)))
        return false;
    g_self_jb_ok = (strncmp(resp, "OK", 2) == 0) ? 1 : 0;
    return g_self_jb_ok != 0;
}

#if 0
static void init_optional_appinst(void) {
    /* SCE_SYSMODULE_INTERNAL_APPINSTUTIL = 0x80000014 */
    g_appinst_sys_rc = sceSysmoduleLoadModuleInternal(0x80000014u);
    int mod = -1;
    if (sceSysmoduleGetModuleHandleInternal(0x80000014u, &mod) == 0 && mod >= 0) {
        strcpy(g_appinst_src, "sysmodule_internal");
    } else {
        mod = -1;
        if (g_sandbox_word[0] && g_sandbox_word[0] != '<') {
            char sb_path[160];
            snprintf(sb_path, sizeof(sb_path), "/%s/common/lib/libSceAppInstUtil.sprx", g_sandbox_word);
            mod = sceKernelLoadStartModule(sb_path, 0, NULL, 0, NULL, NULL);
            if (mod >= 0) snprintf(g_appinst_src, sizeof(g_appinst_src), "sandbox_common");
        }
        if (mod < 0) {
            mod = sceKernelLoadStartModule("libSceAppInstUtil.sprx", 0, NULL, 0, NULL, NULL);
            if (mod >= 0) strcpy(g_appinst_src, "bare_name");
        }
        if (mod < 0) {
            mod = sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx", 0, NULL, 0, NULL, NULL);
            if (mod >= 0) strcpy(g_appinst_src, "system_common");
        }
    }
    g_appinst_mod = mod;
    if (mod >= 0) {
        g_appinst_init_rc = sceAppInstUtilInitialize();
        if (g_appinst_init_rc == 0) {
            g_fn_app_exists      = sceAppInstUtilAppExists;
            g_fn_app_install_pkg = sceAppInstUtilAppInstallPkg;
            g_fn_install_by_pkg  = sceAppInstUtilInstallByPackage;
        }
    }
}

static void init_optional_bgft(void) {
    /* SCE_SYSMODULE_INTERNAL_BGFT = 0x8000002A */
    g_bgft_sys_rc = sceSysmoduleLoadModuleInternal(0x8000002Au);
    int mod = -1;
    if (sceSysmoduleGetModuleHandleInternal(0x8000002Au, &mod) == 0 && mod >= 0) {
        strcpy(g_bgft_src, "sysmodule_internal");
    } else {
        mod = -1;
        if (g_sandbox_word[0] && g_sandbox_word[0] != '<') {
            char sb_path[160];
            snprintf(sb_path, sizeof(sb_path), "/%s/common/lib/libSceBgft.sprx", g_sandbox_word);
            mod = sceKernelLoadStartModule(sb_path, 0, NULL, 0, NULL, NULL);
            if (mod >= 0) snprintf(g_bgft_src, sizeof(g_bgft_src), "sandbox_common");
        }
        if (mod < 0) {
            mod = sceKernelLoadStartModule("libSceBgft.sprx", 0, NULL, 0, NULL, NULL);
            if (mod >= 0) strcpy(g_bgft_src, "bare_name");
        }
        if (mod < 0) {
            mod = sceKernelLoadStartModule("/system/common/lib/libSceBgft.sprx", 0, NULL, 0, NULL, NULL);
            if (mod >= 0) strcpy(g_bgft_src, "system_common");
        }
    }
    g_bgft_mod = mod;
    if (mod >= 0) {
        g_bgft_dlsym_int_rc = sceKernelDlsym(mod, "sceBgftServiceIntInit", (void **)&g_fn_bgft_init);
        if (g_bgft_dlsym_int_rc != 0 || !g_fn_bgft_init) {
            g_bgft_dlsym_svc_rc = sceKernelDlsym(mod, "sceBgftServiceInit", (void **)&g_fn_bgft_init);
        }
        if (!g_fn_bgft_init) {
            g_bgft_dlsym_pub_rc = sceKernelDlsym(mod, "sceBgftInitialize", (void **)&g_fn_bgft_init);
        }
        (void)sceKernelDlsym(mod, "sceBgftServiceIntTerm", (void **)&g_fn_bgft_term);
        g_bgft_dlsym_reg_rc = sceKernelDlsym(mod, "sceBgftServiceIntDownloadRegisterTaskByStorageEx", &g_fn_bgft_reg_storage);
        if (!g_fn_bgft_reg_storage) {
            (void)sceKernelDlsym(mod, "sceBgftDownloadRegisterTaskByStorageEx", &g_fn_bgft_reg_storage);
        }
        (void)sceKernelDlsym(mod, "sceBgftServiceIntDownloadRegisterTask", &g_fn_bgft_reg_task);
        g_bgft_dlsym_start_rc = sceKernelDlsym(mod, "sceBgftServiceDownloadStartTask", (void **)&g_fn_bgft_start_task);
        if (!g_fn_bgft_start_task) {
            (void)sceKernelDlsym(mod, "sceBgftDownloadStartTask", (void **)&g_fn_bgft_start_task);
        }

        if (g_fn_bgft_init) {
            if (!g_bgft_heap) g_bgft_heap = malloc(1 * 1024 * 1024);
            if (g_bgft_heap) {
                NpBgftInitParams params;
                params.heap = g_bgft_heap;
                params.heapSize = 1 * 1024 * 1024;
                g_bgft_init_rc = g_fn_bgft_init(&params);
            }
        }
    }
}
#endif

bool np_net_init(void) {
    /* Load PS5 SSL/HTTP2 sysmodules BEFORE unsandboxing rootvnode,
     * otherwise sceSysmoduleLoadModule returns 0x80020063 and SSL CA certs fail to load. */
    (void)sceNetInit();
    g_net_pool = sceNetPoolCreate("nextport", 8 * 1024 * 1024, 0);
    if (g_net_pool < 0) g_net_pool = sceNetPoolCreate("nextport", 4 * 1024 * 1024, 0);
    if (g_net_pool < 0) return false;

    (void)load_sysmod_handle(0x000B, "/system/common/lib/libSceSsl.sprx");
    (void)load_sysmod_handle(0x008C, "/system/common/lib/libSceHttp2.sprx");

    /* Skip foreground libSceAppInstUtil/BGFT probe when background helper is active
     * so ShadowMount+ never shows a non-fatal rtld "Loadability error libSceAppInstUtil.sprx 13" toast! */
    if (np_bgft_helper_ensure_started()) {
        strcpy(g_appinst_src, "helper_elf");
        strcpy(g_bgft_src, "helper_elf");
    } else {
        /* Never load privileged libSceAppInstUtil / libSceBgft inside a sandboxed app:
         * on FW 13.xx+ that causes an immediate CE-108255-1 crash if elfldr isn't running! */
        strcpy(g_appinst_src, "no_helper");
        strcpy(g_bgft_src, "no_helper");
    }

    g_ssl_ctx = p_ssl_init(4 * 1024 * 1024);
    if (g_ssl_ctx < 0) g_ssl_ctx = p_ssl_init(2 * 1024 * 1024);
    if (g_ssl_ctx >= 0) {
        g_http_ctx = p_http2_init(g_net_pool, g_ssl_ctx, 8 * 1024 * 1024, 24);
        if (g_http_ctx < 0) g_http_ctx = p_http2_init(g_net_pool, g_ssl_ctx, 4 * 1024 * 1024, 16);
        if (g_http_ctx >= 0) {
            g_tmpl_id = p_http2_create_tmpl(g_http_ctx, "Mozilla/5.0 (PlayStation 5) NextPortStore/1.0", 3, 1);
            if (g_tmpl_id >= 0) {
                (void)p_http2_set_redirect(g_tmpl_id, 1);
                (void)p_http2_set_conn_to(g_tmpl_id, 15000000u);
                (void)p_http2_set_recv_to(g_tmpl_id, 30000000u);
                g_http2_ready = true;
            }
        }
    }

    /* Now unsandbox onto real /data SSD so config/favorites/cache write safely (never tmpfs). */
    (void)np_bgft_helper_jailbreak_self();
    probe_sandbox_env();
    g_data_fs_safe = -1;
    ensure_dirs();

    FILE *lf = np_data_fs_safe() ? fopen(NP_DATA_DIR "/net.log", "wb") : NULL;
    if (lf) {
        fprintf(lf,
                "pool=%d ssl_ctx=%d http_ctx=%d tmpl=%d ready=%d\n"
                "sandbox=%d word=%s uid=%u euid=%u pid=%d\n"
                "helper:  ready=%d deploy_rc=%d port=%d self_jb=%d\n"
                "appinst: src=%s sys_rc=0x%08x mod=0x%08x init_rc=0x%08x exists=%d install_pkg=%d install_by_pkg=%d\n"
                "bgft:    src=%s sys_rc=0x%08x mod=0x%08x init_rc=0x%08x init=%d term=%d reg_storage=%d reg_task=%d start=%d\n"
                "bgft_sym: int=0x%08x svc=0x%08x pub=0x%08x reg=0x%08x start=0x%08x\n",
                g_net_pool, g_ssl_ctx, g_http_ctx, g_tmpl_id, g_http2_ready ? 1 : 0,
                g_in_sandbox, g_sandbox_word, (unsigned)getuid(), (unsigned)geteuid(), (int)getpid(),
                g_helper_ready, g_helper_deploy_rc, NP_BGFT_HELPER_PORT, g_self_jb_ok,
                g_appinst_src, (unsigned)g_appinst_sys_rc, (unsigned)g_appinst_mod, (unsigned)g_appinst_init_rc,
                g_fn_app_exists ? 1 : 0, g_fn_app_install_pkg ? 1 : 0, g_fn_install_by_pkg ? 1 : 0,
                g_bgft_src, (unsigned)g_bgft_sys_rc, (unsigned)g_bgft_mod, (unsigned)g_bgft_init_rc,
                g_fn_bgft_init ? 1 : 0, g_fn_bgft_term ? 1 : 0,
                g_fn_bgft_reg_storage ? 1 : 0, g_fn_bgft_reg_task ? 1 : 0, g_fn_bgft_start_task ? 1 : 0,
                (unsigned)g_bgft_dlsym_int_rc, (unsigned)g_bgft_dlsym_svc_rc, (unsigned)g_bgft_dlsym_pub_rc,
                (unsigned)g_bgft_dlsym_reg_rc, (unsigned)g_bgft_dlsym_start_rc);
        fclose(lf);
    }
    return true;
}

/* Generic HTTP2 request (GET/POST + optional header + optional body) */
static bool http2_req_mem(const char *method, const char *url,
                          const char *hdr_name, const char *hdr_val,
                          const void *post_data, size_t post_len,
                          uint8_t **out_buf, size_t *out_len, int *out_status) {
    if (!g_http2_ready || !url || !*url) return false;
    int req = p_http2_create_req(g_tmpl_id, method, url, (uint64_t)post_len);
    if (req < 0) return false;

    if (hdr_name && hdr_val && p_http2_add_hdr) {
        (void)p_http2_add_hdr(req, hdr_name, hdr_val, 0);
    }
    if (p_http2_send_req(req, post_data, post_len) < 0) {
        p_http2_del_req(req);
        return false;
    }

    int status = 0;
    if (p_http2_status(req, &status) < 0) {
        p_http2_del_req(req);
        return false;
    }
    if (out_status) *out_status = status;
    if (status < 200 || status >= 300) {
        p_http2_del_req(req);
        return false;
    }

    size_t cap = 64 * 1024;
    size_t len = 0;
    uint8_t *buf = (uint8_t *)malloc(cap + 1);
    if (!buf) { p_http2_del_req(req); return false; }

    uint8_t chunk[16384];
    for (;;) {
        int n = p_http2_read(req, chunk, sizeof(chunk));
        if (n < 0) { free(buf); p_http2_del_req(req); return false; }
        if (n == 0) break;
        if (len + (size_t)n > cap) {
            size_t ncap = cap * 2;
            while (ncap < len + (size_t)n) ncap *= 2;
            if (ncap > 16 * 1024 * 1024) { free(buf); p_http2_del_req(req); return false; }
            uint8_t *nb = (uint8_t *)realloc(buf, ncap + 1);
            if (!nb) { free(buf); p_http2_del_req(req); return false; }
            buf = nb; cap = ncap;
        }
        memcpy(buf + len, chunk, (size_t)n);
        len += (size_t)n;
    }
    buf[len] = '\0';
    p_http2_del_req(req);
    *out_buf = buf;
    *out_len = len;
    return true;
}

bool np_http_get_mem(const char *url, uint8_t **out_buf, size_t *out_len, int *out_status) {
    return http2_req_mem("GET", url, NULL, NULL, NULL, 0, out_buf, out_len, out_status);
}

static pthread_mutex_t g_mod_prog_lock = PTHREAD_MUTEX_INITIALIZER;
static NpModProgress   g_mod_prog = { 0, 0, 0, 0 };

void np_get_mod_progress(NpModProgress *out) {
    if (!out) return;
    pthread_mutex_lock(&g_mod_prog_lock);
    *out = g_mod_prog;
    pthread_mutex_unlock(&g_mod_prog_lock);
}

static NpDownloadState *g_hb_dl_sink = NULL;

void np_set_hb_dl_sink(NpDownloadState *dl) {
    g_hb_dl_sink = dl;
}

static void mod_prog_set(int phase, uint64_t dl, uint64_t total, uint32_t kbps) {
    pthread_mutex_lock(&g_mod_prog_lock);
    g_mod_prog.phase = phase;
    g_mod_prog.downloaded = dl;
    g_mod_prog.total = total;
    g_mod_prog.speed_kbps = kbps;
    pthread_mutex_unlock(&g_mod_prog_lock);
    NpDownloadState *sink = g_hb_dl_sink;
    if (sink && phase > 0) {
        sink->downloaded = dl;
        if (total > 0) sink->total = total;
        sink->speed_mbps = (double)kbps / 1024.0;
    }
}

static long long monotonic_ms_now(void);

/* Ultra-fast local TCP downloader from np_bgft_helper's 8-connection parallel mbedTLS Range proxy (127.0.0.1:12841).
 * Achieves the exact same 8x parallel turbo speed as BGFT PKG downloads! */
static bool local_http_download_to_file(const char *local_url, const char *dest_path,
                                        int *out_status, uint64_t *out_bytes) {
    if (!local_url || strncmp(local_url, "http://127.0.0.1:", 17) != 0 || !dest_path) return false;
    int port = atoi(local_url + 17);
    const char *path = strchr(local_url + 17, '/');
    if (port <= 0 || !path) return false;

    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return false;
    int rcvbuf = 2 * 1024 * 1024;
    (void)setsockopt(s, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    struct timeval tv = { 60, 0 };
    (void)setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(s);
        return false;
    }

    char req[512];
    int rlen = snprintf(req, sizeof(req),
                        "GET %s HTTP/1.1\r\n"
                        "Host: 127.0.0.1:%d\r\n"
                        "Connection: close\r\n\r\n",
                        path, port);
    if (rlen <= 0 || send(s, req, (size_t)rlen, 0) != rlen) {
        close(s);
        return false;
    }

    char hbuf[4096];
    size_t hgot = 0;
    char *hend = NULL;
    while (hgot + 1 < sizeof(hbuf)) {
        ssize_t n = recv(s, hbuf + hgot, sizeof(hbuf) - 1 - hgot, 0);
        if (n <= 0) break;
        hgot += (size_t)n;
        hbuf[hgot] = '\0';
        hend = strstr(hbuf, "\r\n\r\n");
        if (hend) break;
    }
    if (!hend) { close(s); return false; }

    int status = 0;
    const char *sp = strchr(hbuf, ' ');
    if (sp) status = atoi(sp + 1);
    if (out_status) *out_status = status;
    if (status < 200 || status >= 300) { close(s); return false; }

    uint64_t known_total = 0;
    const char *cl = hbuf;
    while (cl < hend) {
        if (strncasecmp(cl, "Content-Length:", 15) == 0) {
            known_total = strtoull(cl + 15, NULL, 10);
            break;
        }
        const char *nl = strchr(cl, '\n');
        if (!nl || nl >= hend) break;
        cl = nl + 1;
    }

    int fd = open(dest_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) { close(s); return false; }

    /* Raw 1 MB write() buffer eliminates PS5 UFS stdio 4 KB syscall choke after 1 GB! */
    const size_t WBUF_SZ = 1024 * 1024;
    uint8_t *wbuf = (uint8_t *)malloc(WBUF_SZ);
    if (!wbuf) { close(fd); unlink(dest_path); close(s); return false; }
    size_t woff = 0;

    uint64_t total = 0;
    bool ok = true;
    size_t body_off = (size_t)((hend + 4) - hbuf);
    if (hgot > body_off) {
        size_t extra = hgot - body_off;
        memcpy(wbuf, hbuf + body_off, extra);
        woff = extra;
        total += (uint64_t)extra;
    }

    long long t_last = monotonic_ms_now();
    uint64_t b_last = total;
    uint64_t evict_off = 0;
    uint32_t cur_kbps = 0;
    mod_prog_set(1, total, known_total, 0);

    while (ok) {
        if (woff >= WBUF_SZ) {
            size_t pos = 0;
            while (pos < woff) {
                ssize_t wn = write(fd, wbuf + pos, woff - pos);
                if (wn <= 0) { ok = false; break; }
                pos += (size_t)wn;
            }
            woff = 0;
            if (!ok) break;
            if (total - evict_off >= (64ULL * 1024ULL * 1024ULL)) {
                (void)fsync(fd);
                evict_off = total;
            }
        }
        ssize_t n = recv(s, wbuf + woff, WBUF_SZ - woff, 0);
        if (n < 0) { ok = false; break; }
        if (n == 0) break;
        woff += (size_t)n;
        total += (uint64_t)n;
        long long now_ms = monotonic_ms_now();
        if (now_ms - t_last >= 500) {
            long long dt = now_ms - t_last;
            uint64_t db = total - b_last;
            uint32_t inst = (uint32_t)((db * 1000ULL) / ((uint64_t)dt * 1024ULL));
            cur_kbps = cur_kbps ? (uint32_t)((cur_kbps * 3u + inst) / 4u) : inst;
            t_last = now_ms;
            b_last = total;
            mod_prog_set(1, total, known_total, cur_kbps);
        }
    }
    if (ok && woff > 0) {
        size_t pos = 0;
        while (pos < woff) {
            ssize_t wn = write(fd, wbuf + pos, woff - pos);
            if (wn <= 0) { ok = false; break; }
            pos += (size_t)wn;
        }
    }
    free(wbuf);
    close(fd);
    close(s);

    if (!ok || (known_total > 0 && total < known_total)) {
        unlink(dest_path);
        mod_prog_set(0, 0, 0, 0);
        return false;
    }
    mod_prog_set(1, total, known_total ? known_total : total, cur_kbps);
    if (out_bytes) *out_bytes = total;
    return true;
}

/* Zero-RAM streaming HTTPS download straight to disk (supports multi-GB Add-ons like 2GB+ shader caches) */
static bool http2_download_to_file(const char *url, const char *dest_path,
                                   uint64_t known_total,
                                   int *out_status, uint64_t *out_bytes) {
    if (!g_http2_ready || !url || !*url || !dest_path || !*dest_path) return false;
    int req = p_http2_create_req(g_tmpl_id, "GET", url, 0);
    if (req < 0) return false;

    if (p_http2_send_req(req, NULL, 0) < 0) {
        p_http2_del_req(req);
        return false;
    }

    int status = 0;
    if (p_http2_status(req, &status) < 0) {
        p_http2_del_req(req);
        return false;
    }
    if (out_status) *out_status = status;
    if (status < 200 || status >= 300) {
        p_http2_del_req(req);
        return false;
    }

    FILE *fp = fopen(dest_path, "wb");
    if (!fp) {
        p_http2_del_req(req);
        return false;
    }

    uint8_t *chunk = (uint8_t *)malloc(131072); /* 128 KB streaming buffer -> zero heap pressure even for 10+ GB Add-ons */
    if (!chunk) {
        fclose(fp);
        unlink(dest_path);
        p_http2_del_req(req);
        return false;
    }
    uint64_t total = 0;
    bool ok = true;
    long long t_last = monotonic_ms_now();
    uint64_t b_last = 0;
    uint32_t cur_kbps = 0;
    mod_prog_set(1, 0, known_total, 0);
    for (;;) {
        int n = p_http2_read(req, chunk, 131072);
        if (n < 0) { ok = false; break; }
        if (n == 0) break;
        if (fwrite(chunk, 1, (size_t)n, fp) != (size_t)n) { ok = false; break; }
        total += (uint64_t)n;
        long long now_ms = monotonic_ms_now();
        if (now_ms - t_last >= 250) {
            long long dt = now_ms - t_last;
            uint64_t db = total - b_last;
            cur_kbps = (uint32_t)((db * 1000ULL) / ((uint64_t)dt * 1024ULL));
            t_last = now_ms;
            b_last = total;
            mod_prog_set(1, total, known_total, cur_kbps);
        }
    }
    free(chunk);
    fclose(fp);
    p_http2_del_req(req);
    if (!ok) {
        unlink(dest_path);
        mod_prog_set(0, 0, 0, 0);
        return false;
    }
    mod_prog_set(1, total, known_total ? known_total : total, cur_kbps);
    if (out_bytes) *out_bytes = total;
    return true;
}

/* --- Minimal robust JSON field extractors --- */
static const char *skip_ws(const char *p) {
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static const char *parse_json_str(const char *p, char *out, size_t cap) {
    p = skip_ws(p);
    if (!p || *p != '"') return NULL;
    p++;
    size_t i = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
                /* Map \u2022 bullet to ASCII '|' */
                if (strncmp(p + 1, "2022", 4) == 0 && i + 1 < cap) out[i++] = '|';
                p += 4;
            } else {
                char c = *p;
                if (c == 'n') c = '\n';
                else if (c == 't') c = ' ';
                if (i + 1 < cap) out[i++] = c;
            }
        } else {
            if (i + 1 < cap) out[i++] = *p;
        }
        p++;
    }
    out[i] = '\0';
    return (*p == '"') ? p + 1 : p;
}

static bool json_get_str(const char *obj_start, const char *obj_end, const char *key, char *out, size_t cap) {
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t pat_len = strlen(pat);
    const char *p = obj_start;
    while (p && p < obj_end) {
        const char *hit = strstr(p, pat);
        if (!hit || hit >= obj_end) return false;
        const char *after = skip_ws(hit + pat_len);
        if (after < obj_end && *after == ':') {
            return parse_json_str(after + 1, out, cap) != NULL;
        }
        p = hit + pat_len;
    }
    return false;
}

static uint64_t json_get_u64(const char *obj_start, const char *obj_end, const char *key) {
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t pat_len = strlen(pat);
    const char *p = obj_start;
    while (p && p < obj_end) {
        const char *hit = strstr(p, pat);
        if (!hit || hit >= obj_end) return 0;
        const char *after = skip_ws(hit + pat_len);
        if (after < obj_end && *after == ':') {
            after = skip_ws(after + 1);
            return strtoull(after, NULL, 10);
        }
        p = hit + pat_len;
    }
    return 0;
}

/* =========================================================================
 * Universal Online PKG Host Auto-Resolver
 * Supports: Gofile, Pixeldrain, MediaFire, HuggingFace, Dropbox, Direct URLs
 * ========================================================================= */
static bool np_resolve_pkg_url(const char *raw_url, char *out_url, size_t out_cap,
                               char *out_cookie, size_t cookie_cap) {
    if (!raw_url || !*raw_url) return false;
    out_cookie[0] = '\0';
    strncpy(out_url, raw_url, out_cap - 1);
    out_url[out_cap - 1] = '\0';

    /* 1. HuggingFace /blob/ -> /resolve/ auto-fix */
    const char *hf = strstr(raw_url, "huggingface.co/");
    const char *blob = hf ? strstr(hf, "/blob/") : NULL;
    if (blob) {
        size_t pre = (size_t)(blob - raw_url);
        snprintf(out_url, out_cap, "%.*s/resolve/%s", (int)pre, raw_url, blob + 6);
        return true;
    }

    /* 2. Pixeldrain https://pixeldrain.com/u/<ID> -> direct API download */
    const char *pd = strstr(raw_url, "pixeldrain.com/u/");
    if (pd) {
        const char *id = pd + strlen("pixeldrain.com/u/");
        char clean_id[64];
        size_t i = 0;
        while (id[i] && id[i] != '?' && id[i] != '/' && i + 1 < sizeof(clean_id)) {
            clean_id[i] = id[i];
            i++;
        }
        clean_id[i] = '\0';
        snprintf(out_url, out_cap, "https://pixeldrain.com/api/file/%s?download", clean_id);
        return true;
    }

    /* 3. Dropbox dl=0 -> dl=1 */
    if (strstr(raw_url, "dropbox.com/")) {
        char *dl0 = strstr(out_url, "dl=0");
        if (dl0) dl0[3] = '1';
        return true;
    }

    /* 4. MediaFire https://www.mediafire.com/file/... -> scrape direct download link */
    if (strstr(raw_url, "mediafire.com/file/")) {
        uint8_t *html = NULL;
        size_t hlen = 0;
        if (np_http_get_mem(raw_url, &html, &hlen, NULL) && html) {
            const char *p = strstr((const char *)html, "https://download");
            if (p) {
                size_t i = 0;
                while (p[i] && p[i] != '"' && p[i] != '\'' && p[i] != ' ' && i + 1 < out_cap) {
                    out_url[i] = p[i];
                    i++;
                }
                out_url[i] = '\0';
                free(html);
                return strstr(out_url, "mediafire.com") != NULL;
            }
            free(html);
        }
        return false;
    }

    /* 5. Gofile https://gofile.io/d/<CODE> -> API guest token + direct link + Cookie */
    const char *gf = strstr(raw_url, "gofile.io/d/");
    if (gf) {
        const char *code = gf + strlen("gofile.io/d/");
        char clean_code[64];
        size_t i = 0;
        while (code[i] && code[i] != '?' && code[i] != '/' && i + 1 < sizeof(clean_code)) {
            clean_code[i] = code[i];
            i++;
        }
        clean_code[i] = '\0';

        /* Step A: Create guest account token */
        uint8_t *acc_buf = NULL;
        size_t acc_len = 0;
        char token[128] = {0};
        if (!http2_req_mem("POST", "https://api.gofile.io/accounts",
                           "Content-Type", "application/json", "{}", 2,
                           &acc_buf, &acc_len, NULL) || !acc_buf) {
            return false;
        }
        bool got_tok = json_get_str((const char *)acc_buf, (const char *)acc_buf + acc_len,
                                    "token", token, sizeof(token));
        free(acc_buf);
        if (!got_tok || !token[0]) return false;

        /* Step B: Fetch folder contents with Bearer token */
        char api_url[256];
        snprintf(api_url, sizeof(api_url), "https://api.gofile.io/contents/%s?wt=4fd6sg89d7s6", clean_code);
        char auth_hdr[192];
        snprintf(auth_hdr, sizeof(auth_hdr), "Bearer %s", token);

        uint8_t *cnt_buf = NULL;
        size_t cnt_len = 0;
        if (!http2_req_mem("GET", api_url, "Authorization", auth_hdr, NULL, 0,
                           &cnt_buf, &cnt_len, NULL) || !cnt_buf) {
            return false;
        }

        /* Extract first .pkg link (or first link in JSON) */
        const char *start = (const char *)cnt_buf;
        const char *end = start + cnt_len;
        char best_link[NP_MAX_URL] = {0};
        const char *scan = start;
        while (scan < end) {
            const char *hit = strstr(scan, "\"link\"");
            if (!hit) break;
            char cand[NP_MAX_URL];
            const char *colon = skip_ws(hit + 6);
            if (*colon == ':' && parse_json_str(colon + 1, cand, sizeof(cand))) {
                if (!best_link[0]) strncpy(best_link, cand, sizeof(best_link) - 1);
                if (strstr(cand, ".pkg") || strstr(cand, ".PKG")) {
                    strncpy(best_link, cand, sizeof(best_link) - 1);
                    break;
                }
            }
            scan = hit + 6;
        }
        free(cnt_buf);

        if (!best_link[0]) return false;
        strncpy(out_url, best_link, out_cap - 1);
        out_url[out_cap - 1] = '\0';
        snprintf(out_cookie, cookie_cap, "accountToken=%s", token);
        return true;
    }

    return true;
}

static bool tcp_send_recv_timeout(uint16_t port, const char *req, size_t req_len, char *resp, size_t resp_cap, int timeout_sec) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return false;

    if (timeout_sec < 1) timeout_sec = 5;
    struct timeval tv = { timeout_sec, 0 };
    (void)setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) { close(s); return false; }

    size_t sent = 0;
    while (sent < req_len) {
        ssize_t n = send(s, req + sent, req_len - sent, 0);
        if (n <= 0) { close(s); return false; }
        sent += (size_t)n;
    }

    size_t got = 0;
    while (got + 1 < resp_cap) {
        ssize_t n = recv(s, resp + got, resp_cap - 1 - got, 0);
        if (n <= 0) break;
        got += (size_t)n;
    }
    resp[got] = '\0';
    close(s);
    return got > 0;
}

static bool tcp_send_recv(uint16_t port, const char *req, size_t req_len, char *resp, size_t resp_cap) {
    return tcp_send_recv_timeout(port, req, req_len, resp, resp_cap, 5);
}

static void resolve_redirect_once(const char *in_url, const char *cookie, char *out_url, size_t out_cap);
static bool probe_range_support(const char *url, const char *cookie, uint64_t *out_total);

/* =========================================================================
 * Local Loopback HTTP Streaming Proxy (127.0.0.1:18080) for etaHEN DPI v2
 * Bridges PS5's native libSceBgft (short plain HTTP URL, zero /data writes!)
 * directly to HTTPS / 302-redirected / long-URL CDNs (HuggingFace, etc.)!
 * ========================================================================= */
#define NP_PROXY_PORT 18080

#define NP_LOCAL_PROXY_SLOTS 8
typedef struct {
    char     cdn_url[2048];
    char     cookie[192];
    uint64_t total_size;
} NpProxySlot;

static NpProxySlot     g_proxy_slots[NP_LOCAL_PROXY_SLOTS];
static pthread_mutex_t g_proxy_slot_lock = PTHREAD_MUTEX_INITIALIZER;

static char g_proxy_cdn_url[2048];
static char g_proxy_cookie[192];
static uint64_t g_proxy_total_size = 0;
static volatile int g_proxy_running = 0;

static bool send_all_sock(int csock, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t sn = send(csock, buf + off, len - off, 0);
        if (sn <= 0) return false;
        off += (size_t)sn;
    }
    return true;
}

static void *proxy_client_main(void *arg) {
    int csock = (int)(intptr_t)arg;
    struct timeval tv = { 30, 0 };
    (void)setsockopt(csock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(csock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char req_buf[2048];
    ssize_t rlen = recv(csock, req_buf, sizeof(req_buf) - 1, 0);
    if (rlen <= 0) { close(csock); return NULL; }
    req_buf[rlen] = '\0';

    bool is_head = (strncmp(req_buf, "HEAD ", 5) == 0);
    char slot_cdn[2048];
    char slot_cookie[192];
    uint64_t slot_total = 0;
    const char *pkgp = strstr(req_buf, "/pkg/");
    if (pkgp) {
        int s = atoi(pkgp + 5);
        if (s < 0 || s >= NP_LOCAL_PROXY_SLOTS) s = 0;
        pthread_mutex_lock(&g_proxy_slot_lock);
        strncpy(slot_cdn, g_proxy_slots[s].cdn_url, sizeof(slot_cdn) - 1);
        slot_cdn[sizeof(slot_cdn) - 1] = '\0';
        strncpy(slot_cookie, g_proxy_slots[s].cookie, sizeof(slot_cookie) - 1);
        slot_cookie[sizeof(slot_cookie) - 1] = '\0';
        slot_total = g_proxy_slots[s].total_size;
        pthread_mutex_unlock(&g_proxy_slot_lock);
    } else {
        strncpy(slot_cdn, g_proxy_cdn_url, sizeof(slot_cdn) - 1);
        slot_cdn[sizeof(slot_cdn) - 1] = '\0';
        strncpy(slot_cookie, g_proxy_cookie, sizeof(slot_cookie) - 1);
        slot_cookie[sizeof(slot_cookie) - 1] = '\0';
        slot_total = g_proxy_total_size;
    }

    char range_hdr[128] = {0};
    const char *rp = req_buf;
    while (*rp) {
        if (strncasecmp(rp, "Range:", 6) == 0) {
            rp += 6;
            while (*rp == ' ' || *rp == '\t') rp++;
            size_t i = 0;
            while (*rp && *rp != '\r' && *rp != '\n' && i + 1 < sizeof(range_hdr)) {
                range_hdr[i++] = *rp++;
            }
            range_hdr[i] = '\0';
            break;
        }
        while (*rp && *rp != '\n') rp++;
        if (*rp == '\n') rp++;
    }

    uint64_t r_start = 0;
    uint64_t r_end = (slot_total > 0) ? (slot_total - 1) : 0;
    bool has_range = false;
    if (range_hdr[0] && strncmp(range_hdr, "bytes=", 6) == 0) {
        has_range = true;
        const char *p = range_hdr + 6;
        r_start = strtoull(p, NULL, 10);
        const char *dash = strchr(p, '-');
        if (dash && dash[1] && isdigit((unsigned char)dash[1])) {
            r_end = strtoull(dash + 1, NULL, 10);
        }
        if (slot_total > 0 && r_end >= slot_total) r_end = slot_total - 1;
    }

    uint64_t content_len = (slot_total > 0 && r_end >= r_start) ? ((r_end - r_start) + 1) : slot_total;

    if (is_head) {
        char resp[512];
        int n = snprintf(resp, sizeof(resp),
                         "HTTP/1.1 200 OK\r\n"
                         "Content-Type: application/octet-stream\r\n"
                         "Accept-Ranges: bytes\r\n"
                         "Content-Length: %llu\r\n"
                         "Connection: close\r\n\r\n",
                         (unsigned long long)slot_total);
        (void)send(csock, resp, (size_t)n, 0);
        close(csock);
        return NULL;
    }

    /* High-throughput thread-safe per-connection streaming into Sony BGFT */
    int sndbuf = 1024 * 1024;
    (void)setsockopt(csock, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

    int tmpl = p_http2_create_tmpl(g_http_ctx, "Mozilla/5.0 (PlayStation 5) NextPortStore/1.0", 3, 1);
    if (tmpl < 0) tmpl = p_http2_create_tmpl(g_http_ctx, "Mozilla/5.0 (PlayStation 5) NextPortStore/1.0", 2, 1);
    if (tmpl < 0) { close(csock); return NULL; }
    (void)p_http2_set_redirect(tmpl, 1);
    (void)p_http2_set_conn_to(tmpl, 15000000u);
    (void)p_http2_set_recv_to(tmpl, 30000000u);

    int hreq = p_http2_create_req(tmpl, "GET", slot_cdn, 0);
    if (hreq < 0) { sceHttp2DeleteTemplate(tmpl); close(csock); return NULL; }
    if (has_range) (void)p_http2_add_hdr(hreq, "Range", range_hdr, 0);
    if (slot_cookie[0]) (void)p_http2_add_hdr(hreq, "Cookie", slot_cookie, 0);

    if (p_http2_send_req(hreq, NULL, 0) < 0) {
        p_http2_del_req(hreq); sceHttp2DeleteTemplate(tmpl); close(csock); return NULL;
    }

    int status = 0;
    (void)p_http2_status(hreq, &status);
    if (status < 200 || status >= 300) {
        p_http2_del_req(hreq); sceHttp2DeleteTemplate(tmpl); close(csock); return NULL;
    }

    char hdr[512];
    int hlen;
    if (has_range && slot_total > 0) {
        hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 206 Partial Content\r\n"
                        "Content-Type: application/octet-stream\r\n"
                        "Accept-Ranges: bytes\r\n"
                        "Content-Range: bytes %llu-%llu/%llu\r\n"
                        "Content-Length: %llu\r\n"
                        "Connection: close\r\n\r\n",
                        (unsigned long long)r_start, (unsigned long long)r_end,
                        (unsigned long long)slot_total, (unsigned long long)content_len);
    } else {
        hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: application/octet-stream\r\n"
                        "Accept-Ranges: bytes\r\n"
                        "Content-Length: %llu\r\n"
                        "Connection: close\r\n\r\n",
                        (unsigned long long)content_len);
    }
    if (send(csock, hdr, (size_t)hlen, 0) != hlen) {
        p_http2_del_req(hreq); sceHttp2DeleteTemplate(tmpl); close(csock); return NULL;
    }

    uint8_t *buf = (uint8_t *)malloc(512 * 1024);
    if (buf) {
        for (;;) {
            int n = p_http2_read(hreq, buf, 512 * 1024);
            if (n <= 0) break;
            if (!send_all_sock(csock, buf, (size_t)n)) break;
        }
        free(buf);
    }

    p_http2_del_req(hreq);
    sceHttp2DeleteTemplate(tmpl);
    close(csock);
    return NULL;
}

static void *proxy_server_main(void *arg) {
    int lsock = (int)(intptr_t)arg;
    for (;;) {
        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        int csock = accept(lsock, (struct sockaddr *)&cli, &clen);
        if (csock < 0) continue;
        pthread_t th;
        if (pthread_create(&th, NULL, proxy_client_main, (void *)(intptr_t)csock) == 0) {
            pthread_detach(th);
        } else {
            close(csock);
        }
    }
    return NULL;
}

static bool ensure_proxy_started(void) {
    if (g_proxy_running) return true;
    int lsock = socket(AF_INET, SOCK_STREAM, 0);
    if (lsock < 0) return false;
    int yes = 1;
    (void)setsockopt(lsock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(NP_PROXY_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (bind(lsock, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(lsock, 8) < 0) {
        close(lsock);
        return false;
    }
    g_proxy_running = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, proxy_server_main, (void *)(intptr_t)lsock) == 0) {
        pthread_detach(th);
        return true;
    }
    close(lsock);
    g_proxy_running = 0;
    return false;
}

static void url_encode_form(const char *src, char *dst, size_t dst_cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 4 < dst_cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[j++] = (char)c;
        } else {
            dst[j++] = '%';
            dst[j++] = hex[(c >> 4) & 0xF];
            dst[j++] = hex[c & 0xF];
        }
    }
    dst[j] = '\0';
}

/* 1-request Cloudflare Worker CDN resolver + persistent mbedTLS helper Range proxy:
 * Fetches signed HF CDN URL in ONE Worker request (?resolve=1), registers it in
 * np_bgft_helper.elf's persistent mbedTLS 3.6.7 Range proxy (127.0.0.1:12825), and returns
 * the local proxy URL so PS5 BGFT streams directly from AWS/HF CDN even if app is closed! */
static int g_last_resolve_http_status = 0;

static bool np_try_worker_local_proxy(const char *pkg_url, char *out_local_url, size_t out_cap) {
    g_last_resolve_http_status = 0;
    if (!pkg_url || !strstr(pkg_url, NP_WORKER_HOST)) return false;
    if (!np_bgft_helper_ensure_started()) return false;

    char res_url[720];
    if (g_vip_header_val[0] && strstr(pkg_url, "vip=") == NULL) {
        snprintf(res_url, sizeof(res_url), "%s%sresolve=1&vip=%s",
                 pkg_url, strchr(pkg_url, '?') ? "&" : "?", g_vip_header_val);
    } else {
        snprintf(res_url, sizeof(res_url), "%s%sresolve=1",
                 pkg_url, strchr(pkg_url, '?') ? "&" : "?");
    }

    uint8_t *buf = NULL;
    size_t len = 0;
    int status = 0;
    bool got = np_http_get_mem(res_url, &buf, &len, &status);
    g_last_resolve_http_status = (status > 0) ? status : -1;
    if (!got || !buf || status != 200 || len < 20) {
        free(buf);
        return false;
    }

    char *cdn_url = (char *)malloc(2048);
    if (!cdn_url) { free(buf); return false; }
    cdn_url[0] = '\0';
    bool has_cdn = json_get_str((const char *)buf, (const char *)buf + len, "cdn_url", cdn_url, 2048);
    uint64_t sz = json_get_u64((const char *)buf, (const char *)buf + len, "size");
    free(buf);

    if (!has_cdn || !cdn_url[0] || sz == 0) {
        free(cdn_url);
        return false;
    }

    char wkey[128] = {0};
    bool has_wkey = np_decode_worker_key(wkey, sizeof(wkey));
    char *req = (char *)malloc(3200);
    if (!req) { free(cdn_url); return false; }
    int rlen = snprintf(req, 3200, "PROXY_ADD|%llu|%s|%s|%s\n",
                        (unsigned long long)sz, cdn_url, res_url, has_wkey ? wkey : "");
    free(cdn_url);

    bool ok = false;
    if (rlen > 0 && rlen < 3200) {
        char resp[160];
        if (tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp)) &&
            strncmp(resp, "OK ", 3) == 0) {
            const char *u = resp + 3;
            while (*u == ' ') u++;
            size_t j = 0;
            while (u[j] && u[j] != '\r' && u[j] != '\n' && u[j] != ' ' && j + 1 < out_cap) {
                out_local_url[j] = u[j];
                j++;
            }
            out_local_url[j] = '\0';
            if (strncmp(out_local_url, "http://127.0.0.1:", 17) == 0) ok = true;
        }
    }
    free(req);
    return ok;
}

typedef struct {
    char tid[32];
    char cid[64];
    char title[128];
} NpBgftWatchItem;

static NpBgftWatchItem g_bgft_watch[NP_MAX_BGFT_TRACK];
static int             g_bgft_watch_count = 0;
static bool            g_bgft_watch_loaded = false;
static pthread_mutex_t g_bgft_watch_lock = PTHREAD_MUTEX_INITIALIZER;

static void bgft_watch_parse_buf_locked(char *buf) {
    if (!buf) return;
    char *p = buf;
    while (*p && g_bgft_watch_count < NP_MAX_BGFT_TRACK) {
        char *eol = p;
        while (*eol && *eol != '\n' && *eol != '\r' && *eol != '\t') eol++;
        char saved = *eol;
        *eol = '\0';
        char *f1 = strchr(p, '|');
        char *f2 = f1 ? strchr(f1 + 1, '|') : NULL;
        if (f1 && f2) {
            *f1 = '\0'; *f2 = '\0';
            if (p[0]) {
                bool dup = false;
                for (int j = 0; j < g_bgft_watch_count; j++) {
                    if (strcmp(g_bgft_watch[j].tid, p) == 0) { dup = true; break; }
                }
                if (!dup) {
                    NpBgftWatchItem *it = &g_bgft_watch[g_bgft_watch_count++];
                    memset(it, 0, sizeof(*it));
                    strncpy(it->tid, p, sizeof(it->tid) - 1);
                    strncpy(it->cid, f1 + 1, sizeof(it->cid) - 1);
                    strncpy(it->title, f2 + 1, sizeof(it->title) - 1);
                }
            }
        }
        if (!saved) break;
        p = eol + 1;
        while (*p == '\n' || *p == '\r' || *p == '\t') p++;
    }
}

static void bgft_watch_save_locked(void) {
    if (!np_data_fs_safe()) {
        char buf[3072];
        size_t off = 0;
        for (int i = 0; i < g_bgft_watch_count && off + 256 < sizeof(buf); i++) {
            int n = snprintf(buf + off, sizeof(buf) - off, "%s|%s|%s\t",
                             g_bgft_watch[i].tid, g_bgft_watch[i].cid, g_bgft_watch[i].title);
            if (n > 0) off += (size_t)n;
        }
        buf[off] = '\0';
        (void)helper_write_np_file("bgft_watch.txt", buf);
        return;
    }
    FILE *f = fopen(NP_DATA_DIR "/bgft_watch.txt", "wb");
    if (!f) return;
    for (int i = 0; i < g_bgft_watch_count; i++) {
        fprintf(f, "%s|%s|%s\n", g_bgft_watch[i].tid, g_bgft_watch[i].cid, g_bgft_watch[i].title);
    }
    fclose(f);
}

static void bgft_watch_load_locked(void) {
    if (g_bgft_watch_loaded) return;
    if (!np_data_fs_safe()) {
        if (!np_bgft_helper_ping()) return; /* retry next poll once helper is up */
        g_bgft_watch_loaded = true;
        char hbuf[3584];
        if (helper_read_np_file("bgft_watch.txt", hbuf, sizeof(hbuf))) {
            bgft_watch_parse_buf_locked(hbuf);
        }
        return;
    }
    g_bgft_watch_loaded = true;
    FILE *f = fopen(NP_DATA_DIR "/bgft_watch.txt", "rb");
    if (!f) return;
    char fbuf[3584];
    size_t n = fread(fbuf, 1, sizeof(fbuf) - 1, f);
    fclose(f);
    fbuf[n] = '\0';
    bgft_watch_parse_buf_locked(fbuf);
}

static void bgft_watch_register(const char *tid, const char *cid, const char *title) {
    if (!tid || !tid[0]) return;
    pthread_mutex_lock(&g_bgft_watch_lock);
    bgft_watch_load_locked();
    int idx = -1;
    for (int i = 0; i < g_bgft_watch_count; i++) {
        if (strcmp(g_bgft_watch[i].tid, tid) == 0) { idx = i; break; }
    }
    if (idx < 0) {
        if (g_bgft_watch_count < NP_MAX_BGFT_TRACK) {
            idx = g_bgft_watch_count++;
        } else {
            memmove(&g_bgft_watch[0], &g_bgft_watch[1], sizeof(g_bgft_watch[0]) * (NP_MAX_BGFT_TRACK - 1));
            idx = NP_MAX_BGFT_TRACK - 1;
        }
    }
    memset(&g_bgft_watch[idx], 0, sizeof(g_bgft_watch[idx]));
    strncpy(g_bgft_watch[idx].tid, tid, sizeof(g_bgft_watch[idx].tid) - 1);
    if (cid && cid[0]) strncpy(g_bgft_watch[idx].cid, cid, sizeof(g_bgft_watch[idx].cid) - 1);
    if (title && title[0]) strncpy(g_bgft_watch[idx].title, title, sizeof(g_bgft_watch[idx].title) - 1);
    bgft_watch_save_locked();
    pthread_mutex_unlock(&g_bgft_watch_lock);
}

bool np_poll_bgft_status(NpApp *app) {
    if (!app) return false;
    NpBgftWatchItem snap[NP_MAX_BGFT_TRACK];
    int scount = 0;
    pthread_mutex_lock(&g_bgft_watch_lock);
    bgft_watch_load_locked();
    scount = g_bgft_watch_count;
    if (scount > 0) memcpy(snap, g_bgft_watch, sizeof(snap[0]) * (size_t)scount);
    pthread_mutex_unlock(&g_bgft_watch_lock);

    if (scount <= 0) {
        app->bgft_track_count = 0;
        app->bgft_active = false;
        return false;
    }
    if (!np_bgft_helper_ping()) return false;

    NpBgftTrack out[NP_MAX_BGFT_TRACK];
    int ocount = 0;
    bool any_active = false;

    for (int i = 0; i < scount; i++) {
        const char *key = snap[i].cid[0] ? snap[i].cid : snap[i].tid;
        char req[96], resp[192];
        int rlen = snprintf(req, sizeof(req), "STATUS|%s\n", key);
        if (rlen > 0 && tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp))) {
            if (strncmp(resp, "OK ", 3) == 0) {
                unsigned long long dl = 0, tot = 0;
                unsigned rem = 0;
                char st[32] = {0};
                if (sscanf(resp + 3, "%llu %llu %u %31s", &dl, &tot, &rem, st) >= 2 && tot > 0 && dl < tot) {
                    NpBgftTrack *t = &out[ocount++];
                    memset(t, 0, sizeof(*t));
                    strncpy(t->tid, snap[i].tid, sizeof(t->tid) - 1);
                    strncpy(t->cid, snap[i].cid, sizeof(t->cid) - 1);
                    strncpy(t->title, snap[i].title[0] ? snap[i].title : snap[i].tid, sizeof(t->title) - 1);
                    strncpy(t->status, st[0] ? st : "Downloading", sizeof(t->status) - 1);
                    t->downloaded = (uint64_t)dl;
                    t->total = (uint64_t)tot;
                    t->remain_sec = (uint32_t)rem;
                    t->active = true;
                    any_active = true;
                }
            }
        }
    }

    if (ocount > 0) {
        memcpy(app->bgft_tracks, out, sizeof(out[0]) * (size_t)ocount);
        app->bgft_track_count = ocount;
        const NpBgftTrack *p = &out[ocount - 1];
        strncpy(app->bgft_active_tid, p->tid, sizeof(app->bgft_active_tid) - 1);
        strncpy(app->bgft_active_status, p->status, sizeof(app->bgft_active_status) - 1);
        app->bgft_downloaded = p->downloaded;
        app->bgft_total = p->total;
        app->bgft_remain_sec = p->remain_sec;
        app->bgft_active = true;
    } else {
        app->bgft_track_count = 0;
        app->bgft_active = false;
    }
    return any_active;
}

bool np_launch_game(const char *title_id, char *err_buf, size_t err_cap) {
    if (!title_id || !title_id[0]) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Invalid Title ID");
        return false;
    }
    if (!np_bgft_helper_ping() && !np_bgft_helper_deploy_via_elfldr()) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Background helper not ready");
        return false;
    }
    char req[64], resp[96];
    int rlen = snprintf(req, sizeof(req), "LAUNCH_EXIT|%s\n", title_id);
    if (rlen <= 0 || !tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp))) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Could not reach launch helper");
        return false;
    }
    if (strncmp(resp, "OK", 2) == 0) return true;
    if (err_buf && err_cap) {
        size_t n = strlen(resp);
        while (n > 0 && (resp[n - 1] == '\n' || resp[n - 1] == '\r')) resp[--n] = '\0';
        snprintf(err_buf, err_cap, "Launch failed (%s)", resp);
    }
    return false;
}

bool np_clear_game_cache(const char *data_dir, char *msg_buf, size_t msg_cap) {
    if (!data_dir || !data_dir[0]) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "No cache folder configured for this game");
        return false;
    }
    if (!np_bgft_helper_ping() && !np_bgft_helper_deploy_via_elfldr()) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Background helper not ready");
        return false;
    }
    char req[128], resp[96];
    int rlen = snprintf(req, sizeof(req), "CLEAR_CACHE|%s\n", data_dir);
    if (rlen > 0 && tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp)) &&
        strncmp(resp, "OK", 2) == 0) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Game shader cache & logs cleared!");
        return true;
    }
    if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Failed to clear game cache");
    return false;
}

bool np_uninstall_game(const char *title_id, int mode, const char *data_dir, char *msg_buf, size_t msg_cap) {
    if (!title_id || !title_id[0]) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Invalid Title ID");
        return false;
    }
    if (!np_bgft_helper_ping() && !np_bgft_helper_deploy_via_elfldr()) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Background helper not ready");
        return false;
    }
    char req[160], resp[96];
    int rlen = snprintf(req, sizeof(req), "UNINSTALL|%s|%d|%s\n",
                        title_id, mode, (data_dir && data_dir[0]) ? data_dir : "");
    if (rlen > 0 && tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp)) &&
        strncmp(resp, "OK", 2) == 0) {
        if (msg_buf && msg_cap) {
            if (mode == 2) snprintf(msg_buf, msg_cap, "Full clean uninstall complete!");
            else if (mode == 1) snprintf(msg_buf, msg_cap, "Uninstalled & cleaned data (saves kept)!");
            else snprintf(msg_buf, msg_cap, "Game uninstalled (saves & data kept)!");
        }
        return true;
    }
    if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Uninstall failed (%s)", resp[0] ? resp : "no response");
    return false;
}

typedef struct {
    uint64_t size;
    char     version_str[0x1C];
    uint32_t version;
    uint64_t pad;
} NpProsperoSwVer;

extern int sceKernelGetProsperoSystemSwVersion(NpProsperoSwVer *out);

void np_get_ps5_fw(char *out, size_t cap) {
    if (!out || cap < 8) return;
    out[0] = '\0';
    NpProsperoSwVer sw;
    memset(&sw, 0, sizeof(sw));
    sw.size = sizeof(sw);
    if (sceKernelGetProsperoSystemSwVersion(&sw) == 0 && sw.version_str[0]) {
        /* Format e.g. "13.600.000-00.00.00.0.0" -> "13.60" */
        int dots = 0, after_dot = 0;
        size_t j = 0;
        for (size_t i = 0; sw.version_str[i] && j + 1 < cap; i++) {
            char c = sw.version_str[i];
            if (c == '.') {
                dots++;
                if (dots >= 2) break;
            } else if (isdigit((unsigned char)c)) {
                if (dots == 1) {
                    after_dot++;
                    if (after_dot > 2) break;
                }
            } else {
                break;
            }
            out[j++] = c;
        }
        out[j] = '\0';
    }
    if (!out[0]) snprintf(out, cap, "Unknown");
}

bool np_read_game_log(const char *data_dir, char *out_buf, size_t out_cap) {
    if (!out_buf || out_cap < 32) return false;
    out_buf[0] = '\0';
    if (!data_dir || !data_dir[0]) {
        snprintf(out_buf, out_cap, "No log folder configured for this game.");
        return false;
    }
    if (!np_bgft_helper_ping() && !np_bgft_helper_deploy_via_elfldr()) {
        snprintf(out_buf, out_cap, "Background helper not running.");
        return false;
    }
    char req[128];
    int rlen = snprintf(req, sizeof(req), "READ_LOG|%s\n", data_dir);
    char *resp = (char *)malloc(out_cap + 16);
    if (!resp) return false;
    bool ok = false;
    if (rlen > 0 && tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, out_cap + 15)) {
        if (strncmp(resp, "OK\n", 3) == 0) {
            strncpy(out_buf, resp + 3, out_cap - 1);
            out_buf[out_cap - 1] = '\0';
            ok = true;
        } else {
            snprintf(out_buf, out_cap, "No crash log found in /data/%s/logs/ yet.\nLaunch the game once first to generate a log.", data_dir);
        }
    } else {
        snprintf(out_buf, out_cap, "Could not read log from background helper.");
    }
    free(resp);
    return ok;
}

bool np_repair_game(const char *data_dir, char *msg_buf, size_t msg_cap) {
    if (!data_dir || !data_dir[0]) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "No data folder configured");
        return false;
    }
    if (!np_bgft_helper_ping() && !np_bgft_helper_deploy_via_elfldr()) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Background helper not ready");
        return false;
    }
    char req[128], resp[96];
    int rlen = snprintf(req, sizeof(req), "REPAIR|%s\n", data_dir);
    if (rlen > 0 && tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp)) &&
        strncmp(resp, "OK", 2) == 0) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Game prefix & cache repaired (saves kept)!");
        return true;
    }
    if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Repair failed");
    return false;
}

bool np_enable_safe_dxvk(const char *data_dir, char *msg_buf, size_t msg_cap) {
    if (!data_dir || !data_dir[0]) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "No data folder configured");
        return false;
    }
    if (!np_bgft_helper_ping() && !np_bgft_helper_deploy_via_elfldr()) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Background helper not ready");
        return false;
    }
    char req[128], resp[96];
    int rlen = snprintf(req, sizeof(req), "SAFE_DXVK|%s\n", data_dir);
    if (rlen > 0 && tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp)) &&
        strncmp(resp, "OK", 2) == 0) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Safe DXVK Mode enabled! Try launching the game.");
        return true;
    }
    if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Could not enable Safe DXVK Mode");
    return false;
}

static size_t json_escape_str(const char *src, char *dst, size_t cap) {
    size_t j = 0;
    if (!src) { if (cap) dst[0] = '\0'; return 0; }
    for (size_t i = 0; src[i] && j + 6 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') { dst[j++] = '\\'; dst[j++] = (char)c; }
        else if (c == '\n') { dst[j++] = '\\'; dst[j++] = 'n'; }
        else if (c == '\r') { /* skip */ }
        else if (c == '\t') { dst[j++] = ' '; }
        else if (c >= 0x20 && c < 0x7F) { dst[j++] = (char)c; }
    }
    dst[j] = '\0';
    return j;
}

bool np_send_crash_report(const NpGame *game, const char *ps5_fw, const char *log_txt,
                          char *msg_buf, size_t msg_cap) {
    if (!game) return false;
    char *esc_title = (char *)malloc(256);
    char *esc_log = (char *)malloc(8192);
    char *body = (char *)malloc(10240);
    if (!esc_title || !esc_log || !body) {
        free(esc_title); free(esc_log); free(body);
        return false;
    }
    json_escape_str(game->title, esc_title, 256);
    json_escape_str(log_txt ? log_txt : "", esc_log, 8000);
    snprintf(body, 10240,
             "{\"game_id\":\"%s\",\"game_title\":\"%s\",\"game_ver\":\"%s\","
             "\"ps5_fw\":\"%s\",\"store_ver\":\"%s\",\"log\":\"%s\"}",
             game->id, esc_title,
             game->installed_ver[0] ? game->installed_ver : game->version,
             (ps5_fw && ps5_fw[0]) ? ps5_fw : "unknown",
             NP_APP_VERSION, esc_log);
    free(esc_title);
    free(esc_log);

    uint8_t *resp = NULL;
    size_t rlen = 0;
    int status = 0;
    bool ok = http2_req_mem("POST", "https://" NP_WORKER_HOST "/report",
                            "Content-Type", "application/json", body, strlen(body), &resp, &rlen, &status);
    free(body);

    if (ok && resp && status == 200) {
        int gh_num = (int)json_get_u64((const char *)resp, (const char *)resp + rlen, "github_issue");
        bool saved_only = (strstr((const char *)resp, "\"saved_only\":true") != NULL);
        if (msg_buf && msg_cap) {
            if (gh_num > 0) snprintf(msg_buf, msg_cap, "Report sent! GitHub Issue #%d", gh_num);
            else if (saved_only) snprintf(msg_buf, msg_cap, "Log saved (no crash detected in log)");
            else snprintf(msg_buf, msg_cap, "Crash report sent to NextPort server!");
        }
        free(resp);
        return true;
    }
    if (msg_buf && msg_cap) {
        char srv_err[144] = {0};
        if (resp && rlen > 0 &&
            json_get_str((const char *)resp, (const char *)resp + rlen, "error", srv_err, sizeof(srv_err)) &&
            srv_err[0]) {
            snprintf(msg_buf, msg_cap, "%s", srv_err);
        } else if (status == 429) {
            snprintf(msg_buf, msg_cap, "Report limit reached — try again later");
        } else if (status > 0) {
            snprintf(msg_buf, msg_cap, "Report failed (HTTP %d)", status);
        } else {
            snprintf(msg_buf, msg_cap, "Report failed (offline)");
        }
    }
    free(resp);
    return false;
}

static size_t read_file_tail_safe(const char *path, char *out, size_t cap) {
    if (!path || !out || cap < 16) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0) { fclose(f); return 0; }
    size_t want = cap - 1;
    if ((long)want > sz) want = (size_t)sz;
    fseek(f, sz - (long)want, SEEK_SET);
    size_t rn = fread(out, 1, want, f);
    fclose(f);
    out[rn] = '\0';
    /* Strip any legacy '?k=...' lines just in case an older v1.0.0 log exists */
    char *kp = out;
    while ((kp = strstr(kp, "?k=")) != NULL) {
        char *sp = kp;
        while (*sp && *sp != ' ' && *sp != '\n' && *sp != '\r') *sp++ = '*';
    }
    return rn;
}

bool np_send_store_log_report(const char *ps5_fw, const NpNetDiag *diag,
                              char *msg_buf, size_t msg_cap) {
    char *combined = (char *)malloc(4096);
    if (!combined) return false;
    int off = snprintf(combined, 4096,
                       "=== Network Diagnostics ===\n"
                       "Primary Server: %s (HTTP %d, %d ms)\n"
                       "Fallback Mirror: %s (HTTP %d, %d ms)\n"
                       "Background Helper: %s\n"
                       "ELF Loader (9021): %s\n"
                       "etaHEN DPI v2 (12800): %s\n\n"
                       "=== bgft_helper.log (tail) ===\n",
                       (diag && diag->cf_ok) ? "OK" : "FAIL", diag ? diag->cf_status : 0, diag ? diag->cf_ms : 0,
                       (diag && diag->mirror_ok) ? "OK" : "FAIL", diag ? diag->mirror_status : 0, diag ? diag->mirror_ms : 0,
                       (diag && diag->helper_ok) ? "READY" : "NOT RUNNING",
                       (diag && diag->elfldr_ok) ? "READY" : "OFF",
                       (diag && diag->dpi_ok) ? "READY" : "OFF");
    if (off < 0) off = 0;
    if ((size_t)off < 2200) {
        if (!np_data_fs_safe()) {
            char hlog[2200];
            if (helper_read_np_file("bgft_helper.log", hlog, sizeof(hlog))) {
                size_t hl = strlen(hlog);
                size_t avail = 2200 - (size_t)off - 1;
                if (hl > avail) hl = avail;
                memcpy(combined + off, hlog, hl);
                off += (int)hl;
                combined[off] = '\0';
            }
        } else {
            off += (int)read_file_tail_safe(NP_DATA_DIR "/bgft_helper.log", combined + off, 2200 - (size_t)off);
        }
    }
    off += snprintf(combined + off, 4096 - (size_t)off, "\n=== bgft.log (tail) ===\n");
    if ((size_t)off < 3950) {
        off += (int)read_file_tail_safe(NP_DATA_DIR "/bgft.log", combined + off, 4096 - (size_t)off);
    }

    NpGame pseudo;
    memset(&pseudo, 0, sizeof(pseudo));
    strcpy(pseudo.id, "PPSA13099");
    strcpy(pseudo.title, "NextPort Store (Download/Network Log)");
    strcpy(pseudo.version, NP_APP_VERSION);
    bool ok = np_send_crash_report(&pseudo, ps5_fw, combined, msg_buf, msg_cap);
    free(combined);
    return ok;
}

static long long monotonic_ms_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000LL);
}

static bool tcp_probe_local(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 350000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool ok = (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
    close(fd);
    return ok;
}

void np_run_net_diag(NpNetDiag *out) {
    if (!out) return;
    out->done = false;
    out->cf_ok = false; out->cf_status = 0; out->cf_ms = 0;
    out->mirror_ok = false; out->mirror_status = 0; out->mirror_ms = 0;
    out->helper_ok = false;
    out->elfldr_ok = false;
    out->dpi_ok = false;

    /* 1. Cloudflare Worker */
    {
        long long t0 = monotonic_ms_now();
        uint8_t *buf = NULL; size_t len = 0; int st = 0;
        char url[600];
        snprintf(url, sizeof(url), "%s?t=%lld", NP_UPDATE_MANIFEST_URL, (long long)time(NULL));
        bool ok = np_http_get_mem(url, &buf, &len, &st);
        out->cf_ms = (int)(monotonic_ms_now() - t0);
        out->cf_status = st;
        out->cf_ok = (ok && st == 200 && len > 8);
        free(buf);
    }
    /* 2. jsDelivr Fallback Mirror */
    {
        long long t0 = monotonic_ms_now();
        uint8_t *buf = NULL; size_t len = 0; int st = 0;
        bool ok = np_http_get_mem(NP_DEFAULT_BACKUP_URL, &buf, &len, &st);
        out->mirror_ms = (int)(monotonic_ms_now() - t0);
        out->mirror_status = st;
        out->mirror_ok = (ok && st == 200 && len > 8);
        free(buf);
    }
    /* 3. BGFT Helper, ELF Loader (9021), etaHEN DPI v2 (12800) */
    out->elfldr_ok = tcp_probe_local(9021);
    out->dpi_ok    = tcp_probe_local(12800);
    out->helper_ok = np_bgft_helper_ping();
    if (!out->helper_ok && out->elfldr_ok) {
        /* Auto-deploy helper during Test Connection so diagnostics reflect real helper bootability */
        if (np_bgft_helper_deploy_via_elfldr()) {
            out->helper_ok = np_bgft_helper_ping();
        }
    }
    out->done = true;
}

static void build_mod_manifest_path(const NpGame *g, const NpMod *m, char *out, size_t cap) {
    const char *dd = (g && g->data_dir[0]) ? g->data_dir : "nextport";
    snprintf(out, cap, "/data/%s/.np_mod_%s.list", dd, m->id);
}

void np_refresh_game_mods_state(NpGame *g) {
    if (!g || g->mod_count <= 0) return;
    bool helper_up = np_bgft_helper_ping();
    for (int i = 0; i < g->mod_count; i++) {
        NpMod *m = &g->mods[i];
        if (strcasecmp(m->format, "zip") != 0 && strcasecmp(m->format, "npak") != 0) {
            m->installed = false;
            continue;
        }
        char mp[256];
        build_mod_manifest_path(g, m, mp, sizeof(mp));
        if (access(mp, F_OK) == 0) {
            m->installed = true;
        } else if (helper_up) {
            char req[300], resp[32];
            int rl = snprintf(req, sizeof(req), "CHECK_MOD|%s\n", mp);
            m->installed = (rl > 0 && tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rl, resp, sizeof(resp)) &&
                            strncmp(resp, "YES", 3) == 0);
        } else {
            m->installed = false;
        }
    }
}

static bool np_dpi_install_url(const char *pkg_url, const char *display_title,
                               const char *icon_url, char *err_buf, size_t err_cap);

static volatile int g_mod_cancel = 0;

void np_cancel_mod_stream(void) {
    g_mod_cancel = 1;
    char resp[32];
    (void)tcp_send_recv_timeout(NP_BGFT_HELPER_PORT, "NPAK_CANCEL\n", 12, resp, sizeof(resp), 3);
}

void np_pause_mod_stream(bool pause) {
    char resp[32];
    const char *cmd = pause ? "NPAK_PAUSE\n" : "NPAK_RESUME\n";
    (void)tcp_send_recv_timeout(NP_BGFT_HELPER_PORT, cmd, strlen(cmd), resp, sizeof(resp), 3);
}

int np_clean_leftover_game_data(NpGame *games, int count) {
    if (!games || count <= 0) return -1;
    if (!np_bgft_helper_ensure_started()) return -1;
    int cleaned = 0;
    for (int i = 0; i < count; i++) {
        if (!games[i].data_dir[0]) continue;
        np_refresh_game_install_state(&games[i]);
        if (games[i].installed) continue;
        char req[128], resp[64];
        int rl = snprintf(req, sizeof(req), "CLEAN_DATA|%s\n", games[i].data_dir);
        if (rl > 0 && tcp_send_recv_timeout(NP_BGFT_HELPER_PORT, req, (size_t)rl, resp, sizeof(resp), 5)) {
            if (strncmp(resp, "CLEANED", 7) == 0) cleaned++;
        }
    }
    return cleaned;
}

bool np_install_mod(const NpGame *g, NpMod *m, char *msg_buf, size_t msg_cap) {
    g_mod_cancel = 0;
    if (!g || !m || !m->url[0]) return false;
    if (strcasecmp(m->format, "pkg") == 0) {
        char dtitle[160];
        snprintf(dtitle, sizeof(dtitle), "%s — %s", g->title, m->name);
        return np_dpi_install_url(m->url, dtitle, g->icon_url, msg_buf, msg_cap);
    }
    /* Streaming ZIP or multi-GB NPAK mod: download straight to disk (128 KB RAM!) then extract via helper */
    if (!np_bgft_helper_ensure_started()) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Background helper not ready (enable elfldr 9021)");
        return false;
    }
    bool is_npak = (strcasecmp(m->format, "npak") == 0);
    char idir[256];
    if (m->install_dir[0] == '/') {
        strncpy(idir, m->install_dir, sizeof(idir) - 1);
        idir[sizeof(idir) - 1] = '\0';
    } else if (g->data_dir[0]) {
        snprintf(idir, sizeof(idir), "/data/%s", g->data_dir);
    } else {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "No install folder configured for add-on");
        return false;
    }
    char mp[256];
    build_mod_manifest_path(g, m, mp, sizeof(mp));

    char local_proxy[512];
    bool has_proxy = np_try_worker_local_proxy(m->url, local_proxy, sizeof(local_proxy));

    /* Ultra-fast 1-Pass 8x Parallel Stream-Extract for .npak (ZERO temp file on disk, 2x faster!) */
    if (is_npak && has_proxy) {
        char sreq[1024], sresp[96];
        int srl = snprintf(sreq, sizeof(sreq), "STREAM_MOD_NPAK|%s|%s|%s\n", local_proxy, idir, mp);
        if (srl > 0 && tcp_send_recv_timeout(NP_BGFT_HELPER_PORT, sreq, (size_t)srl, sresp, sizeof(sresp), 15) &&
            strncmp(sresp, "OK", 2) == 0) {
            mod_prog_set(3, 0, 0, 0);
            bool ext_ok = false;
            for (int iter = 0; iter < 28800; iter++) {
                if (g_mod_cancel) {
                    char cresp[32];
                    (void)tcp_send_recv_timeout(NP_BGFT_HELPER_PORT, "NPAK_CANCEL\n", 12, cresp, sizeof(cresp), 3);
                    mod_prog_set(0, 0, 0, 0);
                    if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Download cancelled");
                    return false;
                }
                usleep(500000);
                char stresp[128];
                if (!tcp_send_recv_timeout(NP_BGFT_HELPER_PORT, "NPAK_STATUS\n", 12, stresp, sizeof(stresp), 5))
                    continue;
                if (strncmp(stresp, "STREAM ", 7) == 0) {
                    unsigned long long cmb = 0, tmb = 0, umb = 0;
                    int files = 0;
                    unsigned kbps = 0;
                    if (sscanf(stresp + 7, "%llu %llu %llu %d %u", &cmb, &tmb, &umb, &files, &kbps) >= 2) {
                        mod_prog_set(3, cmb * 1024ULL * 1024ULL, tmb * 1024ULL * 1024ULL, kbps);
                    }
                } else if (strncmp(stresp, "DONE ", 5) == 0) {
                    ext_ok = true;
                    break;
                } else if (strncmp(stresp, "ERR", 3) == 0 || strncmp(stresp, "IDLE", 4) == 0) {
                    break;
                }
            }
            mod_prog_set(0, 0, 0, 0);
            if (ext_ok) {
                m->installed = true;
                if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Add-on installed: %s!", m->name);
                return true;
            }
            if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Add-on stream-install failed");
            return false;
        }
    }

    char zpath[256];
    snprintf(zpath, sizeof(zpath), NP_DATA_DIR "/.mod_%s.%s", m->id, is_npak ? "npak" : "zip");
    int st = 0;
    uint64_t dl_bytes = 0;
    bool dl_ok = false;

    if (has_proxy) {
        dl_ok = local_http_download_to_file(local_proxy, zpath, &st, &dl_bytes);
    }
    if (!dl_ok) {
        /* Fallback: direct single-stream HTTP2 download to disk */
        dl_ok = http2_download_to_file(m->url, zpath, 0, &st, &dl_bytes);
    }
    if (!dl_ok || dl_bytes < 16) {
        unlink(zpath);
        mod_prog_set(0, 0, 0, 0);
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Failed to download add-on (HTTP %d)", st);
        return false;
    }

    mod_prog_set(2, 0, 0, 0);
    char req[768], resp[96];
    int rl = snprintf(req, sizeof(req), "%s|%s|%s|%s\n",
                      is_npak ? "INSTALL_MOD_NPAK" : "INSTALL_MOD_ZIP", zpath, idir, mp);
    if (rl > 0 && tcp_send_recv_timeout(NP_BGFT_HELPER_PORT, req, (size_t)rl, resp, sizeof(resp),
                                        is_npak ? 30 : 60) &&
        strncmp(resp, "OK", 2) == 0) {
        if (is_npak && strstr(resp, "ASYNC") != NULL) {
            /* Poll non-blocking background extraction progress (never freezes port 12840 or UI!) */
            bool ext_ok = false;
            for (int iter = 0; iter < 28800; iter++) { /* up to 30 min max */
                usleep(500000);
                char sresp[96];
                if (!tcp_send_recv_timeout(NP_BGFT_HELPER_PORT, "NPAK_STATUS\n", 12, sresp, sizeof(sresp), 5))
                    continue;
                if (strncmp(sresp, "BUSY ", 5) == 0) {
                    unsigned long long mb = 0;
                    int files = 0;
                    if (sscanf(sresp + 5, "%llu %d", &mb, &files) >= 1) {
                        mod_prog_set(2, mb * 1024ULL * 1024ULL, (uint64_t)files, 0);
                    }
                } else if (strncmp(sresp, "DONE ", 5) == 0) {
                    ext_ok = true;
                    break;
                } else if (strncmp(sresp, "ERR", 3) == 0 || strncmp(sresp, "IDLE", 4) == 0) {
                    break;
                }
            }
            mod_prog_set(0, 0, 0, 0);
            if (ext_ok) {
                m->installed = true;
                if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Add-on installed: %s!", m->name);
                return true;
            }
            unlink(zpath);
            if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Add-on extraction failed");
            return false;
        }
        mod_prog_set(0, 0, 0, 0);
        m->installed = true;
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Add-on installed: %s!", m->name);
        return true;
    }
    unlink(zpath);
    mod_prog_set(0, 0, 0, 0);
    if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Add-on extraction failed");
    return false;
}

bool np_remove_mod(const NpGame *g, NpMod *m, char *msg_buf, size_t msg_cap) {
    if (!g || !m) return false;
    if (strcasecmp(m->format, "zip") != 0 && strcasecmp(m->format, "npak") != 0) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "PKG mods are replaced by reinstalling the base patch");
        return false;
    }
    if (!np_bgft_helper_ping() && !np_bgft_helper_deploy_via_elfldr()) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Background helper not ready");
        return false;
    }
    char mp[256];
    build_mod_manifest_path(g, m, mp, sizeof(mp));
    char req[320], resp[96];
    int rl = snprintf(req, sizeof(req), "REMOVE_MOD_ZIP|%s\n", mp);
    if (rl > 0 && tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rl, resp, sizeof(resp)) &&
        strncmp(resp, "OK", 2) == 0) {
        m->installed = false;
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Mod removed: %s", m->name);
        return true;
    }
    if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Could not remove mod");
    return false;
}

static bool url_ends_with_zip(const char *url) {
    if (!url || !url[0]) return false;
    const char *q = strchr(url, '?');
    size_t len = q ? (size_t)(q - url) : strlen(url);
    return (len >= 4 && strncasecmp(url + len - 4, ".zip", 4) == 0);
}

static void trigger_shadowmount_scan_best_effort(void) {
    const char *req =
        "POST /api/v1/scan HTTP/1.1\r\n"
        "Host: 127.0.0.1:10101\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: 2\r\n"
        "Connection: close\r\n\r\n"
        "{}";
    char resp[128];
    (void)tcp_send_recv_timeout(10101, req, strlen(req), resp, sizeof(resp), 2);
}

static bool np_dpi_install_url(const char *pkg_url, const char *display_title,
                               const char *icon_url, char *err_buf, size_t err_cap) {
    if (!pkg_url || !pkg_url[0]) {
        snprintf(err_buf, err_cap, "Empty PKG URL");
        return false;
    }
    const char *title = (display_title && display_title[0]) ? display_title : "NextPort Game";
    const char *icon_src = icon_url ? icon_url : "";

    /* Direct GitHub / Homebrew ZIP Port installer (e.g. SP Football Life 27 -> /data/homebrew/PPSA27027) */
    if (url_ends_with_zip(pkg_url)) {
        if (!np_bgft_helper_ensure_started()) {
            snprintf(err_buf, err_cap, "Background helper not ready (enable elfldr 9021)");
            return false;
        }
        const char *zpath = NP_DATA_DIR "/.hb_port_install.zip";
        int st = 0;
        uint64_t dl_bytes = 0;
        uint64_t known_tot = g_hb_dl_sink ? g_hb_dl_sink->total : 0;
        bool dl_ok = false;

        /* Fast 8-connection parallel download via np_bgft_helper DL_PKG (4-6x faster than single HTTP/2 stream!) */
        {
            char cdn_url[2048] = {0};
            resolve_redirect_once(pkg_url, "", cdn_url, sizeof(cdn_url));
            if (cdn_url[0]) {
                uint64_t probe_sz = known_tot;
                (void)probe_range_support(cdn_url, "", &probe_sz);
                if (probe_sz > 0) {
                    if (g_hb_dl_sink) g_hb_dl_sink->total = probe_sz;
                    char dreq[2400], dresp[96];
                    int drl = snprintf(dreq, sizeof(dreq), "DL_PKG|%s|0|%llu|%s\n",
                                       zpath, (unsigned long long)probe_sz, cdn_url);
                    if (drl > 0 && drl < (int)sizeof(dreq) &&
                        tcp_send_recv_timeout(NP_BGFT_HELPER_PORT, dreq, (size_t)drl, dresp, sizeof(dresp), 10) &&
                        strncmp(dresp, "OK", 2) == 0) {
                        for (int it = 0; it < 2400; it++) {
                            usleep(250000);
                            char sresp[160];
                            if (!tcp_send_recv_timeout(NP_BGFT_HELPER_PORT, "DL_PKG_STATUS\n", 14, sresp, sizeof(sresp), 5))
                                continue;
                            int dst = 0, derr = 0;
                            unsigned long long cur = 0, tot = 0;
                            unsigned kbps = 0;
                            if (strncmp(sresp, "OK ", 3) == 0 &&
                                sscanf(sresp + 3, "%d %llu %llu %u %d", &dst, &cur, &tot, &kbps, &derr) >= 4) {
                                if (g_hb_dl_sink) {
                                    g_hb_dl_sink->downloaded = cur;
                                    if (tot > 0) g_hb_dl_sink->total = tot;
                                    g_hb_dl_sink->speed_mbps = (double)kbps / 1024.0;
                                }
                                if (dst == 2) {
                                    dl_bytes = cur ? cur : probe_sz;
                                    dl_ok = (dl_bytes >= 1024);
                                    break;
                                } else if (dst != 1) {
                                    break;
                                }
                            }
                        }
                    }
                }
            }
        }
        if (!dl_ok) {
            dl_ok = http2_download_to_file(pkg_url, zpath, known_tot, &st, &dl_bytes) && dl_bytes >= 1024;
        }
        if (!dl_ok) {
            unlink(zpath);
            snprintf(err_buf, err_cap, "Failed to download port ZIP (HTTP %d)", st);
            return false;
        }
        if (g_hb_dl_sink) {
            g_hb_dl_sink->downloaded = dl_bytes;
            g_hb_dl_sink->total = dl_bytes;
            g_hb_dl_sink->status = NP_DL_INSTALLING;
            snprintf(g_hb_dl_sink->status_msg, sizeof(g_hb_dl_sink->status_msg), "Extracting port...");
        }
        char req[512], resp[96];
        int rl = snprintf(req, sizeof(req), "INSTALL_MOD_ZIP|%s|/data/homebrew|/data/homebrew/.np_hb_last.list\n", zpath);
        if (rl > 0 && tcp_send_recv_timeout(NP_BGFT_HELPER_PORT, req, (size_t)rl, resp, sizeof(resp), 180) &&
            strncmp(resp, "OK", 2) == 0) {
            /* Stamp installed version if URL contains PPSAxxxxx and vX.Y.Z */
            char tid[16] = {0};
            const char *pp = strstr(pkg_url, "PPSA");
            const char *vp = strstr(pkg_url, "/v");
            if (pp && strlen(pp) >= 9) {
                memcpy(tid, pp, 9);
                if (vp) {
                    char ver[32] = {0};
                    vp += 2;
                    size_t vi = 0;
                    while (vp[vi] && vp[vi] != '/' && vp[vi] != '?' && vi + 1 < sizeof(ver)) { ver[vi] = vp[vi]; vi++; }
                    if (ver[0]) {
                        char vpath[128];
                        snprintf(vpath, sizeof(vpath), "/data/homebrew/%s/.np_ver", tid);
                        FILE *vf = fopen(vpath, "wb");
                        if (vf) { fprintf(vf, "%s\n", ver); fclose(vf); }
                    }
                }
            }
            if (g_hb_dl_sink) {
                snprintf(g_hb_dl_sink->status_msg, sizeof(g_hb_dl_sink->status_msg), "Mounting via ShadowMount+...");
            }
            trigger_shadowmount_scan_best_effort();
            /* Wait briefly (up to 20s) for ShadowMount+ to mount the tile so Launch works on 1st press! */
            if (tid[0]) {
                char ereq[64], eresp[64];
                int erlen = snprintf(ereq, sizeof(ereq), "EXISTS|%s\n", tid);
                for (int w = 0; w < 20; w++) {
                    usleep(1000000);
                    if (erlen > 0 && tcp_send_recv_timeout(NP_BGFT_HELPER_PORT, ereq, (size_t)erlen, eresp, sizeof(eresp), 3) &&
                        strncmp(eresp, "OK 1", 4) == 0) {
                        break;
                    }
                }
            }
            return true;
        }
        unlink(zpath);
        snprintf(err_buf, err_cap, "Failed to extract homebrew port ZIP");
        return false;
    }

    char dpi_target[512];
    if (np_try_worker_local_proxy(pkg_url, dpi_target, sizeof(dpi_target))) {
        /* Resolved via 1 Cloudflare Worker call -> streaming directly from HF CDN through helper proxy! */
    } else {
        if (g_last_resolve_http_status == 503) {
            snprintf(err_buf, err_cap, "Server maintenance — downloads temporarily paused");
            return false;
        }
        if (g_last_resolve_http_status == -1) {
            snprintf(err_buf, err_cap, "No internet connection — check PS5 network");
            return false;
        }
        char resolved[NP_MAX_URL];
        char cookie[192];
        if (!np_resolve_pkg_url(pkg_url, resolved, sizeof(resolved), cookie, sizeof(cookie))) {
            snprintf(err_buf, err_cap, "Could not resolve download link — check internet connection");
            return false;
        }

        /* Fast-path: direct short CDN URLs (e.g. Cloudflare Workers / R2 / direct .pkg hosts)
         * do NOT redirect, so skip the extra TLS round-trip for instant BGFT queueing! */
        bool known_direct = (!cookie[0] && strlen(resolved) < 480 &&
                             !strstr(resolved, "huggingface.co") &&
                             !strstr(resolved, "github.com") &&
                             !strstr(resolved, "gofile.io"));
        if (known_direct) {
            strncpy(dpi_target, resolved, sizeof(dpi_target) - 1);
            dpi_target[sizeof(dpi_target) - 1] = '\0';
        } else {
            char cdn_url[2048];
            resolve_redirect_once(resolved, cookie, cdn_url, sizeof(cdn_url));

            bool is_direct_short = (!cookie[0] && strlen(cdn_url) < 480 && strcmp(cdn_url, resolved) == 0);
            if (is_direct_short) {
                strncpy(dpi_target, cdn_url, sizeof(dpi_target) - 1);
                dpi_target[sizeof(dpi_target) - 1] = '\0';
            } else {
                uint64_t total_sz = 0;
                (void)probe_range_support(cdn_url, cookie, &total_sz);
                if (ensure_proxy_started() && total_sz > 0) {
                    strncpy(g_proxy_cdn_url, cdn_url, sizeof(g_proxy_cdn_url) - 1);
                    g_proxy_cdn_url[sizeof(g_proxy_cdn_url) - 1] = '\0';
                    strncpy(g_proxy_cookie, cookie, sizeof(g_proxy_cookie) - 1);
                    g_proxy_cookie[sizeof(g_proxy_cookie) - 1] = '\0';
                    g_proxy_total_size = total_sz;
                    snprintf(dpi_target, sizeof(dpi_target), "http://127.0.0.1:%d/nextport.pkg", NP_PROXY_PORT);
                } else {
                    strncpy(dpi_target, resolved, sizeof(dpi_target) - 1);
                    dpi_target[sizeof(dpi_target) - 1] = '\0';
                }
            }
        }
    }

    /* Attach Worker auth query token for Sony BGFT (which does not send custom headers). */
    char wkey[64];
    bool has_wkey = np_decode_worker_key(wkey, sizeof(wkey));
    if (has_wkey && strstr(dpi_target, NP_WORKER_HOST) != NULL && strstr(dpi_target, "k=") == NULL) {
        size_t cur_len = strlen(dpi_target);
        const char *sep = strchr(dpi_target, '?') ? "&k=" : "?k=";
        if (cur_len + strlen(sep) + strlen(wkey) + 1 < sizeof(dpi_target)) {
            strcat(dpi_target, sep);
            strcat(dpi_target, wkey);
        }
    }
    if (g_vip_header_val[0] && strstr(dpi_target, NP_WORKER_HOST) != NULL && strstr(dpi_target, "vip=") == NULL) {
        size_t cur_len = strlen(dpi_target);
        const char *vsep = strchr(dpi_target, '?') ? "&vip=" : "?vip=";
        if (cur_len + strlen(vsep) + strlen(g_vip_header_val) + 1 < sizeof(dpi_target)) {
            strcat(dpi_target, vsep);
            strcat(dpi_target, g_vip_header_val);
        }
    }

    char icon_target[512];
    strncpy(icon_target, icon_src, sizeof(icon_target) - 1);
    icon_target[sizeof(icon_target) - 1] = '\0';
    if (has_wkey && strstr(icon_target, NP_WORKER_HOST) != NULL && strstr(icon_target, "k=") == NULL) {
        size_t cur_len = strlen(icon_target);
        const char *sep = strchr(icon_target, '?') ? "&k=" : "?k=";
        if (cur_len + strlen(sep) + strlen(wkey) + 1 < sizeof(icon_target)) {
            strcat(icon_target, sep);
            strcat(icon_target, wkey);
        }
    }
    np_wipe_buf(wkey, sizeof(wkey));

    /* Tier 1: Try Direct Sony BGFT if privileged libSceAppInstUtil is available in this environment */
    if (g_fn_install_by_pkg) {
        memset(&g_playgo_info, 0, sizeof(g_playgo_info));
        NpAppInstallPkgInfo pkg_info;
        memset(&pkg_info, 0, sizeof(pkg_info));
        NpBgftMetaInfo meta;
        memset(&meta, 0, sizeof(meta));
        meta.uri                = dpi_target;
        meta.ex_uri             = "";
        meta.playgo_scenario_id = "";
        meta.content_id         = "";
        meta.content_name       = title;
        meta.icon_url           = icon_target;
        int rc = g_fn_install_by_pkg(&meta, &pkg_info, &g_playgo_info);
        FILE *bf = np_data_fs_safe() ? fopen(NP_DATA_DIR "/bgft.log", "ab") : NULL;
        if (bf) {
            fprintf(bf, "install_by_pkg rc=0x%08x title=%s\n",
                    (unsigned)rc, meta.content_name);
            fclose(bf);
        }
        if (rc == 0) {
            if (pkg_info.content_id[0]) {
                strncpy(g_last_bgft_cid, pkg_info.content_id, sizeof(g_last_bgft_cid) - 1);
                g_last_bgft_cid[sizeof(g_last_bgft_cid) - 1] = '\0';
            }
            return true;
        }
        if ((unsigned)rc == 0x80b21104u) {
            snprintf(err_buf, err_cap, "Not enough free storage space on PS5");
            return false;
        }
        if ((unsigned)rc == 0x80b21401u) {
            snprintf(err_buf, err_cap, "Install Base Game first!");
            return false;
        }
        if ((unsigned)rc == 0x80b21605u) {
            if (title && strstr(title, "(Update") != NULL) {
                snprintf(err_buf, err_cap, "Old patch active - use Manage -> Uninstall Game Only & reinstall");
            } else {
                snprintf(err_buf, err_cap, "Already installed on PS5!");
            }
            return false;
        }
    }

    /* Tier 1.5: NextPort BGFT Helper Payload (auto-deployed via elfldr 127.0.0.1:9021 -> 127.0.0.1:12805) */
    if (np_bgft_helper_install_url(dpi_target, title, icon_target, err_buf, err_cap)) {
        return true;
    }
    if (err_buf && strstr(err_buf, "80b21104") != NULL) {
        snprintf(err_buf, err_cap, "Not enough free storage space on PS5");
        return false;
    }
    if (err_buf && strstr(err_buf, "80b21401") != NULL) {
        snprintf(err_buf, err_cap, "Install Base Game first!");
        return false;
    }
    if (err_buf && strstr(err_buf, "80b21605") != NULL) {
        snprintf(err_buf, err_cap, "Already installed on PS5!");
        return false;
    }
    if (err_buf && strncmp(err_buf, "BGFT Helper:", 12) == 0) {
        return false;
    }

    /* Tier 2: etaHEN DPI v2 (port 12800) with x-www-form-urlencoded url + content_name + icon_url */
    char enc_url[1024], enc_name[384], enc_icon[1024];
    url_encode_form(dpi_target, enc_url, sizeof(enc_url));
    url_encode_form(title, enc_name, sizeof(enc_name));
    url_encode_form(icon_target, enc_icon, sizeof(enc_icon));

    char form_body[2560];
    int blen = snprintf(form_body, sizeof(form_body),
                        "url=%s&content_name=%s&icon_url=%s",
                        enc_url, enc_name, enc_icon);

    char http_req[3072];
    int rlen = snprintf(http_req, sizeof(http_req),
                        "POST / HTTP/1.1\r\n"
                        "Host: 127.0.0.1:12800\r\n"
                        "Content-Type: application/x-www-form-urlencoded\r\n"
                        "Content-Length: %d\r\n"
                        "Connection: close\r\n\r\n%s",
                        blen, form_body);

    char resp[512];
    if (tcp_send_recv(12800, http_req, (size_t)rlen, resp, sizeof(resp))) {
        if (strstr(resp, "SUCCESS") || strstr(resp, "\"res\":\"0\"") || strstr(resp, "\"res\": 0")) {
            return true;
        }
    }

    /* 2. Fallback: etaHEN DPI v1 (port 9090) raw JSON with url + content_name + icon_url */
    char v1_req[960];
    int v1len = snprintf(v1_req, sizeof(v1_req),
                         "{\"url\":\"%s\",\"content_name\":\"%s\",\"icon_url\":\"%s\"}\n",
                         dpi_target, title, icon_target);
    if (tcp_send_recv(9090, v1_req, (size_t)v1len, resp, sizeof(resp))) {
        if (strstr(resp, "0") || strstr(resp, "ok")) return true;
    }

    snprintf(err_buf, err_cap, "Enable elfldr (port 9021) or etaHEN DPI v2 in Settings");
    return false;
}

static bool np_read_installed_content_version(const char *title_id, char *out_ver, size_t out_cap);
static int  np_cmp_ver(const char *a, const char *b);

static bool np_bgft_helper_watch_patch_step(const char *tid, const char *req_ver,
                                            const char *to_ver, const char *patch_url,
                                            const char *game_title, const char *icon_url,
                                            const char *base_cid) {
    if (!tid || !tid[0] || !patch_url || !patch_url[0]) return false;
    if (!np_bgft_helper_ensure_started()) return false;

    char patch_target[512];
    if (!np_try_worker_local_proxy(patch_url, patch_target, sizeof(patch_target))) {
        strncpy(patch_target, patch_url, sizeof(patch_target) - 1);
        patch_target[sizeof(patch_target) - 1] = '\0';
    }

    char icon_target[512];
    strncpy(icon_target, icon_url ? icon_url : "", sizeof(icon_target) - 1);
    icon_target[sizeof(icon_target) - 1] = '\0';

    char wkey[64];
    bool has_wkey = np_decode_worker_key(wkey, sizeof(wkey));
    if (has_wkey && strstr(patch_target, NP_WORKER_HOST) != NULL && strstr(patch_target, "k=") == NULL) {
        const char *sep = strchr(patch_target, '?') ? "&k=" : "?k=";
        if (strlen(patch_target) + strlen(sep) + strlen(wkey) + 1 < sizeof(patch_target)) {
            strcat(patch_target, sep);
            strcat(patch_target, wkey);
        }
    }
    if (has_wkey && strstr(icon_target, NP_WORKER_HOST) != NULL && strstr(icon_target, "k=") == NULL) {
        const char *sep = strchr(icon_target, '?') ? "&k=" : "?k=";
        if (strlen(icon_target) + strlen(sep) + strlen(wkey) + 1 < sizeof(icon_target)) {
            strcat(icon_target, sep);
            strcat(icon_target, wkey);
        }
    }
    np_wipe_buf(wkey, sizeof(wkey));

    char ptitle[192];
    if (to_ver && to_ver[0]) {
        snprintf(ptitle, sizeof(ptitle), "%s (Update v%s)",
                 (game_title && game_title[0]) ? game_title : "NextPort Game", to_ver);
    } else {
        snprintf(ptitle, sizeof(ptitle), "%s (Update)",
                 (game_title && game_title[0]) ? game_title : "NextPort Game");
    }

    char req[1664], resp[96];
    int rlen = snprintf(req, sizeof(req), "WATCH_PATCH|%s|%s|%s|%s|%s|%s|%s\n",
                        tid, to_ver ? to_ver : "", patch_target, ptitle, icon_target,
                        base_cid ? base_cid : "", req_ver ? req_ver : "");
    if (rlen <= 0 || (size_t)rlen >= sizeof(req)) return false;
    if (tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp))) {
        return (strncmp(resp, "OK", 2) == 0);
    }
    return false;
}

bool np_dpi_install_patch(const NpGame *game, char *err_buf, size_t err_cap) {
    if (!game || (!game->patch_url[0] && game->patch_count <= 0)) {
        snprintf(err_buf, err_cap, "No update available for this game");
        return false;
    }

    /* Sequential Patch Chain: pick the exact step matching the console's installed version,
     * install it immediately, and auto-chain any remaining steps via WATCH_PATCH! */
    if (game->patch_count > 0) {
        char cur_ver[32] = {0};
        if (!np_read_installed_content_version(game->id, cur_ver, sizeof(cur_ver))) {
            strncpy(cur_ver, game->installed_ver, sizeof(cur_ver) - 1);
        }
        int start = -1;
        /* 1. Prefer exact from_ver match (e.g. installed 1.03 -> step 1.03->1.04) */
        for (int k = 0; k < game->patch_count; k++) {
            if (game->patches[k].from_ver[0] && cur_ver[0] &&
                np_cmp_ver(cur_ver, game->patches[k].from_ver) == 0) {
                start = k;
                break;
            }
        }
        /* 2. Fallback: first step whose to_ver > installed version */
        if (start < 0) {
            for (int k = 0; k < game->patch_count; k++) {
                if (!cur_ver[0] || np_cmp_ver(cur_ver, game->patches[k].to_ver) < 0) {
                    start = k;
                    break;
                }
            }
        }
        if (start < 0) {
            snprintf(err_buf, err_cap, "Already up to date!");
            return false;
        }
        const NpPatchStep *st = &game->patches[start];
        char ptitle[192];
        snprintf(ptitle, sizeof(ptitle), "%s (Update v%s)",
                 game->title[0] ? game->title : "NextPort Game",
                 st->to_ver[0] ? st->to_ver : game->patch_version);
        if (!np_dpi_install_url(st->url, ptitle, game->icon_url, err_buf, err_cap)) {
            return false;
        }
        /* Automatically queue all subsequent steps in the chain (each waits for its exact from_ver) */
        for (int k = start + 1; k < game->patch_count; k++) {
            const NpPatchStep *nx = &game->patches[k];
            (void)np_bgft_helper_watch_patch_step(game->id, nx->from_ver, nx->to_ver,
                                                  nx->url, game->title, game->icon_url, "");
        }
        return true;
    }

    char ptitle[192];
    if (game->patch_version[0]) {
        snprintf(ptitle, sizeof(ptitle), "%s (Update v%s)",
                 game->title[0] ? game->title : "NextPort Game", game->patch_version);
    } else {
        snprintf(ptitle, sizeof(ptitle), "%s (Update)",
                 game->title[0] ? game->title : "NextPort Game");
    }
    return np_dpi_install_url(game->patch_url, ptitle, game->icon_url, err_buf, err_cap);
}

static void *np_auto_patch_watcher_thread(void *arg) {
    NpGame *g = (NpGame *)arg;
    /* Sony BGFT returns 0x80b21401 if a delta patch is submitted while Base PKG is still downloading.
     * Wait until Base PKG finishes installing (param.json appears & BGFT accepts the patch), up to 30 min. */
    for (int tries = 0; tries < 450; tries++) {
        sleep(4);
        char ver[32] = {0};
        if (!np_read_installed_content_version(g->id, ver, sizeof(ver))) {
            continue;
        }
        if (g->patch_version[0] && np_cmp_ver(ver, g->patch_version) >= 0) {
            break; /* Already at or above patch_version */
        }
        char perr[128] = {0};
        if (np_dpi_install_patch(g, perr, sizeof(perr))) {
            break; /* Patch accepted by BGFT! */
        }
    }
    free(g);
    return NULL;
}

static bool np_bgft_helper_watch_patch(const NpGame *game) {
    if (!game || !game->id[0]) return false;
    if (game->patch_count > 0) {
        bool any = false;
        for (int k = 0; k < game->patch_count; k++) {
            const NpPatchStep *st = &game->patches[k];
            if (np_bgft_helper_watch_patch_step(game->id, st->from_ver, st->to_ver,
                                                st->url, game->title, game->icon_url,
                                                (k == 0) ? g_last_bgft_cid : "")) {
                any = true;
            }
        }
        return any;
    }
    if (!game->patch_url[0]) return false;
    return np_bgft_helper_watch_patch_step(game->id, "", game->patch_version,
                                           game->patch_url, game->title, game->icon_url,
                                           g_last_bgft_cid);
}

bool np_dpi_install_pkg(const NpGame *game, char *err_buf, size_t err_cap) {
    if (!game || !game->pkg_url[0]) {
        snprintf(err_buf, err_cap, "Empty PKG URL");
        return false;
    }
    g_last_bgft_cid[0] = '\0';
    strncpy(g_last_bgft_tid, game->id, sizeof(g_last_bgft_tid) - 1);
    g_last_bgft_tid[sizeof(g_last_bgft_tid) - 1] = '\0';
    if (!np_dpi_install_url(game->pkg_url, game->title, game->icon_url, err_buf, err_cap)) {
        g_last_bgft_tid[0] = '\0';
        return false;
    }
    bgft_watch_register(game->id, g_last_bgft_cid, game->title);
    /* Sony PS Store style: hand off delta patch watching to the persistent background helper daemon
     * so the update auto-installs as soon as Base PKG completes — EVEN IF NextPort Store is closed!
     * Fallback to in-process watcher thread if helper daemon is unavailable. */
    if (game->patch_url[0]) {
        if (!np_bgft_helper_watch_patch(game)) {
            NpGame *copy = (NpGame *)malloc(sizeof(NpGame));
            if (copy) {
                memcpy(copy, game, sizeof(NpGame));
                copy->icon.pixels = NULL;
                copy->bg.pixels = NULL;
                pthread_t th;
                if (pthread_create(&th, NULL, np_auto_patch_watcher_thread, copy) == 0) {
                    pthread_detach(th);
                } else {
                    free(copy);
                }
            }
        }
    }
    return true;
}

typedef struct {
    NpApp *app;
    char url[NP_MAX_URL];
    char dest[256];
    char title[128];
    char id[32];
} DlThreadArgs;

extern int sceHttp2DeleteRequest(int req_id);
extern int sceHttp2DeleteTemplate(int tmpl_id);

/* 6-Part Continuous Stream Turbo Downloader + Fast Sequential NVMe Merge:
 * - Each of 6 workers makes ONE continuous HTTP/1.1 Range request (zero TCP slow-start resets!)
 *   and writes 100% sequentially to its own /data/pkg/<id>.part<i> (zero UFS sparse-file stall!).
 * - Keeps 40-50+ MB/s sustained from 0% all the way to 100%!
 * - At 100%, appends part1..part5 sequentially onto part0 (3-5s on PS5 NVMe) and renames to .pkg! */
#define NP_DL_WORKERS_STD 4
#define NP_DL_WORKERS_VIP 10
#define NP_DL_WORKERS_MAX 10
#define NP_DL_BUF_SZ  (1024 * 1024) /* 1 MB static BSS buffer per worker (10 MB max) */

static uint8_t g_dl_bufs[NP_DL_WORKERS_MAX][NP_DL_BUF_SZ];

typedef struct {
    NpDownloadState *dl;
    int id;
    const char *url;
    const char *cookie;
    char part_path[280];
    uint64_t start;
    uint64_t end;
    volatile int error;
    volatile int last_rc;
    volatile int last_status;
} PartWorkerArgs;

static void *part_worker_main(void *arg) {
    PartWorkerArgs *w = (PartWorkerArgs *)arg;
    NpDownloadState *dl = w->dl;
    uint8_t *wbuf = g_dl_bufs[w->id];

    int fd = open(w->part_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) { w->error = 2; return NULL; }

    int tmpl = p_http2_create_tmpl(g_http_ctx, "Mozilla/5.0 (PlayStation 5) NextPortStore/1.0", 2, 1);
    if (tmpl < 0) tmpl = p_http2_create_tmpl(g_http_ctx, "Mozilla/5.0 (PlayStation 5) NextPortStore/1.0", 3, 1);
    if (tmpl < 0) { close(fd); w->last_rc = tmpl; w->error = 1; return NULL; }
    (void)p_http2_set_redirect(tmpl, 1);
    (void)p_http2_set_conn_to(tmpl, 15000000u);
    (void)p_http2_set_recv_to(tmpl, 30000000u);

    uint64_t cur = w->start;
    int retries = 0;

    while (cur <= w->end && !dl->cancel_requested) {
        int req = p_http2_create_req(tmpl, "GET", w->url, 0);
        if (req < 0) { w->last_rc = req; w->error = 1; break; }

        char range_hdr[96];
        snprintf(range_hdr, sizeof(range_hdr), "bytes=%llu-%llu",
                 (unsigned long long)cur, (unsigned long long)w->end);
        (void)p_http2_add_hdr(req, "Range", range_hdr, 0);
        if (w->cookie && w->cookie[0]) {
            (void)p_http2_add_hdr(req, "Cookie", w->cookie, 0);
        }

        int rc = p_http2_send_req(req, NULL, 0);
        if (rc < 0) {
            w->last_rc = rc;
            p_http2_del_req(req);
            if (++retries > 4) { w->error = 1; break; }
            usleep(250000);
            continue;
        }

        int status = 0;
        (void)p_http2_status(req, &status);
        w->last_status = status;
        if (status != 206 && status != 200) {
            p_http2_del_req(req);
            if (++retries > 4) { w->error = 1; break; }
            usleep(250000);
            continue;
        }

        size_t buffered = 0;
        bool stream_err = false;
        struct timespec wt0, wtnow;
        clock_gettime(CLOCK_MONOTONIC, &wt0);
        uint64_t w_bytes = 0;

        while (cur <= w->end && !dl->cancel_requested) {
            size_t space = NP_DL_BUF_SZ - buffered;
            uint64_t remain = (w->end - cur) + 1;
            if ((uint64_t)space > remain) space = (size_t)remain;

            if (dl->pause_requested && !dl->cancel_requested) {
                /* Flush buffered bytes to disk before pausing cleanly */
                if (buffered > 0) {
                    size_t off = 0;
                    while (off < buffered) {
                        ssize_t wn = write(fd, wbuf + off, buffered - off);
                        if (wn <= 0) { w->error = 2; stream_err = true; break; }
                        off += (size_t)wn;
                    }
                    buffered = 0;
                }
                while (dl->pause_requested && !dl->cancel_requested) {
                    usleep(100000);
                }
                if (dl->cancel_requested) break;
                clock_gettime(CLOCK_MONOTONIC, &wt0);
                w_bytes = 0;
                continue;
            }

            int n = p_http2_read(req, wbuf + buffered, space);
            if (n < 0) { w->last_rc = n; stream_err = true; break; }
            if (n == 0) break;

            buffered += (size_t)n;
            cur += (uint64_t)n;
            w_bytes += (uint64_t)n;
            __sync_fetch_and_add(&dl->downloaded, (uint64_t)n);

            if (buffered >= NP_DL_BUF_SZ || cur > w->end) {
                size_t off = 0;
                while (off < buffered) {
                    ssize_t wn = write(fd, wbuf + off, buffered - off);
                    if (wn <= 0) { w->error = 2; stream_err = true; break; }
                    off += (size_t)wn;
                }
                if (w->error) break;
                buffered = 0;
            }

            /* Smart Stall-Recovery: if this socket's TCP window collapsed (< 1.5 MB/s for 4s),
             * flush & reconnect seamlessly from 'cur' to restore full speed! */
            clock_gettime(CLOCK_MONOTONIC, &wtnow);
            double wdt = (double)(wtnow.tv_sec - wt0.tv_sec) + (double)(wtnow.tv_nsec - wt0.tv_nsec) * 1e-9;
            if (wdt >= 4.0) {
                double wmbps = ((double)w_bytes / (1024.0 * 1024.0)) / wdt;
                if (wmbps < 1.5 && cur <= w->end) {
                    stream_err = true;
                    retries = 0; /* intentional speed-recovery reconnect, not a failure */
                    break;
                }
                wt0 = wtnow;
                w_bytes = 0;
            }
        }

        if (buffered > 0 && !w->error && !dl->cancel_requested) {
            size_t off = 0;
            while (off < buffered) {
                ssize_t wn = write(fd, wbuf + off, buffered - off);
                if (wn <= 0) { w->error = 2; break; }
                off += (size_t)wn;
            }
        }

        p_http2_del_req(req);
        if (w->error) break;
        if (stream_err) {
            if (++retries > 4) { w->error = 1; break; }
            usleep(250000);
            continue;
        }
        break;
    }

    close(fd);
    sceHttp2DeleteTemplate(tmpl);
    return NULL;
}

/* Follow 302/301 redirect ONCE (e.g. huggingface.co -> us.aws.cdn.hf.co) so workers
 * hit the direct CDN URL with keep-alive and ZERO per-block 302 redirect overhead! */
static void resolve_redirect_once(const char *in_url, const char *cookie, char *out_url, size_t out_cap) {
    strncpy(out_url, in_url, out_cap - 1);
    out_url[out_cap - 1] = '\0';

    int tmpl = p_http2_create_tmpl(g_http_ctx, "Mozilla/5.0 (PlayStation 5) NextPortStore/1.0", 2, 1);
    if (tmpl < 0) return;
    (void)p_http2_set_redirect(tmpl, 0); /* Do NOT auto-follow; capture Location header */
    (void)p_http2_set_conn_to(tmpl, 10000000u);
    (void)p_http2_set_recv_to(tmpl, 10000000u);

    int req = p_http2_create_req(tmpl, "HEAD", in_url, 0);
    if (req >= 0) {
        if (cookie && cookie[0]) (void)p_http2_add_hdr(req, "Cookie", cookie, 0);
        if (p_http2_send_req(req, NULL, 0) >= 0) {
            int st = 0;
            (void)p_http2_status(req, &st);
            if (st == 301 || st == 302 || st == 303 || st == 307 || st == 308) {
                char *hdrs = NULL;
                size_t hsz = 0;
                if (sceHttp2GetAllResponseHeaders(req, &hdrs, &hsz) >= 0 && hdrs && hsz > 0) {
                    const char *p = hdrs;
                    const char *end = hdrs + hsz;
                    while (p < end) {
                        if ((end - p) > 9 && strncasecmp(p, "location:", 9) == 0) {
                            p += 9;
                            while (p < end && (*p == ' ' || *p == '\t')) p++;
                            size_t i = 0;
                            while (p < end && *p != '\r' && *p != '\n' && i + 1 < out_cap) {
                                out_url[i++] = *p++;
                            }
                            out_url[i] = '\0';
                            break;
                        }
                        while (p < end && *p != '\n') p++;
                        if (p < end) p++;
                    }
                }
            }
        }
        p_http2_del_req(req);
    }
    sceHttp2DeleteTemplate(tmpl);
}

static bool probe_range_support(const char *url, const char *cookie, uint64_t *out_total) {
    int req = p_http2_create_req(g_tmpl_id, "GET", url, 0);
    if (req < 0) return false;
    (void)p_http2_add_hdr(req, "Range", "bytes=0-0", 0);
    if (cookie && cookie[0]) (void)p_http2_add_hdr(req, "Cookie", cookie, 0);

    if (p_http2_send_req(req, NULL, 0) < 0) { p_http2_del_req(req); return false; }
    int status = 0;
    (void)p_http2_status(req, &status);
    p_http2_del_req(req);

    if (status == 206) {
        /* Also do a quick HEAD for exact Content-Length if not already known */
        int hreq = p_http2_create_req(g_tmpl_id, "HEAD", url, 0);
        if (hreq >= 0) {
            if (cookie && cookie[0]) (void)p_http2_add_hdr(hreq, "Cookie", cookie, 0);
            if (p_http2_send_req(hreq, NULL, 0) >= 0) {
                int has_len = 0;
                uint64_t clen = 0;
                if (p_http2_clen(hreq, &has_len, &clen) >= 0 && clen > 0) {
                    *out_total = clen;
                }
            }
            p_http2_del_req(hreq);
        }
        return (*out_total > 4 * 1024 * 1024);
    }
    return false;
}

static void *dl_thread_main(void *arg) {
    DlThreadArgs *a = (DlThreadArgs *)arg;
    NpDownloadState *dl = &a->app->dl;

    if (!g_http2_ready) {
        snprintf(dl->status_msg, sizeof(dl->status_msg), "PS5 HTTP2 module unavailable");
        dl->status = NP_DL_ERROR;
        free(a);
        return NULL;
    }

    snprintf(dl->status_msg, sizeof(dl->status_msg), "Resolving direct CDN link...");

    /* Zero-Throttle Root-Daemon Direct-to-Disk 8-Worker PKG Download (np_bgft_helper v10):
     * Bypasses PS5 game-process 2 GB UFS write throttle (1.1 MB/s wall) completely AND
     * auto-refreshes 60-minute HF CDN URLs every 45 min with seamless offset resume! */
    if (strstr(a->url, NP_WORKER_HOST) != NULL && np_bgft_helper_ensure_started()) {
        char res_url[600];
        snprintf(res_url, sizeof(res_url), "%s%sresolve=1",
                 a->url, strchr(a->url, '?') ? "&" : "?");
        char *cdn_url = (char *)malloc(2048);
        uint64_t total_sz = dl->total;
        bool got_cdn = false;
        if (cdn_url) {
            cdn_url[0] = '\0';
            uint8_t *rbuf = NULL;
            size_t rlen = 0;
            int rstatus = 0;
            if (np_http_get_mem(res_url, &rbuf, &rlen, &rstatus) && rbuf && rstatus == 200 && rlen > 20) {
                got_cdn = json_get_str((const char *)rbuf, (const char *)rbuf + rlen, "cdn_url", cdn_url, 2048);
                uint64_t rsz = json_get_u64((const char *)rbuf, (const char *)rbuf + rlen, "size");
                if (rsz > 0) total_sz = rsz;
            }
            free(rbuf);
        }
        if (got_cdn && cdn_url[0] && total_sz > 0) {
            dl->total = total_sz;
            /* Pre-flight free space check */
            char dir_chk[256];
            strncpy(dir_chk, a->dest, sizeof(dir_chk) - 1);
            dir_chk[sizeof(dir_chk) - 1] = '\0';
            char *sl = strrchr(dir_chk, '/');
            if (sl && sl != dir_chk) *sl = '\0';
            int dfd = open(dir_chk, O_RDONLY);
            struct statfs sf;
            memset(&sf, 0, sizeof(sf));
            int fstat_ok = (dfd >= 0) ? (_fstatfs(dfd, &sf) == 0 && sf.f_bsize > 0) : 0;
            if (dfd >= 0) close(dfd);
            if (fstat_ok) {
                uint64_t free_b = (uint64_t)(sf.f_bavail > 0 ? sf.f_bavail : 0) * (uint64_t)sf.f_bsize;
                if (free_b < total_sz + 64ULL * 1024ULL * 1024ULL) {
                    snprintf(dl->status_msg, sizeof(dl->status_msg),
                             "Not enough free space (need %.2f GB, free %.2f GB)",
                             (double)total_sz / (1024.0 * 1024.0 * 1024.0),
                             (double)free_b / (1024.0 * 1024.0 * 1024.0));
                    dl->status = NP_DL_ERROR;
                    free(cdn_url);
                    free(a);
                    return NULL;
                }
            }

            char *cmd = (char *)malloc(2600);
            if (cmd) {
                uint64_t cur = 0;
                int retries = 0;
                int final_st = 0;
                int final_err = 0;
                struct timespec t_resolve, tnow;
                clock_gettime(CLOCK_MONOTONIC, &t_resolve);

                snprintf(dl->status_msg, sizeof(dl->status_msg), "Downloading PKG...");
                while (!dl->cancel_requested && cur < total_sz) {
                    int clen = snprintf(cmd, 2600, "DL_PKG|%s|%llu|%llu|%s\n",
                                        a->dest, (unsigned long long)cur, (unsigned long long)total_sz, cdn_url);
                    char resp[128] = {0};
                    if (clen <= 0 || clen >= 2600 ||
                        !tcp_send_recv(NP_BGFT_HELPER_PORT, cmd, (size_t)clen, resp, sizeof(resp)) ||
                        strncmp(resp, "OK ", 3) != 0) {
                        final_st = 3;
                        final_err = 1;
                        break;
                    }

                    uint64_t seg_start = cur;
                    int last_paused = 0;
                    int sent_cancel = 0;
                    int sent_refresh = 0;
                    for (;;) {
                        usleep(250000);
                        if (dl->cancel_requested && !sent_cancel) {
                            char cr[64];
                            (void)tcp_send_recv(NP_BGFT_HELPER_PORT, "DL_PKG_CTRL|CANCEL\n", 19, cr, sizeof(cr));
                            sent_cancel = 1;
                        }
                        if (dl->pause_requested != last_paused && !sent_cancel) {
                            const char *pc = dl->pause_requested ? "DL_PKG_CTRL|PAUSE\n" : "DL_PKG_CTRL|RESUME\n";
                            char pr[64];
                            (void)tcp_send_recv(NP_BGFT_HELPER_PORT, pc, strlen(pc), pr, sizeof(pr));
                            last_paused = dl->pause_requested;
                        }
                        clock_gettime(CLOCK_MONOTONIC, &tnow);
                        if (!sent_refresh && !sent_cancel && (tnow.tv_sec - t_resolve.tv_sec) >= 2700) {
                            char rr[64];
                            (void)tcp_send_recv(NP_BGFT_HELPER_PORT, "DL_PKG_CTRL|STOP_FOR_REFRESH\n", 29, rr, sizeof(rr));
                            sent_refresh = 1;
                        }

                        char sresp[160] = {0};
                        if (!tcp_send_recv(NP_BGFT_HELPER_PORT, "DL_PKG_STATUS\n", 14, sresp, sizeof(sresp)) ||
                            strncmp(sresp, "OK ", 3) != 0) {
                            final_st = 3;
                            final_err = 1;
                            break;
                        }
                        int st = 0, err = 0;
                        unsigned long long dn = 0, tot = 0;
                        unsigned kbps = 0;
                        if (sscanf(sresp + 3, "%d %llu %llu %u %d", &st, &dn, &tot, &kbps, &err) >= 4) {
                            cur = (uint64_t)dn;
                            dl->downloaded = cur;
                            if (tot > 0) dl->total = (uint64_t)tot;
                            dl->speed_mbps = (double)kbps / 1024.0;
                            final_st = st;
                            final_err = err;
                        }
                        if (st != 1) break;
                    }

                    if (final_st == 2 || final_st == 4 || (final_st == 3 && final_err == 2) || dl->cancel_requested) {
                        break;
                    }
                    if (cur > seg_start) retries = 0;
                    if (final_st != 5 && ++retries > 12) break;

                    /* Refresh signed HF CDN URL via ?resolve=1 before resuming from cur */
                    uint8_t *rbuf2 = NULL;
                    size_t rlen2 = 0;
                    int rstatus2 = 0;
                    if (np_http_get_mem(res_url, &rbuf2, &rlen2, &rstatus2) && rbuf2 && rstatus2 == 200 && rlen2 > 20) {
                        (void)json_get_str((const char *)rbuf2, (const char *)rbuf2 + rlen2, "cdn_url", cdn_url, 2048);
                        clock_gettime(CLOCK_MONOTONIC, &t_resolve);
                    }
                    free(rbuf2);
                    usleep(300000);
                }

                free(cmd);
                free(cdn_url);
                if (final_st == 2) {
                    snprintf(dl->status_msg, sizeof(dl->status_msg), "Saved to %s! Open Downloads tab to install.", a->dest);
                    np_ps5_notify("NextPort Store: Downloaded %s", a->title);
                    dl->status = NP_DL_DONE;
                } else {
                    char pp[280];
                    snprintf(pp, sizeof(pp), "%s.part", a->dest);
                    unlink(pp);
                    snprintf(dl->status_msg, sizeof(dl->status_msg),
                             final_err == 2 ? "Disk full or write error" :
                             (dl->cancel_requested || final_st == 4) ? "Download cancelled" : "Network error during download");
                    dl->status = (dl->cancel_requested || final_st == 4) ? NP_DL_CANCELLED : NP_DL_ERROR;
                }
                free(a);
                return NULL;
            }
        }
        free(cdn_url);
    }

    char local_proxy[128] = {0};
    if (strstr(a->url, NP_WORKER_HOST) != NULL &&
        np_try_worker_local_proxy(a->url, local_proxy, sizeof(local_proxy))) {
        /* 6x mbedTLS Ring-Buffer Turbo via np_bgft_helper (127.0.0.1:12841):
         * Same 40-60 MB/s engine as Install + 100% sequential single-file write (ZERO USB/SSD merge!) */
        const char *ppath = strstr(local_proxy, "/pkg/");
        int pport = 12841;
        const char *col = strrchr(local_proxy, ':');
        if (col && (!ppath || col < ppath)) {
            int pv = atoi(col + 1);
            if (pv > 0 && pv < 65536) pport = pv;
        }
        if (ppath) {
            /* Pre-flight free space check (needs only 1.0x space + 64 MB — no merge overhead!) */
            if (dl->total > 0) {
                char dir_chk[256];
                strncpy(dir_chk, a->dest, sizeof(dir_chk) - 1);
                dir_chk[sizeof(dir_chk) - 1] = '\0';
                char *sl = strrchr(dir_chk, '/');
                if (sl && sl != dir_chk) *sl = '\0';
                int dfd = open(dir_chk, O_RDONLY);
                struct statfs sf;
                memset(&sf, 0, sizeof(sf));
                int fstat_ok = (dfd >= 0) ? (_fstatfs(dfd, &sf) == 0 && sf.f_bsize > 0) : 0;
                if (dfd >= 0) close(dfd);
                if (fstat_ok) {
                    uint64_t free_b = (uint64_t)(sf.f_bavail > 0 ? sf.f_bavail : 0) * (uint64_t)sf.f_bsize;
                    if (free_b < dl->total + 64ULL * 1024ULL * 1024ULL) {
                        snprintf(dl->status_msg, sizeof(dl->status_msg),
                                 "Not enough free space (need %.2f GB, free %.2f GB)",
                                 (double)dl->total / (1024.0 * 1024.0 * 1024.0),
                                 (double)free_b / (1024.0 * 1024.0 * 1024.0));
                        dl->status = NP_DL_ERROR;
                        free(a);
                        return NULL;
                    }
                }
            }

            char part_path[280];
            snprintf(part_path, sizeof(part_path), "%s.part", a->dest);
            int fd = open(part_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (fd < 0) {
                snprintf(dl->status_msg, sizeof(dl->status_msg), "Cannot write to %s", part_path);
                dl->status = NP_DL_ERROR;
                free(a);
                return NULL;
            }

            snprintf(dl->status_msg, sizeof(dl->status_msg), "Downloading PKG...");
            uint8_t *wbuf = g_dl_bufs[0];
            uint64_t cur = 0;
            uint64_t total_sz = dl->total;
            uint64_t since_sync = 0;
            int retries = 0;
            int disk_err = 0;
            struct timespec t0, tnow, t_resolve;
            clock_gettime(CLOCK_MONOTONIC, &t0);
            t_resolve = t0;
            uint64_t prev_b = 0;
            char ppath_buf[64];
            strncpy(ppath_buf, ppath, sizeof(ppath_buf) - 1);
            ppath_buf[sizeof(ppath_buf) - 1] = '\0';

            while (!dl->cancel_requested && (total_sz == 0 || cur < total_sz)) {
                if (dl->pause_requested) {
                    dl->speed_mbps = 0.0;
                    while (dl->pause_requested && !dl->cancel_requested) usleep(100000);
                    if (dl->cancel_requested) break;
                    clock_gettime(CLOCK_MONOTONIC, &t0);
                    prev_b = cur;
                    /* Refresh signed HF CDN URL if paused long enough to approach 60m TTL */
                    if ((t0.tv_sec - t_resolve.tv_sec) >= 2400) {
                        char new_proxy[128] = {0};
                        if (np_try_worker_local_proxy(a->url, new_proxy, sizeof(new_proxy))) {
                            const char *np = strstr(new_proxy, "/pkg/");
                            if (np) {
                                strncpy(ppath_buf, np, sizeof(ppath_buf) - 1);
                                ppath_buf[sizeof(ppath_buf) - 1] = '\0';
                                t_resolve = t0;
                            }
                        }
                    }
                }

                int s = socket(AF_INET, SOCK_STREAM, 0);
                if (s < 0) { if (++retries > 12) break; usleep(500000); continue; }
                struct timeval tv = { 30, 0 };
                setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
                int rcvbuf = 1024 * 1024;
                setsockopt(s, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

                struct sockaddr_in sin;
                memset(&sin, 0, sizeof(sin));
                sin.sin_family = AF_INET;
                sin.sin_port = htons((uint16_t)pport);
                sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
                    close(s);
                    if (++retries > 12) break;
                    usleep(500000);
                    continue;
                }

                char req[512];
                int rlen = snprintf(req, sizeof(req),
                                    "GET %s HTTP/1.1\r\n"
                                    "Host: 127.0.0.1:%d\r\n"
                                    "Range: bytes=%llu-\r\n"
                                    "Connection: close\r\n\r\n",
                                    ppath_buf, pport, (unsigned long long)cur);
                if (send(s, req, (size_t)rlen, 0) != rlen) {
                    close(s);
                    if (++retries > 12) break;
                    usleep(500000);
                    continue;
                }

                char hbuf[2048];
                size_t hgot = 0;
                char *hend = NULL;
                while (hgot + 1 < sizeof(hbuf)) {
                    ssize_t rn = recv(s, hbuf + hgot, sizeof(hbuf) - 1 - hgot, 0);
                    if (rn <= 0) break;
                    hgot += (size_t)rn;
                    hbuf[hgot] = '\0';
                    hend = strstr(hbuf, "\r\n\r\n");
                    if (hend) break;
                }
                if (!hend) {
                    close(s);
                    /* Re-resolve fresh signed CDN URL in case the 60m HF URL expired */
                    char new_proxy[128] = {0};
                    if (np_try_worker_local_proxy(a->url, new_proxy, sizeof(new_proxy))) {
                        const char *np = strstr(new_proxy, "/pkg/");
                        if (np) {
                            strncpy(ppath_buf, np, sizeof(ppath_buf) - 1);
                            ppath_buf[sizeof(ppath_buf) - 1] = '\0';
                            clock_gettime(CLOCK_MONOTONIC, &t_resolve);
                        }
                    }
                    if (++retries > 12) break;
                    usleep(500000);
                    continue;
                }
                int st = 0;
                const char *sp = strchr(hbuf, ' ');
                if (sp) st = atoi(sp + 1);
                if (st != 200 && st != 206) {
                    close(s);
                    char new_proxy[128] = {0};
                    if (np_try_worker_local_proxy(a->url, new_proxy, sizeof(new_proxy))) {
                        const char *np = strstr(new_proxy, "/pkg/");
                        if (np) {
                            strncpy(ppath_buf, np, sizeof(ppath_buf) - 1);
                            ppath_buf[sizeof(ppath_buf) - 1] = '\0';
                            clock_gettime(CLOCK_MONOTONIC, &t_resolve);
                        }
                    }
                    if (++retries > 12) break;
                    usleep(500000);
                    continue;
                }
                /* Parse exact total size from Content-Range or Content-Length */
                if (total_sz == 0) {
                    const char *hp = hbuf;
                    while (hp < hend) {
                        if ((size_t)(hend - hp) > 14 && strncasecmp(hp, "Content-Range:", 14) == 0) {
                            const char *sl = strchr(hp, '/');
                            if (sl && sl < hend) total_sz = strtoull(sl + 1, NULL, 10);
                        } else if (total_sz == 0 && (size_t)(hend - hp) > 15 && strncasecmp(hp, "Content-Length:", 15) == 0) {
                            total_sz = cur + strtoull(hp + 15, NULL, 10);
                        }
                        const char *nl = strchr(hp, '\n');
                        if (!nl || nl >= hend) break;
                        hp = nl + 1;
                    }
                    if (total_sz > 0) dl->total = total_sz;
                }

                uint64_t seg_start = cur;
                size_t buffered = 0;
                size_t body_off = (size_t)((hend + 4) - hbuf);
                if (hgot > body_off) {
                    size_t extra = hgot - body_off;
                    memcpy(wbuf, hbuf + body_off, extra);
                    buffered = extra;
                    cur += extra;
                    dl->downloaded = cur;
                }

                bool paused_out = false;
                bool refresh_out = false;
                while (!dl->cancel_requested && (total_sz == 0 || cur < total_sz)) {
                    if (dl->pause_requested) { paused_out = true; break; }
                    size_t space = NP_DL_BUF_SZ - buffered;
                    if (total_sz > 0 && (uint64_t)space > (total_sz - cur)) {
                        space = (size_t)(total_sz - cur);
                    }
                    ssize_t rn = recv(s, wbuf + buffered, space, 0);
                    if (rn < 0) break;
                    if (rn == 0) break;
                    buffered += (size_t)rn;
                    cur += (uint64_t)rn;
                    dl->downloaded = cur;

                    if (buffered >= NP_DL_BUF_SZ || (total_sz > 0 && cur >= total_sz)) {
                        size_t off = 0;
                        while (off < buffered) {
                            ssize_t wn = write(fd, wbuf + off, buffered - off);
                            if (wn <= 0) { disk_err = 1; break; }
                            off += (size_t)wn;
                        }
                        if (disk_err) break;
                        /* Periodic 64 MB fsync prevents PS5 UFS dirty-page wall (12 MB/s -> 1.5 MB/s drop after ~2 GB) */
                        since_sync += (uint64_t)buffered;
                        if (since_sync >= (64ULL * 1024ULL * 1024ULL)) {
                            (void)fsync(fd);
                            since_sync = 0;
                        }
                        buffered = 0;
                    }

                    clock_gettime(CLOCK_MONOTONIC, &tnow);
                    /* Proactively refresh 60-min HF signed CDN URL at 45 min so slow connections never fail at ~9 GB */
                    if ((tnow.tv_sec - t_resolve.tv_sec) >= 2700 && (total_sz == 0 || cur < total_sz)) {
                        refresh_out = true;
                        break;
                    }
                    double dt = (double)(tnow.tv_sec - t0.tv_sec) + (double)(tnow.tv_nsec - t0.tv_nsec) * 1e-9;
                    if (dt >= 0.4) {
                        double inst = ((double)(cur - prev_b) / (1024.0 * 1024.0)) / dt;
                        dl->speed_mbps = (dl->speed_mbps > 0.01) ? (dl->speed_mbps * 0.50 + inst * 0.50) : inst;
                        prev_b = cur;
                        t0 = tnow;
                    }
                }
                if (buffered > 0 && !disk_err && !dl->cancel_requested) {
                    size_t off = 0;
                    while (off < buffered) {
                        ssize_t wn = write(fd, wbuf + off, buffered - off);
                        if (wn <= 0) { disk_err = 1; break; }
                        off += (size_t)wn;
                    }
                }
                close(s);
                if (disk_err || dl->cancel_requested) break;
                if (total_sz > 0 && cur >= total_sz) break;
                if (cur > seg_start) retries = 0; /* made forward progress -> reset retry budget */
                if (paused_out) continue;
                if (refresh_out || (tnow.tv_sec - t_resolve.tv_sec) >= 2400 || retries >= 1) {
                    char new_proxy[128] = {0};
                    if (np_try_worker_local_proxy(a->url, new_proxy, sizeof(new_proxy))) {
                        const char *np = strstr(new_proxy, "/pkg/");
                        if (np) {
                            strncpy(ppath_buf, np, sizeof(ppath_buf) - 1);
                            ppath_buf[sizeof(ppath_buf) - 1] = '\0';
                            clock_gettime(CLOCK_MONOTONIC, &t_resolve);
                        }
                    }
                    if (refresh_out) continue;
                }
                if (++retries > 12) break;
                usleep(500000);
            }

            if (!disk_err && !dl->cancel_requested) (void)fsync(fd);
            close(fd);
            if (disk_err || dl->cancel_requested || (total_sz > 0 && cur < total_sz)) {
                unlink(part_path);
                snprintf(dl->status_msg, sizeof(dl->status_msg),
                         disk_err ? "Disk full or write error" :
                         dl->cancel_requested ? "Download cancelled" : "Network error during download");
                dl->status = dl->cancel_requested ? NP_DL_CANCELLED : NP_DL_ERROR;
                free(a);
                return NULL;
            }
            unlink(a->dest);
            (void)rename(part_path, a->dest);
            snprintf(dl->status_msg, sizeof(dl->status_msg), "Saved to %s! Open Downloads tab to install.", a->dest);
            np_ps5_notify("NextPort Store: Downloaded %s", a->title);
            dl->status = NP_DL_DONE;
            free(a);
            return NULL;
        }
    }

    char cdn_url[2048];
    cdn_url[0] = '\0';
    char cookie[192];
    cookie[0] = '\0';
    uint64_t total_size = dl->total;

    /* Fast path for Cloudflare Worker URLs: use 1-request ?resolve=1 (zero CF bandwidth, full 2048B CDN URL!) */
    if (strstr(a->url, NP_WORKER_HOST) != NULL) {
        char res_url[600];
        snprintf(res_url, sizeof(res_url), "%s%sresolve=1",
                 a->url, strchr(a->url, '?') ? "&" : "?");
        uint8_t *rbuf = NULL;
        size_t rlen = 0;
        int rstatus = 0;
        if (np_http_get_mem(res_url, &rbuf, &rlen, &rstatus) && rbuf && rstatus == 200 && rlen > 20) {
            (void)json_get_str((const char *)rbuf, (const char *)rbuf + rlen, "cdn_url", cdn_url, sizeof(cdn_url));
            uint64_t rsz = json_get_u64((const char *)rbuf, (const char *)rbuf + rlen, "size");
            if (rsz > 0) total_size = rsz;
        }
        free(rbuf);
        if (!cdn_url[0]) {
            snprintf(dl->status_msg, sizeof(dl->status_msg), "Failed to resolve direct CDN URL");
            dl->status = NP_DL_ERROR;
            free(a);
            return NULL;
        }
    } else {
        char resolved[NP_MAX_URL];
        if (!np_resolve_pkg_url(a->url, resolved, sizeof(resolved), cookie, sizeof(cookie))) {
            snprintf(dl->status_msg, sizeof(dl->status_msg), "Failed to resolve host URL (expired or offline?)");
            dl->status = NP_DL_ERROR;
            free(a);
            return NULL;
        }
        resolve_redirect_once(resolved, cookie, cdn_url, sizeof(cdn_url));
    }

    bool use_parallel = probe_range_support(cdn_url, cookie, &total_size);
    if (total_size > 0) dl->total = total_size;

    /* Pre-flight free space check so we never waste bandwidth and fail at 99% */
    if (total_size > 0) {
        char dir_chk[256];
        strncpy(dir_chk, a->dest, sizeof(dir_chk) - 1);
        dir_chk[sizeof(dir_chk) - 1] = '\0';
        char *sl = strrchr(dir_chk, '/');
        if (sl && sl != dir_chk) *sl = '\0';
        int dfd = open(dir_chk, O_RDONLY);
        struct statfs sf;
        memset(&sf, 0, sizeof(sf));
        int fstat_ok = (dfd >= 0) ? (_fstatfs(dfd, &sf) == 0 && sf.f_bsize > 0) : 0;
        if (dfd >= 0) close(dfd);
        if (fstat_ok) {
            uint64_t free_b = (uint64_t)(sf.f_bavail > 0 ? sf.f_bavail : 0) * (uint64_t)sf.f_bsize;
            /* Parallel merge appends part1..3 onto part0 then unlinks each part, needing ~1.25x + 128MB headroom */
            uint64_t need_b = use_parallel ? (total_size + (total_size / NP_DL_WORKERS_STD) + 128ULL * 1024ULL * 1024ULL)
                                           : (total_size + 64ULL * 1024ULL * 1024ULL);
            if (free_b < need_b) {
                if (use_parallel && free_b >= total_size + 64ULL * 1024ULL * 1024ULL) {
                    /* Tight on space: seamlessly fall back to single-stream (needs only 1.0x space!) */
                    use_parallel = false;
                } else {
                    snprintf(dl->status_msg, sizeof(dl->status_msg),
                             "Not enough free space (need %.2f GB, free %.2f GB)",
                             (double)total_size / (1024.0 * 1024.0 * 1024.0),
                             (double)free_b / (1024.0 * 1024.0 * 1024.0));
                    dl->status = NP_DL_ERROR;
                    free(a);
                    return NULL;
                }
            }
        }
    }

    if (use_parallel && total_size > 8 * 1024 * 1024) {
        int n_workers = g_vip_header_val[0] ? NP_DL_WORKERS_VIP : NP_DL_WORKERS_STD;
        snprintf(dl->status_msg, sizeof(dl->status_msg),
                 g_vip_header_val[0] ? "★ VIP Turbo Downloading (10x)..." : "Downloading PKG...");

        PartWorkerArgs workers[NP_DL_WORKERS_MAX];
        pthread_t threads[NP_DL_WORKERS_MAX];
        uint64_t chunk_sz = total_size / (uint64_t)n_workers;

        for (int i = 0; i < n_workers; i++) {
            workers[i].dl = dl;
            workers[i].id = i;
            workers[i].url = cdn_url;
            workers[i].cookie = cookie;
            snprintf(workers[i].part_path, sizeof(workers[i].part_path), "%s.part%d", a->dest, i);
            workers[i].start = (uint64_t)i * chunk_sz;
            workers[i].end = (i == n_workers - 1) ? (total_size - 1) : ((uint64_t)(i + 1) * chunk_sz - 1);
            workers[i].error = 0;
            workers[i].last_rc = 0;
            workers[i].last_status = 0;
            pthread_create(&threads[i], NULL, part_worker_main, &workers[i]);
        }

        struct timespec t0, tnow;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        uint64_t prev_bytes = 0;

        while (dl->downloaded < total_size && !dl->cancel_requested) {
            usleep(200000);
            if (dl->pause_requested) {
                dl->speed_mbps = 0.0;
                prev_bytes = dl->downloaded;
                clock_gettime(CLOCK_MONOTONIC, &t0);
                continue;
            }
            uint64_t cur_bytes = dl->downloaded;
            clock_gettime(CLOCK_MONOTONIC, &tnow);
            double dt = (double)(tnow.tv_sec - t0.tv_sec) + (double)(tnow.tv_nsec - t0.tv_nsec) * 1e-9;
            if (dt >= 0.4) {
                double inst = ((double)(cur_bytes - prev_bytes) / (1024.0 * 1024.0)) / dt;
                dl->speed_mbps = (dl->speed_mbps > 0.01) ? (dl->speed_mbps * 0.50 + inst * 0.50) : inst;
                prev_bytes = cur_bytes;
                t0 = tnow;
            }
            bool any_err = false;
            for (int i = 0; i < n_workers; i++) {
                if (workers[i].error) any_err = true;
            }
            if (any_err) { dl->cancel_requested = 1; break; }
        }

        int err_code = 0;
        for (int i = 0; i < n_workers; i++) {
            pthread_join(threads[i], NULL);
            if (workers[i].error) err_code = workers[i].error;
        }

        if (err_code != 0 || dl->cancel_requested) {
            for (int i = 0; i < n_workers; i++) unlink(workers[i].part_path);
            snprintf(dl->status_msg, sizeof(dl->status_msg),
                     err_code == 2 ? "Disk full or write error" :
                     (dl->cancel_requested && !err_code) ? "Download cancelled" : "Network error during download");
            dl->status = (dl->cancel_requested && !err_code) ? NP_DL_CANCELLED : NP_DL_ERROR;
            free(a);
            return NULL;
        }

        /* Fast sequential NVMe merge: append part1..partN onto part0, then rename part0 -> .pkg */
        snprintf(dl->status_msg, sizeof(dl->status_msg), "Finalizing PKG on SSD...");
        int out_fd = open(workers[0].part_path, O_WRONLY | O_APPEND);
        if (out_fd < 0) {
            for (int i = 0; i < n_workers; i++) unlink(workers[i].part_path);
            snprintf(dl->status_msg, sizeof(dl->status_msg), "Failed to open part0 for merge");
            dl->status = NP_DL_ERROR;
            free(a);
            return NULL;
        }
        bool merge_ok = true;
        for (int i = 1; i < n_workers && merge_ok; i++) {
            int in_fd = open(workers[i].part_path, O_RDONLY);
            if (in_fd < 0) { merge_ok = false; break; }
            for (;;) {
                ssize_t rn = read(in_fd, g_dl_bufs[0], NP_DL_BUF_SZ);
                if (rn < 0) { merge_ok = false; break; }
                if (rn == 0) break;
                ssize_t off = 0;
                while (off < rn) {
                    ssize_t wn = write(out_fd, g_dl_bufs[0] + off, (size_t)(rn - off));
                    if (wn <= 0) { merge_ok = false; break; }
                    off += wn;
                }
                if (!merge_ok) break;
            }
            close(in_fd);
            unlink(workers[i].part_path);
        }
        close(out_fd);
        if (!merge_ok) {
            for (int i = 0; i < n_workers; i++) unlink(workers[i].part_path);
            snprintf(dl->status_msg, sizeof(dl->status_msg), "SSD merge failed (check free space)");
            dl->status = NP_DL_ERROR;
            free(a);
            return NULL;
        }
        unlink(a->dest);
        (void)rename(workers[0].part_path, a->dest);
    } else {
        /* Fallback single-stream download */
        int fd = open(a->dest, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd < 0) {
            snprintf(dl->status_msg, sizeof(dl->status_msg), "Cannot write to %s", a->dest);
            dl->status = NP_DL_ERROR;
            free(a);
            return NULL;
        }
        snprintf(dl->status_msg, sizeof(dl->status_msg), "Downloading PKG...");
        int req = p_http2_create_req(g_tmpl_id, "GET", cdn_url, 0);
        if (req < 0) { close(fd); dl->status = NP_DL_ERROR; free(a); return NULL; }
        if (cookie[0]) (void)p_http2_add_hdr(req, "Cookie", cookie, 0);
        if (p_http2_send_req(req, NULL, 0) < 0) {
            p_http2_del_req(req); close(fd);
            snprintf(dl->status_msg, sizeof(dl->status_msg), "Connection failed");
            dl->status = NP_DL_ERROR; free(a); return NULL;
        }
        int status = 0;
        (void)p_http2_status(req, &status);
        if (status < 200 || status >= 300) {
            p_http2_del_req(req); close(fd);
            snprintf(dl->status_msg, sizeof(dl->status_msg), "Server returned HTTP %d", status);
            dl->status = NP_DL_ERROR; free(a); return NULL;
        }
        int has_len = 0;
        uint64_t clen = 0;
        if (p_http2_clen(req, &has_len, &clen) >= 0 && clen > 0) dl->total = clen;

        uint8_t *buf = g_dl_bufs[0];
        struct timespec t0, tnow;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        uint64_t bytes_since = 0;
        for (;;) {
            if (dl->cancel_requested) {
                p_http2_del_req(req); close(fd); unlink(a->dest);
                snprintf(dl->status_msg, sizeof(dl->status_msg), "Download cancelled");
                dl->status = NP_DL_CANCELLED; free(a); return NULL;
            }
            if (dl->pause_requested) {
                dl->speed_mbps = 0.0;
                while (dl->pause_requested && !dl->cancel_requested) usleep(100000);
                clock_gettime(CLOCK_MONOTONIC, &t0);
                bytes_since = 0;
                continue;
            }
            int n = p_http2_read(req, buf, NP_DL_BUF_SZ);
            if (n < 0) {
                p_http2_del_req(req); close(fd);
                snprintf(dl->status_msg, sizeof(dl->status_msg), "Network read interrupted");
                dl->status = NP_DL_ERROR; free(a); return NULL;
            }
            if (n == 0) break;
            if (write(fd, buf, (size_t)n) != n) {
                p_http2_del_req(req); close(fd);
                snprintf(dl->status_msg, sizeof(dl->status_msg), "Disk full or write error");
                dl->status = NP_DL_ERROR; free(a); return NULL;
            }
            dl->downloaded += (uint64_t)n;
            bytes_since += (uint64_t)n;
            clock_gettime(CLOCK_MONOTONIC, &tnow);
            double dt = (double)(tnow.tv_sec - t0.tv_sec) + (double)(tnow.tv_nsec - t0.tv_nsec) * 1e-9;
            if (dt >= 0.4) {
                dl->speed_mbps = ((double)bytes_since / (1024.0 * 1024.0)) / dt;
                t0 = tnow; bytes_since = 0;
            }
        }
        p_http2_del_req(req);
        close(fd);
    }

    /* Save-to-Disk complete! Keep the .pkg intact in /data/pkg or /mnt/usb0 so the user can
     * install it anytime from the Downloads tab (never prematurely unlink while PS5 installs!). */
    snprintf(dl->status_msg, sizeof(dl->status_msg), "Saved to %s! Open Downloads tab to install.", a->dest);
    np_ps5_notify("NextPort Store: Downloaded %s", a->title);
    dl->status = NP_DL_DONE;
    free(a);
    return NULL;
}

bool np_install_local_pkg_ex(const char *pkg_path, const char *title, const char *icon_url,
                             bool delete_after, char *msg_buf, size_t msg_cap) {
    if (!pkg_path || !*pkg_path) return false;
    (void)delete_after;
    if (np_bgft_helper_ensure_started()) {
        char s_path[512], s_title[192], s_icon[512];
        sanitize_pipe_field(pkg_path, s_path, sizeof(s_path));
        sanitize_pipe_field(title ? title : "", s_title, sizeof(s_title));
        sanitize_pipe_field(icon_url ? icon_url : "", s_icon, sizeof(s_icon));
        char req[1400], resp[128];
        int rlen = snprintf(req, sizeof(req), "PKG|%s|%s|%s\n", s_path, s_title, s_icon);
        if (rlen > 0 && (size_t)rlen < sizeof(req) &&
            tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp))) {
            if (strncmp(resp, "OK", 2) == 0) {
                if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Queued in PS5 Installer! Wait for Installed notification");
                np_ps5_notify("NextPort Store: Installing %s", (title && title[0]) ? title : "local PKG");
                return true;
            }
            if (strstr(resp, "80b21605") != NULL) {
                if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Already installed on PS5!");
                return false;
            }
            if (strstr(resp, "80b21104") != NULL) {
                if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Not enough free storage space on PS5");
                return false;
            }
        }
    }
    if (g_fn_app_install_pkg && g_fn_app_install_pkg(pkg_path, 0) == 0) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Queued in PS5 Installer! Wait for Installed notification");
        np_ps5_notify("NextPort Store: Installing %s", (title && title[0]) ? title : "local PKG");
        return true;
    }
    if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Use PS5 Package Installer for this PKG");
    return false;
}

bool np_install_local_pkg(const char *pkg_path, bool delete_after, char *msg_buf, size_t msg_cap) {
    return np_install_local_pkg_ex(pkg_path, NULL, NULL, delete_after, msg_buf, msg_cap);
}

bool np_start_pkg_download(NpApp *app, const NpGame *game) {
    if (!game || !game->pkg_url[0]) return false;
    if (app->dl.status == NP_DL_RUNNING || app->dl.status == NP_DL_INSTALLING) return false;

    ensure_dirs();
    memset(&app->dl, 0, sizeof(app->dl));
    app->dl.status = NP_DL_RUNNING;
    app->dl.total = game->size_bytes;
    strncpy(app->dl.game_title, game->title, sizeof(app->dl.game_title) - 1);
    strncpy(app->dl.title_id, game->id, sizeof(app->dl.title_id) - 1);

    const char *dest_dir = NP_PKG_DIR;
    if (app->dl_disk == 2 && access("/mnt/usb0", W_OK) == 0) {
        dest_dir = "/mnt/usb0";
    }
    snprintf(app->dl.dest_path, sizeof(app->dl.dest_path), "%s/%s.pkg", dest_dir, game->id);
    snprintf(app->dl.status_msg, sizeof(app->dl.status_msg), "Starting download...");

    DlThreadArgs *args = (DlThreadArgs *)calloc(1, sizeof(DlThreadArgs));
    if (!args) { app->dl.status = NP_DL_ERROR; return false; }
    args->app = app;
    strncpy(args->url, game->pkg_url, sizeof(args->url) - 1);
    strncpy(args->dest, app->dl.dest_path, sizeof(args->dest) - 1);
    strncpy(args->title, game->title, sizeof(args->title) - 1);
    strncpy(args->id, game->id, sizeof(args->id) - 1);

    pthread_t th;
    if (pthread_create(&th, NULL, dl_thread_main, args) != 0) {
        free(args);
        app->dl.status = NP_DL_ERROR;
        return false;
    }
    pthread_detach(th);
    return true;
}

bool np_check_game_installed(const char *title_id) {
    if (!title_id || !*title_id) return false;
    if (g_fn_app_exists) {
        int exists = 0;
        if (g_fn_app_exists(title_id, &exists) == 0 && exists != 0) return true;
    }
    char path[128];
    struct stat st;
    snprintf(path, sizeof(path), "/user/app/%s/app.pkg", title_id);
    if (stat(path, &st) == 0) return true;
    snprintf(path, sizeof(path), "/user/app/%s", title_id);
    if (stat(path, &st) == 0) return true;
    snprintf(path, sizeof(path), "/data/homebrew/%s/eboot.bin", title_id);
    if (stat(path, &st) == 0) return true;
    /* Fallback via unsandboxed helper (eboot.bin stays sandboxed so libSceSsl HTTPS works) */
    if (np_bgft_helper_ensure_started()) {
        char req[64], resp[64];
        int rlen = snprintf(req, sizeof(req), "EXISTS|%s\n", title_id);
        if (rlen > 0 && tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp))) {
            if (strncmp(resp, "OK 1", 4) == 0) return true;
        }
    }
    return false;
}

static void np_parse_ver3(const char *s, int *v0, int *v1, int *v2) {
    *v0 = *v1 = *v2 = 0;
    if (!s) return;
    while (*s == 'v' || *s == 'V' || *s == ' ') s++;
    char *end = NULL;
    *v0 = (int)strtol(s, &end, 10);
    if (end && *end == '.') {
        s = end + 1;
        *v1 = (int)strtol(s, &end, 10);
        if (end && *end == '.') {
            s = end + 1;
            *v2 = (int)strtol(s, NULL, 10);
        }
    }
}

static int np_cmp_ver(const char *a, const char *b) {
    int a0, a1, a2, b0, b1, b2;
    np_parse_ver3(a, &a0, &a1, &a2);
    np_parse_ver3(b, &b0, &b1, &b2);
    if (a0 != b0) return (a0 < b0) ? -1 : 1;
    if (a1 != b1) return (a1 < b1) ? -1 : 1;
    if (a2 != b2) return (a2 < b2) ? -1 : 1;
    return 0;
}

static bool np_read_installed_content_version(const char *title_id, char *out_ver, size_t out_cap) {
    if (!title_id || !title_id[0] || !out_ver || out_cap < 8) return false;
    out_ver[0] = '\0';
    {
        char vpath[256];
        snprintf(vpath, sizeof(vpath), "/data/homebrew/%s/.np_ver", title_id);
        FILE *vf = fopen(vpath, "rb");
        if (vf) {
            char vbuf[64] = {0};
            size_t vn = fread(vbuf, 1, sizeof(vbuf) - 1, vf);
            fclose(vf);
            while (vn > 0 && (vbuf[vn - 1] == '\n' || vbuf[vn - 1] == '\r' || vbuf[vn - 1] == ' ')) vbuf[--vn] = '\0';
            if (vn > 0 && vn < out_cap) {
                memcpy(out_ver, vbuf, vn + 1);
                return true;
            }
        }
    }
    const char *fmts[2] = {
        "/user/appmeta/%s/param.json",
        "/system_data/priv/appmeta/%s/param.json"
    };
    char path[256];
    char buf[4096];
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof(path), fmts[i], title_id);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        if (n == 0) continue;
        buf[n] = '\0';
        if (json_get_str(buf, buf + n, "contentVersion", out_ver, out_cap) && out_ver[0]) {
            return true;
        }
    }
    /* Fallback: ask unsandboxed helper (eboot.bin cannot read /user/appmeta inside PS5 sandbox) */
    if (np_bgft_helper_ensure_started()) {
        char req[64], resp[96];
        int rlen = snprintf(req, sizeof(req), "VER|%s\n", title_id);
        if (rlen > 0 && tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp))) {
            if (strncmp(resp, "OK ", 3) == 0) {
                char *v = resp + 3;
                while (*v == ' ') v++;
                size_t j = 0;
                while (v[j] && v[j] != '\r' && v[j] != '\n' && v[j] != ' ' && j + 1 < out_cap) {
                    out_ver[j] = v[j];
                    j++;
                }
                out_ver[j] = '\0';
                if (out_ver[0]) return true;
            }
        }
    }
    return false;
}

void np_refresh_game_install_state(NpGame *g) {
    if (!g || !g->id[0]) return;
    g->installed = np_check_game_installed(g->id);
    g->installed_ver[0] = '\0';
    g->update_available = false;
    if (!g->installed) return;

    if (np_read_installed_content_version(g->id, g->installed_ver, sizeof(g->installed_ver))) {
        if (g->patch_url[0] && g->patch_version[0]) {
            g->update_available = (np_cmp_ver(g->installed_ver, g->patch_version) < 0);
        }
    } else if (g->patch_url[0]) {
        /* If param.json is unreadable in sandbox, fall back to offering the patch */
        g->update_available = true;
    }
}

static void parse_catalog_json(NpApp *app, const char *json) {
    if (!json) return;
    const char *end = json + strlen(json);
    char tmp[128];
    if (json_get_str(json, end, "store_name", tmp, sizeof(tmp)))
        strncpy(app->store_name, tmp, sizeof(app->store_name) - 1);
    if (json_get_str(json, end, "subtitle", tmp, sizeof(tmp)))
        strncpy(app->store_subtitle, tmp, sizeof(app->store_subtitle) - 1);
    app->banner[0] = '\0';
    json_get_str(json, end, "banner", app->banner, sizeof(app->banner));

    app->supporter_count = 0;
    const char *sarr = strstr(json, "\"supporters\"");
    if (sarr) {
        const char *lb = strchr(sarr, '[');
        const char *rb = lb ? strchr(lb, ']') : NULL;
        if (lb && rb) {
            const char *p = lb + 1;
            while (p < rb && app->supporter_count < 24) {
                const char *q1 = strchr(p, '"');
                if (!q1 || q1 >= rb) break;
                const char *q2 = strchr(q1 + 1, '"');
                if (!q2 || q2 >= rb) break;
                size_t n = (size_t)(q2 - (q1 + 1));
                if (n > 0) {
                    if (n >= sizeof(app->supporters[0])) n = sizeof(app->supporters[0]) - 1;
                    memcpy(app->supporters[app->supporter_count], q1 + 1, n);
                    app->supporters[app->supporter_count][n] = '\0';
                    app->supporter_count++;
                }
                p = q2 + 1;
            }
        }
    }

    const char *arr = strstr(json, "\"games\"");
    if (!arr) return;
    arr = strchr(arr, '[');
    if (!arr) return;

    for (int i = 0; i < app->game_count; i++) {
        np_img_free(&app->games[i].icon);
        np_img_free(&app->games[i].bg);
    }
    app->game_count = 0;

    const char *p = arr + 1;
    while (p && *p && app->game_count < NP_MAX_GAMES) {
        p = skip_ws(p);
        if (*p == ']' || *p == '\0') break;
        if (*p == ',') { p++; continue; }
        if (*p != '{') { p++; continue; }

        const char *obj_start = p;
        int depth = 0;
        bool in_str = false;
        while (*p) {
            if (*p == '"' && (p == obj_start || p[-1] != '\\')) in_str = !in_str;
            else if (!in_str) {
                if (*p == '{') depth++;
                else if (*p == '}') {
                    depth--;
                    if (depth == 0) { p++; break; }
                }
            }
            p++;
        }
        const char *obj_end = p;

        NpGame *g = &app->games[app->game_count];
        memset(g, 0, sizeof(*g));
        const char *mods_key = strstr(obj_start, "\"mods\"");
        if (mods_key && mods_key >= obj_end) mods_key = NULL;
        const char *patches_key = strstr(obj_start, "\"patches\"");
        if (patches_key && patches_key >= obj_end) patches_key = NULL;
        const char *hdr_end = obj_end;
        if (mods_key && mods_key < hdr_end) hdr_end = mods_key;
        if (patches_key && patches_key < hdr_end) hdr_end = patches_key;
        json_get_str(obj_start, hdr_end, "id", g->id, sizeof(g->id));
        json_get_str(obj_start, hdr_end, "title", g->title, sizeof(g->title));
        json_get_str(obj_start, hdr_end, "version", g->version, sizeof(g->version));
        json_get_str(obj_start, hdr_end, "category", g->category, sizeof(g->category));
        json_get_str(obj_start, hdr_end, "size", g->size_str, sizeof(g->size_str));
        g->size_bytes = json_get_u64(obj_start, hdr_end, "size_bytes");
        json_get_str(obj_start, hdr_end, "description", g->description, sizeof(g->description));
        json_get_str(obj_start, hdr_end, "features", g->features, sizeof(g->features));
        json_get_str(obj_start, hdr_end, "changelog", g->changelog, sizeof(g->changelog));
        json_get_str(obj_start, hdr_end, "fw_note", g->fw_note, sizeof(g->fw_note));
        json_get_str(obj_start, hdr_end, "data_dir", g->data_dir, sizeof(g->data_dir));
        json_get_str(obj_start, hdr_end, "pkg_url", g->pkg_url, sizeof(g->pkg_url));
        json_get_str(obj_start, hdr_end, "patch_url", g->patch_url, sizeof(g->patch_url));
        json_get_str(obj_start, hdr_end, "patch_version", g->patch_version, sizeof(g->patch_version));
        json_get_str(obj_start, hdr_end, "patch_size", g->patch_size, sizeof(g->patch_size));
        json_get_str(obj_start, hdr_end, "icon_url", g->icon_url, sizeof(g->icon_url));
        json_get_str(obj_start, hdr_end, "bg_url", g->bg_url, sizeof(g->bg_url));

        /* Parse optional per-game "mods": [ ... ] array */
        if (mods_key) {
            const char *ma = strchr(mods_key, '[');
            if (ma && ma < obj_end) {
                const char *mp = ma + 1;
                while (mp < obj_end && g->mod_count < NP_MAX_MODS) {
                    mp = skip_ws(mp);
                    if (mp >= obj_end || *mp == ']' || *mp == '\0') break;
                    if (*mp == ',') { mp++; continue; }
                    if (*mp != '{') { mp++; continue; }
                    const char *ms = mp;
                    int md = 0;
                    bool min_s = false;
                    while (mp < obj_end && *mp) {
                        if (*mp == '"' && (mp == ms || mp[-1] != '\\')) min_s = !min_s;
                        else if (!min_s) {
                            if (*mp == '{') md++;
                            else if (*mp == '}') { md--; if (md == 0) { mp++; break; } }
                        }
                        mp++;
                    }
                    const char *me = mp;
                    NpMod *m = &g->mods[g->mod_count];
                    memset(m, 0, sizeof(*m));
                    json_get_str(ms, me, "id", m->id, sizeof(m->id));
                    json_get_str(ms, me, "name", m->name, sizeof(m->name));
                    json_get_str(ms, me, "type", m->type, sizeof(m->type));
                    json_get_str(ms, me, "format", m->format, sizeof(m->format));
                    json_get_str(ms, me, "version", m->version, sizeof(m->version));
                    json_get_str(ms, me, "size", m->size_str, sizeof(m->size_str));
                    json_get_str(ms, me, "description", m->description, sizeof(m->description));
                    json_get_str(ms, me, "url", m->url, sizeof(m->url));
                    json_get_str(ms, me, "install_dir", m->install_dir, sizeof(m->install_dir));
                    if (!m->format[0]) {
                        size_t ulen = strlen(m->url);
                        strcpy(m->format, (ulen > 4 && strcasecmp(m->url + ulen - 4, ".pkg") == 0) ? "pkg" : "zip");
                    }
                    if (!m->type[0]) strcpy(m->type, "Mod");
                    if (m->id[0] && m->name[0] && m->url[0]) g->mod_count++;
                }
            }
        }

        /* Parse optional per-game "patches": [ { "from": "1.00", "to": "1.03", "size": "113 MB", "url": "..." }, ... ] */
        if (patches_key) {
            const char *pa = strchr(patches_key, '[');
            if (pa && pa < obj_end) {
                const char *pp = pa + 1;
                while (pp < obj_end && g->patch_count < NP_MAX_PATCHES) {
                    pp = skip_ws(pp);
                    if (pp >= obj_end || *pp == ']' || *pp == '\0') break;
                    if (*pp == ',') { pp++; continue; }
                    if (*pp != '{') { pp++; continue; }
                    const char *ps = pp;
                    int pd = 0;
                    bool pin_s = false;
                    while (pp < obj_end && *pp) {
                        if (*pp == '"' && (pp == ps || pp[-1] != '\\')) pin_s = !pin_s;
                        else if (!pin_s) {
                            if (*pp == '{') pd++;
                            else if (*pp == '}') { pd--; if (pd == 0) { pp++; break; } }
                        }
                        pp++;
                    }
                    const char *pe = pp;
                    NpPatchStep *st = &g->patches[g->patch_count];
                    memset(st, 0, sizeof(*st));
                    json_get_str(ps, pe, "from", st->from_ver, sizeof(st->from_ver));
                    json_get_str(ps, pe, "to", st->to_ver, sizeof(st->to_ver));
                    json_get_str(ps, pe, "size", st->size_str, sizeof(st->size_str));
                    json_get_str(ps, pe, "url", st->url, sizeof(st->url));
                    if (st->to_ver[0] && st->url[0]) g->patch_count++;
                }
            }
            if (g->patch_count > 0) {
                const NpPatchStep *last = &g->patches[g->patch_count - 1];
                if (!g->patch_version[0]) strncpy(g->patch_version, last->to_ver, sizeof(g->patch_version) - 1);
                if (!g->patch_url[0])     strncpy(g->patch_url, last->url, sizeof(g->patch_url) - 1);
                if (!g->patch_size[0])    strncpy(g->patch_size, last->size_str, sizeof(g->patch_size) - 1);
            }
        }
        g->coming_soon = (!g->pkg_url[0]);
        g->release_ts = 0;
        {
            const char *cs = strstr(obj_start, "\"coming_soon\"");
            if (cs && cs < obj_end) {
                const char *col = strchr(cs, ':');
                if (col && col < obj_end) {
                    const char *v = skip_ws(col + 1);
                    if (strncmp(v, "true", 4) == 0) g->coming_soon = true;
                }
            }
            /* Optional live release countdown: "release_ts": 1798620000 OR "release_at": "2026-12-30 20:00:00" (UTC) */
            uint64_t rts = json_get_u64(obj_start, obj_end, "release_ts");
            if (rts > 1700000000ULL) {
                g->release_ts = (int64_t)rts;
            } else {
                char rstr[64] = {0};
                if (json_get_str(obj_start, obj_end, "release_at", rstr, sizeof(rstr)) && rstr[0]) {
                    int Y = 0, M = 0, D = 0, hh = 0, mm = 0, ss = 0;
                    if (sscanf(rstr, "%d-%d-%d%*1[ T]%d:%d:%d", &Y, &M, &D, &hh, &mm, &ss) >= 3 && Y >= 2024) {
                        struct tm tmv;
                        memset(&tmv, 0, sizeof(tmv));
                        tmv.tm_year = Y - 1900;
                        tmv.tm_mon  = M - 1;
                        tmv.tm_mday = D;
                        tmv.tm_hour = hh;
                        tmv.tm_min  = mm;
                        tmv.tm_sec  = ss;
                        time_t tt = mktime(&tmv);
                        if (tt > 0) g->release_ts = (int64_t)tt;
                    }
                }
            }
            if (g->release_ts > 0) {
                int64_t now_ts = (int64_t)time(NULL);
                if (now_ts < g->release_ts) {
                    g->coming_soon = true;
                } else if (g->pkg_url[0]) {
                    g->coming_soon = false;
                }
            }
        }

        if (!g->version[0]) strcpy(g->version, "1.0.0");
        if (!g->category[0]) strcpy(g->category, "Action");
        if (g->id[0] && g->title[0]) {
            np_refresh_game_install_state(g);
            app->game_count++;
        }
    }
}

static bool helper_read_np_file(const char *name, char *out, size_t cap) {
    if (!name || !out || cap < 4) return false;
    char req[96], resp[4200];
    int rlen = snprintf(req, sizeof(req), "READ_NP|%s\n", name);
    if (rlen <= 0 || !tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp)))
        return false;
    if (strncmp(resp, "OK\n", 3) != 0) return false;
    const char *body = resp + 3;
    size_t blen = strlen(body);
    if (blen >= cap) blen = cap - 1;
    memcpy(out, body, blen);
    out[blen] = '\0';
    return blen > 0;
}

static bool helper_write_np_file(const char *name, const char *compact_json) {
    if (!name || !compact_json) return false;
    char req[4200], resp[64];
    int rlen = snprintf(req, sizeof(req), "WRITE_NP|%s|%s\n", name, compact_json);
    if (rlen <= 0 || (size_t)rlen >= sizeof(req)) return false;
    if (!tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rlen, resp, sizeof(resp)))
        return false;
    return strncmp(resp, "OK", 2) == 0;
}

static void parse_config_buf(NpApp *app, const char *buf, size_t n) {
    char url[NP_MAX_URL];
    if (json_get_str(buf, buf + n, "catalog_url", url, sizeof(url)) && url[0] &&
        !strstr(url, "githubusercontent.com") && !strstr(url, "github.io")) {
        strncpy(app->catalog_url, url, sizeof(app->catalog_url) - 1);
    }
    if (json_get_str(buf, buf + n, "backup_url", url, sizeof(url)) && url[0] &&
        !strstr(url, "githubusercontent.com") && !strstr(url, "github.io")) {
        strncpy(app->backup_url, url, sizeof(app->backup_url) - 1);
    }
    if (strstr(buf, "\"bgm_volume\"")) {
        int v = (int)json_get_u64(buf, buf + n, "bgm_volume");
        if (v >= 0 && v <= 100) app->bgm_volume = v;
    }
    if (strstr(buf, "\"dualsense_haptics\"")) {
        app->dualsense_haptics = (json_get_u64(buf, buf + n, "dualsense_haptics") != 0);
    }
    if (strstr(buf, "\"pkg_dl_mode\"")) {
        int m = (int)json_get_u64(buf, buf + n, "pkg_dl_mode");
        if (m >= 0 && m <= 2) app->pkg_dl_mode = m;
    }
    if (strstr(buf, "\"dl_disk\"")) {
        int d = (int)json_get_u64(buf, buf + n, "dl_disk");
        if (d >= 0 && d <= 2) app->dl_disk = d;
    }
    if (strstr(buf, "\"delete_pkg_after\"")) {
        app->delete_pkg_after = (json_get_u64(buf, buf + n, "delete_pkg_after") != 0);
    }
    if (strstr(buf, "\"language\"")) {
        int l = (int)json_get_u64(buf, buf + n, "language");
        if (l >= 0 && l < 16) app->language = l;
    }
    json_get_str(buf, buf + n, "vip_key", app->vip_key, sizeof(app->vip_key));
    app->hide_dev_note = (json_get_u64(buf, buf + n, "hide_dev_note") != 0);
}

void np_load_config(NpApp *app) {
    ensure_dirs();
    strncpy(app->catalog_url, NP_DEFAULT_CATALOG_URL, sizeof(app->catalog_url) - 1);
    strncpy(app->backup_url, NP_DEFAULT_BACKUP_URL, sizeof(app->backup_url) - 1);
    app->bgm_volume = 100;
    app->dualsense_haptics = true;
    app->language = 0;          /* 0 = Console language */
    app->pkg_dl_mode = 0;       /* 0 = Ask */
    app->dl_disk = 0;           /* 0 = Ask */
    app->delete_pkg_after = true;
    app->vip_key[0] = '\0';
    app->vip_active = false;

    const char *paths[2] = { "/app0/assets/config.json", NP_CFG_PATH };
    for (int i = 0; i < 2; i++) {
        if (i == 1 && !np_data_fs_safe()) {
            char hbuf[2048];
            if (helper_read_np_file("config.json", hbuf, sizeof(hbuf))) {
                parse_config_buf(app, hbuf, strlen(hbuf));
            }
            continue;
        }
        FILE *f = fopen(paths[i], "rb");
        if (!f) continue;
        char buf[2048];
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        buf[n] = '\0';
        parse_config_buf(app, buf, n);
    }
}

void np_save_config(const NpApp *app) {
    if (!np_data_fs_safe()) {
        char compact[1536];
        snprintf(compact, sizeof(compact),
                 "{\"catalog_url\":\"%s\",\"backup_url\":\"%s\",\"bgm_volume\":%d,"
                 "\"dualsense_haptics\":%d,\"language\":%d,\"pkg_dl_mode\":%d,\"dl_disk\":%d,\"delete_pkg_after\":%d,\"vip_key\":\"%s\",\"hide_dev_note\":%d}",
                 app->catalog_url, app->backup_url,
                 app->bgm_volume, app->dualsense_haptics ? 1 : 0, app->language, app->pkg_dl_mode,
                 app->dl_disk, app->delete_pkg_after ? 1 : 0, app->vip_key, app->hide_dev_note ? 1 : 0);
        (void)helper_write_np_file("config.json", compact);
        return;
    }
    ensure_dirs();
    FILE *f = fopen(NP_CFG_PATH, "wb");
    if (!f) return;
    fprintf(f,
            "{\n"
            "  \"catalog_url\": \"%s\",\n"
            "  \"backup_url\": \"%s\",\n"
            "  \"bgm_volume\": %d,\n"
            "  \"dualsense_haptics\": %d,\n"
            "  \"language\": %d,\n"
            "  \"pkg_dl_mode\": %d,\n"
            "  \"dl_disk\": %d,\n"
            "  \"delete_pkg_after\": %d,\n"
            "  \"vip_key\": \"%s\",\n"
            "  \"hide_dev_note\": %d\n"
            "}\n",
            app->catalog_url, app->backup_url,
            app->bgm_volume, app->dualsense_haptics ? 1 : 0, app->language, app->pkg_dl_mode,
            app->dl_disk, app->delete_pkg_after ? 1 : 0, app->vip_key, app->hide_dev_note ? 1 : 0);
    fclose(f);
}

bool np_verify_vip_key(NpApp *app, const char *code) {
    g_vip_header_val[0] = '\0';
    if (app) {
        app->vip_name[0] = '\0';
        app->vip_tier[0] = '\0';
        app->vip_days_left = 0;
        app->vip_reason[0] = '\0';
    }
    if (!code || !code[0]) return false;
    char enc[220];
    size_t j = 0;
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; code[i] && j + 4 < sizeof(enc); i++) {
        unsigned char c = (unsigned char)code[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.') {
            enc[j++] = (char)c;
        } else if (c == '@' || c == '+') {
            enc[j++] = '%';
            enc[j++] = hex[c >> 4];
            enc[j++] = hex[c & 0x0F];
        }
    }
    enc[j] = '\0';
    if (!enc[0]) return false;
    char url[384];
    snprintf(url, sizeof(url), "https://nextport-dl.a-fzc17.workers.dev/vip-check?v=2&code=%s&dev=%s",
             enc, np_get_device_id());
    uint8_t *buf = NULL;
    size_t len = 0;
    int status = 0;
    bool ok = np_http_get_mem(url, &buf, &len, &status);
    bool valid = false;
    if (buf && len > 0) {
        const char *s = (const char *)buf;
        const char *e = s + len;
        if (ok && status == 200 && (strstr(s, "\"ok\":true") || strncmp(s, "OK", 2) == 0)) {
            valid = true;
            strncpy(g_vip_header_val, enc, sizeof(g_vip_header_val) - 1);
            g_vip_header_val[sizeof(g_vip_header_val) - 1] = '\0';
            if (app) {
                json_get_str(s, e, "name", app->vip_name, sizeof(app->vip_name));
                json_get_str(s, e, "tier_label", app->vip_tier, sizeof(app->vip_tier));
                if (!app->vip_tier[0]) strncpy(app->vip_tier, "VIP Supporter", sizeof(app->vip_tier) - 1);
                app->vip_days_left = (int)json_get_u64(s, e, "days_left");
            }
        } else if (app) {
            json_get_str(s, e, "reason", app->vip_reason, sizeof(app->vip_reason));
        }
    }
    free(buf);
    return valid;
}

void np_load_favorites(NpApp *app) {
    char buf[4096];
    size_t n = 0;
    if (!np_data_fs_safe()) {
        if (!helper_read_np_file("favorites.json", buf, sizeof(buf))) return;
        n = strlen(buf);
    } else {
        FILE *f = fopen(NP_FAV_PATH, "rb");
        if (!f) return;
        n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        buf[n] = '\0';
    }
    (void)n;
    for (int i = 0; i < app->game_count; i++) {
        char pat[48];
        snprintf(pat, sizeof(pat), "\"%s\"", app->games[i].id);
        app->games[i].favorite = (strstr(buf, pat) != NULL);
    }
}

void np_save_favorites(const NpApp *app) {
    if (!np_data_fs_safe()) {
        char compact[3800];
        size_t pos = 0;
        compact[pos++] = '[';
        bool first = true;
        for (int i = 0; i < app->game_count; i++) {
            if (!app->games[i].favorite) continue;
            pos += (size_t)snprintf(compact + pos, sizeof(compact) - pos, "%s\"%s\"",
                                    first ? "" : ",", app->games[i].id);
            first = false;
            if (pos + 40 >= sizeof(compact)) break;
        }
        if (pos + 2 < sizeof(compact)) { compact[pos++] = ']'; compact[pos] = '\0'; }
        (void)helper_write_np_file("favorites.json", compact);
        return;
    }
    ensure_dirs();
    FILE *f = fopen(NP_FAV_PATH, "wb");
    if (!f) return;
    fprintf(f, "[\n");
    bool first = true;
    for (int i = 0; i < app->game_count; i++) {
        if (!app->games[i].favorite) continue;
        fprintf(f, "%s  \"%s\"", first ? "" : ",\n", app->games[i].id);
        first = false;
    }
    fprintf(f, "\n]\n");
    fclose(f);
}

static void maybe_clear_art_cache(const char *json, size_t len) {
    if (!np_data_fs_safe()) return;
    if (!json || len < 16) return;
    uint64_t remote_ver = json_get_u64(json, json + len, "art_version");
    if (remote_ver == 0) return;

    char ver_path[256];
    snprintf(ver_path, sizeof(ver_path), "%s/cache/.art_version", NP_DATA_DIR);
    uint64_t local_ver = 0;
    FILE *vf = fopen(ver_path, "rb");
    if (vf) {
        char vb[32] = {0};
        if (fread(vb, 1, sizeof(vb) - 1, vf) > 0)
            local_ver = strtoull(vb, NULL, 10);
        fclose(vf);
    }
    if (remote_ver == local_ver) return;

    char cache_dir[256];
    snprintf(cache_dir, sizeof(cache_dir), "%s/cache", NP_DATA_DIR);
    DIR *d = opendir(cache_dir);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            size_t nl = strlen(de->d_name);
            if (nl > 4 && strcmp(de->d_name + nl - 4, ".img") == 0) {
                char fp[512];
                snprintf(fp, sizeof(fp), "%s/%s", cache_dir, de->d_name);
                (void)unlink(fp);
            }
        }
        closedir(d);
    }

    ensure_dirs();
    vf = fopen(ver_path, "wb");
    if (vf) {
        fprintf(vf, "%llu\n", (unsigned long long)remote_ver);
        fclose(vf);
    }
}

bool np_fetch_catalog(NpApp *app) {
    app->catalog_http_status = 0;

    /* Optional local preview override (/data/nextport/catalog_test.json) for testing upcoming games on PS5 */
    {
        FILE *tf = fopen(NP_DATA_DIR "/catalog_test.json", "rb");
        if (tf) {
            fseek(tf, 0, SEEK_END);
            long tsz = ftell(tf);
            fseek(tf, 0, SEEK_SET);
            if (tsz > 10 && tsz < 2 * 1024 * 1024) {
                char *tbuf = (char *)malloc((size_t)tsz + 1);
                if (tbuf) {
                    size_t rn = fread(tbuf, 1, (size_t)tsz, tf);
                    tbuf[rn] = '\0';
                    parse_catalog_json(app, tbuf);
                    free(tbuf);
                    fclose(tf);
                    if (app->game_count > 0) {
                        app->online_ok = true;
                        snprintf(app->net_status, sizeof(app->net_status), "Preview  |  %d Games", app->game_count);
                        return true;
                    }
                    tf = NULL;
                }
            }
            if (tf) fclose(tf);
        }
    }

    const char *urls[4] = {
        app->catalog_url,
        app->backup_url,
        NP_DEFAULT_BACKUP_URL,
        NP_DEFAULT_BACKUP_URL_2
    };
    int first_status = 0;
    for (int u = 0; u < 4; u++) {
        if (!urls[u] || !urls[u][0]) continue;
        bool dup = false;
        for (int p = 0; p < u; p++) {
            if (urls[p] && strcmp(urls[p], urls[u]) == 0) { dup = true; break; }
        }
        if (dup) continue;
        char fetch_url[600];
        if (strchr(urls[u], '?'))
            snprintf(fetch_url, sizeof(fetch_url), "%s", urls[u]);
        else
            snprintf(fetch_url, sizeof(fetch_url), "%s?t=%lld", urls[u], (long long)time(NULL));
        uint8_t *buf = NULL;
        size_t len = 0;
        int status = 0;
        bool ok = np_http_get_mem(fetch_url, &buf, &len, &status);
        if (u == 0) first_status = status;
        app->catalog_http_status = status;
        if (ok && buf && status == 200 && len > 10) {
            maybe_clear_art_cache((const char *)buf, len);
            parse_catalog_json(app, (const char *)buf);
            if (app->game_count > 0) {
                if (np_data_fs_safe()) {
                    FILE *f = fopen(NP_CACHE_CATALOG, "wb");
                    if (f) { fwrite(buf, 1, len, f); fclose(f); }
                }
                free(buf);
                app->online_ok = true;
                snprintf(app->net_status, sizeof(app->net_status),
                         (u == 0) ? "Online  |  %d Games" : "Online (Mirror)  |  %d Games",
                         app->game_count);
                return true;
            }
        }
        free(buf);
    }
    if (first_status != 0) app->catalog_http_status = first_status;

    const char *fallbacks[2] = { NP_CACHE_CATALOG, "/app0/assets/catalog.json" };
    for (int i = 0; i < 2; i++) {
        FILE *f = fopen(fallbacks[i], "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 10 && sz < 2 * 1024 * 1024) {
            char *cbuf = (char *)malloc((size_t)sz + 1);
            if (cbuf) {
                size_t rn = fread(cbuf, 1, (size_t)sz, f);
                cbuf[rn] = '\0';
                parse_catalog_json(app, cbuf);
                free(cbuf);
                fclose(f);
                app->online_ok = false;
                snprintf(app->net_status, sizeof(app->net_status), "Offline Cache  |  %d Games", app->game_count);
                return app->game_count > 0;
            }
        }
        fclose(f);
    }

    app->online_ok = false;
    snprintf(app->net_status, sizeof(app->net_status), "Offline  |  Press OPTIONS");
    return false;
}

static bool helper_self_update_write(const char *dst_path, const uint8_t *data, size_t len) {
    if (!dst_path || !data || len < 4096) return false;
    if (!np_bgft_helper_ensure_started()) return false;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return false;
    struct timeval tv = { 30, 0 };
    (void)setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(NP_BGFT_HELPER_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) { close(s); return false; }

    char hdr[384];
    int hlen = snprintf(hdr, sizeof(hdr), "SELF_UPDATE_WRITE|%s|%llu\n",
                        dst_path, (unsigned long long)len);
    if (hlen <= 0 || (size_t)hlen >= sizeof(hdr)) { close(s); return false; }
    size_t sent = 0;
    while (sent < (size_t)hlen) {
        ssize_t n = send(s, hdr + sent, (size_t)hlen - sent, 0);
        if (n <= 0) { close(s); return false; }
        sent += (size_t)n;
    }
    sent = 0;
    while (sent < len) {
        size_t chunk = len - sent;
        if (chunk > 16384) chunk = 16384;
        ssize_t n = send(s, data + sent, chunk, 0);
        if (n <= 0) { close(s); return false; }
        sent += (size_t)n;
    }
    char resp[64] = {0};
    ssize_t rn = recv(s, resp, sizeof(resp) - 1, 0);
    close(s);
    return (rn > 0 && strncmp(resp, "OK", 2) == 0);
}

static bool write_atomic_exec(const char *dst_path, const uint8_t *data, size_t len) {
    if (!dst_path || !data || len < 4096) return false;
    char tmp_path[512];
    snprintf(tmp_path, sizeof(tmp_path), "%s.new", dst_path);
    FILE *f = fopen(tmp_path, "wb");
    if (!f) return false;
    size_t w = fwrite(data, 1, len, f);
    fclose(f);
    if (w != len) { (void)unlink(tmp_path); return false; }
    (void)chmod(tmp_path, 0755);
    if (rename(tmp_path, dst_path) != 0) { (void)unlink(tmp_path); return false; }
    return true;
}

bool np_check_app_update(bool apply_if_newer, char *msg_buf, size_t msg_cap) {
    char url[600];
    snprintf(url, sizeof(url), "%s?t=%lld", NP_UPDATE_MANIFEST_URL, (long long)time(NULL));
    uint8_t *buf = NULL;
    size_t len = 0;
    int status = 0;
    if (!np_http_get_mem(url, &buf, &len, &status) || !buf || status != 200 || len < 16) {
        if (msg_buf && msg_cap) {
            if (status == 429)
                snprintf(msg_buf, msg_cap, "Server busy (HTTP 429) — try again shortly");
            else if (status > 0)
                snprintf(msg_buf, msg_cap, "Update check failed (HTTP %d)", status);
            else
                snprintf(msg_buf, msg_cap, "Update check failed (offline)");
        }
        free(buf);
        return false;
    }

    char remote_ver[32] = {0};
    char eboot_url[NP_MAX_URL] = {0};
    char helper_url[NP_MAX_URL] = {0};
    json_get_str((const char *)buf, (const char *)buf + len, "version", remote_ver, sizeof(remote_ver));
    json_get_str((const char *)buf, (const char *)buf + len, "eboot_url", eboot_url, sizeof(eboot_url));
    if (!eboot_url[0]) {
        json_get_str((const char *)buf, (const char *)buf + len, "url", eboot_url, sizeof(eboot_url));
    }
    json_get_str((const char *)buf, (const char *)buf + len, "helper_url", helper_url, sizeof(helper_url));
    free(buf);

    if (!remote_ver[0] || np_cmp_ver(NP_APP_VERSION, remote_ver) >= 0) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "NextPort v%s is up to date", NP_APP_VERSION);
        return false;
    }

    if (!apply_if_newer) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "NextPort v%s available! Press Triangle in Settings", remote_ver);
        return true;
    }

    if (!eboot_url[0]) {
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "NextPort v%s update available", remote_ver);
        return false;
    }

    /* Detect real install directory via unsandboxed helper (mount.lnk) and check if read-only (.exfat) */
    char app_dir[256] = "/data/homebrew/PPSA13099";
    bool is_ro = false;
    if (np_bgft_helper_ping() || np_bgft_helper_deploy_via_elfldr()) {
        char aresp[320] = {0};
        if (tcp_send_recv(NP_BGFT_HELPER_PORT, "APP_DIR\n", 8, aresp, sizeof(aresp)) &&
            strncmp(aresp, "OK|", 3) == 0) {
            char *p1 = aresp + 3;
            char *p2 = strchr(p1, '|');
            if (p2) {
                *p2++ = '\0';
                if (p1[0] == '/') {
                    strncpy(app_dir, p1, sizeof(app_dir) - 1);
                    app_dir[sizeof(app_dir) - 1] = '\0';
                }
                if (strncmp(p2, "RO", 2) == 0) is_ro = true;
            }
        }
    }
    if (is_ro) {
        if (msg_buf && msg_cap)
            snprintf(msg_buf, msg_cap, "Installed via .exfat (read-only) — update from Prospero Store or GitHub");
        return false;
    }

    uint8_t *ebuf = NULL; size_t elen = 0; int est = 0;
    if (!np_http_get_mem(eboot_url, &ebuf, &elen, &est) || !ebuf || est != 200 || elen < 65536 ||
        !((ebuf[0] == 0x54 && ebuf[1] == 0x14 && ebuf[2] == 0xF5 && ebuf[3] == 0xEE) ||
          (ebuf[0] == 0x4F && ebuf[1] == 0x15 && ebuf[2] == 0x3D && ebuf[3] == 0x1D) ||
          (ebuf[0] == 0x7F && ebuf[1] == 'E' && ebuf[2] == 'L' && ebuf[3] == 'F'))) {
        free(ebuf);
        if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Failed to download valid eboot.bin (HTTP %d)", est);
        return false;
    }
    char eboot_dst[300];
    snprintf(eboot_dst, sizeof(eboot_dst), "%s/eboot.bin", app_dir);
    bool ok = np_data_fs_safe() ? write_atomic_exec(eboot_dst, ebuf, elen) : false;
    if (!ok) {
        ok = helper_self_update_write(eboot_dst, ebuf, elen);
    }
    if (!ok) {
        /* Legacy fallback via unsandboxed helper for older helper versions */
        const char *tmp_e = NP_DATA_DIR "/.eboot_upd.tmp";
        if (write_atomic_exec(tmp_e, ebuf, elen)) {
            char req[384], resp[64];
            int rl = snprintf(req, sizeof(req), "SELF_UPDATE_COPY|%s|%s\n", tmp_e, eboot_dst);
            if (rl > 0 && tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rl, resp, sizeof(resp)) &&
                strncmp(resp, "OK", 2) == 0) {
                ok = true;
            } else {
                unlink(tmp_e);
            }
        }
    }
    free(ebuf);
    if (!ok) {
        if (msg_buf && msg_cap)
            snprintf(msg_buf, msg_cap, "Installed via .exfat or read-only — update from Prospero Store or GitHub");
        return false;
    }

    if (helper_url[0]) {
        uint8_t *hbuf = NULL; size_t hlen = 0; int hst = 0;
        if (np_http_get_mem(helper_url, &hbuf, &hlen, &hst) && hbuf && hst == 200 && hlen > 16384 &&
            hbuf[0] == 0x7F && hbuf[1] == 'E' && hbuf[2] == 'L' && hbuf[3] == 'F') {
            char helper_dst[300];
            snprintf(helper_dst, sizeof(helper_dst), "%s/assets/np_bgft_helper.elf", app_dir);
            bool hok = np_data_fs_safe() ? write_atomic_exec(helper_dst, hbuf, hlen) : false;
            if (!hok) hok = helper_self_update_write(helper_dst, hbuf, hlen);
            if (!hok) {
                const char *tmp_h = NP_DATA_DIR "/.helper_upd.tmp";
                if (write_atomic_exec(tmp_h, hbuf, hlen)) {
                    char req[384], resp[64];
                    int rl = snprintf(req, sizeof(req), "SELF_UPDATE_COPY|%s|%s\n", tmp_h, helper_dst);
                    if (!(rl > 0 && tcp_send_recv(NP_BGFT_HELPER_PORT, req, (size_t)rl, resp, sizeof(resp)) &&
                          strncmp(resp, "OK", 2) == 0)) {
                        unlink(tmp_h);
                    }
                }
            }
        }
        free(hbuf);
    }

    if (msg_buf && msg_cap) snprintf(msg_buf, msg_cap, "Updated to v%s! Restart NextPort to apply", remote_ver);
    return true;
}

bool np_check_mandatory_update(NpApp *app) {
    if (!app) return false;
    app->force_update_required = false;
    app->update_popup_open = false;
    app->force_update_busy = 0;
    app->force_update_done = 0;
    app->force_update_ver[0] = '\0';
    app->force_update_notes[0] = '\0';
    app->force_update_msg[0] = '\0';

    char url[600];
    snprintf(url, sizeof(url), "%s?t=%lld", NP_UPDATE_MANIFEST_URL, (long long)time(NULL));
    uint8_t *buf = NULL;
    size_t len = 0;
    int status = 0;
    if (!np_http_get_mem(url, &buf, &len, &status) || !buf || status != 200 || len < 16) {
        free(buf);
        return false;
    }

    char remote_ver[32] = {0};
    char min_ver[32] = {0};
    char notes[512] = {0};
    json_get_str((const char *)buf, (const char *)buf + len, "version", remote_ver, sizeof(remote_ver));
    json_get_str((const char *)buf, (const char *)buf + len, "min_version", min_ver, sizeof(min_ver));
    json_get_str((const char *)buf, (const char *)buf + len, "notes", notes, sizeof(notes));
    if (!notes[0]) {
        json_get_str((const char *)buf, (const char *)buf + len, "changelog", notes, sizeof(notes));
    }
    bool force_flag = (strstr((const char *)buf, "\"force\": true") != NULL ||
                       strstr((const char *)buf, "\"force\":true") != NULL);
    free(buf);

    bool has_newer = (remote_ver[0] && np_cmp_ver(NP_APP_VERSION, remote_ver) < 0);
    bool need = false;
    if (min_ver[0] && np_cmp_ver(NP_APP_VERSION, min_ver) < 0) need = true;
    if (force_flag && has_newer) need = true;

    if (need || has_newer) {
        app->force_update_required = need;
        app->update_popup_open = true;
        strncpy(app->force_update_ver, remote_ver[0] ? remote_ver : min_ver, sizeof(app->force_update_ver) - 1);
        strncpy(app->force_update_notes, notes, sizeof(app->force_update_notes) - 1);
    }
    return need;
}

static void publish_img(NpImage *dst, const NpImage *tmp) {
    dst->w = tmp->w;
    dst->h = tmp->h;
    __sync_synchronize();
    dst->pixels = tmp->pixels;
}

void np_load_game_icon(NpGame *g) {
    if (!g || g->icon_loaded) return;
    g->icon_loaded = true;

    NpImage tmp = {0};
    char cache_path[256];
    snprintf(cache_path, sizeof(cache_path), "%s/cache/%s_icon.img", NP_DATA_DIR, g->id);
    if (np_img_load_file(cache_path, &tmp, 256, 256)) {
        publish_img(&g->icon, &tmp);
        return;
    }

    if (!g->icon_url[0]) return;
    uint8_t *buf = NULL;
    size_t len = 0;
    if (np_http_get_mem(g->icon_url, &buf, &len, NULL) && buf && len > 64) {
        if (np_data_fs_safe()) {
            FILE *f = fopen(cache_path, "wb");
            if (f) { fwrite(buf, 1, len, f); fclose(f); }
        }
        if (np_img_load_mem(buf, len, &tmp, 256, 256)) {
            publish_img(&g->icon, &tmp);
        }
        free(buf);
    }
}

void np_load_game_bg(NpGame *g) {
    if (!g || g->bg_loaded) return;
    g->bg_loaded = true;

    NpImage tmp = {0};
    char cache_path[256];
    snprintf(cache_path, sizeof(cache_path), "%s/cache/%s_bg.img", NP_DATA_DIR, g->id);
    if (np_img_load_file(cache_path, &tmp, 384, 216)) {
        publish_img(&g->bg, &tmp);
        return;
    }

    if (!g->bg_url[0]) return;
    uint8_t *buf = NULL;
    size_t len = 0;
    if (np_http_get_mem(g->bg_url, &buf, &len, NULL) && buf && len > 64) {
        if (np_data_fs_safe()) {
            FILE *f = fopen(cache_path, "wb");
            if (f) { fwrite(buf, 1, len, f); fclose(f); }
        }
        if (np_img_load_mem(buf, len, &tmp, 384, 216)) {
            publish_img(&g->bg, &tmp);
        }
        free(buf);
    }
}

bool np_load_hero_bg_into(const NpGame *g, uint32_t *dst_buf, int dst_w, int dst_h) {
    if (!g || !dst_buf) return false;
    char cache_path[256];
    snprintf(cache_path, sizeof(cache_path), "%s/cache/%s_bg.img", NP_DATA_DIR, g->id);
    if (np_img_load_file_into(cache_path, dst_buf, dst_w, dst_h)) {
        return true;
    }

    if (!g->bg_url[0]) return false;
    uint8_t *buf = NULL;
    size_t len = 0;
    bool ok = false;
    if (np_http_get_mem(g->bg_url, &buf, &len, NULL) && buf && len > 64) {
        if (np_data_fs_safe()) {
            FILE *f = fopen(cache_path, "wb");
            if (f) { fwrite(buf, 1, len, f); fclose(f); }
        }
        ok = np_img_load_mem_into(buf, len, dst_buf, dst_w, dst_h);
        free(buf);
    }
    return ok;
}
