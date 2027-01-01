#include "zvp_ui_internal.h"
#if ZVP_FEAT_DOUBLE_EXP
#include <stdlib.h>

#define ZVP_DEXP_TILE_COUNT 4

typedef struct zvp_dexp_sub_ctx {
    lv_obj_t *root;
    lv_obj_t *btn_back;
    lv_obj_t *lbl_head_info;
    lv_obj_t *lbl_status;
    /* 2x2 磁贴：[0]=混合模式 [1]=输出画质 [2]=查看合成照片 [3]=重拍第1张 */
    lv_obj_t *tiles[ZVP_DEXP_TILE_COUNT];
    lv_obj_t *tile_titles[ZVP_DEXP_TILE_COUNT];
    lv_obj_t *tile_vals[ZVP_DEXP_TILE_COUNT];
    /* 全宽鬼影透明度滑动条卡片 */
    lv_obj_t *alpha_card;
    lv_obj_t *alpha_slider;
    lv_obj_t *lbl_alpha_val;
    void (*on_exit)(zvp_ui_t *ui);
} zvp_dexp_sub_ctx_t;

typedef struct zvp_dexp_hud_ctx {
    lv_obj_t *win;
    lv_obj_t *lbl_progress;
    lv_obj_t *btn_rewind;
    lv_obj_t *lbl_rewind;
    lv_obj_t *btn_exit;
    lv_obj_t *lbl_exit;
} zvp_dexp_hud_ctx_t;

typedef struct zvp_dexp_ghost_ctx {
    lv_obj_t *img;
    lv_image_dsc_t dsc;
    uint32_t shown_generation;
    uint8_t  shown_alpha;
    bool src_attached;
} zvp_dexp_ghost_ctx_t;

static zvp_dexp_sub_ctx_t s_dexp_sub;
static zvp_dexp_hud_ctx_t s_dexp_hud;
static zvp_dexp_ghost_ctx_t s_dexp_ghost;

/* ============================================================================
 * 全屏「双重曝光合成成片预览」模态页（640x480）
 *   - 仅浏览已合成输出到 ZVP/DOUBLE/ 的成品 JPG，按时间/文件名降序最新排第 1 张
 *   - 整屏 640x480 舞台尽可能放大展示（横幅 640x360 满宽，竖拍 270x480 满高）
 *   - 左上角半透明 [ 返回 ] 按钮，右上角半透明文件名徽章，拨轮/左右滑动切图
 * ========================================================================== */
typedef struct dexp_preview_ctx {
    lv_obj_t       *modal;
    lv_obj_t       *stage;
    lv_obj_t       *img;
    lv_obj_t       *lbl_badge;
    lv_obj_t       *lbl_status;
    lv_obj_t       *lbl_empty;
    lv_image_dsc_t  dsc;
    uint16_t       *disp_565;
    int             w;
    int             h;
    int32_t         press_x;
    bool            pressing;
    bool            open;
    int             idx;
    char            photo_list[ZVP_DEXP_MAX_LIST_JPGS][ZVP_DEXP_PATH_MAX];
    int             photo_cnt;
} dexp_preview_ctx_t;

static dexp_preview_ctx_t s_pv;

static const char *dexp_basename(const char *path)
{
    if (!path || !path[0]) return "-";
    const char *p = strrchr(path, '/');
    return p ? (p + 1) : path;
}

static void dexp_preview_free_bufs(void)
{
    if (s_pv.img) {
        lv_image_set_src(s_pv.img, NULL);
    }
    free(s_pv.disp_565);
    s_pv.disp_565 = NULL;
    s_pv.w = 0;
    s_pv.h = 0;
}

static void dexp_preview_sync_ui(void)
{
    if (!s_pv.open) return;
    if (s_pv.lbl_empty) zvp_ui_set_hidden_if_changed(s_pv.lbl_empty, s_pv.photo_cnt > 0);
    if (s_pv.lbl_badge) {
        char hb[160];
        if (s_pv.photo_cnt > 0 && s_pv.idx >= 0 && s_pv.idx < s_pv.photo_cnt) {
            snprintf(hb, sizeof(hb), "%s  (%d/%d)",
                     dexp_basename(s_pv.photo_list[s_pv.idx]),
                     s_pv.idx + 1, s_pv.photo_cnt);
        } else {
            snprintf(hb, sizeof(hb), "%s",
                     ZVP_TR("双重曝光成片预览", "DoubleExp Gallery", "Ảnh phơi kép", "多重露光プレビュー", "ดูภาพซ้อน", "Pratinjau Ganda", "雙重曝光成片預覽"));
        }
        zvp_ui_set_label_if_changed(s_pv.lbl_badge, hb);
    }
}

static void dexp_preview_load_idx(zvp_runtime_t *rt, int idx)
{
    if (!s_pv.open || !rt || s_pv.photo_cnt <= 0) {
        dexp_preview_sync_ui();
        return;
    }
    if (idx < 0) idx = s_pv.photo_cnt - 1;
    if (idx >= s_pv.photo_cnt) idx = 0;
    s_pv.idx = idx;
    if (s_pv.lbl_status) {
        zvp_ui_set_label_if_changed(s_pv.lbl_status, "加载中...");
        lv_obj_set_style_text_color(s_pv.lbl_status, ZVP_COLOR_TEXT_SUB, 0);
    }
    dexp_preview_free_bufs();

    uint8_t *rgb = NULL;
    int w = 0, h = 0;
    uint8_t orient = 1u;
    int rc = zvp_dexp_preview_load(&rt->dexp, s_pv.photo_list[idx], 640, 480, &rgb, &w, &h, &orient);
    if (rc == 0 && rgb && w > 0 && h > 0) {
        size_t px = (size_t)w * (size_t)h;
        s_pv.disp_565 = (uint16_t *)malloc(px * 2u);
        if (s_pv.disp_565) {
            /* 复用带 4x4 Bayer 有序抖动的 RGB565 转换，消除 RGBA4444 色带 */
            zvp_dexp_preview_render_rgb565(rgb, w, h, NULL, 0, 0,
                                           ZVP_DEXP_BLEND_SCREEN, 1, s_pv.disp_565);
            s_pv.w = w;
            s_pv.h = h;
            memset(&s_pv.dsc, 0, sizeof(s_pv.dsc));
            s_pv.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
            s_pv.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
            s_pv.dsc.header.w = (uint32_t)w;
            s_pv.dsc.header.h = (uint32_t)h;
            s_pv.dsc.header.stride = (uint32_t)w * 2u;
            s_pv.dsc.data_size = (uint32_t)(px * 2u);
            s_pv.dsc.data = (const uint8_t *)s_pv.disp_565;
            lv_image_set_src(s_pv.img, &s_pv.dsc);
            lv_obj_set_pos(s_pv.img, (640 - w) / 2, (480 - h) / 2);
            lv_obj_set_size(s_pv.img, w, h);
            lv_obj_invalidate(s_pv.img);
            if (s_pv.lbl_status) zvp_ui_set_label_if_changed(s_pv.lbl_status, "");
        } else if (s_pv.lbl_status) {
            zvp_ui_set_label_if_changed(s_pv.lbl_status, "内存不足");
            lv_obj_set_style_text_color(s_pv.lbl_status, ZVP_COLOR_FOCUS_AMBER, 0);
        }
    } else if (s_pv.lbl_status) {
        zvp_ui_set_label_if_changed(s_pv.lbl_status, "加载失败");
        lv_obj_set_style_text_color(s_pv.lbl_status, ZVP_COLOR_FOCUS_AMBER, 0);
    }
    free(rgb);
    dexp_preview_sync_ui();
}

static void dexp_preview_switch_photo(zvp_runtime_t *rt, int delta)
{
    if (!s_pv.open || !rt || s_pv.photo_cnt <= 1) return;
    int next = (s_pv.idx + delta) % s_pv.photo_cnt;
    if (next < 0) next += s_pv.photo_cnt;
    dexp_preview_load_idx(rt, next);
}

static void dexp_preview_close(void)
{
    if (!s_pv.open) return;
    dexp_preview_free_bufs();
    if (s_pv.modal) {
        lv_obj_delete(s_pv.modal);
    }
    memset(&s_pv, 0, sizeof(s_pv));
}

static void on_pv_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    dexp_preview_close();
    if (rt) zvp_ui_refresh(&rt->ui);
}

static void on_pv_stage_touch(lv_event_t *e)
{
    if (!s_pv.open || s_pv.photo_cnt <= 1) return;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        s_pv.press_x = pt.x;
        s_pv.pressing = true;
    } else if (code == LV_EVENT_RELEASED && s_pv.pressing) {
        s_pv.pressing = false;
        int32_t dx = pt.x - s_pv.press_x;
        if (dx <= -40) {
            dexp_preview_switch_photo(zvp_runtime_get(), 1);  /* 左滑 -> 下一张 */
        } else if (dx >= 40) {
            dexp_preview_switch_photo(zvp_runtime_get(), -1); /* 右滑 -> 上一张 */
        }
    }
}

static void dexp_preview_open(zvp_runtime_t *rt)
{
    if (!rt) return;
    if (s_pv.open) dexp_preview_close();
    memset(&s_pv, 0, sizeof(s_pv));
    s_pv.open = true;
    s_pv.idx = 0;

    s_pv.modal = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(s_pv.modal, 0, 0);
    lv_obj_set_size(s_pv.modal, 640, 480);
    lv_obj_set_style_bg_color(s_pv.modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_pv.modal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_pv.modal, 0, 0);
    lv_obj_set_style_radius(s_pv.modal, 0, 0);
    lv_obj_set_style_pad_all(s_pv.modal, 0, 0);
    lv_obj_clear_flag(s_pv.modal, LV_OBJ_FLAG_SCROLLABLE);

    /* 全屏 640x480 纯净看图舞台，支持左右滑动切换 */
    lv_obj_t *stage = lv_obj_create(s_pv.modal);
    lv_obj_set_pos(stage, 0, 0);
    lv_obj_set_size(stage, 640, 480);
    lv_obj_set_style_bg_color(stage, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(stage, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(stage, 0, 0);
    lv_obj_set_style_pad_all(stage, 0, 0);
    lv_obj_clear_flag(stage, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(stage, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(stage, on_pv_stage_touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(stage, on_pv_stage_touch, LV_EVENT_RELEASED, NULL);
    s_pv.stage = stage;

    s_pv.img = lv_image_create(stage);
    lv_obj_clear_flag(s_pv.img, LV_OBJ_FLAG_CLICKABLE);

    s_pv.lbl_empty = zvp_ui_make_label(stage,
                                       "暂无双重曝光合成照片，请先拍摄",
                                       &zvp_font_zh20, ZVP_COLOR_TEXT_SUB);
    lv_obj_center(s_pv.lbl_empty);

    /* 左上角浮层 [ 返回 ] 按钮 */
    lv_obj_t *b_back = lv_button_create(stage);
    lv_obj_set_pos(b_back, 10, 8);
    lv_obj_set_size(b_back, 88, 36);
    lv_obj_set_style_bg_color(b_back, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(b_back, LV_OPA_60, 0);
    lv_obj_set_style_bg_color(b_back, lv_color_hex(0x3A4354), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(b_back, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_opa(b_back, LV_OPA_30, 0);
    lv_obj_set_style_border_width(b_back, 1, 0);
    lv_obj_set_style_radius(b_back, 8, 0);
    lv_obj_set_style_pad_all(b_back, 0, 0);
    lv_obj_add_event_cb(b_back, on_pv_back_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lb = zvp_ui_make_label(b_back, "返回", &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lb);

    /* 右上角浮层文件名与序号徽章 */
    lv_obj_t *badge_bg = lv_obj_create(stage);
    lv_obj_set_pos(badge_bg, 250, 8);
    lv_obj_set_size(badge_bg, 380, 36);
    lv_obj_set_style_bg_color(badge_bg, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(badge_bg, LV_OPA_60, 0);
    lv_obj_set_style_border_width(badge_bg, 0, 0);
    lv_obj_set_style_radius(badge_bg, 8, 0);
    lv_obj_set_style_pad_all(badge_bg, 0, 0);
    lv_obj_clear_flag(badge_bg, LV_OBJ_FLAG_CLICKABLE);
    s_pv.lbl_badge = zvp_ui_make_label(badge_bg, "扫描合成照片中...", &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_set_pos(s_pv.lbl_badge, 12, 8);
    lv_obj_set_width(s_pv.lbl_badge, 356);
    lv_obj_set_style_text_align(s_pv.lbl_badge, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(s_pv.lbl_badge, LV_LABEL_LONG_CLIP);

    s_pv.lbl_status = zvp_ui_make_label(stage, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_pv.lbl_status, 220, 444);
    lv_obj_set_width(s_pv.lbl_status, 200);
    lv_obj_set_style_text_align(s_pv.lbl_status, LV_TEXT_ALIGN_CENTER, 0);

    /* 扫描 ZVP/DOUBLE/ 下的合成成片（最新排第 1 张） */
    s_pv.photo_cnt = zvp_dexp_list_jpgs(&rt->dexp, s_pv.photo_list, (int)ZVP_DEXP_MAX_LIST_JPGS);
    if (s_pv.photo_cnt > 0) {
        dexp_preview_load_idx(rt, 0);
    } else {
        dexp_preview_sync_ui();
    }
}

static const char *dexp_blend_ui_name(uint8_t mode)
{
    switch ((zvp_dexp_blend_t)mode) {
    case ZVP_DEXP_BLEND_LIGHTEN:
        return ZVP_TR("变亮", "Lighten", "Sáng hơn", "比較(明)", "สว่างกว่า", "Terang", "變亮");
    case ZVP_DEXP_BLEND_AVERAGE:
        return ZVP_TR("平均", "Average", "Trung bình", "平均", "เฉลี่ย", "Rata-rata", "平均");
    case ZVP_DEXP_BLEND_WEIGHTED:
        return ZVP_TR("加权", "Weighted", "Gia trọng", "加重平均", "ถ่วงน้ำหนัก", "Berbobot", "加權");
    case ZVP_DEXP_BLEND_MULTIPLY:
        return ZVP_TR("正片叠底", "Multiply", "Nhân", "乗算", "คูณ", "Kali", "正片疊底");
    case ZVP_DEXP_BLEND_SCREEN:
    default:
        return ZVP_TR("滤色", "Screen", "Màn hình", "スクリーン", "สกรีน", "Layar", "濾色");
    }
}

static const char *dexp_quality_ui_name(uint8_t q)
{
    if ((zvp_dexp_quality_t)q == ZVP_DEXP_QUALITY_HD) {
        return ZVP_TR("高清 (半幅)", "HD (Half-Res)", "Nét (1/2)", "高画質 (1/2)", "HD (ครึ่งขนาด)", "HD (Setengah)", "高畫質 (半幅)");
    }
    return ZVP_TR("标准 (预览图)", "Std (Preview)", "Chuẩn (Xem)", "標準 (プレビュー)", "มาตรฐาน (พรีวิว)", "Std (Pratinjau)", "標準 (預覽圖)");
}

static void dexp_alpha_format_pct(uint8_t pct, char *buf, size_t cap)
{
    if (!buf || cap == 0u) return;
    if (pct == 0u) {
        snprintf(buf, cap, "%s", ZVP_TR("关闭 (0%)", "Off (0%)", "Tắt (0%)", "切 (0%)", "ปิด (0%)", "Mati (0%)", "關閉 (0%)"));
    } else {
        snprintf(buf, cap, "%u%%", (unsigned)pct);
    }
}

static lv_opa_t dexp_alpha_pct_to_lv_opa(uint8_t pct)
{
    if (pct == 0u) return LV_OPA_TRANSP;
    if (pct >= 100u) return LV_OPA_COVER;
    return (lv_opa_t)(((uint32_t)pct * 255u + 50u) / 100u);
}

static void dexp_cycle_config(zvp_runtime_t *rt, uint32_t which, int delta, const char *src)
{
    if (!rt) return;
    if (zvp_dexp_is_active(&rt->dexp)) return;
    zvp_dexp_config_t cfg = rt->dexp.cfg;
    if (which == 0u) {
        int n = (int)ZVP_DEXP_BLEND_COUNT;
        int v = ((int)cfg.blend_mode + delta) % n;
        if (v < 0) v += n;
        cfg.blend_mode = (uint8_t)v;
    } else if (which == 1u) {
        int n = (int)ZVP_DEXP_QUALITY_COUNT;
        int v = ((int)cfg.quality + delta) % n;
        if (v < 0) v += n;
        cfg.quality = (uint8_t)v;
    } else {
        return;
    }
    zvp_dexp_set_config(&rt->dexp, &cfg);
    zvp_runtime_save_prefs();
    zvp_logf("[dexp] %s tile=%u -> blend=%u alpha_pct=%u q=%u",
             src ? src : "?", (unsigned)which,
             (unsigned)cfg.blend_mode, (unsigned)cfg.ghost_alpha_pct, (unsigned)cfg.quality);
    zvp_ui_refresh(&rt->ui);
}

static void dexp_set_alpha_pct(zvp_runtime_t *rt, int pct, bool save_now)
{
    if (!rt) return;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    zvp_dexp_config_t cfg = rt->dexp.cfg;
    cfg.ghost_alpha_pct = (uint8_t)pct;
    zvp_dexp_set_config(&rt->dexp, &cfg);
    if (s_dexp_sub.lbl_alpha_val) {
        char ab[32];
        dexp_alpha_format_pct((uint8_t)pct, ab, sizeof(ab));
        zvp_ui_set_label_if_changed(s_dexp_sub.lbl_alpha_val, ab);
    }
    if (s_dexp_sub.lbl_head_info && !zvp_dexp_is_active(&rt->dexp)) {
        char hb[64];
        snprintf(hb, sizeof(hb), "%s · %d%%", dexp_blend_ui_name(cfg.blend_mode), pct);
        zvp_ui_set_label_if_changed(s_dexp_sub.lbl_head_info, hb);
    }
    if (save_now) {
        zvp_runtime_save_prefs();
        zvp_logf("[dexp] alpha_pct -> %d%%", pct);
    }
    /* 若正处于 ARMED_2，实时刷新取景鬼影透明度 */
    if (rt->dexp.state == ZVP_DEXP_ARMED_2) {
        zvp_ui_sync_overlay(&rt->ui);
    }
}

void zvp_ui_dexp_toggle_arm(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    if (zvp_dexp_is_active(&rt->dexp)) {
        (void)zvp_dexp_cancel(&rt->dexp, ZVP_DEXP_ERR_CANCELED);
        zvp_logf("[dexp] disarmed by %s", src ? src : "?");
        zvp_ui_refresh(&rt->ui);
        zvp_ui_sync_overlay(&rt->ui);
        return;
    }
    int rc = zvp_dexp_arm(&rt->dexp, zvp_monotonic_ms());
    if (rc == 0) {
        zvp_logf("[dexp] armed by %s", src ? src : "?");
        rt->input.menu_visible = false;
        zvp_ui_set_visible(&rt->ui, false);
    } else {
        zvp_logf("[dexp] arm refused by %s rc=%d err=%s(%d)",
                 src ? src : "?", rc,
                 zvp_dexp_err_name(rt->dexp.last_err), (int)rt->dexp.last_err);
        zvp_ui_refresh(&rt->ui);
    }
}

static void dexp_rewind_action(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    if (rt->dexp.state != ZVP_DEXP_ARMED_2 && rt->dexp.state != ZVP_DEXP_DECODE_GHOST) {
        return;
    }
    int rc = zvp_dexp_rewind_first(&rt->dexp, zvp_monotonic_ms());
    zvp_logf("[dexp] rewind1 by %s rc=%d", src ? src : "?", rc);
    zvp_ui_refresh(&rt->ui);
    zvp_ui_sync_overlay(&rt->ui);
}

static void on_dexp_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt && s_dexp_sub.on_exit) {
        s_dexp_sub.on_exit(&rt->ui);
    }
}

static void dexp_tile_action(zvp_runtime_t *rt, uint32_t idx, const char *src)
{
    if (!rt || idx >= ZVP_DEXP_TILE_COUNT) return;
    if (idx == 0u || idx == 1u) {
        dexp_cycle_config(rt, idx, 1, src);
    } else if (idx == 2u) {
        dexp_preview_open(rt);
    } else {
        dexp_rewind_action(rt, src);
    }
}

static void on_dexp_tile_clicked(lv_event_t *e)
{
    uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx >= ZVP_DEXP_TILE_COUNT) return;
    zvp_ui_set_focus_obj(&rt->ui, s_dexp_sub.tiles[idx]);
    dexp_tile_action(rt, idx, "touch_tile");
}

static void on_dexp_alpha_slider(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || !s_dexp_sub.alpha_slider) return;
    int v = (int)lv_slider_get_value(s_dexp_sub.alpha_slider);
    bool save = (lv_event_get_code(e) == LV_EVENT_RELEASED);
    dexp_set_alpha_pct(rt, v, save);
}

void zvp_ui_dexp_subpage_build(zvp_ui_t *ui, lv_obj_t *parent,
                               void (*on_exit)(zvp_ui_t *ui))
{
    (void)ui;
    memset(&s_dexp_sub, 0, sizeof(s_dexp_sub));
    s_dexp_sub.root = parent;
    s_dexp_sub.on_exit = on_exit;

    (void)zvp_ui_make_m1_subhead(parent,
                                 ZVP_TR("双重曝光配置", "Double Exposure", "Cấu hình phơi kép", "多重露光設定", "ตั้งค่าภาพซ้อน", "Eksposur Ganda", "雙重曝光配置"),
                                 on_dexp_back_clicked, NULL,
                                 &s_dexp_sub.btn_back, &s_dexp_sub.lbl_head_info);

    lv_obj_t *st_bar = lv_obj_create(parent);
    lv_obj_set_pos(st_bar, 16, 66);
    lv_obj_set_size(st_bar, 608, 34);
    lv_obj_set_style_bg_color(st_bar, ZVP_COLOR_M1_CARD, 0);
    lv_obj_set_style_bg_opa(st_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(st_bar, 1, 0);
    lv_obj_set_style_border_color(st_bar, ZVP_COLOR_M1_BORDER, 0);
    lv_obj_set_style_radius(st_bar, 4, 0);
    lv_obj_set_style_pad_all(st_bar, 0, 0);
    lv_obj_clear_flag(st_bar, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    s_dexp_sub.lbl_status = zvp_ui_make_label(st_bar, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_dexp_sub.lbl_status, 12, 7);
    lv_obj_set_width(s_dexp_sub.lbl_status, 584);
    lv_label_set_long_mode(s_dexp_sub.lbl_status, LV_LABEL_LONG_CLIP);

    /* 2x2 大磁贴网格：按一下直接切换 / 进入 */
    static const char *const k_titles[ZVP_DEXP_TILE_COUNT] = {
        ZVP_TR("混合模式", "Blend Mode", "Chế độ trộn", "合成モード", "โหมดผสาน", "Mode Campur", "混合模式"),
        ZVP_TR("输出画质", "Output Quality", "Chất lượng xuất", "出力画質", "คุณภาพไฟล์", "Kualitas Output", "輸出畫質"),
        ZVP_TR("查看合成照片", "View Blended", "Xem ảnh ghép", "合成写真を見る", "ดูภาพซ้อน", "Lihat Gabungan", "檢視合成照片"),
        ZVP_TR("重拍第 1 张", "Retake Shot 1", "Chụp lại ảnh 1", "1枚目を撮り直す", "ถ่ายภาพ 1 ใหม่", "Ulang Foto 1", "重拍第 1 張"),
    };

    for (uint32_t i = 0u; i < ZVP_DEXP_TILE_COUNT; ++i) {
        int col = (int)(i & 1u);
        int row = (int)(i >> 1u);
        int tx = (col == 0) ? 16 : 326;
        int ty = 110 + row * 94;

        lv_obj_t *tile = lv_button_create(parent);
        lv_obj_set_pos(tile, tx, ty);
        lv_obj_set_size(tile, 298, 82);
        lv_obj_set_style_bg_color(tile, ZVP_COLOR_M1_CARD, 0);
        lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(tile, lv_color_hex(0x2A303D), LV_STATE_PRESSED);
        lv_obj_set_style_border_width(tile, 1, 0);
        lv_obj_set_style_border_color(tile, ZVP_COLOR_M1_BORDER, 0);
        lv_obj_set_style_border_width(tile, 2, LV_STATE_FOCUSED);
        lv_obj_set_style_border_color(tile, ZVP_COLOR_FOCUS_AMBER, LV_STATE_FOCUSED);
        lv_obj_set_style_radius(tile, 8, 0);
        lv_obj_set_style_pad_all(tile, 0, 0);
        lv_obj_clear_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(tile, on_dexp_tile_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *lt = zvp_ui_make_label(tile, k_titles[i], &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(lt, 16, 12);
        lv_obj_set_width(lt, 266);
        lv_label_set_long_mode(lt, LV_LABEL_LONG_CLIP);

        lv_obj_t *lv = zvp_ui_make_label(tile, "", &zvp_font_zh24, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lv, 16, 42);
        lv_obj_set_width(lv, 266);
        lv_label_set_long_mode(lv, LV_LABEL_LONG_CLIP);

        s_dexp_sub.tiles[i] = tile;
        s_dexp_sub.tile_titles[i] = lt;
        s_dexp_sub.tile_vals[i] = lv;
    }

    /* 全宽「鬼影透明度」自定义滑动条卡片（0..100%，0% 关闭） */
    lv_obj_t *acard = lv_obj_create(parent);
    lv_obj_set_pos(acard, 16, 300);
    lv_obj_set_size(acard, 608, 92);
    lv_obj_set_style_bg_color(acard, ZVP_COLOR_M1_CARD, 0);
    lv_obj_set_style_bg_opa(acard, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(acard, 1, 0);
    lv_obj_set_style_border_color(acard, ZVP_COLOR_M1_BORDER, 0);
    lv_obj_set_style_border_width(acard, 2, LV_STATE_FOCUSED);
    lv_obj_set_style_border_color(acard, ZVP_COLOR_FOCUS_AMBER, LV_STATE_FOCUSED);
    lv_obj_set_style_radius(acard, 8, 0);
    lv_obj_set_style_pad_all(acard, 0, 0);
    lv_obj_clear_flag(acard, LV_OBJ_FLAG_SCROLLABLE);
    s_dexp_sub.alpha_card = acard;

    lv_obj_t *atitle = zvp_ui_make_label(acard,
                                         ZVP_TR("鬼影透明度", "Ghost Opacity", "Độ mờ bóng ma", "ガイド透過度", "ความทึบภาพเงา", "Opasitas Bayangan", "鬼影透明度"),
                                         &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(atitle, 16, 12);

    s_dexp_sub.lbl_alpha_val = zvp_ui_make_label(acard, "40%", &zvp_font_zh20, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(s_dexp_sub.lbl_alpha_val, 440, 12);
    lv_obj_set_width(s_dexp_sub.lbl_alpha_val, 152);
    lv_obj_set_style_text_align(s_dexp_sub.lbl_alpha_val, LV_TEXT_ALIGN_RIGHT, 0);

    lv_obj_t *sl = lv_slider_create(acard);
    lv_obj_set_pos(sl, 24, 52);
    lv_obj_set_size(sl, 560, 16);
    lv_slider_set_range(sl, 0, 100);
    lv_obj_set_style_bg_color(sl, lv_color_hex(0x363E4D), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, ZVP_COLOR_FOCUS_AMBER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, ZVP_COLOR_WHITE, LV_PART_KNOB);
    lv_obj_set_style_pad_all(sl, 8, LV_PART_KNOB);
    lv_obj_add_event_cb(sl, on_dexp_alpha_slider, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(sl, on_dexp_alpha_slider, LV_EVENT_RELEASED, NULL);
    s_dexp_sub.alpha_slider = sl;

    lv_obj_t *tip = zvp_ui_make_label(parent,
                                      "点击磁贴直接切换 · 拖动滑条调节鬼影透明度 (0% 关闭) · 武装请在工具首页开启",
                                      &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(tip, 16, 404);
    lv_obj_set_width(tip, 608);
    lv_obj_set_style_text_align(tip, LV_TEXT_ALIGN_CENTER, 0);
}

void zvp_ui_dexp_subpage_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!rt || !s_dexp_sub.tiles[0]) return;
    const zvp_dexp_ctx_t *dx = &rt->dexp;
    bool active = zvp_dexp_is_active(dx);
    bool fb_running = false;
    bool fbrk_active = false;
    bool pose_active = false;
#if ZVP_FEAT_FOCUS_BRACKET
    fb_running = zvp_fb_is_running(&rt->fb);
#endif
#if ZVP_FEAT_FILM_BRACKET
    fbrk_active = zvp_fbrk_is_active(&rt->fbrk);
#endif
#if ZVP_FEAT_POSE_GUIDE
    pose_active = zvp_pose_is_active(&rt->pose);
#endif

    if (s_dexp_sub.lbl_head_info) {
        char hb[64];
        if (active) {
            snprintf(hb, sizeof(hb), "%s", zvp_dexp_state_name(dx->state));
        } else {
            snprintf(hb, sizeof(hb), "%s · %u%%",
                     dexp_blend_ui_name(dx->cfg.blend_mode),
                     (unsigned)dx->cfg.ghost_alpha_pct);
        }
        zvp_ui_set_label_if_changed(s_dexp_sub.lbl_head_info, hb);
    }

    if (s_dexp_sub.lbl_status) {
        char sb[160];
        lv_color_t col = ZVP_COLOR_TEXT_SUB;
        if (active) {
            snprintf(sb, sizeof(sb), "%s",
                     ZVP_TR("已武装：拍第 1 张后可切滤镜再拍第 2 张",
                            "Armed: shoot 1st, switch filter, shoot 2nd",
                            "Đã bật: chụp ảnh 1, đổi lọc, chụp ảnh 2",
                            "待機中: 1枚目撮影後にフィルタ切替可",
                            "พร้อม: ถ่ายใบ 1 เปลี่ยนฟิลเตอร์ แล้วถ่ายใบ 2", "Siaga: foto 1, ganti filter, foto 2", "已武裝：拍第 1 張後可切濾鏡再拍第 2 張"));
            col = ZVP_COLOR_EDIT_GREEN;
        } else if (dx->toast_msg[0] && dx->toast_until_ms != 0u) {
            snprintf(sb, sizeof(sb), "%s", dx->toast_msg);
            col = (dx->last_err == ZVP_DEXP_ERR_NONE) ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_FOCUS_AMBER;
        } else if (fb_running || fbrk_active) {
            snprintf(sb, sizeof(sb), "%s",
                     ZVP_TR("对焦/胶片包围运行中，双重曝光已锁定（互斥）",
                            "Focus/Film bracket active; Double Exposure locked",
                            "Focus/Bao phim đang chạy, phơi kép bị khóa",
                            "ブラケット動作中のため多重露光はロック",
                            "ล็อกภาพซ้อนระหว่างถ่ายคร่อม", "Bracket fokus/film aktif; Eksposur Ganda terkunci", "對焦/膠片包圍執行中，雙重曝光已鎖定（互斥）"));
            col = ZVP_COLOR_FOCUS_AMBER;
        } else if (pose_active) {
            snprintf(sb, sizeof(sb), "%s",
                     ZVP_TR("姿势引导开启中，双重曝光已锁定（互斥）",
                            "Pose Guide active; Double Exposure locked",
                            "Dáng mẫu đang bật, phơi kép bị khóa",
                            "ポーズガイド有効中は多重露光ロック",
                            "ล็อกภาพซ้อนเมื่อเปิดไกด์ท่าโพส", "Panduan Pose aktif; Eksposur Ganda terkunci", "姿勢引導開啟中，雙重曝光已鎖定（互斥）"));
            col = ZVP_COLOR_FOCUS_AMBER;
        } else if (dx->last_err == ZVP_DEXP_ERR_IN_PLAYBACK ||
                   dx->last_err == ZVP_DEXP_ERR_RECORDING) {
            snprintf(sb, sizeof(sb), "%s",
                     ZVP_TR("当前处于回放/录像状态，无法开启",
                            "Playback/recording active, cannot arm",
                            "Đang phát lại/quay, không thể bật",
                            "再生/録画中は開始できません",
                            "ไม่สามารถเปิดขณะดูภาพหรืออัดวิดีโอ", "Mode putar/rekam aktif, tidak bisa siaga", "當前處於重播/錄影狀態，無法開啟"));
            col = ZVP_COLOR_FOCUS_AMBER;
        } else {
            snprintf(sb, sizeof(sb), "%s",
                     ZVP_TR("第 1 张经硬件滤镜直出，第 2 张可现场切换滤镜后叠加",
                            "Shot 1 uses hardware filter; switch filter before shot 2",
                            "Ảnh 1 qua lọc phần cứng; đổi lọc trước ảnh 2",
                            "1枚目はHWフィルタ直出し、2枚目で切替合成",
                            "ใบ 1 ใช้ฟิลเตอร์จริง ใบ 2 สลับฟิลเตอร์ซ้อนได้", "Foto 1 pakai filter; ganti filter sebelum foto 2", "第 1 張經硬體濾鏡直出，第 2 張可現場切換濾鏡後疊加"));
        }
        zvp_ui_set_label_if_changed(s_dexp_sub.lbl_status, sb);
        lv_obj_set_style_text_color(s_dexp_sub.lbl_status, col, 0);
    }

    zvp_ui_set_label_if_changed(s_dexp_sub.tile_vals[0], dexp_blend_ui_name(dx->cfg.blend_mode));
    lv_obj_set_style_text_color(s_dexp_sub.tile_vals[0], ZVP_COLOR_FOCUS_AMBER, 0);

    zvp_ui_set_label_if_changed(s_dexp_sub.tile_vals[1], dexp_quality_ui_name(dx->cfg.quality));
    lv_obj_set_style_text_color(s_dexp_sub.tile_vals[1], ZVP_COLOR_WHITE, 0);

    zvp_ui_set_label_if_changed(s_dexp_sub.tile_vals[2],
                                ZVP_TR("打开预览 >", "Open Preview >", "Mở xem >", "プレビュー >", "เปิดพรีวิว >", "Buka >", "打開預覽 >"));
    lv_obj_set_style_text_color(s_dexp_sub.tile_vals[2], ZVP_COLOR_EDIT_GREEN, 0);

    if (dx->state == ZVP_DEXP_ARMED_2 || dx->state == ZVP_DEXP_DECODE_GHOST) {
        zvp_ui_set_label_if_changed(s_dexp_sub.tile_vals[3],
                                    ZVP_TR("重拍第 1 张 >", "Retake 1 >", "Chụp lại 1 >", "1枚目再撮 >", "ถ่ายใบ 1 ใหม่ >", "Ulang 1 >", "重拍第 1 張 >"));
        lv_obj_set_style_text_color(s_dexp_sub.tile_vals[3], ZVP_COLOR_FOCUS_AMBER, 0);
    } else {
        zvp_ui_set_label_if_changed(s_dexp_sub.tile_vals[3],
                                    ZVP_TR("无第 1 张", "No Shot 1", "Chưa có ảnh 1", "1枚目なし", "ยังไม่มีใบ 1", "Belum ada 1", "無第 1 張"));
        lv_obj_set_style_text_color(s_dexp_sub.tile_vals[3], ZVP_COLOR_TEXT_DIS, 0);
    }

    if (s_dexp_sub.alpha_slider) {
        lv_slider_set_value(s_dexp_sub.alpha_slider, (int)dx->cfg.ghost_alpha_pct, LV_ANIM_OFF);
    }
    if (s_dexp_sub.lbl_alpha_val) {
        char ab[32];
        dexp_alpha_format_pct(dx->cfg.ghost_alpha_pct, ab, sizeof(ab));
        zvp_ui_set_label_if_changed(s_dexp_sub.lbl_alpha_val, ab);
    }

    if (s_pv.open) {
        dexp_preview_sync_ui();
    }
}

lv_obj_t *zvp_ui_dexp_subpage_initial_focus(void)
{
    return s_dexp_sub.tiles[0] ? s_dexp_sub.tiles[0] : s_dexp_sub.btn_back;
}

bool zvp_ui_dexp_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    if (!ui || !rt || !s_dexp_sub.tiles[0]) return false;

    if (s_pv.open) {
        if (act_mask & (ZVP_ACT_CLOSE_MENU | ZVP_ACT_NAV_ENTER)) {
            dexp_preview_close();
            zvp_ui_refresh(ui);
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV | ZVP_ACT_NAV_UP)) {
            if (s_pv.photo_cnt > 1) dexp_preview_switch_photo(rt, -1);
            else { dexp_preview_close(); zvp_ui_refresh(ui); }
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_DOWN)) {
            if (s_pv.photo_cnt > 1) dexp_preview_switch_photo(rt, 1);
            return true;
        }
        return true;
    }

    lv_obj_t *cur = ui->focused_obj;
    if (cur == s_dexp_sub.btn_back) {
        if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
            if (s_dexp_sub.on_exit) s_dexp_sub.on_exit(ui);
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_RIGHT)) {
            zvp_ui_set_focus_obj(ui, s_dexp_sub.tiles[0]);
            return true;
        }
        return true;
    }

    if (cur == s_dexp_sub.alpha_card) {
        if (act_mask & ZVP_ACT_NAV_UP) {
            zvp_ui_set_focus_obj(ui, s_dexp_sub.tiles[2]);
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
            int np = (int)rt->dexp.cfg.ghost_alpha_pct - 5;
            dexp_set_alpha_pct(rt, np, true);
            if (s_dexp_sub.alpha_slider) lv_slider_set_value(s_dexp_sub.alpha_slider, (int)rt->dexp.cfg.ghost_alpha_pct, LV_ANIM_OFF);
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
            int np = (int)rt->dexp.cfg.ghost_alpha_pct + 5;
            dexp_set_alpha_pct(rt, np, true);
            if (s_dexp_sub.alpha_slider) lv_slider_set_value(s_dexp_sub.alpha_slider, (int)rt->dexp.cfg.ghost_alpha_pct, LV_ANIM_OFF);
            return true;
        }
        return true;
    }

    int idx = 0;
    for (int i = 0; i < ZVP_DEXP_TILE_COUNT; ++i) {
        if (cur == s_dexp_sub.tiles[i]) { idx = i; break; }
    }
    int col = idx & 1;
    int row = idx >> 1;

    if (act_mask & ZVP_ACT_NAV_UP) {
        if (row == 0) zvp_ui_set_focus_obj(ui, s_dexp_sub.btn_back);
        else zvp_ui_set_focus_obj(ui, s_dexp_sub.tiles[idx - 2]);
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_DOWN) {
        if (row == 0) zvp_ui_set_focus_obj(ui, s_dexp_sub.tiles[idx + 2]);
        else zvp_ui_set_focus_obj(ui, s_dexp_sub.alpha_card);
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_LEFT) {
        if (col == 1) zvp_ui_set_focus_obj(ui, s_dexp_sub.tiles[idx - 1]);
        else if (s_dexp_sub.on_exit) s_dexp_sub.on_exit(ui);
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_RIGHT) {
        if (col == 0) zvp_ui_set_focus_obj(ui, s_dexp_sub.tiles[idx + 1]);
        return true;
    }
    if (act_mask & ZVP_ACT_DIAL_PREV) {
        if (idx > 0) zvp_ui_set_focus_obj(ui, s_dexp_sub.tiles[idx - 1]);
        else zvp_ui_set_focus_obj(ui, s_dexp_sub.btn_back);
        return true;
    }
    if (act_mask & ZVP_ACT_DIAL_NEXT) {
        if (idx + 1 < ZVP_DEXP_TILE_COUNT) zvp_ui_set_focus_obj(ui, s_dexp_sub.tiles[idx + 1]);
        else zvp_ui_set_focus_obj(ui, s_dexp_sub.alpha_card);
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_ENTER) {
        dexp_tile_action(rt, (uint32_t)idx, "key_enter");
        return true;
    }
    return false;
}

/* ============================================================================
 * 取景态半透明鬼影图层（LVGL ARGB8888 图像，随统一 rot180 blit 自动镜像）
 * ========================================================================== */

void zvp_ui_dexp_ghost_build(zvp_ui_t *ui, lv_obj_t *scr)
{
    (void)ui;
    memset(&s_dexp_ghost, 0, sizeof(s_dexp_ghost));
    if (!scr) return;
    s_dexp_ghost.img = lv_image_create(scr);
    lv_obj_set_pos(s_dexp_ghost.img, 0, 0);
    lv_obj_set_size(s_dexp_ghost.img, ZVP_SCREEN_WIDTH, ZVP_SCREEN_HEIGHT);
    lv_obj_set_style_bg_opa(s_dexp_ghost.img, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_dexp_ghost.img, 0, 0);
    lv_obj_set_style_pad_all(s_dexp_ghost.img, 0, 0);
    lv_obj_clear_flag(s_dexp_ghost.img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_image_set_inner_align(s_dexp_ghost.img, LV_IMAGE_ALIGN_TOP_LEFT);
    /* 鬼影必须位于构图遮罩/HUD/调色盘/抽屉/菜单之下 */
    lv_obj_move_background(s_dexp_ghost.img);
    lv_obj_add_flag(s_dexp_ghost.img, LV_OBJ_FLAG_HIDDEN);
}

void zvp_ui_dexp_ghost_detach(void)
{
    if (!s_dexp_ghost.img) return;
    if (s_dexp_ghost.src_attached) {
        lv_image_set_src(s_dexp_ghost.img, NULL);
        s_dexp_ghost.src_attached = false;
        s_dexp_ghost.shown_generation = 0u;
        s_dexp_ghost.shown_alpha = 0xFFu;
    }
    memset(&s_dexp_ghost.dsc, 0, sizeof(s_dexp_ghost.dsc));
    lv_obj_add_flag(s_dexp_ghost.img, LV_OBJ_FLAG_HIDDEN);
}

void zvp_ui_dexp_ghost_sync(zvp_ui_t *ui, bool show_ghost)
{
    (void)ui;
    if (!s_dexp_ghost.img) return;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_dexp_ctx_t *dx = &rt->dexp;
    bool can_show = show_ghost && zvp_dexp_ghost_visible(dx) &&
                    dx->ghost_buf != NULL && dx->ghost_w > 0u && dx->ghost_h > 0u;
    if (!can_show) {
        zvp_ui_dexp_ghost_detach();
        return;
    }
    if (!s_dexp_ghost.src_attached || s_dexp_ghost.shown_generation != dx->ghost_generation) {
        memset(&s_dexp_ghost.dsc, 0, sizeof(s_dexp_ghost.dsc));
        s_dexp_ghost.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_dexp_ghost.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_dexp_ghost.dsc.header.w = dx->ghost_w;
        s_dexp_ghost.dsc.header.h = dx->ghost_h;
        s_dexp_ghost.dsc.header.stride = (uint32_t)dx->ghost_w * 2u;
        s_dexp_ghost.dsc.data_size = (uint32_t)dx->ghost_w * (uint32_t)dx->ghost_h * 2u;
        s_dexp_ghost.dsc.data = (const uint8_t *)dx->ghost_buf;
        lv_obj_set_pos(s_dexp_ghost.img, dx->ghost_x, dx->ghost_y);
        lv_obj_set_size(s_dexp_ghost.img, dx->ghost_w, dx->ghost_h);
        lv_image_set_src(s_dexp_ghost.img, &s_dexp_ghost.dsc);
        s_dexp_ghost.src_attached = true;
        s_dexp_ghost.shown_generation = dx->ghost_generation;
        s_dexp_ghost.shown_alpha = 0xFFu;
        lv_obj_invalidate(s_dexp_ghost.img);
    }
    if (s_dexp_ghost.shown_alpha != dx->cfg.ghost_alpha_pct) {
        lv_obj_set_style_image_opa(s_dexp_ghost.img, dexp_alpha_pct_to_lv_opa(dx->cfg.ghost_alpha_pct), 0);
        s_dexp_ghost.shown_alpha = dx->cfg.ghost_alpha_pct;
        lv_obj_invalidate(s_dexp_ghost.img);
    }
    lv_obj_clear_flag(s_dexp_ghost.img, LV_OBJ_FLAG_HIDDEN);
}

/* ============================================================================
 * 顶部 B1 状态胶囊（双曝 1/2 · 滤色 + [重拍1] + [退出]）
 * ========================================================================== */

static void on_dexp_hud_rewind_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    dexp_rewind_action(rt, "hud_rewind");
}

static void on_dexp_hud_exit_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (zvp_dexp_is_active(&rt->dexp)) {
        (void)zvp_dexp_cancel(&rt->dexp, ZVP_DEXP_ERR_CANCELED);
        zvp_logf("[dexp] hud exit clicked");
        zvp_ui_refresh(&rt->ui);
        zvp_ui_sync_overlay(&rt->ui);
    }
}

void zvp_ui_dexp_hud_build(zvp_ui_t *ui, lv_obj_t *scr)
{
    (void)ui;
    memset(&s_dexp_hud, 0, sizeof(s_dexp_hud));
    if (!scr) return;

    s_dexp_hud.win = lv_obj_create(scr);
    lv_obj_set_pos(s_dexp_hud.win, ZVP_DEXP_HUD_X, ZVP_DEXP_HUD_Y);
    lv_obj_set_size(s_dexp_hud.win, ZVP_DEXP_HUD_W, ZVP_DEXP_HUD_H);
    lv_obj_set_style_bg_color(s_dexp_hud.win, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(s_dexp_hud.win, ZVP_UI_OPA_B1_DEEP, 0);
    lv_obj_set_style_border_width(s_dexp_hud.win, 1, 0);
    lv_obj_set_style_border_color(s_dexp_hud.win, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_border_opa(s_dexp_hud.win, ZVP_UI_OPA_B1_DIVIDER, 0);
    lv_obj_set_style_radius(s_dexp_hud.win, 0, 0);
    lv_obj_set_style_shadow_width(s_dexp_hud.win, 0, 0);
    lv_obj_set_style_pad_all(s_dexp_hud.win, 0, 0);
    lv_obj_clear_flag(s_dexp_hud.win, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_dexp_hud.win, LV_OBJ_FLAG_CLICKABLE);

    s_dexp_hud.lbl_progress = zvp_ui_make_label(s_dexp_hud.win, "", &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(s_dexp_hud.lbl_progress, 10, 9);
    lv_obj_set_width(s_dexp_hud.lbl_progress, 188);
    lv_label_set_long_mode(s_dexp_hud.lbl_progress, LV_LABEL_LONG_CLIP);

    (void)zvp_ui_make_divider(s_dexp_hud.win, 202, 6, 1, 30, ZVP_UI_OPA_B1_DIVIDER);

    s_dexp_hud.btn_rewind = lv_button_create(s_dexp_hud.win);
    lv_obj_set_pos(s_dexp_hud.btn_rewind, 204, 1);
    lv_obj_set_size(s_dexp_hud.btn_rewind, 94, 40);
    zvp_ui_style_frameless_item(s_dexp_hud.btn_rewind);
    lv_obj_add_event_cb(s_dexp_hud.btn_rewind, on_dexp_hud_rewind_clicked, LV_EVENT_CLICKED, NULL);
    s_dexp_hud.lbl_rewind = zvp_ui_make_label(s_dexp_hud.btn_rewind,
                                               ZVP_TR("重拍1", "Retake1", "Lại 1", "再撮1", "ถ่ายใหม่1", "Ulang 1", "重拍1"),
                                               &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_center(s_dexp_hud.lbl_rewind);

    s_dexp_hud.btn_exit = lv_button_create(s_dexp_hud.win);
    lv_obj_set_pos(s_dexp_hud.btn_exit, 300, 1);
    lv_obj_set_size(s_dexp_hud.btn_exit, 98, 40);
    zvp_ui_style_frameless_item(s_dexp_hud.btn_exit);
    lv_obj_add_event_cb(s_dexp_hud.btn_exit, on_dexp_hud_exit_clicked, LV_EVENT_CLICKED, NULL);
    s_dexp_hud.lbl_exit = zvp_ui_make_label(s_dexp_hud.btn_exit,
                                            ZVP_TR("退出(OK)", "Exit(OK)", "Thoát", "終了(OK)", "ออก(OK)", "Keluar(OK)", "退出(OK)"),
                                            &zvp_font_zh18, ZVP_COLOR_DANGER_RED);
    lv_obj_center(s_dexp_hud.lbl_exit);

    lv_obj_add_flag(s_dexp_hud.win, LV_OBJ_FLAG_HIDDEN);
}

void zvp_ui_dexp_hud_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!rt || !s_dexp_hud.lbl_progress) return;
    const zvp_dexp_ctx_t *dx = &rt->dexp;
    char pbuf[160];
    if (dx->toast_until_ms != 0u && dx->toast_msg[0] != '\0') {
        /* 合成完成文件名+耗时 / RAW 无 JPG 提示优先占据 HUD 文案栏 */
        snprintf(pbuf, sizeof(pbuf), "%s", dx->toast_msg);
    } else if (dx->state == ZVP_DEXP_BLENDING) {
        snprintf(pbuf, sizeof(pbuf), "%s", ZVP_TR("合成中...", "Blending...", "Đang ghép...", "合成中...", "กำลังผสาน...", "Menggabung...", "合成中..."));
    } else if (dx->state == ZVP_DEXP_DECODE_GHOST) {
        snprintf(pbuf, sizeof(pbuf), "%s",
                 ZVP_TR("重曝 · 提取鬼影", "2x · Ghost...", "Kép · Đọc...", "多重 · ガイド作成", "ซ้อน · อ่านเงา", "2x · Bayangan...", "重曝 · 提取鬼影"));
    } else if (dx->state == ZVP_DEXP_ARMED_1) {
        snprintf(pbuf, sizeof(pbuf), ZVP_TR("重曝 待拍1 · %s", "2x Ready1 · %s", "Kép Chờ1 · %s", "多重 1枚目待機 · %s", "ซ้อน รอใบ 1 · %s", "2x Siap 1 · %s", "重曝 待拍1 · %s"),
                 dexp_blend_ui_name(dx->cfg.blend_mode));
    } else {
        snprintf(pbuf, sizeof(pbuf), ZVP_TR("重曝 待拍2 · %s", "2x Ready2 · %s", "Kép Chờ2 · %s", "多重 2枚目待機 · %s", "ซ้อน รอใบ 2 · %s", "2x Siap 2 · %s", "重曝 待拍2 · %s"),
                 dexp_blend_ui_name(dx->cfg.blend_mode));
    }
    zvp_ui_set_label_if_changed(s_dexp_hud.lbl_progress, pbuf);
    bool can_rewind = (dx->state == ZVP_DEXP_ARMED_2 || dx->state == ZVP_DEXP_DECODE_GHOST);
    zvp_ui_set_hidden_if_changed(s_dexp_hud.btn_rewind, !can_rewind);
    if (s_dexp_hud.btn_rewind && s_dexp_hud.lbl_progress) {
        lv_obj_set_width(s_dexp_hud.lbl_progress, can_rewind ? 188 : 284);
    }
}

void zvp_ui_dexp_hud_sync(zvp_ui_t *ui, bool show_hud)
{
    (void)ui;
    if (!s_dexp_hud.win) return;
    if (show_hud) {
        zvp_ui_dexp_hud_refresh(ui, zvp_runtime_get());
        lv_obj_clear_flag(s_dexp_hud.win, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_dexp_hud.win, LV_OBJ_FLAG_HIDDEN);
    }
}

bool zvp_ui_dexp_hud_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    (void)ui;
    if (!rt || !(act_mask & ZVP_ACT_NAV_ENTER)) return false;
    if (zvp_dexp_is_active(&rt->dexp)) {
        (void)zvp_dexp_cancel(&rt->dexp, ZVP_DEXP_ERR_CANCELED);
        zvp_logf("[dexp] hud exit by OK key");
        zvp_ui_refresh(&rt->ui);
        zvp_ui_sync_overlay(&rt->ui);
        return true;
    }
    return false;
}

void zvp_ui_dexp_format_summary(const zvp_runtime_t *rt, char *buf, size_t cap, bool *out_active)
{
    if (!rt || !buf || cap == 0u) return;
    const zvp_dexp_ctx_t *dx = &rt->dexp;
    bool active = zvp_dexp_is_active(dx);
    if (out_active) *out_active = active;
    char ab[16];
    if (dx->cfg.ghost_alpha_pct == 0u) snprintf(ab, sizeof(ab), "%s", ZVP_TR("关", "Off", "Tắt", "切", "ปิด", "Mati", "關"));
    else snprintf(ab, sizeof(ab), "%u%%", (unsigned)dx->cfg.ghost_alpha_pct);
    if (active) {
        snprintf(buf, cap, ZVP_TR("已武装 · %s · %s",
                                  "Armed · %s · %s",
                                  "Đã bật · %s · %s",
                                  "待機中 · %s · %s",
                                  "พร้อม · %s · %s", "Siaga · %s · %s", "已武裝 · %s · %s"),
                 dexp_blend_ui_name(dx->cfg.blend_mode), ab);
    } else {
        snprintf(buf, cap, ZVP_TR("未启用 · %s · %s",
                                  "Idle · %s · %s",
                                  "Tắt · %s · %s",
                                  "停止 · %s · %s",
                                  "ปิด · %s · %s", "Nonaktif · %s · %s", "未啟用 · %s · %s"),
                 dexp_blend_ui_name(dx->cfg.blend_mode), ab);
    }
}

void zvp_ui_dexp_reset_state(void)
{
    dexp_preview_close();
}

#endif /* ZVP_FEAT_DOUBLE_EXP */
