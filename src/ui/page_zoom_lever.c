#include "zvp_ui_internal.h"
#if ZVP_FEAT_NATIVE_TOUCH
#include "zvp_menu_touch.h"
#endif

typedef enum {
    ZVP_CTRL_SUB_HOME = 0,
#if ZVP_FEAT_ZOOM_LEVER
    ZVP_CTRL_SUB_PICKER,
#endif
} zvp_ctrl_sub_t;

typedef enum {
    ZVP_CTRL_ROW_ZOOM_W = 0,
    ZVP_CTRL_ROW_ZOOM_T,
    ZVP_CTRL_ROW_C1,
    ZVP_CTRL_ROW_FN_LONG,
    ZVP_CTRL_ROW_DIAL_DIR,
    ZVP_CTRL_ROW_DIAL_CENTER,
    ZVP_CTRL_ROW_SKIP_SQ,
    ZVP_CTRL_ROW_DEL_KEY,
} zvp_ctrl_row_kind_t;

typedef struct zvp_ctrl_ui_ctx {
    zvp_ctrl_sub_t submode;
    lv_obj_t      *home_box;

    /* 动态行列表（按启用的模块收口） */
    lv_obj_t           *row_btns[8];
    lv_obj_t           *row_vals[8];
    zvp_ctrl_row_kind_t row_kinds[8];
    int                 row_cnt;

    /* 动态底排开关卡列表（最多 3 卡：左滑滤镜 / 右滑姿势 / 原厂触控） */
    lv_obj_t *bot_cards[3];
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

#if ZVP_FEAT_ZOOM_LEVER
    /* 统一动作选择器二级子页 */
    lv_obj_t *sub_picker;
    lv_obj_t *btn_pk_back;
    lv_obj_t *lbl_pk_title;
    lv_obj_t *lbl_pk_info;
    lv_obj_t *pk_grid;
    lv_obj_t *pk_btns[ZVP_ZOOM_FUNC_COUNT];
    uint8_t   pk_order[ZVP_ZOOM_FUNC_COUNT];
    uint8_t   pk_order_cnt;
    uint8_t   pk_target; /* 0: W 端, 1: T 端, 2: Fn 长按, 3: 模式键 S&Q */
#endif
} zvp_ctrl_ui_ctx_t;

static zvp_ctrl_ui_ctx_t s_ctrl;

#if ZVP_FEAT_ZOOM_LEVER
static bool zoom_func_visible(zvp_zoom_func_t func)
{
#if !ZVP_FEAT_SAFETY_SHUTTER
    if (func == ZVP_ZOOM_FUNC_SAFETY_SHUTTER) {
        return false;
    }
#endif
#if !ZVP_FEAT_LUT
    if (func == ZVP_ZOOM_FUNC_LUT_DRAWER) {
        return false;
    }
#endif
#if !ZVP_FEAT_POSE_GUIDE
    if (func == ZVP_ZOOM_FUNC_POSE_GUIDE) {
        return false;
    }
#endif
#if !ZVP_FEAT_REC_LOCK
    if (func == ZVP_ZOOM_FUNC_AWB_LOCK) {
        return false;
    }
#endif
#if !ZVP_FEAT_FILE_SHARE
    if (func == ZVP_ZOOM_FUNC_FILE_SHARE) {
        return false;
    }
#endif
    /* 已删除的「虚拟C2 / 虚拟C3」槽位在 ZV-E10 上不存在，不可选 */
    return zvp_zoom_func_selectable(func);
}

static const char *zoom_func_ui_label(zvp_zoom_func_t func)
{
    return zvp_zoom_func_label(func, ZVP_TR(ZVP_LABEL_ZH, ZVP_LABEL_EN, ZVP_LABEL_VI, ZVP_LABEL_JA, ZVP_LABEL_TH, ZVP_LABEL_ID, ZVP_LABEL_TW));
}

static void toggle_dial_option(zvp_runtime_t *rt, int which);
static void picker_rebuild_for_target(uint8_t target);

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

static void ctrl_enter_picker(zvp_ui_t *ui, uint8_t target)
{
    s_ctrl.submode = ZVP_CTRL_SUB_PICKER;
    s_ctrl.pk_target = target;
    if (s_ctrl.home_box) lv_obj_add_flag(s_ctrl.home_box, LV_OBJ_FLAG_HIDDEN);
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
    s_ctrl.submode = ZVP_CTRL_SUB_HOME;
    if (s_ctrl.sub_picker) lv_obj_add_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_HIDDEN);
    if (s_ctrl.home_box) lv_obj_clear_flag(s_ctrl.home_box, LV_OBJ_FLAG_HIDDEN);
    zvp_ui_shell_set_submode(ui, false);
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
#endif /* ZVP_FEAT_ZOOM_LEVER */

static void trigger_c1_mode_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    zvp_c1_mode_t next = (rt->input.c1_mode == ZVP_C1_MODE_LONG_PRESS)
                             ? ZVP_C1_MODE_SHORT_EXCLUSIVE
                             : ZVP_C1_MODE_LONG_PRESS;
    zvp_input_set_c1_mode(&rt->input, next);
    zvp_runtime_save_prefs();
    zvp_logf("ui c1_mode(%s) -> %d", src ? src : "?", (int)next);
    zvp_ui_refresh(&rt->ui);
}

static void trigger_sq_action_cycle(zvp_runtime_t *rt, int delta, const char *src)
{
    if (!rt) return;
    static const zvp_sq_action_t k_sq_modes[] = {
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
    const int cnt = (int)(sizeof(k_sq_modes) / sizeof(k_sq_modes[0]));
    int cur = 0;
    for (int i = 0; i < cnt; ++i) {
        if (k_sq_modes[i] == rt->input.sq_action) {
            cur = i;
            break;
        }
    }
    int nxt = (cur + delta) % cnt;
    if (nxt < 0) nxt += cnt;
    zvp_input_set_sq_action(&rt->input, k_sq_modes[nxt]);
    zvp_runtime_save_prefs();
    zvp_logf("ui sq_action(%s) -> %d", src ? src : "?", (int)rt->input.sq_action);
    zvp_ui_refresh(&rt->ui);
}

static void trigger_del_action_cycle(zvp_runtime_t *rt, int delta, const char *src)
{
    if (!rt) return;
    static const zvp_sq_action_t k_del_modes[] = {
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
    const int cnt = (int)(sizeof(k_del_modes) / sizeof(k_del_modes[0]));
    int cur = 0;
    for (int i = 0; i < cnt; ++i) {
        if (k_del_modes[i] == rt->input.del_action) {
            cur = i;
            break;
        }
    }
    int nxt = (cur + delta) % cnt;
    if (nxt < 0) nxt += cnt;
    zvp_input_set_del_action(&rt->input, k_del_modes[nxt]);
    zvp_runtime_save_prefs();
    zvp_logf("ui del_action(%s) -> %d", src ? src : "?", (int)rt->input.del_action);
    zvp_ui_refresh(&rt->ui);
}

#if ZVP_FEAT_PALETTE || ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
static void trigger_fn_long_cycle(zvp_runtime_t *rt, int delta, const char *src)
{
    if (!rt) return;
    static const zvp_fn_long_mode_t k_modes[] = {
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
    const int cnt = (int)(sizeof(k_modes) / sizeof(k_modes[0]));
    int cur = 0;
    for (int i = 0; i < cnt; ++i) {
        if (k_modes[i] == rt->input.fn_long_mode) {
            cur = i;
            break;
        }
    }
    int nxt = (cur + delta) % cnt;
    if (nxt < 0) nxt += cnt;
    zvp_input_set_fn_long_mode(&rt->input, k_modes[nxt]);
    zvp_runtime_save_prefs();
    zvp_logf("ui fn_long(%s) -> mode=%d", src ? src : "?", (int)rt->input.fn_long_mode);
    zvp_ui_refresh(&rt->ui);
}
#endif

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

static void trigger_row_kind(zvp_ui_t *ui, zvp_runtime_t *rt, zvp_ctrl_row_kind_t kind, const char *src)
{
    (void)ui;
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
#endif
    case ZVP_CTRL_ROW_C1:
        trigger_c1_mode_toggle(rt, src);
        break;
    case ZVP_CTRL_ROW_SKIP_SQ:
#if ZVP_FEAT_ZOOM_LEVER
        ctrl_enter_picker(ui, 3u);
#else
        trigger_sq_action_cycle(rt, 1, src);
#endif
        break;
    case ZVP_CTRL_ROW_DEL_KEY:
#if ZVP_FEAT_ZOOM_LEVER
        ctrl_enter_picker(ui, 4u);
#else
        trigger_del_action_cycle(rt, 1, src);
#endif
        break;
#if ZVP_FEAT_PALETTE || ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
    case ZVP_CTRL_ROW_FN_LONG:
#if ZVP_FEAT_ZOOM_LEVER
        ctrl_enter_picker(ui, 2u);
#else
        trigger_fn_long_cycle(rt, 1, src);
#endif
        break;
#endif
    default:
        break;
    }
}

static void on_ctrl_row_clicked(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_ctrl.row_cnt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_ctrl.row_btns[idx]);
    trigger_row_kind(&rt->ui, rt, s_ctrl.row_kinds[idx], "touch");
}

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
    /* 允许 W / T 两端独立选择任意功能（含仅单端绑定虚拟模式拨盘） */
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
#endif /* ZVP_FEAT_ZOOM_LEVER */

static void add_ctrl_row(zvp_ctrl_row_kind_t kind, const char *title,
                         int32_t y, int32_t h, int32_t txt_y)
{
    int idx = s_ctrl.row_cnt;
    if (idx >= 8) return;

    lv_obj_t *r = lv_button_create(s_ctrl.home_box);
    lv_obj_set_pos(r, 16, y);
    lv_obj_set_size(r, 608, h);
    zvp_ui_style_m1_row(r);
    lv_obj_add_event_cb(r, on_ctrl_row_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)idx);

    lv_obj_t *lt = zvp_ui_make_label(r, title, &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt, 16, txt_y);

    lv_obj_t *lv = zvp_ui_make_label(r, "", &zvp_font_zh20, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(lv, 240, txt_y);
    lv_obj_set_width(lv, 350);
    lv_obj_set_style_text_align(lv, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(lv, LV_LABEL_LONG_CLIP);

    s_ctrl.row_btns[idx] = r;
    s_ctrl.row_vals[idx] = lv;
    s_ctrl.row_kinds[idx] = kind;
    s_ctrl.row_cnt++;
}

static void control_build(zvp_ui_t *ui, lv_obj_t *page)
{
    (void)ui;
    memset(&s_ctrl, 0, sizeof(s_ctrl));
    s_ctrl.submode = ZVP_CTRL_SUB_HOME;

    /* 1. 主页 */
    s_ctrl.home_box = lv_obj_create(page);
    lv_obj_set_pos(s_ctrl.home_box, 0, 0);
    lv_obj_set_size(s_ctrl.home_box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_ctrl.home_box, 0, 0);
    lv_obj_set_style_border_width(s_ctrl.home_box, 0, 0);
    lv_obj_set_style_pad_all(s_ctrl.home_box, 0, 0);
    lv_obj_clear_flag(s_ctrl.home_box, LV_OBJ_FLAG_SCROLLABLE);

    const int expected_rows = (ZVP_FEAT_ZOOM_LEVER ? 4 : 0) + 3 + ((ZVP_FEAT_PALETTE || ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE) ? 1 : 0);
    const int expected_bots = (ZVP_FEAT_LUT ? 1 : 0) +
                              (ZVP_FEAT_POSE_GUIDE ? 1 : 0) +
                              (ZVP_FEAT_NATIVE_TOUCH ? 1 : 0);
    const bool xdense  = (expected_rows >= 8);
    const bool dense   = (expected_rows >= 7);
    const bool compact = (expected_rows >= 5);
    const bool mid     = (!compact && expected_rows >= 3);
    const int32_t row_y0   = xdense ? 2 : (compact ? 4 : (mid ? 10 : 12));
    const int32_t row_h    = xdense ? 32 : (dense ? 35 : (compact ? 40 : (mid ? 54 : 60)));
    const int32_t row_step = xdense ? 34 : (dense ? 38 : (compact ? 44 : (mid ? 62 : 70)));
    const int32_t row_ty   = xdense ? 4 : (row_h - 24) / 2;

#if ZVP_FEAT_ZOOM_LEVER
    add_ctrl_row(ZVP_CTRL_ROW_ZOOM_W, ZVP_TR("变焦拨杆 W 端", "Zoom Lever W", "Cần zoom W", "ズームレバー W側", "ก้านซูมฝั่ง W", "Tuas Zoom W", "變焦撥杆 W 端"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);
    add_ctrl_row(ZVP_CTRL_ROW_ZOOM_T, ZVP_TR("变焦拨杆 T 端", "Zoom Lever T", "Cần zoom T", "ズームレバー T側", "ก้านซูมฝั่ง T", "Tuas Zoom T", "變焦撥杆 T 端"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);
#endif
    add_ctrl_row(ZVP_CTRL_ROW_C1, ZVP_TR("C1 按键唤醒", "C1 Hotkey", "Phím C1", "C1 キー起動", "ปุ่มลัด C1", "Tombol C1", "C1 按鍵喚醒"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);
#if ZVP_FEAT_PALETTE || ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
    add_ctrl_row(ZVP_CTRL_ROW_FN_LONG, ZVP_TR("Fn 键长按", "Fn Long Press", "Giữ Fn", "Fn キー長押し", "กด Fn ค้าง", "Tahan Tombol Fn", "Fn 鍵長按"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);
#endif
#if ZVP_FEAT_ZOOM_LEVER
    add_ctrl_row(ZVP_CTRL_ROW_DIAL_DIR, ZVP_TR("拨盘转向", "Dial Direction", "Chiều xoay", "ダイヤル回転方向", "ทิศทางวงแหวน", "Arah Dial", "撥盤轉向"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);
    add_ctrl_row(ZVP_CTRL_ROW_DIAL_CENTER, ZVP_TR("长按中央键", "Hold Center", "Giữ nút giữa", "中央ボタン長押し", "กดปุ่มกลางค้าง", "Tahan Tengah", "長按中央鍵"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);
#endif
    add_ctrl_row(ZVP_CTRL_ROW_SKIP_SQ, ZVP_TR("模式键 S&Q 自定义", "Mode S&Q Action", "Nút S&Q tùy chỉnh", "モード S&Q 割当", "กำหนดปุ่ม S&Q", "Aksi Mode S&Q", "模式鍵 S&Q 自訂"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);
    add_ctrl_row(ZVP_CTRL_ROW_DEL_KEY, ZVP_TR("删除键 · 长按原功能", "DEL · Hold: Native", "DEL · Giữ: Gốc", "削除 · 長押し純正", "DEL · กดค้างเดิม", "DEL · Tahan: Asli", "刪除鍵 · 長按原功能"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);

    const int32_t bot_w = (expected_bots == 3) ? 196 : ((expected_bots == 2) ? 299 : 608);
    const int32_t bot_y = xdense ? 276 : (dense ? 272 : (compact ? 268 : (row_y0 + s_ctrl.row_cnt * row_step + (mid ? 4 : 8))));
    const int32_t bot_h = xdense ? 90 : (dense ? 94 : (compact ? 96 : (mid ? (364 - bot_y) : 168)));
    const bool tall_bot = (bot_h >= 130);
    const int32_t bot_title_y = tall_bot ? 16 : 8;
    const int32_t bot_badge_y = dense ? 38 : (tall_bot ? 58 : 40);
    const int32_t bot_sub_y = dense ? 66 : (tall_bot ? 114 : 68);
    int bot_col = 0;
    (void)bot_w;
    (void)bot_y;
    (void)bot_h;
    (void)bot_title_y;
    (void)bot_badge_y;
    (void)bot_sub_y;
    (void)bot_col;

#if ZVP_FEAT_LUT
    {
        int32_t cx = 16 + bot_col * (bot_w + 10);
        s_ctrl.card_edge = lv_button_create(s_ctrl.home_box);
        lv_obj_set_pos(s_ctrl.card_edge, cx, bot_y);
        lv_obj_set_size(s_ctrl.card_edge, bot_w, bot_h);
        zvp_ui_style_m1_card(s_ctrl.card_edge, false);
        lv_obj_add_event_cb(s_ctrl.card_edge, on_edge_card_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lt_ed = zvp_ui_make_label(s_ctrl.card_edge,
                                            ZVP_TR("左滑滤镜抽屉", "Left Swipe LUT", "Vuốt trái LUT", "左スワイプでフィルタ", "ปัดซ้ายเปิดฟิลเตอร์", "Geser Kiri LUT", "左滑濾鏡抽屜"),
                                            &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_ed, 12, bot_title_y);
        lv_obj_set_width(lt_ed, bot_w - 20);
        lv_label_set_long_mode(lt_ed, LV_LABEL_LONG_CLIP);
        s_ctrl.badge_edge = zvp_ui_make_m1_badge(s_ctrl.card_edge, &s_ctrl.lbl_edge_badge);
        lv_obj_set_pos(s_ctrl.badge_edge, 12, bot_badge_y);
        lv_obj_t *ed_sub = zvp_ui_make_label(s_ctrl.card_edge,
                                             ZVP_TR("左缘内滑呼出滤镜", "Swipe from left", "Vuốt từ trái", "左端から内へスワイプ", "ปัดจากขอบซ้าย", "Geser dari kiri", "左緣內滑撥出濾鏡"),
                                             &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(ed_sub, 12, bot_sub_y);
        lv_obj_set_width(ed_sub, bot_w - 20);
        lv_label_set_long_mode(ed_sub, LV_LABEL_LONG_CLIP);
        s_ctrl.bot_cards[s_ctrl.bot_cnt++] = s_ctrl.card_edge;
        bot_col++;
    }
#endif

#if ZVP_FEAT_POSE_GUIDE
    {
        int32_t cx = 16 + bot_col * (bot_w + 10);
        s_ctrl.card_pose_edge = lv_button_create(s_ctrl.home_box);
        lv_obj_set_pos(s_ctrl.card_pose_edge, cx, bot_y);
        lv_obj_set_size(s_ctrl.card_pose_edge, bot_w, bot_h);
        zvp_ui_style_m1_card(s_ctrl.card_pose_edge, false);
        lv_obj_add_event_cb(s_ctrl.card_pose_edge, on_pose_edge_card_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lt_pe = zvp_ui_make_label(s_ctrl.card_pose_edge,
                                            ZVP_TR("右滑姿势引导", "Right Swipe Pose", "Vuốt phải Dáng", "右スワイプでポーズ", "ปัดขวาเปิดท่าโพส", "Geser Kanan Pose", "右滑姿勢引導"),
                                            &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_pe, 12, bot_title_y);
        lv_obj_set_width(lt_pe, bot_w - 20);
        lv_label_set_long_mode(lt_pe, LV_LABEL_LONG_CLIP);
        s_ctrl.badge_pose_edge = zvp_ui_make_m1_badge(s_ctrl.card_pose_edge, &s_ctrl.lbl_pose_edge_badge);
        lv_obj_set_pos(s_ctrl.badge_pose_edge, 12, bot_badge_y);
        lv_obj_t *pe_sub = zvp_ui_make_label(s_ctrl.card_pose_edge,
                                             ZVP_TR("右缘内滑开关姿势", "Swipe from right", "Vuốt từ phải", "右端から内へスワイプ", "ปัดจากขอบขวา", "Geser dari kanan", "右緣內滑開關姿勢"),
                                             &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(pe_sub, 12, bot_sub_y);
        lv_obj_set_width(pe_sub, bot_w - 20);
        lv_label_set_long_mode(pe_sub, LV_LABEL_LONG_CLIP);
        s_ctrl.bot_cards[s_ctrl.bot_cnt++] = s_ctrl.card_pose_edge;
        bot_col++;
    }
#endif

#if ZVP_FEAT_NATIVE_TOUCH
    {
        int32_t cx = 16 + bot_col * (bot_w + 10);
        s_ctrl.card_mtouch = lv_button_create(s_ctrl.home_box);
        lv_obj_set_pos(s_ctrl.card_mtouch, cx, bot_y);
        lv_obj_set_size(s_ctrl.card_mtouch, bot_w, bot_h);
        zvp_ui_style_m1_card(s_ctrl.card_mtouch, false);
        lv_obj_add_event_cb(s_ctrl.card_mtouch, on_mtouch_card_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lt_mt = zvp_ui_make_label(s_ctrl.card_mtouch,
                                            ZVP_TR("原厂菜单触控", "Menu/Fn Touch", "Chạm Menu gốc", "純正メニュータッチ", "แตะเมนูกล้อง", "Sentuh Menu/Fn", "原廠選單觸控"),
                                            &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_mt, 12, bot_title_y);
        lv_obj_set_width(lt_mt, bot_w - 20);
        lv_label_set_long_mode(lt_mt, LV_LABEL_LONG_CLIP);
        s_ctrl.badge_mtouch = zvp_ui_make_m1_badge(s_ctrl.card_mtouch, &s_ctrl.lbl_mtouch_badge);
        lv_obj_set_pos(s_ctrl.badge_mtouch, 12, bot_badge_y);
        s_ctrl.lbl_mtouch_desc = zvp_ui_make_label(s_ctrl.card_mtouch,
                                                   ZVP_TR("点滑操作原厂菜单", "Touch native menu", "Chạm menu gốc", "純正メニューをタッチ操作", "แตะเมนูเดิมได้", "Sentuh menu asli", "點滑操作原廠選單"),
                                                   &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(s_ctrl.lbl_mtouch_desc, 12, bot_sub_y);
        lv_obj_set_width(s_ctrl.lbl_mtouch_desc, bot_w - 20);
        lv_label_set_long_mode(s_ctrl.lbl_mtouch_desc, LV_LABEL_LONG_CLIP);
        s_ctrl.bot_cards[s_ctrl.bot_cnt++] = s_ctrl.card_mtouch;
        bot_col++;
    }
#endif

#if ZVP_FEAT_ZOOM_LEVER
    /* 2. 二级子页：变焦拨杆功能选择器 */
    s_ctrl.sub_picker = lv_obj_create(page);
    lv_obj_set_pos(s_ctrl.sub_picker, 0, 0);
    lv_obj_set_size(s_ctrl.sub_picker, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_ctrl.sub_picker, 0, 0);
    lv_obj_set_style_border_width(s_ctrl.sub_picker, 0, 0);
    lv_obj_set_style_pad_all(s_ctrl.sub_picker, 0, 0);
    lv_obj_clear_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *hdr = zvp_ui_make_m1_subhead(s_ctrl.sub_picker,
                                           ZVP_TR("变焦拨杆功能", "Zoom Lever", "Cần zoom", "ズームレバー割当", "ฟังก์ชันก้านซูม", "Tuas Zoom", "變焦撥杆功能"),
                                           on_pk_back_clicked, NULL,
                                           &s_ctrl.btn_pk_back, &s_ctrl.lbl_pk_info);
    s_ctrl.lbl_pk_title = lv_obj_get_child(hdr, 2);

    lv_obj_t *grid = lv_obj_create(s_ctrl.sub_picker);
    lv_obj_set_pos(grid, 16, 66);
    lv_obj_set_size(grid, 608, 352);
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
#endif /* ZVP_FEAT_ZOOM_LEVER */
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
        ZVP_ZOOM_FUNC_EXP_FOCUS,
        ZVP_ZOOM_FUNC_WB,
        ZVP_ZOOM_FUNC_AEL,
        ZVP_ZOOM_FUNC_AWB_LOCK,
        ZVP_ZOOM_FUNC_AF_MF,
        ZVP_ZOOM_FUNC_PEAKING,
        ZVP_ZOOM_FUNC_ZEBRA,
        ZVP_ZOOM_FUNC_MODE_DIAL, /* 替换原曝光模式P·A·S·M位置 */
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
        if (!zoom_func_visible(fn)) {
            continue;
        }
        pk_add_btn((uint32_t)fn, zoom_func_ui_label(fn));
    }
}
#endif /* ZVP_FEAT_ZOOM_LEVER */

static void control_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!rt || s_ctrl.row_cnt <= 0) return;

#if ZVP_FEAT_ZOOM_LEVER
    zvp_zoom_func_t wf = zoom_func_visible(rt->input.zoom_w_func)
                             ? rt->input.zoom_w_func
                             : ZVP_ZOOM_FUNC_STOCK;
    zvp_zoom_func_t tf = zoom_func_visible(rt->input.zoom_t_func)
                             ? rt->input.zoom_t_func
                             : ZVP_ZOOM_FUNC_STOCK;
#endif

    for (int i = 0; i < s_ctrl.row_cnt; ++i) {
        lv_obj_t *lv = s_ctrl.row_vals[i];
        switch (s_ctrl.row_kinds[i]) {
#if ZVP_FEAT_ZOOM_LEVER
        case ZVP_CTRL_ROW_ZOOM_W: {
            char wbuf[64];
            snprintf(wbuf, sizeof(wbuf), "%s >", zoom_func_ui_label(wf));
            zvp_ui_set_label_if_changed(lv, wbuf);
            lv_obj_set_style_text_color(lv, (wf != ZVP_ZOOM_FUNC_STOCK) ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB, 0);
            break;
        }
        case ZVP_CTRL_ROW_ZOOM_T: {
            char tbuf[64];
            snprintf(tbuf, sizeof(tbuf), "%s >", zoom_func_ui_label(tf));
            zvp_ui_set_label_if_changed(lv, tbuf);
            lv_obj_set_style_text_color(lv, (tf != ZVP_ZOOM_FUNC_STOCK) ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB, 0);
            break;
        }
        case ZVP_CTRL_ROW_DIAL_DIR:
            zvp_ui_set_label_if_changed(lv,
                                        rt->input.dial_reverse
                                            ? ZVP_TR("W 右转 / T 左转", "W right / T left", "W phải / T trái", "W 右 / T 左", "W ขวา / T ซ้าย", "W kanan / T kiri", "W 右轉 / T 左轉")
                                            : ZVP_TR("W 左转 / T 右转", "W left / T right", "W trái / T phải", "W 左 / T 右", "W ซ้าย / T ขวา", "W kiri / T kanan", "W 左轉 / T 右轉"));
            lv_obj_set_style_text_color(lv, ZVP_COLOR_WHITE, 0);
            break;
        case ZVP_CTRL_ROW_DIAL_CENTER: {
            bool center_supported = zvp_bridge_center_replay_available();
            zvp_ui_set_label_if_changed(lv,
                                        !center_supported
                                            ? ZVP_TR("不可用", "Unavailable", "Không có", "利用不可", "ไม่พร้อมใช้", "Tak tersedia", "不可用")
                                            : rt->input.dial_center_enabled
                                                  ? zoom_func_ui_label(ZVP_ZOOM_FUNC_MODE_DIAL)
                                                  : ZVP_TR("原厂功能", "Camera default", "Mặc định", "カメラ標準", "ค่าเดิมกล้อง", "Bawaan kamera", "原廠功能"));
            lv_obj_set_style_text_color(lv,
                                        !center_supported ? ZVP_COLOR_TEXT_SUB
                                                          : rt->input.dial_center_enabled
                                                                ? ZVP_COLOR_FOCUS_AMBER
                                                                : ZVP_COLOR_WHITE,
                                        0);
            break;
        }
#endif
        case ZVP_CTRL_ROW_C1: {
            bool c1_excl = (rt->input.c1_mode == ZVP_C1_MODE_SHORT_EXCLUSIVE);
            zvp_ui_set_label_if_changed(lv,
                                        c1_excl ? ZVP_TR("短按独占开关", "Short Tap", "Nhấn ngắn", "短押し専有", "กดสั้น", "Tekan Singkat", "短按獨佔開關")
                                                : ZVP_TR("长按 1s 呼出", "Hold 1s", "Giữ 1s", "1秒長押し", "กดค้าง 1 วิ", "Tahan 1d", "長按 1s 撥出"));
            lv_obj_set_style_text_color(lv, ZVP_COLOR_WHITE, 0);
            break;
        }
        case ZVP_CTRL_ROW_SKIP_SQ: {
            char sqbuf[64];
            snprintf(sqbuf, sizeof(sqbuf), "%s >", sq_action_ui_label(rt->input.sq_action));
            zvp_ui_set_label_if_changed(lv, sqbuf);
            lv_obj_set_style_text_color(lv,
                                        (rt->input.sq_action != ZVP_SQ_ACTION_OFF) ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_TEXT_SUB,
                                        0);
            break;
        }
        case ZVP_CTRL_ROW_DEL_KEY: {
            char dbuf[64];
            snprintf(dbuf, sizeof(dbuf), "%s >", del_action_ui_label(rt->input.del_action));
            zvp_ui_set_label_if_changed(lv, dbuf);
            lv_obj_set_style_text_color(lv,
                                        (rt->input.del_action != ZVP_SQ_ACTION_OFF) ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_TEXT_SUB,
                                        0);
            break;
        }
#if ZVP_FEAT_PALETTE || ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
        case ZVP_CTRL_ROW_FN_LONG: {
            char fnbuf[64];
            snprintf(fnbuf, sizeof(fnbuf), "%s >", fn_long_ui_label(rt->input.fn_long_mode));
            zvp_ui_set_label_if_changed(lv, fnbuf);
            lv_obj_set_style_text_color(lv,
                                        (rt->input.fn_long_mode != ZVP_FN_LONG_OFF) ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_TEXT_SUB,
                                        0);
            break;
        }
#endif
        default:
            break;
        }
    }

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
                     ? ZVP_TR("已激活 · 触摸 %u 次", "Active · %u hits", "Bật · %u lần", "有効 · タッチ %u 回", "ทำงาน · แตะ %u ครั้ง", "Aktif · %u ketuk", "已啟用 · 觸控 %u 次")
                     : ZVP_TR("恢复原厂无触控逻辑", "Stock non-touch menu", "Menu gốc", "純正非タッチへ戻す", "ใช้เมนูเดิมไม่แตะ", "Menu asli tanpa sentuh", "恢復原廠無觸控邏輯"),
                 (unsigned)mtf.events_handled);
        zvp_ui_set_label_if_changed(s_ctrl.lbl_mtouch_desc, mtbuf);
    }
#endif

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
        } else {
            zvp_zoom_func_t cur_f = (s_ctrl.pk_target == 0u) ? wf : tf;
            cur_idx = (uint32_t)cur_f;
            info_txt = zoom_func_ui_label(cur_f);
        }
        if (s_ctrl.lbl_pk_info) {
            zvp_ui_set_label_if_changed(s_ctrl.lbl_pk_info, info_txt);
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
    return (s_ctrl.row_cnt > 0) ? s_ctrl.row_btns[0] : NULL;
}

static bool control_handle_modal_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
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
        if (vis_cnt > 0) select_pk_item(ui, rt, (uint32_t)vis_idx[cur_vis]);
        return true;
    }
    if (act_mask & ZVP_ACT_DIAL_PREV) {
        if (cur_vis > 0) zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis - 1]]);
        else zvp_ui_set_focus_obj(ui, s_ctrl.btn_pk_back);
        return true;
    }
    if (act_mask & ZVP_ACT_DIAL_NEXT) {
        if (cur_vis + 1 < vis_cnt) zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis + 1]]);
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
        return true;
    }
    return false;
#else
    (void)ui;
    (void)rt;
    (void)act_mask;
    return false;
#endif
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
}

static bool control_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    lv_obj_t *cur = ui->focused_obj;

    for (int i = 0; i < s_ctrl.row_cnt; ++i) {
        if (cur == s_ctrl.row_btns[i]) {
            if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
                if (i == 0) zvp_ui_shell_focus_active_tab(ui);
                else zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[i - 1]);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
                if (i + 1 < s_ctrl.row_cnt) zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[i + 1]);
                else if (s_ctrl.bot_cnt > 0) zvp_ui_set_focus_obj(ui, s_ctrl.bot_cards[0]);
            } else if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) {
                trigger_row_kind(ui, rt, s_ctrl.row_kinds[i], "key");
            } else if (act_mask & ZVP_ACT_NAV_LEFT) {
#if ZVP_FEAT_PALETTE || ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
                if (s_ctrl.row_kinds[i] == ZVP_CTRL_ROW_FN_LONG) {
                    trigger_fn_long_cycle(rt, -1, "key_left");
                } else
#endif
                if (s_ctrl.row_kinds[i] == ZVP_CTRL_ROW_SKIP_SQ) {
                    trigger_sq_action_cycle(rt, -1, "key_left");
                } else if (s_ctrl.row_kinds[i] == ZVP_CTRL_ROW_DEL_KEY) {
                    trigger_del_action_cycle(rt, -1, "key_left");
                } else if (s_ctrl.row_kinds[i] == ZVP_CTRL_ROW_C1 ||
                    s_ctrl.row_kinds[i] == ZVP_CTRL_ROW_DIAL_DIR ||
                    s_ctrl.row_kinds[i] == ZVP_CTRL_ROW_DIAL_CENTER) {
                    trigger_row_kind(ui, rt, s_ctrl.row_kinds[i], "key_left");
                }
            }
            return true;
        }
    }

    for (int i = 0; i < s_ctrl.bot_cnt; ++i) {
        if (cur == s_ctrl.bot_cards[i]) {
            if (act_mask & ZVP_ACT_NAV_UP) {
                if (s_ctrl.row_cnt > 0) zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[s_ctrl.row_cnt - 1]);
                else zvp_ui_shell_focus_active_tab(ui);
            } else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
                if (i > 0) zvp_ui_set_focus_obj(ui, s_ctrl.bot_cards[i - 1]);
                else if (s_ctrl.row_cnt > 0) zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[s_ctrl.row_cnt - 1]);
                else zvp_ui_shell_focus_active_tab(ui);
            } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
                if (i + 1 < s_ctrl.bot_cnt) zvp_ui_set_focus_obj(ui, s_ctrl.bot_cards[i + 1]);
            } else if (act_mask & ZVP_ACT_NAV_ENTER) {
                trigger_bot_card(rt, s_ctrl.bot_cards[i]);
            }
            return true;
        }
    }
    return false;
}

static void control_on_leave(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    (void)ui;
    (void)rt;
#if ZVP_FEAT_ZOOM_LEVER
    if (s_ctrl.submode != ZVP_CTRL_SUB_HOME) {
        ctrl_exit_picker(ui);
    }
#endif
}

static void control_reset_state(void)
{
    s_ctrl.submode = ZVP_CTRL_SUB_HOME;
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
