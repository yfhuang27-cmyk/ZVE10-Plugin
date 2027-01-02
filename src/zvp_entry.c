#define _GNU_SOURCE
#include "zvp_runtime.h"
#include "hal/zvp_hal.h"
#include "zvp_module.h"
#include "zvp_capture_probe.h"
#if ZVP_FEAT_PB_FOCUS
#include "zvp_pb_focus.h"
#endif
#if ZVP_ENABLE_RAW14_PATCH
#include "zvp_raw14_patch.h"
#endif
#if ZVP_ENABLE_AWB_PATCH
#include "zvp_awb_patch.h"
#endif

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif

#if defined(__arm__) && !defined(ZVP_HOST_TEST)
__asm__(".symver dlsym, dlsym@GLIBC_2.4");
__asm__(".symver dlopen, dlopen@GLIBC_2.4");
#endif

static zvp_runtime_t g_rt;

static long zvp_gettid(void)
{
#if defined(__linux__) && defined(SYS_gettid)
    return (long)syscall(SYS_gettid);
#else
    return 1L;
#endif
}

static uint32_t parse_u32_simple(const char *s)
{
    if (!s || !s[0]) return 0;
    uint32_t base = 10u;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16u;
        s += 2;
    }
    uint32_t val = 0;
    while (*s) {
        char c = *s++;
        uint32_t d = 0xFFu;
        if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
        else if (base == 16u && c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
        else if (base == 16u && c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
        else break;
        val = val * base + d;
    }
    return val;
}

zvp_runtime_t *zvp_runtime_get(void)
{
    return &g_rt;
}

static inline bool should_bypass_all(void)
{
    return g_rt.boot_tripped || (g_rt.boot_evaluated && !g_rt.plugin_active);
}

bool zvp_runtime_is_bypassed(void)
{
    return should_bypass_all();
}

bool zvp_runtime_is_power_quiescing(void)
{
    return __atomic_load_n(&g_rt.shutting_down, __ATOMIC_ACQUIRE) ||
           __atomic_load_n(&g_rt.power_off_seen, __ATOMIC_ACQUIRE) ||
           __atomic_load_n(&g_rt.suspend_active, __ATOMIC_ACQUIRE);
}

bool zvp_runtime_should_handle_native_touch(void)
{
    return g_rt.plugin_active && !zvp_runtime_is_power_quiescing() && !should_bypass_all() &&
           g_rt.native_menu_touch_enabled &&
           !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
           !g_rt.input.mode_dial_visible && !g_rt.input.mode_dial_applying &&
           !g_rt.input.mini_touch_active &&
           !g_rt.input.edge_watch_active && !g_rt.input.edge_swipe_consumed_until_up;
}

static int plat_bg_read_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    if (!path || !buf || cap == 0u) {
        return -1;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return -1;
    }
    ssize_t n = read(fd, buf, cap);
    close(fd);
    if (n < 0) {
        return -1;
    }
    if (out_len) {
        *out_len = (size_t)n;
    }
    return 0;
}

static int plat_bg_write_file(const char *path, const void *buf, size_t len)
{
    if (!path || (!buf && len > 0u)) {
        return -1;
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return -1;
    }
    ssize_t wr = (len > 0u) ? write(fd, buf, len) : 0;
    (void)fsync(fd);
    close(fd);
    return (wr == (ssize_t)len) ? 0 : -1;
}

static int plat_bg_unlink_file(const char *path)
{
    return path ? unlink(path) : -1;
}

static const zvp_boot_guard_ops_t s_bg_ops = {
    plat_bg_read_file,
    plat_bg_write_file,
    plat_bg_unlink_file
};

#define ZVP_PREFS_PATH       "/tmp/zvp_prefs.bin"
#define ZVP_PREFS_MAGIC      0x5A565031u
#define ZVP_PREFS_VERSION_V1 1u
#define ZVP_PREFS_VERSION_V2 2u
#define ZVP_PREFS_VERSION_V3 3u
#define ZVP_PREFS_VERSION_V4 4u
#define ZVP_PREFS_VERSION_V5 5u
#define ZVP_PREFS_VERSION_V6 6u
#define ZVP_PREFS_VERSION_V7 7u
#define ZVP_PREFS_VERSION_V8 8u
#define ZVP_PREFS_VERSION_V9 9u
#define ZVP_PREFS_VERSION_V10 10u
#define ZVP_PREFS_VERSION_V11 11u
#define ZVP_PREFS_VERSION_V12 12u
#define ZVP_PREFS_VERSION_V13 13u
#define ZVP_PREFS_VERSION_V14 14u
#define ZVP_PREFS_VERSION_V15 15u
#define ZVP_PREFS_VERSION_V16 16u
#define ZVP_PREFS_VERSION_V17 17u
#define ZVP_PREFS_VERSION_V18 18u
#define ZVP_PREFS_VERSION_V19 19u
#define ZVP_PREFS_VERSION_V20 20u
#define ZVP_PREFS_VERSION     20u
#define ZVP_KEYREMAP_MAGIC    0xA4u /* v2 布局：实体键表 + 16 位动作 + 独立菜单呼出键 */
#define ZVP_KEYREMAP_LO(a)    ((uint8_t)((uint16_t)(a) & 0xFFu))
#define ZVP_KEYREMAP_HI(a)    ((uint8_t)(((uint16_t)(a) >> 8) & 0xFFu))
#define ZVP_KEYREMAP_JOIN(lo, hi) ((uint16_t)((uint16_t)(lo) | ((uint16_t)(hi) << 8)))

#ifndef ZVP_SOUND_NAME_LEN
#define ZVP_SOUND_NAME_LEN 64u
#endif
#ifndef ZVP_CAL_CFG_PATH
#define ZVP_CAL_CFG_PATH "/setting/zvc/cal.cfg"
#endif
#ifndef ZVP_LUT_BUNDLE_PATH
#define ZVP_LUT_BUNDLE_PATH "/setting/zvp/zvp_looks.zplook"
#endif
#ifndef ZVP_LUT_CFG_PATH
#define ZVP_LUT_CFG_PATH "/setting/zvp/zvp_color.cfg"
#endif
#ifndef ZVP_FLOG_CFG_PATH
#define ZVP_FLOG_CFG_PATH "/setting/zvp/zvp_filter_log.cfg"
#endif
#ifndef ZVP_RECLOCK_CFG_PATH
#define ZVP_RECLOCK_CFG_PATH "/setting/zvp/zvp_rec_lock.cfg"
#endif
#ifndef ZVP_SHOT_COUNT_PATH
#define ZVP_SHOT_COUNT_PATH "/setting/zvp/shot_count.txt"
#endif
#ifndef ZVP_SHARE_INI_PATH
#define ZVP_SHARE_INI_PATH "/setting/zvc/share.ini"
#endif

typedef struct zvp_prefs_disk_v1 {
    uint32_t magic;
    uint32_t version;
    uint8_t  wifi5g_enabled;
    uint8_t  selected_channel;
    uint8_t  c1_mode;
    uint8_t  auto_flip;
    uint8_t  orig_saved;
    uint8_t  orig_nvram_go;
    uint8_t  orig_nvram_sta;
    uint8_t  orig_band_menu;
    uint8_t  orig_ap_ch_band[2];
    uint8_t  reserved[2];
} zvp_prefs_disk_v1_t;

typedef struct zvp_prefs_disk_v2 {
    uint32_t magic;
    uint32_t version;
    uint8_t  wifi5g_enabled;
    uint8_t  selected_channel;
    uint8_t  c1_mode;
    uint8_t  auto_flip;
    uint8_t  orig_saved;
    uint8_t  orig_nvram_go;
    uint8_t  orig_nvram_sta;
    uint8_t  orig_band_menu;
    uint8_t  orig_ap_ch_band[2];
    uint8_t  shutter_sound_enabled;
    uint8_t  mini_widget_enabled;
    char     sound_name[ZVP_SOUND_NAME_LEN];
} zvp_prefs_disk_v2_t;

typedef struct zvp_prefs_disk_v3 {
    uint32_t magic;
    uint32_t version;
    uint8_t  wifi5g_enabled;
    uint8_t  selected_channel;
    uint8_t  c1_mode;
    uint8_t  auto_flip;
    uint8_t  orig_saved;
    uint8_t  orig_nvram_go;
    uint8_t  orig_nvram_sta;
    uint8_t  orig_band_menu;
    uint8_t  orig_ap_ch_band[2];
    uint8_t  shutter_sound_enabled;
    uint8_t  mini_widget_enabled;
    char     sound_name[ZVP_SOUND_NAME_LEN];
    uint8_t  aspect_enabled;
    uint8_t  aspect_preset;
    uint8_t  aspect_style;
    uint8_t  aspect_guide;
    uint8_t  aspect_par_mode;
    uint8_t  aspect_reserved[3];
} zvp_prefs_disk_v3_t;

typedef struct zvp_prefs_disk_v4 {
    uint32_t magic;
    uint32_t version;
    uint8_t  wifi5g_enabled;
    uint8_t  selected_channel;
    uint8_t  c1_mode;
    uint8_t  auto_flip;
    uint8_t  orig_saved;
    uint8_t  orig_nvram_go;
    uint8_t  orig_nvram_sta;
    uint8_t  orig_band_menu;
    uint8_t  orig_ap_ch_band[2];
    uint8_t  shutter_sound_enabled;
    uint8_t  mini_widget_enabled;
    char     sound_name[ZVP_SOUND_NAME_LEN];
    uint8_t  aspect_enabled;
    uint8_t  aspect_preset;
    uint8_t  aspect_style;
    uint8_t  aspect_guide;
    uint8_t  aspect_par_mode;
    uint8_t  aspect_reserved[3];
    uint8_t  palette_enabled;
    uint8_t  palette_mode;
    int16_t  palette_style_x10;
    int16_t  palette_style_y10;
    int16_t  palette_wb_x10;
    int16_t  palette_wb_y10;
    uint16_t palette_reserved;
} zvp_prefs_disk_v4_t;

typedef struct zvp_prefs_disk_v6 {
    uint32_t magic;
    uint32_t version;
    uint8_t  wifi5g_enabled;
    uint8_t  selected_channel;
    uint8_t  c1_mode;
    uint8_t  auto_flip;
    uint8_t  orig_saved;
    uint8_t  orig_nvram_go;
    uint8_t  orig_nvram_sta;
    uint8_t  orig_band_menu;
    uint8_t  orig_ap_ch_band[2];
    uint8_t  shutter_sound_enabled;
    uint8_t  mini_widget_enabled;
    char     sound_name[ZVP_SOUND_NAME_LEN];
    uint8_t  aspect_enabled;
    uint8_t  aspect_preset;
    uint8_t  aspect_style;
    uint8_t  aspect_guide;
    uint8_t  aspect_par_mode;
    uint8_t  aspect_reserved[3];
    uint8_t  palette_enabled;
    uint8_t  palette_mode;
    int16_t  palette_style_x10;
    int16_t  palette_style_y10;
    int16_t  palette_wb_x10;
    int16_t  palette_wb_y10;
    uint16_t palette_reserved;
    uint8_t  zoom_w_func;
    uint8_t  zoom_t_func;
    uint8_t  zoom_reserved[2];
} zvp_prefs_disk_v6_t;

typedef struct zvp_prefs_disk_v7 {
    uint32_t magic;
    uint32_t version;
    uint8_t  wifi5g_enabled;
    uint8_t  selected_channel;
    uint8_t  c1_mode;
    uint8_t  auto_flip;
    uint8_t  orig_saved;
    uint8_t  orig_nvram_go;
    uint8_t  orig_nvram_sta;
    uint8_t  orig_band_menu;
    uint8_t  orig_ap_ch_band[2];
    uint8_t  shutter_sound_enabled;
    uint8_t  mini_widget_enabled;
    char     sound_name[ZVP_SOUND_NAME_LEN];
    uint8_t  aspect_enabled;
    uint8_t  aspect_preset;
    uint8_t  aspect_style;
    uint8_t  aspect_guide;
    uint8_t  aspect_par_mode;
    uint8_t  aspect_reserved[3];
    uint8_t  palette_enabled;
    uint8_t  palette_mode;
    int16_t  palette_style_x10;
    int16_t  palette_style_y10;
    int16_t  palette_wb_x10;
    int16_t  palette_wb_y10;
    uint16_t palette_reserved;
    uint8_t  zoom_w_func;
    uint8_t  zoom_t_func;
    uint8_t  zoom_reserved[2];
    uint8_t  hires_mode;
    uint8_t  opengate_mode;
    uint8_t  hires_reserved[2];
} zvp_prefs_disk_v7_t;

typedef struct zvp_prefs_disk_v8 {
    uint32_t magic;
    uint32_t version;
    uint8_t  wifi5g_enabled;
    uint8_t  selected_channel;
    uint8_t  c1_mode;
    uint8_t  auto_flip;
    uint8_t  orig_saved;
    uint8_t  orig_nvram_go;
    uint8_t  orig_nvram_sta;
    uint8_t  orig_band_menu;
    uint8_t  orig_ap_ch_band[2];
    uint8_t  shutter_sound_enabled;
    uint8_t  mini_widget_enabled;
    char     sound_name[ZVP_SOUND_NAME_LEN];
    uint8_t  aspect_enabled;
    uint8_t  aspect_preset;
    uint8_t  aspect_style;
    uint8_t  aspect_guide;
    uint8_t  aspect_par_mode;
    uint8_t  aspect_reserved[3];
    uint8_t  palette_enabled;
    uint8_t  palette_mode;
    int16_t  palette_style_x10;
    int16_t  palette_style_y10;
    int16_t  palette_wb_x10;
    int16_t  palette_wb_y10;
    uint16_t palette_reserved;
    uint8_t  zoom_w_func;
    uint8_t  zoom_t_func;
    uint8_t  zoom_reserved[2];
    uint8_t  hires_mode;
    uint8_t  opengate_mode;
    uint8_t  hires_reserved[2];
    uint8_t  zoom_bk_saved;
    uint8_t  zoom_bk_orig[4];
    uint8_t  zoom_bk_reserved[3];
} zvp_prefs_disk_v8_t;

typedef struct zvp_prefs_disk_v9 {
    uint32_t magic;
    uint32_t version;
    uint8_t  wifi5g_enabled;
    uint8_t  selected_channel;
    uint8_t  c1_mode;
    uint8_t  auto_flip;
    uint8_t  orig_saved;
    uint8_t  orig_nvram_go;
    uint8_t  orig_nvram_sta;
    uint8_t  orig_band_menu;
    uint8_t  orig_ap_ch_band[2];
    uint8_t  shutter_sound_enabled;
    uint8_t  mini_widget_enabled;
    char     sound_name[ZVP_SOUND_NAME_LEN];
    uint8_t  aspect_enabled;
    uint8_t  aspect_preset;
    uint8_t  aspect_style;
    uint8_t  aspect_guide;
    uint8_t  aspect_par_mode;
    uint8_t  aspect_reserved[3];
    uint8_t  palette_enabled;
    uint8_t  palette_mode;
    int16_t  palette_style_x10;
    int16_t  palette_style_y10;
    int16_t  palette_wb_x10;
    int16_t  palette_wb_y10;
    uint16_t palette_reserved;
    uint8_t  zoom_w_func;
    uint8_t  zoom_t_func;
    uint8_t  zoom_reserved[2];
    uint8_t  hires_mode;
    uint8_t  opengate_mode;
    uint8_t  hires_reserved[2];
    uint8_t  zoom_bk_saved;
    uint8_t  zoom_bk_orig[4];
    uint8_t  zoom_bk_reserved[3];
    uint8_t  safety_preset;
    uint8_t  safety_steady_idx;
    uint8_t  safety_action_idx;
    uint8_t  safety_manual_focal_idx;
    uint8_t  safety_mult_idx;
    uint8_t  safety_crop_15x;
    uint8_t  safety_unused_movie_en;
    uint8_t  safety_unused_movie_idx;
    uint8_t  safety_hotkey;
    uint8_t  safety_reserved[3];
} zvp_prefs_disk_v9_t;

/* v11 布局快照：v12 追加 pb_focus_enabled 后必须原样保留，
 * 否则读取 v11 配置时会因长度不符被判非法，用户设置全部丢失。 */
typedef struct zvp_prefs_disk_v11 {
    uint32_t magic;
    uint32_t version;
    uint8_t  wifi5g_enabled;
    uint8_t  selected_channel;
    uint8_t  c1_mode;
    uint8_t  auto_flip;
    uint8_t  orig_saved;
    uint8_t  orig_nvram_go;
    uint8_t  orig_nvram_sta;
    uint8_t  orig_band_menu;
    uint8_t  orig_ap_ch_band[2];
    uint8_t  shutter_sound_enabled;
    uint8_t  mini_widget_enabled;
    char     sound_name[ZVP_SOUND_NAME_LEN];
    uint8_t  aspect_enabled;
    uint8_t  aspect_preset;
    uint8_t  aspect_style;
    uint8_t  aspect_guide;
    uint8_t  aspect_par_mode;
    uint8_t  aspect_reserved[3];
    uint8_t  palette_enabled;
    uint8_t  palette_mode;
    int16_t  palette_style_x10;
    int16_t  palette_style_y10;
    int16_t  palette_wb_x10;
    int16_t  palette_wb_y10;
    uint16_t palette_reserved;
    uint8_t  zoom_w_func;
    uint8_t  zoom_t_func;
    uint8_t  zoom_reserved[2];
    uint8_t  hires_mode;
    uint8_t  opengate_mode;
    uint8_t  hires_reserved[2];
    uint8_t  zoom_bk_saved;
    uint8_t  zoom_bk_orig[4];
    uint8_t  zoom_bk_reserved[3];
    uint8_t  safety_preset;
    uint8_t  safety_steady_idx;
    uint8_t  safety_action_idx;
    uint8_t  safety_manual_focal_idx;
    uint8_t  safety_mult_idx;
    uint8_t  safety_crop_15x;
    uint8_t  safety_unused_movie_en;
    uint8_t  safety_unused_movie_idx;
    uint8_t  safety_hotkey;
    uint8_t  safety_reserved[3];
    uint16_t fb_shot_count;
    uint8_t  fb_step_size;
    uint8_t  fb_direction;
    uint16_t fb_settle_ms;
    uint8_t  fb_focus_method;
    uint8_t  fb_shutter_mode;
    uint8_t  fb_auto_switch_mf;
    uint8_t  fb_reserved[3];
} zvp_prefs_disk_v11_t;

/* v12 布局快照：v13 在末尾追加胶片包围槽位后必须原样保留，
 * 保证已落盘 v12 文件仍按精确长度通过校验并迁移 */
typedef struct zvp_prefs_disk_v12 {
    zvp_prefs_disk_v11_t v11;
    uint8_t  pb_focus_enabled;   /* 回放对焦框总开关，缺省（旧版文件）= 开启 */
    uint8_t  pb_reserved[3];     /* 对齐到 4 字节，保持后续追加空间 */
} zvp_prefs_disk_v12_t;

_Static_assert(sizeof(zvp_prefs_disk_v12_t) == sizeof(zvp_prefs_disk_v11_t) + 4u,
               "v12 prefs must only append 4 bytes after the v11 layout");

/* v13 布局快照：v14 末尾追加 zoom_bk_v2 独立魔数与双槽位脏位掩码，
 * 保证读取历史 v8..v13 污染文件时仅丢弃脏 zoom_bk 而不丢其他设置 */
typedef struct zvp_prefs_disk_v13 {
    uint32_t magic;
    uint32_t version;
    uint8_t  wifi5g_enabled;
    uint8_t  selected_channel;
    uint8_t  c1_mode;
    uint8_t  auto_flip;
    uint8_t  orig_saved;
    uint8_t  orig_nvram_go;
    uint8_t  orig_nvram_sta;
    uint8_t  orig_band_menu;
    uint8_t  orig_ap_ch_band[2];
    uint8_t  shutter_sound_enabled;
    uint8_t  mini_widget_enabled;
    char     sound_name[ZVP_SOUND_NAME_LEN];
    uint8_t  aspect_enabled;
    uint8_t  aspect_preset;
    uint8_t  aspect_style;
    uint8_t  aspect_guide;
    uint8_t  aspect_par_mode;
    uint8_t  aspect_reserved[3];
    uint8_t  palette_enabled;
    uint8_t  palette_mode;
    int16_t  palette_style_x10;
    int16_t  palette_style_y10;
    int16_t  palette_wb_x10;
    int16_t  palette_wb_y10;
    uint16_t palette_reserved;
    uint8_t  zoom_w_func;
    uint8_t  zoom_t_func;
    uint8_t  zoom_reserved[2];
    uint8_t  hires_mode;
    uint8_t  opengate_mode;
    uint8_t  hires_reserved[2];
    uint8_t  zoom_bk_saved;
    uint8_t  zoom_bk_orig[6];
    uint8_t  zoom_bk_reserved[1];
    uint8_t  safety_preset;
    uint8_t  safety_steady_idx;
    uint8_t  safety_action_idx;
    uint8_t  safety_manual_focal_idx;
    uint8_t  safety_mult_idx;
    uint8_t  safety_crop_15x;
    uint8_t  safety_unused_movie_en;
    uint8_t  safety_unused_movie_idx;
    uint8_t  safety_hotkey;
    uint8_t  safety_reserved[3];
    uint16_t fb_shot_count;
    uint8_t  fb_step_size;
    uint8_t  fb_direction;
    uint16_t fb_settle_ms;
    uint8_t  fb_focus_method;
    uint8_t  fb_shutter_mode;
    uint8_t  fb_auto_switch_mf;
    uint8_t  fb_reserved[3];
    uint8_t  pb_focus_enabled;
    uint8_t  pb_reserved[3];
    int16_t  fbrk_slot_a;
    int16_t  fbrk_slot_b;
    int16_t  fbrk_slot_c;
    uint8_t  fbrk_reserved[2];
} zvp_prefs_disk_v13_t;

_Static_assert(sizeof(zvp_prefs_disk_v13_t) == sizeof(zvp_prefs_disk_v12_t) + 8u,
               "v13 prefs snapshot must match v12 + 8 bytes");

typedef struct zvp_prefs_disk {
    uint32_t magic;
    uint32_t version;
    uint8_t  wifi5g_enabled;
    uint8_t  selected_channel;
    uint8_t  c1_mode;
    uint8_t  auto_flip;
    uint8_t  orig_saved;
    uint8_t  orig_nvram_go;
    uint8_t  orig_nvram_sta;
    uint8_t  orig_band_menu;
    uint8_t  orig_ap_ch_band[2];
    uint8_t  shutter_sound_enabled;
    uint8_t  mini_widget_enabled;
    char     sound_name[ZVP_SOUND_NAME_LEN];
    uint8_t  aspect_enabled;
    uint8_t  aspect_preset;
    uint8_t  aspect_style;
    uint8_t  aspect_guide;
    uint8_t  aspect_par_mode;
    uint8_t  aspect_reserved[3];
    uint8_t  palette_enabled;
    uint8_t  palette_mode;
    int16_t  palette_style_x10;
    int16_t  palette_style_y10;
    int16_t  palette_wb_x10;
    int16_t  palette_wb_y10;
    uint16_t palette_reserved;
    uint8_t  zoom_w_func;
    uint8_t  zoom_t_func;
    uint8_t  zoom_reserved[2];
    uint8_t  hires_mode;
    uint8_t  opengate_mode;
    uint8_t  hires_reserved[2];
    /* 历史 v8..v13 兼容占位区（现已废弃，v14 起恒写 0 且读取时绝不采信） */
    uint8_t  zoom_bk_saved;
    uint8_t  zoom_bk_orig[6];
    uint8_t  zoom_bk_reserved[1];
    uint8_t  safety_preset;
    uint8_t  safety_steady_idx;
    uint8_t  safety_action_idx;
    uint8_t  safety_manual_focal_idx;
    uint8_t  safety_mult_idx;
    uint8_t  safety_crop_15x;
    uint8_t  safety_unused_movie_en;
    uint8_t  safety_unused_movie_idx;
    uint8_t  safety_hotkey;
    uint8_t  safety_reserved[3];
    uint16_t fb_shot_count;
    uint8_t  fb_step_size;
    uint8_t  fb_direction;
    uint16_t fb_settle_ms;
    uint8_t  fb_focus_method;
    uint8_t  fb_shutter_mode;
    uint8_t  fb_auto_switch_mf;
    uint8_t  fb_reserved[3];
    /* --- v12 追加区：只允许在末尾追加，禁止插入或重排 --- */
    uint8_t  pb_focus_enabled;   /* 回放对焦框总开关，缺省（旧版文件）= 开启 */
    uint8_t  pb_reserved[3];     /* 对齐到 4 字节，保持后续追加空间 */
    /* --- v13 追加区：只允许在末尾追加，禁止插入或重排 --- */
    int16_t  fbrk_slot_a;        /* 胶片包围槽位 A/B/C（武装开关绝不跨开机持久化） */
    int16_t  fbrk_slot_b;
    int16_t  fbrk_slot_c;        /* -1 = 2 张包围模式（无第 3 张） */
    uint8_t  fbrk_reserved[2];   /* 对齐到 4 字节，保持后续追加空间 */
    /* --- v14 追加区：变焦虚拟槽 Backup 脏位掩码与校验魔数 --- */
    uint8_t  zoom_bk_v2_magic;                         /* 0xA7 校验魔数 */
    uint8_t  zoom_bk_written_mask;                     /* bit i = 槽 i 已改写并保存 orig */
    uint8_t  zoom_bk_v2_orig[ZVP_ZOOM_VSLOT_COUNT * 2];/* [0/1]=C4, [2/3]=VSLOT_B */
    uint8_t  zoom_bk_v2_reserved[2];
    /* --- v15 追加区：双重曝光配置（武装开关绝不跨开机持久化） --- */
    uint8_t  dexp_blend_mode;    /* zvp_dexp_blend_t */
    uint8_t  dexp_ghost_alpha;   /* zvp_dexp_alpha_t */
    uint8_t  dexp_quality;       /* zvp_dexp_quality_t */
    uint8_t  dexp_reserved[1];   /* 对齐到 4 字节，保持后续追加空间 */
    /* --- v16 追加区：姿势引导外观与选中索引（enabled 开关绝不跨开机持久化） --- */
    uint8_t  pose_color;
    uint8_t  pose_alpha;
    uint8_t  pose_mirror;
    uint8_t  pose_portrait;
    uint8_t  pose_outline;
    uint8_t  pose_sel_idx;
    uint8_t  pose_reserved[2];
    /* --- v17 追加区：RAW 位深六路开关（0=12bit / 1=14bit） ---
     * Issue #116: raw14_reserved[1] == ZVP_RAW14_PREFS_OPTIN_MAGIC (0x5A) 时
     * 采信 raw14_reserved[0] (1=启用, 0=关闭)；旧版 v1.0.7 文件 (reserved[1]==0)
     * 升级后自动回落为默认关闭（纯原厂），防止残留触发偏色。 */
    uint8_t  raw14_mech_single;
    uint8_t  raw14_mech_burst;
    uint8_t  raw14_mech_bracket;
    uint8_t  raw14_silent_single;
    uint8_t  raw14_silent_burst;
    uint8_t  raw14_silent_bracket;
    uint8_t  raw14_reserved[2];
    /* --- v18 追加区：右上角状态浮窗开关与白平衡优化开关 ---
     * temp_reserved[0] 复用为白平衡优化持久化开关（0=关闭/原厂, 1=开启），
     * 保持 v18 文件总长不变且旧配置自动回落为默认关闭。 */
    uint8_t  temp_overlay_enabled; /* 0=关闭（缺省）, 1=开启 */
    uint8_t  temp_reserved[3];     /* [0]=awb_opt_enabled, [1..2]=保留对齐 */
    /* --- v19 追加区：通用按键自定义（短按/长按）+ 独立菜单呼出键 ---
     * 每键 2 个动作 × 2 字节（小端 uint16，完整保留 kind+val）。
     * reserved[0] = 插件菜单呼出键（zvp_remap_key_t）；[1] = 0 短按 / 1 长按。
     * 最后 1 字节为启用魔数，缺省(0)时全部回落为原厂默认，保证旧配置零行为变化。 */
    uint8_t  keyremap[ZVP_RK_COUNT * 4];
    uint8_t  keyremap_magic;       /* 0xA4 = 用户已配置（采信 keyremap[] 与 reserved[0..1]） */
    uint8_t  keyremap_reserved[3]; /* [0]=menu_hotkey_key, [1]=menu_hotkey_long, [2]=保留 */
    /* --- v20 追加区：Fn 联动组合键总开关与 4 个单一动作（W/T/C1/录制键）---
     * combo_acts 与 zvp_remap_combo_t 下标一致；0=未配置。combo_enabled=0 时完全保持旧行为。 */
    uint8_t  combo_enabled;
    uint8_t  combo_reserved[3];
    uint16_t combo_acts[ZVP_COMBO_COUNT];
} zvp_prefs_disk_t;

/* v14=v13+8B, v15=v14+4B, v16=v15+8B, v17=v16+8B, v18=v17+4B, v19=v18+44B, v20=v19+12B(开关4+动作8) */
_Static_assert(sizeof(zvp_prefs_disk_t) == sizeof(zvp_prefs_disk_v13_t) + 88u,
               "v20 prefs must only append 12 bytes after the v19 layout");

static size_t prefs_expected_size_for_version(uint32_t version)
{
    switch (version) {
        case ZVP_PREFS_VERSION_V1: return sizeof(zvp_prefs_disk_v1_t);
        case ZVP_PREFS_VERSION_V2: return sizeof(zvp_prefs_disk_v2_t);
        case ZVP_PREFS_VERSION_V3: return sizeof(zvp_prefs_disk_v3_t);
        case ZVP_PREFS_VERSION_V4: return sizeof(zvp_prefs_disk_v4_t);
        case ZVP_PREFS_VERSION_V5:
        case ZVP_PREFS_VERSION_V6: return sizeof(zvp_prefs_disk_v6_t);
        case ZVP_PREFS_VERSION_V7: return sizeof(zvp_prefs_disk_v7_t);
        case ZVP_PREFS_VERSION_V8: return sizeof(zvp_prefs_disk_v8_t);
        case ZVP_PREFS_VERSION_V9:  return sizeof(zvp_prefs_disk_v9_t);
        case ZVP_PREFS_VERSION_V10:
        case ZVP_PREFS_VERSION_V11: return sizeof(zvp_prefs_disk_v11_t);
        case ZVP_PREFS_VERSION_V12: return sizeof(zvp_prefs_disk_v12_t);
        case ZVP_PREFS_VERSION_V13: return sizeof(zvp_prefs_disk_v13_t);
        case ZVP_PREFS_VERSION_V14: return sizeof(zvp_prefs_disk_t) - 80u;
        case ZVP_PREFS_VERSION_V15: return sizeof(zvp_prefs_disk_t) - 76u;
        case ZVP_PREFS_VERSION_V16: return sizeof(zvp_prefs_disk_t) - 68u;
        case ZVP_PREFS_VERSION_V17: return sizeof(zvp_prefs_disk_t) - 60u;
        case ZVP_PREFS_VERSION_V18: return sizeof(zvp_prefs_disk_t) - 56u;
        case ZVP_PREFS_VERSION_V19: return sizeof(zvp_prefs_disk_t) - 12u;
        case ZVP_PREFS_VERSION:     return sizeof(zvp_prefs_disk_t);
        default:                   return 0u;
    }
}

static bool prefs_is_valid_buf(const zvp_prefs_disk_t *cfg, ssize_t read_len)
{
    if (!cfg || read_len < (ssize_t)sizeof(zvp_prefs_disk_v1_t) || cfg->magic != ZVP_PREFS_MAGIC) {
        return false;
    }
    size_t exp = prefs_expected_size_for_version(cfg->version);
    if (exp == 0u) {
        return false;
    }
    if (cfg->version == ZVP_PREFS_VERSION_V1) {
        return read_len >= (ssize_t)sizeof(zvp_prefs_disk_v1_t);
    }
    return read_len == (ssize_t)exp;
}

void zvp_runtime_save_prefs(void)
{
    if (zvp_runtime_is_power_quiescing()) {
        return;
    }
    zvp_prefs_disk_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    /* 若已有同版本配置文件，先读入保留未编译特性模块的配置域，防止裁剪版保存时清空原配置 */
    int rfd = open(ZVP_PREFS_PATH, O_RDONLY);
    if (rfd >= 0) {
        zvp_prefs_disk_t existing;
        ssize_t rn = read(rfd, &existing, sizeof(existing));
        close(rfd);
        if (rn == (ssize_t)sizeof(existing) &&
            existing.magic == ZVP_PREFS_MAGIC &&
            existing.version == ZVP_PREFS_VERSION) {
            cfg = existing;
        }
    }
    cfg.magic = ZVP_PREFS_MAGIC;
    cfg.version = ZVP_PREFS_VERSION;
#if ZVP_FEAT_WIFI5G
    cfg.wifi5g_enabled = g_rt.wifi.enabled ? 1u : 0u;
    cfg.selected_channel = ZVP_WIFI_CH_AUTO;
    cfg.orig_saved = g_rt.wifi.backup_initialized ? 1u : 0u;
    cfg.orig_nvram_go = g_rt.wifi.orig_nvram_go;
    cfg.orig_nvram_sta = g_rt.wifi.orig_nvram_sta;
    cfg.orig_band_menu = g_rt.wifi.orig_band_menu;
    cfg.orig_ap_ch_band[0] = g_rt.wifi.orig_ap_ch_band[0];
    cfg.orig_ap_ch_band[1] = g_rt.wifi.orig_ap_ch_band[1];
#endif
    cfg.c1_mode = (uint8_t)g_rt.input.c1_mode;
    cfg.auto_flip = g_rt.input.auto_flip ? 1u : 0u;
#if ZVP_FEAT_SOUND
    cfg.shutter_sound_enabled = g_rt.shutter_sound_enabled ? 1u : 0u;
    cfg.mini_widget_enabled = g_rt.mini_widget_enabled ? 1u : 0u;
    snprintf(cfg.sound_name, sizeof(cfg.sound_name), "%s", g_rt.sound.selected_name);
#endif
#if ZVP_FEAT_PB_FOCUS
    cfg.pb_focus_enabled = g_rt.pb_focus_enabled ? 1u : 0u;
#endif
#if ZVP_FEAT_LUT
    cfg.pb_reserved[0] = g_rt.input.edge_swipe_enabled ? 0u : 1u;
#endif
#if ZVP_FEAT_PALETTE || ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
    cfg.pb_reserved[1] = (g_rt.input.fn_long_mode == ZVP_FN_LONG_AWB_LOCK)   ? 6u :
                         (g_rt.input.fn_long_mode == ZVP_FN_LONG_SAFETY)     ? 5u :
                         (g_rt.input.fn_long_mode == ZVP_FN_LONG_POSE_GUIDE) ? 4u :
                         (g_rt.input.fn_long_mode == ZVP_FN_LONG_FILE_SHARE) ? 3u :
                         (g_rt.input.fn_long_mode == ZVP_FN_LONG_LUT)        ? 2u :
                         (g_rt.input.fn_long_mode == ZVP_FN_LONG_PALETTE)    ? 0u : 1u;
#endif
    cfg.pb_reserved[2] = (uint8_t)g_rt.input.sq_action;
#if ZVP_FEAT_ASPECT
    cfg.aspect_enabled = g_rt.aspect.enabled ? 1u : 0u;
    cfg.aspect_preset = g_rt.aspect.preset_idx;
    cfg.aspect_style = (uint8_t)g_rt.aspect.style;
    cfg.aspect_guide = (uint8_t)g_rt.aspect.guide;
    cfg.aspect_par_mode = (uint8_t)g_rt.aspect.par_mode;
#endif
#if ZVP_FEAT_NATIVE_TOUCH
    cfg.aspect_reserved[0] = g_rt.native_menu_touch_enabled ? 0u : 1u;
#endif
    cfg.aspect_reserved[1] = 0u; /* 保留位：原 Wi-Fi 调试 Shell 持久化标志，维持 zvp_prefs.bin 布局兼容 */
#if ZVP_FEAT_PALETTE
    cfg.palette_enabled = g_rt.palette.enabled ? 1u : 0u;
    cfg.palette_mode = (uint8_t)g_rt.palette.mode;
    cfg.palette_style_x10 = g_rt.palette.style_x10;
    cfg.palette_style_y10 = g_rt.palette.style_y10;
    cfg.palette_wb_x10 = g_rt.palette.wb_x10;
    cfg.palette_wb_y10 = g_rt.palette.wb_y10;
#endif
#if ZVP_FEAT_ZOOM_LEVER
    cfg.zoom_w_func = (uint8_t)g_rt.input.zoom_w_func;
    cfg.zoom_t_func = (uint8_t)g_rt.input.zoom_t_func;
    /* v8 kept these bytes zero. A tag also rejects stale reserved bytes. */
    cfg.zoom_reserved[0] = 0xd5u;
    /* bit1（长按中央键开模式拨盘）已废弃：中央键长按统一由「自定义按键」页配置；
     * 保留 bit0 (dial_reverse) 与 bit2..4 (MF 对焦速度) */
    uint8_t mf_spd_code = (uint8_t)((zvp_input_clamp_zoom_focus_speed(g_rt.input.zoom_focus_speed) + 1u) & 7u);
    cfg.zoom_reserved[1] = (g_rt.input.dial_reverse ? 1u : 0u) |
                           (uint8_t)(mf_spd_code << 2);
    cfg.zoom_bk_saved = 0u;
    memset(cfg.zoom_bk_orig, 0, sizeof(cfg.zoom_bk_orig));
    cfg.zoom_bk_reserved[0] = 0u;
    cfg.zoom_bk_v2_magic = ZVP_ZOOM_BK_V2_MAGIC;
    cfg.zoom_bk_written_mask = (uint8_t)(g_rt.zoom_bk.written_mask & ((1u << ZVP_ZOOM_VSLOT_COUNT) - 1u));
    memcpy(cfg.zoom_bk_v2_orig, g_rt.zoom_bk.orig, sizeof(cfg.zoom_bk_v2_orig));
    cfg.zoom_bk_v2_reserved[0] = (uint8_t)((zvp_input_clamp_zoom_focus_speed(g_rt.rack_speed) + 1u) & 7u);
    cfg.zoom_bk_v2_reserved[1] = 0u;
#endif
#if ZVP_FEAT_HIRES
    cfg.hires_mode = (uint8_t)g_rt.hires.mode;
    cfg.opengate_mode = (uint8_t)g_rt.opengate.mode;
    cfg.hires_reserved[0] = g_rt.hires_trial_armed ? ZVP_HIRES_TRIAL_FLAG_PENDING : 0u;
    cfg.hires_reserved[1] = 0u;
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    cfg.safety_preset = (uint8_t)g_rt.safety.preset;
    cfg.safety_steady_idx = g_rt.safety.steady_speed_idx;
    cfg.safety_action_idx = g_rt.safety.action_speed_idx;
    cfg.safety_manual_focal_idx = g_rt.safety.manual_focal_idx;
    cfg.safety_mult_idx = g_rt.safety.mult_idx;
    cfg.safety_crop_15x = g_rt.safety.crop_15x ? 1u : 0u;
    cfg.safety_unused_movie_en = 0u;
    cfg.safety_unused_movie_idx = 0u;
    cfg.safety_hotkey = (uint8_t)g_rt.safety.hotkey;
#endif
#if ZVP_FEAT_FOCUS_BRACKET
    cfg.fb_shot_count = g_rt.fb.cfg.shot_count;
    cfg.fb_step_size = g_rt.fb.cfg.step_size;
    cfg.fb_direction = (uint8_t)g_rt.fb.cfg.direction;
    cfg.fb_settle_ms = g_rt.fb.cfg.settle_ms;
    cfg.fb_focus_method = (uint8_t)g_rt.fb.cfg.focus_method;
    cfg.fb_shutter_mode = (uint8_t)g_rt.fb.cfg.shutter_mode;
    cfg.fb_auto_switch_mf = g_rt.fb.cfg.auto_switch_mf ? 1u : 0u;
#endif
#if ZVP_FEAT_FILM_BRACKET
    /* 仅持久化 A/B/C 槽位选择；武装开关绝不跨开机持久化 */
    cfg.fbrk_slot_a = g_rt.fbrk.cfg.slot_a;
    cfg.fbrk_slot_b = g_rt.fbrk.cfg.slot_b;
    cfg.fbrk_slot_c = g_rt.fbrk.cfg.slot_c;
#endif
#if ZVP_FEAT_DOUBLE_EXP
    /* 仅持久化混合/透明度/画质配置；武装开关绝不跨开机持久化。
     * dexp_reserved[0]: bit7=1 时低 7 位为自定义透明度百分比 (0..100)。 */
    cfg.dexp_blend_mode = g_rt.dexp.cfg.blend_mode;
    cfg.dexp_ghost_alpha = g_rt.dexp.cfg.ghost_alpha;
    cfg.dexp_quality = g_rt.dexp.cfg.quality;
    cfg.dexp_reserved[0] = (uint8_t)(0x80u | (g_rt.dexp.cfg.ghost_alpha_pct <= 100u
                                                  ? g_rt.dexp.cfg.ghost_alpha_pct
                                                  : 40u));
#endif
#if ZVP_FEAT_POSE_GUIDE
    /* 仅持久化外观与操作选项；开启开关绝不跨开机持久化。
     * pose_reserved[1] V2 编码 (bit7=0x80 魔数):
     *   bits 0..2: rot_mode (0=自动, 1..4=0/90/180/270)
     *   bit  3   : rocker_switch 关闭标志 (0=开, 1=关)
     *   bit  4   : param_fade 关闭标志 (0=开, 1=关) */
    cfg.pose_color = g_rt.pose.cfg.color;
    cfg.pose_alpha = g_rt.pose.cfg.alpha;
    cfg.pose_mirror = g_rt.pose.cfg.mirror;
    cfg.pose_portrait = g_rt.pose.cfg.portrait;
    cfg.pose_outline = g_rt.pose.cfg.outline;
    cfg.pose_sel_idx = g_rt.pose.cfg.sel_idx;
    cfg.pose_reserved[0] = g_rt.input.pose_edge_swipe_enabled ? 0u : 1u;
    cfg.pose_reserved[1] = (uint8_t)(0x80u |
                                     (g_rt.pose.cfg.rot_mode & 0x07u) |
                                     (g_rt.pose.cfg.rocker_switch ? 0u : 0x08u) |
                                     (g_rt.pose.cfg.param_fade ? 0u : 0x10u));
#endif
#if ZVP_ENABLE_RAW14_PATCH
    cfg.raw14_mech_single    = g_rt.raw14.mech_single ? 1u : 0u;
    cfg.raw14_mech_burst     = g_rt.raw14.mech_burst ? 1u : 0u;
    cfg.raw14_mech_bracket   = g_rt.raw14.mech_bracket ? 1u : 0u;
    cfg.raw14_silent_single  = 0u;
    cfg.raw14_silent_burst   = 0u;
    cfg.raw14_silent_bracket = 0u;
    cfg.raw14_reserved[0]    = g_rt.raw14.enabled ? 1u : 0u;
    cfg.raw14_reserved[1]    = ZVP_RAW14_PREFS_OPTIN_MAGIC;
#endif
    cfg.temp_overlay_enabled = g_rt.temp_display_enabled ? 1u : 0u;
#if ZVP_ENABLE_AWB_PATCH
    cfg.temp_reserved[0]     = (g_rt.awb_opt_level < (uint8_t)ZVP_AWB_LEVEL_COUNT)
                                   ? g_rt.awb_opt_level
                                   : (g_rt.awb_opt_enabled ? (uint8_t)ZVP_AWB_LEVEL_SOFT : 0u);
#endif
    cfg.temp_reserved[1]     = g_rt.badge_hide_mask;
    cfg.temp_reserved[2]     = (uint8_t)g_rt.input.del_action;
    /* v19: 通用按键自定义配置（每键短/长按各 16 位）+ 插件菜单呼出键；无自定义时不写魔数 */
    {
        bool any = false;
        for (int i = 0; i < (int)ZVP_RK_COUNT; ++i) {
            uint16_t s = g_rt.input.remap_cfg.keys[i].short_act;
            uint16_t l = g_rt.input.remap_cfg.keys[i].long_act;
            cfg.keyremap[i * 4 + 0] = ZVP_KEYREMAP_LO(s);
            cfg.keyremap[i * 4 + 1] = ZVP_KEYREMAP_HI(s);
            cfg.keyremap[i * 4 + 2] = ZVP_KEYREMAP_LO(l);
            cfg.keyremap[i * 4 + 3] = ZVP_KEYREMAP_HI(l);
            if (s != 0u || l != 0u) any = true;
        }
        cfg.keyremap_reserved[0] = g_rt.input.remap_cfg.menu_hotkey_key;
        cfg.keyremap_reserved[1] = g_rt.input.remap_cfg.menu_hotkey_long ? 1u : 0u;
        cfg.keyremap_reserved[2] = 0u;
        cfg.keyremap_magic = any ? ZVP_KEYREMAP_MAGIC : 0u;
    }
    /* v20: 组合键总开关与 4 个单一动作（独立于 keyremap 魔数，哪怕只配了组合键也保存） */
    cfg.combo_enabled = g_rt.input.remap_cfg.combo_enabled ? 1u : 0u;
    cfg.combo_reserved[0] = 0u;
    cfg.combo_reserved[1] = 0u;
    cfg.combo_reserved[2] = 0u;
    for (int ci = 0; ci < (int)ZVP_COMBO_COUNT; ++ci) {
        cfg.combo_acts[ci] = g_rt.input.remap_cfg.combo_acts[ci];
    }

    int fd = open(ZVP_PREFS_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        (void)write(fd, &cfg, sizeof(cfg));
#if ZVP_FEAT_HIRES
        if (g_rt.hires_trial_armed) {
            (void)fsync(fd);
        }
#endif
        close(fd);
    }
}

#if ZVP_FEAT_HIRES
void zvp_runtime_arm_hires_trial(uint64_t now_ms)
{
    g_rt.hires_trial_armed = true;
    g_rt.hires_trial_armed_ms = now_ms;
    zvp_runtime_save_prefs();
}

void zvp_runtime_clear_hires_trial(const char *reason)
{
    if (!g_rt.hires_trial_armed) {
        return;
    }
    g_rt.hires_trial_armed = false;
    g_rt.hires_trial_armed_ms = 0u;
    zvp_runtime_save_prefs();
    zvp_logf("[hires] trial guard cleared (%s)", reason ? reason : "?");
}
#endif

void zvp_runtime_reset_prefs(void)
{
    (void)unlink(ZVP_PREFS_PATH);
#if ZVP_FEAT_SOUND
    (void)unlink(ZVP_SOUND_ACTIVE_BIN_PATH);
#endif
}

static void sync_zoom_before_write_cb(void *user_data)
{
    (void)user_data;
    zvp_runtime_save_prefs();
}

int zvp_runtime_sync_zoom_backup(void)
{
    uint8_t prev_mask = g_rt.zoom_bk.written_mask;
    bool prefs_dirty = false;
    zvp_wifi5g_platform_ops_t wops;
    zvp_bridge_init_platform(&wops, NULL);
    int err = zvp_zoom_sync_slots_keymap(&wops,
                                         g_rt.input.zoom_w_func,
                                         g_rt.input.zoom_t_func,
                                         &g_rt.input.remap_cfg,
                                         &g_rt.zoom_bk,
                                         sync_zoom_before_write_cb,
                                         NULL,
                                         &prefs_dirty);
    if (prefs_dirty) {
        zvp_runtime_save_prefs();
    }
    /* 同步解析结果到运行时配置：按键/组合键绑定的原厂功能重放实际使用的键码
     * （可分配功能走虚拟槽键码，实体键直接物理键码；无可用槽位时为 0） */
    zvp_zoom_slot_plan_t plan;
    zvp_zoom_build_slot_plan_keymap(g_rt.input.zoom_w_func, g_rt.input.zoom_t_func,
                                    &g_rt.input.remap_cfg, &plan);
    memcpy(g_rt.input.remap_cfg.stock_replay_kc, plan.remap_stock_kc,
           sizeof(plan.remap_stock_kc));
    g_rt.input.remap_cfg.stock_kc_ready = true;
    if (prev_mask != g_rt.zoom_bk.written_mask || g_rt.zoom_bk.written_mask != 0u || err != 0 ||
        plan.remap_stock_kc[ZVP_RSF_ISO] != 0u || plan.remap_stock_kc[ZVP_RSF_EXP_FOCUS] != 0u) {
        zvp_logf("zoom_bk sync: w_kc=0x%x t_kc=0x%x used=0x%x wmask=0x%x orig=(%02x/%02x,%02x/%02x) kc(ISO=0x%x,WB=0x%x,AEL=0x%x,EXP=0x%x) rc=%d",
                 (unsigned)plan.w_keycode, (unsigned)plan.t_keycode,
                 (unsigned)plan.vslot_used, (unsigned)g_rt.zoom_bk.written_mask,
                 g_rt.zoom_bk.orig[0], g_rt.zoom_bk.orig[1],
                 g_rt.zoom_bk.orig[2], g_rt.zoom_bk.orig[3],
                 (unsigned)plan.remap_stock_kc[ZVP_RSF_ISO],
                 (unsigned)plan.remap_stock_kc[ZVP_RSF_WB],
                 (unsigned)plan.remap_stock_kc[ZVP_RSF_AEL],
                 (unsigned)plan.remap_stock_kc[ZVP_RSF_EXP_FOCUS], err);
    }
    return err;
}

/* ============================================================================
 * 虚拟模式拨盘运行时（仅 UI 主线程）：复用原厂曝光模式模型读写与原厂视图状态位
 * ========================================================================== */
#if ZVP_FEAT_ZOOM_LEVER
#define ZVP_DIAL_COMMIT_IDLE_MS 500u /* 照片档位提交前要求的停手时间 */
/*
 * 离开 iAuto 时先提交当前类别的原厂 Shoot Mode 菜单项，由原厂更新备份并重开拍摄视图。
 * 照片模式在自动与 P/A/S/M 之间换类时，原厂重新启动成像引擎（ObjCamera 0x7502/0x7500），
 * 引擎回报完成后相机按备份切到目标档，getter 从 iAuto 的 6 变为目标（QEMU r135，无需
 * setter）。完成前 ModelCamera 处于 neutral，丢弃曝光和 PP 写入（r132/r134/r135）。
 * 因此提交后只等 getter：
 *  - getter 读到目标即完成；若 getter 从提交起就是目标，至少等 ZVP_DIAL_LEAVE_SETTLE_MS；
 *  - getter 已变成别的值（引擎就绪但档位不对），或提交后 ZVP_DIAL_LEAVE_FALLBACK_MS 仍未变，
 *    才调用 setter 补写，两次间隔 ZVP_DIAL_LEAVE_RETRY_MS；
 *  - 提交后 ZVP_DIAL_LEAVE_WINDOW_MS 仍未到位则放弃，之后照实报告 getter。
 * 完成之前一直报告 AUTO，驱动据此等待，数字档的 PP 也等离开完成再写。
 */
#define ZVP_DIAL_LEAVE_FIRST_MS 150u
#define ZVP_DIAL_LEAVE_SETTLE_MS 600u
#define ZVP_DIAL_LEAVE_FALLBACK_MS 2500u
#define ZVP_DIAL_LEAVE_RETRY_MS 700u
#define ZVP_DIAL_LEAVE_WINDOW_MS 10000u
#define ZVP_DIAL_NATIVE_IAUTO 6

/* 统一解析当前拍摄类别：优先采信原厂 0x01071D27 备份值；
 * 若 FW 2.03 等场景下 backupRead 失败或与 movie_mode 不一致，在 ss->valid 时
 * 按 ss->movie_mode 兜底推导 STILL/MOVIE，避免 env.category 恒为 UNKNOWN (#156)。 */
static bool mode_dial_resolve_category(const zvp_shoot_state_t *ss,
                                       uint8_t *out_category,
                                       bool *out_bk_ok,
                                       bool *out_mismatch,
                                       uint8_t *out_bk_cat)
{
    if (out_category) *out_category = ZVP_DIAL_CATEGORY_UNKNOWN;
    if (out_bk_ok) *out_bk_ok = false;
    if (out_mismatch) *out_mismatch = false;
    if (out_bk_cat) *out_bk_cat = ZVP_DIAL_CATEGORY_UNKNOWN;

    uint8_t bk_cat = ZVP_DIAL_CATEGORY_UNKNOWN;
    bool bk_ok = zvp_bridge_shoot_category_read(&bk_cat);
    if (out_bk_ok) *out_bk_ok = bk_ok;
    if (out_bk_cat) *out_bk_cat = bk_cat;

    if (ss && ss->valid) {
        bool consistent = bk_ok && (ss->movie_mode == (bk_cat != ZVP_DIAL_CATEGORY_STILL));
        if (out_mismatch) *out_mismatch = bk_ok && !consistent;
        uint8_t resolved = consistent
                               ? bk_cat
                               : (ss->movie_mode ? ZVP_DIAL_CATEGORY_MOVIE
                                                 : ZVP_DIAL_CATEGORY_STILL);
        if (out_category) *out_category = resolved;
        return true;
    }
    if (bk_ok) {
        if (out_category) *out_category = bk_cat;
        return true;
    }
    return false;
}

static bool mode_dial_read_raw(void *user, int32_t *out_raw)
{
    (void)user;
    if (!zvp_bridge_exp_mode_read(out_raw)) {
        return false;
    }
    /* The backup changes before the engine. Confirm AUTO after the model
     * reports its Intelligent Auto exposure value. */
    zvp_shoot_state_t ss = {0};
    zvp_bridge_read_shoot_state(&ss);
    uint8_t category = ZVP_DIAL_CATEGORY_UNKNOWN;
    bool iauto = false;
    if (mode_dial_resolve_category(&ss, &category, NULL, NULL, NULL) &&
        ((g_rt.mode_dial_leave_raw != 0 && g_rt.mode_dial_leave_category == category) ||
         (*out_raw == ZVP_DIAL_NATIVE_IAUTO &&
          zvp_bridge_shoot_iauto_read(category, &iauto) && iauto))) {
        *out_raw = ZVP_EXP_CODE_IAUTO;
    }
    return true;
}

static bool mode_dial_apply_raw(void *user, int32_t raw)
{
    (void)user;
    zvp_shoot_state_t ss = {0};
    zvp_bridge_read_shoot_state(&ss);
    uint8_t category = ZVP_DIAL_CATEGORY_UNKNOWN;
    bool bk_ok = false;
    bool mismatch = false;
    if (!mode_dial_resolve_category(&ss, &category, &bk_ok, &mismatch, NULL)) {
        return false;
    }
    if (raw == ZVP_EXP_CODE_IAUTO) {
        /* iAuto 提交涉及照片/视频/S&Q 区分，要求真实备份值一致 */
        if (!bk_ok || mismatch) {
            return false;
        }
        int rc = zvp_bridge_shoot_auto_commit(category);
        zvp_logf("[mode_dial] iauto commit category=%u rc=%d", (unsigned)category, rc);
        if (rc >= 0) {
            g_rt.mode_dial_commit_raw = 0;
            g_rt.mode_dial_leave_raw = 0;
            zvp_mode_dial_set_apply_timeout(&g_rt.mode_dial.dial, ZVP_DIAL_LEAVE_WINDOW_MS);
        }
        return rc >= 0;
    }
    /* 离开 iAuto（或离开途中改选）：经原厂提交回到 P/A/S/M，由
     * mode_dial_leave_iauto_step 等 getter 到位（见 ZVP_DIAL_LEAVE_FIRST_MS） */
    bool iauto = false;
    if ((g_rt.mode_dial_leave_raw != 0 && g_rt.mode_dial_leave_category == category) ||
        (zvp_bridge_shoot_iauto_read(category, &iauto) && iauto)) {
        int32_t from = 0;
        if (!zvp_bridge_exp_mode_read(&from)) {
            from = 0;
        }
        int rc = zvp_bridge_shoot_pasm_commit(category, raw);
        zvp_logf("[mode_dial] leave iauto raw=%d from=%d rc=%d", (int)raw, (int)from, rc);
        if (rc < 0) {
            g_rt.mode_dial_leave_raw = 0;
            return false;
        }
        g_rt.mode_dial_commit_raw = 0;
        g_rt.mode_dial_leave_raw = raw;
        g_rt.mode_dial_leave_category = category;
        g_rt.mode_dial_leave_from = from;
        g_rt.mode_dial_leave_ms = zvp_monotonic_ms();
        g_rt.mode_dial_leave_tries = 0u;
        /* Category changes restart the engine. Keep this request alive
         * through that restart, then allow the usual readback budget for PP. */
        zvp_mode_dial_set_apply_timeout(&g_rt.mode_dial.dial,
                                        ZVP_DIAL_LEAVE_WINDOW_MS + ZVP_DIAL_TIMEOUT_MS);
        return true;
    }
    int32_t before = 0;
    int32_t after = 0;
    (void)zvp_bridge_exp_mode_read(&before);
    bool ok = zvp_bridge_exp_mode_apply(raw);
    (void)zvp_bridge_exp_mode_read(&after);
    zvp_logf("[mode_dial] apply raw %d -> %d ok=%d readback=%d",
             (int)before, (int)raw, ok ? 1 : 0, (int)after);
    if (ok && category == ZVP_DIAL_CATEGORY_STILL) {
        g_rt.mode_dial_commit_raw = raw; /* 读回到位后再经原厂提交对齐照片视图 */
    }
    return ok;
}

/* 离开 iAuto 后等 getter 到位（见 ZVP_DIAL_LEAVE_FIRST_MS）。超出时间窗放弃，之后 getter
 * 照实报告，驱动按超时与迟到确认处理。离开待机或切换拍摄类别时取消。 */
static void mode_dial_leave_iauto_step(uint64_t now, const zvp_mode_dial_env_t *env)
{
    int32_t raw = g_rt.mode_dial_leave_raw;
    if (raw == 0) {
        return;
    }
    if (!env->standby || env->category != g_rt.mode_dial_leave_category) {
        g_rt.mode_dial_leave_raw = 0;
        zvp_logf("[mode_dial] leave iauto raw=%d dropped", (int)raw);
        return;
    }
    uint64_t elapsed = now >= g_rt.mode_dial_leave_ms ? now - g_rt.mode_dial_leave_ms : 0u;
    if (elapsed < ZVP_DIAL_LEAVE_FIRST_MS) {
        return;
    }
    int32_t before = 0;
    bool readable = zvp_bridge_exp_mode_read(&before);
    if (readable && before == raw) {
        /* getter 从别的值变成目标，或 setter 被接受，说明引擎已就绪；getter 从提交起就是
         * 目标时无从判断，至少等稳定时间 */
        if (g_rt.mode_dial_leave_from != raw || g_rt.mode_dial_leave_tries > 0u ||
            elapsed >= ZVP_DIAL_LEAVE_SETTLE_MS) {
            g_rt.mode_dial_leave_raw = 0;
            zvp_logf("[mode_dial] leave iauto raw=%d done tries=%u after=%llums", (int)raw,
                     (unsigned)g_rt.mode_dial_leave_tries, (unsigned long long)elapsed);
        }
        return;
    }
    if (elapsed >= ZVP_DIAL_LEAVE_WINDOW_MS) {
        g_rt.mode_dial_leave_raw = 0;
        zvp_logf("[mode_dial] leave iauto raw=%d gave up tries=%u readback=%d", (int)raw,
                 (unsigned)g_rt.mode_dial_leave_tries, (int)before);
        return;
    }
    /* getter 未变：引擎仍在换类，setter 会被丢弃，等原厂提交自己生效 */
    bool unchanged = !readable || before == g_rt.mode_dial_leave_from;
    if (unchanged && elapsed < ZVP_DIAL_LEAVE_FALLBACK_MS) {
        return;
    }
    if (g_rt.mode_dial_leave_tries > 0u &&
        now - g_rt.mode_dial_leave_try_ms < ZVP_DIAL_LEAVE_RETRY_MS) {
        return;
    }
    bool ok = zvp_bridge_exp_mode_apply(raw);
    if (g_rt.mode_dial_leave_tries < UINT8_MAX) {
        g_rt.mode_dial_leave_tries++;
    }
    g_rt.mode_dial_leave_try_ms = now;
    int32_t after = 0;
    (void)zvp_bridge_exp_mode_read(&after);
    zvp_logf("[mode_dial] leave iauto setter raw=%d try=%u ok=%d readback %d -> %d at=%llums",
             (int)raw, (unsigned)g_rt.mode_dial_leave_tries, ok ? 1 : 0, (int)before, (int)after,
             (unsigned long long)elapsed);
}

static bool mode_dial_read_category(void *user, uint8_t *out_category)
{
    (void)user;
    /* 与 runtime_step_mode_dial() 共用同一解析与兜底逻辑，避免二次复查把 ready 打回 0 (#156) */
    zvp_shoot_state_t ss = {0};
    zvp_bridge_read_shoot_state(&ss);
    return mode_dial_resolve_category(&ss, out_category, NULL, NULL, NULL);
}

static bool mode_dial_read_pp(void *user, int *out_pp)
{
    (void)user;
    return zvp_bridge_picture_profile_read(out_pp);
}

static bool mode_dial_apply_pp(void *user, int pp)
{
    (void)user;
    bool queued = zvp_bridge_picture_profile_apply(pp);
    zvp_logf("[mode_dial] apply PP=%d queued=%d", pp, queued);
    return queued;
}

static void runtime_step_mode_dial(uint64_t now, bool *io_render_now)
{
    zvp_input_state_t *in = &g_rt.input;
    in->movie_recording = zvp_capture_probe_movie_recording();
    bool rocker = (in->zoom_w_func == ZVP_ZOOM_FUNC_MODE_DIAL ||
                   in->zoom_t_func == ZVP_ZOOM_FUNC_MODE_DIAL);
    /* 中央键长按已统一交给「自定义按键」页：只要任意按键/组合键映射了模式拨盘，
     * 就保持拨盘状态轮询；旧的 dial_center_ready 中央键深度机制不再启用。 */
    bool keymap_dial = zvp_key_remap_uses_mode_dial(&in->remap_cfg);
    bool enabled = rocker || keymap_dial;
    if (__atomic_load_n(&in->dial_center_ready, __ATOMIC_ACQUIRE))
        zvp_input_set_center_ready(in, false);
    /* 确认后拨盘立即收起，写入与读回在后台继续，期间也要每帧推进 */
    bool busy = in->mode_dial_visible || g_rt.mode_dial.dial.phase != ZVP_DIAL_HIDDEN ||
                zvp_input_center_pending(in) ||
                zvp_mode_dial_queue_pending(&g_rt.mode_dial_events) ||
                in->mode_dial_w.down || in->mode_dial_t.down;
    if (!enabled && !busy && !in->mode_dial_ready) {
        g_rt.mode_dial_leave_raw = 0;
        return; /* 功能关闭且无在途手势：不轮询原厂状态 */
    }
    /* 空闲时 80ms 轮询一次待机状态；拨盘可见或有手势时每帧推进 */
    if (!busy && g_rt.mode_dial_last_poll_ms != 0u && now >= g_rt.mode_dial_last_poll_ms &&
        (now - g_rt.mode_dial_last_poll_ms) < 80u) {
        return;
    }
    g_rt.mode_dial_last_poll_ms = now;

    bool avail = enabled && zvp_bridge_exp_mode_available();
    /* 原厂提交函数校验通过后才为照片和视频启用 AUTO。 */
    static bool s_auto_scene = false;
    if (avail && !s_auto_scene && zvp_bridge_shoot_auto_available()) {
        zvp_mode_dial_scene_t scenes[ZVP_DIAL_MODE_COUNT];
        zvp_mode_dial_default_scenes(scenes);
        scenes[ZVP_DIAL_AUTO].exposure_raw = ZVP_EXP_CODE_IAUTO;
        zvp_mode_dial_driver_set_scenes(&g_rt.mode_dial, scenes);
        s_auto_scene = true;
        zvp_logf("[mode_dial] photo and movie AUTO enabled (stock Shoot Mode commit)");
    }
    zvp_mode_dial_env_t env = {.enabled = avail};
    zvp_shoot_state_t ss = {0};
    bool bk_ok = false;
    bool cat_mismatch = false;
    uint8_t bk_cat = ZVP_DIAL_CATEGORY_UNKNOWN;
    if (avail) {
        zvp_bridge_read_shoot_state(&ss);
        env.interrupted = !ss.valid || ss.playback || ss.recording ||
                          zvp_capture_probe_movie_recording() ||
                          in->menu_visible || in->lut_drawer_open ||
                          zvp_runtime_is_power_quiescing();
        uint8_t resolved_cat = ZVP_DIAL_CATEGORY_UNKNOWN;
        if (mode_dial_resolve_category(&ss, &resolved_cat, &bk_ok, &cat_mismatch, &bk_cat)) {
            env.category = resolved_cat;
        }
        if (ss.valid && (!bk_ok || cat_mismatch)) {
            static uint8_t s_last_fb_sig = 0xFFu;
            uint8_t fb_sig = (uint8_t)((bk_ok ? 1u : 0u) | (cat_mismatch ? 2u : 0u) |
                                       ((bk_cat & 3u) << 2) | (ss.movie_mode ? 16u : 0u));
            if (fb_sig != s_last_fb_sig) {
                s_last_fb_sig = fb_sig;
                zvp_logf("[mode_dial] category fallback: bk_ok=%d mismatch=%d bk_cat=%u mv=%d -> cat=%u",
                         bk_ok ? 1 : 0, cat_mismatch ? 1 : 0, (unsigned)bk_cat,
                         ss.movie_mode ? 1 : 0, (unsigned)env.category);
            }
        }
        env.standby = !env.interrupted && !ss.camera_menu &&
                      env.category != ZVP_DIAL_CATEGORY_UNKNOWN;
    }

    mode_dial_leave_iauto_step(now, &env);
    if (env.category == ZVP_DIAL_CATEGORY_MOVIE || env.category == ZVP_DIAL_CATEGORY_SQ) {
        g_rt.mode_dial_commit_raw = 0;
    }

    bool was_visible = in->mode_dial_visible;
    bool was_ready = in->mode_dial_ready;
    zvp_mode_dial_step_result_t res;
    if (__atomic_load_n(&in->dial_center_ready, __ATOMIC_ACQUIRE))
        zvp_input_set_center_ready(in, false);
    zvp_mode_dial_driver_step(&g_rt.mode_dial, &env, &g_rt.mode_dial_events, now, &res);
    const zvp_mode_dial_phase_t phase = g_rt.mode_dial.dial.phase;
    zvp_input_set_mode_dial_ready(in, rocker && res.ready);
    /* 后台写入期间保留中央键和 MENU，防止打断曝光与 PP 的连续写入。
     * 确认完成后即可再次长按打开。 */
    zvp_input_set_center_ready(in, false);
    /* Both physical dials belong to a center-key session: the rear wheel turns
     * the disc, the top dial the PP strip. Once W/T takes over, both return to
     * the stock functions and the strip keeps the PP already chosen. After the
     * confirm (and during a rejection) they turn the stock settings again. */
    __atomic_store_n(&in->dial_wheel_active,
                     res.visible && g_rt.mode_dial.dial.wheel && phase == ZVP_DIAL_SELECTING,
                     __ATOMIC_RELEASE);
    zvp_input_set_mode_dial_visible(in, res.visible);
    zvp_input_set_mode_dial_applying(in, phase == ZVP_DIAL_APPLYING);
    if (res.ready && !busy && !res.visible) {
        zvp_ui_prepare_mode_dial(&g_rt.ui);
    }

    if (in->mode_dial_ready != was_ready) {
        static uint32_t s_ready_logs = 0u;
        if (s_ready_logs < 64u) {
            s_ready_logs++;
            zvp_logf("[mode_dial] ready=%d en=%d avail=%d standby=%d intr=%d cat=%u bk_ok=%d "
                     "mismatch=%d menu=%d pb=%d mv=%d rec=%d raw=%d gen=%u",
                     in->mode_dial_ready ? 1 : 0, enabled ? 1 : 0, avail ? 1 : 0,
                     env.standby ? 1 : 0, env.interrupted ? 1 : 0, (unsigned)env.category,
                     bk_ok ? 1 : 0, cat_mismatch ? 1 : 0,
                     ss.camera_menu ? 1 : 0, ss.playback ? 1 : 0, ss.movie_mode ? 1 : 0,
                     ss.recording ? 1 : 0, (int)g_rt.mode_dial.last_raw,
                     (unsigned)g_rt.mode_dial.generation);
        }
    }
    if (res.applied || res.confirmed) {
        zvp_logf("[mode_dial] %s mode=%d raw=%d pp=%d strip_pp=%d applies=%u confirms=%u fails=%u",
                 res.confirmed ? "confirmed" : "applying",
                 (int)g_rt.mode_dial.dial.actual, (int)g_rt.mode_dial.last_raw,
                 g_rt.mode_dial.last_pp, (int)g_rt.mode_dial.pending.picture_profile,
                 (unsigned)g_rt.mode_dial.applies, (unsigned)g_rt.mode_dial.confirms,
                 (unsigned)g_rt.mode_dial.apply_failures);
    }
    /*
     * 照片类别：原厂读回确认后，经原厂 Shoot Mode 提交（与菜单同一函数）对齐备份
     * 0x010708bf 和照片视图参数，左上角模式图标随之更新。备份已是该档位时不调用。
     * 视频与 S&Q 的视图实时读取曝光值，不走这里。读回可能在拨盘超时收起后才到
     * （QEMU r125 的 P→A），所以按本插件写入的目标值等待，读回等于目标时提交一次；
     * 用户已转向别的档位时，新的写入会替换目标。提交会重开照片视图，因此等用户停手：
     * 拨盘已收起、拨杆已松开、队列为空且持续 ZVP_DIAL_COMMIT_IDLE_MS，连续拨动时只
     * 重开一次，也不在用户继续操作时重开。R208 起拨盘在确认时即收起，拨轮随即交还原厂，
     * 所以原厂拨轮或机顶拨盘的转动同样算作操作，不在转动中途重开视图。
     */
    uint32_t turned = __atomic_load_n(&g_rt.mode_dial_stock_turn_ms, __ATOMIC_RELAXED);
    if (res.visible || in->mode_dial_w.down || in->mode_dial_t.down ||
        zvp_mode_dial_queue_pending(&g_rt.mode_dial_events) ||
        (turned != 0u && (uint32_t)now - turned < ZVP_DIAL_COMMIT_IDLE_MS)) {
        g_rt.mode_dial_active_ms = now;
    }
    {
        int32_t target = g_rt.mode_dial_commit_raw;
        if (target != 0 && now >= g_rt.mode_dial_active_ms &&
            now - g_rt.mode_dial_active_ms >= ZVP_DIAL_COMMIT_IDLE_MS && env.standby &&
            env.category == ZVP_DIAL_CATEGORY_STILL && g_rt.mode_dial.last_raw == target) {
            g_rt.mode_dial_commit_raw = 0;
            if (target >= ZVP_EXP_RAW_P && target <= ZVP_EXP_RAW_M) {
                int commit = zvp_bridge_shoot_pasm_commit(ZVP_DIAL_CATEGORY_STILL, target);
                zvp_logf("[mode_dial] still commit raw=%d rc=%d", (int)target, commit);
            }
        }
    }

    static int32_t s_last_rot = 0;
    static int s_last_phase = -1;
    static int s_last_candidate = -1;
    static int s_last_actual = -1;
    static uint8_t s_last_writable = 0u;
    static int32_t s_last_pp_pos = -1;
    static int s_last_pp = -2;
    if (res.visible != was_visible) {
        zvp_ui_sync_overlay(&g_rt.ui);
        s_last_phase = -1;
        *io_render_now = true;
    } else if (res.visible) {
        /* 仅在旋转动画或状态变化时重绘拨盘，静止帧不触发 LVGL 失效 */
        const zvp_mode_dial_t *d = &g_rt.mode_dial.dial;
        int32_t rot = zvp_mode_dial_rotation(d, now);
        int32_t pp_pos = d->pp_strip ? zvp_mode_dial_pp_position(d, now) : -1;
        int pp_state = d->pp_strip ? (d->pp_actual + 1) * 2 + (zvp_mode_dial_pp_enabled(d) ? 1 : 0) : -1;
        if (rot != s_last_rot || (int)d->phase != s_last_phase ||
            (int)d->candidate != s_last_candidate || (int)d->actual != s_last_actual ||
            d->writable != s_last_writable || pp_pos != s_last_pp_pos || pp_state != s_last_pp) {
            s_last_rot = rot;
            s_last_phase = (int)d->phase;
            s_last_candidate = (int)d->candidate;
            s_last_actual = (int)d->actual;
            s_last_writable = d->writable;
            s_last_pp_pos = pp_pos;
            s_last_pp = pp_state;
            zvp_ui_sync_mode_dial(&g_rt.ui, now);
            *io_render_now = true;
        }
    }
}
#endif /* ZVP_FEAT_ZOOM_LEVER */

int zvp_runtime_full_reset_cb(void *user_data)
{
    zvp_runtime_t *rt = (zvp_runtime_t *)user_data;
    if (!rt) {
        return -1;
    }

    int first_err = 0;
    zvp_ui_reset_state(&rt->ui);
    /* 温度浮窗属于系统页设置，不在任何模块 reset_factory 内，这里统一归零 */
    rt->temp_display_enabled = false;
#if ZVP_FEAT_HIRES
    {
        int movie_rc = zvp_bridge_restore_movie_rec_snapshot();
        rt->movie_sync_rc = movie_rc;
        if (movie_rc < 0) {
            zvp_logf("全量安全复位: 录像 Backup 还原未完成 rc=%d（录制中请停录后重试）", movie_rc);
            first_err = movie_rc;
        }
    }
#endif

    size_t mod_cnt = 0u;
    const zvp_module_t *const *mods = zvp_modules_get(&mod_cnt);
    for (size_t i = 0u; i < mod_cnt; ++i) {
        if (mods[i]->reset_factory) {
            int rc = mods[i]->reset_factory(rt);
            if (rc != 0) {
                zvp_logf("全量安全复位模块失败: mod=%s rc=%d", mods[i]->name, rc);
                if (first_err == 0) {
                    first_err = rc;
                }
            }
        }
    }

    /* prefs 与缓存文件删除由 zvp_recovery 的 post_success_cb 在全部成功后执行：
     * 部分失败时保留 prefs，避免丢失其中的原厂 Wi-Fi / 缩放 Backup 备份字段 */
    zvp_ui_sync_overlay(&rt->ui);
    if (first_err != 0) {
        return -1;
    }
    zvp_logf("全量安全复位完成: 已清除全部内核/内存修改、配置与持久化文件");
    return 0;
}

#if ZVP_FEAT_HIRES
/* 本次开机是否已从持久化快照回滚上次遗留的录像 Backup（Issue #115） */
static bool s_movie_boot_recovered = false;
#endif

static void load_prefs_and_apply(void)
{
    int fd = open(ZVP_PREFS_PATH, O_RDONLY);
    if (fd < 0) {
        return;
    }
    zvp_prefs_disk_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    ssize_t n = read(fd, &cfg, sizeof(cfg));
    close(fd);
    if (!prefs_is_valid_buf(&cfg, n)) {
        return;
    }
#if ZVP_FEAT_HIRES
    bool need_resave_prefs = false;
#endif

    zvp_input_set_c1_mode(&g_rt.input,
                          (cfg.c1_mode == (uint8_t)ZVP_C1_MODE_LONG_PRESS)
                              ? ZVP_C1_MODE_LONG_PRESS
                              : ZVP_C1_MODE_SHORT_EXCLUSIVE);
    zvp_input_set_auto_flip(&g_rt.input, cfg.auto_flip != 0u);

#if ZVP_FEAT_WIFI5G
    if (cfg.orig_saved) {
        if (cfg.orig_nvram_go >= 1u && cfg.orig_nvram_go <= 26u) {
            g_rt.wifi.orig_nvram_go = cfg.orig_nvram_go;
        }
        if (cfg.orig_nvram_sta >= 1u && cfg.orig_nvram_sta <= 26u) {
            g_rt.wifi.orig_nvram_sta = cfg.orig_nvram_sta;
        }
        g_rt.wifi.orig_band_menu = cfg.orig_band_menu ? 1u : 0u;
        g_rt.wifi.orig_ap_ch_band[0] = cfg.orig_ap_ch_band[0];
        g_rt.wifi.orig_ap_ch_band[1] = cfg.orig_ap_ch_band[1];
        g_rt.wifi.backup_initialized = true;
    }

    if (cfg.wifi5g_enabled) {
        zvp_wifi5g_set_armed(&g_rt.wifi, true);
    }
#endif

#if ZVP_FEAT_SOUND
    if (cfg.version >= ZVP_PREFS_VERSION_V2) {
        g_rt.shutter_sound_enabled = (cfg.shutter_sound_enabled != 0u);
        g_rt.mini_widget_enabled = (cfg.mini_widget_enabled != 0u);
        cfg.sound_name[sizeof(cfg.sound_name) - 1u] = '\0';
        if (cfg.sound_name[0]) {
            (void)zvp_sound_select_by_name(&g_rt.sound, cfg.sound_name);
        }
    }
#endif
#if ZVP_FEAT_PB_FOCUS
    /* 回放对焦框：v12 才有该字段，更旧的配置按默认「开启」处理 */
    g_rt.pb_focus_enabled = zvp_pb_focus_enabled_from_prefs(
        cfg.version >= ZVP_PREFS_VERSION_V12, cfg.pb_focus_enabled);
    zvp_pb_focus_set_enabled(g_rt.pb_focus_enabled);
#endif
    if (cfg.version >= ZVP_PREFS_VERSION_V12) {
        zvp_input_set_edge_swipe_enabled(&g_rt.input, cfg.pb_reserved[0] == 0u);
#if ZVP_FEAT_PALETTE || ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
        zvp_fn_long_mode_t fnm = (cfg.pb_reserved[1] == 6u) ? ZVP_FN_LONG_AWB_LOCK :
                                 (cfg.pb_reserved[1] == 5u) ? ZVP_FN_LONG_SAFETY :
                                 (cfg.pb_reserved[1] == 4u) ? ZVP_FN_LONG_POSE_GUIDE :
                                 (cfg.pb_reserved[1] == 3u) ? ZVP_FN_LONG_FILE_SHARE :
                                 (cfg.pb_reserved[1] == 2u) ? ZVP_FN_LONG_LUT :
                                 (cfg.pb_reserved[1] == 0u) ? ZVP_FN_LONG_PALETTE :
                                                              ZVP_FN_LONG_OFF;
        zvp_input_set_fn_long_mode(&g_rt.input, fnm);
#else
        zvp_input_set_fn_long_mode(&g_rt.input, ZVP_FN_LONG_OFF);
#endif
        /* Issue #115：录像 Backup 崩溃自愈的本次开机强制关闭 S&Q 自定义，正常开机按配置恢复 (0=关,1=跳过,2..6=自定义动作) */
        zvp_sq_action_t sqa = (cfg.pb_reserved[2] < (uint8_t)ZVP_SQ_ACTION_COUNT)
                                  ? (zvp_sq_action_t)cfg.pb_reserved[2]
                                  : ZVP_SQ_ACTION_OFF;
#if ZVP_FEAT_HIRES
        if (s_movie_boot_recovered) sqa = ZVP_SQ_ACTION_OFF;
#endif
        zvp_input_set_sq_action(&g_rt.input, sqa);
    } else {
        zvp_input_set_edge_swipe_enabled(&g_rt.input, true);
#if ZVP_FEAT_PALETTE
        zvp_input_set_fn_long_mode(&g_rt.input, ZVP_FN_LONG_PALETTE);
#else
        zvp_input_set_fn_long_mode(&g_rt.input, ZVP_FN_LONG_OFF);
#endif
        zvp_input_set_skip_sq_enabled(&g_rt.input, false);
    }
    if (cfg.version >= ZVP_PREFS_VERSION_V3) {
#if ZVP_FEAT_ASPECT
        if (cfg.aspect_preset < ZVP_ASPECT_PRESET_COUNT) {
            zvp_aspect_select_preset(&g_rt.aspect, cfg.aspect_preset);
        }
        if (cfg.aspect_style < (uint8_t)ZVP_ASPECT_STYLE_COUNT) {
            g_rt.aspect.style = (zvp_aspect_style_t)cfg.aspect_style;
        }
        if (cfg.aspect_guide < (uint8_t)ZVP_ASPECT_GUIDE_COUNT) {
            g_rt.aspect.guide = (zvp_aspect_guide_t)cfg.aspect_guide;
        }
        if (cfg.aspect_par_mode < (uint8_t)ZVP_ASPECT_PAR_COUNT) {
            g_rt.aspect.par_mode = (zvp_aspect_par_mode_t)cfg.aspect_par_mode;
        }
        zvp_aspect_set_enabled(&g_rt.aspect, cfg.aspect_enabled != 0u);
        zvp_aspect_recompute(&g_rt.aspect, zvp_input_is_ui_rotated_180(&g_rt.input));
#endif
#if ZVP_FEAT_NATIVE_TOUCH
        g_rt.native_menu_touch_enabled = (cfg.aspect_reserved[0] == 0u);
        zvp_menu_touch_set_enabled(g_rt.native_menu_touch_enabled);
#endif
        (void)cfg.aspect_reserved[1];
    }
#if ZVP_FEAT_PALETTE
    if (cfg.version >= ZVP_PREFS_VERSION_V4) {
        zvp_palette_set_enabled(&g_rt.palette, cfg.palette_enabled != 0u);
        zvp_palette_set_mode(&g_rt.palette,
                             (cfg.palette_mode == (uint8_t)ZVP_PALETTE_MODE_WB)
                                 ? ZVP_PALETTE_MODE_WB
                                 : ZVP_PALETTE_MODE_STYLE);
        zvp_palette_set_coords(&g_rt.palette, ZVP_PALETTE_MODE_STYLE,
                               cfg.palette_style_x10, cfg.palette_style_y10);
        zvp_palette_set_coords(&g_rt.palette, ZVP_PALETTE_MODE_WB,
                               cfg.palette_wb_x10, cfg.palette_wb_y10);
    }
#endif
#if ZVP_FEAT_ZOOM_LEVER
    /* 仅采信 v14 且带 v2_magic 的掩码与备份原值，彻底隔离 v8..v13 历史污染字段 */
    zvp_zoom_load_bk_from_prefs_fields(cfg.version, cfg.zoom_bk_v2_magic,
                                       cfg.zoom_bk_written_mask, cfg.zoom_bk_v2_orig,
                                       &g_rt.zoom_bk);
    if (cfg.version >= ZVP_PREFS_VERSION_V5) {
        zvp_zoom_func_t wf = (cfg.version == ZVP_PREFS_VERSION_V5)
                                 ? zvp_zoom_migrate_v5_func(cfg.zoom_w_func)
                                 : (zvp_zoom_func_t)cfg.zoom_w_func;
        zvp_zoom_func_t tf = (cfg.version == ZVP_PREFS_VERSION_V5)
                                 ? zvp_zoom_migrate_v5_func(cfg.zoom_t_func)
                                 : (zvp_zoom_func_t)cfg.zoom_t_func;
        if (cfg.version >= ZVP_PREFS_VERSION_V13 && cfg.zoom_reserved[0] == 0xd5u &&
            cfg.zoom_reserved[1] <= 31u) {
            g_rt.input.dial_reverse = (cfg.zoom_reserved[1] & 1u) != 0;
            uint8_t mf_spd_code = (uint8_t)((cfg.zoom_reserved[1] >> 2) & 7u);
            if (mf_spd_code >= 1u && mf_spd_code <= 5u) {
                zvp_input_set_zoom_focus_speed(&g_rt.input, (uint8_t)(mf_spd_code - 1u));
            }
        }
        if (cfg.version >= ZVP_ZOOM_BK_PREFS_V2_VERSION &&
            cfg.zoom_bk_v2_magic == ZVP_ZOOM_BK_V2_MAGIC &&
            cfg.zoom_bk_v2_reserved[0] >= 1u && cfg.zoom_bk_v2_reserved[0] <= 5u) {
            g_rt.rack_speed = (uint8_t)(cfg.zoom_bk_v2_reserved[0] - 1u);
        }
        g_rt.input.dial_center_enabled = false; /* 旧开关废弃：长按中央键见自定义按键页 */
        zvp_input_set_zoom_map(&g_rt.input, wf, tf);
    }
#endif
#if ZVP_FEAT_HIRES
    if (s_movie_boot_recovered) {
        /* 上次会话遗留未还原的录像 Backup：已回滚原厂值，本次不再自动套用 hires/opengate */
        g_rt.hires_trial_armed = false;
        g_rt.hires_trial_armed_ms = 0u;
        zvp_logf("[hires] boot recovery: keep hires/opengate OFF (prefs mode=%u og=%u ignored)",
                 (unsigned)cfg.hires_mode, (unsigned)cfg.opengate_mode);
    } else if (cfg.version >= ZVP_PREFS_VERSION_V7 &&
               zvp_hires_trial_should_downgrade(cfg.hires_reserved[0],
                                                cfg.hires_mode,
                                                cfg.opengate_mode)) {
        /* Issue #47：上次启用高采/OpenGate 试运行期内发生硬复位，本次自动降级为 OFF 避免开机自循环 */
        g_rt.hires_trial_armed = false;
        g_rt.hires_trial_armed_ms = 0u;
        g_rt.hires.mode = ZVP_HIRES_MODE_OFF;
        g_rt.opengate.mode = ZVP_OPENGATE_MODE_OFF;
        zvp_logf("[hires] trial guard tripped: previous reset under hires=%u og=%u -> downgraded to OFF",
                 (unsigned)cfg.hires_mode, (unsigned)cfg.opengate_mode);
        need_resave_prefs = true;
    } else if (cfg.version >= ZVP_PREFS_VERSION_V7) {
        bool want_hires = (cfg.hires_mode > (uint8_t)ZVP_HIRES_MODE_OFF &&
                           cfg.hires_mode < (uint8_t)ZVP_HIRES_MODE_COUNT);
        zvp_opengate_mode_t og_mode = zvp_opengate_sanitize_mode(cfg.opengate_mode);
        bool want_og = (og_mode != ZVP_OPENGATE_MODE_OFF);
        bool og_restore_blocked = false;
        if (want_og) {
            /* #175/#181：恢复 OpenGate 前先把机身原厂录像规格切到 HD，
             * 避免上次硬复位/手动改回 4K 后在 4K 管线上直接套用 OpenGate 位点。 */
            zvp_movie_spec_t want_spec = zvp_hires_required_movie_spec(cfg.hires_mode,
                                                                       (uint8_t)og_mode);
            int mrc = zvp_bridge_sync_movie_rec_preset(want_spec);
            g_rt.movie_sync_rc = mrc;
            if (mrc != 0) {
                zvp_logf("[opengate] restore skipped: HD sync rc=%d (want hires=%u og=%u)",
                         mrc, (unsigned)cfg.hires_mode, (unsigned)og_mode);
                want_hires = false;
                want_og = false;
                og_restore_blocked = true;
            }
        }
        if (want_hires || want_og) {
            /* 写入硬件位点前先将试运行标志 fsync 落盘，防止硬复位进入死循环 (Issue #47) */
            g_rt.hires_trial_armed = true;
            g_rt.hires_trial_armed_ms = 0u;
            cfg.hires_reserved[0] = ZVP_HIRES_TRIAL_FLAG_PENDING;
            size_t wr_len = prefs_expected_size_for_version(cfg.version);
            if (wr_len > 0u) {
                (void)plat_bg_write_file(ZVP_PREFS_PATH, &cfg, wr_len);
            }
        }
        if (want_hires) {
            int hrc = zvp_hires_set_mode(&g_rt.hires, (zvp_hires_mode_t)cfg.hires_mode);
            zvp_logf("[hires] restore prefs -> mode=%u rc=%d msg=%s",
                     (unsigned)cfg.hires_mode, hrc, g_rt.hires.status_msg);
        }
        if (want_og) {
            int ogrc = zvp_opengate_set_mode(&g_rt.opengate, og_mode);
            zvp_logf("[opengate] restore prefs -> mode=%u rc=%d msg=%s",
                     (unsigned)og_mode, ogrc, g_rt.opengate.status_msg);
        } else if (!og_restore_blocked && cfg.opengate_mode != (uint8_t)ZVP_OPENGATE_MODE_OFF) {
            g_rt.opengate.mode = ZVP_OPENGATE_MODE_OFF;
            zvp_logf("[opengate] legacy/invalid prefs mode=%u -> reset to OFF",
                     (unsigned)cfg.opengate_mode);
        }
    }
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    if (cfg.version >= ZVP_PREFS_VERSION_V9) {
        if (cfg.safety_preset < (uint8_t)ZVP_SAFETY_PRESET_COUNT) {
            g_rt.safety.preset = (zvp_safety_preset_t)cfg.safety_preset;
        }
        if ((size_t)cfg.safety_steady_idx < zvp_safety_speed_count()) {
            g_rt.safety.steady_speed_idx = cfg.safety_steady_idx;
        }
        if ((size_t)cfg.safety_action_idx < zvp_safety_speed_count()) {
            g_rt.safety.action_speed_idx = cfg.safety_action_idx;
        }
        if ((size_t)cfg.safety_manual_focal_idx < zvp_safety_focal_count()) {
            g_rt.safety.manual_focal_idx = cfg.safety_manual_focal_idx;
        }
        if ((size_t)cfg.safety_mult_idx < zvp_safety_mult_count()) {
            g_rt.safety.mult_idx = cfg.safety_mult_idx;
        }
        g_rt.safety.crop_15x = (cfg.safety_crop_15x != 0u);
        /* 已取消安全快门独立物理快捷键，恢复配置时强制清空并仅通过菜单或拨杆控制 */
        g_rt.safety.hotkey = ZVP_SAFETY_HK_OFF;
        zvp_input_set_safety_hotkey(&g_rt.input, 0u);
        int src = zvp_safety_apply(&g_rt.safety);
        zvp_logf("[safety] restore prefs -> preset=%u hk=%u rc=%d msg=%s",
                 (unsigned)g_rt.safety.preset,
                 (unsigned)g_rt.safety.hotkey, src, g_rt.safety.status_msg);
    }
#endif
#if ZVP_FEAT_FOCUS_BRACKET
    if (cfg.version >= ZVP_PREFS_VERSION_V10) {
        zvp_fb_config_t fcfg;
        zvp_fb_default_config(&fcfg);
        fcfg.shot_count     = cfg.fb_shot_count;
        fcfg.step_size      = cfg.fb_step_size;
        fcfg.direction      = (zvp_fb_dir_t)cfg.fb_direction;
        fcfg.settle_ms      = cfg.fb_settle_ms;
        fcfg.focus_method   = (cfg.version == ZVP_PREFS_VERSION_V10)
                            ? ZVP_FB_METHOD_AUTO
                            : (zvp_fb_focus_method_t)cfg.fb_focus_method;
        fcfg.shutter_mode   = (cfg.version == ZVP_PREFS_VERSION_V10)
                            ? ZVP_FB_SHUTTER_MODEL_EXEC
                            : (zvp_fb_shutter_mode_t)cfg.fb_shutter_mode;
        fcfg.auto_switch_mf = (cfg.fb_auto_switch_mf != 0u);
        zvp_fb_set_config(&g_rt.fb, &fcfg);
    }
#endif
#if ZVP_FEAT_FILM_BRACKET
    /* 胶片包围：v13 才有槽位配置；旧版按默认 A=1/B=2/C=3 处理，武装态始终从 IDLE 开始 */
    if (cfg.version >= ZVP_PREFS_VERSION_V13) {
        zvp_fbrk_config_t fbrk_cfg;
        fbrk_cfg.slot_a = cfg.fbrk_slot_a;
        fbrk_cfg.slot_b = cfg.fbrk_slot_b;
        fbrk_cfg.slot_c = cfg.fbrk_slot_c;
        zvp_fbrk_set_config(&g_rt.fbrk, &fbrk_cfg);
    }
#endif
#if ZVP_FEAT_DOUBLE_EXP
    /* 双重曝光：v15 才有配置；旧版保持默认 Screen/40%/Standard，武装态恒为 IDLE */
    if (cfg.version >= ZVP_PREFS_VERSION_V15) {
        zvp_dexp_config_t dcfg;
        zvp_dexp_default_config(&dcfg);
        dcfg.blend_mode = cfg.dexp_blend_mode;
        dcfg.ghost_alpha = cfg.dexp_ghost_alpha;
        dcfg.quality = cfg.dexp_quality;
        if ((cfg.dexp_reserved[0] & 0x80u) != 0u) {
            uint8_t pct = (uint8_t)(cfg.dexp_reserved[0] & 0x7Fu);
            dcfg.ghost_alpha_pct = (pct <= 100u) ? pct : 40u;
        } else {
            dcfg.ghost_alpha_pct = zvp_dexp_alpha_enum_to_pct((zvp_dexp_alpha_t)cfg.dexp_ghost_alpha);
        }
        zvp_dexp_set_config(&g_rt.dexp, &dcfg);
    }
#endif
#if ZVP_FEAT_POSE_GUIDE
    /* 姿势引导：v16 才有外观配置；开关始终冷启动保持关闭，严禁开机分配全屏缓冲 */
    if (cfg.version >= ZVP_PREFS_VERSION_V16) {
        zvp_pose_config_t pcfg;
        zvp_pose_default_config(&pcfg);
        pcfg.color = cfg.pose_color;
        pcfg.alpha = cfg.pose_alpha;
        pcfg.mirror = cfg.pose_mirror;
        pcfg.portrait = cfg.pose_portrait;
        pcfg.outline = cfg.pose_outline;
        pcfg.sel_idx = cfg.pose_sel_idx;
        if ((cfg.pose_reserved[1] & 0x80u) != 0u) {
            pcfg.rot_mode      = (uint8_t)(cfg.pose_reserved[1] & 0x07u);
            pcfg.rocker_switch = ((cfg.pose_reserved[1] & 0x08u) == 0u) ? 1u : 0u;
            pcfg.param_fade    = ((cfg.pose_reserved[1] & 0x10u) == 0u) ? 1u : 0u;
        }
        zvp_pose_set_config(&g_rt.pose, &pcfg);
        zvp_input_set_pose_edge_swipe_enabled(&g_rt.input, cfg.pose_reserved[0] == 0u);
        zvp_input_set_pose_runtime_flags(&g_rt.input, false,
                                         g_rt.pose.cfg.rocker_switch != 0u,
                                         g_rt.pose.cfg.param_fade != 0u);
    } else {
        zvp_input_set_pose_edge_swipe_enabled(&g_rt.input, true);
        zvp_input_set_pose_runtime_flags(&g_rt.input, false,
                                         g_rt.pose.cfg.rocker_switch != 0u,
                                         g_rt.pose.cfg.param_fade != 0u);
    }
#endif
#if ZVP_ENABLE_RAW14_PATCH
    /* RAW 位深（Issue #116）：默认关闭；仅采信带 0x5A 显式 opt-in 魔数的新版配置，
     * 从 v1.0.7 升级的旧配置文件（raw14_reserved[1]==0）自动回落为关闭（纯原厂）。 */
    if (cfg.version >= ZVP_PREFS_VERSION_V17 &&
        cfg.raw14_reserved[1] == ZVP_RAW14_PREFS_OPTIN_MAGIC) {
        g_rt.raw14.enabled        = (cfg.raw14_reserved[0] != 0u) ? 1u : 0u;
        g_rt.raw14.mech_single    = cfg.raw14_mech_single;
        g_rt.raw14.mech_burst     = cfg.raw14_mech_burst;
        g_rt.raw14.mech_bracket   = cfg.raw14_mech_bracket;
        g_rt.raw14.silent_single  = cfg.raw14_silent_single;
        g_rt.raw14.silent_burst   = cfg.raw14_silent_burst;
        g_rt.raw14.silent_bracket = cfg.raw14_silent_bracket;
    }
    zvp_raw14_patch_sanitize(&g_rt.raw14);
#endif
    /* 状态浮窗温度开关（v18 起；旧配置无此域 → 默认关闭） */
    g_rt.temp_display_enabled = (cfg.version >= ZVP_PREFS_VERSION_V18) &&
                                (cfg.temp_overlay_enabled != 0u);
    g_rt.badge_hide_mask = (cfg.version >= ZVP_PREFS_VERSION_V18) ? cfg.temp_reserved[1] : 0u;
    {
        zvp_sq_action_t da = (cfg.version >= ZVP_PREFS_VERSION_V18 &&
                              cfg.temp_reserved[2] < (uint8_t)ZVP_SQ_ACTION_COUNT)
                                 ? (zvp_sq_action_t)cfg.temp_reserved[2]
                                 : ZVP_SQ_ACTION_OFF;
        zvp_input_set_del_action(&g_rt.input, da);
    }
#if ZVP_ENABLE_AWB_PATCH
    {
        uint8_t lv = (cfg.version >= ZVP_PREFS_VERSION_V18) ? cfg.temp_reserved[0] : 0u;
        if (lv >= (uint8_t)ZVP_AWB_LEVEL_COUNT) {
            lv = (uint8_t)ZVP_AWB_LEVEL_SOFT;
        }
        g_rt.awb_opt_level = lv;
        g_rt.awb_opt_enabled = (lv > 0u);
    }
#endif
    /* v19: 通用按键自定义恢复（含插件菜单呼出键槽位）；魔数不符/旧配置保持默认 */
    zvp_key_remap_reset(&g_rt.input.remap_cfg);
    if (cfg.version >= ZVP_PREFS_VERSION_V19 && cfg.keyremap_magic == ZVP_KEYREMAP_MAGIC) {
        for (int i = 0; i < (int)ZVP_RK_COUNT; ++i) {
            /* 短按自定义功能已移除：忽略旧配置中的短按动作，稍后仅由菜单呼出键占用短按槽位 */
            g_rt.input.remap_cfg.keys[i].short_act = ZVP_RACT_DEFAULT;
            g_rt.input.remap_cfg.keys[i].long_act =
                ZVP_KEYREMAP_JOIN(cfg.keyremap[i * 4 + 2], cfg.keyremap[i * 4 + 3]);
        }
        uint8_t hk = cfg.keyremap_reserved[0];
        if (hk < (uint8_t)ZVP_RK_COUNT) {
            g_rt.input.remap_cfg.menu_hotkey_key = hk;
            g_rt.input.remap_cfg.menu_hotkey_long = cfg.keyremap_reserved[1] ? 1u : 0u;
        }
        /* 按配置把菜单呼出键占用槽位校准为「开关插件菜单」 */
        zvp_key_remap_apply_menu_hotkey(&g_rt.input.remap_cfg);
    } else if (g_rt.input.c1_mode == ZVP_C1_MODE_LONG_PRESS) {
        /* 兼容旧版「C1 长按 1s 唤醒」：迁移为 插件菜单呼出键 = C1 长按 */
        zvp_key_remap_set_menu_hotkey(&g_rt.input.remap_cfg, ZVP_RK_C1, true);
    }
    /* v20: 组合键恢复（旧配置回落默认关闭/未配置） */
    if (cfg.version >= ZVP_PREFS_VERSION_V20) {
        for (int ci = 0; ci < (int)ZVP_COMBO_COUNT; ++ci) {
            g_rt.input.remap_cfg.combo_acts[ci] = cfg.combo_acts[ci];
        }
        zvp_key_remap_set_combos_enabled(&g_rt.input.remap_cfg, cfg.combo_enabled != 0u);
    }
    /* MENU 键短按固定为原厂菜单（虚拟内置，不落盘；仅长按可自定义） */
    g_rt.input.remap_cfg.keys[ZVP_RK_MENU].short_act = ZVP_RACT_DEFAULT;
    memset(&g_rt.input.remap_state, 0, sizeof(g_rt.input.remap_state));
#if ZVP_FEAT_SOUND
    if ((g_rt.shutter_sound_enabled || g_rt.mini_widget_enabled) && !g_rt.sound.prepared) {
        (void)zvp_sound_prepare_current(&g_rt.sound);
    }
#endif
#if ZVP_FEAT_HIRES
    if (s_movie_boot_recovered || need_resave_prefs) {
        /* 固化 hires/opengate=OFF 与 trial 标志清理，避免下次开机按旧 prefs 重新套用 */
        zvp_runtime_save_prefs();
    }
#endif
}

#if ZVP_FEAT_PALETTE
int zvp_runtime_sync_palette_ex(uint64_t now_ms, bool force, bool refresh_ui_preview)
{
#if ZVP_FEAT_FILM_BRACKET
    /* 胶片包围临时切槽期间：当前 SHM/硬件参数由包围状态机接管，
     * 禁止按 active_sel 重刷调色盘覆盖临时槽位 */
    if (zvp_fbrk_is_active(&g_rt.fbrk)) {
        return 0;
    }
#endif
    if (zvp_palette_needs_resync(&g_rt.palette,
                                 g_rt.lut.active_sel,
                                 g_rt.pal_last_base_sel,
                                 g_rt.lut.hook_installed,
                                 g_rt.lut.pal_override_active,
                                 force)) {
        g_rt.palette.dirty = true;
    }

    bool do_force = force || g_rt.palette.force_sync;
    if (!zvp_palette_should_apply_now(&g_rt.palette, now_ms, do_force)) {
        return 0;
    }

    int rc = 0;
    if (zvp_palette_is_neutral(&g_rt.palette)) {
        rc = zvp_lut_apply_palette_override(&g_rt.lut, NULL, refresh_ui_preview);
    } else {
        zvp_lut_slot_packet_t base_pkt;
        zvp_lut_slot_packet_t adj_pkt;
        zvp_lut_slot_packet_t comp_pkt;
        bool has_base = zvp_lut_get_base_slot_packet(&g_rt.lut, g_rt.lut.active_sel, &base_pkt);
        if (has_base) {
            zvp_lut_apply_adjust_ext_to_packet(&base_pkt,
                                               g_rt.lut.adjust[g_rt.lut.active_sel],
                                               &g_rt.lut.ext_adjust[g_rt.lut.active_sel],
                                               &adj_pkt);
        }
        zvp_palette_compose_packet(&g_rt.palette, has_base ? &adj_pkt : NULL, &comp_pkt);
        rc = zvp_lut_apply_palette_override(&g_rt.lut, &comp_pkt, refresh_ui_preview);
    }

    if (rc == 0) {
        g_rt.pal_last_base_sel = g_rt.lut.active_sel;
        zvp_palette_mark_applied(&g_rt.palette, now_ms);
    } else {
        /* 出错时推后下次节流重试窗口，并每 2s 打 1 条错误日志以便排错 */
        static uint64_t s_last_pal_err_ms = 0u;
        if (s_last_pal_err_ms == 0u || now_ms < s_last_pal_err_ms || (now_ms - s_last_pal_err_ms) >= 2000u) {
            s_last_pal_err_ms = now_ms;
            zvp_logf("[lut] pal_sync failed rc=%d sel=%u ovr=%d seq=%u apply_rc=%d",
                     rc, (unsigned)g_rt.lut.active_sel,
                     g_rt.lut.pal_override_active ? 1 : 0,
                     (unsigned)g_rt.lut.pal_override_seq,
                     g_rt.lut.last_apply_rc);
        }
        g_rt.palette.last_apply_ms = now_ms;
    }
    return rc;
}

int zvp_runtime_sync_palette(uint64_t now_ms, bool force)
{
    return zvp_runtime_sync_palette_ex(now_ms, force, true);
}
#endif /* ZVP_FEAT_PALETTE */

static void rollback_state_on_gate_block(zvp_gate_status_t st,
                                         const zvp_wifi5g_platform_ops_t *wops)
{
    zvp_prefs_disk_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    int fd = open(ZVP_PREFS_PATH, O_RDONLY);
    bool has_cfg = false;
    ssize_t read_len = 0;
    if (fd >= 0) {
        read_len = read(fd, &cfg, sizeof(cfg));
        close(fd);
        has_cfg = prefs_is_valid_buf(&cfg, read_len);
    }

    int bk_rc = 0;
    if (has_cfg && (cfg.orig_saved || cfg.wifi5g_enabled)) {
        bk_rc = zvp_recovery_restore_backup_vals(
            wops, cfg.orig_saved != 0u,
            cfg.orig_nvram_go, cfg.orig_nvram_sta,
            cfg.orig_band_menu, cfg.orig_ap_ch_band);
        zvp_logf("门禁自恢复 WiFi Backup: wifi5g=%u orig_saved=%u rc=%d",
                 (unsigned)cfg.wifi5g_enabled, (unsigned)cfg.orig_saved, bk_rc);
    }
    zvp_zoom_bk_state_t rb_zoom_bk;
    memset(&rb_zoom_bk, 0, sizeof(rb_zoom_bk));
    if (has_cfg) {
        zvp_zoom_load_bk_from_prefs_fields(cfg.version, cfg.zoom_bk_v2_magic,
                                           cfg.zoom_bk_written_mask, cfg.zoom_bk_v2_orig,
                                           &rb_zoom_bk);
    }
    bool zoom_bk_restored = false;
    if (has_cfg && rb_zoom_bk.written_mask != 0u) {
        int zbk_rc = zvp_recovery_restore_zoom_backup_vals(
            wops, rb_zoom_bk.written_mask, rb_zoom_bk.orig);
        zvp_logf("门禁自恢复 Zoom Backup: w=%u t=%u mask=0x%x rc=%d",
                 (unsigned)cfg.zoom_w_func, (unsigned)cfg.zoom_t_func,
                 (unsigned)rb_zoom_bk.written_mask, zbk_rc);
        if (zbk_rc == 0) {
            zoom_bk_restored = true;
        }
    }
#if ZVP_FEAT_HIRES
    /* Issue #115：拔卡 / ZVP_OFF / ZVP_UNINSTALL 退场前统一还原录像 Backup（含持久化快照） */
    {
        int movie_rc = zvp_bridge_restore_movie_rec_snapshot();
        zvp_logf("门禁自恢复 Movie Backup: rc=%d", movie_rc);
    }
#endif

    if (st == ZVP_GATE_DISABLED_NO_CARD) {
        /* 拔卡时仅把 NVRAM 修改相关开关置回原厂防止下次误写，保留其余配置 */
        bool need_rewrite = false;
#if ZVP_FEAT_HIRES
        if (has_cfg && cfg.version >= ZVP_PREFS_VERSION_V7 &&
            (cfg.hires_mode != (uint8_t)ZVP_HIRES_MODE_OFF ||
             cfg.opengate_mode != (uint8_t)ZVP_OPENGATE_MODE_OFF ||
             cfg.hires_reserved[0] != 0u)) {
            cfg.hires_mode = (uint8_t)ZVP_HIRES_MODE_OFF;
            cfg.opengate_mode = (uint8_t)ZVP_OPENGATE_MODE_OFF;
            cfg.hires_reserved[0] = 0u;
            need_rewrite = true;
        }
#endif
        if (has_cfg && cfg.wifi5g_enabled != 0u) {
            cfg.wifi5g_enabled = 0u;
            need_rewrite = true;
        }
        if (has_cfg && cfg.version >= ZVP_PREFS_VERSION_V5 &&
            (cfg.zoom_w_func != (uint8_t)ZVP_ZOOM_FUNC_STOCK ||
             cfg.zoom_t_func != (uint8_t)ZVP_ZOOM_FUNC_STOCK)) {
            cfg.zoom_w_func = (uint8_t)ZVP_ZOOM_FUNC_STOCK;
            cfg.zoom_t_func = (uint8_t)ZVP_ZOOM_FUNC_STOCK;
            need_rewrite = true;
        }
        if (zoom_bk_restored && cfg.version >= ZVP_ZOOM_BK_PREFS_V2_VERSION) {
            cfg.zoom_bk_written_mask = 0u;
            memset(cfg.zoom_bk_v2_orig, 0, sizeof(cfg.zoom_bk_v2_orig));
            need_rewrite = true;
        }
        if (need_rewrite) {
            size_t wr_len = prefs_expected_size_for_version(cfg.version);
            if (wr_len > 0u) {
                (void)plat_bg_write_file(ZVP_PREFS_PATH, &cfg, wr_len);
            }
        }
    } else if (st == ZVP_GATE_DISABLED_KILL_FILE) {
        zvp_runtime_reset_prefs();
        (void)unlink(ZVP_CAL_CFG_PATH);
        (void)unlink(ZVP_CAL_CFG_PATH ".tmp");
        (void)unlink(ZVP_LUT_CFG_PATH);
        (void)unlink(ZVP_LUT_CFG_PATH ".tmp");
        (void)unlink(ZVP_LUT_BUNDLE_PATH);
        (void)unlink(ZVP_LUT_BUNDLE_PATH ".tmp");
        (void)unlink(ZVP_FLOG_CFG_PATH);
        (void)unlink(ZVP_FLOG_CFG_PATH ".tmp");
        (void)unlink(ZVP_RECLOCK_CFG_PATH);
        (void)unlink(ZVP_RECLOCK_CFG_PATH ".tmp");
        (void)unlink(ZVP_SHARE_INI_PATH);
        (void)unlink(ZVP_SHARE_INI_PATH ".tmp");
        (void)unlink("/setting/zvc/.share.ini.tmp");
    } else if (st == ZVP_GATE_DISABLED_UNINSTALL) {
        zvp_runtime_reset_prefs();
        (void)unlink(ZVP_CAL_CFG_PATH);
        (void)unlink(ZVP_CAL_CFG_PATH ".tmp");
        (void)unlink(ZVP_LUT_CFG_PATH);
        (void)unlink(ZVP_LUT_CFG_PATH ".tmp");
        (void)unlink(ZVP_LUT_BUNDLE_PATH);
        (void)unlink(ZVP_LUT_BUNDLE_PATH ".tmp");
        (void)unlink(ZVP_FLOG_CFG_PATH);
        (void)unlink(ZVP_FLOG_CFG_PATH ".tmp");
        (void)unlink(ZVP_RECLOCK_CFG_PATH);
        (void)unlink(ZVP_RECLOCK_CFG_PATH ".tmp");
        (void)unlink(ZVP_SHARE_INI_PATH);
        (void)unlink(ZVP_SHARE_INI_PATH ".tmp");
        (void)unlink("/setting/zvc/.share.ini.tmp");
        bool un_ok = zvp_boot_guard_disable_preload(
            &s_bg_ops, ZVP_MODE_DMODE_PATH, ZVP_MODE_PRELOAD_PATH);
        (void)unlink(ZVP_BOOT_GUARD_PATH);
        (void)unlink("/log/libzve10plugin.so");
        (void)unlink("/log/zvp_mtf.log");
        (void)unlink("/log/zvp_w0.log");
        zvp_logf("ZVP_UNINSTALL 一键卸载: ok=%d (已还原 dmode=3、preload 空及清除配置与插件本体)", un_ok ? 1 : 0);
    }
}

static bool is_playback_open_fast(void);
static bool is_native_ui_open_fast(void);

/* 仅在 UI 主线程执行非阻塞开机卡控门禁评估，严禁 usleep 卡死系统 */
static void ensure_boot_evaluated_ui_thread(uint64_t now)
{
    if (g_rt.boot_evaluated) {
        return;
    }
    if (g_rt.boot_start_ms == 0u) {
        g_rt.boot_start_ms = now;
    }

    zvp_wifi5g_platform_ops_t wops;
    zvp_gate_ops_t gops;
    zvp_bridge_init_platform(&wops, &gops);

    static uint64_t s_last_gate_poll_ms = 0u;
    if (s_last_gate_poll_ms != 0u && (now - s_last_gate_poll_ms) < 200u &&
        (now - g_rt.boot_start_ms) < 20000u) {
        return;
    }
    s_last_gate_poll_ms = now;

    zvp_gate_status_t st = zvp_gate_evaluate_boot(&gops, 0u, 0u);
    uint32_t cur_drives = gops.get_mount_drives ? gops.get_mount_drives() : 0u;
    if (st == ZVP_GATE_DISABLED_NO_CARD && (now - g_rt.boot_start_ms) < 20000u) {
        /* 实测 ZV-E10 Fsys 在开机约 11.5s 挂载 B: SD 卡，最多非阻塞等待 20s */
        return;
    }

    g_rt.boot_evaluated = true;
    g_rt.gate_status = st;

    if (st != ZVP_GATE_ALLOW) {
        g_rt.plugin_active = false;
        zvp_bridge_stop_ticker(&g_rt.bridge);
        rollback_state_on_gate_block(st, &wops);
        if (st != ZVP_GATE_DISABLED_UNINSTALL) {
            zvp_boot_guard_mark_healthy(&s_bg_ops, ZVP_BOOT_GUARD_PATH);
        }
        g_rt.guard_cleared = true;
        zvp_logf("卡控门禁拦截启动: %s drives=0x%x elapsed=%llums (保持纯原厂运行)",
                 zvp_gate_status_str(st), (unsigned)cur_drives,
                 (unsigned long long)(now - g_rt.boot_start_ms));
        return;
    }
    zvp_logf("卡控门禁放行: %s drives=0x%x elapsed=%llums",
             zvp_gate_status_str(st), (unsigned)cur_drives,
             (unsigned long long)(now - g_rt.boot_start_ms));

#if ZVP_FEAT_HIRES
    /* Issue #115：若上次会话遗留未还原的录像 Backup 快照（断电/拔电池），开机立即回滚原厂值，
     * 本会话不再自动套用 hires/opengate，避免以插件值覆盖真实原厂快照。 */
    {
        int movie_rc = zvp_bridge_movie_rec_recover_boot();
        if (movie_rc > 0) {
            s_movie_boot_recovered = true;
            zvp_logf("[movie_sync] boot recovery done: hires/opengate forced OFF for this session");
        } else if (movie_rc < 0) {
            zvp_logf("[movie_sync] boot recovery pending rc=%d", movie_rc);
        }
    }
#endif

    if (access("/tmp/ZVP_PROBE", F_OK) == 0) {
        zvp_capture_probe_set_enabled(true);
    }

    /* 允许通过环境变量 ZVP_C1_KEY 覆盖默认 C1 键码以便探针/调试 */
    uint32_t c1_code = ZVP_KEY_C1_DEFAULT;
    const char *env_c1 = getenv("ZVP_C1_KEY");
    if (env_c1 && env_c1[0]) {
        uint32_t parsed = parse_u32_simple(env_c1);
        if (parsed != 0u) {
            c1_code = parsed;
        }
    }

    size_t mod_cnt = 0u;
    const zvp_module_t *const *mods = zvp_modules_get(&mod_cnt);
    for (size_t i = 0u; i < mod_cnt; ++i) {
        if (mods[i]->init) {
            (void)mods[i]->init(&g_rt, c1_code);
        }
    }
#if ZVP_FEAT_ZOOM_LEVER
    {
        /* 虚拟模式拨盘驱动：等待所有模块 init（含 zvp_input_init）完成后挂载原厂读写回调 */
        static const zvp_mode_dial_driver_ops_t k_dial_ops = {
            .read_raw = mode_dial_read_raw,
            .apply_raw = mode_dial_apply_raw,
            .read_pp = mode_dial_read_pp,
            .apply_pp = mode_dial_apply_pp,
            .read_category = mode_dial_read_category,
        };
        zvp_mode_dial_driver_init(&g_rt.mode_dial, &k_dial_ops);
    }
#endif
    zvp_bridge_cleanup_internal_drive_b();

    for (size_t i = 0u; i < mod_cnt; ++i) {
        if (mods[i]->boot_activate) {
            (void)mods[i]->boot_activate(&g_rt);
        }
    }
#if ZVP_FEAT_NATIVE_TOUCH
    g_rt.native_menu_touch_enabled = true;
#endif
#if ZVP_FEAT_PB_FOCUS
    /* 回放对焦框默认开启：必须在 load_prefs_and_apply() 之前落默认值，
     * 否则没有配置文件（首次开机）时 g_rt 里是 0，会被 save_prefs 写回
     * 「关闭」，把功能永久关掉。 */
    g_rt.pb_focus_enabled = true;
#endif
#if ZVP_ENABLE_RAW14_PATCH
    /* RAW 位深默认关闭（纯原厂零写入），用户可在影像页按需手动开启 */
    zvp_raw14_patch_defaults(&g_rt.raw14);
#endif
#if ZVP_ENABLE_AWB_PATCH
    g_rt.awb_opt_enabled = false;
#endif
    load_prefs_and_apply();
    {
        extern void zvp_shot_count_load(void);
        zvp_shot_count_load();
    }
#if ZVP_ENABLE_RAW14_PATCH
    /* 模块 init 早于 prefs 载入，故补丁在配置就绪后才真正写入 RAM；关闭态保持纯原厂零写入 */
    if (g_rt.raw14.enabled) {
        (void)zvp_raw14_patch_apply(&g_rt.raw14);
    }
#endif
#if ZVP_ENABLE_AWB_PATCH
    if (g_rt.awb_opt_enabled && g_rt.awb_opt_level > 0u) {
        (void)zvp_awb_patch_apply_level(g_rt.awb_opt_level);
    }
#endif
    (void)zvp_runtime_sync_zoom_backup();
#if ZVP_FEAT_PALETTE
    if (!zvp_palette_is_neutral(&g_rt.palette)) {
        (void)zvp_runtime_sync_palette(0u, true);
    }
#endif

#if ZVP_FEAT_NATIVE_TOUCH
    zvp_menu_touch_ops_t mops;
    if (zvp_bridge_init_menu_touch_ops(&mops) == 0) {
        zvp_menu_touch_cache_bases(mops.find_module_base);
        if (g_rt.native_menu_touch_enabled) {
            (void)zvp_menu_touch_init(&mops);
        }
    }
    zvp_menu_touch_set_enabled(g_rt.native_menu_touch_enabled);
#endif

#if ZVP_FEAT_PB_FOCUS
    /* 回放对焦框：挂 libObj+0xe49750 只读 Hook，拿相机自己的显示旋转档位 */
    (void)zvp_pb_focus_install_hook();
#endif

    zvp_bridge_ensure_canvas(&g_rt.bridge);
    (void)is_playback_open_fast();
    (void)is_native_ui_open_fast();

    __sync_synchronize();
    g_rt.active_since_ms = now;
    g_rt.plugin_active = true;
    {
        bool need_boot_sync = false;
#if ZVP_FEAT_SOUND
        need_boot_sync = need_boot_sync || g_rt.mini_widget_enabled;
#endif
#if ZVP_FEAT_ASPECT
        need_boot_sync = need_boot_sync || g_rt.aspect.enabled;
#endif
        if (need_boot_sync) {
            zvp_ui_sync_overlay(&g_rt.ui);
        }
    }
    zvp_logf("zve10plugin UI主线程激活成功: tid=%ld c1_key=0x%x canvas=%d",
             g_rt.ui_tid, (unsigned)c1_code, g_rt.bridge.canvas_ready ? 1 : 0);
}

#include <unistd.h>

static volatile bool s_is_im_process = false;

__attribute__((constructor))
static void zvp_on_preload_init(void)
{
    __atomic_store_n(&s_is_im_process, false, __ATOMIC_RELEASE);
    memset(&g_rt, 0, sizeof(g_rt));
    g_rt.temp_box_c10 = -1;
    g_rt.temp_batt_c10 = -1;
#if ZVP_FEAT_ZOOM_LEVER
    /* 拨盘事件队列须在任何输入线程推送之前完成槽位序号初始化 */
    zvp_mode_dial_queue_init(&g_rt.mode_dial_events);
#endif
    g_rt.boot_start_ms = zvp_monotonic_ms();

    /* 仅允许注入相机主进程 im.elf，避免在 /etc/ld.so.preload 或子进程 fork/exec 场景下误触发门禁/看门狗 */
    char exe_path[256];
    ssize_t exe_len = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1u);
    if (exe_len <= 0) {
        g_rt.boot_tripped = true;
        g_rt.boot_evaluated = true;
        g_rt.guard_cleared = true;
        g_rt.plugin_active = false;
        return;
    }
    exe_path[(size_t)exe_len] = '\0';
    if (!zvp_is_target_im_exe_path(exe_path)) {
        g_rt.boot_tripped = true;
        g_rt.boot_evaluated = true;
        g_rt.guard_cleared = true;
        g_rt.plugin_active = false;
        return;
    }
    __atomic_store_n(&s_is_im_process, true, __ATOMIC_RELEASE);

    zvp_boot_guard_state_t bg;
    if (zvp_boot_guard_enter(&s_bg_ops,
                             ZVP_BOOT_GUARD_PATH,
                             ZVP_MODE_DMODE_PATH,
                             ZVP_MODE_PRELOAD_PATH,
                             ZVP_BOOT_GUARD_MAX_FAILS,
                             &bg)) {
        g_rt.boot_tripped = true;
        g_rt.boot_evaluated = true;
        g_rt.guard_cleared = true;
        g_rt.plugin_active = false;
        zvp_logf("开机看门狗自熔断触发: 连续异常>=%u次 (累计熔断=%u), 已自动还原mode3并清空preload",
                 (unsigned)ZVP_BOOT_GUARD_MAX_FAILS, (unsigned)bg.trip_count);
    }
}

__attribute__((destructor))
static void zvp_on_process_exit(void)
{
    if (!__atomic_load_n(&s_is_im_process, __ATOMIC_ACQUIRE)) {
        return;
    }
    __atomic_store_n(&g_rt.shutting_down, true, __ATOMIC_RELEASE);
#if ZVP_FEAT_HIRES
    if (!g_rt.boot_tripped && g_rt.boot_evaluated && g_rt.plugin_active && g_rt.hires_trial_armed) {
        zvp_runtime_clear_hires_trial("process_exit");
    }
#endif
    size_t mod_cnt = 0u;
    const zvp_module_t *const *mods = zvp_modules_get(&mod_cnt);
    for (size_t i = 0u; i < mod_cnt; ++i) {
        if (mods[i]->shutdown) {
            mods[i]->shutdown(&g_rt);
        }
    }
    if (!g_rt.boot_tripped && g_rt.boot_evaluated && !g_rt.guard_cleared) {
        zvp_boot_guard_mark_healthy(&s_bg_ops, ZVP_BOOT_GUARD_PATH);
        g_rt.guard_cleared = true;
    }
}

void zvp_runtime_handle_action_mask(uint32_t act_mask)
{
    if (!g_rt.plugin_active) {
        return;
    }
    bool quiescing = zvp_runtime_is_power_quiescing();
    if (quiescing && !(act_mask & (ZVP_ACT_CLOSE_MENU | ZVP_ACT_CLOSE_LUT_DRAWER))) {
        return;
    }
#if ZVP_FEAT_LUT
    if (act_mask & ZVP_ACT_CLOSE_LUT_DRAWER) {
        if (!quiescing) {
            zvp_logf("lut_drawer_close -> open=0");
            (void)zvp_lut_flush_pending_cfg(&g_rt.lut);
        }
        g_rt.lvgl.cur_touch_pressed = false;
        g_rt.tp_head = g_rt.tp_tail;
        if (g_rt.lvgl.initialized && g_rt.lvgl.indev_touch) {
            lv_indev_reset(g_rt.lvgl.indev_touch, NULL);
        }
        if (!(act_mask & (ZVP_ACT_TOGGLE_MENU | ZVP_ACT_CLOSE_MENU | ZVP_ACT_TOGGLE_PALETTE))) {
            zvp_ui_sync_overlay(&g_rt.ui);
        }
        if (quiescing) {
            return;
        }
    }
    if (act_mask & (ZVP_ACT_OPEN_LUT_DRAWER | ZVP_ACT_TOGGLE_LUT_DRAWER)) {
        if (g_rt.input.lut_drawer_open) {
            if (act_mask & ZVP_ACT_CLOSE_MENU) {
                /* 先收起主菜单并完成 on_leave，再由抽屉接管焦点，避免 on_leave 抢回焦点 */
                zvp_logf("menu_close -> visible=0 (fn_long_lut)");
                (void)zvp_lut_flush_pending_cfg(&g_rt.lut);
#if ZVP_FEAT_COLOR_CAL
                (void)zvp_color_cal_flush_cfg(&g_rt.color_cal);
#endif
                zvp_ui_set_visible(&g_rt.ui, false);
                act_mask &= ~ZVP_ACT_CLOSE_MENU;
            }
            zvp_logf("lut_drawer_open -> open=1 (canvas_ready=%d)", g_rt.bridge.canvas_ready ? 1 : 0);
#if ZVP_FEAT_PALETTE
            if (g_rt.palette.enabled) {
                zvp_ui_toggle_palette(&g_rt.ui, "edge_drawer");
            }
#endif
            g_rt.last_lut_probe_ms = 0u;
            g_rt.lvgl.cur_touch_pressed = false;
            g_rt.tp_head = g_rt.tp_tail;
            if (g_rt.lvgl.initialized && g_rt.lvgl.indev_touch) {
                lv_indev_reset(g_rt.lvgl.indev_touch, NULL);
            }
            zvp_ui_sync_overlay(&g_rt.ui);
            if (g_rt.ui.built) {
                zvp_ui_overlay_lut_drawer_on_open(&g_rt.ui, &g_rt);
            }
        } else {
            zvp_logf("lut_drawer_toggle -> open=0");
            (void)zvp_lut_flush_pending_cfg(&g_rt.lut);
            g_rt.lvgl.cur_touch_pressed = false;
            g_rt.tp_head = g_rt.tp_tail;
            if (g_rt.lvgl.initialized && g_rt.lvgl.indev_touch) {
                lv_indev_reset(g_rt.lvgl.indev_touch, NULL);
            }
            zvp_ui_sync_overlay(&g_rt.ui);
        }
    }
#endif /* ZVP_FEAT_LUT */
    if (act_mask & ZVP_ACT_TOGGLE_MENU) {
        zvp_logf("menu_toggle -> visible=%d (canvas_ready=%d)",
                 g_rt.input.menu_visible ? 1 : 0,
                 g_rt.bridge.canvas_ready ? 1 : 0);
        if (!g_rt.input.menu_visible) {
#if ZVP_FEAT_LUT
            (void)zvp_lut_flush_pending_cfg(&g_rt.lut);
#endif
#if ZVP_FEAT_COLOR_CAL
            (void)zvp_color_cal_flush_cfg(&g_rt.color_cal);
#endif
            g_rt.lvgl.cur_touch_pressed = false;
            g_rt.tp_head = g_rt.tp_tail;
        } else {
#if ZVP_FEAT_FILM_BRACKET
            /* 打开 C1 主菜单：立即退出胶片包围武装并恢复原滤镜（不等下一拍 tick） */
            if (zvp_fbrk_is_active(&g_rt.fbrk)) {
                (void)zvp_fbrk_cancel(&g_rt.fbrk, ZVP_FBRK_ERR_MENU_OPEN);
            }
#endif
#if ZVP_FEAT_COLOR_CAL
            (void)zvp_color_cal_sync_external_bright(&g_rt.color_cal, zvp_monotonic_ms());
#endif
#if ZVP_FEAT_LUT
            g_rt.last_lut_probe_ms = 0u;
#endif
        }
        zvp_ui_set_visible(&g_rt.ui, g_rt.input.menu_visible);
    } else if (act_mask & ZVP_ACT_CLOSE_MENU) {
        if (!quiescing) {
            zvp_logf("menu_close -> visible=0");
#if ZVP_FEAT_LUT
            (void)zvp_lut_flush_pending_cfg(&g_rt.lut);
#endif
#if ZVP_FEAT_COLOR_CAL
            (void)zvp_color_cal_flush_cfg(&g_rt.color_cal);
#endif
        }
        g_rt.lvgl.cur_touch_pressed = false;
        g_rt.tp_head = g_rt.tp_tail;
        zvp_ui_set_visible(&g_rt.ui, false);
        if (quiescing) {
            return;
        }
    }

#if ZVP_FEAT_PALETTE
    if (act_mask & ZVP_ACT_TOGGLE_PALETTE) {
        if (g_rt.input.menu_visible && !g_rt.palette.enabled) {
            g_rt.input.menu_visible = false;
#if ZVP_FEAT_LUT
            (void)zvp_lut_flush_pending_cfg(&g_rt.lut);
#endif
#if ZVP_FEAT_COLOR_CAL
            (void)zvp_color_cal_flush_cfg(&g_rt.color_cal);
#endif
            zvp_ui_set_visible(&g_rt.ui, false);
        }
        zvp_ui_toggle_palette(&g_rt.ui, "fn_long");
    }
#endif

#if ZVP_FEAT_SAFETY_SHUTTER
    if (act_mask & ZVP_ACT_CYCLE_SAFETY_SHUTTER) {
        int s_rc = zvp_safety_cycle_preset(&g_rt.safety);
        zvp_runtime_save_prefs();
        g_rt.safety_toast_until_ms = zvp_monotonic_ms() + 1800u;
        zvp_logf("[safety] cycle -> preset=%u still=%u/%us rc=%d msg=%s",
                 (unsigned)g_rt.safety.preset,
                 (unsigned)g_rt.safety.eff_still_numer,
                 (unsigned)g_rt.safety.eff_still_denom,
                 s_rc, g_rt.safety.status_msg);
        if (g_rt.ui.built) {
            zvp_ui_refresh(&g_rt.ui);
            zvp_ui_show_safety_toast(&g_rt.ui, &g_rt);
            zvp_ui_sync_overlay(&g_rt.ui);
        } else {
            zvp_ui_sync_overlay(&g_rt.ui);
        }
    }
#endif
#if ZVP_FEAT_POSE_GUIDE
    if (act_mask & ZVP_ACT_TOGGLE_POSE_GUIDE) {
        g_rt.lvgl.cur_touch_pressed = false;
        g_rt.tp_head = g_rt.tp_tail;
        if (g_rt.lvgl.initialized && g_rt.lvgl.indev_touch) {
            lv_indev_reset(g_rt.lvgl.indev_touch, NULL);
        }
        zvp_ui_pose_toggle(&g_rt.ui, &g_rt, "right_edge");
    }
    if (act_mask & ZVP_ACT_CYCLE_POSE_GUIDE) {
        bool was_act = zvp_pose_is_active(&g_rt.pose);
        int p_rc = was_act ? zvp_pose_cycle_item(&g_rt.pose, 1)
                           : zvp_pose_set_enabled(&g_rt.pose, true);
        if (p_rc == 0) {
            (void)zvp_pose_clear_param_fade(&g_rt.pose);
            zvp_pose_show_toast(&g_rt.pose, zvp_monotonic_ms());
            zvp_runtime_save_prefs();
        }
        zvp_logf("[pose] lever trigger -> active=%d idx=%u rc=%d err=%s",
                 zvp_pose_is_active(&g_rt.pose) ? 1 : 0,
                 (unsigned)g_rt.pose.cfg.sel_idx, p_rc,
                 zvp_pose_err_name(g_rt.pose.last_err));
        if (g_rt.ui.built) {
            zvp_ui_refresh(&g_rt.ui);
        }
        zvp_ui_sync_overlay(&g_rt.ui);
    }
#endif

    if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_NAV_DOWN |
                    ZVP_ACT_NAV_LEFT | ZVP_ACT_NAV_RIGHT | ZVP_ACT_NAV_ENTER |
                    ZVP_ACT_DIAL_NEXT | ZVP_ACT_DIAL_PREV)) {
        if (!zvp_ui_handle_nav_key(&g_rt.ui, act_mask)) {
            if (act_mask & ZVP_ACT_NAV_UP)    zvp_lvgl_port_push_key(&g_rt.lvgl, LV_KEY_PREV);
            if (act_mask & ZVP_ACT_NAV_DOWN)  zvp_lvgl_port_push_key(&g_rt.lvgl, LV_KEY_NEXT);
            if (act_mask & ZVP_ACT_NAV_LEFT)  zvp_lvgl_port_push_key(&g_rt.lvgl, LV_KEY_LEFT);
            if (act_mask & ZVP_ACT_NAV_RIGHT) zvp_lvgl_port_push_key(&g_rt.lvgl, LV_KEY_RIGHT);
            if (act_mask & ZVP_ACT_NAV_ENTER) zvp_lvgl_port_push_key(&g_rt.lvgl, LV_KEY_ENTER);
        }
    }
}

static bool read_str_ref_clock_ms(int64_t *out_ms, bool *out_is_boottime)
{
    if (!out_ms) {
        return false;
    }
#if defined(__arm__) && defined(SYS_clock_gettime)
    int32_t ts[2] = { 0, 0 }; /* 32-bit ARM EABI struct timespec，规避 __clock_gettime64@GLIBC_2.34 */
    if (syscall(SYS_clock_gettime, 7 /* CLOCK_BOOTTIME */, ts) == 0) {
        *out_ms = (int64_t)(uint32_t)ts[0] * 1000LL + (int64_t)(uint32_t)ts[1] / 1000000LL;
        if (out_is_boottime) *out_is_boottime = true;
        return true;
    }
    if (syscall(SYS_clock_gettime, 0 /* CLOCK_REALTIME */, ts) == 0) {
        *out_ms = (int64_t)(uint32_t)ts[0] * 1000LL + (int64_t)(uint32_t)ts[1] / 1000000LL;
        if (out_is_boottime) *out_is_boottime = false;
        return true;
    }
#else
    (void)out_is_boottime;
#endif
    return false;
}

#if ZVP_FEAT_SOUND
static void arm_sound_resume(uint64_t due_ms, uint32_t reason_bit, bool urgent)
{
    if (!g_rt.sound_resume_armed || due_ms > g_rt.sound_resume_due_ms) {
        g_rt.sound_resume_due_ms = due_ms;
    }
    g_rt.sound_resume_reason_mask |= reason_bit;
    if (urgent) {
        g_rt.sound_resume_urgent = true;
    }
    g_rt.sound_resume_armed = true;
}

static void format_resume_reasons(uint32_t mask, char *buf, size_t cap)
{
    if (!buf || cap == 0u) return;
    buf[0] = '\0';
    static const struct { uint32_t bit; const char *name; } k_tags[] = {
        { 0x01u, "audio_pin" },
        { 0x02u, "audio_res" },
        { 0x04u, "mem_pipe" },
        { 0x08u, "power_key" },
        { 0x10u, "boottime" },
        { 0x20u, "wall_clk" },
        { 0x40u, "ui_gap" },
        { 0x80u, "bin_miss" },
    };
    size_t pos = 0u;
    for (size_t i = 0u; i < sizeof(k_tags) / sizeof(k_tags[0]); i++) {
        if (mask & k_tags[i].bit) {
            pos += (size_t)snprintf(buf + pos, cap - pos, "%s%s", pos ? "+" : "", k_tags[i].name);
            if (pos + 1u >= cap) break;
        }
    }
    if (pos == 0u) {
        snprintf(buf, cap, "none");
    }
}
#endif

/* 唤醒静默窗口：原厂 viewUnified2 / VPH / 音频子系统在唤醒后需要时间重建，
 * 窗口内暂停 LUT/校色/预览与快门音热重构，窗口结束后按 LUT(+2.5s) -> Cal(+2.8s) -> Sound(+4.0s) 错峰恢复 (Issue #152) */
#define ZVP_WAKE_QUIET_MS        2500u
#define ZVP_WAKE_SOUND_EXTRA_MS  1500u

static void trigger_visual_resume(const char *reason)
{
    uint64_t now = zvp_monotonic_ms();
    uint64_t until = now + ZVP_WAKE_QUIET_MS;
    if (until > g_rt.wake_quiet_until_ms) {
        g_rt.wake_quiet_until_ms = until;
    }
    extern void zvp_shot_count_mark_resync(void);
    zvp_shot_count_mark_resync();
#if ZVP_FEAT_LUT
    g_rt.lut.preview_hold = true;
#endif
    zvp_logf("[wake] resume(%s) quiet_until=+%ums", reason ? reason : "?",
             (unsigned)ZVP_WAKE_QUIET_MS);
    size_t mod_cnt = 0u;
    const zvp_module_t *const *mods = zvp_modules_get(&mod_cnt);
    for (size_t i = 0u; i < mod_cnt; ++i) {
        if (mods[i]->on_resume) {
            zvp_logf("[wake] on_resume %s", mods[i]->name ? mods[i]->name : "?");
            mods[i]->on_resume(&g_rt, reason);
        }
    }
    zvp_logf("[wake] on_resume done");
}

static void process_sound_resume_if_needed(uint64_t now)
{
    uint32_t pwr_seq = __atomic_load_n(&g_rt.power_resume_seq, __ATOMIC_ACQUIRE);
    if (pwr_seq != g_rt.handled_power_resume_seq) {
        g_rt.handled_power_resume_seq = pwr_seq;
        trigger_visual_resume("power_key");
#if ZVP_FEAT_SOUND
        if (g_rt.shutter_sound_enabled || g_rt.sound.prepared) {
            uint64_t pwr_ms = __atomic_load_n(&g_rt.power_resume_ms, __ATOMIC_ACQUIRE);
            uint64_t base = (pwr_ms > now) ? pwr_ms : now;
            arm_sound_resume(base + 1200u, 0x08u, false);
        }
#endif
    }

#if ZVP_FEAT_SOUND
    uint32_t snd_seq = zvp_sound_hook_get_resume_seq();
    if (snd_seq != g_rt.handled_audio_resume_seq) {
        g_rt.handled_audio_resume_seq = snd_seq;
        uint32_t hook_reasons = zvp_sound_hook_take_resume_reasons() & 0x07u;
        if (hook_reasons == 0u) hook_reasons = 0x02u;
        if (g_rt.shutter_sound_enabled || g_rt.sound.prepared) {
            arm_sound_resume(now + 1200u, hook_reasons, false);
        }
    }
#endif

    if (g_rt.last_resume_check_ms == 0u || (now - g_rt.last_resume_check_ms) >= 1000u) {
        uint64_t gap = (g_rt.last_resume_check_ms > 0u && now > g_rt.last_resume_check_ms)
                           ? (now - g_rt.last_resume_check_ms) : 0u;
        g_rt.last_resume_check_ms = now;

        int64_t ref_ms = 0;
        bool is_boot = false;
        if (read_str_ref_clock_ms(&ref_ms, &is_boot)) {
            int64_t diff_ms = ref_ms - (int64_t)now;
            if (g_rt.has_wall_mono_diff && g_rt.wall_mono_is_boottime == is_boot) {
                int64_t delta = diff_ms - g_rt.last_wall_mono_diff_ms;
                if (delta < 0) delta = -delta;
                if (delta > 1500LL || gap > 3000u) {
                    const char *rtag = (delta > 1500LL) ? (is_boot ? "boottime" : "wall_clk") : "ui_gap";
                    trigger_visual_resume(rtag);
#if ZVP_FEAT_SOUND
                    if (g_rt.shutter_sound_enabled || g_rt.sound.prepared) {
                        uint32_t rbit = (delta > 1500LL) ? (is_boot ? 0x10u : 0x20u) : 0x40u;
                        arm_sound_resume(now + 1200u, rbit, false);
                    }
#endif
                }
            }
            g_rt.last_wall_mono_diff_ms = diff_ms;
            g_rt.wall_mono_is_boottime = is_boot;
            g_rt.has_wall_mono_diff = true;
        } else if (gap > 3000u) {
            trigger_visual_resume("ui_gap");
#if ZVP_FEAT_SOUND
            if (g_rt.shutter_sound_enabled || g_rt.sound.prepared) {
                arm_sound_resume(now + 1200u, 0x40u, false);
            }
#endif
        }

#if ZVP_FEAT_SOUND
        if (g_rt.shutter_sound_enabled && g_rt.sound.prepared) {
            static uint64_t s_last_bin_check_ms = 0u;
            if (s_last_bin_check_ms == 0u || now < s_last_bin_check_ms || (now - s_last_bin_check_ms) >= 2500u) {
                s_last_bin_check_ms = now;
                const char *bin_path = g_rt.sound.active_bin_path[0]
                                           ? g_rt.sound.active_bin_path
                                           : ZVP_SOUND_ACTIVE_BIN_PATH;
                if (access(bin_path, F_OK) != 0) {
                    arm_sound_resume(now, 0x80u, true);
                }
            }
        }
#endif
    }

#if ZVP_FEAT_SOUND
    /* 仅在启动门禁通过且 UI 通道就绪后执行，且非 bin_missing 场景强制 >=5000ms 去抖 */
    if (g_rt.sound_resume_armed &&
        g_rt.boot_evaluated && g_rt.bridge.canvas_ready &&
        now >= g_rt.sound_resume_due_ms &&
        (g_rt.wake_quiet_until_ms == 0u ||
         now >= g_rt.wake_quiet_until_ms + ZVP_WAKE_SOUND_EXTRA_MS)) {
        if (!g_rt.sound_resume_urgent &&
            g_rt.last_sound_resume_exec_ms != 0u &&
            (now - g_rt.last_sound_resume_exec_ms) < 5000u) {
            g_rt.sound_resume_armed = false;
            g_rt.sound_resume_reason_mask = 0u;
            return;
        }
        uint32_t rmask = g_rt.sound_resume_reason_mask;
        g_rt.sound_resume_armed = false;
        g_rt.sound_resume_urgent = false;
        g_rt.sound_resume_reason_mask = 0u;
        if (g_rt.shutter_sound_enabled || g_rt.sound.prepared) {
            char rbuf[64];
            format_resume_reasons(rmask, rbuf, sizeof(rbuf));
            g_rt.last_sound_resume_exec_ms = now;
            zvp_logf("[wake] sound rebuild begin (%s)", rbuf);
            zvp_sound_invalidate_for_resume(&g_rt.sound, g_rt.shutter_sound_enabled, rbuf);
            zvp_logf("[wake] sound rebuild end prepared=%d", g_rt.sound.prepared ? 1 : 0);
            g_rt.handled_audio_resume_seq = zvp_sound_hook_get_resume_seq();
            (void)zvp_sound_hook_take_resume_reasons();
        }
    }
#endif
}

enum { INPUT_SLIDE = 1, INPUT_SERVANT, INPUT_CALLBACK, INPUT_CREATE };

static void drain_keylog(void)
{
    static uint32_t key_logs, rocker_logs, wheel_logs;
    static const char *const sources[] = {NULL, "slide", "servant", "callback", "create"};
    while (g_rt.kl_head != g_rt.kl_tail) {
        uint32_t h = g_rt.kl_head;
        zvp_keylog_sample_t sample = g_rt.keylog_queue[h];
        __sync_synchronize();
        g_rt.kl_head = (h + 1u) % ZVP_KEYLOG_QUEUE_SIZE;
        const zvp_infra_input_event_t *ev = &sample.event;
        if ((ev->w0 & 0xFFFF8000u) == 0x15078000u) {
            continue;
        }
        g_rt.diag_last_key_w0 = ev->w0;
        if (sample.source && zvp_input_is_dial_keycode(ev->w0 & ~15u)) {
            if (wheel_logs < 64u) {
                zvp_logf("[mode_dial] wheel #%u src=%s input_ms=%u key=%08x speed=%d step=%d target=%s queued=%d",
                         ++wheel_logs, sources[sample.source], sample.arrival_ms,
                         ev->w0, (int32_t)ev->w2, zvp_input_wheel_step(ev->w0, (int32_t)ev->w2),
                         zvp_input_dial_is_pp(ev->w0) ? "pp" : "mode",
                         sample.consumed ? 1 : 0);
            }
            continue;
        }
        if (sample.source != 0) {
            if (rocker_logs < 256u) {
                zvp_logf("[rocker] #%u src=%s input_ms=%u raw=%08x/%08x/%08x/%08x/%08x/%08x consumed=%d",
                         ++rocker_logs, sources[sample.source], sample.arrival_ms,
                         ev->w0, ev->w1, ev->w2, ev->w3, ev->w4, ev->w5,
                         sample.consumed ? 1 : 0);
            }
            continue;
        }
        bool is_std_rel = ev->w2 == 0u &&
            (ev->w0 == ZVP_KEY_UP || ev->w0 == ZVP_KEY_DOWN ||
             ev->w0 == ZVP_KEY_LEFT || ev->w0 == ZVP_KEY_RIGHT ||
             ev->w0 == ZVP_KEY_MENU || ev->w0 == ZVP_KEY_C1_DEFAULT ||
             ev->w0 == ZVP_KEY_C1_DEFOCUS_AUX);
        if (key_logs < 256u && !is_std_rel) {
            zvp_logf("menu_key #%u: w0=0x%08x w2=0x%08x consumed=%d",
                     ++key_logs, ev->w0, ev->w2, sample.consumed ? 1 : 0);
        }
    }
}

static void runtime_on_animate_at(uint64_t now)
{
    if (!g_rt.plugin_active) {
        return;
    }
    if (g_rt.guard_cleared) {
        zvp_temp_monitor_launch();
    }
    /* 温度读数变化时（UI 线程内）触发一次浮窗同步 */
    {
        static int s_last_tbox = -9999, s_last_tbatt = -9999;
        if (g_rt.temp_box_c10 != s_last_tbox || g_rt.temp_batt_c10 != s_last_tbatt) {
            s_last_tbox = g_rt.temp_box_c10;
            s_last_tbatt = g_rt.temp_batt_c10;
            if (g_rt.temp_display_enabled) {
                zvp_ui_sync_overlay(&g_rt.ui);
            }
        }
    }

    /* 0. 在 UI 主线程安全打印左缘触控/门禁诊断日志（限前 30 条左/右缘 DOWN 或 OPEN_LUT_DRAWER） */
    static uint32_t s_ed_logs = 0u;
    while (g_rt.ed_head != g_rt.ed_tail) {
        uint32_t h = g_rt.ed_head;
        zvp_edge_diag_sample_t ed = g_rt.edge_diag_queue[h];
        __sync_synchronize();
        g_rt.ed_head = (h + 1u) % ZVP_EDGE_DIAG_QUEUE_SIZE;
        s_ed_logs++;
        zvp_logf("edge_tp #%u: raw=(%d,%d) ui=(%d,%d) rot180=%u edge_en=%u menu=%u drw=%u pal=%u pb=%u native_ui=%u watch=%u tact=0x%x",
                 (unsigned)s_ed_logs,
                 (int)ed.raw_x, (int)ed.raw_y, (int)ed.ui_x, (int)ed.ui_y,
                 (unsigned)ed.rot180, (unsigned)ed.edge_en, (unsigned)ed.menu,
                 (unsigned)ed.drw, (unsigned)ed.pal, (unsigned)ed.pb,
                 (unsigned)ed.native_ui, (unsigned)ed.watch, (unsigned)ed.tact);
    }

    /* 0. 在处理触控和按键之前先推进 LVGL 毫秒时基，确保 lv_indev_read 看到准确的帧时间 */
    if (g_rt.lvgl.initialized) {
        zvp_lvgl_port_advance_tick(&g_rt.lvgl, (uint32_t)now);
    }

    /* 1. 排空输入线程 SPSC 按键动作队列 */
    bool had_key_nav = false;
    while (g_rt.q_head != g_rt.q_tail) {
        uint32_t h = g_rt.q_head;
        uint32_t act = g_rt.act_queue[h];
        __sync_synchronize();
        g_rt.q_head = (h + 1u) % ZVP_ACT_QUEUE_SIZE;

        if (act & (ZVP_ACT_NAV_UP | ZVP_ACT_NAV_DOWN | ZVP_ACT_NAV_LEFT |
                   ZVP_ACT_NAV_RIGHT | ZVP_ACT_NAV_ENTER |
                   ZVP_ACT_DIAL_NEXT | ZVP_ACT_DIAL_PREV |
                   ZVP_ACT_TOGGLE_MENU | ZVP_ACT_CLOSE_MENU |
                   ZVP_ACT_TOGGLE_LUT_DRAWER | ZVP_ACT_OPEN_LUT_DRAWER | ZVP_ACT_CLOSE_LUT_DRAWER |
                   ZVP_ACT_TOGGLE_PALETTE | ZVP_ACT_CYCLE_SAFETY_SHUTTER |
                   ZVP_ACT_CYCLE_POSE_GUIDE | ZVP_ACT_TOGGLE_POSE_GUIDE)) {
            had_key_nav = true;
        }
        zvp_runtime_handle_action_mask(act);
    }

    /* 2. 使用事件驱动模式 (LV_INDEV_MODE_EVENT) 直读触控样本：
     *    严格保留每一处 PRESS / RELEASE 状态边沿，并对同帧内连续 MOVE 样本合并到最新坐标 */
    bool drained_touch = false;
    static uint32_t s_tp_ui_logs = 0;
    static bool s_prev_tp_log_down = false;
    static bool s_prev_indev_down = false;
    uint32_t tp_budget = 32u;
    while (g_rt.tp_head != g_rt.tp_tail && tp_budget > 0u) {
        tp_budget--;
        uint32_t h = g_rt.tp_head;
        zvp_touch_sample_t smp = g_rt.touch_queue[h];
        __sync_synchronize();
        g_rt.tp_head = (h + 1u) % ZVP_TOUCH_QUEUE_SIZE;

        g_rt.diag_last_tp_x = smp.x;
        g_rt.diag_last_tp_y = smp.y;
        if (s_tp_ui_logs < 120u && (smp.pressed != s_prev_tp_log_down)) {
            s_tp_ui_logs++;
            zvp_logf("tp ui #%u: raw=(%d,%d) ui=(%d,%d) down=%d",
                     (unsigned)s_tp_ui_logs, (int)smp.raw_x, (int)smp.raw_y,
                     (int)smp.x, (int)smp.y, smp.pressed ? 1 : 0);
        }
        s_prev_tp_log_down = smp.pressed;

        if (smp.pressed && s_prev_indev_down &&
            g_rt.tp_head != g_rt.tp_tail &&
            g_rt.touch_queue[g_rt.tp_head].pressed) {
#if ZVP_FEAT_PALETTE
            if (g_rt.palette.dragging) {
                g_rt.ui.pal_drag_tp_cnt++;
            }
#endif
            continue;
        }
        s_prev_indev_down = smp.pressed;

        g_rt.lvgl.cur_touch_x = smp.x;
        g_rt.lvgl.cur_touch_y = smp.y;
        g_rt.lvgl.cur_touch_pressed = smp.pressed;
        if (zvp_input_has_active_overlay(&g_rt.input) &&
            g_rt.lvgl.initialized && g_rt.lvgl.indev_touch) {
#if ZVP_FEAT_PALETTE
            if (g_rt.palette.dragging) {
                g_rt.ui.pal_drag_tp_cnt++;
            }
#endif
            lv_indev_read(g_rt.lvgl.indev_touch);
            drained_touch = true;
        }
    }
    g_rt.touch_dirty = false;

    bool flip_pending = false;
    if (g_rt.flip_dirty) {
        g_rt.flip_dirty = false;
        flip_pending = true;
    }

#if ZVP_FEAT_ZOOM_LEVER
    if (__atomic_exchange_n(&g_rt.input.mode_dial_open_request, false, __ATOMIC_ACQ_REL)) {
        (void)zvp_mode_dial_queue_push(&g_rt.mode_dial_events, ZVP_DIAL_EV_OPEN_WHEEL, now);
        had_key_nav = true;
    }
#endif
    uint32_t tick_act = zvp_input_tick(&g_rt.input, now);
    if (tick_act != ZVP_ACT_NONE) {
        had_key_nav = true;
#if ZVP_FEAT_ZOOM_LEVER
        if (tick_act & (ZVP_ACT_MODE_DIAL_W | ZVP_ACT_MODE_DIAL_T)) {
            /* 自定义按键长按选择「模式拨盘」：跨过阈值即呼出虚拟模式拨盘 */
            (void)zvp_mode_dial_queue_push(&g_rt.mode_dial_events, ZVP_DIAL_EV_OPEN_WHEEL, now);
        }
#endif
        zvp_runtime_handle_action_mask(tick_act);
    }

#if ZVP_FEAT_ZOOM_LEVER
    /* Submit the dial before background work and logging can delay this frame. */
    bool dial_redraw = false;
    runtime_step_mode_dial(now, &dial_redraw);
    if (dial_redraw && g_rt.input.mode_dial_visible && g_rt.lvgl.disp) {
        uint64_t draw_start = g_rt.mode_dial.dial.moving ? zvp_monotonic_ms() : 0u;
        lv_refr_now(g_rt.lvgl.disp);
        if (draw_start) {
            uint64_t duration = zvp_monotonic_ms() - draw_start;
            if (duration > g_rt.dial_frames.longest_refresh_ms) {
                g_rt.dial_frames.longest_refresh_ms = duration;
            }
        }
    } else if (dial_redraw) {
        had_key_nav = true;
    }
    const zvp_mode_dial_t *dial = &g_rt.mode_dial.dial;
    bool dial_moving = dial->moving || zvp_mode_dial_wheel_animating(dial, now) ||
                       (g_rt.input.mode_dial_visible && dial->snapping &&
                       now >= dial->animated_at_ms && now - dial->animated_at_ms < dial->animation_ms) ||
                       (g_rt.input.mode_dial_visible && !dial->wheel && dial->pp_strip &&
                        now >= dial->pp_animated_at_ms &&
                        now - dial->pp_animated_at_ms < ZVP_DIAL_WHEEL_STEP_MS);
    /* Render above on every input or animation tick. During an isolated
     * motion, coalesce unrelated idle work at the normal idle frequency. */
    static uint64_t background_ms;
    if (dial_moving && g_rt.ui.mode_dial_view.standalone && !drained_touch &&
        !had_key_nav && !flip_pending && !g_rt.aspect_hw_dirty && g_rt.guard_cleared &&
        !g_rt.sound_resume_armed && now - background_ms < 80u) return;
    background_ms = now;
    if (!dial_moving) {
        zvp_dial_frame_stats_t *stats = &g_rt.dial_frames;
        if (stats->frames) {
            zvp_logf("[mode_dial] held frames=%u first_ms=%llu longest_gap_ms=%llu last_ms=%llu refresh_max_ms=%llu callback_max_ms=%llu wait_max_ms=%llu gaps_over_66ms=%u direct=%d fast_frames=%u backoff=%d",
                     stats->frames, (unsigned long long)(stats->first_ms - stats->start_ms),
                     (unsigned long long)stats->longest_gap_ms,
                     (unsigned long long)(stats->last_ms - stats->start_ms),
                     (unsigned long long)stats->longest_refresh_ms,
                     (unsigned long long)stats->longest_callback_ms,
                     (unsigned long long)stats->longest_wait_ms, stats->gaps_over_66ms,
                     g_rt.ui.mode_dial_view.direct_draw ? 1 : 0,
                     stats->cadence.fast_frames, stats->cadence.backed_off ? 1 : 0);
            stats->frames = 0;
        }
        drain_keylog();
        zvp_capture_probe_drain_logs();
    }
#else
    drain_keylog();
    zvp_capture_probe_drain_logs();
#endif

    process_sound_resume_if_needed(now);

    bool aspect_need_sync = false;
#if ZVP_FEAT_ASPECT
    if (g_rt.aspect_hw_dirty) {
        g_rt.aspect_hw_dirty = false;
        if (g_rt.pending_vdf_valid) {
            int16_t vx = g_rt.pending_vdf_x;
            int16_t vy = g_rt.pending_vdf_y;
            int16_t vw = g_rt.pending_vdf_w;
            int16_t vh = g_rt.pending_vdf_h;
            if (!g_rt.aspect.hw.vdf_rect_valid ||
                g_rt.aspect.hw.vdf_rect.x != vx || g_rt.aspect.hw.vdf_rect.y != vy ||
                g_rt.aspect.hw.vdf_rect.w != vw || g_rt.aspect.hw.vdf_rect.h != vh) {
                zvp_aspect_update_vdf_rect(&g_rt.aspect, vx, vy, vw, vh);
                aspect_need_sync = true;
            }
        }
        if (g_rt.pending_panel_valid) {
            uint8_t r0 = g_rt.pending_panel_raw[0];
            uint8_t r1 = g_rt.pending_panel_raw[1];
            bool p16 = (r1 == 2u);
            if (!g_rt.aspect.hw.panel_aspect_valid ||
                g_rt.aspect.hw.vdf_panel_raw[0] != r0 ||
                g_rt.aspect.hw.vdf_panel_raw[1] != r1) {
                zvp_aspect_update_panel_aspect(&g_rt.aspect, p16, r0, r1);
                aspect_need_sync = true;
            }
        }
    }

    static uint64_t s_last_view_poll_ms = 0u;
    bool need_view_poll = g_rt.aspect.enabled;
#if ZVP_FEAT_POSE_GUIDE
    if (zvp_pose_is_active(&g_rt.pose)) {
        need_view_poll = true;
    }
#endif
    if (need_view_poll &&
        (s_last_view_poll_ms == 0u || (now - s_last_view_poll_ms) >= 150u)) {
        s_last_view_poll_ms = now;
        extern void zvp_aspect_poll_native_view_state(bool *out_changed);
        bool view_changed = false;
        zvp_aspect_poll_native_view_state(&view_changed);
        if (view_changed) {
            aspect_need_sync = true;
        }
    }

    if (flip_pending) {
        aspect_need_sync = true;
    }
#endif /* ZVP_FEAT_ASPECT */

#if ZVP_FEAT_PB_FOCUS
    /* 回放对焦框：轮询回放状态，解析当前显示 JPEG 的 Sony MakerNote 对焦点 */
    if (zvp_pb_focus_tick(now)) {
        zvp_ui_sync_overlay(&g_rt.ui);
    }
#endif
    /* 机顶模式键 0x150104B0 长按 0.5s 触发自定义动作（短按仍回放原厂 拍照↔录像 并跳过 S&Q） */
    {
        extern void zvp_mode_btn_tick(uint64_t now_ms);
        zvp_mode_btn_tick(now);
    }

#if ZVP_FEAT_ASPECT
    if (aspect_need_sync) {
        zvp_aspect_recompute(&g_rt.aspect, zvp_input_is_ui_rotated_180(&g_rt.input));
        static uint32_t s_asp_sync_logs = 0u;
        if (s_asp_sync_logs < 32u) {
            s_asp_sync_logs++;
            uint32_t p_push = 0u, p_drain = 0u, p_dl = 0u, p_dh = 0u, p_df = 0u;
            int p_lk = 0;
            zvp_capture_probe_get_stats(&p_push, &p_drain, &p_dl, &p_dh, &p_df, &p_lk);
            zvp_logf("aspect sync #%u: en=%d view=(%d,%d,%d,%d) frame=(%d,%d,%d,%d) menu=%d pb=%d probe=(%u/%u dl=%u dh=%u df=%u lk=%d)",
                     (unsigned)s_asp_sync_logs, g_rt.aspect.enabled ? 1 : 0,
                     (int)g_rt.aspect.layout.view_rect.x, (int)g_rt.aspect.layout.view_rect.y,
                     (int)g_rt.aspect.layout.view_rect.w, (int)g_rt.aspect.layout.view_rect.h,
                     (int)g_rt.aspect.layout.frame_rect.x, (int)g_rt.aspect.layout.frame_rect.y,
                     (int)g_rt.aspect.layout.frame_rect.w, (int)g_rt.aspect.layout.frame_rect.h,
                     g_rt.aspect.hw.camera_in_menu ? 1 : 0,
                     g_rt.aspect.hw.camera_in_playback ? 1 : 0,
                     (unsigned)p_push, (unsigned)p_drain,
                     (unsigned)p_dl, (unsigned)p_dh, (unsigned)p_df, p_lk);
        }
        if (g_rt.aspect.enabled || g_rt.ui.built) {
            zvp_ui_sync_overlay(&g_rt.ui);
        }
    }
#endif /* ZVP_FEAT_ASPECT */

    /* 3. 处理长按阈值定时器与各注册模块后台轮询 */
    if (!g_rt.guard_cleared && g_rt.active_since_ms != 0u &&
        now >= g_rt.active_since_ms &&
        (now - g_rt.active_since_ms) >= ZVP_BOOT_GUARD_HEALTHY_MS) {
        zvp_boot_guard_mark_healthy(&s_bg_ops, ZVP_BOOT_GUARD_PATH);
        g_rt.guard_cleared = true;
        zvp_logf("开机看门狗已解除: 插件已稳定运行 %llums",
                 (unsigned long long)(now - g_rt.active_since_ms));
    }
#if ZVP_FEAT_HIRES
    /* Issue #47：高采/OpenGate 试运行熔断解除——必须在关菜单回到取景态持续稳定满 10 秒才清除 */
    if (g_rt.hires_trial_armed && g_rt.guard_cleared && !zvp_runtime_is_power_quiescing()) {
        if (g_rt.input.menu_visible || g_rt.hires_trial_armed_ms == 0u || now < g_rt.hires_trial_armed_ms) {
            g_rt.hires_trial_armed_ms = now;
        } else if ((now - g_rt.hires_trial_armed_ms) >= ZVP_HIRES_TRIAL_HEALTHY_MS) {
            zvp_runtime_clear_hires_trial("stable_10s");
        }
    }
#endif

    /* 输入定时器已在前面（拨盘推进之前）调用 zvp_input_tick 并分发动作 */
    bool mod_ui_refresh = false;
    bool mod_overlay_sync = false;
    size_t mod_cnt = 0u;
    const zvp_module_t *const *mods = zvp_modules_get(&mod_cnt);
    for (size_t i = 0u; i < mod_cnt; ++i) {
        if (mods[i]->tick) {
            mods[i]->tick(&g_rt, now, &mod_ui_refresh, &mod_overlay_sync);
        }
    }
#if ZVP_FEAT_LUT
    zvp_ui_overlay_lut_drawer_tick(&g_rt, now);
#endif
    if (mod_ui_refresh && g_rt.ui.built) {
        zvp_ui_refresh(&g_rt.ui);
    }
    if (mod_overlay_sync) {
        zvp_ui_sync_overlay(&g_rt.ui);
    }

    if (flip_pending && g_rt.ui.built) {
        zvp_ui_refresh(&g_rt.ui);
        bool asp_disp = false;
        bool pose_disp = false;
#if ZVP_FEAT_ASPECT
        asp_disp = zvp_aspect_should_display(&g_rt.aspect, g_rt.input.menu_visible);
#endif
#if ZVP_FEAT_POSE_GUIDE
        pose_disp = zvp_ui_pose_overlay_should_show(&g_rt.ui, &g_rt);
#endif
        if ((zvp_input_has_active_overlay(&g_rt.input) || asp_disp || pose_disp) &&
            g_rt.ui.scr) {
            lv_obj_invalidate(g_rt.ui.scr);
        }
    }

    /* 4. 仅在 UI 主线程执行 LVGL 刷新与 Sprite 提交（菜单 / 悬浮窗 / 纵横比遮罩 / 零浮窗姿势线稿） */
#if ZVP_FEAT_PB_FOCUS
    {
        static uint64_t s_last_pb_sync_ms = 0u;
        uint32_t pb_poll_ms = g_rt.input.playback_active ? 120u : 250u;
        if (s_last_pb_sync_ms == 0u || (now - s_last_pb_sync_ms) >= pb_poll_ms) {
            s_last_pb_sync_ms = now;
            bool pbf_pb = zvp_pb_focus_is_playback_open();
            bool fast_pb = is_playback_open_fast();
            bool live_pb = pbf_pb || fast_pb;
            extern void zvp_shot_count_pb_tick(bool in_pb, bool just_exited);
            bool just_exited = (!live_pb && g_rt.input.playback_active);
            if (live_pb != g_rt.input.playback_active) {
                g_rt.input.playback_active = live_pb;
                zvp_logf("[pb] playback_active -> %d (pbf=%d fast=%d)",
                         live_pb ? 1 : 0, pbf_pb ? 1 : 0, fast_pb ? 1 : 0);
                zvp_shot_count_pb_tick(live_pb, just_exited);
                zvp_ui_sync_overlay(&g_rt.ui);
            } else if (live_pb) {
                zvp_shot_count_pb_tick(true, false);
            }
        }
    }
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    bool safety_toast_active = (!g_rt.input.menu_visible && g_rt.safety_toast_until_ms != 0u);
#else
    bool safety_toast_active = false;
#endif
#if ZVP_FEAT_PB_FOCUS
    bool pbf_active = g_rt.input.playback_active && zvp_pb_focus_is_active();
#else
    bool pbf_active = false;
#endif
#if ZVP_FEAT_POSE_GUIDE
    bool pose_overlay_active = zvp_ui_pose_overlay_should_show(&g_rt.ui, &g_rt);
#else
    bool pose_overlay_active = false;
#endif
    bool overlay_active = zvp_input_has_active_overlay(&g_rt.input) || safety_toast_active ||
                          pbf_active;
    bool temp_overlay_active = !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
                               g_rt.temp_display_enabled && g_rt.temp_valid;
#if ZVP_FEAT_REC_LOCK
    bool awbl_overlay_active = !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
                               !g_rt.input.playback_active &&
                               !(g_rt.badge_hide_mask & ZVP_BADGE_HIDE_AWBL) &&
                               zvp_rec_lock_is_awb_locked(&g_rt.rec_lock);
#else
    bool awbl_overlay_active = false;
#endif
#if ZVP_FEAT_LUT
    bool lut_badge_overlay_active = !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
                                    !g_rt.input.playback_active &&
                                    !(g_rt.badge_hide_mask & ZVP_BADGE_HIDE_LUT) &&
#if ZVP_FEAT_PALETTE
                                    !g_rt.palette.enabled &&
#endif
#if ZVP_FEAT_ZOOM_LEVER
                                    !g_rt.input.mode_dial_visible &&
#endif
                                    g_rt.lut.active_sel > 0u &&
                                    g_rt.lut.active_sel < g_rt.lut.num_slots;
#else
    bool lut_badge_overlay_active = false;
#endif
#if ZVP_FEAT_FILE_SHARE
    bool share_overlay_active = !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
                                ((g_rt.input.playback_active &&
                                  (g_rt.share.pb_toast_until_ms != 0u ||
                                   g_rt.share.pb_batch_count > 0u)) ||
                                 (!g_rt.input.playback_active &&
                                  !(g_rt.badge_hide_mask & ZVP_BADGE_HIDE_SHARE) &&
                                  (g_rt.share.busy ||
                                   (g_rt.share.desired_enabled && g_rt.share.state != ZVP_SHARE_OFF))));
#else
    bool share_overlay_active = false;
#endif
#if ZVP_FEAT_FILTER_LOG && ZVP_FEAT_PB_FOCUS
    bool pb_lut_overlay_active = !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
                                 g_rt.input.playback_active &&
                                 !(g_rt.badge_hide_mask & ZVP_BADGE_HIDE_PB_LUT);
#else
    bool pb_lut_overlay_active = false;
#endif
#if ZVP_FEAT_ZOOM_LEVER
    bool zfocus_overlay_active = !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
                                 !g_rt.input.playback_active &&
                                 g_rt.zoom_focus_hud_until_ms != 0u;
#else
    bool zfocus_overlay_active = false;
#endif
    bool shots_badge_overlay_active = !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
                                      !g_rt.input.playback_active &&
                                      !(g_rt.badge_hide_mask & ZVP_BADGE_HIDE_SHOTS);
    bool status_overlay_active = temp_overlay_active || awbl_overlay_active ||
                                 lut_badge_overlay_active || share_overlay_active ||
                                 pb_lut_overlay_active || shots_badge_overlay_active ||
                                 zfocus_overlay_active;
#if ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE || (ZVP_FEAT_FILTER_LOG && ZVP_FEAT_PB_FOCUS)
    if (lut_badge_overlay_active || share_overlay_active || pb_lut_overlay_active ||
        shots_badge_overlay_active) {
        static uint64_t s_last_lut_pos_poll_ms = 0u;
        uint32_t lut_pos_ms = g_rt.input.playback_active ? 200u : 450u;
        if (s_last_lut_pos_poll_ms == 0u || (now - s_last_lut_pos_poll_ms) >= lut_pos_ms) {
            s_last_lut_pos_poll_ms = now;
            zvp_ui_overlay_lut_badge_poll_pos();
        }
    }
#endif
    bool any_display_active = overlay_active || status_overlay_active || pose_overlay_active;
#if ZVP_FEAT_ASPECT
    bool aspect_active = zvp_aspect_should_display(&g_rt.aspect, g_rt.input.menu_visible);
#else
    bool aspect_active = false;
#endif
    /* 右上角合并状态浮窗按需渲染：仅文本/颜色/位置/显隐变化时置位，由 overlay_status.c 维护 */
    bool status_redraw_pending = zvp_ui_overlay_status_redraw_pending();
    if ((any_display_active || aspect_active || status_redraw_pending) && g_rt.lvgl.initialized) {
        static uint64_t s_last_static_lvgl_ms = 0u;
        /* 仅状态浮窗显示时不做周期渲染：数值/状态不变就不跑 LVGL，避免 10Hz 空转 */
        bool status_only = status_overlay_active && !overlay_active && !aspect_active && !pose_overlay_active;
        bool run_lvgl = overlay_active || status_redraw_pending || mod_overlay_sync ||
                        aspect_need_sync || flip_pending || drained_touch || had_key_nav ||
                        (!status_only && (s_last_static_lvgl_ms == 0u ||
                                          (now - s_last_static_lvgl_ms) >= 100u));
        if (run_lvgl) {
            if (!overlay_active) {
                s_last_static_lvgl_ms = now;
            }
#if ZVP_FEAT_PALETTE
            bool pal_drag = g_rt.palette.dragging;
            uint64_t lv_t0 = pal_drag ? zvp_monotonic_ms() : 0u;
#endif
            zvp_lvgl_port_render(&g_rt.lvgl);
            if ((drained_touch || had_key_nav || status_redraw_pending ||
                 mod_overlay_sync || aspect_need_sync || flip_pending) && g_rt.lvgl.disp) {
                /* 触摸/按键/状态浮窗/姿势切姿淡出变化后当帧立即同步提交，不等待刷新定时器对齐 */
                lv_refr_now(g_rt.lvgl.disp);
            }
            if (status_redraw_pending) {
                zvp_ui_overlay_status_redraw_clear();
            }
#if ZVP_FEAT_PALETTE
            if (pal_drag) {
                uint32_t lv_dt = (uint32_t)(zvp_monotonic_ms() - lv_t0);
                if (lv_dt > g_rt.ui.pal_drag_max_lvgl_ms) {
                    g_rt.ui.pal_drag_max_lvgl_ms = lv_dt;
                }
            }
#endif
        }
    }
}

void zvp_runtime_on_animate(void)
{
    runtime_on_animate_at(zvp_monotonic_ms());
}

static bool runtime_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now)
{
    if (!rt) {
        return false;
    }
    if (!rt->guard_cleared) {
        return true;
    }
    size_t mod_cnt = 0u;
    const zvp_module_t *const *mods = zvp_modules_get(&mod_cnt);
    for (size_t i = 0u; i < mod_cnt; ++i) {
        if (mods[i]->needs_fast_tick && mods[i]->needs_fast_tick(rt, now)) {
            return true;
        }
    }
    return false;
}

void zvp_runtime_ui_frame_tick(void)
{
    if (__atomic_load_n(&g_rt.shutting_down, __ATOMIC_ACQUIRE) || should_bypass_all()) {
        return;
    }

    long tid = zvp_gettid();
    if (g_rt.ui_tid == 0) {
        g_rt.ui_tid = tid;
    } else if (tid != g_rt.ui_tid) {
        return;
    }

    if (__atomic_load_n(&g_rt.suspend_active, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&g_rt.power_off_seen, __ATOMIC_ACQUIRE)) {
        /* 兜底自愈：若 MprIf::Suspend 置位后系统经 STR/非按键事件唤醒或中途取消休眠，
         * 未触发 UBbbSuspend(false) 时由时钟跳变 / UI 停顿 / 8s 存活超时自动解除挂起静默 */
        uint64_t check_now = zvp_monotonic_ms();
        bool woke = false;
        int64_t ref_ms = 0;
        bool is_boot = false;
        if (read_str_ref_clock_ms(&ref_ms, &is_boot) &&
            g_rt.has_wall_mono_diff && g_rt.wall_mono_is_boottime == is_boot) {
            int64_t delta = (ref_ms - (int64_t)check_now) - g_rt.last_wall_mono_diff_ms;
            if (delta < 0) delta = -delta;
            if (delta > 1500LL) {
                woke = true;
            }
        }
        uint64_t enter_ms = __atomic_load_n(&g_rt.suspend_enter_ms, __ATOMIC_ACQUIRE);
        if (!woke && g_rt.last_resume_check_ms != 0u && check_now > g_rt.last_resume_check_ms + 3000u) {
            woke = true;
        }
        if (!woke && enter_ms != 0u && check_now >= enter_ms + 8000u) {
            woke = true;
        }
        if (woke) {
            __atomic_store_n(&g_rt.suspend_active, false, __ATOMIC_RELEASE);
            __atomic_store_n(&g_rt.suspend_enter_ms, 0u, __ATOMIC_RELEASE);
            __atomic_store_n(&g_rt.power_resume_ms, check_now, __ATOMIC_RELEASE);
            __atomic_add_fetch(&g_rt.power_resume_seq, 1u, __ATOMIC_ACQ_REL);
        }
    }

    if (__atomic_load_n(&g_rt.power_off_seen, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&g_rt.suspend_active, __ATOMIC_ACQUIRE)) {
        /* 关机/自动休眠瞬态静默：通知注册模块、降回默认 30Hz 节奏并冻结轮询与日志 */
        size_t mod_cnt = 0u;
        const zvp_module_t *const *mods = zvp_modules_get(&mod_cnt);
        for (size_t i = 0u; i < mod_cnt; ++i) {
            if (mods[i]->on_power_quiesce) {
                mods[i]->on_power_quiesce(&g_rt);
            }
        }
        if (g_rt.bridge.ws_fast_active) {
            zvp_bridge_set_fast_cadence(&g_rt.bridge, false);
        }
        return;
    }

    static volatile int s_in_anim = 0;
    if (s_in_anim != 0) {
        return;
    }
    s_in_anim = 1;

    uint64_t now = zvp_monotonic_ms();
    ensure_boot_evaluated_ui_thread(now);

    if (g_rt.plugin_active) {
        if (!g_rt.bridge.canvas_ready && !g_rt.bridge.canvas_failed) {
            zvp_bridge_ensure_canvas(&g_rt.bridge);
        }

        /* Keep short wheel slides independent of the W/T hold measurements. */
#if ZVP_FEAT_ZOOM_LEVER
        static zvp_mode_dial_cadence_t wheel_rate;
#endif
        bool want_60hz = g_rt.input.menu_visible || g_rt.input.mini_widget_visible ||
                         g_rt.input.lut_drawer_open ||
#if ZVP_FEAT_FOCUS_BRACKET
                         zvp_fb_is_running(&g_rt.fb) ||
#endif
#if ZVP_FEAT_FILM_BRACKET
                         zvp_fbrk_is_active(&g_rt.fbrk) ||
#endif
#if ZVP_FEAT_ZOOM_LEVER
                         (__atomic_load_n(&g_rt.input.zoom_focus_far_held, __ATOMIC_ACQUIRE) != 0u) ||
                         (__atomic_load_n(&g_rt.input.zoom_focus_near_held, __ATOMIC_ACQUIRE) != 0u) ||
                         (g_rt.zoom_focus_pending_dir != 0u) ||
                         g_rt.rack_running ||
#endif
                         g_rt.input.c1_is_down || g_rt.input.fn_is_down;
        for (unsigned i = 0; i < ZVP_INPUT_MAX_EXTRA_FLOATS && !want_60hz; ++i) {
            want_60hz = g_rt.input.extra_floats[i].visible;
        }
#if ZVP_FEAT_ZOOM_LEVER
        const uint64_t prev_step = g_rt.mode_dial.last_ms;
        bool wheel_before = zvp_mode_dial_wheel_animating(&g_rt.mode_dial.dial, prev_step);
        bool dial_fast = !want_60hz && g_rt.ui.mode_dial_view.standalone &&
                         ((g_rt.mode_dial.dial.moving && g_rt.dial_frames.cadence.fast) ||
                          (wheel_before && wheel_rate.fast));
#else
        bool dial_fast = false;
#endif
        zvp_bridge_set_fast_cadence(&g_rt.bridge, want_60hz || dial_fast);

        bool has_pending = (g_rt.q_head != g_rt.q_tail) ||
                           (g_rt.tp_head != g_rt.tp_tail) ||
#if ZVP_FEAT_ZOOM_LEVER
                           zvp_mode_dial_queue_pending(&g_rt.mode_dial_events) ||
#endif
                           g_rt.touch_dirty || g_rt.flip_dirty;
        /* 使用 6ms 门槛避免误杀 8~11ms 正常 60Hz 抖动帧，仍过滤 0~5ms catch-up 追帧 */
        uint64_t tick_interval = (has_pending || runtime_needs_fast_tick(&g_rt, now)) ? 6u : 100u;
        if (has_pending || g_rt.last_anim_ms == 0u || (now - g_rt.last_anim_ms) >= tick_interval) {
            g_rt.last_anim_ms = now;
            g_rt.bridge.anim_ticks++;
#if ZVP_FEAT_ZOOM_LEVER
            zvp_dial_frame_stats_t *stats = &g_rt.dial_frames;
            if (stats->frames && g_rt.mode_dial.dial.moving &&
                stats->callback_end_ms && now >= stats->callback_end_ms) {
                uint64_t wait = now - stats->callback_end_ms;
                if (wait > stats->longest_wait_ms) stats->longest_wait_ms = wait;
            }
            uint64_t last_frame = stats->last_ms, last_start = stats->start_ms;
            runtime_on_animate_at(now);
            if (stats->frames && g_rt.mode_dial.dial.moving) {
                stats->callback_end_ms = zvp_monotonic_ms();
                uint64_t duration = stats->callback_end_ms - now;
                if (duration > stats->longest_callback_ms) stats->longest_callback_ms = duration;
                if (stats->frames > 1 && stats->start_ms == last_start &&
                    stats->last_ms > last_frame && !want_60hz && g_rt.bridge.ws_timing_valid &&
                    g_rt.bridge.ws_orig_interval_us >= 30000u && g_rt.bridge.ws_orig_interval_us <= 36000u &&
                    g_rt.ui.mode_dial_view.standalone) {
                    zvp_mode_dial_check_cadence(&stats->cadence, stats->last_ms - last_frame,
                                                 duration, g_rt.bridge.ws_fast_active);
                }
            }
            /* A single click is too short to spend three frames warming up.
             * Try the existing fast ticker after a cheap first draw, only on
             * a validated 30 Hz widget. Back off on overload as for W/T. */
            if (!want_60hz && g_rt.ui.mode_dial_view.standalone &&
                g_rt.bridge.ws_timing_valid && g_rt.bridge.ws_orig_interval_us >= 30000u &&
                g_rt.bridge.ws_orig_interval_us <= 36000u &&
                zvp_mode_dial_wheel_animating(&g_rt.mode_dial.dial, now)) {
                uint64_t cost = zvp_monotonic_ms() - now;
                if (!wheel_before) {
                    wheel_rate = (zvp_mode_dial_cadence_t){.fast = cost <= 7u};
                } else if (now > prev_step) {
                    zvp_mode_dial_check_cadence(&wheel_rate, now - prev_step, cost,
                                                g_rt.bridge.ws_fast_active);
                }
                zvp_bridge_set_fast_cadence(&g_rt.bridge, wheel_rate.fast);
            } else {
                wheel_rate = (zvp_mode_dial_cadence_t){0};
                if (dial_fast && (!g_rt.mode_dial.dial.moving || !stats->cadence.fast)) {
                    zvp_bridge_set_fast_cadence(&g_rt.bridge, false);
                }
            }
            /* Sony can replay several animation ticks before a single present.
             * Leave a gap after painting so a slow frame cannot keep the
             * animator permanently behind. Input edges still run immediately. */
            if (g_rt.input.mode_dial_visible) {
                uint64_t end = zvp_monotonic_ms();
                uint64_t slack = g_rt.bridge.ws_fast_active ? 8u : 0u;
                if (end > now + slack) g_rt.last_anim_ms = end - slack;
            }
#else
            runtime_on_animate_at(now);
#endif
        }
    }

    s_in_anim = 0;
}

static void ui_thread_bootstrap_if_needed(void)
{
    if (zvp_runtime_is_power_quiescing() || should_bypass_all()) {
        return;
    }
    if (g_rt.bridge.ticker_ready || g_rt.bridge.ticker_failed) {
        return;
    }

    static volatile int s_in_boot = 0;
    if (!__sync_bool_compare_and_swap(&s_in_boot, 0, 1)) {
        return;
    }

    if (!g_rt.bridge.ticker_ready && !g_rt.bridge.ticker_failed) {
        zvp_bridge_ensure_ticker(&g_rt.bridge);
    }

    __sync_synchronize();
    s_in_boot = 0;
}

/* ============================================================================
 * Sony UI 主线程哨兵钩子 + 输入/createEvent 总闸阻断钩子
 * ========================================================================== */

typedef void  (*fn_widget_set_mode_t)(void *self, int mode);
typedef void  (*fn_set_disp_state_t)(void *self, bool disp);
typedef int   (*fn_snd_event_t)(zvp_infra_input_event_t *ev);
typedef int   (*fn_cb_panel_t)(int dev, zvp_infra_input_event_t *ev);
typedef int   (*fn_cb_tp_t)(int dev, zvp_infra_input_event_t *ev);
typedef void *(*fn_create_event_t)(void *self, unsigned long ev_id, unsigned char flag);
typedef void  (*fn_set_flip_t)(void *self, bool flip, bool b2);
typedef void  (*fn_set_r180_t)(void *self, bool r180);

void _ZN2ux6wgtsys6Widget7setModeENS0_10WidgetModeE(void *self, int mode)
{
    static fn_widget_set_mode_t real_fn = NULL;
    if (!real_fn) {
        real_fn = (fn_widget_set_mode_t)dlsym(RTLD_NEXT, "_ZN2ux6wgtsys6Widget7setModeENS0_10WidgetModeE");
    }
    if (real_fn) {
        real_fn(self, mode);
    }
    ui_thread_bootstrap_if_needed();
}

void _ZN2ux6wgtsys6Widget7setModeENS1_10WidgetModeE(void *self, int mode)
{
    static fn_widget_set_mode_t real_fn = NULL;
    if (!real_fn) {
        real_fn = (fn_widget_set_mode_t)dlsym(RTLD_NEXT, "_ZN2ux6wgtsys6Widget7setModeENS1_10WidgetModeE");
    }
    if (real_fn) {
        real_fn(self, mode);
    }
    ui_thread_bootstrap_if_needed();
}

void _ZN20LayoutableWidgetBase12setDispStateEb(void *self, bool disp)
{
    static fn_set_disp_state_t real_fn = NULL;
    if (!real_fn) {
        real_fn = (fn_set_disp_state_t)dlsym(RTLD_NEXT, "_ZN20LayoutableWidgetBase12setDispStateEb");
    }
    if (real_fn) {
        real_fn(self, disp);
    }
    ui_thread_bootstrap_if_needed();
}

static bool is_touch_event(const zvp_infra_input_event_t *ev)
{
    if (!ev) return false;
    return (ev->w0 == ZVP_EV_W0_TOUCH_MAGIC) || ((ev->w1 & 0xFFFFu) == ZVP_EV_TYPE_TOUCH);
}

#define ZVP_ACT_MODE_DIAL_ALL (ZVP_ACT_MODE_DIAL_W | ZVP_ACT_MODE_DIAL_T | \
                               ZVP_ACT_MODE_DIAL_CONFIRM | ZVP_ACT_MODE_DIAL_CANCEL)

/* 拨盘动作走独立的带时间戳多生产者队列（保留按下/松开先后与时刻），不进入通用动作队列 */
static void enqueue_mode_dial_actions(uint32_t act, bool is_press, uint64_t now_ms)
{
#if ZVP_FEAT_ZOOM_LEVER
    if (act & ZVP_ACT_MODE_DIAL_ALL) {
        zvp_mode_dial_queue_push_actions(&g_rt.mode_dial_events, act, is_press, now_ms);
    }
#else
    (void)act;
    (void)is_press;
    (void)now_ms;
#endif
}

static void enqueue_action_mask(uint32_t act)
{
    uint32_t q_act = act & ~(ZVP_ACT_CONSUME_SYS | ZVP_ACT_DEFER_C1 | ZVP_ACT_REPLAY_C1 |
                             ZVP_ACT_DEFER_FN | ZVP_ACT_REPLAY_FN |
                             ZVP_ACT_DEFER_DEL | ZVP_ACT_REPLAY_DEL | ZVP_ACT_MODE_DIAL_ALL);
    if (q_act == ZVP_ACT_NONE) {
        return;
    }
    uint32_t tail = g_rt.q_tail;
    uint32_t next = (tail + 1u) % ZVP_ACT_QUEUE_SIZE;
    if (next != g_rt.q_head) {
        g_rt.act_queue[tail] = q_act;
        __sync_synchronize();
        g_rt.q_tail = next;
    }
}

#if ZVP_FEAT_ZOOM_LEVER
/* 输入线程（createEvent 直达路径）触发自定义按键动作时的入队：
 * 模式拨盘位走独立带时间戳队列，其余插件动作走通用动作队列（由 UI 线程消费）。 */
static void enqueue_center_remap_actions(uint32_t act, uint64_t now_ms)
{
    if (act & (ZVP_ACT_MODE_DIAL_W | ZVP_ACT_MODE_DIAL_T)) {
        (void)zvp_mode_dial_queue_push(&g_rt.mode_dial_events, ZVP_DIAL_EV_OPEN_WHEEL, now_ms);
    }
    enqueue_action_mask(act);
}
#endif

static void enqueue_touch_sample(int16_t raw_x, int16_t raw_y, int16_t x, int16_t y, bool pressed)
{
    uint32_t tail = g_rt.tp_tail;
    uint32_t next = (tail + 1u) % ZVP_TOUCH_QUEUE_SIZE;
    if (next == g_rt.tp_head) {
        return;
    }
    g_rt.touch_queue[tail].raw_x = raw_x;
    g_rt.touch_queue[tail].raw_y = raw_y;
    g_rt.touch_queue[tail].x = x;
    g_rt.touch_queue[tail].y = y;
    g_rt.touch_queue[tail].pressed = pressed;
    __sync_synchronize();
    g_rt.tp_tail = next;
}

static void enqueue_keylog(zvp_keylog_sample_t sample)
{
    uint32_t tail = g_rt.kl_tail;
    uint32_t next = (tail + 1u) % ZVP_KEYLOG_QUEUE_SIZE;
    if (next == g_rt.kl_head) {
        return;
    }
    g_rt.keylog_queue[tail] = sample;
    __sync_synchronize();
    g_rt.kl_tail = next;
}

static void enqueue_edge_diag(const zvp_edge_diag_sample_t *ed)
{
    if (!ed || g_rt.ed_total_cnt >= 30u) {
        return;
    }
    uint32_t tail = g_rt.ed_tail;
    uint32_t next = (tail + 1u) % ZVP_EDGE_DIAG_QUEUE_SIZE;
    if (next == g_rt.ed_head) {
        return;
    }
    g_rt.edge_diag_queue[tail] = *ed;
    g_rt.ed_total_cnt++;
    __sync_synchronize();
    g_rt.ed_tail = next;
}

static void enqueue_wheel_pulse(uint32_t event, int32_t speed, uint8_t source, uint64_t now)
{
#if ZVP_FEAT_ZOOM_LEVER
    int step = zvp_input_wheel_step(event, speed);
    if (!step) return;
    bool queued = zvp_input_dial_is_pp(event)
                  ? zvp_mode_dial_queue_pp_wheel(&g_rt.mode_dial_events, step, now)
                  : zvp_mode_dial_queue_wheel(&g_rt.mode_dial_events, step, now);
    enqueue_keylog((zvp_keylog_sample_t){
        .event = {.w0 = event, .w2 = (uint32_t)speed}, .arrival_ms = (uint32_t)now,
        .source = source, .consumed = queued});
#else
    (void)event;
    (void)speed;
    (void)source;
    (void)now;
#endif
}

#define ZVP_SUPPRESS_SLOTS 8u
typedef struct zvp_suppress_slot {
    volatile long tid;
    uint32_t wheel_echo;
    volatile uint64_t until_ms;
} zvp_suppress_slot_t;

static zvp_suppress_slot_t s_suppress_slots[ZVP_SUPPRESS_SLOTS];

static void mark_thread_suppress(long tid, bool enable, uint32_t wheel_echo)
{
    uint64_t deadline = enable ? (zvp_monotonic_ms() + 15u) : 0u;
    int empty_idx = -1;
    for (int i = 0; i < (int)ZVP_SUPPRESS_SLOTS; ++i) {
        if (s_suppress_slots[i].tid == tid) {
            s_suppress_slots[i].wheel_echo = wheel_echo;
            s_suppress_slots[i].until_ms = deadline;
            __sync_synchronize();
            return;
        }
        if (empty_idx < 0 && s_suppress_slots[i].tid == 0L) {
            empty_idx = i;
        }
    }
    if (enable && empty_idx >= 0) {
        if (__sync_bool_compare_and_swap(&s_suppress_slots[empty_idx].tid, 0L, tid)) {
            s_suppress_slots[empty_idx].wheel_echo = wheel_echo;
            s_suppress_slots[empty_idx].until_ms = deadline;
            __sync_synchronize();
        }
    }
}

#if ZVP_FEAT_ZOOM_LEVER
/* FW 2.03's signed-speed callback sends the raw packet, then immediately
 * creates one directional event on that same thread. Match that single echo
 * by ID, so adjacent real clicks (including reversals) stay independent. */
static bool take_wheel_echo(long tid, uint32_t event)
{
    for (unsigned i = 0; i < ZVP_SUPPRESS_SLOTS; ++i) {
        if (s_suppress_slots[i].tid == tid) {
            uint32_t expected = s_suppress_slots[i].wheel_echo;
            s_suppress_slots[i].wheel_echo = 0;
            return expected && expected == event;
        }
    }
    return false;
}
#endif

static bool should_suppress_thread(long tid)
{
    uint64_t now = zvp_monotonic_ms();
    for (int i = 0; i < (int)ZVP_SUPPRESS_SLOTS; ++i) {
        if (s_suppress_slots[i].tid == tid) {
            uint64_t until = s_suppress_slots[i].until_ms;
            return (until != 0u && now <= until);
        }
    }
    return false;
}

static bool is_dial_event_id(unsigned long ev_id)
{
    uint32_t c = (uint32_t)ev_id;
    return (c >= 0x15070030u && c <= 0x1507004Fu) ||
           (c >= 0x150700D0u && c <= 0x150700DFu) ||
           (c >= 0x150701C0u && c <= 0x150701CFu);
}

static bool is_shutter_event_id(unsigned long ev_id)
{
    uint32_t c = (uint32_t)ev_id;
    return (c >= 0x15010020u && c <= 0x1501003Fu) ||
           (c >= 0x15010230u && c <= 0x1501029Fu);
}

static bool is_power_event_id(unsigned long ev_id)
{
    return zvp_input_is_power_keycode((uint32_t)ev_id);
}

static bool is_touch_event_id(unsigned long ev_id)
{
    uint32_t c = (uint32_t)ev_id;
    return ((c & 0xFFFFFFF0u) == 0x11013000u ||
            c == 0x17005004u || c == 0x17005005u);
}

static bool is_sensor_noise_event_id(uint32_t ev_id)
{
    return zvp_input_is_sensor_noise_keycode(ev_id);
}

static void trigger_shutter_sound_if_enabled(uint64_t now)
{
#if ZVP_FEAT_SOUND
    if (!g_rt.plugin_active || !g_rt.shutter_sound_enabled || zvp_runtime_is_power_quiescing()) {
        return;
    }
    if (zvp_shutter_should_play_on_key(&g_rt.shutter_burst, now)) {
        g_rt.last_shutter_trig_ms = now;
        /* 输入线程快路径只允许零阻塞播音（确保已在 UI 主线程提前 prepare） */
        (void)zvp_sound_play_prepared(&g_rt.sound, now);
    }
#else
    (void)now;
#endif
}

bool zvp_runtime_on_exposure_osal_msg(uint32_t msg_id,
                                      const uint8_t *pkt,
                                      uint32_t pkt_len,
                                      const char *src_tag)
{
    (void)msg_id;
    (void)src_tag;
#if ZVP_FEAT_SOUND || ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET
    zvp_shutter_exp_pkt_t exp_pkt;
    if (!zvp_osal_parse_exposure_pkt_inline(pkt, pkt_len, &exp_pkt)) {
        return false;
    }
#if ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET
    __atomic_add_fetch(&g_rt.fb_exp_seq, 1u, __ATOMIC_RELEASE);
#endif
#if ZVP_FEAT_SOUND
    if (!g_rt.plugin_active || !g_rt.shutter_sound_enabled ||
        should_bypass_all() || zvp_runtime_is_power_quiescing()) {
        return false;
    }
    uint64_t now = zvp_monotonic_ms();
    if (zvp_shutter_should_play_on_exposure(&g_rt.shutter_burst, &exp_pkt, now)) {
        g_rt.last_shutter_trig_ms = now;
        return zvp_sound_play_prepared(&g_rt.sound, now);
    }
#else
    (void)exp_pkt;
#endif
    return false;
#else
    (void)pkt;
    (void)pkt_len;
    return false;
#endif
}

static bool is_playback_open_fast(void)
{
#if defined(__arm__) && !defined(ZVP_HOST_TEST)
    typedef bool (*fn_pb_bool_t)(void);
    static fn_pb_bool_t s_fn_pb_open = NULL;
    static fn_pb_bool_t s_fn_pb_exist = NULL;
    static volatile int s_looked = 0;
    fn_pb_bool_t fn_open = __atomic_load_n(&s_fn_pb_open, __ATOMIC_ACQUIRE);
    fn_pb_bool_t fn_exist = __atomic_load_n(&s_fn_pb_exist, __ATOMIC_ACQUIRE);
    if (!fn_open && !fn_exist && !__atomic_load_n(&s_looked, __ATOMIC_RELAXED)) {
        fn_open = (fn_pb_bool_t)zvp_hal_find_sym(
            "_ZN18WrapperSettingUtil14isPlaybackOpenEv", "/usr/lib/viewUnified2.so");
        fn_exist = (fn_pb_bool_t)zvp_hal_find_sym(
            "_ZN27CmnForUseMultipleViewStatus20getPbExistenceStatusEv", "/usr/lib/viewUnified2.so");
        if (fn_open) {
            __atomic_store_n(&s_fn_pb_open, fn_open, __ATOMIC_RELEASE);
        }
        if (fn_exist) {
            __atomic_store_n(&s_fn_pb_exist, fn_exist, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&s_looked, 1, __ATOMIC_RELEASE);
    }
    return (fn_exist && fn_exist()) || (fn_open && fn_open());
#else
    return false;
#endif
}

static uint8_t probe_native_ui_open_mask_fast(void)
{
#if defined(__arm__) && !defined(ZVP_HOST_TEST)
    typedef bool (*fn_view_status_t)(void);
    static fn_view_status_t s_fn_menu = NULL;
    static volatile int s_looked_menu = 0;
    fn_view_status_t fn_m = __atomic_load_n(&s_fn_menu, __ATOMIC_ACQUIRE);
    if (!fn_m && !__atomic_load_n(&s_looked_menu, __ATOMIC_RELAXED)) {
        fn_m = (fn_view_status_t)dlsym(RTLD_DEFAULT, "_ZN27CmnForUseMultipleViewStatus22getMenuExistenceStatusEv");
        if (fn_m) {
            __atomic_store_n(&s_fn_menu, fn_m, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&s_looked_menu, 1, __ATOMIC_RELEASE);
    }
    uint8_t mask = 0u;
    if (fn_m && fn_m()) {
        mask |= 0x01u;
    }
#if ZVP_FEAT_NATIVE_TOUCH
    if (zvp_menu_touch_is_fn_open_fast()) {
        mask |= 0x02u;
    }
#endif
    return mask;
#else
    return 0u;
#endif
}

static bool is_native_ui_open_fast(void)
{
    return probe_native_ui_open_mask_fast() != 0u;
}

/* 输入线程快路径：<10us，严禁磁盘 I/O、usleep、LVGL 或 libObj 调用 */
static uint32_t dispatch_event_fast(const zvp_infra_input_event_t *ev, bool native_slide, bool servant)
{
    if (!g_rt.plugin_active || !ev) {
        return ZVP_ACT_NONE;
    }

    if (is_touch_event(ev)) {
        /* libObj.so 0x11cb80 (callback_tp_raw) / 0x11e6ae 与实机坐标确认：
         * _InfraInputEvent 偏移 +4 (w1 低16位) = Y (0..479)，偏移 +6 (w1 高16位) = X (0..639) */
        int16_t raw_x = ZVP_TOUCH_UNPACK_X(ev->w1);
        int16_t raw_y = ZVP_TOUCH_UNPACK_Y(ev->w1);
        bool is_down = (ev->w2 != 0u);
        if (is_down && __atomic_exchange_n(&g_rt.suspend_active, false, __ATOMIC_ACQ_REL)) {
            uint64_t tnow = zvp_monotonic_ms();
            __atomic_store_n(&g_rt.suspend_enter_ms, 0u, __ATOMIC_RELEASE);
            __atomic_store_n(&g_rt.power_resume_ms, tnow, __ATOMIC_RELEASE);
            __atomic_add_fetch(&g_rt.power_resume_seq, 1u, __ATOMIC_ACQ_REL);
        }
        bool was_down = g_rt.input.touch_pressed;
        static uint8_t s_last_native_mask = 0u;
        if (is_down && !was_down &&
            !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open) {
            g_rt.input.playback_active = is_playback_open_fast();
            s_last_native_mask = probe_native_ui_open_mask_fast();
            g_rt.input.native_ui_open = (s_last_native_mask != 0u);
#if ZVP_FEAT_PALETTE
            g_rt.input.palette_active = g_rt.palette.enabled;
#else
            g_rt.input.palette_active = false;
#endif
        }
        uint32_t tact = zvp_input_process_touch(&g_rt.input, raw_x, raw_y, is_down);
        if (g_rt.ed_total_cnt < 30u &&
            (((raw_x <= 120 || raw_x >= 520) && is_down && !was_down) ||
             ((tact & (ZVP_ACT_OPEN_LUT_DRAWER | ZVP_ACT_TOGGLE_POSE_GUIDE)) != 0u))) {
            bool rot180 = zvp_input_is_ui_rotated_180(&g_rt.input);
            int16_t ui_x = raw_x < 0 ? 0 : (raw_x >= ZVP_SCREEN_WIDTH ? ZVP_SCREEN_WIDTH - 1 : raw_x);
            int16_t ui_y = raw_y < 0 ? 0 : (raw_y >= ZVP_SCREEN_HEIGHT ? ZVP_SCREEN_HEIGHT - 1 : raw_y);
            if (rot180) {
                ui_x = (int16_t)((ZVP_SCREEN_WIDTH - 1) - ui_x);
                ui_y = (int16_t)((ZVP_SCREEN_HEIGHT - 1) - ui_y);
            }
            zvp_edge_diag_sample_t ed;
            ed.raw_x = raw_x;
            ed.raw_y = raw_y;
            ed.ui_x = ui_x;
            ed.ui_y = ui_y;
            ed.tact = tact;
            ed.rot180 = rot180 ? 1u : 0u;
            ed.edge_en = g_rt.input.edge_swipe_enabled ? 1u : 0u;
            ed.menu = g_rt.input.menu_visible ? 1u : 0u;
            ed.drw = g_rt.input.lut_drawer_open ? 1u : 0u;
            ed.pal = g_rt.input.palette_active ? 1u : 0u;
            ed.pb = g_rt.input.playback_active ? 1u : 0u;
            ed.native_ui = s_last_native_mask;
            ed.watch = g_rt.input.edge_watch_active ? 1u : 0u;
            enqueue_edge_diag(&ed);
        }
        uint32_t drawer_ev = tact & (ZVP_ACT_OPEN_LUT_DRAWER | ZVP_ACT_CLOSE_LUT_DRAWER |
                                     ZVP_ACT_TOGGLE_LUT_DRAWER | ZVP_ACT_TOGGLE_POSE_GUIDE);
        if (drawer_ev != 0u) {
            enqueue_action_mask(drawer_ev);
        }
        if ((tact & ZVP_ACT_CONSUME_SYS) &&
            (tact & (ZVP_ACT_TOUCH_DOWN | ZVP_ACT_TOUCH_MOVE | ZVP_ACT_TOUCH_UP))) {
            enqueue_touch_sample(raw_x, raw_y, g_rt.input.touch_x, g_rt.input.touch_y, g_rt.input.touch_pressed);
            g_rt.touch_dirty = true;
            __sync_synchronize();
        }
        return (tact & ZVP_ACT_CONSUME_SYS) ? ZVP_ACT_CONSUME_SYS : ZVP_ACT_NONE;
    }

    uint32_t keycode = ev->w0;
    uint64_t now = zvp_monotonic_ms();
    bool pwr_woke = zvp_input_step_power_state(&g_rt.power_off_seen, keycode, ev->w2);
    bool susp_woke = zvp_input_clear_suspend_on_input(&g_rt.suspend_active, keycode, ev->w2);
    if (susp_woke) {
        __atomic_store_n(&g_rt.suspend_enter_ms, 0u, __ATOMIC_RELEASE);
    }
    if (pwr_woke || susp_woke) {
        __atomic_store_n(&g_rt.power_resume_ms, now, __ATOMIC_RELEASE);
        __atomic_add_fetch(&g_rt.power_resume_seq, 1u, __ATOMIC_ACQ_REL);
    }
    /* S2 快门全按按下 (0x15010030)：不拦截，仅异步触发自定义快门音 */
    if (keycode == 0x15010030u && ev->w2 != 0u) {
        trigger_shutter_sound_if_enabled(now);
    }
    bool was_menu = g_rt.input.menu_visible || g_rt.input.lut_drawer_open;
    uint32_t kact = ZVP_ACT_NONE;
    if (!g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
        (g_rt.input.extra_floats[2].visible || g_rt.input.extra_floats[3].visible) &&
        (keycode == ZVP_KEY_ENTER || keycode == ZVP_KEY_LEGACY_ENTER)) {
        bool is_press = (ev->w2 != 0u);
        kact = ZVP_ACT_CONSUME_SYS;
        if (is_press) {
            kact |= ZVP_ACT_NAV_ENTER;
        }
    } else if (zvp_input_is_dial_keycode(keycode)) {
        if (zvp_input_owns_wheel(&g_rt.input, keycode)) {
            enqueue_wheel_pulse(keycode, (int32_t)ev->w2,
                                servant ? INPUT_SERVANT : INPUT_CALLBACK, now);
            return ZVP_ACT_CONSUME_SYS;
        }
        kact = zvp_input_process_dial(&g_rt.input, keycode, (int32_t)ev->w2);
    } else {
        if (zvp_input_is_zoom_keycode(keycode)) {
            zvp_zoom_func_t zf = (keycode == ZVP_KEY_ZOOM_W || keycode == ZVP_KEY_ZOOM_W_AUX)
                                     ? g_rt.input.zoom_w_func
                                     : g_rt.input.zoom_t_func;
#if ZVP_FEAT_POSE_GUIDE
            bool pose_want_lever = g_rt.input.pose_active && g_rt.input.pose_rocker_switch_enabled;
#else
            bool pose_want_lever = false;
#endif
            bool combo_zoom = (g_rt.input.remap_cfg.combo_enabled != 0u &&
                               g_rt.input.combo_fn_held &&
                               zvp_key_remap_combo_act(
                                   &g_rt.input.remap_cfg,
                                   (keycode == ZVP_KEY_ZOOM_W || keycode == ZVP_KEY_ZOOM_W_AUX)
                                       ? ZVP_COMBO_FN_W
                                       : ZVP_COMBO_FN_T) != ZVP_RACT_DEFAULT);
            if (pose_want_lever || zf != ZVP_ZOOM_FUNC_STOCK || combo_zoom) {
                g_rt.input.playback_active = is_playback_open_fast();
                if (pose_want_lever || zf == ZVP_ZOOM_FUNC_LUT_DRAWER || combo_zoom) {
                    g_rt.input.native_ui_open = is_native_ui_open_fast();
#if ZVP_FEAT_PALETTE
                    g_rt.input.palette_active = g_rt.palette.enabled;
#else
                    g_rt.input.palette_active = false;
#endif
                }
            }
        } else {
            zvp_remap_key_t rk_ctx;
            bool custom_key_ctx = zvp_key_remap_key_from_keycode(keycode, &rk_ctx) &&
                                  zvp_key_remap_has_custom_any(&g_rt.input.remap_cfg, rk_ctx);
            bool combo_key_ctx = g_rt.input.remap_cfg.combo_enabled != 0u &&
                                 g_rt.input.combo_fn_held &&
                                 ((keycode == g_rt.input.c1_keycode ||
                                   keycode == ZVP_KEY_C1_DEFOCUS_AUX) ||
                                  keycode == ZVP_KEY_MOVIE);
            if (custom_key_ctx || combo_key_ctx) {
                g_rt.input.playback_active = is_playback_open_fast();
                g_rt.input.native_ui_open = is_native_ui_open_fast();
#if ZVP_FEAT_PALETTE
                g_rt.input.palette_active = g_rt.palette.enabled;
#else
                g_rt.input.palette_active = false;
#endif
            } else if ((keycode == ZVP_KEY_DELETE && g_rt.input.safety_hotkey != 0u) ||
                       (keycode == ZVP_KEY_FN &&
                        (g_rt.input.safety_hotkey == 3u ||
                         g_rt.input.fn_long_mode == ZVP_FN_LONG_LUT ||
                         g_rt.input.fn_long_mode == ZVP_FN_LONG_FILE_SHARE))) {
                g_rt.input.playback_active = is_playback_open_fast();
                if (keycode == ZVP_KEY_FN &&
                    (g_rt.input.fn_long_mode == ZVP_FN_LONG_LUT ||
                     g_rt.input.fn_long_mode == ZVP_FN_LONG_FILE_SHARE)) {
                    g_rt.input.native_ui_open = is_native_ui_open_fast();
#if ZVP_FEAT_PALETTE
                    g_rt.input.palette_active = g_rt.palette.enabled;
#else
                    g_rt.input.palette_active = false;
#endif
                }
            }
        }
        /* Interpret W/T as on/off. Only a zero word is neutral. */
        bool is_press = ev->w2 != 0u;
        kact = zvp_input_process_key(&g_rt.input, keycode, is_press, now);
#if ZVP_FEAT_ZOOM_LEVER
        if (kact & (ZVP_ACT_MODE_DIAL_W | ZVP_ACT_MODE_DIAL_T)) {
            int direction = kact & ZVP_ACT_MODE_DIAL_W ? -1 : 1;
            (void)zvp_mode_dial_queue_rocker(&g_rt.mode_dial_events, direction, is_press, now);
        } else {
            enqueue_mode_dial_actions(kact, is_press, now);
        }
#endif
    }
    bool consumed = (kact & ZVP_ACT_CONSUME_SYS) != 0u;
    if (kact != ZVP_ACT_NONE) {
        enqueue_action_mask(kact);
    }
    bool is_c1_key = (keycode == g_rt.input.c1_keycode || keycode == ZVP_KEY_C1_DEFOCUS_AUX);
    bool is_fn_key = (keycode == ZVP_KEY_FN);
    bool is_del_key = (keycode == ZVP_KEY_DELETE && g_rt.input.safety_hotkey != 0u);
    bool is_zoom_key = zvp_input_is_zoom_keycode(keycode);
    if (is_zoom_key) {
        /* Keep state changes and distinct raw packets for diagnosis. */
        static zvp_keylog_sample_t last[8];
        unsigned index = (keycode & 0x1cu) >> 2;
        uint8_t source = native_slide ? INPUT_SLIDE : servant ? INPUT_SERVANT : INPUT_CALLBACK;
        if (last[index].source != source || last[index].consumed != consumed ||
            memcmp(&last[index].event, ev, sizeof(*ev)) != 0) {
            last[index] = (zvp_keylog_sample_t){*ev, (uint32_t)now, source, consumed};
            enqueue_keylog(last[index]);
        }
    } else if ((was_menu || g_rt.input.menu_visible || g_rt.input.lut_drawer_open ||
                is_c1_key || is_fn_key || is_del_key ||
                is_power_event_id(keycode)) &&
        keycode != 0u && !is_sensor_noise_event_id(keycode)) {
        enqueue_keylog((zvp_keylog_sample_t){.event = *ev, .consumed = consumed});
    }
    return kact;
}

typedef struct zvp_deferred_key_pkt {
    bool is_snd;
    void *fn;
    int dev;
    zvp_infra_input_event_t ev;
} zvp_deferred_key_pkt_t;

#define ZVP_DEFER_CHAN_C1   0
#define ZVP_DEFER_CHAN_FN   1
#define ZVP_DEFER_CHAN_DEL  2
#define ZVP_DEFER_CHAN_MODE 3
#define ZVP_DEFER_CHAN_CNT  4
#define ZVP_KEY_DEFER_MAX   4u
static zvp_deferred_key_pkt_t s_defer_pkts[ZVP_DEFER_CHAN_CNT][ZVP_KEY_DEFER_MAX];
static uint32_t s_defer_cnt[ZVP_DEFER_CHAN_CNT] = {0u, 0u, 0u, 0u};
static volatile bool     s_mode_btn_down = false;
static volatile bool     s_mode_btn_long_fired = false;
static volatile uint64_t s_mode_btn_press_ms = 0u;
static volatile bool     s_del_btn_down = false;
static volatile bool     s_del_btn_long_fired = false;
static volatile bool     s_del_btn_injected_conv = false;
static volatile uint64_t s_del_btn_press_ms = 0u;
#if ZVP_FEAT_FILE_SHARE
static volatile bool     s_pb_send_down = false;
static volatile bool     s_pb_send_long_fired = false;
static volatile uint64_t s_pb_send_press_ms = 0u;
static uint32_t          s_pb_send_keycode = 0u;
static volatile bool     s_pb_sel_down = false;
static volatile bool     s_pb_sel_long_fired = false;
static volatile uint64_t s_pb_sel_press_ms = 0u;
static uint32_t          s_pb_sel_keycode = 0u;
#endif

#define ZVP_SHOT_TRACK_MAX 32u
static volatile int      s_shot_lock = 0;
static volatile uint32_t s_shot_cached_ymd = 0u;
static char              s_shot_last_stem[32];
static char              s_shot_last_del_stem[32];
static char              s_shot_del_stems[ZVP_SHOT_TRACK_MAX][32];
static uint32_t          s_shot_del_stem_idx = 0u;
static char              s_shot_rm_log_path[128];
static volatile int      s_shot_rm_log_rc = 0;
static volatile uint32_t s_shot_rm_log_seq = 0u;
static uint32_t          s_shot_rm_logged_seq = 0u;
static uint64_t          s_last_shot_ymd_ms = 0u;
static uint64_t          s_last_shot_save_ms = 0u;
static bool              s_shot_sd_synced = false;
static volatile uint8_t  s_shot_need_resync = 0u;
static uint32_t          s_shot_rtc_logged_ymd = 0u;
static uint16_t          s_shot_rtc_last_st = 0xFFFFu;

void zvp_shot_count_mark_resync(void)
{
    __atomic_store_n(&s_shot_need_resync, 1u, __ATOMIC_RELEASE);
}

static uint32_t zvp_shot_now_ymd(void)
{
    /* 1. 优先读取 Sony RTOS 本地日期（与 SD 卡 FAT m_date、机内相册按日分组完全一致） */
    uint32_t rtc_ymd = 0u;
    uint8_t hh = 0u, mm = 0u, ss = 0u;
    int16_t tz_min = 0;
    uint16_t st = 0u;
    if (zvp_hal_get_camera_rtc(&rtc_ymd, &hh, &mm, &ss, &tz_min, &st) == 0 &&
        rtc_ymd >= 20000101u) {
        if (rtc_ymd != s_shot_rtc_logged_ymd || st != s_shot_rtc_last_st) {
            s_shot_rtc_logged_ymd = rtc_ymd;
            s_shot_rtc_last_st = st;
            zvp_logf("[shots] rtc ymd=%u %02u:%02u:%02u tz=%+d st=%u",
                     (unsigned)rtc_ymd, (unsigned)hh, (unsigned)mm, (unsigned)ss,
                     (int)tz_min, (unsigned)st);
        }
        return rtc_ymd;
    }

    /* 2. 兜底回退 Linux CLOCK_REALTIME（仅当年份 >= 2000 才有效，绝不用 19700101 覆盖真实日期） */
#if defined(__linux__) && defined(__arm__) && defined(SYS_clock_gettime) && defined(CLOCK_REALTIME)
    int32_t ts[2] = { 0, 0 }; /* 32-bit ARM EABI struct timespec，规避 __time64@GLIBC_2.34 */
    if (syscall(SYS_clock_gettime, CLOCK_REALTIME, ts) != 0 || ts[0] <= 0) {
        return 0u;
    }
    typedef struct tm *(*fn_localtime_r_t)(const int32_t *t, struct tm *res);
    static fn_localtime_r_t s_fn_lt = NULL;
    static int s_lt_tried = 0;
    if (!s_lt_tried) {
        s_lt_tried = 1;
        s_fn_lt = (fn_localtime_r_t)dlsym(RTLD_DEFAULT, "localtime_r");
    }
    if (s_fn_lt) {
        struct tm tmv;
        memset(&tmv, 0, sizeof(tmv));
        if (s_fn_lt(&ts[0], &tmv)) {
            uint32_t ymd = (uint32_t)(tmv.tm_year + 1900) * 10000u +
                           (uint32_t)(tmv.tm_mon + 1) * 100u +
                           (uint32_t)tmv.tm_mday;
            return (ymd >= 20000101u) ? ymd : 0u;
        }
    }
    /* 回退：UTC 天数转公历 YYYYMMDD (Howard Hinnant algorithm) */
    int64_t z = ((int64_t)(uint32_t)ts[0]) / 86400 + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    int64_t y = (int64_t)yoe + era * 400;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp = (5u * doy + 2u) / 153u;
    uint32_t d = doy - (153u * mp + 2u) / 5u + 1u;
    uint32_t m = mp + (mp < 10u ? 3u : (uint32_t)(-9));
    y += (m <= 2u) ? 1 : 0;
    uint32_t ymd = (uint32_t)y * 10000u + m * 100u + d;
    return (ymd >= 20000101u) ? ymd : 0u;
#else
    time_t t = time(NULL);
    struct tm tmv;
    if (t <= 0 || !localtime_r(&t, &tmv)) {
        return 0u;
    }
    uint32_t ymd = (uint32_t)(tmv.tm_year + 1900) * 10000u +
                   (uint32_t)(tmv.tm_mon + 1) * 100u +
                   (uint32_t)tmv.tm_mday;
    return (ymd >= 20000101u) ? ymd : 0u;
#endif
}

static bool zvp_shot_count_resync_sd(const char *reason)
{
    if (zvp_runtime_is_power_quiescing()) {
        return false;
    }
    uint64_t t0 = zvp_monotonic_ms();
    uint32_t rtc_ymd = zvp_shot_now_ymd();
    uint32_t sd_ymd = 0u, sd_cnt = 0u, dirs = 0u, files = 0u;
    int rc = zvp_hal_count_dcim_day(rtc_ymd, &sd_ymd, &sd_cnt, &dirs, &files);
    uint32_t dt_ms = (uint32_t)(zvp_monotonic_ms() - t0);
    if (rc != 0) {
        zvp_logf("[shots] sd-sync(%s) skipped rc=%d dt=%ums",
                 reason ? reason : "?", rc, (unsigned)dt_ms);
        return false;
    }

    uint32_t old_cnt = 0u;
    while (__sync_lock_test_and_set(&s_shot_lock, 1)) {}
    old_cnt = g_rt.today_shots;
    if (sd_ymd >= 20000101u) {
        g_rt.today_ymd = sd_ymd;
        __atomic_store_n(&s_shot_cached_ymd, sd_ymd, __ATOMIC_RELEASE);
    }
    g_rt.today_shots = sd_cnt;
    s_shot_last_stem[0] = '\0';
    memset(s_shot_del_stems, 0, sizeof(s_shot_del_stems));
    s_shot_del_stem_idx = 0u;
    g_rt.shot_count_dirty = true;
    __sync_lock_release(&s_shot_lock);

    s_shot_sd_synced = true;
    __atomic_store_n(&s_shot_need_resync, 0u, __ATOMIC_RELEASE);
    zvp_logf("[shots] sd-sync(%s) ymd=%u count=%u (old=%u dirs=%u files=%u dt=%ums)",
             reason ? reason : "?", (unsigned)sd_ymd, (unsigned)sd_cnt, (unsigned)old_cnt,
             (unsigned)dirs, (unsigned)files, (unsigned)dt_ms);
    if (g_rt.ui.built && !g_rt.input.playback_active && sd_cnt != old_cnt) {
        zvp_ui_sync_overlay(&g_rt.ui);
    }
    return true;
}

static bool shot_ieq4(const char *a, const char *b)
{
    for (int i = 0; i < 4; ++i) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb) return false;
    }
    return true;
}

void zvp_shot_count_load(void)
{
    uint32_t now_ymd = zvp_shot_now_ymd();
    __atomic_store_n(&s_shot_cached_ymd, now_ymd, __ATOMIC_RELEASE);
    uint32_t file_ymd = 0u, file_cnt = 0u;
    FILE *fp = fopen(ZVP_SHOT_COUNT_PATH, "r");
    if (fp) {
        char line[64];
        if (fgets(line, sizeof(line), fp)) {
            const char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            while (*p >= '0' && *p <= '9') {
                file_ymd = file_ymd * 10u + (uint32_t)(*p - '0');
                p++;
            }
            while (*p == ' ' || *p == '\t') p++;
            while (*p >= '0' && *p <= '9') {
                file_cnt = file_cnt * 10u + (uint32_t)(*p - '0');
                p++;
            }
        }
        fclose(fp);
    }
    if (file_ymd >= 20000101u && (now_ymd == 0u || file_ymd == now_ymd)) {
        g_rt.today_ymd = file_ymd;
        g_rt.today_shots = file_cnt;
    } else {
        g_rt.today_ymd = now_ymd;
        g_rt.today_shots = 0u;
    }
    g_rt.shot_count_dirty = false;
    s_shot_sd_synced = false;
    zvp_logf("[shots] load ymd=%u count=%u (now=%u)",
             (unsigned)g_rt.today_ymd, (unsigned)g_rt.today_shots, (unsigned)now_ymd);
    if (zvp_hal_get_mount_drives() != 0u) {
        (void)zvp_shot_count_resync_sd("boot");
    }
}

static void zvp_shot_count_flush(uint64_t now_ms)
{
    uint32_t rm_seq = __atomic_load_n(&s_shot_rm_log_seq, __ATOMIC_ACQUIRE);
    if (rm_seq != s_shot_rm_logged_seq) {
        s_shot_rm_logged_seq = rm_seq;
        zvp_logf("[shots] rm seq=%u rc=%d path=%s -> count=%u",
                 (unsigned)rm_seq, s_shot_rm_log_rc, s_shot_rm_log_path,
                 (unsigned)__atomic_load_n(&g_rt.today_shots, __ATOMIC_RELAXED));
    }
    /* 开机延迟挂卡补扫 / STR 休眠唤醒后重新校对 SD 当日张数 */
    if (!s_shot_sd_synced && now_ms >= 13000u && !zvp_runtime_is_power_quiescing()) {
        static uint64_t s_last_boot_try_ms = 0u;
        if (s_last_boot_try_ms == 0u || (now_ms - s_last_boot_try_ms) >= 3000u) {
            s_last_boot_try_ms = now_ms;
            if (zvp_hal_get_mount_drives() != 0u) {
                (void)zvp_shot_count_resync_sd("boot_late");
            }
        }
    } else if (__atomic_load_n(&s_shot_need_resync, __ATOMIC_ACQUIRE) != 0u &&
               !g_rt.input.playback_active && !zvp_runtime_is_power_quiescing() &&
               (g_rt.wake_quiet_until_ms == 0u || now_ms >= g_rt.wake_quiet_until_ms + 1500u)) {
        if (zvp_hal_get_mount_drives() != 0u) {
            (void)zvp_shot_count_resync_sd("wake");
        } else {
            __atomic_store_n(&s_shot_need_resync, 0u, __ATOMIC_RELEASE);
        }
    }

    /* 降低时钟查询频率（正常 30s，未校准态 15s 以便刚设完时间能快速同步当日张数） */
    uint32_t rtc_poll_ms = (s_shot_rtc_last_st > 1u) ? 15000u : 30000u;
    if (s_last_shot_ymd_ms == 0u || (now_ms - s_last_shot_ymd_ms) >= rtc_poll_ms) {
        s_last_shot_ymd_ms = now_ms;
        uint32_t ymd = zvp_shot_now_ymd();
        if (ymd >= 20000101u) {
            __atomic_store_n(&s_shot_cached_ymd, ymd, __ATOMIC_RELEASE);
            if (g_rt.today_ymd != ymd) {
                if (zvp_hal_get_mount_drives() != 0u && zvp_shot_count_resync_sd("date_chg")) {
                    /* 已按新日期重新核对 SD 卡张数 */
                } else {
                    while (__sync_lock_test_and_set(&s_shot_lock, 1)) {}
                    if (g_rt.today_ymd != ymd) {
                        g_rt.today_ymd = ymd;
                        g_rt.today_shots = 0u;
                        s_shot_last_stem[0] = '\0';
                        g_rt.shot_count_dirty = true;
                    }
                    __sync_lock_release(&s_shot_lock);
                }
            }
        }
    }
    if (!g_rt.shot_count_dirty) return;
    if (s_last_shot_save_ms != 0u && (now_ms - s_last_shot_save_ms) < 2000u) return;
    s_last_shot_save_ms = now_ms;

    uint32_t ymd = g_rt.today_ymd;
    uint32_t cnt = __atomic_load_n(&g_rt.today_shots, __ATOMIC_ACQUIRE);
    char tmp_path[128];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", ZVP_SHOT_COUNT_PATH);
    FILE *fp = fopen(tmp_path, "w");
    if (fp) {
        fprintf(fp, "%u %u\n", (unsigned)ymd, (unsigned)cnt);
        fclose(fp);
        (void)rename(tmp_path, ZVP_SHOT_COUNT_PATH);
        g_rt.shot_count_dirty = false;
    }
}

void zvp_shot_count_note_write(const char *path, int mode)
{
    if (!path || (mode & 2) == 0) return;
    size_t n = strlen(path);
    if (n < 9u || n >= 256u) return;
    size_t ext_len = 0u;
    if (shot_ieq4(path + n - 4u, ".jpg") || shot_ieq4(path + n - 4u, ".arw")) {
        ext_len = 4u;
    } else if (n >= 10u && path[n - 5u] == '.' && shot_ieq4(path + n - 4u, "jpeg")) {
        ext_len = 5u;
    } else {
        return;
    }
    bool in_dcim = false;
    size_t slash = 0u;
    for (size_t i = 0u; i < n; ++i) {
        if (path[i] == '/' || path[i] == '\\') slash = i + 1u;
        if (i + 5u < n &&
            (i == 0u || path[i - 1u] == '/' || path[i - 1u] == '\\') &&
            shot_ieq4(path + i, "dcim") &&
            (path[i + 4u] == '/' || path[i + 4u] == '\\')) {
            in_dcim = true;
        }
    }
    if (!in_dcim || slash + ext_len >= n) return;
    size_t stem_len = n - ext_len - slash;
    if (stem_len == 0u || stem_len >= sizeof(s_shot_last_stem)) return;

    char stem[32];
    memcpy(stem, path + slash, stem_len);
    stem[stem_len] = '\0';

    uint32_t cur_ymd = __atomic_load_n(&s_shot_cached_ymd, __ATOMIC_RELAXED);
    while (__sync_lock_test_and_set(&s_shot_lock, 1)) {}
    if (strcmp(stem, s_shot_last_stem) != 0) {
        memcpy(s_shot_last_stem, stem, stem_len + 1u);
        if (cur_ymd >= 20000101u && g_rt.today_ymd != cur_ymd) {
            g_rt.today_ymd = cur_ymd;
            g_rt.today_shots = 0u;
        }
        g_rt.today_shots++;
        g_rt.shot_count_dirty = true;
    }
    __sync_lock_release(&s_shot_lock);
}

static bool shot_del_stem_seen_locked(const char *stem)
{
    for (uint32_t i = 0u; i < ZVP_SHOT_TRACK_MAX; ++i) {
        if (s_shot_del_stems[i][0] && strcmp(s_shot_del_stems[i], stem) == 0) {
            return true;
        }
    }
    return false;
}

static bool shot_decrement_stem_locked(const char *stem)
{
    if (!stem || !stem[0] || shot_del_stem_seen_locked(stem)) {
        return false;
    }
    snprintf(s_shot_del_stems[s_shot_del_stem_idx], sizeof(s_shot_del_stems[0]), "%s", stem);
    s_shot_del_stem_idx = (s_shot_del_stem_idx + 1u) % ZVP_SHOT_TRACK_MAX;
    snprintf(s_shot_last_del_stem, sizeof(s_shot_last_del_stem), "%s", stem);
    if (strcmp(stem, s_shot_last_stem) == 0) {
        s_shot_last_stem[0] = '\0';
    }
    if (g_rt.today_shots > 0u) {
        g_rt.today_shots--;
        g_rt.shot_count_dirty = true;
        return true;
    }
    return false;
}

void zvp_shot_count_pb_tick(bool in_pb, bool just_exited)
{
    (void)in_pb;
    if (!just_exited) {
        return;
    }
    /* 回放退出时直接按当日 FAT 日期重扫 SD DCIM：零回放翻图 I/O，同时 100% 精准覆盖单删/多选删/按日删/误删旧日期 */
    if (zvp_hal_get_mount_drives() != 0u) {
        (void)zvp_shot_count_resync_sd("pb_exit");
    }
}

static bool shot_extract_dcim_stem(const char *path, char *out_stem, size_t cap)
{
    if (!path || !out_stem || cap < 2u) return false;
    size_t n = strlen(path);
    if (n < 9u || n >= 256u) return false;
    size_t ext_len = 0u;
    if (shot_ieq4(path + n - 4u, ".jpg") || shot_ieq4(path + n - 4u, ".arw")) {
        ext_len = 4u;
    } else if (n >= 10u && path[n - 5u] == '.' && shot_ieq4(path + n - 4u, "jpeg")) {
        ext_len = 5u;
    } else {
        return false;
    }
    bool in_dcim = false;
    size_t slash = 0u;
    for (size_t i = 0u; i < n; ++i) {
        if (path[i] == '/' || path[i] == '\\') slash = i + 1u;
        if (i + 5u < n &&
            (i == 0u || path[i - 1u] == '/' || path[i - 1u] == '\\') &&
            shot_ieq4(path + i, "dcim") &&
            (path[i + 4u] == '/' || path[i + 4u] == '\\')) {
            in_dcim = true;
        }
    }
    if (!in_dcim || slash + ext_len >= n) return false;
    size_t stem_len = n - ext_len - slash;
    if (stem_len == 0u || stem_len >= cap) return false;
    memcpy(out_stem, path + slash, stem_len);
    out_stem[stem_len] = '\0';
    return true;
}

void zvp_shot_count_note_remove(const char *path)
{
    zvp_shot_count_note_remove_rc(path, 0);
}

void zvp_shot_count_note_remove_rc(const char *path, int rc)
{
    if (!path || !path[0]) return;
    char stem[32];
    bool is_photo = shot_extract_dcim_stem(path, stem, sizeof(stem));
    if (!is_photo) return;

    while (__sync_lock_test_and_set(&s_shot_lock, 1)) {}
    snprintf(s_shot_rm_log_path, sizeof(s_shot_rm_log_path), "%s", path);
    s_shot_rm_log_rc = rc;
    __atomic_add_fetch(&s_shot_rm_log_seq, 1u, __ATOMIC_RELEASE);
    if (rc == 0) {
        (void)shot_decrement_stem_locked(stem);
    }
    __sync_lock_release(&s_shot_lock);
}

static volatile long s_key_dispatch_tid = 0;
static zvp_deferred_key_pkt_t s_remap_press;
static bool s_remap_press_valid = false;
static void record_deferred_pkt(int chan, bool is_snd, void *fn, int dev, const zvp_infra_input_event_t *ev)
{
    if (!ev || !fn || chan < 0 || chan >= ZVP_DEFER_CHAN_CNT) {
        return;
    }
    if ((chan == ZVP_DEFER_CHAN_C1   && ev->w0 == g_rt.input.c1_keycode) ||
        (chan == ZVP_DEFER_CHAN_FN   && ev->w0 == ZVP_KEY_FN) ||
        (chan == ZVP_DEFER_CHAN_MODE && ev->w0 == ZVP_KEY_EXP_MODE)) {
        s_defer_cnt[chan] = 0u;
    }
    uint32_t cnt = s_defer_cnt[chan];
    for (uint32_t i = 0u; i < cnt; i++) {
        if (s_defer_pkts[chan][i].is_snd == is_snd &&
            s_defer_pkts[chan][i].ev.w0 == ev->w0) {
            return;
        }
    }
    if (cnt < ZVP_KEY_DEFER_MAX) {
        s_defer_pkts[chan][cnt].is_snd = is_snd;
        s_defer_pkts[chan][cnt].fn = fn;
        s_defer_pkts[chan][cnt].dev = dev;
        s_defer_pkts[chan][cnt].ev = *ev;
        s_defer_cnt[chan] = cnt + 1u;
    }
}

static uint32_t replay_deferred_pkts(int chan)
{
    if (chan < 0 || chan >= ZVP_DEFER_CHAN_CNT) {
        return 0u;
    }
    uint32_t cnt = s_defer_cnt[chan];
    s_defer_cnt[chan] = 0u;
    for (uint32_t i = 0u; i < cnt; i++) {
        zvp_deferred_key_pkt_t *p = &s_defer_pkts[chan][i];
        if (!p->fn) {
            continue;
        }
        if (p->is_snd) {
            ((fn_snd_event_t)p->fn)(&p->ev);
        } else {
            ((fn_cb_panel_t)p->fn)(p->dev, &p->ev);
        }
    }
    return cnt;
}

static void fire_sq_custom_action(zvp_sq_action_t act)
{
    switch (act) {
#if ZVP_FEAT_FILE_SHARE
    case ZVP_SQ_ACTION_FILE_SHARE:
        zvp_logf("[mode_btn] fire -> FILE_SHARE");
        __atomic_add_fetch(&g_rt.input.share_toggle_seq, 1u, __ATOMIC_RELEASE);
        break;
#endif
#if ZVP_FEAT_LUT
    case ZVP_SQ_ACTION_LUT_DRAWER:
        zvp_logf("[mode_btn] fire -> LUT_DRAWER");
        if (g_rt.input.lut_drawer_open) {
            g_rt.input.lut_drawer_open = false;
            g_rt.input.lut_ruler_active = false;
            enqueue_action_mask(ZVP_ACT_CLOSE_LUT_DRAWER);
        } else {
            g_rt.input.lut_drawer_open = true;
            enqueue_action_mask(ZVP_ACT_OPEN_LUT_DRAWER);
        }
        break;
#endif
#if ZVP_FEAT_PALETTE
    case ZVP_SQ_ACTION_PALETTE:
        zvp_logf("[mode_btn] fire -> PALETTE");
        enqueue_action_mask(ZVP_ACT_TOGGLE_PALETTE);
        break;
#endif
#if ZVP_FEAT_POSE_GUIDE
    case ZVP_SQ_ACTION_POSE_GUIDE:
        zvp_logf("[mode_btn] fire -> POSE_GUIDE");
        enqueue_action_mask(ZVP_ACT_CYCLE_POSE_GUIDE);
        break;
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    case ZVP_SQ_ACTION_SAFETY:
        zvp_logf("[mode_btn] fire -> SAFETY");
        enqueue_action_mask(ZVP_ACT_CYCLE_SAFETY_SHUTTER);
        break;
#endif
#if ZVP_FEAT_REC_LOCK
    case ZVP_SQ_ACTION_AWB_LOCK:
        zvp_logf("[mode_btn] fire -> AWB_LOCK");
        __atomic_add_fetch(&g_rt.input.awb_lock_toggle_seq, 1u, __ATOMIC_RELEASE);
        break;
#endif
    default:
        break;
    }
}

void zvp_mode_btn_tick(uint64_t now_ms)
{
    zvp_shot_count_flush(now_ms);
    if (__atomic_load_n(&s_mode_btn_down, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&s_mode_btn_long_fired, __ATOMIC_ACQUIRE)) {
        uint64_t t0 = s_mode_btn_press_ms;
        if (now_ms >= t0 && (now_ms - t0) >= ZVP_C1_LONG_PRESS_MS) {
            __atomic_store_n(&s_mode_btn_long_fired, true, __ATOMIC_RELEASE);
            s_defer_cnt[ZVP_DEFER_CHAN_MODE] = 0u;
            zvp_logf("[mode_btn] long-press %ums -> action=%d",
                     (unsigned)(now_ms - t0), (int)g_rt.input.sq_action);
            fire_sq_custom_action(g_rt.input.sq_action);
        }
    }
    if (__atomic_load_n(&s_del_btn_down, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&s_del_btn_long_fired, __ATOMIC_ACQUIRE)) {
        uint64_t t0 = s_del_btn_press_ms;
        if (now_ms >= t0 && (now_ms - t0) >= ZVP_C1_LONG_PRESS_MS) {
            __atomic_store_n(&s_del_btn_long_fired, true, __ATOMIC_RELEASE);
            uint32_t snd_mask = 0u;
            uint32_t n_pkts = s_defer_cnt[ZVP_DEFER_CHAN_DEL];
            for (uint32_t i = 0u; i < n_pkts; ++i) {
                if (s_defer_pkts[ZVP_DEFER_CHAN_DEL][i].is_snd) snd_mask |= (1u << i);
            }
            uint32_t rc_cnt = replay_deferred_pkts(ZVP_DEFER_CHAN_DEL);
            int inj_rc = -1;
            if (snd_mask == 0u) {
                /* DEL 首包常仅走 callback_panel，补发原厂 callback_convert 按下确保可靠唤起原功能 */
                __atomic_store_n(&s_del_btn_injected_conv, true, __ATOMIC_RELEASE);
                inj_rc = zvp_runtime_inject_input_event(ZVP_KEY_DELETE | 2u);
            }
            zvp_logf("[del_btn] long-press %ums -> replay native DEL (cnt=%u snd=0x%x inj=%d)",
                     (unsigned)(now_ms - t0), (unsigned)rc_cnt, (unsigned)snd_mask, inj_rc);
        }
    }
#if ZVP_FEAT_FILE_SHARE
    if (__atomic_load_n(&s_pb_send_down, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&s_pb_send_long_fired, __ATOMIC_ACQUIRE)) {
        uint64_t t0 = s_pb_send_press_ms;
        if (now_ms >= t0 && (now_ms - t0) >= 600u) {
            __atomic_store_n(&s_pb_send_long_fired, true, __ATOMIC_RELEASE);
            uint8_t alt_dest = (g_rt.share.cfg.ftp_dest == ZVP_FTP_DEST_PHONE)
                                   ? (uint8_t)(ZVP_FTP_DEST_NETDISK + 1u)
                                   : (uint8_t)(ZVP_FTP_DEST_PHONE + 1u);
            __atomic_store_n(&g_rt.input.pb_send_dest, alt_dest, __ATOMIC_RELEASE);
            __atomic_add_fetch(&g_rt.input.pb_send_seq, 1u, __ATOMIC_RELEASE);
            zvp_logf("[share] pb_send hotkey long-press -> alt_dest=%u", (unsigned)(alt_dest - 1u));
        }
    }
    if (__atomic_load_n(&s_pb_sel_down, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&s_pb_sel_long_fired, __ATOMIC_ACQUIRE)) {
        uint64_t t0 = s_pb_sel_press_ms;
        if (now_ms >= t0 && (now_ms - t0) >= 600u) {
            __atomic_store_n(&s_pb_sel_long_fired, true, __ATOMIC_RELEASE);
            __atomic_store_n(&g_rt.input.pb_batch_cmd, 2u, __ATOMIC_RELEASE);
            __atomic_add_fetch(&g_rt.input.pb_batch_seq, 1u, __ATOMIC_RELEASE);
            zvp_logf("[share] pb_sel hotkey long-press -> clear batch");
        }
    }
#endif
}

static int dispatch_key_entry_impl(const char *cb_tag, bool is_snd, void *fn_ptr, int dev,
                                   zvp_infra_input_event_t *ev, bool native_slide)
{
    long tid = zvp_gettid();
    if (__sync_bool_compare_and_swap(&s_key_dispatch_tid, 0L, tid)) {
#if ZVP_FEAT_FILE_SHARE
        /* 回放相册内快捷键发送当前照片：短按发当前目标，长按 (>=600ms) 发另一目标（网盘<->手机相册） */
        if (g_rt.plugin_active && ev && g_rt.share.cfg.pb_send_key != 0u) {
            uint32_t pb_kc = (g_rt.share.cfg.pb_send_key == 2u) ? ZVP_KEY_FN : ZVP_KEY_MOVIE;
            bool is_pb_ev = (ev->w0 == pb_kc) ||
                            (__atomic_load_n(&s_pb_send_down, __ATOMIC_ACQUIRE) && ev->w0 == s_pb_send_keycode);
            if (is_pb_ev) {
                bool is_press = (ev->w2 != 0u);
                uint64_t now = zvp_monotonic_ms();
                if (!is_press && __atomic_load_n(&s_pb_send_down, __ATOMIC_ACQUIRE)) {
                    bool was_long = __atomic_load_n(&s_pb_send_long_fired, __ATOMIC_ACQUIRE);
                    __atomic_store_n(&s_pb_send_down, false, __ATOMIC_RELEASE);
                    __atomic_store_n(&s_pb_send_long_fired, false, __ATOMIC_RELEASE);
                    if (!was_long) {
                        __atomic_store_n(&g_rt.input.pb_send_dest, 0u, __ATOMIC_RELEASE);
                        __atomic_add_fetch(&g_rt.input.pb_send_seq, 1u, __ATOMIC_RELEASE);
                        zvp_logf("[share] pb_send hotkey short-press -> cur_dest=%u",
                                 (unsigned)g_rt.share.cfg.ftp_dest);
                    }
                    mark_thread_suppress(tid, true, 0u);
                    __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                    return 0;
                }
                if (is_press && __atomic_load_n(&s_pb_send_down, __ATOMIC_ACQUIRE)) {
                    mark_thread_suppress(tid, true, 0u);
                    __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                    return 0;
                }
                if (is_press && !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
                    is_playback_open_fast() && !is_native_ui_open_fast()) {
                    s_pb_send_keycode = ev->w0;
                    s_pb_send_press_ms = now;
                    __atomic_store_n(&s_pb_send_long_fired, false, __ATOMIC_RELEASE);
                    __atomic_store_n(&s_pb_send_down, true, __ATOMIC_RELEASE);
                    mark_thread_suppress(tid, true, 0u);
                    __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                    return 0;
                }
            }
            uint32_t sel_kc = (g_rt.share.cfg.pb_send_key == 2u) ? ZVP_KEY_MOVIE : ZVP_KEY_FN;
            bool is_sel_ev = (ev->w0 == sel_kc) ||
                             (__atomic_load_n(&s_pb_sel_down, __ATOMIC_ACQUIRE) && ev->w0 == s_pb_sel_keycode);
            if (is_sel_ev) {
                bool is_press = (ev->w2 != 0u);
                uint64_t now = zvp_monotonic_ms();
                if (!is_press && __atomic_load_n(&s_pb_sel_down, __ATOMIC_ACQUIRE)) {
                    bool was_long = __atomic_load_n(&s_pb_sel_long_fired, __ATOMIC_ACQUIRE);
                    __atomic_store_n(&s_pb_sel_down, false, __ATOMIC_RELEASE);
                    __atomic_store_n(&s_pb_sel_long_fired, false, __ATOMIC_RELEASE);
                    if (!was_long) {
                        __atomic_store_n(&g_rt.input.pb_batch_cmd, 1u, __ATOMIC_RELEASE);
                        __atomic_add_fetch(&g_rt.input.pb_batch_seq, 1u, __ATOMIC_RELEASE);
                        zvp_logf("[share] pb_sel hotkey short-press -> toggle item");
                    }
                    mark_thread_suppress(tid, true, 0u);
                    __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                    return 0;
                }
                if (is_press && __atomic_load_n(&s_pb_sel_down, __ATOMIC_ACQUIRE)) {
                    mark_thread_suppress(tid, true, 0u);
                    __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                    return 0;
                }
                if (is_press && !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
                    is_playback_open_fast() && !is_native_ui_open_fast()) {
                    s_pb_sel_keycode = ev->w0;
                    s_pb_sel_press_ms = now;
                    __atomic_store_n(&s_pb_sel_long_fired, false, __ATOMIC_RELEASE);
                    __atomic_store_n(&s_pb_sel_down, true, __ATOMIC_RELEASE);
                    mark_thread_suppress(tid, true, 0u);
                    __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                    return 0;
                }
            }
        }
#endif
        /* 背部右下角删除键 (ZVP_KEY_DELETE) 拍摄态短按自定义、长按 (>=450ms) 原功能；回放/菜单内 100% 保持原厂 */
        if (g_rt.plugin_active && ev && ev->w0 == ZVP_KEY_DELETE &&
            g_rt.input.del_action >= ZVP_SQ_ACTION_FILE_SHARE) {
            bool is_press = (ev->w2 != 0u);
            uint64_t now = zvp_monotonic_ms();
            if (!is_press && __atomic_load_n(&s_del_btn_down, __ATOMIC_ACQUIRE)) {
                bool was_fired = __atomic_load_n(&s_del_btn_long_fired, __ATOMIC_ACQUIRE);
                uint64_t dt = (now >= s_del_btn_press_ms) ? (now - s_del_btn_press_ms) : 0u;
                __atomic_store_n(&s_del_btn_down, false, __ATOMIC_RELEASE);
                __atomic_store_n(&s_del_btn_long_fired, false, __ATOMIC_RELEASE);
                g_rt.input.del_is_down = false;
                if (was_fired) {
                    /* 已在长按时回放/注入原厂按下，抬起事件同步配对释放 */
                    if (__atomic_exchange_n(&s_del_btn_injected_conv, false, __ATOMIC_ACQ_REL)) {
                        (void)zvp_runtime_inject_input_event(ZVP_KEY_DELETE | 1u);
                    }
                    int ret = 0;
                    if (fn_ptr) {
                        ret = is_snd ? ((fn_snd_event_t)fn_ptr)(ev)
                                     : ((fn_cb_panel_t)fn_ptr)(dev, ev);
                    }
                    __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                    return ret;
                }
                if (dt >= ZVP_C1_LONG_PRESS_MS) {
                    uint32_t rc_cnt = replay_deferred_pkts(ZVP_DEFER_CHAN_DEL);
                    zvp_logf("[del_btn] release-long %ums -> replay native DEL (cnt=%u)",
                             (unsigned)dt, (unsigned)rc_cnt);
                    int ret = 0;
                    if (fn_ptr) {
                        ret = is_snd ? ((fn_snd_event_t)fn_ptr)(ev)
                                     : ((fn_cb_panel_t)fn_ptr)(dev, ev);
                    }
                    __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                    return ret;
                }
                s_defer_cnt[ZVP_DEFER_CHAN_DEL] = 0u;
                zvp_logf("[del_btn] short-tap %ums -> action=%d",
                         (unsigned)dt, (int)g_rt.input.del_action);
                fire_sq_custom_action(g_rt.input.del_action);
                mark_thread_suppress(tid, true, 0u);
                __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                return 0;
            }
            if (is_press && __atomic_load_n(&s_del_btn_down, __ATOMIC_ACQUIRE)) {
                if (!__atomic_load_n(&s_del_btn_long_fired, __ATOMIC_ACQUIRE)) {
                    /* 同步缓存同一次按下的全部通道包（panel/convert/snd），供长按完整回放 */
                    record_deferred_pkt(ZVP_DEFER_CHAN_DEL, is_snd, fn_ptr, dev, ev);
                    mark_thread_suppress(tid, true, 0u);
                    __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                    return 0;
                }
                /* 已在长按时回放原厂按下，后续包直接透传 */
                int ret = 0;
                if (fn_ptr) {
                    ret = is_snd ? ((fn_snd_event_t)fn_ptr)(ev)
                                 : ((fn_cb_panel_t)fn_ptr)(dev, ev);
                }
                __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                return ret;
            }
            if (is_press && !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open) {
                bool pb_open = is_playback_open_fast();
                bool nat_open = is_native_ui_open_fast();
                g_rt.input.playback_active = pb_open;
                g_rt.input.native_ui_open = nat_open;
                if (!pb_open && !nat_open) {
                    s_defer_cnt[ZVP_DEFER_CHAN_DEL] = 0u;
                    s_del_btn_press_ms = now;
                    __atomic_store_n(&s_del_btn_long_fired, false, __ATOMIC_RELEASE);
                    __atomic_store_n(&s_del_btn_injected_conv, false, __ATOMIC_RELEASE);
                    __atomic_store_n(&s_del_btn_down, true, __ATOMIC_RELEASE);
                    g_rt.input.del_is_down = true;
                    record_deferred_pkt(ZVP_DEFER_CHAN_DEL, is_snd, fn_ptr, dev, ev);
                    mark_thread_suppress(tid, true, 0u);
                    __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                    return 0;
                }
            }
        }
        /* 机顶模式键 0x150104B0 自定义长按（0.5s）：短按原样回放切 拍照↔录像（跳过 S&Q），长按 1 次直达自定义功能 */
        if (g_rt.plugin_active && ev && ev->w0 == ZVP_KEY_EXP_MODE &&
            !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
            !g_rt.input.playback_active &&
            g_rt.input.sq_action >= ZVP_SQ_ACTION_FILE_SHARE) {
            bool is_press = (ev->w2 != 0u);
            uint64_t now = zvp_monotonic_ms();
            if (is_press) {
                if (!s_mode_btn_down) {
                    s_mode_btn_press_ms = now;
                    __atomic_store_n(&s_mode_btn_long_fired, false, __ATOMIC_RELEASE);
                    __atomic_store_n(&s_mode_btn_down, true, __ATOMIC_RELEASE);
                    record_deferred_pkt(ZVP_DEFER_CHAN_MODE, is_snd, fn_ptr, dev, ev);
                }
                mark_thread_suppress(tid, true, 0u);
                __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                return 0;
            } else if (s_mode_btn_down) {
                bool was_fired = __atomic_load_n(&s_mode_btn_long_fired, __ATOMIC_ACQUIRE);
                uint64_t dt = (now >= s_mode_btn_press_ms) ? (now - s_mode_btn_press_ms) : 0u;
                __atomic_store_n(&s_mode_btn_down, false, __ATOMIC_RELEASE);
                __atomic_store_n(&s_mode_btn_long_fired, false, __ATOMIC_RELEASE);
                if (was_fired) {
                    s_defer_cnt[ZVP_DEFER_CHAN_MODE] = 0u;
                    mark_thread_suppress(tid, true, 0u);
                    __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                    return 0;
                }
                if (dt >= ZVP_C1_LONG_PRESS_MS) {
                    s_defer_cnt[ZVP_DEFER_CHAN_MODE] = 0u;
                    zvp_logf("[mode_btn] release-long %ums -> action=%d",
                             (unsigned)dt, (int)g_rt.input.sq_action);
                    fire_sq_custom_action(g_rt.input.sq_action);
                    mark_thread_suppress(tid, true, 0u);
                    __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                    return 0;
                }
                zvp_logf("[mode_btn] short-tap %ums -> replay stock mode switch", (unsigned)dt);
                replay_deferred_pkts(ZVP_DEFER_CHAN_MODE);
            }
        }
        uint32_t kact = dispatch_event_fast(ev, native_slide, is_snd);
        bool consumed = (kact & ZVP_ACT_CONSUME_SYS) != 0u;
        if (ev && ev->w0 == ZVP_KEY_C1_DEFOCUS_AUX &&
            (kact & ZVP_ACT_CONSUME_SYS) != 0u &&
            g_rt.input.remap_state.down[ZVP_RK_C1] &&
            !g_rt.input.remap_state.long_fired[ZVP_RK_C1] &&
            !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
            !g_rt.input.native_ui_open && !g_rt.input.playback_active) {
            /* C1 长按呼出菜单模式下：暂存伴生背景散焦码，待短按回放原厂 C1 时一并补发 */
            record_deferred_pkt(ZVP_DEFER_CHAN_C1, is_snd, fn_ptr, dev, ev);
        }
        if (kact & ZVP_ACT_DEFER_C1) {
            record_deferred_pkt(ZVP_DEFER_CHAN_C1, is_snd, fn_ptr, dev, ev);
        }
        if (kact & ZVP_ACT_DEFER_FN) {
            record_deferred_pkt(ZVP_DEFER_CHAN_FN, is_snd, fn_ptr, dev, ev);
        }
        if (kact & ZVP_ACT_DEFER_DEL) {
            record_deferred_pkt(ZVP_DEFER_CHAN_DEL, is_snd, fn_ptr, dev, ev);
        }
        /* 自定义按键的按下被暂扣：保存原始按下包，待短/长按判定后按目标键码重放。 */
        if (g_rt.input.remap_defer_press) {
            g_rt.input.remap_defer_press = false;
            if (ev) {
                s_remap_press.is_snd = is_snd;
                s_remap_press.fn = fn_ptr;
                s_remap_press.dev = dev;
                s_remap_press.ev = *ev;
                s_remap_press_valid = true;
            }
        }
        /* 组合键已触发：丢弃暂扣的 Fn 按下包与可能残留的暂存按下包，避免组合键后误回放 Fn */
        if (g_rt.input.combo_drop_fn_defer) {
            g_rt.input.combo_drop_fn_defer = false;
            s_defer_cnt[ZVP_DEFER_CHAN_FN] = 0u;
            s_remap_press_valid = false;
        }
        uint32_t remap_kc = 0u;
        if (kact & (ZVP_ACT_ZOOM_W_REMAP | ZVP_ACT_ZOOM_T_REMAP)) {
            bool is_w = (kact & ZVP_ACT_ZOOM_W_REMAP) != 0u;
            remap_kc = zvp_zoom_func_target_keycode(&g_rt.input, is_w);
        }
        /* 通用按键自定义的原厂功能重放（由 zvp_input_process_key 在判别出短/长按时写入）。
         * 与变焦拨杆重映射同一路径：把暂扣的按下包与当前包改写为目标原厂键码，直接交给
         * 本次回调的原函数 fn_ptr（不经过本 hook，无递归）。 */
        if (g_rt.input.remap_replay_keycode != 0u) {
            uint32_t kc = g_rt.input.remap_replay_keycode;
            g_rt.input.remap_replay_keycode = 0u;
            zvp_infra_input_event_t press_ev;
            if (s_remap_press_valid && !g_rt.input.remap_replay_use_current) {
                press_ev = s_remap_press.ev;
            } else {
                press_ev = *ev;
            }
            g_rt.input.remap_replay_use_current = false;
            press_ev.w0 = kc;
            press_ev.w2 = 1u; /* 按下沿 */
            zvp_infra_input_event_t rel_ev = *ev;
            rel_ev.w0 = kc;
            rel_ev.w2 = 0u;   /* 松开沿 */
            s_remap_press_valid = false;
            zvp_logf("[keymap] replay stock kc=0x%08x via %s dev=%d",
                     (unsigned)kc, cb_tag, dev);
            mark_thread_suppress(tid, false, 0);
            int ret = 0;
            if (fn_ptr) {
                if (is_snd) {
                    ret = ((fn_snd_event_t)fn_ptr)(&press_ev);
                    ret = ((fn_snd_event_t)fn_ptr)(&rel_ev);
                } else {
                    ret = ((fn_cb_panel_t)fn_ptr)(dev, &press_ev);
                    ret = ((fn_cb_panel_t)fn_ptr)(dev, &rel_ev);
                }
            }
            if (kc == g_rt.input.c1_keycode && s_defer_cnt[ZVP_DEFER_CHAN_C1] > 0u) {
                /* 短按 C1 回放原厂功能时，一并补发伴生背景散焦事件（ZVP_KEY_C1_DEFOCUS_AUX） */
                zvp_logf("[keymap] replay C1 aux pkts=%u", (unsigned)s_defer_cnt[ZVP_DEFER_CHAN_C1]);
                replay_deferred_pkts(ZVP_DEFER_CHAN_C1);
            } else if (kc != g_rt.input.c1_keycode) {
                s_defer_cnt[ZVP_DEFER_CHAN_C1] = 0u;
            }
            __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
            return ret;
        }
        if ((kact & ZVP_ACT_TOGGLE_MENU) != 0u ||
            (ev && ev->w0 == g_rt.input.c1_keycode && !ev->w2 && s_defer_cnt[ZVP_DEFER_CHAN_C1] > 0u &&
             g_rt.input.remap_state.long_fired[ZVP_RK_C1])) {
            s_defer_cnt[ZVP_DEFER_CHAN_C1] = 0u;
        }
        bool has_remap = (remap_kc != 0u);
        bool suppress = consumed && !has_remap;
        uint32_t wheel_echo = 0;
        if (suppress && is_snd && ev && ev->w2 && zvp_input_is_dial_keycode(ev->w0)) {
            wheel_echo = ev->w0 | ((int32_t)ev->w2 > 0 ? 10u : 11u);
        }
        mark_thread_suppress(tid, suppress, wheel_echo);
        if (suppress) {
            __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
            return 0;
        }
        if (has_remap) {
            zvp_infra_input_event_t remapped_ev = *ev;
            remapped_ev.w0 = remap_kc;
            enqueue_keylog((zvp_keylog_sample_t){
                .event = {.w0 = remap_kc, .w2 = 0x7A000000u | (ev->w2 ? 1u : 0u)}});
            int ret = 0;
            if (fn_ptr) {
                ret = is_snd ? ((fn_snd_event_t)fn_ptr)(&remapped_ev)
                             : ((fn_cb_panel_t)fn_ptr)(dev, &remapped_ev);
            }
            __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
            return ret;
        }
        if (kact & ZVP_ACT_REPLAY_C1) {
            replay_deferred_pkts(ZVP_DEFER_CHAN_C1);
        }
        if (kact & ZVP_ACT_REPLAY_FN) {
#if ZVP_FEAT_FILE_SHARE
            /* 文件共享模式下：在插件菜单/共享页内再次短按 Fn，直接收起回拍摄（不漏给原厂 Fn，后台 Wi-Fi 保持运行） */
            if (g_rt.input.menu_visible && g_rt.input.fn_long_mode == ZVP_FN_LONG_FILE_SHARE) {
                s_defer_cnt[ZVP_DEFER_CHAN_FN] = 0u;
                g_rt.input.menu_visible = false;
                enqueue_action_mask(ZVP_ACT_CLOSE_MENU);
                mark_thread_suppress(tid, true, 0u);
                __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
                return 0;
            }
#endif
            replay_deferred_pkts(ZVP_DEFER_CHAN_FN);
        }
        if (kact & ZVP_ACT_REPLAY_DEL) {
            replay_deferred_pkts(ZVP_DEFER_CHAN_DEL);
        }
        int ret = 0;
        if (fn_ptr) {
            ret = is_snd ? ((fn_snd_event_t)fn_ptr)(ev)
                         : ((fn_cb_panel_t)fn_ptr)(dev, ev);
        }
        __sync_bool_compare_and_swap(&s_key_dispatch_tid, tid, 0L);
        return ret;
    }
    if (!fn_ptr) {
        return 0;
    }
    return is_snd ? ((fn_snd_event_t)fn_ptr)(ev)
                  : ((fn_cb_panel_t)fn_ptr)(dev, ev);
}

int snd_InfraInputEvent_to_InputServant(zvp_infra_input_event_t *ev)
{
    static fn_snd_event_t real_fn = NULL;
    static uintptr_t slide_return_address;
    if (!real_fn) {
#if defined(__arm__) && !defined(ZVP_HOST_TEST)
        /* FW 2.03 libObj: the adjacent slider callback reads w2 and passes
         * its masked speed as event parameter 30. Check the call and masks
         * before trusting an unflagged magnitude from that caller. */
        uintptr_t um_zoom = (uintptr_t)dlsym(
            RTLD_NEXT, "_ZN12InputService16callback_um_zoomEiP16_InfraInputEvent");
        if (um_zoom) {
            const uint8_t *slider = (const uint8_t *)((um_zoom & ~(uintptr_t)1u) + 0xa0u);
            static const uint8_t input_and_status[] = {
                0xee, 0xf7, 0x72, 0xef, 0xd8, 0xf8, 0x08, 0x00, 0xea, 0xf7, 0x7c, 0xee
            };
            static const uint8_t speed_call[] = {0xd8, 0xf8, 0x08, 0x00, 0xe9, 0xf7, 0xe2, 0xec};
            if (!memcmp(slider + 12u, input_and_status, sizeof input_and_status) &&
                !memcmp(slider + 30u, speed_call, sizeof speed_call)) {
                slide_return_address = (uintptr_t)(slider + 16u);
            }
        }
#endif
        real_fn = (fn_snd_event_t)dlsym(RTLD_NEXT, "snd_InfraInputEvent_to_InputServant");
    }
    if (should_bypass_all()) {
        return real_fn ? real_fn(ev) : 0;
    }
    uintptr_t caller = (uintptr_t)__builtin_return_address(0) & ~(uintptr_t)1u;
    return dispatch_key_entry_impl("snd", true, (void *)real_fn, 0, ev, caller == slide_return_address);
}

static int dispatch_key_cb_common(const char *cb_tag, fn_cb_panel_t *real_cache, const char *sym, int dev, zvp_infra_input_event_t *ev)
{
    if (!*real_cache) {
        *real_cache = (fn_cb_panel_t)dlsym(RTLD_NEXT, sym);
    }
    if (should_bypass_all()) {
        return *real_cache ? (*real_cache)(dev, ev) : 0;
    }
    return dispatch_key_entry_impl(cb_tag, false, (void *)(*real_cache), dev, ev, false);
}

int _ZN12InputService14callback_panelEiP16_InfraInputEvent(int dev, zvp_infra_input_event_t *ev)
{
    static fn_cb_panel_t real_fn = NULL;
    return dispatch_key_cb_common("panel", &real_fn, "_ZN12InputService14callback_panelEiP16_InfraInputEvent", dev, ev);
}

int _ZN12InputService15callback_directEiP16_InfraInputEvent(int dev, zvp_infra_input_event_t *ev)
{
    static fn_cb_panel_t real_fn = NULL;
    return dispatch_key_cb_common("direct", &real_fn, "_ZN12InputService15callback_directEiP16_InfraInputEvent", dev, ev);
}

int _ZN12InputService16callback_convertEiP16_InfraInputEvent(int dev, zvp_infra_input_event_t *ev)
{
    static fn_cb_panel_t real_fn = NULL;
    return dispatch_key_cb_common("conv", &real_fn, "_ZN12InputService16callback_convertEiP16_InfraInputEvent", dev, ev);
}

/* 电影模式下 W/T 的原生镜头变焦还走 InputService::callback_um_zoom 直达镜头控制，
 * 不经过 callback_convert。若拨杆已分配自定义功能（含虚拟模式拨盘）或插件 UI 正占用，
 * 必须在此拦截，否则会出现「原厂变焦 + 插件动作」同时发生。 */
static bool zoom_native_callback_blocked(uint32_t keycode)
{
    if (!g_rt.plugin_active) return false;
    zvp_zoom_func_t f;
    if (keycode == ZVP_KEY_ZOOM_W || keycode == ZVP_KEY_ZOOM_W_AUX) {
        f = g_rt.input.zoom_w_func;
    } else if (keycode == ZVP_KEY_ZOOM_T || keycode == ZVP_KEY_ZOOM_T_AUX) {
        f = g_rt.input.zoom_t_func;
    } else {
        return false;
    }
    /* 回放态全部恢复原厂照片放大/缩略图缩放 */
    if (g_rt.input.playback_active || is_playback_open_fast()) return false;
    if (g_rt.input.menu_visible || g_rt.input.lut_drawer_open ||
        g_rt.input.mode_dial_visible || g_rt.input.mode_dial_applying) {
        return true;
    }
    if (g_rt.input.pose_active && g_rt.input.pose_rocker_switch_enabled) return true;
    /* Fn 联动组合键（Fn+W / Fn+T）已配置动作时，同样拦截电影模式原生变焦 */
    if (g_rt.input.remap_cfg.combo_enabled != 0u && g_rt.input.combo_fn_held) {
        zvp_remap_combo_t combo = (keycode == ZVP_KEY_ZOOM_W || keycode == ZVP_KEY_ZOOM_W_AUX)
                                      ? ZVP_COMBO_FN_W
                                      : ZVP_COMBO_FN_T;
        if (zvp_key_remap_combo_act(&g_rt.input.remap_cfg, combo) != ZVP_RACT_DEFAULT) {
            return true;
        }
    }
    if ((uint32_t)f >= (uint32_t)ZVP_ZOOM_FUNC_COUNT || f == ZVP_ZOOM_FUNC_STOCK) return false;
#if !ZVP_FEAT_SAFETY_SHUTTER
    if (f == ZVP_ZOOM_FUNC_SAFETY_SHUTTER) return false;
#endif
#if !ZVP_FEAT_LUT
    if (f == ZVP_ZOOM_FUNC_LUT_DRAWER) return false;
#endif
#if !ZVP_FEAT_POSE_GUIDE
    if (f == ZVP_ZOOM_FUNC_POSE_GUIDE) return false;
#endif
#if !ZVP_FEAT_REC_LOCK
    if (f == ZVP_ZOOM_FUNC_AWB_LOCK) return false;
#endif
    if (f == ZVP_ZOOM_FUNC_MODE_DIAL) {
        /* 拨盘未就绪（录像中/录制中/切换视图等）保留原厂变焦作为回退 */
        return g_rt.input.mode_dial_ready && !g_rt.input.movie_recording &&
               !zvp_capture_probe_movie_recording();
    }
    return true;
}

int _ZN12InputService16callback_um_zoomEiP16_InfraInputEvent(int dev, zvp_infra_input_event_t *ev)
{
    static fn_cb_panel_t real_fn = NULL;
    static uint32_t s_logs;
    if (!real_fn) {
        real_fn = (fn_cb_panel_t)dlsym(RTLD_NEXT, "_ZN12InputService16callback_um_zoomEiP16_InfraInputEvent");
    }
    if (should_bypass_all()) {
        return real_fn ? real_fn(dev, ev) : 0;
    }
    bool blocked = ev && zoom_native_callback_blocked(ev->w0);
    if (ev && s_logs < 24u) {
        s_logs++;
        zvp_logf("[zoom] um_zoom ev=0x%08x w2=0x%08x block=%d", (unsigned)ev->w0,
                 (unsigned)ev->w2, blocked ? 1 : 0);
    }
    if (blocked) return 0;
    return real_fn ? real_fn(dev, ev) : 0;
}

int _ZN12InputService53callback_direct_not_user_operation_and_not_reload_mssEiP16_InfraInputEvent(int dev, zvp_infra_input_event_t *ev)
{
    static fn_cb_panel_t real_fn = NULL;
    return dispatch_key_cb_common("direct_nomss", &real_fn, "_ZN12InputService53callback_direct_not_user_operation_and_not_reload_mssEiP16_InfraInputEvent", dev, ev);
}

int _ZN12InputService20callback_convert_capEiP16_InfraInputEvent(int dev, zvp_infra_input_event_t *ev)
{
    static fn_cb_panel_t real_fn = NULL;
    return dispatch_key_cb_common("conv_cap", &real_fn, "_ZN12InputService20callback_convert_capEiP16_InfraInputEvent", dev, ev);
}

int _ZN12InputService26callback_convert_focus_magEiP16_InfraInputEvent(int dev, zvp_infra_input_event_t *ev)
{
    static fn_cb_panel_t real_fn = NULL;
    return dispatch_key_cb_common("conv_fmag", &real_fn, "_ZN12InputService26callback_convert_focus_magEiP16_InfraInputEvent", dev, ev);
}

int _ZN12InputService26callback_dial_signed_speedEiP16_InfraInputEvent(int dev, zvp_infra_input_event_t *ev)
{
    static fn_cb_panel_t real_fn = NULL;
    return dispatch_key_cb_common("dial_spd", &real_fn, "_ZN12InputService26callback_dial_signed_speedEiP16_InfraInputEvent", dev, ev);
}

int _ZN12InputService18callback_mode_dialEiP16_InfraInputEvent(int dev, zvp_infra_input_event_t *ev)
{
    static fn_cb_panel_t real_fn = NULL;
    return dispatch_key_cb_common("mode_dial", &real_fn, "_ZN12InputService18callback_mode_dialEiP16_InfraInputEvent", dev, ev);
}

static volatile long s_tp_dispatch_tid = 0;

static int dispatch_tp_cb_common(fn_cb_tp_t *real_cache, const char *sym, int dev, zvp_infra_input_event_t *ev)
{
    if (!*real_cache) {
        *real_cache = (fn_cb_tp_t)dlsym(RTLD_NEXT, sym);
    }
    if (should_bypass_all()) {
        return *real_cache ? (*real_cache)(dev, ev) : 0;
    }
    long tid = zvp_gettid();
    if (__sync_bool_compare_and_swap(&s_tp_dispatch_tid, 0L, tid)) {
        uint32_t kact = dispatch_event_fast(ev, false, false);
        bool full_block = g_rt.plugin_active &&
                          (g_rt.input.menu_visible || g_rt.input.lut_drawer_open ||
                           g_rt.input.mode_dial_visible || g_rt.input.mode_dial_applying);
        bool consumed = ((kact & ZVP_ACT_CONSUME_SYS) != 0u) || full_block;
        mark_thread_suppress(tid, consumed, 0);
        if (consumed) {
            __sync_bool_compare_and_swap(&s_tp_dispatch_tid, tid, 0L);
            return 0;
        }
        int ret = *real_cache ? (*real_cache)(dev, ev) : 0;
        __sync_bool_compare_and_swap(&s_tp_dispatch_tid, tid, 0L);
        return ret;
    }
    return *real_cache ? (*real_cache)(dev, ev) : 0;
}

int _ZN12InputService11callback_tpEiP16_InfraInputEvent(int dev, zvp_infra_input_event_t *ev)
{
    static fn_cb_tp_t real_fn = NULL;
    return dispatch_tp_cb_common(&real_fn, "_ZN12InputService11callback_tpEiP16_InfraInputEvent", dev, ev);
}

int _ZN12InputService15callback_tp_rawEiP16_InfraInputEvent(int dev, zvp_infra_input_event_t *ev)
{
    static fn_cb_tp_t real_fn = NULL;
    return dispatch_tp_cb_common(&real_fn, "_ZN12InputService15callback_tp_rawEiP16_InfraInputEvent", dev, ev);
}

typedef void (*fn_post_mouse_btn_t)(void *, unsigned char, unsigned char, const void *);
typedef void (*fn_post_mouse_move_t)(void *, unsigned char, short, short, const void *);

void _ZN2ux6wgtsys12WidgetSystem14postMousePressEhhNS_4core8MsecTimeE(void *self, unsigned char id, unsigned char btn, const void *msec)
{
    static fn_post_mouse_btn_t real_fn = NULL;
    if (!real_fn) {
        real_fn = (fn_post_mouse_btn_t)dlsym(RTLD_NEXT, "_ZN2ux6wgtsys12WidgetSystem14postMousePressEhhNS_4core8MsecTimeE");
    }
    if (g_rt.plugin_active &&
        (g_rt.input.menu_visible || g_rt.input.lut_drawer_open ||
         g_rt.input.mode_dial_visible || g_rt.input.mode_dial_applying ||
         g_rt.input.mini_touch_active ||
         g_rt.input.edge_watch_active || g_rt.input.edge_swipe_consumed_until_up)) {
        return;
    }
    if (real_fn) {
        real_fn(self, id, btn, msec);
    }
}

void _ZN2ux6wgtsys12WidgetSystem13postMouseMoveEhssNS_4core8MsecTimeE(void *self, unsigned char id, short x, short y, const void *msec)
{
    static fn_post_mouse_move_t real_fn = NULL;
    if (!real_fn) {
        real_fn = (fn_post_mouse_move_t)dlsym(RTLD_NEXT, "_ZN2ux6wgtsys12WidgetSystem13postMouseMoveEhssNS_4core8MsecTimeE");
    }
    if (g_rt.plugin_active &&
        (g_rt.input.menu_visible || g_rt.input.lut_drawer_open ||
         g_rt.input.mode_dial_visible || g_rt.input.mode_dial_applying ||
         g_rt.input.mini_touch_active ||
         g_rt.input.edge_watch_active || g_rt.input.edge_swipe_consumed_until_up)) {
        return;
    }
    if (real_fn) {
        real_fn(self, id, x, y, msec);
    }
}

void _ZN2ux6wgtsys12WidgetSystem16postMouseReleaseEhhNS_4core8MsecTimeE(void *self, unsigned char id, unsigned char btn, const void *msec)
{
    static fn_post_mouse_btn_t real_fn = NULL;
    if (!real_fn) {
        real_fn = (fn_post_mouse_btn_t)dlsym(RTLD_NEXT, "_ZN2ux6wgtsys12WidgetSystem16postMouseReleaseEhhNS_4core8MsecTimeE");
    }
    if (g_rt.plugin_active &&
        (g_rt.input.menu_visible || g_rt.input.lut_drawer_open ||
         g_rt.input.mode_dial_visible || g_rt.input.mode_dial_applying ||
         g_rt.input.mini_touch_active ||
         g_rt.input.edge_watch_active || g_rt.input.edge_swipe_consumed_until_up ||
         g_rt.input.mini_suppress_release)) {
        g_rt.input.mini_suppress_release = false;
        return;
    }
    if (real_fn) {
        real_fn(self, id, btn, msec);
    }
}

uint32_t zvp_runtime_get_exposure_seq(void)
{
#if ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET
    return __atomic_load_n(&g_rt.fb_exp_seq, __ATOMIC_ACQUIRE);
#else
    return 0u;
#endif
}

uint32_t zvp_runtime_get_write_still_seq(void)
{
    return zvp_capture_get_write_still_seq();
}

static void *volatile s_cached_input_svc = NULL;
static volatile uint32_t s_fb_virtual_shutter_mask = 0u;

void zvp_runtime_set_virtual_shutter(bool s1_down, bool s2_down)
{
    uint32_t mask = (s1_down ? 1u : 0u) | (s2_down ? 2u : 0u);
    __atomic_store_n(&s_fb_virtual_shutter_mask, mask, __ATOMIC_RELEASE);
}

#if defined(__arm__) && !defined(ZVP_HOST_TEST)
static int fb_spoof_input_event_status(void *out_list, const void *in_list, int orig_ret)
{
    if (!out_list || !in_list || should_bypass_all()) {
        return orig_ret;
    }
    uint32_t mask = __atomic_load_n(&s_fb_virtual_shutter_mask, __ATOMIC_ACQUIRE);
    int q_ev = 0;
    if (!zvp_bridge_plist_read_int(in_list, 0x17005003ul, &q_ev)) {
        return orig_ret;
    }
    uint32_t ev32 = (uint32_t)q_ev;
    bool is_s1_q = (ev32 == 0x15010020u || ev32 == 0x15010022u);
    bool is_s2_q = (ev32 == 0x15010030u || ev32 == 0x15010032u);
    if (!is_s1_q && !is_s2_q) {
        return orig_ret;
    }
    bool want_press = (is_s1_q && (mask & 1u) != 0u) || (is_s2_q && (mask & 2u) != 0u);
    if (want_press) {
        if (zvp_bridge_plist_set_int(out_list, 0x17005008ul, 2)) {
            return 1;
        }
    }
    return orig_ret;
}

typedef int (*fn_get_input_ev_stat3_t)(void *out_list, const void *in_list, int dual_mode);
typedef int (*fn_get_input_ev_stat2_t)(void *out_list, const void *in_list);

int _ZN12InputService19getInputEventStatusEP9ParamListPKS0_i(void *out_list, const void *in_list, int dual_mode)
{
    static fn_get_input_ev_stat3_t real_fn = NULL;
    fn_get_input_ev_stat3_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_get_input_ev_stat3_t)dlsym(RTLD_NEXT, "_ZN12InputService19getInputEventStatusEP9ParamListPKS0_i");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    int ret = fn ? fn(out_list, in_list, dual_mode) : 0;
    return fb_spoof_input_event_status(out_list, in_list, ret);
}

int _ZN12InputService19getInputEventStatusEP9ParamListPKS0_(void *out_list, const void *in_list)
{
    static fn_get_input_ev_stat2_t real_fn = NULL;
    fn_get_input_ev_stat2_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_get_input_ev_stat2_t)dlsym(RTLD_NEXT, "_ZN12InputService19getInputEventStatusEP9ParamListPKS0_");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    int ret = fn ? fn(out_list, in_list) : 0;
    return fb_spoof_input_event_status(out_list, in_list, ret);
}
#endif

int zvp_runtime_inject_input_event(uint32_t ev_id)
{
#if defined(__arm__) && !defined(ZVP_HOST_TEST)
    typedef void (*fn_push_filter_t)(void *self, void *ev);
    typedef void (*fn_add_param_t)(void *ev, unsigned long key, void *param);
    static void **s_inst_ptr = NULL;
    static fn_cb_panel_t s_cb_conv = NULL;
    static fn_create_event_t s_create_ev = NULL;
    static fn_push_filter_t s_push_ev = NULL;
    static fn_add_param_t s_add_param = NULL;
    static volatile int s_probed = 0;

    int probed_now = __atomic_load_n(&s_probed, __ATOMIC_ACQUIRE);
    if (!probed_now) {
        void *lib_obj_h = dlopen("/usr/lib/libObj.so", RTLD_NOLOAD | RTLD_LAZY);
        s_inst_ptr  = (void **)dlsym(lib_obj_h ? lib_obj_h : RTLD_DEFAULT, "_ZN12InputService13m_pMyInstanceE");
        s_cb_conv   = (fn_cb_panel_t)dlsym(RTLD_NEXT, "_ZN12InputService16callback_convertEiP16_InfraInputEvent");
        if (!s_cb_conv && lib_obj_h) {
            s_cb_conv = (fn_cb_panel_t)dlsym(lib_obj_h, "_ZN12InputService16callback_convertEiP16_InfraInputEvent");
        }
        s_create_ev = (fn_create_event_t)dlsym(RTLD_NEXT, "_ZN12InputService11createEventEmh");
        if (!s_create_ev) {
            s_create_ev = (fn_create_event_t)dlsym(lib_obj_h ? lib_obj_h : RTLD_DEFAULT, "_ZN12InputService11createEventEmh");
        }
        s_push_ev   = (fn_push_filter_t)dlsym(lib_obj_h ? lib_obj_h : RTLD_DEFAULT, "_ZN12InputService15pushFilterEventEP5Event");
        s_add_param = (fn_add_param_t)dlsym(lib_obj_h ? lib_obj_h : RTLD_DEFAULT, "_ZN5Event12addParameterEmP9ParamBase");
        __atomic_store_n(&s_probed, 1, __ATOMIC_RELEASE);
        zvp_logf("[fb] input syms: inst=%p conv=%p create=%p push=%p addp=%p",
                 (void *)s_inst_ptr, (void *)s_cb_conv, (void *)s_create_ev,
                 (void *)s_push_ev, (void *)s_add_param);
    }

    if (s_cb_conv) {
        uint32_t edge = ev_id & 0xFu;
        bool is_press = (edge == 2u);
        bool is_rel   = (edge == 1u);
        zvp_infra_input_event_t pkt;
        memset(&pkt, 0, sizeof(pkt));
        pkt.w0 = ev_id & ~0xFu;
        pkt.w2 = is_press ? 1u : 0u;
        pkt.w3 = is_rel   ? 1u : 0u;
        pkt.w4 = 1u;
        zvp_logf("[fb] inject via cb_conv: ev=0x%08x w0=0x%08x w2=%u w3=%u",
                 (unsigned)ev_id, (unsigned)pkt.w0, (unsigned)pkt.w2, (unsigned)pkt.w3);
        (void)s_cb_conv(3, &pkt);
        return 0;
    }

    void *svc = s_inst_ptr ? *s_inst_ptr : NULL;
    void *cached_svc = __atomic_load_n(&s_cached_input_svc, __ATOMIC_ACQUIRE);
    if (!svc) {
        svc = cached_svc;
    }
    if (!svc || !s_create_ev || !s_push_ev || !s_add_param) {
        return -ENOSYS;
    }
    void *p27 = zvp_bridge_clone_param_int(0);
    void *p28 = p27 ? zvp_bridge_clone_param_int(0) : NULL;
    void *p32 = p28 ? zvp_bridge_clone_param_int(0) : NULL;
    if (!p27 || !p28 || !p32) {
        zvp_bridge_destroy_param(p27);
        zvp_bridge_destroy_param(p28);
        zvp_bridge_destroy_param(p32);
        return -ENOMEM;
    }
    void *ev = s_create_ev(svc, (unsigned long)ev_id, 4u);
    if (!ev) {
        zvp_bridge_destroy_param(p27);
        zvp_bridge_destroy_param(p28);
        zvp_bridge_destroy_param(p32);
        return -ENOMEM;
    }
    s_add_param(ev, 27ul, p27);
    s_add_param(ev, 28ul, p28);
    s_add_param(ev, 32ul, p32);
    s_push_ev(svc, ev);
    return 0;
#else
    (void)ev_id;
    return -ENOSYS;
#endif
}

/* 拨杆被拨盘占有的这一次手势（按下即锁定），其 createEvent 旁路事件一律不进原厂变焦 */
static bool mode_dial_lever_blocks(uint32_t base, zvp_zoom_func_t w_func, zvp_zoom_func_t t_func)
{
    if (base == ZVP_KEY_ZOOM_W && w_func == ZVP_ZOOM_FUNC_MODE_DIAL) {
        return g_rt.input.mode_dial_w.owned;
    }
    if (base == ZVP_KEY_ZOOM_T && t_func == ZVP_ZOOM_FUNC_MODE_DIAL) {
        return g_rt.input.mode_dial_t.owned;
    }
    return false;
}

/* 插件菜单关闭时，拨盘浮层在 createEvent 直达路径上的接管（中心 OK 键只走这条路）：
 * 浮层可见时中心键=确认、MENU=取消，被接管按键的连发与松开一并吞掉；快门按下只取消，照常透传。
 * 返回 true 表示该事件已被拨盘消费。 */
static bool mode_dial_filter_create_event(uint32_t ev32)
{
    if (g_rt.input.menu_visible) {
        return false;
    }
    uint32_t base = ev32 & 0xFFFFFFF0u;
    uint32_t edge = ev32 & 0xFu;
    if (base == 0x15010020u || base == 0x15010030u || base == 0x15010230u || base == 0x15010290u) {
        if ((edge == 0u || edge == 2u) && g_rt.input.mode_dial_visible) {
            enqueue_mode_dial_actions(ZVP_ACT_MODE_DIAL_CANCEL, true, zvp_monotonic_ms());
        }
        return false;
    }
    bool *owned;
    uint32_t keycode;
    if (base == ZVP_KEY_ENTER) {
        keycode = ZVP_KEY_ENTER;
        owned = &g_rt.input.mode_dial_enter_owned;
    } else if (base == ZVP_KEY_MENU) {
        keycode = ZVP_KEY_MENU;
        owned = &g_rt.input.mode_dial_menu_owned;
    } else {
        return false;
    }
    if (edge == 4u) {
        /* 连发：只吞拨盘已占有的那次按压，不让连发凭空触发确认 */
        return *owned;
    }
    if (edge != 1u && edge != 2u) {
        return false;
    }
    if (!g_rt.input.mode_dial_visible && !g_rt.input.mode_dial_applying && !*owned) {
        return false;
    }
    bool is_press = (edge == 2u);
    uint64_t now = zvp_monotonic_ms();
    bool was_owned = *owned;
    uint32_t kact = zvp_input_process_key(&g_rt.input, keycode, is_press, now);
    /* 旁路 createEvent 不承接自定义按键重放（本路径无 fn_ptr/dev），清掉标记避免泄漏到后续主事件 */
    g_rt.input.remap_replay_keycode = 0u;
    g_rt.input.remap_defer_press = false;
    g_rt.input.remap_replay_use_current = false;
    g_rt.input.combo_drop_fn_defer = false;
    enqueue_mode_dial_actions(kact, is_press, now);
    enqueue_action_mask(kact);
    static uint32_t s_overlay_key_logs = 0u;
    if (s_overlay_key_logs < 64u) {
        s_overlay_key_logs++;
        zvp_logf("[mode_dial] overlay key 0x%08x vis=%d owned=%d->%d act=0x%x",
                 (unsigned)ev32, g_rt.input.mode_dial_visible ? 1 : 0, was_owned ? 1 : 0,
                 *owned ? 1 : 0, (unsigned)kact);
    }
    return (kact & ZVP_ACT_CONSUME_SYS) != 0u;
}

/* 总闸：libObj.so 内 callback_panel / callback_direct / callback_convert / callback_tp 全部走此 PLT 分配 Event。
 * 当事件已被插件消费时直接返回 NULL，Sony 调用方安全跳过 pushFilterEvent / pushEvent，零泄露零透传。 */
void *_ZN12InputService11createEventEmh(void *self, unsigned long ev_id, unsigned char flag)
{
    static fn_create_event_t real_fn = NULL;
    if (!real_fn) {
        real_fn = (fn_create_event_t)dlsym(RTLD_NEXT, "_ZN12InputService11createEventEmh");
    }
    if (self) {
        __atomic_store_n(&s_cached_input_svc, self, __ATOMIC_RELEASE);
    }
    if (should_bypass_all()) {
        return real_fn ? real_fn(self, ev_id, flag) : NULL;
    }
    long tid = zvp_gettid();
    /* A tap is replayed just before its original release, on the very same
     * Sony input thread. Recursive createEvent must pass that press through. */
    static long replay_tid;
    static long center_press_tid;
    uint32_t event = (uint32_t)ev_id;
    uint32_t base = event & 0xfffffff0u;
#if ZVP_FEAT_ZOOM_LEVER
    /* 轮盘中央 OK 键只走 createEvent 直达路径（不经过 callback/snd 分发），
     * 因此「自定义按键」页的中央键长按/禁用/原厂功能重放必须在此接管：
     *  - 按下：交通用按键状态机暂扣（吞掉原厂事件），记录输入线程 tid；
     *  - 松手未达阈值：回放一次原厂中央键短按（emit_key + 原 release）；
     *  - 松手/阈值：插件动作由 tick 或此处触发，原厂功能经 callback_convert 注入。
     * 未配置中央键自定义时原样放行，保持原厂行为。 */
    if (g_rt.plugin_active && base == ZVP_KEY_ENTER && flag == 4u) {
        if (__atomic_load_n(&replay_tid, __ATOMIC_ACQUIRE) == tid)
            return real_fn ? real_fn(self, ev_id, flag) : NULL;
        uint64_t now = zvp_monotonic_ms();
        bool is_press = (event == ZVP_EV_ENTER_PRESS);
        bool is_release = (event == ZVP_EV_ENTER_RELEASE);
        bool is_repeat = (event == (ZVP_KEY_ENTER | 4u));
        if (is_press) {
            if (__atomic_load_n(&center_press_tid, __ATOMIC_ACQUIRE) == tid &&
                g_rt.input.remap_state.down[ZVP_RK_OK]) {
                return NULL; /* 重复按下包：维持暂扣 */
            }
            zvp_remap_key_t rk_chk;
            bool ok_ctx = zvp_key_remap_key_from_keycode(ZVP_KEY_ENTER, &rk_chk) &&
                          rk_chk == ZVP_RK_OK &&
                          zvp_key_remap_has_custom_any(&g_rt.input.remap_cfg, ZVP_RK_OK) &&
                          !g_rt.input.menu_visible && !g_rt.input.lut_drawer_open &&
                          !g_rt.input.native_ui_open && !g_rt.input.playback_active &&
                          !g_rt.input.pose_active && !g_rt.input.mode_dial_visible &&
                          !g_rt.input.mode_dial_applying &&
                          zvp_bridge_center_replay_available();
            if (ok_ctx) {
                uint32_t kact = zvp_input_process_key(&g_rt.input, ZVP_KEY_ENTER, true, now);
                g_rt.input.remap_replay_keycode = 0u;
                g_rt.input.remap_defer_press = false;
                g_rt.input.remap_replay_use_current = false;
                g_rt.input.combo_drop_fn_defer = false;
                if (kact & ZVP_ACT_CONSUME_SYS) {
                    __atomic_store_n(&center_press_tid, tid, __ATOMIC_RELEASE);
                    return NULL;
                }
            }
        } else if (is_repeat) {
            if (__atomic_load_n(&center_press_tid, __ATOMIC_ACQUIRE) == tid &&
                g_rt.input.remap_state.down[ZVP_RK_OK]) {
                return NULL;
            }
        } else if (is_release &&
                   __atomic_load_n(&center_press_tid, __ATOMIC_ACQUIRE) == tid) {
            uint32_t kact = zvp_input_process_key(&g_rt.input, ZVP_KEY_ENTER, false, now);
            uint32_t rkc = g_rt.input.remap_replay_keycode;
            g_rt.input.remap_replay_keycode = 0u;
            g_rt.input.remap_defer_press = false;
            g_rt.input.remap_replay_use_current = false;
            g_rt.input.combo_drop_fn_defer = false;
            __atomic_store_n(&center_press_tid, 0L, __ATOMIC_RELEASE);
            if (!(kact & ZVP_ACT_CONSUME_SYS)) {
                /* 上下文已变化导致状态机未接管：清理按下态，避免残留卡住下次按压 */
                g_rt.input.remap_state.down[ZVP_RK_OK] = false;
                g_rt.input.remap_state.long_fired[ZVP_RK_OK] = false;
            }
            if (rkc == ZVP_KEY_ENTER) {
                /* 短按（或未达长按阈值）：回放原厂中央键按下，再让原 release 进原厂 */
                if (!self) return NULL;
                __atomic_store_n(&replay_tid, tid, __ATOMIC_RELEASE);
                zvp_bridge_replay_center_press();
                __atomic_store_n(&replay_tid, 0L, __ATOMIC_RELEASE);
                return real_fn ? real_fn(self, ev_id, flag) : NULL;
            }
            if (rkc != 0u) {
                /* 长按原厂功能：经原厂 callback_convert 注入目标键码（与其它键重放同路径） */
                uint32_t base_kc = rkc & ~0xFu;
                zvp_logf("[keymap] center replay stock kc=0x%08x", (unsigned)base_kc);
                (void)zvp_runtime_inject_input_event(base_kc | 2u);
                (void)zvp_runtime_inject_input_event(base_kc | 1u);
            }
            enqueue_center_remap_actions(kact, now);
            return NULL;
        }
    }
    if (g_rt.plugin_active && zvp_input_owns_wheel(&g_rt.input, base)) {
        if (flag == 4u && !take_wheel_echo(tid, event)) {
            enqueue_wheel_pulse(event, 0, INPUT_CREATE, zvp_monotonic_ms());
        }
        return NULL;
    }
    if (g_rt.plugin_active && zvp_input_is_dial_keycode(base)) {
        /* 原厂在用拨轮：照片视图的提交等它停下（见 runtime_step_mode_dial） */
        uint32_t stamp = (uint32_t)zvp_monotonic_ms();
        __atomic_store_n(&g_rt.mode_dial_stock_turn_ms, stamp ? stamp : 1u, __ATOMIC_RELAXED);
    }
    if (g_rt.plugin_active && (base == ZVP_KEY_MENU || is_shutter_event_id(ev_id) ||
                               is_power_event_id(ev_id)) && zvp_input_center_pending(&g_rt.input))
        zvp_input_set_center_ready(&g_rt.input, false);
#else
    (void)replay_tid;
    (void)center_press_tid;
    (void)enqueue_mode_dial_actions;
    (void)enqueue_wheel_pulse;
#endif
    /* A wheel click must not mask a different key pressed in the next 15 ms. */
    bool dial_key = (base == ZVP_KEY_ENTER && g_rt.input.mode_dial_enter_owned) ||
                    (base == ZVP_KEY_MENU && g_rt.input.mode_dial_menu_owned) ||
                    ((g_rt.input.mode_dial_visible || g_rt.input.mode_dial_applying) &&
                     (base == ZVP_KEY_ENTER || base == ZVP_KEY_MENU)) ||
                    (g_rt.input.mode_dial_visible && is_shutter_event_id(ev_id));
    if (!dial_key && should_suppress_thread(tid)) {
        uint32_t sb = (uint32_t)ev_id & 0xFFFFFFF0u;
        static uint32_t s_suppress_logs = 0u;
        if ((sb == ZVP_KEY_MENU || sb == ZVP_KEY_ENTER) && s_suppress_logs < 32u) {
            s_suppress_logs++;
            zvp_logf("[mode_dial] createEvent 0x%08x suppressed tid=%ld", (unsigned)ev_id, tid);
        }
        return NULL;
    }
    if (g_rt.plugin_active) {
        uint32_t ev32_s = (uint32_t)ev_id;
        if ((ev32_s & 0xFFFFFFF0u) == 0x15010030u && (ev32_s == 0x15010030u || (ev32_s & 0xFu) == 2u)) {
            trigger_shutter_sound_if_enabled(zvp_monotonic_ms());
        }
        /* 防御性拦截：若禁用 W/T 且不在回放模式，阻止旁路变焦事件漏进 createEvent；回放模式恢复变焦杆缩放 */
        uint32_t base_s = ev32_s & 0xFFFFFFF0u;
        if (base_s == ZVP_KEY_ZOOM_W &&
            (g_rt.input.zoom_w_func == ZVP_ZOOM_FUNC_DISABLE ||
             zvp_zoom_is_focus_func(g_rt.input.zoom_w_func)) &&
            !is_playback_open_fast()) {
            return NULL;
        }
        if (base_s == ZVP_KEY_ZOOM_T &&
            (g_rt.input.zoom_t_func == ZVP_ZOOM_FUNC_DISABLE ||
             zvp_zoom_is_focus_func(g_rt.input.zoom_t_func)) &&
            !is_playback_open_fast()) {
            return NULL;
        }
        if (mode_dial_lever_blocks(base_s, g_rt.input.zoom_w_func, g_rt.input.zoom_t_func)) {
            return NULL;
        }
        if (mode_dial_filter_create_event(ev32_s)) {
            return NULL;
        }
        if ((g_rt.input.mode_dial_visible || g_rt.input.mode_dial_applying) &&
            is_touch_event_id(ev_id)) {
            return NULL;
        }
    }
    if (g_rt.plugin_active && (g_rt.input.menu_visible || g_rt.input.lut_drawer_open
#if ZVP_FEAT_PALETTE
        || g_rt.palette.enabled
#endif
    )) {
        uint32_t ev32 = (uint32_t)ev_id;
        /* 半按快门(S1)直达 createEvent 兜底：无论处于哪一插件页面/浮层，一律收起回拍摄取景。
         * 不吞事件、不阻塞原厂 AF，对焦照常透传原厂。 */
        {
            uint32_t s1_base = ev32 & 0xFFFFFFF0u;
            uint32_t s1_edge = ev32 & 0xFu;
            if ((s1_base == 0x15010020u || s1_base == 0x15010230u) &&
                (s1_edge == 0u || s1_edge == 2u)) {
                uint32_t s1_act = ZVP_ACT_NONE;
                if (g_rt.input.menu_visible) {
                    g_rt.input.menu_visible = false;
                    s1_act |= ZVP_ACT_CLOSE_MENU;
                }
                if (g_rt.input.lut_drawer_open) {
                    g_rt.input.lut_drawer_open = false;
                    g_rt.input.lut_ruler_active = false;
                    s1_act |= ZVP_ACT_CLOSE_LUT_DRAWER;
                }
#if ZVP_FEAT_PALETTE
                if (g_rt.palette.enabled) {
                    s1_act |= ZVP_ACT_TOGGLE_PALETTE;
                }
#endif
                if (s1_act != ZVP_ACT_NONE) {
                    enqueue_action_mask(s1_act);
                }
            }
        }
        if (!g_rt.input.menu_visible && !g_rt.input.lut_drawer_open) {
            return NULL;
        }
        if (is_touch_event_id(ev_id)) {
            return NULL;
        }
        /* 实机日志确认：ZV-E10 轮盘中心 OK 键走 viewUnified2.so 0x429b14 直接调用 createEvent，
         * 不经过 snd_InfraInputEvent_to_InputServant：按下=0x15010042，松开=0x15010041，连发=0x15010044 */
        if (ev32 == ZVP_EV_ENTER_PRESS || ev32 == ZVP_EV_ENTER_RELEASE) {
            bool is_press = (ev32 == ZVP_EV_ENTER_PRESS);
            uint32_t kact = zvp_input_process_key(&g_rt.input, ZVP_KEY_ENTER, is_press, zvp_monotonic_ms());
            g_rt.input.remap_replay_keycode = 0u;
            g_rt.input.remap_defer_press = false;
            g_rt.input.remap_replay_use_current = false;
            g_rt.input.combo_drop_fn_defer = false;
            if (kact != ZVP_ACT_NONE) {
                enqueue_action_mask(kact);
            }
        }
        uint32_t hi = ev32 & 0xFFFF0000u;
        bool is_input_group = (hi == 0x15010000u || hi == 0x15020000u ||
                               hi == 0x15030000u || hi == 0x15040000u ||
                               hi == 0x15050000u || hi == 0x15070000u);
        if (is_input_group && !is_shutter_event_id(ev_id) &&
            !is_power_event_id(ev_id) &&
            !is_sensor_noise_event_id((uint32_t)ev_id)) {
            enqueue_keylog((zvp_keylog_sample_t){
                .event = {.w0 = (uint32_t)ev_id, .w2 = 0xCE000000u | (uint32_t)flag}, .consumed = true});
        }
        if (((hi == 0x15010000u || hi == 0x15020000u || hi == 0x15030000u) &&
             !is_shutter_event_id(ev_id) && !is_power_event_id(ev_id)) ||
            is_dial_event_id(ev_id)) {
            return NULL;
        }
    }
    return real_fn ? real_fn(self, ev_id, flag) : NULL;
}

void _ZN12InputService13setFlipStatusEbb(void *self, bool flip, bool b2)
{
    static fn_set_flip_t real_fn = NULL;
    if (!real_fn) {
        real_fn = (fn_set_flip_t)dlsym(RTLD_NEXT, "_ZN12InputService13setFlipStatusEbb");
    }
    if (should_bypass_all()) {
        if (real_fn) real_fn(self, flip, b2);
        return;
    }
    bool prev_rot = zvp_input_is_ui_rotated_180(&g_rt.input);
    zvp_input_update_flip(&g_rt.input, flip);
    if (real_fn) {
        real_fn(self, flip, b2);
    }
    if (prev_rot != zvp_input_is_ui_rotated_180(&g_rt.input)) {
        g_rt.flip_dirty = true;
        __sync_synchronize();
    }
}

void _ZN12InputService16setViewCoordR180Eb(void *self, bool r180)
{
    static fn_set_r180_t real_fn = NULL;
    if (!real_fn) {
        real_fn = (fn_set_r180_t)dlsym(RTLD_NEXT, "_ZN12InputService16setViewCoordR180Eb");
    }
    if (should_bypass_all()) {
        if (real_fn) real_fn(self, r180);
        return;
    }
    bool prev_rot = zvp_input_is_ui_rotated_180(&g_rt.input);
    zvp_input_update_flip(&g_rt.input, r180);
    if (real_fn) {
        real_fn(self, r180);
    }
    if (prev_rot != zvp_input_is_ui_rotated_180(&g_rt.input)) {
        g_rt.flip_dirty = true;
        __sync_synchronize();
    }
}

/* ============================================================================
 * 机顶模式键跳过 S&Q 钩子 (Issue #103 / Issue #115 两阶段安全实现)
 *
 * 原厂链路（viewUnified8.so ViewModeButton 0x38250）：
 *   读 0x01071D27 当前类别 cur -> 写入下一档类别 next -> changeShootingMode(this, cur)
 *   -> 定时器回调 -> openNextShootingView() 打开 next 对应的视图。
 * 其中 changeShootingMode(cur) 内部会读取/切换 0x010703AC 属性并写入“下一视图 ID”
 * 全局量，随后 openNextShootingView 依据该全局量打开实际视图。
 *
 * 旧实现（v1.0.6/v1.0.7）在录像态直接预写 0x01071D27=0 并伪造 cur_mode=2，跳过了
 * 原厂 录像->S&Q 的准备步骤，导致状态机失配、整机卡死（Issue #115）。
 *
 * 新实现分两阶段，全部复用原厂状态迁移：
 *   阶段 1（changeShootingMode, cur_mode==1）：完全按原厂执行 录像->S&Q 准备，仅记录 armed；
 *   阶段 2（openNextShootingView）：若 armed 且在时间窗内，则写入类别 0（拍照）、调用原厂
 *          changeShootingMode(self, 2) 完成 S&Q->拍照 准备，再打开拍照视图。
 * 这样 S&Q 视图从未真正显示，同时状态迁移与临时对象 self 均保持原厂语义。
 * ========================================================================== */

#define ZVP_SKIP_SQ_PENDING_WINDOW_MS 1500u

typedef void (*fn_change_shooting_mode_t)(void *self, uint8_t cur_mode);
typedef void (*fn_open_next_shooting_view_t)(void *self);

static uint64_t s_skip_sq_armed_ms = 0u;
static volatile int s_skip_sq_armed = 0;

static fn_change_shooting_mode_t skip_sq_resolve_change_mode(void)
{
    static fn_change_shooting_mode_t real_fn = NULL;
    fn_change_shooting_mode_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_change_shooting_mode_t)dlsym(RTLD_NEXT, "_ZN14CmnViewExpMode18changeShootingModeEh");
        if (!fn) {
            void *vu2 = dlopen("/usr/lib/viewUnified2.so", RTLD_NOLOAD | RTLD_LAZY);
            if (vu2) {
                fn = (fn_change_shooting_mode_t)dlsym(vu2, "_ZN14CmnViewExpMode18changeShootingModeEh");
            }
        }
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    return fn;
}

static fn_open_next_shooting_view_t skip_sq_resolve_open_next(void)
{
    static fn_open_next_shooting_view_t real_fn = NULL;
    fn_open_next_shooting_view_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_open_next_shooting_view_t)dlsym(RTLD_NEXT, "_ZN14CmnViewExpMode20openNextShootingViewEv");
        if (!fn) {
            void *vu2 = dlopen("/usr/lib/viewUnified2.so", RTLD_NOLOAD | RTLD_LAZY);
            if (vu2) {
                fn = (fn_open_next_shooting_view_t)dlsym(vu2, "_ZN14CmnViewExpMode20openNextShootingViewEv");
            }
        }
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    return fn;
}

void _ZN14CmnViewExpMode18changeShootingModeEh(void *self, uint8_t cur_mode)
{
    fn_change_shooting_mode_t fn = skip_sq_resolve_change_mode();
    if (!fn) {
        return;
    }
    if (should_bypass_all() || !g_rt.input.skip_sq_enabled) {
        __atomic_store_n(&s_skip_sq_armed, 0, __ATOMIC_RELEASE);
        fn(self, cur_mode);
        return;
    }
    if (zvp_input_skip_sq_should_arm(true, cur_mode)) {
        /* 阶段 1：按原厂流程准备 录像->S&Q；此时 ViewModeButton 已把 0x01071D27 写为 2 */
        s_skip_sq_armed_ms = zvp_monotonic_ms();
        __atomic_store_n(&s_skip_sq_armed, 1, __ATOMIC_RELEASE);
        zvp_logf("[skip_sq] arm: stock movie->SQ setup (cur=%u)", (unsigned)cur_mode);
        fn(self, cur_mode);
        zvp_logf("[skip_sq] armed: changeShootingMode returned");
        return;
    }
    fn(self, cur_mode);
}

void _ZN14CmnViewExpMode20openNextShootingViewEv(void *self)
{
    fn_open_next_shooting_view_t open_fn = skip_sq_resolve_open_next();
    if (!open_fn) {
        return;
    }
    bool armed = __atomic_load_n(&s_skip_sq_armed, __ATOMIC_ACQUIRE) != 0;
    uint64_t now = zvp_monotonic_ms();
    bool pending = !should_bypass_all() &&
                   zvp_input_skip_sq_pending_valid(g_rt.input.skip_sq_enabled, armed,
                                                   s_skip_sq_armed_ms, now,
                                                   ZVP_SKIP_SQ_PENDING_WINDOW_MS);
    if (!pending) {
        if (armed) {
            __atomic_store_n(&s_skip_sq_armed, 0, __ATOMIC_RELEASE);
            zvp_logf("[skip_sq] armed expired/disabled, open stock next view");
        }
        open_fn(self);
        return;
    }

    __atomic_store_n(&s_skip_sq_armed, 0, __ATOMIC_RELEASE);
    int rc = zvp_bridge_write_shoot_category(0u);
    fn_change_shooting_mode_t chg_fn = skip_sq_resolve_change_mode();
    if (rc == 0 && chg_fn) {
        /* 阶段 2：补做原厂 S&Q->拍照 准备（会刷新“下一视图 ID”为拍照视图），再打开视图 */
        zvp_logf("[skip_sq] redirect SQ->still (bk 0x01071d27 -> 0)");
        chg_fn(self, 2u);
        zvp_logf("[skip_sq] still branch prepared, opening still view");
        open_fn(self);
        zvp_logf("[skip_sq] openNextShootingView returned");
        return;
    }
    zvp_logf("[skip_sq] redirect failed rc=%d, fallback stock SQ view", rc);
    open_fn(self);
}

/* ============================================================================
 * 音频系统拦截与动态重映射钩子 (ObjSystemSound / GlobalAccessor / fopen)
 * ========================================================================== */

typedef void     (*fn_ga_set_cat_t)(void *self, unsigned int cat_id);
typedef void     (*fn_ga_reg_sw_t)(void *self, unsigned int idx, void *ptr);
typedef int      (*fn_issue_async_t)(void *obj_if, void *msg);
typedef uint32_t (*fn_msg_get_cat_t)(const void *msg);

static void *volatile s_sound_ga = NULL;

void _ZN14GlobalAccessor16SetObjCategoryIDEj(void *self, unsigned int cat_id)
{
    static fn_ga_set_cat_t real_fn = NULL;
    fn_ga_set_cat_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_ga_set_cat_t)dlsym(RTLD_NEXT, "_ZN14GlobalAccessor16SetObjCategoryIDEj");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    if (!should_bypass_all() && cat_id == 0x3410u) {
        __atomic_store_n(&s_sound_ga, self, __ATOMIC_RELEASE);
    }
    if (fn) {
        fn(self, cat_id);
    }
}

void _ZN14GlobalAccessor13RegistSwBlockEjPv(void *self, unsigned int idx, void *ptr)
{
    static fn_ga_reg_sw_t real_fn = NULL;
    fn_ga_reg_sw_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_ga_reg_sw_t)dlsym(RTLD_NEXT, "_ZN14GlobalAccessor13RegistSwBlockEjPv");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    if (!should_bypass_all()) {
#if ZVP_FEAT_SOUND
        void *ga = __atomic_load_n(&s_sound_ga, __ATOMIC_ACQUIRE);
        if (self && self == ga && idx == 2u && ptr) {
            zvp_sound_on_sys_data(ptr);
        }
#endif
    }
    if (fn) {
        fn(self, idx, ptr);
    }
}

int _ZN3MWF5ObjIf17IssueCommandAsyncEPvPNS_6ObjMsgE(void *obj_if, void *msg)
{
    static fn_issue_async_t real_fn = NULL;
    static fn_msg_get_cat_t get_cat_fn = NULL;
    fn_issue_async_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_issue_async_t)dlsym(RTLD_NEXT, "_ZN3MWF5ObjIf17IssueCommandAsyncEPvPNS_6ObjMsgE");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
#if ZVP_FEAT_SOUND
    if (!should_bypass_all() && obj_if && msg) {
        fn_msg_get_cat_t cat_fn = __atomic_load_n(&get_cat_fn, __ATOMIC_ACQUIRE);
        if (!cat_fn) {
            cat_fn = (fn_msg_get_cat_t)dlsym(RTLD_DEFAULT, "_ZNK3MWF6ObjMsg13GetCategoryIdEv");
            if (cat_fn) {
                __atomic_store_n(&get_cat_fn, cat_fn, __ATOMIC_RELEASE);
            }
        }
        if (cat_fn && cat_fn(msg) == 0x3410u) {
            zvp_sound_on_obj_if(obj_if);
        }
    }
#else
    (void)get_cat_fn;
#endif
    return fn ? fn(obj_if, msg) : -1;
}

/* ============================================================================
 * 纵横比取景视图状态监测与 VdfCh 布局被动观察钩子（绝不篡改原厂参数）
 * ========================================================================== */

typedef int  (*fn_vdf_set_yuv_t)(void *self, const void *prm);
typedef int  (*fn_vdf_get_yuv_t)(void *self, const void *req, void *comp);
typedef int  (*fn_vdf_get_panel_aspect_t)(void *self, void *comp);
typedef bool (*fn_view_bool_getter_t)(void);

#if ZVP_FEAT_ASPECT
void zvp_aspect_poll_native_view_state(bool *out_changed)
{
    static int s_resolved = 0;
    static fn_view_bool_getter_t fn_menu = NULL;
    static fn_view_bool_getter_t fn_pb = NULL;
    static fn_view_bool_getter_t fn_pb_open = NULL;
    static fn_view_bool_getter_t fn_panel_16_9 = NULL;

    if (!s_resolved) {
        s_resolved = 1;
        fn_menu = (fn_view_bool_getter_t)dlsym(RTLD_DEFAULT, "_ZN27CmnForUseMultipleViewStatus22getMenuExistenceStatusEv");
        fn_pb = (fn_view_bool_getter_t)dlsym(RTLD_DEFAULT, "_ZN27CmnForUseMultipleViewStatus20getPbExistenceStatusEv");
        fn_pb_open = (fn_view_bool_getter_t)dlsym(RTLD_DEFAULT, "_ZN18WrapperSettingUtil14isPlaybackOpenEv");
        fn_panel_16_9 = (fn_view_bool_getter_t)dlsym(RTLD_DEFAULT, "_ZN21CmnViewFeatureManager17isPanelAspect16_9Ev");
        zvp_logf("视图状态符号解析: menu=%p pb=%p pb_open=%p p16_9=%p",
                 (void *)fn_menu, (void *)fn_pb, (void *)fn_pb_open, (void *)fn_panel_16_9);
    }

    bool in_menu = fn_menu ? fn_menu() : false;
    bool in_pb = (fn_pb && fn_pb()) || (fn_pb_open && fn_pb_open());

    bool changed = false;
    if (g_rt.aspect.hw.camera_in_menu != in_menu ||
        g_rt.aspect.hw.camera_in_playback != in_pb) {
        zvp_aspect_update_camera_ui_state(&g_rt.aspect, in_menu, in_pb);
        changed = true;
    }

    if (fn_panel_16_9) {
        bool p16 = fn_panel_16_9();
        if (!g_rt.aspect.hw.panel_aspect_valid ||
            g_rt.aspect.hw.panel_is_16_9 != p16) {
            zvp_aspect_update_panel_aspect(&g_rt.aspect, p16,
                                           g_rt.aspect.hw.vdf_panel_raw[0],
                                           g_rt.aspect.hw.vdf_panel_raw[1]);
            changed = true;
        }
    }

    if (out_changed) {
        *out_changed = changed;
    }
}
#endif /* ZVP_FEAT_ASPECT */

static void observe_vdf_yuv_rect(void *vdf_self, const void *prm_buf, const char *src_tag)
{
    if (!vdf_self || !prm_buf || should_bypass_all()) {
        return;
    }
    uint16_t ch = *(const uint16_t *)((const uint8_t *)vdf_self + 0x24u);
    const uint8_t *p = (const uint8_t *)prm_buf;
    int16_t dst_x = *(const int16_t *)(p + 20u);
    int16_t dst_y = *(const int16_t *)(p + 22u);
    int16_t dst_w = *(const int16_t *)(p + 24u);
    int16_t dst_h = *(const int16_t *)(p + 26u);

    static uint32_t s_vdf_logs = 0u;
    if (s_vdf_logs < 32u) {
        s_vdf_logs++;
        zvp_logf("VdfCh(%u) %s: dst=(%d,%d,%d,%d) route=%u",
                 (unsigned)ch, src_tag ? src_tag : "?",
                 (int)dst_x, (int)dst_y, (int)dst_w, (int)dst_h, (unsigned)p[8]);
    }

    /* 主 LCD LiveView 通道为 41 (0x29)；仅在收到合理屏幕矩形时更新观测缓存 */
    if (ch == 41u) {
        static bool s_vdf_yuv_hidden = false;
#if ZVP_FEAT_COLOR_CAL
        static bool s_cal_seen_valid = false;
#endif
        if (dst_w == 0 && dst_h == 0) {
            s_vdf_yuv_hidden = true;
#if ZVP_FEAT_COLOR_CAL
            __atomic_store_n(&g_rt.vdf_yuv_ready, false, __ATOMIC_RELEASE);
#endif
        } else if (dst_w >= 160 && dst_h >= 120 &&
                   dst_x >= 0 && dst_y >= 0 &&
                   (int32_t)dst_x + (int32_t)dst_w <= ZVP_SCREEN_WIDTH &&
                   (int32_t)dst_y + (int32_t)dst_h <= ZVP_SCREEN_HEIGHT) {
            bool was_hidden = s_vdf_yuv_hidden;
            (void)was_hidden;
            if (s_vdf_yuv_hidden) {
                s_vdf_yuv_hidden = false;
#if ZVP_FEAT_LUT
                /* 从自动检视/回放 (0,0,0,0) 恢复取景 YUV 时，精准重武装 3D LUT DMA */
                __atomic_store_n(&g_rt.lut_rearm_pending, true, __ATOMIC_RELEASE);
#endif
            }
#if ZVP_FEAT_COLOR_CAL
            __atomic_store_n(&g_rt.vdf_yuv_ever_seen, true, __ATOMIC_RELEASE);
            __atomic_store_n(&g_rt.vdf_yuv_ready, true, __ATOMIC_RELEASE);
            if (!s_cal_seen_valid || was_hidden) {
                s_cal_seen_valid = true;
                __atomic_store_n(&g_rt.cal_rearm_pending, true, __ATOMIC_RELEASE);
            }
#endif
            g_rt.pending_vdf_x = dst_x;
            g_rt.pending_vdf_y = dst_y;
            g_rt.pending_vdf_w = dst_w;
            g_rt.pending_vdf_h = dst_h;
            g_rt.pending_vdf_valid = true;
            __sync_synchronize();
            g_rt.aspect_hw_dirty = true;
        }
    }
}

int _ZN17OBJAVBBCBASECLASS5VdfCh12setYUVLayoutERKN3VDF28VDF_PRM_INPUT_SET_YUV_LAYOUTE(void *self, const void *prm)
{
    static fn_vdf_set_yuv_t real_fn = NULL;
    fn_vdf_set_yuv_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_vdf_set_yuv_t)dlsym(RTLD_NEXT, "_ZN17OBJAVBBCBASECLASS5VdfCh12setYUVLayoutERKN3VDF28VDF_PRM_INPUT_SET_YUV_LAYOUTE");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    int rc = fn ? fn(self, prm) : -1;
    if (rc == 0) {
        observe_vdf_yuv_rect(self, prm, "setYUV");
    }
    return rc;
}

int _ZN17OBJAVBBCBASECLASS5VdfCh12getYuvLayoutERKN3VDF28VDF_PRM_INPUT_GET_YUV_LAYOUTERNS1_33VDF_PRM_INPUT_GET_YUV_LAYOUT_COMPE(void *self, const void *req, void *comp)
{
    static fn_vdf_get_yuv_t real_fn = NULL;
    fn_vdf_get_yuv_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_vdf_get_yuv_t)dlsym(RTLD_NEXT, "_ZN17OBJAVBBCBASECLASS5VdfCh12getYuvLayoutERKN3VDF28VDF_PRM_INPUT_GET_YUV_LAYOUTERNS1_33VDF_PRM_INPUT_GET_YUV_LAYOUT_COMPE");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    int rc = fn ? fn(self, req, comp) : -1;
    if (rc == 0) {
        observe_vdf_yuv_rect(self, comp, "getYUV");
    }
    return rc;
}

int _ZN17OBJAVBBCBASECLASS5VdfCh14getPanelAspectERN3VDF34VDF_PRM_DISP_GET_PANEL_ASPECT_COMPE(void *self, void *comp)
{
    static fn_vdf_get_panel_aspect_t real_fn = NULL;
    fn_vdf_get_panel_aspect_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_vdf_get_panel_aspect_t)dlsym(RTLD_NEXT, "_ZN17OBJAVBBCBASECLASS5VdfCh14getPanelAspectERN3VDF34VDF_PRM_DISP_GET_PANEL_ASPECT_COMPE");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    int rc = fn ? fn(self, comp) : -1;
    if (rc == 0 && self && comp && !should_bypass_all()) {
        uint16_t ch = *(const uint16_t *)((const uint8_t *)self + 0x24u);
        const uint8_t *c = (const uint8_t *)comp;
        static uint32_t s_pa_logs = 0u;
        if (s_pa_logs < 8u) {
            s_pa_logs++;
            zvp_logf("VdfCh(%u) getPanelAspect: raw=[%u, %u]",
                     (unsigned)ch, (unsigned)c[8], (unsigned)c[9]);
        }
        if (ch == 41u) {
            g_rt.pending_panel_raw[0] = c[8];
            g_rt.pending_panel_raw[1] = c[9];
            g_rt.pending_panel_valid = true;
            __sync_synchronize();
            g_rt.aspect_hw_dirty = true;
        }
    }
    return rc;
}

/* ============================================================================
 * 系统级休眠/挂起拦截（覆盖物理关机、自动节电休眠、低电量与过热保护）
 * 在进入内核休眠前同步关闭无线文件共享并彻底卸载 bcmdhd / 断电 BCM4339，
 * 防止休眠后 SDIO/Wi-Fi 驱动卡死导致半按快门无法唤醒与看门狗冷重启。
 * ========================================================================== */
static void quiesce_share_on_suspend(const char *hook_name)
{
#if !defined(ZVP_HOST_TEST)
    if (!__atomic_load_n(&s_is_im_process, __ATOMIC_ACQUIRE) ||
        should_bypass_all() || !g_rt.plugin_active) {
        return;
    }
#if ZVP_FEAT_WIFI_SHELL
    if (zvp_wifi_shell_is_wifi_active(&g_rt.wifi_shell)) {
        zvp_logf("[wifi_shell] suspend hook (%s): quiescing Wi-Fi before suspend",
                 hook_name ? hook_name : "?");
        zvp_wifi_shell_quiesce(&g_rt.wifi_shell);
    }
#endif
#if ZVP_FEAT_FILE_SHARE
    bool need = (g_rt.share.state != ZVP_SHARE_OFF) ||
                g_rt.share.desired_enabled ||
                g_rt.share.busy ||
                zvp_share_plat_is_wifi_active();
    if (need) {
        zvp_logf("[share] suspend hook (%s): quiescing active Wi-Fi before suspend",
                 hook_name ? hook_name : "?");
        zvp_share_plat_quiesce();
        zvp_share_mark_quiesced(&g_rt.share);
    }
#endif
#else
    (void)hook_name;
#endif
}

typedef void (*fn_ubb_suspend_set_proc_t)(void *self, bool processing);
typedef int  (*fn_mpr_if_suspend_t)(void *self, bool param);

static volatile bool s_saw_suspend_for_resume = false;

static void notify_power_suspend_state(bool entering)
{
#if !defined(ZVP_HOST_TEST)
    if (!__atomic_load_n(&s_is_im_process, __ATOMIC_ACQUIRE) ||
        should_bypass_all() || !g_rt.plugin_active) {
        return;
    }
    if (entering) {
#if ZVP_FEAT_LUT
        /* 休眠/关机前立即把色彩 SHM 切到 BYPASS 并归还原厂 EC 目录，避免 RTOS 色彩 thunk 在管线拆除窗口继续改写参数 (#192) */
        zvp_lut_power_quiesce(&g_rt.lut);
#endif
#if ZVP_FEAT_CRAW
        /* 休眠/OFF 前立即非阻塞停录 W0 DMA 并卸载 LIRO VTable 兜底，避免浅休眠残留导致镜头不收回或唤醒黑屏 */
        if (g_rt.craw.liro_installed) {
            g_rt.craw.usb_stream_active = false;
            if (g_rt.craw.ops.phys_write) {
                uint32_t zero_rec = 0u;
                (void)g_rt.craw.ops.phys_write(
                    ZVP_CRAW_SHM_PA + offsetof(zvp_craw_shm_t, rec_state),
                    &zero_rec, sizeof(zero_rec));
            }
            (void)zvp_craw_uninstall_liro(&g_rt.craw);
        }
#endif
        __atomic_store_n(&g_rt.suspend_enter_ms, zvp_monotonic_ms(), __ATOMIC_RELEASE);
        __atomic_store_n(&g_rt.suspend_active, true, __ATOMIC_RELEASE);
        __atomic_store_n(&s_saw_suspend_for_resume, true, __ATOMIC_RELEASE);
    } else {
        __atomic_store_n(&g_rt.suspend_active, false, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rt.suspend_enter_ms, 0u, __ATOMIC_RELEASE);
        if (__atomic_exchange_n(&s_saw_suspend_for_resume, false, __ATOMIC_ACQ_REL)) {
            /* 休眠唤醒必定通知色彩引擎等模块重刷硬件 SRAM（避免浅休眠 DRAM 未清零时漏刷 3D LUT） */
            __atomic_store_n(&g_rt.power_resume_ms, zvp_monotonic_ms(), __ATOMIC_RELEASE);
            __atomic_add_fetch(&g_rt.power_resume_seq, 1u, __ATOMIC_ACQ_REL);
        }
    }
#else
    (void)entering;
#endif
}

void _ZN5AVBIZ8UNIVERSE10UBbSuspend13SetProcessingEb(void *self, bool processing)
{
    static fn_ubb_suspend_set_proc_t real_fn = NULL;
    fn_ubb_suspend_set_proc_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_ubb_suspend_set_proc_t)dlsym(RTLD_NEXT, "_ZN5AVBIZ8UNIVERSE10UBbSuspend13SetProcessingEb");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    if (processing) {
        notify_power_suspend_state(true);
        quiesce_share_on_suspend("UBbSuspend");
    }
    if (fn) {
        fn(self, processing);
    }
    if (!processing) {
        notify_power_suspend_state(false);
    }
}

void _ZN5AVBIZ8UNIVERSE13UBbSuspendSsb13SetProcessingEb(void *self, bool processing)
{
    static fn_ubb_suspend_set_proc_t real_fn = NULL;
    fn_ubb_suspend_set_proc_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_ubb_suspend_set_proc_t)dlsym(RTLD_NEXT, "_ZN5AVBIZ8UNIVERSE13UBbSuspendSsb13SetProcessingEb");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    if (processing) {
        notify_power_suspend_state(true);
        quiesce_share_on_suspend("UBbSuspendSsb");
    }
    if (fn) {
        fn(self, processing);
    }
    if (!processing) {
        notify_power_suspend_state(false);
    }
}

int _ZN5MprIf7SuspendEb(void *self, bool param)
{
    static fn_mpr_if_suspend_t real_fn = NULL;
    fn_mpr_if_suspend_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_mpr_if_suspend_t)dlsym(RTLD_NEXT, "_ZN5MprIf7SuspendEb");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    /* param=true 进入挂起，false 为恢复：不能再无条件按进入休眠处理 */
    if (param) {
        notify_power_suspend_state(true);
        quiesce_share_on_suspend("MprIf::Suspend");
    }
    int rc = fn ? fn(self, param) : 0;
    if (!param) {
        notify_power_suspend_state(false);
    }
    return rc;
}
