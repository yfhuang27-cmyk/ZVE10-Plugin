#include "zvp_ui_internal.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

#if ZVP_FEAT_FILE_SHARE

#if !defined(ZVP_HOST_TEST)
#include <pthread.h>
#include <dlfcn.h>
__asm__(".symver dlsym, dlsym@GLIBC_2.4");
typedef int (*fn_pt_create_t)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
typedef int (*fn_pt_detach_t)(pthread_t);
typedef int (*fn_pt_attr_init_t)(pthread_attr_t *);
typedef int (*fn_pt_attr_setstack_t)(pthread_attr_t *, size_t);
typedef int (*fn_pt_attr_destroy_t)(pthread_attr_t *);
#endif

typedef struct zvp_share_ui_ctx {
    lv_obj_t *sub_win;
    void    (*on_back)(zvp_ui_t *ui);
    bool      sub_open;

    lv_obj_t *btn_back;
    lv_obj_t *badge_state;
    lv_obj_t *lbl_state;
    lv_obj_t *btn_toggle;
    lv_obj_t *lbl_toggle;

    lv_obj_t *lbl_status;
    lv_obj_t *lbl_metrics;

    lv_obj_t *btn_wifi_mode;
    lv_obj_t *lbl_wifi_mode_val;

    lv_obj_t *btn_router;
    lv_obj_t *lbl_router_val;

    lv_obj_t *btn_channel;
    lv_obj_t *lbl_channel_val;

    lv_obj_t *btn_qr;
    lv_obj_t *lbl_qr_val;

    lv_obj_t *btn_ftp_auto;
    lv_obj_t *lbl_ftp_auto_val;
    lv_obj_t *btn_ftp_dest;
    lv_obj_t *lbl_ftp_dest_val;
    lv_obj_t *btn_ftp_wm;
    lv_obj_t *lbl_ftp_wm_val;
    lv_obj_t *btn_ftp_live;
    lv_obj_t *lbl_ftp_live_val;

    lv_obj_t *btn_auto_start;
    lv_obj_t *lbl_auto_start_val;

    lv_obj_t *btn_ftp_push;
    lv_obj_t *lbl_ftp_push_title;
    lv_obj_t *lbl_ftp_push_val;

    lv_obj_t *btn_pb_send;
    lv_obj_t *lbl_pb_send_val;
    lv_obj_t *btn_pb_batch;
    lv_obj_t *lbl_pb_batch_val;

    /* 二维码弹窗（按需创建、关闭即销毁） */
    lv_obj_t *qr_modal;
    lv_obj_t *qr_wifi;
    lv_obj_t *qr_url;
    lv_obj_t *qr_close_btn;

    /* 批量多选投送弹窗（按最新倒序分页，支持 JPG/ARW/MP4 混选直发） */
    lv_obj_t *pick_modal;
    lv_obj_t *pick_btn_back;
    lv_obj_t *pick_btn_filter;
    lv_obj_t *pick_lbl_filter;
    lv_obj_t *pick_btn_prev;
    lv_obj_t *pick_lbl_page;
    lv_obj_t *pick_btn_next;
    lv_obj_t *pick_btn_all;
    lv_obj_t *pick_lbl_all;
    lv_obj_t *pick_rows[7];
    lv_obj_t *pick_row_chk[7];
    lv_obj_t *pick_row_tag[7];
    lv_obj_t *pick_row_name[7];
    lv_obj_t *pick_row_meta[7];
    lv_obj_t *pick_lbl_status;
    lv_obj_t *pick_btn_phone;
    lv_obj_t *pick_lbl_phone;
    lv_obj_t *pick_btn_disk;
    lv_obj_t *pick_lbl_disk;
    zvp_share_media_vec_t pick_vec;
    uint16_t  pick_filt_idx[ZVP_SHARE_MAX_MEDIA];
    uint8_t   pick_sel[ZVP_SHARE_MAX_MEDIA];
    uint32_t  pick_filt_cnt;
    uint32_t  pick_page;
    uint32_t  pick_sel_cnt;
    uint8_t   pick_filter; /* 0=全部, 1=JPG, 2=MP4, 3=ARW */

    /* 插件内选路由器弹窗（扫描列表 + SD导入） */
    lv_obj_t *ap_modal;
    lv_obj_t *ap_list;
    lv_obj_t *ap_lbl_hint;
    lv_obj_t *ap_btn_back;
    lv_obj_t *ap_btn_sd;
    lv_obj_t *ap_btn_scan;
    lv_obj_t *ap_lbl_scan;
    lv_obj_t *ap_rows[ZVP_SHARE_MAX_SCAN_APS];
    uint32_t  ap_row_cnt;
    volatile bool scan_busy;
    volatile bool scan_dirty;
    volatile int  scan_last_rc;

    /* 轻量密码软键盘（基于 LV_USE_BUTTONMATRIX，零依赖 LV_USE_KEYBOARD） */
    lv_obj_t *kb_modal;
    lv_obj_t *kb_lbl_title;
    lv_obj_t *kb_lbl_pwd;
    lv_obj_t *kb_btnm;
    uint8_t   kb_mode; /* 0=小写 1=大写 2=数字符号 */
    char      kb_ssid[33];
    char      kb_pwd[65];
    bool      reconnect_after_stop;
} zvp_share_ui_ctx_t;

static zvp_share_ui_ctx_t s_sh;

/* ============================================================================
 * 1. 轻量密码软键盘 (lv_buttonmatrix)
 * ========================================================================== */
static const char *const k_kb_lower[] = {
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "-", "\n",
    "ABC", "z", "x", "c", "v", "b", "n", "m", "_", "<X", "\n",
    "123", "清空", "取消", "连接", ""
};

static const char *const k_kb_upper[] = {
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", ".", "\n",
    "abc", "Z", "X", "C", "V", "B", "N", "M", "@", "<X", "\n",
    "123", "清空", "取消", "连接", ""
};

static const char *const k_kb_sym[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "!", "@", "#", "$", "%", "^", "&", "*", "(", ")", "\n",
    "abc", "-", "_", "+", "=", ".", ",", "?", "/", "<X", "\n",
    "ABC", "清空", "取消", "连接", ""
};

static void share_close_kb_modal(zvp_ui_t *ui)
{
    if (s_sh.kb_modal) {
        lv_obj_delete(s_sh.kb_modal);
        s_sh.kb_modal = NULL;
        s_sh.kb_lbl_title = NULL;
        s_sh.kb_lbl_pwd = NULL;
        s_sh.kb_btnm = NULL;
        if (ui && s_sh.ap_btn_scan) {
            zvp_ui_set_focus_obj(ui, s_sh.ap_btn_scan);
        }
    }
}

static void kb_refresh_pwd_label(void)
{
    if (!s_sh.kb_lbl_pwd) return;
    if (s_sh.kb_pwd[0]) {
        zvp_ui_set_label_if_changed(s_sh.kb_lbl_pwd, s_sh.kb_pwd);
    } else {
        zvp_ui_set_label_if_changed(
            s_sh.kb_lbl_pwd,
            ZVP_TR("请输入 Wi-Fi 密码（留空可连接开放网络）",
                   "Enter Wi-Fi password",
                   "Nhập mật khẩu Wi-Fi",
                   "Wi-Fiパスワード入力",
                   "ใส่รหัสผ่าน Wi-Fi", "Masukkan sandi Wi-Fi", "請輸入 Wi-Fi 密碼（留空可連線開放網路）"));
    }
}

static void kb_apply_mode_map(void)
{
    if (!s_sh.kb_btnm) return;
    const char **m = (const char **)((s_sh.kb_mode == 1u) ? k_kb_upper
                                     : (s_sh.kb_mode == 2u) ? k_kb_sym : k_kb_lower);
    lv_buttonmatrix_set_map(s_sh.kb_btnm, m);
}

static void share_close_ap_modal(zvp_ui_t *ui);

static void on_kb_btnm_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code != LV_EVENT_VALUE_CHANGED) return;
    lv_obj_t *obj = lv_event_get_target(e);
    uint32_t id = lv_buttonmatrix_get_selected_button(obj);
    const char *txt = lv_buttonmatrix_get_button_text(obj, id);
    if (!txt) return;

    zvp_runtime_t *rt = zvp_runtime_get();
    if (strcmp(txt, "ABC") == 0) {
        s_sh.kb_mode = 1u;
        kb_apply_mode_map();
        return;
    }
    if (strcmp(txt, "abc") == 0) {
        s_sh.kb_mode = 0u;
        kb_apply_mode_map();
        return;
    }
    if (strcmp(txt, "123") == 0) {
        s_sh.kb_mode = 2u;
        kb_apply_mode_map();
        return;
    }
    if (strcmp(txt, "<X") == 0) {
        size_t l = strlen(s_sh.kb_pwd);
        if (l > 0u) s_sh.kb_pwd[l - 1u] = '\0';
        kb_refresh_pwd_label();
        return;
    }
    if (strcmp(txt, "清空") == 0) {
        s_sh.kb_pwd[0] = '\0';
        kb_refresh_pwd_label();
        return;
    }
    if (strcmp(txt, "取消") == 0) {
        share_close_kb_modal(rt ? &rt->ui : NULL);
        return;
    }
    if (strcmp(txt, "连接") == 0) {
        if (rt) {
            (void)zvp_share_set_sta_credentials(&rt->share, s_sh.kb_ssid, s_sh.kb_pwd, true);
            share_close_kb_modal(&rt->ui);
            share_close_ap_modal(&rt->ui);
            zvp_ui_share_subpage_refresh(&rt->ui, rt);
            /* 若当前已开启，先异步停干净后再在 refresh 中自动重连新路由器 */
            if (rt->share.state == ZVP_SHARE_READY) {
                s_sh.reconnect_after_stop = true;
                (void)zvp_share_set_enabled(&rt->share, false);
            } else {
                s_sh.reconnect_after_stop = false;
                (void)zvp_share_set_enabled(&rt->share, true);
            }
            zvp_ui_refresh(&rt->ui);
        }
        return;
    }

    size_t l = strlen(s_sh.kb_pwd);
    if (l + strlen(txt) < sizeof(s_sh.kb_pwd)) {
        strcat(s_sh.kb_pwd, txt);
        kb_refresh_pwd_label();
    }
}

static void share_open_kb_modal(zvp_ui_t *ui, const zvp_runtime_t *rt, const char *ssid)
{
    if (!ui || !s_sh.sub_win || !ssid || !ssid[0]) return;
    share_close_kb_modal(ui);
    snprintf(s_sh.kb_ssid, sizeof(s_sh.kb_ssid), "%s", ssid);
    if (rt && strcmp(rt->share.cfg.sta_ssid, ssid) == 0 && rt->share.cfg.sta_pass[0]) {
        snprintf(s_sh.kb_pwd, sizeof(s_sh.kb_pwd), "%s", rt->share.cfg.sta_pass);
    } else {
        s_sh.kb_pwd[0] = '\0';
    }
    s_sh.kb_mode = 0u;

    lv_obj_t *m = lv_obj_create(s_sh.sub_win);
    lv_obj_set_pos(m, 0, 0);
    lv_obj_set_size(m, ZVP_SCREEN_WIDTH, 372);
    lv_obj_set_style_bg_color(m, ZVP_COLOR_M1_CANVAS, 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(m, 0, 0);
    lv_obj_set_style_radius(m, 0, 0);
    lv_obj_set_style_pad_all(m, 0, 0);
    lv_obj_clear_flag(m, LV_OBJ_FLAG_SCROLLABLE);
    s_sh.kb_modal = m;

    char tb[80];
    snprintf(tb, sizeof(tb), "Wi-Fi: %s", s_sh.kb_ssid);
    s_sh.kb_lbl_title = zvp_ui_make_label(m, tb, &zvp_font_zh20, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(s_sh.kb_lbl_title, 16, 10);
    lv_obj_set_width(s_sh.kb_lbl_title, 608);
    lv_label_set_long_mode(s_sh.kb_lbl_title, LV_LABEL_LONG_CLIP);

    lv_obj_t *pbox = zvp_ui_make_panel(m, 16, 40, 608, 42, LV_OPA_COVER);
    lv_obj_set_style_bg_color(pbox, ZVP_COLOR_M1_CARD, 0);
    lv_obj_set_style_border_width(pbox, 1, 0);
    lv_obj_set_style_border_color(pbox, ZVP_COLOR_FOCUS_AMBER, 0);
    lv_obj_clear_flag(pbox, LV_OBJ_FLAG_CLICKABLE);
    s_sh.kb_lbl_pwd = zvp_ui_make_label(pbox, "", &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(s_sh.kb_lbl_pwd, 12, 9);
    lv_obj_set_width(s_sh.kb_lbl_pwd, 584);
    lv_label_set_long_mode(s_sh.kb_lbl_pwd, LV_LABEL_LONG_CLIP);
    kb_refresh_pwd_label();

    lv_obj_t *bm = lv_buttonmatrix_create(m);
    lv_obj_set_pos(bm, 10, 90);
    lv_obj_set_size(bm, 620, 274);
    lv_buttonmatrix_set_map(bm, (const char **)k_kb_lower);
    lv_obj_set_style_bg_color(bm, ZVP_COLOR_M1_CANVAS, 0);
    lv_obj_set_style_bg_opa(bm, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bm, 0, 0);
    lv_obj_set_style_pad_all(bm, 3, 0);
    lv_obj_set_style_pad_gap(bm, 4, 0);
    lv_obj_set_style_bg_color(bm, ZVP_COLOR_M1_CARD, LV_PART_ITEMS);
    lv_obj_set_style_text_color(bm, ZVP_COLOR_WHITE, LV_PART_ITEMS);
    lv_obj_set_style_text_font(bm, &zvp_font_zh18, LV_PART_ITEMS);
    lv_obj_set_style_radius(bm, 5, LV_PART_ITEMS);
    lv_obj_set_style_border_width(bm, 1, LV_PART_ITEMS);
    lv_obj_set_style_border_color(bm, ZVP_COLOR_M1_BORDER, LV_PART_ITEMS);
    lv_obj_add_event_cb(bm, on_kb_btnm_event, LV_EVENT_VALUE_CHANGED, NULL);
    s_sh.kb_btnm = bm;
    zvp_ui_set_focus_obj(ui, bm);
}

/* ============================================================================
 * 2. 插件内选路由器 Wi-Fi 弹窗（异步扫描 + SD 导入）
 * ========================================================================== */
static void share_close_ap_modal(zvp_ui_t *ui)
{
    share_close_kb_modal(ui);
    if (s_sh.ap_modal) {
        lv_obj_delete(s_sh.ap_modal);
        s_sh.ap_modal = NULL;
        s_sh.ap_list = NULL;
        s_sh.ap_lbl_hint = NULL;
        s_sh.ap_btn_back = NULL;
        s_sh.ap_btn_sd = NULL;
        s_sh.ap_btn_scan = NULL;
        s_sh.ap_lbl_scan = NULL;
        s_sh.ap_row_cnt = 0u;
        memset(s_sh.ap_rows, 0, sizeof(s_sh.ap_rows));
        if (ui && s_sh.btn_router) {
            zvp_ui_set_focus_obj(ui, s_sh.btn_router);
        }
    }
}

static void on_ap_row_clicked(lv_event_t *e)
{
    uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx >= rt->share.scan_ap_count) return;
    const zvp_share_ap_item_t *ap = &rt->share.scan_aps[idx];
    if (!ap->secured) {
        (void)zvp_share_set_sta_credentials(&rt->share, ap->ssid, "", true);
        share_close_ap_modal(&rt->ui);
        if (rt->share.state == ZVP_SHARE_READY) {
            s_sh.reconnect_after_stop = true;
            (void)zvp_share_set_enabled(&rt->share, false);
        } else {
            s_sh.reconnect_after_stop = false;
            (void)zvp_share_set_enabled(&rt->share, true);
        }
        zvp_ui_refresh(&rt->ui);
    } else {
        share_open_kb_modal(&rt->ui, rt, ap->ssid);
    }
}

static void share_ap_rebuild_list(const zvp_runtime_t *rt)
{
    if (!s_sh.ap_list || !rt) return;
    lv_obj_clean(s_sh.ap_list);
    s_sh.ap_row_cnt = 0u;
    memset(s_sh.ap_rows, 0, sizeof(s_sh.ap_rows));

    uint32_t cnt = rt->share.scan_ap_count;
    if (cnt == 0u) {
        if (s_sh.ap_lbl_hint) {
            if (s_sh.scan_busy) {
                zvp_ui_set_label_if_changed(
                    s_sh.ap_lbl_hint,
                    ZVP_TR("正在扫描 2.4G/5G Wi-Fi（约 3~5 秒）...",
                           "Scanning 2.4G/5G Wi-Fi...",
                           "Đang quét Wi-Fi 2.4G/5G...",
                           "2.4G/5G Wi-Fiスキャン中...",
                           "กำลังสแกน Wi-Fi 2.4G/5G...", "Memindai Wi-Fi 2.4G/5G...", "正在掃描 2.4G/5G Wi-Fi（約 3~5 秒）..."));
            } else if (s_sh.scan_last_rc < 0) {
                char ebuf[96];
                snprintf(ebuf, sizeof(ebuf),
                         ZVP_TR("扫描失败 (%d)，请重试或点「导入SD」",
                                "Scan failed (%d). Retry or Load SD",
                                "Quét lỗi (%d). Thử lại hoặc Nhập SD",
                                "スキャン失敗 (%d)。再試行/SD読込",
                                "สแกนไม่สำเร็จ (%d) ลองใหม่หรือนำเข้า SD", "Gagal pindai (%d). Coba/Muat SD", "掃描失敗 (%d)，請重試或點「匯入SD」"),
                         s_sh.scan_last_rc);
                zvp_ui_set_label_if_changed(s_sh.ap_lbl_hint, ebuf);
            } else if (s_sh.scan_last_rc == 0 && s_sh.scan_dirty) {
                zvp_ui_set_label_if_changed(
                    s_sh.ap_lbl_hint,
                    ZVP_TR("未扫到周围 Wi-Fi，请重试或点「导入SD」",
                           "No Wi-Fi found. Retry or Load SD",
                           "Không thấy Wi-Fi. Thử lại/Nhập SD",
                           "Wi-Fi未検出。再試行またはSD読込",
                           "ไม่พบ Wi-Fi ลองใหม่หรือนำเข้า SD", "Wi-Fi tidak ada. Coba/Muat SD", "未掃到周圍 Wi-Fi，請重試或點「匯入SD」"));
            } else {
                zvp_ui_set_label_if_changed(
                    s_sh.ap_lbl_hint,
                    ZVP_TR("点击右上「扫描」搜寻路由器，或点「导入SD」读取 ZVP/CONFIG/WIFI.CNF",
                           "Tap Scan to find routers, or Import SD for ZVP/CONFIG/WIFI.CNF",
                           "Chạm Quét để tìm Wi-Fi hoặc Nhập SD",
                           "右上の「スキャン」または「SD読込」を選択",
                           "แตะสแกนเพื่อหาเราเตอร์ หรือนำเข้า SD", "Ketuk Pindai untuk cari router, atau Muat SD untuk ZVP/CONFIG/WIFI.CNF", "點選右上「掃描」搜尋路由器，或點「匯入SD」讀取 ZVP/CONFIG/WIFI.CNF"));
            }
            zvp_ui_set_hidden_if_changed(s_sh.ap_lbl_hint, false);
        }
        return;
    }

    if (s_sh.ap_lbl_hint) {
        zvp_ui_set_hidden_if_changed(s_sh.ap_lbl_hint, true);
    }
    for (uint32_t i = 0u; i < cnt && i < ZVP_SHARE_MAX_SCAN_APS; ++i) {
        const zvp_share_ap_item_t *ap = &rt->share.scan_aps[i];
        bool is_sel = (strcmp(rt->share.cfg.sta_ssid, ap->ssid) == 0);
        lv_obj_t *row = lv_button_create(s_sh.ap_list);
        lv_obj_set_size(row, 592, 46);
        zvp_ui_style_m1_card(row, is_sel);
        lv_obj_add_event_cb(row, on_ap_row_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        char lb[64];
        snprintf(lb, sizeof(lb), "%s%s", is_sel ? "* " : "", ap->ssid);
        lv_obj_t *ls = zvp_ui_make_label(row, lb, &zvp_font_zh20,
                                         is_sel ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE);
        lv_obj_set_pos(ls, 14, 11);
        lv_obj_set_width(ls, 380);
        lv_label_set_long_mode(ls, LV_LABEL_LONG_CLIP);

        char rb[48];
        snprintf(rb, sizeof(rb), "%s %ddBm %s",
                 (ap->freq >= 5000u) ? "5G" : "2.4G",
                 (int)ap->rssi,
                 ap->secured ? "WPA" : "OPEN");
        lv_obj_t *li = zvp_ui_make_label(row, rb, &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(li, 404, 12);
        lv_obj_set_width(li, 174);
        lv_obj_set_style_text_align(li, LV_TEXT_ALIGN_RIGHT, 0);

        s_sh.ap_rows[s_sh.ap_row_cnt++] = row;
    }
}

#if !defined(ZVP_HOST_TEST)
static void *share_scan_worker_fn(void *arg)
{
    zvp_share_ctx_t *sh = (zvp_share_ctx_t *)arg;
    int rc = zvp_share_scan_wifi(sh);
    s_sh.scan_last_rc = rc;
    s_sh.scan_dirty = true;
    s_sh.scan_busy = false;
    return NULL;
}
#endif

static void trigger_wifi_scan_async(zvp_runtime_t *rt)
{
    if (!rt || s_sh.scan_busy) return;
    s_sh.scan_busy = true;
    s_sh.scan_last_rc = 0;
    s_sh.scan_dirty = false;
    if (s_sh.ap_lbl_scan) {
        zvp_ui_set_label_if_changed(
            s_sh.ap_lbl_scan,
            ZVP_TR("扫描中", "Busy", "Đang quét", "検索中", "กำลังสแกน", "Memindai", "掃描中"));
    }
    if (s_sh.ap_btn_scan) {
        zvp_ui_set_mini_btn_tone(s_sh.ap_btn_scan, ZVP_UI_TONE_NEUTRAL);
    }
    if (s_sh.ap_lbl_hint) {
        zvp_ui_set_label_if_changed(
            s_sh.ap_lbl_hint,
            ZVP_TR("正在扫描 2.4G/5G Wi-Fi（约 3~5 秒）...",
                   "Scanning 2.4G/5G Wi-Fi...",
                   "Đang quét Wi-Fi 2.4G/5G...",
                   "2.4G/5G Wi-Fiスキャン中...",
                   "กำลังสแกน Wi-Fi 2.4G/5G...", "Memindai Wi-Fi 2.4G/5G...", "正在掃描 2.4G/5G Wi-Fi（約 3~5 秒）..."));
        zvp_ui_set_hidden_if_changed(s_sh.ap_lbl_hint, false);
    }
#if !defined(ZVP_HOST_TEST)
    fn_pt_create_t fn_cr = (fn_pt_create_t)dlsym(RTLD_DEFAULT, "pthread_create");
    fn_pt_detach_t fn_det = (fn_pt_detach_t)dlsym(RTLD_DEFAULT, "pthread_detach");
    fn_pt_attr_init_t fn_ai = (fn_pt_attr_init_t)dlsym(RTLD_DEFAULT, "pthread_attr_init");
    fn_pt_attr_setstack_t fn_as = (fn_pt_attr_setstack_t)dlsym(RTLD_DEFAULT, "pthread_attr_setstacksize");
    fn_pt_attr_destroy_t fn_ad = (fn_pt_attr_destroy_t)dlsym(RTLD_DEFAULT, "pthread_attr_destroy");
    if (fn_cr) {
        pthread_t tid;
        pthread_attr_t attr;
        bool ua = (fn_ai && fn_as && fn_ai(&attr) == 0);
        if (ua) (void)fn_as(&attr, 192u * 1024u);
        if (fn_cr(&tid, ua ? &attr : NULL, share_scan_worker_fn, &rt->share) == 0) {
            if (fn_det) (void)fn_det(tid);
            if (ua && fn_ad) (void)fn_ad(&attr);
            return;
        }
        if (ua && fn_ad) (void)fn_ad(&attr);
    }
#endif
    s_sh.scan_last_rc = zvp_share_scan_wifi(&rt->share);
    s_sh.scan_dirty = true;
    s_sh.scan_busy = false;
}

static void on_ap_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    share_close_ap_modal(rt ? &rt->ui : NULL);
}

static void on_ap_scan_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) trigger_wifi_scan_async(rt);
}

static void on_ap_sd_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (zvp_share_import_sd_wifi_conf(&rt->share) == 0) {
        share_close_ap_modal(&rt->ui);
        zvp_ui_refresh(&rt->ui);
    } else if (s_sh.ap_lbl_hint) {
        zvp_ui_set_label_if_changed(
            s_sh.ap_lbl_hint,
            ZVP_TR("未找到 ZVP/CONFIG/WIFI.CNF (ssid=/psk=)",
                   "No ZVP/CONFIG/WIFI.CNF on SD card",
                   "Không thấy ZVP/CONFIG/WIFI.CNF trên SD",
                   "SDに ZVP/CONFIG/WIFI.CNF がありません",
                   "ไม่พบ ZVP/CONFIG/WIFI.CNF บน SD", "ZVP/CONFIG/WIFI.CNF tidak ada di SD", "未找到 ZVP/CONFIG/WIFI.CNF (ssid=/psk=)"));
        zvp_ui_set_hidden_if_changed(s_sh.ap_lbl_hint, false);
    }
}

static void share_open_ap_modal(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    if (!ui || !rt || !s_sh.sub_win) return;
    share_close_ap_modal(ui);

    lv_obj_t *m = lv_obj_create(s_sh.sub_win);
    lv_obj_set_pos(m, 0, 0);
    lv_obj_set_size(m, ZVP_SCREEN_WIDTH, 372);
    lv_obj_set_style_bg_color(m, ZVP_COLOR_M1_CANVAS, 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(m, 0, 0);
    lv_obj_set_style_radius(m, 0, 0);
    lv_obj_set_style_pad_all(m, 0, 0);
    lv_obj_clear_flag(m, LV_OBJ_FLAG_SCROLLABLE);
    s_sh.ap_modal = m;

    s_sh.ap_btn_back = lv_button_create(m);
    lv_obj_set_pos(s_sh.ap_btn_back, 16, 5);
    lv_obj_set_size(s_sh.ap_btn_back, 92, 40);
    zvp_ui_style_m1_mini_btn(s_sh.ap_btn_back, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_sh.ap_btn_back, on_ap_back_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbk = zvp_ui_make_label(s_sh.ap_btn_back,
                                      ZVP_TR("< 返回", "< Back", "< Lùi", "< 戻る", "< กลับ", "< Kembali", "< 返回"),
                                      &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lbk);

    lv_obj_t *lt = zvp_ui_make_label(m,
                                     ZVP_TR("选择路由器 Wi-Fi", "Select Router Wi-Fi", "Chọn Wi-Fi Router", "ルーターWi-Fi選択", "เลือก Wi-Fi เราเตอร์", "Pilih Wi-Fi Router", "選擇路由器 Wi-Fi"),
                                     &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt, 118, 12);

    s_sh.ap_btn_sd = lv_button_create(m);
    lv_obj_set_pos(s_sh.ap_btn_sd, 398, 5);
    lv_obj_set_size(s_sh.ap_btn_sd, 108, 40);
    zvp_ui_style_m1_mini_btn(s_sh.ap_btn_sd, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_sh.ap_btn_sd, on_ap_sd_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lsd = zvp_ui_make_label(s_sh.ap_btn_sd,
                                      ZVP_TR("导入SD", "Load SD", "Nhập SD", "SD読込", "นำเข้าSD", "Muat SD", "匯入SD"),
                                      &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lsd);

    s_sh.ap_btn_scan = lv_button_create(m);
    lv_obj_set_pos(s_sh.ap_btn_scan, 514, 5);
    lv_obj_set_size(s_sh.ap_btn_scan, 110, 40);
    zvp_ui_style_m1_mini_btn(s_sh.ap_btn_scan, ZVP_UI_TONE_AMBER);
    lv_obj_add_event_cb(s_sh.ap_btn_scan, on_ap_scan_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lsc = zvp_ui_make_label(s_sh.ap_btn_scan,
                                      ZVP_TR("扫描", "Scan", "Quét", "スキャン", "สแกน", "Pindai", "掃描"),
                                      &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_center(lsc);
    s_sh.ap_lbl_scan = lsc;

    (void)zvp_ui_make_divider(m, 16, 49, 608, 1, ZVP_UI_OPA_B1_DIVIDER);

    lv_obj_t *list = lv_obj_create(m);
    lv_obj_set_pos(list, 16, 56);
    lv_obj_set_size(list, 608, 306);
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list, 0, 0);
    lv_obj_set_style_pad_all(list, 0, 0);
    lv_obj_set_style_pad_row(list, 6, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_clear_flag(list, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
    s_sh.ap_list = list;

    s_sh.ap_lbl_hint = zvp_ui_make_label(m, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_sh.ap_lbl_hint, 32, 160);
    lv_obj_set_width(s_sh.ap_lbl_hint, 576);
    lv_obj_set_style_text_align(s_sh.ap_lbl_hint, LV_TEXT_ALIGN_CENTER, 0);

    share_ap_rebuild_list(rt);
    zvp_ui_set_focus_obj(ui, s_sh.ap_btn_scan);
    if (rt->share.scan_ap_count == 0u) {
        trigger_wifi_scan_async(rt);
    }
}

/* ============================================================================
 * 3. 双二维码弹窗（按需创建、关闭即销毁）
 * ========================================================================== */
static void share_close_qr_modal(zvp_ui_t *ui)
{
    if (s_sh.qr_modal) {
        lv_obj_delete(s_sh.qr_modal);
        s_sh.qr_modal = NULL;
        s_sh.qr_wifi = NULL;
        s_sh.qr_url = NULL;
        s_sh.qr_close_btn = NULL;
        if (ui && s_sh.btn_qr) {
            zvp_ui_set_focus_obj(ui, s_sh.btn_qr);
        }
    }
}

static void on_qr_close_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    share_close_qr_modal(rt ? &rt->ui : NULL);
}

static void share_open_qr_modal(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    if (!ui || !rt || !s_sh.sub_win) return;
    share_close_qr_modal(ui);

    char wifi_qr[256] = { 0 };
    char url_qr[128]  = { 0 };
    zvp_share_format_wifi_qr(&rt->share, wifi_qr, sizeof(wifi_qr));
    zvp_share_format_url_qr(&rt->share, url_qr, sizeof(url_qr));

    lv_obj_t *m = lv_obj_create(s_sh.sub_win);
    lv_obj_set_pos(m, 0, 0);
    lv_obj_set_size(m, ZVP_SCREEN_WIDTH, 372);
    lv_obj_set_style_bg_color(m, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_90, 0);
    lv_obj_set_style_border_width(m, 0, 0);
    lv_obj_set_style_radius(m, 0, 0);
    lv_obj_set_style_pad_all(m, 0, 0);
    lv_obj_clear_flag(m, LV_OBJ_FLAG_SCROLLABLE);
    s_sh.qr_modal = m;

    lv_obj_t *lt = zvp_ui_make_label(
        m,
        ZVP_TR("手机扫码连接 Wi-Fi 或直接打开网页相册",
               "Scan Wi-Fi QR or open Web Gallery URL",
               "Quét mã Wi-Fi hoặc mở trang ảnh Web",
               "Wi-Fi接続またはWebギャラリーをスキャン",
               "สแกน QR เพื่อเชื่อมต่อ Wi-Fi หรือเปิดแกลเลอรี", "Pindai QR Wi-Fi atau buka URL Galeri Web", "手機掃碼連線 Wi-Fi 或直接開啟網頁相簿"),
        &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt, 24, 14);
    lv_obj_set_width(lt, 592);
    lv_obj_set_style_text_align(lt, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *qw = lv_qrcode_create(m);
    lv_qrcode_set_size(qw, 184);
    lv_qrcode_set_dark_color(qw, lv_color_hex(0x000000));
    lv_qrcode_set_light_color(qw, lv_color_hex(0xFFFFFF));
    lv_obj_set_style_border_color(qw, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(qw, 6, 0);
    lv_obj_set_pos(qw, 72, 54);
    const char *wq = wifi_qr[0] ? wifi_qr : "WIFI:T:WPA;S:ZVE10-Share;P:12345678;;";
    (void)lv_qrcode_update(qw, wq, strlen(wq));
    s_sh.qr_wifi = qw;

    lv_obj_t *lw = zvp_ui_make_label(
        m,
        ZVP_TR("1. 连相机热点 (AP)", "1. Join Wi-Fi AP", "1. Kết nối AP", "1. Wi-Fi AP接続", "1. เชื่อมต่อ AP", "1. Hubung AP Wi-Fi", "1. 連相機熱點 (AP)"),
        &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(lw, 44, 256);
    lv_obj_set_width(lw, 252);
    lv_obj_set_style_text_align(lw, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *qu = lv_qrcode_create(m);
    lv_qrcode_set_size(qu, 184);
    lv_qrcode_set_dark_color(qu, lv_color_hex(0x000000));
    lv_qrcode_set_light_color(qu, lv_color_hex(0xFFFFFF));
    lv_obj_set_style_border_color(qu, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(qu, 6, 0);
    lv_obj_set_pos(qu, 372, 54);
    const char *u = url_qr[0] ? url_qr : "http://192.168.43.1:8080";
    (void)lv_qrcode_update(qu, u, strlen(u));
    s_sh.qr_url = qu;

    char url_disp[96] = { 0 };
    const char *disp_ip = rt->share.active_ip[0] ? rt->share.active_ip : "192.168.43.1";
    uint16_t disp_port = rt->share.cfg.http_port ? rt->share.cfg.http_port : ZVP_SHARE_DEFAULT_HTTP_PORT;
    /* 跟二维码保持同一个 scheme，否则屏幕写 http 而扫出来是 https，用户会以为出错 */
    const char *disp_sch = rt->share.https_on ? "https" : "http";
    if (rt->share.http_token[0]) {
        snprintf(url_disp, sizeof(url_disp), "%s://%s:%u\nPIN: %s", disp_sch,
                 disp_ip, (unsigned)disp_port, rt->share.http_token);
    } else {
        snprintf(url_disp, sizeof(url_disp), "%s://%s:%u", disp_sch, disp_ip, (unsigned)disp_port);
    }
    lv_obj_t *lu = zvp_ui_make_label(m, url_disp, &zvp_font_zh18, ZVP_COLOR_EDIT_GREEN);
    lv_obj_set_pos(lu, 336, 250);
    lv_obj_set_width(lu, 268);
    lv_obj_set_style_text_align(lu, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(lu, LV_LABEL_LONG_CLIP);

    lv_obj_t *bc = lv_button_create(m);
    lv_obj_set_pos(bc, 240, 304);
    lv_obj_set_size(bc, 160, 44);
    zvp_ui_style_m1_mini_btn(bc, ZVP_UI_TONE_AMBER);
    lv_obj_add_event_cb(bc, on_qr_close_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lc = zvp_ui_make_label(bc,
                                     ZVP_TR("关闭", "Close", "Đóng", "閉じる", "ปิด", "Tutup", "關閉"),
                                     &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(lc);
    s_sh.qr_close_btn = bc;
    zvp_ui_set_focus_obj(ui, bc);
}

/* ============================================================================
 * 4. 共享主子页回调与构建
 * ========================================================================== */
static void on_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    share_close_ap_modal(&rt->ui);
    share_close_qr_modal(&rt->ui);
    if (s_sh.on_back) s_sh.on_back(&rt->ui);
}

static void on_toggle_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    /* 若切到 STA 且还没配置路由器 SSID，直接弹出选路由器面板引导配置 */
    bool next = !rt->share.desired_enabled && rt->share.state != ZVP_SHARE_READY;
    if (next && rt->share.cfg.wifi_mode == ZVP_SHARE_WIFI_STA && !rt->share.cfg.sta_ssid[0]) {
        share_open_ap_modal(&rt->ui, rt);
        return;
    }
    (void)zvp_share_set_enabled(&rt->share, next);
    zvp_ui_refresh(&rt->ui);
}

static void on_wifi_mode_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    (void)zvp_share_toggle_wifi_mode(&rt->share);
    zvp_ui_refresh(&rt->ui);
}

static void on_router_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    share_open_ap_modal(&rt->ui, rt);
}

static void on_channel_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    uint8_t next_ch = zvp_share_cycle_channel(rt->share.cfg.ap_channel, 1);
    (void)zvp_share_select_channel(&rt->share, next_ch);
    zvp_ui_refresh(&rt->ui);
}

static void on_qr_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    share_open_qr_modal(&rt->ui, rt);
}

static void on_ftp_auto_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    (void)zvp_share_toggle_ftp_auto(&rt->share);
    zvp_ui_refresh(&rt->ui);
}

static void on_auto_start_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_sh.btn_auto_start);
    (void)zvp_share_toggle_auto_start(&rt->share);
    zvp_ui_refresh(&rt->ui);
}

static void on_ftp_dest_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_sh.btn_ftp_dest);
    if (zvp_share_cycle_ftp_dest(&rt->share, 1) == 0) {
        zvp_logf("[share] ftp dest -> %s (wm=%s)",
                 zvp_share_ftp_dest_slug(rt->share.cfg.ftp_dest),
                 zvp_share_ftp_wm_style_slug(rt->share.cfg.ftp_wm_style));
    }
    zvp_ui_refresh(&rt->ui);
}

static void step_ftp_wm(zvp_runtime_t *rt, int delta)
{
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_sh.btn_ftp_wm);
    if (zvp_share_cycle_ftp_wm_style(&rt->share, delta) == 0) {
        zvp_logf("[share] wm style -> %s (dest=%s)",
                 zvp_share_ftp_wm_style_slug(rt->share.cfg.ftp_wm_style),
                 zvp_share_ftp_dest_slug(rt->share.cfg.ftp_dest));
    }
    zvp_ui_refresh(&rt->ui);
}

static void on_ftp_wm_clicked(lv_event_t *e)
{
    (void)e;
    step_ftp_wm(zvp_runtime_get(), 1);
}

static void step_ftp_live(zvp_runtime_t *rt, int delta)
{
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_sh.btn_ftp_live);
    if (zvp_share_cycle_ftp_live_video(&rt->share, delta) == 0) {
        zvp_logf("[share] ftp live_video -> %u (%s, dest=%s)",
                 (unsigned)rt->share.cfg.ftp_live_video,
                 zvp_share_ftp_live_mode_slug(rt->share.cfg.ftp_live_video),
                 zvp_share_ftp_dest_slug(rt->share.cfg.ftp_dest));
    }
    zvp_ui_refresh(&rt->ui);
}

static void on_ftp_live_clicked(lv_event_t *e)
{
    (void)e;
    step_ftp_live(zvp_runtime_get(), 1);
}
#define ZVP_PICK_PAGE_SZ 7u
#define ZVP_PICK_SEL_MAX 64u

static void share_close_pick_modal(zvp_ui_t *ui)
{
    zvp_share_media_vec_free(&s_sh.pick_vec);
    s_sh.pick_filt_cnt = 0u;
    s_sh.pick_page = 0u;
    s_sh.pick_sel_cnt = 0u;
    if (s_sh.pick_modal) {
        lv_obj_delete(s_sh.pick_modal);
        s_sh.pick_modal = NULL;
        s_sh.pick_btn_back = NULL;
        s_sh.pick_btn_filter = NULL;
        s_sh.pick_lbl_filter = NULL;
        s_sh.pick_btn_prev = NULL;
        s_sh.pick_lbl_page = NULL;
        s_sh.pick_btn_next = NULL;
        s_sh.pick_btn_all = NULL;
        s_sh.pick_lbl_all = NULL;
        s_sh.pick_lbl_status = NULL;
        s_sh.pick_btn_phone = NULL;
        s_sh.pick_lbl_phone = NULL;
        s_sh.pick_btn_disk = NULL;
        s_sh.pick_lbl_disk = NULL;
        for (uint32_t i = 0u; i < ZVP_PICK_PAGE_SZ; ++i) {
            s_sh.pick_rows[i] = NULL;
            s_sh.pick_row_chk[i] = NULL;
            s_sh.pick_row_tag[i] = NULL;
            s_sh.pick_row_name[i] = NULL;
            s_sh.pick_row_meta[i] = NULL;
        }
        if (ui && s_sh.btn_pb_batch) {
            zvp_ui_set_focus_obj(ui, s_sh.btn_pb_batch);
        }
    }
}

static bool pick_kind_matches(uint8_t kind, uint8_t filter)
{
    if (filter == 1u) return (kind == (uint8_t)ZVP_MEDIA_JPG || kind == (uint8_t)ZVP_MEDIA_DOUBLE ||
                              kind == (uint8_t)ZVP_MEDIA_LIVE || kind == (uint8_t)ZVP_MEDIA_BEAUTY);
    if (filter == 2u) return (kind == (uint8_t)ZVP_MEDIA_MP4);
    if (filter == 3u) return (kind == (uint8_t)ZVP_MEDIA_ARW);
    return (kind != (uint8_t)ZVP_MEDIA_OTHER);
}

static void pick_rebuild_filter(void)
{
    s_sh.pick_filt_cnt = 0u;
    for (uint32_t i = 0u; i < s_sh.pick_vec.count && i < ZVP_SHARE_MAX_MEDIA; ++i) {
        if (pick_kind_matches(s_sh.pick_vec.items[i].kind, s_sh.pick_filter)) {
            s_sh.pick_filt_idx[s_sh.pick_filt_cnt++] = (uint16_t)i;
        }
    }
    uint32_t pages = (s_sh.pick_filt_cnt + ZVP_PICK_PAGE_SZ - 1u) / ZVP_PICK_PAGE_SZ;
    if (pages == 0u) pages = 1u;
    if (s_sh.pick_page >= pages) s_sh.pick_page = pages - 1u;
}

static void pick_refresh_ui(void)
{
    if (!s_sh.pick_modal) return;
    static const char *k_flbl[4] = { "全部", "照片 JPG", "视频 MP4", "RAW ARW" };
    if (s_sh.pick_lbl_filter) {
        zvp_ui_set_label_if_changed(s_sh.pick_lbl_filter, k_flbl[s_sh.pick_filter & 3u]);
    }
    uint32_t pages = (s_sh.pick_filt_cnt + ZVP_PICK_PAGE_SZ - 1u) / ZVP_PICK_PAGE_SZ;
    if (pages == 0u) pages = 1u;
    char pbuf[40];
    snprintf(pbuf, sizeof(pbuf), "%u/%u · 选%u",
             (unsigned)(s_sh.pick_page + 1u), (unsigned)pages, (unsigned)s_sh.pick_sel_cnt);
    if (s_sh.pick_lbl_page) zvp_ui_set_label_if_changed(s_sh.pick_lbl_page, pbuf);

    if (s_sh.pick_lbl_all) {
        zvp_ui_set_label_if_changed(s_sh.pick_lbl_all,
                                    (s_sh.pick_sel_cnt > 0u) ? "清空已选" : "全选本页");
    }
    char bbuf[40];
    snprintf(bbuf, sizeof(bbuf), "发手机/实况 (%u)", (unsigned)s_sh.pick_sel_cnt);
    if (s_sh.pick_lbl_phone) zvp_ui_set_label_if_changed(s_sh.pick_lbl_phone, bbuf);
    if (s_sh.pick_btn_phone) zvp_ui_set_m1_card_active(s_sh.pick_btn_phone, s_sh.pick_sel_cnt > 0u);
    snprintf(bbuf, sizeof(bbuf), "发网盘 (%u)", (unsigned)s_sh.pick_sel_cnt);
    if (s_sh.pick_lbl_disk) zvp_ui_set_label_if_changed(s_sh.pick_lbl_disk, bbuf);

    uint32_t base = s_sh.pick_page * ZVP_PICK_PAGE_SZ;
    for (uint32_t r = 0u; r < ZVP_PICK_PAGE_SZ; ++r) {
        uint32_t fi = base + r;
        lv_obj_t *row = s_sh.pick_rows[r];
        if (!row) continue;
        if (fi >= s_sh.pick_filt_cnt) {
            lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(row, LV_OBJ_FLAG_HIDDEN);
        uint32_t idx = s_sh.pick_filt_idx[fi];
        const zvp_share_media_item_t *it = &s_sh.pick_vec.items[idx];
        bool sel = (s_sh.pick_sel[idx] != 0u);
        zvp_ui_set_m1_card_active(row, sel);
        zvp_ui_set_label_if_changed(s_sh.pick_row_chk[r], sel ? "✓" : "○");
        lv_obj_set_style_text_color(s_sh.pick_row_chk[r],
                                    sel ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_TEXT_SUB, 0);
        const char *tag = (it->kind == (uint8_t)ZVP_MEDIA_MP4) ? "MP4"
                        : (it->kind == (uint8_t)ZVP_MEDIA_ARW) ? "ARW"
                                                               : "JPG";
        lv_color_t tcol = (it->kind == (uint8_t)ZVP_MEDIA_MP4) ? lv_color_hex(0xF59E0B)
                        : (it->kind == (uint8_t)ZVP_MEDIA_ARW) ? lv_color_hex(0xC084FC)
                                                               : lv_color_hex(0x38BDF8);
        zvp_ui_set_label_if_changed(s_sh.pick_row_tag[r], tag);
        lv_obj_set_style_text_color(s_sh.pick_row_tag[r], tcol, 0);
        zvp_ui_set_label_if_changed(s_sh.pick_row_name[r], it->name);

        char mbuf[48];
        uint32_t mb10 = (uint32_t)((it->size_bytes * 10u) / (1024u * 1024u));
        if (it->month > 0u && it->day > 0u) {
            snprintf(mbuf, sizeof(mbuf), "%02u-%02u %02u:%02u · %u.%uMB",
                     (unsigned)it->month, (unsigned)it->day,
                     (unsigned)it->hour, (unsigned)it->min,
                     (unsigned)(mb10 / 10u), (unsigned)(mb10 % 10u));
        } else {
            snprintf(mbuf, sizeof(mbuf), "%u.%uMB", (unsigned)(mb10 / 10u), (unsigned)(mb10 % 10u));
        }
        zvp_ui_set_label_if_changed(s_sh.pick_row_meta[r], mbuf);
    }
}

static void pick_toggle_row(uint32_t r)
{
    uint32_t fi = s_sh.pick_page * ZVP_PICK_PAGE_SZ + r;
    if (fi >= s_sh.pick_filt_cnt) return;
    uint32_t idx = s_sh.pick_filt_idx[fi];
    if (s_sh.pick_sel[idx]) {
        s_sh.pick_sel[idx] = 0u;
        if (s_sh.pick_sel_cnt > 0u) s_sh.pick_sel_cnt--;
    } else if (s_sh.pick_sel_cnt < ZVP_PICK_SEL_MAX) {
        s_sh.pick_sel[idx] = 1u;
        s_sh.pick_sel_cnt++;
    } else if (s_sh.pick_lbl_status) {
        zvp_ui_set_label_if_changed(s_sh.pick_lbl_status, "最多同时选 64 项");
    }
    pick_refresh_ui();
}

static void pick_send_selected(zvp_runtime_t *rt, uint8_t target_dest)
{
    if (!rt || !s_sh.pick_modal) return;
    if (s_sh.pick_sel_cnt == 0u) {
        if (s_sh.pick_lbl_status) zvp_ui_set_label_if_changed(s_sh.pick_lbl_status, "请先勾选照片或视频");
        return;
    }
    if (!rt->share.cfg.ftp_url[0]) {
        if (s_sh.pick_lbl_status) zvp_ui_set_label_if_changed(s_sh.pick_lbl_status, "请先配置 FTP 地址");
        return;
    }
    if (rt->share.state != ZVP_SHARE_READY || !zvp_share_ftp_is_running()) {
        if (!rt->share.busy && !rt->share.desired_enabled) {
            (void)zvp_share_set_enabled(&rt->share, true);
        }
        if (s_sh.pick_lbl_status) zvp_ui_set_label_if_changed(s_sh.pick_lbl_status, "正在连Wi-Fi, 连上后再点");
        return;
    }
    uint32_t queued = 0u, skipped = 0u;
    for (uint32_t i = 0u; i < s_sh.pick_vec.count && i < ZVP_SHARE_MAX_MEDIA; ++i) {
        if (!s_sh.pick_sel[i]) continue;
        zvp_share_media_item_t it = s_sh.pick_vec.items[i];
        it.dest_override = (uint8_t)(target_dest + 1u);
        if (it.kind == (uint8_t)ZVP_MEDIA_MP4 && target_dest != ZVP_FTP_DEST_NETDISK) {
            if (it.size_bytes > (uint64_t)ZVP_FTP_LIVE_VIDEO_MAX_BYTES) {
                skipped++;
                continue;
            }
            it.live_override = (rt->share.cfg.ftp_live_video != ZVP_FTP_LIVE_OFF)
                                   ? rt->share.cfg.ftp_live_video
                                   : (uint8_t)ZVP_FTP_LIVE_ONLY;
        }
        if (zvp_share_ftp_enqueue(&it) == 0) {
            queued++;
        }
    }
    if (queued > 0u) {
        char msg[64];
        if (skipped > 0u) {
            snprintf(msg, sizeof(msg), "批量已入队 %u 项 (跳过超200MB: %u)", (unsigned)queued, (unsigned)skipped);
        } else {
            snprintf(msg, sizeof(msg), "批量已入队 %u 项 → %s",
                     (unsigned)queued, (target_dest == ZVP_FTP_DEST_NETDISK) ? "网盘" : "手机/实况");
        }
        snprintf(rt->share.ftp_status_text, sizeof(rt->share.ftp_status_text), "%s", msg);
        zvp_logf("[share] pick_modal queued=%u skipped=%u dest=%u",
                 (unsigned)queued, (unsigned)skipped, (unsigned)target_dest);
        share_close_pick_modal(&rt->ui);
        if (s_sh.btn_ftp_push) zvp_ui_set_focus_obj(&rt->ui, s_sh.btn_ftp_push);
        zvp_ui_refresh(&rt->ui);
    } else if (skipped > 0u && s_sh.pick_lbl_status) {
        zvp_ui_set_label_if_changed(s_sh.pick_lbl_status, "视频>200MB, 请点发网盘");
    }
}

static void on_pick_back_clicked(lv_event_t *e) { (void)e; zvp_runtime_t *rt = zvp_runtime_get(); share_close_pick_modal(rt ? &rt->ui : NULL); }
static void on_pick_filter_clicked(lv_event_t *e) { (void)e; s_sh.pick_filter = (uint8_t)((s_sh.pick_filter + 1u) & 3u); s_sh.pick_page = 0u; pick_rebuild_filter(); pick_refresh_ui(); }
static void on_pick_prev_clicked(lv_event_t *e) { (void)e; if (s_sh.pick_page > 0u) { s_sh.pick_page--; pick_refresh_ui(); } }
static void on_pick_next_clicked(lv_event_t *e) {
    (void)e;
    uint32_t pages = (s_sh.pick_filt_cnt + ZVP_PICK_PAGE_SZ - 1u) / ZVP_PICK_PAGE_SZ;
    if (s_sh.pick_page + 1u < pages) { s_sh.pick_page++; pick_refresh_ui(); }
}
static void on_pick_all_clicked(lv_event_t *e) {
    (void)e;
    if (s_sh.pick_sel_cnt > 0u) {
        memset(s_sh.pick_sel, 0, sizeof(s_sh.pick_sel));
        s_sh.pick_sel_cnt = 0u;
    } else {
        uint32_t base = s_sh.pick_page * ZVP_PICK_PAGE_SZ;
        for (uint32_t r = 0u; r < ZVP_PICK_PAGE_SZ; ++r) {
            uint32_t fi = base + r;
            if (fi >= s_sh.pick_filt_cnt) break;
            uint32_t idx = s_sh.pick_filt_idx[fi];
            if (!s_sh.pick_sel[idx] && s_sh.pick_sel_cnt < ZVP_PICK_SEL_MAX) {
                s_sh.pick_sel[idx] = 1u;
                s_sh.pick_sel_cnt++;
            }
        }
    }
    pick_refresh_ui();
}
static void on_pick_row_clicked(lv_event_t *e) { pick_toggle_row((uint32_t)(uintptr_t)lv_event_get_user_data(e)); }
static void on_pick_phone_clicked(lv_event_t *e) { (void)e; pick_send_selected(zvp_runtime_get(), (uint8_t)ZVP_FTP_DEST_PHONE); }
static void on_pick_disk_clicked(lv_event_t *e) { (void)e; pick_send_selected(zvp_runtime_get(), (uint8_t)ZVP_FTP_DEST_NETDISK); }

static lv_obj_t *make_pick_btn(lv_obj_t *parent, int x, int y, int w, int h,
                               const char *txt, lv_event_cb_t cb, lv_obj_t **out_lbl)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    zvp_ui_style_m1_card(b, false);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = zvp_ui_make_label(b, txt, &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(l);
    if (out_lbl) *out_lbl = l;
    return b;
}

static void share_open_pick_modal(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    if (!ui || !rt || !s_sh.sub_win) return;
    share_close_pick_modal(ui);
    memset(s_sh.pick_sel, 0, sizeof(s_sh.pick_sel));
    s_sh.pick_filter = 0u;
    s_sh.pick_page = 0u;
    s_sh.pick_sel_cnt = 0u;
    if (rt->share.ops.scan_dcim) {
        (void)rt->share.ops.scan_dcim(&s_sh.pick_vec, ZVP_SHARE_MAX_MEDIA);
        if (s_sh.pick_vec.count > 1u) {
            zvp_share_sort_media_desc(s_sh.pick_vec.items, s_sh.pick_vec.count);
        }
    }
    pick_rebuild_filter();

    lv_obj_t *m = lv_obj_create(s_sh.sub_win);
    lv_obj_set_pos(m, 0, 0);
    lv_obj_set_size(m, ZVP_SCREEN_WIDTH, 372);
    lv_obj_set_style_bg_color(m, lv_color_hex(0x0B0F14), 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(m, 0, 0);
    lv_obj_set_style_radius(m, 0, 0);
    lv_obj_set_style_pad_all(m, 0, 0);
    lv_obj_clear_flag(m, LV_OBJ_FLAG_SCROLLABLE);
    s_sh.pick_modal = m;

    s_sh.pick_btn_back   = make_pick_btn(m, 14, 6, 72, 36, "‹ 返回", on_pick_back_clicked, NULL);
    s_sh.pick_btn_filter = make_pick_btn(m, 94, 6, 118, 36, "全部", on_pick_filter_clicked, &s_sh.pick_lbl_filter);
    s_sh.pick_btn_prev   = make_pick_btn(m, 220, 6, 72, 36, "‹ 上页", on_pick_prev_clicked, NULL);
    s_sh.pick_lbl_page   = zvp_ui_make_label(m, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_sh.pick_lbl_page, 296, 14);
    lv_obj_set_width(s_sh.pick_lbl_page, 116);
    lv_obj_set_style_text_align(s_sh.pick_lbl_page, LV_TEXT_ALIGN_CENTER, 0);
    s_sh.pick_btn_next   = make_pick_btn(m, 416, 6, 72, 36, "下页 ›", on_pick_next_clicked, NULL);
    s_sh.pick_btn_all    = make_pick_btn(m, 496, 6, 130, 36, "全选本页", on_pick_all_clicked, &s_sh.pick_lbl_all);

    for (uint32_t r = 0u; r < ZVP_PICK_PAGE_SZ; ++r) {
        lv_obj_t *row = lv_button_create(m);
        lv_obj_set_pos(row, 14, 48 + (int)r * 38);
        lv_obj_set_size(row, 612, 34);
        zvp_ui_style_m1_card(row, false);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_add_event_cb(row, on_pick_row_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)r);
        lv_obj_t *chk = zvp_ui_make_label(row, "○", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(chk, 10, 6);
        lv_obj_t *tag = zvp_ui_make_label(row, "JPG", &zvp_font_zh18, lv_color_hex(0x38BDF8));
        lv_obj_set_pos(tag, 38, 6);
        lv_obj_t *nm = zvp_ui_make_label(row, "", &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(nm, 90, 6);
        lv_obj_set_width(nm, 316);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_CLIP);
        lv_obj_t *mt = zvp_ui_make_label(row, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(mt, 412, 6);
        lv_obj_set_width(mt, 188);
        lv_obj_set_style_text_align(mt, LV_TEXT_ALIGN_RIGHT, 0);
        s_sh.pick_rows[r] = row;
        s_sh.pick_row_chk[r] = chk;
        s_sh.pick_row_tag[r] = tag;
        s_sh.pick_row_name[r] = nm;
        s_sh.pick_row_meta[r] = mt;
    }

    s_sh.pick_lbl_status = zvp_ui_make_label(
        m, (s_sh.pick_filt_cnt == 0u) ? "未扫到 SD 媒体文件" : "点选/确认勾选 · 支持图+视频混选",
        &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_sh.pick_lbl_status, 14, 330);
    lv_obj_set_width(s_sh.pick_lbl_status, 228);
    lv_label_set_long_mode(s_sh.pick_lbl_status, LV_LABEL_LONG_CLIP);

    s_sh.pick_btn_phone = make_pick_btn(m, 248, 320, 206, 42, "发手机/实况 (0)", on_pick_phone_clicked, &s_sh.pick_lbl_phone);
    s_sh.pick_btn_disk  = make_pick_btn(m, 464, 320, 162, 42, "发网盘 (0)", on_pick_disk_clicked, &s_sh.pick_lbl_disk);

    pick_refresh_ui();
    zvp_ui_set_focus_obj(ui, (s_sh.pick_filt_cnt > 0u) ? s_sh.pick_rows[0] : s_sh.pick_btn_back);
}

static void on_pb_batch_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_sh.btn_pb_batch);
    if (rt->share.pb_batch_count > 0u) {
        __atomic_store_n(&rt->input.pb_batch_cmd, 3u, __ATOMIC_RELEASE);
        __atomic_add_fetch(&rt->input.pb_batch_seq, 1u, __ATOMIC_RELEASE);
        zvp_ui_refresh(&rt->ui);
    } else {
        share_open_pick_modal(&rt->ui, rt);
    }
}

static void on_pb_send_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_sh.btn_pb_send);
    if (zvp_share_cycle_pb_send_key(&rt->share, 1) == 0) {
        zvp_logf("[share] pb_send_key -> %u", (unsigned)rt->share.cfg.pb_send_key);
    }
    zvp_ui_refresh(&rt->ui);
}

static void on_ftp_push_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    /* Wi-Fi 未就绪时点「立即补传」自动拉起 Wi-Fi（未配 SSID 则弹出选热点窗），避免静默无效 */
    if (!rt->share.busy && rt->share.state != ZVP_SHARE_READY) {
        if (rt->share.cfg.wifi_mode == ZVP_SHARE_WIFI_STA && !rt->share.cfg.sta_ssid[0]) {
            share_open_ap_modal(&rt->ui, rt);
            return;
        }
        (void)zvp_share_set_enabled(&rt->share, true);
        zvp_ui_refresh(&rt->ui);
        return;
    }
    (void)zvp_share_trigger_ftp_push(&rt->share);
    zvp_ui_refresh(&rt->ui);
}

static lv_obj_t *make_tile(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h,
                           const char *title, lv_event_cb_t cb, lv_obj_t **out_val)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    zvp_ui_style_m1_card(b, false);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lt = zvp_ui_make_label(b, title, &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(lt, 12, 6);
    lv_obj_set_width(lt, w - 24);
    lv_label_set_long_mode(lt, LV_LABEL_LONG_CLIP);

    lv_obj_t *lv = zvp_ui_make_label(b, "", &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lv, 12, 28);
    lv_obj_set_width(lv, w - 24);
    lv_label_set_long_mode(lv, LV_LABEL_LONG_CLIP);
    *out_val = lv;
    return b;
}

void zvp_ui_share_subpage_build(zvp_ui_t *ui, lv_obj_t *page,
                                void (*on_back)(zvp_ui_t *ui))
{
    (void)ui;
    memset(&s_sh, 0, sizeof(s_sh));
    s_sh.on_back = on_back;

    lv_obj_t *win = lv_obj_create(page);
    lv_obj_set_pos(win, 0, 0);
    lv_obj_set_size(win, ZVP_SCREEN_WIDTH, 372);
    lv_obj_set_style_bg_color(win, ZVP_COLOR_M1_CANVAS, 0);
    lv_obj_set_style_bg_opa(win, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(win, 0, 0);
    lv_obj_set_style_radius(win, 0, 0);
    lv_obj_set_style_pad_all(win, 0, 0);
    lv_obj_clear_flag(win, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(win, LV_OBJ_FLAG_HIDDEN);
    s_sh.sub_win = win;

    /* 顶栏 (0,0,640x50) */
    s_sh.btn_back = lv_button_create(win);
    lv_obj_set_pos(s_sh.btn_back, 16, 5);
    lv_obj_set_size(s_sh.btn_back, 92, 40);
    zvp_ui_style_m1_mini_btn(s_sh.btn_back, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_sh.btn_back, on_back_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbk = zvp_ui_make_label(s_sh.btn_back,
                                      ZVP_TR("< 返回", "< Back", "< Lùi", "< 戻る", "< กลับ", "< Kembali", "< 返回"),
                                      &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lbk);

    lv_obj_t *lt = zvp_ui_make_label(win,
                                     ZVP_TR("无线文件共享", "Wireless Share", "Chia sẻ Wi-Fi", "無線ファイル共有", "แชร์ไฟล์ Wi-Fi", "Berbagi Nirkabel", "無線檔案共享"),
                                     &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt, 118, 12);
    lv_obj_set_width(lt, 260);
    lv_label_set_long_mode(lt, LV_LABEL_LONG_CLIP);

    s_sh.badge_state = zvp_ui_make_m1_badge(win, &s_sh.lbl_state);
    lv_obj_set_pos(s_sh.badge_state, 398, 10);

    s_sh.btn_toggle = lv_button_create(win);
    lv_obj_set_pos(s_sh.btn_toggle, 512, 5);
    lv_obj_set_size(s_sh.btn_toggle, 112, 40);
    zvp_ui_style_m1_mini_btn(s_sh.btn_toggle, ZVP_UI_TONE_AMBER);
    lv_obj_add_event_cb(s_sh.btn_toggle, on_toggle_clicked, LV_EVENT_CLICKED, NULL);
    s_sh.lbl_toggle = zvp_ui_make_label(s_sh.btn_toggle,
                                        ZVP_TR("开启", "Start", "Bật", "開始", "เปิด", "Mulai", "開啟"),
                                        &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_center(s_sh.lbl_toggle);

    (void)zvp_ui_make_divider(win, 16, 49, 608, 1, ZVP_UI_OPA_B1_DIVIDER);

    /* 状态概览卡片 (16, 55, 608x58) */
    lv_obj_t *st_card = zvp_ui_make_panel(win, 16, 55, 608, 58, LV_OPA_COVER);
    lv_obj_set_style_bg_color(st_card, ZVP_COLOR_M1_CARD, 0);
    lv_obj_clear_flag(st_card, LV_OBJ_FLAG_CLICKABLE);

    s_sh.lbl_status = zvp_ui_make_label(st_card, "", &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(s_sh.lbl_status, 14, 6);
    lv_obj_set_width(s_sh.lbl_status, 580);
    lv_label_set_long_mode(s_sh.lbl_status, LV_LABEL_LONG_CLIP);

    s_sh.lbl_metrics = zvp_ui_make_label(st_card, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_sh.lbl_metrics, 14, 32);
    lv_obj_set_width(s_sh.lbl_metrics, 580);
    lv_label_set_long_mode(s_sh.lbl_metrics, LV_LABEL_LONG_CLIP);

    /* 行 1 (y=120, h=56): Wi-Fi 模式 / 选路由器 / 热点信道 */
    s_sh.btn_wifi_mode = make_tile(win, 16, 120, 196, 56,
                                   ZVP_TR("Wi-Fi 模式", "Wi-Fi Mode", "Chế độ Wi-Fi", "Wi-Fiモード", "โหมด Wi-Fi", "Mode Wi-Fi", "Wi-Fi 模式"),
                                   on_wifi_mode_clicked, &s_sh.lbl_wifi_mode_val);
    s_sh.btn_router    = make_tile(win, 222, 120, 196, 56,
                                   ZVP_TR("连接路由器 (STA)", "Router Wi-Fi", "Chọn Router", "ルーター接続", "เชื่อมต่อเราเตอร์", "Wi-Fi Router", "連線路由器 (STA)"),
                                   on_router_clicked, &s_sh.lbl_router_val);
    s_sh.btn_channel   = make_tile(win, 428, 120, 196, 56,
                                   ZVP_TR("热点信道", "AP Channel", "Kênh AP", "APチャンネル", "ช่องสัญญาณ AP", "Kanal AP", "熱點通道"),
                                   on_channel_clicked, &s_sh.lbl_channel_val);

    /* 行 2 (y=183, h=56): 网页快传码 / FTP 边拍推 / 开机自启 / 传图路径（对称四列） */
    s_sh.btn_qr         = make_tile(win, 16, 183, 146, 56,
                                    ZVP_TR("网页快传码", "QR Connect", "Mã QR Web", "QR接続", "คิวอาร์", "Koneksi QR", "網頁快傳碼"),
                                    on_qr_clicked, &s_sh.lbl_qr_val);
    s_sh.btn_ftp_auto   = make_tile(win, 170, 183, 146, 56,
                                    ZVP_TR("FTP边拍推", "FTP Auto", "FTP tự động", "FTP自動", "FTP อัตโนมัติ", "FTP Oto", "FTP邊拍推"),
                                    on_ftp_auto_clicked, &s_sh.lbl_ftp_auto_val);
    s_sh.btn_auto_start = make_tile(win, 324, 183, 146, 56,
                                    ZVP_TR("开机自启", "Auto Start", "Tự bật", "起動自動ON", "เปิดอัตโนมัติ", "Mulai Oto", "開機自啟"),
                                    on_auto_start_clicked, &s_sh.lbl_auto_start_val);
    s_sh.btn_ftp_dest   = make_tile(win, 478, 183, 146, 56,
                                    ZVP_TR("传图路径", "FTP Dest", "Đích FTP", "送信先", "ปลายทาง", "Tujuan FTP", "傳圖路徑"),
                                    on_ftp_dest_clicked, &s_sh.lbl_ftp_dest_val);

    /* 行 3 (y=246, h=56): 标记样式选择 (402px) + 短视频转实况开关 (196px) */
    s_sh.btn_ftp_wm    = make_tile(win, 16, 246, 402, 56,
                                   ZVP_TR("标记样式 (WM · 左右/确认切换)", "Watermark Style (WM · L/R/OK)", "Kiểu đóng dấu (WM)", "透かしスタイル (WM)", "สไตล์ลายน้ำ (WM)", "Gaya Watermark (WM)", "標記樣式 (WM · 左右/確認切換)"),
                                   on_ftp_wm_clicked, &s_sh.lbl_ftp_wm_val);
    s_sh.btn_ftp_live  = make_tile(win, 428, 246, 196, 56,
                                   ZVP_TR("短视频转实况", "Clip -> Live", "Video -> Live", "動画→ライブ", "วิดีโอ→Live", "Video -> Live", "短片轉實況"),
                                   on_ftp_live_clicked, &s_sh.lbl_ftp_live_val);

    /* 行 4 (y=309, h=56): 立即推图 (294px) + 批量投送 (146px) + 回放快传键 (148px) */
    s_sh.btn_ftp_push = lv_button_create(win);
    lv_obj_set_pos(s_sh.btn_ftp_push, 16, 309);
    lv_obj_set_size(s_sh.btn_ftp_push, 294, 56);
    zvp_ui_style_m1_card(s_sh.btn_ftp_push, false);
    lv_obj_add_event_cb(s_sh.btn_ftp_push, on_ftp_push_clicked, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lf_t = zvp_ui_make_label(s_sh.btn_ftp_push,
                                       ZVP_TR("推送待传到 FTP",
                                              "Push Pending",
                                              "Đẩy ảnh chờ",
                                              "未送信FTP送信",
                                              "ส่งภาพไป FTP", "Kirim ke FTP", "推送待傳到 FTP"),
                                       &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lf_t, 12, 6);
    s_sh.lbl_ftp_push_title = lf_t;
    s_sh.lbl_ftp_push_val = zvp_ui_make_label(s_sh.btn_ftp_push, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_sh.lbl_ftp_push_val, 12, 30);
    lv_obj_set_width(s_sh.lbl_ftp_push_val, 270);
    lv_label_set_long_mode(s_sh.lbl_ftp_push_val, LV_LABEL_LONG_CLIP);

    s_sh.btn_pb_batch = make_tile(win, 320, 309, 146, 56,
                                  ZVP_TR("批量投送", "Batch Send", "Gửi hàng loạt", "一括送信", "ส่งเป็นชุด", "Kirim Batch", "批次投送"),
                                  on_pb_batch_clicked, &s_sh.lbl_pb_batch_val);

    s_sh.btn_pb_send = make_tile(win, 476, 309, 148, 56,
                                 ZVP_TR("回放快传键", "PB Hotkey", "Phím PB", "再生送信", "ปุ่มส่งดู", "Tombol PB", "回放快傳鍵"),
                                 on_pb_send_clicked, &s_sh.lbl_pb_send_val);
}

void zvp_ui_share_subpage_show(zvp_ui_t *ui, zvp_runtime_t *rt, bool show)
{
    if (!s_sh.sub_win) return;
    s_sh.sub_open = show;
    if (!show) {
        share_close_ap_modal(ui);
        share_close_qr_modal(ui);
    }
    zvp_ui_set_hidden_if_changed(s_sh.sub_win, !show);
    if (show && rt) {
        zvp_ui_share_subpage_refresh(ui, rt);
    }
}

bool zvp_ui_share_subpage_is_open(void)
{
    return s_sh.sub_open;
}

lv_obj_t *zvp_ui_share_subpage_initial_focus(void)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    /* Wi-Fi 已就绪时默认聚焦「立即推送」，避免误按 OK 关掉热点/连接 */
    if (rt && rt->share.state == ZVP_SHARE_READY && s_sh.btn_ftp_push) {
        return s_sh.btn_ftp_push;
    }
    return s_sh.btn_toggle;
}

void zvp_ui_share_subpage_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!rt || !s_sh.sub_win || !s_sh.sub_open) return;
    const zvp_share_ctx_t *sh = &rt->share;

    if (s_sh.reconnect_after_stop && sh->state == ZVP_SHARE_OFF && !sh->busy) {
        s_sh.reconnect_after_stop = false;
        (void)zvp_share_set_enabled(&((zvp_runtime_t *)rt)->share, true);
        sh = &rt->share;
    }

    if (s_sh.scan_dirty && s_sh.ap_modal) {
        share_ap_rebuild_list(rt);
        s_sh.scan_dirty = false;
    }
    if (s_sh.ap_modal && !s_sh.scan_busy) {
        if (s_sh.ap_lbl_scan) {
            zvp_ui_set_label_if_changed(
                s_sh.ap_lbl_scan,
                ZVP_TR("扫描", "Scan", "Quét", "スキャン", "สแกน", "Pindai", "掃描"));
        }
        if (s_sh.ap_btn_scan) {
            zvp_ui_set_mini_btn_tone(s_sh.ap_btn_scan, ZVP_UI_TONE_AMBER);
        }
    }

    const char *st_lbl = ZVP_TR("待机", "OFF", "Tắt", "待機", "ปิด", "OFF", "待機");
    zvp_ui_tone_t st_tone = ZVP_UI_TONE_NEUTRAL;
    if (sh->state == ZVP_SHARE_READY) {
        st_lbl = ZVP_TR("运行中", "READY", "Sẵn sàng", "稼働中", "พร้อม", "SIAP", "執行中");
        st_tone = ZVP_UI_TONE_GREEN;
    } else if (sh->state == ZVP_SHARE_STARTING || sh->state == ZVP_SHARE_STOPPING) {
        st_lbl = ZVP_TR("处理中", "BUSY", "Đang xử lý", "処理中", "กำลังทำงาน", "SIBUK", "處理中");
        st_tone = ZVP_UI_TONE_AMBER;
    } else if (sh->state == ZVP_SHARE_ERR) {
        st_lbl = ZVP_TR("错误", "ERR", "Lỗi", "異常", "ผิดพลาด", "ERR", "錯誤");
        st_tone = ZVP_UI_TONE_RED;
    }
    zvp_ui_set_m1_badge(s_sh.badge_state, s_sh.lbl_state, st_lbl, st_tone);

    bool act = (sh->state == ZVP_SHARE_READY || sh->desired_enabled);
    zvp_ui_set_mini_btn_tone(s_sh.btn_toggle, act ? ZVP_UI_TONE_RED : ZVP_UI_TONE_AMBER);
    zvp_ui_set_label_if_changed(s_sh.lbl_toggle,
                                act ? ZVP_TR("关闭", "Stop", "Tắt", "停止", "ปิด", "Henti", "關閉")
                                    : ZVP_TR("开启", "Start", "Bật", "開始", "เปิด", "Mulai", "開啟"));

    zvp_ui_set_label_if_changed(s_sh.lbl_status, sh->status_text);

    char mline[128];
    snprintf(mline, sizeof(mline),
             ZVP_TR("媒体 %u (JPG %u / RAW %u / MP4 %u) · HTTP %uKB/s",
                    "Media %u (JPG %u / RAW %u / MP4 %u) · HTTP %uKB/s",
                    "Tệp %u (JPG %u / RAW %u / MP4 %u) · HTTP %uKB/s",
                    "メディア %u (JPG %u / RAW %u / MP4 %u) · HTTP %uKB/s",
                    "ไฟล์ %u (JPG %u / RAW %u / MP4 %u) · HTTP %uKB/s", "Media %u (JPG %u / RAW %u / MP4 %u) · HTTP %uKB/s", "媒體 %u (JPG %u / RAW %u / MP4 %u) · HTTP %uKB/s"),
             (unsigned)sh->media_count, (unsigned)sh->media_jpg_count,
             (unsigned)sh->media_arw_count, (unsigned)sh->media_mp4_count,
             (unsigned)sh->http_last_kbps);
    zvp_ui_set_label_if_changed(s_sh.lbl_metrics, mline);

    zvp_ui_set_label_if_changed(
        s_sh.lbl_wifi_mode_val,
        (sh->cfg.wifi_mode == ZVP_SHARE_WIFI_AP)
            ? ZVP_TR("5G 热点 AP", "AP Hotspot", "Phát AP", "AP親機", "ฮอตสปอต AP", "Hotspot AP", "5G 熱點 AP")
            : ZVP_TR("连路由器 STA", "STA Client", "Kết nối STA", "STA子機", "เชื่อมต่อ STA", "Klien STA", "連路由器 STA"));

    zvp_ui_set_label_if_changed(
        s_sh.lbl_router_val,
        sh->cfg.sta_ssid[0]
            ? sh->cfg.sta_ssid
            : ZVP_TR("点击选择 >", "Select >", "Chọn >", "選択 >", "เลือก >", "Pilih >", "點選選擇 >"));

    char chb[32];
    if (sh->cfg.ap_channel == 149u) {
        snprintf(chb, sizeof(chb), "Ch.149 ★ 5G");
    } else if (sh->cfg.ap_channel == 36u) {
        snprintf(chb, sizeof(chb), "Ch.36 5G");
    } else {
        snprintf(chb, sizeof(chb), "Ch.%u (%s)",
                 (unsigned)sh->cfg.ap_channel,
                 (sh->cfg.ap_channel >= 36u) ? "5G" : "2.4G");
    }
    zvp_ui_set_label_if_changed(s_sh.lbl_channel_val, chb);
    lv_obj_set_style_text_color(
        s_sh.lbl_channel_val,
        (sh->cfg.wifi_mode == ZVP_SHARE_WIFI_AP) ? ZVP_COLOR_WHITE : ZVP_COLOR_TEXT_DIS,
        0);

    zvp_ui_set_label_if_changed(s_sh.lbl_qr_val,
                                ZVP_TR("扫码打开 >", "Show QR >", "Mở QR >", "表示 >", "แสดง QR >", "Lihat QR >", "掃碼開啟 >"));

    bool ftp_auto = (sh->cfg.ftp_enabled != 0u && sh->cfg.ftp_auto_push != 0u);
    zvp_ui_set_m1_card_active(s_sh.btn_ftp_auto, ftp_auto);
    zvp_ui_set_label_if_changed(
        s_sh.lbl_ftp_auto_val,
        ftp_auto ? ZVP_TR("自动开启", "Auto ON", "Tự động bật", "自動オン", "อัตโนมัติเปิด", "Oto ON", "自動開啟")
                 : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"));

    if (s_sh.btn_auto_start && s_sh.lbl_auto_start_val) {
        bool auto_start = (sh->cfg.auto_start != 0u);
        zvp_ui_set_m1_card_active(s_sh.btn_auto_start, auto_start);
        zvp_ui_set_label_if_changed(
            s_sh.lbl_auto_start_val,
            auto_start ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON", "已開啟")
                       : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"));
    }

    if (s_sh.btn_ftp_dest && s_sh.lbl_ftp_dest_val) {
        bool has_ftp = (strncmp(sh->cfg.ftp_url, "ftp://", 6) == 0);
        bool relay_on = has_ftp && (sh->cfg.ftp_dest != ZVP_FTP_DEST_NETDISK || sh->cfg.ftp_wm_style != ZVP_FTP_WM_OFF);
        zvp_ui_set_m1_card_active(s_sh.btn_ftp_dest, sh->cfg.ftp_dest != ZVP_FTP_DEST_NETDISK);
        const char *d_lbl = ZVP_TR("网盘 :5221", "Cloud :5221", "Cloud :5221", "クラウド :5221", "คลาวด์ :5221", "Cloud :5221", "網盤 :5221");
        if (!has_ftp) {
            d_lbl = ZVP_TR("未配置 FTP", "No FTP URL", "Chưa có FTP", "FTP未設定", "ยังไม่ตั้ง FTP", "Belum ada FTP", "未配置 FTP");
        } else if (sh->cfg.ftp_dest == ZVP_FTP_DEST_PHONE) {
            d_lbl = ZVP_TR("手机相册", "Phone Album", "Album ĐT", "スマホ写真", "อัลบั้มมือถือ", "Album HP", "手機相冊");
        } else if (sh->cfg.ftp_dest == ZVP_FTP_DEST_BOTH) {
            d_lbl = ZVP_TR("网盘+相册", "Both", "Cả hai", "両方保存", "ทั้งสอง", "Keduanya", "網盤+相冊");
        } else if (relay_on) {
            d_lbl = ZVP_TR("网盘 :5225", "Cloud :5225", "Cloud :5225", "クラウド :5225", "คลาวด์ :5225", "Cloud :5225", "網盤 :5225");
        }
        zvp_ui_set_label_if_changed(s_sh.lbl_ftp_dest_val, d_lbl);
    }

    if (s_sh.btn_ftp_wm && s_sh.lbl_ftp_wm_val) {
        bool has_ftp = (strncmp(sh->cfg.ftp_url, "ftp://", 6) == 0);
        bool wm_on = has_ftp && (sh->cfg.ftp_wm_style != ZVP_FTP_WM_OFF);
        zvp_ui_set_m1_card_active(s_sh.btn_ftp_wm, wm_on);
        static const char *const k_wm_labels[ZVP_FTP_WM_COUNT] = {
            "原图 · 关闭标记",
            "无框 · 底中 (默认)",
            "无框 · 右下",
            "白框 · 纯享",
            "白框 · 参数 (徕卡)",
            "黑框 · 胶片参数",
            "柔光虚化 · 参数框"
        };
        static const char *const k_wm_labels_en[ZVP_FTP_WM_COUNT] = {
            "Original · Watermark OFF",
            "Frameless · Bottom Center (Default)",
            "Frameless · Bottom Right",
            "White Frame · Clean",
            "White Frame · Leica EXIF",
            "Dark Frame · Film EXIF",
            "Frosted Blur · EXIF Card"
        };
        uint8_t idx = (sh->cfg.ftp_wm_style < ZVP_FTP_WM_COUNT) ? sh->cfg.ftp_wm_style : 0u;
        char wline[96];
        if (!has_ftp) {
            snprintf(wline, sizeof(wline), "%s",
                     ZVP_TR("未配置 FTP 地址", "No FTP URL configured", "Chưa có FTP", "FTP未設定", "ยังไม่ตั้ง FTP", "Belum ada FTP", "未配置 FTP 地址"));
        } else {
            snprintf(wline, sizeof(wline), "%s   (%u/%u)",
                     ZVP_TR(k_wm_labels[idx], k_wm_labels_en[idx], k_wm_labels_en[idx], k_wm_labels_en[idx], k_wm_labels_en[idx], k_wm_labels_en[idx], k_wm_labels[idx]),
                     (unsigned)(idx + 1u), (unsigned)ZVP_FTP_WM_COUNT);
        }
        zvp_ui_set_label_if_changed(s_sh.lbl_ftp_wm_val, wline);
    }

    if (s_sh.btn_ftp_live && s_sh.lbl_ftp_live_val) {
        static const char *k_live_zh[ZVP_FTP_LIVE_COUNT] = {
            "关闭 · 仅传照片",
            "仅实况 · <=200MB",
            "双导出 · 实况+原片",
            "仅原片 · <=200MB"
        };
        static const char *k_live_en[ZVP_FTP_LIVE_COUNT] = {
            "OFF (Photos only)",
            "Live Only (<=200MB)",
            "Both (Live + Raw)",
            "Raw MP4 Only"
        };
        uint8_t lm = (sh->cfg.ftp_live_video < ZVP_FTP_LIVE_COUNT) ? sh->cfg.ftp_live_video : 0u;
        bool live_on = (lm != ZVP_FTP_LIVE_OFF);
        bool need_phone = live_on && (sh->cfg.ftp_dest == ZVP_FTP_DEST_NETDISK);
        zvp_ui_set_m1_card_active(s_sh.btn_ftp_live, live_on && !need_phone);
        zvp_ui_set_label_if_changed(
            s_sh.lbl_ftp_live_val,
            need_phone ? ZVP_TR("需选相册/双存", "Need Phone/Both", "Cần Album/Cả2", "写真保存必須", "เลือกมือถือ/คู่", "Pilih HP/Keduanya", "需選相冊/雙存")
                       : ZVP_TR(k_live_zh[lm], k_live_en[lm], k_live_en[lm], k_live_en[lm], k_live_en[lm], k_live_en[lm], k_live_zh[lm]));
    }

    if (s_sh.lbl_ftp_push_title) {
        bool offline = (!sh->busy && sh->state != ZVP_SHARE_READY);
        zvp_ui_set_label_if_changed(
            s_sh.lbl_ftp_push_title,
            offline ? ZVP_TR("开启 Wi-Fi 并推送待传照片到 FTP",
                             "Start Wi-Fi & Push Pending Photos to FTP",
                             "Bật Wi-Fi & Đẩy ảnh chờ lên FTP",
                             "Wi-Fi開始して未送信写真をFTPへ送信",
                             "เปิด Wi-Fi และส่งภาพไป FTP",
                             "Nyalakan Wi-Fi & Kirim Foto ke FTP",
                             "開啟 Wi-Fi 並推送待傳照片到 FTP")
                    : ZVP_TR("立即推送待传照片到 FTP 服务器",
                             "Push Pending Photos to FTP Now",
                             "Đẩy ngay ảnh chờ lên FTP",
                             "未送信写真を今すぐFTPへ送信",
                             "ส่งภาพที่รออยู่ไป FTP ทันที",
                             "Kirim Foto Tertunda ke FTP",
                             "立即推送待傳照片到 FTP 伺服器"));
    }
    if (s_sh.btn_pb_batch && s_sh.lbl_pb_batch_val) {
        uint32_t bc = sh->pb_batch_count;
        zvp_ui_set_m1_card_active(s_sh.btn_pb_batch, bc > 0u);
        char btxt[32];
        if (bc > 0u) {
            snprintf(btxt, sizeof(btxt), ZVP_TR("发已选 %u 项", "Send %u", "Gửi %u", "%u 枚送信", "ส่ง %u", "Kirim %u", "發已選 %u 項"), (unsigned)bc);
        } else {
            snprintf(btxt, sizeof(btxt), "%s", ZVP_TR("多选图/视频", "Pick Media", "Chọn tệp", "複数選択", "เลือกหลายไฟล์", "Pilih Batch", "多選圖/影片"));
        }
        zvp_ui_set_label_if_changed(s_sh.lbl_pb_batch_val, btxt);
    }

    if (s_sh.btn_pb_send && s_sh.lbl_pb_send_val) {
        uint8_t pk = sh->cfg.pb_send_key;
        zvp_ui_set_m1_card_active(s_sh.btn_pb_send, pk != 0u);
        const char *pl = (pk == 1u) ? ZVP_TR("REC 键 (推荐)", "REC Key", "Nút REC", "REC ボタン", "ปุ่ม REC", "Tombol REC", "REC 鍵 (推薦)")
                       : (pk == 2u) ? ZVP_TR("Fn 键", "Fn Key", "Nút Fn", "Fn ボタン", "ปุ่ม Fn", "Tombol Fn", "Fn 鍵")
                                    : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉");
        zvp_ui_set_label_if_changed(s_sh.lbl_pb_send_val, pl);
    }

    zvp_ui_set_label_if_changed(s_sh.lbl_ftp_push_val, sh->ftp_status_text);
}

bool zvp_ui_share_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    if (!s_sh.sub_open) return false;
    if (s_sh.kb_modal) {
        if (act_mask & ZVP_ACT_NAV_LEFT) {
            share_close_kb_modal(ui);
        }
        return true;
    }
    if (s_sh.ap_modal) {
        lv_obj_t *cur = ui->focused_obj;
        if (cur == s_sh.ap_btn_back) {
            if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.ap_btn_sd);
            else if (act_mask & ZVP_ACT_DIAL_PREV) {
                zvp_ui_set_focus_obj(ui, (s_sh.ap_row_cnt > 0u) ? s_sh.ap_rows[s_sh.ap_row_cnt - 1u] : s_sh.ap_btn_scan);
            }
            else if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) share_close_ap_modal(ui);
            else if (act_mask & ZVP_ACT_NAV_DOWN && s_sh.ap_row_cnt > 0u) zvp_ui_set_focus_obj(ui, s_sh.ap_rows[0]);
            return true;
        }
        if (cur == s_sh.ap_btn_sd) {
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.ap_btn_back);
            else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.ap_btn_scan);
            else if (act_mask & ZVP_ACT_NAV_ENTER) on_ap_sd_clicked(NULL);
            else if (act_mask & ZVP_ACT_NAV_DOWN && s_sh.ap_row_cnt > 0u) zvp_ui_set_focus_obj(ui, s_sh.ap_rows[0]);
            return true;
        }
        if (cur == s_sh.ap_btn_scan) {
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.ap_btn_sd);
            else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
                zvp_ui_set_focus_obj(ui, (s_sh.ap_row_cnt > 0u) ? s_sh.ap_rows[0] : s_sh.ap_btn_back);
            }
            else if (act_mask & ZVP_ACT_NAV_ENTER) on_ap_scan_clicked(NULL);
            return true;
        }
        for (uint32_t i = 0u; i < s_sh.ap_row_cnt; ++i) {
            if (cur == s_sh.ap_rows[i]) {
                if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
                    zvp_ui_set_focus_obj(ui, (i > 0u) ? s_sh.ap_rows[i - 1u] : s_sh.ap_btn_scan);
                } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
                    if (i + 1u < s_sh.ap_row_cnt) zvp_ui_set_focus_obj(ui, s_sh.ap_rows[i + 1u]);
                    else if (act_mask & ZVP_ACT_DIAL_NEXT) zvp_ui_set_focus_obj(ui, s_sh.ap_btn_back);
                } else if (act_mask & ZVP_ACT_NAV_LEFT) {
                    share_close_ap_modal(ui);
                } else if (act_mask & ZVP_ACT_NAV_ENTER) {
                    const zvp_share_ap_item_t *ap = &rt->share.scan_aps[i];
                    if (!ap->secured) {
                        (void)zvp_share_set_sta_credentials(&rt->share, ap->ssid, "", true);
                        share_close_ap_modal(ui);
                        if (rt->share.state == ZVP_SHARE_READY) {
                            s_sh.reconnect_after_stop = true;
                            (void)zvp_share_set_enabled(&rt->share, false);
                        } else {
                            s_sh.reconnect_after_stop = false;
                            (void)zvp_share_set_enabled(&rt->share, true);
                        }
                        zvp_ui_refresh(ui);
                    } else {
                        share_open_kb_modal(ui, rt, ap->ssid);
                    }
                }
                return true;
            }
        }
        if (act_mask & ZVP_ACT_NAV_LEFT) share_close_ap_modal(ui);
        return true;
    }
    if (s_sh.pick_modal) {
        lv_obj_t *cur = ui->focused_obj;
        if (cur == s_sh.pick_btn_back) {
            if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.pick_btn_filter);
            else if (act_mask & ZVP_ACT_NAV_DOWN && s_sh.pick_filt_cnt > 0u) zvp_ui_set_focus_obj(ui, s_sh.pick_rows[0]);
            else if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) share_close_pick_modal(ui);
            return true;
        }
        if (cur == s_sh.pick_btn_filter) {
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.pick_btn_back);
            else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.pick_btn_prev);
            else if (act_mask & ZVP_ACT_NAV_DOWN && s_sh.pick_filt_cnt > 0u) zvp_ui_set_focus_obj(ui, s_sh.pick_rows[0]);
            else if (act_mask & ZVP_ACT_NAV_ENTER) on_pick_filter_clicked(NULL);
            return true;
        }
        if (cur == s_sh.pick_btn_prev) {
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.pick_btn_filter);
            else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.pick_btn_next);
            else if (act_mask & ZVP_ACT_NAV_DOWN && s_sh.pick_filt_cnt > 0u) zvp_ui_set_focus_obj(ui, s_sh.pick_rows[0]);
            else if (act_mask & ZVP_ACT_NAV_ENTER) on_pick_prev_clicked(NULL);
            return true;
        }
        if (cur == s_sh.pick_btn_next) {
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.pick_btn_prev);
            else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.pick_btn_all);
            else if (act_mask & ZVP_ACT_NAV_DOWN && s_sh.pick_filt_cnt > 0u) zvp_ui_set_focus_obj(ui, s_sh.pick_rows[0]);
            else if (act_mask & ZVP_ACT_NAV_ENTER) on_pick_next_clicked(NULL);
            return true;
        }
        if (cur == s_sh.pick_btn_all) {
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.pick_btn_next);
            else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT) && s_sh.pick_filt_cnt > 0u) zvp_ui_set_focus_obj(ui, s_sh.pick_rows[0]);
            else if (act_mask & ZVP_ACT_NAV_ENTER) on_pick_all_clicked(NULL);
            return true;
        }
        if (cur == s_sh.pick_btn_phone) {
            if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.pick_btn_disk);
            else if (act_mask & ZVP_ACT_NAV_UP && s_sh.pick_filt_cnt > 0u) zvp_ui_set_focus_obj(ui, s_sh.pick_rows[0]);
            else if (act_mask & ZVP_ACT_NAV_LEFT) share_close_pick_modal(ui);
            else if (act_mask & ZVP_ACT_NAV_ENTER) on_pick_phone_clicked(NULL);
            return true;
        }
        if (cur == s_sh.pick_btn_disk) {
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.pick_btn_phone);
            else if (act_mask & ZVP_ACT_NAV_UP && s_sh.pick_filt_cnt > 0u) zvp_ui_set_focus_obj(ui, s_sh.pick_rows[0]);
            else if (act_mask & ZVP_ACT_NAV_ENTER) on_pick_disk_clicked(NULL);
            return true;
        }
        for (uint32_t r = 0u; r < ZVP_PICK_PAGE_SZ; ++r) {
            if (cur == s_sh.pick_rows[r]) {
                uint32_t base = s_sh.pick_page * ZVP_PICK_PAGE_SZ;
                uint32_t vis_cnt = (s_sh.pick_filt_cnt > base) ? (s_sh.pick_filt_cnt - base) : 0u;
                if (vis_cnt > ZVP_PICK_PAGE_SZ) vis_cnt = ZVP_PICK_PAGE_SZ;
                if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
                    zvp_ui_set_focus_obj(ui, (r > 0u) ? s_sh.pick_rows[r - 1u] : s_sh.pick_btn_filter);
                } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
                    if (r + 1u < vis_cnt) zvp_ui_set_focus_obj(ui, s_sh.pick_rows[r + 1u]);
                    else zvp_ui_set_focus_obj(ui, s_sh.pick_btn_phone);
                } else if (act_mask & ZVP_ACT_NAV_LEFT) {
                    if (s_sh.pick_page > 0u) { s_sh.pick_page--; pick_refresh_ui(); }
                    else share_close_pick_modal(ui);
                } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
                    uint32_t pages = (s_sh.pick_filt_cnt + ZVP_PICK_PAGE_SZ - 1u) / ZVP_PICK_PAGE_SZ;
                    if (s_sh.pick_page + 1u < pages) { s_sh.pick_page++; pick_refresh_ui(); }
                } else if (act_mask & ZVP_ACT_NAV_ENTER) {
                    pick_toggle_row(r);
                }
                return true;
            }
        }
        if (act_mask & ZVP_ACT_NAV_LEFT) share_close_pick_modal(ui);
        return true;
    }
    if (s_sh.qr_modal) {
        if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
            share_close_qr_modal(ui);
        }
        return true;
    }

    lv_obj_t *cur = ui->focused_obj;
    if (cur == s_sh.btn_back) {
        if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.btn_toggle);
        else if (act_mask & ZVP_ACT_DIAL_PREV) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_push);
        else if (act_mask & ZVP_ACT_NAV_DOWN) zvp_ui_set_focus_obj(ui, s_sh.btn_wifi_mode);
        else if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) { if (s_sh.on_back) s_sh.on_back(ui); }
        return true;
    }
    if (cur == s_sh.btn_toggle) {
        if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.btn_back);
        else if (act_mask & ZVP_ACT_DIAL_NEXT) zvp_ui_set_focus_obj(ui, s_sh.btn_wifi_mode);
        else if (act_mask & ZVP_ACT_NAV_DOWN) zvp_ui_set_focus_obj(ui, s_sh.btn_channel);
        else if (act_mask & ZVP_ACT_NAV_ENTER) on_toggle_clicked(NULL);
        return true;
    }
    if (cur == s_sh.btn_wifi_mode) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_sh.btn_back);
        else if (act_mask & ZVP_ACT_NAV_LEFT) { if (s_sh.on_back) s_sh.on_back(ui); }
        else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.btn_router);
        else if (act_mask & ZVP_ACT_NAV_DOWN) zvp_ui_set_focus_obj(ui, s_sh.btn_qr);
        else if (act_mask & ZVP_ACT_DIAL_PREV) zvp_ui_set_focus_obj(ui, s_sh.btn_toggle);
        else if (act_mask & ZVP_ACT_NAV_ENTER) on_wifi_mode_clicked(NULL);
        return true;
    }
    if (cur == s_sh.btn_router) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_sh.btn_toggle);
        else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.btn_wifi_mode);
        else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.btn_channel);
        else if (act_mask & ZVP_ACT_NAV_DOWN) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_auto);
        else if (act_mask & ZVP_ACT_NAV_ENTER) share_open_ap_modal(ui, rt);
        return true;
    }
    if (cur == s_sh.btn_channel) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_sh.btn_toggle);
        else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.btn_router);
        else if (act_mask & ZVP_ACT_DIAL_NEXT) zvp_ui_set_focus_obj(ui, s_sh.btn_qr);
        else if (act_mask & ZVP_ACT_NAV_DOWN) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_dest);
        else if (act_mask & ZVP_ACT_NAV_ENTER) on_channel_clicked(NULL);
        return true;
    }
    if (cur == s_sh.btn_qr) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_sh.btn_wifi_mode);
        else if (act_mask & ZVP_ACT_NAV_LEFT) { if (s_sh.on_back) s_sh.on_back(ui); }
        else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_auto);
        else if (act_mask & ZVP_ACT_NAV_DOWN) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_wm);
        else if (act_mask & ZVP_ACT_DIAL_PREV) zvp_ui_set_focus_obj(ui, s_sh.btn_channel);
        else if (act_mask & ZVP_ACT_NAV_ENTER) share_open_qr_modal(ui, rt);
        return true;
    }
    if (cur == s_sh.btn_ftp_auto) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_sh.btn_router);
        else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.btn_qr);
        else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.btn_auto_start);
        else if (act_mask & ZVP_ACT_NAV_DOWN) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_wm);
        else if (act_mask & ZVP_ACT_NAV_ENTER) on_ftp_auto_clicked(NULL);
        return true;
    }
    if (cur == s_sh.btn_auto_start) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_sh.btn_channel);
        else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_auto);
        else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_dest);
        else if (act_mask & ZVP_ACT_NAV_DOWN) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_wm);
        else if (act_mask & ZVP_ACT_NAV_ENTER) on_auto_start_clicked(NULL);
        return true;
    }
    if (cur == s_sh.btn_ftp_dest) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_sh.btn_channel);
        else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.btn_auto_start);
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_live);
        else if (act_mask & ZVP_ACT_NAV_ENTER) on_ftp_dest_clicked(NULL);
        return true;
    }
    if (cur == s_sh.btn_ftp_wm) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_auto);
        else if (act_mask & ZVP_ACT_DIAL_PREV) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_dest);
        else if (act_mask & ZVP_ACT_DIAL_NEXT) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_live);
        else if (act_mask & ZVP_ACT_NAV_DOWN) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_push);
        else if (act_mask & ZVP_ACT_NAV_LEFT) step_ftp_wm(rt, -1);
        else if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) step_ftp_wm(rt, 1);
        return true;
    }
    if (cur == s_sh.btn_ftp_live) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_dest);
        else if (act_mask & ZVP_ACT_DIAL_PREV) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_wm);
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_push);
        else if (act_mask & ZVP_ACT_NAV_LEFT) step_ftp_live(rt, -1);
        else if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) step_ftp_live(rt, 1);
        return true;
    }
    if (cur == s_sh.btn_ftp_push) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_wm);
        else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.btn_pb_batch);
        else if (act_mask & ZVP_ACT_DIAL_PREV) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_live);
        else if (act_mask & ZVP_ACT_NAV_LEFT) { if (s_sh.on_back) s_sh.on_back(ui); }
        else if (act_mask & ZVP_ACT_NAV_ENTER) on_ftp_push_clicked(NULL);
        return true;
    }
    if (cur == s_sh.btn_pb_batch) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_wm);
        else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_push);
        else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_sh.btn_pb_send);
        else if (act_mask & ZVP_ACT_NAV_ENTER) on_pb_batch_clicked(NULL);
        return true;
    }
    if (cur == s_sh.btn_pb_send) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_sh.btn_ftp_live);
        else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_sh.btn_pb_batch);
        else if (act_mask & ZVP_ACT_DIAL_NEXT) zvp_ui_set_focus_obj(ui, s_sh.btn_back);
        else if (act_mask & ZVP_ACT_NAV_ENTER) on_pb_send_clicked(NULL);
        return true;
    }
    return false;
}

void zvp_ui_share_reset_state(void)
{
    share_close_pick_modal(NULL);
    share_close_ap_modal(NULL);
    share_close_qr_modal(NULL);
    s_sh.sub_open = false;
}

#endif /* ZVP_FEAT_FILE_SHARE */
