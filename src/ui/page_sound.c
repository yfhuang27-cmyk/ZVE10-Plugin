#include "zvp_ui_internal.h"
#if ZVP_FEAT_FOCUS_BRACKET
#include "zvp_focus_bracket.h"
#endif

typedef enum {
    ZVP_TOOL_SUB_BENTO = 0,
#if ZVP_FEAT_FOCUS_BRACKET
    ZVP_TOOL_SUB_FB_CFG,
#endif
#if ZVP_FEAT_FILM_BRACKET
    ZVP_TOOL_SUB_FBRK_CFG,
#endif
#if ZVP_FEAT_DOUBLE_EXP
    ZVP_TOOL_SUB_DEXP_CFG,
#endif
#if ZVP_FEAT_FILE_SHARE
    ZVP_TOOL_SUB_SHARE,
#endif
} zvp_tool_sub_t;

#define ZVP_TOOL_TOP_COLS   3
#define ZVP_TOOL_CARD_W     196
#define ZVP_TOOL_CARD_H     176
#define ZVP_TOOL_CARD_GAP   10
#define ZVP_TOOL_TOP_Y      12
#define ZVP_TOOL_SND_Y      198
#define ZVP_TOOL_SND_H      164
#define ZVP_TOOL_SND_W_HALF 402
#define ZVP_TOOL_SHARE_W    196

typedef struct zvp_tools_ui_ctx {
    zvp_tool_sub_t submode;
    lv_obj_t      *bento_box;

    /* 上排 3 列紧凑工具卡：0=对焦包围 1=胶片包围 2=双重曝光 */
    lv_obj_t *top_primary[ZVP_TOOL_TOP_COLS];
    lv_obj_t *top_cfg[ZVP_TOOL_TOP_COLS];
    int       top_col_count;

#if ZVP_FEAT_FOCUS_BRACKET
    lv_obj_t *card_fb;
    lv_obj_t *badge_fb;
    lv_obj_t *lbl_fb_badge;
    lv_obj_t *lbl_fb_desc;
    lv_obj_t *btn_fb_start;
    lv_obj_t *lbl_fb_start;
    lv_obj_t *btn_fb_cfg;
    lv_obj_t *sub_fb;
#endif

#if ZVP_FEAT_FILM_BRACKET
    lv_obj_t *card_fbrk;
    lv_obj_t *badge_fbrk;
    lv_obj_t *lbl_fbrk_badge;
    lv_obj_t *lbl_fbrk_desc;
    lv_obj_t *btn_fbrk_arm;
    lv_obj_t *lbl_fbrk_arm;
    lv_obj_t *btn_fbrk_cfg;
    lv_obj_t *sub_fbrk;
#endif

#if ZVP_FEAT_DOUBLE_EXP
    lv_obj_t *card_dexp;
    lv_obj_t *badge_dexp;
    lv_obj_t *lbl_dexp_badge;
    lv_obj_t *lbl_dexp_desc;
    lv_obj_t *btn_dexp_arm;
    lv_obj_t *lbl_dexp_arm;
    lv_obj_t *btn_dexp_cfg;
    lv_obj_t *sub_dexp;
#endif

#if ZVP_FEAT_SOUND
    lv_obj_t *card_sound;
    lv_obj_t *btn_snd_enable;
    lv_obj_t *lbl_snd_enable;
    lv_obj_t *btn_mini_enable;
    lv_obj_t *lbl_mini_enable;
    lv_obj_t *btn_snd_prev;
    lv_obj_t *lbl_snd_name;
    lv_obj_t *btn_snd_next;
    lv_obj_t *btn_snd_test;
    lv_obj_t *lbl_snd_status;
#endif

#if ZVP_FEAT_FILE_SHARE
    lv_obj_t *card_share;
    lv_obj_t *badge_share;
    lv_obj_t *lbl_share_badge;
    lv_obj_t *lbl_share_desc;
    lv_obj_t *btn_share_open;
    lv_obj_t *lbl_share_open;
#endif
} zvp_tools_ui_ctx_t;

static zvp_tools_ui_ctx_t s_tools;

/* ============================================================================
 * 对外导出接口（供左上角快门音浮窗 overlay_mini_shutter.c 调用）
 * ========================================================================== */
#if ZVP_FEAT_SOUND

void zvp_ui_sound_trigger_step(int delta, const char *src)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (delta < 0) {
        zvp_sound_prev(&rt->sound);
    } else {
        zvp_sound_next(&rt->sound);
    }
    if (rt->shutter_sound_enabled) {
        (void)zvp_sound_prepare_current(&rt->sound);
    }
    zvp_runtime_save_prefs();
    zvp_logf("ui sound_step(%s) -> %s", src ? src : "?",
             rt->sound.selected_name[0] ? rt->sound.selected_name : "default");
    zvp_ui_refresh(&rt->ui);
}

void zvp_ui_sound_trigger_play(const char *src)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    bool ok = zvp_sound_play(&rt->sound, zvp_monotonic_ms());
    zvp_logf("ui sound_play(%s) -> ok=%d name=%s err=%d",
             src ? src : "?", ok ? 1 : 0,
             rt->sound.selected_name[0] ? rt->sound.selected_name : "default",
             (int)rt->sound.last_error);
    zvp_ui_refresh(&rt->ui);
}

static void trigger_shutter_sound_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    rt->shutter_sound_enabled = !rt->shutter_sound_enabled;
    if (rt->shutter_sound_enabled) {
        (void)zvp_sound_prepare_current(&rt->sound);
    }
    zvp_runtime_save_prefs();
    zvp_logf("ui shutter_sound -> %d src=%s", rt->shutter_sound_enabled ? 1 : 0, src ? src : "?");
    zvp_ui_refresh(&rt->ui);
}

static void trigger_mini_widget_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    rt->mini_widget_enabled = !rt->mini_widget_enabled;
    zvp_runtime_save_prefs();
    zvp_logf("ui mini_widget -> %d src=%s", rt->mini_widget_enabled ? 1 : 0, src ? src : "?");
    zvp_ui_refresh(&rt->ui);
}
#endif /* ZVP_FEAT_SOUND */

/* ============================================================================
 * 子页切换与点击回调
 * ========================================================================== */

static lv_obj_t *tools_first_focus(void)
{
    if (s_tools.top_primary[0]) return s_tools.top_primary[0];
#if ZVP_FEAT_SOUND
    return s_tools.btn_snd_enable;
#elif ZVP_FEAT_FILE_SHARE
    return s_tools.btn_share_open;
#else
    return NULL;
#endif
}

static void tools_enter_subpage(zvp_ui_t *ui, zvp_tool_sub_t sub)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    s_tools.submode = sub;
    bool in_sub = (sub != ZVP_TOOL_SUB_BENTO);
    if (s_tools.bento_box) {
        if (in_sub) lv_obj_add_flag(s_tools.bento_box, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(s_tools.bento_box, LV_OBJ_FLAG_HIDDEN);
    }
#if ZVP_FEAT_FOCUS_BRACKET
    if (s_tools.sub_fb) {
        if (sub == ZVP_TOOL_SUB_FB_CFG) lv_obj_clear_flag(s_tools.sub_fb, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_tools.sub_fb, LV_OBJ_FLAG_HIDDEN);
    }
#endif
#if ZVP_FEAT_FILM_BRACKET
    if (s_tools.sub_fbrk) {
        if (sub == ZVP_TOOL_SUB_FBRK_CFG) lv_obj_clear_flag(s_tools.sub_fbrk, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_tools.sub_fbrk, LV_OBJ_FLAG_HIDDEN);
    }
#endif
#if ZVP_FEAT_DOUBLE_EXP
    if (s_tools.sub_dexp) {
        if (sub == ZVP_TOOL_SUB_DEXP_CFG) lv_obj_clear_flag(s_tools.sub_dexp, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_tools.sub_dexp, LV_OBJ_FLAG_HIDDEN);
    }
#endif
#if ZVP_FEAT_FILE_SHARE
    zvp_ui_share_subpage_show(ui, rt, sub == ZVP_TOOL_SUB_SHARE);
#else
    (void)rt;
#endif
    zvp_ui_shell_set_submode(ui, in_sub);
    zvp_ui_refresh(ui);

    if (in_sub) {
        lv_obj_t *focus = NULL;
        switch (sub) {
#if ZVP_FEAT_FOCUS_BRACKET
        case ZVP_TOOL_SUB_FB_CFG:
            focus = zvp_ui_fb_subpage_initial_focus();
            break;
#endif
#if ZVP_FEAT_FILM_BRACKET
        case ZVP_TOOL_SUB_FBRK_CFG:
            focus = zvp_ui_fbrk_subpage_initial_focus();
            break;
#endif
#if ZVP_FEAT_DOUBLE_EXP
        case ZVP_TOOL_SUB_DEXP_CFG:
            focus = zvp_ui_dexp_subpage_initial_focus();
            break;
#endif
#if ZVP_FEAT_FILE_SHARE
        case ZVP_TOOL_SUB_SHARE:
            focus = zvp_ui_share_subpage_initial_focus();
            break;
#endif
        default:
            break;
        }
        if (focus) zvp_ui_set_focus_obj(ui, focus);
    } else {
        lv_obj_t *focus = tools_first_focus();
        if (focus) zvp_ui_set_focus_obj(ui, focus);
    }
}

#if ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET || ZVP_FEAT_DOUBLE_EXP || ZVP_FEAT_FILE_SHARE
#if ZVP_FEAT_FILE_SHARE
void zvp_ui_open_share_page(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    if (!ui || !ui->built || !rt) return;
    zvp_ui_switch_page(ui, ZVP_PAGE_TOOLS);
    tools_enter_subpage(ui, ZVP_TOOL_SUB_SHARE);
}
#endif

static void tools_exit_to_bento(zvp_ui_t *ui)
{
    zvp_tool_sub_t prev = s_tools.submode;
    tools_enter_subpage(ui, ZVP_TOOL_SUB_BENTO);
#if ZVP_FEAT_FILE_SHARE
    if (prev == ZVP_TOOL_SUB_SHARE && s_tools.btn_share_open) {
        zvp_ui_set_focus_obj(ui, s_tools.btn_share_open);
    }
#else
    (void)prev;
#endif
}
#endif

#if ZVP_FEAT_FILE_SHARE
static void on_share_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_ui_set_focus_obj(&rt->ui, s_tools.btn_share_open);
        tools_enter_subpage(&rt->ui, ZVP_TOOL_SUB_SHARE);
    }
}
#endif

#if ZVP_FEAT_FOCUS_BRACKET
static void on_fb_start_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    uint64_t now = zvp_monotonic_ms();
    if (zvp_fb_is_running(&rt->fb)) {
        (void)zvp_fb_stop(&rt->fb, false, ZVP_FB_ERR_NONE);
        zvp_ui_refresh(&rt->ui);
        zvp_ui_sync_overlay(&rt->ui);
    } else {
#if ZVP_FEAT_DOUBLE_EXP
        if (zvp_dexp_is_active(&rt->dexp)) {
            zvp_logf("[fb] start refused: double exposure armed");
            zvp_ui_refresh(&rt->ui);
            return;
        }
#endif
        zvp_fb_ack_finished(&rt->fb);
        (void)zvp_fb_start(&rt->fb, now);
        if (zvp_fb_is_running(&rt->fb)) {
            rt->input.menu_visible = false;
            zvp_ui_set_visible(&rt->ui, false);
        } else {
            zvp_ui_refresh(&rt->ui);
        }
    }
}

static void on_fb_cfg_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) tools_enter_subpage(&rt->ui, ZVP_TOOL_SUB_FB_CFG);
}
#endif

#if ZVP_FEAT_FILM_BRACKET
static void on_fbrk_arm_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_fbrk_toggle_arm(rt, "touch_tile");
}

static void on_fbrk_cfg_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) tools_enter_subpage(&rt->ui, ZVP_TOOL_SUB_FBRK_CFG);
}
#endif

#if ZVP_FEAT_DOUBLE_EXP
static void on_dexp_arm_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_dexp_toggle_arm(rt, "touch_tile");
}

static void on_dexp_cfg_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) tools_enter_subpage(&rt->ui, ZVP_TOOL_SUB_DEXP_CFG);
}
#endif

#if ZVP_FEAT_SOUND
static void on_snd_enable_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_ui_set_focus_obj(&rt->ui, s_tools.btn_snd_enable);
        trigger_shutter_sound_toggle(rt, "touch");
    }
}

static void on_mini_enable_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_ui_set_focus_obj(&rt->ui, s_tools.btn_mini_enable);
        trigger_mini_widget_toggle(rt, "touch");
    }
}

static void on_snd_prev_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_ui_set_focus_obj(&rt->ui, s_tools.btn_snd_prev);
        zvp_ui_sound_trigger_step(-1, "touch_menu");
    }
}

static void on_snd_next_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_ui_set_focus_obj(&rt->ui, s_tools.btn_snd_next);
        zvp_ui_sound_trigger_step(1, "touch_menu");
    }
}

static void on_snd_test_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_ui_set_focus_obj(&rt->ui, s_tools.btn_snd_test);
        zvp_ui_sound_trigger_play("touch_menu");
    }
}
#endif /* ZVP_FEAT_SOUND */

#if ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET || ZVP_FEAT_DOUBLE_EXP
/* 上排紧凑工具卡：按启用列数自动等宽排布 (1=608 / 2=299 / 3=196, gap=10) */
static void build_top_card(lv_obj_t *parent, int col, int total_cols,
                           lv_obj_t **out_card, lv_obj_t **out_badge, lv_obj_t **out_badge_lbl,
                           lv_obj_t **out_desc, lv_obj_t **out_btn_primary, lv_obj_t **out_lbl_primary,
                           lv_obj_t **out_btn_cfg,
                           const char *title, const char *primary_txt,
                           lv_event_cb_t on_primary, lv_event_cb_t on_cfg)
{
    int32_t card_w = (total_cols == 3) ? ZVP_TOOL_CARD_W : ((total_cols == 2) ? 299 : 608);
    int32_t x = 16 + col * (card_w + ZVP_TOOL_CARD_GAP);
    lv_obj_t *card = zvp_ui_make_panel(parent, x, ZVP_TOOL_TOP_Y, card_w, ZVP_TOOL_CARD_H, LV_OPA_COVER);
    lv_obj_set_style_bg_color(card, ZVP_COLOR_M1_CARD, 0);

    lv_obj_t *lt = zvp_ui_make_label(card, title, &zvp_font_zh24, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt, 12, 8);
    lv_obj_set_width(lt, card_w - 74);
    lv_label_set_long_mode(lt, LV_LABEL_LONG_CLIP);

    lv_obj_t *badge = zvp_ui_make_m1_badge(card, out_badge_lbl);
    lv_obj_align(badge, LV_ALIGN_TOP_RIGHT, -8, 10);

    lv_obj_t *desc = zvp_ui_make_label(card, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(desc, 12, 42);
    lv_obj_set_width(desc, card_w - 24);
    lv_label_set_long_mode(desc, LV_LABEL_LONG_CLIP);

    lv_obj_t *bp = lv_button_create(card);
    lv_obj_set_pos(bp, 12, 86);
    lv_obj_set_size(bp, card_w - 24, 36);
    zvp_ui_style_m1_mini_btn(bp, ZVP_UI_TONE_AMBER);
    if (on_primary) lv_obj_add_event_cb(bp, on_primary, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lp = zvp_ui_make_label(bp, primary_txt, &zvp_font_zh20, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_center(lp);

    lv_obj_t *bc = lv_button_create(card);
    lv_obj_set_pos(bc, 12, 128);
    lv_obj_set_size(bc, card_w - 24, 34);
    zvp_ui_style_m1_mini_btn(bc, ZVP_UI_TONE_NEUTRAL);
    if (on_cfg) lv_obj_add_event_cb(bc, on_cfg, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lc = zvp_ui_make_label(bc, ZVP_TR("参数配置 >", "Config >", "Cài đặt >", "設定 >", "ตั้งค่า >", "Atur >", "引數配置 >"),
                                     &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lc);

    *out_card = card;
    *out_badge = badge;
    *out_desc = desc;
    *out_btn_primary = bp;
    *out_lbl_primary = lp;
    *out_btn_cfg = bc;
}
#endif

static void tools_build(zvp_ui_t *ui, lv_obj_t *page)
{
    (void)ui;
    memset(&s_tools, 0, sizeof(s_tools));
    s_tools.submode = ZVP_TOOL_SUB_BENTO;
    s_tools.top_col_count = 0;

    s_tools.bento_box = lv_obj_create(page);
    lv_obj_set_pos(s_tools.bento_box, 0, 0);
    lv_obj_set_size(s_tools.bento_box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_tools.bento_box, 0, 0);
    lv_obj_set_style_border_width(s_tools.bento_box, 0, 0);
    lv_obj_set_style_pad_all(s_tools.bento_box, 0, 0);
    lv_obj_clear_flag(s_tools.bento_box, LV_OBJ_FLAG_SCROLLABLE);

    const int top_total = (ZVP_FEAT_FOCUS_BRACKET ? 1 : 0) +
                          (ZVP_FEAT_FILM_BRACKET ? 1 : 0) +
                          (ZVP_FEAT_DOUBLE_EXP ? 1 : 0);
    (void)top_total;

#if ZVP_FEAT_FOCUS_BRACKET
    {
        int col = s_tools.top_col_count++;
        build_top_card(s_tools.bento_box, col, top_total,
                       &s_tools.card_fb, &s_tools.badge_fb, &s_tools.lbl_fb_badge,
                       &s_tools.lbl_fb_desc, &s_tools.btn_fb_start, &s_tools.lbl_fb_start,
                       &s_tools.btn_fb_cfg,
                       ZVP_TR("对焦包围", "Focus Bracket", "Bao Focus", "フォーカス連写", "คร่อมโฟกัส", "Bracket Fokus", "對焦包圍"),
                       ZVP_TR("立即启动", "Start", "Bắt đầu", "開始", "เริ่ม", "Mulai", "立即啟動"),
                       on_fb_start_clicked, on_fb_cfg_clicked);
        s_tools.top_primary[col] = s_tools.btn_fb_start;
        s_tools.top_cfg[col] = s_tools.btn_fb_cfg;
    }
#endif

#if ZVP_FEAT_FILM_BRACKET
    {
        int col = s_tools.top_col_count++;
        build_top_card(s_tools.bento_box, col, top_total,
                       &s_tools.card_fbrk, &s_tools.badge_fbrk, &s_tools.lbl_fbrk_badge,
                       &s_tools.lbl_fbrk_desc, &s_tools.btn_fbrk_arm, &s_tools.lbl_fbrk_arm,
                       &s_tools.btn_fbrk_cfg,
                       ZVP_TR("胶片包围", "Film Bracket", "Bao phim", "フィルム連写", "คร่อมฟิล์ม", "Bracket Film", "膠片包圍"),
                       ZVP_TR("立即启动", "Start", "Bắt đầu", "開始", "เริ่ม", "Mulai", "立即啟動"),
                       on_fbrk_arm_clicked, on_fbrk_cfg_clicked);
        s_tools.top_primary[col] = s_tools.btn_fbrk_arm;
        s_tools.top_cfg[col] = s_tools.btn_fbrk_cfg;
    }
#endif

#if ZVP_FEAT_DOUBLE_EXP
    {
        int col = s_tools.top_col_count++;
        build_top_card(s_tools.bento_box, col, top_total,
                       &s_tools.card_dexp, &s_tools.badge_dexp, &s_tools.lbl_dexp_badge,
                       &s_tools.lbl_dexp_desc, &s_tools.btn_dexp_arm, &s_tools.lbl_dexp_arm,
                       &s_tools.btn_dexp_cfg,
                       ZVP_TR("双重曝光", "Double Exp", "Phơi kép", "多重露光", "ภาพซ้อน", "Eksposur Ganda", "雙重曝光"),
                       ZVP_TR("立即启动", "Start", "Bắt đầu", "開始", "เริ่ม", "Mulai", "立即啟動"),
                       on_dexp_arm_clicked, on_dexp_cfg_clicked);
        s_tools.top_primary[col] = s_tools.btn_dexp_arm;
        s_tools.top_cfg[col] = s_tools.btn_dexp_cfg;
    }
#endif

#if ZVP_FEAT_SOUND
    /* 下排左：自定义快门音（与文件共享左右并排；单独启用时自动满宽 608px） */
    int32_t snd_y = (s_tools.top_col_count > 0) ? ZVP_TOOL_SND_Y : ZVP_TOOL_TOP_Y;
    int32_t snd_w = ZVP_FEAT_FILE_SHARE ? ZVP_TOOL_SND_W_HALF : 608;
    s_tools.card_sound = zvp_ui_make_panel(s_tools.bento_box, 16, snd_y, snd_w, ZVP_TOOL_SND_H, LV_OPA_COVER);
    lv_obj_set_style_bg_color(s_tools.card_sound, ZVP_COLOR_M1_CARD, 0);

    lv_obj_t *lt_snd = zvp_ui_make_label(s_tools.card_sound,
                                         ZVP_TR("自定义快门音", "Custom Shutter Sound", "Âm thanh màn trập", "カスタムシャッター音", "เสียงชัตเตอร์กำหนดเอง", "Suara Rana Kustom", "自訂快門音"),
                                         ZVP_FEAT_FILE_SHARE ? &zvp_font_zh20 : &zvp_font_zh24, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt_snd, ZVP_FEAT_FILE_SHARE ? 12 : 16, ZVP_FEAT_FILE_SHARE ? 15 : 10);
    lv_obj_set_width(lt_snd, ZVP_FEAT_FILE_SHARE ? 196 : 310);
    lv_label_set_long_mode(lt_snd, LV_LABEL_LONG_CLIP);

    s_tools.btn_snd_enable = lv_button_create(s_tools.card_sound);
    lv_obj_set_pos(s_tools.btn_snd_enable, ZVP_FEAT_FILE_SHARE ? 212 : 338, 10);
    lv_obj_set_size(s_tools.btn_snd_enable, ZVP_FEAT_FILE_SHARE ? 84 : 122, 34);
    zvp_ui_style_m1_mini_btn(s_tools.btn_snd_enable, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_tools.btn_snd_enable, on_snd_enable_clicked, LV_EVENT_CLICKED, NULL);
    s_tools.lbl_snd_enable = zvp_ui_make_label(s_tools.btn_snd_enable, ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"),
                                               &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(s_tools.lbl_snd_enable);

    s_tools.btn_mini_enable = lv_button_create(s_tools.card_sound);
    lv_obj_set_pos(s_tools.btn_mini_enable, ZVP_FEAT_FILE_SHARE ? 302 : 470, 10);
    lv_obj_set_size(s_tools.btn_mini_enable, ZVP_FEAT_FILE_SHARE ? 88 : 122, 34);
    zvp_ui_style_m1_mini_btn(s_tools.btn_mini_enable, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_tools.btn_mini_enable, on_mini_enable_clicked, LV_EVENT_CLICKED, NULL);
    s_tools.lbl_mini_enable = zvp_ui_make_label(s_tools.btn_mini_enable, ZVP_TR("浮窗: 关", "Mini: OFF", "Mini: Tắt", "ミニ: 切", "มินิ: ปิด", "Mini: OFF", "浮窗: 關"),
                                                &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(s_tools.lbl_mini_enable);

    s_tools.btn_snd_prev = lv_button_create(s_tools.card_sound);
    lv_obj_set_pos(s_tools.btn_snd_prev, ZVP_FEAT_FILE_SHARE ? 12 : 16, 56);
    lv_obj_set_size(s_tools.btn_snd_prev, ZVP_FEAT_FILE_SHARE ? 50 : 64, 40);
    zvp_ui_style_m1_mini_btn(s_tools.btn_snd_prev, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_tools.btn_snd_prev, on_snd_prev_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lp = zvp_ui_make_label(s_tools.btn_snd_prev, "<", &zvp_font_zh24, ZVP_COLOR_WHITE);
    lv_obj_center(lp);

    s_tools.lbl_snd_name = zvp_ui_make_label(s_tools.card_sound, "Suha", &zvp_font_zh20, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(s_tools.lbl_snd_name, ZVP_FEAT_FILE_SHARE ? 66 : 88, 62);
    lv_obj_set_width(s_tools.lbl_snd_name, ZVP_FEAT_FILE_SHARE ? 194 : 316);
    lv_obj_set_style_text_align(s_tools.lbl_snd_name, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_tools.lbl_snd_name, LV_LABEL_LONG_CLIP);

    s_tools.btn_snd_next = lv_button_create(s_tools.card_sound);
    lv_obj_set_pos(s_tools.btn_snd_next, ZVP_FEAT_FILE_SHARE ? 264 : 412, 56);
    lv_obj_set_size(s_tools.btn_snd_next, ZVP_FEAT_FILE_SHARE ? 50 : 64, 40);
    zvp_ui_style_m1_mini_btn(s_tools.btn_snd_next, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_tools.btn_snd_next, on_snd_next_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ln = zvp_ui_make_label(s_tools.btn_snd_next, ">", &zvp_font_zh24, ZVP_COLOR_WHITE);
    lv_obj_center(ln);

    s_tools.btn_snd_test = lv_button_create(s_tools.card_sound);
    lv_obj_set_pos(s_tools.btn_snd_test, ZVP_FEAT_FILE_SHARE ? 320 : 486, 56);
    lv_obj_set_size(s_tools.btn_snd_test, ZVP_FEAT_FILE_SHARE ? 70 : 106, 40);
    zvp_ui_style_m1_mini_btn(s_tools.btn_snd_test, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_tools.btn_snd_test, on_snd_test_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lt = zvp_ui_make_label(s_tools.btn_snd_test, ZVP_TR("试听", "Play", "Nghe", "試聴", "ฟัง", "Putar", "試聽"),
                                     &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(lt);

    s_tools.lbl_snd_status = zvp_ui_make_label(s_tools.card_sound, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_tools.lbl_snd_status, ZVP_FEAT_FILE_SHARE ? 12 : 16, 112);
    lv_obj_set_width(s_tools.lbl_snd_status, ZVP_FEAT_FILE_SHARE ? 378 : 576);
    lv_label_set_long_mode(s_tools.lbl_snd_status, LV_LABEL_LONG_CLIP);
#endif /* ZVP_FEAT_SOUND */

#if ZVP_FEAT_FILE_SHARE
    /* 下排右：无线文件共享（与上排第 3 列对齐 196×164；单独启用时自动满宽 608px） */
    int32_t share_y = (s_tools.top_col_count > 0) ? ZVP_TOOL_SND_Y : ZVP_TOOL_TOP_Y;
    int32_t share_x = ZVP_FEAT_SOUND ? (16 + ZVP_TOOL_SND_W_HALF + ZVP_TOOL_CARD_GAP) : 16;
    int32_t share_w = ZVP_FEAT_SOUND ? ZVP_TOOL_SHARE_W : 608;
    s_tools.card_share = zvp_ui_make_panel(s_tools.bento_box, share_x, share_y, share_w, ZVP_TOOL_SND_H, LV_OPA_COVER);
    lv_obj_set_style_bg_color(s_tools.card_share, ZVP_COLOR_M1_CARD, 0);

    lv_obj_t *lt_sh = zvp_ui_make_label(s_tools.card_share,
                                        ZVP_TR("文件共享", "File Share", "Chia sẻ", "ファイル共有", "แชร์ไฟล์", "Berbagi File", "檔案共享"),
                                        &zvp_font_zh24, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt_sh, 12, 12);
    lv_obj_set_width(lt_sh, share_w - 76);
    lv_label_set_long_mode(lt_sh, LV_LABEL_LONG_CLIP);

    s_tools.badge_share = zvp_ui_make_m1_badge(s_tools.card_share, &s_tools.lbl_share_badge);
    lv_obj_align(s_tools.badge_share, LV_ALIGN_TOP_RIGHT, -10, 14);

    s_tools.lbl_share_desc = zvp_ui_make_label(s_tools.card_share,
                                               ZVP_TR("相册 / SD 卡 / FTP", "Album / SD / FTP", "Ảnh / SD / FTP", "画像 / SD / FTP", "อัลบั้ม / SD / FTP", "Album / SD / FTP", "相簿 / SD 卡 / FTP"),
                                               &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_tools.lbl_share_desc, 12, 54);
    lv_obj_set_width(s_tools.lbl_share_desc, share_w - 24);
    lv_label_set_long_mode(s_tools.lbl_share_desc, LV_LABEL_LONG_CLIP);

    s_tools.btn_share_open = lv_button_create(s_tools.card_share);
    lv_obj_set_pos(s_tools.btn_share_open, 12, 108);
    lv_obj_set_size(s_tools.btn_share_open, share_w - 24, 42);
    zvp_ui_style_m1_mini_btn(s_tools.btn_share_open, ZVP_UI_TONE_AMBER);
    lv_obj_add_event_cb(s_tools.btn_share_open, on_share_clicked, LV_EVENT_CLICKED, NULL);
    s_tools.lbl_share_open = zvp_ui_make_label(s_tools.btn_share_open,
                                               ZVP_TR("进入设置 >", "Open >", "Mở >", "設定を開く >", "เปิดตั้งค่า >", "Buka >", "進入設定 >"),
                                               &zvp_font_zh20, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_center(s_tools.lbl_share_open);

    zvp_ui_share_subpage_build(ui, page, tools_exit_to_bento);
#endif /* ZVP_FEAT_FILE_SHARE */

#if ZVP_FEAT_FOCUS_BRACKET
    s_tools.sub_fb = lv_obj_create(page);
    lv_obj_set_pos(s_tools.sub_fb, 0, 0);
    lv_obj_set_size(s_tools.sub_fb, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_tools.sub_fb, 0, 0);
    lv_obj_set_style_border_width(s_tools.sub_fb, 0, 0);
    lv_obj_set_style_pad_all(s_tools.sub_fb, 0, 0);
    lv_obj_clear_flag(s_tools.sub_fb, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_tools.sub_fb, LV_OBJ_FLAG_HIDDEN);
    zvp_ui_fb_subpage_build(ui, s_tools.sub_fb, tools_exit_to_bento);
#endif

#if ZVP_FEAT_FILM_BRACKET
    s_tools.sub_fbrk = lv_obj_create(page);
    lv_obj_set_pos(s_tools.sub_fbrk, 0, 0);
    lv_obj_set_size(s_tools.sub_fbrk, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_tools.sub_fbrk, 0, 0);
    lv_obj_set_style_border_width(s_tools.sub_fbrk, 0, 0);
    lv_obj_set_style_pad_all(s_tools.sub_fbrk, 0, 0);
    lv_obj_clear_flag(s_tools.sub_fbrk, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_tools.sub_fbrk, LV_OBJ_FLAG_HIDDEN);
    zvp_ui_fbrk_subpage_build(ui, s_tools.sub_fbrk, tools_exit_to_bento);
#endif

#if ZVP_FEAT_DOUBLE_EXP
    s_tools.sub_dexp = lv_obj_create(page);
    lv_obj_set_pos(s_tools.sub_dexp, 0, 0);
    lv_obj_set_size(s_tools.sub_dexp, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_tools.sub_dexp, 0, 0);
    lv_obj_set_style_border_width(s_tools.sub_dexp, 0, 0);
    lv_obj_set_style_pad_all(s_tools.sub_dexp, 0, 0);
    lv_obj_clear_flag(s_tools.sub_dexp, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_tools.sub_dexp, LV_OBJ_FLAG_HIDDEN);
    zvp_ui_dexp_subpage_build(ui, s_tools.sub_dexp, tools_exit_to_bento);
#endif
}

static void tools_build_layers(zvp_ui_t *ui, lv_obj_t *scr)
{
#if ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET || ZVP_FEAT_DOUBLE_EXP
#if ZVP_FEAT_DOUBLE_EXP
    /* 鬼影层先建（位于 HUD/菜单之下），HUD 后建 */
    zvp_ui_dexp_ghost_build(ui, scr);
#endif
#if ZVP_FEAT_FOCUS_BRACKET
    zvp_ui_fb_hud_build(ui, scr);
#endif
#if ZVP_FEAT_FILM_BRACKET
    zvp_ui_fbrk_hud_build(ui, scr);
#endif
#if ZVP_FEAT_DOUBLE_EXP
    zvp_ui_dexp_hud_build(ui, scr);
#endif
#else
    (void)ui;
    (void)scr;
#endif
}

static void tools_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    if (!rt || !s_tools.bento_box) return;
    (void)ui;

#if ZVP_FEAT_FOCUS_BRACKET
    char fbs[96];
    bool fb_run = false;
    zvp_ui_fb_format_summary(rt, fbs, sizeof(fbs), &fb_run);
    zvp_ui_set_label_if_changed(s_tools.lbl_fb_desc, fbs);
    zvp_ui_set_m1_card_active(s_tools.card_fb, fb_run);
    zvp_ui_set_m1_badge(s_tools.badge_fb, s_tools.lbl_fb_badge,
                        fb_run ? ZVP_TR("拍摄中", "Running", "Đang chạy", "動作中", "กำลังถ่าย", "Berjalan", "拍攝中")
                               : zvp_fb_state_name(rt->fb.state),
                        fb_run ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
    zvp_ui_set_mini_btn_tone(s_tools.btn_fb_start, fb_run ? ZVP_UI_TONE_RED : ZVP_UI_TONE_AMBER);
    zvp_ui_set_label_if_changed(s_tools.lbl_fb_start,
                                fb_run ? ZVP_TR("停止拍摄", "Stop", "Dừng", "停止", "หยุด", "Henti", "停止拍攝")
                                       : ZVP_TR("立即启动", "Start", "Bắt đầu", "開始", "เริ่ม", "Mulai", "立即啟動"));
    zvp_ui_fb_subpage_refresh(ui, rt);
#endif

#if ZVP_FEAT_FILM_BRACKET
    char fbrks[160];
    bool fbrk_act = false;
    zvp_ui_fbrk_format_summary(rt, fbrks, sizeof(fbrks), &fbrk_act);
    zvp_ui_set_label_if_changed(s_tools.lbl_fbrk_desc, fbrks);
    zvp_ui_set_m1_card_active(s_tools.card_fbrk, fbrk_act);
    {
        bool fb_running_now = false;
#if ZVP_FEAT_FOCUS_BRACKET
        fb_running_now = zvp_fb_is_running(&rt->fb);
#endif
        zvp_ui_set_m1_badge(s_tools.badge_fbrk, s_tools.lbl_fbrk_badge,
                            fbrk_act ? ZVP_TR("已武装", "Armed", "Đã bật", "待機中", "พร้อม", "Siaga", "已武裝")
                                     : ZVP_TR("未启用", "Idle", "Tắt", "停止", "ปิด", "Mati", "未啟用"),
                            fbrk_act ? ZVP_UI_TONE_GREEN
                                     : (fb_running_now ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL));
    }
    zvp_ui_set_mini_btn_tone(s_tools.btn_fbrk_arm, fbrk_act ? ZVP_UI_TONE_RED : ZVP_UI_TONE_AMBER);
    zvp_ui_set_label_if_changed(s_tools.lbl_fbrk_arm,
                                fbrk_act ? ZVP_TR("退出武装", "Disarm", "Tắt", "待機解除", "ปิด", "Batal", "退出武裝")
                                         : ZVP_TR("立即启动", "Start", "Bắt đầu", "開始", "เริ่ม", "Mulai", "立即啟動"));
    zvp_ui_fbrk_subpage_refresh(ui, rt);
#endif

#if ZVP_FEAT_DOUBLE_EXP
    char dxs[160];
    bool dx_act = false;
    zvp_ui_dexp_format_summary(rt, dxs, sizeof(dxs), &dx_act);
    zvp_ui_set_label_if_changed(s_tools.lbl_dexp_desc, dxs);
    zvp_ui_set_m1_card_active(s_tools.card_dexp, dx_act);
    {
        bool other_running = false;
#if ZVP_FEAT_FOCUS_BRACKET
        other_running = zvp_fb_is_running(&rt->fb);
#endif
#if ZVP_FEAT_FILM_BRACKET
        other_running = other_running || zvp_fbrk_is_active(&rt->fbrk);
#endif
        zvp_ui_set_m1_badge(s_tools.badge_dexp, s_tools.lbl_dexp_badge,
                            dx_act ? ZVP_TR("已武装", "Armed", "Đã bật", "待機中", "พร้อม", "Siaga", "已武裝")
                                   : ZVP_TR("未启用", "Idle", "Tắt", "停止", "ปิด", "Mati", "未啟用"),
                            dx_act ? ZVP_UI_TONE_GREEN
                                   : (other_running ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL));
    }
    zvp_ui_set_mini_btn_tone(s_tools.btn_dexp_arm, dx_act ? ZVP_UI_TONE_RED : ZVP_UI_TONE_AMBER);
    zvp_ui_set_label_if_changed(s_tools.lbl_dexp_arm,
                                dx_act ? ZVP_TR("退出武装", "Disarm", "Tắt", "待機解除", "ปิด", "Batal", "退出武裝")
                                       : ZVP_TR("立即启动", "Start", "Bắt đầu", "開始", "เริ่ม", "Mulai", "立即啟動"));
    zvp_ui_dexp_subpage_refresh(ui, rt);
#endif

#if ZVP_FEAT_SOUND
    zvp_ui_set_mini_btn_tone(s_tools.btn_snd_enable,
                             rt->shutter_sound_enabled ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
    zvp_ui_set_label_if_changed(s_tools.lbl_snd_enable,
                                rt->shutter_sound_enabled ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON", "已開啟")
                                                          : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"));

    zvp_ui_set_mini_btn_tone(s_tools.btn_mini_enable,
                             rt->mini_widget_enabled ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
    zvp_ui_set_label_if_changed(s_tools.lbl_mini_enable,
                                rt->mini_widget_enabled ? ZVP_TR("浮窗: 开", "Mini: ON", "Mini: Bật", "ミニ: 入", "มินิ: เปิด", "Mini: ON", "浮窗: 開")
                                                        : ZVP_TR("浮窗: 关", "Mini: OFF", "Mini: Tắt", "ミニ: 切", "มินิ: ปิด", "Mini: OFF", "浮窗: 關"));

    const char *cur_snd = rt->sound.selected_name[0]
                              ? rt->sound.selected_name
                              : ZVP_TR("内置: 苏哈", "Built-in: Suha", "Suha", "内蔵: Suha", "ในตัว: Suha", "Bawaan: Suha", "內建: 蘇哈");
    zvp_ui_set_label_if_changed(s_tools.lbl_snd_name, cur_snd);

    char test_buf[128];
    if (rt->sound.last_error != 0) {
        snprintf(test_buf, sizeof(test_buf),
                 ZVP_TR("转换失败 err=%d (需 16bit PCM WAV)", "Convert err=%d (16b PCM WAV)", "Lỗi %d", "変換失敗 err=%d (16bit PCM WAV必須)", "แปลงพลาด err=%d (ต้องเป็น 16bit PCM WAV)", "Err konversi=%d (16b PCM WAV)", "轉換失敗 err=%d (需 16bit PCM WAV)"),
                 (int)rt->sound.last_error);
    } else if (rt->sound.play_count > 0u) {
        snprintf(test_buf, sizeof(test_buf),
                 ZVP_TR("已播放 %u 次 (%uB F0) · %s", "Played %ux (%uB) · %s", "Phát %u (%uB) · %s", "再生 %u 回 (%uB F0) · %s", "เล่นแล้ว %u ครั้ง (%uB) · %s", "Diputar %ux (%uB) · %s", "已播放 %u 次 (%uB F0) · %s"),
                 (unsigned)rt->sound.play_count, (unsigned)rt->sound.last_f0_bytes,
                 rt->sound.last_source_label);
    } else {
        snprintf(test_buf, sizeof(test_buf),
                 ZVP_TR("%s · WAV: PRIVATE/M4ROOT/GENERAL/SOUNDS",
                        "%s · WAV: PRIVATE/M4ROOT/GENERAL/SOUNDS",
                        "%s · WAV: PRIVATE/M4ROOT/GENERAL/SOUNDS",
                        "%s · WAV: PRIVATE/M4ROOT/GENERAL/SOUNDS",
                        "%s · WAV: PRIVATE/M4ROOT/GENERAL/SOUNDS", "%s · WAV: PRIVATE/M4ROOT/GENERAL/SOUNDS", "%s · WAV: PRIVATE/M4ROOT/GENERAL/SOUNDS"),
                 rt->sound.last_source_label[0] ? rt->sound.last_source_label : "SD");
    }
    zvp_ui_set_label_if_changed(s_tools.lbl_snd_status, test_buf);
#endif /* ZVP_FEAT_SOUND */

#if ZVP_FEAT_FILE_SHARE
    bool sh_ready = (rt->share.state == ZVP_SHARE_READY);
    bool sh_on = sh_ready || rt->share.desired_enabled;
    zvp_ui_set_m1_card_active(s_tools.card_share, sh_on);
    zvp_ui_set_m1_badge(s_tools.badge_share, s_tools.lbl_share_badge,
                        sh_ready ? ZVP_TR("运行中", "ON", "Bật", "稼働", "เปิด", "ON", "執行中")
                                 : (rt->share.desired_enabled ? ZVP_TR("启动中", "BUSY", "Bận", "起動", "เริ่ม", "SIBUK", "啟動中")
                                                              : ZVP_TR("已关闭", "OFF", "Tắt", "オフ", "ปิด", "OFF", "已關閉")),
                        sh_ready ? ZVP_UI_TONE_GREEN
                                 : (rt->share.desired_enabled ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL));
    if (s_tools.lbl_share_desc) {
        char sh_desc[64];
        if (sh_ready && rt->share.active_ip[0]) {
            snprintf(sh_desc, sizeof(sh_desc), "%s:%u",
                     rt->share.active_ip, (unsigned)(rt->share.cfg.http_port ? rt->share.cfg.http_port : 8080u));
        } else if (rt->share.desired_enabled) {
            snprintf(sh_desc, sizeof(sh_desc), "%s",
                     ZVP_TR("正在启动 Wi-Fi...", "Starting Wi-Fi...", "Đang bật Wi-Fi...", "Wi-Fi 起動中...", "กำลังเปิด Wi-Fi...", "Menyalakan Wi-Fi...", "正在啟動 Wi-Fi..."));
        } else {
            snprintf(sh_desc, sizeof(sh_desc), "%s",
                     ZVP_TR("相册 / SD 卡 / FTP", "Album / SD / FTP", "Ảnh / SD / FTP", "画像 / SD / FTP", "อัลบั้ม / SD / FTP", "Album / SD / FTP", "相簿 / SD 卡 / FTP"));
        }
        zvp_ui_set_label_if_changed(s_tools.lbl_share_desc, sh_desc);
    }
    zvp_ui_set_mini_btn_tone(s_tools.btn_share_open,
                             sh_ready ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_AMBER);
    zvp_ui_set_label_if_changed(s_tools.lbl_share_open,
                                sh_on ? ZVP_TR("管理共享 >", "Manage >", "Quản lý >", "管理 >", "จัดการ >", "Kelola >", "管理共享 >")
                                      : ZVP_TR("进入设置 >", "Open >", "Mở >", "設定を開く >", "เปิดตั้งค่า >", "Buka >", "進入設定 >"));
    if (s_tools.submode == ZVP_TOOL_SUB_SHARE) {
        zvp_ui_share_subpage_refresh(ui, rt);
    }
#endif /* ZVP_FEAT_FILE_SHARE */
}

static void tools_sync_overlay(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
#if ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET || ZVP_FEAT_DOUBLE_EXP
    bool base_ok = rt && !rt->input.menu_visible && !rt->input.lut_drawer_open &&
                   !rt->input.playback_active;
#if ZVP_FEAT_FOCUS_BRACKET
    bool show_hud = base_ok && zvp_fb_is_running(&rt->fb);
    zvp_ui_fb_hud_sync(ui, show_hud);
#endif
#if ZVP_FEAT_FILM_BRACKET
    bool show_fbrk_hud = base_ok && zvp_fbrk_is_active(&rt->fbrk);
    zvp_ui_fbrk_hud_sync(ui, show_fbrk_hud);
#endif
#if ZVP_FEAT_DOUBLE_EXP
    bool show_ghost = base_ok && zvp_dexp_ghost_visible(&rt->dexp);
    zvp_ui_dexp_ghost_sync(ui, show_ghost);
    bool show_dexp_hud = base_ok && zvp_dexp_is_active(&rt->dexp);
    zvp_ui_dexp_hud_sync(ui, show_dexp_hud);
#endif
#else
    (void)ui;
    (void)rt;
#endif
}

static lv_obj_t *tools_initial_focus(void)
{
#if ZVP_FEAT_FOCUS_BRACKET
    if (s_tools.submode == ZVP_TOOL_SUB_FB_CFG) return zvp_ui_fb_subpage_initial_focus();
#endif
#if ZVP_FEAT_FILM_BRACKET
    if (s_tools.submode == ZVP_TOOL_SUB_FBRK_CFG) return zvp_ui_fbrk_subpage_initial_focus();
#endif
#if ZVP_FEAT_DOUBLE_EXP
    if (s_tools.submode == ZVP_TOOL_SUB_DEXP_CFG) return zvp_ui_dexp_subpage_initial_focus();
#endif
#if ZVP_FEAT_FILE_SHARE
    if (s_tools.submode == ZVP_TOOL_SUB_SHARE) return zvp_ui_share_subpage_initial_focus();
#endif
    return tools_first_focus();
}

static bool tools_handle_modal_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
#if ZVP_FEAT_FOCUS_BRACKET
    if (s_tools.submode == ZVP_TOOL_SUB_FB_CFG) {
        return zvp_ui_fb_subpage_on_key(ui, rt, act_mask);
    }
#endif
#if ZVP_FEAT_FILM_BRACKET
    if (s_tools.submode == ZVP_TOOL_SUB_FBRK_CFG) {
        return zvp_ui_fbrk_subpage_on_key(ui, rt, act_mask);
    }
#endif
#if ZVP_FEAT_DOUBLE_EXP
    if (s_tools.submode == ZVP_TOOL_SUB_DEXP_CFG) {
        return zvp_ui_dexp_subpage_on_key(ui, rt, act_mask);
    }
#endif
#if ZVP_FEAT_FILE_SHARE
    if (s_tools.submode == ZVP_TOOL_SUB_SHARE) {
        return zvp_ui_share_subpage_on_key(ui, rt, act_mask);
    }
#endif
#if !ZVP_FEAT_FOCUS_BRACKET && !ZVP_FEAT_FILM_BRACKET && !ZVP_FEAT_DOUBLE_EXP && !ZVP_FEAT_FILE_SHARE
    (void)ui;
    (void)rt;
    (void)act_mask;
#endif
    return false;
}

static bool tools_find_top_col(lv_obj_t *obj, int *out_col, bool *out_is_cfg)
{
    for (int c = 0; c < s_tools.top_col_count; ++c) {
        if (obj == s_tools.top_primary[c]) {
            if (out_col) *out_col = c;
            if (out_is_cfg) *out_is_cfg = false;
            return true;
        }
        if (obj == s_tools.top_cfg[c]) {
            if (out_col) *out_col = c;
            if (out_is_cfg) *out_is_cfg = true;
            return true;
        }
    }
    return false;
}

static void tools_focus_top(zvp_ui_t *ui, int col, bool is_cfg)
{
    if (col < 0) col = 0;
    if (col >= s_tools.top_col_count) col = s_tools.top_col_count - 1;
    if (col < 0) return;
    lv_obj_t *target = is_cfg ? s_tools.top_cfg[col] : s_tools.top_primary[col];
    if (target) zvp_ui_set_focus_obj(ui, target);
}

static void tools_trigger_primary(zvp_runtime_t *rt, int col)
{
    if (!rt) return;
#if ZVP_FEAT_FOCUS_BRACKET
    if (s_tools.top_primary[col] == s_tools.btn_fb_start) {
        on_fb_start_clicked(NULL);
        return;
    }
#endif
#if ZVP_FEAT_FILM_BRACKET
    if (s_tools.top_primary[col] == s_tools.btn_fbrk_arm) {
        on_fbrk_arm_clicked(NULL);
        return;
    }
#endif
#if ZVP_FEAT_DOUBLE_EXP
    if (s_tools.top_primary[col] == s_tools.btn_dexp_arm) {
        on_dexp_arm_clicked(NULL);
        return;
    }
#endif
    (void)rt;
}

static void tools_trigger_cfg(int col)
{
#if ZVP_FEAT_FOCUS_BRACKET
    if (s_tools.top_cfg[col] == s_tools.btn_fb_cfg) {
        on_fb_cfg_clicked(NULL);
        return;
    }
#endif
#if ZVP_FEAT_FILM_BRACKET
    if (s_tools.top_cfg[col] == s_tools.btn_fbrk_cfg) {
        on_fbrk_cfg_clicked(NULL);
        return;
    }
#endif
#if ZVP_FEAT_DOUBLE_EXP
    if (s_tools.top_cfg[col] == s_tools.btn_dexp_cfg) {
        on_dexp_cfg_clicked(NULL);
        return;
    }
#endif
    (void)col;
}

static bool tools_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    lv_obj_t *cur = ui->focused_obj;
    int col = 0;
    bool is_cfg = false;

    if (tools_find_top_col(cur, &col, &is_cfg)) {
        if (act_mask & ZVP_ACT_NAV_UP) {
            if (is_cfg) zvp_ui_set_focus_obj(ui, s_tools.top_primary[col]);
            else zvp_ui_shell_focus_active_tab(ui);
        } else if (act_mask & ZVP_ACT_NAV_DOWN) {
            if (!is_cfg) zvp_ui_set_focus_obj(ui, s_tools.top_cfg[col]);
#if ZVP_FEAT_SOUND && ZVP_FEAT_FILE_SHARE
            else if (col >= 2 && s_tools.btn_share_open) zvp_ui_set_focus_obj(ui, s_tools.btn_share_open);
            else zvp_ui_set_focus_obj(ui, (col >= 1 && s_tools.btn_mini_enable)
                                             ? s_tools.btn_mini_enable
                                             : s_tools.btn_snd_enable);
#elif ZVP_FEAT_SOUND
            else zvp_ui_set_focus_obj(ui, (col >= 1 && s_tools.btn_mini_enable)
                                             ? s_tools.btn_mini_enable
                                             : s_tools.btn_snd_enable);
#elif ZVP_FEAT_FILE_SHARE
            else if (s_tools.btn_share_open) zvp_ui_set_focus_obj(ui, s_tools.btn_share_open);
#endif
        } else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
            if (col > 0) tools_focus_top(ui, col - 1, is_cfg);
        } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
            if (col + 1 < s_tools.top_col_count) tools_focus_top(ui, col + 1, is_cfg);
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            if (is_cfg) tools_trigger_cfg(col);
            else tools_trigger_primary(rt, col);
        }
        return true;
    }

#if ZVP_FEAT_SOUND
    if (cur == s_tools.btn_snd_enable) {
        if (act_mask & ZVP_ACT_NAV_UP) {
            if (s_tools.top_primary[0]) tools_focus_top(ui, 0, false);
            else zvp_ui_shell_focus_active_tab(ui);
        } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
            zvp_ui_set_focus_obj(ui, s_tools.btn_mini_enable);
        } else if (act_mask & ZVP_ACT_NAV_DOWN) {
            zvp_ui_set_focus_obj(ui, s_tools.btn_snd_prev);
        } else if (act_mask & ZVP_ACT_DIAL_PREV) {
            if (s_tools.top_col_count > 0) tools_focus_top(ui, s_tools.top_col_count - 1, true);
            else zvp_ui_shell_focus_active_tab(ui);
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            trigger_shutter_sound_toggle(rt, "key");
        }
        return true;
    }
    if (cur == s_tools.btn_mini_enable) {
        if (act_mask & ZVP_ACT_NAV_UP) {
            if (s_tools.top_col_count > 1) tools_focus_top(ui, 1, false);
            else if (s_tools.top_primary[0]) tools_focus_top(ui, 0, false);
            else zvp_ui_shell_focus_active_tab(ui);
        } else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
            zvp_ui_set_focus_obj(ui, s_tools.btn_snd_enable);
#if ZVP_FEAT_FILE_SHARE
        } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
            if (s_tools.btn_share_open) zvp_ui_set_focus_obj(ui, s_tools.btn_share_open);
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
            zvp_ui_set_focus_obj(ui, s_tools.btn_snd_prev);
#else
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
            zvp_ui_set_focus_obj(ui, s_tools.btn_snd_prev);
#endif
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            trigger_mini_widget_toggle(rt, "key");
        }
        return true;
    }

    lv_obj_t *const snd_row[3] = { s_tools.btn_snd_prev, s_tools.btn_snd_next, s_tools.btn_snd_test };
    for (int i = 0; i < 3; ++i) {
        if (cur == snd_row[i]) {
            if (act_mask & ZVP_ACT_NAV_UP) {
                int target_col = i < s_tools.top_col_count ? i : (s_tools.top_col_count > 0 ? s_tools.top_col_count - 1 : -1);
                if (target_col >= 0) tools_focus_top(ui, target_col, false);
                else if (i == 0) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_enable);
                else zvp_ui_set_focus_obj(ui, s_tools.btn_mini_enable);
            } else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
                if (i > 0) zvp_ui_set_focus_obj(ui, snd_row[i - 1]);
                else zvp_ui_set_focus_obj(ui, s_tools.btn_mini_enable);
            } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
                if (i < 2) zvp_ui_set_focus_obj(ui, snd_row[i + 1]);
#if ZVP_FEAT_FILE_SHARE
                else if (s_tools.btn_share_open) zvp_ui_set_focus_obj(ui, s_tools.btn_share_open);
#endif
            } else if (act_mask & ZVP_ACT_NAV_ENTER) {
                if (i == 0) zvp_ui_sound_trigger_step(-1, "key");
                else if (i == 1) zvp_ui_sound_trigger_step(1, "key");
                else zvp_ui_sound_trigger_play("key");
            }
            return true;
        }
    }
#endif /* ZVP_FEAT_SOUND */

#if ZVP_FEAT_FILE_SHARE
    if (cur == s_tools.btn_share_open) {
        if (act_mask & ZVP_ACT_NAV_UP) {
            if (s_tools.top_col_count >= 3) tools_focus_top(ui, 2, true);
            else if (s_tools.top_col_count > 0) tools_focus_top(ui, s_tools.top_col_count - 1, true);
            else zvp_ui_shell_focus_active_tab(ui);
        } else if (act_mask & ZVP_ACT_NAV_LEFT) {
#if ZVP_FEAT_SOUND
            zvp_ui_set_focus_obj(ui, s_tools.btn_mini_enable ? s_tools.btn_mini_enable : s_tools.btn_snd_enable);
#else
            if (s_tools.top_col_count > 0) tools_focus_top(ui, s_tools.top_col_count - 1, true);
            else zvp_ui_shell_focus_active_tab(ui);
#endif
        } else if (act_mask & ZVP_ACT_DIAL_PREV) {
#if ZVP_FEAT_SOUND
            zvp_ui_set_focus_obj(ui, s_tools.btn_snd_test ? s_tools.btn_snd_test
                                    : (s_tools.btn_mini_enable ? s_tools.btn_mini_enable : s_tools.btn_snd_enable));
#else
            if (s_tools.top_col_count > 0) tools_focus_top(ui, s_tools.top_col_count - 1, true);
            else zvp_ui_shell_focus_active_tab(ui);
#endif
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            tools_enter_subpage(ui, ZVP_TOOL_SUB_SHARE);
        }
        return true;
    }
#endif
    return false;
}

static void tools_on_leave(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    (void)rt;
#if ZVP_FEAT_FOCUS_BRACKET
    zvp_ui_fb_reset_state();
#endif
#if ZVP_FEAT_FILM_BRACKET
    zvp_ui_fbrk_reset_state();
#endif
#if ZVP_FEAT_DOUBLE_EXP
    zvp_ui_dexp_reset_state();
#endif
    if (s_tools.submode != ZVP_TOOL_SUB_BENTO) {
        tools_enter_subpage(ui, ZVP_TOOL_SUB_BENTO);
    }
}

static void tools_reset_state(void)
{
    s_tools.submode = ZVP_TOOL_SUB_BENTO;
#if ZVP_FEAT_FOCUS_BRACKET
    zvp_ui_fb_reset_state();
#endif
#if ZVP_FEAT_FILM_BRACKET
    zvp_ui_fbrk_reset_state();
#endif
#if ZVP_FEAT_DOUBLE_EXP
    zvp_ui_dexp_reset_state();
#endif
}

const zvp_ui_page_ops_t g_zvp_ui_page_tools = {
    .build             = tools_build,
    .build_layers      = tools_build_layers,
    .refresh           = tools_refresh,
    .sync_overlay      = tools_sync_overlay,
    .get_initial_focus = tools_initial_focus,
    .on_key            = tools_on_key,
    .handle_modal_key  = tools_handle_modal_key,
    .on_leave          = tools_on_leave,
    .reset_state       = tools_reset_state,
};
