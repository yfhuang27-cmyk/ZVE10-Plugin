#ifndef ZVP_RUNTIME_H
#define ZVP_RUNTIME_H

#include "zvp_core.h"
#include "zvp_abi.h"
#if ZVP_FEAT_SOUND || ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET
#include "zvp_sound.h"
#endif
#if ZVP_FEAT_ASPECT
#include "zvp_aspect.h"
#endif
#if ZVP_FEAT_HIRES
#include "zvp_hires.h"
#include "zvp_opengate.h"
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
#include "zvp_safety_shutter.h"
#endif
#if ZVP_FEAT_FOCUS_BRACKET
#include "zvp_focus_bracket.h"
#endif
#if ZVP_FEAT_FILM_BRACKET
#include "zvp_film_bracket.h"
#endif
#if ZVP_NEED_IMG_CODEC
#include "zvp_double_exp.h"
#endif
#if ZVP_FEAT_POSE_GUIDE
#include "zvp_pose.h"
#endif
#if ZVP_FEAT_LUT
#include "zvp_lut.h"
#endif
#if ZVP_FEAT_COLOR_CAL
#include "zvp_color_cal.h"
#endif
#if ZVP_FEAT_PALETTE
#include "zvp_palette.h"
#endif
#if ZVP_FEAT_VIDEO_META
#include "zvp_video_meta.h"
#endif
#if ZVP_FEAT_LIVE_PHOTO
#include "zvp_live_photo.h"
#endif
#if ZVP_FEAT_FILTER_LOG
#include "zvp_filter_log.h"
#endif
#if ZVP_ENABLE_RAW14_PATCH
#include "zvp_raw14_patch.h"
#endif
#if ZVP_ENABLE_AWB_PATCH
#include "zvp_awb_patch.h"
#endif
#if ZVP_FEAT_REC_LOCK
#include "zvp_rec_lock.h"
#endif
#if ZVP_FEAT_FILE_SHARE
#include "zvp_share.h"
#endif
#if ZVP_FEAT_NATIVE_TOUCH
#include "zvp_menu_touch.h"
#endif
#if ZVP_FEAT_ZOOM_LEVER
#include "zvp_mode_dial_driver.h"
#include "zvp_mode_dial_view.h"
#endif
#if ZVP_FEAT_CRAW
#include "zvp_craw.h"
#include "zvp_usb_rec.h"
#include "zvp_usb_host_probe.h"
#endif
#if ZVP_FEAT_WIFI_SHELL
#include "zvp_wifi_shell.h"
#endif
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Sony 原生画布桥接状态 (zvp_native_bridge.c)
 * ========================================================================== */
typedef struct zvp_native_bridge {
    bool symbols_resolved;
    bool ticker_ready;
    bool ticker_failed;
    bool canvas_ready;
    bool canvas_failed;
    uint32_t anim_ticks;

    void *lib_obj;
    void *ticker_layer;
    void *ticker_widget;
    uint32_t ticker_layer_id;

    void *layer_obj;
    void *canvas_widget; /* 分配 0x400 字节的 GEN_CacheInsImg 实例 */
    void *bmp_obj;       /* grm::bmp::BitmapImpl* */
    void *gfx_img;       /* libra::ImageData::sys_getImageData() 缓存，避免每帧查表 */
    void *widget_system; /* ux::wgtsys::WidgetSystem* */
    uint32_t layer_id;
    uint32_t res_id;
    uint32_t ws_orig_step;
    uint64_t ws_orig_interval_us;
    uint32_t ws_fast_reapply_cnt;
    bool ws_timing_valid;
    bool ws_fast_active;

    /* 克隆的 vtable（含前 2 个 RTTI/offset-to-top 负偏移槽）用于挂接常驻 ticker Widget::onAnimate */
    uintptr_t cloned_vtable[66];
    int on_animate_slot;
    void (*orig_on_animate)(void *self);
} zvp_native_bridge_t;

int zvp_bridge_init_platform(zvp_wifi5g_platform_ops_t *out_wifi_ops,
                             zvp_gate_ops_t *out_gate_ops);
#if ZVP_FEAT_HIRES
int zvp_bridge_init_hires_ops(zvp_hires_platform_ops_t *out_ops);
int zvp_bridge_sync_movie_rec_preset(zvp_movie_spec_t spec);
int zvp_bridge_restore_movie_rec_snapshot(void);
/* 开机自愈：存在未还原的持久化录像 Backup 快照时立即回滚。返回 1=已回滚, 0=无需处理, <0=失败 */
int zvp_bridge_movie_rec_recover_boot(void);
/* 巡检当前机身原厂录像规格是否与已启用的 hires/OpenGate 不兼容：1=明确不兼容，0=兼容或无法判断 */
int zvp_bridge_movie_spec_incompatible(uint8_t hires_mode, uint8_t og_mode);
/* 用户手动改回原厂 4K/HD 后紧急退出 OpenGate 时丢弃旧快照，避免下次开机把用户选择还原掉 */
void zvp_bridge_drop_movie_rec_snapshot(void);
int zvp_bridge_init_opengate_ops(zvp_opengate_platform_ops_t *out_ops);
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
int zvp_bridge_init_safety_ops(zvp_safety_platform_ops_t *out_ops);
#endif
#if ZVP_FEAT_FOCUS_BRACKET
int zvp_bridge_init_fb_ops(zvp_fb_platform_ops_t *out_ops);
#endif
#if ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_ZOOM_LEVER
bool zvp_bridge_read_lens_focus_state(uint32_t *out_focal_x10,
                                      bool *out_has_electronic_lens,
                                      bool *out_focus_mode_valid,
                                      int32_t *out_focus_mode,
                                      bool *out_focus_dist_valid,
                                      int32_t *out_focus_dist,
                                      bool *out_mf_bar_valid,
                                      int32_t *out_mf_bar_val);
int zvp_bridge_focus_drive_step(bool near_to_far, int drive_speed, int *out_native_rc);
#endif
#if ZVP_FEAT_ZOOM_LEVER
typedef struct zvp_runtime zvp_runtime_t;
void zvp_rack_set_point(zvp_runtime_t *rt, bool is_b);
void zvp_rack_trigger_pull(zvp_runtime_t *rt, uint8_t target);
void zvp_rack_stop(zvp_runtime_t *rt, uint8_t reason_state);
void zvp_rack_cycle_speed(zvp_runtime_t *rt);
#endif
#if ZVP_FEAT_FILM_BRACKET
int zvp_bridge_init_fbracket_ops(zvp_fbrk_platform_ops_t *out_ops);
#endif
#if ZVP_FEAT_DOUBLE_EXP
int zvp_bridge_init_dexp_ops(zvp_dexp_platform_ops_t *out_ops);
#endif
#if ZVP_FEAT_POSE_GUIDE
int zvp_bridge_init_pose_ops(zvp_pose_platform_ops_t *out_ops);
#endif
#if ZVP_FEAT_LUT
int zvp_bridge_init_lut_ops(zvp_lut_platform_ops_t *out_lut_ops);
#endif
#if ZVP_FEAT_COLOR_CAL
int zvp_bridge_init_color_cal_ops(zvp_color_cal_platform_ops_t *out_ops);
#endif
#if ZVP_FEAT_FILTER_LOG
int zvp_bridge_init_filter_log_ops(zvp_filter_log_ops_t *out_ops);
#endif
#if ZVP_FEAT_REC_LOCK
int zvp_bridge_init_rec_lock_ops(zvp_rec_lock_ops_t *out_ops);
#endif
#if ZVP_FEAT_NATIVE_TOUCH
int zvp_bridge_init_menu_touch_ops(zvp_menu_touch_ops_t *out_ops);
#endif
#if ZVP_FEAT_CRAW
int zvp_bridge_init_craw_ops(zvp_craw_platform_ops_t *out_craw_ops);
#endif
int zvp_bridge_read_sd_file(const char *path, void *buf, size_t cap, size_t *out_len);

/* 虚拟模式拨盘：原厂曝光模式 getter/setter 与拍摄待机状态（仅 UI 主线程调用）。
 * 实现位于 src/zvp_native_bridge.c（经 hal_sony_model / hal_phys 调用原厂符号）。 */
typedef struct zvp_shoot_state {
    bool valid;        /* 关键状态符号均已解析 */
    bool camera_menu;  /* 原厂 MENU / Fn / Quick Navi */
    bool playback;
    bool movie_mode;
    bool recording;
} zvp_shoot_state_t;

bool zvp_bridge_exp_mode_available(void);
bool zvp_bridge_center_replay_available(void);
void zvp_bridge_replay_center_press(void);
bool zvp_bridge_exp_mode_read(int32_t *out_raw);
bool zvp_bridge_exp_mode_apply(int32_t raw);
/* 照片 P/A/S/M：经原厂 Shoot Mode 提交对齐 0x010708bf 与照片视图。0 已一致，1 已提交，-1 不可用 */
int zvp_bridge_shoot_pasm_commit(uint8_t category, int32_t raw);
/* 照片 Intelligent Auto：原厂提交可用；当前是否 iAuto（照片类别且 0x010708bf 为 1）；
 * 经原厂提交菜单项 0xc 进入 iAuto（0 已是，1 已提交，-1 不可用） */
bool zvp_bridge_shoot_auto_available(void);
bool zvp_bridge_shoot_iauto_read(uint8_t category, bool *out_iauto);
int zvp_bridge_shoot_auto_commit(uint8_t category);
bool zvp_bridge_shoot_category_read(uint8_t *out_category);
/* 写入原厂拍摄类别备份 0x01071D27 (0=拍照 / 1=录像 / 2=S&Q)，用于模式键跳过 S&Q */
int zvp_bridge_write_shoot_category(uint8_t raw_category);
bool zvp_bridge_picture_profile_read(int *out_pp);
bool zvp_bridge_picture_profile_apply(int pp);
/* 按功能 ID 读取 PP 子项（影像元数据 sidecar 用）。 */
bool zvp_bridge_pp_value_read(int func_id, int *out_value);

/* 原厂 WB 状态。shift_ab/shift_gm 为 1/1000 步，范围 -1000..+1000。 */
typedef struct zvp_wb_state {
    bool valid;
    int  mode;       /* WRAPPER_WHITE_BALANCE，1=自动 .. 15=自定义3，17=unknown */
    int  kelvin;     /* 实际色温 K 值；AWB 等模式下为 0 */
    int  shift_ab;   /* A-B 轴：-1000 .. 0 .. +1000（端点字母方向未标定） */
    int  shift_gm;   /* G-M 轴：-1000 .. 0 .. +1000（端点字母方向未标定） */
} zvp_wb_state_t;

bool zvp_bridge_wb_read(zvp_wb_state_t *out);
void zvp_bridge_read_shoot_state(zvp_shoot_state_t *out);
bool zvp_bridge_is_movie_mode(void);
bool zvp_runtime_should_handle_native_touch(void);
void zvp_bridge_cleanup_internal_drive_b(void);
int zvp_bridge_ensure_ticker(zvp_native_bridge_t *br);
void zvp_bridge_stop_ticker(zvp_native_bridge_t *br);
void zvp_bridge_set_fast_cadence(zvp_native_bridge_t *br, bool fast);
bool zvp_bridge_read_ws_timing(const zvp_native_bridge_t *br,
                               uint32_t *out_step,
                               uint64_t *out_interval_us);
int zvp_bridge_ensure_canvas(zvp_native_bridge_t *br);
void zvp_bridge_set_overlay_visible(zvp_native_bridge_t *br, bool visible);
bool zvp_bridge_is_overlay_visible(const zvp_native_bridge_t *br);
bool zvp_bridge_begin_flush(zvp_native_bridge_t *br);
void zvp_bridge_end_flush(zvp_native_bridge_t *br);
void zvp_bridge_blit_argb8888(zvp_native_bridge_t *br,
                              int32_t x1, int32_t y1,
                              int32_t x2, int32_t y2,
                              const uint32_t *argb_pixels,
                              int32_t buf_stride_px,
                              bool rot180);
void zvp_bridge_commit_sprite(zvp_native_bridge_t *br);
void zvp_bridge_clear_canvas(zvp_native_bridge_t *br);

/* ============================================================================
 * LVGL 渲染驱动与输入绑定 (zvp_lvgl_port.c)
 * ========================================================================== */
typedef struct zvp_lvgl_port {
    bool initialized;
    lv_display_t *disp;
    lv_indev_t *indev_touch;
    lv_indev_t *indev_keypad;
    uint32_t pending_key;
    bool pending_key_pressed;
    int16_t cur_touch_x;
    int16_t cur_touch_y;
    bool cur_touch_pressed;
    uint32_t last_tick_ms;
    /* 双全屏或行缓冲：此处使用 640x80 行 ARGB8888 局部缓冲 (~200KB) 节省相机内存 */
    uint32_t draw_buf[ZVP_SCREEN_WIDTH * 80u];
} zvp_lvgl_port_t;

int zvp_lvgl_port_init(zvp_lvgl_port_t *port, zvp_native_bridge_t *br);
void zvp_lvgl_port_advance_tick(zvp_lvgl_port_t *port, uint32_t now_ms);
void zvp_lvgl_port_render(zvp_lvgl_port_t *port);
void zvp_lvgl_port_tick_and_render(zvp_lvgl_port_t *port);
void zvp_lvgl_port_push_key(zvp_lvgl_port_t *port, uint32_t lv_key);

/* ============================================================================
 * M1 / B1 UI 模块与浮窗热点坐标定义 (src/ui/)
 * ========================================================================== */
#define ZVP_MINI_WIDGET_X  0
#define ZVP_MINI_WIDGET_Y  0
#define ZVP_MINI_WIDGET_W  276
#define ZVP_MINI_WIDGET_H  56

#define ZVP_PAL_WIN_X      0
#define ZVP_PAL_WIN_Y      160
#define ZVP_PAL_WIN_W      240
#define ZVP_PAL_WIN_H      268
#define ZVP_PAL_PAD_SIZE   204
#define ZVP_PAL_PICKER_X   240
#define ZVP_PAL_PICKER_Y   ZVP_PAL_WIN_Y
#define ZVP_PAL_PICKER_W   152
#define ZVP_PAL_PICKER_H   ZVP_PAL_WIN_H

#define ZVP_FB_HUD_X       165
#define ZVP_FB_HUD_Y       14
#define ZVP_FB_HUD_W       310
#define ZVP_FB_HUD_H       42

/* 胶片模拟包围取景态半透状态胶囊（与对焦包围 HUD 互斥，不同时显示） */
#define ZVP_FBRK_HUD_X     120
#define ZVP_FBRK_HUD_Y     14
#define ZVP_FBRK_HUD_W     400
#define ZVP_FBRK_HUD_H     42

/* 双重曝光取景态顶部胶囊（与对焦/胶片包围 HUD 互斥，共用 extra_floats[2] 热区） */
#define ZVP_DEXP_HUD_X     120
#define ZVP_DEXP_HUD_Y     14
#define ZVP_DEXP_HUD_W     400
#define ZVP_DEXP_HUD_H     42

/* A-B 自动拉焦拍摄浮窗（紧凑底部触控条，避让 y=428..479 原厂参数栏，共用 extra_floats[3] 热区） */
#define ZVP_RACK_HUD_X     100
#define ZVP_RACK_HUD_Y     336
#define ZVP_RACK_HUD_W     440
#define ZVP_RACK_HUD_H     86

/* 姿势引导主拍摄界面上下双浮窗栏（避让 y=428..479 原厂底栏，中间 y=46..381 透传取景触控） */
#define ZVP_POSE_TOP_BAR_X 0
#define ZVP_POSE_TOP_BAR_Y 0
#define ZVP_POSE_TOP_BAR_W 640
#define ZVP_POSE_TOP_BAR_H 46
#define ZVP_POSE_BOT_BAR_X 0
#define ZVP_POSE_BOT_BAR_Y 382
#define ZVP_POSE_BOT_BAR_W 640
#define ZVP_POSE_BOT_BAR_H 46
/* 姿势引导 2x3 多预览悬浮选姿窗（浮于上下两栏之间，关闭即释放缩略图缓冲） */
#define ZVP_POSE_PICKER_X  20
#define ZVP_POSE_PICKER_Y  50
#define ZVP_POSE_PICKER_W  600
#define ZVP_POSE_PICKER_H  328

typedef enum {
    ZVP_PAGE_DISPLAY = 0,
    ZVP_PAGE_IMAGING,
    ZVP_PAGE_TOOLS,
    ZVP_PAGE_CONTROL,
    ZVP_PAGE_SYSTEM,
    ZVP_PAGE_COUNT
} zvp_ui_page_t;

typedef enum {
    ZVP_LUT_CAT_FAV = 0,
    ZVP_LUT_CAT_SONY = 1,
    ZVP_LUT_CAT_FUJI = 2,
    ZVP_LUT_CAT_RICOH = 3,
    ZVP_LUT_CAT_LUMIX = 4,
    ZVP_LUT_CAT_HASSEL_LEICA = 5,
    ZVP_LUT_CAT_CINEMA = 6,
    ZVP_LUT_CAT_OTHER = 7,
    ZVP_LUT_CAT_COUNT = 8
} zvp_lut_cat_e;

typedef struct zvp_ui {
    bool built;
    zvp_ui_page_t active_page;
    lv_group_t *input_group;
    lv_obj_t *focused_obj;

    bool workbench_mode;

    lv_obj_t *scr;
    lv_obj_t *m1_shell;
    lv_obj_t *m1_topbar;
    lv_obj_t *tab_btns[ZVP_PAGE_COUNT];
    lv_obj_t *tab_lbls[ZVP_PAGE_COUNT];
    lv_obj_t *tab_inds[ZVP_PAGE_COUNT];
    lv_obj_t *btn_close_pill;
    lv_obj_t *m1_body;
    lv_obj_t *pages[ZVP_PAGE_COUNT];

#if ZVP_FEAT_ZOOM_LEVER
    /* 虚拟模式拨盘浮层（首次显示时惰性创建，位于其它悬浮窗之上；设置项状态由操控页自身持有） */
    zvp_mode_dial_view_t mode_dial_view;
    bool      mode_dial_view_ready;
#endif

#if ZVP_FEAT_PALETTE
    /* 调色盘拖拽性能统计（entry / lvgl_port 共享只写计数） */
    uint64_t  pal_drag_start_ms;
    uint32_t  pal_drag_tp_cnt;
    uint32_t  pal_drag_anim_cnt;
    uint32_t  pal_drag_sync_cnt;
    uint32_t  pal_drag_max_lut_ms;
    uint32_t  pal_drag_max_lvgl_ms;
    uint32_t  pal_drag_max_blit_ms;
    uint32_t  pal_drag_max_spr_ms;
    uint32_t  pal_drag_max_blit_px;
#endif
} zvp_ui_t;

void zvp_ui_build(zvp_ui_t *ui);
void zvp_ui_refresh(zvp_ui_t *ui);
void zvp_temp_monitor_launch(void);
void zvp_ui_switch_page(zvp_ui_t *ui, zvp_ui_page_t page);
void zvp_ui_set_visible(zvp_ui_t *ui, bool visible);
#if ZVP_FEAT_PALETTE
void zvp_ui_toggle_palette(zvp_ui_t *ui, const char *src);
#endif
void zvp_ui_sync_overlay(zvp_ui_t *ui);
/* 右上角合并状态浮窗按需渲染：仅显示文本/颜色/位置/显隐变化时置位，渲染完成后清除 */
bool zvp_ui_overlay_status_redraw_pending(void);
void zvp_ui_overlay_status_redraw_clear(void);
#if ZVP_FEAT_ZOOM_LEVER
/* 每帧推进虚拟模式拨盘旋转动画（仅在拨盘可见且状态变化时调用） */
void zvp_ui_sync_mode_dial(zvp_ui_t *ui, uint64_t now_ms);
void zvp_ui_prepare_mode_dial(zvp_ui_t *ui);
#endif
bool zvp_ui_handle_nav_key(zvp_ui_t *ui, uint32_t act_mask);
void zvp_ui_reset_state(zvp_ui_t *ui);

/* ============================================================================
 * 全局运行时入口容器 (zvp_entry.c)
 * ========================================================================== */
#define ZVP_ACT_QUEUE_SIZE       32u
#define ZVP_TOUCH_QUEUE_SIZE     64u
#define ZVP_KEYLOG_QUEUE_SIZE    16u
#define ZVP_EDGE_DIAG_QUEUE_SIZE 32u

typedef struct zvp_touch_sample {
    int16_t raw_x;
    int16_t raw_y;
    int16_t x;
    int16_t y;
    bool pressed;
} zvp_touch_sample_t;

typedef struct zvp_keylog_sample {
    zvp_infra_input_event_t event;
    uint32_t arrival_ms;
    uint8_t source;
    bool consumed;
} zvp_keylog_sample_t;

#if ZVP_FEAT_ZOOM_LEVER
/* 虚拟模式拨盘单次按住/滑动的帧时序统计（UI 主线程读写） */
typedef struct {
    uint64_t start_ms;
    uint64_t first_ms;
    uint64_t last_ms;
    uint64_t longest_gap_ms;
    uint64_t longest_refresh_ms;
    uint64_t callback_end_ms;
    uint64_t longest_callback_ms;
    uint64_t longest_wait_ms;
    zvp_mode_dial_cadence_t cadence;
    uint32_t gaps_over_66ms;
    uint32_t frames;
    int32_t last_angle_mdeg;
} zvp_dial_frame_stats_t;
#endif

typedef struct zvp_edge_diag_sample {
    int16_t raw_x;
    int16_t raw_y;
    int16_t ui_x;
    int16_t ui_y;
    uint32_t tact;
    uint8_t rot180;
    uint8_t edge_en;
    uint8_t menu;
    uint8_t drw;
    uint8_t pal;
    uint8_t pb;
    uint8_t native_ui;
    uint8_t watch;
} zvp_edge_diag_sample_t;

typedef struct zvp_runtime {
    bool boot_evaluated;
    bool boot_tripped;
    bool guard_cleared;
    bool plugin_active;
    bool shutting_down;
    uint64_t boot_start_ms;
    uint64_t active_since_ms;
    uint64_t last_anim_ms;
    long ui_tid;
    zvp_gate_status_t gate_status;
#if ZVP_FEAT_ZOOM_LEVER
    zvp_dial_frame_stats_t dial_frames;
#endif

    /* 输入线程 -> UI 主线程单生产者单消费者无锁队列 */
    volatile uint32_t act_queue[ZVP_ACT_QUEUE_SIZE];
    volatile uint32_t q_head;
    volatile uint32_t q_tail;
    volatile zvp_touch_sample_t touch_queue[ZVP_TOUCH_QUEUE_SIZE];
    volatile uint32_t tp_head;
    volatile uint32_t tp_tail;
    volatile zvp_keylog_sample_t keylog_queue[ZVP_KEYLOG_QUEUE_SIZE];
    volatile uint32_t kl_head;
    volatile uint32_t kl_tail;
    volatile zvp_edge_diag_sample_t edge_diag_queue[ZVP_EDGE_DIAG_QUEUE_SIZE];
    volatile uint32_t ed_head;
    volatile uint32_t ed_tail;
    volatile uint32_t ed_total_cnt;
    volatile bool touch_dirty;
    volatile bool flip_dirty;
    volatile bool aspect_hw_dirty;
    volatile int16_t pending_vdf_x;
    volatile int16_t pending_vdf_y;
    volatile int16_t pending_vdf_w;
    volatile int16_t pending_vdf_h;
    volatile bool pending_vdf_valid;
    volatile bool pending_panel_valid;
    volatile uint8_t pending_panel_raw[2];
    int16_t diag_last_tp_x;
    int16_t diag_last_tp_y;
    uint32_t diag_last_key_w0;

    zvp_wifi5g_ctx_t wifi;
    zvp_recovery_ctx_t rec;
#if ZVP_FEAT_SOUND
    zvp_sound_mgr_t sound;
#endif
#if ZVP_FEAT_ASPECT
    zvp_aspect_ctx_t aspect;
#endif
#if ZVP_FEAT_HIRES
    zvp_hires_ctx_t hires;
    zvp_opengate_ctx_t opengate;
    int32_t movie_sync_rc;
    /* 高采 / OpenGate 试运行熔断标志：写入高风险位点前落盘，稳定 10s 或正常关机后清除 (Issue #47) */
    bool     hires_trial_armed;
    uint64_t hires_trial_armed_ms;
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    zvp_safety_shutter_ctx_t safety;
    uint64_t last_safety_poll_ms;
    uint64_t safety_toast_until_ms;
#endif
#if ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET
    /* 对焦包围与胶片包围共用的曝光确认序列号，解耦自 FOCUS_BRACKET（Issue #153） */
    volatile uint32_t fb_exp_seq;
#endif
#if ZVP_FEAT_FOCUS_BRACKET
    zvp_fb_ctx_t fb;
    uint64_t last_fb_poll_ms;
#endif
#if ZVP_FEAT_FILM_BRACKET
    zvp_fbrk_ctx_t fbrk;
#endif
#if ZVP_FEAT_DOUBLE_EXP
    zvp_dexp_ctx_t dexp;
#endif
#if ZVP_FEAT_VIDEO_META
    zvp_video_meta_ctx_t video_meta;
#endif
#if ZVP_FEAT_LIVE_PHOTO
    zvp_live_photo_ctx_t live_photo;
#endif
#if ZVP_FEAT_FILTER_LOG
    zvp_filter_log_ctx_t flog;
#endif
#if ZVP_FEAT_POSE_GUIDE
    zvp_pose_ctx_t pose;
    uint32_t       handled_pose_param_seq;
    uint32_t       handled_pose_s1_seq;
#endif
#if ZVP_FEAT_LUT
    zvp_lut_ctx_t lut;
    uint32_t lut_last_nonzero_sel;
    uint64_t lut_cfg_dirty_ms;
    bool     lut_resume_pending;
    volatile bool lut_rearm_pending;
    uint8_t  lut_resume_retry_left;
    uint8_t  lut_boot_preview_left;     /* 冷启动首启原生预览延迟重试剩余次数 (#193) */
    uint64_t lut_boot_preview_next_ms;  /* 冷启动首启原生预览重试下次执行时刻 */
    uint64_t last_lut_probe_ms;
    uint64_t last_lut_restore_ms;
#endif
#if ZVP_FEAT_COLOR_CAL
    zvp_color_cal_ctx_t color_cal;
    uint32_t           handled_false_color_seq;
    bool                cal_resume_pending;
    char                cal_resume_reason[24];
    volatile bool       vdf_yuv_ready;
    volatile bool       vdf_yuv_ever_seen;
    volatile bool       cal_rearm_pending;
    bool                cal_boot_lv_done;
    uint8_t             cal_resume_retries;
    uint64_t            cal_resume_wait_since_ms;
    uint64_t            cal_resume_next_ms;
#endif
#if ZVP_FEAT_PALETTE
    zvp_palette_ctx_t palette;
    uint32_t pal_last_base_sel;
    uint64_t pal_prefs_dirty_ms;
#endif
    bool shutter_sound_enabled;
    bool mini_widget_enabled;
    /* 状态浮窗温度段：由 zvp_temp.c 后台线程从内核 upm 读取换算（摄氏×10） */
    bool temp_display_enabled; /* 系统页开关，持久化于 prefs v18 temp_overlay_enabled */
    /* 角标独立隐藏位掩码（持久化于 prefs v18 temp_reserved[1]；0=全部默认开启） */
#define ZVP_BADGE_HIDE_AWBL   (1u << 0)
#define ZVP_BADGE_HIDE_LUT    (1u << 1)
#define ZVP_BADGE_HIDE_SHARE  (1u << 2)
#define ZVP_BADGE_HIDE_PB_LUT (1u << 3)
#define ZVP_BADGE_HIDE_SHOTS  (1u << 4)
    uint8_t badge_hide_mask;
    volatile uint32_t today_shots;     /* 今日拍摄张数（按 YYYYMMDD 持久化，RAW+JPG 记 1 张） */
    uint32_t          today_ymd;
    volatile bool     shot_count_dirty;
    bool temp_valid;
    int  temp_box_c10;   /* 机身温度 °C×10，-1 无效 */
    int  temp_batt_c10;  /* 电池温度 °C×10，-1 无效 */
    bool native_menu_touch_enabled;
    bool pb_focus_enabled;   /* 回放对焦框总开关（默认开启，随 prefs 持久化） */
#if ZVP_ENABLE_RAW14_PATCH
    zvp_raw14_config_t raw14; /* RAW 位深六路开关（随 prefs 持久化） */
#endif
#if ZVP_ENABLE_AWB_PATCH
    bool awb_opt_enabled;     /* 白平衡优化开关（兼容旧字段，>0 时为 true） */
    uint8_t awb_opt_level;    /* 0=关, 1=柔和, 2=均衡, 3=强力 */
#endif
#if ZVP_FEAT_REC_LOCK
    zvp_rec_lock_ctx_t rec_lock;
    uint32_t           handled_awb_lock_seq;
#endif
#if ZVP_FEAT_FILE_SHARE
    zvp_share_ctx_t    share;
    uint32_t           handled_share_toggle_seq;
    uint32_t           handled_pb_send_seq;
    uint32_t           handled_pb_batch_seq;
#endif
#if ZVP_FEAT_WIFI_SHELL
    zvp_wifi_shell_ctx_t wifi_shell;
#endif
#if ZVP_FEAT_CRAW
    zvp_craw_ctx_t craw;
    zvp_usb_rec_ctx_t usb_rec;
    zvp_usb_host_probe_t usb_host_probe;
#endif
#if ZVP_FEAT_SOUND
    uint64_t last_shutter_trig_ms;
    zvp_shutter_burst_tracker_t shutter_burst;
#endif
    volatile bool     power_off_seen;
    /* 自动省电 / 系统挂起 (UBbSuspend / MprIf::Suspend) 静默标志 (Issue #152) */
    volatile bool     suspend_active;
    volatile uint64_t suspend_enter_ms;
    volatile uint32_t power_resume_seq;
    volatile uint64_t power_resume_ms;
    /* 休眠/息屏唤醒静默窗口截止时刻：窗口内暂缓 LUT / 校色 / viewUnified2 预览与快门音热重构等调用 (Issue #152) */
    uint64_t wake_quiet_until_ms;
    uint32_t handled_power_resume_seq;
    uint32_t handled_audio_resume_seq;
    bool     sound_resume_armed;
    bool     sound_resume_urgent;
    uint32_t sound_resume_reason_mask;
    uint64_t sound_resume_due_ms;
    uint64_t last_sound_resume_exec_ms;
    uint64_t last_resume_check_ms;
    bool     has_wall_mono_diff;
    bool     wall_mono_is_boottime;
    int64_t  last_wall_mono_diff_ms;
    zvp_input_state_t input;
#if ZVP_FEAT_ZOOM_LEVER
    /* 虚拟模式拨盘：输入线程只推送带时间戳的事件，UI 主线程驱动状态机与原厂读写 */
    zvp_mode_dial_event_queue_t mode_dial_events;
    zvp_mode_dial_driver_t mode_dial;
    uint64_t mode_dial_last_poll_ms;
    int32_t  mode_dial_commit_raw; /* 照片类别中本插件写入的曝光，读回到位后提交；0 为无 */
    uint64_t mode_dial_active_ms;  /* 拨盘最近一次可见、拨杆按住或有待处理事件的时刻 */
    /* 未被拨盘接管、交给原厂的外圈拨轮或机顶拨盘最近一次转动（单调毫秒低 32 位，输入线程写） */
    uint32_t mode_dial_stock_turn_ms;
    int32_t  mode_dial_leave_raw;  /* 经原厂提交离开 iAuto 后待写入 setter 的曝光；0 为无 */
    uint64_t mode_dial_leave_ms;   /* 离开 iAuto 的原厂提交时刻 */
    uint64_t mode_dial_leave_try_ms; /* 离开 iAuto 后最近一次调用 setter 的时刻 */
    int32_t  mode_dial_leave_from; /* 离开 iAuto 提交时 getter 的读数（iAuto 下为 6） */
    uint8_t  mode_dial_leave_tries;/* 离开 iAuto 后已调用 setter 的次数 */
    uint8_t  mode_dial_leave_category; /* 原厂提交所属的拍摄类别 */
    /* 变焦拨杆手动对焦驱动状态（仅 worker/UI 主线程读写） */
    uint32_t handled_zoom_focus_far_seq;
    uint32_t handled_zoom_focus_near_seq;
    uint64_t zoom_focus_last_drive_ms;
    uint8_t  zoom_focus_pending_dir; /* 0=无, 1=向远, 2=向近 */
    bool     zoom_focus_warned_hold;
    uint64_t zoom_focus_hud_until_ms;
    int32_t  zoom_focus_hud_dist;
    bool     zoom_focus_hud_dist_valid;
    uint8_t  zoom_focus_hud_state; /* 0=off, 1=far, 2=near, 3=warn_af, 4=warn_nolens, 5=err */
    int      zoom_focus_hud_err;
    bool     zoom_focus_post_pending;
    uint32_t zoom_focus_hold_steps;
    int32_t  zoom_focus_hold_start_fd;
    uint64_t zoom_focus_last_hud_sync_ms;
    /* A-B 可编程自动拉焦状态（仅 worker/UI 主线程读写） */
    bool     rack_hud_visible;
    bool     rack_a_valid;
    bool     rack_b_valid;
    int32_t  rack_a_fd;
    int32_t  rack_b_fd;
    int32_t  rack_a_mb;
    int32_t  rack_b_mb;
    bool     rack_running;
    uint8_t  rack_target;      /* 0=无, 1=拉向 A, 2=拉向 B */
    uint8_t  rack_last_target; /* 最近一次拉焦的目标（用于一键 A<->B 切换） */
    uint8_t  rack_last_dir;    /* 0=无, 1=向远, 2=向近 */
    uint8_t  rack_speed;       /* 0..4 (Slowest..Fastest) */
    uint8_t  rack_state;       /* 0=idle, 1=running, 2=done, 3=set_mf, 4=no_lens, 5=stall, 6=err, 7=need_ab */
    int      rack_err;
    uint8_t  rack_stall_cnt;
    uint32_t rack_steps;
    uint32_t rack_handled_toggle_seq;
    int32_t  rack_start_fd;
    int32_t  rack_last_fd;
    int32_t  rack_last_mb;
    int32_t  rack_live_fd;
    int32_t  rack_live_fm;
    int32_t  rack_live_mb;
    bool     rack_live_elec;
    bool     rack_live_fm_valid;
    bool     rack_live_fd_valid;
    bool     rack_live_mb_valid;
    bool     rack_post_pending;
    uint64_t rack_start_ms;
    uint64_t rack_last_move_ms;
    uint64_t rack_last_drive_ms;
    uint64_t rack_last_poll_ms;
    uint64_t rack_msg_until_ms;
#endif
    zvp_zoom_bk_state_t zoom_bk;
    zvp_native_bridge_t bridge;
    zvp_lvgl_port_t lvgl;
    zvp_ui_t ui;
} zvp_runtime_t;

#if ZVP_FEAT_LUT
void zvp_ui_overlay_lut_drawer_on_open(zvp_ui_t *ui, zvp_runtime_t *rt);
void zvp_ui_overlay_lut_drawer_tick(zvp_runtime_t *rt, uint64_t now_ms);
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
void zvp_ui_show_safety_toast(zvp_ui_t *ui, const zvp_runtime_t *rt);
#endif
#if ZVP_FEAT_POSE_GUIDE
void zvp_ui_pose_toggle(zvp_ui_t *ui, zvp_runtime_t *rt, const char *src);
bool zvp_ui_pose_overlay_should_show(const zvp_ui_t *ui, const zvp_runtime_t *rt);
#endif
zvp_runtime_t *zvp_runtime_get(void);
bool zvp_runtime_is_bypassed(void);
bool zvp_runtime_is_power_quiescing(void);
void zvp_runtime_save_prefs(void);
void zvp_runtime_reset_prefs(void);
#if ZVP_FEAT_HIRES
void zvp_runtime_arm_hires_trial(uint64_t now_ms);
void zvp_runtime_clear_hires_trial(const char *reason);
#endif
int  zvp_runtime_full_reset_cb(void *user_data);
int  zvp_runtime_sync_zoom_backup(void);
void zvp_runtime_ui_frame_tick(void);
void zvp_runtime_on_animate(void);
void zvp_runtime_handle_action_mask(uint32_t act_mask);
#if ZVP_FEAT_PALETTE
int  zvp_runtime_sync_palette(uint64_t now_ms, bool force);
int  zvp_runtime_sync_palette_ex(uint64_t now_ms, bool force, bool refresh_ui_preview);
#endif
int  zvp_runtime_inject_input_event(uint32_t ev_id);
void zvp_runtime_set_virtual_shutter(bool s1_down, bool s2_down);
#if !defined(ZVP_HOST_TEST)
void *zvp_bridge_clone_param_int(int val);
void  zvp_bridge_destroy_param(void *param);
bool  zvp_bridge_plist_read_int(const void *list_buf, unsigned long key, int *out_val);
bool  zvp_bridge_plist_set_int(void *list_buf, unsigned long key, int val);
#endif
uint32_t zvp_runtime_get_exposure_seq(void);
uint32_t zvp_runtime_get_write_still_seq(void);
void     zvp_shot_count_note_write(const char *path, int mode);
void     zvp_shot_count_note_remove(const char *path);
void     zvp_shot_count_note_remove_rc(const char *path, int rc);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_RUNTIME_H */
