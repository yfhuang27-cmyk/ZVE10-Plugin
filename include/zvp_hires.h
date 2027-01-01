#ifndef ZVP_HIRES_H
#define ZVP_HIRES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * ZV-E10 4.9K 超采 1080p + 10-bit 4:2:2 + 147M RAM-only 控制模块
 *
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
 *
 * 1. 4.9K 超采模式 (ZVP_HIRES_MODE_49K_*):
 *   在相机处于 XAVC S 4K 30p (29.97p, 100M) 档位时，前端保持 4.9K (4896x2760)
 *   无合并读出，将 4K 编码管线切换为 1080p 8/10-bit 4:2:2 (100/150/200M) 或 4K 150M。
 * 2. 全幅合并采样 HD 模式 (ZVP_HIRES_MODE_HD_*):
 *   配合 zvp_opengate (Mode 10 3x3 全幅 16:9 合并采样) 在相机 XAVC S HD 24p/25p/30p
 *   档位下运行：支持 8-bit 4:2:0 (50/100/150/200M，机内直接回放) 与 8/10-bit 4:2:2
 *   (50/100/150/200M，未压缩 UYVY 直通 IMOLA + 4K 同步防误录)。
 *
 * 安全约束：
 *   - 每次写入前均强制校验 av-cam.bin ORIL v4 头与 .data VA/Size 指纹；
 *   - 全位点只读 preflight：任一位点既非原厂字节也非合法目标字节即刻中止；
 *   - 写入后逐字节回读核验，任一位点失败自动回滚至写入前状态或原厂字节；
 *   - 关闭 (OFF) 与全量复位时 100% 字节级还原，不写入任何机身闪存。
 * ========================================================================== */

#define ZVP_HIRES_AVCAM_PA_BASE   0x035C6000u
#define ZVP_HIRES_ORIL_MAGIC_0    0xEA00000Au
#define ZVP_HIRES_ORIL_MAGIC_1    0x4C49524Fu /* "ORIL" */
#define ZVP_HIRES_ORIL_VERSION    0x00000004u
#define ZVP_HIRES_ORIL_DATA_VA    0x64560700u /* ZV-E10 2.02/2.03 av-cam.bin */
#define ZVP_HIRES_ORIL_DATA_SZ    0x000D7A20u

#define ZVP_HIRES_SITE_COUNT      33u
#define ZVP_HIRES_CORE_SITE_COUNT 11u
#define ZVP_HIRES_MP4_DIM_SITE    32u
#define ZVP_HIRES_MAX_SITE_BYTES  42u

/* libmpr.so :: XavcMovieWriterFilter::SetParam(self, param) 容器/XML 参数同步钩子 */
#define ZVP_HIRES_LIBMPR_SETPARAM_OFF     0x006376D8u
#define ZVP_HIRES_LIBMPR_SETPARAM_LOG_OFF 0x00637948u
#define ZVP_HIRES_WRITER_PARAM_SIZE       92u
#define ZVP_HIRES_WRITER_PARAM_RECMODE_OFF 0x00u
#define ZVP_HIRES_WRITER_PARAM_W_OFF      0x10u
#define ZVP_HIRES_WRITER_PARAM_H_OFF      0x14u
#define ZVP_HIRES_WRITER_RECMODE_HD_50M   52u /* P50MBPS -> AviSeqRec qual=14，匹配 def=12 (1080p) 的 AviSetDef 槽位 */

typedef enum {
    ZVP_HIRES_MODE_OFF = 0,
    ZVP_HIRES_MODE_49K_100M = 1,
    ZVP_HIRES_MODE_49K_150M = 2,
    ZVP_HIRES_MODE_49K_4K_150M = 3,
    ZVP_HIRES_MODE_49K_200M = 4,
    ZVP_HIRES_MODE_49K_8B_100M = 5,
    ZVP_HIRES_MODE_49K_8B_150M = 6,
    ZVP_HIRES_MODE_49K_8B_200M = 7,
    /* 全幅合并采样 HD 档位 (rows 12/13/14: 29.97p / 25p / 23.98p) */
    ZVP_HIRES_MODE_HD_8B_420_100M = 8,
    ZVP_HIRES_MODE_HD_8B_420_150M = 9,
    ZVP_HIRES_MODE_HD_8B_420_200M = 10,
    ZVP_HIRES_MODE_HD_8B_422_50M  = 11,
    ZVP_HIRES_MODE_HD_8B_422_100M = 12,
    ZVP_HIRES_MODE_HD_8B_422_150M = 13,
    ZVP_HIRES_MODE_HD_8B_422_200M = 14,
    ZVP_HIRES_MODE_HD_10B_422_50M  = 15,
    ZVP_HIRES_MODE_HD_10B_422_100M = 16,
    ZVP_HIRES_MODE_HD_10B_422_150M = 17,
    ZVP_HIRES_MODE_HD_10B_422_200M = 18,
    ZVP_HIRES_MODE_49K_4K_200M = 19,
    ZVP_HIRES_MODE_COUNT
} zvp_hires_mode_t;

typedef enum {
    ZVP_HIRES_ERR_NONE = 0,
    ZVP_HIRES_ERR_NO_OPS = 1,
    ZVP_HIRES_ERR_ORIL_HDR = 2,
    ZVP_HIRES_ERR_PREFLIGHT = 3,
    ZVP_HIRES_ERR_WRITE_ROLLED = 4,
    ZVP_HIRES_ERR_ROLLBACK_FAIL = 5
} zvp_hires_err_t;

typedef struct zvp_hires_site {
    uint32_t pa;
    uint8_t  len;
    uint8_t  stock[ZVP_HIRES_MAX_SITE_BYTES];
    uint8_t  patched[ZVP_HIRES_MAX_SITE_BYTES];
} zvp_hires_site_t;

typedef struct zvp_hires_platform_ops {
    int (*phys_read)(uint32_t pa, void *out_buf, size_t len);
    int (*phys_write)(uint32_t pa, const void *in_buf, size_t len);
    uintptr_t (*find_module_base)(const char *soname);
    int (*read_mem)(uintptr_t addr, void *out_buf, size_t len);
    int (*write_mem)(uintptr_t addr, const void *in_buf, size_t len);
    bool (*is_bypassed)(void);
    void (*log_msg)(const char *msg);
} zvp_hires_platform_ops_t;

typedef struct zvp_hires_ctx {
    bool initialized;
    zvp_hires_mode_t mode;
    zvp_hires_err_t  last_err;
    int32_t  last_err_site; /* 出错位点索引 (0..10), 无错为 -1 */
    uint32_t last_written;  /* 最近一次实际发生字节改写的位点数 */
    uint32_t apply_count;
    bool     writer_hook_installed;
    uintptr_t libmpr_base;
    volatile uint32_t writer_inflight;
    uint32_t writer_hook_hits;
    uint32_t writer_hook_rewrites;
    char     status_msg[96];
    zvp_hires_platform_ops_t ops;
} zvp_hires_ctx_t;

/**
 * @brief 获取 4.9K 超采 1080p + 10-bit 4:2:2 + 147M 补丁位点只读表（供校验与测试）。
 */
const zvp_hires_site_t *zvp_hires_get_sites(uint32_t *out_count);

/**
 * @brief 初始化超采模块上下文（纯内存状态置为 OFF，不修改物理内存）。
 */
void zvp_hires_init(zvp_hires_ctx_t *ctx, const zvp_hires_platform_ops_t *ops);

/**
 * @brief 切换超采模式，执行 ORIL 指纹 + 全位点 preflight + 写回校验。
 * @return 0 成功；负值失败（若写失败已自动回滚至原厂字节）。
 */
int zvp_hires_set_mode(zvp_hires_ctx_t *ctx, zvp_hires_mode_t mode);

/**
 * @brief 关闭超采并强制还原全部分支为原厂字节（供退出或全量复位调用）。
 * @return 0 成功；负值表示写入恢复失败。
 */
int zvp_hires_shutdown(zvp_hires_ctx_t *ctx);

/**
 * @brief 判断指定超采模式是否需要把 4K (3840x2160) 写入容器/XML 尺寸同步修正为 1920x1080。
 */
bool zvp_hires_needs_1080p_container(zvp_hires_mode_t mode);

/**
 * @brief 按当前模式原地修正 XavcMovieWriterFilter::SetParam 参数副本中的容器尺寸与档位枚举。
 * @return true 表示已将 3840x2160 及对应 4K recMode 同步为 1920x1080 / HD 50M (52)；false 表示保持原样。
 */
bool zvp_hires_rewrite_writer_param_dims(zvp_hires_mode_t mode,
                                         uint8_t *param_buf,
                                         size_t param_len,
                                         bool bypassed);

/**
 * @brief 安装或确认 libmpr.so XavcMovieWriterFilter::SetParam 内联容器分辨率钩子。
 * @return 0 已就绪或安装成功；负值表示尚未就绪或序言校验失败（Fail-Closed）。
 */
int zvp_hires_ensure_writer_hook(zvp_hires_ctx_t *ctx);

/**
 * @brief 安全卸载 libmpr.so 内联钩子并还原原厂 8 字节序言。
 */
void zvp_hires_uninstall_writer_hook(zvp_hires_ctx_t *ctx);

#ifdef ZVP_HOST_TEST
int zvp_hires_hook_set_param(void *self, const uint8_t *param);
void zvp_hires_host_set_orig_cb(int (*cb)(void *self, const uint8_t *param),
                                uint32_t **out_resume_slot,
                                uint32_t **out_log_slot);
#endif

/**
 * @brief 获取当前模式（供 UI 展示与状态判断）。
 */
static inline bool zvp_hires_is_enabled(const zvp_hires_ctx_t *ctx)
{
    return ctx && ctx->mode != ZVP_HIRES_MODE_OFF;
}

static inline bool zvp_hires_is_49k_mode(zvp_hires_mode_t mode)
{
    return (mode >= ZVP_HIRES_MODE_49K_100M && mode <= ZVP_HIRES_MODE_49K_8B_200M) ||
           mode == ZVP_HIRES_MODE_49K_4K_200M;
}

static inline bool zvp_hires_is_hd_mode(zvp_hires_mode_t mode)
{
    return mode >= ZVP_HIRES_MODE_HD_8B_420_100M && mode <= ZVP_HIRES_MODE_HD_10B_422_200M;
}

typedef enum {
    ZVP_MOVIE_SPEC_STOCK = 0,
    ZVP_MOVIE_SPEC_4K_30P = 1, /* XAVC S 4K: NTSC 30p 100M / PAL 25p 100M */
    ZVP_MOVIE_SPEC_HD_24P = 2, /* XAVC S HD: 24p 50M */
    ZVP_MOVIE_SPEC_HD_30P = 3  /* XAVC S HD: NTSC 30p 50M / PAL 25p 50M */
} zvp_movie_spec_t;

/**
 * @brief 根据超采与 Open Gate 组合模式，推导索尼机身应同步切换的原厂录制规格。
 */
zvp_movie_spec_t zvp_hires_required_movie_spec(uint8_t hires_mode, uint8_t og_mode);

/**
 * @brief 判定录像 Backup 字段是否处于 XAVC S 1080p HD 档位（不区分 NTSC/PAL 帧率表）。
 *        用于选择 OpenGate 前确认机身已切到原厂 HD，避免在 4K 管线上套用 OpenGate 位点。
 */
bool zvp_movie_format_is_hd(uint8_t fmt_main, uint8_t fmt_spec, uint8_t sz, bool is_mr);

/* ============================================================================
 * 录像录制规格 Backup 快照（Issue #115 持久化回滚）
 *
 * 原厂录像格式 Backup 键一旦被 movie_sync 改写，必须保证在断电/拔电池/卸载后
 * 仍能还原。快照带 magic/version/count/CRC32 持久化到 /setting/zvp/movie_snap.bin，
 * 且只有磁盘上不存在有效快照时才允许从 Backup 重新抓取，防止把插件值误当原值。
 * ========================================================================== */
#define ZVP_MOVIE_SNAP_DIR         "/setting/zvp"
#define ZVP_MOVIE_SNAP_PATH        "/setting/zvp/movie_snap.bin"
#define ZVP_MOVIE_SNAP_MAGIC       0x5A564D53u /* "ZVMS" */
#define ZVP_MOVIE_SNAP_VERSION     1u
#define ZVP_MOVIE_SNAP_MAX_KEYS    24u

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint8_t  count;   /* 有效键数量，必须 <= ZVP_MOVIE_SNAP_MAX_KEYS */
    uint8_t  dirty;   /* 1 = 插件预设可能已写入 Backup 且尚未还原 */
    uint8_t  tv_sys;  /* 捕获时制式: 0=PAL, 1=NTSC */
    uint8_t  reserved[3];
    uint8_t  vals[ZVP_MOVIE_SNAP_MAX_KEYS];
    uint8_t  valid[ZVP_MOVIE_SNAP_MAX_KEYS];
    uint32_t crc32;   /* 覆盖 crc32 字段之前的全部字节 */
} zvp_movie_snap_disk_t;

uint32_t zvp_movie_snap_crc32(const void *data, size_t len);

/**
 * @brief 填充快照头、数据与 CRC32（其余字段清零）。
 */
void zvp_movie_snap_finalize(zvp_movie_snap_disk_t *snap,
                             uint8_t count,
                             uint8_t dirty,
                             uint8_t tv_sys,
                             const uint8_t *vals,
                             const uint8_t *valid);

/**
 * @brief 修改 dirty 标志并重算 CRC32。
 */
void zvp_movie_snap_set_dirty(zvp_movie_snap_disk_t *snap, uint8_t dirty);

/**
 * @brief 校验读取长度、magic、version、count 与 CRC32。
 */
bool zvp_movie_snap_validate(const zvp_movie_snap_disk_t *snap, size_t read_len);

/**
 * @brief tv_sys 读取结果是否可信（读取成功且取值为 0/1）。
 */
bool zvp_movie_sync_tv_sys_valid(int tv_read_rc, uint8_t tv_sys);

/**
 * @brief 当前制式是否允许写入对应录制规格表。
 *        目前仅 NTSC 表经过实机验证；PAL 无已验证表时拒绝写入 Backup。
 */
bool zvp_movie_sync_spec_allowed(bool is_ntsc, zvp_movie_spec_t spec);

/* 录像高采 / OpenGate 试运行熔断标志（持久化于 zvp_prefs.bin hires_reserved[0]，Issue #47） */
#define ZVP_HIRES_TRIAL_FLAG_PENDING      0xA5u
#define ZVP_HIRES_TRIAL_HEALTHY_MS        10000u

static inline bool zvp_hires_trial_should_downgrade(uint8_t trial_flag,
                                                    uint8_t hires_mode,
                                                    uint8_t og_mode)
{
    return trial_flag == ZVP_HIRES_TRIAL_FLAG_PENDING &&
           (hires_mode != (uint8_t)ZVP_HIRES_MODE_OFF || og_mode != 0u);
}

#ifdef __cplusplus
}
#endif

#endif /* ZVP_HIRES_H */
