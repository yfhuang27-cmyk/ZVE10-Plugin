#include "zvp_live_photo.h"
#include "zvp_core.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdarg.h>

/* Host 测试用最小桩函数 */
static int g_remove_calls = 0;
static char g_last_removed[256];
static char g_removed_all[4][256];
static bool g_force_write_fail = false;

void zvp_logf(const char *fmt, ...)
{
    (void)fmt;
}

static bool g_host_recording = false;
static uint32_t g_inj_events[8];
static int g_inj_count = 0;

bool zvp_live_host_read_recording(void)
{
    return g_host_recording;
}

int zvp_live_host_inject_key(uint32_t ev_id)
{
    if (g_inj_count < 8) g_inj_events[g_inj_count] = ev_id;
    g_inj_count++;
    return 0;
}

int zvp_hal_read_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    if (out_len) *out_len = 0u;
    FILE *fp = fopen(path, "rb");
    if (!fp) return -ENOENT;
    size_t n = fread(buf, 1u, cap, fp);
    fclose(fp);
    if (out_len) *out_len = n;
    return 0;
}

int zvp_hal_atomic_write_file(const char *dir, const char *path, const void *buf, size_t len)
{
    (void)dir;
    FILE *fp = fopen(path, "wb");
    if (!fp) return -EIO;
    size_t n = fwrite(buf, 1u, len, fp);
    fclose(fp);
    return (n == len) ? 0 : -EIO;
}

int zvp_hal_read_sd_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    return zvp_hal_read_file(path, buf, cap, out_len);
}

int zvp_hal_get_sd_file_size(const char *path, uint64_t *out_size)
{
    if (out_size) *out_size = 0u;
    struct stat st;
    if (stat(path, &st) != 0) return -ENOENT;
    *out_size = (uint64_t)st.st_size;
    return 0;
}

int zvp_hal_remove_sd_file(const char *path)
{
    if (g_remove_calls < 4) {
        snprintf(g_removed_all[g_remove_calls], sizeof(g_removed_all[0]), "%s", path ? path : "");
    }
    g_remove_calls++;
    snprintf(g_last_removed, sizeof(g_last_removed), "%s", path ? path : "");
    return unlink(path);
}

int zvp_hal_write_motion_photo_sd(const char *parent_dir, const char *dir,
                                  const char *out_path,
                                  const void *hdr_buf, size_t hdr_len,
                                  const char *src_mp4, uint64_t expected_mp4_size,
                                  uint64_t *out_total_size)
{
    (void)parent_dir;
    if (g_force_write_fail) return -EIO;
    if (dir && dir[0]) (void)mkdir(dir, 0755);
    FILE *in = fopen(src_mp4, "rb");
    if (!in) return -ENOENT;
    FILE *out = fopen(out_path, "wb");
    if (!out) { fclose(in); return -EIO; }
    if (fwrite(hdr_buf, 1u, hdr_len, out) != hdr_len) {
        fclose(in); fclose(out); (void)unlink(out_path); return -EIO;
    }
    uint8_t chunk[4096];
    uint64_t copied = 0u;
    size_t n;
    while ((n = fread(chunk, 1u, sizeof(chunk), in)) > 0u) {
        if (fwrite(chunk, 1u, n, out) != n) {
            fclose(in); fclose(out); (void)unlink(out_path); return -EIO;
        }
        copied += (uint64_t)n;
    }
    fclose(in);
    fclose(out);
    if (copied != expected_mp4_size) {
        (void)unlink(out_path);
        return -EIO;
    }
    if (out_total_size) *out_total_size = (uint64_t)hdr_len + copied;
    return 0;
}

int zvp_hal_scan_m4root_clips(zvp_clip_baseline_t *io_base,
                              char *out_new_stem, size_t stem_cap,
                              char *out_dir, size_t dir_cap,
                              uint32_t *out_total_clips)
{
    (void)io_base; (void)out_new_stem; (void)stem_cap; (void)out_dir; (void)dir_cap;
    if (out_total_clips) *out_total_clips = 0u;
    return 0;
}

void zvp_hal_m4root_baseline_mark(zvp_clip_baseline_t *base, const char *stem)
{
    (void)base; (void)stem;
}

int main(void)
{
    /* 1. XMP 双标准内容验证（含 xpacket 与 Item:Padding="0"） */
    char xmp[1600];
    size_t xlen = zvp_live_build_xmp(123456u, xmp, sizeof(xmp));
    assert(xlen > 100u);
    assert(strstr(xmp, "<?xpacket begin=\"\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>") == xmp);
    assert(strstr(xmp, "<?xpacket end=\"w\"?>") != NULL);
    assert(strstr(xmp, "GCamera:MotionPhoto=\"1\"") != NULL);
    assert(strstr(xmp, "GCamera:MicroVideo=\"1\"") != NULL);
    assert(strstr(xmp, "GCamera:MicroVideoOffset=\"123456\"") != NULL);
    assert(strstr(xmp, "Item:Length=\"123456\"") != NULL);
    assert(strstr(xmp, "Item:Padding=\"0\"") != NULL);
    assert(strstr(xmp, "video/mp4") != NULL);

    /* 2. 8.3 短名验证（兼容默认短名与日期长名，防覆盖） */
    char nm[32];
    zvp_live_make_out_name("C0087", nm, sizeof(nm));
    assert(strcmp(nm, "LVC0087.JPG") == 0);
    zvp_live_make_out_name("c9801z01", nm, sizeof(nm));
    assert(strlen(nm) <= 12u); /* 8 + '.' + 3 */
    assert(strcmp(nm, "LV801Z01.JPG") == 0);
    /* Issue #206: 日期命名模式下前 6 位相同（C20270），必须取末尾 6 位避免覆盖 */
    zvp_live_make_out_name("C20270101_0540", nm, sizeof(nm));
    assert(strlen(nm) <= 12u);
    assert(strcmp(nm, "LV010540.JPG") == 0);
    zvp_live_make_out_name("C20270101_0541", nm, sizeof(nm));
    assert(strcmp(nm, "LV010541.JPG") == 0);
    zvp_live_make_out_name("", nm, sizeof(nm));
    assert(strcmp(nm, "LVC0000.JPG") == 0);

    /* 2b. 同名冲突自动避让（跨月同日同序号） */
    {
        char cdir[] = "/tmp/zvp_live_uniq_XXXXXX";
        assert(mkdtemp(cdir) != NULL);
        char p0[256], p1[256];
        assert(zvp_live_resolve_unique_out_name(cdir, "C20270101_0540", nm, sizeof(nm)) == 0);
        assert(strcmp(nm, "LV010540.JPG") == 0);
        snprintf(p0, sizeof(p0), "%s/%s", cdir, nm);
        FILE *fp = fopen(p0, "wb");
        assert(fp != NULL);
        fputc(0x55, fp);
        fclose(fp);
        assert(zvp_live_resolve_unique_out_name(cdir, "C20270201_0540", nm, sizeof(nm)) == 0);
        assert(strlen(nm) <= 12u);
        assert(strcmp(nm, "L0010540.JPG") == 0);
        snprintf(p1, sizeof(p1), "%s/%s", cdir, nm);
        fp = fopen(p1, "wb");
        assert(fp != NULL);
        fputc(0x66, fp);
        fclose(fp);
        assert(zvp_live_resolve_unique_out_name(cdir, "C20270301_0540", nm, sizeof(nm)) == 0);
        assert(strcmp(nm, "L0020540.JPG") == 0);
        (void)unlink(p0);
        (void)unlink(p1);
        (void)rmdir(cdir);
    }

    /* 3. APP1 XMP 注入验证 */
    uint8_t fake_jpg[128];
    memset(fake_jpg, 0x11, sizeof(fake_jpg));
    fake_jpg[0] = 0xFFu;
    fake_jpg[1] = 0xD8u;
    fake_jpg[sizeof(fake_jpg) - 2u] = 0xFFu;
    fake_jpg[sizeof(fake_jpg) - 1u] = 0xD9u;
    uint8_t *out_hdr = NULL;
    size_t out_hdr_len = 0u;
    assert(zvp_live_inject_xmp_jpg(fake_jpg, sizeof(fake_jpg), 2048u, &out_hdr, &out_hdr_len) == 0);
    assert(out_hdr != NULL && out_hdr_len > sizeof(fake_jpg));
    assert(out_hdr[0] == 0xFFu && out_hdr[1] == 0xD8u);
    assert(out_hdr[2] == 0xFFu && out_hdr[3] == 0xE1u);
    assert(strcmp((const char *)(out_hdr + 6u), ZVP_LIVE_XMP_HDR_STR) == 0);
    assert(out_hdr[out_hdr_len - 2u] == 0xFFu && out_hdr[out_hdr_len - 1u] == 0xD9u);
    free(out_hdr);

    /* 3b. Exif APP1 存在时，XMP APP1 必须插在 Exif 之后 */
    uint8_t exif_jpg[128];
    memset(exif_jpg, 0x22, sizeof(exif_jpg));
    exif_jpg[0] = 0xFFu; exif_jpg[1] = 0xD8u;
    exif_jpg[2] = 0xFFu; exif_jpg[3] = 0xE1u;
    exif_jpg[4] = 0x00u; exif_jpg[5] = 0x0Cu; /* len = 12 (2 + 6 + 4) */
    memcpy(exif_jpg + 6u, "Exif\0\0", 6u);
    exif_jpg[sizeof(exif_jpg) - 2u] = 0xFFu;
    exif_jpg[sizeof(exif_jpg) - 1u] = 0xD9u;
    uint8_t *out_e = NULL;
    size_t out_e_len = 0u;
    assert(zvp_live_inject_xmp_jpg(exif_jpg, sizeof(exif_jpg), 2048u, &out_e, &out_e_len) == 0);
    assert(out_e[2] == 0xFFu && out_e[3] == 0xE1u && memcmp(out_e + 6u, "Exif\0\0", 6u) == 0);
    assert(out_e[16] == 0xFFu && out_e[17] == 0xE1u);
    assert(strcmp((const char *)(out_e + 20u), ZVP_LIVE_XMP_HDR_STR) == 0);
    /* 验证 APP1 长度字段为偶数 */
    uint16_t xmp_seg_len = (uint16_t)(((uint16_t)out_e[18u] << 8) | out_e[19u]);
    assert((xmp_seg_len & 1u) == 0u);
    free(out_e);

    /* 4. 拒绝非 JPEG 输入 */
    uint8_t bad_jpg[16] = {0};
    assert(zvp_live_inject_xmp_jpg(bad_jpg, sizeof(bad_jpg), 2048u, &out_hdr, &out_hdr_len) != 0);

    /* 5. seqlock 路径捕获验证 */
    zvp_live_photo_note_mp4_write("A:\\PRIVATE\\M4ROOT\\CLIP\\C0087.MP4", 0x02);
    char stem[32], dir[64];
    assert(zvp_live_photo_take_clip_path(stem, sizeof(stem), dir, sizeof(dir)));
    assert(strcmp(stem, "C0087") == 0);
    assert(strcmp(dir, "A:/PRIVATE/M4ROOT/CLIP") == 0);
    assert(!zvp_live_photo_take_clip_path(stem, sizeof(stem), dir, sizeof(dir)));

    /* 6. 端到端打包：成功 -> 输出长度精确 + 尾部 MP4 字节一致 + 删源 MP4 */
    const char *p_dir = "/tmp/zvp_lp_test";
    const char *p_jpg = "/tmp/zvp_lp_test/cover.jpg";
    const char *p_mp4 = "/tmp/zvp_lp_test/clip.mp4";
    const char *p_out = "/tmp/zvp_lp_test/out.jpg";
    (void)mkdir(p_dir, 0755);

    FILE *fj = fopen(p_jpg, "wb");
    assert(fj != NULL);
    fwrite(fake_jpg, 1u, sizeof(fake_jpg), fj);
    fclose(fj);

    uint8_t mp4_data[4096];
    for (size_t i = 0u; i < sizeof(mp4_data); ++i) mp4_data[i] = (uint8_t)(i * 37u + 5u);
    FILE *fm = fopen(p_mp4, "wb");
    assert(fm != NULL);
    fwrite(mp4_data, 1u, sizeof(mp4_data), fm);
    fclose(fm);

    /* 6a. 写失败时绝不删源 MP4 与缩略图 JPG */
    g_force_write_fail = true;
    g_remove_calls = 0;
    uint64_t total = 0u;
    assert(zvp_live_pack_files(p_jpg, p_mp4, NULL, p_dir, p_out, true, true, &total) != 0);
    assert(g_remove_calls == 0);
    assert(access(p_mp4, F_OK) == 0);
    assert(access(p_jpg, F_OK) == 0);

    /* 6b. 保留源文件模式：封装成功且不删源 MP4 / 缩略图 JPG */
    g_force_write_fail = false;
    g_remove_calls = 0;
    assert(zvp_live_pack_files(p_jpg, p_mp4, NULL, p_dir, p_out, false, false, &total) == 0);
    assert(g_remove_calls == 0);
    assert(access(p_mp4, F_OK) == 0);
    assert(access(p_jpg, F_OK) == 0);
    assert(total > sizeof(fake_jpg) + sizeof(mp4_data));
    (void)unlink(p_out);

    /* 6c. 删除源文件模式：校验输出大小、尾部 MP4 一致，并同步删掉源 MP4 与缩略图 JPG */
    g_force_write_fail = false;
    g_remove_calls = 0;
    assert(zvp_live_pack_files(p_jpg, p_mp4, NULL, p_dir, p_out, true, true, &total) == 0);
    assert(g_remove_calls == 2);
    assert(strcmp(g_removed_all[0], p_mp4) == 0);
    assert(strcmp(g_removed_all[1], p_jpg) == 0);
    assert(access(p_mp4, F_OK) != 0);
    assert(access(p_jpg, F_OK) != 0);
    assert(total > sizeof(fake_jpg) + sizeof(mp4_data));

    FILE *fo = fopen(p_out, "rb");
    assert(fo != NULL);
    uint8_t *obuf = (uint8_t *)malloc((size_t)total);
    assert(obuf != NULL);
    assert(fread(obuf, 1u, (size_t)total, fo) == (size_t)total);
    fclose(fo);
    assert(memcmp(obuf + (size_t)total - sizeof(mp4_data), mp4_data, sizeof(mp4_data)) == 0);
    free(obuf);

    (void)unlink(p_out);
    (void)rmdir(p_dir);

    /* 7. 自动停录状态机验证：禁用手动模式，2.0s 预设到点发 press -> 60ms 后发 release，绝不重入 */
    zvp_live_photo_ctx_t lctx;
    assert(zvp_live_photo_init(&lctx) == 0);
    zvp_live_photo_set_enabled(&lctx, true);
    zvp_live_photo_set_preset(&lctx, 0u); /* 禁用手动：自动回落 2.0s */
    assert(lctx.dur_preset == 2u && zvp_live_preset_ms(lctx.dur_preset) == 2000u);
    assert(strcmp(zvp_live_preset_label(0u), "2.0s") == 0);
    assert(zvp_live_photo_cycle_preset(&lctx) == 3u);
    assert(zvp_live_photo_cycle_preset(&lctx) == 4u);
    assert(zvp_live_photo_cycle_preset(&lctx) == 1u);
    assert(zvp_live_photo_cycle_preset(&lctx) == 2u);
    assert(zvp_live_preset_ms(lctx.dur_preset) == 2000u);
    g_inj_count = 0;
    g_host_recording = true;
    (void)zvp_live_photo_tick(&lctx, 1000u, NULL, 0u);  /* 上升沿 */
    assert(g_inj_count == 0);
    (void)zvp_live_photo_tick(&lctx, 2900u, NULL, 0u);  /* 1.9s 未到点 */
    assert(g_inj_count == 0);
    (void)zvp_live_photo_tick(&lctx, 3050u, NULL, 0u);  /* 2.05s 触发 press */
    assert(g_inj_count == 1 && g_inj_events[0] == 0x150104C2u);
    (void)zvp_live_photo_tick(&lctx, 3150u, NULL, 0u);  /* +100ms 触发 release */
    assert(g_inj_count == 2 && g_inj_events[1] == 0x150104C1u);
    (void)zvp_live_photo_tick(&lctx, 4000u, NULL, 0u);  /* 绝不重发 */
    assert(g_inj_count == 2);
    g_host_recording = false;
    zvp_live_photo_shutdown(&lctx);
    (void)unlink(ZVP_LIVE_CFG_PATH);

    printf("test_zvp_live_photo: ALL PASSED\n");
    return 0;
}
