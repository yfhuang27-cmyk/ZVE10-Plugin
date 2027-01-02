#include "zvp_ui_internal.h"
#include "zvp_pose.h"

#if ZVP_FEAT_POSE_GUIDE

#define ZVP_POSE_PICKER_CELLS 6u
#define ZVP_POSE_OPT_ROWS     7u

typedef struct zvp_pose_ui_ctx {
    /* 全屏线稿叠加层（零浮窗纯净取景态：底层 background，16:9 居中避让参数栏，全程透传触控与快门） */
    lv_obj_t       *overlay_img;
    lv_image_dsc_t  overlay_dsc;
    bool            src_attached;
    uint32_t        shown_gen;
    lv_opa_t        shown_opa;

    /* 盲切姿势顶部 1.2s 极简提示胶囊 (170, 8, 300x34)，不截获任何触控 */
    lv_obj_t       *toast_pill;
    lv_obj_t       *lbl_toast;

    /* C1 菜单内独立设置子页 (0, 0, 640x372)：拍前配好姿势包/旋转/外观/操控并挑起手姿势 */
    lv_obj_t       *sub_win;
    void          (*on_back)(zvp_ui_t *ui);
    bool            sub_open;

    lv_obj_t       *btn_back;
    lv_obj_t       *btn_toggle;
    lv_obj_t       *lbl_toggle;
    lv_obj_t       *btn_shoot;
    lv_obj_t       *lbl_shoot;

    /* 左栏 7 项设置行：0=姿势包 1=旋转 2=配色 3=透明度 4=左右镜像 5=拨杆切姿 6=调参淡出 */
    lv_obj_t       *opt_btns[ZVP_POSE_OPT_ROWS];
    lv_obj_t       *opt_vals[ZVP_POSE_OPT_ROWS];

    /* 右栏内嵌 2x3 起手姿势图库（离开子页即刻释放全部缩略图缓冲，零常驻内存） */
    lv_obj_t       *btn_tab_poses;
    lv_obj_t       *lbl_tab_poses;
    lv_obj_t       *btn_tab_angles;
    lv_obj_t       *lbl_tab_angles;
    lv_obj_t       *btn_pg_prev;
    lv_obj_t       *lbl_pg_info;
    lv_obj_t       *btn_pg_next;
    lv_obj_t       *lbl_empty_hint;

    lv_obj_t       *cell_btns[ZVP_POSE_PICKER_CELLS];
    lv_obj_t       *cell_imgs[ZVP_POSE_PICKER_CELLS];
    lv_obj_t       *cell_lbls[ZVP_POSE_PICKER_CELLS];
    lv_image_dsc_t  cell_dscs[ZVP_POSE_PICKER_CELLS];
    uint32_t       *cell_bufs[ZVP_POSE_PICKER_CELLS];
    bool            cell_attached[ZVP_POSE_PICKER_CELLS];
    uint16_t        cell_item_idx[ZVP_POSE_PICKER_CELLS];
    bool            cell_valid[ZVP_POSE_PICKER_CELLS];

    uint8_t         picker_tab;   /* 0=姿势库, 1=本套视角 */
    uint16_t        picker_page;
    bool            picker_dirty;
    uint8_t         picker_last_color;
    uint8_t         picker_last_cat;
    uint8_t         picker_last_src;
    uint16_t        picker_last_gid;

    bool            prefs_dirty;
} zvp_pose_ui_ctx_t;

static zvp_pose_ui_ctx_t s_pose;

static const char *pose_angle_label(uint8_t ang)
{
    switch (ang) {
        case ZVP_POSE_ANGLE_FRONT: return ZVP_TR("正面", "Front", "Trước", "正面", "หน้า", "Depan", "正面");
        case ZVP_POSE_ANGLE_DIAG:  return ZVP_TR("斜侧", "Diag", "Chéo", "斜め", "เฉียง", "Serong", "斜側");
        case ZVP_POSE_ANGLE_SIDE:  return ZVP_TR("侧面", "Side", "Ngang", "横顔", "ข้าง", "Samping", "側面");
        case ZVP_POSE_ANGLE_HIGH:  return ZVP_TR("俯视", "High", "Cao", "俯瞰", "มุมสูง", "Atas", "俯視");
        case ZVP_POSE_ANGLE_LOW:   return ZVP_TR("仰视", "Low", "Thấp", "あおり", "มุมต่ำ", "Bawah", "仰視");
        case ZVP_POSE_ANGLE_BACK:  return ZVP_TR("背面", "Back", "Sau", "背面", "หลัง", "Belakang", "背面");
        default:                   return ZVP_TR("单视角", "1-View", "1 Góc", "単視点", "1 มุม", "1-Sudut", "單視角");
    }
}

static void pose_format_source_label(const zvp_pose_ctx_t *p, char *out, size_t cap)
{
    if (!out || cap == 0u) return;
    if (!p || p->source_count == 0u || p->active_source >= p->source_count) {
        snprintf(out, cap, "%s", ZVP_TR("扫描SD", "Scan SD", "Quét SD", "SD読込", "สแกน SD", "Pindai SD", "掃描SD"));
        return;
    }
    const zvp_pose_source_t *src = &p->sources[p->active_source];
    if (src->kind == ZVP_POSE_SRC_IMG_DIR) {
        snprintf(out, cap, "%s", ZVP_TR("SD图库", "SD Imgs", "Ảnh SD", "SD画像", "ภาพ SD", "Img SD", "SD相簿"));
        return;
    }
    char stem[ZVP_POSE_NAME_LEN];
    snprintf(stem, sizeof(stem), "%s", src->label);
    size_t len = strlen(stem);
    if (len > 7u) {
        const char *ext = stem + (len - 7u);
        if (ext[0] == '.' &&
            (ext[1] == 'z' || ext[1] == 'Z') &&
            (ext[2] == 'p' || ext[2] == 'P') &&
            (ext[3] == 'p' || ext[3] == 'P') &&
            (ext[4] == 'o' || ext[4] == 'O') &&
            (ext[5] == 's' || ext[5] == 'S') &&
            (ext[6] == 'e' || ext[6] == 'E')) {
            stem[len - 7u] = '\0';
        }
    }
    snprintf(out, cap, "%s", stem[0] ? stem : src->label);
}

static const char *pose_rot_mode_label(uint8_t rot_mode)
{
    switch (rot_mode) {
        case ZVP_POSE_ROT_0:    return "0°";
        case ZVP_POSE_ROT_90:   return "90°";
        case ZVP_POSE_ROT_180:  return "180°";
        case ZVP_POSE_ROT_270:  return "270°";
        case ZVP_POSE_ROT_AUTO:
        default:                return ZVP_TR("自动(重力)", "Auto", "Tự xoay", "自動", "อัตโนมัติ", "Oto", "自動(重力)");
    }
}

static const char *pose_color_label(uint8_t col)
{
    switch (col) {
        case ZVP_POSE_COLOR_WHITE: return ZVP_TR("纯白", "White", "Trắng", "純白", "ขาว", "Putih", "純白");
        case ZVP_POSE_COLOR_GREEN: return ZVP_TR("翠绿", "Green", "Lục", "緑", "เขียว", "Hijau", "翠綠");
        case ZVP_POSE_COLOR_CYAN:  return ZVP_TR("青蓝", "Cyan", "Lam", "シアン", "ฟ้า", "Sian", "青藍");
        case ZVP_POSE_COLOR_AMBER:
        default:                   return ZVP_TR("琥珀", "Amber", "Vàng", "アンバー", "อำพัน", "Amber", "琥珀");
    }
}

static const char *pose_alpha_label(uint8_t a)
{
    switch (a) {
        case ZVP_POSE_ALPHA_25: return "25%";
        case ZVP_POSE_ALPHA_40: return "40%";
        case ZVP_POSE_ALPHA_85: return "85%";
        case ZVP_POSE_ALPHA_60:
        default:                return "60%";
    }
}

static void pose_format_short_group_name(const char *group_name, char *out, size_t cap)
{
    if (!out || cap == 0u) return;
    if (!group_name || !group_name[0]) {
        snprintf(out, cap, "-");
        return;
    }
    const char *last_u = strrchr(group_name, '_');
    if (last_u && last_u[1] != '\0' && strlen(group_name) > 10u) {
        snprintf(out, cap, "%s", last_u + 1);
    } else {
        snprintf(out, cap, "%s", group_name);
    }
}

static void pose_flush_prefs_if_dirty(void)
{
    if (s_pose.prefs_dirty) {
        s_pose.prefs_dirty = false;
        zvp_runtime_save_prefs();
    }
}

static void pose_commit_ui_change(zvp_ui_t *ui, bool mark_dirty)
{
    if (mark_dirty) {
        s_pose.prefs_dirty = true;
    }
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_input_set_pose_runtime_flags(&rt->input,
                                         zvp_pose_is_active(&rt->pose),
                                         rt->pose.cfg.rocker_switch != 0u,
                                         rt->pose.cfg.param_fade != 0u);
    }
    zvp_ui_refresh(ui);
    zvp_ui_sync_overlay(ui);
}

/* ============================================================================
 * 1. 2x3 缩略图缓冲生命周期（先解绑 LVGL 再 free，严防 UAF）
 * ========================================================================== */
static void pose_picker_release_thumbs(void)
{
    for (uint32_t i = 0u; i < ZVP_POSE_PICKER_CELLS; ++i) {
        if (s_pose.cell_imgs[i] && s_pose.cell_attached[i]) {
            lv_image_set_src(s_pose.cell_imgs[i], NULL);
            s_pose.cell_attached[i] = false;
        }
        if (s_pose.cell_imgs[i]) {
            lv_obj_add_flag(s_pose.cell_imgs[i], LV_OBJ_FLAG_HIDDEN);
        }
        if (s_pose.cell_bufs[i]) {
            free(s_pose.cell_bufs[i]);
            s_pose.cell_bufs[i] = NULL;
        }
        memset(&s_pose.cell_dscs[i], 0, sizeof(s_pose.cell_dscs[i]));
        s_pose.cell_valid[i] = false;
    }
    s_pose.picker_dirty = true;
}

bool zvp_ui_pose_picker_is_open(bool show_pose)
{
    (void)show_pose;
    /* V2 零浮窗：图库仅内嵌在 C1 姿势设置子页内，不在拍摄取景屏弹出 */
    return false;
}

static void pose_picker_rebuild_grid(zvp_runtime_t *rt)
{
    if (!rt || !s_pose.sub_win || !s_pose.sub_open) return;

    zvp_pose_ctx_t *p = &rt->pose;
    uint16_t list[ZVP_POSE_MAX_ITEMS];
    uint16_t total = 0u;
    if (s_pose.picker_tab == 1u) {
        total = zvp_pose_collect_cur_angles(p, list, ZVP_POSE_MAX_ITEMS);
    } else {
        total = zvp_pose_collect_group_heads(p, list, ZVP_POSE_MAX_ITEMS);
    }

    uint16_t pages = (total > 0u)
                         ? (uint16_t)((total + ZVP_POSE_PICKER_CELLS - 1u) / ZVP_POSE_PICKER_CELLS)
                         : 1u;
    if (s_pose.picker_page >= pages) {
        s_pose.picker_page = (uint16_t)(pages - 1u);
    }

    bool is_ang_tab = (s_pose.picker_tab == 1u);
    zvp_ui_set_mini_btn_tone(s_pose.btn_tab_poses,
                             !is_ang_tab ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
    zvp_ui_set_mini_btn_tone(s_pose.btn_tab_angles,
                             is_ang_tab ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);

    char pg_buf[24];
    snprintf(pg_buf, sizeof(pg_buf), "%u/%u", (unsigned)(s_pose.picker_page + 1u), (unsigned)pages);
    zvp_ui_set_label_if_changed(s_pose.lbl_pg_info, pg_buf);
    zvp_ui_set_hidden_if_changed(s_pose.btn_pg_prev, pages <= 1u);
    zvp_ui_set_hidden_if_changed(s_pose.btn_pg_next, pages <= 1u);
    zvp_ui_set_hidden_if_changed(s_pose.lbl_empty_hint, total > 0u);

    uint16_t cur_sel = (p->item_count > 0u && p->cfg.sel_idx < p->item_count) ? p->cfg.sel_idx : 0u;
    uint8_t cur_gid = (p->item_count > 0u) ? p->items[cur_sel].group_id : 0u;
    uint16_t base = (uint16_t)(s_pose.picker_page * ZVP_POSE_PICKER_CELLS);

    for (uint32_t c = 0u; c < ZVP_POSE_PICKER_CELLS; ++c) {
        uint16_t pos = (uint16_t)(base + c);
        if (pos >= total) {
            if (s_pose.cell_imgs[c] && s_pose.cell_attached[c]) {
                lv_image_set_src(s_pose.cell_imgs[c], NULL);
                s_pose.cell_attached[c] = false;
            }
            if (s_pose.cell_bufs[c]) {
                free(s_pose.cell_bufs[c]);
                s_pose.cell_bufs[c] = NULL;
            }
            s_pose.cell_valid[c] = false;
            zvp_ui_set_hidden_if_changed(s_pose.cell_btns[c], true);
            continue;
        }

        uint16_t idx = list[pos];
        const zvp_pose_item_t *it = &p->items[idx];
        s_pose.cell_item_idx[c] = idx;
        s_pose.cell_valid[c] = true;
        zvp_ui_set_hidden_if_changed(s_pose.cell_btns[c], false);

        bool is_sel = is_ang_tab ? (idx == cur_sel) : (it->group_id == cur_gid);
        lv_obj_set_style_border_color(s_pose.cell_btns[c],
                                      is_sel ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_M1_BORDER, 0);
        lv_obj_set_style_border_width(s_pose.cell_btns[c], is_sel ? 2 : 1, 0);

        char lbl[48];
        if (is_ang_tab) {
            snprintf(lbl, sizeof(lbl), "%s", pose_angle_label(it->angle));
        } else {
            char short_g[24];
            pose_format_short_group_name(it->group_name[0] ? it->group_name : it->name,
                                         short_g, sizeof(short_g));
            if (it->angle_total > 1u) {
                snprintf(lbl, sizeof(lbl), "%s·%u", short_g, (unsigned)it->angle_total);
            } else {
                snprintf(lbl, sizeof(lbl), "%s", short_g);
            }
        }
        zvp_ui_set_label_if_changed(s_pose.cell_lbls[c], lbl);
        zvp_ui_set_text_color_if_changed(s_pose.cell_lbls[c],
                                         is_sel ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE);

        if (it->img_fmt == (uint8_t)ZVP_POSE_FMT_RLE) {
            if (!s_pose.cell_bufs[c]) {
                s_pose.cell_bufs[c] = (uint32_t *)malloc(ZVP_POSE_THUMB_BYTES);
            }
            if (s_pose.cell_bufs[c] &&
                zvp_pose_render_item_thumb(p, idx, s_pose.cell_bufs[c]) == 0) {
                memset(&s_pose.cell_dscs[c], 0, sizeof(s_pose.cell_dscs[c]));
                s_pose.cell_dscs[c].header.magic = LV_IMAGE_HEADER_MAGIC;
                s_pose.cell_dscs[c].header.cf = LV_COLOR_FORMAT_ARGB8888;
                s_pose.cell_dscs[c].header.w = ZVP_POSE_THUMB_W;
                s_pose.cell_dscs[c].header.h = ZVP_POSE_THUMB_H;
                s_pose.cell_dscs[c].header.stride = ZVP_POSE_THUMB_W * 4u;
                s_pose.cell_dscs[c].data_size = ZVP_POSE_THUMB_BYTES;
                s_pose.cell_dscs[c].data = (const uint8_t *)s_pose.cell_bufs[c];
                lv_image_set_src(s_pose.cell_imgs[c], &s_pose.cell_dscs[c]);
                s_pose.cell_attached[c] = true;
                lv_obj_clear_flag(s_pose.cell_imgs[c], LV_OBJ_FLAG_HIDDEN);
                lv_obj_invalidate(s_pose.cell_imgs[c]);
                lv_obj_set_pos(s_pose.cell_lbls[c], 2, 98);
                continue;
            }
        }

        if (s_pose.cell_imgs[c] && s_pose.cell_attached[c]) {
            lv_image_set_src(s_pose.cell_imgs[c], NULL);
            s_pose.cell_attached[c] = false;
        }
        if (s_pose.cell_imgs[c]) {
            lv_obj_add_flag(s_pose.cell_imgs[c], LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_set_pos(s_pose.cell_lbls[c], 2, 52);
    }

    s_pose.picker_dirty = false;
    s_pose.picker_last_color = p->cfg.color;
    s_pose.picker_last_cat = p->filter_cat;
    s_pose.picker_last_src = p->active_source;
    s_pose.picker_last_gid = cur_gid;
}

/* ============================================================================
 * 2. 零浮窗全屏线稿叠加层 + 1.2s 盲切极简胶囊同步
 * ========================================================================== */
void zvp_ui_pose_overlay_detach(void)
{
    pose_picker_release_thumbs();
    if (s_pose.toast_pill) {
        zvp_ui_set_hidden_if_changed(s_pose.toast_pill, true);
    }
    if (!s_pose.overlay_img) return;
    if (s_pose.src_attached) {
        lv_image_set_src(s_pose.overlay_img, NULL);
        s_pose.src_attached = false;
        s_pose.shown_gen = 0u;
    }
    memset(&s_pose.overlay_dsc, 0, sizeof(s_pose.overlay_dsc));
    lv_obj_add_flag(s_pose.overlay_img, LV_OBJ_FLAG_HIDDEN);
}

bool zvp_ui_pose_overlay_should_show(const zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!rt || !zvp_pose_is_active(&rt->pose)) {
        return false;
    }
    /* 仅在主拍摄界面显示；打开插件菜单、滤镜抽屉、原厂菜单、回放或录像时自动隐藏 */
    if (rt->input.menu_visible || rt->input.lut_drawer_open || rt->input.playback_active ||
#if ZVP_FEAT_ASPECT
        rt->aspect.hw.camera_in_playback || rt->aspect.hw.camera_in_menu ||
#endif
        rt->pose.movie_recording_cached) {
        return false;
    }
    return true;
}

static void pose_format_toast_text(const zvp_pose_ctx_t *p, char *out, size_t cap)
{
    if (!out || cap == 0u) return;
    if (!p || p->item_count == 0u) {
        out[0] = '\0';
        return;
    }
    uint16_t idx = (p->cfg.sel_idx < p->item_count) ? p->cfg.sel_idx : 0u;
    const zvp_pose_item_t *it = &p->items[idx];
    char short_g[24];
    pose_format_short_group_name(it->group_name[0] ? it->group_name : it->name,
                                 short_g, sizeof(short_g));
    if (it->angle != (uint8_t)ZVP_POSE_ANGLE_NONE) {
        snprintf(out, cap, "%s · %s  %u/%u",
                 short_g, pose_angle_label(it->angle),
                 (unsigned)(idx + 1u), (unsigned)p->item_count);
    } else {
        snprintf(out, cap, "%s  %u/%u",
                 short_g, (unsigned)(idx + 1u), (unsigned)p->item_count);
    }
}

void zvp_ui_pose_bars_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!rt || !s_pose.lbl_toast) return;
    if (rt->pose.toast_visible) {
        char buf[64];
        pose_format_toast_text(&rt->pose, buf, sizeof(buf));
        zvp_ui_set_label_if_changed(s_pose.lbl_toast, buf);
    }
}

void zvp_ui_pose_sync_overlay(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    if (!ui || !ui->built || !s_pose.overlay_img || !rt) {
        return;
    }
    if (!zvp_ui_pose_overlay_should_show(ui, rt)) {
        zvp_ui_set_hidden_if_changed(s_pose.overlay_img, true);
        if (s_pose.toast_pill) zvp_ui_set_hidden_if_changed(s_pose.toast_pill, true);
        return;
    }
    const zvp_pose_ctx_t *p = &rt->pose;
    if (!s_pose.src_attached || s_pose.shown_gen != p->render_generation) {
        memset(&s_pose.overlay_dsc, 0, sizeof(s_pose.overlay_dsc));
        s_pose.overlay_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_pose.overlay_dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
        s_pose.overlay_dsc.header.w = ZVP_POSE_W;
        s_pose.overlay_dsc.header.h = ZVP_POSE_H;
        s_pose.overlay_dsc.header.stride = ZVP_POSE_W * 4u;
        s_pose.overlay_dsc.data_size = ZVP_POSE_ARGB_BYTES;
        s_pose.overlay_dsc.data = (const uint8_t *)p->argb_buf;
        lv_image_set_src(s_pose.overlay_img, &s_pose.overlay_dsc);
        s_pose.src_attached = true;
        s_pose.shown_gen = p->render_generation;
        lv_obj_invalidate(s_pose.overlay_img);
    }

    /* 调参避让 15% 零拷贝淡出（仅改 image_opa，不重绘 1.23MB 缓冲） */
    lv_opa_t target_opa = p->param_faded
                              ? (lv_opa_t)zvp_pose_faded_image_opa((zvp_pose_alpha_t)p->cfg.alpha)
                              : LV_OPA_COVER;
    if (s_pose.shown_opa != target_opa) {
        s_pose.shown_opa = target_opa;
        lv_obj_set_style_image_opa(s_pose.overlay_img, target_opa, 0);
        lv_obj_invalidate(s_pose.overlay_img);
    }

    lv_obj_clear_flag(s_pose.overlay_img, LV_OBJ_FLAG_HIDDEN);
    /* 线稿层始终沉底，位于构图遮罩/菜单/抽屉之下 */
    lv_obj_move_background(s_pose.overlay_img);

    if (s_pose.toast_pill) {
        if (p->toast_visible) {
            zvp_ui_pose_bars_refresh(ui, rt);
            zvp_ui_set_hidden_if_changed(s_pose.toast_pill, false);
        } else {
            zvp_ui_set_hidden_if_changed(s_pose.toast_pill, true);
        }
    }
}

/* ============================================================================
 * 3. C1 独立设置子页回调与刷新
 * ========================================================================== */
static void pose_sub_trigger_opt(zvp_runtime_t *rt, uint32_t row)
{
    if (!rt) return;
    switch (row) {
        case 0u:
            (void)zvp_pose_cycle_source(&rt->pose, 1);
            s_pose.picker_page = 0u;
            s_pose.picker_dirty = true;
            break;
        case 1u:
            (void)zvp_pose_cycle_rot_mode(&rt->pose, 1);
            break;
        case 2u:
            (void)zvp_pose_cycle_color(&rt->pose, 1);
            s_pose.picker_dirty = true;
            break;
        case 3u:
            (void)zvp_pose_cycle_alpha(&rt->pose, 1);
            break;
        case 4u:
            (void)zvp_pose_toggle_mirror(&rt->pose);
            break;
        case 5u:
            (void)zvp_pose_toggle_rocker_switch(&rt->pose);
            break;
        case 6u:
            (void)zvp_pose_toggle_param_fade(&rt->pose);
            break;
        default:
            return;
    }
    pose_commit_ui_change(&rt->ui, true);
}

static void on_sub_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    pose_flush_prefs_if_dirty();
    if (s_pose.on_back) {
        s_pose.on_back(&rt->ui);
    }
}

static void on_sub_toggle_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (zvp_pose_is_active(&rt->pose)) {
        (void)zvp_pose_set_enabled(&rt->pose, false);
        pose_flush_prefs_if_dirty();
        zvp_logf("[pose] disabled from subpage");
    } else {
        if (!rt->pose.sd_scanned || rt->pose.item_count == 0u) {
            (void)zvp_pose_scan_sd(&rt->pose);
            s_pose.picker_dirty = true;
        }
        int rc = zvp_pose_set_enabled(&rt->pose, true);
        zvp_logf("[pose] enable from subpage -> rc=%d err=%s",
                 rc, zvp_pose_err_name(rt->pose.last_err));
    }
    pose_commit_ui_change(&rt->ui, false);
}

static void on_sub_shoot_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (!zvp_pose_is_active(&rt->pose)) {
        if (!rt->pose.sd_scanned || rt->pose.item_count == 0u) {
            (void)zvp_pose_scan_sd(&rt->pose);
        }
        int rc = zvp_pose_set_enabled(&rt->pose, true);
        zvp_logf("[pose] start shoot from subpage -> rc=%d err=%s",
                 rc, zvp_pose_err_name(rt->pose.last_err));
        if (rc != 0) {
            pose_commit_ui_change(&rt->ui, false);
            return;
        }
    }
    pose_flush_prefs_if_dirty();
    zvp_pose_show_toast(&rt->pose, zvp_monotonic_ms());
    if (rt->input.menu_visible) {
        rt->input.menu_visible = false;
        zvp_ui_set_visible(&rt->ui, false);
    } else {
        pose_commit_ui_change(&rt->ui, false);
    }
}

static void on_sub_opt_clicked(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    uintptr_t row = (uintptr_t)lv_event_get_user_data(e);
    if (row >= ZVP_POSE_OPT_ROWS) return;
    zvp_ui_set_focus_obj(&rt->ui, s_pose.opt_btns[row]);
    pose_sub_trigger_opt(rt, (uint32_t)row);
}

static void on_sub_tab_poses_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (s_pose.picker_tab != 0u) {
        s_pose.picker_tab = 0u;
        s_pose.picker_page = 0u;
        s_pose.picker_dirty = true;
        zvp_ui_refresh(&rt->ui);
    }
}

static void on_sub_tab_angles_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (s_pose.picker_tab != 1u) {
        s_pose.picker_tab = 1u;
        s_pose.picker_page = 0u;
        s_pose.picker_dirty = true;
        zvp_ui_refresh(&rt->ui);
    }
}

static void on_sub_pg_prev_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (s_pose.picker_page > 0u) {
        s_pose.picker_page--;
        s_pose.picker_dirty = true;
        zvp_ui_refresh(&rt->ui);
    }
}

static void on_sub_pg_next_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    s_pose.picker_page++;
    s_pose.picker_dirty = true;
    zvp_ui_refresh(&rt->ui);
}

static void on_sub_cell_clicked(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    uintptr_t c = (uintptr_t)lv_event_get_user_data(e);
    if (c >= ZVP_POSE_PICKER_CELLS || !s_pose.cell_valid[c]) return;

    uint16_t idx = s_pose.cell_item_idx[c];
    bool already_cur = (rt->pose.item_count > 0u && rt->pose.cfg.sel_idx == idx);
    (void)zvp_pose_select_index(&rt->pose, idx);
    s_pose.picker_dirty = true;
    s_pose.prefs_dirty = true;
    zvp_ui_set_focus_obj(&rt->ui, s_pose.cell_btns[c]);

    /* 再次点按当前已选中起手姿势直接开启并退回纯净取景 */
    if (already_cur) {
        on_sub_shoot_clicked(NULL);
        return;
    }
    pose_commit_ui_change(&rt->ui, true);
}

/* ============================================================================
 * 4. 构建叠加层（仅线稿 + 1.2s 胶囊）与 C1 独立设置子页
 * ========================================================================== */
void zvp_ui_pose_overlay_build(zvp_ui_t *ui, lv_obj_t *scr)
{
    (void)ui;
    if (!scr) return;
    s_pose.src_attached = false;
    s_pose.shown_gen = 0u;
    s_pose.shown_opa = LV_OPA_COVER;

    /* 全屏 640x480 ARGB8888 线稿层（16:9 居中避让底栏，100% 透传触控与快门） */
    s_pose.overlay_img = lv_image_create(scr);
    lv_obj_set_pos(s_pose.overlay_img, 0, 0);
    lv_obj_set_size(s_pose.overlay_img, ZVP_POSE_W, ZVP_POSE_H);
    lv_obj_set_style_bg_opa(s_pose.overlay_img, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_pose.overlay_img, 0, 0);
    lv_obj_set_style_pad_all(s_pose.overlay_img, 0, 0);
    lv_obj_set_style_image_opa(s_pose.overlay_img, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_pose.overlay_img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_image_set_inner_align(s_pose.overlay_img, LV_IMAGE_ALIGN_TOP_LEFT);
    lv_obj_move_background(s_pose.overlay_img);
    lv_obj_add_flag(s_pose.overlay_img, LV_OBJ_FLAG_HIDDEN);

    /* 盲切姿势顶部 1.2s 极简提示胶囊 (170, 8, 300x34)，不拦触控 */
    s_pose.toast_pill = lv_obj_create(scr);
    lv_obj_set_pos(s_pose.toast_pill, 170, 8);
    lv_obj_set_size(s_pose.toast_pill, 300, 34);
    lv_obj_set_style_bg_color(s_pose.toast_pill, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(s_pose.toast_pill, ZVP_UI_OPA_B1_DEEP, 0);
    lv_obj_set_style_border_color(s_pose.toast_pill, ZVP_COLOR_FOCUS_AMBER, 0);
    lv_obj_set_style_border_width(s_pose.toast_pill, 1, 0);
    lv_obj_set_style_radius(s_pose.toast_pill, 6, 0);
    lv_obj_set_style_pad_all(s_pose.toast_pill, 0, 0);
    lv_obj_set_style_shadow_width(s_pose.toast_pill, 0, 0);
    lv_obj_clear_flag(s_pose.toast_pill, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    s_pose.lbl_toast = zvp_ui_make_label(s_pose.toast_pill, "", &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_width(s_pose.lbl_toast, 288);
    lv_obj_set_style_text_align(s_pose.lbl_toast, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_pose.lbl_toast, LV_LABEL_LONG_CLIP);
    lv_obj_center(s_pose.lbl_toast);
    lv_obj_add_flag(s_pose.toast_pill, LV_OBJ_FLAG_HIDDEN);
}

void zvp_ui_pose_subpage_build(zvp_ui_t *ui, lv_obj_t *page,
                               void (*on_back)(zvp_ui_t *ui))
{
    (void)ui;
    memset(&s_pose, 0, sizeof(s_pose));
    if (!page) return;
    s_pose.on_back = on_back;
    s_pose.sub_open = false;
    s_pose.picker_tab = 0u;
    s_pose.picker_page = 0u;
    s_pose.picker_dirty = true;

    s_pose.sub_win = lv_obj_create(page);
    lv_obj_set_pos(s_pose.sub_win, 0, 0);
    lv_obj_set_size(s_pose.sub_win, ZVP_SCREEN_WIDTH, 372);
    lv_obj_set_style_bg_color(s_pose.sub_win, ZVP_COLOR_M1_CANVAS, 0);
    lv_obj_set_style_bg_opa(s_pose.sub_win, zvp_ui_has_menu_wallpaper() ? 0u : LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_pose.sub_win, 0, 0);
    lv_obj_set_style_radius(s_pose.sub_win, 0, 0);
    lv_obj_set_style_pad_all(s_pose.sub_win, 0, 0);
    lv_obj_clear_flag(s_pose.sub_win, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_pose.sub_win, LV_OBJ_FLAG_HIDDEN);

    /* 顶栏 (0, 0, 640x50)：[< 返回] | 标题 | [开关] | [开始拍摄] */
    s_pose.btn_back = lv_button_create(s_pose.sub_win);
    lv_obj_set_pos(s_pose.btn_back, 16, 5);
    lv_obj_set_size(s_pose.btn_back, 92, 40);
    zvp_ui_style_m1_mini_btn(s_pose.btn_back, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_pose.btn_back, on_sub_back_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_bk = zvp_ui_make_label(s_pose.btn_back,
                                         ZVP_TR("< 返回", "< Back", "< Lùi", "< 戻る", "< กลับ", "< Kembali", "< 返回"),
                                         &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lbl_bk);

    lv_obj_t *lbl_title = zvp_ui_make_label(s_pose.sub_win,
                                            ZVP_TR("人像姿势引导", "Pose Guide", "Dáng mẫu", "ポーズガイド", "ไกด์ท่าโพส", "Panduan Pose", "人像姿勢引導"),
                                            &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lbl_title, 118, 12);
    lv_obj_set_width(lbl_title, 280);
    lv_label_set_long_mode(lbl_title, LV_LABEL_LONG_CLIP);

    s_pose.btn_toggle = lv_button_create(s_pose.sub_win);
    lv_obj_set_pos(s_pose.btn_toggle, 406, 5);
    lv_obj_set_size(s_pose.btn_toggle, 98, 40);
    zvp_ui_style_m1_mini_btn(s_pose.btn_toggle, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_pose.btn_toggle, on_sub_toggle_clicked, LV_EVENT_CLICKED, NULL);
    s_pose.lbl_toggle = zvp_ui_make_label(s_pose.btn_toggle,
                                          ZVP_TR("已关闭", "OFF", "Tắt", "切", "ปิด", "OFF", "已關閉"),
                                          &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_center(s_pose.lbl_toggle);

    s_pose.btn_shoot = lv_button_create(s_pose.sub_win);
    lv_obj_set_pos(s_pose.btn_shoot, 512, 5);
    lv_obj_set_size(s_pose.btn_shoot, 112, 40);
    zvp_ui_style_m1_mini_btn(s_pose.btn_shoot, ZVP_UI_TONE_AMBER);
    lv_obj_add_event_cb(s_pose.btn_shoot, on_sub_shoot_clicked, LV_EVENT_CLICKED, NULL);
    s_pose.lbl_shoot = zvp_ui_make_label(s_pose.btn_shoot,
                                         ZVP_TR("开始拍摄", "Start", "Chụp ngay", "撮影開始", "เริ่มถ่าย", "Mulai", "開始拍攝"),
                                         &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_center(s_pose.lbl_shoot);

    (void)zvp_ui_make_divider(s_pose.sub_win, 16, 49, 608, 1, ZVP_UI_OPA_B1_DIVIDER);

    /* 左栏 7 项设置行 (x=16, w=224, y=56..360, h=40, gap=4) */
    const char *k_opt_names[ZVP_POSE_OPT_ROWS] = {
        ZVP_TR("姿势包",   "Pack",    "Gói",    "パック", "แพ็ก", "Paket", "姿勢包"),
        ZVP_TR("旋转",     "Rotate",  "Xoay",   "回転",   "หมุน", "Putar", "旋轉"),
        ZVP_TR("配色",     "Color",   "Màu",    "色",     "สี", "Warna", "配色"),
        ZVP_TR("透明度",   "Opacity", "Độ mờ",  "透明度", "ทึบแสง", "Opasitas", "透明度"),
        ZVP_TR("左右镜像", "Mirror",  "Gương",  "反転",   "กลับด้าน", "Cermin", "左右映象"),
        ZVP_TR("拨杆切姿", "W/T",     "Cần WT", "WT切替", "ก้าน WT", "W/T", "撥杆切姿"),
        ZVP_TR("调参淡出", "Fade",    "Mờ 15%", "薄表示", "จาง 15%", "Pudar", "調參淡出"),
    };
    for (uint32_t i = 0u; i < ZVP_POSE_OPT_ROWS; ++i) {
        lv_obj_t *b = lv_button_create(s_pose.sub_win);
        lv_obj_set_pos(b, 16, 56 + (int32_t)i * 44);
        lv_obj_set_size(b, 224, 40);
        zvp_ui_style_m1_mini_btn(b, ZVP_UI_TONE_NEUTRAL);
        lv_obj_add_event_cb(b, on_sub_opt_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *lk = zvp_ui_make_label(b, k_opt_names[i], &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(lk, 10, 9);
        lv_obj_set_width(lk, 100);
        lv_label_set_long_mode(lk, LV_LABEL_LONG_CLIP);

        lv_obj_t *lv = zvp_ui_make_label(b, "", &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lv, 108, 9);
        lv_obj_set_width(lv, 106);
        lv_obj_set_style_text_align(lv, LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(lv, LV_LABEL_LONG_CLIP);

        s_pose.opt_btns[i] = b;
        s_pose.opt_vals[i] = lv;
    }

    /* 右栏 2x3 起手姿势图库 (x=248..624, w=376, y=56..360) */
    s_pose.btn_tab_poses = lv_button_create(s_pose.sub_win);
    lv_obj_set_pos(s_pose.btn_tab_poses, 248, 56);
    lv_obj_set_size(s_pose.btn_tab_poses, 106, 36);
    zvp_ui_style_m1_mini_btn(s_pose.btn_tab_poses, ZVP_UI_TONE_AMBER);
    lv_obj_add_event_cb(s_pose.btn_tab_poses, on_sub_tab_poses_clicked, LV_EVENT_CLICKED, NULL);
    s_pose.lbl_tab_poses = zvp_ui_make_label(s_pose.btn_tab_poses,
                                             ZVP_TR("姿势库", "Poses", "Kho dáng", "ポーズ", "ท่าโพส", "Pose", "姿勢庫"),
                                             &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(s_pose.lbl_tab_poses);

    s_pose.btn_tab_angles = lv_button_create(s_pose.sub_win);
    lv_obj_set_pos(s_pose.btn_tab_angles, 360, 56);
    lv_obj_set_size(s_pose.btn_tab_angles, 114, 36);
    zvp_ui_style_m1_mini_btn(s_pose.btn_tab_angles, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_pose.btn_tab_angles, on_sub_tab_angles_clicked, LV_EVENT_CLICKED, NULL);
    s_pose.lbl_tab_angles = zvp_ui_make_label(s_pose.btn_tab_angles,
                                              ZVP_TR("本套视角", "Angles", "Các góc", "視点", "มุมกล้อง", "Sudut", "本套視角"),
                                              &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(s_pose.lbl_tab_angles);

    s_pose.btn_pg_prev = lv_button_create(s_pose.sub_win);
    lv_obj_set_pos(s_pose.btn_pg_prev, 486, 56);
    lv_obj_set_size(s_pose.btn_pg_prev, 40, 36);
    zvp_ui_style_m1_mini_btn(s_pose.btn_pg_prev, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_pose.btn_pg_prev, on_sub_pg_prev_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lpp = zvp_ui_make_label(s_pose.btn_pg_prev, "<", &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lpp);

    s_pose.lbl_pg_info = zvp_ui_make_label(s_pose.sub_win, "1/1", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_pose.lbl_pg_info, 528, 63);
    lv_obj_set_width(s_pose.lbl_pg_info, 54);
    lv_obj_set_style_text_align(s_pose.lbl_pg_info, LV_TEXT_ALIGN_CENTER, 0);

    s_pose.btn_pg_next = lv_button_create(s_pose.sub_win);
    lv_obj_set_pos(s_pose.btn_pg_next, 584, 56);
    lv_obj_set_size(s_pose.btn_pg_next, 40, 36);
    zvp_ui_style_m1_mini_btn(s_pose.btn_pg_next, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_pose.btn_pg_next, on_sub_pg_next_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lpn = zvp_ui_make_label(s_pose.btn_pg_next, ">", &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lpn);

    s_pose.lbl_empty_hint = zvp_ui_make_label(
        s_pose.sub_win,
        ZVP_TR("未检测到姿势包\n请将 .zppose / PNG / JPG\n放入 SD 卡 /ZVP/POSES/",
               "No pose packs found\nPut .zppose / PNG / JPG in\nSD /ZVP/POSES/",
               "Chưa có gói dáng\nChép .zppose / PNG / JPG vào\nSD /ZVP/POSES/",
               "ポーズパック未検出\n.zppose / PNG / JPG を\nSD /ZVP/POSES/ へ配置",
               "ไม่พบแพ็กท่าโพส\nวาง .zppose / PNG / JPG ใน\nSD /ZVP/POSES/", "Paket pose tidak ada\nTaruh .zppose / PNG / JPG di\nSD /ZVP/POSES/", "未檢測到姿勢包\n請將 .zppose / PNG / JPG\n放入 SD 卡 /ZVP/POSES/"),
        &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_pose.lbl_empty_hint, 260, 150);
    lv_obj_set_width(s_pose.lbl_empty_hint, 352);
    lv_obj_set_style_text_align(s_pose.lbl_empty_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_pose.lbl_empty_hint, LV_LABEL_LONG_WRAP);
    lv_obj_add_flag(s_pose.lbl_empty_hint, LV_OBJ_FLAG_HIDDEN);

    /* 2 行 x 3 列缩略图格 (每格 122x126, gap=5x8，原生 1:1 放置 120x90 缩略图) */
    for (uint32_t c = 0u; c < ZVP_POSE_PICKER_CELLS; ++c) {
        int32_t col = (int32_t)(c % 3u);
        int32_t row = (int32_t)(c / 3u);
        int32_t cx = 248 + col * 127;
        int32_t cy = 100 + row * 134;

        lv_obj_t *card = lv_button_create(s_pose.sub_win);
        lv_obj_set_pos(card, cx, cy);
        lv_obj_set_size(card, 122, 126);
        lv_obj_set_style_bg_color(card, ZVP_COLOR_M1_CARD, 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(card, ZVP_COLOR_M1_BORDER, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_radius(card, 4, 0);
        lv_obj_set_style_pad_all(card, 0, 0);
        lv_obj_set_style_shadow_width(card, 0, 0);
        lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(card, on_sub_cell_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)c);

        lv_obj_t *img = lv_image_create(card);
        lv_obj_set_pos(img, 1, 4);
        lv_obj_set_size(img, ZVP_POSE_THUMB_W, ZVP_POSE_THUMB_H);
        lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t *lbl = zvp_ui_make_label(card, "", &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lbl, 2, 98);
        lv_obj_set_width(lbl, 118);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);

        lv_obj_add_flag(card, LV_OBJ_FLAG_HIDDEN);
        s_pose.cell_btns[c] = card;
        s_pose.cell_imgs[c] = img;
        s_pose.cell_lbls[c] = lbl;
    }
}

void zvp_ui_pose_subpage_show(zvp_ui_t *ui, zvp_runtime_t *rt, bool show)
{
    (void)ui;
    s_pose.sub_open = show;
    if (!show) {
        pose_flush_prefs_if_dirty();
        pose_picker_release_thumbs();
        if (s_pose.sub_win) {
            zvp_ui_set_hidden_if_changed(s_pose.sub_win, true);
        }
        return;
    }
    if (rt && (!rt->pose.sd_scanned || rt->pose.item_count == 0u)) {
        (void)zvp_pose_scan_sd(&rt->pose);
    }
    if (rt) {
        uint16_t g_pos = 0u, g_total = 0u;
        uint8_t a_pos = 0u, a_total = 0u;
        zvp_pose_get_group_progress(&rt->pose, &g_pos, &g_total, &a_pos, &a_total);
        s_pose.picker_tab = (g_total <= 1u && a_total > 1u) ? 1u : 0u;
        s_pose.picker_page = (s_pose.picker_tab == 0u && g_pos > 0u)
                                 ? (uint16_t)((g_pos - 1u) / ZVP_POSE_PICKER_CELLS)
                                 : 0u;
    }
    s_pose.picker_dirty = true;
    if (s_pose.sub_win) {
        zvp_ui_set_hidden_if_changed(s_pose.sub_win, false);
    }
}

void zvp_ui_pose_subpage_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!rt || !s_pose.sub_win || !s_pose.sub_open) return;

    const zvp_pose_ctx_t *p = &rt->pose;
    bool act = zvp_pose_is_active(p);
    zvp_ui_set_mini_btn_tone(s_pose.btn_toggle, act ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
    zvp_ui_set_label_if_changed(s_pose.lbl_toggle,
                                act ? ZVP_TR("已开启", "ON", "Bật", "入", "เปิด", "ON", "已開啟")
                                    : ZVP_TR("已关闭", "OFF", "Tắt", "切", "ปิด", "OFF", "已關閉"));
    zvp_ui_set_text_color_if_changed(s_pose.lbl_toggle,
                                     act ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_TEXT_SUB);

    char buf[48];
    pose_format_source_label(p, buf, sizeof(buf));
    zvp_ui_set_label_if_changed(s_pose.opt_vals[0], buf);
    zvp_ui_set_text_color_if_changed(s_pose.opt_vals[0],
                                     (p->source_count > 0u) ? ZVP_COLOR_WHITE : ZVP_COLOR_TEXT_SUB);

    zvp_ui_set_label_if_changed(s_pose.opt_vals[1], pose_rot_mode_label(p->cfg.rot_mode));
    zvp_ui_set_text_color_if_changed(s_pose.opt_vals[1],
                                     (p->cfg.rot_mode == (uint8_t)ZVP_POSE_ROT_AUTO)
                                         ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE);

    zvp_ui_set_label_if_changed(s_pose.opt_vals[2], pose_color_label(p->cfg.color));
    zvp_ui_set_text_color_if_changed(s_pose.opt_vals[2],
                                     lv_color_hex(zvp_pose_color_rgb((zvp_pose_color_t)p->cfg.color)));

    zvp_ui_set_label_if_changed(s_pose.opt_vals[3], pose_alpha_label(p->cfg.alpha));
    zvp_ui_set_text_color_if_changed(s_pose.opt_vals[3], ZVP_COLOR_WHITE);

    zvp_ui_set_label_if_changed(s_pose.opt_vals[4],
                                p->cfg.mirror ? ZVP_TR("已镜像", "ON", "Bật", "入", "เปิด", "ON", "已映象")
                                              : ZVP_TR("关", "OFF", "Tắt", "切", "ปิด", "OFF", "關"));
    zvp_ui_set_text_color_if_changed(s_pose.opt_vals[4],
                                     p->cfg.mirror ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB);

    zvp_ui_set_label_if_changed(s_pose.opt_vals[5],
                                p->cfg.rocker_switch ? ZVP_TR("W/T顺序", "W/T Seq", "WT thứ tự", "WT順次", "WT ลำดับ", "Urutan W/T", "W/T順序")
                                                     : ZVP_TR("关闭", "OFF", "Tắt", "切", "ปิด", "OFF", "關閉"));
    zvp_ui_set_text_color_if_changed(s_pose.opt_vals[5],
                                     p->cfg.rocker_switch ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB);

    zvp_ui_set_label_if_changed(s_pose.opt_vals[6],
                                p->cfg.param_fade ? "15%"
                                                  : ZVP_TR("关闭", "OFF", "Tắt", "切", "ปิด", "OFF", "關閉"));
    zvp_ui_set_text_color_if_changed(s_pose.opt_vals[6],
                                     p->cfg.param_fade ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB);

    uint16_t cur_sel = (p->item_count > 0u && p->cfg.sel_idx < p->item_count) ? p->cfg.sel_idx : 0u;
    uint16_t cur_gid = (p->item_count > 0u) ? p->items[cur_sel].group_id : 0u;
    if (s_pose.picker_dirty ||
        s_pose.picker_last_color != p->cfg.color ||
        s_pose.picker_last_cat != p->filter_cat ||
        s_pose.picker_last_src != p->active_source ||
        (s_pose.picker_tab == 1u && s_pose.picker_last_gid != cur_gid)) {
        zvp_runtime_t *mut_rt = zvp_runtime_get();
        if (mut_rt) {
            pose_picker_rebuild_grid(mut_rt);
        }
    }
}

lv_obj_t *zvp_ui_pose_subpage_initial_focus(void)
{
    return s_pose.opt_btns[0] ? s_pose.opt_btns[0] : s_pose.btn_back;
}

static lv_obj_t *pose_first_valid_cell(void)
{
    for (uint32_t i = 0u; i < ZVP_POSE_PICKER_CELLS; ++i) {
        if (s_pose.cell_valid[i] && s_pose.cell_btns[i]) return s_pose.cell_btns[i];
    }
    return s_pose.btn_tab_poses;
}

bool zvp_ui_pose_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    if (!s_pose.sub_open) return false;
    lv_obj_t *cur = ui->focused_obj;

    /* 1. 顶栏 3 键：btn_back / btn_toggle / btn_shoot */
    lv_obj_t *const hdr[3] = { s_pose.btn_back, s_pose.btn_toggle, s_pose.btn_shoot };
    for (int i = 0; i < 3; ++i) {
        if (cur == hdr[i]) {
            if (act_mask & ZVP_ACT_NAV_ENTER) {
                if (i == 0) on_sub_back_clicked(NULL);
                else if (i == 1) on_sub_toggle_clicked(NULL);
                else on_sub_shoot_clicked(NULL);
                return true;
            }
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
                if (i == 0 && (act_mask & ZVP_ACT_NAV_LEFT)) on_sub_back_clicked(NULL);
                else if (i > 0) zvp_ui_set_focus_obj(ui, hdr[i - 1]);
                return true;
            }
            if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
                if (i < 2) zvp_ui_set_focus_obj(ui, hdr[i + 1]);
                else zvp_ui_set_focus_obj(ui, s_pose.opt_btns[0]);
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_DOWN) {
                zvp_ui_set_focus_obj(ui, (i == 0) ? s_pose.opt_btns[0] : s_pose.btn_tab_poses);
                return true;
            }
            return true;
        }
    }

    /* 2. 左栏 7 项设置行 */
    for (uint32_t i = 0u; i < ZVP_POSE_OPT_ROWS; ++i) {
        if (cur == s_pose.opt_btns[i]) {
            if (act_mask & ZVP_ACT_NAV_ENTER) {
                pose_sub_trigger_opt(rt, i);
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_LEFT) {
                on_sub_back_clicked(NULL);
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_RIGHT) {
                zvp_ui_set_focus_obj(ui, (i == 0u) ? s_pose.btn_tab_poses : pose_first_valid_cell());
                return true;
            }
            if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
                if (i == 0u) zvp_ui_set_focus_obj(ui, s_pose.btn_back);
                else zvp_ui_set_focus_obj(ui, s_pose.opt_btns[i - 1u]);
                return true;
            }
            if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
                if (i + 1u < ZVP_POSE_OPT_ROWS) zvp_ui_set_focus_obj(ui, s_pose.opt_btns[i + 1u]);
                else zvp_ui_set_focus_obj(ui, pose_first_valid_cell());
                return true;
            }
            return true;
        }
    }

    /* 3. 右栏页签与翻页键 */
    lv_obj_t *const rtabs[4] = {
        s_pose.btn_tab_poses, s_pose.btn_tab_angles, s_pose.btn_pg_prev, s_pose.btn_pg_next
    };
    for (int i = 0; i < 4; ++i) {
        if (cur == rtabs[i]) {
            if (act_mask & ZVP_ACT_NAV_ENTER) {
                if (i == 0) on_sub_tab_poses_clicked(NULL);
                else if (i == 1) on_sub_tab_angles_clicked(NULL);
                else if (i == 2) on_sub_pg_prev_clicked(NULL);
                else on_sub_pg_next_clicked(NULL);
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_UP) {
                zvp_ui_set_focus_obj(ui, (i < 2) ? s_pose.btn_toggle : s_pose.btn_shoot);
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_DOWN) {
                lv_obj_t *fc = pose_first_valid_cell();
                if (fc && fc != s_pose.btn_tab_poses) zvp_ui_set_focus_obj(ui, fc);
                return true;
            }
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
                int j = i - 1;
                while (j >= 0 && lv_obj_has_flag(rtabs[j], LV_OBJ_FLAG_HIDDEN)) j--;
                if (j >= 0) zvp_ui_set_focus_obj(ui, rtabs[j]);
                else zvp_ui_set_focus_obj(ui, s_pose.opt_btns[0]);
                return true;
            }
            if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
                int j = i + 1;
                while (j < 4 && lv_obj_has_flag(rtabs[j], LV_OBJ_FLAG_HIDDEN)) j++;
                if (j < 4) zvp_ui_set_focus_obj(ui, rtabs[j]);
                else {
                    lv_obj_t *fc = pose_first_valid_cell();
                    if (fc && fc != s_pose.btn_tab_poses) zvp_ui_set_focus_obj(ui, fc);
                }
                return true;
            }
            return true;
        }
    }

    /* 4. 右栏 2x3 缩略图单元格 */
    for (uint32_t c = 0u; c < ZVP_POSE_PICKER_CELLS; ++c) {
        if (cur == s_pose.cell_btns[c]) {
            if (act_mask & ZVP_ACT_NAV_ENTER) {
                if (s_pose.cell_valid[c]) {
                    uint16_t idx = s_pose.cell_item_idx[c];
                    bool already_cur = (rt && rt->pose.item_count > 0u && rt->pose.cfg.sel_idx == idx);
                    if (rt) {
                        (void)zvp_pose_select_index(&rt->pose, idx);
                    }
                    s_pose.picker_dirty = true;
                    s_pose.prefs_dirty = true;
                    if (already_cur) {
                        on_sub_shoot_clicked(NULL);
                    } else {
                        pose_commit_ui_change(ui, true);
                    }
                }
                return true;
            }
            uint32_t col = c % 3u;
            uint32_t row = c / 3u;
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
                if (col > 0u && s_pose.cell_valid[c - 1u]) {
                    zvp_ui_set_focus_obj(ui, s_pose.cell_btns[c - 1u]);
                } else if ((act_mask & ZVP_ACT_DIAL_PREV) && c > 0u && s_pose.cell_valid[c - 1u]) {
                    zvp_ui_set_focus_obj(ui, s_pose.cell_btns[c - 1u]);
                } else {
                    zvp_ui_set_focus_obj(ui, s_pose.opt_btns[row == 0u ? 1u : 4u]);
                }
                return true;
            }
            if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
                if (c + 1u < ZVP_POSE_PICKER_CELLS && s_pose.cell_valid[c + 1u]) {
                    zvp_ui_set_focus_obj(ui, s_pose.cell_btns[c + 1u]);
                } else if (!lv_obj_has_flag(s_pose.btn_pg_next, LV_OBJ_FLAG_HIDDEN)) {
                    zvp_ui_set_focus_obj(ui, s_pose.btn_pg_next);
                }
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_UP) {
                if (row == 1u && s_pose.cell_valid[c - 3u]) {
                    zvp_ui_set_focus_obj(ui, s_pose.cell_btns[c - 3u]);
                } else {
                    zvp_ui_set_focus_obj(ui, s_pose.btn_tab_poses);
                }
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_DOWN) {
                if (row == 0u && s_pose.cell_valid[c + 3u]) {
                    zvp_ui_set_focus_obj(ui, s_pose.cell_btns[c + 3u]);
                } else {
                    zvp_ui_set_focus_obj(ui, s_pose.btn_shoot);
                }
                return true;
            }
            return true;
        }
    }

    zvp_ui_set_focus_obj(ui, zvp_ui_pose_subpage_initial_focus());
    return true;
}

void zvp_ui_pose_toggle(zvp_ui_t *ui, zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    if (zvp_pose_is_active(&rt->pose)) {
        (void)zvp_pose_set_enabled(&rt->pose, false);
        pose_flush_prefs_if_dirty();
        zvp_logf("[pose] disabled by %s", src ? src : "?");
        pose_commit_ui_change(ui, false);
        return;
    }

    (void)zvp_pose_scan_sd(&rt->pose);
    int rc = zvp_pose_set_enabled(&rt->pose, true);
    zvp_logf("[pose] enable by %s -> rc=%d err=%s items=%u groups=%u",
             src ? src : "?", rc, zvp_pose_err_name(rt->pose.last_err),
             (unsigned)rt->pose.item_count, (unsigned)rt->pose.group_count);
    if (rc == 0) {
        zvp_pose_show_toast(&rt->pose, zvp_monotonic_ms());
        zvp_input_set_pose_runtime_flags(&rt->input, true,
                                         rt->pose.cfg.rocker_switch != 0u,
                                         rt->pose.cfg.param_fade != 0u);
        if (rt->input.menu_visible) {
            rt->input.menu_visible = false;
            zvp_ui_set_visible(ui, false);
        } else {
            zvp_ui_refresh(ui);
            zvp_ui_sync_overlay(ui);
        }
    } else {
        pose_commit_ui_change(ui, false);
    }
}

void zvp_ui_pose_format_summary(const zvp_runtime_t *rt, char *buf, size_t cap, bool *out_active)
{
    if (!buf || cap == 0u) return;
    if (!rt) {
        buf[0] = '\0';
        if (out_active) *out_active = false;
        return;
    }
    bool act = zvp_pose_is_active(&rt->pose);
    if (out_active) *out_active = act;

    const zvp_pose_item_t *it = NULL;
    if (rt->pose.item_count > 0u) {
        uint16_t idx = (rt->pose.cfg.sel_idx < rt->pose.item_count) ? rt->pose.cfg.sel_idx : 0u;
        it = &rt->pose.items[idx];
    }
    if (!act && rt->pose.last_err == ZVP_POSE_ERR_DEXP_ACTIVE) {
        snprintf(buf, cap, "%s", ZVP_TR("与双重曝光互斥\n请先关闭重曝", "DExp Active\nStop DExp first", "Trùng Phơi kép\nTắt Phơi kép", "多重露光と排他\n先に多重露光を終了", "ชนกับภาพซ้อน\nปิดภาพซ้อนก่อน", "DExp Aktif\nHentikan dulu", "與雙重曝光互斥\n請先關閉重曝"));
    } else if (!it) {
        snprintf(buf, cap, "%s", ZVP_TR("SD卡 /ZVP/POSES\n放入 PNG/JPG/.zppose", "SD /ZVP/POSES\nPNG/JPG/.zppose", "SD /ZVP/POSES\nPNG/JPG/.zppose", "SD /ZVP/POSES へ\nPNG/JPG/.zppose を配置", "ใส่ PNG/JPG/.zppose ใน\nSD /ZVP/POSES", "SD /ZVP/POSES\nPNG/JPG/.zppose", "SD卡 /ZVP/POSES\n放入 PNG/JPG/.zppose"));
    } else {
        char short_g[24];
        pose_format_short_group_name(it->group_name[0] ? it->group_name : it->name,
                                     short_g, sizeof(short_g));
        snprintf(buf, cap, "%s · %s\n%s · %s",
                 short_g,
                 pose_rot_mode_label(rt->pose.cfg.rot_mode),
                 pose_color_label(rt->pose.cfg.color),
                 pose_alpha_label(rt->pose.cfg.alpha));
    }
}

void zvp_ui_pose_reset_state(void)
{
    s_pose.sub_open = false;
    zvp_ui_pose_overlay_detach();
}

#endif /* ZVP_FEAT_POSE_GUIDE */
