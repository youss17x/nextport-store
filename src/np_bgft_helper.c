/*
 * NextPort Store BGFT Helper Payload (PS5 / elfldr port 9021)
 * Runs outside the PS5 sandbox with jailbreak privileges from elfldr,
 * listens on 127.0.0.1:12805, and executes libSceAppInstUtil / BGFT calls
 * on behalf of NextPort Store's sandboxed eboot.bin.
 */
#include <arpa/inet.h>
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <ps5/kernel.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>
#include <fcntl.h>

#include <psa/crypto.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/platform_time.h>
#include <mbedtls/ssl.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#pragma GCC diagnostic pop

#define NP_HELPER_PORT       12840
#define NP_HELPER_PROXY_PORT 12841
#define NP_PROXY_SLOTS       8
#define NP_HELPER_LOG        "/data/nextport/bgft_helper.log"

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
    uint32_t    slot;               /* +0x30 (verified from util.elf 0x7da58: movl $0, -0x38(%rbp)) */
    uint8_t     flag;               /* +0x34 (verified from util.elf 0x7da5f: movb $0, -0x34(%rbp)) */
    uint8_t     pad[3];             /* +0x35..0x37 -> total 0x38 bytes */
} NpBgftMetaInfo;

typedef struct {
    uint8_t raw[0x3000];            /* >= 0x2d60 bytes (verified from util.elf 0x7da6e) */
} NpPlayGoInfo;

extern int sceKernelIsInSandbox(void);
extern int sceKernelLoadStartModule(const char *path, size_t args, const void *argp,
                                    uint32_t flags, const void *opt, int *res);
extern int sceKernelDlsym(int handle, const char *symbol, void **addr);

typedef struct {
    int32_t code, version;
    char description[512];
    char type[9];
} NpInstallErrorInfo;

typedef struct {
    char status[16];
    char src_type[8];
    uint32_t remain_time;
    uint64_t downloaded;
    uint64_t initial_chunk;
    uint64_t total;
    uint32_t promote_progress;
    NpInstallErrorInfo error;
    int32_t local_copy_percent;
    uint8_t copy_only;
    char reserved[256];
} NpInstallStatus;

typedef int (*fn_app_inst_init_t)(void);
typedef int (*fn_app_exists_t)(const char *title_id, int *exists);
typedef int (*fn_app_install_pkg_t)(const char *pkg_path, int reserved);
typedef int (*fn_app_uninstall_t)(const char *title_id);
typedef int (*fn_install_by_pkg_t)(NpBgftMetaInfo *meta,
                                   NpAppInstallPkgInfo *pkg_info,
                                   NpPlayGoInfo *playgo);
typedef int (*fn_install_status_t)(const char *content_id, NpInstallStatus *st);

typedef struct {
    uint32_t size;
    int32_t  user_id;
    uint32_t app_opt;
    uint64_t crash_report;
    uint64_t check_flag;
} NpLncAppParam;

typedef int (*fn_lnc_init_t)(void);
typedef int (*fn_lnc_launch_t)(const char *tid, const char *argv[], NpLncAppParam *param);
typedef int (*fn_lnc_get_app_id_t)(const char *tid);
typedef int (*fn_lnc_kill_app_t)(int app_id);
typedef int (*fn_user_init_t)(const void *param);
typedef int (*fn_user_fg_t)(int32_t *uid);

static fn_app_inst_init_t   g_fn_init = NULL;
static fn_app_exists_t      g_fn_exists = NULL;
static fn_app_install_pkg_t g_fn_install_pkg = NULL;
static fn_app_uninstall_t   g_fn_uninstall = NULL;
static fn_install_by_pkg_t  g_fn_install_by_pkg = NULL;
static fn_install_status_t  g_fn_install_status = NULL;
static fn_lnc_init_t        g_fn_lnc_init = NULL;
static fn_lnc_launch_t      g_fn_lnc_launch = NULL;
static fn_lnc_get_app_id_t  g_fn_lnc_get_app_id = NULL;
static fn_lnc_kill_app_t    g_fn_lnc_kill_app = NULL;
static volatile pid_t       g_store_pid = 0;
static fn_user_init_t       g_fn_user_init = NULL;
static fn_user_fg_t         g_fn_user_fg = NULL;
static NpPlayGoInfo         g_playgo_info;

static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;

static void log_line(const char *msg) {
    pthread_mutex_lock(&g_log_lock);
    mkdir("/data/nextport", 0777);
    FILE *f = fopen(NP_HELPER_LOG, "ab");
    if (f) {
        fprintf(f, "%s\n", msg);
        fclose(f);
    }
    pthread_mutex_unlock(&g_log_lock);
}

static void send_reply(int fd, const char *msg) {
    size_t len = strlen(msg);
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, msg + off, len - off, 0);
        if (n <= 0) break;
        off += (size_t)n;
    }
}

static int load_appinst(void) {
    char lbuf[256];

    void *hipmi = dlopen("libSceIpmi.sprx", RTLD_LAZY);
    void *h = dlopen("libSceAppInstUtil.sprx", RTLD_LAZY);
    if (!h) h = dlopen("/system/common/lib/libSceAppInstUtil.sprx", RTLD_LAZY);
    snprintf(lbuf, sizeof(lbuf), "DLOPEN ipmi=%p appinst=%p err=%s",
             hipmi, h, h ? "ok" : (dlerror() ? dlerror() : "null"));
    log_line(lbuf);

    int init_rc = -1;
    if (h) {
        g_fn_init = (fn_app_inst_init_t)dlsym(h, "sceAppInstUtilInitialize");
        g_fn_exists = (fn_app_exists_t)dlsym(h, "sceAppInstUtilAppExists");
        g_fn_install_pkg = (fn_app_install_pkg_t)dlsym(h, "sceAppInstUtilAppInstallPkg");
        g_fn_uninstall = (fn_app_uninstall_t)dlsym(h, "sceAppInstUtilAppUnInstall");
        g_fn_install_by_pkg = (fn_install_by_pkg_t)dlsym(h, "sceAppInstUtilInstallByPackage");
        g_fn_install_status = (fn_install_status_t)dlsym(h, "sceAppInstUtilGetInstallStatus");
        snprintf(lbuf, sizeof(lbuf),
                 "DLSYM init=%p exists=%p pkg=%p bypkg=%p stat=%p",
                 (void *)g_fn_init, (void *)g_fn_exists,
                 (void *)g_fn_install_pkg, (void *)g_fn_install_by_pkg,
                 (void *)g_fn_install_status);
        log_line(lbuf);

        if (g_fn_init) {
            init_rc = g_fn_init();
            snprintf(lbuf, sizeof(lbuf), "INIT sceAppInstUtilInitialize rc=0x%08x", (unsigned)init_rc);
            log_line(lbuf);
        }
    }

    void *hsys = dlopen("libSceSystemService.sprx", RTLD_LAZY);
    if (!hsys) hsys = dlopen("/system/common/lib/libSceSystemService.sprx", RTLD_LAZY);
    if (hsys) {
        g_fn_lnc_init = (fn_lnc_init_t)dlsym(hsys, "sceLncUtilInitialize");
        g_fn_lnc_launch = (fn_lnc_launch_t)dlsym(hsys, "sceLncUtilLaunchApp");
        g_fn_lnc_get_app_id = (fn_lnc_get_app_id_t)dlsym(hsys, "sceLncUtilGetAppId");
        g_fn_lnc_kill_app = (fn_lnc_kill_app_t)dlsym(hsys, "sceLncUtilKillApp");
        if (g_fn_lnc_init) {
            int lrc = g_fn_lnc_init();
            snprintf(lbuf, sizeof(lbuf), "LNC_INIT rc=0x%08x launch=%p getid=%p kill=%p",
                     (unsigned)lrc, (void *)g_fn_lnc_launch,
                     (void *)g_fn_lnc_get_app_id, (void *)g_fn_lnc_kill_app);
            log_line(lbuf);
        }
    }
    void *husr = dlopen("libSceUserService.sprx", RTLD_LAZY);
    if (!husr) husr = dlopen("/system/common/lib/libSceUserService.sprx", RTLD_LAZY);
    if (husr) {
        g_fn_user_init = (fn_user_init_t)dlsym(husr, "sceUserServiceInitialize");
        g_fn_user_fg = (fn_user_fg_t)dlsym(husr, "sceUserServiceGetForegroundUser");
        if (g_fn_user_init) (void)g_fn_user_init(NULL);
    }
    return h ? 0 : -1;
}

static pthread_mutex_t g_bgft_lock = PTHREAD_MUTEX_INITIALIZER;

/* --- Persistent 8-slot mbedTLS 3.6.7 HTTP/1.1 Range Proxy (127.0.0.1:12825) --- */
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen) {
    (void)data;
    arc4random_buf(output, len);
    if (olen) *olen = len;
    return 0;
}

struct tm *mbedtls_platform_gmtime_r(const mbedtls_time_t *tt, struct tm *tm_buf) {
    time_t t = (time_t)(*tt);
    return gmtime_r(&t, tm_buf);
}

static mbedtls_entropy_context  g_entropy;
static mbedtls_ctr_drbg_context g_drbg;
static mbedtls_ssl_config       g_ssl_conf;
static pthread_mutex_t          g_rng_lock = PTHREAD_MUTEX_INITIALIZER;
static int                      g_proxy_ready = 0;

static int locked_rng(void *ctx, unsigned char *out, size_t len) {
    pthread_mutex_lock(&g_rng_lock);
    int rc = mbedtls_ctr_drbg_random(ctx, out, len);
    pthread_mutex_unlock(&g_rng_lock);
    return rc;
}

static int tls_bio_send(void *ctx, const unsigned char *buf, size_t len) {
    int fd = *(int *)ctx;
    ssize_t n = send(fd, buf, len, 0);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        return -1;
    }
    return (int)n;
}

static int tls_bio_recv(void *ctx, unsigned char *buf, size_t len) {
    int fd = *(int *)ctx;
    ssize_t n = recv(fd, buf, len, 0);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return MBEDTLS_ERR_SSL_WANT_READ;
        return -1;
    }
    if (n == 0) return MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
    return (int)n;
}

typedef struct {
    char     cdn_url[2048];
    char     resolve_url[600];
    char     worker_key[128];
    uint64_t total_size;
    time_t   last_refresh;
} ProxySlot;

static ProxySlot       g_proxy_slots[NP_PROXY_SLOTS];
static int             g_proxy_next = 0;
static pthread_mutex_t g_proxy_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_proxy_refresh_lock = PTHREAD_MUTEX_INITIALIZER;

static int parse_https_url(const char *url, char *host, size_t hcap, int *port, const char **path_out) {
    const char *p = url;
    int def_port = 443;
    if (strncmp(p, "https://", 8) == 0) { p += 8; def_port = 443; }
    else if (strncmp(p, "http://", 7) == 0) { p += 7; def_port = 80; }
    else return -1;

    const char *slash = strchr(p, '/');
    const char *host_end = slash ? slash : (p + strlen(p));
    const char *colon = memchr(p, ':', (size_t)(host_end - p));
    size_t hlen = colon ? (size_t)(colon - p) : (size_t)(host_end - p);
    if (hlen == 0 || hlen >= hcap) return -1;
    memcpy(host, p, hlen);
    host[hlen] = '\0';
    *port = colon ? atoi(colon + 1) : def_port;
    *path_out = slash ? slash : "/";
    return 0;
}

/* --- DNS Cache + Persistent TLS Keep-Alive Connection Pool (4 slots) --- */
static char            g_dns_host[256];
static struct in_addr  g_dns_addr;
static time_t          g_dns_ts = 0;
static pthread_mutex_t g_dns_lock = PTHREAD_MUTEX_INITIALIZER;

static int resolve_host_cached(const char *host, struct in_addr *out) {
    time_t now = time(NULL);
    pthread_mutex_lock(&g_dns_lock);
    if (g_dns_host[0] && strcmp(g_dns_host, host) == 0 && (now - g_dns_ts) < 300) {
        *out = g_dns_addr;
        pthread_mutex_unlock(&g_dns_lock);
        return 0;
    }
    pthread_mutex_unlock(&g_dns_lock);

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) return -1;
    struct in_addr a = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    freeaddrinfo(res);

    pthread_mutex_lock(&g_dns_lock);
    strncpy(g_dns_host, host, sizeof(g_dns_host) - 1);
    g_dns_host[sizeof(g_dns_host) - 1] = '\0';
    g_dns_addr = a;
    g_dns_ts = now;
    pthread_mutex_unlock(&g_dns_lock);
    *out = a;
    return 0;
}

static int connect_tcp(const char *host, int port) {
    struct in_addr ip;
    if (resolve_host_cached(host, &ip) != 0) return -1;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    struct timeval tv = { 45, 0 };
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int one = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    int rcvbuf = 4 * 1024 * 1024;
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr = ip;

    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

#define NP_TLS_POOL_SIZE 16
#define NP_TLS_IDLE_TTL  20
typedef struct {
    int                 in_use;
    int                 valid;
    int                 fd;
    int                 port;
    time_t              last_used;
    char                host[256];
    mbedtls_ssl_context ssl;
} TlsConn;

static TlsConn         g_tls_pool[NP_TLS_POOL_SIZE];
static pthread_mutex_t g_tls_pool_lock = PTHREAD_MUTEX_INITIALIZER;

static TlsConn *tls_pool_acquire(const char *host, int port, int force_fresh) {
    time_t now = time(NULL);
    /* 1. Evict stale idle TLS connections (> 20s) and optionally reuse a fresh keep-alive one */
    pthread_mutex_lock(&g_tls_pool_lock);
    for (int i = 0; i < NP_TLS_POOL_SIZE; i++) {
        if (!g_tls_pool[i].in_use && g_tls_pool[i].valid) {
            if ((now - g_tls_pool[i].last_used) > NP_TLS_IDLE_TTL) {
                mbedtls_ssl_free(&g_tls_pool[i].ssl);
                if (g_tls_pool[i].fd >= 0) close(g_tls_pool[i].fd);
                g_tls_pool[i].valid = 0;
                g_tls_pool[i].fd = -1;
            } else if (!force_fresh && g_tls_pool[i].port == port && strcmp(g_tls_pool[i].host, host) == 0) {
                g_tls_pool[i].in_use = 1;
                pthread_mutex_unlock(&g_tls_pool_lock);
                return &g_tls_pool[i];
            }
        }
    }
    /* 2. Claim a free slot */
    TlsConn *slot = NULL;
    for (int i = 0; i < NP_TLS_POOL_SIZE; i++) {
        if (!g_tls_pool[i].in_use && !g_tls_pool[i].valid) {
            g_tls_pool[i].in_use = 1;
            slot = &g_tls_pool[i];
            break;
        }
    }
    if (!slot) {
        for (int i = 0; i < NP_TLS_POOL_SIZE; i++) {
            if (!g_tls_pool[i].in_use) {
                g_tls_pool[i].in_use = 1;
                if (g_tls_pool[i].valid) {
                    mbedtls_ssl_free(&g_tls_pool[i].ssl);
                    if (g_tls_pool[i].fd >= 0) close(g_tls_pool[i].fd);
                    g_tls_pool[i].valid = 0;
                    g_tls_pool[i].fd = -1;
                }
                slot = &g_tls_pool[i];
                break;
            }
        }
    }
    pthread_mutex_unlock(&g_tls_pool_lock);

    TlsConn *c = slot ? slot : (TlsConn *)calloc(1, sizeof(TlsConn));
    if (!c) return NULL;
    c->fd = connect_tcp(host, port);
    if (c->fd < 0) {
        if (slot) {
            pthread_mutex_lock(&g_tls_pool_lock);
            slot->in_use = 0;
            pthread_mutex_unlock(&g_tls_pool_lock);
        } else {
            free(c);
        }
        return NULL;
    }

    mbedtls_ssl_init(&c->ssl);
    if (mbedtls_ssl_setup(&c->ssl, &g_ssl_conf) != 0 ||
        mbedtls_ssl_set_hostname(&c->ssl, host) != 0) {
        mbedtls_ssl_free(&c->ssl);
        close(c->fd);
        c->fd = -1;
        if (slot) {
            pthread_mutex_lock(&g_tls_pool_lock);
            slot->in_use = 0;
            pthread_mutex_unlock(&g_tls_pool_lock);
        } else {
            free(c);
        }
        return NULL;
    }
    mbedtls_ssl_set_bio(&c->ssl, &c->fd, tls_bio_send, tls_bio_recv, NULL);

    int hs_rc = 0;
    while ((hs_rc = mbedtls_ssl_handshake(&c->ssl)) != 0) {
        if (hs_rc != MBEDTLS_ERR_SSL_WANT_READ && hs_rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
            mbedtls_ssl_free(&c->ssl);
            close(c->fd);
            c->fd = -1;
            if (slot) {
                pthread_mutex_lock(&g_tls_pool_lock);
                slot->in_use = 0;
                pthread_mutex_unlock(&g_tls_pool_lock);
            } else {
                free(c);
            }
            return NULL;
        }
    }

    strncpy(c->host, host, sizeof(c->host) - 1);
    c->host[sizeof(c->host) - 1] = '\0';
    c->port = port;
    c->valid = 1;
    return c;
}

static void tls_pool_release(TlsConn *c, int keep_alive) {
    if (!c) return;
    int is_pooled = (c >= g_tls_pool && c < g_tls_pool + NP_TLS_POOL_SIZE);
    if (!keep_alive || !is_pooled) {
        if (c->valid) {
            mbedtls_ssl_free(&c->ssl);
            if (c->fd >= 0) close(c->fd);
            c->valid = 0;
            c->fd = -1;
        }
        if (is_pooled) {
            pthread_mutex_lock(&g_tls_pool_lock);
            c->in_use = 0;
            pthread_mutex_unlock(&g_tls_pool_lock);
        } else {
            free(c);
        }
    } else {
        pthread_mutex_lock(&g_tls_pool_lock);
        c->last_used = time(NULL);
        c->in_use = 0;
        pthread_mutex_unlock(&g_tls_pool_lock);
    }
}

static int send_all_fd(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t off = 0;
    while (off < len) {
        ssize_t s = send(fd, p + off, len - off, 0);
        if (s <= 0) return -1;
        off += (size_t)s;
    }
    return 0;
}

/* --- 12-Worker VIP Turbo Sliding-Window Ring Buffer Pipeline (2 MB Chunks, 48 MB Ring — Sweet Spot) --- */
#define NP_PAR_WORKERS 12
#define NP_PAR_CHUNK   (2 * 1024 * 1024)
#define NP_RING_SLOTS  24

typedef struct {
    uint8_t *buf;
    size_t   len;
    uint64_t chunk_id;
    int      state; /* 0=FREE, 1=FETCHING, 2=READY, 3=ERROR */
} RingSlot;

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t  cv_free;
    pthread_cond_t  cv_ready;
    char            host[256];
    int             port;
    char            path[2048];
    int             slot_idx;
    uint64_t        r_start;
    uint64_t        r_end;
    uint64_t        total_chunks;
    uint64_t        next_assign;
    uint64_t        next_send;
    int             in_flight;
    int             max_inflight;
    int             speed_probed;
    int             abort_flag;
    RingSlot        slots[NP_RING_SLOTS];
} ParPipeline;

/* Auto-refresh expired signed HF/AWS CDN URL (1-hour TTL -> HTTP 403) via Worker ?resolve=1.
 * Serialized by g_proxy_refresh_lock and debounced (15s) so 12 parallel workers never stampede! */
static int refresh_proxy_slot_cdn(int slot_idx, char *out_cdn, size_t out_cap) {
    if (slot_idx < 0 || slot_idx >= NP_PROXY_SLOTS || !out_cdn || out_cap < 32) return 0;

    pthread_mutex_lock(&g_proxy_refresh_lock);

    char resolve_url[600];
    char wkey[128];
    char cur_cdn[2048];
    time_t last_ref = 0;
    pthread_mutex_lock(&g_proxy_lock);
    strncpy(resolve_url, g_proxy_slots[slot_idx].resolve_url, sizeof(resolve_url) - 1);
    resolve_url[sizeof(resolve_url) - 1] = '\0';
    strncpy(wkey, g_proxy_slots[slot_idx].worker_key, sizeof(wkey) - 1);
    wkey[sizeof(wkey) - 1] = '\0';
    strncpy(cur_cdn, g_proxy_slots[slot_idx].cdn_url, sizeof(cur_cdn) - 1);
    cur_cdn[sizeof(cur_cdn) - 1] = '\0';
    last_ref = g_proxy_slots[slot_idx].last_refresh;
    pthread_mutex_unlock(&g_proxy_lock);

    if (!resolve_url[0]) {
        pthread_mutex_unlock(&g_proxy_refresh_lock);
        return 0;
    }

    time_t now = time(NULL);
    if (last_ref > 0 && (now - last_ref) < 15 && strncmp(cur_cdn, "https://", 8) == 0) {
        strncpy(out_cdn, cur_cdn, out_cap - 1);
        out_cdn[out_cap - 1] = '\0';
        pthread_mutex_unlock(&g_proxy_refresh_lock);
        return 1;
    }

    char rhost[256];
    int rport = 443;
    const char *rpath = "/";
    if (parse_https_url(resolve_url, rhost, sizeof(rhost), &rport, &rpath) != 0) {
        pthread_mutex_unlock(&g_proxy_refresh_lock);
        return 0;
    }

    char *req = (char *)malloc(2048);
    char *resp = (char *)malloc(8192);
    if (!req || !resp) {
        free(req); free(resp);
        pthread_mutex_unlock(&g_proxy_refresh_lock);
        return 0;
    }

    int ulen = wkey[0]
        ? snprintf(req, 2048,
                   "GET %s HTTP/1.1\r\n"
                   "Host: %s\r\n"
                   "User-Agent: NextPortStore/1.0\r\n"
                   "X-NextPort-Key: %s\r\n"
                   "Connection: close\r\n\r\n",
                   rpath, rhost, wkey)
        : snprintf(req, 2048,
                   "GET %s HTTP/1.1\r\n"
                   "Host: %s\r\n"
                   "User-Agent: NextPortStore/1.0\r\n"
                   "Connection: close\r\n\r\n",
                   rpath, rhost);

    int ok = 0;
    for (int try_i = 0; try_i < 2 && !ok; try_i++) {
        TlsConn *tc = tls_pool_acquire(rhost, rport, 1);
        if (!tc) continue;
        int woff = 0;
        while (woff < ulen) {
            int wn = mbedtls_ssl_write(&tc->ssl, (const unsigned char *)req + woff, (size_t)(ulen - woff));
            if (wn == MBEDTLS_ERR_SSL_WANT_READ || wn == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (wn <= 0) { woff = -1; break; }
            woff += wn;
        }
        size_t got = 0;
        if (woff == ulen) {
            while (got + 1 < 8192) {
                int rn = mbedtls_ssl_read(&tc->ssl, (unsigned char *)resp + got, 8192 - 1 - got);
                if (rn == MBEDTLS_ERR_SSL_WANT_READ || rn == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
                if (rn <= 0) break;
                got += (size_t)rn;
            }
            resp[got] = '\0';
        }
        tls_pool_release(tc, 0);

        char *body = strstr(resp, "\r\n\r\n");
        if (!body) continue;
        int st = 0;
        const char *sp = strchr(resp, ' ');
        if (sp) st = atoi(sp + 1);
        if (st != 200) continue;
        body += 4;

        const char *k = strstr(body, "\"cdn_url\"");
        if (!k) continue;
        const char *colon = strchr(k + 9, ':');
        if (!colon) continue;
        const char *q1 = strchr(colon + 1, '"');
        if (!q1) continue;
        q1++;
        size_t j = 0;
        while (*q1 && *q1 != '"' && j + 1 < out_cap) {
            if (*q1 == '\\' && q1[1]) {
                q1++;
                if (*q1 == 'u' && q1[1] == '0' && q1[2] == '0' && q1[3] == '2' && q1[4] == '6') {
                    out_cdn[j++] = '&';
                    q1 += 5;
                    continue;
                }
                out_cdn[j++] = *q1++;
                continue;
            }
            out_cdn[j++] = *q1++;
        }
        out_cdn[j] = '\0';
        if (strncmp(out_cdn, "https://", 8) == 0) {
            pthread_mutex_lock(&g_proxy_lock);
            strncpy(g_proxy_slots[slot_idx].cdn_url, out_cdn, sizeof(g_proxy_slots[slot_idx].cdn_url) - 1);
            g_proxy_slots[slot_idx].cdn_url[sizeof(g_proxy_slots[slot_idx].cdn_url) - 1] = '\0';
            g_proxy_slots[slot_idx].last_refresh = time(NULL);
            pthread_mutex_unlock(&g_proxy_lock);
            char lbuf[96];
            snprintf(lbuf, sizeof(lbuf), "PROXY_REFRESH slot=%d ok", slot_idx);
            log_line(lbuf);
            ok = 1;
        }
    }

    free(req);
    free(resp);
    pthread_mutex_unlock(&g_proxy_refresh_lock);
    return ok;
}

static int fetch_range_into_buf(ParPipeline *pl, char *host, size_t hcap, int *port,
                                char *path, size_t pcap,
                                uint64_t start, uint64_t end, uint8_t *dst,
                                char *req, uint8_t *hbuf) {
    uint64_t expected = (end - start) + 1;
    int refreshed = 0;

    for (int attempt = 0; attempt < 6; attempt++) {
        if (attempt > 0 && !refreshed) usleep((useconds_t)(attempt * 500000));
        int ulen = snprintf(req, 3072,
                            "GET %s HTTP/1.1\r\n"
                            "Host: %s\r\n"
                            "User-Agent: NextPortStore/1.0\r\n"
                            "Range: bytes=%llu-%llu\r\n"
                            "Connection: keep-alive\r\n\r\n",
                            path, host,
                            (unsigned long long)start, (unsigned long long)end);
        TlsConn *tc = tls_pool_acquire(host, *port, (attempt > 0 || refreshed));
        if (!tc) continue;

        int woff = 0;
        while (woff < ulen) {
            int wn = mbedtls_ssl_write(&tc->ssl, (const unsigned char *)req + woff, (size_t)(ulen - woff));
            if (wn == MBEDTLS_ERR_SSL_WANT_READ || wn == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (wn <= 0) { woff = -1; break; }
            woff += wn;
        }
        if (woff < 0) { tls_pool_release(tc, 0); continue; }

        size_t hgot = 0;
        char *hdr_end = NULL;
        while (hgot + 1 < 8192) {
            int rn = mbedtls_ssl_read(&tc->ssl, hbuf + hgot, 8192 - 1 - hgot);
            if (rn == MBEDTLS_ERR_SSL_WANT_READ || rn == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (rn <= 0) break;
            hgot += (size_t)rn;
            hbuf[hgot] = '\0';
            hdr_end = strstr((char *)hbuf, "\r\n\r\n");
            if (hdr_end) break;
        }
        if (!hdr_end) { tls_pool_release(tc, 0); continue; }

        int status = 0;
        const char *sp = strchr((char *)hbuf, ' ');
        if (sp) status = atoi(sp + 1);
        if ((status == 403 || status == 401 || status == 410) && !refreshed && pl && pl->slot_idx >= 0) {
            tls_pool_release(tc, 0);
            char *fresh_url = (char *)malloc(2048);
            if (fresh_url) {
                int rok = refresh_proxy_slot_cdn(pl->slot_idx, fresh_url, 2048);
                if (rok) {
                    char nhost[256];
                    int nport = 443;
                    const char *npath = "/";
                    if (parse_https_url(fresh_url, nhost, sizeof(nhost), &nport, &npath) == 0) {
                        strncpy(host, nhost, hcap - 1); host[hcap - 1] = '\0';
                        *port = nport;
                        strncpy(path, npath, pcap - 1); path[pcap - 1] = '\0';
                        pthread_mutex_lock(&pl->mu);
                        strncpy(pl->host, nhost, sizeof(pl->host) - 1); pl->host[sizeof(pl->host) - 1] = '\0';
                        pl->port = nport;
                        strncpy(pl->path, npath, sizeof(pl->path) - 1); pl->path[sizeof(pl->path) - 1] = '\0';
                        pthread_mutex_unlock(&pl->mu);
                        refreshed = 1;
                        free(fresh_url);
                        continue;
                    }
                }
                free(fresh_url);
            }
            return 0;
        }
        if (status < 200 || status >= 300) { tls_pool_release(tc, 0); return 0; }

        int up_close = 0;
        const char *hp = (const char *)hbuf;
        while (hp < hdr_end) {
            if (strncasecmp(hp, "Connection:", 11) == 0) {
                const char *v = hp + 11;
                while (*v == ' ' || *v == '\t') v++;
                if (strncasecmp(v, "close", 5) == 0) up_close = 1;
            }
            const char *nl = strchr(hp, '\n');
            if (!nl || nl >= hdr_end) break;
            hp = nl + 1;
        }

        uint64_t got = 0;
        size_t body_off = (size_t)((hdr_end + 4) - (char *)hbuf);
        if (hgot > body_off) {
            size_t extra = hgot - body_off;
            if (extra > expected) extra = (size_t)expected;
            memcpy(dst, hbuf + body_off, extra);
            got += extra;
        }
        int err = 0;
        while (got < expected) {
            size_t want = (size_t)(expected - got);
            if (want > 256 * 1024) want = 256 * 1024;
            int rn = mbedtls_ssl_read(&tc->ssl, dst + got, want);
            if (rn == MBEDTLS_ERR_SSL_WANT_READ || rn == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (rn <= 0) { err = 1; break; }
            got += (uint64_t)rn;
        }
        tls_pool_release(tc, (!err && got == expected && !up_close));
        if (!err && got == expected) return 1;
    }
    return 0;
}

static volatile int g_last_inflight = 0;

static void *par_ring_worker(void *arg) {
    ParPipeline *pl = (ParPipeline *)arg;
    char *req = (char *)malloc(3072);
    uint8_t *hbuf = (uint8_t *)malloc(8192);
    char *wpath = (char *)malloc(2048);
    if (!req || !hbuf || !wpath) {
        free(req); free(hbuf); free(wpath);
        pthread_mutex_lock(&pl->mu);
        pl->abort_flag = 1;
        pthread_cond_broadcast(&pl->cv_ready);
        pthread_cond_broadcast(&pl->cv_free);
        pthread_mutex_unlock(&pl->mu);
        return NULL;
    }

    char whost[256];
    int  wport = 443;

    int is_vip = (pl->slot_idx >= 0 && pl->slot_idx < NP_PROXY_SLOTS &&
                  strstr(g_proxy_slots[pl->slot_idx].resolve_url, "vip=") != NULL);
    int cap_workers = is_vip ? NP_PAR_WORKERS : 4;
    for (;;) {
        pthread_mutex_lock(&pl->mu);
        if (pl->max_inflight <= 0) {
            pl->max_inflight = is_vip ? NP_PAR_WORKERS : 4;
        }
        while (!pl->abort_flag && pl->next_assign < pl->total_chunks &&
               (pl->in_flight >= pl->max_inflight ||
                pl->next_assign >= pl->next_send + NP_RING_SLOTS ||
                pl->slots[pl->next_assign % NP_RING_SLOTS].state != 0)) {
            pthread_cond_wait(&pl->cv_free, &pl->mu);
        }
        if (pl->abort_flag || pl->next_assign >= pl->total_chunks) {
            pthread_mutex_unlock(&pl->mu);
            break;
        }
        uint64_t cid = pl->next_assign++;
        pl->in_flight++;
        RingSlot *s = &pl->slots[cid % NP_RING_SLOTS];
        s->state = 1; /* FETCHING */
        s->chunk_id = cid;
        strncpy(whost, pl->host, sizeof(whost) - 1); whost[sizeof(whost) - 1] = '\0';
        wport = pl->port;
        strncpy(wpath, pl->path, 2047); wpath[2047] = '\0';
        if (pl->next_assign >= pl->total_chunks) pthread_cond_broadcast(&pl->cv_free);
        pthread_mutex_unlock(&pl->mu);

        uint64_t cstart = pl->r_start + cid * (uint64_t)NP_PAR_CHUNK;
        uint64_t cend = cstart + (uint64_t)NP_PAR_CHUNK - 1;
        if (cend > pl->r_end) cend = pl->r_end;
        struct timeval tv0, tv1;
        gettimeofday(&tv0, NULL);
        int ok = fetch_range_into_buf(pl, whost, sizeof(whost), &wport, wpath, 2048, cstart, cend, s->buf, req, hbuf);
        gettimeofday(&tv1, NULL);

        pthread_mutex_lock(&pl->mu);
        if (pl->in_flight > 0) pl->in_flight--;
        if (ok) {
            s->len = (size_t)((cend - cstart) + 1);
            s->state = 2; /* READY */
            /* Adaptive warm-connection speed probe: re-checks periodically so a single
             * cold TLS handshake or CDN hiccup can NEVER permanently lock a 28 GB
             * download to 1-3 workers! */
            if (cid >= 6 && (!pl->speed_probed || (cid & 15u) == 0)) {
                pl->speed_probed = 1;
                long ms = (tv1.tv_sec - tv0.tv_sec) * 1000L + (tv1.tv_usec - tv0.tv_usec) / 1000L;
                int want = 2;
                if (ms < 2500)      want = cap_workers; /* VIP: full 12x2MB (35-50+ MB/s), Free: 4x2MB */
                else if (ms < 4500) want = is_vip ? 8 : 4;
                else if (ms < 8000) want = is_vip ? 4 : 3;
                pl->max_inflight = want;
                if (pl->max_inflight >= 6) g_last_inflight = pl->max_inflight;
            }
            pthread_cond_broadcast(&pl->cv_free);
        } else {
            s->state = 3; /* ERROR */
            pl->abort_flag = 1;
            pthread_cond_broadcast(&pl->cv_free);
        }
        pthread_cond_signal(&pl->cv_ready);
        pthread_mutex_unlock(&pl->mu);
    }

    free(wpath);
    free(hbuf);
    free(req);
    return NULL;
}

typedef struct {
    char host[256];
    int  port;
} PrewarmArg;

static void *tls_prewarm_one(void *arg) {
    PrewarmArg *pa = (PrewarmArg *)arg;
    TlsConn *tc = tls_pool_acquire(pa->host, pa->port, 1);
    if (tc) tls_pool_release(tc, 1);
    free(pa);
    return NULL;
}

static void trigger_tls_prewarm(const char *cdn_url) {
    char host[256] = {0};
    char path[2048] = {0};
    int port = 443;
    if (!cdn_url || strncmp(cdn_url, "https://", 8) != 0) return;
    const char *p = cdn_url + 8;
    const char *slash = strchr(p, '/');
    size_t hlen = slash ? (size_t)(slash - p) : strlen(p);
    if (hlen == 0 || hlen >= sizeof(host)) return;
    memcpy(host, p, hlen);
    host[hlen] = '\0';
    char *col = strchr(host, ':');
    if (col) { *col = '\0'; port = atoi(col + 1); }
    (void)path;

    for (int i = 0; i < NP_PAR_WORKERS; i++) {
        PrewarmArg *pa = (PrewarmArg *)malloc(sizeof(PrewarmArg));
        if (!pa) break;
        strncpy(pa->host, host, sizeof(pa->host) - 1);
        pa->host[sizeof(pa->host) - 1] = '\0';
        pa->port = port;
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 256 * 1024);
        if (pthread_create(&th, &attr, tls_prewarm_one, pa) == 0) {
            pthread_detach(th);
        } else {
            free(pa);
        }
        pthread_attr_destroy(&attr);
    }
}

static void stream_parallel_range(int csock, int slot_idx, const char *host, int port, const char *path,
                                  uint64_t r_start, uint64_t r_end, uint64_t total_size, int has_range) {
    uint64_t content_len = (r_end - r_start) + 1;
    int sndbuf = 4 * 1024 * 1024;
    (void)setsockopt(csock, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
    int one = 1;
    (void)setsockopt(csock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    char out_hdr[512];
    int ohlen;
    if (has_range && total_size > 0) {
        ohlen = snprintf(out_hdr, sizeof(out_hdr),
                         "HTTP/1.1 206 Partial Content\r\n"
                         "Content-Type: application/octet-stream\r\n"
                         "Accept-Ranges: bytes\r\n"
                         "Content-Range: bytes %llu-%llu/%llu\r\n"
                         "Content-Length: %llu\r\n"
                         "Connection: close\r\n\r\n",
                         (unsigned long long)r_start, (unsigned long long)r_end,
                         (unsigned long long)total_size, (unsigned long long)content_len);
    } else {
        ohlen = snprintf(out_hdr, sizeof(out_hdr),
                         "HTTP/1.1 200 OK\r\n"
                         "Content-Type: application/octet-stream\r\n"
                         "Accept-Ranges: bytes\r\n"
                         "Content-Length: %llu\r\n"
                         "Connection: close\r\n\r\n",
                         (unsigned long long)total_size);
    }
    if (send_all_fd(csock, out_hdr, (size_t)ohlen) != 0) return;

    ParPipeline *pl = (ParPipeline *)calloc(1, sizeof(ParPipeline));
    if (!pl) return;
    pthread_mutex_init(&pl->mu, NULL);
    pthread_cond_init(&pl->cv_free, NULL);
    pthread_cond_init(&pl->cv_ready, NULL);
    strncpy(pl->host, host, sizeof(pl->host) - 1); pl->host[sizeof(pl->host) - 1] = '\0';
    pl->port = port;
    strncpy(pl->path, path, sizeof(pl->path) - 1); pl->path[sizeof(pl->path) - 1] = '\0';
    pl->slot_idx = slot_idx;
    pl->r_start = r_start;
    pl->r_end = r_end;
    pl->total_chunks = (content_len + (uint64_t)NP_PAR_CHUNK - 1) / (uint64_t)NP_PAR_CHUNK;

    for (int i = 0; i < NP_RING_SLOTS; i++) {
        pl->slots[i].buf = (uint8_t *)malloc(NP_PAR_CHUNK);
        if (!pl->slots[i].buf) {
            for (int k = 0; k < i; k++) free(pl->slots[k].buf);
            pthread_cond_destroy(&pl->cv_ready);
            pthread_cond_destroy(&pl->cv_free);
            pthread_mutex_destroy(&pl->mu);
            free(pl);
            return;
        }
    }

    int nworkers = (pl->total_chunks < (uint64_t)NP_PAR_WORKERS) ? (int)pl->total_chunks : NP_PAR_WORKERS;
    pthread_t ths[NP_PAR_WORKERS];
    int spawned = 0;
    for (int i = 0; i < nworkers; i++) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 256 * 1024);
        if (pthread_create(&ths[spawned], &attr, par_ring_worker, pl) == 0) {
            spawned++;
        }
        pthread_attr_destroy(&attr);
    }

    if (spawned == 0) {
        pl->abort_flag = 1;
    } else {
        while (pl->next_send < pl->total_chunks) {
            pthread_mutex_lock(&pl->mu);
            RingSlot *s = &pl->slots[pl->next_send % NP_RING_SLOTS];
            while (!pl->abort_flag && !(s->state == 2 && s->chunk_id == pl->next_send) && s->state != 3) {
                pthread_cond_wait(&pl->cv_ready, &pl->mu);
            }
            if (pl->abort_flag || s->state != 2 || s->chunk_id != pl->next_send) {
                pl->abort_flag = 1;
                pthread_cond_broadcast(&pl->cv_free);
                pthread_mutex_unlock(&pl->mu);
                break;
            }
            uint8_t *send_buf = s->buf;
            size_t send_len = s->len;
            pthread_mutex_unlock(&pl->mu);

            int s_err = send_all_fd(csock, send_buf, send_len);

            pthread_mutex_lock(&pl->mu);
            s->state = 0; /* FREE */
            if (s_err != 0) {
                pl->abort_flag = 1;
                pthread_cond_broadcast(&pl->cv_free);
                pthread_mutex_unlock(&pl->mu);
                break;
            }
            pl->next_send++;
            pthread_cond_broadcast(&pl->cv_free);
            pthread_mutex_unlock(&pl->mu);
        }
    }

    for (int i = 0; i < spawned; i++) {
        pthread_join(ths[i], NULL);
    }
    for (int i = 0; i < NP_RING_SLOTS; i++) free(pl->slots[i].buf);
    pthread_cond_destroy(&pl->cv_ready);
    pthread_cond_destroy(&pl->cv_free);
    pthread_mutex_destroy(&pl->mu);
    free(pl);
}

static void *proxy_client_thread(void *arg) {
    int csock = (int)(intptr_t)arg;
    struct timeval tv = { 30, 0 };
    (void)setsockopt(csock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(csock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char req_buf[2048];
    ssize_t rlen = recv(csock, req_buf, sizeof(req_buf) - 1, 0);
    if (rlen <= 0) { close(csock); return NULL; }
    req_buf[rlen] = '\0';

    int is_head = (strncmp(req_buf, "HEAD ", 5) == 0);
    int slot = 0;
    const char *pkgp = strstr(req_buf, "/pkg/");
    if (pkgp) {
        slot = atoi(pkgp + 5);
        if (slot < 0 || slot >= NP_PROXY_SLOTS) slot = 0;
    }

    char *cdn_url = (char *)malloc(2048);
    if (!cdn_url) { close(csock); return NULL; }
    uint64_t total_size = 0;
    pthread_mutex_lock(&g_proxy_lock);
    strncpy(cdn_url, g_proxy_slots[slot].cdn_url, 2047);
    cdn_url[2047] = '\0';
    total_size = g_proxy_slots[slot].total_size;
    pthread_mutex_unlock(&g_proxy_lock);

    if (!cdn_url[0]) {
        const char *nf = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        (void)send_all_fd(csock, nf, strlen(nf));
        free(cdn_url);
        close(csock);
        return NULL;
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

    if (is_head) {
        char resp[512];
        int n = snprintf(resp, sizeof(resp),
                         "HTTP/1.1 200 OK\r\n"
                         "Content-Type: application/octet-stream\r\n"
                         "Accept-Ranges: bytes\r\n"
                         "Content-Length: %llu\r\n"
                         "Connection: close\r\n\r\n",
                         (unsigned long long)total_size);
        (void)send_all_fd(csock, resp, (size_t)n);
        free(cdn_url);
        close(csock);
        return NULL;
    }

    uint64_t r_start = 0;
    uint64_t r_end = (total_size > 0) ? (total_size - 1) : 0;
    int has_range = 0;
    if (range_hdr[0] && strncmp(range_hdr, "bytes=", 6) == 0) {
        has_range = 1;
        const char *p = range_hdr + 6;
        r_start = strtoull(p, NULL, 10);
        const char *dash = strchr(p, '-');
        if (dash && dash[1] && isdigit((unsigned char)dash[1])) {
            r_end = strtoull(dash + 1, NULL, 10);
        }
        if (total_size > 0 && r_end >= total_size) r_end = total_size - 1;
    }
    uint64_t content_len = (total_size > 0 && r_end >= r_start) ? ((r_end - r_start) + 1) : total_size;

    /* Local disk PKG streaming (file:///data/pkg/... or file:///mnt/usb0/...) for native PS5 BGFT! */
    if (strncmp(cdn_url, "file://", 7) == 0) {
        const char *lpath = cdn_url + 7;
        int lfd = open(lpath, O_RDONLY);
        if (lfd < 0) {
            const char *nf = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            (void)send_all_fd(csock, nf, strlen(nf));
            free(cdn_url);
            close(csock);
            return NULL;
        }
        char hdr[512];
        int hn = has_range
            ? snprintf(hdr, sizeof(hdr),
                       "HTTP/1.1 206 Partial Content\r\n"
                       "Content-Type: application/octet-stream\r\n"
                       "Accept-Ranges: bytes\r\n"
                       "Content-Range: bytes %llu-%llu/%llu\r\n"
                       "Content-Length: %llu\r\n"
                       "Connection: close\r\n\r\n",
                       (unsigned long long)r_start, (unsigned long long)r_end,
                       (unsigned long long)total_size, (unsigned long long)content_len)
            : snprintf(hdr, sizeof(hdr),
                       "HTTP/1.1 200 OK\r\n"
                       "Content-Type: application/octet-stream\r\n"
                       "Accept-Ranges: bytes\r\n"
                       "Content-Length: %llu\r\n"
                       "Connection: close\r\n\r\n",
                       (unsigned long long)content_len);
        (void)send_all_fd(csock, hdr, (size_t)hn);
        uint8_t *lbuf = (uint8_t *)malloc(1024 * 1024);
        if (lbuf && lseek(lfd, (off_t)r_start, SEEK_SET) >= 0) {
            uint64_t rem = content_len;
            while (rem > 0) {
                size_t want = (rem > 1024 * 1024) ? (1024 * 1024) : (size_t)rem;
                ssize_t rn = read(lfd, lbuf, want);
                if (rn <= 0) break;
                if (send_all_fd(csock, lbuf, (size_t)rn) != 0) break;
                rem -= (uint64_t)rn;
            }
        }
        free(lbuf);
        close(lfd);
        free(cdn_url);
        close(csock);
        return NULL;
    }

    char host[256];
    int port = 443;
    const char *path = "/";
    if (parse_https_url(cdn_url, host, sizeof(host), &port, &path) != 0) {
        log_line("PROXY_ERR bad_url");
        free(cdn_url);
        close(csock);
        return NULL;
    }

    /* Fast-path for large PKG streams (>= 2 MB): parallel keep-alive TLS connections! */
    if (total_size > 0 && content_len >= (2u * 1024u * 1024u)) {
        stream_parallel_range(csock, slot, host, port, path, r_start, r_end, total_size, has_range);
        free(cdn_url);
        close(csock);
        return NULL;
    }

    char *up_req = (char *)malloc(3072);
    size_t bsz = 256 * 1024;
    uint8_t *buf = (uint8_t *)malloc(bsz);
    if (!up_req || !buf) {
        free(up_req); free(buf); free(cdn_url); close(csock);
        return NULL;
    }
    int ulen;
    if (has_range) {
        ulen = snprintf(up_req, 3072,
                        "GET %s HTTP/1.1\r\n"
                        "Host: %s\r\n"
                        "User-Agent: NextPortStore/1.0\r\n"
                        "Range: %s\r\n"
                        "Connection: keep-alive\r\n\r\n",
                        path, host, range_hdr);
    } else {
        ulen = snprintf(up_req, 3072,
                        "GET %s HTTP/1.1\r\n"
                        "Host: %s\r\n"
                        "User-Agent: NextPortStore/1.0\r\n"
                        "Connection: keep-alive\r\n\r\n",
                        path, host);
    }

    /* Try up to 3 attempts: stale pooled socket -> fresh TLS -> auto-refresh signed CDN URL on 403 */
    TlsConn *tc = NULL;
    size_t hgot = 0;
    char *hdr_end = NULL;
    int status = 0;
    int refreshed = 0;
    for (int attempt = 0; attempt < 3; attempt++) {
        tc = tls_pool_acquire(host, port, (attempt > 0 || refreshed));
        if (!tc) break;

        int woff = 0;
        while (woff < ulen) {
            int wn = mbedtls_ssl_write(&tc->ssl, (const unsigned char *)up_req + woff, (size_t)(ulen - woff));
            if (wn == MBEDTLS_ERR_SSL_WANT_READ || wn == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (wn <= 0) { woff = -1; break; }
            woff += wn;
        }
        if (woff < 0) {
            tls_pool_release(tc, 0);
            tc = NULL;
            continue;
        }

        hgot = 0;
        hdr_end = NULL;
        while (hgot + 1 < 8192) {
            int rn = mbedtls_ssl_read(&tc->ssl, buf + hgot, 8192 - 1 - hgot);
            if (rn == MBEDTLS_ERR_SSL_WANT_READ || rn == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (rn <= 0) break;
            hgot += (size_t)rn;
            buf[hgot] = '\0';
            hdr_end = strstr((char *)buf, "\r\n\r\n");
            if (hdr_end) break;
        }
        if (hdr_end) {
            const char *sp = strchr((char *)buf, ' ');
            if (sp) status = atoi(sp + 1);
            if ((status == 403 || status == 401 || status == 410) && !refreshed) {
                tls_pool_release(tc, 0);
                tc = NULL;
                if (refresh_proxy_slot_cdn(slot, cdn_url, 2048) &&
                    parse_https_url(cdn_url, host, sizeof(host), &port, &path) == 0) {
                    if (has_range) {
                        ulen = snprintf(up_req, 3072,
                                        "GET %s HTTP/1.1\r\n"
                                        "Host: %s\r\n"
                                        "User-Agent: NextPortStore/1.0\r\n"
                                        "Range: %s\r\n"
                                        "Connection: keep-alive\r\n\r\n",
                                        path, host, range_hdr);
                    } else {
                        ulen = snprintf(up_req, 3072,
                                        "GET %s HTTP/1.1\r\n"
                                        "Host: %s\r\n"
                                        "User-Agent: NextPortStore/1.0\r\n"
                                        "Connection: keep-alive\r\n\r\n",
                                        path, host);
                    }
                    refreshed = 1;
                    continue;
                }
            }
            break;
        }
        tls_pool_release(tc, 0);
        tc = NULL;
    }
    free(cdn_url);
    free(up_req);

    if (!tc || !hdr_end || status < 200 || status >= 300) {
        if (tc) tls_pool_release(tc, 0);
        free(buf);
        close(csock);
        return NULL;
    }

    /* Parse upstream Content-Length + Connection header so we know when to safely reuse TLS socket */
    uint64_t up_clen = 0;
    int has_up_clen = 0;
    int up_close = 0;
    const char *hp = (const char *)buf;
    while (hp < hdr_end) {
        if (strncasecmp(hp, "Content-Length:", 15) == 0) {
            up_clen = strtoull(hp + 15, NULL, 10);
            has_up_clen = 1;
        } else if (strncasecmp(hp, "Connection:", 11) == 0) {
            const char *v = hp + 11;
            while (*v == ' ' || *v == '\t') v++;
            if (strncasecmp(v, "close", 5) == 0) up_close = 1;
        }
        const char *nl = strchr(hp, '\n');
        if (!nl || nl >= hdr_end) break;
        hp = nl + 1;
    }

    int sndbuf = 2 * 1024 * 1024;
    (void)setsockopt(csock, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
    int one = 1;
    (void)setsockopt(csock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    char out_hdr[512];
    int ohlen;
    if (has_range && total_size > 0) {
        ohlen = snprintf(out_hdr, sizeof(out_hdr),
                         "HTTP/1.1 206 Partial Content\r\n"
                         "Content-Type: application/octet-stream\r\n"
                         "Accept-Ranges: bytes\r\n"
                         "Content-Range: bytes %llu-%llu/%llu\r\n"
                         "Content-Length: %llu\r\n"
                         "Connection: close\r\n\r\n",
                         (unsigned long long)r_start, (unsigned long long)r_end,
                         (unsigned long long)total_size, (unsigned long long)content_len);
    } else {
        ohlen = snprintf(out_hdr, sizeof(out_hdr),
                         "HTTP/1.1 200 OK\r\n"
                         "Content-Type: application/octet-stream\r\n"
                         "Accept-Ranges: bytes\r\n"
                         "Content-Length: %llu\r\n"
                         "Connection: close\r\n\r\n",
                         (unsigned long long)total_size);
    }

    int broken = (send_all_fd(csock, out_hdr, (size_t)ohlen) != 0);
    uint64_t body_read = 0;
    if (!broken) {
        size_t body_off = (size_t)((hdr_end + 4) - (char *)buf);
        if (hgot > body_off) {
            size_t extra = hgot - body_off;
            body_read += extra;
            if (send_all_fd(csock, buf + body_off, extra) != 0) broken = 1;
        }
    }
    while (!broken) {
        if (has_up_clen && body_read >= up_clen) break;
        size_t want = bsz;
        if (has_up_clen && (up_clen - body_read) < want) want = (size_t)(up_clen - body_read);
        int rn = mbedtls_ssl_read(&tc->ssl, buf, want);
        if (rn == MBEDTLS_ERR_SSL_WANT_READ || rn == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (rn <= 0) { broken = 1; break; }
        body_read += (uint64_t)rn;
        if (send_all_fd(csock, buf, (size_t)rn) != 0) { broken = 1; break; }
    }

    int reusable = (!broken && has_up_clen && body_read == up_clen && !up_close);
    tls_pool_release(tc, reusable);
    free(buf);
    close(csock);
    return NULL;
}

static void *proxy_server_thread(void *arg) {
    int lsock = (int)(intptr_t)arg;
    for (;;) {
        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        int csock = accept(lsock, (struct sockaddr *)&cli, &clen);
        if (csock < 0) {
            if (errno == EINTR) continue;
            usleep(50000);
            continue;
        }
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 256 * 1024);
        int rc = pthread_create(&th, &attr, proxy_client_thread, (void *)(intptr_t)csock);
        pthread_attr_destroy(&attr);
        if (rc != 0) {
            close(csock);
        }
    }
    return NULL;
}

static void init_http_proxy(void) {
    char lbuf[160];
    (void)psa_crypto_init();
    mbedtls_entropy_init(&g_entropy);
    mbedtls_ctr_drbg_init(&g_drbg);
    mbedtls_ssl_config_init(&g_ssl_conf);

    const char *pers = "nextport_helper_tls";
    int rc = mbedtls_ctr_drbg_seed(&g_drbg, mbedtls_entropy_func, &g_entropy,
                                   (const unsigned char *)pers, strlen(pers));
    if (rc != 0) {
        snprintf(lbuf, sizeof(lbuf), "PROXY_TLS seed_err=-0x%04x", (unsigned)(-rc));
        log_line(lbuf);
        return;
    }
    rc = mbedtls_ssl_config_defaults(&g_ssl_conf, MBEDTLS_SSL_IS_CLIENT,
                                     MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc != 0) {
        snprintf(lbuf, sizeof(lbuf), "PROXY_TLS conf_err=-0x%04x", (unsigned)(-rc));
        log_line(lbuf);
        return;
    }
    mbedtls_ssl_conf_authmode(&g_ssl_conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&g_ssl_conf, locked_rng, &g_drbg);

    int psock = socket(AF_INET, SOCK_STREAM, 0);
    if (psock < 0) return;
    int yes = 1;
    (void)setsockopt(psock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in paddr;
    memset(&paddr, 0, sizeof(paddr));
    paddr.sin_family = AF_INET;
    paddr.sin_port = htons(NP_HELPER_PROXY_PORT);
    paddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(psock, (struct sockaddr *)&paddr, sizeof(paddr)) < 0 || listen(psock, 16) < 0) {
        close(psock);
        log_line("PROXY_BIND fail");
        return;
    }

    pthread_t th;
    if (pthread_create(&th, NULL, proxy_server_thread, (void *)(intptr_t)psock) == 0) {
        pthread_detach(th);
        g_proxy_ready = 1;
        snprintf(lbuf, sizeof(lbuf), "PROXY_MBEDTLS_READY 127.0.0.1:%d", NP_HELPER_PROXY_PORT);
        log_line(lbuf);
    } else {
        close(psock);
    }
}

static int helper_read_ver(const char *tid, char *out, size_t cap) {
    /* Prefer NextPort Homebrew ZIP version stamp if present (e.g. GitHub release v1.3.4) */
    {
        char vpath[256];
        snprintf(vpath, sizeof(vpath), "/data/homebrew/%s/.np_ver", tid);
        FILE *vf = fopen(vpath, "rb");
        if (vf) {
            char vbuf[64] = {0};
            size_t vn = fread(vbuf, 1, sizeof(vbuf) - 1, vf);
            fclose(vf);
            while (vn > 0 && (vbuf[vn - 1] == '\n' || vbuf[vn - 1] == '\r' || vbuf[vn - 1] == ' ')) vbuf[--vn] = '\0';
            if (vn > 0 && vn < cap) {
                memcpy(out, vbuf, vn + 1);
                return 1;
            }
        }
    }
    const char *fmts[3] = {
        "/data/homebrew/%s/sce_sys/param.json",
        "/user/appmeta/%s/param.json",
        "/system_data/priv/appmeta/%s/param.json"
    };
    char path[256];
    char pbuf[4096];
    for (int i = 0; i < 3; i++) {
        snprintf(path, sizeof(path), fmts[i], tid);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        size_t n = fread(pbuf, 1, sizeof(pbuf) - 1, f);
        fclose(f);
        if (n == 0) continue;
        pbuf[n] = '\0';
        const char *k = strstr(pbuf, "\"contentVersion\"");
        if (!k) continue;
        const char *colon = strchr(k + 16, ':');
        if (!colon) continue;
        const char *q1 = strchr(colon + 1, '"');
        if (!q1) continue;
        q1++;
        const char *q2 = strchr(q1, '"');
        if (!q2 || q2 <= q1 || (size_t)(q2 - q1) >= cap) continue;
        size_t vlen = (size_t)(q2 - q1);
        memcpy(out, q1, vlen);
        out[vlen] = '\0';
        return 1;
    }
    return 0;
}

static void helper_parse_ver3(const char *s, int *a, int *b, int *c) {
    *a = *b = *c = 0;
    if (!s) return;
    while (*s == 'v' || *s == 'V' || *s == ' ') s++;
    char *end = NULL;
    *a = (int)strtol(s, &end, 10);
    if (end && *end == '.') {
        s = end + 1;
        *b = (int)strtol(s, &end, 10);
        if (end && *end == '.') {
            s = end + 1;
            *c = (int)strtol(s, NULL, 10);
        }
    }
}

static int helper_cmp_ver(const char *a, const char *b) {
    int a0, a1, a2, b0, b1, b2;
    helper_parse_ver3(a, &a0, &a1, &a2);
    helper_parse_ver3(b, &b0, &b1, &b2);
    if (a0 != b0) return (a0 < b0) ? -1 : 1;
    if (a1 != b1) return (a1 < b1) ? -1 : 1;
    if (a2 != b2) return (a2 < b2) ? -1 : 1;
    return 0;
}

typedef struct {
    char tid[32];
    char patch_ver[32];
    char url[512];
    char title[192];
    char icon[512];
    char base_cid[64];
    char req_ver[32];
} WatchPatchJob;

static void *watch_patch_thread(void *arg) {
    WatchPatchJob *job = (WatchPatchJob *)arg;
    /* Wait up to 45 minutes (1350 * 2s) for Base PKG / previous patch step to finish installing,
     * then wait 5s settle delay before auto-queuing the next delta patch (prevents CE-107527-2!). */
    int settled = 0;
    for (int tries = 0; tries < 1350; tries++) {
        sleep(2);
        /* 1. If we know the base Content ID, wait while PS5 BGFT is still downloading/copying it */
        if (job->base_cid[0] && g_fn_install_status) {
            NpInstallStatus st;
            memset(&st, 0, sizeof(st));
            if (g_fn_install_status(job->base_cid, &st) == 0 && st.total > 0 && st.downloaded < st.total) {
                settled = 0;
                continue;
            }
        }
        char cur_ver[32] = {0};
        if (!helper_read_ver(job->tid, cur_ver, sizeof(cur_ver))) {
            settled = 0;
            continue;
        }
        if (job->patch_ver[0] && helper_cmp_ver(cur_ver, job->patch_ver) >= 0) {
            break; /* Already updated */
        }
        /* Sequential Patch Chain: if req_ver is set (e.g. "1.03" for a 1.03->1.04 delta),
         * wait until PS5's installed param.json actually reaches req_ver! */
        if (job->req_ver[0] && helper_cmp_ver(cur_ver, job->req_ver) != 0) {
            settled = 0;
            continue;
        }
        /* 2. Give PS5 installer 5 seconds after param.json reaches expected version */
        if (!settled) {
            settled = 1;
            sleep(5);
        }
        if (!g_fn_install_by_pkg) break;

        pthread_mutex_lock(&g_bgft_lock);
        memset(&g_playgo_info, 0, sizeof(g_playgo_info));
        NpAppInstallPkgInfo pkg_info;
        memset(&pkg_info, 0, sizeof(pkg_info));
        NpBgftMetaInfo meta;
        memset(&meta, 0, sizeof(meta));
        meta.uri                = job->url;
        meta.ex_uri             = "";
        meta.playgo_scenario_id = "";
        meta.content_id         = "";
        meta.content_name       = job->title[0] ? job->title : "NextPort Update";
        meta.icon_url           = job->icon;
        meta.slot               = 0;
        meta.flag               = 0;
        int rc = g_fn_install_by_pkg(&meta, &pkg_info, &g_playgo_info);
        pthread_mutex_unlock(&g_bgft_lock);

        char lbuf[256];
        snprintf(lbuf, sizeof(lbuf), "WATCH_PATCH tid=%s rc=0x%08x title=%.120s",
                 job->tid, (unsigned)rc, meta.content_name);
        log_line(lbuf);
        if (rc == 0 || (unsigned)rc == 0x80b21605u) {
            break; /* Patch accepted by BGFT (or already patched) */
        }
        if ((unsigned)rc == 0x80b21401u) {
            /* Base PKG still finalizing inside PS5 installer; wait 4s before next attempt */
            sleep(4);
        }
    }
    free(job);
    return NULL;
}

static int is_safe_data_name(const char *name) {
    if (!name || !name[0] || strlen(name) > 48) return 0;
    for (const char *p = name; *p; p++) {
        if (!(isalnum((unsigned char)*p) || *p == '_' || *p == '-')) return 0;
    }
    return 1;
}

static void rm_rf_safe(const char *path, int depth) {
    if (!path || depth > 20) return;
    if (strncmp(path, "/data/", 6) != 0 || strlen(path) <= 7 || strstr(path, "..") != NULL) return;
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                char sub[1024];
                int n = snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
                if (n > 0 && (size_t)n < sizeof(sub)) rm_rf_safe(sub, depth + 1);
            }
            closedir(d);
        }
        (void)rmdir(path);
    } else {
        (void)unlink(path);
    }
}

static void clean_game_cache_dir(const char *data_dir) {
    if (!is_safe_data_name(data_dir)) return;
    char p[512];
    snprintf(p, sizeof(p), "/data/%s/cache", data_dir);     rm_rf_safe(p, 0);
    snprintf(p, sizeof(p), "/data/%s/logs", data_dir);      rm_rf_safe(p, 0);
    snprintf(p, sizeof(p), "/data/%s/dxvk.conf", data_dir); (void)unlink(p);
}

static void clean_game_data_keep_saves(const char *data_dir) {
    if (!is_safe_data_name(data_dir)) return;
    clean_game_cache_dir(data_dir);
    char p[512];
    snprintf(p, sizeof(p), "/data/%s/profiles", data_dir); rm_rf_safe(p, 0);
    const char *pfx_items[] = {
        "system.reg", "user.reg", "userdef.reg", "dosdevices",
        "drive_c/windows", "drive_c/Program Files", "drive_c/Program Files (x86)"
    };
    for (size_t i = 0; i < sizeof(pfx_items) / sizeof(pfx_items[0]); i++) {
        snprintf(p, sizeof(p), "/data/%s/prefixes/%s/%s", data_dir, data_dir, pfx_items[i]);
        rm_rf_safe(p, 0);
    }
}

typedef struct {
    int  mode; /* 0=cache only, 1=keep saves, 2=full /data/<dd> */
    char data_dir[64];
} CleanupJob;

static void *cleanup_bg_thread(void *arg) {
    CleanupJob *j = (CleanupJob *)arg;
    if (is_safe_data_name(j->data_dir)) {
        if (j->mode == 0) {
            clean_game_cache_dir(j->data_dir);
        } else if (j->mode == 1) {
            clean_game_data_keep_saves(j->data_dir);
        } else if (j->mode == 2) {
            char full[256];
            snprintf(full, sizeof(full), "/data/%s", j->data_dir);
            rm_rf_safe(full, 0);
        }
        char lbuf[160];
        snprintf(lbuf, sizeof(lbuf), "CLEANUP_DONE mode=%d dir=%s", j->mode, j->data_dir);
        log_line(lbuf);
    }
    free(j);
    return NULL;
}

static void *bg_rm_rf_thread(void *arg) {
    char *path = (char *)arg;
    if (path) {
        rm_rf_safe(path, 0);
        free(path);
    }
    return NULL;
}

static void spawn_rm_rf_bg(const char *path) {
    char *dup = strdup(path);
    if (!dup) { rm_rf_safe(path, 0); return; }
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    if (pthread_create(&th, &attr, bg_rm_rf_thread, dup) != 0) {
        rm_rf_safe(dup, 0);
        free(dup);
    }
    pthread_attr_destroy(&attr);
}

static void spawn_cleanup_bg(int mode, const char *data_dir) {
    if (!is_safe_data_name(data_dir)) return;
    CleanupJob *j = (CleanupJob *)calloc(1, sizeof(CleanupJob));
    if (!j) return;
    j->mode = mode;
    strncpy(j->data_dir, data_dir, sizeof(j->data_dir) - 1);
    pthread_t th;
    if (pthread_create(&th, NULL, cleanup_bg_thread, j) == 0) {
        pthread_detach(th);
    } else {
        free(j);
    }
}

static int read_latest_game_log(const char *data_dir, char *out, size_t cap) {
    if (!is_safe_data_name(data_dir) || !out || cap < 64) return 0;
    char ldir[256];
    snprintf(ldir, sizeof(ldir), "/data/%s/logs", data_dir);
    DIR *d = opendir(ldir);
    if (!d) return 0;

    char best_game_path[512] = {0};
    time_t best_game_mt = 0;
    char fallback_path[512] = {0};
    time_t fallback_mt = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        size_t nlen = strlen(e->d_name);
        if (nlen < 5 || strcasecmp(e->d_name + nlen - 4, ".log") != 0) continue;
        char full[512];
        int n = snprintf(full, sizeof(full), "%s/%s", ldir, e->d_name);
        if (n <= 0 || (size_t)n >= sizeof(full)) continue;
        struct stat st;
        if (stat(full, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
            int is_launcher = 0;
            FILE *hf = fopen(full, "rb");
            if (hf) {
                char hdr[160];
                size_t hr = fread(hdr, 1, sizeof(hdr) - 1, hf);
                fclose(hf);
                hdr[hr] = '\0';
                if (strstr(hdr, "profile=launcher") != NULL) is_launcher = 1;
            }
            if (!is_launcher) {
                if (!best_game_path[0] || st.st_mtime >= best_game_mt) {
                    best_game_mt = st.st_mtime;
                    strncpy(best_game_path, full, sizeof(best_game_path) - 1);
                }
            } else {
                if (!fallback_path[0] || st.st_mtime >= fallback_mt) {
                    fallback_mt = st.st_mtime;
                    strncpy(fallback_path, full, sizeof(fallback_path) - 1);
                }
            }
        }
    }
    closedir(d);
    const char *best_path = best_game_path[0] ? best_game_path : fallback_path;
    if (!best_path[0]) return 0;

    FILE *f = fopen(best_path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0) { fclose(f); return 0; }
    size_t max_out = cap - 1;
    size_t total_written = 0;
    if ((size_t)sz <= max_out) {
        fseek(f, 0, SEEK_SET);
        total_written = fread(out, 1, (size_t)sz, f);
    } else {
        /* Include first 700 bytes (boot header/env) + last ~2800 bytes (crash/exit tail) */
        size_t head_n = 700;
        const char *sep = "\n--- [LOG TAIL] ---\n";
        size_t sep_n = strlen(sep);
        size_t tail_n = (max_out > head_n + sep_n + 256) ? (max_out - head_n - sep_n) : (max_out / 2);
        fseek(f, 0, SEEK_SET);
        size_t h = fread(out, 1, head_n, f);
        memcpy(out + h, sep, sep_n);
        fseek(f, sz - (long)tail_n, SEEK_SET);
        size_t t = fread(out + h + sep_n, 1, tail_n, f);
        total_written = h + sep_n + t;
    }
    fclose(f);
    out[total_written] = '\0';
    return (int)total_written;
}

static void mkdirs_path(const char *path) {
    char tmp[512];
    strncpy(tmp, path, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
    mkdir(tmp, 0777);
    chmod(tmp, 0777);
}

static uint16_t rd_le16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool is_ps5_exec_name(const char *path) {
    if (!path) return false;
    size_t n = strlen(path);
    if (n >= 9 && strcasecmp(path + n - 9, "eboot.bin") == 0) return true;
    if (n >= 4 && strcasecmp(path + n - 4, ".elf") == 0) return true;
    if (n >= 4 && strcasecmp(path + n - 4, ".prx") == 0) return true;
    if (n >= 5 && strcasecmp(path + n - 5, ".sprx") == 0) return true;
    return false;
}

typedef struct {
    uint32_t lfh_off;
    uint32_t comp_sz;
    uint16_t method;
    uint8_t  ok;
    char     outp[512];
} ZipJob;

typedef struct {
    int            zfd;
    off_t          fsz;
    ZipJob        *jobs;
    int            count;
    volatile int   next_idx;
} ZipPool;

static void *zip_extract_worker(void *arg) {
    ZipPool *pool = (ZipPool *)arg;
    for (;;) {
        int idx = __sync_fetch_and_add(&pool->next_idx, 1);
        if (idx >= pool->count) break;
        ZipJob *j = &pool->jobs[idx];
        if ((off_t)j->lfh_off + 30 > pool->fsz) continue;
        uint8_t lfh[30];
        if (pread(pool->zfd, lfh, 30, (off_t)j->lfh_off) != 30 || rd_le32(lfh) != 0x04034b50u) continue;
        uint16_t l_nlen = rd_le16(lfh + 26);
        uint16_t l_elen = rd_le16(lfh + 28);
        off_t data_off = (off_t)j->lfh_off + 30 + l_nlen + l_elen;
        if (data_off + (off_t)j->comp_sz > pool->fsz) continue;

        if (j->method == 0) {
            FILE *fo = fopen(j->outp, "wb");
            if (fo) {
                uint8_t chunk[65536];
                uint32_t rem = j->comp_sz;
                off_t cur = data_off;
                bool ok = true;
                while (rem > 0) {
                    size_t take = rem > sizeof(chunk) ? sizeof(chunk) : rem;
                    if (pread(pool->zfd, chunk, take, cur) != (ssize_t)take || fwrite(chunk, 1, take, fo) != take) {
                        ok = false;
                        break;
                    }
                    cur += (off_t)take;
                    rem -= (uint32_t)take;
                }
                fclose(fo);
                if (ok) {
                    if (is_ps5_exec_name(j->outp)) chmod(j->outp, 0755);
                    j->ok = 1;
                }
            }
        } else if (j->method == 8) {
            uint8_t *cbuf = (uint8_t *)malloc(j->comp_sz > 0 ? j->comp_sz : 1);
            if (!cbuf) continue;
            if (j->comp_sz > 0 && pread(pool->zfd, cbuf, j->comp_sz, data_off) != (ssize_t)j->comp_sz) {
                free(cbuf);
                continue;
            }
            int dlen = 0;
            uint8_t *dec_data = (uint8_t *)stbi_zlib_decode_noheader_malloc((const char *)cbuf, (int)j->comp_sz, &dlen);
            free(cbuf);
            if (!dec_data || dlen < 0) { free(dec_data); continue; }
            FILE *fo = fopen(j->outp, "wb");
            if (fo) {
                if (dlen > 0) fwrite(dec_data, 1, (size_t)dlen, fo);
                fclose(fo);
                if (is_ps5_exec_name(j->outp)) chmod(j->outp, 0755);
                j->ok = 1;
            }
            free(dec_data);
        }
    }
    return NULL;
}

static int extract_mod_zip(const char *zip_path, const char *install_dir, const char *manifest_path) {
    int zfd = open(zip_path, O_RDONLY);
    if (zfd < 0) return -1;
    struct stat zst;
    if (fstat(zfd, &zst) != 0) { close(zfd); return -1; }
    off_t fsz = zst.st_size;
    if (fsz < 22 || fsz > (off_t)2147483647LL) { close(zfd); return -2; }

    /* Read only the tail (<= 66 KB) to locate End of Central Directory (0x06054b50) */
    size_t tail_len = (fsz > 65560) ? 65560 : (size_t)fsz;
    uint8_t *tail = (uint8_t *)malloc(tail_len);
    if (!tail) { close(zfd); return -3; }
    if (pread(zfd, tail, tail_len, fsz - (off_t)tail_len) != (ssize_t)tail_len) { free(tail); close(zfd); return -4; }

    long eocd_rel = -1;
    for (long i = (long)tail_len - 22; i >= 0; i--) {
        if (rd_le32(tail + i) == 0x06054b50u) { eocd_rel = i; break; }
    }
    if (eocd_rel < 0) { free(tail); close(zfd); return -5; }

    uint16_t entries = rd_le16(tail + eocd_rel + 10);
    uint32_t cd_sz   = rd_le32(tail + eocd_rel + 12);
    uint32_t cd_off  = rd_le32(tail + eocd_rel + 16);
    free(tail);
    if (cd_off >= (uint32_t)fsz || cd_sz == 0 || (off_t)cd_off + (off_t)cd_sz > fsz) {
        close(zfd);
        return -6;
    }

    uint8_t *cd = (uint8_t *)malloc(cd_sz);
    if (!cd) { close(zfd); return -3; }
    if (pread(zfd, cd, cd_sz, (off_t)cd_off) != (ssize_t)cd_sz) { free(cd); close(zfd); return -4; }

    mkdirs_path(install_dir);
    {
        char mdir[320];
        strncpy(mdir, manifest_path, sizeof(mdir) - 1);
        mdir[sizeof(mdir) - 1] = '\0';
        char *sl = strrchr(mdir, '/');
        if (sl) { *sl = '\0'; mkdirs_path(mdir); }
    }

    ZipJob *jobs = (ZipJob *)calloc(entries > 0 ? entries : 1, sizeof(ZipJob));
    if (!jobs) { free(cd); close(zfd); return -3; }

    char last_pdir[512] = {0};
    int job_cnt = 0;
    uint32_t pos = 0;
    for (uint16_t e = 0; e < entries && pos + 46 <= cd_sz; e++) {
        if (rd_le32(cd + pos) != 0x02014b50u) break;
        uint16_t method   = rd_le16(cd + pos + 10);
        uint32_t comp_sz  = rd_le32(cd + pos + 20);
        uint16_t name_len = rd_le16(cd + pos + 28);
        uint16_t extra_len= rd_le16(cd + pos + 30);
        uint16_t comm_len = rd_le16(cd + pos + 32);
        uint32_t lfh_off  = rd_le32(cd + pos + 42);
        if (pos + 46 + name_len > cd_sz) break;

        char rel[256];
        size_t cp = name_len < sizeof(rel) - 1 ? name_len : sizeof(rel) - 1;
        memcpy(rel, cd + pos + 46, cp);
        rel[cp] = '\0';
        pos += 46 + name_len + extra_len + comm_len;

        if (!rel[0] || rel[0] == '/' || strstr(rel, "..") != NULL) continue;
        if (rel[cp - 1] == '/') {
            char dp[512];
            snprintf(dp, sizeof(dp), "%s/%s", install_dir, rel);
            mkdirs_path(dp);
            continue;
        }
        if (method != 0 && method != 8) continue;

        ZipJob *j = &jobs[job_cnt];
        j->lfh_off = lfh_off;
        j->comp_sz = comp_sz;
        j->method  = method;
        j->ok      = 0;
        snprintf(j->outp, sizeof(j->outp), "%s/%s", install_dir, rel);

        char pdir[512];
        strncpy(pdir, j->outp, sizeof(pdir) - 1);
        pdir[sizeof(pdir) - 1] = '\0';
        char *sl = strrchr(pdir, '/');
        if (sl) {
            *sl = '\0';
            if (strcmp(pdir, last_pdir) != 0) {
                mkdirs_path(pdir);
                strncpy(last_pdir, pdir, sizeof(last_pdir) - 1);
                last_pdir[sizeof(last_pdir) - 1] = '\0';
            }
        }
        job_cnt++;
    }
    free(cd);

    /* Extract in parallel across 4 threads using lock-free pread()! */
    ZipPool pool = { zfd, fsz, jobs, job_cnt, 0 };
    int nworkers = (job_cnt >= 8) ? 4 : 1;
    pthread_t th[4];
    int created = 0;
    for (int w = 0; w < nworkers - 1; w++) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 256 * 1024);
        if (pthread_create(&th[created], &attr, zip_extract_worker, &pool) == 0) created++;
        pthread_attr_destroy(&attr);
    }
    zip_extract_worker(&pool);
    for (int w = 0; w < created; w++) pthread_join(th[w], NULL);

    int extracted = 0;
    FILE *fm = fopen(manifest_path, "wb");
    if (fm) {
        for (int i = 0; i < job_cnt; i++) {
            if (jobs[i].ok) {
                fprintf(fm, "%s\n", jobs[i].outp);
                extracted++;
            }
        }
        fclose(fm);
    }
    free(jobs);
    close(zfd);
    unlink(zip_path);
    return extracted;
}

static pthread_mutex_t g_npak_mu = PTHREAD_MUTEX_INITIALIZER;
static int             g_npak_state = 0;      /* 0=idle, 1=busy, 2=done, 3=err */
static int             g_npak_is_stream = 0;
static uint64_t        g_npak_bytes = 0;      /* unpacked bytes written */
static uint64_t        g_npak_comp_bytes = 0; /* compressed bytes downloaded */
static uint64_t        g_npak_comp_total = 0; /* total compressed size */
static uint32_t        g_npak_kbps = 0;
static int             g_npak_files = 0;
static int             g_npak_rc    = 0;

typedef struct {
    int  is_stream;
    char zpath[512]; /* file path OR http://127.0.0.1:12841/p/... */
    char idir[320];
    char mp[320];
} NpakTask;

static void npak_progress_add(uint64_t bytes, int files_delta) {
    pthread_mutex_lock(&g_npak_mu);
    g_npak_bytes += bytes;
    g_npak_files += files_delta;
    pthread_mutex_unlock(&g_npak_mu);
}

static void npak_stream_prog(uint64_t comp_read, uint64_t comp_total, uint32_t kbps) {
    pthread_mutex_lock(&g_npak_mu);
    g_npak_comp_bytes = comp_read;
    g_npak_comp_total = comp_total;
    g_npak_kbps = kbps;
    pthread_mutex_unlock(&g_npak_mu);
}

/* Streaming multi-GB NextPort Chunk Archive (.npak) extractor:
 * Format: "NPAK" (4B), then repeated entries:
 *   u16 rel_len (0 = EOF), char rel[rel_len], u64 total_size,
 *   then chunks: u32 comp_len (0 = end of file), u32 raw_len, u8 data[comp_len]
 *   (if comp_len == raw_len and raw_len > 0: stored uncompressed; else raw deflate).
 * Uses ONLY 8 MB RAM total regardless of file size (handles 8.06 GB Zelda shader cache & 45 GB faces!). */
static int extract_mod_npak(const char *npak_path, const char *install_dir, const char *manifest_path) {
    FILE *fp = fopen(npak_path, "rb");
    if (!fp) return -1;
    uint8_t magic[4];
    if (fread(magic, 1, 4, fp) != 4 || memcmp(magic, "NPAK", 4) != 0) {
        fclose(fp);
        return -2;
    }
    const size_t MAX_CHUNK = 4u * 1024u * 1024u;
    uint8_t *cbuf = (uint8_t *)malloc(MAX_CHUNK + 65536u);
    uint8_t *rbuf = (uint8_t *)malloc(MAX_CHUNK);
    if (!cbuf || !rbuf) {
        free(cbuf); free(rbuf); fclose(fp);
        return -3;
    }

    mkdirs_path(install_dir);
    {
        char mdir[320];
        strncpy(mdir, manifest_path, sizeof(mdir) - 1);
        mdir[sizeof(mdir) - 1] = '\0';
        char *sl = strrchr(mdir, '/');
        if (sl) { *sl = '\0'; mkdirs_path(mdir); }
    }
    FILE *fm = fopen(manifest_path, "wb");
    if (!fm) {
        free(cbuf); free(rbuf); fclose(fp);
        return -4;
    }

    int extracted = 0;
    for (;;) {
        uint8_t hdr2[2];
        if (fread(hdr2, 1, 2, fp) != 2) break;
        uint16_t rlen = rd_le16(hdr2);
        if (rlen == 0) break; /* clean EOF marker */
        if (rlen >= 250) { extracted = -5; break; }
        char rel[256];
        if (fread(rel, 1, rlen, fp) != rlen) { extracted = -6; break; }
        rel[rlen] = '\0';
        uint8_t sz8[8];
        if (fread(sz8, 1, 8, fp) != 8) { extracted = -7; break; }

        bool safe = (rel[0] != '\0' && rel[0] != '/' && strstr(rel, "..") == NULL);
        char outp[512];
        FILE *fo = NULL;
        if (safe) {
            snprintf(outp, sizeof(outp), "%s/%s", install_dir, rel);
            char pdir[512];
            strncpy(pdir, outp, sizeof(pdir) - 1);
            pdir[sizeof(pdir) - 1] = '\0';
            char *sl = strrchr(pdir, '/');
            if (sl) { *sl = '\0'; mkdirs_path(pdir); }
            fo = fopen(outp, "wb");
        }

        bool file_ok = (fo != NULL);
        uint64_t fo_written = 0;
        uint64_t fo_evict = 0;
        for (;;) {
            uint8_t ch8[8];
            if (fread(ch8, 1, 8, fp) != 8) { file_ok = false; break; }
            uint32_t clen = rd_le32(ch8);
            uint32_t rawl = rd_le32(ch8 + 4);
            if (clen == 0 && rawl == 0) break; /* end of file chunks */
            if (clen > MAX_CHUNK + 65536u || rawl > MAX_CHUNK) { file_ok = false; break; }
            if (fread(cbuf, 1, clen, fp) != clen) { file_ok = false; break; }
            if (!fo) continue;
            if (clen == rawl) {
                if (fwrite(cbuf, 1, rawl, fo) != rawl) { file_ok = false; break; }
            } else {
                int dlen = stbi_zlib_decode_noheader_buffer((char *)rbuf, (int)MAX_CHUNK,
                                                            (const char *)cbuf, (int)clen);
                if (dlen < 0 || (uint32_t)dlen != rawl) { file_ok = false; break; }
                if (fwrite(rbuf, 1, rawl, fo) != rawl) { file_ok = false; break; }
            }
            fo_written += (uint64_t)rawl;
            npak_progress_add((uint64_t)rawl, 0);
            if (fo_written - fo_evict >= (64ULL * 1024ULL * 1024ULL)) {
                fflush(fo);
                (void)fsync(fileno(fo));
                fo_evict = fo_written;
            }
        }
        if (fo) {
            fclose(fo);
            if (file_ok) {
                fprintf(fm, "%s\n", outp);
                extracted++;
                npak_progress_add(0, 1);
            } else {
                unlink(outp);
                extracted = -8;
                break;
            }
        }
    }

    fclose(fm);
    free(cbuf);
    free(rbuf);
    fclose(fp);
    unlink(npak_path);
    return extracted;
}

typedef struct {
    int      fd;
    uint8_t *buf;
    size_t   cap, pos, len;
    uint64_t total_read;
    uint64_t total_expected;
    long long t_last_ms;
    uint64_t b_last;
    uint32_t kbps;
} NpakSockReader;

static long long helper_ms_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000LL);
}

static volatile int g_npak_cancel = 0;
static volatile int g_npak_pause = 0;

static int sr_read_exact(NpakSockReader *sr, void *dst, size_t want) {
    uint8_t *out = (uint8_t *)dst;
    size_t got = 0;
    while (got < want) {
        while (g_npak_pause && !g_npak_cancel) usleep(100000);
        if (g_npak_cancel) return 0;
        if (sr->pos < sr->len) {
            size_t avail = sr->len - sr->pos;
            size_t take = (want - got < avail) ? (want - got) : avail;
            memcpy(out + got, sr->buf + sr->pos, take);
            sr->pos += take;
            got += take;
            continue;
        }
        ssize_t n;
        if (want - got >= 65536) {
            /* Zero-copy direct recv into destination buffer (skips 30 GB of redundant memcpy!) */
            n = recv(sr->fd, out + got, want - got, 0);
            if (n <= 0) return 0;
            got += (size_t)n;
        } else {
            n = recv(sr->fd, sr->buf, sr->cap, 0);
            if (n <= 0) return 0;
            sr->pos = 0;
            sr->len = (size_t)n;
        }
        sr->total_read += (uint64_t)n;
        long long now = helper_ms_now();
        if (now - sr->t_last_ms >= 500) {
            long long dt = now - sr->t_last_ms;
            uint64_t db = sr->total_read - sr->b_last;
            uint32_t inst = (uint32_t)((db * 1000ULL) / ((uint64_t)dt * 1024ULL));
            sr->kbps = sr->kbps ? (uint32_t)((sr->kbps * 3u + inst) / 4u) : inst;
            sr->t_last_ms = now;
            sr->b_last = sr->total_read;
            npak_stream_prog(sr->total_read, sr->total_expected, sr->kbps);
        }
    }
    return 1;
}

/* 4-Thread Parallel Small-File Writer Pool for streaming .npak extraction:
 * Eliminates the tiny-file bottleneck (e.g. 20,000+ SiderAddons .ftex/.fpk files) by
 * offloading decompression + open() + write() + close() to 4 worker threads while the
 * main thread keeps draining the 127.0.0.1 parallel proxy socket at full speed. */
#define NPAK_SMALL_MAX   (512u * 1024u)
#define NPAK_SMALL_QSIZE 64
#define NPAK_SMALL_TH    4

typedef struct {
    char     outp[512];
    uint8_t *data;
    uint32_t clen;
    uint32_t rawl;
} NpakSmallJob;

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t  not_empty;
    pthread_cond_t  not_full;
    NpakSmallJob    q[NPAK_SMALL_QSIZE];
    int             head;
    int             tail;
    int             count;
    int             done;
    volatile int    err;
} NpakSmallPool;

static void *npak_small_worker(void *arg) {
    NpakSmallPool *p = (NpakSmallPool *)arg;
    uint8_t *wrbuf = (uint8_t *)malloc(NPAK_SMALL_MAX);
    if (!wrbuf) {
        __sync_fetch_and_or(&p->err, 1);
        return NULL;
    }
    for (;;) {
        pthread_mutex_lock(&p->mu);
        while (p->count == 0 && !p->done) {
            pthread_cond_wait(&p->not_empty, &p->mu);
        }
        if (p->count == 0 && p->done) {
            pthread_mutex_unlock(&p->mu);
            break;
        }
        NpakSmallJob j = p->q[p->head];
        p->head = (p->head + 1) % NPAK_SMALL_QSIZE;
        p->count--;
        pthread_cond_signal(&p->not_full);
        pthread_mutex_unlock(&p->mu);

        bool ok = true;
        if (!p->err) {
            int fd = open(j.outp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (fd < 0 && errno == EACCES) {
                chmod(j.outp, 0666);
                unlink(j.outp);
                fd = open(j.outp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            }
            if (fd < 0) {
                if (j.rawl == 0) {
                    /* Empty 0-byte swap/placeholder file cannot be created (e.g. PS5 dir ACL): skip non-fatally */
                    ok = true;
                } else {
                    ok = false;
                }
            } else {
                if (j.rawl > 0) {
                    const uint8_t *src = j.data;
                    if (j.clen != j.rawl) {
                        int dlen = stbi_zlib_decode_noheader_buffer((char *)wrbuf, (int)NPAK_SMALL_MAX,
                                                                    (const char *)j.data, (int)j.clen);
                        if (dlen < 0 || (uint32_t)dlen != j.rawl) ok = false;
                        else src = wrbuf;
                    }
                    if (ok) {
                        size_t pos = 0;
                        while (pos < j.rawl) {
                            ssize_t wn = write(fd, src + pos, j.rawl - pos);
                            if (wn <= 0) { ok = false; break; }
                            pos += (size_t)wn;
                        }
                    }
                }
                close(fd);
                if (!ok) unlink(j.outp);
            }
            if (ok) npak_progress_add((uint64_t)j.rawl, 1);
            else {
                char lbuf[256];
                snprintf(lbuf, sizeof(lbuf), "NPAK_SMALL_ERR file=%s clen=%u rawl=%u errno=%d",
                         j.outp, (unsigned)j.clen, (unsigned)j.rawl, errno);
                log_line(lbuf);
                __sync_fetch_and_or(&p->err, 1);
            }
        }
        free(j.data);
    }
    free(wrbuf);
    return NULL;
}

static void npak_small_push(NpakSmallPool *p, const char *outp, uint8_t *data, uint32_t clen, uint32_t rawl) {
    pthread_mutex_lock(&p->mu);
    while (p->count >= NPAK_SMALL_QSIZE) {
        pthread_cond_wait(&p->not_full, &p->mu);
    }
    NpakSmallJob *dst = &p->q[p->tail];
    strncpy(dst->outp, outp, sizeof(dst->outp) - 1);
    dst->outp[sizeof(dst->outp) - 1] = '\0';
    dst->data = data;
    dst->clen = clen;
    dst->rawl = rawl;
    p->tail = (p->tail + 1) % NPAK_SMALL_QSIZE;
    p->count++;
    pthread_cond_signal(&p->not_empty);
    pthread_mutex_unlock(&p->mu);
}

/* 3-Slot Async Large-Chunk Pipeline for streaming .npak extraction:
 * Overlaps network recv() with CPU stbi_zlib_decode() + PS5 NVMe SSD write() for large files (.cpk). */
#define NPAK_BIG_SLOTS 3
#define NPAK_BIG_MAX   (4u * 1024u * 1024u)

typedef struct {
    uint8_t *cbuf;
    int      fd;
    uint32_t clen;
    uint32_t rawl;
    int      state; /* 0=FREE, 1=READY */
} NpakBigSlot;

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t  cv_free;
    pthread_cond_t  cv_ready;
    pthread_cond_t  cv_empty;
    NpakBigSlot     slots[NPAK_BIG_SLOTS];
    int             head;
    int             tail;
    int             pending;
    int             done;
    volatile int    err;
} NpakBigPipe;

static void *npak_big_worker(void *arg) {
    NpakBigPipe *bp = (NpakBigPipe *)arg;
    uint8_t *wrbuf = (uint8_t *)malloc(NPAK_BIG_MAX);
    if (!wrbuf) {
        __sync_fetch_and_or(&bp->err, 1);
        return NULL;
    }
    for (;;) {
        pthread_mutex_lock(&bp->mu);
        while (!bp->done && bp->slots[bp->head].state != 1) {
            pthread_cond_wait(&bp->cv_ready, &bp->mu);
        }
        if (bp->done && bp->slots[bp->head].state != 1) {
            pthread_mutex_unlock(&bp->mu);
            break;
        }
        int idx = bp->head;
        NpakBigSlot s = bp->slots[idx];
        pthread_mutex_unlock(&bp->mu);

        bool ok = true;
        if (!bp->err && s.fd >= 0) {
            const uint8_t *wsrc = s.cbuf;
            if (s.clen != s.rawl) {
                int dlen = stbi_zlib_decode_noheader_buffer((char *)wrbuf, (int)NPAK_BIG_MAX,
                                                            (const char *)s.cbuf, (int)s.clen);
                if (dlen < 0 || (uint32_t)dlen != s.rawl) ok = false;
                else wsrc = wrbuf;
            }
            size_t pos = 0;
            while (ok && pos < s.rawl) {
                ssize_t wn = write(s.fd, wsrc + pos, s.rawl - pos);
                if (wn <= 0) { ok = false; break; }
                pos += (size_t)wn;
            }
            if (ok) npak_progress_add((uint64_t)s.rawl, 0);
            else {
                char lbuf[160];
                snprintf(lbuf, sizeof(lbuf), "NPAK_BIG_ERR clen=%u rawl=%u errno=%d",
                         (unsigned)s.clen, (unsigned)s.rawl, errno);
                log_line(lbuf);
                __sync_fetch_and_or(&bp->err, 1);
            }
        }

        pthread_mutex_lock(&bp->mu);
        bp->slots[idx].state = 0;
        bp->head = (bp->head + 1) % NPAK_BIG_SLOTS;
        bp->pending--;
        pthread_cond_signal(&bp->cv_free);
        if (bp->pending == 0) pthread_cond_signal(&bp->cv_empty);
        pthread_mutex_unlock(&bp->mu);
    }
    free(wrbuf);
    return NULL;
}

static void npak_big_drain(NpakBigPipe *bp) {
    pthread_mutex_lock(&bp->mu);
    while (bp->pending > 0) {
        pthread_cond_wait(&bp->cv_empty, &bp->mu);
    }
    pthread_mutex_unlock(&bp->mu);
}

/* 1-Pass 12x Parallel Stream-Extract: downloads directly from 127.0.0.1:12841 and unpacks
 * straight into install_dir with ZERO temporary .npak file on disk! */
static int extract_mod_npak_stream(const char *local_url, const char *install_dir, const char *manifest_path) {
    if (!local_url || strncmp(local_url, "http://127.0.0.1:", 17) != 0) return -20;
    int port = atoi(local_url + 17);
    const char *path = strchr(local_url + 17, '/');
    if (port <= 0 || !path) return -21;

    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -22;
    int rcvbuf = 4 * 1024 * 1024;
    (void)setsockopt(s, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    int nd = 1;
    (void)setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &nd, sizeof(nd));
    struct timeval tv = { 60, 0 };
    (void)setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) { close(s); return -23; }

    char req[512];
    int rlen = snprintf(req, sizeof(req),
                        "GET %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n",
                        path, port);
    if (rlen <= 0 || send(s, req, (size_t)rlen, 0) != rlen) { close(s); return -24; }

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
    if (!hend) { close(s); return -25; }
    const char *sp = strchr(hbuf, ' ');
    int status = sp ? atoi(sp + 1) : 0;
    if (status < 200 || status >= 300) { close(s); return -26; }

    uint64_t comp_total = 0;
    const char *cl = hbuf;
    while (cl < hend) {
        if (strncasecmp(cl, "Content-Length:", 15) == 0) {
            comp_total = strtoull(cl + 15, NULL, 10);
            break;
        }
        const char *nl = strchr(cl, '\n');
        if (!nl || nl >= hend) break;
        cl = nl + 1;
    }

    const size_t MAX_CHUNK = 4u * 1024u * 1024u;
    uint8_t *sbuf = (uint8_t *)malloc(262144);
    uint8_t *cbuf = (uint8_t *)malloc(MAX_CHUNK + 65536u);
    uint8_t *rbuf = (uint8_t *)malloc(MAX_CHUNK);
    if (!sbuf || !cbuf || !rbuf) {
        free(sbuf); free(cbuf); free(rbuf); close(s);
        return -3;
    }

    NpakSockReader sr;
    memset(&sr, 0, sizeof(sr));
    sr.fd = s;
    sr.buf = sbuf;
    sr.cap = 262144;
    sr.total_expected = comp_total;
    sr.t_last_ms = helper_ms_now();
    size_t body_off = (size_t)((hend + 4) - hbuf);
    if (hgot > body_off) {
        size_t extra = hgot - body_off;
        memcpy(sr.buf, hbuf + body_off, extra);
        sr.len = extra;
        sr.total_read = extra;
    }
    npak_stream_prog(sr.total_read, comp_total, 0);

    uint8_t magic[4];
    if (!sr_read_exact(&sr, magic, 4) || memcmp(magic, "NPAK", 4) != 0) {
        free(sbuf); free(cbuf); free(rbuf); close(s);
        return -2;
    }

    mkdirs_path(install_dir);
    {
        char mdir[320];
        strncpy(mdir, manifest_path, sizeof(mdir) - 1);
        mdir[sizeof(mdir) - 1] = '\0';
        char *sl = strrchr(mdir, '/');
        if (sl) { *sl = '\0'; mkdirs_path(mdir); }
    }
    FILE *fm = fopen(manifest_path, "wb");
    if (!fm) {
        free(sbuf); free(cbuf); free(rbuf); close(s);
        return -4;
    }

    NpakSmallPool spool;
    memset(&spool, 0, sizeof(spool));
    pthread_mutex_init(&spool.mu, NULL);
    pthread_cond_init(&spool.not_empty, NULL);
    pthread_cond_init(&spool.not_full, NULL);
    pthread_t sth[NPAK_SMALL_TH];
    int created_w = 0;
    for (int w = 0; w < NPAK_SMALL_TH; w++) {
        pthread_attr_t wattr;
        pthread_attr_init(&wattr);
        pthread_attr_setstacksize(&wattr, 256 * 1024);
        if (pthread_create(&sth[created_w], &wattr, npak_small_worker, &spool) == 0) created_w++;
        pthread_attr_destroy(&wattr);
    }

    NpakBigPipe bpipe;
    memset(&bpipe, 0, sizeof(bpipe));
    pthread_mutex_init(&bpipe.mu, NULL);
    pthread_cond_init(&bpipe.cv_free, NULL);
    pthread_cond_init(&bpipe.cv_ready, NULL);
    pthread_cond_init(&bpipe.cv_empty, NULL);
    bool bpipe_ok = true;
    for (int b = 0; b < NPAK_BIG_SLOTS; b++) {
        bpipe.slots[b].cbuf = (uint8_t *)malloc(NPAK_BIG_MAX + 65536u);
        if (!bpipe.slots[b].cbuf) bpipe_ok = false;
    }
    pthread_t bth;
    bool bpipe_started = false;
    if (bpipe_ok) {
        pthread_attr_t battr;
        pthread_attr_init(&battr);
        pthread_attr_setstacksize(&battr, 256 * 1024);
        if (pthread_create(&bth, &battr, npak_big_worker, &bpipe) == 0) bpipe_started = true;
        pthread_attr_destroy(&battr);
    }

    int extracted = 0;
    char last_pdir[512] = {0};
    for (;;) {
        if (spool.err) { extracted = -8; break; }
        uint8_t hdr2[2];
        if (!sr_read_exact(&sr, hdr2, 2)) {
            if (g_npak_cancel) extracted = -9;
            break;
        }
        uint16_t nrlen = rd_le16(hdr2);
        if (nrlen == 0) break;
        if (nrlen >= 250) { extracted = -5; break; }
        char rel[256];
        if (!sr_read_exact(&sr, rel, nrlen)) { extracted = -6; break; }
        rel[nrlen] = '\0';
        uint8_t sz8[8];
        if (!sr_read_exact(&sr, sz8, 8)) { extracted = -7; break; }
        uint64_t fsz_hdr = (uint64_t)rd_le32(sz8) | ((uint64_t)rd_le32(sz8 + 4) << 32);

        bool safe = (rel[0] != '\0' && rel[0] != '/' && strstr(rel, "..") == NULL);
        char outp[512];
        int fd = -1;
        if (safe) {
            snprintf(outp, sizeof(outp), "%s/%s", install_dir, rel);
            char pdir[512];
            strncpy(pdir, outp, sizeof(pdir) - 1);
            pdir[sizeof(pdir) - 1] = '\0';
            char *sl = strrchr(pdir, '/');
            if (sl) {
                *sl = '\0';
                if (strcmp(pdir, last_pdir) != 0) {
                    mkdirs_path(pdir);
                    strncpy(last_pdir, pdir, sizeof(last_pdir) - 1);
                    last_pdir[sizeof(last_pdir) - 1] = '\0';
                }
            }
            /* Fast 4-thread parallel path for single-chunk small files (<= 512 KB) */
            if (created_w > 0 && fsz_hdr <= NPAK_SMALL_MAX) {
                uint8_t ch8[8];
                if (!sr_read_exact(&sr, ch8, 8)) { extracted = -8; break; }
                uint32_t clen = rd_le32(ch8);
                uint32_t rawl = rd_le32(ch8 + 4);
                if (clen == 0 && rawl == 0) {
                    npak_small_push(&spool, outp, NULL, 0, 0);
                    fprintf(fm, "%s\n", outp);
                    extracted++;
                    continue;
                }
                if (clen <= NPAK_SMALL_MAX + 65536u && rawl <= NPAK_SMALL_MAX) {
                    uint8_t *jdata = (uint8_t *)malloc(clen);
                    if (jdata) {
                        if (!sr_read_exact(&sr, jdata, clen)) { free(jdata); extracted = -8; break; }
                        uint8_t end8[8];
                        if (!sr_read_exact(&sr, end8, 8)) { free(jdata); extracted = -8; break; }
                        uint32_t clen2 = rd_le32(end8);
                        uint32_t rawl2 = rd_le32(end8 + 4);
                        if (clen2 == 0 && rawl2 == 0) {
                            npak_small_push(&spool, outp, jdata, clen, rawl);
                            fprintf(fm, "%s\n", outp);
                            extracted++;
                            continue;
                        }
                        /* Rare multi-chunk <= 512 KB file: write chunk 1 and handle chunk 2+ inline */
                        fd = open(outp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
                        bool file_ok = (fd >= 0);
                        if (file_ok) {
                            const uint8_t *wsrc = jdata;
                            if (clen != rawl) {
                                int dlen = stbi_zlib_decode_noheader_buffer((char *)rbuf, (int)MAX_CHUNK,
                                                                            (const char *)jdata, (int)clen);
                                if (dlen < 0 || (uint32_t)dlen != rawl) file_ok = false;
                                else wsrc = rbuf;
                            }
                            size_t pos = 0;
                            while (file_ok && pos < rawl) {
                                ssize_t wn = write(fd, wsrc + pos, rawl - pos);
                                if (wn <= 0) { file_ok = false; break; }
                                pos += (size_t)wn;
                            }
                            if (file_ok) npak_progress_add((uint64_t)rawl, 0);
                        }
                        free(jdata);
                        while (file_ok) {
                            if (clen2 > MAX_CHUNK + 65536u || rawl2 > MAX_CHUNK) { file_ok = false; break; }
                            if (!sr_read_exact(&sr, cbuf, clen2)) { file_ok = false; break; }
                            const uint8_t *wsrc = cbuf;
                            if (clen2 != rawl2) {
                                int dlen = stbi_zlib_decode_noheader_buffer((char *)rbuf, (int)MAX_CHUNK,
                                                                            (const char *)cbuf, (int)clen2);
                                if (dlen < 0 || (uint32_t)dlen != rawl2) { file_ok = false; break; }
                                wsrc = rbuf;
                            }
                            size_t pos = 0;
                            while (pos < rawl2) {
                                ssize_t wn = write(fd, wsrc + pos, rawl2 - pos);
                                if (wn <= 0) { file_ok = false; break; }
                                pos += (size_t)wn;
                            }
                            if (!file_ok) break;
                            npak_progress_add((uint64_t)rawl2, 0);
                            if (!sr_read_exact(&sr, end8, 8)) { file_ok = false; break; }
                            clen2 = rd_le32(end8);
                            rawl2 = rd_le32(end8 + 4);
                            if (clen2 == 0 && rawl2 == 0) break;
                        }
                        if (fd >= 0) close(fd);
                        if (file_ok) {
                            fprintf(fm, "%s\n", outp);
                            extracted++;
                            npak_progress_add(0, 1);
                            continue;
                        }
                        unlink(outp);
                        extracted = -8;
                        break;
                    }
                }
                /* Fallback if malloc failed or unexpected chunk size: open fd and process first chunk */
                fd = open(outp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
                bool file_ok = (fd >= 0);
                if (clen > MAX_CHUNK + 65536u || rawl > MAX_CHUNK || !sr_read_exact(&sr, cbuf, clen)) {
                    file_ok = false;
                } else if (file_ok) {
                    const uint8_t *wsrc = cbuf;
                    if (clen != rawl) {
                        int dlen = stbi_zlib_decode_noheader_buffer((char *)rbuf, (int)MAX_CHUNK,
                                                                    (const char *)cbuf, (int)clen);
                        if (dlen < 0 || (uint32_t)dlen != rawl) file_ok = false;
                        else wsrc = rbuf;
                    }
                    size_t pos = 0;
                    while (file_ok && pos < rawl) {
                        ssize_t wn = write(fd, wsrc + pos, rawl - pos);
                        if (wn <= 0) { file_ok = false; break; }
                        pos += (size_t)wn;
                    }
                    if (file_ok) npak_progress_add((uint64_t)rawl, 0);
                }
                if (!file_ok) {
                    if (fd >= 0) { close(fd); unlink(outp); }
                    extracted = -8;
                    break;
                }
                /* Fall through to normal chunk loop for remaining chunks (usually immediate 0,0) */
                goto stream_chunk_loop;
            }
            fd = open(outp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (fd < 0 && errno == EACCES) {
                unlink(outp);
                fd = open(outp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            }
        }

stream_chunk_loop:;
        bool file_ok = (fd >= 0);
        uint64_t fo_written = 0;
        for (;;) {
            if (bpipe_started && bpipe.err) { file_ok = false; break; }
            uint8_t ch8[8];
            if (!sr_read_exact(&sr, ch8, 8)) { file_ok = false; break; }
            uint32_t clen = rd_le32(ch8);
            uint32_t rawl = rd_le32(ch8 + 4);
            if (clen == 0 && rawl == 0) break;
            if (clen > MAX_CHUNK + 65536u || rawl > MAX_CHUNK) { file_ok = false; break; }
            if (bpipe_started && fd >= 0) {
                pthread_mutex_lock(&bpipe.mu);
                while (bpipe.slots[bpipe.tail].state != 0) {
                    pthread_cond_wait(&bpipe.cv_free, &bpipe.mu);
                }
                int slot_idx = bpipe.tail;
                uint8_t *dst_c = bpipe.slots[slot_idx].cbuf;
                pthread_mutex_unlock(&bpipe.mu);

                if (!sr_read_exact(&sr, dst_c, clen)) { file_ok = false; break; }

                pthread_mutex_lock(&bpipe.mu);
                bpipe.slots[slot_idx].fd = fd;
                bpipe.slots[slot_idx].clen = clen;
                bpipe.slots[slot_idx].rawl = rawl;
                bpipe.slots[slot_idx].state = 1;
                bpipe.tail = (bpipe.tail + 1) % NPAK_BIG_SLOTS;
                bpipe.pending++;
                pthread_cond_signal(&bpipe.cv_ready);
                pthread_mutex_unlock(&bpipe.mu);
                fo_written += (uint64_t)rawl;
                continue;
            }
            if (!sr_read_exact(&sr, cbuf, clen)) { file_ok = false; break; }
            if (fd < 0) continue;
            const uint8_t *wsrc = cbuf;
            if (clen != rawl) {
                int dlen = stbi_zlib_decode_noheader_buffer((char *)rbuf, (int)MAX_CHUNK,
                                                            (const char *)cbuf, (int)clen);
                if (dlen < 0 || (uint32_t)dlen != rawl) { file_ok = false; break; }
                wsrc = rbuf;
            }
            size_t pos = 0;
            while (pos < rawl) {
                ssize_t wn = write(fd, wsrc + pos, rawl - pos);
                if (wn <= 0) { file_ok = false; break; }
                pos += (size_t)wn;
            }
            if (!file_ok) break;
            fo_written += (uint64_t)rawl;
            npak_progress_add((uint64_t)rawl, 0);
        }
        (void)fo_written;
        if (bpipe_started) {
            npak_big_drain(&bpipe);
            if (bpipe.err) file_ok = false;
        }
        if (fd >= 0) {
            close(fd);
            if (file_ok) {
                fprintf(fm, "%s\n", outp);
                extracted++;
                npak_progress_add(0, 1);
            } else {
                unlink(outp);
                extracted = -8;
                break;
            }
        }
    }

    if (bpipe_started) {
        pthread_mutex_lock(&bpipe.mu);
        bpipe.done = 1;
        pthread_cond_broadcast(&bpipe.cv_ready);
        pthread_mutex_unlock(&bpipe.mu);
        pthread_join(bth, NULL);
    }
    for (int b = 0; b < NPAK_BIG_SLOTS; b++) free(bpipe.slots[b].cbuf);
    pthread_cond_destroy(&bpipe.cv_empty);
    pthread_cond_destroy(&bpipe.cv_ready);
    pthread_cond_destroy(&bpipe.cv_free);
    pthread_mutex_destroy(&bpipe.mu);
    if (bpipe.err && extracted >= 0) extracted = -8;

    pthread_mutex_lock(&spool.mu);
    spool.done = 1;
    pthread_cond_broadcast(&spool.not_empty);
    pthread_mutex_unlock(&spool.mu);
    for (int w = 0; w < created_w; w++) pthread_join(sth[w], NULL);
    pthread_cond_destroy(&spool.not_empty);
    pthread_cond_destroy(&spool.not_full);
    pthread_mutex_destroy(&spool.mu);
    if (spool.err && extracted >= 0) extracted = -8;

    if (g_npak_cancel) extracted = -9;
    fclose(fm);
    if (extracted <= 0) unlink(manifest_path);
    free(sbuf);
    free(cbuf);
    free(rbuf);
    close(s);
    {
        char lbuf[192];
        snprintf(lbuf, sizeof(lbuf), "NPAK_STREAM_END rc=%d read=%llu/%llu berr=%d serr=%d",
                 extracted, (unsigned long long)sr.total_read, (unsigned long long)comp_total,
                 (int)bpipe.err, (int)spool.err);
        log_line(lbuf);
    }
    npak_stream_prog(comp_total ? comp_total : sr.total_read, comp_total, sr.kbps);
    return extracted;
}

static void *npak_extract_thread(void *arg) {
    NpakTask *t = (NpakTask *)arg;
    int rc = t->is_stream
        ? extract_mod_npak_stream(t->zpath, t->idir, t->mp)
        : extract_mod_npak(t->zpath, t->idir, t->mp);
    pthread_mutex_lock(&g_npak_mu);
    g_npak_rc = rc;
    g_npak_state = (rc > 0) ? 2 : 3;
    pthread_mutex_unlock(&g_npak_mu);
    free(t);
    return NULL;
}

/* --- Root-Daemon Direct-to-Disk 8-Worker PKG Downloader (Zero PS5 App 2 GB UFS Throttle!) --- */
typedef struct {
    char     dest_path[256];
    char     cdn_url[2048];
    uint64_t offset;
    uint64_t total_size;
} DlPkgTask;

static pthread_mutex_t g_dlpkg_mu       = PTHREAD_MUTEX_INITIALIZER;
static int             g_dlpkg_state    = 0; /* 0=IDLE, 1=RUNNING, 2=DONE, 3=ERROR, 4=CANCELLED, 5=NEED_REFRESH */
static int             g_dlpkg_err      = 0; /* 1=net, 2=disk */
static volatile int    g_dlpkg_pause    = 0;
static volatile int    g_dlpkg_cancel   = 0;
static volatile int    g_dlpkg_refresh  = 0;
static uint64_t        g_dlpkg_done     = 0;
static uint64_t        g_dlpkg_total    = 0;
static uint32_t        g_dlpkg_kbps     = 0;

static void *dl_pkg_thread(void *arg) {
    DlPkgTask *t = (DlPkgTask *)arg;
    char host[256];
    int port = 443;
    const char *path = "/";
    if (parse_https_url(t->cdn_url, host, sizeof(host), &port, &path) != 0 || t->total_size == 0 || t->offset >= t->total_size) {
        pthread_mutex_lock(&g_dlpkg_mu);
        g_dlpkg_err = 1;
        g_dlpkg_state = 3;
        pthread_mutex_unlock(&g_dlpkg_mu);
        free(t);
        return NULL;
    }

    char part_path[280];
    snprintf(part_path, sizeof(part_path), "%s.part", t->dest_path);
    int flags = (t->offset == 0) ? (O_WRONLY | O_CREAT | O_TRUNC) : (O_WRONLY | O_CREAT);
    int fd = open(part_path, flags, 0666);
    if (fd < 0 || (t->offset > 0 && lseek(fd, (off_t)t->offset, SEEK_SET) < 0)) {
        if (fd >= 0) close(fd);
        pthread_mutex_lock(&g_dlpkg_mu);
        g_dlpkg_err = 2;
        g_dlpkg_state = 3;
        pthread_mutex_unlock(&g_dlpkg_mu);
        free(t);
        return NULL;
    }

    uint64_t r_start = t->offset;
    uint64_t r_end = t->total_size - 1;
    uint64_t content_len = (r_end - r_start) + 1;

    ParPipeline *pl = (ParPipeline *)calloc(1, sizeof(ParPipeline));
    if (!pl) {
        close(fd);
        pthread_mutex_lock(&g_dlpkg_mu);
        g_dlpkg_err = 1;
        g_dlpkg_state = 3;
        pthread_mutex_unlock(&g_dlpkg_mu);
        free(t);
        return NULL;
    }
    pthread_mutex_init(&pl->mu, NULL);
    pthread_cond_init(&pl->cv_free, NULL);
    pthread_cond_init(&pl->cv_ready, NULL);
    strncpy(pl->host, host, sizeof(pl->host) - 1); pl->host[sizeof(pl->host) - 1] = '\0';
    pl->port = port;
    strncpy(pl->path, path, sizeof(pl->path) - 1); pl->path[sizeof(pl->path) - 1] = '\0';
    pl->slot_idx = -1;
    pl->r_start = r_start;
    pl->r_end = r_end;
    pl->total_chunks = (content_len + (uint64_t)NP_PAR_CHUNK - 1) / (uint64_t)NP_PAR_CHUNK;

    int alloc_ok = 1;
    for (int i = 0; i < NP_RING_SLOTS; i++) {
        pl->slots[i].buf = (uint8_t *)malloc(NP_PAR_CHUNK);
        if (!pl->slots[i].buf) {
            for (int k = 0; k < i; k++) free(pl->slots[k].buf);
            alloc_ok = 0;
            break;
        }
    }
    if (!alloc_ok) {
        pthread_cond_destroy(&pl->cv_ready);
        pthread_cond_destroy(&pl->cv_free);
        pthread_mutex_destroy(&pl->mu);
        free(pl);
        close(fd);
        pthread_mutex_lock(&g_dlpkg_mu);
        g_dlpkg_err = 1;
        g_dlpkg_state = 3;
        pthread_mutex_unlock(&g_dlpkg_mu);
        free(t);
        return NULL;
    }

    int nworkers = (pl->total_chunks < (uint64_t)NP_PAR_WORKERS) ? (int)pl->total_chunks : NP_PAR_WORKERS;
    pthread_t ths[NP_PAR_WORKERS];
    int spawned = 0;
    for (int i = 0; i < nworkers; i++) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 256 * 1024);
        if (pthread_create(&ths[spawned], &attr, par_ring_worker, pl) == 0) {
            spawned++;
        }
        pthread_attr_destroy(&attr);
    }

    uint64_t cur = r_start;
    uint64_t since_sync = 0;
    int disk_err = 0;
    int net_err = 0;
    struct timespec t0, tnow;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    uint64_t prev_b = cur;

    if (spawned == 0) {
        pl->abort_flag = 1;
        net_err = 1;
    } else {
        while (pl->next_send < pl->total_chunks) {
            if (g_dlpkg_cancel || g_dlpkg_refresh) {
                pthread_mutex_lock(&pl->mu);
                pl->abort_flag = 1;
                pthread_cond_broadcast(&pl->cv_free);
                pthread_mutex_unlock(&pl->mu);
                break;
            }
            if (g_dlpkg_pause) {
                pthread_mutex_lock(&g_dlpkg_mu);
                g_dlpkg_kbps = 0;
                pthread_mutex_unlock(&g_dlpkg_mu);
                while (g_dlpkg_pause && !g_dlpkg_cancel && !g_dlpkg_refresh) usleep(100000);
                clock_gettime(CLOCK_MONOTONIC, &t0);
                prev_b = cur;
                continue;
            }

            pthread_mutex_lock(&pl->mu);
            RingSlot *s = &pl->slots[pl->next_send % NP_RING_SLOTS];
            while (!pl->abort_flag && !(s->state == 2 && s->chunk_id == pl->next_send) && s->state != 3) {
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_nsec += 250000000L;
                if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
                (void)pthread_cond_timedwait(&pl->cv_ready, &pl->mu, &ts);
                if (g_dlpkg_cancel || g_dlpkg_refresh) {
                    pl->abort_flag = 1;
                    pthread_cond_broadcast(&pl->cv_free);
                    break;
                }
            }
            if (pl->abort_flag || s->state != 2 || s->chunk_id != pl->next_send) {
                if (!g_dlpkg_cancel && !g_dlpkg_refresh) net_err = 1;
                pl->abort_flag = 1;
                pthread_cond_broadcast(&pl->cv_free);
                pthread_mutex_unlock(&pl->mu);
                break;
            }
            uint8_t *wbuf = s->buf;
            size_t wlen = s->len;
            pthread_mutex_unlock(&pl->mu);

            size_t woff = 0;
            while (woff < wlen) {
                ssize_t wn = write(fd, wbuf + woff, wlen - woff);
                if (wn <= 0) { disk_err = 1; break; }
                woff += (size_t)wn;
            }

            pthread_mutex_lock(&pl->mu);
            s->state = 0;
            if (disk_err) {
                pl->abort_flag = 1;
                pthread_cond_broadcast(&pl->cv_free);
                pthread_mutex_unlock(&pl->mu);
                break;
            }
            pl->next_send++;
            pthread_cond_broadcast(&pl->cv_free);
            pthread_mutex_unlock(&pl->mu);

            cur += (uint64_t)wlen;
            since_sync += (uint64_t)wlen;
            if (since_sync >= (64ULL * 1024ULL * 1024ULL)) {
                (void)fsync(fd);
                since_sync = 0;
            }

            clock_gettime(CLOCK_MONOTONIC, &tnow);
            double dt = (double)(tnow.tv_sec - t0.tv_sec) + (double)(tnow.tv_nsec - t0.tv_nsec) * 1e-9;
            uint32_t kbps = g_dlpkg_kbps;
            if (dt >= 0.4) {
                double inst_kbps = ((double)(cur - prev_b) / 1024.0) / dt;
                kbps = (kbps > 0) ? (uint32_t)(kbps * 0.50 + inst_kbps * 0.50) : (uint32_t)inst_kbps;
                prev_b = cur;
                t0 = tnow;
            }
            pthread_mutex_lock(&g_dlpkg_mu);
            g_dlpkg_done = cur;
            g_dlpkg_kbps = kbps;
            pthread_mutex_unlock(&g_dlpkg_mu);
        }
    }

    for (int i = 0; i < spawned; i++) pthread_join(ths[i], NULL);
    for (int i = 0; i < NP_RING_SLOTS; i++) free(pl->slots[i].buf);
    pthread_cond_destroy(&pl->cv_ready);
    pthread_cond_destroy(&pl->cv_free);
    pthread_mutex_destroy(&pl->mu);
    free(pl);

    if (!disk_err && !g_dlpkg_cancel) (void)fsync(fd);
    close(fd);

    int final_state;
    int final_err = 0;
    if (g_dlpkg_cancel) {
        unlink(part_path);
        final_state = 4;
    } else if (disk_err) {
        unlink(part_path);
        final_state = 3;
        final_err = 2;
    } else if (cur >= t->total_size) {
        unlink(t->dest_path);
        if (rename(part_path, t->dest_path) == 0) {
            chmod(t->dest_path, 0666);
            final_state = 2;
        } else {
            final_state = 3;
            final_err = 2;
        }
    } else if (g_dlpkg_refresh) {
        final_state = 5;
    } else {
        final_state = 3;
        final_err = net_err ? 1 : 1;
    }

    pthread_mutex_lock(&g_dlpkg_mu);
    g_dlpkg_done = cur;
    g_dlpkg_err = final_err;
    g_dlpkg_state = final_state;
    g_dlpkg_kbps = 0;
    pthread_mutex_unlock(&g_dlpkg_mu);
    free(t);
    return NULL;
}

static void *bg_remove_mod_thread(void *arg) {
    char *tmp_mp = (char *)arg;
    if (tmp_mp) {
        FILE *fm = fopen(tmp_mp, "rb");
        if (fm) {
            char line[512];
            while (fgets(line, sizeof(line), fm)) {
                size_t ln = strlen(line);
                while (ln > 0 && (line[ln - 1] == '\n' || line[ln - 1] == '\r')) line[--ln] = '\0';
                if (strncmp(line, "/data/", 6) == 0 && !strstr(line, "..")) {
                    (void)unlink(line);
                }
            }
            fclose(fm);
        }
        (void)unlink(tmp_mp);
        free(tmp_mp);
    }
    return NULL;
}

static void spawn_remove_mod_bg(const char *tmp_mp) {
    char *copy = strdup(tmp_mp);
    if (!copy) return;
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    if (pthread_create(&th, &attr, bg_remove_mod_thread, copy) != 0) {
        free(copy);
    }
    pthread_attr_destroy(&attr);
}

static void handle_client(int cfd) {
    struct timeval tv = { 5, 0 };
    (void)setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char buf[4096];
    size_t got = 0;
    while (got + 1 < sizeof(buf)) {
        ssize_t n = recv(cfd, buf + got, sizeof(buf) - 1 - got, 0);
        if (n <= 0) break;
        got += (size_t)n;
        if (memchr(buf, '\n', got) != NULL) break;
    }
    if (got == 0) return;
    buf[got] = '\0';

    char *nl_raw = (char *)memchr(buf, '\n', got);
    size_t hdr_consumed = nl_raw ? (size_t)((nl_raw + 1) - buf) : got;
    char *nl = strpbrk(buf, "\r\n");
    if (nl) *nl = '\0';

    if (strcmp(buf, "PING") == 0) {
        send_reply(cfd, "PONG v27\n");
        return;
    }

    if (strncmp(buf, "DL_PKG|", 7) == 0) {
        char *p1 = buf + 7;
        char *s1 = strchr(p1, '|');
        char *s2 = s1 ? strchr(s1 + 1, '|') : NULL;
        char *s3 = s2 ? strchr(s2 + 1, '|') : NULL;
        if (!s1 || !s2 || !s3 || !s3[1]) {
            send_reply(cfd, "ERR BAD_ARGS\n");
            return;
        }
        *s1 = '\0'; *s2 = '\0'; *s3 = '\0';
        pthread_mutex_lock(&g_dlpkg_mu);
        if (g_dlpkg_state == 1) {
            pthread_mutex_unlock(&g_dlpkg_mu);
            send_reply(cfd, "ERR BUSY\n");
            return;
        }
        DlPkgTask *t = (DlPkgTask *)calloc(1, sizeof(DlPkgTask));
        if (!t) {
            pthread_mutex_unlock(&g_dlpkg_mu);
            send_reply(cfd, "ERR OOM\n");
            return;
        }
        strncpy(t->dest_path, p1, sizeof(t->dest_path) - 1);
        t->offset = strtoull(s1 + 1, NULL, 10);
        t->total_size = strtoull(s2 + 1, NULL, 10);
        strncpy(t->cdn_url, s3 + 1, sizeof(t->cdn_url) - 1);
        g_dlpkg_state = 1;
        g_dlpkg_err = 0;
        g_dlpkg_pause = 0;
        g_dlpkg_cancel = 0;
        g_dlpkg_refresh = 0;
        g_dlpkg_done = t->offset;
        g_dlpkg_total = t->total_size;
        g_dlpkg_kbps = 0;
        pthread_mutex_unlock(&g_dlpkg_mu);

        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 256 * 1024);
        if (pthread_create(&th, &attr, dl_pkg_thread, t) == 0) {
            pthread_detach(th);
            send_reply(cfd, "OK STARTED\n");
        } else {
            free(t);
            pthread_mutex_lock(&g_dlpkg_mu);
            g_dlpkg_state = 3;
            g_dlpkg_err = 1;
            pthread_mutex_unlock(&g_dlpkg_mu);
            send_reply(cfd, "ERR THREAD\n");
        }
        pthread_attr_destroy(&attr);
        return;
    }

    if (strcmp(buf, "DL_PKG_STATUS") == 0) {
        pthread_mutex_lock(&g_dlpkg_mu);
        int st = g_dlpkg_state;
        uint64_t dn = g_dlpkg_done;
        uint64_t tot = g_dlpkg_total;
        uint32_t kbps = g_dlpkg_kbps;
        int err = g_dlpkg_err;
        pthread_mutex_unlock(&g_dlpkg_mu);
        char rbuf[160];
        snprintf(rbuf, sizeof(rbuf), "OK %d %llu %llu %u %d\n",
                 st, (unsigned long long)dn, (unsigned long long)tot, (unsigned)kbps, err);
        send_reply(cfd, rbuf);
        return;
    }

    if (strncmp(buf, "DL_PKG_CTRL|", 12) == 0) {
        const char *act = buf + 12;
        if (strcmp(act, "PAUSE") == 0) g_dlpkg_pause = 1;
        else if (strcmp(act, "RESUME") == 0) g_dlpkg_pause = 0;
        else if (strcmp(act, "CANCEL") == 0) g_dlpkg_cancel = 1;
        else if (strcmp(act, "STOP_FOR_REFRESH") == 0) g_dlpkg_refresh = 1;
        send_reply(cfd, "OK\n");
        return;
    }

    if (strcmp(buf, "QUIT") == 0) {
        send_reply(cfd, "BYE\n");
        close(cfd);
        _exit(0);
    }

    if (strncmp(buf, "READ_NP|", 8) == 0) {
        const char *name = buf + 8;
        if (strcmp(name, "config.json") != 0 && strcmp(name, "favorites.json") != 0 &&
            strcmp(name, "bgft_watch.txt") != 0 && strcmp(name, "bgft_helper.log") != 0) {
            send_reply(cfd, "ERR BAD_NAME\n");
            return;
        }
        char fpath[128];
        snprintf(fpath, sizeof(fpath), "/data/nextport/%s", name);
        FILE *fp = fopen(fpath, "rb");
        if (!fp) {
            send_reply(cfd, "ERR NOFILE\n");
            return;
        }
        if (strcmp(name, "bgft_helper.log") == 0) {
            if (fseek(fp, 0, SEEK_END) == 0) {
                long fsz = ftell(fp);
                if (fsz > 3500) fseek(fp, fsz - 3500, SEEK_SET);
                else fseek(fp, 0, SEEK_SET);
            }
        }
        char fbuf[4096];
        size_t rn = fread(fbuf, 1, sizeof(fbuf) - 1, fp);
        fclose(fp);
        fbuf[rn] = '\0';
        send_reply(cfd, "OK\n");
        if (rn > 0) (void)send(cfd, fbuf, rn, 0);
        return;
    }

    if (strncmp(buf, "WRITE_NP|", 9) == 0) {
        char *name = buf + 9;
        char *sep = strchr(name, '|');
        if (!sep) { send_reply(cfd, "ERR BAD_FMT\n"); return; }
        *sep = '\0';
        char *payload = sep + 1;
        if (strcmp(name, "config.json") != 0 && strcmp(name, "favorites.json") != 0 &&
            strcmp(name, "bgft_watch.txt") != 0) {
            send_reply(cfd, "ERR BAD_NAME\n");
            return;
        }
        if (strcmp(name, "bgft_watch.txt") == 0) {
            for (char *p = payload; *p; p++) {
                if (*p == '\t') *p = '\n';
            }
        }
        mkdir("/data/nextport", 0777);
        char fpath[128], tmp[144];
        snprintf(fpath, sizeof(fpath), "/data/nextport/%s", name);
        snprintf(tmp, sizeof(tmp), "/data/nextport/%s.tmp", name);
        FILE *fp = fopen(tmp, "wb");
        if (!fp) { send_reply(cfd, "ERR OPEN\n"); return; }
        size_t plen = strlen(payload);
        size_t wn = fwrite(payload, 1, plen, fp);
        fclose(fp);
        if (wn == plen && rename(tmp, fpath) == 0) {
            chmod(fpath, 0666);
            send_reply(cfd, "OK\n");
        } else {
            unlink(tmp);
            send_reply(cfd, "ERR WRITE\n");
        }
        return;
    }

    if (strncmp(buf, "JAILBREAK|", 10) == 0) {
        pid_t target_pid = (pid_t)strtol(buf + 10, NULL, 10);
        if (target_pid <= 0) {
            send_reply(cfd, "ERR BAD_PID\n");
            return;
        }
        g_store_pid = target_pid;
        uint8_t full_caps[16];
        memset(full_caps, 0xff, sizeof(full_caps));
        int err = 0;
        err |= kernel_set_ucred_uid(target_pid, 0);
        err |= kernel_set_ucred_ruid(target_pid, 0);
        err |= kernel_set_ucred_svuid(target_pid, 0);
        err |= kernel_set_ucred_authid(target_pid, UINT64_C(0x4801000000000013));
        err |= kernel_set_ucred_caps(target_pid, full_caps);
        if (KERNEL_ADDRESS_PRISON0) {
            err |= kernel_set_ucred_prison(target_pid, KERNEL_ADDRESS_PRISON0);
        }

        char lbuf[256];
        snprintf(lbuf, sizeof(lbuf),
                 "JAILBREAK pid=%d err=%d uid=%u authid=0x%016llx",
                 (int)target_pid, err, (unsigned)kernel_get_ucred_uid(target_pid),
                 (unsigned long long)kernel_get_ucred_authid(target_pid));
        log_line(lbuf);

        if (err == 0) {
            send_reply(cfd, "OK 0x00000000\n");
        } else {
            char rbuf[64];
            snprintf(rbuf, sizeof(rbuf), "ERR %d\n", err);
            send_reply(cfd, rbuf);
        }
        return;
    }

    if (strncmp(buf, "URL|", 4) == 0) {
        if (!g_fn_install_by_pkg) {
            send_reply(cfd, "ERR NO_APPINST\n");
            return;
        }
        char *url = buf + 4;
        char *sep1 = strchr(url, '|');
        const char *title = "NextPort Game";
        const char *icon = "";
        if (sep1) {
            *sep1 = '\0';
            title = sep1 + 1;
            char *sep2 = strchr(sep1 + 1, '|');
            if (sep2) {
                *sep2 = '\0';
                icon = sep2 + 1;
            }
        }
        if (!title[0]) title = "NextPort Game";

        pthread_mutex_lock(&g_bgft_lock);
        memset(&g_playgo_info, 0, sizeof(g_playgo_info));
        NpAppInstallPkgInfo pkg_info;
        memset(&pkg_info, 0, sizeof(pkg_info));
        NpBgftMetaInfo meta;
        memset(&meta, 0, sizeof(meta));
        meta.uri                = url;
        meta.ex_uri             = "";
        meta.playgo_scenario_id = "";
        meta.content_id         = "";
        meta.content_name       = title;
        meta.icon_url           = icon;
        meta.slot               = 0;
        meta.flag               = 0;

        int rc = g_fn_install_by_pkg(&meta, &pkg_info, &g_playgo_info);
        pthread_mutex_unlock(&g_bgft_lock);

        char lbuf[360];
        snprintf(lbuf, sizeof(lbuf), "URL rc=0x%08x cid=%.48s title=%.200s",
                 (unsigned)rc, pkg_info.content_id[0] ? pkg_info.content_id : "-", title);
        log_line(lbuf);

        char rbuf[160];
        if (rc == 0) {
            if (pkg_info.content_id[0]) {
                snprintf(rbuf, sizeof(rbuf), "OK 0x%08x %s\n", (unsigned)rc, pkg_info.content_id);
            } else {
                snprintf(rbuf, sizeof(rbuf), "OK 0x%08x\n", (unsigned)rc);
            }
        } else {
            snprintf(rbuf, sizeof(rbuf), "ERR 0x%08x\n", (unsigned)rc);
        }
        send_reply(cfd, rbuf);
        return;
    }

    if (strncmp(buf, "PKG|", 4) == 0) {
        /* Format: PKG|<path>[|<title>|<icon_url>] */
        char *path = buf + 4;
        char *f1 = strchr(path, '|');
        char *f2 = f1 ? strchr(f1 + 1, '|') : NULL;
        if (f1) *f1 = '\0';
        if (f2) *f2 = '\0';
        const char *custom_title = (f1 && f1[1]) ? (f1 + 1) : NULL;
        const char *custom_icon  = (f2 && f2[1]) ? (f2 + 1) : "";

        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
            send_reply(cfd, "ERR NOT_FOUND\n");
            return;
        }
        int rc = -1;
        /* Native PS5 FIH PKGs require sceAppInstUtilInstallByPackage via HTTP loopback proxy
         * (sceAppInstUtilAppInstallPkg silently ignores PS5 FIH PKGs!). */
        if (g_proxy_ready && g_fn_install_by_pkg) {
            pthread_mutex_lock(&g_proxy_lock);
            int slot = g_proxy_next % NP_PROXY_SLOTS;
            g_proxy_next++;
            snprintf(g_proxy_slots[slot].cdn_url, sizeof(g_proxy_slots[slot].cdn_url), "file://%s", path);
            g_proxy_slots[slot].total_size = (uint64_t)st.st_size;
            pthread_mutex_unlock(&g_proxy_lock);

            char local_uri[128];
            snprintf(local_uri, sizeof(local_uri), "http://127.0.0.1:%d/pkg/%d.pkg", NP_HELPER_PROXY_PORT, slot);
            const char *base_name = strrchr(path, '/');
            base_name = base_name ? (base_name + 1) : path;

            pthread_mutex_lock(&g_bgft_lock);
            memset(&g_playgo_info, 0, sizeof(g_playgo_info));
            NpAppInstallPkgInfo pkg_info;
            memset(&pkg_info, 0, sizeof(pkg_info));
            NpBgftMetaInfo meta;
            memset(&meta, 0, sizeof(meta));
            meta.uri                = local_uri;
            meta.ex_uri             = "";
            meta.playgo_scenario_id = "";
            meta.content_id         = "";
            meta.content_name       = custom_title ? custom_title : base_name;
            meta.icon_url           = custom_icon;
            meta.slot               = 0;
            meta.flag               = 0;
            rc = g_fn_install_by_pkg(&meta, &pkg_info, &g_playgo_info);
            pthread_mutex_unlock(&g_bgft_lock);

            char lbuf[512];
            snprintf(lbuf, sizeof(lbuf), "PKG_BGFT rc=0x%08x slot=%d size=%llu path=%.240s",
                     (unsigned)rc, slot, (unsigned long long)st.st_size, path);
            log_line(lbuf);
        } else if (g_fn_install_pkg) {
            rc = g_fn_install_pkg(path, 0);
            char lbuf[512];
            snprintf(lbuf, sizeof(lbuf), "PKG rc=0x%08x path=%.320s", (unsigned)rc, path);
            log_line(lbuf);
        } else {
            send_reply(cfd, "ERR NO_APPINST\n");
            return;
        }

        char rbuf[64];
        if (rc == 0) {
            snprintf(rbuf, sizeof(rbuf), "OK 0x%08x\n", (unsigned)rc);
        } else {
            snprintf(rbuf, sizeof(rbuf), "ERR 0x%08x\n", (unsigned)rc);
        }
        send_reply(cfd, rbuf);
        return;
    }

    if (strncmp(buf, "PROXY_ADD|", 10) == 0) {
        if (!g_proxy_ready) {
            send_reply(cfd, "ERR NO_PROXY\n");
            return;
        }
        /* Format: PROXY_ADD|<size>|<cdn_url>[|<resolve_url>[|<worker_key>]] */
        char *p = buf + 10;
        char *sep = strchr(p, '|');
        if (!sep || !sep[1]) {
            send_reply(cfd, "ERR BAD_ARGS\n");
            return;
        }
        *sep = '\0';
        uint64_t sz = strtoull(p, NULL, 10);
        char *cdn = sep + 1;
        char *res_sep = strchr(cdn, '|');
        const char *res_url = "";
        const char *wkey = "";
        if (res_sep) {
            *res_sep = '\0';
            char *r_start = res_sep + 1;
            char *key_sep = strchr(r_start, '|');
            if (key_sep) {
                *key_sep = '\0';
                wkey = key_sep + 1;
            }
            res_url = r_start;
        }
        pthread_mutex_lock(&g_proxy_lock);
        int slot = g_proxy_next % NP_PROXY_SLOTS;
        g_proxy_next++;
        strncpy(g_proxy_slots[slot].cdn_url, cdn, sizeof(g_proxy_slots[slot].cdn_url) - 1);
        g_proxy_slots[slot].cdn_url[sizeof(g_proxy_slots[slot].cdn_url) - 1] = '\0';
        strncpy(g_proxy_slots[slot].resolve_url, res_url, sizeof(g_proxy_slots[slot].resolve_url) - 1);
        g_proxy_slots[slot].resolve_url[sizeof(g_proxy_slots[slot].resolve_url) - 1] = '\0';
        strncpy(g_proxy_slots[slot].worker_key, wkey, sizeof(g_proxy_slots[slot].worker_key) - 1);
        g_proxy_slots[slot].worker_key[sizeof(g_proxy_slots[slot].worker_key) - 1] = '\0';
        g_proxy_slots[slot].total_size = sz;
        g_proxy_slots[slot].last_refresh = 0;
        pthread_mutex_unlock(&g_proxy_lock);

        char lbuf[128];
        snprintf(lbuf, sizeof(lbuf), "PROXY_ADD slot=%d size=%llu refresh=%d",
                 slot, (unsigned long long)sz, res_url[0] ? 1 : 0);
        log_line(lbuf);
        trigger_tls_prewarm(cdn);
        char rbuf[128];
        snprintf(rbuf, sizeof(rbuf), "OK http://127.0.0.1:%d/pkg/%d.pkg\n", NP_HELPER_PROXY_PORT, slot);
        send_reply(cfd, rbuf);
        return;
    }

    if (strncmp(buf, "VER|", 4) == 0) {
        const char *tid = buf + 4;
        char ver[32];
        if (helper_read_ver(tid, ver, sizeof(ver))) {
            char rbuf[64];
            snprintf(rbuf, sizeof(rbuf), "OK %s\n", ver);
            send_reply(cfd, rbuf);
        } else {
            send_reply(cfd, "ERR NOT_FOUND\n");
        }
        return;
    }

    if (strncmp(buf, "WATCH_PATCH|", 12) == 0) {
        WatchPatchJob *job = (WatchPatchJob *)calloc(1, sizeof(WatchPatchJob));
        if (!job) {
            send_reply(cfd, "ERR OOM\n");
            return;
        }
        /* Format: WATCH_PATCH|<tid>|<patch_ver>|<url>|<title>|<icon>[|<base_cid>[|<req_ver>]] */
        char *p = buf + 12;
        char *f1 = strchr(p, '|');
        char *f2 = f1 ? strchr(f1 + 1, '|') : NULL;
        char *f3 = f2 ? strchr(f2 + 1, '|') : NULL;
        char *f4 = f3 ? strchr(f3 + 1, '|') : NULL;
        char *f5 = f4 ? strchr(f4 + 1, '|') : NULL;
        char *f6 = f5 ? strchr(f5 + 1, '|') : NULL;
        if (!f1 || !f2 || !f3) {
            free(job);
            send_reply(cfd, "ERR BAD_ARGS\n");
            return;
        }
        *f1 = '\0'; *f2 = '\0'; *f3 = '\0';
        if (f4) *f4 = '\0';
        if (f5) *f5 = '\0';
        if (f6) *f6 = '\0';
        strncpy(job->tid, p, sizeof(job->tid) - 1);
        strncpy(job->patch_ver, f1 + 1, sizeof(job->patch_ver) - 1);
        strncpy(job->url, f2 + 1, sizeof(job->url) - 1);
        strncpy(job->title, f3 + 1, sizeof(job->title) - 1);
        if (f4) strncpy(job->icon, f4 + 1, sizeof(job->icon) - 1);
        if (f5) strncpy(job->base_cid, f5 + 1, sizeof(job->base_cid) - 1);
        if (f6) strncpy(job->req_ver, f6 + 1, sizeof(job->req_ver) - 1);

        pthread_t th;
        if (pthread_create(&th, NULL, watch_patch_thread, job) == 0) {
            pthread_detach(th);
            send_reply(cfd, "OK WATCHING\n");
        } else {
            free(job);
            send_reply(cfd, "ERR THREAD\n");
        }
        return;
    }

    if (strncmp(buf, "READ_LOG|", 9) == 0) {
        const char *dd = buf + 9;
        if (!is_safe_data_name(dd)) {
            send_reply(cfd, "ERR BAD_DIR\n");
            return;
        }
        char *ltxt = (char *)malloc(3600);
        if (!ltxt) { send_reply(cfd, "ERR OOM\n"); return; }
        int got = read_latest_game_log(dd, ltxt, 3550);
        if (got > 0) {
            send_reply(cfd, "OK\n");
            (void)send_all_fd(cfd, ltxt, (size_t)got);
        } else {
            send_reply(cfd, "NONE\n");
        }
        free(ltxt);
        return;
    }

    if (strncmp(buf, "REPAIR|", 7) == 0) {
        const char *dd = buf + 7;
        if (!is_safe_data_name(dd)) {
            send_reply(cfd, "ERR BAD_DIR\n");
            return;
        }
        spawn_cleanup_bg(1, dd);
        char lbuf[160];
        snprintf(lbuf, sizeof(lbuf), "REPAIR dir=%s QUEUED", dd);
        log_line(lbuf);
        send_reply(cfd, "OK REPAIRED\n");
        return;
    }

    if (strncmp(buf, "SAFE_DXVK|", 10) == 0) {
        const char *dd = buf + 10;
        if (!is_safe_data_name(dd)) {
            send_reply(cfd, "ERR BAD_DIR\n");
            return;
        }
        char dirp[256], confp[300];
        snprintf(dirp, sizeof(dirp), "/data/%s", dd);
        mkdir(dirp, 0777);
        snprintf(confp, sizeof(confp), "/data/%s/cache", dd);
        rm_rf_safe(confp, 0);
        snprintf(confp, sizeof(confp), "/data/%s/dxvk.conf", dd);
        FILE *f = fopen(confp, "wb");
        if (f) {
            const char *safe_cfg =
                "# NextPort Store Safe DXVK Mode\n"
                "dxvk.numCompilerThreads = 2\n"
                "dxvk.enableAsync = True\n"
                "d3d9.maxFrameLatency = 2\n"
                "d3d11.maxFrameLatency = 2\n";
            fwrite(safe_cfg, 1, strlen(safe_cfg), f);
            fclose(f);
            send_reply(cfd, "OK SAFE_DXVK\n");
        } else {
            send_reply(cfd, "ERR WRITE\n");
        }
        return;
    }

    if (strncmp(buf, "CLEAN_DATA|", 11) == 0) {
        const char *dd = buf + 11;
        if (!is_safe_data_name(dd) || strcmp(dd, "nextport") == 0) {
            send_reply(cfd, "ERR BAD_DIR\n");
            return;
        }
        char dp[256];
        snprintf(dp, sizeof(dp), "/data/%s", dd);
        struct stat dst;
        if (stat(dp, &dst) != 0 || !S_ISDIR(dst.st_mode)) {
            send_reply(cfd, "NONE\n");
            return;
        }
        char trash[300];
        snprintf(trash, sizeof(trash), "/data/.np_trash_%s_%lu", dd, (unsigned long)time(NULL));
        if (rename(dp, trash) == 0) {
            spawn_rm_rf_bg(trash);
        } else {
            spawn_rm_rf_bg(dp);
        }
        char lbuf[160];
        snprintf(lbuf, sizeof(lbuf), "CLEAN_DATA dir=%s CLEANED", dd);
        log_line(lbuf);
        send_reply(cfd, "CLEANED\n");
        return;
    }

    if (strncmp(buf, "CLEAR_CACHE|", 12) == 0) {
        const char *dd = buf + 12;
        if (!is_safe_data_name(dd)) {
            send_reply(cfd, "ERR BAD_DIR\n");
            return;
        }
        spawn_cleanup_bg(0, dd);
        char lbuf[160];
        snprintf(lbuf, sizeof(lbuf), "CLEAR_CACHE dir=%s QUEUED", dd);
        log_line(lbuf);
        send_reply(cfd, "OK CLEARED\n");
        return;
    }

    if (strncmp(buf, "UNINSTALL|", 10) == 0) {
        if (!g_fn_uninstall) {
            send_reply(cfd, "ERR NO_UNINSTALL\n");
            return;
        }
        /* Format: UNINSTALL|<tid>|<mode 0..2>|<data_dir> */
        char *p = buf + 10;
        char *f1 = strchr(p, '|');
        char *f2 = f1 ? strchr(f1 + 1, '|') : NULL;
        if (!f1) {
            send_reply(cfd, "ERR BAD_ARGS\n");
            return;
        }
        *f1 = '\0';
        int mode = atoi(f1 + 1);
        const char *dd = "";
        if (f2) { *f2 = '\0'; dd = f2 + 1; }
        int rc = g_fn_uninstall(p);
        /* Also remove /data/homebrew/<tid> for Homebrew ZIP ports (atomic rename + async rm_rf -> 0ms reply!) */
        if (strcmp(p, "PPSA13099") != 0 && is_safe_data_name(p)) {
            char hbp[256];
            snprintf(hbp, sizeof(hbp), "/data/homebrew/%s", p);
            if (access(hbp, F_OK) == 0) {
                char delp[256];
                snprintf(delp, sizeof(delp), "/data/homebrew/.del_%s_%u", p, (unsigned)time(NULL));
                if (rename(hbp, delp) == 0) {
                    spawn_rm_rf_bg(delp);
                } else {
                    spawn_rm_rf_bg(hbp);
                }
                if (rc != 0) rc = 0;
            }
        }
        if (rc == 0 && (mode == 1 || mode == 2) && is_safe_data_name(dd)) {
            spawn_cleanup_bg(mode, dd);
        }
        char lbuf[192];
        snprintf(lbuf, sizeof(lbuf), "UNINSTALL tid=%s mode=%d dir=%s rc=0x%08x",
                 p, mode, dd, (unsigned)rc);
        log_line(lbuf);
        char rbuf[64];
        if (rc == 0) snprintf(rbuf, sizeof(rbuf), "OK 0x%08x\n", (unsigned)rc);
        else snprintf(rbuf, sizeof(rbuf), "ERR 0x%08x\n", (unsigned)rc);
        send_reply(cfd, rbuf);
        return;
    }

    if (strncmp(buf, "CHECK_MOD|", 10) == 0) {
        const char *mp = buf + 10;
        if (strncmp(mp, "/data/", 6) == 0 && !strstr(mp, "..") && access(mp, F_OK) == 0)
            send_reply(cfd, "YES\n");
        else
            send_reply(cfd, "NO\n");
        return;
    }

    if (strcmp(buf, "NPAK_STATUS") == 0) {
        pthread_mutex_lock(&g_npak_mu);
        int st = g_npak_state;
        int is_st = g_npak_is_stream;
        uint64_t bytes = g_npak_bytes;
        uint64_t cbytes = g_npak_comp_bytes;
        uint64_t ctot = g_npak_comp_total;
        uint32_t kbps = g_npak_kbps;
        int files = g_npak_files;
        int rc = g_npak_rc;
        pthread_mutex_unlock(&g_npak_mu);
        char rbuf[128];
        if (st == 1 && is_st) {
            snprintf(rbuf, sizeof(rbuf), "STREAM %llu %llu %llu %d %u\n",
                     (unsigned long long)(cbytes / (1024ULL * 1024ULL)),
                     (unsigned long long)(ctot / (1024ULL * 1024ULL)),
                     (unsigned long long)(bytes / (1024ULL * 1024ULL)),
                     files, (unsigned)kbps);
        } else if (st == 1) {
            snprintf(rbuf, sizeof(rbuf), "BUSY %llu %d\n", (unsigned long long)(bytes / (1024ULL * 1024ULL)), files);
        } else if (st == 2) {
            snprintf(rbuf, sizeof(rbuf), "DONE %d\n", rc);
        } else if (st == 3) {
            snprintf(rbuf, sizeof(rbuf), "ERR %d\n", rc);
        } else {
            snprintf(rbuf, sizeof(rbuf), "IDLE\n");
        }
        send_reply(cfd, rbuf);
        return;
    }

    if (strcmp(buf, "NPAK_CANCEL") == 0) {
        g_npak_cancel = 1;
        g_npak_pause = 0;
        send_reply(cfd, "OK\n");
        return;
    }

    if (strcmp(buf, "NPAK_PAUSE") == 0) {
        g_npak_pause = 1;
        send_reply(cfd, "OK\n");
        return;
    }

    if (strcmp(buf, "NPAK_RESUME") == 0) {
        g_npak_pause = 0;
        send_reply(cfd, "OK\n");
        return;
    }

    if (strncmp(buf, "STREAM_MOD_NPAK|", 16) == 0) {
        g_npak_cancel = 0;
        g_npak_pause = 0;
        char *lurl = buf + 16;
        char *idir = strchr(lurl, '|');
        char *mp = idir ? strchr(idir + 1, '|') : NULL;
        if (!idir || !mp) { send_reply(cfd, "ERR BAD_ARGS\n"); return; }
        *idir++ = '\0';
        *mp++ = '\0';
        if (strncmp(lurl, "http://127.0.0.1:", 17) != 0 || strncmp(idir, "/data/", 6) != 0 ||
            strncmp(mp, "/data/", 6) != 0 || strstr(idir, "..") || strstr(mp, "..")) {
            send_reply(cfd, "ERR BAD_PATH\n");
            return;
        }
        pthread_mutex_lock(&g_npak_mu);
        if (g_npak_state == 1) {
            pthread_mutex_unlock(&g_npak_mu);
            send_reply(cfd, "ERR BUSY\n");
            return;
        }
        g_npak_state = 1;
        g_npak_is_stream = 1;
        g_npak_bytes = 0;
        g_npak_comp_bytes = 0;
        g_npak_comp_total = 0;
        g_npak_kbps = 0;
        g_npak_files = 0;
        g_npak_rc = 0;
        pthread_mutex_unlock(&g_npak_mu);

        NpakTask *task = (NpakTask *)calloc(1, sizeof(NpakTask));
        if (!task) {
            pthread_mutex_lock(&g_npak_mu); g_npak_state = 3; g_npak_rc = -10; pthread_mutex_unlock(&g_npak_mu);
            send_reply(cfd, "ERR OOM\n");
            return;
        }
        task->is_stream = 1;
        strncpy(task->zpath, lurl, sizeof(task->zpath) - 1);
        strncpy(task->idir, idir, sizeof(task->idir) - 1);
        strncpy(task->mp, mp, sizeof(task->mp) - 1);
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 256 * 1024);
        if (pthread_create(&th, &attr, npak_extract_thread, task) != 0) {
            pthread_attr_destroy(&attr);
            free(task);
            pthread_mutex_lock(&g_npak_mu); g_npak_state = 3; g_npak_rc = -11; pthread_mutex_unlock(&g_npak_mu);
            send_reply(cfd, "ERR THREAD\n");
            return;
        }
        pthread_attr_destroy(&attr);
        send_reply(cfd, "OK ASYNC\n");
        return;
    }

    if (strncmp(buf, "INSTALL_MOD_ZIP|", 16) == 0 || strncmp(buf, "INSTALL_MOD_NPAK|", 17) == 0) {
        bool is_npak = (buf[12] == 'N');
        char *zp = buf + (is_npak ? 17 : 16);
        char *idir = strchr(zp, '|');
        char *mp = idir ? strchr(idir + 1, '|') : NULL;
        if (!idir || !mp) { send_reply(cfd, "ERR BAD_ARGS\n"); return; }
        *idir++ = '\0';
        *mp++ = '\0';
        if (strncmp(zp, "/data/nextport/", 15) != 0 || strncmp(idir, "/data/", 6) != 0 ||
            strncmp(mp, "/data/", 6) != 0 || strstr(zp, "..") || strstr(idir, "..") || strstr(mp, "..")) {
            send_reply(cfd, "ERR BAD_PATH\n");
            return;
        }
        if (is_npak) {
            pthread_mutex_lock(&g_npak_mu);
            if (g_npak_state == 1) {
                pthread_mutex_unlock(&g_npak_mu);
                send_reply(cfd, "ERR BUSY\n");
                return;
            }
            g_npak_state = 1;
            g_npak_is_stream = 0;
            g_npak_bytes = 0;
            g_npak_files = 0;
            g_npak_rc = 0;
            pthread_mutex_unlock(&g_npak_mu);

            NpakTask *task = (NpakTask *)calloc(1, sizeof(NpakTask));
            if (!task) {
                pthread_mutex_lock(&g_npak_mu); g_npak_state = 3; g_npak_rc = -10; pthread_mutex_unlock(&g_npak_mu);
                send_reply(cfd, "ERR OOM\n");
                return;
            }
            strncpy(task->zpath, zp, sizeof(task->zpath) - 1);
            strncpy(task->idir, idir, sizeof(task->idir) - 1);
            strncpy(task->mp, mp, sizeof(task->mp) - 1);
            pthread_t th;
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            pthread_attr_setstacksize(&attr, 256 * 1024);
            if (pthread_create(&th, &attr, npak_extract_thread, task) != 0) {
                pthread_attr_destroy(&attr);
                free(task);
                pthread_mutex_lock(&g_npak_mu); g_npak_state = 3; g_npak_rc = -11; pthread_mutex_unlock(&g_npak_mu);
                send_reply(cfd, "ERR THREAD\n");
                return;
            }
            pthread_attr_destroy(&attr);
            send_reply(cfd, "OK ASYNC\n");
            return;
        }
        int cnt = extract_mod_zip(zp, idir, mp);
        char rbuf[64];
        if (cnt > 0) snprintf(rbuf, sizeof(rbuf), "OK %d\n", cnt);
        else snprintf(rbuf, sizeof(rbuf), "ERR %d\n", cnt);
        send_reply(cfd, rbuf);
        return;
    }

    if (strncmp(buf, "REMOVE_MOD_ZIP|", 15) == 0) {
        const char *mp = buf + 15;
        if (strncmp(mp, "/data/", 6) != 0 || strstr(mp, "..")) {
            send_reply(cfd, "ERR BAD_PATH\n");
            return;
        }
        if (access(mp, F_OK) != 0) { send_reply(cfd, "ERR NO_MANIFEST\n"); return; }
        /* Atomic rename + detached background unlink -> instant 0ms reply even for 30,000+ file packs! */
        char tmp_mp[320];
        snprintf(tmp_mp, sizeof(tmp_mp), "%s.del_%u", mp, (unsigned)time(NULL));
        if (rename(mp, tmp_mp) == 0) {
            spawn_remove_mod_bg(tmp_mp);
        } else {
            spawn_remove_mod_bg(mp);
        }
        send_reply(cfd, "OK 1\n");
        return;
    }

    if (strcmp(buf, "APP_DIR") == 0) {
        char mdir[256] = {0};
        FILE *mf = fopen("/user/app/PPSA13099/mount.lnk", "rb");
        if (mf) {
            size_t n = fread(mdir, 1, sizeof(mdir) - 1, mf);
            fclose(mf);
            mdir[n] = '\0';
            while (n > 0 && (mdir[n - 1] == '\n' || mdir[n - 1] == '\r' || mdir[n - 1] == ' ' || mdir[n - 1] == '/'))
                mdir[--n] = '\0';
        }
        if (!mdir[0]) strcpy(mdir, "/data/homebrew/PPSA13099");
        /* Test real writability so read-only .exfat mounts are detected accurately */
        char tpath[300];
        snprintf(tpath, sizeof(tpath), "%s/.np_rw_test", mdir);
        FILE *tf = fopen(tpath, "wb");
        int rw = 0;
        if (tf) {
            fclose(tf);
            unlink(tpath);
            rw = 1;
        }
        char rbuf[320];
        snprintf(rbuf, sizeof(rbuf), "OK|%s|%s\n", mdir, rw ? "RW" : "RO");
        send_reply(cfd, rbuf);
        return;
    }

    if (strncmp(buf, "SELF_UPDATE_WRITE|", 18) == 0) {
        char *dst = buf + 18;
        char *ls = strchr(dst, '|');
        if (!ls) { send_reply(cfd, "ERR BAD_ARGS\n"); return; }
        *ls++ = '\0';
        size_t total_len = (size_t)strtoull(ls, NULL, 10);
        size_t dlen = strlen(dst);
        int valid_dst = (dst[0] == '/' && !strstr(dst, "..") &&
                         ((dlen > 10 && strcmp(dst + dlen - 10, "/eboot.bin") == 0) ||
                          (dlen > 26 && strcmp(dst + dlen - 26, "/assets/np_bgft_helper.elf") == 0)));
        if (!valid_dst || total_len < 4096 || total_len > 16u * 1024u * 1024u) {
            send_reply(cfd, "ERR BAD_ARGS\n");
            return;
        }
        struct timeval tv30 = { 30, 0 };
        (void)setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv30, sizeof(tv30));
        char tmp_dst[320];
        snprintf(tmp_dst, sizeof(tmp_dst), "%s.new", dst);
        FILE *out = fopen(tmp_dst, "wb");
        if (!out) { send_reply(cfd, "ERR OPEN\n"); return; }
        size_t written = 0;
        if (got > hdr_consumed) {
            size_t init_n = got - hdr_consumed;
            if (init_n > total_len) init_n = total_len;
            if (fwrite(buf + hdr_consumed, 1, init_n, out) == init_n) written += init_n;
        }
        uint8_t chunk[16384];
        while (written < total_len) {
            size_t want = total_len - written;
            if (want > sizeof(chunk)) want = sizeof(chunk);
            ssize_t rn = recv(cfd, chunk, want, 0);
            if (rn <= 0) break;
            if (fwrite(chunk, 1, (size_t)rn, out) != (size_t)rn) break;
            written += (size_t)rn;
        }
        fclose(out);
        if (written == total_len) {
            chmod(tmp_dst, 0755);
            if (rename(tmp_dst, dst) == 0) {
                log_line("SELF_UPDATE_WRITE OK");
                send_reply(cfd, "OK\n");
                return;
            }
        }
        unlink(tmp_dst);
        send_reply(cfd, "ERR WRITE\n");
        return;
    }

    if (strncmp(buf, "SELF_UPDATE_COPY|", 17) == 0) {
        char *src = buf + 17;
        char *dst = strchr(src, '|');
        if (!dst) { send_reply(cfd, "ERR BAD_ARGS\n"); return; }
        *dst++ = '\0';
        if (strncmp(src, "/data/nextport/", 15) != 0 || strstr(src, "..") || strstr(dst, "..")) {
            send_reply(cfd, "ERR BAD_PATH\n");
            return;
        }
        size_t dlen = strlen(dst);
        int valid_dst = ((dlen > 10 && strcmp(dst + dlen - 10, "/eboot.bin") == 0) ||
                         (dlen > 26 && strcmp(dst + dlen - 26, "/assets/np_bgft_helper.elf") == 0));
        if (!valid_dst) { send_reply(cfd, "ERR BAD_DST\n"); return; }
        FILE *fi = fopen(src, "rb");
        if (!fi) { send_reply(cfd, "ERR OPEN_SRC\n"); return; }
        char tmpdst[320];
        snprintf(tmpdst, sizeof(tmpdst), "%s.tmp", dst);
        FILE *fo = fopen(tmpdst, "wb");
        if (!fo) { fclose(fi); send_reply(cfd, "ERR OPEN_DST\n"); return; }
        char cbuf[32768];
        size_t rn;
        int werr = 0;
        while ((rn = fread(cbuf, 1, sizeof(cbuf), fi)) > 0) {
            if (fwrite(cbuf, 1, rn, fo) != rn) { werr = 1; break; }
        }
        fclose(fi);
        if (fflush(fo) != 0) werr = 1;
        fclose(fo);
        if (werr) {
            unlink(tmpdst);
            send_reply(cfd, "ERR WRITE\n");
            return;
        }
        chmod(tmpdst, 0755);
        if (rename(tmpdst, dst) != 0) {
            unlink(tmpdst);
            send_reply(cfd, "ERR RENAME\n");
            return;
        }
        chmod(dst, 0755);
        unlink(src);
        send_reply(cfd, "OK COPIED\n");
        return;
    }

    if (strncmp(buf, "LAUNCH_EXIT|", 12) == 0) {
        if (!g_fn_lnc_launch) {
            send_reply(cfd, "ERR NO_LNC\n");
            return;
        }
        char tid[32];
        strncpy(tid, buf + 12, sizeof(tid) - 1);
        tid[sizeof(tid) - 1] = '\0';
        int32_t uid = 0x10000000;
        if (g_fn_user_fg) {
            int32_t fg = 0;
            if (g_fn_user_fg(&fg) == 0 && fg != 0) uid = fg;
        }
        /* Reply OK and half-close immediately so tcp_send_recv returns and Store calls _exit(0) */
        send_reply(cfd, "OK\n");
        shutdown(cfd, SHUT_WR);
        NpLncAppParam param;
        memset(&param, 0, sizeof(param));
        param.size = sizeof(param);
        param.user_id = uid;
        const char *empty_argv[] = { NULL };
        char lbuf[160];
        for (int attempt = 0; attempt < 6; attempt++) {
            usleep(attempt == 0 ? 1100000 : 500000);
            int rc = g_fn_lnc_launch(tid, empty_argv, &param);
            snprintf(lbuf, sizeof(lbuf), "LAUNCH_EXIT try=%d tid=%s uid=0x%08x rc=0x%08x",
                     attempt + 1, tid, (unsigned)uid, (unsigned)rc);
            log_line(lbuf);
            if (rc >= 0) break;
            if ((uint32_t)rc != 0x80940010u && (uint32_t)rc != 0x8094000cu) break;
        }
        return;
    }

    if (strncmp(buf, "LAUNCH|", 7) == 0) {
        if (!g_fn_lnc_launch) {
            send_reply(cfd, "ERR NO_LNC\n");
            return;
        }
        const char *tid = buf + 7;
        int32_t uid = 0x10000000;
        if (g_fn_user_fg) {
            int32_t fg = 0;
            if (g_fn_user_fg(&fg) == 0 && fg != 0) uid = fg;
        }
        NpLncAppParam param;
        memset(&param, 0, sizeof(param));
        param.size = sizeof(param);
        param.user_id = uid;
        const char *empty_argv[] = { NULL };
        int rc = g_fn_lnc_launch(tid, empty_argv, &param);
        char lbuf[160];
        snprintf(lbuf, sizeof(lbuf), "LAUNCH tid=%s uid=0x%08x rc=0x%08x", tid, (unsigned)uid, (unsigned)rc);
        log_line(lbuf);
        char rbuf[64];
        if (rc >= 0) snprintf(rbuf, sizeof(rbuf), "OK 0x%08x\n", (unsigned)rc);
        else snprintf(rbuf, sizeof(rbuf), "ERR 0x%08x\n", (unsigned)rc);
        send_reply(cfd, rbuf);
        return;
    }

    if (strncmp(buf, "STATUS|", 7) == 0) {
        if (!g_fn_install_status) {
            send_reply(cfd, "ERR NO_STATUS\n");
            return;
        }
        const char *cid = buf + 7;
        NpInstallStatus st;
        memset(&st, 0, sizeof(st));
        int rc = g_fn_install_status(cid, &st);
        if (rc == 0 && st.total > 0) {
            char rbuf[160];
            snprintf(rbuf, sizeof(rbuf), "OK %llu %llu %u %s\n",
                     (unsigned long long)st.downloaded,
                     (unsigned long long)st.total,
                     (unsigned)st.remain_time,
                     st.status[0] ? st.status : "active");
            send_reply(cfd, rbuf);
        } else {
            send_reply(cfd, "NONE\n");
        }
        return;
    }

    if (strncmp(buf, "EXISTS|", 7) == 0) {
        if (!g_fn_exists) {
            send_reply(cfd, "ERR NO_APPINST\n");
            return;
        }
        const char *tid = buf + 7;
        int exists = 0;
        int rc = g_fn_exists(tid, &exists);
        char rbuf[64];
        if (rc == 0) {
            snprintf(rbuf, sizeof(rbuf), "OK %d\n", exists ? 1 : 0);
        } else {
            snprintf(rbuf, sizeof(rbuf), "ERR 0x%08x\n", (unsigned)rc);
        }
        send_reply(cfd, rbuf);
        return;
    }

    send_reply(cfd, "ERR UNKNOWN_CMD\n");
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);

    char sbuf[256];
    snprintf(sbuf, sizeof(sbuf),
             "ENTER pid=%d uid=%u euid=%u sandbox=%d",
             (int)getpid(), (unsigned)getuid(), (unsigned)geteuid(),
             sceKernelIsInSandbox());
    log_line(sbuf);

    int lsock = socket(AF_INET, SOCK_STREAM, 0);
    if (lsock < 0) {
        log_line("ERR socket failed");
        return 1;
    }

    int yes = 1;
    (void)setsockopt(lsock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(NP_HELPER_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (bind(lsock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        log_line("INFO port 12805 already bound, exiting duplicate");
        close(lsock);
        return 0;
    }
    if (listen(lsock, 8) < 0) {
        log_line("ERR listen failed");
        close(lsock);
        return 1;
    }

    (void)load_appinst();
    init_http_proxy();
    snprintf(sbuf, sizeof(sbuf), "LISTEN 127.0.0.1:%d READY", NP_HELPER_PORT);
    log_line(sbuf);

    for (;;) {
        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        int cfd = accept(lsock, (struct sockaddr *)&cli, &clen);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            usleep(50000);
            continue;
        }
        handle_client(cfd);
        close(cfd);
    }

    close(lsock);
    return 0;
}
