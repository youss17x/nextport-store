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
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <psa/crypto.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/platform_time.h>
#include <mbedtls/ssl.h>

#define NP_HELPER_PORT       12824
#define NP_HELPER_PROXY_PORT 12825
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

typedef int (*fn_app_inst_init_t)(void);
typedef int (*fn_app_exists_t)(const char *title_id, int *exists);
typedef int (*fn_app_install_pkg_t)(const char *pkg_path, int reserved);
typedef int (*fn_install_by_pkg_t)(NpBgftMetaInfo *meta,
                                   NpAppInstallPkgInfo *pkg_info,
                                   NpPlayGoInfo *playgo);

static fn_app_inst_init_t   g_fn_init = NULL;
static fn_app_exists_t      g_fn_exists = NULL;
static fn_app_install_pkg_t g_fn_install_pkg = NULL;
static fn_install_by_pkg_t  g_fn_install_by_pkg = NULL;
static NpPlayGoInfo         g_playgo_info;

static void log_line(const char *msg) {
    mkdir("/data/nextport", 0777);
    FILE *f = fopen(NP_HELPER_LOG, "ab");
    if (!f) return;
    fprintf(f, "%s\n", msg);
    fclose(f);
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
        g_fn_install_by_pkg = (fn_install_by_pkg_t)dlsym(h, "sceAppInstUtilInstallByPackage");
        snprintf(lbuf, sizeof(lbuf),
                 "DLSYM init=%p exists=%p pkg=%p bypkg=%p",
                 (void *)g_fn_init, (void *)g_fn_exists,
                 (void *)g_fn_install_pkg, (void *)g_fn_install_by_pkg);
        log_line(lbuf);

        if (g_fn_init) {
            init_rc = g_fn_init();
            snprintf(lbuf, sizeof(lbuf), "INIT sceAppInstUtilInitialize rc=0x%08x", (unsigned)init_rc);
            log_line(lbuf);
        }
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
    uint64_t total_size;
} ProxySlot;

static ProxySlot       g_proxy_slots[NP_PROXY_SLOTS];
static int             g_proxy_next = 0;
static pthread_mutex_t g_proxy_lock = PTHREAD_MUTEX_INITIALIZER;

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

static int connect_tcp(const char *host, int port) {
    char port_s[16];
    snprintf(port_s, sizeof(port_s), "%d", port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port_s, &hints, &res) != 0 || !res) return -1;

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) { freeaddrinfo(res); return -1; }

    struct timeval tv = { 25, 0 };
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int one = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    int rcvbuf = 512 * 1024;
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

    if (connect(fd, res->ai_addr, res->ai_addrlen) < 0) {
        close(fd);
        freeaddrinfo(res);
        return -1;
    }
    freeaddrinfo(res);
    return fd;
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

    char host[256];
    int port = 443;
    const char *path = "/";
    if (parse_https_url(cdn_url, host, sizeof(host), &port, &path) != 0) {
        log_line("PROXY_ERR bad_url");
        free(cdn_url);
        close(csock);
        return NULL;
    }

    int ufd = connect_tcp(host, port);
    if (ufd < 0) {
        log_line("PROXY_ERR tcp_connect");
        free(cdn_url);
        close(csock);
        return NULL;
    }

    mbedtls_ssl_context ssl;
    mbedtls_ssl_init(&ssl);
    if (mbedtls_ssl_setup(&ssl, &g_ssl_conf) != 0 ||
        mbedtls_ssl_set_hostname(&ssl, host) != 0) {
        mbedtls_ssl_free(&ssl);
        close(ufd);
        free(cdn_url);
        close(csock);
        return NULL;
    }
    mbedtls_ssl_set_bio(&ssl, &ufd, tls_bio_send, tls_bio_recv, NULL);

    int hs_rc = 0;
    while ((hs_rc = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (hs_rc != MBEDTLS_ERR_SSL_WANT_READ && hs_rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
            char eb[96];
            snprintf(eb, sizeof(eb), "PROXY_ERR tls_hs=-0x%04x", (unsigned)(-hs_rc));
            log_line(eb);
            mbedtls_ssl_free(&ssl);
            close(ufd);
            free(cdn_url);
            close(csock);
            return NULL;
        }
    }

    char *up_req = (char *)malloc(3072);
    if (!up_req) {
        mbedtls_ssl_free(&ssl);
        close(ufd);
        free(cdn_url);
        close(csock);
        return NULL;
    }
    int ulen;
    if (has_range) {
        ulen = snprintf(up_req, 3072,
                        "GET %s HTTP/1.1\r\n"
                        "Host: %s\r\n"
                        "User-Agent: NextPortStore/1.0\r\n"
                        "Range: %s\r\n"
                        "Connection: close\r\n\r\n",
                        path, host, range_hdr);
    } else {
        ulen = snprintf(up_req, 3072,
                        "GET %s HTTP/1.1\r\n"
                        "Host: %s\r\n"
                        "User-Agent: NextPortStore/1.0\r\n"
                        "Connection: close\r\n\r\n",
                        path, host);
    }
    free(cdn_url);

    int woff = 0;
    while (woff < ulen) {
        int wn = mbedtls_ssl_write(&ssl, (const unsigned char *)up_req + woff, (size_t)(ulen - woff));
        if (wn == MBEDTLS_ERR_SSL_WANT_READ || wn == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (wn <= 0) { woff = -1; break; }
        woff += wn;
    }
    free(up_req);
    if (woff < 0) {
        mbedtls_ssl_free(&ssl);
        close(ufd);
        close(csock);
        return NULL;
    }

    /* Read upstream HTTP response headers until \r\n\r\n */
    size_t bsz = 64 * 1024;
    uint8_t *buf = (uint8_t *)malloc(bsz);
    if (!buf) {
        mbedtls_ssl_free(&ssl);
        close(ufd);
        close(csock);
        return NULL;
    }

    size_t hgot = 0;
    char *hdr_end = NULL;
    while (hgot + 1 < 8192) {
        int rn = mbedtls_ssl_read(&ssl, buf + hgot, 8192 - 1 - hgot);
        if (rn == MBEDTLS_ERR_SSL_WANT_READ || rn == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (rn <= 0) break;
        hgot += (size_t)rn;
        buf[hgot] = '\0';
        hdr_end = strstr((char *)buf, "\r\n\r\n");
        if (hdr_end) break;
    }

    int status = 0;
    if (hdr_end) {
        const char *sp = strchr((char *)buf, ' ');
        if (sp) status = atoi(sp + 1);
    }
    if (!hdr_end || status < 200 || status >= 300) {
        char eb[96];
        snprintf(eb, sizeof(eb), "PROXY_ERR up_status=%d hgot=%zu", status, hgot);
        log_line(eb);
        free(buf);
        mbedtls_ssl_free(&ssl);
        close(ufd);
        close(csock);
        return NULL;
    }

    int sndbuf = 1024 * 1024;
    (void)setsockopt(csock, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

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
    if (!broken) {
        size_t body_off = (size_t)((hdr_end + 4) - (char *)buf);
        if (hgot > body_off) {
            if (send_all_fd(csock, buf + body_off, hgot - body_off) != 0) broken = 1;
        }
    }
    while (!broken) {
        int rn = mbedtls_ssl_read(&ssl, buf, bsz);
        if (rn == MBEDTLS_ERR_SSL_WANT_READ || rn == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (rn <= 0) break;
        if (send_all_fd(csock, buf, (size_t)rn) != 0) { broken = 1; break; }
    }

    free(buf);
    mbedtls_ssl_free(&ssl);
    close(ufd);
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
    const char *fmts[2] = {
        "/user/appmeta/%s/param.json",
        "/system_data/priv/appmeta/%s/param.json"
    };
    char path[256];
    char pbuf[4096];
    for (int i = 0; i < 2; i++) {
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
} WatchPatchJob;

static void *watch_patch_thread(void *arg) {
    WatchPatchJob *job = (WatchPatchJob *)arg;
    /* Wait up to 45 minutes (675 * 4s) for Base PKG to finish installing, then auto-queue the delta patch.
     * Runs inside this independent background daemon, so it keeps working even if NextPort Store is closed! */
    for (int tries = 0; tries < 675; tries++) {
        sleep(4);
        char cur_ver[32] = {0};
        if (!helper_read_ver(job->tid, cur_ver, sizeof(cur_ver))) {
            continue;
        }
        if (job->patch_ver[0] && helper_cmp_ver(cur_ver, job->patch_ver) >= 0) {
            break; /* Already updated */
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
        if (rc == 0) {
            break; /* Patch accepted by BGFT! */
        }
    }
    free(job);
    return NULL;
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

    char *nl = strpbrk(buf, "\r\n");
    if (nl) *nl = '\0';

    if (strcmp(buf, "PING") == 0) {
        send_reply(cfd, "PONG\n");
        return;
    }

    if (strncmp(buf, "JAILBREAK|", 10) == 0) {
        pid_t target_pid = (pid_t)strtol(buf + 10, NULL, 10);
        if (target_pid <= 0) {
            send_reply(cfd, "ERR BAD_PID\n");
            return;
        }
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

        char lbuf[320];
        snprintf(lbuf, sizeof(lbuf), "URL rc=0x%08x title=%.200s",
                 (unsigned)rc, title);
        log_line(lbuf);

        char rbuf[64];
        if (rc == 0) {
            snprintf(rbuf, sizeof(rbuf), "OK 0x%08x\n", (unsigned)rc);
        } else {
            snprintf(rbuf, sizeof(rbuf), "ERR 0x%08x\n", (unsigned)rc);
        }
        send_reply(cfd, rbuf);
        return;
    }

    if (strncmp(buf, "PKG|", 4) == 0) {
        if (!g_fn_install_pkg) {
            send_reply(cfd, "ERR NO_APPINST\n");
            return;
        }
        const char *path = buf + 4;
        int rc = g_fn_install_pkg(path, 0);

        char lbuf[512];
        snprintf(lbuf, sizeof(lbuf), "PKG rc=0x%08x path=%.320s", (unsigned)rc, path);
        log_line(lbuf);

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
        char *p = buf + 10;
        char *sep = strchr(p, '|');
        if (!sep || !sep[1]) {
            send_reply(cfd, "ERR BAD_ARGS\n");
            return;
        }
        *sep = '\0';
        uint64_t sz = strtoull(p, NULL, 10);
        const char *cdn = sep + 1;
        pthread_mutex_lock(&g_proxy_lock);
        int slot = g_proxy_next % NP_PROXY_SLOTS;
        g_proxy_next++;
        strncpy(g_proxy_slots[slot].cdn_url, cdn, sizeof(g_proxy_slots[slot].cdn_url) - 1);
        g_proxy_slots[slot].cdn_url[sizeof(g_proxy_slots[slot].cdn_url) - 1] = '\0';
        g_proxy_slots[slot].total_size = sz;
        pthread_mutex_unlock(&g_proxy_lock);

        char lbuf[128];
        snprintf(lbuf, sizeof(lbuf), "PROXY_ADD slot=%d size=%llu", slot, (unsigned long long)sz);
        log_line(lbuf);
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
        /* Format: WATCH_PATCH|<tid>|<patch_ver>|<url>|<title>|<icon> */
        char *p = buf + 12;
        char *f1 = strchr(p, '|');
        char *f2 = f1 ? strchr(f1 + 1, '|') : NULL;
        char *f3 = f2 ? strchr(f2 + 1, '|') : NULL;
        char *f4 = f3 ? strchr(f3 + 1, '|') : NULL;
        if (!f1 || !f2 || !f3) {
            free(job);
            send_reply(cfd, "ERR BAD_ARGS\n");
            return;
        }
        *f1 = '\0'; *f2 = '\0'; *f3 = '\0';
        if (f4) *f4 = '\0';
        strncpy(job->tid, p, sizeof(job->tid) - 1);
        strncpy(job->patch_ver, f1 + 1, sizeof(job->patch_ver) - 1);
        strncpy(job->url, f2 + 1, sizeof(job->url) - 1);
        strncpy(job->title, f3 + 1, sizeof(job->title) - 1);
        if (f4) strncpy(job->icon, f4 + 1, sizeof(job->icon) - 1);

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
