#include "zvp_share.h"
#include "zvp_i18n.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

static const uint8_t s_share_channels[ZVP_SHARE_CHANNEL_COUNT] = {
    149u, 153u, 157u, 161u, 165u, 36u, 40u, 44u, 48u,
    1u, 6u, 11u
};

static void share_log(const zvp_share_ctx_t *ctx, const char *msg)
{
    if (ctx && ctx->ops.log_msg && msg) {
        ctx->ops.log_msg(msg);
    }
}

static uint64_t share_now_ms(const zvp_share_ctx_t *ctx)
{
    return (ctx && ctx->ops.mono_ms) ? ctx->ops.mono_ms() : 0u;
}

static void set_status(zvp_share_ctx_t *ctx, const char *text)
{
    if (!ctx) return;
    snprintf(ctx->status_text, sizeof(ctx->status_text), "%s", text ? text : "");
}

static void copy_sanitized_line(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0u) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t j = 0u;
    for (size_t i = 0u; src[i] != '\0' && j + 1u < cap; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x20u || c == 0x7fu) continue;
        dst[j++] = (char)c;
    }
    dst[j] = '\0';
}

static int ci_ends_with(const char *str, const char *ext)
{
    size_t slen = str ? strlen(str) : 0u;
    size_t elen = ext ? strlen(ext) : 0u;
    if (slen < elen || elen == 0u) return 0;
    const char *p = str + slen - elen;
    for (size_t i = 0u; i < elen; ++i) {
        if (tolower((unsigned char)p[i]) != tolower((unsigned char)ext[i])) {
            return 0;
        }
    }
    return 1;
}

const uint8_t *zvp_share_get_channels(size_t *out_count)
{
    if (out_count) {
        *out_count = ZVP_SHARE_CHANNEL_COUNT;
    }
    return s_share_channels;
}

bool zvp_share_is_valid_channel(uint8_t ch)
{
    for (size_t i = 0u; i < ZVP_SHARE_CHANNEL_COUNT; ++i) {
        if (s_share_channels[i] == ch) return true;
    }
    return false;
}

uint32_t zvp_share_channel_to_freq(uint8_t ch)
{
    if (ch >= 1u && ch <= 13u) {
        return 2407u + (uint32_t)ch * 5u;
    }
    if (ch == 14u) {
        return 2484u;
    }
    if (ch >= 36u && ch <= 165u) {
        return 5000u + (uint32_t)ch * 5u;
    }
    return 5180u;
}

uint8_t zvp_share_cycle_channel(uint8_t cur_ch, int delta)
{
    int idx = 0;
    for (size_t i = 0u; i < ZVP_SHARE_CHANNEL_COUNT; ++i) {
        if (s_share_channels[i] == cur_ch) {
            idx = (int)i;
            break;
        }
    }
    int n = (int)ZVP_SHARE_CHANNEL_COUNT;
    int next = (idx + delta) % n;
    if (next < 0) next += n;
    return s_share_channels[next];
}

zvp_share_media_kind_t zvp_share_classify_media(const char *filename)
{
    if (!filename || !filename[0]) return ZVP_MEDIA_OTHER;
    if (ci_ends_with(filename, ".jpg") || ci_ends_with(filename, ".jpeg")) {
        return ZVP_MEDIA_JPG;
    }
    if (ci_ends_with(filename, ".arw")) {
        return ZVP_MEDIA_ARW;
    }
    if (ci_ends_with(filename, ".mp4")) {
        return ZVP_MEDIA_MP4;
    }
    return ZVP_MEDIA_OTHER;
}

static bool ci_contains(const char *haystack, const char *needle)
{
    if (!haystack || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; ++p) {
        size_t i = 0u;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            ++i;
        }
        if (i == nlen) return true;
    }
    return false;
}

zvp_share_media_kind_t zvp_share_classify_media_path(const char *path)
{
    zvp_share_media_kind_t base = zvp_share_classify_media(path);
    if (base == ZVP_MEDIA_JPG && path) {
        if (ci_contains(path, "/ZVP/DOUBLE/")) return ZVP_MEDIA_DOUBLE;
        if (ci_contains(path, "/ZVP/LIVE/")) return ZVP_MEDIA_LIVE;
        if (ci_contains(path, "/ZVP/BEAUTY/")) return ZVP_MEDIA_BEAUTY;
    }
    return base;
}

const char *zvp_share_media_kind_str(zvp_share_media_kind_t kind)
{
    switch (kind) {
        case ZVP_MEDIA_JPG:    return "jpg";
        case ZVP_MEDIA_ARW:    return "arw";
        case ZVP_MEDIA_MP4:    return "mp4";
        case ZVP_MEDIA_DOUBLE: return "double";
        case ZVP_MEDIA_LIVE:   return "live";
        case ZVP_MEDIA_BEAUTY: return "beauty";
        default:               return "other";
    }
}

bool zvp_share_media_kind_is_jpeg(zvp_share_media_kind_t kind)
{
    return kind == ZVP_MEDIA_JPG || kind == ZVP_MEDIA_DOUBLE ||
           kind == ZVP_MEDIA_LIVE || kind == ZVP_MEDIA_BEAUTY;
}

size_t zvp_share_find_jpeg_end(const uint8_t *buf, size_t len)
{
    /* 扫描封面 JPEG 到首个 EOI (FF D9)，避免把 Motion Photo 尾部 MP4 当作缩略图返回 */
    if (!buf || len < 4u || buf[0] != 0xFFu || buf[1] != 0xD8u) return 0u;
    size_t i = 2u;
    while (i + 1u < len) {
        if (buf[i] != 0xFFu) {
            i++;
            continue;
        }
        while (i + 1u < len && buf[i + 1u] == 0xFFu) i++;
        if (i + 1u >= len) break;
        uint8_t m = buf[i + 1u];
        if (m == 0xD9u) {
            return i + 2u;
        }
        if (m == 0xDAu) {
            /* 进入 SOS 熵编码区后寻找首个未转义的 FF D9 */
            for (size_t j = i + 2u; j + 1u < len; ++j) {
                if (buf[j] == 0xFFu && buf[j + 1u] == 0xD9u) {
                    return j + 2u;
                }
            }
            return 0u;
        }
        if (m == 0x00u || m == 0x01u || (m >= 0xD0u && m <= 0xD7u)) {
            i += 2u;
            continue;
        }
        if (i + 3u >= len) break;
        size_t seg = ((size_t)buf[i + 2u] << 8) | (size_t)buf[i + 3u];
        if (seg < 2u) break;
        i += 2u + seg;
    }
    return 0u;
}

bool zvp_share_decode_fat_datetime(uint16_t fat_date, uint16_t fat_time,
                                   zvp_share_media_item_t *out)
{
    if (!out || fat_date == 0u || fat_date == 0xFFFFu) return false;
    uint16_t y = (uint16_t)(((fat_date >> 9) & 0x7Fu) + 1980u);
    uint8_t  m = (uint8_t)((fat_date >> 5) & 0x0Fu);
    uint8_t  d = (uint8_t)(fat_date & 0x1Fu);
    if (y < 1980u || y > 2107u || m < 1u || m > 12u || d < 1u || d > 31u) {
        return false;
    }
    uint8_t hh = 0u, mm = 0u, ss = 0u;
    if (fat_time != 0xFFFFu) {
        hh = (uint8_t)((fat_time >> 11) & 0x1Fu);
        mm = (uint8_t)((fat_time >> 5) & 0x3Fu);
        ss = (uint8_t)((fat_time & 0x1Fu) * 2u);
        if (hh > 23u) hh = 0u;
        if (mm > 59u) mm = 0u;
        if (ss > 59u) ss = 58u;
    }
    out->year  = y;
    out->month = m;
    out->day   = d;
    out->hour  = hh;
    out->min   = mm;
    out->sec   = ss;
    return true;
}

int zvp_share_media_vec_push(zvp_share_media_vec_t *vec,
                             const zvp_share_media_item_t *item,
                             uint32_t max_items)
{
    if (!vec || !item || max_items == 0u) return -1;
    if (vec->count >= max_items) return -2;
    if (vec->count >= vec->capacity) {
        uint32_t new_cap = (vec->capacity == 0u) ? 256u : (vec->capacity * 2u);
        if (new_cap < vec->capacity || new_cap > max_items) {
            new_cap = max_items;
        }
        zvp_share_media_item_t *grown =
            (zvp_share_media_item_t *)realloc(vec->items, (size_t)new_cap * sizeof(*grown));
        if (!grown) {
            return -3;
        }
        vec->items = grown;
        vec->capacity = new_cap;
    }
    vec->items[vec->count++] = *item;
    return 0;
}

void zvp_share_media_vec_free(zvp_share_media_vec_t *vec)
{
    if (!vec) return;
    free(vec->items);
    vec->items = NULL;
    vec->count = 0u;
    vec->capacity = 0u;
}

void zvp_share_free_media(zvp_share_ctx_t *ctx)
{
    if (!ctx) return;
    free(ctx->media_items);
    ctx->media_items = NULL;
    ctx->media_count = 0u;
    ctx->media_capacity = 0u;
    ctx->media_jpg_count = 0u;
    ctx->media_arw_count = 0u;
    ctx->media_mp4_count = 0u;
    ctx->media_double_count = 0u;
    ctx->media_live_count = 0u;
    ctx->media_beauty_count = 0u;
}

static uint64_t media_sort_key(const zvp_share_media_item_t *it)
{
    if (!it || it->year < 1980u || it->month < 1u || it->month > 12u ||
        it->day < 1u || it->day > 31u) {
        return 0u;
    }
    return ((uint64_t)it->year << 26) |
           ((uint64_t)it->month << 22) |
           ((uint64_t)it->day << 17) |
           ((uint64_t)it->hour << 12) |
           ((uint64_t)it->min << 6) |
           (uint64_t)it->sec;
}

static int cmp_media_desc(const void *a, const void *b)
{
    const zvp_share_media_item_t *ia = (const zvp_share_media_item_t *)a;
    const zvp_share_media_item_t *ib = (const zvp_share_media_item_t *)b;
    uint64_t ka = media_sort_key(ia);
    uint64_t kb = media_sort_key(ib);
    if (kb != ka) {
        return (kb > ka) ? 1 : -1;
    }
    /* 同时间戳（或无时间戳）按 DCF 文件夹与文件名倒序，最新文件居首 */
    return strcmp(ib->path, ia->path);
}

void zvp_share_sort_media_desc(zvp_share_media_item_t *items, uint32_t count)
{
    if (!items || count < 2u) return;
    qsort(items, count, sizeof(items[0]), cmp_media_desc);
}

static bool pin_is_six_digits(const char *s)
{
    if (!s) return false;
    for (size_t i = 0u; i < ZVP_SHARE_TOKEN_LEN; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
    }
    return s[ZVP_SHARE_TOKEN_LEN] == '\0';
}

void zvp_share_config_set_defaults(zvp_share_config_t *cfg)
{
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->wifi_mode = ZVP_SHARE_WIFI_AP;
    cfg->ap_channel = 149u;
    cfg->ftp_enabled = 0u;
    cfg->ftp_auto_push = 0u;
    cfg->ftp_include_raw = 0u;
    cfg->ftp_dest = ZVP_FTP_DEST_NETDISK;
    cfg->ftp_wm_style = ZVP_FTP_WM_OFF;
    cfg->ftp_live_video = 0u;
    cfg->pb_send_key = 1u; /* 默认回放界面按 REC 键快传当前照片 */
    cfg->auto_start = 0u;
    cfg->http_port = ZVP_SHARE_DEFAULT_HTTP_PORT;
    cfg->http_pin[0] = '\0';
    snprintf(cfg->ap_ssid, sizeof(cfg->ap_ssid), "ZVE10-Share");
    snprintf(cfg->ap_pass, sizeof(cfg->ap_pass), "12345678");
    snprintf(cfg->ftp_remote_dir, sizeof(cfg->ftp_remote_dir), "/DCIM");
}

static char *trim_span(char *s)
{
    while (*s && (*s == ' ' || *s == '\t')) s++;
    size_t n = strlen(s);
    while (n > 0u && (s[n - 1u] == ' ' || s[n - 1u] == '\t' ||
                      s[n - 1u] == '\r' || s[n - 1u] == '\n')) {
        s[--n] = '\0';
    }
    return s;
}

int zvp_share_config_parse_ini(zvp_share_config_t *cfg, const char *ini_text, size_t len)
{
    if (!cfg || !ini_text) return -1;
    zvp_share_config_t tmp = *cfg;
    bool has_wm_key = false;

    char line[256];
    size_t pos = 0u;
    while (pos < len) {
        size_t l = 0u;
        while (pos < len && ini_text[pos] != '\n') {
            if (l + 1u < sizeof(line)) {
                line[l++] = ini_text[pos];
            }
            pos++;
        }
        if (pos < len && ini_text[pos] == '\n') pos++;
        line[l] = '\0';

        char *p = trim_span(line);
        if (!p[0] || p[0] == '#' || p[0] == ';' || p[0] == '[') continue;

        char *eq = strchr(p, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = trim_span(p);
        char *val = trim_span(eq + 1);

        if (strcmp(key, "wifi_mode") == 0) {
            tmp.wifi_mode = (strcmp(val, "sta") == 0 || strcmp(val, "1") == 0)
                            ? ZVP_SHARE_WIFI_STA : ZVP_SHARE_WIFI_AP;
        } else if (strcmp(key, "ap_channel") == 0) {
            int ch = atoi(val);
            if (ch >= 1 && ch <= 255 && zvp_share_is_valid_channel((uint8_t)ch)) {
                tmp.ap_channel = (uint8_t)ch;
            }
        } else if (strcmp(key, "http_port") == 0) {
            int port = atoi(val);
            if (port >= 1024 && port <= 65535) {
                tmp.http_port = (uint16_t)port;
            }
        } else if (strcmp(key, "http_pin") == 0 || strcmp(key, "pin") == 0) {
            if (val[0] == '\0') {
                tmp.http_pin[0] = '\0';
            } else if (pin_is_six_digits(val)) {
                copy_sanitized_line(tmp.http_pin, sizeof(tmp.http_pin), val);
            }
        } else if (strcmp(key, "ap_ssid") == 0) {
            if (val[0]) copy_sanitized_line(tmp.ap_ssid, sizeof(tmp.ap_ssid), val);
        } else if (strcmp(key, "ap_pass") == 0) {
            if (strlen(val) >= 8u) copy_sanitized_line(tmp.ap_pass, sizeof(tmp.ap_pass), val);
        } else if (strcmp(key, "sta_ssid") == 0) {
            copy_sanitized_line(tmp.sta_ssid, sizeof(tmp.sta_ssid), val);
        } else if (strcmp(key, "sta_pass") == 0) {
            copy_sanitized_line(tmp.sta_pass, sizeof(tmp.sta_pass), val);
        } else if (strcmp(key, "ftp_enabled") == 0) {
            tmp.ftp_enabled = (atoi(val) != 0) ? 1u : 0u;
        } else if (strcmp(key, "ftp_auto_push") == 0) {
            tmp.ftp_auto_push = (atoi(val) != 0) ? 1u : 0u;
        } else if (strcmp(key, "ftp_include_raw") == 0) {
            tmp.ftp_include_raw = (atoi(val) != 0) ? 1u : 0u;
        } else if (strcmp(key, "ftp_dest") == 0) {
            int d = atoi(val);
            if (d >= 0 && d < (int)ZVP_FTP_DEST_COUNT) tmp.ftp_dest = (uint8_t)d;
        } else if (strcmp(key, "ftp_wm_style") == 0) {
            int ws = atoi(val);
            if (ws >= 0 && ws < (int)ZVP_FTP_WM_COUNT) {
                tmp.ftp_wm_style = (uint8_t)ws;
                has_wm_key = true;
            }
        } else if (strcmp(key, "ftp_live_video") == 0) {
            int lm = atoi(val);
            if (lm < 0) lm = 0;
            if (lm >= (int)ZVP_FTP_LIVE_COUNT) lm = (int)ZVP_FTP_LIVE_ONLY;
            tmp.ftp_live_video = (uint8_t)lm;
        } else if (strcmp(key, "auto_start") == 0) {
            tmp.auto_start = (atoi(val) != 0) ? 1u : 0u;
        } else if (strcmp(key, "pb_send_key") == 0) {
            int pk = atoi(val);
            if (pk < 0) pk = 0;
            if (pk > 2) pk = 1;
            tmp.pb_send_key = (uint8_t)pk;
        } else if (strcmp(key, "ftp_url") == 0) {
            copy_sanitized_line(tmp.ftp_url, sizeof(tmp.ftp_url), val);
        } else if (strcmp(key, "ftp_user") == 0) {
            copy_sanitized_line(tmp.ftp_user, sizeof(tmp.ftp_user), val);
        } else if (strcmp(key, "ftp_pass") == 0) {
            copy_sanitized_line(tmp.ftp_pass, sizeof(tmp.ftp_pass), val);
        } else if (strcmp(key, "ftp_remote_dir") == 0) {
            copy_sanitized_line(tmp.ftp_remote_dir, sizeof(tmp.ftp_remote_dir), val);
        }
    }

    /* Migrate legacy 0ffcc05 share.ini where watermark ON was stored solely as :5225 */
    if (!has_wm_key && strncmp(tmp.ftp_url, "ftp://", 6) == 0) {
        const char *h = tmp.ftp_url + 6;
        const char *sl = strchr(h, '/');
        const char *co = strchr(h, ':');
        if (co && (!sl || co < sl) && atoi(co + 1) == 5225) {
            tmp.ftp_wm_style = ZVP_FTP_WM_CORNER;
        }
    }

    *cfg = tmp;
    return 0;
}

int zvp_share_config_format_ini(const zvp_share_config_t *cfg, char *out_buf, size_t cap, size_t *out_len)
{
    if (!cfg || !out_buf || cap == 0u) return -1;
    int n = snprintf(
        out_buf, cap,
        "# ZVE10 Plugin Share Config\n"
        "wifi_mode=%s\n"
        "ap_channel=%u\n"
        "ap_ssid=%s\n"
        "ap_pass=%s\n"
        "sta_ssid=%s\n"
        "sta_pass=%s\n"
        "http_port=%u\n"
        "http_pin=%s\n"
        "ftp_enabled=%u\n"
        "ftp_auto_push=%u\n"
        "ftp_include_raw=%u\n"
        "ftp_dest=%u\n"
        "ftp_wm_style=%u\n"
        "ftp_live_video=%u\n"
        "pb_send_key=%u\n"
        "auto_start=%u\n"
        "ftp_url=%s\n"
        "ftp_user=%s\n"
        "ftp_pass=%s\n"
        "ftp_remote_dir=%s\n",
        (cfg->wifi_mode == ZVP_SHARE_WIFI_STA) ? "sta" : "ap",
        (unsigned)cfg->ap_channel,
        cfg->ap_ssid,
        cfg->ap_pass,
        cfg->sta_ssid,
        cfg->sta_pass,
        (unsigned)cfg->http_port,
        cfg->http_pin,
        (unsigned)cfg->ftp_enabled,
        (unsigned)cfg->ftp_auto_push,
        (unsigned)cfg->ftp_include_raw,
        (unsigned)cfg->ftp_dest,
        (unsigned)cfg->ftp_wm_style,
        (unsigned)cfg->ftp_live_video,
        (unsigned)cfg->pb_send_key,
        (unsigned)cfg->auto_start,
        cfg->ftp_url,
        cfg->ftp_user,
        cfg->ftp_pass,
        cfg->ftp_remote_dir);
    if (n < 0 || (size_t)n >= cap) return -1;
    if (out_len) *out_len = (size_t)n;
    return 0;
}

void zvp_share_init(zvp_share_ctx_t *ctx, const zvp_share_platform_ops_t *ops)
{
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    zvp_share_config_set_defaults(&ctx->cfg);
    if (ops) {
        ctx->ops = *ops;
    }
    ctx->state = ZVP_SHARE_OFF;
    set_status(ctx, ZVP_TR("待机 (无线共享已关闭)", "Standby (Share Wi-Fi OFF)", "Chờ (Chia sẻ đang tắt)", "待機 (共有オフ)", "พร้อม (แชร์ปิดอยู่)", "Siaga (Wi-Fi Berbagi OFF)", "待機 (無線共享已關閉)"));
    snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text), "%s", ZVP_TR("FTP 待命", "FTP Standby", "FTP chờ", "FTP待機", "FTP รอใช้งาน", "FTP Siaga", "FTP 待命"));
}

int zvp_share_load_config(zvp_share_ctx_t *ctx)
{
    if (!ctx || !ctx->ops.load_ini) return -1;
    char buf[1536];
    size_t len = 0u;
    if (ctx->ops.load_ini(buf, sizeof(buf) - 1u, &len) != 0 || len == 0u) {
        return -1;
    }
    buf[len] = '\0';
    return zvp_share_config_parse_ini(&ctx->cfg, buf, len);
}

int zvp_share_save_config(zvp_share_ctx_t *ctx)
{
    if (!ctx || !ctx->ops.save_ini) return -1;
    char buf[1536];
    size_t len = 0u;
    if (zvp_share_config_format_ini(&ctx->cfg, buf, sizeof(buf), &len) != 0) {
        return -1;
    }
    if (ctx->ops.save_ini(buf, len) != 0) {
        return -1;
    }
    ctx->config_dirty = false;
    return 0;
}

static void update_media_stats(zvp_share_ctx_t *ctx)
{
    uint32_t jpg = 0u, arw = 0u, mp4 = 0u;
    uint32_t dbl = 0u, live = 0u, bty = 0u;
    if (ctx->media_items) {
        for (uint32_t i = 0u; i < ctx->media_count; ++i) {
            switch (ctx->media_items[i].kind) {
                case ZVP_MEDIA_JPG:    jpg++; break;
                case ZVP_MEDIA_ARW:    arw++; break;
                case ZVP_MEDIA_MP4:    mp4++; break;
                case ZVP_MEDIA_DOUBLE: dbl++; break;
                case ZVP_MEDIA_LIVE:   live++; break;
                case ZVP_MEDIA_BEAUTY: bty++; break;
                default: break;
            }
        }
    }
    ctx->media_jpg_count = jpg;
    ctx->media_arw_count = arw;
    ctx->media_mp4_count = mp4;
    ctx->media_double_count = dbl;
    ctx->media_live_count = live;
    ctx->media_beauty_count = bty;
}

int zvp_share_refresh_media(zvp_share_ctx_t *ctx)
{
    if (!ctx || !ctx->ops.scan_dcim) return -1;
    zvp_share_media_vec_t vec;
    vec.items = ctx->media_items;
    vec.count = 0u;
    vec.capacity = ctx->media_capacity;

    int rc = ctx->ops.scan_dcim(&vec, ZVP_SHARE_MAX_MEDIA);
    ctx->media_items = vec.items;
    ctx->media_capacity = vec.capacity;
    if (rc != 0) {
        return rc;
    }
    if (vec.count > ZVP_SHARE_MAX_MEDIA) {
        vec.count = ZVP_SHARE_MAX_MEDIA;
    }
    ctx->media_count = vec.count;
    zvp_share_sort_media_desc(ctx->media_items, ctx->media_count);
    update_media_stats(ctx);
    ctx->last_scan_ms = share_now_ms(ctx);

    char lbuf[160];
    snprintf(lbuf, sizeof(lbuf),
             "[share] scan media count=%u (JPG=%u ARW=%u MP4=%u DBL=%u LIVE=%u BTY=%u)",
             (unsigned)ctx->media_count, (unsigned)ctx->media_jpg_count,
             (unsigned)ctx->media_arw_count, (unsigned)ctx->media_mp4_count,
             (unsigned)ctx->media_double_count, (unsigned)ctx->media_live_count,
             (unsigned)ctx->media_beauty_count);
    share_log(ctx, lbuf);
    return 0;
}

void zvp_share_complete_async(zvp_share_ctx_t *ctx, bool enable, int rc,
                              const char *ip, const char *ssid, const char *err)
{
    if (!ctx) return;
    ctx->last_op_ms = share_now_ms(ctx);

    if (!enable) {
        if (ctx->ops.ftp_stop) {
            ctx->ops.ftp_stop();
        }
        if (ctx->ops.http_stop) {
            ctx->ops.http_stop();
        }
        ctx->http_running = false;
        ctx->https_on = false;
        ctx->http_token[0] = '\0';
        ctx->ftp_uploading = false;
        ctx->ftp_queued = 0u;
        ctx->ftp_cur_file[0] = '\0';
        ctx->active_ip[0] = '\0';
        ctx->active_ssid[0] = '\0';
        ctx->last_error[0] = '\0';
        zvp_share_free_media(ctx);
        ctx->ftp_sent_fail = 0u;
        if (rc == 0) {
            set_status(ctx, ZVP_TR("已关闭 (Wi-Fi 已下电)", "OFF (Wi-Fi powered down)", "Đã tắt (Wi-Fi ngắt nguồn)", "オフ (Wi-Fi電源断)", "ปิดแล้ว (ปิดไฟ Wi-Fi)", "OFF (Wi-Fi mati)", "已關閉 (Wi-Fi 已下電)"));
            snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text), "%s",
                     ZVP_TR("FTP 待命", "FTP Standby", "FTP chờ", "FTP待機", "FTP รอใช้งาน", "FTP Siaga", "FTP 待命"));
        } else {
            snprintf(ctx->last_error, sizeof(ctx->last_error), "%s",
                     (err && err[0]) ? err : "wifi_down failed");
            set_status(ctx, ctx->last_error);
        }
#if defined(__GNUC__)
        __sync_synchronize();
#endif
        /* 关闭操作完成后始终复位为 ZVP_SHARE_OFF，避免主页/取景器残留红色 WF! 报错角标 */
        ctx->state = ZVP_SHARE_OFF;
        ctx->busy = false;
        return;
    }

    if (rc != 0) {
        if (ctx->ops.ftp_stop) {
            ctx->ops.ftp_stop();
        }
        if (ctx->ops.http_stop) {
            ctx->ops.http_stop();
        }
        ctx->http_running = false;
        ctx->https_on = false;
        ctx->http_token[0] = '\0';
        ctx->desired_enabled = false;
        ctx->active_ip[0] = '\0';
        ctx->active_ssid[0] = '\0';
        snprintf(ctx->last_error, sizeof(ctx->last_error), "%s",
                 (err && err[0]) ? err : ZVP_TR("Wi-Fi 启动失败", "Wi-Fi start failed", "Lỗi bật Wi-Fi", "Wi-Fi起動失敗", "เปิด Wi-Fi ไม่สำเร็จ", "Gagal nyalakan Wi-Fi", "Wi-Fi 啟動失敗"));
        set_status(ctx, ctx->last_error);
#if defined(__GNUC__)
        __sync_synchronize();
#endif
        ctx->state = ZVP_SHARE_ERR;
        ctx->busy = false;
        return;
    }

    ctx->last_error[0] = '\0';
    snprintf(ctx->active_ip, sizeof(ctx->active_ip), "%s", (ip && ip[0]) ? ip : "192.168.43.1");
    snprintf(ctx->active_ssid, sizeof(ctx->active_ssid), "%s", (ssid && ssid[0]) ? ssid : ctx->cfg.ap_ssid);

    zvp_share_rotate_token(ctx);
    if (ctx->ops.http_start) {
        uint16_t port = ctx->cfg.http_port ? ctx->cfg.http_port : ZVP_SHARE_DEFAULT_HTTP_PORT;
        ctx->http_running = (ctx->ops.http_start(ctx, port) == 0);
    }
    if (ctx->ops.ftp_start) {
        (void)ctx->ops.ftp_start(ctx);
    }

    if (ctx->cfg.wifi_mode == ZVP_SHARE_WIFI_AP) {
        snprintf(ctx->status_text, sizeof(ctx->status_text),
                 ZVP_TR("AP就绪 Ch.%u | %s:%u", "AP Ready Ch.%u | %s:%u", "AP Ch.%u | %s:%u", "AP Ch.%u | %s:%u", "AP Ch.%u | %s:%u", "AP Siap Ch.%u | %s:%u", "AP就緒 Ch.%u | %s:%u"),
                 (unsigned)ctx->cfg.ap_channel, ctx->active_ip,
                 (unsigned)(ctx->cfg.http_port ? ctx->cfg.http_port : ZVP_SHARE_DEFAULT_HTTP_PORT));
    } else {
        snprintf(ctx->status_text, sizeof(ctx->status_text),
                 ZVP_TR("STA已连 %s | %s:%u", "STA %s | %s:%u", "STA %s | %s:%u", "STA %s | %s:%u", "STA %s | %s:%u", "STA %s | %s:%u", "STA已連 %s | %s:%u"),
                 ctx->active_ssid, ctx->active_ip,
                 (unsigned)(ctx->cfg.http_port ? ctx->cfg.http_port : ZVP_SHARE_DEFAULT_HTTP_PORT));
    }
#if defined(__GNUC__)
    __sync_synchronize();
#endif
    ctx->state = ZVP_SHARE_READY;
    ctx->busy = false;
}

int zvp_share_set_enabled(zvp_share_ctx_t *ctx, bool enable)
{
    if (!ctx) return -1;
    if (ctx->busy) {
        return -1;
    }
    if (enable && ctx->cfg.wifi_mode == ZVP_SHARE_WIFI_STA && !ctx->cfg.sta_ssid[0]) {
        ctx->state = ZVP_SHARE_ERR;
        snprintf(ctx->last_error, sizeof(ctx->last_error), "%s",
                 ZVP_TR("STA 未配置路由器 SSID", "STA SSID not configured", "Chưa đặt SSID STA", "STAのSSID未設定", "ยังไม่ได้ตั้ง SSID STA", "SSID STA belum diatur", "STA 未配置路由器 SSID"));
        set_status(ctx, ctx->last_error);
        return -1;
    }

    ctx->desired_enabled = enable;
    ctx->busy = true;
    ctx->state = enable ? ZVP_SHARE_STARTING : ZVP_SHARE_STOPPING;
    set_status(ctx, enable
               ? ZVP_TR("正在后台启动 Wi-Fi...", "Starting Wi-Fi...", "Đang bật Wi-Fi...", "Wi-Fi起動中...", "กำลังเปิด Wi-Fi...", "Menyalakan Wi-Fi...", "正在後臺啟動 Wi-Fi...")
               : ZVP_TR("正在停止并下电 Wi-Fi...", "Stopping Wi-Fi...", "Đang tắt Wi-Fi...", "Wi-Fi停止中...", "กำลังปิด Wi-Fi...", "Mematikan Wi-Fi...", "正在停止並下電 Wi-Fi..."));

    if (ctx->ops.async_request) {
        int arc = ctx->ops.async_request(ctx, enable);
        if (arc != 0) {
            zvp_share_complete_async(ctx, enable, arc, NULL, NULL,
                                     ZVP_TR("异步线程派发失败", "Async dispatch failed", "Lỗi luồng nền", "非同期開始失敗", "เริ่มเธรดไม่สำเร็จ", "Gagal mulai thread latar", "非同步執行緒派發失敗"));
            return arc;
        }
        return 0;
    }

    /* 无异步层时同步执行（供宿主机单元测试） */
    if (enable) {
        char ip[32] = { 0 };
        char ssid[36] = { 0 };
        char err[ZVP_SHARE_STATUS_LEN] = { 0 };
        int rc = ctx->ops.wifi_up ? ctx->ops.wifi_up(&ctx->cfg, ip, sizeof(ip), ssid, sizeof(ssid), err, sizeof(err)) : -1;
        zvp_share_complete_async(ctx, true, rc, ip, ssid, err);
        if (rc == 0) {
            (void)zvp_share_refresh_media(ctx);
        }
        return rc;
    } else {
        int rc = ctx->ops.wifi_down ? ctx->ops.wifi_down() : 0;
        zvp_share_complete_async(ctx, false, rc, NULL, NULL, NULL);
        return rc;
    }
}

int zvp_share_toggle_wifi_mode(zvp_share_ctx_t *ctx)
{
    if (!ctx || ctx->busy) return -1;
    ctx->cfg.wifi_mode = (ctx->cfg.wifi_mode == ZVP_SHARE_WIFI_AP)
                         ? ZVP_SHARE_WIFI_STA : ZVP_SHARE_WIFI_AP;
    ctx->config_dirty = true;
    (void)zvp_share_save_config(ctx);
    return 0;
}

int zvp_share_select_channel(zvp_share_ctx_t *ctx, uint8_t ch)
{
    if (!ctx || !zvp_share_is_valid_channel(ch)) return -1;
    ctx->cfg.ap_channel = ch;
    ctx->config_dirty = true;
    (void)zvp_share_save_config(ctx);
    return 0;
}

int zvp_share_full_reset(zvp_share_ctx_t *ctx)
{
    if (!ctx) return 0;
    int rc = 0;
    ctx->desired_enabled = false;
    ctx->busy = false;
    if (ctx->ops.ftp_stop) {
        ctx->ops.ftp_stop();
    }
    if (ctx->ops.http_stop) {
        ctx->ops.http_stop();
    }
    ctx->http_running = false;
    ctx->https_on = false;
    ctx->http_token[0] = '\0';
    ctx->ftp_uploading = false;
    ctx->ftp_queued = 0u;
    ctx->ftp_sent_ok = 0u;
    ctx->ftp_sent_fail = 0u;
    ctx->ftp_last_kbps = 0u;
    ctx->ftp_cur_sent_bytes = 0u;
    ctx->ftp_cur_total_bytes = 0u;
    ctx->ftp_cur_file[0] = '\0';
    snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text), "%s", ZVP_TR("FTP 待命", "FTP Standby", "FTP chờ", "FTP待機", "FTP รอใช้งาน", "FTP Siaga", "FTP 待命"));
    if (ctx->ops.wifi_down) {
        if (ctx->ops.wifi_down() != 0) {
            rc = -1;
        }
    }
    if (ctx->ops.delete_ini) {
        ctx->ops.delete_ini();
    }
    zvp_share_config_set_defaults(&ctx->cfg);
    ctx->state = ZVP_SHARE_OFF;
    ctx->active_ip[0] = '\0';
    ctx->active_ssid[0] = '\0';
    ctx->last_error[0] = '\0';
    zvp_share_free_media(ctx);
    set_status(ctx, ZVP_TR("待机 (无线共享已关闭)", "Standby (Share Wi-Fi OFF)", "Chờ (Chia sẻ đang tắt)", "待機 (共有オフ)", "พร้อม (แชร์ปิดอยู่)", "Siaga (Wi-Fi Berbagi OFF)", "待機 (無線共享已關閉)"));
    return rc;
}

void zvp_share_mark_quiesced(zvp_share_ctx_t *ctx)
{
    if (!ctx) return;
    ctx->desired_enabled = false;
    ctx->busy = false;
    ctx->state = ZVP_SHARE_OFF;
    ctx->http_running = false;
    ctx->https_on = false;
    ctx->http_token[0] = '\0';
    ctx->http_active_reqs = 0u;
    ctx->http_last_kbps = 0u;
    ctx->ftp_uploading = false;
    ctx->ftp_queued = 0u;
    ctx->ftp_last_kbps = 0u;
    ctx->ftp_cur_file[0] = '\0';
    ctx->active_ip[0] = '\0';
    ctx->active_ssid[0] = '\0';
    ctx->last_error[0] = '\0';
    zvp_share_free_media(ctx);
    set_status(ctx, ZVP_TR("待机 (无线共享已关闭)", "Standby (Share Wi-Fi OFF)", "Chờ (Chia sẻ đang tắt)", "待機 (共有オフ)", "พร้อม (แชร์ปิดอยู่)", "Siaga (Wi-Fi Berbagi OFF)", "待機 (無線共享已關閉)"));
}

static size_t append_qr_escaped(char *dst, size_t cap, size_t off, const char *src)
{
    if (!dst || !src || off >= cap) return off;
    for (size_t i = 0u; src[i] != '\0'; ++i) {
        char c = src[i];
        if (c == '\\' || c == ';' || c == ',' || c == ':' || c == '"') {
            if (off + 2u >= cap) break;
            dst[off++] = '\\';
            dst[off++] = c;
        } else {
            if (off + 1u >= cap) break;
            dst[off++] = c;
        }
    }
    if (off < cap) dst[off] = '\0';
    return off;
}

void zvp_share_format_wifi_qr(const zvp_share_ctx_t *ctx, char *out_buf, size_t cap)
{
    if (!out_buf || cap == 0u) return;
    const char *ssid = (ctx && ctx->active_ssid[0])
                       ? ctx->active_ssid
                       : (ctx && ctx->cfg.ap_ssid[0] ? ctx->cfg.ap_ssid : "ZVE10-Share");
    const char *pass = (ctx && ctx->cfg.wifi_mode == ZVP_SHARE_WIFI_STA)
                       ? ctx->cfg.sta_pass
                       : (ctx && strlen(ctx->cfg.ap_pass) >= 8u ? ctx->cfg.ap_pass : "12345678");
    int n = snprintf(out_buf, cap, "WIFI:T:%s;S:", (pass && pass[0]) ? "WPA" : "nopass");
    if (n < 0 || (size_t)n >= cap) {
        out_buf[0] = '\0';
        return;
    }
    size_t off = append_qr_escaped(out_buf, cap, (size_t)n, ssid);
    if (pass && pass[0] && off + 4u < cap) {
        off += (size_t)snprintf(out_buf + off, cap - off, ";P:");
        off = append_qr_escaped(out_buf, cap, off, pass);
    }
    if (off + 2u < cap) {
        out_buf[off++] = ';';
        out_buf[off++] = ';';
        out_buf[off] = '\0';
    }
}

void zvp_share_rotate_token(zvp_share_ctx_t *ctx)
{
    if (!ctx) return;
    /* A fixed 6-digit PIN from share.ini stays in effect across every share session. */
    if (pin_is_six_digits(ctx->cfg.http_pin)) {
        memcpy(ctx->http_token, ctx->cfg.http_pin, ZVP_SHARE_TOKEN_LEN + 1u);
        return;
    }
    static uint32_t s_seq = 0x5A563130u;
    uint32_t rnd = 0u;
    bool got_urand = false;
#if !defined(_WIN32)
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, &rnd, sizeof(rnd));
        close(fd);
        if (n == (ssize_t)sizeof(rnd)) {
            got_urand = true;
        }
    }
#endif
    uint64_t now = share_now_ms(ctx);
    uint32_t seq = ++s_seq;
    if (!got_urand) {
        uintptr_t p = (uintptr_t)ctx;
        rnd = (uint32_t)(now ^ (now >> 17) ^ (uint64_t)p ^ ((uint64_t)seq * 2654435761u));
        rnd ^= rnd >> 16;
        rnd *= 0x7FEB352Du;
        rnd ^= rnd >> 15;
        rnd *= 0x846CA68Bu;
        rnd ^= rnd >> 16;
    } else {
        rnd ^= (uint32_t)(now ^ ((uint64_t)seq * 0x9E3779B9u));
    }
    snprintf(ctx->http_token, sizeof(ctx->http_token), "%06u", (unsigned)(rnd % 1000000u));
}

bool zvp_share_token_matches(const zvp_share_ctx_t *ctx, const char *candidate)
{
    if (!ctx || !candidate) return false;
    size_t elen = strlen(ctx->http_token);
    if (elen != ZVP_SHARE_TOKEN_LEN) return false;
    size_t clen = strlen(candidate);
    if (clen != elen) return false;
    volatile uint8_t diff = 0u;
    for (size_t i = 0u; i < elen; ++i) {
        diff |= (uint8_t)(ctx->http_token[i] ^ candidate[i]);
    }
    return diff == 0u;
}

bool zvp_share_extract_cookie_param(const char *cookie_hdr, const char *key,
                                    char *out, size_t cap)
{
    if (!cookie_hdr || !key || !key[0] || !out || cap == 0u) return false;
    size_t klen = strlen(key);
    const char *p = cookie_hdr;
    while (*p && *p != '\r' && *p != '\n') {
        while (*p == ' ' || *p == '\t' || *p == ';') p++;
        if (!*p || *p == '\r' || *p == '\n') break;
        const char *seg_end = p;
        while (*seg_end && *seg_end != ';' && *seg_end != '\r' && *seg_end != '\n') {
            seg_end++;
        }
        if ((size_t)(seg_end - p) > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *v = p + klen + 1u;
            const char *ve = seg_end;
            while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t')) ve--;
            size_t vlen = (size_t)(ve - v);
            if (vlen >= cap) vlen = cap - 1u;
            memcpy(out, v, vlen);
            out[vlen] = '\0';
            return true;
        }
        p = seg_end;
    }
    out[0] = '\0';
    return false;
}

bool zvp_share_check_http_auth(const zvp_share_ctx_t *ctx,
                               const char *query_token,
                               const char *hdr_token,
                               const char *cookie_hdr)
{
    if (!ctx || ctx->http_token[0] == '\0') return false;
    if (query_token && query_token[0] && zvp_share_token_matches(ctx, query_token)) {
        return true;
    }
    if (hdr_token && hdr_token[0] && zvp_share_token_matches(ctx, hdr_token)) {
        return true;
    }
    if (cookie_hdr && cookie_hdr[0]) {
        char ctok[24] = { 0 };
        if (zvp_share_extract_cookie_param(cookie_hdr, "zvp_tok", ctok, sizeof(ctok)) &&
            zvp_share_token_matches(ctx, ctok)) {
            return true;
        }
    }
    return false;
}

static size_t hdr_line_len(const char *s)
{
    size_t n = 0u;
    while (s[n] && s[n] != '\r' && s[n] != '\n') n++;
    while (n > 0u && (s[n - 1u] == ' ' || s[n - 1u] == '\t')) n--;
    return n;
}

bool zvp_share_origin_matches_host(const char *origin_hdr, const char *host_hdr)
{
    if (!origin_hdr) return true;
    while (*origin_hdr == ' ' || *origin_hdr == '\t') origin_hdr++;
    size_t olen = hdr_line_len(origin_hdr);
    if (olen == 0u) return true;
    if (!host_hdr) return false;
    while (*host_hdr == ' ' || *host_hdr == '\t') host_hdr++;
    size_t hlen = hdr_line_len(host_hdr);
    if (hlen == 0u) return false;

    const char *p = origin_hdr;
    const char *oend = origin_hdr + olen;
    bool is_http = false;
    bool is_https = false;
    if (olen > 7u &&
        tolower((unsigned char)p[0]) == 'h' && tolower((unsigned char)p[1]) == 't' &&
        tolower((unsigned char)p[2]) == 't' && tolower((unsigned char)p[3]) == 'p' &&
        p[4] == ':' && p[5] == '/' && p[6] == '/') {
        p += 7u;
        is_http = true;
    } else if (olen > 8u &&
               tolower((unsigned char)p[0]) == 'h' && tolower((unsigned char)p[1]) == 't' &&
               tolower((unsigned char)p[2]) == 't' && tolower((unsigned char)p[3]) == 'p' &&
               tolower((unsigned char)p[4]) == 's' && p[5] == ':' && p[6] == '/' && p[7] == '/') {
        p += 8u;
        is_https = true;
    } else {
        return false;
    }

    const char *aend = p;
    while (aend < oend && *aend != '/' && *aend != '?' && *aend != '#') {
        if (*aend == '@' || (unsigned char)*aend <= 0x20u) return false;
        aend++;
    }
    size_t alen = (size_t)(aend - p);
    if (alen == 0u) return false;

    if (is_http && alen > 3u && memcmp(p + alen - 3u, ":80", 3u) == 0) {
        alen -= 3u;
    } else if (is_https && alen > 4u && memcmp(p + alen - 4u, ":443", 4u) == 0) {
        alen -= 4u;
    }
    size_t norm_hlen = hlen;
    if (is_http && norm_hlen > 3u && memcmp(host_hdr + norm_hlen - 3u, ":80", 3u) == 0) {
        norm_hlen -= 3u;
    } else if (is_https && norm_hlen > 4u && memcmp(host_hdr + norm_hlen - 4u, ":443", 4u) == 0) {
        norm_hlen -= 4u;
    }
    if (alen != norm_hlen) return false;
    for (size_t i = 0u; i < alen; ++i) {
        if (tolower((unsigned char)p[i]) != tolower((unsigned char)host_hdr[i])) {
            return false;
        }
    }
    return true;
}

void zvp_share_format_url_qr(const zvp_share_ctx_t *ctx, char *out_buf, size_t cap)
{
    if (!out_buf || cap == 0u) return;
    const char *ip = (ctx && ctx->active_ip[0]) ? ctx->active_ip : "192.168.43.1";
    uint16_t port = (ctx && ctx->cfg.http_port) ? ctx->cfg.http_port : ZVP_SHARE_DEFAULT_HTTP_PORT;
    const char *sch = (ctx && ctx->https_on) ? "https" : "http";
    if (ctx && ctx->http_token[0]) {
        snprintf(out_buf, cap, "%s://%s:%u/?t=%s", sch, ip, (unsigned)port, ctx->http_token);
    } else {
        snprintf(out_buf, cap, "%s://%s:%u/", sch, ip, (unsigned)port);
    }
}

static uint16_t rd_u16(const uint8_t *p, bool le)
{
    return le ? (uint16_t)(p[0] | ((uint16_t)p[1] << 8))
              : (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t rd_u32(const uint8_t *p, bool le)
{
    return le ? ((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24))
              : (((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3]);
}

static bool scan_tiff_ifd_thumb(const uint8_t *tiff, size_t tiff_avail, uint32_t tiff_base_in_file,
                                bool want_ifd1, uint32_t *out_off, uint32_t *out_len)
{
    if (!tiff || tiff_avail < 8u) return false;
    bool le = false;
    if (tiff[0] == 'I' && tiff[1] == 'I') le = true;
    else if (tiff[0] == 'M' && tiff[1] == 'M') le = false;
    else return false;
    if (rd_u16(tiff + 2u, le) != 42u) return false;

    uint32_t ifd_off = rd_u32(tiff + 4u, le);
    for (int pass = 0; pass < 2; ++pass) {
        if (ifd_off == 0u || (size_t)ifd_off + 2u > tiff_avail) return false;
        uint16_t cnt = rd_u16(tiff + ifd_off, le);
        size_t table_end = (size_t)ifd_off + 2u + (size_t)cnt * 12u + 4u;
        if (cnt > 256u || table_end > tiff_avail) return false;

        if ((want_ifd1 && pass == 1) || (!want_ifd1 && pass == 0)) {
            uint32_t jpg_off = 0u, jpg_len = 0u;
            for (uint16_t i = 0u; i < cnt; ++i) {
                const uint8_t *ent = tiff + ifd_off + 2u + (size_t)i * 12u;
                uint16_t tag = rd_u16(ent, le);
                uint16_t typ = rd_u16(ent + 2u, le);
                uint32_t num = rd_u32(ent + 4u, le);
                if (num == 1u && (typ == 3u || typ == 4u)) {
                    uint32_t val = (typ == 3u) ? rd_u16(ent + 8u, le) : rd_u32(ent + 8u, le);
                    if (tag == 0x0201u) jpg_off = val;
                    else if (tag == 0x0202u) jpg_len = val;
                }
            }
            if (jpg_off > 0u && jpg_len > 256u && jpg_len < (8u * 1024u * 1024u)) {
                *out_off = tiff_base_in_file + jpg_off;
                *out_len = jpg_len;
                return true;
            }
            if (!want_ifd1) {
                /* ARW SubIFD (0x014a) 兜底 */
                for (uint16_t i = 0u; i < cnt; ++i) {
                    const uint8_t *ent = tiff + ifd_off + 2u + (size_t)i * 12u;
                    uint16_t tag = rd_u16(ent, le);
                    if (tag == 0x014au && rd_u32(ent + 4u, le) >= 1u) {
                        uint32_t sub = rd_u32(ent + 8u, le);
                        if (sub > 0u && (size_t)sub + 2u <= tiff_avail) {
                            uint16_t sc = rd_u16(tiff + sub, le);
                            if (sc <= 256u && (size_t)sub + 2u + (size_t)sc * 12u <= tiff_avail) {
                                uint32_t so = 0u, sl = 0u;
                                for (uint16_t j = 0u; j < sc; ++j) {
                                    const uint8_t *se = tiff + sub + 2u + (size_t)j * 12u;
                                    uint16_t st = rd_u16(se, le);
                                    uint32_t sv = rd_u32(se + 8u, le);
                                    if (st == 0x0201u) so = sv;
                                    else if (st == 0x0202u) sl = sv;
                                }
                                if (so > 0u && sl > 256u && sl < (8u * 1024u * 1024u)) {
                                    *out_off = tiff_base_in_file + so;
                                    *out_len = sl;
                                    return true;
                                }
                            }
                        }
                    }
                }
            }
        }
        ifd_off = rd_u32(tiff + ifd_off + 2u + (size_t)cnt * 12u, le);
    }
    return false;
}

bool zvp_share_extract_thumb_range(const uint8_t *hdr, size_t hdr_len,
                                   zvp_share_media_kind_t kind,
                                   uint32_t *out_offset, uint32_t *out_len)
{
    if (!hdr || hdr_len < 16u || !out_offset || !out_len) return false;
    *out_offset = 0u;
    *out_len = 0u;

    if (kind == ZVP_MEDIA_ARW) {
        /* ARW 优先查 IFD1 160x120 小缩略图，若不存在再回退 IFD0/SubIFD 嵌入预览图 */
        if (scan_tiff_ifd_thumb(hdr, hdr_len, 0u, true, out_offset, out_len)) {
            return true;
        }
        return scan_tiff_ifd_thumb(hdr, hdr_len, 0u, false, out_offset, out_len);
    }
    if (!zvp_share_media_kind_is_jpeg(kind) || hdr[0] != 0xFFu || hdr[1] != 0xD8u) {
        return false;
    }

    /* 解析 JPEG APP1 ("Exif\0\0") */
    size_t pos = 2u;
    while (pos + 4u <= hdr_len) {
        if (hdr[pos] != 0xFFu) break;
        uint8_t marker = hdr[pos + 1u];
        if (marker == 0xDAu || marker == 0xD9u) break; /* SOS / EOI */
        if (marker == 0x00u || (marker >= 0xD0u && marker <= 0xD8u)) {
            pos += 2u;
            continue;
        }
        uint16_t seg_len = (uint16_t)(((uint16_t)hdr[pos + 2u] << 8) | hdr[pos + 3u]);
        if (seg_len < 2u || pos + 2u + seg_len > hdr_len) break;

        if (marker == 0xE1u && seg_len >= 16u &&
            memcmp(hdr + pos + 4u, "Exif\0\0", 6u) == 0) {
            uint32_t tiff_base = (uint32_t)(pos + 10u);
            if (scan_tiff_ifd_thumb(hdr + tiff_base, hdr_len - tiff_base, tiff_base,
                                    true, out_offset, out_len)) {
                return true;
            }
        }
        pos += 2u + seg_len;
    }
    return false;
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

size_t zvp_share_url_decode(const char *src, size_t src_len, char *dst, size_t cap)
{
    if (!dst || cap == 0u) return 0u;
    if (!src) {
        dst[0] = '\0';
        return 0u;
    }
    size_t j = 0u;
    for (size_t i = 0u; i < src_len && src[i] != '\0' && j + 1u < cap; ++i) {
        if (src[i] == '%' && i + 2u < src_len) {
            int h1 = hex_val(src[i + 1u]);
            int h2 = hex_val(src[i + 2u]);
            if (h1 >= 0 && h2 >= 0) {
                dst[j++] = (char)((h1 << 4) | h2);
                i += 2u;
                continue;
            }
        } else if (src[i] == '+') {
            dst[j++] = ' ';
            continue;
        }
        dst[j++] = src[i];
    }
    dst[j] = '\0';
    return j;
}

bool zvp_share_parse_range(const char *range_hdr, uint64_t total_size,
                           uint64_t *out_start, uint64_t *out_end)
{
    if (!range_hdr || total_size == 0u || !out_start || !out_end) return false;
    const char *p = strstr(range_hdr, "bytes=");
    if (!p) return false;
    p += 6;
    while (*p == ' ') p++;

    if (*p == '-') {
        char *endp = NULL;
        unsigned long long suf = strtoull(p + 1, &endp, 10);
        if (endp == p + 1 || suf == 0ull) return false;
        *out_start = (suf >= total_size) ? 0u : (total_size - (uint64_t)suf);
        *out_end = total_size - 1u;
        return true;
    }

    char *dash = NULL;
    unsigned long long s = strtoull(p, &dash, 10);
    if (!dash || *dash != '-' || s >= total_size) return false;
    if (dash[1] >= '0' && dash[1] <= '9') {
        char *endp = NULL;
        unsigned long long e = strtoull(dash + 1, &endp, 10);
        if (endp == dash + 1 || e < s) return false;
        if (e >= total_size) e = total_size - 1u;
        *out_start = (uint64_t)s;
        *out_end = (uint64_t)e;
        return true;
    }
    *out_start = (uint64_t)s;
    *out_end = total_size - 1u;
    return true;
}

static size_t append_json_str(char *dst, size_t cap, size_t off, const char *s)
{
    if (!dst || off + 2u >= cap) return off;
    dst[off++] = '"';
    if (s) {
        for (size_t i = 0u; s[i] != '\0'; ++i) {
            unsigned char c = (unsigned char)s[i];
            if (c == '"' || c == '\\') {
                if (off + 3u >= cap) break;
                dst[off++] = '\\';
                dst[off++] = (char)c;
            } else if (c >= 0x20u) {
                if (off + 2u >= cap) break;
                dst[off++] = (char)c;
            }
        }
    }
    if (off + 1u < cap) dst[off++] = '"';
    dst[off] = '\0';
    return off;
}

static void format_media_date_str(const zvp_share_media_item_t *it, char out[12])
{
    if (it && it->year >= 1980u && it->year <= 9999u &&
        it->month >= 1u && it->month <= 12u &&
        it->day >= 1u && it->day <= 31u) {
        unsigned y = (unsigned)it->year % 10000u;
        unsigned m = (unsigned)it->month % 100u;
        unsigned d = (unsigned)it->day % 100u;
        snprintf(out, 12u, "%04u-%02u-%02u", y, m, d);
    } else {
        out[0] = '\0';
    }
}

static void format_media_time_str(const zvp_share_media_item_t *it, char out[12])
{
    if (it && it->year >= 1980u && it->year <= 9999u &&
        it->month >= 1u && it->month <= 12u &&
        it->day >= 1u && it->day <= 31u) {
        unsigned hh = (unsigned)it->hour % 100u;
        unsigned mm = (unsigned)it->min % 100u;
        unsigned ss = (unsigned)it->sec % 100u;
        snprintf(out, 12u, "%02u:%02u:%02u", hh, mm, ss);
    } else {
        out[0] = '\0';
    }
}

size_t zvp_share_build_media_json_ex(const zvp_share_ctx_t *ctx, const char *type_filter,
                                     const char *date_filter,
                                     uint32_t offset, uint32_t limit,
                                     char *out_buf, size_t cap)
{
    if (!ctx || !out_buf || cap < 96u) return 0u;
    if (limit == 0u || limit > 200u) limit = 48u;

    uint8_t want_kind = 0u; /* 0 = all */
    if (type_filter) {
        if (strcmp(type_filter, "jpg") == 0) want_kind = ZVP_MEDIA_JPG;
        else if (strcmp(type_filter, "arw") == 0) want_kind = ZVP_MEDIA_ARW;
        else if (strcmp(type_filter, "mp4") == 0) want_kind = ZVP_MEDIA_MP4;
        else if (strcmp(type_filter, "double") == 0) want_kind = ZVP_MEDIA_DOUBLE;
        else if (strcmp(type_filter, "live") == 0) want_kind = ZVP_MEDIA_LIVE;
        else if (strcmp(type_filter, "beauty") == 0) want_kind = ZVP_MEDIA_BEAUTY;
    }
    bool has_date_filter = (date_filter && date_filter[0] != '\0');
    bool want_unknown_date = (has_date_filter && strcmp(date_filter, "unknown") == 0);

    uint32_t filtered_total = 0u;
    char dates_seen[96][12];
    uint32_t dates_cnt = 0u;
    if (ctx->media_items) {
        for (uint32_t i = 0u; i < ctx->media_count; ++i) {
            const zvp_share_media_item_t *it = &ctx->media_items[i];
            if (want_kind != 0u && it->kind != want_kind) continue;
            char ds[12];
            format_media_date_str(it, ds);
            if (ds[0] && dates_cnt < 96u) {
                if (dates_cnt == 0u || strcmp(dates_seen[dates_cnt - 1u], ds) != 0) {
                    bool dup = false;
                    for (uint32_t d = 0u; d < dates_cnt; ++d) {
                        if (strcmp(dates_seen[d], ds) == 0) { dup = true; break; }
                    }
                    if (!dup) {
                        memcpy(dates_seen[dates_cnt], ds, 12u);
                        dates_cnt++;
                    }
                }
            }
            if (has_date_filter) {
                if (want_unknown_date) {
                    if (ds[0] != '\0') continue;
                } else if (strcmp(ds, date_filter) != 0) {
                    continue;
                }
            }
            filtered_total++;
        }
    }

    int n = snprintf(out_buf, cap,
                     "{\"total\":%u,\"jpg\":%u,\"arw\":%u,\"mp4\":%u,"
                     "\"double\":%u,\"live\":%u,\"beauty\":%u,\"filtered\":%u,\"dates\":[",
                     (unsigned)ctx->media_count, (unsigned)ctx->media_jpg_count,
                     (unsigned)ctx->media_arw_count, (unsigned)ctx->media_mp4_count,
                     (unsigned)ctx->media_double_count, (unsigned)ctx->media_live_count,
                     (unsigned)ctx->media_beauty_count, (unsigned)filtered_total);
    if (n < 0 || (size_t)n >= cap) return 0u;
    size_t pos = (size_t)n;

    for (uint32_t d = 0u; d < dates_cnt && pos + 20u < cap; ++d) {
        if (d > 0u) out_buf[pos++] = ',';
        pos = append_json_str(out_buf, cap, pos, dates_seen[d]);
    }
    if (pos + 16u >= cap) return 0u;
    pos += (size_t)snprintf(out_buf + pos, cap - pos, "],\"items\":[");

    uint32_t matched = 0u;
    uint32_t emitted = 0u;
    if (ctx->media_items) {
        for (uint32_t i = 0u; i < ctx->media_count; ++i) {
            const zvp_share_media_item_t *it = &ctx->media_items[i];
            if (want_kind != 0u && it->kind != want_kind) continue;
            char ds[12], ts[12];
            format_media_date_str(it, ds);
            if (has_date_filter) {
                if (want_unknown_date) {
                    if (ds[0] != '\0') continue;
                } else if (strcmp(ds, date_filter) != 0) {
                    continue;
                }
            }
            if (matched++ < offset) continue;
            if (emitted >= limit) break;

            if (pos + 280u >= cap) break;
            if (emitted > 0u) out_buf[pos++] = ',';
            format_media_time_str(it, ts);
            const char *kstr = zvp_share_media_kind_str((zvp_share_media_kind_t)it->kind);
            pos += (size_t)snprintf(out_buf + pos, cap - pos, "{\"path\":");
            pos = append_json_str(out_buf, cap, pos, it->path);
            pos += (size_t)snprintf(out_buf + pos, cap - pos, ",\"name\":");
            pos = append_json_str(out_buf, cap, pos, it->name);
            pos += (size_t)snprintf(out_buf + pos, cap - pos, ",\"folder\":");
            pos = append_json_str(out_buf, cap, pos, it->folder);
            pos += (size_t)snprintf(out_buf + pos, cap - pos,
                                    ",\"kind\":\"%s\",\"size\":%llu,\"date\":\"%s\",\"time\":\"%s\"}",
                                    kstr, (unsigned long long)it->size_bytes, ds, ts);
            emitted++;
        }
    }

    if (pos + 3u < cap) {
        out_buf[pos++] = ']';
        out_buf[pos++] = '}';
        out_buf[pos] = '\0';
    }
    return pos;
}

size_t zvp_share_build_media_json(const zvp_share_ctx_t *ctx, const char *type_filter,
                                  uint32_t offset, uint32_t limit,
                                  char *out_buf, size_t cap)
{
    return zvp_share_build_media_json_ex(ctx, type_filter, NULL, offset, limit, out_buf, cap);
}

size_t zvp_share_build_config_json(const zvp_share_ctx_t *ctx, char *out_buf, size_t cap)
{
    if (!ctx || !out_buf || cap < 128u) return 0u;
    const zvp_share_config_t *c = &ctx->cfg;
    size_t pos = (size_t)snprintf(
        out_buf, cap,
        "{\"wifi_mode\":%u,\"ap_channel\":%u,\"http_port\":%u,"
        "\"ftp_enabled\":%u,\"ftp_auto_push\":%u,\"ftp_include_raw\":%u,"
        "\"ftp_dest\":%u,\"ftp_wm_style\":%u,\"ftp_live_video\":%u,\"auto_start\":%u,"
        "\"ap_pass_set\":%u,\"sta_pass_set\":%u,\"ftp_pass_set\":%u,\"ap_ssid\":",
        (unsigned)c->wifi_mode, (unsigned)c->ap_channel, (unsigned)c->http_port,
        (unsigned)c->ftp_enabled, (unsigned)c->ftp_auto_push, (unsigned)c->ftp_include_raw,
        (unsigned)c->ftp_dest, (unsigned)c->ftp_wm_style, (unsigned)c->ftp_live_video,
        (unsigned)c->auto_start,
        c->ap_pass[0] ? 1u : 0u, c->sta_pass[0] ? 1u : 0u, c->ftp_pass[0] ? 1u : 0u);
    pos = append_json_str(out_buf, cap, pos, c->ap_ssid);
    /* 绝不通过 HTTP 接口明文回传 Wi-Fi / FTP 密码 */
    pos += (size_t)snprintf(out_buf + pos, cap - pos, ",\"ap_pass\":\"\",\"sta_ssid\":");
    pos = append_json_str(out_buf, cap, pos, c->sta_ssid);
    pos += (size_t)snprintf(out_buf + pos, cap - pos, ",\"sta_pass\":\"\",\"ftp_url\":");
    pos = append_json_str(out_buf, cap, pos, c->ftp_url);
    pos += (size_t)snprintf(out_buf + pos, cap - pos, ",\"ftp_user\":");
    pos = append_json_str(out_buf, cap, pos, c->ftp_user);
    pos += (size_t)snprintf(out_buf + pos, cap - pos, ",\"ftp_pass\":\"\",\"ftp_remote_dir\":");
    pos = append_json_str(out_buf, cap, pos, c->ftp_remote_dir);
    pos += (size_t)snprintf(out_buf + pos, cap - pos, ",\"http_pin\":");
    pos = append_json_str(out_buf, cap, pos, c->http_pin);
    if (pos + 2u < cap) {
        out_buf[pos++] = '}';
        out_buf[pos] = '\0';
    }
    return pos;
}

static bool extract_json_str_field(const char *json, size_t len, const char *key,
                                   char *out, size_t cap)
{
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p || (size_t)(p - json) >= len) return false;
    p += strlen(pat);
    while ((size_t)(p - json) < len && (*p == ' ' || *p == '\t' || *p == ':')) p++;
    if ((size_t)(p - json) >= len || *p != '"') return false;
    p++;
    size_t j = 0u;
    while ((size_t)(p - json) < len && *p != '"') {
        char c = *p++;
        if (c == '\\' && (size_t)(p - json) < len) {
            c = *p++;
        }
        if (j + 1u < cap && (unsigned char)c >= 0x20u) {
            out[j++] = c;
        }
    }
    out[j] = '\0';
    return true;
}

static bool extract_json_int_field(const char *json, size_t len, const char *key, int *out_val)
{
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p || (size_t)(p - json) >= len) return false;
    p += strlen(pat);
    while ((size_t)(p - json) < len && (*p == ' ' || *p == '\t' || *p == ':')) p++;
    if ((size_t)(p - json) >= len) return false;
    if (strncmp(p, "true", 4) == 0) { *out_val = 1; return true; }
    if (strncmp(p, "false", 5) == 0) { *out_val = 0; return true; }
    if (!isdigit((unsigned char)*p) && *p != '-') return false;
    *out_val = atoi(p);
    return true;
}

int zvp_share_apply_config_json(zvp_share_ctx_t *ctx, const char *json, size_t len)
{
    if (!ctx || !json || len == 0u) return -1;
    zvp_share_config_t tmp = ctx->cfg;
    int iv = 0;
    char sval[128];

    if (extract_json_int_field(json, len, "wifi_mode", &iv)) {
        tmp.wifi_mode = (iv == ZVP_SHARE_WIFI_STA) ? ZVP_SHARE_WIFI_STA : ZVP_SHARE_WIFI_AP;
    }
    if (extract_json_int_field(json, len, "ap_channel", &iv)) {
        if (iv >= 1 && iv <= 255 && zvp_share_is_valid_channel((uint8_t)iv)) {
            tmp.ap_channel = (uint8_t)iv;
        }
    }
    if (extract_json_int_field(json, len, "ftp_enabled", &iv)) tmp.ftp_enabled = iv ? 1u : 0u;
    if (extract_json_int_field(json, len, "ftp_auto_push", &iv)) tmp.ftp_auto_push = iv ? 1u : 0u;
    if (extract_json_int_field(json, len, "ftp_include_raw", &iv)) tmp.ftp_include_raw = iv ? 1u : 0u;
    if (extract_json_int_field(json, len, "ftp_dest", &iv) && iv >= 0 && iv < (int)ZVP_FTP_DEST_COUNT) {
        tmp.ftp_dest = (uint8_t)iv;
    }
    if (extract_json_int_field(json, len, "ftp_wm_style", &iv) && iv >= 0 && iv < (int)ZVP_FTP_WM_COUNT) {
        tmp.ftp_wm_style = (uint8_t)iv;
    }
    if (extract_json_int_field(json, len, "ftp_live_video", &iv)) {
        if (iv < 0) iv = 0;
        if (iv >= (int)ZVP_FTP_LIVE_COUNT) iv = (int)ZVP_FTP_LIVE_ONLY;
        tmp.ftp_live_video = (uint8_t)iv;
    }
    if (extract_json_int_field(json, len, "auto_start", &iv)) tmp.auto_start = iv ? 1u : 0u;

    if (extract_json_str_field(json, len, "ap_ssid", sval, sizeof(sval)) && sval[0]) {
        copy_sanitized_line(tmp.ap_ssid, sizeof(tmp.ap_ssid), sval);
    }
    if (extract_json_str_field(json, len, "ap_pass", sval, sizeof(sval)) && strlen(sval) >= 8u) {
        copy_sanitized_line(tmp.ap_pass, sizeof(tmp.ap_pass), sval);
    }
    bool sta_ssid_changed = false;
    if (extract_json_str_field(json, len, "sta_ssid", sval, sizeof(sval))) {
        char next_ssid[sizeof(tmp.sta_ssid)];
        copy_sanitized_line(next_ssid, sizeof(next_ssid), sval);
        sta_ssid_changed = (strcmp(next_ssid, tmp.sta_ssid) != 0);
        snprintf(tmp.sta_ssid, sizeof(tmp.sta_ssid), "%s", next_ssid);
    }
    bool sta_pass_clear = (extract_json_int_field(json, len, "sta_pass_clear", &iv) && iv != 0);
    if (extract_json_str_field(json, len, "sta_pass", sval, sizeof(sval))) {
        if (sval[0]) {
            copy_sanitized_line(tmp.sta_pass, sizeof(tmp.sta_pass), sval);
        } else if (sta_pass_clear || sta_ssid_changed) {
            tmp.sta_pass[0] = '\0';
        }
    } else if (sta_pass_clear) {
        tmp.sta_pass[0] = '\0';
    }
    if (extract_json_str_field(json, len, "ftp_url", sval, sizeof(sval))) {
        copy_sanitized_line(tmp.ftp_url, sizeof(tmp.ftp_url), sval);
    }
    if (extract_json_str_field(json, len, "ftp_user", sval, sizeof(sval))) {
        copy_sanitized_line(tmp.ftp_user, sizeof(tmp.ftp_user), sval);
    }
    bool ftp_pass_clear = (extract_json_int_field(json, len, "ftp_pass_clear", &iv) && iv != 0);
    if (extract_json_str_field(json, len, "ftp_pass", sval, sizeof(sval))) {
        if (sval[0]) {
            copy_sanitized_line(tmp.ftp_pass, sizeof(tmp.ftp_pass), sval);
        } else if (ftp_pass_clear) {
            tmp.ftp_pass[0] = '\0';
        }
    } else if (ftp_pass_clear) {
        tmp.ftp_pass[0] = '\0';
    }
    if (extract_json_str_field(json, len, "ftp_remote_dir", sval, sizeof(sval))) {
        copy_sanitized_line(tmp.ftp_remote_dir, sizeof(tmp.ftp_remote_dir), sval);
    }
    if (extract_json_str_field(json, len, "http_pin", sval, sizeof(sval))) {
        if (sval[0] == '\0') {
            tmp.http_pin[0] = '\0';
        } else if (pin_is_six_digits(sval)) {
            memcpy(tmp.http_pin, sval, ZVP_SHARE_TOKEN_LEN + 1u);
        } else {
            return -1;
        }
    }

    bool pin_changed = (strcmp(tmp.http_pin, ctx->cfg.http_pin) != 0);
    ctx->cfg = tmp;
    ctx->config_dirty = true;
    (void)zvp_share_save_config(ctx);
    if (pin_changed && (ctx->http_running || ctx->http_token[0] != '\0')) {
        zvp_share_rotate_token(ctx);
    }
    return 0;
}

bool zvp_share_ftp_should_push_kind(const zvp_share_config_t *cfg, zvp_share_media_kind_t kind)
{
    if (!cfg) return false;
    if (kind == ZVP_MEDIA_JPG) return true;
    if (kind == ZVP_MEDIA_ARW && cfg->ftp_include_raw != 0u) return true;
    if (kind == ZVP_MEDIA_MP4 && cfg->ftp_live_video != 0u) return true;
    return false;
}

const char *zvp_share_ftp_dest_slug(uint8_t dest)
{
    switch (dest) {
    case ZVP_FTP_DEST_PHONE: return "phone";
    case ZVP_FTP_DEST_BOTH:  return "both";
    default:                 return "netdisk";
    }
}

const char *zvp_share_ftp_live_mode_slug(uint8_t mode)
{
    switch (mode) {
    case ZVP_FTP_LIVE_ONLY: return "live";
    case ZVP_FTP_LIVE_BOTH: return "both";
    case ZVP_FTP_LIVE_RAW:  return "raw";
    default:                return "off";
    }
}

const char *zvp_share_ftp_wm_style_slug(uint8_t style)
{
    switch (style) {
    case ZVP_FTP_WM_CORNER:     return "corner";
    case ZVP_FTP_WM_CORNER_BR:  return "corner_br";
    case ZVP_FTP_WM_FRAME:      return "frame";
    case ZVP_FTP_WM_FRAME_EXIF: return "frame_exif";
    case ZVP_FTP_WM_FRAME_DARK: return "frame_dark";
    case ZVP_FTP_WM_GLASS:      return "glass";
    default:                    return "off";
    }
}

int zvp_share_resolve_ftp_target(const zvp_share_config_t *cfg,
                                 char *out_base_url, size_t base_cap,
                                 char *out_remote_dir, size_t dir_cap)
{
    if (!cfg || !out_base_url || base_cap < 16u || !out_remote_dir || dir_cap < 16u) return -1;
    const char *base = cfg->ftp_url;
    while (*base == ' ' || *base == '\t') base++;
    if (!base[0]) return -1;

    char norm_base[160];
    if (strstr(base, "://") != NULL) {
        snprintf(norm_base, sizeof(norm_base), "%s", base);
    } else {
        snprintf(norm_base, sizeof(norm_base), "ftp://%s", base);
    }
    size_t blen = strlen(norm_base);
    while (blen > 0u && norm_base[blen - 1u] == '/') {
        norm_base[--blen] = '\0';
    }

    const char *rdir = cfg->ftp_remote_dir;
    while (*rdir == ' ' || *rdir == '\t' || *rdir == '/') rdir++;
    char clean_rdir[96];
    snprintf(clean_rdir, sizeof(clean_rdir), "%s", rdir);
    size_t dlen = strlen(clean_rdir);
    while (dlen > 0u && (clean_rdir[dlen - 1u] == '/' || clean_rdir[dlen - 1u] == ' ')) {
        clean_rdir[--dlen] = '\0';
    }

    if (strncmp(norm_base, "ftp://", 6) == 0) {
        const char *hp = norm_base + 6;
        const char *slash = strchr(hp, '/');
        const char *colon = strchr(hp, ':');
        size_t host_len = 0u;
        int port = 21;
        bool has_port = (colon && (!slash || colon < slash));
        if (has_port) {
            host_len = (size_t)(colon - hp);
            port = atoi(colon + 1);
        } else {
            host_len = slash ? (size_t)(slash - hp) : strlen(hp);
        }
        bool is_relay_pair = (port == 5221 || port == 5225);
        if (is_relay_pair && host_len > 0u && host_len < 96u) {
            uint8_t dest = (cfg->ftp_dest < ZVP_FTP_DEST_COUNT) ? cfg->ftp_dest : ZVP_FTP_DEST_NETDISK;
            uint8_t st = (cfg->ftp_wm_style < ZVP_FTP_WM_COUNT) ? cfg->ftp_wm_style : ZVP_FTP_WM_OFF;
            bool need_relay = (dest != ZVP_FTP_DEST_NETDISK) || (st != ZVP_FTP_WM_OFF);
            int eff_port = need_relay ? 5225 : 5221;

            char combined[160];
            const char *url_path = slash ? slash : "";
            while (*url_path == '/') url_path++;
            if (url_path[0] && clean_rdir[0]) {
                snprintf(combined, sizeof(combined), "%s/%s", url_path, clean_rdir);
            } else if (url_path[0]) {
                snprintf(combined, sizeof(combined), "%s", url_path);
            } else {
                snprintf(combined, sizeof(combined), "%s", clean_rdir);
            }

            int nb = snprintf(out_base_url, base_cap, "ftp://%.*s:%d", (int)host_len, hp, eff_port);
            if (nb <= 0 || (size_t)nb >= base_cap) return -1;

            int nd;
            if (need_relay) {
                char style_tok[32];
                if (dest != ZVP_FTP_DEST_NETDISK && cfg->ftp_live_video != ZVP_FTP_LIVE_OFF) {
                    snprintf(style_tok, sizeof(style_tok), "%s-%s",
                             zvp_share_ftp_wm_style_slug(st),
                             zvp_share_ftp_live_mode_slug(cfg->ftp_live_video));
                } else {
                    snprintf(style_tok, sizeof(style_tok), "%s",
                             zvp_share_ftp_wm_style_slug(st));
                }
                if (combined[0]) {
                    nd = snprintf(out_remote_dir, dir_cap, "/__zve10/%s/%s/%s",
                                  zvp_share_ftp_dest_slug(dest),
                                  style_tok,
                                  combined);
                } else {
                    nd = snprintf(out_remote_dir, dir_cap, "/__zve10/%s/%s",
                                  zvp_share_ftp_dest_slug(dest),
                                  style_tok);
                }
            } else {
                nd = combined[0]
                    ? snprintf(out_remote_dir, dir_cap, "/%s", combined)
                    : snprintf(out_remote_dir, dir_cap, "/");
            }
            return (nd > 0 && (size_t)nd < dir_cap) ? 0 : -1;
        }
    }

    int nb = snprintf(out_base_url, base_cap, "%s", norm_base);
    int nd = clean_rdir[0]
        ? snprintf(out_remote_dir, dir_cap, "/%s", clean_rdir)
        : snprintf(out_remote_dir, dir_cap, "/");
    return (nb > 0 && (size_t)nb < base_cap && nd > 0 && (size_t)nd < dir_cap) ? 0 : -1;
}

int zvp_share_build_ftp_url(const zvp_share_config_t *cfg, const char *filename,
                            char *out_url, size_t cap)
{
    if (!cfg || !filename || !filename[0] || !out_url || cap < 24u) return -1;
    char eff_base[160];
    char eff_dir[192];
    if (zvp_share_resolve_ftp_target(cfg, eff_base, sizeof(eff_base), eff_dir, sizeof(eff_dir)) != 0) {
        return -1;
    }

    const char *rdir = eff_dir;
    while (*rdir == '/') rdir++;
    char clean_dir[192];
    snprintf(clean_dir, sizeof(clean_dir), "%s", rdir);
    size_t dlen = strlen(clean_dir);
    while (dlen > 0u && (clean_dir[dlen - 1u] == '/' || clean_dir[dlen - 1u] == ' ')) {
        clean_dir[--dlen] = '\0';
    }

    char esc_name[96];
    size_t ei = 0u;
    for (size_t i = 0u; filename[i] && ei + 4u < sizeof(esc_name); ++i) {
        unsigned char c = (unsigned char)filename[i];
        if (c == ' ' || c == '%' || c == '#' || c == '?') {
            ei += (size_t)snprintf(esc_name + ei, sizeof(esc_name) - ei, "%%%02X", (unsigned)c);
        } else {
            esc_name[ei++] = (char)c;
        }
    }
    esc_name[ei] = '\0';

    int n;
    if (clean_dir[0]) {
        n = snprintf(out_url, cap, "%s/%s/%s", eff_base, clean_dir, esc_name);
    } else {
        n = snprintf(out_url, cap, "%s/%s", eff_base, esc_name);
    }
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

size_t zvp_share_build_ftp_status_json(const zvp_share_ctx_t *ctx, char *out_buf, size_t cap)
{
    if (!ctx || !out_buf || cap < 64u) return 0u;
    uint32_t pct = 0u;
    if (ctx->ftp_uploading && ctx->ftp_cur_total_bytes > 0u) {
        uint64_t p = (ctx->ftp_cur_sent_bytes * 100u) / ctx->ftp_cur_total_bytes;
        pct = (p > 100u) ? 100u : (uint32_t)p;
    }
    size_t pos = (size_t)snprintf(
        out_buf, cap,
        "{\"enabled\":%u,\"auto_push\":%u,\"include_raw\":%u,"
        "\"wifi_ready\":%u,\"uploading\":%s,\"queued\":%u,"
        "\"sent_ok\":%u,\"sent_fail\":%u,\"kbps\":%u,\"pct\":%u,\"cur_file\":",
        (unsigned)ctx->cfg.ftp_enabled,
        (unsigned)ctx->cfg.ftp_auto_push,
        (unsigned)ctx->cfg.ftp_include_raw,
        (ctx->state == ZVP_SHARE_READY) ? 1u : 0u,
        ctx->ftp_uploading ? "true" : "false",
        (unsigned)ctx->ftp_queued,
        (unsigned)ctx->ftp_sent_ok,
        (unsigned)ctx->ftp_sent_fail,
        (unsigned)ctx->ftp_last_kbps,
        (unsigned)pct);
    pos = append_json_str(out_buf, cap, pos, ctx->ftp_cur_file);
    pos += (size_t)snprintf(out_buf + pos, cap - pos, ",\"status\":");
    pos = append_json_str(out_buf, cap, pos, ctx->ftp_status_text);
    pos += (size_t)snprintf(out_buf + pos, cap - pos, ",\"ftp_url\":");
    pos = append_json_str(out_buf, cap, pos, ctx->cfg.ftp_url);
    if (pos + 2u < cap) {
        out_buf[pos++] = '}';
        out_buf[pos] = '\0';
    }
    return pos;
}

int zvp_share_toggle_ftp_auto(zvp_share_ctx_t *ctx)
{
    if (!ctx) return -1;
    if (!ctx->cfg.ftp_enabled || !ctx->cfg.ftp_auto_push) {
        ctx->cfg.ftp_enabled = 1u;
        ctx->cfg.ftp_auto_push = 1u;
    } else {
        ctx->cfg.ftp_auto_push = 0u;
    }
    ctx->config_dirty = true;
    (void)zvp_share_save_config(ctx);
    return 0;
}

int zvp_share_toggle_ftp_live_video(zvp_share_ctx_t *ctx)
{
    return zvp_share_cycle_ftp_live_video(ctx, 1);
}

int zvp_share_cycle_ftp_live_video(zvp_share_ctx_t *ctx, int delta)
{
    if (!ctx) return -1;
    int cur = (int)(ctx->cfg.ftp_live_video % ZVP_FTP_LIVE_COUNT);
    int step = (delta < 0) ? -1 : 1;
    ctx->cfg.ftp_live_video = (uint8_t)((cur + step + (int)ZVP_FTP_LIVE_COUNT) % (int)ZVP_FTP_LIVE_COUNT);
    ctx->config_dirty = true;
    (void)zvp_share_save_config(ctx);
    return 0;
}

bool zvp_share_is_ftp_watermark_on(const zvp_share_ctx_t *ctx)
{
    if (!ctx) return false;
    return ctx->cfg.ftp_wm_style != ZVP_FTP_WM_OFF;
}

int zvp_share_toggle_ftp_watermark(zvp_share_ctx_t *ctx)
{
    if (!ctx) return -1;
    ctx->cfg.ftp_wm_style = (ctx->cfg.ftp_wm_style == ZVP_FTP_WM_OFF)
        ? ZVP_FTP_WM_CORNER
        : ZVP_FTP_WM_OFF;
    ctx->config_dirty = true;
    (void)zvp_share_save_config(ctx);
    return 0;
}

int zvp_share_cycle_ftp_dest(zvp_share_ctx_t *ctx, int delta)
{
    if (!ctx) return -1;
    int cur = (int)(ctx->cfg.ftp_dest % ZVP_FTP_DEST_COUNT);
    int step = (delta < 0) ? -1 : 1;
    ctx->cfg.ftp_dest = (uint8_t)((cur + step + (int)ZVP_FTP_DEST_COUNT) % (int)ZVP_FTP_DEST_COUNT);
    ctx->config_dirty = true;
    (void)zvp_share_save_config(ctx);
    return 0;
}

int zvp_share_toggle_auto_start(zvp_share_ctx_t *ctx)
{
    if (!ctx) return -1;
    ctx->cfg.auto_start = ctx->cfg.auto_start ? 0u : 1u;
    ctx->config_dirty = true;
    (void)zvp_share_save_config(ctx);
    return 0;
}

int zvp_share_cycle_ftp_wm_style(zvp_share_ctx_t *ctx, int delta)
{
    if (!ctx) return -1;
    int cur = (int)(ctx->cfg.ftp_wm_style % ZVP_FTP_WM_COUNT);
    int step = (delta < 0) ? -1 : 1;
    ctx->cfg.ftp_wm_style = (uint8_t)((cur + step + (int)ZVP_FTP_WM_COUNT) % (int)ZVP_FTP_WM_COUNT);
    ctx->config_dirty = true;
    (void)zvp_share_save_config(ctx);
    return 0;
}

int zvp_share_cycle_pb_send_key(zvp_share_ctx_t *ctx, int delta)
{
    if (!ctx) return -1;
    int cur = (int)(ctx->cfg.pb_send_key % 3u);
    int step = (delta < 0) ? -1 : 1;
    ctx->cfg.pb_send_key = (uint8_t)((cur + step + 3) % 3);
    ctx->config_dirty = true;
    (void)zvp_share_save_config(ctx);
    return 0;
}

void zvp_share_set_pb_toast(zvp_share_ctx_t *ctx, const char *text, uint8_t tone,
                            uint64_t now_ms, uint32_t dur_ms)
{
    if (!ctx) return;
    if (!text || !text[0] || dur_ms == 0u) {
        ctx->pb_toast_text[0] = '\0';
        ctx->pb_toast_until_ms = 0u;
        return;
    }
    snprintf(ctx->pb_toast_text, sizeof(ctx->pb_toast_text), "%s", text);
    ctx->pb_toast_tone = tone;
    ctx->pb_toast_until_ms = now_ms + (uint64_t)dur_ms;
}

int zvp_share_trigger_ftp_push(zvp_share_ctx_t *ctx)
{
    if (!ctx) return -1;
    if (ctx->state != ZVP_SHARE_READY) {
        snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text), "%s",
                 ZVP_TR("请先开启无线共享", "Enable Share Wi-Fi first", "Bật chia sẻ Wi-Fi trước", "先に共有Wi-Fiを有効化", "เปิดแชร์ Wi-Fi ก่อน", "Aktifkan Wi-Fi Berbagi dulu", "請先開啟無線共享"));
        return -1;
    }
    if (!ctx->cfg.ftp_url[0]) {
        snprintf(ctx->ftp_status_text, sizeof(ctx->ftp_status_text), "%s",
                 ZVP_TR("未配置 FTP 地址 (请网页设置)", "FTP URL empty (Set in Web)", "Chưa đặt URL FTP", "FTP URL未設定 (Webで設定)", "ยังไม่ได้ตั้ง URL FTP", "URL FTP kosong (Atur di Web)", "未配置 FTP 地址 (請網頁設定)"));
        return -1;
    }
    if (ctx->ops.ftp_push_pending) {
        return ctx->ops.ftp_push_pending(ctx);
    }
    return -1;
}

size_t zvp_share_build_etag(const char *path, uint64_t size_bytes, char *out_buf, size_t cap)
{
    if (!out_buf || cap < 24u) return 0u;
    uint32_t h = 2166136261u;
    if (path) {
        for (const unsigned char *p = (const unsigned char *)path; *p; ++p) {
            h ^= (uint32_t)(*p);
            h *= 16777619u;
        }
    }
    int n = snprintf(out_buf, cap, "\"%08x-%llx\"",
                     (unsigned)h, (unsigned long long)size_bytes);
    return (n > 0 && (size_t)n < cap) ? (size_t)n : 0u;
}

size_t zvp_share_build_status_json(const zvp_share_ctx_t *ctx, char *out_buf, size_t cap)
{
    if (!ctx || !out_buf || cap < 128u) return 0u;
    size_t pos = (size_t)snprintf(
        out_buf, cap,
        "{\"state\":%d,\"wifi_mode\":%u,\"channel\":%u,\"http_port\":%u,"
        "\"http_running\":%s,\"http_kbps\":%u,\"http_active\":%u,\"http_bytes\":%llu,"
        "\"media_total\":%u,\"media_jpg\":%u,\"media_arw\":%u,\"media_mp4\":%u,"
        "\"media_double\":%u,\"media_live\":%u,\"media_beauty\":%u,"
        "\"ftp_enabled\":%u,\"ftp_auto\":%u,\"ftp_kbps\":%u,"
        "\"ip\":",
        (int)ctx->state,
        (unsigned)ctx->cfg.wifi_mode,
        (unsigned)ctx->cfg.ap_channel,
        (unsigned)ctx->cfg.http_port,
        ctx->http_running ? "true" : "false",
        (unsigned)ctx->http_last_kbps,
        (unsigned)ctx->http_active_reqs,
        (unsigned long long)ctx->http_bytes_sent,
        (unsigned)ctx->media_count,
        (unsigned)ctx->media_jpg_count,
        (unsigned)ctx->media_arw_count,
        (unsigned)ctx->media_mp4_count,
        (unsigned)ctx->media_double_count,
        (unsigned)ctx->media_live_count,
        (unsigned)ctx->media_beauty_count,
        (unsigned)ctx->cfg.ftp_enabled,
        (unsigned)ctx->cfg.ftp_auto_push,
        (unsigned)ctx->ftp_last_kbps);
    pos = append_json_str(out_buf, cap, pos, ctx->active_ip);
    pos += (size_t)snprintf(out_buf + pos, cap - pos, ",\"ssid\":");
    pos = append_json_str(out_buf, cap, pos, ctx->active_ssid);
    pos += (size_t)snprintf(out_buf + pos, cap - pos, ",\"status\":");
    pos = append_json_str(out_buf, cap, pos, ctx->status_text);
    if (pos + 2u < cap) {
        out_buf[pos++] = '}';
        out_buf[pos] = '\0';
    }
    return pos;
}

static int cmp_ap_rssi_desc(const void *a, const void *b)
{
    const zvp_share_ap_item_t *pa = (const zvp_share_ap_item_t *)a;
    const zvp_share_ap_item_t *pb = (const zvp_share_ap_item_t *)b;
    if (pa->rssi != pb->rssi) return (pb->rssi > pa->rssi) ? 1 : -1;
    return strcmp(pa->ssid, pb->ssid);
}

/* 解析 wpa_cli scan_results 文本: bssid \t freq \t signal \t flags \t ssid
 * 先去重收集到最多 64 条候选池，按信号降序排列后再截取前 max_items，防止强 2.4G 挤掉 5G 热点 */
uint32_t zvp_share_parse_scan_results(const char *text, zvp_share_ap_item_t *out_items,
                                      uint32_t max_items)
{
    if (!text || !out_items || max_items == 0u) return 0u;
    enum { PARSE_POOL_CAP = 64 };
    zvp_share_ap_item_t pool[PARSE_POOL_CAP];
    uint32_t cnt = 0u;
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t llen = eol ? (size_t)(eol - p) : strlen(p);
        while (llen > 0u && (p[llen - 1u] == '\r' || p[llen - 1u] == ' ')) llen--;

        if (llen > 10u && strncmp(p, "bssid", 5u) != 0) {
            const char *cols[5] = { 0 };
            size_t clens[5] = { 0 };
            int ci = 0;
            size_t start = 0u;
            for (size_t i = 0u; i <= llen && ci < 5; ++i) {
                if (i == llen || p[i] == '\t') {
                    cols[ci] = p + start;
                    clens[ci] = (ci == 4) ? (llen - start) : (i - start);
                    ci++;
                    start = i + 1u;
                    if (ci == 4) {
                        cols[4] = p + start;
                        clens[4] = (start < llen) ? (llen - start) : 0u;
                        ci = 5;
                        break;
                    }
                }
            }
            if (ci >= 5 && clens[4] > 0u) {
                char ssid[33];
                size_t sl = (clens[4] >= sizeof(ssid)) ? (sizeof(ssid) - 1u) : clens[4];
                memcpy(ssid, cols[4], sl);
                ssid[sl] = '\0';
                if (ssid[0] != '\0' && !(ssid[0] == '\\' && ssid[1] == 'x')) {
                    char fb[12] = { 0 }, rb[12] = { 0 }, flb[96] = { 0 };
                    size_t fl = (clens[1] >= sizeof(fb)) ? (sizeof(fb) - 1u) : clens[1];
                    size_t rl = (clens[2] >= sizeof(rb)) ? (sizeof(rb) - 1u) : clens[2];
                    size_t fll = (clens[3] >= sizeof(flb)) ? (sizeof(flb) - 1u) : clens[3];
                    memcpy(fb, cols[1], fl);
                    memcpy(rb, cols[2], rl);
                    memcpy(flb, cols[3], fll);
                    int freq = atoi(fb);
                    int rssi = atoi(rb);
                    uint8_t secured = (strstr(flb, "WPA") || strstr(flb, "WEP") || strstr(flb, "SAE")) ? 1u : 0u;

                    bool found = false;
                    for (uint32_t k = 0u; k < cnt; ++k) {
                        if (strcmp(pool[k].ssid, ssid) == 0) {
                            found = true;
                            if (rssi > pool[k].rssi) {
                                pool[k].rssi = (int16_t)rssi;
                                pool[k].freq = (uint16_t)((freq > 0) ? freq : 0);
                                pool[k].secured = secured;
                            }
                            break;
                        }
                    }
                    if (!found) {
                        uint32_t slot = cnt;
                        if (cnt < PARSE_POOL_CAP) {
                            cnt++;
                        } else {
                            /* 池满时替换信号最弱项，避免后扫描到的强 5G 热点被丢弃 */
                            uint32_t weakest = 0u;
                            for (uint32_t k = 1u; k < PARSE_POOL_CAP; ++k) {
                                if (pool[k].rssi < pool[weakest].rssi) weakest = k;
                            }
                            if (rssi <= pool[weakest].rssi) continue;
                            slot = weakest;
                        }
                        memset(&pool[slot], 0, sizeof(pool[slot]));
                        snprintf(pool[slot].ssid, sizeof(pool[slot].ssid), "%s", ssid);
                        pool[slot].freq = (uint16_t)((freq > 0) ? freq : 0);
                        pool[slot].rssi = (int16_t)rssi;
                        pool[slot].secured = secured;
                    }
                }
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    if (cnt > 1u) {
        qsort(pool, cnt, sizeof(pool[0]), cmp_ap_rssi_desc);
    }
    uint32_t out_n = (cnt < max_items) ? cnt : max_items;
    if (out_n > 0u) {
        memcpy(out_items, pool, out_n * sizeof(out_items[0]));
    }
    return out_n;
}

/* 兼容解析 zvp_wifi_shell.c 的简洁 zvp_wifi.conf (ssid= / psk= / sta_ssid= / sta_pass=) */
bool zvp_share_parse_wifi_conf_text(const char *text, size_t len,
                                    char *out_ssid, size_t ssid_cap,
                                    char *out_pass, size_t pass_cap)
{
    if (!text || len == 0u || !out_ssid || ssid_cap == 0u) return false;
    out_ssid[0] = '\0';
    if (out_pass && pass_cap > 0u) out_pass[0] = '\0';

    char buf[1024];
    size_t cl = (len >= sizeof(buf)) ? (sizeof(buf) - 1u) : len;
    memcpy(buf, text, cl);
    buf[cl] = '\0';

    char *p = buf;
    while (*p) {
        char *eol = strchr(p, '\n');
        if (eol) *eol = '\0';
        char *line = trim_span(p);
        if (line[0] && line[0] != '#' && line[0] != ';' && line[0] != '[') {
            char *eq = strchr(line, '=');
            if (eq) {
                *eq = '\0';
                char *k = trim_span(line);
                char *v = trim_span(eq + 1);
                size_t vl = strlen(v);
                if (vl >= 2u && v[0] == '"' && v[vl - 1u] == '"') {
                    v[vl - 1u] = '\0';
                    v++;
                }
                if (strcmp(k, "ssid") == 0 || strcmp(k, "sta_ssid") == 0) {
                    copy_sanitized_line(out_ssid, ssid_cap, v);
                } else if ((strcmp(k, "psk") == 0 || strcmp(k, "sta_pass") == 0 || strcmp(k, "password") == 0) &&
                           out_pass && pass_cap > 0u) {
                    copy_sanitized_line(out_pass, pass_cap, v);
                }
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    return out_ssid[0] != '\0';
}

int zvp_share_scan_wifi(zvp_share_ctx_t *ctx)
{
    if (!ctx || !ctx->ops.scan_wifi) return -1;
    uint32_t cnt = 0u;
    int rc = ctx->ops.scan_wifi(ctx->scan_aps, ZVP_SHARE_MAX_SCAN_APS, &cnt);
    if (rc == 0) {
        ctx->scan_ap_count = (cnt <= ZVP_SHARE_MAX_SCAN_APS) ? cnt : ZVP_SHARE_MAX_SCAN_APS;
    }
    return rc;
}

int zvp_share_import_sd_wifi_conf(zvp_share_ctx_t *ctx)
{
    if (!ctx || !ctx->ops.import_sd_wifi_conf) return -1;
    char buf[1024];
    size_t got = 0u;
    int rc = ctx->ops.import_sd_wifi_conf(buf, sizeof(buf) - 1u, &got);
    if (rc != 0 || got == 0u) return -1;
    buf[got] = '\0';
    char ssid[33] = { 0 };
    char pass[65] = { 0 };
    if (!zvp_share_parse_wifi_conf_text(buf, got, ssid, sizeof(ssid), pass, sizeof(pass))) {
        return -1;
    }
    return zvp_share_set_sta_credentials(ctx, ssid, pass, true);
}

int zvp_share_set_sta_credentials(zvp_share_ctx_t *ctx, const char *ssid, const char *pass,
                                  bool switch_to_sta)
{
    if (!ctx || !ssid || !ssid[0]) return -1;
    copy_sanitized_line(ctx->cfg.sta_ssid, sizeof(ctx->cfg.sta_ssid), ssid);
    copy_sanitized_line(ctx->cfg.sta_pass, sizeof(ctx->cfg.sta_pass), pass ? pass : "");
    if (switch_to_sta) {
        ctx->cfg.wifi_mode = ZVP_SHARE_WIFI_STA;
    }
    ctx->config_dirty = true;
    (void)zvp_share_save_config(ctx);
    snprintf(ctx->status_text, sizeof(ctx->status_text),
             ZVP_TR("已选路由器: %s", "Router set: %s", "Router: %s", "ルーター: %s", "เราเตอร์: %s", "Router dipilih: %s", "已選路由器: %s"),
             ctx->cfg.sta_ssid);
    return 0;
}
