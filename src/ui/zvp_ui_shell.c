#include "zvp_ui_internal.h"
#if ZVP_FEAT_ASPECT
#include "zvp_aspect.h"
#endif
#if ZVP_FEAT_PB_FOCUS
#include "zvp_pb_focus.h"
#endif
#if ZVP_FEAT_FOCUS_BRACKET
#include "zvp_focus_bracket.h"
#endif

static const zvp_ui_page_ops_t *const k_page_ops[ZVP_PAGE_COUNT] = {
#if ZVP_UI_HAS_DISPLAY
    &g_zvp_ui_page_display,
#else
    NULL,
#endif
#if ZVP_UI_HAS_IMAGING
    &g_zvp_ui_page_imaging,
#else
    NULL,
#endif
#if ZVP_UI_HAS_TOOLS
    &g_zvp_ui_page_tools,
#else
    NULL,
#endif
    &g_zvp_ui_page_control,
    &g_zvp_ui_page_system,
};

static bool s_submode = false;
static zvp_ui_page_t s_vis_pages[ZVP_PAGE_COUNT];
static int s_vis_page_cnt = 0;

#define ZVP_MENU_WP_PATH "/setting/zvp/wallpaper.bin"
#define ZVP_MENU_WP_W    640u
#define ZVP_MENU_WP_H    428u

static int s_wp_state = 0; /* 0=unloaded, 1=loaded, -1=absent/invalid */
#if !defined(ZVP_HOST_TEST)
static uint8_t *s_wp_buf = NULL;
static lv_image_dsc_t s_wp_dsc;
static uint32_t s_wp_h = ZVP_MENU_WP_H;
#endif

static bool load_menu_wallpaper(void)
{
    if (s_wp_state != 0) {
        return (s_wp_state > 0);
    }
#if defined(ZVP_HOST_TEST)
    s_wp_state = -1;
    return false;
#else
    FILE *fp = fopen(ZVP_MENU_WP_PATH, "rb");
    if (!fp) {
        s_wp_state = -1;
        return false;
    }
    uint8_t hdr[8];
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr)) {
        fclose(fp);
        s_wp_state = -1;
        return false;
    }
    bool is_xrgb = (memcmp(hdr, "ZVP2", 4) == 0);
    bool is_565  = (memcmp(hdr, "ZVPW", 4) == 0);
    if (!is_xrgb && !is_565) {
        fclose(fp);
        s_wp_state = -1;
        zvp_logf("[ui] wallpaper invalid header: %s", ZVP_MENU_WP_PATH);
        return false;
    }
    uint32_t w = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8);
    uint32_t h = (uint32_t)hdr[6] | ((uint32_t)hdr[7] << 8);
    if (w != ZVP_MENU_WP_W || (h != ZVP_MENU_WP_H && h != 480u)) {
        fclose(fp);
        s_wp_state = -1;
        zvp_logf("[ui] wallpaper bad size %ux%u", (unsigned)w, (unsigned)h);
        return false;
    }
    uint32_t bpp = is_xrgb ? 4u : 2u;
    size_t bytes = (size_t)w * (size_t)h * (size_t)bpp;
    uint8_t *buf = (uint8_t *)malloc(bytes);
    if (!buf) {
        fclose(fp);
        s_wp_state = -1;
        zvp_logf("[ui] wallpaper malloc failed (%uB)", (unsigned)bytes);
        return false;
    }
    size_t got = fread(buf, 1, bytes, fp);
    fclose(fp);
    if (got != bytes) {
        free(buf);
        s_wp_state = -1;
        zvp_logf("[ui] wallpaper short read %u/%u", (unsigned)got, (unsigned)bytes);
        return false;
    }
    s_wp_buf = buf;
    s_wp_h = h;
    memset(&s_wp_dsc, 0, sizeof(s_wp_dsc));
    s_wp_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_wp_dsc.header.cf = is_xrgb ? LV_COLOR_FORMAT_XRGB8888 : LV_COLOR_FORMAT_RGB565;
    s_wp_dsc.header.w = w;
    s_wp_dsc.header.h = h;
    s_wp_dsc.header.stride = w * bpp;
    s_wp_dsc.data_size = (uint32_t)bytes;
    s_wp_dsc.data = s_wp_buf;
    s_wp_state = 1;
    zvp_logf("[ui] wallpaper loaded %s %ux%u (%uB)",
             is_xrgb ? "XRGB8888" : "RGB565", (unsigned)w, (unsigned)h, (unsigned)bytes);
    return true;
#endif
}

bool zvp_ui_has_menu_wallpaper(void)
{
    return (s_wp_state > 0);
}

static void init_vis_pages(void)
{
    s_vis_page_cnt = 0;
    for (int i = 0; i < (int)ZVP_PAGE_COUNT; ++i) {
        if (k_page_ops[i]) {
            s_vis_pages[s_vis_page_cnt++] = (zvp_ui_page_t)i;
        }
    }
}

static zvp_ui_page_t default_vis_page(void)
{
    if (s_vis_page_cnt <= 0) {
        init_vis_pages();
    }
    return (s_vis_page_cnt > 0) ? s_vis_pages[0] : ZVP_PAGE_CONTROL;
}

static void update_tab_visuals(zvp_ui_t *ui)
{
    bool has_wp = zvp_ui_has_menu_wallpaper();
    for (int i = 0; i < (int)ZVP_PAGE_COUNT; ++i) {
        bool act = ((int)ui->active_page == i);
        if (ui->tab_btns[i]) {
            zvp_ui_set_bg_color_if_changed(ui->tab_btns[i],
                                           act ? ZVP_COLOR_M1_CARD_ACT : ZVP_COLOR_BG_BLACK);
            zvp_ui_set_bg_opa_if_changed(ui->tab_btns[i],
                                         has_wp ? (act ? 85u : 51u) : (act ? LV_OPA_COVER : LV_OPA_TRANSP));
            zvp_ui_set_border_color_if_changed(ui->tab_btns[i],
                                               act ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE);
            lv_obj_set_style_border_width(ui->tab_btns[i], (has_wp && act) ? 1 : 0, 0);
            lv_obj_set_style_border_opa(ui->tab_btns[i], act ? 221u : 0u, 0);
        }
        if (ui->tab_lbls[i]) {
            zvp_ui_set_text_color_if_changed(ui->tab_lbls[i],
                                             act ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE);
        }
        if (ui->tab_inds[i]) {
            zvp_ui_set_hidden_if_changed(ui->tab_inds[i], !act);
        }
    }
}

static void on_tab_clicked(lv_event_t *e)
{
    zvp_ui_page_t page = (zvp_ui_page_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) {
        return;
    }
    zvp_ui_switch_page(&rt->ui, page);
    if (page < ZVP_PAGE_COUNT && rt->ui.tab_btns[page]) {
        zvp_ui_set_focus_obj(&rt->ui, rt->ui.tab_btns[page]);
    }
}

static void on_close_pill_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) {
        return;
    }
    rt->input.menu_visible = false;
    zvp_runtime_handle_action_mask(ZVP_ACT_CLOSE_MENU);
}

void zvp_ui_shell_set_submode(zvp_ui_t *ui, bool in_subpage)
{
    s_submode = in_subpage;
    if (!ui || !ui->built || !ui->m1_topbar || !ui->m1_body) {
        return;
    }
    if (in_subpage) {
        zvp_ui_set_hidden_if_changed(ui->m1_topbar, true);
        zvp_ui_set_pos_if_changed(ui->m1_body, 0, 0);
        zvp_ui_set_size_if_changed(ui->m1_body, ZVP_SCREEN_WIDTH, 428);
    } else {
        zvp_ui_set_hidden_if_changed(ui->m1_topbar, false);
        zvp_ui_set_pos_if_changed(ui->m1_body, 0, 56);
        zvp_ui_set_size_if_changed(ui->m1_body, ZVP_SCREEN_WIDTH, 372);
    }
}

bool zvp_ui_shell_is_submode(const zvp_ui_t *ui)
{
    (void)ui;
    return s_submode;
}

void zvp_ui_set_workbench_active(zvp_ui_t *ui, bool active)
{
    if (!ui || !ui->built) {
        return;
    }
    ui->workbench_mode = active;
    zvp_runtime_t *rt = zvp_runtime_get();
    bool menu_open = rt && rt->input.menu_visible;
    if (ui->m1_shell) {
        zvp_ui_set_hidden_if_changed(ui->m1_shell, (!menu_open || active));
    }
    zvp_ui_sync_overlay(ui);
}

void zvp_ui_shell_focus_active_tab(zvp_ui_t *ui)
{
    if (!ui || !ui->built || s_submode) {
        return;
    }
    if (ui->active_page < ZVP_PAGE_COUNT && ui->tab_btns[ui->active_page]) {
        zvp_ui_set_focus_obj(ui, ui->tab_btns[ui->active_page]);
    }
}

static void ensure_overlay_root(zvp_ui_t *ui)
{
    if (ui->scr) {
        return;
    }
    ui->scr = lv_screen_active();
    lv_obj_set_style_bg_opa(ui->scr, 0, 0);
    lv_obj_set_style_bg_color(ui->scr, lv_color_black(), 0);
    lv_obj_set_style_border_width(ui->scr, 0, 0);
    lv_obj_set_style_pad_all(ui->scr, 0, 0);
    lv_obj_set_scrollbar_mode(ui->scr, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(ui->scr, LV_OBJ_FLAG_SCROLLABLE);
}

void zvp_ui_build(zvp_ui_t *ui)
{
    if (!ui || ui->built) {
        return;
    }

    static const char *const k_tab_labels[ZVP_PAGE_COUNT] = {
        ZVP_TR("显示", "Display", "Màn", "表示", "จอภาพ", "Layar", "顯示"),
        ZVP_TR("影像", "Image", "Ảnh", "画質", "ภาพ", "Foto", "影像"),
        ZVP_TR("工具", "Tools", "Công", "ツール", "เครื่องมือ", "Alat", "工具"),
        ZVP_TR("操控", "Control", "Phím", "操作", "ควบคุม", "Kontrol", "操控"),
        ZVP_TR("系统", "System", "Hệ", "システム", "ระบบ", "Sistem", "系統"),
    };

    s_submode = false;
    ui->workbench_mode = false;

    ensure_overlay_root(ui);

    ui->input_group = lv_group_create();
    lv_group_set_wrap(ui->input_group, true);

    /* M1 主菜单外壳：避让原厂底栏 y=428..479 */
    bool has_wp = load_menu_wallpaper();
    ui->m1_shell = lv_obj_create(ui->scr);
    lv_obj_set_pos(ui->m1_shell, 0, 0);
    lv_obj_set_size(ui->m1_shell, ZVP_SCREEN_WIDTH, 428);
    lv_obj_set_style_bg_color(ui->m1_shell, has_wp ? ZVP_COLOR_BG_BLACK : ZVP_COLOR_M1_CANVAS, 0);
    lv_obj_set_style_bg_opa(ui->m1_shell, has_wp ? LV_OPA_COVER : ZVP_UI_OPA_M1_CANVAS, 0);
    lv_obj_set_style_border_width(ui->m1_shell, 0, 0);
    lv_obj_set_style_radius(ui->m1_shell, 0, 0);
    lv_obj_set_style_pad_all(ui->m1_shell, 0, 0);
    lv_obj_set_style_shadow_width(ui->m1_shell, 0, 0);
    lv_obj_set_scrollbar_mode(ui->m1_shell, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(ui->m1_shell, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(ui->m1_shell, LV_OBJ_FLAG_HIDDEN);

#if !defined(ZVP_HOST_TEST)
    if (has_wp) {
        lv_obj_t *wp_img = lv_image_create(ui->m1_shell);
        lv_image_set_src(wp_img, &s_wp_dsc);
        lv_obj_set_pos(wp_img, 0, (s_wp_h > 428u) ? -((int32_t)(s_wp_h - 428u) / 2) : 0);
        lv_obj_set_size(wp_img, (int32_t)ZVP_MENU_WP_W, (int32_t)s_wp_h);
        lv_obj_clear_flag(wp_img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_move_background(wp_img);
    }
#endif

    /* 顶部 5 分类标签栏 (640x56)：有壁纸时完全去掉黑色遮罩，通透悬浮胶囊 */
    ui->m1_topbar = lv_obj_create(ui->m1_shell);
    lv_obj_set_pos(ui->m1_topbar, 0, 0);
    lv_obj_set_size(ui->m1_topbar, ZVP_SCREEN_WIDTH, 56);
    lv_obj_set_style_bg_color(ui->m1_topbar, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(ui->m1_topbar, has_wp ? 0u : LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ui->m1_topbar, 0, 0);
    lv_obj_set_style_radius(ui->m1_topbar, 0, 0);
    lv_obj_set_style_pad_all(ui->m1_topbar, 0, 0);
    lv_obj_set_style_shadow_width(ui->m1_topbar, 0, 0);
    lv_obj_clear_flag(ui->m1_topbar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *top_sep = lv_obj_create(ui->m1_topbar);
    lv_obj_set_pos(top_sep, 0, 55);
    lv_obj_set_size(top_sep, ZVP_SCREEN_WIDTH, 1);
    lv_obj_set_style_bg_color(top_sep, has_wp ? ZVP_COLOR_WHITE : ZVP_COLOR_M1_DIVIDER, 0);
    lv_obj_set_style_bg_opa(top_sep, has_wp ? 34u : LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(top_sep, 0, 0);
    lv_obj_clear_flag(top_sep, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    init_vis_pages();
    int tab_x0 = 14;
    int tab_w = (s_vis_page_cnt <= 3) ? 140 : ((s_vis_page_cnt == 4) ? 120 : 100);
    int tab_step = (s_vis_page_cnt <= 3) ? 148 : ((s_vis_page_cnt == 4) ? 124 : 102);

    for (int i = 0; i < (int)ZVP_PAGE_COUNT; ++i) {
        ui->tab_btns[i] = NULL;
        ui->tab_lbls[i] = NULL;
        ui->tab_inds[i] = NULL;
    }

    for (int v = 0; v < s_vis_page_cnt; ++v) {
        int i = (int)s_vis_pages[v];
        lv_obj_t *tb = lv_button_create(ui->m1_topbar);
        lv_obj_set_pos(tb, tab_x0 + v * tab_step, 6);
        lv_obj_set_size(tb, tab_w, 48);
        lv_obj_set_style_bg_color(tb, ZVP_COLOR_BG_BLACK, 0);
        lv_obj_set_style_bg_opa(tb, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(tb, ZVP_COLOR_M1_BTN_BG, LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(tb, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(tb, 0, 0);
        lv_obj_set_style_radius(tb, 8, 0);
        lv_obj_set_style_pad_all(tb, 0, 0);
        lv_obj_set_style_shadow_width(tb, 0, 0);
        lv_obj_clear_flag(tb, LV_OBJ_FLAG_SCROLLABLE);
        zvp_ui_apply_focus_ring(tb);
        lv_obj_add_event_cb(tb, on_tab_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *lbl = zvp_ui_make_label(tb, k_tab_labels[i], &zvp_font_zh20, ZVP_COLOR_TEXT_SUB);
        lv_obj_center(lbl);

        lv_obj_t *ind = lv_obj_create(tb);
        lv_obj_set_pos(ind, 20, 44);
        lv_obj_set_size(ind, tab_w - 40, 3);
        lv_obj_set_style_bg_color(ind, ZVP_COLOR_FOCUS_AMBER, 0);
        lv_obj_set_style_bg_opa(ind, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(ind, 0, 0);
        lv_obj_set_style_radius(ind, 2, 0);
        lv_obj_clear_flag(ind, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(ind, LV_OBJ_FLAG_HIDDEN);

        ui->tab_btns[i] = tb;
        ui->tab_lbls[i] = lbl;
        ui->tab_inds[i] = ind;
    }

    /* 右侧 [C1 ×] 关闭按钮（放大并内收避开边缘死区） */
    ui->btn_close_pill = lv_button_create(ui->m1_topbar);
    lv_obj_set_pos(ui->btn_close_pill, 532, 8);
    lv_obj_set_size(ui->btn_close_pill, 94, 44);
    zvp_ui_style_m1_mini_btn(ui->btn_close_pill, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(ui->btn_close_pill, on_close_pill_clicked, LV_EVENT_CLICKED, NULL);
    /* 关闭按钮仅显示纯 ×（呼出键已可自定义，不再固定提示 C1） */
    lv_obj_t *cl_lbl = zvp_ui_make_label(ui->btn_close_pill, "×", &zvp_font_zh24, ZVP_COLOR_WHITE);
    lv_obj_center(cl_lbl);

    /* Bento / 子页主体区 (0, 56, 640, 372) */
    ui->m1_body = lv_obj_create(ui->m1_shell);
    lv_obj_set_pos(ui->m1_body, 0, 56);
    lv_obj_set_size(ui->m1_body, ZVP_SCREEN_WIDTH, 372);
    lv_obj_set_style_bg_opa(ui->m1_body, 0, 0);
    lv_obj_set_style_border_width(ui->m1_body, 0, 0);
    lv_obj_set_style_radius(ui->m1_body, 0, 0);
    lv_obj_set_style_pad_all(ui->m1_body, 0, 0);
    lv_obj_set_style_shadow_width(ui->m1_body, 0, 0);
    lv_obj_set_scrollbar_mode(ui->m1_body, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(ui->m1_body, LV_OBJ_FLAG_SCROLLABLE);

    zvp_ui_page_t def_page = default_vis_page();
    for (int i = 0; i < (int)ZVP_PAGE_COUNT; ++i) {
        if (!k_page_ops[i]) {
            ui->pages[i] = NULL;
            continue;
        }
        lv_obj_t *pg = lv_obj_create(ui->m1_body);
        lv_obj_set_pos(pg, 0, 0);
        lv_obj_set_size(pg, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_opa(pg, 0, 0);
        lv_obj_set_style_border_width(pg, 0, 0);
        lv_obj_set_style_pad_all(pg, 0, 0);
        lv_obj_set_scrollbar_mode(pg, LV_SCROLLBAR_MODE_OFF);
        lv_obj_clear_flag(pg, LV_OBJ_FLAG_SCROLLABLE);
        if (i != (int)def_page) {
            lv_obj_add_flag(pg, LV_OBJ_FLAG_HIDDEN);
        }
        ui->pages[i] = pg;
    }

    for (int i = 0; i < (int)ZVP_PAGE_COUNT; ++i) {
        if (k_page_ops[i] && k_page_ops[i]->build) {
            k_page_ops[i]->build(ui, ui->pages[i]);
        }
    }

    /* 独立透明层（透明工作台 / 运行态 HUD / Toast） */
    for (int i = 0; i < (int)ZVP_PAGE_COUNT; ++i) {
        if (k_page_ops[i] && k_page_ops[i]->build_layers) {
            k_page_ops[i]->build_layers(ui, ui->scr);
        }
    }

    /* 独立拍摄常驻浮窗 */
#if ZVP_FEAT_SOUND
    zvp_ui_overlay_mini_build(ui, ui->scr);
#endif
#if ZVP_FEAT_PALETTE
    zvp_ui_overlay_palette_build(ui, ui->scr);
#endif
#if ZVP_FEAT_LUT
    zvp_ui_overlay_lut_drawer_build(ui, ui->scr);
#endif
#if ZVP_FEAT_PB_FOCUS
    zvp_ui_overlay_pb_focus_build(ui, ui->scr);
#endif
#if ZVP_FEAT_RACK_FOCUS
    zvp_ui_overlay_rack_build(ui, ui->scr);
#endif
    zvp_ui_overlay_status_build(ui, ui->scr);

    ui->active_page = def_page;
    ui->built = true;
    update_tab_visuals(ui);
    zvp_ui_shell_focus_active_tab(ui);
    zvp_ui_refresh(ui);
    zvp_ui_sync_overlay(ui);
}

void zvp_ui_switch_page(zvp_ui_t *ui, zvp_ui_page_t page)
{
    if (!ui || !ui->built || page >= ZVP_PAGE_COUNT || !k_page_ops[page]) {
        return;
    }
    if (ui->active_page != page && ui->active_page < ZVP_PAGE_COUNT && k_page_ops[ui->active_page]) {
        const zvp_ui_page_ops_t *prev_ops = k_page_ops[ui->active_page];
        zvp_runtime_t *rt = zvp_runtime_get();
        if (prev_ops->on_leave) {
            prev_ops->on_leave(ui, rt);
        }
    }

    ui->active_page = page;
    zvp_ui_shell_set_submode(ui, false);
    zvp_ui_set_workbench_active(ui, false);
    for (int i = 0; i < (int)ZVP_PAGE_COUNT; ++i) {
        if (!ui->pages[i]) {
            continue;
        }
        zvp_ui_set_hidden_if_changed(ui->pages[i], ((int)page != i));
    }
    update_tab_visuals(ui);
    zvp_ui_refresh(ui);
}

void zvp_ui_refresh(zvp_ui_t *ui)
{
    if (!ui || !ui->built) {
        return;
    }
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) {
        return;
    }

    if (rt->input.menu_visible) {
        if (ui->active_page < ZVP_PAGE_COUNT && k_page_ops[ui->active_page] &&
            k_page_ops[ui->active_page]->refresh) {
            k_page_ops[ui->active_page]->refresh(ui, rt);
        }
    } else {
#if ZVP_FEAT_ASPECT && ZVP_UI_HAS_DISPLAY
        if (rt->aspect.enabled && k_page_ops[ZVP_PAGE_DISPLAY] &&
            k_page_ops[ZVP_PAGE_DISPLAY]->refresh) {
            k_page_ops[ZVP_PAGE_DISPLAY]->refresh(ui, rt);
        }
#endif
#if ZVP_FEAT_SOUND
        if (rt->mini_widget_enabled) {
            zvp_ui_overlay_mini_refresh(ui, rt);
        }
#endif
#if ZVP_FEAT_PALETTE
        if (rt->palette.enabled) {
            zvp_ui_overlay_palette_refresh(ui, rt);
        }
#endif
#if ZVP_FEAT_LUT
        if (rt->input.lut_drawer_open) {
            zvp_ui_overlay_lut_drawer_refresh(ui, rt);
        } else {
            zvp_ui_overlay_lut_badge_refresh(ui, rt);
        }
#elif ZVP_FEAT_FILE_SHARE
        zvp_ui_overlay_lut_badge_refresh(ui, rt);
#endif
#if ZVP_FEAT_ZOOM_LEVER
        if (rt->temp_display_enabled || rt->zoom_focus_hud_until_ms != 0u ||
            rt->rack_msg_until_ms != 0u || rt->rack_running) {
            zvp_ui_overlay_status_refresh(ui, rt);
        }
#if ZVP_FEAT_RACK_FOCUS
        if (rt->rack_hud_visible) {
            zvp_ui_overlay_rack_refresh(ui, rt);
        }
#endif
#else
        if (rt->temp_display_enabled) {
            zvp_ui_overlay_status_refresh(ui, rt);
        }
#endif
#if ZVP_FEAT_FOCUS_BRACKET
        if (zvp_fb_is_running(&rt->fb) && k_page_ops[ZVP_PAGE_TOOLS] &&
            k_page_ops[ZVP_PAGE_TOOLS]->refresh) {
            k_page_ops[ZVP_PAGE_TOOLS]->refresh(ui, rt);
        }
#endif
#if ZVP_FEAT_FILM_BRACKET
        if (zvp_fbrk_is_active(&rt->fbrk) && k_page_ops[ZVP_PAGE_TOOLS] &&
            k_page_ops[ZVP_PAGE_TOOLS]->refresh) {
            k_page_ops[ZVP_PAGE_TOOLS]->refresh(ui, rt);
        }
#endif
#if ZVP_FEAT_DOUBLE_EXP
        if (zvp_dexp_is_active(&rt->dexp) && k_page_ops[ZVP_PAGE_TOOLS] &&
            k_page_ops[ZVP_PAGE_TOOLS]->refresh) {
            k_page_ops[ZVP_PAGE_TOOLS]->refresh(ui, rt);
        }
#endif
#if ZVP_FEAT_POSE_GUIDE
        if (zvp_pose_is_active(&rt->pose)) {
            zvp_ui_pose_bars_refresh(ui, rt);
        }
#endif
    }
    zvp_ui_sync_overlay(ui);
}

#if ZVP_FEAT_ZOOM_LEVER
static void ensure_mode_dial_view(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    if (!ui->mode_dial_view_ready && ui->scr) {
        zvp_mode_dial_view_init(&ui->mode_dial_view, ui->scr);
        zvp_mode_dial_view_set_scenes(&ui->mode_dial_view, rt->mode_dial.scenes);
        ui->mode_dial_view_ready = true;
    }
}

/* Warm only the hidden dial on the UI thread, after the standby checks. */
void zvp_ui_prepare_mode_dial(zvp_ui_t *ui)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!ui || !rt || !rt->bridge.canvas_ready || rt->input.mode_dial_visible) return;
    bool cold = !rt->lvgl.initialized;
    if (cold && zvp_lvgl_port_init(&rt->lvgl, &rt->bridge) != 0) return;
    ensure_overlay_root(ui);
    ensure_mode_dial_view(ui, rt);
    if (ui->mode_dial_view_ready) {
        /* Once, while the dial is hidden: the stock PP tags come from the
         * camera's own icon font (about 0.6 MB, kept in memory for the strip). */
        if (!ui->mode_dial_view.icons_tried) {
            bool icons = zvp_mode_dial_view_load_icons(&ui->mode_dial_view, ZVP_DIAL_ICON_FONT_PATH);
            zvp_logf("[mode_dial] stock PP tags %s: %s", icons ? "loaded" : "unavailable, drawn tags",
                     ZVP_DIAL_ICON_FONT_PATH);
        }
        if (cold) lv_refr_now(rt->lvgl.disp);
    }
}

static void sync_mode_dial_visual(zvp_ui_t *ui, zvp_runtime_t *rt, bool show, uint64_t now_ms)
{
    if (show) ensure_mode_dial_view(ui, rt);
    if (!ui->mode_dial_view_ready) {
        return;
    }
    if (show) {
        bool mini_on = false;
        bool pal_on = false;
        bool asp_on = false;
#if ZVP_FEAT_SOUND
        mini_on = rt->mini_widget_enabled;
#endif
#if ZVP_FEAT_PALETTE
        pal_on = rt->palette.enabled;
#endif
#if ZVP_FEAT_ASPECT
        asp_on = zvp_aspect_should_display(&rt->aspect, false);
#endif
        ui->mode_dial_view.standalone = !mini_on && !pal_on && !asp_on;
        zvp_mode_dial_view_raise(&ui->mode_dial_view);
        zvp_mode_dial_view_sync(&ui->mode_dial_view, &rt->mode_dial.dial, now_ms,
                                ZVP_SCREEN_WIDTH, ZVP_SCREEN_HEIGHT);
    } else {
        zvp_mode_dial_view_hide(&ui->mode_dial_view);
    }
}

void zvp_ui_sync_mode_dial(zvp_ui_t *ui, uint64_t now_ms)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!ui || !rt || !ui->scr) {
        return;
    }
    bool show = !rt->input.menu_visible && rt->input.mode_dial_visible;
    if (show && ui->mode_dial_view_ready) {
        zvp_mode_dial_view_sync(&ui->mode_dial_view, &rt->mode_dial.dial, now_ms,
                                ZVP_SCREEN_WIDTH, ZVP_SCREEN_HEIGHT);
    } else {
        sync_mode_dial_visual(ui, rt, show, now_ms);
    }
}
#endif /* ZVP_FEAT_ZOOM_LEVER */

void zvp_ui_sync_overlay(zvp_ui_t *ui)
{
    if (!ui) {
        return;
    }
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) {
        return;
    }

    bool show_menu = rt->input.menu_visible;
#if ZVP_FEAT_LUT
    bool drawer_open = rt->input.lut_drawer_open;
#else
    bool drawer_open = false;
#endif
    bool show_drawer = (!show_menu && drawer_open);

    bool asp_pb = false;
#if ZVP_FEAT_ASPECT
    asp_pb = rt->aspect.hw.camera_in_playback;
#endif
    bool pb_open = asp_pb || rt->input.playback_active;
#if ZVP_FEAT_PB_FOCUS
    /* 回放对焦框严格限定仅在回放照片页面显示，绝不泄漏到拍摄取景画面 */
    int pb_x = 0, pb_y = 0, pb_w = 0, pb_h = 0;
    bool show_pb_focus = (!show_menu && !show_drawer && pb_open) &&
                         zvp_pb_focus_screen_rect(&pb_x, &pb_y, &pb_w, &pb_h);
#else
    bool show_pb_focus = false;
#endif

#if ZVP_FEAT_SOUND
    bool show_mini = (!show_menu && !show_drawer && !pb_open && rt->mini_widget_enabled);
#else
    bool show_mini = false;
#endif
#if ZVP_FEAT_PALETTE
    bool show_pal = (!show_menu && !show_drawer && !pb_open && rt->palette.enabled);
    bool show_pal_picker = zvp_ui_overlay_palette_picker_open(show_pal);
#else
    bool show_pal = false;
    bool show_pal_picker = false;
#endif
    bool show_toast = false;
    bool show_fb_hud = false;
    bool show_fbrk_hud = false;
    bool show_dexp_hud = false;
    bool show_dexp_ghost = false;
    bool show_pose = false;
    (void)pb_open;

#if ZVP_FEAT_SAFETY_SHUTTER
    show_toast = (!show_menu && !show_drawer && rt->safety_toast_until_ms != 0u);
#endif
#if ZVP_FEAT_FOCUS_BRACKET
    show_fb_hud = (!show_menu && !show_drawer && !pb_open && zvp_fb_is_running(&rt->fb));
#endif
#if ZVP_FEAT_FILM_BRACKET
    show_fbrk_hud = (!show_menu && !show_drawer && !pb_open && zvp_fbrk_is_active(&rt->fbrk));
#endif
#if ZVP_FEAT_DOUBLE_EXP
    show_dexp_hud = (!show_menu && !show_drawer && !pb_open && zvp_dexp_is_active(&rt->dexp));
    show_dexp_ghost = (!show_menu && !show_drawer && !pb_open && zvp_dexp_ghost_visible(&rt->dexp));
#endif
#if ZVP_FEAT_POSE_GUIDE
    show_pose = zvp_ui_pose_overlay_should_show(ui, rt);
#endif
    bool show_temp = (!show_menu && !show_drawer && rt->temp_display_enabled &&
                      rt->temp_valid);
#if ZVP_FEAT_REC_LOCK
    bool show_awbl = (!show_menu && !show_drawer && !pb_open &&
                      !(rt->badge_hide_mask & ZVP_BADGE_HIDE_AWBL) &&
                      zvp_rec_lock_is_awb_locked(&rt->rec_lock));
#else
    bool show_awbl = false;
#endif
#if ZVP_FEAT_FILE_SHARE
    bool show_share_ov = (!show_menu && !show_drawer &&
                          ((pb_open && (rt->share.pb_toast_until_ms != 0u ||
                                        rt->share.pb_batch_count > 0u)) ||
                           (!pb_open &&
                            !(rt->badge_hide_mask & ZVP_BADGE_HIDE_SHARE) &&
                            (rt->share.busy ||
                             (rt->share.desired_enabled && rt->share.state != ZVP_SHARE_OFF)))));
#else
    bool show_share_ov = false;
#endif
#if ZVP_FEAT_RACK_FOCUS
    bool show_rack = (!show_menu && !show_drawer && !pb_open && !show_pose && rt->rack_hud_visible);
#else
    bool show_rack = false;
#endif
#if ZVP_FEAT_ZOOM_LEVER
    bool show_zfocus = (!show_menu && !show_drawer && !pb_open &&
                        (rt->zoom_focus_hud_until_ms != 0u ||
                         (!show_rack && (rt->rack_running || rt->rack_msg_until_ms != 0u))));
#else
    bool show_zfocus = false;
#endif
    bool show_status = show_temp || show_awbl || show_zfocus;

#if ZVP_FEAT_ASPECT
    bool show_aspect = zvp_aspect_should_display(&rt->aspect,
                                                 (show_menu && !ui->workbench_mode) || show_drawer);
#else
    bool show_aspect = false;
#endif

    /* 虚拟模式拨盘浮层：菜单关闭时单独显示（不需要构建整套菜单页） */
#if ZVP_FEAT_ZOOM_LEVER
    bool show_dial = (!show_menu) && rt->input.mode_dial_visible;
#else
    bool show_dial = false;
#endif
#if ZVP_FEAT_LUT
    bool show_lut_only = (!show_menu && !show_drawer && !pb_open && !show_pal && !show_dial &&
                          !show_rack && !(rt->badge_hide_mask & ZVP_BADGE_HIDE_LUT) &&
                          rt->lut.active_sel > 0u && rt->lut.active_sel < rt->lut.num_slots);
#else
    bool show_lut_only = false;
#endif
#if ZVP_FEAT_FILTER_LOG && ZVP_FEAT_PB_FOCUS
    bool show_pb_lut = (!show_menu && !show_drawer && pb_open && !show_dial &&
                        !(rt->badge_hide_mask & ZVP_BADGE_HIDE_PB_LUT));
#else
    bool show_pb_lut = false;
#endif
    bool show_shots_ov = (!show_menu && !show_drawer && !pb_open && !show_pal && !show_dial &&
                          !(rt->badge_hide_mask & ZVP_BADGE_HIDE_SHOTS));
    bool show_lut_badge = show_lut_only || (!show_pal && !show_dial && show_share_ov) ||
                          show_shots_ov || show_pb_lut;

    bool need_overlay = show_menu || show_drawer || show_mini || show_pal || show_pal_picker ||
                        show_aspect || show_toast || show_pb_focus || show_fb_hud || show_fbrk_hud ||
                        show_dexp_hud || show_dexp_ghost || show_pose || show_rack || show_status ||
                        show_lut_badge;
    static bool s_was_overlay = false;

    if (need_overlay || show_dial) {
        if (zvp_bridge_ensure_canvas(&rt->bridge) == 0) {
            if (!rt->lvgl.initialized) {
                (void)zvp_lvgl_port_init(&rt->lvgl, &rt->bridge);
            }
            if (rt->lvgl.initialized && !ui->built) {
                if (show_menu || show_drawer || show_mini || show_pal ||
                    show_aspect || show_toast || show_fb_hud || show_fbrk_hud ||
                    show_dexp_hud || show_dexp_ghost || show_pose || show_rack || show_status ||
                    show_lut_badge) {
                    zvp_ui_build(ui);
#if ZVP_FEAT_PB_FOCUS
                } else if (need_overlay) {
                    zvp_ui_overlay_pb_focus_build(ui, lv_screen_active());
#endif
                } else {
                    /* 仅拨盘浮层：不构建菜单页，只把根屏幕设为透明 */
                    ensure_overlay_root(ui);
                }
            }
            if (ui->built) {
                static bool s_prev_menu_vis = false;
                static bool s_prev_drw_vis = false;
                bool closed_big_panel = (s_prev_menu_vis && !show_menu) ||
                                        (s_prev_drw_vis && !show_drawer);
                s_prev_menu_vis = show_menu;
                s_prev_drw_vis = show_drawer;

                if (ui->m1_shell) {
                    zvp_ui_set_hidden_if_changed(ui->m1_shell, (!show_menu || ui->workbench_mode));
                }
#if ZVP_FEAT_SOUND
                zvp_ui_overlay_mini_sync(ui, show_mini);
#endif
#if ZVP_FEAT_PALETTE
                zvp_ui_overlay_palette_sync(ui, show_pal, show_pal_picker);
#endif
#if ZVP_FEAT_LUT
                zvp_ui_overlay_lut_drawer_sync(ui, rt, show_drawer);
#endif
#if ZVP_FEAT_PB_FOCUS
                zvp_ui_overlay_pb_focus_sync(ui, show_pb_focus, pb_x, pb_y, pb_w, pb_h);
#endif
#if ZVP_FEAT_RACK_FOCUS
                zvp_ui_overlay_rack_sync(ui, show_rack);
#endif
                zvp_ui_overlay_status_sync(ui, show_status, rt);
#if ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
                zvp_ui_overlay_lut_badge_sync(ui, show_lut_badge, rt);
#endif
                for (int i = 0; i < (int)ZVP_PAGE_COUNT; ++i) {
                    if (k_page_ops[i] && k_page_ops[i]->sync_overlay) {
                        k_page_ops[i]->sync_overlay(ui, rt);
                    }
                }
#if ZVP_FEAT_ZOOM_LEVER
                sync_mode_dial_visual(ui, rt, show_dial, zvp_monotonic_ms());
#endif
                /* 关闭菜单/抽屉但仍有常驻角标(WF/LUT/温度)时，status_only 会跳过 LVGL 重绘，
                 * 必须立即清画布并整屏重绘一次，彻底杜绝暗色遮罩残影留在拍摄/视频/回放画面上 */
                if (closed_big_panel) {
                    zvp_bridge_clear_canvas(&rt->bridge);
                    if (ui->scr) {
                        lv_obj_invalidate(ui->scr);
                    }
                    if (rt->lvgl.disp) {
                        lv_refr_now(rt->lvgl.disp);
                    }
                }
            } else {
#if ZVP_FEAT_PB_FOCUS
                zvp_ui_overlay_pb_focus_sync(ui, show_pb_focus, pb_x, pb_y, pb_w, pb_h);
#endif
#if ZVP_FEAT_RACK_FOCUS
                zvp_ui_overlay_rack_sync(ui, show_rack);
#endif
                zvp_ui_overlay_status_sync(ui, show_status, rt);
#if ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
                zvp_ui_overlay_lut_badge_sync(ui, show_lut_badge, rt);
#endif
#if ZVP_FEAT_ZOOM_LEVER
                sync_mode_dial_visual(ui, rt, show_dial, zvp_monotonic_ms());
#endif
            }
        }
        zvp_input_set_mini_widget(&rt->input, show_mini,
                                  ZVP_MINI_WIDGET_X, ZVP_MINI_WIDGET_Y,
                                  ZVP_MINI_WIDGET_W, ZVP_MINI_WIDGET_H);
        zvp_input_set_extra_float(&rt->input, 0u, show_pal,
                                  ZVP_PAL_WIN_X, ZVP_PAL_WIN_Y,
                                  ZVP_PAL_WIN_W, ZVP_PAL_WIN_H);
        zvp_input_set_extra_float(&rt->input, 1u, show_pal_picker,
                                  ZVP_PAL_PICKER_X, ZVP_PAL_PICKER_Y,
                                  ZVP_PAL_PICKER_W, ZVP_PAL_PICKER_H);
        zvp_input_set_extra_float(&rt->input, 2u,
                                  show_fb_hud || show_dexp_hud || show_fbrk_hud,
                                  show_fb_hud ? ZVP_FB_HUD_X
                                              : (show_dexp_hud ? ZVP_DEXP_HUD_X : ZVP_FBRK_HUD_X),
                                  show_fb_hud ? ZVP_FB_HUD_Y
                                              : (show_dexp_hud ? ZVP_DEXP_HUD_Y : ZVP_FBRK_HUD_Y),
                                  show_fb_hud ? ZVP_FB_HUD_W
                                              : (show_dexp_hud ? ZVP_DEXP_HUD_W : ZVP_FBRK_HUD_W),
                                  show_fb_hud ? ZVP_FB_HUD_H
                                              : (show_dexp_hud ? ZVP_DEXP_HUD_H : ZVP_FBRK_HUD_H));
#if ZVP_FEAT_ZOOM_LEVER
        zvp_input_set_extra_float(&rt->input, 3u, show_rack,
                                  ZVP_RACK_HUD_X, ZVP_RACK_HUD_Y,
                                  ZVP_RACK_HUD_W, ZVP_RACK_HUD_H);
#else
        zvp_input_set_extra_float(&rt->input, 3u, false,
                                  ZVP_FBRK_HUD_X, ZVP_FBRK_HUD_Y,
                                  ZVP_FBRK_HUD_W, ZVP_FBRK_HUD_H);
#endif
#if ZVP_FEAT_POSE_GUIDE
        /* 零浮窗纯净取景态：拍摄界面不占任何触控热区（slots 4..6 全关），同步输入接管标志 */
        zvp_input_set_pose_runtime_flags(&rt->input, show_pose,
                                         rt->pose.cfg.rocker_switch != 0u,
                                         rt->pose.cfg.param_fade != 0u);
        zvp_input_set_extra_float(&rt->input, 4u, false,
                                  ZVP_POSE_TOP_BAR_X, ZVP_POSE_TOP_BAR_Y,
                                  ZVP_POSE_TOP_BAR_W, ZVP_POSE_TOP_BAR_H);
        zvp_input_set_extra_float(&rt->input, 5u, false,
                                  ZVP_POSE_BOT_BAR_X, ZVP_POSE_BOT_BAR_Y,
                                  ZVP_POSE_BOT_BAR_W, ZVP_POSE_BOT_BAR_H);
        zvp_input_set_extra_float(&rt->input, 6u, false,
                                  ZVP_POSE_PICKER_X, ZVP_POSE_PICKER_Y,
                                  ZVP_POSE_PICKER_W, ZVP_POSE_PICKER_H);
#endif
        zvp_bridge_set_overlay_visible(&rt->bridge, true);
        s_was_overlay = true;
    } else {
        zvp_input_set_mini_widget(&rt->input, false,
                                  ZVP_MINI_WIDGET_X, ZVP_MINI_WIDGET_Y,
                                  ZVP_MINI_WIDGET_W, ZVP_MINI_WIDGET_H);
        zvp_input_set_extra_float(&rt->input, 0u, false,
                                  ZVP_PAL_WIN_X, ZVP_PAL_WIN_Y,
                                  ZVP_PAL_WIN_W, ZVP_PAL_WIN_H);
        zvp_input_set_extra_float(&rt->input, 1u, false,
                                  ZVP_PAL_PICKER_X, ZVP_PAL_PICKER_Y,
                                  ZVP_PAL_PICKER_W, ZVP_PAL_PICKER_H);
        zvp_input_set_extra_float(&rt->input, 2u, false,
                                  ZVP_FB_HUD_X, ZVP_FB_HUD_Y,
                                  ZVP_FB_HUD_W, ZVP_FB_HUD_H);
#if ZVP_FEAT_ZOOM_LEVER
        zvp_input_set_extra_float(&rt->input, 3u, show_rack,
                                  ZVP_RACK_HUD_X, ZVP_RACK_HUD_Y,
                                  ZVP_RACK_HUD_W, ZVP_RACK_HUD_H);
#else
        zvp_input_set_extra_float(&rt->input, 3u, false,
                                  ZVP_FBRK_HUD_X, ZVP_FBRK_HUD_Y,
                                  ZVP_FBRK_HUD_W, ZVP_FBRK_HUD_H);
#endif
#if ZVP_FEAT_POSE_GUIDE
        zvp_input_set_pose_runtime_flags(&rt->input, false,
                                         rt->pose.cfg.rocker_switch != 0u,
                                         rt->pose.cfg.param_fade != 0u);
        zvp_input_set_extra_float(&rt->input, 4u, false,
                                  ZVP_POSE_TOP_BAR_X, ZVP_POSE_TOP_BAR_Y,
                                  ZVP_POSE_TOP_BAR_W, ZVP_POSE_TOP_BAR_H);
        zvp_input_set_extra_float(&rt->input, 5u, false,
                                  ZVP_POSE_BOT_BAR_X, ZVP_POSE_BOT_BAR_Y,
                                  ZVP_POSE_BOT_BAR_W, ZVP_POSE_BOT_BAR_H);
        zvp_input_set_extra_float(&rt->input, 6u, false,
                                  ZVP_POSE_PICKER_X, ZVP_POSE_PICKER_Y,
                                  ZVP_POSE_PICKER_W, ZVP_POSE_PICKER_H);
#endif
        if (ui->built) {
            if (ui->m1_shell) {
                lv_obj_add_flag(ui->m1_shell, LV_OBJ_FLAG_HIDDEN);
            }
#if ZVP_FEAT_SOUND
            zvp_ui_overlay_mini_sync(ui, false);
#endif
#if ZVP_FEAT_PALETTE
            zvp_ui_overlay_palette_sync(ui, false, false);
#endif
#if ZVP_FEAT_LUT
            zvp_ui_overlay_lut_drawer_sync(ui, rt, false);
#endif
#if ZVP_FEAT_PB_FOCUS
            zvp_ui_overlay_pb_focus_sync(ui, false, 0, 0, 0, 0);
#endif
#if ZVP_FEAT_RACK_FOCUS
            zvp_ui_overlay_rack_sync(ui, false);
#endif
            zvp_ui_overlay_status_sync(ui, false, rt);
#if ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
            zvp_ui_overlay_lut_badge_sync(ui, false, rt);
#endif
            for (int i = 0; i < (int)ZVP_PAGE_COUNT; ++i) {
                if (k_page_ops[i] && k_page_ops[i]->sync_overlay) {
                    k_page_ops[i]->sync_overlay(ui, rt);
                }
            }
        } else {
#if ZVP_FEAT_PB_FOCUS
            zvp_ui_overlay_pb_focus_sync(ui, false, 0, 0, 0, 0);
#endif
#if ZVP_FEAT_RACK_FOCUS
            zvp_ui_overlay_rack_sync(ui, false);
#endif
            zvp_ui_overlay_status_sync(ui, false, rt);
#if ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
            zvp_ui_overlay_lut_badge_sync(ui, false, rt);
#endif
        }
#if ZVP_FEAT_ZOOM_LEVER
        sync_mode_dial_visual(ui, rt, false, 0u);
#endif
        if (s_was_overlay) {
            zvp_bridge_clear_canvas(&rt->bridge);
            s_was_overlay = false;
        }
        zvp_bridge_set_overlay_visible(&rt->bridge, false);
    }
}

void zvp_ui_set_visible(zvp_ui_t *ui, bool visible)
{
    if (!ui) {
        return;
    }
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!visible && ui->built) {
        if (ui->active_page < ZVP_PAGE_COUNT && k_page_ops[ui->active_page] &&
            k_page_ops[ui->active_page]->on_leave) {
            k_page_ops[ui->active_page]->on_leave(ui, rt);
        }
        ui->workbench_mode = false;
        zvp_ui_shell_set_submode(ui, false);
        if (rt && rt->lvgl.initialized && rt->lvgl.indev_touch) {
            lv_indev_reset(rt->lvgl.indev_touch, NULL);
        }
    }

    zvp_ui_sync_overlay(ui);

    if (visible && ui->built) {
        zvp_ui_refresh(ui);
        if (!ui->workbench_mode) {
            if (s_submode && ui->active_page < ZVP_PAGE_COUNT &&
                k_page_ops[ui->active_page] && k_page_ops[ui->active_page]->get_initial_focus) {
                lv_obj_t *ini = k_page_ops[ui->active_page]->get_initial_focus();
                if (ini) {
                    zvp_ui_set_focus_obj(ui, ini);
                }
            } else {
                zvp_ui_shell_focus_active_tab(ui);
            }
        }
    }
}

bool zvp_ui_handle_nav_key(zvp_ui_t *ui, uint32_t act_mask)
{
    if (!ui || !ui->built) {
        return false;
    }
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) {
        return false;
    }

#if ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET || ZVP_FEAT_DOUBLE_EXP
    if (!rt->input.menu_visible && !rt->input.lut_drawer_open &&
        rt->input.extra_floats[2].visible && (act_mask & ZVP_ACT_NAV_ENTER)) {
#if ZVP_FEAT_FOCUS_BRACKET
        if (zvp_fb_is_running(&rt->fb)) {
            return zvp_ui_fb_hud_on_key(ui, rt, act_mask);
        }
#endif
#if ZVP_FEAT_DOUBLE_EXP
        if (zvp_dexp_is_active(&rt->dexp)) {
            return zvp_ui_dexp_hud_on_key(ui, rt, act_mask);
        }
#endif
#if ZVP_FEAT_FILM_BRACKET
        if (zvp_fbrk_is_active(&rt->fbrk)) {
            return zvp_ui_fbrk_hud_on_key(ui, rt, act_mask);
        }
#endif
    }
#endif

#if ZVP_FEAT_LUT
    if (rt->input.lut_drawer_open) {
        return zvp_ui_overlay_lut_drawer_on_key(ui, rt, act_mask);
    }
#endif
    if (!rt->input.menu_visible) {
        return false;
    }

    const zvp_ui_page_ops_t *cur_ops = (ui->active_page < ZVP_PAGE_COUNT)
                                           ? k_page_ops[ui->active_page]
                                           : NULL;
    if (cur_ops && cur_ops->handle_modal_key &&
        cur_ops->handle_modal_key(ui, rt, act_mask)) {
        return true;
    }

    lv_obj_t *cur_focus = ui->focused_obj;

    /* 顶栏可见分类标签 + [C1 ×] 焦点路由（仅在非子页非工作台模式下有效） */
    if (!s_submode && !ui->workbench_mode && s_vis_page_cnt > 0) {
        int vis_idx = -1;
        bool on_close = (cur_focus == ui->btn_close_pill);
        for (int v = 0; v < s_vis_page_cnt; ++v) {
            if (cur_focus == ui->tab_btns[s_vis_pages[v]]) {
                vis_idx = v;
                break;
            }
        }

        if (vis_idx >= 0 || on_close) {
            /* 实体方向键与拨轮仅在可见主分类标签间无缝循环，跳过右上 [C1 ×] */
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
                zvp_ui_page_t nxt = (vis_idx >= 0)
                                        ? s_vis_pages[(vis_idx - 1 + s_vis_page_cnt) % s_vis_page_cnt]
                                        : ui->active_page;
                zvp_ui_switch_page(ui, nxt);
                zvp_ui_set_focus_obj(ui, ui->tab_btns[nxt]);
                return true;
            }
            if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
                zvp_ui_page_t nxt = (vis_idx >= 0)
                                        ? s_vis_pages[(vis_idx + 1) % s_vis_page_cnt]
                                        : ui->active_page;
                zvp_ui_switch_page(ui, nxt);
                zvp_ui_set_focus_obj(ui, ui->tab_btns[nxt]);
                return true;
            }
            if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_NAV_ENTER)) {
                if (on_close && (act_mask & ZVP_ACT_NAV_ENTER)) {
                    rt->input.menu_visible = false;
                    zvp_runtime_handle_action_mask(ZVP_ACT_CLOSE_MENU);
                    return true;
                }
                if (cur_ops && cur_ops->get_initial_focus) {
                    lv_obj_t *ini = cur_ops->get_initial_focus();
                    if (ini) {
                        zvp_ui_set_focus_obj(ui, ini);
                    }
                }
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_UP) {
                return true;
            }
        }
    }

    if (cur_ops && cur_ops->on_key && cur_ops->on_key(ui, rt, act_mask)) {
        return true;
    }

    return false;
}

void zvp_ui_reset_state(zvp_ui_t *ui)
{
    s_submode = false;
    for (int i = 0; i < (int)ZVP_PAGE_COUNT; ++i) {
        if (k_page_ops[i] && k_page_ops[i]->reset_state) {
            k_page_ops[i]->reset_state();
        }
    }
#if ZVP_FEAT_PALETTE
    zvp_ui_overlay_palette_reset_state();
#endif
#if ZVP_FEAT_LUT
    zvp_ui_overlay_lut_drawer_reset_state();
#endif
#if ZVP_FEAT_FOCUS_BRACKET
    zvp_ui_fb_reset_state();
#endif
#if ZVP_FEAT_FILM_BRACKET
    zvp_ui_fbrk_reset_state();
#endif
#if ZVP_FEAT_DOUBLE_EXP
    zvp_ui_dexp_reset_state();
#endif
#if ZVP_FEAT_ASPECT
    zvp_ui_aspect_workbench_reset_state();
#endif
#if ZVP_FEAT_FILE_SHARE
    zvp_ui_share_reset_state();
#endif
    if (ui) {
        zvp_ui_page_t def_page = default_vis_page();
        ui->workbench_mode = false;
        ui->active_page = def_page;
        if (ui->built) {
            zvp_ui_switch_page(ui, def_page);
            zvp_ui_shell_focus_active_tab(ui);
        }
    }
}
