#define _GNU_SOURCE
#include "zvp_runtime.h"
#include "hal/zvp_hal.h"
#if ZVP_FEAT_LUT
#include "zvp_color_blob.h"
#include "zvp_zplook_builtins.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <unistd.h>

/* ============================================================================
 * 通用平台适配层
 * ========================================================================== */

int zvp_bridge_init_platform(zvp_wifi5g_platform_ops_t *out_wifi_ops,
                             zvp_gate_ops_t *out_gate_ops)
{
    if (out_wifi_ops) {
        out_wifi_ops->find_module_base = zvp_hal_find_module_base;
        out_wifi_ops->read_mem         = zvp_hal_read_mem;
        out_wifi_ops->write_mem        = zvp_hal_write_mem;
        out_wifi_ops->backup_read      = zvp_hal_backup_read;
        out_wifi_ops->backup_write     = zvp_hal_backup_write;
    }
    if (out_gate_ops) {
        out_gate_ops->get_mount_drives = zvp_hal_get_mount_drives;
        out_gate_ops->file_exists      = zvp_hal_file_exists;
        out_gate_ops->sleep_ms         = zvp_hal_sleep_ms;
    }
    return 0;
}

#if ZVP_FEAT_CRAW
int zvp_bridge_init_craw_ops(zvp_craw_platform_ops_t *out_craw_ops)
{
    if (!out_craw_ops) {
        return -1;
    }
    memset(out_craw_ops, 0, sizeof(*out_craw_ops));
    out_craw_ops->phys_read              = zvp_hal_phys_read;
    out_craw_ops->phys_write             = zvp_hal_phys_write;
    out_craw_ops->dmm_alloc              = zvp_hal_dmm_alloc;
    out_craw_ops->dmm_free               = zvp_hal_dmm_free;
    out_craw_ops->fsys_open_direct       = zvp_hal_fsys_open_direct;
    out_craw_ops->fsys_write_direct      = zvp_hal_fsys_write_direct;
    out_craw_ops->fsys_close             = zvp_hal_fsys_close;
    out_craw_ops->fsys_seek              = zvp_hal_fsys_seek;
    out_craw_ops->fsys_write_file_direct = zvp_hal_fsys_write_file_direct;
    out_craw_ops->fsys_get_free_mb       = zvp_hal_fsys_get_free_mb;
    out_craw_ops->mono_ms                = zvp_monotonic_ms;
    out_craw_ops->log_msg                = zvp_hal_log_msg;
    return 0;
}
#endif

/* ============================================================================
 * 原厂 WB 状态读取桥接（FW 2.03 / viewUnified2.so）
 *
 * WrapperWhiteBalance::getWhiteBalanceDecimalVal(
 *     ViewBaseProduct* product,
 *     WRAPPER_WHITE_BALANCE* out_mode,
 *     int* out_kelvin,
 *     int* out_shift0,
 *     int* out_shift1,
 *     WRAPPER_WHITE_BALANCE default_mode)
 *
 * default_mode 必须为 0，否则原厂路径直接回落到传入的默认值而不读当前状态。
 * 函数首段签名 + dlsym 地址双重锚定，固件偏移不符时不调用。
 * ========================================================================== */
#if !defined(ZVP_HOST_TEST)
#define ZVP_WB_CTOR_OFF   0x005D59C4u
#define ZVP_WB_DTOR_OFF   0x005D598Cu
#define ZVP_WB_GET_OFF    0x005D7B8Cu

static const uint8_t k_wb_ctor_sig[28] = {
    0xb0u, 0xb5u, 0x00u, 0xafu, 0x05u, 0x4cu, 0x05u, 0x46u,
    0xb6u, 0xf7u, 0x16u, 0xe2u, 0x04u, 0x4bu, 0x7cu, 0x44u,
    0x28u, 0x46u, 0xe3u, 0x58u, 0x08u, 0x33u, 0x2bu, 0x60u,
    0xb0u, 0xbdu, 0x00u, 0xbfu,
};
static const uint8_t k_wb_dtor_sig[28] = {
    0x98u, 0xb5u, 0x04u, 0x46u, 0x05u, 0x4bu, 0x00u, 0xafu,
    0x05u, 0x4au, 0x7bu, 0x44u, 0x9bu, 0x58u, 0x08u, 0x33u,
    0x03u, 0x60u, 0xb6u, 0xf7u, 0xb6u, 0xe3u, 0x20u, 0x46u,
    0x98u, 0xbdu, 0x00u, 0xbfu,
};
static const uint8_t k_wb_get_sig[32] = {
    0x2du, 0xe9u, 0xf0u, 0x4fu, 0xadu, 0xf5u, 0x6bu, 0x7du,
    0x00u, 0xafu, 0x98u, 0x46u, 0x81u, 0x46u, 0xd7u, 0xf8u,
    0xd8u, 0x33u, 0x07u, 0xf5u, 0x67u, 0x70u, 0x14u, 0x46u,
    0xd7u, 0xf8u, 0xd0u, 0x63u, 0xd7u, 0xf8u, 0xd4u, 0x53u,
};

typedef void (*zvp_wb_ctor_t)(void *self);
typedef void (*zvp_wb_dtor_t)(void *self);
typedef int  (*zvp_wb_get_t)(void *self, void *product,
                             int *out_mode, int *out_kelvin,
                             int *out_shift0, int *out_shift1,
                             int default_mode);

static struct {
    bool          probed;
    zvp_wb_ctor_t ctor;
    zvp_wb_dtor_t dtor;
    zvp_wb_get_t  get;
} s_wb;

static void wb_resolve(void)
{
    if (s_wb.probed) {
        return;
    }
    s_wb.probed = true;

    static const char k_vu2[] = "/usr/lib/viewUnified2.so";
    uintptr_t vb = zvp_hal_find_module_base("viewUnified2.so");
    if (!vb) {
        zvp_logf("[wb] viewUnified2.so 未加载，WB 读取不可用");
        return;
    }

    void *ctor = zvp_hal_find_sym("_ZN19WrapperWhiteBalanceC1Ev", k_vu2);
    void *dtor = zvp_hal_find_sym("_ZN19WrapperWhiteBalanceD1Ev", k_vu2);
    void *get  = zvp_hal_find_sym(
        "_ZN19WrapperWhiteBalance25getWhiteBalanceDecimalValEP15ViewBaseProductPNS_21WRAPPER_WHITE_BALANCEEPiS4_S4_S2_",
        k_vu2);

    bool sym_ok = ctor == (void *)(vb + ZVP_WB_CTOR_OFF + 1u) &&
                  dtor == (void *)(vb + ZVP_WB_DTOR_OFF + 1u) &&
                  get  == (void *)(vb + ZVP_WB_GET_OFF  + 1u);
    bool sig_ok = sym_ok &&
                  memcmp((const void *)(vb + ZVP_WB_CTOR_OFF), k_wb_ctor_sig,
                         sizeof(k_wb_ctor_sig)) == 0 &&
                  memcmp((const void *)(vb + ZVP_WB_DTOR_OFF), k_wb_dtor_sig,
                         sizeof(k_wb_dtor_sig)) == 0 &&
                  memcmp((const void *)(vb + ZVP_WB_GET_OFF), k_wb_get_sig,
                         sizeof(k_wb_get_sig)) == 0;
    if (!sig_ok) {
        zvp_logf("[wb] 原厂 WB 符号锚定失败 vb=0x%08x sym=%d sig=%d",
                 (unsigned)vb, sym_ok ? 1 : 0, sig_ok ? 1 : 0);
        return;
    }

    s_wb.ctor = (zvp_wb_ctor_t)(vb + ZVP_WB_CTOR_OFF + 1u);
    s_wb.dtor = (zvp_wb_dtor_t)(vb + ZVP_WB_DTOR_OFF + 1u);
    s_wb.get  = (zvp_wb_get_t)(vb + ZVP_WB_GET_OFF  + 1u);
    zvp_logf("[wb] 原厂 WB 读取已就绪 vb=0x%08x", (unsigned)vb);
}

bool zvp_bridge_wb_read(zvp_wb_state_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    wb_resolve();
    if (!s_wb.get || !s_wb.ctor || !s_wb.dtor) {
        return false;
    }

    /* 原厂对象仅写入 vptr（4 字节），32 字节对齐栈槽足够安全。 */
    _Alignas(8) uint8_t wrapper[32];
    memset(wrapper, 0, sizeof(wrapper));
    int mode = 17;
    int kelvin = 0;
    int shift0 = 0;
    int shift1 = 0;

    s_wb.ctor(wrapper);
    int rc = s_wb.get(wrapper, NULL, &mode, &kelvin, &shift0, &shift1, 0);
    s_wb.dtor(wrapper);
    if (rc < 0) {
        static uint64_t s_last_err_ms = 0u;
        uint64_t now = zvp_monotonic_ms();
        if (s_last_err_ms == 0u || now < s_last_err_ms ||
            (now - s_last_err_ms) >= 5000u) {
            s_last_err_ms = now;
            zvp_logf("[wb] 原厂 WB 读取失败 rc=%d", rc);
        }
        return false;
    }

    out->valid    = true;
    out->mode     = mode;
    out->kelvin   = kelvin;
    out->shift_ab = shift0;  /* 真机标定：第 4 个出参 = A-B 轴 */
    out->shift_gm = shift1;  /* 真机标定：第 5 个出参 = G-M 轴 */
    return true;
}
#else
bool zvp_bridge_wb_read(zvp_wb_state_t *out)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    return false;
}
#endif /* !ZVP_HOST_TEST */

/* ============================================================================
 * 净室色彩引擎平台桥接 (viewUnified2 刷新 + YAP 颗粒 + dcv_psf 黑柔滤镜)
 * ========================================================================== */
#if ZVP_FEAT_LUT

static int lut_plat_refresh_preview(int8_t req_sharpness,
                                    int8_t *io_native_sharpness,
                                    zvp_lut_preview_info_t *out_info)
{
    zvp_lut_preview_info_t local;
    memset(&local, 0, sizeof(local));

    uintptr_t vb = zvp_hal_find_module_base("viewUnified2.so");
    if (!vb) {
        local.rc = -ENODEV;
        if (out_info) *out_info = local;
        return local.rc;
    }

    static const uint8_t k_sig_get[4]    = { 0x2du, 0xe9u, 0xf0u, 0x43u };
    static const uint8_t k_sig_submit[4] = { 0x2du, 0xe9u, 0xf0u, 0x41u };
    const void *p_get    = (const void *)(vb + 0x005C03F4u);
    const void *p_submit = (const void *)(vb + 0x005C0468u);
    if (memcmp(p_get, k_sig_get, 4u) != 0 || memcmp(p_submit, k_sig_submit, 4u) != 0) {
        local.rc = -EFAULT;
        zvp_logf("[lut] viewUnified2.so 签名校验失败 vb=0x%08x", (unsigned)vb);
        if (out_info) *out_info = local;
        return local.rc;
    }

    typedef int (*fn_get_stock_t)(uintptr_t, uintptr_t,
                                  int32_t *, int32_t *, int32_t *, int32_t *, int32_t *,
                                  int32_t, int32_t);
    typedef int (*fn_submit_t)(uintptr_t, uintptr_t,
                               int32_t, int32_t, int32_t, int32_t, int32_t);

    fn_get_stock_t fn_get    = (fn_get_stock_t)(vb + 0x005C03F5u);
    fn_submit_t    fn_submit = (fn_submit_t)(vb + 0x005C0469u);

    /* 失败节流：get_stock 失败后 1000ms 内不再敲打原厂视图管线，
     * 避免唤醒/巡检自愈循环在 viewUnified2 半重建状态下高频重入 (Issue #152) */
    static uint64_t s_fail_hold_until_ms = 0u;
    uint64_t call_now = zvp_monotonic_ms();
    if (s_fail_hold_until_ms != 0u && call_now < s_fail_hold_until_ms) {
        local.rc = -EAGAIN;
        if (out_info) *out_info = local;
        return local.rc;
    }

    int32_t style = 0, box = 0, contrast = 0, saturation = 0, stock_sharp = 0;
    uint64_t get_t0 = zvp_monotonic_ms();
    int rc = fn_get(0u, 0u, &style, &box, &contrast, &saturation, &stock_sharp, 0, 0);
    uint64_t get_ms = zvp_monotonic_ms() - get_t0;
    local.style = style;
    local.box = box;
    local.contrast = contrast;
    local.saturation = saturation;
    local.stock_sharpness = stock_sharp;

    static uint64_t s_last_err_log_ms = 0u;
    static int32_t  s_last_err_rc = 0x7fffffff;
    static uint64_t s_last_ok_log_ms = 0u;
    static int32_t  s_last_ok_rc = 0x7fffffff;
    uint64_t log_now = zvp_monotonic_ms();

    if (rc != 0 || (uint32_t)style > 19u || !zvp_lut_sharpness_valid(stock_sharp)) {
        local.rc = (rc != 0) ? rc : -EINVAL;
        /* 失败后 3s 内不再敲打原厂视图管线，避免唤醒/异常态高频重入 (#152/#193) */
        s_fail_hold_until_ms = call_now + 3000u;
        if (local.rc != s_last_err_rc || log_now < s_last_err_log_ms ||
            (log_now - s_last_err_log_ms) >= 2000u) {
            s_last_err_rc = local.rc;
            s_last_err_log_ms = log_now;
            zvp_logf("[lut] preview get_stock failed rc=%d style=%d sharp=%d",
                     rc, (int)style, (int)stock_sharp);
        }
        if (out_info) *out_info = local;
        return local.rc;
    }

    if (io_native_sharpness && zvp_lut_sharpness_valid(stock_sharp)) {
        *io_native_sharpness = (int8_t)stock_sharp;
    }
    s_fail_hold_until_ms = 0u;

    int32_t eff_sharp = req_sharpness;
    if (eff_sharp == ZVP_LUT_SHARPNESS_NATIVE) {
        eff_sharp = stock_sharp;
    }
    if (eff_sharp < ZVP_LUT_SHARPNESS_MIN) eff_sharp = ZVP_LUT_SHARPNESS_MIN;
    if (eff_sharp > ZVP_LUT_SHARPNESS_MAX) eff_sharp = ZVP_LUT_SHARPNESS_MAX;
    local.applied_sharpness = eff_sharp;

    uint64_t sub_t0 = zvp_monotonic_ms();
    int src = fn_submit(0u, 0u, style, box, contrast, saturation, eff_sharp);
    uint64_t sub_ms = zvp_monotonic_ms() - sub_t0;
    local.rc = src;
    if (get_ms + sub_ms >= 120u) {
        static uint64_t s_last_slow_ms = 0u;
        if (s_last_slow_ms == 0u || log_now < s_last_slow_ms || (log_now - s_last_slow_ms) >= 2000u) {
            s_last_slow_ms = log_now;
            zvp_logf("[lut] preview native slow get=%llums submit=%llums rc=%d",
                     (unsigned long long)get_ms, (unsigned long long)sub_ms, src);
        }
    }
    if (src != s_last_ok_rc || log_now < s_last_ok_log_ms ||
        (log_now - s_last_ok_log_ms) >= 2000u) {
        s_last_ok_rc = src;
        s_last_ok_log_ms = log_now;
        zvp_logf("[lut] preview submit rc=%d style=%d box=%d c=%d s=%d sharp=%d->%d",
                 src, (int)style, (int)box, (int)contrast, (int)saturation,
                 (int)stock_sharp, (int)eff_sharp);
    }
    if (out_info) *out_info = local;
    return src;
}

#define ZVP_YAP_BASE_PA         0x044aaaa6u
#define ZVP_YAP_BLOCK_SIZE      0x190u
#define ZVP_DCV_TARGET_PATH     "/usr/sabin/dcv_psf_table_still.bin"
#define ZVP_DCV_HEADER_BYTES    248u
#define ZVP_DCV_NUM_SLOTS       360u
#define ZVP_DCV_SLOT_WORDS      80u
#define ZVP_DCV_TOTAL_BYTES     (ZVP_DCV_HEADER_BYTES + ZVP_DCV_NUM_SLOTS * ZVP_DCV_SLOT_WORDS * 2u)
#define ZVP_DCV_TMP_NET_PATH    "/tmp_network/zvp_dcv_still.bin"
#define ZVP_DCV_TMP_FALLBACK    "/tmp/zvp_dcv_still.bin"

static pthread_mutex_t s_yap_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t s_dcv_lock = PTHREAD_MUTEX_INITIALIZER;
static bool s_dcv_header_cached = false;
static uint8_t s_dcv_header[ZVP_DCV_HEADER_BYTES];

typedef struct {
    uint16_t apgain;
    uint8_t  apc_mask[4];
    uint8_t  yld_base;
} zvp_yap_level_cfg_t;

/* 5 档胶片颗粒标定表（Lv 4 对应实机 A/B 验证通过的 Profile D 黄金基准） */
static const zvp_yap_level_cfg_t k_yap_levels[5] = {
    { 100u, { 0x08u, 0x10u, 0x08u, 0x10u }, 144u }, /* Lv 1: 轻柔微粒 */
    { 140u, { 0x10u, 0x18u, 0x10u, 0x18u }, 156u }, /* Lv 2: 细腻 */
    { 180u, { 0x14u, 0x20u, 0x14u, 0x20u }, 168u }, /* Lv 3: 均衡 */
    { 220u, { 0x18u, 0x24u, 0x18u, 0x24u }, 176u }, /* Lv 4: Profile D 实机标定 */
    { 256u, { 0x1eu, 0x2au, 0x1eu, 0x2au }, 192u }, /* Lv 5: 强颗粒 */
};

static bool check_repeated_le16(const uint8_t *buf, size_t count, uint16_t expected)
{
    uint8_t lo = (uint8_t)(expected & 0xFFu);
    uint8_t hi = (uint8_t)((expected >> 8) & 0xFFu);
    for (size_t i = 0u; i < count; i++) {
        if (buf[i * 2u] != lo || buf[i * 2u + 1u] != hi) {
            return false;
        }
    }
    return true;
}

static void fill_repeated_le16(uint8_t *buf, size_t count, uint16_t val)
{
    uint8_t lo = (uint8_t)(val & 0xFFu);
    uint8_t hi = (uint8_t)((val >> 8) & 0xFFu);
    for (size_t i = 0u; i < count; i++) {
        buf[i * 2u] = lo;
        buf[i * 2u + 1u] = hi;
    }
}

static bool check_uniform_le16(const uint8_t *buf, size_t count)
{
    if (count == 0u) {
        return false;
    }
    uint8_t lo = buf[0];
    uint8_t hi = buf[1];
    for (size_t i = 1u; i < count; i++) {
        if (buf[i * 2u] != lo || buf[i * 2u + 1u] != hi) {
            return false;
        }
    }
    return true;
}

static bool verify_yap_signature(const uint8_t *b)
{
    if (b[0x26] != 0x01u || b[0x27] != 0x01u) return false; /* apc_lpf */
    if (b[0x2c] != 0x01u || b[0x2d] != 0x01u) return false; /* apc_mask tail */
    /* 下面四组是 11 通道 tone 参数。原厂固件会按拍摄模式/风格改写其数值
     * （实机观测：yld_slope_l 0→6、yld_slope_h 8→10、yld_ofst_l 0x40→0x24、
     *  yld_sofst_h 0xd5→0xde），锁死具体值会导致安全复位在校验阶段误拒、
     *  整次复位返回失败（phase=FAILED）而无法还原胶片颗粒。
     *  颗粒写入本身不触碰这四组字段，因此这里只校验 11 通道一致的结构特征。 */
    if (!check_uniform_le16(b + 0x0be, 11u)) return false; /* yld_slope_l */
    if (!check_uniform_le16(b + 0x0e4, 11u)) return false; /* yld_slope_h */
    if (!check_uniform_le16(b + 0x110, 11u)) return false; /* yld_ofst_l */
    if (!check_uniform_le16(b + 0x13c, 11u)) return false; /* yld_sofst_h */
    if (!check_repeated_le16(b + 0x15c,  6u, 0x0001u)) return false; /* acmpm_6 */
    return true;
}

static int yap_write_region_verify(uint32_t offset, const void *data, size_t len)
{
    uint32_t pa = ZVP_YAP_BASE_PA + offset;
    int rc = zvp_hal_phys_write(pa, data, len);
    if (rc != 0) {
        return rc;
    }
    uint8_t rb[32];
    if (len > sizeof(rb)) {
        return -EINVAL;
    }
    rc = zvp_hal_phys_read(pa, rb, len);
    if (rc != 0) {
        return rc;
    }
    return (memcmp(rb, data, len) == 0) ? 0 : -EIO;
}

static int lut_plat_apply_yap_grain(uint8_t level)
{
    static const uint8_t k_orig_apc_mask[6]   = { 0x00u, 0x00u, 0x00u, 0x00u, 0x01u, 0x01u };
    static const uint8_t k_orig_coring_p0[22] = {
        0x02u, 0u, 0x02u, 0u, 0x02u, 0u, 0x03u, 0u, 0x04u, 0u, 0x04u, 0u,
        0x05u, 0u, 0x06u, 0u, 0x08u, 0u, 0x0cu, 0u, 0x0cu, 0u
    };
    static const uint8_t k_orig_coring_p12[4] = { 0x10u, 0u, 0x18u, 0u };

    if (level > 5u) {
        return -EINVAL;
    }

    pthread_mutex_lock(&s_yap_lock);

    uint8_t cur[ZVP_YAP_BLOCK_SIZE];
    int rc = zvp_hal_phys_read(ZVP_YAP_BASE_PA, cur, sizeof(cur));
    if (rc != 0) {
        zvp_logf("[lut] YAP phys_read 失败 rc=%d", rc);
        pthread_mutex_unlock(&s_yap_lock);
        return rc;
    }
    if (!verify_yap_signature(cur)) {
        zvp_logf("[lut] YAP 基线签名校验失败，拒绝写入 PA 0x%08x", (unsigned)ZVP_YAP_BASE_PA);
        pthread_mutex_unlock(&s_yap_lock);
        return -EFAULT;
    }

    uint8_t apgain[22];
    uint8_t apc_mask[6];
    uint8_t vcoring_p0[22];
    uint8_t vcoring_p12[4];
    uint8_t yld_base;
    uint8_t acmpp[12];

    if (level == 0u) {
        fill_repeated_le16(apgain, 11u, 0x0040u);
        memcpy(apc_mask, k_orig_apc_mask, sizeof(apc_mask));
        memcpy(vcoring_p0, k_orig_coring_p0, sizeof(vcoring_p0));
        memcpy(vcoring_p12, k_orig_coring_p12, sizeof(vcoring_p12));
        yld_base = 0x80u;
        fill_repeated_le16(acmpp, 6u, 0x0002u);
    } else {
        const zvp_yap_level_cfg_t *cfg = &k_yap_levels[level - 1u];
        fill_repeated_le16(apgain, 11u, cfg->apgain);
        memcpy(apc_mask, cfg->apc_mask, 4u);
        apc_mask[4] = 0x01u;
        apc_mask[5] = 0x01u;
        memset(vcoring_p0, 0, sizeof(vcoring_p0));
        memset(vcoring_p12, 0, sizeof(vcoring_p12));
        yld_base = cfg->yld_base;
        fill_repeated_le16(acmpp, 6u, 0x0001u);
    }

    struct {
        uint32_t off;
        const void *ptr;
        size_t len;
    } ops[8] = {
        { 0x000u, apgain,      sizeof(apgain)      },
        { 0x028u, apc_mask,    sizeof(apc_mask)    },
        { 0x03cu, vcoring_p0,  sizeof(vcoring_p0)  },
        { 0x06cu, vcoring_p12, sizeof(vcoring_p12) },
        { 0x07cu, vcoring_p0,  sizeof(vcoring_p0)  },
        { 0x0a0u, vcoring_p12, sizeof(vcoring_p12) },
        { 0x0b4u, &yld_base,   1u                  },
        { 0x17au, acmpp,       sizeof(acmpp)       },
    };

    bool wrote_any = false;
    for (size_t i = 0u; i < sizeof(ops) / sizeof(ops[0]); i++) {
        if (memcmp(cur + ops[i].off, ops[i].ptr, ops[i].len) != 0) {
            rc = yap_write_region_verify(ops[i].off, ops[i].ptr, ops[i].len);
            if (rc != 0) {
                zvp_logf("[lut] YAP write/verify off=0x%03x 失败 rc=%d", (unsigned)ops[i].off, rc);
                pthread_mutex_unlock(&s_yap_lock);
                return rc;
            }
            wrote_any = true;
        }
    }

    if (wrote_any) {
        zvp_logf("[lut] YAP grain level=%u 已生效", (unsigned)level);
    }
    pthread_mutex_unlock(&s_yap_lock);
    return 0;
}

static int write_all_fd(int fd, const uint8_t *buf, size_t len)
{
    size_t done = 0u;
    while (done < len) {
        ssize_t n = write(fd, buf + done, len - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -(errno > 0 ? errno : EIO);
        }
        if (n == 0) {
            return -EIO;
        }
        done += (size_t)n;
    }
    return 0;
}

static int dcv_ensure_stock_header_locked(void)
{
    if (s_dcv_header_cached) {
        return 0;
    }
    (void)umount2(ZVP_DCV_TARGET_PATH, MNT_DETACH);

    int fd = open(ZVP_DCV_TARGET_PATH, O_RDONLY);
    if (fd < 0) {
        return -(errno > 0 ? errno : ENOENT);
    }
    off_t sz = lseek(fd, 0, SEEK_END);
    if (sz != (off_t)ZVP_DCV_TOTAL_BYTES || lseek(fd, 0, SEEK_SET) != 0) {
        int err = (sz >= 0 && sz != (off_t)ZVP_DCV_TOTAL_BYTES) ? -EFAULT : -(errno > 0 ? errno : EIO);
        close(fd);
        return err;
    }
    size_t got = 0u;
    while (got < sizeof(s_dcv_header)) {
        ssize_t n = read(fd, s_dcv_header + got, sizeof(s_dcv_header) - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            int err = -(errno > 0 ? errno : EIO);
            close(fd);
            return err;
        }
        if (n == 0) {
            close(fd);
            return -EIO;
        }
        got += (size_t)n;
    }
    close(fd);
    s_dcv_header_cached = true;
    return 0;
}

static int lut_plat_apply_dcv_mode(uint8_t mode)
{
    static const int16_t k_softmist_kernel[7][11] = {
        { 15,  31,  54,  81, 103,   112, 103,  81,  54,  31,  15 },
        { 23,  46,  81, 121, 154,   167, 154, 121,  81,  46,  23 },
        { 29,  59, 103, 154, 195,   212, 195, 154, 103,  59,  29 },
        { 31,  64, 112, 167, 212, -7150, 212, 167, 112,  64,  31 },
        { 29,  59, 103, 154, 195,   212, 195, 154, 103,  59,  29 },
        { 23,  46,  81, 121, 154,   167, 154, 121,  81,  46,  23 },
        { 15,  31,  54,  81, 103,   112, 103,  81,  54,  31,  15 },
    };

    if (mode > 2u) {
        return -EINVAL;
    }

    pthread_mutex_lock(&s_dcv_lock);

    if (mode == 0u) {
        if (umount2(ZVP_DCV_TARGET_PATH, MNT_DETACH) != 0 && errno != EINVAL && errno != ENOENT) {
            int err = -(errno > 0 ? errno : EIO);
            zvp_logf("[lut] dcv_psf umount2 失败 rc=%d", err);
            pthread_mutex_unlock(&s_dcv_lock);
            return err;
        }
        (void)unlink(ZVP_DCV_TMP_NET_PATH);
        (void)unlink(ZVP_DCV_TMP_FALLBACK);
        zvp_logf("[lut] dcv_psf 已恢复原厂");
        pthread_mutex_unlock(&s_dcv_lock);
        return 0;
    }

    int hrc = dcv_ensure_stock_header_locked();
    if (hrc != 0) {
        zvp_logf("[lut] dcv_psf 原厂文件头读取失败 rc=%d", hrc);
        pthread_mutex_unlock(&s_dcv_lock);
        return hrc;
    }

    uint8_t *blob = (uint8_t *)malloc(ZVP_DCV_TOTAL_BYTES);
    if (!blob) {
        pthread_mutex_unlock(&s_dcv_lock);
        return -ENOMEM;
    }
    memcpy(blob, s_dcv_header, ZVP_DCV_HEADER_BYTES);

    int16_t slot[ZVP_DCV_SLOT_WORDS];
    memset(slot, 0, sizeof(slot));
    if (mode == 1u) {
        slot[3 * 11 + 5] = 1920;
        slot[3 * 11 + 4] = -320;
        slot[3 * 11 + 6] = -320;
        slot[2 * 11 + 5] = -320;
        slot[4 * 11 + 5] = -320;
        slot[2 * 11 + 4] = -160;
        slot[2 * 11 + 6] = -160;
        slot[4 * 11 + 4] = -160;
        slot[4 * 11 + 6] = -160;
    } else {
        for (int r = 0; r < 7; r++) {
            for (int c = 0; c < 11; c++) {
                slot[r * 11 + c] = k_softmist_kernel[r][c];
            }
        }
    }

    uint8_t slot_le[ZVP_DCV_SLOT_WORDS * 2u];
    for (size_t i = 0u; i < ZVP_DCV_SLOT_WORDS; i++) {
        uint16_t u = (uint16_t)slot[i];
        slot_le[i * 2u]      = (uint8_t)(u & 0xFFu);
        slot_le[i * 2u + 1u] = (uint8_t)((u >> 8) & 0xFFu);
    }
    for (size_t s = 0u; s < ZVP_DCV_NUM_SLOTS; s++) {
        memcpy(blob + ZVP_DCV_HEADER_BYTES + s * sizeof(slot_le), slot_le, sizeof(slot_le));
    }

    const char *tmp_path = (access("/tmp_network", W_OK | X_OK) == 0)
                               ? ZVP_DCV_TMP_NET_PATH
                               : ZVP_DCV_TMP_FALLBACK;

    (void)umount2(ZVP_DCV_TARGET_PATH, MNT_DETACH);

    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        int err = -(errno > 0 ? errno : EIO);
        free(blob);
        zvp_logf("[lut] dcv_psf 创建临时表 %s 失败 rc=%d", tmp_path, err);
        pthread_mutex_unlock(&s_dcv_lock);
        return err;
    }
    int wrc = write_all_fd(fd, blob, ZVP_DCV_TOTAL_BYTES);
    if (wrc == 0 && fsync(fd) != 0) {
        wrc = -(errno > 0 ? errno : EIO);
    }
    if (close(fd) != 0 && wrc == 0) {
        wrc = -(errno > 0 ? errno : EIO);
    }
    free(blob);
    if (wrc != 0) {
        (void)unlink(tmp_path);
        zvp_logf("[lut] dcv_psf 写入失败 rc=%d", wrc);
        pthread_mutex_unlock(&s_dcv_lock);
        return wrc;
    }

    if (mount(tmp_path, ZVP_DCV_TARGET_PATH, NULL, MS_BIND, NULL) != 0) {
        int err = -(errno > 0 ? errno : EIO);
        (void)unlink(tmp_path);
        zvp_logf("[lut] dcv_psf bind mount 失败 rc=%d (%s -> %s)", err, tmp_path, ZVP_DCV_TARGET_PATH);
        pthread_mutex_unlock(&s_dcv_lock);
        return err;
    }

    zvp_logf("[lut] dcv_psf mode=%u 已挂载 (%s)", (unsigned)mode, tmp_path);
    pthread_mutex_unlock(&s_dcv_lock);
    return 0;
}

int zvp_bridge_init_lut_ops(zvp_lut_platform_ops_t *out_lut_ops)
{
    if (!out_lut_ops) {
        return -1;
    }
    memset(out_lut_ops, 0, sizeof(*out_lut_ops));
    out_lut_ops->phys_read           = zvp_hal_phys_read;
    out_lut_ops->phys_write          = zvp_hal_phys_write;
    out_lut_ops->read_file           = zvp_hal_read_file;
    out_lut_ops->atomic_write_file   = zvp_hal_atomic_write_file;
    out_lut_ops->refresh_preview     = lut_plat_refresh_preview;
    out_lut_ops->scan_sd_bundles     = zvp_hal_scan_sd_bundles;
    out_lut_ops->read_sd_file        = zvp_hal_read_sd_file;
    out_lut_ops->hook_blob_data      = g_zvp_color_hook_blob;
    out_lut_ops->hook_blob_len       = ZVP_COLOR_BLOB_SIZE;
    out_lut_ops->default_bundle_data   = g_zvp_zplook_default_blob;
    out_lut_ops->default_bundle_len    = G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE;
#if ZVP_FEAT_LUT_LEGACY_V1
    out_lut_ops->legacy_v1_bundle_data = g_zvp_zplook_legacy_v1_blob;
    out_lut_ops->legacy_v1_bundle_len  = G_ZVP_ZPLOOK_LEGACY_V1_BLOB_SIZE; /* V1Fuji 11 款富士滤镜 */
#endif
    out_lut_ops->remove_file         = zvp_hal_remove_file;
    out_lut_ops->apply_yap_grain     = lut_plat_apply_yap_grain;
    out_lut_ops->apply_dcv_mode      = lut_plat_apply_dcv_mode;
    return 0;
}
#endif /* ZVP_FEAT_LUT */

/* ============================================================================
 * 监视器亮度适配层 (viewUnified2.so Model 6 + CmnViewCacheMgrSetSave + Backup_sync_all)
 * ========================================================================== */
#if ZVP_FEAT_COLOR_CAL

static int cal_get_bright_level(uint8_t *out_level)
{
    if (!out_level) {
        return -EINVAL;
    }
    int outdoor = 0;
    bool outdoor_ok = zvp_hal_model_query_int(ZVP_SONY_MODEL_DISPLAY,
                                              ZVP_SONY_INFO_OUTDOOR_BRIGHT,
                                              ZVP_SONY_PKEY_OUTDOOR_AUTO, &outdoor);
    int manual = -1;
    bool manual_ok = zvp_hal_model_query_int(ZVP_SONY_MODEL_DISPLAY,
                                             ZVP_SONY_INFO_MANUAL_BRIGHT,
                                             ZVP_SONY_PKEY_MANUAL_LEVEL, &manual);
    int auto_br = 0;
    bool auto_ok = zvp_hal_model_query_int(ZVP_SONY_MODEL_DISPLAY,
                                           ZVP_SONY_INFO_AUTO_BRIGHT,
                                           ZVP_SONY_PKEY_OUTDOOR_AUTO, &auto_br);

    static bool s_logged_once = false;
    static int  s_prev_outdoor = -99, s_prev_manual = -99, s_prev_auto = -99;
    if (!s_logged_once || outdoor != s_prev_outdoor || manual != s_prev_manual || auto_br != s_prev_auto) {
        s_logged_once = true;
        s_prev_outdoor = outdoor;
        s_prev_manual = manual;
        s_prev_auto = auto_br;
        zvp_logf("[cal_br] get -> outdoor(31)=%d(ok=%d) manual(10)=%d(ok=%d) auto(11)=%d(ok=%d)",
                 outdoor, outdoor_ok ? 1 : 0,
                 manual, manual_ok ? 1 : 0,
                 auto_br, auto_ok ? 1 : 0);
    }

    if (outdoor_ok && outdoor != 0) {
        *out_level = (uint8_t)ZVP_CAL_BRIGHT_SUNNY;
        return 0;
    }
    if (manual_ok && manual >= 0 && manual <= 4) {
        *out_level = (uint8_t)manual;
        return 0;
    }
    return -EIO;
}

static int cal_set_bright_level(uint8_t level)
{
    if (level >= ZVP_CAL_BRIGHT_COUNT) {
        return -EINVAL;
    }
    int rc = 0;
    int rc1 = 0, rc2 = 0, rc3 = 0;
    if (level == ZVP_CAL_BRIGHT_SUNNY) {
        zvp_hal_cache_update_i(ZVP_SONY_CACHE_ITEM_MODE, 2);
        rc1 = zvp_hal_model_exec_display_int(ZVP_SONY_EXEC_AUTO_BRIGHT,
                                             ZVP_SONY_INFO_AUTO_BRIGHT,
                                             ZVP_SONY_INFO_OUTDOOR_BRIGHT,
                                             ZVP_SONY_PKEY_OUTDOOR_AUTO, 0);
        if (rc1 == 0) {
            rc2 = zvp_hal_model_exec_display_int(ZVP_SONY_EXEC_OUTDOOR_BRIGHT,
                                                 ZVP_SONY_INFO_OUTDOOR_BRIGHT,
                                                 ZVP_SONY_INFO_AUTO_BRIGHT,
                                                 ZVP_SONY_PKEY_OUTDOOR_AUTO, 1);
            rc = rc2;
        } else {
            rc = rc1;
        }
    } else {
        zvp_hal_cache_update_i(ZVP_SONY_CACHE_ITEM_MODE, 1);
        zvp_hal_cache_update_i(ZVP_SONY_CACHE_ITEM_LEVEL, 3 + (int)level);
        /* 先清晴朗与自动标志再下发手动档位，确保 PanelBL 执行并将新档位写入 Backup 0x01070055 */
        rc1 = zvp_hal_model_exec_display_int(ZVP_SONY_EXEC_OUTDOOR_BRIGHT,
                                             ZVP_SONY_INFO_OUTDOOR_BRIGHT,
                                             ZVP_SONY_INFO_AUTO_BRIGHT,
                                             ZVP_SONY_PKEY_OUTDOOR_AUTO, 0);
        rc2 = zvp_hal_model_exec_display_int(ZVP_SONY_EXEC_AUTO_BRIGHT,
                                             ZVP_SONY_INFO_AUTO_BRIGHT,
                                             ZVP_SONY_INFO_OUTDOOR_BRIGHT,
                                             ZVP_SONY_PKEY_OUTDOOR_AUTO, 0);
        rc3 = zvp_hal_model_exec_display_int(ZVP_SONY_EXEC_MANUAL_BRIGHT,
                                             ZVP_SONY_INFO_MANUAL_BRIGHT,
                                             -1,
                                             ZVP_SONY_PKEY_MANUAL_LEVEL, (int)level);
        rc = (rc3 != 0) ? rc3 : ((rc1 != 0) ? rc1 : rc2);
    }

    zvp_logf("[cal_br] set(%u) queued rcs=(%d,%d,%d)", (unsigned)level, rc1, rc2, rc3);
    return rc;
}

static int cal_sync_hw_backup(void)
{
    int sync_rc = zvp_hal_backup_sync_all();
    zvp_logf("[cal_br] Backup_sync_all rc=%d", sync_rc);
    return sync_rc;
}

int zvp_bridge_init_color_cal_ops(zvp_color_cal_platform_ops_t *out_ops)
{
    if (!out_ops) {
        return -1;
    }
    memset(out_ops, 0, sizeof(*out_ops));
    out_ops->phys_read         = zvp_hal_phys_read;
    out_ops->phys_write        = zvp_hal_phys_write;
    out_ops->read_file         = zvp_hal_read_file;
    out_ops->atomic_write_file = zvp_hal_atomic_write_file;
    out_ops->remove_file       = zvp_hal_remove_file;
    out_ops->get_bright_level  = cal_get_bright_level;
    out_ops->set_bright_level  = cal_set_bright_level;
    out_ops->sync_hw_backup    = cal_sync_hw_backup;
    out_ops->read_sd_file      = zvp_hal_read_sd_file;
    return 0;
}
#endif /* ZVP_FEAT_COLOR_CAL */

#if ZVP_FEAT_NATIVE_TOUCH
int zvp_bridge_init_menu_touch_ops(zvp_menu_touch_ops_t *out_ops)
{
    if (!out_ops) {
        return -1;
    }
    memset(out_ops, 0, sizeof(*out_ops));
    out_ops->find_module_base = zvp_hal_find_module_base;
    out_ops->read_mem         = zvp_hal_read_mem;
    out_ops->write_mem        = zvp_hal_write_mem;
    out_ops->should_handle_fn = zvp_runtime_should_handle_native_touch;
    return 0;
}
#endif /* ZVP_FEAT_NATIVE_TOUCH */

#if ZVP_FEAT_HIRES || ZVP_FEAT_ZOOM_LEVER
static bool movie_read_u8(uint32_t bkid, bool non_mr_only, uint8_t *out_val)
{
    if (!out_val) return false;
    uint32_t tmp = 0u;
    int rc = non_mr_only ? zvp_hal_bkup_read((int)bkid, &tmp)
                         : zvp_hal_mwrap_bk_read((int)bkid, &tmp);
    *out_val = (uint8_t)(tmp & 0xFFu);
    return rc == 0;
}

static int movie_write_entry(uint32_t bkid, uint16_t cache_item_id, uint8_t val, bool non_mr_only, bool is_mr)
{
    if (non_mr_only && is_mr) {
        return 0;
    }
    uint32_t tmp = (uint32_t)val;
    int rc = non_mr_only ? zvp_hal_bkup_write((int)bkid, &tmp)
                         : zvp_hal_mwrap_bk_write((int)bkid, &tmp);
    if (cache_item_id != 0u) {
        zvp_hal_cache_update_i((int)cache_item_id, (int)val);
    }
    uint8_t rb = 0u;
    if (!movie_read_u8(bkid, non_mr_only, &rb) || rb != val) {
        zvp_logf("[movie_sync] verify fail bkid=0x%08x want=%u got=%u rc=%d",
                 (unsigned)bkid, (unsigned)val, (unsigned)rb, rc);
        return -EIO;
    }
    return 0;
}
#endif /* ZVP_FEAT_HIRES || ZVP_FEAT_ZOOM_LEVER */

#if ZVP_FEAT_HIRES
int zvp_bridge_init_hires_ops(zvp_hires_platform_ops_t *out_ops)
{
    if (!out_ops) {
        return -1;
    }
    memset(out_ops, 0, sizeof(*out_ops));
    out_ops->phys_read        = zvp_hal_phys_read;
    out_ops->phys_write       = zvp_hal_phys_write;
    out_ops->find_module_base = zvp_hal_find_module_base;
    out_ops->read_mem         = zvp_hal_read_mem;
    out_ops->write_mem        = zvp_hal_write_mem;
    out_ops->is_bypassed      = zvp_runtime_is_bypassed;
    out_ops->log_msg          = zvp_hal_log_msg;
    return 0;
}

/* ============================================================================
 * 高采 / 全幅合并采样 1080p 录制规格自动同步与快照还原
 * ========================================================================== */

#define ZVP_BKID_MV_TV_SYS       0x010704FDu
#define ZVP_BKID_MV_FMT_MAIN     0x01070087u
#define ZVP_BKID_MV_FMT_SPEC     0x01071452u
#define ZVP_BKID_MV_SZ           0x01070CA0u
#define ZVP_BKID_MV_REC_SPEC_4K  0x01071454u
#define ZVP_BKID_MV_REC_SPEC_HD  0x01071455u
#define ZVP_BKID_MV_4K_FPS_PRI   0x01071459u
#define ZVP_BKID_MV_4K_FPS_SEC   0x01070CD9u
#define ZVP_BKID_MV_HD_FPS_PRI   0x01071469u
#define ZVP_BKID_MV_HD_FPS_SEC   0x01071468u

typedef struct {
    uint32_t bkid;
    uint16_t cache_item_id;
    bool     non_mr_only;
} zvp_movie_bk_desc_t;

typedef struct {
    uint32_t bkid;
    uint16_t cache_item_id;
    uint8_t  val;
    bool     non_mr_only;
} zvp_movie_bk_entry_t;

static const zvp_movie_bk_desc_t k_movie_bk_desc[] = {
    { 0x01070087u, 0x03A3u, false },
    { 0x01071452u, 0x016Cu, true  },
    { 0x01071459u, 0x03AFu, false },
    { 0x01070CD9u, 0x018Cu, false },
    { 0x01071469u, 0x0182u, false },
    { 0x01071468u, 0x0183u, false },
    { 0x01070C9Eu, 0x0184u, false },
    { 0x01070C9Au, 0x0185u, false },
    { 0x01070C9Cu, 0x0186u, false },
    { 0x01070C98u, 0x0187u, false },
    { 0x01070C96u, 0x0188u, false },
    { 0x01070CA0u, 0x0189u, false },
    { 0x0107119Du, 0x018Au, false },
    { 0x010709C6u, 0x0074u, false },
    { 0x01071454u, 0x018Du, true  },
    { 0x01071455u, 0x018Bu, true  },
    { 0x010714B4u, 0x0172u, true  },
};

#define ZVP_MOVIE_SNAP_CNT (sizeof(k_movie_bk_desc) / sizeof(k_movie_bk_desc[0]))
_Static_assert(ZVP_MOVIE_SNAP_CNT <= ZVP_MOVIE_SNAP_MAX_KEYS,
               "movie backup snapshot capacity exceeded");

/* 内存缓存（权威副本在 /setting/zvp/movie_snap.bin；跨重启/拔电池不丢失） */
static bool                   s_movie_snap_loaded = false;
static zvp_movie_snap_disk_t  s_movie_snap;

static void movie_snap_log_values(const char *tag, const zvp_movie_snap_disk_t *snap)
{
    zvp_logf("[movie_sync] %s: dirty=%u tv_sys=%u fmt=%u spec52=%u sz=%u 4k=%u/%u/%u hd=%u/%u/%u",
             tag, (unsigned)snap->dirty, (unsigned)snap->tv_sys,
             (unsigned)snap->vals[0], (unsigned)snap->vals[1], (unsigned)snap->vals[11],
             (unsigned)snap->vals[2], (unsigned)snap->vals[3], (unsigned)snap->vals[14],
             (unsigned)snap->vals[4], (unsigned)snap->vals[5], (unsigned)snap->vals[15]);
}

/* 从磁盘加载持久化快照到内存缓存。
 * 返回 0=有效快照已加载; -ENOENT=不存在; -EINVAL=文件损坏/不匹配; 其他=IO/HAL 错误。 */
static int movie_snap_load_persisted(void)
{
    if (s_movie_snap_loaded) {
        return 0;
    }
    zvp_movie_snap_disk_t disk;
    memset(&disk, 0, sizeof(disk));
    size_t len = 0u;
    int rc = zvp_hal_read_file(ZVP_MOVIE_SNAP_PATH, &disk, sizeof(disk), &len);
    if (rc != 0) {
        return rc;
    }
    if (!zvp_movie_snap_validate(&disk, len) || disk.count != (uint8_t)ZVP_MOVIE_SNAP_CNT) {
        zvp_logf("[movie_sync] persisted snapshot invalid (len=%u), ignored", (unsigned)len);
        return -EINVAL;
    }
    s_movie_snap = disk;
    s_movie_snap_loaded = true;
    movie_snap_log_values("loaded persisted snapshot", &s_movie_snap);
    return 0;
}

/* 仅在磁盘不存在有效快照时，才从 Backup 抓取原厂值；任一键读取失败即中止。 */
static int movie_capture_orig_snapshot(uint8_t tv_sys)
{
    if (s_movie_snap_loaded) {
        return 0;
    }
    uint8_t vals[ZVP_MOVIE_SNAP_MAX_KEYS];
    uint8_t valid[ZVP_MOVIE_SNAP_MAX_KEYS];
    memset(vals, 0, sizeof(vals));
    memset(valid, 0, sizeof(valid));
    for (size_t i = 0; i < ZVP_MOVIE_SNAP_CNT; ++i) {
        uint8_t v = 0u;
        if (!movie_read_u8(k_movie_bk_desc[i].bkid, k_movie_bk_desc[i].non_mr_only, &v)) {
            zvp_logf("[movie_sync] abort: snapshot read fail bkid=0x%08x idx=%u",
                     (unsigned)k_movie_bk_desc[i].bkid, (unsigned)i);
            return -EIO;
        }
        vals[i] = v;
        valid[i] = 1u;
    }
    zvp_movie_snap_finalize(&s_movie_snap, (uint8_t)ZVP_MOVIE_SNAP_CNT, 0u, tv_sys, vals, valid);
    s_movie_snap_loaded = true;
    movie_snap_log_values("orig snapshot", &s_movie_snap);
    return 0;
}

static bool movie_already_at_spec(zvp_movie_spec_t spec, bool is_mr)
{
    uint8_t fmt = 0u, sz = 0u, sp52 = 0u;
    if (!movie_read_u8(ZVP_BKID_MV_FMT_MAIN, false, &fmt) ||
        !movie_read_u8(ZVP_BKID_MV_SZ, false, &sz)) {
        return false;
    }
    if (fmt != 9u) {
        return false;
    }
    if (spec == ZVP_MOVIE_SPEC_4K_30P) {
        uint8_t p4k = 0u, s4k = 0u, r54 = 0u;
        if (sz != 4u) return false;
        if (!is_mr && (!movie_read_u8(ZVP_BKID_MV_FMT_SPEC, true, &sp52) || sp52 != 11u)) return false;
        if (!movie_read_u8(ZVP_BKID_MV_4K_FPS_PRI, false, &p4k) || p4k != 14u) return false;
        if (!movie_read_u8(ZVP_BKID_MV_4K_FPS_SEC, false, &s4k) || s4k != 2u) return false;
        if (!is_mr && (!movie_read_u8(ZVP_BKID_MV_REC_SPEC_4K, true, &r54) || r54 != 14u)) return false;
        return true;
    }
    if (spec == ZVP_MOVIE_SPEC_HD_24P || spec == ZVP_MOVIE_SPEC_HD_30P) {
        uint8_t want_sl = (spec == ZVP_MOVIE_SPEC_HD_24P) ? 3u : 2u;
        uint8_t want_r55 = (spec == ZVP_MOVIE_SPEC_HD_24P) ? 2u : 1u;
        uint8_t phd = 0u, shd = 0u, r55 = 0u;
        if (sz != 0u) return false;
        if (!is_mr && (!movie_read_u8(ZVP_BKID_MV_FMT_SPEC, true, &sp52) || sp52 != 10u)) return false;
        if (!movie_read_u8(ZVP_BKID_MV_HD_FPS_PRI, false, &phd) || phd != 10u) return false;
        if (!movie_read_u8(ZVP_BKID_MV_HD_FPS_SEC, false, &shd) || shd != want_sl) return false;
        if (!is_mr && (!movie_read_u8(ZVP_BKID_MV_REC_SPEC_HD, true, &r55) || r55 != want_r55)) return false;
        return true;
    }
    return false;
}

/* 仅读取当前机身录像 Backup 字段判断是否已处于 XAVC S HD 档位：
 * PAL 制式无已验证帧率表不能自动写入，但若用户已手动切到 HD 25p，仍应放行 OpenGate。 */
static bool movie_current_is_hd(bool is_mr)
{
    uint8_t fmt = 0u, sz = 0u, sp52 = 0u;
    if (!movie_read_u8(ZVP_BKID_MV_FMT_MAIN, false, &fmt) ||
        !movie_read_u8(ZVP_BKID_MV_SZ, false, &sz)) {
        return false;
    }
    if (!is_mr && !movie_read_u8(ZVP_BKID_MV_FMT_SPEC, true, &sp52)) {
        return false;
    }
    return zvp_movie_format_is_hd(fmt, sp52, sz, is_mr);
}

int zvp_bridge_sync_movie_rec_preset(zvp_movie_spec_t spec)
{
    if (spec == ZVP_MOVIE_SPEC_STOCK) {
        return zvp_bridge_restore_movie_rec_snapshot();
    }
    if (spec < ZVP_MOVIE_SPEC_4K_30P || spec > ZVP_MOVIE_SPEC_HD_30P) {
        return -EINVAL;
    }
    if (zvp_hal_is_movie_recording()) {
        zvp_logf("[movie_sync] skip spec=%u: camera is recording", (unsigned)spec);
        return -EBUSY;
    }

    /* Issue #115：必须先读取并校验 TV 制式；读取失败/非法值一律中止，不得回落到固定表 */
    uint8_t tv_sys = 0u;
    bool tv_ok = movie_read_u8(ZVP_BKID_MV_TV_SYS, true, &tv_sys);
    if (!zvp_movie_sync_tv_sys_valid(tv_ok ? 0 : -EIO, tv_sys)) {
        zvp_logf("[movie_sync] abort spec=%u: tv_sys read invalid (ok=%d val=%u)",
                 (unsigned)spec, tv_ok ? 1 : 0, (unsigned)tv_sys);
        return -ENOSYS;
    }
    bool is_ntsc = (tv_sys == 1u);
    bool is_mr   = zvp_hal_is_mr_mode();

    if (movie_already_at_spec(spec, is_mr)) {
        zvp_logf("[movie_sync] already matched spec=%u (%s, mr=%d)",
                 (unsigned)spec, is_ntsc ? "NTSC" : "PAL", is_mr ? 1 : 0);
        return 0;
    }
    /* PAL 无法安全自动写帧率表，但当前已手动切到原厂 HD 档位时直接放行 OpenGate/HD 模式，
     * 不写任何 Backup 键，避免再被 PAL 保护误拦截。 */
    if ((spec == ZVP_MOVIE_SPEC_HD_24P || spec == ZVP_MOVIE_SPEC_HD_30P) &&
        !is_ntsc && movie_current_is_hd(is_mr)) {
        zvp_logf("[movie_sync] PAL already HD: keep current HD (target=%u, mr=%d)",
                 (unsigned)spec, is_mr ? 1 : 0);
        return 0;
    }
    /* Issue #115：PAL 无经过实机验证的 Backup 表，拒绝把 NTSC 帧率组合写入 PAL 机身 */
    if (!zvp_movie_sync_spec_allowed(is_ntsc, spec)) {
        zvp_logf("[movie_sync] abort spec=%u: PAL tables not verified (tv_sys=%u, mr=%d)",
                 (unsigned)spec, (unsigned)tv_sys, is_mr ? 1 : 0);
        return -ENOTSUP;
    }

    /* 先取快照：优先复用磁盘上已有的有效原厂快照，避免把插件值当成原值再次抓取 */
    int lrc = movie_snap_load_persisted();
    if (lrc != 0) {
        int crc = movie_capture_orig_snapshot(tv_sys);
        if (crc != 0) {
            return crc;
        }
    }
    /* 先落盘 dirty=1 快照并确认成功，再触碰任何 Backup 键；落盘失败则整个同步中止 */
    zvp_movie_snap_set_dirty(&s_movie_snap, 1u);
    int src = zvp_hal_atomic_write_file(ZVP_MOVIE_SNAP_DIR, ZVP_MOVIE_SNAP_PATH,
                                        &s_movie_snap, sizeof(s_movie_snap));
    if (src != 0) {
        zvp_logf("[movie_sync] abort spec=%u: persist snapshot failed rc=%d", (unsigned)spec, src);
        return -EIO;
    }
    zvp_logf("[movie_sync] persisted dirty snapshot (%u keys)", (unsigned)s_movie_snap.count);

    static const zvp_movie_bk_entry_t k_4k_30p_tbl[] = {
        { 0x01070087u, 0x03A3u, 9u,  false },
        { 0x01071452u, 0x016Cu, 11u, true  },
        { 0x01071459u, 0x03AFu, 14u, false },
        { 0x01070CD9u, 0x018Cu, 2u,  false },
        { 0x01070C9Eu, 0x0184u, 14u, false },
        { 0x01070C9Au, 0x0185u, 2u,  false },
        { 0x01070C9Cu, 0x0186u, 6u,  false },
        { 0x01070C98u, 0x0187u, 1u,  false },
        { 0x01070C96u, 0x0188u, 1u,  false },
        { 0x01070CA0u, 0x0189u, 4u,  false },
        { 0x0107119Du, 0x018Au, 0u,  false },
        { 0x010709C6u, 0x0074u, 0u,  false },
        { 0x01071454u, 0x018Du, 14u, true  },
    };
    const uint8_t hd_sl  = (spec == ZVP_MOVIE_SPEC_HD_24P) ? 3u : 2u;
    const uint8_t hd_r55 = (spec == ZVP_MOVIE_SPEC_HD_24P) ? 2u : 1u;
    const zvp_movie_bk_entry_t k_hd_tbl[] = {
        { 0x01070087u, 0x03A3u, 9u,     false },
        { 0x01071452u, 0x016Cu, 10u,    true  },
        { 0x01071469u, 0x0182u, 10u,    false },
        { 0x01071468u, 0x0183u, hd_sl,  false },
        { 0x01070C9Eu, 0x0184u, 10u,    false },
        { 0x01070C9Au, 0x0185u, hd_sl,  false },
        { 0x01070C9Cu, 0x0186u, 1u,     false },
        { 0x01070C98u, 0x0187u, 1u,     false },
        { 0x01070C96u, 0x0188u, 1u,     false },
        { 0x01070CA0u, 0x0189u, 0u,     false },
        { 0x0107119Du, 0x018Au, 0u,     false },
        { 0x010709C6u, 0x0074u, 0u,     false },
        { 0x01071455u, 0x018Bu, hd_r55, true  },
        { 0x010714B4u, 0x0172u, 0u,     true  },
    };

    const zvp_movie_bk_entry_t *tbl = (spec == ZVP_MOVIE_SPEC_4K_30P) ? k_4k_30p_tbl : k_hd_tbl;
    size_t count = (spec == ZVP_MOVIE_SPEC_4K_30P) ? (sizeof(k_4k_30p_tbl) / sizeof(k_4k_30p_tbl[0]))
                                                   : (sizeof(k_hd_tbl) / sizeof(k_hd_tbl[0]));
    int last_err = 0;
    for (size_t i = 0; i < count; ++i) {
        int wrc = movie_write_entry(tbl[i].bkid, tbl[i].cache_item_id, tbl[i].val, tbl[i].non_mr_only, is_mr);
        if (wrc != 0 && last_err == 0) {
            last_err = wrc;
        }
    }
    zvp_logf("[movie_sync] switched spec=%u (%s, mr=%d) rc=%d",
             (unsigned)spec, is_ntsc ? "NTSC" : "PAL", is_mr ? 1 : 0, last_err);
    return last_err;
}

int zvp_bridge_restore_movie_rec_snapshot(void)
{
    if (!s_movie_snap_loaded) {
        int lrc = movie_snap_load_persisted();
        if (lrc != 0) {
            return 0; /* 无持久化快照可还原 */
        }
    }
    if (zvp_hal_is_movie_recording()) {
        zvp_logf("[movie_sync] skip restore: camera is recording");
        return -EBUSY;
    }
    bool is_mr = zvp_hal_is_mr_mode();
    int last_err = 0;
    for (size_t i = 0; i < ZVP_MOVIE_SNAP_CNT; ++i) {
        if (i >= (size_t)s_movie_snap.count || !s_movie_snap.valid[i]) {
            continue;
        }
        int wrc = movie_write_entry(k_movie_bk_desc[i].bkid,
                                    k_movie_bk_desc[i].cache_item_id,
                                    s_movie_snap.vals[i],
                                    k_movie_bk_desc[i].non_mr_only,
                                    is_mr);
        if (wrc != 0 && last_err == 0) {
            last_err = wrc;
        }
    }
    if (last_err == 0) {
        /* 全部写回并校验成功后才清理持久化快照；失败则保留供下次启动/复位重试 */
        int rrc = zvp_hal_remove_file(ZVP_MOVIE_SNAP_PATH);
        if (rrc != 0) {
            zvp_logf("[movie_sync] remove persisted snapshot failed rc=%d", rrc);
        }
        memset(&s_movie_snap, 0, sizeof(s_movie_snap));
        s_movie_snap_loaded = false;
    }
    zvp_logf("[movie_sync] restored orig snapshot (mr=%d) rc=%d", is_mr ? 1 : 0, last_err);
    return last_err;
}

int zvp_bridge_movie_rec_recover_boot(void)
{
    int lrc = movie_snap_load_persisted();
    if (lrc != 0) {
        if (lrc == -EINVAL) {
            /* 损坏/不匹配的快照文件不保留，避免阻塞后续重新抓取 */
            (void)zvp_hal_remove_file(ZVP_MOVIE_SNAP_PATH);
            zvp_logf("[movie_sync] boot recovery: removed invalid snapshot");
        }
        return 0;
    }
    if (!s_movie_snap.dirty) {
        (void)zvp_hal_remove_file(ZVP_MOVIE_SNAP_PATH);
        memset(&s_movie_snap, 0, sizeof(s_movie_snap));
        s_movie_snap_loaded = false;
        return 0;
    }
    zvp_logf("[movie_sync] boot recovery: restoring dirty snapshot (tv_sys=%u)",
             (unsigned)s_movie_snap.tv_sys);
    int rrc = zvp_bridge_restore_movie_rec_snapshot();
    if (rrc != 0) {
        zvp_logf("[movie_sync] boot recovery failed rc=%d (snapshot kept)", rrc);
        return rrc;
    }
    return 1;
}

/* 运行时守卫：OpenGate/hires 生效期间，若用户在原厂菜单里把机身录像规格改成不兼容档位
 * （例如 OpenGate 下改回 4K），返回 1 供 UI tick 立即关闭插件硬件位点，避免花屏/硬复位。 */
int zvp_bridge_movie_spec_incompatible(uint8_t hires_mode, uint8_t og_mode)
{
    zvp_movie_spec_t need = zvp_hires_required_movie_spec(hires_mode, og_mode);
    if (need == ZVP_MOVIE_SPEC_STOCK) {
        return 0;
    }
    if (zvp_hal_is_movie_recording()) {
        return 0; /* 录像中不做规格切换判定，避免干扰正常录制 */
    }
    bool is_mr = zvp_hal_is_mr_mode();
    uint8_t fmt = 0u, sz = 0u, sp52 = 0u;
    if (!movie_read_u8(ZVP_BKID_MV_FMT_MAIN, false, &fmt) ||
        !movie_read_u8(ZVP_BKID_MV_SZ, false, &sz)) {
        return 0; /* 读取失败无法判定，保守放行 */
    }
    if (!is_mr && !movie_read_u8(ZVP_BKID_MV_FMT_SPEC, true, &sp52)) {
        return 0;
    }
    if (fmt != 9u) {
        return 1; /* 非 XAVC S（如切到 MP4/AVCHD 等）与 OpenGate/hires 不兼容 */
    }
    bool is_hd = zvp_movie_format_is_hd(fmt, sp52, sz, is_mr);
    uint8_t tv_sys = 0u;
    bool tv_ok = movie_read_u8(ZVP_BKID_MV_TV_SYS, true, &tv_sys);
    bool is_ntsc = (tv_ok && tv_sys == 1u);
    if (need == ZVP_MOVIE_SPEC_HD_24P || need == ZVP_MOVIE_SPEC_HD_30P) {
        if (!is_hd) {
            return 1; /* 例如 OpenGate 生效时手动切回 4K */
        }
        if (is_ntsc && !movie_already_at_spec(need, is_mr)) {
            return 1; /* NTSC 下帧率/档位偏移也会破坏 OpenGate 时序 */
        }
        return 0; /* PAL 手动 HD 仅按分辨率允许 */
    }
    if (need == ZVP_MOVIE_SPEC_4K_30P) {
        bool is_4k = !is_hd && (sz != 0u || (!is_mr && sp52 == 11u));
        if (!is_4k) {
            return 1;
        }
        if (is_ntsc && !movie_already_at_spec(need, is_mr)) {
            return 1;
        }
        return 0;
    }
    return 0;
}

void zvp_bridge_drop_movie_rec_snapshot(void)
{
    (void)zvp_hal_remove_file(ZVP_MOVIE_SNAP_PATH);
    memset(&s_movie_snap, 0, sizeof(s_movie_snap));
    s_movie_snap_loaded = false;
    zvp_logf("[movie_sync] dropped movie snapshot after external spec change");
}

int zvp_bridge_init_opengate_ops(zvp_opengate_platform_ops_t *out_ops)
{
    if (!out_ops) {
        return -1;
    }
    memset(out_ops, 0, sizeof(*out_ops));
    out_ops->phys_read        = zvp_hal_phys_read;
    out_ops->phys_write       = zvp_hal_phys_write;
    out_ops->find_module_base = zvp_hal_find_module_base;
    out_ops->read_mem         = zvp_hal_read_mem;
    out_ops->write_mem        = zvp_hal_write_mem;
    out_ops->is_bypassed      = zvp_runtime_is_bypassed;
    out_ops->log_msg          = zvp_hal_log_msg;
    return 0;
}
#endif /* ZVP_FEAT_HIRES */

/* ============================================================================
 * 安全快门焦距探测与对焦包围原生桥接
 * ========================================================================== */

#if ZVP_FEAT_SAFETY_SHUTTER || ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_ZOOM_LEVER
#if !defined(ZVP_HOST_TEST)
static bool safety_calc_focal_x10(uint32_t numer, uint32_t denom, uint32_t *out_fx10)
{
    if (numer == 0u || denom == 0u || !out_fx10) {
        return false;
    }
    uint32_t fx10 = (uint32_t)(((uint64_t)numer * 10ULL + (uint64_t)(denom / 2u)) /
                               (uint64_t)denom);
    /* 拦截异常瞬态伪读数（如 2.4mm -> fx10=24），E 卡口电子镜头至少 >= 4.0mm */
    if (fx10 < 40u || fx10 > 99990u) {
        return false;
    }
    *out_fx10 = fx10;
    return true;
}
#endif

static int safety_read_lens_focal(uint32_t *out_focal_x10, bool *out_has_electronic)
{
    if (!out_focal_x10 || !out_has_electronic) {
        return -1;
    }
    *out_focal_x10 = 0u;
    *out_has_electronic = false;

#if defined(ZVP_HOST_TEST)
    return 0;
#else
    if (!zvp_hal_sony_ensure_syms()) {
        return -1;
    }
    bool has_widget = zvp_hal_has_widget_get_info();
    bool has_model  = zvp_hal_has_model_get_info();
    if (!has_widget && !has_model) {
        return -1;
    }

    int rec_models[4] = { 0, 0x0F, 0x5A, 0x22 };
    size_t rec_cnt = 0u;
    int cur_id = zvp_hal_still_rec_model_id();
    if (cur_id > 0) {
        rec_models[rec_cnt++] = cur_id;
    }
    static const int k_fallback_models[3] = { 0x0F, 0x5A, 0x22 };
    for (size_t i = 0u; i < 3u; i++) {
        bool dup = false;
        for (size_t j = 0u; j < rec_cnt; j++) {
            if (rec_models[j] == k_fallback_models[i]) {
                dup = true;
                break;
            }
        }
        if (!dup && rec_cnt < 4u) {
            rec_models[rec_cnt++] = k_fallback_models[i];
        }
    }

    int hit_rc = 0;
    int hit_mid = 0;
    int hit_info = 0;
    int hit_via = 0;
    void *hit_p = NULL;
    void *hit_obj = NULL;
    uint8_t hit_valid = 0u;
    uint32_t hit_num = 0u;
    uint32_t hit_den = 0u;
    int got = 0;

    static uint32_t s_cand_logs = 0u;
    /* 仅查询实时取景 ModelCamera/ACT_BarZoom_C (mid=0x0B info=0x8F key=0x3CE/0x3CF)，
     * 禁用 info=0xCC（会在 0x8F 瞬态归零时返回 num=24, den=10 伪焦距 2.4mm）。 */
    for (int pass = 0; pass < 2 && !got; pass++) {
        if ((pass == 0 && !has_widget) || (pass == 1 && !has_model)) {
            continue;
        }
        int rc = 0;
        uint32_t num = 0u;
        uint32_t den = 0u;
        if (zvp_hal_model_query_int_via(pass == 0, ZVP_SONY_MODEL_ZOOMBAR_REC,
                                        ZVP_SONY_INFO_BARZOOM_C_REC,
                                        ZVP_SONY_PKEY_BARZOOM_C_NUMER,
                                        ZVP_SONY_PKEY_BARZOOM_C_DENOM,
                                        &rc, &num, &den) &&
            safety_calc_focal_x10(num, den, out_focal_x10)) {
            *out_has_electronic = true;
            got = 1;
        }
        if (!got && rc != 0 && s_cand_logs < 12u) {
            s_cand_logs++;
            zvp_logf("[safety] lens cand: via=%d mid=0x0B info=0x%X rc=%d num=%u den=%u",
                     pass + 1, ZVP_SONY_INFO_BARZOOM_C_REC, rc, num, den);
        }
        if (got || (rc != 0 && hit_rc == 0)) {
            hit_rc = rc;
            hit_mid = ZVP_SONY_MODEL_ZOOMBAR_REC;
            hit_info = ZVP_SONY_INFO_BARZOOM_C_REC;
            hit_via = pass + 1;
            hit_p = NULL;
            hit_obj = NULL;
            hit_valid = got ? 1u : 0u;
            hit_num = num;
            hit_den = den;
        }
    }

    /* 次选查询 ACT_FocalLength (info=0x53 key=0x24F) */
    for (size_t i = 0u; i < rec_cnt && !got; i++) {
        int mid = rec_models[i];
        for (int pass = 0; pass < 2 && !got; pass++) {
            if ((pass == 0 && !has_widget) || (pass == 1 && !has_model)) {
                continue;
            }
            int rc = 0;
            void *p = NULL;
            void *obj = NULL;
            uint8_t v = 0u;
            uint32_t num = 0u;
            uint32_t den = 0u;
            if (zvp_hal_model_query_focal_obj(pass == 0, mid, ZVP_SONY_INFO_FOCAL_REC,
                                              ZVP_SONY_PKEY_FOCAL_REC,
                                              &rc, &p, &obj, &v, &num, &den) &&
                safety_calc_focal_x10(num, den, out_focal_x10)) {
                *out_has_electronic = true;
                got = 1;
            }
            if (!got && rc != 0 && s_cand_logs < 12u) {
                s_cand_logs++;
                zvp_logf("[safety] lens cand: via=%d mid=0x%X info=0x53 rc=%d p=%p obj=%p v=%u num=%u den=%u",
                         pass + 1, mid, rc, p, obj, (unsigned)v, num, den);
            }
            if (got || (rc != 0 && hit_rc == 0)) {
                hit_rc = rc;
                hit_mid = mid;
                hit_info = ZVP_SONY_INFO_FOCAL_REC;
                hit_via = pass + 1;
                hit_p = p;
                hit_obj = obj;
                hit_valid = v;
                hit_num = num;
                hit_den = den;
            }
        }
    }

    if (!got && has_widget) {
        int rc = 0;
        void *p = NULL;
        void *obj = NULL;
        uint8_t v = 0u;
        uint32_t num = 0u;
        uint32_t den = 0u;
        if (zvp_hal_model_query_focal_obj(true, ZVP_SONY_MODEL_FOCAL_PB, ZVP_SONY_INFO_FOCAL_PB,
                                          ZVP_SONY_PKEY_FOCAL_PB,
                                          &rc, &p, &obj, &v, &num, &den) &&
            v != 0u && safety_calc_focal_x10(num, den, out_focal_x10)) {
            *out_has_electronic = true;
            got = 1;
        }
        if (got || (rc != 0 && hit_rc == 0)) {
            hit_rc = rc;
            hit_mid = ZVP_SONY_MODEL_FOCAL_PB;
            hit_info = ZVP_SONY_INFO_FOCAL_PB;
            hit_via = 1;
            hit_p = p;
            hit_obj = obj;
            hit_valid = v;
            hit_num = num;
            hit_den = den;
        }
    }

    /* 防抖缓存：切换界面或休眠瞬态若 ViewManager 暂返回 rc=0，不丢弃已识电子焦距；仅连续实测无触点 >=4 次才复位 */
    static bool s_cached_elec = false;
    static uint32_t s_cached_fx10 = 0u;
    static uint32_t s_miss_streak = 0u;
    if (got && *out_has_electronic && *out_focal_x10 > 0u) {
        s_cached_elec = true;
        s_cached_fx10 = *out_focal_x10;
        s_miss_streak = 0u;
    } else if (s_cached_elec) {
        if (hit_rc == 0) {
            *out_has_electronic = true;
            *out_focal_x10 = s_cached_fx10;
        } else {
            s_miss_streak++;
            if (s_miss_streak < 4u) {
                *out_has_electronic = true;
                *out_focal_x10 = s_cached_fx10;
            } else {
                s_cached_elec = false;
                s_cached_fx10 = 0u;
            }
        }
    }

    static bool s_logged_once = false;
    static bool s_last_elec = false;
    static int s_last_rc = -1;
    static uint32_t s_last_fx10 = 0u;
    static uint32_t s_obj_dump_logs = 0u;
    bool state_changed = (!s_logged_once || s_last_elec != *out_has_electronic ||
                          s_last_fx10 != *out_focal_x10 || s_last_rc != hit_rc);
    if (state_changed) {
        s_logged_once = true;
        s_last_elec = *out_has_electronic;
        s_last_rc = hit_rc;
        s_last_fx10 = *out_focal_x10;
        zvp_logf("[safety] lens probe: via=%d mid=0x%X info=0x%X rc=%d p=%p obj=%p v=%u num=%u den=%u -> elec=%d fx10=%u",
                 hit_via, hit_mid, hit_info, hit_rc, hit_p, hit_obj,
                 (unsigned)hit_valid, hit_num, hit_den,
                 *out_has_electronic ? 1 : 0, *out_focal_x10);
        if (!got && hit_obj && (uintptr_t)hit_obj >= 0x10000u && s_obj_dump_logs < 4u) {
            s_obj_dump_logs++;
            uint32_t w[20];
            memcpy(w, hit_obj, sizeof(w));
            zvp_logf("[safety] lens obj[00..24]: %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X",
                     w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9]);
            zvp_logf("[safety] lens obj[28..4C]: %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X",
                     w[10], w[11], w[12], w[13], w[14], w[15], w[16], w[17], w[18], w[19]);
        }
    }

    return 0;
#endif
}
#endif /* ZVP_FEAT_SAFETY_SHUTTER || ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_ZOOM_LEVER */

#if ZVP_FEAT_SAFETY_SHUTTER
int zvp_bridge_init_safety_ops(zvp_safety_platform_ops_t *out_ops)
{
    if (!out_ops) {
        return -1;
    }
    memset(out_ops, 0, sizeof(*out_ops));
    out_ops->phys_read       = zvp_hal_phys_read;
    out_ops->phys_write      = zvp_hal_phys_write;
    out_ops->read_lens_focal = safety_read_lens_focal;
    out_ops->log_msg         = zvp_hal_log_msg;
    return 0;
}
#endif

#if (ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET) && !defined(ZVP_HOST_TEST)
/* 公共 BT 遥控快门桥接（ModelStillRec 7/8 直调）：对焦包围与胶片包围共用，
 * 避免重复实现两套快门触发代码。s2_down=true 按下 S2，is_release_edge=true 释放。 */
static int fb_remote_shutter_exec(bool s2_down, bool is_release_edge)
{
    zvp_runtime_set_virtual_shutter(false, false);
    int mid = zvp_hal_still_rec_model_id();
    int native_rc = 0;
    if (is_release_edge) {
        const unsigned long keys[2] = { ZVP_SONY_PKEY_REMOTE_ACT, ZVP_SONY_PKEY_REMOTE_OPT };
        const int vals[2] = { 4, 0 };
        int rc = zvp_hal_model_exec_ints(true, mid, ZVP_SONY_EXEC_REMOTE_REL, 2u, keys, vals, &native_rc);
        zvp_logf("[fb] stopCapture(mid=%d,8,act=4) native_rc=%d rc=%d", mid, native_rc, rc);
        return rc;
    }
    if (s2_down) {
        const unsigned long keys[2] = { ZVP_SONY_PKEY_REMOTE_ACT, ZVP_SONY_PKEY_REMOTE_OPT };
        const int vals[2] = { 4, 0 };
        int rc = zvp_hal_model_exec_ints(true, mid, ZVP_SONY_EXEC_REMOTE_CAP, 2u, keys, vals, &native_rc);
        zvp_logf("[fb] startStillCaptureBT(mid=%d,7,act=4) native_rc=%d rc=%d", mid, native_rc, rc);
        return rc;
    }
    int cap_st = -1;
    bool st_ok = zvp_hal_model_query_int(mid, 0x5A, 0x25Du, &cap_st);
    zvp_logf("[fb] modelS1 precheck mid=%d capStatus=%d(ok=%d)", mid, cap_st, st_ok ? 1 : 0);
    return 0;
}
#endif /* (ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET) && !ZVP_HOST_TEST */

#if ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_ZOOM_LEVER
bool zvp_bridge_read_lens_focus_state(uint32_t *out_focal_x10,
                                      bool *out_has_electronic_lens,
                                      bool *out_focus_mode_valid,
                                      int32_t *out_focus_mode,
                                      bool *out_focus_dist_valid,
                                      int32_t *out_focus_dist,
                                      bool *out_mf_bar_valid,
                                      int32_t *out_mf_bar_val)
{
    uint32_t fx10 = 0u;
    bool has_elec = false;
#if !defined(ZVP_HOST_TEST)
    (void)safety_read_lens_focal(&fx10, &has_elec);
#endif
    if (out_focal_x10) *out_focal_x10 = fx10;
    if (out_has_electronic_lens) *out_has_electronic_lens = has_elec;
    if (out_focus_mode_valid) *out_focus_mode_valid = false;
    if (out_focus_mode) *out_focus_mode = 0;
    if (out_focus_dist_valid) *out_focus_dist_valid = false;
    if (out_focus_dist) *out_focus_dist = 0;
    if (out_mf_bar_valid) *out_mf_bar_valid = false;
    if (out_mf_bar_val) *out_mf_bar_val = 0;

#if !defined(ZVP_HOST_TEST)
    int val = 0;
    if (zvp_hal_model_query_int(ZVP_SONY_MODEL_CAMERA_VIEW, ZVP_SONY_INFO_FOCUS_MODE,
                                ZVP_SONY_PKEY_FOCUS_MODE_CUR, &val)) {
        if (out_focus_mode) *out_focus_mode = val;
        if (out_focus_mode_valid) *out_focus_mode_valid = true;
    }
    if (zvp_hal_model_query_int(ZVP_SONY_MODEL_CAMERA_VIEW, ZVP_SONY_INFO_FOCUS_DIST,
                                ZVP_SONY_PKEY_FOCUS_DIST, &val)) {
        if (out_focus_dist) *out_focus_dist = val;
        if (out_focus_dist_valid) *out_focus_dist_valid = true;
    }
    if (zvp_hal_model_query_int(ZVP_SONY_MODEL_CAMERA_VIEW, ZVP_SONY_INFO_MF_BAR,
                                ZVP_SONY_PKEY_MF_BAR, &val)) {
        if (out_mf_bar_val) *out_mf_bar_val = val;
        if (out_mf_bar_valid) *out_mf_bar_valid = true;
    }
    return true;
#else
    return false;
#endif
}

int zvp_bridge_focus_drive_step(bool near_to_far, int drive_speed, int *out_native_rc)
{
    if (out_native_rc) {
        *out_native_rc = 0;
    }
#if !defined(ZVP_HOST_TEST)
    const int dir_val = near_to_far ? 1 : 0;
    const unsigned long keys[2] = { ZVP_SONY_PKEY_WPH_DRV_VAL, ZVP_SONY_PKEY_WPH_DRV_DIR };
    const int vals[2] = { drive_speed, dir_val };
    int native_rc = 0;
    int rc = zvp_hal_model_exec_ints(true, ZVP_SONY_MODEL_CAMERA_VIEW,
                                     ZVP_SONY_EXEC_WPH_FOCUS_DRV,
                                     2u, keys, vals, &native_rc);
    if (out_native_rc) {
        *out_native_rc = native_rc;
    }
    return rc;
#else
    (void)near_to_far;
    (void)drive_speed;
    return -ENOSYS;
#endif
}
#endif /* ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_ZOOM_LEVER */

#if ZVP_FEAT_FOCUS_BRACKET
#if !defined(ZVP_HOST_TEST)
static int fb_plat_read_lens_info(zvp_fb_lens_info_t *out_info)
{
    if (!out_info) {
        return -EINVAL;
    }
    memset(out_info, 0, sizeof(*out_info));

    out_info->in_playback = zvp_hal_is_playback_open();
    (void)zvp_bridge_read_lens_focus_state(&out_info->focal_x10,
                                           &out_info->has_electronic_lens,
                                           &out_info->focus_mode_valid,
                                           &out_info->focus_mode,
                                           &out_info->focus_dist_valid,
                                           &out_info->focus_dist,
                                           &out_info->mf_bar_valid,
                                           &out_info->mf_bar_val);
    return 0;
}

static int fb_plat_set_focus_mode(int32_t mode)
{
    const unsigned long k = ZVP_SONY_PKEY_FOCUS_MODE_SET;
    const int v = (int)mode;
    int native_rc = 0;
    int rc = zvp_hal_model_exec_ints(true, ZVP_SONY_MODEL_CAMERA_VIEW, ZVP_SONY_EXEC_FOCUS_MODE,
                                     1u, &k, &v, &native_rc);
    zvp_logf("[fb] setFocusMode(11,14) mode=%d native_rc=%d rc=%d", v, native_rc, rc);
    return rc;
}

static int fb_plat_step_focus_start(zvp_fb_focus_method_t method,
                                    zvp_fb_dir_t dir,
                                    uint8_t step_size,
                                    bool *out_needs_stop_pulse,
                                    bool *out_limit_reached,
                                    uint32_t *out_diag_rc)
{
    if (out_needs_stop_pulse) *out_needs_stop_pulse = false;
    if (out_limit_reached) *out_limit_reached = false;
    if (out_diag_rc) *out_diag_rc = 0u;

    int dir_val = (dir == ZVP_FB_DIR_NEAR_TO_FAR) ? 1 : 0;

    if (method == ZVP_FB_METHOD_STEP_FOCUS) {
        zvp_logf("[fb] StepFocus(11,191) unsafe on ZV-E10, fallback to FocusDrive(11,25)");
    }

    int drive_speed = 3;
    uint8_t rep_cnt = 1u;
    zvp_fb_step_profile(step_size, &drive_speed, &rep_cnt);
    int native_rc = 0;
    int rc = zvp_bridge_focus_drive_step(dir == ZVP_FB_DIR_NEAR_TO_FAR, drive_speed, &native_rc);
    if (out_diag_rc) {
        *out_diag_rc = (uint32_t)native_rc;
    }
    zvp_logf("[fb] FocusDrive(11,25) dir=%d spd=%d step=%u rep=%u native_rc=%d rc=%d",
             dir_val, drive_speed, (unsigned)step_size, (unsigned)rep_cnt, native_rc, rc);
    return rc;
}

static int fb_plat_trigger_shutter(zvp_fb_shutter_mode_t mode,
                                   bool s1_down,
                                   bool s2_down,
                                   bool is_release_edge)
{
    if (mode == ZVP_FB_SHUTTER_MODEL_EXEC) {
        return fb_remote_shutter_exec(s2_down, is_release_edge);
    }

    if (is_release_edge) {
        zvp_runtime_set_virtual_shutter(false, false);
        int rc2 = zvp_runtime_inject_input_event(0x15010031u); /* S2 release */
        int rc1 = zvp_runtime_inject_input_event(0x15010021u); /* S1 release */
        if (rc2 != 0 || rc1 != 0) {
            zvp_logf("[fb] inject REL failed rc2=%d rc1=%d", rc2, rc1);
        }
        return 0;
    }
    if (s2_down) {
        zvp_runtime_set_virtual_shutter(true, true);
        int rc = zvp_runtime_inject_input_event(0x15010032u); /* S2 press */
        if (rc != 0) {
            zvp_runtime_set_virtual_shutter(true, false);
            zvp_logf("[fb] inject S2 failed rc=%d", rc);
        }
        return rc;
    }
    if (s1_down) {
        zvp_runtime_set_virtual_shutter(true, false);
        int rc = zvp_runtime_inject_input_event(0x15010022u); /* S1 press */
        if (rc != 0) {
            zvp_runtime_set_virtual_shutter(false, false);
            zvp_logf("[fb] inject S1 failed rc=%d", rc);
        }
        return rc;
    }
    return 0;
}
#endif /* !ZVP_HOST_TEST */

int zvp_bridge_init_fb_ops(zvp_fb_platform_ops_t *out_ops)
{
    if (!out_ops) {
        return -1;
    }
    memset(out_ops, 0, sizeof(*out_ops));
#if !defined(ZVP_HOST_TEST)
    out_ops->read_lens_info      = fb_plat_read_lens_info;
    out_ops->set_focus_mode      = fb_plat_set_focus_mode;
    out_ops->step_focus_start    = fb_plat_step_focus_start;
    out_ops->step_focus_stop     = NULL;
    out_ops->trigger_shutter     = fb_plat_trigger_shutter;
    out_ops->get_write_still_seq = zvp_runtime_get_write_still_seq;
    out_ops->get_exposure_seq    = zvp_runtime_get_exposure_seq;
    out_ops->log_msg             = zvp_hal_log_msg;
#endif
    return 0;
}
#endif /* ZVP_FEAT_FOCUS_BRACKET */

#if ZVP_FEAT_FILM_BRACKET
#if !defined(ZVP_HOST_TEST)
static int fbrk_plat_apply_temp_slot(int sel)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) {
        return -1;
    }
    return zvp_lut_apply_temp_slot(&rt->lut, sel);
}

static int fbrk_plat_restore_active_slot(void)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) {
        return -1;
    }
    return zvp_lut_restore_active_slot(&rt->lut);
}

static int fbrk_plat_get_active_sel(void)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) {
        return 0;
    }
    return (int)rt->lut.active_sel;
}

static int fbrk_plat_trigger_shutter(bool s1_down, bool s2_down, bool is_release_edge)
{
    (void)s1_down; /* 胶片包围补拍仅需要 S2 遥控曝光 */
    return fb_remote_shutter_exec(s2_down, is_release_edge);
}

static uint32_t fbrk_plat_get_live_hits(void)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) {
        return 0u;
    }
    return zvp_lut_get_live_hits(&rt->lut);
}

static bool fbrk_plat_is_playback_open(void)
{
    return zvp_hal_is_playback_open();
}

static bool fbrk_plat_is_movie_recording(void)
{
    return zvp_hal_is_movie_recording();
}

static bool fbrk_plat_is_focus_bracket_running(void)
{
#if ZVP_FEAT_FOCUS_BRACKET
    zvp_runtime_t *rt = zvp_runtime_get();
    return rt ? zvp_fb_is_running(&rt->fb) : false;
#else
    return false;
#endif
}
#endif /* !ZVP_HOST_TEST */

int zvp_bridge_init_fbracket_ops(zvp_fbrk_platform_ops_t *out_ops)
{
    if (!out_ops) {
        return -1;
    }
    memset(out_ops, 0, sizeof(*out_ops));
#if !defined(ZVP_HOST_TEST)
    out_ops->apply_temp_slot           = fbrk_plat_apply_temp_slot;
    out_ops->restore_active_slot       = fbrk_plat_restore_active_slot;
    out_ops->get_active_sel            = fbrk_plat_get_active_sel;
    out_ops->trigger_shutter           = fbrk_plat_trigger_shutter;
    out_ops->get_write_still_seq       = zvp_runtime_get_write_still_seq;
    out_ops->get_exposure_seq          = zvp_runtime_get_exposure_seq;
    out_ops->get_live_hits             = fbrk_plat_get_live_hits;
    out_ops->is_playback_open          = fbrk_plat_is_playback_open;
    out_ops->is_movie_recording        = fbrk_plat_is_movie_recording;
    out_ops->is_focus_bracket_running  = fbrk_plat_is_focus_bracket_running;
    out_ops->log_msg                   = zvp_hal_log_msg;
#endif
    return 0;
}
#endif /* ZVP_FEAT_FILM_BRACKET */

#if ZVP_FEAT_DOUBLE_EXP
#if !defined(ZVP_HOST_TEST)
extern void zvp_ui_dexp_ghost_detach(void);
extern int  zvp_hw_list_dexp_jpgs(char (*out_paths)[ZVP_DEXP_PATH_MAX], int max_cnt);
extern int  zvp_hw_jpg_decode_rgb(const uint8_t *jpg, size_t jpg_len,
                                  int out_max_w, int out_max_h,
                                  uint8_t **out_rgb, int *out_w, int *out_h);
extern int  zvp_hw_jpg_encode_rgb(const uint8_t *rgb, int w, int h, int quality,
                                  const uint8_t *app1, size_t app1_len,
                                  uint8_t **out_jpg, size_t *out_len);
extern int  zvp_hw_jpg_blend_uyvy(const uint8_t *jpg1, size_t len1,
                                  const uint8_t *jpg2, size_t len2,
                                  int quality,
                                  const uint8_t *app1, size_t app1_len,
                                  int (*blend_fn)(uint8_t *dst_uyvy, const uint8_t *src_uyvy,
                                                  int w, int h, void *ctx),
                                  void *ctx,
                                  uint8_t **out_jpg, size_t *out_len);

static bool dexp_plat_is_focus_bracket_running(void)
{
#if ZVP_FEAT_FOCUS_BRACKET
    zvp_runtime_t *rt = zvp_runtime_get();
    return rt ? zvp_fb_is_running(&rt->fb) : false;
#else
    return false;
#endif
}

static bool dexp_plat_is_film_bracket_active(void)
{
#if ZVP_FEAT_FILM_BRACKET
    zvp_runtime_t *rt = zvp_runtime_get();
    return rt ? zvp_fbrk_is_active(&rt->fbrk) : false;
#else
    return false;
#endif
}

static bool dexp_plat_is_pose_active(void)
{
#if ZVP_FEAT_POSE_GUIDE
    zvp_runtime_t *rt = zvp_runtime_get();
    return rt ? zvp_pose_is_active(&rt->pose) : false;
#else
    return false;
#endif
}

static void *dexp_plat_alloc(size_t size)
{
    return malloc(size);
}

static void dexp_plat_free(void *ptr)
{
    free(ptr);
}

static void dexp_plat_log(const char *msg)
{
    if (msg) {
        zvp_logf("%s", msg);
    }
}
#endif /* !ZVP_HOST_TEST */

int zvp_bridge_init_dexp_ops(zvp_dexp_platform_ops_t *out_ops)
{
    if (!out_ops) {
        return -1;
    }
    memset(out_ops, 0, sizeof(*out_ops));
#if !defined(ZVP_HOST_TEST)
    out_ops->read_sd_range            = zvp_hal_read_sd_range;
    out_ops->write_sd_file            = zvp_hal_write_sd_file;
    out_ops->mkdir                    = zvp_hal_fsys_mkdir;
    out_ops->file_exists              = zvp_hal_file_exists;
    out_ops->get_write_still_seq      = zvp_runtime_get_write_still_seq;
    out_ops->take_noted_jpg           = zvp_dexp_take_noted_jpg;
    out_ops->is_playback_open         = zvp_hal_is_playback_open;
    out_ops->is_movie_recording       = zvp_hal_is_movie_recording;
    out_ops->is_focus_bracket_running = dexp_plat_is_focus_bracket_running;
    out_ops->is_film_bracket_active   = dexp_plat_is_film_bracket_active;
    out_ops->is_pose_active           = dexp_plat_is_pose_active;
    out_ops->alloc                    = dexp_plat_alloc;
    out_ops->free                     = dexp_plat_free;
    out_ops->scan_jpeg_offsets        = zvp_hal_scan_sd_jpeg_offsets;
    out_ops->before_ghost_free        = zvp_ui_dexp_ghost_detach;
    out_ops->list_jpgs                = zvp_hw_list_dexp_jpgs;
    out_ops->hw_decode_jpg_rgb        = zvp_hw_jpg_decode_rgb;
    out_ops->hw_encode_jpg_rgb        = zvp_hw_jpg_encode_rgb;
    out_ops->hw_blend_jpg_uyvy        = zvp_hw_jpg_blend_uyvy;
    out_ops->log_msg                  = dexp_plat_log;
#endif
    return 0;
}
#endif /* ZVP_FEAT_DOUBLE_EXP */

#if ZVP_FEAT_POSE_GUIDE
#if !defined(ZVP_HOST_TEST)
extern void zvp_ui_pose_overlay_detach(void);

static bool pose_plat_is_dexp_active(void)
{
#if ZVP_FEAT_DOUBLE_EXP
    zvp_runtime_t *rt = zvp_runtime_get();
    return rt ? zvp_dexp_is_active(&rt->dexp) : false;
#else
    return false;
#endif
}

static void *pose_plat_alloc(size_t size)
{
    return malloc(size);
}

static void pose_plat_free(void *ptr)
{
    free(ptr);
}

static void pose_plat_log(const char *msg)
{
    if (msg) {
        zvp_logf("%s", msg);
    }
}
#endif /* !ZVP_HOST_TEST */

int zvp_bridge_init_pose_ops(zvp_pose_platform_ops_t *out_ops)
{
    if (!out_ops) {
        return -1;
    }
    memset(out_ops, 0, sizeof(*out_ops));
#if !defined(ZVP_HOST_TEST)
    out_ops->scan_sd_poses         = zvp_hal_scan_sd_poses;
    out_ops->read_sd_range         = zvp_hal_read_sd_range;
    out_ops->is_dexp_active        = pose_plat_is_dexp_active;
    out_ops->is_movie_recording    = zvp_hal_is_movie_recording;
    out_ops->read_orientation_exif = zvp_hal_read_camera_orientation;
    out_ops->alloc                 = pose_plat_alloc;
    out_ops->free            = pose_plat_free;
    out_ops->before_buf_free = zvp_ui_pose_overlay_detach;
    out_ops->log_msg         = pose_plat_log;
#endif
    return 0;
}
#endif /* ZVP_FEAT_POSE_GUIDE */

#if ZVP_FEAT_ZOOM_LEVER
/* ============================================================================
 * 虚拟模式拨盘：直接复用原厂曝光模式读写（不驱动原厂选择器界面、不写 Backup）
 * viewUnified2.so (FW 2.03):
 *   0x0044121c CmnViewModelWrpCameraExposureMode::getExposureModeActVal()（导出）
 *              getModelInfo(11, 15) -> ParamList[300] -> raw，读取失败返回 0
 *   0x004412b0 同类相邻的未导出 setter(int raw)，原厂曝光模式选择器使用：
 *              requestModelExecute(11, 16, {298: raw}) 后尾调用
 *              CmnViewBigModelUtil 刷新 (0x0044ad08)
 * 两个函数整体字节签名均须与 FW 2.03 完全一致才启用，否则拨盘保持不可用。
 * 上游 fork 直接用 dlsym/bright_find_sym 调原厂模块；本仓已迁到 src/hal，
 * 故这里改用 zvp_hal_find_module_base / zvp_hal_find_sym 解析同一批符号。
 * ========================================================================== */
#define ZVP_EXPMODE_GETTER_OFF 0x0044121Cu
#define ZVP_EXPMODE_SETTER_OFF 0x004412B0u
#define ZVP_EXPMODE_RAW_MIN    1  /* P */
#define ZVP_EXPMODE_RAW_MAX    4  /* M：只写已验证的 P/A/S/M */
#define ZVP_SHOOT_CATEGORY_BKID 0x01071D27
#define ZVP_PP_FUNCTION_ID      345
#define ZVP_PP_STOCK_OFF        10

typedef int    (*zvp_dial_fn_expmode_get_t)(void *self);
typedef void   (*zvp_dial_fn_expmode_set_t)(int raw);
typedef int    (*zvp_dial_fn_view_flag_t)(void);
typedef void   (*zvp_dial_fn_pp_get_t)(void *manager, int func_id, int *value_id);
typedef void   (*zvp_dial_fn_pp_set_t)(void *manager, int func_id, int value_id);
typedef void  *(*zvp_dial_fn_wrap_ctor_t)(void *self);
typedef void  *(*zvp_dial_fn_wrap_dtor_t)(void *self);
typedef int    (*zvp_dial_fn_wrap_is_rec_t)(void *self, void *view_product);
typedef int    (*zvp_dial_fn_mwrap_bk_read_t)(int bkid, void *buf);
typedef void   (*zvp_dial_fn_shoot_commit_t)(void *self, int item);
typedef void   (*zvp_dial_fn_emit_key_t)(uint32_t, const uint32_t *);

static const uint8_t k_expmode_getter_sig[64] = {
    0x90u, 0xb5u, 0x87u, 0xb0u, 0x00u, 0xafu, 0x00u, 0x21u, 0x38u, 0x1du, 0x4au, 0xf5u,
    0xfcu, 0xeeu, 0x0bu, 0x20u, 0x0fu, 0x21u, 0x3au, 0x1du, 0x00u, 0x23u, 0x4au, 0xf5u,
    0x2cu, 0xebu, 0x40u, 0xb1u, 0x38u, 0x1du, 0x4fu, 0xf4u, 0x96u, 0x71u, 0x4fu, 0xf5u,
    0x87u, 0xfcu, 0x04u, 0x46u, 0x10u, 0xb1u, 0x4fu, 0xf5u, 0x7fu, 0xfcu, 0x04u, 0x46u,
    0x38u, 0x1du, 0x4au, 0xf5u, 0x18u, 0xebu, 0x20u, 0x46u, 0x07u, 0xf1u, 0x1cu, 0x07u,
    0xbdu, 0x46u, 0x90u, 0xbdu,
};

static const uint8_t k_expmode_setter_sig[70] = {
    0x2du, 0xe9u, 0xf0u, 0x41u, 0x05u, 0x46u, 0x00u, 0xafu, 0x14u, 0x20u, 0x45u, 0xf5u,
    0xf8u, 0xecu, 0x00u, 0x21u, 0x04u, 0x46u, 0x4au, 0xf5u, 0xaeu, 0xeeu, 0x14u, 0x20u,
    0x45u, 0xf5u, 0xf0u, 0xecu, 0x29u, 0x46u, 0x06u, 0x46u, 0x4fu, 0xf5u, 0x1au, 0xfcu,
    0x20u, 0x46u, 0x32u, 0x46u, 0x4fu, 0xf4u, 0x95u, 0x71u, 0x4au, 0xf5u, 0x12u, 0xe9u,
    0x0bu, 0x20u, 0x10u, 0x21u, 0x22u, 0x46u, 0x46u, 0xf5u, 0x2au, 0xecu, 0x4au, 0xf5u,
    0x34u, 0xe9u, 0xbdu, 0xe8u, 0xf0u, 0x41u, 0x09u, 0xf0u, 0x09u, 0xbdu,
};

/*
 * 原厂 Shoot Mode 提交 viewUnified2 +0x006dec6c(this, item)。this 不使用，按菜单项号
 * 分支（跳转表 +0x6dec9e）。照片项 4/5/6/7 = P/A/S/M：Bkup_Write(0x010708bf, 2/3/4/5)
 * 后 viewManagerIf::openView(0xc3, 0x20000003..6)。ViewStlrec 把打开参数存进
 * +0x354，左上角模式图标按它选择，所以只调 setter 时图标与该备份停在旧档位。
 * QEMU r123：setter 到 S 后调用 item 6，0x010708bf 19→4，照片视图重开，左上角
 * P→S，原厂 getter 仍读回 S，插件在重开后的视图中继续工作。
 */
#define ZVP_SHOOT_COMMIT_OFF   0x006DEC6Cu
#define ZVP_REC_MODE_BKID      0x010708BF
#define ZVP_STILL_ITEM_BASE    3   /* item = 3 + raw（P=4 … M=7） */
#define ZVP_STILL_REC_BASE     1   /* 0x010708bf = 1 + raw（P=2 … M=5） */
/* 菜单项 0xc = Intelligent Auto：Bkup_Write(0x010708bf, 1)、writeBackup(0x01070a5e, 6)、
 * openView(0xc3, 0x20000001)。QEMU r131：备份 5→1，左上角为 iAuto 图标，getter 仍读回 M。 */
#define ZVP_STILL_ITEM_IAUTO   0x0c
#define ZVP_STILL_REC_IAUTO    1u
/* Movie Shoot Mode items 0x25 through 0x28 share raw P/A/S/M.
 * Item 0x29 writes rec mode 40 and reopens view 0x7b with 0x20000012. */
#define ZVP_MOVIE_ITEM_BASE    0x24
#define ZVP_MOVIE_ITEM_IAUTO   0x29
#define ZVP_MOVIE_REC_IAUTO    40u
/* Movie exposure backup: items 0x25..0x28 write 1..4 into it. Every other stock path
 * that puts movie into Intelligent Auto first stores 6 there with BackupManager::
 * Bkup_Write, then rec mode 40 and openView(0x7b, 0x20000012). */
#define ZVP_MOVIE_EXP_BKID     0x01070314u
#define ZVP_MOVIE_EXP_IAUTO    6u

static const uint8_t k_shoot_commit_sig[20] = {
    0xb0u, 0xb5u, 0x84u, 0xb0u, 0x00u, 0xafu, 0x0cu, 0x46u, 0xffu, 0xf7u,
    0xd0u, 0xffu, 0x38u, 0x1du, 0x00u, 0x25u, 0xfdu, 0x73u, 0xbdu, 0x73u,
};

/* FW 2.03 的 CmnViewProcessDataMgr 虚表 get/set 槽。两者均按功能 ID 转发。 */
static const uint8_t k_pp_get_sig[] = {
    0x98, 0xb5, 0x00, 0xaf, 0x14, 0x46, 0xff, 0xf7, 0x5b, 0xfe, 0x20, 0xb1,
    0x03, 0x68, 0x21, 0x46, 0x5b, 0x69, 0x98, 0x47, 0x98, 0xbd, 0x98, 0xbd,
};
static const uint8_t k_pp_set_sig[] = {
    0x98, 0xb5, 0x00, 0xaf, 0x14, 0x46, 0xff, 0xf7, 0x68, 0xff, 0x20, 0xb1,
    0x03, 0x68, 0x21, 0x46, 0x1b, 0x6e, 0x98, 0x47, 0x98, 0xbd, 0x98, 0xbd,
};

static struct {
    bool                       probed;
    zvp_dial_fn_expmode_get_t  get;
    zvp_dial_fn_expmode_set_t  set;
    /* CmnForUseMultipleViewStatus 静态状态位读取（只读全局标志，无参数） */
    zvp_dial_fn_view_flag_t    menu;
    zvp_dial_fn_view_flag_t    fn_menu;
    zvp_dial_fn_view_flag_t    qnavi_menu;
    zvp_dial_fn_view_flag_t    pb;
    zvp_dial_fn_view_flag_t    pb_open;
    zvp_dial_fn_view_flag_t    movie_mode;
    zvp_dial_fn_view_flag_t    movie_running;
    zvp_dial_fn_wrap_ctor_t    wrap_ctor;
    zvp_dial_fn_wrap_dtor_t    wrap_dtor;
    zvp_dial_fn_wrap_is_rec_t  is_rec;
    zvp_dial_fn_mwrap_bk_read_t read_category;
    zvp_dial_fn_wrap_ctor_t    pp_ctor;
    zvp_dial_fn_wrap_dtor_t    pp_dtor;
    const uintptr_t           *pp_vtable;
    zvp_dial_fn_pp_get_t       pp_get;
    zvp_dial_fn_pp_set_t       pp_set;
    zvp_dial_fn_shoot_commit_t shoot_commit;
    zvp_dial_fn_emit_key_t     emit_key;
} s_expmode;

static void expmode_resolve(void)
{
    if (s_expmode.probed) {
        return;
    }
    s_expmode.probed = true;

    static const char k_vu2[] = "/usr/lib/viewUnified2.so";
    uintptr_t vb = zvp_hal_find_module_base("viewUnified2.so");
    void *getter = zvp_hal_find_sym(
        "_ZN33CmnViewModelWrpCameraExposureMode21getExposureModeActValEv", k_vu2);
    /* 导出 getter 必须正好落在 FW 2.03 偏移处，用它确认模块基址后才信任相邻的未导出 setter */
    bool base_ok = vb != 0u && getter == (void *)(vb + ZVP_EXPMODE_GETTER_OFF + 1u);
    bool get_sig = base_ok && memcmp((const void *)(vb + ZVP_EXPMODE_GETTER_OFF),
                                     k_expmode_getter_sig, sizeof(k_expmode_getter_sig)) == 0;
    bool set_sig = base_ok && memcmp((const void *)(vb + ZVP_EXPMODE_SETTER_OFF),
                                     k_expmode_setter_sig, sizeof(k_expmode_setter_sig)) == 0;
    if (get_sig && set_sig) {
        s_expmode.get = (zvp_dial_fn_expmode_get_t)getter;
        s_expmode.set = (zvp_dial_fn_expmode_set_t)(vb + ZVP_EXPMODE_SETTER_OFF + 1u); /* Thumb */

        /* FW 2.03 center-button event producer. Check the whole helper and its
         * literal, including the call to the original input filter. */
        const uint8_t *emit = (const uint8_t *)(vb + 0x428d50u);
        uint32_t signature = 2166136261u;
        for (unsigned i = 0; i < 96; ++i) signature = (signature ^ emit[i]) * 16777619u;
        if (signature == 0xb0b2bb41u)
            s_expmode.emit_key = (zvp_dial_fn_emit_key_t)(vb + 0x428d51u);

        void *category = zvp_hal_find_sym("_ZN21CmnViewModelIfWrapper10backupReadEiPv", k_vu2);
        if (category == (void *)(vb + 0x6c9127u)) {
            s_expmode.read_category = (zvp_dial_fn_mwrap_bk_read_t)category;
        }
        if (memcmp((const void *)(vb + ZVP_SHOOT_COMMIT_OFF), k_shoot_commit_sig,
                   sizeof(k_shoot_commit_sig)) == 0) {
            s_expmode.shoot_commit = (zvp_dial_fn_shoot_commit_t)(vb + ZVP_SHOOT_COMMIT_OFF + 1u); /* Thumb */
        }
        void *ctor = zvp_hal_find_sym("_ZN24CmnViewRemoteDataMgrUtilC1Ev", k_vu2);
        void *dtor = zvp_hal_find_sym("_ZN24CmnViewRemoteDataMgrUtilD1Ev", k_vu2);
        if (ctor == (void *)(vb + 0x5cf939u) && dtor == (void *)(vb + 0x5cf8e1u) &&
            memcmp((const void *)(vb + 0x48dae8u), k_pp_get_sig, sizeof(k_pp_get_sig)) == 0 &&
            memcmp((const void *)(vb + 0x48d8ceu), k_pp_set_sig, sizeof(k_pp_set_sig)) == 0) {
            s_expmode.pp_ctor = (zvp_dial_fn_wrap_ctor_t)ctor;
            s_expmode.pp_dtor = (zvp_dial_fn_wrap_dtor_t)dtor;
            s_expmode.pp_vtable = (const uintptr_t *)(vb + 0xbaf6b8u);
            s_expmode.pp_get = (zvp_dial_fn_pp_get_t)(vb + 0x48dae9u);
            s_expmode.pp_set = (zvp_dial_fn_pp_set_t)(vb + 0x48d8cfu);
        }
    }

    s_expmode.menu = (zvp_dial_fn_view_flag_t)zvp_hal_find_sym(
        "_ZN27CmnForUseMultipleViewStatus22getMenuExistenceStatusEv", k_vu2);
    s_expmode.fn_menu = (zvp_dial_fn_view_flag_t)zvp_hal_find_sym(
        "_ZN27CmnForUseMultipleViewStatus24getFnMenuExistenceStatusEv", k_vu2);
    s_expmode.qnavi_menu = (zvp_dial_fn_view_flag_t)zvp_hal_find_sym(
        "_ZN27CmnForUseMultipleViewStatus27getQNaviMenuExistenceStatusEv", k_vu2);
    s_expmode.pb = (zvp_dial_fn_view_flag_t)zvp_hal_find_sym(
        "_ZN27CmnForUseMultipleViewStatus20getPbExistenceStatusEv", k_vu2);
    s_expmode.pb_open = (zvp_dial_fn_view_flag_t)zvp_hal_find_sym(
        "_ZN18WrapperSettingUtil14isPlaybackOpenEv", k_vu2);
    s_expmode.movie_mode = (zvp_dial_fn_view_flag_t)zvp_hal_find_sym(
        "_ZN27CmnForUseMultipleViewStatus18getMovieModeStatusEv", k_vu2);
    s_expmode.movie_running = (zvp_dial_fn_view_flag_t)zvp_hal_find_sym(
        "_ZN27CmnForUseMultipleViewStatus21getMovieRunningStatusEv", k_vu2);
    s_expmode.wrap_ctor = (zvp_dial_fn_wrap_ctor_t)zvp_hal_find_sym(
        "_ZN18WrapperSettingUtilC1Ev", k_vu2);
    s_expmode.wrap_dtor = (zvp_dial_fn_wrap_dtor_t)zvp_hal_find_sym(
        "_ZN18WrapperSettingUtilD1Ev", k_vu2);
    s_expmode.is_rec = (zvp_dial_fn_wrap_is_rec_t)zvp_hal_find_sym(
        "_ZN18WrapperSettingUtil16isMovieRecordingEP15ViewBaseProduct", k_vu2);

    zvp_logf("[mode_dial] stock exposure model vb=0x%08x getter=%p base=%d sig_get=%d sig_set=%d "
             "menu=%d fn=%d qn=%d pb=%d pbo=%d mv=%d run=%d rec=%d category=%d pp=%d commit=%d",
             (unsigned)vb, getter, base_ok ? 1 : 0, get_sig ? 1 : 0, set_sig ? 1 : 0,
             s_expmode.menu != NULL, s_expmode.fn_menu != NULL, s_expmode.qnavi_menu != NULL,
             s_expmode.pb != NULL, s_expmode.pb_open != NULL, s_expmode.movie_mode != NULL,
             s_expmode.movie_running != NULL,
             s_expmode.wrap_ctor && s_expmode.wrap_dtor && s_expmode.is_rec,
             s_expmode.read_category != NULL, s_expmode.pp_ctor != NULL,
             s_expmode.shoot_commit != NULL);
}

bool zvp_bridge_center_replay_available(void)
{
    expmode_resolve();
    return s_expmode.emit_key != NULL;
}

void zvp_bridge_replay_center_press(void)
{
    /* Called synchronously from the original center release callback only.
     * Never retain Sony Event objects or call the filter from the UI ticker. */
    const uint32_t parameter = 0;
    if (s_expmode.emit_key) s_expmode.emit_key(ZVP_EV_ENTER_PRESS, &parameter);
}

bool zvp_bridge_exp_mode_available(void)
{
    expmode_resolve();
    return s_expmode.get != NULL && s_expmode.set != NULL &&
           s_expmode.menu != NULL && s_expmode.fn_menu != NULL &&
           s_expmode.qnavi_menu != NULL && s_expmode.pb != NULL &&
           s_expmode.movie_mode != NULL && s_expmode.movie_running != NULL &&
           s_expmode.read_category != NULL;
}

bool zvp_bridge_exp_mode_read(int32_t *out_raw)
{
    expmode_resolve();
    if (!s_expmode.get || !out_raw) {
        return false;
    }
    int raw = s_expmode.get(NULL); /* 不使用 this */
    if (raw == 0) {
        return false;
    }
    *out_raw = (int32_t)raw;
    return true;
}

bool zvp_bridge_exp_mode_apply(int32_t raw)
{
    expmode_resolve();
    if (!s_expmode.set || raw < ZVP_EXPMODE_RAW_MIN || raw > ZVP_EXPMODE_RAW_MAX) {
        return false;
    }
    s_expmode.set((int)raw);
    return true;
}

int zvp_bridge_shoot_pasm_commit(uint8_t category, int32_t raw)
{
    uint8_t current;
    if (!zvp_bridge_shoot_auto_available() || !zvp_bridge_shoot_category_read(&current) ||
        current != category || (category != ZVP_DIAL_CATEGORY_STILL && category != ZVP_DIAL_CATEGORY_MOVIE) ||
        raw < ZVP_EXPMODE_RAW_MIN || raw > ZVP_EXPMODE_RAW_MAX) {
        return -1;
    }
    uint32_t rec = UINT32_MAX;
    if (s_expmode.read_category(ZVP_REC_MODE_BKID, &rec) != 0) {
        return -1;
    }
    if (category == ZVP_DIAL_CATEGORY_STILL && (rec & 0xffu) == (uint32_t)(ZVP_STILL_REC_BASE + raw)) {
        return 0; /* 原厂照片档位已是目标：不重开视图 */
    }
    int base = category == ZVP_DIAL_CATEGORY_STILL ? ZVP_STILL_ITEM_BASE : ZVP_MOVIE_ITEM_BASE;
    s_expmode.shoot_commit(NULL, base + (int)raw);
    return 1;
}

bool zvp_bridge_shoot_auto_available(void)
{
    expmode_resolve();
    return s_expmode.shoot_commit != NULL && s_expmode.read_category != NULL;
}

/* 0x010708bf identifies the stock AUTO view while the exposure model is restarting. */
bool zvp_bridge_shoot_iauto_read(uint8_t category, bool *out_iauto)
{
    uint8_t current;
    uint32_t rec = UINT32_MAX;
    if (!out_iauto || !zvp_bridge_shoot_category_read(&current) || current != category ||
        s_expmode.read_category(ZVP_REC_MODE_BKID, &rec) != 0) {
        return false;
    }
    rec &= 0xffu;
    *out_iauto = (category == ZVP_DIAL_CATEGORY_STILL && rec == ZVP_STILL_REC_IAUTO) ||
                 (category == ZVP_DIAL_CATEGORY_MOVIE && rec == ZVP_MOVIE_REC_IAUTO);
    return true;
}

int zvp_bridge_shoot_auto_commit(uint8_t category)
{
    bool iauto;
    if ((category != ZVP_DIAL_CATEGORY_STILL && category != ZVP_DIAL_CATEGORY_MOVIE) ||
        !zvp_bridge_shoot_auto_available() || !zvp_bridge_shoot_iauto_read(category, &iauto)) {
        return -1;
    }
    if (iauto) {
        return 0;
    }
    if (category == ZVP_DIAL_CATEGORY_MOVIE) {
        /* Same write, value and order as the stock movie iAuto paths (see ZVP_MOVIE_EXP_BKID). */
        uint8_t exp = 0xffu;
        if (!zvp_hal_sony_ensure_syms() || !movie_read_u8(ZVP_MOVIE_EXP_BKID, true, &exp)) {
            return -1;
        }
        if (exp != ZVP_MOVIE_EXP_IAUTO) {
            int rc = movie_write_entry(ZVP_MOVIE_EXP_BKID, 0u, ZVP_MOVIE_EXP_IAUTO, true, false);
            zvp_logf("[mode_dial] movie exposure backup %u -> %u rc=%d", (unsigned)exp,
                     (unsigned)ZVP_MOVIE_EXP_IAUTO, rc);
            if (rc != 0) {
                return -1;
            }
        }
    }
    int item = category == ZVP_DIAL_CATEGORY_STILL ? ZVP_STILL_ITEM_IAUTO : ZVP_MOVIE_ITEM_IAUTO;
    s_expmode.shoot_commit(NULL, item);
    return 1;
}

bool zvp_bridge_shoot_category_read(uint8_t *out_category)
{
    expmode_resolve();
    uint32_t value = UINT32_MAX;
    if (!out_category || !s_expmode.read_category) {
        return false;
    }
    int rc = s_expmode.read_category(ZVP_SHOOT_CATEGORY_BKID, &value);
    uint8_t low = (uint8_t)(value & 0xffu);
    if (rc != 0 || low > 2u) {
        static int s_last_rc = 0;
        static uint32_t s_last_val = 0u;
        static bool s_logged = false;
        if (!s_logged || s_last_rc != rc || s_last_val != value) {
            s_logged = true;
            s_last_rc = rc;
            s_last_val = value;
            zvp_logf("[mode_dial] category bk read failed: bkid=0x%08x rc=%d val=0x%08x",
                     (unsigned)ZVP_SHOOT_CATEGORY_BKID, rc, (unsigned)value);
        }
        return false;
    }
    *out_category = (uint8_t)(low + ZVP_DIAL_CATEGORY_STILL);
    return true;
}

static void *mode_dial_pp_manager(void)
{
    expmode_resolve();
    if (!s_expmode.pp_ctor) {
        return NULL;
    }
    /* 原厂工具的 +4 保存进程级 manager，析构只清理工具自己的容器。 */
    _Alignas(8) uint8_t util[256] = {0};
    void *manager = NULL;
    s_expmode.pp_ctor(util);
    memcpy(&manager, util + 4u, sizeof(manager));
    s_expmode.pp_dtor(util);

    const uintptr_t *vtable = NULL;
    if (manager) {
        memcpy(&vtable, manager, sizeof(vtable));
    }
    if (vtable != s_expmode.pp_vtable ||
        vtable[3] != (uintptr_t)s_expmode.pp_get ||
        vtable[17] != (uintptr_t)s_expmode.pp_set) {
        return NULL;
    }
    return manager;
}

bool zvp_bridge_picture_profile_read(int *out_pp)
{
    void *manager = out_pp ? mode_dial_pp_manager() : NULL;
    if (!manager) {
        return false;
    }
    int value = -1;
    s_expmode.pp_get(manager, ZVP_PP_FUNCTION_ID, &value);
    if (value < 0 || value > ZVP_PP_STOCK_OFF) {
        return false;
    }
    *out_pp = value == ZVP_PP_STOCK_OFF ? ZVP_DIAL_PP_OFF : value + 1;
    return true;
}

/* 按功能 ID 读取 PP 子项值（影像元数据 sidecar 用）。
 * 已标定 fid：347=Gamma、356=饱和度、357=色彩相位、365=色彩模式、
 * 367..372=色彩浓度 R/G/B/C/M/Y。 */
bool zvp_bridge_pp_value_read(int func_id, int *out_value)
{
    if (!out_value || func_id < 0 || func_id > 745) {
        return false;
    }
    void *manager = mode_dial_pp_manager();
    if (!manager) {
        return false;
    }
    int value = -1;
    s_expmode.pp_get(manager, func_id, &value);
    if (value < 0) {
        return false;
    }
    *out_value = value;
    return true;
}

bool zvp_bridge_picture_profile_apply(int pp)
{
    void *manager = pp >= ZVP_DIAL_PP_OFF && pp <= ZVP_DIAL_PP_MAX
                    ? mode_dial_pp_manager() : NULL;
    if (!manager) {
        return false;
    }
    int value = pp == ZVP_DIAL_PP_OFF ? ZVP_PP_STOCK_OFF : pp - 1;
    s_expmode.pp_set(manager, ZVP_PP_FUNCTION_ID, value);
    return true; /* 生效由驱动另行读回 */
}

void zvp_bridge_read_shoot_state(zvp_shoot_state_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    expmode_resolve();
    out->valid = s_expmode.menu && s_expmode.pb && s_expmode.movie_mode && s_expmode.movie_running;
    out->camera_menu = (s_expmode.menu && s_expmode.menu()) ||
                       (s_expmode.fn_menu && s_expmode.fn_menu()) ||
                       (s_expmode.qnavi_menu && s_expmode.qnavi_menu());
    out->playback = (s_expmode.pb && s_expmode.pb()) ||
                    (s_expmode.pb_open && s_expmode.pb_open());
    out->movie_mode = s_expmode.movie_mode && s_expmode.movie_mode();
    out->recording = s_expmode.movie_running && s_expmode.movie_running();
    if (!out->recording && s_expmode.wrap_ctor && s_expmode.wrap_dtor && s_expmode.is_rec) {
        uint8_t util_buf[32];
        memset(util_buf, 0, sizeof(util_buf));
        s_expmode.wrap_ctor(util_buf);
        out->recording = s_expmode.is_rec(util_buf, NULL) != 0;
        s_expmode.wrap_dtor(util_buf);
    }
}

bool zvp_bridge_is_movie_mode(void)
{
    expmode_resolve();
    return s_expmode.movie_mode && s_expmode.movie_mode();
}
#endif /* ZVP_FEAT_ZOOM_LEVER */

int zvp_bridge_write_shoot_category(uint8_t raw_category)
{
    uint32_t tmp = (uint32_t)raw_category;
    int rc = zvp_hal_mwrap_bk_write(0x01071D27, &tmp);
    uint32_t rb = UINT32_MAX;
    if (zvp_hal_mwrap_bk_read(0x01071D27, &rb) == 0 && (rb & 0xFFu) == raw_category) {
        return 0;
    }
    return (rc == 0) ? 0 : rc;
}

#if ZVP_FEAT_FILTER_LOG
static void flog_plat_log(const char *msg)
{
    if (msg && msg[0]) {
        zvp_logf("%s", msg);
    }
}

static bool flog_plat_read_lut_snapshot(zvp_filter_log_snap_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->strength_pct = 100u;
    out->sharpness    = (int8_t)ZVP_LUT_SHARPNESS_NATIVE;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return false;
    uint32_t sel = rt->lut.active_sel;
    if (sel >= rt->lut.num_slots || sel >= ZVP_LUT_NUM_SLOTS) {
        sel = 0u;
    }
    out->slot = sel;
    if (sel == 0u) {
        snprintf(out->short_name, sizeof(out->short_name), "STOCK");
        snprintf(out->look_name, sizeof(out->look_name), "Stock");
        return true;
    }
    const char *sname = rt->lut.look_short_names[sel][0]
                      ? rt->lut.look_short_names[sel]
                      : zvp_lut_short_display_name(rt->lut.look_ids[sel], rt->lut.look_names[sel]);
    snprintf(out->short_name, sizeof(out->short_name), "%.15s", sname ? sname : "LOOK");
    snprintf(out->look_name, sizeof(out->look_name), "%.63s",
             rt->lut.look_names[sel][0] ? rt->lut.look_names[sel] : out->short_name);
    uint8_t s10 = rt->lut.adjust[sel].strength10;
    if (s10 < ZVP_LUT_STRENGTH_MIN || s10 > ZVP_LUT_STRENGTH_MAX) {
        s10 = ZVP_LUT_STRENGTH_DEFAULT;
    }
    out->strength_pct = (uint16_t)s10 * 10u;
    out->contrast     = rt->lut.adjust[sel].contrast;
    out->highlights   = rt->lut.adjust[sel].highlights;
    out->shadows      = rt->lut.adjust[sel].shadows;
    out->fade         = rt->lut.adjust[sel].fade;
    out->saturation   = rt->lut.adjust[sel].saturation;
    out->sharpness    = rt->lut.sharpness[sel];
    out->grain        = rt->lut.grain[sel];
    out->soft         = rt->lut.soft[sel];
    out->wb_ba        = rt->lut.ext_adjust[sel].wb_ba;
    out->wb_gm        = rt->lut.ext_adjust[sel].wb_gm;
    return true;
}

int zvp_bridge_init_filter_log_ops(zvp_filter_log_ops_t *out_ops)
{
    if (!out_ops) return -1;
    memset(out_ops, 0, sizeof(*out_ops));
#if !defined(ZVP_HOST_TEST)
    out_ops->read_file          = zvp_hal_read_file;
    out_ops->atomic_write_file  = zvp_hal_atomic_write_file;
    out_ops->remove_file        = zvp_hal_remove_file;
    out_ops->append_sd_file_hdr = zvp_hal_append_sd_file_hdr;
    out_ops->read_sd_head       = zvp_hal_read_sd_head;
    out_ops->read_sd_tail       = zvp_hal_read_sd_tail;
    out_ops->read_lut_snapshot  = flog_plat_read_lut_snapshot;
    out_ops->log_line           = flog_plat_log;
#endif
    return 0;
}
#endif /* ZVP_FEAT_FILTER_LOG */

#if ZVP_FEAT_REC_LOCK
#if !defined(ZVP_HOST_TEST)
typedef int (*zvp_rl_fn_get_i_t)(void);
typedef int (*zvp_rl_fn_set_i_t)(int val);

static struct {
    bool              probed;
    zvp_rl_fn_get_i_t get_ael;
    zvp_rl_fn_set_i_t set_ael;
    zvp_rl_fn_get_i_t get_awbl;
} s_rl_syms;

static void rl_ensure_syms(void)
{
    if (s_rl_syms.probed) {
        return;
    }
    s_rl_syms.probed = true;
    s_rl_syms.get_ael = (zvp_rl_fn_get_i_t)zvp_hal_find_sym(
        "_ZN24CmnViewModelWrpCameraAel6getAelEv", "/usr/lib/viewUnified2.so");
    s_rl_syms.set_ael = (zvp_rl_fn_set_i_t)zvp_hal_find_sym(
        "_ZN24CmnViewModelWrpCameraAel6setAelEi", "/usr/lib/viewUnified2.so");
    s_rl_syms.get_awbl = (zvp_rl_fn_get_i_t)zvp_hal_find_sym(
        "_ZN24CmnViewModelWrpCameraAwb6getAwbEv", "/usr/lib/viewUnified2.so");
    zvp_logf("[reclock] syms get_ael=%p set_ael=%p get_awbl=%p",
             (void *)s_rl_syms.get_ael,
             (void *)s_rl_syms.set_ael,
             (void *)s_rl_syms.get_awbl);
}

static bool rl_plat_is_recording(void)
{
#if ZVP_FEAT_ZOOM_LEVER
    zvp_shoot_state_t ss;
    zvp_bridge_read_shoot_state(&ss);
    if (ss.valid) {
        return ss.recording;
    }
#endif
    return zvp_hal_is_movie_recording();
}

static bool rl_plat_read_wb_mode(int *out_mode)
{
    if (!out_mode) {
        return false;
    }
    zvp_wb_state_t wb;
    if (!zvp_bridge_wb_read(&wb) || !wb.valid) {
        return false;
    }
    *out_mode = wb.mode;
    return true;
}

static int rl_plat_get_ael(void)
{
    rl_ensure_syms();
    return s_rl_syms.get_ael ? s_rl_syms.get_ael() : -1;
}

static int rl_plat_set_ael(int val)
{
    rl_ensure_syms();
    if (!s_rl_syms.set_ael) {
        return -ENOSYS;
    }
    /* viewUnified2.so CmnViewModelWrpCameraAel::setAel 返回异步对象指针而非 0，归一化为 0 避免日志误读 */
    (void)s_rl_syms.set_ael(val);
    return 0;
}

static int rl_plat_get_awbl(void)
{
    rl_ensure_syms();
    return s_rl_syms.get_awbl ? s_rl_syms.get_awbl() : -1;
}

static int rl_plat_set_awbl(bool lock)
{
    unsigned long key = 0x9BEu;
    int val = lock ? ZVP_RECLOCK_AWBL_ON : ZVP_RECLOCK_AWBL_OFF;
    int nrc = 0;
    return zvp_hal_model_exec_ints(false, ZVP_SONY_MODEL_CAMERA_VIEW,
                                   0xD4u, 1u, &key, &val, &nrc);
}

static void rl_plat_log(const char *msg)
{
    if (msg && msg[0]) {
        zvp_logf("%s", msg);
    }
}
#endif /* !ZVP_HOST_TEST */

int zvp_bridge_init_rec_lock_ops(zvp_rec_lock_ops_t *out_ops)
{
    if (!out_ops) {
        return -1;
    }
    memset(out_ops, 0, sizeof(*out_ops));
#if !defined(ZVP_HOST_TEST)
    out_ops->read_file         = zvp_hal_read_file;
    out_ops->atomic_write_file = zvp_hal_atomic_write_file;
    out_ops->remove_file       = zvp_hal_remove_file;
    out_ops->is_recording      = rl_plat_is_recording;
    out_ops->read_wb_mode      = rl_plat_read_wb_mode;
    out_ops->get_ael           = rl_plat_get_ael;
    out_ops->set_ael           = rl_plat_set_ael;
    out_ops->get_awbl          = rl_plat_get_awbl;
    out_ops->set_awbl          = rl_plat_set_awbl;
    out_ops->log_line          = rl_plat_log;
#endif
    return 0;
}
#endif /* ZVP_FEAT_REC_LOCK */
