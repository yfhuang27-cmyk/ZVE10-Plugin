#include "zvp_ui_internal.h"
#include <stdio.h>
#include <string.h>

enum {
    ZVP_DRW_BRAND_COUNT    = 7,
    ZVP_DRW_FINE_COUNT     = 9,
    ZVP_DRW_RULER_W        = 300,
    ZVP_DRW_RULER_CENTER_X = 150,
    ZVP_DRW_RULER_MAX_TICKS = 25,
    ZVP_DRW_RULER_PEEK_DX  = 6,
};

typedef struct zvp_lut_drawer_ctx {
    lv_obj_t *backdrop;

    /* 顶部无框分类栏 (收起 108x48 / 展开 640x48) */
    lv_obj_t *top_bar;
    lv_obj_t *btn_top_fav;
    lv_obj_t *ind_top_fav;
    lv_obj_t *btn_top_cat;
    lv_obj_t *lbl_top_cat;
    lv_obj_t *ind_top_cat;
    lv_obj_t *btn_top_brands[ZVP_DRW_BRAND_COUNT];
    lv_obj_t *ind_top_brands[ZVP_DRW_BRAND_COUNT];
    lv_obj_t *btn_top_sd;
    lv_obj_t *ind_top_sd;

    /* 左侧无框滤镜栏 (0, 48, 108, 380) = 列表(107x330) + 左底 [⊘ 原厂](107x50) */
    lv_obj_t *left_panel;
    lv_obj_t *list;
    lv_obj_t *row_btns[ZVP_LUT_NUM_SLOTS];
    lv_obj_t *row_inds[ZVP_LUT_NUM_SLOTS];
    lv_obj_t *row_names[ZVP_LUT_NUM_SLOTS];
    lv_obj_t *row_favs[ZVP_LUT_NUM_SLOTS];
    lv_obj_t *row_badges[ZVP_LUT_NUM_SLOTS];
    lv_obj_t *row_mod_dots[ZVP_LUT_NUM_SLOTS];
    lv_obj_t *btn_off;
    lv_obj_t *lbl_off_ico;
    lv_obj_t *lbl_off_txt;
    lv_obj_t *ind_off;

    /* 微调收起态右下极轻无框 [★ 收藏] 浮键 (540, 338, 100, 40) */
    lv_obj_t *btn_fav_float;
    lv_obj_t *lbl_fav_ico;
    lv_obj_t *lbl_fav_txt;

    /* 右下 9 项微调底栏 (108, 378, 532, 50) */
    lv_obj_t *fine_dock;
    lv_obj_t *fine_btns[ZVP_DRW_FINE_COUNT];
    lv_obj_t *fine_icos[ZVP_DRW_FINE_COUNT];
    lv_obj_t *fine_vals[ZVP_DRW_FINE_COUNT];
    lv_obj_t *fine_dots[ZVP_DRW_FINE_COUNT];
    lv_obj_t *fine_inds[ZVP_DRW_FINE_COUNT];

    /* 展开横向刻度拨盘条 (108, 338, 532, 40) = 左(132) + 中(300) + 右重置(100) */
    lv_obj_t *ruler_bar;
    lv_obj_t *btn_single_rst;
    lv_obj_t *lbl_ruler_name;
    lv_obj_t *lbl_ruler_val;
    lv_obj_t *ruler_track;
    lv_obj_t *ruler_ticks[ZVP_DRW_RULER_MAX_TICKS];
    lv_obj_t *ruler_def_dot;
    lv_obj_t *ruler_ptr;
    lv_obj_t *soft_box;
    lv_obj_t *soft_btns[3];
    lv_obj_t *soft_inds[3];
    lv_obj_t *btn_group_rst;
    lv_obj_t *lbl_group_rst_ico;
    lv_obj_t *lbl_group_rst_txt;

    /* 状态变量 */
    uint8_t           cat;            /* ZVP_LUT_CAT_FAV .. ZVP_LUT_CAT_OTHER */
    uint8_t           last_brand_cat; /* 1..7 */
    uint8_t           visible_count;
    uint8_t           row_slots[ZVP_LUT_NUM_SLOTS];
    bool              sd_mode;
    uint8_t           sd_count;
    bool              sd_has_card_files;
    zvp_lut_sd_item_t sd_items[ZVP_LUT_SD_MAX_ITEMS];

    bool              top_expanded;
    bool              ruler_open;
    bool              peeking;
    zvp_lut_param_t   fine_param;

    /* 差量刷新缓存，避免重复标脏 */
    int8_t            cache_top_expanded;
    bool              ruler_cache_valid;
    uint32_t          ruler_cache_sel;
    zvp_lut_param_t   ruler_cache_param;
    int               ruler_cache_cur;
    int               ruler_cache_def;
    bool              ruler_cache_mod;

    /* 刻度条拖动状态 */
    bool              drag_active;
    bool              drag_moved;
    int16_t           drag_start_x;
    int               drag_start_val;
    int               drag_px_per_step;
    bool              drag_preview_pending;
    int               drag_pending_val;
    zvp_lut_param_t   drag_pending_param;
    uint32_t          drag_pending_sel;
    uint64_t          drag_last_commit_ms;
} zvp_lut_drawer_ctx_t;

static zvp_lut_drawer_ctx_t s_drw;

static uint8_t lut_slot_category(const zvp_lut_ctx_t *lut, uint32_t slot)
{
    if (!lut || slot == 0u || slot >= lut->num_slots) {
        return ZVP_LUT_CAT_SONY;
    }
    const char *id = lut->look_ids[slot];
    if (strncmp(id, "fuji-", 5) == 0) {
        return ZVP_LUT_CAT_FUJI;
    }
    if (strncmp(id, "ricoh-", 6) == 0) {
        return ZVP_LUT_CAT_RICOH;
    }
    if (strncmp(id, "g9m2-", 5) == 0 || strncmp(id, "lumix-", 6) == 0 || strncmp(id, "pana-", 5) == 0) {
        return ZVP_LUT_CAT_LUMIX;
    }
    if (strncmp(id, "hassel", 6) == 0 || strncmp(id, "hn-", 3) == 0 || strncmp(id, "leica-", 6) == 0) {
        return ZVP_LUT_CAT_HASSEL_LEICA;
    }
    if (strncmp(id, "arri-", 5) == 0 || strncmp(id, "slog3-", 6) == 0 ||
        strncmp(id, "red-", 4) == 0 || strncmp(id, "cineon-", 7) == 0 ||
        strncmp(id, "kodak-", 6) == 0) {
        return ZVP_LUT_CAT_CINEMA;
    }
    if (strncmp(id, "zve10m2-", 8) == 0 || strncmp(id, "zv1m2-", 6) == 0 || strncmp(id, "sony-", 5) == 0) {
        return ZVP_LUT_CAT_SONY;
    }
    return ZVP_LUT_CAT_OTHER;
}

static void rebuild_visible_rows(const zvp_lut_ctx_t *lut)
{
    if (!lut) return;
    uint32_t nslots = (lut->num_slots > 0u && lut->num_slots <= ZVP_LUT_NUM_SLOTS)
                          ? lut->num_slots
                          : 1u;
    if (s_drw.cat >= ZVP_LUT_CAT_COUNT) {
        s_drw.cat = ZVP_LUT_CAT_SONY;
    }
    uint8_t cnt = 0u;
    if (s_drw.cat == ZVP_LUT_CAT_FAV) {
        for (uint32_t s = 1u; s < nslots && cnt < ZVP_LUT_NUM_SLOTS; s++) {
            if (zvp_lut_is_favorite(lut, s)) {
                s_drw.row_slots[cnt++] = (uint8_t)s;
            }
        }
        if (cnt == 0u) {
            s_drw.row_slots[cnt++] = 0xFFu;
        }
        s_drw.visible_count = cnt;
        return;
    }
    for (uint32_t s = 1u; s < nslots && cnt < ZVP_LUT_NUM_SLOTS; s++) {
        if (lut_slot_category(lut, s) == s_drw.cat) {
            s_drw.row_slots[cnt++] = (uint8_t)s;
        }
    }
    if (cnt == 0u) {
        for (uint32_t s = 1u; s < nslots && cnt < ZVP_LUT_NUM_SLOTS; s++) {
            s_drw.row_slots[cnt++] = (uint8_t)s;
        }
    }
    s_drw.visible_count = cnt;
}

static int find_row_for_slot(uint32_t slot)
{
    if (slot == 0u) return -1;
    for (uint32_t r = 0u; r < s_drw.visible_count; r++) {
        if (s_drw.row_slots[r] == slot) {
            return (int)r;
        }
    }
    return -1;
}

static bool brand_has_looks(const zvp_lut_ctx_t *lut, uint8_t cat)
{
    if (!lut || cat < 1u || cat > ZVP_DRW_BRAND_COUNT) return false;
    uint32_t nslots = (lut->num_slots > 0u && lut->num_slots <= ZVP_LUT_NUM_SLOTS)
                          ? lut->num_slots
                          : 1u;
    for (uint32_t s = 1u; s < nslots; s++) {
        if (lut_slot_category(lut, s) == cat) {
            return true;
        }
    }
    return false;
}

static uint32_t sd_visible_rows(void)
{
    if (!s_drw.sd_mode) return 0u;
    if (!s_drw.sd_has_card_files) {
        return (s_drw.sd_count > 0u) ? (uint32_t)(s_drw.sd_count + 1u) : 1u;
    }
    return s_drw.sd_count;
}

static int param_default_bound_val(const zvp_lut_ctx_t *lut, uint32_t sel, zvp_lut_param_t p)
{
    if (!lut || sel == 0u || sel >= lut->num_slots) return 0;
    const zvp_lut_adjust_t *d = &lut->default_adjust[sel];
    switch (p) {
        case ZVP_LUT_PARAM_STRENGTH:   return (int)d->strength10;
        case ZVP_LUT_PARAM_CONTRAST:   return (int)d->contrast;
        case ZVP_LUT_PARAM_HIGHLIGHTS: return (int)d->highlights;
        case ZVP_LUT_PARAM_SHADOWS:    return (int)d->shadows;
        case ZVP_LUT_PARAM_FADE:       return (int)d->fade;
        case ZVP_LUT_PARAM_SATURATION: return (int)d->saturation;
        case ZVP_LUT_PARAM_SHARPNESS:  return 0;
        case ZVP_LUT_PARAM_GRAIN:      return 0;
        case ZVP_LUT_PARAM_SOFT:       return 0;
        default:                       return 0;
    }
}

static void format_param_val_text(zvp_lut_param_t p, int val, char *out, size_t cap)
{
    switch (p) {
        case ZVP_LUT_PARAM_STRENGTH:
            snprintf(out, cap, "%u", (unsigned)((val < 0) ? 0 : val) * 10u);
            break;
        case ZVP_LUT_PARAM_FADE:
        case ZVP_LUT_PARAM_GRAIN:
        case ZVP_LUT_PARAM_SOFT:
            snprintf(out, cap, "%u", (unsigned)((val < 0) ? 0 : val));
            break;
        case ZVP_LUT_PARAM_CONTRAST:
        case ZVP_LUT_PARAM_HIGHLIGHTS:
        case ZVP_LUT_PARAM_SHADOWS:
        case ZVP_LUT_PARAM_SATURATION:
        case ZVP_LUT_PARAM_SHARPNESS:
            if (val == 0) {
                snprintf(out, cap, "0");
            } else {
                snprintf(out, cap, "%+d", val);
            }
            break;
        default:
            snprintf(out, cap, "0");
            break;
    }
}

static void format_param_dock_text(const zvp_lut_ctx_t *lut, uint32_t sel, zvp_lut_param_t p, char *out, size_t cap)
{
    const zvp_lut_adjust_t *adj = &lut->adjust[sel];
    switch (p) {
        case ZVP_LUT_PARAM_STRENGTH:   format_param_val_text(p, (int)adj->strength10, out, cap); break;
        case ZVP_LUT_PARAM_CONTRAST:   format_param_val_text(p, (int)adj->contrast, out, cap);   break;
        case ZVP_LUT_PARAM_HIGHLIGHTS: format_param_val_text(p, (int)adj->highlights, out, cap); break;
        case ZVP_LUT_PARAM_SHADOWS:    format_param_val_text(p, (int)adj->shadows, out, cap);    break;
        case ZVP_LUT_PARAM_FADE:       format_param_val_text(p, (int)adj->fade, out, cap);       break;
        case ZVP_LUT_PARAM_SATURATION: format_param_val_text(p, (int)adj->saturation, out, cap); break;
        case ZVP_LUT_PARAM_SHARPNESS:  format_param_val_text(p, (int)lut->sharpness[sel], out, cap); break;
        case ZVP_LUT_PARAM_GRAIN:      format_param_val_text(p, (int)lut->grain[sel], out, cap); break;
        case ZVP_LUT_PARAM_SOFT:       format_param_val_text(p, (int)lut->soft[sel], out, cap);  break;
        default: snprintf(out, cap, "0"); break;
    }
}

static void format_param_ruler_text(const zvp_lut_ctx_t *lut, uint32_t sel, zvp_lut_param_t p, char *out, size_t cap)
{
    if (p == ZVP_LUT_PARAM_SOFT) {
        uint8_t sv = lut->soft[sel];
        if (sv == 1u) snprintf(out, cap, "%s", ZVP_TR("柔边", "Soft", "Mềm", "ソフト", "นุ่ม", "Lembut", "柔邊"));
        else if (sv == 2u) snprintf(out, cap, "%s", ZVP_TR("黑柔", "Mist", "Sương", "ミスト", "มิสต์", "Kabut", "黑柔"));
        else snprintf(out, cap, "%s", ZVP_TR("原生", "Orig", "Gốc", "標準", "เดิม", "Asli", "原生"));
        return;
    }
    format_param_dock_text(lut, sel, p, out, cap);
}

static void set_item_selected(lv_obj_t *btn, lv_obj_t *ind, lv_obj_t *lbl, bool selected, lv_color_t active_col, lv_color_t idle_col)
{
    zvp_ui_set_state_if_changed(btn, LV_STATE_CHECKED, selected);
    zvp_ui_set_hidden_if_changed(ind, !selected);
    zvp_ui_set_text_color_if_changed(lbl, selected ? active_col : idle_col);
}

static void set_obj_hidden(lv_obj_t *obj, bool hide)
{
    zvp_ui_set_hidden_if_changed(obj, hide);
}

static lv_obj_t *make_amber_bar(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_remove_style_all(bar);
    lv_obj_add_flag(bar, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_pos(bar, x, y);
    lv_obj_set_size(bar, w, h);
    lv_obj_set_style_bg_color(bar, ZVP_COLOR_FOCUS_AMBER, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
    return bar;
}

static lv_obj_t *make_top_brand_btn(lv_obj_t *parent, const char *txt, const lv_font_t *font,
                                    lv_event_cb_t cb, void *ud, lv_obj_t **out_ind)
{
    lv_obj_t *btn = lv_button_create(parent);
    zvp_ui_style_frameless_item(btn);
    lv_obj_set_height(btn, 55);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t *lbl = zvp_ui_make_label(btn, txt, font, ZVP_COLOR_TEXT_SUB_B1);
    lv_obj_center(lbl);
    if (out_ind) {
        lv_obj_t *ind = make_amber_bar(btn, 6, 53, 28, 2);
        *out_ind = ind;
    }
    return btn;
}

static void update_ruler_visual(const zvp_runtime_t *rt)
{
    if (!rt || !s_drw.ruler_bar || !s_drw.ruler_open ||
        s_drw.sd_mode || rt->lut.active_sel == 0u || rt->lut.active_sel >= rt->lut.num_slots) {
        return;
    }

    static const char *const k_param_names[ZVP_DRW_FINE_COUNT] = {
        ZVP_TR("强度", "Str", "Mức", "強さ", "แรง", "Kuat", "強度"),
        ZVP_TR("对比", "Con", "TP", "コントラスト", "คอน", "Kon", "對比"),
        ZVP_TR("高光", "Hi", "Sáng", "ハイライト", "สว่าง", "Hi", "高光"),
        ZVP_TR("阴影", "Shd", "Tối", "シャドウ", "เงา", "Byg", "陰影"),
        ZVP_TR("褪色", "Fade", "Phai", "フェード", "เฟด", "Pudar", "褪色"),
        ZVP_TR("饱和", "Sat", "BH", "彩度", "สี", "Sat", "飽和"),
        ZVP_TR("锐度", "Shp", "Nét", "シャープ", "คม", "Tajam", "銳度"),
        ZVP_TR("颗粒", "Grn", "Hạt", "粒子", "เกรน", "Grain", "顆粒"),
        ZVP_TR("黑柔", "Mist", "Sương", "ミスト", "มิสต์", "Kabut", "黑柔"),
    };

    uint32_t sel = rt->lut.active_sel;
    zvp_lut_param_t p = ((uint32_t)s_drw.fine_param < ZVP_DRW_FINE_COUNT)
                            ? s_drw.fine_param
                            : ZVP_LUT_PARAM_STRENGTH;
    bool pending_match = (s_drw.drag_preview_pending &&
                          s_drw.drag_pending_sel == sel &&
                          s_drw.drag_pending_param == p &&
                          p != ZVP_LUT_PARAM_SOFT);
    char vbuf[16];
    if (pending_match) {
        format_param_val_text(p, s_drw.drag_pending_val, vbuf, sizeof(vbuf));
    } else {
        format_param_ruler_text(&rt->lut, sel, p, vbuf, sizeof(vbuf));
    }
    zvp_ui_set_label_if_changed(s_drw.lbl_ruler_name, k_param_names[p]);
    zvp_ui_set_label_if_changed(s_drw.lbl_ruler_val, vbuf);

    int cur = 0, lo = 0, hi = 1, zero_meta = 0;
    bool bipolar = false;
    bool has_bounds = (p != ZVP_LUT_PARAM_SOFT &&
                       zvp_lut_get_param_bounds(&rt->lut, p, &cur, &lo, &hi, &zero_meta, &bipolar) == 0 &&
                       hi > lo);
    if (pending_match && has_bounds) {
        cur = s_drw.drag_pending_val;
    }
    int def_val = param_default_bound_val(&rt->lut, sel, p);
    bool modified = zvp_lut_slot_is_modified(&rt->lut, sel) || (pending_match && cur != def_val);
    lv_color_t rst_col = modified ? ZVP_COLOR_WHITE : ZVP_COLOR_TEXT_DIS;
    zvp_ui_set_text_color_if_changed(s_drw.lbl_group_rst_ico, rst_col);
    zvp_ui_set_text_color_if_changed(s_drw.lbl_group_rst_txt, rst_col);

    bool is_soft = (p == ZVP_LUT_PARAM_SOFT);
    set_obj_hidden(s_drw.ruler_track, is_soft);
    set_obj_hidden(s_drw.soft_box, !is_soft);

    if (is_soft) {
        s_drw.ruler_cache_valid = false;
        uint8_t sv = rt->lut.soft[sel];
        for (int i = 0; i < 3; i++) {
            bool on = ((int)sv == i);
            set_item_selected(s_drw.soft_btns[i], s_drw.soft_inds[i],
                              lv_obj_get_child(s_drw.soft_btns[i], 0),
                              on, ZVP_COLOR_WHITE, ZVP_COLOR_TEXT_SUB_B1);
        }
        return;
    }

    if (!has_bounds) {
        return;
    }
    if (s_drw.ruler_cache_valid &&
        s_drw.ruler_cache_sel == sel &&
        s_drw.ruler_cache_param == p &&
        s_drw.ruler_cache_cur == cur &&
        s_drw.ruler_cache_def == def_val &&
        s_drw.ruler_cache_mod == modified) {
        return;
    }
    s_drw.ruler_cache_valid = true;
    s_drw.ruler_cache_sel = sel;
    s_drw.ruler_cache_param = p;
    s_drw.ruler_cache_cur = cur;
    s_drw.ruler_cache_def = def_val;
    s_drw.ruler_cache_mod = modified;

    int total_steps = hi - lo;
    int px_step = (total_steps <= 12) ? 22 : 15;

    uint32_t used = 0u;
    bool def_dot_shown = false;
    for (int v = lo; v <= hi && used < ZVP_DRW_RULER_MAX_TICKS; v++) {
        int32_t tx = ZVP_DRW_RULER_CENTER_X + (v - cur) * px_step;
        if (tx < 2 || tx > (ZVP_DRW_RULER_W - 2)) {
            continue;
        }
        bool is_def = (v == def_val);
        bool is_major = is_def || ((v - ((p == ZVP_LUT_PARAM_STRENGTH) ? 0 : def_val)) % 5 == 0);
        int32_t tw = is_major ? 2 : 1;
        int32_t th = is_major ? 16 : 9;
        lv_obj_t *tk = s_drw.ruler_ticks[used++];
        zvp_ui_set_hidden_if_changed(tk, false);
        zvp_ui_set_pos_if_changed(tk, tx - (tw / 2), 20 - (th / 2));
        zvp_ui_set_size_if_changed(tk, tw, th);
        if (is_def) {
            zvp_ui_set_bg_color_if_changed(tk, ZVP_COLOR_FOCUS_AMBER);
            zvp_ui_set_bg_opa_if_changed(tk, LV_OPA_COVER);
            zvp_ui_set_hidden_if_changed(s_drw.ruler_def_dot, false);
            zvp_ui_set_pos_if_changed(s_drw.ruler_def_dot, tx - 2, 33);
            def_dot_shown = true;
        } else if (is_major) {
            zvp_ui_set_bg_color_if_changed(tk, ZVP_COLOR_WHITE);
            zvp_ui_set_bg_opa_if_changed(tk, 221);
        } else {
            zvp_ui_set_bg_color_if_changed(tk, ZVP_COLOR_TEXT_SUB_B1);
            zvp_ui_set_bg_opa_if_changed(tk, 136);
        }
    }
    while (used < ZVP_DRW_RULER_MAX_TICKS) {
        zvp_ui_set_hidden_if_changed(s_drw.ruler_ticks[used++], true);
    }
    if (!def_dot_shown) {
        zvp_ui_set_hidden_if_changed(s_drw.ruler_def_dot, true);
    }
}

void zvp_ui_lut_trigger_preview_slot(zvp_runtime_t *rt, uint32_t sel, bool flush_now, const char *src)
{
    if (!rt || sel >= rt->lut.num_slots) return;
    int rc = 0;
#if ZVP_FEAT_PALETTE
    if (!zvp_palette_is_neutral(&rt->palette)) {
        uint32_t prev_sel = rt->lut.active_sel;
        rt->lut.active_sel = sel;
        zvp_palette_mark_dirty(&rt->palette);
        rc = zvp_runtime_sync_palette(zvp_monotonic_ms(), true);
        if (rc != 0) {
            rt->lut.active_sel = prev_sel;
        } else {
            rt->lut.cfg_dirty = true;
            if (flush_now) {
                (void)zvp_lut_flush_pending_cfg(&rt->lut);
            }
        }
    } else {
        rc = zvp_lut_select_slot(&rt->lut, sel, flush_now, true);
    }
#else
    rc = zvp_lut_select_slot(&rt->lut, sel, flush_now, true);
#endif
    if (rc == 0 && sel > 0u) {
        rt->lut_last_nonzero_sel = sel;
    }
    rt->lut_cfg_dirty_ms = (rc == 0 && !flush_now) ? zvp_monotonic_ms() : 0u;
    zvp_logf("[lut] ui preview slot=%u (%s) rc=%d hook=%d view=%d flush=%d src=%s",
             (unsigned)sel, rt->lut.look_names[sel], rc,
             rt->lut.hook_installed ? 1 : 0, rt->lut.last_preview.rc,
             flush_now ? 1 : 0, src ? src : "?");
    zvp_ui_sync_overlay(&rt->ui);
}

static void close_drawer(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    zvp_input_set_lut_drawer_open(&rt->input, false);
    s_drw.top_expanded = false;
    s_drw.peeking = false;
    (void)zvp_lut_flush_pending_cfg(&rt->lut);
    rt->lut_cfg_dirty_ms = 0u;
    if (rt->lvgl.initialized && rt->lvgl.indev_touch) {
        lv_indev_reset(rt->lvgl.indev_touch, NULL);
    }
    zvp_logf("[lut] drawer close src=%s", src ? src : "?");
    zvp_ui_sync_overlay(&rt->ui);
}

static void toggle_cur_favorite(zvp_runtime_t *rt, uint32_t slot, const char *src)
{
    if (!rt || slot == 0u || slot >= rt->lut.num_slots) return;
    bool fav = false;
    int rc = zvp_lut_toggle_favorite(&rt->lut, slot, &fav);
    zvp_logf("[lut] fav toggle(%s) slot=%u -> fav=%d rc=%d",
             src ? src : "?", (unsigned)slot, fav ? 1 : 0, rc);
    if (s_drw.cat == ZVP_LUT_CAT_FAV) {
        rebuild_visible_rows(&rt->lut);
        if (!fav && s_drw.row_slots[0] == 0xFFu &&
            rt->ui.focused_obj && lv_obj_get_parent(rt->ui.focused_obj) == s_drw.list) {
            zvp_ui_set_focus_obj(&rt->ui, s_drw.btn_top_cat);
        }
    }
    zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
}

static void step_fine_param(zvp_runtime_t *rt, int delta, const char *src)
{
    if (!rt || rt->lut.active_sel == 0u || rt->lut.active_sel >= rt->lut.num_slots) return;
    if ((uint32_t)s_drw.fine_param >= ZVP_DRW_FINE_COUNT) {
        s_drw.fine_param = ZVP_LUT_PARAM_STRENGTH;
    }
    int rc = zvp_lut_adjust_param_step(&rt->lut, s_drw.fine_param, delta);
    rt->lut_cfg_dirty_ms = zvp_monotonic_ms();
    rt->lut.cfg_dirty = true;
    zvp_logf("[lut] drawer fine step slot=%u p=%d d=%d rc=%d src=%s",
             (unsigned)rt->lut.active_sel, (int)s_drw.fine_param, delta, rc, src ? src : "?");
    zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
}

static void enter_sd_mode(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    uint32_t cnt = 0u;
    int rc = zvp_lut_scan_sd_bundles(&rt->lut, s_drw.sd_items, ZVP_LUT_SD_MAX_ITEMS, &cnt);
    s_drw.sd_count = (uint8_t)((cnt <= ZVP_LUT_SD_MAX_ITEMS) ? cnt : ZVP_LUT_SD_MAX_ITEMS);
    s_drw.sd_has_card_files = false;
    for (uint32_t i = 0u; i < s_drw.sd_count; i++) {
        if (!s_drw.sd_items[i].is_embedded) {
            s_drw.sd_has_card_files = true;
            break;
        }
    }
    s_drw.sd_mode = true;
    s_drw.top_expanded = true;
    s_drw.ruler_open = false;
    zvp_logf("[lut] drawer SD mode src=%s rc=%d cnt=%u", src ? src : "?", rc, (unsigned)s_drw.sd_count);
    zvp_ui_sync_overlay(&rt->ui);
    if (sd_visible_rows() > 0u && s_drw.row_btns[0]) {
        zvp_ui_set_focus_obj(&rt->ui, s_drw.row_btns[0]);
        zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
    }
}

static void activate_sd_row(zvp_runtime_t *rt, uint32_t row_idx, const char *src)
{
    if (!rt) return;
    if (!s_drw.sd_has_card_files && row_idx == 0u) {
        enter_sd_mode(rt, "rescan");
        return;
    }
    uint32_t item_idx = s_drw.sd_has_card_files ? row_idx : (row_idx - 1u);
    if (item_idx >= s_drw.sd_count) return;
    const zvp_lut_sd_item_t *it = &s_drw.sd_items[item_idx];
    int rc = zvp_lut_hot_import_item(&rt->lut, it);
    zvp_logf("[lut] drawer hot import (%s) src=%s -> rc=%d", it->name, src ? src : "?", rc);
    if (rc == 0) {
        s_drw.sd_mode = false;
        if (rt->lut.active_sel > 0u) {
            s_drw.cat = lut_slot_category(&rt->lut, rt->lut.active_sel);
            if (s_drw.cat >= 1u) s_drw.last_brand_cat = s_drw.cat;
        }
        zvp_ui_overlay_lut_drawer_on_open(&rt->ui, rt);
    }
    zvp_ui_sync_overlay(&rt->ui);
}

static void set_top_expanded(zvp_runtime_t *rt, bool expanded, lv_obj_t *focus_after)
{
    s_drw.top_expanded = expanded;
    zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
    if (focus_after) {
        zvp_ui_set_focus_obj(&rt->ui, focus_after);
    }
}

static void on_backdrop_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt && rt->input.lut_drawer_open && !s_drw.peeking) {
        close_drawer(rt, "touch_backdrop");
    }
}

static void on_top_fav_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    s_drw.sd_mode = false;
    s_drw.cat = ZVP_LUT_CAT_FAV;
    s_drw.top_expanded = true;
    s_drw.ruler_open = false;
    rebuild_visible_rows(&rt->lut);
    zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
    int ar = find_row_for_slot(rt->lut.active_sel);
    if (ar >= 0 && s_drw.row_btns[ar]) {
        zvp_ui_set_focus_obj(&rt->ui, s_drw.row_btns[ar]);
        lv_obj_scroll_to_view(s_drw.row_btns[ar], LV_ANIM_OFF);
    } else if (s_drw.visible_count > 0u && s_drw.row_slots[0] != 0xFFu && s_drw.row_btns[0]) {
        zvp_ui_set_focus_obj(&rt->ui, s_drw.row_btns[0]);
    } else {
        zvp_ui_set_focus_obj(&rt->ui, s_drw.btn_top_fav);
    }
    zvp_ui_sync_overlay(&rt->ui);
}

static void on_top_cat_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    lv_obj_t *f = NULL;
    if (s_drw.sd_mode) {
        f = s_drw.btn_top_sd;
    } else if (s_drw.cat == ZVP_LUT_CAT_FAV) {
        f = s_drw.btn_top_fav;
    } else {
        uint32_t idx = (s_drw.cat >= 1u && s_drw.cat <= ZVP_DRW_BRAND_COUNT)
                           ? (uint32_t)(s_drw.cat - 1u)
                           : ((s_drw.last_brand_cat >= 1u && s_drw.last_brand_cat <= ZVP_DRW_BRAND_COUNT)
                                  ? (uint32_t)(s_drw.last_brand_cat - 1u)
                                  : 0u);
        f = s_drw.btn_top_brands[idx];
    }
    set_top_expanded(rt, true, f);
}

static void on_top_brand_clicked(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    uint32_t cid = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (cid < 1u || cid > ZVP_DRW_BRAND_COUNT) return;
    s_drw.sd_mode = false;
    s_drw.cat = (uint8_t)cid;
    s_drw.last_brand_cat = (uint8_t)cid;
    s_drw.top_expanded = true;
    s_drw.ruler_open = false;
    rebuild_visible_rows(&rt->lut);
    zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
    int ar = find_row_for_slot(rt->lut.active_sel);
    if (ar >= 0 && s_drw.row_btns[ar]) {
        zvp_ui_set_focus_obj(&rt->ui, s_drw.row_btns[ar]);
        lv_obj_scroll_to_view(s_drw.row_btns[ar], LV_ANIM_OFF);
        zvp_ui_sync_overlay(&rt->ui);
        return;
    }
    if (s_drw.visible_count > 0u && s_drw.row_btns[0]) {
        zvp_ui_set_focus_obj(&rt->ui, s_drw.row_btns[0]);
        uint32_t slot = s_drw.row_slots[0];
        if (slot > 0u && slot != 0xFFu && slot < rt->lut.num_slots) {
            zvp_ui_lut_trigger_preview_slot(rt, slot, false, "touch_top_brand");
            return;
        }
    }
    zvp_ui_sync_overlay(&rt->ui);
}

static void on_top_sd_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    enter_sd_mode(rt, "touch_top_sd");
}

static void on_off_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    s_drw.sd_mode = false;
    s_drw.ruler_open = false;
    zvp_ui_set_focus_obj(&rt->ui, s_drw.btn_off);
    zvp_ui_lut_trigger_preview_slot(rt, 0u, true, "drawer_off");
}

static void on_row_clicked(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    uint32_t row_idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (s_drw.sd_mode) {
        if (row_idx < sd_visible_rows()) {
            zvp_ui_set_focus_obj(&rt->ui, s_drw.row_btns[row_idx]);
            activate_sd_row(rt, row_idx, "touch_sd");
        }
        return;
    }
    if (row_idx >= s_drw.visible_count) return;
    uint32_t sel = s_drw.row_slots[row_idx];
    if (sel == 0u || sel == 0xFFu || sel >= rt->lut.num_slots) return;
    zvp_ui_set_focus_obj(&rt->ui, s_drw.row_btns[row_idx]);
    zvp_ui_lut_trigger_preview_slot(rt, sel, true, "drawer_row");
}

static void on_fav_float_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || s_drw.sd_mode || rt->lut.active_sel == 0u) return;
    toggle_cur_favorite(rt, rt->lut.active_sel, "touch_fav_float");
}

static void on_fine_tile_clicked(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || s_drw.sd_mode || rt->lut.active_sel == 0u) return;
    uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= ZVP_DRW_FINE_COUNT) return;

    if ((uint32_t)s_drw.fine_param == idx && rt->ui.focused_obj == s_drw.fine_btns[idx]) {
        s_drw.ruler_open = !s_drw.ruler_open;
    } else {
        s_drw.fine_param = (zvp_lut_param_t)idx;
        s_drw.ruler_open = true;
    }
    zvp_ui_set_focus_obj(&rt->ui, s_drw.fine_btns[idx]);
    zvp_ui_sync_overlay(&rt->ui);
}

static void on_single_reset_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || rt->lut.active_sel == 0u || rt->lut.active_sel >= rt->lut.num_slots) return;
    int def_v = param_default_bound_val(&rt->lut, rt->lut.active_sel, s_drw.fine_param);
    (void)zvp_lut_set_param_value(&rt->lut, s_drw.fine_param, def_v);
    rt->lut_cfg_dirty_ms = zvp_monotonic_ms();
    rt->lut.cfg_dirty = true;
    zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
}

static void on_group_reset_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || rt->lut.active_sel == 0u || rt->lut.active_sel >= rt->lut.num_slots) return;
    if (!zvp_lut_slot_is_modified(&rt->lut, rt->lut.active_sel)) return;
    (void)zvp_lut_reset_current_adjust(&rt->lut, true);
    rt->lut_cfg_dirty_ms = 0u;
    if (s_drw.fine_btns[s_drw.fine_param]) {
        zvp_ui_set_focus_obj(&rt->ui, s_drw.fine_btns[s_drw.fine_param]);
    }
    zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
}

static void on_soft_seg_clicked(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || rt->lut.active_sel == 0u || rt->lut.active_sel >= rt->lut.num_slots) return;
    int lv = (int)(uintptr_t)lv_event_get_user_data(e);
    (void)zvp_lut_set_param_value(&rt->lut, ZVP_LUT_PARAM_SOFT, lv);
    rt->lut_cfg_dirty_ms = zvp_monotonic_ms();
    rt->lut.cfg_dirty = true;
    zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
}

static void apply_peeking_visibility(bool peeking)
{
    s_drw.peeking = peeking;
    set_obj_hidden(s_drw.top_bar, peeking);
    set_obj_hidden(s_drw.left_panel, peeking);
    set_obj_hidden(s_drw.fine_dock, peeking);
    if (peeking) {
        set_obj_hidden(s_drw.btn_fav_float, true);
    }
}

enum {
    ZVP_DRW_RULER_PREVIEW_THROTTLE_MS = 80u,
};

static bool flush_drag_pending_preview(zvp_runtime_t *rt, uint64_t now_ms, bool force)
{
    if (!rt || !s_drw.drag_preview_pending) {
        return false;
    }
    if (!force && s_drw.drag_last_commit_ms != 0u && now_ms >= s_drw.drag_last_commit_ms &&
        (now_ms - s_drw.drag_last_commit_ms) < ZVP_DRW_RULER_PREVIEW_THROTTLE_MS) {
        return false;
    }
    bool committed = false;
    uint32_t sel = s_drw.drag_pending_sel;
    zvp_lut_param_t param = s_drw.drag_pending_param;
    int target = s_drw.drag_pending_val;
    s_drw.drag_preview_pending = false;

    if (sel > 0u && sel < rt->lut.num_slots && rt->lut.active_sel == sel) {
        int cur = 0, lo = 0, hi = 1, zero = 0;
        bool bipolar = false;
        if (zvp_lut_get_param_bounds(&rt->lut, param, &cur, &lo, &hi, &zero, &bipolar) == 0 &&
            (cur != target || force)) {
            (void)zvp_lut_set_param_value(&rt->lut, param, target);
            rt->lut_cfg_dirty_ms = now_ms;
            rt->lut.cfg_dirty = true;
            s_drw.drag_last_commit_ms = now_ms;
            committed = true;
        }
    }
    return committed;
}

static void on_ruler_track_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || !s_drw.ruler_track || s_drw.sd_mode ||
        rt->lut.active_sel == 0u || rt->lut.active_sel >= rt->lut.num_slots) {
        return;
    }

    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt = {0, 0};
    lv_area_t area = {0, 0, 0, 0};
    if (indev) {
        lv_indev_get_point(indev, &pt);
    }
    lv_obj_get_coords(s_drw.ruler_track, &area);
    int16_t local_x = (int16_t)(pt.x - area.x1);

    if (code == LV_EVENT_PRESSED) {
        int cur = 0, lo = 0, hi = 1, zero = 0;
        bool bipolar = false;
        if (zvp_lut_get_param_bounds(&rt->lut, s_drw.fine_param, &cur, &lo, &hi, &zero, &bipolar) != 0) {
            return;
        }
        int total_steps = hi - lo;
        s_drw.drag_active = true;
        s_drw.drag_moved = false;
        s_drw.drag_preview_pending = false;
        s_drw.drag_start_x = local_x;
        s_drw.drag_start_val = cur;
        s_drw.drag_px_per_step = (total_steps <= 12) ? 22 : 15;
        return;
    }

    if (code == LV_EVENT_PRESSING && s_drw.drag_active) {
        int dx = (int)local_x - (int)s_drw.drag_start_x;
        if (!s_drw.drag_moved && (dx >= ZVP_DRW_RULER_PEEK_DX || dx <= -ZVP_DRW_RULER_PEEK_DX)) {
            s_drw.drag_moved = true;
            if (!s_drw.peeking) {
                apply_peeking_visibility(true);
            }
        }
        if (s_drw.drag_moved) {
            uint64_t now_ms = zvp_monotonic_ms();
            int diff = (int)s_drw.drag_start_x - (int)local_x; /* 物理滚轮：左滑增、右滑减 */
            int half = s_drw.drag_px_per_step / 2;
            int delta_steps = (diff >= 0) ? ((diff + half) / s_drw.drag_px_per_step)
                                          : ((diff - half) / s_drw.drag_px_per_step);
            int cur = 0, lo = 0, hi = 1, zero = 0;
            bool bipolar = false;
            if (zvp_lut_get_param_bounds(&rt->lut, s_drw.fine_param, &cur, &lo, &hi, &zero, &bipolar) == 0) {
                int target = s_drw.drag_start_val + delta_steps;
                if (target < lo) target = lo;
                if (target > hi) target = hi;
                int shown_cur = (s_drw.drag_preview_pending &&
                                 s_drw.drag_pending_sel == rt->lut.active_sel &&
                                 s_drw.drag_pending_param == s_drw.fine_param)
                                    ? s_drw.drag_pending_val
                                    : cur;
                if (target != shown_cur) {
                    s_drw.drag_preview_pending = true;
                    s_drw.drag_pending_val = target;
                    s_drw.drag_pending_param = s_drw.fine_param;
                    s_drw.drag_pending_sel = rt->lut.active_sel;
                    (void)flush_drag_pending_preview(rt, now_ms, false);
                    update_ruler_visual(rt);
                } else if (s_drw.drag_preview_pending) {
                    (void)flush_drag_pending_preview(rt, now_ms, false);
                }
            }
        }
        return;
    }

    if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && s_drw.drag_active) {
        bool moved = s_drw.drag_moved;
        s_drw.drag_active = false;
        s_drw.drag_moved = false;
        if (s_drw.drag_preview_pending) {
            (void)flush_drag_pending_preview(rt, zvp_monotonic_ms(), true);
        }
        if (s_drw.peeking) {
            apply_peeking_visibility(false);
            zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
        } else if (!moved && code == LV_EVENT_RELEASED) {
            int step = (local_x < ZVP_DRW_RULER_CENTER_X) ? -1 : 1;
            step_fine_param(rt, step, (step < 0) ? "ruler_tap_dec" : "ruler_tap_inc");
        }
    }
}

void zvp_ui_overlay_lut_drawer_build(zvp_ui_t *ui, lv_obj_t *scr)
{
    (void)ui;
    memset(&s_drw, 0, sizeof(s_drw));
    s_drw.cat = ZVP_LUT_CAT_SONY;
    s_drw.last_brand_cat = ZVP_LUT_CAT_SONY;
    s_drw.cache_top_expanded = -1;

    /* 0. 空白取景关闭遮罩层 (放在最底层，点击空白关抽屉且防 AF 穿透) */
    s_drw.backdrop = lv_obj_create(scr);
    lv_obj_remove_style_all(s_drw.backdrop);
    lv_obj_set_pos(s_drw.backdrop, 0, 0);
    lv_obj_set_size(s_drw.backdrop, ZVP_SCREEN_WIDTH, ZVP_SCREEN_HEIGHT);
    lv_obj_set_style_bg_opa(s_drw.backdrop, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_drw.backdrop, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_drw.backdrop, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_drw.backdrop, on_backdrop_clicked, LV_EVENT_CLICKED, NULL);

    /* 1. 顶部无框分类栏 (收起 108x56 / 展开 640x56, B1 opa=68) */
    s_drw.top_bar = lv_obj_create(scr);
    lv_obj_remove_style_all(s_drw.top_bar);
    lv_obj_set_pos(s_drw.top_bar, 0, 0);
    lv_obj_set_size(s_drw.top_bar, 108, 56);
    lv_obj_set_style_bg_color(s_drw.top_bar, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(s_drw.top_bar, ZVP_OPA_HUD_LIGHT, 0);
    lv_obj_set_style_border_color(s_drw.top_bar, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_border_width(s_drw.top_bar, 1, 0);
    lv_obj_set_style_border_opa(s_drw.top_bar, ZVP_OPA_DIVIDER, 0);
    lv_obj_set_style_border_side(s_drw.top_bar, LV_BORDER_SIDE_BOTTOM | LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_flex_flow(s_drw.top_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(s_drw.top_bar, 0, 0);
    lv_obj_clear_flag(s_drw.top_bar, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    s_drw.btn_top_fav = make_top_brand_btn(s_drw.top_bar, "\xee\x80\x8a", &zvp_font_lut_top_icons,
                                           on_top_fav_clicked, NULL, &s_drw.ind_top_fav);
    lv_obj_set_width(s_drw.btn_top_fav, 64);
    lv_obj_set_pos(s_drw.ind_top_fav, 10, 53);
    lv_obj_set_size(s_drw.ind_top_fav, 44, 2);
    lv_obj_add_flag(s_drw.btn_top_fav, LV_OBJ_FLAG_HIDDEN);

    s_drw.btn_top_cat = make_top_brand_btn(s_drw.top_bar, ZVP_TR("索尼 >", "Sony >", "Sony >", "Sony >", "Sony >", "Sony >", "索尼 >"),
                                           &zvp_font_zh20, on_top_cat_clicked, NULL, &s_drw.ind_top_cat);
    lv_obj_set_width(s_drw.btn_top_cat, 107);
    s_drw.lbl_top_cat = lv_obj_get_child(s_drw.btn_top_cat, 0);
    lv_label_set_long_mode(s_drw.lbl_top_cat, LV_LABEL_LONG_CLIP);
    lv_obj_set_pos(s_drw.ind_top_cat, 6, 53);
    lv_obj_set_size(s_drw.ind_top_cat, 95, 2);

    static const char *const k_brand_names[ZVP_DRW_BRAND_COUNT] = {
        ZVP_TR("索尼", "Sony", "Sony", "Sony", "Sony", "Sony", "索尼"),
        ZVP_TR("富士", "Fuji", "Fuji", "Fuji", "Fuji", "Fuji", "富士"),
        ZVP_TR("理光", "Ricoh", "Ricoh", "Ricoh", "Ricoh", "Ricoh", "理光"),
        ZVP_TR("松下", "Lumix", "Lumix", "Lumix", "Lumix", "Lumix", "松下"),
        ZVP_TR("哈徕", "Hs/Lc", "Hs/Lc", "Hs/Lc", "Hs/Lc", "Hs/Lc", "哈徠"),
        ZVP_TR("电影", "Cine", "Phim", "シネ", "หนัง", "Cine", "電影"),
        ZVP_TR("其他", "Other", "Khác", "他", "อื่น", "Lain", "其他"),
    };
    for (int i = 0; i < ZVP_DRW_BRAND_COUNT; i++) {
        lv_obj_t *b = make_top_brand_btn(s_drw.top_bar, k_brand_names[i], &zvp_font_zh20,
                                         on_top_brand_clicked, (void *)(uintptr_t)(i + 1),
                                         &s_drw.ind_top_brands[i]);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_pos(s_drw.ind_top_brands[i], 10, 53);
        lv_obj_set_size(s_drw.ind_top_brands[i], 50, 2);
        lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
        s_drw.btn_top_brands[i] = b;
    }

    s_drw.btn_top_sd = make_top_brand_btn(s_drw.top_bar, "\xee\x80\x89", &zvp_font_lut_top_icons,
                                          on_top_sd_clicked, NULL, &s_drw.ind_top_sd);
    lv_obj_set_width(s_drw.btn_top_sd, 64);
    lv_obj_set_pos(s_drw.ind_top_sd, 10, 53);
    lv_obj_set_size(s_drw.ind_top_sd, 44, 2);
    lv_obj_add_flag(s_drw.btn_top_sd, LV_OBJ_FLAG_HIDDEN);

    /* 2. 左侧无框滤镜栏 (0, 56, 108, 372, B1 opa=68) */
    s_drw.left_panel = lv_obj_create(scr);
    lv_obj_remove_style_all(s_drw.left_panel);
    lv_obj_set_pos(s_drw.left_panel, 0, 56);
    lv_obj_set_size(s_drw.left_panel, 108, 372);
    lv_obj_set_style_bg_color(s_drw.left_panel, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(s_drw.left_panel, ZVP_OPA_HUD_LIGHT, 0);
    lv_obj_set_style_border_color(s_drw.left_panel, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_border_width(s_drw.left_panel, 1, 0);
    lv_obj_set_style_border_opa(s_drw.left_panel, ZVP_OPA_DIVIDER, 0);
    lv_obj_set_style_border_side(s_drw.left_panel, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_clear_flag(s_drw.left_panel, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    s_drw.list = lv_obj_create(s_drw.left_panel);
    lv_obj_remove_style_all(s_drw.list);
    lv_obj_set_pos(s_drw.list, 0, 0);
    lv_obj_set_size(s_drw.list, 107, 322);
    lv_obj_set_flex_flow(s_drw.list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_drw.list, 0, 0);
    lv_obj_set_style_bg_opa(s_drw.list, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_drw.list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_drw.list, LV_DIR_VER);
    lv_obj_clear_flag(s_drw.list, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_set_scrollbar_mode(s_drw.list, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_width(s_drw.list, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(s_drw.list, ZVP_COLOR_WHITE, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(s_drw.list, 136, LV_PART_SCROLLBAR);

    for (uint32_t i = 0u; i < ZVP_LUT_NUM_SLOTS; i++) {
        lv_obj_t *row = lv_button_create(s_drw.list);
        zvp_ui_style_frameless_item(row);
        lv_obj_set_size(row, 107, 46);
        lv_obj_add_event_cb(row, on_row_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        s_drw.row_inds[i] = make_amber_bar(row, 0, 4, 3, 38);

        lv_obj_t *ln = zvp_ui_make_label(row, "LUT", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB_B1);
        lv_obj_add_flag(ln, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_set_pos(ln, 7, 12);
        lv_obj_set_width(ln, 76);
        lv_label_set_long_mode(ln, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_anim_duration(ln, 3200, 0);
        s_drw.row_names[i] = ln;

        lv_obj_t *lf = zvp_ui_make_label(row, "\xee\x80\x8a", &zvp_font_lut_icons, ZVP_COLOR_FOCUS_AMBER);
        lv_obj_add_flag(lf, LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(lf, 83, 12);
        s_drw.row_favs[i] = lf;

        lv_obj_t *lb = zvp_ui_make_label(row, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB_B1);
        lv_obj_add_flag(lb, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_set_pos(lb, 82, 12);
        lv_obj_set_width(lb, 22);
        lv_obj_set_style_text_align(lb, LV_TEXT_ALIGN_RIGHT, 0);
        s_drw.row_badges[i] = lb;

        s_drw.row_mod_dots[i] = make_amber_bar(row, 98, 5, 4, 4);

        s_drw.row_btns[i] = row;
    }

    /* 左底独占动作键 [⊘ 原厂] (107x50, y=322..372 -> 屏 y=378..428) */
    s_drw.btn_off = lv_button_create(s_drw.left_panel);
    zvp_ui_style_frameless_item(s_drw.btn_off);
    lv_obj_set_pos(s_drw.btn_off, 0, 322);
    lv_obj_set_size(s_drw.btn_off, 107, 50);
    lv_obj_set_style_border_color(s_drw.btn_off, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_border_width(s_drw.btn_off, 1, 0);
    lv_obj_set_style_border_opa(s_drw.btn_off, ZVP_OPA_DIVIDER, 0);
    lv_obj_set_style_border_side(s_drw.btn_off, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_flex_flow(s_drw.btn_off, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_drw.btn_off, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_drw.btn_off, 5, 0);
    lv_obj_add_event_cb(s_drw.btn_off, on_off_clicked, LV_EVENT_CLICKED, NULL);
    s_drw.lbl_off_ico = zvp_ui_make_label(s_drw.btn_off, "\xee\x80\x88", &zvp_font_lut_top_icons, ZVP_COLOR_TEXT_SUB_B1);
    s_drw.lbl_off_txt = zvp_ui_make_label(s_drw.btn_off, ZVP_TR("原厂", "Off", "Gốc", "OFF", "ปิด", "Asli", "原廠"), &zvp_font_zh20, ZVP_COLOR_TEXT_SUB_B1);
    s_drw.ind_off = make_amber_bar(s_drw.btn_off, 6, 47, 95, 2);

    /* 3. 微调收起态右下极轻 [★ 收藏] 浮键 (540, 338, 100, 40, B1 opa=68) */
    s_drw.btn_fav_float = lv_button_create(scr);
    zvp_ui_style_frameless_item(s_drw.btn_fav_float);
    lv_obj_set_pos(s_drw.btn_fav_float, 540, 338);
    lv_obj_set_size(s_drw.btn_fav_float, 100, 40);
    lv_obj_set_style_bg_color(s_drw.btn_fav_float, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(s_drw.btn_fav_float, ZVP_OPA_HUD_LIGHT, 0);
    lv_obj_set_style_border_color(s_drw.btn_fav_float, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_border_width(s_drw.btn_fav_float, 1, 0);
    lv_obj_set_style_border_opa(s_drw.btn_fav_float, ZVP_OPA_DIVIDER, 0);
    lv_obj_set_style_border_side(s_drw.btn_fav_float, LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_flex_flow(s_drw.btn_fav_float, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_drw.btn_fav_float, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_drw.btn_fav_float, 6, 0);
    lv_obj_add_event_cb(s_drw.btn_fav_float, on_fav_float_clicked, LV_EVENT_CLICKED, NULL);
    s_drw.lbl_fav_ico = zvp_ui_make_label(s_drw.btn_fav_float, "\xee\x80\x8a", &zvp_font_lut_top_icons, ZVP_COLOR_TEXT_SUB_B1);
    s_drw.lbl_fav_txt = zvp_ui_make_label(s_drw.btn_fav_float, ZVP_TR("收藏", "Fav", "Lưu", "お気に入り", "โปรด", "Fav", "收藏"), &zvp_font_zh20, ZVP_COLOR_TEXT_SUB_B1);

    /* 4. 展开横向刻度拨盘条 (108, 338, 532, 40, B1 opa=119; 132 + 300 + 100) */
    s_drw.ruler_bar = lv_obj_create(scr);
    lv_obj_remove_style_all(s_drw.ruler_bar);
    lv_obj_set_pos(s_drw.ruler_bar, 108, 338);
    lv_obj_set_size(s_drw.ruler_bar, 532, 40);
    lv_obj_set_style_bg_color(s_drw.ruler_bar, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(s_drw.ruler_bar, ZVP_OPA_HUD_DOCK, 0);
    lv_obj_set_style_border_color(s_drw.ruler_bar, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_border_width(s_drw.ruler_bar, 1, 0);
    lv_obj_set_style_border_opa(s_drw.ruler_bar, ZVP_OPA_DIVIDER, 0);
    lv_obj_set_style_border_side(s_drw.ruler_bar, LV_BORDER_SIDE_TOP, 0);
    lv_obj_clear_flag(s_drw.ruler_bar, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    s_drw.btn_single_rst = lv_button_create(s_drw.ruler_bar);
    zvp_ui_style_frameless_item(s_drw.btn_single_rst);
    lv_obj_set_pos(s_drw.btn_single_rst, 0, 1);
    lv_obj_set_size(s_drw.btn_single_rst, 132, 39);
    lv_obj_set_style_border_color(s_drw.btn_single_rst, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_border_width(s_drw.btn_single_rst, 1, 0);
    lv_obj_set_style_border_opa(s_drw.btn_single_rst, ZVP_OPA_DIVIDER, 0);
    lv_obj_set_style_border_side(s_drw.btn_single_rst, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_add_event_cb(s_drw.btn_single_rst, on_single_reset_clicked, LV_EVENT_CLICKED, NULL);
    s_drw.lbl_ruler_name = zvp_ui_make_label(s_drw.btn_single_rst, ZVP_TR("强度", "Str", "Mức", "強さ", "แรง", "Kuat", "強度"), &zvp_font_zh20, ZVP_COLOR_TEXT_SUB_B1);
    lv_obj_set_pos(s_drw.lbl_ruler_name, 8, 7);
    s_drw.lbl_ruler_val = zvp_ui_make_label(s_drw.btn_single_rst, "100", &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(s_drw.lbl_ruler_val, 64, 7);
    lv_obj_set_width(s_drw.lbl_ruler_val, 60);
    lv_obj_set_style_text_align(s_drw.lbl_ruler_val, LV_TEXT_ALIGN_RIGHT, 0);

    s_drw.ruler_track = lv_obj_create(s_drw.ruler_bar);
    lv_obj_remove_style_all(s_drw.ruler_track);
    lv_obj_set_pos(s_drw.ruler_track, 132, 1);
    lv_obj_set_size(s_drw.ruler_track, ZVP_DRW_RULER_W, 39);
    lv_obj_add_flag(s_drw.ruler_track, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_clear_flag(s_drw.ruler_track, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_drw.ruler_track, on_ruler_track_event, LV_EVENT_ALL, NULL);

    for (uint32_t i = 0u; i < ZVP_DRW_RULER_MAX_TICKS; i++) {
        lv_obj_t *tk = lv_obj_create(s_drw.ruler_track);
        lv_obj_remove_style_all(tk);
        lv_obj_set_style_bg_color(tk, ZVP_COLOR_TEXT_SUB_B1, 0);
        lv_obj_set_style_bg_opa(tk, 136, 0);
        lv_obj_clear_flag(tk, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(tk, LV_OBJ_FLAG_HIDDEN);
        s_drw.ruler_ticks[i] = tk;
    }
    s_drw.ruler_def_dot = make_amber_bar(s_drw.ruler_track, ZVP_DRW_RULER_CENTER_X - 2, 33, 4, 4);

    s_drw.ruler_ptr = lv_obj_create(s_drw.ruler_track);
    lv_obj_remove_style_all(s_drw.ruler_ptr);
    lv_obj_set_pos(s_drw.ruler_ptr, ZVP_DRW_RULER_CENTER_X - 1, 4);
    lv_obj_set_size(s_drw.ruler_ptr, 3, 31);
    lv_obj_set_style_bg_color(s_drw.ruler_ptr, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_bg_opa(s_drw.ruler_ptr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_drw.ruler_ptr, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    /* 黑柔三段直选区 */
    s_drw.soft_box = lv_obj_create(s_drw.ruler_bar);
    lv_obj_remove_style_all(s_drw.soft_box);
    lv_obj_set_pos(s_drw.soft_box, 132, 1);
    lv_obj_set_size(s_drw.soft_box, ZVP_DRW_RULER_W, 39);
    lv_obj_set_flex_flow(s_drw.soft_box, LV_FLEX_FLOW_ROW);
    lv_obj_clear_flag(s_drw.soft_box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    static const char *const k_soft_labels[3] = {
        ZVP_TR("原生", "Orig", "Gốc", "標準", "เดิม", "Asli", "原生"),
        ZVP_TR("柔边", "Soft", "Mềm", "ソフト", "นุ่ม", "Lembut", "柔邊"),
        ZVP_TR("黑柔", "Mist", "Sương", "ミスト", "มิสต์", "Kabut", "黑柔"),
    };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *sb = lv_button_create(s_drw.soft_box);
        zvp_ui_style_frameless_item(sb);
        lv_obj_set_height(sb, 39);
        lv_obj_set_flex_grow(sb, 1);
        lv_obj_add_event_cb(sb, on_soft_seg_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_t *sl = zvp_ui_make_label(sb, k_soft_labels[i], &zvp_font_zh20, ZVP_COLOR_TEXT_SUB_B1);
        lv_obj_center(sl);
        s_drw.soft_inds[i] = make_amber_bar(sb, 12, 37, 76, 2);
        s_drw.soft_btns[i] = sb;
    }
    lv_obj_add_flag(s_drw.soft_box, LV_OBJ_FLAG_HIDDEN);

    /* 整组重置键 (100x39, 左边界对齐 x=540 与 [★ 收藏] 同宽) */
    s_drw.btn_group_rst = lv_button_create(s_drw.ruler_bar);
    zvp_ui_style_frameless_item(s_drw.btn_group_rst);
    lv_obj_set_pos(s_drw.btn_group_rst, 432, 1);
    lv_obj_set_size(s_drw.btn_group_rst, 100, 39);
    lv_obj_set_style_border_color(s_drw.btn_group_rst, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_border_width(s_drw.btn_group_rst, 1, 0);
    lv_obj_set_style_border_opa(s_drw.btn_group_rst, ZVP_OPA_DIVIDER, 0);
    lv_obj_set_style_border_side(s_drw.btn_group_rst, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_flex_flow(s_drw.btn_group_rst, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_drw.btn_group_rst, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_drw.btn_group_rst, 6, 0);
    lv_obj_add_event_cb(s_drw.btn_group_rst, on_group_reset_clicked, LV_EVENT_CLICKED, NULL);
    s_drw.lbl_group_rst_ico = zvp_ui_make_label(s_drw.btn_group_rst, "\xee\x80\x87", &zvp_font_lut_icons, ZVP_COLOR_TEXT_DIS);
    s_drw.lbl_group_rst_txt = zvp_ui_make_label(s_drw.btn_group_rst, ZVP_TR("重置", "Reset", "Đặt", "リセット", "รีเซ็ต", "Reset", "重置"), &zvp_font_zh20, ZVP_COLOR_TEXT_DIS);

    /* 5. 底栏 9 图标无框条 (108, 378, 532, 50, B1 opa=119; 9*56 + gap 2 = 520 居中) */
    s_drw.fine_dock = lv_obj_create(scr);
    lv_obj_remove_style_all(s_drw.fine_dock);
    lv_obj_set_pos(s_drw.fine_dock, 108, 378);
    lv_obj_set_size(s_drw.fine_dock, 532, 50);
    lv_obj_set_style_bg_color(s_drw.fine_dock, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(s_drw.fine_dock, ZVP_OPA_HUD_DOCK, 0);
    lv_obj_set_style_border_color(s_drw.fine_dock, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_border_width(s_drw.fine_dock, 1, 0);
    lv_obj_set_style_border_opa(s_drw.fine_dock, ZVP_OPA_DIVIDER, 0);
    lv_obj_set_style_border_side(s_drw.fine_dock, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_flex_flow(s_drw.fine_dock, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_drw.fine_dock, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_drw.fine_dock, 2, 0);
    lv_obj_clear_flag(s_drw.fine_dock, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    static const char *const k_param_icons[ZVP_DRW_FINE_COUNT] = {
        "\xee\x80\x80", /* 强度 */
        "\xee\x80\x81", /* 对比 */
        "\xee\x80\x82", /* 高光 */
        "\xee\x80\x83", /* 阴影 */
        "\xee\x80\x84", /* 褪色 */
        "\xee\x80\x85", /* 饱和 */
        "\xee\x80\x86", /* 锐度 */
        "\xee\x80\x88", /* 颗粒 */
        "\xee\x80\x89", /* 黑柔 */
    };
    for (uint32_t i = 0u; i < ZVP_DRW_FINE_COUNT; i++) {
        lv_obj_t *tile = lv_button_create(s_drw.fine_dock);
        zvp_ui_style_frameless_item(tile);
        lv_obj_set_size(tile, 56, 49);
        lv_obj_add_event_cb(tile, on_fine_tile_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        s_drw.fine_dots[i] = make_amber_bar(tile, 47, 4, 4, 4);
        s_drw.fine_inds[i] = make_amber_bar(tile, 6, 47, 44, 2);

        lv_obj_t *li = zvp_ui_make_label(tile, k_param_icons[i], &zvp_font_lut_icons, ZVP_COLOR_TEXT_SUB_B1);
        lv_obj_set_pos(li, 18, 4);
        s_drw.fine_icos[i] = li;

        lv_obj_t *lv = zvp_ui_make_label(tile, "0", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB_B1);
        lv_obj_set_pos(lv, 2, 26);
        lv_obj_set_width(lv, 52);
        lv_label_set_long_mode(lv, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_align(lv, LV_TEXT_ALIGN_CENTER, 0);

        s_drw.fine_vals[i] = lv;
        s_drw.fine_btns[i] = tile;
    }

    zvp_ui_overlay_lut_drawer_sync(ui, zvp_runtime_get(), false);
}

void zvp_ui_overlay_lut_drawer_on_open(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    if (!ui || !rt) return;
    s_drw.sd_mode = false;
    /* 打开抽屉即展开顶部品牌分类栏，方便一眼切换与顶部拨盘选品牌联动 */
    s_drw.top_expanded = true;
    s_drw.ruler_open = false;
    s_drw.peeking = false;
    if (rt->lut.active_sel > 0u && rt->lut.active_sel < rt->lut.num_slots) {
        if (!(s_drw.cat == ZVP_LUT_CAT_FAV && zvp_lut_is_favorite(&rt->lut, rt->lut.active_sel))) {
            s_drw.cat = lut_slot_category(&rt->lut, rt->lut.active_sel);
            s_drw.last_brand_cat = s_drw.cat;
        }
        rebuild_visible_rows(&rt->lut);
        zvp_ui_overlay_lut_drawer_refresh(ui, rt);
        int row = find_row_for_slot(rt->lut.active_sel);
        if (row >= 0 && s_drw.row_btns[row]) {
            zvp_ui_set_focus_obj(ui, s_drw.row_btns[row]);
            lv_obj_scroll_to_view(s_drw.row_btns[row], LV_ANIM_OFF);
            return;
        }
    } else if (s_drw.cat == ZVP_LUT_CAT_FAV && zvp_lut_favorite_count(&rt->lut) == 0u) {
        s_drw.cat = ZVP_LUT_CAT_SONY;
        s_drw.last_brand_cat = ZVP_LUT_CAT_SONY;
    }
    rebuild_visible_rows(&rt->lut);
    zvp_ui_overlay_lut_drawer_refresh(ui, rt);
    if (s_drw.btn_off) {
        zvp_ui_set_focus_obj(ui, s_drw.btn_off);
    }
}

void zvp_ui_overlay_lut_drawer_refresh(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    if (!ui || !rt || !s_drw.top_bar) return;

    uint32_t nslots = (rt->lut.num_slots > 0u && rt->lut.num_slots <= ZVP_LUT_NUM_SLOTS)
                          ? rt->lut.num_slots
                          : 1u;
    uint32_t cur_sel = (rt->lut.active_sel < nslots) ? rt->lut.active_sel : 0u;

    /* 1. 顶栏更新 (收起 108x56 单键 btn_top_cat / 展开 640x56 九键，仅变更时刷新布局) */
    int8_t exp_flag = s_drw.top_expanded ? 1 : 0;
    if (s_drw.cache_top_expanded != exp_flag) {
        s_drw.cache_top_expanded = exp_flag;
        zvp_ui_set_size_if_changed(s_drw.top_bar, s_drw.top_expanded ? 640 : 108, 56);
        lv_obj_set_style_border_side(s_drw.top_bar,
                                     s_drw.top_expanded ? LV_BORDER_SIDE_BOTTOM
                                                        : (LV_BORDER_SIDE_BOTTOM | LV_BORDER_SIDE_RIGHT),
                                     0);
        lv_obj_update_layout(s_drw.top_bar);
    }

    bool fav_sel = (!s_drw.sd_mode && s_drw.cat == ZVP_LUT_CAT_FAV);
    bool brand_or_sd = s_drw.sd_mode || (cur_sel > 0u && !fav_sel);
    bool cat_active = fav_sel || brand_or_sd;

    set_obj_hidden(s_drw.btn_top_fav, !s_drw.top_expanded);
    set_item_selected(s_drw.btn_top_fav, s_drw.ind_top_fav, lv_obj_get_child(s_drw.btn_top_fav, 0),
                      fav_sel, ZVP_COLOR_FOCUS_AMBER, ZVP_COLOR_TEXT_SUB_B1);

    set_obj_hidden(s_drw.btn_top_cat, s_drw.top_expanded);
    for (int i = 0; i < ZVP_DRW_BRAND_COUNT; i++) {
        set_obj_hidden(s_drw.btn_top_brands[i], !s_drw.top_expanded);
        bool b_sel = !s_drw.sd_mode && (s_drw.cat == (uint8_t)(i + 1));
        set_item_selected(s_drw.btn_top_brands[i], s_drw.ind_top_brands[i],
                          lv_obj_get_child(s_drw.btn_top_brands[i], 0),
                          b_sel, ZVP_COLOR_WHITE, ZVP_COLOR_TEXT_SUB_B1);
    }
    set_obj_hidden(s_drw.btn_top_sd, !s_drw.top_expanded);
    set_item_selected(s_drw.btn_top_sd, s_drw.ind_top_sd, lv_obj_get_child(s_drw.btn_top_sd, 0),
                      s_drw.sd_mode, ZVP_COLOR_WHITE, ZVP_COLOR_TEXT_SUB_B1);

    if (!s_drw.top_expanded) {
        static const char *const k_brand_arrows[ZVP_DRW_BRAND_COUNT] = {
            ZVP_TR("索尼 >", "Sony >", "Sony >", "Sony >", "Sony >", "Sony >", "索尼 >"),
            ZVP_TR("富士 >", "Fuji >", "Fuji >", "Fuji >", "Fuji >", "Fuji >", "富士 >"),
            ZVP_TR("理光 >", "Ricoh >", "Ricoh >", "Ricoh >", "Ricoh >", "Ricoh >", "理光 >"),
            ZVP_TR("松下 >", "Lumix >", "Lumix >", "Lumix >", "Lumix >", "Lumix >", "松下 >"),
            ZVP_TR("哈徕 >", "Hs/Lc >", "Hs/Lc >", "Hs/Lc >", "Hs/Lc >", "Hs/Lc >", "哈徠 >"),
            ZVP_TR("电影 >", "Cine >", "Phim >", "シネ >", "หนัง >", "Cine >", "電影 >"),
            ZVP_TR("其他 >", "Other >", "Khác >", "他 >", "อื่น >", "Lain >", "其他 >"),
        };
        uint8_t b_idx = (s_drw.cat >= 1u && s_drw.cat <= ZVP_DRW_BRAND_COUNT)
                            ? (uint8_t)(s_drw.cat - 1u)
                            : ((s_drw.last_brand_cat >= 1u && s_drw.last_brand_cat <= ZVP_DRW_BRAND_COUNT)
                                   ? (uint8_t)(s_drw.last_brand_cat - 1u)
                                   : 0u);
        const char *cat_txt = s_drw.sd_mode
                                  ? "SD >"
                                  : (fav_sel ? ZVP_TR("收藏 >", "Fav >", "Lưu >", "お気に入り >", "โปรด >", "Fav >", "收藏 >") : k_brand_arrows[b_idx]);
        zvp_ui_set_label_if_changed(s_drw.lbl_top_cat, cat_txt);
        set_item_selected(s_drw.btn_top_cat, s_drw.ind_top_cat, s_drw.lbl_top_cat,
                          cat_active, fav_sel ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE,
                          ZVP_COLOR_TEXT_SUB_B1);
    }

    /* 2. 左侧列表与左底 [⊘ 原厂] */
    if (s_drw.sd_mode) {
        uint32_t sd_vis = sd_visible_rows();
        for (uint32_t r = 0u; r < ZVP_LUT_NUM_SLOTS; r++) {
            lv_obj_t *row = s_drw.row_btns[r];
            if (!row) continue;
            if (r >= sd_vis) {
                set_obj_hidden(row, true);
                continue;
            }
            set_obj_hidden(row, false);
            char row_buf[80], badge_buf[16];
            bool is_cur = false;
            if (!s_drw.sd_has_card_files && r == 0u) {
                snprintf(row_buf, sizeof(row_buf), "%s", ZVP_TR("无SD包", "No SD", "Thiếu thẻ", "SDなし", "ไม่มี SD", "No SD", "無SD包"));
                snprintf(badge_buf, sizeof(badge_buf), "%s", ZVP_TR("重扫", "Scan", "Quét", "再スキャン", "สแกน", "Pindai", "重掃"));
            } else {
                uint32_t idx = s_drw.sd_has_card_files ? r : (r - 1u);
                const zvp_lut_sd_item_t *it = &s_drw.sd_items[idx];
                snprintf(row_buf, sizeof(row_buf), "%s", it->name);
                if (!it->is_embedded) {
                    size_t nlen = strlen(row_buf);
                    if (nlen > 7u &&
                        (strcmp(row_buf + nlen - 7u, ".zplook") == 0 ||
                         strcmp(row_buf + nlen - 7u, ".ZPLOOK") == 0)) {
                        row_buf[nlen - 7u] = '\0';
                    }
                }
                snprintf(badge_buf, sizeof(badge_buf), "%u", (unsigned)it->look_count);
                is_cur = it->is_current;
            }
            zvp_ui_set_label_if_changed(s_drw.row_names[r], row_buf);
            zvp_ui_set_label_if_changed(s_drw.row_badges[r], badge_buf);
            set_obj_hidden(s_drw.row_badges[r], false);
            set_obj_hidden(s_drw.row_favs[r], true);
            set_obj_hidden(s_drw.row_mod_dots[r], true);
            set_item_selected(row, s_drw.row_inds[r], s_drw.row_names[r],
                              is_cur, ZVP_COLOR_WHITE, ZVP_COLOR_TEXT_SUB_B1);
        }
    } else {
        rebuild_visible_rows(&rt->lut);
        for (uint32_t r = 0u; r < ZVP_LUT_NUM_SLOTS; r++) {
            lv_obj_t *row = s_drw.row_btns[r];
            if (!row) continue;
            if (r >= s_drw.visible_count) {
                set_obj_hidden(row, true);
                continue;
            }
            set_obj_hidden(row, false);
            uint32_t slot = s_drw.row_slots[r];
            if (slot == 0xFFu) {
                zvp_ui_set_label_if_changed(s_drw.row_names[r], ZVP_TR("暂无收藏", "No Favs", "Trống", "登録なし", "ว่าง", "Kosong", "暫無收藏"));
                zvp_ui_set_label_if_changed(s_drw.row_badges[r], "");
                set_obj_hidden(s_drw.row_badges[r], true);
                set_obj_hidden(s_drw.row_favs[r], true);
                set_obj_hidden(s_drw.row_mod_dots[r], true);
                set_item_selected(row, s_drw.row_inds[r], s_drw.row_names[r],
                                  false, ZVP_COLOR_WHITE, ZVP_COLOR_TEXT_SUB_B1);
                continue;
            }
            const char *name = (slot < nslots)
                                   ? (rt->lut.look_short_names[slot][0]
                                          ? rt->lut.look_short_names[slot]
                                          : zvp_lut_short_display_name(rt->lut.look_ids[slot], rt->lut.look_names[slot]))
                                   : "LUT";
            zvp_ui_set_label_if_changed(s_drw.row_names[r], name);

            bool is_active = (slot > 0u && slot == cur_sel);
            bool is_fav = zvp_lut_is_favorite(&rt->lut, slot);
            bool is_mod = zvp_lut_slot_is_modified(&rt->lut, slot);
            int32_t nw = is_fav ? 76 : 92;
            if (lv_obj_get_style_width(s_drw.row_names[r], 0) != nw) {
                lv_obj_set_width(s_drw.row_names[r], nw);
            }
            lv_label_long_mode_t wm = (is_active || ui->focused_obj == row) ? LV_LABEL_LONG_SCROLL : LV_LABEL_LONG_CLIP;
            if (lv_label_get_long_mode(s_drw.row_names[r]) != wm) {
                lv_label_set_long_mode(s_drw.row_names[r], wm);
            }
            set_obj_hidden(s_drw.row_favs[r], !is_fav);
            zvp_ui_set_text_color_if_changed(s_drw.row_favs[r],
                                             is_active ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB_B1);
            zvp_ui_set_label_if_changed(s_drw.row_badges[r], "");
            set_obj_hidden(s_drw.row_badges[r], true);
            set_obj_hidden(s_drw.row_mod_dots[r], !is_mod);
            set_item_selected(row, s_drw.row_inds[r], s_drw.row_names[r],
                              is_active, ZVP_COLOR_WHITE, ZVP_COLOR_TEXT_SUB_B1);
        }
    }

    /* 切换分类/SD时复位滚动并保证当前焦点可见 */
    {
        static uint8_t s_prev_cat = 0xFFu;
        static uint8_t s_prev_sd = 0xFFu;
        static uint32_t s_prev_vis = 0xFFFFFFFFu;
        uint8_t cur_sd = s_drw.sd_mode ? 1u : 0u;
        uint32_t cur_vis = s_drw.sd_mode ? sd_visible_rows() : s_drw.visible_count;
        if (s_prev_sd != cur_sd || (!s_drw.sd_mode && s_prev_cat != s_drw.cat) || s_prev_vis != cur_vis) {
            s_prev_sd = cur_sd;
            s_prev_cat = s_drw.cat;
            s_prev_vis = cur_vis;
            lv_obj_update_layout(s_drw.list);
            lv_obj_scroll_to_y(s_drw.list, 0, LV_ANIM_OFF);
            if (ui->focused_obj && lv_obj_get_parent(ui->focused_obj) == s_drw.list &&
                !lv_obj_has_flag(ui->focused_obj, LV_OBJ_FLAG_HIDDEN)) {
                lv_obj_scroll_to_view(ui->focused_obj, LV_ANIM_OFF);
            }
        }
    }

    bool off_sel = (!s_drw.sd_mode && cur_sel == 0u);
    set_item_selected(s_drw.btn_off, s_drw.ind_off, s_drw.lbl_off_txt,
                      off_sel, ZVP_COLOR_WHITE, ZVP_COLOR_TEXT_SUB_B1);
    zvp_ui_set_text_color_if_changed(s_drw.lbl_off_ico,
                                     off_sel ? ZVP_COLOR_WHITE : ZVP_COLOR_TEXT_SUB_B1);

    /* 3. [★ 收藏] 浮键与微调底栏/刻度条互斥刷新 */
    bool show_fine = (!s_drw.sd_mode && cur_sel > 0u);
    bool show_fav_float = show_fine && !s_drw.ruler_open && !s_drw.peeking;
    set_obj_hidden(s_drw.btn_fav_float, !show_fav_float);
    if (show_fav_float) {
        bool is_fav = zvp_lut_is_favorite(&rt->lut, cur_sel);
        zvp_ui_set_label_if_changed(s_drw.lbl_fav_txt,
                                    is_fav ? ZVP_TR("已藏", "Saved", "Đã lưu", "登録済", "บันทึกแล้ว", "Tersmpn", "已藏")
                                           : ZVP_TR("收藏", "Fav", "Lưu", "お気に入り", "โปรด", "Fav", "收藏"));
        lv_color_t fc = is_fav ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB_B1;
        zvp_ui_set_text_color_if_changed(s_drw.lbl_fav_ico, fc);
        zvp_ui_set_text_color_if_changed(s_drw.lbl_fav_txt, fc);
    }

    set_obj_hidden(s_drw.fine_dock, !show_fine || s_drw.peeking);
    set_obj_hidden(s_drw.ruler_bar, !show_fine || !s_drw.ruler_open);

    if (show_fine) {
        for (uint32_t i = 0u; i < ZVP_DRW_FINE_COUNT; i++) {
            char nbuf[16];
            format_param_dock_text(&rt->lut, cur_sel, (zvp_lut_param_t)i, nbuf, sizeof(nbuf));
            zvp_ui_set_label_if_changed(s_drw.fine_vals[i], nbuf);

            bool sel_i = ((uint32_t)s_drw.fine_param == i);
            set_item_selected(s_drw.fine_btns[i], s_drw.fine_inds[i], s_drw.fine_vals[i],
                              sel_i, ZVP_COLOR_WHITE, ZVP_COLOR_TEXT_SUB_B1);
            if (s_drw.fine_icos[i]) {
                zvp_ui_set_text_color_if_changed(s_drw.fine_icos[i],
                                                 sel_i ? ZVP_COLOR_WHITE : ZVP_COLOR_TEXT_SUB_B1);
            }

            int cur_v = 0, lo = 0, hi = 0, zero = 0;
            bool bp = false;
            bool mod_i = false;
            if (zvp_lut_get_param_bounds(&rt->lut, (zvp_lut_param_t)i, &cur_v, &lo, &hi, &zero, &bp) == 0) {
                mod_i = (cur_v != param_default_bound_val(&rt->lut, cur_sel, (zvp_lut_param_t)i));
            }
            set_obj_hidden(s_drw.fine_dots[i], !mod_i);
        }
        update_ruler_visual(rt);
    }
}

void zvp_ui_overlay_lut_drawer_sync(zvp_ui_t *ui, zvp_runtime_t *rt, bool open)
{
    if (!ui || !rt || !s_drw.top_bar) return;

    if (!open) {
        if (s_drw.drag_preview_pending) {
            (void)flush_drag_pending_preview(rt, zvp_monotonic_ms(), true);
        }
        s_drw.top_expanded = false;
        s_drw.ruler_open = false;
        s_drw.peeking = false;
        s_drw.drag_active = false;
        s_drw.drag_preview_pending = false;
        zvp_input_set_lut_ruler_active(&rt->input, false);
        set_obj_hidden(s_drw.backdrop, true);
        set_obj_hidden(s_drw.top_bar, true);
        set_obj_hidden(s_drw.left_panel, true);
        set_obj_hidden(s_drw.btn_fav_float, true);
        set_obj_hidden(s_drw.fine_dock, true);
        set_obj_hidden(s_drw.ruler_bar, true);
        return;
    }

    bool show_fine = (!s_drw.sd_mode && rt->lut.active_sel > 0u && rt->lut.active_sel < rt->lut.num_slots);
    zvp_input_set_lut_ruler_active(&rt->input, show_fine && s_drw.ruler_open);

    set_obj_hidden(s_drw.backdrop, false);
    set_obj_hidden(s_drw.top_bar, s_drw.peeking);
    set_obj_hidden(s_drw.left_panel, s_drw.peeking);
    zvp_ui_overlay_lut_drawer_refresh(ui, rt);
}

static void focus_list_row_from_edge(zvp_ui_t *ui, zvp_runtime_t *rt,
                                     uint32_t row_idx, uint32_t vis,
                                     lv_obj_t *fallback_obj, const char *src)
{
    if (vis == 0u || row_idx >= vis || !s_drw.row_btns[row_idx]) {
        if (fallback_obj) {
            zvp_ui_set_focus_obj(ui, fallback_obj);
        }
        zvp_ui_sync_overlay(ui);
        return;
    }
    zvp_ui_set_focus_obj(ui, s_drw.row_btns[row_idx]);
    lv_obj_scroll_to_view(s_drw.row_btns[row_idx], LV_ANIM_OFF);
    if (!s_drw.sd_mode) {
        uint32_t slot = s_drw.row_slots[row_idx];
        if (slot > 0u && slot != 0xFFu && slot < rt->lut.num_slots) {
            zvp_ui_lut_trigger_preview_slot(rt, slot, false, src);
            return;
        }
    }
    zvp_ui_sync_overlay(ui);
}

/* 顶部拨盘切换品牌分类（自动跳过空收藏和无滤镜分类），若新品牌含当前滤镜则直接定位，否则预览首款 */
static void drawer_step_brand(zvp_ui_t *ui, zvp_runtime_t *rt, int delta)
{
    if (!ui || !rt) return;
    uint8_t cats[ZVP_DRW_BRAND_COUNT + 1];
    int cnt = 0;
    if (zvp_lut_favorite_count(&rt->lut) > 0u) {
        cats[cnt++] = ZVP_LUT_CAT_FAV;
    }
    for (int i = 1; i <= ZVP_DRW_BRAND_COUNT; i++) {
        if (brand_has_looks(&rt->lut, (uint8_t)i)) {
            cats[cnt++] = (uint8_t)i;
        }
    }
    if (cnt == 0) {
        cats[cnt++] = ZVP_LUT_CAT_SONY;
    }
    int cur_i = 0;
    for (int i = 0; i < cnt; i++) {
        if (!s_drw.sd_mode && cats[i] == s_drw.cat) {
            cur_i = i;
            break;
        }
    }
    int nxt = (cur_i + delta) % cnt;
    if (nxt < 0) nxt += cnt;
    s_drw.sd_mode = false;
    s_drw.top_expanded = true;
    s_drw.ruler_open = false;
    s_drw.cat = cats[nxt];
    if (s_drw.cat >= 1u && s_drw.cat <= ZVP_DRW_BRAND_COUNT) {
        s_drw.last_brand_cat = s_drw.cat;
    }
    rebuild_visible_rows(&rt->lut);
    zvp_ui_overlay_lut_drawer_refresh(ui, rt);
    int ar = find_row_for_slot(rt->lut.active_sel);
    if (ar >= 0 && s_drw.row_btns[ar]) {
        zvp_ui_set_focus_obj(ui, s_drw.row_btns[ar]);
        lv_obj_scroll_to_view(s_drw.row_btns[ar], LV_ANIM_OFF);
        zvp_ui_sync_overlay(ui);
        return;
    }
    focus_list_row_from_edge(ui, rt, 0u, s_drw.visible_count, s_drw.btn_off, "drawer_dial_brand");
}

bool zvp_ui_overlay_lut_drawer_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    if (!ui || !rt || !rt->input.lut_drawer_open) {
        return false;
    }
    lv_obj_t *cur = ui->focused_obj;
    rebuild_visible_rows(&rt->lut);
    uint32_t vis = s_drw.sd_mode ? sd_visible_rows() : s_drw.visible_count;
    bool show_fine = (!s_drw.sd_mode && rt->lut.active_sel > 0u && rt->lut.active_sel < rt->lut.num_slots);
    bool dial_is_wheel = (__atomic_load_n(&rt->input.last_dial_is_wheel, __ATOMIC_ACQUIRE) != 0u);

    /* 1. 顶部收起态：统一合并单键 btn_top_cat */
    if (!s_drw.top_expanded && (cur == s_drw.btn_top_cat || cur == s_drw.btn_top_fav)) {
        if (act_mask & ZVP_ACT_NAV_LEFT) {
            close_drawer(rt, "key_top_cat_left");
        } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_NAV_ENTER)) {
            on_top_cat_clicked(NULL);
        } else if (act_mask & ZVP_ACT_NAV_DOWN) {
            focus_list_row_from_edge(ui, rt, 0u, vis, s_drw.btn_off, "drawer_top_down");
        }
        return true;
    }

    /* 1B. 顶部横向品牌抽屉展开态（左右/双拨盘环绕切栏，左键不误关抽屉；过 SD 不抢焦点，按 OK/下键才进入 SD 扫描） */
    if (s_drw.top_expanded) {
        enum { k_exp_cnt = ZVP_DRW_BRAND_COUNT + 2 };
        lv_obj_t *exp_btns[k_exp_cnt];
        exp_btns[0] = s_drw.btn_top_fav;
        for (int i = 0; i < ZVP_DRW_BRAND_COUNT; i++) exp_btns[1 + i] = s_drw.btn_top_brands[i];
        exp_btns[ZVP_DRW_BRAND_COUNT + 1] = s_drw.btn_top_sd;
        for (int e = 0; e < k_exp_cnt; e++) {
            if (cur != exp_btns[e]) continue;
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
                int prev = (e + k_exp_cnt - 1) % k_exp_cnt;
                if (prev == 0) {
                    s_drw.sd_mode = false;
                    s_drw.cat = ZVP_LUT_CAT_FAV;
                } else if (prev <= ZVP_DRW_BRAND_COUNT) {
                    s_drw.sd_mode = false;
                    s_drw.cat = (uint8_t)prev;
                    s_drw.last_brand_cat = (uint8_t)prev;
                }
                rebuild_visible_rows(&rt->lut);
                zvp_ui_set_focus_obj(ui, exp_btns[prev]);
                zvp_ui_overlay_lut_drawer_refresh(ui, rt);
            } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
                int next = (e + 1) % k_exp_cnt;
                if (next == 0) {
                    s_drw.sd_mode = false;
                    s_drw.cat = ZVP_LUT_CAT_FAV;
                } else if (next <= ZVP_DRW_BRAND_COUNT) {
                    s_drw.sd_mode = false;
                    s_drw.cat = (uint8_t)next;
                    s_drw.last_brand_cat = (uint8_t)next;
                }
                rebuild_visible_rows(&rt->lut);
                zvp_ui_set_focus_obj(ui, exp_btns[next]);
                zvp_ui_overlay_lut_drawer_refresh(ui, rt);
            } else if (act_mask & ZVP_ACT_NAV_ENTER) {
                if (e == 0) {
                    on_top_fav_clicked(NULL);
                } else if (e <= ZVP_DRW_BRAND_COUNT) {
                    /* 选定品牌后保留顶栏展开，焦点落入当前滤镜（若在栏内）或该品牌首条滤镜 */
                    s_drw.sd_mode = false;
                    s_drw.cat = (uint8_t)e;
                    s_drw.last_brand_cat = (uint8_t)e;
                    s_drw.top_expanded = true;
                    rebuild_visible_rows(&rt->lut);
                    zvp_ui_overlay_lut_drawer_refresh(ui, rt);
                    int ar = find_row_for_slot(rt->lut.active_sel);
                    if (ar >= 0 && s_drw.row_btns[ar]) {
                        zvp_ui_set_focus_obj(ui, s_drw.row_btns[ar]);
                        lv_obj_scroll_to_view(s_drw.row_btns[ar], LV_ANIM_OFF);
                        zvp_ui_sync_overlay(ui);
                    } else {
                        focus_list_row_from_edge(ui, rt, 0u, s_drw.visible_count, exp_btns[e], "drawer_brand_enter");
                    }
                } else {
                    enter_sd_mode(rt, "key_sd_enter");
                }
            } else if (act_mask & ZVP_ACT_NAV_DOWN) {
                if (e == ZVP_DRW_BRAND_COUNT + 1 && !s_drw.sd_mode) {
                    enter_sd_mode(rt, "key_sd_down");
                    return true;
                }
                uint32_t cur_vis = s_drw.sd_mode ? sd_visible_rows() : s_drw.visible_count;
                focus_list_row_from_edge(ui, rt, 0u, cur_vis, s_drw.btn_off, "drawer_exp_down");
            }
            return true;
        }
    }

    /* 2. 左侧滤镜列表：顶部拨盘切换品牌，控制波轮切换当前品牌下不同滤镜 */
    for (uint32_t r = 0u; r < vis; r++) {
        if (cur != s_drw.row_btns[r]) continue;
        if (act_mask & ZVP_ACT_NAV_LEFT) {
            close_drawer(rt, "key_row_left");
            return true;
        }
        if (s_drw.sd_mode) {
            if (act_mask & ZVP_ACT_NAV_UP) {
                zvp_ui_set_focus_obj(ui, (r == 0u) ? (s_drw.top_expanded ? s_drw.btn_top_sd : s_drw.btn_top_cat) : s_drw.row_btns[r - 1u]);
            } else if (act_mask & ZVP_ACT_DIAL_PREV) {
                if (!dial_is_wheel) {
                    drawer_step_brand(ui, rt, -1);
                    return true;
                }
                zvp_ui_set_focus_obj(ui, s_drw.row_btns[(r + vis - 1u) % vis]);
            } else if (act_mask & ZVP_ACT_NAV_DOWN) {
                zvp_ui_set_focus_obj(ui, (r + 1u < vis) ? s_drw.row_btns[r + 1u] : s_drw.btn_off);
            } else if (act_mask & ZVP_ACT_DIAL_NEXT) {
                if (!dial_is_wheel) {
                    drawer_step_brand(ui, rt, 1);
                    return true;
                }
                zvp_ui_set_focus_obj(ui, s_drw.row_btns[(r + 1u) % vis]);
            } else if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) {
                activate_sd_row(rt, r, "key_sd_row");
                return true;
            }
            zvp_ui_overlay_lut_drawer_refresh(ui, rt);
            return true;
        }
        if (s_drw.row_slots[r] == 0xFFu) {
            lv_obj_t *top_f = s_drw.btn_top_cat;
            if (s_drw.top_expanded) {
                top_f = (s_drw.cat == ZVP_LUT_CAT_FAV) ? s_drw.btn_top_fav
                        : (s_drw.cat >= 1u && s_drw.cat <= ZVP_DRW_BRAND_COUNT)
                            ? s_drw.btn_top_brands[s_drw.cat - 1u]
                            : s_drw.btn_top_fav;
            }
            if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, top_f);
            else if (act_mask & ZVP_ACT_NAV_DOWN) zvp_ui_set_focus_obj(ui, s_drw.btn_off);
            else if (act_mask & ZVP_ACT_DIAL_PREV && !dial_is_wheel) drawer_step_brand(ui, rt, -1);
            else if (act_mask & ZVP_ACT_DIAL_NEXT && !dial_is_wheel) drawer_step_brand(ui, rt, 1);
            return true;
        }
        if (act_mask & ZVP_ACT_NAV_UP) {
            if (r == 0u) {
                lv_obj_t *top_f = s_drw.btn_top_cat;
                if (s_drw.top_expanded) {
                    top_f = (s_drw.cat == ZVP_LUT_CAT_FAV) ? s_drw.btn_top_fav
                            : (s_drw.cat >= 1u && s_drw.cat <= ZVP_DRW_BRAND_COUNT)
                                ? s_drw.btn_top_brands[s_drw.cat - 1u]
                                : s_drw.btn_top_cat;
                }
                zvp_ui_set_focus_obj(ui, top_f);
            } else {
                zvp_ui_set_focus_obj(ui, s_drw.row_btns[r - 1u]);
                lv_obj_scroll_to_view(s_drw.row_btns[r - 1u], LV_ANIM_OFF);
                zvp_ui_lut_trigger_preview_slot(rt, s_drw.row_slots[r - 1u], false, "drawer_up");
            }
        } else if (act_mask & ZVP_ACT_DIAL_PREV) {
            if (!dial_is_wheel) {
                drawer_step_brand(ui, rt, -1);
            } else {
                uint32_t prev = (r + vis - 1u) % vis;
                zvp_ui_set_focus_obj(ui, s_drw.row_btns[prev]);
                lv_obj_scroll_to_view(s_drw.row_btns[prev], LV_ANIM_OFF);
                zvp_ui_lut_trigger_preview_slot(rt, s_drw.row_slots[prev], false, "drawer_dial_prev");
            }
        } else if (act_mask & ZVP_ACT_NAV_DOWN) {
            if (r + 1u < vis) {
                zvp_ui_set_focus_obj(ui, s_drw.row_btns[r + 1u]);
                lv_obj_scroll_to_view(s_drw.row_btns[r + 1u], LV_ANIM_OFF);
                zvp_ui_lut_trigger_preview_slot(rt, s_drw.row_slots[r + 1u], false, "drawer_down");
            } else {
                zvp_ui_set_focus_obj(ui, s_drw.btn_off);
            }
        } else if (act_mask & ZVP_ACT_DIAL_NEXT) {
            if (!dial_is_wheel) {
                drawer_step_brand(ui, rt, 1);
            } else {
                uint32_t next = (r + 1u) % vis;
                zvp_ui_set_focus_obj(ui, s_drw.row_btns[next]);
                lv_obj_scroll_to_view(s_drw.row_btns[next], LV_ANIM_OFF);
                zvp_ui_lut_trigger_preview_slot(rt, s_drw.row_slots[next], false, "drawer_dial_next");
            }
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            uint32_t slot = s_drw.row_slots[r];
            zvp_ui_lut_trigger_preview_slot(rt, slot, true, "drawer_ok_sel");
            close_drawer(rt, "drawer_ok_sel");
        } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
            if (rt->lut.active_sel != s_drw.row_slots[r]) {
                zvp_ui_lut_trigger_preview_slot(rt, s_drw.row_slots[r], true, "drawer_right_apply");
            }
            if (rt->lut.active_sel > 0u) {
                s_drw.ruler_open = true;
                if ((uint32_t)s_drw.fine_param >= ZVP_DRW_FINE_COUNT) {
                    s_drw.fine_param = ZVP_LUT_PARAM_STRENGTH;
                }
                zvp_ui_set_focus_obj(ui, s_drw.fine_btns[s_drw.fine_param]);
                zvp_ui_sync_overlay(ui);
            }
        }
        return true;
    }

    /* 3. 左底独占键 [⊘ 原厂] */
    if (cur == s_drw.btn_off) {
        lv_obj_t *top_fallback = s_drw.btn_top_cat;
        if (s_drw.top_expanded) {
            if (s_drw.sd_mode) top_fallback = s_drw.btn_top_sd;
            else if (s_drw.cat == ZVP_LUT_CAT_FAV) top_fallback = s_drw.btn_top_fav;
            else if (s_drw.cat >= 1u && s_drw.cat <= ZVP_DRW_BRAND_COUNT) top_fallback = s_drw.btn_top_brands[s_drw.cat - 1u];
            else top_fallback = s_drw.btn_top_fav;
        }
        if (act_mask & ZVP_ACT_NAV_LEFT) {
            close_drawer(rt, "key_off_left");
        } else if (act_mask & ZVP_ACT_NAV_UP) {
            focus_list_row_from_edge(ui, rt, (vis > 0u) ? (vis - 1u) : 0u, vis, top_fallback, "drawer_off_up");
        } else if (act_mask & ZVP_ACT_DIAL_PREV) {
            if (!dial_is_wheel) drawer_step_brand(ui, rt, -1);
            else focus_list_row_from_edge(ui, rt, (vis > 0u) ? (vis - 1u) : 0u, vis, top_fallback, "drawer_off_wheel_prev");
        } else if (act_mask & ZVP_ACT_DIAL_NEXT) {
            if (!dial_is_wheel) drawer_step_brand(ui, rt, 1);
            else focus_list_row_from_edge(ui, rt, 0u, vis, top_fallback, "drawer_off_wheel_next");
        } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
            if (show_fine) {
                s_drw.ruler_open = true;
                zvp_ui_set_focus_obj(ui, s_drw.fine_btns[s_drw.fine_param]);
                zvp_ui_sync_overlay(ui);
            }
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            on_off_clicked(NULL);
            close_drawer(rt, "drawer_ok_off");
        }
        return true;
    }

    /* 4. 底部 9 图标微调条与单点重置键（顶部拨盘切参数，控制波轮/上下键调数值，OK 保存收起刻度并回到滤镜列表） */
    if (show_fine) {
        if (cur == s_drw.btn_group_rst) {
            if (act_mask & ZVP_ACT_NAV_ENTER) {
                on_group_reset_clicked(NULL);
            } else if (act_mask & ZVP_ACT_NAV_LEFT) {
                s_drw.fine_param = (zvp_lut_param_t)(ZVP_DRW_FINE_COUNT - 1);
                zvp_ui_set_focus_obj(ui, s_drw.fine_btns[ZVP_DRW_FINE_COUNT - 1]);
                zvp_ui_overlay_lut_drawer_refresh(ui, rt);
            } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_NAV_UP | ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_PREV | ZVP_ACT_DIAL_NEXT)) {
                zvp_ui_set_focus_obj(ui, s_drw.fine_btns[s_drw.fine_param]);
            }
            return true;
        }
        for (int i = 0; i < ZVP_DRW_FINE_COUNT; i++) {
            if (cur != s_drw.fine_btns[i]) continue;
            if (act_mask & ZVP_ACT_NAV_LEFT) {
                if (i == 0) {
                    s_drw.ruler_open = false;
                    int row = find_row_for_slot(rt->lut.active_sel);
                    lv_obj_t *back = (row >= 0 && s_drw.row_btns[row]) ? s_drw.row_btns[row] : s_drw.btn_off;
                    zvp_ui_set_focus_obj(ui, back);
                    if (row >= 0 && s_drw.row_btns[row]) {
                        lv_obj_scroll_to_view(s_drw.row_btns[row], LV_ANIM_OFF);
                    }
                    zvp_ui_sync_overlay(ui);
                } else {
                    s_drw.fine_param = (zvp_lut_param_t)(i - 1);
                    zvp_ui_set_focus_obj(ui, s_drw.fine_btns[i - 1]);
                    zvp_ui_overlay_lut_drawer_refresh(ui, rt);
                }
            } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
                if (i < ZVP_DRW_FINE_COUNT - 1) {
                    s_drw.fine_param = (zvp_lut_param_t)(i + 1);
                    zvp_ui_set_focus_obj(ui, s_drw.fine_btns[i + 1]);
                    zvp_ui_overlay_lut_drawer_refresh(ui, rt);
                } else if (s_drw.ruler_open && zvp_lut_slot_is_modified(&rt->lut, rt->lut.active_sel)) {
                    zvp_ui_set_focus_obj(ui, s_drw.btn_group_rst);
                }
            } else if ((act_mask & ZVP_ACT_DIAL_NEXT) && !dial_is_wheel) {
                int nxt = (i + 1) % ZVP_DRW_FINE_COUNT;
                s_drw.fine_param = (zvp_lut_param_t)nxt;
                if (!s_drw.ruler_open) {
                    s_drw.ruler_open = true;
                    zvp_ui_sync_overlay(ui);
                }
                zvp_ui_set_focus_obj(ui, s_drw.fine_btns[nxt]);
                zvp_ui_overlay_lut_drawer_refresh(ui, rt);
            } else if ((act_mask & ZVP_ACT_DIAL_PREV) && !dial_is_wheel) {
                int prev = (i + ZVP_DRW_FINE_COUNT - 1) % ZVP_DRW_FINE_COUNT;
                s_drw.fine_param = (zvp_lut_param_t)prev;
                if (!s_drw.ruler_open) {
                    s_drw.ruler_open = true;
                    zvp_ui_sync_overlay(ui);
                }
                zvp_ui_set_focus_obj(ui, s_drw.fine_btns[prev]);
                zvp_ui_overlay_lut_drawer_refresh(ui, rt);
            } else if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_NEXT)) {
                s_drw.fine_param = (zvp_lut_param_t)i;
                if (!s_drw.ruler_open) {
                    s_drw.ruler_open = true;
                    zvp_ui_sync_overlay(ui);
                }
                step_fine_param(rt, 1, "key_fine_inc");
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_PREV)) {
                s_drw.fine_param = (zvp_lut_param_t)i;
                if (!s_drw.ruler_open) {
                    s_drw.ruler_open = true;
                    zvp_ui_sync_overlay(ui);
                }
                step_fine_param(rt, -1, "key_fine_dec");
            } else if (act_mask & ZVP_ACT_NAV_ENTER) {
                (void)zvp_lut_flush_pending_cfg(&rt->lut);
                rt->lut_cfg_dirty_ms = 0u;
                s_drw.ruler_open = false;
                int row = find_row_for_slot(rt->lut.active_sel);
                lv_obj_t *back = (row >= 0 && s_drw.row_btns[row]) ? s_drw.row_btns[row] : s_drw.btn_off;
                zvp_ui_set_focus_obj(ui, back);
                if (row >= 0 && s_drw.row_btns[row]) {
                    lv_obj_scroll_to_view(s_drw.row_btns[row], LV_ANIM_OFF);
                }
                zvp_ui_sync_overlay(ui);
            }
            return true;
        }
    }

    zvp_ui_overlay_lut_drawer_on_open(ui, rt);
    return true;
}

void zvp_ui_overlay_lut_drawer_tick(zvp_runtime_t *rt, uint64_t now_ms)
{
    if (!rt || !rt->input.lut_drawer_open || !s_drw.drag_preview_pending) {
        return;
    }
    (void)flush_drag_pending_preview(rt, now_ms, false);
}

void zvp_ui_overlay_lut_drawer_reset_state(void)
{
    s_drw.sd_mode = false;
    s_drw.top_expanded = false;
    s_drw.ruler_open = false;
    s_drw.peeking = false;
    s_drw.drag_active = false;
    s_drw.drag_preview_pending = false;
    s_drw.drag_last_commit_ms = 0u;
    s_drw.cache_top_expanded = -1;
    s_drw.ruler_cache_valid = false;
    s_drw.cat = ZVP_LUT_CAT_SONY;
    s_drw.last_brand_cat = ZVP_LUT_CAT_SONY;
    s_drw.fine_param = ZVP_LUT_PARAM_STRENGTH;
}
