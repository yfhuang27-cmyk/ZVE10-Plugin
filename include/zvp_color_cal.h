#ifndef ZVP_COLOR_CAL_H
#define ZVP_COLOR_CAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZVP_CAL_MAX_WAKE_REAPPLY 1u /* 保留旧宏兼容；唤醒恢复已改由 VPH 稳态门禁 + 冷却节流保护 (#203/#204) */

/* ============================================================================
 * Sony ZV-E10 VPH 面板硬件校色引擎协议定义 (基于真机 DRAM 与 av-cam.bin 实证)
 * - 纯 RAM 活跃工作槽位注入，绝不写入 Backup Flash
 * - 通过 0xf3445300 (3x3 11-bit CCM) + 0xf3445400 (3x33 11-bit RGB 1D LUT)
 *   仅作用于机背 LCD (PanelOut)，不影响拍照 JPG/RAW、录像文件与 HDMI 输出
 * ========================================================================== */

#define ZVP_CAL_VPH_PA_SRC_SEL       0x0441fd50u /* uint32_t: 当前选择的 .data 源模板索引 (0..15) */
#define ZVP_CAL_VPH_PA_ACTIVE_SLOT   0x0441fd54u /* uint32_t: 当前激活槽位 (0..4) */
#define ZVP_CAL_VPH_PA_CALIB_EN      0x04522f80u /* uint8_t: 校准总开关 */
#define ZVP_CAL_VPH_PA_SUB_EN        0x0452287cu /* uint8_t: LUT/Matrix 子开关 */
#define ZVP_CAL_VPH_PA_MTXA_OVR      0x04522bc2u /* uint8_t: MatrixA 覆盖开关 */
#define ZVP_CAL_VPH_PA_DIRTY_FLAG    0x0441bb68u /* uint8_t: [0x6441af40+0xc28] 置1触发下发 */
#define ZVP_CAL_VPH_PA_DIRTY_SLOT    0x0441bb6cu /* uint32_t: [0x6441af40+0xc2c] 下发槽位 */

#define ZVP_CAL_VPH_PA_SLOT0_LUT     0x044c0eecu /* 256B LUT 槽位 (Ch0=+0x00, Ch1=+0x50, Ch2=+0xa0) */
#define ZVP_CAL_VPH_PA_SLOT0_MTX     0x044be732u /* 112B Matrix 槽位 (MatrixA=+0x2a..+0x3a) */
#define ZVP_CAL_VPH_PA_SLOT0_MTXA    (ZVP_CAL_VPH_PA_SLOT0_MTX + 0x2au) /* 0x044be75c: 9*uint16_t */
#define ZVP_CAL_VPH_SRC_COUNT        16u         /* 当前激活面板在 .data 段的 16 对源模板 */

#define ZVP_CAL_LUT_POINTS           33u
#define ZVP_CAL_LUT_CH_STRIDE        0x50u       /* 80 字节 (实际前 66 字节为 33 x uint16_t) */
#define ZVP_CAL_LUT_CH_BYTES         (ZVP_CAL_LUT_POINTS * 2u) /* 66 字节 */
#define ZVP_CAL_LUT_BUF_BYTES        256u
#define ZVP_CAL_MTX_ELEMS            9u
#define ZVP_CAL_MTXA_BYTES           18u
#define ZVP_CAL_MTX_UNIT_Q9          512         /* 0x200 = 1.0 (Q2.9) */
#define ZVP_CAL_LUT_MAX_VAL          2047u       /* 11-bit 上限 0x7ff */

/* 由真机实测验证：Slot0 MatrixA 与 1D LUT 硬件通道序为标准 [R, G, B]
 * （旧版曾误按 MatrixB 的 Y/Cb/Cr 列序设为 [G, B, R]，实测确认 R/G/B 错位一位） */
#define ZVP_CAL_HW_CH_R              0u
#define ZVP_CAL_HW_CH_G              1u
#define ZVP_CAL_HW_CH_B              2u

#define ZVP_CAL_PARAM_MIN            (-30)
#define ZVP_CAL_PARAM_MAX            30

#define ZVP_CAL_CFG_DIR              "/setting/zvc"
#define ZVP_CAL_CFG_PATH             "/setting/zvc/cal.cfg"
#define ZVP_CAL_CFG_MAGIC            0x4C41435Au /* "ZCAL" */
#define ZVP_CAL_CFG_VERSION_V1       1u
#define ZVP_CAL_CFG_VERSION          2u

typedef enum {
    ZVP_CAL_BRIGHT_MODE_MANUAL = 0, /* 手动档位 (-2..+2) */
    ZVP_CAL_BRIGHT_MODE_SUNNY  = 1  /* 晴朗天气 (户外高亮) */
} zvp_cal_bright_mode_t;

#define ZVP_CAL_CFG_BRF_VALID       0x80u /* bright_flags: 已显式保存模式与手动档位 */
#define ZVP_CAL_CFG_BRF_SUNNY       0x40u /* bright_flags: 1=晴朗模式, 0=手动模式 */
#define ZVP_CAL_CFG_BRF_FALSE_COLOR 0x20u /* bright_flags: 仅监看伪色模式开关 */
#define ZVP_CAL_CFG_BRF_MANUAL_MASK 0x07u /* bright_flags: 独立保留手动档位 0..4 (-2..+2) */

typedef enum {
    ZVP_CAL_BRIGHT_M2 = 0,    /* 手动 -2 */
    ZVP_CAL_BRIGHT_M1 = 1,    /* 手动 -1 */
    ZVP_CAL_BRIGHT_0 = 2,     /* 手动  0 (标准) */
    ZVP_CAL_BRIGHT_P1 = 3,    /* 手动 +1 */
    ZVP_CAL_BRIGHT_P2 = 4,    /* 手动 +2 */
    ZVP_CAL_BRIGHT_SUNNY = 5, /* 晴朗天气 (户外高亮) */
    ZVP_CAL_BRIGHT_COUNT = 6
} zvp_cal_bright_level_t;

typedef enum {
    ZVP_CAL_PARAM_TEMP = 0,     /* 色温: 负冷蓝 / 正暖黄 */
    ZVP_CAL_PARAM_TINT = 1,     /* 色调: 负偏绿 / 正品红 */
    ZVP_CAL_PARAM_SAT = 2,      /* 饱和度 */
    ZVP_CAL_PARAM_CONTRAST = 3, /* 对比度 */
    ZVP_CAL_PARAM_GAMMA = 4,    /* 伽马 (中间调明暗) */
    ZVP_CAL_PARAM_GAIN_R = 5,   /* R 增益 */
    ZVP_CAL_PARAM_GAIN_G = 6,   /* G 增益 */
    ZVP_CAL_PARAM_GAIN_B = 7,   /* B 增益 */
    ZVP_CAL_PARAM_COUNT = 8
} zvp_cal_param_t;

typedef enum {
    ZVP_CAL_PRESET_CUSTOM = 0,
    ZVP_CAL_PRESET_D65_STD = 1,
    ZVP_CAL_PRESET_LAOCHEN = 2,
    ZVP_CAL_PRESET_APPLE_P3 = ZVP_CAL_PRESET_LAOCHEN, /* 历史兼容别名 */
    ZVP_CAL_PRESET_COOL_CLEAR = 3,
    ZVP_CAL_PRESET_HIGH_CONTRAST = 4,
    ZVP_CAL_PRESET_LOW_SAT = 5,
    ZVP_CAL_PRESET_COUNT = 6
} zvp_cal_preset_t;

#define ZVP_CAL_PRESET_BRIGHT_KEEP   0xFFu

typedef enum {
    ZVP_CAL_MON_OFF = 0,        /* 关闭仅监看还原 (Movie / Still / ITU709 已为显示参考，无需还原) */
    ZVP_CAL_MON_SLOG3_CINE = 1, /* PP8: S-Log3 / S-Gamut3.Cine -> Rec.709 */
    ZVP_CAL_MON_SLOG3 = 2,      /* PP9: S-Log3 / S-Gamut3 -> Rec.709 */
    ZVP_CAL_MON_SLOG2 = 3,      /* PP7: S-Log2 / S-Gamut -> Rec.709 */
    ZVP_CAL_MON_HLG = 4,        /* PP10: HLG (BT.2020) -> Rec.709 */
    /* --- 其余 PP 自带伽马的对应还原（对比度归一化近似，非官方 LUT 逐像素复刻） --- */
    ZVP_CAL_MON_CINE1 = 5,      /* Cine1 -> 709 */
    ZVP_CAL_MON_CINE2 = 6,      /* Cine2 -> 709 */
    ZVP_CAL_MON_CINE3 = 7,      /* Cine3 -> 709 */
    ZVP_CAL_MON_CINE4 = 8,      /* Cine4 -> 709 */
    ZVP_CAL_MON_ITU709_800 = 9, /* PP4: ITU709(800%) -> 709 */
    ZVP_CAL_MON_COUNT = 10
} zvp_cal_monitor_lut_t;

/* 仅监看伪色模式（叠加于当前监看还原曲线，仅改机背 LCD，不写入录制） */
#define ZVP_CAL_FC_SD_PATH           "A:/ZVP/CONFIG/FC.TXT"
#define ZVP_CAL_FC_ALT_PATH          "/setting/zvp/false_color.txt"

/* 阈值单位：Rec.709 显示 IRE（0..100，经当前监看还原曲线并按曲线白点归一化后的显示亮度）
 * 默认阈值：below_black=2 black=10 skin_low=35 skin_high=55 near_clip=75 clip=90 */
typedef struct zvp_cal_falsecolor_cfg {
    double below_black; /* < below_black: 紫（黑下） */
    double black;       /* [below_black, black): 蓝（黑位） */
    double skin_low;    /* [skin_low, skin_high): 绿（肤色目标） */
    double skin_high;
    double near_clip;   /* [near_clip, clip): 黄（近裁切） */
    double clip;        /* >= clip: 红（裁切） */
    /* Optional skin target: if skin > 0, the green band is skin +/- skin_tol_stops, converted through the
     * active monitor curve in scene-linear stops (skin_low/skin_high are then ignored).
     * 可选肤色目标：skin > 0 时绿带 = skin ± skin_tol_stops（按当前监看曲线换算为场景线性档位） */
    double skin;
    double skin_tol_stops;
    /* Optional glare warning (needs skin): if > 0, [skin + skin_hot stops, near_clip) is orange.
     * 可选高光警告（需 skin）：> 0 时 [skin + skin_hot 档, near_clip) 显示橙色 */
    double skin_hot;
} zvp_cal_falsecolor_cfg_t;

typedef struct zvp_cal_params {
    int8_t vals[ZVP_CAL_PARAM_COUNT];
} zvp_cal_params_t;

typedef struct zvp_cal_preset_info {
    const char      *name;
    const char      *short_name;
    uint8_t          bright_level; /* ZVP_CAL_BRIGHT_*，或 ZVP_CAL_PRESET_BRIGHT_KEEP 表示保持当前亮度档位 */
    zvp_cal_params_t params;
} zvp_cal_preset_info_t;

typedef struct zvp_cal_hw_payload {
    uint16_t mtx_a[ZVP_CAL_MTX_ELEMS];      /* 硬件通道序 3x3 11-bit 有符号 Q2.9 (0x7ff mask) */
    uint16_t lut_ch[3][ZVP_CAL_LUT_POINTS]; /* 硬件通道序 3x33 点 11-bit (0..2047) */
} zvp_cal_hw_payload_t;

typedef struct zvp_cal_profile {
    uint8_t          preset_idx;
    uint8_t          reserved[3];
    zvp_cal_params_t params;
} zvp_cal_profile_t;

typedef struct zvp_cal_cfg_disk_v1 {
    uint32_t         magic;
    uint32_t         version;
    uint8_t          enabled;
    uint8_t          preset_idx;
    uint8_t          reserved[2];
    zvp_cal_params_t params;
    uint32_t         crc32;
} zvp_cal_cfg_disk_v1_t;

typedef struct zvp_cal_cfg_disk {
    uint32_t          magic;
    uint32_t          version;
    uint8_t           enabled;
    uint8_t           active_bright;
    uint8_t           monitor_lut;  /* zvp_cal_monitor_lut_t (ZVP_CAL_MON_*)，旧 v2 文件该字节为 0 */
    uint8_t           bright_flags; /* ZVP_CAL_CFG_BRF_*，解耦模式与手动档位，旧 v2 文件该字节为 0 */
    zvp_cal_profile_t profiles[ZVP_CAL_BRIGHT_COUNT];
    uint32_t          crc32;
} zvp_cal_cfg_disk_t;

typedef struct zvp_color_cal_platform_ops {
    int (*phys_read)(uint32_t pa, void *out_buf, size_t len);
    int (*phys_write)(uint32_t pa, const void *buf, size_t len);
    int (*read_file)(const char *path, void *buf, size_t cap, size_t *out_len);
    int (*atomic_write_file)(const char *dir, const char *path, const void *buf, size_t len);
    int (*remove_file)(const char *path);
    int (*get_bright_level)(uint8_t *out_level);
    int (*set_bright_level)(uint8_t level);
    int (*sync_hw_backup)(void);
    int (*read_sd_file)(const char *path, void *buf, size_t cap, size_t *out_len);
} zvp_color_cal_platform_ops_t;

typedef struct zvp_color_cal_ctx {
    bool     initialized;
    bool     factory_captured;
    bool     enabled;
    bool     compare_original; /* 仅内存态“一键对比原色”开关，不覆盖已调参数 */
    bool     cfg_dirty;
    bool     has_hw_bright;
    bool     hw_bright_sync_pending;
    uint8_t  bright_probe_tries;
    uint8_t  hw_bright_sync_target;
    uint8_t  hw_bright_sync_tries;
    uint64_t cfg_dirty_ms;
    uint64_t last_retry_ms;
    uint64_t hw_bright_sync_next_ms;

    uint8_t           bright_mode;   /* zvp_cal_bright_mode_t: 手动(0) 或 晴朗(1) */
    uint8_t           manual_bright; /* 0..4 (M2..P2)，与晴朗模式解耦，互不覆盖 */
    uint8_t           active_bright; /* zvp_cal_bright_level_t (0..5) */
    uint8_t           preset_idx;    /* 当前亮度档位激活预设 (与 profiles[active_bright] 同步) */
    uint8_t           monitor_lut;   /* zvp_cal_monitor_lut_t (ZVP_CAL_MON_*) 仅屏显还原 LUT，零污染原片 */
    bool              false_color;   /* 仅监看伪色模式（叠加于 monitor_lut 还原曲线） */
    zvp_cal_falsecolor_cfg_t fc_cfg; /* 伪色阈值（Rec.709 IRE，SD 卡配置加载） */
    bool              fc_cfg_bad;    /* FC.TXT present but invalid: shown in the status line / 配置无效 */
    zvp_cal_params_t  params;        /* 当前亮度档位 8 轴参数 (与 profiles[active_bright] 同步) */
    zvp_cal_profile_t profiles[ZVP_CAL_BRIGHT_COUNT];

    /* 启动后首次只读采集到的真机出厂 Slot 0 基准 */
    zvp_cal_hw_payload_t factory_slot0;
    /* 最近一次成功下发到 Slot 0 的目标包，用于防覆盖指纹比对 */
    zvp_cal_hw_payload_t applied_slot0;
    bool                 has_applied;
    bool                 settle_pending;
    uint64_t             settle_due_ms;

    /* av-cam.bin .data 段 16 对活跃源模板备份与固化状态 */
    bool                 src_probed;
    bool                 src_patched;
    bool                 src_sync_pending;
    uint8_t              src_active_count;
    uint8_t              src_active[ZVP_CAL_VPH_SRC_COUNT];
    zvp_cal_hw_payload_t src_factory[ZVP_CAL_VPH_SRC_COUNT];
    zvp_cal_hw_payload_t src_applied[ZVP_CAL_VPH_SRC_COUNT];

    uint32_t reapply_count;
    uint32_t wake_reapply_count; /* 本次开机会话内唤醒重刷次数（#180 上限 1 次） */
    uint32_t last_verify_src_sel;
    uint32_t last_verify_active_slot;
    uint8_t  last_verify_dirty_flag;
    bool     last_verify_src_restored;
    uint8_t  boot_reapply_stage;    /* 0=未安排/已完成, 1..3=冷启动多阶段补刷待执行阶段 */
    uint64_t boot_reapply_due_ms;   /* 下次冷启动补刷触发时间 */
    int      last_apply_rc;
    char     last_msg[96];
    zvp_color_cal_platform_ops_t ops;
} zvp_color_cal_ctx_t;

/* 纯数学与参数工具接口 */
uint32_t zvp_cal_crc32(const void *data, size_t len);
int8_t   zvp_cal_clamp_param(int val);
const zvp_cal_preset_info_t *zvp_cal_get_presets(size_t *out_count);
const zvp_cal_preset_info_t *zvp_cal_get_preset(uint8_t idx);
const char *zvp_cal_bright_label(uint8_t level, bool short_fmt);
const char *zvp_cal_monitor_label(uint8_t mode, bool short_fmt);
void     zvp_cal_params_zero(zvp_cal_params_t *out_p);
void     zvp_cal_build_payload_ex(const zvp_cal_hw_payload_t *factory_base,
                                  const zvp_cal_params_t *params,
                                  bool apply_cal_params,
                                  uint8_t monitor_lut,
                                  zvp_cal_hw_payload_t *out_payload);
void     zvp_cal_build_payload(const zvp_cal_hw_payload_t *factory_base,
                               const zvp_cal_params_t *params,
                               zvp_cal_hw_payload_t *out_payload);

/* 伪色模式：默认阈值 / 文本配置解析 / 仅监看面板 payload 构建 */
void     zvp_cal_falsecolor_defaults(zvp_cal_falsecolor_cfg_t *out_cfg);
int      zvp_cal_falsecolor_parse(const char *text, zvp_cal_falsecolor_cfg_t *inout_cfg);
void     zvp_cal_build_payload_falsecolor(const zvp_cal_hw_payload_t *factory_base,
                                          const zvp_cal_params_t *params,
                                          bool apply_cal_params,
                                          uint8_t monitor_lut,
                                          const zvp_cal_falsecolor_cfg_t *fc,
                                          zvp_cal_hw_payload_t *out_payload);

/* 生命周期与真机交互控制接口 */
void zvp_color_cal_init(zvp_color_cal_ctx_t *ctx, const zvp_color_cal_platform_ops_t *ops);
int  zvp_color_cal_capture_factory(zvp_color_cal_ctx_t *ctx);
int  zvp_color_cal_boot_activate(zvp_color_cal_ctx_t *ctx);
int  zvp_color_cal_apply(zvp_color_cal_ctx_t *ctx, bool persist_cfg, uint64_t now_ms);
int  zvp_color_cal_set_enabled(zvp_color_cal_ctx_t *ctx, bool enable, bool persist_cfg, uint64_t now_ms);
int  zvp_color_cal_set_monitor_lut(zvp_color_cal_ctx_t *ctx, uint8_t mode, bool persist_cfg, uint64_t now_ms);
int  zvp_color_cal_set_false_color(zvp_color_cal_ctx_t *ctx, bool enable, bool persist_cfg, uint64_t now_ms);
int  zvp_color_cal_reload_falsecolor(zvp_color_cal_ctx_t *ctx);
int  zvp_color_cal_cycle_monitor_lut(zvp_color_cal_ctx_t *ctx, int step, bool persist_cfg, uint64_t now_ms);
int  zvp_color_cal_toggle_compare(zvp_color_cal_ctx_t *ctx, uint64_t now_ms);
int  zvp_color_cal_select_preset(zvp_color_cal_ctx_t *ctx, uint8_t preset_idx, bool persist_cfg, uint64_t now_ms);
int  zvp_color_cal_select_bright(zvp_color_cal_ctx_t *ctx, uint8_t level, bool set_hw, bool persist_cfg, uint64_t now_ms);
int  zvp_color_cal_step_bright(zvp_color_cal_ctx_t *ctx, int delta, bool persist_cfg, uint64_t now_ms);
bool zvp_color_cal_sync_external_bright(zvp_color_cal_ctx_t *ctx, uint64_t now_ms);
int  zvp_color_cal_step_param(zvp_color_cal_ctx_t *ctx, zvp_cal_param_t param, int delta, uint64_t now_ms);
int  zvp_color_cal_step_param_ex(zvp_color_cal_ctx_t *ctx, zvp_cal_param_t param, int delta, bool sync_sources, uint64_t now_ms);
void zvp_color_cal_flush_sources(zvp_color_cal_ctx_t *ctx);
int  zvp_color_cal_reset_params(zvp_color_cal_ctx_t *ctx, bool persist_cfg, uint64_t now_ms);
int  zvp_color_cal_verify_once(zvp_color_cal_ctx_t *ctx);
int  zvp_color_cal_on_liveview_ready(zvp_color_cal_ctx_t *ctx, uint64_t now_ms);
bool zvp_color_cal_needs_fast_tick(const zvp_color_cal_ctx_t *ctx);
void zvp_color_cal_tick(zvp_color_cal_ctx_t *ctx, uint64_t now_ms);
int  zvp_color_cal_flush_cfg(zvp_color_cal_ctx_t *ctx);
int  zvp_color_cal_shutdown_reset(zvp_color_cal_ctx_t *ctx, bool delete_cfg);

/* 零 libm 外部符号依赖的高精度 pow(base, exp_v) */
double zvp_cal_pow(double base, double exp_v);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_COLOR_CAL_H */
