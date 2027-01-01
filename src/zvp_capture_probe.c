#define _GNU_SOURCE
#include "zvp_capture_probe.h"
#include "zvp_sound.h"

#include <dlfcn.h>
#include <link.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#if defined(__arm__) && !defined(ZVP_HOST_TEST)
__asm__(".symver dlsym, dlsym@GLIBC_2.4");
__asm__(".symver pthread_create, pthread_create@GLIBC_2.4");
__asm__(".symver pthread_detach, pthread_detach@GLIBC_2.4");
#endif

extern void zvp_logf(const char *fmt, ...);
extern bool zvp_runtime_is_bypassed(void);

/* ============================================================================
 * 静态拍照管线全链路只读测绘探针（纯内存无锁环形缓冲 + UI 主线程异步落盘）
 * 严禁在 Hook 快路径中调用 open/write/malloc/dlsym(除首次初始化)/dl_iterate_phdr
 * ========================================================================== */

typedef enum {
    ZVP_PROBE_SET_IMG_INFO  = 1,
    ZVP_PROBE_SET_DATA_ALL  = 2,
    ZVP_PROBE_SET_REC_X     = 3,
    ZVP_PROBE_CHK_CANVAS    = 4,
    ZVP_PROBE_GET_CANVAS    = 5,
    ZVP_PROBE_ENCODE_STILL  = 6,
    ZVP_PROBE_CHK_STILL_SZ  = 7,
    ZVP_PROBE_WRITE_STILL   = 8,
    ZVP_PROBE_MAKE_STILL    = 9,
    ZVP_PROBE_GET_REC_INFO  = 10,
    ZVP_PROBE_SET_TGT_SZ    = 11,
    ZVP_PROBE_SET_STILL_SZ  = 12,
    ZVP_PROBE_SET_REC_ASP   = 13,
    ZVP_PROBE_OSAL_MSG      = 14,
    ZVP_PROBE_GET_IMG_INFO  = 15,
    ZVP_PROBE_GET_DATA_ALL  = 16,
    ZVP_PROBE_DFLOW_SEND    = 17,
    ZVP_PROBE_PIN_SEND      = 18,
    ZVP_PROBE_GET_DATA_INFO = 19,
    ZVP_PROBE_SET_EXIF      = 20,
    ZVP_PROBE_ENCODE_STILL4 = 21,
    ZVP_PROBE_MARGIN_SYNC   = 22,
    ZVP_PROBE_STILL_BUFS    = 23,
    ZVP_PROBE_STILL_META    = 24,
    ZVP_PROBE_FLUSH_WRITE   = 25,
    ZVP_PROBE_FILE_OPEN     = 26,
    ZVP_PROBE_FILE_CLOSE    = 27,
    ZVP_PROBE_PLAY_IMAGE    = 28,
    ZVP_PROBE_EXP_NOTIFY    = 29
} zvp_probe_kind_t;

typedef struct zvp_probe_rec {
    uint8_t   kind;
    uint8_t   aspect;
    uint8_t   attach;
    uint8_t   content;
    uintptr_t lr;
    uint32_t  u0;
    uint32_t  u1;
    uint32_t  u2;
    uint16_t  rec_w;
    uint16_t  rec_h;
    uint16_t  can_w;
    uint16_t  can_h;
    uint16_t  voff_x;
    uint16_t  voff_y;
    uint16_t  val_w;
    uint16_t  val_h;
    uint16_t  tgt_w;
    uint16_t  tgt_h;
    uint16_t  unit_hdl;
    uint8_t   data_site;
    uint8_t   compress;
    int32_t   rc;
    uint8_t   raw[48];
    uint8_t   extra[24];
    char      tag[8];
} zvp_probe_rec_t;

#define ZVP_PROBE_RING_CAP   1024u
#define ZVP_PROBE_HASH_CAP   8192u
#define ZVP_VALLOC_MAP_CAP   2048u

typedef struct zvp_probe_dedup_key {
    uint8_t   kind;
    uint8_t   aspect;
    uint8_t   attach;
    uint8_t   content;
    uintptr_t lr;
    uint32_t  u0;
    uint32_t  u1;
    uint32_t  u2;
    uint16_t  rec_w;
    uint16_t  rec_h;
    uint16_t  can_w;
    uint16_t  can_h;
    uint16_t  voff_x;
    uint16_t  voff_y;
    uint16_t  val_w;
    uint16_t  val_h;
    uint16_t  tgt_w;
    uint16_t  tgt_h;
    int32_t   rc;
    uint8_t   raw[48];
} zvp_probe_dedup_key_t;

static zvp_probe_rec_t       s_ring[ZVP_PROBE_RING_CAP];
static volatile uint32_t     s_ring_head = 0u;
static volatile uint32_t     s_ring_tail = 0u;
static volatile int          s_ring_lock = 0;

static volatile uint64_t     s_hash[ZVP_PROBE_HASH_CAP];
#if defined(ZVP_ENABLE_CAPTURE_PROBE) && ZVP_ENABLE_CAPTURE_PROBE
static volatile uint64_t     s_valloc_map[ZVP_VALLOC_MAP_CAP];
#endif

static volatile uint32_t     s_stat_push      = 0u;
static volatile uint32_t     s_stat_drained   = 0u;
static volatile uint32_t     s_stat_drop_lock = 0u;
static volatile uint32_t     s_stat_drop_hash = 0u;
static volatile uint32_t     s_stat_drop_full = 0u;

static volatile int          s_osal_c_armed = 0;
static volatile int          s_probe_enabled = 0;

void zvp_capture_probe_set_enabled(bool enabled)
{
    __atomic_store_n(&s_probe_enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

bool zvp_capture_probe_is_enabled(void)
{
    return __atomic_load_n(&s_probe_enabled, __ATOMIC_ACQUIRE) != 0;
}

static inline bool probe_should_capture(void)
{
    return __atomic_load_n(&s_probe_enabled, __ATOMIC_RELAXED) != 0 &&
           !zvp_runtime_is_bypassed();
}
typedef int (*fn_osal_rcv_tmo_t)(unsigned int msg_id, void **pp_msg, unsigned int timeout);
typedef void (*fn_osal_qcb_t)(void *msg, void *arg);
typedef int (*fn_osal_reg_qcb_t)(unsigned int msg_id, void **out_handle, fn_osal_qcb_t cb, void *arg);
typedef int (*fn_osal_unreg_qcb_t)(unsigned int msg_id, void *handle);
typedef int (*fn_osal_msg_size_t)(const void *msg);

static fn_osal_rcv_tmo_t     s_real_osal_rcv      = NULL;
static fn_osal_reg_qcb_t     s_real_osal_reg_cb   = NULL;
static fn_osal_unreg_qcb_t   s_real_osal_unreg_cb = NULL;
static fn_osal_msg_size_t    s_real_osal_msg_sz   = NULL;

#if defined(ZVP_ENABLE_CAPTURE_PROBE) && ZVP_ENABLE_CAPTURE_PROBE
typedef int (*fn_osal_c_msg_t)(unsigned int msg_id, void *msg);
typedef int (*fn_osal_valloc_t)(unsigned int msg_id, void **pp_msg, unsigned int size, unsigned int wait);
typedef int (*fn_mwf_objpin_send_t)(void *self, unsigned int pin_id, void *obj_msg);
typedef uint32_t (*fn_mwf_objmsg_u32_t)(const void *obj_msg);

static fn_osal_c_msg_t       s_real_osal_snd      = NULL;
static fn_osal_c_msg_t       s_real_osal_sync     = NULL;
static fn_osal_c_msg_t       s_real_osal_dir      = NULL;
static fn_osal_valloc_t      s_real_osal_valloc   = NULL;
static fn_mwf_objpin_send_t  s_real_mwf_pin_send  = NULL;
static fn_mwf_objmsg_u32_t   s_mwf_msg_get_cat    = NULL;
static fn_mwf_objmsg_u32_t   s_mwf_msg_get_mid    = NULL;
#endif

static uint64_t fnv1a_64(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0u; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return (h == 0ULL) ? 1ULL : h;
}

static bool kind_no_dedup(uint8_t kind)
{
    return (kind == (uint8_t)ZVP_PROBE_ENCODE_STILL ||
            kind == (uint8_t)ZVP_PROBE_ENCODE_STILL4 ||
            kind == (uint8_t)ZVP_PROBE_WRITE_STILL ||
            kind == (uint8_t)ZVP_PROBE_MAKE_STILL ||
            kind == (uint8_t)ZVP_PROBE_SET_TGT_SZ ||
            kind == (uint8_t)ZVP_PROBE_SET_STILL_SZ ||
            kind == (uint8_t)ZVP_PROBE_SET_REC_ASP ||
            kind == (uint8_t)ZVP_PROBE_SET_EXIF ||
            kind == (uint8_t)ZVP_PROBE_MARGIN_SYNC ||
            kind == (uint8_t)ZVP_PROBE_STILL_BUFS ||
            kind == (uint8_t)ZVP_PROBE_STILL_META ||
            kind == (uint8_t)ZVP_PROBE_FLUSH_WRITE ||
            kind == (uint8_t)ZVP_PROBE_FILE_OPEN ||
            kind == (uint8_t)ZVP_PROBE_FILE_CLOSE ||
            kind == (uint8_t)ZVP_PROBE_PLAY_IMAGE ||
            kind == (uint8_t)ZVP_PROBE_EXP_NOTIFY);
}

static void probe_push(const zvp_probe_rec_t *rec)
{
    if (!rec) {
        return;
    }

    if (!kind_no_dedup(rec->kind)) {
        zvp_probe_dedup_key_t key;
        memset(&key, 0, sizeof(key));
        key.kind    = rec->kind;
        key.aspect  = rec->aspect;
        key.attach  = rec->attach;
        key.content = rec->content;
        key.lr      = rec->lr;
        key.u0      = rec->u0;
        key.u1      = rec->u1;
        key.u2      = rec->u2;
        key.rec_w   = rec->rec_w;
        key.rec_h   = rec->rec_h;
        key.can_w   = rec->can_w;
        key.can_h   = rec->can_h;
        key.voff_x  = rec->voff_x;
        key.voff_y  = rec->voff_y;
        key.val_w   = rec->val_w;
        key.val_h   = rec->val_h;
        key.tgt_w   = rec->tgt_w;
        key.tgt_h   = rec->tgt_h;
        key.rc      = rec->rc;
        /* 0x014c0424 (ModelStreamingToInstance) 仅填充前 16B，后 28B 为共享池残留垃圾，仅哈希前 16B */
        size_t hash_raw_len = sizeof(key.raw);
        if (rec->kind == (uint8_t)ZVP_PROBE_OSAL_MSG && (rec->u0 & 0x0FFFFFFFu) == 0x014C0424u) {
            hash_raw_len = 16u;
        }
        memcpy(key.raw, rec->raw, hash_raw_len);

        uint64_t fp = fnv1a_64(&key, sizeof(key));
        uint32_t base = (uint32_t)(fp & (ZVP_PROBE_HASH_CAP - 1u));
        bool inserted = false;
        for (uint32_t probe = 0u; probe < 8u; ++probe) {
            uint32_t idx = (base + probe) & (ZVP_PROBE_HASH_CAP - 1u);
            uint64_t cur = __atomic_load_n(&s_hash[idx], __ATOMIC_ACQUIRE);
            if (cur == fp) {
                return;
            }
            if (cur == 0ULL) {
                if (__sync_bool_compare_and_swap(&s_hash[idx], 0ULL, fp)) {
                    inserted = true;
                    break;
                }
                cur = __atomic_load_n(&s_hash[idx], __ATOMIC_ACQUIRE);
                if (cur == fp) {
                    return;
                }
            }
        }
        if (!inserted) {
            __atomic_fetch_add(&s_stat_drop_hash, 1u, __ATOMIC_RELAXED);
            return;
        }
    }

    /* 严禁无限自旋以防实时线程优先级反转死锁；抢占不到直接放弃本条采样 */
    if (!__sync_bool_compare_and_swap(&s_ring_lock, 0, 1)) {
        __atomic_fetch_add(&s_stat_drop_lock, 1u, __ATOMIC_RELAXED);
        return;
    }
    uint32_t tail = __atomic_load_n(&s_ring_tail, __ATOMIC_RELAXED);
    uint32_t next = (tail + 1u) % ZVP_PROBE_RING_CAP;
    uint32_t head = __atomic_load_n(&s_ring_head, __ATOMIC_ACQUIRE);
    if (next != head) {
        s_ring[tail] = *rec;
        __atomic_store_n(&s_ring_tail, next, __ATOMIC_RELEASE);
        __atomic_fetch_add(&s_stat_push, 1u, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&s_stat_drop_full, 1u, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&s_ring_lock, 0, __ATOMIC_RELEASE);
}

void zvp_capture_probe_get_stats(uint32_t *out_push, uint32_t *out_drained,
                                 uint32_t *out_drop_lock, uint32_t *out_drop_hash,
                                 uint32_t *out_drop_full, int *out_lock)
{
    if (out_push)      *out_push      = __atomic_load_n(&s_stat_push, __ATOMIC_RELAXED);
    if (out_drained)   *out_drained   = __atomic_load_n(&s_stat_drained, __ATOMIC_RELAXED);
    if (out_drop_lock) *out_drop_lock = __atomic_load_n(&s_stat_drop_lock, __ATOMIC_RELAXED);
    if (out_drop_hash) *out_drop_hash = __atomic_load_n(&s_stat_drop_hash, __ATOMIC_RELAXED);
    if (out_drop_full) *out_drop_full = __atomic_load_n(&s_stat_drop_full, __ATOMIC_RELAXED);
    if (out_lock)      *out_lock      = __atomic_load_n(&s_ring_lock, __ATOMIC_RELAXED);
}

#if defined(ZVP_ENABLE_CAPTURE_PROBE) && ZVP_ENABLE_CAPTURE_PROBE
static void fill_img_info_fields(zvp_probe_rec_t *rec, const uint8_t *base)
{
    rec->attach    = base[0x00u];
    memcpy(&rec->u0, base + 0x04u, sizeof(uint32_t));
    memcpy(&rec->unit_hdl, base + 0x08u, sizeof(uint16_t));
    memcpy(&rec->rec_w,  base + 0x14u, sizeof(uint16_t));
    memcpy(&rec->rec_h,  base + 0x16u, sizeof(uint16_t));
    memcpy(&rec->can_w,  base + 0x18u, sizeof(uint16_t));
    memcpy(&rec->can_h,  base + 0x1Au, sizeof(uint16_t));
    memcpy(&rec->voff_x, base + 0x1Cu, sizeof(uint16_t));
    memcpy(&rec->voff_y, base + 0x1Eu, sizeof(uint16_t));
    memcpy(&rec->val_w,  base + 0x20u, sizeof(uint16_t));
    memcpy(&rec->val_h,  base + 0x22u, sizeof(uint16_t));
    memcpy(&rec->tgt_w,  base + 0x28u, sizeof(uint16_t));
    memcpy(&rec->tgt_h,  base + 0x2Au, sizeof(uint16_t));
    rec->data_site = base[0x2Cu];
    rec->aspect    = base[0x2Eu];
    rec->compress  = base[0x2Fu];
    rec->content   = base[0x32u];
}

/* ============================================================================
 * 1. DataflowInfra_StdData_YC::SetEntry_ImageSizeInfo & Entry::SetData_All
 * ========================================================================== */
typedef int  (*fn_set_entry_imgsize_t)(void *self, uint8_t *entry);
typedef void (*fn_set_data_all_t)(void *self, const uint8_t *info);

int _ZN26C_DataflowInfra_StdData_YC22SetEntry_ImageSizeInfoEP35C_DataflowInfra_Entry_ImageSizeInfo(void *self, uint8_t *entry)
{
    static fn_set_entry_imgsize_t real_fn = NULL;
    fn_set_entry_imgsize_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_set_entry_imgsize_t)dlsym(RTLD_NEXT, "_ZN26C_DataflowInfra_StdData_YC22SetEntry_ImageSizeInfoEP35C_DataflowInfra_Entry_ImageSizeInfo");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    if (probe_should_capture() && entry) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_SET_IMG_INFO;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        fill_img_info_fields(&rec, entry + 0x14u);
        probe_push(&rec);
    }
    return fn ? fn(self, entry) : -1;
}

void _ZN35C_DataflowInfra_Entry_ImageSizeInfo11SetData_AllEPN19DataflowInfra_StdYc22PIN_YC_IMAGE_SIZE_INFOE(void *self, const uint8_t *info)
{
    static fn_set_data_all_t real_fn = NULL;
    fn_set_data_all_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_set_data_all_t)dlsym(RTLD_NEXT, "_ZN35C_DataflowInfra_Entry_ImageSizeInfo11SetData_AllEPN19DataflowInfra_StdYc22PIN_YC_IMAGE_SIZE_INFOE");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    if (probe_should_capture() && info) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_SET_DATA_ALL;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        fill_img_info_fields(&rec, info);
        probe_push(&rec);
    }
    if (fn) fn(self, info);
}

typedef void (*fn_set_u16_t)(void *self, uint16_t val);

void _ZN35C_DataflowInfra_Entry_ImageSizeInfo19SetData_RecordSizeXEt(void *self, uint16_t val)
{
    static fn_set_u16_t real_fn = NULL;
    fn_set_u16_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_set_u16_t)dlsym(RTLD_NEXT, "_ZN35C_DataflowInfra_Entry_ImageSizeInfo19SetData_RecordSizeXEt");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    if (fn) fn(self, val);
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind  = (uint8_t)ZVP_PROBE_SET_REC_X;
        rec.lr    = (uintptr_t)__builtin_return_address(0);
        rec.rec_w = val;
        probe_push(&rec);
    }
}

/* ============================================================================
 * 2. CanvasSizeAcsr & UtilStillSize
 * ========================================================================== */
typedef int (*fn_chk_canvas_still_t)(void *self, uint16_t w, uint16_t h);
typedef int (*fn_get_canvas_still_t)(void *self, uint32_t size_idx, int aspect, uint16_t *out_rect);
typedef int (*fn_util_chk_still_t)(void *tbl, int cam_mode, uint32_t rect_wh, uint8_t *out_ok, int *out_st);

int _ZN17OBJAVBBCBASECLASS14CanvasSizeAcsr20CheckCanvasSizeStillEtt(void *self, uint16_t w, uint16_t h)
{
    static fn_chk_canvas_still_t real_fn = NULL;
    fn_chk_canvas_still_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_chk_canvas_still_t)dlsym(RTLD_NEXT, "_ZN17OBJAVBBCBASECLASS14CanvasSizeAcsr20CheckCanvasSizeStillEtt");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    int rc = fn ? fn(self, w, h) : 0;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind  = (uint8_t)ZVP_PROBE_CHK_CANVAS;
        rec.lr    = (uintptr_t)__builtin_return_address(0);
        rec.val_w = w;
        rec.val_h = h;
        rec.rc    = rc;
        probe_push(&rec);
    }
    return rc;
}

int _ZN17OBJAVBBCBASECLASS14CanvasSizeAcsr13GetCanvasSizeEjNS0_12STILL_ASPECTEPN8DefPinYc8RectSizeE(void *self, uint32_t size_idx, int aspect, uint16_t *out_rect)
{
    static fn_get_canvas_still_t real_fn = NULL;
    fn_get_canvas_still_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_get_canvas_still_t)dlsym(RTLD_NEXT, "_ZN17OBJAVBBCBASECLASS14CanvasSizeAcsr13GetCanvasSizeEjNS0_12STILL_ASPECTEPN8DefPinYc8RectSizeE");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    int rc = fn ? fn(self, size_idx, aspect, out_rect) : -1;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind   = (uint8_t)ZVP_PROBE_GET_CANVAS;
        rec.lr     = (uintptr_t)__builtin_return_address(0);
        rec.u0     = size_idx;
        rec.aspect = (uint8_t)(aspect & 0xFF);
        if (out_rect) {
            rec.can_w = out_rect[0];
            rec.can_h = out_rect[1];
        }
        rec.rc = rc;
        probe_push(&rec);
    }
    return rc;
}

int _ZN13UtilStillSize14CheckStillSizeEPN12MprCtrlStill15_StillSizeTableEN9DefStruct10CameraModeENS_8RectSizeEPbPNS_10SizeStatusE(
    void *tbl, int cam_mode, uint32_t rect_wh, uint8_t *out_ok, int *out_st)
{
    static fn_util_chk_still_t real_fn = NULL;
    fn_util_chk_still_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_util_chk_still_t)dlsym(RTLD_NEXT, "_ZN13UtilStillSize14CheckStillSizeEPN12MprCtrlStill15_StillSizeTableEN9DefStruct10CameraModeENS_8RectSizeEPbPNS_10SizeStatusE");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    int rc = fn ? fn(tbl, cam_mode, rect_wh, out_ok, out_st) : 0;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind   = (uint8_t)ZVP_PROBE_CHK_STILL_SZ;
        rec.lr     = (uintptr_t)__builtin_return_address(0);
        rec.u0     = (uint32_t)cam_mode;
        rec.val_w  = (uint16_t)(rect_wh & 0xFFFFu);
        rec.val_h  = (uint16_t)((rect_wh >> 16) & 0xFFFFu);
        rec.aspect = out_ok ? *out_ok : 0xFFu;
        rec.rc     = out_st ? *out_st : rc;
        probe_push(&rec);
    }
    return rc;
}

/* ============================================================================
 * 3. MprCtrl::GetStillRecInfo & MprIf 静态拍摄/写卡系列
 * ========================================================================== */
typedef int (*fn_get_still_rec_info_t)(uint8_t *out_info, int *p1, int *p2);
typedef unsigned long (*fn_encode_still_t)(void *self, uint32_t *param);
typedef unsigned long (*fn_make_write_still_t)(void *self, uint8_t *param, uint8_t *info);
typedef unsigned long (*fn_set_tgt_still_t)(void *self, unsigned long a1, int rec_type, unsigned long a3);
typedef unsigned long (*fn_set_still_sz_t)(void *self, unsigned long a1, unsigned long *sz_ptr, unsigned long a3);
typedef unsigned long (*fn_set_rec_asp_t)(void *self, uint32_t *asp_prm, unsigned long a2);

int _ZN7MprCtrl15GetStillRecInfoEPN9DefStruct13StillSizeInfoEPiS3_(uint8_t *out_info, int *p1, int *p2)
{
    static fn_get_still_rec_info_t real_fn = NULL;
    fn_get_still_rec_info_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_get_still_rec_info_t)dlsym(RTLD_NEXT, "_ZN7MprCtrl15GetStillRecInfoEPN9DefStruct13StillSizeInfoEPiS3_");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    int rc = fn ? fn(out_info, p1, p2) : -1;
    if (probe_should_capture() && out_info) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_GET_REC_INFO;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        memcpy(rec.raw, out_info, 24u);
        rec.u0   = p1 ? (uint32_t)*p1 : 0u;
        rec.u1   = p2 ? (uint32_t)*p2 : 0u;
        rec.rc   = rc;
        probe_push(&rec);
    }
    return rc;
}

unsigned long _ZN5MprIf11EncodeStillEPNS_16EncodeStillParamE(void *self, uint32_t *param)
{
    static fn_encode_still_t real_fn = NULL;
    fn_encode_still_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_encode_still_t)dlsym(RTLD_NEXT, "_ZN5MprIf11EncodeStillEPNS_16EncodeStillParamE");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, param) : 1ul;
    if (probe_should_capture() && param) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind  = (uint8_t)ZVP_PROBE_ENCODE_STILL;
        rec.lr    = (uintptr_t)__builtin_return_address(0);
        rec.u0    = param[2];
        rec.rec_w = (uint16_t)(param[3] & 0xFFFFu);
        rec.rec_h = (uint16_t)((param[3] >> 16) & 0xFFFFu);
        rec.can_w = (uint16_t)(param[4] & 0xFFFFu);
        rec.can_h = (uint16_t)((param[4] >> 16) & 0xFFFFu);
        rec.val_w = (uint16_t)(param[5] & 0xFFFFu);
        rec.val_h = (uint16_t)((param[5] >> 16) & 0xFFFFu);
        rec.rc    = (int32_t)rc;
        probe_push(&rec);
    }
    return rc;
}

typedef unsigned long (*fn_flush_write_still_t)(void *self, uint8_t *param, unsigned long a2);
typedef unsigned long (*fn_play_still_image_t)(void *self, unsigned long media, uint8_t *in_p, uint8_t *out_p);
typedef unsigned long (*fn_mpr_file_open_t)(const char *path, uint32_t mode, void **out_hdl);
typedef unsigned long (*fn_mpr_file_close_t)(void *hdl, bool b);

unsigned long _ZN5MprIf15FlushWriteStillEPNS_20FlushWriteStillParamEm(void *self, uint8_t *param, unsigned long a2)
{
    static fn_flush_write_still_t real_fn = NULL;
    fn_flush_write_still_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_flush_write_still_t)dlsym(RTLD_NEXT, "_ZN5MprIf15FlushWriteStillEPNS_20FlushWriteStillParamEm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, param, a2) : 1ul;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_FLUSH_WRITE;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        rec.u0   = (uint32_t)a2;
        if (param) memcpy(rec.raw, param, 48u);
        rec.rc   = (int32_t)rc;
        probe_push(&rec);
    }
    return rc;
}

unsigned long _ZN5MprIf14PlayStillImageEmPNS_21PlayStillImageInParamEPNS_22PlayStillImageOutParamE(
    void *self, unsigned long media, uint8_t *in_p, uint8_t *out_p)
{
    static fn_play_still_image_t real_fn = NULL;
    fn_play_still_image_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_play_still_image_t)dlsym(RTLD_NEXT, "_ZN5MprIf14PlayStillImageEmPNS_21PlayStillImageInParamEPNS_22PlayStillImageOutParamE");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, media, in_p, out_p) : 1ul;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_PLAY_IMAGE;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        rec.u0   = (uint32_t)media;
        if (in_p)  memcpy(rec.raw,   in_p,  48u);
        if (out_p) memcpy(rec.extra, out_p, 24u);
        rec.rc   = (int32_t)rc;
        probe_push(&rec);
    }
    return rc;
}

unsigned long _ZN9MprFileIf4OpenEPKcN3MPR8OpenModeEPPv(const char *path, uint32_t mode, void **out_hdl)
{
    static fn_mpr_file_open_t real_fn = NULL;
    fn_mpr_file_open_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_mpr_file_open_t)dlsym(RTLD_NEXT, "_ZN9MprFileIf4OpenEPKcN3MPR8OpenModeEPPv");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(path, mode, out_hdl) : 1ul;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_FILE_OPEN;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        rec.u0   = mode;
        rec.u1   = out_hdl ? (uint32_t)(uintptr_t)(*out_hdl) : 0u;
        if (path) {
            for (size_t i = 0u; i < sizeof(rec.raw) - 1u && path[i]; ++i) {
                rec.raw[i] = (uint8_t)path[i];
            }
        }
        rec.rc = (int32_t)rc;
        probe_push(&rec);
    }
    return rc;
}

unsigned long _ZN9MprFileIf5CloseEPvb(void *hdl, bool b)
{
    static fn_mpr_file_close_t real_fn = NULL;
    fn_mpr_file_close_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_mpr_file_close_t)dlsym(RTLD_NEXT, "_ZN9MprFileIf5CloseEPvb");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(hdl, b) : 1ul;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_FILE_CLOSE;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        rec.u0   = (uint32_t)(uintptr_t)hdl;
        rec.u1   = b ? 1u : 0u;
        rec.rc   = (int32_t)rc;
        probe_push(&rec);
    }
    return rc;
}

unsigned long _ZN5MprIf19MakeWriteStillImageEPNS_20WriteStillImageParamEPN3MPR9StillInfoE(void *self, uint8_t *param, uint8_t *info)
{
    static fn_make_write_still_t real_fn = NULL;
    fn_make_write_still_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_make_write_still_t)dlsym(RTLD_NEXT, "_ZN5MprIf19MakeWriteStillImageEPNS_20WriteStillImageParamEPN3MPR9StillInfoE");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, param, info) : 1ul;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_MAKE_STILL;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        if (param) memcpy(rec.raw, param, 48u);
        if (info) {
            memcpy(rec.extra, info, 24u);
            memcpy(&rec.val_w,  info + 0u,  sizeof(uint16_t));
            memcpy(&rec.val_h,  info + 2u,  sizeof(uint16_t));
            memcpy(&rec.tgt_w,  info + 4u,  sizeof(uint16_t));
            memcpy(&rec.tgt_h,  info + 6u,  sizeof(uint16_t));
            memcpy(&rec.voff_x, info + 8u,  sizeof(uint16_t));
            memcpy(&rec.voff_y, info + 10u, sizeof(uint16_t));
        }
        rec.rc = (int32_t)rc;
        probe_push(&rec);
    }
    return rc;
}

unsigned long _ZN5MprIf18SetTargetStillSizeEmN3MPR12StillRecTypeEm(void *self, unsigned long a1, int rec_type, unsigned long a3)
{
    static fn_set_tgt_still_t real_fn = NULL;
    fn_set_tgt_still_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_set_tgt_still_t)dlsym(RTLD_NEXT, "_ZN5MprIf18SetTargetStillSizeEmN3MPR12StillRecTypeEm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, a1, rec_type, a3) : 1ul;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_SET_TGT_SZ;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        rec.u0   = (uint32_t)a1;
        rec.u1   = (uint32_t)rec_type;
        rec.u2   = (uint32_t)a3;
        rec.rc   = (int32_t)rc;
        probe_push(&rec);
    }
    return rc;
}

unsigned long _ZN5MprIf12SetStillSizeEmPmm(void *self, unsigned long a1, unsigned long *sz_ptr, unsigned long a3)
{
    static fn_set_still_sz_t real_fn = NULL;
    fn_set_still_sz_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_set_still_sz_t)dlsym(RTLD_NEXT, "_ZN5MprIf12SetStillSizeEmPmm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, a1, sz_ptr, a3) : 1ul;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_SET_STILL_SZ;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        rec.u0   = (uint32_t)a1;
        rec.u1   = sz_ptr ? (uint32_t)sz_ptr[0] : 0u;
        rec.u2   = (uint32_t)a3;
        rec.rc   = (int32_t)rc;
        probe_push(&rec);
    }
    return rc;
}

unsigned long _ZN5MprIf12SetRecAspectEPNS_12VAspectParamEm(void *self, uint32_t *asp_prm, unsigned long a2)
{
    static fn_set_rec_asp_t real_fn = NULL;
    fn_set_rec_asp_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_set_rec_asp_t)dlsym(RTLD_NEXT, "_ZN5MprIf12SetRecAspectEPNS_12VAspectParamEm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, asp_prm, a2) : 1ul;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_SET_REC_ASP;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        rec.u0   = asp_prm ? asp_prm[0] : 0u;
        rec.u1   = asp_prm ? asp_prm[1] : 0u;
        rec.u2   = (uint32_t)a2;
        rec.rc   = (int32_t)rc;
        probe_push(&rec);
    }
    return rc;
}

/* ============================================================================
 * 4. Avbbc OSAL 全消息通道（OsalSndMsg / OsalSndMsgGlobal / OsalSndMsgDataflow）
 * ========================================================================== */
static void probe_on_osal_ex(uintptr_t lr, const char *tag,
                             uint32_t msg_id, const uint8_t *data,
                             uint32_t read_len, uint32_t alloc_len)
{
    if (!probe_should_capture() || !data || read_len < 4u) {
        return;
    }
    uint32_t mid_low = msg_id & 0x0FFFFFFFu;
    uint16_t cmd = (uint16_t)(((uint16_t)data[3] << 8) | data[2]);

    /* 过滤音频/BizLog/本地MWF队列/20ms定时器/陀螺仪与曝光/按键轮询/Shell工具控制噪声 */
    if (mid_low == 0x0061003Cu) return;
    if (mid_low == 0x008F013Au || mid_low == 0x008F0139u) return;
    if (mid_low == 0x0080003Bu) return;
    if (mid_low == 0x00910041u || mid_low == 0x00910040u) return;
    if (mid_low == 0x003E014Du) return;
    if (mid_low == 0x0097E124u || mid_low == 0x0030E075u) return;
    if (mid_low == 0x00720018u) return;
    if (mid_low == 0x016F0480u) return;
    if (mid_low == 0x00924127u && cmd == 0x0092u && data[0] == 0x11u) return;
    if (data[0] == 0x4Du && data[1] == 0x57u && data[2] == 0x46u && data[3] == 0x01u) return;
    if (mid_low == 0x0058003Fu && ((cmd & 0xFF00u) == 0x0200u || cmd == 0x0424u)) return;
    if (mid_low == 0x007AE05Du && cmd == 0x1507u) return;
    if ((mid_low == 0x007A0020u || mid_low == 0x007A804Cu) && cmd == 0x1800u) return;
    if ((mid_low == 0x0002E15Bu || mid_low == 0x00040193u) && cmd == 0x4049u) return;

    zvp_probe_rec_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.kind = (uint8_t)ZVP_PROBE_OSAL_MSG;
    rec.lr   = lr;
    rec.u0   = msg_id;
    rec.u1   = ((uint32_t)cmd << 16) | (read_len & 0xFFFFu);
    rec.u2   = alloc_len;
    if (tag) {
        for (size_t i = 0u; i < sizeof(rec.tag) - 1u && tag[i]; ++i) {
            rec.tag[i] = tag[i];
        }
    }
    size_t cpy = (read_len < sizeof(rec.raw)) ? (size_t)read_len : sizeof(rec.raw);
    memcpy(rec.raw, data, cpy);
    probe_push(&rec);
}
#endif /* ZVP_ENABLE_CAPTURE_PROBE */

void zvp_capture_probe_on_osal(uintptr_t lr, const char *tag,
                               uint32_t msg_id, const uint8_t *data, uint32_t len)
{
#if defined(ZVP_ENABLE_CAPTURE_PROBE) && ZVP_ENABLE_CAPTURE_PROBE
    probe_on_osal_ex(lr, tag, msg_id, data, len, len);
#else
    (void)lr;
    (void)tag;
    (void)msg_id;
    (void)data;
    (void)len;
#endif
}

#if defined(ZVP_ENABLE_CAPTURE_PROBE) && ZVP_ENABLE_CAPTURE_PROBE
typedef int (*fn_osalsnd_ex_t)(void *self, unsigned int msg_id, const unsigned char *data, unsigned int len);

int _ZN11ObjAvbbcCmn16OsalSndMsgGlobalEjPKhj(void *self, unsigned int msg_id, const unsigned char *data, unsigned int len)
{
    static fn_osalsnd_ex_t real_fn = NULL;
    fn_osalsnd_ex_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_osalsnd_ex_t)dlsym(RTLD_NEXT, "_ZN11ObjAvbbcCmn16OsalSndMsgGlobalEjPKhj");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    if (probe_should_capture()) {
        zvp_capture_probe_on_osal((uintptr_t)__builtin_return_address(0), "Global", msg_id, data, len);
    }
    return fn ? fn(self, msg_id, data, len) : -1;
}

int _ZN11ObjAvbbcCmn18OsalSndMsgDataflowEjPKhj(void *self, unsigned int msg_id, const unsigned char *data, unsigned int len)
{
    static fn_osalsnd_ex_t real_fn = NULL;
    fn_osalsnd_ex_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_osalsnd_ex_t)dlsym(RTLD_NEXT, "_ZN11ObjAvbbcCmn18OsalSndMsgDataflowEjPKhj");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    if (probe_should_capture()) {
        zvp_capture_probe_on_osal((uintptr_t)__builtin_return_address(0), "Dflow", msg_id, data, len);
    }
    return fn ? fn(self, msg_id, data, len) : -1;
}

int _ZN11ObjAvbbcCmn14OsalSndSyncMsgEjPKhj(void *self, unsigned int msg_id, const unsigned char *data, unsigned int len)
{
    static fn_osalsnd_ex_t real_fn = NULL;
    fn_osalsnd_ex_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_osalsnd_ex_t)dlsym(RTLD_NEXT, "_ZN11ObjAvbbcCmn14OsalSndSyncMsgEjPKhj");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    if (probe_should_capture()) {
        zvp_capture_probe_on_osal((uintptr_t)__builtin_return_address(0), "Sync", msg_id, data, len);
    }
    return fn ? fn(self, msg_id, data, len) : -1;
}

/* ============================================================================
 * 5. GetEntry_ImageSizeInfo / GetData_All / DataflowInfraSender / Pin / Exif
 * ========================================================================== */
typedef int  (*fn_get_entry_imgsize_t)(void *self, uint8_t *entry);
typedef void (*fn_get_data_all_t)(void *self, uint8_t *info);
typedef int  (*fn_dflow_send_async_t)(void *self, unsigned int msg_id, const uint8_t *msg);
typedef int  (*fn_dflow_pin_send_t)(void *self, unsigned long a1, unsigned short a2, unsigned long a3);
typedef int  (*fn_get_still_data_info_t)(int a0, int a1, int a2, int a3, int a4, int a5, uint8_t *out_info);
typedef unsigned long (*fn_set_exif_info_t)(void *self, int flag, const uint32_t *buf_area);
typedef unsigned long (*fn_encode_still4_t)(void *self, const uint8_t *region, const uint8_t *ltm, const uint8_t *meta, const uint8_t *jpg);
typedef unsigned long (*fn_set_margin_sync_t)(void *self, unsigned long a1, unsigned long a2, unsigned long a3);

int _ZN26C_DataflowInfra_StdData_YC22GetEntry_ImageSizeInfoEP35C_DataflowInfra_Entry_ImageSizeInfo(void *self, uint8_t *entry)
{
    static fn_get_entry_imgsize_t real_fn = NULL;
    fn_get_entry_imgsize_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_get_entry_imgsize_t)dlsym(RTLD_NEXT, "_ZN26C_DataflowInfra_StdData_YC22GetEntry_ImageSizeInfoEP35C_DataflowInfra_Entry_ImageSizeInfo");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    int rc = fn ? fn(self, entry) : -1;
    if (probe_should_capture() && entry && rc >= 0) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_GET_IMG_INFO;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        fill_img_info_fields(&rec, entry + 0x14u);
        rec.rc   = rc;
        if (rec.rec_w > 0u || rec.can_w > 0u || rec.val_w > 0u || rec.tgt_w > 0u) {
            probe_push(&rec);
        }
    }
    return rc;
}

void _ZN35C_DataflowInfra_Entry_ImageSizeInfo11GetData_AllEPN19DataflowInfra_StdYc22PIN_YC_IMAGE_SIZE_INFOE(void *self, uint8_t *info)
{
    static fn_get_data_all_t real_fn = NULL;
    fn_get_data_all_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_get_data_all_t)dlsym(RTLD_NEXT, "_ZN35C_DataflowInfra_Entry_ImageSizeInfo11GetData_AllEPN19DataflowInfra_StdYc22PIN_YC_IMAGE_SIZE_INFOE");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    if (fn) fn(self, info);
    if (probe_should_capture() && info) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_GET_DATA_ALL;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        fill_img_info_fields(&rec, info);
        if (rec.rec_w > 0u || rec.can_w > 0u || rec.val_w > 0u || rec.tgt_w > 0u) {
            probe_push(&rec);
        }
    }
}

int _ZN19DataflowInfraSender9SendASyncEjP16DataflowInfraMsg(void *self, unsigned int msg_id, const uint8_t *msg)
{
    static fn_dflow_send_async_t real_fn = NULL;
    fn_dflow_send_async_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_dflow_send_async_t)dlsym(RTLD_NEXT, "_ZN19DataflowInfraSender9SendASyncEjP16DataflowInfraMsg");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    if (probe_should_capture() && msg) {
        uint32_t msg_type = 0u;
        uint16_t plen = 0u;
        memcpy(&msg_type, msg + 4u, sizeof(uint32_t));
        if (msg_type == 1u) {
            memcpy(&plen, msg + 26u, sizeof(uint16_t));
        } else if (msg_type == 2u) {
            memcpy(&plen, msg + 8u, sizeof(uint16_t));
        }
        uint32_t mid_low = msg_id & 0x0FFFFFFFu;
        if (plen >= 4u && mid_low != 0x0061003Cu && mid_low != 0x0058003Fu &&
            mid_low != 0x008F013Au && mid_low != 0x008F0139u) {
            zvp_probe_rec_t rec;
            memset(&rec, 0, sizeof(rec));
            rec.kind = (uint8_t)ZVP_PROBE_DFLOW_SEND;
            rec.lr   = (uintptr_t)__builtin_return_address(0);
            rec.u0   = msg_id;
            rec.u1   = (msg_type << 16) | (uint32_t)plen;
            size_t cpy = (plen < sizeof(rec.raw)) ? (size_t)plen : sizeof(rec.raw);
            memcpy(rec.raw, msg + 16u, cpy);
            probe_push(&rec);
        }
    }
    return fn ? fn(self, msg_id, msg) : -1;
}

int _ZN16DataflowInfraPin4SendEmtm(void *self, unsigned long a1, unsigned short a2, unsigned long a3)
{
    static fn_dflow_pin_send_t real_fn = NULL;
    fn_dflow_pin_send_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_dflow_pin_send_t)dlsym(RTLD_NEXT, "_ZN16DataflowInfraPin4SendEmtm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    int rc = fn ? fn(self, a1, a2, a3) : -1;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_PIN_SEND;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        rec.u0   = (uint32_t)a1;
        rec.u1   = (uint32_t)a2;
        rec.u2   = (uint32_t)a3;
        rec.rc   = rc;
        probe_push(&rec);
    }
    return rc;
}

int _ZN7MprCtrl16GetStillDataInfoEiiiiiiPN12MprCtrlStill13StillDataInfoE(
    int a0, int a1, int a2, int a3, int a4, int a5, uint8_t *out_info)
{
    static fn_get_still_data_info_t real_fn = NULL;
    fn_get_still_data_info_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_get_still_data_info_t)dlsym(RTLD_NEXT, "_ZN7MprCtrl16GetStillDataInfoEiiiiiiPN12MprCtrlStill13StillDataInfoE");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    int rc = fn ? fn(a0, a1, a2, a3, a4, a5, out_info) : -1;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind  = (uint8_t)ZVP_PROBE_GET_DATA_INFO;
        rec.lr    = (uintptr_t)__builtin_return_address(0);
        rec.u0    = (uint32_t)a0;
        rec.u1    = (uint32_t)a1;
        rec.u2    = (uint32_t)a2;
        rec.rec_w = (uint16_t)(a3 & 0xFFFF);
        rec.rec_h = (uint16_t)(a4 & 0xFFFF);
        rec.can_w = (uint16_t)(a5 & 0xFFFF);
        if (out_info) memcpy(rec.raw, out_info, 24u);
        rec.rc    = rc;
        probe_push(&rec);
    }
    return rc;
}

unsigned long _ZN5MprIf11SetExifInfoEbPN3MPR10BufferAreaE(void *self, int flag, const uint32_t *buf_area)
{
    static fn_set_exif_info_t real_fn = NULL;
    fn_set_exif_info_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_set_exif_info_t)dlsym(RTLD_NEXT, "_ZN5MprIf11SetExifInfoEbPN3MPR10BufferAreaE");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, flag, buf_area) : 1ul;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_SET_EXIF;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        rec.u0   = (uint32_t)flag;
        if (buf_area) {
            rec.u1 = buf_area[0];
            rec.u2 = buf_area[1];
        }
        rec.rc = (int32_t)rc;
        probe_push(&rec);
    }
    return rc;
}

unsigned long _ZN5MprIf11EncodeStillEPN3MPR10RegionInfoEPNS0_5T_LTMEPNS0_17StillMetaAreaInfoEPNS0_7JpgInfoE(
    void *self, const uint8_t *region, const uint8_t *ltm, const uint8_t *meta, const uint8_t *jpg)
{
    static fn_encode_still4_t real_fn = NULL;
    fn_encode_still4_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_encode_still4_t)dlsym(RTLD_NEXT, "_ZN5MprIf11EncodeStillEPN3MPR10RegionInfoEPNS0_5T_LTMEPNS0_17StillMetaAreaInfoEPNS0_7JpgInfoE");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, region, ltm, meta, jpg) : 1ul;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_ENCODE_STILL4;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        if (region) memcpy(rec.raw, region, 24u);
        if (jpg)    memcpy(rec.extra, jpg, 24u);
        rec.rc = (int32_t)rc;
        probe_push(&rec);
    }
    return rc;
}

unsigned long _ZN5MprIf22SetStillSizeMarginSyncEmmm(void *self, unsigned long a1, unsigned long a2, unsigned long a3)
{
    static fn_set_margin_sync_t real_fn = NULL;
    fn_set_margin_sync_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_set_margin_sync_t)dlsym(RTLD_NEXT, "_ZN5MprIf22SetStillSizeMarginSyncEmmm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, a1, a2, a3) : 1ul;
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_MARGIN_SYNC;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        rec.u0   = (uint32_t)a1;
        rec.u1   = (uint32_t)a2;
        rec.u2   = (uint32_t)a3;
        rec.rc   = (int32_t)rc;
        probe_push(&rec);
    }
    return rc;
}

static inline uint32_t valloc_hash_idx(uintptr_t ptr)
{
    return (((uint32_t)ptr * 2654435761u) >> 21) & (ZVP_VALLOC_MAP_CAP - 1u);
}

static void record_valloc_ptr(const void *ptr, uint32_t size)
{
    if ((uintptr_t)ptr < 0x10000u || size == 0u) {
        return;
    }
    uint32_t idx = valloc_hash_idx((uintptr_t)ptr);
    uint64_t val = ((uint64_t)size << 32) | (uint64_t)(uint32_t)(uintptr_t)ptr;
    __atomic_store_n(&s_valloc_map[idx], val, __ATOMIC_RELAXED);
}

static uint32_t lookup_valloc_size(const void *ptr)
{
    if ((uintptr_t)ptr < 0x10000u) {
        return 0u;
    }
    uint32_t idx = valloc_hash_idx((uintptr_t)ptr);
    uint64_t val = __atomic_load_n(&s_valloc_map[idx], __ATOMIC_RELAXED);
    if ((uint32_t)(val & 0xFFFFFFFFULL) == (uint32_t)(uintptr_t)ptr) {
        return (uint32_t)(val >> 32);
    }
    return 0u;
}

int osal_valloc_msg_wait(unsigned int msg_id, void **pp_msg, unsigned int size, unsigned int wait)
{
    fn_osal_valloc_t fn = __atomic_load_n(&s_real_osal_valloc, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_osal_valloc_t)dlsym(RTLD_NEXT, "osal_valloc_msg_wait");
        if (fn) __atomic_store_n(&s_real_osal_valloc, fn, __ATOMIC_RELEASE);
    }
    int rc = fn ? fn(msg_id, pp_msg, size, wait) : -1;
    if (rc == 0 && pp_msg && *pp_msg) {
        record_valloc_ptr(*pp_msg, (uint32_t)size);
    }
    return rc;
}

int osal_snd_msg(unsigned int msg_id, void *msg)
{
    fn_osal_c_msg_t fn = __atomic_load_n(&s_real_osal_snd, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_osal_c_msg_t)dlsym(RTLD_NEXT, "osal_snd_msg");
        if (fn) __atomic_store_n(&s_real_osal_snd, fn, __ATOMIC_RELEASE);
    }
    if (__atomic_load_n(&s_osal_c_armed, __ATOMIC_ACQUIRE) &&
        !zvp_runtime_is_bypassed() &&
        (uintptr_t)msg >= 0x10000u) {
        uint32_t alloc_sz = lookup_valloc_size(msg);
        uint32_t rlen = (alloc_sz >= 4u) ? ((alloc_sz <= 48u) ? alloc_sz : 48u) : 16u;
        probe_on_osal_ex((uintptr_t)__builtin_return_address(0), "C_Snd", msg_id,
                         (const uint8_t *)msg, rlen, alloc_sz);
    }
    return fn ? fn(msg_id, msg) : -1;
}

int osal_snd_sync_msg(unsigned int msg_id, void *msg)
{
    fn_osal_c_msg_t fn = __atomic_load_n(&s_real_osal_sync, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_osal_c_msg_t)dlsym(RTLD_NEXT, "osal_snd_sync_msg");
        if (fn) __atomic_store_n(&s_real_osal_sync, fn, __ATOMIC_RELEASE);
    }
    if (__atomic_load_n(&s_osal_c_armed, __ATOMIC_ACQUIRE) &&
        !zvp_runtime_is_bypassed() &&
        (uintptr_t)msg >= 0x10000u) {
        uint32_t alloc_sz = lookup_valloc_size(msg);
        uint32_t rlen = (alloc_sz >= 4u) ? ((alloc_sz <= 48u) ? alloc_sz : 48u) : 16u;
        probe_on_osal_ex((uintptr_t)__builtin_return_address(0), "C_Sync", msg_id,
                         (const uint8_t *)msg, rlen, alloc_sz);
    }
    return fn ? fn(msg_id, msg) : -1;
}

int osal_snd_sync_direct(unsigned int msg_id, void *msg)
{
    fn_osal_c_msg_t fn = __atomic_load_n(&s_real_osal_dir, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_osal_c_msg_t)dlsym(RTLD_NEXT, "osal_snd_sync_direct");
        if (fn) __atomic_store_n(&s_real_osal_dir, fn, __ATOMIC_RELEASE);
    }
    if (__atomic_load_n(&s_osal_c_armed, __ATOMIC_ACQUIRE) &&
        !zvp_runtime_is_bypassed() &&
        (uintptr_t)msg >= 0x10000u) {
        uint32_t dlen = 0u;
        memcpy(&dlen, msg, sizeof(uint32_t));
        uint32_t cpy = (dlen >= 4u && dlen <= 48u) ? dlen : 48u;
        probe_on_osal_ex((uintptr_t)__builtin_return_address(0), "C_Dir", msg_id,
                         (const uint8_t *)msg, cpy, dlen);
    }
    return fn ? fn(msg_id, msg) : -1;
}

#endif /* ZVP_ENABLE_CAPTURE_PROBE */

/* 写卡完成序列号及其 MprIf::WriteStill 轻量计数钩子常驻编译，供对焦包围等待写卡完成 */
typedef unsigned long (*fn_write_still_t)(void *self, uint8_t *param, uint8_t *info, unsigned long count);
static volatile uint32_t s_write_still_seq = 0u;

uint32_t zvp_capture_get_write_still_seq(void)
{
    return __atomic_load_n(&s_write_still_seq, __ATOMIC_ACQUIRE);
}

unsigned long _ZN5MprIf10WriteStillEPNS_15WriteStillParamEPN3MPR9StillInfoEm(void *self, uint8_t *param, uint8_t *info, unsigned long count)
{
    static fn_write_still_t real_fn = NULL;
    fn_write_still_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_write_still_t)dlsym(RTLD_NEXT, "_ZN5MprIf10WriteStillEPNS_15WriteStillParamEPN3MPR9StillInfoEm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, param, info, count) : 1ul;
    __atomic_add_fetch(&s_write_still_seq, 1u, __ATOMIC_RELEASE);
#if defined(ZVP_ENABLE_CAPTURE_PROBE) && ZVP_ENABLE_CAPTURE_PROBE
    if (probe_should_capture()) {
        zvp_probe_rec_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.kind = (uint8_t)ZVP_PROBE_WRITE_STILL;
        rec.lr   = (uintptr_t)__builtin_return_address(0);
        rec.u0   = (uint32_t)count;
        if (param) {
            memcpy(rec.raw, param, 24u);
            memcpy(rec.extra, param + 48u, 24u);
            /* MprIfLog::WriteStill 读 +6,+7,+8 字节及 +12,+16,+20 (u16), +24 (u32) */
            memcpy(&rec.rec_w, param + 12u, sizeof(uint16_t));
            memcpy(&rec.rec_h, param + 16u, sizeof(uint16_t));
            memcpy(&rec.can_w, param + 20u, sizeof(uint16_t));
            memcpy(&rec.u1,    param + 24u, sizeof(uint32_t));
        }
        if (info) {
            memcpy(&rec.val_w,  info + 0u,  sizeof(uint16_t));
            memcpy(&rec.val_h,  info + 2u,  sizeof(uint16_t));
            memcpy(&rec.tgt_w,  info + 4u,  sizeof(uint16_t));
            memcpy(&rec.tgt_h,  info + 6u,  sizeof(uint16_t));
            memcpy(&rec.voff_x, info + 8u,  sizeof(uint16_t));
            memcpy(&rec.voff_y, info + 10u, sizeof(uint16_t));
            memcpy(&rec.can_h,  info + 12u, sizeof(uint16_t));
            memcpy(&rec.u2,     info + 16u, sizeof(uint32_t));
        }
        rec.rc = (int32_t)rc;
        probe_push(&rec);

        /* 抓取 StillInfo 中的核心 BufferArea {ptr, size} 描述符（不解引用指针，零崩风险） */
        if (info) {
            zvp_probe_rec_t brec;
            memset(&brec, 0, sizeof(brec));
            brec.kind = (uint8_t)ZVP_PROBE_STILL_BUFS;
            brec.lr   = rec.lr;
            memcpy(&brec.u0, info + 0xC8u, sizeof(uint32_t)); /* item count */
            memcpy(brec.raw + 0u,  info + 0x08u, 8u);
            memcpy(brec.raw + 8u,  info + 0x18u, 8u);
            memcpy(brec.raw + 16u, info + 0xD0u, 8u);
            memcpy(brec.raw + 24u, info + 0xE0u, 8u);
            memcpy(brec.raw + 32u, info + 0xF0u, 8u);
            memcpy(brec.raw + 40u, info + 0x100u, 8u);
            memcpy(brec.extra + 0u,  info + 0x110u, 8u);
            memcpy(brec.extra + 8u,  info + 0x120u, 8u);
            memcpy(brec.extra + 16u, info + 0x130u, 8u);
            probe_push(&brec);

            zvp_probe_rec_t mrec;
            memset(&mrec, 0, sizeof(mrec));
            mrec.kind = (uint8_t)ZVP_PROBE_STILL_META;
            mrec.lr   = rec.lr;
            memcpy(&mrec.u0, info + 0xC8u, sizeof(uint32_t));
            memcpy(mrec.raw,   info + 0x20u, 48u);
            memcpy(mrec.extra, info + 0x50u, 24u);
            probe_push(&mrec);
        }
    }
#endif
    return rc;
}

static uint32_t query_osal_msg_len(uint32_t msg_id, const uint8_t *msg)
{
    /* 仅 UIPC 消息 (bit15=1) 由 osal_valloc_msg_wait 分配且具备前置长度头 [msg-8] */
    if ((msg_id & 0x8000u) == 0u) {
        return 28u;
    }
    static volatile int s_msg_sz_resolved = 0;
    fn_osal_msg_size_t fn = __atomic_load_n(&s_real_osal_msg_sz, __ATOMIC_ACQUIRE);
    if (!fn && !__atomic_load_n(&s_msg_sz_resolved, __ATOMIC_ACQUIRE)) {
        fn = (fn_osal_msg_size_t)dlsym(RTLD_DEFAULT, "osal_msg_size");
        if (fn) {
            __atomic_store_n(&s_real_osal_msg_sz, fn, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&s_msg_sz_resolved, 1, __ATOMIC_RELEASE);
    }
    if (fn) {
        int sz = fn(msg);
        if (sz > 0 && sz <= 4096) {
            return (uint32_t)sz;
        }
    }
    return 28u;
}

static void inspect_rx_osal_msg(uintptr_t lr, const char *tag, uint32_t msg_id, const uint8_t *msg)
{
    if (!msg || (uintptr_t)msg < 0x10000u || zvp_runtime_is_bypassed()) {
        return;
    }
    if (msg[0] != 4u) {
        return;
    }
    uint16_t cmd = (uint16_t)(((uint16_t)msg[3] << 8) | (uint16_t)msg[2]);
    if (cmd != ZVP_OSAL_NOTIFY_CAPTURE_START &&
        cmd != ZVP_OSAL_NOTIFY_EXPOSURE &&
        cmd != 0x1002u &&
        cmd != ZVP_OSAL_NOTIFY_CONT_COUNT) {
        return;
    }
    if (!probe_should_capture() && cmd != ZVP_OSAL_NOTIFY_EXPOSURE) {
        return;
    }
    uint32_t len = query_osal_msg_len(msg_id, msg);
    if (len < 28u) {
        return;
    }
    uint32_t flag = (uint32_t)msg[8] | ((uint32_t)msg[9] << 8) |
                    ((uint32_t)msg[10] << 16) | ((uint32_t)msg[11] << 24);
    if (flag != ZVP_OSAL_NOTIFY_FLAG_EXPOSURE) {
        return;
    }

    bool trig = false;
    if (cmd == ZVP_OSAL_NOTIFY_EXPOSURE) {
        trig = zvp_runtime_on_exposure_osal_msg(msg_id, msg, len, tag);
    }
    if (!probe_should_capture()) {
        return;
    }

    zvp_probe_rec_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.kind = (uint8_t)ZVP_PROBE_EXP_NOTIFY;
    rec.lr   = lr;
    rec.u0   = msg_id;
    rec.u1   = ((uint32_t)cmd << 16) | (len & 0xFFFFu);
    rec.u2   = trig ? 1u : 0u;
    rec.rc   = 0;
    uint32_t cpy = (len < sizeof(rec.raw)) ? len : (uint32_t)sizeof(rec.raw);
    memcpy(rec.raw, msg, cpy);
    if (tag) {
        size_t tlen = strlen(tag);
        if (tlen >= sizeof(rec.tag)) tlen = sizeof(rec.tag) - 1u;
        memcpy(rec.tag, tag, tlen);
    }
    probe_push(&rec);
}

int osal_rcv_msg_tmo(unsigned int msg_id, void **pp_msg, unsigned int timeout)
{
    fn_osal_rcv_tmo_t fn = __atomic_load_n(&s_real_osal_rcv, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_osal_rcv_tmo_t)dlsym(RTLD_NEXT, "osal_rcv_msg_tmo");
        if (fn) {
            __atomic_store_n(&s_real_osal_rcv, fn, __ATOMIC_RELEASE);
        }
    }
    int rc = fn ? fn(msg_id, pp_msg, timeout) : -1;
    if (rc == 0 && pp_msg && (uintptr_t)(*pp_msg) >= 0x10000u && !zvp_runtime_is_bypassed()) {
        inspect_rx_osal_msg((uintptr_t)__builtin_return_address(0), "Rcv",
                            (uint32_t)msg_id, (const uint8_t *)(*pp_msg));
    }
    return rc;
}

#define ZVP_QCB_SLOTS_MAX 64u

typedef struct {
    volatile int  in_use;
    uint32_t      msg_id;
    fn_osal_qcb_t orig_cb;
    void         *handle;
} zvp_qcb_slot_t;

static zvp_qcb_slot_t s_qcb_slots[ZVP_QCB_SLOTS_MAX];

static void qcb_dispatch_slot(uint32_t idx, void *msg, void *arg)
{
    fn_osal_qcb_t cb = __atomic_load_n(&s_qcb_slots[idx].orig_cb, __ATOMIC_ACQUIRE);
    uint32_t msg_id  = __atomic_load_n(&s_qcb_slots[idx].msg_id, __ATOMIC_ACQUIRE);
    if (!zvp_runtime_is_bypassed() && (uintptr_t)msg >= 0x10000u) {
        inspect_rx_osal_msg((uintptr_t)cb, "CbRx", msg_id, (const uint8_t *)msg);
    }
    if (cb) {
        cb(msg, arg);
    }
}

#define DECL_QCB_TRAMP(N) \
    static void qcb_tramp_##N(void *msg, void *arg) { qcb_dispatch_slot((uint32_t)(N), msg, arg); }

#define QCB_TRAMP_8(n0, n1, n2, n3, n4, n5, n6, n7) \
    DECL_QCB_TRAMP(n0) DECL_QCB_TRAMP(n1) DECL_QCB_TRAMP(n2) DECL_QCB_TRAMP(n3) \
    DECL_QCB_TRAMP(n4) DECL_QCB_TRAMP(n5) DECL_QCB_TRAMP(n6) DECL_QCB_TRAMP(n7)

QCB_TRAMP_8( 0,  1,  2,  3,  4,  5,  6,  7)
QCB_TRAMP_8( 8,  9, 10, 11, 12, 13, 14, 15)
QCB_TRAMP_8(16, 17, 18, 19, 20, 21, 22, 23)
QCB_TRAMP_8(24, 25, 26, 27, 28, 29, 30, 31)
QCB_TRAMP_8(32, 33, 34, 35, 36, 37, 38, 39)
QCB_TRAMP_8(40, 41, 42, 43, 44, 45, 46, 47)
QCB_TRAMP_8(48, 49, 50, 51, 52, 53, 54, 55)
QCB_TRAMP_8(56, 57, 58, 59, 60, 61, 62, 63)

static const fn_osal_qcb_t s_qcb_tramps[ZVP_QCB_SLOTS_MAX] = {
    qcb_tramp_0,  qcb_tramp_1,  qcb_tramp_2,  qcb_tramp_3,  qcb_tramp_4,  qcb_tramp_5,  qcb_tramp_6,  qcb_tramp_7,
    qcb_tramp_8,  qcb_tramp_9,  qcb_tramp_10, qcb_tramp_11, qcb_tramp_12, qcb_tramp_13, qcb_tramp_14, qcb_tramp_15,
    qcb_tramp_16, qcb_tramp_17, qcb_tramp_18, qcb_tramp_19, qcb_tramp_20, qcb_tramp_21, qcb_tramp_22, qcb_tramp_23,
    qcb_tramp_24, qcb_tramp_25, qcb_tramp_26, qcb_tramp_27, qcb_tramp_28, qcb_tramp_29, qcb_tramp_30, qcb_tramp_31,
    qcb_tramp_32, qcb_tramp_33, qcb_tramp_34, qcb_tramp_35, qcb_tramp_36, qcb_tramp_37, qcb_tramp_38, qcb_tramp_39,
    qcb_tramp_40, qcb_tramp_41, qcb_tramp_42, qcb_tramp_43, qcb_tramp_44, qcb_tramp_45, qcb_tramp_46, qcb_tramp_47,
    qcb_tramp_48, qcb_tramp_49, qcb_tramp_50, qcb_tramp_51, qcb_tramp_52, qcb_tramp_53, qcb_tramp_54, qcb_tramp_55,
    qcb_tramp_56, qcb_tramp_57, qcb_tramp_58, qcb_tramp_59, qcb_tramp_60, qcb_tramp_61, qcb_tramp_62, qcb_tramp_63
};

int osal_reg_msg_queue_cb(unsigned int msg_id, void **out_handle, fn_osal_qcb_t cb, void *arg)
{
    fn_osal_reg_qcb_t fn = __atomic_load_n(&s_real_osal_reg_cb, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_osal_reg_qcb_t)dlsym(RTLD_NEXT, "osal_reg_msg_queue_cb");
        if (fn) {
            __atomic_store_n(&s_real_osal_reg_cb, fn, __ATOMIC_RELEASE);
        }
    }
    if (!fn) {
        return -1;
    }
    if (!cb || zvp_runtime_is_bypassed()) {
        return fn(msg_id, out_handle, cb, arg);
    }

    int slot_idx = -1;
    for (uint32_t i = 0u; i < ZVP_QCB_SLOTS_MAX; ++i) {
        if (__sync_bool_compare_and_swap(&s_qcb_slots[i].in_use, 0, 1)) {
            __atomic_store_n(&s_qcb_slots[i].msg_id, (uint32_t)msg_id, __ATOMIC_RELEASE);
            __atomic_store_n(&s_qcb_slots[i].orig_cb, cb, __ATOMIC_RELEASE);
            __atomic_store_n(&s_qcb_slots[i].handle, NULL, __ATOMIC_RELEASE);
            slot_idx = (int)i;
            break;
        }
    }
    if (slot_idx < 0) {
        return fn(msg_id, out_handle, cb, arg);
    }

    void *local_hdl = NULL;
    void **hdl_ptr = out_handle ? out_handle : &local_hdl;
    int rc = fn(msg_id, hdl_ptr, s_qcb_tramps[slot_idx], arg);
    if (rc == 0) {
        __atomic_store_n(&s_qcb_slots[slot_idx].handle, *hdl_ptr, __ATOMIC_RELEASE);
    } else {
        __atomic_store_n(&s_qcb_slots[slot_idx].in_use, 0, __ATOMIC_RELEASE);
    }
    return rc;
}

int osal_unreg_msg_queue_cb(unsigned int msg_id, void *handle)
{
    fn_osal_unreg_qcb_t fn = __atomic_load_n(&s_real_osal_unreg_cb, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_osal_unreg_qcb_t)dlsym(RTLD_NEXT, "osal_unreg_msg_queue_cb");
        if (fn) {
            __atomic_store_n(&s_real_osal_unreg_cb, fn, __ATOMIC_RELEASE);
        }
    }
    int rc = fn ? fn(msg_id, handle) : -1;
    if (rc == 0 && handle) {
        uint32_t qmask = (uint32_t)msg_id & 0x7FFFu;
        for (uint32_t i = 0u; i < ZVP_QCB_SLOTS_MAX; ++i) {
            if (__atomic_load_n(&s_qcb_slots[i].in_use, __ATOMIC_ACQUIRE) != 0 &&
                (__atomic_load_n(&s_qcb_slots[i].msg_id, __ATOMIC_RELAXED) & 0x7FFFu) == qmask &&
                __atomic_load_n(&s_qcb_slots[i].handle, __ATOMIC_ACQUIRE) == handle) {
                __atomic_store_n(&s_qcb_slots[i].handle, NULL, __ATOMIC_RELEASE);
                __atomic_store_n(&s_qcb_slots[i].in_use, 0, __ATOMIC_RELEASE);
                break;
            }
        }
    }
    return rc;
}

#if defined(ZVP_ENABLE_CAPTURE_PROBE) && ZVP_ENABLE_CAPTURE_PROBE
int _ZN3MWF6ObjPin4SendEjPNS_6ObjMsgE(void *self, unsigned int pin_id, void *obj_msg)
{
    fn_mwf_objpin_send_t fn = __atomic_load_n(&s_real_mwf_pin_send, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_mwf_objpin_send_t)dlsym(RTLD_NEXT, "_ZN3MWF6ObjPin4SendEjPNS_6ObjMsgE");
        if (fn) {
            __atomic_store_n(&s_real_mwf_pin_send, fn, __ATOMIC_RELEASE);
        }
    }
    if (probe_should_capture() && obj_msg) {
        fn_mwf_objmsg_u32_t get_cat = __atomic_load_n(&s_mwf_msg_get_cat, __ATOMIC_ACQUIRE);
        fn_mwf_objmsg_u32_t get_mid = __atomic_load_n(&s_mwf_msg_get_mid, __ATOMIC_ACQUIRE);
        if (!get_cat) {
            get_cat = (fn_mwf_objmsg_u32_t)dlsym(RTLD_DEFAULT, "_ZNK3MWF6ObjMsg13GetCategoryIdEv");
            if (get_cat) __atomic_store_n(&s_mwf_msg_get_cat, get_cat, __ATOMIC_RELEASE);
        }
        if (!get_mid) {
            get_mid = (fn_mwf_objmsg_u32_t)dlsym(RTLD_DEFAULT, "_ZNK3MWF6ObjMsg12GetMessageIdEv");
            if (get_mid) __atomic_store_n(&s_mwf_msg_get_mid, get_mid, __ATOMIC_RELEASE);
        }
        if (get_cat && get_mid) {
            uint32_t cat = get_cat(obj_msg);
            uint32_t mid = get_mid(obj_msg);
            if ((cat == 0x2008u && (mid == 0x1001u || mid == 0x1002u)) ||
                (cat == 0x200Au && mid == 0x100Cu)) {
                zvp_probe_rec_t rec;
                memset(&rec, 0, sizeof(rec));
                rec.kind = (uint8_t)ZVP_PROBE_EXP_NOTIFY;
                rec.lr   = (uintptr_t)__builtin_return_address(0);
                rec.u0   = (uint32_t)pin_id;
                rec.u1   = (cat << 16) | (mid & 0xFFFFu);
                rec.u2   = 0u;
                memcpy(rec.tag, "Pin", 4u);
                probe_push(&rec);
            }
        }
    }
    return fn ? fn(self, pin_id, obj_msg) : -1;
}
#endif /* ZVP_ENABLE_CAPTURE_PROBE */

/* ============================================================================
 * UI 主线程地址解析与日志转储
 * ========================================================================== */

#define ZVP_MOD_CACHE_MAX 32u

typedef struct zvp_mod_span {
    uintptr_t start;
    uintptr_t end;
    uintptr_t base;
    char      name[32];
} zvp_mod_span_t;

static zvp_mod_span_t s_mods[ZVP_MOD_CACHE_MAX];
static uint32_t       s_mod_cnt = 0u;
static bool           s_mods_scanned = false;

static int mod_scan_cb(struct dl_phdr_info *info, size_t size, void *data)
{
    (void)size;
    (void)data;
    if (!info || !info->dlpi_name || s_mod_cnt >= ZVP_MOD_CACHE_MAX) {
        return 0;
    }
    const char *base_name = strrchr(info->dlpi_name, '/');
    base_name = base_name ? (base_name + 1) : info->dlpi_name;
    if (!base_name[0]) {
        base_name = "im.elf";
    }
    if (!strstr(base_name, "libObj") &&
        !strstr(base_name, "libmpr") &&
        !strstr(base_name, "libBizFw") &&
        !strstr(base_name, "dataflowInfra") &&
        !strstr(base_name, "viewUnified") &&
        !strstr(base_name, "libosal") &&
        !strstr(base_name, "libavbbc") &&
        !strstr(base_name, "im.elf")) {
        return 0;
    }
    uintptr_t min_va = (uintptr_t)-1;
    uintptr_t max_va = 0u;
    for (int i = 0; i < (int)info->dlpi_phnum; ++i) {
        const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
        if (ph->p_type == PT_LOAD) {
            uintptr_t s = (uintptr_t)info->dlpi_addr + (uintptr_t)ph->p_vaddr;
            uintptr_t e = s + (uintptr_t)ph->p_memsz;
            if (s < min_va) min_va = s;
            if (e > max_va) max_va = e;
        }
    }
    if (max_va > min_va) {
        zvp_mod_span_t *m = &s_mods[s_mod_cnt++];
        m->start = min_va;
        m->end   = max_va;
        m->base  = (uintptr_t)info->dlpi_addr;
        size_t nlen = strlen(base_name);
        if (nlen >= sizeof(m->name)) nlen = sizeof(m->name) - 1u;
        memcpy(m->name, base_name, nlen);
        m->name[nlen] = '\0';
    }
    return 0;
}

static void format_caller(uintptr_t addr, char *out, size_t cap)
{
    if (!s_mods_scanned) {
        s_mods_scanned = true;
        s_mod_cnt = 0u;
        dl_iterate_phdr(mod_scan_cb, NULL);
    }
    for (uint32_t i = 0u; i < s_mod_cnt; ++i) {
        if (addr >= s_mods[i].start && addr < s_mods[i].end) {
            uintptr_t off = addr - s_mods[i].base;
            size_t nlen = strlen(s_mods[i].name);
            if (nlen + 12u < cap) {
                memcpy(out, s_mods[i].name, nlen);
                out[nlen++] = '+';
                out[nlen++] = '0';
                out[nlen++] = 'x';
                const char *hex = "0123456789abcdef";
                bool started = false;
                for (int sh = 28; sh >= 0; sh -= 4) {
                    unsigned nib = (unsigned)((off >> sh) & 0xFu);
                    if (nib != 0u || started || sh == 0) {
                        started = true;
                        if (nlen + 1u < cap) out[nlen++] = hex[nib];
                    }
                }
                out[nlen] = '\0';
                return;
            }
        }
    }
    const char *hex = "0123456789abcdef";
    size_t pos = 0u;
    if (cap > 10u) {
        out[pos++] = '0';
        out[pos++] = 'x';
        for (int sh = 28; sh >= 0; sh -= 4) {
            out[pos++] = hex[(unsigned)((addr >> sh) & 0xFu)];
        }
        out[pos] = '\0';
    } else if (cap > 0u) {
        out[0] = '\0';
    }
}

static void format_hex48(const uint8_t *buf, size_t len, char *out, size_t cap)
{
    static const char hex[] = "0123456789abcdef";
    size_t pos = 0u;
    for (size_t i = 0u; i < len && pos + 3u < cap; ++i) {
        if (i > 0u && (i % 4u) == 0u) {
            out[pos++] = '_';
        }
        out[pos++] = hex[(buf[i] >> 4) & 0xFu];
        out[pos++] = hex[buf[i] & 0xFu];
    }
    out[pos] = '\0';
}

void zvp_capture_probe_arm_osal(void)
{
    zvp_capture_probe_set_enabled(true);
    if (__sync_bool_compare_and_swap(&s_osal_c_armed, 0, 1)) {
        zvp_logf("cap_probe OSAL armed (8192 hash slots ready)");
    }
}

void zvp_capture_probe_drain_logs(void)
{
    static int s_probe_syms_resolved = 0;
    if (!s_probe_syms_resolved) {
        s_probe_syms_resolved = 1;
        if (!__atomic_load_n(&s_real_osal_rcv, __ATOMIC_RELAXED)) {
            fn_osal_rcv_tmo_t f = (fn_osal_rcv_tmo_t)dlsym(RTLD_NEXT, "osal_rcv_msg_tmo");
            if (f) __atomic_store_n(&s_real_osal_rcv, f, __ATOMIC_RELEASE);
        }
        if (!__atomic_load_n(&s_real_osal_reg_cb, __ATOMIC_RELAXED)) {
            fn_osal_reg_qcb_t f = (fn_osal_reg_qcb_t)dlsym(RTLD_NEXT, "osal_reg_msg_queue_cb");
            if (f) __atomic_store_n(&s_real_osal_reg_cb, f, __ATOMIC_RELEASE);
        }
        if (!__atomic_load_n(&s_real_osal_unreg_cb, __ATOMIC_RELAXED)) {
            fn_osal_unreg_qcb_t f = (fn_osal_unreg_qcb_t)dlsym(RTLD_NEXT, "osal_unreg_msg_queue_cb");
            if (f) __atomic_store_n(&s_real_osal_unreg_cb, f, __ATOMIC_RELEASE);
        }
        if (!__atomic_load_n(&s_real_osal_msg_sz, __ATOMIC_RELAXED)) {
            fn_osal_msg_size_t f = (fn_osal_msg_size_t)dlsym(RTLD_DEFAULT, "osal_msg_size");
            if (f) __atomic_store_n(&s_real_osal_msg_sz, f, __ATOMIC_RELEASE);
        }
#if defined(ZVP_ENABLE_CAPTURE_PROBE) && ZVP_ENABLE_CAPTURE_PROBE
        if (!__atomic_load_n(&s_real_osal_valloc, __ATOMIC_RELAXED)) {
            fn_osal_valloc_t f = (fn_osal_valloc_t)dlsym(RTLD_NEXT, "osal_valloc_msg_wait");
            if (f) __atomic_store_n(&s_real_osal_valloc, f, __ATOMIC_RELEASE);
        }
        if (!__atomic_load_n(&s_real_osal_snd, __ATOMIC_RELAXED)) {
            fn_osal_c_msg_t f = (fn_osal_c_msg_t)dlsym(RTLD_NEXT, "osal_snd_msg");
            if (f) __atomic_store_n(&s_real_osal_snd, f, __ATOMIC_RELEASE);
        }
        if (!__atomic_load_n(&s_real_osal_sync, __ATOMIC_RELAXED)) {
            fn_osal_c_msg_t f = (fn_osal_c_msg_t)dlsym(RTLD_NEXT, "osal_snd_sync_msg");
            if (f) __atomic_store_n(&s_real_osal_sync, f, __ATOMIC_RELEASE);
        }
        if (!__atomic_load_n(&s_real_osal_dir, __ATOMIC_RELAXED)) {
            fn_osal_c_msg_t f = (fn_osal_c_msg_t)dlsym(RTLD_NEXT, "osal_snd_sync_direct");
            if (f) __atomic_store_n(&s_real_osal_dir, f, __ATOMIC_RELEASE);
        }
        if (!__atomic_load_n(&s_real_mwf_pin_send, __ATOMIC_RELAXED)) {
            fn_mwf_objpin_send_t f = (fn_mwf_objpin_send_t)dlsym(RTLD_NEXT, "_ZN3MWF6ObjPin4SendEjPNS_6ObjMsgE");
            if (f) __atomic_store_n(&s_real_mwf_pin_send, f, __ATOMIC_RELEASE);
        }
#endif
    }
    if (!__atomic_load_n(&s_probe_enabled, __ATOMIC_RELAXED)) {
        uint32_t head = __atomic_load_n(&s_ring_head, __ATOMIC_RELAXED);
        uint32_t tail = __atomic_load_n(&s_ring_tail, __ATOMIC_ACQUIRE);
        if (head == tail) {
            return;
        }
    }

    uint32_t head = __atomic_load_n(&s_ring_head, __ATOMIC_RELAXED);
    uint32_t tail = __atomic_load_n(&s_ring_tail, __ATOMIC_ACQUIRE);
    while (head != tail) {
        zvp_probe_rec_t rec = s_ring[head];
        head = (head + 1u) % ZVP_PROBE_RING_CAP;
        __atomic_store_n(&s_ring_head, head, __ATOMIC_RELEASE);
        __atomic_fetch_add(&s_stat_drained, 1u, __ATOMIC_RELAXED);

        char caller[48];
        char hexbuf[128];
        char exbuf[128];
        format_caller(rec.lr, caller, sizeof(caller));

        switch ((zvp_probe_kind_t)rec.kind) {
        case ZVP_PROBE_SET_IMG_INFO:
        case ZVP_PROBE_SET_DATA_ALL:
        case ZVP_PROBE_GET_IMG_INFO:
        case ZVP_PROBE_GET_DATA_ALL: {
            const char *name = "SetImgInfo";
            if (rec.kind == (uint8_t)ZVP_PROBE_SET_DATA_ALL) name = "SetDataAll";
            else if (rec.kind == (uint8_t)ZVP_PROBE_GET_IMG_INFO) name = "GetImgInfo";
            else if (rec.kind == (uint8_t)ZVP_PROBE_GET_DATA_ALL) name = "GetDataAll";
            zvp_logf("cap_probe %s [%s] rec=%ux%u can=%ux%u voff=(%u,%u) val=%ux%u tgt=%ux%u asp=%u att=%u cnt=%u site=%u cmp=%u ut=0x%x",
                     name, caller,
                     (unsigned)rec.rec_w, (unsigned)rec.rec_h,
                     (unsigned)rec.can_w, (unsigned)rec.can_h,
                     (unsigned)rec.voff_x, (unsigned)rec.voff_y,
                     (unsigned)rec.val_w, (unsigned)rec.val_h,
                     (unsigned)rec.tgt_w, (unsigned)rec.tgt_h,
                     (unsigned)rec.aspect, (unsigned)rec.attach, (unsigned)rec.content,
                     (unsigned)rec.data_site, (unsigned)rec.compress,
                     (unsigned)rec.u0);
            break;
        }
        case ZVP_PROBE_SET_REC_X:
            zvp_logf("cap_probe SetRecX [%s] rec_w=%u", caller, (unsigned)rec.rec_w);
            break;
        case ZVP_PROBE_CHK_CANVAS:
            zvp_logf("cap_probe CheckCanvasStill [%s] %ux%u -> %d",
                     caller, (unsigned)rec.val_w, (unsigned)rec.val_h, (int)rec.rc);
            break;
        case ZVP_PROBE_GET_CANVAS:
            zvp_logf("cap_probe GetCanvas [%s] idx=%u asp=%u -> %ux%u rc=%d",
                     caller, (unsigned)rec.u0, (unsigned)rec.aspect,
                     (unsigned)rec.can_w, (unsigned)rec.can_h, (int)rec.rc);
            break;
        case ZVP_PROBE_ENCODE_STILL:
            zvp_logf("cap_probe EncodeStill [%s] p2=0x%x p3=%ux%u p4=%ux%u p5=%ux%u rc=%d",
                     caller, (unsigned)rec.u0,
                     (unsigned)rec.rec_w, (unsigned)rec.rec_h,
                     (unsigned)rec.can_w, (unsigned)rec.can_h,
                     (unsigned)rec.val_w, (unsigned)rec.val_h, (int)rec.rc);
            break;
        case ZVP_PROBE_CHK_STILL_SZ:
            zvp_logf("cap_probe CheckStillSize [%s] mode=%u %ux%u ok=%u st=%d",
                     caller, (unsigned)rec.u0,
                     (unsigned)rec.val_w, (unsigned)rec.val_h,
                     (unsigned)rec.aspect, (int)rec.rc);
            break;
        case ZVP_PROBE_WRITE_STILL:
            format_hex48(rec.raw, 24u, hexbuf, sizeof(hexbuf));
            format_hex48(rec.extra, 24u, exbuf, sizeof(exbuf));
            zvp_logf("cap_probe WriteStill [%s] cnt=%u p12/16/20=(%u,%u,%u) p24=0x%x info=(%u,%u,%u,%u,%u,%u,%u,0x%x) rc=%d raw=%s p48=%s",
                     caller, (unsigned)rec.u0,
                     (unsigned)rec.rec_w, (unsigned)rec.rec_h, (unsigned)rec.can_w,
                     (unsigned)rec.u1,
                     (unsigned)rec.val_w, (unsigned)rec.val_h,
                     (unsigned)rec.tgt_w, (unsigned)rec.tgt_h,
                     (unsigned)rec.voff_x, (unsigned)rec.voff_y, (unsigned)rec.can_h,
                     (unsigned)rec.u2,
                     (int)rec.rc, hexbuf, exbuf);
            break;
        case ZVP_PROBE_MAKE_STILL:
            format_hex48(rec.raw, 48u, hexbuf, sizeof(hexbuf));
            format_hex48(rec.extra, 24u, exbuf, sizeof(exbuf));
            zvp_logf("cap_probe MakeStill [%s] info=(%u,%u,%u,%u,%u,%u) rc=%d p48=%s i24=%s",
                     caller, (unsigned)rec.val_w, (unsigned)rec.val_h,
                     (unsigned)rec.tgt_w, (unsigned)rec.tgt_h,
                     (unsigned)rec.voff_x, (unsigned)rec.voff_y,
                     (int)rec.rc, hexbuf, exbuf);
            break;
        case ZVP_PROBE_STILL_BUFS:
            format_hex48(rec.raw, 48u, hexbuf, sizeof(hexbuf));
            format_hex48(rec.extra, 24u, exbuf, sizeof(exbuf));
            zvp_logf("cap_probe StillBufs [%s] cnt=%u a=%s b=%s",
                     caller, (unsigned)rec.u0, hexbuf, exbuf);
            break;
        case ZVP_PROBE_STILL_META:
            format_hex48(rec.raw, 48u, hexbuf, sizeof(hexbuf));
            format_hex48(rec.extra, 24u, exbuf, sizeof(exbuf));
            zvp_logf("cap_probe StillMeta [%s] cnt=%u m20=%s m50=%s",
                     caller, (unsigned)rec.u0, hexbuf, exbuf);
            break;
        case ZVP_PROBE_FLUSH_WRITE:
            format_hex48(rec.raw, 48u, hexbuf, sizeof(hexbuf));
            zvp_logf("cap_probe FlushWrite [%s] a2=0x%x rc=%d p48=%s",
                     caller, (unsigned)rec.u0, (int)rec.rc, hexbuf);
            break;
        case ZVP_PROBE_FILE_OPEN: {
            char pbuf[48];
            memcpy(pbuf, rec.raw, sizeof(pbuf));
            pbuf[sizeof(pbuf) - 1u] = '\0';
            zvp_logf("cap_probe MprOpen [%s] mode=%u hdl=0x%x rc=%d path=%s",
                     caller, (unsigned)rec.u0, (unsigned)rec.u1, (int)rec.rc, pbuf);
            break;
        }
        case ZVP_PROBE_FILE_CLOSE:
            zvp_logf("cap_probe MprClose [%s] hdl=0x%x b=%u rc=%d",
                     caller, (unsigned)rec.u0, (unsigned)rec.u1, (int)rec.rc);
            break;
        case ZVP_PROBE_PLAY_IMAGE:
            format_hex48(rec.raw, 48u, hexbuf, sizeof(hexbuf));
            format_hex48(rec.extra, 24u, exbuf, sizeof(exbuf));
            zvp_logf("cap_probe PlayStillImg [%s] media=%u rc=%d in=%s out=%s",
                     caller, (unsigned)rec.u0, (int)rec.rc, hexbuf, exbuf);
            break;
        case ZVP_PROBE_GET_REC_INFO:
            format_hex48(rec.raw, 24u, hexbuf, sizeof(hexbuf));
            zvp_logf("cap_probe GetStillRecInfo [%s] p1=%d p2=%d rc=%d raw=%s",
                     caller, (int)rec.u0, (int)rec.u1, (int)rec.rc, hexbuf);
            break;
        case ZVP_PROBE_SET_TGT_SZ:
            zvp_logf("cap_probe SetTgtStillSz [%s] a1=0x%x type=%u a3=0x%x rc=%d",
                     caller, (unsigned)rec.u0, (unsigned)rec.u1, (unsigned)rec.u2, (int)rec.rc);
            break;
        case ZVP_PROBE_SET_STILL_SZ:
            zvp_logf("cap_probe SetStillSize [%s] a1=0x%x p0=0x%x a3=0x%x rc=%d",
                     caller, (unsigned)rec.u0, (unsigned)rec.u1, (unsigned)rec.u2, (int)rec.rc);
            break;
        case ZVP_PROBE_SET_REC_ASP:
            zvp_logf("cap_probe SetRecAspect [%s] p0=0x%x p1=0x%x a2=0x%x rc=%d",
                     caller, (unsigned)rec.u0, (unsigned)rec.u1, (unsigned)rec.u2, (int)rec.rc);
            break;
        case ZVP_PROBE_OSAL_MSG: {
            uint16_t cmd = (uint16_t)(rec.u1 >> 16);
            uint16_t len = (uint16_t)(rec.u1 & 0xFFFFu);
            format_hex48(rec.raw, (len < 48u) ? len : 48u, hexbuf, sizeof(hexbuf));
            zvp_logf("cap_probe OSAL[%s] [%s] mid=0x%08x cmd=0x%04x len=%u/%u d=%s",
                     rec.tag, caller, (unsigned)rec.u0, (unsigned)cmd,
                     (unsigned)len, (unsigned)rec.u2, hexbuf);
            break;
        }
        case ZVP_PROBE_DFLOW_SEND: {
            uint16_t mtype = (uint16_t)(rec.u1 >> 16);
            uint16_t plen  = (uint16_t)(rec.u1 & 0xFFFFu);
            format_hex48(rec.raw, (plen < 48u) ? plen : 48u, hexbuf, sizeof(hexbuf));
            zvp_logf("cap_probe DflowSend [%s] mid=0x%08x type=%u len=%u d=%s",
                     caller, (unsigned)rec.u0, (unsigned)mtype, (unsigned)plen, hexbuf);
            break;
        }
        case ZVP_PROBE_PIN_SEND:
            zvp_logf("cap_probe PinSend [%s] a1=0x%x a2=0x%x a3=0x%x rc=%d",
                     caller, (unsigned)rec.u0, (unsigned)rec.u1, (unsigned)rec.u2, (int)rec.rc);
            break;
        case ZVP_PROBE_GET_DATA_INFO:
            format_hex48(rec.raw, 24u, hexbuf, sizeof(hexbuf));
            zvp_logf("cap_probe GetStillDataInfo [%s] a=(%d,%d,%d,%u,%u,%u) rc=%d out=%s",
                     caller, (int)rec.u0, (int)rec.u1, (int)rec.u2,
                     (unsigned)rec.rec_w, (unsigned)rec.rec_h, (unsigned)rec.can_w,
                     (int)rec.rc, hexbuf);
            break;
        case ZVP_PROBE_SET_EXIF:
            zvp_logf("cap_probe SetExifInfo [%s] flag=%u buf=(0x%x,0x%x) rc=%d",
                     caller, (unsigned)rec.u0, (unsigned)rec.u1, (unsigned)rec.u2, (int)rec.rc);
            break;
        case ZVP_PROBE_ENCODE_STILL4:
            format_hex48(rec.raw, 24u, hexbuf, sizeof(hexbuf));
            format_hex48(rec.extra, 24u, exbuf, sizeof(exbuf));
            zvp_logf("cap_probe EncodeStill4 [%s] rc=%d reg=%s jpg=%s",
                     caller, (int)rec.rc, hexbuf, exbuf);
            break;
        case ZVP_PROBE_MARGIN_SYNC:
            zvp_logf("cap_probe SetMarginSync [%s] a=(0x%x,0x%x,0x%x) rc=%d",
                     caller, (unsigned)rec.u0, (unsigned)rec.u1, (unsigned)rec.u2, (int)rec.rc);
            break;
        case ZVP_PROBE_EXP_NOTIFY:
            if (strcmp(rec.tag, "Pin") == 0) {
                zvp_logf("cap_probe ExpPin [%s] pin=0x%x msg=0x%08x",
                         caller, (unsigned)rec.u0, (unsigned)rec.u1);
            } else {
                uint16_t cmd = (uint16_t)(rec.u1 >> 16);
                uint16_t len = (uint16_t)(rec.u1 & 0xFFFFu);
                uint32_t seq = (uint32_t)rec.raw[4] | ((uint32_t)rec.raw[5] << 8) |
                               ((uint32_t)rec.raw[6] << 16) | ((uint32_t)rec.raw[7] << 24);
                uint32_t mem = (uint32_t)rec.raw[12] | ((uint32_t)rec.raw[13] << 8) |
                               ((uint32_t)rec.raw[14] << 16) | ((uint32_t)rec.raw[15] << 24);
                uint32_t ord = (uint32_t)rec.raw[16] | ((uint32_t)rec.raw[17] << 8) |
                               ((uint32_t)rec.raw[18] << 16) | ((uint32_t)rec.raw[19] << 24);
                format_hex48(rec.raw, (len < 28u) ? len : 28u, hexbuf, sizeof(hexbuf));
                zvp_logf("cap_probe ExpRx[%s] [%s] mid=0x%08x cmd=0x%04x len=%u trig=%u seq=%u mem=%u ord=%u d=%s",
                         rec.tag, caller, (unsigned)rec.u0, (unsigned)cmd, (unsigned)len,
                         (unsigned)rec.u2, (unsigned)seq, (unsigned)mem, (unsigned)ord, hexbuf);
            }
            break;
        default:
            break;
        }
    }
}

/* 真实录像进行中跟踪：录制生命周期钩子始终生效（不依赖已停用的 PREREC_PROBE 观察块），
 * 供模式拨盘/变焦在录制中回退原厂行为；状态仅由进入录像与退出/取消录像路径更新。 */
static volatile int s_movie_recording;

bool zvp_capture_probe_movie_recording(void)
{
    return __atomic_load_n(&s_movie_recording, __ATOMIC_ACQUIRE) != 0;
}

#if defined(ZVP_ENABLE_PREREC_PROBE) && ZVP_ENABLE_PREREC_PROBE
/* ============================================================================
 * P2 (v48): CacheRec / PreRec 只读观察钩子
 * 仅转发并记录调用次数、返回码与入参前若干字, 不修改任何参数与行为。
 * 用于确认 ZV-E10 上正常录像启动/停止时是否走到 MprIf::PreRecStart /
 * SetCacheRecParam / PostRecStop, 以及参数结构内容。
 * ========================================================================== */
static volatile uint32_t g_prerec_calls;
static volatile uint32_t g_postrec_calls;
static volatile uint32_t g_cacherec_calls;
static volatile uint32_t g_looprec_calls;
static volatile uint32_t g_p3_tried;
static uint32_t zvp_p9_core_state(void *self);
static uint32_t zvp_p9_core_ptr(void *self);
static uint32_t zvp_p9_fea_ptr(void *self);

typedef unsigned long (*fn_mprif_prerec_t)(void *self, const uint32_t *param);
typedef unsigned long (*fn_mprif_postrec_t)(void *self);
typedef unsigned long (*fn_mprif_cacherec_t)(void *self, const uint32_t *param, unsigned long a2);
typedef unsigned long (*fn_mprif_looprec_t)(void *self, const uint32_t *param, unsigned long a2);

unsigned long _ZN5MprIf11PreRecStartEPNS_16PreRecStartParamE(void *self, const uint32_t *param)
{
    static fn_mprif_prerec_t real_fn = NULL;
    fn_mprif_prerec_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_mprif_prerec_t)dlsym(RTLD_NEXT, "_ZN5MprIf11PreRecStartEPNS_16PreRecStartParamE");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, param) : 1ul;
    uint32_t n = __atomic_add_fetch(&g_prerec_calls, 1u, __ATOMIC_RELAXED);
    if (n <= 6u || (n & 31u) == 0u) {
        const uint32_t *p = (param && ((uintptr_t)param & 3u) == 0u) ? param : NULL;
        zvp_logf("prerec P2 PreRecStart #%u self=%p param=%p rc=%u p0..7=%08x %08x %08x %08x %08x %08x %08x %08x",
                 (unsigned)n, self, (const void *)param, (unsigned)rc,
                 p ? (unsigned)p[0] : 0u, p ? (unsigned)p[1] : 0u,
                 p ? (unsigned)p[2] : 0u, p ? (unsigned)p[3] : 0u,
                 p ? (unsigned)p[4] : 0u, p ? (unsigned)p[5] : 0u,
                 p ? (unsigned)p[6] : 0u, p ? (unsigned)p[7] : 0u);
        zvp_logf("prerec P9 PreRecStart #%u st=%u", (unsigned)n, (unsigned)zvp_p9_core_state(self));
    }
    /* P3 (v49): 首次 PreRecStart 成功后, 以最小矩阵探测 MprIf::SetCacheRecParam
     * 的接受条件 (FeaCore 仅当 [this+0x2cc]∈{3,4} 且 id 槽状态∈{1,5} 时返回 0)。
     * 只记录返回码, 不改其它行为; 失败返回 0xA/5 无副作用。 */
    if (rc == 0ul && __atomic_exchange_n(&g_p3_tried, 1u, __ATOMIC_RELAXED) == 0u) {
        fn_mprif_cacherec_t cfn = (fn_mprif_cacherec_t)dlsym(
            RTLD_NEXT, "_ZN5MprIf16SetCacheRecParamEPNS_13CacheRecParamEm");
        if (cfn) {
            for (uint32_t id = 0u; id < 4u; ++id) {
                uint32_t prm[2];
                prm[0] = id;      /* +0: u16 id (u32 槽) */
                prm[1] = 1u;      /* +4: u8  value = 1 (byte0) */
                unsigned long r = cfn(self, prm, 1ul);
                zvp_logf("prerec P3 SetCacheRecParam id=%u val=1 rc=%u", (unsigned)id, (unsigned)r);
            }
        } else {
            zvp_logf("prerec P3 dlsym SetCacheRecParam failed");
        }
    }
    return rc;
}

unsigned long _ZN5MprIf11PostRecStopEv(void *self)
{
    static fn_mprif_postrec_t real_fn = NULL;
    fn_mprif_postrec_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_mprif_postrec_t)dlsym(RTLD_NEXT, "_ZN5MprIf11PostRecStopEv");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self) : 1ul;
    uint32_t n = __atomic_add_fetch(&g_postrec_calls, 1u, __ATOMIC_RELAXED);
    if (n <= 6u || (n & 31u) == 0u) {
        zvp_logf("prerec P2 PostRecStop #%u self=%p rc=%u", (unsigned)n, self, (unsigned)rc);
    }
    return rc;
}

unsigned long _ZN5MprIf16SetCacheRecParamEPNS_13CacheRecParamEm(void *self, const uint32_t *param, unsigned long a2)
{
    static fn_mprif_cacherec_t real_fn = NULL;
    fn_mprif_cacherec_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_mprif_cacherec_t)dlsym(RTLD_NEXT, "_ZN5MprIf16SetCacheRecParamEPNS_13CacheRecParamEm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, param, a2) : 1ul;
    uint32_t n = __atomic_add_fetch(&g_cacherec_calls, 1u, __ATOMIC_RELAXED);
    if (n <= 6u || (n & 31u) == 0u) {
        const uint32_t *p = (param && ((uintptr_t)param & 3u) == 0u) ? param : NULL;
        zvp_logf("prerec P2 SetCacheRecParam #%u self=%p param=%p a2=%u rc=%u p0..7=%08x %08x %08x %08x %08x %08x %08x %08x",
                 (unsigned)n, self, (const void *)param, (unsigned)a2, (unsigned)rc,
                 p ? (unsigned)p[0] : 0u, p ? (unsigned)p[1] : 0u,
                 p ? (unsigned)p[2] : 0u, p ? (unsigned)p[3] : 0u,
                 p ? (unsigned)p[4] : 0u, p ? (unsigned)p[5] : 0u,
                 p ? (unsigned)p[6] : 0u, p ? (unsigned)p[7] : 0u);
    }
    return rc;
}

unsigned long _ZN5MprIf17SetRecLoopRecModeEPNS_16LoopRecModeParamEm(void *self, const uint32_t *param, unsigned long a2)
{
    static fn_mprif_looprec_t real_fn = NULL;
    fn_mprif_looprec_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_mprif_looprec_t)dlsym(RTLD_NEXT, "_ZN5MprIf17SetRecLoopRecModeEPNS_16LoopRecModeParamEm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, param, a2) : 1ul;
    uint32_t n = __atomic_add_fetch(&g_looprec_calls, 1u, __ATOMIC_RELAXED);
    if (n <= 6u || (n & 31u) == 0u) {
        const uint32_t *p = (param && ((uintptr_t)param & 3u) == 0u) ? param : NULL;
        zvp_logf("prerec P2 SetRecLoopRecMode #%u self=%p param=%p a2=%u rc=%u p0..3=%08x %08x %08x %08x",
                 (unsigned)n, self, (const void *)param, (unsigned)a2, (unsigned)rc,
                 p ? (unsigned)p[0] : 0u, p ? (unsigned)p[1] : 0u,
                 p ? (unsigned)p[2] : 0u, p ? (unsigned)p[3] : 0u);
    }
    return rc;
}

/* P4 (v50): EnterRec / RecStart 只读参数转储, 用于定位 EnterRecParam 中 bCacheRec 字段与
 * 确认 ZV-E10 普通录像进入 EnterRec 时该字段是否为 0 */
static volatile uint32_t g_enterrec_calls;
static volatile uint32_t g_recstart_calls;

typedef unsigned long (*fn_mprif_enterrec_t)(void *self, const uint32_t *param, unsigned long a2, unsigned long a3);
typedef unsigned long (*fn_mprif_recstart_t)(void *self, const uint32_t *param, unsigned long a2);

/* P5/P6/P7 (v51/v52/v53): EnterRecParam 条目布局已静态确认为 0xf0 字节/条, bCacheRec 位于条目
 * 偏移 +0x31 (由 FeaCore::CreateEnterRecParam 1:1 拷贝至 RecorderDef::EnterRecParam,
 * 并在 FeaCore::EnterRec 的调试转储中以 ", bCacheRec:" 打印 [entry+0x31] 佐证)。
 * v51: 转发前将每条目 +0x31 置 1。v52: 追加 RA 与原始字节日志。
 * v53: 调用返回后把 +0x31 恢复原值, 隔离 "FeaCore 看到 bCacheRec=1" 与
 *      "libObj 后续读到 bCacheRec=1" 两种效应。 */
#define ZVP_ENTER_PARAM_ENTRY_SZ 0xf0u
#define ZVP_ENTER_PARAM_OFF_CONT 0x30u
#define ZVP_ENTER_PARAM_OFF_CACHEREC 0x31u

extern void zvp_p6_on_enterrec(void);

/* P9 (v55/v56): 只读探测 FeaCore 状态 [fea+0x2cc]。
 * 依据: MprIf 对象首字段是 FeaIf 对象指针 (MprIf::EnterRec 先 `ldr r0,[self]` 再转发);
 * FeaIf::SetCacheRecParam (0x5558c0) 尾部 `ldr r0,[r4,#4]` 后调 FeaCore::SetCacheRecParam,
 * 即 FeaCore 对象 = *(u32*)(FeaIf+4)。FeaCore::SetCacheRecParam 要求 [this+0x2cc]∈{3,4}。
 * 只读不写, 返回 0xFFFFFFFF=空指针, 0xFFFFFFFE=指针可疑。 */
static uint32_t zvp_p9_core_ptr(void *self)
{
    if (!self) {
        return 0u;
    }
    uint32_t core = *(const volatile uint32_t *)self;
    if (core < 0x1000u || (core & 3u) != 0u) {
        return 0u;
    }
    return core;
}

static uint32_t zvp_p9_fea_ptr(void *self)
{
    uint32_t core = zvp_p9_core_ptr(self);
    if (core == 0u) {
        return 0u;
    }
    uint32_t fea = *(const volatile uint32_t *)((const uint8_t *)(uintptr_t)core + 4u);
    if (fea < 0x1000u || (fea & 3u) != 0u) {
        return 0u;
    }
    return fea;
}

static uint32_t zvp_p9_core_state(void *self)
{
    if (!self) {
        return 0xFFFFFFFFu;
    }
    uint32_t fea = zvp_p9_fea_ptr(self);
    if (fea == 0u) {
        return 0xFFFFFFFEu;
    }
    return *(const volatile uint32_t *)((const uint8_t *)(uintptr_t)fea + 0x2ccu);
}

/* P10 (v56): EnterRec 之后 4 秒窗口内, 记录 libObj 分发的 ObjMsg 消息 ID
 * (钩住 MWF::ObjMsg::GetMessageId, libObj PLT 0x10dc2c), 用于对比正常流程与
 * bCacheRec=1 时通知消息序列的差异 (如 ProcEnterRec 等的那条事件是否缺失)。 */
static volatile uint32_t g_p10_on;
static volatile uint32_t g_p10_logged;

static void *p10_off_thread(void *arg)
{
    (void)arg;
    usleep(2500 * 1000);
    __atomic_store_n(&g_p10_on, 0u, __ATOMIC_RELEASE);
    return NULL;
}

static void zvp_p10_start(void)
{
    __atomic_store_n(&g_p10_logged, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_p10_on, 1u, __ATOMIC_RELEASE);
    pthread_t th;
    if (pthread_create(&th, NULL, p10_off_thread, NULL) == 0) {
        (void)pthread_detach(th);
    }
}

/* v58: P11 —— 观测 libObj 侧 EnterRec 完成事件的等待/接收路径。
 * 依据 libObj 0x95BDEE: ProcEnterRec 在 MprIf::EnterRec 返回 0 后调用
 * EventHandlerWrapper::WaitEvent([this+0x28], -1) 阻塞, 再 GetEvtCount + RecvEvent 取 ObjMsg。
 * WaitEvent 定义于 libObj (0x93ca75, STB_GLOBAL, 经 PLT 调用) 可被本插件 interpose;
 * RecvEvent 由 libObj 从外部库导入, 同样可 interpose。只读转记, 不改行为。 */
static volatile uint32_t g_p11_on;
static volatile uint32_t g_p11_logged;

static void *p11_off_thread(void *arg)
{
    (void)arg;
    usleep(15000 * 1000);
    __atomic_store_n(&g_p11_on, 0u, __ATOMIC_RELEASE);
    return NULL;
}

static void zvp_p11_start(void)
{
    __atomic_store_n(&g_p11_logged, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&g_p11_on, 1u, __ATOMIC_RELEASE);
    pthread_t th;
    if (pthread_create(&th, NULL, p11_off_thread, NULL) == 0) {
        (void)pthread_detach(th);
    }
}

unsigned long _ZN19EventHandlerWrapper9WaitEventEj(void *self, unsigned int a1)
{
    static unsigned long (*real_fn)(void *, unsigned int) = NULL;
    unsigned long (*fn)(void *, unsigned int) = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (unsigned long (*)(void *, unsigned int))dlsym(RTLD_NEXT, "_ZN19EventHandlerWrapper9WaitEventEj");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    if (__atomic_load_n(&g_p11_on, __ATOMIC_ACQUIRE) != 0u) {
        uint32_t c = __atomic_add_fetch(&g_p11_logged, 1u, __ATOMIC_RELAXED);
        if (c <= 80u) {
            zvp_logf("prerec P11 wait enter #%u this=%p arg=0x%x", (unsigned)c, self, (unsigned)a1);
        }
    }
    unsigned long rc = fn ? fn(self, a1) : 0ul;
    if (__atomic_load_n(&g_p11_on, __ATOMIC_ACQUIRE) != 0u) {
        uint32_t c = __atomic_add_fetch(&g_p11_logged, 1u, __ATOMIC_RELAXED);
        if (c <= 80u) {
            zvp_logf("prerec P11 wait ret #%u this=%p rc=0x%x", (unsigned)c, self, (unsigned)rc);
        }
    }
    return rc;
}

unsigned long _ZN3MWF13EventReceiver9RecvEventEPNS_6ObjMsgE(void *self, void *msg)
{
    static unsigned long (*real_fn)(void *, void *) = NULL;
    unsigned long (*fn)(void *, void *) = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (unsigned long (*)(void *, void *))dlsym(RTLD_NEXT, "_ZN3MWF13EventReceiver9RecvEventEPNS_6ObjMsgE");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, msg) : 0ul;
    if (__atomic_load_n(&g_p11_on, __ATOMIC_ACQUIRE) != 0u) {
        uint32_t c = __atomic_add_fetch(&g_p11_logged, 1u, __ATOMIC_RELAXED);
        if (c <= 120u) {
            static unsigned long (*mid_fn)(const void *) = NULL;
            if (!mid_fn) {
                mid_fn = (unsigned long (*)(const void *))dlsym(RTLD_NEXT, "_ZNK3MWF6ObjMsg12GetMessageIdEv");
            }
            unsigned long mid = (msg && mid_fn) ? mid_fn(msg) : 0ul;
            zvp_logf("prerec P11 recv #%u this=%p msg=%p rc=0x%x id=0x%x",
                     (unsigned)c, self, msg, (unsigned)rc, (unsigned)mid);
        }
    }
    return rc;
}

/* v60 P13: EnterRec #1 返回后 15 秒内每 50ms 采样 FeaCore 关键字段并仅在变化时记录,
 * 对比 bCacheRec=0/1 两条路径下 FeaCore 内部进展:
 *   +0x2cc 状态 (1=INIT,2=IDLE,3=MREC_STBY,4=MREC_RUN)
 *   +0x248 最近错误码
 *   +0x1634 录制会话对象 (0x549bd8 内创建/写入, EnterRec 前为 NULL)
 *   +0x2d0 事件/标志位 (0x52cf70 置/清) */
static volatile uint32_t g_p13_on;

static void *p13_sampler_thread(void *arg)
{
    uint32_t fea = (uint32_t)(uintptr_t)arg;
    if (fea == 0u) {
        return NULL;
    }
    const volatile uint8_t *fb = (const volatile uint8_t *)(uintptr_t)fea;
    uint32_t last_st = 0xFFFFFFFFu, last_err = 0xFFFFFFFFu, last_sess = 0xFFFFFFFFu, last_fl = 0xFFFFFFFFu;
    for (int i = 0; i < 300; ++i) {
        if (__atomic_load_n(&g_p13_on, __ATOMIC_ACQUIRE) == 0u) {
            break;
        }
        uint32_t st = *(const volatile uint32_t *)(fb + 0x2ccu);
        uint32_t er = *(const volatile uint32_t *)(fb + 0x248u);
        uint32_t se = *(const volatile uint32_t *)(fb + 0x1634u);
        uint32_t fl = *(const volatile uint32_t *)(fb + 0x2d0u);
        if (i == 0 || st != last_st || er != last_err || se != last_sess || fl != last_fl) {
            zvp_logf("prerec P13 smp #%d st=%u err=%u sess=%p fl=%08x",
                     i, (unsigned)st, (unsigned)er, (void *)(uintptr_t)se, (unsigned)fl);
            last_st = st; last_err = er; last_sess = se; last_fl = fl;
        }
        usleep(50 * 1000);
    }
    return NULL;
}

static void zvp_p13_start(void *self)
{
    uint32_t fea = zvp_p9_fea_ptr(self);
    if (fea == 0u) {
        return;
    }
    __atomic_store_n(&g_p13_on, 1u, __ATOMIC_RELEASE);
    pthread_t th;
    if (pthread_create(&th, NULL, p13_sampler_thread, (void *)(uintptr_t)fea) == 0) {
        (void)pthread_detach(th);
    }
}

/* v61 P14: bCacheRec=1 时 FeaCore::EnterRec 返回 0 但状态停在 IDLE(2), 缺 "2->3 + 向父层发
 * 0x4000000c 完成通知" 这一步。正常流程由 FeaCore 消息处理器 (vtable[11] 分派 group=0x10,
 * code=0x00 -> 0x547C1A) 清 flag 0xf0000 后调 0x547A88 完成: 0x547A88 在 fl==0 时检查条目
 * 有效性, 若 state==2 且 mode∈{1,4,5} -> 0x52CE98(fea,3) -> vtable[7](fea, 0x4000000c,
 * fea+0x248, 0x80)。bCacheRec=1 实测 ~200ms 后 fl=0xf0000 被置起且状态不动 (说明异步分支走了
 * 预录/录制定时器路径)。本探针在 EnterRec 返回约 600ms 后由辅助线程补齐该步:
 *   1) 清 FeaCore 标志 0xf0000 (0x52CF70(fea,0xf0000,0));
 *   2) 调用 0x547A88(fea) 走原生状态更新;
 *   3) 若仍未到 3, 直接 0x52CE98(fea,3) 并经 vtable[7] 补发完成通知。
 * 仅在 st==2 时动作; 仅在 /log/zvp_bcr1 标记生效 (bcr_patch=1) 时启动。 */
static uintptr_t zvp_libmpr_base(void)
{
    static uintptr_t cached = 0;
    uintptr_t b = __atomic_load_n(&cached, __ATOMIC_ACQUIRE);
    if (b != 0u) {
        return b;
    }
    void *fn = dlsym(RTLD_NEXT, "_ZN5MprIf8EnterRecEPNS_13EnterRecParamEmm");
    if (fn) {
        uintptr_t cand = ((uintptr_t)fn & ~(uintptr_t)1u) - 0x8ac55cu;
        if ((cand & 0xfffu) == 0u && cand > 0x10000u) {
            __atomic_store_n(&cached, cand, __ATOMIC_RELEASE);
            return cand;
        }
    }
    FILE *f = fopen("/proc/self/maps", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (strstr(line, "libmpr.so")) {
                unsigned long start = 0ul, off = 0ul;
                const char *q = line;
                int ok = 0;
                while (*q) {
                    char c = *q;
                    int v;
                    if (c >= '0' && c <= '9') v = c - '0';
                    else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
                    else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
                    else break;
                    start = (start << 4) | (unsigned long)v;
                    ok = 1;
                    ++q;
                }
                if (!ok || *q != '-') continue;
                ++q;
                while (*q && *q != ' ') ++q;      /* skip end addr */
                while (*q == ' ') ++q;
                while (*q && *q != ' ') ++q;      /* skip perms */
                while (*q == ' ') ++q;
                ok = 0;
                while (*q) {
                    char c = *q;
                    int v;
                    if (c >= '0' && c <= '9') v = c - '0';
                    else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
                    else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
                    else break;
                    off = (off << 4) | (unsigned long)v;
                    ok = 1;
                    ++q;
                }
                if (ok && start > off) {
                    uintptr_t cand = (uintptr_t)(start - off);
                    if ((cand & 0xfffu) == 0u) {
                        __atomic_store_n(&cached, cand, __ATOMIC_RELEASE);
                        break;
                    }
                }
            }
        }
        fclose(f);
    }
    return __atomic_load_n(&cached, __ATOMIC_ACQUIRE);
}

static void *p14_fix_thread(void *arg)
{
    uint32_t fea = (uint32_t)(uintptr_t)arg;
    if (fea == 0u) {
        return NULL;
    }
    usleep(600 * 1000);
    volatile uint32_t *stp = (volatile uint32_t *)(uintptr_t)(fea + 0x2ccu);
    volatile uint32_t *flp = (volatile uint32_t *)(uintptr_t)(fea + 0x2d0u);
    volatile uint32_t *erp = (volatile uint32_t *)(uintptr_t)(fea + 0x248u);
    uint32_t st = *stp, fl = *flp, er = *erp;
    zvp_logf("prerec P14 pre st=%u err=%u fl=%08x", (unsigned)st, (unsigned)er, (unsigned)fl);
    if (st != 2u) {
        zvp_logf("prerec P14 skip st=%u", (unsigned)st);
        return NULL;
    }
    uintptr_t base = zvp_libmpr_base();
    zvp_logf("prerec P14 base=%p", (void *)base);
    if (base == 0u) {
        return NULL;
    }
    void (*cf70)(void *, uint32_t, uint32_t) =
        (void (*)(void *, uint32_t, uint32_t))(uintptr_t)(base + 0x52cf70u + 1u);
    void (*f7a88)(void *) = (void (*)(void *))(uintptr_t)(base + 0x547a88u + 1u);
    void (*ce98)(void *, uint32_t) = (void (*)(void *, uint32_t))(uintptr_t)(base + 0x52ce98u + 1u);
    if (fl != 0u) {
        cf70((void *)(uintptr_t)fea, 0xf0000u, 0u);
        zvp_logf("prerec P14 fl_clear before=%08x after=%08x", (unsigned)fl, (unsigned)*flp);
    }
    f7a88((void *)(uintptr_t)fea);
    st = *stp;
    zvp_logf("prerec P14 after_547a88 st=%u err=%u fl=%08x", (unsigned)st, (unsigned)*erp, (unsigned)*flp);
    if (st != 3u) {
        ce98((void *)(uintptr_t)fea, 3u);
        uint32_t vt = *(volatile uint32_t *)(uintptr_t)fea;
        uint32_t notify = (vt != 0u && (vt & 1u) == 0u)
                              ? *(volatile uint32_t *)(uintptr_t)(vt + 0x1cu)
                              : 0u;
        zvp_logf("prerec P14 force st=%u vt=%08x notify=%08x", (unsigned)*stp, (unsigned)vt, (unsigned)notify);
        if (notify != 0u) {
            void (*nf)(void *, uint32_t, void *, uint32_t) =
                (void (*)(void *, uint32_t, void *, uint32_t))(uintptr_t)notify;
            nf((void *)(uintptr_t)fea, 0x4000000cu, (void *)(uintptr_t)(fea + 0x248u), 0x80u);
        }
        zvp_logf("prerec P14 notify_done st=%u err=%u fl=%08x", (unsigned)*stp, (unsigned)*erp, (unsigned)*flp);
    }
    return NULL;
}

static void zvp_p14_start(void *self)
{
    uint32_t fea = zvp_p9_fea_ptr(self);
    if (fea == 0u) {
        return;
    }
    pthread_t th;
    if (pthread_create(&th, NULL, p14_fix_thread, (void *)(uintptr_t)fea) == 0) {
        (void)pthread_detach(th);
    }
}

/* v62 P15: libObj DefObjMovieRecorder+0x1dc (SimultMovRecFSRecordingFlg) 在 bCacheRec=1 流程
 * 中被消息处理器 0x97245C 置 1: 0x9724FA GetParam(msg, 0xb002, type=7=ParamStd<int>) ->
 * 非 NULL 则 GetValue -> 0x972510 str [r4+0x1dc]=value。之后 ProcRecStart 在 0x96F590
 * 读到 ==1, beq 0x96F684 跳过 0x96F5A6 bl MprIf::RecStart, 导致无片段产出、UI 卡住。
 * 静态确认 libObj 中 0x96xx-0x97xx 范围仅 0x972510/0x97252A 两处写该字段 (另 0x96021E 初始化写 0)。
 * 本 interposer 拦截 libObj 导入的 MWF::ObjMsg::GetParam (PLT 0x10b630): 仅当调用点返回
 * 地址 == libObj 基址+0x972504 (0x972500 blx 之后) 且 id==0xb002 && type==7 时返回 NULL,
 * 使 0x972504 cbz 走 0x97252A -> [r4+0x1dc]=0, 恢复 ProcRecStart 正常调用 RecStart。 */
static volatile uint32_t g_p15_logged;

static uintptr_t zvp_libobj_base(void)
{
    static uintptr_t cached = 0;
    uintptr_t b = __atomic_load_n(&cached, __ATOMIC_ACQUIRE);
    if (b != 0u) {
        return b;
    }
    void *fn = dlsym(RTLD_NEXT, "_ZN19EventHandlerWrapper9WaitEventEj");
    if (fn) {
        uintptr_t cand = ((uintptr_t)fn & ~(uintptr_t)1u) - 0x93ca74u;
        if ((cand & 0xfffu) == 0u && cand > 0x10000u) {
            __atomic_store_n(&cached, cand, __ATOMIC_RELEASE);
            return cand;
        }
    }
    FILE *f = fopen("/proc/self/maps", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (strstr(line, "libObj.so")) {
                unsigned long start = 0ul, off = 0ul;
                const char *q = line;
                int ok = 0;
                while (*q) {
                    char c = *q;
                    int v;
                    if (c >= '0' && c <= '9') v = c - '0';
                    else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
                    else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
                    else break;
                    start = (start << 4) | (unsigned long)v;
                    ok = 1;
                    ++q;
                }
                if (!ok || *q != '-') continue;
                ++q;
                while (*q && *q != ' ') ++q;      /* skip end addr */
                while (*q == ' ') ++q;
                while (*q && *q != ' ') ++q;      /* skip perms */
                while (*q == ' ') ++q;
                ok = 0;
                while (*q) {
                    char c = *q;
                    int v;
                    if (c >= '0' && c <= '9') v = c - '0';
                    else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
                    else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
                    else break;
                    off = (off << 4) | (unsigned long)v;
                    ok = 1;
                    ++q;
                }
                if (ok && start > off) {
                    uintptr_t cand = (uintptr_t)(start - off);
                    if ((cand & 0xfffu) == 0u) {
                        __atomic_store_n(&cached, cand, __ATOMIC_RELEASE);
                        break;
                    }
                }
            }
        }
        fclose(f);
    }
    return __atomic_load_n(&cached, __ATOMIC_ACQUIRE);
}

void *_ZNK3MWF6ObjMsg8GetParamEjNS_5Param4TypeE(const void *self, unsigned int id, unsigned int type)
{
    static void *(*real_fn)(const void *, unsigned int, unsigned int) = NULL;
    void *(*fn)(const void *, unsigned int, unsigned int) =
        __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (void *(*)(const void *, unsigned int, unsigned int))dlsym(
            RTLD_NEXT, "_ZNK3MWF6ObjMsg8GetParamEjNS_5Param4TypeE");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    if (id == 0xb002u && type == 7u) {
        uintptr_t ra = (uintptr_t)__builtin_return_address(0) & ~(uintptr_t)1u;
        uintptr_t base = zvp_libobj_base();
        if (base != 0u && ra == base + 0x972504u) {
            uint32_t c = __atomic_add_fetch(&g_p15_logged, 1u, __ATOMIC_RELAXED);
            if (c <= 60u) {
                zvp_logf("prerec P15 suppress GetParam #%u id=0xb002 ra=%p self=%p base=%p",
                         (unsigned)c, (void *)ra, self, (void *)base);
            }
            return NULL;
        }
    }
    return fn ? fn(self, id, type) : NULL;
}

/* v56: libObj 导入符号 _ZNK3MWF6ObjMsg12GetMessageIdEv (SHN_UNDEF), 只读转记返回值。 */
unsigned long _ZNK3MWF6ObjMsg12GetMessageIdEv(const void *self)
{
    static unsigned long (*real_fn)(const void *) = NULL;
    unsigned long (*fn)(const void *) = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (unsigned long (*)(const void *))dlsym(RTLD_NEXT, "_ZNK3MWF6ObjMsg12GetMessageIdEv");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self) : 0ul;
    if (__atomic_load_n(&g_p10_on, __ATOMIC_ACQUIRE) != 0u) {
        uint32_t c = __atomic_add_fetch(&g_p10_logged, 1u, __ATOMIC_RELAXED);
        if (c <= 400u) {
            zvp_logf("prerec P10 msg #%u id=0x%x", (unsigned)c, (unsigned)rc);
        }
    }
    return rc;
}

/* v54: 撤掉 bCacheRec 置位 (v51/v52/v53 实测: 置位后 EnterRec 虽返回 0, 但 FeaCore 不再回发
 * 完成事件, libObj DefObjMovieRecorder::ProcEnterRec 阻塞在 EventHandlerWrapper::WaitEvent
 * (libObj 0x95BDEE), 录像状态机卡死 -> 按下录制后 UI 消失只剩红色指示、无文件产出)。
 * 本版改为纯只读观察: 只记录 b30/b31 与 rc。
 * v55: 追加 P9 —— 记录 EnterRec 前 FeaCore 状态位 [core+0x2cc] 与 self+4 标志, 并在首次
 *      EnterRec 前探测一次 MprIf::SetCacheRecParam(id=0..3,val=1) 的返回码 (仅当状态
 *      允许才会写入槽标志, 否则直接返回 0xA/5 无副作用)。 */
unsigned long _ZN5MprIf8EnterRecEPNS_13EnterRecParamEmm(void *self, const uint32_t *param, unsigned long a2, unsigned long a3)
{
    static fn_mprif_enterrec_t real_fn = NULL;
    fn_mprif_enterrec_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_mprif_enterrec_t)dlsym(RTLD_NEXT, "_ZN5MprIf8EnterRecEPNS_13EnterRecParamEmm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    void *ra = __builtin_return_address(0);
    uint32_t n = __atomic_add_fetch(&g_enterrec_calls, 1u, __ATOMIC_RELAXED);
    const uint32_t *p = (param && ((uintptr_t)param & 3u) == 0u) ? param : NULL;
    uint8_t *pb = (uint8_t *)param;
    uint32_t b30 = 0u, b31 = 0u;
    if (pb) {
        b30 = pb[ZVP_ENTER_PARAM_OFF_CONT];
        b31 = pb[ZVP_ENTER_PARAM_OFF_CACHEREC];
    }
    if (n <= 4u || (n & 31u) == 0u) {
        zvp_logf("prerec P7 EnterRec #%u self=%p param=%p a2=%u a3=%u ra=%p b30=%u b31=%u",
                 (unsigned)n, self, (const void *)param, (unsigned)a2, (unsigned)a3,
                 ra, (unsigned)b30, (unsigned)b31);
        zvp_logf("prerec P9 EnterRec #%u feaif=%p fea=%p st=%u f4=%u",
                 (unsigned)n, (void *)(uintptr_t)zvp_p9_core_ptr(self),
                 (void *)(uintptr_t)zvp_p9_fea_ptr(self),
                 (unsigned)zvp_p9_core_state(self),
                 (unsigned)(self ? ((const uint8_t *)self)[4] : 0u));
        for (uint32_t i = 0u; i < 16u; i += 4u) {
            zvp_logf("prerec P7 EnterRec p[%u..%u]=%08x %08x %08x %08x",
                     (unsigned)i, (unsigned)(i + 3u),
                     p ? (unsigned)p[i] : 0u, p ? (unsigned)p[i + 1u] : 0u,
                     p ? (unsigned)p[i + 2u] : 0u, p ? (unsigned)p[i + 3u] : 0u);
        }
    }
    if (n == 1u && self) {
        /* v60: 只读快照 (v59 中 SetMovieRecMode 预置在 sess==NULL 时导致相机重启, 已撤掉) */
        uint32_t st0 = zvp_p9_core_state(self);
        uint32_t fea = zvp_p9_fea_ptr(self);
        uint32_t sess = fea ? *(const volatile uint32_t *)((const uint8_t *)(uintptr_t)fea + 0x1634u) : 0u;
        uint32_t errv = fea ? *(const volatile uint32_t *)((const uint8_t *)(uintptr_t)fea + 0x248u) : 0u;
        zvp_logf("prerec P12 pre st=%u sess=%p err=%u", (unsigned)st0, (void *)(uintptr_t)sess, (unsigned)errv);
    }
    uint32_t bcr_patch = 0u;
    uint32_t bcr_entries = 0u;
    uint8_t bcr_saved[4] = { 0u, 0u, 0u, 0u };
    if (n == 1u && pb) {
        int mfd = open("/log/zvp_bcr1", O_RDONLY);
        if (mfd >= 0) {
            close(mfd);
            bcr_entries = (a2 > 0u && a2 <= 4u) ? (uint32_t)a2 : 1u;
            for (uint32_t i = 0u; i < bcr_entries; ++i) {
                uint32_t off = i * ZVP_ENTER_PARAM_ENTRY_SZ + ZVP_ENTER_PARAM_OFF_CACHEREC;
                bcr_saved[i] = pb[off];
                pb[off] = 1u;
            }
            bcr_patch = 1u;
            zvp_logf("prerec P7 EnterRec #1 bcr_patch=1 entries=%u", (unsigned)bcr_entries);
        }
    }
    unsigned long rc = fn ? fn(self, param, a2, a3) : 1ul;
    if (rc == 0ul) {
        __atomic_store_n(&s_movie_recording, 1, __ATOMIC_RELEASE);
    }
    if (bcr_patch) {
        for (uint32_t i = 0u; i < bcr_entries; ++i) {
            uint32_t off = i * ZVP_ENTER_PARAM_ENTRY_SZ + ZVP_ENTER_PARAM_OFF_CACHEREC;
            pb[off] = bcr_saved[i];
        }
        zvp_logf("prerec P7 EnterRec #1 bcr_restored=1 rc=%u", (unsigned)rc);
    }
    if (n <= 4u || (n & 31u) == 0u) {
        zvp_logf("prerec P7 EnterRec #%u rc=%u st_after=%u",
                 (unsigned)n, (unsigned)rc, (unsigned)zvp_p9_core_state(self));
    }
    zvp_p6_on_enterrec();
    if (n == 1u) {
        zvp_p10_start();
        zvp_p11_start();
        zvp_p13_start(self);
        if (bcr_patch) {
            zvp_p14_start(self);
        }
    }
    return rc;
}

unsigned long _ZN5MprIf8RecStartEPNS_14RecTargetParamEm(void *self, const uint32_t *param, unsigned long a2)
{
    static fn_mprif_recstart_t real_fn = NULL;
    fn_mprif_recstart_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_mprif_recstart_t)dlsym(RTLD_NEXT, "_ZN5MprIf8RecStartEPNS_14RecTargetParamEm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, param, a2) : 1ul;
    uint32_t n = __atomic_add_fetch(&g_recstart_calls, 1u, __ATOMIC_RELAXED);
    if (n <= 4u || (n & 31u) == 0u) {
        const uint32_t *p = (param && ((uintptr_t)param & 3u) == 0u) ? param : NULL;
        zvp_logf("prerec P4 RecStart #%u self=%p param=%p a2=%u rc=%u st=%u p0..7=%08x %08x %08x %08x %08x %08x %08x %08x",
                 (unsigned)n, self, (const void *)param, (unsigned)a2, (unsigned)rc,
                 (unsigned)zvp_p9_core_state(self),
                 p ? (unsigned)p[0] : 0u, p ? (unsigned)p[1] : 0u,
                 p ? (unsigned)p[2] : 0u, p ? (unsigned)p[3] : 0u,
                 p ? (unsigned)p[4] : 0u, p ? (unsigned)p[5] : 0u,
                 p ? (unsigned)p[6] : 0u, p ? (unsigned)p[7] : 0u);
    }
    return rc;
}

/* ============================================================================
 * P6 (v52): bCacheRec=1 后的真实调用路径观测
 * v51 实测: EnterRec 返回 0 后 PreRecStart/SetRecLoopRecMode/RecStart/PostRecStop
 * 均未被 libObj 调用。本版补充录制生命周期相关 MprIf 方法钩子 + EnterRec 调用者 RA
 * + 停止后自动扫描 M4ROOT/CLIP 新增片段, 判定是否进入另一条 CacheRec 管线。
 * ========================================================================== */
#include "hal/zvp_hal.h"
#include "zvp_video_meta.h"
#include <pthread.h>
#include <unistd.h>

#if ZVP_FEAT_VIDEO_META
static zvp_clip_baseline_t g_p6_base;
static volatile uint32_t g_p6_base_ready;
static volatile uint32_t g_p6_thread_busy;

static void *p6_clip_thread(void *arg)
{
    (void)arg;
    if (__atomic_load_n(&g_p6_base_ready, __ATOMIC_ACQUIRE) == 0u) {
        uint32_t total = 0u;
        int brc = zvp_hal_scan_m4root_clips(&g_p6_base, NULL, 0u, NULL, 0u, &total);
        zvp_logf("prerec P6 clip baseline rc=%d total=%u", brc, (unsigned)total);
        __atomic_store_n(&g_p6_base_ready, 1u, __ATOMIC_RELEASE);
    }
    for (int i = 0; i < 10; ++i) {
        usleep(1500 * 1000);
        char stem[64];
        char dir[64];
        stem[0] = '\0';
        dir[0] = '\0';
        int rc = zvp_hal_scan_m4root_clips(&g_p6_base, stem, sizeof(stem), dir, sizeof(dir), NULL);
        if (rc == 0 && stem[0] != '\0') {
            zvp_logf("prerec P6 clip new stem=%s dir=%s", stem, dir);
            zvp_hal_m4root_baseline_mark(&g_p6_base, stem);
            break;
        }
    }
    __atomic_store_n(&g_p6_thread_busy, 0u, __ATOMIC_RELEASE);
    return NULL;
}

void zvp_p6_on_enterrec(void)
{
    if (__atomic_exchange_n(&g_p6_thread_busy, 1u, __ATOMIC_ACQ_REL) != 0u) {
        return;
    }
    pthread_t th;
    if (pthread_create(&th, NULL, p6_clip_thread, NULL) != 0) {
        __atomic_store_n(&g_p6_thread_busy, 0u, __ATOMIC_RELEASE);
        zvp_logf("prerec P6 clip thread create failed");
        return;
    }
    (void)pthread_detach(th);
}
#else
void zvp_p6_on_enterrec(void)
{
    /* ZVP_FEAT_VIDEO_META=OFF 时不链接 m4root 扫描 HAL（修复 Issue #168） */
}
#endif /* ZVP_FEAT_VIDEO_META */

static volatile uint32_t g_p6_other_calls;

static void p6_log_call(const char *name, void *self, const void *param,
                        unsigned long a2, unsigned long a3, unsigned long rc)
{
    if (name && (strcmp(name, "ExitRec()") == 0 || strcmp(name, "ExitRec(p)") == 0 ||
                 strcmp(name, "CancelRecStart") == 0)) {
        __atomic_store_n(&s_movie_recording, 0, __ATOMIC_RELEASE);
    }
    uint32_t n = __atomic_add_fetch(&g_p6_other_calls, 1u, __ATOMIC_RELAXED);
    if (n <= 24u || (n & 31u) == 0u) {
        zvp_logf("prerec P6 %s #%u self=%p param=%p a2=%u a3=%u rc=%u",
                 name, (unsigned)n, self, param, (unsigned)a2, (unsigned)a3, (unsigned)rc);
    }
}

typedef unsigned long (*fn_p6_1_t)(void *self);
typedef unsigned long (*fn_p6_2_t)(void *self, unsigned long a2);
typedef unsigned long (*fn_p6_3_t)(void *self, const void *param, unsigned long a2);
typedef unsigned long (*fn_p6_4_t)(void *self, const void *param, unsigned long a2, unsigned long a3);

#define ZVP_P6_HOOK_1(sym, disp) \
unsigned long sym(void *self) { \
    static fn_p6_1_t real_fn = NULL; \
    fn_p6_1_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE); \
    if (!fn) { fn = (fn_p6_1_t)dlsym(RTLD_NEXT, #sym); if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE); } \
    unsigned long rc = fn ? fn(self) : 1ul; \
    p6_log_call(disp, self, NULL, 0ul, 0ul, rc); \
    return rc; \
}

#define ZVP_P6_HOOK_2(sym, disp) \
unsigned long sym(void *self, unsigned long a2) { \
    static fn_p6_2_t real_fn = NULL; \
    fn_p6_2_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE); \
    if (!fn) { fn = (fn_p6_2_t)dlsym(RTLD_NEXT, #sym); if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE); } \
    unsigned long rc = fn ? fn(self, a2) : 1ul; \
    p6_log_call(disp, self, NULL, a2, 0ul, rc); \
    return rc; \
}

#define ZVP_P6_HOOK_3(sym, disp) \
unsigned long sym(void *self, const void *param, unsigned long a2) { \
    static fn_p6_3_t real_fn = NULL; \
    fn_p6_3_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE); \
    if (!fn) { fn = (fn_p6_3_t)dlsym(RTLD_NEXT, #sym); if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE); } \
    unsigned long rc = fn ? fn(self, param, a2) : 1ul; \
    p6_log_call(disp, self, param, a2, 0ul, rc); \
    return rc; \
}

#define ZVP_P6_HOOK_4(sym, disp) \
unsigned long sym(void *self, const void *param, unsigned long a2, unsigned long a3) { \
    static fn_p6_4_t real_fn = NULL; \
    fn_p6_4_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE); \
    if (!fn) { fn = (fn_p6_4_t)dlsym(RTLD_NEXT, #sym); if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE); } \
    unsigned long rc = fn ? fn(self, param, a2, a3) : 1ul; \
    p6_log_call(disp, self, param, a2, a3, rc); \
    return rc; \
}

ZVP_P6_HOOK_1(_ZN5MprIf7ExitRecEv, "ExitRec()")
ZVP_P6_HOOK_3(_ZN5MprIf7ExitRecEPNS_12ExitRecParamEm, "ExitRec(p)")
ZVP_P6_HOOK_1(_ZN5MprIf14CancelRecStartEv, "CancelRecStart")
ZVP_P6_HOOK_2(_ZN5MprIf15GetRecordedTimeEm, "GetRecordedTime")
ZVP_P6_HOOK_3(_ZN5MprIf20SetRecLoopRecRestartEPNS_19LoopRecRestartParamEm, "SetRecLoopRecRestart")
ZVP_P6_HOOK_3(_ZN5MprIf20SetRecAutoDivideTimeEPNS_19AutoDivideTimeParamEm, "SetRecAutoDivideTime")
ZVP_P6_HOOK_3(_ZN5MprIf24SetRecLoopFragmentNumberEPNS_23LoopFragmentNumberParamEm, "SetRecLoopFragmentNumber")
ZVP_P6_HOOK_2(_ZN5MprIf7RecStopEPNS_14RecTargetParamE, "RecStop(p)")
ZVP_P6_HOOK_4(_ZN5MprIf7RecStopEPNS_14RecTargetParamEmb, "RecStop(p,b,b)")

/* ============================================================================
 * P8 (v54): libObj 侧录像模式切换观测
 * 静态结论: libObj (DefObjMovieRecorder) 导入 MprIf::SetMovieRecMode/ ClearMovieRecMode,
 * 在"提交录像设置"流程 (libObj 0x96A926) 里按槽位逐个调用, mode 来自设置数组;
 * 而 libObj 构建 EnterRecParam 时 bCacheRec([entry+0x31]) = (设置结构+0x84 == 1),
 * 且 libObj 从未导入 MprIf::SetCacheRecParam。故 cache rec 很可能需要先由
 * SetMovieRecMode(某个 mode) 把 FeaCore 状态切到缓存录制档位。
 * 本版仅记录正常录像时传入的 mode 值与返回码, 不做任何修改。
 * ========================================================================== */
static volatile uint32_t g_movrecmode_calls;

unsigned long _ZN5MprIf15SetMovieRecModeEm(void *self, unsigned long a2)
{
    static fn_p6_2_t real_fn = NULL;
    fn_p6_2_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_p6_2_t)dlsym(RTLD_NEXT, "_ZN5MprIf15SetMovieRecModeEm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, a2) : 1ul;
    uint32_t n = __atomic_add_fetch(&g_movrecmode_calls, 1u, __ATOMIC_RELAXED);
    if (n <= 24u || (n & 31u) == 0u) {
        zvp_logf("prerec P8 SetMovieRecMode #%u self=%p mode=%u rc=%u st=%u",
                 (unsigned)n, self, (unsigned)a2, (unsigned)rc,
                 (unsigned)zvp_p9_core_state(self));
    }
    return rc;
}

unsigned long _ZN5MprIf17ClearMovieRecModeEm(void *self, unsigned long a2)
{
    static fn_p6_2_t real_fn = NULL;
    fn_p6_2_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (fn_p6_2_t)dlsym(RTLD_NEXT, "_ZN5MprIf17ClearMovieRecModeEm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, a2) : 1ul;
    uint32_t n = __atomic_add_fetch(&g_movrecmode_calls, 1u, __ATOMIC_RELAXED);
    if (n <= 24u || (n & 31u) == 0u) {
        zvp_logf("prerec P8 ClearMovieRecMode #%u self=%p mode=%u rc=%u st=%u",
                 (unsigned)n, self, (unsigned)a2, (unsigned)rc,
                 (unsigned)zvp_p9_core_state(self));
    }
    return rc;
}
#endif /* ZVP_ENABLE_PREREC_PROBE */

#if !(defined(ZVP_ENABLE_PREREC_PROBE) && ZVP_ENABLE_PREREC_PROBE)
/* PREREC_PROBE 关闭时的最小录像生命周期钩子：仅记录进入/退出录像状态并原样转发，
 * 不做任何参数改写或日志输出（EnterRec 成功返回 0 才算真正开始录制）。 */
typedef unsigned long (*zvp_rec_enter_fn)(void *self, const void *param, unsigned long a2, unsigned long a3);
typedef unsigned long (*zvp_rec_exitp_fn)(void *self, const void *param, unsigned long a2);
typedef unsigned long (*zvp_rec_simple_fn)(void *self);

unsigned long _ZN5MprIf8EnterRecEPNS_13EnterRecParamEmm(void *self, const uint32_t *param,
                                                        unsigned long a2, unsigned long a3)
{
    static zvp_rec_enter_fn real_fn = NULL;
    zvp_rec_enter_fn fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (zvp_rec_enter_fn)dlsym(RTLD_NEXT, "_ZN5MprIf8EnterRecEPNS_13EnterRecParamEmm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, param, a2, a3) : 1ul;
    if (rc == 0ul) {
        __atomic_store_n(&s_movie_recording, 1, __ATOMIC_RELEASE);
    }
    return rc;
}

unsigned long _ZN5MprIf7ExitRecEv(void *self)
{
    static zvp_rec_simple_fn real_fn = NULL;
    zvp_rec_simple_fn fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (zvp_rec_simple_fn)dlsym(RTLD_NEXT, "_ZN5MprIf7ExitRecEv");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self) : 1ul;
    __atomic_store_n(&s_movie_recording, 0, __ATOMIC_RELEASE);
    return rc;
}

unsigned long _ZN5MprIf7ExitRecEPNS_12ExitRecParamEm(void *self, const void *param, unsigned long a2)
{
    static zvp_rec_exitp_fn real_fn = NULL;
    zvp_rec_exitp_fn fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (zvp_rec_exitp_fn)dlsym(RTLD_NEXT, "_ZN5MprIf7ExitRecEPNS_12ExitRecParamEm");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self, param, a2) : 1ul;
    __atomic_store_n(&s_movie_recording, 0, __ATOMIC_RELEASE);
    return rc;
}

unsigned long _ZN5MprIf14CancelRecStartEv(void *self)
{
    static zvp_rec_simple_fn real_fn = NULL;
    zvp_rec_simple_fn fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (zvp_rec_simple_fn)dlsym(RTLD_NEXT, "_ZN5MprIf14CancelRecStartEv");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    unsigned long rc = fn ? fn(self) : 1ul;
    __atomic_store_n(&s_movie_recording, 0, __ATOMIC_RELEASE);
    return rc;
}
#endif /* !ZVP_ENABLE_PREREC_PROBE */
