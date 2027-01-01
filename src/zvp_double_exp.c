#include "zvp_double_exp.h"
#include "zvp_core.h"

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tjpgd.h"

#if defined(__arm__) && !defined(ZVP_HOST_TEST)
#include <sys/syscall.h>
#include <unistd.h>
#else
#include <time.h>
#endif

static uint64_t dexp_mono_us(void)
{
#if defined(__arm__) && !defined(ZVP_HOST_TEST)
    int32_t ts32[2] = { 0, 0 };
    if (syscall(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC */, ts32) == 0) {
        return (uint64_t)(uint32_t)ts32[0] * 1000000ull + (uint64_t)((uint32_t)ts32[1] / 1000u);
    }
    return 0ull;
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)(ts.tv_nsec / 1000L);
    }
    return 0ull;
#endif
}

static inline uint32_t dexp_us_to_ms(uint64_t t0, uint64_t t1)
{
    return (t1 >= t0) ? (uint32_t)((t1 - t0) / 1000ull) : 0u;
}

#if defined(__arm__) && !defined(ZVP_HOST_TEST)
/* 交叉工具链 glibc 2.34 默认把 pthread_create/join 绑定到 GLIBC_2.34；
 * 真机为 glibc 2.11.2，显式固定到 ARM EABI 已有的 GLIBC_2.4 版本节点。 */
__asm__(".symver pthread_create, pthread_create@GLIBC_2.4");
__asm__(".symver pthread_join, pthread_join@GLIBC_2.4");
__asm__(".symver pthread_attr_setstacksize, pthread_attr_setstacksize@GLIBC_2.4");
#endif

/* ============================================================================
 * 1. Fsys_Open 钩子零阻塞路径记录（seqlock 单槽，无锁无 malloc）
 * ========================================================================== */

#define ZVP_DEXP_NOTE_PATH_MAX 256u

typedef struct zvp_dexp_note_slot {
    volatile uint32_t seq;
    char path[ZVP_DEXP_NOTE_PATH_MAX];
} zvp_dexp_note_slot_t;

static zvp_dexp_note_slot_t g_dexp_note;

static bool ascii_ieq_prefix(const char *s, const char *lit, size_t n)
{
    for (size_t i = 0u; i < n; ++i) {
        char a = s[i];
        char b = lit[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) return false;
    }
    return true;
}

static bool dcim_prefix_at(const char *p)
{
    /* 同时接受 Sony PrFILE2 真机反斜杠路径与 POSIX/测试用正斜杠路径 */
    if (!ascii_ieq_prefix(p, "DCIM", 4u)) return false;
    return p[4] == '/' || p[4] == '\\';
}

static bool is_dcim_jpg_path(const char *path)
{
    if (!path || !path[0]) return false;
    size_t n = strlen(path);
    if (n < 9u || n >= ZVP_DEXP_NOTE_PATH_MAX) return false;
    if (!ascii_ieq_prefix(path + n - 4u, ".JPG", 4u)) return false;
    for (size_t i = 0u; i + 5u < n; ++i) {
        if ((path[i] == 'D' || path[i] == 'd') &&
            (i == 0u || path[i - 1u] == '/' || path[i - 1u] == '\\') &&
            dcim_prefix_at(path + i)) {
            return true;
        }
        if ((path[i] == '/' || path[i] == '\\') && dcim_prefix_at(path + i + 1u)) {
            return true;
        }
    }
    return false;
}

void zvp_dexp_note_jpg_write(const char *path, int mode)
{
    /* Fsys_Open mode: bit1 (0x02) = 写；典型 6 = write|create，1/0 = read */
    if (!path || (mode & 2) == 0) return;
    if (!is_dcim_jpg_path(path)) return;
    uint32_t s = __atomic_load_n(&g_dexp_note.seq, __ATOMIC_RELAXED);
    if ((s & 1u) != 0u) return; /* 写者冲突时直接放弃，绝不阻塞钩子 */
    __atomic_store_n(&g_dexp_note.seq, s + 1u, __ATOMIC_RELEASE);
    size_t i = 0u;
    for (; i + 1u < sizeof(g_dexp_note.path) && path[i]; ++i) {
        g_dexp_note.path[i] = path[i];
    }
    g_dexp_note.path[i] = '\0';
    __atomic_store_n(&g_dexp_note.seq, s + 2u, __ATOMIC_RELEASE);
}

bool zvp_dexp_take_noted_jpg(char *out_path, size_t cap)
{
    if (!out_path || cap == 0u) return false;
    for (int tries = 0; tries < 4; ++tries) {
        uint32_t s1 = __atomic_load_n(&g_dexp_note.seq, __ATOMIC_ACQUIRE);
        if ((s1 & 1u) != 0u || s1 == 0u) continue;
        char tmp[ZVP_DEXP_NOTE_PATH_MAX];
        memcpy(tmp, g_dexp_note.path, sizeof(tmp));
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint32_t s2 = __atomic_load_n(&g_dexp_note.seq, __ATOMIC_ACQUIRE);
        if (s1 != s2) continue;
        tmp[sizeof(tmp) - 1u] = '\0';
        snprintf(out_path, cap, "%s", tmp);
        __atomic_store_n(&g_dexp_note.seq, 0u, __ATOMIC_RELEASE);
        return tmp[0] != '\0';
    }
    return false;
}

void zvp_dexp_reset_noted_jpg(void)
{
    __atomic_store_n(&g_dexp_note.seq, 0u, __ATOMIC_RELEASE);
}

/* ============================================================================
 * 2. 配置、名称与离散透明度
 * ========================================================================== */

void zvp_dexp_default_config(zvp_dexp_config_t *cfg)
{
    if (!cfg) return;
    cfg->blend_mode = (uint8_t)ZVP_DEXP_BLEND_SCREEN;
    cfg->ghost_alpha = (uint8_t)ZVP_DEXP_ALPHA_40;
    cfg->quality = (uint8_t)ZVP_DEXP_QUALITY_STANDARD;
    cfg->ghost_alpha_pct = 40u;
}

void zvp_dexp_sanitize_config(zvp_dexp_config_t *cfg)
{
    if (!cfg) return;
    if (cfg->blend_mode >= (uint8_t)ZVP_DEXP_BLEND_COUNT) {
        cfg->blend_mode = (uint8_t)ZVP_DEXP_BLEND_SCREEN;
    }
    if (cfg->ghost_alpha >= (uint8_t)ZVP_DEXP_ALPHA_COUNT) {
        cfg->ghost_alpha = (uint8_t)ZVP_DEXP_ALPHA_40;
    }
    if (cfg->quality >= (uint8_t)ZVP_DEXP_QUALITY_COUNT) {
        cfg->quality = (uint8_t)ZVP_DEXP_QUALITY_STANDARD;
    }
    if (cfg->ghost_alpha_pct > 100u) {
        cfg->ghost_alpha_pct = zvp_dexp_alpha_enum_to_pct((zvp_dexp_alpha_t)cfg->ghost_alpha);
    } else {
        cfg->ghost_alpha = (uint8_t)zvp_dexp_alpha_pct_to_enum(cfg->ghost_alpha_pct);
    }
}

void zvp_dexp_set_config(zvp_dexp_ctx_t *ctx, const zvp_dexp_config_t *cfg)
{
    if (!ctx || !cfg) return;
    ctx->cfg = *cfg;
    zvp_dexp_sanitize_config(&ctx->cfg);
}

uint8_t zvp_dexp_alpha_byte(zvp_dexp_alpha_t a)
{
    switch (a) {
    case ZVP_DEXP_ALPHA_OFF: return ZVP_DEXP_ALPHA_OFF_BYTE;
    case ZVP_DEXP_ALPHA_25:  return ZVP_DEXP_ALPHA_25_BYTE;
    case ZVP_DEXP_ALPHA_40:  return ZVP_DEXP_ALPHA_40_BYTE;
    case ZVP_DEXP_ALPHA_60:  return ZVP_DEXP_ALPHA_60_BYTE;
    default:                 return ZVP_DEXP_ALPHA_40_BYTE;
    }
}

uint8_t zvp_dexp_alpha_pct_byte(uint8_t pct)
{
    if (pct > 100u) pct = 100u;
    return (uint8_t)(((uint32_t)pct * 255u + 50u) / 100u);
}

uint8_t zvp_dexp_alpha_enum_to_pct(zvp_dexp_alpha_t a)
{
    switch (a) {
    case ZVP_DEXP_ALPHA_OFF: return 0u;
    case ZVP_DEXP_ALPHA_25:  return 25u;
    case ZVP_DEXP_ALPHA_60:  return 60u;
    case ZVP_DEXP_ALPHA_40:
    default:                 return 40u;
    }
}

zvp_dexp_alpha_t zvp_dexp_alpha_pct_to_enum(uint8_t pct)
{
    if (pct == 0u) return ZVP_DEXP_ALPHA_OFF;
    if (pct <= 32u) return ZVP_DEXP_ALPHA_25;
    if (pct <= 50u) return ZVP_DEXP_ALPHA_40;
    return ZVP_DEXP_ALPHA_60;
}

const char *zvp_dexp_state_name(zvp_dexp_state_t st)
{
    switch (st) {
    case ZVP_DEXP_IDLE:         return "IDLE";
    case ZVP_DEXP_ARMED_1:      return "ARMED_1";
    case ZVP_DEXP_DECODE_GHOST: return "DECODE_GHOST";
    case ZVP_DEXP_ARMED_2:      return "ARMED_2";
    case ZVP_DEXP_BLENDING:     return "BLENDING";
    default:                    return "UNKNOWN";
    }
}

const char *zvp_dexp_err_name(zvp_dexp_err_t err)
{
    switch (err) {
    case ZVP_DEXP_ERR_NONE:            return "NONE";
    case ZVP_DEXP_ERR_IN_PLAYBACK:     return "IN_PLAYBACK";
    case ZVP_DEXP_ERR_RECORDING:       return "RECORDING";
    case ZVP_DEXP_ERR_FB_RUNNING:      return "FB_RUNNING";
    case ZVP_DEXP_ERR_FBRK_ACTIVE:     return "FBRK_ACTIVE";
    case ZVP_DEXP_ERR_NO_JPG:          return "NO_JPG";
    case ZVP_DEXP_ERR_NO_JPG_SECOND:   return "NO_JPG_SECOND";
    case ZVP_DEXP_ERR_READ_FAILED:     return "READ_FAILED";
    case ZVP_DEXP_ERR_DECODE_FAILED:   return "DECODE_FAILED";
    case ZVP_DEXP_ERR_ALLOC_FAILED:    return "ALLOC_FAILED";
    case ZVP_DEXP_ERR_ENCODE_FAILED:   return "ENCODE_FAILED";
    case ZVP_DEXP_ERR_WRITE_FAILED:    return "WRITE_FAILED";
    case ZVP_DEXP_ERR_CANCELED:        return "CANCELED";
    case ZVP_DEXP_ERR_PLAYBACK_ENTER:  return "PLAYBACK_ENTER";
    case ZVP_DEXP_ERR_BUSY:            return "BUSY";
    case ZVP_DEXP_ERR_POSE_ACTIVE:     return "POSE_ACTIVE";
    default:                           return "UNKNOWN";
    }
}

const char *zvp_dexp_blend_name(zvp_dexp_blend_t mode)
{
    switch (mode) {
    case ZVP_DEXP_BLEND_SCREEN:   return "Screen";
    case ZVP_DEXP_BLEND_LIGHTEN:  return "Lighten";
    case ZVP_DEXP_BLEND_AVERAGE:  return "Average";
    case ZVP_DEXP_BLEND_WEIGHTED: return "Weighted";
    case ZVP_DEXP_BLEND_MULTIPLY: return "Multiply";
    default:                      return "Screen";
    }
}

const char *zvp_dexp_alpha_name(zvp_dexp_alpha_t a)
{
    switch (a) {
    case ZVP_DEXP_ALPHA_OFF: return "Off";
    case ZVP_DEXP_ALPHA_25:  return "25%";
    case ZVP_DEXP_ALPHA_40:  return "40%";
    case ZVP_DEXP_ALPHA_60:  return "60%";
    default:                 return "40%";
    }
}

const char *zvp_dexp_quality_name(zvp_dexp_quality_t q)
{
    switch (q) {
    case ZVP_DEXP_QUALITY_STANDARD: return "Standard";
    case ZVP_DEXP_QUALITY_HD:       return "HD";
    default:                        return "Standard";
    }
}

/* ============================================================================
 * 3. 5 种纯整数混合算法与最近邻对齐
 * ========================================================================== */

uint8_t zvp_dexp_blend_channel(uint8_t a, uint8_t b, zvp_dexp_blend_t mode)
{
    switch (mode) {
    case ZVP_DEXP_BLEND_LIGHTEN:
        return (a > b) ? a : b;
    case ZVP_DEXP_BLEND_AVERAGE:
        return (uint8_t)(((uint32_t)a + (uint32_t)b + 1u) >> 1);
    case ZVP_DEXP_BLEND_WEIGHTED:
        return (uint8_t)(((uint32_t)a * 166u + (uint32_t)b * 90u + 128u) >> 8);
    case ZVP_DEXP_BLEND_MULTIPLY:
        return (uint8_t)((((uint32_t)a * (uint32_t)b + 128u) * 257u) >> 16);
    case ZVP_DEXP_BLEND_SCREEN:
    default: {
        uint32_t inv_a = 255u - (uint32_t)a;
        uint32_t inv_b = 255u - (uint32_t)b;
        return (uint8_t)(255u - (((inv_a * inv_b + 128u) * 257u) >> 16));
    }
    }
}

/* 将 switch(mode) 提升到像素循环外侧，避免 Cortex-A5 在每通道做数百万次分支预测 */
static void dexp_blend_span_rgb(uint8_t *dst, const uint8_t *src,
                                size_t nbytes, zvp_dexp_blend_t mode)
{
    switch (mode) {
    case ZVP_DEXP_BLEND_LIGHTEN:
        for (size_t i = 0u; i < nbytes; ++i) {
            if (src[i] > dst[i]) dst[i] = src[i];
        }
        break;
    case ZVP_DEXP_BLEND_AVERAGE:
        for (size_t i = 0u; i < nbytes; ++i) {
            dst[i] = (uint8_t)(((uint32_t)dst[i] + (uint32_t)src[i] + 1u) >> 1);
        }
        break;
    case ZVP_DEXP_BLEND_WEIGHTED:
        for (size_t i = 0u; i < nbytes; ++i) {
            dst[i] = (uint8_t)(((uint32_t)dst[i] * 166u + (uint32_t)src[i] * 90u + 128u) >> 8);
        }
        break;
    case ZVP_DEXP_BLEND_MULTIPLY:
        for (size_t i = 0u; i < nbytes; ++i) {
            dst[i] = (uint8_t)((((uint32_t)dst[i] * (uint32_t)src[i] + 128u) * 257u) >> 16);
        }
        break;
    case ZVP_DEXP_BLEND_SCREEN:
    default:
        for (size_t i = 0u; i < nbytes; ++i) {
            uint32_t ia = 255u - (uint32_t)dst[i];
            uint32_t ib = 255u - (uint32_t)src[i];
            dst[i] = (uint8_t)(255u - (((ia * ib + 128u) * 257u) >> 16));
        }
        break;
    }
}

/* 跨尺寸/跨画幅双线性行重采样（Q8 定点权重），消除锯齿 */
static void dexp_resample_row_bilinear(const uint8_t *src, int sw, int sh,
                                       int dst_y, int dh,
                                       uint8_t *out_row, int dw)
{
    uint32_t fy = (sh > 1 && dh > 1)
                      ? (uint32_t)(((uint64_t)(uint32_t)dst_y * (uint64_t)(uint32_t)(sh - 1) << 8) /
                                   (uint64_t)(uint32_t)(dh - 1))
                      : 0u;
    int y0 = (int)(fy >> 8);
    int y1 = (y0 + 1 < sh) ? (y0 + 1) : (sh - 1);
    uint32_t wy = fy & 0xFFu;
    uint32_t iwy = 256u - wy;
    const uint8_t *r0 = src + (size_t)y0 * (size_t)sw * 3u;
    const uint8_t *r1 = src + (size_t)y1 * (size_t)sw * 3u;

    for (int dx = 0; dx < dw; ++dx) {
        uint32_t fx = (sw > 1 && dw > 1)
                          ? (uint32_t)(((uint64_t)(uint32_t)dx * (uint64_t)(uint32_t)(sw - 1) << 8) /
                                       (uint64_t)(uint32_t)(dw - 1))
                          : 0u;
        int x0 = (int)(fx >> 8);
        int x1 = (x0 + 1 < sw) ? (x0 + 1) : (sw - 1);
        uint32_t wx = fx & 0xFFu;
        uint32_t iwx = 256u - wx;
        const uint8_t *p00 = r0 + (size_t)x0 * 3u;
        const uint8_t *p10 = r0 + (size_t)x1 * 3u;
        const uint8_t *p01 = r1 + (size_t)x0 * 3u;
        const uint8_t *p11 = r1 + (size_t)x1 * 3u;
        uint8_t *op = out_row + (size_t)dx * 3u;
        for (int c = 0; c < 3; ++c) {
            uint32_t top = (uint32_t)p00[c] * iwx + (uint32_t)p10[c] * wx;
            uint32_t bot = (uint32_t)p01[c] * iwx + (uint32_t)p11[c] * wx;
            op[c] = (uint8_t)((top * iwy + bot * wy + 32768u) >> 16);
        }
    }
}

typedef struct dexp_rgb_blend_job {
    uint8_t *dst;
    const uint8_t *src;
    size_t nbytes;
    zvp_dexp_blend_t mode;
} dexp_rgb_blend_job_t;

static void *dexp_rgb_blend_worker(void *arg)
{
    dexp_rgb_blend_job_t *j = (dexp_rgb_blend_job_t *)arg;
    dexp_blend_span_rgb(j->dst, j->src, j->nbytes, j->mode);
    return NULL;
}

void zvp_dexp_blend_inplace(uint8_t *a, int aw, int ah,
                            const uint8_t *b, int bw, int bh,
                            zvp_dexp_blend_t mode)
{
    if (!a || !b || aw <= 0 || ah <= 0 || bw <= 0 || bh <= 0) return;
    if (mode >= ZVP_DEXP_BLEND_COUNT) mode = ZVP_DEXP_BLEND_SCREEN;
    if (aw == bw && ah == bh) {
        size_t total_px = (size_t)aw * (size_t)ah;
        size_t total_bytes = total_px * 3u;
        if (total_px >= 262144u) {
            dexp_rgb_blend_job_t jobs[4];
            pthread_t tids[3];
            bool spawned[3] = { false, false, false };
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            (void)pthread_attr_setstacksize(&attr, 65536u);
            for (int i = 0; i < 4; ++i) {
                size_t p0 = (total_px * (size_t)i) / 4u;
                size_t p1 = (total_px * (size_t)(i + 1)) / 4u;
                jobs[i].dst = a + p0 * 3u;
                jobs[i].src = b + p0 * 3u;
                jobs[i].nbytes = (p1 - p0) * 3u;
                jobs[i].mode = mode;
            }
            for (int i = 1; i < 4; ++i) {
                if (pthread_create(&tids[i - 1], &attr, dexp_rgb_blend_worker, &jobs[i]) == 0) {
                    spawned[i - 1] = true;
                } else {
                    (void)dexp_rgb_blend_worker(&jobs[i]);
                }
            }
            pthread_attr_destroy(&attr);
            (void)dexp_rgb_blend_worker(&jobs[0]);
            for (int i = 1; i < 4; ++i) {
                if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
            }
            return;
        }
        dexp_blend_span_rgb(a, b, total_bytes, mode);
        return;
    }
    const size_t aw_s = (size_t)aw;
    const size_t ah_s = (size_t)ah;
    if (aw_s > SIZE_MAX / 3u) return;
    size_t row_bytes = aw_s * 3u;
    if (ah_s > 0u && row_bytes > SIZE_MAX / ah_s) return;

    uint8_t *row_buf = (uint8_t *)malloc(row_bytes);
    if (!row_buf) {
        /* 低内存回退：不分配临时行，按最近邻逐行混合，绝不静默跳过合成 */
        for (int y = 0; y < ah; ++y) {
            int sy = (ah == 1) ? 0
                               : (int)(((int64_t)y * (int64_t)(bh - 1)) / (int64_t)(ah - 1));
            if (sy >= bh) sy = bh - 1;
            dexp_blend_span_rgb(a + (size_t)y * row_bytes,
                                b + (size_t)sy * (size_t)bw * 3u,
                                row_bytes, mode);
        }
        return;
    }
    for (int y = 0; y < ah; ++y) {
        dexp_resample_row_bilinear(b, bw, bh, y, ah, row_buf, aw);
        dexp_blend_span_rgb(a + (size_t)y * row_bytes, row_buf, row_bytes, mode);
    }
    free(row_buf);
}

/* ============================================================================
 * 4. 鬼影缓冲生成（EXIF Orientation 摆正 + 等比居中）
 * ========================================================================== */

static bool exif_orient_swaps(int orientation)
{
    return orientation >= 5 && orientation <= 8;
}

static void orient_inverse(int orientation, int w, int h, int ox, int oy,
                           int *sx, int *sy)
{
    switch (orientation) {
    case 2: *sx = w - 1 - ox; *sy = oy; break;
    case 3: *sx = w - 1 - ox; *sy = h - 1 - oy; break;
    case 4: *sx = ox; *sy = h - 1 - oy; break;
    case 5: *sx = oy; *sy = ox; break;
    case 6: *sx = oy; *sy = h - 1 - ox; break;
    case 7: *sx = w - 1 - oy; *sy = h - 1 - ox; break;
    case 8: *sx = w - 1 - oy; *sy = ox; break;
    case 1:
    default: *sx = ox; *sy = oy; break;
    }
}

int zvp_dexp_build_ghost_argb(const uint8_t *rgb, int w, int h,
                              int orientation, uint8_t alpha,
                              uint32_t *out_argb, int gw, int gh)
{
    if (!out_argb || gw <= 0 || gh <= 0) return -EINVAL;
    memset(out_argb, 0, (size_t)gw * (size_t)gh * sizeof(uint32_t));
    if (alpha == 0u || !rgb || w <= 0 || h <= 0) return 0;
    if (orientation < 1 || orientation > 8) orientation = 1;

    int ow = exif_orient_swaps(orientation) ? h : w;
    int oh = exif_orient_swaps(orientation) ? w : h;
    if (ow <= 0 || oh <= 0) return -EINVAL;

    int dw, dh;
    if ((int64_t)ow * gh > (int64_t)oh * gw) {
        dw = gw;
        dh = (int)(((int64_t)oh * gw) / ow);
    } else {
        dh = gh;
        dw = (int)(((int64_t)ow * gh) / oh);
    }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    if (dw > gw) dw = gw;
    if (dh > gh) dh = gh;
    int off_x = (gw - dw) / 2;
    int off_y = (gh - dh) / 2;

    for (int dy = 0; dy < dh; ++dy) {
        int oy = (int)(((int64_t)dy * oh) / dh);
        if (oy >= oh) oy = oh - 1;
        uint32_t *row = out_argb + (size_t)(off_y + dy) * (size_t)gw;
        for (int dx = 0; dx < dw; ++dx) {
            int ox = (int)(((int64_t)dx * ow) / dw);
            if (ox >= ow) ox = ow - 1;
            int sx, sy;
            orient_inverse(orientation, w, h, ox, oy, &sx, &sy);
            if (sx < 0) sx = 0;
            if (sx >= w) sx = w - 1;
            if (sy < 0) sy = 0;
            if (sy >= h) sy = h - 1;
            const uint8_t *p = rgb + ((size_t)sy * (size_t)w + (size_t)sx) * 3u;
            row[off_x + dx] = ((uint32_t)alpha << 24) |
                              ((uint32_t)p[0] << 16) |
                              ((uint32_t)p[1] << 8) |
                              (uint32_t)p[2];
        }
    }
    return 0;
}

static inline uint16_t pack_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)((((uint16_t)r & 0xF8u) << 8) |
                      (((uint16_t)g & 0xFCu) << 3) |
                      ((uint16_t)b >> 3));
}

static void calc_fit_rect(int ow, int oh, int max_w, int max_h,
                          int *out_dw, int *out_dh, int *out_ox, int *out_oy)
{
    int dw, dh;
    if ((int64_t)ow * max_h > (int64_t)oh * max_w) {
        dw = max_w;
        dh = (int)(((int64_t)oh * max_w) / ow);
    } else {
        dh = max_h;
        dw = (int)(((int64_t)ow * max_h) / oh);
    }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    if (dw > max_w) dw = max_w;
    if (dh > max_h) dh = max_h;
    *out_dw = dw;
    *out_dh = dh;
    *out_ox = (max_w - dw) / 2;
    *out_oy = (max_h - dh) / 2;
}

int zvp_dexp_build_ghost_rgb565(const uint8_t *rgb, int w, int h,
                                int orientation, int max_w, int max_h,
                                uint16_t *out_rgb565,
                                int *out_dw, int *out_dh,
                                int *out_ox, int *out_oy)
{
    if (!rgb || !out_rgb565 || w <= 0 || h <= 0 || max_w <= 0 || max_h <= 0) return -EINVAL;
    if (orientation < 1 || orientation > 8) orientation = 1;

    int ow = exif_orient_swaps(orientation) ? h : w;
    int oh = exif_orient_swaps(orientation) ? w : h;
    if (ow <= 0 || oh <= 0) return -EINVAL;

    int dw = 0, dh = 0, off_x = 0, off_y = 0;
    calc_fit_rect(ow, oh, max_w, max_h, &dw, &dh, &off_x, &off_y);

    for (int dy = 0; dy < dh; ++dy) {
        int oy = (int)(((int64_t)dy * oh) / dh);
        if (oy >= oh) oy = oh - 1;
        uint16_t *row = out_rgb565 + (size_t)dy * (size_t)dw;
        for (int dx = 0; dx < dw; ++dx) {
            int ox = (int)(((int64_t)dx * ow) / dw);
            if (ox >= ow) ox = ow - 1;
            int sx, sy;
            orient_inverse(orientation, w, h, ox, oy, &sx, &sy);
            if (sx < 0) sx = 0;
            if (sx >= w) sx = w - 1;
            if (sy < 0) sy = 0;
            if (sy >= h) sy = h - 1;
            const uint8_t *p = rgb + ((size_t)sy * (size_t)w + (size_t)sx) * 3u;
            row[dx] = pack_rgb565(p[0], p[1], p[2]);
        }
    }
    if (out_dw) *out_dw = dw;
    if (out_dh) *out_dh = dh;
    if (out_ox) *out_ox = off_x;
    if (out_oy) *out_oy = off_y;
    return 0;
}

/* ============================================================================
 * 5. EXIF/TIFF 解析与改写
 * ========================================================================== */

static uint16_t rd16e(const uint8_t *p, bool le)
{
    return le ? (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8))
              : (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t rd32e(const uint8_t *p, bool le)
{
    if (le) {
        return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
               ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    }
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void wr16e(uint8_t *p, uint16_t v, bool le)
{
    if (le) {
        p[0] = (uint8_t)(v & 0xFFu);
        p[1] = (uint8_t)(v >> 8);
    } else {
        p[0] = (uint8_t)(v >> 8);
        p[1] = (uint8_t)(v & 0xFFu);
    }
}

static void wr32e(uint8_t *p, uint32_t v, bool le)
{
    if (le) {
        p[0] = (uint8_t)(v & 0xFFu);
        p[1] = (uint8_t)((v >> 8) & 0xFFu);
        p[2] = (uint8_t)((v >> 16) & 0xFFu);
        p[3] = (uint8_t)((v >> 24) & 0xFFu);
    } else {
        p[0] = (uint8_t)((v >> 24) & 0xFFu);
        p[1] = (uint8_t)((v >> 16) & 0xFFu);
        p[2] = (uint8_t)((v >> 8) & 0xFFu);
        p[3] = (uint8_t)(v & 0xFFu);
    }
}

typedef struct tiff_ctx {
    uint8_t *buf;       /* 指向 TIFF 头 (payload + 6) */
    size_t   cap;       /* buf 可用字节 */
    size_t   len;       /* 当前有效 TIFF 长度 */
    bool     le;
} tiff_ctx_t;

static bool tiff_valid(const uint8_t *tiff, size_t len, bool *out_le)
{
    if (!tiff || len < 8u) return false;
    if (tiff[0] == 'I' && tiff[1] == 'I') {
        *out_le = true;
    } else if (tiff[0] == 'M' && tiff[1] == 'M') {
        *out_le = false;
    } else {
        return false;
    }
    if (rd16e(tiff + 2, *out_le) != 42u) return false;
    return true;
}

typedef struct tiff_ifd {
    size_t   abs;     /* IFD 起始绝对偏移（相对 payload） */
    uint16_t count;
    size_t   entries; /* 第一条目绝对偏移 */
} tiff_ifd_t;

static bool tiff_read_ifd(const uint8_t *payload, size_t len, bool le,
                          size_t payload_off, tiff_ifd_t *out)
{
    if (!payload || !out || payload_off + 2u > len) return false;
    uint16_t n = rd16e(payload + payload_off, le);
    size_t need = payload_off + 2u + (size_t)n * 12u + 4u;
    if (need > len) return false;
    out->abs = payload_off;
    out->count = n;
    out->entries = payload_off + 2u;
    return true;
}

static bool tiff_find_tag(const uint8_t *payload, size_t len, bool le,
                          const tiff_ifd_t *ifd, uint16_t tag, size_t *out_entry)
{
    (void)len;
    for (uint16_t i = 0; i < ifd->count; ++i) {
        size_t e = ifd->entries + (size_t)i * 12u;
        if (rd16e(payload + e, le) == tag) {
            if (out_entry) *out_entry = e;
            return true;
        }
    }
    return false;
}

static void tiff_entry_set_u32(uint8_t *entry, bool le, uint32_t val)
{
    uint16_t type = rd16e(entry + 2u, le);
    uint32_t count = rd32e(entry + 4u, le);
    if (count != 1u) {
        wr32e(entry + 4u, 1u, le);
    }
    if (type == 3u && val <= 0xFFFFu) {
        wr16e(entry + 8u, (uint16_t)val, le);
        wr16e(entry + 10u, 0u, le);
    } else {
        wr16e(entry + 2u, 4u, le); /* LONG */
        wr32e(entry + 8u, val, le);
    }
}

static bool tiff_entry_u32(const uint8_t *entry, bool le, uint32_t *out)
{
    uint16_t type = rd16e(entry + 2u, le);
    uint32_t count = rd32e(entry + 4u, le);
    if (count < 1u) return false;
    if (type == 3u) {
        *out = rd16e(entry + 8u, le);
        return true;
    }
    if (type == 4u) {
        *out = rd32e(entry + 8u, le);
        return true;
    }
    return false;
}

static bool tiff_read_ascii(const uint8_t *payload, size_t len, bool le,
                            const uint8_t *entry, char *out, size_t cap)
{
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    uint16_t type = rd16e(entry + 2u, le);
    uint32_t count = rd32e(entry + 4u, le);
    if (type != 2u || count == 0u) return false;
    const uint8_t *src;
    if (count <= 4u) {
        src = entry + 8u;
    } else {
        uint32_t off = rd32e(entry + 8u, le);
        if ((size_t)off + 6u + count > len + 6u) return false;
        if ((size_t)off + 6u + count > len) return false;
        src = payload + 6u + off;
    }
    size_t n = count < cap - 1u ? count : cap - 1u;
    memcpy(out, src, n);
    out[n] = '\0';
    return true;
}

int zvp_dexp_exif_parse_info(const uint8_t *app1_payload, size_t len,
                             zvp_dexp_exif_info_t *out)
{
    if (!out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    if (!app1_payload || len < 14u) return -EINVAL;
    if (memcmp(app1_payload, "Exif\0\0", 6u) != 0) return -EINVAL;
    const uint8_t *tiff = app1_payload + 6u;
    size_t tlen = len - 6u;
    bool le = false;
    if (!tiff_valid(tiff, tlen, &le)) return -EINVAL;
    uint32_t ifd0_rel = rd32e(tiff + 4u, le);
    tiff_ifd_t ifd0;
    if (!tiff_read_ifd(app1_payload, len, le, 6u + (size_t)ifd0_rel, &ifd0)) {
        return -EINVAL;
    }
    size_t e = 0u;
    uint32_t v = 0u;
    if (tiff_find_tag(app1_payload, len, le, &ifd0, 0x0100u, &e) &&
        tiff_entry_u32(app1_payload + e, le, &v)) {
        out->image_width = v;
    }
    if (tiff_find_tag(app1_payload, len, le, &ifd0, 0x0101u, &e) &&
        tiff_entry_u32(app1_payload + e, le, &v)) {
        out->image_length = v;
    }
    if (tiff_find_tag(app1_payload, len, le, &ifd0, 0x0112u, &e)) {
        uint32_t orient = 0u;
        if (tiff_entry_u32(app1_payload + e, le, &orient) && orient >= 1u && orient <= 8u) {
            out->orientation = (uint16_t)orient;
            out->has_orientation = true;
        }
    }
    if (tiff_find_tag(app1_payload, len, le, &ifd0, 0x0131u, &e)) {
        (void)tiff_read_ascii(app1_payload, len, le, app1_payload + e,
                              out->software, sizeof(out->software));
    }
    if (tiff_find_tag(app1_payload, len, le, &ifd0, 0x8769u, &e) &&
        tiff_entry_u32(app1_payload + e, le, &v)) {
        tiff_ifd_t exif_ifd;
        if (tiff_read_ifd(app1_payload, len, le, 6u + (size_t)v, &exif_ifd)) {
            size_t ee = 0u;
            uint32_t dim = 0u;
            if (tiff_find_tag(app1_payload, len, le, &exif_ifd, 0xA002u, &ee) &&
                tiff_entry_u32(app1_payload + ee, le, &dim)) {
                out->pixel_x_dimension = dim;
            }
            if (tiff_find_tag(app1_payload, len, le, &exif_ifd, 0xA003u, &ee) &&
                tiff_entry_u32(app1_payload + ee, le, &dim)) {
                out->pixel_y_dimension = dim;
            }
        }
    }
    return 0;
}

static int build_minimal_exif(uint32_t width, uint32_t height,
                              const char *software, uint8_t **out, size_t *out_len)
{
    size_t sw_len = software ? strlen(software) : 0u;
    /* payload: "Exif\0\0"(6) + TIFF(8) + IFD0(2+5*12+4) + ExifIFD(2+2*12+4) + sw */
    size_t ifd0_off = 8u;
    size_t ifd0_size = 2u + 5u * 12u + 4u;
    size_t exif_off = ifd0_off + ifd0_size;
    size_t exif_size = 2u + 2u * 12u + 4u;
    size_t sw_off = exif_off + exif_size;
    size_t total = 6u + sw_off + sw_len + 1u;
    uint8_t *p = (uint8_t *)calloc(1u, total);
    if (!p) return -ENOMEM;
    memcpy(p, "Exif\0\0", 6u);
    uint8_t *t = p + 6u;
    t[0] = 'I'; t[1] = 'I';
    wr16e(t + 2u, 42u, true);
    wr32e(t + 4u, (uint32_t)ifd0_off, true);
    uint8_t *ifd0 = t + ifd0_off;
    wr16e(ifd0, 5u, true);
    size_t e = 2u;
    /* 0x0100 ImageWidth */
    wr16e(ifd0 + e, 0x0100u, true); wr16e(ifd0 + e + 2u, 4u, true);
    wr32e(ifd0 + e + 4u, 1u, true); wr32e(ifd0 + e + 8u, width, true);
    e += 12u;
    /* 0x0101 ImageLength */
    wr16e(ifd0 + e, 0x0101u, true); wr16e(ifd0 + e + 2u, 4u, true);
    wr32e(ifd0 + e + 4u, 1u, true); wr32e(ifd0 + e + 8u, height, true);
    e += 12u;
    /* 0x0112 Orientation = 1 */
    wr16e(ifd0 + e, 0x0112u, true); wr16e(ifd0 + e + 2u, 3u, true);
    wr32e(ifd0 + e + 4u, 1u, true); wr16e(ifd0 + e + 8u, 1u, true);
    e += 12u;
    /* 0x0131 Software */
    wr16e(ifd0 + e, 0x0131u, true); wr16e(ifd0 + e + 2u, 2u, true);
    wr32e(ifd0 + e + 4u, (uint32_t)(sw_len + 1u), true);
    wr32e(ifd0 + e + 8u, (uint32_t)sw_off, true);
    e += 12u;
    /* 0x8769 ExifIFDPointer */
    wr16e(ifd0 + e, 0x8769u, true); wr16e(ifd0 + e + 2u, 4u, true);
    wr32e(ifd0 + e + 4u, 1u, true); wr32e(ifd0 + e + 8u, (uint32_t)exif_off, true);
    wr32e(ifd0 + 2u + 5u * 12u, 0u, true); /* next IFD = 0 */
    uint8_t *ex = t + exif_off;
    wr16e(ex, 2u, true);
    e = 2u;
    wr16e(ex + e, 0xA002u, true); wr16e(ex + e + 2u, 4u, true);
    wr32e(ex + e + 4u, 1u, true); wr32e(ex + e + 8u, width, true);
    e += 12u;
    wr16e(ex + e, 0xA003u, true); wr16e(ex + e + 2u, 4u, true);
    wr32e(ex + e + 4u, 1u, true); wr32e(ex + e + 8u, height, true);
    wr32e(ex + 2u + 2u * 12u, 0u, true);
    if (software) memcpy(t + sw_off, software, sw_len);
    t[sw_off + sw_len] = '\0';
    *out = p;
    *out_len = total;
    return 0;
}

int zvp_dexp_exif_build_app1(const uint8_t *src_payload, size_t src_len,
                             uint32_t width, uint32_t height,
                             const char *software,
                             uint8_t **out_payload, size_t *out_len)
{
    if (!out_payload || !out_len) return -EINVAL;
    *out_payload = NULL;
    *out_len = 0u;
    if (!software) software = ZVP_DEXP_SOFTWARE_TAG;
    size_t sw_len = strlen(software);

    bool src_ok = false;
    bool le = false;
    if (src_payload && src_len >= 14u && memcmp(src_payload, "Exif\0\0", 6u) == 0 &&
        tiff_valid(src_payload + 6u, src_len - 6u, &le)) {
        uint32_t ifd0_rel = rd32e(src_payload + 6u + 4u, le);
        tiff_ifd_t ifd0;
        if (tiff_read_ifd(src_payload, src_len, le, 6u + (size_t)ifd0_rel, &ifd0)) {
            src_ok = true;
        }
    }
    if (!src_ok) {
        return build_minimal_exif(width, height, software, out_payload, out_len);
    }

    size_t extra = sw_len + 1u + 256u;
    size_t cap = src_len + extra;
    uint8_t *buf = (uint8_t *)calloc(1u, cap);
    if (!buf) return -ENOMEM;
    memcpy(buf, src_payload, src_len);
    size_t len = src_len;
    uint8_t *tiff = buf + 6u;
    size_t tlen = len - 6u;
    uint32_t ifd0_rel = rd32e(tiff + 4u, le);
    tiff_ifd_t ifd0;
    if (!tiff_read_ifd(buf, len, le, 6u + (size_t)ifd0_rel, &ifd0)) {
        free(buf);
        return build_minimal_exif(width, height, software, out_payload, out_len);
    }

    size_t e = 0u;
    uint32_t dummy = 0u;
    if (tiff_find_tag(buf, len, le, &ifd0, 0x0100u, &e)) {
        tiff_entry_set_u32(buf + e, le, width);
    }
    if (tiff_find_tag(buf, len, le, &ifd0, 0x0101u, &e)) {
        tiff_entry_set_u32(buf + e, le, height);
    }
    if (tiff_find_tag(buf, len, le, &ifd0, 0x8769u, &e) &&
        tiff_entry_u32(buf + e, le, &dummy)) {
        tiff_ifd_t exif_ifd;
        if (tiff_read_ifd(buf, len, le, 6u + (size_t)dummy, &exif_ifd)) {
            size_t ee = 0u;
            if (tiff_find_tag(buf, len, le, &exif_ifd, 0xA002u, &ee)) {
                tiff_entry_set_u32(buf + ee, le, width);
            }
            if (tiff_find_tag(buf, len, le, &exif_ifd, 0xA003u, &ee)) {
                tiff_entry_set_u32(buf + ee, le, height);
            }
        }
    }

    /* 追加 Software 字符串到 TIFF 数据尾部，不改动既有绝对偏移 */
    size_t sw_rel = (tlen + 3u) & ~(size_t)3u;
    if (sw_rel < tlen) sw_rel = tlen;
    size_t need_tiff = sw_rel + sw_len + 1u;
    if (6u + need_tiff > cap) {
        free(buf);
        return -ENOSPC;
    }
    if (sw_rel > tlen) memset(tiff + tlen, 0, sw_rel - tlen);
    memcpy(tiff + sw_rel, software, sw_len);
    tiff[sw_rel + sw_len] = '\0';
    len = 6u + need_tiff;

    size_t sw_entry = 0u;
    if (tiff_find_tag(buf, len, le, &ifd0, 0x0131u, &sw_entry)) {
        wr16e(buf + sw_entry + 2u, 2u, le); /* ASCII */
        wr32e(buf + sw_entry + 4u, (uint32_t)(sw_len + 1u), le);
        wr32e(buf + sw_entry + 8u, (uint32_t)sw_rel, le);
    } else {
        /* IFD0 中无 Software：在尾部追加新 IFD0 表并改写头指针 */
        size_t new_ifd_rel = (need_tiff + 3u) & ~(size_t)3u;
        if (new_ifd_rel < need_tiff) new_ifd_rel = need_tiff;
        size_t new_ifd_bytes = 2u + ((size_t)ifd0.count + 1u) * 12u + 4u;
        if (6u + new_ifd_rel + new_ifd_bytes > cap) {
            free(buf);
            return -ENOSPC;
        }
        uint8_t *dst = tiff + new_ifd_rel;
        wr16e(dst, (uint16_t)(ifd0.count + 1u), le);
        uint8_t *de = dst + 2u;
        bool inserted = false;
        for (uint16_t i = 0; i < ifd0.count; ++i) {
            const uint8_t *se = buf + ifd0.entries + (size_t)i * 12u;
            uint16_t tag = rd16e(se, le);
            if (!inserted && tag > 0x0131u) {
                wr16e(de, 0x0131u, le); wr16e(de + 2u, 2u, le);
                wr32e(de + 4u, (uint32_t)(sw_len + 1u), le);
                wr32e(de + 8u, (uint32_t)sw_rel, le);
                de += 12u;
                inserted = true;
            }
            memcpy(de, se, 12u);
            de += 12u;
        }
        if (!inserted) {
            wr16e(de, 0x0131u, le); wr16e(de + 2u, 2u, le);
            wr32e(de + 4u, (uint32_t)(sw_len + 1u), le);
            wr32e(de + 8u, (uint32_t)sw_rel, le);
            de += 12u;
        }
        /* 原 IFD0 的 next IFD 偏移 */
        uint32_t next_ifd = rd32e(buf + ifd0.entries + (size_t)ifd0.count * 12u, le);
        wr32e(de, next_ifd, le);
        wr32e(tiff + 4u, (uint32_t)new_ifd_rel, le);
        len = 6u + new_ifd_rel + new_ifd_bytes;
    }

    *out_payload = buf;
    *out_len = len;
    return 0;
}

/* ============================================================================
 * 6. JPEG 标记解析 / 内嵌预览提取
 * ========================================================================== */

static uint16_t jpeg_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static bool jpeg_probe_span(const uint8_t *buf, size_t len, uint16_t *out_w, uint16_t *out_h)
{
    if (!buf || len < 4u || buf[0] != 0xFFu || buf[1] != 0xD8u) return false;
    size_t pos = 2u;
    bool got_sof = false;
    uint16_t w = 0u, h = 0u;
    while (pos + 1u < len) {
        if (buf[pos] != 0xFFu) return false;
        while (pos < len && buf[pos] == 0xFFu) pos++;
        if (pos >= len) break;
        uint8_t mk = buf[pos++];
        if (mk == 0xD8u || mk == 0x01u || (mk >= 0xD0u && mk <= 0xD7u)) continue;
        if (mk == 0xD9u) break;
        if (pos + 2u > len) return false;
        uint16_t seglen = jpeg_be16(buf + pos);
        if (seglen < 2u) return false;
        size_t plen = (size_t)seglen - 2u;
        size_t payload = pos + 2u;
        if (payload + plen > len) return false;
        if (mk == 0xC0u || mk == 0xC1u || mk == 0xC2u) {
            if (plen < 6u) return false;
            h = jpeg_be16(buf + payload + 1u);
            w = jpeg_be16(buf + payload + 3u);
            if (w == 0u || h == 0u) return false;
            got_sof = true;
        }
        if (mk == 0xDAu) {
            if (got_sof) {
                if (out_w) *out_w = w;
                if (out_h) *out_h = h;
                return true;
            }
            return false;
        }
        pos = payload + plen;
    }
    return false;
}

typedef struct mpf_cand {
    size_t offset;
    size_t size;
} mpf_cand_t;

static int parse_mpf_candidates(const uint8_t *payload, size_t plen, size_t payload_abs,
                                mpf_cand_t *out, int max_out)
{
    if (!payload || plen < 12u || max_out <= 0) return 0;
    if (memcmp(payload, "MPF\0", 4u) != 0) return 0;
    const uint8_t *tiff = payload + 4u;
    size_t tlen = plen - 4u;
    bool le = false;
    if (!tiff_valid(tiff, tlen, &le)) return 0;
    uint32_t ifd_rel = rd32e(tiff + 4u, le);
    tiff_ifd_t ifd;
    if (!tiff_read_ifd(tiff, tlen, le, (size_t)ifd_rel, &ifd)) return 0;
    size_t e = 0u;
    if (!tiff_find_tag(tiff, tlen, le, &ifd, 0xB002u, &e)) return 0;
    uint32_t count = rd32e(tiff + e + 4u, le);
    uint32_t off = rd32e(tiff + e + 8u, le);
    if (count < 32u || (size_t)off + 16u > tlen) return 0;
    const uint8_t *mp = tiff + off;
    size_t avail = tlen - (size_t)off;
    uint32_t n = count / 16u;
    if (n > 8u) n = 8u;
    int out_n = 0;
    /* MP Entry offsets 相对 MPF 头起始（"MPF\0"） */
    static const int bases[3] = { 0, -4, 4 };
    for (int b = 0; b < 3 && out_n < max_out; ++b) {
        long long base = (long long)payload_abs + bases[b];
        if (base < 0) continue;
        for (uint32_t i = 1u; i < n && out_n < max_out; ++i) {
            size_t p = (size_t)i * 16u;
            if (p + 12u > avail) break;
            uint32_t sz = rd32e(mp + p + 4u, le);
            uint32_t roff = rd32e(mp + p + 8u, le);
            if (sz < 64u || sz > 16u * 1024u * 1024u) continue;
            long long abs_off = base + (long long)roff;
            if (abs_off < 0) continue;
            bool dup = false;
            for (int k = 0; k < out_n; ++k) {
                if (out[k].offset == (size_t)abs_off) dup = true;
            }
            if (dup) continue;
            out[out_n].offset = (size_t)abs_off;
            out[out_n].size = (size_t)sz;
            out_n++;
        }
    }
    return out_n;
}

typedef struct jpeg_marker_info {
    uint16_t width, height;
    bool has_sof;
    size_t app1_offset, app1_len;
    bool has_app1;
    mpf_cand_t mpf[8];
    int mpf_count;
    size_t sos_pos;
    bool has_sos;
} jpeg_marker_info_t;

static void jpeg_walk_markers(const uint8_t *buf, size_t len, size_t base_abs,
                              jpeg_marker_info_t *info)
{
    memset(info, 0, sizeof(*info));
    if (!buf || len < 4u || buf[0] != 0xFFu || buf[1] != 0xD8u) return;
    size_t pos = 2u;
    while (pos + 1u < len) {
        if (buf[pos] != 0xFFu) {
            pos++;
            continue;
        }
        while (pos < len && buf[pos] == 0xFFu) pos++;
        if (pos >= len) break;
        uint8_t mk = buf[pos++];
        if (mk == 0xD8u || mk == 0x01u || (mk >= 0xD0u && mk <= 0xD7u)) continue;
        if (mk == 0xD9u) break;
        if (pos + 2u > len) break;
        uint16_t seglen = jpeg_be16(buf + pos);
        if (seglen < 2u) break;
        size_t plen = (size_t)seglen - 2u;
        size_t payload = pos + 2u;
        if (payload + plen > len) {
            /* 截断段：仅处理已完整包含的 APP1/APP2 不可能，直接停止 */
            break;
        }
        if (mk == 0xE1u && plen >= 6u && memcmp(buf + payload, "Exif\0\0", 6u) == 0) {
            if (!info->has_app1) {
                info->app1_offset = base_abs + payload;
                info->app1_len = plen;
                info->has_app1 = true;
            }
        } else if (mk == 0xE2u && plen >= 8u && memcmp(buf + payload, "MPF\0", 4u) == 0) {
            info->mpf_count = parse_mpf_candidates(buf + payload, plen,
                                                   base_abs + payload,
                                                   info->mpf, 8);
        } else if ((mk == 0xC0u || mk == 0xC1u || mk == 0xC2u) && plen >= 6u) {
            uint16_t h = jpeg_be16(buf + payload + 1u);
            uint16_t w = jpeg_be16(buf + payload + 3u);
            if (w > 0u && h > 0u) {
                info->width = w;
                info->height = h;
                info->has_sof = true;
            }
        } else if (mk == 0xDAu) {
            info->sos_pos = payload + plen;
            info->has_sos = true;
            break;
        }
        pos = payload + plen;
    }
}

static size_t jpeg_find_eoi(const uint8_t *buf, size_t len, size_t start)
{
    for (size_t i = start; i + 1u < len; ++i) {
        if (buf[i] == 0xFFu) {
            if (buf[i + 1u] == 0xD9u) return i + 2u;
            if (buf[i + 1u] == 0x00u) i++;
        }
    }
    return len;
}

static uint8_t exif_orientation_from_payload(const uint8_t *payload, size_t len)
{
    zvp_dexp_exif_info_t info;
    if (zvp_dexp_exif_parse_info(payload, len, &info) == 0 && info.has_orientation) {
        return (uint8_t)info.orientation;
    }
    return 1u;
}

int zvp_dexp_extract_embedded_preview(const uint8_t *jpg, size_t len,
                                      const uint8_t **out_ptr, size_t *out_len,
                                      uint16_t *out_w, uint16_t *out_h)
{
    if (!jpg || len < 4u) return -EINVAL;
    if (out_ptr) *out_ptr = NULL;
    if (out_len) *out_len = 0u;
    if (out_w) *out_w = 0u;
    if (out_h) *out_h = 0u;

    jpeg_marker_info_t mi;
    jpeg_walk_markers(jpg, len, 0u, &mi);
    for (int i = 0; i < mi.mpf_count; ++i) {
        size_t off = mi.mpf[i].offset;
        size_t sz = mi.mpf[i].size;
        if (off + 4u > len) continue;
        if (jpg[off] != 0xFFu || jpg[off + 1u] != 0xD8u) continue;
        size_t avail = len - off;
        if (sz > avail) sz = avail;
        uint16_t w = 0u, h = 0u;
        if (!jpeg_probe_span(jpg + off, sz, &w, &h)) continue;
        if ((uint32_t)w * (uint32_t)h < 320u * 240u) continue;
        if (out_ptr) *out_ptr = jpg + off;
        if (out_len) *out_len = sz;
        if (out_w) *out_w = w;
        if (out_h) *out_h = h;
        return 0;
    }

    size_t best_off = 0u;
    uint32_t best_area = 0u;
    uint16_t best_w = 0u, best_h = 0u;
    for (size_t i = 2u; i + 3u < len; ++i) {
        if (jpg[i] == 0xFFu && jpg[i + 1u] == 0xD8u && jpg[i + 2u] == 0xFFu) {
            uint16_t w = 0u, h = 0u;
            if (!jpeg_probe_span(jpg + i, len - i, &w, &h)) continue;
            uint32_t area = (uint32_t)w * (uint32_t)h;
            if (area < 320u * 240u) continue;
            if (area > best_area) {
                best_area = area;
                best_off = i;
                best_w = w;
                best_h = h;
            }
        }
    }
    if (best_area == 0u) return -ENOENT;
    size_t total = jpeg_find_eoi(jpg + best_off, len - best_off, 2u);
    if (out_ptr) *out_ptr = jpg + best_off;
    if (out_len) *out_len = total;
    if (out_w) *out_w = best_w;
    if (out_h) *out_h = best_h;
    return 0;
}

int zvp_dexp_parse_jpeg_meta(const uint8_t *jpg, size_t len, zvp_dexp_jpeg_meta_t *out)
{
    if (!out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->orientation = 1u;
    if (!jpg || len < 4u) return -EINVAL;
    jpeg_marker_info_t mi;
    jpeg_walk_markers(jpg, len, 0u, &mi);
    if (!mi.has_sof) return -EINVAL;
    out->width = mi.width;
    out->height = mi.height;
    if (mi.has_app1 && mi.app1_offset + mi.app1_len <= len) {
        out->has_app1 = true;
        out->app1_offset = mi.app1_offset;
        out->app1_len = mi.app1_len;
        out->orientation = exif_orientation_from_payload(jpg + mi.app1_offset, mi.app1_len);
    }
    const uint8_t *prev = NULL;
    size_t prev_len = 0u;
    uint16_t pw = 0u, ph = 0u;
    if (zvp_dexp_extract_embedded_preview(jpg, len, &prev, &prev_len, &pw, &ph) == 0 && prev) {
        out->has_preview = true;
        out->preview_offset = (size_t)(prev - jpg);
        out->preview_len = prev_len;
        out->preview_w = pw;
        out->preview_h = ph;
    }
    return 0;
}

/* ============================================================================
 * 7. 最小 Baseline YUV420/422 整数 JPEG 编码器
 *    下列 zigzag、量化表与 Huffman 表均为 ITU-T T.81 / ISO/IEC 10918-1 Annex K 公开标准表。
 * ========================================================================== */

static const uint8_t k_zigzag[64] = {
    0,  1,  8, 16,  9,  2,  3, 10,
    17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63
};

static const uint8_t k_qt_luma[64] = {
    16, 11, 10, 16, 24, 40, 51, 61,
    12, 12, 14, 19, 26, 58, 60, 55,
    14, 13, 16, 24, 40, 57, 69, 56,
    14, 17, 22, 29, 51, 87, 80, 62,
    18, 22, 37, 56, 68, 109, 103, 77,
    24, 35, 55, 64, 81, 104, 113, 92,
    49, 64, 78, 87, 103, 121, 120, 101,
    72, 92, 95, 98, 112, 100, 103, 99
};

static const uint8_t k_qt_chroma[64] = {
    17, 18, 24, 47, 99, 99, 99, 99,
    18, 21, 26, 66, 99, 99, 99, 99,
    24, 26, 56, 99, 99, 99, 99, 99,
    47, 66, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99
};

static const uint8_t k_dc_luma_bits[17] = { 0, 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 };
static const uint8_t k_dc_luma_vals[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static const uint8_t k_dc_chroma_bits[17] = { 0, 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 };
static const uint8_t k_dc_chroma_vals[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };

static const uint8_t k_ac_luma_bits[17] = { 0, 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7D };
static const uint8_t k_ac_luma_vals[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
    0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08, 0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0,
    0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28,
    0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
    0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
    0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
    0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7,
    0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5,
    0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2,
    0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8,
    0xF9, 0xFA
};

static const uint8_t k_ac_chroma_bits[17] = { 0, 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 };
static const uint8_t k_ac_chroma_vals[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
    0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0,
    0x15, 0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26,
    0x27, 0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
    0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
    0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
    0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5,
    0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3,
    0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA,
    0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8,
    0xF9, 0xFA
};

/* 32-bit 整数可分离 Loeffler/Loeffler-AAN 8 点 1D DCT。
 * 常量为 round(0.5*C(u)*cos(k*pi/16)*4096)：C(0)=1/sqrt(2)，其余 C(u)=1。
 * 行/列两遍后直接得到 0.25*Cu*Cv 归一化系数，无 int64 与浮点。 */
#define DEXP_FDCT_HALF 2048

static inline int32_t enc_fdct_descale12(int32_t x)
{
    if (x >= 0) {
        return (x + DEXP_FDCT_HALF) >> 12;
    }
    return -((-x + DEXP_FDCT_HALF) >> 12);
}

static void enc_fdct_1d_aan(const int32_t in[8], int32_t out[8])
{
    static const int32_t A0 = 1448; /* 0.5/sqrt(2)*cos(0) */
    static const int32_t A1 = 2009; /* cos(pi/16) */
    static const int32_t A2 = 1892; /* cos(2pi/16) */
    static const int32_t A3 = 1703; /* cos(3pi/16) */
    static const int32_t A4 = 1448; /* u=4 时 cos(4pi/16)=1/sqrt(2) */
    static const int32_t A5 = 1138; /* cos(5pi/16) */
    static const int32_t A6 = 784;  /* cos(6pi/16) */
    static const int32_t A7 = 400;  /* cos(7pi/16) */

    int32_t e0 = in[0] + in[7];
    int32_t e1 = in[1] + in[6];
    int32_t e2 = in[2] + in[5];
    int32_t e3 = in[3] + in[4];
    int32_t t0 = e0 + e3;
    int32_t t1 = e1 + e2;
    int32_t t2 = e0 - e3;
    int32_t t3 = e1 - e2;

    int32_t o0 = in[0] - in[7];
    int32_t o1 = in[1] - in[6];
    int32_t o2 = in[2] - in[5];
    int32_t o3 = in[3] - in[4];

    out[0] = enc_fdct_descale12(A0 * (t0 + t1));
    out[1] = enc_fdct_descale12(A1 * o0 + A3 * o1 + A5 * o2 + A7 * o3);
    out[2] = enc_fdct_descale12(A2 * t2 + A6 * t3);
    out[3] = enc_fdct_descale12(A3 * o0 - A7 * o1 - A1 * o2 - A5 * o3);
    out[4] = enc_fdct_descale12(A4 * (t0 - t1));
    out[5] = enc_fdct_descale12(A5 * o0 - A1 * o1 + A7 * o2 + A3 * o3);
    out[6] = enc_fdct_descale12(A6 * t2 - A2 * t3);
    out[7] = enc_fdct_descale12(A7 * o0 - A5 * o1 + A3 * o2 - A1 * o3);
}

static void enc_fdct(const int32_t in[64], int32_t out[64])
{
    int32_t tmp[64];
    for (int y = 0; y < 8; ++y) {
        enc_fdct_1d_aan(in + y * 8, tmp + y * 8);
    }
    for (int u = 0; u < 8; ++u) {
        int32_t col[8];
        int32_t dcol[8];
        for (int y = 0; y < 8; ++y) {
            col[y] = tmp[y * 8 + u];
        }
        enc_fdct_1d_aan(col, dcol);
        for (int v = 0; v < 8; ++v) {
            out[v * 8 + u] = dcol[v];
        }
    }
}

typedef struct enc_huff {
    uint16_t code[256];
    uint8_t  size[256];
    bool     valid[256];
} enc_huff_t;

static void enc_huff_build(enc_huff_t *t, const uint8_t bits[17], const uint8_t *vals, int nvals)
{
    memset(t, 0, sizeof(*t));
    int code = 0;
    int k = 0;
    for (int len = 1; len <= 16; ++len) {
        for (int i = 0; i < bits[len]; ++i) {
            if (k >= nvals) return;
            uint8_t sym = vals[k++];
            t->code[sym] = (uint16_t)code;
            t->size[sym] = (uint8_t)len;
            t->valid[sym] = true;
            code++;
        }
        code <<= 1;
    }
}

typedef struct enc_out {
    uint8_t *buf;
    size_t len;
    size_t cap;
    int err;
    uint64_t bitbuf;
    int bitcnt;
} enc_out_t;

static void enc_grow(enc_out_t *o, size_t add)
{
    if (o->err) return;
    if (o->len + add <= o->cap) return;
    size_t ncap = o->cap ? o->cap * 2u : 65536u;
    while (ncap < o->len + add) ncap *= 2u;
    uint8_t *nb = (uint8_t *)realloc(o->buf, ncap);
    if (!nb) {
        o->err = -ENOMEM;
        return;
    }
    o->buf = nb;
    o->cap = ncap;
}

static void enc_put_byte(enc_out_t *o, uint8_t b)
{
    enc_grow(o, 1u);
    if (o->err) return;
    o->buf[o->len++] = b;
}

static void enc_put_u16(enc_out_t *o, uint16_t v)
{
    enc_put_byte(o, (uint8_t)(v >> 8));
    enc_put_byte(o, (uint8_t)(v & 0xFFu));
}

static void enc_write_bits(enc_out_t *o, uint32_t code, int nbits)
{
    if (o->err || nbits <= 0) return;
    o->bitbuf = (o->bitbuf << nbits) | (uint64_t)(code & ((1u << nbits) - 1u));
    o->bitcnt += nbits;
    while (o->bitcnt >= 8) {
        uint8_t b = (uint8_t)((o->bitbuf >> (o->bitcnt - 8)) & 0xFFu);
        o->bitcnt -= 8;
        enc_put_byte(o, b);
        if (b == 0xFFu) enc_put_byte(o, 0x00u);
    }
}

static void enc_flush_bits(enc_out_t *o)
{
    if (o->err) return;
    if (o->bitcnt > 0) {
        int pad = 8 - o->bitcnt;
        uint32_t ones = (1u << pad) - 1u;
        enc_write_bits(o, ones, pad);
    }
    o->bitbuf = 0;
    o->bitcnt = 0;
}

static int enc_bit_category(int v)
{
    int av = v < 0 ? -v : v;
    int c = 0;
    while (av) {
        c++;
        av >>= 1;
    }
    return c;
}

static void enc_emit_huff(enc_out_t *o, const enc_huff_t *t, uint8_t sym)
{
    if (!t->valid[sym]) {
        o->err = -EINVAL;
        return;
    }
    enc_write_bits(o, t->code[sym], t->size[sym]);
}

static void enc_encode_block_q(enc_out_t *o,
                               const enc_huff_t *dc_t, const enc_huff_t *ac_t,
                               const uint8_t qt_nat[64], const uint32_t inv_q[64],
                               int32_t *prev_dc, const int32_t block[64])
{
    int32_t dct[64];
    enc_fdct(block, dct);
    int32_t qzz[64];
    for (int k = 0; k < 64; ++k) {
        int idx = k_zigzag[k];
        int32_t q = (int32_t)qt_nat[idx];
        int32_t v = dct[idx];
        int32_t lv;
        /* 用 64 位定点倒数替代整张图 400 万+ 次 Cortex-A5 软件除法 */
        if (v >= 0) {
            uint32_t num = (uint32_t)(v + (q >> 1));
            lv = (int32_t)(((uint64_t)num * (uint64_t)inv_q[idx]) >> 20);
        } else {
            uint32_t num = (uint32_t)(-v + (q >> 1));
            lv = -(int32_t)(((uint64_t)num * (uint64_t)inv_q[idx]) >> 20);
        }
        if (lv > 1023) lv = 1023;
        else if (lv < -1023) lv = -1023;
        qzz[k] = lv;
    }
    int32_t dc = qzz[0];
    int32_t diff = dc - *prev_dc;
    *prev_dc = dc;
    int cat = enc_bit_category((int)diff);
    if (cat > 11) cat = 11;
    enc_emit_huff(o, dc_t, (uint8_t)cat);
    if (cat > 0) {
        int32_t bits = diff;
        if (bits < 0) bits = bits + (1 << cat) - 1;
        enc_write_bits(o, (uint32_t)bits, cat);
    }
    int run = 0;
    for (int k = 1; k < 64; ++k) {
        int32_t v = qzz[k];
        if (v == 0) {
            run++;
            continue;
        }
        while (run >= 16) {
            enc_emit_huff(o, ac_t, 0xF0u);
            run -= 16;
        }
        int acat = enc_bit_category((int)v);
        if (acat > 10) acat = 10;
        uint8_t sym = (uint8_t)((run << 4) | acat);
        enc_emit_huff(o, ac_t, sym);
        int32_t bits = v;
        if (bits < 0) bits = bits + (1 << acat) - 1;
        enc_write_bits(o, (uint32_t)bits, acat);
        run = 0;
    }
    if (run > 0) {
        enc_emit_huff(o, ac_t, 0x00u);
    }
}

static void enc_build_inv_q(const uint8_t qt[64], uint32_t inv_q[64])
{
    for (int i = 0; i < 64; ++i) {
        uint32_t q = (uint32_t)qt[i];
        if (q == 0u) q = 1u;
        inv_q[i] = (uint32_t)(((1ull << 20) + (uint64_t)(q - 1u)) / (uint64_t)q);
    }
}

/* 单遍读取 16x16 RGB，同时提取 4 个 8x8 Y 块 + Cb + Cr（消除 6 倍重复读像素与 YCbCr 计算） */
static void enc_make_mcu_420(const uint8_t *rgb, int w, int h, int mx, int my,
                             int32_t yblks[4][64], int32_t cbblk[64], int32_t crblk[64])
{
    for (int cj = 0; cj < 8; ++cj) {
        int y0 = my + cj * 2;
        int y1 = y0 + 1;
        if (y0 >= h) y0 = h - 1;
        if (y1 >= h) y1 = h - 1;
        const uint8_t *row0 = rgb + (size_t)y0 * (size_t)w * 3u;
        const uint8_t *row1 = rgb + (size_t)y1 * (size_t)w * 3u;
        int yb_row = (cj >> 2) * 2; /* 0 or 2 */
        int ly0 = (cj & 3) * 2;
        int ly1 = ly0 + 1;
        for (int ci = 0; ci < 8; ++ci) {
            int x0 = mx + ci * 2;
            int x1 = x0 + 1;
            if (x0 >= w) x0 = w - 1;
            if (x1 >= w) x1 = w - 1;
            const uint8_t *p00 = row0 + (size_t)x0 * 3u;
            const uint8_t *p01 = row0 + (size_t)x1 * 3u;
            const uint8_t *p10 = row1 + (size_t)x0 * 3u;
            const uint8_t *p11 = row1 + (size_t)x1 * 3u;

            int r00 = p00[0], g00 = p00[1], b00 = p00[2];
            int r01 = p01[0], g01 = p01[1], b01 = p01[2];
            int r10 = p10[0], g10 = p10[1], b10 = p10[2];
            int r11 = p11[0], g11 = p11[1], b11 = p11[2];

            int yb_idx = yb_row + (ci >> 2); /* 0..3 */
            int lx0 = (ci & 3) * 2;
            int lx1 = lx0 + 1;
            int32_t *yb = yblks[yb_idx];
            yb[ly0 * 8 + lx0] = ((77 * r00 + 150 * g00 + 29 * b00 + 128) >> 8) - 128;
            yb[ly0 * 8 + lx1] = ((77 * r01 + 150 * g01 + 29 * b01 + 128) >> 8) - 128;
            yb[ly1 * 8 + lx0] = ((77 * r10 + 150 * g10 + 29 * b10 + 128) >> 8) - 128;
            yb[ly1 * 8 + lx1] = ((77 * r11 + 150 * g11 + 29 * b11 + 128) >> 8) - 128;

            int ra = (r00 + r01 + r10 + r11 + 2) >> 2;
            int ga = (g00 + g01 + g10 + g11 + 2) >> 2;
            int ba = (b00 + b01 + b10 + b11 + 2) >> 2;
            int cb = ((-43 * ra - 85 * ga + 128 * ba + 128) >> 8);
            int cr = ((128 * ra - 107 * ga - 21 * ba + 128) >> 8);
            if (cb < -128) cb = -128; else if (cb > 127) cb = 127;
            if (cr < -128) cr = -128; else if (cr > 127) cr = 127;
            cbblk[cj * 8 + ci] = cb;
            crblk[cj * 8 + ci] = cr;
        }
    }
}

typedef struct enc_band_job {
    const uint8_t *rgb;
    int w;
    int h;
    int row_start;
    int row_end;
    int total_rows;
    const enc_huff_t *dc_l, *ac_l, *dc_c, *ac_c;
    const uint8_t *qt_l, *qt_c;
    const uint32_t *inv_q_l, *inv_q_c;
    enc_out_t out;
} enc_band_job_t;

static void *enc_band_worker(void *arg)
{
    enc_band_job_t *j = (enc_band_job_t *)arg;
    const int w = j->w, h = j->h;
    int32_t yblks[4][64], cbblk[64], crblk[64];
    size_t est = ((size_t)w * (size_t)(j->row_end - j->row_start) * 16u) / 4u;
    if (est < 32768u) est = 32768u;
    j->out.buf = (uint8_t *)malloc(est);
    j->out.cap = j->out.buf ? est : 0u;
    j->out.len = 0u;
    j->out.err = 0;
    j->out.bitbuf = 0u;
    j->out.bitcnt = 0;

    for (int mr = j->row_start; mr < j->row_end && !j->out.err; ++mr) {
        int my = mr * 16;
        int32_t prev_y = 0, prev_cb = 0, prev_cr = 0;
        j->out.bitbuf = 0u;
        j->out.bitcnt = 0;
        for (int mx = 0; mx < w && !j->out.err; mx += 16) {
            enc_make_mcu_420(j->rgb, w, h, mx, my, yblks, cbblk, crblk);
            enc_encode_block_q(&j->out, j->dc_l, j->ac_l, j->qt_l, j->inv_q_l, &prev_y, yblks[0]);
            enc_encode_block_q(&j->out, j->dc_l, j->ac_l, j->qt_l, j->inv_q_l, &prev_y, yblks[1]);
            enc_encode_block_q(&j->out, j->dc_l, j->ac_l, j->qt_l, j->inv_q_l, &prev_y, yblks[2]);
            enc_encode_block_q(&j->out, j->dc_l, j->ac_l, j->qt_l, j->inv_q_l, &prev_y, yblks[3]);
            enc_encode_block_q(&j->out, j->dc_c, j->ac_c, j->qt_c, j->inv_q_c, &prev_cb, cbblk);
            enc_encode_block_q(&j->out, j->dc_c, j->ac_c, j->qt_c, j->inv_q_c, &prev_cr, crblk);
        }
        enc_flush_bits(&j->out);
        if (mr + 1 < j->total_rows) {
            /* 标准 JPEG Restart Marker RST0..RST7（每 MCU 行独立重置 DC 预测与位缓冲） */
            enc_put_byte(&j->out, 0xFFu);
            enc_put_byte(&j->out, (uint8_t)(0xD0u + (mr & 7)));
        }
    }
    return NULL;
}

static void enc_quant_table(const uint8_t base[64], int quality, uint8_t out[64])
{
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;
    int scale = (quality < 50) ? (5000 / quality) : (200 - quality * 2);
    for (int i = 0; i < 64; ++i) {
        int v = ((int)base[i] * scale + 50) / 100;
        if (v < 1) v = 1;
        if (v > 255) v = 255;
        out[i] = (uint8_t)v;
    }
}

static inline void rgb_to_ycbcr(int r, int g, int b, int *y, int *cb, int *cr)
{
    int yy = (77 * r + 150 * g + 29 * b + 128) >> 8;
    int cbb = ((-43 * r - 85 * g + 128 * b + 128) >> 8) + 128;
    int crr = ((128 * r - 107 * g - 21 * b + 128) >> 8) + 128;
    if (yy < 0) yy = 0; else if (yy > 255) yy = 255;
    if (cbb < 0) cbb = 0; else if (cbb > 255) cbb = 255;
    if (crr < 0) crr = 0; else if (crr > 255) crr = 255;
    *y = yy; *cb = cbb; *cr = crr;
}

static void enc_make_y_block(const uint8_t *rgb, int w, int h, int bx, int by, int32_t blk[64])
{
    for (int j = 0; j < 8; ++j) {
        int sy = by + j;
        if (sy >= h) sy = h - 1;
        for (int i = 0; i < 8; ++i) {
            int sx = bx + i;
            if (sx >= w) sx = w - 1;
            const uint8_t *p = rgb + ((size_t)sy * (size_t)w + (size_t)sx) * 3u;
            int y, cb, cr;
            rgb_to_ycbcr(p[0], p[1], p[2], &y, &cb, &cr);
            blk[j * 8 + i] = y - 128;
        }
    }
}

static void enc_make_chroma_block(const uint8_t *rgb, int w, int h,
                                  int bx, int by, int sx_step, int sy_step,
                                  bool want_cb, int32_t blk[64])
{
    for (int j = 0; j < 8; ++j) {
        for (int i = 0; i < 8; ++i) {
            int sum_r = 0, sum_g = 0, sum_b = 0, cnt = 0;
            int base_x = bx + i * sx_step;
            int base_y = by + j * sy_step;
            for (int dy = 0; dy < sy_step; ++dy) {
                int py = base_y + dy;
                if (py >= h) py = h - 1;
                for (int dx = 0; dx < sx_step; ++dx) {
                    int px = base_x + dx;
                    if (px >= w) px = w - 1;
                    const uint8_t *p = rgb + ((size_t)py * (size_t)w + (size_t)px) * 3u;
                    sum_r += p[0];
                    sum_g += p[1];
                    sum_b += p[2];
                    cnt++;
                }
            }
            int r = sum_r / cnt;
            int g = sum_g / cnt;
            int b = sum_b / cnt;
            int y, cb, cr;
            rgb_to_ycbcr(r, g, b, &y, &cb, &cr);
            blk[j * 8 + i] = (want_cb ? cb : cr) - 128;
        }
    }
}

int zvp_dexp_encode_jpeg(const uint8_t *rgb, int w, int h, int quality, int subsample,
                         const uint8_t *exif_app1, size_t exif_len,
                         uint8_t **out_jpg, size_t *out_len)
{
    if (!out_jpg || !out_len) return -EINVAL;
    *out_jpg = NULL;
    *out_len = 0u;
    if (!rgb || w <= 0 || h <= 0) return -EINVAL;
    bool is422 = (subsample == 422);
    int mcu_w = 16;
    int mcu_h = is422 ? 8 : 16;
    int y_blocks_x = 2;
    int y_blocks_y = is422 ? 1 : 2;

    uint8_t qt_l[64], qt_c[64];
    uint32_t inv_q_l[64], inv_q_c[64];
    enc_quant_table(k_qt_luma, quality, qt_l);
    enc_quant_table(k_qt_chroma, quality, qt_c);
    enc_build_inv_q(qt_l, inv_q_l);
    enc_build_inv_q(qt_c, inv_q_c);
    enc_huff_t dc_l, ac_l, dc_c, ac_c;
    enc_huff_build(&dc_l, k_dc_luma_bits, k_dc_luma_vals, 12);
    enc_huff_build(&dc_c, k_dc_chroma_bits, k_dc_chroma_vals, 12);
    enc_huff_build(&ac_l, k_ac_luma_bits, k_ac_luma_vals, 162);
    enc_huff_build(&ac_c, k_ac_chroma_bits, k_ac_chroma_vals, 162);

    const int mcu_cols = (w + mcu_w - 1) / mcu_w;
    const int mcu_rows = (h + mcu_h - 1) / mcu_h;
    const bool use_mt420 = (!is422 && w >= 640 && mcu_rows >= 8);

    enc_out_t o;
    memset(&o, 0, sizeof(o));
    {
        size_t est = ((size_t)w * (size_t)h) / 2u;
        if (est < 65536u) est = 65536u;
        if (est > 2u * 1024u * 1024u) est = 2u * 1024u * 1024u;
        uint8_t *init_buf = (uint8_t *)malloc(est);
        if (init_buf) {
            o.buf = init_buf;
            o.cap = est;
        }
    }

    enc_put_byte(&o, 0xFFu); enc_put_byte(&o, 0xD8u); /* SOI */
    if (exif_app1 && exif_len > 0u) {
        if (exif_len > 65533u) exif_len = 65533u;
        enc_put_byte(&o, 0xFFu); enc_put_byte(&o, 0xE1u);
        enc_put_u16(&o, (uint16_t)(exif_len + 2u));
        enc_grow(&o, exif_len);
        if (!o.err) {
            memcpy(o.buf + o.len, exif_app1, exif_len);
            o.len += exif_len;
        }
    }
    /* DQT: 2 张 8-bit 表，按 zigzag 顺序 */
    enc_put_byte(&o, 0xFFu); enc_put_byte(&o, 0xDBu);
    enc_put_u16(&o, 132u);
    enc_put_byte(&o, 0x00u);
    for (int k = 0; k < 64; ++k) enc_put_byte(&o, qt_l[k_zigzag[k]]);
    enc_put_byte(&o, 0x01u);
    for (int k = 0; k < 64; ++k) enc_put_byte(&o, qt_c[k_zigzag[k]]);

    /* SOF0 */
    enc_put_byte(&o, 0xFFu); enc_put_byte(&o, 0xC0u);
    enc_put_u16(&o, 17u);
    enc_put_byte(&o, 8u);
    enc_put_u16(&o, (uint16_t)h);
    enc_put_u16(&o, (uint16_t)w);
    enc_put_byte(&o, 3u);
    enc_put_byte(&o, 1u);
    enc_put_byte(&o, is422 ? 0x21u : 0x22u);
    enc_put_byte(&o, 0u);
    enc_put_byte(&o, 2u);
    enc_put_byte(&o, 0x11u);
    enc_put_byte(&o, 1u);
    enc_put_byte(&o, 3u);
    enc_put_byte(&o, 0x11u);
    enc_put_byte(&o, 1u);

    /* DHT: DC0/AC0/DC1/AC1 */
    size_t dht_len = 2u + 4u * 17u + 12u + 162u + 12u + 162u;
    enc_put_byte(&o, 0xFFu); enc_put_byte(&o, 0xC4u);
    enc_put_u16(&o, (uint16_t)dht_len);
    enc_put_byte(&o, 0x00u);
    for (int i = 1; i <= 16; ++i) enc_put_byte(&o, k_dc_luma_bits[i]);
    for (int i = 0; i < 12; ++i) enc_put_byte(&o, k_dc_luma_vals[i]);
    enc_put_byte(&o, 0x10u);
    for (int i = 1; i <= 16; ++i) enc_put_byte(&o, k_ac_luma_bits[i]);
    for (int i = 0; i < 162; ++i) enc_put_byte(&o, k_ac_luma_vals[i]);
    enc_put_byte(&o, 0x01u);
    for (int i = 1; i <= 16; ++i) enc_put_byte(&o, k_dc_chroma_bits[i]);
    for (int i = 0; i < 12; ++i) enc_put_byte(&o, k_dc_chroma_vals[i]);
    enc_put_byte(&o, 0x11u);
    for (int i = 1; i <= 16; ++i) enc_put_byte(&o, k_ac_chroma_bits[i]);
    for (int i = 0; i < 162; ++i) enc_put_byte(&o, k_ac_chroma_vals[i]);

    if (use_mt420) {
        /* DRI: 每 MCU 行一个 Restart Interval，允许 4 核完全无锁并行编码 */
        enc_put_byte(&o, 0xFFu); enc_put_byte(&o, 0xDDu);
        enc_put_u16(&o, 4u);
        enc_put_u16(&o, (uint16_t)mcu_cols);
    }

    /* SOS */
    enc_put_byte(&o, 0xFFu); enc_put_byte(&o, 0xDAu);
    enc_put_u16(&o, 12u);
    enc_put_byte(&o, 3u);
    enc_put_byte(&o, 1u); enc_put_byte(&o, 0x00u);
    enc_put_byte(&o, 2u); enc_put_byte(&o, 0x11u);
    enc_put_byte(&o, 3u); enc_put_byte(&o, 0x11u);
    enc_put_byte(&o, 0u); enc_put_byte(&o, 63u); enc_put_byte(&o, 0u);

    if (use_mt420 && !o.err) {
        const int nthr = 4;
        enc_band_job_t jobs[4];
        pthread_t tids[3];
        bool spawned[3] = { false, false, false };
        memset(jobs, 0, sizeof(jobs));
        for (int i = 0; i < nthr; ++i) {
            jobs[i].rgb = rgb;
            jobs[i].w = w;
            jobs[i].h = h;
            jobs[i].row_start = (i * mcu_rows) / nthr;
            jobs[i].row_end = ((i + 1) * mcu_rows) / nthr;
            jobs[i].total_rows = mcu_rows;
            jobs[i].dc_l = &dc_l; jobs[i].ac_l = &ac_l;
            jobs[i].dc_c = &dc_c; jobs[i].ac_c = &ac_c;
            jobs[i].qt_l = qt_l; jobs[i].qt_c = qt_c;
            jobs[i].inv_q_l = inv_q_l; jobs[i].inv_q_c = inv_q_c;
        }
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        (void)pthread_attr_setstacksize(&attr, 65536u);
        for (int i = 1; i < nthr; ++i) {
            if (pthread_create(&tids[i - 1], &attr, enc_band_worker, &jobs[i]) == 0) {
                spawned[i - 1] = true;
            } else {
                enc_band_worker(&jobs[i]);
            }
        }
        pthread_attr_destroy(&attr);
        enc_band_worker(&jobs[0]);
        for (int i = 1; i < nthr; ++i) {
            if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
        }
        for (int i = 0; i < nthr; ++i) {
            if (jobs[i].out.err) {
                o.err = jobs[i].out.err;
            } else if (!o.err && jobs[i].out.buf && jobs[i].out.len > 0u) {
                enc_grow(&o, jobs[i].out.len);
                if (!o.err) {
                    memcpy(o.buf + o.len, jobs[i].out.buf, jobs[i].out.len);
                    o.len += jobs[i].out.len;
                }
            }
            free(jobs[i].out.buf);
        }
    } else if (!is422) {
        int32_t prev_y = 0, prev_cb = 0, prev_cr = 0;
        int32_t yblks[4][64], cbblk[64], crblk[64];
        for (int my = 0; my < h && !o.err; my += 16) {
            for (int mx = 0; mx < w && !o.err; mx += 16) {
                enc_make_mcu_420(rgb, w, h, mx, my, yblks, cbblk, crblk);
                enc_encode_block_q(&o, &dc_l, &ac_l, qt_l, inv_q_l, &prev_y, yblks[0]);
                enc_encode_block_q(&o, &dc_l, &ac_l, qt_l, inv_q_l, &prev_y, yblks[1]);
                enc_encode_block_q(&o, &dc_l, &ac_l, qt_l, inv_q_l, &prev_y, yblks[2]);
                enc_encode_block_q(&o, &dc_l, &ac_l, qt_l, inv_q_l, &prev_y, yblks[3]);
                enc_encode_block_q(&o, &dc_c, &ac_c, qt_c, inv_q_c, &prev_cb, cbblk);
                enc_encode_block_q(&o, &dc_c, &ac_c, qt_c, inv_q_c, &prev_cr, crblk);
            }
        }
        enc_flush_bits(&o);
    } else {
        int32_t prev_y = 0, prev_cb = 0, prev_cr = 0;
        int32_t yblk[64], cbblk[64], crblk[64];
        for (int my = 0; my < h && !o.err; my += mcu_h) {
            for (int mx = 0; mx < w && !o.err; mx += mcu_w) {
                for (int by = 0; by < y_blocks_y && !o.err; ++by) {
                    for (int bx = 0; bx < y_blocks_x && !o.err; ++bx) {
                        enc_make_y_block(rgb, w, h, mx + bx * 8, my + by * 8, yblk);
                        enc_encode_block_q(&o, &dc_l, &ac_l, qt_l, inv_q_l, &prev_y, yblk);
                    }
                }
                enc_make_chroma_block(rgb, w, h, mx, my, 2, 1, true, cbblk);
                enc_encode_block_q(&o, &dc_c, &ac_c, qt_c, inv_q_c, &prev_cb, cbblk);
                enc_make_chroma_block(rgb, w, h, mx, my, 2, 1, false, crblk);
                enc_encode_block_q(&o, &dc_c, &ac_c, qt_c, inv_q_c, &prev_cr, crblk);
            }
        }
        enc_flush_bits(&o);
    }
    enc_put_byte(&o, 0xFFu); enc_put_byte(&o, 0xD9u); /* EOI */

    if (o.err || !o.buf) {
        free(o.buf);
        return o.err ? o.err : -ENOMEM;
    }
    *out_jpg = o.buf;
    *out_len = o.len;
    return 0;
}

/* ============================================================================
 * 8. tjpgd 解码封装（内存 / 分段流）
 * ========================================================================== */

typedef struct mem_src {
    const uint8_t *data;
    size_t len;
    size_t pos;
} mem_src_t;

typedef struct dexp_stream dexp_stream_t;
static size_t dexp_stream_read_bytes(dexp_stream_t *s, uint8_t *buff, size_t ndata);

typedef struct jd_dec_ctx {
    mem_src_t src;
    dexp_stream_t *stream;
    uint8_t *rgb;
    int w;
    int h;
    int ds_shift; /* 1 或 2：绕过 LVGL tjpgd 残缺 scale=1/2，在回调内精确 Box 平均降采样 */
    bool blend_inplace;
    zvp_dexp_blend_t blend_mode;
    int err;
    volatile int *cancel;
} jd_dec_ctx_t;

static size_t jd_mem_in(JDEC *jd, uint8_t *buff, size_t ndata)
{
    jd_dec_ctx_t *c = (jd_dec_ctx_t *)jd->device;
    if (!c) return 0;
    if (c->cancel && __atomic_load_n(c->cancel, __ATOMIC_ACQUIRE)) return 0;
    if (c->stream) {
        return dexp_stream_read_bytes(c->stream, buff, ndata);
    }
    size_t rem = c->src.len - c->src.pos;
    if (ndata > rem) ndata = rem;
    if (buff && ndata > 0u) {
        memcpy(buff, c->src.data + c->src.pos, ndata);
    }
    c->src.pos += ndata;
    return ndata;
}

static int jd_out_rgb(JDEC *jd, void *bitmap, JRECT *rect)
{
    jd_dec_ctx_t *c = (jd_dec_ctx_t *)jd->device;
    if (!c || !c->rgb || !bitmap || !rect) return 0;
    if (c->cancel && __atomic_load_n(c->cancel, __ATOMIC_ACQUIRE)) return 0;
    const uint8_t *src = (const uint8_t *)bitmap;
    int rw = (int)rect->right - (int)rect->left + 1;
    int rh = (int)rect->bottom - (int)rect->top + 1;
    if (c->ds_shift > 0) {
        /* 精确 Box 平均降采样（scale=1 -> 2x2，scale=2 -> 4x4），消除 LVGL tjpgd scale=1/2 横纹花屏 */
        int step = 1 << c->ds_shift;
        int out_y0 = (int)rect->top >> c->ds_shift;
        int out_x0 = (int)rect->left >> c->ds_shift;
        int out_rh = (rh + step - 1) >> c->ds_shift;
        int out_rw = (rw + step - 1) >> c->ds_shift;
        zvp_dexp_blend_t mode = c->blend_mode;
        for (int oy = 0; oy < out_rh; ++oy) {
            int dy = out_y0 + oy;
            if (dy < 0 || dy >= c->h) continue;
            int sy0 = oy * step;
            int sy1 = sy0 + step;
            if (sy1 > rh) sy1 = rh;
            for (int ox = 0; ox < out_rw; ++ox) {
                int dx = out_x0 + ox;
                if (dx < 0 || dx >= c->w) continue;
                int sx0 = ox * step;
                int sx1 = sx0 + step;
                if (sx1 > rw) sx1 = rw;
                uint32_t sr = 0u, sg = 0u, sb = 0u, cnt = 0u;
                for (int sy = sy0; sy < sy1; ++sy) {
                    const uint8_t *sp = src + ((size_t)sy * (size_t)rw + (size_t)sx0) * 3u;
                    for (int sx = sx0; sx < sx1; ++sx) {
                        /* ChaN TJpgDec JD_FORMAT=0 按 B,G,R 字节序输出 */
                        sb += sp[0];
                        sg += sp[1];
                        sr += sp[2];
                        sp += 3;
                        cnt++;
                    }
                }
                if (cnt == 0u) continue;
                uint8_t r = (uint8_t)((sr + (cnt >> 1)) / cnt);
                uint8_t g = (uint8_t)((sg + (cnt >> 1)) / cnt);
                uint8_t b = (uint8_t)((sb + (cnt >> 1)) / cnt);
                uint8_t *dp = c->rgb + ((size_t)dy * (size_t)c->w + (size_t)dx) * 3u;
                if (c->blend_inplace) {
                    dp[0] = zvp_dexp_blend_channel(dp[0], r, mode);
                    dp[1] = zvp_dexp_blend_channel(dp[1], g, mode);
                    dp[2] = zvp_dexp_blend_channel(dp[2], b, mode);
                } else {
                    dp[0] = r;
                    dp[1] = g;
                    dp[2] = b;
                }
            }
        }
        return 1;
    }
    if (c->blend_inplace) {
        zvp_dexp_blend_t mode = c->blend_mode;
        for (int y = 0; y < rh; ++y) {
            int dy = (int)rect->top + y;
            if (dy < 0 || dy >= c->h) continue;
            for (int x = 0; x < rw; ++x) {
                int dx = (int)rect->left + x;
                if (dx < 0 || dx >= c->w) continue;
                const uint8_t *sp = src + ((size_t)y * (size_t)rw + (size_t)x) * 3u;
                uint8_t *dp = c->rgb + ((size_t)dy * (size_t)c->w + (size_t)dx) * 3u;
                dp[0] = zvp_dexp_blend_channel(dp[0], sp[2], mode);
                dp[1] = zvp_dexp_blend_channel(dp[1], sp[1], mode);
                dp[2] = zvp_dexp_blend_channel(dp[2], sp[0], mode);
            }
        }
        return 1;
    }
    if ((int)rect->right < c->w && (int)rect->bottom < c->h) {
        /* 内部完整 MCU 块快速路径：行指针递增，零边界判断、零乘法 */
        const uint8_t *sp = src;
        uint8_t *drow = c->rgb + ((size_t)rect->top * (size_t)c->w + (size_t)rect->left) * 3u;
        const size_t stride = (size_t)c->w * 3u;
        for (int y = 0; y < rh; ++y) {
            uint8_t *dp = drow;
            for (int x = 0; x < rw; ++x) {
                /* ChaN TJpgDec JD_FORMAT=0 实际按 B,G,R 字节序输出，这里统一归一化为 RGB888 */
                dp[0] = sp[2];
                dp[1] = sp[1];
                dp[2] = sp[0];
                sp += 3;
                dp += 3;
            }
            drow += stride;
        }
        return 1;
    }
    for (int y = 0; y < rh; ++y) {
        int dy = (int)rect->top + y;
        if (dy < 0 || dy >= c->h) continue;
        for (int x = 0; x < rw; ++x) {
            int dx = (int)rect->left + x;
            if (dx < 0 || dx >= c->w) continue;
            const uint8_t *sp = src + ((size_t)y * (size_t)rw + (size_t)x) * 3u;
            uint8_t *dp = c->rgb + ((size_t)dy * (size_t)c->w + (size_t)dx) * 3u;
            /* ChaN TJpgDec JD_FORMAT=0 实际按 B,G,R 字节序输出，这里统一归一化为 RGB888 */
            dp[0] = sp[2];
            dp[1] = sp[1];
            dp[2] = sp[0];
        }
    }
    return 1;
}

typedef struct jd_run_result {
    int out_w;
    int out_h;
    int rc;
} jd_run_result_t;

static int jd_decode_common(JDEC *jd, int scale, jd_dec_ctx_t *c,
                            uint8_t **out_rgb, int *out_w, int *out_h)
{
    if (scale < 0 || scale > 3) return -EINVAL;
    int ow = (int)jd->width >> scale;
    int oh = (int)jd->height >> scale;
    if (ow <= 0 || oh <= 0) return -EINVAL;
    uint8_t *rgb = (uint8_t *)malloc((size_t)ow * (size_t)oh * 3u);
    if (!rgb) return -ENOMEM;
    c->rgb = rgb;
    c->w = ow;
    c->h = oh;
    c->ds_shift = (scale == 1 || scale == 2) ? scale : 0;
    c->err = 0;
    uint8_t jd_sc = (scale == 1 || scale == 2) ? 0u : (uint8_t)scale;
    JRESULT jr = jd_decomp(jd, jd_out_rgb, jd_sc);
    if (jr != JDR_OK) {
        free(rgb);
        return (jr == JDR_INTR) ? -ECANCELED : -EINVAL;
    }
    *out_rgb = rgb;
    if (out_w) *out_w = ow;
    if (out_h) *out_h = oh;
    return 0;
}

int zvp_dexp_decode_jpeg_rgb(const uint8_t *jpg, size_t len, int scale,
                             uint8_t **out_rgb, int *out_w, int *out_h)
{
    if (!jpg || len < 4u || !out_rgb) return -EINVAL;
    *out_rgb = NULL;
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    jd_dec_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.src.data = jpg;
    c.src.len = len;
    JDEC jd;
    const size_t pool_sz = 20480u;
    uint8_t *pool = (uint8_t *)malloc(pool_sz);
    if (!pool) return -ENOMEM;
    JRESULT jr = jd_prepare(&jd, jd_mem_in, pool, pool_sz, &c);
    if (jr != JDR_OK) {
        free(pool);
        return -EINVAL;
    }
    int drc = jd_decode_common(&jd, scale, &c, out_rgb, out_w, out_h);
    free(pool);
    return drc;
}

/* ============================================================================
 * 9. 后台工作线程：分段读文件 / 元数据解析 / 鬼影 / 混合编码写盘
 * ========================================================================== */

struct dexp_stream {
    zvp_dexp_ctx_t *ctx;
    char path[ZVP_DEXP_PATH_MAX];
    size_t base_offset;
    size_t total_limit; /* 0 = 未知，读至 EOF */
    size_t fetch_pos;
    uint8_t buf[65536];
    size_t buf_pos;
    size_t buf_len;
};

static size_t dexp_stream_read_bytes(dexp_stream_t *s, uint8_t *buff, size_t ndata)
{
    if (!s || !s->ctx) return 0;
    if (__atomic_load_n(&s->ctx->job_cancel, __ATOMIC_ACQUIRE)) return 0;
    if (!buff) {
        size_t rem_buf = s->buf_len - s->buf_pos;
        if (ndata <= rem_buf) {
            s->buf_pos += ndata;
            return ndata;
        }
        ndata -= rem_buf;
        s->buf_pos = s->buf_len = 0u;
        if (s->total_limit && s->fetch_pos + ndata > s->total_limit) {
            ndata = s->total_limit > s->fetch_pos ? (s->total_limit - s->fetch_pos) : 0u;
        }
        s->fetch_pos += ndata;
        return ndata;
    }
    size_t got = 0u;
    while (got < ndata) {
        if (s->buf_pos == s->buf_len) {
            if (s->total_limit && s->fetch_pos >= s->total_limit) break;
            size_t want = sizeof(s->buf);
            if (s->total_limit) {
                size_t rem = s->total_limit - s->fetch_pos;
                if (want > rem) want = rem;
            }
            size_t rd = 0u;
            int rc = s->ctx->ops.read_sd_range(s->path, s->base_offset + s->fetch_pos,
                                               s->buf, want, &rd);
            if (rc != 0 || rd == 0u) break;
            if (rd > want) rd = want;
            s->fetch_pos += rd;
            s->buf_len = rd;
            s->buf_pos = 0u;
        }
        size_t take = s->buf_len - s->buf_pos;
        if (take > ndata - got) take = ndata - got;
        memcpy(buff + got, s->buf + s->buf_pos, take);
        s->buf_pos += take;
        got += take;
    }
    return got;
}

static void dexp_release_ghost(zvp_dexp_ctx_t *ctx);
static void *dexp_alloc(zvp_dexp_ctx_t *ctx, size_t size)
{
    if (size == 0u) return NULL;
    if (ctx && ctx->ops.alloc) return ctx->ops.alloc(size);
    return malloc(size);
}

static void dexp_free(zvp_dexp_ctx_t *ctx, void *ptr)
{
    if (!ptr) return;
    if (ctx && ctx->ops.free) ctx->ops.free(ptr);
    else free(ptr);
}

static int dexp_stream_decode_rgb(zvp_dexp_ctx_t *ctx,
                                  const char *path, size_t base_offset, size_t limit,
                                  int scale, uint8_t **out_rgb, int *out_w, int *out_h)
{
    dexp_stream_t *st = (dexp_stream_t *)dexp_alloc(ctx, sizeof(*st));
    if (!st) return -ENOMEM;
    memset(st, 0, sizeof(*st));
    st->ctx = ctx;
    snprintf(st->path, sizeof(st->path), "%s", path);
    st->base_offset = base_offset;
    st->total_limit = limit;
    JDEC jd;
    uint8_t *pool = (uint8_t *)dexp_alloc(ctx, 20480u);
    if (!pool) {
        dexp_free(ctx, st);
        return -ENOMEM;
    }
    jd_dec_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.stream = st;
    c.cancel = &ctx->job_cancel;
    JRESULT jr = jd_prepare(&jd, jd_mem_in, pool, 20480u, &c);
    if (jr != JDR_OK) {
        dexp_free(ctx, pool);
        dexp_free(ctx, st);
        return -EINVAL;
    }
    int ow = (int)jd.width >> scale;
    int oh = (int)jd.height >> scale;
    if (scale < 0 || scale > 3 || ow <= 0 || oh <= 0) {
        dexp_free(ctx, pool);
        dexp_free(ctx, st);
        return -EINVAL;
    }
    uint8_t *rgb = (uint8_t *)dexp_alloc(ctx, (size_t)ow * (size_t)oh * 3u);
    if (!rgb) {
        dexp_free(ctx, pool);
        dexp_free(ctx, st);
        return -ENOMEM;
    }
    c.rgb = rgb;
    c.w = ow;
    c.h = oh;
    c.ds_shift = (scale == 1 || scale == 2) ? scale : 0;
    uint8_t jd_sc = (scale == 1 || scale == 2) ? 0u : (uint8_t)scale;
    JRESULT dr = jd_decomp(&jd, jd_out_rgb, jd_sc);
    dexp_free(ctx, pool);
    dexp_free(ctx, st);
    if (dr != JDR_OK) {
        dexp_free(ctx, rgb);
        return (dr == JDR_INTR) ? -ECANCELED : -EINVAL;
    }
    *out_rgb = rgb;
    if (out_w) *out_w = ow;
    if (out_h) *out_h = oh;
    return 0;
}

static int dexp_probe_file_jpeg(zvp_dexp_ctx_t *ctx, const char *path, size_t off,
                                uint16_t *out_w, uint16_t *out_h)
{
    uint8_t head[8192];
    size_t got = 0u;
    int rc = ctx->ops.read_sd_range(path, off, head, sizeof(head), &got);
    if (rc != 0 || got < 8u) return -1;
    if (!jpeg_probe_span(head, got, out_w, out_h)) return -1;
    return 0;
}

static int dexp_read_file_meta(zvp_dexp_ctx_t *ctx, const char *path,
                               zvp_dexp_jpeg_meta_t *out)
{
    memset(out, 0, sizeof(*out));
    out->orientation = 1u;
    const size_t head_cap = 131072u;
    uint8_t *head = (uint8_t *)dexp_alloc(ctx, head_cap);
    if (!head) return -ENOMEM;
    size_t got = 0u;
    int rc = ctx->ops.read_sd_range(path, 0u, head, head_cap, &got);
    if (rc != 0 || got < 4u) {
        dexp_free(ctx, head);
        return -EIO;
    }
    jpeg_marker_info_t mi;
    jpeg_walk_markers(head, got, 0u, &mi);
    if (!mi.has_sof) {
        dexp_free(ctx, head);
        return -EINVAL;
    }
    out->width = mi.width;
    out->height = mi.height;
    if (mi.has_app1) {
        out->has_app1 = true;
        out->app1_offset = mi.app1_offset;
        out->app1_len = mi.app1_len;
        if (mi.app1_offset + mi.app1_len <= got) {
            out->orientation = exif_orientation_from_payload(head + mi.app1_offset, mi.app1_len);
        } else if (mi.app1_len <= 65535u) {
            uint8_t *ab = (uint8_t *)dexp_alloc(ctx, mi.app1_len);
            if (ab) {
                size_t ag = 0u;
                if (ctx->ops.read_sd_range(path, mi.app1_offset, ab, mi.app1_len, &ag) == 0 &&
                    ag == mi.app1_len) {
                    out->orientation = exif_orientation_from_payload(ab, ag);
                }
                dexp_free(ctx, ab);
            }
        }
    }
    dexp_free(ctx, head);

    /* 1) MPF 候选优先 */
    for (int i = 0; i < mi.mpf_count; ++i) {
        size_t off = mi.mpf[i].offset;
        size_t sz = mi.mpf[i].size;
        uint8_t sig[4];
        size_t sg = 0u;
        if (ctx->ops.read_sd_range(path, off, sig, 4u, &sg) != 0 || sg < 4u) continue;
        if (sig[0] != 0xFFu || sig[1] != 0xD8u) continue;
        uint16_t pw = 0u, ph = 0u;
        if (dexp_probe_file_jpeg(ctx, path, off, &pw, &ph) != 0) continue;
        if ((uint32_t)pw * (uint32_t)ph < 320u * 240u) continue;
        out->has_preview = true;
        out->preview_offset = off;
        out->preview_len = sz;
        out->preview_w = pw;
        out->preview_h = ph;
        return 0;
    }

    /* 2) 流式扫描内嵌 SOI/EOI，选最大有效内嵌 JPEG（排除 EXIF 缩略图） */
    size_t best_off = 0u;
    uint32_t best_area = 0u;
    uint16_t best_w = 0u, best_h = 0u;
    if (ctx->ops.scan_jpeg_offsets) {
        uint64_t cands[32];
        int ncands = 0;
        if (ctx->ops.scan_jpeg_offsets(path, 2u, cands, 32, &ncands) == 0 && ncands > 0) {
            for (int i = 0; i < ncands; ++i) {
                if (__atomic_load_n(&ctx->job_cancel, __ATOMIC_ACQUIRE)) break;
                size_t abs = (size_t)cands[i];
                uint16_t pw = 0u, ph = 0u;
                if (dexp_probe_file_jpeg(ctx, path, abs, &pw, &ph) != 0) continue;
                uint32_t area = (uint32_t)pw * (uint32_t)ph;
                if (area < 320u * 240u) continue;
                if (area > best_area) {
                    best_area = area;
                    best_off = abs;
                    best_w = pw;
                    best_h = ph;
                }
            }
        }
    } else {
        /* 兜底路径（无单句柄扫描回调时）：窗口缓冲放在堆上，避免占用 64KB 线程栈 */
        uint8_t *window = (uint8_t *)dexp_alloc(ctx, 65536u + 2u);
        if (!window) return 0; /* 预览缺失时回退主图，不视为致命错误 */
        size_t pos = 0u;
        size_t tail_len = 0u;
        while (1) {
            if (__atomic_load_n(&ctx->job_cancel, __ATOMIC_ACQUIRE)) break;
            size_t cg = 0u;
            int rrc = ctx->ops.read_sd_range(path, pos, window + tail_len, 65536u, &cg);
            if (rrc != 0 || cg == 0u) break;
            size_t wlen = tail_len + cg;
            size_t base = pos - tail_len;
            for (size_t i = 0u; i + 2u < wlen; ++i) {
                if (window[i] == 0xFFu && window[i + 1u] == 0xD8u && window[i + 2u] == 0xFFu) {
                    size_t abs = base + i;
                    if (abs == 0u) continue;
                    uint16_t pw = 0u, ph = 0u;
                    if (dexp_probe_file_jpeg(ctx, path, abs, &pw, &ph) != 0) continue;
                    uint32_t area = (uint32_t)pw * (uint32_t)ph;
                    if (area < 320u * 240u) continue;
                    if (area > best_area) {
                        best_area = area;
                        best_off = abs;
                        best_w = pw;
                        best_h = ph;
                    }
                }
            }
            tail_len = wlen >= 2u ? 2u : wlen;
            if (tail_len > 0u) memmove(window, window + wlen - tail_len, tail_len);
            pos += cg;
            if (cg < 65536u) break;
        }
        dexp_free(ctx, window);
    }
    if (best_area > 0u) {
        out->has_preview = true;
        out->preview_offset = best_off;
        out->preview_len = 0u; /* 未知长度，按 EOI 流式读取 */
        out->preview_w = best_w;
        out->preview_h = best_h;
    }
    return 0;
}

static int dexp_read_exif_payload(zvp_dexp_ctx_t *ctx, const char *path,
                                  const zvp_dexp_jpeg_meta_t *meta,
                                  uint8_t **out, size_t *out_len)
{
    *out = NULL;
    *out_len = 0u;
    if (!meta->has_app1 || meta->app1_len < 14u || meta->app1_len > 65535u) return 0;
    uint8_t *buf = (uint8_t *)dexp_alloc(ctx, meta->app1_len);
    if (!buf) return -ENOMEM;
    size_t got = 0u;
    int rc = ctx->ops.read_sd_range(path, meta->app1_offset, buf, meta->app1_len, &got);
    if (rc != 0 || got < meta->app1_len) {
        dexp_free(ctx, buf);
        return -EIO;
    }
    *out = buf;
    *out_len = meta->app1_len;
    return 0;
}

static int dexp_decode_photo(zvp_dexp_ctx_t *ctx, const char *path,
                             const zvp_dexp_jpeg_meta_t *meta,
                             zvp_dexp_quality_t quality,
                             uint8_t **out_rgb, int *out_w, int *out_h)
{
    if (quality == ZVP_DEXP_QUALITY_HD) {
        /* 高清：主图 1/2 降采样（若分配失败由上层回退标准档） */
        return dexp_stream_decode_rgb(ctx, path, 0u, 0u, 1, out_rgb, out_w, out_h);
    }
    if (meta->has_preview && meta->preview_len > 0u &&
        meta->preview_len <= 2u * 1024u * 1024u) {
        /* 内嵌预览整块一次读：把 ~55 次 Fsys_Open/Seek/Close 压成 1 次 */
        uint8_t *preview = (uint8_t *)dexp_alloc(ctx, meta->preview_len);
        if (!preview) return -ENOMEM;
        size_t got = 0u;
        int rc = ctx->ops.read_sd_range(path, meta->preview_offset,
                                        preview, meta->preview_len, &got);
        if (rc == 0 && got == meta->preview_len &&
            __atomic_load_n(&ctx->job_cancel, __ATOMIC_ACQUIRE) == 0) {
            rc = zvp_dexp_decode_jpeg_rgb(preview, got, 0, out_rgb, out_w, out_h);
        } else if (rc == 0) {
            rc = -EIO;
        }
        dexp_free(ctx, preview);
        if (rc == 0) return 0;
        if (rc == -ENOMEM || rc == -ECANCELED) return rc;
        /* 预览损坏则继续回退流式主图 */
    } else if (meta->has_preview) {
        int rc = dexp_stream_decode_rgb(ctx, path, meta->preview_offset,
                                        meta->preview_len, 0, out_rgb, out_w, out_h);
        if (rc == 0) return 0;
        if (rc == -ENOMEM || rc == -ECANCELED) return rc;
        /* 预览损坏时回退主图 */
    }
    int scale = 3;
    for (int s = 0; s <= 3; ++s) {
        int64_t w = (int64_t)meta->width >> s;
        int64_t h = (int64_t)meta->height >> s;
        if (w > 0 && h > 0 && w * h <= 1800000LL) {
            scale = s;
            break;
        }
    }
    return dexp_stream_decode_rgb(ctx, path, 0u, 0u, scale, out_rgb, out_w, out_h);
}

static int dexp_extract_dsc_number(const char *path)
{
    if (!path) return 0;
    const char *base = path;
    for (const char *p = path; *p; ++p) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    size_t blen = strlen(base);
    size_t end = blen;
    for (size_t i = blen; i > 0u; --i) {
        if (base[i - 1u] == '.') {
            end = i - 1u;
            break;
        }
    }
    size_t start = end;
    while (start > 0u && base[start - 1u] >= '0' && base[start - 1u] <= '9') {
        start--;
    }
    if (start == end) return 0;
    int num = 0;
    for (size_t i = start; i < end; ++i) {
        num = num * 10 + (base[i] - '0');
    }
    return num < 0 ? 0 : num;
}

static void dexp_make_output_name(const char *p1, const char *p2, char *out, size_t cap)
{
    int n1 = dexp_extract_dsc_number(p1);
    int n2 = dexp_extract_dsc_number(p2);
    snprintf(out, cap, "DE_%04d_%04d.JPG", n1, n2);
}

/* 严格 DOS 8.3 文件名（供 FAT32 盘符回退，满足 Sony libInfraFsys 8.3 路径校验） */
static void dexp_make_output_name_83(const char *p1, const char *p2, int suffix,
                                     char *out, size_t cap)
{
    int n1 = dexp_extract_dsc_number(p1);
    int n2 = dexp_extract_dsc_number(p2);
    if (n1 < 0) n1 = 0;
    if (n2 < 0) n2 = 0;
    if (suffix <= 0) {
        snprintf(out, cap, "DE%04d%02d.JPG", n1 % 10000, n2 % 100);
    } else {
        snprintf(out, cap, "D%04d_%02d.JPG", n1 % 10000, suffix % 100);
    }
}

static char dexp_extract_drive_letter(const char *path)
{
    if (!path || !path[0] || path[1] != ':') return '\0';
    char c = path[0];
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    return (c >= 'A' && c <= 'Z') ? c : '\0';
}

static void dexp_append_suffix_name(char *name, size_t cap,
                                    const char *base_name, int suffix)
{
    if (!name || cap == 0u) return;
    size_t bl = base_name ? strlen(base_name) : 0u;
    size_t ext_len = 0u;
    if (bl >= 4u && strcmp(base_name + bl - 4u, ".JPG") == 0) ext_len = 4u;
    size_t stem_len = bl - ext_len;
    if (stem_len > cap - 1u) stem_len = cap - 1u;
    if (stem_len > 0u) memcpy(name, base_name, stem_len);
    size_t pos = stem_len;
    int n = snprintf(name + pos, cap - pos, "_%d%s", suffix, ext_len ? ".JPG" : "");
    (void)n;
}

static int dexp_write_output(zvp_dexp_ctx_t *ctx, const char *p1, const char *p2,
                             const uint8_t *jpg, size_t jpg_len,
                             char *out_name, size_t name_cap,
                             char *out_path, size_t path_cap)
{
    char base_name[ZVP_DEXP_NAME_MAX];
    dexp_make_output_name(p1, p2, base_name, sizeof(base_name));

    /* 优先写入原片所在盘符（例如 SD 卡在 B: 时避免先盲写 A: 虚拟盘） */
    char src_drv = dexp_extract_drive_letter(p1);
    if (src_drv == '\0') src_drv = dexp_extract_drive_letter(p2);
    const char *dirs[2];
    const char *roots[2];
    if (src_drv == 'B') {
        dirs[0] = ZVP_DEXP_DIR_B;       dirs[1] = ZVP_DEXP_DIR_A;
        roots[0] = ZVP_DEXP_DIR_ROOT_B; roots[1] = ZVP_DEXP_DIR_ROOT_A;
    } else {
        dirs[0] = ZVP_DEXP_DIR_A;       dirs[1] = ZVP_DEXP_DIR_B;
        roots[0] = ZVP_DEXP_DIR_ROOT_A; roots[1] = ZVP_DEXP_DIR_ROOT_B;
    }

    for (int d = 0; d < 2; ++d) {
        if (ctx->ops.mkdir) {
            (void)ctx->ops.mkdir(roots[d]);
            (void)ctx->ops.mkdir(dirs[d]);
        }
        bool use_83 = false;
        for (int pass = 0; pass < 2; ++pass) {
            bool retry_83 = false;
            for (int suffix = 0; suffix < 100; ++suffix) {
                char name[ZVP_DEXP_NAME_MAX];
                if (use_83) {
                    dexp_make_output_name_83(p1, p2, suffix, name, sizeof(name));
                } else if (suffix == 0) {
                    snprintf(name, sizeof(name), "%s", base_name);
                } else {
                    dexp_append_suffix_name(name, sizeof(name), base_name, suffix);
                }
                char full[ZVP_DEXP_PATH_MAX];
                snprintf(full, sizeof(full), "%s/%s", dirs[d], name);
                if (ctx->ops.file_exists && ctx->ops.file_exists(full)) continue;
                int rc = ctx->ops.write_sd_file ? ctx->ops.write_sd_file(dirs[d], full, jpg, jpg_len)
                                                : -ENOSYS;
                if (rc == 0) {
                    snprintf(out_name, name_cap, "%s", name);
                    snprintf(out_path, path_cap, "%s", full);
                    return 0;
                }
                if (ctx->ops.log_msg) {
                    char logb[ZVP_DEXP_PATH_MAX + 96u];
                    snprintf(logb, sizeof(logb),
                             "[dexp] write failed dir=%s path=%s rc=%d len=%zu",
                             dirs[d], full, rc, jpg_len);
                    ctx->ops.log_msg(logb);
                }
                if (!use_83 && rc == ZVP_FSYS_ERR_INVALID_PATH) {
                    /* FAT32 盘符拒绝长名 DE_0468_0469.JPG (0x80000041)：在同目录切 8.3 短名重试 */
                    use_83 = true;
                    retry_83 = true;
                }
                break;
            }
            if (!retry_83) break;
        }
    }
    return -EIO;
}

/* 仅用于双曝合成的流式原地混合：同尺寸直接把第 2 张 MCU 块混进 a，峰值内存砍半（36MB -> 18MB）。
 * 若尺寸不同返回 -EXDEV，由上层回退常规双缓冲双线性重采样混合。 */
static int dexp_stream_decode_and_blend_inplace(zvp_dexp_ctx_t *ctx,
                                                const char *path, size_t base_offset, size_t limit,
                                                int scale, uint8_t *a, int aw, int ah,
                                                zvp_dexp_blend_t mode)
{
    dexp_stream_t *st = (dexp_stream_t *)dexp_alloc(ctx, sizeof(*st));
    if (!st) return -ENOMEM;
    memset(st, 0, sizeof(*st));
    st->ctx = ctx;
    snprintf(st->path, sizeof(st->path), "%s", path);
    st->base_offset = base_offset;
    st->total_limit = limit;
    uint8_t *pool = (uint8_t *)dexp_alloc(ctx, 20480u);
    if (!pool) {
        dexp_free(ctx, st);
        return -ENOMEM;
    }
    JDEC jd;
    jd_dec_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.stream = st;
    c.cancel = &ctx->job_cancel;
    JRESULT jr = jd_prepare(&jd, jd_mem_in, pool, 20480u, &c);
    if (jr != JDR_OK) {
        dexp_free(ctx, pool);
        dexp_free(ctx, st);
        return -EINVAL;
    }
    int ow = (int)jd.width >> scale;
    int oh = (int)jd.height >> scale;
    if (ow != aw || oh != ah) {
        dexp_free(ctx, pool);
        dexp_free(ctx, st);
        return -EXDEV;
    }
    c.rgb = a;
    c.w = aw;
    c.h = ah;
    c.ds_shift = (scale == 1 || scale == 2) ? scale : 0;
    c.blend_inplace = true;
    c.blend_mode = mode;
    uint8_t jd_sc = (scale == 1 || scale == 2) ? 0u : (uint8_t)scale;
    JRESULT dr = jd_decomp(&jd, jd_out_rgb, jd_sc);
    dexp_free(ctx, pool);
    dexp_free(ctx, st);
    if (dr != JDR_OK) {
        return (dr == JDR_INTR) ? -ECANCELED : -EINVAL;
    }
    return 0;
}

static int dexp_blend_second_photo(zvp_dexp_ctx_t *ctx, const char *path2,
                                   const zvp_dexp_jpeg_meta_t *m2,
                                   zvp_dexp_quality_t quality,
                                   uint8_t *a, int aw, int ah,
                                   zvp_dexp_blend_t mode)
{
    int scale = 0;
    size_t base_off = 0u, limit = 0u;
    if (quality == ZVP_DEXP_QUALITY_HD) {
        scale = 1;
    } else if (m2->has_preview) {
        base_off = m2->preview_offset;
        limit = m2->preview_len;
        scale = 0;
    } else {
        scale = 3;
        for (int s = 0; s <= 3; ++s) {
            int64_t w = (int64_t)m2->width >> s;
            int64_t h = (int64_t)m2->height >> s;
            if (w > 0 && h > 0 && w * h <= 1800000LL) {
                scale = s;
                break;
            }
        }
    }
    /* 先尝试流式原地混合（同尺寸零额外内存）；若尺寸不同再回退双缓冲重采样。
     * 注意：因流式原地混合会就地修改 a，故尺寸不匹配时 jd_out_rgb 尚未被调用，a 完好无损。 */
    int rc = dexp_stream_decode_and_blend_inplace(ctx, path2, base_off, limit, scale, a, aw, ah, mode);
    if (rc == 0 || rc == -ECANCELED) return rc;
    if (rc != -EXDEV) return rc;

    uint8_t *b = NULL;
    int bw = 0, bh = 0;
    rc = dexp_decode_photo(ctx, path2, m2, quality, &b, &bw, &bh);
    if (rc != 0) return rc;
    zvp_dexp_blend_inplace(a, aw, ah, b, bw, bh, mode);
    dexp_free(ctx, b);
    return 0;
}

static int dexp_blend_uyvy_cb(uint8_t *dst_uyvy, const uint8_t *src_uyvy,
                              int w, int h, void *ctx)
{
    zvp_dexp_blend_t mode = *(const zvp_dexp_blend_t *)ctx;
    zvp_dexp_blend_uyvy_inplace(dst_uyvy, src_uyvy, w, h, mode);
    return 0;
}

static uint8_t *dexp_wrap_app1_segment(const uint8_t *payload, size_t plen, size_t *out_len)
{
    if (out_len) *out_len = 0u;
    if (!payload || plen < 6u || plen > 65533u) return NULL;
    uint8_t *seg = (uint8_t *)malloc(plen + 4u);
    if (!seg) return NULL;
    uint16_t seglen = (uint16_t)(plen + 2u);
    seg[0] = 0xFFu;
    seg[1] = 0xE1u;
    seg[2] = (uint8_t)(seglen >> 8);
    seg[3] = (uint8_t)(seglen & 0xFFu);
    memcpy(seg + 4u, payload, plen);
    if (out_len) *out_len = plen + 4u;
    return seg;
}

static int dexp_job_decode_ghost(zvp_dexp_ctx_t *ctx)
{
    uint64_t t0 = dexp_mono_us();
    uint8_t alpha = zvp_dexp_alpha_pct_byte(ctx->job_cfg.ghost_alpha_pct);
    if (alpha == 0u) {
        /* 后台线程不触碰 UI 回调；ghost_buf 释放与 LVGL 解绑统一留在 UI 线程执行 */
        ctx->ghost_ready = false;
        ctx->ghost_alpha_byte = 0u;
        return 0;
    }
    zvp_dexp_jpeg_meta_t meta;
    int rc = dexp_read_file_meta(ctx, ctx->job_path1, &meta);
    if (rc != 0) return rc;
    if (__atomic_load_n(&ctx->job_cancel, __ATOMIC_ACQUIRE)) return -ECANCELED;

    uint8_t *rgb = NULL;
    int dw = 0, dh = 0;
    int used_hw = 0;
    uint64_t t_rd = t0, t_dec = t0;
    if (meta.has_preview && meta.preview_len > 0u &&
        meta.preview_len <= 2u * 1024u * 1024u) {
        /* 整块一次读内嵌预览，减少 Fsys_Open/Seek/Close 次数 */
        uint8_t *preview = (uint8_t *)dexp_alloc(ctx, meta.preview_len);
        if (!preview) return -ENOMEM;
        size_t got = 0u;
        rc = ctx->ops.read_sd_range(ctx->job_path1, meta.preview_offset,
                                    preview, meta.preview_len, &got);
        t_rd = dexp_mono_us();
        if (rc == 0 && got == meta.preview_len &&
            __atomic_load_n(&ctx->job_cancel, __ATOMIC_ACQUIRE) == 0) {
            if (ctx->ops.hw_decode_jpg_rgb &&
                meta.preview_w == 1920u && meta.preview_h == 1080u &&
                got > 4096u && got <= 0x0fff00u) {
                if (ctx->ops.hw_decode_jpg_rgb(preview, got, 480, 270, &rgb, &dw, &dh) == 0 &&
                    rgb && dw > 0 && dh > 0) {
                    used_hw = 1;
                    rc = 0;
                } else {
                    rc = -1;
                }
            } else {
                rc = -1;
            }
            if (rc != 0) {
                rc = zvp_dexp_decode_jpeg_rgb(preview, got, 0, &rgb, &dw, &dh);
            }
        } else if (rc == 0) {
            rc = -EIO;
        }
        dexp_free(ctx, preview);
        if (rc == -ENOMEM || rc == -ECANCELED) return rc;
    } else {
        rc = -ENOENT;
    }
    if (rc != 0) {
        size_t base_off = 0u, limit = 0u;
        int scale = 0;
        if (meta.has_preview) {
            base_off = meta.preview_offset;
            limit = meta.preview_len;
            scale = 0;
        } else {
            scale = 0;
            while (scale < 3 && (((int)meta.width >> scale) > 1600 ||
                                 ((int)meta.height >> scale) > 1600)) {
                scale++;
            }
        }
        rc = dexp_stream_decode_rgb(ctx, ctx->job_path1, base_off, limit, scale, &rgb, &dw, &dh);
        if (rc != 0) return rc;
    }
    t_dec = dexp_mono_us();
    if (__atomic_load_n(&ctx->job_cancel, __ATOMIC_ACQUIRE)) {
        dexp_free(ctx, rgb);
        return -ECANCELED;
    }
    if (!ctx->ghost_buf) {
        ctx->ghost_buf = (uint16_t *)dexp_alloc(ctx, ZVP_DEXP_GHOST_RGB565_BYTES);
        if (!ctx->ghost_buf) {
            dexp_free(ctx, rgb);
            return -ENOMEM;
        }
    }
    int gw = 0, gh = 0, gox = 0, goy = 0;
    /* Live View 始终以传感器物理方向显示，鬼影必须按 orientation=1 生成才能与实时取景重合（Issue #197） */
    int brc = zvp_dexp_build_ghost_rgb565(rgb, dw, dh, 1,
                                          (int)ZVP_DEXP_GHOST_W, (int)ZVP_DEXP_GHOST_H,
                                          ctx->ghost_buf, &gw, &gh, &gox, &goy);
    dexp_free(ctx, rgb);
    if (brc != 0) return brc;
    uint64_t t_end = dexp_mono_us();
    if (ctx->ops.log_msg) {
        char logb[160];
        snprintf(logb, sizeof(logb),
                 "[dexp] ghost %dx%d->%dx%d orient=%u(raw) (rd=%u dec=%u bld=%u total=%u) hw=%d",
                 dw, dh, gw, gh, (unsigned)meta.orientation,
                 (unsigned)dexp_us_to_ms(t0, t_rd),
                 (unsigned)dexp_us_to_ms(t_rd, t_dec),
                 (unsigned)dexp_us_to_ms(t_dec, t_end),
                 (unsigned)dexp_us_to_ms(t0, t_end),
                 used_hw);
        ctx->ops.log_msg(logb);
    }
    ctx->ghost_alpha_byte = alpha;
    ctx->ghost_orientation = meta.orientation;
    ctx->ghost_src_w = (uint16_t)(dw > 65535 ? 65535 : dw);
    ctx->ghost_src_h = (uint16_t)(dh > 65535 ? 65535 : dh);
    ctx->ghost_w = (uint16_t)gw;
    ctx->ghost_h = (uint16_t)gh;
    ctx->ghost_x = (int16_t)gox;
    ctx->ghost_y = (int16_t)goy;
    ctx->ghost_ready = true;
    ctx->ghost_generation++;
    return 0;
}

static int dexp_try_hw_blend_uyvy(zvp_dexp_ctx_t *ctx,
                                  const zvp_dexp_jpeg_meta_t *m1,
                                  const zvp_dexp_jpeg_meta_t *m2,
                                  const uint8_t *exif_src, size_t exif_src_len,
                                  zvp_dexp_blend_t mode,
                                  uint64_t t0, uint64_t t_meta,
                                  bool used_fallback,
                                  int *out_rc)
{
    if (!ctx->ops.hw_blend_jpg_uyvy ||
        !m1->has_preview || !m2->has_preview ||
        m1->preview_w != 1920u || m1->preview_h != 1080u ||
        m2->preview_w != 1920u || m2->preview_h != 1080u ||
        m1->preview_len <= 4096u || m1->preview_len > 0x0fff00u ||
        m2->preview_len <= 4096u || m2->preview_len > 0x0fff00u) {
        return -1;
    }
    uint8_t *p1 = (uint8_t *)dexp_alloc(ctx, m1->preview_len);
    uint8_t *p2 = (uint8_t *)dexp_alloc(ctx, m2->preview_len);
    if (!p1 || !p2) {
        dexp_free(ctx, p1);
        dexp_free(ctx, p2);
        return -1;
    }
    size_t g1 = 0u, g2 = 0u;
    uint64_t t_r0 = dexp_mono_us();
    int r1 = ctx->ops.read_sd_range(ctx->job_path1, m1->preview_offset, p1, m1->preview_len, &g1);
    int r2 = ctx->ops.read_sd_range(ctx->job_path2, m2->preview_offset, p2, m2->preview_len, &g2);
    uint64_t t_rd = dexp_mono_us();
    if (r1 != 0 || g1 != m1->preview_len || r2 != 0 || g2 != m2->preview_len ||
        __atomic_load_n(&ctx->job_cancel, __ATOMIC_ACQUIRE) != 0) {
        dexp_free(ctx, p1);
        dexp_free(ctx, p2);
        return -1;
    }
    uint8_t *exif_out = NULL;
    size_t exif_out_len = 0u;
    (void)zvp_dexp_exif_build_app1(exif_src, exif_src_len, 1920u, 1080u,
                                   ZVP_DEXP_SOFTWARE_TAG, &exif_out, &exif_out_len);
    size_t app1_seg_len = 0u;
    uint8_t *app1_seg = dexp_wrap_app1_segment(exif_out, exif_out_len, &app1_seg_len);
    free(exif_out);

    uint8_t *jpg = NULL;
    size_t jpg_len = 0u;
    uint64_t t_xc0 = dexp_mono_us();
    int xrc = ctx->ops.hw_blend_jpg_uyvy(p1, g1, p2, g2, 90,
                                         app1_seg, app1_seg_len,
                                         dexp_blend_uyvy_cb, &mode,
                                         &jpg, &jpg_len);
    uint64_t t_xc1 = dexp_mono_us();
    free(app1_seg);
    dexp_free(ctx, p1);
    dexp_free(ctx, p2);
    if (xrc != 0 || !jpg || jpg_len == 0u) {
        free(jpg);
        return -1;
    }
    if (__atomic_load_n(&ctx->job_cancel, __ATOMIC_ACQUIRE)) {
        free(jpg);
        *out_rc = -ECANCELED;
        return 0;
    }
    uint64_t t_w0 = dexp_mono_us();
    int rc = dexp_write_output(ctx, ctx->job_path1, ctx->job_path2, jpg, jpg_len,
                               ctx->job_out_name, sizeof(ctx->job_out_name),
                               ctx->job_out_path, sizeof(ctx->job_out_path));
    uint64_t t_w1 = dexp_mono_us();
    free(jpg);
    ctx->job_used_fallback = used_fallback;
    if (ctx->ops.log_msg) {
        char logb[220];
        snprintf(logb, sizeof(logb),
                 "[dexp] blend 1920x1080 mode=%s (meta=%u rd=%u xc=%u wr=%u total=%u) hw=1 ehw=1 xc=1 fb=%d rc=%d",
                 zvp_dexp_blend_name(mode),
                 (unsigned)dexp_us_to_ms(t0, t_meta),
                 (unsigned)dexp_us_to_ms(t_r0, t_rd),
                 (unsigned)dexp_us_to_ms(t_xc0, t_xc1),
                 (unsigned)dexp_us_to_ms(t_w0, t_w1),
                 (unsigned)dexp_us_to_ms(t0, t_w1),
                 used_fallback ? 1 : 0, rc);
        ctx->ops.log_msg(logb);
    }
    *out_rc = rc;
    return 0;
}

static int dexp_job_blend(zvp_dexp_ctx_t *ctx)
{
    uint64_t t0 = dexp_mono_us();
    zvp_dexp_jpeg_meta_t m1, m2;
    int rc = dexp_read_file_meta(ctx, ctx->job_path1, &m1);
    if (rc != 0) return rc;
    rc = dexp_read_file_meta(ctx, ctx->job_path2, &m2);
    if (rc != 0) return rc;
    if (__atomic_load_n(&ctx->job_cancel, __ATOMIC_ACQUIRE)) return -ECANCELED;

    uint8_t *exif_src = NULL;
    size_t exif_src_len = 0u;
    (void)dexp_read_exif_payload(ctx, ctx->job_path1, &m1, &exif_src, &exif_src_len);

    zvp_dexp_quality_t q = (zvp_dexp_quality_t)ctx->job_cfg.quality;
    zvp_dexp_blend_t mode = (zvp_dexp_blend_t)ctx->job_cfg.blend_mode;
    uint64_t t_meta = dexp_mono_us();
    int hw_dec = 0, hw_enc = 0, hw_xc = 0;
    uint32_t ms_dec = 0u, ms_bld = 0u, ms_enc = 0u, ms_wr = 0u;

    /* 快速通道 1：STANDARD 档且两图均为 1920x1080 内嵌预览 -> 全链路 BIONZ X 硬件 UYVY 直通 */
    if (q == ZVP_DEXP_QUALITY_STANDARD) {
        int hrc = 0;
        if (dexp_try_hw_blend_uyvy(ctx, &m1, &m2, exif_src, exif_src_len, mode,
                                   t0, t_meta, false, &hrc) == 0) {
            if (exif_src) dexp_free(ctx, exif_src);
            return hrc;
        }
    }

    uint8_t *a = NULL;
    int aw = 0, ah = 0;
    bool used_fallback = false;
    uint64_t t_d0 = dexp_mono_us();
    if (q == ZVP_DEXP_QUALITY_HD) {
        int r1 = dexp_decode_photo(ctx, ctx->job_path1, &m1, ZVP_DEXP_QUALITY_HD, &a, &aw, &ah);
        if (r1 == -ECANCELED) {
            if (exif_src) dexp_free(ctx, exif_src);
            return r1;
        }
        if (r1 == 0) {
            int r2 = dexp_blend_second_photo(ctx, ctx->job_path2, &m2, ZVP_DEXP_QUALITY_HD,
                                             a, aw, ah, mode);
            if (r2 != 0) {
                dexp_free(ctx, a);
                a = NULL;
                if (r2 == -ECANCELED) {
                    if (exif_src) dexp_free(ctx, exif_src);
                    return -ECANCELED;
                }
                used_fallback = true;
                q = ZVP_DEXP_QUALITY_STANDARD;
            }
        } else {
            used_fallback = true;
            q = ZVP_DEXP_QUALITY_STANDARD;
        }
    }
    /* HD 回退到 STANDARD 时，同样优先尝试全链路 BIONZ X 硬件直通，避免掉回慢速软解 */
    if (!a && used_fallback && q == ZVP_DEXP_QUALITY_STANDARD) {
        int hrc = 0;
        if (dexp_try_hw_blend_uyvy(ctx, &m1, &m2, exif_src, exif_src_len, mode,
                                   t0, t_meta, true, &hrc) == 0) {
            if (exif_src) dexp_free(ctx, exif_src);
            return hrc;
        }
    }
    if (!a) {
        rc = dexp_decode_photo(ctx, ctx->job_path1, &m1, q, &a, &aw, &ah);
        if (rc != 0) {
            if (exif_src) dexp_free(ctx, exif_src);
            return rc;
        }
        rc = dexp_blend_second_photo(ctx, ctx->job_path2, &m2, q, a, aw, ah, mode);
        if (rc != 0) {
            dexp_free(ctx, a);
            if (exif_src) dexp_free(ctx, exif_src);
            return rc;
        }
    }
    uint64_t t_d1 = dexp_mono_us();
    ms_dec = dexp_us_to_ms(t_d0, t_d1);
    if (__atomic_load_n(&ctx->job_cancel, __ATOMIC_ACQUIRE)) {
        dexp_free(ctx, a);
        if (exif_src) dexp_free(ctx, exif_src);
        return -ECANCELED;
    }

    uint8_t *exif_out = NULL;
    size_t exif_out_len = 0u;
    rc = zvp_dexp_exif_build_app1(exif_src, exif_src_len, (uint32_t)aw, (uint32_t)ah,
                                  ZVP_DEXP_SOFTWARE_TAG, &exif_out, &exif_out_len);
    if (exif_src) dexp_free(ctx, exif_src);
    if (rc != 0) {
        dexp_free(ctx, a);
        return rc;
    }
    if (__atomic_load_n(&ctx->job_cancel, __ATOMIC_ACQUIRE)) {
        dexp_free(ctx, a);
        free(exif_out);
        return -ECANCELED;
    }

    uint8_t *jpg = NULL;
    size_t jpg_len = 0u;
    uint64_t t_e0 = dexp_mono_us();
    if (aw == 1920 && ah == 1080 && ctx->ops.hw_encode_jpg_rgb) {
        size_t app1_seg_len = 0u;
        uint8_t *app1_seg = dexp_wrap_app1_segment(exif_out, exif_out_len, &app1_seg_len);
        if (ctx->ops.hw_encode_jpg_rgb(a, aw, ah, 90, app1_seg, app1_seg_len, &jpg, &jpg_len) == 0 &&
            jpg && jpg_len > 0u) {
            hw_enc = 1;
            rc = 0;
        } else {
            free(jpg);
            jpg = NULL;
            jpg_len = 0u;
            rc = -1;
        }
        free(app1_seg);
    } else {
        rc = -1;
    }
    if (rc != 0) {
        rc = zvp_dexp_encode_jpeg(a, aw, ah, 90, 420, exif_out, exif_out_len, &jpg, &jpg_len);
    }
    uint64_t t_e1 = dexp_mono_us();
    ms_enc = dexp_us_to_ms(t_e0, t_e1);
    dexp_free(ctx, a);
    free(exif_out);
    if (rc != 0 || !jpg) return rc ? rc : -ENOMEM;
    if (__atomic_load_n(&ctx->job_cancel, __ATOMIC_ACQUIRE)) {
        free(jpg);
        return -ECANCELED;
    }
    uint64_t t_w0 = dexp_mono_us();
    rc = dexp_write_output(ctx, ctx->job_path1, ctx->job_path2, jpg, jpg_len,
                           ctx->job_out_name, sizeof(ctx->job_out_name),
                           ctx->job_out_path, sizeof(ctx->job_out_path));
    uint64_t t_w1 = dexp_mono_us();
    ms_wr = dexp_us_to_ms(t_w0, t_w1);
    free(jpg);
    ctx->job_used_fallback = used_fallback;
    if (ctx->ops.log_msg) {
        char logb[200];
        snprintf(logb, sizeof(logb),
                 "[dexp] blend %dx%d mode=%s (meta=%u decbld=%u bld=%u enc=%u wr=%u total=%u) hw=%d ehw=%d xc=%d rc=%d",
                 aw, ah, zvp_dexp_blend_name(mode),
                 (unsigned)dexp_us_to_ms(t0, t_meta),
                 (unsigned)ms_dec, (unsigned)ms_bld, (unsigned)ms_enc, (unsigned)ms_wr,
                 (unsigned)dexp_us_to_ms(t0, t_w1),
                 hw_dec, hw_enc, hw_xc, rc);
        ctx->ops.log_msg(logb);
    }
    return rc;
}

static void *dexp_worker_main(void *arg)
{
    zvp_dexp_ctx_t *ctx = (zvp_dexp_ctx_t *)arg;
    pthread_mutex_lock(&ctx->sync_mutex);
    for (;;) {
        while (!ctx->worker_stop && !ctx->job_pending) {
            pthread_cond_wait(&ctx->sync_cond, &ctx->sync_mutex);
        }
        if (ctx->worker_stop) break;
        ctx->job_pending = false;
        ctx->job_active = true;
        int kind = ctx->job_kind;
        __atomic_store_n(&ctx->job_cancel, 0, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&ctx->sync_mutex);

        int rc;
        if (__atomic_load_n(&ctx->job_cancel, __ATOMIC_ACQUIRE)) {
            rc = -ECANCELED;
        } else if (kind == 1) {
            rc = dexp_job_decode_ghost(ctx);
        } else if (kind == 2) {
            rc = dexp_job_blend(ctx);
        } else {
            rc = -EINVAL;
        }

        pthread_mutex_lock(&ctx->sync_mutex);
        ctx->job_rc = rc;
        ctx->job_active = false;
        ctx->job_done = true;
        pthread_cond_broadcast(&ctx->sync_cond);
    }
    pthread_mutex_unlock(&ctx->sync_mutex);
    return NULL;
}

static int dexp_ensure_worker(zvp_dexp_ctx_t *ctx)
{
    if (!ctx || !ctx->sync_ready) return -EINVAL;
    if (ctx->worker_started) return 0;
    pthread_mutex_lock(&ctx->sync_mutex);
    ctx->worker_stop = false;
    ctx->job_pending = false;
    ctx->job_active = false;
    ctx->job_done = false;
    pthread_mutex_unlock(&ctx->sync_mutex);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    (void)pthread_attr_setstacksize(&attr, 512u * 1024u);
    int rc = pthread_create(&ctx->worker_thread, &attr, dexp_worker_main, ctx);
    pthread_attr_destroy(&attr);
    if (rc != 0) return -rc;
    ctx->worker_started = true;
    return 0;
}

static void dexp_stop_worker(zvp_dexp_ctx_t *ctx)
{
    if (!ctx || !ctx->worker_started) return;
    pthread_mutex_lock(&ctx->sync_mutex);
    __atomic_store_n(&ctx->job_cancel, 1, __ATOMIC_RELEASE);
    ctx->worker_stop = true;
    ctx->job_pending = false;
    pthread_cond_broadcast(&ctx->sync_cond);
    pthread_mutex_unlock(&ctx->sync_mutex);
    (void)pthread_join(ctx->worker_thread, NULL);
    ctx->worker_started = false;
    ctx->job_active = false;
    ctx->job_pending = false;
    ctx->job_done = false;
}

static int dexp_start_job(zvp_dexp_ctx_t *ctx, int kind, uint64_t now_ms)
{
    int rc = dexp_ensure_worker(ctx);
    if (rc != 0) return rc;
    pthread_mutex_lock(&ctx->sync_mutex);
    ctx->job_kind = kind;
    ctx->job_is_manual = false;
    ctx->job_done = false;
    ctx->job_rc = 0;
    ctx->job_out_name[0] = '\0';
    ctx->job_out_path[0] = '\0';
    ctx->job_used_fallback = false;
    ctx->job_cfg = ctx->cfg;
    if (kind == 1) {
        snprintf(ctx->job_path1, sizeof(ctx->job_path1), "%s", ctx->first_path);
        ctx->job_path2[0] = '\0';
    } else {
        snprintf(ctx->job_path1, sizeof(ctx->job_path1), "%s", ctx->first_path);
        snprintf(ctx->job_path2, sizeof(ctx->job_path2), "%s", ctx->second_path);
    }
    ctx->job_start_ms = now_ms;
    __atomic_store_n(&ctx->job_cancel, 0, __ATOMIC_RELEASE);
    ctx->job_pending = true;
    pthread_cond_broadcast(&ctx->sync_cond);
    pthread_mutex_unlock(&ctx->sync_mutex);
    return 0;
}

int zvp_dexp_start_preview_blend(zvp_dexp_ctx_t *ctx, const char *path1,
                                  const char *path2, uint64_t now_ms)
{
    if (!ctx || !ctx->initialized || !path1 || !path1[0] || !path2 || !path2[0]) {
        return -EINVAL;
    }
    if (ctx->manual_blending || ctx->state == ZVP_DEXP_BLENDING ||
        ctx->state == ZVP_DEXP_DECODE_GHOST) {
        return -EBUSY;
    }
    int rc = dexp_ensure_worker(ctx);
    if (rc != 0) return rc;
    pthread_mutex_lock(&ctx->sync_mutex);
    if (ctx->job_active || ctx->job_pending) {
        pthread_mutex_unlock(&ctx->sync_mutex);
        return -EBUSY;
    }
    ctx->job_kind = 2;
    ctx->job_is_manual = true;
    ctx->job_done = false;
    ctx->job_rc = 0;
    ctx->job_out_name[0] = '\0';
    ctx->job_out_path[0] = '\0';
    ctx->job_used_fallback = false;
    ctx->job_cfg = ctx->cfg;
    snprintf(ctx->job_path1, sizeof(ctx->job_path1), "%s", path1);
    snprintf(ctx->job_path2, sizeof(ctx->job_path2), "%s", path2);
    ctx->job_start_ms = now_ms;
    ctx->blend_start_ms = now_ms;
    ctx->manual_blending = true;
    ctx->manual_done_flag = false;
    __atomic_store_n(&ctx->job_cancel, 0, __ATOMIC_RELEASE);
    ctx->job_pending = true;
    pthread_cond_broadcast(&ctx->sync_cond);
    pthread_mutex_unlock(&ctx->sync_mutex);
    return 0;
}

/* ============================================================================
 * 10. 状态机实现
 * ========================================================================== */

static void dexp_log(zvp_dexp_ctx_t *ctx, const char *msg)
{
    if (ctx && ctx->ops.log_msg && msg) ctx->ops.log_msg(msg);
}

static void dexp_log_mem_stage(zvp_dexp_ctx_t *ctx, const char *stage)
{
#if !defined(ZVP_HOST_TEST)
    if (!ctx || !ctx->ops.log_msg || !stage) return;
    FILE *fp = fopen("/proc/meminfo", "r");
    if (!fp) return;
    unsigned long mem_free = 0ul, cached = 0ul;
    char line[128];
    int got = 0;
    while (got < 2 && fgets(line, sizeof(line), fp)) {
        if (sscanf(line, "MemFree: %lu kB", &mem_free) == 1) {
            got++;
        } else if (sscanf(line, "Cached: %lu kB", &cached) == 1) {
            got++;
        }
    }
    fclose(fp);
    char logb[128];
    snprintf(logb, sizeof(logb), "[dexp] mem(%s) free=%lukB cached=%lukB",
             stage, mem_free, cached);
    dexp_log(ctx, logb);
#else
    (void)ctx;
    (void)stage;
#endif
}

static void dexp_set_status(zvp_dexp_ctx_t *ctx, const char *msg)
{
    if (ctx && msg) snprintf(ctx->status_msg, sizeof(ctx->status_msg), "%s", msg);
}

static void dexp_set_toast(zvp_dexp_ctx_t *ctx, uint64_t now_ms, const char *msg)
{
    if (!ctx || !msg) return;
    snprintf(ctx->toast_msg, sizeof(ctx->toast_msg), "%s", msg);
    ctx->toast_until_ms = now_ms + ZVP_DEXP_TOAST_MS;
}

static void dexp_release_ghost(zvp_dexp_ctx_t *ctx)
{
    if (!ctx) return;
    if (ctx->ghost_buf) {
        /* UI 线程必须先解绑 LVGL 图像源再 free，否则下一帧仍可能读取已释放像素 */
        if (ctx->ops.before_ghost_free) {
            ctx->ops.before_ghost_free();
        }
        dexp_free(ctx, ctx->ghost_buf);
        ctx->ghost_buf = NULL;
    }
    ctx->ghost_ready = false;
    ctx->ghost_generation++;
}

static void dexp_reset_capture(zvp_dexp_ctx_t *ctx)
{
    if (!ctx) return;
    ctx->write_pending = false;
    ctx->path_seen = false;
    ctx->write_seq_ms = 0u;
    ctx->path_seen_ms = 0u;
    ctx->pending_jpg_path[0] = '\0';
    zvp_dexp_reset_noted_jpg();
}

static uint32_t dexp_read_write_seq(zvp_dexp_ctx_t *ctx)
{
    return (ctx && ctx->ops.get_write_still_seq) ? ctx->ops.get_write_still_seq() : 0u;
}

static bool dexp_poll_capture(zvp_dexp_ctx_t *ctx, uint64_t now_ms,
                              char *out_path, size_t cap, bool *out_timeout)
{
    if (out_timeout) *out_timeout = false;
    if (!ctx || !out_path || cap == 0u) return false;
    uint32_t seq = dexp_read_write_seq(ctx);
    if (!ctx->write_pending && seq != ctx->base_write_seq) {
        ctx->write_pending = true;
        ctx->write_seq_ms = now_ms;
    }
    if (!ctx->path_seen && ctx->ops.take_noted_jpg) {
        char p[ZVP_DEXP_PATH_MAX];
        if (ctx->ops.take_noted_jpg(p, sizeof(p)) && p[0]) {
            snprintf(ctx->pending_jpg_path, sizeof(ctx->pending_jpg_path), "%s", p);
            ctx->path_seen = true;
            ctx->path_seen_ms = now_ms;
        }
    }
    if (ctx->write_pending && ctx->path_seen) {
        uint64_t last = ctx->write_seq_ms > ctx->path_seen_ms ? ctx->write_seq_ms : ctx->path_seen_ms;
        if (now_ms >= last && (now_ms - last) >= ZVP_DEXP_QUIET_MS) {
            snprintf(out_path, cap, "%s", ctx->pending_jpg_path);
            dexp_reset_capture(ctx);
            return true;
        }
    }
    if (ctx->write_pending && !ctx->path_seen &&
        now_ms >= ctx->write_seq_ms &&
        (now_ms - ctx->write_seq_ms) >= ZVP_DEXP_CAPTURE_TIMEOUT_MS) {
        if (out_timeout) *out_timeout = true;
        ctx->base_write_seq = seq;
        dexp_reset_capture(ctx);
    }
    return false;
}

int zvp_dexp_init(zvp_dexp_ctx_t *ctx, const zvp_dexp_platform_ops_t *ops)
{
    if (!ctx) return -EINVAL;
    memset(ctx, 0, sizeof(*ctx));
    if (ops) ctx->ops = *ops;
    zvp_dexp_default_config(&ctx->cfg);
    if (pthread_mutex_init(&ctx->sync_mutex, NULL) != 0) return -EINVAL;
    if (pthread_cond_init(&ctx->sync_cond, NULL) != 0) {
        pthread_mutex_destroy(&ctx->sync_mutex);
        return -EINVAL;
    }
    ctx->sync_ready = true;
    ctx->state = ZVP_DEXP_IDLE;
    ctx->last_err = ZVP_DEXP_ERR_NONE;
    dexp_set_status(ctx, "idle");
    ctx->initialized = true;
    return 0;
}

void zvp_dexp_shutdown(zvp_dexp_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized) return;
    dexp_stop_worker(ctx);
    dexp_release_ghost(ctx);
    zvp_dexp_preview_clear_cache();
    ctx->manual_blending = false;
    ctx->manual_done_flag = false;
    if (ctx->sync_ready) {
        pthread_cond_destroy(&ctx->sync_cond);
        pthread_mutex_destroy(&ctx->sync_mutex);
        ctx->sync_ready = false;
    }
    ctx->state = ZVP_DEXP_IDLE;
    ctx->initialized = false;
}

int zvp_dexp_reset_factory(zvp_dexp_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized) return -EINVAL;
    (void)zvp_dexp_cancel(ctx, ZVP_DEXP_ERR_NONE);
    zvp_dexp_default_config(&ctx->cfg);
    ctx->last_err = ZVP_DEXP_ERR_NONE;
    dexp_set_status(ctx, "idle");
    return 0;
}

bool zvp_dexp_is_active(const zvp_dexp_ctx_t *ctx)
{
    return ctx && ctx->initialized && ctx->state != ZVP_DEXP_IDLE;
}

bool zvp_dexp_ghost_visible(const zvp_dexp_ctx_t *ctx)
{
    return ctx && ctx->initialized && ctx->state == ZVP_DEXP_ARMED_2 &&
           ctx->ghost_ready && ctx->ghost_buf != NULL &&
           ctx->ghost_alpha_byte != 0u && ctx->cfg.ghost_alpha_pct != 0u;
}

bool zvp_dexp_needs_fast_tick(const zvp_dexp_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx || !ctx->initialized) return false;
    if (ctx->manual_blending) return true;
    if (ctx->state == ZVP_DEXP_DECODE_GHOST || ctx->state == ZVP_DEXP_BLENDING) return true;
    if (ctx->toast_until_ms != 0u && now_ms < ctx->toast_until_ms) return true;
    return false;
}

void zvp_dexp_on_power_quiesce(zvp_dexp_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized) return;
    (void)zvp_dexp_cancel(ctx, ZVP_DEXP_ERR_CANCELED);
}

int zvp_dexp_arm(zvp_dexp_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx || !ctx->initialized) return -EINVAL;
    if (ctx->state != ZVP_DEXP_IDLE) return -EBUSY;
    if (ctx->ops.is_focus_bracket_running && ctx->ops.is_focus_bracket_running()) {
        ctx->last_err = ZVP_DEXP_ERR_FB_RUNNING;
        dexp_log(ctx, "[dexp] arm refused: focus bracket running");
        return -EBUSY;
    }
    if (ctx->ops.is_film_bracket_active && ctx->ops.is_film_bracket_active()) {
        ctx->last_err = ZVP_DEXP_ERR_FBRK_ACTIVE;
        dexp_log(ctx, "[dexp] arm refused: film bracket active");
        return -EBUSY;
    }
    if (ctx->ops.is_pose_active && ctx->ops.is_pose_active()) {
        ctx->last_err = ZVP_DEXP_ERR_POSE_ACTIVE;
        dexp_log(ctx, "[dexp] arm refused: pose guide active");
        return -EBUSY;
    }
    if (ctx->ops.is_playback_open && ctx->ops.is_playback_open()) {
        ctx->last_err = ZVP_DEXP_ERR_IN_PLAYBACK;
        dexp_log(ctx, "[dexp] arm refused: in playback");
        return -EPERM;
    }
    if (ctx->ops.is_movie_recording && ctx->ops.is_movie_recording()) {
        ctx->last_err = ZVP_DEXP_ERR_RECORDING;
        dexp_log(ctx, "[dexp] arm refused: movie recording");
        return -EPERM;
    }
    dexp_release_ghost(ctx);
    ctx->first_path[0] = '\0';
    ctx->second_path[0] = '\0';
    ctx->last_err = ZVP_DEXP_ERR_NONE;
    ctx->base_write_seq = dexp_read_write_seq(ctx);
    dexp_reset_capture(ctx);
    ctx->state = ZVP_DEXP_ARMED_1;
    ctx->state_enter_ms = now_ms;
    dexp_set_status(ctx, "armed 1/2");
    char logb[160];
    snprintf(logb, sizeof(logb), "[dexp] armed blend=%u alpha=%u q=%u seq=%u",
             (unsigned)ctx->cfg.blend_mode, (unsigned)ctx->cfg.ghost_alpha,
             (unsigned)ctx->cfg.quality, (unsigned)ctx->base_write_seq);
    dexp_log(ctx, logb);
    dexp_log_mem_stage(ctx, "arm");
    return 0;
}

int zvp_dexp_cancel(zvp_dexp_ctx_t *ctx, zvp_dexp_err_t err)
{
    if (!ctx || !ctx->initialized) return -EINVAL;
    zvp_dexp_state_t prev = ctx->state;
    dexp_stop_worker(ctx);
    dexp_release_ghost(ctx);
    ctx->first_path[0] = '\0';
    ctx->second_path[0] = '\0';
    dexp_reset_capture(ctx);
    ctx->state = ZVP_DEXP_IDLE;
    ctx->last_err = err;
    dexp_set_status(ctx, "idle");
    if (prev != ZVP_DEXP_IDLE || err != ZVP_DEXP_ERR_NONE) {
        char logb[128];
        snprintf(logb, sizeof(logb), "[dexp] cancel from=%s err=%s(%d)",
                 zvp_dexp_state_name(prev), zvp_dexp_err_name(err), (int)err);
        dexp_log(ctx, logb);
    }
    return 0;
}

int zvp_dexp_rewind_first(zvp_dexp_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx || !ctx->initialized) return -EINVAL;
    if (ctx->state == ZVP_DEXP_ARMED_2 || ctx->state == ZVP_DEXP_DECODE_GHOST) {
        if (ctx->worker_started) dexp_stop_worker(ctx);
        dexp_release_ghost(ctx);
        ctx->first_path[0] = '\0';
        ctx->last_err = ZVP_DEXP_ERR_NONE;
        ctx->base_write_seq = dexp_read_write_seq(ctx);
        dexp_reset_capture(ctx);
        ctx->state = ZVP_DEXP_ARMED_1;
        ctx->state_enter_ms = now_ms;
        dexp_set_status(ctx, "armed 1/2 (retake)");
        dexp_log(ctx, "[dexp] rewind first shot -> ARMED_1");
        return 0;
    }
    if (ctx->state == ZVP_DEXP_ARMED_1) return 0;
    return -EBUSY;
}

bool zvp_dexp_tick(zvp_dexp_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx || !ctx->initialized) return false;
    zvp_dexp_state_t prev_state = ctx->state;
    zvp_dexp_err_t prev_err = ctx->last_err;
    bool prev_ghost = ctx->ghost_ready;
    uint64_t prev_toast = ctx->toast_until_ms;

    if (ctx->toast_until_ms != 0u && now_ms >= ctx->toast_until_ms) {
        ctx->toast_until_ms = 0u;
    }

    /* 机内预览台手动发起的后台合成完成收尾（独立于拍摄武装状态机） */
    if (ctx->manual_blending) {
        bool mdone = false;
        int mrc = 0;
        char oname[ZVP_DEXP_NAME_MAX];
        char opath[ZVP_DEXP_PATH_MAX];
        pthread_mutex_lock(&ctx->sync_mutex);
        if (ctx->job_done && ctx->job_is_manual) {
            mdone = true;
            mrc = ctx->job_rc;
            snprintf(oname, sizeof(oname), "%s", ctx->job_out_name);
            snprintf(opath, sizeof(opath), "%s", ctx->job_out_path);
            ctx->job_done = false;
            ctx->job_is_manual = false;
        }
        pthread_mutex_unlock(&ctx->sync_mutex);
        if (mdone) {
            ctx->manual_blending = false;
            ctx->manual_done_flag = true;
            if (mrc == 0) {
                ctx->last_err = ZVP_DEXP_ERR_NONE;
                snprintf(ctx->last_output_name, sizeof(ctx->last_output_name), "%s", oname);
                snprintf(ctx->last_output_path, sizeof(ctx->last_output_path), "%s", opath);
                ctx->last_blend_ms = (now_ms >= ctx->blend_start_ms)
                                         ? (uint32_t)(now_ms - ctx->blend_start_ms)
                                         : 0u;
                char toast[128];
                snprintf(toast, sizeof(toast), "%s (%ums)", oname, (unsigned)ctx->last_blend_ms);
                dexp_set_toast(ctx, now_ms, toast);
                char logb[ZVP_DEXP_PATH_MAX + 64u];
                snprintf(logb, sizeof(logb), "[dexp] preview blended -> %s (%ums)",
                         opath, (unsigned)ctx->last_blend_ms);
                dexp_log(ctx, logb);
            } else {
                ctx->last_err = (mrc == -ENOMEM) ? ZVP_DEXP_ERR_ALLOC_FAILED : ZVP_DEXP_ERR_WRITE_FAILED;
                dexp_set_toast(ctx, now_ms, "预览合成保存失败");
                dexp_log(ctx, "[dexp] preview blend failed");
            }
            return true;
        }
    }

    if (ctx->state == ZVP_DEXP_IDLE) {
        return prev_toast != ctx->toast_until_ms;
    }

    if (ctx->ops.is_playback_open && ctx->ops.is_playback_open()) {
        (void)zvp_dexp_cancel(ctx, ZVP_DEXP_ERR_PLAYBACK_ENTER);
        return true;
    }

    switch (ctx->state) {
    case ZVP_DEXP_ARMED_1: {
        char path[ZVP_DEXP_PATH_MAX];
        bool timeout = false;
        if (dexp_poll_capture(ctx, now_ms, path, sizeof(path), &timeout)) {
            snprintf(ctx->first_path, sizeof(ctx->first_path), "%s", path);
            ctx->second_path[0] = '\0';
            int rc = dexp_start_job(ctx, 1, now_ms);
            if (rc != 0) {
                ctx->last_err = ZVP_DEXP_ERR_ALLOC_FAILED;
                ctx->first_path[0] = '\0';
                ctx->base_write_seq = dexp_read_write_seq(ctx);
                dexp_reset_capture(ctx);
                dexp_log(ctx, "[dexp] start ghost job failed");
            } else {
                ctx->state = ZVP_DEXP_DECODE_GHOST;
                ctx->state_enter_ms = now_ms;
                dexp_set_status(ctx, "decode ghost");
                char logb[ZVP_DEXP_PATH_MAX + 32u];
                snprintf(logb, sizeof(logb), "[dexp] shot1 captured: %s", path);
                dexp_log(ctx, logb);
            }
        } else if (timeout) {
            ctx->last_err = ZVP_DEXP_ERR_NO_JPG;
            dexp_set_status(ctx, "no jpg (raw mode?)");
            dexp_set_toast(ctx, now_ms, "未检测到 JPG（纯 RAW 模式？）");
            dexp_log(ctx, "[dexp] no JPG captured for shot1 (RAW mode?)");
        }
        break;
    }

    case ZVP_DEXP_DECODE_GHOST: {
        bool done = false;
        int rc = 0;
        pthread_mutex_lock(&ctx->sync_mutex);
        if (ctx->job_done) {
            done = true;
            rc = ctx->job_rc;
            ctx->job_done = false;
        }
        pthread_mutex_unlock(&ctx->sync_mutex);
        if (done) {
            if (rc == 0) {
                ctx->last_err = ZVP_DEXP_ERR_NONE;
                ctx->state = ZVP_DEXP_ARMED_2;
                ctx->state_enter_ms = now_ms;
                ctx->base_write_seq = dexp_read_write_seq(ctx);
                dexp_reset_capture(ctx);
                dexp_set_status(ctx, "armed 2/2");
                dexp_log(ctx, "[dexp] ghost ready -> ARMED_2");
                dexp_log_mem_stage(ctx, "ghost_ready");
            } else {
                ctx->last_err = (rc == -ENOMEM) ? ZVP_DEXP_ERR_ALLOC_FAILED : ZVP_DEXP_ERR_DECODE_FAILED;
                dexp_release_ghost(ctx);
                ctx->first_path[0] = '\0';
                ctx->state = ZVP_DEXP_ARMED_1;
                ctx->state_enter_ms = now_ms;
                ctx->base_write_seq = dexp_read_write_seq(ctx);
                dexp_reset_capture(ctx);
                dexp_set_status(ctx, "ghost decode failed");
                dexp_set_toast(ctx, now_ms, "鬼影提取失败，请重拍第 1 张");
                dexp_log(ctx, "[dexp] ghost decode failed");
            }
        }
        break;
    }

    case ZVP_DEXP_ARMED_2: {
        char path[ZVP_DEXP_PATH_MAX];
        bool timeout = false;
        if (dexp_poll_capture(ctx, now_ms, path, sizeof(path), &timeout)) {
            snprintf(ctx->second_path, sizeof(ctx->second_path), "%s", path);
            dexp_release_ghost(ctx);
            int rc = dexp_start_job(ctx, 2, now_ms);
            if (rc != 0) {
                ctx->last_err = ZVP_DEXP_ERR_ALLOC_FAILED;
                ctx->state = ZVP_DEXP_ARMED_1;
                ctx->base_write_seq = dexp_read_write_seq(ctx);
                dexp_reset_capture(ctx);
                dexp_log(ctx, "[dexp] start blend job failed");
            } else {
                ctx->state = ZVP_DEXP_BLENDING;
                ctx->state_enter_ms = now_ms;
                ctx->blend_start_ms = now_ms;
                dexp_set_status(ctx, "blending");
                char logb[ZVP_DEXP_PATH_MAX + 32u];
                snprintf(logb, sizeof(logb), "[dexp] shot2 captured: %s", path);
                dexp_log(ctx, logb);
                dexp_log_mem_stage(ctx, "blend_start");
            }
        } else if (timeout) {
            ctx->last_err = ZVP_DEXP_ERR_NO_JPG_SECOND;
            dexp_set_status(ctx, "no jpg for shot2");
            dexp_set_toast(ctx, now_ms, "第 2 张未产生 JPG，请重拍");
            dexp_log(ctx, "[dexp] no JPG captured for shot2");
        }
        break;
    }

    case ZVP_DEXP_BLENDING: {
        bool done = false;
        int rc = 0;
        char out_name[ZVP_DEXP_NAME_MAX];
        char out_path[ZVP_DEXP_PATH_MAX];
        pthread_mutex_lock(&ctx->sync_mutex);
        if (ctx->job_done) {
            done = true;
            rc = ctx->job_rc;
            snprintf(out_name, sizeof(out_name), "%s", ctx->job_out_name);
            snprintf(out_path, sizeof(out_path), "%s", ctx->job_out_path);
            ctx->job_done = false;
        }
        pthread_mutex_unlock(&ctx->sync_mutex);
        if (done) {
            if (rc == 0) {
                ctx->last_err = ZVP_DEXP_ERR_NONE;
                snprintf(ctx->last_output_name, sizeof(ctx->last_output_name), "%s", out_name);
                snprintf(ctx->last_output_path, sizeof(ctx->last_output_path), "%s", out_path);
                ctx->last_blend_ms = (now_ms >= ctx->blend_start_ms)
                                         ? (uint32_t)(now_ms - ctx->blend_start_ms)
                                         : 0u;
                char toast[160];
                snprintf(toast, sizeof(toast), "%s (%ums)", out_name, (unsigned)ctx->last_blend_ms);
                dexp_set_toast(ctx, now_ms, toast);
                char logb[ZVP_DEXP_PATH_MAX + 64u];
                snprintf(logb, sizeof(logb), "[dexp] blended -> %s (%ums)",
                         out_path, (unsigned)ctx->last_blend_ms);
                dexp_log(ctx, logb);
                dexp_log_mem_stage(ctx, "blend_done");
            } else {
                ctx->last_err = (rc == -ENOMEM) ? ZVP_DEXP_ERR_ALLOC_FAILED : ZVP_DEXP_ERR_WRITE_FAILED;
                dexp_set_toast(ctx, now_ms, "双重曝光合成失败");
                dexp_log(ctx, "[dexp] blend failed");
            }
            dexp_release_ghost(ctx);
            ctx->first_path[0] = '\0';
            ctx->second_path[0] = '\0';
            ctx->state = ZVP_DEXP_ARMED_1;
            ctx->state_enter_ms = now_ms;
            ctx->base_write_seq = dexp_read_write_seq(ctx);
            dexp_reset_capture(ctx);
            dexp_set_status(ctx, "armed 1/2");
        }
        break;
    }

    case ZVP_DEXP_IDLE:
    default:
        break;
    }

    return (ctx->state != prev_state) || (ctx->last_err != prev_err) ||
           (ctx->ghost_ready != prev_ghost) || (ctx->toast_until_ms != prev_toast);
}

/* ============================================================================
 * 11. UYVY 4:2:2 packed <-> RGB888 定点转换与 4 核 UYVY 域双图混合
 *     （BT.601 Full-Range，精确匹配 BIONZ X 硬件编码器 cs_1_0_0_0, MAE=0.542/255）
 * ========================================================================== */

static inline uint8_t dexp_u8(int v)
{
    if (v < 0) return 0u;
    if (v > 255) return 255u;
    return (uint8_t)v;
}

typedef struct dexp_uyvy_job {
    const uint8_t *src;
    uint8_t       *dst;
    int            w;
    int            y0;
    int            y1;
    zvp_dexp_blend_t mode;
} dexp_uyvy_job_t;

static void *dexp_uyvy_full_worker(void *arg)
{
    const dexp_uyvy_job_t *j = (const dexp_uyvy_job_t *)arg;
    const size_t src_stride = (size_t)j->w * 2u;
    const size_t dst_stride = (size_t)j->w * 3u;
    for (int y = j->y0; y < j->y1; ++y) {
        const uint8_t *sp = j->src + (size_t)y * src_stride;
        uint8_t *dp = j->dst + (size_t)y * dst_stride;
        for (int x = 0; x < j->w; x += 2) {
            int cb = (int)sp[0] - 128;
            int y0 = (int)sp[1];
            int cr = (int)sp[2] - 128;
            int y1 = (int)sp[3];
            int rd = (359 * cr + 128) >> 8;
            int gd = (88 * cb + 183 * cr + 128) >> 8;
            int bd = (454 * cb + 128) >> 8;
            dp[0] = dexp_u8(y0 + rd);
            dp[1] = dexp_u8(y0 - gd);
            dp[2] = dexp_u8(y0 + bd);
            dp[3] = dexp_u8(y1 + rd);
            dp[4] = dexp_u8(y1 - gd);
            dp[5] = dexp_u8(y1 + bd);
            sp += 4;
            dp += 6;
        }
    }
    return NULL;
}

void zvp_dexp_uyvy_to_rgb_full(const uint8_t *uyvy, int w, int h, uint8_t *out_rgb)
{
    if (!uyvy || !out_rgb || w <= 0 || (w & 1) != 0 || h <= 0) return;
    if (h < 128 || w < 320) {
        dexp_uyvy_job_t j = { uyvy, out_rgb, w, 0, h, ZVP_DEXP_BLEND_SCREEN };
        (void)dexp_uyvy_full_worker(&j);
        return;
    }
    dexp_uyvy_job_t jobs[4];
    pthread_t tids[3];
    bool spawned[3] = { false, false, false };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    (void)pthread_attr_setstacksize(&attr, 65536u);
    for (int i = 0; i < 4; ++i) {
        jobs[i].src = uyvy; jobs[i].dst = out_rgb; jobs[i].w = w;
        jobs[i].y0 = (i * h) / 4; jobs[i].y1 = ((i + 1) * h) / 4;
        jobs[i].mode = ZVP_DEXP_BLEND_SCREEN;
    }
    for (int i = 1; i < 4; ++i) {
        if (pthread_create(&tids[i - 1], &attr, dexp_uyvy_full_worker, &jobs[i]) == 0) spawned[i - 1] = true;
        else (void)dexp_uyvy_full_worker(&jobs[i]);
    }
    pthread_attr_destroy(&attr);
    (void)dexp_uyvy_full_worker(&jobs[0]);
    for (int i = 1; i < 4; ++i) if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
}

static void *dexp_uyvy_480_worker(void *arg)
{
    const dexp_uyvy_job_t *j = (const dexp_uyvy_job_t *)arg;
    const size_t stride = 1920u * 2u;
    for (int dy = j->y0; dy < j->y1; ++dy) {
        const uint8_t *r0 = j->src + (size_t)(dy * 4) * stride;
        const uint8_t *r1 = r0 + stride;
        const uint8_t *r2 = r1 + stride;
        const uint8_t *r3 = r2 + stride;
        uint8_t *dp = j->dst + (size_t)dy * 480u * 3u;
        for (int dx = 0; dx < 480; ++dx) {
            uint32_t su = (uint32_t)r0[0] + r0[4] + r1[0] + r1[4] +
                          r2[0] + r2[4] + r3[0] + r3[4];
            uint32_t sv = (uint32_t)r0[2] + r0[6] + r1[2] + r1[6] +
                          r2[2] + r2[6] + r3[2] + r3[6];
            uint32_t sy = (uint32_t)r0[1] + r0[3] + r0[5] + r0[7] +
                          r1[1] + r1[3] + r1[5] + r1[7] +
                          r2[1] + r2[3] + r2[5] + r2[7] +
                          r3[1] + r3[3] + r3[5] + r3[7];
            int y_v = (int)((sy + 8u) >> 4);
            int cb  = (int)((su + 4u) >> 3) - 128;
            int cr  = (int)((sv + 4u) >> 3) - 128;
            dp[0] = dexp_u8(y_v + ((359 * cr + 128) >> 8));
            dp[1] = dexp_u8(y_v - ((88 * cb + 183 * cr + 128) >> 8));
            dp[2] = dexp_u8(y_v + ((454 * cb + 128) >> 8));
            r0 += 8; r1 += 8; r2 += 8; r3 += 8;
            dp += 3;
        }
    }
    return NULL;
}

void zvp_dexp_uyvy_1080_to_480x270(const uint8_t *uyvy, uint8_t *out_rgb)
{
    if (!uyvy || !out_rgb) return;
    dexp_uyvy_job_t jobs[4];
    pthread_t tids[3];
    bool spawned[3] = { false, false, false };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    (void)pthread_attr_setstacksize(&attr, 65536u);
    for (int i = 0; i < 4; ++i) {
        jobs[i].src = uyvy; jobs[i].dst = out_rgb; jobs[i].w = 1920;
        jobs[i].y0 = (i * 270) / 4; jobs[i].y1 = ((i + 1) * 270) / 4;
        jobs[i].mode = ZVP_DEXP_BLEND_SCREEN;
    }
    for (int i = 1; i < 4; ++i) {
        if (pthread_create(&tids[i - 1], &attr, dexp_uyvy_480_worker, &jobs[i]) == 0) spawned[i - 1] = true;
        else (void)dexp_uyvy_480_worker(&jobs[i]);
    }
    pthread_attr_destroy(&attr);
    (void)dexp_uyvy_480_worker(&jobs[0]);
    for (int i = 1; i < 4; ++i) if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
}

static void *dexp_uyvy_640_worker(void *arg)
{
    const dexp_uyvy_job_t *j = (const dexp_uyvy_job_t *)arg;
    const size_t stride = 1920u * 2u;
    for (int dy = j->y0; dy < j->y1; ++dy) {
        const uint8_t *r0 = j->src + (size_t)(dy * 3) * stride;
        const uint8_t *r1 = r0 + stride;
        const uint8_t *r2 = r1 + stride;
        uint8_t *dp = j->dst + (size_t)dy * 640u * 3u;
        for (int dx = 0; dx < 640; dx += 2) {
            /* 两个相邻输出像素覆盖 6x3 源像素 = 3 个 UYVY macropixel（12 字节） */
            int sx = dx * 3;
            const uint8_t *p0 = r0 + (size_t)sx * 2u;
            const uint8_t *p1 = r1 + (size_t)sx * 2u;
            const uint8_t *p2 = r2 + (size_t)sx * 2u;

            /* 像素 0: 源 x=0,1,2 -> U0,V0 权重 2 + U1,V1 权重 1 */
            uint32_t sy0 = (uint32_t)p0[1] + p0[3] + p0[5] +
                           p1[1] + p1[3] + p1[5] +
                           p2[1] + p2[3] + p2[5];
            uint32_t su0 = ((uint32_t)p0[0] + p1[0] + p2[0]) * 2u + p0[4] + p1[4] + p2[4];
            uint32_t sv0 = ((uint32_t)p0[2] + p1[2] + p2[2]) * 2u + p0[6] + p1[6] + p2[6];
            int yv0 = (int)((sy0 + 4u) / 9u);
            int cb0 = (int)((su0 + 4u) / 9u) - 128;
            int cr0 = (int)((sv0 + 4u) / 9u) - 128;
            dp[0] = dexp_u8(yv0 + ((359 * cr0 + 128) >> 8));
            dp[1] = dexp_u8(yv0 - ((88 * cb0 + 183 * cr0 + 128) >> 8));
            dp[2] = dexp_u8(yv0 + ((454 * cb0 + 128) >> 8));

            /* 像素 1: 源 x=3,4,5 -> U1,V1 权重 1 + U2,V2 权重 2 */
            uint32_t sy1 = (uint32_t)p0[7] + p0[9] + p0[11] +
                           p1[7] + p1[9] + p1[11] +
                           p2[7] + p2[9] + p2[11];
            uint32_t su1 = (uint32_t)p0[4] + p1[4] + p2[4] + ((uint32_t)p0[8] + p1[8] + p2[8]) * 2u;
            uint32_t sv1 = (uint32_t)p0[6] + p1[6] + p2[6] + ((uint32_t)p0[10] + p1[10] + p2[10]) * 2u;
            int yv1 = (int)((sy1 + 4u) / 9u);
            int cb1 = (int)((su1 + 4u) / 9u) - 128;
            int cr1 = (int)((sv1 + 4u) / 9u) - 128;
            dp[3] = dexp_u8(yv1 + ((359 * cr1 + 128) >> 8));
            dp[4] = dexp_u8(yv1 - ((88 * cb1 + 183 * cr1 + 128) >> 8));
            dp[5] = dexp_u8(yv1 + ((454 * cb1 + 128) >> 8));
            dp += 6;
        }
    }
    return NULL;
}

void zvp_dexp_uyvy_1080_to_640x360(const uint8_t *uyvy, uint8_t *out_rgb)
{
    if (!uyvy || !out_rgb) return;
    dexp_uyvy_job_t jobs[4];
    pthread_t tids[3];
    bool spawned[3] = { false, false, false };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    (void)pthread_attr_setstacksize(&attr, 65536u);
    for (int i = 0; i < 4; ++i) {
        jobs[i].src = uyvy; jobs[i].dst = out_rgb; jobs[i].w = 1920;
        jobs[i].y0 = (i * 360) / 4; jobs[i].y1 = ((i + 1) * 360) / 4;
        jobs[i].mode = ZVP_DEXP_BLEND_SCREEN;
    }
    for (int i = 1; i < 4; ++i) {
        if (pthread_create(&tids[i - 1], &attr, dexp_uyvy_640_worker, &jobs[i]) == 0) spawned[i - 1] = true;
        else (void)dexp_uyvy_640_worker(&jobs[i]);
    }
    pthread_attr_destroy(&attr);
    (void)dexp_uyvy_640_worker(&jobs[0]);
    for (int i = 1; i < 4; ++i) if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
}

static void *dexp_rgb2uyvy_worker(void *arg)
{
    const dexp_uyvy_job_t *j = (const dexp_uyvy_job_t *)arg;
    const size_t dst_stride = 1920u * 2u;
    for (int y = j->y0; y < j->y1; ++y) {
        const uint8_t *sp = j->src + (size_t)y * 1920u * 3u;
        uint8_t *dp = j->dst + (size_t)y * dst_stride;
        for (int x = 0; x < 1920; x += 2) {
            int r0 = sp[0], g0 = sp[1], b0 = sp[2];
            int r1 = sp[3], g1 = sp[4], b1 = sp[5];
            int y0 = (19595 * r0 + 38470 * g0 + 7471 * b0 + 32768) >> 16;
            int y1 = (19595 * r1 + 38470 * g1 + 7471 * b1 + 32768) >> 16;
            int rm = (r0 + r1 + 1) >> 1;
            int gm = (g0 + g1 + 1) >> 1;
            int bm = (b0 + b1 + 1) >> 1;
            int cb = ((-11056 * rm - 21712 * gm + 32768 * bm + 32768) >> 16) + 128;
            int cr = (( 32768 * rm - 27440 * gm -  5328 * bm + 32768) >> 16) + 128;
            dp[0] = dexp_u8(cb);
            dp[1] = dexp_u8(y0);
            dp[2] = dexp_u8(cr);
            dp[3] = dexp_u8(y1);
            sp += 6;
            dp += 4;
        }
    }
    return NULL;
}

void zvp_dexp_rgb_to_uyvy_1080(const uint8_t *rgb, int w, int h, uint8_t *out_uyvy_1088)
{
    if (!rgb || !out_uyvy_1088 || w != 1920 || h != 1080) return;
    dexp_uyvy_job_t jobs[4];
    pthread_t tids[3];
    bool spawned[3] = { false, false, false };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    (void)pthread_attr_setstacksize(&attr, 65536u);
    for (int i = 0; i < 4; ++i) {
        jobs[i].src = rgb; jobs[i].dst = out_uyvy_1088; jobs[i].w = 1920;
        jobs[i].y0 = (i * 1080) / 4; jobs[i].y1 = ((i + 1) * 1080) / 4;
        jobs[i].mode = ZVP_DEXP_BLEND_SCREEN;
    }
    for (int i = 1; i < 4; ++i) {
        if (pthread_create(&tids[i - 1], &attr, dexp_rgb2uyvy_worker, &jobs[i]) == 0) spawned[i - 1] = true;
        else (void)dexp_rgb2uyvy_worker(&jobs[i]);
    }
    pthread_attr_destroy(&attr);
    (void)dexp_rgb2uyvy_worker(&jobs[0]);
    for (int i = 1; i < 4; ++i) if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
    const uint8_t *last_row = out_uyvy_1088 + 1079u * 1920u * 2u;
    for (int y = 1080; y < 1088; ++y) {
        memcpy(out_uyvy_1088 + (size_t)y * 1920u * 2u, last_row, 1920u * 2u);
    }
}

static void *dexp_blend_uyvy_worker(void *arg)
{
    const dexp_uyvy_job_t *j = (const dexp_uyvy_job_t *)arg;
    const size_t stride = (size_t)j->w * 2u;
    const zvp_dexp_blend_t mode = j->mode;
    if (mode == ZVP_DEXP_BLEND_AVERAGE) {
        for (int y = j->y0; y < j->y1; ++y) {
            uint8_t *dp = j->dst + (size_t)y * stride;
            const uint8_t *sp = j->src + (size_t)y * stride;
            for (size_t i = 0u; i < stride; ++i) {
                dp[i] = (uint8_t)(((uint32_t)dp[i] + (uint32_t)sp[i] + 1u) >> 1);
            }
        }
        return NULL;
    }
    if (mode == ZVP_DEXP_BLEND_WEIGHTED) {
        for (int y = j->y0; y < j->y1; ++y) {
            uint8_t *dp = j->dst + (size_t)y * stride;
            const uint8_t *sp = j->src + (size_t)y * stride;
            for (size_t i = 0u; i < stride; ++i) {
                dp[i] = (uint8_t)(((uint32_t)dp[i] * 166u + (uint32_t)sp[i] * 90u + 128u) >> 8);
            }
        }
        return NULL;
    }
    /* Screen / Lighten / Multiply：2 像素局部 BT.601 Full-Range 精确 RGB 混合 */
    for (int y = j->y0; y < j->y1; ++y) {
        uint8_t *dp = j->dst + (size_t)y * stride;
        const uint8_t *sp = j->src + (size_t)y * stride;
        for (int x = 0; x < j->w; x += 2) {
            int acb = (int)dp[0] - 128, ay0 = (int)dp[1], acr = (int)dp[2] - 128, ay1 = (int)dp[3];
            int bcb = (int)sp[0] - 128, by0 = (int)sp[1], bcr = (int)sp[2] - 128, by1 = (int)sp[3];
            int ard = (359 * acr + 128) >> 8, agd = (88 * acb + 183 * acr + 128) >> 8, abd = (454 * acb + 128) >> 8;
            int brd = (359 * bcr + 128) >> 8, bgd = (88 * bcb + 183 * bcr + 128) >> 8, bbd = (454 * bcb + 128) >> 8;

            uint8_t r0 = zvp_dexp_blend_channel(dexp_u8(ay0 + ard), dexp_u8(by0 + brd), mode);
            uint8_t g0 = zvp_dexp_blend_channel(dexp_u8(ay0 - agd), dexp_u8(by0 - bgd), mode);
            uint8_t b0 = zvp_dexp_blend_channel(dexp_u8(ay0 + abd), dexp_u8(by0 + bbd), mode);
            uint8_t r1 = zvp_dexp_blend_channel(dexp_u8(ay1 + ard), dexp_u8(by1 + brd), mode);
            uint8_t g1 = zvp_dexp_blend_channel(dexp_u8(ay1 - agd), dexp_u8(by1 - bgd), mode);
            uint8_t b1 = zvp_dexp_blend_channel(dexp_u8(ay1 + abd), dexp_u8(by1 + bbd), mode);

            int oy0 = (19595 * r0 + 38470 * g0 + 7471 * b0 + 32768) >> 16;
            int oy1 = (19595 * r1 + 38470 * g1 + 7471 * b1 + 32768) >> 16;
            int rm = ((int)r0 + (int)r1 + 1) >> 1;
            int gm = ((int)g0 + (int)g1 + 1) >> 1;
            int bm = ((int)b0 + (int)b1 + 1) >> 1;
            int ocb = ((-11056 * rm - 21712 * gm + 32768 * bm + 32768) >> 16) + 128;
            int ocr = (( 32768 * rm - 27440 * gm -  5328 * bm + 32768) >> 16) + 128;
            dp[0] = dexp_u8(ocb);
            dp[1] = dexp_u8(oy0);
            dp[2] = dexp_u8(ocr);
            dp[3] = dexp_u8(oy1);
            dp += 4;
            sp += 4;
        }
    }
    return NULL;
}

void zvp_dexp_blend_uyvy_inplace(uint8_t *dst_uyvy, const uint8_t *src_uyvy,
                                 int w, int h, zvp_dexp_blend_t mode)
{
    if (!dst_uyvy || !src_uyvy || w <= 0 || (w & 1) != 0 || h <= 0) return;
    if (mode >= ZVP_DEXP_BLEND_COUNT) mode = ZVP_DEXP_BLEND_SCREEN;
    if (h < 128 || w < 320) {
        dexp_uyvy_job_t j = { src_uyvy, dst_uyvy, w, 0, h, mode };
        (void)dexp_blend_uyvy_worker(&j);
        return;
    }
    dexp_uyvy_job_t jobs[4];
    pthread_t tids[3];
    bool spawned[3] = { false, false, false };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    (void)pthread_attr_setstacksize(&attr, 65536u);
    for (int i = 0; i < 4; ++i) {
        jobs[i].src = src_uyvy; jobs[i].dst = dst_uyvy; jobs[i].w = w;
        jobs[i].y0 = (i * h) / 4; jobs[i].y1 = ((i + 1) * h) / 4;
        jobs[i].mode = mode;
    }
    for (int i = 1; i < 4; ++i) {
        if (pthread_create(&tids[i - 1], &attr, dexp_blend_uyvy_worker, &jobs[i]) == 0) spawned[i - 1] = true;
        else (void)dexp_blend_uyvy_worker(&jobs[i]);
    }
    pthread_attr_destroy(&attr);
    (void)dexp_blend_uyvy_worker(&jobs[0]);
    for (int i = 1; i < 4; ++i) if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
}

/* ============================================================================
 * 12. 机内合成预览台：8 槽 LRU 缩略图缓存 + 加载 + 实时合成渲染 RGB565
 * ========================================================================== */

#define DEXP_PREV_CACHE_SLOTS 8u
typedef struct dexp_prev_cache_entry {
    char     path[ZVP_DEXP_PATH_MAX];
    uint8_t *rgb;
    int      w;
    int      h;
    uint8_t  orient;
    uint32_t stamp;
} dexp_prev_cache_entry_t;

static dexp_prev_cache_entry_t s_dexp_pcache[DEXP_PREV_CACHE_SLOTS];
static uint32_t                s_dexp_pcache_clock = 0u;

void zvp_dexp_preview_clear_cache(void)
{
    for (unsigned i = 0u; i < DEXP_PREV_CACHE_SLOTS; ++i) {
        free(s_dexp_pcache[i].rgb);
        memset(&s_dexp_pcache[i], 0, sizeof(s_dexp_pcache[i]));
    }
    s_dexp_pcache_clock = 0u;
}

static bool dexp_pcache_get(const char *path, int max_w, int max_h,
                            uint8_t **out_rgb, int *out_w, int *out_h, uint8_t *out_orient)
{
    for (unsigned i = 0u; i < DEXP_PREV_CACHE_SLOTS; ++i) {
        dexp_prev_cache_entry_t *e = &s_dexp_pcache[i];
        if (!e->rgb || strcmp(e->path, path) != 0) continue;
        if (e->w > max_w || e->h > max_h) continue;
        size_t bytes = (size_t)e->w * (size_t)e->h * 3u;
        uint8_t *cp = (uint8_t *)malloc(bytes);
        if (!cp) return false;
        memcpy(cp, e->rgb, bytes);
        e->stamp = ++s_dexp_pcache_clock;
        *out_rgb = cp;
        *out_w = e->w;
        *out_h = e->h;
        if (out_orient) *out_orient = e->orient;
        return true;
    }
    return false;
}

static void dexp_pcache_put(const char *path, const uint8_t *rgb, int w, int h, uint8_t orient)
{
    if (!path || !path[0] || !rgb || w <= 0 || h <= 0) return;
    unsigned victim = 0u;
    uint32_t oldest = UINT32_MAX;
    for (unsigned i = 0u; i < DEXP_PREV_CACHE_SLOTS; ++i) {
        if (s_dexp_pcache[i].rgb && strcmp(s_dexp_pcache[i].path, path) == 0) {
            victim = i;
            break;
        }
        if (!s_dexp_pcache[i].rgb) {
            victim = i;
            break;
        }
        if (s_dexp_pcache[i].stamp < oldest) {
            oldest = s_dexp_pcache[i].stamp;
            victim = i;
        }
    }
    size_t bytes = (size_t)w * (size_t)h * 3u;
    uint8_t *cp = (uint8_t *)malloc(bytes);
    if (!cp) return;
    memcpy(cp, rgb, bytes);
    dexp_prev_cache_entry_t *e = &s_dexp_pcache[victim];
    free(e->rgb);
    e->rgb = cp;
    snprintf(e->path, sizeof(e->path), "%s", path);
    e->w = w;
    e->h = h;
    e->orient = orient;
    e->stamp = ++s_dexp_pcache_clock;
}

int zvp_dexp_list_jpgs(zvp_dexp_ctx_t *ctx, char (*out_paths)[ZVP_DEXP_PATH_MAX], int max_cnt)
{
    if (!ctx || !ctx->ops.list_jpgs || !out_paths || max_cnt <= 0) return 0;
    return ctx->ops.list_jpgs(out_paths, max_cnt);
}

static uint8_t *dexp_scale_orient_rgb(const uint8_t *src, int sw, int sh,
                                      uint8_t orient, int max_w, int max_h,
                                      int *out_dw, int *out_dh)
{
    if (orient < 1 || orient > 8) orient = 1;
    int ow = exif_orient_swaps(orient) ? sh : sw;
    int oh = exif_orient_swaps(orient) ? sw : sh;
    int dw = 0, dh = 0, ox = 0, oy = 0;
    calc_fit_rect(ow, oh, max_w, max_h, &dw, &dh, &ox, &oy);
    (void)ox; (void)oy;
    uint8_t *dst = (uint8_t *)malloc((size_t)dw * (size_t)dh * 3u);
    if (!dst) return NULL;
    if (orient == 1 && dw == sw && dh == sh) {
        memcpy(dst, src, (size_t)dw * (size_t)dh * 3u);
    } else {
        /* 精确 Area/Box 平均缩小（消除最近邻摩尔纹与锯齿） */
        for (int dy = 0; dy < dh; ++dy) {
            int oy0 = (int)(((int64_t)dy * oh) / dh);
            int oy1 = (int)(((int64_t)(dy + 1) * oh) / dh);
            if (oy1 <= oy0) oy1 = oy0 + 1;
            if (oy1 > oh) oy1 = oh;
            uint8_t *drow = dst + (size_t)dy * (size_t)dw * 3u;
            for (int dx = 0; dx < dw; ++dx) {
                int ox0 = (int)(((int64_t)dx * ow) / dw);
                int ox1 = (int)(((int64_t)(dx + 1) * ow) / dw);
                if (ox1 <= ox0) ox1 = ox0 + 1;
                if (ox1 > ow) ox1 = ow;
                uint32_t sr = 0u, sg = 0u, sb = 0u, cnt = 0u;
                for (int oy_i = oy0; oy_i < oy1; ++oy_i) {
                    for (int ox_i = ox0; ox_i < ox1; ++ox_i) {
                        int sx = 0, sy = 0;
                        orient_inverse(orient, sw, sh, ox_i, oy_i, &sx, &sy);
                        if (sx < 0) sx = 0; else if (sx >= sw) sx = sw - 1;
                        if (sy < 0) sy = 0; else if (sy >= sh) sy = sh - 1;
                        const uint8_t *sp = src + ((size_t)sy * (size_t)sw + (size_t)sx) * 3u;
                        sr += sp[0]; sg += sp[1]; sb += sp[2];
                        cnt++;
                    }
                }
                drow[0] = (uint8_t)((sr + (cnt >> 1)) / cnt);
                drow[1] = (uint8_t)((sg + (cnt >> 1)) / cnt);
                drow[2] = (uint8_t)((sb + (cnt >> 1)) / cnt);
                drow += 3;
            }
        }
    }
    *out_dw = dw;
    *out_dh = dh;
    return dst;
}

int zvp_dexp_preview_load(zvp_dexp_ctx_t *ctx, const char *path, int max_w, int max_h,
                          uint8_t **out_rgb, int *out_w, int *out_h, uint8_t *out_orient)
{
    if (!ctx || !path || !path[0] || !out_rgb || !out_w || !out_h || max_w <= 0 || max_h <= 0) {
        return -EINVAL;
    }
    *out_rgb = NULL;
    *out_w = 0;
    *out_h = 0;
    if (dexp_pcache_get(path, max_w, max_h, out_rgb, out_w, out_h, out_orient)) {
        if (ctx->ops.log_msg) {
            char logb[160];
            snprintf(logb, sizeof(logb), "[dexp] preview cache hit %s %dx%d (0ms)",
                     path, *out_w, *out_h);
            ctx->ops.log_msg(logb);
        }
        return 0;
    }
    uint64_t t0 = dexp_mono_us();
    zvp_dexp_jpeg_meta_t meta;
    int rc = dexp_read_file_meta(ctx, path, &meta);
    if (rc != 0) return rc;

    uint8_t *raw = NULL;
    int rw = 0, rh = 0;
    int used_hw = 0;
    int hw_tw = (max_w >= 640 && max_h >= 360) ? 640 : 480;
    int hw_th = (max_w >= 640 && max_h >= 360) ? 360 : 270;
    if (meta.has_preview && meta.preview_len > 0u && meta.preview_len <= 2u * 1024u * 1024u) {
        uint8_t *prev = (uint8_t *)dexp_alloc(ctx, meta.preview_len);
        if (prev) {
            size_t got = 0u;
            if (ctx->ops.read_sd_range(path, meta.preview_offset, prev, meta.preview_len, &got) == 0 &&
                got == meta.preview_len) {
                if (ctx->ops.hw_decode_jpg_rgb &&
                    meta.preview_w == 1920u && meta.preview_h == 1080u &&
                    got > 4096u && got <= 0x0fff00u &&
                    ctx->ops.hw_decode_jpg_rgb(prev, got, hw_tw, hw_th, &raw, &rw, &rh) == 0 &&
                    raw && rw > 0 && rh > 0) {
                    used_hw = 1;
                } else {
                    int sc = 0;
                    while (sc < 3 && (((int)meta.preview_w >> sc) > max_w * 2 ||
                                      ((int)meta.preview_h >> sc) > max_h * 2)) {
                        sc++;
                    }
                    (void)zvp_dexp_decode_jpeg_rgb(prev, got, sc, &raw, &rw, &rh);
                }
            }
            dexp_free(ctx, prev);
        }
    } else if (!meta.has_preview && ctx->ops.hw_decode_jpg_rgb &&
               meta.width == 1920u && meta.height == 1080u) {
        /* 合成成片（ZVP/DOUBLE/DE_xxxx.JPG）无内嵌 MPF，直接整块读主图走 BIONZ X 硬解 */
        const size_t cap = 0x0fff00u;
        uint8_t *mbuf = (uint8_t *)dexp_alloc(ctx, cap);
        if (mbuf) {
            size_t got = 0u;
            if (ctx->ops.read_sd_range(path, 0u, mbuf, cap, &got) == 0 &&
                got > 4096u && got < cap) {
                if (ctx->ops.hw_decode_jpg_rgb(mbuf, got, hw_tw, hw_th, &raw, &rw, &rh) == 0 &&
                    raw && rw > 0 && rh > 0) {
                    used_hw = 1;
                }
            }
            dexp_free(ctx, mbuf);
        }
    }
    if (!raw) {
        int sc = 0;
        while (sc < 3 && (((int)meta.width >> sc) > max_w * 2 ||
                          ((int)meta.height >> sc) > max_h * 2)) {
            sc++;
        }
        size_t off = meta.has_preview ? meta.preview_offset : 0u;
        size_t lim = meta.has_preview ? meta.preview_len : 0u;
        if (dexp_stream_decode_rgb(ctx, path, off, lim, sc, &raw, &rw, &rh) != 0) {
            return -EIO;
        }
    }

    int dw = 0, dh = 0;
    uint8_t *scaled = dexp_scale_orient_rgb(raw, rw, rh, meta.orientation, max_w, max_h, &dw, &dh);
    dexp_free(ctx, raw);
    if (!scaled) return -ENOMEM;

    dexp_pcache_put(path, scaled, dw, dh, meta.orientation);
    *out_rgb = scaled;
    *out_w = dw;
    *out_h = dh;
    if (out_orient) *out_orient = meta.orientation;
    if (ctx->ops.log_msg) {
        char logb[200];
        if (used_hw) {
            snprintf(logb, sizeof(logb), "[dexp] preview load %s %dx%d (%ums) hw=1",
                     path, dw, dh, (unsigned)dexp_us_to_ms(t0, dexp_mono_us()));
        } else {
            snprintf(logb, sizeof(logb), "[dexp] preview load %s %dx%d (%ums) hw=0 main=%ux%u prev=%ux%u plen=%zu",
                     path, dw, dh, (unsigned)dexp_us_to_ms(t0, dexp_mono_us()),
                     (unsigned)meta.width, (unsigned)meta.height,
                     (unsigned)meta.preview_w, (unsigned)meta.preview_h,
                     meta.preview_len);
        }
        ctx->ops.log_msg(logb);
    }
    return 0;
}

static inline uint16_t dexp_pack_rgb565_dither(int r, int g, int b, int d)
{
    int rd = (r > 8 && r < 247) ? (r + d) : r;
    int gd = (g > 8 && g < 247) ? (g + d) : g;
    int bd = (b > 8 && b < 247) ? (b + d) : b;
    if (rd < 0) rd = 0; else if (rd > 255) rd = 255;
    if (gd < 0) gd = 0; else if (gd > 255) gd = 255;
    if (bd < 0) bd = 0; else if (bd > 255) bd = 255;
    return pack_rgb565((uint8_t)rd, (uint8_t)gd, (uint8_t)bd);
}

void zvp_dexp_preview_render_rgb565(const uint8_t *a_rgb, int aw, int ah,
                                    const uint8_t *b_rgb, int bw, int bh,
                                    zvp_dexp_blend_t mode, int view_mode,
                                    uint16_t *out_565)
{
    if (!a_rgb || aw <= 0 || ah <= 0 || !out_565) return;
    if (mode >= ZVP_DEXP_BLEND_COUNT) mode = ZVP_DEXP_BLEND_SCREEN;
    /* 4x4 Bayer 有序抖动：消除相机 RGBA4444 画布 16 阶色带纹（仅作用于预览显示，不影响保存 JPG） */
    static const int8_t k_bayer4[4][4] = {
        { -8,  0, -6,  2 },
        {  4, -4,  6, -2 },
        { -5,  3, -7,  1 },
        {  7, -1,  5, -3 },
    };
    if (!b_rgb || bw <= 0 || bh <= 0) {
        for (int y = 0; y < ah; ++y) {
            const int8_t *brow = k_bayer4[y & 3];
            const uint8_t *ra = a_rgb + (size_t)y * (size_t)aw * 3u;
            uint16_t *out = out_565 + (size_t)y * (size_t)aw;
            for (int x = 0; x < aw; ++x) {
                const uint8_t *pa = ra + (size_t)x * 3u;
                out[x] = dexp_pack_rgb565_dither(pa[0], pa[1], pa[2], (int)brow[x & 3]);
            }
        }
        return;
    }
    int split_x = (view_mode == 3) ? (aw / 2) : -1;
    for (int y = 0; y < ah; ++y) {
        const int8_t *brow = k_bayer4[y & 3];
        const uint8_t *ra = a_rgb + (size_t)y * (size_t)aw * 3u;
        int by = (ah == bh) ? y
                            : ((ah > 1) ? (int)(((int64_t)y * (int64_t)(bh - 1)) / (int64_t)(ah - 1)) : 0);
        if (by >= bh) by = bh - 1;
        const uint8_t *rb = b_rgb + (size_t)by * (size_t)bw * 3u;
        uint16_t *out = out_565 + (size_t)y * (size_t)aw;
        for (int x = 0; x < aw; ++x) {
            int d = (int)brow[x & 3];
            const uint8_t *pa = ra + (size_t)x * 3u;
            if (view_mode == 1 || (view_mode == 3 && x < split_x)) {
                out[x] = dexp_pack_rgb565_dither(pa[0], pa[1], pa[2], d);
            } else {
                int bx = (aw == bw) ? x
                                    : ((aw > 1) ? (int)(((int64_t)x * (int64_t)(bw - 1)) / (int64_t)(aw - 1)) : 0);
                if (bx >= bw) bx = bw - 1;
                const uint8_t *pb = rb + (size_t)bx * 3u;
                if (view_mode == 2) {
                    out[x] = dexp_pack_rgb565_dither(pb[0], pb[1], pb[2], d);
                } else if (view_mode == 3 && x == split_x) {
                    out[x] = 0xFFFFu; /* 分屏中线 */
                } else {
                    uint8_t r = zvp_dexp_blend_channel(pa[0], pb[0], mode);
                    uint8_t g = zvp_dexp_blend_channel(pa[1], pb[1], mode);
                    uint8_t b = zvp_dexp_blend_channel(pa[2], pb[2], mode);
                    out[x] = dexp_pack_rgb565_dither(r, g, b, d);
                }
            }
        }
    }
}
