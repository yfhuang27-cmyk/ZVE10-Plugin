#include "zvp_ui_internal.h"

/* ============================================================================
 * 右上角合并状态浮窗（极简无边框，按需重绘）
 *
 * 右上角单行状态浮窗（AWB-L + 两路温度），位于原厂电池图标正下方、右对齐 x=628；
 * 左下角单行浮窗（当前滤镜名 · WF/UP 状态），紧贴原厂底部拍照参数栏（y=428..479）上沿。
 * 取消方框背景与边框，用 4 向 1px 黑色文字副本描边保证可读性：
 * 取消“机身/电池”等文字标签，用颜色区分两路温度：
 *   [31.6°] [36.7°]
 *   - 机身温度：白（≥50.0°C 琥珀，≥60.0°C 红）
 *   - 电池温度：绿（≥45.0°C 琥珀，≥55.0°C 红）
 * 无底色时用 4 向 1px 黑色文字副本描边保证在画面上的可读性。
 * 仅文本/颜色/位置/显隐变化时置 redraw_pending，由主循环按需渲染。
 * ========================================================================== */
#define ZVP_OV_PILL_H      26
#define ZVP_OV_PILL_R      13
#define ZVP_OV_PILL_PAD_X  10
#define ZVP_OV_PILL_BG_HEX 0x10151Eu
#define ZVP_OV_PILL_BG_OPA 148
#define ZVP_OV_PILL_BD_OPA 38
#define ZVP_OV_COL_LUT     lv_color_hex(0xF4F6FAu)
#define ZVP_OV_COL_SEP     lv_color_hex(0x8C98ABu)
#define ZVP_OV_COL_SHOTS   lv_color_hex(0x7DD3FCu)

#define ZVP_OV_WIN_W      264
#define ZVP_OV_WIN_H      ZVP_OV_PILL_H
#define ZVP_OV_WIN_Y      40
#define ZVP_OV_WIN_RIGHT  628   /* 原厂右上角电池图标右缘（458 + 170） */
#define ZVP_OV_WIN_X      (ZVP_OV_WIN_RIGHT - ZVP_OV_WIN_W)
#define ZVP_OV_TEXT_Y     4
#define ZVP_OV_PAD_R      ZVP_OV_PILL_PAD_X

#if ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
/* 左下角滤镜名 + 无线共享/上传状态 + 拍摄张数胶囊：拍照贴原厂底栏（y=428..479）上沿；
 * 视频模式下原厂 STBY/REC 与 0:00 计时占左下角，自动移至左上角（x=16, y=40）与右上温度对称且避开红框 */
#define ZVP_OV_LUT_X       12
#define ZVP_OV_LUT_Y       400
#define ZVP_OV_LUT_MOVIE_X 16
#define ZVP_OV_LUT_MOVIE_Y 40
#define ZVP_OV_LUT_W       380
#define ZVP_OV_LUT_H       ZVP_OV_PILL_H
#define ZVP_OV_LUT_TEXT_X  ZVP_OV_PILL_PAD_X
#endif

enum {
    OV_AWBL = 0,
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
    int32_t   last_tr_w;
    bool      shown;
#if ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
    lv_obj_t *lut_win;
#if ZVP_FEAT_LUT
    ov_item_t lut_it;
#endif
#if ZVP_FEAT_LUT && ZVP_FEAT_FILE_SHARE
    ov_item_t bl_sep_it;
#endif
#if ZVP_FEAT_FILE_SHARE
    ov_item_t share_it;
#endif
    ov_item_t bl_sep2_it;
    ov_item_t shots_it;
    uint32_t  last_shots;
    int32_t   last_win_w;
    bool      lut_shown;
    bool      lut_movie_pos;
    char      last_pb_path[128];
    char      pb_lut_name[24];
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

static void ov_style_pill(lv_obj_t *win)
{
    lv_obj_set_style_bg_color(win, lv_color_hex(ZVP_OV_PILL_BG_HEX), 0);
    lv_obj_set_style_bg_opa(win, ZVP_OV_PILL_BG_OPA, 0);
    lv_obj_set_style_border_color(win, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_border_width(win, 1, 0);
    lv_obj_set_style_border_opa(win, ZVP_OV_PILL_BD_OPA, 0);
    lv_obj_set_style_outline_width(win, 0, 0);
    lv_obj_set_style_outline_opa(win, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(win, 0, 0);
    lv_obj_set_style_radius(win, ZVP_OV_PILL_R, 0);
    lv_obj_set_style_pad_all(win, 0, 0);
    lv_obj_clear_flag(win, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(win, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(win, LV_OBJ_FLAG_HIDDEN);
}

void zvp_ui_overlay_status_build(zvp_ui_t *ui, lv_obj_t *scr)
{
    (void)ui;
    memset(&s_ov, 0, sizeof(s_ov));

    s_ov.win = lv_obj_create(scr);
    lv_obj_set_pos(s_ov.win, ZVP_OV_WIN_X, ZVP_OV_WIN_Y);
    lv_obj_set_size(s_ov.win, ZVP_OV_WIN_W, ZVP_OV_WIN_H);
    ov_style_pill(s_ov.win);

    ov_item_build(&s_ov.it[OV_AWBL], s_ov.win, ZVP_COLOR_FOCUS_AMBER);
    ov_item_build(&s_ov.it[OV_BOX], s_ov.win, ZVP_COLOR_WHITE);
    ov_item_build(&s_ov.it[OV_BATT], s_ov.win, ZVP_COLOR_EDIT_GREEN);

#if ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
    s_ov.lut_win = lv_obj_create(scr);
    lv_obj_set_pos(s_ov.lut_win, ZVP_OV_LUT_X, ZVP_OV_LUT_Y);
    lv_obj_set_size(s_ov.lut_win, ZVP_OV_LUT_W, ZVP_OV_LUT_H);
    ov_style_pill(s_ov.lut_win);

#if ZVP_FEAT_LUT
    ov_item_build(&s_ov.lut_it, s_ov.lut_win, ZVP_COLOR_WHITE);
#endif
#if ZVP_FEAT_LUT && ZVP_FEAT_FILE_SHARE
    ov_item_build(&s_ov.bl_sep_it, s_ov.lut_win, ZVP_COLOR_TEXT_DIS);
#endif
#if ZVP_FEAT_FILE_SHARE
    ov_item_build(&s_ov.share_it, s_ov.lut_win, ZVP_COLOR_EDIT_GREEN);
#endif
    ov_item_build(&s_ov.bl_sep2_it, s_ov.lut_win, ZVP_COLOR_TEXT_DIS);
    ov_item_build(&s_ov.shots_it, s_ov.lut_win, ZVP_COLOR_WHITE);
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
    } else {
        lv_obj_add_flag(it->lbl, LV_OBJ_FLAG_HIDDEN);
    }
    for (int k = 0; k < 4; ++k) {
        if (it->sh[k]) lv_obj_add_flag(it->sh[k], LV_OBJ_FLAG_HIDDEN);
    }
    s_ov.pending = true;
}

static int32_t ov_gap(int left, int right)
{
    if (left == OV_AWBL) {
        return 8;
    }
    if (left == OV_BOX && right == OV_BATT) {
        return 6;
    }
    return 5;
}

/* 从右向左对齐到原厂电池图标正下方右缘；只做增量摆放，位置不变不触碰对象 */
static void ov_relayout(void)
{
    static const int k_order[OV_ITEM_CNT] = { OV_AWBL, OV_BOX, OV_BATT };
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

    if (n == 0) {
        if (s_ov.last_tr_w != 0) {
            s_ov.last_tr_w = 0;
            lv_obj_add_flag(s_ov.win, LV_OBJ_FLAG_HIDDEN);
            s_ov.pending = true;
        }
        return;
    }
    int32_t pill_w = total + 2 * ZVP_OV_PILL_PAD_X;
    if (pill_w > ZVP_OV_WIN_W) pill_w = ZVP_OV_WIN_W;
    if (s_ov.last_tr_w != pill_w) {
        s_ov.last_tr_w = pill_w;
        lv_obj_set_pos(s_ov.win, ZVP_OV_WIN_RIGHT - pill_w, ZVP_OV_WIN_Y);
        lv_obj_set_size(s_ov.win, pill_w, ZVP_OV_WIN_H);
        if (s_ov.shown) lv_obj_clear_flag(s_ov.win, LV_OBJ_FLAG_HIDDEN);
        s_ov.pending = true;
    }
    int32_t x = ZVP_OV_PILL_PAD_X;
    for (int i = 0; i < n; ++i) {
        ov_item_t *it = &s_ov.it[seq[i]];
        if (it->last_x != x) {
            it->last_x = x;
            lv_obj_set_pos(it->lbl, x, ZVP_OV_TEXT_Y);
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

    /* AWB 锁定指示（琥珀色 "AWB-L"）与机身/电池温度数值 */
#if ZVP_FEAT_REC_LOCK
    bool awbl_vis = !rt->input.playback_active &&
                    !(rt->badge_hide_mask & ZVP_BADGE_HIDE_AWBL) &&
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

#if ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
static void ov_bl_place(ov_item_t *it, int32_t x)
{
    if (!it->lbl || it->last_x == x) {
        return;
    }
    it->last_x = x;
    lv_obj_set_pos(it->lbl, x, ZVP_OV_TEXT_Y);
    s_ov.pending = true;
}

static int32_t ov_item_width(const ov_item_t *it)
{
    if (!it || !it->vis || !it->lbl) {
        return 0;
    }
    const char *t = lv_label_get_text(it->lbl);
    return t ? lv_text_get_width(t, (uint32_t)strlen(t), &zvp_font_zh18, 0) : 0;
}

static void ov_lut_update_pos_ex(bool in_pb)
{
    if (!s_ov.lut_win) {
        return;
    }
    bool in_movie = false;
#if ZVP_FEAT_ZOOM_LEVER
    in_movie = !in_pb && zvp_bridge_is_movie_mode();
#else
    (void)in_pb;
#endif
    if (in_movie == s_ov.lut_movie_pos) {
        return;
    }
    s_ov.lut_movie_pos = in_movie;
    lv_obj_set_pos(s_ov.lut_win,
                   in_movie ? ZVP_OV_LUT_MOVIE_X : ZVP_OV_LUT_X,
                   in_movie ? ZVP_OV_LUT_MOVIE_Y : ZVP_OV_LUT_Y);
    s_ov.pending = true;
}

void zvp_ui_overlay_lut_badge_poll_pos(void)
{
    if (!s_ov.lut_shown) {
        return;
    }
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) {
        return;
    }
    bool in_pb = rt->input.playback_active;
#if ZVP_FEAT_ASPECT
    if (rt->aspect.hw.camera_in_playback) in_pb = true;
#endif
    ov_lut_update_pos_ex(in_pb);
#if ZVP_FEAT_LUT && ZVP_FEAT_FILTER_LOG && ZVP_FEAT_PB_FOCUS
    if (in_pb && !(rt->badge_hide_mask & ZVP_BADGE_HIDE_PB_LUT)) {
        const char *cur_pb = zvp_pb_focus_current_path();
        if (cur_pb && strcmp(cur_pb, s_ov.last_pb_path) != 0) {
            zvp_ui_overlay_lut_badge_refresh(&rt->ui, rt);
            return;
        }
    }
#endif
    if (!in_pb && !(rt->badge_hide_mask & ZVP_BADGE_HIDE_SHOTS)) {
        uint32_t cur_shots = __atomic_load_n(&rt->today_shots, __ATOMIC_RELAXED);
        if (cur_shots != s_ov.last_shots) {
            zvp_ui_overlay_lut_badge_refresh(&rt->ui, rt);
        }
    }
}

void zvp_ui_overlay_lut_badge_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!s_ov.lut_win || !rt) {
        return;
    }
    bool in_pb = rt->input.playback_active;
#if ZVP_FEAT_ASPECT
    if (rt->aspect.hw.camera_in_playback) in_pb = true;
#endif
    ov_lut_update_pos_ex(in_pb);

    bool lut_vis = false;
#if ZVP_FEAT_LUT
    if (in_pb) {
#if ZVP_FEAT_FILTER_LOG && ZVP_FEAT_PB_FOCUS
        if (!(rt->badge_hide_mask & ZVP_BADGE_HIDE_PB_LUT)) {
            const char *cur_pb = zvp_pb_focus_current_path();
            if (cur_pb && strcmp(cur_pb, s_ov.last_pb_path) != 0) {
                snprintf(s_ov.last_pb_path, sizeof(s_ov.last_pb_path), "%s", cur_pb);
                s_ov.pb_lut_name[0] = '\0';
                bool hit = false;
                if (cur_pb[0]) {
                    hit = zvp_filter_log_lookup_name(cur_pb, s_ov.pb_lut_name,
                                                     sizeof(s_ov.pb_lut_name));
                    zvp_logf("[pb_lut] %s -> hit=%d name=%s",
                             cur_pb, hit ? 1 : 0, s_ov.pb_lut_name);
                }
            }
            lut_vis = (s_ov.pb_lut_name[0] != '\0');
            ov_set_vis(&s_ov.lut_it, lut_vis);
            if (lut_vis) {
                ov_set_text(&s_ov.lut_it, s_ov.pb_lut_name);
                ov_set_color(&s_ov.lut_it, ZVP_COLOR_WHITE);
            }
        } else {
            s_ov.last_pb_path[0] = '\0';
            ov_set_vis(&s_ov.lut_it, false);
        }
#else
        ov_set_vis(&s_ov.lut_it, false);
#endif
    } else {
        s_ov.last_pb_path[0] = '\0';
        uint32_t sel = rt->lut.active_sel;
        lut_vis = !(rt->badge_hide_mask & ZVP_BADGE_HIDE_LUT) &&
                  (sel > 0u && sel < rt->lut.num_slots);
        ov_set_vis(&s_ov.lut_it, lut_vis);
        if (lut_vis) {
            const char *name = rt->lut.look_short_names[sel][0]
                                   ? rt->lut.look_short_names[sel]
                                   : zvp_lut_short_display_name(rt->lut.look_ids[sel],
                                                                rt->lut.look_names[sel]);
            if (!name || !name[0]) {
                name = rt->lut.look_names[sel];
            }
            ov_set_text(&s_ov.lut_it, name ? name : "");
            ov_set_color(&s_ov.lut_it, ZVP_OV_COL_LUT);
        }
    }
#endif

    bool sh_vis = false;
#if ZVP_FEAT_FILE_SHARE
    const zvp_share_ctx_t *sh = &rt->share;
    sh_vis = !in_pb &&
             !(rt->badge_hide_mask & ZVP_BADGE_HIDE_SHARE) &&
             (sh->busy || sh->state != ZVP_SHARE_OFF);
    ov_set_vis(&s_ov.share_it, sh_vis);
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
        ov_set_text(&s_ov.share_it, sbuf);
        ov_set_color(&s_ov.share_it, scol);
    }
#endif

#if ZVP_FEAT_LUT && ZVP_FEAT_FILE_SHARE
    bool sep_vis = lut_vis && sh_vis;
    ov_set_vis(&s_ov.bl_sep_it, sep_vis);
    if (sep_vis) {
        ov_set_text(&s_ov.bl_sep_it, "·");
        ov_set_color(&s_ov.bl_sep_it, ZVP_OV_COL_SEP);
    }
#endif

    uint32_t cur_shots = __atomic_load_n(&rt->today_shots, __ATOMIC_RELAXED);
    s_ov.last_shots = cur_shots;
    bool shots_vis = !in_pb && !(rt->badge_hide_mask & ZVP_BADGE_HIDE_SHOTS);
    ov_set_vis(&s_ov.shots_it, shots_vis);
    if (shots_vis) {
        char shbuf[24];
        snprintf(shbuf, sizeof(shbuf), "%u张", (unsigned)cur_shots);
        ov_set_text(&s_ov.shots_it, shbuf);
        ov_set_color(&s_ov.shots_it, ZVP_OV_COL_SHOTS);
    }
    bool sep2_vis = shots_vis && (lut_vis || sh_vis);
    ov_set_vis(&s_ov.bl_sep2_it, sep2_vis);
    if (sep2_vis) {
        ov_set_text(&s_ov.bl_sep2_it, "·");
        ov_set_color(&s_ov.bl_sep2_it, ZVP_OV_COL_SEP);
    }

    /* 左下角毛玻璃胶囊从左向右紧密排布：[滤镜名] · [WF/UP] · [N张] */
    int32_t x = ZVP_OV_LUT_TEXT_X;
    bool need_gap = false;
#if ZVP_FEAT_LUT
    if (lut_vis) {
        ov_bl_place(&s_ov.lut_it, x);
        x += ov_item_width(&s_ov.lut_it);
        need_gap = true;
    }
#endif
#if ZVP_FEAT_LUT && ZVP_FEAT_FILE_SHARE
    if (sep_vis) {
        x += 7;
        ov_bl_place(&s_ov.bl_sep_it, x);
        x += ov_item_width(&s_ov.bl_sep_it) + 7;
    }
#endif
#if ZVP_FEAT_FILE_SHARE
    if (sh_vis) {
        ov_bl_place(&s_ov.share_it, x);
        x += ov_item_width(&s_ov.share_it);
        need_gap = true;
    }
#endif
    if (sep2_vis && need_gap) {
        x += 7;
        ov_bl_place(&s_ov.bl_sep2_it, x);
        x += ov_item_width(&s_ov.bl_sep2_it) + 7;
    }
    if (shots_vis) {
        ov_bl_place(&s_ov.shots_it, x);
        x += ov_item_width(&s_ov.shots_it);
    }
    if (!lut_vis && !sh_vis && !shots_vis) {
        if (s_ov.last_win_w != 0) {
            s_ov.last_win_w = 0;
            lv_obj_add_flag(s_ov.lut_win, LV_OBJ_FLAG_HIDDEN);
            s_ov.pending = true;
        }
    } else {
        int32_t pill_w = x + ZVP_OV_PILL_PAD_X;
        if (pill_w > ZVP_OV_LUT_W) pill_w = ZVP_OV_LUT_W;
        if (s_ov.last_win_w != pill_w) {
            s_ov.last_win_w = pill_w;
            lv_obj_set_size(s_ov.lut_win, pill_w, ZVP_OV_LUT_H);
            if (s_ov.lut_shown) lv_obj_clear_flag(s_ov.lut_win, LV_OBJ_FLAG_HIDDEN);
            s_ov.pending = true;
        }
    }
    (void)lut_vis;
    (void)sh_vis;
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
