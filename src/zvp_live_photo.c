#include "zvp_live_photo.h"
#if !defined(ZVP_HOST_TEST)
#include "zvp_runtime.h"
#include "zvp_core.h"
#include "hal/zvp_hal.h"
#if ZVP_FEAT_HIRES
#include "zvp_hires.h"
#endif
#else
#include "zvp_core.h"
extern void zvp_logf(const char *fmt, ...);
extern int  zvp_hal_read_file(const char *path, void *buf, size_t cap, size_t *out_len);
extern int  zvp_hal_atomic_write_file(const char *dir, const char *path, const void *buf, size_t len);
extern int  zvp_hal_read_sd_file(const char *path, void *buf, size_t cap, size_t *out_len);
extern int  zvp_hal_get_sd_file_size(const char *path, uint64_t *out_size);
extern int  zvp_hal_remove_sd_file(const char *path);
extern int  zvp_hal_write_motion_photo_sd(const char *parent_dir, const char *dir,
                                          const char *out_path,
                                          const void *hdr_buf, size_t hdr_len,
                                          const char *src_mp4, uint64_t expected_mp4_size,
                                          uint64_t *out_total_size);
extern int  zvp_hal_scan_m4root_clips(zvp_clip_baseline_t *io_base,
                                      char *out_new_stem, size_t stem_cap,
                                      char *out_dir, size_t dir_cap,
                                      uint32_t *out_total_clips);
extern void zvp_hal_m4root_baseline_mark(zvp_clip_baseline_t *base, const char *stem);
extern bool zvp_live_host_read_recording(void);
extern int  zvp_live_host_inject_key(uint32_t ev_id);
#endif

#define ZVP_LIVE_KEY_MOVIE_PRESS   0x150104C2u
#define ZVP_LIVE_KEY_MOVIE_RELEASE 0x150104C1u

static bool lp_read_recording(void)
{
#if !defined(ZVP_HOST_TEST)
    return zvp_hal_is_movie_recording();
#else
    return zvp_live_host_read_recording();
#endif
}

static int lp_inject_key(uint32_t ev_id)
{
#if !defined(ZVP_HOST_TEST)
    return zvp_runtime_inject_input_event(ev_id);
#else
    return zvp_live_host_inject_key(ev_id);
#endif
}

uint32_t zvp_live_preset_ms(uint8_t preset)
{
    switch (preset) {
    case 1: return 1500u;
    case 3: return 3000u;
    case 4: return 5000u;
    case 2:
    default: return 2000u; /* 默认 2.0s 自动停录，禁用手动模式 */
    }
}

const char *zvp_live_preset_label(uint8_t preset)
{
    switch (preset) {
    case 1: return "1.5s";
    case 3: return "3.0s";
    case 4: return "5.0s";
    case 2:
    default: return "2.0s";
    }
}

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(__arm__)
__asm__(".symver pthread_create, pthread_create@GLIBC_2.4");
__asm__(".symver pthread_join, pthread_join@GLIBC_2.4");
#endif

#if ZVP_FEAT_LIVE_PHOTO

/* ============================================================================
 * 1. 独立 seqlock 单槽：捕获 Fsys_Open 写入的 MP4 路径（不与 video_meta 互抢）
 * ========================================================================== */

static struct {
    volatile uint32_t seq;
    char path[ZVM_NOTE_PATH_MAX];
} g_lp_note;

static bool lp_ieq(char a, char b)
{
    if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
    if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
    return a == b;
}

static bool lp_is_clip_mp4(const char *path)
{
    if (!path || !path[0]) return false;
    size_t n = strlen(path);
    if (n < 9u || n >= ZVM_NOTE_PATH_MAX) return false;
    if (!lp_ieq(path[n - 4u], '.') || !lp_ieq(path[n - 3u], 'M') ||
        !lp_ieq(path[n - 2u], 'P') || !lp_ieq(path[n - 1u], '4')) {
        return false;
    }
    size_t e = n - 4u;
    size_t i = e;
    while (i > 0u && path[i - 1u] != '/' && path[i - 1u] != '\\') --i;
    if (e - i < 5u) return false;
    if (!lp_ieq(path[i], 'C')) return false;
    if (path[i + 1u] < '0' || path[i + 1u] > '9') return false;
    return true;
}

void zvp_live_photo_note_mp4_write(const char *path, int mode)
{
    if (!path || (mode & 0x02) == 0) return;
    if (!lp_is_clip_mp4(path)) return;
    uint32_t s = __atomic_load_n(&g_lp_note.seq, __ATOMIC_RELAXED);
    if ((s & 1u) != 0u) return;
    __atomic_store_n(&g_lp_note.seq, s + 1u, __ATOMIC_RELEASE);
    size_t i = 0u;
    for (; i + 1u < sizeof(g_lp_note.path) && path[i]; ++i) {
        g_lp_note.path[i] = path[i];
    }
    g_lp_note.path[i] = '\0';
    __atomic_store_n(&g_lp_note.seq, s + 2u, __ATOMIC_RELEASE);
}

static bool lp_split_path(const char *path, char *out_stem, size_t stem_cap,
                          char *out_dir, size_t dir_cap)
{
    if (!path || !out_stem || stem_cap == 0u) return false;
    size_t n = strlen(path);
    if (n < 9u) return false;
    size_t e = n - 4u;
    size_t i = e;
    while (i > 0u && path[i - 1u] != '/' && path[i - 1u] != '\\') --i;
    size_t slen = e - i;
    if (slen == 0u || slen >= stem_cap) return false;
    memcpy(out_stem, path + i, slen);
    out_stem[slen] = '\0';
    if (out_dir && dir_cap > 0u) {
        if (i > 1u && i <= dir_cap) {
            memcpy(out_dir, path, i - 1u);
            out_dir[i - 1u] = '\0';
            /* 统一分隔符为 '/' */
            for (size_t k = 0u; out_dir[k]; ++k) {
                if (out_dir[k] == '\\') out_dir[k] = '/';
            }
        } else {
            out_dir[0] = '\0';
        }
    }
    return true;
}

bool zvp_live_photo_take_clip_path(char *out_stem, size_t stem_cap,
                                   char *out_dir, size_t dir_cap)
{
    if (!out_stem || stem_cap == 0u) return false;
    for (int tries = 0; tries < 4; ++tries) {
        uint32_t s1 = __atomic_load_n(&g_lp_note.seq, __ATOMIC_ACQUIRE);
        if ((s1 & 1u) != 0u || s1 == 0u) continue;
        char tmp[ZVM_NOTE_PATH_MAX];
        memcpy(tmp, g_lp_note.path, sizeof(tmp));
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint32_t s2 = __atomic_load_n(&g_lp_note.seq, __ATOMIC_ACQUIRE);
        if (s1 != s2) continue;
        tmp[sizeof(tmp) - 1u] = '\0';
        bool ok = lp_split_path(tmp, out_stem, stem_cap, out_dir, dir_cap);
        __atomic_store_n(&g_lp_note.seq, 0u, __ATOMIC_RELEASE);
        return ok;
    }
    return false;
}

/* ============================================================================
 * 2. 纯函数：Motion Photo v1 + MicroVideo 双标准 APP1 XMP 生成与注入
 * ========================================================================== */

size_t zvp_live_build_xmp(uint64_t mp4_size, char *out_buf, size_t cap)
{
    if (!out_buf || cap == 0u || mp4_size == 0u) return 0u;
    int n = snprintf(
        out_buf, cap,
        "<?xpacket begin=\"\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>"
        "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\" x:xmptk=\"Adobe XMP Core 5.1.0-jc003\">"
        "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
        "<rdf:Description rdf:about=\"\""
        " xmlns:GCamera=\"http://ns.google.com/photos/1.0/camera/\""
        " xmlns:Container=\"http://ns.google.com/photos/1.0/container/\""
        " xmlns:Item=\"http://ns.google.com/photos/1.0/container/item/\""
        " GCamera:MotionPhoto=\"1\""
        " GCamera:MotionPhotoVersion=\"1\""
        " GCamera:MotionPhotoPresentationTimestampUs=\"0\""
        " GCamera:MicroVideo=\"1\""
        " GCamera:MicroVideoVersion=\"1\""
        " GCamera:MicroVideoOffset=\"%llu\""
        " GCamera:MicroVideoPresentationTimestampUs=\"0\">"
        "<Container:Directory>"
        "<rdf:Seq>"
        "<rdf:li rdf:parseType=\"Resource\">"
        "<Container:Item Item:Semantic=\"Primary\" Item:Mime=\"image/jpeg\"/>"
        "</rdf:li>"
        "<rdf:li rdf:parseType=\"Resource\">"
        "<Container:Item Item:Semantic=\"MotionPhoto\" Item:Mime=\"video/mp4\" Item:Length=\"%llu\" Item:Padding=\"0\"/>"
        "</rdf:li>"
        "</rdf:Seq>"
        "</Container:Directory>"
        "</rdf:Description>"
        "</rdf:RDF>"
        "</x:xmpmeta>"
        "<?xpacket end=\"w\"?>",
        (unsigned long long)mp4_size,
        (unsigned long long)mp4_size);
    if (n <= 0 || (size_t)n >= cap) return 0u;
    return (size_t)n;
}

int zvp_live_inject_xmp_jpg(const uint8_t *src_jpg, size_t src_len,
                            uint64_t mp4_size,
                            uint8_t **out_buf, size_t *out_len)
{
    if (!src_jpg || src_len < 4u || !out_buf || !out_len || mp4_size == 0u) {
        return -EINVAL;
    }
    *out_buf = NULL;
    *out_len = 0u;
    if (src_jpg[0] != 0xFFu || src_jpg[1] != 0xD8u) {
        return -EINVAL;
    }

    /* 保持标准顺序：若存在 APP0 (JFIF) 与 Exif APP1，将 XMP APP1 插在其后 */
    size_t insert_pos = 2u;
    size_t scan = 2u;
    while (scan + 4u <= src_len && src_jpg[scan] == 0xFFu) {
        uint8_t m = src_jpg[scan + 1u];
        if (m == 0xDAu || m == 0xD9u) break;
        size_t seg_len = ((size_t)src_jpg[scan + 2u] << 8) | (size_t)src_jpg[scan + 3u];
        if (seg_len < 2u || scan + 2u + seg_len > src_len) break;
        if (m == 0xE0u) {
            insert_pos = scan + 2u + seg_len;
        } else if (m == 0xE1u && seg_len >= 8u &&
                   memcmp(src_jpg + scan + 4u, "Exif\0\0", 6u) == 0) {
            insert_pos = scan + 2u + seg_len;
            break;
        } else {
            break;
        }
        scan += 2u + seg_len;
    }

    char xmp[1600];
    size_t xmp_len = zvp_live_build_xmp(mp4_size, xmp, sizeof(xmp));
    if (xmp_len == 0u) return -ENOMEM;

    const char *hdr = ZVP_LIVE_XMP_HDR_STR;
    size_t hdr_str_len = strlen(hdr) + 1u; /* 含结尾 '\0' */
    /* 确保 APP1 段总长字段为偶数（避免部分手机相册解析器奇偶对齐异常） */
    if (((hdr_str_len + xmp_len + 2u) & 1u) != 0u && xmp_len + 1u < sizeof(xmp)) {
        xmp[xmp_len++] = ' ';
        xmp[xmp_len] = '\0';
    }
    size_t payload_len = hdr_str_len + xmp_len;
    size_t seg_len_field = payload_len + 2u;
    if (seg_len_field > 0xFFFFu) return -E2BIG;

    size_t total = src_len + 2u + 2u + payload_len;
    uint8_t *buf = (uint8_t *)malloc(total);
    if (!buf) return -ENOMEM;

    size_t p = 0u;
    memcpy(buf + p, src_jpg, insert_pos);
    p += insert_pos;
    buf[p++] = 0xFFu;
    buf[p++] = 0xE1u; /* APP1 */
    buf[p++] = (uint8_t)((seg_len_field >> 8) & 0xFFu);
    buf[p++] = (uint8_t)(seg_len_field & 0xFFu);
    memcpy(buf + p, hdr, hdr_str_len);
    p += hdr_str_len;
    memcpy(buf + p, xmp, xmp_len);
    p += xmp_len;
    memcpy(buf + p, src_jpg + insert_pos, src_len - insert_pos);
    p += (src_len - insert_pos);

    *out_buf = buf;
    *out_len = p;
    return 0;
}

static size_t lp_extract_alnum(const char *stem, char *out, size_t cap)
{
    size_t n = 0u;
    if (!stem || !out || cap == 0u) return 0u;
    for (size_t i = 0u; stem[i] && n + 1u < cap; ++i) {
        char c = stem[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            out[n++] = c;
        }
    }
    out[n] = '\0';
    return n;
}

void zvp_live_make_out_name(const char *stem, char *out_name, size_t cap)
{
    if (!out_name || cap == 0u) return;
    if (!stem || !stem[0]) {
        snprintf(out_name, cap, "LVC0000.JPG");
        return;
    }
    /* FAT32 8.3 短名：
     *   - 短名 (<=6 字符，如默认 C0087) 保持 LV + stem -> LVC0087.JPG
     *   - 长名 (>6 字符，如日期命名 C20270101_0540) 去下划线取末尾 6 位 -> LV010540.JPG
     * 避免日期命名模式下前 6 位长期固定为 C20270 导致每次覆盖。 */
    char clean[32];
    size_t n = 0u;
    for (size_t i = 0u; stem[i] && n + 1u < sizeof(clean); ++i) {
        char c = stem[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
            clean[n++] = c;
        }
    }
    clean[n] = '\0';
    if (n == 0u) {
        snprintf(out_name, cap, "LVC0000.JPG");
        return;
    }
    if (n <= 6u) {
        snprintf(out_name, cap, "LV%s.JPG", clean);
        return;
    }
    char alnum[32];
    size_t an = lp_extract_alnum(stem, alnum, sizeof(alnum));
    if (an == 0u) {
        snprintf(out_name, cap, "LVC0000.JPG");
        return;
    }
    const char *tail = (an > 6u) ? (alnum + an - 6u) : alnum;
    snprintf(out_name, cap, "LV%s.JPG", tail);
}

int zvp_live_resolve_unique_out_name(const char *out_dir, const char *stem,
                                     char *out_name, size_t cap)
{
    if (!out_name || cap == 0u) return -EINVAL;
    zvp_live_make_out_name(stem, out_name, cap);
    if (!out_dir || !out_dir[0]) return 0;

    char probe[160];
    uint64_t ex_sz = 0u;
    snprintf(probe, sizeof(probe), "%s/%s", out_dir, out_name);
    if (zvp_hal_get_sd_file_size(probe, &ex_sz) != 0) {
        return 0;
    }

    /* 发生同名冲突（如跨月同日同序号）：在 8.3 限制内递增 L001xxxx.JPG .. L999xxxx.JPG */
    char alnum[32];
    size_t an = lp_extract_alnum(stem, alnum, sizeof(alnum));
    char tail4[5] = "0000";
    if (an >= 4u) {
        memcpy(tail4, alnum + an - 4u, 4u);
    } else if (an > 0u) {
        memcpy(tail4 + (4u - an), alnum, an);
    }
    tail4[4] = '\0';

    for (unsigned seq = 1u; seq <= 999u; ++seq) {
        char cand[16];
        snprintf(cand, sizeof(cand), "L%03u%s.JPG", seq, tail4);
        snprintf(probe, sizeof(probe), "%s/%s", out_dir, cand);
        if (zvp_hal_get_sd_file_size(probe, &ex_sz) != 0) {
            snprintf(out_name, cap, "%s", cand);
            return 0;
        }
    }
    return -EEXIST;
}

/* ============================================================================
 * 3. 核心封装：读取封面 JPG -> 注入 XMP -> 流式追加 MP4 -> 校验 -> 可选删源 MP4
 * ========================================================================== */

int zvp_live_pack_files(const char *cover_jpg_path,
                        const char *src_mp4_path,
                        const char *parent_dir,
                        const char *out_dir,
                        const char *out_jpg_path,
                        bool remove_src_mp4,
                        bool remove_cover_jpg,
                        uint64_t *out_total_size)
{
    if (out_total_size) *out_total_size = 0u;
    if (!cover_jpg_path || !src_mp4_path || !out_jpg_path) return -EINVAL;

    uint64_t mp4_sz = 0u;
    int rc = zvp_hal_get_sd_file_size(src_mp4_path, &mp4_sz);
    if (rc != 0) return rc;
    if (mp4_sz < 1024u || mp4_sz > ZVP_LIVE_MAX_MP4_BYTES) {
        return -EINVAL;
    }

    uint8_t *jpg_buf = (uint8_t *)malloc(ZVP_LIVE_MAX_JPG_BYTES);
    if (!jpg_buf) return -ENOMEM;
    size_t jpg_len = 0u;
    rc = zvp_hal_read_sd_file(cover_jpg_path, jpg_buf, ZVP_LIVE_MAX_JPG_BYTES, &jpg_len);
    if (rc != 0 || jpg_len < 64u) {
        free(jpg_buf);
        return rc ? rc : -ENOENT;
    }

    uint8_t *hdr_buf = NULL;
    size_t hdr_len = 0u;
    rc = zvp_live_inject_xmp_jpg(jpg_buf, jpg_len, mp4_sz, &hdr_buf, &hdr_len);
    free(jpg_buf);
    if (rc != 0 || !hdr_buf) return rc ? rc : -ENOMEM;

    uint64_t total = 0u;
    rc = zvp_hal_write_motion_photo_sd(parent_dir, out_dir, out_jpg_path,
                                       hdr_buf, hdr_len,
                                       src_mp4_path, mp4_sz, &total);
    free(hdr_buf);
    if (rc != 0) {
        return rc;
    }

    /* Fail-Closed：仅在输出文件大小精确校验通过后才删源 MP4 与无用 THMBNL 缩略图 */
    if (remove_src_mp4) {
        int rrc = zvp_hal_remove_sd_file(src_mp4_path);
        if (rrc != 0) {
            zvp_logf("[live] warn: remove src mp4 failed (%s rc=%d)", src_mp4_path, rrc);
        }
    }
    if (remove_cover_jpg) {
        int trc = zvp_hal_remove_sd_file(cover_jpg_path);
        if (trc != 0) {
            zvp_logf("[live] warn: remove cover thmbnl failed (%s rc=%d)", cover_jpg_path, trc);
        }
    }

    if (out_total_size) *out_total_size = total;
    return 0;
}

/* ============================================================================
 * 4. 开关持久化与后台打包线程
 * ========================================================================== */

static void lp_cfg_load(zvp_live_photo_ctx_t *ctx)
{
    if (ctx->cfg_loaded) return;
    ctx->cfg_loaded = true;
    ctx->dur_preset = 2u; /* 默认 2.0s 自动停录 */
    uint8_t buf[32];
    size_t len = 0u;
    if (zvp_hal_read_file(ZVP_LIVE_CFG_PATH, buf, sizeof(buf) - 1u, &len) == 0 && len > 0u) {
        buf[len] = '\0';
        ctx->enabled = (buf[0] == '1');
        if (len >= 3u && buf[1] == ',' &&
            buf[2] >= (uint8_t)('0' + ZVP_LIVE_DUR_MIN) &&
            buf[2] < (uint8_t)('0' + ZVP_LIVE_DUR_PRESETS)) {
            ctx->dur_preset = (uint8_t)(buf[2] - '0');
        } else {
            ctx->dur_preset = 2u; /* 旧配置 0(手动) 或异常值自动迁移为 2.0s */
        }
    } else {
        ctx->enabled = false;
    }
}

static void lp_cfg_save(const zvp_live_photo_ctx_t *ctx)
{
    char txt[8];
    int n = snprintf(txt, sizeof(txt), "%d,%u\n", ctx->enabled ? 1 : 0, (unsigned)ctx->dur_preset);
    if (n > 0) {
        (void)zvp_hal_atomic_write_file("/tmp", ZVP_LIVE_CFG_PATH, txt, (size_t)n);
    }
}

static void lp_set_toast(zvp_live_photo_ctx_t *ctx, const char *msg)
{
    if (!ctx || !msg) return;
    if (ctx->mu_ready) pthread_mutex_lock(&ctx->mu);
    snprintf(ctx->toast_msg, sizeof(ctx->toast_msg), "%s", msg);
    ctx->toast_ready = true;
    if (ctx->mu_ready) pthread_mutex_unlock(&ctx->mu);
}

static void *lp_worker_main(void *arg)
{
    zvp_live_photo_ctx_t *ctx = (zvp_live_photo_ctx_t *)arg;
    char stem[32];
    char dir[64];
    uint32_t dur_ms = 0u;

    pthread_mutex_lock(&ctx->mu);
    snprintf(stem, sizeof(stem), "%s", ctx->job_stem);
    snprintf(dir, sizeof(dir), "%s", ctx->job_dir);
    dur_ms = ctx->job_dur_ms;
    ctx->job_pending = false;
    pthread_mutex_unlock(&ctx->mu);

    char drv = 'A';
    if (dir[0] >= 'A' && dir[0] <= 'Z') drv = dir[0];
    else if (dir[0] >= 'a' && dir[0] <= 'z') drv = (char)(dir[0] - 'a' + 'A');

    char src_mp4[128];
    char cover_jpg[128];
    char parent_dir[32];
    char out_dir[32];
    char out_name[32];
    char out_path[128];

    snprintf(src_mp4, sizeof(src_mp4), "%c:/PRIVATE/M4ROOT/CLIP/%s.MP4", drv, stem);
    snprintf(cover_jpg, sizeof(cover_jpg), "%c:/PRIVATE/M4ROOT/THMBNL/%sT01.JPG", drv, stem);
    snprintf(parent_dir, sizeof(parent_dir), "%c:/ZVP", drv);
    snprintf(out_dir, sizeof(out_dir), "%c:/ZVP/LIVE", drv);
    char base_name[32];
    zvp_live_make_out_name(stem, base_name, sizeof(base_name));
    int u_rc = zvp_live_resolve_unique_out_name(out_dir, stem, out_name, sizeof(out_name));
    if (u_rc == 0 && strcmp(out_name, base_name) != 0) {
        zvp_logf("[live] name collision (%s exists), using %s", base_name, out_name);
    } else if (u_rc != 0) {
        zvp_logf("[live] warn: no unique filename for stem=%s, fallback %s", stem, out_name);
    }
    snprintf(out_path, sizeof(out_path), "%s/%s", out_dir, out_name);

    /* 等待原厂把 MP4 封尾与 THMBNL 写完（最多等 2.5 秒，每 250ms 探测一次） */
    int rc = -ENOENT;
    uint64_t total = 0u;
    for (int attempt = 0; attempt < 10; ++attempt) {
        usleep(250000u);
        uint64_t sz1 = 0u, sz2 = 0u;
        if (zvp_hal_get_sd_file_size(src_mp4, &sz1) != 0 || sz1 < 1024u) {
            continue;
        }
        if (zvp_hal_get_sd_file_size(cover_jpg, &sz2) != 0 || sz2 < 64u) {
            continue;
        }
        /* 保留原 MP4、缩略图与 XML，避免未更新 AVF_INFO 导致回放出现“无法显示”，同时支持机内直接观看原视频 */
        rc = zvp_live_pack_files(cover_jpg, src_mp4, parent_dir, out_dir, out_path,
                                 false /* remove_src_mp4 */, false /* remove_cover_jpg */, &total);
        if (rc == 0) break;
    }

    char msg[96];
    if (rc == 0) {
        pthread_mutex_lock(&ctx->mu);
        ctx->created_count++;
        snprintf(ctx->last_output, sizeof(ctx->last_output), "%s", out_name);
        pthread_mutex_unlock(&ctx->mu);
        zvp_logf("[live] packed %s (%llu B, dur=%ums) src kept",
                 out_path, (unsigned long long)total, (unsigned)dur_ms);
        snprintf(msg, sizeof(msg), "实况已生成 %s", out_name);
    } else {
        pthread_mutex_lock(&ctx->mu);
        ctx->failed_count++;
        pthread_mutex_unlock(&ctx->mu);
        zvp_logf("[live] pack failed stem=%s dur=%ums rc=%d (src kept)",
                 stem, (unsigned)dur_ms, rc);
        snprintf(msg, sizeof(msg), "实况封装失败 rc=%d（已保留原视频）", rc);
    }
    lp_set_toast(ctx, msg);

    pthread_mutex_lock(&ctx->mu);
    ctx->worker_running = false;
    pthread_mutex_unlock(&ctx->mu);
    return NULL;
}

static void lp_join_if_idle(zvp_live_photo_ctx_t *ctx)
{
    if (!ctx || !ctx->mu_ready) return;
    pthread_mutex_lock(&ctx->mu);
    bool running = ctx->worker_running;
    pthread_t th = ctx->worker;
    pthread_mutex_unlock(&ctx->mu);
    if (!running && th) {
        (void)pthread_join(th, NULL);
        ctx->worker = (pthread_t)0;
    }
}

int zvp_live_photo_init(zvp_live_photo_ctx_t *ctx)
{
    if (!ctx) return -1;
    memset(ctx, 0, sizeof(*ctx));
    if (pthread_mutex_init(&ctx->mu, NULL) == 0) {
        ctx->mu_ready = true;
    }
    lp_cfg_load(ctx);
    return 0;
}

void zvp_live_photo_shutdown(zvp_live_photo_ctx_t *ctx)
{
    if (!ctx) return;
    if (ctx->mu_ready && ctx->worker) {
        (void)pthread_join(ctx->worker, NULL);
        ctx->worker = (pthread_t)0;
    }
    if (ctx->mu_ready) {
        pthread_mutex_destroy(&ctx->mu);
        ctx->mu_ready = false;
    }
}

void zvp_live_photo_set_enabled(zvp_live_photo_ctx_t *ctx, bool enabled)
{
    if (!ctx) return;
    lp_cfg_load(ctx);
    if (ctx->enabled == enabled) return;

#if !defined(ZVP_HOST_TEST) && ZVP_FEAT_HIRES
    if (enabled) {
        /* 与 OpenGate 一致：开启实况前自动将原厂录制规格切换至 XAVC S HD 30P */
        zvp_runtime_t *rt = zvp_runtime_get();
        bool owned_by_other = rt &&
                              (zvp_hires_required_movie_spec((uint8_t)rt->hires.mode,
                                                             (uint8_t)rt->opengate.mode) != ZVP_MOVIE_SPEC_STOCK);
        int mrc = zvp_bridge_sync_movie_rec_preset(ZVP_MOVIE_SPEC_HD_30P);
        ctx->hd_sync_rc = mrc;
        if (mrc != 0) {
            zvp_logf("[live] enable blocked: HD sync rc=%d", mrc);
            return;
        }
        ctx->hd_owned = !owned_by_other;
        ctx->hd_sync_done = true;
    } else if (ctx->hd_owned) {
        zvp_runtime_t *rt = zvp_runtime_get();
        bool other_needs = rt &&
                           (zvp_hires_required_movie_spec((uint8_t)rt->hires.mode,
                                                          (uint8_t)rt->opengate.mode) != ZVP_MOVIE_SPEC_STOCK);
        if (!other_needs) {
            int rrc = zvp_bridge_restore_movie_rec_snapshot();
            zvp_logf("[live] restore movie spec on disable rc=%d", rrc);
        }
        ctx->hd_owned = false;
        ctx->hd_sync_rc = 0;
    }
#endif

    ctx->enabled = enabled;
    ctx->wait_clip = false;
    lp_cfg_save(ctx);
    zvp_logf("[live] enabled=%d preset=%s(%ums) hd_owned=%d", enabled ? 1 : 0,
             zvp_live_preset_label(ctx->dur_preset), (unsigned)zvp_live_preset_ms(ctx->dur_preset),
             ctx->hd_owned ? 1 : 0);
}

bool zvp_live_photo_toggle(zvp_live_photo_ctx_t *ctx)
{
    if (!ctx) return false;
    lp_cfg_load(ctx);
    zvp_live_photo_set_enabled(ctx, !ctx->enabled);
    return ctx->enabled;
}

void zvp_live_photo_set_preset(zvp_live_photo_ctx_t *ctx, uint8_t preset)
{
    if (!ctx) return;
    lp_cfg_load(ctx);
    if (preset < ZVP_LIVE_DUR_MIN || preset >= ZVP_LIVE_DUR_PRESETS) preset = 2u;
    if (ctx->dur_preset == preset) return;
    ctx->dur_preset = preset;
    lp_cfg_save(ctx);
    zvp_logf("[live] preset=%s(%ums)",
             zvp_live_preset_label(ctx->dur_preset), (unsigned)zvp_live_preset_ms(ctx->dur_preset));
}

uint8_t zvp_live_photo_cycle_preset(zvp_live_photo_ctx_t *ctx)
{
    if (!ctx) return 2u;
    lp_cfg_load(ctx);
    uint8_t next = (uint8_t)(ctx->dur_preset + 1u);
    if (next < ZVP_LIVE_DUR_MIN || next >= ZVP_LIVE_DUR_PRESETS) next = ZVP_LIVE_DUR_MIN;
    zvp_live_photo_set_preset(ctx, next);
    return ctx->dur_preset;
}

bool zvp_live_photo_tick(zvp_live_photo_ctx_t *ctx, uint64_t now_ms,
                         char *out_toast, size_t toast_cap)
{
    if (!ctx) return false;
    if (out_toast && toast_cap) out_toast[0] = '\0';

    bool has_toast = false;
    if (ctx->mu_ready) {
        pthread_mutex_lock(&ctx->mu);
        if (ctx->toast_ready) {
            if (out_toast && toast_cap) {
                snprintf(out_toast, toast_cap, "%s", ctx->toast_msg);
            }
            ctx->toast_ready = false;
            has_toast = true;
        }
        pthread_mutex_unlock(&ctx->mu);
    }

    uint64_t poll_ms = (ctx->enabled && ctx->prev_recording) ? 60u : 150u;
    if (ctx->last_poll_ms != 0u && now_ms < ctx->last_poll_ms + poll_ms) {
        return has_toast;
    }
    ctx->last_poll_ms = now_ms;
    lp_join_if_idle(ctx);

    bool rec = lp_read_recording();

#if !defined(ZVP_HOST_TEST) && ZVP_FEAT_HIRES
    /* 若开机时已开启实况，guard_cleared 后自动同步原厂视频规格到 HD */
    if (ctx->enabled && !ctx->hd_sync_done && !rec) {
        zvp_runtime_t *rt = zvp_runtime_get();
        if (rt && rt->guard_cleared) {
            bool owned_by_other = (zvp_hires_required_movie_spec((uint8_t)rt->hires.mode,
                                                                 (uint8_t)rt->opengate.mode) != ZVP_MOVIE_SPEC_STOCK);
            int mrc = zvp_bridge_sync_movie_rec_preset(ZVP_MOVIE_SPEC_HD_30P);
            ctx->hd_sync_rc = mrc;
            ctx->hd_sync_done = true;
            if (mrc == 0 && !owned_by_other) {
                ctx->hd_owned = true;
            }
            zvp_logf("[live] boot HD sync rc=%d owned=%d", mrc, ctx->hd_owned ? 1 : 0);
        }
    }
#endif

    /* 首次空闲时建立 M4ROOT/CLIP 基线 */
    if (ctx->enabled && !ctx->baseline.initialized && !rec && !ctx->wait_clip) {
#if !defined(ZVP_HOST_TEST)
        zvp_runtime_t *rt = zvp_runtime_get();
        if (rt && rt->guard_cleared) {
            uint32_t total = 0u;
            int brc = zvp_hal_scan_m4root_clips(&ctx->baseline, NULL, 0u, NULL, 0u, &total);
            zvp_logf("[live] baseline ready rc=%d clips=%u max=%s",
                     brc, (unsigned)total,
                     ctx->baseline.max_stem[0] ? ctx->baseline.max_stem : "-");
        }
#else
        uint32_t total = 0u;
        (void)zvp_hal_scan_m4root_clips(&ctx->baseline, NULL, 0u, NULL, 0u, &total);
#endif
    }

    /* 上升沿：记录录像开始时间戳、重置自动停录状态并清空旧槽 */
    if (rec && !ctx->prev_recording) {
        ctx->rec_start_ms = now_ms;
        ctx->auto_stop_phase = 0u;
        ctx->auto_stop_press_ms = 0u;
        ctx->wait_clip = false;
        ctx->clip_stem[0] = '\0';
        ctx->clip_dir[0] = '\0';
        ctx->wait_tries = 0u;
        (void)zvp_live_photo_take_clip_path(ctx->clip_stem, sizeof(ctx->clip_stem),
                                            ctx->clip_dir, sizeof(ctx->clip_dir));
        ctx->prev_recording = true;
        return has_toast;
    }

    /* 录像进行中：若已设定自动停录时长，到点两段式注入 MOVIE press/release（非阻塞、防重入） */
    if (rec && ctx->prev_recording && ctx->enabled) {
        uint32_t target_ms = zvp_live_preset_ms(ctx->dur_preset);
        uint64_t elapsed = (now_ms >= ctx->rec_start_ms) ? (now_ms - ctx->rec_start_ms) : 0u;
        if (target_ms > 0u && ctx->auto_stop_phase == 0u && elapsed >= (uint64_t)target_ms) {
            int prc = lp_inject_key(ZVP_LIVE_KEY_MOVIE_PRESS);
            ctx->auto_stop_phase = 1u;
            ctx->auto_stop_press_ms = now_ms;
            zvp_logf("[live] auto-stop press elapsed=%llums target=%ums rc=%d",
                     (unsigned long long)elapsed, (unsigned)target_ms, prc);
        } else if (ctx->auto_stop_phase == 1u && now_ms >= ctx->auto_stop_press_ms + 60u) {
            int rrc = lp_inject_key(ZVP_LIVE_KEY_MOVIE_RELEASE);
            ctx->auto_stop_phase = 2u;
            zvp_logf("[live] auto-stop release rc=%d", rrc);
        }
    }

    /* 下降沿：若途中停录了但已发 press 未发 release，立即补发 release 防止卡键 */
    if (!rec && ctx->prev_recording) {
        if (ctx->auto_stop_phase == 1u) {
            int rrc = lp_inject_key(ZVP_LIVE_KEY_MOVIE_RELEASE);
            ctx->auto_stop_phase = 2u;
            zvp_logf("[live] auto-stop release(edge) rc=%d", rrc);
        }
        ctx->prev_recording = false;
        uint64_t dur = (now_ms >= ctx->rec_start_ms) ? (now_ms - ctx->rec_start_ms) : 0u;
        ctx->rec_dur_ms = dur;
        if (!ctx->enabled) {
            return has_toast;
        }
        bool auto_stopped = (ctx->auto_stop_phase != 0u);
        uint32_t target_ms = zvp_live_preset_ms(ctx->dur_preset);
        uint32_t max_dur = (target_ms > 0u) ? (target_ms + ZVP_LIVE_AUTO_PAD_MS) : ZVP_LIVE_MAX_DUR_MS;
        if (!auto_stopped && dur > (uint64_t)max_dur) {
            ctx->skipped_count++;
            zvp_logf("[live] skip clip dur=%llums (> %ums)",
                     (unsigned long long)dur, (unsigned)max_dur);
            if (out_toast && toast_cap) {
                snprintf(out_toast, toast_cap, "录像超过阈值，已跳过实况");
            }
            return true;
        }
        ctx->wait_clip = true;
        ctx->wait_tries = 0u;
    }

    if (!rec && ctx->wait_clip) {
        if (!ctx->enabled) {
            ctx->wait_clip = false;
            return has_toast;
        }
        if (ctx->clip_stem[0] == '\0') {
            if (!zvp_live_photo_take_clip_path(ctx->clip_stem, sizeof(ctx->clip_stem),
                                               ctx->clip_dir, sizeof(ctx->clip_dir))) {
                (void)zvp_hal_scan_m4root_clips(&ctx->baseline,
                                                ctx->clip_stem, sizeof(ctx->clip_stem),
                                                ctx->clip_dir, sizeof(ctx->clip_dir),
                                                NULL);
            }
        }
        if (ctx->clip_stem[0] != '\0') {
            zvp_hal_m4root_baseline_mark(&ctx->baseline, ctx->clip_stem);
            if (ctx->mu_ready && !ctx->worker_running) {
                if (ctx->worker) {
                    (void)pthread_join(ctx->worker, NULL);
                    ctx->worker = (pthread_t)0;
                }
                pthread_mutex_lock(&ctx->mu);
                snprintf(ctx->job_stem, sizeof(ctx->job_stem), "%s", ctx->clip_stem);
                snprintf(ctx->job_dir, sizeof(ctx->job_dir), "%s",
                         ctx->clip_dir[0] ? ctx->clip_dir : "A:/PRIVATE/M4ROOT/CLIP");
                ctx->job_dur_ms = (uint32_t)ctx->rec_dur_ms;
                ctx->job_pending = true;
                ctx->worker_running = true;
                pthread_mutex_unlock(&ctx->mu);
                if (pthread_create(&ctx->worker, NULL, lp_worker_main, ctx) != 0) {
                    pthread_mutex_lock(&ctx->mu);
                    ctx->worker_running = false;
                    ctx->job_pending = false;
                    ctx->failed_count++;
                    pthread_mutex_unlock(&ctx->mu);
                    zvp_logf("[live] pthread_create failed stem=%s", ctx->clip_stem);
                }
                ctx->wait_clip = false;
                return has_toast;
            }
        }
        ctx->wait_tries++;
        if (ctx->wait_tries >= 20u) {
            ctx->failed_count++;
            ctx->wait_clip = false;
            zvp_logf("[live] no new clip found after %u tries", (unsigned)ctx->wait_tries);
        }
    }

    ctx->prev_recording = rec;
    return has_toast;
}

#endif /* ZVP_FEAT_LIVE_PHOTO */
