#include "zvp_ui_internal.h"

/* ============================================================================
 * 基础聚焦环与 B1 / M1 统一样式辅助
 * ========================================================================== */

void zvp_ui_apply_focus_ring(lv_obj_t *obj)
{
    if (!obj) {
        return;
    }
    bool has_wp = zvp_ui_has_menu_wallpaper();
    /* 2px 冰蓝焦框（壁纸态去厚重黑边，通透轻盈） */
    lv_obj_set_style_border_width(obj, 2, LV_STATE_FOCUSED);
    lv_obj_set_style_border_color(obj, ZVP_COLOR_FOCUS_AMBER, LV_STATE_FOCUSED);
    lv_obj_set_style_border_opa(obj, LV_OPA_COVER, LV_STATE_FOCUSED);
    lv_obj_set_style_outline_width(obj, has_wp ? 0 : 1, LV_STATE_FOCUSED);
    lv_obj_set_style_outline_pad(obj, 0, LV_STATE_FOCUSED);
    lv_obj_set_style_outline_color(obj, ZVP_COLOR_BG_BLACK, LV_STATE_FOCUSED);
    lv_obj_set_style_outline_opa(obj, has_wp ? 0u : 170u, LV_STATE_FOCUSED);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    lv_obj_set_style_shadow_width(obj, 0, LV_STATE_FOCUSED);
}

void zvp_ui_style_frameless_item(lv_obj_t *obj)
{
    lv_obj_set_style_bg_color(obj, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_bg_opa(obj, 0, 0);
    lv_obj_set_style_bg_color(obj, ZVP_COLOR_WHITE, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(obj, ZVP_UI_OPA_B1_ACT_TINT, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_outline_width(obj, 0, 0);
    lv_obj_set_style_radius(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    zvp_ui_apply_focus_ring(obj);
}

void zvp_ui_style_mono_btn(lv_obj_t *obj)
{
    lv_obj_set_style_bg_color(obj, ZVP_COLOR_M1_BTN_BG, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(obj, ZVP_COLOR_M1_BORDER, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_border_color(obj, ZVP_COLOR_M1_BTN_BD, 0);
    lv_obj_set_style_border_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, 4, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    zvp_ui_apply_focus_ring(obj);
}

void zvp_ui_style_mono_panel(lv_obj_t *obj, lv_opa_t bg_opa)
{
    bool has_wp = zvp_ui_has_menu_wallpaper();
    bool crystal = (has_wp && bg_opa == LV_OPA_COVER);
    lv_obj_set_style_bg_color(obj, ZVP_COLOR_M1_CANVAS, 0);
    lv_obj_set_style_bg_opa(obj, crystal ? 51u : bg_opa, 0);
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_border_color(obj, crystal ? ZVP_COLOR_WHITE : ZVP_COLOR_M1_BORDER, 0);
    lv_obj_set_style_border_opa(obj, crystal ? 51u : LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, crystal ? 12 : 6, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

void zvp_ui_style_m1_card(lv_obj_t *card, bool active)
{
    bool has_wp = zvp_ui_has_menu_wallpaper();
    lv_obj_set_style_bg_color(card, active ? ZVP_COLOR_M1_CARD_ACT : ZVP_COLOR_M1_CARD, 0);
    lv_obj_set_style_bg_opa(card, has_wp ? (active ? 85u : 51u) : LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(card, ZVP_COLOR_M1_BTN_BG, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(card, has_wp ? 119u : LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, active ? ZVP_COLOR_FOCUS_AMBER : (has_wp ? ZVP_COLOR_WHITE : ZVP_COLOR_M1_BORDER), 0);
    lv_obj_set_style_border_opa(card, has_wp ? (active ? 221u : 51u) : LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_set_style_shadow_width(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    zvp_ui_apply_focus_ring(card);
}

void zvp_ui_set_m1_card_active(lv_obj_t *card, bool active)
{
    if (!card) {
        return;
    }
    bool has_wp = zvp_ui_has_menu_wallpaper();
    zvp_ui_set_bg_color_if_changed(card, active ? ZVP_COLOR_M1_CARD_ACT : ZVP_COLOR_M1_CARD);
    if (has_wp) {
        zvp_ui_set_bg_opa_if_changed(card, active ? 85u : 51u);
        lv_obj_set_style_border_opa(card, active ? 221u : 51u, 0);
    }
    zvp_ui_set_border_color_if_changed(card, active ? ZVP_COLOR_FOCUS_AMBER : (has_wp ? ZVP_COLOR_WHITE : ZVP_COLOR_M1_BORDER));
}

void zvp_ui_style_m1_row(lv_obj_t *row)
{
    bool has_wp = zvp_ui_has_menu_wallpaper();
    lv_obj_set_style_bg_color(row, ZVP_COLOR_M1_CARD, 0);
    lv_obj_set_style_bg_opa(row, has_wp ? 51u : LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(row, ZVP_COLOR_M1_BTN_BG, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, has_wp ? 119u : LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, has_wp ? ZVP_COLOR_WHITE : ZVP_COLOR_M1_BORDER, 0);
    lv_obj_set_style_border_opa(row, has_wp ? 51u : LV_OPA_COVER, 0);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_shadow_width(row, 0, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    zvp_ui_apply_focus_ring(row);

    /* LV_STATE_USER_1 用于实体按键双向行内编辑态（薄荷冰绿高亮框） */
    lv_obj_set_style_border_width(row, 2, LV_STATE_FOCUSED | LV_STATE_USER_1);
    lv_obj_set_style_border_color(row, ZVP_COLOR_EDIT_GREEN, LV_STATE_FOCUSED | LV_STATE_USER_1);
    lv_obj_set_style_border_opa(row, LV_OPA_COVER, LV_STATE_FOCUSED | LV_STATE_USER_1);
}

void zvp_ui_set_row_editing(lv_obj_t *row, bool editing)
{
    zvp_ui_set_state_if_changed(row, LV_STATE_USER_1, editing);
}

static void resolve_tone_colors(zvp_ui_tone_t tone,
                                lv_color_t *out_bg, lv_color_t *out_bd, lv_color_t *out_fg)
{
    switch (tone) {
        case ZVP_UI_TONE_AMBER:
            *out_bg = ZVP_COLOR_TONE_AMBER_BG;
            *out_bd = ZVP_COLOR_FOCUS_AMBER;
            *out_fg = ZVP_COLOR_FOCUS_AMBER;
            break;
        case ZVP_UI_TONE_GREEN:
            *out_bg = ZVP_COLOR_TONE_GREEN_BG;
            *out_bd = ZVP_COLOR_EDIT_GREEN;
            *out_fg = ZVP_COLOR_EDIT_GREEN;
            break;
        case ZVP_UI_TONE_RED:
            *out_bg = ZVP_COLOR_TONE_RED_BG;
            *out_bd = ZVP_COLOR_DANGER_RED;
            *out_fg = ZVP_COLOR_DANGER_RED;
            break;
        case ZVP_UI_TONE_NEUTRAL:
        default:
            *out_bg = ZVP_COLOR_M1_BTN_BG;
            *out_bd = ZVP_COLOR_M1_BTN_BD;
            *out_fg = ZVP_COLOR_TEXT_SUB;
            break;
    }
}

void zvp_ui_style_m1_mini_btn(lv_obj_t *btn, zvp_ui_tone_t tone)
{
    bool has_wp = zvp_ui_has_menu_wallpaper();
    lv_color_t bg, bd, fg;
    resolve_tone_colors(tone, &bg, &bd, &fg);
    (void)fg;
    lv_obj_set_style_bg_color(btn, bg, 0);
    lv_obj_set_style_bg_opa(btn, has_wp ? 136u : LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(btn, ZVP_COLOR_M1_BORDER, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, bd, 0);
    lv_obj_set_style_border_opa(btn, has_wp ? 221u : LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 8, 0);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    zvp_ui_apply_focus_ring(btn);
}

void zvp_ui_set_mini_btn_tone(lv_obj_t *btn, zvp_ui_tone_t tone)
{
    if (!btn) {
        return;
    }
    lv_color_t bg, bd, fg;
    resolve_tone_colors(tone, &bg, &bd, &fg);
    zvp_ui_set_bg_color_if_changed(btn, bg);
    zvp_ui_set_border_color_if_changed(btn, bd);
    lv_obj_t *lbl = lv_obj_get_child(btn, 0);
    if (lbl && lv_obj_check_type(lbl, &lv_label_class)) {
        zvp_ui_set_text_color_if_changed(lbl, (tone == ZVP_UI_TONE_NEUTRAL) ? ZVP_COLOR_WHITE : fg);
    }
}

void zvp_ui_style_scrollbar_3px(lv_obj_t *list)
{
    if (!list) {
        return;
    }
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_width(list, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(list, ZVP_COLOR_WHITE, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(list, 170, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(list, 0, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(list, 0, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_top(list, 4, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_bottom(list, 4, LV_PART_SCROLLBAR);
}

lv_obj_t *zvp_ui_make_label(lv_obj_t *parent, const char *txt,
                            const lv_font_t *font, lv_color_t col)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, txt ? txt : "");
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, col, 0);
    return lbl;
}

lv_obj_t *zvp_ui_make_panel(lv_obj_t *parent, int32_t x, int32_t y,
                            int32_t w, int32_t h, lv_opa_t bg_opa)
{
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_set_pos(p, x, y);
    lv_obj_set_size(p, w, h);
    zvp_ui_style_mono_panel(p, bg_opa);
    return p;
}

lv_obj_t *zvp_ui_make_divider(lv_obj_t *parent, int32_t x, int32_t y,
                              int32_t w, int32_t h, lv_opa_t opa)
{
    lv_obj_t *d = lv_obj_create(parent);
    lv_obj_set_pos(d, x, y);
    lv_obj_set_size(d, w, h);
    lv_obj_set_style_bg_color(d, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_bg_opa(d, opa, 0);
    lv_obj_set_style_border_width(d, 0, 0);
    lv_obj_set_style_radius(d, 0, 0);
    lv_obj_set_style_pad_all(d, 0, 0);
    lv_obj_clear_flag(d, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return d;
}

lv_obj_t *zvp_ui_make_m1_badge(lv_obj_t *parent, lv_obj_t **out_lbl)
{
    lv_obj_t *badge = lv_obj_create(parent);
    lv_obj_set_height(badge, 22);
    lv_obj_set_width(badge, LV_SIZE_CONTENT);
    lv_obj_set_style_min_width(badge, 46, 0);
    lv_obj_set_style_radius(badge, 4, 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_pad_hor(badge, 6, 0);
    lv_obj_set_style_pad_ver(badge, 0, 0);
    lv_obj_set_style_shadow_width(badge, 0, 0);
    lv_obj_clear_flag(badge, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *lbl = zvp_ui_make_label(badge, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_center(lbl);
    zvp_ui_set_m1_badge(badge, lbl, "", ZVP_UI_TONE_NEUTRAL);
    if (out_lbl) {
        *out_lbl = lbl;
    }
    return badge;
}

void zvp_ui_set_m1_badge(lv_obj_t *badge, lv_obj_t *lbl,
                         const char *txt, zvp_ui_tone_t tone)
{
    if (!badge || !lbl) {
        return;
    }
    lv_color_t bg, bd, fg;
    resolve_tone_colors(tone, &bg, &bd, &fg);
    zvp_ui_set_bg_color_if_changed(badge, bg);
    zvp_ui_set_bg_opa_if_changed(badge, LV_OPA_COVER);
    zvp_ui_set_border_color_if_changed(badge, bd);
    zvp_ui_set_text_color_if_changed(lbl, fg);
    zvp_ui_set_label_if_changed(lbl, txt);
}

lv_obj_t *zvp_ui_make_m1_subhead(lv_obj_t *parent, const char *title,
                                 lv_event_cb_t on_back, void *ud,
                                 lv_obj_t **out_back_btn,
                                 lv_obj_t **out_right_lbl)
{
    lv_obj_t *hdr = lv_obj_create(parent);
    lv_obj_set_pos(hdr, 0, 0);
    lv_obj_set_size(hdr, 640, 56);
    lv_obj_set_style_bg_color(hdr, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_radius(hdr, 0, 0);
    lv_obj_set_style_pad_all(hdr, 0, 0);
    lv_obj_clear_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);

    /* 底边 1px #333333 分割线 */
    lv_obj_t *sep = lv_obj_create(hdr);
    lv_obj_set_pos(sep, 0, 55);
    lv_obj_set_size(sep, 640, 1);
    lv_obj_set_style_bg_color(sep, ZVP_COLOR_M1_DIVIDER, 0);
    lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(sep, 0, 0);
    lv_obj_clear_flag(sep, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *btn_back = lv_button_create(hdr);
    lv_obj_set_pos(btn_back, 16, 8);
    lv_obj_set_size(btn_back, 128, 44);
    zvp_ui_style_m1_mini_btn(btn_back, ZVP_UI_TONE_NEUTRAL);
    if (on_back) {
        lv_obj_add_event_cb(btn_back, on_back, LV_EVENT_CLICKED, ud);
    }
    lv_obj_t *lbl_back = zvp_ui_make_label(btn_back, ZVP_TR("< 返回", "< Back", "< Lùi", "< 戻る", "< กลับ", "< Kembali", "< 返回"),
                                           &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lbl_back);

    lv_obj_t *lbl_title = zvp_ui_make_label(hdr, title, &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lbl_title, 154, 16);
    lv_obj_set_width(lbl_title, 230);
    lv_label_set_long_mode(lbl_title, LV_LABEL_LONG_CLIP);

    lv_obj_t *lbl_right = zvp_ui_make_label(hdr, "", &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(lbl_right, 390, 17);
    lv_obj_set_width(lbl_right, 234);
    lv_obj_set_style_text_align(lbl_right, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(lbl_right, LV_LABEL_LONG_CLIP);

    if (out_back_btn) {
        *out_back_btn = btn_back;
    }
    if (out_right_lbl) {
        *out_right_lbl = lbl_right;
    }
    return hdr;
}

void zvp_ui_make_m1_pm_row(lv_obj_t *parent, const char *title,
                           lv_event_cb_t on_minus, lv_event_cb_t on_plus,
                           void *ud, zvp_ui_pm_row_t *out_row)
{
    memset(out_row, 0, sizeof(*out_row));
    lv_obj_t *row = lv_button_create(parent);
    lv_obj_set_size(row, 598, 50);
    zvp_ui_style_m1_row(row);

    lv_obj_t *lt = zvp_ui_make_label(row, title, &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt, 14, 13);
    lv_obj_set_width(lt, 254);
    lv_label_set_long_mode(lt, LV_LABEL_LONG_CLIP);

    lv_obj_t *lv = zvp_ui_make_label(row, "", &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(lv, 274, 14);
    lv_obj_set_width(lv, 168);
    lv_obj_set_style_text_align(lv, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(lv, LV_LABEL_LONG_CLIP);

    /* 加减触控热点直接置于行内右侧，支持单击及长按连发 */
    lv_obj_t *bm = lv_button_create(row);
    lv_obj_set_pos(bm, 452, 4);
    lv_obj_set_size(bm, 66, 40);
    zvp_ui_style_m1_mini_btn(bm, ZVP_UI_TONE_NEUTRAL);
    if (on_minus) {
        lv_obj_add_event_cb(bm, on_minus, LV_EVENT_CLICKED, ud);
        lv_obj_add_event_cb(bm, on_minus, LV_EVENT_LONG_PRESSED_REPEAT, ud);
    }
    lv_obj_t *lm = zvp_ui_make_label(bm, "-", &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(lm);

    lv_obj_t *bp = lv_button_create(row);
    lv_obj_set_pos(bp, 526, 4);
    lv_obj_set_size(bp, 66, 40);
    zvp_ui_style_m1_mini_btn(bp, ZVP_UI_TONE_NEUTRAL);
    if (on_plus) {
        lv_obj_add_event_cb(bp, on_plus, LV_EVENT_CLICKED, ud);
        lv_obj_add_event_cb(bp, on_plus, LV_EVENT_LONG_PRESSED_REPEAT, ud);
    }
    lv_obj_t *lp = zvp_ui_make_label(bp, "+", &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(lp);

    out_row->row = row;
    out_row->lbl_title = lt;
    out_row->lbl_val = lv;
    out_row->btn_minus = bm;
    out_row->btn_plus = bp;
}

void zvp_ui_set_label_if_changed(lv_obj_t *lbl, const char *txt)
{
    if (!lbl || !txt) {
        return;
    }
    const char *cur = lv_label_get_text(lbl);
    if (cur && strcmp(cur, txt) == 0) {
        return;
    }
    lv_label_set_text(lbl, txt);
}

void zvp_ui_set_hidden_if_changed(lv_obj_t *obj, bool hidden)
{
    if (!obj) {
        return;
    }
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN) == hidden) {
        return;
    }
    if (hidden) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

void zvp_ui_set_state_if_changed(lv_obj_t *obj, lv_state_t state, bool on)
{
    if (!obj) {
        return;
    }
    if (lv_obj_has_state(obj, state) == on) {
        return;
    }
    if (on) {
        lv_obj_add_state(obj, state);
    } else {
        lv_obj_clear_state(obj, state);
    }
}

void zvp_ui_set_text_color_if_changed(lv_obj_t *obj, lv_color_t col)
{
    if (!obj) {
        return;
    }
    if (lv_color_eq(lv_obj_get_style_text_color(obj, 0), col)) {
        return;
    }
    lv_obj_set_style_text_color(obj, col, 0);
}

void zvp_ui_set_bg_color_if_changed(lv_obj_t *obj, lv_color_t col)
{
    if (!obj) {
        return;
    }
    if (lv_color_eq(lv_obj_get_style_bg_color(obj, 0), col)) {
        return;
    }
    lv_obj_set_style_bg_color(obj, col, 0);
}

void zvp_ui_set_bg_opa_if_changed(lv_obj_t *obj, lv_opa_t opa)
{
    if (!obj) {
        return;
    }
    if (lv_obj_get_style_bg_opa(obj, 0) == opa) {
        return;
    }
    lv_obj_set_style_bg_opa(obj, opa, 0);
}

void zvp_ui_set_border_color_if_changed(lv_obj_t *obj, lv_color_t col)
{
    if (!obj) {
        return;
    }
    if (lv_color_eq(lv_obj_get_style_border_color(obj, 0), col)) {
        return;
    }
    lv_obj_set_style_border_color(obj, col, 0);
}

void zvp_ui_set_pos_if_changed(lv_obj_t *obj, int32_t x, int32_t y)
{
    if (!obj) {
        return;
    }
    if (lv_obj_get_style_x(obj, 0) == x && lv_obj_get_style_y(obj, 0) == y) {
        return;
    }
    lv_obj_set_pos(obj, x, y);
}

void zvp_ui_set_size_if_changed(lv_obj_t *obj, int32_t w, int32_t h)
{
    if (!obj) {
        return;
    }
    if (lv_obj_get_style_width(obj, 0) == w && lv_obj_get_style_height(obj, 0) == h) {
        return;
    }
    lv_obj_set_size(obj, w, h);
}

void zvp_ui_set_badge_checked(lv_obj_t *btn, lv_obj_t *lbl,
                              bool checked, const char *opt_txt)
{
    if (lbl && opt_txt) {
        zvp_ui_set_label_if_changed(lbl, opt_txt);
    }
    if (!btn) {
        return;
    }
    zvp_ui_set_mini_btn_tone(btn, checked ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
}

void zvp_ui_set_focus_obj(zvp_ui_t *ui, lv_obj_t *target)
{
    if (!ui || !ui->built) {
        return;
    }
    if (ui->focused_obj == target &&
        (!target || lv_obj_has_state(target, LV_STATE_FOCUSED))) {
        return;
    }
    if (ui->focused_obj && ui->focused_obj != target) {
        zvp_ui_set_state_if_changed(ui->focused_obj, LV_STATE_FOCUSED, false);
    }
    ui->focused_obj = target;
    if (!target) {
        return;
    }
    zvp_ui_set_state_if_changed(target, LV_STATE_FOCUSED, true);
    if (ui->input_group && lv_obj_get_group(target) == ui->input_group) {
        lv_group_focus_obj(target);
    }

    /* 仅当目标位于内嵌滚动容器（非顶栏/壳体根屏）时滚动入视口 */
    lv_obj_t *p = lv_obj_get_parent(target);
    while (p && p != ui->scr && p != ui->m1_shell && p != ui->m1_body && p != ui->m1_topbar) {
        if (lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE)) {
            lv_obj_scroll_to_view_recursive(target, LV_ANIM_OFF);
            break;
        }
        p = lv_obj_get_parent(p);
    }
}

void zvp_ui_format_safety_frac(uint32_t numer, uint32_t denom, char *buf, size_t cap)
{
    if (!buf || cap == 0u) {
        return;
    }
    if (denom <= 1u) {
        snprintf(buf, cap, "%u\"", (unsigned)numer);
    } else {
        snprintf(buf, cap, "%u/%u", (unsigned)numer, (unsigned)denom);
    }
}

/* ============================================================================
 * 物理滚轮横向刻度尺实现（与抽屉端手势语义严格统一）
 * ========================================================================== */

static void on_ruler_touch(lv_event_t *e)
{
    zvp_ui_ruler_t *r = (zvp_ui_ruler_t *)lv_event_get_user_data(e);
    if (!r || !r->track) {
        return;
    }
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_get_act();
    lv_point_t pt = {r->center_x, 0};
    if (indev) {
        lv_indev_get_point(indev, &pt);
    }

    if (code == LV_EVENT_PRESSED) {
        r->dragging = false;
        r->peeking = false;
        r->start_x = pt.x;
        r->last_x = pt.x;
        r->accum_px = 0;
        return;
    }

    if (code == LV_EVENT_PRESSING) {
        int32_t total_dx = pt.x - r->start_x;
        if (!r->dragging && abs(total_dx) >= ZVP_UI_RULER_PEEK_DX) {
            r->dragging = true;
            r->peeking = true;
            if (r->on_peek) {
                r->on_peek(true, r->user_data);
            }
        }
        if (r->dragging) {
            int32_t delta = pt.x - r->last_x;
            r->last_x = pt.x;
            r->accum_px += delta;
            /* 物理滚轮模式：左滑 (dx < 0) 数值增大，右滑 (dx > 0) 数值减小；合并单帧步进 */
            int32_t steps = 0;
            while (r->accum_px <= -r->step_px) {
                r->accum_px += r->step_px;
                steps++;
            }
            while (r->accum_px >= r->step_px) {
                r->accum_px -= r->step_px;
                steps--;
            }
            if (steps != 0 && r->on_step) {
                r->on_step(steps, r->user_data);
            }
        }
        return;
    }

    if (code == LV_EVENT_RELEASED) {
        bool was_drag = r->dragging;
        bool was_peek = r->peeking;
        r->dragging = false;
        r->peeking = false;
        if (was_peek && r->on_peek) {
            r->on_peek(false, r->user_data);
        }
        if (!was_drag && indev) {
            lv_area_t area;
            lv_obj_get_coords(r->track, &area);
            int32_t local_x = pt.x - area.x1;
            int32_t step = (local_x < r->center_x) ? -1 : 1;
            if (r->on_step) {
                r->on_step(step, r->user_data);
            }
        }
        return;
    }

    if (code == LV_EVENT_PRESS_LOST) {
        bool was_peek = r->peeking;
        r->dragging = false;
        r->peeking = false;
        if (was_peek && r->on_peek) {
            r->on_peek(false, r->user_data);
        }
    }
}

void zvp_ui_ruler_init(zvp_ui_ruler_t *r, lv_obj_t *parent,
                       int32_t x, int32_t y, int32_t w, int32_t h,
                       int32_t step_px,
                       zvp_ui_ruler_step_cb_t on_step,
                       zvp_ui_ruler_peek_cb_t on_peek,
                       void *user_data)
{
    memset(r, 0, sizeof(*r));
    r->track_w = w;
    r->center_x = w / 2;
    r->step_px = (step_px > 0) ? step_px : 20;
    r->tick_count = ZVP_UI_RULER_MAX_TICKS;
    r->on_step = on_step;
    r->on_peek = on_peek;
    r->user_data = user_data;

    r->track = lv_obj_create(parent);
    lv_obj_set_pos(r->track, x, y);
    lv_obj_set_size(r->track, w, h);
    lv_obj_set_style_bg_opa(r->track, 0, 0);
    lv_obj_set_style_border_width(r->track, 0, 0);
    lv_obj_set_style_radius(r->track, 0, 0);
    lv_obj_set_style_pad_all(r->track, 0, 0);
    lv_obj_clear_flag(r->track, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(r->track, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(r->track, on_ruler_touch, LV_EVENT_PRESSED, r);
    lv_obj_add_event_cb(r->track, on_ruler_touch, LV_EVENT_PRESSING, r);
    lv_obj_add_event_cb(r->track, on_ruler_touch, LV_EVENT_RELEASED, r);
    lv_obj_add_event_cb(r->track, on_ruler_touch, LV_EVENT_PRESS_LOST, r);

    for (int32_t i = 0; i < r->tick_count; ++i) {
        lv_obj_t *tk = lv_obj_create(r->track);
        lv_obj_set_style_border_width(tk, 0, 0);
        lv_obj_set_style_radius(tk, 0, 0);
        lv_obj_set_style_pad_all(tk, 0, 0);
        lv_obj_clear_flag(tk, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        r->ticks[i] = tk;
    }

    r->zero_dot = lv_obj_create(r->track);
    lv_obj_set_size(r->zero_dot, 4, 4);
    lv_obj_set_style_bg_color(r->zero_dot, ZVP_COLOR_FOCUS_AMBER, 0);
    lv_obj_set_style_bg_opa(r->zero_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(r->zero_dot, 0, 0);
    lv_obj_set_style_radius(r->zero_dot, 0, 0);
    lv_obj_clear_flag(r->zero_dot, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    r->center_ptr = lv_obj_create(r->track);
    lv_obj_set_pos(r->center_ptr, r->center_x - 1, 3);
    lv_obj_set_size(r->center_ptr, 3, h - 6);
    lv_obj_set_style_bg_color(r->center_ptr, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_bg_opa(r->center_ptr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(r->center_ptr, 0, 0);
    lv_obj_set_style_radius(r->center_ptr, 0, 0);
    lv_obj_clear_flag(r->center_ptr, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
}

void zvp_ui_ruler_update(zvp_ui_ruler_t *r,
                         int32_t cur_val, int32_t def_val,
                         int32_t min_val, int32_t max_val)
{
    if (!r || !r->track) {
        return;
    }
    if (r->cache_valid && r->cache_cur == cur_val && r->cache_def == def_val &&
        r->cache_min == min_val && r->cache_max == max_val) {
        return;
    }
    r->cache_valid = true;
    r->cache_cur = cur_val;
    r->cache_def = def_val;
    r->cache_min = min_val;
    r->cache_max = max_val;

    int32_t track_h = lv_obj_get_height(r->track);
    if (track_h < 20) {
        track_h = 39;
    }
    int32_t half = r->tick_count / 2;
    bool zero_visible = false;

    for (int32_t i = 0; i < r->tick_count; ++i) {
        int32_t offset = i - half;
        int32_t val = cur_val + offset;
        lv_obj_t *tk = r->ticks[i];
        int32_t cx = r->center_x + offset * r->step_px;

        if (val < min_val || val > max_val || cx < 8 || cx > r->track_w - 8) {
            zvp_ui_set_hidden_if_changed(tk, true);
            continue;
        }
        zvp_ui_set_hidden_if_changed(tk, false);

        bool is_zero = (val == def_val);
        bool is_major = ((abs(val - def_val) % 5) == 0);
        int32_t w = is_zero ? 2 : (is_major ? 2 : 1);
        int32_t h = is_zero ? 22 : (is_major ? 16 : 10);
        int32_t y = (track_h - h) / 2;

        zvp_ui_set_pos_if_changed(tk, cx - w / 2, y);
        zvp_ui_set_size_if_changed(tk, w, h);

        if (is_zero) {
            zvp_ui_set_bg_color_if_changed(tk, ZVP_COLOR_FOCUS_AMBER);
            zvp_ui_set_bg_opa_if_changed(tk, LV_OPA_COVER);
            zvp_ui_set_pos_if_changed(r->zero_dot, cx - 2, track_h - 6);
            zvp_ui_set_hidden_if_changed(r->zero_dot, false);
            zero_visible = true;
        } else if (is_major) {
            zvp_ui_set_bg_color_if_changed(tk, ZVP_COLOR_WHITE);
            zvp_ui_set_bg_opa_if_changed(tk, 204);
        } else {
            zvp_ui_set_bg_color_if_changed(tk, ZVP_COLOR_TEXT_SUB_B1);
            zvp_ui_set_bg_opa_if_changed(tk, 119);
        }
    }

    if (!zero_visible) {
        zvp_ui_set_hidden_if_changed(r->zero_dot, true);
    }
}
