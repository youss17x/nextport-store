/*
 * NextPort Store BGFT Helper Payload (PS5 / elfldr port 9021)
 * Runs outside the PS5 sandbox with jailbreak privileges from elfldr,
 * listens on 127.0.0.1:12805, and executes libSceAppInstUtil / BGFT calls
 * on behalf of NextPort Store's sandboxed eboot.bin.
 */
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <ps5/kernel.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#define NP_HELPER_PORT 12812
#define NP_HELPER_LOG  "/data/nextport/bgft_helper.log"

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
