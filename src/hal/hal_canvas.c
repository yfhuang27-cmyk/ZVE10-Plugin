#define _GNU_SOURCE
#include "zvp_hal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static unsigned long parse_u32_simple(const char *s)
{
    unsigned long val = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        while (*s) {
            unsigned d;
            if (*s >= '0' && *s <= '9') d = (unsigned)(*s - '0');
            else if (*s >= 'a' && *s <= 'f') d = (unsigned)(*s - 'a' + 10);
            else if (*s >= 'A' && *s <= 'F') d = (unsigned)(*s - 'A' + 10);
            else break;
            val = (val << 4) | d;
            s++;
        }
    } else {
        while (*s >= '0' && *s <= '9') {
            val = val * 10u + (unsigned)(*s - '0');
            s++;
        }
    }
    return val;
}

typedef void    *(*fn_ws_get_instance_t)(void);
typedef void    *(*fn_ws_layer_op_t)(void *ws, const uint32_t *core_id);
typedef void     (*fn_layer_bool_t)(void *layer, bool val);
typedef void     (*fn_layer_void_t)(void *layer);

typedef void     (*fn_cacheimg_ctor_t)(void *self);
typedef void     (*fn_cacheimg_size_t)(void *self, float w, float h);
typedef void     (*fn_cacheimg_clear_t)(void *self, uint32_t ccolor_packed);

typedef void     (*fn_widget_set_layer_t)(void *w, const uint32_t *core_id);
typedef void     (*fn_widget_set_pos_t)(void *w, const float xy[2]);
typedef void     (*fn_widget_set_size_t)(void *w, float w_px, float h_px);
typedef void     (*fn_widget_void_t)(void *w);
typedef void     (*fn_widget_ctor_t)(void *w);
typedef void     (*fn_widget_set_anim_t)(void *w, bool en);
typedef void     (*fn_widget_set_passive_t)(void *w, bool en);
typedef uint8_t  (*fn_widget_get_arena_t)(void *w);

typedef void    *(*fn_resmgr_get_instance_t)(void);
typedef int      (*fn_resmgr_create_img_t)(const void *param, void *img_data);
typedef void     (*fn_create_param_ctor_t)(void *param, uint16_t w, uint16_t h, int fmt);
typedef void     (*fn_create_param_arena_t)(void *param, uint8_t arena_id);

typedef void    *(*fn_img_sys_get_t)(void *img_data);
typedef uint32_t (*fn_img_get_resid_t)(const void *img_data);
typedef int      (*fn_img_get_fmt_t)(const void *img_data);
typedef void     (*fn_img_ctor_t)(void *img_data);
typedef void     (*fn_img_dtor_t)(void *img_data);
typedef void     (*fn_img_detach_t)(void *img_data);
typedef void    *(*fn_gfx_get_internal_t)(void *gfx_img);
typedef void     (*fn_widget_set_rgba8888_t)(void *w);
typedef int      (*fn_fbrm_set_pref_t)(int pref);

typedef int      (*fn_grm_lock_bits_t)(void *bmp, int plane, void **out_bits);
typedef int      (*fn_grm_unlock_bits_t)(void *bmp);
typedef int      (*fn_grm_row_pixels_t)(void *bmp, uint16_t *out_px);

typedef void     (*fn_sprite_set_img_t)(void *sprite, uint32_t res_id, uint32_t flag);
typedef void     (*fn_sprite_invalidate_t)(void *sprite);
typedef void     (*fn_element_invalidate_t)(void *elem, int check_rect);
typedef void     (*fn_element_mark_dirty_t)(void *elem);
typedef void     (*fn_gfximg_set_dirty_t)(void *gfx_img);
typedef uint32_t (*fn_core_id_gen_t)(const char *name);

typedef struct zvp_libobj_api {
    fn_ws_get_instance_t    ws_get_instance;
    fn_ws_layer_op_t        ws_get_layer;
    fn_ws_layer_op_t        ws_create_layer;
    fn_layer_bool_t         layer_set_active;
    fn_layer_bool_t         layer_set_clear;
    fn_layer_void_t         layer_move_last;

    fn_cacheimg_ctor_t      cacheimg_ctor;
    fn_cacheimg_size_t      cacheimg_set_size;
    fn_cacheimg_clear_t     cacheimg_clear;

    fn_widget_set_layer_t   widget_set_layer;
    fn_widget_set_pos_t     widget_set_pos;
    fn_widget_set_size_t    widget_set_size;
    fn_widget_void_t        widget_move_last;
    fn_widget_ctor_t        widget_ctor;
    fn_widget_set_anim_t    widget_set_anim;
    fn_widget_set_passive_t widget_set_passive;
    fn_widget_get_arena_t   widget_get_arena;
    uintptr_t               addr_widgetbase_on_animate;

    fn_resmgr_get_instance_t resmgr_get_instance;
    fn_resmgr_create_img_t   resmgr_create_img;
    fn_create_param_ctor_t   create_param_ctor;
    fn_create_param_arena_t  create_param_arena;

    fn_img_sys_get_t        img_sys_get;
    fn_img_get_resid_t      img_get_resid;
    fn_img_get_fmt_t        img_get_fmt;
    fn_img_ctor_t           img_ctor;
    fn_img_dtor_t           img_dtor;
    fn_img_detach_t         img_detach;
    fn_gfx_get_internal_t   gfx_get_internal;
    fn_widget_set_rgba8888_t widget_set_rgba8888;
    fn_fbrm_set_pref_t      fbrm_set_pref;

    fn_grm_lock_bits_t      grm_lock_bits;
    fn_grm_unlock_bits_t    grm_unlock_bits;
    fn_grm_row_pixels_t     grm_row_pixels;

    fn_sprite_set_img_t      sprite_set_img;
    fn_sprite_invalidate_t   sprite_invalidate;
    fn_element_invalidate_t  element_invalidate;
    fn_element_mark_dirty_t  element_mark_dirty;
    fn_gfximg_set_dirty_t    gfximg_set_dirty;
    fn_core_id_gen_t         core_id_gen;
} zvp_libobj_api_t;

static zvp_libobj_api_t s_obj;
static int s_zvp_pix_mode = 0; /* 0: RGBA4444, 3: RGB565, 4: BGR565, 5: ARGB1555 */

static void zvp_ticker_on_animate_trampoline(void *self)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt && rt->bridge.orig_on_animate) {
        rt->bridge.orig_on_animate(self);
    }
    zvp_runtime_ui_frame_tick();
}

static int resolve_libobj_symbols(zvp_native_bridge_t *br)
{
    if (br->symbols_resolved) {
        return 0;
    }

    uintptr_t libobj_base = zvp_hal_find_module_base("libObj.so");
    if (!libobj_base) {
        return -1;
    }

#define RESOLVE_REQ(field, type, sym) do { \
    s_obj.field = (type)zvp_hal_find_sym(sym, NULL); \
    if (!s_obj.field) { \
        zvp_logf("dlsym 缺失关键符号: %s", sym); \
        return -1; \
    } \
} while (0)

#define RESOLVE_OPT(field, type, sym) do { \
    s_obj.field = (type)zvp_hal_find_sym(sym, NULL); \
} while (0)

    RESOLVE_REQ(ws_get_instance, fn_ws_get_instance_t, "_ZN2ux6wgtsys12WidgetSystem15sys_getInstanceEv");
    RESOLVE_REQ(ws_get_layer, fn_ws_layer_op_t, "_ZNK2ux6wgtsys12WidgetSystem8getLayerERKNS_4core2IDE");
    RESOLVE_REQ(ws_create_layer, fn_ws_layer_op_t, "_ZN2ux6wgtsys12WidgetSystem11createLayerERKNS_4core2IDE");
    RESOLVE_REQ(layer_set_active, fn_layer_bool_t, "_ZN2ux6wgtsys5Layer9setActiveEb");
    RESOLVE_OPT(layer_set_clear, fn_layer_bool_t, "_ZN2ux6wgtsys5Layer8setClearEb");
    RESOLVE_OPT(layer_move_last, fn_layer_void_t, "_ZN2ux6wgtsys9LayerBase8moveLastEv");

    RESOLVE_REQ(cacheimg_ctor, fn_cacheimg_ctor_t, "_ZN15GEN_CacheInsImgC1Ev");
    RESOLVE_REQ(cacheimg_set_size, fn_cacheimg_size_t, "_ZN15GEN_CacheInsImg7setSizeEff");
    RESOLVE_OPT(cacheimg_clear, fn_cacheimg_clear_t, "_ZN15GEN_CacheInsImg10clearImageEN6stella6CColorE");

    RESOLVE_REQ(widget_set_layer, fn_widget_set_layer_t, "_ZN2ux6wgtsys6Widget10setLayerIDERKNS_4core2IDE");
    RESOLVE_REQ(widget_set_pos, fn_widget_set_pos_t, "_ZN2ux6wgtsys6Widget11setLocalPosERKNS_4core7Vector2E");
    RESOLVE_REQ(widget_set_size, fn_widget_set_size_t, "_ZN2ux6wgtsys6Widget7setSizeEff");
    RESOLVE_OPT(widget_move_last, fn_widget_void_t, "_ZN2ux6wgtsys6Widget8moveLastEv");
    RESOLVE_REQ(widget_ctor, fn_widget_ctor_t, "_ZN2ux6wgtsys6WidgetC1Ev");
    RESOLVE_REQ(widget_set_anim, fn_widget_set_anim_t, "_ZN2ux6wgtsys10WidgetBase10setAnimateEb");
    RESOLVE_OPT(widget_set_passive, fn_widget_set_passive_t, "_ZN2ux6wgtsys6Widget16setPassiveRegionEb");
    RESOLVE_OPT(widget_get_arena, fn_widget_get_arena_t, "_ZN13AppWidgetBase10getArenaIDEv");

    void *on_anim_ptr = zvp_hal_find_sym("_ZN2ux6wgtsys10WidgetBase9onAnimateEv", NULL);
    s_obj.addr_widgetbase_on_animate = (uintptr_t)on_anim_ptr;

    RESOLVE_OPT(resmgr_get_instance, fn_resmgr_get_instance_t, "_ZN2ux6resmgr15ResourceManager15sys_getInstanceEv");
    RESOLVE_REQ(resmgr_create_img, fn_resmgr_create_img_t, "_ZN2ux6resmgr15ResourceManager11createImageERKN5libra16CreateImageParamEPNS2_9ImageDataE");
    RESOLVE_REQ(create_param_ctor, fn_create_param_ctor_t, "_ZN5libra16CreateImageParamC1Etti");
    RESOLVE_OPT(create_param_arena, fn_create_param_arena_t, "_ZN5libra16CreateImageParam10setArenaIDEh");

    RESOLVE_REQ(img_sys_get, fn_img_sys_get_t, "_ZN5libra9ImageData16sys_getImageDataEv");
    RESOLVE_REQ(img_get_resid, fn_img_get_resid_t, "_ZNK5libra9ImageData8getResIDEv");
    RESOLVE_OPT(img_get_fmt, fn_img_get_fmt_t, "_ZNK5libra9ImageData14getPixelFormatEv");
    RESOLVE_OPT(img_ctor, fn_img_ctor_t, "_ZN5libra9ImageDataC1Ev");
    RESOLVE_OPT(img_dtor, fn_img_dtor_t, "_ZN5libra9ImageDataD1Ev");
    RESOLVE_OPT(img_detach, fn_img_detach_t, "_ZN5libra9ImageData6detachEv");
    RESOLVE_REQ(gfx_get_internal, fn_gfx_get_internal_t, "_ZN2ux4core13GraphicsImage21sys_getInternalObjectEPv");
    RESOLVE_OPT(widget_set_rgba8888, fn_widget_set_rgba8888_t, "_ZN20LayoutableWidgetBase11setRGBA8888Ev");
    RESOLVE_OPT(fbrm_set_pref, fn_fbrm_set_pref_t, "GRM_fbrmSetScreenPreference");

    RESOLVE_REQ(grm_lock_bits, fn_grm_lock_bits_t, "GRM_bitmapWriteLockBits");
    RESOLVE_REQ(grm_unlock_bits, fn_grm_unlock_bits_t, "GRM_bitmapWriteUnlockBits");
    RESOLVE_OPT(grm_row_pixels, fn_grm_row_pixels_t, "GRM_bitmapGetRowPixelCount");

    RESOLVE_OPT(core_id_gen, fn_core_id_gen_t, "_ZN2ux4core2ID5genIDEPKc");

#undef RESOLVE_REQ
#undef RESOLVE_OPT

    uintptr_t s_set_addr = libobj_base + (ZVP_OFF_SPRITE_SET_IMG & ~1u);
    uintptr_t s_inv_addr = libobj_base + (ZVP_OFF_SPRITE_INVALIDATE & ~1u);
    uintptr_t e_inv_addr = libobj_base + (ZVP_OFF_ELEMENT_INVALIDATE & ~1u);
    uintptr_t e_drt_addr = libobj_base + (ZVP_OFF_ELEMENT_MARK_DIRTY & ~1u);
    uintptr_t g_drt_addr = libobj_base + (ZVP_OFF_GFXIMG_SET_DIRTY & ~1u);
    if (*(const uint16_t *)s_set_addr == 0xF1B1u) {
        s_obj.sprite_set_img = (fn_sprite_set_img_t)(s_set_addr | 1u);
    }
    if (*(const uint16_t *)s_inv_addr == 0xB5F0u) {
        s_obj.sprite_invalidate = (fn_sprite_invalidate_t)(s_inv_addr | 1u);
    }
    if (*(const uint16_t *)e_inv_addr == 0xB5B0u) {
        s_obj.element_invalidate = (fn_element_invalidate_t)(e_inv_addr | 1u);
    }
    if (*(const uint16_t *)e_drt_addr == 0xB580u) {
        s_obj.element_mark_dirty = (fn_element_mark_dirty_t)(e_drt_addr | 1u);
    }
    if (*(const uint16_t *)g_drt_addr == 0xB580u) {
        s_obj.gfximg_set_dirty = (fn_gfximg_set_dirty_t)(g_drt_addr | 1u);
    }

    zvp_logf("libObj 符号解析完成: base=0x%lx sprite_inv=%p elem_inv=%p elem_dirty=%p gfx_dirty=%p onAnimate=%p",
             (unsigned long)libobj_base,
             (void *)s_obj.sprite_invalidate,
             (void *)s_obj.element_invalidate,
             (void *)s_obj.element_mark_dirty,
             (void *)s_obj.gfximg_set_dirty,
             (void *)s_obj.addr_widgetbase_on_animate);

    br->symbols_resolved = true;
    return 0;
}

static bool ws_timing_plausible(uint32_t step, uint64_t interval_us)
{
    return step <= 3u && interval_us >= 14000ull && interval_us <= 70000ull;
}

static void init_ws_timing_snapshot(zvp_native_bridge_t *br, void *ws)
{
    uint32_t ws_step = *(const volatile uint32_t *)((const uint8_t *)ws + 0x480u);
    uint64_t ws_interval_us = *(const volatile uint64_t *)((const uint8_t *)ws + 16u);
    br->widget_system = ws;
    br->ws_orig_step = ws_step;
    br->ws_orig_interval_us = ws_interval_us;
    if (ws_timing_plausible(ws_step, ws_interval_us)) {
        br->ws_timing_valid = true;
    }
}

bool zvp_bridge_read_ws_timing(const zvp_native_bridge_t *br,
                               uint32_t *out_step,
                               uint64_t *out_interval_us)
{
    if (!br || !br->widget_system) {
        return false;
    }
    const uint8_t *ws = (const uint8_t *)br->widget_system;
    if (out_step) {
        *out_step = *(const volatile uint32_t *)(ws + 0x480u);
    }
    if (out_interval_us) {
        *out_interval_us = *(const volatile uint64_t *)(ws + 16u);
    }
    return true;
}

int zvp_bridge_ensure_ticker(zvp_native_bridge_t *br)
{
    if (!br) {
        return -1;
    }
    if (br->ticker_ready) {
        return 0;
    }
    if (br->ticker_failed) {
        return -1;
    }
    if (resolve_libobj_symbols(br) != 0) {
        return -1;
    }

    void *ws = s_obj.ws_get_instance();
    if (!ws) {
        return -1;
    }

    uint32_t tlid = s_obj.core_id_gen ? s_obj.core_id_gen("ZVP_TICKER_LYR") : 0x9A557E11u;
    br->ticker_layer_id = tlid;
    void *tlayer = s_obj.ws_get_layer(ws, &tlid);
    if (!tlayer) {
        tlayer = s_obj.ws_create_layer(ws, &tlid);
    }
    if (!tlayer) {
        zvp_logf("createLayer(ticker) 失败 (tlid=0x%08x)", (unsigned)tlid);
        br->ticker_failed = true;
        return -1;
    }
    br->ticker_layer = tlayer;
    if (s_obj.layer_set_clear) {
        s_obj.layer_set_clear(tlayer, false);
    }

    void *tk = calloc(1, 0x300u);
    if (!tk) {
        br->ticker_failed = true;
        return -1;
    }
    s_obj.widget_ctor(tk);

    uintptr_t *orig_vt = *(uintptr_t **)tk;
    if (!orig_vt) {
        free(tk);
        br->ticker_failed = true;
        return -1;
    }

    memcpy(br->cloned_vtable, orig_vt - 2, sizeof(br->cloned_vtable));
    int slot = -1;
    if (s_obj.addr_widgetbase_on_animate != 0u) {
        for (int i = 0; i < 48; ++i) {
            if (orig_vt[i] == s_obj.addr_widgetbase_on_animate) {
                slot = i;
                break;
            }
        }
    }
    if (slot < 0 || slot >= 64) {
        slot = (int)ZVP_WIDGETBASE_ONANIMATE_SLOT_DEFAULT;
    }
    br->on_animate_slot = slot;
    br->orig_on_animate = (void (*)(void *))orig_vt[slot];
    br->cloned_vtable[slot + 2] = (uintptr_t)zvp_ticker_on_animate_trampoline;
    *(uintptr_t **)tk = &br->cloned_vtable[2];

    if (s_obj.widget_set_passive) {
        s_obj.widget_set_passive(tk, true);
    }
    s_obj.widget_set_layer(tk, &tlid);
    const float xy[2] = { 0.0f, 0.0f };
    s_obj.widget_set_pos(tk, xy);
    s_obj.widget_set_size(tk, 0.0f, 0.0f);
    s_obj.layer_set_active(tlayer, true);
    s_obj.widget_set_anim(tk, true);

    br->ticker_widget = tk;
    br->ticker_ready = true;
    init_ws_timing_snapshot(br, ws);
    zvp_logf("常驻 ticker 心跳挂载完成: tlid=0x%08x slot=%d orig=%p ws=%p step=%u interval_us=%llu valid=%d",
             (unsigned)tlid, slot, (void *)br->orig_on_animate,
             ws, (unsigned)br->ws_orig_step, (unsigned long long)br->ws_orig_interval_us,
             br->ws_timing_valid ? 1 : 0);
    return 0;
}

void zvp_bridge_set_fast_cadence(zvp_native_bridge_t *br, bool fast)
{
    if (!br || !br->widget_system) {
        return;
    }
    uint8_t *ws = (uint8_t *)br->widget_system;
    uint32_t cur_step = *(const volatile uint32_t *)(ws + 0x480u);
    uint64_t cur_interval = *(const volatile uint64_t *)(ws + 16u);

    /* 开机瞬间未命中合理范围时延迟采样，避免 ws_timing_valid 永久锁死 */
    if (!br->ws_timing_valid) {
        if (!ws_timing_plausible(cur_step, cur_interval)) {
            return;
        }
        br->ws_orig_step = cur_step;
        br->ws_orig_interval_us = cur_interval;
        br->ws_timing_valid = true;
    }

    if (fast) {
        bool need_write = (cur_step != 0u) || (cur_interval < 15000ull || cur_interval > 17000ull);
        if (!br->ws_fast_active) {
            if (ws_timing_plausible(cur_step, cur_interval)) {
                br->ws_orig_step = cur_step;
                br->ws_orig_interval_us = cur_interval;
            }
            if (need_write) {
                *(volatile uint32_t *)(ws + 0x480u) = 0u;
                *(volatile uint64_t *)(ws + 16u) = 16666ull;
            }
            br->ws_fast_active = true;
        } else if (need_write) {
            /* 加速期间被原厂改回低帧率，立即拉回 60Hz 并记录漂移次数 */
            if (ws_timing_plausible(cur_step, cur_interval)) {
                br->ws_orig_step = cur_step;
                br->ws_orig_interval_us = cur_interval;
            }
            *(volatile uint32_t *)(ws + 0x480u) = 0u;
            *(volatile uint64_t *)(ws + 16u) = 16666ull;
            br->ws_fast_reapply_cnt++;
        }
    } else {
        if (br->ws_fast_active) {
            *(volatile uint32_t *)(ws + 0x480u) = br->ws_orig_step;
            *(volatile uint64_t *)(ws + 16u) = br->ws_orig_interval_us;
            br->ws_fast_active = false;
        } else if (ws_timing_plausible(cur_step, cur_interval)) {
            br->ws_orig_step = cur_step;
            br->ws_orig_interval_us = cur_interval;
        }
    }
}

void zvp_bridge_stop_ticker(zvp_native_bridge_t *br)
{
    if (!br || !br->ticker_ready) {
        return;
    }
    if (br->ticker_widget && s_obj.widget_set_anim) {
        s_obj.widget_set_anim(br->ticker_widget, false);
    }
    if (br->ticker_layer && s_obj.layer_set_active) {
        s_obj.layer_set_active(br->ticker_layer, false);
    }
}

int zvp_bridge_ensure_canvas(zvp_native_bridge_t *br)
{
    if (!br) {
        return -1;
    }
    if (br->canvas_ready) {
        return 0;
    }
    if (br->canvas_failed) {
        return -1;
    }
    if (resolve_libobj_symbols(br) != 0) {
        return -1;
    }

    void *ws = s_obj.ws_get_instance();
    if (!ws) {
        return -1;
    }

    uint32_t lid = s_obj.core_id_gen ? s_obj.core_id_gen("ZVP_OVERLAY_LYR") : 0x9A557E10u;
    br->layer_id = lid;
    void *layer = s_obj.ws_get_layer(ws, &lid);
    if (!layer) {
        layer = s_obj.ws_create_layer(ws, &lid);
    }
    if (!layer) {
        zvp_logf("createLayer 失败 (lid=0x%08x)", (unsigned)lid);
        br->canvas_failed = true;
        return -1;
    }
    br->layer_obj = layer;
    if (s_obj.layer_set_clear) {
        s_obj.layer_set_clear(layer, false);
    }
    s_obj.layer_set_active(layer, false);

    void *cw = calloc(1, ZVP_CACHEIMG_ALLOC_SIZE);
    if (!cw) {
        br->canvas_failed = true;
        return -1;
    }
    s_obj.cacheimg_ctor(cw);

    if (s_obj.widget_set_passive) {
        s_obj.widget_set_passive(cw, true);
    }

    s_obj.widget_set_layer(cw, &lid);
    const float xy[2] = { 0.0f, 0.0f };
    s_obj.widget_set_pos(cw, xy);
    s_obj.widget_set_size(cw, (float)ZVP_SCREEN_WIDTH, (float)ZVP_SCREEN_HEIGHT);
    s_obj.cacheimg_set_size(cw, (float)ZVP_SCREEN_WIDTH, (float)ZVP_SCREEN_HEIGHT);
    *((uint8_t *)cw + ZVP_CACHEIMG_OFF_INIT_FLAG1) = 1u;

    static int s_rgba_order = 0; /* 0: ARGB/BGRA, 1: RGBA, 2: ABGR, 3: RGB565, 4: BGR565, 5: ARGB1555 */
    int chosen_fmt = ZVP_PIXEL_FMT_RGBA4444;
    s_zvp_pix_mode = 0;
    bool oneshot_rgba = (access("/setting/zvp/rgba_oneshot", F_OK) == 0);
    if (oneshot_rgba) {
        (void)unlink("/setting/zvp/rgba_oneshot");
    }
    bool try_probe = (access("/setting/zvp/try_rgba8888", F_OK) == 0);
    uint8_t cw_arena = s_obj.widget_get_arena ? s_obj.widget_get_arena(cw) : 0u;
    if (try_probe && s_obj.img_ctor && s_obj.img_dtor) {
        /* One-shot safety: delete flag BEFORE probing so an unexpected Sony BMP_Create assert
         * can NEVER repeat or trip the boot watchdog / drop preload! */
        (void)unlink("/setting/zvp/try_rgba8888");
        static const int k_fmts[] = { 7, 0x302, 0x300, 0x301, 0x303, 8, 9, 10, 11, 12, 6, 5, 4, 3, 2, 1 };
        zvp_logf("[rgba_probe] start arena=%u img_get_fmt=%p setRGBA8888=%p fbrm_pref=%p",
                 (unsigned)cw_arena, (void *)s_obj.img_get_fmt,
                 (void *)s_obj.widget_set_rgba8888, (void *)s_obj.fbrm_set_pref);
        for (size_t i = 0; i < sizeof(k_fmts) / sizeof(k_fmts[0]); ++i) {
            {
                FILE *lf = fopen("/log/rgba_probe.txt", "a");
                if (lf) {
                    fprintf(lf, "TRY fmt=0x%x\n", (unsigned)k_fmts[i]);
                    fflush(lf);
                    fsync(fileno(lf));
                    fclose(lf);
                }
            }
            uint32_t tp[16];
            memset(tp, 0, sizeof(tp));
            s_obj.create_param_ctor(tp, 64, 64, k_fmts[i]);
            if (s_obj.create_param_arena) {
                s_obj.create_param_arena(tp, cw_arena);
            }
            uint8_t tid[128];
            memset(tid, 0, sizeof(tid));
            s_obj.img_ctor(tid);
            int ok = s_obj.resmgr_create_img(tp, tid);
            int16_t pitch = -1;
            int gfmt = -1;
            uint16_t rowpx = 0;
            if (ok) {
                void *gi = s_obj.img_sys_get(tid);
                void *bm = gi ? s_obj.gfx_get_internal(gi) : NULL;
                if (bm) {
                    uintptr_t *vt = *(uintptr_t **)bm;
                    if (vt && vt[0x20u / sizeof(uintptr_t)]) {
                        typedef int (*fn_rb_t)(void *, int16_t *);
                        ((fn_rb_t)vt[0x20u / sizeof(uintptr_t)])(bm, &pitch);
                    }
                    if (s_obj.grm_row_pixels) {
                        s_obj.grm_row_pixels(bm, &rowpx);
                    }
                }
                if (s_obj.img_get_fmt) gfmt = s_obj.img_get_fmt(tid);
            }
            {
                FILE *lf = fopen("/log/rgba_probe.txt", "a");
                if (lf) {
                    fprintf(lf, "RES fmt=0x%x ok=%d pitch=%d rowpx=%u gfmt=0x%x\n",
                            (unsigned)k_fmts[i], ok, (int)pitch, (unsigned)rowpx, (unsigned)gfmt);
                    fflush(lf);
                    fsync(fileno(lf));
                    fclose(lf);
                }
            }
            zvp_logf("[rgba_probe] fmt=0x%x ok=%d pitch=%d rowpx=%u gfmt=0x%x",
                     (unsigned)k_fmts[i], ok, (int)pitch, (unsigned)rowpx, (unsigned)gfmt);
            if (ok && s_obj.img_detach) s_obj.img_detach(tid);
            s_obj.img_dtor(tid);
        }
    }
    if (access("/setting/zvp/rgba_fmt", F_OK) == 0) {
        FILE *fp = fopen("/setting/zvp/rgba_fmt", "r");
        if (fp) {
            char buf[32] = { 0 };
            if (fgets(buf, sizeof(buf), fp)) {
                unsigned long v = parse_u32_simple(buf);
                if (v > 0u && v <= 0x1000u) chosen_fmt = (int)v;
            }
            fclose(fp);
        }
        fp = fopen("/setting/zvp/rgba_order", "r");
        if (fp) {
            char buf[32] = { 0 };
            if (fgets(buf, sizeof(buf), fp)) {
                s_rgba_order = (int)parse_u32_simple(buf);
                if (s_rgba_order >= 3 && s_rgba_order <= 5) {
                    s_zvp_pix_mode = s_rgba_order;
                }
            }
            fclose(fp);
        }
        if (oneshot_rgba) {
            (void)unlink("/setting/zvp/rgba_fmt");
            (void)unlink("/setting/zvp/rgba_order");
        }
    }

    uint32_t param[16];
    void *img_data = (uint8_t *)cw + ZVP_CACHEIMG_OFF_IMGDATA;
    int created = 0;
    int active_fmt = chosen_fmt;
    if (chosen_fmt != ZVP_PIXEL_FMT_RGBA4444) {
        memset(param, 0, sizeof(param));
        s_obj.create_param_ctor(param, ZVP_SCREEN_WIDTH, ZVP_SCREEN_HEIGHT, chosen_fmt);
        if (s_obj.create_param_arena && s_obj.widget_get_arena) {
            s_obj.create_param_arena(param, cw_arena);
        }
        created = s_obj.resmgr_create_img(param, img_data);
        if (!created && s_obj.create_param_arena) {
            memset(param, 0, sizeof(param));
            s_obj.create_param_ctor(param, ZVP_SCREEN_WIDTH, ZVP_SCREEN_HEIGHT, chosen_fmt);
            created = s_obj.resmgr_create_img(param, img_data);
        }
        if (created) {
            zvp_logf("[rgba_probe] 640x480 fmt=0x%x CREATED! order=%d", (unsigned)chosen_fmt, s_rgba_order);
        } else {
            zvp_logf("[rgba_probe] 640x480 fmt=0x%x FAILED -> fallback RGBA4444(7)", (unsigned)chosen_fmt);
            active_fmt = ZVP_PIXEL_FMT_RGBA4444;
        }
    }
    if (!created) {
        memset(param, 0, sizeof(param));
        s_obj.create_param_ctor(param, ZVP_SCREEN_WIDTH, ZVP_SCREEN_HEIGHT, ZVP_PIXEL_FMT_RGBA4444);
        if (s_obj.create_param_arena && s_obj.widget_get_arena) {
            s_obj.create_param_arena(param, cw_arena);
        }
        created = s_obj.resmgr_create_img(param, img_data);
        if (!created && s_obj.create_param_arena) {
            memset(param, 0, sizeof(param));
            s_obj.create_param_ctor(param, ZVP_SCREEN_WIDTH, ZVP_SCREEN_HEIGHT, ZVP_PIXEL_FMT_RGBA4444);
            created = s_obj.resmgr_create_img(param, img_data);
        }
    }
    if (created && active_fmt != ZVP_PIXEL_FMT_RGBA4444 && s_obj.fbrm_set_pref) {
        FILE *fp_pref = fopen("/setting/zvp/rgba_pref", "r");
        if (fp_pref) {
            char buf[32] = { 0 };
            if (fgets(buf, sizeof(buf), fp_pref)) {
                int pref = (int)parse_u32_simple(buf);
                if (pref >= 1 && pref <= 4) {
                    int prc = s_obj.fbrm_set_pref(pref);
                    zvp_logf("[rgba_probe] fbrmSetScreenPreference(%d) rc=%d", pref, prc);
                }
            }
            fclose(fp_pref);
            if (oneshot_rgba) {
                (void)unlink("/setting/zvp/rgba_pref");
            }
        }
    } else if (oneshot_rgba && access("/setting/zvp/rgba_pref", F_OK) == 0) {
        (void)unlink("/setting/zvp/rgba_pref");
    }
    if (active_fmt == ZVP_PIXEL_FMT_RGBA4444) {
        s_zvp_pix_mode = 0;
    }
    (void)s_rgba_order;
    if (!created) {
        zvp_logf("ResourceManager::createImage(640x480, fmt=7) 失败");
        br->canvas_failed = true;
        return -1;
    }

    void *gfx_img = s_obj.img_sys_get(img_data);
    void *bmp = gfx_img ? s_obj.gfx_get_internal(gfx_img) : NULL;
    if (!bmp) {
        zvp_logf("sys_getInternalObject 返回空 bmp");
        br->canvas_failed = true;
        return -1;
    }

    uint32_t rid = s_obj.img_get_resid(img_data);
    void *sprite = (uint8_t *)cw + ZVP_CACHEIMG_OFF_SPRITE;
    if (s_obj.sprite_set_img) {
        s_obj.sprite_set_img(sprite, rid, 0x80u);
    } else if (s_obj.cacheimg_clear) {
        s_obj.cacheimg_clear(cw, 0u);
    }
    *((uint8_t *)cw + ZVP_CACHEIMG_OFF_INIT_DONE) = 1u;
    *((uint8_t *)cw + ZVP_CACHEIMG_OFF_INIT_FLAG2) = 1u;

    br->canvas_widget = cw;
    br->bmp_obj = bmp;
    br->gfx_img = gfx_img;
    br->res_id = rid;
    br->canvas_ready = true;

    zvp_bridge_clear_canvas(br);
    s_obj.cacheimg_set_size(cw, 0.0f, 0.0f);
    s_obj.widget_set_anim(cw, false);
    if (s_obj.sprite_invalidate) {
        s_obj.sprite_invalidate(sprite);
    }

    zvp_logf("GEN_CacheInsImg 640x480 fmt=0x%x 画布初始化完成: rid=0x%x bmp=%p",
             (unsigned)active_fmt, (unsigned)rid, bmp);
    return 0;
}

static uint16_t *s_shadow_rgba = NULL;
static void *s_shadow_bmp = NULL;
static int16_t s_shadow_pitch = 0;
static bool s_shadow_valid = false;
static void *s_overlay_vis_cw = NULL;
static int s_overlay_vis_state = -1;
static void *s_flush_locked_bmp = NULL;
static void *s_flush_locked_bits = NULL;
static void *s_cached_bmp_obj = NULL;
static int16_t s_cached_pitch = (int16_t)(ZVP_SCREEN_WIDTH * 2);

static int16_t detect_bmp_pitch_bytes(void *bmp_obj)
{
    if (!bmp_obj) {
        return (int16_t)(ZVP_SCREEN_WIDTH * 2);
    }
    if (s_cached_bmp_obj != bmp_obj) {
        int16_t detected_pitch = (int16_t)(ZVP_SCREEN_WIDTH * 2);
        uintptr_t *bmp_vt = *(uintptr_t **)bmp_obj;
        if (bmp_vt && bmp_vt[0x20u / sizeof(uintptr_t)]) {
            typedef int (*fn_bmp_rowbytes_t)(void *bmp, int16_t *out_bytes);
            fn_bmp_rowbytes_t fn_rb = (fn_bmp_rowbytes_t)bmp_vt[0x20u / sizeof(uintptr_t)];
            int16_t rb = 0;
            if (fn_rb(bmp_obj, &rb) == 0 && rb > 0) {
                detected_pitch = rb;
            }
        }
        s_cached_pitch = detected_pitch;
        s_cached_bmp_obj = bmp_obj;
    }
    return s_cached_pitch;
}

bool zvp_bridge_is_overlay_visible(const zvp_native_bridge_t *br)
{
    if (!br || !br->canvas_ready || !br->canvas_widget) {
        return false;
    }
    return (s_overlay_vis_cw == br->canvas_widget && s_overlay_vis_state == 1);
}

bool zvp_bridge_begin_flush(zvp_native_bridge_t *br)
{
    if (!br || !br->canvas_ready || !br->bmp_obj || !s_obj.grm_lock_bits) {
        return false;
    }
    if (s_flush_locked_bmp == br->bmp_obj && s_flush_locked_bits != NULL) {
        return true;
    }
    if (s_flush_locked_bmp && s_flush_locked_bits && s_obj.grm_unlock_bits) {
        s_obj.grm_unlock_bits(s_flush_locked_bmp);
    }
    s_flush_locked_bmp = NULL;
    s_flush_locked_bits = NULL;
    (void)detect_bmp_pitch_bytes(br->bmp_obj);
    void *bits = NULL;
    if (s_obj.grm_lock_bits(br->bmp_obj, -1, &bits) != 0 || !bits) {
        return false;
    }
    s_flush_locked_bmp = br->bmp_obj;
    s_flush_locked_bits = bits;
    return true;
}

void zvp_bridge_end_flush(zvp_native_bridge_t *br)
{
    (void)br;
    if (s_flush_locked_bmp && s_flush_locked_bits && s_obj.grm_unlock_bits) {
        s_obj.grm_unlock_bits(s_flush_locked_bmp);
    }
    s_flush_locked_bmp = NULL;
    s_flush_locked_bits = NULL;
}

void zvp_bridge_set_overlay_visible(zvp_native_bridge_t *br, bool visible)
{
    if (!br || !br->canvas_ready || !br->canvas_widget || !br->layer_obj) {
        return;
    }
    int want = visible ? 1 : 0;
    if (s_overlay_vis_cw == br->canvas_widget && s_overlay_vis_state == want) {
        return;
    }
    s_overlay_vis_cw = br->canvas_widget;
    s_overlay_vis_state = want;
    if (visible) {
        s_obj.cacheimg_set_size(br->canvas_widget,
                                (float)ZVP_SCREEN_WIDTH,
                                (float)ZVP_SCREEN_HEIGHT);
        s_obj.layer_set_active(br->layer_obj, true);
        if (s_obj.layer_move_last) {
            s_obj.layer_move_last(br->layer_obj);
        }
        if (s_obj.widget_move_last) {
            s_obj.widget_move_last(br->canvas_widget);
        }
    } else {
        s_obj.cacheimg_set_size(br->canvas_widget, 0.0f, 0.0f);
        s_obj.layer_set_active(br->layer_obj, false);
    }
    if (s_obj.sprite_invalidate) {
        s_obj.sprite_invalidate((uint8_t *)br->canvas_widget + ZVP_CACHEIMG_OFF_SPRITE);
    }
}

void zvp_bridge_clear_canvas(zvp_native_bridge_t *br)
{
    if (!br || !br->canvas_ready || !br->bmp_obj) {
        return;
    }
    zvp_bridge_end_flush(br);
    void *bits = NULL;
    if (s_obj.grm_lock_bits(br->bmp_obj, -1, &bits) != 0 || !bits) {
        return;
    }
    uint16_t row_px = ZVP_SCREEN_WIDTH;
    if (s_obj.grm_row_pixels) {
        uint16_t rp = 0;
        if (s_obj.grm_row_pixels(br->bmp_obj, &rp) == 0 && rp > 0) {
            row_px = rp;
        }
    }
    memset(bits, 0, (size_t)row_px * (size_t)ZVP_SCREEN_HEIGHT * 2u);
    s_obj.grm_unlock_bits(br->bmp_obj);
    if (row_px == ZVP_SCREEN_WIDTH) {
        if (!s_shadow_rgba) {
            s_shadow_rgba = (uint16_t *)malloc((size_t)ZVP_SCREEN_WIDTH * (size_t)ZVP_SCREEN_HEIGHT * 2u);
        }
        if (s_shadow_rgba) {
            memset(s_shadow_rgba, 0, (size_t)ZVP_SCREEN_WIDTH * (size_t)ZVP_SCREEN_HEIGHT * 2u);
            s_shadow_bmp = br->bmp_obj;
            s_shadow_pitch = (int16_t)(row_px * 2u);
            s_shadow_valid = true;
        }
    } else {
        s_shadow_valid = false;
    }
}

/* Correlated 4x4 Bayer ordered dither to RGBA4444:
 * - R, G, B share the exact same threshold t at (x, y), so neutral grays/whites
 *   STRICTLY preserve qR == qG == qB (zero green/magenta banding!).
 * - Exact 0x11 multiples (0x00, 0x11, ..., 0xFF) stay 100% solid with zero noise.
 * - Alpha uses clean rounding so transparent masks never get dither pinholes. */
static const uint8_t k_zvp_bayer4[4][4] = {
    {  0u,  8u,  2u, 10u },
    { 12u,  4u, 14u,  6u },
    {  3u, 11u,  1u,  9u },
    { 15u,  7u, 13u,  5u },
};

static inline uint16_t argb8888_to_rgba4444_dither(uint32_t px, uint32_t x, uint32_t y)
{
    uint32_t a = (px >> 24) & 0xFFu;
    if (a == 0u) return 0u;
    /* Ultra-soft 0.32x correlated 4x4 Bayer dither (eliminates sandy grain while preventing banding):
     * - R, G, B share the exact same threshold so neutral grays/whites strictly preserve qR == qG == qB.
     * - Exact 0x11 multiples stay 100% solid with zero noise.
     * - Alpha uses clean rounding so transparent masks never get dither pinholes. */
    int32_t off = ((int32_t)k_zvp_bayer4[y & 3u][x & 3u] - 7) * 5 + 136;
    int32_t r = ((int32_t)((px >> 16) & 0xFFu) * 16 + off) / 272;
    int32_t g = ((int32_t)((px >>  8) & 0xFFu) * 16 + off) / 272;
    int32_t b = ((int32_t)( px        & 0xFFu) * 16 + off) / 272;
    uint32_t qa = (a + 8u) >> 4;
    if (r < 0) r = 0; else if (r > 15) r = 15;
    if (g < 0) g = 0; else if (g > 15) g = 15;
    if (b < 0) b = 0; else if (b > 15) b = 15;
    if (qa > 15u) qa = 15u;
    return (uint16_t)(((uint32_t)r << 12) | ((uint32_t)g << 8) | ((uint32_t)b << 4) | qa);
}

static inline uint16_t argb8888_to_16bit(uint32_t px, uint32_t x, uint32_t y)
{
    uint32_t a = (px >> 24) & 0xFFu;
    if (a == 0u) return 0u;
    if (s_zvp_pix_mode == 3) {
        uint32_t r = (px >> 16) & 0xFFu;
        uint32_t g = (px >>  8) & 0xFFu;
        uint32_t b =  px        & 0xFFu;
        return (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
    }
    if (s_zvp_pix_mode == 4) {
        uint32_t r = (px >> 16) & 0xFFu;
        uint32_t g = (px >>  8) & 0xFFu;
        uint32_t b =  px        & 0xFFu;
        return (uint16_t)(((b & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (r >> 3));
    }
    if (s_zvp_pix_mode == 5) {
        uint32_t r = (px >> 16) & 0xFFu;
        uint32_t g = (px >>  8) & 0xFFu;
        uint32_t b =  px        & 0xFFu;
        uint32_t qa = (a >= 128u) ? 0x8000u : 0u;
        return (uint16_t)(qa | ((r & 0xF8u) << 7) | ((g & 0xF8u) << 2) | (b >> 3));
    }
    return argb8888_to_rgba4444_dither(px, x, y);
}

static void write_rgba4444_span_fast(uint16_t *dst_ptr, const uint16_t *src_rgba, int32_t w)
{
    int32_t col = 0;
    /* :uc 非缓存显存仅允许 4 字节对齐的 32-bit 写，奇起始地址先单像素对齐 */
    if (col < w && (((uintptr_t)(dst_ptr + col) & 3u) != 0u)) {
        *(volatile uint16_t *)(dst_ptr + col) = src_rgba[col];
        col++;
    }
    volatile uint32_t *dst32 = (volatile uint32_t *)(dst_ptr + col);
    int32_t pairs = (w - col) >> 1;
    const uint16_t *sp = src_rgba + col;
    for (int32_t i = 0; i < pairs; ++i) {
        dst32[i] = (uint32_t)sp[i * 2] | ((uint32_t)sp[i * 2 + 1] << 16);
    }
    col += pairs * 2;
    if (col < w) {
        *(volatile uint16_t *)(dst_ptr + col) = src_rgba[col];
    }
}

void zvp_bridge_blit_argb8888(zvp_native_bridge_t *br,
                              int32_t x1, int32_t y1,
                              int32_t x2, int32_t y2,
                              const uint32_t *argb_pixels,
                              int32_t buf_stride_px,
                              bool rot180)
{
    if (!br || !br->canvas_ready || !br->bmp_obj || !argb_pixels) {
        return;
    }
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 >= ZVP_SCREEN_WIDTH)  x2 = ZVP_SCREEN_WIDTH - 1;
    if (y2 >= ZVP_SCREEN_HEIGHT) y2 = ZVP_SCREEN_HEIGHT - 1;
    if (x2 < x1 || y2 < y1) {
        return;
    }

    int16_t pitch_bytes = detect_bmp_pitch_bytes(br->bmp_obj);
    bool held_by_frame = (s_flush_locked_bmp == br->bmp_obj && s_flush_locked_bits != NULL);
    void *bits = s_flush_locked_bits;
    int lock_rc = 0;
    if (!held_by_frame) {
        lock_rc = s_obj.grm_lock_bits(br->bmp_obj, -1, &bits);
    }
    static uint32_t s_blit_logs = 0;
    /* 虚拟模式拨盘可见时不打印前几次 blit 诊断，避免拖慢拨轮首帧 */
    const zvp_runtime_t *blit_rt = zvp_runtime_get();
    bool trace = s_blit_logs < 6u && (!blit_rt || !blit_rt->input.mode_dial_visible);
    if (trace) {
        s_blit_logs++;
        zvp_logf("blit #%u: rect=(%d,%d)-(%d,%d) lock_rc=%d bits=%p pitch=%d",
                 (unsigned)s_blit_logs, (int)x1, (int)y1, (int)x2, (int)y2,
                 lock_rc, bits, (int)pitch_bytes);
    }
    if (lock_rc != 0 || !bits) {
        return;
    }

    int is32 = (pitch_bytes >= (int16_t)(ZVP_SCREEN_WIDTH * 4));
    int32_t w = x2 - x1 + 1;
    int32_t h = y2 - y1 + 1;
    bool bulk_direct = ((int64_t)w * (int64_t)h) >= 65536;
    uint32_t non_zero = 0;
    bool count_nz = trace && s_blit_logs <= 2u;

    for (int32_t row = 0; row < h; ++row) {
        const uint32_t *src_row = argb_pixels + row * buf_stride_px;
        int32_t dst_y = rot180 ? (ZVP_SCREEN_HEIGHT - 1 - (y1 + row)) : (y1 + row);
        uint8_t *dst_row_bytes = (uint8_t *)bits + (size_t)dst_y * (size_t)pitch_bytes;

        if (is32) {
            uint32_t *dst_row32 = (uint32_t *)dst_row_bytes;
            int order = 0;
            static int s_ord_init = 0;
            static int s_ord_val = 0;
            if (!s_ord_init) {
                s_ord_init = 1;
                FILE *fpo = fopen("/setting/zvp/rgba_order", "r");
                if (fpo) {
                    char ob[16] = { 0 };
                    if (fgets(ob, sizeof(ob), fpo)) s_ord_val = (int)parse_u32_simple(ob);
                    fclose(fpo);
                }
            }
            order = s_ord_val;
            for (int32_t col = 0; col < w; ++col) {
                uint32_t px = src_row[col];
                if (count_nz && (px >> 24) != 0u) non_zero++;
                if (order == 1) {
                    /* [R, G, B, A] little-endian = 0xAABBGGRR (GL_RGBA / Sony RGBA8888) */
                    px = (px & 0xFF00FF00u) | ((px & 0x00FF0000u) >> 16) | ((px & 0x000000FFu) << 16);
                } else if (order == 2) {
                    /* [A, B, G, R] */
                    px = ((px & 0xFFu) << 24) | ((px & 0xFF00u) << 8) | ((px & 0xFF0000u) >> 8) | ((px >> 24) & 0xFFu);
                }
                int32_t dx = rot180 ? (ZVP_SCREEN_WIDTH - 1 - (x1 + col)) : (x1 + col);
                dst_row32[dx] = px;
            }
        } else {
            uint16_t line_rgba[ZVP_SCREEN_WIDTH];
            int32_t dst_x = rot180 ? (ZVP_SCREEN_WIDTH - 1 - x2) : x1;
            if (!rot180) {
                for (int32_t col = 0; col < w; ++col) {
                    uint32_t px = src_row[col];
                    uint16_t c = px ? argb8888_to_16bit(px, (uint32_t)(dst_x + col), (uint32_t)dst_y) : 0u;
                    line_rgba[col] = c;
                    if (count_nz && c != 0u) non_zero++;
                }
            } else {
                for (int32_t col = 0; col < w; ++col) {
                    uint32_t px = src_row[col];
                    int32_t out_c = w - 1 - col;
                    uint16_t c = px ? argb8888_to_16bit(px, (uint32_t)(dst_x + out_c), (uint32_t)dst_y) : 0u;
                    line_rgba[out_c] = c;
                    if (count_nz && c != 0u) non_zero++;
                }
            }
            uint16_t *dst_ptr = (uint16_t *)dst_row_bytes + dst_x;
            bool use_shadow = (s_shadow_valid && s_shadow_rgba &&
                               s_shadow_bmp == br->bmp_obj &&
                               s_shadow_pitch == pitch_bytes);
            if (bulk_direct) {
                /* 大块连续更新（如列表滚动/全页切换）跳过逐像素 span 差分，保持 shadow 同步并以 32-bit 成对写入 :uc */
                if (use_shadow) {
                    uint16_t *sh_ptr = s_shadow_rgba + (size_t)dst_y * ZVP_SCREEN_WIDTH + dst_x;
                    memcpy(sh_ptr, line_rgba, (size_t)w * 2u);
                }
                write_rgba4444_span_fast(dst_ptr, line_rgba, w);
            } else if (use_shadow) {
                uint16_t *sh_ptr = s_shadow_rgba + (size_t)dst_y * ZVP_SCREEN_WIDTH + dst_x;
                int32_t col = 0;
                while (col < w) {
                    while (col < w && line_rgba[col] == sh_ptr[col]) {
                        col++;
                    }
                    if (col >= w) {
                        break;
                    }
                    int32_t span_l = col;
                    col++;
                    while (col < w) {
                        if (line_rgba[col] != sh_ptr[col]) {
                            col++;
                        } else if (col + 1 < w && line_rgba[col + 1] != sh_ptr[col + 1]) {
                            /* 合并单像素相同间隙，减少 memcpy 调用次数 */
                            col += 2;
                        } else {
                            break;
                        }
                    }
                    int32_t span_cnt = col - span_l;
                    memcpy(sh_ptr + span_l, line_rgba + span_l, (size_t)span_cnt * 2u);
                    write_rgba4444_span_fast(dst_ptr + span_l, line_rgba + span_l, span_cnt);
                }
            } else {
                write_rgba4444_span_fast(dst_ptr, line_rgba, w);
            }
        }
    }

    if (!held_by_frame) {
        s_obj.grm_unlock_bits(br->bmp_obj);
    }
    if (count_nz) {
        zvp_logf("blit #%u done: non_zero=%u is32=%d spr_set=%p spr_inv=%p",
                 (unsigned)s_blit_logs, (unsigned)non_zero, is32,
                 (void *)s_obj.sprite_set_img, (void *)s_obj.sprite_invalidate);
    }
}

void zvp_bridge_commit_sprite(zvp_native_bridge_t *br)
{
    if (!br || !br->canvas_ready || !br->canvas_widget) {
        return;
    }
    zvp_bridge_end_flush(br);
    void *sprite = (uint8_t *)br->canvas_widget + ZVP_CACHEIMG_OFF_SPRITE;
    if (br->gfx_img && s_obj.gfximg_set_dirty && s_obj.element_mark_dirty && s_obj.element_invalidate) {
        s_obj.gfximg_set_dirty(br->gfx_img);
        s_obj.element_mark_dirty(sprite);
        s_obj.element_invalidate(sprite, 0);
        return;
    }
    if (s_obj.sprite_set_img) {
        s_obj.sprite_set_img(sprite, br->res_id, 0x80u);
    }
    if (s_obj.sprite_invalidate) {
        s_obj.sprite_invalidate(sprite);
    }
}
