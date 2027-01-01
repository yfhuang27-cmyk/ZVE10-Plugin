#include "zvp_ui_internal.h"
#if ZVP_FEAT_HIRES
#include "zvp_hires.h"
#include "zvp_opengate.h"
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
#include "zvp_safety_shutter.h"
#endif
#if ZVP_FEAT_VIDEO_META
#include "zvp_video_meta.h"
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
#if ZVP_FEAT_CRAW
#include "zvp_craw.h"
#endif
#if ZVP_FEAT_BEAUTY_PROBE
#include "zvp_beauty_probe.h"
#endif

#include <errno.h>

typedef enum {
    ZVP_IMG_SUB_BENTO = 0,
#if ZVP_FEAT_HIRES
    ZVP_IMG_SUB_HIRES,
#endif
#if ZVP_FEAT_CRAW
    ZVP_IMG_SUB_EXTREC,
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    ZVP_IMG_SUB_SAFETY,
#endif
#if ZVP_FEAT_BEAUTY_PROBE
    ZVP_IMG_SUB_BEAUTY,
#endif
#if ZVP_ENABLE_RAW14_PATCH
    ZVP_IMG_SUB_RAW,
#endif
} zvp_img_sub_t;

typedef struct zvp_imaging_ui_ctx {
    lv_obj_t     *page;
    zvp_img_sub_t submode;

    /* Bento 首页 */
    lv_obj_t *bento_box;
#if ZVP_FEAT_HIRES
    lv_obj_t *card_hires;
    lv_obj_t *btn_hires_badge;
    lv_obj_t *lbl_hires_badge;
    lv_obj_t *lbl_hires_desc;
#endif
#if ZVP_FEAT_CRAW
    lv_obj_t *card_extrec;
    lv_obj_t *btn_extrec_badge;
    lv_obj_t *lbl_extrec_badge;
    lv_obj_t *lbl_extrec_desc;
    /* 二级子页：RAW 外录 */
    lv_obj_t *sub_extrec;
    lv_obj_t *btn_er_back;
    lv_obj_t *lbl_er_head_summary;
    lv_obj_t *btn_er_pc;
    lv_obj_t *btn_er_ssd;
    lv_obj_t *btn_er_hd30;
    lv_obj_t *btn_er_og30;
    lv_obj_t *btn_er_og24;
    lv_obj_t *btn_er_craw;
    lv_obj_t *btn_er_uncomp;
    lv_obj_t *btn_er_toggle;
    lv_obj_t *lbl_er_toggle;
    lv_obj_t *lbl_er_status;
    uint8_t   er_target;   /* 0=电脑遥控, 1=SSD(未打通置灰) */
    uint8_t   er_res;      /* 0=HD 30P (16:9), 1=3:2 30P (Mode 10), 2=3:2 24P (Mode 10) */
    uint8_t   er_uncomp;   /* 0=硬件 cRAW (1B/px), 1=无压真 12-bit (2B/px) */
    bool      er_og_owned; /* 仅当由外录开启 Mode 10 时，切回 HD 或关闭外录才自动还原 */
    int32_t   er_sync_rc;
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    lv_obj_t *card_safety;
    lv_obj_t *btn_safety_badge;
    lv_obj_t *lbl_safety_badge;
    lv_obj_t *lbl_safety_desc;
#endif
#if ZVP_FEAT_VIDEO_META
    lv_obj_t *card_vmeta;
    lv_obj_t *badge_vmeta;
    lv_obj_t *lbl_vmeta_badge;
    lv_obj_t *lbl_vmeta_desc;
#endif
#if ZVP_FEAT_FILTER_LOG
    lv_obj_t *card_flog;
    lv_obj_t *badge_flog;
    lv_obj_t *lbl_flog_badge;
    lv_obj_t *lbl_flog_desc;
#endif
#if ZVP_FEAT_HIRES
    zvp_hires_mode_t    last_hires_mode;
    zvp_opengate_mode_t last_og_mode;

    /* 二级子页：视频采样扁平矩阵 */
    lv_obj_t *sub_hires;
    lv_obj_t *btn_hr_back;
    lv_obj_t *lbl_hr_head_summary;
    lv_obj_t *mode_btns[4];
    lv_obj_t *mode_lbls[4];
    lv_obj_t *fps_btns[2];
    lv_obj_t *fps_lbls[2];
    lv_obj_t *depth_btns[2];
    lv_obj_t *depth_lbls[2];
    lv_obj_t *fmt_btns[2];
    lv_obj_t *fmt_lbls[2];
    lv_obj_t *rate_btns[4];
    lv_obj_t *rate_lbls[4];
    lv_obj_t *lbl_hr_status;
    uint8_t   pick_res;   /* 0:4.9K->1080p, 1:4.9K->4K, 2:合并HD */
    uint8_t   pick_fps;   /* 0:24p, 1:25/30p */
    uint8_t   pick_depth; /* 0:10bit, 1:8bit */
    uint8_t   pick_fmt;   /* 0:422, 1:420 */
    uint8_t   pick_rate;  /* 0..3: 50/100/150/200M */
    char      status_override[128];
#endif

#if ZVP_FEAT_SAFETY_SHUTTER
    lv_obj_t *sub_safety;
#endif
#if ZVP_FEAT_BEAUTY_PROBE
    lv_obj_t *card_beauty;
    lv_obj_t *badge_beauty;
    lv_obj_t *lbl_beauty_badge;
    lv_obj_t *lbl_beauty_desc;
    lv_obj_t *sub_beauty;
#endif
#if ZVP_ENABLE_RAW14_PATCH
    lv_obj_t *card_raw;
    lv_obj_t *btn_raw_badge;
    lv_obj_t *lbl_raw_badge;
    lv_obj_t *lbl_raw_desc;
    lv_obj_t *sub_raw;
    lv_obj_t *btn_raw_back;
    lv_obj_t *lbl_raw_head_summary;
    lv_obj_t *btn_raw_enable;
    lv_obj_t *btn_raw_disable;
    lv_obj_t *raw_btns[6][2];
    lv_obj_t *raw_lbls[6][2];
    lv_obj_t *lbl_raw_status;
#endif
#if ZVP_ENABLE_AWB_PATCH
    lv_obj_t *card_awb;
    lv_obj_t *badge_awb;
    lv_obj_t *lbl_awb_badge;
    lv_obj_t *lbl_awb_desc;
#endif
#if ZVP_FEAT_REC_LOCK
    lv_obj_t *card_reclock;
    lv_obj_t *badge_reclock;
    lv_obj_t *lbl_reclock_badge;
    lv_obj_t *lbl_reclock_desc;
#endif
    lv_obj_t *grid_cards[12];
    int       grid_cnt;
    int       grid_cols;
    int       main_cnt;
} zvp_imaging_ui_ctx_t;

static zvp_imaging_ui_ctx_t s_img;

/* ============================================================================
 * 硬件视频模式与参数合法性矩阵（完整保留，不改动底层算法与约束）
 * ========================================================================== */
#if ZVP_FEAT_HIRES

static bool hires_unpack_mode(zvp_hires_mode_t mode,
                              uint8_t *out_res, uint8_t *out_depth,
                              uint8_t *out_fmt, uint8_t *out_rate)
{
    uint8_t r = 0u, d = 0u, f = 0u, rt = 2u;
    switch (mode) {
    case ZVP_HIRES_MODE_49K_100M:       r = 0u; d = 0u; f = 0u; rt = 1u; break;
    case ZVP_HIRES_MODE_49K_150M:       r = 0u; d = 0u; f = 0u; rt = 2u; break;
    case ZVP_HIRES_MODE_49K_200M:       r = 0u; d = 0u; f = 0u; rt = 3u; break;
    case ZVP_HIRES_MODE_49K_8B_100M:    r = 0u; d = 1u; f = 0u; rt = 1u; break;
    case ZVP_HIRES_MODE_49K_8B_150M:    r = 0u; d = 1u; f = 0u; rt = 2u; break;
    case ZVP_HIRES_MODE_49K_8B_200M:    r = 0u; d = 1u; f = 0u; rt = 3u; break;
    case ZVP_HIRES_MODE_49K_4K_150M:    r = 1u; d = 1u; f = 1u; rt = 2u; break;
    case ZVP_HIRES_MODE_49K_4K_200M:    r = 1u; d = 1u; f = 1u; rt = 3u; break;
    case ZVP_HIRES_MODE_HD_8B_420_100M: r = 2u; d = 1u; f = 1u; rt = 1u; break;
    case ZVP_HIRES_MODE_HD_8B_420_150M: r = 2u; d = 1u; f = 1u; rt = 2u; break;
    case ZVP_HIRES_MODE_HD_8B_420_200M: r = 2u; d = 1u; f = 1u; rt = 3u; break;
    case ZVP_HIRES_MODE_HD_8B_422_50M:  r = 2u; d = 1u; f = 0u; rt = 0u; break;
    case ZVP_HIRES_MODE_HD_8B_422_100M: r = 2u; d = 1u; f = 0u; rt = 1u; break;
    case ZVP_HIRES_MODE_HD_8B_422_150M: r = 2u; d = 1u; f = 0u; rt = 2u; break;
    case ZVP_HIRES_MODE_HD_8B_422_200M: r = 2u; d = 1u; f = 0u; rt = 3u; break;
    case ZVP_HIRES_MODE_HD_10B_422_50M: r = 2u; d = 0u; f = 0u; rt = 0u; break;
    case ZVP_HIRES_MODE_HD_10B_422_100M:r = 2u; d = 0u; f = 0u; rt = 1u; break;
    case ZVP_HIRES_MODE_HD_10B_422_150M:r = 2u; d = 0u; f = 0u; rt = 2u; break;
    case ZVP_HIRES_MODE_HD_10B_422_200M:r = 2u; d = 0u; f = 0u; rt = 3u; break;
    default: return false;
    }
    if (out_res) *out_res = r;
    if (out_depth) *out_depth = d;
    if (out_fmt) *out_fmt = f;
    if (out_rate) *out_rate = rt;
    return true;
}

static bool hires_binning_active(const zvp_runtime_t *rt)
{
    return rt && (rt->opengate.mode == ZVP_OPENGATE_MODE_BINNING_24P ||
                  rt->opengate.mode == ZVP_OPENGATE_MODE_BINNING_30P);
}

static zvp_hires_mode_t hires_resolve_mode(uint8_t res, uint8_t depth, uint8_t fmt, uint8_t rate)
{
    if (res == 0u) {
        if (fmt != 0u || rate < 1u || rate > 3u) return ZVP_HIRES_MODE_COUNT;
        if (depth == 0u) {
            return (zvp_hires_mode_t)((rate == 1u) ? ZVP_HIRES_MODE_49K_100M :
                                      (rate == 2u) ? ZVP_HIRES_MODE_49K_150M : ZVP_HIRES_MODE_49K_200M);
        }
        if (depth == 1u) {
            return (zvp_hires_mode_t)(ZVP_HIRES_MODE_49K_8B_100M + (rate - 1u));
        }
        return ZVP_HIRES_MODE_COUNT;
    }
    if (res == 1u) {
        if (depth == 1u && fmt == 1u) {
            if (rate == 2u) return ZVP_HIRES_MODE_49K_4K_150M;
            if (rate == 3u) return ZVP_HIRES_MODE_49K_4K_200M;
        }
        return ZVP_HIRES_MODE_COUNT;
    }
    if (res == 2u) {
        if (rate > 3u) return ZVP_HIRES_MODE_COUNT;
        if (depth == 1u && fmt == 1u) {
            if (rate == 0u) return ZVP_HIRES_MODE_OFF;
            return (zvp_hires_mode_t)(ZVP_HIRES_MODE_HD_8B_420_100M + (rate - 1u));
        }
        if (depth == 1u && fmt == 0u) {
            return (zvp_hires_mode_t)(ZVP_HIRES_MODE_HD_8B_422_50M + rate);
        }
        if (depth == 0u && fmt == 0u) {
            return (zvp_hires_mode_t)(ZVP_HIRES_MODE_HD_10B_422_50M + rate);
        }
    }
    return ZVP_HIRES_MODE_COUNT;
}

static bool hires_depth_supported(uint8_t res, uint8_t d)
{
    return (res == 0u || res == 2u) ? (d <= 1u) : (d == 1u);
}

static bool hires_fmt_supported(uint8_t res, uint8_t f)
{
    if (res == 0u) return f == 0u;
    if (res == 1u) return f == 1u;
    return f <= 1u;
}

static bool hires_rate_supported(uint8_t res, uint8_t r)
{
    if (res == 2u) return r <= 3u;
    if (res == 0u) return r >= 1u && r <= 3u;
    return r == 2u || r == 3u;
}

static void ui_sync_camera_movie_spec(zvp_runtime_t *rt)
{
    if (!rt) return;
    zvp_movie_spec_t want = zvp_hires_required_movie_spec((uint8_t)rt->hires.mode, (uint8_t)rt->opengate.mode);
    rt->movie_sync_rc = zvp_bridge_sync_movie_rec_preset(want);
}

static void sync_picker_from_rt(const zvp_runtime_t *rt)
{
    if (!rt) return;
    uint8_t r = 0u, d = 0u, f = 0u, rt_i = 2u;
    bool unpacked = hires_unpack_mode(rt->hires.mode, &r, &d, &f, &rt_i);
    if (hires_binning_active(rt)) {
        s_img.pick_res = 2u;
        s_img.pick_fps = (rt->opengate.mode == ZVP_OPENGATE_MODE_BINNING_24P) ? 0u : 1u;
        if (unpacked && r == 2u) {
            s_img.pick_depth = d;
            s_img.pick_fmt = f;
            s_img.pick_rate = rt_i;
        } else {
            s_img.pick_depth = 1u;
            s_img.pick_fmt = 1u;
            s_img.pick_rate = 0u;
        }
    } else if (unpacked) {
        s_img.pick_res = r;
        s_img.pick_depth = d;
        s_img.pick_fmt = f;
        s_img.pick_rate = rt_i;
    } else {
        s_img.pick_res = 0u;
        s_img.pick_depth = 0u;
        s_img.pick_fmt = 0u;
        s_img.pick_rate = 2u;
    }
}

static void trigger_hires_disable_all(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    s_img.status_override[0] = '\0';
    zvp_hires_set_mode(&rt->hires, ZVP_HIRES_MODE_OFF);
    if (hires_binning_active(rt)) {
        zvp_opengate_set_mode(&rt->opengate, ZVP_OPENGATE_MODE_OFF);
    }
    ui_sync_camera_movie_spec(rt);
    rt->hires_trial_armed = false;
    rt->hires_trial_armed_ms = 0u;
    zvp_runtime_save_prefs();
    zvp_logf("[hires] off(%s) -> hires=%u og=%u m_sync=%d", src ? src : "?",
             (unsigned)rt->hires.mode, (unsigned)rt->opengate.mode, (int)rt->movie_sync_rc);
    zvp_ui_refresh(&rt->ui);
}

static void trigger_hires_select_mode(zvp_runtime_t *rt, zvp_hires_mode_t mode, const char *src)
{
    if (!rt || (uint32_t)mode >= ZVP_HIRES_MODE_COUNT) return;
    zvp_hires_mode_t prev_hr = rt->hires.mode;
    zvp_opengate_mode_t prev_og = rt->opengate.mode;
    zvp_movie_spec_t want_spec = zvp_hires_required_movie_spec((uint8_t)mode,
                                                               ZVP_OPENGATE_MODE_OFF);
    zvp_movie_spec_t prev_spec = zvp_hires_required_movie_spec((uint8_t)prev_hr,
                                                               (uint8_t)prev_og);
    bool prev_active = (prev_hr > ZVP_HIRES_MODE_OFF ||
                        prev_og != ZVP_OPENGATE_MODE_OFF);
    bool prev_off_for_sync = false;
    if (prev_active && prev_spec != want_spec) {
        if (prev_hr > ZVP_HIRES_MODE_OFF) {
            (void)zvp_hires_set_mode(&rt->hires, ZVP_HIRES_MODE_OFF);
        }
        if (prev_og != ZVP_OPENGATE_MODE_OFF) {
            (void)zvp_opengate_set_mode(&rt->opengate, ZVP_OPENGATE_MODE_OFF);
        }
        prev_off_for_sync = true;
    } else if (prev_og != ZVP_OPENGATE_MODE_OFF) {
        (void)zvp_opengate_set_mode(&rt->opengate, ZVP_OPENGATE_MODE_OFF);
        prev_off_for_sync = true;
    }
    /* 先尝试把机身切到目标原厂规格（超采/HD）；PAL 手动规格时允许继续套用并保留警告 */
    rt->movie_sync_rc = zvp_bridge_sync_movie_rec_preset(want_spec);
    int rc = zvp_hires_set_mode(&rt->hires, mode);
    if (rc == 0) {
        if (mode != ZVP_HIRES_MODE_OFF) {
            zvp_runtime_arm_hires_trial(zvp_monotonic_ms());
        } else {
            rt->hires_trial_armed = false;
            rt->hires_trial_armed_ms = 0u;
            zvp_runtime_save_prefs();
        }
    } else if (prev_off_for_sync) {
        if (prev_hr > ZVP_HIRES_MODE_OFF) (void)zvp_hires_set_mode(&rt->hires, prev_hr);
        if (prev_og != ZVP_OPENGATE_MODE_OFF) (void)zvp_opengate_set_mode(&rt->opengate, prev_og);
        (void)zvp_bridge_sync_movie_rec_preset(prev_spec);
    }
    zvp_logf("[hires] select(%s) -> target=%u active=%u rc=%d m_sync=%d",
             src ? src : "?", (unsigned)mode, (unsigned)rt->hires.mode, rc,
             (int)rt->movie_sync_rc);
    zvp_ui_refresh(&rt->ui);
}

static void set_opengate_sync_fail_status(int rc)
{
    snprintf(s_img.status_override, sizeof(s_img.status_override),
             ZVP_TR("OpenGate 需原厂 HD (rc=%d)",
                    "OpenGate needs stock HD (rc=%d)",
                    "OpenGate cần chuẩn HD gốc (rc=%d)",
                    "OpenGate: stock HD (rc=%d)",
                    "OpenGate ต้องใช้ HD เดิม (rc=%d)",
                    "OpenGate perlu HD bawaan (rc=%d)",
                    "OpenGate 需原廠 HD (rc=%d)"),
             rc);
}

static void trigger_binning_combo_apply(zvp_runtime_t *rt, uint8_t fps,
                                        zvp_hires_mode_t target_hd, const char *src)
{
    if (!rt || (uint32_t)target_hd >= ZVP_HIRES_MODE_COUNT) return;
    zvp_hires_mode_t prev_hr = rt->hires.mode;
    zvp_opengate_mode_t prev_og = rt->opengate.mode;
    zvp_opengate_mode_t og_target = (fps == 0u)
                                        ? ZVP_OPENGATE_MODE_OG32_24P
                                        : ZVP_OPENGATE_MODE_OG32_30P;
    zvp_movie_spec_t want_spec = zvp_hires_required_movie_spec((uint8_t)target_hd,
                                                               (uint8_t)og_target);
    zvp_movie_spec_t prev_spec = zvp_hires_required_movie_spec((uint8_t)prev_hr,
                                                               (uint8_t)prev_og);
    bool prev_active = (prev_hr > ZVP_HIRES_MODE_OFF ||
                        prev_og != ZVP_OPENGATE_MODE_OFF);
    bool prev_off_for_sync = false;
    if (prev_active && prev_spec != want_spec) {
        /* 跨规格切换（如 4.9K/4K -> OpenGate/HD，或 24p <-> 25/30p）前先退回原厂内存，
         * 避免旧硬件位点在机身切换录制规格的窗口内残留。 */
        if (prev_hr > ZVP_HIRES_MODE_OFF) {
            (void)zvp_hires_set_mode(&rt->hires, ZVP_HIRES_MODE_OFF);
        }
        if (prev_og != ZVP_OPENGATE_MODE_OFF) {
            (void)zvp_opengate_set_mode(&rt->opengate, ZVP_OPENGATE_MODE_OFF);
        }
        prev_off_for_sync = true;
    }

    /* #175/#181: 选择 OpenGate 前先把机身原厂录制规格自动切到 XAVC S HD，
     * 再写 OpenGate/hires 硬件位点；无法切 HD（4K/PAL/录影中）时拒绝启用。 */
    int sync_rc = zvp_bridge_sync_movie_rec_preset(want_spec);
    rt->movie_sync_rc = sync_rc;
    if (sync_rc != 0) {
        if (prev_off_for_sync) {
            if (prev_hr > ZVP_HIRES_MODE_OFF) (void)zvp_hires_set_mode(&rt->hires, prev_hr);
            if (prev_og != ZVP_OPENGATE_MODE_OFF) (void)zvp_opengate_set_mode(&rt->opengate, prev_og);
        }
        if (prev_active) {
            (void)zvp_bridge_sync_movie_rec_preset(prev_spec);
        }
        set_opengate_sync_fail_status(sync_rc);
        zvp_logf("[opengate] blocked(%s): HD sync rc=%d target_hd=%u og=%u spec=%u",
                 src ? src : "?", sync_rc, (unsigned)target_hd,
                 (unsigned)og_target, (unsigned)want_spec);
        zvp_ui_refresh(&rt->ui);
        return;
    }

    int hrc = zvp_hires_set_mode(&rt->hires, target_hd);
    if (hrc != 0) {
        if (prev_hr > ZVP_HIRES_MODE_OFF) {
            (void)zvp_hires_set_mode(&rt->hires, prev_hr);
        } else {
            (void)zvp_hires_set_mode(&rt->hires, ZVP_HIRES_MODE_OFF);
        }
        if (prev_og != ZVP_OPENGATE_MODE_OFF) {
            (void)zvp_opengate_set_mode(&rt->opengate, prev_og);
        }
        (void)zvp_bridge_sync_movie_rec_preset(prev_spec);
        zvp_logf("[opengate] hires fail(%s): target=%u rc=%d msg=%s",
                 src ? src : "?", (unsigned)target_hd, hrc, rt->hires.status_msg);
        zvp_ui_refresh(&rt->ui);
        return;
    }
    if (zvp_opengate_set_mode(&rt->opengate, og_target) != 0) {
        if (prev_hr > ZVP_HIRES_MODE_OFF) {
            (void)zvp_hires_set_mode(&rt->hires, prev_hr);
        } else {
            (void)zvp_hires_set_mode(&rt->hires, ZVP_HIRES_MODE_OFF);
        }
        if (prev_off_for_sync && prev_og != ZVP_OPENGATE_MODE_OFF) {
            (void)zvp_opengate_set_mode(&rt->opengate, prev_og);
        }
        (void)zvp_bridge_sync_movie_rec_preset(prev_spec);
        zvp_logf("[opengate] apply fail(%s): og=%u last_err=%d msg=%s",
                 src ? src : "?", (unsigned)og_target,
                 (int)rt->opengate.last_err, rt->opengate.status_msg);
        zvp_ui_refresh(&rt->ui);
        return;
    }
    rt->movie_sync_rc = 0;
    zvp_runtime_arm_hires_trial(zvp_monotonic_ms());
    zvp_logf("[opengate] select(%s) -> og=%u hires=%u spec=%u tkhd_hook=%d",
             src ? src : "?", (unsigned)rt->opengate.mode, (unsigned)rt->hires.mode,
             (unsigned)want_spec, rt->opengate.tkhd_hook_installed ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}

static void hires_pick_mode_cat(zvp_runtime_t *rt, uint8_t cat_idx, const char *src)
{
    if (!rt) return;
    s_img.status_override[0] = '\0';
    if (cat_idx == 0u) {
        trigger_hires_disable_all(rt, src);
        return;
    }
    uint8_t target_res = (cat_idx == 1u) ? 0u : (cat_idx == 2u) ? 1u : 2u;
    s_img.pick_res = target_res;
    if (target_res == 0u) {
        s_img.pick_fmt = 0u;
        if (s_img.pick_rate < 1u || s_img.pick_rate > 3u) s_img.pick_rate = 2u;
    } else if (target_res == 1u) {
        s_img.pick_depth = 1u;
        s_img.pick_fmt = 1u;
        if (s_img.pick_rate < 2u || s_img.pick_rate > 3u) s_img.pick_rate = 2u;
    } else {
        if (s_img.pick_depth == 0u && s_img.pick_fmt == 1u) s_img.pick_fmt = 0u;
    }
    zvp_hires_mode_t m = hires_resolve_mode(s_img.pick_res, s_img.pick_depth,
                                            s_img.pick_fmt, s_img.pick_rate);
    if (m < ZVP_HIRES_MODE_COUNT) {
        if (s_img.pick_res == 2u) {
            trigger_binning_combo_apply(rt, s_img.pick_fps, m, src);
        } else {
            trigger_hires_select_mode(rt, m, src);
        }
    }
}

static void hires_pick_param(zvp_runtime_t *rt, uint8_t group, uint8_t idx, const char *src)
{
    if (!rt) return;
    uint8_t res = (s_img.pick_res <= 2u) ? s_img.pick_res : 0u;
    bool sup = false;
    if (group == 3u) sup = (res == 2u && idx <= 1u);
    else if (group == 0u) sup = hires_depth_supported(res, idx);
    else if (group == 1u) sup = hires_fmt_supported(res, idx);
    else if (group == 2u) sup = hires_rate_supported(res, idx);

    if (!sup) {
        return;
    }
    s_img.status_override[0] = '\0';
    if (group == 3u) {
        s_img.pick_fps = idx & 1u;
    } else if (group == 0u) {
        s_img.pick_depth = idx & 1u;
        if (res == 2u && s_img.pick_depth == 0u && s_img.pick_fmt == 1u) {
            s_img.pick_fmt = 0u;
            snprintf(s_img.status_override, sizeof(s_img.status_override), "%s",
                     ZVP_TR("10bit 已自动切至 4:2:2 (硬件要求)",
                            "10bit auto-switched to 4:2:2", "10bit tu chon 4:2:2",
                            "10bitのため4:2:2へ自動切替",
                            "สลับเป็น 4:2:2 อัตโนมัติ (10bit)", "10bit otomatis ke 4:2:2", "10bit 已自動切至 4:2:2 (硬體要求)"));
        }
    } else if (group == 1u) {
        s_img.pick_fmt = idx & 1u;
        if (res == 2u && s_img.pick_fmt == 1u && s_img.pick_depth == 0u) {
            s_img.pick_depth = 1u;
            snprintf(s_img.status_override, sizeof(s_img.status_override), "%s",
                     ZVP_TR("4:2:0 已自动切至 8bit (支持机内回放)",
                            "4:2:0 auto-switched to 8bit", "4:2:0 tu chon 8bit",
                            "4:2:0のため8bitへ自動切替 (本体再生可)",
                            "สลับเป็น 8bit อัตโนมัติ (ดูในกล้องได้)", "4:2:0 otomatis ke 8bit", "4:2:0 已自動切至 8bit (支援機內重播)"));
        }
    } else if (group == 2u) {
        s_img.pick_rate = (idx <= 3u) ? idx : 1u;
    }

    zvp_hires_mode_t m = hires_resolve_mode(res, s_img.pick_depth, s_img.pick_fmt, s_img.pick_rate);
    if (m < ZVP_HIRES_MODE_COUNT) {
        if (res == 2u) {
            trigger_binning_combo_apply(rt, s_img.pick_fps, m, src);
        } else {
            trigger_hires_select_mode(rt, m, src);
        }
    }
}
#endif /* ZVP_FEAT_HIRES */

/* ============================================================================
 * 子页切换路由
 * ========================================================================== */

static lv_obj_t *imaging_first_card(void)
{
    return (s_img.grid_cnt > 0) ? s_img.grid_cards[0] : NULL;
}

static void imaging_enter_subpage(zvp_ui_t *ui, zvp_img_sub_t sub)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    (void)rt;
    s_img.submode = sub;
#if ZVP_FEAT_HIRES
    if (sub == ZVP_IMG_SUB_HIRES && rt) {
        sync_picker_from_rt(rt);
        s_img.status_override[0] = '\0';
    }
#endif
#if ZVP_FEAT_CRAW
    if (sub == ZVP_IMG_SUB_EXTREC && rt) {
        /* 选中 HD 30P 时自动将原厂录制规格同步回 XAVC S HD 30P */
        if (s_img.er_res == 0u) {
            s_img.er_sync_rc = zvp_bridge_sync_movie_rec_preset(ZVP_MOVIE_SPEC_HD_30P);
        }
    }
#endif

    bool in_sub = (sub != ZVP_IMG_SUB_BENTO);
    if (s_img.bento_box) {
        if (in_sub) lv_obj_add_flag(s_img.bento_box, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(s_img.bento_box, LV_OBJ_FLAG_HIDDEN);
    }
#if ZVP_FEAT_HIRES
    if (s_img.sub_hires) {
        if (sub == ZVP_IMG_SUB_HIRES) lv_obj_clear_flag(s_img.sub_hires, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_img.sub_hires, LV_OBJ_FLAG_HIDDEN);
    }
#endif
#if ZVP_FEAT_CRAW
    if (s_img.sub_extrec) {
        if (sub == ZVP_IMG_SUB_EXTREC) lv_obj_clear_flag(s_img.sub_extrec, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_img.sub_extrec, LV_OBJ_FLAG_HIDDEN);
    }
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    if (s_img.sub_safety) {
        if (sub == ZVP_IMG_SUB_SAFETY) lv_obj_clear_flag(s_img.sub_safety, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_img.sub_safety, LV_OBJ_FLAG_HIDDEN);
    }
#endif
#if ZVP_FEAT_BEAUTY_PROBE
    if (s_img.sub_beauty) {
        if (sub == ZVP_IMG_SUB_BEAUTY) lv_obj_clear_flag(s_img.sub_beauty, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_img.sub_beauty, LV_OBJ_FLAG_HIDDEN);
    }
#endif
#if ZVP_ENABLE_RAW14_PATCH
    if (s_img.sub_raw) {
        if (sub == ZVP_IMG_SUB_RAW) lv_obj_clear_flag(s_img.sub_raw, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_img.sub_raw, LV_OBJ_FLAG_HIDDEN);
    }
#endif

    zvp_ui_shell_set_submode(ui, in_sub);
    zvp_ui_refresh(ui);

    if (sub == ZVP_IMG_SUB_BENTO) {
        lv_obj_t *first = imaging_first_card();
        if (first) zvp_ui_set_focus_obj(ui, first);
#if ZVP_FEAT_HIRES
    } else if (sub == ZVP_IMG_SUB_HIRES) {
        uint8_t act_cat = 0u;
        if (rt) {
            if (hires_binning_active(rt)) act_cat = 3u;
            else if (rt->hires.mode == ZVP_HIRES_MODE_49K_4K_150M ||
                     rt->hires.mode == ZVP_HIRES_MODE_49K_4K_200M) act_cat = 2u;
            else if (rt->hires.mode != ZVP_HIRES_MODE_OFF) act_cat = 1u;
        }
        zvp_ui_set_focus_obj(ui, s_img.mode_btns[act_cat]);
#endif
#if ZVP_FEAT_CRAW
    } else if (sub == ZVP_IMG_SUB_EXTREC) {
        zvp_ui_set_focus_obj(ui, s_img.btn_er_toggle ? s_img.btn_er_toggle : s_img.btn_er_pc);
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    } else if (sub == ZVP_IMG_SUB_SAFETY) {
        zvp_ui_set_focus_obj(ui, zvp_ui_safety_subpage_initial_focus());
#endif
#if ZVP_FEAT_BEAUTY_PROBE
    } else if (sub == ZVP_IMG_SUB_BEAUTY) {
        zvp_ui_set_focus_obj(ui, zvp_ui_beauty_subpage_initial_focus());
#endif
#if ZVP_ENABLE_RAW14_PATCH
    } else if (sub == ZVP_IMG_SUB_RAW) {
        lv_obj_t *target = (rt && !rt->raw14.enabled) ? s_img.btn_raw_disable : s_img.btn_raw_enable;
        zvp_ui_set_focus_obj(ui, target ? target : s_img.raw_btns[0][0]);
#endif
    }
}

static void imaging_exit_to_bento(zvp_ui_t *ui)
{
    zvp_img_sub_t prev = s_img.submode;
    imaging_enter_subpage(ui, ZVP_IMG_SUB_BENTO);
#if ZVP_FEAT_HIRES
    if (prev == ZVP_IMG_SUB_HIRES && s_img.card_hires) {
        zvp_ui_set_focus_obj(ui, s_img.card_hires);
        return;
    }
#endif
#if ZVP_FEAT_CRAW
    if (prev == ZVP_IMG_SUB_EXTREC && s_img.card_extrec) {
        zvp_ui_set_focus_obj(ui, s_img.card_extrec);
        return;
    }
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    if (prev == ZVP_IMG_SUB_SAFETY && s_img.card_safety) {
        zvp_ui_set_focus_obj(ui, s_img.card_safety);
        return;
    }
#endif
#if ZVP_FEAT_BEAUTY_PROBE
    if (prev == ZVP_IMG_SUB_BEAUTY && s_img.card_beauty) {
        zvp_ui_set_focus_obj(ui, s_img.card_beauty);
        return;
    }
#endif
#if ZVP_ENABLE_RAW14_PATCH
    if (prev == ZVP_IMG_SUB_RAW && s_img.card_raw) {
        zvp_ui_set_focus_obj(ui, s_img.card_raw);
        return;
    }
#endif
    (void)prev;
    lv_obj_t *first = imaging_first_card();
    if (first) {
        zvp_ui_set_focus_obj(ui, first);
    }
}

static void on_bento_card_clicked(lv_event_t *e)
{
    zvp_img_sub_t sub = (zvp_img_sub_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    imaging_enter_subpage(&rt->ui, sub);
}

#if ZVP_ENABLE_RAW14_PATCH
/* 行序：0/1/2 = 机械单拍/连拍/包围，3/4/5 = 静音单拍/连拍/包围 */
static uint8_t *raw14_slot(zvp_raw14_config_t *cfg, uint8_t row)
{
    switch (row) {
    case 0: return &cfg->mech_single;
    case 1: return &cfg->mech_burst;
    case 2: return &cfg->mech_bracket;
    case 3: return &cfg->silent_single;
    case 4: return &cfg->silent_burst;
    case 5: return &cfg->silent_bracket;
    default: return NULL;
    }
}

static uint8_t raw14_bit_ro(const zvp_raw14_config_t *cfg, uint8_t row)
{
    switch (row) {
    case 0: return cfg->mech_single ? 1u : 0u;
    case 1: return cfg->mech_burst ? 1u : 0u;
    case 2: return cfg->mech_bracket ? 1u : 0u;
    case 3: return cfg->silent_single ? 1u : 0u;
    case 4: return cfg->silent_burst ? 1u : 0u;
    case 5: return cfg->silent_bracket ? 1u : 0u;
    default: return 0u;
    }
}

static void raw14_set_enabled(zvp_runtime_t *rt, bool enable, const char *src)
{
    if (!rt) return;
    rt->raw14.enabled = enable ? 1u : 0u;
    if (enable) {
        (void)zvp_raw14_patch_apply(&rt->raw14);
    } else {
        (void)zvp_raw14_patch_restore();
    }
    zvp_runtime_save_prefs();
    zvp_logf("[raw14] %s enabled=%u applied=%d",
             src ? src : "ui", (unsigned)rt->raw14.enabled,
             zvp_raw14_patch_is_applied() ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}

static void raw14_apply(zvp_runtime_t *rt, uint8_t row, uint8_t bit, const char *src)
{
    if (!rt || row >= 6u) return;
    /* 静音快门 SGC idx3/idx10 硬件固定 12-bit，严禁切至 14-bit (Issue #116) */
    if (row >= 3u && bit != 0u) {
        zvp_logf("[raw14] %s row=%u 14-bit blocked (silent shutter fixed 12-bit)",
                 src ? src : "ui", (unsigned)row);
        zvp_ui_refresh(&rt->ui);
        return;
    }
    uint8_t *slot = raw14_slot(&rt->raw14, row);
    if (!slot) return;
    rt->raw14.enabled = 1u;
    *slot = bit ? 1u : 0u;
    /* 相机侧连拍与包围共用同一 img_mode 路径，两项保持同步以免产生歧义 */
    if (row == 1u || row == 2u) {
        rt->raw14.mech_burst = rt->raw14.mech_bracket = *slot;
    } else if (row >= 3u) {
        rt->raw14.silent_single = 0u;
        rt->raw14.silent_burst = 0u;
        rt->raw14.silent_bracket = 0u;
    }
    zvp_raw14_patch_sanitize(&rt->raw14);
    (void)zvp_raw14_patch_apply(&rt->raw14);
    zvp_runtime_save_prefs();
    zvp_logf("[raw14] %s row=%u -> %u-bit applied=%d",
             src ? src : "ui", (unsigned)row, bit ? 14u : 12u,
             zvp_raw14_patch_is_applied() ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}

static void on_raw_badge_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_img.card_raw);
    raw14_set_enabled(rt, rt->raw14.enabled == 0u, "bento_badge");
}

static void on_raw_master_clicked(lv_event_t *e)
{
    bool enable = ((uintptr_t)lv_event_get_user_data(e)) != 0u;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, enable ? s_img.btn_raw_enable : s_img.btn_raw_disable);
    raw14_set_enabled(rt, enable, "sub_master");
}

static void on_raw_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) imaging_exit_to_bento(&rt->ui);
}

static void on_raw_opt_clicked(lv_event_t *e)
{
    uint32_t code = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    uint8_t row = (uint8_t)((code >> 8u) & 0xFFu);
    uint8_t col = (uint8_t)(code & 0xFFu);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || row >= 6u || col >= 2u) return;
    zvp_ui_set_focus_obj(&rt->ui, s_img.raw_btns[row][col]);
    raw14_apply(rt, row, col, "touch");
}
#endif /* ZVP_ENABLE_RAW14_PATCH */

#if ZVP_FEAT_HIRES
static void on_hires_badge_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_img.card_hires);
    bool bin_on = hires_binning_active(rt);
    bool is_off = (rt->hires.mode == ZVP_HIRES_MODE_OFF) && !bin_on;
    if (!is_off) {
        s_img.last_hires_mode = rt->hires.mode;
        s_img.last_og_mode = rt->opengate.mode;
        trigger_hires_disable_all(rt, "bento_badge");
        return;
    }
    if (s_img.last_og_mode == ZVP_OPENGATE_MODE_BINNING_24P ||
        s_img.last_og_mode == ZVP_OPENGATE_MODE_BINNING_30P) {
        uint8_t fps = (s_img.last_og_mode == ZVP_OPENGATE_MODE_BINNING_24P) ? 0u : 1u;
        zvp_hires_mode_t hd = (s_img.last_hires_mode > ZVP_HIRES_MODE_OFF &&
                               s_img.last_hires_mode < ZVP_HIRES_MODE_COUNT)
                                  ? s_img.last_hires_mode
                                  : ZVP_HIRES_MODE_HD_8B_420_100M;
        trigger_binning_combo_apply(rt, fps, hd, "bento_badge");
        return;
    }
    zvp_hires_mode_t target = (s_img.last_hires_mode > ZVP_HIRES_MODE_OFF &&
                               s_img.last_hires_mode < ZVP_HIRES_MODE_COUNT)
                                  ? s_img.last_hires_mode
                                  : ZVP_HIRES_MODE_49K_150M;
    trigger_hires_select_mode(rt, target, "bento_badge");
}
#endif /* ZVP_FEAT_HIRES */

#if ZVP_FEAT_SAFETY_SHUTTER
static void on_safety_badge_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_img.card_safety);
    (void)zvp_safety_cycle_preset(&rt->safety);
    zvp_runtime_save_prefs();
    zvp_logf("[safety] bento_badge -> preset=%u", (unsigned)rt->safety.preset);
    zvp_ui_refresh(&rt->ui);
}
#endif

#if ZVP_FEAT_VIDEO_META
static void on_vmeta_badge_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_img.card_vmeta);
    bool on = zvp_video_meta_toggle(&rt->video_meta);
    zvp_logf("[vmeta] bento_badge -> enabled=%d", on ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}
#endif

#if ZVP_FEAT_FILTER_LOG
static void on_flog_card_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_img.card_flog);
    bool on = zvp_filter_log_toggle(&rt->flog);
    zvp_logf("[flog] bento -> enabled=%d", on ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}
#endif

#if ZVP_ENABLE_AWB_PATCH
static void awb_toggle_opt(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    uint8_t cur = rt->awb_opt_enabled ? rt->awb_opt_level : 0u;
    uint8_t next = (uint8_t)((cur + 1u) % (uint8_t)ZVP_AWB_LEVEL_COUNT);
    bool ok = (next == 0u) ? zvp_awb_patch_restore() : zvp_awb_patch_apply_level(next);
    if (ok) {
        rt->awb_opt_level = next;
        rt->awb_opt_enabled = (next > 0u);
    } else if (next == 0u) {
        rt->awb_opt_level = 0u;
        rt->awb_opt_enabled = false;
    }
    zvp_runtime_save_prefs();
    zvp_logf("[awb] %s next=%u ok=%d applied=%d lv=%u",
             src ? src : "ui", (unsigned)next, ok ? 1 : 0,
             zvp_awb_patch_is_applied() ? 1 : 0, (unsigned)zvp_awb_patch_get_level());
    zvp_ui_refresh(&rt->ui);
}

static void on_awb_card_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_img.card_awb);
    awb_toggle_opt(rt, "bento_touch");
}
#endif

#if ZVP_FEAT_REC_LOCK
static void reclock_cycle_ui(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    zvp_rec_lock_mode_t next = zvp_rec_lock_cycle_mode(&rt->rec_lock, zvp_monotonic_ms());
    zvp_logf("[reclock] %s -> mode=%u", src ? src : "ui", (unsigned)next);
    zvp_ui_refresh(&rt->ui);
    zvp_ui_sync_overlay(&rt->ui);
}

static void on_reclock_card_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_img.card_reclock);
    reclock_cycle_ui(rt, "bento_touch");
}
#endif

#if ZVP_FEAT_HIRES
static void on_hr_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        imaging_exit_to_bento(&rt->ui);
    }
}

static void on_hr_mode_clicked(lv_event_t *e)
{
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx >= 4u) return;
    zvp_ui_set_focus_obj(&rt->ui, s_img.mode_btns[idx]);
    hires_pick_mode_cat(rt, idx, "touch_cat");
}

static void on_hr_opt_clicked(lv_event_t *e)
{
    uint32_t code = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    uint8_t grp = (uint8_t)((code >> 8u) & 0xFFu);
    uint8_t idx = (uint8_t)(code & 0xFFu);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    hires_pick_param(rt, grp, idx, "touch_opt");
}

static lv_obj_t *make_matrix_row(lv_obj_t *parent, int32_t y, const char *label)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_pos(row, 10, y);
    lv_obj_set_size(row, 588, 40);
    lv_obj_set_style_bg_opa(row, 0, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *lbl = zvp_ui_make_label(row, label, &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(lbl, 0, 9);
    lv_obj_set_width(lbl, 90);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
    return row;
}

static lv_obj_t *make_matrix_btn(lv_obj_t *row, int32_t x, int32_t w,
                                 const char *txt, uint32_t code,
                                 lv_obj_t **out_lbl)
{
    lv_obj_t *btn = lv_button_create(row);
    lv_obj_set_pos(btn, x, 2);
    lv_obj_set_size(btn, w, 36);
    zvp_ui_style_m1_mini_btn(btn, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(btn, on_hr_opt_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)code);

    lv_obj_t *lbl = zvp_ui_make_label(btn, txt, &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lbl);
    if (out_lbl) *out_lbl = lbl;
    return btn;
}
#endif /* ZVP_FEAT_HIRES */

#if ZVP_ENABLE_RAW14_PATCH
static lv_obj_t *make_raw_row(lv_obj_t *parent, int32_t y, const char *label)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_pos(row, 10, y);
    lv_obj_set_size(row, 588, 34);
    lv_obj_set_style_bg_opa(row, 0, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *lbl = zvp_ui_make_label(row, label, &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(lbl, 0, 7);
    lv_obj_set_width(lbl, 150);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
    return row;
}

static lv_obj_t *make_raw_btn(lv_obj_t *row, int32_t x, uint32_t code,
                              const char *txt, lv_obj_t **out_lbl)
{
    lv_obj_t *btn = lv_button_create(row);
    lv_obj_set_pos(btn, x, 0);
    lv_obj_set_size(btn, 160, 32);
    zvp_ui_style_m1_mini_btn(btn, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(btn, on_raw_opt_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)code);
    lv_obj_t *lbl = zvp_ui_make_label(btn, txt, &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lbl);
    if (out_lbl) *out_lbl = lbl;
    return btn;
}

static void raw14_format_summary(const zvp_raw14_config_t *cfg, char *buf, size_t cap)
{
    snprintf(buf, cap,
             ZVP_TR("机械 %u/%u/%u bit · 静音 %u/%u/%u bit",
                    "Mech %u/%u/%u bit · Silent %u/%u/%u bit",
                    "Cơ %u/%u/%u bit · Tĩnh %u/%u/%u bit",
                    "機械 %u/%u/%u bit · 静音 %u/%u/%u bit",
                    "กลไก %u/%u/%u bit · เงียบ %u/%u/%u bit", "Mek %u/%u/%u bit · Senyap %u/%u/%u bit", "機械 %u/%u/%u bit · 靜音 %u/%u/%u bit"),
             cfg->mech_single ? 14u : 12u,
             cfg->mech_burst ? 14u : 12u,
             cfg->mech_bracket ? 14u : 12u,
             cfg->silent_single ? 14u : 12u,
             cfg->silent_burst ? 14u : 12u,
             cfg->silent_bracket ? 14u : 12u);
}

static void raw14_format_card_summary(const zvp_raw14_config_t *cfg, char *buf, size_t cap)
{
    snprintf(buf, cap,
             ZVP_TR("机械 %u/%u/%u\n静音 %u/%u/%u",
                    "Mech %u/%u/%u\nSilent %u/%u/%u",
                    "Cơ %u/%u/%u\nTĩnh %u/%u/%u",
                    "機械 %u/%u/%u\n静音 %u/%u/%u",
                    "กลไก %u/%u/%u\nเงียบ %u/%u/%u", "Mek %u/%u/%u\nSenyap %u/%u/%u", "機械 %u/%u/%u\n靜音 %u/%u/%u"),
             cfg->mech_single ? 14u : 12u,
             cfg->mech_burst ? 14u : 12u,
             cfg->mech_bracket ? 14u : 12u,
             cfg->silent_single ? 14u : 12u,
             cfg->silent_burst ? 14u : 12u,
             cfg->silent_bracket ? 14u : 12u);
}

static bool raw_subpage_on_key(zvp_ui_t *ui, uint32_t act_mask)
{
    lv_obj_t *cur = ui->focused_obj;
    if (cur == s_img.btn_raw_back) {
        if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
            imaging_exit_to_bento(ui);
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_RIGHT)) {
            zvp_ui_set_focus_obj(ui, s_img.btn_raw_enable);
        }
        return true;
    }

    if (cur == s_img.btn_raw_enable || cur == s_img.btn_raw_disable) {
        bool is_en = (cur == s_img.btn_raw_enable);
        if (act_mask & ZVP_ACT_NAV_ENTER) {
            zvp_runtime_t *rt = zvp_runtime_get();
            if (rt) raw14_set_enabled(rt, is_en, "key_master");
        } else if (act_mask & ZVP_ACT_NAV_UP) {
            zvp_ui_set_focus_obj(ui, s_img.btn_raw_back);
        } else if (act_mask & ZVP_ACT_NAV_DOWN) {
            zvp_ui_set_focus_obj(ui, s_img.raw_btns[0][is_en ? 0 : 1]);
        } else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
            zvp_ui_set_focus_obj(ui, is_en ? s_img.btn_raw_back : s_img.btn_raw_enable);
        } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
            zvp_ui_set_focus_obj(ui, is_en ? s_img.btn_raw_disable : s_img.raw_btns[0][0]);
        }
        return true;
    }

    int row = -1, col = 0;
    for (int r = 0; r < 6; ++r) {
        for (int c = 0; c < 2; ++c) {
            if (cur == s_img.raw_btns[r][c]) {
                row = r;
                col = c;
            }
        }
    }
    if (row < 0) {
        row = 0;
        col = 0;
    }

    if (act_mask & ZVP_ACT_NAV_ENTER) {
        zvp_runtime_t *rt = zvp_runtime_get();
        if (rt) raw14_apply(rt, (uint8_t)row, (uint8_t)col, "key");
        return true;
    }
    if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
        if (col > 0) {
            zvp_ui_set_focus_obj(ui, s_img.raw_btns[row][col - 1]);
        } else if (row > 0) {
            zvp_ui_set_focus_obj(ui, s_img.raw_btns[row - 1][1]);
        } else {
            zvp_ui_set_focus_obj(ui, s_img.btn_raw_disable);
        }
        return true;
    }
    if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
        if (col == 0) {
            zvp_ui_set_focus_obj(ui, s_img.raw_btns[row][1]);
        } else if (row < 5) {
            zvp_ui_set_focus_obj(ui, s_img.raw_btns[row + 1][0]);
        }
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_UP) {
        if (row > 0) zvp_ui_set_focus_obj(ui, s_img.raw_btns[row - 1][col]);
        else zvp_ui_set_focus_obj(ui, col == 0 ? s_img.btn_raw_enable : s_img.btn_raw_disable);
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_DOWN) {
        if (row < 5) zvp_ui_set_focus_obj(ui, s_img.raw_btns[row + 1][col]);
        return true;
    }
    return false;
}
#endif /* ZVP_ENABLE_RAW14_PATCH */

#if ZVP_FEAT_CRAW
static void on_er_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) imaging_enter_subpage(&rt->ui, ZVP_IMG_SUB_BENTO);
}

static void er_sync_shm_geom(zvp_runtime_t *rt, uint8_t res)
{
    if (!rt || !rt->craw.liro_installed ||
        !rt->craw.ops.phys_read || !rt->craw.ops.phys_write) {
        return;
    }
    zvp_craw_shm_t shm;
    memset(&shm, 0, sizeof(shm));
    if (rt->craw.ops.phys_read(ZVP_CRAW_SHM_PA, &shm, sizeof(shm)) != 0 ||
        shm.magic != ZVP_CRAW_SHM_MAGIC ||
        shm.rec_state != 0u) {
        return;
    }
    bool use_og = (res == 1u || res == 2u);
    bool use_uncomp = (s_img.er_uncomp != 0u);
    uint32_t new_flags = shm.flags;
    new_flags = use_og ? (new_flags | ZVP_CRAW_FLAG_W0_OPENGATE)
                       : (new_flags & ~ZVP_CRAW_FLAG_W0_OPENGATE);
    new_flags = use_uncomp ? (new_flags | (1u << 18))
                           : (new_flags & ~(1u << 18));
    uint32_t want_w = use_og ? ZVP_CRAW_W0_OG_W : ZVP_CRAW_W0_HD_W;
    uint32_t want_h = use_og ? ZVP_CRAW_W0_OG_H : ZVP_CRAW_W0_HD_H;
    uint32_t want_stride = use_og
                               ? (use_uncomp ? ZVP_CRAW_W0_OG_UNCOMP_STRIDE : ZVP_CRAW_W0_OG_CRAW_STRIDE)
                               : (use_uncomp ? ZVP_CRAW_W0_HD_UNCOMP_STRIDE : ZVP_CRAW_W0_HD_CRAW_STRIDE);
    uint32_t pool_bytes = (rt->craw.pool_allocated && rt->craw.block_count > 0u)
                              ? rt->craw.blocks[0].size
                              : shm.ring_total_bytes;
    uint32_t want_slots = (want_stride > 0u) ? (pool_bytes / want_stride) : 0u;

    (void)rt->craw.ops.phys_write(
        ZVP_CRAW_SHM_PA + offsetof(zvp_craw_shm_t, flags),
        &new_flags, sizeof(new_flags));
    if (want_slots >= 2u) {
        uint32_t geom[2] = { want_stride, want_slots };
        (void)rt->craw.ops.phys_write(
            ZVP_CRAW_SHM_PA + offsetof(zvp_craw_shm_t, frame_stride),
            geom, sizeof(geom));
        rt->craw.frame_bytes = want_stride;
        rt->craw.total_slots = want_slots;
    }
    uint32_t wh[2] = { want_w, want_h };
    (void)rt->craw.ops.phys_write(
        ZVP_CRAW_SHM_PA + offsetof(zvp_craw_shm_t, target_w),
        wh, sizeof(wh));
}

static bool er_apply_og_for_res(zvp_runtime_t *rt, uint8_t res, bool armed)
{
    if (!rt) return false;
    if (armed && (res == 1u || res == 2u)) {
        zvp_opengate_mode_t want_og = (res == 2u)
                                          ? ZVP_OPENGATE_MODE_BINNING_24P
                                          : ZVP_OPENGATE_MODE_BINNING_30P;
        zvp_movie_spec_t want_spec = (res == 2u) ? ZVP_MOVIE_SPEC_HD_24P : ZVP_MOVIE_SPEC_HD_30P;
        /* #175/#181：外录 OpenGate 同样先确保机身切到原厂 HD，再写 OpenGate 位点 */
        s_img.er_sync_rc = zvp_bridge_sync_movie_rec_preset(want_spec);
        if (s_img.er_sync_rc != 0) {
            zvp_logf("[extrec] OpenGate blocked: HD sync rc=%d res=%u",
                     (int)s_img.er_sync_rc, (unsigned)res);
            return false;
        }
        if (rt->opengate.mode != want_og) {
            if (zvp_opengate_set_mode(&rt->opengate, want_og) != 0) {
                s_img.er_sync_rc = -EIO;
                return false;
            }
            s_img.er_og_owned = true;
        }
        return true;
    } else if (s_img.er_og_owned) {
        if (zvp_opengate_set_mode(&rt->opengate, ZVP_OPENGATE_MODE_OFF) == 0) {
            s_img.er_og_owned = false;
        }
        if (armed && res == 0u) {
            s_img.er_sync_rc = zvp_bridge_sync_movie_rec_preset(ZVP_MOVIE_SPEC_HD_30P);
        }
    } else if (armed && res == 0u) {
        s_img.er_sync_rc = zvp_bridge_sync_movie_rec_preset(ZVP_MOVIE_SPEC_HD_30P);
    }
    return true;
}

static void er_apply_res(zvp_runtime_t *rt, uint8_t res)
{
    if (!rt || res > 2u) {
        return;
    }
    if (rt->craw.shm_snap.rec_state != 0u) {
        return;
    }
    uint8_t prev_res = s_img.er_res;
    s_img.er_res = res;
    bool cur_on = (rt->craw.mode == ZVP_CRAW_LIRO_RAW_W0);
    if (cur_on) {
        if (er_apply_og_for_res(rt, res, true)) {
            er_sync_shm_geom(rt, res);
        } else {
            s_img.er_res = prev_res;
        }
    } else {
        zvp_movie_spec_t want_spec = (res == 2u) ? ZVP_MOVIE_SPEC_HD_24P : ZVP_MOVIE_SPEC_HD_30P;
        s_img.er_sync_rc = zvp_bridge_sync_movie_rec_preset(want_spec);
    }
    zvp_logf("[extrec] select res=%u (og_owned=%d og_mode=%u) sync_rc=%d",
             (unsigned)res, (int)s_img.er_og_owned,
             (unsigned)rt->opengate.mode, (int)s_img.er_sync_rc);
    zvp_ui_refresh(&rt->ui);
}

static void er_apply_target(zvp_runtime_t *rt, uint8_t target)
{
    if (!rt || target != 0u) {
        /* SSD 录制暂未打通，保持置灰拦截 */
        return;
    }
    s_img.er_target = 0u;
    zvp_ui_refresh(&rt->ui);
}

static void er_toggle_armed(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    bool cur_on = (rt->craw.mode == ZVP_CRAW_LIRO_RAW_W0);
    if (!cur_on) {
        if (!er_apply_og_for_res(rt, s_img.er_res, true)) {
            zvp_logf("[extrec] toggle(%s) blocked: OpenGate HD sync failed (res=%u)",
                     src ? src : "?", (unsigned)s_img.er_res);
            zvp_ui_refresh(&rt->ui);
            return;
        }
        int rc = zvp_craw_set_mode(&rt->craw, ZVP_CRAW_LIRO_RAW_W0);
        if (rc == 0) {
            er_sync_shm_geom(rt, s_img.er_res);
        } else {
            er_apply_og_for_res(rt, s_img.er_res, false);
        }
        zvp_logf("[extrec] toggle(%s) -> ARM res=%u rc=%d og=%u sync_rc=%d",
                 src ? src : "?", (unsigned)s_img.er_res, rc,
                 (unsigned)rt->opengate.mode, (int)s_img.er_sync_rc);
    } else {
        int rc = zvp_craw_set_mode(&rt->craw, ZVP_CRAW_LIRO_BYPASS);
        er_apply_og_for_res(rt, s_img.er_res, false);
        zvp_logf("[extrec] toggle(%s) -> BYPASS rc=%d og=%u",
                 src ? src : "?", rc, (unsigned)rt->opengate.mode);
    }
    zvp_ui_refresh(&rt->ui);
}

static void er_apply_uncomp(zvp_runtime_t *rt, uint8_t uncomp)
{
    if (!rt || uncomp > 1u) {
        return;
    }
    if (rt->craw.shm_snap.rec_state != 0u) {
        return;
    }
    s_img.er_uncomp = uncomp;
    if (rt->craw.mode == ZVP_CRAW_LIRO_RAW_W0) {
        er_sync_shm_geom(rt, s_img.er_res);
    }
    zvp_logf("[extrec] select fmt uncomp=%u (res=%u slots=%u)",
             (unsigned)s_img.er_uncomp, (unsigned)s_img.er_res,
             (unsigned)rt->craw.total_slots);
    zvp_ui_refresh(&rt->ui);
}

static void on_er_uncomp_clicked(lv_event_t *e)
{
    uint8_t u = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) er_apply_uncomp(rt, u);
}

static void on_er_target_clicked(lv_event_t *e)
{
    uint8_t t = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) er_apply_target(rt, t);
}

static void on_er_res_clicked(lv_event_t *e)
{
    uint8_t r = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) er_apply_res(rt, r);
}

static void on_er_toggle_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) er_toggle_armed(rt, "touch");
}

static bool extrec_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    lv_obj_t *cur = ui->focused_obj;
    if (act_mask & ZVP_ACT_CLOSE_MENU) {
        imaging_enter_subpage(ui, ZVP_IMG_SUB_BENTO);
        return true;
    }
    if (cur == s_img.btn_er_back) {
        if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_img.btn_er_pc);
        else if (act_mask & ZVP_ACT_NAV_ENTER) imaging_enter_subpage(ui, ZVP_IMG_SUB_BENTO);
        return true;
    }
    if (cur == s_img.btn_er_pc) {
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_img.btn_er_back);
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_img.btn_er_hd30);
        else if (act_mask & ZVP_ACT_NAV_ENTER) er_apply_target(rt, 0u);
        return true;
    }
    if (cur == s_img.btn_er_hd30) {
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_img.btn_er_pc);
        else if (act_mask & ZVP_ACT_NAV_RIGHT) zvp_ui_set_focus_obj(ui, s_img.btn_er_og30);
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_img.btn_er_craw);
        else if (act_mask & ZVP_ACT_NAV_ENTER) er_apply_res(rt, 0u);
        return true;
    }
    if (cur == s_img.btn_er_og30) {
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_img.btn_er_pc);
        else if (act_mask & ZVP_ACT_NAV_LEFT) zvp_ui_set_focus_obj(ui, s_img.btn_er_hd30);
        else if (act_mask & ZVP_ACT_NAV_RIGHT) zvp_ui_set_focus_obj(ui, s_img.btn_er_og24);
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_img.btn_er_craw);
        else if (act_mask & ZVP_ACT_NAV_ENTER) er_apply_res(rt, 1u);
        return true;
    }
    if (cur == s_img.btn_er_og24) {
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_img.btn_er_pc);
        else if (act_mask & ZVP_ACT_NAV_LEFT) zvp_ui_set_focus_obj(ui, s_img.btn_er_og30);
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_img.btn_er_uncomp);
        else if (act_mask & ZVP_ACT_NAV_ENTER) er_apply_res(rt, 2u);
        return true;
    }
    if (cur == s_img.btn_er_craw) {
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_img.btn_er_hd30);
        else if (act_mask & ZVP_ACT_NAV_RIGHT) zvp_ui_set_focus_obj(ui, s_img.btn_er_uncomp);
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_img.btn_er_toggle);
        else if (act_mask & ZVP_ACT_NAV_ENTER) er_apply_uncomp(rt, 0u);
        return true;
    }
    if (cur == s_img.btn_er_uncomp) {
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_img.btn_er_og24);
        else if (act_mask & ZVP_ACT_NAV_LEFT) zvp_ui_set_focus_obj(ui, s_img.btn_er_craw);
        else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) zvp_ui_set_focus_obj(ui, s_img.btn_er_toggle);
        else if (act_mask & ZVP_ACT_NAV_ENTER) er_apply_uncomp(rt, 1u);
        return true;
    }
    if (cur == s_img.btn_er_toggle) {
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) zvp_ui_set_focus_obj(ui, s_img.btn_er_craw);
        else if (act_mask & ZVP_ACT_NAV_ENTER) er_toggle_armed(rt, "key");
        return true;
    }
    return false;
}
#endif /* ZVP_FEAT_CRAW */

static void imaging_build(zvp_ui_t *ui, lv_obj_t *page)
{
    (void)ui;
    memset(&s_img, 0, sizeof(s_img));
    s_img.page = page;
    s_img.submode = ZVP_IMG_SUB_BENTO;
#if ZVP_FEAT_HIRES
    s_img.last_hires_mode = ZVP_HIRES_MODE_49K_150M;
    s_img.last_og_mode = ZVP_OPENGATE_MODE_OFF;
#endif

    /* 1. Bento 首页容器 */
    s_img.bento_box = lv_obj_create(page);
    lv_obj_set_pos(s_img.bento_box, 0, 0);
    lv_obj_set_size(s_img.bento_box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_img.bento_box, 0, 0);
    lv_obj_set_style_border_width(s_img.bento_box, 0, 0);
    lv_obj_set_style_pad_all(s_img.bento_box, 0, 0);
    lv_obj_clear_flag(s_img.bento_box, LV_OBJ_FLAG_SCROLLABLE);

    /* 主功能磁贴（二级页/多态）与底部紧凑开关磁贴分离排布 */
    const int32_t main_total = (ZVP_FEAT_HIRES ? 1 : 0) + (ZVP_FEAT_CRAW ? 1 : 0) +
                               (ZVP_FEAT_SAFETY_SHUTTER ? 1 : 0) + (ZVP_FEAT_BEAUTY_PROBE ? 1 : 0) +
                               (ZVP_ENABLE_RAW14_PATCH ? 1 : 0) + (ZVP_FEAT_REC_LOCK ? 1 : 0);
    const int32_t sw_total   = (ZVP_FEAT_VIDEO_META ? 1 : 0) + (ZVP_FEAT_FILTER_LOG ? 1 : 0) +
                               (ZVP_ENABLE_AWB_PATCH ? 1 : 0);
    const int32_t cols  = (main_total >= 5) ? 3 : ((main_total >= 2) ? 2 : (main_total > 0 ? 1 : (sw_total > 0 ? sw_total : 1)));
    const int32_t rows  = (main_total > 0) ? ((main_total + cols - 1) / cols) : 0;
    const int32_t gap_x = 10;
    const int32_t gap_y = (rows >= 2 || sw_total > 0) ? 10 : 12;
    const int32_t sw_h  = (sw_total > 0) ? ((main_total > 0) ? 68 : 136) : 0;
    const int32_t main_avail_h = 348 - (sw_total > 0 ? (sw_h + gap_y) : 0);
    const int32_t card_w = (608 - (cols - 1) * gap_x) / cols;
    int32_t card_h = (rows > 0) ? ((main_avail_h - (rows - 1) * gap_y) / rows) : 136;
    if (card_h > 168) card_h = 168;
    const int32_t total_h = (rows > 0 ? (rows * card_h + (rows - 1) * gap_y) : 0) +
                            ((rows > 0 && sw_total > 0) ? gap_y : 0) + sw_h;
    const int32_t start_y = (372 - total_h) / 2;
#if ZVP_FEAT_VIDEO_META || ZVP_FEAT_FILTER_LOG || ZVP_ENABLE_AWB_PATCH
    const int32_t sw_y    = (rows > 0) ? (start_y + rows * card_h + rows * gap_y) : start_y;
    const int32_t sw_w    = (sw_total > 0) ? ((608 - (sw_total - 1) * gap_x) / sw_total) : card_w;
    const int32_t sw_pad_x = 10;
    const int32_t sw_title_w = sw_w - ZVP_TR(76, 62, 62, 68, 64, 62, 76);
    int32_t sw_idx = 0;
#endif
    const int32_t pad_x = (cols >= 3) ? 10 : 14;
    const int32_t badge_r = (cols >= 3) ? -8 : -12;
    const int32_t title_y = (rows >= 3) ? 8 : 10;
    const int32_t desc_y  = (rows >= 3) ? 42 : 46;
    const int32_t hint_y  = card_h - 26;
    const bool    compact = (cols >= 3);
    const int32_t title_w = card_w - (compact ? ZVP_TR(84, 66, 66, 72, 68, 66, 84) : 140);
    s_img.grid_cols = cols;
    s_img.grid_cnt  = 0;
    s_img.main_cnt  = 0;

#define IMG_NEXT_POS(cx_, cy_) \
    int32_t cx_ = 16 + (s_img.grid_cnt % cols) * (card_w + gap_x); \
    int32_t cy_ = start_y + (s_img.grid_cnt / cols) * (card_h + gap_y)
#define IMG_NEXT_SW_POS(sx_, sy_) \
    int32_t sx_ = 16 + sw_idx * (sw_w + gap_x); \
    int32_t sy_ = sw_y; \
    sw_idx++

#if ZVP_FEAT_HIRES
    /* 视频采样与码率增强 */
    {
        IMG_NEXT_POS(cx, cy);
        s_img.card_hires = lv_button_create(s_img.bento_box);
        lv_obj_set_pos(s_img.card_hires, cx, cy);
        lv_obj_set_size(s_img.card_hires, card_w, card_h);
        zvp_ui_style_m1_card(s_img.card_hires, false);
        lv_obj_add_event_cb(s_img.card_hires, on_bento_card_clicked,
                            LV_EVENT_CLICKED, (void *)(uintptr_t)ZVP_IMG_SUB_HIRES);

        lv_obj_t *lt_hr = zvp_ui_make_label(s_img.card_hires,
                                            compact
                                                ? ZVP_TR("视频采样", "Sampling", "Lấy mẫu", "サンプリング", "แซมปลิง", "Sampling", "影片取樣")
                                                : ZVP_TR("视频采样与码率增强", "Video Sampling & Bitrate", "Lấy mẫu video", "動画サンプリング・ビットレート", "แซมปลิงวิดีโอและบิตเรต", "Sampling Video & Bitrate", "影片取樣與位元速率增強"),
                                            compact ? &zvp_font_zh20 : &zvp_font_zh24, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_hr, pad_x, title_y);
        lv_obj_set_width(lt_hr, title_w);
        lv_label_set_long_mode(lt_hr, LV_LABEL_LONG_CLIP);

        const int32_t hr_badge_w = compact ? 68 : 112;
        s_img.btn_hires_badge = lv_button_create(s_img.card_hires);
        lv_obj_set_size(s_img.btn_hires_badge, hr_badge_w, 28);
        lv_obj_align(s_img.btn_hires_badge, LV_ALIGN_TOP_RIGHT, badge_r, title_y - 1);
        zvp_ui_style_m1_mini_btn(s_img.btn_hires_badge, ZVP_UI_TONE_NEUTRAL);
        lv_obj_add_event_cb(s_img.btn_hires_badge, on_hires_badge_clicked, LV_EVENT_CLICKED, NULL);
        s_img.lbl_hires_badge = zvp_ui_make_label(s_img.btn_hires_badge, ZVP_TR("原厂", "Stock", "Gốc", "純正", "เดิม", "Bawaan", "原廠"),
                                                   &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_center(s_img.lbl_hires_badge);

        s_img.lbl_hires_desc = zvp_ui_make_label(s_img.card_hires, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(s_img.lbl_hires_desc, pad_x, desc_y);
        lv_obj_set_width(s_img.lbl_hires_desc, card_w - pad_x * 2);
        if (compact) lv_obj_set_style_text_line_space(s_img.lbl_hires_desc, -3, 0);
        lv_label_set_long_mode(s_img.lbl_hires_desc, LV_LABEL_LONG_WRAP);

        lv_obj_t *hr_hint = zvp_ui_make_label(s_img.card_hires,
                                              compact ? ZVP_TR("OK 配置 >", "OK: setup >", "OK >", "OK >", "OK >", "OK >", "OK 配置 >")
                                                      : ZVP_TR("点击或按 OK 配置 4.9K 超采 / OpenGate / 码率 >",
                                                               "Press OK to configure sampling & OpenGate >",
                                                               "Nhấn OK để cấu hình lấy mẫu / OpenGate >",
                                                               "OKで 4.9K超解像 / OpenGate / 帯域を設定 >",
                                                               "กด OK เพื่อตั้งค่า 4.9K / OpenGate >", "Tekan OK untuk atur sampling & OpenGate >", "點選或按 OK 配置 4.9K 超採 / OpenGate / 位元速率 >"),
                                              &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(hr_hint, pad_x, hint_y);
        s_img.grid_cards[s_img.grid_cnt++] = s_img.card_hires;
    }
#endif

#if ZVP_FEAT_CRAW
    /* RAW 外录 */
    {
        IMG_NEXT_POS(cx, cy);
        s_img.card_extrec = lv_button_create(s_img.bento_box);
        lv_obj_set_pos(s_img.card_extrec, cx, cy);
        lv_obj_set_size(s_img.card_extrec, card_w, card_h);
        zvp_ui_style_m1_card(s_img.card_extrec, false);
        lv_obj_add_event_cb(s_img.card_extrec, on_bento_card_clicked,
                            LV_EVENT_CLICKED, (void *)(uintptr_t)ZVP_IMG_SUB_EXTREC);

        lv_obj_t *lt_er = zvp_ui_make_label(s_img.card_extrec,
                                            ZVP_TR("RAW 外录", "RAW ExtRec", "Ghi RAW", "RAW外録", "RAW USB", "RAW USB", "RAW 外錄"),
                                            compact ? &zvp_font_zh20 : &zvp_font_zh24, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_er, pad_x, title_y);
        lv_obj_set_width(lt_er, title_w);
        lv_label_set_long_mode(lt_er, LV_LABEL_LONG_CLIP);

        s_img.btn_extrec_badge = lv_button_create(s_img.card_extrec);
        lv_obj_set_size(s_img.btn_extrec_badge, compact ? 74 : 96, 28);
        lv_obj_align(s_img.btn_extrec_badge, LV_ALIGN_TOP_RIGHT, badge_r, title_y - 1);
        zvp_ui_style_m1_mini_btn(s_img.btn_extrec_badge, ZVP_UI_TONE_NEUTRAL);
        lv_obj_clear_flag(s_img.btn_extrec_badge, LV_OBJ_FLAG_CLICKABLE);
        s_img.lbl_extrec_badge = zvp_ui_make_label(s_img.btn_extrec_badge,
                                                   ZVP_TR("关闭", "OFF", "Tắt", "切", "ปิด", "OFF", "關閉"),
                                                   &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_center(s_img.lbl_extrec_badge);

        s_img.lbl_extrec_desc = zvp_ui_make_label(s_img.card_extrec, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(s_img.lbl_extrec_desc, pad_x, desc_y);
        lv_obj_set_width(s_img.lbl_extrec_desc, card_w - pad_x * 2);
        if (compact) lv_obj_set_style_text_line_space(s_img.lbl_extrec_desc, -3, 0);
        lv_label_set_long_mode(s_img.lbl_extrec_desc, LV_LABEL_LONG_WRAP);

        lv_obj_t *er_hint = zvp_ui_make_label(s_img.card_extrec,
                                              compact ? ZVP_TR("OK 配置 >", "OK: setup >", "OK >", "OK >", "OK >", "OK >", "OK 配置 >")
                                                      : ZVP_TR("按 OK 配置外录方式/档位 >", "OK: mode & res >", "OK: chế độ >", "OK: 外部収録設定 >", "OK: ตั้งค่า >", "OK: atur mode >", "按 OK 配置外錄方式/檔位 >"),
                                              &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(er_hint, pad_x, hint_y);
        s_img.grid_cards[s_img.grid_cnt++] = s_img.card_extrec;
    }
#endif

#if ZVP_FEAT_SAFETY_SHUTTER
    /* 安全快门（与其它磁贴等大） */
    {
        IMG_NEXT_POS(cx, cy);
        s_img.card_safety = lv_button_create(s_img.bento_box);
        lv_obj_set_pos(s_img.card_safety, cx, cy);
        lv_obj_set_size(s_img.card_safety, card_w, card_h);
        zvp_ui_style_m1_card(s_img.card_safety, false);
        lv_obj_add_event_cb(s_img.card_safety, on_bento_card_clicked,
                            LV_EVENT_CLICKED, (void *)(uintptr_t)ZVP_IMG_SUB_SAFETY);

        lv_obj_t *lt_saf = zvp_ui_make_label(s_img.card_safety,
                                             compact
                                                 ? ZVP_TR("安全快门", "Safety", "An toàn", "安全速度", "ชัตเตอร์", "Rana Aman", "安全快門")
                                                 : ZVP_TR("自定义安全快门", "Safety Shutter", "Tốc độ an toàn", "安全シャッター速度", "ชัตเตอร์ปลอดภัย", "Rana Aman", "自訂安全快門"),
                                             compact ? &zvp_font_zh20 : &zvp_font_zh24, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_saf, pad_x, title_y);
        lv_obj_set_width(lt_saf, compact ? (card_w - 102) : 260);
        lv_label_set_long_mode(lt_saf, LV_LABEL_LONG_CLIP);

        s_img.btn_safety_badge = lv_button_create(s_img.card_safety);
        lv_obj_set_size(s_img.btn_safety_badge, compact ? 84 : 112, 28);
        lv_obj_align(s_img.btn_safety_badge, LV_ALIGN_TOP_RIGHT, badge_r, title_y - 1);
        zvp_ui_style_m1_mini_btn(s_img.btn_safety_badge, ZVP_UI_TONE_NEUTRAL);
        lv_obj_add_event_cb(s_img.btn_safety_badge, on_safety_badge_clicked, LV_EVENT_CLICKED, NULL);
        s_img.lbl_safety_badge = zvp_ui_make_label(s_img.btn_safety_badge, ZVP_TR("关闭", "OFF", "Tắt", "切", "ปิด", "OFF", "關閉"),
                                                    &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_center(s_img.lbl_safety_badge);

        s_img.lbl_safety_desc = zvp_ui_make_label(s_img.card_safety, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(s_img.lbl_safety_desc, pad_x, desc_y);
        lv_obj_set_width(s_img.lbl_safety_desc, card_w - pad_x * 2);
        if (compact) lv_obj_set_style_text_line_space(s_img.lbl_safety_desc, -3, 0);
        lv_label_set_long_mode(s_img.lbl_safety_desc, LV_LABEL_LONG_WRAP);

        lv_obj_t *saf_go = zvp_ui_make_label(s_img.card_safety,
                                             compact ? ZVP_TR("OK 设置阈值 >", "OK: limits >", "OK >", "OK >", "OK >", "OK >", "OK 設定閾值 >")
                                                     : ZVP_TR("点击或按 OK 设置镜头焦距与阈值 >",
                                                              "Press OK to configure focal length & limits >",
                                                              "Nhấn OK để cấu hình tiêu cự >",
                                                              "OKで焦点距離と下限速度を設定 >",
                                                              "กด OK เพื่อตั้งค่าทางยาวโฟกัส >", "Tekan OK untuk atur fokal & batas >", "點選或按 OK 設定鏡頭焦距與閾值 >"),
                                             &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(saf_go, pad_x, hint_y);
        s_img.grid_cards[s_img.grid_cnt++] = s_img.card_safety;
    }
#endif

#if ZVP_FEAT_BEAUTY_PROBE
    /* 人像美颜（自工具页迁入影像页） */
    {
        IMG_NEXT_POS(cx, cy);
        s_img.card_beauty = lv_button_create(s_img.bento_box);
        lv_obj_set_pos(s_img.card_beauty, cx, cy);
        lv_obj_set_size(s_img.card_beauty, card_w, card_h);
        zvp_ui_style_m1_card(s_img.card_beauty, false);
        lv_obj_add_event_cb(s_img.card_beauty, on_bento_card_clicked,
                            LV_EVENT_CLICKED, (void *)(uintptr_t)ZVP_IMG_SUB_BEAUTY);

        lv_obj_t *lt_bt = zvp_ui_make_label(s_img.card_beauty,
                                            ZVP_TR("人像美颜", "Beauty", "Beauty", "美顔", "Beauty", "Beauty", "人像美顏"),
                                            compact ? &zvp_font_zh20 : &zvp_font_zh24, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_bt, pad_x, title_y);
        lv_obj_set_width(lt_bt, title_w);
        lv_label_set_long_mode(lt_bt, LV_LABEL_LONG_CLIP);
        s_img.badge_beauty = zvp_ui_make_m1_badge(s_img.card_beauty, &s_img.lbl_beauty_badge);
        lv_obj_align(s_img.badge_beauty, LV_ALIGN_TOP_RIGHT, badge_r, title_y);

        s_img.lbl_beauty_desc = zvp_ui_make_label(s_img.card_beauty, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(s_img.lbl_beauty_desc, pad_x, desc_y);
        lv_obj_set_width(s_img.lbl_beauty_desc, card_w - pad_x * 2);
        if (compact) lv_obj_set_style_text_line_space(s_img.lbl_beauty_desc, -3, 0);
        lv_label_set_long_mode(s_img.lbl_beauty_desc, LV_LABEL_LONG_WRAP);

        lv_obj_t *bt_go = zvp_ui_make_label(s_img.card_beauty,
                                            ZVP_TR("OK 打开美颜 >", "OK: open >", "OK: mở >", "OK: 開く >", "OK: เปิด >", "OK: buka >", "OK 開啟美顏 >"),
                                            &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(bt_go, pad_x, hint_y);
        s_img.grid_cards[s_img.grid_cnt++] = s_img.card_beauty;
    }
#endif

#if ZVP_ENABLE_RAW14_PATCH
    {
        IMG_NEXT_POS(cx, cy);
        s_img.card_raw = lv_button_create(s_img.bento_box);
        lv_obj_set_pos(s_img.card_raw, cx, cy);
        lv_obj_set_size(s_img.card_raw, card_w, card_h);
        zvp_ui_style_m1_card(s_img.card_raw, false);
        lv_obj_add_event_cb(s_img.card_raw, on_bento_card_clicked, LV_EVENT_CLICKED,
                            (void *)(uintptr_t)ZVP_IMG_SUB_RAW);

        lv_obj_t *lt_raw = zvp_ui_make_label(s_img.card_raw,
                                             ZVP_TR("RAW 位深", "RAW Bit Depth", "Độ sâu RAW", "RAWビット深度", "ความลึกบิต RAW", "Bit Depth RAW", "RAW 位深"),
                                             &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_raw, pad_x, title_y);
        lv_obj_set_width(lt_raw, title_w);
        lv_label_set_long_mode(lt_raw, LV_LABEL_LONG_CLIP);

        s_img.btn_raw_badge = lv_button_create(s_img.card_raw);
        lv_obj_set_size(s_img.btn_raw_badge, compact ? 68 : 78, 28);
        lv_obj_align(s_img.btn_raw_badge, LV_ALIGN_TOP_RIGHT, badge_r, title_y - 1);
        zvp_ui_style_m1_mini_btn(s_img.btn_raw_badge, ZVP_UI_TONE_NEUTRAL);
        lv_obj_add_event_cb(s_img.btn_raw_badge, on_raw_badge_clicked, LV_EVENT_CLICKED, NULL);
        s_img.lbl_raw_badge = zvp_ui_make_label(s_img.btn_raw_badge,
                                                ZVP_TR("已启用", "ON", "Bật", "有効", "เปิด", "ON", "已啟用"),
                                                &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_center(s_img.lbl_raw_badge);

        s_img.lbl_raw_desc = zvp_ui_make_label(s_img.card_raw, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(s_img.lbl_raw_desc, pad_x, desc_y);
        lv_obj_set_width(s_img.lbl_raw_desc, card_w - pad_x * 2);
        if (compact) lv_obj_set_style_text_line_space(s_img.lbl_raw_desc, -3, 0);
        lv_label_set_long_mode(s_img.lbl_raw_desc, LV_LABEL_LONG_WRAP);

        lv_obj_t *raw_go = zvp_ui_make_label(s_img.card_raw,
                                             ZVP_TR("OK 配置 >", "OK: setup >", "OK >", "OK >", "OK >", "OK >", "OK 配置 >"),
                                             &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(raw_go, pad_x, hint_y);
        s_img.grid_cards[s_img.grid_cnt++] = s_img.card_raw;
    }
#endif

#if ZVP_FEAT_REC_LOCK
    {
        IMG_NEXT_POS(cx, cy);
        s_img.card_reclock = lv_button_create(s_img.bento_box);
        lv_obj_set_pos(s_img.card_reclock, cx, cy);
        lv_obj_set_size(s_img.card_reclock, card_w, card_h);
        zvp_ui_style_m1_card(s_img.card_reclock, false);
        lv_obj_add_event_cb(s_img.card_reclock, on_reclock_card_clicked, LV_EVENT_CLICKED, NULL);

        lv_obj_t *lt_rl = zvp_ui_make_label(s_img.card_reclock,
                                            ZVP_TR("录像锁定", "Rec Lock", "Khóa quay", "録画ロック", "ล็อกถ่าย", "Kunci Rekam", "錄影鎖定"),
                                            &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_rl, pad_x, title_y);
        lv_obj_set_width(lt_rl, title_w);
        lv_label_set_long_mode(lt_rl, LV_LABEL_LONG_CLIP);
        s_img.badge_reclock = zvp_ui_make_m1_badge(s_img.card_reclock, &s_img.lbl_reclock_badge);
        lv_obj_align(s_img.badge_reclock, LV_ALIGN_TOP_RIGHT, badge_r, title_y);

        s_img.lbl_reclock_desc = zvp_ui_make_label(s_img.card_reclock, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(s_img.lbl_reclock_desc, pad_x, desc_y);
        lv_obj_set_width(s_img.lbl_reclock_desc, card_w - pad_x * 2);
        if (compact) lv_obj_set_style_text_line_space(s_img.lbl_reclock_desc, -3, 0);
        lv_label_set_long_mode(s_img.lbl_reclock_desc, LV_LABEL_LONG_WRAP);
        s_img.grid_cards[s_img.grid_cnt++] = s_img.card_reclock;
    }
#endif

    s_img.main_cnt = s_img.grid_cnt;

    /* 底部紧凑开关行：录像元数据 / 滤镜记录 / 白平衡优化 */
#if ZVP_FEAT_VIDEO_META
    {
        IMG_NEXT_SW_POS(sx, sy);
        s_img.card_vmeta = lv_button_create(s_img.bento_box);
        lv_obj_set_pos(s_img.card_vmeta, sx, sy);
        lv_obj_set_size(s_img.card_vmeta, sw_w, sw_h);
        zvp_ui_style_m1_card(s_img.card_vmeta, false);
        lv_obj_add_event_cb(s_img.card_vmeta, on_vmeta_badge_clicked, LV_EVENT_CLICKED, NULL);

        lv_obj_t *lt_vm = zvp_ui_make_label(s_img.card_vmeta,
                                            ZVP_TR("录像元数据", "Video Metadata", "Siêu dữ liệu", "動画メタデータ", "เมทาดาทาวิดีโอ", "Metadata Video", "錄影後設資料"),
                                            &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_vm, sw_pad_x, 9);
        lv_obj_set_width(lt_vm, sw_title_w);
        lv_label_set_long_mode(lt_vm, LV_LABEL_LONG_CLIP);
        s_img.badge_vmeta = zvp_ui_make_m1_badge(s_img.card_vmeta, &s_img.lbl_vmeta_badge);
        lv_obj_align(s_img.badge_vmeta, LV_ALIGN_TOP_RIGHT, -8, 10);

        s_img.lbl_vmeta_desc = zvp_ui_make_label(s_img.card_vmeta, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(s_img.lbl_vmeta_desc, sw_pad_x, 38);
        lv_obj_set_width(s_img.lbl_vmeta_desc, sw_w - sw_pad_x * 2);
        lv_label_set_long_mode(s_img.lbl_vmeta_desc, LV_LABEL_LONG_CLIP);
        s_img.grid_cards[s_img.grid_cnt++] = s_img.card_vmeta;
    }
#endif

#if ZVP_FEAT_FILTER_LOG
    {
        IMG_NEXT_SW_POS(sx, sy);
        s_img.card_flog = lv_button_create(s_img.bento_box);
        lv_obj_set_pos(s_img.card_flog, sx, sy);
        lv_obj_set_size(s_img.card_flog, sw_w, sw_h);
        zvp_ui_style_m1_card(s_img.card_flog, false);
        lv_obj_add_event_cb(s_img.card_flog, on_flog_card_clicked, LV_EVENT_CLICKED, NULL);

        lv_obj_t *lt_fg = zvp_ui_make_label(s_img.card_flog,
                                            ZVP_TR("滤镜记录", "Filter Record", "Nhật ký lọc", "フィルタ記録", "บันทึกฟิลเตอร์", "Catatan Filter", "濾鏡記錄"),
                                            &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_fg, sw_pad_x, 9);
        lv_obj_set_width(lt_fg, sw_title_w);
        lv_label_set_long_mode(lt_fg, LV_LABEL_LONG_CLIP);
        s_img.badge_flog = zvp_ui_make_m1_badge(s_img.card_flog, &s_img.lbl_flog_badge);
        lv_obj_align(s_img.badge_flog, LV_ALIGN_TOP_RIGHT, -8, 10);

        s_img.lbl_flog_desc = zvp_ui_make_label(s_img.card_flog, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(s_img.lbl_flog_desc, sw_pad_x, 38);
        lv_obj_set_width(s_img.lbl_flog_desc, sw_w - sw_pad_x * 2);
        lv_label_set_long_mode(s_img.lbl_flog_desc, LV_LABEL_LONG_CLIP);
        s_img.grid_cards[s_img.grid_cnt++] = s_img.card_flog;
    }
#endif

#if ZVP_ENABLE_AWB_PATCH
    {
        IMG_NEXT_SW_POS(sx, sy);
        s_img.card_awb = lv_button_create(s_img.bento_box);
        lv_obj_set_pos(s_img.card_awb, sx, sy);
        lv_obj_set_size(s_img.card_awb, sw_w, sw_h);
        zvp_ui_style_m1_card(s_img.card_awb, false);
        lv_obj_add_event_cb(s_img.card_awb, on_awb_card_clicked, LV_EVENT_CLICKED, NULL);

        lv_obj_t *lt_awb = zvp_ui_make_label(s_img.card_awb,
                                             ZVP_TR("白平衡优化", "AWB Optimize", "Tối ưu AWB", "AWB最適化", "ปรับสมดุลขาว", "Optimasi AWB", "白平衡最佳化"),
                                             &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_awb, sw_pad_x, 9);
        lv_obj_set_width(lt_awb, sw_title_w);
        lv_label_set_long_mode(lt_awb, LV_LABEL_LONG_CLIP);
        s_img.badge_awb = zvp_ui_make_m1_badge(s_img.card_awb, &s_img.lbl_awb_badge);
        lv_obj_align(s_img.badge_awb, LV_ALIGN_TOP_RIGHT, -8, 10);

        s_img.lbl_awb_desc = zvp_ui_make_label(s_img.card_awb, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
        lv_obj_set_pos(s_img.lbl_awb_desc, sw_pad_x, 38);
        lv_obj_set_width(s_img.lbl_awb_desc, sw_w - sw_pad_x * 2);
        lv_label_set_long_mode(s_img.lbl_awb_desc, LV_LABEL_LONG_CLIP);
        s_img.grid_cards[s_img.grid_cnt++] = s_img.card_awb;
    }
#endif
#undef IMG_NEXT_SW_POS
#undef IMG_NEXT_POS

#if ZVP_FEAT_HIRES
    /* 2. 二级子页：视频采样扁平矩阵 */
    s_img.sub_hires = lv_obj_create(page);
    lv_obj_set_pos(s_img.sub_hires, 0, 0);
    lv_obj_set_size(s_img.sub_hires, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_img.sub_hires, 0, 0);
    lv_obj_set_style_border_width(s_img.sub_hires, 0, 0);
    lv_obj_set_style_pad_all(s_img.sub_hires, 0, 0);
    lv_obj_clear_flag(s_img.sub_hires, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_img.sub_hires, LV_OBJ_FLAG_HIDDEN);

    (void)zvp_ui_make_m1_subhead(s_img.sub_hires,
                                 ZVP_TR("视频采样与码率", "Video Sampling", "Lấy mẫu video", "動画サンプリング", "แซมปลิงวิดีโอ", "Sampling Video", "影片取樣與位元速率"),
                                 on_hr_back_clicked, NULL,
                                 &s_img.btn_hr_back, &s_img.lbl_hr_head_summary);

    static const char *const k_mode_txts[4] = {
        ZVP_TR("原厂关闭", "Stock OFF", "Tắt gốc", "純正 (切)", "เดิม (ปิด)", "Bawaan OFF", "原廠關閉"),
        ZVP_TR("4.9K -> HD", "4.9K -> HD", "4.9K -> HD", "4.9K -> HD", "4.9K -> HD", "4.9K -> HD", "4.9K -> HD"),
        ZVP_TR("4.9K -> 4K", "4.9K -> 4K", "4.9K -> 4K", "4.9K -> 4K", "4.9K -> 4K", "4.9K -> 4K", "4.9K -> 4K"),
        ZVP_TR("OpenGate 3:2", "OpenGate 3:2", "OpenGate 3:2", "OpenGate 3:2", "OpenGate 3:2", "OpenGate 3:2", "OpenGate 3:2"),
    };
    for (int i = 0; i < 4; ++i) {
        lv_obj_t *mb = lv_button_create(s_img.sub_hires);
        lv_obj_set_pos(mb, 16 + i * 154, 66);
        lv_obj_set_size(mb, 146, 44);
        zvp_ui_style_m1_mini_btn(mb, ZVP_UI_TONE_NEUTRAL);
        lv_obj_add_event_cb(mb, on_hr_mode_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        s_img.mode_lbls[i] = zvp_ui_make_label(mb, k_mode_txts[i], &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_center(s_img.mode_lbls[i]);
        s_img.mode_btns[i] = mb;
    }

    lv_obj_t *mat_box = zvp_ui_make_panel(s_img.sub_hires, 16, 118, 608, 214, LV_OPA_COVER);
    lv_obj_set_style_bg_color(mat_box, ZVP_COLOR_M1_CARD, 0);

    lv_obj_t *r_fps = make_matrix_row(mat_box, 8, ZVP_TR("帧率时序", "Framerate", "Khung hình", "フレームレート", "เฟรมเรต", "Framerate", "幀率時序"));
    s_img.fps_btns[0] = make_matrix_btn(r_fps, 96, 240, "24p",    (3u << 8u) | 0u, &s_img.fps_lbls[0]);
    s_img.fps_btns[1] = make_matrix_btn(r_fps, 346, 240, "25/30p", (3u << 8u) | 1u, &s_img.fps_lbls[1]);

    lv_obj_t *r_dep = make_matrix_row(mat_box, 58, ZVP_TR("位深", "Bit Depth", "Độ sâu", "ビット深度", "ความลึกบิต", "Bit Depth", "位深"));
    s_img.depth_btns[0] = make_matrix_btn(r_dep, 96, 240, "10bit", (0u << 8u) | 0u, &s_img.depth_lbls[0]);
    s_img.depth_btns[1] = make_matrix_btn(r_dep, 346, 240, "8bit",  (0u << 8u) | 1u, &s_img.depth_lbls[1]);

    lv_obj_t *r_fmt = make_matrix_row(mat_box, 108, ZVP_TR("色度采样", "Chroma", "Màu sắc", "クロマ形式", "สีโครมา", "Chroma", "色度取樣"));
    s_img.fmt_btns[0] = make_matrix_btn(r_fmt, 96, 240, "4:2:2", (1u << 8u) | 0u, &s_img.fmt_lbls[0]);
    s_img.fmt_btns[1] = make_matrix_btn(r_fmt, 346, 240, "4:2:0", (1u << 8u) | 1u, &s_img.fmt_lbls[1]);

    lv_obj_t *r_rat = make_matrix_row(mat_box, 158, ZVP_TR("码率", "Bitrate", "Bitrate", "ビットレート", "บิตเรต", "Bitrate", "位元速率"));
    static const char *const k_rt_txts[4] = { "50M", "100M", "150M", "200M" };
    for (int i = 0; i < 4; ++i) {
        s_img.rate_btns[i] = make_matrix_btn(r_rat, 96 + i * 123, 118, k_rt_txts[i],
                                             (2u << 8u) | (uint32_t)i, &s_img.rate_lbls[i]);
    }

    lv_obj_t *st_card = zvp_ui_make_panel(s_img.sub_hires, 16, 340, 608, 76, LV_OPA_COVER);
    lv_obj_set_style_bg_color(st_card, ZVP_COLOR_M1_CARD, 0);
    s_img.lbl_hr_status = zvp_ui_make_label(st_card, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_img.lbl_hr_status, 14, 10);
    lv_obj_set_width(s_img.lbl_hr_status, 580);
    lv_label_set_long_mode(s_img.lbl_hr_status, LV_LABEL_LONG_WRAP);
#endif /* ZVP_FEAT_HIRES */

    /* 3. 二级子页：安全快门 */
#if ZVP_FEAT_SAFETY_SHUTTER
    s_img.sub_safety = lv_obj_create(page);
    lv_obj_set_pos(s_img.sub_safety, 0, 0);
    lv_obj_set_size(s_img.sub_safety, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_img.sub_safety, 0, 0);
    lv_obj_set_style_border_width(s_img.sub_safety, 0, 0);
    lv_obj_set_style_pad_all(s_img.sub_safety, 0, 0);
    lv_obj_clear_flag(s_img.sub_safety, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_img.sub_safety, LV_OBJ_FLAG_HIDDEN);
    zvp_ui_safety_subpage_build(ui, s_img.sub_safety, imaging_exit_to_bento);
#endif

#if ZVP_ENABLE_RAW14_PATCH
    /* 4. 二级子页：RAW 位深 2×3 矩阵 */
    s_img.sub_raw = lv_obj_create(page);
    lv_obj_set_pos(s_img.sub_raw, 0, 0);
    lv_obj_set_size(s_img.sub_raw, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_img.sub_raw, 0, 0);
    lv_obj_set_style_border_width(s_img.sub_raw, 0, 0);
    lv_obj_set_style_pad_all(s_img.sub_raw, 0, 0);
    lv_obj_clear_flag(s_img.sub_raw, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_img.sub_raw, LV_OBJ_FLAG_HIDDEN);

    (void)zvp_ui_make_m1_subhead(s_img.sub_raw,
                                 ZVP_TR("RAW 位深", "RAW Bit Depth", "Độ sâu RAW", "RAWビット深度", "ความลึกบิต RAW", "Bit Depth RAW", "RAW 位深"),
                                 on_raw_back_clicked, NULL,
                                 &s_img.btn_raw_back, &s_img.lbl_raw_head_summary);

    s_img.btn_raw_enable = lv_button_create(s_img.sub_raw);
    lv_obj_set_pos(s_img.btn_raw_enable, 16, 60);
    lv_obj_set_size(s_img.btn_raw_enable, 299, 36);
    zvp_ui_style_m1_mini_btn(s_img.btn_raw_enable, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_img.btn_raw_enable, on_raw_master_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)1u);
    lv_obj_t *lbl_raw_en = zvp_ui_make_label(s_img.btn_raw_enable,
                                             ZVP_TR("启用", "Enable", "Bật", "有効", "เปิด", "Aktifkan", "啟用"),
                                             &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lbl_raw_en);

    s_img.btn_raw_disable = lv_button_create(s_img.sub_raw);
    lv_obj_set_pos(s_img.btn_raw_disable, 325, 60);
    lv_obj_set_size(s_img.btn_raw_disable, 299, 36);
    zvp_ui_style_m1_mini_btn(s_img.btn_raw_disable, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_img.btn_raw_disable, on_raw_master_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)0u);
    lv_obj_t *lbl_raw_dis = zvp_ui_make_label(s_img.btn_raw_disable,
                                              ZVP_TR("关闭 (原厂)", "OFF (Stock)", "Tắt (Gốc)", "切 (純正)", "ปิด (เดิม)", "OFF (Bawaan)", "關閉 (原廠)"),
                                              &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(lbl_raw_dis);

    lv_obj_t *raw_box = zvp_ui_make_panel(s_img.sub_raw, 16, 102, 608, 260, LV_OPA_COVER);
    lv_obj_set_style_bg_color(raw_box, ZVP_COLOR_M1_CARD, 0);

    lv_obj_t *sep_mech = zvp_ui_make_label(raw_box,
                                           ZVP_TR("机械快门", "Mechanical Shutter", "Màn trập cơ", "機械シャッター", "ชัตเตอร์กลไก", "Rana Mekanik", "機械快門"),
                                           &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(sep_mech, 10, 6);

    lv_obj_t *sep_sil = zvp_ui_make_label(raw_box,
                                          ZVP_TR("静音快门", "Silent Shutter", "Chụp tĩnh", "静音シャッター", "ชัตเตอร์เงียบ", "Rana Senyap", "靜音快門"),
                                          &zvp_font_zh18, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(sep_sil, 10, 134);

    static const char *const k_raw_row_txt[6] = {
        ZVP_TR("机械 · 单拍", "Mech · Single", "Cơ · 1 tấm", "機械 · 単写", "กลไก · ถ่ายเดี่ยว", "Mek · Tunggal", "機械 · 單拍"),
        ZVP_TR("机械 · 连拍", "Mech · Burst", "Cơ · Liên tấm", "機械 · 連写", "กลไก · ถ่ายต่อเนื่อง", "Mek · Burst", "機械 · 連拍"),
        ZVP_TR("机械 · 包围", "Mech · Bracket", "Cơ · Chụp chuỗi", "機械 · 露出ブラケット", "กลไก · บราเก็ต", "Mek · Bracket", "機械 · 包圍"),
        ZVP_TR("静音 · 单拍", "Silent · Single", "Tĩnh · 1 tấm", "静音 · 単写", "เงียบ · ถ่ายเดี่ยว", "Senyap · Tunggal", "靜音 · 單拍"),
        ZVP_TR("静音 · 连拍", "Silent · Burst", "Tĩnh · Liên tấm", "静音 · 連写", "เงียบ · ถ่ายต่อเนื่อง", "Senyap · Burst", "靜音 · 連拍"),
        ZVP_TR("静音 · 包围", "Silent · Bracket", "Tĩnh · Chụp chuỗi", "静音 · 露出ブラケット", "เงียบ · บราเก็ต", "Senyap · Bracket", "靜音 · 包圍"),
    };
    for (int i = 0; i < 6; ++i) {
        int32_t y = (i < 3) ? (26 + i * 34) : (154 + (i - 3) * 34);
        lv_obj_t *row = make_raw_row(raw_box, y, k_raw_row_txt[i]);
        s_img.raw_btns[i][0] = make_raw_btn(row, 170, ((uint32_t)i << 8u) | 0u, "12bit", &s_img.raw_lbls[i][0]);
        s_img.raw_btns[i][1] = make_raw_btn(row, 350, ((uint32_t)i << 8u) | 1u, "14bit", &s_img.raw_lbls[i][1]);
    }

    lv_obj_t *st_raw = zvp_ui_make_panel(s_img.sub_raw, 16, 368, 608, 52, LV_OPA_COVER);
    lv_obj_set_style_bg_color(st_raw, ZVP_COLOR_M1_CARD, 0);
    s_img.lbl_raw_status = zvp_ui_make_label(st_raw, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_img.lbl_raw_status, 14, 6);
    lv_obj_set_width(s_img.lbl_raw_status, 580);
    lv_label_set_long_mode(s_img.lbl_raw_status, LV_LABEL_LONG_WRAP);
#endif

#if ZVP_FEAT_CRAW
    /* 4. 二级子页：RAW 外录（电脑遥控 / SSD 录制置灰 + HD 30P / 4.9K 30 置灰） */
    s_img.sub_extrec = lv_obj_create(page);
    lv_obj_set_pos(s_img.sub_extrec, 0, 0);
    lv_obj_set_size(s_img.sub_extrec, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_img.sub_extrec, 0, 0);
    lv_obj_set_style_border_width(s_img.sub_extrec, 0, 0);
    lv_obj_set_style_pad_all(s_img.sub_extrec, 0, 0);
    lv_obj_clear_flag(s_img.sub_extrec, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_img.sub_extrec, LV_OBJ_FLAG_HIDDEN);

    (void)zvp_ui_make_m1_subhead(s_img.sub_extrec,
                                 ZVP_TR("RAW 外录", "RAW ExtRec", "Ghi RAW ngoài", "RAW外部収録", "บันทึก RAW ภายนอก", "Rekam RAW USB", "RAW 外錄"),
                                 on_er_back_clicked, NULL,
                                 &s_img.btn_er_back, &s_img.lbl_er_head_summary);

    lv_obj_t *er_box = zvp_ui_make_panel(s_img.sub_extrec, 16, 66, 608, 222, LV_OPA_COVER);
    lv_obj_set_style_bg_color(er_box, ZVP_COLOR_M1_CARD, 0);

    /* 行 1：录制方式（电脑遥控 可用 / SSD 录制 置灰禁用） */
    lv_obj_t *lbl_er_m = zvp_ui_make_label(er_box,
                                           ZVP_TR("录制方式", "Mode", "Chế độ", "方式", "โหมด", "Mode", "錄製方式"),
                                           &zvp_font_zh20, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(lbl_er_m, 16, 22);

    s_img.btn_er_pc = lv_button_create(er_box);
    lv_obj_set_pos(s_img.btn_er_pc, 132, 14);
    lv_obj_set_size(s_img.btn_er_pc, 224, 44);
    zvp_ui_style_m1_mini_btn(s_img.btn_er_pc, ZVP_UI_TONE_AMBER);
    lv_obj_add_event_cb(s_img.btn_er_pc, on_er_target_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)0u);
    lv_obj_t *l_pc = zvp_ui_make_label(s_img.btn_er_pc,
                                       ZVP_TR("电脑遥控 (USB)", "PC Remote (USB)", "PC Remote (USB)", "PCリモート (USB)", "รีโมต PC (USB)", "PC Remote (USB)", "電腦遙控 (USB)"),
                                       &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(l_pc);

    s_img.btn_er_ssd = lv_button_create(er_box);
    lv_obj_set_pos(s_img.btn_er_ssd, 368, 14);
    lv_obj_set_size(s_img.btn_er_ssd, 224, 44);
    zvp_ui_style_m1_mini_btn(s_img.btn_er_ssd, ZVP_UI_TONE_NEUTRAL);
    lv_obj_set_style_bg_color(s_img.btn_er_ssd, ZVP_COLOR_M1_CANVAS, 0);
    lv_obj_set_style_border_color(s_img.btn_er_ssd, ZVP_COLOR_M1_DIVIDER, 0);
    lv_obj_add_state(s_img.btn_er_ssd, LV_STATE_DISABLED);
    lv_obj_clear_flag(s_img.btn_er_ssd, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l_ssd = zvp_ui_make_label(s_img.btn_er_ssd,
                                        ZVP_TR("SSD 录制 (未打通)", "SSD (Soon)", "SSD (Chưa có)", "SSD (未対応)", "SSD (เร็วๆนี้)", "SSD (Segera)", "SSD 錄製 (未打通)"),
                                        &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
    lv_obj_center(l_ssd);

    /* 行 2：分辨率与帧率（HD 30P / 3:2 片门 30P / 3:2 片门 24P） */
    lv_obj_t *lbl_er_r = zvp_ui_make_label(er_box,
                                           ZVP_TR("规格档位", "Format", "Định dạng", "解像度", "ความละเอียด", "Format", "規格檔位"),
                                           &zvp_font_zh20, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(lbl_er_r, 16, 74);

    s_img.btn_er_hd30 = lv_button_create(er_box);
    lv_obj_set_pos(s_img.btn_er_hd30, 132, 66);
    lv_obj_set_size(s_img.btn_er_hd30, 148, 44);
    zvp_ui_style_m1_mini_btn(s_img.btn_er_hd30, ZVP_UI_TONE_AMBER);
    lv_obj_add_event_cb(s_img.btn_er_hd30, on_er_res_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)0u);
    lv_obj_t *l_hd = zvp_ui_make_label(s_img.btn_er_hd30,
                                       ZVP_TR("HD 30P", "HD 30P", "HD 30P", "HD 30P", "HD 30P", "HD 30P", "HD 30P"),
                                       &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(l_hd);

    s_img.btn_er_og30 = lv_button_create(er_box);
    lv_obj_set_pos(s_img.btn_er_og30, 288, 66);
    lv_obj_set_size(s_img.btn_er_og30, 148, 44);
    zvp_ui_style_m1_mini_btn(s_img.btn_er_og30, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_img.btn_er_og30, on_er_res_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)1u);
    lv_obj_t *l_og30 = zvp_ui_make_label(s_img.btn_er_og30,
                                         ZVP_TR("3:2 30P", "3:2 30P", "3:2 30P", "3:2 30P", "3:2 30P", "3:2 30P", "3:2 30P"),
                                         &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(l_og30);

    s_img.btn_er_og24 = lv_button_create(er_box);
    lv_obj_set_pos(s_img.btn_er_og24, 444, 66);
    lv_obj_set_size(s_img.btn_er_og24, 148, 44);
    zvp_ui_style_m1_mini_btn(s_img.btn_er_og24, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_img.btn_er_og24, on_er_res_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)2u);
    lv_obj_t *l_og24 = zvp_ui_make_label(s_img.btn_er_og24,
                                         ZVP_TR("3:2 24P", "3:2 24P", "3:2 24P", "3:2 24P", "3:2 24P", "3:2 24P", "3:2 24P"),
                                         &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(l_og24);

    /* 行 3：编码位深（HD 30P 与 3:2 均支持 cRAW 与无压真 12-bit） */
    lv_obj_t *lbl_er_f = zvp_ui_make_label(er_box,
                                           ZVP_TR("编码位深", "Encoding", "Mã hóa", "記録形式", "รูปแบบ", "Encoding", "編碼位深"),
                                           &zvp_font_zh20, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(lbl_er_f, 16, 126);

    s_img.btn_er_craw = lv_button_create(er_box);
    lv_obj_set_pos(s_img.btn_er_craw, 132, 118);
    lv_obj_set_size(s_img.btn_er_craw, 224, 44);
    zvp_ui_style_m1_mini_btn(s_img.btn_er_craw, ZVP_UI_TONE_AMBER);
    lv_obj_add_event_cb(s_img.btn_er_craw, on_er_uncomp_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)0u);
    lv_obj_t *l_craw = zvp_ui_make_label(s_img.btn_er_craw,
                                         ZVP_TR("cRAW", "cRAW", "cRAW", "cRAW", "cRAW", "cRAW", "cRAW"),
                                         &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(l_craw);

    s_img.btn_er_uncomp = lv_button_create(er_box);
    lv_obj_set_pos(s_img.btn_er_uncomp, 368, 118);
    lv_obj_set_size(s_img.btn_er_uncomp, 224, 44);
    zvp_ui_style_m1_mini_btn(s_img.btn_er_uncomp, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_img.btn_er_uncomp, on_er_uncomp_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)1u);
    lv_obj_t *l_unc = zvp_ui_make_label(s_img.btn_er_uncomp,
                                        ZVP_TR("RAW", "RAW", "RAW", "RAW", "RAW", "RAW", "RAW"),
                                        &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(l_unc);

    /* 行 4：启停 USB 外录准备 */
    s_img.btn_er_toggle = lv_button_create(er_box);
    lv_obj_set_pos(s_img.btn_er_toggle, 16, 170);
    lv_obj_set_size(s_img.btn_er_toggle, 576, 40);
    zvp_ui_style_m1_mini_btn(s_img.btn_er_toggle, ZVP_UI_TONE_NEUTRAL);
    lv_obj_add_event_cb(s_img.btn_er_toggle, on_er_toggle_clicked, LV_EVENT_CLICKED, NULL);
    s_img.lbl_er_toggle = zvp_ui_make_label(s_img.btn_er_toggle,
                                            ZVP_TR("开启外录就绪 (仅 USB)", "Enable USB ExtRec", "Bật ghi USB", "USB外部収録を有効化", "เปิดบันทึก USB", "Aktifkan Rekam USB", "開啟外錄就緒 (僅 USB)"),
                                            &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(s_img.lbl_er_toggle);

    /* 状态提示面板 */
    lv_obj_t *er_st = zvp_ui_make_panel(s_img.sub_extrec, 16, 298, 608, 126, LV_OPA_COVER);
    lv_obj_set_style_bg_color(er_st, ZVP_COLOR_M1_CARD, 0);
    s_img.lbl_er_status = zvp_ui_make_label(er_st, "", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB);
    lv_obj_set_pos(s_img.lbl_er_status, 16, 14);
    lv_obj_set_width(s_img.lbl_er_status, 576);
    lv_label_set_long_mode(s_img.lbl_er_status, LV_LABEL_LONG_WRAP);
#endif

#if ZVP_FEAT_BEAUTY_PROBE
    /* 5. 二级子页：人像美颜 */
    s_img.sub_beauty = lv_obj_create(page);
    lv_obj_set_pos(s_img.sub_beauty, 0, 0);
    lv_obj_set_size(s_img.sub_beauty, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_img.sub_beauty, 0, 0);
    lv_obj_set_style_border_width(s_img.sub_beauty, 0, 0);
    lv_obj_set_style_pad_all(s_img.sub_beauty, 0, 0);
    lv_obj_clear_flag(s_img.sub_beauty, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_img.sub_beauty, LV_OBJ_FLAG_HIDDEN);
    zvp_ui_beauty_subpage_build(ui, s_img.sub_beauty, imaging_exit_to_bento);
#endif
}

static void imaging_build_layers(zvp_ui_t *ui, lv_obj_t *scr)
{
#if ZVP_FEAT_SAFETY_SHUTTER
    zvp_ui_safety_toast_build(ui, scr);
#else
    (void)ui;
    (void)scr;
#endif
}

#if ZVP_FEAT_HIRES
static void style_matrix_opt(lv_obj_t *btn, lv_obj_t *lbl, bool supported, bool selected)
{
    if (!btn || !lbl) return;
    if (!supported) {
        lv_obj_set_style_bg_color(btn, ZVP_COLOR_M1_CANVAS, 0);
        lv_obj_set_style_border_color(btn, ZVP_COLOR_M1_DIVIDER, 0);
        lv_obj_set_style_text_color(lbl, ZVP_COLOR_TEXT_DIS, 0);
    } else if (selected) {
        zvp_ui_set_mini_btn_tone(btn, ZVP_UI_TONE_AMBER);
    } else {
        zvp_ui_set_mini_btn_tone(btn, ZVP_UI_TONE_NEUTRAL);
    }
}
#endif

static void imaging_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    if (!rt || !s_img.bento_box) return;
    (void)ui;

#if ZVP_FEAT_HIRES
    uint8_t cur_res = 0u, cur_depth = 0u, cur_fmt = 0u, cur_rate = 2u;
    bool hires_on = hires_unpack_mode(rt->hires.mode, &cur_res, &cur_depth, &cur_fmt, &cur_rate);
    bool bin_on = hires_binning_active(rt);
    bool is_off = (rt->hires.mode == ZVP_HIRES_MODE_OFF) && !bin_on;

    static const char *const k_d_txt[2] = { "10bit", "8bit" };
    static const char *const k_f_txt[2] = { "4:2:2", "4:2:0" };
    static const char *const k_r_txt[4] = { "50M", "100M", "150M", "200M" };

    /* 1. 刷新 Bento 首页摘要 */
    char hr_sum[96];
    if (is_off) {
        snprintf(hr_sum, sizeof(hr_sum), "%s", ZVP_TR("原厂 4K / 1080p 直出", "Stock 4K / 1080p", "4K / 1080p gốc", "純正 4K / 1080p 出力", "เดิม 4K / 1080p", "4K / 1080p Bawaan", "原廠 4K / 1080p 直出"));
    } else if (bin_on) {
        const char *fps_s = (rt->opengate.mode == ZVP_OPENGATE_MODE_BINNING_24P) ? "24p" : "30p";
        uint8_t bd = (hires_on && cur_res == 2u) ? cur_depth : 1u;
        uint8_t bf = (hires_on && cur_res == 2u) ? cur_fmt : 1u;
        uint8_t br = (hires_on && cur_res == 2u) ? cur_rate : 0u;
        snprintf(hr_sum, sizeof(hr_sum), "OpenGate 3:2 %s · %s %s %s",
                 fps_s, k_d_txt[bd & 1u], k_f_txt[bf & 1u], k_r_txt[br & 3u]);
    } else if (hires_on) {
        snprintf(hr_sum, sizeof(hr_sum), "%s · %s %s %s",
                 (cur_res == 1u) ? "4.9K -> 4K" : "4.9K -> 1080p",
                 k_d_txt[cur_depth & 1u], k_f_txt[cur_fmt & 1u], k_r_txt[cur_rate & 3u]);
    } else {
        snprintf(hr_sum, sizeof(hr_sum), "%s", rt->hires.status_msg);
    }
    if (!is_off) {
        s_img.last_hires_mode = rt->hires.mode;
        s_img.last_og_mode = rt->opengate.mode;
    }
    zvp_ui_set_label_if_changed(s_img.lbl_hires_desc, hr_sum);
    zvp_ui_set_m1_card_active(s_img.card_hires, !is_off);
    zvp_ui_set_mini_btn_tone(s_img.btn_hires_badge,
                             is_off ? ZVP_UI_TONE_NEUTRAL : ZVP_UI_TONE_AMBER);
    zvp_ui_set_label_if_changed(s_img.lbl_hires_badge,
                                is_off ? ZVP_TR("原厂", "Stock", "Gốc", "純正", "เดิม", "Bawaan", "原廠")
                                       : ZVP_TR("已启用", "Active", "Đang bật", "有効", "เปิด", "Aktif", "已啟用"));
#endif

#if ZVP_FEAT_SAFETY_SHUTTER
    char saf_sum[96];
    bool saf_act = false;
    zvp_ui_safety_format_summary(rt, saf_sum, sizeof(saf_sum), &saf_act);
    zvp_ui_set_label_if_changed(s_img.lbl_safety_desc, saf_sum);
    zvp_ui_set_m1_card_active(s_img.card_safety, saf_act);
    const int ui_lang = ZVP_TR(1, 0, 2, 3, 4, 5, 6);
    zvp_ui_set_mini_btn_tone(s_img.btn_safety_badge,
                             saf_act ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
    zvp_ui_set_label_if_changed(s_img.lbl_safety_badge,
                                zvp_safety_preset_label(rt->safety.preset, ui_lang));
    zvp_ui_safety_subpage_refresh(ui, rt);
#endif

#if ZVP_FEAT_BEAUTY_PROBE
    if (s_img.card_beauty) {
        char bt_sum[128];
        bool bt_ovr = false;
        zvp_ui_beauty_format_card_summary(bt_sum, sizeof(bt_sum), &bt_ovr);
        zvp_ui_set_label_if_changed(s_img.lbl_beauty_desc, bt_sum);
        zvp_ui_set_m1_card_active(s_img.card_beauty, bt_ovr);
        zvp_ui_set_m1_badge(s_img.badge_beauty, s_img.lbl_beauty_badge,
                            bt_ovr ? ZVP_TR("开启", "ON", "ON", "入", "เปิด", "ON", "開啟")
                                   : ZVP_TR("待命", "Idle", "Idle", "待機", "พร้อม", "Idle", "待命"),
                            bt_ovr ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
        if (s_img.submode == ZVP_IMG_SUB_BEAUTY) {
            zvp_ui_beauty_subpage_refresh(ui, rt);
        }
    }
#endif

#if ZVP_FEAT_VIDEO_META
    if (s_img.card_vmeta) {
        bool vm_on = rt->video_meta.enabled;
        zvp_ui_set_m1_card_active(s_img.card_vmeta, vm_on);
        zvp_ui_set_m1_badge(s_img.badge_vmeta, s_img.lbl_vmeta_badge,
                            vm_on ? ZVP_TR("开启", "ON", "Bật", "ON", "เปิด", "ON", "開啟")
                                  : ZVP_TR("关闭", "OFF", "Tắt", "OFF", "ปิด", "OFF", "關閉"),
                            vm_on ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
        char vm_sum[96];
        if (rt->video_meta.failed_count > 0u) {
            snprintf(vm_sum, sizeof(vm_sum),
                     ZVP_TR("已写 %u · 失败 %u",
                            "OK %u · Err %u",
                            "Ghi %u · lỗi %u",
                            "書込 %u · 失敗 %u",
                            "เขียน %u · พลาด %u", "OK %u · Gagal %u", "已寫 %u · 失敗 %u"),
                     (unsigned)rt->video_meta.written_count, (unsigned)rt->video_meta.failed_count);
        } else {
            snprintf(vm_sum, sizeof(vm_sum),
                     ZVP_TR("已写 %u · .JSON",
                            "OK %u · .JSON",
                            "Ghi %u · .JSON",
                            "書込 %u · .JSON",
                            "เขียน %u · .JSON", "OK %u · .JSON", "已寫 %u · .JSON"),
                     (unsigned)rt->video_meta.written_count);
        }
        zvp_ui_set_label_if_changed(s_img.lbl_vmeta_desc, vm_sum);
    }
#endif

#if ZVP_FEAT_FILTER_LOG
    if (s_img.card_flog) {
        bool fg_on = rt->flog.enabled;
        zvp_ui_set_m1_card_active(s_img.card_flog, fg_on);
        zvp_ui_set_m1_badge(s_img.badge_flog, s_img.lbl_flog_badge,
                            fg_on ? ZVP_TR("开启", "ON", "Bật", "ON", "เปิด", "ON", "開啟")
                                  : ZVP_TR("关闭", "OFF", "Tắt", "OFF", "ปิด", "OFF", "關閉"),
                            fg_on ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
        char fg_sum[128];
        if (!fg_on) {
            snprintf(fg_sum, sizeof(fg_sum), "%s",
                     ZVP_TR("暂停记录", "Paused", "Đã tắt", "停止中", "หยุดอยู่", "Dijeda", "暫停記錄"));
        } else if (rt->flog.recorded_count > 0u) {
            snprintf(fg_sum, sizeof(fg_sum),
                     ZVP_TR("已记 %u · %s",
                            "Log %u · %s",
                            "Ghi %u · %s",
                            "記録 %u · %s",
                            "บันทึก %u · %s", "Catat %u · %s", "已記 %u · %s"),
                     (unsigned)rt->flog.recorded_count,
                     rt->flog.last_look[0] ? rt->flog.last_look : "-");
        } else if (rt->flog.failed_count > 0u) {
            snprintf(fg_sum, sizeof(fg_sum),
                     ZVP_TR("写卡失败 %u", "SD err %u", "Lỗi thẻ %u", "SD失敗 %u", "SD พลาด %u", "Err SD %u", "寫卡失敗 %u"),
                     (unsigned)rt->flog.failed_count);
        } else {
            snprintf(fg_sum, sizeof(fg_sum), "%s",
                     ZVP_TR("写 LOGS/FLOG.CSV",
                            "LOGS/FLOG.CSV",
                            "LOGS/FLOG.CSV",
                            "LOGS/FLOG.CSV",
                            "LOGS/FLOG.CSV", "LOGS/FLOG.CSV", "寫 LOGS/FLOG.CSV"));
        }
        zvp_ui_set_label_if_changed(s_img.lbl_flog_desc, fg_sum);
    }
#endif

#if ZVP_ENABLE_RAW14_PATCH
    bool raw_on = (rt->raw14.enabled != 0u) && zvp_raw14_patch_is_applied();
    char raw_sum[96];
    char raw_card_sum[64];
    raw14_format_summary(&rt->raw14, raw_sum, sizeof(raw_sum));
    raw14_format_card_summary(&rt->raw14, raw_card_sum, sizeof(raw_card_sum));
    if (s_img.card_raw) {
        zvp_ui_set_label_if_changed(s_img.lbl_raw_desc,
                                    raw_on ? raw_card_sum
                                           : ZVP_TR("原厂关闭\n机单14 / 其余12",
                                                    "Stock OFF\nMech1 14 / Rest 12",
                                                    "Tắt gốc\nCơ1 14 / Còn 12",
                                                    "純正 (切)\n単14 / 他12",
                                                    "เดิม (ปิด)\nเดี่ยว14 / อื่น12", "Bawaan OFF\nMek1 14 / Lain 12", "原廠關閉\n機單14 / 其餘12"));
        zvp_ui_set_m1_card_active(s_img.card_raw, raw_on);
        zvp_ui_set_mini_btn_tone(s_img.btn_raw_badge,
                                 raw_on ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
        zvp_ui_set_label_if_changed(s_img.lbl_raw_badge,
                                    raw_on ? ZVP_TR("已启用", "ON", "Bật", "有効", "เปิด", "ON", "已啟用")
                                           : ZVP_TR("已关闭", "OFF", "Tắt", "切", "ปิด", "OFF", "已關閉"));
    }
    if (s_img.sub_raw) {
        zvp_ui_set_label_if_changed(s_img.lbl_raw_head_summary,
                                    raw_on ? raw_sum
                                           : ZVP_TR("原厂关闭", "Stock OFF", "Tắt gốc", "純正 (切)", "เดิม (ปิด)", "Bawaan OFF", "原廠關閉"));
        zvp_ui_set_mini_btn_tone(s_img.btn_raw_enable,
                                 raw_on ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
        zvp_ui_set_mini_btn_tone(s_img.btn_raw_disable,
                                 !raw_on ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
        for (uint8_t r = 0u; r < 6u; ++r) {
            uint8_t bit = raw14_bit_ro(&rt->raw14, r);
            for (uint8_t c = 0u; c < 2u; ++c) {
                lv_obj_t *btn = s_img.raw_btns[r][c];
                lv_obj_t *lbl = s_img.raw_lbls[r][c];
                bool silent_14_blocked = (r >= 3u && c == 1u);
                if (!raw_on || silent_14_blocked) {
                    lv_obj_set_style_bg_color(btn, ZVP_COLOR_M1_CANVAS, 0);
                    lv_obj_set_style_border_color(btn, ZVP_COLOR_M1_DIVIDER, 0);
                    lv_obj_set_style_text_color(lbl, ZVP_COLOR_TEXT_DIS, 0);
                } else {
                    zvp_ui_set_mini_btn_tone(btn,
                                             (bit == c) ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
                }
            }
        }
        zvp_ui_set_label_if_changed(s_img.lbl_raw_status,
                                    raw_on
                                        ? ZVP_TR("连拍与包围共用硬件路径 · 静音快门固定 12bit · 重启恢复原厂",
                                                 "Burst & bracket share one path · Silent fixed 12bit · Reboot restores stock",
                                                 "Liên tấm và bracket dùng chung · Chụp tĩnh cố định 12bit · Khởi động lại về gốc",
                                                 "連写/ブラケットは共通経路 · 静音は12bit固定 · 再起動で純正に戻ります",
                                                 "ถ่ายต่อเนื่องและบราเก็ตใช้พาธร่วม · ชัตเตอร์เงียบล็อก 12bit · รีสตาร์ทกลับค่าเดิม", "Burst & bracket satu jalur · Senyap 12bit · Reboot kembali bawaan", "連拍與包圍共用硬體路徑 · 靜音快門固定 12bit · 重啟恢復原廠")
                                        : ZVP_TR("已关闭 · 已恢复原厂 RAW 位深 (机械单拍 14bit / 其余 12bit)",
                                                 "OFF · Restored stock RAW bit depth (Mech Single 14bit / others 12bit)",
                                                 "Đã tắt · Khôi phục độ sâu RAW gốc (Cơ 1 tấm 14bit / còn lại 12bit)",
                                                 "切 · 純正 RAW ビット深度へ復元済 (機械単写 14bit / その他 12bit)",
                                                 "ปิด · คืนค่า RAW เดิมแล้ว (กลไกเดี่ยว 14bit / อื่นๆ 12bit)", "OFF · RAW kembali bawaan (Mek Tunggal 14bit / lain 12bit)", "已關閉 · 已恢復原廠 RAW 位深 (機械單拍 14bit / 其餘 12bit)"));
    }
#endif

#if ZVP_ENABLE_AWB_PATCH
    if (s_img.card_awb) {
        uint8_t alv = (rt->awb_opt_enabled && zvp_awb_patch_is_applied())
                          ? zvp_awb_patch_get_level() : 0u;
        bool awb_on = (alv > 0u);
        const char *ab_txt = ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด", "OFF", "已關閉");
        const char *ad_txt = ZVP_TR("原厂 · 氛围 -24 / 白色 +88",
                                    "Stock · Amb -24 / White +88",
                                    "Gốc · Ấm -24 / Trắng +88",
                                    "純正 · 雰囲気 -24 / 白 +88",
                                    "เดิม · บรรยากาศ -24 / ขาว +88", "Bawaan · Amb -24 / White +88", "原廠 · 氛圍 -24 / 白色 +88");
        if (alv == ZVP_AWB_LEVEL_SOFT) {
            ab_txt = ZVP_TR("柔和", "Soft", "Nhẹ", "弱", "อ่อน", "Lembut", "柔和");
            ad_txt = ZVP_TR("标准 +12 · 氛围 -12 / 白 +91",
                            "Std +12 · Amb -12 / W +91",
                            "Chuẩn +12 · Ấm -12 / W +91",
                            "標準 +12 · 雰囲気 -12 / 白 +91",
                            "Std +12 · บรรยากาศ -12 / W +91", "Std +12 · Amb -12 / W +91", "標準 +12 · 氛圍 -12 / 白 +91");
        } else if (alv == ZVP_AWB_LEVEL_BALANCED) {
            ab_txt = ZVP_TR("均衡", "Balanced", "Cân bằng", "標準", "สมดุล", "Seimbang", "均衡");
            ad_txt = ZVP_TR("标准 +24 · 氛围 -6 / 白 +94",
                            "Std +24 · Amb -6 / W +94",
                            "Chuẩn +24 · Ấm -6 / W +94",
                            "標準 +24 · 雰囲気 -6 / 白 +94",
                            "Std +24 · บรรยากาศ -6 / W +94", "Std +24 · Amb -6 / W +94", "標準 +24 · 氛圍 -6 / 白 +94");
        } else if (alv == ZVP_AWB_LEVEL_STRONG) {
            ab_txt = ZVP_TR("强力", "Strong", "Mạnh", "強", "แรง", "Kuat", "強力");
            ad_txt = ZVP_TR("标准 +38 · 氛围 -1 / 白 +97",
                            "Std +38 · Amb -1 / W +97",
                            "Chuẩn +38 · Ấm -1 / W +97",
                            "標準 +38 · 雰囲気 -1 / 白 +97",
                            "Std +38 · บรรยากาศ -1 / W +97", "Std +38 · Amb -1 / W +97", "標準 +38 · 氛圍 -1 / 白 +97");
        } else if (alv == ZVP_AWB_LEVEL_FLASH) {
            ab_txt = ZVP_TR("闪光", "Flash", "Flash", "フラッシュ", "แฟลช", "Flash", "閃光");
            ad_txt = ZVP_TR("标准 +6 · 氛围 -16 / 白 +89",
                            "Std +6 · Amb -16 / W +89",
                            "Chuẩn +6 · Ấm -16 / W +89",
                            "標準 +6 · 雰囲気 -16 / 白 +89",
                            "Std +6 · บรรยากาศ -16 / W +89", "Std +6 · Amb -16 / W +89", "標準 +6 · 氛圍 -16 / 白 +89");
        } else if (alv == ZVP_AWB_LEVEL_PORTRAIT) {
            ab_txt = ZVP_TR("暖肤", "Portrait", "Chân dung", "人物", "บุคคล", "Potret", "暖膚");
            ad_txt = ZVP_TR("标准 -6 · 氛围 -20 / 白 +88",
                            "Std -6 · Amb -20 / W +88",
                            "Chuẩn -6 · Ấm -20 / W +88",
                            "標準 -6 · 雰囲気 -20 / 白 +88",
                            "Std -6 · บรรยากาศ -20 / W +88", "Std -6 · Amb -20 / W +88", "標準 -6 · 氛圍 -20 / 白 +88");
        }
        zvp_ui_set_m1_card_active(s_img.card_awb, awb_on);
        zvp_ui_set_m1_badge(s_img.badge_awb, s_img.lbl_awb_badge,
                            ab_txt,
                            awb_on ? ((alv == ZVP_AWB_LEVEL_SOFT || alv == ZVP_AWB_LEVEL_FLASH || alv == ZVP_AWB_LEVEL_PORTRAIT)
                                          ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_GREEN)
                                   : ZVP_UI_TONE_NEUTRAL);
        zvp_ui_set_label_if_changed(s_img.lbl_awb_desc, ad_txt);
    }
#endif

#if ZVP_FEAT_REC_LOCK
    if (s_img.card_reclock) {
        zvp_rec_lock_mode_t m = rt->rec_lock.mode;
        bool rl_on = (m != ZVP_REC_LOCK_OFF);
        const char *badge_txt = ZVP_TR("关闭", "OFF", "Tắt", "切", "ปิด", "OFF", "關閉");
        const char *desc_txt  = ZVP_TR("录影不自动锁定", "No auto lock", "Không khóa tự động", "録画時自動ロックなし", "ไม่ล็อกอัตโนมัติ", "Tanpa kunci otomatis", "錄影不自動鎖定");
        if (m == ZVP_REC_LOCK_AWB) {
            badge_txt = "AWB";
            desc_txt  = ZVP_TR("录影锁自动白平衡", "Lock AWB while rec", "Khóa AWB khi quay", "録画中AWB固定", "ล็อก AWB ขณะอัด", "Kunci AWB saat rekam", "錄影鎖自動白平衡");
        } else if (m == ZVP_REC_LOCK_AE) {
            badge_txt = "AE";
            desc_txt  = ZVP_TR("录影锁自动曝光", "Lock AE while rec", "Khóa AE khi quay", "録画中AE固定", "ล็อก AE ขณะอัด", "Kunci AE saat rekam", "錄影鎖自動曝光");
        } else if (m == ZVP_REC_LOCK_BOTH) {
            badge_txt = "AWB+AE";
            desc_txt  = ZVP_TR("录影同步锁 AWB/AE", "Lock AWB & AE", "Khóa AWB & AE", "録画中AWB/AE固定", "ล็อก AWB และ AE", "Kunci AWB & AE", "錄影同步鎖 AWB/AE");
        }
        zvp_ui_set_m1_card_active(s_img.card_reclock, rl_on);
        zvp_ui_set_m1_badge(s_img.badge_reclock, s_img.lbl_reclock_badge,
                            badge_txt,
                            rl_on ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
        zvp_ui_set_label_if_changed(s_img.lbl_reclock_desc, desc_txt);
    }
#endif

#if ZVP_FEAT_CRAW
    if (s_img.card_extrec) {
        bool er_on = (rt->craw.mode == ZVP_CRAW_LIRO_RAW_W0);
        bool er_rec = (rt->craw.shm_snap.rec_state != 0u);
        if (er_on) {
            if (rt->opengate.mode == ZVP_OPENGATE_MODE_BINNING_24P) {
                s_img.er_res = 2u;
            } else if (rt->opengate.mode == ZVP_OPENGATE_MODE_BINNING_30P ||
                       (rt->craw.shm_snap.flags & ZVP_CRAW_FLAG_W0_OPENGATE) != 0u) {
                s_img.er_res = 1u;
            } else {
                s_img.er_res = 0u;
            }
            s_img.er_uncomp = (rt->craw.shm_snap.flags & (1u << 18)) ? 1u : 0u;
        }
        uint32_t er_mode_reg = 0u;
        bool er_mode_ok = false;
        bool er_is_movie = true;
#if !defined(ZVP_HOST_TEST)
        if (rt->craw.ops.phys_read &&
            rt->craw.ops.phys_read(0xFC0A122Cu, &er_mode_reg, sizeof(er_mode_reg)) == 0) {
            er_mode_ok = true;
            er_is_movie = (er_mode_reg == 0x4BBu);
        }
#endif
        zvp_ui_set_m1_card_active(s_img.card_extrec, er_on);
        zvp_ui_set_m1_badge(s_img.btn_extrec_badge, s_img.lbl_extrec_badge,
                            er_rec ? ZVP_TR("录制中", "REC", "Đang ghi", "収録中", "กำลังอัด", "REC", "錄製中")
                                   : ((er_mode_ok && !er_is_movie)
                                          ? ZVP_TR("非视频档", "NotMovie", "Không quay", "非動画", "ไม่ใช่วิดีโอ", "BknVideo", "非影片檔")
                                          : (er_on ? ZVP_TR("就绪", "Ready", "Sẵn sàng", "待機", "พร้อม", "Siap", "就緒")
                                                   : ZVP_TR("关闭", "OFF", "Tắt", "切", "ปิด", "OFF", "關閉"))),
                            er_rec ? ZVP_UI_TONE_RED
                                   : ((er_mode_ok && !er_is_movie)
                                          ? ZVP_UI_TONE_AMBER
                                          : (er_on ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL)));
        const bool er_is_og = (s_img.er_res == 1u || s_img.er_res == 2u);
        const bool er_is_unc = (s_img.er_uncomp != 0u);
        const char *er_res_tag = (s_img.er_res == 2u) ? "3:2 24P"
                               : (s_img.er_res == 1u) ? "3:2 30P"
                                                      : "HD 30P";
        const char *er_dim_str = er_is_og ? "2016×1336" : "2016×1134";
        const char *er_fmt_str = er_is_unc ? "RAW" : "cRAW";
        const char *er_sync_str = (s_img.er_res == 2u) ? "XAVC S HD 24P" : "XAVC S HD 30P";
        zvp_ui_set_label_if_changed(s_img.lbl_extrec_desc,
                                    (er_mode_ok && !er_is_movie)
                                        ? ZVP_TR("请切到视频档",
                                                 "Switch to Movie",
                                                 "Chuyển sang quay phim",
                                                 "動画モードへ切替",
                                                 "สลับเป็นโหมดวิดีโอ",
                                                 "Pindah ke mode Video", "請切到影片檔")
                                        : (er_is_og
                                               ? (er_is_unc
                                                      ? ZVP_TR("电脑遥控 · 3:2 RAW", "PC · 3:2 RAW", "PC · 3:2 RAW", "PC · 3:2 RAW", "PC · 3:2 RAW", "PC · 3:2 RAW", "電腦遙控 · 3:2 RAW")
                                                      : ZVP_TR("电脑遥控 · 3:2 cRAW", "PC · 3:2 cRAW", "PC · 3:2 cRAW", "PC · 3:2 cRAW", "PC · 3:2 cRAW", "PC · 3:2 cRAW", "電腦遙控 · 3:2 cRAW"))
                                               : (er_is_unc
                                                      ? ZVP_TR("电脑遥控 · HD RAW", "PC · HD RAW", "PC · HD RAW", "PC · HD RAW", "PC · HD RAW", "PC · HD RAW", "電腦遙控 · HD RAW")
                                                      : ZVP_TR("电脑遥控 · HD cRAW", "PC · HD cRAW", "PC · HD cRAW", "PC · HD cRAW", "PC · HD cRAW", "PC · HD cRAW", "電腦遙控 · HD cRAW"))));
        if (s_img.sub_extrec) {
            char head_buf[56];
            if (er_mode_ok && !er_is_movie) {
                snprintf(head_buf, sizeof(head_buf), "%s",
                         ZVP_TR("非视频档!", "Not Movie!", "Không quay!", "非動画!", "ไม่ใช่วิดีโอ!", "Bkn Video!", "非影片檔!"));
            } else {
                snprintf(head_buf, sizeof(head_buf), "%s · %s", er_res_tag, er_fmt_str);
            }
            zvp_ui_set_label_if_changed(s_img.lbl_er_head_summary, head_buf);
            zvp_ui_set_mini_btn_tone(s_img.btn_er_pc, ZVP_UI_TONE_AMBER);
            zvp_ui_set_mini_btn_tone(s_img.btn_er_hd30, (s_img.er_res == 0u) ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
            zvp_ui_set_mini_btn_tone(s_img.btn_er_og30, (s_img.er_res == 1u) ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
            zvp_ui_set_mini_btn_tone(s_img.btn_er_og24, (s_img.er_res == 2u) ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
            zvp_ui_set_mini_btn_tone(s_img.btn_er_craw, !er_is_unc ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
            zvp_ui_set_mini_btn_tone(s_img.btn_er_uncomp, er_is_unc ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
            zvp_ui_set_mini_btn_tone(s_img.btn_er_toggle, er_on ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
            zvp_ui_set_label_if_changed(s_img.lbl_er_toggle,
                                        er_on ? ZVP_TR("关闭外录 (切回旁路)", "Disable USB ExtRec (Bypass)", "Tắt ghi USB", "USB外部収録を停止", "ปิดบันทึก USB", "Matikan Rekam USB", "關閉外錄 (切回旁路)")
                                              : ZVP_TR("开启外录就绪 (仅限 USB)", "Enable USB ExtRec (USB only)", "Bật ghi USB", "USB外部収録を有効化", "เปิดบันทึก USB", "Aktifkan Rekam USB", "開啟外錄就緒 (僅限 USB)"));
            char er_buf[360];
            if (er_mode_ok && !er_is_movie) {
                snprintf(er_buf, sizeof(er_buf),
                         ZVP_TR("⚠ 当前非视频档 (reg=0x%03x)，请拨到视频档\n"
                                "输出: %s %s (%u 槽)\n"
                                "安全限制: 仅限 USB 电脑遥控外录，禁用 SD 卡写入\n"
                                "状态: %s · 帧=%u · 丢=%u",
                                "! Not Movie mode (reg=0x%03x), switch to Movie\n"
                                "Output: %s %s (%u slots)\n"
                                "Safety: USB PC Remote ONLY (SD card disabled)\n"
                                "State: %s · frames=%u · drops=%u",
                                "! Khong phai che do quay (0x%03x)\n%s %s (%u o)\nUSB ONLY\n%s f=%u d=%u",
                                "! 非動画モード (0x%03x) 動画へ切替\n%s %s (%u)\nUSB専用\n%s f=%u d=%u",
                                "! ไม่ใช่โหมดวิดีโอ (0x%03x)\n%s %s (%u)\nUSB เท่านั้น\n%s f=%u d=%u",
                                "! Bukan mode Video (0x%03x)\n%s %s (%u slot)\nUSB saja\n%s f=%u d=%u", "⚠ 當前非影片檔 (reg=0x%03x)，請撥到影片檔\n"
                                "輸出: %s %s (%u 槽)\n"
                                "安全限制: 僅限 USB 電腦遙控外錄，禁用 SD 卡寫入\n"
                                "狀態: %s · 幀=%u · 丟=%u"),
                         (unsigned)er_mode_reg,
                         er_dim_str,
                         er_fmt_str,
                         (unsigned)rt->craw.total_slots,
                         er_rec ? "REC" : (er_on ? "READY" : "OFF"),
                         (unsigned)rt->craw.shm_snap.write_seq,
                         (unsigned)rt->craw.shm_snap.drop_seq);
            } else {
                snprintf(er_buf, sizeof(er_buf),
                         ZVP_TR("输出: %s %s (%u 槽)\n"
                                "原厂联动: %s (rc=%d · Mode10=%u)\n"
                                "安全限制: 仅限 USB 电脑遥控外录，禁用 SD 卡写入\n"
                                "状态: %s · 帧=%u · 丢=%u",
                                "Output: %s %s (%u slots)\n"
                                "Stock Sync: %s (rc=%d · Mode10=%u)\n"
                                "Safety: USB PC Remote ONLY (SD card disabled)\n"
                                "State: %s · frames=%u · drops=%u",
                                "Output: %s %s (%u o)\nSync: %s (rc=%d M10=%u)\nUSB ONLY (No SD)\n%s f=%u d=%u",
                                "出力: %s %s (%uスロット)\n連動: %s (rc=%d M10=%u)\nUSB専用 (SD書込禁止)\n%s f=%u d=%u",
                                "เอาต์พุต: %s %s (%u ช่อง)\nซิงค์: %s (rc=%d M10=%u)\nUSB เท่านั้น (ปิด SD)\n%s f=%u d=%u",
                                "Output: %s %s (%u slot)\nSync: %s (rc=%d M10=%u)\nUSB saja (Tanpa SD)\n%s f=%u d=%u", "輸出: %s %s (%u 槽)\n"
                                "原廠聯動: %s (rc=%d · Mode10=%u)\n"
                                "安全限制: 僅限 USB 電腦遙控外錄，禁用 SD 卡寫入\n"
                                "狀態: %s · 幀=%u · 丟=%u"),
                         er_dim_str,
                         er_fmt_str,
                         (unsigned)rt->craw.total_slots,
                         er_sync_str,
                         (int)s_img.er_sync_rc,
                         (unsigned)rt->opengate.mode,
                         er_rec ? "REC" : (er_on ? "READY" : "OFF"),
                         (unsigned)rt->craw.shm_snap.write_seq,
                         (unsigned)rt->craw.shm_snap.drop_seq);
            }
            zvp_ui_set_label_if_changed(s_img.lbl_er_status, er_buf);
        }
    }
#endif

#if ZVP_FEAT_HIRES
    /* 2. 刷新视频采样扁平矩阵子页 */
    if (s_img.sub_hires) {
        zvp_ui_set_label_if_changed(s_img.lbl_hr_head_summary, hr_sum);

        uint8_t act_cat = 0u;
        if (bin_on) act_cat = 3u;
        else if (hires_on && cur_res == 1u) act_cat = 2u;
        else if (hires_on && cur_res == 0u) act_cat = 1u;

        for (uint8_t i = 0u; i < 4u; ++i) {
            zvp_ui_set_mini_btn_tone(s_img.mode_btns[i],
                                     (act_cat == i) ? ZVP_UI_TONE_AMBER : ZVP_UI_TONE_NEUTRAL);
        }

        bool matrix_active = !is_off;
        uint8_t res = s_img.pick_res;
        style_matrix_opt(s_img.fps_btns[0], s_img.fps_lbls[0], matrix_active && (res == 2u), matrix_active && (res == 2u) && s_img.pick_fps == 0u);
        style_matrix_opt(s_img.fps_btns[1], s_img.fps_lbls[1], matrix_active && (res == 2u), matrix_active && (res == 2u) && s_img.pick_fps == 1u);

        style_matrix_opt(s_img.depth_btns[0], s_img.depth_lbls[0], matrix_active && hires_depth_supported(res, 0u), matrix_active && s_img.pick_depth == 0u);
        style_matrix_opt(s_img.depth_btns[1], s_img.depth_lbls[1], matrix_active && hires_depth_supported(res, 1u), matrix_active && s_img.pick_depth == 1u);

        style_matrix_opt(s_img.fmt_btns[0], s_img.fmt_lbls[0], matrix_active && hires_fmt_supported(res, 0u), matrix_active && s_img.pick_fmt == 0u);
        style_matrix_opt(s_img.fmt_btns[1], s_img.fmt_lbls[1], matrix_active && hires_fmt_supported(res, 1u), matrix_active && s_img.pick_fmt == 1u);

        for (uint8_t r = 0u; r < 4u; ++r) {
            style_matrix_opt(s_img.rate_btns[r], s_img.rate_lbls[r],
                             matrix_active && hires_rate_supported(res, r),
                             matrix_active && s_img.pick_rate == r);
        }

        if (s_img.status_override[0]) {
            zvp_ui_set_label_if_changed(s_img.lbl_hr_status, s_img.status_override);
            lv_obj_set_style_text_color(s_img.lbl_hr_status, ZVP_COLOR_FOCUS_AMBER, 0);
        } else {
            char st[192];
            if (is_off) {
                snprintf(st, sizeof(st), "%s",
                         ZVP_TR("当前为原厂默认规格。选择上方 4.9K 超采或 OpenGate 可解锁高规格选项。",
                                "Stock movie spec active. Select 4.9K or OpenGate above to customize.",
                                "Đang dùng cấu hình gốc.",
                                "現在は純正仕様です。上の4.9KまたはOpenGateで変更できます。",
                                "ใช้ค่าเดิมอยู่ เลือก 4.9K หรือ OpenGate ด้านบน", "Spek video bawaan aktif. Pilih 4.9K atau OpenGate di atas untuk atur.", "當前為原廠預設規格。選擇上方 4.9K 超採或 OpenGate 可解鎖高規格選項。"));
            } else {
                const char *pb = (s_img.pick_fmt == 1u)
                    ? ZVP_TR("支持机内回放", "In-cam playback OK", "Xem trên máy OK", "カメラ内再生可", "ดูในกล้องได้", "Putar di kamera OK", "支援機內重播")
                    : ZVP_TR("需导出电脑回放", "PC playback only", "Xem trên PC", "PC再生のみ", "ดูบน PC เท่านั้น", "Putar di PC saja", "需匯出電腦重播");
                const char *ms = "";
                if (rt->movie_sync_rc == -EBUSY) {
                    ms = ZVP_TR(" · [录影中]", " · [Rec locked]", " · [Đang quay]", " · [録画中]", " · [กำลังอัด]", " · [Terkunci rekam]", " · [錄影中]");
                } else if (rt->movie_sync_rc == -ENOTSUP) {
                    ms = ZVP_TR(" · [PAL 需手动切规格]", " · [PAL: set spec manually]", " · [PAL: chọn thủ công]", " · [PAL: 手動で仕様選択]", " · [PAL: ตั้งค่าเอง]", " · [PAL: atur spek manual]", " · [PAL 需手動切規格]");
                } else if (rt->movie_sync_rc == -ENOSYS) {
                    ms = ZVP_TR(" · [制式读取失败]", " · [TV sys read failed]", " · [Lỗi đọc hệ TV]", " · [方式読取失敗]", " · [อ่านระบบทีวีไม่สำเร็จ]", " · [Gagal baca sistem TV]", " · [制式讀取失敗]");
                }
                snprintf(st, sizeof(st), "%s · %s%s", hr_sum, pb, ms);
            }
            zvp_ui_set_label_if_changed(s_img.lbl_hr_status, st);
            lv_obj_set_style_text_color(s_img.lbl_hr_status,
                                        is_off ? ZVP_COLOR_TEXT_SUB : ZVP_COLOR_WHITE, 0);
        }
    }
#endif /* ZVP_FEAT_HIRES */
}

static void imaging_sync_overlay(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
#if ZVP_FEAT_SAFETY_SHUTTER
    if (rt && !rt->input.menu_visible && !rt->input.lut_drawer_open &&
        rt->safety_toast_until_ms != 0u) {
        zvp_ui_show_safety_toast(ui, rt);
    } else {
        zvp_ui_safety_toast_hide();
    }
#else
    (void)ui;
    (void)rt;
#endif
}

static lv_obj_t *imaging_initial_focus(void)
{
#if ZVP_FEAT_HIRES
    if (s_img.submode == ZVP_IMG_SUB_HIRES) {
        return s_img.mode_btns[0] ? s_img.mode_btns[0] : s_img.btn_hr_back;
    }
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    if (s_img.submode == ZVP_IMG_SUB_SAFETY) {
        return zvp_ui_safety_subpage_initial_focus();
    }
#endif
#if ZVP_FEAT_BEAUTY_PROBE
    if (s_img.submode == ZVP_IMG_SUB_BEAUTY) {
        return zvp_ui_beauty_subpage_initial_focus();
    }
#endif
#if ZVP_ENABLE_RAW14_PATCH
    if (s_img.submode == ZVP_IMG_SUB_RAW) {
        return s_img.btn_raw_enable ? s_img.btn_raw_enable : s_img.btn_raw_back;
    }
#endif
    return imaging_first_card();
}

#if ZVP_FEAT_HIRES
static bool hires_matrix_item_enabled(int row, int col, uint8_t res, bool matrix_active)
{
    if (row == 0) return true;
    if (!matrix_active) return false;
    if (row == 1) return (res == 2u) && (col < 2);
    if (row == 2) return (col < 2) && hires_depth_supported(res, (uint8_t)col);
    if (row == 3) return (col < 2) && hires_fmt_supported(res, (uint8_t)col);
    if (row == 4) return (col < 4) && hires_rate_supported(res, (uint8_t)col);
    return false;
}

static lv_obj_t *hires_matrix_btn_at(int row, int col)
{
    if (row == 0 && col >= 0 && col < 4) return s_img.mode_btns[col];
    if (row == 1 && col >= 0 && col < 2) return s_img.fps_btns[col];
    if (row == 2 && col >= 0 && col < 2) return s_img.depth_btns[col];
    if (row == 3 && col >= 0 && col < 2) return s_img.fmt_btns[col];
    if (row == 4 && col >= 0 && col < 4) return s_img.rate_btns[col];
    return NULL;
}

static bool hires_subpage_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    lv_obj_t *cur = ui->focused_obj;
    if (cur == s_img.btn_hr_back) {
        if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
            imaging_exit_to_bento(ui);
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_RIGHT)) {
            zvp_ui_set_focus_obj(ui, s_img.mode_btns[0]);
            return true;
        }
        return true;
    }

    int cur_r = -1, cur_c = 0;
    for (int c = 0; c < 4; ++c) {
        if (cur == s_img.mode_btns[c]) { cur_r = 0; cur_c = c; }
        if (cur == s_img.rate_btns[c]) { cur_r = 4; cur_c = c; }
    }
    for (int c = 0; c < 2; ++c) {
        if (cur == s_img.fps_btns[c])   { cur_r = 1; cur_c = c; }
        if (cur == s_img.depth_btns[c]) { cur_r = 2; cur_c = c; }
        if (cur == s_img.fmt_btns[c])   { cur_r = 3; cur_c = c; }
    }
    if (cur_r < 0) {
        cur_r = 0;
        cur_c = 0;
    }

    bool matrix_active = !((rt->hires.mode == ZVP_HIRES_MODE_OFF) && !hires_binning_active(rt));
    uint8_t res = s_img.pick_res;

    if (act_mask & ZVP_ACT_NAV_ENTER) {
        if (cur_r == 0) hires_pick_mode_cat(rt, (uint8_t)cur_c, "key_cat");
        else if (cur_r == 1) hires_pick_param(rt, 3u, (uint8_t)cur_c, "key_fps");
        else if (cur_r == 2) hires_pick_param(rt, 0u, (uint8_t)cur_c, "key_depth");
        else if (cur_r == 3) hires_pick_param(rt, 1u, (uint8_t)cur_c, "key_fmt");
        else if (cur_r == 4) hires_pick_param(rt, 2u, (uint8_t)cur_c, "key_rate");
        return true;
    }

    static const int k_row_cols[5] = { 4, 2, 2, 2, 4 };
    if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
        for (int c = cur_c - 1; c >= 0; --c) {
            if (hires_matrix_item_enabled(cur_r, c, res, matrix_active)) {
                zvp_ui_set_focus_obj(ui, hires_matrix_btn_at(cur_r, c));
                return true;
            }
        }
        if ((act_mask & ZVP_ACT_NAV_LEFT) && cur_r == 0 && cur_c == 0) {
            imaging_exit_to_bento(ui);
        } else {
            /* 回退上一有效行 */
            for (int r = cur_r - 1; r >= 0; --r) {
                for (int c = k_row_cols[r] - 1; c >= 0; --c) {
                    if (hires_matrix_item_enabled(r, c, res, matrix_active)) {
                        zvp_ui_set_focus_obj(ui, hires_matrix_btn_at(r, c));
                        return true;
                    }
                }
            }
            zvp_ui_set_focus_obj(ui, s_img.btn_hr_back);
        }
        return true;
    }

    if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
        for (int c = cur_c + 1; c < k_row_cols[cur_r]; ++c) {
            if (hires_matrix_item_enabled(cur_r, c, res, matrix_active)) {
                zvp_ui_set_focus_obj(ui, hires_matrix_btn_at(cur_r, c));
                return true;
            }
        }
        for (int r = cur_r + 1; r < 5; ++r) {
            for (int c = 0; c < k_row_cols[r]; ++c) {
                if (hires_matrix_item_enabled(r, c, res, matrix_active)) {
                    zvp_ui_set_focus_obj(ui, hires_matrix_btn_at(r, c));
                    return true;
                }
            }
        }
        return true;
    }

    if (act_mask & ZVP_ACT_NAV_UP) {
        for (int r = cur_r - 1; r >= 0; --r) {
            int try_c = (cur_c < k_row_cols[r]) ? cur_c : (k_row_cols[r] - 1);
            if (hires_matrix_item_enabled(r, try_c, res, matrix_active)) {
                zvp_ui_set_focus_obj(ui, hires_matrix_btn_at(r, try_c));
                return true;
            }
            for (int c = 0; c < k_row_cols[r]; ++c) {
                if (hires_matrix_item_enabled(r, c, res, matrix_active)) {
                    zvp_ui_set_focus_obj(ui, hires_matrix_btn_at(r, c));
                    return true;
                }
            }
        }
        zvp_ui_set_focus_obj(ui, s_img.btn_hr_back);
        return true;
    }

    if (act_mask & ZVP_ACT_NAV_DOWN) {
        for (int r = cur_r + 1; r < 5; ++r) {
            int try_c = (cur_c < k_row_cols[r]) ? cur_c : (k_row_cols[r] - 1);
            if (hires_matrix_item_enabled(r, try_c, res, matrix_active)) {
                zvp_ui_set_focus_obj(ui, hires_matrix_btn_at(r, try_c));
                return true;
            }
            for (int c = 0; c < k_row_cols[r]; ++c) {
                if (hires_matrix_item_enabled(r, c, res, matrix_active)) {
                    zvp_ui_set_focus_obj(ui, hires_matrix_btn_at(r, c));
                    return true;
                }
            }
        }
        return true;
    }
    return false;
}
#endif /* ZVP_FEAT_HIRES */

static bool imaging_handle_modal_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
#if ZVP_FEAT_HIRES
    if (s_img.submode == ZVP_IMG_SUB_HIRES) {
        return hires_subpage_on_key(ui, rt, act_mask);
    }
#endif
#if ZVP_FEAT_CRAW
    if (s_img.submode == ZVP_IMG_SUB_EXTREC) {
        return extrec_subpage_on_key(ui, rt, act_mask);
    }
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    if (s_img.submode == ZVP_IMG_SUB_SAFETY) {
        return zvp_ui_safety_subpage_on_key(ui, rt, act_mask);
    }
#endif
#if ZVP_FEAT_BEAUTY_PROBE
    if (s_img.submode == ZVP_IMG_SUB_BEAUTY) {
        if (act_mask & ZVP_ACT_CLOSE_MENU) {
            imaging_exit_to_bento(ui);
            return true;
        }
        return zvp_ui_beauty_subpage_on_key(ui, rt, act_mask);
    }
#endif
#if ZVP_ENABLE_RAW14_PATCH
    if (s_img.submode == ZVP_IMG_SUB_RAW) {
        return raw_subpage_on_key(ui, act_mask);
    }
#endif
    (void)ui;
    (void)rt;
    (void)act_mask;
    return false;
}

static bool imaging_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    lv_obj_t *cur = ui->focused_obj;
    int idx = -1;
    for (int i = 0; i < s_img.grid_cnt; ++i) {
        if (cur == s_img.grid_cards[i]) {
            idx = i;
            break;
        }
    }
    if (idx < 0) return false;

    int cols = (s_img.grid_cols > 0) ? s_img.grid_cols : 1;
    int main_cnt = s_img.main_cnt;
    int sw_cnt = s_img.grid_cnt - main_cnt;
    bool in_sw = (idx >= main_cnt);
    int row = in_sw ? -1 : (idx / cols);
    int col = in_sw ? (idx - main_cnt) : (idx % cols);

    if (act_mask & ZVP_ACT_NAV_UP) {
        if (in_sw) {
            if (main_cnt > 0) {
                int last_row_start = ((main_cnt - 1) / cols) * cols;
                int target = last_row_start + col;
                if (target >= main_cnt) target = main_cnt - 1;
                zvp_ui_set_focus_obj(ui, s_img.grid_cards[target]);
            } else {
                zvp_ui_shell_focus_active_tab(ui);
            }
        } else if (row > 0) {
            zvp_ui_set_focus_obj(ui, s_img.grid_cards[(row - 1) * cols + col]);
        } else {
            zvp_ui_shell_focus_active_tab(ui);
        }
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_DOWN) {
        if (!in_sw) {
            int next_row_start = (row + 1) * cols;
            if (next_row_start < main_cnt) {
                int next = next_row_start + col;
                if (next >= main_cnt) next = main_cnt - 1;
                zvp_ui_set_focus_obj(ui, s_img.grid_cards[next]);
            } else if (sw_cnt > 0) {
                int sw_col = (col < sw_cnt) ? col : (sw_cnt - 1);
                zvp_ui_set_focus_obj(ui, s_img.grid_cards[main_cnt + sw_col]);
            }
        }
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_LEFT) {
        if (col > 0) {
            zvp_ui_set_focus_obj(ui, s_img.grid_cards[idx - 1]);
        }
        return true;
    }
    if (act_mask & ZVP_ACT_DIAL_PREV) {
        if (idx > 0) {
            zvp_ui_set_focus_obj(ui, s_img.grid_cards[idx - 1]);
        } else {
            zvp_ui_shell_focus_active_tab(ui);
        }
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_RIGHT) {
        if (!in_sw) {
            if (col + 1 < cols && idx + 1 < main_cnt) {
                zvp_ui_set_focus_obj(ui, s_img.grid_cards[idx + 1]);
            }
        } else if (col + 1 < sw_cnt) {
            zvp_ui_set_focus_obj(ui, s_img.grid_cards[idx + 1]);
        }
        return true;
    }
    if (act_mask & ZVP_ACT_DIAL_NEXT) {
        if (idx + 1 < s_img.grid_cnt) {
            zvp_ui_set_focus_obj(ui, s_img.grid_cards[idx + 1]);
        }
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_ENTER) {
#if ZVP_FEAT_HIRES
        if (cur == s_img.card_hires) {
            imaging_enter_subpage(ui, ZVP_IMG_SUB_HIRES);
            return true;
        }
#endif
#if ZVP_FEAT_CRAW
        if (cur == s_img.card_extrec) {
            imaging_enter_subpage(ui, ZVP_IMG_SUB_EXTREC);
            return true;
        }
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
        if (cur == s_img.card_safety) {
            imaging_enter_subpage(ui, ZVP_IMG_SUB_SAFETY);
            return true;
        }
#endif
#if ZVP_FEAT_BEAUTY_PROBE
        if (cur == s_img.card_beauty) {
            imaging_enter_subpage(ui, ZVP_IMG_SUB_BEAUTY);
            return true;
        }
#endif
#if ZVP_FEAT_VIDEO_META
        if (cur == s_img.card_vmeta && rt) {
            bool on = zvp_video_meta_toggle(&rt->video_meta);
            zvp_logf("[vmeta] ok -> enabled=%d", on ? 1 : 0);
            zvp_ui_refresh(ui);
            return true;
        }
#endif
#if ZVP_FEAT_FILTER_LOG
        if (cur == s_img.card_flog && rt) {
            bool on = zvp_filter_log_toggle(&rt->flog);
            zvp_logf("[flog] ok -> enabled=%d", on ? 1 : 0);
            zvp_ui_refresh(ui);
            return true;
        }
#endif
#if ZVP_ENABLE_RAW14_PATCH
        if (cur == s_img.card_raw) {
            imaging_enter_subpage(ui, ZVP_IMG_SUB_RAW);
            return true;
        }
#endif
#if ZVP_ENABLE_AWB_PATCH
        if (cur == s_img.card_awb && rt) {
            awb_toggle_opt(rt, "key_ok");
            return true;
        }
#endif
#if ZVP_FEAT_REC_LOCK
        if (cur == s_img.card_reclock && rt) {
            reclock_cycle_ui(rt, "key_ok");
            return true;
        }
#endif
    }
    return true;
}

static void imaging_on_leave(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    (void)rt;
#if ZVP_FEAT_SAFETY_SHUTTER
    zvp_ui_safety_reset_state();
#endif
#if ZVP_FEAT_BEAUTY_PROBE
    zvp_ui_beauty_reset_state();
    zvp_beauty_probe_clear_overrides("page_leave");
#endif
    if (s_img.submode != ZVP_IMG_SUB_BENTO) {
        imaging_enter_subpage(ui, ZVP_IMG_SUB_BENTO);
    }
}

static void imaging_reset_state(void)
{
    s_img.submode = ZVP_IMG_SUB_BENTO;
#if ZVP_FEAT_HIRES
    s_img.status_override[0] = '\0';
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    zvp_ui_safety_reset_state();
#endif
#if ZVP_FEAT_BEAUTY_PROBE
    zvp_ui_beauty_reset_state();
#endif
}

const zvp_ui_page_ops_t g_zvp_ui_page_imaging = {
    .build             = imaging_build,
    .build_layers      = imaging_build_layers,
    .refresh           = imaging_refresh,
    .sync_overlay      = imaging_sync_overlay,
    .get_initial_focus = imaging_initial_focus,
    .on_key            = imaging_on_key,
    .handle_modal_key  = imaging_handle_modal_key,
    .on_leave          = imaging_on_leave,
    .reset_state       = imaging_reset_state,
};
