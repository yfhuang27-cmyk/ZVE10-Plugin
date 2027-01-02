#ifndef ZVP_UI_INTERNAL_H
#define ZVP_UI_INTERNAL_H

#include "zvp_runtime.h"
#include "zvp_i18n.h"
#if ZVP_FEAT_PB_FOCUS
#include "zvp_pb_focus.h"
#endif
#include "lvgl.h"

#define ZVP_UI_HAS_DISPLAY (ZVP_FEAT_COLOR_CAL || ZVP_FEAT_ASPECT || ZVP_FEAT_POSE_GUIDE || ZVP_FEAT_PALETTE || ZVP_FEAT_PB_FOCUS)
#define ZVP_UI_HAS_IMAGING (ZVP_FEAT_HIRES || ZVP_FEAT_SAFETY_SHUTTER || ZVP_FEAT_BEAUTY_PROBE || ZVP_FEAT_VIDEO_META || ZVP_FEAT_FILTER_LOG || ZVP_FEAT_REC_LOCK || ZVP_ENABLE_RAW14_PATCH || ZVP_ENABLE_AWB_PATCH)
#define ZVP_UI_HAS_TOOLS   (ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET || ZVP_FEAT_DOUBLE_EXP || ZVP_FEAT_SOUND || ZVP_FEAT_FILE_SHARE || ZVP_FEAT_LIVE_PHOTO || ZVP_FEAT_RACK_FOCUS)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 已编译外置粗体字库与图标集（禁止新增超出字库字符集的不常见符号）
 * ========================================================================== */
extern const lv_font_t zvp_font_zh18;
extern const lv_font_t zvp_font_zh20;
extern const lv_font_t zvp_font_zh24;
extern const lv_font_t zvp_font_lut_icons;
extern const lv_font_t zvp_font_lut_top_icons;

/* ============================================================================
 * B1 / M1 RGBA4444 安全色板 Token（全部分量严格 0x11 步进，零阴影）
 * 冰蓝玫瑰 × 曜石毛玻璃主题（与 v39a_rose_iceblue 闪光灯皮肤统一视觉）
 * ========================================================================== */
#define ZVP_COLOR_BG_BLACK        lv_color_hex(0x000000)
#define ZVP_COLOR_WHITE           lv_color_hex(0xFFFFFF)
#define ZVP_COLOR_TEXT_MAIN       lv_color_hex(0xFFFFFF)
#define ZVP_COLOR_TEXT_SUB        lv_color_hex(0xBBCCDD)
#define ZVP_COLOR_TEXT_SUB_B1     lv_color_hex(0xDDEEFF)
#define ZVP_COLOR_TEXT_DIS        lv_color_hex(0x8899AA)
#define ZVP_COLOR_FOCUS_AMBER     lv_color_hex(0x66CCFF)
#define ZVP_COLOR_EDIT_GREEN      lv_color_hex(0x55EEBB)
#define ZVP_COLOR_DANGER_RED      lv_color_hex(0xFF6677)

#define ZVP_COLOR_M1_CANVAS       lv_color_hex(0x000000)
#define ZVP_COLOR_M1_CARD         lv_color_hex(0x000000)
#define ZVP_COLOR_M1_CARD_ACT     lv_color_hex(0x001122)
#define ZVP_COLOR_M1_BORDER       lv_color_hex(0x334455)
#define ZVP_COLOR_M1_DIVIDER      lv_color_hex(0x223344)
#define ZVP_COLOR_M1_BTN_BG       lv_color_hex(0x112233)
#define ZVP_COLOR_M1_BTN_BD       lv_color_hex(0x445566)

#define ZVP_COLOR_TONE_AMBER_BG   lv_color_hex(0x002233)
#define ZVP_COLOR_TONE_GREEN_BG   lv_color_hex(0x002222)
#define ZVP_COLOR_TONE_RED_BG     lv_color_hex(0x331111)

#define ZVP_COLOR_PANEL_BG        lv_color_hex(0x000000)
#define ZVP_COLOR_BTN_BG          lv_color_hex(0x112233)
#define ZVP_COLOR_BTN_PRESS       lv_color_hex(0x223344)
#define ZVP_COLOR_BORDER_SUBTLE   lv_color_hex(0x334455)
#define ZVP_COLOR_FOCUS_BORDER    ZVP_COLOR_FOCUS_AMBER
#define ZVP_COLOR_FOCUS_TEXT      ZVP_COLOR_WHITE

#define ZVP_UI_OPA_M1_CANVAS      238u
#define ZVP_UI_OPA_B1_LIGHT       68u
#define ZVP_UI_OPA_B1_DEEP        119u
#define ZVP_UI_OPA_B1_ACT_TINT    34u
#define ZVP_UI_OPA_B1_DIVIDER     68u

/* 供独立抽屉等既有 B1 模块使用的兼容透明度常量 */
#define ZVP_OPA_PANEL_BG          122
#define ZVP_OPA_CARD_BG           86
#define ZVP_OPA_BTN_ACTIVE        88
#define ZVP_OPA_BTN_IDLE          36
#define ZVP_OPA_BORDER_NORM       110
#define ZVP_OPA_BORDER_FOCUS      255
#define ZVP_OPA_HUD_LIGHT         68
#define ZVP_OPA_HUD_DOCK          119
#define ZVP_OPA_ITEM_ACTIVE       34
#define ZVP_OPA_DIVIDER           68

typedef enum {
    ZVP_UI_TONE_NEUTRAL = 0,
    ZVP_UI_TONE_AMBER,
    ZVP_UI_TONE_GREEN,
    ZVP_UI_TONE_RED
} zvp_ui_tone_t;

/* ============================================================================
 * 物理滚轮横向刻度尺共用组件
 * ========================================================================== */
#define ZVP_UI_RULER_MAX_TICKS    25
#define ZVP_UI_RULER_PEEK_DX      6

typedef void (*zvp_ui_ruler_step_cb_t)(int32_t delta, void *user_data);
typedef void (*zvp_ui_ruler_peek_cb_t)(bool peeking, void *user_data);

typedef struct zvp_ui_ruler {
    lv_obj_t *track;
    lv_obj_t *ticks[ZVP_UI_RULER_MAX_TICKS];
    lv_obj_t *zero_dot;
    lv_obj_t *center_ptr;
    int32_t   track_w;
    int32_t   center_x;
    int32_t   step_px;
    int32_t   tick_count;
    bool      dragging;
    bool      peeking;
    int32_t   start_x;
    int32_t   last_x;
    int32_t   accum_px;
    zvp_ui_ruler_step_cb_t on_step;
    zvp_ui_ruler_peek_cb_t on_peek;
    void     *user_data;
    bool      cache_valid;
    int32_t   cache_cur;
    int32_t   cache_def;
    int32_t   cache_min;
    int32_t   cache_max;
} zvp_ui_ruler_t;

void zvp_ui_ruler_init(zvp_ui_ruler_t *r, lv_obj_t *parent,
                       int32_t x, int32_t y, int32_t w, int32_t h,
                       int32_t step_px,
                       zvp_ui_ruler_step_cb_t on_step,
                       zvp_ui_ruler_peek_cb_t on_peek,
                       void *user_data);
void zvp_ui_ruler_update(zvp_ui_ruler_t *r,
                         int32_t cur_val, int32_t def_val,
                         int32_t min_val, int32_t max_val);

/* ============================================================================
 * M1 / B1 基础控件与状态样式辅助
 * ========================================================================== */
void zvp_ui_apply_focus_ring(lv_obj_t *obj);
void zvp_ui_style_frameless_item(lv_obj_t *obj);
void zvp_ui_style_mono_btn(lv_obj_t *obj);
void zvp_ui_style_mono_panel(lv_obj_t *obj, lv_opa_t bg_opa);

bool zvp_ui_has_menu_wallpaper(void);
void zvp_ui_style_m1_card(lv_obj_t *card, bool active);
void zvp_ui_set_m1_card_active(lv_obj_t *card, bool active);
void zvp_ui_style_m1_row(lv_obj_t *row);
void zvp_ui_set_row_editing(lv_obj_t *row, bool editing);
void zvp_ui_style_m1_mini_btn(lv_obj_t *btn, zvp_ui_tone_t tone);
void zvp_ui_set_mini_btn_tone(lv_obj_t *btn, zvp_ui_tone_t tone);
void zvp_ui_style_scrollbar_3px(lv_obj_t *list);

lv_obj_t *zvp_ui_make_label(lv_obj_t *parent, const char *txt,
                            const lv_font_t *font, lv_color_t col);
lv_obj_t *zvp_ui_make_panel(lv_obj_t *parent, int32_t x, int32_t y,
                            int32_t w, int32_t h, lv_opa_t bg_opa);
lv_obj_t *zvp_ui_make_divider(lv_obj_t *parent, int32_t x, int32_t y,
                              int32_t w, int32_t h, lv_opa_t opa);
lv_obj_t *zvp_ui_make_m1_badge(lv_obj_t *parent, lv_obj_t **out_lbl);
void      zvp_ui_set_m1_badge(lv_obj_t *badge, lv_obj_t *lbl,
                              const char *txt, zvp_ui_tone_t tone);

lv_obj_t *zvp_ui_make_m1_subhead(lv_obj_t *parent, const char *title,
                                 lv_event_cb_t on_back, void *ud,
                                 lv_obj_t **out_back_btn,
                                 lv_obj_t **out_right_lbl);

typedef struct zvp_ui_pm_row {
    lv_obj_t *row;
    lv_obj_t *lbl_title;
    lv_obj_t *lbl_val;
    lv_obj_t *btn_minus;
    lv_obj_t *btn_plus;
} zvp_ui_pm_row_t;

void zvp_ui_make_m1_pm_row(lv_obj_t *parent, const char *title,
                           lv_event_cb_t on_minus, lv_event_cb_t on_plus,
                           void *ud, zvp_ui_pm_row_t *out_row);

void zvp_ui_set_label_if_changed(lv_obj_t *lbl, const char *txt);
void zvp_ui_set_hidden_if_changed(lv_obj_t *obj, bool hidden);
void zvp_ui_set_state_if_changed(lv_obj_t *obj, lv_state_t state, bool on);
void zvp_ui_set_text_color_if_changed(lv_obj_t *obj, lv_color_t col);
void zvp_ui_set_bg_color_if_changed(lv_obj_t *obj, lv_color_t col);
void zvp_ui_set_bg_opa_if_changed(lv_obj_t *obj, lv_opa_t opa);
void zvp_ui_set_border_color_if_changed(lv_obj_t *obj, lv_color_t col);
void zvp_ui_set_pos_if_changed(lv_obj_t *obj, int32_t x, int32_t y);
void zvp_ui_set_size_if_changed(lv_obj_t *obj, int32_t w, int32_t h);
void zvp_ui_set_badge_checked(lv_obj_t *btn, lv_obj_t *lbl,
                              bool checked, const char *opt_txt);
void zvp_ui_set_focus_obj(zvp_ui_t *ui, lv_obj_t *target);
void zvp_ui_format_safety_frac(uint32_t numer, uint32_t denom, char *buf, size_t cap);

/* ============================================================================
 * Shell 壳体与子页/工作台调度接口
 * ========================================================================== */
void zvp_ui_shell_set_submode(zvp_ui_t *ui, bool in_subpage);
void zvp_ui_set_workbench_active(zvp_ui_t *ui, bool active);
void zvp_ui_shell_focus_active_tab(zvp_ui_t *ui);
bool zvp_ui_shell_is_submode(const zvp_ui_t *ui);

typedef struct zvp_ui_page_ops {
    void (*build)(zvp_ui_t *ui, lv_obj_t *page);
    void (*build_layers)(zvp_ui_t *ui, lv_obj_t *scr);
    void (*refresh)(zvp_ui_t *ui, const zvp_runtime_t *rt);
    void (*sync_overlay)(zvp_ui_t *ui, const zvp_runtime_t *rt);
    lv_obj_t *(*get_initial_focus)(void);
    bool (*on_key)(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
    bool (*handle_modal_key)(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
    void (*on_leave)(zvp_ui_t *ui, zvp_runtime_t *rt);
    void (*reset_state)(void);
} zvp_ui_page_ops_t;

/* M1 五大一级分类页面虚拟表（空页在编译期按需剥离） */
#if ZVP_UI_HAS_DISPLAY
extern const zvp_ui_page_ops_t g_zvp_ui_page_display;
#endif
#if ZVP_UI_HAS_IMAGING
extern const zvp_ui_page_ops_t g_zvp_ui_page_imaging;
#endif
#if ZVP_UI_HAS_TOOLS
extern const zvp_ui_page_ops_t g_zvp_ui_page_tools;
#endif
extern const zvp_ui_page_ops_t g_zvp_ui_page_control;
extern const zvp_ui_page_ops_t g_zvp_ui_page_system;

/* 按键与 Fn 组合键二级子页（挂载在「操控」页内） */
typedef enum {
    ZVP_KM_MODE_KEYS = 0,
    ZVP_KM_MODE_COMBO = 1,
} zvp_km_mode_t;

void zvp_ui_keymap_subpage_build(zvp_ui_t *ui, lv_obj_t *parent,
                                 void (*on_exit)(zvp_ui_t *ui, zvp_km_mode_t mode));
void zvp_ui_keymap_subpage_open(zvp_ui_t *ui, zvp_km_mode_t mode);
void zvp_ui_keymap_subpage_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
bool zvp_ui_keymap_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
void zvp_ui_keymap_subpage_hide(void);
void zvp_ui_keymap_subpage_reset(void);
void zvp_ui_keymap_toggle_combos(zvp_runtime_t *rt);
void zvp_ui_keymap_format_summaries(const zvp_runtime_t *rt,
                                    char *keys_line1, size_t keys_line1_cap,
                                    char *keys_line2, size_t keys_line2_cap,
                                    char *combo_line, size_t combo_line_cap,
                                    bool *out_combo_en);

/* 二级子页与透明工作台接口 */
#if ZVP_FEAT_BEAUTY_PROBE
void      zvp_ui_beauty_subpage_build(zvp_ui_t *ui, lv_obj_t *parent,
                                     void (*on_exit)(zvp_ui_t *ui));
void      zvp_ui_beauty_subpage_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
lv_obj_t *zvp_ui_beauty_subpage_initial_focus(void);
bool      zvp_ui_beauty_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
void      zvp_ui_beauty_format_card_summary(char *buf, size_t cap, bool *out_active);
void      zvp_ui_beauty_reset_state(void);
#endif

#if ZVP_FEAT_SAFETY_SHUTTER
void      zvp_ui_safety_subpage_build(zvp_ui_t *ui, lv_obj_t *parent,
                                      void (*on_exit)(zvp_ui_t *ui));
void      zvp_ui_safety_subpage_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
lv_obj_t *zvp_ui_safety_subpage_initial_focus(void);
bool      zvp_ui_safety_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
void      zvp_ui_safety_format_summary(const zvp_runtime_t *rt, char *buf, size_t cap,
                                       bool *out_active);
void      zvp_ui_safety_reset_state(void);
void      zvp_ui_safety_toast_build(zvp_ui_t *ui, lv_obj_t *scr);
void      zvp_ui_safety_toast_hide(void);
#endif

#if ZVP_FEAT_ASPECT
void      zvp_ui_aspect_workbench_build(zvp_ui_t *ui, lv_obj_t *scr,
                                        void (*on_exit)(zvp_ui_t *ui));
void      zvp_ui_aspect_workbench_show(zvp_ui_t *ui, const zvp_runtime_t *rt, bool show);
void      zvp_ui_aspect_workbench_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
lv_obj_t *zvp_ui_aspect_workbench_initial_focus(void);
bool      zvp_ui_aspect_workbench_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
void      zvp_ui_aspect_format_summary(const zvp_runtime_t *rt, char *buf, size_t cap,
                                       bool *out_active);
void      zvp_ui_aspect_sync_overlay(zvp_ui_t *ui, const zvp_runtime_t *rt);
void      zvp_ui_aspect_workbench_reset_state(void);
#endif

#if ZVP_FEAT_FOCUS_BRACKET
void      zvp_ui_fb_subpage_build(zvp_ui_t *ui, lv_obj_t *parent,
                                  void (*on_exit)(zvp_ui_t *ui));
void      zvp_ui_fb_subpage_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
lv_obj_t *zvp_ui_fb_subpage_initial_focus(void);
bool      zvp_ui_fb_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
void      zvp_ui_fb_hud_build(zvp_ui_t *ui, lv_obj_t *scr);
void      zvp_ui_fb_hud_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
void      zvp_ui_fb_hud_sync(zvp_ui_t *ui, bool show_hud);
bool      zvp_ui_fb_hud_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
void      zvp_ui_fb_format_summary(const zvp_runtime_t *rt, char *buf, size_t cap,
                                     bool *out_active);
void      zvp_ui_fb_reset_state(void);
#endif

#if ZVP_FEAT_FILM_BRACKET
void      zvp_ui_fbrk_subpage_build(zvp_ui_t *ui, lv_obj_t *parent,
                                    void (*on_exit)(zvp_ui_t *ui));
void      zvp_ui_fbrk_subpage_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
lv_obj_t *zvp_ui_fbrk_subpage_initial_focus(void);
bool      zvp_ui_fbrk_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
void      zvp_ui_fbrk_hud_build(zvp_ui_t *ui, lv_obj_t *scr);
void      zvp_ui_fbrk_hud_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
void      zvp_ui_fbrk_hud_sync(zvp_ui_t *ui, bool show_hud);
bool      zvp_ui_fbrk_hud_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
void      zvp_ui_fbrk_format_summary(const zvp_runtime_t *rt, char *buf, size_t cap,
                                     bool *out_active);
void      zvp_ui_fbrk_toggle_arm(zvp_runtime_t *rt, const char *src);
void      zvp_ui_fbrk_reset_state(void);
#endif

#if ZVP_FEAT_LIVE_PHOTO
int zvp_hw_list_live_jpgs(char (*out_paths)[ZVP_DEXP_PATH_MAX], int max_cnt);
#endif
#if ZVP_FEAT_DOUBLE_EXP
void      zvp_ui_dexp_subpage_build(zvp_ui_t *ui, lv_obj_t *parent,
                                    void (*on_exit)(zvp_ui_t *ui));
void      zvp_ui_dexp_subpage_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
lv_obj_t *zvp_ui_dexp_subpage_initial_focus(void);
bool      zvp_ui_dexp_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
void      zvp_ui_dexp_hud_build(zvp_ui_t *ui, lv_obj_t *scr);
void      zvp_ui_dexp_hud_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
void      zvp_ui_dexp_hud_sync(zvp_ui_t *ui, bool show_hud);
bool      zvp_ui_dexp_hud_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
void      zvp_ui_dexp_ghost_build(zvp_ui_t *ui, lv_obj_t *scr);
void      zvp_ui_dexp_ghost_detach(void);
void      zvp_ui_dexp_ghost_sync(zvp_ui_t *ui, bool show_ghost);
void      zvp_ui_dexp_format_summary(const zvp_runtime_t *rt, char *buf, size_t cap,
                                     bool *out_active);
void      zvp_ui_dexp_toggle_arm(zvp_runtime_t *rt, const char *src);
void      zvp_ui_dexp_reset_state(void);
#endif

#if ZVP_FEAT_POSE_GUIDE
void      zvp_ui_pose_overlay_build(zvp_ui_t *ui, lv_obj_t *scr);
void      zvp_ui_pose_subpage_build(zvp_ui_t *ui, lv_obj_t *page,
                                    void (*on_back)(zvp_ui_t *ui));
void      zvp_ui_pose_subpage_show(zvp_ui_t *ui, zvp_runtime_t *rt, bool show);
void      zvp_ui_pose_subpage_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
bool      zvp_ui_pose_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
lv_obj_t *zvp_ui_pose_subpage_initial_focus(void);
void      zvp_ui_pose_bars_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
void      zvp_ui_pose_toggle(zvp_ui_t *ui, zvp_runtime_t *rt, const char *src);
bool      zvp_ui_pose_overlay_should_show(const zvp_ui_t *ui, const zvp_runtime_t *rt);
bool      zvp_ui_pose_picker_is_open(bool show_pose);
void      zvp_ui_pose_overlay_detach(void);
void      zvp_ui_pose_sync_overlay(zvp_ui_t *ui, const zvp_runtime_t *rt);
void      zvp_ui_pose_format_summary(const zvp_runtime_t *rt, char *buf, size_t cap,
                                     bool *out_active);
void      zvp_ui_pose_reset_state(void);
#endif

/* ============================================================================
 * 独立全屏/常驻浮窗接口
 * ========================================================================== */
#if ZVP_FEAT_SOUND
void zvp_ui_overlay_mini_build(zvp_ui_t *ui, lv_obj_t *scr);
void zvp_ui_overlay_mini_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
void zvp_ui_overlay_mini_sync(zvp_ui_t *ui, bool show_mini);
#endif

#if ZVP_FEAT_PALETTE
void zvp_ui_overlay_palette_build(zvp_ui_t *ui, lv_obj_t *scr);
void zvp_ui_overlay_palette_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
void zvp_ui_overlay_palette_sync(zvp_ui_t *ui, bool show_pal, bool show_pal_picker);
void zvp_ui_overlay_palette_reset_state(void);
bool zvp_ui_overlay_palette_picker_open(bool show_pal);
#endif

#if ZVP_FEAT_LUT
void zvp_ui_overlay_lut_drawer_build(zvp_ui_t *ui, lv_obj_t *scr);
void zvp_ui_overlay_lut_drawer_refresh(zvp_ui_t *ui, zvp_runtime_t *rt);
void zvp_ui_overlay_lut_drawer_sync(zvp_ui_t *ui, zvp_runtime_t *rt, bool open);
bool zvp_ui_overlay_lut_drawer_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
void zvp_ui_overlay_lut_drawer_reset_state(void);
void zvp_ui_lut_trigger_preview_slot(zvp_runtime_t *rt, uint32_t sel,
                                     bool flush_now, const char *src);
#endif

#if ZVP_FEAT_PB_FOCUS
void zvp_ui_overlay_pb_focus_build(zvp_ui_t *ui, lv_obj_t *scr);
void zvp_ui_overlay_pb_focus_sync(zvp_ui_t *ui, bool show, int x, int y, int w, int h);
#endif

#if ZVP_FEAT_ZOOM_LEVER
void zvp_ui_rack_fmt_dist(int32_t fd, bool valid, char *buf, size_t cap);
#endif
#if ZVP_FEAT_RACK_FOCUS
void zvp_ui_overlay_rack_build(zvp_ui_t *ui, lv_obj_t *scr);
void zvp_ui_overlay_rack_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
void zvp_ui_overlay_rack_sync(zvp_ui_t *ui, bool show_rack);
#endif

/* 右上角温度浮窗（机身/电池）及左下角滤镜名浮窗，极简无边框按需重绘 */
void zvp_ui_overlay_status_build(zvp_ui_t *ui, lv_obj_t *scr);
void zvp_ui_overlay_status_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
void zvp_ui_overlay_status_sync(zvp_ui_t *ui, bool show, const zvp_runtime_t *rt);
#if ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
void zvp_ui_overlay_lut_badge_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
void zvp_ui_overlay_lut_badge_sync(zvp_ui_t *ui, bool show, const zvp_runtime_t *rt);
void zvp_ui_overlay_lut_badge_poll_pos(void);
#endif

#if ZVP_FEAT_SOUND
void zvp_ui_sound_trigger_step(int delta, const char *src);
void zvp_ui_sound_trigger_play(const char *src);
#endif

#if ZVP_FEAT_FILE_SHARE
void      zvp_ui_share_subpage_build(zvp_ui_t *ui, lv_obj_t *page,
                                     void (*on_back)(zvp_ui_t *ui));
void      zvp_ui_share_subpage_show(zvp_ui_t *ui, zvp_runtime_t *rt, bool show);
void      zvp_ui_share_subpage_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
bool      zvp_ui_share_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask);
bool      zvp_ui_share_subpage_is_open(void);
lv_obj_t *zvp_ui_share_subpage_initial_focus(void);
void      zvp_ui_share_reset_state(void);
void      zvp_ui_open_share_page(zvp_ui_t *ui, zvp_runtime_t *rt);
#endif

#ifdef __cplusplus
}
#endif

#endif /* ZVP_UI_INTERNAL_H */
