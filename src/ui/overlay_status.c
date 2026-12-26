#include "zvp_ui_internal.h"

/* ============================================================================
 * 右上角合并状态浮窗（极简无边框，按需重绘）
 *
 * 右上角单行状态浮窗（WF/UP + AWB-L + 两路温度），紧贴原厂电量图标左侧空位，取消方框背景与边框，
 * 取消“机身/电池”等文字标签，用颜色区分两路温度：
 *   [31.6°] [36.7°]
 *   - 机身温度：白（≥50.0°C 琥珀，≥60.0°C 红）
 *   - 电池温度：绿（≥45.0°C 琥珀，≥55.0°C 红）
 * 无底色时用 4 向 1px 黑色文字副本描边保证在画面上的可读性。
 * 仅文本/颜色/位置/显隐变化时置 redraw_pending，由主循环按需渲染。
 * ========================================================================== */
#define ZVP_OV_WIN_W      260
#define ZVP_OV_WIN_H      30
#define ZVP_OV_WIN_Y      8
#define ZVP_OV_WIN_RIGHT  450   /* 位于原厂右上角电池图标（x=458..628）左侧空位，留 8px 间距 */
#define ZVP_OV_WIN_X      (ZVP_OV_WIN_RIGHT - ZVP_OV_WIN_W)
#define ZVP_OV_TEXT_Y     5
#define ZVP_OV_PAD_R      2

#if ZVP_FEAT_LUT
/* 左下角当前滤镜名浮窗：紧贴原厂底部拍照参数栏（y=428..479）上沿 */
#define ZVP_OV_LUT_X      12
#define ZVP_OV_LUT_Y      398
#define ZVP_OV_LUT_W      200
#define ZVP_OV_LUT_H      30
#define ZVP_OV_LUT_TEXT_X 1
#endif

enum {
    OV_SHARE = 0,
    OV_AWBL,
    OV_BOX,
    OV_BATT,
    OV_ITEM_CNT
};

typedef struct {
    lv_obj_t *lbl;
    lv_obj_t *sh[4];
    int32_t   last_x;
    int32_t   w;
    uint32_t  col_rgb;
    bool      vis;
    bool      shown_flag;
} ov_item_t;

typedef struct {
    lv_obj_t *win;
    ov_item_t it[OV_ITEM_CNT];
    bool      shown;
#if ZVP_FEAT_LUT
    lv_obj_t *lut_win;
    ov_item_t lut_it;
    bool      lut_shown;
#endif
    bool      pending;
} ov_state_t;

static ov_state_t s_ov;

static const int32_t k_sh_dx[4] = { -1, 1, 0, 0 };
static const int32_t k_sh_dy[4] = { 0, 0, -1, 1 };

static uint32_t ov_rgb(lv_color_t c)
{
    return ((uint32_t)c.red << 16) | ((uint32_t)c.green << 8) | (uint32_t)c.blue;
}

static lv_obj_t *ov_make_lbl(lv_obj_t *parent, lv_color_t col)
{
    lv_obj_t *l = zvp_ui_make_label(parent, "", &zvp_font_zh18, col);
    lv_obj_set_pos(l, 0, ZVP_OV_TEXT_Y);
    lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    return l;
}

static void ov_item_build(ov_item_t *it, lv_obj_t *parent, lv_color_t col)
{
    memset(it, 0, sizeof(*it));
    it->last_x = -9999;
    /* 4 向黑色描边副本先建（在下层），主文字后建（在上层） */
    for (int k = 0; k < 4; ++k) {
        it->sh[k] = ov_make_lbl(parent, ZVP_COLOR_BG_BLACK);
    }
    it->lbl = ov_make_lbl(parent, col);
    it->col_rgb = ov_rgb(col);
}

void zvp_ui_overlay_status_build(zvp_ui_t *ui, lv_obj_t *scr)
{
    (void)ui;
    memset(&s_ov, 0, sizeof(s_ov));

    s_ov.win = lv_obj_create(scr);
    lv_obj_set_pos(s_ov.win, ZVP_OV_WIN_X, ZVP_OV_WIN_Y);
    lv_obj_set_size(s_ov.win, ZVP_OV_WIN_W, ZVP_OV_WIN_H);
    lv_obj_set_style_bg_opa(s_ov.win, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_ov.win, 0, 0);
    lv_obj_set_style_outline_width(s_ov.win, 0, 0);
    lv_obj_set_style_outline_opa(s_ov.win, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(s_ov.win, 0, 0);
    lv_obj_set_style_radius(s_ov.win, 0, 0);
    lv_obj_set_style_pad_all(s_ov.win, 0, 0);
    lv_obj_clear_flag(s_ov.win, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_ov.win, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_ov.win, LV_OBJ_FLAG_HIDDEN);

    ov_item_build(&s_ov.it[OV_SHARE], s_ov.win, ZVP_COLOR_EDIT_GREEN);
    ov_item_build(&s_ov.it[OV_AWBL], s_ov.win, ZVP_COLOR_FOCUS_AMBER);
    ov_item_build(&s_ov.it[OV_BOX], s_ov.win, ZVP_COLOR_WHITE);
    ov_item_build(&s_ov.it[OV_BATT], s_ov.win, ZVP_COLOR_EDIT_GREEN);

#if ZVP_FEAT_LUT
    s_ov.lut_win = lv_obj_create(scr);
    lv_obj_set_pos(s_ov.lut_win, ZVP_OV_LUT_X, ZVP_OV_LUT_Y);
    lv_obj_set_size(s_ov.lut_win, ZVP_OV_LUT_W, ZVP_OV_LUT_H);
    lv_obj_set_style_bg_opa(s_ov.lut_win, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_ov.lut_win, 0, 0);
    lv_obj_set_style_outline_width(s_ov.lut_win, 0, 0);
    lv_obj_set_style_outline_opa(s_ov.lut_win, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(s_ov.lut_win, 0, 0);
    lv_obj_set_style_radius(s_ov.lut_win, 0, 0);
    lv_obj_set_style_pad_all(s_ov.lut_win, 0, 0);
    lv_obj_clear_flag(s_ov.lut_win, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_ov.lut_win, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_ov.lut_win, LV_OBJ_FLAG_HIDDEN);

    ov_item_build(&s_ov.lut_it, s_ov.lut_win, ZVP_COLOR_WHITE);
    s_ov.lut_it.last_x = ZVP_OV_LUT_TEXT_X;
    lv_obj_set_pos(s_ov.lut_it.lbl, ZVP_OV_LUT_TEXT_X, ZVP_OV_TEXT_Y);
    for (int k = 0; k < 4; ++k) {
        lv_obj_set_pos(s_ov.lut_it.sh[k],
                       ZVP_OV_LUT_TEXT_X + k_sh_dx[k],
                       ZVP_OV_TEXT_Y + k_sh_dy[k]);
    }
#endif
}

static void ov_set_text(ov_item_t *it, const char *txt)
{
    if (!it->lbl || !txt) {
        return;
    }
    const char *cur = lv_label_get_text(it->lbl);
    if (cur && strcmp(cur, txt) == 0) {
        return;
    }
    lv_label_set_text(it->lbl, txt);
    for (int k = 0; k < 4; ++k) {
        if (it->sh[k]) {
            lv_label_set_text(it->sh[k], txt);
        }
    }
    s_ov.pending = true;
}

static void ov_set_color(ov_item_t *it, lv_color_t col)
{
    if (!it->lbl) {
        return;
    }
    uint32_t rgb = ov_rgb(col);
    if (it->col_rgb == rgb) {
        return;
    }
    it->col_rgb = rgb;
    lv_obj_set_style_text_color(it->lbl, col, 0);
    s_ov.pending = true;
}

static void ov_set_vis(ov_item_t *it, bool vis)
{
    it->vis = vis;
    if (it->shown_flag == vis) {
        return;
    }
    it->shown_flag = vis;
    if (vis) {
        lv_obj_clear_flag(it->lbl, LV_OBJ_FLAG_HIDDEN);
        for (int k = 0; k < 4; ++k) {
            lv_obj_clear_flag(it->sh[k], LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        lv_obj_add_flag(it->lbl, LV_OBJ_FLAG_HIDDEN);
        for (int k = 0; k < 4; ++k) {
            lv_obj_add_flag(it->sh[k], LV_OBJ_FLAG_HIDDEN);
        }
    }
    s_ov.pending = true;
}

static int32_t ov_gap(int left, int right)
{
    if (left == OV_SHARE || left == OV_AWBL) {
        return 8;
    }
    if (left == OV_BOX && right == OV_BATT) {
        return 6;
    }
    return 5;
}

/* 从右向左对齐到原厂电池图标左侧；只做增量摆放，位置不变不触碰对象 */
static void ov_relayout(void)
{
    static const int k_order[OV_ITEM_CNT] = { OV_SHARE, OV_AWBL, OV_BOX, OV_BATT };
    int seq[OV_ITEM_CNT];
    int n = 0;
    int32_t total = 0;

    for (int i = 0; i < OV_ITEM_CNT; ++i) {
        ov_item_t *it = &s_ov.it[k_order[i]];
        if (!it->vis) {
            it->w = 0;
            continue;
        }
        const char *t = lv_label_get_text(it->lbl);
        it->w = t ? lv_text_get_width(t, (uint32_t)strlen(t), &zvp_font_zh18, 0) : 0;
        seq[n++] = k_order[i];
    }
    for (int i = 0; i < n; ++i) {
        total += s_ov.it[seq[i]].w;
        if (i + 1 < n) {
            total += ov_gap(seq[i], seq[i + 1]);
        }
    }

    int32_t x = ZVP_OV_WIN_W - ZVP_OV_PAD_R - total;
    if (x < 0) {
        x = 0;
    }
    for (int i = 0; i < n; ++i) {
        ov_item_t *it = &s_ov.it[seq[i]];
        if (it->last_x != x) {
            it->last_x = x;
            lv_obj_set_pos(it->lbl, x, ZVP_OV_TEXT_Y);
            for (int k = 0; k < 4; ++k) {
                lv_obj_set_pos(it->sh[k], x + k_sh_dx[k], ZVP_OV_TEXT_Y + k_sh_dy[k]);
            }
            s_ov.pending = true;
        }
        x += it->w;
        if (i + 1 < n) {
            x += ov_gap(seq[i], seq[i + 1]);
        }
    }
}

static void ov_fmt_temp(char *dst, size_t cap, int c10)
{
    if (c10 < 0) {
        if (cap > 0u) {
            dst[0] = '\0';
        }
        return;
    }
    int whole = c10 / 10;
    int frac = c10 % 10;
    if (frac < 0) {
        frac = -frac;
    }
    snprintf(dst, cap, "%d.%d°", whole, frac);
}

void zvp_ui_overlay_status_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!s_ov.win || !rt) {
        return;
    }

    /* 无线文件共享 / 边拍边推实时角标（纯 ASCII 保证字体全覆盖；关闭态完全隐藏） */
#if ZVP_FEAT_FILE_SHARE
    const zvp_share_ctx_t *sh = &rt->share;
    bool sh_vis = !rt->input.playback_active &&
                  (sh->busy || sh->state != ZVP_SHARE_OFF);
    ov_set_vis(&s_ov.it[OV_SHARE], sh_vis);
    if (sh_vis) {
        char sbuf[16];
        lv_color_t scol = ZVP_COLOR_EDIT_GREEN;
        if (sh->state == ZVP_SHARE_ERR) {
            snprintf(sbuf, sizeof(sbuf), "WF!");
            scol = ZVP_COLOR_DANGER_RED;
        } else if (sh->state == ZVP_SHARE_STARTING || sh->state == ZVP_SHARE_STOPPING || sh->busy) {
            snprintf(sbuf, sizeof(sbuf), "WF..");
            scol = ZVP_COLOR_FOCUS_AMBER;
        } else if (sh->ftp_uploading) {
            uint32_t rem = sh->ftp_queued + 1u;
            snprintf(sbuf, sizeof(sbuf), "UP%u", (unsigned)rem);
            scol = ZVP_COLOR_FOCUS_AMBER;
        } else if (sh->ftp_sent_fail > 0u) {
            snprintf(sbuf, sizeof(sbuf), "WF!%u", (unsigned)sh->ftp_sent_fail);
            scol = ZVP_COLOR_DANGER_RED;
        } else if (sh->ftp_sent_ok > 0u) {
            snprintf(sbuf, sizeof(sbuf), "WF%u", (unsigned)sh->ftp_sent_ok);
            scol = (sh->cfg.ftp_enabled && sh->cfg.ftp_auto_push)
                       ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_WHITE;
        } else {
            snprintf(sbuf, sizeof(sbuf), "WF");
            scol = (sh->cfg.ftp_enabled && sh->cfg.ftp_auto_push)
                       ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_WHITE;
        }
        ov_set_text(&s_ov.it[OV_SHARE], sbuf);
        ov_set_color(&s_ov.it[OV_SHARE], scol);
    }
#else
    ov_set_vis(&s_ov.it[OV_SHARE], false);
#endif

    /* AWB 锁定指示（琥珀色 "AWB-L"）与机身/电池温度数值 */
#if ZVP_FEAT_REC_LOCK
    bool awbl_vis = !rt->input.playback_active &&
                    zvp_rec_lock_is_awb_locked(&rt->rec_lock);
#else
    bool awbl_vis = false;
#endif
    ov_set_vis(&s_ov.it[OV_AWBL], awbl_vis);
    if (awbl_vis) {
        ov_set_text(&s_ov.it[OV_AWBL], "AWB-L");
        ov_set_color(&s_ov.it[OV_AWBL], ZVP_COLOR_FOCUS_AMBER);
    }

    bool temp_on = rt->temp_display_enabled && rt->temp_valid;
    bool box_vis = temp_on && rt->temp_box_c10 >= 0;
    bool batt_vis = temp_on && rt->temp_batt_c10 >= 0;

    ov_set_vis(&s_ov.it[OV_BOX], box_vis);
    if (box_vis) {
        char buf[16];
        ov_fmt_temp(buf, sizeof(buf), rt->temp_box_c10);
        ov_set_text(&s_ov.it[OV_BOX], buf);
        ov_set_color(&s_ov.it[OV_BOX],
                     (rt->temp_box_c10 >= 600) ? ZVP_COLOR_DANGER_RED
                     : (rt->temp_box_c10 >= 500) ? ZVP_COLOR_FOCUS_AMBER
                                                 : ZVP_COLOR_WHITE);
    }
    ov_set_vis(&s_ov.it[OV_BATT], batt_vis);
    if (batt_vis) {
        char buf[16];
        ov_fmt_temp(buf, sizeof(buf), rt->temp_batt_c10);
        ov_set_text(&s_ov.it[OV_BATT], buf);
        ov_set_color(&s_ov.it[OV_BATT],
                     (rt->temp_batt_c10 >= 550) ? ZVP_COLOR_DANGER_RED
                     : (rt->temp_batt_c10 >= 450) ? ZVP_COLOR_FOCUS_AMBER
                                                  : ZVP_COLOR_EDIT_GREEN);
    }

    ov_relayout();
}

void zvp_ui_overlay_status_sync(zvp_ui_t *ui, bool show, const zvp_runtime_t *rt)
{
    if (!s_ov.win) {
        return;
    }
    if (show) {
        if (!s_ov.shown) {
            s_ov.shown = true;
            lv_obj_clear_flag(s_ov.win, LV_OBJ_FLAG_HIDDEN);
            s_ov.pending = true;
        }
        zvp_ui_overlay_status_refresh(ui, rt);
    } else if (s_ov.shown) {
        s_ov.shown = false;
        lv_obj_add_flag(s_ov.win, LV_OBJ_FLAG_HIDDEN);
        s_ov.pending = true;
    }
}

#if ZVP_FEAT_LUT
void zvp_ui_overlay_lut_badge_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!s_ov.lut_win || !rt) {
        return;
    }
    uint32_t sel = rt->lut.active_sel;
    bool valid = (sel > 0u && sel < rt->lut.num_slots);
    ov_set_vis(&s_ov.lut_it, valid);
    if (!valid) {
        return;
    }
    const char *name = rt->lut.look_short_names[sel][0]
                           ? rt->lut.look_short_names[sel]
                           : zvp_lut_short_display_name(rt->lut.look_ids[sel],
                                                        rt->lut.look_names[sel]);
    if (!name || !name[0]) {
        name = rt->lut.look_names[sel];
    }
    ov_set_text(&s_ov.lut_it, name ? name : "");
    ov_set_color(&s_ov.lut_it, ZVP_COLOR_WHITE);
}

void zvp_ui_overlay_lut_badge_sync(zvp_ui_t *ui, bool show, const zvp_runtime_t *rt)
{
    if (!s_ov.lut_win) {
        return;
    }
    if (show) {
        if (!s_ov.lut_shown) {
            s_ov.lut_shown = true;
            lv_obj_clear_flag(s_ov.lut_win, LV_OBJ_FLAG_HIDDEN);
            s_ov.pending = true;
        }
        zvp_ui_overlay_lut_badge_refresh(ui, rt);
    } else if (s_ov.lut_shown) {
        s_ov.lut_shown = false;
        lv_obj_add_flag(s_ov.lut_win, LV_OBJ_FLAG_HIDDEN);
        s_ov.pending = true;
    }
}
#endif

bool zvp_ui_overlay_status_redraw_pending(void)
{
    return s_ov.pending;
}

void zvp_ui_overlay_status_redraw_clear(void)
{
    s_ov.pending = false;
}
