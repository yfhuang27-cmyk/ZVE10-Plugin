#include "zvp_ui_internal.h"
#include <errno.h>
#if ZVP_FEAT_FOCUS_BRACKET
#include "zvp_focus_bracket.h"
#endif
#if ZVP_FEAT_LIVE_PHOTO
#include "../hal/zvp_hal.h"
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
#if ZVP_FEAT_SOUND
    ZVP_TOOL_SUB_SOUND,
#endif
#if ZVP_FEAT_FILE_SHARE
    ZVP_TOOL_SUB_SHARE,
#endif
} zvp_tool_sub_t;

#define ZVP_TOOL_TOP_COLS     3
#define ZVP_TOOL_CARD_W       196
#define ZVP_TOOL_CARD_GAP     10
#if ZVP_FEAT_RACK_FOCUS
#define ZVP_TOOL_TOP_Y        8
#define ZVP_TOOL_CARD_H       146
#define ZVP_TOOL_BOT_Y        160
#define ZVP_TOOL_BOT_H        146
#define ZVP_TOOL_DESC_Y       38
#define ZVP_TOOL_BTN1_Y       70
#define ZVP_TOOL_BTN1_H       34
#define ZVP_TOOL_BTN2_Y       108
#define ZVP_TOOL_BTN2_H       30
#define ZVP_TOOL_RACK_Y       312
#define ZVP_TOOL_RACK_H       52
#else
#define ZVP_TOOL_TOP_Y        12
#define ZVP_TOOL_CARD_H       168
#define ZVP_TOOL_BOT_Y        192
#define ZVP_TOOL_BOT_H        168
#define ZVP_TOOL_DESC_Y       46
#define ZVP_TOOL_BTN1_Y       86
#define ZVP_TOOL_BTN1_H       34
#define ZVP_TOOL_BTN2_Y       126
#define ZVP_TOOL_BTN2_H       32
#endif

typedef struct zvp_tools_ui_ctx {
    zvp_tool_sub_t submode;
    lv_obj_t      *bento_box;

    /* 上排 3 列紧凑工具卡：0=对焦包围 1=胶片包围 2=双重曝光 */
    lv_obj_t *top_primary[ZVP_TOOL_TOP_COLS];
    lv_obj_t *top_cfg[ZVP_TOOL_TOP_COLS];
    int       top_col_count;

    /* 下排 3 列紧凑工具卡：快门音 / 文件共享 / 实况照片 */
    lv_obj_t *bot_primary[ZVP_TOOL_TOP_COLS];
    lv_obj_t *bot_cfg[ZVP_TOOL_TOP_COLS];
    int       bot_col_count;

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
    /* 下排紧凑磁贴 */
    lv_obj_t *card_sound;
    lv_obj_t *badge_snd;
    lv_obj_t *lbl_snd_badge;
    lv_obj_t *lbl_snd_card_desc;
    lv_obj_t *btn_snd_card_toggle;
    lv_obj_t *lbl_snd_card_toggle;
    lv_obj_t *btn_snd_cfg;
    /* 二级子页：自定义快门音 */
    lv_obj_t *sub_sound;
    lv_obj_t *btn_snd_back;
    lv_obj_t *lbl_snd_head_summary;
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
#if ZVP_FEAT_LIVE_PHOTO
    lv_obj_t *card_live;
    lv_obj_t *badge_live;
    lv_obj_t *lbl_live_badge;
    lv_obj_t *lbl_live_desc;
    lv_obj_t *btn_live_dur;
    lv_obj_t *lbl_live_dur;
    lv_obj_t *btn_live_preview;
    lv_obj_t *btn_live_toggle;
    lv_obj_t *lbl_live_toggle;
#endif

#if ZVP_FEAT_RACK_FOCUS
    lv_obj_t *card_rack;
    lv_obj_t *lbl_rack_summary;
    lv_obj_t *btn_rack_hud;
    lv_obj_t *lbl_rack_hud;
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
    if (s_tools.bot_primary[0]) return s_tools.bot_primary[0];
#if ZVP_FEAT_RACK_FOCUS
    if (s_tools.btn_rack_hud) return s_tools.btn_rack_hud;
#endif
    return NULL;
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
#if ZVP_FEAT_SOUND
    if (s_tools.sub_sound) {
        if (sub == ZVP_TOOL_SUB_SOUND) lv_obj_clear_flag(s_tools.sub_sound, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_tools.sub_sound, LV_OBJ_FLAG_HIDDEN);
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
#if ZVP_FEAT_SOUND
        case ZVP_TOOL_SUB_SOUND:
            focus = s_tools.btn_snd_enable ? s_tools.btn_snd_enable : s_tools.btn_snd_back;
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

#if ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET || ZVP_FEAT_DOUBLE_EXP || ZVP_FEAT_SOUND || ZVP_FEAT_FILE_SHARE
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
#if ZVP_FEAT_SOUND
    if (prev == ZVP_TOOL_SUB_SOUND && s_tools.btn_snd_cfg) {
        zvp_ui_set_focus_obj(ui, s_tools.btn_snd_cfg);
        return;
    }
#endif
#if ZVP_FEAT_FILE_SHARE
    if (prev == ZVP_TOOL_SUB_SHARE && s_tools.btn_share_open) {
        zvp_ui_set_focus_obj(ui, s_tools.btn_share_open);
        return;
    }
#endif
    (void)prev;
}
#endif

#if ZVP_FEAT_LIVE_PHOTO
static void tools_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt);
static void on_live_dur_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (s_tools.btn_live_dur) {
        zvp_ui_set_focus_obj(&rt->ui, s_tools.btn_live_dur);
    }
    (void)zvp_live_photo_cycle_preset(&rt->live_photo);
    tools_refresh(&rt->ui, rt);
}

static void on_live_toggle_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (s_tools.btn_live_toggle) {
        zvp_ui_set_focus_obj(&rt->ui, s_tools.btn_live_toggle);
    }
    (void)zvp_live_photo_toggle(&rt->live_photo);
    tools_refresh(&rt->ui, rt);
}

/* ============================================================================
 * 全屏「实况照片静态封面预览」模态页（640x480，复用公共解码/抖动管线）
 *   - 仅读取 ZVP/LIVE/ 目录下 JPG 文件头部封面 JPEG（<=512KB），跳过末尾 MP4 载荷
 *   - 左上角半透明 [ 返回 ]，右上角半透明文件名徽章，滚轮/方向键/左右滑动切图
 * ========================================================================== */
#define ZVP_LIVE_PV_MAX_JPGS   64
#define ZVP_LIVE_PV_READ_CAP   (512u * 1024u)

typedef struct live_preview_ctx {
    lv_obj_t       *modal;
    lv_obj_t       *stage;
    lv_obj_t       *img;
    lv_obj_t       *lbl_badge;
    lv_obj_t       *lbl_status;
    lv_obj_t       *lbl_empty;
    lv_image_dsc_t  dsc;
    uint16_t       *disp_565;
    int             w;
    int             h;
    int32_t         press_x;
    bool            pressing;
    bool            open;
    int             idx;
    char            photo_list[ZVP_LIVE_PV_MAX_JPGS][ZVP_DEXP_PATH_MAX];
    int             photo_cnt;
} live_preview_ctx_t;

static live_preview_ctx_t s_lpv;

static const char *lpv_basename(const char *path)
{
    if (!path || !path[0]) return "-";
    const char *p = strrchr(path, '/');
    return p ? (p + 1) : path;
}

static void lpv_free_bufs(void)
{
    if (s_lpv.img) lv_image_set_src(s_lpv.img, NULL);
    free(s_lpv.disp_565);
    s_lpv.disp_565 = NULL;
    s_lpv.w = 0;
    s_lpv.h = 0;
}

static void lpv_sync_ui(void)
{
    if (!s_lpv.open) return;
    if (s_lpv.lbl_empty) zvp_ui_set_hidden_if_changed(s_lpv.lbl_empty, s_lpv.photo_cnt > 0);
    if (s_lpv.lbl_badge) {
        char hb[160];
        if (s_lpv.photo_cnt > 0 && s_lpv.idx >= 0 && s_lpv.idx < s_lpv.photo_cnt) {
            snprintf(hb, sizeof(hb), "%s  (%d/%d)",
                     lpv_basename(s_lpv.photo_list[s_lpv.idx]),
                     s_lpv.idx + 1, s_lpv.photo_cnt);
        } else {
            snprintf(hb, sizeof(hb), "%s",
                     ZVP_TR("实况封面预览", "Live Preview", "Xem Live", "ライブ確認", "ดูภาพ Live", "Pratinjau Live", "實況封面預覽"));
        }
        zvp_ui_set_label_if_changed(s_lpv.lbl_badge, hb);
    }
}

static size_t lpv_find_jpeg_end(const uint8_t *buf, size_t len)
{
    /* 扫描封面 JPEG 到首个 EOI (FF D9)，避免误读尾部 MP4 数据 */
    if (!buf || len < 4u || buf[0] != 0xFFu || buf[1] != 0xD8u) return 0u;
    size_t i = 2u;
    while (i + 1u < len) {
        if (buf[i] != 0xFFu) {
            i++;
            continue;
        }
        while (i + 1u < len && buf[i + 1u] == 0xFFu) i++;
        if (i + 1u >= len) break;
        uint8_t m = buf[i + 1u];
        if (m == 0xD9u) {
            return i + 2u;
        }
        if (m == 0xDAu) {
            /* 进入 SOS 熵编码区后直接线性寻找 FF D9（跳过 FF 00 填充） */
            for (size_t j = i + 2u; j + 1u < len; ++j) {
                if (buf[j] == 0xFFu && buf[j + 1u] == 0xD9u) {
                    return j + 2u;
                }
            }
            return len;
        }
        if (m == 0x00u || m == 0x01u || (m >= 0xD0u && m <= 0xD7u)) {
            i += 2u;
            continue;
        }
        if (i + 3u >= len) break;
        size_t seg = ((size_t)buf[i + 2u] << 8) | (size_t)buf[i + 3u];
        if (seg < 2u) break;
        i += 2u + seg;
    }
    return len;
}

static void lpv_load_idx(zvp_runtime_t *rt, int idx)
{
    if (!s_lpv.open || !rt || s_lpv.photo_cnt <= 0) {
        lpv_sync_ui();
        return;
    }
    if (idx < 0) idx = s_lpv.photo_cnt - 1;
    if (idx >= s_lpv.photo_cnt) idx = 0;
    s_lpv.idx = idx;
    if (s_lpv.lbl_status) {
        zvp_ui_set_label_if_changed(s_lpv.lbl_status, "加载中...");
        lv_obj_set_style_text_color(s_lpv.lbl_status, ZVP_COLOR_TEXT_SUB, 0);
    }
    lpv_free_bufs();

    uint8_t *jbuf = (uint8_t *)malloc(ZVP_LIVE_PV_READ_CAP);
    uint8_t *rgb = NULL;
    int rw = 0, rh = 0;
    if (!jbuf) {
        if (s_lpv.lbl_status) {
            zvp_ui_set_label_if_changed(s_lpv.lbl_status, "内存不足");
            lv_obj_set_style_text_color(s_lpv.lbl_status, ZVP_COLOR_FOCUS_AMBER, 0);
        }
        lpv_sync_ui();
        return;
    }
    size_t got = 0u;
    int rc = zvp_hal_read_sd_range(s_lpv.photo_list[idx], 0u, jbuf, ZVP_LIVE_PV_READ_CAP, &got);
    if (rc == 0 && got > 4u && jbuf[0] == 0xFFu && jbuf[1] == 0xD8u) {
        size_t jend = lpv_find_jpeg_end(jbuf, got);
        if (jend > 4u) {
            /* 1280x720 封面 scale=1 直解 640x360，满宽无缩放伪影 */
            rc = zvp_dexp_decode_jpeg_rgb(jbuf, jend, 1, &rgb, &rw, &rh);
            if (rc != 0 || !rgb || rw <= 0 || rh <= 0) {
                if (rgb) { free(rgb); rgb = NULL; }
                rc = zvp_dexp_decode_jpeg_rgb(jbuf, jend, 2, &rgb, &rw, &rh);
            }
        } else {
            rc = -EIO;
        }
    } else {
        rc = -EIO;
    }
    free(jbuf);

    if (rc == 0 && rgb && rw > 0 && rh > 0) {
        size_t px = (size_t)rw * (size_t)rh;
        s_lpv.disp_565 = (uint16_t *)malloc(px * 2u);
        if (s_lpv.disp_565) {
            zvp_dexp_preview_render_rgb565(rgb, rw, rh, NULL, 0, 0,
                                           ZVP_DEXP_BLEND_SCREEN, 1, s_lpv.disp_565);
            s_lpv.w = rw;
            s_lpv.h = rh;
            memset(&s_lpv.dsc, 0, sizeof(s_lpv.dsc));
            s_lpv.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
            s_lpv.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
            s_lpv.dsc.header.w = (uint32_t)rw;
            s_lpv.dsc.header.h = (uint32_t)rh;
            s_lpv.dsc.header.stride = (uint32_t)rw * 2u;
            s_lpv.dsc.data_size = (uint32_t)(px * 2u);
            s_lpv.dsc.data = (const uint8_t *)s_lpv.disp_565;
            lv_image_set_src(s_lpv.img, &s_lpv.dsc);
            lv_obj_set_pos(s_lpv.img, (640 - rw) / 2, (480 - rh) / 2);
            lv_obj_set_size(s_lpv.img, rw, rh);
            lv_obj_invalidate(s_lpv.img);
            if (s_lpv.lbl_status) zvp_ui_set_label_if_changed(s_lpv.lbl_status, "");
        } else if (s_lpv.lbl_status) {
            zvp_ui_set_label_if_changed(s_lpv.lbl_status, "内存不足");
            lv_obj_set_style_text_color(s_lpv.lbl_status, ZVP_COLOR_FOCUS_AMBER, 0);
        }
    } else if (s_lpv.lbl_status) {
        zvp_ui_set_label_if_changed(s_lpv.lbl_status, "加载失败");
        lv_obj_set_style_text_color(s_lpv.lbl_status, ZVP_COLOR_FOCUS_AMBER, 0);
    }
    free(rgb);
    lpv_sync_ui();
}

static void lpv_switch(zvp_runtime_t *rt, int delta)
{
    if (!s_lpv.open || !rt || s_lpv.photo_cnt <= 1) return;
    int next = (s_lpv.idx + delta) % s_lpv.photo_cnt;
    if (next < 0) next += s_lpv.photo_cnt;
    lpv_load_idx(rt, next);
}

static void lpv_close(void)
{
    if (!s_lpv.open) return;
    zvp_runtime_t *rt = zvp_runtime_get();
    lpv_free_bufs();
    if (s_lpv.modal) lv_obj_delete(s_lpv.modal);
    memset(&s_lpv, 0, sizeof(s_lpv));
    if (rt) {
        zvp_ui_shell_set_submode(&rt->ui, false);
        if (s_tools.btn_live_preview) {
            zvp_ui_set_focus_obj(&rt->ui, s_tools.btn_live_preview);
        }
    }
}

static void on_lpv_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    lpv_close();
    if (rt) zvp_ui_refresh(&rt->ui);
}

static void on_lpv_stage_touch(lv_event_t *e)
{
    if (!s_lpv.open || s_lpv.photo_cnt <= 1) return;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        s_lpv.press_x = pt.x;
        s_lpv.pressing = true;
    } else if (code == LV_EVENT_RELEASED && s_lpv.pressing) {
        s_lpv.pressing = false;
        int32_t dx = pt.x - s_lpv.press_x;
        if (dx <= -40) lpv_switch(zvp_runtime_get(), 1);
        else if (dx >= 40) lpv_switch(zvp_runtime_get(), -1);
    }
}

static void lpv_open(zvp_runtime_t *rt)
{
    if (!rt) return;
    if (s_lpv.open) lpv_close();
    memset(&s_lpv, 0, sizeof(s_lpv));
    s_lpv.open = true;
    s_lpv.idx = 0;

    s_lpv.modal = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(s_lpv.modal, 0, 0);
    lv_obj_set_size(s_lpv.modal, 640, 480);
    lv_obj_set_style_bg_color(s_lpv.modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_lpv.modal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_lpv.modal, 0, 0);
    lv_obj_set_style_radius(s_lpv.modal, 0, 0);
    lv_obj_set_style_pad_all(s_lpv.modal, 0, 0);
    lv_obj_clear_flag(s_lpv.modal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *stage = lv_obj_create(s_lpv.modal);
    lv_obj_set_pos(stage, 0, 0);
    lv_obj_set_size(stage, 640, 480);
    lv_obj_set_style_bg_color(stage, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(stage, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(stage, 0, 0);
    lv_obj_set_style_pad_all(stage, 0, 0);
    lv_obj_clear_flag(stage, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(stage, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(stage, on_lpv_stage_touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(stage, on_lpv_stage_touch, LV_EVENT_RELEASED, NULL);
    s_lpv.stage = stage;

    s_lpv.img = lv_image_create(stage);
    lv_obj_clear_flag(s_lpv.img, LV_OBJ_FLAG_CLICKABLE);

    s_lpv.lbl_empty = zvp_ui_make_label(stage, "暂无实况照片，请先录制", &zvp_font_zh20, ZVP_COLOR_TEXT_SUB);
    lv_obj_center(s_lpv.lbl_empty);

    lv_obj_t *b_back = lv_button_create(stage);
    lv_obj_set_pos(b_back, 10, 8);
    lv_obj_set_size(b_back, 88, 36);
    lv_obj_set_style_bg_color(b_back, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(b_back, LV_OPA_60, 0);
    lv_obj_set_style_bg_color(b_back, lv_color_hex(0x3A4354), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(b_back, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_opa(b_back, LV_OPA_60, 0);
    lv_obj_set_style_border_width(b_back, 1, 0);
    lv_obj_set_style_radius(b_back, 8, 0);
    lv_obj_clear_flag(b_back, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(b_back, on_lpv_back_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbk = zvp_ui_make_label(b_back, ZVP_TR("< 返回", "< Back", "< Quay lại", "< 戻る", "< กลับ", "< Kembali", "< 返回"),
                                      &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lbk);

    lv_obj_t *badge_box = lv_obj_create(stage);
    lv_obj_set_size(badge_box, LV_SIZE_CONTENT, 32);
    lv_obj_set_style_bg_color(badge_box, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(badge_box, LV_OPA_60, 0);
    lv_obj_set_style_border_width(badge_box, 0, 0);
    lv_obj_set_style_radius(badge_box, 6, 0);
    lv_obj_set_style_pad_hor(badge_box, 10, 0);
    lv_obj_set_style_pad_ver(badge_box, 4, 0);
    lv_obj_clear_flag(badge_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    s_lpv.lbl_badge = zvp_ui_make_label(badge_box, "", &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_align(badge_box, LV_ALIGN_TOP_RIGHT, -10, 10);

    s_lpv.lbl_status = zvp_ui_make_label(stage, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_align(s_lpv.lbl_status, LV_ALIGN_BOTTOM_MID, 0, -10);

    zvp_ui_shell_set_submode(&rt->ui, true);
    s_lpv.photo_cnt = zvp_hw_list_live_jpgs(s_lpv.photo_list, ZVP_LIVE_PV_MAX_JPGS);
    if (s_lpv.photo_cnt > 0) {
        lpv_load_idx(rt, 0);
    } else {
        lpv_sync_ui();
    }
}

static void on_live_preview_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (s_tools.btn_live_preview) {
        zvp_ui_set_focus_obj(&rt->ui, s_tools.btn_live_preview);
    }
    lpv_open(rt);
}
#endif /* ZVP_FEAT_LIVE_PHOTO */

#if ZVP_FEAT_RACK_FOCUS
static void trigger_rack_hud_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    rt->rack_hud_visible = !rt->rack_hud_visible;
    zvp_logf("[rack] hud(%s) -> %d", src ? src : "?", rt->rack_hud_visible ? 1 : 0);
    if (rt->rack_hud_visible) {
        rt->input.menu_visible = false;
        zvp_ui_set_visible(&rt->ui, false);
    } else {
        zvp_ui_refresh(&rt->ui);
        zvp_ui_sync_overlay(&rt->ui);
    }
}

static void on_rack_hud_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_ui_set_focus_obj(&rt->ui, s_tools.btn_rack_hud);
        trigger_rack_hud_toggle(rt, "touch_btn");
    }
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
static void on_snd_card_toggle_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        zvp_ui_set_focus_obj(&rt->ui, s_tools.btn_snd_card_toggle);
        trigger_shutter_sound_toggle(rt, "touch_card");
    }
}

static void on_snd_cfg_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) tools_enter_subpage(&rt->ui, ZVP_TOOL_SUB_SOUND);
}

static void on_snd_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) tools_exit_to_bento(&rt->ui);
}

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
    lv_obj_set_pos(lt, 12, 10);
    lv_obj_set_width(lt, card_w - 76);
    lv_label_set_long_mode(lt, LV_LABEL_LONG_CLIP);

    lv_obj_t *badge = zvp_ui_make_m1_badge(card, out_badge_lbl);
    lv_obj_align(badge, LV_ALIGN_TOP_RIGHT, -8, 12);

    lv_obj_t *desc = zvp_ui_make_label(card, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(desc, 12, ZVP_TOOL_DESC_Y);
    lv_obj_set_width(desc, card_w - 24);
    lv_obj_set_style_text_line_space(desc, -2, 0);
    lv_label_set_long_mode(desc, LV_LABEL_LONG_WRAP);

    lv_obj_t *bp = lv_button_create(card);
    lv_obj_set_pos(bp, 12, ZVP_TOOL_BTN1_Y);
    lv_obj_set_size(bp, card_w - 24, ZVP_TOOL_BTN1_H);
    zvp_ui_style_m1_mini_btn(bp, ZVP_UI_TONE_AMBER);
    if (on_primary) lv_obj_add_event_cb(bp, on_primary, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lp = zvp_ui_make_label(bp, primary_txt, &zvp_font_zh20, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_center(lp);

    lv_obj_t *bc = lv_button_create(card);
    lv_obj_set_pos(bc, 12, ZVP_TOOL_BTN2_Y);
    lv_obj_set_size(bc, card_w - 24, ZVP_TOOL_BTN2_H);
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

#if ZVP_FEAT_SOUND || ZVP_FEAT_FILE_SHARE || ZVP_FEAT_LIVE_PHOTO
    /* 下排 3 列等大磁贴：快门音 / 文件共享 / 实况照片 */
    const int bot_total = (ZVP_FEAT_SOUND ? 1 : 0) +
                          (ZVP_FEAT_FILE_SHARE ? 1 : 0) +
                          (ZVP_FEAT_LIVE_PHOTO ? 1 : 0);
    const int32_t bot_y = (s_tools.top_col_count > 0) ? ZVP_TOOL_BOT_Y : ZVP_TOOL_TOP_Y;
    const int32_t bot_w = (bot_total == 3) ? ZVP_TOOL_CARD_W : ((bot_total == 2) ? 299 : 608);
    s_tools.bot_col_count = 0;

#if ZVP_FEAT_SOUND
    {
        int col = s_tools.bot_col_count++;
        int32_t bx = 16 + col * (bot_w + ZVP_TOOL_CARD_GAP);
        s_tools.card_sound = zvp_ui_make_panel(s_tools.bento_box, bx, bot_y, bot_w, ZVP_TOOL_BOT_H, LV_OPA_COVER);
        lv_obj_set_style_bg_color(s_tools.card_sound, ZVP_COLOR_M1_CARD, 0);

        lv_obj_t *lt_snd = zvp_ui_make_label(s_tools.card_sound,
                                             ZVP_TR("快门音", "Sound", "Âm thanh", "シャッター音", "เสียง", "Suara", "快門音"),
                                             &zvp_font_zh24, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_snd, 12, 10);
        lv_obj_set_width(lt_snd, bot_w - 76);
        lv_label_set_long_mode(lt_snd, LV_LABEL_LONG_CLIP);

        s_tools.badge_snd = zvp_ui_make_m1_badge(s_tools.card_sound, &s_tools.lbl_snd_badge);
        lv_obj_align(s_tools.badge_snd, LV_ALIGN_TOP_RIGHT, -8, 12);

        s_tools.lbl_snd_card_desc = zvp_ui_make_label(s_tools.card_sound, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(s_tools.lbl_snd_card_desc, 12, ZVP_TOOL_DESC_Y);
        lv_obj_set_width(s_tools.lbl_snd_card_desc, bot_w - 24);
        lv_obj_set_style_text_line_space(s_tools.lbl_snd_card_desc, -2, 0);
        lv_label_set_long_mode(s_tools.lbl_snd_card_desc, LV_LABEL_LONG_WRAP);

        s_tools.btn_snd_card_toggle = lv_button_create(s_tools.card_sound);
        lv_obj_set_pos(s_tools.btn_snd_card_toggle, 12, ZVP_TOOL_BTN1_Y);
        lv_obj_set_size(s_tools.btn_snd_card_toggle, bot_w - 24, ZVP_TOOL_BTN1_H);
        zvp_ui_style_m1_mini_btn(s_tools.btn_snd_card_toggle, ZVP_UI_TONE_NEUTRAL);
        lv_obj_add_event_cb(s_tools.btn_snd_card_toggle, on_snd_card_toggle_clicked, LV_EVENT_CLICKED, NULL);
        s_tools.lbl_snd_card_toggle = zvp_ui_make_label(s_tools.btn_snd_card_toggle,
                                                        ZVP_TR("开启音效", "Enable", "Bật", "有効化", "เปิด", "Aktif", "開啟音效"),
                                                        &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_center(s_tools.lbl_snd_card_toggle);

        s_tools.btn_snd_cfg = lv_button_create(s_tools.card_sound);
        lv_obj_set_pos(s_tools.btn_snd_cfg, 12, ZVP_TOOL_BTN2_Y);
        lv_obj_set_size(s_tools.btn_snd_cfg, bot_w - 24, ZVP_TOOL_BTN2_H);
        zvp_ui_style_m1_mini_btn(s_tools.btn_snd_cfg, ZVP_UI_TONE_NEUTRAL);
        lv_obj_add_event_cb(s_tools.btn_snd_cfg, on_snd_cfg_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lc_snd = zvp_ui_make_label(s_tools.btn_snd_cfg,
                                             ZVP_TR("音效设置 >", "Config >", "Cài đặt >", "設定 >", "ตั้งค่า >", "Atur >", "音效設定 >"),
                                             &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_center(lc_snd);

        s_tools.bot_primary[col] = s_tools.btn_snd_card_toggle;
        s_tools.bot_cfg[col] = s_tools.btn_snd_cfg;
    }

    /* 二级子页：自定义快门音 */
    s_tools.sub_sound = lv_obj_create(page);
    lv_obj_set_pos(s_tools.sub_sound, 0, 0);
    lv_obj_set_size(s_tools.sub_sound, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_tools.sub_sound, 0, 0);
    lv_obj_set_style_border_width(s_tools.sub_sound, 0, 0);
    lv_obj_set_style_pad_all(s_tools.sub_sound, 0, 0);
    lv_obj_clear_flag(s_tools.sub_sound, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_tools.sub_sound, LV_OBJ_FLAG_HIDDEN);

    (void)zvp_ui_make_m1_subhead(s_tools.sub_sound,
                                 ZVP_TR("自定义快门音", "Custom Shutter Sound", "Âm thanh màn trập", "カスタムシャッター音", "เสียงชัตเตอร์กำหนดเอง", "Suara Rana Kustom", "自訂快門音"),
                                 on_snd_back_clicked, NULL,
                                 &s_tools.btn_snd_back, &s_tools.lbl_snd_head_summary);

    lv_obj_t *snd_sw_box = zvp_ui_make_panel(s_tools.sub_sound, 16, 62, 608, 66, LV_OPA_COVER);
    lv_obj_set_style_bg_color(snd_sw_box, ZVP_COLOR_M1_CARD, 0);

    s_tools.btn_snd_enable = lv_button_create(snd_sw_box);
    lv_obj_set_pos(s_tools.btn_snd_enable, 14, 13);
    lv_obj_set_size(s_tools.btn_snd_enable, 282, 40);
    zvp_ui_style_m1_mini_btn(s_tools.btn_snd_enable, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_tools.btn_snd_enable, on_snd_enable_clicked, LV_EVENT_CLICKED, NULL);
    s_tools.lbl_snd_enable = zvp_ui_make_label(s_tools.btn_snd_enable,
                                               ZVP_TR("快门音: 关", "Sound: OFF", "Âm: Tắt", "音: 切", "เสียง: ปิด", "Suara: OFF", "快門音: 關"),
                                               &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(s_tools.lbl_snd_enable);

    s_tools.btn_mini_enable = lv_button_create(snd_sw_box);
    lv_obj_set_pos(s_tools.btn_mini_enable, 312, 13);
    lv_obj_set_size(s_tools.btn_mini_enable, 282, 40);
    zvp_ui_style_m1_mini_btn(s_tools.btn_mini_enable, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_tools.btn_mini_enable, on_mini_enable_clicked, LV_EVENT_CLICKED, NULL);
    s_tools.lbl_mini_enable = zvp_ui_make_label(s_tools.btn_mini_enable,
                                                ZVP_TR("浮窗: 关", "Mini: OFF", "Mini: Tắt", "ミニ: 切", "มินิ: ปิด", "Mini: OFF", "浮窗: 關"),
                                                &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(s_tools.lbl_mini_enable);

    lv_obj_t *snd_pick_box = zvp_ui_make_panel(s_tools.sub_sound, 16, 138, 608, 146, LV_OPA_COVER);
    lv_obj_set_style_bg_color(snd_pick_box, ZVP_COLOR_M1_CARD, 0);

    s_tools.btn_snd_prev = lv_button_create(snd_pick_box);
    lv_obj_set_pos(s_tools.btn_snd_prev, 18, 20);
    lv_obj_set_size(s_tools.btn_snd_prev, 74, 52);
    zvp_ui_style_m1_mini_btn(s_tools.btn_snd_prev, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_tools.btn_snd_prev, on_snd_prev_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lp = zvp_ui_make_label(s_tools.btn_snd_prev, "<", &zvp_font_zh24, ZVP_COLOR_WHITE);
    lv_obj_center(lp);

    s_tools.lbl_snd_name = zvp_ui_make_label(snd_pick_box, "Suha", &zvp_font_zh24, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(s_tools.lbl_snd_name, 104, 30);
    lv_obj_set_width(s_tools.lbl_snd_name, 400);
    lv_obj_set_style_text_align(s_tools.lbl_snd_name, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_tools.lbl_snd_name, LV_LABEL_LONG_CLIP);

    s_tools.btn_snd_next = lv_button_create(snd_pick_box);
    lv_obj_set_pos(s_tools.btn_snd_next, 516, 20);
    lv_obj_set_size(s_tools.btn_snd_next, 74, 52);
    zvp_ui_style_m1_mini_btn(s_tools.btn_snd_next, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_tools.btn_snd_next, on_snd_next_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ln = zvp_ui_make_label(s_tools.btn_snd_next, ">", &zvp_font_zh24, ZVP_COLOR_WHITE);
    lv_obj_center(ln);

    s_tools.btn_snd_test = lv_button_create(snd_pick_box);
    lv_obj_set_pos(s_tools.btn_snd_test, 18, 86);
    lv_obj_set_size(s_tools.btn_snd_test, 572, 44);
    zvp_ui_style_m1_mini_btn(s_tools.btn_snd_test, ZVP_UI_TONE_AMBER);
    lv_obj_add_event_cb(s_tools.btn_snd_test, on_snd_test_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lt = zvp_ui_make_label(s_tools.btn_snd_test, ZVP_TR("立即试听", "Play Sound", "Nghe thử", "試聴する", "ฟังตัวอย่าง", "Putar", "立即試聽"),
                                     &zvp_font_zh20, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_center(lt);

    lv_obj_t *snd_st_box = zvp_ui_make_panel(s_tools.sub_sound, 16, 294, 608, 66, LV_OPA_COVER);
    lv_obj_set_style_bg_color(snd_st_box, ZVP_COLOR_M1_CARD, 0);
    s_tools.lbl_snd_status = zvp_ui_make_label(snd_st_box, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_tools.lbl_snd_status, 16, 12);
    lv_obj_set_width(s_tools.lbl_snd_status, 576);
    lv_label_set_long_mode(s_tools.lbl_snd_status, LV_LABEL_LONG_WRAP);
#endif /* ZVP_FEAT_SOUND */

#if ZVP_FEAT_FILE_SHARE
    {
        int col = s_tools.bot_col_count++;
        int32_t bx = 16 + col * (bot_w + ZVP_TOOL_CARD_GAP);
        s_tools.card_share = zvp_ui_make_panel(s_tools.bento_box, bx, bot_y, bot_w, ZVP_TOOL_BOT_H, LV_OPA_COVER);
        lv_obj_set_style_bg_color(s_tools.card_share, ZVP_COLOR_M1_CARD, 0);

        lv_obj_t *lt_sh = zvp_ui_make_label(s_tools.card_share,
                                            ZVP_TR("文件共享", "File Share", "Chia sẻ", "ファイル共有", "แชร์ไฟล์", "Berbagi File", "檔案共享"),
                                            &zvp_font_zh24, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_sh, 12, 10);
        lv_obj_set_width(lt_sh, bot_w - 76);
        lv_label_set_long_mode(lt_sh, LV_LABEL_LONG_CLIP);

        s_tools.badge_share = zvp_ui_make_m1_badge(s_tools.card_share, &s_tools.lbl_share_badge);
        lv_obj_align(s_tools.badge_share, LV_ALIGN_TOP_RIGHT, -8, 12);

        s_tools.lbl_share_desc = zvp_ui_make_label(s_tools.card_share,
                                                   ZVP_TR("相册 / SD 卡 / FTP", "Album / SD / FTP", "Ảnh / SD / FTP", "画像 / SD / FTP", "อัลบั้ม / SD / FTP", "Album / SD / FTP", "相簿 / SD 卡 / FTP"),
                                                   &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(s_tools.lbl_share_desc, 12, ZVP_TOOL_DESC_Y);
        lv_obj_set_width(s_tools.lbl_share_desc, bot_w - 24);
        lv_obj_set_style_text_line_space(s_tools.lbl_share_desc, -2, 0);
        lv_label_set_long_mode(s_tools.lbl_share_desc, LV_LABEL_LONG_WRAP);

        s_tools.btn_share_open = lv_button_create(s_tools.card_share);
        lv_obj_set_pos(s_tools.btn_share_open, 12, ZVP_TOOL_BTN2_Y);
        lv_obj_set_size(s_tools.btn_share_open, bot_w - 24, ZVP_TOOL_BTN2_H);
        zvp_ui_style_m1_mini_btn(s_tools.btn_share_open, ZVP_UI_TONE_AMBER);
        lv_obj_add_event_cb(s_tools.btn_share_open, on_share_clicked, LV_EVENT_CLICKED, NULL);
        s_tools.lbl_share_open = zvp_ui_make_label(s_tools.btn_share_open,
                                                   ZVP_TR("进入设置 >", "Open >", "Mở >", "設定を開く >", "เปิดตั้งค่า >", "Buka >", "進入設定 >"),
                                                   &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
        lv_obj_center(s_tools.lbl_share_open);

        s_tools.bot_primary[col] = s_tools.btn_share_open;
        s_tools.bot_cfg[col] = NULL;
    }

    zvp_ui_share_subpage_build(ui, page, tools_exit_to_bento);
#endif /* ZVP_FEAT_FILE_SHARE */

#if ZVP_FEAT_LIVE_PHOTO
    /* 实况照片（与其它磁贴等大） */
    {
        int col = s_tools.bot_col_count++;
        int32_t bx = 16 + col * (bot_w + ZVP_TOOL_CARD_GAP);
        s_tools.card_live = zvp_ui_make_panel(s_tools.bento_box, bx, bot_y, bot_w, ZVP_TOOL_BOT_H, LV_OPA_COVER);
        lv_obj_set_style_bg_color(s_tools.card_live, ZVP_COLOR_M1_CARD, 0);

        lv_obj_t *lt_lv = zvp_ui_make_label(s_tools.card_live,
                                            ZVP_TR("实况照片", "Live Photo", "Live Photo", "ライブ写真", "ภาพเคลื่อนไหว", "Foto Live", "實況照片"),
                                            &zvp_font_zh24, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_lv, 12, 10);
        lv_obj_set_width(lt_lv, bot_w - 76);
        lv_label_set_long_mode(lt_lv, LV_LABEL_LONG_CLIP);

        s_tools.badge_live = zvp_ui_make_m1_badge(s_tools.card_live, &s_tools.lbl_live_badge);
        lv_obj_align(s_tools.badge_live, LV_ALIGN_TOP_RIGHT, -8, 12);

        s_tools.lbl_live_desc = zvp_ui_make_label(s_tools.card_live, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(s_tools.lbl_live_desc, 12, ZVP_TOOL_DESC_Y);
        lv_obj_set_width(s_tools.lbl_live_desc, bot_w - 24);
        lv_obj_set_style_text_line_space(s_tools.lbl_live_desc, -2, 0);
        lv_label_set_long_mode(s_tools.lbl_live_desc, LV_LABEL_LONG_WRAP);

        s_tools.btn_live_toggle = lv_button_create(s_tools.card_live);
        lv_obj_set_pos(s_tools.btn_live_toggle, 12, ZVP_TOOL_BTN1_Y);
        lv_obj_set_size(s_tools.btn_live_toggle, bot_w - 24, ZVP_TOOL_BTN1_H);
        zvp_ui_style_m1_mini_btn(s_tools.btn_live_toggle, ZVP_UI_TONE_NEUTRAL);
        lv_obj_add_event_cb(s_tools.btn_live_toggle, on_live_toggle_clicked, LV_EVENT_CLICKED, NULL);
        s_tools.lbl_live_toggle = zvp_ui_make_label(s_tools.btn_live_toggle,
                                                    ZVP_TR("开启实况", "Enable", "Bật", "有効化", "เปิด", "Aktif", "開啟實況"),
                                                    &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_center(s_tools.lbl_live_toggle);

        const int32_t lv_half_w = (bot_w - 32) / 2;
        s_tools.btn_live_dur = lv_button_create(s_tools.card_live);
        lv_obj_set_pos(s_tools.btn_live_dur, 12, ZVP_TOOL_BTN2_Y);
        lv_obj_set_size(s_tools.btn_live_dur, lv_half_w, ZVP_TOOL_BTN2_H);
        zvp_ui_style_m1_mini_btn(s_tools.btn_live_dur, ZVP_UI_TONE_AMBER);
        lv_obj_add_event_cb(s_tools.btn_live_dur, on_live_dur_clicked, LV_EVENT_CLICKED, NULL);
        s_tools.lbl_live_dur = zvp_ui_make_label(s_tools.btn_live_dur, "2.0s", &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
        lv_obj_center(s_tools.lbl_live_dur);

        s_tools.btn_live_preview = lv_button_create(s_tools.card_live);
        lv_obj_set_pos(s_tools.btn_live_preview, 12 + lv_half_w + 8, ZVP_TOOL_BTN2_Y);
        lv_obj_set_size(s_tools.btn_live_preview, lv_half_w, ZVP_TOOL_BTN2_H);
        zvp_ui_style_m1_mini_btn(s_tools.btn_live_preview, ZVP_UI_TONE_NEUTRAL);
        lv_obj_add_event_cb(s_tools.btn_live_preview, on_live_preview_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lv_pv_l = zvp_ui_make_label(s_tools.btn_live_preview,
                                              ZVP_TR("预览 >", "View >", "Xem >", "表示 >", "ดู >", "Lihat >", "預覽 >"),
                                              &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_center(lv_pv_l);

        s_tools.bot_primary[col] = s_tools.btn_live_toggle;
        s_tools.bot_cfg[col] = s_tools.btn_live_dur;
    }
#endif /* ZVP_FEAT_LIVE_PHOTO */
#endif /* ZVP_FEAT_SOUND || ZVP_FEAT_FILE_SHARE || ZVP_FEAT_LIVE_PHOTO */

#if ZVP_FEAT_RACK_FOCUS
    int32_t rack_y = (s_tools.top_col_count > 0 && s_tools.bot_col_count > 0)
                         ? ZVP_TOOL_RACK_Y
                         : ((s_tools.top_col_count > 0 || s_tools.bot_col_count > 0) ? ZVP_TOOL_BOT_Y : ZVP_TOOL_TOP_Y);
    s_tools.card_rack = zvp_ui_make_panel(s_tools.bento_box, 16, rack_y, 608, ZVP_TOOL_RACK_H, LV_OPA_COVER);
    lv_obj_set_style_bg_color(s_tools.card_rack, ZVP_COLOR_M1_CARD, 0);

    lv_obj_t *lt_rk = zvp_ui_make_label(s_tools.card_rack,
                                        ZVP_TR("A-B 自动拉焦", "A-B Rack Focus", "Chuyển nét A-B",
                                               "A-B ラックフォーカス", "โฟกัส A-B", "Rack Fokus A-B", "A-B 自動拉焦"),
                                        &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt_rk, 14, 14);
    lv_obj_set_width(lt_rk, 184);
    lv_label_set_long_mode(lt_rk, LV_LABEL_LONG_CLIP);

    s_tools.lbl_rack_summary = zvp_ui_make_label(s_tools.card_rack, "A:--  B:--", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_tools.lbl_rack_summary, 204, 15);
    lv_obj_set_width(s_tools.lbl_rack_summary, 224);
    lv_label_set_long_mode(s_tools.lbl_rack_summary, LV_LABEL_LONG_CLIP);

    s_tools.btn_rack_hud = lv_button_create(s_tools.card_rack);
    lv_obj_set_pos(s_tools.btn_rack_hud, 434, 8);
    lv_obj_set_size(s_tools.btn_rack_hud, 162, 36);
    zvp_ui_style_m1_mini_btn(s_tools.btn_rack_hud, ZVP_UI_TONE_AMBER);
    lv_obj_add_event_cb(s_tools.btn_rack_hud, on_rack_hud_clicked, LV_EVENT_CLICKED, NULL);
    s_tools.lbl_rack_hud = zvp_ui_make_label(s_tools.btn_rack_hud,
                                             ZVP_TR("浮窗: 关", "Live HUD: OFF", "HUD: Tắt",
                                                    "HUD: 切", "HUD: ปิด", "HUD: OFF", "浮窗: 關"),
                                             &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_center(s_tools.lbl_rack_hud);
#endif /* ZVP_FEAT_RACK_FOCUS */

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
    bool snd_on = rt->shutter_sound_enabled;
    const char *cur_snd = rt->sound.selected_name[0]
                              ? rt->sound.selected_name
                              : ZVP_TR("内置: 苏哈", "Built-in: Suha", "Suha", "内蔵: Suha", "ในตัว: Suha", "Bawaan: Suha", "內建: 蘇哈");

    zvp_ui_set_m1_card_active(s_tools.card_sound, snd_on);
    zvp_ui_set_m1_badge(s_tools.badge_snd, s_tools.lbl_snd_badge,
                        snd_on ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON", "已開啟")
                               : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"),
                        snd_on ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
    char snd_card_desc[96];
    snprintf(snd_card_desc, sizeof(snd_card_desc), "%s\n%s",
             cur_snd,
             rt->mini_widget_enabled
                 ? ZVP_TR("浮窗: 开", "Mini: ON", "Mini: Bật", "ミニ: 入", "มินิ: เปิด", "Mini: ON", "浮窗: 開")
                 : ZVP_TR("浮窗: 关", "Mini: OFF", "Mini: Tắt", "ミニ: 切", "มินิ: ปิด", "Mini: OFF", "浮窗: 關"));
    zvp_ui_set_label_if_changed(s_tools.lbl_snd_card_desc, snd_card_desc);
    zvp_ui_set_mini_btn_tone(s_tools.btn_snd_card_toggle, snd_on ? ZVP_UI_TONE_RED : ZVP_UI_TONE_AMBER);
    zvp_ui_set_label_if_changed(s_tools.lbl_snd_card_toggle,
                                snd_on ? ZVP_TR("关闭音效", "Disable", "Tắt", "無効化", "ปิด", "Matikan", "關閉音效")
                                       : ZVP_TR("开启音效", "Enable", "Bật", "有効化", "เปิด", "Aktifkan", "開啟音效"));

    zvp_ui_set_label_if_changed(s_tools.lbl_snd_head_summary,
                                snd_on ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON", "已開啟")
                                       : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"));

    zvp_ui_set_mini_btn_tone(s_tools.btn_snd_enable,
                             snd_on ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
    zvp_ui_set_label_if_changed(s_tools.lbl_snd_enable,
                                snd_on ? ZVP_TR("快门音: 开", "Sound: ON", "Âm: Bật", "音: 入", "เสียง: เปิด", "Suara: ON", "快門音: 開")
                                       : ZVP_TR("快门音: 关", "Sound: OFF", "Âm: Tắt", "音: 切", "เสียง: ปิด", "Suara: OFF", "快門音: 關"));

    zvp_ui_set_mini_btn_tone(s_tools.btn_mini_enable,
                             rt->mini_widget_enabled ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
    zvp_ui_set_label_if_changed(s_tools.lbl_mini_enable,
                                rt->mini_widget_enabled ? ZVP_TR("浮窗: 开", "Mini: ON", "Mini: Bật", "ミニ: 入", "มินิ: เปิด", "Mini: ON", "浮窗: 開")
                                                        : ZVP_TR("浮窗: 关", "Mini: OFF", "Mini: Tắt", "ミニ: 切", "มินิ: ปิด", "Mini: OFF", "浮窗: 關"));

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

#if ZVP_FEAT_LIVE_PHOTO
    if (s_tools.card_live) {
        bool lv_on = rt->live_photo.enabled;
        zvp_ui_set_m1_card_active(s_tools.card_live, lv_on);
        zvp_ui_set_m1_badge(s_tools.badge_live, s_tools.lbl_live_badge,
                            lv_on ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด", "ON", "已開啟")
                                  : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉"),
                            lv_on ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
        zvp_ui_set_mini_btn_tone(s_tools.btn_live_toggle,
                                 lv_on ? ZVP_UI_TONE_RED : ZVP_UI_TONE_AMBER);
        zvp_ui_set_label_if_changed(s_tools.lbl_live_toggle,
                                    lv_on ? ZVP_TR("关闭实况", "Disable", "Tắt", "オフ", "ปิด", "Matikan", "關閉實況")
                                          : ZVP_TR("开启实况", "Enable", "Bật", "入", "เปิด", "Aktifkan", "開啟實況"));
        zvp_ui_set_label_if_changed(s_tools.lbl_live_dur,
                                    zvp_live_preset_label(rt->live_photo.dur_preset));
        char lv_desc[96];
        if (rt->live_photo.hd_sync_rc == -ENOTSUP) {
            snprintf(lv_desc, sizeof(lv_desc), "PAL 请先切到 HD");
        } else if (rt->live_photo.hd_sync_rc == -EBUSY) {
            snprintf(lv_desc, sizeof(lv_desc), "录像中无法切 HD");
        } else if (rt->live_photo.hd_sync_rc < 0) {
            snprintf(lv_desc, sizeof(lv_desc), "切 HD 失败 rc=%d", (int)rt->live_photo.hd_sync_rc);
        } else if (rt->live_photo.created_count > 0u) {
            snprintf(lv_desc, sizeof(lv_desc), "已封装 %u 张",
                     (unsigned)rt->live_photo.created_count);
        } else if (lv_on) {
            snprintf(lv_desc, sizeof(lv_desc), "HD 自动停录 · 留原片");
        } else {
            snprintf(lv_desc, sizeof(lv_desc), "自动切 HD 转实况");
        }
        zvp_ui_set_label_if_changed(s_tools.lbl_live_desc, lv_desc);
    }
#endif /* ZVP_FEAT_LIVE_PHOTO */

#if ZVP_FEAT_RACK_FOCUS
    if (s_tools.card_rack) {
        char da[16], db[16], rsum[48];
        zvp_ui_rack_fmt_dist(rt->rack_a_fd, rt->rack_a_valid, da, sizeof(da));
        zvp_ui_rack_fmt_dist(rt->rack_b_fd, rt->rack_b_valid, db, sizeof(db));
        snprintf(rsum, sizeof(rsum), "A:%s  B:%s", da, db);
        zvp_ui_set_label_if_changed(s_tools.lbl_rack_summary, rsum);
        zvp_ui_set_m1_card_active(s_tools.card_rack, rt->rack_hud_visible || rt->rack_running);
        zvp_ui_set_mini_btn_tone(s_tools.btn_rack_hud,
                                 rt->rack_hud_visible ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_AMBER);
        zvp_ui_set_label_if_changed(s_tools.lbl_rack_hud,
                                    rt->rack_hud_visible
                                        ? ZVP_TR("浮窗: 开", "Live HUD: ON", "HUD: Bật", "HUD: 入", "HUD: เปิด", "HUD: ON", "浮窗: 開")
                                        : ZVP_TR("开启浮窗 >", "Open HUD >", "Mở HUD >", "HUDを開く >", "เปิด HUD >", "Buka HUD >", "開啟浮窗 >"));
    }
#endif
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
#if ZVP_FEAT_SOUND
    if (s_tools.submode == ZVP_TOOL_SUB_SOUND) return s_tools.btn_snd_enable ? s_tools.btn_snd_enable : s_tools.btn_snd_back;
#endif
#if ZVP_FEAT_FILE_SHARE
    if (s_tools.submode == ZVP_TOOL_SUB_SHARE) return zvp_ui_share_subpage_initial_focus();
#endif
    return tools_first_focus();
}

#if ZVP_FEAT_SOUND
static bool sound_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    lv_obj_t *cur = ui->focused_obj;
    if (act_mask & ZVP_ACT_CLOSE_MENU) {
        tools_exit_to_bento(ui);
        return true;
    }
    if (cur == s_tools.btn_snd_back) {
        if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
            tools_exit_to_bento(ui);
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_RIGHT)) {
            zvp_ui_set_focus_obj(ui, s_tools.btn_snd_enable);
        }
        return true;
    }
    if (cur == s_tools.btn_snd_enable) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_back);
        else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_tools.btn_mini_enable);
        else if (act_mask & ZVP_ACT_NAV_DOWN) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_prev);
        else if (act_mask & ZVP_ACT_DIAL_PREV) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_back);
        else if (act_mask & ZVP_ACT_NAV_ENTER) trigger_shutter_sound_toggle(rt, "key_sub");
        return true;
    }
    if (cur == s_tools.btn_mini_enable) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_back);
        else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_enable);
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_next);
        else if (act_mask & ZVP_ACT_NAV_ENTER) trigger_mini_widget_toggle(rt, "key_sub");
        return true;
    }
    if (cur == s_tools.btn_snd_prev) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_enable);
        else if (act_mask & ZVP_ACT_DIAL_PREV) zvp_ui_set_focus_obj(ui, s_tools.btn_mini_enable);
        else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_next);
        else if (act_mask & ZVP_ACT_NAV_DOWN) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_test);
        else if (act_mask & ZVP_ACT_NAV_ENTER) zvp_ui_sound_trigger_step(-1, "key_sub");
        return true;
    }
    if (cur == s_tools.btn_snd_next) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_tools.btn_mini_enable);
        else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_prev);
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_test);
        else if (act_mask & ZVP_ACT_NAV_ENTER) zvp_ui_sound_trigger_step(1, "key_sub");
        return true;
    }
    if (cur == s_tools.btn_snd_test) {
        if (act_mask & ZVP_ACT_NAV_UP) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_prev);
        else if (act_mask & ZVP_ACT_DIAL_PREV) zvp_ui_set_focus_obj(ui, s_tools.btn_snd_next);
        else if (act_mask & ZVP_ACT_NAV_ENTER) zvp_ui_sound_trigger_play("key_sub");
        return true;
    }
    zvp_ui_set_focus_obj(ui, s_tools.btn_snd_enable);
    return true;
}
#endif

static bool tools_handle_modal_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
#if ZVP_FEAT_LIVE_PHOTO
    if (s_lpv.open) {
        if (act_mask & (ZVP_ACT_CLOSE_MENU | ZVP_ACT_NAV_ENTER)) {
            lpv_close();
            zvp_ui_refresh(ui);
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV | ZVP_ACT_NAV_UP)) {
            lpv_switch(rt, -1);
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_DOWN)) {
            lpv_switch(rt, 1);
            return true;
        }
        return true;
    }
#endif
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
#if ZVP_FEAT_SOUND
    if (s_tools.submode == ZVP_TOOL_SUB_SOUND) {
        return sound_subpage_on_key(ui, rt, act_mask);
    }
#endif
#if ZVP_FEAT_FILE_SHARE
    if (s_tools.submode == ZVP_TOOL_SUB_SHARE) {
        return zvp_ui_share_subpage_on_key(ui, rt, act_mask);
    }
#endif
#if !ZVP_FEAT_FOCUS_BRACKET && !ZVP_FEAT_FILM_BRACKET && !ZVP_FEAT_DOUBLE_EXP && !ZVP_FEAT_SOUND && !ZVP_FEAT_FILE_SHARE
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

static bool tools_find_bot_col(lv_obj_t *obj, int *out_col, bool *out_is_cfg)
{
    for (int c = 0; c < s_tools.bot_col_count; ++c) {
        if (obj && obj == s_tools.bot_primary[c]) {
            if (out_col) *out_col = c;
            if (out_is_cfg) *out_is_cfg = false;
            return true;
        }
        if (obj && obj == s_tools.bot_cfg[c]) {
            if (out_col) *out_col = c;
            if (out_is_cfg) *out_is_cfg = true;
            return true;
        }
    }
    return false;
}

static void tools_focus_bot(zvp_ui_t *ui, int col, bool prefer_cfg)
{
    if (s_tools.bot_col_count <= 0) return;
    if (col < 0) col = 0;
    if (col >= s_tools.bot_col_count) col = s_tools.bot_col_count - 1;
    lv_obj_t *target = (prefer_cfg && s_tools.bot_cfg[col])
                           ? s_tools.bot_cfg[col]
                           : (s_tools.bot_primary[col] ? s_tools.bot_primary[col] : s_tools.bot_cfg[col]);
    if (target) zvp_ui_set_focus_obj(ui, target);
}

static void tools_trigger_bot(zvp_ui_t *ui, zvp_runtime_t *rt, lv_obj_t *cur)
{
    (void)ui;
    if (!rt || !cur) return;
#if ZVP_FEAT_SOUND
    if (cur == s_tools.btn_snd_card_toggle) {
        trigger_shutter_sound_toggle(rt, "key_card");
        return;
    }
    if (cur == s_tools.btn_snd_cfg) {
        tools_enter_subpage(ui, ZVP_TOOL_SUB_SOUND);
        return;
    }
#endif
#if ZVP_FEAT_FILE_SHARE
    if (cur == s_tools.btn_share_open) {
        tools_enter_subpage(ui, ZVP_TOOL_SUB_SHARE);
        return;
    }
#endif
#if ZVP_FEAT_LIVE_PHOTO
    if (cur == s_tools.btn_live_toggle) {
        (void)zvp_live_photo_toggle(&rt->live_photo);
        tools_refresh(ui, rt);
        return;
    }
    if (cur == s_tools.btn_live_dur) {
        (void)zvp_live_photo_cycle_preset(&rt->live_photo);
        tools_refresh(ui, rt);
        return;
    }
#endif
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
            else tools_focus_bot(ui, col, false);
        } else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
            if (col > 0) tools_focus_top(ui, col - 1, is_cfg);
        } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
            if (col + 1 < s_tools.top_col_count) tools_focus_top(ui, col + 1, is_cfg);
            else if ((act_mask & ZVP_ACT_DIAL_NEXT) && s_tools.bot_col_count > 0) tools_focus_bot(ui, 0, false);
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            if (is_cfg) tools_trigger_cfg(col);
            else tools_trigger_primary(rt, col);
        }
        return true;
    }

#if ZVP_FEAT_LIVE_PHOTO
    if (cur == s_tools.btn_live_dur) {
        if (act_mask & ZVP_ACT_NAV_UP) {
            if (s_tools.btn_live_toggle) zvp_ui_set_focus_obj(ui, s_tools.btn_live_toggle);
        } else if (act_mask & ZVP_ACT_NAV_DOWN) {
#if ZVP_FEAT_RACK_FOCUS
            if (s_tools.btn_rack_hud) zvp_ui_set_focus_obj(ui, s_tools.btn_rack_hud);
#endif
        } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
            if (s_tools.btn_live_preview) zvp_ui_set_focus_obj(ui, s_tools.btn_live_preview);
        } else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
            int my_col = 0; bool is_c = false;
            if (tools_find_bot_col(cur, &my_col, &is_c) && my_col > 0) {
                tools_focus_bot(ui, my_col - 1, true);
            }
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            (void)zvp_live_photo_cycle_preset(&rt->live_photo);
            tools_refresh(ui, rt);
        }
        return true;
    }
    if (cur == s_tools.btn_live_preview) {
        if (act_mask & ZVP_ACT_NAV_UP) {
            if (s_tools.btn_live_toggle) zvp_ui_set_focus_obj(ui, s_tools.btn_live_toggle);
        } else if (act_mask & ZVP_ACT_NAV_DOWN) {
#if ZVP_FEAT_RACK_FOCUS
            if (s_tools.btn_rack_hud) zvp_ui_set_focus_obj(ui, s_tools.btn_rack_hud);
#endif
        } else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
            if (s_tools.btn_live_dur) zvp_ui_set_focus_obj(ui, s_tools.btn_live_dur);
        } else if (act_mask & ZVP_ACT_DIAL_NEXT) {
#if ZVP_FEAT_RACK_FOCUS
            if (s_tools.btn_rack_hud) zvp_ui_set_focus_obj(ui, s_tools.btn_rack_hud);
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
            lpv_open(rt);
        }
        return true;
    }
#endif
    if (tools_find_bot_col(cur, &col, &is_cfg)) {
        if (act_mask & ZVP_ACT_NAV_UP) {
            if (is_cfg && s_tools.bot_primary[col]) {
                zvp_ui_set_focus_obj(ui, s_tools.bot_primary[col]);
            } else if (s_tools.top_col_count > 0) {
                tools_focus_top(ui, col, true);
            } else {
                zvp_ui_shell_focus_active_tab(ui);
            }
        } else if (act_mask & ZVP_ACT_NAV_DOWN) {
            if (!is_cfg && s_tools.bot_cfg[col]) {
                zvp_ui_set_focus_obj(ui, s_tools.bot_cfg[col]);
            }
#if ZVP_FEAT_RACK_FOCUS
            else if (s_tools.btn_rack_hud) {
                zvp_ui_set_focus_obj(ui, s_tools.btn_rack_hud);
            }
#endif
        } else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
            if (col > 0) {
                tools_focus_bot(ui, col - 1, is_cfg);
            } else if (act_mask & ZVP_ACT_DIAL_PREV) {
                if (s_tools.top_col_count > 0) tools_focus_top(ui, s_tools.top_col_count - 1, true);
                else zvp_ui_shell_focus_active_tab(ui);
            }
        } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
            if (col + 1 < s_tools.bot_col_count) {
                tools_focus_bot(ui, col + 1, is_cfg);
            }
#if ZVP_FEAT_RACK_FOCUS
            else if ((act_mask & ZVP_ACT_DIAL_NEXT) && s_tools.btn_rack_hud) {
                zvp_ui_set_focus_obj(ui, s_tools.btn_rack_hud);
            }
#endif
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            tools_trigger_bot(ui, rt, cur);
        }
        return true;
    }

#if ZVP_FEAT_RACK_FOCUS
    if (cur == s_tools.btn_rack_hud) {
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
            if (s_tools.bot_col_count > 0) {
                tools_focus_bot(ui, s_tools.bot_col_count - 1, true);
            } else if (s_tools.top_col_count > 0) {
                tools_focus_top(ui, s_tools.top_col_count - 1, true);
            } else {
                zvp_ui_shell_focus_active_tab(ui);
            }
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            trigger_rack_hud_toggle(rt, "key");
        }
        return true;
    }
#endif
    return false;
}

static void tools_on_leave(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    (void)rt;
#if ZVP_FEAT_LIVE_PHOTO
    lpv_close();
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
    if (s_tools.submode != ZVP_TOOL_SUB_BENTO) {
        tools_enter_subpage(ui, ZVP_TOOL_SUB_BENTO);
    }
}

static void tools_reset_state(void)
{
#if ZVP_FEAT_LIVE_PHOTO
    lpv_close();
#endif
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
