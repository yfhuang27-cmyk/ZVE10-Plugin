#include <string.h>
#include <errno.h>
#include "zvp_module.h"
#include "zvp_runtime.h"
#include <stdio.h>
#if ZVP_FEAT_PB_FOCUS
#include "zvp_pb_focus.h"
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
#if ZVP_NEED_IMG_CODEC
#include "zvp_double_exp.h"
#endif
#if ZVP_FEAT_BEAUTY_PROBE
#include "zvp_beauty_probe.h"
#include "zvp_portrait_beauty.h"
#endif
#if ZVP_FEAT_WIFI_SHELL || ZVP_FEAT_CRAW || ZVP_NEED_IMG_CODEC
#include "../src/hal/zvp_hal.h"
#endif

/* ============================================================================
 * 统一模块生命周期注册表 k_modules[] (zvp_module_t)
 * ========================================================================== */

/* 唤醒后额外等待原厂 VPH/viewUnified2 稳定的时间，错开原生调用与颜色写入 (#180/#192/#193) */
#define ZVP_WAKE_EXTRA_SETTLE_MS 1200u

#if ZVP_FEAT_LUT
static void process_lut_resume_and_watchdog(zvp_runtime_t *rt, uint64_t now)
{
    if (!rt->plugin_active || zvp_runtime_is_power_quiescing() ||
        !rt->boot_evaluated || !rt->lut.bundle_ready) {
        return;
    }
    /* 唤醒静默窗口内不触碰 /dev/mem 巡检、VTable/SHM 重装或 viewUnified2 预览刷新 (Issue #152) */
    if (rt->wake_quiet_until_ms != 0u && now < rt->wake_quiet_until_ms) {
        return;
    }

#if ZVP_FEAT_PALETTE
    bool pal_active = !zvp_palette_is_neutral(&rt->palette);
#else
    bool pal_active = false;
#endif
    bool lut_expected = (rt->lut.active_sel > 0u) || pal_active;
    if (!lut_expected) {
        rt->lut_resume_pending = false;
        rt->lut_resume_retry_left = 0u;
        rt->lut_boot_preview_left = 0u;
        rt->lut_boot_preview_next_ms = 0u;
        if (rt->lut.hook_installed &&
            (rt->last_lut_probe_ms == 0u || now < rt->last_lut_probe_ms ||
             (now - rt->last_lut_probe_ms) >= 500u)) {
            rt->last_lut_probe_ms = now;
            bool intact = true;
            (void)zvp_lut_probe_kernel_intact(&rt->lut, &intact);
        }
        return;
    }

    bool need_restore = rt->lut_resume_pending;
    if (!need_restore &&
        (rt->last_lut_probe_ms == 0u || now < rt->last_lut_probe_ms ||
         (now - rt->last_lut_probe_ms) >= 500u)) {
        rt->last_lut_probe_ms = now;
        bool intact = true;
        if (zvp_lut_probe_kernel_intact(&rt->lut, &intact) == 0 && !intact) {
            need_restore = true;
        }
    }

    if (need_restore) {
        if (rt->last_lut_restore_ms != 0u && now >= rt->last_lut_restore_ms &&
            (now - rt->last_lut_restore_ms) < 400u) {
            return;
        }
        rt->last_lut_restore_ms = now;
        bool was_resume_ev = rt->lut_resume_pending;
        if (was_resume_ev) {
            zvp_logf("[wake] lut restore begin hold=%d", rt->lut.preview_hold ? 1 : 0);
        }

        int rc = 0;
#if ZVP_FEAT_PALETTE
        if (pal_active) {
            if (rt->lut.active_sel > 0u && rt->lut.active_sel < rt->lut.num_slots &&
                rt->lut.grain[rt->lut.active_sel] > 0u) {
                rt->lut.applied_grain = 0xFFu;
            } else {
                rt->lut.applied_grain = 0u;
            }
            zvp_palette_mark_dirty(&rt->palette);
            /* 唤醒恢复禁止调用 viewUnified2 原生预览 (#193)，调色盘同样只写 SHM */
            rc = zvp_runtime_sync_palette_ex(now, true, !was_resume_ev);
        } else {
            rc = zvp_lut_force_refresh_ex(&rt->lut, !was_resume_ev);
        }
#else
        rc = zvp_lut_force_refresh_ex(&rt->lut, !was_resume_ev);
#endif

        bool kernel_ok = rt->lut.hook_installed && (rt->lut.last_apply_rc == 0);
        if (was_resume_ev) {
            zvp_logf("[wake] lut restore end rc=%d kernel_ok=%d preview=deferred",
                     rc, kernel_ok ? 1 : 0);
        }
        if (kernel_ok) {
            rt->lut_resume_pending = false;
            rt->lut_resume_retry_left = 0u;
            if (was_resume_ev) {
                zvp_logf("[lut] 唤醒自愈恢复 slot=%u (%s) pal=%d hook=%d preview=deferred",
                         (unsigned)rt->lut.active_sel,
                         rt->lut.look_names[rt->lut.active_sel],
                         pal_active ? 1 : 0,
                         rt->lut.hook_installed ? 1 : 0);
            } else {
                zvp_logf("[lut] 巡检自愈恢复 slot=%u (%s) pal=%d hook=%d preview=%d",
                         (unsigned)rt->lut.active_sel,
                         rt->lut.look_names[rt->lut.active_sel],
                         pal_active ? 1 : 0,
                         rt->lut.hook_installed ? 1 : 0,
                         rt->lut.last_preview.rc);
            }
        } else {
            static uint64_t s_last_lut_rst_err_ms = 0u;
            if (s_last_lut_rst_err_ms == 0u || now < s_last_lut_rst_err_ms ||
                (now - s_last_lut_rst_err_ms) >= 2000u) {
                s_last_lut_rst_err_ms = now;
                zvp_logf("[lut] %s恢复失败 slot=%u rc=%d apply=%d hook_rc=%d",
                         was_resume_ev ? "唤醒" : "巡检",
                         (unsigned)rt->lut.active_sel, rc,
                         rt->lut.last_apply_rc, rt->lut.last_hook_rc);
            }
            if (rt->lut_resume_retry_left > 0u) {
                rt->lut_resume_retry_left--;
                if (rt->lut_resume_retry_left == 0u) {
                    rt->lut_resume_pending = false;
                }
            } else {
                rt->lut_resume_pending = false;
            }
        }
        return;
    }

    /* #192/#193: 唤醒恢复绝不重试原生预览（get_stock/submit），viewUnified2 在唤醒后未就绪时
     * 反复调用不会成功，只会把 UI 线程拖死并导致黑屏。
     * 冷启动时 viewUnified2 约 15~20s 才就绪：仅对本次开机保留有界延迟重试，且遇到真实休眠
     * 唤醒立即清零，避免退化回唤醒重试风暴。 */
    if (rt->lut_boot_preview_left > 0u && !rt->lut.preview_hold) {
        if (rt->lut_boot_preview_next_ms == 0u) {
            rt->lut_boot_preview_next_ms = now + 1500u;
        } else if (now >= rt->lut_boot_preview_next_ms) {
            rt->last_lut_restore_ms = now;
            int prc = zvp_lut_refresh_preview_only(&rt->lut);
            zvp_logf("[lut] boot preview delayed retry rc=%d left=%u",
                     prc, (unsigned)rt->lut_boot_preview_left);
            if (prc == 0) {
                rt->lut_boot_preview_left = 0u;
                rt->lut_boot_preview_next_ms = 0u;
            } else {
                rt->lut_boot_preview_left--;
                rt->lut_boot_preview_next_ms =
                    (rt->lut_boot_preview_left > 0u) ? (now + 1500u) : 0u;
            }
        }
    }
}
#endif /* ZVP_FEAT_LUT */

#if ZVP_FEAT_HIRES
static int mod_hires_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_hires_platform_ops_t hops;
    zvp_bridge_init_hires_ops(&hops);
    zvp_hires_init(&rt->hires, &hops);
    return 0;
}

static int mod_hires_reset_factory(zvp_runtime_t *rt)
{
    int rc = zvp_hires_shutdown(&rt->hires);
    zvp_hires_uninstall_writer_hook(&rt->hires);
    return rc;
}

static void mod_hires_shutdown(zvp_runtime_t *rt)
{
    (void)zvp_hires_shutdown(&rt->hires);
    zvp_hires_uninstall_writer_hook(&rt->hires);
}

static bool mod_hires_tick(zvp_runtime_t *rt, uint64_t now_ms,
                           bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    if (!rt || !rt->plugin_active || !rt->boot_evaluated ||
        zvp_runtime_is_power_quiescing()) {
        return false;
    }
    if (rt->wake_quiet_until_ms != 0u &&
        now_ms < rt->wake_quiet_until_ms + ZVP_WAKE_EXTRA_SETTLE_MS) {
        return false;
    }
    bool active = (rt->hires.mode != ZVP_HIRES_MODE_OFF) ||
                  (rt->opengate.mode != ZVP_OPENGATE_MODE_OFF);
    if (!active) {
        return false;
    }
    static uint64_t s_last_guard_ms = 0u;
    if (s_last_guard_ms != 0u && now_ms >= s_last_guard_ms &&
        (now_ms - s_last_guard_ms) < 250u) {
        return false;
    }
    s_last_guard_ms = now_ms;

    int inc = zvp_bridge_movie_spec_incompatible((uint8_t)rt->hires.mode,
                                                 (uint8_t)rt->opengate.mode);
    if (inc <= 0) {
        return false;
    }
    /* 用户在机身原厂菜单手动改成 4K/不兼容档位：立即把 OpenGate/hires 硬件位点还原，
     * 保留用户刚选的原厂规格，避免 4K 管线套用 OpenGate 位点导致花屏/硬复位。 */
    int hrc = zvp_hires_set_mode(&rt->hires, ZVP_HIRES_MODE_OFF);
    int orc = zvp_opengate_set_mode(&rt->opengate, ZVP_OPENGATE_MODE_OFF);
    zvp_bridge_drop_movie_rec_snapshot();
    rt->hires_trial_armed = false;
    rt->hires_trial_armed_ms = 0u;
    rt->movie_sync_rc = 0;
    zvp_runtime_save_prefs();
    zvp_logf("[opengate] guard off: external movie spec changed (hr_rc=%d og_rc=%d) -> hires=0 og=0",
             hrc, orc);
    if (out_need_ui_refresh) *out_need_ui_refresh = true;
    if (out_need_overlay_sync) *out_need_overlay_sync = true;
    return false;
}

static const zvp_module_t k_mod_hires = {
    .name          = "hires",
    .init          = mod_hires_init,
    .tick          = mod_hires_tick,
    .reset_factory = mod_hires_reset_factory,
    .shutdown      = mod_hires_shutdown,
};

static int mod_opengate_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_opengate_platform_ops_t ogops;
    zvp_bridge_init_opengate_ops(&ogops);
    zvp_opengate_init(&rt->opengate, &ogops);
    return 0;
}

static int mod_opengate_reset_factory(zvp_runtime_t *rt)
{
    int rc = zvp_opengate_shutdown(&rt->opengate);
    zvp_opengate_uninstall_tkhd_hook(&rt->opengate);
    return rc;
}

static void mod_opengate_shutdown(zvp_runtime_t *rt)
{
    (void)zvp_opengate_shutdown(&rt->opengate);
    zvp_opengate_uninstall_tkhd_hook(&rt->opengate);
}

static const zvp_module_t k_mod_opengate = {
    .name          = "opengate",
    .init          = mod_opengate_init,
    .reset_factory = mod_opengate_reset_factory,
    .shutdown      = mod_opengate_shutdown,
};
#endif /* ZVP_FEAT_HIRES */

#if ZVP_FEAT_SAFETY_SHUTTER
static int mod_safety_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_safety_platform_ops_t sops;
    zvp_bridge_init_safety_ops(&sops);
    zvp_safety_init(&rt->safety, &sops);
    return 0;
}

static bool mod_safety_tick(zvp_runtime_t *rt, uint64_t now_ms,
                            bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    static uint32_t s_boot_lens_last_ms = 0u;
    static uint32_t s_boot_lens_tries = 0u;
    if (rt->safety.initialized && !rt->safety.has_electronic_lens &&
        s_boot_lens_tries < 4u && now_ms >= 15000u &&
        (s_boot_lens_last_ms == 0u || (now_ms - s_boot_lens_last_ms) >= 3000u)) {
        s_boot_lens_last_ms = (uint32_t)now_ms;
        s_boot_lens_tries++;
        (void)zvp_safety_poll_lens(&rt->safety);
    }
    if (rt->safety.initialized &&
        (rt->safety.preset == ZVP_SAFETY_PRESET_AUTO_LENS ||
         (rt->input.menu_visible && rt->ui.active_page == ZVP_PAGE_IMAGING))) {
        uint32_t safety_poll_ms = rt->input.menu_visible ? 250u : 500u;
        if (rt->last_safety_poll_ms == 0u || now_ms < rt->last_safety_poll_ms ||
            (now_ms - rt->last_safety_poll_ms) >= safety_poll_ms) {
            rt->last_safety_poll_ms = now_ms;
            if (zvp_safety_poll_lens(&rt->safety) && rt->ui.built &&
                rt->input.menu_visible && rt->ui.active_page == ZVP_PAGE_IMAGING) {
                if (out_need_ui_refresh) *out_need_ui_refresh = true;
            }
        }
    }
    if (rt->safety_toast_until_ms != 0u && now_ms >= rt->safety_toast_until_ms) {
        rt->safety_toast_until_ms = 0u;
        if (rt->ui.built) {
            zvp_ui_show_safety_toast(&rt->ui, rt);
            if (out_need_overlay_sync) *out_need_overlay_sync = true;
        }
    }
    return false;
}

static bool mod_safety_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    (void)now_ms;
    return rt->safety_toast_until_ms != 0u;
}

static int mod_safety_reset_factory(zvp_runtime_t *rt)
{
    zvp_safety_platform_ops_t saved_ops = rt->safety.ops;
    int rc = zvp_safety_shutdown(&rt->safety);
    zvp_safety_init(&rt->safety, &saved_ops);
    rt->safety_toast_until_ms = 0u;
    return rc;
}

static void mod_safety_shutdown(zvp_runtime_t *rt)
{
    (void)zvp_safety_shutdown(&rt->safety);
}

static const zvp_module_t k_mod_safety = {
    .name            = "safety",
    .init            = mod_safety_init,
    .tick            = mod_safety_tick,
    .needs_fast_tick = mod_safety_needs_fast_tick,
    .reset_factory   = mod_safety_reset_factory,
    .shutdown        = mod_safety_shutdown,
};
#endif

#if ZVP_FEAT_FOCUS_BRACKET
static int mod_fb_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_fb_platform_ops_t fbops;
    zvp_bridge_init_fb_ops(&fbops);
    zvp_fb_init(&rt->fb, &fbops);
    return 0;
}

static bool mod_fb_tick(zvp_runtime_t *rt, uint64_t now_ms,
                        bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    if (!rt->fb.initialized) {
        return false;
    }
    if (zvp_fb_is_running(&rt->fb)) {
        zvp_fb_state_t prev_st = rt->fb.state;
        uint16_t prev_done = rt->fb.shots_done;
        zvp_fb_tick(&rt->fb, now_ms);
        if ((rt->fb.state != prev_st || rt->fb.shots_done != prev_done) && rt->ui.built) {
            if (out_need_ui_refresh) *out_need_ui_refresh = true;
            if (out_need_overlay_sync) *out_need_overlay_sync = true;
        }
    } else if (rt->fb.preset_add_pending) {
        if (rt->last_fb_poll_ms == 0u || now_ms < rt->last_fb_poll_ms ||
            (now_ms - rt->last_fb_poll_ms) >= 60u) {
            rt->last_fb_poll_ms = now_ms;
            int pr = zvp_fb_preset_poll_pending(&rt->fb, now_ms);
            if (pr != 0 && rt->ui.built) {
                if (out_need_ui_refresh) *out_need_ui_refresh = true;
                if (out_need_overlay_sync) *out_need_overlay_sync = true;
            }
        }
    } else if (rt->input.menu_visible && rt->ui.active_page == ZVP_PAGE_TOOLS) {
        if (rt->last_fb_poll_ms == 0u || now_ms < rt->last_fb_poll_ms ||
            (now_ms - rt->last_fb_poll_ms) >= 350u) {
            rt->last_fb_poll_ms = now_ms;
            if (zvp_fb_poll_lens(&rt->fb, now_ms) && rt->ui.built) {
                if (out_need_ui_refresh) *out_need_ui_refresh = true;
            }
        }
    }
    return false;
}

static bool mod_fb_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    (void)now_ms;
    return zvp_fb_is_running(&rt->fb);
}

static void mod_fb_power_quiesce(zvp_runtime_t *rt)
{
    if (zvp_fb_is_running(&rt->fb)) {
        (void)zvp_fb_stop(&rt->fb, false, ZVP_FB_ERR_NONE);
    }
}

static int mod_fb_reset_factory(zvp_runtime_t *rt)
{
    zvp_fb_platform_ops_t saved_ops = rt->fb.ops;
    (void)zvp_fb_stop(&rt->fb, false, ZVP_FB_ERR_NONE);
    zvp_runtime_set_virtual_shutter(false, false);
    zvp_fb_init(&rt->fb, &saved_ops);
    return 0;
}

static const zvp_module_t k_mod_fb = {
    .name             = "focus_bracket",
    .init             = mod_fb_init,
    .tick             = mod_fb_tick,
    .needs_fast_tick  = mod_fb_needs_fast_tick,
    .on_power_quiesce = mod_fb_power_quiesce,
    .reset_factory    = mod_fb_reset_factory,
};
#endif

#if ZVP_FEAT_FILM_BRACKET
static int mod_fbrk_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_fbrk_platform_ops_t fops;
    zvp_bridge_init_fbracket_ops(&fops);
    zvp_fbrk_init(&rt->fbrk, &fops);
    return 0;
}

static bool mod_fbrk_tick(zvp_runtime_t *rt, uint64_t now_ms,
                          bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    if (!rt->fbrk.initialized) {
        return false;
    }
    /* 槽位总数随滤镜包变化：滤镜包就绪后按当前槽位数归一化已持久化的 A/B/C 选择
     * （bundle 未就绪前 num_slots 仅为占位值 1，此时不得裁剪用户配置） */
    if (rt->lut.bundle_ready && rt->lut.num_slots > 0u) {
        zvp_fbrk_config_t cfg = rt->fbrk.cfg;
        zvp_fbrk_sanitize_config(&cfg, rt->lut.num_slots);
        if (cfg.slot_a != rt->fbrk.cfg.slot_a ||
            cfg.slot_b != rt->fbrk.cfg.slot_b ||
            cfg.slot_c != rt->fbrk.cfg.slot_c) {
            zvp_fbrk_set_config(&rt->fbrk, &cfg);
        }
    }
    bool changed = zvp_fbrk_tick(&rt->fbrk, now_ms, rt->input.menu_visible);
    if (changed && rt->ui.built) {
        if (out_need_ui_refresh) *out_need_ui_refresh = true;
        if (out_need_overlay_sync) *out_need_overlay_sync = true;
    }
    return false;
}

static bool mod_fbrk_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    (void)now_ms;
    return zvp_fbrk_is_active(&rt->fbrk);
}

static void mod_fbrk_power_quiesce(zvp_runtime_t *rt)
{
    if (zvp_fbrk_is_active(&rt->fbrk)) {
        (void)zvp_fbrk_cancel(&rt->fbrk, ZVP_FBRK_ERR_NONE);
    }
}

static int mod_fbrk_reset_factory(zvp_runtime_t *rt)
{
    zvp_fbrk_platform_ops_t saved_ops = rt->fbrk.ops;
    (void)zvp_fbrk_cancel(&rt->fbrk, ZVP_FBRK_ERR_NONE);
    zvp_runtime_set_virtual_shutter(false, false);
    zvp_fbrk_init(&rt->fbrk, &saved_ops);
    return 0;
}

static void mod_fbrk_shutdown(zvp_runtime_t *rt)
{
    if (zvp_fbrk_is_active(&rt->fbrk)) {
        (void)zvp_fbrk_cancel(&rt->fbrk, ZVP_FBRK_ERR_NONE);
    }
}

static const zvp_module_t k_mod_fbrk = {
    .name             = "film_bracket",
    .init             = mod_fbrk_init,
    .tick             = mod_fbrk_tick,
    .needs_fast_tick  = mod_fbrk_needs_fast_tick,
    .on_power_quiesce = mod_fbrk_power_quiesce,
    .reset_factory    = mod_fbrk_reset_factory,
    .shutdown         = mod_fbrk_shutdown,
};
#endif

#if ZVP_FEAT_DOUBLE_EXP
static int mod_dexp_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_dexp_platform_ops_t dops;
    zvp_bridge_init_dexp_ops(&dops);
    zvp_dexp_init(&rt->dexp, &dops);
    return 0;
}

static bool mod_dexp_tick(zvp_runtime_t *rt, uint64_t now_ms,
                          bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    if (!rt->dexp.initialized) {
        return false;
    }
    bool changed = zvp_dexp_tick(&rt->dexp, now_ms);
    if (changed && rt->ui.built) {
        if (out_need_ui_refresh) *out_need_ui_refresh = true;
        if (out_need_overlay_sync) *out_need_overlay_sync = true;
    }
    return false;
}

static bool mod_dexp_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    return zvp_dexp_needs_fast_tick(&rt->dexp, now_ms);
}

static void mod_dexp_power_quiesce(zvp_runtime_t *rt)
{
    zvp_dexp_on_power_quiesce(&rt->dexp);
}

static int mod_dexp_reset_factory(zvp_runtime_t *rt)
{
    return zvp_dexp_reset_factory(&rt->dexp);
}

static void mod_dexp_shutdown(zvp_runtime_t *rt)
{
    zvp_dexp_shutdown(&rt->dexp);
}

static const zvp_module_t k_mod_dexp = {
    .name             = "double_exp",
    .init             = mod_dexp_init,
    .tick             = mod_dexp_tick,
    .needs_fast_tick  = mod_dexp_needs_fast_tick,
    .on_power_quiesce = mod_dexp_power_quiesce,
    .reset_factory    = mod_dexp_reset_factory,
    .shutdown         = mod_dexp_shutdown,
};
#endif

#if ZVP_FEAT_VIDEO_META
static int mod_video_meta_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    return zvp_video_meta_init(&rt->video_meta);
}

static bool mod_video_meta_tick(zvp_runtime_t *rt, uint64_t now_ms,
                                bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_overlay_sync;
    char toast[96];
    toast[0] = '\0';
    bool wrote = zvp_video_meta_tick(&rt->video_meta, now_ms, toast, sizeof(toast));
    if (wrote && out_need_ui_refresh) {
        *out_need_ui_refresh = true;
    }
    return false;
}

static void mod_video_meta_shutdown(zvp_runtime_t *rt)
{
    zvp_video_meta_shutdown(&rt->video_meta);
}

static const zvp_module_t k_mod_video_meta = {
    .name             = "video_meta",
    .init             = mod_video_meta_init,
    .tick             = mod_video_meta_tick,
    .shutdown         = mod_video_meta_shutdown,
};
#endif

#if ZVP_FEAT_LIVE_PHOTO
static int mod_live_photo_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    return zvp_live_photo_init(&rt->live_photo);
}

static bool mod_live_photo_tick(zvp_runtime_t *rt, uint64_t now_ms,
                                bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_overlay_sync;
    char toast[96];
    toast[0] = '\0';
    bool ev = zvp_live_photo_tick(&rt->live_photo, now_ms, toast, sizeof(toast));
    if (ev && out_need_ui_refresh) {
        *out_need_ui_refresh = true;
    }
    return false;
}

static void mod_live_photo_shutdown(zvp_runtime_t *rt)
{
    zvp_live_photo_shutdown(&rt->live_photo);
}

static const zvp_module_t k_mod_live_photo = {
    .name             = "live_photo",
    .init             = mod_live_photo_init,
    .tick             = mod_live_photo_tick,
    .shutdown         = mod_live_photo_shutdown,
};
#endif

#if ZVP_FEAT_FILTER_LOG
static int mod_filter_log_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_filter_log_ops_t fops;
    zvp_bridge_init_filter_log_ops(&fops);
    return zvp_filter_log_init(&rt->flog, &fops);
}

static bool mod_filter_log_tick(zvp_runtime_t *rt, uint64_t now_ms,
                                bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_overlay_sync;
    bool hit = zvp_filter_log_tick(&rt->flog, now_ms);
    if (hit && out_need_ui_refresh) {
        *out_need_ui_refresh = true;
    }
    return false;
}

static int mod_filter_log_reset_factory(zvp_runtime_t *rt)
{
    return zvp_filter_log_reset_factory(&rt->flog);
}

static void mod_filter_log_shutdown(zvp_runtime_t *rt)
{
    zvp_filter_log_shutdown(&rt->flog);
}

static const zvp_module_t k_mod_filter_log = {
    .name          = "filter_log",
    .init          = mod_filter_log_init,
    .tick          = mod_filter_log_tick,
    .reset_factory = mod_filter_log_reset_factory,
    .shutdown      = mod_filter_log_shutdown,
};
#endif

#if ZVP_FEAT_POSE_GUIDE
static int mod_pose_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_pose_platform_ops_t pops;
    zvp_bridge_init_pose_ops(&pops);
    (void)zvp_pose_init(&rt->pose, &pops);
    rt->handled_pose_param_seq = __atomic_load_n(&rt->input.pose_param_adjust_seq, __ATOMIC_ACQUIRE);
    rt->handled_pose_s1_seq    = __atomic_load_n(&rt->input.pose_shutter_s1_seq, __ATOMIC_ACQUIRE);
    zvp_input_set_pose_runtime_flags(&rt->input, false,
                                     rt->pose.cfg.rocker_switch != 0u,
                                     rt->pose.cfg.param_fade != 0u);
    return 0;
}

static bool mod_pose_tick(zvp_runtime_t *rt, uint64_t now_ms,
                          bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    if (!rt->pose.initialized) return false;
    bool ui_dirty = false;
    bool overlay_dirty = false;

    /* 1. 消费 W/T 变焦拨杆无冲突顺序切姿增量（选项 A，零占 32 位 act_mask） */
    int32_t step = __atomic_exchange_n(&rt->input.pose_step_delta, 0, __ATOMIC_ACQ_REL);
    if (step != 0 && zvp_pose_is_active(&rt->pose)) {
        if (zvp_pose_cycle_item(&rt->pose, (int)step) == 0) {
            (void)zvp_pose_clear_param_fade(&rt->pose);
            zvp_pose_show_toast(&rt->pose, now_ms);
            zvp_runtime_save_prefs();
            ui_dirty = true;
            overlay_dirty = true;
        }
    }

    /* 2. 消费调参淡出 15% 与 S1 半按即时恢复信号 */
    uint32_t cur_pseq = __atomic_load_n(&rt->input.pose_param_adjust_seq, __ATOMIC_ACQUIRE);
    if (cur_pseq != rt->handled_pose_param_seq) {
        rt->handled_pose_param_seq = cur_pseq;
        if (zvp_pose_notify_param_adjust(&rt->pose, now_ms)) {
            overlay_dirty = true;
        }
    }
    uint32_t cur_s1 = __atomic_load_n(&rt->input.pose_shutter_s1_seq, __ATOMIC_ACQUIRE);
    if (cur_s1 != rt->handled_pose_s1_seq) {
        rt->handled_pose_s1_seq = cur_s1;
        if (zvp_pose_clear_param_fade(&rt->pose)) {
            overlay_dirty = true;
        }
    }

    /* 3. 周期驱动：录像状态 + 重力朝向 300ms 防抖自动旋屏 + 1.8s 淡出到期 + 1.2s 胶囊到期 */
    if (zvp_pose_tick(&rt->pose, now_ms)) {
        overlay_dirty = true;
    }

    if (ui_dirty && out_need_ui_refresh) *out_need_ui_refresh = true;
    if (overlay_dirty && out_need_overlay_sync) *out_need_overlay_sync = true;
    return false;
}

static bool mod_pose_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    (void)now_ms;
    if (!rt->pose.initialized) return false;
    if (__atomic_load_n(&rt->input.pose_step_delta, __ATOMIC_ACQUIRE) != 0) return true;
    if (__atomic_load_n(&rt->input.pose_param_adjust_seq, __ATOMIC_ACQUIRE) != rt->handled_pose_param_seq) return true;
    if (__atomic_load_n(&rt->input.pose_shutter_s1_seq, __ATOMIC_ACQUIRE) != rt->handled_pose_s1_seq) return true;
    return zvp_pose_is_active(&rt->pose) &&
           (rt->pose.toast_visible || rt->pose.param_faded || rt->pose.gravity_cand_exif != 0u);
}

static void mod_pose_power_quiesce(zvp_runtime_t *rt)
{
    zvp_pose_on_power_quiesce(&rt->pose);
    zvp_input_set_pose_runtime_flags(&rt->input, false,
                                     rt->pose.cfg.rocker_switch != 0u,
                                     rt->pose.cfg.param_fade != 0u);
}

static int mod_pose_reset_factory(zvp_runtime_t *rt)
{
    int rc = zvp_pose_reset_factory(&rt->pose);
    zvp_input_set_pose_runtime_flags(&rt->input, false,
                                     rt->pose.cfg.rocker_switch != 0u,
                                     rt->pose.cfg.param_fade != 0u);
    return rc;
}

static void mod_pose_shutdown(zvp_runtime_t *rt)
{
    zvp_pose_shutdown(&rt->pose);
    zvp_input_set_pose_runtime_flags(&rt->input, false, false, false);
}

static const zvp_module_t k_mod_pose = {
    .name             = "pose_guide",
    .init             = mod_pose_init,
    .tick             = mod_pose_tick,
    .needs_fast_tick  = mod_pose_needs_fast_tick,
    .on_power_quiesce = mod_pose_power_quiesce,
    .reset_factory    = mod_pose_reset_factory,
    .shutdown         = mod_pose_shutdown,
};
#endif

#if ZVP_FEAT_WIFI5G
static int mod_wifi_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_wifi5g_platform_ops_t wops;
    zvp_bridge_init_platform(&wops, NULL);
    zvp_wifi5g_init(&rt->wifi, &wops);
    return 0;
}

static bool mod_wifi_tick(zvp_runtime_t *rt, uint64_t now_ms,
                          bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_overlay_sync;
    bool share_active = false;
#if ZVP_FEAT_FILE_SHARE
    share_active = rt->share.desired_enabled ||
                   rt->share.state == ZVP_SHARE_STARTING ||
                   rt->share.state == ZVP_SHARE_READY;
#endif
    if (rt->wifi.enabled && rt->wifi.armed_only && share_active) {
        zvp_wifi5g_state_t prev_st = rt->wifi.state;
        (void)zvp_wifi5g_activate_if_armed(&rt->wifi);
        if (rt->wifi.state != prev_st && rt->ui.built && out_need_ui_refresh) {
            *out_need_ui_refresh = true;
        }
        return false;
    }
    bool need_poll = !rt->wifi.backup_initialized ||
                     (rt->wifi.enabled &&
                      (rt->wifi.armed_only ||
                       rt->wifi.state == ZVP_PATCH_WAIT_NETSVC ||
                       !rt->wifi.net_patched || !rt->wifi.caution_patched));
    if (!need_poll) {
        return false;
    }
    /* 按需待命时每 2.0s 轻量探测 libNetService.so 是否加载；激活后等待补丁时每 1.5s 节流 */
    uint64_t interval_ms = rt->wifi.armed_only ? 2000u : 1500u;
    if (rt->wifi.last_poll_ms != 0u && now_ms >= rt->wifi.last_poll_ms &&
        (now_ms - rt->wifi.last_poll_ms) < interval_ms) {
        return false;
    }
    rt->wifi.last_poll_ms = now_ms;
    zvp_wifi5g_state_t prev_st = rt->wifi.state;
    zvp_wifi5g_poll(&rt->wifi);
    if (rt->wifi.state != prev_st && rt->ui.built && out_need_ui_refresh) {
        *out_need_ui_refresh = true;
    }
    return false;
}

static const zvp_module_t k_mod_wifi = {
    .name          = "wifi5g",
    .init          = mod_wifi_init,
    .tick          = mod_wifi_tick,
};
#endif /* ZVP_FEAT_WIFI5G */

#if ZVP_FEAT_FILE_SHARE
extern bool zvp_ui_share_subpage_is_open(void);
extern void zvp_ui_open_share_page(zvp_ui_t *ui, zvp_runtime_t *rt);
static bool     s_share_auto_start_done = false;
static uint64_t s_share_init_ms = 0u;

#define ZVP_PB_SEND_Q_CAP 64u
#define ZVP_PB_SEL_CAP    64u
typedef struct {
    char    path[96];
    uint8_t dest_override; /* 0=follow cfg.ftp_dest, 1=netdisk, 2=phone, 3=both */
    uint8_t live_override; /* 0=follow cfg.ftp_live_video, 1=live, 2=both, 3=raw */
} pb_send_req_t;
static pb_send_req_t s_pb_q[ZVP_PB_SEND_Q_CAP];
static uint32_t      s_pb_q_head = 0u;
static uint32_t      s_pb_q_tail = 0u;
static uint32_t      s_pb_q_cnt  = 0u;

static char          s_pb_sel[ZVP_PB_SEL_CAP][96];
static uint32_t      s_pb_sel_cnt = 0u;

static const char *pb_dest_short_label(uint8_t eff_dest)
{
    if (eff_dest == ZVP_FTP_DEST_PHONE) return "手机相册";
    if (eff_dest == ZVP_FTP_DEST_BOTH)  return "网盘+相册";
    return "网盘";
}

static bool pb_build_media_item(const char *raw_path, uint8_t dest_override,
                                const zvp_share_config_t *cfg,
                                zvp_share_media_item_t *out)
{
    if (!raw_path || !raw_path[0] || !out) return false;
    memset(out, 0, sizeof(*out));
    size_t n = 0u;
    for (const char *p = raw_path; *p && n + 1u < sizeof(out->path); ++p) {
        out->path[n++] = (*p == '\\') ? '/' : *p;
    }
    out->path[n] = '\0';
    /* 仅允许 SD 卡路径（A:/ 或 B:/），阻断系统内部资源误入发送队列 */
    if (!((out->path[0] == 'A' || out->path[0] == 'a' ||
           out->path[0] == 'B' || out->path[0] == 'b') &&
          out->path[1] == ':' && out->path[2] == '/')) {
        return false;
    }
    const char *sl = strrchr(out->path, '/');
    const char *fn = sl ? (sl + 1) : out->path;
    if (!fn[0]) return false;
    snprintf(out->name, sizeof(out->name), "%s", fn);
    const char *dot = strrchr(fn, '.');
    if (!dot) return false;
    if (strcasecmp(dot, ".JPG") == 0 || strcasecmp(dot, ".JPEG") == 0) {
        out->kind = (uint8_t)ZVP_MEDIA_JPG;
    } else if (strcasecmp(dot, ".ARW") == 0) {
        out->kind = (uint8_t)ZVP_MEDIA_ARW;
    } else if (strcasecmp(dot, ".HIF") == 0 || strcasecmp(dot, ".HEIF") == 0) {
        out->kind = (uint8_t)ZVP_MEDIA_JPG;
    } else if (strcasecmp(dot, ".MP4") == 0) {
        out->kind = (uint8_t)ZVP_MEDIA_MP4;
    } else {
        return false;
    }
    out->dest_override = dest_override;
    if (out->kind == (uint8_t)ZVP_MEDIA_MP4 && cfg) {
        uint8_t eff_dest = (dest_override > 0u && dest_override <= (uint8_t)ZVP_FTP_DEST_COUNT)
                               ? (uint8_t)(dest_override - 1u)
                               : cfg->ftp_dest;
        if (eff_dest != ZVP_FTP_DEST_NETDISK) {
            /* 发往手机相册/双存的 MP4：自动启用 4K 实况转换（若未配置则默认 live） */
            out->live_override = (cfg->ftp_live_video != ZVP_FTP_LIVE_OFF)
                                     ? cfg->ftp_live_video
                                     : (uint8_t)ZVP_FTP_LIVE_ONLY;
        }
    }
    return true;
}

static bool pb_ftp_is_running(void)
{
#if !defined(ZVP_HOST_TEST)
    return zvp_share_ftp_is_running();
#else
    return false;
#endif
}

static int pb_sel_find(const char *norm_path)
{
    for (uint32_t i = 0u; i < s_pb_sel_cnt; ++i) {
        if (strcmp(s_pb_sel[i], norm_path) == 0) return (int)i;
    }
    return -1;
}

static void pb_dispatch_one(zvp_runtime_t *rt, const zvp_share_media_item_t *it,
                            uint8_t dest_ov, bool online, bool *out_need_wifi,
                            uint32_t *io_sent, uint32_t *io_wait_wifi, uint32_t *io_oversize)
{
    uint8_t eff_dest = (dest_ov > 0u && dest_ov <= (uint8_t)ZVP_FTP_DEST_COUNT)
                           ? (uint8_t)(dest_ov - 1u)
                           : rt->share.cfg.ftp_dest;
    if (it->kind == (uint8_t)ZVP_MEDIA_MP4 && eff_dest != ZVP_FTP_DEST_NETDISK &&
        rt->share.ops.stat_path) {
        uint64_t sz = 0u;
        if (rt->share.ops.stat_path(it->path, &sz, NULL) == 0 &&
            sz > (uint64_t)ZVP_FTP_LIVE_VIDEO_MAX_BYTES) {
            if (io_oversize) (*io_oversize)++;
            zvp_logf("[share] pb_send mp4 oversize %s (%lluB)", it->name, (unsigned long long)sz);
            return;
        }
    }
    if (online) {
        if (zvp_share_ftp_enqueue(it) == 0) {
            if (io_sent) (*io_sent)++;
        }
    } else {
        if (s_pb_q_cnt < ZVP_PB_SEND_Q_CAP) {
            snprintf(s_pb_q[s_pb_q_tail].path, sizeof(s_pb_q[s_pb_q_tail].path), "%s", it->path);
            s_pb_q[s_pb_q_tail].dest_override = dest_ov;
            s_pb_q[s_pb_q_tail].live_override = it->live_override;
            s_pb_q_tail = (s_pb_q_tail + 1u) % ZVP_PB_SEND_Q_CAP;
            s_pb_q_cnt++;
            if (io_wait_wifi) (*io_wait_wifi)++;
            if (out_need_wifi) *out_need_wifi = true;
        }
    }
}

static const char *pb_resolve_current_path(zvp_runtime_t *rt, char *buf, size_t cap,
                                           bool *out_in_grid)
{
    if (out_in_grid) *out_in_grid = false;
    if (!buf || cap == 0u) return "";
    buf[0] = '\0';
#if !defined(ZVP_HOST_TEST) && ZVP_FEAT_PB_FOCUS
    if (zvp_pb_focus_is_single_preview()) {
        const char *sp = zvp_pb_focus_current_media_path();
        if (sp && sp[0]) {
            snprintf(buf, cap, "%s", sp);
            return buf;
        }
        return "";
    }
    if (out_in_grid) *out_in_grid = true;
    uint32_t dir_num = 0u, file_num = 0u;
    char clip[48] = { 0 };
    int gk = zvp_pb_focus_get_grid_cursor(&dir_num, &file_num, clip, sizeof(clip));
    if (gk == 2 && clip[0]) {
        if (zvp_share_resolve_clip_path(clip, buf, cap) == 0 && buf[0]) {
            return buf;
        }
        zvp_logf("[share] grid clip resolve fail: %s", clip);
    } else if (gk == 1 && dir_num > 0u && file_num > 0u) {
        if (zvp_share_resolve_dcf_path(dir_num, file_num, buf, cap) == 0 && buf[0]) {
            return buf;
        }
        zvp_logf("[share] grid dcf resolve fail: %03u-%04u", (unsigned)dir_num, (unsigned)file_num);
    }
    (void)rt;
#else
    (void)rt;
#endif
    return "";
}

static void pb_send_batch_or_current(zvp_runtime_t *rt, uint8_t dest_ov, uint64_t now_ms,
                                     bool only_batch, bool *out_need_overlay_sync)
{
    uint8_t eff_dest = (dest_ov > 0u && dest_ov <= (uint8_t)ZVP_FTP_DEST_COUNT)
                           ? (uint8_t)(dest_ov - 1u)
                           : rt->share.cfg.ftp_dest;
    if (!rt->share.cfg.ftp_url[0]) {
        zvp_share_set_pb_toast(&rt->share, "未配置 FTP 地址", 3u, now_ms, 3000u);
        if (out_need_overlay_sync) *out_need_overlay_sync = true;
        return;
    }
    bool online = (rt->share.state == ZVP_SHARE_READY && pb_ftp_is_running());
    uint32_t sent = 0u, wait_wifi = 0u, oversize = 0u;
    bool need_wifi = false;
    char last_name[36] = { 0 };
    bool last_is_mp4 = false;

    if (s_pb_sel_cnt > 0u) {
        uint32_t total = s_pb_sel_cnt;
        for (uint32_t i = 0u; i < total; ++i) {
            zvp_share_media_item_t it;
            if (!pb_build_media_item(s_pb_sel[i], dest_ov, &rt->share.cfg, &it)) continue;
            snprintf(last_name, sizeof(last_name), "%s", it.name);
            last_is_mp4 = (it.kind == (uint8_t)ZVP_MEDIA_MP4);
            pb_dispatch_one(rt, &it, dest_ov, online, &need_wifi, &sent, &wait_wifi, &oversize);
        }
        s_pb_sel_cnt = 0u;
        __atomic_store_n(&rt->share.pb_batch_count, 0u, __ATOMIC_RELEASE);
        zvp_logf("[share] pb_send batch total=%u sent=%u wait=%u over=%u dest=%u",
                 (unsigned)total, (unsigned)sent, (unsigned)wait_wifi, (unsigned)oversize, (unsigned)eff_dest);
    } else if (!only_batch) {
        char cur_buf[96];
        bool in_grid = false;
        const char *cur_pb = pb_resolve_current_path(rt, cur_buf, sizeof(cur_buf), &in_grid);
        zvp_share_media_item_t it;
        if (!pb_build_media_item(cur_pb, dest_ov, &rt->share.cfg, &it)) {
            zvp_share_set_pb_toast(&rt->share, in_grid ? "未定位光标文件" : "未检测到照片/视频", 3u, now_ms, 2600u);
            zvp_logf("[share] pb_send skipped (grid=%d): '%s'", in_grid ? 1 : 0, cur_pb ? cur_pb : "");
            if (out_need_overlay_sync) *out_need_overlay_sync = true;
            return;
        }
        snprintf(last_name, sizeof(last_name), "%s", it.name);
        last_is_mp4 = (it.kind == (uint8_t)ZVP_MEDIA_MP4);
        pb_dispatch_one(rt, &it, dest_ov, online, &need_wifi, &sent, &wait_wifi, &oversize);
        zvp_logf("[share] pb_send single %s mp4=%d dest=%u live=%u online=%d",
                 it.name, last_is_mp4 ? 1 : 0, (unsigned)eff_dest, (unsigned)it.live_override, online ? 1 : 0);
    }

    if (need_wifi && !rt->share.busy && !rt->share.desired_enabled && rt->share.state != ZVP_SHARE_READY) {
        (void)zvp_share_set_enabled(&rt->share, true);
    }
    char tmsg[64];
    const char *dlbl = (last_is_mp4 && eff_dest == ZVP_FTP_DEST_PHONE) ? "实况"
                     : (last_is_mp4 && eff_dest == ZVP_FTP_DEST_BOTH)  ? "实况+网盘"
                     : pb_dest_short_label(eff_dest);
    if (oversize > 0u && sent == 0u && wait_wifi == 0u) {
        zvp_share_set_pb_toast(&rt->share, "视频>200MB, 请长按发网盘", 3u, now_ms, 3800u);
    } else if (wait_wifi > 0u) {
        if (wait_wifi == 1u) {
            snprintf(tmsg, sizeof(tmsg), "开Wi-Fi… %s→%s", last_name, dlbl);
        } else {
            snprintf(tmsg, sizeof(tmsg), "开Wi-Fi… 批量%u项→%s", (unsigned)wait_wifi, pb_dest_short_label(eff_dest));
        }
        zvp_share_set_pb_toast(&rt->share, tmsg, 1u, now_ms, 6000u);
    } else if (sent > 0u) {
        if (sent == 1u) {
            snprintf(tmsg, sizeof(tmsg), "↑ %s → %s", last_name, dlbl);
        } else {
            snprintf(tmsg, sizeof(tmsg), "↑ 批量%u项 → %s", (unsigned)sent, pb_dest_short_label(eff_dest));
        }
        zvp_share_set_pb_toast(&rt->share, tmsg, 2u, now_ms, 3500u);
    }
    if (out_need_overlay_sync) *out_need_overlay_sync = true;
}

static void pb_flush_pending_q(zvp_runtime_t *rt, uint64_t now_ms, bool *out_need_overlay_sync)
{
    if (s_pb_q_cnt == 0u || rt->share.state != ZVP_SHARE_READY || !pb_ftp_is_running()) {
        return;
    }
    uint32_t sent = 0u;
    char last_name[36] = { 0 };
    uint8_t last_dest = rt->share.cfg.ftp_dest;
    while (s_pb_q_cnt > 0u) {
        pb_send_req_t req = s_pb_q[s_pb_q_head];
        s_pb_q_head = (s_pb_q_head + 1u) % ZVP_PB_SEND_Q_CAP;
        s_pb_q_cnt--;
        zvp_share_media_item_t it;
        if (!pb_build_media_item(req.path, req.dest_override, &rt->share.cfg, &it)) continue;
        if (req.live_override > 0u) it.live_override = req.live_override;
        int rc = zvp_share_ftp_enqueue(&it);
        if (rc == 0) {
            sent++;
            snprintf(last_name, sizeof(last_name), "%s", it.name);
            last_dest = (req.dest_override > 0u) ? (uint8_t)(req.dest_override - 1u) : rt->share.cfg.ftp_dest;
            zvp_logf("[share] pb_send queued %s -> dest=%u live=%u",
                     it.name, (unsigned)last_dest, (unsigned)it.live_override);
        } else {
            zvp_logf("[share] pb_send enqueue fail %s rc=%d", it.name, rc);
        }
    }
    if (sent > 0u) {
        char tmsg[64];
        if (sent == 1u) {
            snprintf(tmsg, sizeof(tmsg), "↑ %s → %s", last_name, pb_dest_short_label(last_dest));
        } else {
            snprintf(tmsg, sizeof(tmsg), "↑ 批量%u项 → %s", (unsigned)sent, pb_dest_short_label(last_dest));
        }
        zvp_share_set_pb_toast(&rt->share, tmsg, 2u, now_ms, 3500u);
        if (out_need_overlay_sync) *out_need_overlay_sync = true;
    }
}

static int mod_share_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    s_share_auto_start_done = false;
    s_share_init_ms = 0u;
    s_pb_q_head = s_pb_q_tail = s_pb_q_cnt = 0u;
    s_pb_sel_cnt = 0u;
    zvp_share_platform_ops_t ops;
    memset(&ops, 0, sizeof(ops));
#if !defined(ZVP_HOST_TEST)
    (void)zvp_bridge_init_share_ops(&ops);
#endif
    zvp_share_init(&rt->share, &ops);
    (void)zvp_share_load_config(&rt->share);
    rt->handled_share_toggle_seq = __atomic_load_n(&rt->input.share_toggle_seq, __ATOMIC_ACQUIRE);
    rt->handled_pb_send_seq = __atomic_load_n(&rt->input.pb_send_seq, __ATOMIC_ACQUIRE);
    rt->handled_pb_batch_seq = __atomic_load_n(&rt->input.pb_batch_seq, __ATOMIC_ACQUIRE);
    return 0;
}

static bool mod_share_tick(zvp_runtime_t *rt, uint64_t now_ms,
                           bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_overlay_sync;
    if (s_share_init_ms == 0u) {
        s_share_init_ms = now_ms;
    }
    if (zvp_runtime_is_power_quiescing()) {
        return false;
    }
    if (rt->wake_quiet_until_ms != 0u && now_ms < rt->wake_quiet_until_ms) {
        return false;
    }
    uint32_t cur_seq = __atomic_load_n(&rt->input.share_toggle_seq, __ATOMIC_ACQUIRE);
    if (cur_seq != rt->handled_share_toggle_seq) {
        rt->handled_share_toggle_seq = cur_seq;
        if (rt->guard_cleared) {
#if !defined(ZVP_HOST_TEST)
            /* 已在共享页上再次长按 Fn：直接收起菜单回取景（保持后台 Wi-Fi 与边拍边推继续运行！） */
            if (rt->input.menu_visible && zvp_ui_share_subpage_is_open()) {
                rt->lvgl.cur_touch_pressed = false;
                rt->tp_head = rt->tp_tail;
                rt->input.menu_visible = false;
                zvp_ui_set_visible(&rt->ui, false);
                zvp_logf("[share] hotkey close page -> viewfinder (state=%d)", (int)rt->share.state);
                if (out_need_overlay_sync) *out_need_overlay_sync = true;
                return false;
            }
#endif
            if (!rt->share.busy && !rt->share.desired_enabled && rt->share.state != ZVP_SHARE_READY) {
                int rc = zvp_share_set_enabled(&rt->share, true);
                zvp_logf("[share] hotkey auto-start rc=%d state=%d", rc, (int)rt->share.state);
            } else {
                zvp_logf("[share] hotkey open page (busy=%d desired=%d state=%d)",
                         rt->share.busy ? 1 : 0, rt->share.desired_enabled ? 1 : 0, (int)rt->share.state);
            }
#if !defined(ZVP_HOST_TEST)
#if ZVP_FEAT_FILM_BRACKET
            if (zvp_fbrk_is_active(&rt->fbrk)) {
                (void)zvp_fbrk_cancel(&rt->fbrk, ZVP_FBRK_ERR_MENU_OPEN);
            }
#endif
            rt->lvgl.cur_touch_pressed = false;
            rt->tp_head = rt->tp_tail;
            rt->input.lut_drawer_open = false;
            rt->input.lut_ruler_active = false;
            rt->input.menu_visible = true;
            /* Ensure lazy LVGL UI tree is built even if menu was never opened since boot */
            zvp_ui_set_visible(&rt->ui, true);
            if (rt->ui.built) {
                zvp_ui_open_share_page(&rt->ui, rt);
                zvp_ui_set_visible(&rt->ui, true);
            }
#endif
            if (out_need_ui_refresh) {
                *out_need_ui_refresh = true;
            }
            if (out_need_overlay_sync) {
                *out_need_overlay_sync = true;
            }
        }
    }
#if !defined(ZVP_HOST_TEST)
    if (rt->share.state == ZVP_SHARE_OFF && !rt->share.desired_enabled && !rt->share.busy) {
        zvp_share_plat_on_resume();
    }
#endif
    /* 开机稳定 3.5 秒后自动开启一次文件共享（STA 缺 SSID 时跳过，不阻断开机且不循环重试） */
    if (!s_share_auto_start_done) {
        if (rt->share.cfg.auto_start == 0u) {
            s_share_auto_start_done = true;
        } else if (now_ms >= s_share_init_ms && (now_ms - s_share_init_ms) >= 3500u) {
            s_share_auto_start_done = true;
            if (!rt->share.desired_enabled && rt->share.state == ZVP_SHARE_OFF && !rt->share.busy) {
                if (rt->share.cfg.wifi_mode == ZVP_SHARE_WIFI_STA && !rt->share.cfg.sta_ssid[0]) {
                    zvp_logf("[share] auto_start skipped: STA SSID empty");
                } else {
                    zvp_logf("[share] auto_start -> enabling wireless share (mode=%u)",
                             (unsigned)rt->share.cfg.wifi_mode);
                    (void)zvp_share_set_enabled(&rt->share, true);
                    if (out_need_ui_refresh) *out_need_ui_refresh = true;
                }
            }
        }
    }
    if (rt->share.pb_toast_until_ms != 0u && now_ms >= rt->share.pb_toast_until_ms) {
        zvp_share_set_pb_toast(&rt->share, NULL, 0u, now_ms, 0u);
        if (out_need_overlay_sync) *out_need_overlay_sync = true;
    }
    uint32_t cur_batch_seq = __atomic_load_n(&rt->input.pb_batch_seq, __ATOMIC_ACQUIRE);
    if (cur_batch_seq != rt->handled_pb_batch_seq) {
        rt->handled_pb_batch_seq = cur_batch_seq;
        uint8_t cmd = __atomic_load_n(&rt->input.pb_batch_cmd, __ATOMIC_ACQUIRE);
        if (cmd == 2u) {
            s_pb_sel_cnt = 0u;
            __atomic_store_n(&rt->share.pb_batch_count, 0u, __ATOMIC_RELEASE);
            zvp_share_set_pb_toast(&rt->share, "已清空批量清单", 1u, now_ms, 2200u);
            zvp_logf("[share] pb_batch cleared");
        } else if (cmd == 3u) {
            if (s_pb_sel_cnt > 0u) {
                pb_send_batch_or_current(rt, 0u, now_ms, true, out_need_overlay_sync);
            } else if (rt->share.state == ZVP_SHARE_READY) {
                (void)zvp_share_trigger_ftp_push(&rt->share);
            } else {
                (void)zvp_share_set_enabled(&rt->share, true);
            }
            if (out_need_ui_refresh) *out_need_ui_refresh = true;
        } else {
            char cur_buf[96];
            bool in_grid = false;
            const char *cur_pb = pb_resolve_current_path(rt, cur_buf, sizeof(cur_buf), &in_grid);
            zvp_share_media_item_t it;
            if (!pb_build_media_item(cur_pb, 0u, &rt->share.cfg, &it)) {
                zvp_share_set_pb_toast(&rt->share, in_grid ? "未定位光标文件" : "未检测到照片/视频", 3u, now_ms, 2200u);
            } else {
                int pos = pb_sel_find(it.path);
                char tmsg[64];
                if (pos >= 0) {
                    for (uint32_t j = (uint32_t)pos; j + 1u < s_pb_sel_cnt; ++j) {
                        memcpy(s_pb_sel[j], s_pb_sel[j + 1u], sizeof(s_pb_sel[j]));
                    }
                    s_pb_sel_cnt--;
                    snprintf(tmsg, sizeof(tmsg), "- %s (已选%u)", it.name, (unsigned)s_pb_sel_cnt);
                    zvp_share_set_pb_toast(&rt->share, tmsg, 1u, now_ms, 2200u);
                } else if (s_pb_sel_cnt < ZVP_PB_SEL_CAP) {
                    snprintf(s_pb_sel[s_pb_sel_cnt], sizeof(s_pb_sel[s_pb_sel_cnt]), "%s", it.path);
                    s_pb_sel_cnt++;
                    snprintf(tmsg, sizeof(tmsg), "+ %s (已选%u)", it.name, (unsigned)s_pb_sel_cnt);
                    zvp_share_set_pb_toast(&rt->share, tmsg, 2u, now_ms, 2500u);
                } else {
                    zvp_share_set_pb_toast(&rt->share, "最多选择 64 项", 3u, now_ms, 2200u);
                }
                __atomic_store_n(&rt->share.pb_batch_count, s_pb_sel_cnt, __ATOMIC_RELEASE);
                zvp_logf("[share] pb_batch toggle %s -> cnt=%u", it.name, (unsigned)s_pb_sel_cnt);
            }
        }
        if (out_need_overlay_sync) *out_need_overlay_sync = true;
    }

    uint32_t cur_pb_seq = __atomic_load_n(&rt->input.pb_send_seq, __ATOMIC_ACQUIRE);
    if (cur_pb_seq != rt->handled_pb_send_seq) {
        rt->handled_pb_send_seq = cur_pb_seq;
        uint8_t dest_ov = __atomic_load_n(&rt->input.pb_send_dest, __ATOMIC_ACQUIRE);
        pb_send_batch_or_current(rt, dest_ov, now_ms, false, out_need_overlay_sync);
    }
    pb_flush_pending_q(rt, now_ms, out_need_overlay_sync);

    bool sub_open = false;
#if !defined(ZVP_HOST_TEST)
    sub_open = zvp_ui_share_subpage_is_open();
#endif
    bool sh_active = rt->share.busy || rt->share.state != ZVP_SHARE_OFF ||
                     rt->share.http_running || rt->share.ftp_uploading ||
                     rt->share.pb_toast_until_ms != 0u || s_pb_q_cnt > 0u ||
                     s_pb_sel_cnt > 0u;
    if (!sh_active && !sub_open) {
        return false;
    }
    static uint64_t s_last_share_ui_ms = 0u;
    static uint32_t s_last_sh_sig = 0xFFFFFFFFu;
    uint32_t sh_sig = ((uint32_t)rt->share.state & 0xFu) |
                      ((rt->share.busy ? 1u : 0u) << 4) |
                      ((rt->share.http_running ? 1u : 0u) << 5) |
                      ((rt->share.ftp_uploading ? 1u : 0u) << 6) |
                      (((uint32_t)rt->share.ftp_queued & 0xFFu) << 8) |
                      (((uint32_t)rt->share.ftp_sent_ok & 0xFFu) << 16) |
                      (((uint32_t)rt->share.ftp_sent_fail & 0xFFu) << 24);
    bool sh_changed = (sh_sig != s_last_sh_sig);
    if (rt->ui.built) {
        if (rt->input.menu_visible) {
            if (sh_changed || (now_ms - s_last_share_ui_ms) >= 500u) {
                s_last_share_ui_ms = now_ms;
                s_last_sh_sig = sh_sig;
                if (out_need_ui_refresh) *out_need_ui_refresh = true;
            }
        } else if (sh_active && sh_changed && (now_ms - s_last_share_ui_ms) >= 200u) {
            /* 拍摄态仅在 WiFi/FTP 状态或计数实际变化时触发浮窗重绘，杜绝空闲 2.5Hz 空转耗电 */
            s_last_share_ui_ms = now_ms;
            s_last_sh_sig = sh_sig;
            if (out_need_overlay_sync) *out_need_overlay_sync = true;
        }
    }
    return false;
}

static bool mod_share_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    if (rt->wake_quiet_until_ms != 0u && now_ms < rt->wake_quiet_until_ms) {
        return false;
    }
    uint32_t cur_seq = __atomic_load_n(&rt->input.share_toggle_seq, __ATOMIC_ACQUIRE);
    uint32_t cur_pb_seq = __atomic_load_n(&rt->input.pb_send_seq, __ATOMIC_ACQUIRE);
    uint32_t cur_bt_seq = __atomic_load_n(&rt->input.pb_batch_seq, __ATOMIC_ACQUIRE);
    return (cur_seq != rt->handled_share_toggle_seq) ||
           (cur_pb_seq != rt->handled_pb_send_seq) ||
           (cur_bt_seq != rt->handled_pb_batch_seq);
}

static void mod_share_on_resume(zvp_runtime_t *rt, const char *reason)
{
    (void)rt;
    (void)reason;
#if !defined(ZVP_HOST_TEST)
    zvp_share_plat_on_resume();
#endif
}

static void mod_share_power_quiesce(zvp_runtime_t *rt)
{
    bool need_cleanup = (rt->share.state != ZVP_SHARE_OFF) ||
                        rt->share.desired_enabled ||
                        rt->share.busy;
#if !defined(ZVP_HOST_TEST)
    if (!need_cleanup) {
        need_cleanup = zvp_share_plat_is_wifi_active();
    }
#endif
    if (need_cleanup) {
#if !defined(ZVP_HOST_TEST)
        zvp_share_plat_quiesce();
#endif
        /* 仅重置运行态，保留 cfg 与 ops，避免休眠临界路径发生 memset 或重读闪存 share.ini */
        zvp_share_mark_quiesced(&rt->share);
    }
}

static int mod_share_reset_factory(zvp_runtime_t *rt)
{
#if !defined(ZVP_HOST_TEST)
    /* 先回收异步 worker 线程、停服务并下电 Wi-Fi，再复位状态与删除 share.ini，避免与后台线程并发竞争 */
    zvp_share_plat_shutdown();
#endif
    return zvp_share_full_reset(&rt->share);
}

static void mod_share_shutdown(zvp_runtime_t *rt)
{
    (void)rt;
#if !defined(ZVP_HOST_TEST)
    zvp_share_plat_shutdown();
#endif
}

static const zvp_module_t k_mod_share = {
    .name             = "file_share",
    .init             = mod_share_init,
    .tick             = mod_share_tick,
    .needs_fast_tick  = mod_share_needs_fast_tick,
    .on_resume        = mod_share_on_resume,
    .on_power_quiesce = mod_share_power_quiesce,
    .reset_factory    = mod_share_reset_factory,
    .shutdown         = mod_share_shutdown,
};
#endif /* ZVP_FEAT_FILE_SHARE */

static int mod_recovery_post_success(void *user_data)
{
    (void)user_data;
    zvp_runtime_reset_prefs();
    return 0;
}

static int mod_recovery_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_recovery_init(&rt->rec);
    zvp_recovery_set_full_reset_cb(&rt->rec, zvp_runtime_full_reset_cb, rt);
    zvp_recovery_set_post_success_cb(&rt->rec, mod_recovery_post_success, rt);
    return 0;
}

static bool mod_recovery_tick(zvp_runtime_t *rt, uint64_t now_ms,
                              bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_overlay_sync;
    zvp_recovery_phase_t prev_rec = rt->rec.phase;
    zvp_recovery_tick(&rt->rec, now_ms);
    if (rt->rec.phase != prev_rec && rt->ui.built && out_need_ui_refresh) {
        *out_need_ui_refresh = true;
    }
    return false;
}

static bool mod_recovery_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    (void)now_ms;
    return rt->rec.phase == ZVP_REC_ARMED;
}

static const zvp_module_t k_mod_recovery = {
    .name            = "recovery",
    .init            = mod_recovery_init,
    .tick            = mod_recovery_tick,
    .needs_fast_tick = mod_recovery_needs_fast_tick,
};

#if ZVP_FEAT_SOUND
static int mod_sound_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_sound_init(&rt->sound);
    return 0;
}

static bool mod_sound_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    (void)now_ms;
    return rt->sound_resume_armed;
}

static int mod_sound_reset_factory(zvp_runtime_t *rt)
{
    rt->sound_resume_armed = false;
    rt->sound_resume_urgent = false;
    rt->sound_resume_reason_mask = 0u;
    rt->shutter_sound_enabled = false;
    rt->mini_widget_enabled = false;
    rt->last_shutter_trig_ms = 0u;
    zvp_shutter_burst_init(&rt->shutter_burst);
    zvp_sound_reset(&rt->sound);
    return 0;
}

static const zvp_module_t k_mod_sound = {
    .name            = "sound",
    .init            = mod_sound_init,
    .needs_fast_tick = mod_sound_needs_fast_tick,
    .reset_factory   = mod_sound_reset_factory,
};
#endif /* ZVP_FEAT_SOUND */

#if ZVP_FEAT_ASPECT
static int mod_aspect_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_aspect_init(&rt->aspect);
    return 0;
}

static int mod_aspect_reset_factory(zvp_runtime_t *rt)
{
    zvp_aspect_reset_defaults(&rt->aspect);
    rt->aspect_hw_dirty = true;
    return 0;
}

static const zvp_module_t k_mod_aspect = {
    .name          = "aspect",
    .init          = mod_aspect_init,
    .reset_factory = mod_aspect_reset_factory,
};
#endif /* ZVP_FEAT_ASPECT */

#if ZVP_FEAT_LUT
static int mod_lut_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_lut_platform_ops_t lops;
    zvp_bridge_init_lut_ops(&lops);
    zvp_lut_init(&rt->lut, &lops);
#if ZVP_FEAT_PALETTE
    zvp_palette_init(&rt->palette);
#endif
    return 0;
}

static int mod_lut_boot_activate(zvp_runtime_t *rt)
{
    int lut_boot_rc = zvp_lut_boot_activate(&rt->lut);
    rt->lut_last_nonzero_sel = (rt->lut.active_sel > 0u) ? rt->lut.active_sel : 1u;
    rt->lut_boot_preview_left = 0u;
    rt->lut_boot_preview_next_ms = 0u;
    if (rt->lut.active_sel > 0u && rt->lut.last_preview.rc != 0) {
        /* 冷启动早期 viewUnified2 尚未就绪：开机内延迟补刷一次预览（不代表唤醒重试） */
        rt->lut_boot_preview_left = 6u;
    }
#if ZVP_FEAT_PALETTE
    rt->pal_last_base_sel = rt->lut.active_sel;
#endif
    zvp_logf("[lut] boot activate rc=%d slots=%u active_sel=%u hook=%d preview=%d",
             lut_boot_rc, (unsigned)rt->lut.num_slots,
             (unsigned)rt->lut.active_sel,
             rt->lut.hook_installed ? 1 : 0,
             rt->lut.last_preview.rc);
    return lut_boot_rc;
}

static bool mod_lut_tick(zvp_runtime_t *rt, uint64_t now_ms,
                         bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_ui_refresh;
    /* 唤醒静默窗口：窗口内暂缓 viewUnified2 原生预览调用（胶片包围早退前设置，避免残留） */
    rt->lut.preview_hold = (now_ms < rt->wake_quiet_until_ms);
#if ZVP_FEAT_FILM_BRACKET
    /* 胶片包围临时切槽期间：SHM 与硬件参数由包围状态机接管，
     * 跳过看门狗自愈与调色盘同步，防止用 active_sel 的包覆盖当前临时槽位 */
    if (zvp_fbrk_is_active(&rt->fbrk)) {
        return false;
    }
#endif
    process_lut_resume_and_watchdog(rt, now_ms);

    /* 滤镜槽位/画布就绪/回放状态变化时同步刷新左下角滤镜名浮窗 */
    static uint32_t s_prev_badge_sel = 0xFFFFFFFFu;
    static bool s_prev_badge_canvas = false;
    uint32_t cur_sel = rt->lut.active_sel;
    bool cur_canvas = rt->bridge.canvas_ready;
    if (s_prev_badge_sel != cur_sel || (cur_canvas && !s_prev_badge_canvas && cur_sel > 0u)) {
        s_prev_badge_sel = cur_sel;
        if (out_need_overlay_sync) {
            *out_need_overlay_sync = true;
        }
    }
    s_prev_badge_canvas = cur_canvas;

    static bool s_prev_pb_active = false;
    bool cur_pb = rt->input.playback_active;
    if (s_prev_pb_active != cur_pb) {
        if (out_need_overlay_sync) {
            *out_need_overlay_sync = true;
        }
        if (s_prev_pb_active && !cur_pb) {
            /* 退出回放/检视回到取景时，精准补刷 3 帧 3D LUT DMA（不受自动检视时长限制） */
            __atomic_store_n(&rt->lut_rearm_pending, true, __ATOMIC_RELEASE);
        }
        s_prev_pb_active = cur_pb;
    }

    bool in_wake_quiet = (rt->wake_quiet_until_ms != 0u && now_ms < rt->wake_quiet_until_ms);
    if (!in_wake_quiet && !zvp_runtime_is_power_quiescing() && !cur_pb &&
        __atomic_exchange_n(&rt->lut_rearm_pending, false, __ATOMIC_ACQ_REL)) {
        (void)zvp_lut_rearm_live_lut3d(&rt->lut);
    }

#if ZVP_FEAT_ZOOM_LEVER
    /* 虚拟模式拨盘转动/吸附动画期间推迟落盘，避免闪存写入拉低拨轮帧率 */
    const zvp_mode_dial_t *dial = &rt->mode_dial.dial;
    bool dial_moving = dial->moving || zvp_mode_dial_wheel_animating(dial, now_ms) ||
                       (rt->input.mode_dial_visible && dial->snapping &&
                        now_ms >= dial->animated_at_ms &&
                        now_ms - dial->animated_at_ms < dial->animation_ms) ||
                       (rt->input.mode_dial_visible && !dial->wheel && dial->pp_strip &&
                        now_ms >= dial->pp_animated_at_ms &&
                        now_ms - dial->pp_animated_at_ms < ZVP_DIAL_WHEEL_STEP_MS);
#else
    bool dial_moving = false;
#endif

    if (!zvp_runtime_is_power_quiescing()) {
        if (!dial_moving && rt->lut.cfg_dirty && !rt->lut.fine_editing &&
            rt->lut_cfg_dirty_ms != 0u && now_ms >= rt->lut_cfg_dirty_ms &&
            (now_ms - rt->lut_cfg_dirty_ms) >= 600u) {
            rt->lut_cfg_dirty_ms = 0u;
            (void)zvp_lut_flush_pending_cfg(&rt->lut);
        }
#if ZVP_FEAT_PALETTE
        if (!dial_moving && rt->pal_prefs_dirty_ms != 0u && !rt->palette.dragging &&
            now_ms >= rt->pal_prefs_dirty_ms &&
            (now_ms - rt->pal_prefs_dirty_ms) >= 600u) {
            rt->pal_prefs_dirty_ms = 0u;
            zvp_runtime_save_prefs();
        }
#endif
    }

#if ZVP_FEAT_PALETTE
    if (!in_wake_quiet || rt->palette.dragging) {
        uint64_t lut_t0 = zvp_monotonic_ms();
        int sync_rc = zvp_runtime_sync_palette(lut_t0, false);
        if (rt->palette.dragging) {
            uint64_t lut_dt = zvp_monotonic_ms() - lut_t0;
            rt->ui.pal_drag_anim_cnt++;
            if (lut_dt > 0u || sync_rc != 0) {
                rt->ui.pal_drag_sync_cnt++;
            }
            if ((uint32_t)lut_dt > rt->ui.pal_drag_max_lut_ms) {
                rt->ui.pal_drag_max_lut_ms = (uint32_t)lut_dt;
            }
        }
    }
#endif
    return false;
}

static bool mod_lut_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    (void)now_ms;
#if ZVP_FEAT_PALETTE
    return rt->lut.cfg_dirty || rt->lut_rearm_pending || rt->pal_prefs_dirty_ms != 0u;
#else
    return rt->lut.cfg_dirty || rt->lut_rearm_pending;
#endif
}

static void mod_lut_resume(zvp_runtime_t *rt, const char *reason)
{
#if ZVP_FEAT_PALETTE
    bool pal_active = !zvp_palette_is_neutral(&rt->palette);
#else
    bool pal_active = false;
#endif
    bool is_boottime = (reason && strcmp(reason, "boottime") == 0);
    if (!is_boottime) {
        /* 真实休眠/息屏唤醒：取消任何开机预览延迟重试，唤醒路径严禁重试原生预览 (#193) */
        rt->lut_boot_preview_left = 0u;
        rt->lut_boot_preview_next_ms = 0u;
    }
    if (rt->lut.active_sel > 0u || pal_active) {
        rt->lut_resume_pending = true;
        rt->lut_resume_retry_left = 6u;
        rt->last_lut_probe_ms = 0u;
    }
}

static int mod_lut_reset_factory(zvp_runtime_t *rt)
{
    rt->lut_cfg_dirty_ms = 0u;
    rt->lut_resume_pending = false;
    rt->lut_rearm_pending = false;
    rt->lut_resume_retry_left = 0u;
    rt->lut_boot_preview_left = 0u;
    rt->lut_boot_preview_next_ms = 0u;
    rt->lut.preview_hold = false;
    rt->last_lut_probe_ms = 0u;
    rt->last_lut_restore_ms = 0u;
#if ZVP_FEAT_PALETTE
    rt->pal_prefs_dirty_ms = 0u;
    zvp_palette_init(&rt->palette);
    rt->pal_last_base_sel = 0u;
#endif
    rt->lut_last_nonzero_sel = 1u;
    return zvp_lut_full_reset(&rt->lut);
}

static void mod_lut_power_quiesce(zvp_runtime_t *rt)
{
    if (!rt) return;
    zvp_lut_power_quiesce(&rt->lut);
}

static const zvp_module_t k_mod_lut = {
    .name            = "lut",
    .init            = mod_lut_init,
    .boot_activate   = mod_lut_boot_activate,
    .tick            = mod_lut_tick,
    .needs_fast_tick = mod_lut_needs_fast_tick,
    .on_resume       = mod_lut_resume,
    .on_power_quiesce = mod_lut_power_quiesce,
    .reset_factory   = mod_lut_reset_factory,
};
#endif /* ZVP_FEAT_LUT */

#if ZVP_FEAT_COLOR_CAL
static int mod_color_cal_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_color_cal_platform_ops_t ccops;
    zvp_bridge_init_color_cal_ops(&ccops);
    zvp_color_cal_init(&rt->color_cal, &ccops);
    rt->handled_false_color_seq = __atomic_load_n(&rt->input.false_color_toggle_seq, __ATOMIC_ACQUIRE);
    rt->vdf_yuv_ready = false;
    rt->vdf_yuv_ever_seen = false;
    rt->cal_rearm_pending = false;
    rt->cal_boot_lv_done = false;
    rt->cal_resume_retries = 0u;
    rt->cal_resume_wait_since_ms = 0u;
    rt->cal_resume_next_ms = 0u;
    return 0;
}

static int mod_color_cal_boot_activate(zvp_runtime_t *rt)
{
    int cal_boot_rc = zvp_color_cal_boot_activate(&rt->color_cal);
    zvp_logf("[cal] boot activate rc=%d cap=%d en=%d bright=%s(hw=%d) preset=%u src=%u patched=%d",
             cal_boot_rc,
             rt->color_cal.factory_captured ? 1 : 0,
             rt->color_cal.enabled ? 1 : 0,
             zvp_cal_bright_label(rt->color_cal.active_bright, true),
             rt->color_cal.has_hw_bright ? 1 : 0,
             (unsigned)rt->color_cal.preset_idx,
             (unsigned)rt->color_cal.src_active_count,
             rt->color_cal.src_patched ? 1 : 0);
    return cal_boot_rc;
}

static bool mod_color_cal_tick(zvp_runtime_t *rt, uint64_t now_ms,
                               bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_ui_refresh;
    (void)out_need_overlay_sync;
    if (zvp_runtime_is_power_quiescing()) {
        return false;
    }
    /* 唤醒静默窗口内跳过原生亮度 Model 查询与 VPH /dev/mem 补刷，结束后再错峰 1200ms 恢复 (#152/#180) */
    if (rt->wake_quiet_until_ms != 0u && now_ms < rt->wake_quiet_until_ms) {
        return false;
    }
    if (rt->cal_resume_pending &&
        (rt->wake_quiet_until_ms == 0u || now_ms >= rt->wake_quiet_until_ms + ZVP_WAKE_EXTRA_SETTLE_MS) &&
        (rt->cal_resume_next_ms == 0u || now_ms >= rt->cal_resume_next_ms)) {
        bool vdf_ever = __atomic_load_n(&rt->vdf_yuv_ever_seen, __ATOMIC_ACQUIRE);
        bool vdf_ready = __atomic_load_n(&rt->vdf_yuv_ready, __ATOMIC_ACQUIRE);
        bool cal_on = rt->color_cal.enabled || rt->color_cal.false_color ||
                      (rt->color_cal.monitor_lut > ZVP_CAL_MON_OFF &&
                       rt->color_cal.monitor_lut < ZVP_CAL_MON_COUNT);
        if (!cal_on) {
            rt->cal_resume_pending = false;
            rt->cal_resume_reason[0] = '\0';
            rt->cal_resume_retries = 0u;
            rt->cal_resume_wait_since_ms = 0u;
            rt->cal_resume_next_ms = 0u;
        } else {
            if (rt->cal_resume_wait_since_ms == 0u) {
                rt->cal_resume_wait_since_ms = now_ms;
            }
            uint64_t waited_ms = (now_ms >= rt->cal_resume_wait_since_ms)
                                     ? (now_ms - rt->cal_resume_wait_since_ms) : 0u;
            /* 仅在确实观测到 VdfCh(41) 进入 (0,0,0,0) 黑屏隐藏态时阻塞等待其恢复；
             * 若本次开机固件从未调用 setYUVLayout 钩子，则直接依靠 VPH 稳态门禁校验 */
            if (vdf_ever && !vdf_ready) {
                if (waited_ms < 6000u) {
                    rt->cal_resume_next_ms = now_ms + 400u;
                    return false;
                }
                zvp_logf("[wake] cal restore deferred-skip: LiveView still hidden after %llums (%s)",
                         (unsigned long long)waited_ms,
                         rt->cal_resume_reason[0] ? rt->cal_resume_reason : "?");
                rt->cal_resume_pending = false;
                rt->cal_resume_reason[0] = '\0';
                rt->cal_resume_retries = 0u;
                rt->cal_resume_wait_since_ms = 0u;
                rt->cal_resume_next_ms = 0u;
            } else {
                char reason_buf[24];
                snprintf(reason_buf, sizeof(reason_buf), "%s",
                         rt->cal_resume_reason[0] ? rt->cal_resume_reason : "?");
                zvp_logf("[wake] cal restore begin (%s vdf=%d ever=%d waited=%llums try=%u)",
                         reason_buf, vdf_ready ? 1 : 0, vdf_ever ? 1 : 0,
                         (unsigned long long)waited_ms, (unsigned)rt->cal_resume_retries);
                int vrc = zvp_color_cal_verify_once(&rt->color_cal);
                if (vrc == -EBUSY && rt->cal_resume_retries < 10u) {
                    rt->cal_resume_retries++;
                    rt->cal_resume_next_ms = now_ms + 300u;
                    zvp_logf("[wake] cal restore busy (slot=%u src_sel=%u dirty=%u), retry #%u",
                             (unsigned)rt->color_cal.last_verify_active_slot,
                             (unsigned)rt->color_cal.last_verify_src_sel,
                             (unsigned)rt->color_cal.last_verify_dirty_flag,
                             (unsigned)rt->cal_resume_retries);
                    return false;
                }
                rt->cal_resume_pending = false;
                rt->cal_resume_reason[0] = '\0';
                rt->cal_resume_retries = 0u;
                rt->cal_resume_wait_since_ms = 0u;
                rt->cal_resume_next_ms = 0u;
                zvp_logf("[wake] cal restore end rc=%d reapply=%u wake_reapply=%u slot=%u src_sel=%u dirty=%u src_restored=%d",
                         vrc,
                         (unsigned)rt->color_cal.reapply_count,
                         (unsigned)rt->color_cal.wake_reapply_count,
                         (unsigned)rt->color_cal.last_verify_active_slot,
                         (unsigned)rt->color_cal.last_verify_src_sel,
                         (unsigned)rt->color_cal.last_verify_dirty_flag,
                         rt->color_cal.last_verify_src_restored ? 1 : 0);
                if (vrc > 0) {
                    zvp_logf("[cal] 休眠/息屏唤醒(%s)检测到重置，已按需恢复 (#%u wake=%u src_sel=%u src_restored=%d)",
                             reason_buf,
                             (unsigned)rt->color_cal.reapply_count,
                             (unsigned)rt->color_cal.wake_reapply_count,
                             (unsigned)rt->color_cal.last_verify_src_sel,
                             rt->color_cal.last_verify_src_restored ? 1 : 0);
                } else if (vrc == -EAGAIN && rt->color_cal.wake_reapply_count > 0u) {
                    zvp_logf("[cal] 唤醒重刷已达上限，本次仅校验不下发 (wake=%u)",
                             (unsigned)rt->color_cal.wake_reapply_count);
                }
            }
        }
    }
    /* 冷启动 LiveView (VdfCh 41 setYUV) 首次就绪事件驱动校色补刷 (#203) */
    if (!rt->cal_resume_pending &&
        __atomic_exchange_n(&rt->cal_rearm_pending, false, __ATOMIC_ACQ_REL)) {
        if (!rt->cal_boot_lv_done) {
            int lvrc = zvp_color_cal_on_liveview_ready(&rt->color_cal, now_ms);
            if (lvrc == -EBUSY) {
                __atomic_store_n(&rt->cal_rearm_pending, true, __ATOMIC_RELEASE);
            } else {
                rt->cal_boot_lv_done = true;
                zvp_logf("[cal] liveview ready check rc=%d reapply=%u slot=%u src_sel=%u dirty=%u src_restored=%d",
                         lvrc,
                         (unsigned)rt->color_cal.reapply_count,
                         (unsigned)rt->color_cal.last_verify_active_slot,
                         (unsigned)rt->color_cal.last_verify_src_sel,
                         (unsigned)rt->color_cal.last_verify_dirty_flag,
                         rt->color_cal.last_verify_src_restored ? 1 : 0);
            }
        }
    }
    /* zoom lever -> False Color; same guards as the AWB lock: not before the boot guard clears, not while waking (#180) */
    uint32_t fc_seq = __atomic_load_n(&rt->input.false_color_toggle_seq, __ATOMIC_ACQUIRE);
    if (fc_seq != rt->handled_false_color_seq &&
        (rt->wake_quiet_until_ms == 0u || now_ms >= rt->wake_quiet_until_ms + ZVP_WAKE_EXTRA_SETTLE_MS)) {
        bool odd = ((fc_seq - rt->handled_false_color_seq) & 1u) != 0u;
        rt->handled_false_color_seq = fc_seq;
        if (rt->guard_cleared && odd) {
            bool next = !rt->color_cal.false_color;
            int fc_rc = zvp_color_cal_set_false_color(&rt->color_cal, next, false, now_ms);
            rt->color_cal.cfg_dirty = true; /* saved by the debounce, not on every press */
            rt->color_cal.cfg_dirty_ms = now_ms;
            zvp_logf("[cal] false_color -> %d (zoom lever) rc=%d", next ? 1 : 0, fc_rc);
        }
    }
    uint32_t prev_cal_reapply = rt->color_cal.reapply_count;
    bool prev_hw_br = rt->color_cal.has_hw_bright;
    uint8_t prev_br_lv = rt->color_cal.active_bright;
    zvp_color_cal_tick(&rt->color_cal, now_ms);
    if ((!prev_hw_br && rt->color_cal.has_hw_bright) ||
        (rt->color_cal.has_hw_bright && prev_br_lv != rt->color_cal.active_bright)) {
        zvp_logf("[cal] 延迟同步原生亮度 -> %s (lvl=%u en=%d)",
                 zvp_cal_bright_label(rt->color_cal.active_bright, true),
                 (unsigned)rt->color_cal.active_bright,
                 rt->color_cal.enabled ? 1 : 0);
    }
    if (rt->color_cal.reapply_count != prev_cal_reapply) {
        zvp_logf("[cal] 延迟就绪补刷完成 (#%u src=%u patched=%d stage=%u)",
                 (unsigned)rt->color_cal.reapply_count,
                 (unsigned)rt->color_cal.src_active_count,
                 rt->color_cal.src_patched ? 1 : 0,
                 (unsigned)rt->color_cal.boot_reapply_stage);
    }
    return false;
}

static bool mod_color_cal_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    if (rt->wake_quiet_until_ms == 0u || now_ms >= rt->wake_quiet_until_ms + ZVP_WAKE_EXTRA_SETTLE_MS) {
        if (__atomic_load_n(&rt->input.false_color_toggle_seq, __ATOMIC_ACQUIRE) != rt->handled_false_color_seq) {
            return true;
        }
        if (rt->cal_resume_pending && (rt->cal_resume_next_ms == 0u || now_ms >= rt->cal_resume_next_ms)) {
            return true;
        }
        if (!rt->cal_boot_lv_done && __atomic_load_n(&rt->cal_rearm_pending, __ATOMIC_ACQUIRE)) {
            return true;
        }
    }
    return zvp_color_cal_needs_fast_tick(&rt->color_cal);
}

static void mod_color_cal_resume(zvp_runtime_t *rt, const char *reason)
{
    rt->cal_resume_pending = true;
    rt->cal_resume_retries = 0u;
    rt->cal_resume_wait_since_ms = 0u;
    rt->cal_resume_next_ms = 0u;
    snprintf(rt->cal_resume_reason, sizeof(rt->cal_resume_reason), "%s",
             reason ? reason : "?");
}

static int mod_color_cal_reset_factory(zvp_runtime_t *rt)
{
    rt->cal_resume_pending = false;
    rt->cal_resume_reason[0] = '\0';
    rt->cal_resume_retries = 0u;
    rt->cal_resume_wait_since_ms = 0u;
    rt->cal_resume_next_ms = 0u;
    return zvp_color_cal_shutdown_reset(&rt->color_cal, true);
}

static void mod_color_cal_shutdown(zvp_runtime_t *rt)
{
    (void)zvp_color_cal_shutdown_reset(&rt->color_cal, false);
}

static const zvp_module_t k_mod_color_cal = {
    .name            = "color_cal",
    .init            = mod_color_cal_init,
    .boot_activate   = mod_color_cal_boot_activate,
    .tick            = mod_color_cal_tick,
    .needs_fast_tick = mod_color_cal_needs_fast_tick,
    .on_resume       = mod_color_cal_resume,
    .reset_factory   = mod_color_cal_reset_factory,
    .shutdown        = mod_color_cal_shutdown,
};
#endif /* ZVP_FEAT_COLOR_CAL */

static int mod_input_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    zvp_input_init(&rt->input, c1_code);
#if ZVP_FEAT_ZOOM_LEVER
    rt->handled_zoom_focus_far_seq = __atomic_load_n(&rt->input.zoom_focus_far_req_seq, __ATOMIC_ACQUIRE);
    rt->handled_zoom_focus_near_seq = __atomic_load_n(&rt->input.zoom_focus_near_req_seq, __ATOMIC_ACQUIRE);
    rt->zoom_focus_last_drive_ms = 0u;
    rt->zoom_focus_pending_dir = 0u;
    rt->zoom_focus_warned_hold = false;
    rt->zoom_focus_hud_until_ms = 0u;
    rt->zoom_focus_hud_dist = 0;
    rt->zoom_focus_hud_dist_valid = false;
    rt->zoom_focus_hud_state = 0u;
    rt->zoom_focus_hud_err = 0;
    rt->zoom_focus_post_pending = false;
    rt->zoom_focus_hold_steps = 0u;
    rt->zoom_focus_hold_start_fd = 0;
    rt->zoom_focus_last_hud_sync_ms = 0u;
    rt->rack_hud_visible = false;
    rt->rack_a_valid = false;
    rt->rack_b_valid = false;
    rt->rack_a_fd = 0;
    rt->rack_b_fd = 0;
    rt->rack_a_mb = 0;
    rt->rack_b_mb = 0;
    rt->rack_running = false;
    rt->rack_target = 0u;
    rt->rack_last_target = 0u;
    rt->rack_last_dir = 0u;
    rt->rack_speed = 1u; /* Slower */
    rt->rack_state = 0u;
    rt->rack_err = 0;
    rt->rack_stall_cnt = 0u;
    rt->rack_steps = 0u;
    rt->rack_handled_toggle_seq = __atomic_load_n(&rt->input.zoom_rack_toggle_seq, __ATOMIC_ACQUIRE);
    rt->rack_start_fd = 0;
    rt->rack_last_fd = 0;
    rt->rack_last_mb = 0;
    rt->rack_live_fd = 0;
    rt->rack_live_fm = 0;
    rt->rack_live_mb = 0;
    rt->rack_live_elec = false;
    rt->rack_live_fm_valid = false;
    rt->rack_live_fd_valid = false;
    rt->rack_live_mb_valid = false;
    rt->rack_post_pending = false;
    rt->rack_start_ms = 0u;
    rt->rack_last_move_ms = 0u;
    rt->rack_last_drive_ms = 0u;
    rt->rack_last_poll_ms = 0u;
    rt->rack_msg_until_ms = 0u;
#endif
    return 0;
}

#if ZVP_FEAT_ZOOM_LEVER
static void rack_poll_live(zvp_runtime_t *rt, uint64_t now_ms)
{
    if (!rt) return;
    rt->rack_last_poll_ms = now_ms;
#if !defined(ZVP_HOST_TEST)
    uint32_t fx10 = 0u;
    (void)zvp_bridge_read_lens_focus_state(&fx10, &rt->rack_live_elec,
                                           &rt->rack_live_fm_valid, &rt->rack_live_fm,
                                           &rt->rack_live_fd_valid, &rt->rack_live_fd,
                                           &rt->rack_live_mb_valid, &rt->rack_live_mb);
#endif
}

void zvp_rack_stop(zvp_runtime_t *rt, uint8_t reason_state)
{
    if (!rt) return;
    rt->rack_running = false;
    rt->rack_state = reason_state;
    rt->rack_stall_cnt = 0u;
    if (reason_state != 0u) {
        rt->rack_msg_until_ms = zvp_monotonic_ms() + 1800u;
    }
    zvp_ui_refresh(&rt->ui);
    zvp_ui_sync_overlay(&rt->ui);
}

void zvp_rack_set_point(zvp_runtime_t *rt, bool is_b)
{
    if (!rt) return;
    uint64_t now_ms = zvp_monotonic_ms();
    if (rt->rack_running) {
        zvp_rack_stop(rt, 0u);
    }
    rack_poll_live(rt, now_ms);
    if (!rt->rack_live_elec && !rt->rack_live_fm_valid) {
        rt->rack_state = 4u;
        rt->rack_msg_until_ms = now_ms + 1800u;
        zvp_ui_refresh(&rt->ui);
        zvp_ui_sync_overlay(&rt->ui);
        return;
    }
    if (rt->rack_live_fm_valid && rt->rack_live_fm != 1) {
        rt->rack_state = 3u;
        rt->rack_msg_until_ms = now_ms + 1800u;
        zvp_ui_refresh(&rt->ui);
        zvp_ui_sync_overlay(&rt->ui);
        return;
    }
    if (!rt->rack_live_fd_valid || rt->rack_live_fd <= 0) {
        rt->rack_state = 4u;
        rt->rack_msg_until_ms = now_ms + 1800u;
        zvp_ui_refresh(&rt->ui);
        zvp_ui_sync_overlay(&rt->ui);
        return;
    }
    if (is_b) {
        rt->rack_b_valid = true;
        rt->rack_b_fd = rt->rack_live_fd;
        rt->rack_b_mb = rt->rack_live_mb;
    } else {
        rt->rack_a_valid = true;
        rt->rack_a_fd = rt->rack_live_fd;
        rt->rack_a_mb = rt->rack_live_mb;
    }
    rt->rack_state = 0u;
    zvp_logf("[rack] set %s fd=%d mb=%d", is_b ? "B" : "A",
             (int)rt->rack_live_fd, (int)rt->rack_live_mb);
    zvp_ui_refresh(&rt->ui);
    zvp_ui_sync_overlay(&rt->ui);
}

void zvp_rack_cycle_speed(zvp_runtime_t *rt)
{
    if (!rt) return;
    rt->rack_speed = (uint8_t)((zvp_input_clamp_zoom_focus_speed(rt->rack_speed) + 1u) % 5u);
    zvp_runtime_save_prefs();
    zvp_ui_refresh(&rt->ui);
    zvp_ui_sync_overlay(&rt->ui);
}

void zvp_rack_trigger_pull(zvp_runtime_t *rt, uint8_t target)
{
    if (!rt) return;
    uint64_t now_ms = zvp_monotonic_ms();
    if (rt->rack_running && target == 0u) {
        zvp_rack_stop(rt, 0u);
        return;
    }
    rack_poll_live(rt, now_ms);
    if (!rt->rack_live_elec && !rt->rack_live_fm_valid) {
        zvp_rack_stop(rt, 4u);
        return;
    }
    if (rt->rack_live_fm_valid && rt->rack_live_fm != 1) {
        zvp_rack_stop(rt, 3u);
        return;
    }
    if (!rt->rack_live_fd_valid || rt->rack_live_fd <= 0) {
        zvp_rack_stop(rt, 4u);
        return;
    }

    uint8_t want = target;
    if (want == 0u) {
        if (!rt->rack_a_valid || !rt->rack_b_valid) {
            zvp_rack_stop(rt, 7u);
            return;
        }
        if (rt->rack_last_target == 2u) {
            want = 1u;
        } else if (rt->rack_last_target == 1u) {
            want = 2u;
        } else {
            int64_t da = (int64_t)rt->rack_a_fd - (int64_t)rt->rack_live_fd;
            int64_t db = (int64_t)rt->rack_b_fd - (int64_t)rt->rack_live_fd;
            if (da < 0) da = -da;
            if (db < 0) db = -db;
            want = (db >= da) ? 2u : 1u;
        }
    }
    if ((want == 1u && !rt->rack_a_valid) || (want == 2u && !rt->rack_b_valid)) {
        zvp_rack_stop(rt, 7u);
        return;
    }

    int32_t t_fd = (want == 1u) ? rt->rack_a_fd : rt->rack_b_fd;
    rt->rack_running = true;
    rt->rack_target = want;
    rt->rack_last_target = want;
    rt->rack_state = 1u;
    rt->rack_err = 0;
    rt->rack_stall_cnt = 0u;
    rt->rack_steps = 0u;
    rt->rack_start_fd = rt->rack_live_fd;
    rt->rack_last_fd = rt->rack_live_fd;
    rt->rack_last_mb = rt->rack_live_mb;
    rt->rack_post_pending = false;
    rt->rack_start_ms = now_ms;
    rt->rack_last_move_ms = now_ms;
    rt->rack_last_drive_ms = 0u;
    rt->rack_msg_until_ms = now_ms + 30000u;
    rt->rack_last_dir = (t_fd >= rt->rack_live_fd) ? 1u : 2u;
    zvp_logf("[rack] start -> %s cur=%d target=%d spd=%u",
             (want == 1u) ? "A" : "B", (int)rt->rack_live_fd, (int)t_fd, (unsigned)rt->rack_speed);
    zvp_ui_refresh(&rt->ui);
    zvp_ui_sync_overlay(&rt->ui);
}
#endif /* ZVP_FEAT_ZOOM_LEVER */

static bool mod_input_tick(zvp_runtime_t *rt, uint64_t now_ms,
                           bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_ui_refresh;
    (void)out_need_overlay_sync;
#if ZVP_FEAT_ZOOM_LEVER && !defined(ZVP_HOST_TEST)
    if (!rt) {
        return false;
    }
    uint32_t far_seq = __atomic_load_n(&rt->input.zoom_focus_far_req_seq, __ATOMIC_ACQUIRE);
    uint32_t near_seq = __atomic_load_n(&rt->input.zoom_focus_near_req_seq, __ATOMIC_ACQUIRE);
    bool far_held = __atomic_load_n(&rt->input.zoom_focus_far_held, __ATOMIC_ACQUIRE) != 0u;
    bool near_held = __atomic_load_n(&rt->input.zoom_focus_near_held, __ATOMIC_ACQUIRE) != 0u;
    uint32_t rack_seq = __atomic_load_n(&rt->input.zoom_rack_toggle_seq, __ATOMIC_ACQUIRE);

    bool blocked = zvp_runtime_is_power_quiescing() || !rt->guard_cleared ||
                   (rt->wake_quiet_until_ms != 0u &&
                    now_ms < rt->wake_quiet_until_ms + ZVP_WAKE_EXTRA_SETTLE_MS) ||
                   rt->input.menu_visible || rt->input.lut_drawer_open ||
                   rt->input.playback_active
#if ZVP_FEAT_FOCUS_BRACKET
                   || zvp_fb_is_running(&rt->fb)
#endif
                   ;
    if (blocked) {
        rt->handled_zoom_focus_far_seq = far_seq;
        rt->handled_zoom_focus_near_seq = near_seq;
        rt->rack_handled_toggle_seq = rack_seq;
        rt->zoom_focus_pending_dir = 0u;
        rt->zoom_focus_warned_hold = false;
        rt->zoom_focus_post_pending = false;
        if (rt->rack_running) {
            rt->rack_running = false;
            rt->rack_state = 0u;
            rt->rack_msg_until_ms = 0u;
            if (out_need_ui_refresh) *out_need_ui_refresh = true;
            if (out_need_overlay_sync) *out_need_overlay_sync = true;
        }
        if (rt->zoom_focus_hud_until_ms != 0u) {
            rt->zoom_focus_hud_until_ms = 0u;
            rt->zoom_focus_hud_state = 0u;
            if (out_need_overlay_sync) *out_need_overlay_sync = true;
        }
        return false;
    }

    /* 一键触发 A<->B 拉焦 */
    if (rack_seq != rt->rack_handled_toggle_seq) {
        rt->rack_handled_toggle_seq = rack_seq;
        zvp_rack_trigger_pull(rt, 0u);
        if (out_need_ui_refresh) *out_need_ui_refresh = true;
        if (out_need_overlay_sync) *out_need_overlay_sync = true;
    }

    /* 用户主动拨动手动对焦拨杆时立即礼让中止自动拉焦 */
    if (rt->rack_running &&
        (far_held || near_held ||
         far_seq != rt->handled_zoom_focus_far_seq ||
         near_seq != rt->handled_zoom_focus_near_seq)) {
        rt->rack_running = false;
        rt->rack_state = 0u;
        rt->rack_msg_until_ms = 0u;
        if (out_need_ui_refresh) *out_need_ui_refresh = true;
        if (out_need_overlay_sync) *out_need_overlay_sync = true;
    }

    /* 自动提示窗超时关闭 */
    if (!rt->rack_running && rt->rack_msg_until_ms != 0u && now_ms >= rt->rack_msg_until_ms) {
        rt->rack_msg_until_ms = 0u;
        if (rt->rack_state != 0u) {
            rt->rack_state = 0u;
            if (out_need_ui_refresh) *out_need_ui_refresh = true;
        }
        if (out_need_overlay_sync) *out_need_overlay_sync = true;
    }

    /* 停止后等待 220ms 刷新一次稳态距离，确保屏幕上最终停稳数值精确 */
    if (!rt->rack_running && rt->rack_post_pending &&
        rt->rack_last_drive_ms != 0u && now_ms >= rt->rack_last_drive_ms &&
        (now_ms - rt->rack_last_drive_ms) >= 220u) {
        rt->rack_post_pending = false;
        rack_poll_live(rt, now_ms);
        if (rt->rack_hud_visible && out_need_ui_refresh) *out_need_ui_refresh = true;
        if (out_need_overlay_sync) *out_need_overlay_sync = true;
    }

    /* A-B Rack Focus 闭环步进引擎 */
    if (rt->rack_running) {
        uint32_t rack_gap = zvp_rack_step_gap_ms(rt->rack_speed);
        if (rt->rack_last_drive_ms == 0u ||
            (now_ms >= rt->rack_last_drive_ms && (now_ms - rt->rack_last_drive_ms) >= rack_gap)) {
            rack_poll_live(rt, now_ms);
            if (!rt->rack_live_elec && !rt->rack_live_fm_valid) {
                rt->rack_running = false;
                rt->rack_state = 4u;
                rt->rack_msg_until_ms = now_ms + 1800u;
                if (out_need_ui_refresh) *out_need_ui_refresh = true;
                if (out_need_overlay_sync) *out_need_overlay_sync = true;
                return false;
            }
            if (rt->rack_live_fm_valid && rt->rack_live_fm != 1) {
                rt->rack_running = false;
                rt->rack_state = 3u;
                rt->rack_msg_until_ms = now_ms + 1800u;
                if (out_need_ui_refresh) *out_need_ui_refresh = true;
                if (out_need_overlay_sync) *out_need_overlay_sync = true;
                return false;
            }
            if (rt->rack_start_ms != 0u && now_ms >= rt->rack_start_ms &&
                (now_ms - rt->rack_start_ms) >= 30000u) {
                rt->rack_running = false;
                rt->rack_state = 5u;
                rt->rack_post_pending = true;
                rt->rack_msg_until_ms = now_ms + 1800u;
                zvp_logf("[rack] timeout steps=%u fd=%d",
                         (unsigned)rt->rack_steps, (int)rt->rack_live_fd);
                if (out_need_ui_refresh) *out_need_ui_refresh = true;
                if (out_need_overlay_sync) *out_need_overlay_sync = true;
                return false;
            }

            int32_t t_fd = (rt->rack_target == 1u) ? rt->rack_a_fd : rt->rack_b_fd;
            uint8_t step_dir = 0u;
            int step_drv = 0;
            int ev = zvp_rack_eval_step(t_fd, rt->rack_live_fd, rt->rack_start_fd,
                                        rt->rack_speed, &step_dir, &step_drv);
            if (ev != 0) {
                rt->rack_running = false;
                rt->rack_state = (ev == 1) ? 2u : 6u;
                rt->rack_post_pending = true;
                rt->rack_msg_until_ms = now_ms + 1800u;
                zvp_logf("[rack] %s target=%s(%d) cur=%d steps=%u",
                         (ev == 1) ? "arrived" : "invalid",
                         (rt->rack_target == 1u) ? "A" : "B",
                         (int)t_fd, (int)rt->rack_live_fd, (unsigned)rt->rack_steps);
                if (out_need_ui_refresh) *out_need_ui_refresh = true;
                if (out_need_overlay_sync) *out_need_overlay_sync = true;
                return false;
            }

            if (rt->rack_steps > 0u) {
                bool moved = (rt->rack_live_fd != rt->rack_last_fd) ||
                             (rt->rack_live_mb_valid && rt->rack_live_mb != rt->rack_last_mb);
                if (moved) {
                    rt->rack_last_fd = rt->rack_live_fd;
                    rt->rack_last_mb = rt->rack_live_mb;
                    rt->rack_last_move_ms = now_ms;
                    rt->rack_stall_cnt = 0u;
                } else {
                    rt->rack_stall_cnt++;
                    uint64_t idle_ms = (rt->rack_last_move_ms != 0u && now_ms >= rt->rack_last_move_ms)
                                           ? (now_ms - rt->rack_last_move_ms)
                                           : 0u;
                    if (rt->rack_steps >= 8u && idle_ms >= 2500u) {
                        rt->rack_running = false;
                        rt->rack_state = 5u;
                        rt->rack_post_pending = true;
                        rt->rack_msg_until_ms = now_ms + 1800u;
                        zvp_logf("[rack] stall idle=%llums target=%s(%d) cur=%d steps=%u",
                                 (unsigned long long)idle_ms,
                                 (rt->rack_target == 1u) ? "A" : "B",
                                 (int)t_fd, (int)rt->rack_live_fd, (unsigned)rt->rack_steps);
                        if (out_need_ui_refresh) *out_need_ui_refresh = true;
                        if (out_need_overlay_sync) *out_need_overlay_sync = true;
                        return false;
                    }
                }
            }

            int native_rc = 0;
            int rc = zvp_bridge_focus_drive_step(step_dir == 1u, step_drv, &native_rc);
            rt->rack_last_drive_ms = now_ms;
            rt->rack_msg_until_ms = now_ms + 1800u;
            if (rc == 0 && native_rc == 0) {
                rt->rack_steps++;
                rt->rack_last_dir = step_dir;
            } else {
                rt->rack_running = false;
                rt->rack_state = 6u;
                rt->rack_err = (native_rc != 0) ? native_rc : rc;
                zvp_logf("[rack] drive err native_rc=%d rc=%d", native_rc, rc);
            }
            if (rt->rack_hud_visible && out_need_ui_refresh) *out_need_ui_refresh = true;
            if (out_need_overlay_sync) *out_need_overlay_sync = true;
        }
        return false;
    }

    /* 浮窗可见且空闲时每 220ms 刷新一次实时对焦距离读数 */
    if (rt->rack_hud_visible &&
        (rt->rack_last_poll_ms == 0u ||
         (now_ms >= rt->rack_last_poll_ms && (now_ms - rt->rack_last_poll_ms) >= 220u))) {
        int32_t old_fd = rt->rack_live_fd;
        int32_t old_fm = rt->rack_live_fm;
        bool old_fdv = rt->rack_live_fd_valid;
        rack_poll_live(rt, now_ms);
        if ((old_fd != rt->rack_live_fd || old_fm != rt->rack_live_fm ||
             old_fdv != rt->rack_live_fd_valid) && out_need_ui_refresh) {
            *out_need_ui_refresh = true;
        }
    }

    if (rt->zoom_focus_post_pending && rt->zoom_focus_last_drive_ms != 0u &&
        now_ms >= rt->zoom_focus_last_drive_ms &&
        (now_ms - rt->zoom_focus_last_drive_ms) >= 240u) {
        rt->zoom_focus_post_pending = false;
        uint32_t s_fx10 = 0u;
        bool s_elec = false, s_fmv = false, s_fdv = false, s_mbv = false;
        int32_t s_fm = 0, s_fd = 0, s_mb = 0;
        (void)zvp_bridge_read_lens_focus_state(&s_fx10, &s_elec, &s_fmv, &s_fm,
                                               &s_fdv, &s_fd, &s_mbv, &s_mb);
        if (s_fdv) {
            rt->zoom_focus_hud_dist = s_fd;
            rt->zoom_focus_hud_dist_valid = true;
            if (out_need_overlay_sync) *out_need_overlay_sync = true;
        }
        if (!far_held && !near_held) {
            zvp_logf("[zfocus] settled steps=%u fd=%d->%d(v=%d) fm=%d(v=%d) mf=%d",
                     (unsigned)rt->zoom_focus_hold_steps,
                     (int)rt->zoom_focus_hold_start_fd,
                     (int)s_fd, s_fdv ? 1 : 0, (int)s_fm, s_fmv ? 1 : 0, (int)s_mb);
            rt->zoom_focus_hold_steps = 0u;
        }
    }

    if (far_seq != rt->handled_zoom_focus_far_seq) {
        rt->handled_zoom_focus_far_seq = far_seq;
        rt->zoom_focus_pending_dir = 1u;
        rt->zoom_focus_warned_hold = false;
        rt->zoom_focus_hold_steps = 0u;
    }
    if (near_seq != rt->handled_zoom_focus_near_seq) {
        rt->handled_zoom_focus_near_seq = near_seq;
        rt->zoom_focus_pending_dir = 2u;
        rt->zoom_focus_warned_hold = false;
        rt->zoom_focus_hold_steps = 0u;
    }

    uint8_t dir = rt->zoom_focus_pending_dir;
    if (dir == 0u) {
        if (far_held && !near_held) {
            dir = 1u;
        } else if (near_held && !far_held) {
            dir = 2u;
        } else {
            rt->zoom_focus_warned_hold = false;
            if (rt->zoom_focus_hud_until_ms != 0u && now_ms >= rt->zoom_focus_hud_until_ms) {
                rt->zoom_focus_hud_until_ms = 0u;
                rt->zoom_focus_hud_state = 0u;
                if (out_need_overlay_sync) *out_need_overlay_sync = true;
            }
            return false;
        }
    }

    uint32_t step_gap_ms = zvp_zoom_focus_step_gap_ms(rt->input.zoom_focus_speed);
    if (rt->zoom_focus_last_drive_ms != 0u &&
        now_ms >= rt->zoom_focus_last_drive_ms &&
        (now_ms - rt->zoom_focus_last_drive_ms) < step_gap_ms) {
        return false;
    }

    rt->zoom_focus_pending_dir = 0u;

    bool first_step = (rt->zoom_focus_hold_steps == 0u);
    bool sample_now = first_step ||
                      rt->zoom_focus_last_hud_sync_ms == 0u ||
                      (now_ms >= rt->zoom_focus_last_hud_sync_ms &&
                       (now_ms - rt->zoom_focus_last_hud_sync_ms) >= 180u);

    uint32_t fx10 = 0u;
    bool has_elec = false;
    bool fm_valid = false;
    int32_t fm = 0;
    bool fd_valid = rt->zoom_focus_hud_dist_valid;
    int32_t fd = rt->zoom_focus_hud_dist;
    bool mb_valid = false;
    int32_t mb = 0;
    if (sample_now) {
        rt->zoom_focus_last_hud_sync_ms = now_ms;
        (void)zvp_bridge_read_lens_focus_state(&fx10, &has_elec, &fm_valid, &fm,
                                               &fd_valid, &fd, &mb_valid, &mb);
        if (!has_elec && !fm_valid) {
            rt->zoom_focus_hud_state = 4u;
            rt->zoom_focus_hud_until_ms = now_ms + 1800u;
            if (out_need_overlay_sync) *out_need_overlay_sync = true;
            if (!rt->zoom_focus_warned_hold) {
                rt->zoom_focus_warned_hold = true;
                zvp_logf("[zfocus] skip dir=%s: no electronic lens", (dir == 1u) ? "FAR" : "NEAR");
            }
            return false;
        }
        /* 仅在原厂明确回报非 MF（例如 AF mode=2）时拒绝驱动；valid=0（如切录像态/瞬态）仍放行尝试 */
        if (fm_valid && fm != 1) {
            rt->zoom_focus_hud_state = 3u;
            rt->zoom_focus_hud_until_ms = now_ms + 1800u;
            if (out_need_overlay_sync) *out_need_overlay_sync = true;
            if (!rt->zoom_focus_warned_hold) {
                rt->zoom_focus_warned_hold = true;
                zvp_logf("[zfocus] skip dir=%s: requires MF mode (mode=%d valid=1)",
                         (dir == 1u) ? "FAR" : "NEAR", (int)fm);
            }
            return false;
        }
    }

    int spd = zvp_zoom_focus_drive_speed_for_preset(rt->input.zoom_focus_speed);
    int native_rc = 0;
    int rc = zvp_bridge_focus_drive_step(dir == 1u, spd, &native_rc);
    rt->zoom_focus_last_drive_ms = now_ms;
    rt->zoom_focus_hud_until_ms = now_ms + 1800u;
    if (sample_now) {
        rt->zoom_focus_hud_dist = fd;
        rt->zoom_focus_hud_dist_valid = fd_valid;
    }
    if (rc == 0 && native_rc == 0) {
        if (rt->zoom_focus_hold_steps == 0u) {
            rt->zoom_focus_hold_start_fd = fd;
        }
        rt->zoom_focus_hold_steps++;
        rt->zoom_focus_hud_state = dir;
        rt->zoom_focus_hud_err = 0;
        rt->zoom_focus_post_pending = true;
    } else {
        rt->zoom_focus_hud_state = 5u;
        rt->zoom_focus_hud_err = (native_rc != 0) ? native_rc : rc;
        rt->zoom_focus_post_pending = false;
    }
    if ((sample_now || rc != 0 || native_rc != 0) && out_need_overlay_sync) {
        *out_need_overlay_sync = true;
    }
    if (!rt->zoom_focus_warned_hold || rc != 0 || native_rc != 0) {
        rt->zoom_focus_warned_hold = true;
        zvp_logf("[zfocus] FocusDrive dir=%s spd=%d gap=%u fm=%d(v=%d) pre_fd=%d(v=%d) mf=%d native_rc=%d rc=%d",
                 (dir == 1u) ? "FAR" : "NEAR", spd, (unsigned)step_gap_ms,
                 (int)fm, fm_valid ? 1 : 0, (int)fd, fd_valid ? 1 : 0, (int)mb, native_rc, rc);
    }
#else
    (void)rt;
    (void)now_ms;
#endif
    return false;
}

static void mod_input_power_quiesce(zvp_runtime_t *rt)
{
    if (!rt) return;
    __atomic_store_n(&rt->input.zoom_focus_far_held, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&rt->input.zoom_focus_near_held, 0u, __ATOMIC_RELEASE);
    rt->input.zoom_w_is_down = false;
    rt->input.zoom_t_is_down = false;
#if ZVP_FEAT_ZOOM_LEVER
    rt->zoom_focus_pending_dir = 0u;
    rt->zoom_focus_warned_hold = false;
    rt->zoom_focus_hud_until_ms = 0u;
    rt->zoom_focus_hud_state = 0u;
    rt->zoom_focus_post_pending = false;
    rt->rack_running = false;
    rt->rack_state = 0u;
    rt->rack_msg_until_ms = 0u;
#endif
}

static bool mod_input_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    (void)now_ms;
#if ZVP_FEAT_ZOOM_LEVER
    if (__atomic_load_n(&rt->input.zoom_focus_far_held, __ATOMIC_ACQUIRE) != 0u ||
        __atomic_load_n(&rt->input.zoom_focus_near_held, __ATOMIC_ACQUIRE) != 0u ||
        rt->zoom_focus_pending_dir != 0u ||
        rt->zoom_focus_post_pending ||
        rt->rack_running ||
        __atomic_load_n(&rt->input.zoom_focus_far_req_seq, __ATOMIC_ACQUIRE) != rt->handled_zoom_focus_far_seq ||
        __atomic_load_n(&rt->input.zoom_focus_near_req_seq, __ATOMIC_ACQUIRE) != rt->handled_zoom_focus_near_seq ||
        __atomic_load_n(&rt->input.zoom_rack_toggle_seq, __ATOMIC_ACQUIRE) != rt->rack_handled_toggle_seq) {
        return true;
    }
#endif
    for (int i = 0; i < (int)ZVP_RK_COUNT; ++i) {
        if (rt->input.remap_state.down[i]) {
            return true;
        }
    }
    return zvp_input_has_active_overlay(&rt->input) ||
           rt->input.c1_is_down || rt->input.fn_is_down || rt->input.del_is_down ||
           zvp_input_center_pending(&rt->input) ||
           rt->input.mode_dial_w.down || rt->input.mode_dial_t.down;
}

static int mod_input_reset_factory(zvp_runtime_t *rt)
{
    zvp_input_set_c1_mode(&rt->input, ZVP_C1_MODE_SHORT_EXCLUSIVE);
    zvp_input_set_zoom_map(&rt->input, ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_STOCK);
    zvp_input_set_zoom_focus_speed(&rt->input, 1u);
#if ZVP_FEAT_ZOOM_LEVER
    rt->rack_speed = 1u;
    rt->rack_hud_visible = false;
    rt->rack_running = false;
    rt->rack_a_valid = false;
    rt->rack_b_valid = false;
    rt->rack_state = 0u;
    rt->rack_msg_until_ms = 0u;
#endif
    zvp_input_set_safety_hotkey(&rt->input, 0u);
    int zoom_rc = zvp_runtime_sync_zoom_backup();
    zvp_input_set_auto_flip(&rt->input, true);
    zvp_input_set_edge_swipe_enabled(&rt->input, true);
    zvp_input_set_pose_edge_swipe_enabled(&rt->input, true);
    zvp_input_set_skip_sq_enabled(&rt->input, false);
    zvp_key_remap_reset(&rt->input.remap_cfg);
    memset(&rt->input.remap_state, 0, sizeof(rt->input.remap_state));
    rt->input.combo_fn_held = false;
    rt->input.combo_fn_used = false;
    rt->input.combo_fn_press_ms = 0u;
    memset(rt->input.combo_key_fired, 0, sizeof(rt->input.combo_key_fired));
    memset(rt->input.combo_key_main_down, 0, sizeof(rt->input.combo_key_main_down));
    memset(rt->input.combo_key_aux_down, 0, sizeof(rt->input.combo_key_aux_down));
    rt->input.combo_drop_fn_defer = false;
    rt->input.remap_replay_use_current = false;
    __atomic_store_n(&rt->input.mode_dial_open_request, false, __ATOMIC_RELEASE);
#if ZVP_FEAT_PALETTE
    zvp_input_set_fn_long_mode(&rt->input, ZVP_FN_LONG_PALETTE);
#else
    zvp_input_set_fn_long_mode(&rt->input, ZVP_FN_LONG_OFF);
#endif
    /* 虚拟模式拨盘：恢复默认（W 逆时针 / T 顺时针、中央键长按交还原厂） */
    rt->input.dial_reverse = false;
    rt->input.dial_center_enabled = false;
    zvp_input_set_center_ready(&rt->input, false);
#if ZVP_FEAT_NATIVE_TOUCH
    rt->native_menu_touch_enabled = false;
    zvp_menu_touch_uninstall();
#endif
#if ZVP_FEAT_PB_FOCUS
    rt->pb_focus_enabled = true;
    zvp_pb_focus_set_enabled(true);
    zvp_pb_focus_uninstall_hook();
#endif
    return zoom_rc;
}

#if ZVP_ENABLE_RAW14_PATCH
static int mod_raw14_patch_reset_factory(zvp_runtime_t *rt)
{
    zvp_raw14_patch_defaults(&rt->raw14);
    (void)zvp_raw14_patch_restore();
    return 0;
}

static void mod_raw14_patch_shutdown(zvp_runtime_t *rt)
{
    (void)rt;
    (void)zvp_raw14_patch_restore();
}

static const zvp_module_t k_mod_raw14_patch = {
    .name          = "raw14patch",
    .reset_factory = mod_raw14_patch_reset_factory,
    .shutdown      = mod_raw14_patch_shutdown,
};
#endif /* ZVP_ENABLE_RAW14_PATCH */

#if ZVP_ENABLE_AWB_PATCH
static int mod_awb_patch_reset_factory(zvp_runtime_t *rt)
{
    rt->awb_opt_enabled = false;
    (void)zvp_awb_patch_restore();
    return 0;
}

static void mod_awb_patch_shutdown(zvp_runtime_t *rt)
{
    (void)rt;
    (void)zvp_awb_patch_restore();
}

static const zvp_module_t k_mod_awb_patch = {
    .name          = "awbpatch",
    .reset_factory = mod_awb_patch_reset_factory,
    .shutdown      = mod_awb_patch_shutdown,
};
#endif /* ZVP_ENABLE_AWB_PATCH */

#if ZVP_NEED_IMG_CODEC && !defined(ZVP_HOST_TEST)
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
typedef uint32_t (*pb_fsys_mounts_t)(void);
typedef int      (*pb_fsys_first_t)(const char *pat, uint32_t attr, void *info);
typedef int      (*pb_fsys_next_t)(void *info);

typedef struct pb_jpg_entry {
    uint32_t key;
    char     name[64];
    char     path[ZVP_DEXP_PATH_MAX];
} pb_jpg_entry_t;

static int pb_jpg_entry_cmp_desc(const void *a, const void *b)
{
    const pb_jpg_entry_t *ea = (const pb_jpg_entry_t *)a;
    const pb_jpg_entry_t *eb = (const pb_jpg_entry_t *)b;
    if (ea->key != eb->key) {
        return (ea->key > eb->key) ? -1 : 1;
    }
    return strcmp(eb->name, ea->name);
}

/* 扫描 A:/B: 指定相对目录下的 .JPG（只读目录项不解码，按时间/文件名降序返回最新 max_cnt 张） */
static int hw_list_dir_jpgs(const char *rel_dir, char (*out_paths)[ZVP_DEXP_PATH_MAX], int max_cnt)
{
    if (!rel_dir || !rel_dir[0] || !out_paths || max_cnt <= 0) return 0;
    pb_fsys_mounts_t fn_m = (pb_fsys_mounts_t)dlsym(RTLD_DEFAULT, "Fsys_GetMountDrives");
    pb_fsys_first_t  fn_f = (pb_fsys_first_t)dlsym(RTLD_DEFAULT, "Fsys_FindFirst");
    pb_fsys_next_t   fn_n = (pb_fsys_next_t)dlsym(RTLD_DEFAULT, "Fsys_FindNext");
    if (!fn_f || !fn_n) return 0;
    uint32_t mounts = fn_m ? fn_m() : 1u;
    static const char k_drv[2] = { 'A', 'B' };
    uint8_t *fi = (uint8_t *)calloc(1u, 2088u);
    if (!fi) return 0;

    int cap = 128;
    int cnt = 0;
    pb_jpg_entry_t *arr = (pb_jpg_entry_t *)malloc((size_t)cap * sizeof(*arr));
    if (!arr) {
        free(fi);
        return 0;
    }

    zvp_hal_fsys_io_lock();
    for (int di = 0; di < 2; ++di) {
        if (fn_m && (mounts & (1u << di)) == 0u) continue;
        char pat[96];
        snprintf(pat, sizeof(pat), "%c:/%s/*.JPG", k_drv[di], rel_dir);
        memset(fi, 0, 2088u);
        if (fn_f(pat, 0x80u, fi) != 0) continue;
        do {
            const char *fname = NULL;
            memcpy(&fname, fi, sizeof(fname));
            uint8_t attr = fi[38u];
            uint64_t fsz = 0u;
            memcpy(&fsz, fi + 8u, 8u);
            if (!fname || !fname[0] || (attr & 0x18u) != 0u || fsz == 0u) continue;
            uint16_t mdate = 0u, mtime = 0u;
            memcpy(&mdate, fi + 20u, 2u);
            memcpy(&mtime, fi + 22u, 2u);
            uint32_t key = ((uint32_t)mdate << 16) | (uint32_t)mtime;
            if (cnt >= cap) {
                /* 防止超大卡无上限吃内存：最多收 2048 条再排序截断 */
                if (cap >= 2048) continue;
                int ncap = cap * 2;
                pb_jpg_entry_t *narr = (pb_jpg_entry_t *)realloc(arr, (size_t)ncap * sizeof(*arr));
                if (!narr) continue;
                arr = narr;
                cap = ncap;
            }
            arr[cnt].key = key;
            snprintf(arr[cnt].name, sizeof(arr[cnt].name), "%s", fname);
            snprintf(arr[cnt].path, sizeof(arr[cnt].path), "%c:/%s/%s", k_drv[di], rel_dir, fname);
            cnt++;
        } while (fn_n(fi) == 0);
    }
    zvp_hal_fsys_io_unlock();
    free(fi);

    if (cnt > 1) {
        qsort(arr, (size_t)cnt, sizeof(*arr), pb_jpg_entry_cmp_desc);
    }
    int out_n = (cnt < max_cnt) ? cnt : max_cnt;
    for (int i = 0; i < out_n; ++i) {
        snprintf(out_paths[i], ZVP_DEXP_PATH_MAX, "%s", arr[i].path);
    }
    free(arr);
    return out_n;
}

int zvp_hw_list_jpgs(char (*out_paths)[ZVP_DEXP_PATH_MAX], int max_cnt)
{
    return hw_list_dir_jpgs("DCIM/100MSDCF", out_paths, max_cnt);
}

int zvp_hw_list_dexp_jpgs(char (*out_paths)[ZVP_DEXP_PATH_MAX], int max_cnt)
{
    return hw_list_dir_jpgs("ZVP/DOUBLE", out_paths, max_cnt);
}

int zvp_hw_list_live_jpgs(char (*out_paths)[ZVP_DEXP_PATH_MAX], int max_cnt)
{
    return hw_list_dir_jpgs("ZVP/LIVE", out_paths, max_cnt);
}

static int pb_plat_list_jpgs(char (*out_paths)[ZVP_DEXP_PATH_MAX], int max_cnt)
{
    return zvp_hw_list_jpgs(out_paths, max_cnt);
}

static bool pb_plat_find_latest_jpg(char *out_path, size_t cap)
{
    if (!out_path || cap < 32u) return false;
    char tmp[1][ZVP_DEXP_PATH_MAX];
    if (zvp_hw_list_jpgs(tmp, 1) > 0 && tmp[0][0]) {
        snprintf(out_path, cap, "%s", tmp[0]);
        return true;
    }
    return false;
}

static bool pb_plat_is_dexp_active(void)
{
#if ZVP_FEAT_DOUBLE_EXP
    zvp_runtime_t *rt = zvp_runtime_get();
    return rt ? zvp_dexp_is_active(&rt->dexp) : false;
#else
    return false;
#endif
}

static void pb_plat_log(const char *msg)
{
    if (msg) zvp_logf("%s", msg);
}

/* ============================================================================
 * BIONZ X 硬件 JPEG 解码（libmpr.so + 0x374540，零补丁直调 + 3 官方专属 DMM 池）
 *   - 必须使用 flag=1 并通过 +0x3705cc 注册独立回调（否则 flag=0 会误调原厂回放器
 *     [0xce31c4] 并导致全局锁 0xce32f0 死锁！）
 *   - 回调返回后 libmpr 才会 unlock 0xce32f0，故必须严格等到 cb_done 再拷贝/释放 DMM
 *   - 0x000001e9: 512KB 输入 JPEG 池；0x000001ea: 1MB 大输入 JPEG 池
 *   - 0x00050b3f: 1920x1088x2 (0x3fc000) 输出 UYVY 4:2:2 packed 池
 *   - 0x000e0b00: 4KB SSYC 工作区池
 * ========================================================================== */
#define PB_HW_DEC_OFF         0x00374540u
#define PB_HW_SET_CB_OFF      0x003705ccu
#define PB_HW_CLR_CB_OFF      0x003705dcu
#define PB_HW_CB_SLOT_OFF     0x00ce31e4u
#define PB_HW_DMM_IN_512K     0x000001e9u
#define PB_HW_DMM_IN_1M       0x000001eau
#define PB_HW_DMM_OUT_UYVY    0x00050b3fu
#define PB_HW_DMM_WRK_SSYC    0x000e0b00u
#define PB_HW_EVT_DONE        0x00004001u
#define PB_HW_ERR_1           0x1600f301u
#define PB_HW_ERR_2           0x1600f201u

typedef int  (*pb_hw_dec_fn_t)(const void *pkt_7c, uint32_t flag);
typedef void (*pb_hw_cb_fn_t)(uint32_t evt, const void *msg);
typedef void (*pb_hw_set_cb_t)(pb_hw_cb_fn_t cb);
typedef void (*pb_hw_clr_cb_t)(void);

static pthread_mutex_t s_pb_hw_dec_mu = PTHREAD_MUTEX_INITIALIZER;
static uint32_t        s_pb_hw_dec_seq = 0x2100u;
static volatile bool   s_pb_hw_dec_tripped = false;
static volatile int    s_pb_hw_cb_done = 0;
static volatile uint32_t s_pb_hw_cb_evt = 0u;
static volatile uint32_t s_pb_hw_cb_err = 0u;

static void pb_hw_dec_cb(uint32_t evt, const void *msg)
{
    uint32_t err = 0u;
    if (msg) {
        memcpy(&err, (const uint8_t *)msg + 8u, 4u);
    }
    s_pb_hw_cb_evt = evt;
    s_pb_hw_cb_err = err;
    __atomic_store_n(&s_pb_hw_cb_done, 1, __ATOMIC_RELEASE);
}

static uint8_t *pb_hw_mmap_pa(uint32_t pa, size_t len)
{
    int mfd = open("/dev/mem", O_RDWR | O_SYNC);
    if (mfd < 0) return NULL;
    uint32_t page_pa = pa & ~0xFFFu;
    size_t off = (size_t)(pa - page_pa);
    void *va = mmap(NULL, off + len, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, (off_t)page_pa);
    close(mfd);
    if (va == MAP_FAILED) return NULL;
    return (uint8_t *)va + off;
}

static void pb_hw_munmap_pa(uint8_t *va, uint32_t pa, size_t len)
{
    if (!va) return;
    uint32_t page_pa = pa & ~0xFFFu;
    size_t off = (size_t)(pa - page_pa);
    munmap(va - off, off + len);
}

static uint64_t pb_hw_mono_us(void)
{
    int32_t ts32[2] = { 0, 0 };
    if (syscall(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC */, ts32) == 0) {
        return (uint64_t)(uint32_t)ts32[0] * 1000000ull + (uint64_t)((uint32_t)ts32[1] / 1000u);
    }
    return 0ull;
}

static int pb_plat_hw_decode_jpg_rgb(const uint8_t *jpg, size_t jpg_len,
                                     int out_max_w, int out_max_h,
                                     uint8_t **out_rgb, int *out_w, int *out_h)
{
    if (__atomic_load_n(&s_pb_hw_dec_tripped, __ATOMIC_ACQUIRE)) {
        return -1;
    }
    if (!jpg || jpg_len <= 4096u || jpg_len > 0x0fff00u || !out_rgb || !out_w || !out_h) {
        return -1;
    }
    if (zvp_hal_is_movie_recording()) {
        return -2;
    }

    zvp_dexp_jpeg_meta_t meta;
    memset(&meta, 0, sizeof(meta));
    if (zvp_dexp_parse_jpeg_meta(jpg, jpg_len, &meta) != 0 ||
        meta.width != 1920u || meta.height != 1080u) {
        return -3;
    }

    uintptr_t mpr_base = zvp_hal_find_module_base("libmpr.so");
    if (!mpr_base) {
        return -4;
    }
    static const uint8_t k_pro[8]    = { 0x2d, 0xe9, 0xf0, 0x4f, 0x91, 0xb0, 0x3c, 0x4b };
    static const uint8_t k_set_cb[4] = { 0x02, 0x4b, 0x80, 0xb5 };
    static const uint8_t k_clr_cb[4] = { 0x02, 0x4b, 0x00, 0x22 };
    uint8_t cur_pro[8], cur_set[4], cur_clr[4];
    if (zvp_hal_read_mem(mpr_base + PB_HW_DEC_OFF, cur_pro, 8u) != 0 ||
        memcmp(cur_pro, k_pro, 8u) != 0 ||
        zvp_hal_read_mem(mpr_base + PB_HW_SET_CB_OFF, cur_set, 4u) != 0 ||
        memcmp(cur_set, k_set_cb, 4u) != 0 ||
        zvp_hal_read_mem(mpr_base + PB_HW_CLR_CB_OFF, cur_clr, 4u) != 0 ||
        memcmp(cur_clr, k_clr_cb, 4u) != 0) {
        return -5;
    }
    pb_hw_dec_fn_t fn_dec    = (pb_hw_dec_fn_t)(uintptr_t)((mpr_base + PB_HW_DEC_OFF) | 1u);
    pb_hw_set_cb_t fn_set_cb = (pb_hw_set_cb_t)(uintptr_t)((mpr_base + PB_HW_SET_CB_OFF) | 1u);
    pb_hw_clr_cb_t fn_clr_cb = (pb_hw_clr_cb_t)(uintptr_t)((mpr_base + PB_HW_CLR_CB_OFF) | 1u);

    pthread_mutex_lock(&s_pb_hw_dec_mu);

    /* 若原厂正在使用 flag=1 回调槽，直接跳过并无缝回退软解 */
    uint32_t cur_cb = 0u;
    if (zvp_hal_read_mem(mpr_base + PB_HW_CB_SLOT_OFF, &cur_cb, 4u) != 0 || cur_cb != 0u) {
        pthread_mutex_unlock(&s_pb_hw_dec_mu);
        return -5;
    }

    uint64_t t_a0 = pb_hw_mono_us();
    uint32_t in_pool = (jpg_len <= 0x7ff00u) ? PB_HW_DMM_IN_512K : PB_HW_DMM_IN_1M;
    uint16_t uh_in = 0u, uh_out = 0u, uh_wrk = 0u;
    uint32_t pa_in = 0u, sz_in = 0u, pa_out = 0u, sz_out = 0u, pa_wrk = 0u, sz_wrk = 0u;

    int rc = -6;
    bool skip_free = false;
    bool cb_installed = false;
    uint8_t *va_in = NULL, *va_out = NULL, *va_wrk = NULL;
    uint8_t *cached_uyvy = NULL;
    uint8_t *rgb = NULL;

    if (zvp_hal_dmm_alloc(in_pool, &uh_in, &pa_in, &sz_in) != 0 || sz_in < (uint32_t)jpg_len) {
        if (uh_in) { (void)zvp_hal_dmm_free(uh_in); uh_in = 0u; }
        if (in_pool == PB_HW_DMM_IN_512K) {
            in_pool = PB_HW_DMM_IN_1M;
            if (zvp_hal_dmm_alloc(in_pool, &uh_in, &pa_in, &sz_in) != 0 || sz_in < (uint32_t)jpg_len) {
                goto cleanup;
            }
        } else {
            goto cleanup;
        }
    }
    if (zvp_hal_dmm_alloc(PB_HW_DMM_OUT_UYVY, &uh_out, &pa_out, &sz_out) != 0 || sz_out < 0x3fc000u) {
        goto cleanup;
    }
    if (zvp_hal_dmm_alloc(PB_HW_DMM_WRK_SSYC, &uh_wrk, &pa_wrk, &sz_wrk) != 0 || sz_wrk < 0x1000u) {
        goto cleanup;
    }

    va_in  = pb_hw_mmap_pa(pa_in,  sz_in);
    va_out = pb_hw_mmap_pa(pa_out, sz_out);
    va_wrk = pb_hw_mmap_pa(pa_wrk, sz_wrk);
    if (!va_in || !va_out || !va_wrk) {
        rc = -7;
        goto cleanup;
    }

    uint64_t t_al = pb_hw_mono_us();
    memcpy(va_in, jpg, jpg_len);
    if (memcmp(va_wrk, "SSYC", 4u) != 0) {
        memset(va_wrk, 0, 0x1000u);
    }
    __sync_synchronize();
    uint64_t t_ci = pb_hw_mono_us();

    uint8_t pkt[0x7c];
    memset(pkt, 0, sizeof(pkt));
    uint32_t v;
    v = in_pool;             memcpy(pkt + 0x00u, &v, 4u);
    v = (uint32_t)uh_in;     memcpy(pkt + 0x04u, &v, 4u);
    v = pa_in;               memcpy(pkt + 0x08u, &v, 4u);
    v = 0u;                  memcpy(pkt + 0x0cu, &v, 4u);
    v = sz_in;               memcpy(pkt + 0x10u, &v, 4u);
    v = (uint32_t)jpg_len;   memcpy(pkt + 0x14u, &v, 4u);
    v = 0x04380780u;         memcpy(pkt + 0x1cu, &v, 4u);
    v = 0x04380780u;         memcpy(pkt + 0x24u, &v, 4u);
    v = PB_HW_DMM_OUT_UYVY;  memcpy(pkt + 0x28u, &v, 4u);
    v = (uint32_t)uh_out;    memcpy(pkt + 0x2cu, &v, 4u);
    v = pa_out;              memcpy(pkt + 0x30u, &v, 4u);
    v = 0u;                  memcpy(pkt + 0x34u, &v, 4u);
    v = sz_out;              memcpy(pkt + 0x38u, &v, 4u);
    v = 0x04380780u;         memcpy(pkt + 0x3cu, &v, 4u);
    v = 0x04380780u;         memcpy(pkt + 0x44u, &v, 4u);
    v = 0x04380780u;         memcpy(pkt + 0x54u, &v, 4u);
    v = 0x01808000u;         memcpy(pkt + 0x58u, &v, 4u);
    v = PB_HW_DMM_WRK_SSYC;  memcpy(pkt + 0x60u, &v, 4u);
    v = (uint32_t)uh_wrk;    memcpy(pkt + 0x64u, &v, 4u);
    v = pa_wrk;              memcpy(pkt + 0x68u, &v, 4u);
    v = 0u;                  memcpy(pkt + 0x6cu, &v, 4u);
    v = 0x00001000u;         memcpy(pkt + 0x70u, &v, 4u);
    v = ++s_pb_hw_dec_seq;   memcpy(pkt + 0x74u, &v, 4u);

    __atomic_store_n(&s_pb_hw_cb_done, 0, __ATOMIC_RELEASE);
    s_pb_hw_cb_evt = 0u;
    s_pb_hw_cb_err = 0u;
    fn_set_cb(pb_hw_dec_cb);
    cb_installed = true;

    /* 必须传 flag=1，走我们刚注册的 pb_hw_dec_cb，绝不惊动原厂回放器！ */
    int sub_rc = fn_dec(pkt, 1u);
    if (sub_rc != 0) {
        zvp_logf("[pbeauty] hw_dec submit rc=%d", sub_rc);
        rc = -8;
        goto cleanup;
    }

    bool done = false;
    for (int it = 0; it < 320; ++it) {
        if (__atomic_load_n(&s_pb_hw_cb_done, __ATOMIC_ACQUIRE) != 0) {
            done = true;
            break;
        }
        usleep((it < 80) ? 500u : 1000u);
    }
    if (!done) {
        /* RTOS 回调未返回：熔断硬件路径并跳过释放 DMM，防悬垂 DMA 踩死 RTOS */
        __atomic_store_n(&s_pb_hw_dec_tripped, true, __ATOMIC_RELEASE);
        skip_free = true;
        zvp_logf("[pbeauty] hw_dec cb timeout -> tripped to SW (in_pool=0x%x len=%u)",
                 (unsigned)in_pool, (unsigned)jpg_len);
        rc = -9;
        goto cleanup;
    }

    /* 回调返回后 libmpr 随即 unlock 全局互斥锁 0xce32f0，让出 1ms 确保已解锁 */
    fn_clr_cb();
    cb_installed = false;
    usleep(1000u);
    uint64_t t_hw = pb_hw_mono_us();

    uint32_t cb_evt = s_pb_hw_cb_evt;
    uint32_t cb_err = s_pb_hw_cb_err;
    if (cb_evt != PB_HW_EVT_DONE || cb_err == PB_HW_ERR_1 || cb_err == PB_HW_ERR_2) {
        zvp_logf("[pbeauty] hw_dec cb evt=0x%x err=0x%x", (unsigned)cb_evt, (unsigned)cb_err);
        rc = -11;
        goto cleanup;
    }

    /* 先 burst 拷入 cached 堆缓冲再转 RGB，避免逐像素读 O_SYNC 映射慢速 */
    const size_t uyvy_bytes = 1920u * 1080u * 2u;
    cached_uyvy = (uint8_t *)malloc(uyvy_bytes);
    const uint8_t *src_uyvy = va_out;
    if (cached_uyvy) {
        memcpy(cached_uyvy, va_out, uyvy_bytes);
        src_uyvy = cached_uyvy;
    }
    uint64_t t_co = pb_hw_mono_us();

    if (out_max_w == 480 && out_max_h == 270) {
        rgb = (uint8_t *)malloc(480u * 270u * 3u);
        if (!rgb) { rc = -10; goto cleanup; }
        zvp_dexp_uyvy_1080_to_480x270(src_uyvy, rgb);
        *out_rgb = rgb; *out_w = 480; *out_h = 270;
    } else if (out_max_w == 640 && out_max_h == 360) {
        rgb = (uint8_t *)malloc(640u * 360u * 3u);
        if (!rgb) { rc = -10; goto cleanup; }
        zvp_dexp_uyvy_1080_to_640x360(src_uyvy, rgb);
        *out_rgb = rgb; *out_w = 640; *out_h = 360;
    } else {
        rgb = (uint8_t *)malloc(1920u * 1080u * 3u);
        if (!rgb) { rc = -10; goto cleanup; }
        zvp_dexp_uyvy_to_rgb_full(src_uyvy, 1920, 1080, rgb);
        *out_rgb = rgb; *out_w = 1920; *out_h = 1080;
    }
    uint64_t t_cv = pb_hw_mono_us();
    zvp_logf("[pbeauty] hw_dec %dx%d alloc=%lluus cpin=%lluus hw=%lluus cpout=%lluus cvt=%lluus",
             *out_w, *out_h,
             (unsigned long long)(t_al - t_a0),
             (unsigned long long)(t_ci - t_al),
             (unsigned long long)(t_hw - t_ci),
             (unsigned long long)(t_co - t_hw),
             (unsigned long long)(t_cv - t_co));
    rgb = NULL;
    rc = 0;

cleanup:
    if (cb_installed) {
        fn_clr_cb();
    }
    free(rgb);
    free(cached_uyvy);
    if (!skip_free) {
        pb_hw_munmap_pa(va_in, pa_in, sz_in);
        pb_hw_munmap_pa(va_out, pa_out, sz_out);
        pb_hw_munmap_pa(va_wrk, pa_wrk, sz_wrk);
        if (uh_in)  (void)zvp_hal_dmm_free(uh_in);
        if (uh_out) (void)zvp_hal_dmm_free(uh_out);
        if (uh_wrk) (void)zvp_hal_dmm_free(uh_wrk);
    }
    pthread_mutex_unlock(&s_pb_hw_dec_mu);
    return rc;
}

/* ============================================================================
 * BIONZ X 硬件 JPEG 编码（libmpr.so EncStill_bind +0x37474c / EncStill_submit +0x374654）
 *   - 与硬解共用全局回调槽 0xce31e4，通过 s_pb_hw_dec_mu 严格互斥
 *   - wk+0x54 为 Primary 主图输出槽（实测 1920x1080 仅 16~23ms，输出 FF DB ... FF D9）
 *   - pkt48[0x38]=1, +0x39=0 为 Full-Range BT.601（实测往返 MAE=0.542/255, dMean~0.02）
 *   - 前置 FF D8 及可选 APP1(EXIF) 段，零损耗直拼；任一步失败无缝回退 4 核软编
 * ========================================================================== */
#define PB_HW_ENC_BIND_OFF    0x0037474cu
#define PB_HW_ENC_SUB_OFF     0x00374654u
#define PB_HW_ENC_EVT_DONE    0x00003001u

typedef int (*pb_hw_enc_bind_fn_t)(const void *pkt20, uint32_t a1, uint32_t a2);
typedef int (*pb_hw_enc_sub_fn_t)(const void *pkt48);

static volatile bool s_pb_hw_enc_tripped = false;

static int pb_plat_hw_encode_jpg_rgb(const uint8_t *rgb, int w, int h, int quality,
                                     const uint8_t *app1, size_t app1_len,
                                     uint8_t **out_jpg, size_t *out_len)
{
    (void)quality;
    if (__atomic_load_n(&s_pb_hw_enc_tripped, __ATOMIC_ACQUIRE)) {
        return -1;
    }
    if (!rgb || w != 1920 || h != 1080 || !out_jpg || !out_len) {
        return -1;
    }
    if (zvp_hal_is_movie_recording()) {
        return -2;
    }

    uintptr_t mpr_base = zvp_hal_find_module_base("libmpr.so");
    if (!mpr_base) {
        return -3;
    }

    static const uint8_t k_pro_bind[8] = { 0x2d, 0xe9, 0xf0, 0x4f, 0x91, 0xb0, 0x3d, 0x4b };
    static const uint8_t k_pro_sub[8]  = { 0x2d, 0xe9, 0xf0, 0x43, 0x91, 0xb0, 0x37, 0x4b };
    static const uint8_t k_set_cb[4]   = { 0x02, 0x4b, 0x80, 0xb5 };
    static const uint8_t k_clr_cb[4]   = { 0x02, 0x4b, 0x00, 0x22 };
    uint8_t cb_b[8], cs_b[8], s_cb[4], c_cb[4];
    if (zvp_hal_read_mem(mpr_base + PB_HW_ENC_BIND_OFF, cb_b, 8u) != 0 ||
        memcmp(cb_b, k_pro_bind, 8u) != 0 ||
        zvp_hal_read_mem(mpr_base + PB_HW_ENC_SUB_OFF, cs_b, 8u) != 0 ||
        memcmp(cs_b, k_pro_sub, 8u) != 0 ||
        zvp_hal_read_mem(mpr_base + PB_HW_SET_CB_OFF, s_cb, 4u) != 0 ||
        memcmp(s_cb, k_set_cb, 4u) != 0 ||
        zvp_hal_read_mem(mpr_base + PB_HW_CLR_CB_OFF, c_cb, 4u) != 0 ||
        memcmp(c_cb, k_clr_cb, 4u) != 0) {
        return -4;
    }

    pb_hw_enc_bind_fn_t fn_bind   = (pb_hw_enc_bind_fn_t)(uintptr_t)((mpr_base + PB_HW_ENC_BIND_OFF) | 1u);
    pb_hw_enc_sub_fn_t  fn_sub    = (pb_hw_enc_sub_fn_t)(uintptr_t)((mpr_base + PB_HW_ENC_SUB_OFF) | 1u);
    pb_hw_set_cb_t      fn_set_cb = (pb_hw_set_cb_t)(uintptr_t)((mpr_base + PB_HW_SET_CB_OFF) | 1u);
    pb_hw_clr_cb_t      fn_clr_cb = (pb_hw_clr_cb_t)(uintptr_t)((mpr_base + PB_HW_CLR_CB_OFF) | 1u);

    pthread_mutex_lock(&s_pb_hw_dec_mu);
    uint32_t cur_cb = 0u;
    if (zvp_hal_read_mem(mpr_base + PB_HW_CB_SLOT_OFF, &cur_cb, 4u) != 0 || cur_cb != 0u) {
        pthread_mutex_unlock(&s_pb_hw_dec_mu);
        return -5;
    }

    uint64_t t_a0 = pb_hw_mono_us();
    uint16_t uh_uyvy = 0u, uh_ssyc = 0u, uh_jout = 0u;
    uint32_t pa_uyvy = 0u, sz_uyvy = 0u, pa_ssyc = 0u, sz_ssyc = 0u, pa_jout = 0u, sz_jout = 0u;
    uint8_t *va_uyvy = NULL, *va_ssyc = NULL, *va_jout = NULL;
    uint8_t *cached_uyvy = NULL;
    uint8_t *jpg_buf = NULL;
    bool skip_free = false;
    bool cb_installed = false;
    int rc = -6;

    if (zvp_hal_dmm_alloc(PB_HW_DMM_OUT_UYVY, &uh_uyvy, &pa_uyvy, &sz_uyvy) != 0 || sz_uyvy < 0x3fc000u) goto cleanup;
    if (zvp_hal_dmm_alloc(PB_HW_DMM_WRK_SSYC, &uh_ssyc, &pa_ssyc, &sz_ssyc) != 0 || sz_ssyc < 0x1000u) goto cleanup;
    if (zvp_hal_dmm_alloc(PB_HW_DMM_IN_1M, &uh_jout, &pa_jout, &sz_jout) != 0 || sz_jout < 0x80000u) goto cleanup;

    va_uyvy = pb_hw_mmap_pa(pa_uyvy, sz_uyvy);
    va_ssyc = pb_hw_mmap_pa(pa_ssyc, sz_ssyc);
    va_jout = pb_hw_mmap_pa(pa_jout, sz_jout);
    if (!va_uyvy || !va_ssyc || !va_jout) {
        rc = -7;
        goto cleanup;
    }

    const size_t uyvy_bytes = 1920u * 1088u * 2u;
    uint64_t t_al = pb_hw_mono_us();
    cached_uyvy = (uint8_t *)malloc(uyvy_bytes);
    if (cached_uyvy) {
        zvp_dexp_rgb_to_uyvy_1080(rgb, 1920, 1080, cached_uyvy);
    } else {
        zvp_dexp_rgb_to_uyvy_1080(rgb, 1920, 1080, va_uyvy);
    }
    uint64_t t_cv = pb_hw_mono_us();
    if (cached_uyvy) {
        memcpy(va_uyvy, cached_uyvy, uyvy_bytes);
        free(cached_uyvy);
        cached_uyvy = NULL;
    }
    if (memcmp(va_ssyc, "SSYC", 4u) != 0) {
        memset(va_ssyc, 0, 0x1000u);
    }
    __sync_synchronize();
    uint64_t t_ci = pb_hw_mono_us();

    uint8_t wk[0x78] __attribute__((aligned(16)));
    uint8_t pkt20[0x20] __attribute__((aligned(16)));
    uint8_t pkt48[0x48] __attribute__((aligned(16)));
    memset(wk, 0, sizeof(wk));
    memset(pkt20, 0, sizeof(pkt20));
    memset(pkt48, 0, sizeof(pkt48));

    uint32_t v;
    v = (uint32_t)(uintptr_t)wk; memcpy(pkt20 + 0x00u, &v, 4u);
    v = 0x78u;                   memcpy(pkt20 + 0x04u, &v, 4u);
    /* wk+0x54 为 Primary 1920x1080 主图输出槽 */
    v = (uint32_t)uh_jout;       memcpy(wk + 0x54u, &v, 4u);
    v = 0u;                      memcpy(wk + 0x58u, &v, 4u);
    v = sz_jout;                 memcpy(wk + 0x5cu, &v, 4u);

    v = 1u;                  memcpy(pkt48 + 0x00u, &v, 4u); /* ycSdsFlg = 1 */
    v = PB_HW_DMM_WRK_SSYC;  memcpy(pkt48 + 0x04u, &v, 4u);
    v = (uint32_t)uh_ssyc;   memcpy(pkt48 + 0x08u, &v, 4u);
    v = pa_ssyc;             memcpy(pkt48 + 0x0cu, &v, 4u);
    v = 0u;                  memcpy(pkt48 + 0x10u, &v, 4u);
    v = sz_ssyc;             memcpy(pkt48 + 0x14u, &v, 4u);
    v = PB_HW_DMM_OUT_UYVY;  memcpy(pkt48 + 0x18u, &v, 4u);
    v = (uint32_t)uh_uyvy;   memcpy(pkt48 + 0x1cu, &v, 4u);
    v = pa_uyvy;             memcpy(pkt48 + 0x20u, &v, 4u);
    v = 0u;                  memcpy(pkt48 + 0x24u, &v, 4u);
    v = sz_uyvy;             memcpy(pkt48 + 0x28u, &v, 4u);
    v = 0x04400780u;         memcpy(pkt48 + 0x2cu, &v, 4u); /* in 1920x1088 */
    v = 0u;                  memcpy(pkt48 + 0x30u, &v, 4u); /* crop 0,0 */
    v = 0x04380780u;         memcpy(pkt48 + 0x34u, &v, 4u); /* out 1920x1080 */
    pkt48[0x38u] = 1u;       /* inputColorSpace = 1 (Full-Range BT.601, MAE=0.542) */
    pkt48[0x39u] = 0u;
    v = 0x04380780u;         memcpy(pkt48 + 0x3cu, &v, 4u); /* primary 1920x1080 */
    v = 0u;                  memcpy(pkt48 + 0x40u, &v, 4u); /* screennail 0x0 */
    pkt48[0x44u] = 2u;       /* encodeQuality = 2 (Fine 高画质) */
    pkt48[0x45u] = 0u;       /* outputYRange = 0 */
    pkt48[0x46u] = 0u;       /* outputColorSpace = 0 */
    pkt48[0x47u] = 0u;       /* faceDetectFlg = 0 */

    __atomic_store_n(&s_pb_hw_cb_done, 0, __ATOMIC_RELEASE);
    s_pb_hw_cb_evt = 0u;
    s_pb_hw_cb_err = 0u;
    fn_set_cb(pb_hw_dec_cb);
    cb_installed = true;

    int brc = fn_bind(pkt20, 0u, 0u);
    if (brc != 0) {
        zvp_logf("[pbeauty] hw_enc bind rc=%d", brc);
        rc = -8;
        goto cleanup;
    }
    int src = fn_sub(pkt48);
    if (src != 0) {
        zvp_logf("[pbeauty] hw_enc submit rc=%d", src);
        rc = -9;
        goto cleanup;
    }

    bool done = false;
    for (int it = 0; it < 320; ++it) {
        if (__atomic_load_n(&s_pb_hw_cb_done, __ATOMIC_ACQUIRE) != 0) {
            done = true;
            break;
        }
        usleep((it < 80) ? 500u : 1000u);
    }
    if (!done) {
        __atomic_store_n(&s_pb_hw_enc_tripped, true, __ATOMIC_RELEASE);
        skip_free = true;
        zvp_logf("[pbeauty] hw_enc cb timeout -> tripped to SW");
        rc = -10;
        goto cleanup;
    }

    fn_clr_cb();
    cb_installed = false;
    usleep(1000u);
    uint64_t t_hw = pb_hw_mono_us();

    uint32_t body_len = 0u;
    memcpy(&body_len, wk + 0x5cu, 4u);
    if (s_pb_hw_cb_evt != PB_HW_ENC_EVT_DONE || s_pb_hw_cb_err != 0u ||
        body_len < 1024u || body_len > sz_jout) {
        zvp_logf("[pbeauty] hw_enc bad evt=0x%x err=0x%x len=%u",
                 (unsigned)s_pb_hw_cb_evt, (unsigned)s_pb_hw_cb_err, (unsigned)body_len);
        rc = -11;
        goto cleanup;
    }

    /* 先 burst 拷出并拼接标准 SOI + 可选 APP1(EXIF) + 编码流主体 */
    size_t skip_soi = (va_jout[0] == 0xFFu && va_jout[1] == 0xD8u) ? 2u : 0u;
    size_t eff_body = (size_t)body_len - skip_soi;
    bool use_app1 = (app1 && app1_len >= 4u && app1_len <= 65535u &&
                     app1[0] == 0xFFu && app1[1] == 0xE1u);
    size_t total_len = 2u + (use_app1 ? app1_len : 0u) + eff_body;
    jpg_buf = (uint8_t *)malloc(total_len);
    if (!jpg_buf) {
        rc = -12;
        goto cleanup;
    }
    jpg_buf[0] = 0xFFu;
    jpg_buf[1] = 0xD8u;
    size_t pos = 2u;
    if (use_app1) {
        memcpy(jpg_buf + pos, app1, app1_len);
        pos += app1_len;
    }
    memcpy(jpg_buf + pos, va_jout + skip_soi, eff_body);
    uint64_t t_co = pb_hw_mono_us();

    *out_jpg = jpg_buf;
    *out_len = total_len;
    jpg_buf = NULL;
    rc = 0;

    zvp_logf("[pbeauty] hw_enc 1920x1080 alloc=%lluus cvt=%lluus cpin=%lluus hw=%lluus cpout=%lluus out=%uB",
             (unsigned long long)(t_al - t_a0),
             (unsigned long long)(t_cv - t_al),
             (unsigned long long)(t_ci - t_cv),
             (unsigned long long)(t_hw - t_ci),
             (unsigned long long)(t_co - t_hw),
             (unsigned)total_len);

cleanup:
    if (cb_installed) {
        fn_clr_cb();
    }
    free(cached_uyvy);
    free(jpg_buf);
    if (!skip_free) {
        pb_hw_munmap_pa(va_uyvy, pa_uyvy, sz_uyvy);
        pb_hw_munmap_pa(va_ssyc, pa_ssyc, sz_ssyc);
        pb_hw_munmap_pa(va_jout, pa_jout, sz_jout);
        if (uh_uyvy) (void)zvp_hal_dmm_free(uh_uyvy);
        if (uh_ssyc) (void)zvp_hal_dmm_free(uh_ssyc);
        if (uh_jout) (void)zvp_hal_dmm_free(uh_jout);
    }
    pthread_mutex_unlock(&s_pb_hw_dec_mu);
    return rc;
}

/* ============================================================================
 * 全链路 BIONZ X 硬件直通（硬解 -> UYVY cached 原地美颜 -> 硬编）
 *   - 零 RGB888 中间转换，节省 dec cvt(~163ms) + enc cvt(~107ms) + 6.2MB 内存
 *   - 复用同一批 0x00050b3f (UYVY) 与 0x000e0b00 (SSYC) DMM 缓冲
 *   - 任何一步失败自动返回非 0，由上层无缝回退现有路径
 * ========================================================================== */
static int pb_plat_hw_transcode_jpg_uyvy(const uint8_t *in_jpg, size_t in_len, int quality,
                                         const uint8_t *app1, size_t app1_len,
                                         int (*uyvy_fn)(uint8_t *uyvy, int w, int h, void *ctx),
                                         void *ctx,
                                         uint8_t **out_jpg, size_t *out_len)
{
    (void)quality;
    if (__atomic_load_n(&s_pb_hw_dec_tripped, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&s_pb_hw_enc_tripped, __ATOMIC_ACQUIRE)) {
        return -1;
    }
    if (!in_jpg || in_len <= 4096u || in_len > 0x0fff00u || !uyvy_fn || !out_jpg || !out_len) {
        return -1;
    }
    if (zvp_hal_is_movie_recording()) {
        return -2;
    }

    zvp_dexp_jpeg_meta_t meta;
    memset(&meta, 0, sizeof(meta));
    if (zvp_dexp_parse_jpeg_meta(in_jpg, in_len, &meta) != 0 ||
        meta.width != 1920u || meta.height != 1080u) {
        return -3;
    }

    uintptr_t mpr_base = zvp_hal_find_module_base("libmpr.so");
    if (!mpr_base) {
        return -4;
    }

    static const uint8_t k_pro_dec[8]  = { 0x2d, 0xe9, 0xf0, 0x4f, 0x91, 0xb0, 0x3c, 0x4b };
    static const uint8_t k_pro_bind[8] = { 0x2d, 0xe9, 0xf0, 0x4f, 0x91, 0xb0, 0x3d, 0x4b };
    static const uint8_t k_pro_sub[8]  = { 0x2d, 0xe9, 0xf0, 0x43, 0x91, 0xb0, 0x37, 0x4b };
    static const uint8_t k_set_cb[4]   = { 0x02, 0x4b, 0x80, 0xb5 };
    static const uint8_t k_clr_cb[4]   = { 0x02, 0x4b, 0x00, 0x22 };
    uint8_t cd[8], cb_b[8], cs_b[8], s_cb[4], c_cb[4];
    if (zvp_hal_read_mem(mpr_base + PB_HW_DEC_OFF, cd, 8u) != 0 || memcmp(cd, k_pro_dec, 8u) != 0 ||
        zvp_hal_read_mem(mpr_base + PB_HW_ENC_BIND_OFF, cb_b, 8u) != 0 || memcmp(cb_b, k_pro_bind, 8u) != 0 ||
        zvp_hal_read_mem(mpr_base + PB_HW_ENC_SUB_OFF, cs_b, 8u) != 0 || memcmp(cs_b, k_pro_sub, 8u) != 0 ||
        zvp_hal_read_mem(mpr_base + PB_HW_SET_CB_OFF, s_cb, 4u) != 0 || memcmp(s_cb, k_set_cb, 4u) != 0 ||
        zvp_hal_read_mem(mpr_base + PB_HW_CLR_CB_OFF, c_cb, 4u) != 0 || memcmp(c_cb, k_clr_cb, 4u) != 0) {
        return -5;
    }

    pb_hw_dec_fn_t      fn_dec    = (pb_hw_dec_fn_t)(uintptr_t)((mpr_base + PB_HW_DEC_OFF) | 1u);
    pb_hw_enc_bind_fn_t fn_bind   = (pb_hw_enc_bind_fn_t)(uintptr_t)((mpr_base + PB_HW_ENC_BIND_OFF) | 1u);
    pb_hw_enc_sub_fn_t  fn_sub    = (pb_hw_enc_sub_fn_t)(uintptr_t)((mpr_base + PB_HW_ENC_SUB_OFF) | 1u);
    pb_hw_set_cb_t      fn_set_cb = (pb_hw_set_cb_t)(uintptr_t)((mpr_base + PB_HW_SET_CB_OFF) | 1u);
    pb_hw_clr_cb_t      fn_clr_cb = (pb_hw_clr_cb_t)(uintptr_t)((mpr_base + PB_HW_CLR_CB_OFF) | 1u);

    pthread_mutex_lock(&s_pb_hw_dec_mu);
    uint32_t cur_cb = 0u;
    if (zvp_hal_read_mem(mpr_base + PB_HW_CB_SLOT_OFF, &cur_cb, 4u) != 0 || cur_cb != 0u) {
        pthread_mutex_unlock(&s_pb_hw_dec_mu);
        return -6;
    }

    uint64_t t_a0 = pb_hw_mono_us();
    uint32_t in_pool = (in_len <= 0x7ff00u) ? PB_HW_DMM_IN_512K : PB_HW_DMM_IN_1M;
    uint16_t uh_in = 0u, uh_uyvy = 0u, uh_ssyc = 0u, uh_jout = 0u;
    uint32_t pa_in = 0u, sz_in = 0u, pa_uyvy = 0u, sz_uyvy = 0u;
    uint32_t pa_ssyc = 0u, sz_ssyc = 0u, pa_jout = 0u, sz_jout = 0u;
    uint8_t *va_in = NULL, *va_uyvy = NULL, *va_ssyc = NULL, *va_jout = NULL;
    uint8_t *cached_uyvy = NULL, *jpg_buf = NULL;
    bool skip_free = false, cb_installed = false;
    int rc = -7;

    if (zvp_hal_dmm_alloc(in_pool, &uh_in, &pa_in, &sz_in) != 0 || sz_in < (uint32_t)in_len) {
        if (uh_in) { (void)zvp_hal_dmm_free(uh_in); uh_in = 0u; }
        if (in_pool == PB_HW_DMM_IN_512K) {
            in_pool = PB_HW_DMM_IN_1M;
            if (zvp_hal_dmm_alloc(in_pool, &uh_in, &pa_in, &sz_in) != 0 || sz_in < (uint32_t)in_len) {
                goto cleanup;
            }
        } else {
            goto cleanup;
        }
    }
    if (zvp_hal_dmm_alloc(PB_HW_DMM_OUT_UYVY, &uh_uyvy, &pa_uyvy, &sz_uyvy) != 0 || sz_uyvy < 0x3fc000u) goto cleanup;
    if (zvp_hal_dmm_alloc(PB_HW_DMM_WRK_SSYC, &uh_ssyc, &pa_ssyc, &sz_ssyc) != 0 || sz_ssyc < 0x1000u) goto cleanup;
    if (zvp_hal_dmm_alloc(PB_HW_DMM_IN_1M, &uh_jout, &pa_jout, &sz_jout) != 0 || sz_jout < 0x80000u) goto cleanup;

    va_in   = pb_hw_mmap_pa(pa_in, sz_in);
    va_uyvy = pb_hw_mmap_pa(pa_uyvy, sz_uyvy);
    va_ssyc = pb_hw_mmap_pa(pa_ssyc, sz_ssyc);
    va_jout = pb_hw_mmap_pa(pa_jout, sz_jout);
    if (!va_in || !va_uyvy || !va_ssyc || !va_jout) {
        rc = -8;
        goto cleanup;
    }

    memcpy(va_in, in_jpg, in_len);
    if (memcmp(va_ssyc, "SSYC", 4u) != 0) {
        memset(va_ssyc, 0, 0x1000u);
    }
    __sync_synchronize();
    uint64_t t_al = pb_hw_mono_us();

    /* Step 1: BIONZ X 硬件 JPEG 解码 -> UYVY (1920x1088) */
    uint8_t dpkt[0x7c];
    memset(dpkt, 0, sizeof(dpkt));
    uint32_t v;
    v = in_pool;             memcpy(dpkt + 0x00u, &v, 4u);
    v = (uint32_t)uh_in;     memcpy(dpkt + 0x04u, &v, 4u);
    v = pa_in;               memcpy(dpkt + 0x08u, &v, 4u);
    v = 0u;                  memcpy(dpkt + 0x0cu, &v, 4u);
    v = sz_in;               memcpy(dpkt + 0x10u, &v, 4u);
    v = (uint32_t)in_len;    memcpy(dpkt + 0x14u, &v, 4u);
    v = 0x04380780u;         memcpy(dpkt + 0x1cu, &v, 4u);
    v = 0x04380780u;         memcpy(dpkt + 0x24u, &v, 4u);
    v = PB_HW_DMM_OUT_UYVY;  memcpy(dpkt + 0x28u, &v, 4u);
    v = (uint32_t)uh_uyvy;   memcpy(dpkt + 0x2cu, &v, 4u);
    v = pa_uyvy;             memcpy(dpkt + 0x30u, &v, 4u);
    v = 0u;                  memcpy(dpkt + 0x34u, &v, 4u);
    v = sz_uyvy;             memcpy(dpkt + 0x38u, &v, 4u);
    v = 0x04380780u;         memcpy(dpkt + 0x3cu, &v, 4u);
    v = 0x04380780u;         memcpy(dpkt + 0x44u, &v, 4u);
    v = 0x04380780u;         memcpy(dpkt + 0x54u, &v, 4u);
    v = 0x01808000u;         memcpy(dpkt + 0x58u, &v, 4u);
    v = PB_HW_DMM_WRK_SSYC;  memcpy(dpkt + 0x60u, &v, 4u);
    v = (uint32_t)uh_ssyc;   memcpy(dpkt + 0x64u, &v, 4u);
    v = pa_ssyc;             memcpy(dpkt + 0x68u, &v, 4u);
    v = 0u;                  memcpy(dpkt + 0x6cu, &v, 4u);
    v = 0x00001000u;         memcpy(dpkt + 0x70u, &v, 4u);
    v = ++s_pb_hw_dec_seq;   memcpy(dpkt + 0x74u, &v, 4u);

    __atomic_store_n(&s_pb_hw_cb_done, 0, __ATOMIC_RELEASE);
    s_pb_hw_cb_evt = 0u;
    s_pb_hw_cb_err = 0u;
    fn_set_cb(pb_hw_dec_cb);
    cb_installed = true;

    if (fn_dec(dpkt, 1u) != 0) {
        rc = -9;
        goto cleanup;
    }
    bool ddone = false;
    for (int it = 0; it < 320; ++it) {
        if (__atomic_load_n(&s_pb_hw_cb_done, __ATOMIC_ACQUIRE) != 0) {
            ddone = true;
            break;
        }
        usleep((it < 80) ? 500u : 1000u);
    }
    if (!ddone) {
        __atomic_store_n(&s_pb_hw_dec_tripped, true, __ATOMIC_RELEASE);
        skip_free = true;
        zvp_logf("[pbeauty] hw_xc dec timeout -> tripped");
        rc = -10;
        goto cleanup;
    }
    fn_clr_cb();
    cb_installed = false;
    usleep(1000u);
    uint64_t t_dec = pb_hw_mono_us();

    if (s_pb_hw_cb_evt != PB_HW_EVT_DONE || s_pb_hw_cb_err == PB_HW_ERR_1 || s_pb_hw_cb_err == PB_HW_ERR_2) {
        rc = -11;
        goto cleanup;
    }

    /* Step 2: burst 拷入 cached 堆缓冲做原地 UYVY 美颜，零 RGB 转换 */
    const size_t uyvy_bytes = 1920u * 1080u * 2u;
    cached_uyvy = (uint8_t *)malloc(uyvy_bytes);
    if (!cached_uyvy) {
        rc = -12;
        goto cleanup;
    }
    memcpy(cached_uyvy, va_uyvy, uyvy_bytes);
    uint64_t t_co = pb_hw_mono_us();

    if (uyvy_fn(cached_uyvy, 1920, 1080, ctx) != 0) {
        rc = -13;
        goto cleanup;
    }
    uint64_t t_bt = pb_hw_mono_us();

    memcpy(va_uyvy, cached_uyvy, uyvy_bytes);
    /* 1080 -> 1088 补齐：复制末行防宏块边界渗黑 */
    const uint8_t *last_row = cached_uyvy + 1079u * 1920u * 2u;
    for (int y = 1080; y < 1088; ++y) {
        memcpy(va_uyvy + (size_t)y * 1920u * 2u, last_row, 1920u * 2u);
    }
    free(cached_uyvy);
    cached_uyvy = NULL;
    __sync_synchronize();
    uint64_t t_ci = pb_hw_mono_us();

    /* Step 3: 直接复用同一块 UYVY + SSYC 进行 BIONZ X 硬件 JPEG 编码 */
    uint8_t wk[0x78] __attribute__((aligned(16)));
    uint8_t pkt20[0x20] __attribute__((aligned(16)));
    uint8_t pkt48[0x48] __attribute__((aligned(16)));
    memset(wk, 0, sizeof(wk));
    memset(pkt20, 0, sizeof(pkt20));
    memset(pkt48, 0, sizeof(pkt48));

    v = (uint32_t)(uintptr_t)wk; memcpy(pkt20 + 0x00u, &v, 4u);
    v = 0x78u;                   memcpy(pkt20 + 0x04u, &v, 4u);
    v = (uint32_t)uh_jout;       memcpy(wk + 0x54u, &v, 4u);
    v = 0u;                      memcpy(wk + 0x58u, &v, 4u);
    v = sz_jout;                 memcpy(wk + 0x5cu, &v, 4u);

    v = 1u;                  memcpy(pkt48 + 0x00u, &v, 4u);
    v = PB_HW_DMM_WRK_SSYC;  memcpy(pkt48 + 0x04u, &v, 4u);
    v = (uint32_t)uh_ssyc;   memcpy(pkt48 + 0x08u, &v, 4u);
    v = pa_ssyc;             memcpy(pkt48 + 0x0cu, &v, 4u);
    v = 0u;                  memcpy(pkt48 + 0x10u, &v, 4u);
    v = sz_ssyc;             memcpy(pkt48 + 0x14u, &v, 4u);
    v = PB_HW_DMM_OUT_UYVY;  memcpy(pkt48 + 0x18u, &v, 4u);
    v = (uint32_t)uh_uyvy;   memcpy(pkt48 + 0x1cu, &v, 4u);
    v = pa_uyvy;             memcpy(pkt48 + 0x20u, &v, 4u);
    v = 0u;                  memcpy(pkt48 + 0x24u, &v, 4u);
    v = sz_uyvy;             memcpy(pkt48 + 0x28u, &v, 4u);
    v = 0x04400780u;         memcpy(pkt48 + 0x2cu, &v, 4u);
    v = 0u;                  memcpy(pkt48 + 0x30u, &v, 4u);
    v = 0x04380780u;         memcpy(pkt48 + 0x34u, &v, 4u);
    pkt48[0x38u] = 1u;       /* Full-Range BT.601 */
    pkt48[0x39u] = 0u;
    v = 0x04380780u;         memcpy(pkt48 + 0x3cu, &v, 4u);
    v = 0u;                  memcpy(pkt48 + 0x40u, &v, 4u);
    pkt48[0x44u] = 2u;       /* Fine 高画质 */
    pkt48[0x45u] = 0u;
    pkt48[0x46u] = 0u;
    pkt48[0x47u] = 0u;

    __atomic_store_n(&s_pb_hw_cb_done, 0, __ATOMIC_RELEASE);
    s_pb_hw_cb_evt = 0u;
    s_pb_hw_cb_err = 0u;
    fn_set_cb(pb_hw_dec_cb);
    cb_installed = true;

    if (fn_bind(pkt20, 0u, 0u) != 0 || fn_sub(pkt48) != 0) {
        rc = -14;
        goto cleanup;
    }
    bool edone = false;
    for (int it = 0; it < 320; ++it) {
        if (__atomic_load_n(&s_pb_hw_cb_done, __ATOMIC_ACQUIRE) != 0) {
            edone = true;
            break;
        }
        usleep((it < 80) ? 500u : 1000u);
    }
    if (!edone) {
        __atomic_store_n(&s_pb_hw_enc_tripped, true, __ATOMIC_RELEASE);
        skip_free = true;
        zvp_logf("[pbeauty] hw_xc enc timeout -> tripped");
        rc = -15;
        goto cleanup;
    }
    fn_clr_cb();
    cb_installed = false;
    usleep(1000u);
    uint64_t t_enc = pb_hw_mono_us();

    uint32_t body_len = 0u;
    memcpy(&body_len, wk + 0x5cu, 4u);
    if (s_pb_hw_cb_evt != PB_HW_ENC_EVT_DONE || s_pb_hw_cb_err != 0u ||
        body_len < 1024u || body_len > sz_jout) {
        zvp_logf("[pbeauty] hw_xc enc bad evt=0x%x err=0x%x len=%u",
                 (unsigned)s_pb_hw_cb_evt, (unsigned)s_pb_hw_cb_err, (unsigned)body_len);
        rc = -16;
        goto cleanup;
    }

    size_t skip_soi = (va_jout[0] == 0xFFu && va_jout[1] == 0xD8u) ? 2u : 0u;
    size_t eff_body = (size_t)body_len - skip_soi;
    bool use_app1 = (app1 && app1_len >= 4u && app1_len <= 65535u &&
                     app1[0] == 0xFFu && app1[1] == 0xE1u);
    size_t total_len = 2u + (use_app1 ? app1_len : 0u) + eff_body;
    jpg_buf = (uint8_t *)malloc(total_len);
    if (!jpg_buf) {
        rc = -17;
        goto cleanup;
    }
    jpg_buf[0] = 0xFFu;
    jpg_buf[1] = 0xD8u;
    size_t pos = 2u;
    if (use_app1) {
        memcpy(jpg_buf + pos, app1, app1_len);
        pos += app1_len;
    }
    memcpy(jpg_buf + pos, va_jout + skip_soi, eff_body);
    uint64_t t_jo = pb_hw_mono_us();

    *out_jpg = jpg_buf;
    *out_len = total_len;
    jpg_buf = NULL;
    rc = 0;

    zvp_logf("[pbeauty] hw_xc 1920x1080 alloc=%lluus dec=%lluus cpout=%lluus bty=%lluus cpin=%lluus enc=%lluus jout=%lluus out=%uB",
             (unsigned long long)(t_al - t_a0),
             (unsigned long long)(t_dec - t_al),
             (unsigned long long)(t_co - t_dec),
             (unsigned long long)(t_bt - t_co),
             (unsigned long long)(t_ci - t_bt),
             (unsigned long long)(t_enc - t_ci),
             (unsigned long long)(t_jo - t_enc),
             (unsigned)total_len);

cleanup:
    if (cb_installed) {
        fn_clr_cb();
    }
    free(cached_uyvy);
    free(jpg_buf);
    if (!skip_free) {
        pb_hw_munmap_pa(va_in, pa_in, sz_in);
        pb_hw_munmap_pa(va_uyvy, pa_uyvy, sz_uyvy);
        pb_hw_munmap_pa(va_ssyc, pa_ssyc, sz_ssyc);
        pb_hw_munmap_pa(va_jout, pa_jout, sz_jout);
        if (uh_in)   (void)zvp_hal_dmm_free(uh_in);
        if (uh_uyvy) (void)zvp_hal_dmm_free(uh_uyvy);
        if (uh_ssyc) (void)zvp_hal_dmm_free(uh_ssyc);
        if (uh_jout) (void)zvp_hal_dmm_free(uh_jout);
    }
    pthread_mutex_unlock(&s_pb_hw_dec_mu);
    return rc;
}

/* 供双重曝光等模块共用的导出入口（与人像美颜共用 s_pb_hw_dec_mu 与熔断标志） */
int zvp_hw_jpg_decode_rgb(const uint8_t *jpg, size_t jpg_len,
                          int out_max_w, int out_max_h,
                          uint8_t **out_rgb, int *out_w, int *out_h)
{
    return pb_plat_hw_decode_jpg_rgb(jpg, jpg_len, out_max_w, out_max_h,
                                     out_rgb, out_w, out_h);
}

int zvp_hw_jpg_encode_rgb(const uint8_t *rgb, int w, int h, int quality,
                          const uint8_t *app1, size_t app1_len,
                          uint8_t **out_jpg, size_t *out_len)
{
    return pb_plat_hw_encode_jpg_rgb(rgb, w, h, quality, app1, app1_len, out_jpg, out_len);
}

/* ============================================================================
 * 全链路 BIONZ X 硬件双图混合直通（硬解1 -> 硬解2 -> 4核 UYVY 混合 -> 硬编）
 *   - 单次加锁 + 单次 DMM 分配复用（in / uyvy / ssyc / jout）
 *   - 零全幅 RGB 缓冲分配与转换，较纯软路径快 ~5~8 倍
 *   - 任一步失败返回非 0，由上层无缝回退软路径
 * ========================================================================== */
int zvp_hw_jpg_blend_uyvy(const uint8_t *jpg1, size_t len1,
                          const uint8_t *jpg2, size_t len2,
                          int quality,
                          const uint8_t *app1, size_t app1_len,
                          int (*blend_fn)(uint8_t *dst_uyvy, const uint8_t *src_uyvy,
                                          int w, int h, void *ctx),
                          void *ctx,
                          uint8_t **out_jpg, size_t *out_len)
{
    (void)quality;
    if (__atomic_load_n(&s_pb_hw_dec_tripped, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&s_pb_hw_enc_tripped, __ATOMIC_ACQUIRE)) {
        return -1;
    }
    if (!jpg1 || !jpg2 || len1 <= 4096u || len2 <= 4096u ||
        len1 > 0x0fff00u || len2 > 0x0fff00u || !blend_fn || !out_jpg || !out_len) {
        return -1;
    }
    if (zvp_hal_is_movie_recording()) {
        return -2;
    }

    zvp_dexp_jpeg_meta_t m1, m2;
    memset(&m1, 0, sizeof(m1));
    memset(&m2, 0, sizeof(m2));
    if (zvp_dexp_parse_jpeg_meta(jpg1, len1, &m1) != 0 || m1.width != 1920u || m1.height != 1080u ||
        zvp_dexp_parse_jpeg_meta(jpg2, len2, &m2) != 0 || m2.width != 1920u || m2.height != 1080u) {
        return -3;
    }

    uintptr_t mpr_base = zvp_hal_find_module_base("libmpr.so");
    if (!mpr_base) {
        return -4;
    }

    static const uint8_t k_pro_dec[8]  = { 0x2d, 0xe9, 0xf0, 0x4f, 0x91, 0xb0, 0x3c, 0x4b };
    static const uint8_t k_pro_bind[8] = { 0x2d, 0xe9, 0xf0, 0x4f, 0x91, 0xb0, 0x3d, 0x4b };
    static const uint8_t k_pro_sub[8]  = { 0x2d, 0xe9, 0xf0, 0x43, 0x91, 0xb0, 0x37, 0x4b };
    static const uint8_t k_set_cb[4]   = { 0x02, 0x4b, 0x80, 0xb5 };
    static const uint8_t k_clr_cb[4]   = { 0x02, 0x4b, 0x00, 0x22 };
    uint8_t cd[8], cb_b[8], cs_b[8], s_cb[4], c_cb[4];
    if (zvp_hal_read_mem(mpr_base + PB_HW_DEC_OFF, cd, 8u) != 0 || memcmp(cd, k_pro_dec, 8u) != 0 ||
        zvp_hal_read_mem(mpr_base + PB_HW_ENC_BIND_OFF, cb_b, 8u) != 0 || memcmp(cb_b, k_pro_bind, 8u) != 0 ||
        zvp_hal_read_mem(mpr_base + PB_HW_ENC_SUB_OFF, cs_b, 8u) != 0 || memcmp(cs_b, k_pro_sub, 8u) != 0 ||
        zvp_hal_read_mem(mpr_base + PB_HW_SET_CB_OFF, s_cb, 4u) != 0 || memcmp(s_cb, k_set_cb, 4u) != 0 ||
        zvp_hal_read_mem(mpr_base + PB_HW_CLR_CB_OFF, c_cb, 4u) != 0 || memcmp(c_cb, k_clr_cb, 4u) != 0) {
        return -5;
    }

    pb_hw_dec_fn_t      fn_dec    = (pb_hw_dec_fn_t)(uintptr_t)((mpr_base + PB_HW_DEC_OFF) | 1u);
    pb_hw_enc_bind_fn_t fn_bind   = (pb_hw_enc_bind_fn_t)(uintptr_t)((mpr_base + PB_HW_ENC_BIND_OFF) | 1u);
    pb_hw_enc_sub_fn_t  fn_sub    = (pb_hw_enc_sub_fn_t)(uintptr_t)((mpr_base + PB_HW_ENC_SUB_OFF) | 1u);
    pb_hw_set_cb_t      fn_set_cb = (pb_hw_set_cb_t)(uintptr_t)((mpr_base + PB_HW_SET_CB_OFF) | 1u);
    pb_hw_clr_cb_t      fn_clr_cb = (pb_hw_clr_cb_t)(uintptr_t)((mpr_base + PB_HW_CLR_CB_OFF) | 1u);

    pthread_mutex_lock(&s_pb_hw_dec_mu);
    uint32_t cur_cb = 0u;
    if (zvp_hal_read_mem(mpr_base + PB_HW_CB_SLOT_OFF, &cur_cb, 4u) != 0 || cur_cb != 0u) {
        pthread_mutex_unlock(&s_pb_hw_dec_mu);
        return -6;
    }

    uint64_t t_a0 = pb_hw_mono_us();
    size_t max_in = (len1 > len2) ? len1 : len2;
    uint32_t in_pool = (max_in <= 0x7ff00u) ? PB_HW_DMM_IN_512K : PB_HW_DMM_IN_1M;
    uint16_t uh_in = 0u, uh_uyvy = 0u, uh_ssyc = 0u, uh_jout = 0u;
    uint32_t pa_in = 0u, sz_in = 0u, pa_uyvy = 0u, sz_uyvy = 0u;
    uint32_t pa_ssyc = 0u, sz_ssyc = 0u, pa_jout = 0u, sz_jout = 0u;
    uint8_t *va_in = NULL, *va_uyvy = NULL, *va_ssyc = NULL, *va_jout = NULL;
    uint8_t *cached_a = NULL, *cached_b = NULL, *jpg_buf = NULL;
    bool skip_free = false, cb_installed = false;
    int rc = -7;

    if (zvp_hal_dmm_alloc(in_pool, &uh_in, &pa_in, &sz_in) != 0 || sz_in < (uint32_t)max_in) {
        if (uh_in) { (void)zvp_hal_dmm_free(uh_in); uh_in = 0u; }
        if (in_pool == PB_HW_DMM_IN_512K) {
            in_pool = PB_HW_DMM_IN_1M;
            if (zvp_hal_dmm_alloc(in_pool, &uh_in, &pa_in, &sz_in) != 0 || sz_in < (uint32_t)max_in) {
                goto cleanup;
            }
        } else {
            goto cleanup;
        }
    }
    if (zvp_hal_dmm_alloc(PB_HW_DMM_OUT_UYVY, &uh_uyvy, &pa_uyvy, &sz_uyvy) != 0 || sz_uyvy < 0x3fc000u) goto cleanup;
    if (zvp_hal_dmm_alloc(PB_HW_DMM_WRK_SSYC, &uh_ssyc, &pa_ssyc, &sz_ssyc) != 0 || sz_ssyc < 0x1000u) goto cleanup;
    if (zvp_hal_dmm_alloc(PB_HW_DMM_IN_1M, &uh_jout, &pa_jout, &sz_jout) != 0 || sz_jout < 0x80000u) goto cleanup;

    va_in   = pb_hw_mmap_pa(pa_in, sz_in);
    va_uyvy = pb_hw_mmap_pa(pa_uyvy, sz_uyvy);
    va_ssyc = pb_hw_mmap_pa(pa_ssyc, sz_ssyc);
    va_jout = pb_hw_mmap_pa(pa_jout, sz_jout);
    if (!va_in || !va_uyvy || !va_ssyc || !va_jout) {
        rc = -8;
        goto cleanup;
    }

    const size_t uyvy_bytes = 1920u * 1080u * 2u;
    cached_a = (uint8_t *)malloc(uyvy_bytes);
    cached_b = (uint8_t *)malloc(uyvy_bytes);
    if (!cached_a || !cached_b) {
        rc = -9;
        goto cleanup;
    }
    if (memcmp(va_ssyc, "SSYC", 4u) != 0) {
        memset(va_ssyc, 0, 0x1000u);
    }
    uint64_t t_al = pb_hw_mono_us();

    /* 解码 2 张图：复用同一批 in/uyvy/ssyc DMM 缓冲 */
    uint8_t dpkt[0x7c];
    uint32_t v;
    const uint8_t *jps[2] = { jpg1, jpg2 };
    const size_t jls[2] = { len1, len2 };
    uint8_t *dsts[2] = { cached_a, cached_b };
    uint64_t t_d[2] = { t_al, t_al };
    for (int k = 0; k < 2; ++k) {
        memcpy(va_in, jps[k], jls[k]);
        __sync_synchronize();
        memset(dpkt, 0, sizeof(dpkt));
        v = in_pool;             memcpy(dpkt + 0x00u, &v, 4u);
        v = (uint32_t)uh_in;     memcpy(dpkt + 0x04u, &v, 4u);
        v = pa_in;               memcpy(dpkt + 0x08u, &v, 4u);
        v = 0u;                  memcpy(dpkt + 0x0cu, &v, 4u);
        v = sz_in;               memcpy(dpkt + 0x10u, &v, 4u);
        v = (uint32_t)jls[k];    memcpy(dpkt + 0x14u, &v, 4u);
        v = 0x04380780u;         memcpy(dpkt + 0x1cu, &v, 4u);
        v = 0x04380780u;         memcpy(dpkt + 0x24u, &v, 4u);
        v = PB_HW_DMM_OUT_UYVY;  memcpy(dpkt + 0x28u, &v, 4u);
        v = (uint32_t)uh_uyvy;   memcpy(dpkt + 0x2cu, &v, 4u);
        v = pa_uyvy;             memcpy(dpkt + 0x30u, &v, 4u);
        v = 0u;                  memcpy(dpkt + 0x34u, &v, 4u);
        v = sz_uyvy;             memcpy(dpkt + 0x38u, &v, 4u);
        v = 0x04380780u;         memcpy(dpkt + 0x3cu, &v, 4u);
        v = 0x04380780u;         memcpy(dpkt + 0x44u, &v, 4u);
        v = 0x04380780u;         memcpy(dpkt + 0x54u, &v, 4u);
        v = 0x01808000u;         memcpy(dpkt + 0x58u, &v, 4u);
        v = PB_HW_DMM_WRK_SSYC;  memcpy(dpkt + 0x60u, &v, 4u);
        v = (uint32_t)uh_ssyc;   memcpy(dpkt + 0x64u, &v, 4u);
        v = pa_ssyc;             memcpy(dpkt + 0x68u, &v, 4u);
        v = 0u;                  memcpy(dpkt + 0x6cu, &v, 4u);
        v = 0x00001000u;         memcpy(dpkt + 0x70u, &v, 4u);
        v = ++s_pb_hw_dec_seq;   memcpy(dpkt + 0x74u, &v, 4u);

        __atomic_store_n(&s_pb_hw_cb_done, 0, __ATOMIC_RELEASE);
        s_pb_hw_cb_evt = 0u;
        s_pb_hw_cb_err = 0u;
        fn_set_cb(pb_hw_dec_cb);
        cb_installed = true;

        if (fn_dec(dpkt, 1u) != 0) {
            rc = -10;
            goto cleanup;
        }
        bool ddone = false;
        for (int it = 0; it < 320; ++it) {
            if (__atomic_load_n(&s_pb_hw_cb_done, __ATOMIC_ACQUIRE) != 0) {
                ddone = true;
                break;
            }
            usleep((it < 80) ? 500u : 1000u);
        }
        if (!ddone) {
            __atomic_store_n(&s_pb_hw_dec_tripped, true, __ATOMIC_RELEASE);
            skip_free = true;
            zvp_logf("[dexp] hw_blend dec%d timeout -> tripped", k + 1);
            rc = -11;
            goto cleanup;
        }
        fn_clr_cb();
        cb_installed = false;
        usleep(1000u);
        if (s_pb_hw_cb_evt != PB_HW_EVT_DONE ||
            s_pb_hw_cb_err == PB_HW_ERR_1 || s_pb_hw_cb_err == PB_HW_ERR_2) {
            zvp_logf("[dexp] hw_blend dec%d evt=0x%x err=0x%x",
                     k + 1, (unsigned)s_pb_hw_cb_evt, (unsigned)s_pb_hw_cb_err);
            rc = -12;
            goto cleanup;
        }
        memcpy(dsts[k], va_uyvy, uyvy_bytes);
        t_d[k] = pb_hw_mono_us();
    }

    if (blend_fn(cached_a, cached_b, 1920, 1080, ctx) != 0) {
        rc = -13;
        goto cleanup;
    }
    free(cached_b);
    cached_b = NULL;
    uint64_t t_bl = pb_hw_mono_us();

    memcpy(va_uyvy, cached_a, uyvy_bytes);
    const uint8_t *last_row = cached_a + 1079u * 1920u * 2u;
    for (int y = 1080; y < 1088; ++y) {
        memcpy(va_uyvy + (size_t)y * 1920u * 2u, last_row, 1920u * 2u);
    }
    free(cached_a);
    cached_a = NULL;
    __sync_synchronize();
    uint64_t t_ci = pb_hw_mono_us();

    uint8_t wk[0x78] __attribute__((aligned(16)));
    uint8_t pkt20[0x20] __attribute__((aligned(16)));
    uint8_t pkt48[0x48] __attribute__((aligned(16)));
    memset(wk, 0, sizeof(wk));
    memset(pkt20, 0, sizeof(pkt20));
    memset(pkt48, 0, sizeof(pkt48));

    v = (uint32_t)(uintptr_t)wk; memcpy(pkt20 + 0x00u, &v, 4u);
    v = 0x78u;                   memcpy(pkt20 + 0x04u, &v, 4u);
    v = (uint32_t)uh_jout;       memcpy(wk + 0x54u, &v, 4u);
    v = 0u;                      memcpy(wk + 0x58u, &v, 4u);
    v = sz_jout;                 memcpy(wk + 0x5cu, &v, 4u);

    v = 1u;                  memcpy(pkt48 + 0x00u, &v, 4u);
    v = PB_HW_DMM_WRK_SSYC;  memcpy(pkt48 + 0x04u, &v, 4u);
    v = (uint32_t)uh_ssyc;   memcpy(pkt48 + 0x08u, &v, 4u);
    v = pa_ssyc;             memcpy(pkt48 + 0x0cu, &v, 4u);
    v = 0u;                  memcpy(pkt48 + 0x10u, &v, 4u);
    v = sz_ssyc;             memcpy(pkt48 + 0x14u, &v, 4u);
    v = PB_HW_DMM_OUT_UYVY;  memcpy(pkt48 + 0x18u, &v, 4u);
    v = (uint32_t)uh_uyvy;   memcpy(pkt48 + 0x1cu, &v, 4u);
    v = pa_uyvy;             memcpy(pkt48 + 0x20u, &v, 4u);
    v = 0u;                  memcpy(pkt48 + 0x24u, &v, 4u);
    v = sz_uyvy;             memcpy(pkt48 + 0x28u, &v, 4u);
    v = 0x04400780u;         memcpy(pkt48 + 0x2cu, &v, 4u);
    v = 0u;                  memcpy(pkt48 + 0x30u, &v, 4u);
    v = 0x04380780u;         memcpy(pkt48 + 0x34u, &v, 4u);
    pkt48[0x38u] = 1u;       /* Full-Range BT.601 */
    pkt48[0x39u] = 0u;
    v = 0x04380780u;         memcpy(pkt48 + 0x3cu, &v, 4u);
    v = 0u;                  memcpy(pkt48 + 0x40u, &v, 4u);
    pkt48[0x44u] = 2u;       /* Fine 高画质 */
    pkt48[0x45u] = 0u;
    pkt48[0x46u] = 0u;
    pkt48[0x47u] = 0u;

    __atomic_store_n(&s_pb_hw_cb_done, 0, __ATOMIC_RELEASE);
    s_pb_hw_cb_evt = 0u;
    s_pb_hw_cb_err = 0u;
    fn_set_cb(pb_hw_dec_cb);
    cb_installed = true;

    if (fn_bind(pkt20, 0u, 0u) != 0 || fn_sub(pkt48) != 0) {
        rc = -14;
        goto cleanup;
    }
    bool edone = false;
    for (int it = 0; it < 320; ++it) {
        if (__atomic_load_n(&s_pb_hw_cb_done, __ATOMIC_ACQUIRE) != 0) {
            edone = true;
            break;
        }
        usleep((it < 80) ? 500u : 1000u);
    }
    if (!edone) {
        __atomic_store_n(&s_pb_hw_enc_tripped, true, __ATOMIC_RELEASE);
        skip_free = true;
        zvp_logf("[dexp] hw_blend enc timeout -> tripped");
        rc = -15;
        goto cleanup;
    }
    fn_clr_cb();
    cb_installed = false;
    usleep(1000u);
    uint64_t t_enc = pb_hw_mono_us();

    uint32_t body_len = 0u;
    memcpy(&body_len, wk + 0x5cu, 4u);
    if (s_pb_hw_cb_evt != PB_HW_ENC_EVT_DONE || s_pb_hw_cb_err != 0u ||
        body_len < 1024u || body_len > sz_jout) {
        zvp_logf("[dexp] hw_blend enc bad evt=0x%x err=0x%x len=%u",
                 (unsigned)s_pb_hw_cb_evt, (unsigned)s_pb_hw_cb_err, (unsigned)body_len);
        rc = -16;
        goto cleanup;
    }

    size_t skip_soi = (va_jout[0] == 0xFFu && va_jout[1] == 0xD8u) ? 2u : 0u;
    size_t eff_body = (size_t)body_len - skip_soi;
    bool use_app1 = (app1 && app1_len >= 4u && app1_len <= 65535u &&
                     app1[0] == 0xFFu && app1[1] == 0xE1u);
    size_t total_len = 2u + (use_app1 ? app1_len : 0u) + eff_body;
    jpg_buf = (uint8_t *)malloc(total_len);
    if (!jpg_buf) {
        rc = -17;
        goto cleanup;
    }
    jpg_buf[0] = 0xFFu;
    jpg_buf[1] = 0xD8u;
    size_t pos = 2u;
    if (use_app1) {
        memcpy(jpg_buf + pos, app1, app1_len);
        pos += app1_len;
    }
    memcpy(jpg_buf + pos, va_jout + skip_soi, eff_body);
    uint64_t t_jo = pb_hw_mono_us();

    *out_jpg = jpg_buf;
    *out_len = total_len;
    jpg_buf = NULL;
    rc = 0;

    zvp_logf("[dexp] hw_xc 1920x1080 alloc=%lluus d1=%lluus d2=%lluus bld=%lluus cpin=%lluus enc=%lluus jout=%lluus out=%uB",
             (unsigned long long)(t_al - t_a0),
             (unsigned long long)(t_d[0] - t_al),
             (unsigned long long)(t_d[1] - t_d[0]),
             (unsigned long long)(t_bl - t_d[1]),
             (unsigned long long)(t_ci - t_bl),
             (unsigned long long)(t_enc - t_ci),
             (unsigned long long)(t_jo - t_enc),
             (unsigned)total_len);

cleanup:
    if (cb_installed) {
        fn_clr_cb();
    }
    free(cached_a);
    free(cached_b);
    free(jpg_buf);
    if (!skip_free) {
        pb_hw_munmap_pa(va_in, pa_in, sz_in);
        pb_hw_munmap_pa(va_uyvy, pa_uyvy, sz_uyvy);
        pb_hw_munmap_pa(va_ssyc, pa_ssyc, sz_ssyc);
        pb_hw_munmap_pa(va_jout, pa_jout, sz_jout);
        if (uh_in)   (void)zvp_hal_dmm_free(uh_in);
        if (uh_uyvy) (void)zvp_hal_dmm_free(uh_uyvy);
        if (uh_ssyc) (void)zvp_hal_dmm_free(uh_ssyc);
        if (uh_jout) (void)zvp_hal_dmm_free(uh_jout);
    }
    pthread_mutex_unlock(&s_pb_hw_dec_mu);
    return rc;
}
#endif

#if ZVP_FEAT_BEAUTY_PROBE
static int mod_beauty_probe_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)rt;
    (void)c1_code;
    /* 默认开启只读观测探针（init 阶段 libObj 若未就绪由 tick 自动补挂） */
    (void)zvp_beauty_probe_init();
    zvp_pb_ops_t pops;
    memset(&pops, 0, sizeof(pops));
#if !defined(ZVP_HOST_TEST)
    pops.read_sd_range      = zvp_hal_read_sd_range;
    pops.write_sd_file      = zvp_hal_write_sd_file;
    pops.mkdir              = zvp_hal_fsys_mkdir;
    pops.file_exists        = zvp_hal_file_exists;
    pops.scan_jpeg_offsets  = zvp_hal_scan_sd_jpeg_offsets;
    pops.find_latest_jpg    = pb_plat_find_latest_jpg;
    pops.list_jpgs          = pb_plat_list_jpgs;
    pops.hw_decode_jpg_rgb  = pb_plat_hw_decode_jpg_rgb;
    pops.hw_encode_jpg_rgb     = pb_plat_hw_encode_jpg_rgb;
    pops.hw_transcode_jpg_uyvy = pb_plat_hw_transcode_jpg_uyvy;
    pops.is_movie_recording = zvp_hal_is_movie_recording;
    pops.is_dexp_active     = pb_plat_is_dexp_active;
    pops.log_msg            = pb_plat_log;
#endif
    (void)zvp_pb_init(&pops);
    return 0;
}

static bool mod_beauty_probe_tick(zvp_runtime_t *rt, uint64_t now_ms,
                                  bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_overlay_sync;
    if (!rt) return false;
    bool quiescing = zvp_runtime_is_power_quiescing();
    if (quiescing) {
        zvp_beauty_probe_clear_overrides("power_quiesce");
        (void)zvp_beauty_kknr_restore("power_quiesce");
        zvp_pb_on_power_quiesce();
        return false;
    }
    bool menu_vis = rt->input.menu_visible && rt->plugin_active;
    /* 菜单关闭时立即撤销所有实验覆盖，保证纯原厂拍摄 */
    if (!menu_vis) {
        zvp_beauty_probe_clear_overrides("menu_hidden");
    }
    if (zvp_beauty_probe_tick(now_ms, menu_vis)) {
        if (rt->ui.built && rt->input.menu_visible &&
            rt->ui.active_page == ZVP_PAGE_IMAGING && out_need_ui_refresh) {
            *out_need_ui_refresh = true;
        }
    }
    if (zvp_pb_tick(now_ms)) {
        if (rt->ui.built && rt->input.menu_visible &&
            rt->ui.active_page == ZVP_PAGE_IMAGING && out_need_ui_refresh) {
            *out_need_ui_refresh = true;
        }
    }
    return false;
}

static void mod_beauty_probe_power_quiesce(zvp_runtime_t *rt)
{
    (void)rt;
    zvp_beauty_probe_clear_overrides("power_quiesce_cb");
    (void)zvp_beauty_kknr_restore("power_quiesce_cb");
    zvp_pb_on_power_quiesce();
}

static int mod_beauty_probe_reset_factory(zvp_runtime_t *rt)
{
    (void)rt;
    zvp_beauty_probe_clear_overrides("factory_reset");
    (void)zvp_beauty_kknr_restore("factory_reset");
    zvp_beauty_probe_set_auto_install(true);
    zvp_pb_reset_factory();
    return 0;
}

static void mod_beauty_probe_shutdown(zvp_runtime_t *rt)
{
    (void)rt;
    zvp_beauty_probe_clear_overrides("shutdown");
    (void)zvp_beauty_kknr_restore("shutdown");
    zvp_pb_shutdown();
    zvp_beauty_probe_uninstall();
}

static const zvp_module_t k_mod_beauty_probe = {
    .name            = "beauty_probe",
    .init            = mod_beauty_probe_init,
    .tick            = mod_beauty_probe_tick,
    .on_power_quiesce = mod_beauty_probe_power_quiesce,
    .reset_factory   = mod_beauty_probe_reset_factory,
    .shutdown        = mod_beauty_probe_shutdown,
};
#endif /* ZVP_FEAT_BEAUTY_PROBE */

#if ZVP_FEAT_REC_LOCK
static int mod_rec_lock_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_rec_lock_ops_t rops;
    zvp_bridge_init_rec_lock_ops(&rops);
    rt->handled_awb_lock_seq = __atomic_load_n(&rt->input.awb_lock_toggle_seq, __ATOMIC_ACQUIRE);
    return zvp_rec_lock_init(&rt->rec_lock, &rops);
}

static bool mod_rec_lock_tick(zvp_runtime_t *rt, uint64_t now_ms,
                              bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_ui_refresh;
    if (zvp_runtime_is_power_quiescing()) {
        return false;
    }
    /* 唤醒静默窗口 + 额外 settle 内暂缓 rec_lock 轮询，避免敲打尚未就绪的 viewUnified2 WB 读取 (#152/#180) */
    if (rt->wake_quiet_until_ms != 0u && now_ms < rt->wake_quiet_until_ms + ZVP_WAKE_EXTRA_SETTLE_MS) {
        return false;
    }
    bool overlay_dirty = false;
    uint32_t cur_seq = __atomic_load_n(&rt->input.awb_lock_toggle_seq, __ATOMIC_ACQUIRE);
    if (cur_seq != rt->handled_awb_lock_seq) {
        rt->handled_awb_lock_seq = cur_seq;
        if (rt->guard_cleared) {
            bool prev_vis = zvp_rec_lock_is_awb_locked(&rt->rec_lock);
            (void)zvp_rec_lock_toggle_manual_awb(&rt->rec_lock, now_ms);
            if (zvp_rec_lock_is_awb_locked(&rt->rec_lock) != prev_vis) {
                overlay_dirty = true;
            }
        }
    }
    if (zvp_rec_lock_tick(&rt->rec_lock, now_ms, rt->guard_cleared)) {
        overlay_dirty = true;
    }
    if (overlay_dirty && out_need_overlay_sync) {
        *out_need_overlay_sync = true;
    }
    return false;
}

static bool mod_rec_lock_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    if (rt->wake_quiet_until_ms != 0u && now_ms < rt->wake_quiet_until_ms + ZVP_WAKE_EXTRA_SETTLE_MS) {
        return false;
    }
    uint32_t cur_seq = __atomic_load_n(&rt->input.awb_lock_toggle_seq, __ATOMIC_ACQUIRE);
    return cur_seq != rt->handled_awb_lock_seq ||
           zvp_rec_lock_needs_fast_tick(&rt->rec_lock);
}

static void mod_rec_lock_power_quiesce(zvp_runtime_t *rt)
{
    zvp_rec_lock_release_all(&rt->rec_lock, zvp_monotonic_ms(), "power_quiesce");
}

static int mod_rec_lock_reset_factory(zvp_runtime_t *rt)
{
    return zvp_rec_lock_reset_factory(&rt->rec_lock, zvp_monotonic_ms());
}

static void mod_rec_lock_shutdown(zvp_runtime_t *rt)
{
    zvp_rec_lock_shutdown(&rt->rec_lock, zvp_monotonic_ms());
}

static const zvp_module_t k_mod_rec_lock = {
    .name             = "rec_lock",
    .init             = mod_rec_lock_init,
    .tick             = mod_rec_lock_tick,
    .needs_fast_tick  = mod_rec_lock_needs_fast_tick,
    .on_power_quiesce = mod_rec_lock_power_quiesce,
    .reset_factory    = mod_rec_lock_reset_factory,
    .shutdown         = mod_rec_lock_shutdown,
};
#endif /* ZVP_FEAT_REC_LOCK */

static const zvp_module_t k_mod_input = {
    .name             = "input",
    .init             = mod_input_init,
    .tick             = mod_input_tick,
    .needs_fast_tick  = mod_input_needs_fast_tick,
    .on_power_quiesce = mod_input_power_quiesce,
    .reset_factory    = mod_input_reset_factory,
};

#if ZVP_FEAT_CRAW
#if ZVP_FEAT_HIRES
static int usb_rec_set_og_cb(void *user, uint8_t og_preset)
{
    zvp_runtime_t *rt = (zvp_runtime_t *)user;
    if (!rt) return -1;
    zvp_opengate_mode_t want_og = (og_preset == 2u) ? ZVP_OPENGATE_MODE_BINNING_24P
                                : (og_preset == 1u) ? ZVP_OPENGATE_MODE_BINNING_30P
                                                    : ZVP_OPENGATE_MODE_OFF;
    if (want_og != ZVP_OPENGATE_MODE_OFF) {
        /* #175/#181：启用 OpenGate 前先确保机身切到原厂 HD 录制规格 */
        zvp_movie_spec_t want_spec = (want_og == ZVP_OPENGATE_MODE_BINNING_24P)
                                         ? ZVP_MOVIE_SPEC_HD_24P : ZVP_MOVIE_SPEC_HD_30P;
        int mrc = zvp_bridge_sync_movie_rec_preset(want_spec);
        if (mrc != 0) {
            zvp_logf("[usb_rec] OpenGate blocked: HD sync rc=%d og_preset=%u",
                     mrc, (unsigned)og_preset);
            return mrc;
        }
    }
    int rc = 0;
    if (rt->opengate.mode != want_og) {
        rc = zvp_opengate_set_mode(&rt->opengate, want_og);
    }
    if (rc == 0 && want_og == ZVP_OPENGATE_MODE_OFF) {
        zvp_movie_spec_t want_spec = ZVP_MOVIE_SPEC_HD_30P;
        (void)zvp_bridge_sync_movie_rec_preset(want_spec);
    }
    return rc;
}

static int usb_rec_get_og_cb(void *user)
{
    const zvp_runtime_t *rt = (const zvp_runtime_t *)user;
    if (!rt) return 0;
    if (rt->opengate.mode == ZVP_OPENGATE_MODE_BINNING_24P) return 2;
    if (rt->opengate.mode == ZVP_OPENGATE_MODE_BINNING_30P) return 1;
    return 0;
}
#endif

static int mod_craw_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_craw_platform_ops_t craw_ops;
    zvp_bridge_init_craw_ops(&craw_ops);
    zvp_craw_init(&rt->craw, &craw_ops);
    zvp_usb_rec_init(&rt->usb_rec, craw_ops.log_msg);
    zvp_usb_rec_attach_craw(&rt->usb_rec, &rt->craw);
#if ZVP_FEAT_HIRES
    zvp_usb_rec_attach_opengate_cb(&rt->usb_rec, usb_rec_set_og_cb, usb_rec_get_og_cb, rt);
#endif
    zvp_usb_host_probe_init(&rt->usb_host_probe);
    return 0;
}

static bool mod_craw_tick(zvp_runtime_t *rt, uint64_t now_ms,
                          bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_overlay_sync;
    if (rt->craw.liro_installed &&
        (rt->ui.active_page == ZVP_PAGE_IMAGING || rt->craw.mode != ZVP_CRAW_LIRO_BYPASS)) {
        uint32_t prev_wseq  = rt->craw.shm_snap.write_seq;
        uint32_t prev_rec   = rt->craw.shm_snap.rec_state;
        uint32_t prev_flags = rt->craw.shm_snap.flags;
        uint32_t prev_slots = rt->craw.total_slots;
        uint8_t  prev_og    = (uint8_t)rt->opengate.mode;
        (void)zvp_craw_poll_telemetry(&rt->craw, now_ms);
        if (rt->ui.built && rt->input.menu_visible && rt->ui.active_page == ZVP_PAGE_IMAGING &&
            (prev_wseq  != rt->craw.shm_snap.write_seq ||
             prev_rec   != rt->craw.shm_snap.rec_state ||
             prev_flags != rt->craw.shm_snap.flags ||
             prev_slots != rt->craw.total_slots ||
             prev_og    != (uint8_t)rt->opengate.mode)) {
            if (out_need_ui_refresh) *out_need_ui_refresh = true;
        }
    }
    (void)zvp_usb_rec_poll(&rt->usb_rec, now_ms, rt->craw.total_slots, rt->craw.frame_bytes);
    return false;
}

static bool mod_craw_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    (void)now_ms;
    return rt->craw.liro_installed &&
           (rt->ui.active_page == ZVP_PAGE_IMAGING || rt->craw.mode != ZVP_CRAW_LIRO_BYPASS);
}

static int mod_craw_reset_factory(zvp_runtime_t *rt)
{
    int rc = zvp_craw_shutdown(&rt->craw);
    zvp_usb_rec_shutdown(&rt->usb_rec);
    return rc;
}

static void mod_craw_power_quiesce(zvp_runtime_t *rt)
{
    /* 关机/OFF 首帧立即停录、卸载 LIRO VTable 并归还 100MiB DMM 池，避免拖到唤醒后才释放导致镜头不收回或黑屏 */
    if (!rt) return;
    if (!rt->craw.liro_installed && !rt->craw.pool_allocated &&
        rt->craw.mode == ZVP_CRAW_LIRO_BYPASS && !rt->craw.usb_stream_active) {
        return;
    }
    rt->craw.usb_stream_active = false;
    (void)zvp_craw_set_mode(&rt->craw, ZVP_CRAW_LIRO_BYPASS);
}

static void mod_craw_on_resume(zvp_runtime_t *rt, const char *reason)
{
    (void)reason;
    /* 唤醒后若无活跃 USB 拉流会话，安全切回 BYPASS 并卸载 LIRO / 释放 DMM 池，防黑屏/无法录制/USB 异常 */
    if (rt && (rt->craw.liro_installed || rt->craw.pool_allocated) &&
        !rt->craw.usb_stream_active) {
        (void)zvp_craw_set_mode(&rt->craw, ZVP_CRAW_LIRO_BYPASS);
    }
}

static void mod_craw_shutdown(zvp_runtime_t *rt)
{
    (void)zvp_craw_shutdown(&rt->craw);
    zvp_usb_rec_shutdown(&rt->usb_rec);
}

static const zvp_module_t k_mod_craw = {
    .name             = "craw",
    .init             = mod_craw_init,
    .tick             = mod_craw_tick,
    .needs_fast_tick  = mod_craw_needs_fast_tick,
    .on_power_quiesce = mod_craw_power_quiesce,
    .on_resume        = mod_craw_on_resume,
    .reset_factory    = mod_craw_reset_factory,
    .shutdown         = mod_craw_shutdown,
};
#endif /* ZVP_FEAT_CRAW */

#if ZVP_FEAT_WIFI_SHELL
#define ZVP_WIFI_SHELL_AUTO_FLAG "/log/zvp_wifi_shell.auto"

static int mod_wifi_shell_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_wifi_shell_init(&rt->wifi_shell, ZVP_WIFI_SHELL_DEFAULT_PORT, zvp_hal_log_msg);
    zvp_wifi_shell_set_sd_reader(&rt->wifi_shell, zvp_bridge_read_sd_file);
    if (zvp_hal_file_exists(ZVP_WIFI_SHELL_AUTO_FLAG) ||
        zvp_hal_file_exists("B:/zvp_wifi_shell.auto") ||
        zvp_hal_file_exists("A:/zvp_wifi_shell.auto")) {
        int rc = zvp_wifi_shell_set_enabled(&rt->wifi_shell, true);
        zvp_logf("[wifi_shell] boot auto-enable rc=%d", rc);
    }
    return 0;
}

static bool mod_wifi_shell_tick(zvp_runtime_t *rt, uint64_t now_ms,
                                bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_overlay_sync;
    static uint8_t  s_prev_state = 0xFFu;
    static uint8_t  s_prev_net   = 0xFFu;
    static uint32_t s_prev_cmds  = 0u;
    static char     s_prev_ip[32] = {0};

    zvp_wifi_shell_poll(&rt->wifi_shell, now_ms);
    if (__atomic_load_n(&rt->wifi_shell.quiesced_for_sleep, __ATOMIC_ACQUIRE) &&
        !rt->wifi_shell.enabled &&
        rt->wifi_shell.resume_after_ms != 0u &&
        now_ms >= rt->wifi_shell.resume_after_ms) {
        rt->wifi_shell.resume_after_ms = 0u;
        int rc = zvp_wifi_shell_set_enabled(&rt->wifi_shell, true);
        zvp_logf("[wifi_shell] wake auto-resume rc=%d", rc);
    }
    if (rt->ui.built && rt->input.menu_visible && rt->ui.active_page == ZVP_PAGE_SYSTEM) {
        if (s_prev_state != rt->wifi_shell.state ||
            s_prev_net   != rt->wifi_shell.net_mode ||
            s_prev_cmds  != rt->wifi_shell.cmds_served ||
            strcmp(s_prev_ip, rt->wifi_shell.local_ip) != 0) {
            s_prev_state = rt->wifi_shell.state;
            s_prev_net   = rt->wifi_shell.net_mode;
            s_prev_cmds  = rt->wifi_shell.cmds_served;
            snprintf(s_prev_ip, sizeof(s_prev_ip), "%s", rt->wifi_shell.local_ip);
            if (out_need_ui_refresh) *out_need_ui_refresh = true;
        }
    }
    return false;
}

static void mod_wifi_shell_power_quiesce(zvp_runtime_t *rt)
{
    if (!rt) return;
    if (zvp_wifi_shell_is_wifi_active(&rt->wifi_shell)) {
        zvp_wifi_shell_quiesce(&rt->wifi_shell);
    }
}

static void mod_wifi_shell_on_resume(zvp_runtime_t *rt, const char *reason)
{
    (void)reason;
    if (!rt) return;
    if (__atomic_load_n(&rt->wifi_shell.quiesced_for_sleep, __ATOMIC_ACQUIRE) &&
        !rt->wifi_shell.enabled) {
        /* 避开 3s 唤醒静默窗，4s 后再自动重连 WiFi Shell，不与镜头伸出/取景恢复抢 SDIO 与电源 */
        rt->wifi_shell.resume_after_ms = zvp_monotonic_ms() + 4000u;
    }
}

static int mod_wifi_shell_reset_factory(zvp_runtime_t *rt)
{
    (void)zvp_hal_remove_file(ZVP_WIFI_SHELL_AUTO_FLAG);
    return zvp_wifi_shell_set_enabled(&rt->wifi_shell, false);
}

static void mod_wifi_shell_shutdown(zvp_runtime_t *rt)
{
    zvp_wifi_shell_shutdown(&rt->wifi_shell);
}

static const zvp_module_t k_mod_wifi_shell = {
    .name             = "wifi_shell",
    .init             = mod_wifi_shell_init,
    .tick             = mod_wifi_shell_tick,
    .on_power_quiesce = mod_wifi_shell_power_quiesce,
    .on_resume        = mod_wifi_shell_on_resume,
    .reset_factory    = mod_wifi_shell_reset_factory,
    .shutdown         = mod_wifi_shell_shutdown,
};
#endif /* ZVP_FEAT_WIFI_SHELL */

static const zvp_module_t *const k_modules[] = {
#if ZVP_FEAT_CRAW
    &k_mod_craw,
#endif
#if ZVP_FEAT_HIRES
    &k_mod_hires,
    &k_mod_opengate,
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    &k_mod_safety,
#endif
#if ZVP_FEAT_FOCUS_BRACKET
    &k_mod_fb,
#endif
#if ZVP_FEAT_FILM_BRACKET
    &k_mod_fbrk,
#endif
#if ZVP_FEAT_DOUBLE_EXP
    &k_mod_dexp,
#endif
#if ZVP_FEAT_VIDEO_META
    &k_mod_video_meta,
#endif
#if ZVP_FEAT_LIVE_PHOTO
    &k_mod_live_photo,
#endif
#if ZVP_FEAT_FILTER_LOG
    &k_mod_filter_log,
#endif
#if ZVP_FEAT_POSE_GUIDE
    &k_mod_pose,
#endif
#if ZVP_FEAT_WIFI5G
    &k_mod_wifi,
#endif
#if ZVP_FEAT_WIFI_SHELL
    &k_mod_wifi_shell,
#endif
#if ZVP_FEAT_FILE_SHARE
    &k_mod_share,
#endif
    &k_mod_recovery,
#if ZVP_FEAT_SOUND
    &k_mod_sound,
#endif
#if ZVP_FEAT_ASPECT
    &k_mod_aspect,
#endif
#if ZVP_FEAT_LUT
    &k_mod_lut,
#endif
#if ZVP_FEAT_COLOR_CAL
    &k_mod_color_cal,
#endif
#if ZVP_ENABLE_RAW14_PATCH
    &k_mod_raw14_patch,
#endif
#if ZVP_ENABLE_AWB_PATCH
    &k_mod_awb_patch,
#endif
#if ZVP_FEAT_BEAUTY_PROBE
    &k_mod_beauty_probe,
#endif
#if ZVP_FEAT_REC_LOCK
    &k_mod_rec_lock,
#endif
    &k_mod_input,
};

const zvp_module_t *const *zvp_modules_get(size_t *out_count)
{
    if (out_count) {
        *out_count = sizeof(k_modules) / sizeof(k_modules[0]);
    }
    return k_modules;
}
