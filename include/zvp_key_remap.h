#ifndef ZVP_KEY_REMAP_H
#define ZVP_KEY_REMAP_H

/* ============================================================================
 * zvp_key_remap.h — 通用按键自定义（短按 / 长按双功能）
 *
 * 设计要点：
 *  - 把「可被用户重映射的物理按键」与「按键触发的动作」解耦：
 *    每个可映射按键各自持有一份 short / long 动作配置。
 *  - 「系统固定键」（电源开关、快门 S1/S2、模式拨盘、机身姿态传感器）
 *    绝不进入本模块，任何状态都直通原厂。
 *  - 动作分两类：
 *      A) 原厂功能 —— 直接重放对应的原厂键码（如 ISO=0x15010140），
 *         由相机固件自己处理，无需占用虚拟槽（虚拟槽仅 2 个且已被变焦拨杆占用）。
 *      B) 插件功能 —— 映射到一个或多个 zvp_input_action_t 位（act_mask），
 *         由 zvp_runtime_handle_action_mask() 分发（滤镜抽屉、调色盘、安全快门等）。
 *  - 长短按判别用 500ms 阈值，沿用 ZVP_C1_LONG_PRESS_MS。
 *
 * 本模块只负责「配置存储 + 查表 + 状态机 + 产出结果」，不直接触碰 LVGL / 桥接层。
 * 输入钩子调用 zvp_key_remap_process() 得到结果，再由 entry 层执行重放或动作分发。
 * ========================================================================== */

#include <stdint.h>
#include <stdbool.h>

/* 编译期 UI 语言序号，与 zvp_label_lang_t 对齐（EN=0, ZH=1, VI=2, JA=3, TH=4, ID=5, TW=6）。
 * 供动态功能名标签函数使用，避免运行期语言状态。 */
#if (defined(ZVP_LANG_EN) + defined(ZVP_LANG_VI) + defined(ZVP_LANG_JA) + defined(ZVP_LANG_TH) + defined(ZVP_LANG_ID) + defined(ZVP_LANG_TW)) > 1
#error "Select a single UI language"
#elif defined(ZVP_LANG_EN)
#define ZVP_RACT_LANG 0
#elif defined(ZVP_LANG_VI)
#define ZVP_RACT_LANG 2
#elif defined(ZVP_LANG_JA)
#define ZVP_RACT_LANG 3
#elif defined(ZVP_LANG_TH)
#define ZVP_RACT_LANG 4
#elif defined(ZVP_LANG_ID)
#define ZVP_RACT_LANG 5
#elif defined(ZVP_LANG_TW)
#define ZVP_RACT_LANG 6
#else
#define ZVP_RACT_LANG 1
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------------------
 * 可映射按键（逻辑槽）
 * 仅列 ZV-E10 机身上实际存在的实体按键（不含电源/快门/模式拨盘/录像键等固定键，
 * 也不含 ISO/WB/AEL/AF-MF 等只是「可分配功能」而非独立物理键的键码）。
 * 变焦拨杆 W/T 由「操控」页「变焦拨杆功能」单独配置，不重复列入本表。
 * 值稳定，作为持久化字段下标，禁止插入/重排，只能在 COUNT 之前追加。
 * ------------------------------------------------------------------------- */
typedef enum {
    ZVP_RK_C1 = 0,          /* C1 自定义键（机顶） */
    ZVP_RK_FN,              /* Fn 键（背面） */
    ZVP_RK_MENU,            /* MENU 键（短按固定原厂菜单，仅长按可自定义） */
    ZVP_RK_PLAY,            /* 回放键（▶） */
    ZVP_RK_DELETE,          /* 删除键（废纸篓） */
    ZVP_RK_OK,              /* 控制拨轮中央键 */
    ZVP_RK_UP,              /* 控制拨轮上方向按压 */
    ZVP_RK_DOWN,            /* 控制拨轮下方向按压 */
    ZVP_RK_LEFT,            /* 控制拨轮左方向按压 */
    ZVP_RK_RIGHT,           /* 控制拨轮右方向按压 */
    ZVP_RK_COUNT
} zvp_remap_key_t;

/* ---------------------------------------------------------------------------
 * 动作编码（单一 uint16_t，高 8 位=类型，低 8 位=子值）
 * 0x0000 表示「原厂默认 / 不改动」，即该按键行为完全保持现状。
 * ------------------------------------------------------------------------- */
#define ZVP_RACT_KIND_MASK   0xFF00u
#define ZVP_RACT_VAL_MASK    0x00FFu
#define ZVP_RACT_MAKE(kind, val) ((uint16_t)(((uint16_t)(kind) << 8) | (uint16_t)(val)))
#define ZVP_RACT_KIND(a)     ((uint16_t)(((a) & ZVP_RACT_KIND_MASK) >> 8))
#define ZVP_RACT_VAL(a)      ((uint16_t)((a) & ZVP_RACT_VAL_MASK))

/* 动作类型 */
#define ZVP_RKIND_UNCHANGED  0u  /* 原厂默认：该段行为保持现状，不拦截 */
#define ZVP_RKIND_STOCK_FUNC 1u  /* 原厂功能：重放 stock 功能键码（val = zvp_remap_stock_func_t） */
#define ZVP_RKIND_PLUGIN     2u  /* 插件功能：val = zvp_remap_plugin_func_t */
#define ZVP_RKIND_DISABLE    3u  /* 禁用：吞掉该段按键事件 */

#define ZVP_RACT_DEFAULT     ((uint16_t)0u) /* = UNCHANGED / 0 */

/* 原厂功能目标（val，仅在 RKIND_STOCK_FUNC 下有效）。
 * 值稳定，作为持久化字段，禁止插入/重排，只能在 COUNT 之前追加。 */
typedef enum {
    ZVP_RSF_ISO = 0,        /* ISO 感光度 */
    ZVP_RSF_WB,             /* 白平衡 */
    ZVP_RSF_AEL,            /* AE 锁定 */
    ZVP_RSF_AF_MF,          /* AF/MF 切换 */
    ZVP_RSF_EXP_COMP,       /* 曝光补偿 */
    ZVP_RSF_METERING,       /* 测光模式 */
    ZVP_RSF_DRIVE,          /* 驱动模式 */
    ZVP_RSF_CREATIVE_STYLE, /* 创意风格 */
    ZVP_RSF_PICTURE_PROFILE,/* 图像配置文件 */
    ZVP_RSF_FOCUS_MODE,     /* 对焦模式 */
    ZVP_RSF_FOCUS_AREA,     /* 对焦区域 */
    ZVP_RSF_PEAKING,        /* 峰值对焦 */
    ZVP_RSF_ZEBRA,          /* 斑马纹 */
    ZVP_RSF_EXP_FOCUS,      /* 放大对焦 */
    ZVP_RSF_DISP,           /* DISP 显示切换 */
    ZVP_RSF_PLAY,           /* 回放 */
    ZVP_RSF_MENU,           /* 原厂 MENU */
    ZVP_RSF_DELETE,         /* 删除 */
    ZVP_RSF_COUNT
} zvp_remap_stock_func_t;

/* 插件功能目标（val，仅在 RKIND_PLUGIN 下有效）。
 * 值稳定，作为持久化字段，禁止插入/重排，只能在 COUNT 之前追加。 */
typedef enum {
    ZVP_RPF_TOGGLE_MENU = 0,    /* 开关插件主菜单 */
    ZVP_RPF_LUT_DRAWER,         /* 开关滤镜抽屉 */
    ZVP_RPF_TOGGLE_PALETTE,     /* 开关调色盘 */
    ZVP_RPF_SAFETY_SHUTTER,     /* 循环安全快门预设 */
    ZVP_RPF_POSE_GUIDE,         /* 循环人像姿势引导 */
    ZVP_RPF_TOGGLE_POSE_GUIDE,  /* 开关人像姿势引导 */
    ZVP_RPF_MODE_DIAL,          /* 呼出虚拟模式拨盘 */
    ZVP_RPF_CLOSE_MENU,         /* 关闭菜单/抽屉 */
    ZVP_RPF_COUNT
} zvp_remap_plugin_func_t;

/* ---------------------------------------------------------------------------
 * 单个按键的映射配置
 * ------------------------------------------------------------------------- */
typedef struct {
    uint16_t short_act;   /* 短按动作编码 */
    uint16_t long_act;    /* 长按动作编码 */
} zvp_remap_entry_t;

/* ---------------------------------------------------------------------------
 * 组合键（Fn 联动）：需开启组合键开关后生效；每个组合键单一动作（ZVP_RACT_*）。
 * 值稳定，作为持久化下标，只能在 COUNT 之前追加。
 * ------------------------------------------------------------------------- */
typedef enum {
    ZVP_COMBO_FN_W = 0,   /* 按住 Fn + 变焦拨杆 W 端 */
    ZVP_COMBO_FN_T,       /* 按住 Fn + 变焦拨杆 T 端 */
    ZVP_COMBO_FN_C1,      /* 按住 Fn + C1 键 */
    ZVP_COMBO_FN_REC,     /* 按住 Fn + 录制键 */
    ZVP_COMBO_COUNT
} zvp_remap_combo_t;

/* 全部可映射按键配置（持久化布局，逐项顺序与 zvp_remap_key_t 一致） */
typedef struct {
    zvp_remap_entry_t keys[ZVP_RK_COUNT];
    /* 组合键配置：各单一 16 位动作，0=未配置（保持原行为）。
     * combo_enabled 为总开关：关闭时全部组合键不生效且 Fn 长按照旧；
     * 开启后 Fn 作为组合修饰键，Fn 长按不可自定义且不再触发。 */
    uint16_t combo_acts[ZVP_COMBO_COUNT];
    uint8_t  combo_enabled; /* 0=关闭（默认），1=开启 */
    /* 插件菜单呼出键（独立设置）：哪个实体键 + 短按还是长按呼出。
     * 呼出键所占用的槽位在 keys[] 中固定写为插件动作「开关插件菜单」，
     * 该槽位在设置界面中锁定不可再单独编辑；切换呼出键会自动释放旧槽位。 */
    uint8_t menu_hotkey_key;   /* zvp_remap_key_t，始终有效（默认 C1） */
    uint8_t menu_hotkey_long;  /* 0 = 短按呼出，1 = 长按呼出 */
    /* ---- 运行时解析字段（不落盘）：原厂功能实际重放键码 ---- */
    uint32_t stock_replay_kc[ZVP_RSF_COUNT]; /* 物理键=键码；可分配功能=虚拟槽键码；0=不可用 */
    bool     stock_kc_ready;                 /* true 按 stock_replay_kc 解析；false 回退直接键码表 */
} zvp_key_remap_cfg_t;

/* 菜单呼出键动作（占位槽位写入的固定动作） */

/* ---------------------------------------------------------------------------
 * 处理结果：输入钩子拿到后决定如何执行
 * ------------------------------------------------------------------------- */
typedef struct {
    uint32_t act_mask;      /* 插件动作位（交给 zvp_runtime_handle_action_mask） */
    uint32_t replay_keycode;/* 原厂功能要重放的键码；0 = 不重放 */
    bool     consumed;      /* 是否吞掉原始按键事件 */
    bool     replay_original; /* 短按未配置自定义：回放原按键按下+松开（恢复原厂短按行为） */
} zvp_remap_result_t;

/* ---------------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------------- */

/* 把配置初始化为全「原厂默认」（不改变任何现有行为）。
 * 默认含：MENU 短按/长按=原厂菜单；插件菜单呼出键 = C1 短按。 */
void zvp_key_remap_reset(zvp_key_remap_cfg_t *cfg);

/* 设置插件菜单呼出键：释放旧槽位（仅当其仍是「开关插件菜单」时），
 * 将新槽位写入「开关插件菜单」，并同步 menu_hotkey_key/long。MENU 短按不接受。 */
void zvp_key_remap_set_menu_hotkey(zvp_key_remap_cfg_t *cfg,
                                   zvp_remap_key_t key,
                                   bool is_long);
/* 按 menu_hotkey_key/long 把对应槽位写入「开关插件菜单」（用于加载/初始化后校准） */
void zvp_key_remap_apply_menu_hotkey(zvp_key_remap_cfg_t *cfg);
/* 该槽位是否为插件菜单呼出键所占（界面用于锁定短按/长按设置） */
bool zvp_key_remap_slot_is_menu_hotkey(const zvp_key_remap_cfg_t *cfg,
                                       zvp_remap_key_t key,
                                       bool is_long);

/* 键码 -> 逻辑按键槽；返回 false 表示该键不可映射（含所有系统固定键） */
bool zvp_key_remap_key_from_keycode(uint32_t keycode, zvp_remap_key_t *out_key);

/* 逻辑按键槽 -> 用于匹配的主键码（含 LEGACY 别名由调用方另行归一） */
uint32_t zvp_key_remap_keycode(zvp_remap_key_t key);

/* 动作编码构造 / 解析辅助 */
uint16_t zvp_ract_stock(zvp_remap_stock_func_t func);
uint16_t zvp_ract_plugin(zvp_remap_plugin_func_t func);
uint16_t zvp_ract_disable(void);
bool     zvp_ract_is_active(uint16_t act);

/* 原厂功能 -> 可重放的原厂键码；插件功能/禁用返回 0 */
uint32_t zvp_ract_stock_keycode(uint16_t act);
/* 该原厂功能是否有可用键码（菜单里过滤掉不支持的项） */
bool     zvp_ract_stock_supported(zvp_remap_stock_func_t func);
/* 该原厂功能是否为「可分配功能」（机身无对应实体键，需占虚拟槽位绑定 FuncID） */
bool     zvp_ract_stock_needs_vslot(zvp_remap_stock_func_t func);
/* 取可分配功能的虚拟槽 FuncID（still/movie）；非可分配功能返回 false */
bool     zvp_ract_stock_vslot_fids(zvp_remap_stock_func_t func,
                                   uint8_t *still_fid, uint8_t *movie_fid);
/* 插件功能 -> act_mask；其余返回 0 */
uint32_t zvp_ract_plugin_mask(uint16_t act);
/* 配置中任意按键长按或组合键动作是否映射到「虚拟模式拨盘」（用于开启拨盘状态轮询） */
bool     zvp_key_remap_uses_mode_dial(const zvp_key_remap_cfg_t *cfg);

/* 动作的可读名称（用于菜单），多语言 */
const char *zvp_ract_label(uint16_t act, int lang);
const char *zvp_remap_key_label(zvp_remap_key_t key, int lang);
const char *zvp_stock_func_label(zvp_remap_stock_func_t func, int lang);
const char *zvp_plugin_func_label(zvp_remap_plugin_func_t func, int lang);

/* ---------------------------------------------------------------------------
 * 长短按状态机
 *
 * 每个物理按键各自持有独立状态，因此用 index=key 访问 state[]。
 * press 时返回 CONSUME（暂扣），到阈值未松手返回长按动作，
 * 松手时若未触发长按则返回短按动作。
 *
 * 返回 true 表示本次事件已被本模块接管（result 有效）；
 * 返回 false 表示按键没有配置自定义动作，调用方应按原逻辑处理。
 * ------------------------------------------------------------------------- */
typedef struct {
    bool     down[ZVP_RK_COUNT];
    bool     long_fired[ZVP_RK_COUNT];
    uint64_t press_ms[ZVP_RK_COUNT];
} zvp_key_remap_state_t;

bool zvp_key_remap_process(zvp_key_remap_state_t *state,
                           const zvp_key_remap_cfg_t *cfg,
                           zvp_remap_key_t key,
                           bool is_press,
                           uint64_t now_ms,
                           uint32_t long_press_ms,
                           bool menu_visible,
                           zvp_remap_result_t *out);

/* 只查询某段动作是否配置了自定义（用于输入钩子快速判断是否接管） */
bool zvp_key_remap_has_custom_any(const zvp_key_remap_cfg_t *cfg, zvp_remap_key_t key);
/* 菜单打开时是否仍允许该段动作触发（仅插件功能中的菜单类动作允许） */
bool zvp_key_remap_action_allowed_in_menu(uint16_t act);

/* 菜单打开时专用于菜单导航/既有行为的按键（方向键/中央键/MENU/回放/删除）：
 * 即使被设为呼出键或配置了自定义动作，也不应拦截，保证上下左右导航不受影响。 */
bool zvp_key_remap_menu_nav_key(zvp_remap_key_t key);

/* ---- 组合键（Fn + W/T/C1/录制键）---- */
/* 组合键开关：开启时若菜单呼出键占用 Fn 长按，自动回落为默认 C1 短按并释放旧槽位 */
void zvp_key_remap_set_combos_enabled(zvp_key_remap_cfg_t *cfg, bool enabled);
bool zvp_key_remap_combos_enabled(const zvp_key_remap_cfg_t *cfg);
/* 读取/写入组合键动作（act=0 恢复未配置） */
uint16_t zvp_key_remap_combo_act(const zvp_key_remap_cfg_t *cfg, zvp_remap_combo_t combo);
void zvp_key_remap_set_combo_act(zvp_key_remap_cfg_t *cfg, zvp_remap_combo_t combo, uint16_t act);
/* 评估组合键动作：未配置返回 false；配置了则填充重放键码/插件掩码并标记 consumed */
bool zvp_key_remap_combo_evaluate(uint16_t act, zvp_remap_result_t *out);
bool zvp_key_remap_combo_evaluate_cfg(const zvp_key_remap_cfg_t *cfg, uint16_t act,
                                      zvp_remap_result_t *out);
/* 组合键名称（多语言） */
const char *zvp_remap_combo_label(zvp_remap_combo_t combo, int lang);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_KEY_REMAP_H */
