#include "zvp_ui_internal.h"

#if ZVP_FEAT_ZOOM_LEVER
void zvp_ui_rack_fmt_dist(int32_t fd, bool valid, char *buf, size_t cap)
{
    if (!buf || cap == 0u) return;
    if (!valid || fd <= 0) {
        snprintf(buf, cap, "--");
    } else if (fd >= 100000) {
        snprintf(buf, cap, "INF");
    } else {
        uint32_t cm = (uint32_t)((fd + 5) / 10);
        snprintf(buf, cap, "%u.%02um", (unsigned)(cm / 100u), (unsigned)(cm % 100u));
    }
}
#endif

#if ZVP_FEAT_RACK_FOCUS

typedef struct zvp_rack_hud_ctx {
    lv_obj_t *win;
    lv_obj_t *lbl_live;
    lv_obj_t *btn_spd;
    lv_obj_t *lbl_spd;
    lv_obj_t *btn_close;
    lv_obj_t *btn_set_a;
    lv_obj_t *lbl_set_a;
    lv_obj_t *btn_set_b;
    lv_obj_t *lbl_set_b;
    lv_obj_t *btn_go;
    lv_obj_t *lbl_go;
    bool      shown;
} zvp_rack_hud_ctx_t;

static zvp_rack_hud_ctx_t s_rack;

static uint8_t rack_pick_next_target(const zvp_runtime_t *rt)
{
    if (!rt || !rt->rack_a_valid || !rt->rack_b_valid) {
        return 0u;
    }
    if (rt->rack_last_target == 2u) {
        return 1u;
    }
    if (rt->rack_last_target == 1u) {
        return 2u;
    }
    if (rt->rack_live_fd_valid && rt->rack_live_fd > 0) {
        int64_t da = (int64_t)rt->rack_a_fd - (int64_t)rt->rack_live_fd;
        int64_t db = (int64_t)rt->rack_b_fd - (int64_t)rt->rack_live_fd;
        if (da < 0) da = -da;
        if (db < 0) db = -db;
        return (db >= da) ? 2u : 1u;
    }
    return 2u;
}

static void on_rack_spd_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_rack_cycle_speed(rt);
    }
}

static void on_rack_close_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        if (rt->rack_running) {
            zvp_rack_stop(rt, 0u);
        }
        rt->rack_hud_visible = false;
        zvp_ui_refresh(&rt->ui);
        zvp_ui_sync_overlay(&rt->ui);
    }
}

static void on_rack_a_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_rack_set_point(rt, false);
    }
}

static void on_rack_b_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_rack_set_point(rt, true);
    }
}

static void on_rack_go_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (rt->rack_running) {
        zvp_rack_stop(rt, 0u);
    } else {
        zvp_rack_trigger_pull(rt, 0u);
    }
}

static void rack_build_action_btn(lv_obj_t *parent,
                                  int32_t x,
                                  lv_obj_t **out_btn,
                                  lv_obj_t **out_lbl,
                                  zvp_ui_tone_t tone,
                                  lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_pos(btn, x, 41);
    lv_obj_set_size(btn, 138, 39);
    zvp_ui_style_m1_mini_btn(btn, tone);
    lv_obj_set_style_radius(btn, 6, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl = zvp_ui_make_label(btn, "", &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_set_width(lbl, 126);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
    lv_obj_center(lbl);

    *out_btn = btn;
    *out_lbl = lbl;
}

void zvp_ui_overlay_rack_build(zvp_ui_t *ui, lv_obj_t *scr)
{
    (void)ui;
    memset(&s_rack, 0, sizeof(s_rack));
    if (!scr) return;

    /* 紧凑底部浮窗 (100, 336, 440x86)：面积缩减约 60%，两侧留宽取景视野并避开 y>=428 原厂参数栏 */
    s_rack.win = lv_obj_create(scr);
    lv_obj_set_pos(s_rack.win, ZVP_RACK_HUD_X, ZVP_RACK_HUD_Y);
    lv_obj_set_size(s_rack.win, ZVP_RACK_HUD_W, ZVP_RACK_HUD_H);
    lv_obj_set_style_bg_color(s_rack.win, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(s_rack.win, 170, 0);
    lv_obj_set_style_border_width(s_rack.win, 1, 0);
    lv_obj_set_style_border_color(s_rack.win, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_border_opa(s_rack.win, ZVP_UI_OPA_B1_DIVIDER, 0);
    lv_obj_set_style_radius(s_rack.win, 8, 0);
    lv_obj_set_style_shadow_width(s_rack.win, 0, 0);
    lv_obj_set_style_pad_all(s_rack.win, 0, 0);
    lv_obj_clear_flag(s_rack.win, LV_OBJ_FLAG_SCROLLABLE);

    s_rack.lbl_live = zvp_ui_make_label(s_rack.win, "A-B Focus", &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_set_pos(s_rack.lbl_live, 10, 8);
    lv_obj_set_width(s_rack.lbl_live, 220);
    lv_label_set_long_mode(s_rack.lbl_live, LV_LABEL_LONG_CLIP);

    s_rack.btn_spd = lv_button_create(s_rack.win);
    lv_obj_set_pos(s_rack.btn_spd, 236, 5);
    lv_obj_set_size(s_rack.btn_spd, 134, 28);
    zvp_ui_style_m1_mini_btn(s_rack.btn_spd, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_rack.btn_spd, on_rack_spd_clicked, LV_EVENT_CLICKED, NULL);
    s_rack.lbl_spd = zvp_ui_make_label(s_rack.btn_spd, "Slower", &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_width(s_rack.lbl_spd, 126);
    lv_obj_set_style_text_align(s_rack.lbl_spd, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_rack.lbl_spd, LV_LABEL_LONG_CLIP);
    lv_obj_center(s_rack.lbl_spd);

    s_rack.btn_close = lv_button_create(s_rack.win);
    lv_obj_set_pos(s_rack.btn_close, 376, 5);
    lv_obj_set_size(s_rack.btn_close, 56, 28);
    zvp_ui_style_m1_mini_btn(s_rack.btn_close, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_rack.btn_close, on_rack_close_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_x = zvp_ui_make_label(s_rack.btn_close,
                                        ZVP_TR("隐藏", "Hide", "Ẩn", "隠す", "ซ่อน", "Tutup", "隱藏"),
                                        &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lbl_x);

    (void)zvp_ui_make_divider(s_rack.win, 8, 36, ZVP_RACK_HUD_W - 16, 1, ZVP_UI_OPA_B1_DIVIDER);

    rack_build_action_btn(s_rack.win, 8,   &s_rack.btn_set_a, &s_rack.lbl_set_a, ZVP_UI_TONE_NEUTRAL, on_rack_a_clicked);
    rack_build_action_btn(s_rack.win, 151, &s_rack.btn_set_b, &s_rack.lbl_set_b, ZVP_UI_TONE_NEUTRAL, on_rack_b_clicked);
    rack_build_action_btn(s_rack.win, 294, &s_rack.btn_go,    &s_rack.lbl_go,    ZVP_UI_TONE_AMBER,   on_rack_go_clicked);

    lv_obj_add_flag(s_rack.win, LV_OBJ_FLAG_HIDDEN);
}

void zvp_ui_overlay_rack_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!s_rack.win || !rt) return;

    char dbuf[20], live_txt[64], spd_buf[40];
    zvp_ui_rack_fmt_dist(rt->rack_live_fd, rt->rack_live_fd_valid, dbuf, sizeof(dbuf));

    lv_color_t live_col = ZVP_COLOR_WHITE;
    if (!rt->rack_live_elec && !rt->rack_live_fm_valid && rt->rack_last_poll_ms != 0u) {
        snprintf(live_txt, sizeof(live_txt), "%s",
                 ZVP_TR("请安装电子对焦镜头", "Attach AF/MF Lens", "Gắn lens AF/MF",
                        "AF/MFレンズ未装着", "โปรดติดเลนส์ AF/MF", "Pasang Lensa AF/MF", "請安裝電子對焦鏡頭"));
        live_col = ZVP_COLOR_DANGER_RED;
    } else if ((rt->rack_live_fm_valid && rt->rack_live_fm != 1) || rt->rack_state == 3u) {
        snprintf(live_txt, sizeof(live_txt), "%s",
                 ZVP_TR("请先切换相机为 MF", "Switch Camera to MF", "Chuyển sang MF",
                        "カメラをMFへ切替", "ปรับกล้องเป็น MF ก่อน", "Ubah Kamera ke MF", "請先切換相機為 MF"));
        live_col = ZVP_COLOR_DANGER_RED;
    } else if (rt->rack_running) {
        snprintf(live_txt, sizeof(live_txt), "%s %s",
                 (rt->rack_target == 1u)
                     ? ZVP_TR("正在拉向 A:", "Moving to A:", "Đang về A:", "Aへ移動中:", "กำลังไป A:", "Menuju A:", "正在拉向 A:")
                     : ZVP_TR("正在拉向 B:", "Moving to B:", "Đang về B:", "Bへ移動中:", "กำลังไป B:", "Menuju B:", "正在拉向 B:"),
                 dbuf);
        live_col = ZVP_COLOR_EDIT_GREEN;
    } else if (rt->rack_state == 2u && rt->rack_msg_until_ms != 0u) {
        snprintf(live_txt, sizeof(live_txt), "%s %s",
                 (rt->rack_target == 1u)
                     ? ZVP_TR("已到位 A:", "Reached A:", "Đã tới A:", "A到達:", "ถึง A แล้ว:", "Tiba di A:", "已到位 A:")
                     : ZVP_TR("已到位 B:", "Reached B:", "Đã tới B:", "B到達:", "ถึง B แล้ว:", "Tiba di B:", "已到位 B:"),
                 dbuf);
        live_col = ZVP_COLOR_EDIT_GREEN;
    } else if (rt->rack_state == 5u && rt->rack_msg_until_ms != 0u) {
        snprintf(live_txt, sizeof(live_txt), "%s (%s)",
                 ZVP_TR("无法继续移动", "Stopped at Limit", "Chạm giới hạn", "限界停止", "สุดระยะเลนส์", "Berhenti Mentok", "無法繼續移動"),
                 dbuf);
        live_col = ZVP_COLOR_DANGER_RED;
    } else if (rt->rack_state == 6u && rt->rack_msg_until_ms != 0u) {
        snprintf(live_txt, sizeof(live_txt), "Error %d", rt->rack_err);
        live_col = ZVP_COLOR_DANGER_RED;
    } else if (rt->rack_state == 7u && rt->rack_msg_until_ms != 0u) {
        snprintf(live_txt, sizeof(live_txt), "%s",
                 ZVP_TR("请先记录 A 点和 B 点", "Save Point A & B first", "Đặt điểm A & B trước",
                        "先にAとBを記録", "ตั้งจุด A และ B ก่อน", "Simpan A & B dulu", "請先記錄 A 點和 B 點"));
        live_col = ZVP_COLOR_FOCUS_AMBER;
    } else {
        snprintf(live_txt, sizeof(live_txt), "%s %s",
                 ZVP_TR("当前焦点:", "Current Focus:", "Nét hiện tại:", "現在位置:", "ระยะปัจจุบัน:", "Fokus Saat Ini:", "當前焦點:"),
                 dbuf);
        live_col = rt->rack_live_fd_valid ? ZVP_COLOR_WHITE : ZVP_COLOR_TEXT_SUB;
    }
    zvp_ui_set_label_if_changed(s_rack.lbl_live, live_txt);
    lv_obj_set_style_text_color(s_rack.lbl_live, live_col, 0);

    zvp_label_lang_t lang = ZVP_TR(ZVP_LABEL_ZH, ZVP_LABEL_EN, ZVP_LABEL_VI, ZVP_LABEL_JA, ZVP_LABEL_TH, ZVP_LABEL_ID, ZVP_LABEL_TW);
    snprintf(spd_buf, sizeof(spd_buf), "%s", zvp_zoom_focus_speed_label(rt->rack_speed, lang));
    zvp_ui_set_label_if_changed(s_rack.lbl_spd, spd_buf);

    /* Point A */
    if (rt->rack_a_valid) {
        char da[16], abuf[24];
        zvp_ui_rack_fmt_dist(rt->rack_a_fd, true, da, sizeof(da));
        snprintf(abuf, sizeof(abuf), "A: %s", da);
        zvp_ui_set_mini_btn_tone(s_rack.btn_set_a,
                                 (rt->rack_last_target == 1u && !rt->rack_running) ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_AMBER);
        zvp_ui_set_label_if_changed(s_rack.lbl_set_a, abuf);
    } else {
        zvp_ui_set_mini_btn_tone(s_rack.btn_set_a, ZVP_UI_TONE_NEUTRAL);
        zvp_ui_set_label_if_changed(s_rack.lbl_set_a,
                                    ZVP_TR("保存 A 点", "Save Point A", "Lưu Điểm A",
                                           "A を保存", "บันทึกจุด A", "Simpan A", "儲存 A 點"));
    }

    /* Point B */
    if (rt->rack_b_valid) {
        char db[16], bbuf[24];
        zvp_ui_rack_fmt_dist(rt->rack_b_fd, true, db, sizeof(db));
        snprintf(bbuf, sizeof(bbuf), "B: %s", db);
        zvp_ui_set_mini_btn_tone(s_rack.btn_set_b,
                                 (rt->rack_last_target == 2u && !rt->rack_running) ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_AMBER);
        zvp_ui_set_label_if_changed(s_rack.lbl_set_b, bbuf);
    } else {
        zvp_ui_set_mini_btn_tone(s_rack.btn_set_b, ZVP_UI_TONE_NEUTRAL);
        zvp_ui_set_label_if_changed(s_rack.lbl_set_b,
                                    ZVP_TR("保存 B 点", "Save Point B", "Lưu Điểm B",
                                           "B を保存", "บันทึกจุด B", "Simpan B", "儲存 B 點"));
    }

    /* Pull / Stop */
    if (rt->rack_running) {
        zvp_ui_set_mini_btn_tone(s_rack.btn_go, ZVP_UI_TONE_RED);
        zvp_ui_set_label_if_changed(s_rack.lbl_go, ZVP_TR("停止", "STOP", "DỪNG", "停止", "หยุด", "STOP", "停止"));
        lv_obj_set_style_text_color(s_rack.lbl_go, ZVP_COLOR_DANGER_RED, 0);
    } else {
        uint8_t next_t = rack_pick_next_target(rt);
        if (next_t == 1u) {
            zvp_ui_set_mini_btn_tone(s_rack.btn_go, ZVP_UI_TONE_AMBER);
            zvp_ui_set_label_if_changed(s_rack.lbl_go,
                                        ZVP_TR("拉向 A", "Pull to A", "Kéo về A", "A へ移動", "ดึงไป A", "Tarik ke A", "拉向 A"));
            lv_obj_set_style_text_color(s_rack.lbl_go, ZVP_COLOR_FOCUS_AMBER, 0);
        } else if (next_t == 2u) {
            zvp_ui_set_mini_btn_tone(s_rack.btn_go, ZVP_UI_TONE_AMBER);
            zvp_ui_set_label_if_changed(s_rack.lbl_go,
                                        ZVP_TR("拉向 B", "Pull to B", "Kéo về B", "B へ移動", "ดึงไป B", "Tarik ke B", "拉向 B"));
            lv_obj_set_style_text_color(s_rack.lbl_go, ZVP_COLOR_FOCUS_AMBER, 0);
        } else {
            zvp_ui_set_mini_btn_tone(s_rack.btn_go, ZVP_UI_TONE_NEUTRAL);
            zvp_ui_set_label_if_changed(s_rack.lbl_go,
                                        ZVP_TR("等待中", "Ready", "Chờ", "待機", "รอ", "Siap", "等待中"));
            lv_obj_set_style_text_color(s_rack.lbl_go, ZVP_COLOR_TEXT_SUB, 0);
        }
    }
}

void zvp_ui_overlay_rack_sync(zvp_ui_t *ui, bool show_rack)
{
    if (!s_rack.win) return;
    if (show_rack) {
        if (!s_rack.shown) {
            s_rack.shown = true;
            lv_obj_clear_flag(s_rack.win, LV_OBJ_FLAG_HIDDEN);
        }
        zvp_ui_overlay_rack_refresh(ui, zvp_runtime_get());
    } else if (s_rack.shown) {
        s_rack.shown = false;
        lv_obj_add_flag(s_rack.win, LV_OBJ_FLAG_HIDDEN);
    }
}

#endif /* ZVP_FEAT_RACK_FOCUS */
