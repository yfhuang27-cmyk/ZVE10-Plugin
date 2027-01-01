#include "zvp_ui_internal.h"
#if ZVP_FEAT_NATIVE_TOUCH
#include "zvp_menu_touch.h"
#endif

/* ============================================================================
 * 「操控」一级页（合并原「操控」与「自定义按键」，顶栏回归 5 页签）
 *
 * 主页（640x372，一屏 2×3 对称 Bento 卡片）：
 *   上排 3 个入口卡：
 *     1. 实体按键（菜单呼出键 + 10 个实体键长按 -> keymap 二级页）
 *     2. Fn 组合键（徽章 + 开关按钮 + 设置联动 -> keymap 二级页）
 *     3. 变焦拨杆（W/T 摘要 -> 拨杆与转盘二级页，含拨盘转向 / 跳过 S&Q）
 *   下排 3 个直切开关卡：
 *     4. 左滑滤镜抽屉
 *     5. 右滑姿势引导
 *     6. 原厂菜单触控
 * ========================================================================== */

typedef enum {
    ZVP_CTRL_SUB_HOME = 0,
    ZVP_CTRL_SUB_LEVER,
    ZVP_CTRL_SUB_KEYMAP,
#if ZVP_FEAT_ZOOM_LEVER
    ZVP_CTRL_SUB_PICKER,
#endif
} zvp_ctrl_sub_t;

typedef enum {
    ZVP_CTRL_ROW_ZOOM_W = 0,
    ZVP_CTRL_ROW_ZOOM_T,
    ZVP_CTRL_ROW_DIAL_DIR,
    ZVP_CTRL_ROW_DIAL_CENTER,
    ZVP_CTRL_ROW_C1,
    ZVP_CTRL_ROW_FN_LONG,
    ZVP_CTRL_ROW_SKIP_SQ,
    ZVP_CTRL_ROW_DEL_KEY,
} zvp_ctrl_row_kind_t;

typedef struct zvp_ctrl_ui_ctx {
    zvp_ctrl_sub_t submode;
    lv_obj_t      *home_box;

    /* 主页上排 3 入口卡 */
    lv_obj_t *card_keys;
    lv_obj_t *lbl_keys_line1;
    lv_obj_t *lbl_keys_line2;
    lv_obj_t *btn_keys_cfg;

    lv_obj_t *card_combo;
    lv_obj_t *badge_combo;
    lv_obj_t *lbl_combo_badge;
    lv_obj_t *lbl_combo_desc;
    lv_obj_t *btn_combo_toggle;
    lv_obj_t *lbl_combo_toggle;
    lv_obj_t *btn_combo_cfg;

    lv_obj_t *card_lever;
    lv_obj_t *lbl_lever_line1;
    lv_obj_t *lbl_lever_line2;
    lv_obj_t *btn_lever_cfg;

    /* 主页下排开关卡（最多 4 卡：左滑滤镜 / 右滑姿势 / 菜单触控 / 跳过 S&Q） */
    lv_obj_t *bot_cards[4];
    int       bot_cnt;

#if ZVP_FEAT_LUT
    lv_obj_t *card_edge;
    lv_obj_t *badge_edge;
    lv_obj_t *lbl_edge_badge;
#endif
#if ZVP_FEAT_POSE_GUIDE
    lv_obj_t *card_pose_edge;
    lv_obj_t *badge_pose_edge;
    lv_obj_t *lbl_pose_edge_badge;
#endif
#if ZVP_FEAT_NATIVE_TOUCH
    lv_obj_t *card_mtouch;
    lv_obj_t *badge_mtouch;
    lv_obj_t *lbl_mtouch_badge;
    lv_obj_t *lbl_mtouch_desc;
#endif
    lv_obj_t *card_skip_sq;
    lv_obj_t *badge_skip_sq;
    lv_obj_t *lbl_skip_sq_badge;
    lv_obj_t *lbl_skip_sq_desc;

    /* 二级子页：变焦拨杆与快捷键（2 列 × 4 行，找回全部经典快捷键） */
    lv_obj_t           *sub_lever;
    lv_obj_t           *btn_lever_back;
    lv_obj_t           *lbl_lever_hint;
    lv_obj_t           *row_btns[8];
    lv_obj_t           *row_vals[8];
    zvp_ctrl_row_kind_t row_kinds[8];
    int                 row_cnt;

#if ZVP_FEAT_ZOOM_LEVER
    /* 三级子页：多功能选择器（W/T 拨杆、Fn 长按、模式键 S&Q、DEL 删除键） */
    lv_obj_t *sub_picker;
    lv_obj_t *btn_pk_back;
    lv_obj_t *lbl_pk_title;
    lv_obj_t *lbl_pk_info;
    lv_obj_t *pk_grid;
    lv_obj_t *btn_pk_focus_speed;
    lv_obj_t *lbl_pk_focus_speed;
    lv_obj_t *pk_btns[ZVP_ZOOM_FUNC_COUNT];
    uint8_t   pk_order[ZVP_ZOOM_FUNC_COUNT];
    uint8_t   pk_order_cnt;
    uint8_t   pk_target; /* 0: W 端, 1: T 端, 2: Fn 长按, 3: 模式键 S&Q, 4: DEL 删除键 */
#endif
} zvp_ctrl_ui_ctx_t;

static zvp_ctrl_ui_ctx_t s_ctrl;

#if ZVP_FEAT_ZOOM_LEVER
static bool zoom_func_visible(zvp_zoom_func_t func)
{
#if !ZVP_FEAT_SAFETY_SHUTTER
    if (func == ZVP_ZOOM_FUNC_SAFETY_SHUTTER) return false;
#endif
#if !ZVP_FEAT_LUT
    if (func == ZVP_ZOOM_FUNC_LUT_DRAWER) return false;
#endif
#if !ZVP_FEAT_POSE_GUIDE
    if (func == ZVP_ZOOM_FUNC_POSE_GUIDE) return false;
#endif
#if !ZVP_FEAT_REC_LOCK
    if (func == ZVP_ZOOM_FUNC_AWB_LOCK) return false;
#endif
#if !ZVP_FEAT_COLOR_CAL
    if (func == ZVP_ZOOM_FUNC_FALSE_COLOR) return false;
#endif
#if !ZVP_FEAT_FILE_SHARE
    if (func == ZVP_ZOOM_FUNC_FILE_SHARE) return false;
#endif
    return zvp_zoom_func_selectable(func);
}

static const char *zoom_func_ui_label(zvp_zoom_func_t func)
{
    return zvp_zoom_func_label(func, ZVP_TR(ZVP_LABEL_ZH, ZVP_LABEL_EN, ZVP_LABEL_VI, ZVP_LABEL_JA, ZVP_LABEL_TH, ZVP_LABEL_ID, ZVP_LABEL_TW));
}

static const char *zoom_focus_speed_ui_label(uint8_t speed)
{
    return zvp_zoom_focus_speed_label(speed, ZVP_TR(ZVP_LABEL_ZH, ZVP_LABEL_EN, ZVP_LABEL_VI, ZVP_LABEL_JA, ZVP_LABEL_TH, ZVP_LABEL_ID, ZVP_LABEL_TW));
}
static void picker_rebuild_for_target(uint8_t target);
#endif

static const char *fn_long_ui_label(zvp_fn_long_mode_t m)
{
    switch (m) {
    case ZVP_FN_LONG_LUT:        return ZVP_TR("滤镜抽屉", "Filters", "Bộ lọc", "フィルタ", "ฟิลเตอร์", "Filter", "濾鏡抽屜");
    case ZVP_FN_LONG_PALETTE:    return ZVP_TR("调色盘", "Color Pad", "Bảng màu", "パレット", "พาเลตต์", "Palet", "調色盤");
    case ZVP_FN_LONG_FILE_SHARE: return ZVP_TR("文件共享", "File Share", "Chia sẻ Wi-Fi", "ファイル共有", "แชร์ไฟล์", "Berbagi File", "檔案共享");
    case ZVP_FN_LONG_POSE_GUIDE: return ZVP_TR("姿势引导", "Pose Guide", "Dáng", "ポーズ", "ท่าโพส", "Pose", "姿勢引導");
    case ZVP_FN_LONG_SAFETY:     return ZVP_TR("安全快门", "Safety Shutter", "Chớp an toàn", "安全シャッター", "ชัตเตอร์ปลอดภัย", "Rana Aman", "安全快門");
    case ZVP_FN_LONG_AWB_LOCK:   return ZVP_TR("AWB 锁定", "AWB Lock", "Khóa AWB", "AWBロック", "ล็อก AWB", "Kunci AWB", "AWB 鎖定");
    default:                     return ZVP_TR("原厂 Fn", "Stock Fn", "Fn gốc", "純正 Fn", "Fn เดิม", "Fn Asli", "原廠 Fn");
    }
}

static const char *sq_action_ui_label(zvp_sq_action_t a)
{
    switch (a) {
    case ZVP_SQ_ACTION_SKIP:       return ZVP_TR("跳过 S&Q (拍↔录)", "Skip S&Q (S↔M)", "Bỏ S&Q", "S&Qスキップ", "ข้าม S&Q", "Lewati S&Q", "跳過 S&Q");
    case ZVP_SQ_ACTION_FILE_SHARE: return ZVP_TR("长按 -> 文件共享", "Hold -> File Share", "Giữ -> Chia sẻ", "長押 -> 共有", "ค้าง -> แชร์ไฟล์", "Tahan -> Share", "長按 -> 檔案共享");
    case ZVP_SQ_ACTION_LUT_DRAWER: return ZVP_TR("长按 -> 滤镜抽屉", "Hold -> Filters", "Giữ -> Bộ lọc", "長押 -> フィルタ", "ค้าง -> ฟิลเตอร์", "Tahan -> Filter", "長按 -> 濾鏡抽屜");
    case ZVP_SQ_ACTION_PALETTE:    return ZVP_TR("长按 -> 调色盘", "Hold -> Color Pad", "Giữ -> Bảng màu", "長押 -> パレット", "ค้าง -> พาเลตต์", "Tahan -> Palet", "長按 -> 調色盤");
    case ZVP_SQ_ACTION_POSE_GUIDE: return ZVP_TR("长按 -> 姿势引导", "Hold -> Pose Guide", "Giữ -> Dáng", "長押 -> ポーズ", "ค้าง -> ท่าโพส", "Tahan -> Pose", "長按 -> 姿勢引導");
    case ZVP_SQ_ACTION_SAFETY:     return ZVP_TR("长按 -> 安全快门", "Hold -> Safety", "Giữ -> An toàn", "長押 -> 安全", "ค้าง -> ปลอดภัย", "Tahan -> Aman", "長按 -> 安全快門");
    case ZVP_SQ_ACTION_AWB_LOCK:   return ZVP_TR("长按 -> AWB锁定", "Hold -> AWB Lock", "Giữ -> AWB", "長押 -> AWB", "ค้าง -> AWB", "Tahan -> AWB", "長按 -> AWB鎖定");
    default:                       return ZVP_TR("原厂三档 (含S&Q)", "Stock 3-Way (S&Q)", "Gốc 3 chế độ", "純正3モード", "3 โหมดเดิม", "3-Mode Asli", "原廠三檔");
    }
}

static const char *del_action_ui_label(zvp_sq_action_t a)
{
    switch (a) {
    case ZVP_SQ_ACTION_FILE_SHARE: return ZVP_TR("短按 -> 文件共享", "Tap -> File Share", "Nhấn -> Chia sẻ", "短押 -> 共有", "กด -> แชร์ไฟล์", "Tekan -> Share", "短按 -> 檔案共享");
    case ZVP_SQ_ACTION_LUT_DRAWER: return ZVP_TR("短按 -> 滤镜抽屉", "Tap -> Filters", "Nhấn -> Bộ lọc", "短押 -> フィルタ", "กด -> ฟิลเตอร์", "Tekan -> Filter", "短按 -> 濾鏡抽屜");
    case ZVP_SQ_ACTION_PALETTE:    return ZVP_TR("短按 -> 调色盘", "Tap -> Color Pad", "Nhấn -> Bảng màu", "短押 -> パレット", "กด -> พาเลตต์", "Tekan -> Palet", "短按 -> 調色盤");
    case ZVP_SQ_ACTION_POSE_GUIDE: return ZVP_TR("短按 -> 姿势引导", "Tap -> Pose Guide", "Nhấn -> Dáng", "短押 -> ポーズ", "กด -> ท่าโพส", "Tekan -> Pose", "短按 -> 姿勢引導");
    case ZVP_SQ_ACTION_SAFETY:     return ZVP_TR("短按 -> 安全快门", "Tap -> Safety", "Nhấn -> An toàn", "短押 -> 安全", "กด -> ปลอดภัย", "Tekan -> Aman", "短按 -> 安全快門");
    case ZVP_SQ_ACTION_AWB_LOCK:   return ZVP_TR("短按 -> AWB锁定", "Tap -> AWB Lock", "Nhấn -> AWB", "短押 -> AWB", "กด -> AWB", "Tekan -> AWB", "短按 -> AWB鎖定");
    default:                       return ZVP_TR("原厂默认", "Stock Default", "Mặc định gốc", "純正標準", "ค่าเดิมกล้อง", "Bawaan Asli", "原廠預設");
    }
}

/* ---- 子页切换 ---- */
static void ctrl_return_home(zvp_ui_t *ui, lv_obj_t *focus_target)
{
    s_ctrl.submode = ZVP_CTRL_SUB_HOME;
    zvp_ui_keymap_subpage_hide();
    if (s_ctrl.sub_lever) lv_obj_add_flag(s_ctrl.sub_lever, LV_OBJ_FLAG_HIDDEN);
#if ZVP_FEAT_ZOOM_LEVER
    if (s_ctrl.sub_picker) lv_obj_add_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_HIDDEN);
#endif
    if (s_ctrl.home_box) lv_obj_clear_flag(s_ctrl.home_box, LV_OBJ_FLAG_HIDDEN);
    zvp_ui_shell_set_submode(ui, false);
    zvp_ui_refresh(ui);
    if (focus_target) {
        zvp_ui_set_focus_obj(ui, focus_target);
    } else if (s_ctrl.btn_keys_cfg) {
        zvp_ui_set_focus_obj(ui, s_ctrl.btn_keys_cfg);
    }
}

static void on_keymap_exit(zvp_ui_t *ui, zvp_km_mode_t mode)
{
    lv_obj_t *focus = (mode == ZVP_KM_MODE_COMBO) ? s_ctrl.btn_combo_cfg : s_ctrl.btn_keys_cfg;
    ctrl_return_home(ui, focus);
}

static void ctrl_enter_keymap(zvp_ui_t *ui, zvp_km_mode_t mode)
{
    s_ctrl.submode = ZVP_CTRL_SUB_KEYMAP;
    if (s_ctrl.home_box) lv_obj_add_flag(s_ctrl.home_box, LV_OBJ_FLAG_HIDDEN);
    if (s_ctrl.sub_lever) lv_obj_add_flag(s_ctrl.sub_lever, LV_OBJ_FLAG_HIDDEN);
#if ZVP_FEAT_ZOOM_LEVER
    if (s_ctrl.sub_picker) lv_obj_add_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_HIDDEN);
#endif
    zvp_ui_shell_set_submode(ui, true);
    zvp_ui_keymap_subpage_open(ui, mode);
}

static void ctrl_enter_lever(zvp_ui_t *ui)
{
    s_ctrl.submode = ZVP_CTRL_SUB_LEVER;
    zvp_ui_keymap_subpage_hide();
    if (s_ctrl.home_box) lv_obj_add_flag(s_ctrl.home_box, LV_OBJ_FLAG_HIDDEN);
#if ZVP_FEAT_ZOOM_LEVER
    if (s_ctrl.sub_picker) lv_obj_add_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_HIDDEN);
#endif
    if (s_ctrl.sub_lever) lv_obj_clear_flag(s_ctrl.sub_lever, LV_OBJ_FLAG_HIDDEN);
    zvp_ui_shell_set_submode(ui, true);
    zvp_ui_refresh(ui);
    if (s_ctrl.row_cnt > 0 && s_ctrl.row_btns[0]) {
        zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[0]);
    } else if (s_ctrl.btn_lever_back) {
        zvp_ui_set_focus_obj(ui, s_ctrl.btn_lever_back);
    }
}

#if ZVP_FEAT_ZOOM_LEVER
static void ctrl_enter_picker(zvp_ui_t *ui, uint8_t target)
{
    s_ctrl.submode = ZVP_CTRL_SUB_PICKER;
    s_ctrl.pk_target = target;
    if (s_ctrl.home_box) lv_obj_add_flag(s_ctrl.home_box, LV_OBJ_FLAG_HIDDEN);
    if (s_ctrl.sub_lever) lv_obj_add_flag(s_ctrl.sub_lever, LV_OBJ_FLAG_HIDDEN);
    if (s_ctrl.sub_picker) lv_obj_clear_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_HIDDEN);

    if (s_ctrl.lbl_pk_title) {
        const char *ttl = (target == 0u) ? ZVP_TR("变焦拨杆 W 端", "Zoom Lever W", "Cần zoom W", "ズームレバー W側", "ก้านซูมฝั่ง W", "Tuas Zoom W", "變焦撥杆 W 端")
                        : (target == 1u) ? ZVP_TR("变焦拨杆 T 端", "Zoom Lever T", "Cần zoom T", "ズームレバー T側", "ก้านซูมฝั่ง T", "Tuas Zoom T", "變焦撥杆 T 端")
                        : (target == 2u) ? ZVP_TR("Fn 键长按自定义", "Fn Long Press", "Giữ phím Fn", "Fn 長押し割当", "กด Fn ค้าง", "Tahan Tombol Fn", "Fn 鍵長按自訂")
                        : (target == 3u) ? ZVP_TR("模式键 / S&Q 自定义", "Mode / S&Q Key", "Phím Mode / S&Q", "モード/S&Q 割当", "ปุ่ม Mode / S&Q", "Tombol Mode / S&Q", "模式鍵 / S&Q 自訂")
                                         : ZVP_TR("删除键 (DEL) 自定义", "Delete (DEL) Key", "Phím Xóa (DEL)", "削除キー (DEL)", "ปุ่มลบ (DEL)", "Tombol Hapus (DEL)", "刪除鍵 (DEL) 自訂");
        zvp_ui_set_label_if_changed(s_ctrl.lbl_pk_title, ttl);
    }

    picker_rebuild_for_target(target);
    if (s_ctrl.btn_pk_focus_speed) {
        zvp_ui_set_hidden_if_changed(s_ctrl.btn_pk_focus_speed, target >= 2u);
    }
    if (s_ctrl.pk_grid) {
        lv_obj_set_size(s_ctrl.pk_grid, 608, (target >= 2u) ? 330 : 284);
    }

    zvp_ui_shell_set_submode(ui, true);
    zvp_ui_refresh(ui);

    zvp_runtime_t *rt = zvp_runtime_get();
    uint32_t fidx = 0u;
    if (rt) {
        if (target == 0u) {
            fidx = zoom_func_visible(rt->input.zoom_w_func) ? (uint32_t)rt->input.zoom_w_func : 0u;
        } else if (target == 1u) {
            fidx = zoom_func_visible(rt->input.zoom_t_func) ? (uint32_t)rt->input.zoom_t_func : 0u;
        } else if (target == 2u) {
            fidx = (uint32_t)rt->input.fn_long_mode;
        } else if (target == 3u) {
            fidx = (uint32_t)rt->input.sq_action;
        } else {
            fidx = (uint32_t)rt->input.del_action;
        }
    }
    if (fidx < ZVP_ZOOM_FUNC_COUNT && s_ctrl.pk_btns[fidx]) {
        zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[fidx]);
    } else if (s_ctrl.pk_order_cnt > 0u && s_ctrl.pk_btns[s_ctrl.pk_order[0]]) {
        zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[s_ctrl.pk_order[0]]);
    } else if (s_ctrl.btn_pk_back) {
        zvp_ui_set_focus_obj(ui, s_ctrl.btn_pk_back);
    }
}

static void ctrl_exit_picker(zvp_ui_t *ui)
{
    uint8_t tgt = s_ctrl.pk_target;
    s_ctrl.submode = ZVP_CTRL_SUB_LEVER;
    if (s_ctrl.sub_picker) lv_obj_add_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_HIDDEN);
    if (s_ctrl.sub_lever) lv_obj_clear_flag(s_ctrl.sub_lever, LV_OBJ_FLAG_HIDDEN);
    zvp_ui_shell_set_submode(ui, true);
    zvp_ui_refresh(ui);
    zvp_ctrl_row_kind_t want = (tgt == 0u) ? ZVP_CTRL_ROW_ZOOM_W
                             : (tgt == 1u) ? ZVP_CTRL_ROW_ZOOM_T
                             : (tgt == 2u) ? ZVP_CTRL_ROW_FN_LONG
                             : (tgt == 3u) ? ZVP_CTRL_ROW_SKIP_SQ
                                           : ZVP_CTRL_ROW_DEL_KEY;
    for (int i = 0; i < s_ctrl.row_cnt; ++i) {
        if (s_ctrl.row_kinds[i] == want) {
            zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[i]);
            return;
        }
    }
    if (s_ctrl.row_cnt > 0) zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[0]);
}
#endif

/* ---- 业务触发 ---- */
static void trigger_skip_sq_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    bool next = !rt->input.skip_sq_enabled;
    zvp_input_set_skip_sq_enabled(&rt->input, next);
    zvp_runtime_save_prefs();
    zvp_logf("ui skip_sq(%s) -> %d", src ? src : "?", next ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}

#if ZVP_FEAT_LUT
static void trigger_edge_swipe_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    bool next = !rt->input.edge_swipe_enabled;
    zvp_input_set_edge_swipe_enabled(&rt->input, next);
    zvp_runtime_save_prefs();
    zvp_logf("ui edge_swipe(%s) -> %d", src ? src : "?", next ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}
#endif

#if ZVP_FEAT_POSE_GUIDE
static void trigger_pose_edge_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    bool next = !rt->input.pose_edge_swipe_enabled;
    zvp_input_set_pose_edge_swipe_enabled(&rt->input, next);
    zvp_runtime_save_prefs();
    zvp_logf("ui pose_edge_swipe(%s) -> %d", src ? src : "?", next ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}
#endif

#if ZVP_FEAT_NATIVE_TOUCH
static void trigger_native_touch_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    bool next = !rt->native_menu_touch_enabled;
    rt->native_menu_touch_enabled = next;
    if (next) {
        zvp_menu_touch_stats_t st;
        zvp_menu_touch_get_stats(&st);
        if (!st.hooks_installed) {
            zvp_menu_touch_ops_t mops;
            if (zvp_bridge_init_menu_touch_ops(&mops) == 0) {
                (void)zvp_menu_touch_init(&mops);
            }
        }
    }
    zvp_menu_touch_set_enabled(next);
    zvp_runtime_save_prefs();
    zvp_logf("ui native_touch(%s) -> %d", src ? src : "?", next ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}
#endif

#if ZVP_FEAT_ZOOM_LEVER
static void toggle_dial_option(zvp_runtime_t *rt, int which)
{
    if (!rt) return;
    if (which == 0) {
        rt->input.dial_reverse = !rt->input.dial_reverse;
    } else if (rt->input.dial_center_enabled || zvp_bridge_center_replay_available()) {
        rt->input.dial_center_enabled = !rt->input.dial_center_enabled;
    } else {
        return;
    }
    zvp_runtime_save_prefs();
    zvp_ui_refresh(&rt->ui);
}
#endif

static void trigger_c1_mode_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    bool cur_long = zvp_key_remap_slot_is_menu_hotkey(&rt->input.remap_cfg, ZVP_RK_C1, true) ||
                    (rt->input.c1_mode == ZVP_C1_MODE_LONG_PRESS &&
                     !zvp_key_remap_slot_is_menu_hotkey(&rt->input.remap_cfg, ZVP_RK_C1, false));
    bool next_long = !cur_long;
    zvp_c1_mode_t next = next_long ? ZVP_C1_MODE_LONG_PRESS : ZVP_C1_MODE_SHORT_EXCLUSIVE;
    zvp_input_set_c1_mode(&rt->input, next);
    zvp_key_remap_set_menu_hotkey(&rt->input.remap_cfg, ZVP_RK_C1, next_long);
    zvp_runtime_save_prefs();
    zvp_logf("ui c1_mode(%s) -> %d (long=%d)", src ? src : "?", (int)next, next_long ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}

static void trigger_row_kind(zvp_ui_t *ui, zvp_runtime_t *rt, zvp_ctrl_row_kind_t kind, const char *src)
{
    if (!rt) return;
    switch (kind) {
#if ZVP_FEAT_ZOOM_LEVER
    case ZVP_CTRL_ROW_ZOOM_W:
        ctrl_enter_picker(ui, 0u);
        break;
    case ZVP_CTRL_ROW_ZOOM_T:
        ctrl_enter_picker(ui, 1u);
        break;
    case ZVP_CTRL_ROW_DIAL_DIR:
        toggle_dial_option(rt, 0);
        break;
    case ZVP_CTRL_ROW_DIAL_CENTER:
        toggle_dial_option(rt, 1);
        break;
    case ZVP_CTRL_ROW_C1:
        trigger_c1_mode_toggle(rt, src);
        break;
    case ZVP_CTRL_ROW_FN_LONG:
        ctrl_enter_picker(ui, 2u);
        break;
    case ZVP_CTRL_ROW_SKIP_SQ:
        ctrl_enter_picker(ui, 3u);
        break;
    case ZVP_CTRL_ROW_DEL_KEY:
        ctrl_enter_picker(ui, 4u);
        break;
#else
    (void)ui;
    (void)src;
#endif
    default:
        break;
    }
}

/* ---- 触控回调 ---- */
static void on_keys_cfg_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) ctrl_enter_keymap(&rt->ui, ZVP_KM_MODE_KEYS);
}

static void on_combo_toggle_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_ctrl.btn_combo_toggle);
    zvp_ui_keymap_toggle_combos(rt);
    zvp_ui_refresh(&rt->ui);
}

static void on_combo_cfg_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) ctrl_enter_keymap(&rt->ui, ZVP_KM_MODE_COMBO);
}

#if ZVP_FEAT_ZOOM_LEVER
static void on_lever_cfg_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) ctrl_enter_lever(&rt->ui);
}
#endif

static void on_lever_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) ctrl_return_home(&rt->ui, s_ctrl.btn_lever_cfg);
}

#if ZVP_FEAT_ZOOM_LEVER
static void on_ctrl_row_clicked(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_ctrl.row_cnt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_ctrl.row_btns[idx]);
    trigger_row_kind(&rt->ui, rt, s_ctrl.row_kinds[idx], "touch");
}
#endif

#if ZVP_FEAT_LUT
static void on_edge_card_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_ctrl.card_edge);
    trigger_edge_swipe_toggle(rt, "touch");
}
#endif

#if ZVP_FEAT_POSE_GUIDE
static void on_pose_edge_card_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_ctrl.card_pose_edge);
    trigger_pose_edge_toggle(rt, "touch");
}
#endif

#if ZVP_FEAT_NATIVE_TOUCH
static void on_mtouch_card_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_ctrl.card_mtouch);
    trigger_native_touch_toggle(rt, "touch");
}
#endif

static void on_skip_sq_card_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_ctrl.card_skip_sq);
    trigger_skip_sq_toggle(rt, "touch");
}

#if ZVP_FEAT_ZOOM_LEVER
static void on_pk_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) ctrl_exit_picker(&rt->ui);
}

static void select_pk_item(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t fidx)
{
    if (!rt || fidx >= ZVP_ZOOM_FUNC_COUNT) return;
    if (s_ctrl.pk_target == 2u) {
        zvp_input_set_fn_long_mode(&rt->input, (zvp_fn_long_mode_t)fidx);
        zvp_runtime_save_prefs();
        zvp_logf("ui fn_long(picker) -> %d", (int)rt->input.fn_long_mode);
        ctrl_exit_picker(ui);
        return;
    }
    if (s_ctrl.pk_target == 3u) {
        zvp_input_set_sq_action(&rt->input, (zvp_sq_action_t)fidx);
        zvp_runtime_save_prefs();
        zvp_logf("ui sq_action(picker) -> %d", (int)rt->input.sq_action);
        ctrl_exit_picker(ui);
        return;
    }
    if (s_ctrl.pk_target == 4u) {
        zvp_input_set_del_action(&rt->input, (zvp_sq_action_t)fidx);
        zvp_runtime_save_prefs();
        zvp_logf("ui del_action(picker) -> %d", (int)rt->input.del_action);
        ctrl_exit_picker(ui);
        return;
    }
    zvp_input_select_zoom_func(&rt->input, s_ctrl.pk_target == 0u, (zvp_zoom_func_t)fidx);
    (void)zvp_runtime_sync_zoom_backup();
    zvp_runtime_save_prefs();
    zvp_logf("ui zoom_remap -> w=%d t=%d", (int)rt->input.zoom_w_func, (int)rt->input.zoom_t_func);
    ctrl_exit_picker(ui);
}

static void on_pk_item_clicked(lv_event_t *e)
{
    uint32_t fidx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) select_pk_item(&rt->ui, rt, fidx);
}

static void cycle_zoom_focus_speed(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    if (!rt) return;
    uint8_t nxt = (uint8_t)((zvp_input_clamp_zoom_focus_speed(rt->input.zoom_focus_speed) + 1u) % 5u);
    zvp_input_set_zoom_focus_speed(&rt->input, nxt);
    zvp_runtime_save_prefs();
    zvp_logf("ui zoom_focus_speed -> %u", (unsigned)rt->input.zoom_focus_speed);
    if (ui) zvp_ui_refresh(ui);
}

static void on_pk_focus_speed_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) cycle_zoom_focus_speed(&rt->ui, rt);
}
#endif

#if ZVP_FEAT_ZOOM_LEVER
static void add_lever_tile(zvp_ctrl_row_kind_t kind, const char *title)
{
    int idx = s_ctrl.row_cnt;
    if (idx >= 8) return;
    int col = idx % 2;
    int row = idx / 2;
    int32_t x = (col == 0) ? 16 : 325;
    int32_t y = 66 + row * 78;

    lv_obj_t *r = lv_button_create(s_ctrl.sub_lever);
    lv_obj_set_pos(r, x, y);
    lv_obj_set_size(r, 299, 68);
    zvp_ui_style_m1_card(r, false);
    lv_obj_add_event_cb(r, on_ctrl_row_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)idx);

    lv_obj_t *lt = zvp_ui_make_label(r, title, &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(lt, 14, 9);
    lv_obj_set_width(lt, 271);
    lv_label_set_long_mode(lt, LV_LABEL_LONG_CLIP);

    lv_obj_t *lv = zvp_ui_make_label(r, "", &zvp_font_zh20, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(lv, 14, 34);
    lv_obj_set_width(lv, 271);
    lv_label_set_long_mode(lv, LV_LABEL_LONG_CLIP);

    s_ctrl.row_btns[idx] = r;
    s_ctrl.row_vals[idx] = lv;
    s_ctrl.row_kinds[idx] = kind;
    s_ctrl.row_cnt++;
}
#endif

/* ---- 构建 ---- */
static void control_build(zvp_ui_t *ui, lv_obj_t *page)
{
    memset(&s_ctrl, 0, sizeof(s_ctrl));
    s_ctrl.submode = ZVP_CTRL_SUB_HOME;

    /* 1. 主页：2×3 对称 Bento 网格 (640×372) */
    s_ctrl.home_box = lv_obj_create(page);
    lv_obj_set_pos(s_ctrl.home_box, 0, 0);
    lv_obj_set_size(s_ctrl.home_box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_ctrl.home_box, 0, 0);
    lv_obj_set_style_border_width(s_ctrl.home_box, 0, 0);
    lv_obj_set_style_pad_all(s_ctrl.home_box, 0, 0);
    lv_obj_clear_flag(s_ctrl.home_box, LV_OBJ_FLAG_SCROLLABLE);

    const int32_t top_w = ZVP_FEAT_ZOOM_LEVER ? 196 : 299;
    const int32_t top_h = 182;
    const int32_t top_y = 10;
    const int32_t gap = 10;

    /* 1.1 上排左：实体按键 */
    s_ctrl.card_keys = zvp_ui_make_panel(s_ctrl.home_box, 16, top_y, top_w, top_h, LV_OPA_COVER);
    lv_obj_set_style_bg_color(s_ctrl.card_keys, ZVP_COLOR_M1_CARD, 0);

    lv_obj_t *lt_k = zvp_ui_make_label(
        s_ctrl.card_keys,
        ZVP_TR("实体按键", "Key Assign", "Phím cứng", "ボタン割当", "ปุ่มกด", "Tombol Fisik", "實體按鍵"),
        &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt_k, 12, 14);
    lv_obj_set_width(lt_k, top_w - 24);
    lv_label_set_long_mode(lt_k, LV_LABEL_LONG_CLIP);

    s_ctrl.lbl_keys_line1 = zvp_ui_make_label(s_ctrl.card_keys, "", &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(s_ctrl.lbl_keys_line1, 12, 52);
    lv_obj_set_width(s_ctrl.lbl_keys_line1, top_w - 24);
    lv_label_set_long_mode(s_ctrl.lbl_keys_line1, LV_LABEL_LONG_CLIP);

    s_ctrl.lbl_keys_line2 = zvp_ui_make_label(s_ctrl.card_keys, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_ctrl.lbl_keys_line2, 12, 82);
    lv_obj_set_width(s_ctrl.lbl_keys_line2, top_w - 24);
    lv_label_set_long_mode(s_ctrl.lbl_keys_line2, LV_LABEL_LONG_CLIP);

    s_ctrl.btn_keys_cfg = lv_button_create(s_ctrl.card_keys);
    lv_obj_set_pos(s_ctrl.btn_keys_cfg, 12, 134);
    lv_obj_set_size(s_ctrl.btn_keys_cfg, top_w - 24, 36);
    zvp_ui_style_m1_mini_btn(s_ctrl.btn_keys_cfg, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_ctrl.btn_keys_cfg, on_keys_cfg_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lk_btn = zvp_ui_make_label(
        s_ctrl.btn_keys_cfg,
        ZVP_TR("配置按键 >", "Config Keys >", "Cấu hình >", "キー設定 >", "ตั้งค่าปุ่ม >", "Atur Tombol >", "設定按鍵 >"),
        &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lk_btn);

    /* 1.2 上排中：Fn 组合键（徽章 + 开关按钮 + 设置联动） */
    s_ctrl.card_combo = zvp_ui_make_panel(s_ctrl.home_box, 16 + top_w + gap, top_y, top_w, top_h, LV_OPA_COVER);
    lv_obj_set_style_bg_color(s_ctrl.card_combo, ZVP_COLOR_M1_CARD, 0);

    lv_obj_t *lt_c = zvp_ui_make_label(
        s_ctrl.card_combo,
        ZVP_TR("Fn 组合键", "Fn Combos", "Tổ hợp Fn", "Fn 連動", "ปุ่มร่วม Fn", "Kombinasi Fn", "Fn 組合鍵"),
        &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt_c, 12, 14);
    lv_obj_set_width(lt_c, top_w - 80);
    lv_label_set_long_mode(lt_c, LV_LABEL_LONG_CLIP);

    s_ctrl.badge_combo = zvp_ui_make_m1_badge(s_ctrl.card_combo, &s_ctrl.lbl_combo_badge);
    lv_obj_align(s_ctrl.badge_combo, LV_ALIGN_TOP_RIGHT, -10, 14);

    s_ctrl.lbl_combo_desc = zvp_ui_make_label(s_ctrl.card_combo, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_ctrl.lbl_combo_desc, 12, 52);
    lv_obj_set_width(s_ctrl.lbl_combo_desc, top_w - 24);
    lv_label_set_long_mode(s_ctrl.lbl_combo_desc, LV_LABEL_LONG_CLIP);

    s_ctrl.btn_combo_toggle = lv_button_create(s_ctrl.card_combo);
    lv_obj_set_pos(s_ctrl.btn_combo_toggle, 12, 90);
    lv_obj_set_size(s_ctrl.btn_combo_toggle, top_w - 24, 36);
    zvp_ui_style_m1_mini_btn(s_ctrl.btn_combo_toggle, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_ctrl.btn_combo_toggle, on_combo_toggle_clicked, LV_EVENT_CLICKED, NULL);
    s_ctrl.lbl_combo_toggle = zvp_ui_make_label(
        s_ctrl.btn_combo_toggle,
        ZVP_TR("开启联动", "Enable", "Bật", "有効化", "เปิด", "Aktifkan", "開啟聯動"),
        &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(s_ctrl.lbl_combo_toggle);

    s_ctrl.btn_combo_cfg = lv_button_create(s_ctrl.card_combo);
    lv_obj_set_pos(s_ctrl.btn_combo_cfg, 12, 134);
    lv_obj_set_size(s_ctrl.btn_combo_cfg, top_w - 24, 36);
    zvp_ui_style_m1_mini_btn(s_ctrl.btn_combo_cfg, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_ctrl.btn_combo_cfg, on_combo_cfg_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lc_btn = zvp_ui_make_label(
        s_ctrl.btn_combo_cfg,
        ZVP_TR("设置联动 >", "Setup >", "Cài đặt >", "設定 >", "ตั้งค่า >", "Atur >", "設定聯動 >"),
        &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lc_btn);

#if ZVP_FEAT_ZOOM_LEVER
    /* 1.3 上排右：变焦拨杆与转盘 */
    s_ctrl.card_lever = zvp_ui_make_panel(s_ctrl.home_box, 16 + (top_w + gap) * 2, top_y, top_w, top_h, LV_OPA_COVER);
    lv_obj_set_style_bg_color(s_ctrl.card_lever, ZVP_COLOR_M1_CARD, 0);

    lv_obj_t *lt_l = zvp_ui_make_label(
        s_ctrl.card_lever,
        ZVP_TR("拨杆与快捷键", "Lever & Keys", "Cần & Phím tắt", "レバー・割当", "ก้านและปุ่มลัด", "Tuas & Pintas", "撥杆與快速鍵"),
        &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt_l, 12, 14);
    lv_obj_set_width(lt_l, top_w - 24);
    lv_label_set_long_mode(lt_l, LV_LABEL_LONG_CLIP);

    s_ctrl.lbl_lever_line1 = zvp_ui_make_label(s_ctrl.card_lever, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_ctrl.lbl_lever_line1, 12, 52);
    lv_obj_set_width(s_ctrl.lbl_lever_line1, top_w - 24);
    lv_label_set_long_mode(s_ctrl.lbl_lever_line1, LV_LABEL_LONG_CLIP);

    s_ctrl.lbl_lever_line2 = zvp_ui_make_label(s_ctrl.card_lever, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_ctrl.lbl_lever_line2, 12, 82);
    lv_obj_set_width(s_ctrl.lbl_lever_line2, top_w - 24);
    lv_label_set_long_mode(s_ctrl.lbl_lever_line2, LV_LABEL_LONG_CLIP);

    s_ctrl.btn_lever_cfg = lv_button_create(s_ctrl.card_lever);
    lv_obj_set_pos(s_ctrl.btn_lever_cfg, 12, 134);
    lv_obj_set_size(s_ctrl.btn_lever_cfg, top_w - 24, 36);
    zvp_ui_style_m1_mini_btn(s_ctrl.btn_lever_cfg, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_ctrl.btn_lever_cfg, on_lever_cfg_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ll_btn = zvp_ui_make_label(
        s_ctrl.btn_lever_cfg,
        ZVP_TR("设置快捷键 >", "Shortcuts >", "Phím tắt >", "設定 >", "ตั้งค่า >", "Pintasan >", "設定快速鍵 >"),
        &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(ll_btn);
#endif

    /* 1.4 下排：直切开关卡（最多 4 列：左滑滤镜 / 右滑姿势 / 菜单触控 / 跳过 S&Q） */
    const int expected_bots = (ZVP_FEAT_LUT ? 1 : 0) +
                              (ZVP_FEAT_POSE_GUIDE ? 1 : 0) +
                              (ZVP_FEAT_NATIVE_TOUCH ? 1 : 0) + 1;
    const int32_t bot_gap = (expected_bots >= 4) ? 8 : 10;
    const int32_t bot_w = (expected_bots == 4) ? 146
                          : ((expected_bots == 3) ? 196 : ((expected_bots == 2) ? 299 : 608));
    const int32_t bot_y = 202;
    const int32_t bot_h = 158;
    const int32_t bot_title_y = 16;
    const int32_t bot_badge_y = 58;
    const int32_t bot_sub_y = 108;
    int bot_col = 0;
    (void)bot_gap;
    (void)bot_w;
    (void)bot_y;
    (void)bot_h;
    (void)bot_title_y;
    (void)bot_badge_y;
    (void)bot_sub_y;
    (void)bot_col;

#if ZVP_FEAT_LUT
    {
        int32_t cx = 16 + bot_col * (bot_w + bot_gap);
        s_ctrl.card_edge = lv_button_create(s_ctrl.home_box);
        lv_obj_set_pos(s_ctrl.card_edge, cx, bot_y);
        lv_obj_set_size(s_ctrl.card_edge, bot_w, bot_h);
        zvp_ui_style_m1_card(s_ctrl.card_edge, false);
        lv_obj_add_event_cb(s_ctrl.card_edge, on_edge_card_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lt_ed = zvp_ui_make_label(
            s_ctrl.card_edge,
            ZVP_TR("左滑滤镜", "Left LUT", "Vuốt trái", "左スワイプ", "ปัดซ้าย", "Geser Kiri", "左滑濾鏡"),
            &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_ed, 10, bot_title_y);
        lv_obj_set_width(lt_ed, bot_w - 20);
        lv_label_set_long_mode(lt_ed, LV_LABEL_LONG_CLIP);
        s_ctrl.badge_edge = zvp_ui_make_m1_badge(s_ctrl.card_edge, &s_ctrl.lbl_edge_badge);
        lv_obj_set_pos(s_ctrl.badge_edge, 10, bot_badge_y);
        lv_obj_t *ed_sub = zvp_ui_make_label(
            s_ctrl.card_edge,
            ZVP_TR("左缘内滑呼出", "Swipe left", "Từ mép trái", "左端から", "ปัดขอบซ้าย", "Dari kiri", "左緣內滑撥出"),
            &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(ed_sub, 10, bot_sub_y);
        lv_obj_set_width(ed_sub, bot_w - 20);
        lv_label_set_long_mode(ed_sub, LV_LABEL_LONG_CLIP);
        s_ctrl.bot_cards[s_ctrl.bot_cnt++] = s_ctrl.card_edge;
        bot_col++;
    }
#endif

#if ZVP_FEAT_POSE_GUIDE
    {
        int32_t cx = 16 + bot_col * (bot_w + bot_gap);
        s_ctrl.card_pose_edge = lv_button_create(s_ctrl.home_box);
        lv_obj_set_pos(s_ctrl.card_pose_edge, cx, bot_y);
        lv_obj_set_size(s_ctrl.card_pose_edge, bot_w, bot_h);
        zvp_ui_style_m1_card(s_ctrl.card_pose_edge, false);
        lv_obj_add_event_cb(s_ctrl.card_pose_edge, on_pose_edge_card_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lt_pe = zvp_ui_make_label(
            s_ctrl.card_pose_edge,
            ZVP_TR("右滑姿势", "Right Pose", "Vuốt phải", "右スワイプ", "ปัดขวา", "Geser Kanan", "右滑姿勢"),
            &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_pe, 10, bot_title_y);
        lv_obj_set_width(lt_pe, bot_w - 20);
        lv_label_set_long_mode(lt_pe, LV_LABEL_LONG_CLIP);
        s_ctrl.badge_pose_edge = zvp_ui_make_m1_badge(s_ctrl.card_pose_edge, &s_ctrl.lbl_pose_edge_badge);
        lv_obj_set_pos(s_ctrl.badge_pose_edge, 10, bot_badge_y);
        lv_obj_t *pe_sub = zvp_ui_make_label(
            s_ctrl.card_pose_edge,
            ZVP_TR("右缘内滑开关", "Swipe right", "Từ mép phải", "右端から", "ปัดขอบขวา", "Dari kanan", "右緣內滑開關"),
            &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(pe_sub, 10, bot_sub_y);
        lv_obj_set_width(pe_sub, bot_w - 20);
        lv_label_set_long_mode(pe_sub, LV_LABEL_LONG_CLIP);
        s_ctrl.bot_cards[s_ctrl.bot_cnt++] = s_ctrl.card_pose_edge;
        bot_col++;
    }
#endif

#if ZVP_FEAT_NATIVE_TOUCH
    {
        int32_t cx = 16 + bot_col * (bot_w + bot_gap);
        s_ctrl.card_mtouch = lv_button_create(s_ctrl.home_box);
        lv_obj_set_pos(s_ctrl.card_mtouch, cx, bot_y);
        lv_obj_set_size(s_ctrl.card_mtouch, bot_w, bot_h);
        zvp_ui_style_m1_card(s_ctrl.card_mtouch, false);
        lv_obj_add_event_cb(s_ctrl.card_mtouch, on_mtouch_card_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lt_mt = zvp_ui_make_label(
            s_ctrl.card_mtouch,
            ZVP_TR("菜单触控", "Menu Touch", "Chạm Menu", "メニュー触", "แตะเมนู", "Sentuh Menu", "選單觸控"),
            &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_mt, 10, bot_title_y);
        lv_obj_set_width(lt_mt, bot_w - 20);
        lv_label_set_long_mode(lt_mt, LV_LABEL_LONG_CLIP);
        s_ctrl.badge_mtouch = zvp_ui_make_m1_badge(s_ctrl.card_mtouch, &s_ctrl.lbl_mtouch_badge);
        lv_obj_set_pos(s_ctrl.badge_mtouch, 10, bot_badge_y);
        s_ctrl.lbl_mtouch_desc = zvp_ui_make_label(
            s_ctrl.card_mtouch,
            ZVP_TR("点滑原厂菜单", "Touch menu", "Chạm menu", "純正触控", "แตะเมนูเดิม", "Menu asli", "點滑原廠選單"),
            &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(s_ctrl.lbl_mtouch_desc, 10, bot_sub_y);
        lv_obj_set_width(s_ctrl.lbl_mtouch_desc, bot_w - 20);
        lv_label_set_long_mode(s_ctrl.lbl_mtouch_desc, LV_LABEL_LONG_CLIP);
        s_ctrl.bot_cards[s_ctrl.bot_cnt++] = s_ctrl.card_mtouch;
        bot_col++;
    }
#endif

    {
        int32_t cx = 16 + bot_col * (bot_w + bot_gap);
        s_ctrl.card_skip_sq = lv_button_create(s_ctrl.home_box);
        lv_obj_set_pos(s_ctrl.card_skip_sq, cx, bot_y);
        lv_obj_set_size(s_ctrl.card_skip_sq, bot_w, bot_h);
        zvp_ui_style_m1_card(s_ctrl.card_skip_sq, false);
        lv_obj_add_event_cb(s_ctrl.card_skip_sq, on_skip_sq_card_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lt_sq = zvp_ui_make_label(
            s_ctrl.card_skip_sq,
            ZVP_TR("跳过 S&Q", "Skip S&Q", "Bỏ S&Q", "S&Qスキップ", "ข้าม S&Q", "Lewati S&Q", "跳過 S&Q"),
            &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_sq, 10, bot_title_y);
        lv_obj_set_width(lt_sq, bot_w - 20);
        lv_label_set_long_mode(lt_sq, LV_LABEL_LONG_CLIP);
        s_ctrl.badge_skip_sq = zvp_ui_make_m1_badge(s_ctrl.card_skip_sq, &s_ctrl.lbl_skip_sq_badge);
        lv_obj_set_pos(s_ctrl.badge_skip_sq, 10, bot_badge_y);
        s_ctrl.lbl_skip_sq_desc = zvp_ui_make_label(
            s_ctrl.card_skip_sq,
            ZVP_TR("拍照↔录像", "Still/Movie", "Ảnh/Video", "静止画↔動画", "ภาพ/วิดีโอ", "Foto/Video", "拍照↔錄影"),
            &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(s_ctrl.lbl_skip_sq_desc, 10, bot_sub_y);
        lv_obj_set_width(s_ctrl.lbl_skip_sq_desc, bot_w - 20);
        lv_label_set_long_mode(s_ctrl.lbl_skip_sq_desc, LV_LABEL_LONG_CLIP);
        s_ctrl.bot_cards[s_ctrl.bot_cnt++] = s_ctrl.card_skip_sq;
        bot_col++;
    }

    /* 2. 二级子页：变焦拨杆与转盘设置 */
    s_ctrl.sub_lever = lv_obj_create(page);
    lv_obj_set_pos(s_ctrl.sub_lever, 0, 0);
    lv_obj_set_size(s_ctrl.sub_lever, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_ctrl.sub_lever, 0, 0);
    lv_obj_set_style_border_width(s_ctrl.sub_lever, 0, 0);
    lv_obj_set_style_pad_all(s_ctrl.sub_lever, 0, 0);
    lv_obj_clear_flag(s_ctrl.sub_lever, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_ctrl.sub_lever, LV_OBJ_FLAG_HIDDEN);

    (void)zvp_ui_make_m1_subhead(
        s_ctrl.sub_lever,
        ZVP_TR("拨杆与快捷键", "Lever & Shortcuts", "Cần & Phím tắt", "レバー・ショートカット", "ก้านและปุ่มลัด", "Tuas & Pintasan", "撥杆與快速鍵"),
        on_lever_back_clicked, NULL,
        &s_ctrl.btn_lever_back, &s_ctrl.lbl_lever_hint);

#if ZVP_FEAT_ZOOM_LEVER
    add_lever_tile(ZVP_CTRL_ROW_ZOOM_W, ZVP_TR("变焦拨杆 W 端", "Zoom Lever W", "Cần zoom W", "ズームレバー W側", "ก้านซูมฝั่ง W", "Tuas Zoom W", "變焦撥杆 W 端"));
    add_lever_tile(ZVP_CTRL_ROW_ZOOM_T, ZVP_TR("变焦拨杆 T 端", "Zoom Lever T", "Cần zoom T", "ズームレバー T側", "ก้านซูมฝั่ง T", "Tuas Zoom T", "變焦撥杆 T 端"));
    add_lever_tile(ZVP_CTRL_ROW_DIAL_DIR, ZVP_TR("拨盘转向", "Dial Direction", "Chiều xoay", "ダイヤル回転方向", "ทิศทางวงแหวน", "Arah Dial", "撥盤轉向"));
    add_lever_tile(ZVP_CTRL_ROW_DIAL_CENTER, ZVP_TR("长按中央键", "Hold Center", "Giữ nút giữa", "中央ボタン長押し", "กดปุ่มกลางค้าง", "Tahan Tengah", "長按中央鍵"));
    add_lever_tile(ZVP_CTRL_ROW_C1, ZVP_TR("C1 按键唤醒", "C1 Hotkey", "Phím C1", "C1 キー起動", "ปุ่มลัด C1", "Tombol C1", "C1 按鍵喚醒"));
    add_lever_tile(ZVP_CTRL_ROW_FN_LONG, ZVP_TR("Fn 键长按", "Fn Long Press", "Giữ Fn", "Fn キー長押し", "กด Fn ค้าง", "Tahan Tombol Fn", "Fn 鍵長按"));
    add_lever_tile(ZVP_CTRL_ROW_SKIP_SQ, ZVP_TR("模式键 S&Q", "Mode S&Q Action", "Nút S&Q", "モード S&Q 割当", "กำหนดปุ่ม S&Q", "Aksi Mode S&Q", "模式鍵 S&Q"));
    add_lever_tile(ZVP_CTRL_ROW_DEL_KEY, ZVP_TR("删除键 · 长按原功能", "DEL · Hold: Native", "DEL · Giữ: Gốc", "削除 · 長押し純正", "DEL · กดค้างเดิม", "DEL · Tahan: Asli", "刪除鍵 · 長按原功能"));
#endif

    /* 3. 二级/三级子页：实体按键 & Fn 组合键（由 page_keymap.c 管理） */
    zvp_ui_keymap_subpage_build(ui, page, on_keymap_exit);

#if ZVP_FEAT_ZOOM_LEVER
    /* 4. 三级子页：多功能选择器（拨杆 W/T、Fn长按、模式键S&Q、DEL键） */
    s_ctrl.sub_picker = lv_obj_create(page);
    lv_obj_set_pos(s_ctrl.sub_picker, 0, 0);
    lv_obj_set_size(s_ctrl.sub_picker, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_ctrl.sub_picker, 0, 0);
    lv_obj_set_style_border_width(s_ctrl.sub_picker, 0, 0);
    lv_obj_set_style_pad_all(s_ctrl.sub_picker, 0, 0);
    lv_obj_clear_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *hdr = zvp_ui_make_m1_subhead(
        s_ctrl.sub_picker,
        ZVP_TR("变焦拨杆功能", "Zoom Lever", "Cần zoom", "ズームレバー割当", "ฟังก์ชันก้านซูม", "Tuas Zoom", "變焦撥杆功能"),
        on_pk_back_clicked, NULL,
        &s_ctrl.btn_pk_back, &s_ctrl.lbl_pk_info);
    s_ctrl.lbl_pk_title = lv_obj_get_child(hdr, 2);

    lv_obj_t *grid = lv_obj_create(s_ctrl.sub_picker);
    lv_obj_set_pos(grid, 16, 62);
    lv_obj_set_size(grid, 608, 284);
    lv_obj_set_style_bg_opa(grid, 0, 0);
    lv_obj_set_style_border_width(grid, 0, 0);
    lv_obj_set_style_pad_all(grid, 0, 0);
    lv_obj_set_style_pad_row(grid, 6, 0);
    lv_obj_set_style_pad_column(grid, 10, 0);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    zvp_ui_style_scrollbar_3px(grid);
    lv_obj_add_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    s_ctrl.pk_grid = grid;

    picker_rebuild_for_target(0u);

    s_ctrl.btn_pk_focus_speed = lv_button_create(s_ctrl.sub_picker);
    lv_obj_set_pos(s_ctrl.btn_pk_focus_speed, 16, 356);
    lv_obj_set_size(s_ctrl.btn_pk_focus_speed, 608, 44);
    zvp_ui_style_m1_row(s_ctrl.btn_pk_focus_speed);
    lv_obj_add_event_cb(s_ctrl.btn_pk_focus_speed, on_pk_focus_speed_clicked, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lt_spd = zvp_ui_make_label(
        s_ctrl.btn_pk_focus_speed,
        ZVP_TR("MF 拨杆对焦速度", "MF Zoom Focus Speed", "Tốc độ MF cần zoom",
               "MF ズームフォーカス速度", "ความเร็วโฟกัส MF", "Kecepatan MF Zoom", "MF 撥桿對焦速度"),
        &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_align(lt_spd, LV_ALIGN_LEFT_MID, 14, 0);

    s_ctrl.lbl_pk_focus_speed = zvp_ui_make_label(s_ctrl.btn_pk_focus_speed, "", &zvp_font_zh20, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_align(s_ctrl.lbl_pk_focus_speed, LV_ALIGN_RIGHT_MID, -14, 0);
#endif
}

#if ZVP_FEAT_ZOOM_LEVER
static void pk_add_btn(uint32_t idx, const char *label)
{
    if (!s_ctrl.pk_grid || idx >= ZVP_ZOOM_FUNC_COUNT) return;
    lv_obj_t *zb = lv_button_create(s_ctrl.pk_grid);
    lv_obj_set_size(zb, 294, 44);
    zvp_ui_style_m1_row(zb);
    lv_obj_add_event_cb(zb, on_pk_item_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)idx);

    lv_obj_t *zl = zvp_ui_make_label(zb, label, &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_align(zl, LV_ALIGN_LEFT_MID, 14, 0);
    s_ctrl.pk_btns[idx] = zb;
    if (s_ctrl.pk_order_cnt < ZVP_ZOOM_FUNC_COUNT) {
        s_ctrl.pk_order[s_ctrl.pk_order_cnt++] = (uint8_t)idx;
    }
}

static void picker_rebuild_for_target(uint8_t target)
{
    if (!s_ctrl.pk_grid) return;
    lv_obj_clean(s_ctrl.pk_grid);
    memset(s_ctrl.pk_btns, 0, sizeof(s_ctrl.pk_btns));
    s_ctrl.pk_order_cnt = 0u;

    if (target == 2u) {
        static const zvp_fn_long_mode_t k_fn_items[] = {
            ZVP_FN_LONG_OFF,
#if ZVP_FEAT_FILE_SHARE
            ZVP_FN_LONG_FILE_SHARE,
#endif
#if ZVP_FEAT_LUT
            ZVP_FN_LONG_LUT,
#endif
#if ZVP_FEAT_PALETTE
            ZVP_FN_LONG_PALETTE,
#endif
#if ZVP_FEAT_POSE_GUIDE
            ZVP_FN_LONG_POSE_GUIDE,
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
            ZVP_FN_LONG_SAFETY,
#endif
#if ZVP_FEAT_REC_LOCK
            ZVP_FN_LONG_AWB_LOCK,
#endif
        };
        for (uint32_t k = 0u; k < (uint32_t)(sizeof(k_fn_items) / sizeof(k_fn_items[0])); ++k) {
            pk_add_btn((uint32_t)k_fn_items[k], fn_long_ui_label(k_fn_items[k]));
        }
        return;
    }
    if (target == 3u) {
        static const zvp_sq_action_t k_sq_items[] = {
            ZVP_SQ_ACTION_OFF,
            ZVP_SQ_ACTION_SKIP,
#if ZVP_FEAT_FILE_SHARE
            ZVP_SQ_ACTION_FILE_SHARE,
#endif
#if ZVP_FEAT_LUT
            ZVP_SQ_ACTION_LUT_DRAWER,
#endif
#if ZVP_FEAT_PALETTE
            ZVP_SQ_ACTION_PALETTE,
#endif
#if ZVP_FEAT_POSE_GUIDE
            ZVP_SQ_ACTION_POSE_GUIDE,
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
            ZVP_SQ_ACTION_SAFETY,
#endif
#if ZVP_FEAT_REC_LOCK
            ZVP_SQ_ACTION_AWB_LOCK,
#endif
        };
        for (uint32_t k = 0u; k < (uint32_t)(sizeof(k_sq_items) / sizeof(k_sq_items[0])); ++k) {
            pk_add_btn((uint32_t)k_sq_items[k], sq_action_ui_label(k_sq_items[k]));
        }
        return;
    }
    if (target == 4u) {
        static const zvp_sq_action_t k_del_items[] = {
            ZVP_SQ_ACTION_OFF,
#if ZVP_FEAT_FILE_SHARE
            ZVP_SQ_ACTION_FILE_SHARE,
#endif
#if ZVP_FEAT_LUT
            ZVP_SQ_ACTION_LUT_DRAWER,
#endif
#if ZVP_FEAT_PALETTE
            ZVP_SQ_ACTION_PALETTE,
#endif
#if ZVP_FEAT_POSE_GUIDE
            ZVP_SQ_ACTION_POSE_GUIDE,
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
            ZVP_SQ_ACTION_SAFETY,
#endif
#if ZVP_FEAT_REC_LOCK
            ZVP_SQ_ACTION_AWB_LOCK,
#endif
        };
        for (uint32_t k = 0u; k < (uint32_t)(sizeof(k_del_items) / sizeof(k_del_items[0])); ++k) {
            pk_add_btn((uint32_t)k_del_items[k], del_action_ui_label(k_del_items[k]));
        }
        return;
    }

    static const zvp_zoom_func_t k_pk_display_order[] = {
        ZVP_ZOOM_FUNC_STOCK,
        ZVP_ZOOM_FUNC_FOCUS_FAR,
        ZVP_ZOOM_FUNC_FOCUS_NEAR,
        ZVP_ZOOM_FUNC_RACK_AB,
        ZVP_ZOOM_FUNC_EXP_FOCUS,
        ZVP_ZOOM_FUNC_WB,
        ZVP_ZOOM_FUNC_AEL,
        ZVP_ZOOM_FUNC_AWB_LOCK,
        ZVP_ZOOM_FUNC_AF_MF,
        ZVP_ZOOM_FUNC_PEAKING,
        ZVP_ZOOM_FUNC_ZEBRA,
        ZVP_ZOOM_FUNC_FALSE_COLOR,
        ZVP_ZOOM_FUNC_MODE_DIAL,
        ZVP_ZOOM_FUNC_DISABLE,
        ZVP_ZOOM_FUNC_SAFETY_SHUTTER,
        ZVP_ZOOM_FUNC_FILE_SHARE,
        ZVP_ZOOM_FUNC_LUT_DRAWER,
        ZVP_ZOOM_FUNC_POSE_GUIDE,
        ZVP_ZOOM_FUNC_ISO,
        ZVP_ZOOM_FUNC_EXP_COMP,
        ZVP_ZOOM_FUNC_METERING,
        ZVP_ZOOM_FUNC_DRIVE_MODE,
        ZVP_ZOOM_FUNC_CREATIVE_STYLE,
        ZVP_ZOOM_FUNC_PICTURE_PROFILE,
        ZVP_ZOOM_FUNC_FOCUS_MODE,
        ZVP_ZOOM_FUNC_FOCUS_AREA,
        ZVP_ZOOM_FUNC_FACE_DETECT,
        ZVP_ZOOM_FUNC_SOFT_SKIN,
        ZVP_ZOOM_FUNC_PORTRAIT_FRAME,
        ZVP_ZOOM_FUNC_LOCK_ON_AF,
    };
    for (uint32_t k = 0u; k < (uint32_t)(sizeof(k_pk_display_order) / sizeof(k_pk_display_order[0])); ++k) {
        zvp_zoom_func_t fn = k_pk_display_order[k];
        if (!zoom_func_visible(fn)) continue;
        pk_add_btn((uint32_t)fn, zoom_func_ui_label(fn));
    }
}
#endif

static void control_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    if (!rt) return;

    /* 刷新主页上排 3 入口卡摘要 */
    char kl1[64], kl2[64], cline[64];
    bool combo_en = false;
    zvp_ui_keymap_format_summaries(rt, kl1, sizeof(kl1), kl2, sizeof(kl2),
                                   cline, sizeof(cline), &combo_en);
    if (s_ctrl.lbl_keys_line1) zvp_ui_set_label_if_changed(s_ctrl.lbl_keys_line1, kl1);
    if (s_ctrl.lbl_keys_line2) zvp_ui_set_label_if_changed(s_ctrl.lbl_keys_line2, kl2);

    if (s_ctrl.badge_combo && s_ctrl.lbl_combo_badge) {
        zvp_ui_set_m1_badge(s_ctrl.badge_combo, s_ctrl.lbl_combo_badge,
                            combo_en ? ZVP_TR("开", "ON", "Bật", "入", "เปิด", "ON", "開")
                                     : ZVP_TR("关", "OFF", "Tắt", "切", "ปิด", "OFF", "關"),
                            combo_en ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
    }
    if (s_ctrl.lbl_combo_desc) zvp_ui_set_label_if_changed(s_ctrl.lbl_combo_desc, cline);
    if (s_ctrl.lbl_combo_toggle) {
        zvp_ui_set_label_if_changed(
            s_ctrl.lbl_combo_toggle,
            combo_en ? ZVP_TR("关闭联动", "Disable", "Tắt", "無効化", "ปิด", "Matikan", "關閉聯動")
                     : ZVP_TR("开启联动", "Enable", "Bật", "有効化", "เปิด", "Aktifkan", "開啟聯動"));
    }
    if (s_ctrl.btn_combo_toggle) {
        zvp_ui_style_m1_mini_btn(s_ctrl.btn_combo_toggle,
                                 combo_en ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
    }

#if ZVP_FEAT_ZOOM_LEVER
    zvp_zoom_func_t wf = zoom_func_visible(rt->input.zoom_w_func)
                             ? rt->input.zoom_w_func
                             : ZVP_ZOOM_FUNC_STOCK;
    zvp_zoom_func_t tf = zoom_func_visible(rt->input.zoom_t_func)
                             ? rt->input.zoom_t_func
                             : ZVP_ZOOM_FUNC_STOCK;
    char ll1[64], ll2[64];
    snprintf(ll1, sizeof(ll1), "W: %s", zoom_func_ui_label(wf));
    snprintf(ll2, sizeof(ll2), "T: %s", zoom_func_ui_label(tf));
    if (s_ctrl.lbl_lever_line1) {
        zvp_ui_set_label_if_changed(s_ctrl.lbl_lever_line1, ll1);
        zvp_ui_set_text_color_if_changed(s_ctrl.lbl_lever_line1,
                                         (wf != ZVP_ZOOM_FUNC_STOCK) ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB);
    }
    if (s_ctrl.lbl_lever_line2) {
        zvp_ui_set_label_if_changed(s_ctrl.lbl_lever_line2, ll2);
        zvp_ui_set_text_color_if_changed(s_ctrl.lbl_lever_line2,
                                         (tf != ZVP_ZOOM_FUNC_STOCK) ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB);
    }
#else
    if (s_ctrl.lbl_lever_line1) {
        zvp_ui_set_label_if_changed(
            s_ctrl.lbl_lever_line1,
            rt->input.skip_sq_enabled
                ? ZVP_TR("跳过 S&Q: 开", "Skip S&Q: ON", "Bỏ S&Q: Bật", "S&Qスキップ: 入", "ข้าม S&Q: เปิด", "Lewati S&Q: ON", "跳過 S&Q: 開")
                : ZVP_TR("跳过 S&Q: 关", "Skip S&Q: OFF", "Bỏ S&Q: Tắt", "S&Qスキップ: 切", "ข้าม S&Q: ปิด", "Lewati S&Q: OFF", "跳過 S&Q: 關"));
    }
    if (s_ctrl.lbl_lever_line2) zvp_ui_set_label_if_changed(s_ctrl.lbl_lever_line2, "");
#endif

    /* 刷新主页下排触控开关卡 */
#if ZVP_FEAT_LUT
    zvp_ui_set_m1_card_active(s_ctrl.card_edge, rt->input.edge_swipe_enabled);
    zvp_ui_set_m1_badge(s_ctrl.badge_edge, s_ctrl.lbl_edge_badge,
                        rt->input.edge_swipe_enabled ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON", "已開啟")
                                                     : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"),
                        rt->input.edge_swipe_enabled ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
#endif

#if ZVP_FEAT_POSE_GUIDE
    zvp_ui_set_m1_card_active(s_ctrl.card_pose_edge, rt->input.pose_edge_swipe_enabled);
    zvp_ui_set_m1_badge(s_ctrl.badge_pose_edge, s_ctrl.lbl_pose_edge_badge,
                        rt->input.pose_edge_swipe_enabled ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON", "已開啟")
                                                          : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"),
                        rt->input.pose_edge_swipe_enabled ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
#endif

#if ZVP_FEAT_NATIVE_TOUCH
    zvp_menu_touch_stats_t mtf;
    zvp_menu_touch_get_stats(&mtf);
    zvp_ui_set_m1_card_active(s_ctrl.card_mtouch, rt->native_menu_touch_enabled);
    zvp_ui_set_m1_badge(s_ctrl.badge_mtouch, s_ctrl.lbl_mtouch_badge,
                        rt->native_menu_touch_enabled ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON", "已開啟")
                                                      : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"),
                        rt->native_menu_touch_enabled ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
    if (s_ctrl.lbl_mtouch_desc) {
        char mtbuf[64];
        snprintf(mtbuf, sizeof(mtbuf),
                 rt->native_menu_touch_enabled
                     ? ZVP_TR("%u 次触摸", "%u hits", "%u lần", "%u 回触", "แตะ %u ครั้ง", "%u ketuk", "%u 次觸控")
                     : ZVP_TR("点滑原厂菜单", "Touch menu", "Chạm menu", "純正触控", "แตะเมนูเดิม", "Menu asli", "點滑原廠選單"),
                 (unsigned)mtf.events_handled);
        zvp_ui_set_label_if_changed(s_ctrl.lbl_mtouch_desc, mtbuf);
    }
#endif

    if (s_ctrl.card_skip_sq) {
        zvp_ui_set_m1_card_active(s_ctrl.card_skip_sq, rt->input.skip_sq_enabled);
        zvp_ui_set_m1_badge(s_ctrl.badge_skip_sq, s_ctrl.lbl_skip_sq_badge,
                            rt->input.skip_sq_enabled ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON", "已開啟")
                                                      : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"),
                            rt->input.skip_sq_enabled ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
        if (s_ctrl.lbl_skip_sq_desc) {
            zvp_ui_set_label_if_changed(
                s_ctrl.lbl_skip_sq_desc,
                rt->input.skip_sq_enabled
                    ? ZVP_TR("拍照↔录像", "Still/Movie", "Ảnh/Video", "静止画↔動画", "ภาพ/วิดีโอ", "Foto/Video", "拍照↔錄影")
                    : ZVP_TR("原厂三档", "Stock 3-Way", "Gốc 3 chế", "純正3モード", "3 โหมดเดิม", "3-Mode Asli", "原廠三檔"));
        }
    }

    /* 刷新变焦拨杆二级子页 */
    for (int i = 0; i < s_ctrl.row_cnt; ++i) {
        lv_obj_t *lv = s_ctrl.row_vals[i];
        (void)lv;
        switch (s_ctrl.row_kinds[i]) {
#if ZVP_FEAT_ZOOM_LEVER
        case ZVP_CTRL_ROW_ZOOM_W: {
            char wbuf[80];
            if (zvp_zoom_is_focus_func(wf)) {
                snprintf(wbuf, sizeof(wbuf), "%s (%s) >",
                         zoom_func_ui_label(wf), zoom_focus_speed_ui_label(rt->input.zoom_focus_speed));
            } else {
                snprintf(wbuf, sizeof(wbuf), "%s >", zoom_func_ui_label(wf));
            }
            zvp_ui_set_label_if_changed(lv, wbuf);
            lv_obj_set_style_text_color(lv, (wf != ZVP_ZOOM_FUNC_STOCK) ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB, 0);
            break;
        }
        case ZVP_CTRL_ROW_ZOOM_T: {
            char tbuf[80];
            if (zvp_zoom_is_focus_func(tf)) {
                snprintf(tbuf, sizeof(tbuf), "%s (%s) >",
                         zoom_func_ui_label(tf), zoom_focus_speed_ui_label(rt->input.zoom_focus_speed));
            } else {
                snprintf(tbuf, sizeof(tbuf), "%s >", zoom_func_ui_label(tf));
            }
            zvp_ui_set_label_if_changed(lv, tbuf);
            lv_obj_set_style_text_color(lv, (tf != ZVP_ZOOM_FUNC_STOCK) ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB, 0);
            break;
        }
        case ZVP_CTRL_ROW_DIAL_DIR:
            zvp_ui_set_label_if_changed(
                lv,
                rt->input.dial_reverse
                    ? ZVP_TR("W 右转 / T 左转", "W right / T left", "W phải / T trái", "W 右 / T 左", "W ขวา / T ซ้าย", "W kanan / T kiri", "W 右轉 / T 左轉")
                    : ZVP_TR("W 左转 / T 右转", "W left / T right", "W trái / T phải", "W 左 / T 右", "W ซ้าย / T ขวา", "W kiri / T kanan", "W 左轉 / T 右轉"));
            lv_obj_set_style_text_color(lv, ZVP_COLOR_WHITE, 0);
            break;
        case ZVP_CTRL_ROW_DIAL_CENTER: {
            bool center_ok = zvp_bridge_center_replay_available();
            zvp_ui_set_label_if_changed(
                lv,
                !center_ok
                    ? ZVP_TR("不可用", "Unavailable", "Không có", "利用不可", "ไม่พร้อมใช้", "Tak tersedia", "不可用")
                    : (rt->input.dial_center_enabled
                           ? zoom_func_ui_label(ZVP_ZOOM_FUNC_MODE_DIAL)
                           : ZVP_TR("原厂功能", "Camera default", "Mặc định", "カメラ標準", "ค่าเดิมกล้อง", "Bawaan kamera", "原廠功能")));
            lv_obj_set_style_text_color(lv,
                                        !center_ok ? ZVP_COLOR_TEXT_SUB
                                                   : (rt->input.dial_center_enabled ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE),
                                        0);
            break;
        }
        case ZVP_CTRL_ROW_C1: {
            bool c1_long = zvp_key_remap_slot_is_menu_hotkey(&rt->input.remap_cfg, ZVP_RK_C1, true) ||
                           (rt->input.c1_mode == ZVP_C1_MODE_LONG_PRESS &&
                            !zvp_key_remap_slot_is_menu_hotkey(&rt->input.remap_cfg, ZVP_RK_C1, false));
            zvp_ui_set_label_if_changed(
                lv,
                c1_long ? ZVP_TR("长按1s菜单 (短按原厂)", "Hold 1s (Tap: Stock)", "Giữ 1s (Gốc)", "長押1秒 (短押純正)", "ค้าง1วิ (กดเดิม)", "Tahan 1d (Asli)", "長按1s選單 (短按原廠)")
                        : ZVP_TR("短按独占开关", "Short Tap Menu", "Nhấn ngắn Menu", "短押し専有", "กดสั้นเมนู", "Tekan Singkat", "短按獨佔開關"));
            lv_obj_set_style_text_color(lv, c1_long ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_FOCUS_AMBER, 0);
            break;
        }
        case ZVP_CTRL_ROW_FN_LONG: {
            char fnbuf[64];
            snprintf(fnbuf, sizeof(fnbuf), "%s >", fn_long_ui_label(rt->input.fn_long_mode));
            zvp_ui_set_label_if_changed(lv, fnbuf);
            lv_obj_set_style_text_color(lv, (rt->input.fn_long_mode != ZVP_FN_LONG_OFF) ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_TEXT_SUB, 0);
            break;
        }
        case ZVP_CTRL_ROW_SKIP_SQ: {
            char sqbuf[64];
            snprintf(sqbuf, sizeof(sqbuf), "%s >", sq_action_ui_label(rt->input.sq_action));
            zvp_ui_set_label_if_changed(lv, sqbuf);
            lv_obj_set_style_text_color(lv, (rt->input.sq_action != ZVP_SQ_ACTION_OFF) ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_TEXT_SUB, 0);
            break;
        }
        case ZVP_CTRL_ROW_DEL_KEY: {
            char dbuf[64];
            snprintf(dbuf, sizeof(dbuf), "%s >", del_action_ui_label(rt->input.del_action));
            zvp_ui_set_label_if_changed(lv, dbuf);
            lv_obj_set_style_text_color(lv, (rt->input.del_action != ZVP_SQ_ACTION_OFF) ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_TEXT_SUB, 0);
            break;
        }
#endif
        default:
            break;
        }
    }

    if (s_ctrl.submode == ZVP_CTRL_SUB_KEYMAP) {
        zvp_ui_keymap_subpage_refresh(ui, rt);
    }

#if ZVP_FEAT_ZOOM_LEVER
    if (s_ctrl.submode == ZVP_CTRL_SUB_PICKER) {
        uint32_t cur_idx = 0u;
        const char *info_txt = "";
        if (s_ctrl.pk_target == 2u) {
            cur_idx = (uint32_t)rt->input.fn_long_mode;
            info_txt = fn_long_ui_label(rt->input.fn_long_mode);
        } else if (s_ctrl.pk_target == 3u) {
            cur_idx = (uint32_t)rt->input.sq_action;
            info_txt = sq_action_ui_label(rt->input.sq_action);
        } else if (s_ctrl.pk_target == 4u) {
            cur_idx = (uint32_t)rt->input.del_action;
            info_txt = del_action_ui_label(rt->input.del_action);
        } else {
            zvp_zoom_func_t cur_f = (s_ctrl.pk_target == 0u) ? wf : tf;
            cur_idx = (uint32_t)cur_f;
            info_txt = zoom_func_ui_label(cur_f);
        }
        if (s_ctrl.lbl_pk_info) {
            zvp_ui_set_label_if_changed(s_ctrl.lbl_pk_info, info_txt);
        }
        if (s_ctrl.lbl_pk_focus_speed) {
            zvp_ui_set_label_if_changed(s_ctrl.lbl_pk_focus_speed,
                                        zoom_focus_speed_ui_label(rt->input.zoom_focus_speed));
        }
        for (uint32_t i = 0u; i < ZVP_ZOOM_FUNC_COUNT; ++i) {
            lv_obj_t *zb = s_ctrl.pk_btns[i];
            if (!zb) continue;
            bool act = (i == cur_idx);
            zvp_ui_set_m1_card_active(zb, act);
            lv_obj_t *zl = lv_obj_get_child(zb, 0);
            if (zl) lv_obj_set_style_text_color(zl, act ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE, 0);
        }
    }
#endif
}

static lv_obj_t *control_initial_focus(void)
{
#if ZVP_FEAT_ZOOM_LEVER
    if (s_ctrl.submode == ZVP_CTRL_SUB_PICKER) {
        return s_ctrl.btn_pk_back;
    }
#endif
    if (s_ctrl.submode == ZVP_CTRL_SUB_LEVER) {
        return (s_ctrl.row_cnt > 0) ? s_ctrl.row_btns[0] : s_ctrl.btn_lever_back;
    }
    return s_ctrl.btn_keys_cfg;
}

static bool control_handle_modal_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    if (s_ctrl.submode == ZVP_CTRL_SUB_KEYMAP) {
        return zvp_ui_keymap_subpage_on_key(ui, rt, act_mask);
    }

    if (s_ctrl.submode == ZVP_CTRL_SUB_LEVER) {
        lv_obj_t *cur = ui->focused_obj;
        if (cur == s_ctrl.btn_lever_back) {
            if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
                ctrl_return_home(ui, s_ctrl.btn_lever_cfg);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_RIGHT)) {
                if (s_ctrl.row_cnt > 0) zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[0]);
            }
            return true;
        }
        for (int i = 0; i < s_ctrl.row_cnt; ++i) {
            if (cur != s_ctrl.row_btns[i]) continue;
            int col = i % 2;
            if (act_mask & ZVP_ACT_NAV_UP) {
                if (i < 2) zvp_ui_set_focus_obj(ui, s_ctrl.btn_lever_back);
                else zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[i - 2]);
            } else if (act_mask & ZVP_ACT_NAV_DOWN) {
                if (i + 2 < s_ctrl.row_cnt) zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[i + 2]);
            } else if (act_mask & ZVP_ACT_NAV_LEFT) {
                if (col == 1) zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[i - 1]);
                else ctrl_return_home(ui, s_ctrl.btn_lever_cfg);
            } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
                if (col == 0 && i + 1 < s_ctrl.row_cnt) zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[i + 1]);
            } else if (act_mask & ZVP_ACT_DIAL_PREV) {
                if (i == 0) zvp_ui_set_focus_obj(ui, s_ctrl.btn_lever_back);
                else zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[i - 1]);
            } else if (act_mask & ZVP_ACT_DIAL_NEXT) {
                if (i + 1 < s_ctrl.row_cnt) zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[i + 1]);
            } else if (act_mask & ZVP_ACT_NAV_ENTER) {
                trigger_row_kind(ui, rt, s_ctrl.row_kinds[i], "key");
            }
            return true;
        }
        return true;
    }

#if ZVP_FEAT_ZOOM_LEVER
    if (s_ctrl.submode != ZVP_CTRL_SUB_PICKER) return false;
    lv_obj_t *cur = ui->focused_obj;

    if (cur == s_ctrl.btn_pk_back) {
        if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
            ctrl_exit_picker(ui);
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_RIGHT)) {
            if (s_ctrl.pk_order_cnt > 0u && s_ctrl.pk_btns[s_ctrl.pk_order[0]]) {
                zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[s_ctrl.pk_order[0]]);
            }
            return true;
        }
        return true;
    }

    if (cur == s_ctrl.btn_pk_focus_speed) {
        if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT | ZVP_ACT_NAV_LEFT)) {
            cycle_zoom_focus_speed(ui, rt);
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
            if (s_ctrl.pk_order_cnt > 0u) {
                uint8_t last_fi = s_ctrl.pk_order[s_ctrl.pk_order_cnt - 1u];
                if (last_fi < ZVP_ZOOM_FUNC_COUNT && s_ctrl.pk_btns[last_fi]) {
                    zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[last_fi]);
                }
            }
            return true;
        }
        return true;
    }

    int vis_idx[ZVP_ZOOM_FUNC_COUNT];
    int vis_cnt = 0;
    int cur_vis = -1;
    for (uint8_t k = 0u; k < s_ctrl.pk_order_cnt; ++k) {
        uint8_t fi = s_ctrl.pk_order[k];
        if (fi < ZVP_ZOOM_FUNC_COUNT && s_ctrl.pk_btns[fi]) {
            if (s_ctrl.pk_btns[fi] == cur) cur_vis = vis_cnt;
            vis_idx[vis_cnt++] = (int)fi;
        }
    }
    if (cur_vis < 0 && vis_cnt > 0) cur_vis = 0;

    if (act_mask & ZVP_ACT_NAV_ENTER) {
        select_pk_item(ui, rt, (uint32_t)vis_idx[cur_vis]);
        return true;
    }
    if (act_mask & ZVP_ACT_DIAL_PREV) {
        if (cur_vis > 0) zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis - 1]]);
        else zvp_ui_set_focus_obj(ui, s_ctrl.btn_pk_back);
        return true;
    }
    if (act_mask & ZVP_ACT_DIAL_NEXT) {
        if (cur_vis + 1 < vis_cnt) zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis + 1]]);
        else if (s_ctrl.pk_target < 2u && s_ctrl.btn_pk_focus_speed) zvp_ui_set_focus_obj(ui, s_ctrl.btn_pk_focus_speed);
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_LEFT) {
        if ((cur_vis % 2) == 1 && cur_vis > 0) {
            zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis - 1]]);
        } else {
            ctrl_exit_picker(ui);
        }
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_RIGHT) {
        if ((cur_vis % 2) == 0 && (cur_vis + 1) < vis_cnt) {
            zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis + 1]]);
        }
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_UP) {
        if (cur_vis >= 2) zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis - 2]]);
        else zvp_ui_set_focus_obj(ui, s_ctrl.btn_pk_back);
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_DOWN) {
        if (cur_vis + 2 < vis_cnt) zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis + 2]]);
        else if (s_ctrl.pk_target < 2u && s_ctrl.btn_pk_focus_speed) zvp_ui_set_focus_obj(ui, s_ctrl.btn_pk_focus_speed);
        return true;
    }
#endif
    return false;
}

static void trigger_bot_card(zvp_runtime_t *rt, lv_obj_t *card)
{
    (void)rt;
    if (!card) return;
#if ZVP_FEAT_LUT
    if (card == s_ctrl.card_edge) {
        trigger_edge_swipe_toggle(rt, "key");
        return;
    }
#endif
#if ZVP_FEAT_POSE_GUIDE
    if (card == s_ctrl.card_pose_edge) {
        trigger_pose_edge_toggle(rt, "key");
        return;
    }
#endif
#if ZVP_FEAT_NATIVE_TOUCH
    if (card == s_ctrl.card_mtouch) {
        trigger_native_touch_toggle(rt, "key");
        return;
    }
#endif
    if (card == s_ctrl.card_skip_sq) {
        trigger_skip_sq_toggle(rt, "key");
        return;
    }
}

static bool control_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    lv_obj_t *cur = ui->focused_obj;

    if (cur == s_ctrl.btn_keys_cfg) {
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_shell_focus_active_tab(ui);
        else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_ctrl.btn_combo_toggle);
        else if (act_mask & ZVP_ACT_NAV_DOWN) {
            if (s_ctrl.bot_cnt > 0) zvp_ui_set_focus_obj(ui, s_ctrl.bot_cards[0]);
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            ctrl_enter_keymap(ui, ZVP_KM_MODE_KEYS);
        }
        return true;
    }

    if (cur == s_ctrl.btn_combo_toggle) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_shell_focus_active_tab(ui);
        else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_ctrl.btn_keys_cfg);
        else if (act_mask & ZVP_ACT_NAV_RIGHT) {
            if (s_ctrl.btn_lever_cfg) zvp_ui_set_focus_obj(ui, s_ctrl.btn_lever_cfg);
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_ctrl.btn_combo_cfg);
        else if (act_mask & ZVP_ACT_NAV_ENTER) {
            zvp_ui_keymap_toggle_combos(rt);
            zvp_ui_refresh(ui);
        }
        return true;
    }

    if (cur == s_ctrl.btn_combo_cfg) {
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_ctrl.btn_combo_toggle);
        else if (act_mask & ZVP_ACT_NAV_LEFT) zvp_ui_set_focus_obj(ui, s_ctrl.btn_keys_cfg);
        else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
            if (s_ctrl.btn_lever_cfg) zvp_ui_set_focus_obj(ui, s_ctrl.btn_lever_cfg);
            else if (s_ctrl.bot_cnt > 0) zvp_ui_set_focus_obj(ui, s_ctrl.bot_cards[0]);
        } else if (act_mask & ZVP_ACT_NAV_DOWN) {
            if (s_ctrl.bot_cnt > 1) zvp_ui_set_focus_obj(ui, s_ctrl.bot_cards[1]);
            else if (s_ctrl.bot_cnt > 0) zvp_ui_set_focus_obj(ui, s_ctrl.bot_cards[0]);
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            ctrl_enter_keymap(ui, ZVP_KM_MODE_COMBO);
        }
        return true;
    }

    if (s_ctrl.btn_lever_cfg && cur == s_ctrl.btn_lever_cfg) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_shell_focus_active_tab(ui);
        else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_ctrl.btn_combo_cfg);
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
            if (s_ctrl.bot_cnt > 0) zvp_ui_set_focus_obj(ui, s_ctrl.bot_cards[s_ctrl.bot_cnt - 1]);
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            ctrl_enter_lever(ui);
        }
        return true;
    }

    for (int i = 0; i < s_ctrl.bot_cnt; ++i) {
        if (cur != s_ctrl.bot_cards[i]) continue;
        if (act_mask & ZVP_ACT_NAV_UP) {
            if (i == 0) zvp_ui_set_focus_obj(ui, s_ctrl.btn_keys_cfg);
            else if (s_ctrl.btn_lever_cfg && i == s_ctrl.bot_cnt - 1) zvp_ui_set_focus_obj(ui, s_ctrl.btn_lever_cfg);
            else zvp_ui_set_focus_obj(ui, s_ctrl.btn_combo_cfg);
        } else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
            if (i > 0) zvp_ui_set_focus_obj(ui, s_ctrl.bot_cards[i - 1]);
            else zvp_ui_set_focus_obj(ui, s_ctrl.btn_lever_cfg ? s_ctrl.btn_lever_cfg : s_ctrl.btn_combo_cfg);
        } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
            if (i + 1 < s_ctrl.bot_cnt) zvp_ui_set_focus_obj(ui, s_ctrl.bot_cards[i + 1]);
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            trigger_bot_card(rt, s_ctrl.bot_cards[i]);
        }
        return true;
    }
    return false;
}

static void control_on_leave(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    (void)rt;
    if (s_ctrl.submode != ZVP_CTRL_SUB_HOME) {
        ctrl_return_home(ui, s_ctrl.btn_keys_cfg);
    }
}

static void control_reset_state(void)
{
    s_ctrl.submode = ZVP_CTRL_SUB_HOME;
    zvp_ui_keymap_subpage_reset();
}

const zvp_ui_page_ops_t g_zvp_ui_page_control = {
    .build             = control_build,
    .build_layers      = NULL,
    .refresh           = control_refresh,
    .sync_overlay      = NULL,
    .get_initial_focus = control_initial_focus,
    .on_key            = control_on_key,
    .handle_modal_key  = control_handle_modal_key,
    .on_leave          = control_on_leave,
    .reset_state       = control_reset_state,
};
