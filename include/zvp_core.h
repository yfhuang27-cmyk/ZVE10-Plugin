#ifndef ZVP_CORE_H
#define ZVP_CORE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "zvp_key_remap.h"

#ifndef ZVP_FEAT_LUT
#define ZVP_FEAT_LUT 1
#endif
#ifndef ZVP_FEAT_LUT_LEGACY_V1
#define ZVP_FEAT_LUT_LEGACY_V1 1 /* 内置 V1Fuji 11 款富士滤镜包 */
#endif
/* 旧独立包 V2 / 富士 SL3 已移除内置（VLog 11 并入 V3，V1 精简为 V1Fuji） */
#ifndef ZVP_FEAT_LUT_LEGACY_V2
#define ZVP_FEAT_LUT_LEGACY_V2 0
#endif
#ifndef ZVP_FEAT_LUT_FUJI_SLOG3
#define ZVP_FEAT_LUT_FUJI_SLOG3 0
#endif
#ifndef ZVP_FEAT_COLOR_CAL
#define ZVP_FEAT_COLOR_CAL 1
#endif
#ifndef ZVP_FEAT_NATIVE_TOUCH
#define ZVP_FEAT_NATIVE_TOUCH 1
#endif
#ifndef ZVP_FEAT_PALETTE
#define ZVP_FEAT_PALETTE 1
#endif
#ifndef ZVP_FEAT_ASPECT
#define ZVP_FEAT_ASPECT 1
#endif
#ifndef ZVP_FEAT_PB_FOCUS
#define ZVP_FEAT_PB_FOCUS 1
#endif
#ifndef ZVP_FEAT_HIRES
#define ZVP_FEAT_HIRES 1
#endif
#ifndef ZVP_FEAT_SAFETY_SHUTTER
#define ZVP_FEAT_SAFETY_SHUTTER 1
#endif
#ifndef ZVP_FEAT_FOCUS_BRACKET
#define ZVP_FEAT_FOCUS_BRACKET 1
#endif
#ifndef ZVP_FEAT_FILM_BRACKET
#define ZVP_FEAT_FILM_BRACKET 1
#endif
#ifndef ZVP_FEAT_DOUBLE_EXP
#define ZVP_FEAT_DOUBLE_EXP 1
#endif
#ifndef ZVP_FEAT_POSE_GUIDE
#define ZVP_FEAT_POSE_GUIDE 1
#endif
#ifndef ZVP_FEAT_SOUND
#define ZVP_FEAT_SOUND 1
#endif
#ifndef ZVP_FEAT_ZOOM_LEVER
#define ZVP_FEAT_ZOOM_LEVER 1
#endif
#ifndef ZVP_FEAT_WIFI5G
#define ZVP_FEAT_WIFI5G 1
#endif
#ifndef ZVP_FEAT_FILE_SHARE
#define ZVP_FEAT_FILE_SHARE 1
#endif
#ifndef ZVP_FEAT_VIDEO_META
#define ZVP_FEAT_VIDEO_META 1
#endif
#ifndef ZVP_FEAT_FILTER_LOG
#define ZVP_FEAT_FILTER_LOG 1
#endif
#ifndef ZVP_FEAT_REC_LOCK
#define ZVP_FEAT_REC_LOCK 1
#endif
#ifndef ZVP_FEAT_BEAUTY_PROBE
#define ZVP_FEAT_BEAUTY_PROBE 1
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 1. 卡控开机门禁与熔断模块 (zvp_gate.c)
 * ========================================================================== */

typedef enum {
    ZVP_GATE_ALLOW = 0,
    ZVP_GATE_DISABLED_NO_CARD = 1,
    ZVP_GATE_DISABLED_KILL_FILE = 2,
    ZVP_GATE_DISABLED_UNINSTALL = 3
} zvp_gate_status_t;

typedef struct zvp_gate_ops {
    uint32_t (*get_mount_drives)(void);
    int      (*file_exists)(const char *path);
    void     (*sleep_ms)(uint32_t ms);
} zvp_gate_ops_t;

zvp_gate_status_t zvp_gate_evaluate_boot(const zvp_gate_ops_t *ops,
                                         uint32_t timeout_ms,
                                         uint32_t poll_interval_ms);
const char *zvp_gate_status_str(zvp_gate_status_t st);

/* ============================================================================
 * 2. 5GHz Wi-Fi 解锁管理（固定中国地区 XR76/143） (zvp_wifi5g.c)
 * ========================================================================== */

typedef enum {
    ZVP_PATCH_IDLE = 0,
    ZVP_PATCH_WAIT_NETSVC = 1, /* 开关已开，等待 libNetService.so 懒加载后补丁 */
    ZVP_PATCH_ACTIVE = 2,
    ZVP_PATCH_ERROR = 3
} zvp_wifi5g_state_t;

typedef struct zvp_wifi5g_platform_ops {
    uintptr_t (*find_module_base)(const char *soname);
    int       (*read_mem)(uintptr_t addr, void *out_buf, size_t len);
    int       (*write_mem)(uintptr_t addr, const void *buf, size_t len);
    int       (*backup_read)(uint32_t bkid, void *buf);
    int       (*backup_write)(uint32_t subsys, uint32_t bkid, const void *buf);
} zvp_wifi5g_platform_ops_t;

typedef struct zvp_wifi5g_ctx {
    zvp_wifi5g_state_t state;
    bool enabled;
    bool armed_only; /* 仅开启 5G 能力偏好，等待 Wi-Fi 启用/调用时再实际激活 */
    bool net_patched;
    bool caution_patched;
    bool backup_initialized;
    bool backup_applied;
    uint8_t orig_netsvc[4];
    uint8_t orig_caution;
    uint8_t orig_enable_bk;
    uint8_t orig_nvram_go;
    uint8_t orig_nvram_sta;
    uint8_t orig_band_menu;
    uint8_t orig_ap_ch_band[2];
    uint64_t last_poll_ms;
    char last_msg[96];
    zvp_wifi5g_platform_ops_t ops;
} zvp_wifi5g_ctx_t;

void zvp_wifi5g_init(zvp_wifi5g_ctx_t *ctx, const zvp_wifi5g_platform_ops_t *ops);
int  zvp_wifi5g_set_enabled(zvp_wifi5g_ctx_t *ctx, bool enable);
void zvp_wifi5g_set_armed(zvp_wifi5g_ctx_t *ctx, bool enable);
int  zvp_wifi5g_activate_if_armed(zvp_wifi5g_ctx_t *ctx);
void zvp_wifi5g_poll(zvp_wifi5g_ctx_t *ctx);

/* ============================================================================
 * 3. 安全复位模块 (zvp_recovery.c)
 * ========================================================================== */

#define ZVP_RECOVERY_ARM_TIMEOUT_MS 3000u

typedef enum {
    ZVP_REC_IDLE = 0,
    ZVP_REC_ARMED = 1,
    ZVP_REC_DONE = 2,
    ZVP_REC_FAILED = 3
} zvp_recovery_phase_t;

typedef int (*zvp_recovery_extra_fn)(void *user_data);

typedef struct zvp_recovery_ctx {
    zvp_recovery_phase_t phase;
    uint64_t armed_at_ms;
    char status_text[96];
    zvp_recovery_extra_fn full_reset_cb;
    void *full_reset_user;
    /* 仅在内存补丁、Backup 与全量模块回滚全部成功后执行（如删除 prefs），
     * 失败时保留 prefs 供下次开机门禁回滚继续使用其中的原厂备份字段 */
    zvp_recovery_extra_fn post_success_cb;
    void *post_success_user;
} zvp_recovery_ctx_t;

void zvp_recovery_init(zvp_recovery_ctx_t *rec);
void zvp_recovery_set_full_reset_cb(zvp_recovery_ctx_t *rec,
                                    zvp_recovery_extra_fn cb,
                                    void *user_data);
void zvp_recovery_set_post_success_cb(zvp_recovery_ctx_t *rec,
                                      zvp_recovery_extra_fn cb,
                                      void *user_data);
void zvp_recovery_tick(zvp_recovery_ctx_t *rec, uint64_t now_ms);
/* 首次调用进入 ARMED，3 秒内二次调用执行全量原子回滚 */
zvp_recovery_phase_t zvp_recovery_trigger(zvp_recovery_ctx_t *rec,
                                          zvp_wifi5g_ctx_t *wifi,
                                          uint64_t now_ms);

/* 按备份的原厂参数还原 Sony Backup (GO/STA NVRAM、频段菜单、AP 频段) */
int zvp_recovery_restore_backup_vals(const zvp_wifi5g_platform_ops_t *ops,
                                     bool backup_initialized,
                                     uint8_t orig_nvram_go,
                                     uint8_t orig_nvram_sta,
                                     uint8_t orig_band_menu,
                                     const uint8_t orig_ap_ch_band[2]);

/* （变焦槽 Backup 恢复与同步接口声明见 zvp_zoom_func_t 定义之后） */

/* 开机 Boot-Loop 防重启看门狗：连续崩溃 >= max_fails 次后自动还原 mode3 并清 preload */
typedef struct zvp_boot_guard_ops {
    int (*read_file)(const char *path, void *buf, size_t cap, size_t *out_len);
    int (*write_file)(const char *path, const void *buf, size_t len);
    int (*unlink_file)(const char *path);
} zvp_boot_guard_ops_t;

typedef struct zvp_boot_guard_state {
    uint32_t magic;
    uint32_t version;
    uint32_t fail_count;
    uint32_t trip_count;
} zvp_boot_guard_state_t;

bool zvp_boot_guard_disable_preload(const zvp_boot_guard_ops_t *ops,
                                    const char *dmode_path,
                                    const char *preload_path);
bool zvp_boot_guard_enter(const zvp_boot_guard_ops_t *ops,
                          const char *guard_path,
                          const char *dmode_path,
                          const char *preload_path,
                          uint32_t max_fails,
                          zvp_boot_guard_state_t *out_state);
void zvp_boot_guard_mark_healthy(const zvp_boot_guard_ops_t *ops,
                                 const char *guard_path);

/* ============================================================================
 * 4. C1 按键策略、触控隔离与 180° 翻转屏自适应 (zvp_input_hook.c)
 * ========================================================================== */

#define ZVP_C1_LONG_PRESS_MS 500u
#define ZVP_DIAL_CENTER_HOLD_MS 500u
typedef enum {
    ZVP_CENTER_PASS, ZVP_CENTER_CONSUME, ZVP_CENTER_REPLAY, ZVP_CENTER_OPEN
} zvp_center_action_t;

typedef enum {
    ZVP_C1_MODE_LONG_PRESS = 0,     /* 默认：长按 >=500ms 开关菜单；短按透传给相机原功能 */
    ZVP_C1_MODE_SHORT_EXCLUSIVE = 1 /* 短按独占：立刻切换菜单并拦截相机原功能 */
} zvp_c1_mode_t;

typedef enum {
    ZVP_FN_LONG_OFF     = 0, /* 关闭长按（原厂 Fn 零延迟透传） */
    ZVP_FN_LONG_LUT     = 1, /* 长按打开/关闭滤镜抽屉 */
    ZVP_FN_LONG_PALETTE    = 2, /* 长按打开/关闭调色盘（默认，兼容旧配置） */
    ZVP_FN_LONG_FILE_SHARE = 3, /* 长按自动启动无线文件共享并跳转至共享页 */
    ZVP_FN_LONG_POSE_GUIDE = 4, /* 长按开关/切换姿势引导 */
    ZVP_FN_LONG_SAFETY     = 5, /* 长按循环最低安全快门 */
    ZVP_FN_LONG_AWB_LOCK   = 6, /* 长按锁定/解锁手动 AWB */
    ZVP_FN_LONG_COUNT      = 7
} zvp_fn_long_mode_t;

typedef enum {
    ZVP_SQ_ACTION_OFF        = 0, /* 原厂三档 (拍照↔录像↔S&Q) */
    ZVP_SQ_ACTION_SKIP       = 1, /* 跳过 S&Q (拍照↔录像) */
    ZVP_SQ_ACTION_FILE_SHARE = 2, /* 长按模式键 0.5s -> 无线文件共享（短按拍照↔录像跳过 S&Q） */
    ZVP_SQ_ACTION_LUT_DRAWER = 3, /* 长按模式键 0.5s -> 滤镜抽屉 */
    ZVP_SQ_ACTION_PALETTE    = 4, /* 长按模式键 0.5s -> 调色盘 */
    ZVP_SQ_ACTION_POSE_GUIDE = 5, /* 长按模式键 0.5s -> 姿势引导 */
    ZVP_SQ_ACTION_SAFETY     = 6, /* 长按模式键 0.5s -> 安全快门 */
    ZVP_SQ_ACTION_AWB_LOCK   = 7, /* 长按模式键 0.5s -> AWB 锁定 */
    ZVP_SQ_ACTION_COUNT      = 8
} zvp_sq_action_t;

typedef enum {
    ZVP_ACT_NONE = 0,
    ZVP_ACT_TOGGLE_MENU = 1 << 0,
    ZVP_ACT_NAV_UP      = 1 << 1,
    ZVP_ACT_NAV_DOWN    = 1 << 2,
    ZVP_ACT_NAV_LEFT    = 1 << 3,
    ZVP_ACT_NAV_RIGHT   = 1 << 4,
    ZVP_ACT_NAV_ENTER   = 1 << 5,
    ZVP_ACT_CLOSE_MENU  = 1 << 6,
    ZVP_ACT_TOUCH_DOWN  = 1 << 7,
    ZVP_ACT_TOUCH_MOVE  = 1 << 8,
    ZVP_ACT_TOUCH_UP    = 1 << 9,
    ZVP_ACT_CONSUME_SYS = 1 << 10, /* 置位表示吞掉该系统事件，不转发给 RTLD_NEXT */
    ZVP_ACT_DIAL_NEXT   = 1 << 11, /* 滚轮顺时针（向下/向右切换） */
    ZVP_ACT_DIAL_PREV   = 1 << 12, /* 滚轮逆时针（向上/向左切换） */
    ZVP_ACT_DEFER_C1       = 1 << 13, /* 长按模式未达阈值前暂扣 C1 按下事件 */
    ZVP_ACT_REPLAY_C1      = 1 << 14, /* 长按模式短按松手时立即回放暂扣的按下事件 */
    ZVP_ACT_TOGGLE_PALETTE = 1 << 15, /* 长按 FN >=500ms 开关调色盘悬浮窗 */
    ZVP_ACT_DEFER_FN       = 1 << 16, /* 长按阈值判别期间暂扣 FN 按下事件 */
    ZVP_ACT_REPLAY_FN      = 1 << 17, /* FN 短按松手时立即回放暂扣的按下事件 */
    ZVP_ACT_ZOOM_W_REMAP         = 1 << 18, /* 变焦拨杆 W 端映射转发原厂目标功能事件 */
    ZVP_ACT_ZOOM_T_REMAP         = 1 << 19, /* 变焦拨杆 T 端映射转发原厂目标功能事件 */
    ZVP_ACT_CYCLE_SAFETY_SHUTTER = 1 << 20, /* 快捷开关/循环切换自定义安全快门预设 */
    ZVP_ACT_DEFER_DEL            = 1 << 21, /* 长按阈值判别期间暂扣 DEL 按下事件 */
    ZVP_ACT_REPLAY_DEL           = 1 << 22, /* DEL 短按松手时立即回放暂扣的按下事件 */
    ZVP_ACT_TOGGLE_LUT_DRAWER    = 1 << 23, /* 开关独立左滑滤镜抽屉（非菜单快捷入口） */
    ZVP_ACT_OPEN_LUT_DRAWER      = 1 << 24, /* 打开独立滤镜抽屉（左缘右滑触发） */
    ZVP_ACT_CLOSE_LUT_DRAWER     = 1 << 25, /* 关闭独立滤镜抽屉（抽屉内左滑/返回键） */
    /* 虚拟模式拨盘：动作位从 26 起接续到本地既有动作位之后（勿与上游同值复用） */
    ZVP_ACT_MODE_DIAL_W       = 1 << 26, /* 虚拟模式拨盘：W 端按下/松开边沿（逆时针） */
    ZVP_ACT_MODE_DIAL_T       = 1 << 27, /* 虚拟模式拨盘：T 端按下/松开边沿（顺时针） */
    ZVP_ACT_MODE_DIAL_CONFIRM = 1 << 28, /* 拨盘可见时中心键：立即确认 */
    ZVP_ACT_MODE_DIAL_CANCEL  = 1 << 29, /* 拨盘可见时 MENU / 半按快门：取消 */
    ZVP_ACT_CYCLE_POSE_GUIDE  = 1 << 30  /* 变焦拨杆快捷开关/循环人像姿势线稿引导 */
} zvp_input_action_t;
/* 第 31 位独立宏定义，避免 C11 enum 有符号 int 溢出告警：右缘内滑开关姿势引导 */
#define ZVP_ACT_TOGGLE_POSE_GUIDE (1u << 31)

/* 变焦拨杆 (W / T) 可配置功能映射列表（已移除 ISO / 驱动模式 / 曝光补偿 / DISP）
 *
 * 8/9 曾为「虚拟C2 / 虚拟C3」：ZV-E10 活跃 getFuncEvent 表（0xc47258）里根本没有
 * 0x15010320 / 0x15010350 这两个键，写 Backup 也永远不会产生按键事件，已删除。
 * 枚举值保留占位，读旧配置时由 zvp_zoom_migrate_removed_func() 回退为原厂默认。 */
typedef enum zvp_zoom_func {
    ZVP_ZOOM_FUNC_STOCK          = 0,  /* 原厂默认(变焦) */
    ZVP_ZOOM_FUNC_EXP_FOCUS      = 1,  /* 放大对焦 */
    ZVP_ZOOM_FUNC_WB             = 2,  /* 白平衡 */
    ZVP_ZOOM_FUNC_AEL            = 3,  /* AE锁定 */
    ZVP_ZOOM_FUNC_AF_MF          = 4,  /* AF·MF切换 */
    ZVP_ZOOM_FUNC_PEAKING        = 5,  /* 峰值 */
    ZVP_ZOOM_FUNC_ZEBRA          = 6,  /* 斑马纹 */
    ZVP_ZOOM_FUNC_EXP_MODE       = 7,  /* 已替换：原曝光模式P·A·S·M，读旧配置时自动迁移至虚拟模式拨盘 */
    ZVP_ZOOM_FUNC_REMOVED_C2     = 8,  /* 已删除：虚拟C2（槽位不存在） */
    ZVP_ZOOM_FUNC_REMOVED_C3     = 9,  /* 已删除：虚拟C3（槽位不存在） */
    ZVP_ZOOM_FUNC_DISABLE        = 10, /* 变焦拨杆禁用 */
    ZVP_ZOOM_FUNC_SAFETY_SHUTTER = 11, /* 安全快门预设切换 */
    ZVP_ZOOM_FUNC_LUT_DRAWER     = 12, /* 独立滤镜抽屉开关 */
    /* —— 以下为原厂「自定义操作」高频功能，追加在末尾以保证 zvp_prefs.bin 旧枚举兼容 —— */
    ZVP_ZOOM_FUNC_ISO            = 13, /* ISO 感光度 */
    ZVP_ZOOM_FUNC_EXP_COMP       = 14, /* 曝光补偿 */
    ZVP_ZOOM_FUNC_METERING       = 15, /* 测光模式 */
    ZVP_ZOOM_FUNC_DRIVE_MODE     = 16, /* 驱动模式 */
    ZVP_ZOOM_FUNC_CREATIVE_STYLE = 17, /* 创意风格 */
    ZVP_ZOOM_FUNC_PICTURE_PROFILE = 18, /* 图像配置文件 */
    ZVP_ZOOM_FUNC_FOCUS_MODE     = 19, /* 对焦模式 */
    ZVP_ZOOM_FUNC_FOCUS_AREA     = 20, /* 对焦区域 */
    ZVP_ZOOM_FUNC_FACE_DETECT    = 21, /* 人脸检测/笑脸快门 */
    ZVP_ZOOM_FUNC_SOFT_SKIN      = 22, /* 柔肤效果 */
    ZVP_ZOOM_FUNC_PORTRAIT_FRAME = 23, /* 肖像构图 */
    ZVP_ZOOM_FUNC_LOCK_ON_AF     = 24, /* 对象跟踪 (Lock-on AF) */
    ZVP_ZOOM_FUNC_MODE_DIAL      = 25, /* 虚拟模式拨盘（可单独绑定 W / T 或两端同时占用，不占原厂键槽） */
    ZVP_ZOOM_FUNC_POSE_GUIDE     = 26, /* 姿势线稿引导开关/切下一张（纯插件动作，不占原厂键槽） */
    ZVP_ZOOM_FUNC_AWB_LOCK       = 27, /* 手动 AWB 锁定开关（纯插件动作，不占原厂键槽） */
    ZVP_ZOOM_FUNC_FALSE_COLOR    = 28, /* False Color on/off, monitor only (plugin action, no stock key slot) */
    ZVP_ZOOM_FUNC_FOCUS_FAR      = 29, /* 手动对焦·远（纯插件动作，驱动电子对焦往远） */
    ZVP_ZOOM_FUNC_FOCUS_NEAR     = 30, /* 手动对焦·近（纯插件动作，驱动电子对焦往近） */
    ZVP_ZOOM_FUNC_RACK_AB        = 31, /* A-B 自动拉焦切换（在 A/B 焦点间平滑驱动对焦） */
    ZVP_ZOOM_FUNC_FILE_SHARE     = 32, /* 无线文件共享快捷启停（纯插件动作，不占原厂键槽） */
    ZVP_ZOOM_FUNC_COUNT          = 33
} zvp_zoom_func_t;

/* 存活虚拟槽位数量：槽 0 = C4 (0x150103A0，机身无物理键)，
 * 槽 1 = VSLOT_B (0x150103B0，镜头 Focus Hold 键 0x0f000004，仅双原厂功能占用时按需启用)。
 * 严禁使用 0x150104C0（物理 MOVIE 独立录像键）。 */
#define ZVP_ZOOM_VSLOT_COUNT 2

#define ZVP_ZOOM_BK_PREFS_V2_VERSION 14u
#define ZVP_ZOOM_BK_V2_MAGIC         0xA7u

typedef struct zvp_zoom_bk_state {
    uint8_t written_mask;                             /* bit i = 槽 i 当前已被插件改写且记录有效原厂值 */
    uint8_t orig[ZVP_ZOOM_VSLOT_COUNT * 2];           /* [0/1]=C4 still/movie, [2/3]=VSLOT_B still/movie */
} zvp_zoom_bk_state_t;

typedef void (*zvp_zoom_before_write_fn)(void *user_data);

typedef struct zvp_zoom_slot_plan {
    uint32_t w_keycode;
    uint32_t t_keycode;
    uint8_t  vslot_used;                                   /* bit i = 槽 i 被占用 */
    uint8_t  vslot_still_fid[ZVP_ZOOM_VSLOT_COUNT];
    uint8_t  vslot_movie_fid[ZVP_ZOOM_VSLOT_COUNT];
    /* 自定义按键/组合键所用原厂功能解析后的重放键码（可分配功能=虚拟槽键码，0=不可用） */
    uint32_t remap_stock_kc[ZVP_RSF_COUNT];
} zvp_zoom_slot_plan_t;

/* 按脏位掩码仅还原实际被插件占用改写过的虚拟槽 Backup 值（未改写槽位零写入） */
int zvp_recovery_restore_zoom_backup_vals(const zvp_wifi5g_platform_ops_t *ops,
                                          uint8_t zoom_bk_written_mask,
                                          const uint8_t zoom_bk_orig[ZVP_ZOOM_VSLOT_COUNT * 2]);

/* 从持久化字段提取变焦槽 Backup 备份态：旧版配置 (<= v13) 或魔数不符一律清零 written_mask */
void zvp_zoom_load_bk_from_prefs_fields(uint32_t prefs_version,
                                        uint8_t v2_magic,
                                        uint8_t v2_written_mask,
                                        const uint8_t v2_orig[ZVP_ZOOM_VSLOT_COUNT * 2],
                                        zvp_zoom_bk_state_t *out_state);

/* 按槽位脏位掩码懒捕获并同步变焦拨杆虚拟槽 Backup（未占槽零读取/零写入） */
int zvp_zoom_sync_slots(const zvp_wifi5g_platform_ops_t *ops,
                        zvp_zoom_func_t w_func,
                        zvp_zoom_func_t t_func,
                        zvp_zoom_bk_state_t *bk_state,
                        zvp_zoom_before_write_fn before_write_cb,
                        void *cb_user,
                        bool *out_prefs_dirty);
/* 同时为自定义按键/组合键占用的原厂功能分配虚拟槽并同步 Backup */
int zvp_zoom_sync_slots_keymap(const zvp_wifi5g_platform_ops_t *ops,
                               zvp_zoom_func_t w_func,
                               zvp_zoom_func_t t_func,
                               const zvp_key_remap_cfg_t *keymap,
                               zvp_zoom_bk_state_t *bk_state,
                               zvp_zoom_before_write_fn before_write_cb,
                               void *cb_user,
                               bool *out_prefs_dirty);

typedef struct zvp_mode_dial_lever {
    bool down;
    bool owned;
    bool aux_down;
    bool aux_owned;
    bool ccw; /* latch the chosen direction until the release */
} zvp_mode_dial_lever_t;

typedef struct zvp_input_state {
    zvp_c1_mode_t c1_mode;
    bool menu_visible;
    bool lut_drawer_open;
    bool native_ui_open;
    bool palette_active;
    bool edge_swipe_enabled;
    bool pose_edge_swipe_enabled;
    zvp_fn_long_mode_t fn_long_mode;
    bool fn_long_enabled; /* 与 fn_long_mode != ZVP_FN_LONG_OFF 同步保持 */
    zvp_sq_action_t sq_action;
    bool skip_sq_enabled; /* 与 sq_action != ZVP_SQ_ACTION_OFF 同步保持 */
    zvp_sq_action_t del_action; /* 背部右下角删除键 (DEL) 拍摄态短按自定义（0=原厂, 2..7=自定义动作） */
    bool lut_ruler_active;
    bool auto_flip;
    bool hw_flipped;
    uint32_t c1_keycode;

    /* 变焦拨杆 W/T 自定义重映射配置与状态去重 */
    zvp_zoom_func_t zoom_w_func;
    zvp_zoom_func_t zoom_t_func;
    bool playback_active;
    bool zoom_w_is_down;
    bool zoom_t_is_down;

    /* 虚拟模式拨盘输入态（W/T 两侧各自锁存归属，跨上下文变化保持到松开） */
    bool mode_dial_ready;
    bool movie_recording;   /* entry 每帧同步的真实录像状态（录制中 W/T 不抢作模式拨盘） */
    bool dial_reverse;
    bool dial_center_enabled;
    bool dial_center_ready;
    bool dial_wheel_active;
    uint32_t center_hold;
    uint32_t center_started_ms;
    zvp_mode_dial_lever_t mode_dial_w;
    zvp_mode_dial_lever_t mode_dial_t;
    /* 拨盘浮层可见时接管中心键（确认）与 MENU（取消）；按下被接管后其松开也一并吞掉 */
    bool mode_dial_visible;
    /* 确认后拨盘已收起、写入仍在后台进行：中心键与 MENU 继续由拨盘吞掉（两者此时都是空操作），
     * 不让 MENU 打开原厂菜单而打断写到一半的模式 + PP */
    bool mode_dial_applying;
    bool mode_dial_enter_owned;
    bool mode_dial_menu_owned;

    /* 左缘右滑呼出滤镜抽屉 / 右缘左滑开关姿势引导 / 抽屉内左滑关闭手势跟踪（逻辑坐标系，已随 rot180 换算） */
    bool    edge_watch_active;
    uint8_t edge_watch_side; /* 0=左缘(滤镜抽屉), 1=右缘(姿势引导) */
    bool    edge_swipe_consumed_until_up;
    bool    drawer_swipe_watch_active;
    int16_t edge_start_x;
    int16_t edge_start_y;

    /* C1 长按判别状态机 */
    bool c1_is_down;
    bool c1_long_fired;
    bool c1_suppress_aux_up;
    uint64_t c1_press_ms;

    /* FN 长按判别状态机 (>=500ms 开关调色盘，短按回放原厂 Fn 菜单，可选双击切换安全快门) */
    bool fn_is_down;
    bool fn_long_fired;
    uint64_t fn_press_ms;
    uint64_t fn_last_tap_ms;

    /* 安全快门快捷键判别状态 (0=关, 1=短按DEL, 2=长按DEL, 3=双击FN) */
    uint8_t safety_hotkey;
    bool del_is_down;
    bool del_long_fired;
    uint64_t del_press_ms;

    /* 最近触控逻辑坐标 (0..639, 0..479，已根据翻转状态换算) */
    int16_t touch_x;
    int16_t touch_y;
    bool touch_pressed;

    /* 拍摄界面左上角固定小悬浮窗局部触摸热区（主菜单关闭时生效） */
    bool mini_widget_visible;
    int16_t mini_x;
    int16_t mini_y;
    int16_t mini_w;
    int16_t mini_h;
    bool mini_touch_active;
    bool mini_suppress_release;

    /* 额外的取景悬浮热区（0=调色盘 1=调色盘选择 2=对焦/双曝/胶片HUD 3=预留 4=姿势顶栏 5=姿势底栏 6=姿势多预览图库窗） */
#define ZVP_INPUT_MAX_EXTRA_FLOATS 7u
    struct {
        bool visible;
        int16_t x;
        int16_t y;
        int16_t w;
        int16_t h;
    } extra_floats[ZVP_INPUT_MAX_EXTRA_FLOATS];
    /* 变焦拨杆触发手动 AWB 锁定的原子计数（避免占用已满的 32 位 act_mask） */
    volatile uint32_t awb_lock_toggle_seq;
    /* 变焦拨杆快捷启停无线文件共享的原子计数（避免占用已满的 32 位 act_mask） */
    volatile uint32_t share_toggle_seq;
    /* 回放相册快捷键一键发送当前照片（0=跟随当前目标, 1=网盘, 2=手机相册, 3=双存） */
    volatile uint32_t pb_send_seq;
    volatile uint8_t  pb_send_dest;
    /* 回放相册批量勾选 / 清空（1=toggle当前项, 2=清空清单, 3=共享页触发批量推送） */
    volatile uint32_t pb_batch_seq;
    volatile uint8_t  pb_batch_cmd;
    volatile uint32_t false_color_toggle_seq; /* same scheme for False Color */

    /* 变焦拨杆手动对焦（纯插件电子对焦步进：W/T 可独立绑定向远/向近与步进档位） */
    uint8_t           zoom_focus_speed; /* 0=最慢, 1=较慢(默认), 2=标准, 3=更快, 4=极速 */
    volatile uint32_t zoom_focus_far_req_seq;
    volatile uint32_t zoom_focus_near_req_seq;
    volatile uint8_t  zoom_focus_far_held;
    volatile uint8_t  zoom_focus_near_held;
    volatile uint32_t zoom_rack_toggle_seq; /* 变焦拨杆一键触发 A<->B 拉焦原子计数 */

    /* 零浮窗姿势引导 V2：W/T 无冲突临时顺序切姿 + 调参 15% 淡出触发（零占 act_mask / Backup 槽） */
    bool pose_active;
    bool pose_rocker_switch_enabled;
    bool pose_param_fade_enabled;
    bool pose_w_down;
    bool pose_w_owned;
    bool pose_w_aux_owned;
    bool pose_t_down;
    bool pose_t_owned;
    bool pose_t_aux_owned;
    volatile int32_t  pose_step_delta;
    volatile uint32_t pose_param_adjust_seq;
    volatile uint32_t pose_shutter_s1_seq;
    /* 最近一次拨盘/波轮事件来源：0=顶部拨盘(DIAL_TOP), 1=背部控制波轮(DIAL_WHEEL) */
    volatile uint8_t  last_dial_is_wheel;

    /* 通用按键自定义（独立页「自定义按键」）：配置 + 长短按状态机 + 本次需重放的原厂键码。
     * remap_replay_keycode 由 zvp_input_process_key 写入，entry 的 dispatch 层读取后
     * 暂存原始按下包并按目标键码重放 press+release 给原厂回调。
     * remap_defer_press 表示本次按下被暂扣，dispatch 层需保存该按下包。 */
    zvp_key_remap_cfg_t   remap_cfg;
    zvp_key_remap_state_t remap_state;
    uint32_t              remap_replay_keycode;
    bool                  remap_defer_press;
    bool                  remap_replay_use_current; /* 组合键重放：用当前事件而非暂存的 Fn 按下包 */
    bool                  combo_drop_fn_defer;      /* 组合键已触发：entry 丢弃暂扣的 Fn 按下包 */

    /* 组合键（Fn + 拨杆 W/T、C1、录制键）：Fn 物理按住跟踪 + 各组合键按压周期状态 */
    bool                  combo_fn_held;
    bool                  combo_fn_used;
    uint64_t              combo_fn_press_ms;
    bool                  combo_key_fired[ZVP_COMBO_COUNT];
    bool                  combo_key_main_down[ZVP_COMBO_COUNT];
    bool                  combo_key_aux_down[ZVP_COMBO_COUNT];
    bool                  mode_dial_open_request;    /* 组合键动作=虚拟模式转盘：请求 UI 线程呼出拨盘 */
} zvp_input_state_t;

void zvp_input_init(zvp_input_state_t *st, uint32_t c1_keycode);
void zvp_input_set_c1_mode(zvp_input_state_t *st, zvp_c1_mode_t mode);
void zvp_input_set_zoom_map(zvp_input_state_t *st, zvp_zoom_func_t w_func, zvp_zoom_func_t t_func);
/* Menu pick for one end. The mode dial always takes both ends; leaving it resets the other end. */
void zvp_input_select_zoom_func(zvp_input_state_t *st, bool is_w, zvp_zoom_func_t func);
/* Set eligibility for new lever gestures. An owned press keeps its release. */
void zvp_input_set_mode_dial_ready(zvp_input_state_t *st, bool ready);
void zvp_input_set_center_ready(zvp_input_state_t *st, bool ready);
bool zvp_input_center_pending(const zvp_input_state_t *st);
zvp_center_action_t zvp_input_center_event(zvp_input_state_t *st, uint32_t event, uint64_t now_ms);
bool zvp_input_center_tick(zvp_input_state_t *st, uint64_t now_ms);
bool zvp_input_owns_wheel(const zvp_input_state_t *st, uint32_t keycode);
/* Signed-speed packet or its FW 2.03 directional createEvent. One pulse, one step. */
int zvp_input_wheel_step(uint32_t event, int32_t speed);
/* True for the top control dial (Picture Profile strip), false for the rear wheel. */
bool zvp_input_dial_is_pp(uint32_t keycode);
/* Overlay visibility: while visible, ENTER confirms and MENU / half-press cancel. */
void zvp_input_set_mode_dial_visible(zvp_input_state_t *st, bool visible);
void zvp_input_set_mode_dial_applying(zvp_input_state_t *st, bool applying);
void zvp_input_set_safety_hotkey(zvp_input_state_t *st, uint8_t hk);
void zvp_zoom_build_slot_plan(zvp_zoom_func_t w_func,
                              zvp_zoom_func_t t_func,
                              zvp_zoom_slot_plan_t *out_plan);
/* 在变焦拨杆用槽基础上，继续为按键自定义/组合键绑定的原厂可分配功能分配虚拟槽 */
void zvp_zoom_build_slot_plan_keymap(zvp_zoom_func_t w_func,
                                     zvp_zoom_func_t t_func,
                                     const zvp_key_remap_cfg_t *keymap,
                                     zvp_zoom_slot_plan_t *out_plan);
/* 当前是否还能把该原厂功能绑定到按键（已有槽位/可新占槽/直接物理键） */
bool zvp_input_keymap_stock_assignable(const zvp_input_state_t *st,
                                       zvp_remap_stock_func_t func);
zvp_zoom_func_t zvp_zoom_migrate_v5_func(uint8_t old_v5);
/* 把已删除的枚举值（虚拟C2=8 / 虚拟C3=9）回退为原厂默认；
 * 其它合法值原样返回。用于读旧 prefs 与输入状态归一。 */
zvp_zoom_func_t zvp_zoom_migrate_removed_func(zvp_zoom_func_t func);
/* 该功能是否可在 UI 中选到（排除已删除的 C2/C3 与越界值） */
bool zvp_zoom_func_selectable(zvp_zoom_func_t func);
bool zvp_zoom_is_focus_func(zvp_zoom_func_t func);
uint8_t zvp_input_clamp_zoom_focus_speed(uint8_t speed);
void zvp_input_set_zoom_focus_speed(zvp_input_state_t *st, uint8_t speed);
int zvp_zoom_focus_drive_speed_for_preset(uint8_t speed);
uint32_t zvp_zoom_focus_step_gap_ms(uint8_t speed);
uint32_t zvp_rack_step_gap_ms(uint8_t speed);
/* A-B Rack Focus 纯逻辑步进评估：返回 1=已到位, 0=需步进(*out_dir=1远/2近), -1=参数无效 */
int zvp_rack_eval_step(int32_t target_fd,
                       int32_t cur_fd,
                       int32_t start_fd,
                       uint8_t base_speed,
                       uint8_t *out_dir,
                       int *out_drv_spd);
bool zvp_input_is_zoom_keycode(uint32_t keycode);
uint32_t zvp_zoom_func_target_keycode(const zvp_input_state_t *st, bool is_w);
typedef enum {
    ZVP_LABEL_EN = 0,
    ZVP_LABEL_ZH = 1,
    ZVP_LABEL_VI = 2,
    ZVP_LABEL_JA = 3,
    ZVP_LABEL_TH = 4,
    ZVP_LABEL_ID = 5,
    ZVP_LABEL_TW = 6
} zvp_label_lang_t;

const char *zvp_zoom_func_label(zvp_zoom_func_t func, zvp_label_lang_t lang);
const char *zvp_zoom_focus_speed_label(uint8_t speed, zvp_label_lang_t lang);
void zvp_input_set_auto_flip(zvp_input_state_t *st, bool enable);
void zvp_input_update_flip(zvp_input_state_t *st, bool is_flipped);
bool zvp_input_is_ui_rotated_180(const zvp_input_state_t *st);
void zvp_input_set_edge_swipe_enabled(zvp_input_state_t *st, bool enable);
void zvp_input_set_pose_edge_swipe_enabled(zvp_input_state_t *st, bool enable);
void zvp_input_set_pose_runtime_flags(zvp_input_state_t *st,
                                      bool active,
                                      bool rocker_switch_enabled,
                                      bool param_fade_enabled);
void zvp_input_set_fn_long_mode(zvp_input_state_t *st, zvp_fn_long_mode_t mode);
void zvp_input_set_fn_long_enabled(zvp_input_state_t *st, bool enable);
void zvp_input_set_sq_action(zvp_input_state_t *st, zvp_sq_action_t action);
void zvp_input_set_del_action(zvp_input_state_t *st, zvp_sq_action_t action);
void zvp_input_set_skip_sq_enabled(zvp_input_state_t *st, bool enable);
/* 机顶模式键跳过 S&Q（Issue #115 两阶段安全实现）：
 * 阶段 1：录像态 (cur_mode == 1) 按模式键时按原厂流程进入 S&Q 准备态并记录 armed；
 * 阶段 2：openNextShootingView 打开视图前，若 armed 仍在窗口内则改写类别为 0（拍照）、
 *         调用 changeShootingMode(self, 2) 并直接打开拍照视图，使 S&Q 视图不实际出现。
 * 以下纯函数用于宿主单测覆盖判定逻辑。 */
bool zvp_input_skip_sq_should_arm(bool skip_sq_enabled, uint8_t cur_mode);
bool zvp_input_skip_sq_pending_valid(bool skip_sq_enabled, bool armed,
                                     uint64_t armed_ms, uint64_t now_ms,
                                     uint32_t window_ms);
uint8_t zvp_input_remap_shooting_mode(bool skip_sq_enabled,
                                      uint8_t cur_mode,
                                      uint8_t *out_category_fixup,
                                      bool *out_need_fixup);
void zvp_input_set_lut_drawer_open(zvp_input_state_t *st, bool open);
void zvp_input_set_lut_ruler_active(zvp_input_state_t *st, bool active);
bool zvp_input_can_open_lut_drawer(const zvp_input_state_t *st);
bool zvp_input_can_toggle_pose_edge(const zvp_input_state_t *st);
void zvp_input_set_mini_widget(zvp_input_state_t *st,
                               bool visible,
                               int16_t x,
                               int16_t y,
                               int16_t w,
                               int16_t h);
void zvp_input_set_extra_float(zvp_input_state_t *st,
                               uint32_t slot,
                               bool visible,
                               int16_t x,
                               int16_t y,
                               int16_t w,
                               int16_t h);
bool zvp_input_has_active_overlay(const zvp_input_state_t *st);
bool zvp_input_point_in_mini(const zvp_input_state_t *st, int16_t x, int16_t y);
bool zvp_input_point_in_any_float(const zvp_input_state_t *st, int16_t x, int16_t y);

/* 返回 ZVP_ACT_* 组合掩码；若包含 ZVP_ACT_TOGGLE_MENU 则需要切换菜单显隐 */
bool zvp_input_is_power_keycode(uint32_t keycode);
bool zvp_input_is_sensor_noise_keycode(uint32_t keycode);
bool zvp_input_step_power_state(volatile bool *io_power_off_seen,
                                uint32_t keycode,
                                uint32_t w2);
bool zvp_input_clear_suspend_on_input(volatile bool *io_suspend_active,
                                      uint32_t keycode,
                                      uint32_t w2);
uint32_t zvp_input_process_key(zvp_input_state_t *st,
                               uint32_t keycode,
                               bool is_press,
                               uint64_t now_ms);
bool zvp_input_is_dial_keycode(uint32_t keycode);
uint32_t zvp_input_process_dial(zvp_input_state_t *st,
                                uint32_t keycode,
                                int32_t delta);
uint32_t zvp_input_tick(zvp_input_state_t *st, uint64_t now_ms);
uint32_t zvp_input_process_touch(zvp_input_state_t *st,
                                 int16_t raw_x,
                                 int16_t raw_y,
                                 bool is_down);

/* 检查当前进程可执行文件路径是否为目标相机主进程 im.elf（防止 preload 误注入子进程） */
static inline bool zvp_is_target_im_exe_path(const char *exe_path)
{
    if (!exe_path || exe_path[0] == '\0') {
        return false;
    }
    const char *base = exe_path;
    for (size_t i = 0u; exe_path[i] != '\0'; ++i) {
        if (exe_path[i] == '/') {
            base = &exe_path[i + 1u];
        }
    }
    return base[0] == 'i' && base[1] == 'm' && base[2] == '.' &&
           base[3] == 'e' && base[4] == 'l' && base[5] == 'f' &&
           base[6] == '\0';
}

/* 判断路径是否为 Sony PrFILE2 盘符路径（同时兼容 '/' 与 '\\' 分隔符） */
static inline bool zvp_hal_is_fsys_drive_path(const char *p)
{
    return p && (p[0] >= 'A' && p[0] <= 'Z') && p[1] == ':' &&
           (p[2] == '/' || p[2] == '\\');
}

/* Sony libInfraFsys.so fsys_CreatePathInfo() 路径校验失败错误码 (0x80000041)。
 * FAT12/FAT16/FAT32 分区 (fs_type != 3) 上，libInfraFsys.so 会强制执行严格 DOS 8.3
 * 校验，长文件名直接被拒并返回该错误码；exFAT (fs_type == 3) 支持 LFN。 */
#define ZVP_FSYS_ERR_INVALID_PATH   ((int)0x80000041u)

/* Sony libInfraFsys.so Fsys_FindFirst/FindNext 2088 字节 find_info 缓冲中
 * FAT 8.3 短文件名 (SFN) 偏移（0x4A2..0x4AE，含末尾 NUL 共 13 字节；0x4AF 为 LFN）。 */
#define ZVP_FSYS_FIND_INFO_SFN_OFF  0x4A2u

/* 判断单个文件名段（不含路径分隔符）是否满足严格 DOS 8.3 规范 */
static inline bool zvp_fsys_is_valid_83_segment(const char *seg)
{
    if (!seg || !seg[0] || seg[0] == '.') {
        return false;
    }
    size_t base_len = 0u;
    size_t ext_len = 0u;
    bool in_ext = false;
    for (size_t i = 0u; seg[i] != '\0'; ++i) {
        unsigned char c = (unsigned char)seg[i];
        if (c == '.') {
            if (in_ext) {
                return false;
            }
            in_ext = true;
            continue;
        }
        if (c <= 0x20u || c >= 0x7Fu ||
            c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            return false;
        }
        if (!in_ext) {
            base_len++;
            if (base_len > 8u) {
                return false;
            }
        } else {
            ext_len++;
            if (ext_len > 3u) {
                return false;
            }
        }
    }
    if (base_len == 0u) {
        return false;
    }
    if (in_ext && ext_len == 0u) {
        return false;
    }
    return true;
}

/* 从 PrFILE2 find_info 缓冲安全提取 8.3 短文件名（仅在合法有效时返回 true） */
static inline bool zvp_fsys_extract_find_info_sfn(const uint8_t *find_info,
                                                  char *out_sfn, size_t cap)
{
    if (!find_info || !out_sfn || cap < 13u) {
        return false;
    }
    size_t n = 0u;
    while (n < 12u && find_info[ZVP_FSYS_FIND_INFO_SFN_OFF + n] != 0u) {
        out_sfn[n] = (char)find_info[ZVP_FSYS_FIND_INFO_SFN_OFF + n];
        n++;
    }
    out_sfn[n] = '\0';
    if (!zvp_fsys_is_valid_83_segment(out_sfn)) {
        out_sfn[0] = '\0';
        return false;
    }
    return true;
}

/* 全局上下文访问与跨模块桥梁（供 UI、LVGL port 与入口层协调） */
void zvp_logf(const char *fmt, ...);
uint64_t zvp_monotonic_ms(void);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_CORE_H */
