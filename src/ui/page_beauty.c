#include "zvp_ui_internal.h"
#include "zvp_beauty_probe.h"
#if ZVP_NEED_IMG_CODEC
#include "zvp_portrait_beauty.h"
#endif
#include <stdlib.h>

/* 「人像美颜」子页（归属影像磁贴，一屏并排双页签零滚动）：
 *
 * 第 1 排（拍前/拍后双独立开关 + 工作台）：
 *   [ 拍前·FC美肤: 开/关 ]   [ 拍后·自动修图: 开/关 ]   [ 修图工作台 > ]
 *
 * 第 2 排（清晰分段页签 + 独立预设栏）：
 *   [ FC调参 ] [ 修图调参 ] | (FC页)   [F1][F2][F3][F4][存预设][原厂]
 *                           | (修图页) [P1][P2][P3][P4][存预设][重置]
 *
 * 主体并排网格（y=128..410，零滚动一屏尽览）：
 *   - FC调参页签：  [档位: 低 中 高] + 通俗说明 + 2 列 × 6 行 = 12 个琥珀滑块卡片
 *   - 修图调参页签：自定义说明（无模板） + 2 列 × 3 行 = 6 个天蓝滑块卡片 + 底部状态条
 */
#define ZVP_FC_PARAM_COUNT    12u
#define ZVP_PR_PARAM_COUNT    6u
#define ZVP_COLOR_SKY_ACCENT  lv_color_hex(0x38BDF8)
#define ZVP_COLOR_AMBER_BAR   lv_color_hex(0xF59E0B)

typedef struct beauty_fc_cell {
    lv_obj_t *card;
    lv_obj_t *slider;
    lv_obj_t *lbl_val;
} beauty_fc_cell_t;

typedef struct beauty_fc_meta {
    const char *name;
    const char *tip;
    int         min_v;
    int         max_v;
    int         step;
} beauty_fc_meta_t;

typedef struct zvp_beauty_ui_ctx {
    lv_obj_t        *root;
    lv_obj_t        *btn_back;
    lv_obj_t        *lbl_head_info;

    /* 第 1 排：拍摄双开关 + 工作台 */
    lv_obj_t        *btn_fc_sw;
    lv_obj_t        *lbl_fc_sw;
    lv_obj_t        *btn_auto_sw;
    lv_obj_t        *lbl_auto_sw;
    lv_obj_t        *btn_studio;
    lv_obj_t        *lbl_studio;

    /* 第 2 排：页签 + 动态预设条 */
    lv_obj_t        *btn_tab_fc;
    lv_obj_t        *btn_tab_pr;
    lv_obj_t        *bar_fc;
    lv_obj_t        *btn_fc_slots[4]; /* F1..F4 */
    lv_obj_t        *lbl_fc_slots[4];
    lv_obj_t        *btn_fc_save;
    lv_obj_t        *btn_fc_stock;
    lv_obj_t        *bar_pr;
    lv_obj_t        *btn_pr_slots[4]; /* P1..P4 */
    lv_obj_t        *lbl_pr_slots[4];
    lv_obj_t        *btn_pr_save;
    lv_obj_t        *btn_pr_reset;

    /* 主体双页签并排网格 */
    lv_obj_t        *grid_fc;
    lv_obj_t        *btn_fc_levels[3]; /* 低 / 中 / 高 */
    lv_obj_t        *lbl_fc_tip;
    beauty_fc_cell_t fc_cells[ZVP_FC_PARAM_COUNT];

    lv_obj_t        *grid_pr;
    lv_obj_t        *pr_sliders[ZVP_PR_PARAM_COUNT];
    lv_obj_t        *pr_vals[ZVP_PR_PARAM_COUNT];
    lv_obj_t        *lbl_pr_status;

    int              active_tab;     /* 0=FC调参, 1=修图调参 */
    int              editing_idx;    /* -1=无, 0..11=FC选中/轮盘微调中 */
    int              fc_active_tip;  /* 当前顶部显示的说明索引 */
    void           (*on_exit)(zvp_ui_t *ui);
} zvp_beauty_ui_ctx_t;

static zvp_beauty_ui_ctx_t s_b;

static const beauty_fc_meta_t k_fc_meta[ZVP_FC_PARAM_COUNT] = {
    { "柔肤上限", "高档最大柔肤力度（原厂 256）",           0, 2047, 64 },
    { "整体倍率", "整表统一倍率（128=1.0x）",               0,  255,  8 },
    { "基础柔肤", "人脸较小时基础力度（原厂 64）",          0, 2047, 32 },
    { "细节保护", "越高越保留五官发丝（原厂 48）",          0,  255,  8 },
    { "小脸起点", "低于此尺寸用基础强度（原厂 75）",        1, 1000, 10 },
    { "亮度柔化", "肤色明暗过渡平滑（原厂 80）",            0, 2047, 40 },
    { "大脸上限", "达到此尺寸用满上限（原厂 200）",         2, 2000, 20 },
    { "皮肤融合", "磨皮与原图混合权重（原厂 300）",         0, 2047, 60 },
    { "平坦磨皮", "脸颊额头平坦区磨皮（原厂 75）",          0, 4095, 50 },
    { "平坦容差", "平坦区允许平滑色差上限",                 0,  255, 10 },
    { "边缘磨皮", "轮廓阴影交界柔化（原厂 200）",           0, 4095, 50 },
    { "边缘保边", "防止五官边界被抹糊阈值",                 0,  255,  5 },
};

static int clamp_int(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static uint32_t beauty_fc_get_field(const zvp_beauty_kknr_params_t *kp, uint32_t idx)
{
    if (!kp) return 0u;
    switch (idx) {
    case 0:  return kp->ss_hi;
    case 1:  return kp->gain;
    case 2:  return kp->ss_lo;
    case 3:  return kp->eps_th;
    case 4:  return kp->ss_sz_min;
    case 5:  return kp->lpf_yy;
    case 6:  return kp->ss_sz_max;
    case 7:  return kp->lpf_mp;
    case 8:  return kp->flat_mylev;
    case 9:  return kp->flat_diff;
    case 10: return kp->edge_mylev;
    case 11: return kp->edge_diff;
    default: return 0u;
    }
}

static void beauty_fc_set_field(zvp_beauty_kknr_params_t *kp, uint32_t idx, int val)
{
    if (!kp || idx >= ZVP_FC_PARAM_COUNT) return;
    int v = clamp_int(val, k_fc_meta[idx].min_v, k_fc_meta[idx].max_v);
    switch (idx) {
    case 0:  kp->ss_hi      = (uint16_t)v; break;
    case 1:  kp->gain       = (uint8_t)v;  break;
    case 2:  kp->ss_lo      = (uint16_t)v; break;
    case 3:  kp->eps_th     = (uint8_t)v;  break;
    case 4:  kp->ss_sz_min  = (uint16_t)v; break;
    case 5:  kp->lpf_yy     = (uint16_t)v; break;
    case 6:  kp->ss_sz_max  = (uint16_t)v; break;
    case 7:  kp->lpf_mp     = (uint16_t)v; break;
    case 8:  kp->flat_mylev = (uint16_t)v; break;
    case 9:  kp->flat_diff  = (uint8_t)v;  break;
    case 10: kp->edge_mylev = (uint16_t)v; break;
    case 11: kp->edge_diff  = (uint8_t)v;  break;
    default: break;
    }
}

static void beauty_fc_fmt_val(uint32_t idx, uint32_t v, char *buf, size_t cap)
{
    if (idx == 1u) {
        snprintf(buf, cap, "%.1fx", (double)v / 128.0);
    } else {
        snprintf(buf, cap, "%u", (unsigned)v);
    }
}

/* 识别当前 KKNR 档位：-1=原厂关闭, 0=低, 1=中, 2=高, 3=自定义 */
static int beauty_detect_kknr_level(const zvp_beauty_kknr_params_t *kp)
{
    if (!kp || !kp->enabled) return -1;
    if (kp->ss_hi == 180u && kp->ss_lo == 45u && kp->flat_mylev == 60u && kp->lpf_yy == 60u) {
        return 0;
    }
    if (kp->ss_hi == 512u && kp->ss_lo == 128u && kp->flat_mylev == 240u && kp->lpf_yy == 200u) {
        return 1;
    }
    if (kp->ss_hi == 1200u && kp->ss_lo == 320u && kp->flat_mylev == 800u && kp->lpf_yy == 600u) {
        return 2;
    }
    return 3;
}

#if ZVP_NEED_IMG_CODEC
/* 全屏「人像修图工作台」：顶部 480x270 实时预览 + 左右切图 + 中间工具条 + 底部 2x3 拖动条 */
typedef struct beauty_studio_ctx {
    lv_obj_t       *modal;
    lv_obj_t       *img;
    lv_obj_t       *btn_prev;
    lv_obj_t       *btn_next;
    lv_obj_t       *lbl_badge;
    lv_obj_t       *lbl_status;
    lv_obj_t       *btn_cmp;
    lv_obj_t       *lbl_cmp;
    lv_obj_t       *btn_presets[ZVP_PB_PRESET_SLOTS];
    lv_obj_t       *lbl_presets[ZVP_PB_PRESET_SLOTS];
    lv_obj_t       *sliders[6];
    lv_obj_t       *svals[6];
    lv_image_dsc_t  dsc;
    uint8_t        *orig_rgb;
    uint8_t        *bty_rgb;
    uint16_t       *disp_565;
    int             pw;
    int             ph;
    int             view_mode; /* 0=美颜, 1=原图, 2=分屏 */
    bool            open;
    zvp_pb_face_t   face;
    char            src_path[ZVP_PB_PATH_MAX];
    char            photo_list[ZVP_PB_MAX_LIST_JPGS][ZVP_PB_PATH_MAX];
    int             photo_cnt;
    int             photo_idx;
} beauty_studio_ctx_t;

static beauty_studio_ctx_t s_st;

static void studio_sync_nav_btns(void)
{
    if (!s_st.open) return;
    bool show_nav = (s_st.photo_cnt > 1);
    if (s_st.btn_prev) {
        if (show_nav) lv_obj_clear_flag(s_st.btn_prev, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_st.btn_prev, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_st.btn_next) {
        if (show_nav) lv_obj_clear_flag(s_st.btn_next, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_st.btn_next, LV_OBJ_FLAG_HIDDEN);
    }
}

static void studio_update_badge(void)
{
    if (!s_st.open || !s_st.lbl_badge) return;
    const char *base = strrchr(s_st.src_path, '/');
    base = base ? (base + 1) : s_st.src_path;
    static const char *const k_vm[3] = { "美颜", "原图", "分屏" };
    char b[320];
    if (s_st.photo_cnt > 0) {
        snprintf(b, sizeof(b), "%s  %d/%d · %s",
                 base[0] ? base : "无照片",
                 s_st.photo_idx + 1, s_st.photo_cnt,
                 k_vm[s_st.view_mode % 3]);
    } else {
        snprintf(b, sizeof(b), "%s · %s",
                 base[0] ? base : "无照片",
                 k_vm[s_st.view_mode % 3]);
    }
    zvp_ui_set_label_if_changed(s_st.lbl_badge, b);
    if (s_st.lbl_cmp) {
        zvp_ui_set_label_if_changed(s_st.lbl_cmp, k_vm[s_st.view_mode % 3]);
    }
}

static void studio_render_preview(void)
{
    if (!s_st.open || !s_st.orig_rgb || !s_st.bty_rgb || !s_st.disp_565 || !s_st.img) return;
    size_t bytes = (size_t)s_st.pw * (size_t)s_st.ph * 3u;
    memcpy(s_st.bty_rgb, s_st.orig_rgb, bytes);
    zvp_pb_params_t pp;
    zvp_pb_get_params(&pp);
    zvp_pb_face_t used;
    (void)zvp_pb_apply_inplace(s_st.bty_rgb, s_st.pw, s_st.ph, &pp, &s_st.face, &used);
    zvp_pb_preview_to_rgb565(s_st.orig_rgb, s_st.bty_rgb, s_st.pw, s_st.ph,
                             s_st.view_mode, s_st.disp_565);
    lv_obj_invalidate(s_st.img);
    studio_update_badge();
}

static void studio_sync_sliders(void)
{
    if (!s_st.open) return;
    zvp_pb_params_t pp;
    zvp_pb_get_params(&pp);
    int vals[6] = {
        (int)pp.smooth, (int)pp.whiten, (int)pp.tone,
        (int)pp.deoil, (int)pp.big_eye, (int)pp.thin_face
    };
    for (int i = 0; i < 6; ++i) {
        if (s_st.sliders[i]) lv_slider_set_value(s_st.sliders[i], vals[i], LV_ANIM_OFF);
        if (s_st.svals[i]) {
            char vb[16];
            if (i == 2) snprintf(vb, sizeof(vb), "%+d", vals[i]);
            else snprintf(vb, sizeof(vb), "%d", vals[i]);
            zvp_ui_set_label_if_changed(s_st.svals[i], vb);
        }
    }
}

static void studio_free_bufs(void)
{
    if (s_st.img) {
        lv_image_set_src(s_st.img, NULL);
    }
    free(s_st.orig_rgb); s_st.orig_rgb = NULL;
    free(s_st.bty_rgb);  s_st.bty_rgb  = NULL;
    free(s_st.disp_565); s_st.disp_565 = NULL;
    s_st.pw = 0; s_st.ph = 0;
}

static void studio_load_photo(const char *path)
{
    if (!s_st.open) return;
    if (s_st.lbl_status) {
        zvp_ui_set_label_if_changed(s_st.lbl_status, "加载中...");
    }
    studio_free_bufs();
    memset(&s_st.face, 0, sizeof(s_st.face));
    s_st.src_path[0] = '\0';

    int w = 0, h = 0;
    uint8_t *orig = NULL;
    int rc = zvp_pb_preview_load(path, 480, 270, &orig, &w, &h,
                                 &s_st.face, s_st.src_path, sizeof(s_st.src_path));
    if (rc == 0 && orig && w > 0 && h > 0) {
        s_st.orig_rgb = orig;
        s_st.bty_rgb  = (uint8_t *)malloc((size_t)w * (size_t)h * 3u);
        s_st.disp_565 = (uint16_t *)malloc((size_t)w * (size_t)h * 2u);
        if (s_st.bty_rgb && s_st.disp_565) {
            s_st.pw = w;
            s_st.ph = h;
            s_st.view_mode = 0;
            memset(&s_st.dsc, 0, sizeof(s_st.dsc));
            s_st.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
            s_st.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
            s_st.dsc.header.w = (uint32_t)w;
            s_st.dsc.header.h = (uint32_t)h;
            s_st.dsc.header.stride = (uint32_t)w * 2u;
            s_st.dsc.data_size = (uint32_t)w * (uint32_t)h * 2u;
            s_st.dsc.data = (const uint8_t *)s_st.disp_565;
            lv_image_set_src(s_st.img, &s_st.dsc);
            lv_obj_set_pos(s_st.img, (640 - w) / 2, (272 - h) / 2);
            lv_obj_set_size(s_st.img, w, h);
            studio_render_preview();
            if (s_st.lbl_status) {
                zvp_ui_set_label_if_changed(s_st.lbl_status, "");
            }
        } else {
            studio_free_bufs();
            zvp_ui_set_label_if_changed(s_st.lbl_badge, "内存不足");
            if (s_st.lbl_status) zvp_ui_set_label_if_changed(s_st.lbl_status, "");
        }
    } else {
        free(orig);
        zvp_ui_set_label_if_changed(s_st.lbl_badge, "未找到照片，请先拍照");
        if (s_st.lbl_status) zvp_ui_set_label_if_changed(s_st.lbl_status, "");
    }
    studio_sync_nav_btns();
}

static void studio_switch_photo(int delta)
{
    if (!s_st.open || s_st.photo_cnt <= 1) return;
    int next = (s_st.photo_idx + delta) % s_st.photo_cnt;
    if (next < 0) next += s_st.photo_cnt;
    s_st.photo_idx = next;
    studio_load_photo(s_st.photo_list[next]);
}

static void on_studio_nav_clicked(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    studio_switch_photo(delta);
}

static void studio_close(void)
{
    if (!s_st.open) return;
    studio_free_bufs();
    if (s_st.modal) {
        lv_obj_delete(s_st.modal);
    }
    memset(&s_st, 0, sizeof(s_st));
}

static void on_studio_slider_changed(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    if (!s_st.open || idx < 0 || idx >= 6) return;
    int v = (int)lv_slider_get_value(s_st.sliders[idx]);
    zvp_pb_params_t pp;
    zvp_pb_get_params(&pp);
    switch (idx) {
    case 0: pp.smooth    = (uint8_t)v; break;
    case 1: pp.whiten    = (uint8_t)v; break;
    case 2: pp.tone      = (int8_t)v;  break;
    case 3: pp.deoil     = (uint8_t)v; break;
    case 4: pp.big_eye   = (uint8_t)v; break;
    case 5: pp.thin_face = (uint8_t)v; break;
    default: break;
    }
    zvp_pb_set_params(&pp);
    if (s_st.svals[idx]) {
        char vb[16];
        if (idx == 2) snprintf(vb, sizeof(vb), "%+d", v);
        else snprintf(vb, sizeof(vb), "%d", v);
        zvp_ui_set_label_if_changed(s_st.svals[idx], vb);
    }
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        studio_render_preview();
    }
}

static void on_studio_img_clicked(lv_event_t *e)
{
    (void)e;
    if (!s_st.open || !s_st.orig_rgb) return;
    s_st.view_mode = (s_st.view_mode + 1) % 3;
    zvp_pb_preview_to_rgb565(s_st.orig_rgb, s_st.bty_rgb, s_st.pw, s_st.ph,
                             s_st.view_mode, s_st.disp_565);
    lv_obj_invalidate(s_st.img);
    studio_update_badge();
}

static void studio_sync_preset_btns(void)
{
    if (!s_st.open) return;
    zvp_pb_preset_store_t ps;
    zvp_pb_get_preset_store(&ps);
    for (int i = 0; i < (int)ZVP_PB_PRESET_SLOTS; ++i) {
        if (!s_st.btn_presets[i] || !s_st.lbl_presets[i]) continue;
        char txt[16];
        snprintf(txt, sizeof(txt), ps.used[i] ? "P%d*" : "P%d", i + 1);
        zvp_ui_set_label_if_changed(s_st.lbl_presets[i], txt);
        bool act = (ps.active_slot == (uint8_t)i);
        zvp_ui_set_mini_btn_tone(s_st.btn_presets[i],
                                 act ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
    }
}

static void on_studio_bar_btn(lv_event_t *e)
{
    uint32_t code = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (!s_st.open) return;
    if (code == 0u) {
        studio_close();
        zvp_runtime_t *rt = zvp_runtime_get();
        if (rt) zvp_ui_refresh(&rt->ui);
        return;
    } else if (code >= 1u && code <= 4u) {
        (void)zvp_pb_select_user_preset((int)code - 1);
        studio_sync_preset_btns();
        studio_sync_sliders();
        s_st.view_mode = 0;
        studio_render_preview();
        if (s_st.lbl_status) {
            char sb[48];
            zvp_pb_preset_store_t st;
            zvp_pb_get_preset_store(&st);
            snprintf(sb, sizeof(sb), st.used[code - 1u] ? "已载入 P%u" : "P%u (空槽)", (unsigned)code);
            zvp_ui_set_label_if_changed(s_st.lbl_status, sb);
        }
    } else if (code == 5u) {
        on_studio_img_clicked(NULL);
    } else if (code == 6u) {
        zvp_pb_preset_store_t st;
        zvp_pb_get_preset_store(&st);
        int slot = (int)(st.active_slot % ZVP_PB_PRESET_SLOTS);
        int rc = zvp_pb_save_user_preset(slot);
        studio_sync_preset_btns();
        if (s_st.lbl_status) {
            char sb[48];
            if (rc == 0) snprintf(sb, sizeof(sb), "已存 P%d", slot + 1);
            else snprintf(sb, sizeof(sb), "存预设失败 %d", rc);
            zvp_ui_set_label_if_changed(s_st.lbl_status, sb);
        }
    } else if (code == 7u) {
        int rc = zvp_pb_start_job(s_st.src_path[0] ? s_st.src_path : NULL, NULL);
        if (s_st.lbl_status) {
            zvp_ui_set_label_if_changed(s_st.lbl_status,
                                        (rc == 0) ? "保存高清副本中..." : "保存失败/忙");
        }
    }
}

static lv_obj_t *studio_make_nav_btn(lv_obj_t *parent, int x, int y, const char *txt, int delta)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, 58, 64);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x1C2028), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_80, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x3A4354), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn, lv_color_hex(0x465166), 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_add_event_cb(btn, on_studio_nav_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)delta);
    lv_obj_t *lbl = zvp_ui_make_label(btn, txt, &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lbl);
    return btn;
}

static void studio_open(void)
{
    if (s_st.open) studio_close();
    memset(&s_st, 0, sizeof(s_st));
    s_st.open = true;

    s_st.modal = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(s_st.modal, 0, 0);
    lv_obj_set_size(s_st.modal, 640, 480);
    lv_obj_set_style_bg_color(s_st.modal, lv_color_hex(0x101216), 0);
    lv_obj_set_style_bg_opa(s_st.modal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_st.modal, 0, 0);
    lv_obj_set_style_radius(s_st.modal, 0, 0);
    lv_obj_set_style_pad_all(s_st.modal, 0, 0);
    lv_obj_clear_flag(s_st.modal, LV_OBJ_FLAG_SCROLLABLE);

    /* 上部预览区：480x270 居中，左右 80px 黑边放 < / > 切图大按钮不遮挡画面 */
    lv_obj_t *stage = lv_obj_create(s_st.modal);
    lv_obj_set_pos(stage, 0, 0);
    lv_obj_set_size(stage, 640, 272);
    lv_obj_set_style_bg_color(stage, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(stage, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(stage, 0, 0);
    lv_obj_set_style_pad_all(stage, 0, 0);
    lv_obj_clear_flag(stage, LV_OBJ_FLAG_SCROLLABLE);

    s_st.img = lv_image_create(stage);
    lv_obj_add_flag(s_st.img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_st.img, on_studio_img_clicked, LV_EVENT_CLICKED, NULL);

    s_st.btn_prev = studio_make_nav_btn(stage, 10, 104, "<", -1);
    s_st.btn_next = studio_make_nav_btn(stage, 572, 104, ">", 1);

    lv_obj_t *badge_bg = lv_obj_create(stage);
    lv_obj_set_pos(badge_bg, 8, 6);
    lv_obj_set_size(badge_bg, 390, 26);
    lv_obj_set_style_bg_color(badge_bg, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(badge_bg, LV_OPA_60, 0);
    lv_obj_set_style_border_width(badge_bg, 0, 0);
    lv_obj_set_style_radius(badge_bg, 6, 0);
    lv_obj_set_style_pad_all(badge_bg, 0, 0);
    s_st.lbl_badge = zvp_ui_make_label(badge_bg, "加载照片中...", &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_set_pos(s_st.lbl_badge, 8, 3);

    s_st.lbl_status = zvp_ui_make_label(stage, "", &zvp_font_zh18, lv_color_hex(0x7FE8A2));
    lv_obj_set_pos(s_st.lbl_status, 404, 9);
    lv_obj_set_width(s_st.lbl_status, 228);
    lv_obj_set_style_text_align(s_st.lbl_status, LV_TEXT_ALIGN_RIGHT, 0);

    /* 中间工具条：返回 + 用户预设槽 P1..P4 + 分屏 + 存预设 + 保存高清 */
    static const char *const k_btxt[8] = { "返回", "P1", "P2", "P3", "P4", "分屏", "存预设", "保存高清" };
    static const int k_bw[8] = { 62, 54, 54, 54, 54, 72, 94, 130 };
    int bx = 15;
    for (int i = 0; i < 8; ++i) {
        lv_obj_t *btn = lv_button_create(s_st.modal);
        lv_obj_set_pos(btn, bx, 278);
        lv_obj_set_size(btn, k_bw[i], 34);
        zvp_ui_style_m1_mini_btn(btn, (i == 7) ? ZVP_UI_TONE_GREEN : ((i == 6) ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL));
        lv_obj_add_event_cb(btn, on_studio_bar_btn, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_t *lbl = zvp_ui_make_label(btn, k_btxt[i], &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_center(lbl);
        if (i >= 1 && i <= 4) {
            s_st.btn_presets[i - 1] = btn;
            s_st.lbl_presets[i - 1] = lbl;
        } else if (i == 5) {
            s_st.btn_cmp = btn;
            s_st.lbl_cmp = lbl;
        }
        bx += k_bw[i] + 5;
    }
    studio_sync_preset_btns();

    /* 下部 2x3 拖动条区（6 个参数一屏全显，直接手指拖） */
    static const char *const k_sn[6] = { "磨皮", "美白", "肤色", "去油光", "大眼", "瘦脸" };
    static const int k_min[6] = { 0, 0, -50, 0, 0, 0 };
    static const int k_max[6] = { 100, 100, 50, 100, 100, 100 };
    for (int i = 0; i < 6; ++i) {
        int col = i / 3;
        int row = i % 3;
        int px = (col == 0) ? 14 : 328;
        int py = 324 + row * 50;

        lv_obj_t *card = lv_obj_create(s_st.modal);
        lv_obj_set_pos(card, px, py);
        lv_obj_set_size(card, 298, 44);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x1C2028), 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(card, lv_color_hex(0x2F3644), 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_radius(card, 8, 0);
        lv_obj_set_style_pad_all(card, 0, 0);
        lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *nm = zvp_ui_make_label(card, k_sn[i], &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(nm, 10, 11);

        lv_obj_t *sl = lv_slider_create(card);
        lv_obj_set_pos(sl, 76, 16);
        lv_obj_set_size(sl, 166, 12);
        lv_slider_set_range(sl, k_min[i], k_max[i]);
        lv_obj_set_style_bg_color(sl, lv_color_hex(0x363E4D), LV_PART_MAIN);
        lv_obj_set_style_bg_color(sl, lv_color_hex(0xF5B642), LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(sl, lv_color_hex(0xFFFFFF), LV_PART_KNOB);
        lv_obj_set_style_pad_all(sl, 6, LV_PART_KNOB);
        lv_obj_add_event_cb(sl, on_studio_slider_changed, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)i);
        lv_obj_add_event_cb(sl, on_studio_slider_changed, LV_EVENT_RELEASED, (void *)(uintptr_t)i);
        s_st.sliders[i] = sl;

        lv_obj_t *vl = zvp_ui_make_label(card, "0", &zvp_font_zh18, lv_color_hex(0xF5B642));
        lv_obj_set_pos(vl, 250, 11);
        lv_obj_set_width(vl, 40);
        lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_RIGHT, 0);
        s_st.svals[i] = vl;
    }

    studio_sync_sliders();

    /* 先扫描目录获取最近最多 64 张照片（零解码毫秒级），再加载当前/最新照片 */
    s_st.photo_cnt = zvp_pb_list_jpgs(s_st.photo_list, (int)ZVP_PB_MAX_LIST_JPGS);
    s_st.photo_idx = 0;
    studio_load_photo(NULL);
    if (s_st.src_path[0]) {
        int found = -1;
        for (int i = 0; i < s_st.photo_cnt; ++i) {
            if (strcmp(s_st.photo_list[i], s_st.src_path) == 0) {
                found = i;
                break;
            }
        }
        if (found >= 0) {
            s_st.photo_idx = found;
        } else if (s_st.photo_cnt < (int)ZVP_PB_MAX_LIST_JPGS) {
            for (int i = s_st.photo_cnt; i > 0; --i) {
                memcpy(s_st.photo_list[i], s_st.photo_list[i - 1], ZVP_PB_PATH_MAX);
            }
            snprintf(s_st.photo_list[0], ZVP_PB_PATH_MAX, "%s", s_st.src_path);
            s_st.photo_cnt++;
            s_st.photo_idx = 0;
        }
        studio_sync_nav_btns();
        studio_update_badge();
    }
}
#endif

static void beauty_apply_tab(void)
{
    bool is_fc = (s_b.active_tab == 0);
    if (s_b.bar_fc) {
        if (is_fc) lv_obj_clear_flag(s_b.bar_fc, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_b.bar_fc, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_b.grid_fc) {
        if (is_fc) lv_obj_clear_flag(s_b.grid_fc, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_b.grid_fc, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_b.bar_pr) {
        if (!is_fc) lv_obj_clear_flag(s_b.bar_pr, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_b.bar_pr, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_b.grid_pr) {
        if (!is_fc) lv_obj_clear_flag(s_b.grid_pr, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_b.grid_pr, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_b.btn_tab_fc) {
        zvp_ui_set_mini_btn_tone(s_b.btn_tab_fc, is_fc ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
    }
    if (s_b.btn_tab_pr) {
        zvp_ui_set_mini_btn_tone(s_b.btn_tab_pr, !is_fc ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
    }
    if (!is_fc && s_b.editing_idx >= 0) {
        if (s_b.fc_cells[s_b.editing_idx].card) {
            zvp_ui_set_row_editing(s_b.fc_cells[s_b.editing_idx].card, false);
        }
        s_b.editing_idx = -1;
    }
}

static void beauty_fc_set_tip(uint32_t idx)
{
    if (idx >= ZVP_FC_PARAM_COUNT || !s_b.lbl_fc_tip) return;
    s_b.fc_active_tip = (int)idx;
    zvp_ui_set_label_if_changed(s_b.lbl_fc_tip, k_fc_meta[idx].tip);
}

static void beauty_step_fc_param(zvp_runtime_t *rt, uint32_t idx, int delta, const char *src)
{
    if (!rt || idx >= ZVP_FC_PARAM_COUNT) return;
    zvp_beauty_kknr_params_t kp;
    zvp_beauty_kknr_get_params(&kp);
    int cur = (int)beauty_fc_get_field(&kp, idx);
    beauty_fc_set_field(&kp, idx, cur + delta * k_fc_meta[idx].step);
    (void)zvp_beauty_kknr_apply(&kp);
    beauty_fc_set_tip(idx);
    zvp_logf("[beauty] ui %s fc=%u delta=%d", src ? src : "?", (unsigned)idx, delta);
    zvp_beauty_probe_refresh_physical();
    zvp_ui_refresh(&rt->ui);
}

static void on_beauty_back_clicked(lv_event_t *e)
{
    (void)e;
    if (s_b.editing_idx >= 0 && s_b.fc_cells[s_b.editing_idx].card) {
        zvp_ui_set_row_editing(s_b.fc_cells[s_b.editing_idx].card, false);
    }
    s_b.editing_idx = -1;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt && s_b.on_exit) {
        s_b.on_exit(&rt->ui);
    }
}

static void on_beauty_topbtn_clicked(lv_event_t *e)
{
    uint32_t code = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;

    if (code == 0u) {
        zvp_ui_set_focus_obj(&rt->ui, s_b.btn_fc_sw);
        zvp_beauty_kknr_params_t kp;
        zvp_beauty_kknr_get_params(&kp);
        if (kp.enabled) {
            (void)zvp_beauty_kknr_restore("fc_sw_off");
        } else {
            /* 恢复当前选中的 FC 预设 F1-F4（不再硬编码覆盖成强力） */
            (void)zvp_beauty_kknr_enable_active();
        }
    } else if (code == 1u) {
        zvp_ui_set_focus_obj(&rt->ui, s_b.btn_auto_sw);
#if ZVP_NEED_IMG_CODEC
        zvp_pb_params_t pp;
        zvp_pb_get_params(&pp);
        zvp_pb_set_auto_after(!pp.auto_after);
#endif
    } else if (code == 2u) {
#if ZVP_NEED_IMG_CODEC
        studio_open();
        return;
#endif
    }
    zvp_ui_refresh(&rt->ui);
}

static void on_beauty_tab_clicked(lv_event_t *e)
{
    int tab = (int)(intptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    s_b.active_tab = (tab == 1) ? 1 : 0;
    beauty_apply_tab();
    zvp_ui_refresh(&rt->ui);
}

static void on_beauty_fc_bar_clicked(lv_event_t *e)
{
    uint32_t code = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (code < 4u) {
        (void)zvp_beauty_kknr_select_user_preset((int)code);
    } else if (code == 4u) {
        zvp_beauty_kknr_preset_store_t st;
        zvp_beauty_kknr_get_preset_store(&st);
        (void)zvp_beauty_kknr_save_user_preset((int)(st.active_slot % ZVP_BEAUTY_KKNR_PRESET_SLOTS));
    } else if (code == 5u) {
        (void)zvp_beauty_kknr_restore("ui_stock_btn");
    }
    zvp_beauty_probe_refresh_physical();
    zvp_ui_refresh(&rt->ui);
}

static void on_beauty_fc_level_clicked(lv_event_t *e)
{
    int lvl = (int)(intptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    (void)zvp_beauty_kknr_apply_level(lvl);
    zvp_beauty_probe_refresh_physical();
    zvp_ui_refresh(&rt->ui);
}

static void on_beauty_pr_bar_clicked(lv_event_t *e)
{
    uint32_t code = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
#if ZVP_NEED_IMG_CODEC
    if (code < 4u) {
        (void)zvp_pb_select_user_preset((int)code);
    } else if (code == 4u) {
        zvp_pb_preset_store_t st;
        zvp_pb_get_preset_store(&st);
        (void)zvp_pb_save_user_preset((int)st.active_slot);
    } else if (code == 5u) {
        /* 重置为 6 项归零，不影响拍后自动开关 */
        zvp_pb_params_t pp;
        zvp_pb_get_params(&pp);
        pp.smooth = 0u;
        pp.whiten = 0u;
        pp.tone = 0;
        pp.deoil = 0u;
        pp.big_eye = 0u;
        pp.thin_face = 0u;
        zvp_pb_set_params(&pp);
    }
#endif
    zvp_ui_refresh(&rt->ui);
}

static void on_beauty_fc_card_clicked(lv_event_t *e)
{
    uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx >= ZVP_FC_PARAM_COUNT) return;
    zvp_ui_set_focus_obj(&rt->ui, s_b.fc_cells[idx].card);
    beauty_fc_set_tip(idx);
    if (s_b.editing_idx == (int)idx) {
        s_b.editing_idx = -1;
        zvp_ui_set_row_editing(s_b.fc_cells[idx].card, false);
    } else {
        if (s_b.editing_idx >= 0) {
            zvp_ui_set_row_editing(s_b.fc_cells[s_b.editing_idx].card, false);
        }
        s_b.editing_idx = (int)idx;
        zvp_ui_set_row_editing(s_b.fc_cells[idx].card, true);
    }
}

static void on_beauty_fc_slider(lv_event_t *e)
{
    uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= ZVP_FC_PARAM_COUNT || !s_b.fc_cells[idx].slider) return;
    int v = (int)lv_slider_get_value(s_b.fc_cells[idx].slider);
    lv_event_code_t code = lv_event_get_code(e);

    if (s_b.fc_cells[idx].lbl_val) {
        char vb[24];
        beauty_fc_fmt_val(idx, (uint32_t)v, vb, sizeof(vb));
        zvp_ui_set_label_if_changed(s_b.fc_cells[idx].lbl_val, vb);
    }
    if (s_b.editing_idx != (int)idx) {
        if (s_b.editing_idx >= 0 && s_b.fc_cells[s_b.editing_idx].card) {
            zvp_ui_set_row_editing(s_b.fc_cells[s_b.editing_idx].card, false);
        }
        s_b.editing_idx = (int)idx;
        if (s_b.fc_cells[idx].card) {
            zvp_ui_set_row_editing(s_b.fc_cells[idx].card, true);
        }
    }
    beauty_fc_set_tip(idx);

    if (code == LV_EVENT_RELEASED) {
        zvp_beauty_kknr_params_t kp;
        zvp_beauty_kknr_get_params(&kp);
        beauty_fc_set_field(&kp, idx, v);
        (void)zvp_beauty_kknr_apply(&kp);
        zvp_beauty_probe_refresh_physical();
        zvp_runtime_t *rt = zvp_runtime_get();
        if (rt) zvp_ui_refresh(&rt->ui);
    }
}

#if ZVP_NEED_IMG_CODEC
static void on_beauty_pr_slider(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= (int)ZVP_PR_PARAM_COUNT || !s_b.pr_sliders[idx]) return;
    int v = (int)lv_slider_get_value(s_b.pr_sliders[idx]);
    zvp_pb_params_t pp;
    zvp_pb_get_params(&pp);
    switch (idx) {
    case 0: pp.smooth    = (uint8_t)v; break;
    case 1: pp.whiten    = (uint8_t)v; break;
    case 2: pp.tone      = (int8_t)v;  break;
    case 3: pp.deoil     = (uint8_t)v; break;
    case 4: pp.big_eye   = (uint8_t)v; break;
    case 5: pp.thin_face = (uint8_t)v; break;
    default: break;
    }
    zvp_pb_set_params(&pp);
    if (s_b.pr_vals[idx]) {
        char vb[16];
        if (idx == 2) snprintf(vb, sizeof(vb), "%+d", v);
        else snprintf(vb, sizeof(vb), "%d", v);
        zvp_ui_set_label_if_changed(s_b.pr_vals[idx], vb);
    }
}
#endif

static lv_obj_t *beauty_make_chip_btn(lv_obj_t *parent, int x, int y, int w, int h,
                                      const char *txt, zvp_ui_tone_t tone,
                                      lv_event_cb_t cb, void *ud, lv_obj_t **out_lbl)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    zvp_ui_style_m1_mini_btn(btn, tone);
    if (cb) lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t *lbl = zvp_ui_make_label(btn, txt, &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lbl);
    if (out_lbl) *out_lbl = lbl;
    return btn;
}

void zvp_ui_beauty_subpage_build(zvp_ui_t *ui, lv_obj_t *parent,
                                void (*on_exit)(zvp_ui_t *ui))
{
    (void)ui;
    memset(&s_b, 0, sizeof(s_b));
    s_b.editing_idx = -1;
    s_b.active_tab = 0;
    s_b.fc_active_tip = 0;
    s_b.root = parent;
    s_b.on_exit = on_exit;

    (void)zvp_beauty_kknr_probe_and_snapshot();

    (void)zvp_ui_make_m1_subhead(parent,
                                 ZVP_TR("人像美颜", "Portrait Beauty", "Beauty", "美顔", "ปรับผิวสวย", "Beauty", "人像美顏"),
                                 on_beauty_back_clicked, NULL,
                                 &s_b.btn_back, &s_b.lbl_head_info);

    /* 第 1 排：拍前/拍后双独立开关 + 修图工作台入口 (避开 subhead 0..56 -> y=60, h=38) */
    s_b.btn_fc_sw = beauty_make_chip_btn(parent, 16, 60, 228, 38, "", ZVP_UI_TONE_NEUTRAL,
                                         on_beauty_topbtn_clicked, (void *)(uintptr_t)0u, &s_b.lbl_fc_sw);
    s_b.btn_auto_sw = beauty_make_chip_btn(parent, 252, 60, 228, 38, "", ZVP_UI_TONE_NEUTRAL,
                                           on_beauty_topbtn_clicked, (void *)(uintptr_t)1u, &s_b.lbl_auto_sw);
    s_b.btn_studio = beauty_make_chip_btn(parent, 488, 60, 136, 38, "", ZVP_UI_TONE_GREEN,
                                          on_beauty_topbtn_clicked, (void *)(uintptr_t)2u, &s_b.lbl_studio);

    /* 第 2 排：清晰分段页签 (FC调参 / 修图调参) + 独立预设栏 (y=104, h=34) */
    s_b.btn_tab_fc = beauty_make_chip_btn(parent, 16, 104, 96, 34,
                                          ZVP_TR("FC调参", "FC Tune", "FC", "FC調整", "FC", "FC", "FC調參"),
                                          ZVP_UI_TONE_AMBER, on_beauty_tab_clicked, (void *)(intptr_t)0, NULL);
    s_b.btn_tab_pr = beauty_make_chip_btn(parent, 116, 104, 102, 34,
                                          ZVP_TR("修图调参", "Retouch", "Retouch", "補正調整", "ปรับแต่ง", "Retouch", "修圖調參"),
                                          ZVP_UI_TONE_NEUTRAL, on_beauty_tab_clicked, (void *)(intptr_t)1, NULL);

    /* FC 独立预设条 (x=226..624, w=398, h=34) */
    s_b.bar_fc = lv_obj_create(parent);
    lv_obj_set_pos(s_b.bar_fc, 226, 104);
    lv_obj_set_size(s_b.bar_fc, 398, 34);
    lv_obj_set_style_bg_opa(s_b.bar_fc, 0, 0);
    lv_obj_set_style_border_width(s_b.bar_fc, 0, 0);
    lv_obj_set_style_pad_all(s_b.bar_fc, 0, 0);
    lv_obj_clear_flag(s_b.bar_fc, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < 4; ++i) {
        char fn[8];
        snprintf(fn, sizeof(fn), "F%d", i + 1);
        s_b.btn_fc_slots[i] = beauty_make_chip_btn(s_b.bar_fc, i * 58, 0, 54, 34,
                                                   fn, ZVP_UI_TONE_NEUTRAL,
                                                   on_beauty_fc_bar_clicked, (void *)(uintptr_t)i, &s_b.lbl_fc_slots[i]);
    }
    s_b.btn_fc_save = beauty_make_chip_btn(s_b.bar_fc, 236, 0, 82, 34,
                                           ZVP_TR("存预设", "Save", "Lưu", "保存", "บันทึก", "Simpan", "存預設"),
                                           ZVP_UI_TONE_AMBER,
                                           on_beauty_fc_bar_clicked, (void *)(uintptr_t)4u, NULL);
    s_b.btn_fc_stock = beauty_make_chip_btn(s_b.bar_fc, 324, 0, 74, 34,
                                            ZVP_TR("原厂", "Stock", "Stock", "純正", "เดิม", "Asli", "原廠"),
                                            ZVP_UI_TONE_NEUTRAL,
                                            on_beauty_fc_bar_clicked, (void *)(uintptr_t)5u, NULL);

    /* 修图独立预设条 (x=226..624, w=398, h=34) */
    s_b.bar_pr = lv_obj_create(parent);
    lv_obj_set_pos(s_b.bar_pr, 226, 104);
    lv_obj_set_size(s_b.bar_pr, 398, 34);
    lv_obj_set_style_bg_opa(s_b.bar_pr, 0, 0);
    lv_obj_set_style_border_width(s_b.bar_pr, 0, 0);
    lv_obj_set_style_pad_all(s_b.bar_pr, 0, 0);
    lv_obj_clear_flag(s_b.bar_pr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_b.bar_pr, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < 4; ++i) {
        char pn[8];
        snprintf(pn, sizeof(pn), "P%d", i + 1);
        s_b.btn_pr_slots[i] = beauty_make_chip_btn(s_b.bar_pr, i * 58, 0, 54, 34,
                                                   pn, ZVP_UI_TONE_NEUTRAL,
                                                   on_beauty_pr_bar_clicked, (void *)(uintptr_t)i, &s_b.lbl_pr_slots[i]);
    }
    s_b.btn_pr_save = beauty_make_chip_btn(s_b.bar_pr, 236, 0, 82, 34,
                                           ZVP_TR("存预设", "Save", "Lưu", "保存", "บันทึก", "Simpan", "存預設"),
                                           ZVP_UI_TONE_AMBER,
                                           on_beauty_pr_bar_clicked, (void *)(uintptr_t)4u, NULL);
    s_b.btn_pr_reset = beauty_make_chip_btn(s_b.bar_pr, 324, 0, 74, 34,
                                            ZVP_TR("重置", "Reset", "Reset", "戻す", "รีเซ็ต", "Reset", "重設"),
                                            ZVP_UI_TONE_NEUTRAL,
                                            on_beauty_pr_bar_clicked, (void *)(uintptr_t)5u, NULL);

    /* 主体页签 0：FC 调参（y=144..422；顶部档位 低/中/高 + 单行横排 2×6 琥珀滑块，文字与滑块横向错开零遮挡！） */
    s_b.grid_fc = lv_obj_create(parent);
    lv_obj_set_pos(s_b.grid_fc, 16, 144);
    lv_obj_set_size(s_b.grid_fc, 608, 278);
    lv_obj_set_style_bg_opa(s_b.grid_fc, 0, 0);
    lv_obj_set_style_border_width(s_b.grid_fc, 0, 0);
    lv_obj_set_style_pad_all(s_b.grid_fc, 0, 0);
    lv_obj_clear_flag(s_b.grid_fc, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *lvl_lbl = zvp_ui_make_label(s_b.grid_fc,
                                          ZVP_TR("档位:", "Lv:", "Lv:", "強度:", "ระดับ:", "Lv:", "檔位:"),
                                          &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(lvl_lbl, 0, 4);
    static const char *const k_lv_txt[3] = { "低", "中", "高" };
    for (int i = 0; i < 3; ++i) {
        s_b.btn_fc_levels[i] = beauty_make_chip_btn(s_b.grid_fc, 52 + i * 52, 0, 48, 30,
                                                    k_lv_txt[i], ZVP_UI_TONE_NEUTRAL,
                                                    on_beauty_fc_level_clicked, (void *)(intptr_t)i, NULL);
    }
    s_b.lbl_fc_tip = zvp_ui_make_label(s_b.grid_fc, k_fc_meta[0].tip,
                                       &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(s_b.lbl_fc_tip, 212, 4);
    lv_obj_set_width(s_b.lbl_fc_tip, 396);
    lv_obj_set_style_text_align(s_b.lbl_fc_tip, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(s_b.lbl_fc_tip, LV_LABEL_LONG_CLIP);

    for (uint32_t i = 0u; i < ZVP_FC_PARAM_COUNT; ++i) {
        int col = (int)(i & 1u);
        int row = (int)(i >> 1u);
        int cx = col * 310;
        int cy = 36 + row * 40;

        lv_obj_t *card = lv_obj_create(s_b.grid_fc);
        lv_obj_set_pos(card, cx, cy);
        lv_obj_set_size(card, 298, 36);
        lv_obj_set_style_bg_color(card, ZVP_COLOR_M1_CARD, 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(card, ZVP_COLOR_M1_BORDER, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_radius(card, 6, 0);
        lv_obj_set_style_pad_all(card, 0, 0);
        lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(card, on_beauty_fc_card_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        /* 单行横排：[4字名称 w=80] [滑块 w=138] [数值 w=60]，垂直全部居中不裁字 */
        lv_obj_t *nm = zvp_ui_make_label(card, k_fc_meta[i].name, &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_width(nm, 80);
        lv_obj_align(nm, LV_ALIGN_LEFT_MID, 8, 0);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_CLIP);

        lv_obj_t *sl = lv_slider_create(card);
        lv_obj_set_size(sl, 134, 8);
        lv_obj_align(sl, LV_ALIGN_LEFT_MID, 92, 0);
        lv_slider_set_range(sl, k_fc_meta[i].min_v, k_fc_meta[i].max_v);
        lv_obj_set_style_bg_color(sl, lv_color_hex(0x363E4D), LV_PART_MAIN);
        lv_obj_set_style_bg_color(sl, ZVP_COLOR_AMBER_BAR, LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(sl, lv_color_hex(0xFFFFFF), LV_PART_KNOB);
        lv_obj_set_style_border_color(sl, ZVP_COLOR_AMBER_BAR, LV_PART_KNOB);
        lv_obj_set_style_border_width(sl, 2, LV_PART_KNOB);
        lv_obj_set_style_pad_all(sl, 4, LV_PART_KNOB);
        lv_obj_add_event_cb(sl, on_beauty_fc_slider, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)i);
        lv_obj_add_event_cb(sl, on_beauty_fc_slider, LV_EVENT_RELEASED, (void *)(uintptr_t)i);

        lv_obj_t *vl = zvp_ui_make_label(card, "0", &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
        lv_obj_set_width(vl, 58);
        lv_obj_align(vl, LV_ALIGN_RIGHT_MID, -8, 0);
        lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_RIGHT, 0);

        s_b.fc_cells[i].card = card;
        s_b.fc_cells[i].slider = sl;
        s_b.fc_cells[i].lbl_val = vl;
    }

    /* 主体页签 1：拍后修图调参（无模板！y=144..422，自定义 6 项天蓝滑块大卡片，零滚动！） */
    s_b.grid_pr = lv_obj_create(parent);
    lv_obj_set_pos(s_b.grid_pr, 16, 144);
    lv_obj_set_size(s_b.grid_pr, 608, 278);
    lv_obj_set_style_bg_opa(s_b.grid_pr, 0, 0);
    lv_obj_set_style_border_width(s_b.grid_pr, 0, 0);
    lv_obj_set_style_pad_all(s_b.grid_pr, 0, 0);
    lv_obj_clear_flag(s_b.grid_pr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_b.grid_pr, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *pr_tip = zvp_ui_make_label(s_b.grid_pr,
                                         ZVP_TR("自定义 6 项滑条 · 调好后点「存预设」存至 P1-P4",
                                                "6 sliders · Tap Save to store in P1-P4",
                                                "6 sliders · Lưu vào P1-P4",
                                                "6項目スライダー · P1-P4 に保存",
                                                "6 แถบเลื่อน · บันทึกที่ P1-P4",
                                                "6 slider · Simpan ke P1-P4",
                                                "自訂 6 項滑條 · 調好後點「存預設」存至 P1-P4"),
                                         &zvp_font_zh18, ZVP_COLOR_SKY_ACCENT);
    lv_obj_set_pos(pr_tip, 2, 2);
    lv_obj_set_width(pr_tip, 604);
    lv_label_set_long_mode(pr_tip, LV_LABEL_LONG_CLIP);

    static const char *const k_pr_names[ZVP_PR_PARAM_COUNT] = { "磨皮", "美白", "肤色", "去油光", "大眼", "瘦脸" };
    static const int k_pr_min[ZVP_PR_PARAM_COUNT] = { 0, 0, -50, 0, 0, 0 };
    static const int k_pr_max[ZVP_PR_PARAM_COUNT] = { 100, 100, 50, 100, 100, 100 };

    for (uint32_t i = 0u; i < ZVP_PR_PARAM_COUNT; ++i) {
        int col = (int)(i & 1u);
        int row = (int)(i >> 1u);
        int cx = col * 310;
        int cy = 32 + row * 72;

        lv_obj_t *card = lv_obj_create(s_b.grid_pr);
        lv_obj_set_pos(card, cx, cy);
        lv_obj_set_size(card, 298, 64);
        lv_obj_set_style_bg_color(card, ZVP_COLOR_M1_CARD, 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(card, ZVP_COLOR_M1_BORDER, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_radius(card, 8, 0);
        lv_obj_set_style_pad_all(card, 0, 0);
        lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *nm = zvp_ui_make_label(card, k_pr_names[i], &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(nm, 12, 6);
        lv_obj_t *vl = zvp_ui_make_label(card, "0", &zvp_font_zh18, ZVP_COLOR_SKY_ACCENT);
        lv_obj_set_pos(vl, 232, 6);
        lv_obj_set_width(vl, 54);
        lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_RIGHT, 0);

        lv_obj_t *sl = lv_slider_create(card);
        lv_obj_set_pos(sl, 14, 42);
        lv_obj_set_size(sl, 270, 10);
        lv_slider_set_range(sl, k_pr_min[i], k_pr_max[i]);
        lv_obj_set_style_bg_color(sl, lv_color_hex(0x363E4D), LV_PART_MAIN);
        lv_obj_set_style_bg_color(sl, ZVP_COLOR_SKY_ACCENT, LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(sl, lv_color_hex(0xFFFFFF), LV_PART_KNOB);
        lv_obj_set_style_border_color(sl, ZVP_COLOR_SKY_ACCENT, LV_PART_KNOB);
        lv_obj_set_style_border_width(sl, 2, LV_PART_KNOB);
        lv_obj_set_style_pad_all(sl, 4, LV_PART_KNOB);
#if ZVP_NEED_IMG_CODEC
        lv_obj_add_event_cb(sl, on_beauty_pr_slider, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)i);
#endif
        s_b.pr_sliders[i] = sl;
        s_b.pr_vals[i] = vl;
    }

    s_b.lbl_pr_status = zvp_ui_make_label(s_b.grid_pr, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_b.lbl_pr_status, 2, 248);
    lv_obj_set_width(s_b.lbl_pr_status, 604);
    lv_label_set_long_mode(s_b.lbl_pr_status, LV_LABEL_LONG_CLIP);

    beauty_apply_tab();
}

void zvp_ui_beauty_subpage_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    (void)rt;
    if (!s_b.root || !s_b.btn_fc_sw) return;

    zvp_beauty_kknr_params_t kp;
    zvp_beauty_kknr_preset_store_t fstore;
    zvp_beauty_kknr_get_params(&kp);
    zvp_beauty_kknr_get_preset_store(&fstore);
    int klvl = beauty_detect_kknr_level(&kp);
    int fslot = (int)(fstore.active_slot % ZVP_BEAUTY_KKNR_PRESET_SLOTS);

    for (int i = 0; i < 4; ++i) {
        if (s_b.lbl_fc_slots[i]) {
            char ft[16];
            snprintf(ft, sizeof(ft), fstore.used[i] ? "F%d*" : "F%d", i + 1);
            zvp_ui_set_label_if_changed(s_b.lbl_fc_slots[i], ft);
        }
        if (s_b.btn_fc_slots[i]) {
            zvp_ui_set_mini_btn_tone(s_b.btn_fc_slots[i],
                                     (i == fslot) ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (s_b.btn_fc_levels[i]) {
            zvp_ui_set_mini_btn_tone(s_b.btn_fc_levels[i],
                                     (klvl == i) ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
        }
    }

    bool auto_on = false;
    int aslot = 0;
    char pr_stat[160] = "修图工作台: 未启用";
#if ZVP_NEED_IMG_CODEC
    zvp_pb_params_t pp;
    zvp_pb_status_t ps;
    zvp_pb_preset_store_t pstore;
    zvp_pb_get_params(&pp);
    zvp_pb_get_status(&ps);
    zvp_pb_get_preset_store(&pstore);
    auto_on = pp.auto_after;
    aslot = (int)(pstore.active_slot % ZVP_PB_PRESET_SLOTS);

    if (s_st.open && s_st.lbl_status) {
        if (ps.busy) {
            zvp_ui_set_label_if_changed(s_st.lbl_status, "保存高清副本中...");
        } else if (ps.last_out_name[0] && ps.state == ZVP_PB_DONE) {
            char sb[128];
            snprintf(sb, sizeof(sb), "已保存 %s", ps.last_out_name);
            zvp_ui_set_label_if_changed(s_st.lbl_status, sb);
        } else if (ps.state == ZVP_PB_ERROR) {
            zvp_ui_set_label_if_changed(s_st.lbl_status, ps.status_msg);
        }
    }

    for (int i = 0; i < 4; ++i) {
        if (s_b.lbl_pr_slots[i]) {
            char pt[16];
            snprintf(pt, sizeof(pt), pstore.used[i] ? "P%d*" : "P%d", i + 1);
            zvp_ui_set_label_if_changed(s_b.lbl_pr_slots[i], pt);
        }
        if (s_b.btn_pr_slots[i]) {
            zvp_ui_set_mini_btn_tone(s_b.btn_pr_slots[i],
                                     (i == aslot) ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
        }
    }

    int pvals[ZVP_PR_PARAM_COUNT] = {
        (int)pp.smooth, (int)pp.whiten, (int)pp.tone,
        (int)pp.deoil, (int)pp.big_eye, (int)pp.thin_face
    };
    for (int i = 0; i < (int)ZVP_PR_PARAM_COUNT; ++i) {
        if (s_b.pr_sliders[i] && !lv_obj_has_state(s_b.pr_sliders[i], LV_STATE_PRESSED)) {
            lv_slider_set_value(s_b.pr_sliders[i], pvals[i], LV_ANIM_OFF);
        }
        if (s_b.pr_vals[i] && (!s_b.pr_sliders[i] || !lv_obj_has_state(s_b.pr_sliders[i], LV_STATE_PRESSED))) {
            char vb[16];
            if (i == 2) snprintf(vb, sizeof(vb), "%+d", pvals[i]);
            else snprintf(vb, sizeof(vb), "%d", pvals[i]);
            zvp_ui_set_label_if_changed(s_b.pr_vals[i], vb);
        }
    }

    if (ps.busy) {
        snprintf(pr_stat, sizeof(pr_stat), "正在保存美颜副本，请稍候...");
    } else if (ps.last_out_name[0] && ps.state == ZVP_PB_DONE) {
        snprintf(pr_stat, sizeof(pr_stat), "最近保存: %s (%.2f秒) · 不覆盖原图",
                 ps.last_out_name, (double)ps.last_ms / 1000.0);
    } else if (ps.state == ZVP_PB_ERROR) {
        snprintf(pr_stat, sizeof(pr_stat), "提示: %s", ps.status_msg);
    } else {
        snprintf(pr_stat, sizeof(pr_stat), "另存至 ZVP/BEAUTY/ · 不覆盖原图 · 独立于 FC 美肤");
    }
#endif
    zvp_ui_set_label_if_changed(s_b.lbl_pr_status, pr_stat);

    zvp_ui_set_label_if_changed(s_b.lbl_fc_sw,
                                kp.enabled
                                    ? ZVP_TR("拍前·FC美肤: 开", "Pre FC Skin: ON", "FC: ON", "FC美肌: ON", "FC: เปิด", "FC: ON", "拍前·FC美膚: 開")
                                    : ZVP_TR("拍前·FC美肤: 关", "Pre FC Skin: OFF", "FC: OFF", "FC美肌: OFF", "FC: ปิด", "FC: OFF", "拍前·FC美膚: 關"));
    zvp_ui_set_mini_btn_tone(s_b.btn_fc_sw, kp.enabled ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);

    zvp_ui_set_label_if_changed(s_b.lbl_auto_sw,
                                auto_on
                                    ? ZVP_TR("拍后·自动修图: 开", "Post Auto: ON", "Auto: ON", "自動補正: ON", "อัตโนมัติ: เปิด", "Auto: ON", "拍後·自動修圖: 開")
                                    : ZVP_TR("拍后·自动修图: 关", "Post Auto: OFF", "Auto: OFF", "自動補正: OFF", "อัตโนมัติ: ปิด", "Auto: OFF", "拍後·自動修圖: 關"));
    zvp_ui_set_mini_btn_tone(s_b.btn_auto_sw, auto_on ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);

    zvp_ui_set_label_if_changed(s_b.lbl_studio,
                                ZVP_TR("修图工作台 >", "Studio >", "Studio >", "スタジオ >", "สตูดิโอ >", "Studio >", "修圖工作台 >"));
    zvp_ui_set_mini_btn_tone(s_b.btn_studio, ZVP_UI_TONE_GREEN);

    if (s_b.lbl_head_info) {
        char hb[80];
        if (kp.enabled && auto_on) {
            snprintf(hb, sizeof(hb), "FC:F%d · 修图:P%d", fslot + 1, aslot + 1);
        } else if (kp.enabled) {
            snprintf(hb, sizeof(hb), "FC:F%d · 修图:关", fslot + 1);
        } else if (auto_on) {
            snprintf(hb, sizeof(hb), "FC:关 · 修图:P%d", aslot + 1);
        } else {
            snprintf(hb, sizeof(hb), "FC:关 · 修图:关");
        }
        zvp_ui_set_label_if_changed(s_b.lbl_head_info, hb);
    }

    for (uint32_t i = 0u; i < ZVP_FC_PARAM_COUNT; ++i) {
        lv_obj_t *sl = s_b.fc_cells[i].slider;
        bool dragging = (sl && lv_obj_has_state(sl, LV_STATE_PRESSED));
        uint32_t fv = beauty_fc_get_field(&kp, i);
        if (sl && !dragging) {
            lv_slider_set_value(sl, (int)fv, LV_ANIM_OFF);
        }
        if (s_b.fc_cells[i].lbl_val && !dragging) {
            char vb[24];
            beauty_fc_fmt_val(i, fv, vb, sizeof(vb));
            zvp_ui_set_label_if_changed(s_b.fc_cells[i].lbl_val, vb);
        }
    }
}

lv_obj_t *zvp_ui_beauty_subpage_initial_focus(void)
{
    return s_b.btn_fc_sw ? s_b.btn_fc_sw : s_b.btn_back;
}

bool zvp_ui_beauty_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    if (!ui || !rt || !s_b.btn_fc_sw) return false;
#if ZVP_NEED_IMG_CODEC
    if (s_st.open) {
        if (act_mask & ZVP_ACT_CLOSE_MENU) {
            studio_close();
            zvp_ui_refresh(ui);
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
            if (s_st.photo_cnt > 1) studio_switch_photo(-1);
            else { studio_close(); zvp_ui_refresh(ui); }
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
            if (s_st.photo_cnt > 1) studio_switch_photo(1);
            return true;
        }
        if (act_mask & ZVP_ACT_NAV_ENTER) {
            on_studio_img_clicked(NULL);
            return true;
        }
        return true;
    }
#endif

    if (s_b.editing_idx >= 0 && s_b.editing_idx < (int)ZVP_FC_PARAM_COUNT) {
        int idx = s_b.editing_idx;
        if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_PREV)) {
            beauty_step_fc_param(rt, (uint32_t)idx, -1, "key_edit");
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_NEXT)) {
            beauty_step_fc_param(rt, (uint32_t)idx, 1, "key_edit");
            return true;
        }
        if (act_mask & ZVP_ACT_NAV_ENTER) {
            zvp_ui_set_row_editing(s_b.fc_cells[idx].card, false);
            s_b.editing_idx = -1;
            return true;
        }
        return true;
    }

    lv_obj_t *tops[4] = { s_b.btn_back, s_b.btn_fc_sw, s_b.btn_auto_sw, s_b.btn_studio };
    lv_obj_t *cur = ui->focused_obj;
    for (int i = 0; i < 4; ++i) {
        if (cur == tops[i]) {
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
                if (i > 0) zvp_ui_set_focus_obj(ui, tops[i - 1]);
                else if (s_b.on_exit) s_b.on_exit(ui);
            } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
                if (i < 3) zvp_ui_set_focus_obj(ui, tops[i + 1]);
            } else if (act_mask & ZVP_ACT_NAV_DOWN) {
                zvp_ui_set_focus_obj(ui, (s_b.active_tab == 0) ? s_b.btn_tab_fc : s_b.btn_tab_pr);
            } else if (act_mask & ZVP_ACT_NAV_ENTER) {
                if (i == 0 && s_b.on_exit) s_b.on_exit(ui);
                else if (i > 0) lv_obj_send_event(tops[i], LV_EVENT_CLICKED, NULL);
            }
            return true;
        }
    }

    lv_obj_t *tabs[2] = { s_b.btn_tab_fc, s_b.btn_tab_pr };
    for (int i = 0; i < 2; ++i) {
        if (cur == tabs[i]) {
            if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_b.btn_fc_sw);
            else if (act_mask & ZVP_ACT_NAV_LEFT) { if (i > 0) zvp_ui_set_focus_obj(ui, tabs[0]); else if (s_b.on_exit) s_b.on_exit(ui); }
            else if (act_mask & ZVP_ACT_NAV_RIGHT) { if (i == 0) zvp_ui_set_focus_obj(ui, tabs[1]); }
            else if (act_mask & ZVP_ACT_NAV_DOWN) {
                if (s_b.active_tab == 0) zvp_ui_set_focus_obj(ui, s_b.fc_cells[0].card);
            } else if (act_mask & ZVP_ACT_NAV_ENTER) {
                s_b.active_tab = i;
                beauty_apply_tab();
                zvp_ui_refresh(ui);
            }
            return true;
        }
    }

    if (s_b.active_tab == 0) {
        for (uint32_t i = 0u; i < ZVP_FC_PARAM_COUNT; ++i) {
            if (cur == s_b.fc_cells[i].card) {
                int col = (int)(i & 1u);
                int row = (int)(i >> 1u);
                if (act_mask & ZVP_ACT_NAV_UP) {
                    if (row > 0) zvp_ui_set_focus_obj(ui, s_b.fc_cells[i - 2u].card);
                    else zvp_ui_set_focus_obj(ui, s_b.btn_tab_fc);
                } else if (act_mask & ZVP_ACT_NAV_DOWN) {
                    if (row < 5) zvp_ui_set_focus_obj(ui, s_b.fc_cells[i + 2u].card);
                } else if (act_mask & ZVP_ACT_NAV_LEFT) {
                    if (col == 1) zvp_ui_set_focus_obj(ui, s_b.fc_cells[i - 1u].card);
                    else if (s_b.on_exit) s_b.on_exit(ui);
                } else if (act_mask & ZVP_ACT_NAV_RIGHT) {
                    if (col == 0) zvp_ui_set_focus_obj(ui, s_b.fc_cells[i + 1u].card);
                } else if (act_mask & ZVP_ACT_DIAL_PREV) {
                    if (i > 0u) zvp_ui_set_focus_obj(ui, s_b.fc_cells[i - 1u].card);
                } else if (act_mask & ZVP_ACT_DIAL_NEXT) {
                    if (i + 1u < ZVP_FC_PARAM_COUNT) zvp_ui_set_focus_obj(ui, s_b.fc_cells[i + 1u].card);
                } else if (act_mask & ZVP_ACT_NAV_ENTER) {
                    s_b.editing_idx = (int)i;
                    beauty_fc_set_tip(i);
                    zvp_ui_set_row_editing(s_b.fc_cells[i].card, true);
                }
                return true;
            }
        }
    }
    return true;
}

void zvp_ui_beauty_format_card_summary(char *buf, size_t cap, bool *out_active)
{
    if (!buf || cap == 0u) return;
    zvp_beauty_kknr_params_t kp;
    zvp_beauty_kknr_preset_store_t fstore;
    zvp_beauty_kknr_get_params(&kp);
    zvp_beauty_kknr_get_preset_store(&fstore);
    int fslot = (int)(fstore.active_slot % ZVP_BEAUTY_KKNR_PRESET_SLOTS);
    bool auto_on = false;
    int aslot = 0;
#if ZVP_NEED_IMG_CODEC
    zvp_pb_params_t pp;
    zvp_pb_preset_store_t pstore;
    zvp_pb_get_params(&pp);
    zvp_pb_get_preset_store(&pstore);
    auto_on = pp.auto_after;
    aslot = (int)(pstore.active_slot % ZVP_PB_PRESET_SLOTS);
#endif
    if (out_active) *out_active = (kp.enabled || auto_on);

    if (kp.enabled && auto_on) {
        snprintf(buf, cap, "FC:F%d\n拍后自动 P%d", fslot + 1, aslot + 1);
    } else if (kp.enabled) {
        snprintf(buf, cap, "FC美肤: F%d\n拍后自动: 关", fslot + 1);
    } else if (auto_on) {
        snprintf(buf, cap, "FC美肤: 关\n拍后自动 P%d", aslot + 1);
    } else {
        snprintf(buf, cap, "FC美肤 · 自动\n修图工作台");
    }
}

void zvp_ui_beauty_reset_state(void)
{
#if ZVP_NEED_IMG_CODEC
    studio_close();
#endif
    if (s_b.editing_idx >= 0 && s_b.fc_cells[s_b.editing_idx].card) {
        zvp_ui_set_row_editing(s_b.fc_cells[s_b.editing_idx].card, false);
    }
    s_b.editing_idx = -1;
}
