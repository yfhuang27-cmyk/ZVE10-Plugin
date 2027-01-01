#include "zvp_core.h"
#if ZVP_FEAT_ASPECT
#include "zvp_aspect.h"
#endif
#if ZVP_FEAT_COLOR_CAL
#include "zvp_color_cal.h"
#endif
#if ZVP_FEAT_HIRES
#include "zvp_hires.h"
#include "zvp_opengate.h"
#endif
#if ZVP_FEAT_LUT
#include "zvp_lut.h"
#include "zvp_zplook_builtins.h"
#endif
#if ZVP_FEAT_PALETTE
#include "zvp_palette.h"
#endif
#include "zvp_i18n.h"
#if ZVP_FEAT_SOUND
#include "zvp_sound.h"
#endif

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#if !defined(ZVP_LANG_JA) && !defined(ZVP_LANG_TW)
static bool has_cjk_utf8(const char *s)
{
    if (!s) return false;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (p[0] >= 0xE4u && p[0] <= 0xE9u && p[1] >= 0x80u && p[2] >= 0x80u) {
            return true;
        }
        p++;
    }
    return false;
}
#endif

#if defined(ZVP_LANG_TH)
static bool has_thai_utf8(const char *s)
{
    if (!s) return false;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        /* U+0E00..U+0E7F => 0xE0 0xB8..0xB9 0x80..0xBF */
        if (p[0] == 0xE0u && (p[1] == 0xB8u || p[1] == 0xB9u) && p[2] >= 0x80u) {
            return true;
        }
        p++;
    }
    return false;
}
#endif

static void assert_locale_text(const char *s)
{
    assert(s != NULL && s[0] != '\0');
#if !defined(ZVP_LANG_JA) && !defined(ZVP_LANG_TW)
    assert(!has_cjk_utf8(s));
#endif
}

int main(void)
{
#if ZVP_FEAT_ASPECT
    /* 1. Aspect */
    assert_locale_text(zvp_aspect_style_name(ZVP_ASPECT_STYLE_DIM_45));
    assert_locale_text(zvp_aspect_guide_name(ZVP_ASPECT_GUIDE_THIRDS));
    assert_locale_text(zvp_aspect_guide_name(ZVP_ASPECT_GUIDE_CROSSHAIR));
    assert_locale_text(zvp_aspect_guide_name(ZVP_ASPECT_GUIDE_SAFE_90));
    assert_locale_text(zvp_aspect_guide_name(ZVP_ASPECT_GUIDE_DUAL_9_16));
    assert_locale_text(zvp_aspect_par_mode_name(ZVP_ASPECT_PAR_AUTO));
    size_t acnt = 0u;
    const zvp_aspect_preset_t *ap = zvp_aspect_get_presets(&acnt);
    assert(acnt == ZVP_ASPECT_PRESET_COUNT);
    for (size_t i = 0; i < acnt; ++i) {
        assert_locale_text(ap[i].desc);
    }
#endif

#if ZVP_FEAT_COLOR_CAL
    /* 2. Color Cal */
    zvp_color_cal_ctx_t cal;
    zvp_color_cal_init(&cal, NULL);
    assert_locale_text(cal.last_msg);
    for (uint32_t i = 0u; i < ZVP_CAL_PRESET_COUNT; ++i) {
        const zvp_cal_preset_info_t *pi = zvp_cal_get_preset(i);
        assert(pi != NULL);
        assert_locale_text(pi->name);
        assert_locale_text(pi->short_name);
    }
#endif

#if ZVP_FEAT_WIFI5G
    /* 3. WiFi 5G */
    zvp_wifi5g_ctx_t wifi;
    zvp_wifi5g_init(&wifi, NULL);
#if defined(ZVP_LANG_VI)
    assert(strcmp(wifi.last_msg, "Chờ (2.4GHz gốc)") == 0);
#elif defined(ZVP_LANG_JA)
    assert(strcmp(wifi.last_msg, "待機 (純正 2.4GHz)") == 0);
#elif defined(ZVP_LANG_TH)
    assert(strcmp(wifi.last_msg, "รอใช้งาน (2.4GHz เดิม)") == 0);
    assert(has_thai_utf8(wifi.last_msg));
#elif defined(ZVP_LANG_ID)
    assert(strcmp(wifi.last_msg, "Siaga (2.4GHz Bawaan)") == 0);
#elif defined(ZVP_LANG_TW)
    assert(strcmp(wifi.last_msg, "待機 (原廠 2.4GHz)") == 0);
#else
    assert(strcmp(wifi.last_msg, "Standby (Stock 2.4GHz)") == 0);
#endif
    assert_locale_text(wifi.last_msg);
#endif

    zvp_recovery_ctx_t rec;
    zvp_recovery_init(&rec);
    assert_locale_text(rec.status_text);
#if defined(ZVP_LANG_TH)
    assert(has_thai_utf8(rec.status_text));
#endif

#if ZVP_FEAT_SOUND
    /* 4. Sound */
    zvp_sound_mgr_t sm;
    zvp_sound_init(&sm);
    snprintf(sm.override_dir, sizeof(sm.override_dir), "/tmp/nonexistent_zvp_en_dir");
    zvp_sound_scan(&sm);
    assert(sm.count >= 2u);
    assert(strcmp(sm.items[0].name,
                  ZVP_TR("", "Built-in: Suha", "Có sẵn: Suha", "内蔵: Suha", "ในตัว: Suha", "Bawaan: Suha", "內建: 蘇哈")) == 0);
    assert(strcmp(sm.items[1].name,
                  ZVP_TR("", "Built-in: BurstKing", "Có sẵn: BurstKing", "内蔵: BurstKing", "ในตัว: BurstKing", "Bawaan: BurstKing", "內建: 傳奇連拍王")) == 0);
    assert_locale_text(sm.last_source_label);
#endif

#if ZVP_FEAT_LUT
    /* 5. LUT */
    zvp_lut_ctx_t lut;
    zvp_lut_platform_ops_t lops;
    memset(&lops, 0, sizeof(lops));
    lops.default_bundle_data = g_zvp_zplook_default_blob;
    lops.default_bundle_len = G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE;
#if ZVP_FEAT_LUT_LEGACY_V1
    lops.legacy_v1_bundle_data = g_zvp_zplook_legacy_v1_blob;
    lops.legacy_v1_bundle_len = G_ZVP_ZPLOOK_LEGACY_V1_BLOB_SIZE;
#endif
    zvp_lut_init(&lut, &lops);
    assert(strcmp(lut.look_names[0],
                  ZVP_TR("", "Filter OFF (Stock)", "Tắt lọc (màu gốc)",
                         "フィルタ切 (純正)", "ปิดฟิลเตอร์ (เดิม)", "Filter OFF (Bawaan)", "關閉濾鏡 (原廠)")) == 0);
    assert_locale_text(lut.last_msg);
    assert(zvp_lut_load_bundle_and_cfg(&lut) == 0);
    assert_locale_text(lut.last_msg);

    zvp_lut_sd_item_t sd_items[8];
    uint32_t sd_cnt = 0u;
    zvp_lut_scan_sd_bundles(&lut, sd_items, 8u, &sd_cnt);
    assert(sd_cnt >= 1u);
    for (uint32_t i = 0; i < sd_cnt; ++i) {
        assert_locale_text(sd_items[i].name);
    }
#endif

#if ZVP_FEAT_HIRES
    /* 6. HiRes & OpenGate */
    zvp_hires_ctx_t hires;
    zvp_hires_init(&hires, NULL);
    assert_locale_text(hires.status_msg);

    zvp_opengate_ctx_t opengate;
    zvp_opengate_init(&opengate, NULL);
    assert_locale_text(opengate.status_msg);
    assert(zvp_opengate_set_mode(&opengate, ZVP_OPENGATE_MODE_BINNING_24P) < 0);
    assert_locale_text(opengate.status_msg);
#endif

    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_WB, ZVP_LABEL_VI), "Cân bằng trắng") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_STOCK, ZVP_LABEL_EN), "Stock (Zoom)") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_LUT_DRAWER, ZVP_LABEL_VI), "Ngăn lọc màu") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_WB, ZVP_LABEL_JA), "ホワイトバランス") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_LUT_DRAWER, ZVP_LABEL_JA), "フィルタドロワー") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_WB, ZVP_LABEL_TH), "ไวท์บาลานซ์") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_LUT_DRAWER, ZVP_LABEL_TH), "ลิ้นชักฟิลเตอร์") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_WB, ZVP_LABEL_ID), "White Balance") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_LUT_DRAWER, ZVP_LABEL_ID), "Laci Filter") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_WB, ZVP_LABEL_TW), "白平衡") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_LUT_DRAWER, ZVP_LABEL_TW), "濾鏡抽屜") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_FOCUS_FAR, ZVP_LABEL_EN), "MF Focus Far") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_FOCUS_NEAR, ZVP_LABEL_EN), "MF Focus Near") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_RACK_AB, ZVP_LABEL_EN), "Rack Focus A<->B") == 0);
    assert_locale_text(ZVP_TR("A-B 自动拉焦", "A-B Rack Focus", "Chuyển nét A-B",
                              "A-B ラックフォーカス", "โฟกัส A-B", "Rack Fokus A-B", "A-B 自動拉焦"));
    assert_locale_text(ZVP_TR("保存 A 点", "Save Point A", "Lưu Điểm A",
                              "A を保存", "บันทึกจุด A", "Simpan A", "儲存 A 點"));
    assert_locale_text(ZVP_TR("拉向 B", "Pull to B", "Kéo về B",
                              "B へ移動", "ดึงไป B", "Tarik ke B", "拉向 B"));
    assert_locale_text(ZVP_TR("手动对焦·远", "MF Focus Far", "Lấy nét xa",
                              "MF 遠距離", "ปรับโฟกัสไกล", "MF Fokus Jauh", "手動對焦·遠"));
    assert_locale_text(ZVP_TR("手动对焦·近", "MF Focus Near", "Lấy nét gần",
                              "MF 近距離", "ปรับโฟกัสใกล้", "MF Fokus Dekat", "手動對焦·近"));
    assert_locale_text(ZVP_TR("最慢", "Slowest", "Chậm nhất", "最低速", "ช้าที่สุด", "Paling Lambat", "最慢"));
    assert_locale_text(ZVP_TR("较慢", "Slower", "Chậm hơn", "より遅く", "ช้าลง", "Lebih Lambat", "較慢"));
    assert_locale_text(ZVP_TR("标准", "Normal", "Thường", "標準", "ปกติ", "Normal", "標準"));
    assert_locale_text(ZVP_TR("更快", "Faster", "Nhanh hơn", "より速く", "เร็วขึ้น", "Lebih Cepat", "更快"));
    assert_locale_text(ZVP_TR("极速", "Fastest", "Nhanh nhất", "最高速", "เร็วที่สุด", "Tercepat", "極速"));

#if ZVP_FEAT_PALETTE
    /* 7. Palette & UI i18n check */
    zvp_palette_ctx_t pal;
    zvp_palette_init(&pal);
    assert(!pal.enabled && pal.mode == ZVP_PALETTE_MODE_STYLE);
#endif
    assert_locale_text(ZVP_TR("取景调色盘悬浮窗", "Live Color Pad", "Bảng chỉnh màu",
                              "ライブカラーパッド", "พาเลตต์สีสด", "Palet Warna Langsung", "取景調色盤懸浮窗"));
    assert_locale_text(ZVP_TR("调色盘", "Style", "Tông", "パレット", "โทนสี", "Gaya", "調色盤"));
    assert_locale_text(ZVP_TR("白平衡", "WB", "WB", "WB", "WB", "WB", "白平衡"));
    assert_locale_text(ZVP_TR("原厂", "Stock", "Gốc", "純正", "เดิม", "Bawaan", "原廠"));
    assert_locale_text(ZVP_TR("收藏", "Fav", "Lưu", "お気に入り", "โปรด", "Fav", "收藏"));
    assert_locale_text(ZVP_TR("已藏", "Saved", "Đã lưu", "登録済", "บันทึกแล้ว", "Tersmpn", "已藏"));
    assert_locale_text(ZVP_TR("重置", "Reset", "Đặt", "リセット", "รีเซ็ต", "Reset", "重置"));

    printf("[PASS] locale smoke tests passed\n");
    return 0;
}
