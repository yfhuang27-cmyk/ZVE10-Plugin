#include "zvp_ui_internal.h"
#include "zvp_key_remap.h"

/* ============================================================================
 * 按键与 Fn 组合键二级子页（挂载在「操控」页内）
 *
 * 子页结构（均为 640x428 子页布局，顶部含返回按钮）：
 *   1. keys_box ：「实体按键与呼出键」列表
 *        第 0 行 = 插件菜单呼出键（点击进入呼出键选择页 hk_box）
 *        第 1..10 行 = ZV-E10 实体按键长按动作（点击进入动作网格 act_box）
 *   2. combo_box：「Fn 组合键联动」列表
 *        第 0 行 = Fn 联动总开关
 *        第 1..4 行 = Fn+拨杆 W / T、Fn+C1、Fn+录制键（点击进入动作网格 act_box）
 *   3. act_box  ：动作网格（2 列可滚动；选中后自动返回调用方列表）
 *   4. hk_box   ：插件菜单呼出键选择页（实体键 × 短按/长按；选中返回 keys_box）
 * ========================================================================== */

typedef enum {
    KM_SUB_HIDDEN = 0,
    KM_SUB_KEYS,
    KM_SUB_COMBO,
    KM_SUB_ACTION,
    KM_SUB_MENUHK
} km_sub_t;

#define KM_ACTION_MAX  64
#define KM_HK_MAX      (ZVP_RK_COUNT * 2)
#define KM_KEYS_ROWS   (1 + ZVP_RK_COUNT)
#define KM_COMBO_ROWS  (1 + ZVP_COMBO_COUNT)

typedef struct {
    km_sub_t submode;
    zvp_km_mode_t owner_mode;
    void (*on_exit)(zvp_ui_t *ui, zvp_km_mode_t mode);

    zvp_remap_key_t cur_key;
    uint8_t seg_target;       /* 0=短按 1=长按 */
    bool editing_combo;
    zvp_remap_combo_t cur_combo;

    /* 二级 1：实体按键与呼出键 */
    lv_obj_t *keys_box;
    lv_obj_t *keys_head;
    lv_obj_t *btn_keys_back;
    lv_obj_t *lbl_keys_hint;
    lv_obj_t *keys_list;
    lv_obj_t *key_row_btns[KM_KEYS_ROWS];
    lv_obj_t *key_row_vals[KM_KEYS_ROWS];
    int key_row_cnt;

    /* 二级 2：Fn 组合键联动 */
    lv_obj_t *combo_box;
    lv_obj_t *combo_head;
    lv_obj_t *btn_combo_back;
    lv_obj_t *lbl_combo_hint;
    lv_obj_t *combo_list;
    lv_obj_t *combo_row_btns[KM_COMBO_ROWS];
    lv_obj_t *combo_row_vals[KM_COMBO_ROWS];
    int combo_row_cnt;

    /* 三级：动作网格 */
    lv_obj_t *act_box;
    lv_obj_t *act_head;
    lv_obj_t *lbl_act_title;
    lv_obj_t *btn_act_back;
    lv_obj_t *lbl_act_hint;
    lv_obj_t *act_grid;
    lv_obj_t *act_btns[KM_ACTION_MAX];
    lv_obj_t *act_lbls[KM_ACTION_MAX];
    uint16_t act_values[KM_ACTION_MAX];
    int act_cnt;

    /* 三级：呼出键选择页 */
    lv_obj_t *hk_box;
    lv_obj_t *hk_head;
    lv_obj_t *btn_hk_back;
    lv_obj_t *lbl_hk_hint;
    lv_obj_t *hk_grid;
    lv_obj_t *hk_btns[KM_HK_MAX];
    lv_obj_t *hk_lbls[KM_HK_MAX];
    zvp_remap_key_t hk_keys[KM_HK_MAX];
    uint8_t hk_longs[KM_HK_MAX];
    int hk_cnt;
} km_ctx_t;

static km_ctx_t s_km;

static void show_box(lv_obj_t *target);
static void return_to_keys(zvp_ui_t *ui, int focus_row);
static void return_to_combo(zvp_ui_t *ui, int focus_row);
static void enter_action(zvp_ui_t *ui, uint8_t target);
static void enter_combo_action(zvp_ui_t *ui, zvp_remap_combo_t combo);
static void enter_menuhk(zvp_ui_t *ui);

/* ---- 数据访问 ---- */
/* 槽位锁定原因：0=可编辑 1=MENU 短按固定原厂菜单 2=被设为插件菜单呼出键占用 3=Fn 联动占用长按 */
static uint8_t slot_lock_reason(zvp_remap_key_t key, uint8_t target)
{
    if (key == ZVP_RK_MENU && target == 0u) return 1u;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt && rt->input.remap_cfg.combo_enabled != 0u &&
        key == ZVP_RK_FN && target == 1u) {
        return 3u;
    }
    if (rt && zvp_key_remap_slot_is_menu_hotkey(&rt->input.remap_cfg, key, target != 0u)) return 2u;
    return 0u;
}

static bool slot_locked(zvp_remap_key_t key, uint8_t target)
{
    return slot_lock_reason(key, target) != 0u;
}

static uint16_t current_act(zvp_remap_key_t key, uint8_t target)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return ZVP_RACT_DEFAULT;
    return target == 0u ? rt->input.remap_cfg.keys[key].short_act
                        : rt->input.remap_cfg.keys[key].long_act;
}

/* Fn 长按未自定义时的插件默认（沿用输入层 fn_long_mode：出厂默认=调色盘） */
static const char *fn_long_default_label(void)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    zvp_fn_long_mode_t m = rt ? rt->input.fn_long_mode : ZVP_FN_LONG_PALETTE;
    if (m == ZVP_FN_LONG_PALETTE) {
        return zvp_plugin_func_label(ZVP_RPF_TOGGLE_PALETTE, ZVP_RACT_LANG);
    }
    if (m == ZVP_FN_LONG_LUT) {
        return zvp_plugin_func_label(ZVP_RPF_LUT_DRAWER, ZVP_RACT_LANG);
    }
    return zvp_ract_label(ZVP_RACT_DEFAULT, ZVP_RACT_LANG);
}

static void format_slot_value(zvp_remap_key_t key, uint8_t target, char *buf, size_t cap)
{
    uint8_t r = slot_lock_reason(key, target);
    if (r == 2u) {
        snprintf(buf, cap, "%s",
                 ZVP_TR("插件菜单呼出键", "Menu Hotkey", "Phím menu", "メニュー呼出", "ปุ่มเปิดเมนู", "Tombol Menu", "外掛選單快捷鍵"));
    } else if (r == 1u) {
        snprintf(buf, cap, "%s", zvp_stock_func_label(ZVP_RSF_MENU, ZVP_RACT_LANG));
    } else if (r == 3u) {
        snprintf(buf, cap, "%s",
                 ZVP_TR("Fn 联动", "Fn Combo", "Fn liên kết", "Fn 連動", "Fn เชื่อมโยง", "Fn Kombinasi", "Fn 聯動"));
    } else {
        uint16_t act = current_act(key, target);
        if (act == ZVP_RACT_DEFAULT && key == ZVP_RK_FN && target == 1u) {
            snprintf(buf, cap, "%s", fn_long_default_label());
        } else {
            snprintf(buf, cap, "%s", zvp_ract_label(act, ZVP_RACT_LANG));
        }
    }
}

static void set_act(zvp_remap_key_t key, uint8_t target, uint16_t act)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (slot_locked(key, target)) return;
    if (target == 0u) rt->input.remap_cfg.keys[key].short_act = act;
    else              rt->input.remap_cfg.keys[key].long_act  = act;
    memset(&rt->input.remap_state, 0, sizeof(rt->input.remap_state));
    (void)zvp_runtime_sync_zoom_backup();
    zvp_runtime_save_prefs();
    zvp_logf("[keymap] key=%d target=%u act=0x%04x", (int)key, (unsigned)target, (unsigned)act);
}

static uint16_t current_combo_act(zvp_remap_combo_t combo)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return ZVP_RACT_DEFAULT;
    return zvp_key_remap_combo_act(&rt->input.remap_cfg, combo);
}

static void set_combo_act(zvp_remap_combo_t combo, uint16_t act)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_key_remap_set_combo_act(&rt->input.remap_cfg, combo, act);
    (void)zvp_runtime_sync_zoom_backup();
    zvp_runtime_save_prefs();
    zvp_logf("[keymap] combo=%d act=0x%04x", (int)combo, (unsigned)act);
}

void zvp_ui_keymap_toggle_combos(zvp_runtime_t *rt)
{
    if (!rt) return;
    bool enabled = (rt->input.remap_cfg.combo_enabled == 0u);
    zvp_key_remap_set_combos_enabled(&rt->input.remap_cfg, enabled);
    memset(&rt->input.remap_state, 0, sizeof(rt->input.remap_state));
    rt->input.combo_fn_held = false;
    rt->input.combo_fn_used = false;
    rt->input.combo_fn_press_ms = 0u;
    memset(rt->input.combo_key_fired, 0, sizeof(rt->input.combo_key_fired));
    memset(rt->input.combo_key_main_down, 0, sizeof(rt->input.combo_key_main_down));
    memset(rt->input.combo_key_aux_down, 0, sizeof(rt->input.combo_key_aux_down));
    (void)zvp_runtime_sync_zoom_backup();
    zvp_runtime_save_prefs();
    zvp_logf("[keymap] combos_enabled=%u", enabled ? 1u : 0u);
}

static void current_menu_hotkey(const zvp_runtime_t *rt, zvp_remap_key_t *key, bool *is_long)
{
    if (!rt) {
        *key = ZVP_RK_C1;
        *is_long = false;
        return;
    }
    if (rt->input.remap_cfg.menu_hotkey_key < (uint8_t)ZVP_RK_COUNT) {
        *key = (zvp_remap_key_t)rt->input.remap_cfg.menu_hotkey_key;
        *is_long = rt->input.remap_cfg.menu_hotkey_long != 0u;
    } else {
        *key = ZVP_RK_C1;
        *is_long = false;
    }
}

static void set_menu_hotkey(zvp_remap_key_t key, bool is_long)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_key_remap_set_menu_hotkey(&rt->input.remap_cfg, key, is_long);
    memset(&rt->input.remap_state, 0, sizeof(rt->input.remap_state));
    zvp_runtime_save_prefs();
    zvp_logf("[keymap] menu_hotkey key=%d long=%u", (int)key, is_long ? 1u : 0u);
}

void zvp_ui_keymap_format_summaries(const zvp_runtime_t *rt,
                                    char *keys_line1, size_t keys_line1_cap,
                                    char *keys_line2, size_t keys_line2_cap,
                                    char *combo_line, size_t combo_line_cap,
                                    bool *out_combo_en)
{
    zvp_remap_key_t hk = ZVP_RK_C1;
    bool hk_long = false;
    current_menu_hotkey(rt, &hk, &hk_long);
    if (keys_line1 && keys_line1_cap > 0u) {
        snprintf(keys_line1, keys_line1_cap, "%s %s·%s",
                 ZVP_TR("呼出:", "Menu:", "Menu:", "呼出:", "เมนู:", "Menu:", "呼出:"),
                 zvp_remap_key_label(hk, ZVP_RACT_LANG),
                 hk_long ? ZVP_TR("长按", "Long", "Dài", "長押", "ค้าง", "Tahan", "長按")
                         : ZVP_TR("短按", "Short", "Ngắn", "短押", "สั้น", "Singkat", "短按"));
    }
    int custom_cnt = 0;
    if (rt) {
        for (int i = 0; i < (int)ZVP_RK_COUNT; ++i) {
            uint16_t la = rt->input.remap_cfg.keys[i].long_act;
            if (la != ZVP_RACT_DEFAULT &&
                !zvp_key_remap_slot_is_menu_hotkey(&rt->input.remap_cfg, (zvp_remap_key_t)i, true)) {
                custom_cnt++;
            }
        }
    }
    if (keys_line2 && keys_line2_cap > 0u) {
        snprintf(keys_line2, keys_line2_cap,
                 ZVP_TR("已改 %d 键", "%d custom", "%d tùy chỉnh", "%d 個変更", "ปรับ %d ปุ่ม", "%d kustom", "已改 %d 鍵"),
                 custom_cnt);
    }
    int combo_cnt = 0;
    bool combo_en = rt && (rt->input.remap_cfg.combo_enabled != 0u);
    if (rt) {
        for (int i = 0; i < (int)ZVP_COMBO_COUNT; ++i) {
            if (rt->input.remap_cfg.combo_acts[i] != ZVP_RACT_DEFAULT) combo_cnt++;
        }
    }
    if (combo_line && combo_line_cap > 0u) {
        snprintf(combo_line, combo_line_cap,
                 ZVP_TR("已设 %d/%d 项", "%d/%d set", "%d/%d đặt", "%d/%d 設定", "ตั้ง %d/%d", "%d/%d diatur", "已設 %d/%d 項"),
                 combo_cnt, (int)ZVP_COMBO_COUNT);
    }
    if (out_combo_en) *out_combo_en = combo_en;
}

static void build_action_list(void)
{
    s_km.act_cnt = 0;
    s_km.act_values[s_km.act_cnt++] = ZVP_RACT_DEFAULT;
    s_km.act_values[s_km.act_cnt++] = zvp_ract_disable();
    for (int i = 0; i < (int)ZVP_RSF_COUNT && s_km.act_cnt < KM_ACTION_MAX; ++i) {
        if (zvp_ract_stock_supported((zvp_remap_stock_func_t)i)) {
            s_km.act_values[s_km.act_cnt++] = zvp_ract_stock((zvp_remap_stock_func_t)i);
        }
    }
    for (int i = 0; i < (int)ZVP_RPF_COUNT && s_km.act_cnt < KM_ACTION_MAX; ++i) {
        s_km.act_values[s_km.act_cnt++] = zvp_ract_plugin((zvp_remap_plugin_func_t)i);
    }
}

/* ---- 刷新 ---- */
static void hk_option_text(zvp_remap_key_t key, bool is_long, char *buf, size_t cap)
{
    snprintf(buf, cap, "%s · %s",
             zvp_remap_key_label(key, ZVP_RACT_LANG),
             is_long ? ZVP_TR("长按", "Long", "Dài", "長押", "กดค้าง", "Tahan", "長按")
                     : ZVP_TR("短按", "Short", "Ngắn", "短押", "กดสั้น", "Singkat", "短按"));
}

static void refresh_keys(const zvp_runtime_t *rt)
{
    if (!rt) return;
    zvp_remap_key_t hk;
    bool hk_long;
    current_menu_hotkey(rt, &hk, &hk_long);
    char buf[96];
    snprintf(buf, sizeof(buf), "%s · %s",
             zvp_remap_key_label(hk, ZVP_RACT_LANG),
             hk_long ? ZVP_TR("长按", "Long", "Dài", "長押", "กดค้าง", "Tahan", "長按")
                     : ZVP_TR("短按", "Short", "Ngắn", "短押", "กดสั้น", "Singkat", "短按"));
    if (s_km.key_row_vals[0]) {
        zvp_ui_set_label_if_changed(s_km.key_row_vals[0], buf);
    }
    if (s_km.lbl_keys_hint) {
        zvp_ui_set_label_if_changed(s_km.lbl_keys_hint, buf);
    }
    for (int i = 0; i < (int)ZVP_RK_COUNT; ++i) {
        int r = 1 + i;
        if (!s_km.key_row_vals[r]) continue;
        char v[64], line[128];
        format_slot_value((zvp_remap_key_t)i, 1u, v, sizeof(v));
        snprintf(line, sizeof(line), "%s: %s",
                 ZVP_TR("长按", "Long", "Dài", "長押", "กดค้าง", "Tahan", "長按"), v);
        zvp_ui_set_label_if_changed(s_km.key_row_vals[r], line);
    }
}

static void refresh_combo(const zvp_runtime_t *rt)
{
    if (!rt) return;
    bool en = (rt->input.remap_cfg.combo_enabled != 0u);
    const char *sw_txt = en ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON", "已開啟")
                            : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉");
    if (s_km.combo_row_vals[0]) {
        zvp_ui_set_label_if_changed(s_km.combo_row_vals[0], sw_txt);
        zvp_ui_set_text_color_if_changed(s_km.combo_row_vals[0],
                                         en ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_TEXT_SUB);
    }
    if (s_km.lbl_combo_hint) {
        zvp_ui_set_label_if_changed(s_km.lbl_combo_hint, sw_txt);
    }
    for (int i = 0; i < (int)ZVP_COMBO_COUNT; ++i) {
        int r = 1 + i;
        if (!s_km.combo_row_vals[r]) continue;
        char buf[128];
        if (!en) {
            snprintf(buf, sizeof(buf), "%s",
                     ZVP_TR("未开启", "Off", "Đang tắt", "無効", "ปิดอยู่", "Mati", "未開啟"));
        } else {
            uint16_t act = current_combo_act((zvp_remap_combo_t)i);
            snprintf(buf, sizeof(buf), "%s: %s",
                     ZVP_TR("动作", "Action", "Hành động", "動作", "การทำงาน", "Aksi", "動作"),
                     zvp_ract_label(act, ZVP_RACT_LANG));
        }
        zvp_ui_set_label_if_changed(s_km.combo_row_vals[r], buf);
        zvp_ui_set_text_color_if_changed(s_km.combo_row_vals[r],
                                         en ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB);
    }
}

static uint16_t current_editing_act(void)
{
    if (s_km.editing_combo) return current_combo_act(s_km.cur_combo);
    return current_act(s_km.cur_key, s_km.seg_target);
}

static void refresh_action(void)
{
    uint16_t cur = current_editing_act();
    for (int i = 0; i < s_km.act_cnt; ++i) {
        bool sel = (s_km.act_values[i] == cur);
        zvp_ui_set_m1_card_active(s_km.act_btns[i], sel);
        zvp_ui_set_text_color_if_changed(s_km.act_lbls[i],
                                         sel ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE);
    }
}

static void refresh_menuhk(const zvp_runtime_t *rt)
{
    zvp_remap_key_t hk;
    bool hk_long;
    current_menu_hotkey(rt, &hk, &hk_long);
    for (int i = 0; i < s_km.hk_cnt; ++i) {
        bool on = (s_km.hk_keys[i] == hk && (s_km.hk_longs[i] != 0u) == hk_long);
        zvp_ui_set_m1_card_active(s_km.hk_btns[i], on);
        zvp_ui_set_text_color_if_changed(s_km.hk_lbls[i],
                                         on ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE);
    }
}

/* ---- 切换 ---- */
static void show_box(lv_obj_t *target)
{
    lv_obj_t *boxes[] = { s_km.keys_box, s_km.combo_box, s_km.act_box, s_km.hk_box };
    for (int i = 0; i < 4; ++i) {
        if (!boxes[i]) continue;
        if (boxes[i] == target) lv_obj_clear_flag(boxes[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(boxes[i], LV_OBJ_FLAG_HIDDEN);
    }
}

static void exit_to_parent(zvp_ui_t *ui)
{
    zvp_km_mode_t m = s_km.owner_mode;
    s_km.submode = KM_SUB_HIDDEN;
    s_km.editing_combo = false;
    show_box(NULL);
    if (s_km.on_exit) {
        s_km.on_exit(ui, m);
    }
}

static void return_to_keys(zvp_ui_t *ui, int focus_row)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    s_km.submode = KM_SUB_KEYS;
    s_km.owner_mode = ZVP_KM_MODE_KEYS;
    s_km.editing_combo = false;
    show_box(s_km.keys_box);
    refresh_keys(rt);
    lv_obj_t *focus = (focus_row >= 0 && focus_row < s_km.key_row_cnt)
                          ? s_km.key_row_btns[focus_row]
                          : s_km.btn_keys_back;
    if (focus) zvp_ui_set_focus_obj(ui, focus);
}

static void return_to_combo(zvp_ui_t *ui, int focus_row)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    s_km.submode = KM_SUB_COMBO;
    s_km.owner_mode = ZVP_KM_MODE_COMBO;
    s_km.editing_combo = false;
    show_box(s_km.combo_box);
    refresh_combo(rt);
    lv_obj_t *focus = (focus_row >= 0 && focus_row < s_km.combo_row_cnt)
                          ? s_km.combo_row_btns[focus_row]
                          : s_km.btn_combo_back;
    if (focus) zvp_ui_set_focus_obj(ui, focus);
}

static void enter_action(zvp_ui_t *ui, uint8_t target)
{
    if (slot_locked(s_km.cur_key, target)) return;
    s_km.editing_combo = false;
    s_km.submode = KM_SUB_ACTION;
    s_km.seg_target = target;
    show_box(s_km.act_box);

    if (s_km.lbl_act_title) {
        char buf[96];
        snprintf(buf, sizeof(buf), "%s / %s",
                 zvp_remap_key_label(s_km.cur_key, ZVP_RACT_LANG),
                 ZVP_TR("长按", "Long", "Dài", "長押", "กดค้าง", "Tahan", "長按"));
        zvp_ui_set_label_if_changed(s_km.lbl_act_title, buf);
    }
    if (s_km.act_cnt > 0 && s_km.act_lbls[0]) {
        char dbuf[128];
        if (s_km.cur_key == ZVP_RK_FN && target == 1u) {
            snprintf(dbuf, sizeof(dbuf), "%s: %s",
                     ZVP_TR("插件默认", "Plugin default", "Mặc định plugin", "プラグイン既定", "ค่าเริ่มต้นปลั๊กอิน", "Bawaan plugin", "外掛預設"),
                     fn_long_default_label());
        } else {
            snprintf(dbuf, sizeof(dbuf), "%s", zvp_ract_label(ZVP_RACT_DEFAULT, ZVP_RACT_LANG));
        }
        zvp_ui_set_label_if_changed(s_km.act_lbls[0], dbuf);
    }
    refresh_action();

    uint16_t cur = current_act(s_km.cur_key, target);
    lv_obj_t *focus = NULL;
    for (int i = 0; i < s_km.act_cnt; ++i) {
        if (s_km.act_values[i] == cur) { focus = s_km.act_btns[i]; break; }
    }
    if (!focus && s_km.act_cnt > 0) focus = s_km.act_btns[0];
    if (focus) zvp_ui_set_focus_obj(ui, focus);
}

static void enter_combo_action(zvp_ui_t *ui, zvp_remap_combo_t combo)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || rt->input.remap_cfg.combo_enabled == 0u) return;
    s_km.editing_combo = true;
    s_km.cur_combo = combo;
    s_km.submode = KM_SUB_ACTION;
    show_box(s_km.act_box);

    if (s_km.lbl_act_title) {
        zvp_ui_set_label_if_changed(s_km.lbl_act_title,
                                    zvp_remap_combo_label(combo, ZVP_RACT_LANG));
    }
    if (s_km.act_cnt > 0 && s_km.act_lbls[0]) {
        zvp_ui_set_label_if_changed(s_km.act_lbls[0],
                                    zvp_ract_label(ZVP_RACT_DEFAULT, ZVP_RACT_LANG));
    }
    refresh_action();

    uint16_t cur = current_combo_act(combo);
    lv_obj_t *focus = NULL;
    for (int i = 0; i < s_km.act_cnt; ++i) {
        if (s_km.act_values[i] == cur) { focus = s_km.act_btns[i]; break; }
    }
    if (!focus && s_km.act_cnt > 0) focus = s_km.act_btns[0];
    if (focus) zvp_ui_set_focus_obj(ui, focus);
}

static void enter_menuhk(zvp_ui_t *ui)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    s_km.submode = KM_SUB_MENUHK;
    show_box(s_km.hk_box);
    refresh_menuhk(rt);
    zvp_remap_key_t hk;
    bool hk_long;
    current_menu_hotkey(rt, &hk, &hk_long);
    for (int i = 0; i < s_km.hk_cnt; ++i) {
        if (s_km.hk_keys[i] == hk && (s_km.hk_longs[i] != 0u) == hk_long) {
            zvp_ui_set_focus_obj(ui, s_km.hk_btns[i]);
            return;
        }
    }
    if (s_km.hk_cnt > 0) zvp_ui_set_focus_obj(ui, s_km.hk_btns[0]);
}

/* ---- 回调 ---- */
static void on_keys_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) exit_to_parent(&rt->ui);
}

static void on_combo_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) exit_to_parent(&rt->ui);
}

static void on_key_row_clicked(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_km.key_row_cnt) return;
    if (idx == 0) {
        enter_menuhk(&rt->ui);
    } else {
        s_km.cur_key = (zvp_remap_key_t)(idx - 1);
        enter_action(&rt->ui, 1u);
    }
}

static void on_combo_row_clicked(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_km.combo_row_cnt) return;
    if (idx == 0) {
        zvp_ui_keymap_toggle_combos(rt);
        refresh_combo(rt);
        zvp_ui_refresh(&rt->ui);
    } else {
        if (rt->input.remap_cfg.combo_enabled == 0u) return;
        enter_combo_action(&rt->ui, (zvp_remap_combo_t)(idx - 1));
    }
}

static void on_act_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (s_km.editing_combo) return_to_combo(&rt->ui, 1 + (int)s_km.cur_combo);
    else                    return_to_keys(&rt->ui, 1 + (int)s_km.cur_key);
}

static void on_act_click(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_km.act_cnt) return;
    if (s_km.editing_combo) {
        set_combo_act(s_km.cur_combo, s_km.act_values[idx]);
        return_to_combo(&rt->ui, 1 + (int)s_km.cur_combo);
    } else {
        set_act(s_km.cur_key, 1u, s_km.act_values[idx]);
        return_to_keys(&rt->ui, 1 + (int)s_km.cur_key);
    }
}

static void on_hk_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) return_to_keys(&rt->ui, 0);
}

static void on_hk_click(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_km.hk_cnt) return;
    if (rt->input.remap_cfg.combo_enabled != 0u &&
        s_km.hk_keys[idx] == ZVP_RK_FN && s_km.hk_longs[idx] != 0u) {
        return;
    }
    set_menu_hotkey(s_km.hk_keys[idx], s_km.hk_longs[idx] != 0u);
    return_to_keys(&rt->ui, 0);
}

/* ---- 构建辅助 ---- */
static lv_obj_t *make_subpage_box(lv_obj_t *parent)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_pos(box, 0, 0);
    lv_obj_set_size(box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(box, 0, 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_pad_all(box, 0, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(box, LV_OBJ_FLAG_HIDDEN);
    return box;
}

static lv_obj_t *make_scroll_grid(lv_obj_t *parent, int y, int h)
{
    lv_obj_t *grid = lv_obj_create(parent);
    lv_obj_set_pos(grid, 16, y);
    lv_obj_set_size(grid, 608, h);
    lv_obj_set_style_bg_opa(grid, 0, 0);
    lv_obj_set_style_border_width(grid, 0, 0);
    lv_obj_set_style_pad_all(grid, 0, 0);
    lv_obj_set_style_pad_row(grid, 8, 0);
    lv_obj_set_style_pad_column(grid, 10, 0);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    zvp_ui_style_scrollbar_3px(grid);
    lv_obj_add_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    return grid;
}

static lv_obj_t *make_scroll_list(lv_obj_t *parent, int y, int h)
{
    lv_obj_t *list = lv_obj_create(parent);
    lv_obj_set_pos(list, 0, y);
    lv_obj_set_size(list, ZVP_SCREEN_WIDTH, h);
    lv_obj_set_style_bg_opa(list, 0, 0);
    lv_obj_set_style_border_width(list, 0, 0);
    lv_obj_set_style_pad_all(list, 0, 0);
    zvp_ui_style_scrollbar_3px(list);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    return list;
}

/* ---- 对外接口 ---- */
void zvp_ui_keymap_subpage_build(zvp_ui_t *ui, lv_obj_t *parent,
                                 void (*on_exit)(zvp_ui_t *ui, zvp_km_mode_t mode))
{
    (void)ui;
    memset(&s_km, 0, sizeof(s_km));
    s_km.submode = KM_SUB_HIDDEN;
    s_km.on_exit = on_exit;

    /* 1. 实体按键与呼出键子页 */
    s_km.keys_box = make_subpage_box(parent);
    s_km.keys_head = zvp_ui_make_m1_subhead(
        s_km.keys_box,
        ZVP_TR("实体按键", "Key Assign", "Phím cứng", "ボタン割当", "ปุ่มกด", "Tombol Fisik", "實體按鍵"),
        on_keys_back_clicked, NULL,
        &s_km.btn_keys_back, &s_km.lbl_keys_hint);
    s_km.keys_list = make_scroll_list(s_km.keys_box, 62, 358);

    for (int r = 0; r < KM_KEYS_ROWS; ++r) {
        const char *name = (r == 0)
                               ? ZVP_TR("插件菜单呼出键", "Menu Hotkey", "Phím menu", "メニュー呼出", "ปุ่มเปิดเมนู", "Tombol Menu", "外掛選單快捷鍵")
                               : zvp_remap_key_label((zvp_remap_key_t)(r - 1), ZVP_RACT_LANG);
        lv_obj_t *row = lv_button_create(s_km.keys_list);
        lv_obj_set_pos(row, 16, 4 + r * 50);
        lv_obj_set_size(row, 608, 46);
        zvp_ui_style_m1_row(row);
        lv_obj_add_event_cb(row, on_key_row_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)r);

        lv_obj_t *la = zvp_ui_make_label(row, name, &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(la, 14, 11);
        lv_obj_set_width(la, 168);
        lv_label_set_long_mode(la, LV_LABEL_LONG_CLIP);

        lv_obj_t *lb = zvp_ui_make_label(row, "", &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
        lv_obj_set_pos(lb, 186, 11);
        lv_obj_set_width(lb, 404);
        lv_obj_set_style_text_align(lb, LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(lb, LV_LABEL_LONG_CLIP);

        s_km.key_row_btns[r] = row;
        s_km.key_row_vals[r] = lb;
        s_km.key_row_cnt++;
    }

    /* 2. Fn 组合键联动子页 */
    s_km.combo_box = make_subpage_box(parent);
    s_km.combo_head = zvp_ui_make_m1_subhead(
        s_km.combo_box,
        ZVP_TR("Fn 组合键", "Fn Combos", "Tổ hợp Fn", "Fn 連動", "ปุ่มร่วม Fn", "Kombinasi Fn", "Fn 組合鍵"),
        on_combo_back_clicked, NULL,
        &s_km.btn_combo_back, &s_km.lbl_combo_hint);
    s_km.combo_list = make_scroll_list(s_km.combo_box, 62, 358);

    for (int r = 0; r < KM_COMBO_ROWS; ++r) {
        const char *name = (r == 0)
                               ? ZVP_TR("Fn 联动", "Fn Combos", "Fn liên kết", "Fn 連動", "Fn เชื่อมโยง", "Fn Kombinasi", "Fn 聯動")
                               : zvp_remap_combo_label((zvp_remap_combo_t)(r - 1), ZVP_RACT_LANG);
        lv_obj_t *row = lv_button_create(s_km.combo_list);
        lv_obj_set_pos(row, 16, 8 + r * 58);
        lv_obj_set_size(row, 608, 52);
        zvp_ui_style_m1_row(row);
        lv_obj_add_event_cb(row, on_combo_row_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)r);

        lv_obj_t *la = zvp_ui_make_label(row, name, &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(la, 16, 13);
        lv_obj_set_width(la, 180);
        lv_label_set_long_mode(la, LV_LABEL_LONG_CLIP);

        lv_obj_t *lb = zvp_ui_make_label(row, "", &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
        lv_obj_set_pos(lb, 200, 15);
        lv_obj_set_width(lb, 390);
        lv_obj_set_style_text_align(lb, LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(lb, LV_LABEL_LONG_CLIP);

        s_km.combo_row_btns[r] = row;
        s_km.combo_row_vals[r] = lb;
        s_km.combo_row_cnt++;
    }

    /* 3. 动作网格三级页 */
    s_km.act_box = make_subpage_box(parent);
    s_km.act_head = zvp_ui_make_m1_subhead(s_km.act_box, "", on_act_back_clicked, NULL,
                                           &s_km.btn_act_back, &s_km.lbl_act_hint);
    s_km.lbl_act_title = lv_obj_get_child(s_km.act_head, 2);
    s_km.act_grid = make_scroll_grid(s_km.act_box, 66, 352);

    build_action_list();
    for (int i = 0; i < s_km.act_cnt; ++i) {
        lv_obj_t *b = lv_button_create(s_km.act_grid);
        lv_obj_set_size(b, 294, 46);
        zvp_ui_style_m1_row(b);
        lv_obj_add_event_cb(b, on_act_click, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_t *l = zvp_ui_make_label(b, zvp_ract_label(s_km.act_values[i], ZVP_RACT_LANG),
                                        &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 14, 0);
        lv_obj_set_width(l, 262);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        s_km.act_btns[i] = b;
        s_km.act_lbls[i] = l;
    }

    /* 4. 呼出键选择三级页 */
    s_km.hk_box = make_subpage_box(parent);
    s_km.hk_head = zvp_ui_make_m1_subhead(
        s_km.hk_box,
        ZVP_TR("插件菜单呼出键", "Menu Hotkey", "Phím menu", "メニュー呼出", "ปุ่มเปิดเมนู", "Tombol Menu", "外掛選單快捷鍵"),
        on_hk_back_clicked, NULL,
        &s_km.btn_hk_back, &s_km.lbl_hk_hint);
    s_km.hk_grid = make_scroll_grid(s_km.hk_box, 66, 352);

    s_km.hk_cnt = 0;
    for (int k = 0; k < (int)ZVP_RK_COUNT; ++k) {
        for (int lg = 0; lg < 2; ++lg) {
            if ((zvp_remap_key_t)k == ZVP_RK_MENU && lg == 0) continue;
            int i = s_km.hk_cnt;
            if (i >= KM_HK_MAX) break;
            char buf[96];
            hk_option_text((zvp_remap_key_t)k, lg != 0, buf, sizeof(buf));
            lv_obj_t *b = lv_button_create(s_km.hk_grid);
            lv_obj_set_size(b, 294, 46);
            zvp_ui_style_m1_row(b);
            lv_obj_add_event_cb(b, on_hk_click, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
            lv_obj_t *l = zvp_ui_make_label(b, buf, &zvp_font_zh18, ZVP_COLOR_WHITE);
            lv_obj_align(l, LV_ALIGN_LEFT_MID, 14, 0);
            lv_obj_set_width(l, 262);
            lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
            s_km.hk_btns[i] = b;
            s_km.hk_lbls[i] = l;
            s_km.hk_keys[i] = (zvp_remap_key_t)k;
            s_km.hk_longs[i] = (uint8_t)(lg != 0 ? 1u : 0u);
            s_km.hk_cnt++;
        }
    }
}

void zvp_ui_keymap_subpage_open(zvp_ui_t *ui, zvp_km_mode_t mode)
{
    if (mode == ZVP_KM_MODE_COMBO) {
        return_to_combo(ui, 0);
    } else {
        return_to_keys(ui, 0);
    }
}

void zvp_ui_keymap_subpage_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (s_km.submode == KM_SUB_KEYS) refresh_keys(rt);
    else if (s_km.submode == KM_SUB_COMBO) refresh_combo(rt);
    else if (s_km.submode == KM_SUB_MENUHK) refresh_menuhk(rt);
    else if (s_km.submode == KM_SUB_ACTION) refresh_action();
}

void zvp_ui_keymap_subpage_hide(void)
{
    s_km.submode = KM_SUB_HIDDEN;
    s_km.editing_combo = false;
    show_box(NULL);
}

void zvp_ui_keymap_subpage_reset(void)
{
    zvp_ui_keymap_subpage_hide();
}

bool zvp_ui_keymap_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    lv_obj_t *cur = ui->focused_obj;

    if (s_km.submode == KM_SUB_KEYS) {
        if (cur == s_km.btn_keys_back) {
            if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) exit_to_parent(ui);
            else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_RIGHT)) {
                if (s_km.key_row_cnt > 0) zvp_ui_set_focus_obj(ui, s_km.key_row_btns[0]);
            }
            return true;
        }
        for (int i = 0; i < s_km.key_row_cnt; ++i) {
            if (cur != s_km.key_row_btns[i]) continue;
            if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
                if (i == 0) zvp_ui_set_focus_obj(ui, s_km.btn_keys_back);
                else zvp_ui_set_focus_obj(ui, s_km.key_row_btns[i - 1]);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
                if (i + 1 < s_km.key_row_cnt) zvp_ui_set_focus_obj(ui, s_km.key_row_btns[i + 1]);
            } else if (act_mask & ZVP_ACT_NAV_LEFT) {
                exit_to_parent(ui);
            } else if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) {
                if (i == 0) enter_menuhk(ui);
                else {
                    s_km.cur_key = (zvp_remap_key_t)(i - 1);
                    enter_action(ui, 1u);
                }
            }
            return true;
        }
        return true;
    }

    if (s_km.submode == KM_SUB_COMBO) {
        if (cur == s_km.btn_combo_back) {
            if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) exit_to_parent(ui);
            else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_RIGHT)) {
                if (s_km.combo_row_cnt > 0) zvp_ui_set_focus_obj(ui, s_km.combo_row_btns[0]);
            }
            return true;
        }
        for (int i = 0; i < s_km.combo_row_cnt; ++i) {
            if (cur != s_km.combo_row_btns[i]) continue;
            if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
                if (i == 0) zvp_ui_set_focus_obj(ui, s_km.btn_combo_back);
                else zvp_ui_set_focus_obj(ui, s_km.combo_row_btns[i - 1]);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
                if (i + 1 < s_km.combo_row_cnt) zvp_ui_set_focus_obj(ui, s_km.combo_row_btns[i + 1]);
            } else if (act_mask & ZVP_ACT_NAV_LEFT) {
                exit_to_parent(ui);
            } else if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) {
                if (i == 0) {
                    zvp_ui_keymap_toggle_combos(rt);
                    refresh_combo(rt);
                    zvp_ui_refresh(ui);
                } else if (rt->input.remap_cfg.combo_enabled != 0u) {
                    enter_combo_action(ui, (zvp_remap_combo_t)(i - 1));
                }
            }
            return true;
        }
        return true;
    }

    if (s_km.submode == KM_SUB_ACTION) {
        if (cur == s_km.btn_act_back) {
            if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
                if (s_km.editing_combo) return_to_combo(ui, 1 + (int)s_km.cur_combo);
                else                    return_to_keys(ui, 1 + (int)s_km.cur_key);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_RIGHT)) {
                if (s_km.act_cnt > 0) zvp_ui_set_focus_obj(ui, s_km.act_btns[0]);
            }
            return true;
        }
        int cur_idx = -1;
        for (int i = 0; i < s_km.act_cnt; ++i) {
            if (cur == s_km.act_btns[i]) { cur_idx = i; break; }
        }
        if (cur_idx < 0) return true;
        if (act_mask & ZVP_ACT_NAV_ENTER) {
            if (s_km.editing_combo) {
                set_combo_act(s_km.cur_combo, s_km.act_values[cur_idx]);
                return_to_combo(ui, 1 + (int)s_km.cur_combo);
            } else {
                set_act(s_km.cur_key, 1u, s_km.act_values[cur_idx]);
                return_to_keys(ui, 1 + (int)s_km.cur_key);
            }
        } else if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
            if (cur_idx >= 2) zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx - 2]);
            else zvp_ui_set_focus_obj(ui, s_km.btn_act_back);
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
            if (cur_idx + 2 < s_km.act_cnt) zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx + 2]);
        } else if (act_mask & ZVP_ACT_NAV_LEFT) {
            if ((cur_idx % 2) == 1 && cur_idx > 0) zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx - 1]);
            else if (s_km.editing_combo) return_to_combo(ui, 1 + (int)s_km.cur_combo);
            else return_to_keys(ui, 1 + (int)s_km.cur_key);
        } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
            if ((cur_idx % 2) == 0 && cur_idx + 1 < s_km.act_cnt) {
                zvp_ui_set_focus_obj(ui, s_km.act_btns[cur_idx + 1]);
            }
        }
        return true;
    }

    if (s_km.submode == KM_SUB_MENUHK) {
        if (cur == s_km.btn_hk_back) {
            if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
                return_to_keys(ui, 0);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_RIGHT)) {
                if (s_km.hk_cnt > 0) zvp_ui_set_focus_obj(ui, s_km.hk_btns[0]);
            }
            return true;
        }
        int cur_idx = -1;
        for (int i = 0; i < s_km.hk_cnt; ++i) {
            if (cur == s_km.hk_btns[i]) { cur_idx = i; break; }
        }
        if (cur_idx < 0) return true;
        if (act_mask & ZVP_ACT_NAV_ENTER) {
            if (s_km.hk_keys[cur_idx] == ZVP_RK_FN && s_km.hk_longs[cur_idx] != 0u &&
                rt->input.remap_cfg.combo_enabled != 0u) {
                return true;
            }
            set_menu_hotkey(s_km.hk_keys[cur_idx], s_km.hk_longs[cur_idx] != 0u);
            return_to_keys(ui, 0);
        } else if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
            if (cur_idx >= 2) zvp_ui_set_focus_obj(ui, s_km.hk_btns[cur_idx - 2]);
            else zvp_ui_set_focus_obj(ui, s_km.btn_hk_back);
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
            if (cur_idx + 2 < s_km.hk_cnt) zvp_ui_set_focus_obj(ui, s_km.hk_btns[cur_idx + 2]);
        } else if (act_mask & ZVP_ACT_NAV_LEFT) {
            if ((cur_idx % 2) == 1 && cur_idx > 0) zvp_ui_set_focus_obj(ui, s_km.hk_btns[cur_idx - 1]);
            else return_to_keys(ui, 0);
        } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
            if ((cur_idx % 2) == 0 && cur_idx + 1 < s_km.hk_cnt) {
                zvp_ui_set_focus_obj(ui, s_km.hk_btns[cur_idx + 1]);
            }
        }
        return true;
    }

    return false;
}
