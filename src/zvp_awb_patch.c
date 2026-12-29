#include "zvp_awb_patch.h"
#include "zvp_core.h"
#if !defined(ZVP_HOST_TEST)
#include "hal/zvp_hal.h"
#endif

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* ============================================================================
 * AWB 优先级优化运行期 RAM 补丁（ZV-E10 2.02/2.03 av-cam.bin）
 *
 * 原厂反汇编窗口 0x63B27174..0x63B2719A (38 字节):
 *   63b27174: f899 3021  ldrb.w r3, [r9, #0x21]   ; 0=标准, 1=氛围, 2=白色
 *   63b27178: 2b01       cmp    r3, #1
 *   63b2717a: d006       beq.n  0x63b2718a
 *   63b2717c: 2b02       cmp    r3, #2
 *   63b2717e: d109       bne.n  0x63b27194
 *   63b27180: f894 5930  ldrb.w r5, [r4, #0x930]  ; [Site 0] 白色优先 -> mov.w r5, #97
 *   63b27184: f894 a932  ldrb.w sl, [r4, #0x932]
 *   63b27188: e007       b.n    0x63b2719a
 *   63b2718a: f894 5931  ldrb.w r5, [r4, #0x931]  ; [Site 1] 氛围优先 -> mov.w r5, #255 (-1)
 *   63b2718e: f894 a933  ldrb.w sl, [r4, #0x933]
 *   63b27192: e002       b.n    0x63b2719a
 *   63b27194: f04f 0a00  mov.w  sl, #0            ; 标准分支保持原厂不动
 *   63b27198: 4655       mov    r5, sl
 * ========================================================================== */

#define AWBP_AVCAM_PA_BASE  0x035C6000u
#define AWBP_PA_OFFSET      0x60000000u
#define AWBP_ORIL_MAGIC_0   0xEA00000Au
#define AWBP_ORIL_MAGIC_1   0x4C49524Fu /* "ORIL" */
#define AWBP_ORIL_VERSION   0x00000004u
#define AWBP_ORIL_DATA_VA   0x64560700u
#define AWBP_ORIL_DATA_SZ   0x000D7A20u

#define AWBP_WIN_VMA        0x63B27174u
#define AWBP_WIN_PA         (AWBP_WIN_VMA - AWBP_PA_OFFSET)
#define AWBP_WIN_LEN        38u

#define AWBP_WHITE_OFF      12u /* 0x63B27180 - 0x63B27174 */
#define AWBP_AMBIENCE_OFF   22u /* 0x63B2718A - 0x63B27174 */
#define AWBP_STD_OFF        36u /* 0x63B27198 - 0x63B27174 (mov r5, sl -> movs r5, #imm8) */
#define AWBP_WHITE_PA       (AWBP_WIN_PA + AWBP_WHITE_OFF)
#define AWBP_AMBIENCE_PA    (AWBP_WIN_PA + AWBP_AMBIENCE_OFF)
#define AWBP_STD_PA         (AWBP_WIN_PA + AWBP_STD_OFF)

static const uint8_t k_awbp_win_stock[AWBP_WIN_LEN] = {
    /* 0x63B27174..0x63B2717F (12B): 分支判断锚点 */
    0x99, 0xF8, 0x21, 0x30,
    0x01, 0x2B, 0x06, 0xD0,
    0x02, 0x2B, 0x09, 0xD1,
    /* 0x63B27180..0x63B27183 (4B): 白色优先 ldrb.w r5, [r4, #0x930] */
    0x94, 0xF8, 0x30, 0x59,
    /* 0x63B27184..0x63B27189 (6B): 副参数与跳转锚点 */
    0x94, 0xF8, 0x32, 0xA9, 0x07, 0xE0,
    /* 0x63B2718A..0x63B2718D (4B): 氛围优先 ldrb.w r5, [r4, #0x931] */
    0x94, 0xF8, 0x31, 0x59,
    /* 0x63B2718E..0x63B27193 (6B): 副参数与跳转锚点 */
    0x94, 0xF8, 0x33, 0xA9, 0x02, 0xE0,
    /* 0x63B27194..0x63B27199 (6B): 标准分支锚点 */
    0x4F, 0xF0, 0x00, 0x0A, 0x55, 0x46
};

/* 3 档面向 ZV-E10 Gen 1 (IMX510 + Bionz X) 成像特性调校参数：
 * 覆盖 白色优先(4B) / 氛围优先(4B) / 标准默认(2B movs r5, #imm8) 全三路分支 */
static const struct {
    int8_t white;
    int8_t ambience;
    int8_t std;
} k_awbp_levels[ZVP_AWB_LEVEL_COUNT] = {
    { ZVP_AWB_STOCK_WHITE_VAL, ZVP_AWB_STOCK_AMBIENCE_VAL, ZVP_AWB_STOCK_STD_VAL }, /* 0: OFF */
    { 91, -12, 12 }, /* 1: 柔和（人像/直出/闪灯） */
    { 94, -6,  24 }, /* 2: 均衡（日常通用） */
    { ZVP_AWB_PATCH_WHITE_VAL, ZVP_AWB_PATCH_AMBIENCE_VAL, ZVP_AWB_PATCH_STD_VAL }, /* 3: 强力（去暖/白色优先） */
    { 89, -16, 6  }, /* 4: 闪光（V1mid S 实测专调：轻去室内黄气，纯闪不发蓝） */
    { 88, -20, -6 }, /* 5: 暖肤（搭 v5/v3 闪光夜景暖润肤色，sxtb 0xFA = -6） */
};

static bool    s_applied;
static uint8_t s_level;

static void awbp_encode_mov_r5(uint8_t out[4], uint8_t imm8)
{
    out[0] = 0x4Fu;
    out[1] = 0xF0u;
    out[2] = imm8;
    out[3] = 0x05u;
}

static void awbp_encode_movs_r5(uint8_t out[2], uint8_t imm8)
{
    /* Thumb-1 MOVS r5, #imm8: 0x2500 | imm8 */
    out[0] = imm8;
    out[1] = 0x25u;
}

static bool awbp_is_known_site_bytes(const uint8_t b[4], const uint8_t stock[4])
{
    if (memcmp(b, stock, 4u) == 0) return true;
    /* 允许任意合法 mov.w r5, #imm8（支持档位间热切换） */
    return (b[0] == 0x4Fu && b[1] == 0xF0u && b[3] == 0x05u);
}

static bool awbp_is_known_std_bytes(const uint8_t b[2], const uint8_t stock[2])
{
    if (memcmp(b, stock, 2u) == 0) return true;
    /* 允许任意合法 movs r5, #imm8（0..127 正向纠偏） */
    return (b[1] == 0x25u);
}

#if defined(ZVP_HOST_TEST)
static zvp_awb_phys_read_fn  s_test_rd = NULL;
static zvp_awb_phys_write_fn s_test_wr = NULL;

void zvp_awb_patch_set_test_ops(zvp_awb_phys_read_fn rd, zvp_awb_phys_write_fn wr)
{
    s_test_rd = rd;
    s_test_wr = wr;
    s_applied = false;
}

static int awbp_phys_read(uint32_t pa, void *out_buf, size_t len)
{
    return s_test_rd ? s_test_rd(pa, out_buf, len) : -1;
}

static int awbp_phys_write(uint32_t pa, const void *buf, size_t len)
{
    return s_test_wr ? s_test_wr(pa, buf, len) : -1;
}

#define awbp_log(...) ((void)0)
#else
static int awbp_phys_read(uint32_t pa, void *out_buf, size_t len)
{
    return zvp_hal_phys_read(pa, out_buf, len);
}

static int awbp_phys_write(uint32_t pa, const void *buf, size_t len)
{
    return zvp_hal_phys_write(pa, buf, len);
}

#define awbp_log(...) zvp_logf(__VA_ARGS__)
#endif

static uint32_t awbp_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool awbp_verify_oril(void)
{
    uint8_t hdr[0xC0];
    if (awbp_phys_read(AWBP_AVCAM_PA_BASE, hdr, sizeof(hdr)) != 0) {
        return false;
    }
    return awbp_rd32(hdr + 0x00u) == AWBP_ORIL_MAGIC_0 &&
           awbp_rd32(hdr + 0x04u) == AWBP_ORIL_MAGIC_1 &&
           awbp_rd32(hdr + 0x08u) == AWBP_ORIL_VERSION &&
           awbp_rd32(hdr + 0xB8u) == AWBP_ORIL_DATA_VA &&
           awbp_rd32(hdr + 0xBCu) == AWBP_ORIL_DATA_SZ;
}

static bool awbp_preflight_window(uint8_t cur[AWBP_WIN_LEN])
{
    if (awbp_phys_read(AWBP_WIN_PA, cur, AWBP_WIN_LEN) != 0) {
        awbp_log("[awbpatch] preflight read failed pa=0x%08x", (unsigned)AWBP_WIN_PA);
        return false;
    }
    /* 1. 校验 4 段固定上下文锚点（不含 3 个可改写位点：white 4B / amb 4B / std 2B） */
    if (memcmp(cur + 0u,  k_awbp_win_stock + 0u,  12u) != 0 ||
        memcmp(cur + 16u, k_awbp_win_stock + 16u, 6u)  != 0 ||
        memcmp(cur + 26u, k_awbp_win_stock + 26u, 10u) != 0) {
        awbp_log("[awbpatch] context anchor mismatch pa=0x%08x", (unsigned)AWBP_WIN_PA);
        return false;
    }
    /* 2. 三个改写位点必须为原厂字节或合法补丁字节 */
    bool w_ok = awbp_is_known_site_bytes(cur + AWBP_WHITE_OFF, k_awbp_win_stock + AWBP_WHITE_OFF);
    bool a_ok = awbp_is_known_site_bytes(cur + AWBP_AMBIENCE_OFF, k_awbp_win_stock + AWBP_AMBIENCE_OFF);
    bool s_ok = awbp_is_known_std_bytes(cur + AWBP_STD_OFF, k_awbp_win_stock + AWBP_STD_OFF);
    if (!w_ok || !a_ok || !s_ok) {
        awbp_log("[awbpatch] site byte mismatch w=%02x%02x%02x%02x a=%02x%02x%02x%02x s=%02x%02x",
                 (unsigned)cur[AWBP_WHITE_OFF + 0u], (unsigned)cur[AWBP_WHITE_OFF + 1u],
                 (unsigned)cur[AWBP_WHITE_OFF + 2u], (unsigned)cur[AWBP_WHITE_OFF + 3u],
                 (unsigned)cur[AWBP_AMBIENCE_OFF + 0u], (unsigned)cur[AWBP_AMBIENCE_OFF + 1u],
                 (unsigned)cur[AWBP_AMBIENCE_OFF + 2u], (unsigned)cur[AWBP_AMBIENCE_OFF + 3u],
                 (unsigned)cur[AWBP_STD_OFF + 0u], (unsigned)cur[AWBP_STD_OFF + 1u]);
        return false;
    }
    return true;
}

static int awbp_write_verify(uint32_t pa, const uint8_t *want, size_t len)
{
    uint8_t cur[4];
    if (len > sizeof(cur) || awbp_phys_read(pa, cur, len) != 0) {
        return -1;
    }
    if (memcmp(cur, want, len) == 0) {
        return 0;
    }
    if (awbp_phys_write(pa, want, len) != 0) {
        return -2;
    }
    if (awbp_phys_read(pa, cur, len) != 0 || memcmp(cur, want, len) != 0) {
        return -3;
    }
    return 0;
}

static int awbp_write_verify4(uint32_t pa, const uint8_t want[4])
{
    return awbp_write_verify(pa, want, 4u);
}

bool zvp_awb_patch_apply_level(uint8_t level)
{
    if (level == ZVP_AWB_LEVEL_OFF) {
        return zvp_awb_patch_restore();
    }
    if (level >= ZVP_AWB_LEVEL_COUNT) {
        level = ZVP_AWB_LEVEL_STRONG;
    }
    if (!awbp_verify_oril()) {
        awbp_log("[awbpatch] ORIL v4 header mismatch, aborted");
        return false;
    }
    uint8_t prior[AWBP_WIN_LEN];
    if (!awbp_preflight_window(prior)) {
        return false;
    }
    uint8_t w_bytes[4], a_bytes[4], s_bytes[2];
    awbp_encode_mov_r5(w_bytes, (uint8_t)k_awbp_levels[level].white);
    awbp_encode_mov_r5(a_bytes, (uint8_t)k_awbp_levels[level].ambience);
    awbp_encode_movs_r5(s_bytes, (uint8_t)k_awbp_levels[level].std);
    if (awbp_write_verify4(AWBP_WHITE_PA, w_bytes) != 0) {
        awbp_log("[awbpatch] write white site failed, aborted");
        return false;
    }
    if (awbp_write_verify4(AWBP_AMBIENCE_PA, a_bytes) != 0) {
        awbp_log("[awbpatch] write ambience site failed, rolling back white");
        (void)awbp_phys_write(AWBP_WHITE_PA, prior + AWBP_WHITE_OFF, 4u);
        s_applied = false;
        s_level = ZVP_AWB_LEVEL_OFF;
        return false;
    }
    if (awbp_write_verify(AWBP_STD_PA, s_bytes, 2u) != 0) {
        awbp_log("[awbpatch] write std site failed, rolling back");
        (void)awbp_phys_write(AWBP_WHITE_PA, prior + AWBP_WHITE_OFF, 4u);
        (void)awbp_phys_write(AWBP_AMBIENCE_PA, prior + AWBP_AMBIENCE_OFF, 4u);
        s_applied = false;
        s_level = ZVP_AWB_LEVEL_OFF;
        return false;
    }
    s_applied = true;
    s_level = level;
    awbp_log("[awbpatch] applied level=%u std=%+d ambience=%d white=%+d",
             (unsigned)level, (int)k_awbp_levels[level].std,
             (int)k_awbp_levels[level].ambience, (int)k_awbp_levels[level].white);
    return true;
}

uint8_t zvp_awb_patch_get_level(void)
{
    return s_applied ? s_level : ZVP_AWB_LEVEL_OFF;
}

bool zvp_awb_patch_apply(void)
{
    return zvp_awb_patch_apply_level(ZVP_AWB_LEVEL_STRONG);
}

bool zvp_awb_patch_restore(void)
{
    if (!awbp_verify_oril()) {
        s_applied = false;
        s_level = ZVP_AWB_LEVEL_OFF;
        return false;
    }
    uint8_t prior[AWBP_WIN_LEN];
    if (!awbp_preflight_window(prior)) {
        s_applied = false;
        s_level = ZVP_AWB_LEVEL_OFF;
        return false;
    }
    int r1 = awbp_write_verify4(AWBP_WHITE_PA, k_awbp_win_stock + AWBP_WHITE_OFF);
    int r2 = awbp_write_verify4(AWBP_AMBIENCE_PA, k_awbp_win_stock + AWBP_AMBIENCE_OFF);
    int r3 = awbp_write_verify(AWBP_STD_PA, k_awbp_win_stock + AWBP_STD_OFF, 2u);
    if (r1 != 0 || r2 != 0 || r3 != 0) {
        awbp_log("[awbpatch] restore failed r1=%d r2=%d r3=%d", r1, r2, r3);
        return false;
    }
    s_applied = false;
    s_level = ZVP_AWB_LEVEL_OFF;
    awbp_log("[awbpatch] restored stock (std=0 ambience=%d white=%+d)",
             ZVP_AWB_STOCK_AMBIENCE_VAL, ZVP_AWB_STOCK_WHITE_VAL);
    return true;
}

bool zvp_awb_patch_is_applied(void)
{
    return s_applied;
}
