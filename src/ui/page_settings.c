#include "zvp_ui_internal.h"
#if ZVP_FEAT_WIFI_SHELL
#include "../hal/zvp_hal.h"
#define ZVP_WS_UI_AUTO_FLAG "/log/zvp_wifi_shell.auto"
#endif

typedef struct zvp_sys_ui_ctx {
    lv_obj_t *card_flip;
    lv_obj_t *badge_flip;
    lv_obj_t *lbl_flip_badge;
    lv_obj_t *lbl_flip_desc;

    lv_obj_t *card_temp;
    lv_obj_t *badge_temp;
    lv_obj_t *lbl_temp_badge;

#if ZVP_FEAT_WIFI5G
    lv_obj_t *card_wifi;
    lv_obj_t *badge_wifi;
    lv_obj_t *lbl_wifi_badge;
    lv_obj_t *lbl_wifi_desc;
#endif

#if ZVP_FEAT_WIFI_SHELL
    lv_obj_t *card_wshell;
    lv_obj_t *badge_wshell;
    lv_obj_t *lbl_wshell_badge;
    lv_obj_t *lbl_wshell_desc;
#endif

    lv_obj_t *btn_recovery;
    lv_obj_t *lbl_rec_title;
    lv_obj_t *lbl_rec_status;
    lv_obj_t *lbl_gate;
} zvp_sys_ui_ctx_t;

static zvp_sys_ui_ctx_t s_sys;

static void trigger_auto_flip_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    zvp_input_set_auto_flip(&rt->input, !rt->input.auto_flip);
    zvp_runtime_save_prefs();
    zvp_logf("ui auto_flip(%s) -> %d", src ? src : "?", rt->input.auto_flip ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}

#if ZVP_FEAT_WIFI5G
static void trigger_wifi5g_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    bool next = !rt->wifi.enabled;
    zvp_wifi5g_set_armed(&rt->wifi, next);
    zvp_runtime_save_prefs();
    zvp_logf("ui wifi5g(%s) -> next=%d armed=%d state=%d",
             src ? src : "?", next ? 1 : 0, rt->wifi.armed_only ? 1 : 0, (int)rt->wifi.state);
    zvp_ui_refresh(&rt->ui);
}
#endif

static void trigger_temp_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    rt->temp_display_enabled = !rt->temp_display_enabled;
    zvp_runtime_save_prefs();
    zvp_logf("ui temp_overlay(%s) -> %d", src ? src : "?", rt->temp_display_enabled ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
    zvp_ui_sync_overlay(&rt->ui);
}

static void on_temp_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_ui_set_focus_obj(&rt->ui, s_sys.card_temp);
        trigger_temp_toggle(rt, "touch");
    }
}

#if ZVP_FEAT_WIFI_SHELL
static void trigger_wshell_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    bool next = !rt->wifi_shell.enabled;
    int rc = zvp_wifi_shell_set_enabled(&rt->wifi_shell, next);
    if (next && rc == 0) {
        static const char k_auto[] = "1\n";
        (void)zvp_hal_atomic_write_file("/log", ZVP_WS_UI_AUTO_FLAG, k_auto, sizeof(k_auto) - 1u);
    } else if (!next) {
        (void)zvp_hal_remove_file(ZVP_WS_UI_AUTO_FLAG);
    }
    zvp_logf("ui wifi_shell(%s) -> next=%d rc=%d state=%u",
             src ? src : "?", next ? 1 : 0, rc, (unsigned)rt->wifi_shell.state);
    zvp_ui_refresh(&rt->ui);
}

static void on_wshell_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_ui_set_focus_obj(&rt->ui, s_sys.card_wshell);
        trigger_wshell_toggle(rt, "touch");
    }
}
#endif

static void trigger_recovery(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
#if ZVP_FEAT_WIFI5G
    zvp_wifi5g_ctx_t *wifi_ptr = &rt->wifi;
#else
    zvp_wifi5g_ctx_t *wifi_ptr = NULL;
#endif
    zvp_recovery_phase_t ph = zvp_recovery_trigger(&rt->rec, wifi_ptr, zvp_monotonic_ms());
    zvp_logf("ui recovery(%s) -> phase=%d", src ? src : "?", (int)ph);
    zvp_ui_refresh(&rt->ui);
}

static void on_flip_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_ui_set_focus_obj(&rt->ui, s_sys.card_flip);
        trigger_auto_flip_toggle(rt, "touch");
    }
}

#if ZVP_FEAT_WIFI5G
static void on_wifi_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_ui_set_focus_obj(&rt->ui, s_sys.card_wifi);
        trigger_wifi5g_toggle(rt, "touch");
    }
}
#endif

static void on_recovery_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_ui_set_focus_obj(&rt->ui, s_sys.btn_recovery);
        trigger_recovery(rt, "touch");
    }
}

static void system_build(zvp_ui_t *ui, lv_obj_t *page)
{
    (void)ui;
    memset(&s_sys, 0, sizeof(s_sys));

    lv_obj_t *root = page;

    /* 1. 上排左：屏幕翻转自适应（无 Wi-Fi 5G 模块时占满通栏 608px） */
    const int32_t flip_w = ZVP_FEAT_WIFI5G ? 299 : 608;
    s_sys.card_flip = lv_button_create(root);
    lv_obj_set_pos(s_sys.card_flip, 16, 8);
    lv_obj_set_size(s_sys.card_flip, flip_w, 104);
    zvp_ui_style_m1_card(s_sys.card_flip, false);
    lv_obj_add_event_cb(s_sys.card_flip, on_flip_clicked, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lt_fl = zvp_ui_make_label(s_sys.card_flip,
                                        ZVP_TR("屏幕翻转自适应", "Auto Flip 180°", "Tự xoay 180°", "180°反転自動追従", "กลับจอ 180° อัตโนมัติ", "Putar Layar 180°", "螢幕翻轉自適應"),
                                        &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt_fl, 16, 10);
    s_sys.badge_flip = zvp_ui_make_m1_badge(s_sys.card_flip, &s_sys.lbl_flip_badge);
    lv_obj_set_pos(s_sys.badge_flip, 16, 42);

    s_sys.lbl_flip_desc = zvp_ui_make_label(s_sys.card_flip, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_sys.lbl_flip_desc, 16, 72);
    lv_obj_set_width(s_sys.lbl_flip_desc, flip_w - 32);
    lv_label_set_long_mode(s_sys.lbl_flip_desc, LV_LABEL_LONG_CLIP);

#if ZVP_FEAT_WIFI5G
    /* 2. 上排右：5GHz Wi-Fi (中国区) */
    s_sys.card_wifi = lv_button_create(root);
    lv_obj_set_pos(s_sys.card_wifi, 325, 8);
    lv_obj_set_size(s_sys.card_wifi, 299, 104);
    zvp_ui_style_m1_card(s_sys.card_wifi, false);
    lv_obj_add_event_cb(s_sys.card_wifi, on_wifi_clicked, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lt_wf = zvp_ui_make_label(s_sys.card_wifi,
                                        ZVP_TR("5GHz Wi-Fi (中国区)", "5GHz Wi-Fi (CN)", "Wi-Fi 5GHz (CN)", "5GHz Wi-Fi (中国)", "5GHz Wi-Fi (จีน)", "5GHz Wi-Fi (CN)", "5GHz Wi-Fi (中國區)"),
                                        &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt_wf, 16, 10);
    s_sys.badge_wifi = zvp_ui_make_m1_badge(s_sys.card_wifi, &s_sys.lbl_wifi_badge);
    lv_obj_set_pos(s_sys.badge_wifi, 16, 42);

    s_sys.lbl_wifi_desc = zvp_ui_make_label(s_sys.card_wifi, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_sys.lbl_wifi_desc, 16, 72);
    lv_obj_set_width(s_sys.lbl_wifi_desc, 267);
    lv_label_set_long_mode(s_sys.lbl_wifi_desc, LV_LABEL_LONG_CLIP);
#endif

    /* 2.5 温度浮窗（通栏） */
    s_sys.card_temp = lv_button_create(root);
    lv_obj_set_pos(s_sys.card_temp, 16, 120);
    lv_obj_set_size(s_sys.card_temp, 608, 42);
    zvp_ui_style_m1_card(s_sys.card_temp, false);
    lv_obj_add_event_cb(s_sys.card_temp, on_temp_clicked, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lt_tp = zvp_ui_make_label(s_sys.card_temp,
                                        ZVP_TR("温度浮窗 (常显机身/电源温度)", "Temp Overlay (Body / Battery)", "Nhiệt độ (Thân / Pin)", "温度表示 (本体/バッテリー)", "แสดงอุณหภูมิ (ตัว/แบต)", "Info Suhu (Bodi / Baterai)", "溫度浮窗 (常顯機身/電源溫度)"),
                                        &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt_tp, 16, 9);
    s_sys.badge_temp = zvp_ui_make_m1_badge(s_sys.card_temp, &s_sys.lbl_temp_badge);
    lv_obj_set_pos(s_sys.badge_temp, 520, 10);

#if ZVP_FEAT_WIFI_SHELL
    /* 2.8 Wi-Fi Debug Shell 开关（紧凑通栏，不遮挡安全复位与底栏） */
    s_sys.card_wshell = lv_button_create(root);
    lv_obj_set_pos(s_sys.card_wshell, 16, 168);
    lv_obj_set_size(s_sys.card_wshell, 608, 42);
    zvp_ui_style_m1_card(s_sys.card_wshell, false);
    lv_obj_add_event_cb(s_sys.card_wshell, on_wshell_clicked, LV_EVENT_CLICKED, NULL);

    s_sys.lbl_wshell_desc = zvp_ui_make_label(s_sys.card_wshell, "", &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_set_pos(s_sys.lbl_wshell_desc, 16, 10);
    lv_obj_set_width(s_sys.lbl_wshell_desc, 490);
    lv_label_set_long_mode(s_sys.lbl_wshell_desc, LV_LABEL_LONG_CLIP);
    s_sys.badge_wshell = zvp_ui_make_m1_badge(s_sys.card_wshell, &s_sys.lbl_wshell_badge);
    lv_obj_set_pos(s_sys.badge_wshell, 520, 10);
#endif

    /* 3. 中排通栏：安全复位（两步确认） */
    s_sys.btn_recovery = lv_button_create(root);
    lv_obj_set_pos(s_sys.btn_recovery, 16, ZVP_FEAT_WIFI_SHELL ? 216 : 170);
    lv_obj_set_size(s_sys.btn_recovery, 608, ZVP_FEAT_WIFI_SHELL ? 74 : 96);
    zvp_ui_style_m1_card(s_sys.btn_recovery, false);
    lv_obj_add_event_cb(s_sys.btn_recovery, on_recovery_clicked, LV_EVENT_CLICKED, NULL);

    s_sys.lbl_rec_title = zvp_ui_make_label(s_sys.btn_recovery,
                                            ZVP_TR("安全复位 (恢复全部默认设置)", "Safe Reset (Restore All Defaults)", "Đặt lại mặc định", "安全リセット (全設定を初期化)", "รีเซ็ตปลอดภัย (คืนค่าเดิมทั้งหมด)", "Reset Aman (Pulihkan Bawaan)", "安全復位 (恢復全部預設設定)"),
                                            &zvp_font_zh24, ZVP_COLOR_WHITE);
    lv_obj_set_pos(s_sys.lbl_rec_title, 18, 14);

    s_sys.lbl_rec_status = zvp_ui_make_label(s_sys.btn_recovery,
                                             ZVP_TR("待命 (需连续确认两次以防误触)", "Ready (Tap twice to confirm)", "Chờ (Chạm 2 lần)", "待機中 (誤操作防止のため2回タップ)", "พร้อม (แตะ 2 ครั้งเพื่อยืนยัน)", "Siap (Ketuk 2x untuk konfirmasi)", "待命 (需連續確認兩次以防誤觸)"),
                                             &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_sys.lbl_rec_status, 18, 54);
    lv_obj_set_width(s_sys.lbl_rec_status, 572);
    lv_label_set_long_mode(s_sys.lbl_rec_status, LV_LABEL_LONG_CLIP);

    /* 4. 底部不可聚焦卡控与开源门禁信息卡 */
    lv_obj_t *info_card = zvp_ui_make_panel(root, 16, ZVP_FEAT_WIFI_SHELL ? 296 : 272, 608, ZVP_FEAT_WIFI_SHELL ? 70 : 88, LV_OPA_COVER);
    lv_obj_set_style_bg_color(info_card, ZVP_COLOR_M1_CARD, 0);
    lv_obj_clear_flag(info_card, LV_OBJ_FLAG_CLICKABLE);

    s_sys.lbl_gate = zvp_ui_make_label(info_card,
                                       ZVP_TR("卡控门禁: 已插卡激活 · 放置 B:/ZVP_OFF 可临时禁用插件",
                                              "SD Gate: Active · Place B:/ZVP_OFF to disable plugin",
                                              "Thẻ đang bật · Tạo B:/ZVP_OFF để tắt plugin",
                                              "SDゲート: 有効 · B:/ZVP_OFF 配置で一時無効化",
                                              "SD Gate: ทำงาน · วาง B:/ZVP_OFF เพื่อปิดชั่วคราว", "SD Gate: Aktif · Taruh B:/ZVP_OFF untuk matikan plugin", "卡控門禁: 已插卡啟用 · 放置 B:/ZVP_OFF 可臨時禁用外掛"),
                                       &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_sys.lbl_gate, 16, 16);

    lv_obj_t *lbl_oss = zvp_ui_make_label(info_card,
                                          ZVP_TR("ZVE10-Plugin · 免费开源软件 · 严禁商业倒卖",
                                                 "ZVE10-Plugin · Free & Open Source · Not for Resale",
                                                 "ZVE10-Plugin · Mã nguồn mở miễn phí · Cấm bán lại",
                                                 "ZVE10-Plugin · 無料OSS · 商用転売禁止",
                                                 "ZVE10-Plugin · โอเพนซอร์สฟรี · ห้ามจำหน่ายต่อ", "ZVE10-Plugin · Sumber Terbuka Gratis · Dilarang Dijual", "ZVE10-Plugin · 免費開源軟體 · 嚴禁商業倒賣"),
                                          &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lbl_oss, 16, 48);
}

static void system_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!rt || !s_sys.card_flip) return;

    zvp_ui_set_m1_card_active(s_sys.card_flip, rt->input.auto_flip);
    zvp_ui_set_m1_badge(s_sys.badge_flip, s_sys.lbl_flip_badge,
                        rt->input.auto_flip ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON", "已開啟")
                                            : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"),
                        rt->input.auto_flip ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
    zvp_ui_set_label_if_changed(s_sys.lbl_flip_desc,
                                rt->input.auto_flip
                                    ? (rt->input.hw_flipped
                                           ? ZVP_TR("自动跟随 · 当前 180°", "Auto · Now 180°", "Tự động · 180°", "自動追従 · 現在 180°", "อัตโนมัติ · ตอนนี้ 180°", "Oto · Kini 180°", "自動跟隨 · 當前 180°")
                                           : ZVP_TR("自动跟随 · 当前正向", "Auto · Now Normal", "Tự động · Thường", "自動追従 · 現在 正立", "อัตโนมัติ · ตอนนี้ปกติ", "Oto · Kini Normal", "自動跟隨 · 當前正向"))
                                    : ZVP_TR("锁定正向不翻转", "Keep Normal", "Giữ nguyên", "正立固定 (反転なし)", "ล็อกแนวปกติ", "Tetap Normal", "鎖定正向不翻轉"));

    zvp_ui_set_m1_card_active(s_sys.card_temp, rt->temp_display_enabled);
    zvp_ui_set_m1_badge(s_sys.badge_temp, s_sys.lbl_temp_badge,
                        rt->temp_display_enabled ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON", "已開啟")
                                                 : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"),
                        rt->temp_display_enabled ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);

#if ZVP_FEAT_WIFI5G
    bool wifi_on = rt->wifi.enabled;
    bool wifi_active = wifi_on && (rt->wifi.state == ZVP_PATCH_ACTIVE);
    bool wifi_ready = wifi_on && rt->wifi.armed_only;
    zvp_ui_set_m1_card_active(s_sys.card_wifi, wifi_on);
    zvp_ui_set_m1_badge(s_sys.badge_wifi, s_sys.lbl_wifi_badge,
                        wifi_active ? ZVP_TR("已激活", "Active", "Đã kích", "有効", "ทำงาน", "Aktif", "已啟用")
                                    : (wifi_ready ? ZVP_TR("已就绪", "Ready", "Sẵn sàng", "待機", "พร้อม", "Siap", "已就緒")
                                                  : (wifi_on ? ZVP_TR("等待中", "Wait", "Đang chờ", "待機中", "รอ", "Tunggu", "等待中")
                                                             : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"))),
                        wifi_active ? ZVP_UI_TONE_GREEN
                                    : (wifi_on ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL));
    zvp_ui_set_label_if_changed(s_sys.lbl_wifi_desc,
                                wifi_active
                                    ? ZVP_TR("中国区 5GHz (XR76/143) 已激活", "CN 5GHz Active", "Đã bật 5GHz", "中国 5GHz (XR76/143) 有効", "เปิด 5GHz จีนแล้ว", "CN 5GHz Aktif", "中國區 5GHz (XR76/143) 已啟用")
                                    : (wifi_ready
                                           ? ZVP_TR("按需激活 · 启用 Wi-Fi 时生效", "Starts when Wi-Fi is used", "Bật khi dùng Wi-Fi", "Wi-Fi 起動時に自動有効化", "เปิดอัตโนมัติเมื่อใช้ Wi-Fi", "Aktif saat Wi-Fi dipakai", "按需啟用 · 啟用 Wi-Fi 時生效")
                                           : (wifi_on
                                                  ? ZVP_TR("等待网络服务加载后激活", "Waiting for NetService", "Đang chờ NetService", "NetService 読込待機中", "รอโหลด NetService", "Menunggu NetService", "等待網路服務載入後啟用")
                                                  : ZVP_TR("待机 (使用原厂 2.4GHz)", "Standby (Stock 2.4G)", "Chờ (2.4G gốc)", "待機 (純正 2.4GHz)", "รอใช้งาน (2.4G เดิม)", "Siaga (2.4G Bawaan)", "待機 (使用原廠 2.4GHz)"))));
#endif

#if ZVP_FEAT_WIFI_SHELL
    if (s_sys.card_wshell) {
        char ws_buf[96];
        zvp_wifi_shell_format_status(&rt->wifi_shell, ws_buf, sizeof(ws_buf));
        zvp_ui_tone_t ws_tone = ZVP_UI_TONE_NEUTRAL;
        if (rt->wifi_shell.enabled) {
            ws_tone = (rt->wifi_shell.state == ZVP_WS_STATE_LISTENING)
                          ? ZVP_UI_TONE_GREEN
                          : ((rt->wifi_shell.state == ZVP_WS_STATE_ERROR) ? ZVP_UI_TONE_RED : ZVP_UI_TONE_AMBER);
        }
        zvp_ui_set_m1_card_active(s_sys.card_wshell, rt->wifi_shell.enabled);
        zvp_ui_set_m1_badge(s_sys.badge_wshell, s_sys.lbl_wshell_badge,
                            rt->wifi_shell.enabled ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON", "已開啟")
                                                   : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"),
                            ws_tone);
        zvp_ui_set_label_if_changed(s_sys.lbl_wshell_desc, ws_buf);
    }
#endif

    if (rt->rec.phase == ZVP_REC_ARMED) {
        lv_obj_set_style_bg_color(s_sys.btn_recovery, ZVP_COLOR_TONE_RED_BG, 0);
        lv_obj_set_style_border_color(s_sys.btn_recovery, ZVP_COLOR_DANGER_RED, 0);
        lv_obj_set_style_text_color(s_sys.lbl_rec_title, ZVP_COLOR_DANGER_RED, 0);
        lv_obj_set_style_text_color(s_sys.lbl_rec_status, ZVP_COLOR_WHITE, 0);
        zvp_ui_set_label_if_changed(s_sys.lbl_rec_status,
                                    ZVP_TR("再次点击 / 按 OK 立即重置全部插件设置！",
                                           "Tap / Press OK again to RESET all settings!",
                                           "Nhấn OK lần nữa để ĐẶT LẠI!",
                                           "再度タップ / OK で全設定を初期化！",
                                           "แตะหรือกด OK อีกครั้งเพื่อรีเซ็ตทั้งหมด!", "Ketuk / Tekan OK lagi untuk RESET semua!", "再次點選 / 按 OK 立即重置全部外掛設定！"));
    } else if (rt->rec.phase == ZVP_REC_DONE) {
        lv_obj_set_style_bg_color(s_sys.btn_recovery, ZVP_COLOR_TONE_GREEN_BG, 0);
        lv_obj_set_style_border_color(s_sys.btn_recovery, ZVP_COLOR_EDIT_GREEN, 0);
        lv_obj_set_style_text_color(s_sys.lbl_rec_title, ZVP_COLOR_EDIT_GREEN, 0);
        lv_obj_set_style_text_color(s_sys.lbl_rec_status, ZVP_COLOR_WHITE, 0);
        zvp_ui_set_label_if_changed(s_sys.lbl_rec_status,
                                    ZVP_TR("已复位至出厂默认，建议重启相机生效",
                                           "Reset complete. Reboot camera to apply.",
                                           "Đã đặt lại. Hãy khởi động lại.",
                                           "初期化完了。再起動して反映してください",
                                           "รีเซ็ตเสร็จสิ้น กรุณารีสตาร์ทกล้อง", "Reset selesai. Reboot kamera untuk menerapkan.", "已復位至出廠預設，建議重啟相機生效"));
    } else {
        lv_obj_set_style_bg_color(s_sys.btn_recovery, ZVP_COLOR_M1_CARD, 0);
        lv_obj_set_style_border_color(s_sys.btn_recovery, ZVP_COLOR_M1_BORDER, 0);
        lv_obj_set_style_text_color(s_sys.lbl_rec_title, ZVP_COLOR_WHITE, 0);
        lv_obj_set_style_text_color(s_sys.lbl_rec_status, ZVP_COLOR_TEXT_SUB, 0);
        zvp_ui_set_label_if_changed(s_sys.lbl_rec_status,
                                    ZVP_TR("待命 (清除 prefs / Wi-Fi 5G / 拨杆映射，保留 SD 卡滤镜包)",
                                           "Ready (Clears prefs, Wi-Fi & keys; keeps SD LUTs)",
                                           "Chờ (Xóa cấu hình, giữ LUT trên thẻ)",
                                           "待機 (設定・Wi-Fi・キーを初期化、SD LUTは保持)",
                                           "พร้อม (ล้างตั้งค่า/Wi-Fi/ปุ่ม คง LUT บน SD)", "Siap (Hapus prefs, Wi-Fi & tombol; LUT SD aman)", "待命 (清除 prefs / Wi-Fi 5G / 撥杆對映，保留 SD 卡濾鏡包)"));
    }
}

static lv_obj_t *system_initial_focus(void)
{
    return s_sys.card_flip;
}

static bool system_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    lv_obj_t *cur = ui->focused_obj;

    if (cur == s_sys.card_flip) {
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_shell_focus_active_tab(ui);
#if ZVP_FEAT_WIFI5G
        else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sys.card_wifi);
#else
        else if (act_mask & ZVP_ACT_DIAL_NEXT) zvp_ui_set_focus_obj(ui, s_sys.card_temp);
#endif
        else if (act_mask & ZVP_ACT_NAV_DOWN) zvp_ui_set_focus_obj(ui, s_sys.card_temp);
        else if (act_mask & ZVP_ACT_NAV_ENTER) trigger_auto_flip_toggle(rt, "key");
        return true;
    }
#if ZVP_FEAT_WIFI5G
    if (cur == s_sys.card_wifi) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_shell_focus_active_tab(ui);
        else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sys.card_flip);
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sys.card_temp);
        else if (act_mask & ZVP_ACT_NAV_ENTER) trigger_wifi5g_toggle(rt, "key");
        return true;
    }
#endif
    if (cur == s_sys.card_temp) {
#if ZVP_FEAT_WIFI5G
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_sys.card_flip);
        else if (act_mask & ZVP_ACT_DIAL_PREV) zvp_ui_set_focus_obj(ui, s_sys.card_wifi);
#else
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sys.card_flip);
#endif
#if ZVP_FEAT_WIFI_SHELL
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sys.card_wshell);
#else
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sys.btn_recovery);
#endif
        else if (act_mask & ZVP_ACT_NAV_ENTER) trigger_temp_toggle(rt, "key");
        return true;
    }
#if ZVP_FEAT_WIFI_SHELL
    if (cur == s_sys.card_wshell) {
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sys.card_temp);
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sys.btn_recovery);
        else if (act_mask & ZVP_ACT_NAV_ENTER) trigger_wshell_toggle(rt, "key");
        return true;
    }
#endif
    if (cur == s_sys.btn_recovery) {
#if ZVP_FEAT_WIFI_SHELL
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sys.card_wshell);
#else
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sys.card_temp);
#endif
        else if (act_mask & ZVP_ACT_NAV_ENTER) trigger_recovery(rt, "key");
        return true;
    }
    return false;
}

const zvp_ui_page_ops_t g_zvp_ui_page_system = {
    .build             = system_build,
    .build_layers      = NULL,
    .refresh           = system_refresh,
    .sync_overlay      = NULL,
    .get_initial_focus = system_initial_focus,
    .on_key            = system_on_key,
    .handle_modal_key  = NULL,
    .on_leave          = NULL,
    .reset_state       = NULL,
};
