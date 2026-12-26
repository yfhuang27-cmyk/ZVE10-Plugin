#define _GNU_SOURCE
#include "zvp_runtime.h"
#include "zvp_i18n.h"
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <unistd.h>

__asm__(".symver dlsym, dlsym@GLIBC_2.4");

#define ZVP_FTP_QUEUE_CAP    512u
#define ZVP_FTP_KNOWN_MAX    ZVP_SHARE_MAX_MEDIA
#define ZVP_FTP_WORKERS      2u
#define ZVP_FTP_RING_MAX     4u
#define ZVP_FTP_RA_BUF_SZ    (512u * 1024u)
#define ZVP_FTP_RA_BUF_FB_SZ (256u * 1024u)
#define ZVP_FTP_SNDBUF_SZ    (2 * 1024 * 1024)
#define ZVP_FTP_UPLOAD_BUF   1048576L
#define ZVP_FTP_STACK_SZ     (256u * 1024u)
#define ZVP_FTP_PENDING_MAX  64u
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
typedef int (*fn_getsockopt_t)(int, int, int, void *, socklen_t *);
typedef int (*fn_fcntl_t)(int, int, ...);
typedef int (*curl_sockopt_cb_t)(void *clientp, int curlfd, int purpose);

struct ftp_worker_state;

typedef struct ftp_read_state {
    struct ftp_worker_state *ws;
    zvp_share_ctx_t *ctx;
    int              fh;
    uint8_t         *ra_buf;
    size_t           ra_cap;
    size_t           ra_pos;
    size_t           ra_len;
    bool             eof;
    bool             pp_active;
    bool             pp_was_active;
    size_t           pp_pos;
    uint64_t         pp_read_ms;
    uint64_t         pp_wait_ms;
    uint32_t         pp_stalls;
    uint64_t         total_size;
    uint64_t         sent_bytes;
    uint64_t         start_ms;
    uint64_t         last_ui_ms;
    uint64_t         t_ctrl_ms;
    uint64_t         t_send_ms;
    uint64_t         t_reply_ms;
} ftp_read_state_t;

typedef struct ftp_worker_state {
    uint32_t         wid;
    pthread_t        tid;
    bool             started;
    CURL            *curl;
    char             last_url[128];
    char             last_user[48];
    char             last_pass[48];
    bool             last_epsv;
    int              zc_ctrl_fd;
    uint32_t         zc_ip;
    uint16_t         zc_port;
    char             zc_user[48];
    char             zc_pass[48];
    char             zc_dir[160];
    char             cur_path[96];
    uint8_t         *buf[ZVP_FTP_RING_MAX];
    size_t           len[ZVP_FTP_RING_MAX];
    uint32_t         slots;
    size_t           cap;
    uint32_t         head;
    uint32_t         tail;
    uint32_t         filled;
    bool             pp_inited;
    bool             pp_started;
    bool             pp_exit;
    bool             pp_job_active;
    bool             pp_job_busy;
    bool             pp_job_stop;
    bool             pp_job_eof;
    int              pp_job_err;
    bool             pp_prod_waiting;
    bool             pp_cons_waiting;
    zvp_share_ctx_t *pp_ctx;
    int              pp_fh;
    uint64_t         pp_read_ms;
    pthread_mutex_t  pp_lock;
    pthread_cond_t   pp_cond;
    pthread_cond_t   pp_done_cond;
    pthread_t        pp_tid;
    fn_pt_join_t     pp_fn_join;
} ftp_worker_state_t;

static pthread_mutex_t    s_ftp_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t    s_tx_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int       s_tx_active_wid = -1;
static volatile int       s_tx_active_eof = 0;
static pthread_cond_t     s_q_cond = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t    s_curl_load_lock = PTHREAD_MUTEX_INITIALIZER;
static ftp_worker_state_t s_workers[ZVP_FTP_WORKERS];
static pthread_t          s_scan_tid;
static bool               s_scan_started = false;
static bool               s_ftp_running = false;
static volatile int       s_prefer_pasv = 1;
static volatile bool      s_ftp_stop = false;
static zvp_share_ctx_t   *s_ftp_ctx = NULL;
static uint32_t           s_ftp_inflight = 0u;
static uint64_t           s_burst_start_ms = 0u;
static uint64_t           s_burst_bytes = 0u;
static uint32_t           s_burst_files = 0u;
static uint32_t           s_consec_conn_fails = 0u;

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

static void                 *s_curl_dl = NULL;
static bool                  s_curl_inited = false;
static fn_setsockopt_t       s_ftp_fn_sso = NULL;
static fn_getsockopt_t       s_ftp_fn_gso = NULL;
static fn_fcntl_t            s_ftp_fn_fc = NULL;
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

static void ensure_sock_syms(void)
{
    if (!s_ftp_fn_sso || !s_ftp_fn_gso || !s_ftp_fn_fc) {
        pthread_mutex_lock(&s_curl_load_lock);
        if (!s_ftp_fn_sso) {
            s_ftp_fn_sso = (fn_setsockopt_t)dlsym(RTLD_DEFAULT, "setsockopt");
        }
        if (!s_ftp_fn_gso) {
            s_ftp_fn_gso = (fn_getsockopt_t)dlsym(RTLD_DEFAULT, "getsockopt");
        }
        if (!s_ftp_fn_fc) {
            s_ftp_fn_fc = (fn_fcntl_t)dlsym(RTLD_DEFAULT, "fcntl");
        }
        pthread_mutex_unlock(&s_curl_load_lock);
    }
}

static bool ensure_curl_loaded(void)
{
    pthread_mutex_lock(&s_curl_load_lock);
    if (s_curl_easy_init && s_curl_easy_setopt && s_curl_easy_perform && s_curl_easy_cleanup) {
        pthread_mutex_unlock(&s_curl_load_lock);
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
    if (!s_ftp_fn_gso) {
        s_ftp_fn_gso = (fn_getsockopt_t)dlsym(RTLD_DEFAULT, "getsockopt");
    }
    if (!s_ftp_fn_fc) {
        s_ftp_fn_fc = (fn_fcntl_t)dlsym(RTLD_DEFAULT, "fcntl");
    }

    if (!s_curl_easy_init || !s_curl_easy_setopt || !s_curl_easy_perform || !s_curl_easy_cleanup) {
        zvp_logf("[share] ftp: failed to resolve libcurl symbols (dl=%p err=%s)",
                 s_curl_dl, dlerror() ? dlerror() : "none");
        pthread_mutex_unlock(&s_curl_load_lock);
        return false;
    }
    if (!s_curl_inited && s_curl_global_init) {
        (void)s_curl_global_init(3L); /* CURL_GLOBAL_ALL */
        s_curl_inited = true;
    }
    if (s_curl_version) {
        zvp_logf("[share] ftp: libcurl ready: %s", s_curl_version());
    }
    pthread_mutex_unlock(&s_curl_load_lock);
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

static bool is_path_inflight_locked(const char *path)
{
    for (uint32_t i = 0u; i < ZVP_FTP_WORKERS; ++i) {
        if (s_workers[i].cur_path[0] && strcmp(s_workers[i].cur_path, path) == 0) {
            return true;
        }
    }
    return false;
}

static int queue_push_locked(const zvp_share_media_item_t *item)
{
    if (!s_queue || !item || !item->path[0]) return -1;
    if (queue_contains_locked(item->path) || is_path_inflight_locked(item->path)) return 0;
    if (s_q_count >= ZVP_FTP_QUEUE_CAP) return -ENOSPC;
    s_queue[s_q_tail] = *item;
    s_q_tail = (s_q_tail + 1u) % ZVP_FTP_QUEUE_CAP;
    s_q_count++;
    if (s_ftp_ctx) {
        s_ftp_ctx->ftp_queued = s_q_count;
    }
    pthread_cond_signal(&s_q_cond);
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

static void free_ftp_ring_bufs(ftp_worker_state_t *ws)
{
    for (uint32_t i = 0u; i < ZVP_FTP_RING_MAX; ++i) {
        if (ws->buf[i]) {
            free(ws->buf[i]);
            ws->buf[i] = NULL;
        }
        ws->len[i] = 0u;
    }
    ws->slots = 0u;
    ws->cap = 0u;
}

static void ensure_ftp_ring_bufs(ftp_worker_state_t *ws)
{
    if (ws->slots > 0u && ws->cap > 0u) return;
    /* 每 worker 优先 4x512KB (双 worker 合计 4MB，零拷贝直写下消除 wait/stalls)，内存紧张逐级回退 */
    static const struct { uint32_t slots; size_t cap; } k_tiers[] = {
        { 4u, ZVP_FTP_RA_BUF_SZ    },
        { 2u, ZVP_FTP_RA_BUF_SZ    },
        { 2u, ZVP_FTP_RA_BUF_FB_SZ },
        { 1u, ZVP_FTP_RA_BUF_FB_SZ },
    };
    for (size_t t = 0u; t < sizeof(k_tiers) / sizeof(k_tiers[0]); ++t) {
        bool ok = true;
        for (uint32_t i = 0u; i < k_tiers[t].slots; ++i) {
            ws->buf[i] = (uint8_t *)malloc(k_tiers[t].cap);
            if (!ws->buf[i]) {
                ok = false;
                break;
            }
        }
        if (ok) {
            ws->slots = k_tiers[t].slots;
            ws->cap = k_tiers[t].cap;
            return;
        }
        free_ftp_ring_bufs(ws);
    }
}

static void pin_thread_to_cpu(int cpu, const char *role)
{
#if defined(__arm__) && defined(SYS_sched_setaffinity)
    if (cpu < 0 || cpu >= 4) return;
    unsigned long mask = (1ul << cpu);
    long rc = syscall(SYS_sched_setaffinity, 0, sizeof(mask), &mask);
    zvp_logf("[share] ftp pin %s -> cpu%d rc=%ld", role ? role : "?", cpu, rc);
#else
    (void)cpu; (void)role;
#endif
}

static void *ftp_pp_producer(void *arg)
{
    ftp_worker_state_t *ws = (ftp_worker_state_t *)arg;
    /* Let SD read producers float freely (avoids starving same-core TX/read seen in v9: 997ms vs 635ms) */
    pthread_mutex_lock(&ws->pp_lock);
    while (1) {
        while (!ws->pp_job_active && !ws->pp_exit) {
            ws->pp_prod_waiting = true;
            pthread_cond_wait(&ws->pp_cond, &ws->pp_lock);
            ws->pp_prod_waiting = false;
        }
        if (ws->pp_exit) break;

        ws->pp_job_busy = true;
        while (!ws->pp_job_stop && !ws->pp_job_eof && !s_ftp_stop && !ws->pp_exit) {
            while (ws->filled >= ws->slots && !ws->pp_job_stop && !s_ftp_stop && !ws->pp_exit) {
                ws->pp_prod_waiting = true;
                pthread_cond_wait(&ws->pp_cond, &ws->pp_lock);
                ws->pp_prod_waiting = false;
            }
            if (ws->pp_job_stop || s_ftp_stop || ws->pp_exit) break;

            uint32_t slot = ws->head;
            zvp_share_ctx_t *ctx = ws->pp_ctx;
            int fh = ws->pp_fh;
            size_t cap = ws->cap;
            uint8_t *dst = ws->buf[slot];
            pthread_mutex_unlock(&ws->pp_lock);

            /* Give the active TX worker exclusive SD-read bandwidth until EOF (cuts stalls=26/wait=640ms -> ~0) */
            while (!s_ftp_stop && !ws->pp_job_stop && !ws->pp_exit) {
                int act = __atomic_load_n(&s_tx_active_wid, __ATOMIC_ACQUIRE);
                if (act < 0 || act == (int)ws->wid || __atomic_load_n(&s_tx_active_eof, __ATOMIC_ACQUIRE)) {
                    break;
                }
                usleep(8000);
            }
            if (s_ftp_stop || ws->pp_job_stop || ws->pp_exit) {
                pthread_mutex_lock(&ws->pp_lock);
                break;
            }

            uint64_t tr0 = zvp_monotonic_ms();
            int rn = ctx->ops.read_ro(fh, dst, (uint32_t)cap);
            uint64_t tr1 = zvp_monotonic_ms();

            pthread_mutex_lock(&ws->pp_lock);
            ws->pp_read_ms += (tr1 - tr0);
            if (rn < 0) {
                ws->pp_job_err = rn;
                ws->pp_job_eof = true;
            } else if (rn == 0) {
                ws->pp_job_eof = true;
            } else {
                ws->len[slot] = (size_t)rn;
                ws->head = (slot + 1u) % ws->slots;
                ws->filled++;
            }
            if (ws->pp_job_eof && __atomic_load_n(&s_tx_active_wid, __ATOMIC_RELAXED) == (int)ws->wid) {
                __atomic_store_n(&s_tx_active_eof, 1, __ATOMIC_RELEASE);
            }
            if (ws->pp_cons_waiting) {
                pthread_cond_signal(&ws->pp_cond);
            }
        }
        ws->pp_job_active = false;
        ws->pp_job_busy = false;
        ws->pp_job_eof = true;
        if (__atomic_load_n(&s_tx_active_wid, __ATOMIC_RELAXED) == (int)ws->wid) {
            __atomic_store_n(&s_tx_active_eof, 1, __ATOMIC_RELEASE);
        }
        if (ws->pp_cons_waiting) {
            pthread_cond_signal(&ws->pp_cond);
        }
        pthread_cond_signal(&ws->pp_done_cond);
    }
    ws->pp_job_active = false;
    ws->pp_job_busy = false;
    pthread_cond_broadcast(&ws->pp_done_cond);
    pthread_mutex_unlock(&ws->pp_lock);
    return NULL;
}

static bool ftp_pp_ensure_thread(ftp_worker_state_t *ws)
{
    if (ws->pp_started) return true;
    if (ws->slots < 2u || ws->cap == 0u) return false;
    if (!ws->pp_inited) {
        if (pthread_mutex_init(&ws->pp_lock, NULL) != 0) return false;
        if (pthread_cond_init(&ws->pp_cond, NULL) != 0) {
            pthread_mutex_destroy(&ws->pp_lock);
            return false;
        }
        if (pthread_cond_init(&ws->pp_done_cond, NULL) != 0) {
            pthread_cond_destroy(&ws->pp_cond);
            pthread_mutex_destroy(&ws->pp_lock);
            return false;
        }
        ws->pp_inited = true;
    }
    fn_pt_create_t fn_cr = (fn_pt_create_t)dlsym(RTLD_DEFAULT, "pthread_create");
    ws->pp_fn_join = (fn_pt_join_t)dlsym(RTLD_DEFAULT, "pthread_join");
    if (!fn_cr || !ws->pp_fn_join) return false;

    ws->pp_exit = false;
    fn_pt_attr_init_t fn_ai = (fn_pt_attr_init_t)dlsym(RTLD_DEFAULT, "pthread_attr_init");
    fn_pt_attr_setstack_t fn_as = (fn_pt_attr_setstack_t)dlsym(RTLD_DEFAULT, "pthread_attr_setstacksize");
    fn_pt_attr_destroy_t fn_ad = (fn_pt_attr_destroy_t)dlsym(RTLD_DEFAULT, "pthread_attr_destroy");
    pthread_attr_t attr;
    bool use_attr = (fn_ai && fn_as && fn_ai(&attr) == 0);
    if (use_attr) (void)fn_as(&attr, 128u * 1024u);
    if (fn_cr(&ws->pp_tid, use_attr ? &attr : NULL, ftp_pp_producer, ws) == 0) {
        ws->pp_started = true;
    }
    if (use_attr && fn_ad) (void)fn_ad(&attr);
    return ws->pp_started;
}

static bool ftp_pp_begin(ftp_worker_state_t *ws, zvp_share_ctx_t *ctx, int fh)
{
    if (!ftp_pp_ensure_thread(ws)) return false;
    pthread_mutex_lock(&ws->pp_lock);
    while (ws->pp_job_busy) {
        pthread_cond_wait(&ws->pp_done_cond, &ws->pp_lock);
    }
    ws->pp_ctx = ctx;
    ws->pp_fh = fh;
    ws->head = 0u;
    ws->tail = 0u;
    ws->filled = 0u;
    ws->pp_job_eof = false;
    ws->pp_job_stop = false;
    ws->pp_job_err = 0;
    ws->pp_read_ms = 0u;
    ws->pp_job_active = true;
    if (ws->pp_prod_waiting) {
        pthread_cond_signal(&ws->pp_cond);
    }
    pthread_mutex_unlock(&ws->pp_lock);
    return true;
}

static void ftp_pp_end(ftp_worker_state_t *ws, ftp_read_state_t *rs)
{
    pthread_mutex_lock(&ws->pp_lock);
    ws->pp_job_stop = true;
    pthread_cond_broadcast(&ws->pp_cond);
    while (ws->pp_job_busy || ws->pp_job_active) {
        pthread_cond_wait(&ws->pp_done_cond, &ws->pp_lock);
    }
    if (rs) rs->pp_read_ms = ws->pp_read_ms;
    ws->pp_ctx = NULL;
    ws->pp_fh = -1;
    pthread_mutex_unlock(&ws->pp_lock);
}

static void ftp_pp_shutdown(ftp_worker_state_t *ws)
{
    if (ws->pp_started) {
        pthread_mutex_lock(&ws->pp_lock);
        ws->pp_exit = true;
        ws->pp_job_stop = true;
        pthread_cond_broadcast(&ws->pp_cond);
        pthread_mutex_unlock(&ws->pp_lock);
        if (ws->pp_fn_join) (void)ws->pp_fn_join(ws->pp_tid, NULL);
        ws->pp_started = false;
    }
    if (ws->pp_inited) {
        pthread_cond_destroy(&ws->pp_done_cond);
        pthread_cond_destroy(&ws->pp_cond);
        pthread_mutex_destroy(&ws->pp_lock);
        ws->pp_inited = false;
    }
    ws->pp_exit = false;
    ws->pp_job_active = false;
    ws->pp_job_busy = false;
    ws->pp_prod_waiting = false;
    ws->pp_cons_waiting = false;
    ws->pp_ctx = NULL;
    ws->pp_fh = -1;
    free_ftp_ring_bufs(ws);
}

static size_t ftp_read_callback(char *buffer, size_t size, size_t nitems, void *userdata)
{
    ftp_read_state_t *st = (ftp_read_state_t *)userdata;
    if (!st || !st->ws || !st->ctx || !st->ctx->ops.read_ro || s_ftp_stop) {
        return CURL_READFUNC_ABORT;
    }
    ftp_worker_state_t *ws = st->ws;
    size_t max_bytes = size * nitems;
    if (max_bytes == 0u) return 0u;

    size_t copied = 0u;
    if (st->pp_active) {
        while (copied < max_bytes) {
            pthread_mutex_lock(&ws->pp_lock);
            if (ws->filled == 0u && !ws->pp_job_eof && !ws->pp_job_stop && !s_ftp_stop) {
                uint64_t tw0 = zvp_monotonic_ms();
                st->pp_stalls++;
                while (ws->filled == 0u && !ws->pp_job_eof && !ws->pp_job_stop && !s_ftp_stop) {
                    ws->pp_cons_waiting = true;
                    pthread_cond_wait(&ws->pp_cond, &ws->pp_lock);
                    ws->pp_cons_waiting = false;
                }
                st->pp_wait_ms += (zvp_monotonic_ms() - tw0);
            }
            if (ws->filled == 0u) {
                int err = ws->pp_job_err;
                pthread_mutex_unlock(&ws->pp_lock);
                if (err < 0 || s_ftp_stop) return CURL_READFUNC_ABORT;
                break;
            }
            uint32_t slot = ws->tail;
            size_t len = ws->len[slot];
            uint8_t *src = ws->buf[slot];
            pthread_mutex_unlock(&ws->pp_lock);

            size_t avail = len - st->pp_pos;
            size_t take = max_bytes - copied;
            if (take > avail) take = avail;
            memcpy(buffer + copied, src + st->pp_pos, take);
            st->pp_pos += take;
            copied += take;
            if (st->pp_pos >= len) {
                st->pp_pos = 0u;
                pthread_mutex_lock(&ws->pp_lock);
                ws->tail = (slot + 1u) % ws->slots;
                ws->filled--;
                if (ws->pp_prod_waiting) {
                    pthread_cond_signal(&ws->pp_cond);
                }
                pthread_mutex_unlock(&ws->pp_lock);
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
    if (ws->wid == 0u && (now - st->last_ui_ms >= 250u || st->sent_bytes >= st->total_size)) {
        st->last_ui_ms = now;
        st->ctx->ftp_cur_sent_bytes = st->sent_bytes;
        uint64_t elapsed = (now > st->start_ms) ? (now - st->start_ms) : 1u;
        uint32_t kbps = (uint32_t)((st->sent_bytes * 1000u) / (elapsed * 1024u));
        __atomic_store_n(&st->ctx->ftp_last_kbps, kbps, __ATOMIC_RELAXED);
        uint32_t pct = (st->total_size > 0u)
            ? (uint32_t)((st->sent_bytes * 100u) / st->total_size) : 0u;
        if (pct > 100u) pct = 100u;
        pthread_mutex_lock(&s_ftp_lock);
        snprintf(st->ctx->ftp_status_text, sizeof(st->ctx->ftp_status_text),
                 "%s %u%% (%uKB/s)", st->ctx->ftp_cur_file, (unsigned)pct, (unsigned)kbps);
        pthread_mutex_unlock(&s_ftp_lock);
    }
    return copied;
}

typedef struct ftp_pending_item {
    zvp_share_media_item_t item;
    uint64_t               last_sz;
    uint32_t               tries;
    uint64_t               first_ms;
    bool                   ready;
    bool                   deferred;
} ftp_pending_item_t;

static int pending_find(const ftp_pending_item_t *arr, uint32_t cnt, const char *path)
{
    for (uint32_t i = 0u; i < cnt; ++i) {
        if (strcmp(arr[i].item.path, path) == 0) return (int)i;
    }
    return -1;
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

static void reset_curl_handle(ftp_worker_state_t *ws)
{
    if (ws->curl && s_curl_easy_cleanup) {
        s_curl_easy_cleanup(ws->curl);
    }
    ws->curl = NULL;
    ws->last_url[0] = '\0';
    ws->last_user[0] = '\0';
    ws->last_pass[0] = '\0';
    ws->last_epsv = true;
}

static CURL *acquire_reusable_curl(ftp_worker_state_t *ws, const zvp_share_config_t *cfg, bool use_epsv)
{
    bool need_reset = (!ws->curl) ||
                      (strcmp(ws->last_url, cfg->ftp_url) != 0) ||
                      (strcmp(ws->last_user, cfg->ftp_user) != 0) ||
                      (strcmp(ws->last_pass, cfg->ftp_pass) != 0) ||
                      (ws->last_epsv != use_epsv);
    if (need_reset) {
        reset_curl_handle(ws);
        ws->curl = s_curl_easy_init();
        if (!ws->curl) return NULL;
        snprintf(ws->last_url, sizeof(ws->last_url), "%s", cfg->ftp_url);
        snprintf(ws->last_user, sizeof(ws->last_user), "%s", cfg->ftp_user);
        snprintf(ws->last_pass, sizeof(ws->last_pass), "%s", cfg->ftp_pass);
        ws->last_epsv = use_epsv;
        /* 连接级持久参数仅在重建句柄时配置一次，后续上传直接复用 FTP 控制连接 */
        if (cfg->ftp_user[0]) {
            (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("USERNAME", 10173), ws->last_user);
            (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("PASSWORD", 10174), ws->last_pass);
        }
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("UPLOAD", 46), 1L);
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("READFUNCTION", 20012), ftp_read_callback);
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("FTP_CREATE_MISSING_DIRS", 110), 1L);
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("FTP_USE_EPSV", 85), use_epsv ? 1L : 0L);
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("NOSIGNAL", 99), 1L);
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("CONNECTTIMEOUT", 78), 8L);
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("LOW_SPEED_LIMIT", 19), 1024L);
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("LOW_SPEED_TIME", 20), 20L);
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("SSL_VERIFYPEER", 64), 0L);
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("SSL_VERIFYHOST", 81), 0L);
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("TCP_NODELAY", 121), 1L);
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("TCP_KEEPALIVE", 213), 1L);
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("BUFFERSIZE", 98), 524288L);
        (void)s_curl_easy_setopt(ws->curl, resolve_curl_opt("UPLOAD_BUFFERSIZE", 280), ZVP_FTP_UPLOAD_BUF);
        if (s_ftp_fn_sso && s_curl_opt_by_name) {
            const curl_easyoption_compat_t *so_opt = s_curl_opt_by_name("SOCKOPTFUNCTION");
            if (so_opt && so_opt->id > 0) {
                (void)s_curl_easy_setopt(ws->curl, so_opt->id, (curl_sockopt_cb_t)ftp_sockopt_cb);
            }
        }
    }
    return ws->curl;
}

static void zc_close_ctrl(ftp_worker_state_t *ws)
{
    if (ws->zc_ctrl_fd >= 0) {
        (void)close(ws->zc_ctrl_fd);
        ws->zc_ctrl_fd = -1;
    }
    ws->zc_ip = 0u;
    ws->zc_port = 0u;
    ws->zc_user[0] = '\0';
    ws->zc_pass[0] = '\0';
    ws->zc_dir[0] = '\0';
}

static int zc_parse_ftp_url(const zvp_share_config_t *cfg, uint32_t *out_ip, uint16_t *out_port,
                            char *out_dir, size_t dir_cap)
{
    if (!cfg || strncmp(cfg->ftp_url, "ftp://", 6) != 0) return -1;
    const char *p = cfg->ftp_url + 6;
    const char *slash = strchr(p, '/');
    const char *host_end = slash ? slash : (p + strlen(p));
    char hostport[128];
    size_t hplen = (size_t)(host_end - p);
    if (hplen == 0u || hplen >= sizeof(hostport)) return -1;
    memcpy(hostport, p, hplen);
    hostport[hplen] = '\0';

    char host[64];
    uint16_t port = 21u;
    char *colon = strchr(hostport, ':');
    if (colon) {
        size_t hlen = (size_t)(colon - hostport);
        if (hlen == 0u || hlen >= sizeof(host)) return -1;
        memcpy(host, hostport, hlen);
        host[hlen] = '\0';
        int pv = atoi(colon + 1);
        if (pv <= 0 || pv > 65535) return -1;
        port = (uint16_t)pv;
    } else {
        snprintf(host, sizeof(host), "%s", hostport);
    }

    in_addr_t addr = inet_addr(host);
    if (addr == (in_addr_t)INADDR_NONE) return -1;

    char url_path[128];
    if (slash) {
        snprintf(url_path, sizeof(url_path), "%s", slash);
    } else {
        url_path[0] = '\0';
    }
    while (url_path[0]) {
        size_t l = strlen(url_path);
        if (l > 1u && url_path[l - 1u] == '/') url_path[l - 1u] = '\0';
        else break;
    }
    const char *rdir = cfg->ftp_remote_dir;
    while (rdir && *rdir == '/') rdir++;
    if (rdir && rdir[0]) {
        if (url_path[0] && strcmp(url_path, "/") != 0) {
            snprintf(out_dir, dir_cap, "%s/%s", url_path, rdir);
        } else {
            snprintf(out_dir, dir_cap, "/%s", rdir);
        }
    } else if (url_path[0]) {
        snprintf(out_dir, dir_cap, "%s", url_path);
    } else {
        snprintf(out_dir, dir_cap, "/");
    }
    size_t dl = strlen(out_dir);
    while (dl > 1u && out_dir[dl - 1u] == '/') {
        out_dir[--dl] = '\0';
    }
    *out_ip = (uint32_t)addr;
    *out_port = port;
    return 0;
}

static int zc_connect_ipv4(uint32_t ip_net, uint16_t port, int timeout_ms, bool is_data)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        zvp_logf("[share] zc connect(%s): socket fail errno=%d", is_data ? "data" : "ctrl", errno);
        return -1;
    }

    if (s_ftp_fn_sso) {
        int yes = 1, no = 0;
        if (is_data) {
            int sndbuf = ZVP_FTP_SNDBUF_SZ;
            if (s_ftp_fn_sso(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, (socklen_t)sizeof(sndbuf)) == 0) {
                __atomic_store_n(&s_ftp_sndbuf_ok, 1, __ATOMIC_RELAXED);
                static volatile int s_logged_sndbuf = 0;
                if (s_ftp_fn_gso && !__atomic_exchange_n(&s_logged_sndbuf, 1, __ATOMIC_RELAXED)) {
                    int actual = 0;
                    socklen_t al = (socklen_t)sizeof(actual);
                    if (s_ftp_fn_gso(fd, SOL_SOCKET, SO_SNDBUF, &actual, &al) == 0) {
                        zvp_logf("[share] zc data SO_SNDBUF req=%d actual=%d", sndbuf, actual);
                    }
                }
            }
            (void)s_ftp_fn_sso(fd, IPPROTO_TCP, TCP_NODELAY, &no, (socklen_t)sizeof(no));
            (void)s_ftp_fn_sso(fd, IPPROTO_TCP, TCP_CORK, &yes, (socklen_t)sizeof(yes));
        } else {
            (void)s_ftp_fn_sso(fd, IPPROTO_TCP, TCP_NODELAY, &yes, (socklen_t)sizeof(yes));
            (void)s_ftp_fn_sso(fd, SOL_SOCKET, SO_KEEPALIVE, &yes, (socklen_t)sizeof(yes));
        }
    }

    int orig_fl = -1;
    if (s_ftp_fn_fc) {
        orig_fl = s_ftp_fn_fc(fd, F_GETFL, 0);
        if (orig_fl >= 0) (void)s_ftp_fn_fc(fd, F_SETFL, orig_fl | O_NONBLOCK);
    }

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons(port);
    sin.sin_addr.s_addr = ip_net;

    int rc = connect(fd, (struct sockaddr *)&sin, (socklen_t)sizeof(sin));
    if (rc != 0) {
        if (errno != EINPROGRESS) {
            zvp_logf("[share] zc connect(%s): connect fail errno=%d", is_data ? "data" : "ctrl", errno);
            (void)close(fd);
            return -1;
        }
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        int pr = poll(&pfd, 1u, timeout_ms);
        if (pr <= 0) {
            zvp_logf("[share] zc connect(%s): poll pr=%d errno=%d", is_data ? "data" : "ctrl", pr, errno);
            (void)close(fd);
            return -1;
        }
        int so_err = 0;
        socklen_t sl = (socklen_t)sizeof(so_err);
        if (s_ftp_fn_gso && (s_ftp_fn_gso(fd, SOL_SOCKET, SO_ERROR, &so_err, &sl) != 0 || so_err != 0)) {
            zvp_logf("[share] zc connect(%s): so_err=%d errno=%d", is_data ? "data" : "ctrl", so_err, errno);
            (void)close(fd);
            return -1;
        }
    }
    if (s_ftp_fn_fc && orig_fl >= 0) {
        (void)s_ftp_fn_fc(fd, F_SETFL, orig_fl);
    }
    if (s_ftp_fn_sso) {
        /* 使用显式 ILP32 布局，兼容相机 glibc 2.11.2 的 32-bit timeval */
        long tv[2];
        tv[0] = is_data ? 15L : 5L;
        tv[1] = 0L;
        (void)s_ftp_fn_sso(fd, SOL_SOCKET, SO_SNDTIMEO, tv, (socklen_t)sizeof(tv));
        (void)s_ftp_fn_sso(fd, SOL_SOCKET, SO_RCVTIMEO, tv, (socklen_t)sizeof(tv));
    }
    return fd;
}

static int zc_send_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t off = 0u;
    while (off < len && !s_ftp_stop) {
        ssize_t n = send(fd, p + off, len - off, MSG_NOSIGNAL);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        return -1;
    }
    return (off == len) ? 0 : -1;
}

static int zc_read_reply(int fd, char *buf, size_t cap, int timeout_ms)
{
    size_t pos = 0u;
    int code = -1;
    uint64_t deadline = zvp_monotonic_ms() + (uint64_t)timeout_ms;
    if (cap < 8u) return -1;

    while (!s_ftp_stop && pos + 1u < cap) {
        uint64_t now = zvp_monotonic_ms();
        if (now >= deadline) return -1;
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int rem = (int)(deadline - now);
        if (rem > 250) rem = 250;
        int pr = poll(&pfd, 1u, rem);
        if (pr == 0) continue;
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        ssize_t n = recv(fd, buf + pos, cap - 1u - pos, 0);
        if (n <= 0) return -1;
        pos += (size_t)n;
        buf[pos] = '\0';

        /* 检查最后一行是否为完整响应 "NNN ...\r\n" */
        if (pos >= 6u && buf[pos - 1u] == '\n') {
            char *line = buf;
            while (line < buf + pos) {
                char *nl = strchr(line, '\n');
                if (!nl) break;
                if ((nl - line) >= 4 &&
                    line[0] >= '0' && line[0] <= '9' &&
                    line[1] >= '0' && line[1] <= '9' &&
                    line[2] >= '0' && line[2] <= '9' &&
                    line[3] == ' ') {
                    code = (line[0] - '0') * 100 + (line[1] - '0') * 10 + (line[2] - '0');
                    return code;
                }
                line = nl + 1;
            }
        }
    }
    return code;
}

static int zc_send_cmd(int fd, const char *cmd, char *reply, size_t rcap, int timeout_ms)
{
    if (zc_send_all(fd, cmd, strlen(cmd)) != 0) return -1;
    return zc_read_reply(fd, reply, rcap, timeout_ms);
}

static bool zc_parse_pasv(const char *reply, uint32_t fallback_ip, uint32_t *out_ip, uint16_t *out_port)
{
    const char *lp = strchr(reply, '(');
    if (!lp) return false;
    const char *p = lp + 1;
    unsigned int vals[6] = { 0u, 0u, 0u, 0u, 0u, 0u };
    for (int i = 0; i < 6; ++i) {
        if (*p < '0' || *p > '9') return false;
        unsigned int v = 0u;
        while (*p >= '0' && *p <= '9') {
            v = v * 10u + (unsigned int)(*p - '0');
            if (v > 255u) return false;
            p++;
        }
        vals[i] = v;
        if (i < 5) {
            if (*p != ',') return false;
            p++;
        }
    }
    uint32_t ip = vals[0] | (vals[1] << 8) | (vals[2] << 16) | (vals[3] << 24);
    *out_ip = (ip == 0u) ? fallback_ip : ip;
    *out_port = (uint16_t)(vals[4] * 256u + vals[5]);
    return (*out_port > 0u);
}

static int zc_ensure_ctrl(ftp_worker_state_t *ws, const zvp_share_config_t *cfg,
                          uint32_t ip, uint16_t port, const char *dir)
{
    if (ws->zc_ctrl_fd >= 0 &&
        ws->zc_ip == ip && ws->zc_port == port &&
        strcmp(ws->zc_user, cfg->ftp_user) == 0 &&
        strcmp(ws->zc_pass, cfg->ftp_pass) == 0 &&
        strcmp(ws->zc_dir, dir) == 0) {
        return 0;
    }
    zc_close_ctrl(ws);
    int fd = zc_connect_ipv4(ip, port, 5000, false);
    if (fd < 0) return -1;

    char rbuf[512];
    int code = zc_read_reply(fd, rbuf, sizeof(rbuf), 5000);
    if (code != 220) {
        zvp_logf("[share] zc ctrl: banner code=%d errno=%d", code, errno);
        (void)close(fd);
        return -1;
    }
    char cmd[224];
    const char *user = cfg->ftp_user[0] ? cfg->ftp_user : "anonymous";
    const char *pass = cfg->ftp_pass[0] ? cfg->ftp_pass : "anonymous";
    snprintf(cmd, sizeof(cmd), "USER %s\r\n", user);
    code = zc_send_cmd(fd, cmd, rbuf, sizeof(rbuf), 4000);
    if (code == 331) {
        snprintf(cmd, sizeof(cmd), "PASS %s\r\n", pass);
        code = zc_send_cmd(fd, cmd, rbuf, sizeof(rbuf), 4000);
    }
    if (code != 230) {
        zvp_logf("[share] zc ctrl: auth code=%d", code);
        (void)close(fd);
        return -1;
    }
    code = zc_send_cmd(fd, "TYPE I\r\n", rbuf, sizeof(rbuf), 4000);
    if (code != 200) {
        zvp_logf("[share] zc ctrl: TYPE I code=%d", code);
        (void)close(fd);
        return -1;
    }
    if (dir[0] && strcmp(dir, "/") != 0) {
        snprintf(cmd, sizeof(cmd), "CWD %s\r\n", dir);
        code = zc_send_cmd(fd, cmd, rbuf, sizeof(rbuf), 4000);
        if (code != 250) {
            zvp_logf("[share] zc ctrl: CWD '%s' code=%d", dir, code);
            (void)close(fd);
            return -1;
        }
    }
    ws->zc_ctrl_fd = fd;
    ws->zc_ip = ip;
    ws->zc_port = port;
    snprintf(ws->zc_user, sizeof(ws->zc_user), "%s", cfg->ftp_user);
    snprintf(ws->zc_pass, sizeof(ws->zc_pass), "%s", cfg->ftp_pass);
    snprintf(ws->zc_dir, sizeof(ws->zc_dir), "%s", dir);
    return 0;
}

/* 直写零拷贝 PASV 上传：直接从 ws->buf[slot] send() + TCP_CORK=1，跳过 libcurl 额外 1MB memcpy */
static int zc_perform_upload(ftp_worker_state_t *ws, zvp_share_ctx_t *ctx,
                             const zvp_share_config_t *cfg, const zvp_share_media_item_t *item,
                             ftp_read_state_t *rs)
{
    uint32_t ip = 0u, data_ip = 0u;
    uint16_t port = 0u, data_port = 0u;
    char dir[160];
    if (zc_parse_ftp_url(cfg, &ip, &port, dir, sizeof(dir)) != 0) return -2;

    uint64_t t_zc0 = zvp_monotonic_ms();
    char rbuf[512];
    int code = -1;
    /* 若复用持久控制连接遇到闲置断开，自动重连并重试一次 PASV，保持 zc=1 零拷贝 */
    for (int attempt = 0; attempt < 2 && !s_ftp_stop; ++attempt) {
        bool reused = (ws->zc_ctrl_fd >= 0);
        if (zc_ensure_ctrl(ws, cfg, ip, port, dir) != 0) return -1;
        code = zc_send_cmd(ws->zc_ctrl_fd, "PASV\r\n", rbuf, sizeof(rbuf), 4000);
        if (code == 227 && zc_parse_pasv(rbuf, ip, &data_ip, &data_port)) {
            break;
        }
        zvp_logf("[share] zc: PASV fail code=%d port=%u reused=%d", code, (unsigned)data_port, reused ? 1 : 0);
        zc_close_ctrl(ws);
        if (!reused || attempt == 1) return -1;
    }
    if (code != 227) return -1;

    /* 与 libcurl 默认 FTP_SKIP_PASV_IP=1 一致：始终直连控制连接 IP，避免服务端多网卡返回不可达 IP (ENETUNREACH) */
    (void)data_ip;
    int dfd = zc_connect_ipv4(ip, data_port, 5000, true);
    if (dfd < 0) {
        zvp_logf("[share] zc: data connect fail port=%u (pasv_ip=%u.%u.%u.%u)",
                 (unsigned)data_port,
                 (unsigned)(data_ip & 0xffu), (unsigned)((data_ip >> 8) & 0xffu),
                 (unsigned)((data_ip >> 16) & 0xffu), (unsigned)((data_ip >> 24) & 0xffu));
        zc_close_ctrl(ws);
        return -1;
    }

    char cmd[192];
    snprintf(cmd, sizeof(cmd), "STOR %s\r\n", item->name);
    code = zc_send_cmd(ws->zc_ctrl_fd, cmd, rbuf, sizeof(rbuf), 5000);
    if (code != 125 && code != 150) {
        zvp_logf("[share] zc: STOR fail code=%d", code);
        (void)close(dfd);
        zc_close_ctrl(ws);
        return -1;
    }
    uint64_t t_send0 = zvp_monotonic_ms();
    rs->t_ctrl_ms = t_send0 - t_zc0;

    /* Serialize bulk TCP send across w0/w1: eliminates OpenList GOMAXPROCS=1 dual-STOR starvation
     * while keeping open_ro/read_ro prefetch + PASV/STOR ctrl + r226 wait 100% overlapped! */
    pthread_mutex_lock(&s_tx_lock);
    uint64_t t_tx0 = zvp_monotonic_ms();
    pthread_mutex_lock(&ws->pp_lock);
    int eof_now = ws->pp_job_eof ? 1 : 0;
    __atomic_store_n(&s_tx_active_eof, eof_now, __ATOMIC_RELEASE);
    __atomic_store_n(&s_tx_active_wid, (int)ws->wid, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&ws->pp_lock);

    bool ok = true;
    while (!s_ftp_stop) {
        pthread_mutex_lock(&ws->pp_lock);
        if (ws->filled == 0u && !ws->pp_job_eof && !ws->pp_job_stop && !s_ftp_stop) {
            uint64_t tw0 = zvp_monotonic_ms();
            rs->pp_stalls++;
            while (ws->filled == 0u && !ws->pp_job_eof && !ws->pp_job_stop && !s_ftp_stop) {
                ws->pp_cons_waiting = true;
                pthread_cond_wait(&ws->pp_cond, &ws->pp_lock);
                ws->pp_cons_waiting = false;
            }
            rs->pp_wait_ms += (zvp_monotonic_ms() - tw0);
        }
        if (ws->filled == 0u) {
            if (ws->pp_job_err < 0 || s_ftp_stop) ok = false;
            pthread_mutex_unlock(&ws->pp_lock);
            break;
        }
        uint32_t slot = ws->tail;
        size_t len = ws->len[slot];
        uint8_t *src = ws->buf[slot];
        pthread_mutex_unlock(&ws->pp_lock);

        if (zc_send_all(dfd, src, len) != 0) {
            ok = false;
            break;
        }
        rs->sent_bytes += (uint64_t)len;

        pthread_mutex_lock(&ws->pp_lock);
        ws->tail = (slot + 1u) % ws->slots;
        ws->filled--;
        if (ws->pp_prod_waiting) {
            pthread_cond_signal(&ws->pp_cond);
        }
        pthread_mutex_unlock(&ws->pp_lock);

        uint64_t now = zvp_monotonic_ms();
        if (ws->wid == 0u && (now - rs->last_ui_ms >= 250u || rs->sent_bytes >= rs->total_size)) {
            rs->last_ui_ms = now;
            ctx->ftp_cur_sent_bytes = rs->sent_bytes;
            uint64_t elapsed = (now > rs->start_ms) ? (now - rs->start_ms) : 1u;
            uint32_t kbps = (uint32_t)((rs->sent_bytes * 1000u) / (elapsed * 1024u));
            __atomic_store_n(&ctx->ftp_last_kbps, kbps, __ATOMIC_RELAXED);
            uint32_t pct = (rs->total_size > 0u)
                ? (uint32_t)((rs->sent_bytes * 100u) / rs->total_size) : 0u;
            if (pct > 100u) pct = 100u;
            pthread_mutex_lock(&s_ftp_lock);
            snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text),
                     "%s %u%% (%uKB/s)", ctx->ftp_cur_file, (unsigned)pct, (unsigned)kbps);
            pthread_mutex_unlock(&s_ftp_lock);
        }
    }

    if (s_ftp_fn_sso) {
        int zero = 0;
        (void)s_ftp_fn_sso(dfd, IPPROTO_TCP, TCP_CORK, &zero, (socklen_t)sizeof(zero));
    }
    (void)close(dfd);
    uint64_t t_send1 = zvp_monotonic_ms();
    __atomic_store_n(&s_tx_active_wid, -1, __ATOMIC_RELEASE);
    __atomic_store_n(&s_tx_active_eof, 0, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&s_tx_lock);
    rs->t_send_ms = t_send1 - t_tx0;

    if (!ok) {
        zvp_logf("[share] zc: send fail sent=%llu/%llu errno=%d",
                 (unsigned long long)rs->sent_bytes, (unsigned long long)rs->total_size, errno);
        zc_close_ctrl(ws);
        return -1;
    }
    /* 数据已完整进入内核并关闭 dfd：先释放预读线程和 SD 句柄，避免等待 226 期间占住卡锁 */
    if (rs->pp_active) {
        ftp_pp_end(ws, rs);
        rs->pp_active = false;
    }
    if (rs->fh >= 0 && ctx->ops.close_ro) {
        (void)ctx->ops.close_ro(rs->fh);
        rs->fh = -1;
    }
    uint64_t t_r0 = zvp_monotonic_ms();
    code = zc_read_reply(ws->zc_ctrl_fd, rbuf, sizeof(rbuf), 10000);
    rs->t_reply_ms = zvp_monotonic_ms() - t_r0;
    if (code != 226 && code != 250) {
        zvp_logf("[share] zc: final reply code=%d errno=%d r226=%llums",
                 code, errno, (unsigned long long)rs->t_reply_ms);
        zc_close_ctrl(ws);
        return -1;
    }
    return 0;
}

static int perform_single_upload(ftp_worker_state_t *ws, zvp_share_ctx_t *ctx,
                                 const zvp_share_media_item_t *item, bool use_epsv,
                                 uint64_t *out_sent_bytes)
{
    if (out_sent_bytes) *out_sent_bytes = 0u;
    if (!ws || !ctx || !item || !ctx->ops.open_ro || !ctx->ops.close_ro) return -EINVAL;
    ensure_sock_syms();

    zvp_share_config_t cfg;
    pthread_mutex_lock(&s_ftp_lock);
    cfg = ctx->cfg;
    pthread_mutex_unlock(&s_ftp_lock);

    char url[320];
    if (zvp_share_build_ftp_url(&cfg, item->name, url, sizeof(url)) != 0) {
        pthread_mutex_lock(&s_ftp_lock);
        snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text), "%s",
                 ZVP_TR("未配置有效 FTP URL", "Invalid FTP URL", "URL FTP không hợp lệ", "無効なFTP URL", "URL FTP ไม่ถูกต้อง", "URL FTP tidak valid", "未配置有效 FTP URL"));
        pthread_mutex_unlock(&s_ftp_lock);
        return -EINVAL;
    }

    uint64_t file_size = item->size_bytes;
    if (file_size == 0u && ctx->ops.stat_path) {
        uint64_t st_sz = 0u;
        if (ctx->ops.stat_path(item->path, &st_sz, NULL) == 0 && st_sz > 0u) {
            file_size = st_sz;
        }
    }

    zvp_logf("[share] ftp[w%u] upload start %s (%lluB) -> %s",
             (unsigned)ws->wid, item->name, (unsigned long long)file_size, url);
    int fh = -1;
    int orc = -1;
    static const useconds_t k_open_backoff[3] = { 150000u, 350000u, 700000u };
    for (int retry = 0; retry < 3 && !s_ftp_stop; ++retry) {
        orc = ctx->ops.open_ro(item->path, &fh);
        if (orc == 0 && fh >= 0) break;
        zvp_logf("[share] ftp[w%u] open_ro(%s) retry=%d rc=%d", (unsigned)ws->wid, item->path, retry, orc);
        usleep(k_open_backoff[retry]);
    }
    if (orc != 0 || fh < 0) {
        return orc ? orc : -ENOENT;
    }

    ensure_ftp_ring_bufs(ws);
    ftp_read_state_t rs;
    memset(&rs, 0, sizeof(rs));
    rs.ws = ws;
    rs.ctx = ctx;
    rs.fh = fh;
    rs.ra_buf = ws->buf[0];
    rs.ra_cap = ws->cap;
    rs.total_size = file_size;
    rs.start_ms = zvp_monotonic_ms();
    rs.last_ui_ms = rs.start_ms;

    if (file_size >= (256u * 1024u) && ws->slots >= 2u && ws->cap > 0u) {
        if (ftp_pp_begin(ws, ctx, fh)) {
            rs.pp_active = true;
            rs.pp_was_active = true;
        }
    }

    if (ws->wid == 0u) {
        pthread_mutex_lock(&s_ftp_lock);
        ctx->ftp_cur_total_bytes = file_size;
        ctx->ftp_cur_sent_bytes = 0u;
        snprintf(ctx->ftp_cur_file, sizeof(ctx->ftp_cur_file), "%s", item->name);
        snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text),
                 ZVP_TR("推送 %s...", "Uploading %s...", "Đang tải %s...", "%s 送信中...", "กำลังส่ง %s...", "Mengunggah %s...", "推送 %s..."), item->name);
        pthread_mutex_unlock(&s_ftp_lock);
    }

    /* 优先走零拷贝直写 PASV + TCP_CORK=1（跳过 libcurl 额外拷贝与每张重复 CWD/TYPE I） */
    int crc = -99;
    bool used_zc = false;
    if (!use_epsv && rs.pp_active && strncmp(cfg.ftp_url, "ftp://", 6) == 0) {
        int zrc = zc_perform_upload(ws, ctx, &cfg, item, &rs);
        if (zrc == 0) {
            crc = 0;
            used_zc = true;
        } else if (!s_ftp_stop) {
            zvp_logf("[share] ftp[w%u] zc fallback to curl for %s (zrc=%d sent=%llu)",
                     (unsigned)ws->wid, item->name, zrc, (unsigned long long)rs.sent_bytes);
            if (rs.sent_bytes > 0u || rs.fh < 0) {
                /* 已发送部分字节或已提前关句柄时，回退 libcurl 需重置预读线程并重开文件句柄 */
                if (rs.pp_active) {
                    ftp_pp_end(ws, &rs);
                    rs.pp_active = false;
                }
                if (rs.fh >= 0) {
                    (void)ctx->ops.close_ro(rs.fh);
                    rs.fh = -1;
                }
                if (ctx->ops.open_ro(item->path, &fh) != 0 || fh < 0) {
                    return -ENOENT;
                }
                rs.fh = fh;
                rs.ra_pos = 0u;
                rs.ra_len = 0u;
                rs.pp_pos = 0u;
                rs.pp_wait_ms = 0u;
                rs.pp_stalls = 0u;
                rs.sent_bytes = 0u;
                rs.eof = false;
                if (ftp_pp_begin(ws, ctx, fh)) {
                    rs.pp_active = true;
                }
            }
        }
    }

    const char *cerr = "";
    if (!used_zc) {
        if (!ensure_curl_loaded()) {
            if (rs.pp_active) ftp_pp_end(ws, &rs);
            if (rs.fh >= 0) (void)ctx->ops.close_ro(rs.fh);
            return -ENOSYS;
        }
        CURL *curl = acquire_reusable_curl(ws, &cfg, use_epsv);
        if (!curl) {
            if (rs.pp_active) ftp_pp_end(ws, &rs);
            if (rs.fh >= 0) (void)ctx->ops.close_ro(rs.fh);
            return -ENOMEM;
        }
        (void)s_curl_easy_setopt(curl, resolve_curl_opt("URL", 10002), url);
        (void)s_curl_easy_setopt(curl, resolve_curl_opt("READDATA", 10009), &rs);
        if (file_size > 0u && file_size <= 0x7FFFFFFFUL) {
            (void)s_curl_easy_setopt(curl, resolve_curl_opt("INFILESIZE", 14), (long)file_size);
        } else {
            (void)s_curl_easy_setopt(curl, resolve_curl_opt("INFILESIZE", 14), -1L);
        }
        crc = s_curl_easy_perform(curl);
        cerr = (crc != 0 && s_curl_easy_strerror) ? s_curl_easy_strerror(crc) : "";
    }

    if (rs.pp_active) {
        ftp_pp_end(ws, &rs);
    }

    if (rs.fh >= 0) {
        (void)ctx->ops.close_ro(rs.fh);
        rs.fh = -1;
    }

    if (crc == 0) {
        if (out_sent_bytes) *out_sent_bytes = rs.sent_bytes;
        uint64_t dt = zvp_monotonic_ms() - rs.start_ms;
        if (dt == 0u) dt = 1u;
        uint32_t kbps = (uint32_t)((rs.sent_bytes * 1000u) / (dt * 1024u));
        __atomic_store_n(&ctx->ftp_last_kbps, kbps, __ATOMIC_RELAXED);
        zvp_logf("[share] ftp[w%u] uploaded %s (%lluB in %llums, %uKB/s) [read=%llums pp=%d wait=%llums stalls=%u ring=%ux%uKB snd=%d zc=%d ctrl=%llums send=%llums r226=%llums] -> %s",
                 (unsigned)ws->wid, item->name, (unsigned long long)rs.sent_bytes,
                 (unsigned long long)dt, (unsigned)kbps,
                 (unsigned long long)rs.pp_read_ms, rs.pp_was_active ? 1 : 0,
                 (unsigned long long)rs.pp_wait_ms, (unsigned)rs.pp_stalls,
                 (unsigned)ws->slots, (unsigned)(ws->cap / 1024u),
                 __atomic_load_n(&s_ftp_sndbuf_ok, __ATOMIC_RELAXED), used_zc ? 1 : 0,
                 (unsigned long long)rs.t_ctrl_ms, (unsigned long long)rs.t_send_ms,
                 (unsigned long long)rs.t_reply_ms, url);
    } else {
        /* 失败后清理持久句柄，避免脏控制连接影响下一次重试 */
        reset_curl_handle(ws);
        zvp_logf("[share] ftp[w%u] upload fail %s rc=%d (%s) epsv=%d -> %s",
                 (unsigned)ws->wid, item->name, crc, cerr, use_epsv ? 1 : 0, url);
    }
    return crc;
}

/* Fsys_Open 写模式零阻塞事件队列：FTP 自动推送启用时即拍即传，彻底免扫盘 */
#define ZVP_FTP_HOOK_CAP  64u
#define ZVP_FTP_HOOK_MAX  128u

static struct {
    volatile int lock;
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    char paths[ZVP_FTP_HOOK_CAP][ZVP_FTP_HOOK_MAX];
} g_ftp_hook_q;

static volatile int s_ftp_auto_active = 0;

static bool hook_ascii_ieq4(const char *a, const char *b)
{
    for (int i = 0; i < 4; ++i) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb) return false;
    }
    return true;
}

static bool hook_is_dcim_photo_path(const char *path, size_t *out_len)
{
    if (!path || !path[0]) return false;
    size_t n = strlen(path);
    if (n < 9u || n >= ZVP_FTP_HOOK_MAX) return false;
    bool ext_ok = hook_ascii_ieq4(path + n - 4u, ".jpg") ||
                  hook_ascii_ieq4(path + n - 4u, ".arw") ||
                  (n >= 10u && (path[n - 5u] == '.') &&
                   hook_ascii_ieq4(path + n - 4u, "jpeg"));
    if (!ext_ok) return false;
    for (size_t i = 0u; i + 5u < n; ++i) {
        if ((i == 0u || path[i - 1u] == '/' || path[i - 1u] == '\\') &&
            hook_ascii_ieq4(path + i, "dcim") &&
            (path[i + 4u] == '/' || path[i + 4u] == '\\')) {
            if (out_len) *out_len = n;
            return true;
        }
    }
    return false;
}

void zvp_share_ftp_note_photo_write(const char *path, int mode)
{
    /* Fsys_Open mode: bit1 (0x02) = 写；典型 6 = write|create；未开启 FTP 自动推时 1 条指令返回 */
    if (!__atomic_load_n(&s_ftp_auto_active, __ATOMIC_RELAXED)) return;
    if (!path || (mode & 2) == 0) return;
    size_t plen = 0u;
    if (!hook_is_dcim_photo_path(path, &plen)) return;

    uint32_t spins = 0u;
    while (__sync_lock_test_and_set(&g_ftp_hook_q.lock, 1)) {
        if (++spins >= 64u) {
            spins = 0u;
            (void)sched_yield();
        }
    }
    if (g_ftp_hook_q.count >= ZVP_FTP_HOOK_CAP) {
        g_ftp_hook_q.head = (g_ftp_hook_q.head + 1u) % ZVP_FTP_HOOK_CAP;
        g_ftp_hook_q.count--;
    }
    uint32_t idx = g_ftp_hook_q.tail;
    memcpy(g_ftp_hook_q.paths[idx], path, plen + 1u);
    g_ftp_hook_q.tail = (idx + 1u) % ZVP_FTP_HOOK_CAP;
    g_ftp_hook_q.count++;
    __sync_lock_release(&g_ftp_hook_q.lock);
}

/* ============================================================================
 * Zero-SD-read RAM -> Wi-Fi live streaming engine
 * Captures sequential DCIM .JPG writes from Fsys_Write into on-demand chunks
 * (hard-capped at 24 MB total across both workers, safe on 128 MB camera with
 * ~36 MB free+reclaimable page cache) and streams straight out over TCP while Sony
 * writes to SD. Each chunk is freed the instant send() completes.
 * Holds only the trailing 64 KB until Fsys_Close, then fetches the exact file
 * size via one stat_path call to strip FAT32 32 KB sector alignment padding.
 * Any miss/abort/OOM/non-JPEG falls back seamlessly to the SD path.
 * ========================================================================== */
#define ZVP_RAM_SLOTS       2u
#define ZVP_RAM_BUDGET_B     (24u * 1024u * 1024u)
#define ZVP_RAM_ENTRY_FREE_B (14u * 1024u * 1024u)
#define ZVP_RAM_CHUNK_MAX_B (8u * 1024u * 1024u)
#define ZVP_RAM_FILE_MAX_B  (24u * 1024u * 1024u)
#define ZVP_RAM_TAIL_HOLD_B (65536u)

typedef struct ftp_ram_chunk {
    uint8_t              *data;
    size_t                len;
    size_t                off;
    struct ftp_ram_chunk *next;
} ftp_ram_chunk_t;

typedef struct ftp_ram_slot {
    bool             in_use;
    bool             claimed;
    bool             worker_busy;
    bool             closed;
    bool             aborted;
    int              fh;
    uint64_t         open_ms;
    uint64_t         close_ms;
    uint64_t         total_written;
    uint64_t         total_sent;
    uint32_t         chunks_total;
    size_t           cur_bytes;
    size_t           peak_bytes;
    ftp_ram_chunk_t *head;
    ftp_ram_chunk_t *tail;
    pthread_cond_t   cond;
    char             path[ZVP_FTP_HOOK_MAX];
    char             name[48];
} ftp_ram_slot_t;

static pthread_mutex_t s_ram_lock = PTHREAD_MUTEX_INITIALIZER;
static ftp_ram_slot_t  s_ram_slots[ZVP_RAM_SLOTS] = {
    { .fh = -1, .cond = PTHREAD_COND_INITIALIZER },
    { .fh = -1, .cond = PTHREAD_COND_INITIALIZER },
};
static volatile int    s_ram_active_fh[ZVP_RAM_SLOTS] = { -1, -1 };
static volatile size_t s_ram_used_bytes = 0u;

static bool hook_is_dcim_jpg_path(const char *path, size_t *out_len)
{
    if (!path || !path[0]) return false;
    size_t n = strlen(path);
    if (n < 9u || n >= ZVP_FTP_HOOK_MAX) return false;
    bool ext_ok = hook_ascii_ieq4(path + n - 4u, ".jpg") ||
                  (n >= 10u && (path[n - 5u] == '.') &&
                   hook_ascii_ieq4(path + n - 4u, "jpeg"));
    if (!ext_ok) return false;
    for (size_t i = 0u; i + 5u < n; ++i) {
        if ((i == 0u || path[i - 1u] == '/' || path[i - 1u] == '\\') &&
            hook_ascii_ieq4(path + i, "dcim") &&
            (path[i + 4u] == '/' || path[i + 4u] == '\\')) {
            if (out_len) *out_len = n;
            return true;
        }
    }
    return false;
}

static void ram_free_slot_chunks_locked(ftp_ram_slot_t *s)
{
    ftp_ram_chunk_t *c = s->head;
    while (c) {
        ftp_ram_chunk_t *nx = c->next;
        size_t clen = c->len;
        if (c->data) free(c->data);
        free(c);
        if (clen > 0u) {
            size_t prev = __atomic_load_n(&s_ram_used_bytes, __ATOMIC_RELAXED);
            size_t sub = (prev >= clen) ? clen : prev;
            __atomic_sub_fetch(&s_ram_used_bytes, sub, __ATOMIC_RELEASE);
        }
        c = nx;
    }
    s->head = NULL;
    s->tail = NULL;
    s->cur_bytes = 0u;
}

static void ram_normalize_path(const char *in, char *out, size_t cap)
{
    if (!in || !out || cap == 0u) return;
    size_t i = 0u;
    for (; in[i] != '\0' && i + 1u < cap; ++i) {
        out[i] = (in[i] == '\\') ? '/' : in[i];
    }
    out[i] = '\0';
}

static bool ram_path_is_active(const char *norm_path)
{
    if (!norm_path || !norm_path[0]) return false;
    bool active = false;
    pthread_mutex_lock(&s_ram_lock);
    for (uint32_t i = 0u; i < ZVP_RAM_SLOTS; ++i) {
        if (s_ram_slots[i].in_use && !s_ram_slots[i].aborted &&
            strcmp(s_ram_slots[i].path, norm_path) == 0) {
            active = true;
            break;
        }
    }
    pthread_mutex_unlock(&s_ram_lock);
    return active;
}

static void ram_sweep_stale_locked(uint64_t now_ms)
{
    for (uint32_t i = 0u; i < ZVP_RAM_SLOTS; ++i) {
        ftp_ram_slot_t *s = &s_ram_slots[i];
        if (!s->in_use) continue;
        if (!s->closed && !s->aborted && (now_ms - s->open_ms > 15000u)) {
            s->aborted = true;
            __atomic_store_n(&s_ram_active_fh[i], -1, __ATOMIC_RELEASE);
            pthread_cond_broadcast(&s->cond);
        }
        if (s->aborted && !s->worker_busy) {
            ram_free_slot_chunks_locked(s);
            __atomic_store_n(&s_ram_active_fh[i], -1, __ATOMIC_RELEASE);
            s->in_use = false;
            s->claimed = false;
            s->fh = -1;
            s->path[0] = '\0';
        }
    }
}

void zvp_share_ftp_note_photo_open_fh(const char *path, int mode, int fh)
{
    if (!__atomic_load_n(&s_ftp_auto_active, __ATOMIC_RELAXED)) return;
    if (!path || (mode & 2) == 0 || fh < 0) return;
    size_t plen = 0u;
    if (!hook_is_dcim_jpg_path(path, &plen)) return;
    /* Only claim a RAM slot when >=14MB of the 24MB budget is free (lets back-to-back ~13MB shots overlap in RAM) */
    if (__atomic_load_n(&s_ram_used_bytes, __ATOMIC_RELAXED) > (ZVP_RAM_BUDGET_B - ZVP_RAM_ENTRY_FREE_B)) return;

    char norm[ZVP_FTP_HOOK_MAX];
    ram_normalize_path(path, norm, sizeof(norm));
    const char *sl = strrchr(norm, '/');
    const char *nm = sl ? (sl + 1) : norm;
    uint64_t now_ms = zvp_monotonic_ms();

    bool reserved = false;
    pthread_mutex_lock(&s_ram_lock);
    ram_sweep_stale_locked(now_ms);
    for (uint32_t i = 0u; i < ZVP_RAM_SLOTS; ++i) {
        ftp_ram_slot_t *s = &s_ram_slots[i];
        if (!s->in_use && !s->worker_busy) {
            s->in_use = true;
            s->claimed = false;
            s->worker_busy = false;
            s->closed = false;
            s->aborted = false;
            s->fh = fh;
            s->open_ms = now_ms;
            s->close_ms = 0u;
            s->total_written = 0u;
            s->total_sent = 0u;
            s->chunks_total = 0u;
            s->cur_bytes = 0u;
            s->peak_bytes = 0u;
            s->head = NULL;
            s->tail = NULL;
            snprintf(s->path, sizeof(s->path), "%s", norm);
            snprintf(s->name, sizeof(s->name), "%s", nm);
            __atomic_store_n(&s_ram_active_fh[i], fh, __ATOMIC_RELEASE);
            reserved = true;
            break;
        }
    }
    pthread_mutex_unlock(&s_ram_lock);
    (void)reserved;
}

void zvp_share_ftp_note_fsys_write_pre(int fh, const void *buf, unsigned int size)
{
    if (!__atomic_load_n(&s_ftp_auto_active, __ATOMIC_RELAXED)) return;
    if (fh < 0 || !buf || size == 0u) return;
    if (__atomic_load_n(&s_ram_active_fh[0], __ATOMIC_RELAXED) != fh &&
        __atomic_load_n(&s_ram_active_fh[1], __ATOMIC_RELAXED) != fh) {
        return;
    }

    int slot_idx = -1;
    uint32_t seq_idx = 0u;
    uint64_t cur_written = 0u;
    pthread_mutex_lock(&s_ram_lock);
    for (uint32_t i = 0u; i < ZVP_RAM_SLOTS; ++i) {
        ftp_ram_slot_t *s = &s_ram_slots[i];
        if (s->in_use && !s->aborted && !s->closed && s->fh == fh) {
            slot_idx = (int)i;
            seq_idx = s->chunks_total;
            cur_written = s->total_written;
            break;
        }
    }
    if (slot_idx < 0) {
        pthread_mutex_unlock(&s_ram_lock);
        return;
    }
    if (size > ZVP_RAM_CHUNK_MAX_B || cur_written + (uint64_t)size > ZVP_RAM_FILE_MAX_B) {
        ftp_ram_slot_t *s = &s_ram_slots[slot_idx];
        s->aborted = true;
        __atomic_store_n(&s_ram_active_fh[slot_idx], -1, __ATOMIC_RELEASE);
        pthread_cond_broadcast(&s->cond);
        pthread_mutex_unlock(&s_ram_lock);
        return;
    }
    /* First chunk must be a real JPEG (SOI FF D8 FF) */
    if (seq_idx == 0u) {
        const uint8_t *b = (const uint8_t *)buf;
        if (size < 4u || b[0] != 0xFFu || b[1] != 0xD8u || b[2] != 0xFFu) {
            ftp_ram_slot_t *s = &s_ram_slots[slot_idx];
            s->aborted = true;
            __atomic_store_n(&s_ram_active_fh[slot_idx], -1, __ATOMIC_RELEASE);
            pthread_cond_broadcast(&s->cond);
            pthread_mutex_unlock(&s_ram_lock);
            return;
        }
    }
    pthread_mutex_unlock(&s_ram_lock);

    /* Reserve global RAM budget atomically before malloc/memcpy (outside locks) */
    size_t used_after = __atomic_add_fetch(&s_ram_used_bytes, (size_t)size, __ATOMIC_ACQ_REL);
    if (used_after > ZVP_RAM_BUDGET_B) {
        __atomic_sub_fetch(&s_ram_used_bytes, (size_t)size, __ATOMIC_RELEASE);
        pthread_mutex_lock(&s_ram_lock);
        ftp_ram_slot_t *s = &s_ram_slots[slot_idx];
        if (s->in_use && s->fh == fh && !s->aborted) {
            s->aborted = true;
            __atomic_store_n(&s_ram_active_fh[slot_idx], -1, __ATOMIC_RELEASE);
            pthread_cond_broadcast(&s->cond);
        }
        pthread_mutex_unlock(&s_ram_lock);
        return;
    }

    ftp_ram_chunk_t *ch = (ftp_ram_chunk_t *)malloc(sizeof(*ch));
    uint8_t *data = ch ? (uint8_t *)malloc((size_t)size) : NULL;
    if (!ch || !data) {
        if (data) free(data);
        if (ch) free(ch);
        __atomic_sub_fetch(&s_ram_used_bytes, (size_t)size, __ATOMIC_RELEASE);
        pthread_mutex_lock(&s_ram_lock);
        ftp_ram_slot_t *s = &s_ram_slots[slot_idx];
        if (s->in_use && s->fh == fh && !s->aborted) {
            s->aborted = true;
            __atomic_store_n(&s_ram_active_fh[slot_idx], -1, __ATOMIC_RELEASE);
            pthread_cond_broadcast(&s->cond);
        }
        pthread_mutex_unlock(&s_ram_lock);
        return;
    }

    /* Copy Sony's RAM JPEG chunk (~8 ms for 4 MB) before SD write blocks */
    memcpy(data, buf, (size_t)size);
    ch->data = data;
    ch->len = (size_t)size;
    ch->off = 0u;
    ch->next = NULL;

    bool wake_worker = false;
    pthread_mutex_lock(&s_ram_lock);
    ftp_ram_slot_t *s = &s_ram_slots[slot_idx];
    if (s->in_use && s->fh == fh && !s->aborted && !s->closed) {
        if (s->tail) {
            s->tail->next = ch;
        } else {
            s->head = ch;
        }
        s->tail = ch;
        s->total_written += (uint64_t)size;
        s->chunks_total++;
        s->cur_bytes += (size_t)size;
        if (s->cur_bytes > s->peak_bytes) s->peak_bytes = s->cur_bytes;
        wake_worker = (!s->claimed && s->chunks_total == 1u);
        pthread_cond_signal(&s->cond);
        ch = NULL;
    }
    pthread_mutex_unlock(&s_ram_lock);

    if (ch) {
        free(ch->data);
        free(ch);
        __atomic_sub_fetch(&s_ram_used_bytes, (size_t)size, __ATOMIC_RELEASE);
    } else if (wake_worker) {
        /* Wake an idle FTP worker immediately on Chunk 0 so ctrl overlaps SD write! */
        pthread_mutex_lock(&s_ftp_lock);
        pthread_cond_signal(&s_q_cond);
        pthread_mutex_unlock(&s_ftp_lock);
    }
}

void zvp_share_ftp_note_fsys_write_post(int fh, unsigned int size, int rc)
{
    if (rc == (int)size) return;
    if (!__atomic_load_n(&s_ftp_auto_active, __ATOMIC_RELAXED)) return;
    if (fh < 0) return;
    if (__atomic_load_n(&s_ram_active_fh[0], __ATOMIC_RELAXED) != fh &&
        __atomic_load_n(&s_ram_active_fh[1], __ATOMIC_RELAXED) != fh) {
        return;
    }
    pthread_mutex_lock(&s_ram_lock);
    for (uint32_t i = 0u; i < ZVP_RAM_SLOTS; ++i) {
        ftp_ram_slot_t *s = &s_ram_slots[i];
        if (s->in_use && s->fh == fh && !s->aborted) {
            s->aborted = true;
            __atomic_store_n(&s_ram_active_fh[i], -1, __ATOMIC_RELEASE);
            pthread_cond_broadcast(&s->cond);
        }
    }
    pthread_mutex_unlock(&s_ram_lock);
}

void zvp_share_ftp_note_fsys_close(int fh)
{
    if (fh < 0) return;
    if (__atomic_load_n(&s_ram_active_fh[0], __ATOMIC_RELAXED) != fh &&
        __atomic_load_n(&s_ram_active_fh[1], __ATOMIC_RELAXED) != fh) {
        return;
    }
    bool need_wake = false;
    uint64_t now_ms = zvp_monotonic_ms();
    pthread_mutex_lock(&s_ram_lock);
    for (uint32_t i = 0u; i < ZVP_RAM_SLOTS; ++i) {
        ftp_ram_slot_t *s = &s_ram_slots[i];
        if (s->in_use && s->fh == fh) {
            s->closed = true;
            s->close_ms = now_ms;
            __atomic_store_n(&s_ram_active_fh[i], -1, __ATOMIC_RELEASE);
            pthread_cond_broadcast(&s->cond);
            need_wake = (!s->claimed && !s->aborted && s->chunks_total > 0u);
        }
    }
    pthread_mutex_unlock(&s_ram_lock);
    if (need_wake) {
        pthread_mutex_lock(&s_ftp_lock);
        pthread_cond_signal(&s_q_cond);
        pthread_mutex_unlock(&s_ftp_lock);
    }
}

static bool ram_has_ready_job(void)
{
    bool found = false;
    pthread_mutex_lock(&s_ram_lock);
    for (uint32_t i = 0u; i < ZVP_RAM_SLOTS; ++i) {
        ftp_ram_slot_t *s = &s_ram_slots[i];
        if (s->in_use && !s->claimed && !s->worker_busy && !s->aborted && s->chunks_total > 0u) {
            found = true;
            break;
        }
    }
    pthread_mutex_unlock(&s_ram_lock);
    return found;
}

static ftp_ram_slot_t *ram_claim_job(zvp_share_media_item_t *out_item)
{
    ftp_ram_slot_t *picked = NULL;
    pthread_mutex_lock(&s_ram_lock);
    ram_sweep_stale_locked(zvp_monotonic_ms());
    for (uint32_t i = 0u; i < ZVP_RAM_SLOTS; ++i) {
        ftp_ram_slot_t *s = &s_ram_slots[i];
        if (s->in_use && !s->claimed && !s->worker_busy && !s->aborted && s->chunks_total > 0u) {
            if (!picked || s->open_ms < picked->open_ms) {
                picked = s;
            }
        }
    }
    if (picked) {
        picked->claimed = true;
        picked->worker_busy = true;
        if (out_item) {
            memset(out_item, 0, sizeof(*out_item));
            snprintf(out_item->path, sizeof(out_item->path), "%s", picked->path);
            snprintf(out_item->name, sizeof(out_item->name), "%s", picked->name);
            out_item->kind = (uint8_t)ZVP_MEDIA_JPG;
            out_item->size_bytes = picked->total_written;
        }
    }
    pthread_mutex_unlock(&s_ram_lock);
    return picked;
}

static void ram_release_slot(ftp_ram_slot_t *slot)
{
    if (!slot) return;
    uint32_t idx = (uint32_t)(slot - s_ram_slots);
    pthread_mutex_lock(&s_ram_lock);
    ram_free_slot_chunks_locked(slot);
    slot->worker_busy = false;
    slot->claimed = false;
    slot->aborted = true;
    __atomic_store_n(&s_ram_active_fh[idx], -1, __ATOMIC_RELEASE);
    slot->in_use = false;
    slot->fh = -1;
    slot->path[0] = '\0';
    pthread_mutex_unlock(&s_ram_lock);
}

static void ram_shutdown_all(void)
{
    pthread_mutex_lock(&s_ram_lock);
    for (uint32_t i = 0u; i < ZVP_RAM_SLOTS; ++i) {
        ftp_ram_slot_t *s = &s_ram_slots[i];
        s->aborted = true;
        __atomic_store_n(&s_ram_active_fh[i], -1, __ATOMIC_RELEASE);
        pthread_cond_broadcast(&s->cond);
        if (!s->worker_busy) {
            ram_free_slot_chunks_locked(s);
            s->in_use = false;
            s->claimed = false;
            s->fh = -1;
            s->path[0] = '\0';
        }
    }
    pthread_mutex_unlock(&s_ram_lock);
}

/* Stream live JPEG directly from RAM chunks -> TCP (zero SD reads!) */
static int ram_perform_upload(ftp_worker_state_t *ws, zvp_share_ctx_t *ctx,
                              ftp_ram_slot_t *slot, uint64_t *out_sent_bytes)
{
    if (out_sent_bytes) *out_sent_bytes = 0u;
    if (!ws || !ctx || !slot) return -EINVAL;
    ensure_sock_syms();

    zvp_share_config_t cfg;
    pthread_mutex_lock(&s_ftp_lock);
    cfg = ctx->cfg;
    pthread_mutex_unlock(&s_ftp_lock);
    if (strncmp(cfg.ftp_url, "ftp://", 6) != 0) return -EINVAL;

    uint32_t ip = 0u, data_ip = 0u;
    uint16_t port = 0u, data_port = 0u;
    char dir[160];
    if (zc_parse_ftp_url(&cfg, &ip, &port, dir, sizeof(dir)) != 0) return -EINVAL;

    char url[320];
    if (zvp_share_build_ftp_url(&cfg, slot->name, url, sizeof(url)) != 0) return -EINVAL;

    uint64_t start_ms = zvp_monotonic_ms();
    uint64_t open_ms = slot->open_ms;
    zvp_logf("[share] ftp[w%u] RAM start %s (e2e_open=%llums used=%uKB) -> %s",
             (unsigned)ws->wid, slot->name,
             (unsigned long long)((start_ms >= open_ms) ? (start_ms - open_ms) : 0u),
             (unsigned)(__atomic_load_n(&s_ram_used_bytes, __ATOMIC_RELAXED) / 1024u), url);

    if (ws->wid == 0u) {
        pthread_mutex_lock(&s_ftp_lock);
        ctx->ftp_cur_total_bytes = 0u;
        ctx->ftp_cur_sent_bytes = 0u;
        snprintf(ctx->ftp_cur_file, sizeof(ctx->ftp_cur_file), "%s", slot->name);
        snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text),
                 ZVP_TR("直推 %s...", "Live %s...", "Trực tiếp %s...", "%s ライブ送信...", "ส่งสด %s...", "Langsung %s...", "直推 %s..."), slot->name);
        pthread_mutex_unlock(&s_ftp_lock);
    }

    uint64_t t_zc0 = zvp_monotonic_ms();
    char rbuf[512];
    int code = -1;
    for (int attempt = 0; attempt < 2 && !s_ftp_stop; ++attempt) {
        bool reused = (ws->zc_ctrl_fd >= 0);
        if (zc_ensure_ctrl(ws, &cfg, ip, port, dir) != 0) return 7;
        code = zc_send_cmd(ws->zc_ctrl_fd, "PASV\r\n", rbuf, sizeof(rbuf), 4000);
        if (code == 227 && zc_parse_pasv(rbuf, ip, &data_ip, &data_port)) {
            break;
        }
        zc_close_ctrl(ws);
        if (!reused || attempt == 1) return 7;
    }
    if (code != 227) return 7;

    (void)data_ip;
    int dfd = zc_connect_ipv4(ip, data_port, 5000, true);
    if (dfd < 0) {
        zc_close_ctrl(ws);
        return 7;
    }

    char cmd[192];
    snprintf(cmd, sizeof(cmd), "STOR %s\r\n", slot->name);
    code = zc_send_cmd(ws->zc_ctrl_fd, cmd, rbuf, sizeof(rbuf), 5000);
    if (code != 125 && code != 150) {
        (void)close(dfd);
        zc_close_ctrl(ws);
        return -1;
    }
    uint64_t t_send0 = zvp_monotonic_ms();
    uint64_t t_ctrl_ms = t_send0 - t_zc0;
    uint64_t wait_ms = 0u, stat_ms = 0u, exact_size = 0u;
    const char *stat_src = "none";
    uint64_t sent_bytes = 0u;
    bool ok = true;
    uint32_t chunks_seen = 0u;
    size_t peak_bytes = 0u;
    uint64_t last_ui_ms = t_send0;

    /* Match zc_perform_upload: serialize whole-file bulk TX across w0/w1 so two overlapping RAM STORs
     * never interleave and trigger OpenList GOMAXPROCS=1 stalls (e.g. _DSC3571 r226=10s). */
    pthread_mutex_lock(&s_tx_lock);

    while (!s_ftp_stop) {
        ftp_ram_chunk_t *ch = NULL;
        size_t to_send = 0u;
        bool is_closed = false;
        bool is_aborted = false;
        uint64_t total_written = 0u;

        pthread_mutex_lock(&s_ram_lock);
        for (;;) {
            if (s_ftp_stop || slot->aborted) {
                is_aborted = true;
                break;
            }
            is_closed = slot->closed;
            total_written = slot->total_written;
            chunks_seen = slot->chunks_total;
            peak_bytes = slot->peak_bytes;

            uint64_t buffered = (total_written > sent_bytes) ? (total_written - sent_bytes) : 0u;
            if (is_closed && exact_size > 0u && sent_bytes >= exact_size) {
                break;
            }
            /* Stream all bulk bytes BEFORE querying stat_path; only resolve exact size on the final <=64KB tail */
            if (is_closed && exact_size == 0u && buffered <= ZVP_RAM_TAIL_HOLD_B) {
                break;
            }
            uint64_t avail = (exact_size > 0u)
                ? ((exact_size > sent_bytes) ? (exact_size - sent_bytes) : 0u)
                : ((buffered > ZVP_RAM_TAIL_HOLD_B) ? (buffered - ZVP_RAM_TAIL_HOLD_B) : 0u);
            if (avail > 0u && slot->head) {
                ch = slot->head;
                size_t ch_rem = ch->len - ch->off;
                to_send = (avail < (uint64_t)ch_rem) ? (size_t)avail : ch_rem;
                break;
            }
            uint64_t tw0 = zvp_monotonic_ms();
            pthread_cond_wait(&slot->cond, &s_ram_lock);
            wait_ms += (zvp_monotonic_ms() - tw0);
        }
        pthread_mutex_unlock(&s_ram_lock);

        if (is_aborted || s_ftp_stop) {
            ok = false;
            break;
        }
        if (is_closed && exact_size == 0u) {
            /* Fast-path: check if the last <=32KB cluster tail is zero-padded right after JPEG EOI (FF D9) */
            uint64_t ts0 = zvp_monotonic_ms();
            uint64_t eoi_sz = 0u;
            pthread_mutex_lock(&s_ram_lock);
            if (slot->tail && slot->tail->len >= 2u && slot->tail->off < slot->tail->len) {
                const uint8_t *tb = slot->tail->data + slot->tail->off;
                size_t tl = slot->tail->len - slot->tail->off;
                size_t max_pad = (tl < 32768u) ? tl : 32768u;
                size_t k = tl;
                while (k > tl - max_pad && tb[k - 1u] == 0x00u) {
                    k--;
                }
                if (k >= 2u && tb[k - 2u] == 0xFFu && tb[k - 1u] == 0xD9u) {
                    size_t pad = tl - k;
                    if (pad < total_written && pad <= 32768u) {
                        eoi_sz = total_written - (uint64_t)pad;
                    }
                }
            }
            pthread_mutex_unlock(&s_ram_lock);
            if (eoi_sz >= sent_bytes && eoi_sz > 0u) {
                exact_size = eoi_sz;
                stat_src = "eoi";
                stat_ms = zvp_monotonic_ms() - ts0;
            } else {
                /* Fallback: query exact FAT32 size once (zero data read) to strip <32KB sector pad */
                for (int st = 0; st < 4 && !s_ftp_stop; ++st) {
                    uint64_t sz = 0u;
                    if (ctx->ops.stat_path && ctx->ops.stat_path(slot->path, &sz, NULL) == 0 &&
                        sz > 0u && sz <= total_written && (total_written - sz) <= 262144u) {
                        exact_size = sz;
                        stat_src = "fs";
                        break;
                    }
                    usleep(20000);
                }
                stat_ms = zvp_monotonic_ms() - ts0;
            }
            if (exact_size == 0u || exact_size < sent_bytes) {
                zvp_logf("[share] ftp[w%u] RAM stat mismatch %s (exact=%llu written=%llu sent=%llu)",
                         (unsigned)ws->wid, slot->name,
                         (unsigned long long)exact_size, (unsigned long long)total_written,
                         (unsigned long long)sent_bytes);
                ok = false;
                break;
            }
            continue;
        }
        if (is_closed && exact_size > 0u && sent_bytes >= exact_size) {
            break;
        }
        if (!ch || to_send == 0u) continue;

        int sr = zc_send_all(dfd, ch->data + ch->off, to_send);
        if (sr != 0) {
            ok = false;
            break;
        }
        sent_bytes += (uint64_t)to_send;

        bool free_now = false;
        size_t freed_len = 0u;
        pthread_mutex_lock(&s_ram_lock);
        ch->off += to_send;
        slot->total_sent = sent_bytes;
        if (ch->off >= ch->len || (exact_size > 0u && sent_bytes >= exact_size)) {
            slot->head = ch->next;
            if (!slot->head) slot->tail = NULL;
            freed_len = ch->len;
            if (slot->cur_bytes >= freed_len) slot->cur_bytes -= freed_len;
            else slot->cur_bytes = 0u;
            free_now = true;
        }
        pthread_mutex_unlock(&s_ram_lock);

        if (free_now) {
            free(ch->data);
            free(ch);
            if (freed_len > 0u) {
                size_t prev = __atomic_load_n(&s_ram_used_bytes, __ATOMIC_RELAXED);
                size_t sub = (prev >= freed_len) ? freed_len : prev;
                __atomic_sub_fetch(&s_ram_used_bytes, sub, __ATOMIC_RELEASE);
            }
        }

        uint64_t now = zvp_monotonic_ms();
        if (ws->wid == 0u && (now - last_ui_ms >= 250u || (exact_size > 0u && sent_bytes >= exact_size))) {
            last_ui_ms = now;
            ctx->ftp_cur_sent_bytes = sent_bytes;
            uint64_t elapsed = (now > start_ms) ? (now - start_ms) : 1u;
            uint32_t kbps = (uint32_t)((sent_bytes * 1000u) / (elapsed * 1024u));
            __atomic_store_n(&ctx->ftp_last_kbps, kbps, __ATOMIC_RELAXED);
        }
    }

    if (s_ftp_fn_sso) {
        int zero = 0;
        (void)s_ftp_fn_sso(dfd, IPPROTO_TCP, TCP_CORK, &zero, (socklen_t)sizeof(zero));
    }
    (void)close(dfd);
    pthread_mutex_unlock(&s_tx_lock);
    uint64_t t_send_ms = zvp_monotonic_ms() - t_send0;

    if (!ok) {
        zvp_logf("[share] ftp[w%u] RAM send abort %s sent=%llu/%llu aborted=%d stop=%d errno=%d",
                 (unsigned)ws->wid, slot->name,
                 (unsigned long long)sent_bytes, (unsigned long long)exact_size,
                 slot->aborted ? 1 : 0, s_ftp_stop ? 1 : 0, errno);
        zc_close_ctrl(ws);
        return -1;
    }

    uint64_t t_r0 = zvp_monotonic_ms();
    code = zc_read_reply(ws->zc_ctrl_fd, rbuf, sizeof(rbuf), 10000);
    uint64_t t_reply_ms = zvp_monotonic_ms() - t_r0;
    if (code != 226 && code != 250) {
        zvp_logf("[share] ftp[w%u] RAM final reply code=%d r226=%llums",
                 (unsigned)ws->wid, code, (unsigned long long)t_reply_ms);
        zc_close_ctrl(ws);
        return -1;
    }

    uint64_t end_ms = zvp_monotonic_ms();
    uint64_t dt = (end_ms > start_ms) ? (end_ms - start_ms) : 1u;
    uint64_t e2e = (end_ms > open_ms) ? (end_ms - open_ms) : dt;
    uint32_t kbps = (uint32_t)((sent_bytes * 1000u) / (dt * 1024u));
    __atomic_store_n(&ctx->ftp_last_kbps, kbps, __ATOMIC_RELAXED);
    if (out_sent_bytes) *out_sent_bytes = sent_bytes;
    zvp_logf("[share] ftp[w%u] uploaded %s (%lluB in %llums, %uKB/s) [RAM zc=1 ctrl=%llums send=%llums r226=%llums stat=%llums(%s) wait=%llums chunks=%u peak=%uKB e2e=%llums] -> %s",
             (unsigned)ws->wid, slot->name, (unsigned long long)sent_bytes,
             (unsigned long long)dt, (unsigned)kbps,
             (unsigned long long)t_ctrl_ms, (unsigned long long)t_send_ms,
             (unsigned long long)t_reply_ms, (unsigned long long)stat_ms, stat_src,
             (unsigned long long)wait_ms, (unsigned)chunks_seen,
             (unsigned)(peak_bytes / 1024u), (unsigned long long)e2e, url);
    return 0;
}

static bool hook_pop_photo(char *out_path, size_t cap)
{
    if (!out_path || cap == 0u) return false;
    bool ok = false;
    while (__sync_lock_test_and_set(&g_ftp_hook_q.lock, 1)) {
    }
    if (g_ftp_hook_q.count > 0u) {
        snprintf(out_path, cap, "%s", g_ftp_hook_q.paths[g_ftp_hook_q.head]);
        g_ftp_hook_q.head = (g_ftp_hook_q.head + 1u) % ZVP_FTP_HOOK_CAP;
        g_ftp_hook_q.count--;
        ok = true;
    }
    __sync_lock_release(&g_ftp_hook_q.lock);
    return ok;
}

static void hook_reset_queue(void)
{
    while (__sync_lock_test_and_set(&g_ftp_hook_q.lock, 1)) {
    }
    g_ftp_hook_q.head = 0u;
    g_ftp_hook_q.tail = 0u;
    g_ftp_hook_q.count = 0u;
    __sync_lock_release(&g_ftp_hook_q.lock);
}

static void *ftp_scan_loop(void *arg)
{
    zvp_share_ctx_t *ctx = (zvp_share_ctx_t *)arg;
    /* 即拍即传事件驱动模式：免启动全卡 baseline 扫盘（省 ~6.3s），免拍摄期扫卡抢 SD 锁 */
    zvp_logf("[share] ftp instant watcher ready (zero-scan Fsys_Open hook)");

    ftp_pending_item_t *pend = (ftp_pending_item_t *)calloc(ZVP_FTP_PENDING_MAX, sizeof(*pend));
    uint32_t pend_cnt = 0u;
    uint64_t last_hook_ms = 0u;
    uint64_t last_pm_ms = 0u;

    while (!s_ftp_stop) {
        zvp_share_config_t cfg;
        pthread_mutex_lock(&s_ftp_lock);
        if (ctx) {
            cfg = ctx->cfg;
        } else {
            memset(&cfg, 0, sizeof(cfg));
        }
        pthread_mutex_unlock(&s_ftp_lock);
        bool active = (ctx && cfg.ftp_enabled && cfg.ftp_auto_push && cfg.ftp_url[0] != '\0');
        __atomic_store_n(&s_ftp_auto_active, active ? 1 : 0, __ATOMIC_RELAXED);
        if (!active) {
            pend_cnt = 0u;
            hook_reset_queue();
            usleep(200000);
            continue;
        }

        /* Step 1: 零 I/O 排空 Fsys_Open 写事件队列，毫秒级捕获新拍照片 */
        char raw_path[ZVP_FTP_HOOK_MAX];
        uint64_t t_now = zvp_monotonic_ms();
        while (!s_ftp_stop && hook_pop_photo(raw_path, sizeof(raw_path))) {
            for (char *p = raw_path; *p; ++p) {
                if (*p == '\\') *p = '/';
            }
            const char *slash = strrchr(raw_path, '/');
            const char *fname = slash ? (slash + 1) : raw_path;
            zvp_share_media_kind_t kind = zvp_share_classify_media(fname);
            if (kind == ZVP_MEDIA_OTHER) continue;
            if (!zvp_share_ftp_should_push_kind(&cfg, kind)) continue;

            pthread_mutex_lock(&s_ftp_lock);
            bool skip = list_contains_path(s_seen_paths, s_seen_count, raw_path) ||
                        list_contains_path(s_sent_paths, s_sent_count, raw_path) ||
                        queue_contains_locked(raw_path) ||
                        is_path_inflight_locked(raw_path);
            pthread_mutex_unlock(&s_ftp_lock);
            if (skip) continue;

            if (pend && pend_cnt < ZVP_FTP_PENDING_MAX &&
                pending_find(pend, pend_cnt, raw_path) < 0) {
                zvp_share_media_item_t *it = &pend[pend_cnt].item;
                memset(it, 0, sizeof(*it));
                snprintf(it->path, sizeof(it->path), "%s", raw_path);
                snprintf(it->name, sizeof(it->name), "%s", fname);
                it->kind = (uint8_t)kind;
                it->size_bytes = 0u;
                pend[pend_cnt].last_sz = 0u;
                pend[pend_cnt].tries = 0u;
                pend[pend_cnt].first_ms = t_now;
                pend[pend_cnt].ready = false;
                pend[pend_cnt].deferred = false;
                if (t_now > last_hook_ms) last_hook_ms = t_now;
                pend_cnt++;
            }
        }

        /* Step 2: 整批并行 stat_path 校验落盘 + 自适应连拍写卡避让（单拍零延迟，连拍避开半双工 SD 抢占） */
        if (pend && pend_cnt > 0u && ctx->ops.stat_path) {
            usleep(80000);
            if (s_ftp_stop) break;
            zvp_share_media_item_t ready_items[ZVP_FTP_PENDING_MAX];
            uint32_t ready_tries[ZVP_FTP_PENDING_MAX];
            uint8_t  ready_defer[ZVP_FTP_PENDING_MAX];
            uint32_t ready_cnt = 0u;
            uint64_t max_wait_ms = 0u;
            uint64_t now_chk = zvp_monotonic_ms();
            uint32_t write_idx = 0u;
            uint32_t orig_cnt = pend_cnt;

            for (uint32_t i = 0u; i < orig_cnt; ++i) {
                if (!pend[i].ready) {
                    uint64_t sz2 = 0u;
                    int src = ctx->ops.stat_path(pend[i].item.path, &sz2, NULL);
                    if (src == 0 && sz2 > 0u && pend[i].last_sz > 0u && sz2 == pend[i].last_sz) {
                        pend[i].item.size_bytes = sz2;
                        pend[i].ready = true;
                        pend[i].tries++;
                    } else {
                        pend[i].tries++;
                        if (pend[i].tries >= 50u) {
                            zvp_logf("[share] ftp hook timeout drop %s (last_sz=%llu rc=%d)",
                                     pend[i].item.name, (unsigned long long)pend[i].last_sz, src);
                            continue;
                        }
                        if (src == 0 && sz2 > 0u) pend[i].last_sz = sz2;
                        if (write_idx != i) pend[write_idx] = pend[i];
                        write_idx++;
                        continue;
                    }
                }

                uint64_t age_ms = (now_chk >= pend[i].first_ms) ? (now_chk - pend[i].first_ms) : 0u;
                uint64_t quiet_ms = (last_hook_ms > 0u && now_chk >= last_hook_ms)
                                        ? (now_chk - last_hook_ms) : 9999u;
                bool burst_active = (last_hook_ms > pend[i].first_ms + 80u) || (orig_cnt > 1u);
                if (burst_active && quiet_ms < 650u && age_ms < 1500u) {
                    pend[i].deferred = true;
                    if (write_idx != i) pend[write_idx] = pend[i];
                    write_idx++;
                    continue;
                }

                ready_tries[ready_cnt] = pend[i].tries;
                ready_defer[ready_cnt] = pend[i].deferred ? 1u : 0u;
                ready_items[ready_cnt++] = pend[i].item;
                if (age_ms > max_wait_ms) max_wait_ms = age_ms;
            }
            pend_cnt = write_idx;

            if (ready_cnt > 0u) {
                bool skipped_ram[ZVP_FTP_PENDING_MAX];
                memset(skipped_ram, 0, sizeof(skipped_ram));
                pthread_mutex_lock(&s_ftp_lock);
                for (uint32_t i = 0u; i < ready_cnt; ++i) {
                    if (ram_path_is_active(ready_items[i].path)) {
                        skipped_ram[i] = true;
                        continue;
                    }
                    if (!list_contains_path(s_seen_paths, s_seen_count, ready_items[i].path) &&
                        !list_contains_path(s_sent_paths, s_sent_count, ready_items[i].path)) {
                        if (queue_push_locked(&ready_items[i]) >= 0) {
                            list_add_path(&s_seen_paths, &s_seen_count, &s_seen_cap, ready_items[i].path);
                        }
                    }
                }
                pthread_mutex_unlock(&s_ftp_lock);
                for (uint32_t i = 0u; i < ready_cnt; ++i) {
                    if (skipped_ram[i]) continue;
                    zvp_logf("[share] ftp instant enqueue: %s (%lluB, wait=%llums, tries=%u, batch=%u, defer=%u, src=hook)",
                             ready_items[i].name, (unsigned long long)ready_items[i].size_bytes,
                             (unsigned long long)max_wait_ms, (unsigned)ready_tries[i],
                             (unsigned)ready_cnt, (unsigned)ready_defer[i]);
                }
            }
        } else {
            if (pend_cnt == 0u && !ctx->ftp_uploading && (last_pm_ms == 0u || t_now - last_pm_ms >= 2000u)) {
                last_pm_ms = t_now;
                extern void zvp_share_plat_enforce_pm0(void);
                zvp_share_plat_enforce_pm0();
            }
            usleep(25000);
        }
    }

    __atomic_store_n(&s_ftp_auto_active, 0, __ATOMIC_RELAXED);
    ram_shutdown_all();
    hook_reset_queue();
    if (pend) free(pend);
    zvp_logf("[share] ftp instant watcher exited");
    return NULL;
}

static void *ftp_worker_loop(void *arg)
{
    ftp_worker_state_t *ws = (ftp_worker_state_t *)arg;
    zvp_share_ctx_t *ctx = s_ftp_ctx;
    pin_thread_to_cpu((ws->wid == 0u) ? 3 : 2, (ws->wid == 0u) ? "w0" : "w1");
    zvp_logf("[share] ftp worker #%u ready", (unsigned)ws->wid);

    /* 预热 socket 符号、4x512KB 环缓冲与零拷贝持久控制连接，消除首张冷启动 ~2.5s 抖动 */
    ensure_sock_syms();
    ensure_ftp_ring_bufs(ws);
    if (ctx) {
        zvp_share_config_t pcfg;
        pthread_mutex_lock(&s_ftp_lock);
        pcfg = ctx->cfg;
        pthread_mutex_unlock(&s_ftp_lock);
        if (pcfg.ftp_enabled && strncmp(pcfg.ftp_url, "ftp://", 6) == 0) {
            uint32_t pip = 0u;
            uint16_t pport = 0u;
            char pdir[160];
            if (zc_parse_ftp_url(&pcfg, &pip, &pport, pdir, sizeof(pdir)) == 0) {
                (void)zc_ensure_ctrl(ws, &pcfg, pip, pport, pdir);
            }
        }
    }

    while (!s_ftp_stop) {
        zvp_share_media_item_t item;
        ftp_ram_slot_t *ram_slot = NULL;
        bool has_job = false;

        pthread_mutex_lock(&s_ftp_lock);
        while (!s_ftp_stop && s_q_count == 0u && !ram_has_ready_job()) {
            pthread_cond_wait(&s_q_cond, &s_ftp_lock);
        }
        if (!s_ftp_stop) {
            ram_slot = ram_claim_job(&item);
            if (ram_slot) {
                has_job = true;
            } else {
                has_job = queue_pop_locked(&item);
            }
        }
        if (has_job) {
            if (s_ftp_inflight == 0u) {
                s_burst_start_ms = zvp_monotonic_ms();
                s_burst_bytes = 0u;
                s_burst_files = 0u;
            }
            s_ftp_inflight++;
            snprintf(ws->cur_path, sizeof(ws->cur_path), "%s", item.path);
            ctx->ftp_uploading = true;
        }
        pthread_mutex_unlock(&s_ftp_lock);

        if (has_job) {
            bool first_epsv = (__atomic_load_n(&s_prefer_pasv, __ATOMIC_RELAXED) == 0);
            uint64_t sent_bytes = 0u;
            int crc = 0;
            if (ram_slot) {
                crc = ram_perform_upload(ws, ctx, ram_slot, &sent_bytes);
                ram_release_slot(ram_slot);
                if (crc != 0 && crc != 7 && !s_ftp_stop) {
                    /* RAM abort/stat mismatch: transparently fall back to SD queue */
                    zvp_logf("[share] ftp[w%u] RAM fallback to SD queue: %s (rc=%d)",
                             (unsigned)ws->wid, item.name, crc);
                    pthread_mutex_lock(&s_ftp_lock);
                    if (!list_contains_path(s_sent_paths, s_sent_count, item.path) &&
                        !queue_contains_locked(item.path)) {
                        item.size_bytes = 0u;
                        (void)queue_push_locked(&item);
                    }
                    ws->cur_path[0] = '\0';
                    if (s_ftp_inflight > 0u) s_ftp_inflight--;
                    ctx->ftp_uploading = (s_ftp_inflight > 0u);
                    pthread_mutex_unlock(&s_ftp_lock);
                    continue;
                }
            } else {
                crc = perform_single_upload(ws, ctx, &item, first_epsv, &sent_bytes);
                if (crc != 0 && first_epsv && !s_ftp_stop) {
                    /* 兼容不支持 EPSV 的轻量手机 FTP Server，自动退回 PASV 并记住偏好 */
                    crc = perform_single_upload(ws, ctx, &item, false, &sent_bytes);
                    if (crc == 0) {
                        __atomic_store_n(&s_prefer_pasv, 1, __ATOMIC_RELAXED);
                        zvp_logf("[share] ftp switched preferred mode to PASV (epsv=0)");
                    }
                } else if (crc != 0 && crc != -EINVAL && crc != -ENOSYS && !s_ftp_stop) {
                    /* 瞬时 Wi-Fi 抖动自动短退避重试一次（跳过不可恢复配置/符号错误） */
                    usleep(400000);
                    if (!s_ftp_stop) {
                        crc = perform_single_upload(ws, ctx, &item,
                                                    __atomic_load_n(&s_prefer_pasv, __ATOMIC_RELAXED) == 0,
                                                    &sent_bytes);
                    }
                }
            }
            uint32_t b_files = 0u;
            uint64_t b_bytes = 0u, b_ms = 0u;
            bool log_burst = false;

            pthread_mutex_lock(&s_ftp_lock);
            ws->cur_path[0] = '\0';
            if (s_ftp_inflight > 0u) s_ftp_inflight--;
            ctx->ftp_uploading = (s_ftp_inflight > 0u);
            if (!ctx->ftp_uploading) ctx->ftp_cur_file[0] = '\0';
            if (crc == 0) {
                s_consec_conn_fails = 0u;
                ctx->ftp_sent_ok++;
                list_add_path(&s_sent_paths, &s_sent_count, &s_sent_cap, item.path);
                list_add_path(&s_seen_paths, &s_seen_count, &s_seen_cap, item.path);
                s_burst_bytes += sent_bytes;
                s_burst_files++;
                snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text),
                         ZVP_TR("已传 %u · %uKB/s", "Sent %u · %uKB/s", "Đã gửi %u · %uKB/s", "送信済 %u · %uKB/s", "ส่งแล้ว %u · %uKB/s", "Terkirim %u · %uKB/s", "已傳 %u · %uKB/s"),
                         (unsigned)ctx->ftp_sent_ok, (unsigned)ctx->ftp_last_kbps);
            } else if (!s_ftp_stop) {
                ctx->ftp_sent_fail++;
                if (crc == 7 /* CURLE_COULDNT_CONNECT */) {
                    s_consec_conn_fails++;
                    if (s_consec_conn_fails >= 3u && s_q_count > 0u) {
                        uint32_t dropped = s_q_count;
                        s_q_head = 0u;
                        s_q_tail = 0u;
                        s_q_count = 0u;
                        ctx->ftp_queued = 0u;
                        s_consec_conn_fails = 0u;
                        snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text), "%s",
                                 ZVP_TR("FTP断开已暂停", "FTP offline, paused", "FTP ngắt, tạm dừng", "FTP切断・一時停止", "FTP ขาดการเชื่อมต่อ", "FTP terputus", "FTP斷開已暫停"));
                        zvp_logf("[share] ftp circuit-breaker: cleared %u queued files after 3x connect fail", (unsigned)dropped);
                    } else {
                        const char *err_s = (s_curl_easy_strerror && crc > 0) ? s_curl_easy_strerror(crc) : "err";
                        snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text),
                                 ZVP_TR("失败(%d): %s", "Fail(%d): %s", "Lỗi(%d): %s", "失敗(%d): %s", "ล้มเหลว(%d): %s", "Gagal(%d): %s", "失敗(%d): %s"), crc, err_s);
                    }
                } else {
                    s_consec_conn_fails = 0u;
                    const char *err_s = (s_curl_easy_strerror && crc > 0) ? s_curl_easy_strerror(crc) : "err";
                    snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text),
                             ZVP_TR("失败(%d): %s", "Fail(%d): %s", "Lỗi(%d): %s", "失敗(%d): %s", "ล้มเหลว(%d): %s", "Gagal(%d): %s", "失敗(%d): %s"), crc, err_s);
                }
            }
            if (s_ftp_inflight == 0u && s_q_count == 0u && s_burst_files >= 2u) {
                b_files = s_burst_files;
                b_bytes = s_burst_bytes;
                b_ms = zvp_monotonic_ms() - s_burst_start_ms;
                if (b_ms == 0u) b_ms = 1u;
                s_burst_files = 0u;
                s_burst_bytes = 0u;
                log_burst = true;
            }
            pthread_mutex_unlock(&s_ftp_lock);

            if (log_burst) {
                uint32_t agg_kbps = (uint32_t)((b_bytes * 1000u) / (b_ms * 1024u));
                zvp_logf("[share] ftp burst done: %u files, %lluB in %llums (AGG %uKB/s, w=%u)",
                         (unsigned)b_files, (unsigned long long)b_bytes,
                         (unsigned long long)b_ms, (unsigned)agg_kbps,
                         (unsigned)ZVP_FTP_WORKERS);
                extern void zvp_share_plat_log_wl_diag(const char *tag);
                zvp_share_plat_log_wl_diag("post_burst");
            }
        }
    }

    zc_close_ctrl(ws);
    reset_curl_handle(ws);
    ftp_pp_shutdown(ws);
    zvp_logf("[share] ftp worker #%u exited", (unsigned)ws->wid);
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
    s_ftp_inflight = 0u;
    s_burst_start_ms = 0u;
    s_burst_bytes = 0u;
    s_burst_files = 0u;
    s_consec_conn_fails = 0u;
    __atomic_store_n(&s_prefer_pasv, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&s_ftp_sndbuf_ok, 0, __ATOMIC_RELAXED);
    s_ftp_ctx = ctx;
    s_ftp_stop = false;
    hook_reset_queue();
    memset(s_workers, 0, sizeof(s_workers));
    for (uint32_t i = 0u; i < ZVP_FTP_WORKERS; ++i) {
        s_workers[i].wid = i;
        s_workers[i].last_epsv = true;
        s_workers[i].zc_ctrl_fd = -1;
        s_workers[i].pp_fh = -1;
    }
    pthread_mutex_unlock(&s_ftp_lock);

    fn_pt_attr_init_t fn_ai = (fn_pt_attr_init_t)dlsym(RTLD_DEFAULT, "pthread_attr_init");
    fn_pt_attr_setstack_t fn_as = (fn_pt_attr_setstack_t)dlsym(RTLD_DEFAULT, "pthread_attr_setstacksize");
    fn_pt_attr_destroy_t fn_ad = (fn_pt_attr_destroy_t)dlsym(RTLD_DEFAULT, "pthread_attr_destroy");
    uint32_t started = 0u;
    for (uint32_t i = 0u; i < ZVP_FTP_WORKERS; ++i) {
        pthread_attr_t attr;
        bool use_attr = (fn_ai && fn_as && fn_ai(&attr) == 0);
        if (use_attr) (void)fn_as(&attr, ZVP_FTP_STACK_SZ);
        int crc = fn_cr(&s_workers[i].tid, use_attr ? &attr : NULL, ftp_worker_loop, &s_workers[i]);
        if (use_attr && fn_ad) (void)fn_ad(&attr);
        if (crc == 0) {
            s_workers[i].started = true;
            started++;
        } else if (i == 0u) {
            return -EIO;
        } else {
            zvp_logf("[share] ftp worker #%u start failed rc=%d, continuing with %u worker",
                     (unsigned)i, crc, (unsigned)started);
        }
    }
    if (started > 0u) {
        pthread_attr_t attr;
        bool use_attr = (fn_ai && fn_as && fn_ai(&attr) == 0);
        if (use_attr) (void)fn_as(&attr, ZVP_FTP_STACK_SZ);
        int scrc = fn_cr(&s_scan_tid, use_attr ? &attr : NULL, ftp_scan_loop, ctx);
        if (use_attr && fn_ad) (void)fn_ad(&attr);
        if (scrc == 0) {
            s_scan_started = true;
        } else {
            zvp_logf("[share] ftp scanner start failed rc=%d", scrc);
        }
    }
    s_ftp_running = (started > 0u);
    return s_ftp_running ? 0 : -EIO;
}

void zvp_share_ftp_stop(void)
{
    pthread_mutex_lock(&s_ftp_lock);
    s_ftp_stop = true;
    pthread_cond_broadcast(&s_q_cond);
    pthread_mutex_unlock(&s_ftp_lock);
    __atomic_store_n(&s_ftp_auto_active, 0, __ATOMIC_RELAXED);
    ram_shutdown_all();
    hook_reset_queue();
    fn_pt_join_t fn_jn = (fn_pt_join_t)dlsym(RTLD_DEFAULT, "pthread_join");
    if (s_scan_started && fn_jn) {
        (void)fn_jn(s_scan_tid, NULL);
        s_scan_started = false;
    }
    if (s_ftp_running) {
        if (fn_jn) {
            for (uint32_t i = 0u; i < ZVP_FTP_WORKERS; ++i) {
                if (s_workers[i].started) {
                    (void)fn_jn(s_workers[i].tid, NULL);
                    s_workers[i].started = false;
                }
            }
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
    zvp_share_config_t cfg;
    pthread_mutex_lock(&s_ftp_lock);
    cfg = ctx->cfg;
    pthread_mutex_unlock(&s_ftp_lock);
    if (!cfg.ftp_url[0]) return -EINVAL;

    zvp_share_media_vec_t snap = { NULL, 0u, 0u };
    if (!ctx->ops.scan_dcim || ctx->ops.scan_dcim(&snap, ZVP_SHARE_MAX_MEDIA) != 0) {
        zvp_share_media_vec_free(&snap);
        return -EIO;
    }
    zvp_share_sort_media_desc(snap.items, snap.count);
    uint32_t added = 0u;

    pthread_mutex_lock(&s_ftp_lock);
    /* 默认手动推送始终限额最近 10 张未传照片（防止零扫盘模式下把全卡 512 张旧图全部入队） */
    uint32_t cap_batch = 10u;
    for (uint32_t i = 0u; i < snap.count && added < cap_batch; ++i) {
        const zvp_share_media_item_t *it = &snap.items[i];
        if (!zvp_share_ftp_should_push_kind(&cfg, (zvp_share_media_kind_t)it->kind)) continue;
        if (!list_contains_path(s_seen_paths, s_seen_count, it->path) &&
            !list_contains_path(s_sent_paths, s_sent_count, it->path)) {
            if (queue_push_locked(it) > 0) added++;
        }
    }
    if (added == 0u) {
        for (uint32_t i = 0u; i < snap.count && added < cap_batch; ++i) {
            const zvp_share_media_item_t *it = &snap.items[i];
            if (!zvp_share_ftp_should_push_kind(&cfg, (zvp_share_media_kind_t)it->kind)) continue;
            if (!list_contains_path(s_sent_paths, s_sent_count, it->path)) {
                if (queue_push_locked(it) > 0) added++;
            }
        }
    }
    if (added > 0u) {
        snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text),
                 ZVP_TR("已入队 %u 张待推", "Queued %u files", "Đã xếp %u tệp", "%u 枚を待機追加", "เข้าคิว %u ไฟล์", "Antre %u file", "已入隊 %u 張待推"), (unsigned)added);
    } else if (!ctx->ftp_uploading) {
        snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text), "%s",
                 ZVP_TR("已全部推送 (无待传新图)", "All matched files sent", "Đã gửi hết ảnh mới", "新規写真なし (送信済)", "ส่งครบทั้งหมดแล้ว", "Semua file terkirim", "已全部推送 (無待傳新圖)"));
    }
    pthread_mutex_unlock(&s_ftp_lock);
    zvp_share_media_vec_free(&snap);

    if (added > 0u) {
        zvp_logf("[share] ftp manual push queued %u files", (unsigned)added);
    }
    return (int)added;
}
