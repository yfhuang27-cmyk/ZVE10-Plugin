#define _GNU_SOURCE
#include "zvp_runtime.h"
#include "zvp_i18n.h"
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

__asm__(".symver dlsym, dlsym@GLIBC_2.4");

#define ZVP_FTP_QUEUE_CAP    512u
#define ZVP_FTP_KNOWN_MAX    ZVP_SHARE_MAX_MEDIA
#define ZVP_FTP_RA_BUF_SZ    (512u * 1024u)
#define ZVP_FTP_RA_BUF_FB_SZ (256u * 1024u)
#define ZVP_FTP_SNDBUF_SZ    (1024 * 1024)
#define ZVP_FTP_STACK_SZ     (256u * 1024u)
#define CURL_READFUNC_ABORT  0x10000000u

typedef void CURL;
typedef struct curl_easyoption_compat {
    const char *name;
    int id;
    int type;
    unsigned int flags;
} curl_easyoption_compat_t;

typedef size_t (*curl_read_cb_t)(char *buffer, size_t size, size_t nitems, void *userdata);
typedef int (*fn_curl_global_init_t)(long flags);
typedef CURL *(*fn_curl_easy_init_t)(void);
typedef int (*fn_curl_easy_setopt_t)(CURL *curl, int option, ...);
typedef int (*fn_curl_easy_perform_t)(CURL *curl);
typedef const char *(*fn_curl_easy_strerror_t)(int code);
typedef void (*fn_curl_easy_cleanup_t)(CURL *curl);
typedef const char *(*fn_curl_version_t)(void);
typedef const curl_easyoption_compat_t *(*fn_curl_opt_by_name_t)(const char *name);

typedef int (*fn_pt_create_t)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
typedef int (*fn_pt_join_t)(pthread_t, void **);
typedef int (*fn_pt_attr_init_t)(pthread_attr_t *);
typedef int (*fn_pt_attr_setstack_t)(pthread_attr_t *, size_t);
typedef int (*fn_pt_attr_destroy_t)(pthread_attr_t *);
typedef int (*fn_setsockopt_t)(int, int, int, const void *, socklen_t);
typedef int (*curl_sockopt_cb_t)(void *clientp, int curlfd, int purpose);

typedef struct ftp_read_state {
    zvp_share_ctx_t *ctx;
    int              fh;
    uint8_t         *ra_buf;
    size_t           ra_cap;
    size_t           ra_pos;
    size_t           ra_len;
    bool             eof;
    /* 双缓冲异步预读状态（仅 file_size >= 1MB 且线程创建成功时启用） */
    bool             pp_active;
    uint8_t         *pp_buf[2];
    size_t           pp_cap;
    size_t           pp_len[2];
    size_t           pp_pos;
    int              pp_idx;
    bool             pp_ready[2];
    uint64_t         pp_read_ms;
    bool             pp_eof;
    bool             pp_stop;
    int              pp_err;
    pthread_mutex_t  pp_lock;
    pthread_cond_t   pp_cond;
    pthread_t        pp_tid;
    uint64_t         total_size;
    uint64_t         sent_bytes;
    uint64_t         start_ms;
    uint64_t         last_ui_ms;
} ftp_read_state_t;

static pthread_mutex_t s_ftp_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t       s_ftp_tid;
static bool            s_ftp_running = false;
static bool            s_prefer_pasv = true;
static volatile bool   s_ftp_stop = false;
static zvp_share_ctx_t *s_ftp_ctx = NULL;

static zvp_share_media_item_t *s_queue = NULL;
static uint32_t s_q_head = 0u;
static uint32_t s_q_tail = 0u;
static uint32_t s_q_count = 0u;

/* 记录自动边拍边推已见过的文件、以及本次会话已上传成功的文件（动态扩容，支持 >512 张卡） */
static char (*s_seen_paths)[96] = NULL;
static uint32_t s_seen_count = 0u;
static uint32_t s_seen_cap = 0u;
static char (*s_sent_paths)[96] = NULL;
static uint32_t s_sent_count = 0u;
static uint32_t s_sent_cap = 0u;
static zvp_share_media_vec_t s_scan_vec = { NULL, 0u, 0u };

static void                 *s_curl_dl = NULL;
static bool                  s_curl_inited = false;
static CURL                 *s_curl_handle = NULL;
static char                  s_curl_last_url[128];
static char                  s_curl_last_user[48];
static char                  s_curl_last_pass[48];
static bool                  s_curl_last_epsv = true;
static uint8_t              *s_ftp_ra_buf = NULL;
static uint8_t              *s_ftp_ra_buf2 = NULL;
static uint32_t              s_ftp_ra_cap = 0u;
static fn_setsockopt_t       s_ftp_fn_sso = NULL;
static volatile int          s_ftp_sndbuf_ok = 0;
static fn_curl_global_init_t s_curl_global_init = NULL;
static fn_curl_easy_init_t   s_curl_easy_init = NULL;
static fn_curl_easy_setopt_t s_curl_easy_setopt = NULL;
static fn_curl_easy_perform_t s_curl_easy_perform = NULL;
static fn_curl_easy_strerror_t s_curl_easy_strerror = NULL;
static fn_curl_easy_cleanup_t s_curl_easy_cleanup = NULL;
static fn_curl_version_t     s_curl_version = NULL;
static fn_curl_opt_by_name_t s_curl_opt_by_name = NULL;

static void *resolve_curl_sym(const char *name)
{
    void *sym = dlsym(RTLD_DEFAULT, name);
    if (!sym && s_curl_dl) {
        sym = dlsym(s_curl_dl, name);
    }
    return sym;
}

static bool ensure_curl_loaded(void)
{
    if (s_curl_easy_init && s_curl_easy_setopt && s_curl_easy_perform && s_curl_easy_cleanup) {
        return true;
    }
    if (!s_curl_dl) {
        s_curl_dl = dlopen("/usr/lib/libcurl.so.4", RTLD_LAZY);
        if (!s_curl_dl) {
            s_curl_dl = dlopen("libcurl.so.4", RTLD_LAZY);
        }
    }
    s_curl_global_init  = (fn_curl_global_init_t)resolve_curl_sym("curl_global_init");
    s_curl_easy_init    = (fn_curl_easy_init_t)resolve_curl_sym("curl_easy_init");
    s_curl_easy_setopt  = (fn_curl_easy_setopt_t)resolve_curl_sym("curl_easy_setopt");
    s_curl_easy_perform = (fn_curl_easy_perform_t)resolve_curl_sym("curl_easy_perform");
    s_curl_easy_strerror = (fn_curl_easy_strerror_t)resolve_curl_sym("curl_easy_strerror");
    s_curl_easy_cleanup = (fn_curl_easy_cleanup_t)resolve_curl_sym("curl_easy_cleanup");
    s_curl_version      = (fn_curl_version_t)resolve_curl_sym("curl_version");
    s_curl_opt_by_name  = (fn_curl_opt_by_name_t)resolve_curl_sym("curl_easy_option_by_name");
    if (!s_ftp_fn_sso) {
        s_ftp_fn_sso = (fn_setsockopt_t)dlsym(RTLD_DEFAULT, "setsockopt");
    }

    if (!s_curl_easy_init || !s_curl_easy_setopt || !s_curl_easy_perform || !s_curl_easy_cleanup) {
        zvp_logf("[share] ftp: failed to resolve libcurl symbols (dl=%p err=%s)",
                 s_curl_dl, dlerror() ? dlerror() : "none");
        return false;
    }
    if (!s_curl_inited && s_curl_global_init) {
        (void)s_curl_global_init(3L); /* CURL_GLOBAL_ALL */
        s_curl_inited = true;
    }
    if (s_curl_version) {
        zvp_logf("[share] ftp: libcurl ready: %s", s_curl_version());
    }
    return true;
}

static int resolve_curl_opt(const char *name, int fallback_id)
{
    if (s_curl_opt_by_name && name) {
        const curl_easyoption_compat_t *opt = s_curl_opt_by_name(name);
        if (opt && opt->id > 0) {
            return opt->id;
        }
    }
    return fallback_id;
}

static bool list_contains_path(char (*arr)[96], uint32_t cnt, const char *path)
{
    for (uint32_t i = 0u; i < cnt; ++i) {
        if (strcmp(arr[i], path) == 0) return true;
    }
    return false;
}

static void list_add_path(char (**arr)[96], uint32_t *cnt, uint32_t *cap, const char *path)
{
    if (!arr || !cnt || !cap || !path || !path[0]) return;
    if (*arr && list_contains_path(*arr, *cnt, path)) return;
    if (*cnt >= *cap) {
        if (*cap < ZVP_FTP_KNOWN_MAX) {
            uint32_t next_cap = (*cap == 0u) ? 256u : (*cap * 2u);
            if (next_cap > ZVP_FTP_KNOWN_MAX) next_cap = ZVP_FTP_KNOWN_MAX;
            char (*grown)[96] = (char (*)[96])realloc(*arr, (size_t)next_cap * 96u);
            if (!grown) return;
            *arr = grown;
            *cap = next_cap;
        } else {
            /* 达到上限时环形覆盖最早记录 */
            memmove((*arr)[0], (*arr)[1], (ZVP_FTP_KNOWN_MAX - 1u) * 96u);
            snprintf((*arr)[ZVP_FTP_KNOWN_MAX - 1u], 96u, "%s", path);
            return;
        }
    }
    snprintf((*arr)[*cnt], 96u, "%s", path);
    (*cnt)++;
}

static bool queue_contains_locked(const char *path)
{
    for (uint32_t i = 0u; i < s_q_count; ++i) {
        uint32_t idx = (s_q_head + i) % ZVP_FTP_QUEUE_CAP;
        if (strcmp(s_queue[idx].path, path) == 0) return true;
    }
    return false;
}

static int queue_push_locked(const zvp_share_media_item_t *item)
{
    if (!s_queue || !item || !item->path[0]) return -1;
    if (queue_contains_locked(item->path)) return 0;
    if (s_q_count >= ZVP_FTP_QUEUE_CAP) return -ENOSPC;
    s_queue[s_q_tail] = *item;
    s_q_tail = (s_q_tail + 1u) % ZVP_FTP_QUEUE_CAP;
    s_q_count++;
    if (s_ftp_ctx) {
        s_ftp_ctx->ftp_queued = s_q_count;
    }
    return 1;
}

static bool queue_pop_locked(zvp_share_media_item_t *out_item)
{
    if (!s_queue || s_q_count == 0u) return false;
    *out_item = s_queue[s_q_head];
    s_q_head = (s_q_head + 1u) % ZVP_FTP_QUEUE_CAP;
    s_q_count--;
    if (s_ftp_ctx) {
        s_ftp_ctx->ftp_queued = s_q_count;
    }
    return true;
}

static void *ftp_pp_producer(void *arg)
{
    ftp_read_state_t *st = (ftp_read_state_t *)arg;
    int idx = 0;
    while (1) {
        pthread_mutex_lock(&st->pp_lock);
        while (st->pp_ready[idx] && !st->pp_stop && !s_ftp_stop) {
            pthread_cond_wait(&st->pp_cond, &st->pp_lock);
        }
        if (st->pp_stop || s_ftp_stop || st->pp_eof) {
            st->pp_eof = true;
            pthread_cond_broadcast(&st->pp_cond);
            pthread_mutex_unlock(&st->pp_lock);
            break;
        }
        pthread_mutex_unlock(&st->pp_lock);

        uint64_t tr0 = zvp_monotonic_ms();
        int rn = st->ctx->ops.read_ro(st->fh, st->pp_buf[idx], (uint32_t)st->pp_cap);
        uint64_t tr1 = zvp_monotonic_ms();

        pthread_mutex_lock(&st->pp_lock);
        st->pp_read_ms += (tr1 - tr0);
        if (rn < 0) {
            st->pp_err = rn;
            st->pp_eof = true;
            pthread_cond_broadcast(&st->pp_cond);
            pthread_mutex_unlock(&st->pp_lock);
            break;
        }
        if (rn == 0) {
            st->pp_eof = true;
            pthread_cond_broadcast(&st->pp_cond);
            pthread_mutex_unlock(&st->pp_lock);
            break;
        }
        st->pp_len[idx] = (size_t)rn;
        st->pp_ready[idx] = true;
        pthread_cond_broadcast(&st->pp_cond);
        pthread_mutex_unlock(&st->pp_lock);
        idx ^= 1;
    }
    return NULL;
}

static size_t ftp_read_callback(char *buffer, size_t size, size_t nitems, void *userdata)
{
    ftp_read_state_t *st = (ftp_read_state_t *)userdata;
    if (!st || !st->ctx || !st->ctx->ops.read_ro || s_ftp_stop) {
        return CURL_READFUNC_ABORT;
    }
    size_t max_bytes = size * nitems;
    if (max_bytes == 0u) return 0u;

    size_t copied = 0u;
    if (st->pp_active) {
        while (copied < max_bytes) {
            int idx = st->pp_idx;
            pthread_mutex_lock(&st->pp_lock);
            while (!st->pp_ready[idx] && !st->pp_eof && !st->pp_stop && !s_ftp_stop) {
                pthread_cond_wait(&st->pp_cond, &st->pp_lock);
            }
            if (!st->pp_ready[idx]) {
                int err = st->pp_err;
                pthread_mutex_unlock(&st->pp_lock);
                if (err < 0 || s_ftp_stop) return CURL_READFUNC_ABORT;
                break;
            }
            size_t len = st->pp_len[idx];
            pthread_mutex_unlock(&st->pp_lock);

            size_t avail = len - st->pp_pos;
            size_t take = max_bytes - copied;
            if (take > avail) take = avail;
            memcpy(buffer + copied, st->pp_buf[idx] + st->pp_pos, take);
            st->pp_pos += take;
            copied += take;
            if (st->pp_pos >= len) {
                st->pp_pos = 0u;
                pthread_mutex_lock(&st->pp_lock);
                st->pp_ready[idx] = false;
                pthread_cond_broadcast(&st->pp_cond);
                pthread_mutex_unlock(&st->pp_lock);
                st->pp_idx = idx ^ 1;
            }
        }
    } else if (st->ra_buf && st->ra_cap > 0u) {
        while (copied < max_bytes) {
            if (st->ra_pos < st->ra_len) {
                size_t avail = st->ra_len - st->ra_pos;
                size_t take = max_bytes - copied;
                if (take > avail) take = avail;
                memcpy(buffer + copied, st->ra_buf + st->ra_pos, take);
                st->ra_pos += take;
                copied += take;
                continue;
            }
            if (st->eof) break;
            int rn = st->ctx->ops.read_ro(st->fh, st->ra_buf, (uint32_t)st->ra_cap);
            if (rn < 0) {
                return CURL_READFUNC_ABORT;
            }
            if (rn == 0) {
                st->eof = true;
                break;
            }
            st->ra_pos = 0u;
            st->ra_len = (size_t)rn;
        }
    } else {
        if (max_bytes > 65536u) max_bytes = 65536u;
        int rn = st->ctx->ops.read_ro(st->fh, buffer, (uint32_t)max_bytes);
        if (rn < 0) return CURL_READFUNC_ABORT;
        copied = (size_t)rn;
    }

    if (copied == 0u) return 0u;
    st->sent_bytes += (uint64_t)copied;

    uint64_t now = zvp_monotonic_ms();
    if (now - st->last_ui_ms >= 250u || st->sent_bytes >= st->total_size) {
        st->last_ui_ms = now;
        st->ctx->ftp_cur_sent_bytes = st->sent_bytes;
        uint64_t elapsed = (now > st->start_ms) ? (now - st->start_ms) : 1u;
        uint32_t kbps = (uint32_t)((st->sent_bytes * 1000u) / (elapsed * 1024u));
        st->ctx->ftp_last_kbps = kbps;
        uint32_t pct = (st->total_size > 0u)
            ? (uint32_t)((st->sent_bytes * 100u) / st->total_size) : 0u;
        if (pct > 100u) pct = 100u;
        snprintf(st->ctx->ftp_status_text, sizeof(st->ctx->ftp_status_text),
                 "%s %u%% (%uKB/s)", st->ctx->ftp_cur_file, (unsigned)pct, (unsigned)kbps);
    }
    return copied;
}

static bool wait_file_size_stable(zvp_share_ctx_t *ctx, const char *path, uint64_t *out_size)
{
    if (!ctx || !ctx->ops.stat_path) return false;
    uint64_t sz1 = 0u, sz2 = 0u;
    if (ctx->ops.stat_path(path, &sz1, NULL) != 0 || sz1 == 0u) return false;
    for (int i = 0; i < 20 && !s_ftp_stop; ++i) {
        usleep(450000);
        if (ctx->ops.stat_path(path, &sz2, NULL) != 0) return false;
        if (sz2 > 0u && sz2 == sz1) {
            if (out_size) *out_size = sz2;
            return true;
        }
        sz1 = sz2;
    }
    return false;
}

static int ftp_sockopt_cb(void *clientp, int curlfd, int purpose)
{
    (void)clientp;
    if (purpose == 0 /* CURLSOCKTYPE_IPCXN */ && curlfd >= 0 && s_ftp_fn_sso) {
        int sndbuf = ZVP_FTP_SNDBUF_SZ;
        if (s_ftp_fn_sso(curlfd, SOL_SOCKET, SO_SNDBUF, &sndbuf, (socklen_t)sizeof(sndbuf)) == 0) {
            __atomic_store_n(&s_ftp_sndbuf_ok, 1, __ATOMIC_RELAXED);
        }
    }
    return 0; /* CURL_SOCKOPT_OK */
}

static void reset_curl_handle(void)
{
    if (s_curl_handle && s_curl_easy_cleanup) {
        s_curl_easy_cleanup(s_curl_handle);
    }
    s_curl_handle = NULL;
    s_curl_last_url[0] = '\0';
    s_curl_last_user[0] = '\0';
    s_curl_last_pass[0] = '\0';
    s_curl_last_epsv = true;
    __atomic_store_n(&s_ftp_sndbuf_ok, 0, __ATOMIC_RELAXED);
}

static CURL *acquire_reusable_curl(const zvp_share_config_t *cfg, bool use_epsv)
{
    bool need_reset = (!s_curl_handle) ||
                      (strcmp(s_curl_last_url, cfg->ftp_url) != 0) ||
                      (strcmp(s_curl_last_user, cfg->ftp_user) != 0) ||
                      (strcmp(s_curl_last_pass, cfg->ftp_pass) != 0) ||
                      (s_curl_last_epsv != use_epsv);
    if (need_reset) {
        reset_curl_handle();
        s_curl_handle = s_curl_easy_init();
        if (!s_curl_handle) return NULL;
        snprintf(s_curl_last_url, sizeof(s_curl_last_url), "%s", cfg->ftp_url);
        snprintf(s_curl_last_user, sizeof(s_curl_last_user), "%s", cfg->ftp_user);
        snprintf(s_curl_last_pass, sizeof(s_curl_last_pass), "%s", cfg->ftp_pass);
        s_curl_last_epsv = use_epsv;
        /* 连接级持久参数仅在重建句柄时配置一次，后续上传直接复用 FTP 控制连接 */
        if (cfg->ftp_user[0]) {
            (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("USERNAME", 10173), s_curl_last_user);
            (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("PASSWORD", 10174), s_curl_last_pass);
        }
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("UPLOAD", 46), 1L);
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("READFUNCTION", 20012), ftp_read_callback);
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("FTP_CREATE_MISSING_DIRS", 110), 1L);
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("FTP_USE_EPSV", 85), use_epsv ? 1L : 0L);
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("NOSIGNAL", 99), 1L);
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("CONNECTTIMEOUT", 78), 8L);
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("LOW_SPEED_LIMIT", 19), 1024L);
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("LOW_SPEED_TIME", 20), 20L);
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("SSL_VERIFYPEER", 64), 0L);
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("SSL_VERIFYHOST", 81), 0L);
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("TCP_NODELAY", 121), 1L);
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("TCP_KEEPALIVE", 213), 1L);
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("BUFFERSIZE", 98), 524288L);
        (void)s_curl_easy_setopt(s_curl_handle, resolve_curl_opt("UPLOAD_BUFFERSIZE", 280), 524288L);
        if (s_ftp_fn_sso && s_curl_opt_by_name) {
            const curl_easyoption_compat_t *so_opt = s_curl_opt_by_name("SOCKOPTFUNCTION");
            if (so_opt && so_opt->id > 0) {
                (void)s_curl_easy_setopt(s_curl_handle, so_opt->id, (curl_sockopt_cb_t)ftp_sockopt_cb);
            }
        }
    }
    return s_curl_handle;
}

static int perform_single_upload(zvp_share_ctx_t *ctx, const zvp_share_media_item_t *item, bool use_epsv)
{
    if (!ctx || !item || !ctx->ops.open_ro || !ctx->ops.close_ro) return -EINVAL;
    if (!ensure_curl_loaded()) return -ENOSYS;

    zvp_share_config_t cfg;
    pthread_mutex_lock(&s_ftp_lock);
    cfg = ctx->cfg;
    pthread_mutex_unlock(&s_ftp_lock);

    char url[320];
    if (zvp_share_build_ftp_url(&cfg, item->name, url, sizeof(url)) != 0) {
        snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text), "%s",
                 ZVP_TR("未配置有效 FTP URL", "Invalid FTP URL", "URL FTP không hợp lệ", "無効なFTP URL", "URL FTP ไม่ถูกต้อง", "URL FTP tidak valid", "未配置有效 FTP URL"));
        return -EINVAL;
    }

    uint64_t file_size = item->size_bytes;
    if (ctx->ops.stat_path) {
        uint64_t st_sz = 0u;
        if (ctx->ops.stat_path(item->path, &st_sz, NULL) == 0 && st_sz > 0u) {
            file_size = st_sz;
        }
    }

    zvp_logf("[share] ftp upload start %s (%lluB) -> %s",
             item->name, (unsigned long long)file_size, url);
    int fh = -1;
    int orc = -1;
    for (int retry = 0; retry < 3 && !s_ftp_stop; ++retry) {
        orc = ctx->ops.open_ro(item->path, &fh);
        if (orc == 0 && fh >= 0) break;
        zvp_logf("[share] ftp open_ro(%s) retry=%d rc=%d", item->path, retry, orc);
        usleep(900000);
    }
    if (orc != 0 || fh < 0) {
        return orc ? orc : -ENOENT;
    }

    CURL *curl = acquire_reusable_curl(&cfg, use_epsv);
    if (!curl) {
        (void)ctx->ops.close_ro(fh);
        return -ENOMEM;
    }

    if (!s_ftp_ra_buf) {
        s_ftp_ra_buf = (uint8_t *)malloc(ZVP_FTP_RA_BUF_SZ);
        if (s_ftp_ra_buf) {
            s_ftp_ra_cap = ZVP_FTP_RA_BUF_SZ;
        } else {
            s_ftp_ra_buf = (uint8_t *)malloc(ZVP_FTP_RA_BUF_FB_SZ);
            s_ftp_ra_cap = s_ftp_ra_buf ? ZVP_FTP_RA_BUF_FB_SZ : 0u;
        }
    }
    if (!s_ftp_ra_buf2 && s_ftp_ra_cap > 0u) {
        s_ftp_ra_buf2 = (uint8_t *)malloc(s_ftp_ra_cap);
        if (!s_ftp_ra_buf2 && s_ftp_ra_cap > ZVP_FTP_RA_BUF_FB_SZ) {
            free(s_ftp_ra_buf);
            s_ftp_ra_buf = (uint8_t *)malloc(ZVP_FTP_RA_BUF_FB_SZ);
            s_ftp_ra_buf2 = (uint8_t *)malloc(ZVP_FTP_RA_BUF_FB_SZ);
            s_ftp_ra_cap = s_ftp_ra_buf ? ZVP_FTP_RA_BUF_FB_SZ : 0u;
        }
    }
    ftp_read_state_t rs;
    memset(&rs, 0, sizeof(rs));
    rs.ctx = ctx;
    rs.fh = fh;
    rs.ra_buf = s_ftp_ra_buf;
    rs.ra_cap = s_ftp_ra_cap;
    rs.total_size = file_size;
    rs.start_ms = zvp_monotonic_ms();
    rs.last_ui_ms = rs.start_ms;

    fn_pt_join_t pp_jn = NULL;
    if (file_size >= (1024u * 1024u) && s_ftp_ra_buf && s_ftp_ra_buf2 && s_ftp_ra_cap > 0u) {
        fn_pt_create_t fn_cr = (fn_pt_create_t)dlsym(RTLD_DEFAULT, "pthread_create");
        pp_jn = (fn_pt_join_t)dlsym(RTLD_DEFAULT, "pthread_join");
        if (fn_cr && pp_jn && pthread_mutex_init(&rs.pp_lock, NULL) == 0) {
            if (pthread_cond_init(&rs.pp_cond, NULL) == 0) {
                rs.pp_buf[0] = s_ftp_ra_buf;
                rs.pp_buf[1] = s_ftp_ra_buf2;
                rs.pp_cap = s_ftp_ra_cap;
                fn_pt_attr_init_t fn_ai = (fn_pt_attr_init_t)dlsym(RTLD_DEFAULT, "pthread_attr_init");
                fn_pt_attr_setstack_t fn_as = (fn_pt_attr_setstack_t)dlsym(RTLD_DEFAULT, "pthread_attr_setstacksize");
                fn_pt_attr_destroy_t fn_ad = (fn_pt_attr_destroy_t)dlsym(RTLD_DEFAULT, "pthread_attr_destroy");
                pthread_attr_t attr;
                bool use_attr = (fn_ai && fn_as && fn_ai(&attr) == 0);
                if (use_attr) (void)fn_as(&attr, 128u * 1024u);
                if (fn_cr(&rs.pp_tid, use_attr ? &attr : NULL, ftp_pp_producer, &rs) == 0) {
                    rs.pp_active = true;
                }
                if (use_attr && fn_ad) (void)fn_ad(&attr);
                if (!rs.pp_active) {
                    pthread_cond_destroy(&rs.pp_cond);
                    pthread_mutex_destroy(&rs.pp_lock);
                }
            } else {
                pthread_mutex_destroy(&rs.pp_lock);
            }
        }
    }

    ctx->ftp_cur_total_bytes = file_size;
    ctx->ftp_cur_sent_bytes = 0u;
    snprintf(ctx->ftp_cur_file, sizeof(ctx->ftp_cur_file), "%s", item->name);
    ctx->ftp_uploading = true;
    snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text),
             ZVP_TR("推送 %s...", "Uploading %s...", "Đang tải %s...", "%s 送信中...", "กำลังส่ง %s...", "Mengunggah %s...", "推送 %s..."), item->name);

    (void)s_curl_easy_setopt(curl, resolve_curl_opt("URL", 10002), url);
    (void)s_curl_easy_setopt(curl, resolve_curl_opt("READDATA", 10009), &rs);
    if (file_size > 0u && file_size <= 0x7FFFFFFFUL) {
        (void)s_curl_easy_setopt(curl, resolve_curl_opt("INFILESIZE", 14), (long)file_size);
    } else {
        (void)s_curl_easy_setopt(curl, resolve_curl_opt("INFILESIZE", 14), -1L);
    }

    int crc = s_curl_easy_perform(curl);
    const char *cerr = (crc != 0 && s_curl_easy_strerror) ? s_curl_easy_strerror(crc) : "";

    if (rs.pp_active) {
        pthread_mutex_lock(&rs.pp_lock);
        rs.pp_stop = true;
        pthread_cond_broadcast(&rs.pp_cond);
        pthread_mutex_unlock(&rs.pp_lock);
        (void)pp_jn(rs.pp_tid, NULL);
        pthread_cond_destroy(&rs.pp_cond);
        pthread_mutex_destroy(&rs.pp_lock);
    }

    (void)ctx->ops.close_ro(fh);

    if (crc == 0) {
        uint64_t dt = zvp_monotonic_ms() - rs.start_ms;
        if (dt == 0u) dt = 1u;
        uint32_t kbps = (uint32_t)((rs.sent_bytes * 1000u) / (dt * 1024u));
        ctx->ftp_last_kbps = kbps;
        zvp_logf("[share] ftp uploaded %s (%lluB in %llums, %uKB/s) [read=%llums pp=%d buf=%uKB snd=%d] -> %s",
                 item->name, (unsigned long long)rs.sent_bytes,
                 (unsigned long long)dt, (unsigned)kbps,
                 (unsigned long long)rs.pp_read_ms, rs.pp_active ? 1 : 0,
                 (unsigned)(s_ftp_ra_cap / 1024u),
                 __atomic_load_n(&s_ftp_sndbuf_ok, __ATOMIC_RELAXED), url);
    } else {
        /* 失败后清理持久句柄，避免脏控制连接影响下一次重试 */
        reset_curl_handle();
        zvp_logf("[share] ftp upload fail %s rc=%d (%s) epsv=%d -> %s",
                 item->name, crc, cerr, use_epsv ? 1 : 0, url);
    }
    return crc;
}

static void seed_baseline_paths(zvp_share_ctx_t *ctx)
{
    if (!ctx || !ctx->ops.scan_dcim) return;
    s_scan_vec.count = 0u;
    if (ctx->ops.scan_dcim(&s_scan_vec, ZVP_SHARE_MAX_MEDIA) == 0) {
        pthread_mutex_lock(&s_ftp_lock);
        for (uint32_t i = 0u; i < s_scan_vec.count; ++i) {
            list_add_path(&s_seen_paths, &s_seen_count, &s_seen_cap, s_scan_vec.items[i].path);
        }
        pthread_mutex_unlock(&s_ftp_lock);
    }
}

static void poll_new_photos_for_auto_push(zvp_share_ctx_t *ctx)
{
    if (!ctx || !ctx->ops.scan_dcim) return;
    if (!ctx->cfg.ftp_enabled || !ctx->cfg.ftp_auto_push || !ctx->cfg.ftp_url[0]) return;

    s_scan_vec.count = 0u;
    if (ctx->ops.scan_dcim(&s_scan_vec, ZVP_SHARE_MAX_MEDIA) == 0 && s_scan_vec.count > 0u) {
        uint32_t cnt = s_scan_vec.count;
        zvp_share_sort_media_desc(s_scan_vec.items, cnt);

        /* 找出新出现的文件（按由旧到新正序入队，避免倒序积压） */
        for (int idx = (int)cnt - 1; idx >= 0 && !s_ftp_stop; --idx) {
            zvp_share_media_item_t cand = s_scan_vec.items[idx];
            pthread_mutex_lock(&s_ftp_lock);
            bool seen = list_contains_path(s_seen_paths, s_seen_count, cand.path);
            if (!seen) {
                list_add_path(&s_seen_paths, &s_seen_count, &s_seen_cap, cand.path);
            }
            pthread_mutex_unlock(&s_ftp_lock);

            if (!seen && zvp_share_ftp_should_push_kind(&ctx->cfg, (zvp_share_media_kind_t)cand.kind)) {
                uint64_t stable_sz = 0u;
                if (wait_file_size_stable(ctx, cand.path, &stable_sz)) {
                    cand.size_bytes = stable_sz;
                    pthread_mutex_lock(&s_ftp_lock);
                    (void)queue_push_locked(&cand);
                    pthread_mutex_unlock(&s_ftp_lock);
                    zvp_logf("[share] ftp auto-enqueued new photo: %s (%lluB)",
                             cand.name, (unsigned long long)cand.size_bytes);
                }
            }
        }
    }
}

static void *ftp_worker_loop(void *arg)
{
    zvp_share_ctx_t *ctx = (zvp_share_ctx_t *)arg;
    zvp_logf("[share] ftp worker ready");

    /* 先记录当前卡内既有文件作为基准线，仅对新拍照片触发边拍边推 */
    seed_baseline_paths(ctx);
    uint64_t last_poll_ms = 0u;

    while (!s_ftp_stop) {
        zvp_share_media_item_t item;
        bool has_job = false;

        pthread_mutex_lock(&s_ftp_lock);
        has_job = queue_pop_locked(&item);
        pthread_mutex_unlock(&s_ftp_lock);

        if (has_job) {
            bool first_epsv = !s_prefer_pasv;
            int crc = perform_single_upload(ctx, &item, first_epsv);
            if (crc != 0 && first_epsv && !s_ftp_stop) {
                /* 兼容不支持 EPSV 的轻量手机 FTP Server，自动退回 PASV 并记住偏好 */
                crc = perform_single_upload(ctx, &item, false);
                if (crc == 0) {
                    s_prefer_pasv = true;
                    zvp_logf("[share] ftp switched preferred mode to PASV (epsv=0)");
                }
            } else if (crc != 0 && !s_ftp_stop) {
                /* 瞬时 Wi-Fi 抖动自动短退避重试一次 */
                usleep(400000);
                if (!s_ftp_stop) {
                    crc = perform_single_upload(ctx, &item, !s_prefer_pasv);
                }
            }
            ctx->ftp_uploading = false;
            ctx->ftp_cur_file[0] = '\0';
            if (crc == 0) {
                ctx->ftp_sent_ok++;
                pthread_mutex_lock(&s_ftp_lock);
                list_add_path(&s_sent_paths, &s_sent_count, &s_sent_cap, item.path);
                list_add_path(&s_seen_paths, &s_seen_count, &s_seen_cap, item.path);
                pthread_mutex_unlock(&s_ftp_lock);
                snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text),
                         ZVP_TR("已传 %u · %uKB/s", "Sent %u · %uKB/s", "Đã gửi %u · %uKB/s", "送信済 %u · %uKB/s", "ส่งแล้ว %u · %uKB/s", "Terkirim %u · %uKB/s", "已傳 %u · %uKB/s"),
                         (unsigned)ctx->ftp_sent_ok, (unsigned)ctx->ftp_last_kbps);
            } else if (!s_ftp_stop) {
                ctx->ftp_sent_fail++;
                const char *err_s = (s_curl_easy_strerror && crc > 0) ? s_curl_easy_strerror(crc) : "err";
                snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text),
                         ZVP_TR("失败(%d): %s", "Fail(%d): %s", "Lỗi(%d): %s", "失敗(%d): %s", "ล้มเหลว(%d): %s", "Gagal(%d): %s", "失敗(%d): %s"), crc, err_s);
            }
            continue;
        }

        uint64_t now = zvp_monotonic_ms();
        if (now - last_poll_ms >= 1500u) {
            last_poll_ms = now;
            poll_new_photos_for_auto_push(ctx);
        }
        usleep(120000);
    }

    ctx->ftp_uploading = false;
    ctx->ftp_cur_file[0] = '\0';
    reset_curl_handle();
    if (s_ftp_ra_buf) { free(s_ftp_ra_buf); s_ftp_ra_buf = NULL; }
    if (s_ftp_ra_buf2) { free(s_ftp_ra_buf2); s_ftp_ra_buf2 = NULL; }
    s_ftp_ra_cap = 0u;
    zvp_logf("[share] ftp worker exited");
    return NULL;
}

int zvp_share_ftp_start(zvp_share_ctx_t *ctx)
{
    if (!ctx) return -EINVAL;
    zvp_share_ftp_stop();

    fn_pt_create_t fn_cr = (fn_pt_create_t)dlsym(RTLD_DEFAULT, "pthread_create");
    if (!fn_cr) return -ENOSYS;

    pthread_mutex_lock(&s_ftp_lock);
    if (!s_queue) s_queue = (zvp_share_media_item_t *)calloc(ZVP_FTP_QUEUE_CAP, sizeof(*s_queue));
    if (!s_queue) {
        pthread_mutex_unlock(&s_ftp_lock);
        return -ENOMEM;
    }
    s_q_head = 0u;
    s_q_tail = 0u;
    s_q_count = 0u;
    s_seen_count = 0u;
    s_sent_count = 0u;
    s_prefer_pasv = true;
    s_ftp_ctx = ctx;
    s_ftp_stop = false;
    pthread_mutex_unlock(&s_ftp_lock);

    fn_pt_attr_init_t fn_ai = (fn_pt_attr_init_t)dlsym(RTLD_DEFAULT, "pthread_attr_init");
    fn_pt_attr_setstack_t fn_as = (fn_pt_attr_setstack_t)dlsym(RTLD_DEFAULT, "pthread_attr_setstacksize");
    fn_pt_attr_destroy_t fn_ad = (fn_pt_attr_destroy_t)dlsym(RTLD_DEFAULT, "pthread_attr_destroy");
    pthread_attr_t attr;
    bool use_attr = (fn_ai && fn_as && fn_ai(&attr) == 0);
    if (use_attr) (void)fn_as(&attr, ZVP_FTP_STACK_SZ);
    int crc = fn_cr(&s_ftp_tid, use_attr ? &attr : NULL, ftp_worker_loop, ctx);
    if (use_attr && fn_ad) (void)fn_ad(&attr);
    if (crc != 0) {
        return -EIO;
    }
    s_ftp_running = true;
    return 0;
}

void zvp_share_ftp_stop(void)
{
    s_ftp_stop = true;
    if (s_ftp_running) {
        fn_pt_join_t fn_jn = (fn_pt_join_t)dlsym(RTLD_DEFAULT, "pthread_join");
        if (fn_jn) {
            (void)fn_jn(s_ftp_tid, NULL);
        }
        s_ftp_running = false;
    }
    pthread_mutex_lock(&s_ftp_lock);
    s_q_head = 0u;
    s_q_tail = 0u;
    s_q_count = 0u;
    s_seen_count = 0u;
    s_sent_count = 0u;
    if (s_queue) { free(s_queue); s_queue = NULL; }
    if (s_seen_paths) { free(s_seen_paths); s_seen_paths = NULL; }
    s_seen_cap = 0u;
    if (s_sent_paths) { free(s_sent_paths); s_sent_paths = NULL; }
    s_sent_cap = 0u;
    zvp_share_media_vec_free(&s_scan_vec);
    if (s_ftp_ctx) {
        s_ftp_ctx->ftp_queued = 0u;
        s_ftp_ctx->ftp_uploading = false;
        s_ftp_ctx->ftp_cur_file[0] = '\0';
        s_ftp_ctx = NULL;
    }
    pthread_mutex_unlock(&s_ftp_lock);
}

int zvp_share_ftp_enqueue(const zvp_share_media_item_t *item)
{
    if (!item || !item->path[0]) return -EINVAL;
    pthread_mutex_lock(&s_ftp_lock);
    int rc = queue_push_locked(item);
    pthread_mutex_unlock(&s_ftp_lock);
    return (rc >= 0) ? 0 : rc;
}

int zvp_share_ftp_push_pending(zvp_share_ctx_t *ctx)
{
    if (!ctx) return -EINVAL;
    if (ctx->state != ZVP_SHARE_READY || !s_ftp_running) return -ENOTCONN;
    if (!ctx->cfg.ftp_url[0]) return -EINVAL;

    zvp_share_media_vec_t snap = { NULL, 0u, 0u };
    if (!ctx->ops.scan_dcim || ctx->ops.scan_dcim(&snap, ZVP_SHARE_MAX_MEDIA) != 0) {
        zvp_share_media_vec_free(&snap);
        return -EIO;
    }
    zvp_share_sort_media_desc(snap.items, snap.count);
    uint32_t added = 0u;

    pthread_mutex_lock(&s_ftp_lock);
    /* 先把所有不在基准线的新照片入队，若没有则挑选最近 10 张未曾上传过的匹配照片 */
    for (int i = (int)snap.count - 1; i >= 0; --i) {
        const zvp_share_media_item_t *it = &snap.items[i];
        if (!zvp_share_ftp_should_push_kind(&ctx->cfg, (zvp_share_media_kind_t)it->kind)) continue;
        if (!list_contains_path(s_seen_paths, s_seen_count, it->path) &&
            !list_contains_path(s_sent_paths, s_sent_count, it->path)) {
            if (queue_push_locked(it) > 0) added++;
        }
    }
    if (added == 0u) {
        uint32_t cap_batch = 10u;
        for (uint32_t i = 0u; i < snap.count && added < cap_batch; ++i) {
            const zvp_share_media_item_t *it = &snap.items[i];
            if (!zvp_share_ftp_should_push_kind(&ctx->cfg, (zvp_share_media_kind_t)it->kind)) continue;
            if (!list_contains_path(s_sent_paths, s_sent_count, it->path)) {
                if (queue_push_locked(it) > 0) added++;
            }
        }
    }
    pthread_mutex_unlock(&s_ftp_lock);
    zvp_share_media_vec_free(&snap);

    if (added > 0u) {
        snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text),
                 ZVP_TR("已入队 %u 张待推", "Queued %u files", "Đã xếp %u tệp", "%u 枚を待機追加", "เข้าคิว %u ไฟล์", "Antre %u file", "已入隊 %u 張待推"), (unsigned)added);
        zvp_logf("[share] ftp manual push queued %u files", (unsigned)added);
    } else if (!ctx->ftp_uploading) {
        snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text), "%s",
                 ZVP_TR("已全部推送 (无待传新图)", "All matched files sent", "Đã gửi hết ảnh mới", "新規写真なし (送信済)", "ส่งครบทั้งหมดแล้ว", "Semua file terkirim", "已全部推送 (無待傳新圖)"));
    }
    return (int)added;
}
