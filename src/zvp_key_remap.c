#include "zvp_key_remap.h"
#include "zvp_abi.h"
#include "zvp_core.h"
#include <string.h>

/* ---------------------------------------------------------------------------
 * 可映射按键元数据
 * ------------------------------------------------------------------------- */
typedef struct {
    uint32_t    keycode;      /* 主键码（用于匹配与重放） */
    const char *zh;
    const char *en;
    const char *vi;
    const char *ja;
    const char *th;
    const char *id;
} zvp_rk_meta_t;

static const zvp_rk_meta_t k_rk_meta[ZVP_RK_COUNT] = {
    [ZVP_RK_C1]     = { ZVP_KEY_C1_DEFAULT, "C1 键",    "C1",          "C1",          "C1 キー",      "C1",           "C1" },
    [ZVP_RK_FN]     = { ZVP_KEY_FN,         "Fn 键",    "Fn",          "Fn",          "Fn キー",      "Fn",           "Fn" },
    [ZVP_RK_MENU]   = { ZVP_KEY_MENU,       "MENU 键",  "MENU",        "MENU",        "MENU キー",    "MENU",         "MENU" },
    [ZVP_RK_PLAY]   = { ZVP_KEY_PLAY,       "回放键",   "Play",        "Phát",        "再生キー",     "Play",         "Putar" },
    [ZVP_RK_DELETE] = { ZVP_KEY_DELETE,     "删除键",   "Delete",      "Xóa",         "削除キー",     "ลบ",           "Hapus" },
    [ZVP_RK_OK]     = { ZVP_KEY_ENTER,      "中央键",   "Center",      "Giữa",        "中央キー",     "กลาง",         "Tengah" },
    [ZVP_RK_UP]     = { ZVP_KEY_UP,         "方向键上", "Up",          "Lên",         "上キー",       "ขึ้น",         "Atas" },
    [ZVP_RK_DOWN]   = { ZVP_KEY_DOWN,       "方向键下", "Down",        "Xuống",       "下キー",       "ลง",           "Bawah" },
    [ZVP_RK_LEFT]   = { ZVP_KEY_LEFT,       "方向键左", "Left",        "Trái",        "左キー",       "ซ้าย",         "Kiri" },
    [ZVP_RK_RIGHT]  = { ZVP_KEY_RIGHT,      "方向键右", "Right",       "Phải",        "右キー",       "ขวา",          "Kanan" },
};

/* ---------------------------------------------------------------------------
 * 原厂功能 -> 原厂键码
 * 直接重放对应物理键码即可触发相机原厂功能处理，无需占用虚拟槽。
 * ------------------------------------------------------------------------- */
static uint32_t stock_keycode(zvp_remap_stock_func_t f)
{
    switch (f) {
    case ZVP_RSF_ISO:             return ZVP_KEY_ISO;
    case ZVP_RSF_WB:              return ZVP_KEY_WB;
    case ZVP_RSF_AEL:             return ZVP_KEY_AEL;
    case ZVP_RSF_AF_MF:           return ZVP_KEY_AF_MF;
    case ZVP_RSF_EXP_COMP:        return ZVP_KEY_EXP_COMP;
    case ZVP_RSF_METERING:        return 0u; /* 无独立物理键，需虚拟槽；本版本不提供 */
    case ZVP_RSF_DRIVE:           return ZVP_KEY_DRIVE;
    case ZVP_RSF_CREATIVE_STYLE:  return 0u; /* 无独立物理键 */
    case ZVP_RSF_PICTURE_PROFILE: return 0u;
    case ZVP_RSF_FOCUS_MODE:      return 0u;
    case ZVP_RSF_FOCUS_AREA:      return 0u;
    case ZVP_RSF_PEAKING:         return ZVP_KEY_PEAKING;
    case ZVP_RSF_ZEBRA:           return ZVP_KEY_ZEBRA;
    case ZVP_RSF_EXP_FOCUS:       return ZVP_KEY_EXP_FOCUS;
    case ZVP_RSF_DISP:            return ZVP_KEY_DISP;
    case ZVP_RSF_PLAY:            return ZVP_KEY_PLAY;
    case ZVP_RSF_MENU:            return ZVP_KEY_MENU;
    case ZVP_RSF_DELETE:          return ZVP_KEY_DELETE;
    default:                      return 0u;
    }
}

/* 该原厂功能是否有可用键码（菜单里过滤掉不支持的项） */
bool zvp_ract_stock_supported(zvp_remap_stock_func_t f)
{
    return stock_keycode(f) != 0u;
}

bool zvp_ract_stock_needs_vslot(zvp_remap_stock_func_t f)
{
    switch (f) {
    case ZVP_RSF_ISO:
    case ZVP_RSF_WB:
    case ZVP_RSF_AEL:
    case ZVP_RSF_AF_MF:
    case ZVP_RSF_EXP_COMP:
    case ZVP_RSF_METERING:
    case ZVP_RSF_DRIVE:
    case ZVP_RSF_CREATIVE_STYLE:
    case ZVP_RSF_PICTURE_PROFILE:
    case ZVP_RSF_FOCUS_MODE:
    case ZVP_RSF_FOCUS_AREA:
    case ZVP_RSF_PEAKING:
    case ZVP_RSF_ZEBRA:
    case ZVP_RSF_EXP_FOCUS:
        return true;
    default:
        return false; /* MENU/PLAY/DELETE/DISP 等有实体键码，可直接重放 */
    }
}

bool zvp_ract_stock_vslot_fids(zvp_remap_stock_func_t f,
                               uint8_t *still_fid, uint8_t *movie_fid)
{
    uint8_t sf = 0u, mf = 0u;
    switch (f) {
    case ZVP_RSF_ISO:             sf = ZVP_CUST_FID_ISO;             mf = ZVP_CUST_FID_ISO;             break;
    case ZVP_RSF_WB:              sf = ZVP_CUST_FID_WB;              mf = ZVP_CUST_FID_WB;              break;
    case ZVP_RSF_AEL:             sf = ZVP_CUST_FID_AEL_TOGGLE_S;    mf = ZVP_CUST_FID_AEL_TOGGLE_M;    break;
    case ZVP_RSF_AF_MF:           sf = ZVP_CUST_FID_AFMF_TOGGLE;     mf = ZVP_CUST_FID_AFMF_TOGGLE;     break;
    case ZVP_RSF_EXP_COMP:        sf = ZVP_CUST_FID_EXP_COMP;        mf = ZVP_CUST_FID_EXP_COMP;        break;
    case ZVP_RSF_METERING:        sf = ZVP_CUST_FID_METERING;        mf = ZVP_CUST_FID_METERING;        break;
    case ZVP_RSF_DRIVE:           sf = ZVP_CUST_FID_DRIVE_MODE;      mf = ZVP_CUST_FID_DRIVE_MODE;      break;
    case ZVP_RSF_CREATIVE_STYLE:  sf = ZVP_CUST_FID_CREATIVE_STYLE;  mf = ZVP_CUST_FID_CREATIVE_STYLE;  break;
    case ZVP_RSF_PICTURE_PROFILE: sf = ZVP_CUST_FID_PICTURE_PROFILE; mf = ZVP_CUST_FID_PICTURE_PROFILE; break;
    case ZVP_RSF_FOCUS_MODE:      sf = ZVP_CUST_FID_FOCUS_MODE;      mf = ZVP_CUST_FID_FOCUS_MODE;      break;
    case ZVP_RSF_FOCUS_AREA:      sf = ZVP_CUST_FID_FOCUS_AREA;      mf = ZVP_CUST_FID_FOCUS_AREA;      break;
    case ZVP_RSF_PEAKING:         sf = ZVP_CUST_FID_PEAKING_S;       mf = ZVP_CUST_FID_PEAKING_M;       break;
    case ZVP_RSF_ZEBRA:           sf = ZVP_CUST_FID_ZEBRA_S;         mf = ZVP_CUST_FID_ZEBRA_M;         break;
    case ZVP_RSF_EXP_FOCUS:       sf = ZVP_CUST_FID_FOCUS_MAG_S;     mf = ZVP_CUST_FID_FOCUS_MAG_M;     break;
    default:                      return false;
    }
    if (still_fid) *still_fid = sf;
    if (movie_fid) *movie_fid = mf;
    return true;
}

/* 原厂功能实际重放键码：运行时优先用虚拟槽解析表，未就绪/单元测试回退直接键码表 */
static uint32_t stock_replay_keycode(const zvp_key_remap_cfg_t *cfg, uint16_t act)
{
    if (ZVP_RACT_KIND(act) != ZVP_RKIND_STOCK_FUNC) return 0u;
    uint8_t v = (uint8_t)ZVP_RACT_VAL(act);
    if (v >= (uint8_t)ZVP_RSF_COUNT) return 0u;
    if (cfg && cfg->stock_kc_ready) return cfg->stock_replay_kc[v];
    return zvp_ract_stock_keycode(act);
}

/* ---------------------------------------------------------------------------
 * 基础 API
 * ------------------------------------------------------------------------- */
void zvp_key_remap_reset(zvp_key_remap_cfg_t *cfg)
{
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    /* 说明：MENU 短按固定为原厂菜单，不在配置中占用动作（未配置长按时整键原样透传原厂；
     * 仅当用户配置了 MENU 长按才接管，并在短按时按原厂 MENU 重放）。见 process()。
     * 默认插件菜单呼出键：C1 短按。 */
    cfg->menu_hotkey_key = (uint8_t)ZVP_RK_C1;
    cfg->menu_hotkey_long = 0u;
    zvp_key_remap_apply_menu_hotkey(cfg);
}

/* 插件菜单呼出键占用的槽位统一写入此插件动作（「开关插件菜单」） */
static uint16_t menu_hotkey_action(void)
{
    return zvp_ract_plugin(ZVP_RPF_TOGGLE_MENU);
}

void zvp_key_remap_apply_menu_hotkey(zvp_key_remap_cfg_t *cfg)
{
    if (!cfg) return;
    if (cfg->menu_hotkey_key >= (uint8_t)ZVP_RK_COUNT ||
        (cfg->menu_hotkey_key == (uint8_t)ZVP_RK_MENU && cfg->menu_hotkey_long == 0u) ||
        (cfg->combo_enabled != 0u &&
         cfg->menu_hotkey_key == (uint8_t)ZVP_RK_FN && cfg->menu_hotkey_long != 0u)) {
        /* 越界 / 锁定的 MENU 短按 / 组合键开启时的 Fn 长按：回落到默认 C1 短按 */
        cfg->menu_hotkey_key = (uint8_t)ZVP_RK_C1;
        cfg->menu_hotkey_long = 0u;
    }
    zvp_remap_entry_t *e = &cfg->keys[cfg->menu_hotkey_key];
    if (cfg->menu_hotkey_long) e->long_act = menu_hotkey_action();
    else                       e->short_act = menu_hotkey_action();
}

void zvp_key_remap_set_menu_hotkey(zvp_key_remap_cfg_t *cfg,
                                   zvp_remap_key_t key,
                                   bool is_long)
{
    if (!cfg) return;
    if ((int)key < 0 || (int)key >= (int)ZVP_RK_COUNT) return;
    if (key == ZVP_RK_MENU && !is_long) return; /* MENU 短按固定原厂菜单，不可作为呼出键 */
    if (cfg->combo_enabled != 0u && key == ZVP_RK_FN && is_long) return; /* 组合键模式下 Fn 长按不可占用 */
    uint8_t old_key = cfg->menu_hotkey_key;
    bool old_long = cfg->menu_hotkey_long != 0u;
    if (old_key < (uint8_t)ZVP_RK_COUNT &&
        !(old_key == (uint8_t)key && old_long == is_long)) {
        zvp_remap_entry_t *oe = &cfg->keys[old_key];
        uint16_t ha = menu_hotkey_action();
        if (old_long) {
            if (oe->long_act == ha) oe->long_act = ZVP_RACT_DEFAULT;
        } else {
            if (oe->short_act == ha) oe->short_act = ZVP_RACT_DEFAULT;
        }
    }
    cfg->menu_hotkey_key = (uint8_t)key;
    cfg->menu_hotkey_long = is_long ? 1u : 0u;
    zvp_key_remap_apply_menu_hotkey(cfg);
}

bool zvp_key_remap_slot_is_menu_hotkey(const zvp_key_remap_cfg_t *cfg,
                                       zvp_remap_key_t key,
                                       bool is_long)
{
    if (!cfg) return false;
    return cfg->menu_hotkey_key == (uint8_t)key &&
           ((cfg->menu_hotkey_long != 0u) == is_long);
}

void zvp_key_remap_set_combos_enabled(zvp_key_remap_cfg_t *cfg, bool enabled)
{
    if (!cfg) return;
    cfg->combo_enabled = enabled ? 1u : 0u;
    if (enabled && cfg->menu_hotkey_key == (uint8_t)ZVP_RK_FN && cfg->menu_hotkey_long != 0u) {
        /* 开启组合键后 Fn 长按不可作呼出键：释放旧槽位并回落默认 C1 短按 */
        zvp_key_remap_set_menu_hotkey(cfg, ZVP_RK_C1, false);
    } else {
        zvp_key_remap_apply_menu_hotkey(cfg);
    }
}

bool zvp_key_remap_combos_enabled(const zvp_key_remap_cfg_t *cfg)
{
    return cfg && cfg->combo_enabled != 0u;
}

uint16_t zvp_key_remap_combo_act(const zvp_key_remap_cfg_t *cfg, zvp_remap_combo_t combo)
{
    if (!cfg || (int)combo < 0 || (int)combo >= (int)ZVP_COMBO_COUNT) return ZVP_RACT_DEFAULT;
    return cfg->combo_acts[combo];
}

void zvp_key_remap_set_combo_act(zvp_key_remap_cfg_t *cfg, zvp_remap_combo_t combo, uint16_t act)
{
    if (!cfg || (int)combo < 0 || (int)combo >= (int)ZVP_COMBO_COUNT) return;
    cfg->combo_acts[combo] = act;
}

bool zvp_key_remap_combo_evaluate_cfg(const zvp_key_remap_cfg_t *cfg, uint16_t act,
                                      zvp_remap_result_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (act == ZVP_RACT_DEFAULT) return false;
    out->act_mask       = zvp_ract_plugin_mask(act);
    out->replay_keycode = stock_replay_keycode(cfg, act);
    out->consumed       = true;
    return true;
}

bool zvp_key_remap_combo_evaluate(uint16_t act, zvp_remap_result_t *out)
{
    return zvp_key_remap_combo_evaluate_cfg(NULL, act, out);
}

bool zvp_key_remap_key_from_keycode(uint32_t keycode, zvp_remap_key_t *out_key)
{
    if (!out_key) return false;
    for (int i = 0; i < (int)ZVP_RK_COUNT; ++i) {
        uint32_t kc = k_rk_meta[i].keycode;
        if (keycode == kc) {
            *out_key = (zvp_remap_key_t)i;
            return true;
        }
    }
    /* LEGACY 别名归一（部分 FW 版本上报旧键码） */
    uint32_t legacy = 0u;
    if (keycode == ZVP_KEY_LEGACY_MENU)        legacy = ZVP_KEY_MENU;
    else if (keycode == ZVP_KEY_LEGACY_ENTER)  legacy = ZVP_KEY_ENTER;
    else if (keycode == ZVP_KEY_LEGACY_UP ||
             keycode == ZVP_KEY_LEGACY_DOWN ||
             keycode == ZVP_KEY_LEGACY_LEFT ||
             keycode == ZVP_KEY_LEGACY_RIGHT)  legacy = 0u; /* 方向键导航，不映射 */
    if (legacy != 0u) {
        for (int i = 0; i < (int)ZVP_RK_COUNT; ++i) {
            if (k_rk_meta[i].keycode == legacy) {
                *out_key = (zvp_remap_key_t)i;
                return true;
            }
        }
    }
    return false;
}

uint32_t zvp_key_remap_keycode(zvp_remap_key_t key)
{
    if ((int)key < 0 || (int)key >= (int)ZVP_RK_COUNT) return 0u;
    return k_rk_meta[key].keycode;
}

uint16_t zvp_ract_stock(zvp_remap_stock_func_t func)
{
    return ZVP_RACT_MAKE(ZVP_RKIND_STOCK_FUNC, (uint8_t)func);
}

uint16_t zvp_ract_plugin(zvp_remap_plugin_func_t func)
{
    return ZVP_RACT_MAKE(ZVP_RKIND_PLUGIN, (uint8_t)func);
}

uint16_t zvp_ract_disable(void)
{
    return ZVP_RACT_MAKE(ZVP_RKIND_DISABLE, 0u);
}

bool zvp_ract_is_active(uint16_t act)
{
    return ZVP_RACT_KIND(act) != ZVP_RKIND_UNCHANGED;
}

uint32_t zvp_ract_stock_keycode(uint16_t act)
{
    if (ZVP_RACT_KIND(act) != ZVP_RKIND_STOCK_FUNC) return 0u;
    return stock_keycode((zvp_remap_stock_func_t)ZVP_RACT_VAL(act));
}

uint32_t zvp_ract_plugin_mask(uint16_t act)
{
    if (ZVP_RACT_KIND(act) != ZVP_RKIND_PLUGIN) return 0u;
    switch ((zvp_remap_plugin_func_t)ZVP_RACT_VAL(act)) {
    case ZVP_RPF_TOGGLE_MENU:        return ZVP_ACT_TOGGLE_MENU;
    case ZVP_RPF_LUT_DRAWER:         return ZVP_ACT_TOGGLE_LUT_DRAWER;
    case ZVP_RPF_TOGGLE_PALETTE:     return ZVP_ACT_TOGGLE_PALETTE;
    case ZVP_RPF_SAFETY_SHUTTER:     return ZVP_ACT_CYCLE_SAFETY_SHUTTER;
    case ZVP_RPF_POSE_GUIDE:         return ZVP_ACT_CYCLE_POSE_GUIDE;
    case ZVP_RPF_TOGGLE_POSE_GUIDE:  return ZVP_ACT_TOGGLE_POSE_GUIDE;
    case ZVP_RPF_MODE_DIAL:          return ZVP_ACT_MODE_DIAL_W; /* 拨盘由 entry 特判展开 */
    case ZVP_RPF_CLOSE_MENU:         return ZVP_ACT_CLOSE_MENU;
    default:                         return 0u;
    }
}

bool zvp_key_remap_uses_mode_dial(const zvp_key_remap_cfg_t *cfg)
{
    if (!cfg) return false;
    const uint16_t want = zvp_ract_plugin(ZVP_RPF_MODE_DIAL);
    for (int i = 0; i < (int)ZVP_RK_COUNT; ++i) {
        if (cfg->keys[i].short_act == want || cfg->keys[i].long_act == want) return true;
    }
    for (int i = 0; i < (int)ZVP_COMBO_COUNT; ++i) {
        if (cfg->combo_acts[i] == want) return true;
    }
    return false;
}

bool zvp_key_remap_has_custom_any(const zvp_key_remap_cfg_t *cfg, zvp_remap_key_t key)
{
    if (!cfg || (int)key < 0 || (int)key >= (int)ZVP_RK_COUNT) return false;
    if (key == ZVP_RK_FN && cfg->combo_enabled != 0u) {
        /* 组合键模式下 Fn 长按被联动占用：仅按短按是否配置决定是否接管；
         * 未配置短按时交回原 Fn 逻辑（输入层在联动模式下负责暂扣/短按回放） */
        return zvp_ract_is_active(cfg->keys[key].short_act);
    }
    if (key == ZVP_RK_MENU) {
        /* MENU 短按固定为原厂菜单（虚拟内置）：默认两端都未配置时整键透传；
         * 只要长按配置了动作就需接管（短按按原厂 MENU 处理）。 */
        return zvp_ract_is_active(cfg->keys[key].long_act);
    }
    return zvp_ract_is_active(cfg->keys[key].short_act) ||
           zvp_ract_is_active(cfg->keys[key].long_act);
}

bool zvp_key_remap_menu_nav_key(zvp_remap_key_t key)
{
    switch (key) {
    case ZVP_RK_UP:
    case ZVP_RK_DOWN:
    case ZVP_RK_LEFT:
    case ZVP_RK_RIGHT:
    case ZVP_RK_OK:
    case ZVP_RK_MENU:
    case ZVP_RK_PLAY:
    case ZVP_RK_DELETE:
        return true;
    default:
        return false;
    }
}

bool zvp_key_remap_action_allowed_in_menu(uint16_t act)
{
    /* 菜单打开时只允许菜单类/关闭类插件动作，原厂功能与滤镜开关等一律不触发 */
    if (ZVP_RACT_KIND(act) != ZVP_RKIND_PLUGIN) return false;
    uint8_t v = ZVP_RACT_VAL(act);
    return v == (uint8_t)ZVP_RPF_TOGGLE_MENU ||
           v == (uint8_t)ZVP_RPF_CLOSE_MENU ||
           v == (uint8_t)ZVP_RPF_TOGGLE_PALETTE;
}

/* ---------------------------------------------------------------------------
 * 长短按状态机
 *
 * 语义：
 *  - 若 short 与 long 都未配置 -> 返回 false（调用方走原逻辑）
 *  - 按下：若菜单打开且该键不允许在菜单内触发 -> 返回 false（让导航键照常工作）
 *  - 达到阈值：触发 long（若有），否则无动作但仍吞掉，避免漏短按
 *  - 松手：若已触发 long -> 吞掉；否则触发 short
 *  - 若只有 long 配置、短按松手 -> 吞掉（避免透传原厂功能）
 * ------------------------------------------------------------------------- */
bool zvp_key_remap_process(zvp_key_remap_state_t *state,
                           const zvp_key_remap_cfg_t *cfg,
                           zvp_remap_key_t key,
                           bool is_press,
                           uint64_t now_ms,
                           uint32_t long_press_ms,
                           bool menu_visible,
                           zvp_remap_result_t *out)
{
    if (!state || !cfg || !out || (int)key < 0 || (int)key >= (int)ZVP_RK_COUNT) {
        return false;
    }
    const zvp_remap_entry_t *e = &cfg->keys[key];
    uint16_t short_act = e->short_act;
    uint16_t long_act  = e->long_act;
    bool combo_fn = (key == ZVP_RK_FN && cfg->combo_enabled != 0u);
    if (key == ZVP_RK_MENU && !zvp_ract_is_active(short_act)) {
        /* MENU 短按固定为原厂菜单，不可更改 */
        short_act = zvp_ract_stock(ZVP_RSF_MENU);
    }
    if (combo_fn) {
        /* 组合键模式下 Fn 长按不可用（联动修饰键）；无自定义短按则整键让回原逻辑 */
        long_act = ZVP_RACT_DEFAULT;
        if (!zvp_ract_is_active(short_act)) {
            return false;
        }
    }
    if (!zvp_ract_is_active(short_act) && !zvp_ract_is_active(long_act)) {
        return false;
    }
    if (menu_visible && zvp_key_remap_menu_nav_key(key)) {
        /* 菜单打开时方向键/中央键/MENU/回放/删除专职于菜单导航与既有行为，
         * 即使被设为呼出键或配置了自定义动作也不接管（清掉可能残留的按下态）。 */
        state->down[key] = false;
        state->long_fired[key] = false;
        return false;
    }
    if (menu_visible && !zvp_key_remap_action_allowed_in_menu(short_act) &&
        !zvp_key_remap_action_allowed_in_menu(long_act)) {
        return false;
    }
    if (long_press_ms == 0u) long_press_ms = ZVP_C1_LONG_PRESS_MS;

    memset(out, 0, sizeof(*out));
    bool *down = &state->down[key];
    bool *fired = &state->long_fired[key];
    uint64_t *press_ms = &state->press_ms[key];

    if (is_press) {
        if (!*down) {
            *down = true;
            *fired = false;
            *press_ms = now_ms;
            out->consumed = true;
            return true;
        }
        if (combo_fn) {
            /* 组合键模式下按住 Fn 仅作修饰：不触发长按/回落短按，等待组合键或松手 */
            out->consumed = true;
            return true;
        }
        if (!*fired && (now_ms - *press_ms) >= long_press_ms) {
            *fired = true;
            if (zvp_ract_is_active(long_act)) {
                out->act_mask       = zvp_ract_plugin_mask(long_act);
                out->replay_keycode = stock_replay_keycode(cfg, long_act);
            } else if (zvp_ract_is_active(short_act)) {
                /* 长按未配置：按住跨阈值时等同短按功能，避免按住时没反应 */
                out->act_mask       = zvp_ract_plugin_mask(short_act);
                out->replay_keycode = stock_replay_keycode(cfg, short_act);
            }
            out->consumed = true;
            return true;
        }
        out->consumed = true;
        return true;
    }

    /* release */
    if (!*down) {
        return false;
    }
    bool was_fired = *fired;
    uint64_t held = now_ms - *press_ms;
    *down = false;
    *fired = false;
    out->consumed = true;

    if (was_fired) {
        /* 长按已在 press/tick 阶段触发过 */
        return true;
    }
    if (combo_fn) {
        /* 组合键模式下 Fn 松手（未触发组合键）：触发自定义短按，否则由调用方回放原 Fn */
        if (zvp_ract_is_active(short_act)) {
            out->act_mask       = zvp_ract_plugin_mask(short_act);
            out->replay_keycode = stock_replay_keycode(cfg, short_act);
        }
        return true;
    }
    if (held >= long_press_ms) {
        /* 松手时才刚过阈值：优先长按，未配置长按则回落短按（避免按住时无反应） */
        if (zvp_ract_is_active(long_act)) {
            out->act_mask       = zvp_ract_plugin_mask(long_act);
            out->replay_keycode = stock_replay_keycode(cfg, long_act);
        } else if (zvp_ract_is_active(short_act)) {
            out->act_mask       = zvp_ract_plugin_mask(short_act);
            out->replay_keycode = stock_replay_keycode(cfg, short_act);
        }
        return true;
    }
    /* 短按：仅菜单呼出键占用短按槽位或旧测试构造时生效；普通按键已取消短按自定义，
     * 未配置短按时回放原按键事件以恢复原厂短按行为 */
    if (zvp_ract_is_active(short_act)) {
        out->act_mask       = zvp_ract_plugin_mask(short_act);
        out->replay_keycode = stock_replay_keycode(cfg, short_act);
    } else {
        out->replay_original = true;
    }
    return true;
}

/* ---------------------------------------------------------------------------
 * 名称
 * ------------------------------------------------------------------------- */
/* 与 zvp_label_lang_t 对齐：EN=0, ZH=1, VI=2, JA=3, TH=4, ID=5 */
static const char *pick_lang(int lang, const char *zh, const char *en,
                             const char *vi, const char *ja, const char *th,
                             const char *id)
{
    switch (lang) {
    case 0: return en; /* ZVP_LABEL_EN */
    case 2: return vi;
    case 3: return ja;
    case 4: return th;
    case 5: return id;
    case 6: return zh; /* TW 动态标签暂回落简体中文 */
    case 1:
    default: return zh;
    }
}

const char *zvp_remap_key_label(zvp_remap_key_t key, int lang)
{
    if ((int)key < 0 || (int)key >= (int)ZVP_RK_COUNT) return "?";
    const zvp_rk_meta_t *m = &k_rk_meta[key];
    return pick_lang(lang, m->zh, m->en, m->vi, m->ja, m->th, m->id);
}

const char *zvp_stock_func_label(zvp_remap_stock_func_t func, int lang)
{
    switch (func) {
    case ZVP_RSF_ISO:             return pick_lang(lang,"ISO","ISO","ISO","ISO","ISO","ISO");
    case ZVP_RSF_WB:              return pick_lang(lang,"白平衡","White Balance","Cân bằng trắng","ホワイトバランス","ไวท์บาลานซ์","Keseimbangan Putih");
    case ZVP_RSF_AEL:             return pick_lang(lang,"AE 锁定","AEL","Khóa AE","AEロック","ล็อก AE","Kunci AE");
    case ZVP_RSF_AF_MF:           return pick_lang(lang,"AF·MF 切换","AF/MF","AF/MF","AF/MF切替","สลับ AF/MF","Alih AF/MF");
    case ZVP_RSF_EXP_COMP:        return pick_lang(lang,"曝光补偿","Exp Comp","Bù phơi sáng","露出補正","ชดเชยแสง","Komp. Eksposur");
    case ZVP_RSF_METERING:        return pick_lang(lang,"测光模式","Metering","Đo sáng","測光モード","การวัดแสง","Mode Metering");
    case ZVP_RSF_DRIVE:           return pick_lang(lang,"驱动模式","Drive","Chế độ chụp","ドライブ","โหมดขับเคลื่อน","Mode Drive");
    case ZVP_RSF_CREATIVE_STYLE:  return pick_lang(lang,"创意风格","Creative Style","Phong cách","クリエイティブ","สไตล์สร้างสรรค์","Gaya Kreatif");
    case ZVP_RSF_PICTURE_PROFILE: return pick_lang(lang,"图像配置","Picture Profile","Cấu hình ảnh","ピクチャプロファイル","โปรไฟล์ภาพ","Profil Gambar");
    case ZVP_RSF_FOCUS_MODE:      return pick_lang(lang,"对焦模式","Focus Mode","Chế độ lấy nét","フォーカスモード","โหมดโฟกัส","Mode Fokus");
    case ZVP_RSF_FOCUS_AREA:      return pick_lang(lang,"对焦区域","Focus Area","Vùng lấy nét","フォーカスエリア","พื้นที่โฟกัส","Area Fokus");
    case ZVP_RSF_PEAKING:         return pick_lang(lang,"峰值对焦","Peaking","Viền nét","ピーキング","พีคกิ้ง","Peaking");
    case ZVP_RSF_ZEBRA:           return pick_lang(lang,"斑马纹","Zebra","Sọc zebra","ゼブラ","ลายม้าลาย","Zebra");
    case ZVP_RSF_EXP_FOCUS:       return pick_lang(lang,"放大对焦","Focus Magnifier","Phóng đại","ピント拡大","ขยายโฟกัส","Perbesar Fokus");
    case ZVP_RSF_DISP:            return pick_lang(lang,"显示切换","DISP","DISP","表示切替","เปลี่ยนการแสดง","DISP");
    case ZVP_RSF_PLAY:            return pick_lang(lang,"回放","Playback","Phát lại","再生","เล่นย้อนกลับ","Putar");
    case ZVP_RSF_MENU:            return pick_lang(lang,"原厂菜单","Stock Menu","Menu gốc","純正メニュー","เมนูเดิม","Menu Asli");
    case ZVP_RSF_DELETE:          return pick_lang(lang,"删除","Delete","Xóa","削除","ลบ","Hapus");
    default:                      return "?";
    }
}

const char *zvp_plugin_func_label(zvp_remap_plugin_func_t func, int lang)
{
    switch (func) {
    case ZVP_RPF_TOGGLE_MENU:       return pick_lang(lang,"开关插件菜单","Toggle menu","Mở/tắt menu","メニュー切替","สลับเมนู","Alih Menu");
    case ZVP_RPF_LUT_DRAWER:        return pick_lang(lang,"滤镜抽屉","LUT drawer","Ngăn filter","LUTドロワー","ลิ้นชักฟิลเตอร์","Laci LUT");
    case ZVP_RPF_TOGGLE_PALETTE:    return pick_lang(lang,"调色盘","Palette","Bảng màu","パレット","พาเลตต์","Palet");
    case ZVP_RPF_SAFETY_SHUTTER:    return pick_lang(lang,"安全快门","Safety shutter","Shutter an toàn","セーフティシャッター","ชัตเตอร์ปลอดภัย","Rana Aman");
    case ZVP_RPF_POSE_GUIDE:        return pick_lang(lang,"姿势引导","Pose guide","Hướng dẫn tạo dáng","ポーズガイド","ไกด์ท่าโพส","Panduan Pose");
    case ZVP_RPF_TOGGLE_POSE_GUIDE: return pick_lang(lang,"开关姿势引导","Toggle pose","Bật/tắt pose","ポーズ切替","สลับไกด์ท่า","Alih Pose");
    case ZVP_RPF_MODE_DIAL:         return pick_lang(lang,"虚拟模式转盘","Virtual Mode Dial","Vòng xoay chế độ ảo","仮想モードダイヤル","แป้นหมุนโหมดเสมือน","Dial Mode Virtual");
    case ZVP_RPF_CLOSE_MENU:        return pick_lang(lang,"关闭菜单","Close menu","Đóng menu","メニュー閉じる","ปิดเมนู","Tutup Menu");
    default:                        return "?";
    }
}

const char *zvp_remap_combo_label(zvp_remap_combo_t combo, int lang)
{
    switch (combo) {
    case ZVP_COMBO_FN_W:  return pick_lang(lang,"Fn+拨杆 W","Fn+Lever W","Fn+Cần W","Fn+レバー W","Fn+ก้าน W","Fn+Tuas W");
    case ZVP_COMBO_FN_T:  return pick_lang(lang,"Fn+拨杆 T","Fn+Lever T","Fn+Cần T","Fn+レバー T","Fn+ก้าน T","Fn+Tuas T");
    case ZVP_COMBO_FN_C1: return pick_lang(lang,"Fn+C1","Fn+C1","Fn+C1","Fn+C1","Fn+C1","Fn+C1");
    case ZVP_COMBO_FN_REC:return pick_lang(lang,"Fn+录制键","Fn+REC","Fn+Nút quay","Fn+録画","Fn+ปุ่มบันทึก","Fn+Tombol Rekam");
    default:              return "?";
    }
}

const char *zvp_ract_label(uint16_t act, int lang)
{
    uint8_t kind = ZVP_RACT_KIND(act);
    uint8_t val  = ZVP_RACT_VAL(act);
    switch (kind) {
    case ZVP_RKIND_UNCHANGED: return pick_lang(lang,"原厂默认","Stock","Mặc định","純正既定","ค่าเดิม","Bawaan");
    case ZVP_RKIND_DISABLE:   return pick_lang(lang,"禁用","Disable","Tắt","無効","ปิด","Nonaktif");
    case ZVP_RKIND_STOCK_FUNC:return zvp_stock_func_label((zvp_remap_stock_func_t)val, lang);
    case ZVP_RKIND_PLUGIN:    return zvp_plugin_func_label((zvp_remap_plugin_func_t)val, lang);
    default:                  return "?";
    }
}
