/*
 * Portions derived from mods/hd_comp0/hd_comp0.c, mods/cine422/cine422.c, and
 * mods/bitrate_boost/bitrate_boost.c in https://github.com/ivica00/bionz-x-research:
 *
 * MIT License
 *
 * Copyright (c) 2026 ivica00
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "zvp_hires.h"
#include "zvp_i18n.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* 宏打包：小端 20 字节码率块 (+0x38..+0x4B: target_v, peak_s, peak_v, cpb_s, cpb_v) */
#define HIRES_W50_BYTES \
    { 0xC1u, 0xEBu, 0x0Bu, 0x00u,  0x06u, 0x00u, 0x00u, 0x00u,  0x37u, 0x39u, 0x00u, 0x00u, \
      0x04u, 0x00u, 0x00u, 0x00u,  0x8Fu, 0xD0u, 0x03u, 0x00u }
#define HIRES_W100_BYTES \
    { 0x68u, 0x20u, 0x17u, 0x00u,  0x07u, 0x00u, 0x00u, 0x00u,  0xAEu, 0x2Fu, 0x00u, 0x00u, \
      0x05u, 0x00u, 0x00u, 0x00u,  0x74u, 0x19u, 0x03u, 0x00u }
#define HIRES_W150_BYTES \
    { 0x9Cu, 0xB0u, 0x22u, 0x00u,  0x07u, 0x00u, 0x00u, 0x00u,  0x85u, 0x47u, 0x00u, 0x00u, \
      0x05u, 0x00u, 0x00u, 0x00u,  0x2Eu, 0xA6u, 0x04u, 0x00u }
#define HIRES_W200_BYTES \
    { 0xD1u, 0x40u, 0x2Eu, 0x00u,  0x07u, 0x00u, 0x00u, 0x00u,  0x5Du, 0x5Fu, 0x00u, 0x00u, \
      0x05u, 0x00u, 0x00u, 0x00u,  0xE9u, 0x32u, 0x06u, 0x00u }

#define HIRES_PROF_10B422  { 0x7Au, 0x33u, 0x02u, 0x01u, 0x04u, 0x06u }
#define HIRES_PROF_4K_STK  { 0x64u, 0x33u, 0x01u, 0x00u, 0x05u, 0x07u }
#define HIRES_PROF_HD_STK  { 0x64u, 0x29u, 0x01u, 0x00u, 0x05u, 0x07u }
#define HIRES_SUB_10B422   { 0x01u, 0x02u, 0x01u, 0x03u, 0x04u, 0x06u }
#define HIRES_SUB_STK      { 0x00u, 0x01u, 0x01u, 0x03u, 0x05u, 0x07u }

/* 33 个已在 ZV-E10 2.03 av-cam.bin (ORIL v4, DATA VA=0x64560700) 逐字节核对的补丁位点，
 * 所有位点均位于单 4KiB 物理页内部，不跨页。
 *   - 0..10  : 4.9K 1080p/4K 核心位点 (SSYC 0x2d7 / AIC 仲裁优先级 / APL0 / IMOLA / row 0 / sub 0)
 *   - 11..16 : .bss SSYC HD 3 组缓冲槽 (0x295 -> 0x2d9, comp=1 -> 0，仅 HD 4:2:2 使用)
 *   - 17..25 : HD rows 12/13/14 (29.97p / 25p / 23.98p) 与副表
 *   - 26..31 : 4K rows 1/4 (25p / 23.98p) 与副表（4.9K 全帧率 29.97p/25p/23.98p 及 HD 4:2:2 同步）
 *   - 32     : Sequence_Movie RecInfo+0x6EA/0x6EC 容器宽高钳位（宽==3840时写入 1920x1080，匹配 APL0=1 码流） */
static const zvp_hires_site_t k_hires_sites[ZVP_HIRES_SITE_COUNT] = {
    /* 0. SSYC 0x2d7 4K 缓冲表 comp=1 -> comp=0（保持 7.92MiB 池大小） */
    {
        0x03E934C4u, 4u,
        { 0x01u, 0x00u, 0x00u, 0x00u },
        { 0x00u, 0x00u, 0x00u, 0x00u }
    },
    /* 1. AIC 总线仲裁器优先级 1 */
    {
        0x0395AED2u, 6u,
        { 0x04u, 0x22u, 0x12u, 0x92u, 0x03u, 0x32u },
        { 0x06u, 0x22u, 0x12u, 0x92u, 0x01u, 0x32u }
    },
    /* 2. AIC 总线仲裁器优先级 2 */
    {
        0x0395AFECu, 6u,
        { 0x04u, 0x22u, 0x24u, 0x92u, 0x03u, 0x32u },
        { 0x06u, 0x22u, 0x24u, 0x92u, 0x01u, 0x32u }
    },
    /* 3. Sequence_Movie APL0 旁路（触发 4K 1920x1080 自动钳位与未压缩路径） */
    {
        0x039253ACu, 8u,
        { 0x01u, 0x3Bu, 0x04u, 0x2Bu, 0x1Au, 0xD8u, 0xE6u, 0x4Bu },
        { 0x00u, 0x2Bu, 0x1Bu, 0xD0u, 0x01u, 0x23u, 0x17u, 0xE0u }
    },
    /* 4. IMOLA input_image_chroma: 0 (4:2:0) -> 1 (交错 UYVY 4:2:2) */
    {
        0x0368C976u, 2u,
        { 0x00u, 0x23u },
        { 0x01u, 0x23u }
    },
    /* 5. IMOLA InputBufferWidth: 未压缩 UYVY 时自动翻倍 (1920 -> 3840) */
    {
        0x039FA568u, 26u,
        { 0x84u, 0xF8u, 0x20u, 0x60u, 0x84u, 0xF8u, 0x21u, 0x60u,
          0xE3u, 0x61u, 0x02u, 0x23u, 0x84u, 0xF8u, 0x22u, 0x60u,
          0x84u, 0xF8u, 0x23u, 0x30u, 0xD5u, 0xF8u, 0xB0u, 0x77u,
          0x00u, 0x2Fu },
        { 0x26u, 0x62u, 0xD5u, 0xF8u, 0xB0u, 0x77u, 0x00u, 0x2Fu,
          0x08u, 0xBFu, 0x5Bu, 0x00u, 0xE3u, 0x61u, 0x02u, 0x23u,
          0x84u, 0xF8u, 0x23u, 0x30u, 0x00u, 0x2Fu, 0x00u, 0xBFu,
          0x00u, 0xBFu }
    },
    /* 6. config_start_param_avc row 0 (4K 29.97p 100M) +0x25 */
    {
        0x03E8A645u, 6u,
        HIRES_PROF_4K_STK,
        HIRES_PROF_10B422
    },
    /* 7. config_start_param_avc row 0 +0x38: target 97.0M -> 145.5M */
    {
        0x03E8A658u, 4u,
        { 0x68u, 0x20u, 0x17u, 0x00u },
        { 0x9Cu, 0xB0u, 0x22u, 0x00u }
    },
    /* 8. config_start_param_avc row 0 +0x40: peak 100M -> 150M */
    {
        0x03E8A660u, 4u,
        { 0xAEu, 0x2Fu, 0x00u, 0x00u },
        { 0x85u, 0x47u, 0x00u, 0x00u }
    },
    /* 9. config_start_param_avc row 0 +0x48: CPB 104M -> 156M */
    {
        0x03E8A668u, 4u,
        { 0x74u, 0x19u, 0x03u, 0x00u },
        { 0x2Eu, 0xA6u, 0x04u, 0x00u }
    },
    /* 10. 副表 row 0 +0x1d (4K 29.97p 100M) */
    {
        0x03E8EFC0u, 6u,
        HIRES_SUB_STK,
        HIRES_SUB_10B422
    },

    /* 11..16. .bss SSYC HD 1920x1080 缓冲表 (r4+0xB8 / +0x100 / +0x124: mem 0x295->0x2d9, comp 1->0) */
    { 0x043BB698u, 4u, { 0x95u, 0x02u, 0x00u, 0x00u }, { 0xD9u, 0x02u, 0x00u, 0x00u } },
    { 0x043BB69Cu, 1u, { 0x01u }, { 0x00u } },
    { 0x043BB6E0u, 4u, { 0x95u, 0x02u, 0x00u, 0x00u }, { 0xD9u, 0x02u, 0x00u, 0x00u } },
    { 0x043BB6E4u, 1u, { 0x01u }, { 0x00u } },
    { 0x043BB704u, 4u, { 0x95u, 0x02u, 0x00u, 0x00u }, { 0xD9u, 0x02u, 0x00u, 0x00u } },
    { 0x043BB708u, 1u, { 0x01u }, { 0x00u } },

    /* 17..19. HD row 12 (1080p 29.97p) */
    { 0x03E8AAF5u,  6u, HIRES_PROF_HD_STK, HIRES_PROF_10B422 },
    { 0x03E8AB08u, 20u, HIRES_W50_BYTES,   HIRES_W100_BYTES  },
    { 0x03E8F1A0u,  6u, HIRES_SUB_STK,     HIRES_SUB_10B422  },

    /* 20..22. HD row 13 (1080p 25p) */
    { 0x03E8AB59u,  6u, HIRES_PROF_HD_STK, HIRES_PROF_10B422 },
    { 0x03E8AB6Cu, 20u, HIRES_W50_BYTES,   HIRES_W100_BYTES  },
    { 0x03E8F1C8u,  6u, HIRES_SUB_STK,     HIRES_SUB_10B422  },

    /* 23..25. HD row 14 (1080p 23.98p) */
    { 0x03E8ABBDu,  6u, HIRES_PROF_HD_STK, HIRES_PROF_10B422 },
    { 0x03E8ABD0u, 20u, HIRES_W50_BYTES,   HIRES_W100_BYTES  },
    { 0x03E8F1F0u,  6u, HIRES_SUB_STK,     HIRES_SUB_10B422  },

    /* 26..28. 4K row 1 (25p) */
    { 0x03E8A6A9u,  6u, HIRES_PROF_4K_STK, HIRES_PROF_10B422 },
    { 0x03E8A6BCu, 20u, HIRES_W100_BYTES,  HIRES_W150_BYTES  },
    { 0x03E8EFE8u,  6u, HIRES_SUB_STK,     HIRES_SUB_10B422  },

    /* 29..31. 4K row 4 (23.98p) */
    { 0x03E8A7D5u,  6u, HIRES_PROF_4K_STK, HIRES_PROF_10B422 },
    { 0x03E8A7E8u, 20u, HIRES_W100_BYTES,  HIRES_W150_BYTES  },
    { 0x03E8F060u,  6u, HIRES_SUB_STK,     HIRES_SUB_10B422  },

    /* 32. Sequence_Movie RecInfo+0x6EA/0x6EC (0x639487D4..FD): 当宽==3840时将 MP4 容器尺寸由 3840x2160 同步为 1920x1080 */
    {
        0x039487D4u, 42u,
        { 0xB9u, 0xF8u, 0x04u, 0x30u, 0xA0u, 0xF8u, 0xEAu, 0x36u,
          0x07u, 0xF0u, 0x7Au, 0xF9u, 0xB9u, 0xF8u, 0x08u, 0x90u,
          0xA0u, 0xF8u, 0xECu, 0x96u, 0x07u, 0xF0u, 0x74u, 0xF9u,
          0x00u, 0x23u, 0x80u, 0xF8u, 0xE8u, 0x36u, 0x07u, 0xF0u,
          0x6Fu, 0xF9u, 0xB0u, 0xF8u, 0xEAu, 0x86u, 0x07u, 0xF0u,
          0x6Bu, 0xF9u },
        { 0xB9u, 0xF8u, 0x04u, 0x30u, 0xB9u, 0xF8u, 0x08u, 0x90u,
          0xB3u, 0xF5u, 0x70u, 0x6Fu, 0x04u, 0xBFu, 0x40u, 0xF2u,
          0x80u, 0x73u, 0x40u, 0xF2u, 0x38u, 0x49u, 0xA0u, 0xF8u,
          0xEAu, 0x36u, 0xA0u, 0xF8u, 0xECu, 0x96u, 0x98u, 0x46u,
          0x00u, 0x23u, 0x80u, 0xF8u, 0xE8u, 0x36u, 0x00u, 0xBFu,
          0x00u, 0xBFu }
    }
};

/* 200M 档位下位点 7/8/9 (target=194M / peak=200M / CPB=208M) 字节 */
static const uint8_t k_rate200m_site7[4] = { 0x11u, 0x41u, 0x2Eu, 0x00u };
static const uint8_t k_rate200m_site8[4] = { 0x5Du, 0x5Fu, 0x00u, 0x00u };
static const uint8_t k_rate200m_site9[4] = { 0xE9u, 0x32u, 0x06u, 0x00u };

/* Profile / 副表变体字节 */
static const uint8_t k_prof_10b422[6]  = HIRES_PROF_10B422;
static const uint8_t k_prof_8b422[6]   = { 0x7Au, 0x33u, 0x02u, 0x00u, 0x05u, 0x07u };
static const uint8_t k_prof_420_l51[6] = HIRES_PROF_4K_STK;
static const uint8_t k_sub_10b422[6]   = HIRES_SUB_10B422;
static const uint8_t k_sub_8b422[6]    = { 0x00u, 0x02u, 0x01u, 0x03u, 0x05u, 0x07u };

/* 20 字节连续码率块：tier 0=50M, 1=100M, 2=150M, 3=200M */
static const uint8_t k_rate20_tiers[4][20] = {
    HIRES_W50_BYTES,
    HIRES_W100_BYTES,
    HIRES_W150_BYTES,
    HIRES_W200_BYTES
};

typedef struct hires_mode_desc {
    bool    is_hd;
    bool    is_4k_out;
    bool    is_10b;
    bool    is_422;
    uint8_t tier; /* 0=50M, 1=100M, 2=150M, 3=200M */
} hires_mode_desc_t;

static bool hires_describe_mode(zvp_hires_mode_t mode, hires_mode_desc_t *out)
{
    static const hires_mode_desc_t k_tbl[ZVP_HIRES_MODE_COUNT] = {
        /* OFF */           { false, false, false, false, 0u },
        /* 49K_100M */      { false, false, true,  true,  1u },
        /* 49K_150M */      { false, false, true,  true,  2u },
        /* 49K_4K_150M */   { false, true,  false, false, 2u },
        /* 49K_200M */      { false, false, true,  true,  3u },
        /* 49K_8B_100M */   { false, false, false, true,  1u },
        /* 49K_8B_150M */   { false, false, false, true,  2u },
        /* 49K_8B_200M */   { false, false, false, true,  3u },
        /* HD_8B_420_100 */ { true,  false, false, false, 1u },
        /* HD_8B_420_150 */ { true,  false, false, false, 2u },
        /* HD_8B_420_200 */ { true,  false, false, false, 3u },
        /* HD_8B_422_50 */  { true,  false, false, true,  0u },
        /* HD_8B_422_100 */ { true,  false, false, true,  1u },
        /* HD_8B_422_150 */ { true,  false, false, true,  2u },
        /* HD_8B_422_200 */ { true,  false, false, true,  3u },
        /* HD_10B_422_50 */ { true,  false, true,  true,  0u },
        /* HD_10B_422_100 */{ true,  false, true,  true,  1u },
        /* HD_10B_422_150 */{ true,  false, true,  true,  2u },
        /* HD_10B_422_200 */{ true,  false, true,  true,  3u },
        /* 49K_4K_200M */   { false, true,  false, false, 3u }
    };
    if ((uint32_t)mode >= ZVP_HIRES_MODE_COUNT) {
        return false;
    }
    if (out) {
        *out = k_tbl[mode];
    }
    return true;
}

static const uint8_t *hires_rate200m_bytes(uint32_t idx)
{
    if (idx == 7u) return k_rate200m_site7;
    if (idx == 8u) return k_rate200m_site8;
    if (idx == 9u) return k_rate200m_site9;
    return NULL;
}

static bool hires_site_is_ssyc_hd(uint32_t idx)
{
    return idx >= 11u && idx <= 16u;
}

static bool hires_site_is_hd_prof(uint32_t idx)
{
    return idx == 17u || idx == 20u || idx == 23u;
}

static bool hires_site_is_hd_rate20(uint32_t idx)
{
    return idx == 18u || idx == 21u || idx == 24u;
}

static bool hires_site_is_hd_sub(uint32_t idx)
{
    return idx == 19u || idx == 22u || idx == 25u;
}

static bool hires_site_is_4k_extra_prof(uint32_t idx)
{
    return idx == 26u || idx == 29u;
}

static bool hires_site_is_4k_extra_rate20(uint32_t idx)
{
    return idx == 27u || idx == 30u;
}

static bool hires_site_is_4k_extra_sub(uint32_t idx)
{
    return idx == 28u || idx == 31u;
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void hires_logf(const zvp_hires_ctx_t *ctx, const char *fmt, ...)
{
    if (!ctx || !ctx->ops.log_msg || !fmt) {
        return;
    }
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (n > 0) {
        ctx->ops.log_msg(msg);
    }
}

/* libmpr.so :: XavcMovieWriterFilter::SetParam (0x006376D8) 原厂前 8 字节序言 */
static const uint8_t k_orig_writer_set_param[8] = {
    0xF8u, 0xB5u, 0x04u, 0x46u, 0x00u, 0xAFu, 0x9Au, 0x48u
};

#if !defined(ZVP_HOST_TEST) && defined(__arm__)
extern int zvp_hires_orig_set_param(void *self, const uint8_t *param);
extern uint32_t zvp_hires_setparam_resume_slot;
extern uint32_t zvp_hires_setparam_log_slot;
#else
static uint32_t zvp_hires_setparam_resume_slot = 0u;
static uint32_t zvp_hires_setparam_log_slot = 0u;
static int (*s_host_orig_set_param_cb)(void *self, const uint8_t *param) = NULL;
static int zvp_hires_orig_set_param(void *self, const uint8_t *param)
{
    return s_host_orig_set_param_cb ? s_host_orig_set_param_cb(self, param) : 0;
}
void zvp_hires_host_set_orig_cb(int (*cb)(void *self, const uint8_t *param),
                                uint32_t **out_resume_slot,
                                uint32_t **out_log_slot)
{
    s_host_orig_set_param_cb = cb;
    if (out_resume_slot) *out_resume_slot = &zvp_hires_setparam_resume_slot;
    if (out_log_slot) *out_log_slot = &zvp_hires_setparam_log_slot;
}
#endif

static zvp_hires_ctx_t *volatile s_active_hires_ctx = NULL;

static void encode_thumb_abs_branch8(uint8_t out[8], uintptr_t target)
{
    /* ldr.w pc, [pc, #0]; .word target (0x006376D8 满足 4 字节对齐，无需尾随 NOP) */
    uint32_t tgt = (uint32_t)target | 1u;
    out[0] = 0xDFu; out[1] = 0xF8u; out[2] = 0x00u; out[3] = 0xF0u;
    memcpy(out + 4, &tgt, 4u);
}

static bool verify_oril_header(const zvp_hires_ctx_t *ctx)
{
    uint8_t hdr[0xC0];
    if (ctx->ops.phys_read(ZVP_HIRES_AVCAM_PA_BASE, hdr, sizeof(hdr)) != 0) {
        return false;
    }
    uint32_t m0 = rd_le32(hdr + 0x00u);
    uint32_t m1 = rd_le32(hdr + 0x04u);
    uint32_t ver = rd_le32(hdr + 0x08u);
    uint32_t dva = rd_le32(hdr + 0xB8u);
    uint32_t dsz = rd_le32(hdr + 0xBCu);
    return (m0 == ZVP_HIRES_ORIL_MAGIC_0 &&
            m1 == ZVP_HIRES_ORIL_MAGIC_1 &&
            ver == ZVP_HIRES_ORIL_VERSION &&
            dva == ZVP_HIRES_ORIL_DATA_VA &&
            dsz == ZVP_HIRES_ORIL_DATA_SZ);
}

static bool site_bytes_valid(const zvp_hires_site_t *s, uint32_t idx, const uint8_t *buf)
{
    if (memcmp(buf, s->stock, s->len) == 0 || memcmp(buf, s->patched, s->len) == 0) {
        return true;
    }
    if (idx == 6u || hires_site_is_hd_prof(idx) || hires_site_is_4k_extra_prof(idx)) {
        return memcmp(buf, k_prof_8b422, 6u) == 0 ||
               memcmp(buf, k_prof_420_l51, 6u) == 0 ||
               memcmp(buf, k_prof_10b422, 6u) == 0;
    }
    if (idx == 10u || hires_site_is_hd_sub(idx) || hires_site_is_4k_extra_sub(idx)) {
        return memcmp(buf, k_sub_8b422, 6u) == 0 ||
               memcmp(buf, k_sub_10b422, 6u) == 0;
    }
    const uint8_t *r200 = hires_rate200m_bytes(idx);
    if (r200 && memcmp(buf, r200, s->len) == 0) {
        return true;
    }
    if (hires_site_is_hd_rate20(idx) || hires_site_is_4k_extra_rate20(idx)) {
        for (uint32_t t = 0u; t < 4u; t++) {
            if (memcmp(buf, k_rate20_tiers[t], 20u) == 0) {
                return true;
            }
        }
    }
    return false;
}

static int write_and_verify_site(const zvp_hires_ctx_t *ctx,
                                 const zvp_hires_site_t *s,
                                 const uint8_t *want,
                                 bool *out_changed)
{
    uint8_t cur[ZVP_HIRES_MAX_SITE_BYTES];
    if (ctx->ops.phys_read(s->pa, cur, s->len) != 0) {
        return -EIO;
    }
    if (memcmp(cur, want, s->len) == 0) {
        if (out_changed) *out_changed = false;
        return 0;
    }
    if (ctx->ops.phys_write(s->pa, want, s->len) != 0) {
        return -EIO;
    }
    if (ctx->ops.phys_read(s->pa, cur, s->len) != 0 || memcmp(cur, want, s->len) != 0) {
        return -EFAULT;
    }
    if (out_changed) *out_changed = true;
    return 0;
}

const zvp_hires_site_t *zvp_hires_get_sites(uint32_t *out_count)
{
    if (out_count) {
        *out_count = ZVP_HIRES_SITE_COUNT;
    }
    return k_hires_sites;
}

void zvp_hires_init(zvp_hires_ctx_t *ctx, const zvp_hires_platform_ops_t *ops)
{
    if (!ctx) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    if (ops) {
        ctx->ops = *ops;
    }
    ctx->mode = ZVP_HIRES_MODE_OFF;
    ctx->last_err = ZVP_HIRES_ERR_NONE;
    ctx->last_err_site = -1;
    snprintf(ctx->status_msg, sizeof(ctx->status_msg), "%s",
             ZVP_TR("未开启 · 保持原厂状态", "Off · Stock", "Tắt · Gốc", "切 · 純正設定を維持", "ปิด · ใช้ค่าเดิม", "Mati · Bawaan", "未開啟 · 保持原廠狀態"));
    ctx->initialized = true;
    __atomic_store_n(&s_active_hires_ctx, ctx, __ATOMIC_RELEASE);
    if (ctx->ops.find_module_base && ctx->ops.read_mem && ctx->ops.write_mem) {
        (void)zvp_hires_ensure_writer_hook(ctx);
    }
}

static const uint8_t *hires_row0_rate_want(uint32_t idx, uint8_t tier, const zvp_hires_site_t *s)
{
    if (tier == 3u) {
        const uint8_t *r200 = hires_rate200m_bytes(idx);
        return r200 ? r200 : s->patched;
    }
    if (tier == 2u) {
        return s->patched;
    }
    return s->stock;
}

static const uint8_t *hires_want_bytes(const zvp_hires_site_t *s,
                                       uint32_t idx,
                                       zvp_hires_mode_t mode)
{
    if (mode == ZVP_HIRES_MODE_OFF) {
        return s->stock;
    }
    hires_mode_desc_t d;
    if (!hires_describe_mode(mode, &d)) {
        return s->stock;
    }

    /* 4.9K -> 4K 150M / 200M: 改写 4K rows 0/1/4 (29.97p/25p/23.98p) 码率位点 7/8/9/27/30，其余保留原厂 */
    if (!d.is_hd && d.is_4k_out) {
        if (idx == 7u || idx == 8u || idx == 9u) {
            return hires_row0_rate_want(idx, d.tier, s);
        }
        if (hires_site_is_4k_extra_rate20(idx)) {
            return k_rate20_tiers[d.tier];
        }
        return s->stock;
    }

    /* 4.9K -> 1080p 8/10-bit 4:2:2: 核心位点 0..10 + 4K rows 1/4 (25p/23.98p, 26..31) + MP4 容器宽高钳位 32 */
    if (!d.is_hd) {
        if (idx <= 5u || idx == ZVP_HIRES_MP4_DIM_SITE) {
            return s->patched;
        }
        if (idx == 6u || hires_site_is_4k_extra_prof(idx)) {
            return d.is_10b ? k_prof_10b422 : k_prof_8b422;
        }
        if (idx == 10u || hires_site_is_4k_extra_sub(idx)) {
            return d.is_10b ? k_sub_10b422 : k_sub_8b422;
        }
        if (idx == 7u || idx == 8u || idx == 9u) {
            return hires_row0_rate_want(idx, d.tier, s);
        }
        if (hires_site_is_4k_extra_rate20(idx)) {
            return k_rate20_tiers[d.tier];
        }
        return s->stock;
    }

    /* HD 8-bit 4:2:0 (100/150/200M): 不碰 4K、AIC、APL0、IMOLA 与 SSYC .bss，仅改 HD rows 12..14 */
    if (!d.is_422) {
        if (hires_site_is_hd_prof(idx))   return k_prof_420_l51;
        if (hires_site_is_hd_rate20(idx)) return k_rate20_tiers[d.tier];
        return s->stock;
    }

    /* HD 8/10-bit 4:2:2 (50/100/150/200M): 激活未压缩 UYVY 管线 + SSYC HD .bss + HD rows 12..14 + 4K 同步防错 */
    uint8_t k4_tier = (d.tier == 0u) ? 1u : d.tier; /* 4K 档位最低保持 100M */
    if (idx <= 5u || idx == ZVP_HIRES_MP4_DIM_SITE || hires_site_is_ssyc_hd(idx)) {
        return s->patched;
    }
    if (idx == 6u || hires_site_is_hd_prof(idx) || hires_site_is_4k_extra_prof(idx)) {
        return d.is_10b ? k_prof_10b422 : k_prof_8b422;
    }
    if (idx == 10u || hires_site_is_hd_sub(idx) || hires_site_is_4k_extra_sub(idx)) {
        return d.is_10b ? k_sub_10b422 : k_sub_8b422;
    }
    if (idx == 7u || idx == 8u || idx == 9u) {
        return hires_row0_rate_want(idx, k4_tier, s);
    }
    if (hires_site_is_hd_rate20(idx)) {
        return k_rate20_tiers[d.tier];
    }
    if (hires_site_is_4k_extra_rate20(idx)) {
        return k_rate20_tiers[k4_tier];
    }
    return s->stock;
}

static bool hires_mode_uses_ssyc_hd(zvp_hires_mode_t mode)
{
    hires_mode_desc_t d;
    return hires_describe_mode(mode, &d) && d.is_hd && d.is_422;
}

static void hires_format_status(zvp_hires_ctx_t *ctx, zvp_hires_mode_t mode)
{
    if (mode == ZVP_HIRES_MODE_OFF) {
        snprintf(ctx->status_msg, sizeof(ctx->status_msg),
                 ZVP_TR("已关闭 · 已恢复原厂参数", "Off · Stock restored", "Tắt · Khôi phục gốc", "切 · 純正パラメータ復元済", "ปิด · คืนค่าเดิมแล้ว", "Mati · Bawaan pulih", "已關閉 · 已恢復原廠引數"));
        return;
    }
    hires_mode_desc_t d;
    if (!hires_describe_mode(mode, &d)) {
        return;
    }
    static const char *const k_rate_s[4] = { "50M", "100M", "150M", "200M" };
    if (!d.is_hd && d.is_4k_out) {
        snprintf(ctx->status_msg, sizeof(ctx->status_msg),
                 ZVP_TR("已开启 4K 8bit 420 %uM (5/%u)", "Active 4K 8bit 420 %uM (5/%u)", "Bật 4K 8b 420 %uM (5/%u)", "有効 4K 8bit 420 %uM (5/%u)", "เปิด 4K 8bit 420 %uM (5/%u)", "Aktif 4K 8bit 420 %uM (5/%u)", "已開啟 4K 8bit 420 %uM (5/%u)"),
                 (d.tier == 3u) ? 200u : 150u,
                 (unsigned)ZVP_HIRES_SITE_COUNT);
        return;
    }
    const char *tag = d.is_hd ? "HD" : "1080p";
    snprintf(ctx->status_msg, sizeof(ctx->status_msg),
             ZVP_TR("已开启 %s %ubit %s %s", "Active %s %ubit %s %s", "Bật %s %ub %s %s", "有効 %s %ubit %s %s", "เปิด %s %ubit %s %s", "Aktif %s %ubit %s %s", "已開啟 %s %ubit %s %s"),
             tag,
             d.is_10b ? 10u : 8u,
             d.is_422 ? "422" : "420",
             k_rate_s[d.tier & 3u]);
}

int zvp_hires_set_mode(zvp_hires_ctx_t *ctx, zvp_hires_mode_t mode)
{
    if (!ctx || !ctx->initialized || (uint32_t)mode >= ZVP_HIRES_MODE_COUNT) {
        return -EINVAL;
    }
    if (!ctx->ops.phys_read || !ctx->ops.phys_write) {
        ctx->last_err = ZVP_HIRES_ERR_NO_OPS;
        ctx->last_err_site = -1;
        snprintf(ctx->status_msg, sizeof(ctx->status_msg), "%s",
                 ZVP_TR("内存读写接口未就绪", "Phys I/O not ready", "I/O vật lý chưa sẵn sàng", "物理メモリI/O未準備", "I/O หน่วยความจำไม่พร้อม", "Phys I/O belum siap", "記憶體讀寫介面未就緒"));
        return -ENODEV;
    }

    if (!verify_oril_header(ctx)) {
        ctx->last_err = ZVP_HIRES_ERR_ORIL_HDR;
        ctx->last_err_site = -1;
        snprintf(ctx->status_msg, sizeof(ctx->status_msg), "%s",
                 ZVP_TR("ORIL 版本指纹不匹配，已拒写", "ORIL mismatch, aborted", "Sai ORIL, đã dừng", "ORIL 不一致のため中止", "ORIL ไม่ตรง ยกเลิก", "ORIL tidak cocok, batal", "ORIL 版本指紋不匹配，已拒寫"));
        return -EINVAL;
    }

    /* SSYC HD .bss 槽仅在进入或退出 HD 4:2:2 模式时校验与改写 */
    bool touch_ssyc_hd = hires_mode_uses_ssyc_hd(mode) || hires_mode_uses_ssyc_hd(ctx->mode);
    uint8_t prev_snap[ZVP_HIRES_SITE_COUNT][ZVP_HIRES_MAX_SITE_BYTES];
    bool site_checked[ZVP_HIRES_SITE_COUNT];
    memset(site_checked, 0, sizeof(site_checked));

    for (uint32_t i = 0u; i < ZVP_HIRES_SITE_COUNT; i++) {
        const zvp_hires_site_t *s = &k_hires_sites[i];
        if (hires_site_is_ssyc_hd(i) && !touch_ssyc_hd) {
            continue;
        }
        if (s->len == 0u || s->len > ZVP_HIRES_MAX_SITE_BYTES ||
            ctx->ops.phys_read(s->pa, prev_snap[i], s->len) != 0 ||
            !site_bytes_valid(s, i, prev_snap[i])) {
            ctx->last_err = ZVP_HIRES_ERR_PREFLIGHT;
            ctx->last_err_site = (int32_t)i;
            snprintf(ctx->status_msg, sizeof(ctx->status_msg),
                     ZVP_TR("预检字节不匹配 (#%d)，已拒写", "Preflight mismatch (#%d)", "Sai dữ liệu ban đầu (#%d)", "事前検証不一致 (#%d)", "ตรวจสอบไม่ผ่าน (#%d)", "Preflight gagal (#%d)", "預檢位元組不匹配 (#%d)，已拒寫"),
                     (int)i);
            return -EFAULT;
        }
        site_checked[i] = true;
    }

    uint32_t written = 0u;
    for (uint32_t i = 0u; i < ZVP_HIRES_SITE_COUNT; i++) {
        if (!site_checked[i]) {
            continue;
        }
        const zvp_hires_site_t *s = &k_hires_sites[i];
        const uint8_t *want = hires_want_bytes(s, i, mode);
        bool changed = false;
        int wrc = write_and_verify_site(ctx, s, want, &changed);
        if (wrc != 0) {
            bool rb_ok = true;
            for (int32_t j = (int32_t)i; j >= 0; j--) {
                if (!site_checked[j]) {
                    continue;
                }
                if (write_and_verify_site(ctx, &k_hires_sites[j], prev_snap[j], NULL) != 0) {
                    rb_ok = false;
                }
            }
            ctx->last_err = rb_ok ? ZVP_HIRES_ERR_WRITE_ROLLED : ZVP_HIRES_ERR_ROLLBACK_FAIL;
            ctx->last_err_site = (int32_t)i;
            ctx->last_written = written;
            snprintf(ctx->status_msg, sizeof(ctx->status_msg),
                     rb_ok ? ZVP_TR("写入校验失败 (#%u)，已回滚", "Write fail (#%u), rolled back", "Lỗi ghi (#%u), đã hoàn tác", "書込検証失敗 (#%u)・復元済", "เขียนพลาด (#%u) คืนค่าแล้ว", "Gagal tulis (#%u), dipulih", "寫入校驗失敗 (#%u)，已回滾")
                           : ZVP_TR("写入与回滚失败 (#%u)", "Write & rollback fail (#%u)", "Lỗi ghi và hoàn tác (#%u)", "書込および復元失敗 (#%u)", "เขียนและคืนค่าพลาด (#%u)", "Gagal tulis & pulih (#%u)", "寫入與回滾失敗 (#%u)"),
                     (unsigned)i);
            return wrc;
        }
        if (changed) {
            written++;
        }
    }

    if (zvp_hires_needs_1080p_container(mode) &&
        !ctx->writer_hook_installed &&
        ctx->ops.find_module_base && ctx->ops.read_mem && ctx->ops.write_mem) {
        (void)zvp_hires_ensure_writer_hook(ctx);
    }

    __atomic_store_n(&ctx->mode, mode, __ATOMIC_RELEASE);
    ctx->last_err = ZVP_HIRES_ERR_NONE;
    ctx->last_err_site = -1;
    ctx->last_written = written;
    ctx->apply_count++;
    hires_format_status(ctx, mode);
    return 0;
}

bool zvp_hires_needs_1080p_container(zvp_hires_mode_t mode)
{
    if (mode == ZVP_HIRES_MODE_OFF) {
        return false;
    }
    hires_mode_desc_t d;
    if (!hires_describe_mode(mode, &d)) {
        return false;
    }
    /* 4.9K->4K 保持 3840x2160；HD 8b 420 不激活 APL0；其余 4.9K->1080p 与 APL0=1 同步模式均需修正 */
    return !d.is_4k_out && (!d.is_hd || d.is_422);
}

bool zvp_hires_rewrite_writer_param_dims(zvp_hires_mode_t mode,
                                         uint8_t *param_buf,
                                         size_t param_len,
                                         bool bypassed)
{
    if (bypassed || !param_buf || param_len < ZVP_HIRES_WRITER_PARAM_SIZE) {
        return false;
    }
    if (!zvp_hires_needs_1080p_container(mode)) {
        return false;
    }
    uint32_t w = rd_le32(param_buf + ZVP_HIRES_WRITER_PARAM_W_OFF);
    uint32_t h = rd_le32(param_buf + ZVP_HIRES_WRITER_PARAM_H_OFF);
    if (w != 3840u || h != 2160u) {
        return false;
    }
    /* 同步将 4K recMode (如 49=100M / 51=60M) 修正为 52 (P50MBPS -> qual=14)，
     * 避免停录注册 AVF_INFO 数据库时 FindProfileDataIndex(def=12, qual=12/10) 失败触发 0x1017 崩溃 */
    wr_le32(param_buf + ZVP_HIRES_WRITER_PARAM_W_OFF, 1920u);
    wr_le32(param_buf + ZVP_HIRES_WRITER_PARAM_H_OFF, 1080u);
    wr_le32(param_buf + ZVP_HIRES_WRITER_PARAM_RECMODE_OFF, ZVP_HIRES_WRITER_RECMODE_HD_50M);
    return true;
}

#if !defined(ZVP_HOST_TEST)
__attribute__((visibility("hidden")))
#endif
int zvp_hires_hook_set_param(void *self, const uint8_t *param)
{
    zvp_hires_ctx_t *ctx = __atomic_load_n(&s_active_hires_ctx, __ATOMIC_ACQUIRE);
    if (!ctx || !__atomic_load_n(&ctx->writer_hook_installed, __ATOMIC_ACQUIRE)) {
        return zvp_hires_orig_set_param(self, param);
    }

    __atomic_fetch_add(&ctx->writer_inflight, 1u, __ATOMIC_ACQ_REL);
    __atomic_fetch_add(&ctx->writer_hook_hits, 1u, __ATOMIC_RELAXED);

    uint8_t param_copy[ZVP_HIRES_WRITER_PARAM_SIZE];
    const uint8_t *pass_param = param;
    zvp_hires_mode_t mode = __atomic_load_n(&ctx->mode, __ATOMIC_ACQUIRE);
    bool bypassed = ctx->ops.is_bypassed ? ctx->ops.is_bypassed() : false;

    if (param && !bypassed && zvp_hires_needs_1080p_container(mode)) {
        uint32_t orig_rec_mode = rd_le32(param + ZVP_HIRES_WRITER_PARAM_RECMODE_OFF);
        memcpy(param_copy, param, sizeof(param_copy));
        if (zvp_hires_rewrite_writer_param_dims(mode, param_copy, sizeof(param_copy), bypassed)) {
            pass_param = param_copy;
            __atomic_fetch_add(&ctx->writer_hook_rewrites, 1u, __ATOMIC_RELAXED);
            hires_logf(ctx, "[hires] MP4/XML 容器参数修正: 3840x2160 (recMode=%u) -> 1920x1080 (recMode=%u, mode=%u)",
                       (unsigned)orig_rec_mode, (unsigned)ZVP_HIRES_WRITER_RECMODE_HD_50M, (unsigned)mode);
        }
    }

    int rc = zvp_hires_orig_set_param(self, pass_param);
    __atomic_fetch_sub(&ctx->writer_inflight, 1u, __ATOMIC_RELEASE);
    return rc;
}

int zvp_hires_ensure_writer_hook(zvp_hires_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    __atomic_store_n(&s_active_hires_ctx, ctx, __ATOMIC_RELEASE);
    if (__atomic_load_n(&ctx->writer_hook_installed, __ATOMIC_ACQUIRE)) {
        return 0;
    }
    if (!ctx->ops.find_module_base || !ctx->ops.read_mem || !ctx->ops.write_mem) {
        return -ENODEV;
    }

    uintptr_t base = ctx->ops.find_module_base("libmpr.so");
    if (!base) {
        return -ENOENT;
    }

    uintptr_t target = base + (uintptr_t)ZVP_HIRES_LIBMPR_SETPARAM_OFF;
    uint8_t probe[8] = { 0 };
    if (ctx->ops.read_mem(target, probe, sizeof(probe)) != 0) {
        hires_logf(ctx, "[hires] libmpr SetParam 读取失败 (addr=0x%lx)", (unsigned long)target);
        return -EIO;
    }

    uint8_t br[8];
    encode_thumb_abs_branch8(br, (uintptr_t)&zvp_hires_hook_set_param);
    if (memcmp(probe, br, sizeof(br)) == 0 &&
        zvp_hires_setparam_resume_slot != 0u &&
        zvp_hires_setparam_log_slot != 0u) {
        ctx->libmpr_base = base;
        __atomic_store_n(&ctx->writer_hook_installed, true, __ATOMIC_RELEASE);
        return 0;
    }

    if (memcmp(probe, k_orig_writer_set_param, sizeof(k_orig_writer_set_param)) != 0) {
        hires_logf(ctx, "[hires] libmpr SetParam 序言校验不匹配，跳过容器Hook (%02x%02x%02x%02x)",
                   probe[0], probe[1], probe[2], probe[3]);
        return -EFAULT;
    }

    uint32_t log_ptr = 0u;
    if (ctx->ops.read_mem(base + (uintptr_t)ZVP_HIRES_LIBMPR_SETPARAM_LOG_OFF,
                          &log_ptr, sizeof(log_ptr)) != 0 ||
        log_ptr == 0u) {
        hires_logf(ctx, "[hires] libmpr SetParam literal 读取失败");
        return -EFAULT;
    }

    uint32_t resume_addr = (uint32_t)(target + 8u) | 1u;
    if (ctx->ops.write_mem((uintptr_t)&zvp_hires_setparam_resume_slot,
                           &resume_addr, sizeof(resume_addr)) != 0 ||
        ctx->ops.write_mem((uintptr_t)&zvp_hires_setparam_log_slot,
                           &log_ptr, sizeof(log_ptr)) != 0) {
        hires_logf(ctx, "[hires] libmpr SetParam 跳板槽写入失败");
        return -EIO;
    }

    if (ctx->ops.write_mem(target, br, sizeof(br)) != 0) {
        hires_logf(ctx, "[hires] libmpr SetParam 内联分支写入失败");
        return -EIO;
    }

    uint8_t verify[8] = { 0 };
    if (ctx->ops.read_mem(target, verify, sizeof(verify)) != 0 ||
        memcmp(verify, br, sizeof(br)) != 0) {
        (void)ctx->ops.write_mem(target, k_orig_writer_set_param, sizeof(k_orig_writer_set_param));
        hires_logf(ctx, "[hires] libmpr SetParam 内联分支回读校验失败，已回滚");
        return -EFAULT;
    }

    ctx->libmpr_base = base;
    __atomic_store_n(&ctx->writer_hook_installed, true, __ATOMIC_RELEASE);
    hires_logf(ctx, "[hires] libmpr XavcMovieWriterFilter::SetParam 挂载成功 (base=0x%lx log=0x%x)",
               (unsigned long)base, (unsigned)log_ptr);
    return 0;
}

void zvp_hires_uninstall_writer_hook(zvp_hires_ctx_t *ctx)
{
    if (!ctx || !__atomic_load_n(&ctx->writer_hook_installed, __ATOMIC_ACQUIRE)) {
        return;
    }
    __atomic_store_n(&ctx->writer_hook_installed, false, __ATOMIC_RELEASE);
    __sync_synchronize();
    if (ctx->libmpr_base && ctx->ops.write_mem) {
        uintptr_t target = ctx->libmpr_base + (uintptr_t)ZVP_HIRES_LIBMPR_SETPARAM_OFF;
        (void)ctx->ops.write_mem(target, k_orig_writer_set_param, sizeof(k_orig_writer_set_param));
    }
    hires_logf(ctx, "[hires] 已卸载 libmpr SetParam 容器分辨率钩子");
}

int zvp_hires_shutdown(zvp_hires_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized || ctx->mode == ZVP_HIRES_MODE_OFF) {
        return 0;
    }
    return zvp_hires_set_mode(ctx, ZVP_HIRES_MODE_OFF);
}

zvp_movie_spec_t zvp_hires_required_movie_spec(uint8_t hires_mode, uint8_t og_mode)
{
    /* 全幅合并采样帧率优先级最高 (Mode 10 决定 24p vs 25/30p) */
    if (og_mode == 4u /* ZVP_OPENGATE_MODE_BINNING_24P */) {
        return ZVP_MOVIE_SPEC_HD_24P;
    }
    if (og_mode == 5u /* ZVP_OPENGATE_MODE_BINNING_30P */) {
        return ZVP_MOVIE_SPEC_HD_30P;
    }

    zvp_hires_mode_t hm = (zvp_hires_mode_t)hires_mode;
    if (zvp_hires_is_49k_mode(hm)) {
        return ZVP_MOVIE_SPEC_4K_30P;
    }
    if (zvp_hires_is_hd_mode(hm)) {
        return ZVP_MOVIE_SPEC_HD_30P;
    }
    return ZVP_MOVIE_SPEC_STOCK;
}

bool zvp_movie_format_is_hd(uint8_t fmt_main, uint8_t fmt_spec, uint8_t sz, bool is_mr)
{
    return fmt_main == 9u && sz == 0u && (is_mr || fmt_spec == 10u);
}

/* ============================================================================
 * 录像录制规格 Backup 快照序列化 / 校验（Issue #115）
 * ========================================================================== */

uint32_t zvp_movie_snap_crc32(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = ~0u;
    for (size_t i = 0u; i < len; ++i) {
        c ^= p[i];
        for (uint32_t j = 0u; j < 8u; ++j) {
            c = (c >> 1) ^ ((0u - (c & 1u)) & 0xedb88320u);
        }
    }
    return ~c;
}

void zvp_movie_snap_finalize(zvp_movie_snap_disk_t *snap,
                             uint8_t count,
                             uint8_t dirty,
                             uint8_t tv_sys,
                             const uint8_t *vals,
                             const uint8_t *valid)
{
    if (!snap) {
        return;
    }
    memset(snap, 0, sizeof(*snap));
    snap->magic = ZVP_MOVIE_SNAP_MAGIC;
    snap->version = (uint16_t)ZVP_MOVIE_SNAP_VERSION;
    snap->count = (count <= ZVP_MOVIE_SNAP_MAX_KEYS) ? count : (uint8_t)ZVP_MOVIE_SNAP_MAX_KEYS;
    snap->dirty = dirty ? 1u : 0u;
    snap->tv_sys = tv_sys;
    if (vals) {
        memcpy(snap->vals, vals, snap->count);
    }
    if (valid) {
        memcpy(snap->valid, valid, snap->count);
    }
    snap->crc32 = zvp_movie_snap_crc32(snap, offsetof(zvp_movie_snap_disk_t, crc32));
}

void zvp_movie_snap_set_dirty(zvp_movie_snap_disk_t *snap, uint8_t dirty)
{
    if (!snap) {
        return;
    }
    snap->dirty = dirty ? 1u : 0u;
    snap->crc32 = zvp_movie_snap_crc32(snap, offsetof(zvp_movie_snap_disk_t, crc32));
}

bool zvp_movie_snap_validate(const zvp_movie_snap_disk_t *snap, size_t read_len)
{
    if (!snap || read_len != sizeof(*snap)) {
        return false;
    }
    if (snap->magic != ZVP_MOVIE_SNAP_MAGIC ||
        snap->version != (uint16_t)ZVP_MOVIE_SNAP_VERSION ||
        snap->count == 0u || snap->count > ZVP_MOVIE_SNAP_MAX_KEYS) {
        return false;
    }
    uint32_t expect = zvp_movie_snap_crc32(snap, offsetof(zvp_movie_snap_disk_t, crc32));
    return snap->crc32 == expect;
}

bool zvp_movie_sync_tv_sys_valid(int tv_read_rc, uint8_t tv_sys)
{
    return tv_read_rc == 0 && (tv_sys == 0u || tv_sys == 1u);
}

bool zvp_movie_sync_spec_allowed(bool is_ntsc, zvp_movie_spec_t spec)
{
    if (spec < ZVP_MOVIE_SPEC_4K_30P || spec > ZVP_MOVIE_SPEC_HD_30P) {
        return false;
    }
    /* Issue #115：目前只有 NTSC 固定表经过实机验证；PAL 无已验证表时拒绝写 Backup */
    return is_ntsc;
}
