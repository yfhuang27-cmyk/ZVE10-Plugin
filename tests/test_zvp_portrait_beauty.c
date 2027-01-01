#include "zvp_portrait_beauty.h"
#include "zvp_double_exp.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 构造一张 240x180 的合成人像图：灰蓝背景 + 椭圆肤色脸 + 斑点噪声 + 油光高光 + 两只深色眼睛 + 嘴唇 */
static uint8_t *make_synth_portrait(int w, int h)
{
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * (size_t)h * 3u);
    assert(rgb != NULL);
    int cx = w / 2, cy = h / 2;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t r = 70, g = 90, b = 120; /* 冷静背景 */
            float dx = (float)(x - cx) / 52.0f;
            float dy = (float)(y - cy) / 68.0f;
            if (dx * dx + dy * dy <= 1.0f) {
                /* 暖肤色 */
                r = 185; g = 138; b = 112;
                /* 脸上斑点/纹理噪声（奇数棋盘微起伏） */
                int noise = (((x * 13 + y * 29) & 15) - 7) * 2;
                r = (uint8_t)(r + noise);
                g = (uint8_t)(g + noise);
                b = (uint8_t)(b + noise);
                /* 额头高光油光斑 */
                float fx = (float)(x - cx) / 14.0f;
                float fy = (float)(y - (cy - 34)) / 10.0f;
                if (fx * fx + fy * fy <= 1.0f) {
                    r = 246; g = 232; b = 218;
                }
            }
            /* 左眼、右眼 */
            float elx = (float)(x - (cx - 20)), ely = (float)(y - (cy - 12));
            float erx = (float)(x - (cx + 20)), ery = (float)(y - (cy - 12));
            if (elx * elx + ely * ely <= 25.0f || erx * erx + ery * ery <= 25.0f) {
                r = 22; g = 20; b = 20;
            }
            /* 嘴唇 */
            float mx = (float)(x - cx) / 16.0f, my = (float)(y - (cy + 30)) / 5.0f;
            if (mx * mx + my * my <= 1.0f) {
                r = 195; g = 80; b = 85;
            }
            uint8_t *px = rgb + ((size_t)y * (size_t)w + (size_t)x) * 3u;
            px[0] = r; px[1] = g; px[2] = b;
        }
    }
    return rgb;
}

static double patch_luma_var(const uint8_t *rgb, int w, int x0, int y0, int pw, int ph)
{
    double sum = 0.0, sum2 = 0.0;
    int n = 0;
    for (int y = y0; y < y0 + ph; ++y) {
        for (int x = x0; x < x0 + pw; ++x) {
            const uint8_t *px = rgb + ((size_t)y * (size_t)w + (size_t)x) * 3u;
            double l = 0.299 * px[0] + 0.587 * px[1] + 0.114 * px[2];
            sum += l;
            sum2 += l * l;
            n++;
        }
    }
    double m = sum / n;
    return sum2 / n - m * m;
}

static double patch_luma_mean(const uint8_t *rgb, int w, int x0, int y0, int pw, int ph)
{
    double sum = 0.0;
    int n = 0;
    for (int y = y0; y < y0 + ph; ++y) {
        for (int x = x0; x < x0 + pw; ++x) {
            const uint8_t *px = rgb + ((size_t)y * (size_t)w + (size_t)x) * 3u;
            sum += 0.299 * px[0] + 0.587 * px[1] + 0.114 * px[2];
            n++;
        }
    }
    return sum / n;
}

static int fake_exists_first(const char *path)
{
    return (strcmp(path, "A:/ZVP/BEAUTY/DSC00637_BTY.JPG") == 0) ? 1 : 0;
}

static void test_output_path(void)
{
    char dir[128], path[256], name[96];
    assert(zvp_pb_build_output_path("A:/DCIM/100MSDCF/DSC00637.JPG", NULL,
                                    dir, sizeof(dir), path, sizeof(path), name, sizeof(name)) == 0);
    assert(strcmp(dir, "A:/ZVP/BEAUTY") == 0);
    assert(strcmp(name, "DSC00637_BTY.JPG") == 0);
    assert(strcmp(path, "A:/ZVP/BEAUTY/DSC00637_BTY.JPG") == 0);

    /* 已存在则自动递增 _BTY2.JPG，绝不覆盖 */
    assert(zvp_pb_build_output_path("A:/DCIM/100MSDCF/DSC00637.JPG", fake_exists_first,
                                    dir, sizeof(dir), path, sizeof(path), name, sizeof(name)) == 0);
    assert(strcmp(name, "DSC00637_BTY2.JPG") == 0);

    /* B 盘源图输出到 B:/ZVP/BEAUTY/ */
    assert(zvp_pb_build_output_path("B:/DCIM/100MSDCF/DSC00001.JPG", NULL,
                                    dir, sizeof(dir), path, sizeof(path), name, sizeof(name)) == 0);
    assert(strcmp(dir, "B:/ZVP/BEAUTY") == 0);
}

static void test_detect_and_effects(void)
{
    const int w = 240, h = 180;
    uint8_t *orig = make_synth_portrait(w, h);
    uint8_t *work = (uint8_t *)malloc((size_t)w * (size_t)h * 3u);
    assert(work != NULL);

    /* 1. 自动人脸与眼部检测 */
    zvp_pb_face_t f;
    assert(zvp_pb_detect_face(orig, w, h, &f));
    assert(f.has_box && f.source == 2u);
    assert(f.w > 60 && f.h > 80);
    assert(f.has_eyes);
    assert(f.lex < f.rex);
    assert(f.eye_dist >= 25 && f.eye_dist <= 60);

    /* 2. 磨皮显著降低脸颊方差，同时背景基本不变 */
    memcpy(work, orig, (size_t)w * (size_t)h * 3u);
    zvp_pb_params_t p;
    zvp_pb_default_params(&p);
    p.smooth = 95u; p.whiten = 0u; p.tone = 0; p.deoil = 0u; p.big_eye = 0u; p.thin_face = 0u;
    double var_before = patch_luma_var(work, w, 90, 88, 60, 22);
    double bg_before  = patch_luma_mean(work, w, 4, 4, 30, 30);
    assert(zvp_pb_apply_inplace(work, w, h, &p, NULL, NULL) == 0);
    double var_after = patch_luma_var(work, w, 90, 88, 60, 22);
    double bg_after  = patch_luma_mean(work, w, 4, 4, 30, 30);
    assert(var_after < var_before * 0.55);
    assert(fabs(bg_after - bg_before) < 0.01);

    /* 3. 美白提亮脸颊且不改变背景 */
    memcpy(work, orig, (size_t)w * (size_t)h * 3u);
    p.smooth = 0u; p.whiten = 80u; p.tone = 0; p.deoil = 0u;
    double m_before = patch_luma_mean(work, w, 90, 88, 60, 22);
    assert(zvp_pb_apply_inplace(work, w, h, &p, NULL, NULL) == 0);
    double m_after = patch_luma_mean(work, w, 90, 88, 60, 22);
    assert(m_after > m_before + 10.0);
    assert(fabs(patch_luma_mean(work, w, 4, 4, 30, 30) - bg_before) < 0.01);

    /* 4. 去油光压低额头高光 */
    memcpy(work, orig, (size_t)w * (size_t)h * 3u);
    p.smooth = 0u; p.whiten = 0u; p.deoil = 90u;
    double hi_before = patch_luma_mean(work, w, 114, 52, 12, 8);
    assert(zvp_pb_apply_inplace(work, w, h, &p, NULL, NULL) == 0);
    double hi_after = patch_luma_mean(work, w, 114, 52, 12, 8);
    assert(hi_after < hi_before - 12.0);

    /* 5. 大眼 + 瘦脸产生局部几何变化且远离脸部的背景保持不动 */
    memcpy(work, orig, (size_t)w * (size_t)h * 3u);
    p.smooth = 0u; p.whiten = 0u; p.deoil = 0u; p.big_eye = 80u; p.thin_face = 80u;
    assert(zvp_pb_apply_inplace(work, w, h, &p, &f, NULL) == 0);
    int eye_diff = 0;
    for (int y = f.ley - 10; y <= f.ley + 10; ++y) {
        for (int x = f.lex - 10; x <= f.lex + 10; ++x) {
            size_t o = ((size_t)y * (size_t)w + (size_t)x) * 3u;
            if (orig[o] != work[o] || orig[o + 1] != work[o + 1]) eye_diff++;
        }
    }
    assert(eye_diff > 10);
    assert(fabs(patch_luma_mean(work, w, 2, 2, 20, 20) - bg_before) < 0.01);

    /* 6. 全开网红强力预设 + JPEG 编码/解码往返验证 */
    memcpy(work, orig, (size_t)w * (size_t)h * 3u);
    zvp_pb_apply_preset_params(&p, 2);
    assert(zvp_pb_apply_inplace(work, w, h, &p, NULL, NULL) == 0);
    uint8_t *jpg = NULL, *dec = NULL;
    size_t jpg_len = 0u;
    int dw = 0, dh = 0;
    assert(zvp_dexp_encode_jpeg(work, w, h, 90, 420, NULL, 0u, &jpg, &jpg_len) == 0);
    assert(jpg && jpg_len > 1000u);
    assert(zvp_dexp_decode_jpeg_rgb(jpg, jpg_len, 0, &dec, &dw, &dh) == 0);
    assert(dec && dw == w && dh == h);

    free(jpg); free(dec); free(work); free(orig);
}

static void test_stock_face_and_preview_split(void)
{
    /* 1. 原厂 OBJEFFECT 40B 640x360 -> 1920x1080 坐标换算 */
    zvp_pb_face_t f;
    assert(zvp_pb_face_from_stock(640u, 360u, 1920, 1080,
                                  200u, 80u, 160u, 200u,
                                  245u, 145u, 315u, 145u, 1u, &f));
    assert(f.source == 1u && f.has_box && f.has_eyes);
    assert(f.x == 600u && f.y == 240u && f.w == 480u && f.h == 600u);
    assert(f.lex == 735u && f.rex == 945u && f.eye_dist == 210u);

    /* 2. RGB565 原图/美颜/左右分屏转换 */
    uint8_t orig[4 * 2 * 3], bty[4 * 2 * 3];
    memset(orig, 0x00, sizeof(orig)); /* 黑 */
    memset(bty,  0xFF, sizeof(bty));  /* 白 */
    uint16_t out565[4 * 2];
    zvp_pb_preview_to_rgb565(orig, bty, 4, 2, 0, out565);
    assert(out565[0] == 0xFFFFu);
    zvp_pb_preview_to_rgb565(orig, bty, 4, 2, 1, out565);
    assert(out565[0] == 0x0000u);
    zvp_pb_preview_to_rgb565(orig, bty, 4, 2, 2, out565);
    assert(out565[0] == 0x0000u); /* 左侧原图 */
    assert(out565[2] == 0xFFFFu); /* 分屏白线 */
    assert(out565[3] == 0xFFFFu); /* 右侧美颜 */
}

static void test_user_presets_roundtrip(void)
{
    zvp_pb_preset_store_t st, ld;
    zvp_pb_preset_store_init(&st);
    assert(st.active_slot == 0u && !st.used[0] && !st.used[1]);

    st.active_slot = 2u;
    st.used[0] = true;
    st.slots[0].smooth = 44u; st.slots[0].whiten = 15u; st.slots[0].tone = -10;
    st.used[2] = true;
    st.slots[2].smooth = 82u; st.slots[2].whiten = 50u; st.slots[2].tone = 16;
    st.slots[2].deoil = 60u; st.slots[2].big_eye = 25u; st.slots[2].thin_face = 20u;

    const char *path = "/tmp/test_zvp_beauty_presets.cfg";
    assert(zvp_pb_preset_store_save_file(&st, path) == 0);
    assert(zvp_pb_preset_store_load_file(&ld, path) == 0);
    assert(ld.active_slot == 2u);
    assert(ld.used[0] && !ld.used[1] && ld.used[2] && !ld.used[3]);
    assert(ld.slots[0].smooth == 44u && ld.slots[0].tone == -10);
    assert(ld.slots[2].smooth == 82u && ld.slots[2].whiten == 50u && ld.slots[2].big_eye == 25u);
    remove(path);
}

static int fake_list_jpgs(char (*out_paths)[ZVP_PB_PATH_MAX], int max_cnt)
{
    static const char *const k_fake[3] = {
        "A:/DCIM/100MSDCF/DSC00640.JPG",
        "A:/DCIM/100MSDCF/DSC00639.JPG",
        "A:/DCIM/100MSDCF/DSC00638.JPG",
    };
    int n = (max_cnt < 3) ? max_cnt : 3;
    for (int i = 0; i < n; ++i) {
        snprintf(out_paths[i], ZVP_PB_PATH_MAX, "%s", k_fake[i]);
    }
    return n;
}

static bool fake_find_latest(char *out_path, size_t cap)
{
    snprintf(out_path, cap, "%s", "A:/DCIM/100MSDCF/DSC00641.JPG");
    return true;
}

static void test_list_jpgs(void)
{
    char list[4][ZVP_PB_PATH_MAX];
    zvp_pb_ops_t ops;
    memset(&ops, 0, sizeof(ops));

    /* 1. 无回调时返回 0，空指针保护 */
    assert(zvp_pb_init(&ops) == 0);
    assert(zvp_pb_list_jpgs(NULL, 4) == 0);
    assert(zvp_pb_list_jpgs(list, 0) == 0);
    assert(zvp_pb_list_jpgs(list, 4) == 0);

    /* 2. 仅有 find_latest_jpg 时退回返回 1 张 */
    ops.find_latest_jpg = fake_find_latest;
    assert(zvp_pb_init(&ops) == 0);
    assert(zvp_pb_list_jpgs(list, 4) == 1);
    assert(strcmp(list[0], "A:/DCIM/100MSDCF/DSC00641.JPG") == 0);

    /* 3. 有 list_jpgs 时返回完整列表并遵守 max_cnt */
    ops.list_jpgs = fake_list_jpgs;
    assert(zvp_pb_init(&ops) == 0);
    assert(zvp_pb_list_jpgs(list, 2) == 2);
    assert(strcmp(list[0], "A:/DCIM/100MSDCF/DSC00640.JPG") == 0);
    assert(strcmp(list[1], "A:/DCIM/100MSDCF/DSC00639.JPG") == 0);
    assert(zvp_pb_list_jpgs(list, 4) == 3);
    assert(strcmp(list[2], "A:/DCIM/100MSDCF/DSC00638.JPG") == 0);
}

static void test_uyvy_convert(void)
{
    /* 1. 全尺寸中性灰 UYVY (Cb=128, Y=100, Cr=128) -> RGB=(100,100,100) */
    uint8_t uyvy_small[4 * 2 * 2];
    uint8_t rgb_small[4 * 2 * 3];
    for (int i = 0; i < 4; ++i) {
        uyvy_small[i * 4 + 0] = 128u;
        uyvy_small[i * 4 + 1] = 100u;
        uyvy_small[i * 4 + 2] = 128u;
        uyvy_small[i * 4 + 3] = 200u;
    }
    zvp_pb_uyvy_to_rgb_full(uyvy_small, 4, 2, rgb_small);
    assert(rgb_small[0] == 100u && rgb_small[1] == 100u && rgb_small[2] == 100u);
    assert(rgb_small[3] == 200u && rgb_small[4] == 200u && rgb_small[5] == 200u);

    /* 2. 1920x1080 -> 480x270 (4 核路径)：纯中性灰均值准确且无越界 */
    uint8_t *uyvy_hd = (uint8_t *)malloc(1920u * 1080u * 2u);
    uint8_t *rgb_480 = (uint8_t *)malloc(480u * 270u * 3u);
    assert(uyvy_hd && rgb_480);
    for (size_t i = 0; i < 1920u * 1080u / 2u; ++i) {
        uyvy_hd[i * 4 + 0] = 128u;
        uyvy_hd[i * 4 + 1] = 120u;
        uyvy_hd[i * 4 + 2] = 128u;
        uyvy_hd[i * 4 + 3] = 140u;
    }
    zvp_pb_uyvy_1080_to_480x270(uyvy_hd, rgb_480);
    assert(rgb_480[0] == 130u && rgb_480[1] == 130u && rgb_480[2] == 130u);
    size_t last = (480u * 270u - 1u) * 3u;
    assert(rgb_480[last] == 130u && rgb_480[last + 1] == 130u && rgb_480[last + 2] == 130u);
    free(uyvy_hd);
    free(rgb_480);

    /* 3. RGB -> UYVY (1920x1088) -> RGB 往返校验（BT.601 Full-Range，MAE < 2.0/255） */
    uint8_t *rgb_src = (uint8_t *)malloc(1920u * 1080u * 3u);
    uint8_t *uyvy_rt = (uint8_t *)malloc(1920u * 1088u * 2u);
    uint8_t *rgb_dst = (uint8_t *)malloc(1920u * 1080u * 3u);
    assert(rgb_src && uyvy_rt && rgb_dst);
    for (int y = 0; y < 1080; ++y) {
        for (int x = 0; x < 1920; ++x) {
            size_t o = ((size_t)y * 1920u + (size_t)x) * 3u;
            /* 平滑渐变色块模拟真实画面（无剧烈高频色度混叠） */
            rgb_src[o + 0] = (uint8_t)((x * 255) / 1919);
            rgb_src[o + 1] = (uint8_t)((y * 255) / 1079);
            rgb_src[o + 2] = (uint8_t)(((x + y) * 127) / 2998);
        }
    }
    zvp_pb_rgb_to_uyvy_1080(rgb_src, 1920, 1080, uyvy_rt);
    /* 验证底部 8 行补齐确实复制了第 1079 行 */
    assert(memcmp(uyvy_rt + 1079u * 1920u * 2u, uyvy_rt + 1087u * 1920u * 2u, 1920u * 2u) == 0);
    zvp_pb_uyvy_to_rgb_full(uyvy_rt, 1920, 1080, rgb_dst);
    double sum_err = 0.0;
    for (size_t i = 0; i < 1920u * 1080u * 3u; ++i) {
        int d = (int)rgb_src[i] - (int)rgb_dst[i];
        sum_err += (double)(d < 0 ? -d : d);
    }
    double mae = sum_err / (double)(1920u * 1080u * 3u);
    assert(mae < 2.0);
    free(rgb_src);
    free(uyvy_rt);
    free(rgb_dst);
}

static void test_uyvy_beauty_inplace(void)
{
    /* 1. 构造含肤色块 + 模拟眼睛的 320x240 UYVY 测试图 */
    const int w = 320, h = 240;
    size_t n_bytes = (size_t)w * (size_t)h * 2u;
    uint8_t *uyvy_orig = (uint8_t *)malloc(n_bytes);
    uint8_t *uyvy_bty  = (uint8_t *)malloc(n_bytes);
    assert(uyvy_orig && uyvy_bty);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; x += 2) {
            size_t o = ((size_t)y * (size_t)w + (size_t)x) * 2u;
            /* 默认灰蓝背景（非肤色，必须零改动！） */
            int y0 = 110, y1 = 110, cb = 148, cr = 112;
            /* 中间 140x140 区域填充带轻微斑点纹理的肤色 */
            if (x >= 90 && x < 230 && y >= 50 && y < 190) {
                int tex = ((x * 7 + y * 13) & 15) - 8;
                y0 = 180 + tex;
                y1 = 180 - tex;
                cb = 108;
                cr = 152;
            }
            uyvy_orig[o + 0] = (uint8_t)cb;
            uyvy_orig[o + 1] = (uint8_t)y0;
            uyvy_orig[o + 2] = (uint8_t)cr;
            uyvy_orig[o + 3] = (uint8_t)y1;
        }
    }
    memcpy(uyvy_bty, uyvy_orig, n_bytes);

    zvp_pb_params_t p;
    zvp_pb_default_params(&p);
    p.smooth = 70u;
    p.whiten = 40u;
    p.tone = 20;
    p.deoil = 35u;
    p.big_eye = 50u;
    p.thin_face = 45u;

    zvp_pb_face_t face;
    memset(&face, 0, sizeof(face));
    face.has_box = true;
    face.has_eyes = true;
    face.x = 90; face.y = 50; face.w = 140; face.h = 140;
    face.lex = 135; face.ley = 105;
    face.rex = 185; face.rey = 105;
    face.eye_dist = 50;

    zvp_pb_face_t used;
    assert(zvp_pb_apply_inplace_uyvy(uyvy_bty, w, h, &p, &face, &used) == 0);
    assert(used.has_eyes);

    /* 背景像素必须完全未改动 */
    assert(uyvy_bty[0] == uyvy_orig[0] && uyvy_bty[1] == uyvy_orig[1] &&
           uyvy_bty[2] == uyvy_orig[2] && uyvy_bty[3] == uyvy_orig[3]);

    /* 肤色区域必须确实被美白提亮且存在变化 */
    double sum_orig = 0.0, sum_bty = 0.0;
    int changed = 0;
    for (int y = 70; y < 170; ++y) {
        for (int x = 110; x < 210; ++x) {
            size_t o = ((size_t)y * (size_t)w + (size_t)x) * 2u + 1u;
            sum_orig += (double)uyvy_orig[o];
            sum_bty  += (double)uyvy_bty[o];
            if (uyvy_orig[o] != uyvy_bty[o]) changed++;
        }
    }
    assert(changed > 1000);
    assert(sum_bty > sum_orig); /* whiten=40 应提亮肤色亮度 */

    free(uyvy_orig);
    free(uyvy_bty);
}

int main(void)
{
    test_output_path();
    test_detect_and_effects();
    test_stock_face_and_preview_split();
    test_user_presets_roundtrip();
    test_list_jpgs();
    test_uyvy_convert();
    test_uyvy_beauty_inplace();
    printf("[OK] test_zvp_portrait_beauty passed\n");
    return 0;
}
