#include "zvp_color_cal.h"
#include "zvp_i18n.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(zvp_cal_params_t) == 8, "zvp_cal_params_t must be 8 bytes");
_Static_assert(sizeof(zvp_cal_profile_t) == 12, "zvp_cal_profile_t must be 12 bytes");
_Static_assert(sizeof(zvp_cal_cfg_disk_v1_t) == 24, "zvp_cal_cfg_disk_v1_t must be 24 bytes");
_Static_assert(sizeof(zvp_cal_cfg_disk_t) == 88, "zvp_cal_cfg_disk_t must be 88 bytes");
#endif

#define ZVP_CAL_CFG_SAVE_DEBOUNCE_MS   600u
#define ZVP_CAL_BOOT_RETRY_MS          500u
#define ZVP_CAL_SETTLE_DELAY_MS         80u
#define ZVP_CAL_BOOT_REAPPLY_DELAY1_MS 1200u
#define ZVP_CAL_BOOT_REAPPLY_DELAY2_MS 1800u
#define ZVP_CAL_BOOT_REAPPLY_DELAY3_MS 6000u

static void cancel_boot_reapply(zvp_color_cal_ctx_t *ctx)
{
    if (ctx) {
        ctx->boot_reapply_stage = 0u;
        ctx->boot_reapply_due_ms = 0u;
    }
}

typedef struct zvp_cal_bright_label_info {
    const char *full_name;
    const char *short_name;
} zvp_cal_bright_label_info_t;

static const zvp_cal_bright_label_info_t s_bright_labels[ZVP_CAL_BRIGHT_COUNT] = {
    { ZVP_TR("亮度 -2",  "Bright -2", "Sáng -2", "明るさ -2", "สว่าง -2", "Cerah -2", "亮度 -2"), "-2" },
    { ZVP_TR("亮度 -1",  "Bright -1", "Sáng -1", "明るさ -1", "สว่าง -1", "Cerah -1", "亮度 -1"), "-1" },
    { ZVP_TR("标准  0",  "Std   0", "Chuẩn 0", "標準   0", "ปกติ  0", "Std   0", "標準  0"),   "0" },
    { ZVP_TR("亮度 +1",  "Bright +1", "Sáng +1", "明るさ +1", "สว่าง +1", "Cerah +1", "亮度 +1"), "+1" },
    { ZVP_TR("亮度 +2",  "Bright +2", "Sáng +2", "明るさ +2", "สว่าง +2", "Cerah +2", "亮度 +2"), "+2" },
    { ZVP_TR("晴朗天气", "Sunny Wx", "Ngoài nắng", "屋外晴天", "กลางแดด", "Cuaca Cerah", "晴朗天氣"),  ZVP_TR("晴天", "Sunny", "Nắng", "晴天", "แดดจ้า", "Cerah", "晴天") },
};

static const zvp_cal_bright_label_info_t s_monitor_labels[ZVP_CAL_MON_COUNT] = {
    { ZVP_TR("关闭",        "OFF",        "Tắt", "切", "ปิด", "OFF", "關閉"),       ZVP_TR("关闭",    "OFF",      "Tắt", "切", "ปิด", "OFF", "關閉") },
    { "S-Log3.Cine",        "SL3.Cine" },
    { "S-Log3",             "SL3" },
    { "S-Log2",             "SL2" },
    { "HLG -> 709",         "HLG" },
    { "Cine1 -> 709",       "Cine1" },
    { "Cine2 -> 709",       "Cine2" },
    { "Cine3 -> 709",       "Cine3" },
    { "Cine4 -> 709",       "Cine4" },
    { "ITU709(800%)",       "ITU800" },
};

static bool cal_monitor_active(const zvp_color_cal_ctx_t *ctx)
{
    if (!ctx) {
        return false;
    }
    return ctx->false_color ||
           (ctx->monitor_lut > ZVP_CAL_MON_OFF && ctx->monitor_lut < ZVP_CAL_MON_COUNT);
}

static bool cal_is_active_vph(const zvp_color_cal_ctx_t *ctx)
{
    if (!ctx || ctx->compare_original) {
        return false;
    }
    return ctx->enabled || cal_monitor_active(ctx);
}

static const zvp_cal_preset_info_t s_cal_presets[ZVP_CAL_PRESET_COUNT] = {
    { ZVP_TR("自定义调节", "Custom Adjust", "Tự chỉnh", "カスタム調整", "ปรับกำหนดเอง", "Atur Kustom", "自訂調節"),     ZVP_TR("自定义", "Custom", "Tùy chỉnh", "カスタム", "กำหนดเอง", "Kustom", "自訂"),   ZVP_CAL_PRESET_BRIGHT_KEEP, { {   0,   0,   0,   0,   0,   0,   0,   0 } } },
    { ZVP_TR("D65 标准中性", "D65 Standard", "Chuẩn D65", "D65 標準ニュートラル", "มาตรฐาน D65", "Standar D65", "D65 標準中性"),    ZVP_TR("D65标准", "D65 Std", "D65", "D65標準", "D65", "D65 Std", "D65標準"), ZVP_CAL_PRESET_BRIGHT_KEEP, { {   6,   2,   0,   2,   0,   0,   0,   0 } } },
    { ZVP_TR("@老陈", "@LaoChen", "@LaoChen", "@LaoChen", "@LaoChen", "@LaoChen", "@老陳"),   ZVP_TR("@老陈", "@LaoChen", "@LaoChen", "@LaoChen", "@LaoChen", "@LaoChen", "@老陳"), ZVP_CAL_BRIGHT_P1, { {  -1,  -3,  -3,  -2, -15,   0,   1,   0 } } },
    { ZVP_TR("清晰冷白监看", "Crisp Cool White", "Trắng lạnh", "クリア寒色ホワイト", "ขาวเย็นคมชัด", "Putih Sejuk", "清晰冷白監看"),ZVP_TR("冷白", "Cool", "Lạnh", "寒色白", "ขาวเย็น", "Sejuk", "冷白"),       ZVP_CAL_PRESET_BRIGHT_KEEP, { {  -8,   0,   4,   6,   2,   0,   0,   0 } } },
    { ZVP_TR("户外高反差", "Outdoor Hi-Con", "Tương phản cao ngoài trời", "屋外ハイコントラスト", "คอนทราสต์สูงกลางแจ้ง", "Kontras Tinggi", "戶外高反差"),    ZVP_TR("高对比", "Hi-Con", "T.phản cao", "高コント", "คอนสูง", "Kon-Tinggi", "高對比"),   ZVP_CAL_PRESET_BRIGHT_KEEP, { {   2,   0,   6,  12,   5,   0,   0,   0 } } },
    { ZVP_TR("低饱和灰度向", "Low-Sat Neutral", "Trung tính ít bão hòa", "低彩度ニュートラル", "สีอิ่มต่ำเป็นกลาง", "Netral Rendah Sat", "低飽和灰度向"), ZVP_TR("低饱和", "Low-Sat", "Ít bão hòa", "低彩度", "สีอิ่มต่ำ", "Sat-Rendah", "低飽和"),  ZVP_CAL_PRESET_BRIGHT_KEEP, { {   0,   0, -14,   2,   0,   0,   0,   0 } } },
};

uint32_t zvp_cal_crc32(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = ~0u;
    for (size_t i = 0u; i < len; i++) {
        c ^= p[i];
        for (uint32_t j = 0u; j < 8u; j++) {
            c = (c >> 1) ^ ((0u - (c & 1u)) & 0xedb88320u);
        }
    }
    return ~c;
}

int8_t zvp_cal_clamp_param(int val)
{
    if (val < ZVP_CAL_PARAM_MIN) return (int8_t)ZVP_CAL_PARAM_MIN;
    if (val > ZVP_CAL_PARAM_MAX) return (int8_t)ZVP_CAL_PARAM_MAX;
    return (int8_t)val;
}

const zvp_cal_preset_info_t *zvp_cal_get_presets(size_t *out_count)
{
    if (out_count) {
        *out_count = ZVP_CAL_PRESET_COUNT;
    }
    return s_cal_presets;
}

const zvp_cal_preset_info_t *zvp_cal_get_preset(uint8_t idx)
{
    if (idx >= ZVP_CAL_PRESET_COUNT) {
        return &s_cal_presets[0];
    }
    return &s_cal_presets[idx];
}

const char *zvp_cal_bright_label(uint8_t level, bool short_fmt)
{
    uint8_t idx = (level < ZVP_CAL_BRIGHT_COUNT) ? level : (uint8_t)ZVP_CAL_BRIGHT_0;
    return short_fmt ? s_bright_labels[idx].short_name : s_bright_labels[idx].full_name;
}

const char *zvp_cal_monitor_label(uint8_t mode, bool short_fmt)
{
    uint8_t idx = (mode < ZVP_CAL_MON_COUNT) ? mode : (uint8_t)ZVP_CAL_MON_OFF;
    return short_fmt ? s_monitor_labels[idx].short_name : s_monitor_labels[idx].full_name;
}

static void sync_active_profile_to_ctx(zvp_color_cal_ctx_t *ctx)
{
    if (!ctx) return;
    if (ctx->active_bright >= ZVP_CAL_BRIGHT_COUNT) {
        ctx->active_bright = ZVP_CAL_BRIGHT_0;
    }
    const zvp_cal_profile_t *prof = &ctx->profiles[ctx->active_bright];
    ctx->preset_idx = (prof->preset_idx < ZVP_CAL_PRESET_COUNT) ? prof->preset_idx : ZVP_CAL_PRESET_CUSTOM;
    for (uint32_t i = 0u; i < ZVP_CAL_PARAM_COUNT; i++) {
        ctx->params.vals[i] = zvp_cal_clamp_param(prof->params.vals[i]);
    }
}

static void save_ctx_to_active_profile(zvp_color_cal_ctx_t *ctx)
{
    if (!ctx) return;
    if (ctx->active_bright >= ZVP_CAL_BRIGHT_COUNT) {
        ctx->active_bright = ZVP_CAL_BRIGHT_0;
    }
    zvp_cal_profile_t *prof = &ctx->profiles[ctx->active_bright];
    prof->preset_idx = (ctx->preset_idx < ZVP_CAL_PRESET_COUNT) ? ctx->preset_idx : ZVP_CAL_PRESET_CUSTOM;
    memset(prof->reserved, 0, sizeof(prof->reserved));
    for (uint32_t i = 0u; i < ZVP_CAL_PARAM_COUNT; i++) {
        prof->params.vals[i] = zvp_cal_clamp_param(ctx->params.vals[i]);
    }
}

static void reset_all_profiles(zvp_color_cal_ctx_t *ctx)
{
    if (!ctx) return;
    memset(ctx->profiles, 0, sizeof(ctx->profiles));
    for (uint32_t i = 0u; i < ZVP_CAL_BRIGHT_COUNT; i++) {
        ctx->profiles[i].preset_idx = ZVP_CAL_PRESET_CUSTOM;
        zvp_cal_params_zero(&ctx->profiles[i].params);
    }
    ctx->preset_idx = ZVP_CAL_PRESET_CUSTOM;
    zvp_cal_params_zero(&ctx->params);
}

void zvp_cal_params_zero(zvp_cal_params_t *out_p)
{
    if (out_p) {
        memset(out_p, 0, sizeof(*out_p));
    }
}

static void init_default_linear_payload(zvp_cal_hw_payload_t *out_p)
{
    memset(out_p, 0, sizeof(*out_p));
    for (uint32_t ch = 0u; ch < 3u; ch++) {
        out_p->mtx_a[ch * 3u + ch] = (uint16_t)ZVP_CAL_MTX_UNIT_Q9;
        for (uint32_t i = 0u; i < ZVP_CAL_LUT_POINTS; i++) {
            uint32_t v = (i == ZVP_CAL_LUT_POINTS - 1u) ? ZVP_CAL_LUT_MAX_VAL : (i * 64u);
            out_p->lut_ch[ch][i] = (uint16_t)v;
        }
    }
}

static int16_t sign_ext_11bit(uint16_t raw)
{
    uint16_t v = raw & 0x7FFu;
    if (v & 0x400u) {
        return (int16_t)((int32_t)v - 2048);
    }
    return (int16_t)v;
}

static double clamp01(double v)
{
    if (v < 0.0) return 0.0;
    if (v > 1.0) return 1.0;
    return v;
}

static int32_t cal_round_i32(double v)
{
    return (v >= 0.0) ? (int32_t)(v + 0.5) : (int32_t)(v - 0.5);
}

/* 零 libm 外部符号依赖的高精度 exp(x), 避免引入 pow@GLIBC_2.29 等高版本符号 */
static double cal_exp(double x)
{
    static const double k_ln2 = 0.69314718055994530942;
    if (x < -20.0) return 0.0;
    if (x > 20.0) x = 20.0;

    int32_t k = cal_round_i32(x / k_ln2);
    double r = x - (double)k * k_ln2;
    double term = 1.0;
    double sum = 1.0;
    for (int32_t n = 1; n <= 12; n++) {
        term *= r / (double)n;
        sum += term;
    }
    while (k > 0) {
        sum *= 2.0;
        k--;
    }
    while (k < 0) {
        sum *= 0.5;
        k++;
    }
    return sum;
}

static double cal_ln(double x)
{
    static const double k_ln2 = 0.69314718055994530942;
    if (x <= 0.0) return -20.0;
    int32_t e = 0;
    while (x >= 1.4142135623730951) {
        x *= 0.5;
        e++;
    }
    while (x < 0.7071067811865475) {
        x *= 2.0;
        e--;
    }
    double u = (x - 1.0) / (x + 1.0);
    double u2 = u * u;
    double p = u;
    double sum = 0.0;
    for (int32_t n = 1; n <= 15; n += 2) {
        sum += p / (double)n;
        p *= u2;
    }
    return 2.0 * sum + (double)e * k_ln2;
}

double zvp_cal_pow(double base, double exp_v)
{
    if (base <= 0.0) return 0.0;
    if (base == 1.0 || exp_v == 0.0) return 1.0;
    if (exp_v == 1.0) return base;
    return cal_exp(exp_v * cal_ln(base));
}

static uint16_t pack_11bit_signed(double val_f)
{
    int32_t q = cal_round_i32(val_f * (double)ZVP_CAL_MTX_UNIT_Q9);
    if (q < -1024) q = -1024;
    if (q > 1023)  q = 1023;
    return (uint16_t)((uint32_t)q & 0x7FFu);
}

static double rec709_filmic_oetf(double lin)
{
    if (lin <= 0.0) {
        return 0.0;
    }
    /* 在 0..0.25 严格线性保真（锚定 18% 灰），0.25 以上 C1 连续平滑高光滚降防止爆白死切 */
    double m = (lin <= 0.25) ? lin : (0.25 + 0.75 * ((lin - 0.25) / ((lin - 0.25) + 0.75)));
    if (m < 0.018) {
        return clamp01(4.5 * m);
    }
    return clamp01(1.099 * zvp_cal_pow(m, 0.45) - 0.099);
}

/* 输入 gamma -> 场景线性光 */
static double monitor_slog3_linear(double x)
{
    double c = 64.0 + 876.0 * clamp01(x); /* S-Log3 is defined on the 10-bit code, x is the video level */
    if (c >= 171.2102946929) {
        return zvp_cal_pow(10.0, (c - 420.0) / 261.5) * 0.19 - 0.01;
    }
    return (c - 95.0) * 0.01125 / (171.2102946929 - 95.0);
}

static double monitor_slog2_linear(double x)
{
    x = clamp01(x);
    if (x >= 0.030001222851889303) {
        return (zvp_cal_pow(10.0, (x - 0.616596 - 0.03) / 0.432699) - 0.037584) / 0.9;
    }
    return ((x - 0.030001222851889303) / 3.53881278538813) / 0.9;
}

static double monitor_hlg_linear(double x)
{
    x = clamp01(x);
    if (x <= 0.5) {
        return (x * x) / 3.0;
    }
    return (cal_exp((x - 0.55991073) / 0.17883277) + 0.28466892) / 12.0;
}

static double eval_monitor_1d(uint8_t mode, double x)
{
    x = clamp01(x);
    switch (mode) {
    case ZVP_CAL_MON_SLOG3_CINE:
    case ZVP_CAL_MON_SLOG3:
        return rec709_filmic_oetf(monitor_slog3_linear(x));
    case ZVP_CAL_MON_SLOG2:
        return rec709_filmic_oetf(monitor_slog2_linear(x));
    case ZVP_CAL_MON_HLG:
        return rec709_filmic_oetf(monitor_hlg_linear(x) * 1.6);
    /* Cine1-4 / ITU709(800%) 为显示参考伽马，做对比度归一化近似（保持 0→0、1→1、单调） */
    case ZVP_CAL_MON_CINE1:
        return clamp01(zvp_cal_pow(x, 0.90));
    case ZVP_CAL_MON_CINE2:
        return clamp01(zvp_cal_pow(x, 0.95));
    case ZVP_CAL_MON_CINE3:
        return clamp01(zvp_cal_pow(x, 1.05));
    case ZVP_CAL_MON_CINE4:
        return clamp01(zvp_cal_pow(x, 1.10));
    case ZVP_CAL_MON_ITU709_800:
        return clamp01(zvp_cal_pow(x, 1.08));
    default:
        return x;
    }
}

static double sample_base_lut_linear(const uint16_t lut_pts[ZVP_CAL_LUT_POINTS], double u)
{
    u = clamp01(u);
    double pos = u * (double)(ZVP_CAL_LUT_POINTS - 1u);
    uint32_t i0 = (uint32_t)pos;
    if (i0 >= (ZVP_CAL_LUT_POINTS - 1u)) {
        return clamp01((double)(lut_pts[ZVP_CAL_LUT_POINTS - 1u] & ZVP_CAL_LUT_MAX_VAL) / (double)ZVP_CAL_LUT_MAX_VAL);
    }
    double frac = pos - (double)i0;
    double y0 = (double)(lut_pts[i0] & ZVP_CAL_LUT_MAX_VAL) / (double)ZVP_CAL_LUT_MAX_VAL;
    double y1 = (double)(lut_pts[i0 + 1u] & ZVP_CAL_LUT_MAX_VAL) / (double)ZVP_CAL_LUT_MAX_VAL;
    return clamp01(y0 + frac * (y1 - y0));
}

/* The monitor picture keeps the v1.0.7 mapping: LUT position u goes straight into the curve. With the
 * +64 panel scale of #119 the restored black was lifted on the camera (ZV-E10 FW 2.02, HLG3, 20.12.2026);
 * false color keeps that scale. S-Log3 decodes 64 + 876 x since #119, so u is converted back to c = 1023 u. */
static double monitor_picture(uint8_t mode, double u)
{
    if (mode == ZVP_CAL_MON_SLOG3 || mode == ZVP_CAL_MON_SLOG3_CINE) {
        u = (1023.0 * u - 64.0) / 876.0;
    }
    return eval_monitor_1d(mode, u);
}

/* The VPH matrix/LUT stage sees the 10-bit video code in an 11-bit domain, shifted by +64: LUT position
 * u = (code + 64) / 2047, so video black (64) sits at 128 (point 2) and video white (940) at 1004 (0.49).
 * Measured on a ZV-E10 (FW 2.02), 18.12.2026: the 15 % band edge fell between recorded codes 231 and 291,
 * a clipped HLG window (code 945, brightest parts 964) sat at the 0.5 edge, and skin at code 640 read as
 * code 704. The points above 0.49 are headroom the picture never reaches.
 * signal: 0 = video black, 1 = video white / 信号归一化：0=视频黑 1=视频白 */
#define ZVP_PANEL_BLACK 128.0
static double lut_pos_to_signal(double u)
{
    return clamp01((u * 2047.0 - ZVP_PANEL_BLACK) / 876.0);
}

static void get_monitor_gamut_matrix(uint8_t mode, double out_m[3][3])
{
    /* 各标准宽色域 -> Rec.709 矩阵及温和混入系数（严格每行和=1.0，零灰阶偏色并防 Q2.9 溢出） */
    static const double k_m_slog3_cine[3][3] = {
        {  1.8468, -0.5259, -0.3208 },
        { -0.1444,  1.2512, -0.1068 },
        {  0.0009, -0.1320,  1.1311 }
    };
    static const double k_m_slog3[3][3] = {
        {  1.7634, -0.4910, -0.2724 },
        { -0.1506,  1.2528, -0.1022 },
        { -0.0110, -0.1059,  1.1169 }
    };
    static const double k_m_slog2[3][3] = {
        {  1.8270, -0.5500, -0.2770 },
        { -0.1320,  1.2400, -0.1080 },
        { -0.0150, -0.1250,  1.1400 }
    };
    static const double k_m_hlg[3][3] = {
        {  1.6605, -0.5876, -0.0728 },
        { -0.1246,  1.1329, -0.0083 },
        { -0.0182, -0.1006,  1.1187 }
    };
    const double (*src)[3] = NULL;
    double alpha = 0.0;
    switch (mode) {
    case ZVP_CAL_MON_SLOG3_CINE:
        src = k_m_slog3_cine; alpha = 0.65; break;
    case ZVP_CAL_MON_SLOG3:
        src = k_m_slog3; alpha = 0.68; break;
    case ZVP_CAL_MON_SLOG2:
        src = k_m_slog2; alpha = 0.65; break;
    case ZVP_CAL_MON_HLG:
        src = k_m_hlg; alpha = 0.55; break;
    default:
        /* Cine1-4 / ITU709(800%) 已为 SDR 色域，色域矩阵保持恒等 */
        break;
    }
    for (uint32_t r = 0u; r < 3u; r++) {
        double row_sum = 0.0;
        for (uint32_t c = 0u; c < 3u; c++) {
            double id = (r == c) ? 1.0 : 0.0;
            double v = src ? (id + alpha * (src[r][c] - id)) : id;
            out_m[r][c] = v;
            row_sum += v;
        }
        /* 行和精确归一化到 1.0000，确保灰度阶完全中性 */
        if (row_sum > 0.01) {
            for (uint32_t c = 0u; c < 3u; c++) {
                out_m[r][c] /= row_sum;
            }
        }
    }
}

/*
 * 结合出厂原厂基准 (Matrix A + 3x33 1D LUT) 叠加仅监看 Log->709 还原与用户实时校色参数：
 * 1) 1D LUT：先映射 Log->709（若启用），再按出厂非线性基准采样并叠加 Gamma + S 曲线对比度；
 * 2) 3x3 CCM：user_cal_rgb * M_gamut_mon * OrigMtxA（严格保灰轴且纯 RAM 仅作用于 LCD）。
 */
void zvp_cal_build_payload_ex(const zvp_cal_hw_payload_t *factory_base,
                              const zvp_cal_params_t *params,
                              bool apply_cal_params,
                              uint8_t monitor_lut,
                              zvp_cal_hw_payload_t *out_payload)
{
    if (!out_payload) {
        return;
    }

    zvp_cal_hw_payload_t base;
    if (factory_base) {
        base = *factory_base;
    } else {
        init_default_linear_payload(&base);
    }

    zvp_cal_params_t p;
    if (apply_cal_params && params) {
        p = *params;
    } else {
        zvp_cal_params_zero(&p);
    }

    bool mon_active = (monitor_lut > ZVP_CAL_MON_OFF && monitor_lut < ZVP_CAL_MON_COUNT);
    bool all_zero = true;
    for (uint32_t i = 0u; i < ZVP_CAL_PARAM_COUNT; i++) {
        if (p.vals[i] != 0) {
            all_zero = false;
            break;
        }
    }
    if (all_zero && !mon_active) {
        *out_payload = base;
        return;
    }

    /* --- 1. 构造 1D LUT 曲线映射 (Log->709 监看 + Gamma + Contrast) --- */
    double gamma_val = (double)zvp_cal_clamp_param(p.vals[ZVP_CAL_PARAM_GAMMA]);
    double contrast_val = (double)zvp_cal_clamp_param(p.vals[ZVP_CAL_PARAM_CONTRAST]);
    bool need_gamma = (!all_zero && gamma_val != 0.0);
    bool need_contrast = (!all_zero && contrast_val != 0.0);
    if (!mon_active && !need_gamma && !need_contrast) {
        memcpy(out_payload->lut_ch, base.lut_ch, sizeof(out_payload->lut_ch));
    } else {
        double gamma_exp = need_gamma ? zvp_cal_pow(2.0, -gamma_val * 0.015) : 1.0;
        double contrast_k = contrast_val * 0.035; /* 正值 S 曲线拉大反差，负值压低反差 */

        for (uint32_t hw_ch = 0u; hw_ch < 3u; hw_ch++) {
            for (uint32_t i = 0u; i < ZVP_CAL_LUT_POINTS; i++) {
                double u = (double)i / (double)(ZVP_CAL_LUT_POINTS - 1u);
                if (mon_active) {
                    u = monitor_picture(monitor_lut, u);
                }
                double x = sample_base_lut_linear(base.lut_ch[hw_ch], u);
                double y = x;
                if (!all_zero) {
                    /* 保持绝对黑位与最大白位连续的同时施加 Gamma */
                    if (need_gamma) {
                        y = zvp_cal_pow(x, gamma_exp);
                    }

                    /* 围绕 0.5 中灰的连续平滑反差曲线：y + k * (y - 0.5) * 4 * y * (1 - y) */
                    if (need_contrast) {
                        if (contrast_k >= 0.0) {
                            double s_term = 4.0 * y * (1.0 - y) * (y - 0.5);
                            y = y + contrast_k * s_term;
                        } else {
                            /* 负对比度平滑向 0.5 收敛 */
                            double blend = -contrast_val / 45.0; /* 最大约 0.67 柔和收敛 */
                            y = y * (1.0 - blend) + 0.5 * blend;
                        }
                    }
                }

                y = clamp01(y);
                int32_t q = cal_round_i32(y * (double)ZVP_CAL_LUT_MAX_VAL);
                if (q < 0) q = 0;
                if (q > (int32_t)ZVP_CAL_LUT_MAX_VAL) q = (int32_t)ZVP_CAL_LUT_MAX_VAL;
                out_payload->lut_ch[hw_ch][i] = (uint16_t)q;
            }
        }
    }

    /* --- 2. 构造逻辑 RGB 线性校色矩阵：UserCal * MonitorGamut * OrigMtxA --- */
    double user_rgb[3][3];
    if (all_zero) {
        for (uint32_t r = 0u; r < 3u; r++) {
            for (uint32_t c = 0u; c < 3u; c++) {
                user_rgb[r][c] = (r == c) ? 1.0 : 0.0;
            }
        }
    } else {
        double temp = (double)zvp_cal_clamp_param(p.vals[ZVP_CAL_PARAM_TEMP]);
        double tint = (double)zvp_cal_clamp_param(p.vals[ZVP_CAL_PARAM_TINT]);
        double sat  = 1.0 + (double)zvp_cal_clamp_param(p.vals[ZVP_CAL_PARAM_SAT]) * 0.025;
        double gr   = 1.0 + (double)zvp_cal_clamp_param(p.vals[ZVP_CAL_PARAM_GAIN_R]) * 0.012;
        double gg   = 1.0 + (double)zvp_cal_clamp_param(p.vals[ZVP_CAL_PARAM_GAIN_G]) * 0.012;
        double gb   = 1.0 + (double)zvp_cal_clamp_param(p.vals[ZVP_CAL_PARAM_GAIN_B]) * 0.012;

        double w_r = gr * (1.0 + temp * 0.011 + tint * 0.004);
        double w_g = gg * (1.0 - tint * 0.010);
        double w_b = gb * (1.0 - temp * 0.011 + tint * 0.004);

        if (w_r < 0.25) w_r = 0.25;
        if (w_g < 0.25) w_g = 0.25;
        if (w_b < 0.25) w_b = 0.25;

        double luma_norm = 0.299 * w_r + 0.587 * w_g + 0.114 * w_b;
        double avg_gain = 0.299 * gr + 0.587 * gg + 0.114 * gb;
        if (luma_norm > 0.01) {
            double corr = avg_gain / luma_norm;
            w_r *= corr;
            w_g *= corr;
            w_b *= corr;
        }

        static const double k_luma_w[3] = { 0.299, 0.587, 0.114 };
        const double gains[3] = { w_r, w_g, w_b };
        for (uint32_t r = 0u; r < 3u; r++) {
            for (uint32_t c = 0u; c < 3u; c++) {
                double sat_term = (1.0 - sat) * k_luma_w[c] + ((r == c) ? sat : 0.0);
                user_rgb[r][c] = gains[r] * sat_term;
            }
        }
    }

    double mon_rgb[3][3];
    get_monitor_gamut_matrix(mon_active ? monitor_lut : (uint8_t)ZVP_CAL_MON_OFF, mon_rgb);

    double cal_x_mon[3][3];
    for (uint32_t r = 0u; r < 3u; r++) {
        for (uint32_t c = 0u; c < 3u; c++) {
            double acc = 0.0;
            for (uint32_t k = 0u; k < 3u; k++) {
                acc += user_rgb[r][k] * mon_rgb[k][c];
            }
            cal_x_mon[r][c] = acc;
        }
    }

    static const uint32_t k_hw_map[3] = { ZVP_CAL_HW_CH_R, ZVP_CAL_HW_CH_G, ZVP_CAL_HW_CH_B };
    double orig_rgb[3][3];
    for (uint32_t r = 0u; r < 3u; r++) {
        for (uint32_t c = 0u; c < 3u; c++) {
            uint16_t raw = base.mtx_a[k_hw_map[c] * 3u + k_hw_map[r]];
            orig_rgb[r][c] = (double)sign_ext_11bit(raw) / (double)ZVP_CAL_MTX_UNIT_Q9;
        }
    }

    /* out_rgb = cal_x_mon * orig_rgb，按硬件转置布局写入 [R, G, B] */
    for (uint32_t r = 0u; r < 3u; r++) {
        for (uint32_t c = 0u; c < 3u; c++) {
            double acc = 0.0;
            for (uint32_t k = 0u; k < 3u; k++) {
                acc += cal_x_mon[r][k] * orig_rgb[k][c];
            }
            out_payload->mtx_a[k_hw_map[c] * 3u + k_hw_map[r]] = pack_11bit_signed(acc);
        }
    }
}

void zvp_cal_build_payload(const zvp_cal_hw_payload_t *factory_base,
                           const zvp_cal_params_t *params,
                           zvp_cal_hw_payload_t *out_payload)
{
    zvp_cal_build_payload_ex(factory_base, params, true, ZVP_CAL_MON_OFF, out_payload);
}

void zvp_cal_falsecolor_defaults(zvp_cal_falsecolor_cfg_t *out_cfg)
{
    if (!out_cfg) {
        return;
    }
    out_cfg->below_black = 2.0;
    out_cfg->black = 10.0;
    out_cfg->skin_low = 35.0;
    out_cfg->skin_high = 55.0;
    /* warn only just below video white: every monitor curve reaches 100 at code 940-960, and red at 90
     * would mark S-Log3 highlights 2-3 stops below clipping */
    out_cfg->near_clip = 97.0;
    out_cfg->clip = 99.0;
    out_cfg->skin = 0.0;
    out_cfg->skin_tol_stops = 1.0 / 3.0;
    out_cfg->skin_hot = 0.0;
}

static char fc_ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static bool fc_key_eq(const char *key, size_t klen, const char *lit)
{
    for (size_t i = 0u; i < klen; ++i) {
        if (lit[i] == '\0' || fc_ascii_lower(key[i]) != lit[i]) {
            return false;
        }
    }
    return lit[klen] == '\0';
}

static bool fc_parse_num(const char *s, size_t len, double *out)
{
    size_t i = 0u;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) {
        i++;
    }
    while (len > i && (s[len - 1u] == ' ' || s[len - 1u] == '\t')) {
        len--;
    }
    if (i >= len) {
        return false;
    }
    double v = 0.0;
    bool any = false;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        v = v * 10.0 + (double)(s[i] - '0');
        i++;
        any = true;
    }
    if (i < len && s[i] == '.') {
        i++;
        double scale = 0.1;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            v += (double)(s[i] - '0') * scale;
            scale *= 0.1;
            i++;
            any = true;
        }
    }
    if (!any || i != len) {
        return false;
    }
    if (v < 0.0 || v > 100.0) {
        return false;
    }
    *out = v;
    return true;
}

int zvp_cal_falsecolor_parse(const char *text, zvp_cal_falsecolor_cfg_t *inout_cfg)
{
    if (!text || !inout_cfg) {
        return -EINVAL;
    }
    zvp_cal_falsecolor_cfg_t cfg;
    zvp_cal_falsecolor_defaults(&cfg);
    const char *p = text;
    while (*p != '\0') {
        const char *line = p;
        while (*p != '\0' && *p != '\n' && *p != '\r') {
            p++;
        }
        size_t len = (size_t)(p - line);
        while (*p == '\n' || *p == '\r') {
            p++;
        }
        size_t hash = 0u;
        while (hash < len && line[hash] != '#') {
            hash++;
        }
        len = hash;
        size_t eq = 0u;
        while (eq < len && line[eq] != '=') {
            eq++;
        }
        if (eq >= len) {
            continue;
        }
        size_t ks = 0u;
        size_t ke = eq;
        while (ks < ke && (line[ks] == ' ' || line[ks] == '\t')) {
            ks++;
        }
        while (ke > ks && (line[ke - 1u] == ' ' || line[ke - 1u] == '\t')) {
            ke--;
        }
        size_t klen = ke - ks;
        if (klen == 0u) {
            continue;
        }
        const char *key = line + ks;
        bool is_below = fc_key_eq(key, klen, "below_black");
        bool is_black = fc_key_eq(key, klen, "black");
        bool is_skin_lo = fc_key_eq(key, klen, "skin_low");
        bool is_skin_hi = fc_key_eq(key, klen, "skin_high");
        bool is_near = fc_key_eq(key, klen, "near_clip");
        bool is_clip = fc_key_eq(key, klen, "clip");
        bool is_skin = fc_key_eq(key, klen, "skin");
        bool is_tol = fc_key_eq(key, klen, "skin_tol_stops");
        bool is_hot = fc_key_eq(key, klen, "skin_hot");
        if (!(is_below || is_black || is_skin_lo || is_skin_hi || is_near || is_clip || is_skin || is_tol || is_hot)) {
            continue;
        }
        double val = 0.0;
        if (!fc_parse_num(line + eq + 1u, len - eq - 1u, &val)) {
            return -EINVAL;
        }
        if (is_below) cfg.below_black = val;
        else if (is_black) cfg.black = val;
        else if (is_skin_lo) cfg.skin_low = val;
        else if (is_skin_hi) cfg.skin_high = val;
        else if (is_near) cfg.near_clip = val;
        else if (is_skin) cfg.skin = val;
        else if (is_tol) cfg.skin_tol_stops = val;
        else if (is_hot) cfg.skin_hot = val;
        else cfg.clip = val;
    }
    bool skin_ok = (cfg.skin > 0.0)
        ? (cfg.black <= cfg.skin && cfg.skin <= cfg.near_clip && cfg.skin_tol_stops > 0.0 && cfg.skin_tol_stops <= 3.0)
        : (cfg.black <= cfg.skin_low && cfg.skin_low <= cfg.skin_high && cfg.skin_high <= cfg.near_clip);
    bool hot_ok = cfg.skin_hot == 0.0 || (cfg.skin > 0.0 && cfg.skin_hot > cfg.skin_tol_stops && cfg.skin_hot <= 3.0);
    if (!(cfg.below_black <= cfg.black && skin_ok && hot_ok && cfg.near_clip <= cfg.clip)) {
        return -EINVAL;
    }
    *inout_cfg = cfg;
    return 0;
}

/* Scene-linear light for a monitor curve input code, for skin +/- stops. Modes without a log model
 * (Cine, ITU709) use a 2.2 display gamma as the approximation. / 档位换算用的场景线性光 */
static double fc_scene_linear(uint8_t mode, double x)
{
    switch (mode) {
    case ZVP_CAL_MON_SLOG3_CINE:
    case ZVP_CAL_MON_SLOG3:
        return monitor_slog3_linear(x);
    case ZVP_CAL_MON_SLOG2:
        return monitor_slog2_linear(x);
    case ZVP_CAL_MON_HLG:
        return monitor_hlg_linear(x);
    default:
        return zvp_cal_pow(clamp01(x), 2.2);
    }
}

static double fc_ire_of_code(bool mon_active, uint8_t mode, double mon_white, double u)
{
    double restored = clamp01(mon_active ? eval_monitor_1d(mode, u) : u);
    return clamp01(restored / mon_white) * 100.0;
}

/* Input code where f(code) reaches target; f is monotonic rising in all monitor modes. / 二分求码值 */
static double fc_code_where(bool by_ire, bool mon_active, uint8_t mode, double mon_white, double target)
{
    double lo = 0.0, hi = 1.0;
    for (int it = 0; it < 40; ++it) {
        double mid = 0.5 * (lo + hi);
        double v = by_ire ? fc_ire_of_code(mon_active, mode, mon_white, mid) : fc_scene_linear(mode, mid);
        if (v < target) lo = mid; else hi = mid;
    }
    return 0.5 * (lo + hi);
}

void zvp_cal_build_payload_falsecolor(const zvp_cal_hw_payload_t *factory_base,
                                      const zvp_cal_params_t *params,
                                      bool apply_cal_params,
                                      uint8_t monitor_lut,
                                      const zvp_cal_falsecolor_cfg_t *fc,
                                      zvp_cal_hw_payload_t *out_payload)
{
    (void)params;
    (void)apply_cal_params;
    if (!out_payload) {
        return;
    }
    zvp_cal_falsecolor_cfg_t def;
    if (!fc) {
        zvp_cal_falsecolor_defaults(&def);
        fc = &def;
    }
    zvp_cal_hw_payload_t base;
    if (factory_base) {
        base = *factory_base;
    } else {
        init_default_linear_payload(&base);
    }

    static const uint32_t k_hw_map[3] = { ZVP_CAL_HW_CH_R, ZVP_CAL_HW_CH_G, ZVP_CAL_HW_CH_B };
    /* Rec.709 亮度权重：Q2.9 取整为 109/366/37，和严格等于 512（灰轴无偏色）
     * HLG is BT.2020: weights 0.2627/0.6780/0.0593 (Q2.9 135/347/30, sum 512) / HLG 用 BT.2020 亮度权重 */
    static const double k_luma_709[3] = { 0.2126, 0.7152, 0.0722 };
    static const double k_luma_2020[3] = { 0.2627, 0.6780, 0.0593 };
    const double *k_luma_w = (monitor_lut == ZVP_CAL_MON_HLG) ? k_luma_2020 : k_luma_709;

    /* MatrixA 三行均为亮度权重 → R'=G'=B'=Y（输入信号码值的加权亮度） */
    for (uint32_t r = 0u; r < 3u; ++r) {
        for (uint32_t c = 0u; c < 3u; ++c) {
            out_payload->mtx_a[k_hw_map[c] * 3u + k_hw_map[r]] = pack_11bit_signed(k_luma_w[c]);
        }
    }

    static const double k_c_purple[3] = { 0.55, 0.00, 0.85 };
    static const double k_c_blue[3]   = { 0.00, 0.00, 1.00 };
    static const double k_c_green[3]  = { 0.00, 1.00, 0.00 };
    static const double k_c_yellow[3] = { 1.00, 1.00, 0.00 };
    static const double k_c_orange[3] = { 1.00, 0.50, 0.00 };
    static const double k_c_red[3]    = { 1.00, 0.00, 0.00 };

    bool mon_active = (monitor_lut > ZVP_CAL_MON_OFF && monitor_lut < ZVP_CAL_MON_COUNT);
    /* 监看还原曲线（如 HLG->709 的高光滚降）白点可能低于 1.0，按曲线白点归一化保证 100 IRE 可达 */
    double mon_white = 1.0;
    if (mon_active) {
        mon_white = clamp01(eval_monitor_1d(monitor_lut, 1.0));
        if (mon_white < 0.05) {
            mon_white = 1.0;
        }
    }
    double skin_low = fc->skin_low, skin_high = fc->skin_high;
    double skin_hot = 101.0; /* off: above any IRE / 关闭 */
    if (fc->skin > 0.0) {
        /* skin +/- tol stops of scene light, back through the same curve / 肤色 ± 档位，经同一曲线换回 IRE */
        double l = fc_scene_linear(monitor_lut, fc_code_where(true, mon_active, monitor_lut, mon_white, fc->skin));
        double f = zvp_cal_pow(2.0, fc->skin_tol_stops);
        skin_low = fc_ire_of_code(mon_active, monitor_lut, mon_white, fc_code_where(false, mon_active, monitor_lut, mon_white, l / f));
        skin_high = fc_ire_of_code(mon_active, monitor_lut, mon_white, fc_code_where(false, mon_active, monitor_lut, mon_white, l * f));
        if (fc->skin_hot > 0.0) {
            skin_hot = fc_ire_of_code(mon_active, monitor_lut, mon_white,
                                      fc_code_where(false, mon_active, monitor_lut, mon_white, l * zvp_cal_pow(2.0, fc->skin_hot)));
        }
    }
    for (uint32_t i = 0u; i < ZVP_CAL_LUT_POINTS; ++i) {
        double u = (double)i / (double)(ZVP_CAL_LUT_POINTS - 1u);
        double sig = lut_pos_to_signal(u);
        double restored = clamp01(mon_active ? eval_monitor_1d(monitor_lut, sig) : sig);
        double ire_frac = clamp01(restored / mon_white);
        double ire = ire_frac * 100.0;
        const double *col = NULL;
        if (i == 0u) {
            /* pure black stays black: letterbox bars are code 0 and would otherwise turn purple */
        } else if (ire < fc->below_black) {
            col = k_c_purple;
        } else if (ire < fc->black) {
            col = k_c_blue;
        } else if (ire >= skin_low && ire < skin_high) {
            col = k_c_green;
        } else if (ire >= skin_hot && ire < fc->near_clip) {
            col = k_c_orange;
        } else if (ire >= fc->near_clip && ire < fc->clip) {
            col = k_c_yellow;
        } else if (ire >= fc->clip) {
            col = k_c_red;
        }
        for (uint32_t ch = 0u; ch < 3u; ++ch) {
            /* 色带之外显示正常监看画面的灰度 / between the bands: the normal monitor picture in grey */
            double rgb = col ? col[ch] : (mon_active ? monitor_picture(monitor_lut, u) : u);
            double y = sample_base_lut_linear(base.lut_ch[k_hw_map[ch]], rgb);
            int32_t q = cal_round_i32(clamp01(y) * (double)ZVP_CAL_LUT_MAX_VAL);
            if (q < 0) q = 0;
            if (q > (int32_t)ZVP_CAL_LUT_MAX_VAL) q = (int32_t)ZVP_CAL_LUT_MAX_VAL;
            out_payload->lut_ch[k_hw_map[ch]][i] = (uint16_t)q;
        }
    }
}

static void build_ctx_payload(const zvp_color_cal_ctx_t *ctx,
                              const zvp_cal_hw_payload_t *base,
                              zvp_cal_hw_payload_t *out)
{
    if (ctx->false_color) {
        zvp_cal_build_payload_falsecolor(base, &ctx->params, ctx->enabled,
                                         ctx->monitor_lut, &ctx->fc_cfg, out);
    } else {
        zvp_cal_build_payload_ex(base, &ctx->params, ctx->enabled, ctx->monitor_lut, out);
    }
}

static int load_falsecolor_cfg(zvp_color_cal_ctx_t *ctx)
{
    if (!ctx) {
        return -EINVAL;
    }
    zvp_cal_falsecolor_cfg_t cfg;
    zvp_cal_falsecolor_defaults(&cfg);
    char buf[1024];
    size_t got = 0u;
    bool have = false;
    if (ctx->ops.read_sd_file) {
        /* 仅读取 ZVP/CONFIG/FC.TXT（8.3 规范），优先 A: 再回退 B:..Z: */
        for (uint32_t d = 0u; d < 26u; ++d) {
            char path[32];
            snprintf(path, sizeof(path), "%c:/ZVP/CONFIG/FC.TXT", (char)('A' + d));
            got = 0u;
            if (ctx->ops.read_sd_file(path, buf, sizeof(buf) - 1u, &got) == 0 && got > 0u) {
                have = true;
                break;
            }
        }
    }
    if (!have && ctx->ops.read_file) {
        got = 0u;
        if (ctx->ops.read_file(ZVP_CAL_FC_ALT_PATH, buf, sizeof(buf) - 1u, &got) == 0 && got > 0u) {
            have = true;
        }
    }
    ctx->fc_cfg_bad = false;
    if (!have) {
        ctx->fc_cfg = cfg;
        return -ENOENT;
    }
    buf[got] = '\0';
    if (zvp_cal_falsecolor_parse(buf, &cfg) != 0) {
        ctx->fc_cfg_bad = true;
        return -EINVAL; /* 解析失败保留原配置 */
    }
    ctx->fc_cfg = cfg;
    return 0;
}

typedef struct zvp_vph_src_pair {
    uint32_t mtx_pa; /* 112B Matrix 结构体 PA (MatrixA 位于 +0x2a) */
    uint32_t lut_pa; /* 256B LUT 结构体 PA (3x33 点位于 +0x00/+0x50/+0xa0) */
} zvp_vph_src_pair_t;

/* 源自 av-cam.bin (vph_slot_copy @ 0x63a6e8d8) 与真机 DRAM 实测确认的 16 对活跃源模板 */
static const zvp_vph_src_pair_t s_vph_src_pairs[ZVP_CAL_VPH_SRC_COUNT] = {
    { 0x044BC9F4u, 0x044B93C0u }, /* #00 */
    { 0x044BCA64u, 0x044BFE4Au }, /* #01 */
    { 0x044BCAD4u, 0x044BFF4Au }, /* #02 */
    { 0x044BCB44u, 0x044C004Au }, /* #03 */
    { 0x044BF364u, 0x044B94C2u }, /* #04 */
    { 0x044BF3D4u, 0x044C014Au }, /* #05 */
    { 0x044BFCFAu, 0x044C024Au }, /* #06 */
    { 0x044BFD6Au, 0x044C034Au }, /* #07 */
    { 0x044BFDDAu, 0x044C044Au }, /* #08 */
    { 0x044C054Au, 0x044C07EAu }, /* #09 */
    { 0x044C05BAu, 0x044B9726u }, /* #10 */
    { 0x044BDE9Cu, 0x044C08EAu }, /* #11 */
    { 0x044C062Au, 0x044C09EAu }, /* #12 */
    { 0x044C069Au, 0x044C0AEAu }, /* #13 */
    { 0x044C070Au, 0x044C0BEAu }, /* #14 */
    { 0x044C077Au, 0x044C0CEAu }, /* #15 */
};

static int read_hw_payload_at(const zvp_color_cal_platform_ops_t *ops,
                              uint32_t mtx_pa, uint32_t lut_pa,
                              zvp_cal_hw_payload_t *out_p)
{
    if (!ops || !ops->phys_read || !out_p) {
        return -EINVAL;
    }
    int rc = ops->phys_read(mtx_pa + 0x2au, out_p->mtx_a, ZVP_CAL_MTXA_BYTES);
    if (rc != 0) {
        return rc;
    }
    for (uint32_t ch = 0u; ch < 3u; ch++) {
        rc = ops->phys_read(lut_pa + ch * ZVP_CAL_LUT_CH_STRIDE,
                            out_p->lut_ch[ch], ZVP_CAL_LUT_CH_BYTES);
        if (rc != 0) {
            return rc;
        }
    }
    return 0;
}

static int write_hw_payload_at(const zvp_color_cal_platform_ops_t *ops,
                               uint32_t mtx_pa, uint32_t lut_pa,
                               const zvp_cal_hw_payload_t *p)
{
    if (!ops || !ops->phys_write || !p) {
        return -EINVAL;
    }
    int rc = ops->phys_write(mtx_pa + 0x2au, p->mtx_a, ZVP_CAL_MTXA_BYTES);
    if (rc != 0) {
        return rc;
    }
    for (uint32_t ch = 0u; ch < 3u; ch++) {
        rc = ops->phys_write(lut_pa + ch * ZVP_CAL_LUT_CH_STRIDE,
                             p->lut_ch[ch], ZVP_CAL_LUT_CH_BYTES);
        if (rc != 0) {
            return rc;
        }
    }
    return 0;
}

static int write_slot0_and_trigger(const zvp_color_cal_platform_ops_t *ops, const zvp_cal_hw_payload_t *p)
{
    int rc = write_hw_payload_at(ops, ZVP_CAL_VPH_PA_SLOT0_MTX, ZVP_CAL_VPH_PA_SLOT0_LUT, p);
    if (rc != 0) {
        return rc;
    }

    /* 同步写 dirty slot=0 并置位 dirty flag=1，由 VPH 主循环 0x63a5e118 -> 0x63dcbecc 原生写入硬件 */
    uint32_t slot = 0u;
    uint8_t dirty = 1u;
    rc = ops->phys_write(ZVP_CAL_VPH_PA_DIRTY_SLOT, &slot, sizeof(slot));
    if (rc != 0) {
        return rc;
    }
    return ops->phys_write(ZVP_CAL_VPH_PA_DIRTY_FLAG, &dirty, sizeof(dirty));
}

static bool is_valid_src_factory_payload(const zvp_cal_hw_payload_t *p)
{
    if (!p) {
        return false;
    }
    /* 出厂源模板 MatrixA 严格为单位矩阵 (Q2.9 0x200)，防止跨版本偏移误写 */
    for (uint32_t r = 0u; r < 3u; r++) {
        for (uint32_t c = 0u; c < 3u; c++) {
            uint16_t expect = (r == c) ? (uint16_t)ZVP_CAL_MTX_UNIT_Q9 : 0u;
            if (p->mtx_a[r * 3u + c] != expect) {
                return false;
            }
        }
    }
    for (uint32_t ch = 0u; ch < 3u; ch++) {
        uint16_t first = p->lut_ch[ch][0];
        uint16_t mid = p->lut_ch[ch][ZVP_CAL_LUT_POINTS / 2u];
        uint16_t last = p->lut_ch[ch][ZVP_CAL_LUT_POINTS - 1u];
        if (first != 0u || mid == 0u || last < 1024u || last > ZVP_CAL_LUT_MAX_VAL || mid >= last) {
            return false;
        }
    }
    return true;
}

static void probe_and_capture_sources(zvp_color_cal_ctx_t *ctx)
{
    if (!ctx || ctx->src_probed || !ctx->ops.phys_read) {
        return;
    }
    uint8_t active_cnt = 0u;
    for (uint32_t i = 0u; i < ZVP_CAL_VPH_SRC_COUNT; i++) {
        zvp_cal_hw_payload_t snap;
        if (read_hw_payload_at(&ctx->ops, s_vph_src_pairs[i].mtx_pa,
                               s_vph_src_pairs[i].lut_pa, &snap) == 0 &&
            is_valid_src_factory_payload(&snap)) {
            ctx->src_factory[i] = snap;
            ctx->src_applied[i] = snap;
            ctx->src_active[i] = 1u;
            active_cnt++;
        } else {
            ctx->src_active[i] = 0u;
        }
    }
    ctx->src_active_count = active_cnt;
    if (active_cnt > 0u) {
        ctx->src_probed = true;
    }
}

static void sync_source_templates(zvp_color_cal_ctx_t *ctx, bool apply_cal)
{
    if (!ctx || !ctx->ops.phys_write || ctx->src_active_count == 0u) {
        if (ctx) {
            ctx->src_patched = false;
        }
        return;
    }
    uint8_t ok_cnt = 0u;
    for (uint32_t i = 0u; i < ZVP_CAL_VPH_SRC_COUNT; i++) {
        if (!ctx->src_active[i]) {
            continue;
        }
        zvp_cal_hw_payload_t pay;
        if (apply_cal) {
            build_ctx_payload(ctx, &ctx->src_factory[i], &pay);
        } else {
            pay = ctx->src_factory[i];
        }
        if (ctx->has_applied && ctx->src_patched == apply_cal &&
            memcmp(&ctx->src_applied[i], &pay, sizeof(pay)) == 0) {
            ok_cnt++;
            continue;
        }
        if (write_hw_payload_at(&ctx->ops, s_vph_src_pairs[i].mtx_pa,
                                s_vph_src_pairs[i].lut_pa, &pay) == 0) {
            ctx->src_applied[i] = pay;
            ok_cnt++;
        }
    }
    ctx->src_patched = (apply_cal && ok_cnt > 0u);
}

static bool slot0_matches_payload(const uint16_t cur_mtx[ZVP_CAL_MTX_ELEMS],
                                    uint16_t cur_ch0_pt1,
                                    const zvp_cal_hw_payload_t *expected)
{
    return memcmp(cur_mtx, expected->mtx_a, sizeof(expected->mtx_a)) == 0 &&
           cur_ch0_pt1 == expected->lut_ch[0][1];
}

static bool slot0_matches_any_expected(const zvp_color_cal_ctx_t *ctx,
                                         const uint16_t cur_mtx[ZVP_CAL_MTX_ELEMS],
                                         uint16_t cur_ch0_pt1)
{
    if (slot0_matches_payload(cur_mtx, cur_ch0_pt1, &ctx->applied_slot0)) {
        return true;
    }
    if (ctx->src_patched) {
        for (uint32_t i = 0u; i < ZVP_CAL_VPH_SRC_COUNT; i++) {
            if (ctx->src_active[i] &&
                slot0_matches_payload(cur_mtx, cur_ch0_pt1, &ctx->src_applied[i])) {
                return true;
            }
        }
    }
    return false;
}

/* 读回 VPH 忙闲标志与活跃槽位/源模板索引；若正在下发或索引越界返回 -EBUSY（避免 #204 并发抢写） */
static int check_vph_idle_and_sample(zvp_color_cal_ctx_t *ctx,
                                     bool *out_have_sel,
                                     uint32_t *out_src_sel)
{
    ctx->last_verify_dirty_flag = 0u;
    ctx->last_verify_active_slot = 0xFFFFFFFFu;
    ctx->last_verify_src_sel = 0xFFFFFFFFu;
    ctx->last_verify_src_restored = false;
    if (out_have_sel) *out_have_sel = false;
    if (out_src_sel) *out_src_sel = ZVP_CAL_VPH_SRC_COUNT;
    if (!ctx->ops.phys_read) {
        return 0;
    }

    uint8_t dirty = 0u;
    if (ctx->ops.phys_read(ZVP_CAL_VPH_PA_DIRTY_FLAG, &dirty, sizeof(dirty)) == 0) {
        ctx->last_verify_dirty_flag = dirty;
        if (dirty != 0u) {
            return -EBUSY;
        }
    }

    uint32_t active_slot = 0u;
    if (ctx->ops.phys_read(ZVP_CAL_VPH_PA_ACTIVE_SLOT, &active_slot, sizeof(active_slot)) == 0) {
        ctx->last_verify_active_slot = active_slot;
        if (active_slot > 4u) {
            return -EBUSY;
        }
    }

    uint32_t src_sel = 0u;
    if (ctx->ops.phys_read(ZVP_CAL_VPH_PA_SRC_SEL, &src_sel, sizeof(src_sel)) == 0) {
        ctx->last_verify_src_sel = src_sel;
        if (src_sel >= ZVP_CAL_VPH_SRC_COUNT) {
            return -EBUSY;
        }
        if (out_have_sel) *out_have_sel = true;
        if (out_src_sel) *out_src_sel = src_sel;
    }
    return 0;
}

/* 只读比对并按需检查当前 src_sel 这 1 份源模板是否被固件还原；write_if_needed=false 时仅检测 */
static int check_or_restore_single_source(zvp_color_cal_ctx_t *ctx,
                                          uint32_t src_sel,
                                          bool write_if_needed,
                                          bool *out_mismatch,
                                          bool *out_restored)
{
    if (out_mismatch) *out_mismatch = false;
    if (out_restored) *out_restored = false;
    if (!ctx || !ctx->ops.phys_read ||
        src_sel >= ZVP_CAL_VPH_SRC_COUNT || !ctx->src_active[src_sel]) {
        return 0;
    }

    zvp_cal_hw_payload_t expected;
    build_ctx_payload(ctx, &ctx->src_factory[src_sel], &expected);

    uint16_t cur_mtx[ZVP_CAL_MTX_ELEMS];
    uint16_t cur_ch0_pt1 = 0u;
    if (ctx->ops.phys_read(s_vph_src_pairs[src_sel].mtx_pa + 0x2au, cur_mtx, sizeof(cur_mtx)) != 0 ||
        ctx->ops.phys_read(s_vph_src_pairs[src_sel].lut_pa + 2u, &cur_ch0_pt1, sizeof(cur_ch0_pt1)) != 0) {
        return 0;
    }
    if (slot0_matches_payload(cur_mtx, cur_ch0_pt1, &expected)) {
        return 0;
    }
    if (out_mismatch) *out_mismatch = true;
    if (!write_if_needed || !ctx->ops.phys_write) {
        return 0;
    }
    int rc = write_hw_payload_at(&ctx->ops, s_vph_src_pairs[src_sel].mtx_pa,
                                 s_vph_src_pairs[src_sel].lut_pa, &expected);
    if (rc == 0) {
        ctx->src_applied[src_sel] = expected;
        ctx->src_patched = true;
        if (out_restored) *out_restored = true;
    }
    return rc;
}

static void set_bright_state(zvp_color_cal_ctx_t *ctx, uint8_t level)
{
    if (!ctx) {
        return;
    }
    if (level == ZVP_CAL_BRIGHT_SUNNY) {
        ctx->bright_mode = ZVP_CAL_BRIGHT_MODE_SUNNY;
        ctx->active_bright = ZVP_CAL_BRIGHT_SUNNY;
    } else {
        uint8_t m = (level < ZVP_CAL_BRIGHT_SUNNY) ? level : (uint8_t)ZVP_CAL_BRIGHT_0;
        ctx->bright_mode = ZVP_CAL_BRIGHT_MODE_MANUAL;
        ctx->manual_bright = m;
        ctx->active_bright = m;
    }
}

static bool poll_hw_bright(const zvp_color_cal_ctx_t *ctx, uint8_t *out_lvl)
{
    if (!ctx || !ctx->ops.get_bright_level || !out_lvl) {
        return false;
    }
    uint8_t lv = ZVP_CAL_BRIGHT_0;
    if (ctx->ops.get_bright_level(&lv) == 0 && lv < ZVP_CAL_BRIGHT_COUNT) {
        *out_lvl = lv;
        return true;
    }
    return false;
}

static void resolve_active_base_payload(const zvp_color_cal_ctx_t *ctx, zvp_cal_hw_payload_t *out_base)
{
    if (!ctx || !out_base) {
        return;
    }
    uint32_t sel_idx = ZVP_CAL_VPH_SRC_COUNT;
    if (ctx->ops.phys_read &&
        ctx->ops.phys_read(ZVP_CAL_VPH_PA_SRC_SEL, &sel_idx, sizeof(sel_idx)) == 0 &&
        sel_idx < ZVP_CAL_VPH_SRC_COUNT &&
        ctx->src_active[sel_idx]) {
        *out_base = ctx->src_factory[sel_idx];
        return;
    }
    *out_base = ctx->factory_slot0;
}

void zvp_color_cal_init(zvp_color_cal_ctx_t *ctx, const zvp_color_cal_platform_ops_t *ops)
{
    if (!ctx) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    if (ops) {
        ctx->ops = *ops;
    }
    init_default_linear_payload(&ctx->factory_slot0);
    zvp_cal_falsecolor_defaults(&ctx->fc_cfg);
    ctx->bright_mode = ZVP_CAL_BRIGHT_MODE_MANUAL;
    ctx->manual_bright = ZVP_CAL_BRIGHT_0;
    ctx->active_bright = ZVP_CAL_BRIGHT_0;
    reset_all_profiles(ctx);
    ctx->initialized = true;
    snprintf(ctx->last_msg, sizeof(ctx->last_msg), "%s",
             ZVP_TR("未开启 · 使用出厂面板校准", "OFF · Factory panel cal", "Tắt · Màu LCD gốc", "切 · 工場出荷液晶キャリブ", "ปิด · ใช้สีจอโรงงาน", "OFF · Kalibrasi pabrik", "未開啟 · 使用出廠面板校準"));
}

int zvp_color_cal_capture_factory(zvp_color_cal_ctx_t *ctx)
{
    if (!ctx) {
        return -EINVAL;
    }
    if (!ctx->has_hw_bright) {
        uint8_t hw_lv = ZVP_CAL_BRIGHT_0;
        if (poll_hw_bright(ctx, &hw_lv)) {
            set_bright_state(ctx, hw_lv);
            ctx->has_hw_bright = true;
            sync_active_profile_to_ctx(ctx);
        }
    }
    if (ctx->factory_captured) {
        return 0;
    }
    if (!ctx->ops.phys_read) {
        return -ENOSYS;
    }
    zvp_cal_hw_payload_t snap;
    int rc = read_hw_payload_at(&ctx->ops, ZVP_CAL_VPH_PA_SLOT0_MTX,
                                ZVP_CAL_VPH_PA_SLOT0_LUT, &snap);
    if (rc == 0) {
        /* 仅当读出数据为有效 11-bit 单调曲线且非全零时锁定为出厂基准 */
        if (snap.lut_ch[0][ZVP_CAL_LUT_POINTS - 1u] >= 1024u &&
            snap.lut_ch[1][ZVP_CAL_LUT_POINTS - 1u] >= 1024u &&
            snap.lut_ch[2][ZVP_CAL_LUT_POINTS - 1u] >= 1024u) {
            ctx->factory_slot0 = snap;
            ctx->factory_captured = true;
            probe_and_capture_sources(ctx);
        } else {
            rc = -EILSEQ;
        }
    }
    return rc;
}

static int apply_internal_ex(zvp_color_cal_ctx_t *ctx, bool sync_sources, uint64_t now_ms)
{
    if (!ctx) {
        return -EINVAL;
    }
    if (!ctx->factory_captured) {
        int crc = zvp_color_cal_capture_factory(ctx);
        if (crc != 0) {
            ctx->last_apply_rc = crc;
            snprintf(ctx->last_msg, sizeof(ctx->last_msg),
                     ZVP_TR("读取原厂 Slot0 失败 (%d)", "Read Slot0 failed (%d)", "Lỗi đọc ô 0 (%d)", "Slot0 読込失敗 (%d)", "อ่าน Slot0 พลาด (%d)", "Gagal baca Slot0 (%d)", "讀取原廠 Slot0 失敗 (%d)"), crc);
            return crc;
        }
    } else if (!ctx->src_probed) {
        probe_and_capture_sources(ctx);
    }

    sync_active_profile_to_ctx(ctx);
    bool apply_vph = cal_is_active_vph(ctx);
    bool mon_on = cal_monitor_active(ctx);

    zvp_cal_hw_payload_t base_pay;
    resolve_active_base_payload(ctx, &base_pay);

    zvp_cal_hw_payload_t target;
    if (apply_vph) {
        build_ctx_payload(ctx, &base_pay, &target);
    } else {
        target = base_pay;
    }

    int rc = write_slot0_and_trigger(&ctx->ops, &target);
    /* 高频拖拽预览仅刷新实时 Slot0，16 个源槽推迟至停顿 settle 或抬手同步，避免连续 64 次 O_SYNC 写阻塞 UI 线程 */
    if (sync_sources) {
        sync_source_templates(ctx, apply_vph);
        ctx->src_sync_pending = false;
    } else if (ctx->src_active_count > 0u) {
        ctx->src_sync_pending = true;
    }
    ctx->last_apply_rc = rc;
    if (rc == 0) {
        ctx->applied_slot0 = target;
        ctx->has_applied = true;
        /* 单次短延迟写补刷：防止与 VPH 主循环清脏标并发吞触发，不增加稳态读轮询 */
        ctx->settle_pending = true;
        ctx->settle_due_ms = (now_ms > 0u) ? (now_ms + ZVP_CAL_SETTLE_DELAY_MS) : 0u;
        const char *blbl = zvp_cal_bright_label(ctx->active_bright, true);
        if (!ctx->enabled && !mon_on) {
            snprintf(ctx->last_msg, sizeof(ctx->last_msg),
                     ZVP_TR("已关闭 [%s] · 还原出厂校色", "OFF [%s] · Factory cal", "Tắt [%s] · Màu gốc", "切 [%s] · 工場出荷状態へ復元", "ปิด [%s] · คืนค่าโรงงาน", "OFF [%s] · Kal pabrik", "已關閉 [%s] · 還原出廠校色"), blbl);
        } else if (ctx->compare_original) {
            snprintf(ctx->last_msg, sizeof(ctx->last_msg),
                     ZVP_TR("对比原色 [%s] · 出厂/Log原貌", "Compare [%s] · Stock", "So sánh [%s] · Màu gốc", "原色比較 [%s] · 純正表示", "เทียบสีเดิม [%s] · เดิม", "Banding [%s] · Asli", "對比原色 [%s] · 出廠/Log原貌"), blbl);
        } else if (ctx->false_color) {
            const char *rlbl = (ctx->monitor_lut > ZVP_CAL_MON_OFF && ctx->monitor_lut < ZVP_CAL_MON_COUNT)
                                   ? zvp_cal_monitor_label(ctx->monitor_lut, true) : "OFF";
            snprintf(ctx->last_msg, sizeof(ctx->last_msg),
                     ZVP_TR("仅监看 伪色 [%s] · %s%s", "False Color [%s] · %s%s", "Màu giả [%s] · %s%s", "偽色 [%s] · %s%s", "สีหลอก [%s] · %s%s", "False Color [%s] · %s%s", "僅監看 偽色 [%s] · %s%s"),
                     blbl, rlbl, ctx->fc_cfg_bad
                         ? ZVP_TR(" · TXT无效", " · TXT invalid", " · TXT lỗi", " · TXT無効", " · TXT ผิด", " · TXT salah", " · TXT無效") : "");
        } else if (!ctx->enabled && mon_on) {
            snprintf(ctx->last_msg, sizeof(ctx->last_msg),
                     ZVP_TR("仅监看 [%s] · %s (零污染)", "Monitor [%s] · %s (Clean)", "Xem LUT [%s] · %s", "モニタのみ [%s] · %s", "ดู LUT [%s] · %s", "Monitor [%s] · %s (Bersih)", "僅監看 [%s] · %s (零汙染)"),
                     blbl, zvp_cal_monitor_label(ctx->monitor_lut, true));
        } else if (mon_on) {
            snprintf(ctx->last_msg, sizeof(ctx->last_msg),
                     ZVP_TR("校色+%s [%s] · %s", "Cal+%s [%s] · %s", "Cân+%s [%s] · %s", "調整+%s [%s] · %s", "ปรับสี+%s [%s] · %s", "Kal+%s [%s] · %s", "校色+%s [%s] · %s"),
                     zvp_cal_monitor_label(ctx->monitor_lut, true),
                     blbl, zvp_cal_get_preset(ctx->preset_idx)->name);
        } else {
            snprintf(ctx->last_msg, sizeof(ctx->last_msg),
                     ZVP_TR("已生效 [%s] · %s", "Active [%s] · %s", "Đang dùng [%s] · %s", "有効 [%s] · %s", "ทำงาน [%s] · %s", "Aktif [%s] · %s", "已生效 [%s] · %s"),
                     blbl, zvp_cal_get_preset(ctx->preset_idx)->name);
        }
    } else {
        snprintf(ctx->last_msg, sizeof(ctx->last_msg),
                 ZVP_TR("下发 VPH 槽位失败 (%d)", "Write VPH failed (%d)", "Lỗi ghi VPH (%d)", "VPH 書込失敗 (%d)", "เขียน VPH พลาด (%d)", "Gagal tulis VPH (%d)", "下發 VPH 槽位失敗 (%d)"), rc);
    }
    return rc;
}

static int apply_internal(zvp_color_cal_ctx_t *ctx, uint64_t now_ms)
{
    return apply_internal_ex(ctx, true, now_ms);
}

static bool load_cfg_buffer(zvp_color_cal_ctx_t *ctx, const uint8_t *raw, size_t rlen, bool *out_migrated_v1)
{
    if (out_migrated_v1) {
        *out_migrated_v1 = false;
    }
    if (rlen == sizeof(zvp_cal_cfg_disk_t)) {
        const zvp_cal_cfg_disk_t *cfg = (const zvp_cal_cfg_disk_t *)raw;
        if (cfg->magic != ZVP_CAL_CFG_MAGIC || cfg->version != ZVP_CAL_CFG_VERSION) {
            return false;
        }
        uint32_t expect_crc = zvp_cal_crc32(cfg, offsetof(zvp_cal_cfg_disk_t, crc32));
        if (cfg->crc32 != expect_crc) {
            snprintf(ctx->last_msg, sizeof(ctx->last_msg), "%s",
                     ZVP_TR("配置 CRC 校验失败，已忽略", "Cfg CRC error, ignored", "Bỏ qua cấu hình lỗi CRC", "設定CRC不一致のため無視", "ข้ามค่าตั้ง CRC ผิดพลาด", "CRC cfg salah, diabaikan", "配置 CRC 校驗失敗，已忽略"));
            return false;
        }
        ctx->enabled = (cfg->enabled != 0u);
        if (cfg->bright_flags & ZVP_CAL_CFG_BRF_VALID) {
            uint8_t m = cfg->bright_flags & ZVP_CAL_CFG_BRF_MANUAL_MASK;
            ctx->manual_bright = (m < ZVP_CAL_BRIGHT_SUNNY) ? m : (uint8_t)ZVP_CAL_BRIGHT_0;
            ctx->bright_mode = (cfg->bright_flags & ZVP_CAL_CFG_BRF_SUNNY)
                                   ? (uint8_t)ZVP_CAL_BRIGHT_MODE_SUNNY
                                   : (uint8_t)ZVP_CAL_BRIGHT_MODE_MANUAL;
            ctx->active_bright = (ctx->bright_mode == ZVP_CAL_BRIGHT_MODE_SUNNY)
                                     ? (uint8_t)ZVP_CAL_BRIGHT_SUNNY
                                     : ctx->manual_bright;
        } else {
            /* 兼容未写入 bright_flags 的旧版 v2 cal.cfg */
            uint8_t legacy_lv = (cfg->active_bright < ZVP_CAL_BRIGHT_COUNT)
                                    ? cfg->active_bright
                                    : (uint8_t)ZVP_CAL_BRIGHT_0;
            ctx->manual_bright = (legacy_lv < ZVP_CAL_BRIGHT_SUNNY)
                                     ? legacy_lv
                                     : (uint8_t)ZVP_CAL_BRIGHT_0;
            set_bright_state(ctx, legacy_lv);
        }
        ctx->monitor_lut = (cfg->monitor_lut < ZVP_CAL_MON_COUNT)
                               ? cfg->monitor_lut
                               : (uint8_t)ZVP_CAL_MON_OFF;
        ctx->false_color = (cfg->bright_flags & ZVP_CAL_CFG_BRF_FALSE_COLOR) != 0u;
        for (uint32_t b = 0u; b < ZVP_CAL_BRIGHT_COUNT; b++) {
            ctx->profiles[b].preset_idx = (cfg->profiles[b].preset_idx < ZVP_CAL_PRESET_COUNT)
                                              ? cfg->profiles[b].preset_idx
                                              : (uint8_t)ZVP_CAL_PRESET_CUSTOM;
            memset(ctx->profiles[b].reserved, 0, sizeof(ctx->profiles[b].reserved));
            for (uint32_t i = 0u; i < ZVP_CAL_PARAM_COUNT; i++) {
                ctx->profiles[b].params.vals[i] = zvp_cal_clamp_param(cfg->profiles[b].params.vals[i]);
            }
        }
        return true;
    }

    if (rlen == sizeof(zvp_cal_cfg_disk_v1_t)) {
        const zvp_cal_cfg_disk_v1_t *v1 = (const zvp_cal_cfg_disk_v1_t *)raw;
        if (v1->magic != ZVP_CAL_CFG_MAGIC || v1->version != ZVP_CAL_CFG_VERSION_V1) {
            return false;
        }
        uint32_t expect_crc = zvp_cal_crc32(v1, offsetof(zvp_cal_cfg_disk_v1_t, crc32));
        if (v1->crc32 != expect_crc) {
            snprintf(ctx->last_msg, sizeof(ctx->last_msg), "%s",
                     ZVP_TR("配置 CRC 校验失败，已忽略", "Cfg CRC error, ignored", "Bỏ qua cấu hình lỗi CRC", "設定CRC不一致のため無視", "ข้ามค่าตั้ง CRC ผิดพลาด", "CRC cfg salah, diabaikan", "配置 CRC 校驗失敗，已忽略"));
            return false;
        }
        ctx->enabled = (v1->enabled != 0u);
        ctx->false_color = false;
        ctx->bright_mode = ZVP_CAL_BRIGHT_MODE_MANUAL;
        ctx->manual_bright = ZVP_CAL_BRIGHT_0;
        ctx->active_bright = ZVP_CAL_BRIGHT_0;
        uint8_t p_idx = (v1->preset_idx < ZVP_CAL_PRESET_COUNT)
                            ? v1->preset_idx
                            : (uint8_t)ZVP_CAL_PRESET_CUSTOM;
        zvp_cal_params_t migrated;
        for (uint32_t i = 0u; i < ZVP_CAL_PARAM_COUNT; i++) {
            migrated.vals[i] = zvp_cal_clamp_param(v1->params.vals[i]);
        }
        for (uint32_t b = 0u; b < ZVP_CAL_BRIGHT_COUNT; b++) {
            ctx->profiles[b].preset_idx = p_idx;
            memset(ctx->profiles[b].reserved, 0, sizeof(ctx->profiles[b].reserved));
            ctx->profiles[b].params = migrated;
        }
        if (out_migrated_v1) {
            *out_migrated_v1 = true;
        }
        return true;
    }

    return false;
}

int zvp_color_cal_boot_activate(zvp_color_cal_ctx_t *ctx)
{
    if (!ctx) {
        return -EINVAL;
    }
    (void)zvp_color_cal_capture_factory(ctx);
    (void)load_falsecolor_cfg(ctx);

    if (!ctx->ops.read_file) {
        return 0;
    }

    uint8_t raw[sizeof(zvp_cal_cfg_disk_t)];
    size_t rlen = 0u;
    memset(raw, 0, sizeof(raw));
    int rc = ctx->ops.read_file(ZVP_CAL_CFG_PATH, raw, sizeof(raw), &rlen);
    if (rc != 0 || rlen == 0u) {
        /* 首次运行尚未落盘 cal.cfg 属正常态，保持默认未开启 */
        return 0;
    }

    ctx->last_msg[0] = '\0';
    bool migrated_v1 = false;
    if (!load_cfg_buffer(ctx, raw, rlen, &migrated_v1)) {
        if (ctx->last_msg[0] == '\0') {
            snprintf(ctx->last_msg, sizeof(ctx->last_msg), "%s",
                     ZVP_TR("配置格式异常，已忽略", "Invalid cfg format, ignored", "Bỏ qua cấu hình sai định dạng", "設定形式異常のため無視", "ข้ามค่าตั้งรูปแบบผิด", "Format cfg salah, diabaikan", "配置格式異常，已忽略"));
        }
        return -EBADMSG;
    }

    ctx->compare_original = false;
    /* 以索尼硬件/NVRAM 为单一真源：开机若硬件可读取则对齐，否则保留 cfg 值等待 tick 有界重试，绝不反写覆盖硬件 */
    uint8_t hw_lv = ZVP_CAL_BRIGHT_0;
    if (poll_hw_bright(ctx, &hw_lv)) {
        set_bright_state(ctx, hw_lv);
        ctx->has_hw_bright = true;
    }
    sync_active_profile_to_ctx(ctx);
    ctx->cfg_dirty = migrated_v1;
    ctx->cfg_dirty_ms = 0u;

    if (ctx->enabled || cal_monitor_active(ctx)) {
        int rc = apply_internal(ctx, 0u);
        ctx->boot_reapply_stage = 1u;
        ctx->boot_reapply_due_ms = 0u;
        return rc;
    }
    snprintf(ctx->last_msg, sizeof(ctx->last_msg), "%s",
             ZVP_TR("已读取配置 · 当前未开启", "Cfg loaded · Currently OFF", "Đã nạp cấu hình · Đang tắt", "設定読込済 · 現在オフ", "โหลดค่าแล้ว · ตอนนี้ปิด", "Cfg dimuat · Kini OFF", "已讀取配置 · 當前未開啟"));
    return 0;
}

int zvp_color_cal_apply(zvp_color_cal_ctx_t *ctx, bool persist_cfg, uint64_t now_ms)
{
    if (!ctx) {
        return -EINVAL;
    }
    cancel_boot_reapply(ctx);
    int rc = apply_internal(ctx, now_ms);
    if (persist_cfg) {
        ctx->cfg_dirty = true;
        ctx->cfg_dirty_ms = now_ms;
    }
    return rc;
}

int zvp_color_cal_set_enabled(zvp_color_cal_ctx_t *ctx, bool enable, bool persist_cfg, uint64_t now_ms)
{
    if (!ctx) {
        return -EINVAL;
    }
    cancel_boot_reapply(ctx);
    ctx->enabled = enable;
    if (!enable && !cal_monitor_active(ctx)) {
        ctx->compare_original = false;
    }
    int rc = apply_internal(ctx, now_ms);
    if (persist_cfg) {
        ctx->cfg_dirty = true;
        ctx->cfg_dirty_ms = now_ms;
        (void)zvp_color_cal_flush_cfg(ctx);
    }
    return rc;
}

int zvp_color_cal_set_monitor_lut(zvp_color_cal_ctx_t *ctx, uint8_t mode, bool persist_cfg, uint64_t now_ms)
{
    if (!ctx || mode >= ZVP_CAL_MON_COUNT) {
        return -EINVAL;
    }
    cancel_boot_reapply(ctx);
    ctx->monitor_lut = mode;
    ctx->compare_original = false;
    int rc = apply_internal(ctx, now_ms);
    if (persist_cfg) {
        ctx->cfg_dirty = true;
        ctx->cfg_dirty_ms = now_ms;
        (void)zvp_color_cal_flush_cfg(ctx);
    }
    return rc;
}

int zvp_color_cal_set_false_color(zvp_color_cal_ctx_t *ctx, bool enable, bool persist_cfg, uint64_t now_ms)
{
    if (!ctx) {
        return -EINVAL;
    }
    cancel_boot_reapply(ctx);
    if (enable && !ctx->false_color) {
        /* 每次开启时重读 SD 卡配置，用户改完 CONFIG/FC.TXT 重新开关即可生效 */
        (void)load_falsecolor_cfg(ctx);
    }
    ctx->false_color = enable;
    ctx->compare_original = false;
    int rc = apply_internal(ctx, now_ms);
    if (persist_cfg) {
        ctx->cfg_dirty = true;
        ctx->cfg_dirty_ms = now_ms;
        (void)zvp_color_cal_flush_cfg(ctx);
    }
    return rc;
}

int zvp_color_cal_reload_falsecolor(zvp_color_cal_ctx_t *ctx)
{
    if (!ctx) {
        return -EINVAL;
    }
    return load_falsecolor_cfg(ctx);
}

int zvp_color_cal_cycle_monitor_lut(zvp_color_cal_ctx_t *ctx, int step, bool persist_cfg, uint64_t now_ms)
{
    if (!ctx) {
        return -EINVAL;
    }
    int cnt = (int)ZVP_CAL_MON_COUNT;
    int cur = (ctx->monitor_lut < ZVP_CAL_MON_COUNT) ? (int)ctx->monitor_lut : 0;
    int next = ((cur + step) % cnt + cnt) % cnt;
    return zvp_color_cal_set_monitor_lut(ctx, (uint8_t)next, persist_cfg, now_ms);
}

int zvp_color_cal_toggle_compare(zvp_color_cal_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx) {
        return -EINVAL;
    }
    cancel_boot_reapply(ctx);
    if (!ctx->enabled && !cal_monitor_active(ctx)) {
        /* 关闭状态下按“对比原色”直接开启校色方便即时对比 */
        ctx->enabled = true;
        ctx->compare_original = false;
        ctx->cfg_dirty = true;
        ctx->cfg_dirty_ms = now_ms;
    } else {
        ctx->compare_original = !ctx->compare_original;
    }
    return apply_internal(ctx, now_ms);
}

int zvp_color_cal_select_preset(zvp_color_cal_ctx_t *ctx, uint8_t preset_idx, bool persist_cfg, uint64_t now_ms)
{
    if (!ctx || preset_idx >= ZVP_CAL_PRESET_COUNT) {
        return -EINVAL;
    }
    cancel_boot_reapply(ctx);
    uint8_t target_bright = s_cal_presets[preset_idx].bright_level;
    bool switched_bright = false;
    if (target_bright < ZVP_CAL_BRIGHT_COUNT &&
        (ctx->active_bright != target_bright || !ctx->has_hw_bright)) {
        save_ctx_to_active_profile(ctx);
        if (ctx->ops.set_bright_level) {
            int hw_rc = ctx->ops.set_bright_level(target_bright);
            if (hw_rc < 0) {
                snprintf(ctx->last_msg, sizeof(ctx->last_msg),
                         ZVP_TR("切换原生亮度失败 (%d)", "Set bright failed (%d)", "Lỗi đặt độ sáng (%d)", "純正明るさ切替失敗 (%d)", "เปลี่ยนความสว่างพลาด (%d)", "Gagal atur cerah (%d)", "切換原生亮度失敗 (%d)"), hw_rc);
                return hw_rc;
            }
        }
        ctx->bright_probe_tries = 0u;
        set_bright_state(ctx, target_bright);
        ctx->has_hw_bright = (ctx->ops.get_bright_level != NULL || ctx->ops.set_bright_level != NULL);
        if (ctx->ops.set_bright_level != NULL && ctx->ops.sync_hw_backup != NULL) {
            ctx->hw_bright_sync_pending = true;
            ctx->hw_bright_sync_target  = target_bright;
            ctx->hw_bright_sync_tries   = 0u;
            ctx->hw_bright_sync_next_ms = (now_ms > 0u) ? (now_ms + 30u) : 0u;
        } else {
            ctx->hw_bright_sync_pending = false;
        }
        switched_bright = true;
    }
    ctx->preset_idx = preset_idx;
    if (preset_idx != ZVP_CAL_PRESET_CUSTOM) {
        ctx->params = s_cal_presets[preset_idx].params;
    }
    save_ctx_to_active_profile(ctx);
    ctx->enabled = true;
    ctx->compare_original = false;
    int rc = apply_internal(ctx, now_ms);
    if (persist_cfg) {
        ctx->cfg_dirty = true;
        ctx->cfg_dirty_ms = now_ms;
        if (switched_bright) {
            (void)zvp_color_cal_flush_cfg(ctx);
        }
    }
    return rc;
}

int zvp_color_cal_select_bright(zvp_color_cal_ctx_t *ctx, uint8_t level, bool set_hw, bool persist_cfg, uint64_t now_ms)
{
    if (!ctx || level >= ZVP_CAL_BRIGHT_COUNT) {
        return -EINVAL;
    }
    cancel_boot_reapply(ctx);
    save_ctx_to_active_profile(ctx);
    if (set_hw && ctx->ops.set_bright_level) {
        int hw_rc = ctx->ops.set_bright_level(level);
        if (hw_rc < 0) {
            snprintf(ctx->last_msg, sizeof(ctx->last_msg),
                     ZVP_TR("切换原生亮度失败 (%d)", "Set bright failed (%d)", "Lỗi đặt độ sáng (%d)", "純正明るさ切替失敗 (%d)", "เปลี่ยนความสว่างพลาด (%d)", "Gagal atur cerah (%d)", "切換原生亮度失敗 (%d)"), hw_rc);
            return hw_rc;
        }
    }
    ctx->bright_probe_tries = 0u;
    set_bright_state(ctx, level);
    if (set_hw || !ctx->has_hw_bright) {
        ctx->has_hw_bright = (ctx->ops.get_bright_level != NULL || ctx->ops.set_bright_level != NULL);
    }
    if (set_hw && ctx->ops.set_bright_level != NULL && ctx->ops.sync_hw_backup != NULL) {
        ctx->hw_bright_sync_pending = true;
        ctx->hw_bright_sync_target  = level;
        ctx->hw_bright_sync_tries   = 0u;
        ctx->hw_bright_sync_next_ms = (now_ms > 0u) ? (now_ms + 30u) : 0u;
    } else {
        ctx->hw_bright_sync_pending = false;
    }
    sync_active_profile_to_ctx(ctx);
    ctx->compare_original = false;
    int rc = 0;
    if (ctx->enabled || ctx->factory_captured) {
        rc = apply_internal(ctx, now_ms);
    } else {
        snprintf(ctx->last_msg, sizeof(ctx->last_msg),
                 ZVP_TR("亮度已切至 %s · 校色未开启", "Bright %s · Cal OFF", "Sáng %s · Tắt cân màu", "明るさ %s · キャリブ切", "ความสว่าง %s · ปรับสีปิด", "Cerah %s · Kal OFF", "亮度已切至 %s · 校色未開啟"),
                 zvp_cal_bright_label(level, true));
    }
    if (persist_cfg) {
        ctx->cfg_dirty = true;
        ctx->cfg_dirty_ms = now_ms;
        /* 离散点击立即原子落盘，避免刚切完晴朗或手动档直接关机丢失 cal.cfg */
        (void)zvp_color_cal_flush_cfg(ctx);
    }
    return rc;
}

int zvp_color_cal_step_bright(zvp_color_cal_ctx_t *ctx, int delta, bool persist_cfg, uint64_t now_ms)
{
    if (!ctx) {
        return -EINVAL;
    }
    int cur = (ctx->active_bright < ZVP_CAL_BRIGHT_COUNT) ? (int)ctx->active_bright : (int)ZVP_CAL_BRIGHT_0;
    int cnt = (int)ZVP_CAL_BRIGHT_COUNT;
    int next = ((cur + delta) % cnt + cnt) % cnt;
    return zvp_color_cal_select_bright(ctx, (uint8_t)next, true, persist_cfg, now_ms);
}

static bool sync_external_bright_core(zvp_color_cal_ctx_t *ctx, uint64_t now_ms,
                                      bool allow_vph_write, bool *out_vph_written)
{
    if (out_vph_written) {
        *out_vph_written = false;
    }
    if (!ctx || ctx->hw_bright_sync_pending) {
        return false;
    }
    uint8_t hw_lv = ZVP_CAL_BRIGHT_0;
    if (!poll_hw_bright(ctx, &hw_lv)) {
        return false;
    }
    if (ctx->has_hw_bright && hw_lv == ctx->active_bright) {
        return false;
    }
    save_ctx_to_active_profile(ctx);
    set_bright_state(ctx, hw_lv);
    ctx->has_hw_bright = true;
    sync_active_profile_to_ctx(ctx);
    ctx->cfg_dirty = true;
    ctx->cfg_dirty_ms = now_ms;
    if (cal_is_active_vph(ctx) && ctx->factory_captured && allow_vph_write) {
        if (apply_internal(ctx, now_ms) == 0) {
            ctx->reapply_count++;
            if (out_vph_written) {
                *out_vph_written = true;
            }
        }
    }
    return true;
}

bool zvp_color_cal_sync_external_bright(zvp_color_cal_ctx_t *ctx, uint64_t now_ms)
{
    return sync_external_bright_core(ctx, now_ms, true, NULL);
}

int zvp_color_cal_step_param_ex(zvp_color_cal_ctx_t *ctx, zvp_cal_param_t param, int delta,
                                bool sync_sources, uint64_t now_ms)
{
    if (!ctx || (uint32_t)param >= ZVP_CAL_PARAM_COUNT) {
        return -EINVAL;
    }
    cancel_boot_reapply(ctx);
    ctx->params.vals[param] = zvp_cal_clamp_param((int)ctx->params.vals[param] + delta);
    ctx->preset_idx = ZVP_CAL_PRESET_CUSTOM;
    save_ctx_to_active_profile(ctx);
    ctx->enabled = true;
    ctx->compare_original = false;
    ctx->cfg_dirty = true;
    ctx->cfg_dirty_ms = now_ms;
    return apply_internal_ex(ctx, sync_sources, now_ms);
}

int zvp_color_cal_step_param(zvp_color_cal_ctx_t *ctx, zvp_cal_param_t param, int delta, uint64_t now_ms)
{
    return zvp_color_cal_step_param_ex(ctx, param, delta, true, now_ms);
}

void zvp_color_cal_flush_sources(zvp_color_cal_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized || !ctx->src_sync_pending) {
        return;
    }
    sync_source_templates(ctx, cal_is_active_vph(ctx));
    ctx->src_sync_pending = false;
}

int zvp_color_cal_reset_params(zvp_color_cal_ctx_t *ctx, bool persist_cfg, uint64_t now_ms)
{
    if (!ctx) {
        return -EINVAL;
    }
    cancel_boot_reapply(ctx);
    zvp_cal_params_zero(&ctx->params);
    ctx->preset_idx = ZVP_CAL_PRESET_CUSTOM;
    save_ctx_to_active_profile(ctx);
    ctx->compare_original = false;
    int rc = apply_internal(ctx, now_ms);
    if (persist_cfg) {
        ctx->cfg_dirty = true;
        ctx->cfg_dirty_ms = now_ms;
        (void)zvp_color_cal_flush_cfg(ctx);
    }
    return rc;
}

int zvp_color_cal_verify_once(zvp_color_cal_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized) {
        return 0;
    }
    if (!cal_is_active_vph(ctx)) {
        bool br_written = false;
        (void)sync_external_bright_core(ctx, ctx->cfg_dirty_ms, true, &br_written);
        if (br_written) {
            ctx->wake_reapply_count++;
        }
        return 0;
    }

    /* #204: 唤醒校验前先确认 VPH dirty_flag=0 且 active_slot/src_sel 合法，忙态返回 -EBUSY 不消耗次数 */
    bool have_sel = false;
    uint32_t src_sel = ZVP_CAL_VPH_SRC_COUNT;
    int idle_rc = check_vph_idle_and_sample(ctx, &have_sel, &src_sel);
    (void)have_sel;
    (void)src_sel;
    if (idle_rc != 0) {
        return idle_rc;
    }

    /* 每次唤醒允许在 VPH 稳态门禁 (dirty_flag=0) 下按需校验与恢复 (#203)，不再死锁于开机 1 次上限 */
    bool bright_vph_written = false;
    (void)sync_external_bright_core(ctx, ctx->cfg_dirty_ms, true, &bright_vph_written);
    if (bright_vph_written) {
        ctx->wake_reapply_count++;
    }
    if (!cal_is_active_vph(ctx)) {
        return 0;
    }
    if (bright_vph_written && ctx->has_applied) {
        return 1;
    }
    if (!ctx->factory_captured || !ctx->has_applied) {
        int rc = apply_internal_ex(ctx, false, 0u);
        if (rc == 0) {
            uint8_t restored_cnt = 0u;
            for (uint32_t i = 0u; i < ZVP_CAL_VPH_SRC_COUNT; i++) {
                if (!ctx->src_active[i]) continue;
                bool restored = false;
                if (check_or_restore_single_source(ctx, i, true, NULL, &restored) == 0 && restored) {
                    restored_cnt++;
                }
            }
            ctx->last_verify_src_restored = (restored_cnt > 0u);
            ctx->settle_pending = true;
            ctx->settle_due_ms = 0u;
            ctx->src_sync_pending = false;
            ctx->reapply_count++;
            ctx->wake_reapply_count++;
            return 1;
        }
        return rc;
    }
    if (!ctx->ops.phys_read) {
        return -ENOSYS;
    }
    uint16_t cur_mtx[ZVP_CAL_MTX_ELEMS];
    uint16_t cur_ch0_pt1 = 0u;
    int rc = ctx->ops.phys_read(ZVP_CAL_VPH_PA_SLOT0_MTXA, cur_mtx, sizeof(cur_mtx));
    if (rc != 0) {
        return rc;
    }
    rc = ctx->ops.phys_read(ZVP_CAL_VPH_PA_SLOT0_LUT + 2u, &cur_ch0_pt1, sizeof(cur_ch0_pt1));
    if (rc != 0) {
        return rc;
    }
    bool slot0_ok = slot0_matches_any_expected(ctx, cur_mtx, cur_ch0_pt1);
    uint8_t mismatch_cnt = 0u;
    for (uint32_t i = 0u; i < ZVP_CAL_VPH_SRC_COUNT; i++) {
        if (!ctx->src_active[i]) continue;
        bool mm = false;
        (void)check_or_restore_single_source(ctx, i, false, &mm, NULL);
        if (mm) {
            mismatch_cnt++;
        }
    }
    if (slot0_ok && mismatch_cnt == 0u) {
        return 0;
    }

    /* 逐槽核对并仅重写真正被固件还原的源模板 + Slot0，配合 80ms settle 防止单次 DIRTY_FLAG 被吞 (#29/#203/#204) */
    uint8_t restored_cnt = 0u;
    for (uint32_t i = 0u; i < ZVP_CAL_VPH_SRC_COUNT; i++) {
        if (!ctx->src_active[i]) continue;
        bool restored = false;
        if (check_or_restore_single_source(ctx, i, true, NULL, &restored) == 0 && restored) {
            restored_cnt++;
        }
    }
    ctx->last_verify_src_restored = (restored_cnt > 0u);

    zvp_cal_hw_payload_t target;
    zvp_cal_hw_payload_t base_pay;
    resolve_active_base_payload(ctx, &base_pay);
    build_ctx_payload(ctx, &base_pay, &target);
    rc = write_slot0_and_trigger(&ctx->ops, &target);
    if (rc == 0) {
        ctx->applied_slot0 = target;
        ctx->settle_pending = true;
        ctx->settle_due_ms = 0u;
        ctx->reapply_count++;
        ctx->wake_reapply_count++;
        return 1;
    }
    return rc;
}

/* 冷启动 LiveView (VdfCh 41 setYUV) 就绪事件驱动补刷 (#203)：
 * 解决部分 2.03 机身 LiveView 晚于 +6s 固定窗口就绪导致的冷启动原厂色问题。 */
int zvp_color_cal_on_liveview_ready(zvp_color_cal_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx || !ctx->initialized || !cal_is_active_vph(ctx) || ctx->compare_original) {
        return 0;
    }
    bool have_sel = false;
    uint32_t src_sel = ZVP_CAL_VPH_SRC_COUNT;
    int idle_rc = check_vph_idle_and_sample(ctx, &have_sel, &src_sel);
    if (idle_rc != 0) {
        return idle_rc;
    }

    (void)zvp_color_cal_sync_external_bright(ctx, now_ms);
    if (!ctx->factory_captured) {
        (void)zvp_color_cal_capture_factory(ctx);
    } else if (!ctx->src_probed) {
        probe_and_capture_sources(ctx);
    }
    if (!ctx->factory_captured) {
        return -EAGAIN;
    }

    bool need_write = !ctx->has_applied;
    bool src_mismatch = false;
    if (!need_write && ctx->ops.phys_read) {
        uint16_t cur_mtx[ZVP_CAL_MTX_ELEMS];
        uint16_t cur_ch0_pt1 = 0u;
        if (ctx->ops.phys_read(ZVP_CAL_VPH_PA_SLOT0_MTXA, cur_mtx, sizeof(cur_mtx)) == 0 &&
            ctx->ops.phys_read(ZVP_CAL_VPH_PA_SLOT0_LUT + 2u, &cur_ch0_pt1, sizeof(cur_ch0_pt1)) == 0) {
            if (!slot0_matches_any_expected(ctx, cur_mtx, cur_ch0_pt1)) {
                need_write = true;
            }
        }
    }
    if (have_sel) {
        (void)check_or_restore_single_source(ctx, src_sel, false, &src_mismatch, NULL);
        if (src_mismatch) {
            need_write = true;
        }
    }
    if (!need_write && ctx->src_patched) {
        return 0;
    }

    ctx->src_patched = false;
    sync_source_templates(ctx, true);
    ctx->last_verify_src_restored = (ctx->src_patched);

    sync_active_profile_to_ctx(ctx);
    zvp_cal_hw_payload_t base_pay;
    resolve_active_base_payload(ctx, &base_pay);
    zvp_cal_hw_payload_t target;
    build_ctx_payload(ctx, &base_pay, &target);
    int rc = write_slot0_and_trigger(&ctx->ops, &target);
    if (rc == 0) {
        ctx->applied_slot0 = target;
        ctx->has_applied = true;
        ctx->src_sync_pending = false;
        ctx->reapply_count++;
        cancel_boot_reapply(ctx);
        return 1;
    }
    return rc;
}

bool zvp_color_cal_needs_fast_tick(const zvp_color_cal_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized) {
        return false;
    }
    if (ctx->cfg_dirty || ctx->hw_bright_sync_pending || ctx->src_sync_pending) {
        return true;
    }
    if (!ctx->has_hw_bright && ctx->ops.get_bright_level != NULL && ctx->bright_probe_tries < 20u) {
        return true;
    }
    if (cal_is_active_vph(ctx) && (!ctx->factory_captured || !ctx->has_applied)) {
        return true;
    }
    return false;
}

void zvp_color_cal_tick(zvp_color_cal_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx || !ctx->initialized) {
        return;
    }

    if (ctx->cfg_dirty && now_ms >= ctx->cfg_dirty_ms &&
        (now_ms - ctx->cfg_dirty_ms) >= ZVP_CAL_CFG_SAVE_DEBOUNCE_MS) {
        (void)zvp_color_cal_flush_cfg(ctx);
    }

    if (ctx->settle_pending && ctx->has_applied) {
        if (ctx->settle_due_ms == 0u) {
            ctx->settle_due_ms = now_ms + ZVP_CAL_SETTLE_DELAY_MS;
        } else if (now_ms >= ctx->settle_due_ms) {
            (void)write_slot0_and_trigger(&ctx->ops, &ctx->applied_slot0);
            if (ctx->src_sync_pending) {
                sync_source_templates(ctx, cal_is_active_vph(ctx));
                ctx->src_sync_pending = false;
            }
            ctx->settle_pending = false;
            ctx->settle_due_ms = 0u;
        }
    }

    if (ctx->hw_bright_sync_pending) {
        if (ctx->hw_bright_sync_next_ms == 0u || now_ms >= ctx->hw_bright_sync_next_ms) {
            uint8_t hw_lv = ZVP_CAL_BRIGHT_0;
            bool ok = poll_hw_bright(ctx, &hw_lv);
            ctx->hw_bright_sync_tries++;
            if (ok && hw_lv == ctx->hw_bright_sync_target) {
                if (ctx->ops.sync_hw_backup) {
                    (void)ctx->ops.sync_hw_backup();
                }
                ctx->hw_bright_sync_pending = false;
            } else if (ctx->hw_bright_sync_tries >= 40u) {
                if (ctx->ops.sync_hw_backup) {
                    (void)ctx->ops.sync_hw_backup();
                }
                ctx->hw_bright_sync_pending = false;
            } else {
                ctx->hw_bright_sync_next_ms = now_ms + 30u;
            }
        }
    }

    bool need_hw_br = (!ctx->hw_bright_sync_pending && !ctx->has_hw_bright &&
                       ctx->ops.get_bright_level != NULL && ctx->bright_probe_tries < 20u);
    bool need_vph = (cal_is_active_vph(ctx) && (!ctx->factory_captured || !ctx->has_applied));
    /* 仅在开机早期 VPH/亮度模型尚未就绪时做有界按需补刷，就绪并固化后平时 0 轮询 */
    if (need_hw_br || need_vph) {
        if (ctx->last_retry_ms == 0u ||
            (now_ms >= ctx->last_retry_ms &&
             (now_ms - ctx->last_retry_ms) >= ZVP_CAL_BOOT_RETRY_MS)) {
            ctx->last_retry_ms = now_ms;
            if (need_hw_br) {
                ctx->bright_probe_tries++;
                (void)zvp_color_cal_sync_external_bright(ctx, now_ms);
            }
            if (cal_is_active_vph(ctx) && (!ctx->factory_captured || !ctx->has_applied)) {
                if (apply_internal(ctx, now_ms) == 0) {
                    ctx->reapply_count++;
                }
            }
        }
    }

    /* 冷启动多阶段强触发（+1.2s / +3.0s / +6.0s）：兜底应对晚于 80ms 完成初始化的 VPH/LiveView 管线 */
    if (ctx->boot_reapply_stage >= 1u && ctx->boot_reapply_stage <= 3u) {
        if (!cal_is_active_vph(ctx) || ctx->compare_original) {
            cancel_boot_reapply(ctx);
        } else if (ctx->boot_reapply_due_ms == 0u) {
            ctx->boot_reapply_due_ms = now_ms + ZVP_CAL_BOOT_REAPPLY_DELAY1_MS;
        } else if (now_ms >= ctx->boot_reapply_due_ms) {
            bool bright_switched = zvp_color_cal_sync_external_bright(ctx, now_ms);
            if (!ctx->factory_captured) {
                (void)zvp_color_cal_capture_factory(ctx);
            } else if (!ctx->src_probed) {
                probe_and_capture_sources(ctx);
            }

            if (ctx->factory_captured) {
                bool dram_clobbered = !ctx->has_applied;
                if (!dram_clobbered && ctx->ops.phys_read) {
                    uint16_t cur_mtx[ZVP_CAL_MTX_ELEMS];
                    uint16_t cur_ch0_pt1 = 0u;
                    if (ctx->ops.phys_read(ZVP_CAL_VPH_PA_SLOT0_MTXA, cur_mtx, sizeof(cur_mtx)) == 0 &&
                        ctx->ops.phys_read(ZVP_CAL_VPH_PA_SLOT0_LUT + 2u, &cur_ch0_pt1, sizeof(cur_ch0_pt1)) == 0) {
                        if (!slot0_matches_any_expected(ctx, cur_mtx, cur_ch0_pt1)) {
                            dram_clobbered = true;
                        }
                    }
                }

                /* 强制重新核对并下发所有活跃源模板，防止 DRAM 被固件开机初始化覆盖回出厂表 */
                ctx->src_patched = false;
                sync_source_templates(ctx, true);

                sync_active_profile_to_ctx(ctx);
                zvp_cal_hw_payload_t base_pay;
                resolve_active_base_payload(ctx, &base_pay);
                zvp_cal_hw_payload_t target;
                build_ctx_payload(ctx, &base_pay, &target);
                if (write_slot0_and_trigger(&ctx->ops, &target) == 0) {
                    ctx->applied_slot0 = target;
                    ctx->has_applied = true;
                    ctx->src_sync_pending = false;
                }

                if (dram_clobbered && !bright_switched) {
                    ctx->reapply_count++;
                }
            }

            if (ctx->boot_reapply_stage < 3u) {
                uint64_t next_delay = (ctx->boot_reapply_stage == 1u)
                                          ? (uint64_t)ZVP_CAL_BOOT_REAPPLY_DELAY2_MS
                                          : (uint64_t)ZVP_CAL_BOOT_REAPPLY_DELAY3_MS;
                ctx->boot_reapply_stage++;
                ctx->boot_reapply_due_ms = now_ms + next_delay;
            } else {
                cancel_boot_reapply(ctx);
            }
        }
    }
}

int zvp_color_cal_flush_cfg(zvp_color_cal_ctx_t *ctx)
{
    if (!ctx) {
        return -EINVAL;
    }
    ctx->cfg_dirty = false;
    if (!ctx->ops.atomic_write_file) {
        return -ENOSYS;
    }

    save_ctx_to_active_profile(ctx);
    zvp_cal_cfg_disk_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.magic = ZVP_CAL_CFG_MAGIC;
    cfg.version = ZVP_CAL_CFG_VERSION;
    cfg.enabled = ctx->enabled ? 1u : 0u;
    cfg.active_bright = (ctx->active_bright < ZVP_CAL_BRIGHT_COUNT) ? ctx->active_bright : (uint8_t)ZVP_CAL_BRIGHT_0;
    cfg.monitor_lut = (ctx->monitor_lut < ZVP_CAL_MON_COUNT) ? ctx->monitor_lut : (uint8_t)ZVP_CAL_MON_OFF;
    uint8_t manual_m = (ctx->manual_bright < ZVP_CAL_BRIGHT_SUNNY) ? ctx->manual_bright : (uint8_t)ZVP_CAL_BRIGHT_0;
    bool is_sunny = (ctx->bright_mode == ZVP_CAL_BRIGHT_MODE_SUNNY || ctx->active_bright == ZVP_CAL_BRIGHT_SUNNY);
    cfg.bright_flags = (uint8_t)(ZVP_CAL_CFG_BRF_VALID |
                                 (is_sunny ? ZVP_CAL_CFG_BRF_SUNNY : 0u) |
                                 (ctx->false_color ? ZVP_CAL_CFG_BRF_FALSE_COLOR : 0u) |
                                 (manual_m & ZVP_CAL_CFG_BRF_MANUAL_MASK));
    for (uint32_t b = 0u; b < ZVP_CAL_BRIGHT_COUNT; b++) {
        cfg.profiles[b].preset_idx = (ctx->profiles[b].preset_idx < ZVP_CAL_PRESET_COUNT)
                                         ? ctx->profiles[b].preset_idx
                                         : (uint8_t)ZVP_CAL_PRESET_CUSTOM;
        for (uint32_t i = 0u; i < ZVP_CAL_PARAM_COUNT; i++) {
            cfg.profiles[b].params.vals[i] = zvp_cal_clamp_param(ctx->profiles[b].params.vals[i]);
        }
    }
    cfg.crc32 = zvp_cal_crc32(&cfg, offsetof(zvp_cal_cfg_disk_t, crc32));
    return ctx->ops.atomic_write_file(ZVP_CAL_CFG_DIR, ZVP_CAL_CFG_PATH, &cfg, sizeof(cfg));
}

int zvp_color_cal_shutdown_reset(zvp_color_cal_ctx_t *ctx, bool delete_cfg)
{
    if (!ctx) {
        return -EINVAL;
    }
    const uint8_t prev_bright = ctx->active_bright;
    if (ctx->hw_bright_sync_pending && ctx->ops.sync_hw_backup) {
        (void)ctx->ops.sync_hw_backup();
    }
    ctx->enabled = false;
    ctx->monitor_lut = ZVP_CAL_MON_OFF;
    ctx->false_color = false;
    ctx->compare_original = false;
    ctx->hw_bright_sync_pending = false;
    ctx->hw_bright_sync_tries = 0u;
    ctx->hw_bright_sync_next_ms = 0u;
    ctx->bright_mode = ZVP_CAL_BRIGHT_MODE_MANUAL;
    ctx->manual_bright = ZVP_CAL_BRIGHT_0;
    ctx->active_bright = ZVP_CAL_BRIGHT_0;
    ctx->cfg_dirty = false;
    ctx->settle_pending = false;
    ctx->settle_due_ms = 0u;
    ctx->src_sync_pending = false;
    ctx->last_retry_ms = 0u;
    ctx->reapply_count = 0u;
    ctx->wake_reapply_count = 0u;
    cancel_boot_reapply(ctx);
    reset_all_profiles(ctx);
    snprintf(ctx->last_msg, sizeof(ctx->last_msg), "%s",
             ZVP_TR("未开启 · 使用出厂面板校准", "OFF · Factory panel cal", "Tắt · Màu LCD gốc", "切 · 工場出荷液晶キャリブ", "ปิด · ใช้สีจอโรงงาน", "OFF · Kalibrasi pabrik", "未開啟 · 使用出廠面板校準"));

    int rc = 0;
    /* 仅安全复位 (delete_cfg=true) 时把预设（如 @老陈 → +1 档）改写的原生显示器亮度同步回标准档（手动 0）；
     * 正常关机退出 (delete_cfg=false) 绝不得改写用户当前的原生硬件亮度设置。 */
    if (delete_cfg && prev_bright != ZVP_CAL_BRIGHT_0 && ctx->ops.set_bright_level) {
        int hw_rc = ctx->ops.set_bright_level(ZVP_CAL_BRIGHT_0);
        if (hw_rc < 0) {
            snprintf(ctx->last_msg, sizeof(ctx->last_msg),
                     ZVP_TR("恢复原生亮度失败 (%d)", "Restore bright failed (%d)", "Lỗi khôi phục độ sáng (%d)", "明るさ復元失敗 (%d)", "คืนค่าความสว่างพลาด (%d)", "Gagal pulih cerah (%d)", "恢復原生亮度失敗 (%d)"), hw_rc);
            rc = hw_rc;
        } else {
            ctx->has_hw_bright = true;
            uint8_t hw_now = ZVP_CAL_BRIGHT_0;
            if (poll_hw_bright(ctx, &hw_now) && hw_now == ZVP_CAL_BRIGHT_0) {
                if (ctx->ops.sync_hw_backup) {
                    (void)ctx->ops.sync_hw_backup();
                }
            } else if (ctx->ops.sync_hw_backup) {
                /* ModelDisplay 异步落定：交给 tick 回读确认后再 sync Backup */
                ctx->hw_bright_sync_pending = true;
                ctx->hw_bright_sync_target = ZVP_CAL_BRIGHT_0;
                ctx->hw_bright_sync_tries = 0u;
                ctx->hw_bright_sync_next_ms = 0u;
            }
        }
    }
    sync_source_templates(ctx, false);
    if (ctx->factory_captured) {
        zvp_cal_hw_payload_t base_pay;
        resolve_active_base_payload(ctx, &base_pay);
        int slot_rc = write_slot0_and_trigger(&ctx->ops, &base_pay);
        if (rc == 0) {
            rc = slot_rc;
        }
        ctx->applied_slot0 = base_pay;
        ctx->has_applied = (slot_rc == 0);
    }
    if (delete_cfg && ctx->ops.remove_file) {
        (void)ctx->ops.remove_file(ZVP_CAL_CFG_PATH);
    }
    return rc;
}
