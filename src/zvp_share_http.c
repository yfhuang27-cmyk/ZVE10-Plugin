#define _GNU_SOURCE
#include "zvp_runtime.h"
#include "zvp_share_web.h"
#include "zvp_share_ra.h"
#include "zvp_share_tls.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

__asm__(".symver dlsym, dlsym@GLIBC_2.4");

#define ZVP_HTTP_WORKERS       4
#define ZVP_HTTP_CHUNK_SZ      (256u * 1024u)
#define ZVP_HTTP_CHUNK_FB_SZ   (128u * 1024u)
#define ZVP_HTTP_LARGE_CHK_SZ  (512u * 1024u)
#define ZVP_HTTP_RA_MIN_SZ     (512u * 1024u)
#define ZVP_HTTP_HDR_READ      (64u * 1024u)
#define ZVP_HTTP_STACK_SZ      (192u * 1024u)
#define ZVP_HTTP_SNDBUF_SZ     (2 * 1024 * 1024)
#define ZVP_THUMB_GRID_MAX    (192u * 1024u)
#define ZVP_THUMB_PREV_MAX    (2u * 1024u * 1024u)

typedef int (*fn_pt_create_t)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
typedef int (*fn_pt_join_t)(pthread_t, void **);
typedef int (*fn_pt_detach_t)(pthread_t);
typedef int (*fn_pt_attr_init_t)(pthread_attr_t *);
typedef int (*fn_pt_attr_setstack_t)(pthread_attr_t *, size_t);
typedef int (*fn_pt_attr_destroy_t)(pthread_attr_t *);
typedef int (*fn_setsockopt_t)(int, int, int, const void *, socklen_t);
typedef int (*fn_fcntl_t)(int, int, ...);

static pthread_mutex_t s_http_ctl_lock   = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t s_thumb_fsys_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t s_media_lock      = PTHREAD_MUTEX_INITIALIZER;
static uint64_t        s_last_http_scan_ms = 0u;
static fn_setsockopt_t s_fn_sso = NULL;
static fn_fcntl_t s_fn_fc = NULL;
static zvp_share_ra_pt_ops_t s_ra_pt;

static int s_listen_fd = -1;
static volatile bool s_http_stop = false;
/*
 * 每个工作线程同一时刻只服务一条连接，所以「本线程当前这条连接的 TLS
 * 会话」天然是线程局部的。放在这里而不是层层传参，是为了把改动压在十几
 * 行以内：这个文件里 send_simple_resp 有 37 处调用，全部改签名既无法在
 * 本机编译验证，也会与上游产生大面积冲突。accept 后置位，close 前清零，
 * 两处都在同一个函数里，不存在悬垂。
 */
static __thread void *t_ssl;

static int s_worker_started = 0;
static pthread_t s_worker_tids[ZVP_HTTP_WORKERS];
static zvp_share_ctx_t *s_http_ctx = NULL;

static int wait_fd(int fd, short events, int timeout_ms)
{
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = events;
    pfd.revents = 0;
    return poll(&pfd, 1u, timeout_ms);
}

static int send_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0u;
    int idle_waits = 0;
    while (sent < len && !s_http_stop) {
        ssize_t n = t_ssl ? (ssize_t)zvp_tls_write(t_ssl, p + sent, len - sent)
                          : send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += (size_t)n;
            idle_waits = 0;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            int pr = wait_fd(fd, POLLOUT, 250);
            if (pr < 0 && errno != EINTR) return -1;
            if (pr == 0 && ++idle_waits > 24) return -1; /* ~6s 写超时 */
            continue;
        }
        return -1;
    }
    return (sent == len) ? 0 : -1;
}

static bool send_simple_resp(int fd, int code, const char *status,
                             const char *ctype, const void *body, size_t body_len,
                             const char *extra_hdr, bool keep_alive, bool head_only)
{
    char hdr[640];
    int hn = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "X-Content-Type-Options: nosniff\r\n"
        "%s"
        "%s\r\n\r\n",
        code, status, ctype, body_len,
        extra_hdr ? extra_hdr : "",
        keep_alive ? "Connection: keep-alive\r\nKeep-Alive: timeout=10, max=64"
                   : "Connection: close");
    if (hn <= 0 || (size_t)hn >= sizeof(hdr)) return false;
    if (send_all(fd, hdr, (size_t)hn) != 0) return false;
    if (!head_only && body && body_len > 0u) {
        if (send_all(fd, body, body_len) != 0) return false;
    }
    return true;
}

static bool extract_query_param(const char *query, const char *key, char *out, size_t cap);

static bool is_safe_fs_path(const char *path)
{
    if (!path) return false;
    size_t len = strlen(path);
    if (len < 3u || len >= 120u) return false;
    if (path[0] < 'A' || path[0] > 'Z' || path[1] != ':' || path[2] != '/') return false;
    if (strstr(path, "..") != NULL) return false;
    for (size_t i = 3u; i < len; ++i) {
        unsigned char c = (unsigned char)path[i];
        if (c < 0x20u || c == '\\' || c == ':') return false;
    }
    return true;
}

static size_t json_append_escaped(char *dst, size_t cap, size_t pos, const char *s)
{
    if (!dst || pos + 1u >= cap) return pos;
    if (!s) return pos;
    while (*s && pos + 2u < cap) {
        unsigned char c = (unsigned char)*s++;
        if (c == '"' || c == '\\') {
            if (pos + 3u >= cap) break;
            dst[pos++] = '\\';
            dst[pos++] = (char)c;
        } else if (c < 0x20u) {
            if (pos + 7u >= cap) break;
            pos += (size_t)snprintf(dst + pos, cap - pos, "\\u%04x", (unsigned)c);
        } else {
            dst[pos++] = (char)c;
        }
    }
    dst[pos] = '\0';
    return pos;
}

static bool handle_fs_req(int fd, zvp_share_ctx_t *ctx, const char *query,
                          uint8_t *io_buf, size_t io_cap,
                          bool keep_alive, bool head_only)
{
    static const char k_no_store[] =
        "Cache-Control: no-store, no-cache, must-revalidate, max-age=0\r\nPragma: no-cache\r\n";
    if (!ctx || !ctx->ops.list_dir) {
        static const char k_err[] = "{\"ok\":false,\"err\":\"no list_dir\"}";
        return send_simple_resp(fd, 503, "Service Unavailable", "application/json",
                                k_err, sizeof(k_err) - 1u,
                                k_no_store, keep_alive, head_only);
    }

    char path[128] = { 0 };
    (void)extract_query_param(query, "path", path, sizeof(path));

    /* 获取已挂载盘符列表 */
    zvp_share_fs_entry_t drives[8];
    uint32_t drv_cnt = 0u;
    (void)ctx->ops.list_dir("/", drives, 8u, &drv_cnt);

    /* 未传路径时默认进入第一个可用盘符（优先 A:/） */
    if (!path[0] || strcmp(path, "/") == 0) {
        if (drv_cnt > 0u) {
            snprintf(path, sizeof(path), "%s", drives[0].path);
        } else {
            snprintf(path, sizeof(path), "A:/");
        }
    }
    if (!is_safe_fs_path(path)) {
        static const char k_err[] = "{\"ok\":false,\"err\":\"bad path\"}";
        return send_simple_resp(fd, 400, "Bad Request", "application/json",
                                k_err, sizeof(k_err) - 1u,
                                k_no_store, keep_alive, head_only);
    }

    /* 计算上级目录路径（盘符根目录上级为空） */
    char parent[128] = { 0 };
    size_t plen = strlen(path);
    while (plen > 3u && path[plen - 1u] == '/') {
        path[--plen] = '\0';
    }
    if (plen > 3u) {
        snprintf(parent, sizeof(parent), "%s", path);
        char *sl = strrchr(parent, '/');
        if (sl) {
            if ((size_t)(sl - parent) <= 2u) {
                sl[1] = '\0'; /* 保留 "A:/" */
            } else {
                *sl = '\0';
            }
        }
    }

    const uint32_t max_entries = 2048u;
    zvp_share_fs_entry_t *entries = (zvp_share_fs_entry_t *)calloc(max_entries, sizeof(*entries));
    if (!entries) {
        static const char k_err[] = "{\"ok\":false,\"err\":\"oom\"}";
        return send_simple_resp(fd, 500, "Internal Error", "application/json",
                                k_err, sizeof(k_err) - 1u,
                                k_no_store, keep_alive, head_only);
    }
    uint32_t cnt = 0u;
    int rc = ctx->ops.list_dir(path, entries, max_entries, &cnt);
    char *out = (char *)io_buf;
    size_t pos = 0u;
    if (rc != 0) {
        free(entries);
        pos += (size_t)snprintf(out, io_cap, "{\"ok\":false,\"err\":\"list failed (%d)\",\"path\":\"", rc);
        pos = json_append_escaped(out, io_cap, pos, path);
        pos += (size_t)snprintf(out + pos, io_cap - pos, "\"}");
        return send_simple_resp(fd, 404, "Not Found", "application/json; charset=utf-8",
                                out, pos, k_no_store, keep_alive, head_only);
    }

    pos += (size_t)snprintf(out, io_cap, "{\"ok\":true,\"path\":\"");
    pos = json_append_escaped(out, io_cap, pos, path);
    pos += (size_t)snprintf(out + pos, io_cap - pos, "\",\"parent\":\"");
    pos = json_append_escaped(out, io_cap, pos, parent);
    pos += (size_t)snprintf(out + pos, io_cap - pos, "\",\"drives\":[");
    for (uint32_t i = 0u; i < drv_cnt && pos + 32u < io_cap; ++i) {
        if (i > 0u) out[pos++] = ',';
        out[pos++] = '"';
        pos = json_append_escaped(out, io_cap, pos, drives[i].path);
        out[pos++] = '"';
    }
    pos += (size_t)snprintf(out + pos, io_cap - pos, "],\"items\":[");
    for (uint32_t i = 0u; i < cnt && pos + 256u < io_cap; ++i) {
        const zvp_share_fs_entry_t *it = &entries[i];
        const char *kstr = it->is_dir ? "dir"
                         : (it->kind == ZVP_MEDIA_OTHER ? "file"
                         : zvp_share_media_kind_str((zvp_share_media_kind_t)it->kind));
        if (i > 0u) out[pos++] = ',';
        pos += (size_t)snprintf(out + pos, io_cap - pos, "{\"name\":\"");
        pos = json_append_escaped(out, io_cap, pos, it->name);
        pos += (size_t)snprintf(out + pos, io_cap - pos, "\",\"path\":\"");
        pos = json_append_escaped(out, io_cap, pos, it->path);
        pos += (size_t)snprintf(out + pos, io_cap - pos,
                                "\",\"is_dir\":%u,\"size\":%llu,\"kind\":\"%s\"}",
                                (unsigned)it->is_dir, (unsigned long long)it->size_bytes, kstr);
    }
    pos += (size_t)snprintf(out + pos, io_cap - pos, "]}");
    free(entries);
    return send_simple_resp(fd, 200, "OK", "application/json; charset=utf-8",
                            out, pos, k_no_store, keep_alive, head_only);
}

static void sanitize_filename(const char *in_name, char *out, size_t cap)
{
    if (!out || cap == 0u) return;
    size_t j = 0u;
    if (in_name) {
        for (size_t i = 0u; in_name[i] && j + 1u < cap; ++i) {
            unsigned char c = (unsigned char)in_name[i];
            if (c < 0x20u || c == '"' || c == '\\' || c == ';') continue;
            out[j++] = (char)c;
        }
    }
    if (j == 0u && cap > 8u) {
        memcpy(out, "file.bin", 9u);
    } else {
        out[j] = '\0';
    }
}

static bool extract_query_param(const char *query, const char *key, char *out, size_t cap)
{
    if (!query || !key || !out || cap == 0u) return false;
    size_t klen = strlen(key);
    const char *p = query;
    while (*p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *v = p + klen + 1u;
            const char *amp = strchr(v, '&');
            size_t vlen = amp ? (size_t)(amp - v) : strlen(v);
            (void)zvp_share_url_decode(v, vlen, out, cap);
            return true;
        }
        const char *nxt = strchr(p, '&');
        if (!nxt) break;
        p = nxt + 1u;
    }
    return false;
}

static const char *find_header_ci(const char *hdrs, const char *name)
{
    size_t nlen = strlen(name);
    const char *p = hdrs;
    while (p && *p) {
        const char *eol = strstr(p, "\r\n");
        size_t line_len = eol ? (size_t)(eol - p) : strlen(p);
        if (line_len > nlen + 1u && p[nlen] == ':') {
            bool match = true;
            for (size_t i = 0u; i < nlen; ++i) {
                if (tolower((unsigned char)p[i]) != tolower((unsigned char)name[i])) {
                    match = false;
                    break;
                }
            }
            if (match) {
                const char *val = p + nlen + 1u;
                while (*val == ' ' || *val == '\t') val++;
                return val;
            }
        }
        if (!eol) break;
        p = eol + 2;
    }
    return NULL;
}

static bool etag_matches_header(const char *req_hdrs, const char *etag)
{
    if (!req_hdrs || !etag || !etag[0]) return false;
    const char *inm = find_header_ci(req_hdrs, "If-None-Match");
    if (!inm) return false;
    const char *eol = strstr(inm, "\r\n");
    size_t len = eol ? (size_t)(eol - inm) : strlen(inm);
    if (len == 1u && inm[0] == '*') return true;
    size_t elen = strlen(etag);
    for (size_t i = 0u; i + elen <= len; ++i) {
        if (memcmp(inm + i, etag, elen) == 0) return true;
    }
    return false;
}

static uint64_t lookup_cached_size(const zvp_share_ctx_t *ctx, const char *path)
{
    if (!ctx || !path) return 0u;
    uint64_t found = 0u;
    pthread_mutex_lock(&s_media_lock);
    if (ctx->media_items) {
        uint32_t cnt = (ctx->media_count <= ctx->media_capacity) ? ctx->media_count : ctx->media_capacity;
        for (uint32_t i = 0u; i < cnt; ++i) {
            if (strcmp(ctx->media_items[i].path, path) == 0) {
                found = ctx->media_items[i].size_bytes;
                break;
            }
        }
    }
    pthread_mutex_unlock(&s_media_lock);
    return found;
}

static const char *mime_for_kind(zvp_share_media_kind_t k)
{
    if (zvp_share_media_kind_is_jpeg(k)) return "image/jpeg";
    switch (k) {
        case ZVP_MEDIA_MP4: return "video/mp4";
        case ZVP_MEDIA_ARW: return "application/octet-stream";
        default:            return "application/octet-stream";
    }
}

static bool handle_thumb_req(int fd, zvp_share_ctx_t *ctx, const char *query,
                             const char *req_hdrs, uint8_t *io_buf, size_t io_cap,
                             bool keep_alive, bool head_only)
{
    (void)req_hdrs;
    char path[128] = { 0 };
    char prev_s[8] = { 0 };
    if (!extract_query_param(query, "path", path, sizeof(path)) || !is_safe_fs_path(path)) {
        return send_simple_resp(fd, 400, "Bad Request", "text/plain", "bad path", 8u,
                                NULL, keep_alive, head_only);
    }
    (void)extract_query_param(query, "preview", prev_s, sizeof(prev_s));
    bool want_preview = (prev_s[0] == '1');
    uint32_t max_thumb_sz = want_preview ? ZVP_THUMB_PREV_MAX : ZVP_THUMB_GRID_MAX;

    /* 缩略图直接按实时文件输出并禁用强缓存/304，彻底避免手机浏览器删拍重名后显示旧图 */
    uint64_t cur_sz = 0u;
    bool file_exists = (ctx->ops.stat_path && ctx->ops.stat_path(path, &cur_sz, NULL) == 0 && cur_sz > 0u);
    if (ctx->ops.stat_path && !file_exists) {
        return send_simple_resp(fd, 404, "Not Found", "text/plain", "missing", 7u,
                                "Cache-Control: no-store, no-cache, must-revalidate, max-age=0\r\nPragma: no-cache\r\n",
                                keep_alive, head_only);
    }
    static const char k_no_store[] =
        "Cache-Control: no-store, no-cache, must-revalidate, max-age=0\r\nPragma: no-cache\r\n";

    zvp_share_media_kind_t kind = zvp_share_classify_media_path(path);
    if (kind == ZVP_MEDIA_MP4 &&
        ctx->ops.open_ro && ctx->ops.read_ro && ctx->ops.close_ro && ctx->ops.stat_path) {
        /* 索尼 XAVC S 伴生封面路径:
         *   <drv>:/PRIVATE/M4ROOT/CLIP/C0052.MP4    -> <drv>:/PRIVATE/M4ROOT/THMBNL/C0052T01.JPG
         *   <drv>:/PRIVATE/M4ROOT/SUB/C0052S01.MP4  -> <drv>:/PRIVATE/M4ROOT/THMBNL/C0052T01.JPG */
        char clip_prefix[32], sub_prefix[32];
        snprintf(clip_prefix, sizeof(clip_prefix), "%c:/PRIVATE/M4ROOT/CLIP/", path[0]);
        snprintf(sub_prefix, sizeof(sub_prefix), "%c:/PRIVATE/M4ROOT/SUB/", path[0]);
        const char *fname = NULL;
        bool is_sub_proxy = false;
        if (strncasecmp(path, clip_prefix, strlen(clip_prefix)) == 0) {
            fname = path + strlen(clip_prefix);
        } else if (strncasecmp(path, sub_prefix, strlen(sub_prefix)) == 0) {
            fname = path + strlen(sub_prefix);
            is_sub_proxy = true;
        }
        if (fname) {
            const char *dot = strrchr(fname, '.');
            size_t base_len = dot ? (size_t)(dot - fname) : strlen(fname);
            if (is_sub_proxy && base_len > 3u &&
                strncasecmp(fname + base_len - 3u, "S01", 3u) == 0) {
                base_len -= 3u;
            }
            if (base_len > 0u && base_len < 40u) {
                char base[48];
                memcpy(base, fname, base_len);
                base[base_len] = '\0';
                char thm_path[128] = { 0 };
                uint64_t thm_sz = 0u;
                static const char *const k_thm_exts[] = { "T01.JPG", "T01.jpg" };
                for (size_t i = 0u; i < 2u; ++i) {
                    char cand[128];
                    int cn = snprintf(cand, sizeof(cand), "%c:/PRIVATE/M4ROOT/THMBNL/%s%s",
                                      path[0], base, k_thm_exts[i]);
                    if (cn > 0 && (size_t)cn < sizeof(cand)) {
                        uint64_t sz = 0u;
                        if (ctx->ops.stat_path(cand, &sz, NULL) == 0 && sz > 0u && sz <= (1024u * 1024u)) {
                            snprintf(thm_path, sizeof(thm_path), "%s", cand);
                            thm_sz = sz;
                            break;
                        }
                    }
                }
                if (thm_path[0] && thm_sz > 0u) {
                    pthread_mutex_lock(&s_thumb_fsys_lock);
                    int fh = -1;
                    if (ctx->ops.open_ro(thm_path, &fh) == 0 && fh >= 0) {
                        char hdr[384];
                        int hn = snprintf(
                            hdr, sizeof(hdr),
                            "HTTP/1.1 200 OK\r\n"
                            "Content-Type: image/jpeg\r\n"
                            "Content-Length: %llu\r\n"
                            "X-Content-Type-Options: nosniff\r\n"
                            "%s"
                            "%s\r\n\r\n",
                            (unsigned long long)thm_sz,
                            k_no_store,
                            keep_alive ? "Connection: keep-alive\r\nKeep-Alive: timeout=10, max=64"
                                       : "Connection: close");
                        bool ok = (hn > 0 && (size_t)hn < sizeof(hdr) &&
                                   send_all(fd, hdr, (size_t)hn) == 0);
                        if (ok && !head_only) {
                            uint64_t rem = thm_sz;
                            while (rem > 0u && !s_http_stop) {
                                uint32_t chunk = (rem > io_cap) ? (uint32_t)io_cap : (uint32_t)rem;
                                int r = ctx->ops.read_ro(fh, io_buf, chunk);
                                if (r <= 0) { ok = false; break; }
                                if (send_all(fd, io_buf, (size_t)r) != 0) { ok = false; break; }
                                rem -= (uint64_t)r;
                            }
                        }
                        (void)ctx->ops.close_ro(fh);
                        pthread_mutex_unlock(&s_thumb_fsys_lock);
                        return ok && keep_alive;
                    }
                    pthread_mutex_unlock(&s_thumb_fsys_lock);
                }
            }
        }
    }
    bool is_jpeg = zvp_share_media_kind_is_jpeg(kind);
    if ((is_jpeg || kind == ZVP_MEDIA_ARW) &&
        ctx->ops.open_ro && ctx->ops.read_ro && ctx->ops.seek_ro && ctx->ops.close_ro) {
        /* 串行化单次缩略图 Fsys 读取周期，避免多 Worker 并发持有跨核 Fsys 句柄 */
        pthread_mutex_lock(&s_thumb_fsys_lock);
        int fh = -1;
        if (ctx->ops.open_ro(path, &fh) == 0 && fh >= 0) {
            size_t hdr_want = (io_cap < ZVP_HTTP_HDR_READ) ? io_cap : ZVP_HTTP_HDR_READ;
            size_t got = 0u;
            while (got < hdr_want) {
                int r = ctx->ops.read_ro(fh, io_buf + got, (uint32_t)(hdr_want - got));
                if (r <= 0) break;
                got += (size_t)r;
            }
            uint32_t off = 0u, len = 0u;
            bool has_thumb = zvp_share_extract_thumb_range(io_buf, got, kind, &off, &len);
            if (has_thumb && (size_t)off + (size_t)len <= got) {
                (void)ctx->ops.close_ro(fh);
                pthread_mutex_unlock(&s_thumb_fsys_lock);
                return send_simple_resp(fd, 200, "OK", "image/jpeg",
                                        io_buf + off, len, k_no_store, keep_alive, head_only);
            }
            if (has_thumb && len > 0u && len <= max_thumb_sz) {
                int64_t new_pos = 0;
                if (ctx->ops.seek_ro(fh, (int64_t)off, SEEK_SET, &new_pos) == 0) {
                    /* 复用 Worker io_buf 直接流式输出，彻底消除高频 malloc/free 堆碎片 */
                    char hdr[384];
                    int hn = snprintf(
                        hdr, sizeof(hdr),
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: image/jpeg\r\n"
                        "Content-Length: %u\r\n"
                        "X-Content-Type-Options: nosniff\r\n"
                        "%s"
                        "%s\r\n\r\n",
                        (unsigned)len,
                        k_no_store,
                        keep_alive ? "Connection: keep-alive\r\nKeep-Alive: timeout=10, max=64"
                                   : "Connection: close");
                    bool ok = (hn > 0 && (size_t)hn < sizeof(hdr) &&
                               send_all(fd, hdr, (size_t)hn) == 0);
                    if (ok && !head_only) {
                        uint32_t rem = len;
                        while (rem > 0u && !s_http_stop) {
                            uint32_t chunk = (rem > io_cap) ? (uint32_t)io_cap : rem;
                            int r = ctx->ops.read_ro(fh, io_buf, chunk);
                            if (r <= 0) { ok = false; break; }
                            if (send_all(fd, io_buf, (size_t)r) != 0) { ok = false; break; }
                            rem -= (uint32_t)r;
                        }
                    }
                    (void)ctx->ops.close_ro(fh);
                    pthread_mutex_unlock(&s_thumb_fsys_lock);
                    return ok && keep_alive;
                }
            }
            /* Live 实况照片 (Motion Photo)：无 EXIF 缩略图时截取前置封面 JPEG 到首个 EOI (FF D9) */
            if (kind == ZVP_MEDIA_LIVE && got >= 4u && io_buf[0] == 0xFFu && io_buf[1] == 0xD8u) {
                while (got < io_cap) {
                    int r = ctx->ops.read_ro(fh, io_buf + got, (uint32_t)(io_cap - got));
                    if (r <= 0) break;
                    got += (size_t)r;
                }
                size_t jend = zvp_share_find_jpeg_end(io_buf, got);
                if (jend > 0u) {
                    (void)ctx->ops.close_ro(fh);
                    pthread_mutex_unlock(&s_thumb_fsys_lock);
                    return send_simple_resp(fd, 200, "OK", "image/jpeg",
                                            io_buf, jend, k_no_store, keep_alive, head_only);
                }
                /* 封面超过 Worker io_buf (256KB) 时临时扩读到 512KB */
                const size_t live_cap = 512u * 1024u;
                if (cur_sz > got && io_cap < live_cap) {
                    uint8_t *lbuf = (uint8_t *)malloc(live_cap);
                    if (lbuf) {
                        memcpy(lbuf, io_buf, got);
                        size_t lgot = got;
                        while (lgot < live_cap) {
                            int r = ctx->ops.read_ro(fh, lbuf + lgot, (uint32_t)(live_cap - lgot));
                            if (r <= 0) break;
                            lgot += (size_t)r;
                        }
                        jend = zvp_share_find_jpeg_end(lbuf, lgot);
                        (void)ctx->ops.close_ro(fh);
                        pthread_mutex_unlock(&s_thumb_fsys_lock);
                        bool res = false;
                        if (jend > 0u) {
                            res = send_simple_resp(fd, 200, "OK", "image/jpeg",
                                                   lbuf, jend, k_no_store, keep_alive, head_only);
                            free(lbuf);
                            return res;
                        }
                        free(lbuf);
                        goto send_svg;
                    }
                }
            }
            /* 双重曝光 / 美颜成片通常无 EXIF 内嵌缩略图：直接流式输出原 JPG（零 malloc） */
            uint64_t full_max = want_preview ? (16u * 1024u * 1024u) : (8u * 1024u * 1024u);
            if ((kind == ZVP_MEDIA_DOUBLE || kind == ZVP_MEDIA_BEAUTY) &&
                cur_sz > 0u && cur_sz <= full_max &&
                got >= 2u && io_buf[0] == 0xFFu && io_buf[1] == 0xD8u) {
                char hdr[384];
                int hn = snprintf(
                    hdr, sizeof(hdr),
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Type: image/jpeg\r\n"
                    "Content-Length: %llu\r\n"
                    "X-Content-Type-Options: nosniff\r\n"
                    "%s"
                    "%s\r\n\r\n",
                    (unsigned long long)cur_sz,
                    k_no_store,
                    keep_alive ? "Connection: keep-alive\r\nKeep-Alive: timeout=10, max=64"
                               : "Connection: close");
                bool ok = (hn > 0 && (size_t)hn < sizeof(hdr) &&
                           send_all(fd, hdr, (size_t)hn) == 0);
                if (ok && !head_only) {
                    size_t first_send = (got <= cur_sz) ? got : (size_t)cur_sz;
                    if (first_send > 0u && send_all(fd, io_buf, first_send) != 0) {
                        ok = false;
                    }
                    uint64_t rem = cur_sz - first_send;
                    while (ok && rem > 0u && !s_http_stop) {
                        uint32_t chunk = (rem > io_cap) ? (uint32_t)io_cap : (uint32_t)rem;
                        int r = ctx->ops.read_ro(fh, io_buf, chunk);
                        if (r <= 0) { ok = false; break; }
                        if (send_all(fd, io_buf, (size_t)r) != 0) { ok = false; break; }
                        rem -= (uint64_t)r;
                    }
                }
                (void)ctx->ops.close_ro(fh);
                pthread_mutex_unlock(&s_thumb_fsys_lock);
                return ok && keep_alive;
            }
            (void)ctx->ops.close_ro(fh);
        }
        pthread_mutex_unlock(&s_thumb_fsys_lock);
    }

send_svg:
    ;
    const char *lbl = (kind == ZVP_MEDIA_MP4) ? "MP4"
                    : ((kind == ZVP_MEDIA_ARW) ? "ARW"
                    : ((kind == ZVP_MEDIA_DOUBLE) ? "DBL"
                    : ((kind == ZVP_MEDIA_LIVE) ? "LIVE"
                    : ((kind == ZVP_MEDIA_BEAUTY) ? "BTY" : "IMG"))));
    char svg[256];
    int sn = snprintf(
        svg, sizeof(svg),
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 180 120'>"
        "<rect width='180' height='120' fill='#1c2029'/>"
        "<text x='90' y='66' fill='#ff6b2c' font-family='sans-serif' font-size='22' "
        "font-weight='bold' text-anchor='middle'>%s</text></svg>", lbl);
    if (sn > 0) {
        return send_simple_resp(fd, 200, "OK", "image/svg+xml", svg, (size_t)sn,
                                "Cache-Control: no-store, no-cache, must-revalidate, max-age=0\r\nPragma: no-cache\r\n", keep_alive, head_only);
    }
    return false;
}

static bool handle_file_req(int fd, zvp_share_ctx_t *ctx, const char *query,
                            const char *req_hdrs, uint8_t *io_buf, size_t io_cap,
                            bool keep_alive, bool head_only)
{
    char path[128] = { 0 };
    char dl[8] = { 0 };
    if (!extract_query_param(query, "path", path, sizeof(path)) || !is_safe_fs_path(path)) {
        return send_simple_resp(fd, 400, "Bad Request", "text/plain", "bad path", 8u,
                                NULL, keep_alive, head_only);
    }
    (void)extract_query_param(query, "dl", dl, sizeof(dl));

    if (!ctx->ops.open_ro || !ctx->ops.read_ro || !ctx->ops.seek_ro ||
        !ctx->ops.close_ro || !ctx->ops.stat_path) {
        return send_simple_resp(fd, 503, "Service Unavailable", "text/plain", "no fsys", 7u,
                                NULL, keep_alive, head_only);
    }

    /* 优先命中已扫描缓存避免重复跨核 Fsys_Stat */
    uint64_t total_sz = lookup_cached_size(ctx, path);
    if (total_sz == 0u) {
        if (ctx->ops.stat_path(path, &total_sz, NULL) != 0 || total_sz == 0u) {
            return send_simple_resp(fd, 404, "Not Found", "text/plain", "not found", 9u,
                                    NULL, keep_alive, head_only);
        }
    }

    char etag[40] = { 0 };
    (void)zvp_share_build_etag(path, total_sz, etag, sizeof(etag));
    if (etag_matches_header(req_hdrs, etag)) {
        char extra[160];
        snprintf(extra, sizeof(extra), "ETag: %s\r\nAccept-Ranges: bytes\r\n", etag);
        return send_simple_resp(fd, 304, "Not Modified", mime_for_kind(zvp_share_classify_media(path)),
                                NULL, 0u, extra, keep_alive, true);
    }

    uint64_t r_start = 0u, r_end = total_sz - 1u;
    bool is_partial = false;
    const char *rng = find_header_ci(req_hdrs, "Range");
    if (rng) {
        char rng_line[128];
        const char *eol = strstr(rng, "\r\n");
        size_t rl = eol ? (size_t)(eol - rng) : strlen(rng);
        if (rl >= sizeof(rng_line)) rl = sizeof(rng_line) - 1u;
        memcpy(rng_line, rng, rl);
        rng_line[rl] = '\0';
        is_partial = zvp_share_parse_range(rng_line, total_sz, &r_start, &r_end);
        if (!is_partial) {
            char extra[96];
            snprintf(extra, sizeof(extra), "Content-Range: bytes */%llu\r\n",
                     (unsigned long long)total_sz);
            return send_simple_resp(fd, 416, "Range Not Satisfiable", "text/plain",
                                    "bad range", 9u, extra, keep_alive, head_only);
        }
    }

    int fh = -1;
    if (!head_only) {
        if (ctx->ops.open_ro(path, &fh) != 0 || fh < 0) {
            return send_simple_resp(fd, 404, "Not Found", "text/plain", "open failed", 11u,
                                    NULL, keep_alive, false);
        }
        if (r_start > 0u) {
            int64_t pos = 0;
            if (ctx->ops.seek_ro(fh, (int64_t)r_start, SEEK_SET, &pos) != 0) {
                (void)ctx->ops.close_ro(fh);
                return send_simple_resp(fd, 500, "Internal Error", "text/plain", "seek failed", 11u,
                                        NULL, keep_alive, false);
            }
        }
    }

    const char *slash = strrchr(path, '/');
    char fname[64];
    sanitize_filename(slash ? (slash + 1) : "file.bin", fname, sizeof(fname));
    zvp_share_media_kind_t kind = zvp_share_classify_media(fname);
    uint64_t content_len = r_end - r_start + 1u;

    /* 大文件传输关闭 keep-alive 更利于及时回收 FD 与释放发送缓冲 */
    bool use_ka = keep_alive && (content_len <= (512u * 1024u));
    char hdr[640];
    int hn = 0;
    if (is_partial) {
        hn = snprintf(
            hdr, sizeof(hdr),
            "HTTP/1.1 206 Partial Content\r\n"
            "Content-Type: %s\r\n"
            "Content-Length: %llu\r\n"
            "Content-Range: bytes %llu-%llu/%llu\r\n"
            "Accept-Ranges: bytes\r\n"
            "ETag: %s\r\n"
            "X-Content-Type-Options: nosniff\r\n"
            "%s%s%s"
            "%s\r\n\r\n",
            mime_for_kind(kind), (unsigned long long)content_len,
            (unsigned long long)r_start, (unsigned long long)r_end, (unsigned long long)total_sz,
            etag,
            dl[0] ? "Content-Disposition: attachment; filename=\"" : "",
            dl[0] ? fname : "",
            dl[0] ? "\"\r\n" : "",
            use_ka ? "Connection: keep-alive\r\nKeep-Alive: timeout=10, max=64"
                   : "Connection: close");
    } else {
        hn = snprintf(
            hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: %s\r\n"
            "Content-Length: %llu\r\n"
            "Accept-Ranges: bytes\r\n"
            "ETag: %s\r\n"
            "X-Content-Type-Options: nosniff\r\n"
            "%s%s%s"
            "%s\r\n\r\n",
            mime_for_kind(kind), (unsigned long long)content_len,
            etag,
            dl[0] ? "Content-Disposition: attachment; filename=\"" : "",
            dl[0] ? fname : "",
            dl[0] ? "\"\r\n" : "",
            use_ka ? "Connection: keep-alive\r\nKeep-Alive: timeout=10, max=64"
                   : "Connection: close");
    }

    bool ok = (hn > 0 && (size_t)hn < sizeof(hdr) && send_all(fd, hdr, (size_t)hn) == 0);
    if (!head_only) {
        bool use_cork = (content_len >= (256u * 1024u) && s_fn_sso != NULL);
        uint8_t *big_buf = NULL;
        uint8_t *big_buf2 = NULL;
        uint8_t *tx_buf = io_buf;
        size_t tx_cap = io_cap;
        if (ok && content_len >= ZVP_HTTP_RA_MIN_SZ && io_cap < ZVP_HTTP_LARGE_CHK_SZ) {
            big_buf = (uint8_t *)malloc(ZVP_HTTP_LARGE_CHK_SZ);
            if (big_buf) {
                tx_buf = big_buf;
                tx_cap = ZVP_HTTP_LARGE_CHK_SZ;
            }
        }
        zvp_share_ra_t ra;
        bool use_ra = false;
        if (ok && content_len >= ZVP_HTTP_RA_MIN_SZ && s_ra_pt.create && s_ra_pt.join) {
            big_buf2 = (uint8_t *)malloc(tx_cap);
            if (big_buf2 &&
                zvp_share_ra_start(&ra, &s_ra_pt, ctx->ops.read_ro, zvp_monotonic_ms,
                                   fh, tx_buf, big_buf2, tx_cap, content_len) == 0) {
                use_ra = true;
            }
        }
        if (ok && use_cork) {
            int zero = 0, one = 1;
            /* 256-512KB bulk HTTP writes already saturate MSS; NODELAY avoids 200ms Linux 3.0 cork stalls on SD refill */
            (void)s_fn_sso(fd, IPPROTO_TCP, TCP_CORK, &zero, (socklen_t)sizeof(zero));
            (void)s_fn_sso(fd, IPPROTO_TCP, TCP_NODELAY, &one, (socklen_t)sizeof(one));
        }
        uint64_t t0 = zvp_monotonic_ms();
        uint64_t read_ms = 0u, send_ms = 0u;
        uint64_t sent_bytes = 0u;
        if (ok && use_ra) {
            while (!s_http_stop) {
                const uint8_t *ptr = NULL;
                size_t len = 0u;
                int ar = zvp_share_ra_acquire(&ra, &ptr, &len);
                if (ar < 0) { ok = false; break; }
                if (ar == 0) break;
                uint64_t ts0 = zvp_monotonic_ms();
                int sr = send_all(fd, ptr, len);
                send_ms += (zvp_monotonic_ms() - ts0);
                zvp_share_ra_release(&ra);
                if (sr != 0) { ok = false; break; }
                sent_bytes += (uint64_t)len;
            }
            read_ms = zvp_share_ra_read_ms(&ra);
            zvp_share_ra_close(&ra);
        } else if (ok) {
            uint64_t rem = content_len;
            while (rem > 0u && !s_http_stop) {
                uint32_t want = (rem > tx_cap) ? (uint32_t)tx_cap : (uint32_t)rem;
                uint64_t tr0 = zvp_monotonic_ms();
                int r = ctx->ops.read_ro(fh, tx_buf, want);
                uint64_t tr1 = zvp_monotonic_ms();
                read_ms += (tr1 - tr0);
                if (r <= 0) { ok = false; break; }
                if (send_all(fd, tx_buf, (size_t)r) != 0) { ok = false; break; }
                send_ms += (zvp_monotonic_ms() - tr1);
                sent_bytes += (uint64_t)r;
                rem -= (uint64_t)r;
            }
        }
        if (use_cork) {
            int zero = 0, one = 1;
            (void)s_fn_sso(fd, IPPROTO_TCP, TCP_CORK, &zero, (socklen_t)sizeof(zero));
            (void)s_fn_sso(fd, IPPROTO_TCP, TCP_NODELAY, &one, (socklen_t)sizeof(one));
        }
        if (use_ra && ra.running) {
            zvp_share_ra_close(&ra);
        }
        free(big_buf2);
        free(big_buf);
        (void)ctx->ops.close_ro(fh);
        if (sent_bytes > 0u) {
            __atomic_add_fetch(&ctx->http_bytes_sent, sent_bytes, __ATOMIC_RELAXED);
            if (sent_bytes >= (256u * 1024u)) {
                uint64_t dt = zvp_monotonic_ms() - t0;
                if (dt == 0u) dt = 1u;
                uint32_t kbps = (uint32_t)((sent_bytes * 1000u) / (dt * 1024u));
                ctx->http_last_kbps = kbps;
                zvp_logf("[share] http sent %s %lluB in %llums (%uKB/s) [read=%llums send=%llums chk=%uKB cork=%d ra=%d]",
                         fname, (unsigned long long)sent_bytes,
                         (unsigned long long)dt, (unsigned)kbps,
                         (unsigned long long)read_ms, (unsigned long long)send_ms,
                         (unsigned)(tx_cap / 1024u), use_cork ? 1 : 0, use_ra ? 1 : 0);
            }
        }
    }
    return ok && use_ka;
}

static void *apply_wifi_bg_thread(void *arg)
{
    zvp_share_ctx_t *ctx = (zvp_share_ctx_t *)arg;
    usleep(200000);
    if (!ctx) return NULL;
    if (zvp_share_set_enabled(ctx, false) == 0) {
        for (int i = 0; i < 60 && ctx->busy; ++i) {
            usleep(100000);
        }
    }
    (void)zvp_share_set_enabled(ctx, true);
    return NULL;
}

static bool parse_content_length_hdr(const char *s, size_t *out_len)
{
    if (!s || !out_len) return false;
    while (*s == ' ' || *s == '\t') s++;
    if (*s < '0' || *s > '9') return false;
    size_t v = 0u;
    while (*s >= '0' && *s <= '9') {
        size_t d = (size_t)(*s - '0');
        if (v > (SIZE_MAX - d) / 10u) return false;
        v = v * 10u + d;
        s++;
    }
    while (*s == ' ' || *s == '\t') s++;
    if (*s != '\0' && *s != '\r' && *s != '\n') return false;
    *out_len = v;
    return true;
}

/* 返回 true 表示可继续复用此连接处理下一条 HTTP/1.1 Keep-Alive 请求 */
static bool dispatch_one_request(int cfd, zvp_share_ctx_t *ctx, uint8_t *io_buf,
                                 size_t io_cap)
{
    char req[4096];
    size_t rlen = 0u;
    int wait_ms = 1000;
    while (rlen + 1u < sizeof(req) && !s_http_stop) {
        ssize_t n = t_ssl ? (ssize_t)zvp_tls_read(t_ssl, req + rlen, sizeof(req) - 1u - rlen)
                          : recv(cfd, req + rlen, sizeof(req) - 1u - rlen, MSG_DONTWAIT);
        if (n > 0) {
            rlen += (size_t)n;
            req[rlen] = '\0';
            if (strstr(req, "\r\n\r\n") != NULL) break;
            wait_ms = 2000;
            continue;
        }
        if (n == 0) return false;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            int pr = wait_fd(cfd, POLLIN, wait_ms);
            if (pr <= 0) return false;
            continue;
        }
        return false;
    }
    if (rlen < 12u) return false;

    char method[16] = { 0 };
    char target[512] = { 0 };
    const char *rp = req;
    while (*rp == ' ' || *rp == '\t') rp++;
    size_t mi = 0u;
    while (*rp && *rp != ' ' && *rp != '\t' && *rp != '\r' && *rp != '\n') {
        if (mi + 1u < sizeof(method)) method[mi++] = *rp;
        rp++;
    }
    method[mi] = '\0';
    while (*rp == ' ' || *rp == '\t') rp++;
    size_t ti = 0u;
    while (*rp && *rp != ' ' && *rp != '\t' && *rp != '\r' && *rp != '\n') {
        if (ti + 1u < sizeof(target)) target[ti++] = *rp;
        rp++;
    }
    target[ti] = '\0';
    if (mi == 0u || ti == 0u) {
        (void)send_simple_resp(cfd, 400, "Bad Request", "text/plain", "bad req", 7u, NULL, false, false);
        return false;
    }

    bool is_head = (strcmp(method, "HEAD") == 0);
    bool is_get  = (strcmp(method, "GET") == 0) || is_head;
    /* One request per connection: a worker must return to accept() immediately.
     * Holding idle keep-alive sockets parked 2 of the browser's 6 per-host
     * connections for 10s when all 4 workers were waiting on idle clients. */
    bool keep_alive = false;

    char *hdr_end = strstr(req, "\r\n\r\n");
    const char *body = hdr_end ? (hdr_end + 4) : "";
    size_t body_have = hdr_end ? (rlen - (size_t)(body - req)) : 0u;
    const char *cl_hdr = find_header_ci(req, "Content-Length");
    size_t content_len = 0u;
    if (cl_hdr) {
        if (!parse_content_length_hdr(cl_hdr, &content_len)) {
            (void)send_simple_resp(cfd, 400, "Bad Request", "text/plain",
                                   "bad content-length", 18u, NULL, false, false);
            return false;
        }
        if (content_len > sizeof(req)) {
            (void)send_simple_resp(cfd, 413, "Payload Too Large", "text/plain",
                                   "payload too large", 17u, NULL, false, false);
            return false;
        }
    }
    while (body_have < content_len && rlen + 1u < sizeof(req) && !s_http_stop) {
        ssize_t n = t_ssl ? (ssize_t)zvp_tls_read(t_ssl, req + rlen, sizeof(req) - 1u - rlen)
                          : recv(cfd, req + rlen, sizeof(req) - 1u - rlen, MSG_DONTWAIT);
        if (n > 0) {
            rlen += (size_t)n;
            body_have += (size_t)n;
            req[rlen] = '\0';
            continue;
        }
        if (n == 0) break;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (wait_fd(cfd, POLLIN, 1500) <= 0) break;
            continue;
        }
        break;
    }

    char *qmark = strchr(target, '?');
    const char *query = "";
    if (qmark) {
        *qmark = '\0';
        query = qmark + 1;
    }

    char q_tok[24] = { 0 };
    char h_tok[24] = { 0 };
    (void)extract_query_param(query, "t", q_tok, sizeof(q_tok));
    const char *h_tok_raw = find_header_ci(req, "X-ZVP-Token");
    if (h_tok_raw) {
        size_t ti_len = 0u;
        while (h_tok_raw[ti_len] && h_tok_raw[ti_len] != '\r' && h_tok_raw[ti_len] != '\n' &&
               ti_len + 1u < sizeof(h_tok)) {
            h_tok[ti_len] = h_tok_raw[ti_len];
            ti_len++;
        }
        while (ti_len > 0u && (h_tok[ti_len - 1u] == ' ' || h_tok[ti_len - 1u] == '\t')) {
            ti_len--;
        }
        h_tok[ti_len] = '\0';
    }
    const char *cookie_hdr = find_header_ci(req, "Cookie");
    bool tok_from_query = zvp_share_token_matches(ctx, q_tok);
    bool authed = zvp_share_check_http_auth(ctx, q_tok, h_tok, cookie_hdr);

    __atomic_add_fetch(&ctx->http_active_reqs, 1u, __ATOMIC_RELAXED);
    bool cont = false;

    if (is_get && (strcmp(target, "/") == 0 || strcmp(target, "/index.html") == 0)) {
        if (!authed) {
            cont = send_simple_resp(cfd, 401, "Unauthorized", "text/html; charset=utf-8",
                                    g_zvp_share_auth_html, sizeof(g_zvp_share_auth_html) - 1u,
                                    "Cache-Control: no-store, no-cache, must-revalidate, max-age=0\r\n"
                                    "Pragma: no-cache\r\nReferrer-Policy: no-referrer\r\n",
                                    keep_alive, is_head);
        } else if (tok_from_query) {
            char redir_hdr[256];
            snprintf(redir_hdr, sizeof(redir_hdr),
                     "Location: /\r\n"
                     "Set-Cookie: zvp_tok=%s; Path=/; Max-Age=31536000; HttpOnly; SameSite=Strict\r\n"
                     "Cache-Control: no-store, no-cache, must-revalidate, max-age=0\r\n"
                     "Pragma: no-cache\r\nReferrer-Policy: no-referrer\r\n",
                     ctx->http_token);
            cont = send_simple_resp(cfd, 302, "Found", "text/plain", "", 0u,
                                    redir_hdr, keep_alive, is_head);
        } else {
            cont = send_simple_resp(cfd, 200, "OK", "text/html; charset=utf-8",
                                    g_zvp_share_index_html, sizeof(g_zvp_share_index_html) - 1u,
                                    "Cache-Control: no-store, no-cache, must-revalidate, max-age=0\r\n"
                                    "Pragma: no-cache\r\nReferrer-Policy: no-referrer\r\n",
                                    keep_alive, is_head);
        }
    } else if (!authed) {
        static const char k_unauth[] = "{\"ok\":false,\"err\":\"unauthorized\"}";
        cont = send_simple_resp(cfd, 401, "Unauthorized", "application/json; charset=utf-8",
                                k_unauth, sizeof(k_unauth) - 1u,
                                "Cache-Control: no-store\r\n",
                                keep_alive, is_head);
    } else if (strcmp(method, "POST") == 0 &&
               !zvp_share_origin_matches_host(find_header_ci(req, "Origin"),
                                              find_header_ci(req, "Host"))) {
        static const char k_forbid[] = "{\"ok\":false,\"err\":\"forbidden origin\"}";
        cont = send_simple_resp(cfd, 403, "Forbidden", "application/json; charset=utf-8",
                                k_forbid, sizeof(k_forbid) - 1u,
                                "Cache-Control: no-store\r\n",
                                keep_alive, false);
    } else if (is_get && strcmp(target, "/api/status") == 0) {
        size_t slen = zvp_share_build_status_json(ctx, (char *)io_buf, io_cap);
        cont = send_simple_resp(cfd, 200, "OK", "application/json; charset=utf-8",
                                io_buf, slen, NULL, keep_alive, is_head);
    } else if (is_get && strcmp(target, "/api/media") == 0) {
        char tf[16] = "all";
        char df[16] = { 0 };
        char ob[16] = { 0 }, lb[16] = { 0 }, rs[8] = { 0 };
        (void)extract_query_param(query, "type", tf, sizeof(tf));
        (void)extract_query_param(query, "date", df, sizeof(df));
        (void)extract_query_param(query, "offset", ob, sizeof(ob));
        (void)extract_query_param(query, "limit", lb, sizeof(lb));
        (void)extract_query_param(query, "rescan", rs, sizeof(rs));
        uint32_t off = ob[0] ? (uint32_t)atoi(ob) : 0u;
        uint32_t lim = lb[0] ? (uint32_t)atoi(lb) : 48u;
        size_t jlen = 0u;
        /* 首页加载/下拉刷新/切换分类 (offset=0) 自动重扫 SD 卡（300ms 防抖），彻底解决录完视频不显示 MP4 */
        pthread_mutex_lock(&s_media_lock);
        if (off == 0u && rs[0] != '0' && !s_http_stop) {
            uint64_t now_ms = zvp_monotonic_ms();
            if (rs[0] == '1' || s_last_http_scan_ms == 0u || now_ms - s_last_http_scan_ms >= 300u) {
                (void)zvp_share_refresh_media(ctx);
                s_last_http_scan_ms = now_ms;
            }
        }
        jlen = zvp_share_build_media_json_ex(ctx, tf, df[0] ? df : NULL, off, lim, (char *)io_buf, io_cap);
        pthread_mutex_unlock(&s_media_lock);
        cont = send_simple_resp(cfd, 200, "OK", "application/json; charset=utf-8",
                                io_buf, jlen,
                                "Cache-Control: no-store, no-cache, must-revalidate, max-age=0\r\nPragma: no-cache\r\n",
                                keep_alive, is_head);
    } else if (is_get && strcmp(target, "/api/fs") == 0) {
        cont = handle_fs_req(cfd, ctx, query, io_buf, io_cap, keep_alive, is_head);
    } else if (is_get && strcmp(target, "/api/thumb") == 0) {
        cont = handle_thumb_req(cfd, ctx, query, req, io_buf, io_cap, keep_alive, is_head);
    } else if (is_get && strcmp(target, "/api/file") == 0) {
        cont = handle_file_req(cfd, ctx, query, req, io_buf, io_cap, keep_alive, is_head);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/scan") == 0) {
        pthread_mutex_lock(&s_media_lock);
        int rc = zvp_share_refresh_media(ctx);
        s_last_http_scan_ms = zvp_monotonic_ms();
        uint32_t total = ctx->media_count;
        uint32_t mp4 = ctx->media_mp4_count;
        pthread_mutex_unlock(&s_media_lock);
        char resp[128];
        int rn = snprintf(resp, sizeof(resp), "{\"ok\":%s,\"total\":%u,\"mp4\":%u}",
                          (rc == 0) ? "true" : "false", (unsigned)total, (unsigned)mp4);
        cont = send_simple_resp(cfd, 200, "OK", "application/json", resp, (size_t)rn,
                                "Cache-Control: no-store, no-cache, must-revalidate, max-age=0\r\nPragma: no-cache\r\n",
                                keep_alive, false);
    } else if (is_get && strcmp(target, "/api/config") == 0) {
        size_t clen = zvp_share_build_config_json(ctx, (char *)io_buf, io_cap);
        cont = send_simple_resp(cfd, 200, "OK", "application/json; charset=utf-8",
                                io_buf, clen, NULL, keep_alive, is_head);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/config") == 0) {
        char old_tok[16];
        snprintf(old_tok, sizeof(old_tok), "%s", ctx->http_token);
        int rc = zvp_share_apply_config_json(ctx, body, body_have);
        const char *ok_str = (rc == 0) ? "{\"ok\":true}" : "{\"ok\":false}";
        char cookie_hdr[192] = { 0 };
        if (rc == 0 && ctx->http_token[0] != '\0' && strcmp(old_tok, ctx->http_token) != 0) {
            snprintf(cookie_hdr, sizeof(cookie_hdr),
                     "Set-Cookie: zvp_tok=%s; Path=/; Max-Age=31536000; HttpOnly; SameSite=Strict\r\n"
                     "Cache-Control: no-store\r\n",
                     ctx->http_token);
        }
        cont = send_simple_resp(cfd, 200, "OK", "application/json", ok_str, strlen(ok_str),
                                cookie_hdr[0] ? cookie_hdr : NULL, keep_alive, false);
    } else if (is_get && strcmp(target, "/api/myip") == 0) {
        struct sockaddr_in peer;
        socklen_t plen = (socklen_t)sizeof(peer);
        memset(&peer, 0, sizeof(peer));
        char resp[96];
        if (getpeername(cfd, (struct sockaddr *)&peer, &plen) == 0 && peer.sin_family == AF_INET) {
            uint32_t a = ntohl(peer.sin_addr.s_addr);
            int rn = snprintf(resp, sizeof(resp), "{\"ok\":true,\"ip\":\"%u.%u.%u.%u\"}",
                              (unsigned)((a >> 24) & 0xFFu), (unsigned)((a >> 16) & 0xFFu),
                              (unsigned)((a >> 8) & 0xFFu), (unsigned)(a & 0xFFu));
            cont = send_simple_resp(cfd, 200, "OK", "application/json", resp, (size_t)rn,
                                    NULL, keep_alive, is_head);
        } else {
            const char *fail_s = "{\"ok\":false,\"ip\":\"\"}";
            cont = send_simple_resp(cfd, 200, "OK", "application/json", fail_s, strlen(fail_s),
                                    NULL, keep_alive, is_head);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/apply_wifi") == 0) {
        (void)send_simple_resp(cfd, 200, "OK", "application/json", "{\"ok\":true}", 11u,
                               NULL, false, false);
        fn_pt_create_t fn_cr = (fn_pt_create_t)dlsym(RTLD_DEFAULT, "pthread_create");
        fn_pt_detach_t fn_det = (fn_pt_detach_t)dlsym(RTLD_DEFAULT, "pthread_detach");
        fn_pt_attr_init_t fn_ai = (fn_pt_attr_init_t)dlsym(RTLD_DEFAULT, "pthread_attr_init");
        fn_pt_attr_setstack_t fn_as = (fn_pt_attr_setstack_t)dlsym(RTLD_DEFAULT, "pthread_attr_setstacksize");
        fn_pt_attr_destroy_t fn_ad = (fn_pt_attr_destroy_t)dlsym(RTLD_DEFAULT, "pthread_attr_destroy");
        if (fn_cr && !ctx->busy) {
            pthread_t tid;
            pthread_attr_t attr;
            bool use_attr = (fn_ai && fn_as && fn_ai(&attr) == 0);
            if (use_attr) (void)fn_as(&attr, ZVP_HTTP_STACK_SZ);
            if (fn_cr(&tid, use_attr ? &attr : NULL, apply_wifi_bg_thread, ctx) == 0 && fn_det) {
                (void)fn_det(tid);
            }
            if (use_attr && fn_ad) (void)fn_ad(&attr);
        }
        cont = false;
    } else if (is_get && strcmp(target, "/api/ftp_status") == 0) {
        size_t flen = zvp_share_build_ftp_status_json(ctx, (char *)io_buf, io_cap);
        cont = send_simple_resp(cfd, 200, "OK", "application/json; charset=utf-8",
                                io_buf, flen, NULL, keep_alive, is_head);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/ftp_push") == 0) {
        if (!ctx->cfg.ftp_url[0]) {
            const char *err_s = "{\"ok\":false,\"err\":\"FTP URL empty\"}";
            cont = send_simple_resp(cfd, 200, "OK", "application/json; charset=utf-8",
                                    err_s, strlen(err_s), NULL, keep_alive, false);
        } else {
            int enq = 0;
            const char *parr = strstr(body, "\"paths\"");
            if (parr && ctx->ops.ftp_enqueue) {
                const char *p = strchr(parr, '[');
                const char *endb = p ? strchr(p, ']') : NULL;
                while (p && endb && p < endb) {
                    const char *q1 = strchr(p, '"');
                    if (!q1 || q1 >= endb) break;
                    const char *q2 = strchr(q1 + 1, '"');
                    if (!q2 || q2 >= endb) break;
                    size_t plen = (size_t)(q2 - (q1 + 1));
                    if (plen > 0u && plen < 96u) {
                        char fpath[96];
                        memcpy(fpath, q1 + 1, plen);
                        fpath[plen] = '\0';
                        if (is_safe_fs_path(fpath)) {
                            zvp_share_media_item_t it;
                            memset(&it, 0, sizeof(it));
                            snprintf(it.path, sizeof(it.path), "%s", fpath);
                            const char *slash = strrchr(fpath, '/');
                            const char *bname = slash ? (slash + 1) : fpath;
                            snprintf(it.name, sizeof(it.name), "%.31s", bname);
                            it.kind = (uint8_t)zvp_share_classify_media(it.name);
                            it.size_bytes = lookup_cached_size(ctx, it.path);
                            if (it.size_bytes == 0u && ctx->ops.stat_path) {
                                (void)ctx->ops.stat_path(it.path, &it.size_bytes, NULL);
                            }
                            if (ctx->ops.ftp_enqueue(&it) == 0) enq++;
                        }
                    }
                    p = q2 + 1;
                }
            } else {
                int rc = zvp_share_trigger_ftp_push(ctx);
                enq = (rc >= 0) ? rc : 0;
            }
            char resp[128];
            int rn = snprintf(resp, sizeof(resp), "{\"ok\":true,\"queued\":%d}", enq);
            cont = send_simple_resp(cfd, 200, "OK", "application/json",
                                    resp, (size_t)rn, NULL, keep_alive, false);
        }
    } else {
        cont = send_simple_resp(cfd, 404, "Not Found", "text/plain", "not found", 9u,
                                NULL, keep_alive, is_head);
    }

    __atomic_sub_fetch(&ctx->http_active_reqs, 1u, __ATOMIC_RELAXED);
    return cont;
}

static void tune_client_socket(int cfd)
{
    if (s_fn_fc) {
        int fl = s_fn_fc(cfd, F_GETFL, 0);
        if (fl >= 0) (void)s_fn_fc(cfd, F_SETFL, fl | O_NONBLOCK);
    }
    if (s_fn_sso) {
        int yes = 1;
        int sndbuf = ZVP_HTTP_SNDBUF_SZ;
        (void)s_fn_sso(cfd, IPPROTO_TCP, TCP_NODELAY, &yes, (socklen_t)sizeof(yes));
        (void)s_fn_sso(cfd, SOL_SOCKET, SO_SNDBUF, &sndbuf, (socklen_t)sizeof(sndbuf));
    }
}

static void *http_worker_loop(void *arg)
{
    int wid = (int)(intptr_t)arg;
    size_t io_cap = ZVP_HTTP_CHUNK_SZ;
    uint8_t *io_buf = (uint8_t *)malloc(io_cap);
    if (!io_buf) {
        io_cap = ZVP_HTTP_CHUNK_FB_SZ;
        io_buf = (uint8_t *)malloc(io_cap);
    }
    if (!io_buf) {
        zvp_logf("[share] http worker #%d malloc failed", wid);
        return NULL;
    }
    zvp_logf("[share] http worker #%d ready (buf=%uKB)", wid, (unsigned)(io_cap / 1024u));

    while (!s_http_stop) {
        int lfd = __atomic_load_n(&s_listen_fd, __ATOMIC_ACQUIRE);
        if (lfd < 0) break;

        /* 事件驱动等待新连接（空闲 0% CPU，连接到达 0ms 响应） */
        int pr = wait_fd(lfd, POLLIN, 200);
        if (pr <= 0) continue;

        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR && !s_http_stop) {
                zvp_logf("[share] http worker #%d accept err=%d", wid, errno);
                usleep(50000);
            }
            continue;
        }

        tune_client_socket(cfd);
        /* 明文与 TLS 共用一个端口：TLS 记录层第一个字节恒为 0x16(handshake)，
         * 而任何 HTTP 方法名的首字母都是可见 ASCII 字母，两者不会相撞。这样
         * 升级之后旧书签、FTP 页里的 http:// 链接依然能用，不会把人挡在外面。
         * 本分支采用单连接单请求（Connection: close），worker 每次只处理一条。 */
        t_ssl = NULL;
        if (zvp_tls_ready()) {
            unsigned char first = 0;
            int sniffed = -2; /* -2=未收到, -1=对端关闭/等待失败, >=0=首字节 */
            for (int waited = 0; waited < 1500 && !s_http_stop; waited += 50) {
                int wr = wait_fd(cfd, POLLIN, 50);
                if (wr > 0) {
                    ssize_t pn = recv(cfd, &first, 1, MSG_PEEK);
                    sniffed = (pn == 1) ? (int)first : ((pn == 0) ? -1 : -2);
                    break;
                }
                if (wr < 0) { sniffed = -1; break; }
            }
            if (s_http_stop || sniffed < 0) {
                close(cfd);
                continue;
            }
            if (sniffed == 0x16) {
                t_ssl = zvp_tls_accept(cfd);
                if (t_ssl == NULL) { close(cfd); continue; }   /* 握手失败/停止就别硬撑 */
            }
        }
        if (s_http_ctx) {
            (void)dispatch_one_request(cfd, s_http_ctx, io_buf, io_cap);
        }
        if (t_ssl != NULL) { zvp_tls_free(t_ssl); t_ssl = NULL; }
        close(cfd);
    }

    free(io_buf);
    return NULL;
}

int zvp_share_http_start(zvp_share_ctx_t *ctx, uint16_t port)
{
    if (!ctx) return -EINVAL;
    zvp_share_http_stop();
    ctx->https_on = false;

    if (ctx->http_token[0] == '\0') {
        zvp_share_rotate_token(ctx);
    }

    pthread_mutex_lock(&s_http_ctl_lock);
    s_fn_sso = (fn_setsockopt_t)dlsym(RTLD_DEFAULT, "setsockopt");
    s_fn_fc  = (fn_fcntl_t)dlsym(RTLD_DEFAULT, "fcntl");

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        pthread_mutex_unlock(&s_http_ctl_lock);
        return -errno;
    }
    if (s_fn_sso) {
        int yes = 1;
        (void)s_fn_sso(fd, SOL_SOCKET, SO_REUSEADDR, &yes, (socklen_t)sizeof(yes));
    }
    if (s_fn_fc) {
        int flags = s_fn_fc(fd, F_GETFL, 0);
        if (flags >= 0) (void)s_fn_fc(fd, F_SETFL, flags | O_NONBLOCK);
    }

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_ANY);
    uint16_t eport = port ? port : ZVP_SHARE_DEFAULT_HTTP_PORT;
    sin.sin_port = htons(eport);
    if (bind(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0 || listen(fd, 32) != 0) {
        int e = -errno;
        close(fd);
        zvp_logf("[share] http bind/listen(%u) failed rc=%d", (unsigned)eport, e);
        pthread_mutex_unlock(&s_http_ctl_lock);
        return e;
    }

    fn_pt_create_t fn_cr = (fn_pt_create_t)dlsym(RTLD_DEFAULT, "pthread_create");
    if (!fn_cr) {
        close(fd);
        pthread_mutex_unlock(&s_http_ctl_lock);
        return -ENOSYS;
    }

    s_http_ctx = ctx;
    __atomic_store_n(&s_listen_fd, fd, __ATOMIC_RELEASE);
    s_http_stop = false;

    fn_pt_attr_init_t fn_ai = (fn_pt_attr_init_t)dlsym(RTLD_DEFAULT, "pthread_attr_init");
    fn_pt_attr_setstack_t fn_as = (fn_pt_attr_setstack_t)dlsym(RTLD_DEFAULT, "pthread_attr_setstacksize");
    fn_pt_attr_destroy_t fn_ad = (fn_pt_attr_destroy_t)dlsym(RTLD_DEFAULT, "pthread_attr_destroy");
    fn_pt_join_t fn_jn = (fn_pt_join_t)dlsym(RTLD_DEFAULT, "pthread_join");
    s_ra_pt.create       = fn_cr;
    s_ra_pt.join         = fn_jn;
    s_ra_pt.attr_init    = fn_ai;
    s_ra_pt.attr_setstack = fn_as;
    s_ra_pt.attr_destroy = fn_ad;
    pthread_attr_t attr;
    bool use_attr = (fn_ai && fn_as && fn_ai(&attr) == 0);
    if (use_attr) (void)fn_as(&attr, ZVP_HTTP_STACK_SZ);

    /* 证书绑定具体 IP（Safari 不看 CN，只认 subjectAltName），所以要在地址
     * 确定之后、工作线程起来之前就备好。失败就安静地留在明文 HTTP —— 快传
     * 照常可用，只是 iPhone 上没有一键入相册。 */
    ctx->https_on = zvp_tls_start(ctx->active_ip);

    int started = 0;
    for (int i = 0; i < ZVP_HTTP_WORKERS; ++i) {
        if (fn_cr(&s_worker_tids[started], use_attr ? &attr : NULL, http_worker_loop, (void *)(intptr_t)i) == 0) {
            started++;
        }
    }
    if (use_attr && fn_ad) (void)fn_ad(&attr);
    if (started == 0) {
        s_http_stop = true;
        close(fd);
        __atomic_store_n(&s_listen_fd, -1, __ATOMIC_RELEASE);
        zvp_tls_stop();
        ctx->https_on = false;
        s_http_ctx = NULL;
        pthread_mutex_unlock(&s_http_ctl_lock);
        return -EIO;
    }
    s_worker_started = started;
    pthread_mutex_unlock(&s_http_ctl_lock);
    zvp_logf("[share] HTTP server listening on port %u (%d workers, poll+close+256KB+ra512KB+cork+1MBsnd)",
             (unsigned)eport, started);
    return 0;
}

void zvp_share_http_stop(void)
{
    pthread_mutex_lock(&s_http_ctl_lock);
    s_http_stop = true;
    zvp_tls_abort();
    int lfd = __atomic_exchange_n(&s_listen_fd, -1, __ATOMIC_ACQ_REL);
    if (lfd >= 0) {
        close(lfd);
    }
    if (s_worker_started > 0) {
        fn_pt_join_t fn_jn = (fn_pt_join_t)dlsym(RTLD_DEFAULT, "pthread_join");
        if (fn_jn) {
            for (int i = 0; i < s_worker_started; ++i) {
                (void)fn_jn(s_worker_tids[i], NULL);
            }
        }
        s_worker_started = 0;
    }
    /* 工作线程已经 join 完，这时候释放 SSL_CTX 才不会被人半路用到。 */
    zvp_tls_stop();
    if (s_http_ctx) {
        s_http_ctx->https_on = false;
    }
    s_http_ctx = NULL;
    pthread_mutex_unlock(&s_http_ctl_lock);
}
