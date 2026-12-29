#include <string.h>
#include <errno.h>
#include "zvp_module.h"
#include "zvp_runtime.h"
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
#if ZVP_FEAT_WIFI_SHELL || ZVP_FEAT_CRAW
#include "../src/hal/zvp_hal.h"
#include <stdio.h>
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
static int mod_share_init(zvp_runtime_t *rt, uint32_t c1_code)
{
    (void)c1_code;
    zvp_share_platform_ops_t ops;
    memset(&ops, 0, sizeof(ops));
#if !defined(ZVP_HOST_TEST)
    (void)zvp_bridge_init_share_ops(&ops);
#endif
    zvp_share_init(&rt->share, &ops);
    (void)zvp_share_load_config(&rt->share);
    rt->handled_share_toggle_seq = __atomic_load_n(&rt->input.share_toggle_seq, __ATOMIC_ACQUIRE);
    return 0;
}

static bool mod_share_tick(zvp_runtime_t *rt, uint64_t now_ms,
                           bool *out_need_ui_refresh, bool *out_need_overlay_sync)
{
    (void)out_need_overlay_sync;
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
    bool sub_open = false;
#if !defined(ZVP_HOST_TEST)
    sub_open = zvp_ui_share_subpage_is_open();
#endif
    bool sh_active = rt->share.busy || rt->share.state != ZVP_SHARE_OFF ||
                     rt->share.http_running || rt->share.ftp_uploading;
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
    return cur_seq != rt->handled_share_toggle_seq;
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
        (rt->wake_quiet_until_ms == 0u || now_ms >= rt->wake_quiet_until_ms + ZVP_WAKE_EXTRA_SETTLE_MS)) {
        char reason_buf[24];
        snprintf(reason_buf, sizeof(reason_buf), "%s",
                 rt->cal_resume_reason[0] ? rt->cal_resume_reason : "?");
        rt->cal_resume_pending = false;
        rt->cal_resume_reason[0] = '\0';
        zvp_logf("[wake] cal restore begin (%s)", reason_buf);
        int vrc = zvp_color_cal_verify_once(&rt->color_cal);
        zvp_logf("[wake] cal restore end rc=%d reapply=%u wake_reapply=%u src=%u",
                 vrc,
                 (unsigned)rt->color_cal.reapply_count,
                 (unsigned)rt->color_cal.wake_reapply_count,
                 (unsigned)rt->color_cal.src_active_count);
        if (vrc > 0) {
            zvp_logf("[cal] 休眠/息屏唤醒(%s)检测到重置，已重刷 Slot0 (#%u wake=%u src=%u)",
                     reason_buf,
                     (unsigned)rt->color_cal.reapply_count,
                     (unsigned)rt->color_cal.wake_reapply_count,
                     (unsigned)rt->color_cal.src_active_count);
        } else if (vrc == -EAGAIN && rt->color_cal.wake_reapply_count > 0u) {
            zvp_logf("[cal] 唤醒重刷已达上限，本次仅校验不下发 (wake=%u)",
                     (unsigned)rt->color_cal.wake_reapply_count);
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
    (void)now_ms;
    return zvp_color_cal_needs_fast_tick(&rt->color_cal);
}

static void mod_color_cal_resume(zvp_runtime_t *rt, const char *reason)
{
    rt->cal_resume_pending = true;
    snprintf(rt->cal_resume_reason, sizeof(rt->cal_resume_reason), "%s",
             reason ? reason : "?");
}

static int mod_color_cal_reset_factory(zvp_runtime_t *rt)
{
    rt->cal_resume_pending = false;
    rt->cal_resume_reason[0] = '\0';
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
    return 0;
}

static bool mod_input_needs_fast_tick(const zvp_runtime_t *rt, uint64_t now_ms)
{
    (void)now_ms;
    return zvp_input_has_active_overlay(&rt->input) ||
           rt->input.c1_is_down || rt->input.fn_is_down || rt->input.del_is_down ||
           zvp_input_center_pending(&rt->input) ||
           rt->input.mode_dial_w.down || rt->input.mode_dial_t.down;
}

static int mod_input_reset_factory(zvp_runtime_t *rt)
{
    zvp_input_set_c1_mode(&rt->input, ZVP_C1_MODE_SHORT_EXCLUSIVE);
    zvp_input_set_zoom_map(&rt->input, ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_STOCK);
    zvp_input_set_safety_hotkey(&rt->input, 0u);
    int zoom_rc = zvp_runtime_sync_zoom_backup();
    zvp_input_set_auto_flip(&rt->input, true);
    zvp_input_set_edge_swipe_enabled(&rt->input, true);
    zvp_input_set_pose_edge_swipe_enabled(&rt->input, true);
    zvp_input_set_skip_sq_enabled(&rt->input, false);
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
    .name            = "input",
    .init            = mod_input_init,
    .needs_fast_tick = mod_input_needs_fast_tick,
    .reset_factory   = mod_input_reset_factory,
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
