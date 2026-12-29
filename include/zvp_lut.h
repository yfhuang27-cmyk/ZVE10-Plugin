#ifndef ZVP_LUT_H
#define ZVP_LUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "zvp_color_shm.h"
#include "zvp_color_stock_tables.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Sony ZV-E10 净室自主四通道色彩滤镜引擎 (LIRO Hook + Ping-Pong SHM + ZPLOOK01)
 * ========================================================================== */

#define ZVP_LUT_MAX_DYN_LOOKS     72u
#define ZVP_LUT_LEGACY_64_LOOKS   64u
#define ZVP_LUT_VISIBLE_LOOKS     72u
#define ZVP_LUT_NUM_SLOTS         (ZVP_LUT_VISIBLE_LOOKS + 1u) /* 0=关闭, 1..72=自定义滤镜 */
#define ZVP_LUT_ID_BYTES          32u
#define ZVP_LUT_NAME_BYTES        64u
#define ZVP_LUT_SHORT_BYTES       8u

#define ZVP_LUT_BUNDLE_MAGIC           "ZPLOOK01"
#define ZVP_LUT_BUNDLE_HEADER          24u
#define ZVP_LUT_BUNDLE_ENTRY           2604u
#define ZVP_LUT_BUNDLE_ENTRY_V2        2656u
#define ZVP_LUT_ENTRY_EXT_DYN_CHROMA   (1u << 0)
#define ZVP_LUT_BUNDLE_MAX_BYTES       (ZVP_LUT_BUNDLE_HEADER + ZVP_LUT_VISIBLE_LOOKS * ZVP_LUT_BUNDLE_ENTRY_V2 + 4u)

#define ZVP_LUT_CFG_MAGIC         0x5A504346u /* "ZPCF" */
#define ZVP_LUT_CFG_VERSION       6u
#define ZVP_LUT_CFG_VERSION_V5    5u
#define ZVP_LUT_CFG_VERSION_V4    4u
#define ZVP_LUT_CFG_VERSION_V3    3u
#define ZVP_LUT_CFG_FLAG_LEGACY_V1 0x01u
#define ZVP_LUT_CFG_FLAG_LEGACY_V2 0x02u
#define ZVP_LUT_STRENGTH_MIN      1u          /* 10% */
#define ZVP_LUT_STRENGTH_DEFAULT  10u         /* 100% */
#define ZVP_LUT_STRENGTH_MAX      20u         /* 200% */
#define ZVP_LUT_SHARPNESS_NATIVE  127
#define ZVP_LUT_SHARPNESS_MIN     (-5)
#define ZVP_LUT_SHARPNESS_MAX     5
#define ZVP_LUT_GRAIN_MIN         0
#define ZVP_LUT_GRAIN_MAX         5
#define ZVP_LUT_SOFT_MIN          0
#define ZVP_LUT_SOFT_MAX          2
#define ZVP_LUT_EXT_MIN           (-5)
#define ZVP_LUT_EXT_MAX           5

#define ZVP_LUT_DIR_PATH          "/setting/zvp"
#define ZVP_LUT_BUNDLE_PATH       "/setting/zvp/zvp_looks.zplook"
#define ZVP_LUT_CFG_PATH          "/setting/zvp/zvp_color.cfg"
#define ZVP_LUT_EMBED_DEFAULT_PATH    "__EMBEDDED__"
#define ZVP_LUT_EMBED_LEGACY_V1_PATH  "__EMBEDDED_LEGACY_V1__"
#define ZVP_LUT_EMBED_LEGACY_V2_PATH  "__EMBEDDED_LEGACY_V2__"
#define ZVP_LUT_EMBED_FUJI_SLOG3_PATH "__EMBEDDED_FUJI_SLOG3__"
#define ZVP_LUT_EMBED_FUJI12_PATH     "__EMBEDDED_FUJI12__"
#define ZVP_LUT_EMBED_ARRI10_PATH     "__EMBEDDED_ARRI10__"

#define ZVP_LUT_SD_MAX_ITEMS      16u
#define ZVP_LUT_SD_NAME_LEN       64u
#define ZVP_LUT_SD_PATH_LEN       128u

typedef struct zvp_lut_sd_item {
    char     name[ZVP_LUT_SD_NAME_LEN];
    char     path[ZVP_LUT_SD_PATH_LEN];
    uint32_t size;
    uint8_t  look_count;
    bool     is_embedded;
    bool     is_current;
} zvp_lut_sd_item_t;

typedef struct zvp_lut_adjust {
    int8_t  contrast;
    int8_t  saturation;
    int8_t  highlights;
    int8_t  shadows;
    uint8_t fade;
    uint8_t strength10;
} zvp_lut_adjust_t;

/* 滤镜级独立扩展微调：白平衡双轴偏移与高光/阴影分离色调（不修改 ZPLOOK01 包布局） */
typedef struct zvp_lut_ext_adjust {
    int8_t wb_ba;    /* -5..+5 独立色温偏移 (B..A) */
    int8_t wb_gm;    /* -5..+5 独立色调偏移 (G..M) */
    int8_t split_sh; /* -5..+5 阴影分离色调 (青..暖) */
    int8_t split_hi; /* -5..+5 高光分离色调 (青..暖) */
} zvp_lut_ext_adjust_t;

/* 单槽位解码后的完整硬件包（同时供微调与调色盘合成使用） */
typedef struct zvp_lut_slot_packet {
    uint32_t slot_idx;
    uint32_t ch_mask;
    uint32_t flags;
    int16_t  photo_matrix[9];
    int16_t  live_matrix[9];
    int16_t  photo_coef[8];
    int16_t  live_coef[8];
    uint8_t  lut_blend_y;
    uint8_t  lut_blend_c;
    uint8_t  lut_mode_flag;
    uint8_t  lut_bypass_hi;
    uint32_t grid1620[405];
    uint32_t ec_sub0_y96[96];
    uint32_t ec_sub1_y96[96];
    uint8_t  ec_sub0_exps[9];
    uint8_t  ec_sub1_exps[9];
    uint8_t  pad[2];
    int16_t  dyn_d1[8];
    int16_t  dyn_d2[8];
    int16_t  dyn_ref_offset[8];
    uint16_t dyn_sat_mul_q10;
    uint16_t dyn_pad;
} zvp_lut_slot_packet_t;

typedef struct zvp_lut_cfg_look {
    char             id[ZVP_LUT_ID_BYTES];
    zvp_lut_adjust_t adjust;
} zvp_lut_cfg_look_t;

typedef struct zvp_lut_cfg_disk_v2 {
    uint32_t           magic;
    uint32_t           version;
    char               selected_id[ZVP_LUT_ID_BYTES];
    zvp_lut_cfg_look_t looks[ZVP_LUT_LEGACY_64_LOOKS];
    int8_t             sharpness[ZVP_LUT_LEGACY_64_LOOKS];
    uint32_t           crc32;
} zvp_lut_cfg_disk_v2_t;

typedef struct zvp_lut_cfg_disk_v3 {
    uint32_t           magic;
    uint32_t           version;
    char               selected_id[ZVP_LUT_ID_BYTES];
    zvp_lut_cfg_look_t looks[ZVP_LUT_LEGACY_64_LOOKS];
    int8_t             sharpness[ZVP_LUT_LEGACY_64_LOOKS];
    uint8_t            grain[ZVP_LUT_LEGACY_64_LOOKS];
    uint8_t            soft[ZVP_LUT_LEGACY_64_LOOKS];
    uint32_t           crc32;
} zvp_lut_cfg_disk_v3_t;

typedef struct zvp_lut_cfg_disk_v4 {
    uint32_t           magic;
    uint32_t           version;
    char               selected_id[ZVP_LUT_ID_BYTES];
    zvp_lut_cfg_look_t looks[ZVP_LUT_LEGACY_64_LOOKS];
    int8_t             sharpness[ZVP_LUT_LEGACY_64_LOOKS];
    uint8_t            grain[ZVP_LUT_LEGACY_64_LOOKS];
    uint8_t            soft[ZVP_LUT_LEGACY_64_LOOKS];
    char               favorite_ids[ZVP_LUT_LEGACY_64_LOOKS][ZVP_LUT_ID_BYTES];
    uint8_t            favorite_count;
    uint8_t            fav_reserved[3];
    uint32_t           crc32;
} zvp_lut_cfg_disk_v4_t;

typedef struct zvp_lut_cfg_disk_v5 {
    uint32_t               magic;
    uint32_t               version;
    char                   selected_id[ZVP_LUT_ID_BYTES];
    zvp_lut_cfg_look_t     looks[ZVP_LUT_LEGACY_64_LOOKS];
    int8_t                 sharpness[ZVP_LUT_LEGACY_64_LOOKS];
    uint8_t                grain[ZVP_LUT_LEGACY_64_LOOKS];
    uint8_t                soft[ZVP_LUT_LEGACY_64_LOOKS];
    char                   favorite_ids[ZVP_LUT_LEGACY_64_LOOKS][ZVP_LUT_ID_BYTES];
    uint8_t                favorite_count;
    uint8_t                fav_reserved[3];
    zvp_lut_ext_adjust_t   ext_looks[ZVP_LUT_LEGACY_64_LOOKS];
    uint32_t               crc32;
} zvp_lut_cfg_disk_v5_t;

typedef struct zvp_lut_cfg_disk {
    uint32_t               magic;
    uint32_t               version;
    char                   selected_id[ZVP_LUT_ID_BYTES];
    zvp_lut_cfg_look_t     looks[ZVP_LUT_VISIBLE_LOOKS];
    int8_t                 sharpness[ZVP_LUT_VISIBLE_LOOKS];
    uint8_t                grain[ZVP_LUT_VISIBLE_LOOKS];
    uint8_t                soft[ZVP_LUT_VISIBLE_LOOKS];
    char                   favorite_ids[ZVP_LUT_VISIBLE_LOOKS][ZVP_LUT_ID_BYTES];
    uint8_t                favorite_count;
    uint8_t                fav_reserved[3];
    zvp_lut_ext_adjust_t   ext_looks[ZVP_LUT_VISIBLE_LOOKS];
    uint32_t               crc32;
} zvp_lut_cfg_disk_t;

typedef struct zvp_lut_preview_info {
    int32_t rc;
    int32_t style;
    int32_t box;
    int32_t contrast;
    int32_t saturation;
    int32_t stock_sharpness;
    int32_t applied_sharpness;
} zvp_lut_preview_info_t;

typedef enum {
    ZVP_LUT_PARAM_STRENGTH   = 0,
    ZVP_LUT_PARAM_CONTRAST   = 1,
    ZVP_LUT_PARAM_HIGHLIGHTS = 2,
    ZVP_LUT_PARAM_SHADOWS    = 3,
    ZVP_LUT_PARAM_FADE       = 4,
    ZVP_LUT_PARAM_SATURATION = 5,
    ZVP_LUT_PARAM_SHARPNESS  = 6,
    ZVP_LUT_PARAM_GRAIN      = 7,
    ZVP_LUT_PARAM_SOFT       = 8,
    ZVP_LUT_PARAM_WB_BA      = 9,
    ZVP_LUT_PARAM_WB_GM      = 10,
    ZVP_LUT_PARAM_SPLIT_SH   = 11,
    ZVP_LUT_PARAM_SPLIT_HI   = 12,
    ZVP_LUT_PARAM_COUNT      = 13
} zvp_lut_param_t;

typedef struct zvp_lut_platform_ops {
    int  (*phys_read)(uint32_t paddr, void *buf, size_t len);
    int  (*phys_write)(uint32_t paddr, const void *buf, size_t len);
    int  (*read_file)(const char *path, void *buf, size_t cap, size_t *out_len);
    int  (*atomic_write_file)(const char *dir, const char *path, const void *buf, size_t len);
    int  (*refresh_preview)(int8_t req_sharpness, int8_t *io_native_sharpness, zvp_lut_preview_info_t *out_info);
    int  (*scan_sd_bundles)(zvp_lut_sd_item_t *out_items, uint32_t max_items, uint32_t *out_count);
    int  (*read_sd_file)(const char *path, void *buf, size_t cap, size_t *out_len);
    const void *hook_blob_data;
    size_t      hook_blob_len;
    const void *default_bundle_data;
    size_t      default_bundle_len;
    const void *legacy_v1_bundle_data;
    size_t      legacy_v1_bundle_len;
    const void *legacy_v2_bundle_data;
    size_t      legacy_v2_bundle_len;
    const void *fuji_slog3_bundle_data;
    size_t      fuji_slog3_bundle_len;
    const void *fuji12_bundle_data;
    size_t      fuji12_bundle_len;
    const void *arri10_bundle_data;
    size_t      arri10_bundle_len;
    int  (*remove_file)(const char *path);
    int  (*apply_yap_grain)(uint8_t level);
    int  (*apply_dcv_mode)(uint8_t mode);
} zvp_lut_platform_ops_t;

typedef struct zvp_lut_ctx {
    bool     initialized;
    bool     bundle_ready;
    bool     bundle_from_embedded;
    uint8_t  active_embed_kind; /* 0=外置, 1=内置V3默认, 2=内置富士12, 3=内置阿莱10, 4=内置V1Fuji, 5=旧V2(已移除), 6=旧富士SL3(已移除) */
    bool     hook_installed;
    bool     cfg_dirty;

    /* 三级独立微调草稿会话与取消回滚快照 */
    bool                 fine_editing;
    uint32_t             fine_sel;
    zvp_lut_adjust_t     fine_saved_adjust;
    zvp_lut_ext_adjust_t fine_saved_ext;
    int8_t               fine_saved_sharpness;
    uint8_t              fine_saved_grain;
    uint8_t              fine_saved_soft;

    uint32_t bundle_digest;
    uint32_t bundle_size;
    uint32_t bundle_version;
    uint32_t bundle_entry_size;
    uint32_t num_slots; /* 1..65 (0=关闭 LUT, 1..count=自定义滤镜) */
    uint32_t active_sel;
    int8_t   native_sharpness;
    /* 唤醒静默窗口内暂缓 viewUnified2 原生预览调用（get_stock/submit），仅写 SHM 不碰原厂视图管线 */
    bool     preview_hold;
    /* 休眠/关机前已把 SHM 切到 BYPASS（唤醒恢复时清除） */
    bool     power_quiesced;

    char                 look_ids[ZVP_LUT_NUM_SLOTS][ZVP_LUT_ID_BYTES];
    char                 look_names[ZVP_LUT_NUM_SLOTS][ZVP_LUT_NAME_BYTES];
    char                 look_short_names[ZVP_LUT_NUM_SLOTS][ZVP_LUT_SHORT_BYTES];
    zvp_lut_adjust_t     default_adjust[ZVP_LUT_NUM_SLOTS];
    zvp_lut_adjust_t     adjust[ZVP_LUT_NUM_SLOTS];
    zvp_lut_ext_adjust_t ext_adjust[ZVP_LUT_NUM_SLOTS];
    int8_t           sharpness[ZVP_LUT_NUM_SLOTS];
    uint8_t          grain[ZVP_LUT_NUM_SLOTS];
    uint8_t          soft[ZVP_LUT_NUM_SLOTS];
    uint8_t          applied_grain;
    uint8_t          applied_soft;
    bool             favorite[ZVP_LUT_NUM_SLOTS];
    char             favorite_ids[ZVP_LUT_VISIBLE_LOOKS][ZVP_LUT_ID_BYTES];
    uint8_t          favorite_count;

    int      last_hook_rc;
    int      last_apply_rc;
    int      last_cfg_rc;
    zvp_lut_preview_info_t last_preview;
    char     last_msg[128];

    uint32_t kernel_catalog_digest; /* 当前 SHM 生效标识（含调色盘临时覆盖态） */
    bool     pal_override_active;   /* true 表示 SHM 当前处于调色盘单槽临时热覆盖状态 */
    uint32_t pal_override_seq;      /* 单槽热覆盖递增序号 */

    uint8_t  bundle_bytes[ZVP_LUT_BUNDLE_MAX_BYTES];
    zvp_lut_platform_ops_t ops;
} zvp_lut_ctx_t;

/* 纯工具与校验接口 */
uint32_t zvp_lut_crc32(const void *data, size_t len);
bool     zvp_lut_adjust_valid(zvp_lut_adjust_t a);
bool     zvp_lut_ext_adjust_valid(const zvp_lut_ext_adjust_t *ext);
void     zvp_lut_ext_adjust_zero(zvp_lut_ext_adjust_t *ext);
bool     zvp_lut_sharpness_valid(int value);
bool     zvp_lut_grain_valid(int value);
bool     zvp_lut_soft_valid(int value);
uint32_t zvp_lut_pack_adjust(zvp_lut_adjust_t a);
zvp_lut_adjust_t zvp_lut_unpack_adjust(uint32_t bits);
const char *zvp_lut_short_display_name(const char *look_id, const char *raw_name);
void     zvp_lut_fill_stock_packet(zvp_lut_slot_packet_t *out_pkt);
void     zvp_lut_srgb_to_hw_matrix3x3(const double srgb_m[3][3], double out_hw_m[3][3]);
void     zvp_lut_hw_to_srgb_matrix3x3(const double hw_m[3][3], double out_srgb_m[3][3]);
void     zvp_lut_conjugate_srgb_left_mul_q10(const double srgb_m[3][3], int16_t io_mat[9]);
void     zvp_lut_apply_adjust_ext_to_packet(const zvp_lut_slot_packet_t *src_pkt,
                                            zvp_lut_adjust_t adj,
                                            const zvp_lut_ext_adjust_t *ext,
                                            zvp_lut_slot_packet_t *out_pkt);
void     zvp_lut_apply_adjust_to_packet(const zvp_lut_slot_packet_t *src_pkt,
                                        zvp_lut_adjust_t adj,
                                        zvp_lut_slot_packet_t *out_pkt);
bool     zvp_lut_look_is_monochrome(const char *look_id, const int16_t photo_mat[9]);
uint32_t zvp_lut_eval_dyn_coef8(const zvp_lut_slot_packet_t *pkt,
                                bool is_capture,
                                const int16_t corr[8],
                                const uint16_t weights[5],
                                int16_t out_coef[8]);

/* 上层生命周期与控制接口 */
void zvp_lut_init(zvp_lut_ctx_t *ctx, const zvp_lut_platform_ops_t *ops);
int  zvp_lut_load_bundle_and_cfg(zvp_lut_ctx_t *ctx);
int  zvp_lut_boot_activate(zvp_lut_ctx_t *ctx);
int  zvp_lut_ensure_kernel_ready(zvp_lut_ctx_t *ctx);
/* 快速抽检 VTable / Code / SHM 是否与当前激活预期一致（正常稳态仅少量物理读，零写入） */
int  zvp_lut_probe_kernel_intact(zvp_lut_ctx_t *ctx, bool *out_intact);
/* 轻量重武装 LiveView 3D LUT 刷新计数与 uc_SRAM 掩码（不重建 SHM、不变更 generation、不闪屏） */
int  zvp_lut_rearm_live_lut3d(zvp_lut_ctx_t *ctx);
/* 仅触发一次原生取景预览参数刷新（显式用户操作/延迟刷新使用） */
int  zvp_lut_refresh_preview_only(zvp_lut_ctx_t *ctx);
int  zvp_lut_select_slot(zvp_lut_ctx_t *ctx, uint32_t sel, bool persist_cfg, bool refresh_ui_preview);
int  zvp_lut_step_slot(zvp_lut_ctx_t *ctx, int delta, bool persist_cfg);
int  zvp_lut_toggle_enable(zvp_lut_ctx_t *ctx, uint32_t *io_last_nonzero_sel, bool persist_cfg);
int  zvp_lut_force_refresh(zvp_lut_ctx_t *ctx);
/* 唤醒恢复专用：refresh_preview=false 时只恢复 SHM/硬件效果，不调用 viewUnified2 原生预览 (#193) */
int  zvp_lut_force_refresh_ex(zvp_lut_ctx_t *ctx, bool refresh_preview);
/* 休眠/关机前静默：SHM 切 BYPASS、归还 EC 目录并清 YAP/DCV 效果，绝不调用原生预览 (#192) */
void zvp_lut_power_quiesce(zvp_lut_ctx_t *ctx);
int  zvp_lut_reset_current_adjust(zvp_lut_ctx_t *ctx, bool persist_cfg);
bool zvp_lut_slot_is_modified(const zvp_lut_ctx_t *ctx, uint32_t sel);
bool zvp_lut_is_favorite(const zvp_lut_ctx_t *ctx, uint32_t slot);
uint32_t zvp_lut_favorite_count(const zvp_lut_ctx_t *ctx);
int  zvp_lut_toggle_favorite(zvp_lut_ctx_t *ctx, uint32_t slot, bool *out_fav);
int  zvp_lut_begin_fine_tune(zvp_lut_ctx_t *ctx, uint32_t sel);
int  zvp_lut_get_param_bounds(const zvp_lut_ctx_t *ctx,
                              zvp_lut_param_t param,
                              int *out_cur,
                              int *out_min,
                              int *out_max,
                              int *out_zero,
                              bool *out_bipolar);
int  zvp_lut_set_param_value(zvp_lut_ctx_t *ctx, zvp_lut_param_t param, int target_val);
int  zvp_lut_adjust_param_step(zvp_lut_ctx_t *ctx, zvp_lut_param_t param, int delta);
int  zvp_lut_reset_fine_tune_draft(zvp_lut_ctx_t *ctx);
int  zvp_lut_commit_fine_tune(zvp_lut_ctx_t *ctx);
int  zvp_lut_cancel_fine_tune(zvp_lut_ctx_t *ctx);
int  zvp_lut_flush_pending_cfg(zvp_lut_ctx_t *ctx);
int  zvp_lut_shutdown_reset(zvp_lut_ctx_t *ctx);
int  zvp_lut_full_reset(zvp_lut_ctx_t *ctx);

/* SD 卡 ZPLOOK01 (.zplook) 扫盘校验与在线热导入/恢复默认 */
int  zvp_lut_validate_bundle(const uint8_t *bytes, size_t size, uint32_t *out_count, uint32_t *out_digest);
int  zvp_lut_scan_sd_bundles(zvp_lut_ctx_t *ctx,
                             zvp_lut_sd_item_t *out_items,
                             uint32_t max_items,
                             uint32_t *out_count);
int  zvp_lut_hot_import_bytes(zvp_lut_ctx_t *ctx,
                              const uint8_t *bytes,
                              size_t size,
                              int32_t preferred_sel,
                              bool is_embedded);
int  zvp_lut_hot_import_item(zvp_lut_ctx_t *ctx, const zvp_lut_sd_item_t *item);

/* 获取指定槽位解码后的原始数据包；sel==0（原厂）或不可用时返回 false */
bool zvp_lut_get_base_slot_packet(const zvp_lut_ctx_t *ctx,
                                  uint32_t sel,
                                  zvp_lut_slot_packet_t *out_pkt);

/* 调色盘单槽实时热覆盖接口：override_pkt 非空则实时生效；为 NULL 则恢复完整原包与 active_sel */
int  zvp_lut_apply_palette_override(zvp_lut_ctx_t *ctx,
                                    const zvp_lut_slot_packet_t *override_pkt,
                                    bool refresh_ui_preview);

/* 纯内存临时切槽（胶片包围等连拍场景专用）：
 *   - 仅按目标槽位（含其已保存的 9 轴微调 / YAP 颗粒 / DCV 黑柔 / 锐度）更新内存侧
 *     硬件参数与 Ping-Pong banks[] / active_bank；
 *   - 严禁修改 ctx->active_sel，严禁置位 cfg_dirty 或写 /setting/zvp/zvp_color.cfg；
 *   - zvp_lut_restore_active_slot() 直接按 ctx->active_sel 刷回原状态。 */
int  zvp_lut_apply_temp_slot(zvp_lut_ctx_t *ctx, int sel);
int  zvp_lut_restore_active_slot(zvp_lut_ctx_t *ctx);

/* 只读获取 LIRO 内核 SHM 的 live_hits 帧计数（供临时切槽后等待滤镜生效） */
uint32_t zvp_lut_get_live_hits(const zvp_lut_ctx_t *ctx);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_LUT_H */
