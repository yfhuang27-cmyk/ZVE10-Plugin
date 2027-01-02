#include "zvp_pb_focus.h"

#include <stdio.h>
#include <string.h>

#if !defined(ZVP_HOST_TEST)
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>

#include "zvp_core.h"
#include "zvp_menu_touch.h"
#include "zvp_runtime.h"
#include "hal/zvp_hal.h"
#if defined(__arm__)
__asm__(".symver dlopen, dlopen@GLIBC_2.4");
__asm__(".symver dlsym, dlsym@GLIBC_2.4");
#endif
#endif

/* JPEG 的 APP1(EXIF) 段上限是 65533 字节，EXIF 一定落在文件头 64KB 内；
 * 再大只是图像数据，读进来纯属浪费。 */
#define ZVP_PB_FOCUS_HEAD_MAX (64u * 1024u)
#define ZVP_PB_FOCUS_MIN_FRAME_W 24
#define ZVP_PB_FOCUS_MIN_FRAME_H 18
/* ZVP_PB_FOCUS_DEF_FRAME_W / _H 定义在 zvp_pb_focus.h（host 测试要用） */

/* 同一路径重读限流间隔与状态轮询间隔；常量定义已迁至 zvp_pb_focus.h */
#define ZVP_PB_FOCUS_STATE_POLL_MS 100u

/* 屏幕翻折 180° 时是否需要对焦框再倒置一次。
 * LVGL 画布在 zvp_bridge_blit_argb8888(rot180=true) 时已整屏翻转，相机自身的
 * 回放画面也随翻折一起旋转，两者同步 → 默认不再二次倒置，否则会出现镜像。
 * 若实机确认翻折后框位置镜像，把此宏置 1 即可（映射层已支持）。 */
#ifndef ZVP_PB_FOCUS_ROT180_COMPENSATE
#define ZVP_PB_FOCUS_ROT180_COMPENSATE 0
#endif

/* ============================================================================
 * TIFF / EXIF 基础读取
 * ========================================================================== */

typedef struct {
    const uint8_t *base;
    size_t         size;
    bool           le;
} pbf_tiff_t;

static uint16_t pbf_rd16(const uint8_t *p, bool le)
{
    return le ? (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8))
              : (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t pbf_rd32(const uint8_t *p, bool le)
{
    return le ? ((uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24))
              : (((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                 ((uint32_t)p[2] << 8) | (uint32_t)p[3]);
}

static bool pbf_tiff_u16(const pbf_tiff_t *t, size_t off, uint16_t *out)
{
    if (!t || !out || off + 2u > t->size) {
        return false;
    }
    *out = pbf_rd16(t->base + off, t->le);
    return true;
}

static bool pbf_tiff_u32(const pbf_tiff_t *t, size_t off, uint32_t *out)
{
    if (!t || !out || off + 4u > t->size) {
        return false;
    }
    *out = pbf_rd32(t->base + off, t->le);
    return true;
}

typedef struct {
    uint16_t tag;
    uint16_t type;
    uint32_t count;
    size_t   data_off;   /* 数据在 tiff 内的偏移 */
    bool     inline_data;
} pbf_entry_t;

static size_t pbf_type_size(uint16_t type)
{
    switch (type) {
    case 1: case 2: case 6: case 7: return 1u;
    case 3: case 8:                 return 2u;
    case 4: case 9: case 11:        return 4u;
    case 5: case 10: case 12:       return 8u;
    default:                        return 0u;
    }
}

static bool pbf_read_entry(const pbf_tiff_t *t, size_t ifd_off, uint16_t idx, pbf_entry_t *out)
{
    if (!t || !out) {
        return false;
    }
    size_t off = ifd_off + 2u + (size_t)idx * 12u;
    if (off + 12u > t->size) {
        return false;
    }
    const uint8_t *p = t->base + off;
    out->tag = pbf_rd16(p, t->le);
    out->type = pbf_rd16(p + 2, t->le);
    out->count = pbf_rd32(p + 4, t->le);
    size_t esz = pbf_type_size(out->type);
    if (esz == 0u || out->count == 0u || out->count > 0x10000u) {
        return false;
    }
    size_t bytes = esz * (size_t)out->count;
    if (bytes <= 4u) {
        out->inline_data = true;
        out->data_off = off + 8u;
    } else {
        out->inline_data = false;
        uint32_t voff = pbf_rd32(p + 8, t->le);
        out->data_off = (size_t)voff;
    }
    if (out->data_off + bytes > t->size) {
        return false;
    }
    return true;
}

/* 读取 SHORT/LONG 数组的第 i 个元素 */
static bool pbf_entry_u16_at(const pbf_tiff_t *t, const pbf_entry_t *e, uint32_t i, uint16_t *out)
{
    if (!t || !e || !out || i >= e->count) {
        return false;
    }
    if (e->type == 3u) {
        size_t off = e->data_off + (size_t)i * 2u;
        return pbf_tiff_u16(t, off, out);
    }
    if (e->type == 4u) {
        uint32_t v = 0u;
        if (!pbf_tiff_u32(t, e->data_off + (size_t)i * 4u, &v)) {
            return false;
        }
        *out = (uint16_t)(v & 0xFFFFu);
        return true;
    }
    return false;
}

/* ============================================================================
 * Sony MakerNote：0x2027 FocusLocation / 0x2037 FocusFrameSize
 * ========================================================================== */

static bool pbf_parse_sony_ifd(const pbf_tiff_t *t, size_t ifd_off, zvp_pb_focus_info_t *out)
{
    uint16_t count = 0u;
    if (!pbf_tiff_u16(t, ifd_off, &count) || count == 0u || count > 512u) {
        return false;
    }
    bool has_loc = false;
    bool has_size = false;
    int32_t ref_w = 0, ref_h = 0, cx = 0, cy = 0;
    int32_t fw = 0, fh = 0;

    for (uint16_t i = 0u; i < count; ++i) {
        pbf_entry_t e;
        if (!pbf_read_entry(t, ifd_off, i, &e)) {
            continue;
        }
        if (e.tag == 0x2027u && e.count >= 4u) {
            uint16_t v0 = 0, v1 = 0, v2 = 0, v3 = 0;
            if (pbf_entry_u16_at(t, &e, 0u, &v0) &&
                pbf_entry_u16_at(t, &e, 1u, &v1) &&
                pbf_entry_u16_at(t, &e, 2u, &v2) &&
                pbf_entry_u16_at(t, &e, 3u, &v3)) {
                ref_w = (int32_t)v0;
                ref_h = (int32_t)v1;
                cx = (int32_t)v2;
                cy = (int32_t)v3;
                has_loc = true;
            }
        } else if (e.tag == 0x2037u && e.count >= 3u) {
            uint16_t v0 = 0, v1 = 0, v2 = 0;
            if (pbf_entry_u16_at(t, &e, 0u, &v0) &&
                pbf_entry_u16_at(t, &e, 1u, &v1) &&
                pbf_entry_u16_at(t, &e, 2u, &v2) &&
                v2 == 257u && v0 > 0u && v1 > 0u) {
                fw = (int32_t)v0;
                fh = (int32_t)v1;
                has_size = true;
            }
        }
        if (has_loc && has_size) {
            break;
        }
    }

    if (!has_loc) {
        return false;
    }
    /* 全 0 表示相机没有记录对焦点（MF / 无法获取），回放会退回中心 */
    if (cx <= 0 && cy <= 0) {
        return false;
    }
    if (ref_w <= 0 || ref_h <= 0) {
        /* 少数机型前两个值给 0，此时退化为图像像素坐标 */
        ref_w = out->img_w;
        ref_h = out->img_h;
    }
    if (ref_w <= 0 || ref_h <= 0) {
        return false;
    }
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (cx > ref_w) cx = ref_w;
    if (cy > ref_h) cy = ref_h;

    out->ref_w = ref_w;
    out->ref_h = ref_h;
    out->cx = cx;
    out->cy = cy;
    out->fw = has_size ? fw : 0;
    out->fh = has_size ? fh : 0;
    out->valid = true;
    return true;
}

static bool pbf_is_sony_prefix(const uint8_t *mn, size_t mn_len)
{
    if (!mn || mn_len < 12u) {
        return false;
    }
    return memcmp(mn, "SONY DSC ", 9u) == 0 ||
           memcmp(mn, "SONY CAM ", 9u) == 0 ||
           memcmp(mn, "SONY ARW ", 9u) == 0;
}

static bool pbf_sony_mn_offsets(const uint8_t *mn, size_t mn_len,
                                size_t *out_tiff_off, size_t *out_ifd_off)
{
    if (!mn || mn_len < 8u) {
        return false;
    }
    size_t tiff_off = 0u;
    if (pbf_is_sony_prefix(mn, mn_len)) {
        tiff_off = 12u;
    } else if (memcmp(mn, "II", 2u) != 0 && memcmp(mn, "MM", 2u) != 0) {
        return false;
    }
    if (tiff_off + 8u > mn_len) {
        return false;
    }
    const uint8_t *h = mn + tiff_off;
    bool le;
    if (h[0] == 'I' && h[1] == 'I') {
        le = true;
    } else if (h[0] == 'M' && h[1] == 'M') {
        le = false;
    } else {
        return false;
    }
    uint16_t magic = pbf_rd16(h + 2, le);
    uint32_t ifd = pbf_rd32(h + 4, le);
    if (magic != 42u || ifd == 0u || (size_t)ifd + 2u > mn_len - tiff_off) {
        return false;
    }
    *out_tiff_off = tiff_off;
    *out_ifd_off = (size_t)ifd;
    return true;
}

/* 尝试用某个基准 + IFD 起点解析，并要求结果自洽（焦点必须落在参考系内）。
 * 多基准候选轮流尝试时必须做这个校验，否则错误基准恰好命中垃圾数据会盖掉正确结果。 */
static bool pbf_try_ifd(const pbf_tiff_t *t, size_t ifd_off, zvp_pb_focus_info_t *out)
{
    if (!pbf_parse_sony_ifd(t, ifd_off, out)) {
        return false;
    }
    if (out->ref_w > 0 && out->ref_h > 0 &&
        (out->cx < 0 || out->cy < 0 || out->cx > out->ref_w || out->cy > out->ref_h)) {
        out->valid = false;
        return false;
    }
    return true;
}

/* Sony MakerNote 的排布有两种基准、两种开头，按命中率从高到低尝试：
 *  (1) 裸 IFD，条目数据偏移相对【外层 EXIF TIFF 头】—— ZV-E10 等 ILCE 机型实测形态；
 *  (2) 12 字节 "SONY DSC \0\0\0" 前缀后直接跟 IFD，偏移同样相对外层 TIFF 头；
 *  (3) 裸 IFD，偏移相对 MakerNote 起始；
 *  (4) SONY 前缀 + 裸 IFD，偏移相对 MakerNote 起始；
 *  (5) MakerNote 内部自带 II*\0 子 TIFF，偏移相对该子 TIFF 头（老机型 / 部分 ARW）；
 *  (6) 兜底：IFD 偏移相对 MakerNote 起始（带子 TIFF 头但偏移不自包含）。
 * 每个候选都要通过「焦点必须落在参考系内」的自洽校验，避免错误基准命中垃圾数据。 */
static bool pbf_parse_sony_mn(const pbf_tiff_t *outer, const uint8_t *mn, size_t mn_off,
                              size_t mn_len, zvp_pb_focus_info_t *out)
{
    if (!outer || !mn || mn_len < 2u) {
        return false;
    }

    /* 基准 = 外层 EXIF TIFF。若 MakerNote 以 "II"/"MM"/"SONY" 开头，第一个 16bit
     * 必然远超合理条目数（0x4949/0x4D4D/0x4F53），会被 count 上限挡掉。 */
    if (pbf_try_ifd(outer, mn_off, out)) {
        return true;
    }
    if (pbf_is_sony_prefix(mn, mn_len) && pbf_try_ifd(outer, mn_off + 12u, out)) {
        return true;
    }

    /* 基准 = MakerNote 起始 */
    pbf_tiff_t tmn;
    tmn.base = mn;
    tmn.size = mn_len;
    tmn.le = outer->le;
    if (pbf_try_ifd(&tmn, 0u, out)) {
        return true;
    }
    if (pbf_is_sony_prefix(mn, mn_len) && pbf_try_ifd(&tmn, 12u, out)) {
        return true;
    }

    size_t tiff_off = 0u, ifd_off = 0u;
    if (!pbf_sony_mn_offsets(mn, mn_len, &tiff_off, &ifd_off)) {
        return false;
    }
    /* 基准 = 子 TIFF 头 */
    pbf_tiff_t t;
    t.base = mn + tiff_off;
    t.size = mn_len - tiff_off;
    t.le = (t.base[0] == 'I');
    if (pbf_parse_sony_ifd(&t, ifd_off, out)) {
        return true;
    }
    /* 兜底：IFD 偏移相对 MakerNote 起始（沿用子 TIFF 的字节序） */
    pbf_tiff_t tfb;
    tfb.base = mn;
    tfb.size = mn_len;
    tfb.le = t.le;
    return pbf_parse_sony_ifd(&tfb, tiff_off + ifd_off, out);
}

/* ============================================================================
 * JPEG 段解析
 * ========================================================================== */

static bool pbf_jpeg_next_segment(const uint8_t *buf, size_t len, size_t *io_pos,
                                  uint8_t *out_marker, size_t *out_payload, size_t *out_plen)
{
    size_t p = *io_pos;
    while (p + 1u < len) {
        if (buf[p] != 0xFFu) {
            p++;
            continue;
        }
        uint8_t m = buf[p + 1u];
        if (m == 0xFFu) { p++; continue; }
        if (m == 0xD8u || m == 0x01u || (m >= 0xD0u && m <= 0xD7u)) {
            p += 2u;
            continue;
        }
        if (m == 0xDAu || m == 0xD9u) {
            return false;
        }
        if (p + 4u > len) {
            return false;
        }
        uint16_t seg_len = (uint16_t)(((uint16_t)buf[p + 2u] << 8) | buf[p + 3u]);
        if (seg_len < 2u || p + 2u + seg_len > len) {
            return false;
        }
        *out_marker = m;
        *out_payload = p + 4u;
        *out_plen = (size_t)seg_len - 2u;
        *io_pos = p + 2u + seg_len;
        return true;
    }
    return false;
}

static void pbf_read_sof_dims(const uint8_t *p, size_t plen, int32_t *w, int32_t *h)
{
    if (plen < 5u) {
        return;
    }
    int32_t hh = (int32_t)(((uint16_t)p[1] << 8) | p[2]);
    int32_t ww = (int32_t)(((uint16_t)p[3] << 8) | p[4]);
    if (ww > 0 && hh > 0) {
        *w = ww;
        *h = hh;
    }
}

/* 解析 EXIF TIFF：Orientation / PixelXDimension / PixelYDimension / MakerNote */
static int pbf_parse_exif_tiff(const uint8_t *base, size_t size, zvp_pb_focus_info_t *out)
{
    if (size < 8u) {
        return -1;
    }
    bool le;
    if (base[0] == 'I' && base[1] == 'I') {
        le = true;
    } else if (base[0] == 'M' && base[1] == 'M') {
        le = false;
    } else {
        return -1;
    }
    pbf_tiff_t t = { base, size, le };
    uint16_t magic = 0u;
    uint32_t ifd0 = 0u;
    if (!pbf_tiff_u16(&t, 2u, &magic) || magic != 42u) {
        return -1;
    }
    if (!pbf_tiff_u32(&t, 4u, &ifd0) || ifd0 == 0u) {
        return -1;
    }
    uint16_t n0 = 0u;
    if (!pbf_tiff_u16(&t, ifd0, &n0) || n0 == 0u || n0 > 512u) {
        return -1;
    }

    uint32_t exif_ifd = 0u;
    int32_t img_w = out->img_w;
    int32_t img_h = out->img_h;
    for (uint16_t i = 0u; i < n0; ++i) {
        pbf_entry_t e;
        if (!pbf_read_entry(&t, ifd0, i, &e)) {
            continue;
        }
        if (e.tag == 0x0112u && e.count >= 1u) {
            uint16_t v = 0u;
            if (pbf_entry_u16_at(&t, &e, 0u, &v) && v >= 1u && v <= 8u) {
                out->orientation = (uint8_t)v;
            }
        } else if (e.tag == 0x0100u && e.count >= 1u) {
            uint16_t v = 0u;
            if (pbf_entry_u16_at(&t, &e, 0u, &v) && v > 0u) {
                img_w = (int32_t)v;
            }
        } else if (e.tag == 0x0101u && e.count >= 1u) {
            uint16_t v = 0u;
            if (pbf_entry_u16_at(&t, &e, 0u, &v) && v > 0u) {
                img_h = (int32_t)v;
            }
        } else if (e.tag == 0x8769u) {
            if (e.type == 4u && e.count >= 1u) {
                (void)pbf_tiff_u32(&t, e.data_off, &exif_ifd);
            }
        }
    }

    const uint8_t *mn = NULL;
    size_t mn_off = 0u;
    size_t mn_len = 0u;

    if (exif_ifd != 0u) {
        uint16_t n1 = 0u;
        if (pbf_tiff_u16(&t, exif_ifd, &n1) && n1 > 0u && n1 <= 512u) {
            for (uint16_t i = 0u; i < n1; ++i) {
                pbf_entry_t e;
                if (!pbf_read_entry(&t, exif_ifd, i, &e)) {
                    continue;
                }
                if (e.tag == 0xA002u && e.count >= 1u) {
                    uint16_t v = 0u;
                    if (pbf_entry_u16_at(&t, &e, 0u, &v) && v > 0u) {
                        img_w = (int32_t)v;
                    }
                } else if (e.tag == 0xA003u && e.count >= 1u) {
                    uint16_t v = 0u;
                    if (pbf_entry_u16_at(&t, &e, 0u, &v) && v > 0u) {
                        img_h = (int32_t)v;
                    }
                } else if (e.tag == 0x927Cu && e.type == 7u && e.count > 0u) {
                    mn = base + e.data_off;
                    mn_off = e.data_off;
                    mn_len = (size_t)e.count;
                }
            }
        }
    }

    if (!mn || mn_len < 8u) {
        return -2;
    }
    out->img_w = img_w;
    out->img_h = img_h;
    if (!pbf_parse_sony_mn(&t, mn, mn_off, mn_len, out)) {
        return -3;
    }
    return 0;
}

int zvp_pb_focus_parse_jpeg(const uint8_t *buf, size_t len, zvp_pb_focus_info_t *out)
{
    if (!buf || len < 4u || !out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->orientation = 1u;

    if (buf[0] != 0xFFu || buf[1] != 0xD8u) {
        return -1;
    }

    size_t pos = 2u;
    bool got_exif = false;
    int exif_rc = -1;
    uint8_t marker = 0u;
    size_t payload = 0u, plen = 0u;

    while (pbf_jpeg_next_segment(buf, len, &pos, &marker, &payload, &plen)) {
        if (marker >= 0xC0u && marker <= 0xCFu &&
            marker != 0xC4u && marker != 0xC8u && marker != 0xCCu) {
            pbf_read_sof_dims(buf + payload, plen, &out->img_w, &out->img_h);
        } else if (marker == 0xE1u && plen >= 6u &&
                   memcmp(buf + payload, "Exif\0\0", 6u) == 0) {
            got_exif = true;
            exif_rc = pbf_parse_exif_tiff(buf + payload + 6u, plen - 6u, out);
            break;
        }
    }

    if (!got_exif) {
        return -1;
    }
    if (exif_rc != 0) {
        out->valid = false;
        return exif_rc;
    }
    if (out->img_w <= 0 || out->img_h <= 0) {
        /* SOF 缺失时用参考系兜底，避免除零 */
        out->img_w = out->ref_w;
        out->img_h = out->ref_h;
    }
    return out->valid ? 0 : -3;
}

/* ============================================================================
 * 屏幕映射
 * ========================================================================== */

bool zvp_pb_focus_map_screen_ex(const zvp_pb_focus_info_t *in,
                                int screen_w, int screen_h, bool rotated_180,
                                int *out_x, int *out_y, int *out_w, int *out_h)
{
    if (!in || !in->valid || screen_w <= 0 || screen_h <= 0) {
        return false;
    }
    int32_t ref_w = in->ref_w > 0 ? in->ref_w : in->img_w;
    int32_t ref_h = in->ref_h > 0 ? in->ref_h : in->img_h;
    if (ref_w <= 0 || ref_h <= 0) {
        return false;
    }
    int32_t img_w = in->img_w > 0 ? in->img_w : ref_w;
    int32_t img_h = in->img_h > 0 ? in->img_h : ref_h;

    int orient = in->orientation >= 1 && in->orientation <= 8 ? in->orientation : 1;
    bool swap = (orient >= 5 && orient <= 8);
    int32_t disp_img_w = swap ? img_h : img_w;
    int32_t disp_img_h = swap ? img_w : img_h;
    if (disp_img_w <= 0 || disp_img_h <= 0) {
        return false;
    }

    /* 回放为整图适配屏幕（letterbox），与机内显示一致 */
    int dw = screen_w;
    int dh = (int)(((int64_t)screen_w * disp_img_h) / disp_img_w);
    if (dh > screen_h) {
        dh = screen_h;
        dw = (int)(((int64_t)screen_h * disp_img_w) / disp_img_h);
    }
    if (dw <= 0 || dh <= 0) {
        return false;
    }
    int dx = (screen_w - dw) / 2;
    int dy = (screen_h - dh) / 2;

    /* 归一化到 0..100000，避免浮点 */
    int64_t nx = ((int64_t)in->cx * 100000) / ref_w;
    int64_t ny = ((int64_t)in->cy * 100000) / ref_h;
    if (nx < 0) nx = 0;
    if (nx > 100000) nx = 100000;
    if (ny < 0) ny = 0;
    if (ny > 100000) ny = 100000;

    int64_t tx = nx, ty = ny;
    switch (orient) {
    case 2: tx = 100000 - nx; break;
    case 3: tx = 100000 - nx; ty = 100000 - ny; break;
    case 4: ty = 100000 - ny; break;
    case 5: tx = ny; ty = nx; break;
    case 6: tx = 100000 - ny; ty = nx; break;
    case 7: tx = 100000 - ny; ty = 100000 - nx; break;
    case 8: tx = ny; ty = 100000 - nx; break;
    default: break;
    }

    int px = dx + (int)((tx * dw) / 100000);
    int py = dy + (int)((ty * dh) / 100000);

    int bw = ZVP_PB_FOCUS_DEF_FRAME_W;
    int bh = ZVP_PB_FOCUS_DEF_FRAME_H;
    if (swap) {
        /* 默认框也必须跟着显示轴交换：ZV-E10 机内 JPEG 普遍没有 0x2037
         * （真机日志 frame=0x0），竖拍时若仍用 44x32 就会画成一个横框。 */
        bw = ZVP_PB_FOCUS_DEF_FRAME_H;
        bh = ZVP_PB_FOCUS_DEF_FRAME_W;
    }
    if (in->fw > 0 && in->fh > 0) {
        if (swap) {
            /* 竖拍（Orientation 5..8）：旋转后显示宽对应参考系 Y 轴、显示高对应 X 轴。
             * 必须按显示轴各自的归一化分母取比例，否则宽高用错轴会把框拉变形
             * （旧实现先按未旋转轴缩放再交换，两轴比例不一致）。 */
            bw = (int)(((int64_t)in->fh * dw) / ref_h);
            bh = (int)(((int64_t)in->fw * dh) / ref_w);
        } else {
            bw = (int)(((int64_t)in->fw * dw) / ref_w);
            bh = (int)(((int64_t)in->fh * dh) / ref_h);
        }
    }
    if (bw < ZVP_PB_FOCUS_MIN_FRAME_W) bw = ZVP_PB_FOCUS_MIN_FRAME_W;
    if (bh < ZVP_PB_FOCUS_MIN_FRAME_H) bh = ZVP_PB_FOCUS_MIN_FRAME_H;
    if (bw > dw) bw = dw;
    if (bh > dh) bh = dh;

    int x = px - bw / 2;
    int y = py - bh / 2;
    if (x < dx) x = dx;
    if (y < dy) y = dy;
    if (x + bw > dx + dw) x = dx + dw - bw;
    if (y + bh > dy + dh) y = dy + dh - bh;

    /* 屏幕翻折 180°：整屏倒置后再落位，仍保持在屏内 */
    if (rotated_180) {
        x = screen_w - x - bw;
        y = screen_h - y - bh;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x + bw > screen_w) x = screen_w - bw;
        if (y + bh > screen_h) y = screen_h - bh;
    }

    if (out_x) *out_x = x;
    if (out_y) *out_y = y;
    if (out_w) *out_w = bw;
    if (out_h) *out_h = bh;
    return true;
}

bool zvp_pb_focus_map_screen(const zvp_pb_focus_info_t *in,
                             int screen_w, int screen_h,
                             int *out_x, int *out_y, int *out_w, int *out_h)
{
    return zvp_pb_focus_map_screen_ex(in, screen_w, screen_h, false,
                                      out_x, out_y, out_w, out_h);
}

/* ============================================================================
 * 显示角（disp_deg）与 EXIF Orientation 的互转
 *
 * 角度语义与 map_screen() 的坐标变换严格一致（顺时针为正，屏幕坐标系 y 向下）：
 *   Orientation 6 → tx = 1-ny, ty = nx   ≡ 顺时针 90°
 *   Orientation 8 → tx = ny,  ty = 1-nx  ≡ 顺时针 270°
 *   Orientation 3 → 两者皆取反            ≡ 顺时针 180°
 * 纯镜像档（2/4）不产生旋转，转置档（5/7）取最接近的 90/270 档。
 * ========================================================================== */

int zvp_pb_focus_orient_to_deg(uint8_t orientation)
{
    switch (orientation) {
    case 6: return 90;    /* 顺时针 90° */
    case 7: return 90;    /* 转置 + 镜像，取最近的 90° 档 */
    case 3: return 180;   /* 180° */
    case 4: return 180;   /* 垂直镜像，取最近的 180° 档 */
    case 8: return 270;   /* 顺时针 270°（= 逆时针 90°） */
    case 5: return 270;   /* 转置，取最近的 270° 档 */
    case 2:               /* 水平镜像，不产生旋转 */
    case 1:
    default: return 0;
    }
}

uint8_t zvp_pb_focus_deg_to_orient(int deg)
{
    int d = deg % 360;
    if (d < 0) {
        d += 360;
    }
    /* 归一到最近的 90° 档 */
    if (d < 45)  return 1u;
    if (d < 135) return 6u;
    if (d < 225) return 3u;
    if (d < 315) return 8u;
    return 1u;
}

/* ============================================================================
 * 相机侧实时显示角：libObj.so 反汇编还原
 *
 * 打印点（FW 2.02/2.03，libObj.so 0x1f0184）：
 *   [ObjEffect]JPEG DEG %d, ROTATE DEG %d, DISP DEG %d [%d deg.]
 * 五个字节全部来自 AvbbcBackup::Read2Byte()，ID 与栈槽对应关系：
 *   byte@43 = backup(0x1014)  -> "JPEG DEG"   （底档旋转，0..3）
 *   byte@46 = backup(0x101b)  -> "ROTATE DEG" （用户显示旋转设置，0..3）
 *   byte@45 = backup(0x1015)  -> "DISP DEG"   （显示旋转使能）
 *   byte@44 = backup(0x1013)  -> 附加 270° 偏置
 *   byte@42 = backup(0x106b)  -> 显示朝向枚举（2 = 正常）
 *
 * byte@46 经 tbb 跳表（0x1f0038 处，表项 0x19/0x17/0x04/0x02）映射成偏移：
 *   0 -> 1、1 -> 0、2 -> 3、3 -> 2   即 a = (1 - rotate_deg) & 3
 *
 * 折算函数 libObj+0xe49750（Thumb）：
 *   if (rotate_deg == 0)                     return 0;
 *   if (disp_deg == 0)                       return a;
 *   idx = (jpeg_deg + a) & 3;
 *   if (e49734(jpeg_deg, disp_orient))       idx = (idx + 2) & 3;
 *   if (flag_1013 != 0)                      idx = (idx + 3) & 3;
 *   return idx & 3;
 * 其中 e49734(j, o) = (j == 1 || j == 3) && (o != 2)。
 *
 * 调用方随后把 0..3 映射为 0 / 90 / 180 / 270 度（0x1f01fa..0x1f0220），
 * 越界值取 -1。这里逐条照搬，不做语义改写。
 * ========================================================================== */

int zvp_pb_focus_live_rot_index(uint8_t jpeg_deg, uint8_t rotate_deg,
                                uint8_t disp_deg, uint8_t flag_1013,
                                uint8_t disp_orient)
{
    if (rotate_deg > 3u || jpeg_deg > 3u) {
        return -1;
    }
    unsigned a = (unsigned)((1u - (unsigned)rotate_deg) & 3u);
    if (rotate_deg == 0u) {
        return 0;
    }
    if (disp_deg == 0u) {
        return (int)a;
    }
    unsigned idx = ((unsigned)jpeg_deg + a) & 3u;
    if ((jpeg_deg == 1u || jpeg_deg == 3u) && disp_orient != 2u) {
        idx = (idx + 2u) & 3u;
    }
    if (flag_1013 != 0u) {
        idx = (idx + 3u) & 3u;
    }
    return (int)(idx & 3u);
}

/* ============================================================================
 * 纯逻辑：路径分类与 RAW+JPEG 伴生识别
 * ========================================================================== */

static char pbf_ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static bool pbf_is_sep(char c)
{
    return c == '/' || c == '\\';
}

static bool pbf_ext_is(const char *path, const char *ext)
{
    if (!path || !ext) {
        return false;
    }
    size_t n = strlen(path);
    size_t el = strlen(ext);
    if (el == 0u || n < el + 1u) {
        return false;
    }
    const char *e = path + n - el;
    if (e[-1] != '.') {
        return false;
    }
    for (size_t i = 0u; i < el; ++i) {
        if (pbf_ascii_lower(e[i]) != pbf_ascii_lower(ext[i])) {
            return false;
        }
    }
    return true;
}

static bool pbf_has_dir_segment(const char *path, const char *seg)
{
    if (!path || !seg || seg[0] == '\0') {
        return false;
    }
    size_t slen = strlen(seg);
    const char *p = path;
    while (*p != '\0') {
        if (p == path || pbf_is_sep(p[-1])) {
            size_t i = 0u;
            while (i < slen && p[i] != '\0' &&
                   pbf_ascii_lower(p[i]) == pbf_ascii_lower(seg[i])) {
                ++i;
            }
            if (i == slen && pbf_is_sep(p[i])) {
                return true;
            }
        }
        ++p;
    }
    return false;
}

static size_t pbf_stem_len(const char *path)
{
    if (!path) {
        return 0u;
    }
    const char *last_sep = NULL;
    const char *last_dot = NULL;
    for (const char *p = path; *p != '\0'; ++p) {
        if (pbf_is_sep(*p)) {
            last_sep = p;
        } else if (*p == '.') {
            last_dot = p;
        }
    }
    if (last_dot && (!last_sep || last_dot > last_sep)) {
        return (size_t)(last_dot - path);
    }
    return strlen(path);
}

zvp_pbf_media_kind_t zvp_pb_focus_classify_path(const char *path)
{
    if (!path || path[0] == '\0') {
        return ZVP_PBF_MEDIA_IGNORE;
    }
    if (pbf_ext_is(path, "jpg") || pbf_ext_is(path, "jpeg") || pbf_ext_is(path, "jpe")) {
        /* 仅将 DCIM 下的 JPG 视为照片；THMBNL 目录为视频缩略图，按非照片清框且不读头 */
        if (pbf_has_dir_segment(path, "THMBNL")) {
            return ZVP_PBF_MEDIA_CLEAR;
        }
        if (pbf_has_dir_segment(path, "DCIM")) {
            return ZVP_PBF_MEDIA_PHOTO_JPEG;
        }
        return ZVP_PBF_MEDIA_IGNORE;
    }
    if (pbf_ext_is(path, "arw") || pbf_ext_is(path, "mp4") || pbf_ext_is(path, "mov") ||
        pbf_ext_is(path, "mts") || pbf_ext_is(path, "m2ts") || pbf_ext_is(path, "avi") ||
        pbf_ext_is(path, "hif") || pbf_ext_is(path, "heif") ||
        pbf_ext_is(path, "tif") || pbf_ext_is(path, "tiff")) {
        return ZVP_PBF_MEDIA_CLEAR;
    }
    return ZVP_PBF_MEDIA_IGNORE;
}

bool zvp_pb_focus_same_stem(const char *a, const char *b)
{
    if (!a || !b || a[0] == '\0' || b[0] == '\0') {
        return false;
    }
    size_t la = pbf_stem_len(a);
    size_t lb = pbf_stem_len(b);
    if (la == 0u || la != lb) {
        return false;
    }
    for (size_t i = 0u; i < la; ++i) {
        char ca = pbf_is_sep(a[i]) ? '/' : pbf_ascii_lower(a[i]);
        char cb = pbf_is_sep(b[i]) ? '/' : pbf_ascii_lower(b[i]);
        if (ca != cb) {
            return false;
        }
    }
    return true;
}

static bool pbf_same_path(const char *a, const char *b)
{
    if (!a || !b || a[0] == '\0' || b[0] == '\0') {
        return false;
    }
    size_t i = 0u;
    while (a[i] != '\0' && b[i] != '\0') {
        char ca = pbf_is_sep(a[i]) ? '/' : pbf_ascii_lower(a[i]);
        char cb = pbf_is_sep(b[i]) ? '/' : pbf_ascii_lower(b[i]);
        if (ca != cb) {
            return false;
        }
        ++i;
    }
    return a[i] == '\0' && b[i] == '\0';
}

bool zvp_pb_focus_is_companion_raw(const char *path,
                                   const char *cur_path,
                                   const char *pending_path,
                                   bool pending_clear)
{
    if (!pbf_ext_is(path, "arw")) {
        return false;
    }
    if (cur_path && cur_path[0] != '\0' && zvp_pb_focus_same_stem(path, cur_path)) {
        return true;
    }
    if (!pending_clear && pending_path && pending_path[0] != '\0' &&
        zvp_pb_focus_same_stem(path, pending_path)) {
        return true;
    }
    return false;
}

bool zvp_pb_focus_should_skip_reopen(bool hook_installed,
                                     bool cur_valid,
                                     const char *path,
                                     const char *cur_path,
                                     uint64_t now_ms,
                                     uint64_t last_parse_ms)
{
    if (!pbf_same_path(path, cur_path)) {
        return false;
    }
    /* 已安装 0xe49750 实时显示角 Hook 且当前已有效解析时，旋转不再需要重读文件头，
     * 同路径直接跳过，彻底杜绝删当前照片或切图二次抢开。 */
    if (hook_installed && cur_valid) {
        return true;
    }
    return last_parse_ms != 0u && now_ms >= last_parse_ms &&
           (now_ms - last_parse_ms) < ZVP_PB_FOCUS_REOPEN_MIN_MS;
}

void zvp_pbf_queue_reset(zvp_pbf_queue_t *q)
{
    if (!q) {
        return;
    }
    memset(q, 0, sizeof(*q));
    q->pending_mode = -1;
}

void zvp_pbf_queue_note_open(zvp_pbf_queue_t *q, const char *path, int mode)
{
    if (!q || !path) {
        return;
    }
    zvp_pbf_media_kind_t kind = zvp_pb_focus_classify_path(path);
    if (kind == ZVP_PBF_MEDIA_IGNORE) {
        return;
    }
    if (kind == ZVP_PBF_MEDIA_PHOTO_JPEG) {
        /* Fsys_Open mode bit1 (0x02) 表示写模式；写盘/改写 JPEG 绝不入队触发读卡 (#154) */
        if (mode >= 0 && (mode & 2) != 0) {
            return;
        }
        snprintf(q->pending_path, sizeof(q->pending_path), "%s", path);
        q->pending_mode = mode;
        q->pending_clear = false;
        if (!q->clear_cur_frame) {
            q->pending_clear_path[0] = '\0';
        }
        q->pending_seq++;
    } else if (!zvp_pb_focus_is_companion_raw(path, q->locked_cur_path,
                                              q->pending_path, q->pending_clear)) {
        q->pending_path[0] = '\0';
        q->pending_mode = -1;
        q->pending_clear = true;
        snprintf(q->pending_clear_path, sizeof(q->pending_clear_path), "%s", path);
        q->pending_seq++;
    }
}

bool zvp_pbf_queue_note_remove(zvp_pbf_queue_t *q,
                               const char *path,
                               uint64_t now_ms,
                               bool *out_canceled_pending,
                               bool *out_cleared_cur)
{
    bool canceled = false;
    bool cleared = false;
    if (!q) {
        if (out_canceled_pending) *out_canceled_pending = false;
        if (out_cleared_cur) *out_cleared_cur = false;
        return false;
    }
    uint64_t until = now_ms + ZVP_PB_FOCUS_REMOVE_QUIET_MS;
    if (until > q->remove_quiet_until_ms) {
        q->remove_quiet_until_ms = until;
    }
    if (path && path[0] != '\0') {
        if (q->pending_path[0] != '\0') {
            /* 删图期间无条件取消任何待读 JPEG 请求，防止邻图预读抢占 I/O (#154) */
            q->pending_path[0] = '\0';
            q->pending_mode = -1;
            if (!q->pending_clear) {
                q->pending_seq = 0u;
            }
            canceled = true;
        }
        if (q->locked_cur_path[0] != '\0' && pbf_same_path(path, q->locked_cur_path)) {
            q->locked_cur_path[0] = '\0';
            q->clear_cur_frame = true;
            snprintf(q->pending_clear_path, sizeof(q->pending_clear_path), "%s", path);
            cleared = true;
        }
    }
    if (out_canceled_pending) {
        *out_canceled_pending = canceled;
    }
    if (out_cleared_cur) {
        *out_cleared_cur = cleared;
    }
    return canceled || cleared;
}

bool zvp_pbf_queue_take(zvp_pbf_queue_t *q,
                        uint64_t now_ms,
                        char *out_path,
                        size_t out_sz,
                        int *out_mode,
                        bool *out_clear,
                        char *clear_path,
                        size_t clear_sz,
                        bool *out_quiet_suppressed)
{
    if (out_mode) *out_mode = -1;
    if (out_clear) *out_clear = false;
    if (clear_path && clear_sz > 0u) clear_path[0] = '\0';
    if (out_quiet_suppressed) *out_quiet_suppressed = false;
    if (!q) {
        return false;
    }

    /* 1. 被删除的是当前已激活显示的照片：无条件立即放行清框，不等待静默窗。 */
    if (q->clear_cur_frame) {
        q->clear_cur_frame = false;
        if (clear_path && clear_sz > 0u) {
            snprintf(clear_path, clear_sz, "%s", q->pending_clear_path);
        }
        if (!q->pending_clear) {
            q->pending_clear_path[0] = '\0';
        }
        if (out_clear) {
            *out_clear = true;
        }
        return true;
    }

    if (q->pending_seq == 0u) {
        return false;
    }

    /* 2. 切换到视频或纯 RAW 等非照片媒体：立即放行清框。 */
    if (q->pending_clear) {
        q->pending_clear = false;
        q->pending_seq = 0u;
        q->locked_cur_path[0] = '\0';
        if (clear_path && clear_sz > 0u) {
            snprintf(clear_path, clear_sz, "%s", q->pending_clear_path);
        }
        q->pending_clear_path[0] = '\0';
        if (out_clear) {
            *out_clear = true;
        }
        return true;
    }

    /* 3. JPEG 待读请求：若仍在删图 300ms 静默窗内，暂缓出队以阻止连删抢卡。 */
    if (q->pending_path[0] != '\0') {
        if (now_ms < q->remove_quiet_until_ms) {
            if (out_quiet_suppressed) {
                *out_quiet_suppressed = true;
            }
            return false;
        }
        q->pending_seq = 0u;
        if (out_path && out_sz > 0u) {
            snprintf(out_path, out_sz, "%s", q->pending_path);
        }
        if (out_mode) {
            *out_mode = q->pending_mode;
        }
        snprintf(q->locked_cur_path, sizeof(q->locked_cur_path), "%s", q->pending_path);
        q->pending_path[0] = '\0';
        q->pending_mode = -1;
        return true;
    }

    return false;
}

/* ============================================================================
 * 平台侧：路径捕获、文件读取、状态机
 * ========================================================================== */

/* 功能总开关：与平台状态机解耦，host 单测也要能读写，故放在 #if 之外。
 * 默认开启；只有持久化配置显式写了 0 才关闭。 */
static bool s_enabled = true;

bool zvp_pb_focus_is_enabled(void)
{
    return s_enabled;
}

bool zvp_pb_focus_enabled_from_prefs(bool field_present, uint8_t value)
{
    if (!field_present) {
        return true;   /* 旧版配置没有该字段 → 默认开启 */
    }
    return value != 0u;
}

bool zvp_pb_focus_should_show(bool enabled, bool has_frame, bool preview_visible)
{
    return enabled && has_frame && preview_visible;
}

#if !defined(ZVP_HOST_TEST)

static volatile int      s_pending_lock = 0;
static zvp_pbf_queue_t   s_queue = { .pending_mode = -1 };
static volatile int      s_pb_open_atomic = 0;

static char              s_cur_path[ZVP_PB_FOCUS_PATH_MAX];
static char              s_pb_media_path[ZVP_PB_FOCUS_PATH_MAX];
static volatile int      s_pb_media_lock = 0;
static volatile unsigned long s_pb_internal_open_tid = 0u;
static zvp_pb_focus_info_t s_cur_info;
static bool              s_cur_valid = false;
static bool              s_pb_open = false;
static uint64_t          s_last_pb_check_ms = 0u;
static uint64_t          s_pb_enter_ms = 0u;
static bool              s_no_path_logged = false;
static uint32_t          s_open_logs = 0u;
static uint8_t           s_head_buf[ZVP_PB_FOCUS_HEAD_MAX];

/* 单图预览可见性：只有 ViewSinglePb 位于最顶层时才画框。
 * 放大 / 原生菜单 / 网格视图期间只隐藏浮层，s_cur_info 缓存保留，
 * 退回单图预览后立即恢复显示，无需重读文件头。 */
static bool              s_preview_visible = false;
static uint64_t          s_last_preview_check_ms = 0u;
static uint32_t          s_preview_logs = 0u;
/* 是否至少成功识别过一次单图预览。未识别成功过时不做遮挡判定，
 * 退回「有对焦点就显示」的旧行为，避免 ViewManager 结构变化导致整框消失。 */
static bool              s_preview_seen = false;

/* 当前生效的显示角（0/90/180/270）。s_disp_override < 0 表示按 EXIF 推导。 */
static int               s_disp_override = -1;
static int               s_disp_deg = -1;
static uint64_t          s_last_parse_ms = 0u;

/* ============================================================================
 * libObj.so + 0xe49750 内联 Hook：捕获相机自己的显示旋转档位
 *
 * 为什么不用 AvbbcBackup::Read2Byte：真机实测它对 0x1014/0x101b/0x1015/
 * 0x1013/0x106b 一律返回 rc=1（失败），说明这些 ID 是 ObjEffect 内部参数键，
 * 不是 NVRAM 备份键。改走内联 Hook 直接拿相机算出来的结果。
 *
 * 原函数签名（AAPCS，6 个入参）：
 *   int f(uint8_t a, uint8_t rot_deg, uint8_t auto_rot,
 *         uint8_t feasible, uint8_t temp_rot, uint8_t disp_orient)
 *   a 由 0x1f0038 的 tbb 跳表按 rot_deg 映射：a = (1 - rot_deg) & 3
 *   返回 0..3，调用方再映射为 0/90/180/270。
 *
 * Hook 只做「观测」：自身不改变任何语义，权威返回值来自蹦床执行完原函数
 * 前 12 字节后跳回 +12 的真实结果，因此相机画面旋转行为零改动。
 * ========================================================================== */

/* 原函数入口前 16 字节（FW 2.02 / 2.03 实测一致，Fail-Closed 严格比对） */
static const uint8_t k_e49750_orig[16] = {
    0xF8u, 0xB5u, 0x00u, 0xAFu, 0x3Cu, 0x7Eu, 0x3Eu, 0x7Fu,
    0x82u, 0xB1u, 0x83u, 0xB1u, 0x08u, 0x18u, 0xC5u, 0xB2u
};

extern int      zvp_pbf_e49750_tramp(uint32_t a, uint32_t rot_deg, uint32_t auto_rot,
                                     uint32_t feasible, uint32_t temp_rot,
                                     uint32_t disp_orient);
extern uint32_t zvp_pbf_e49750_resume;

/* 蹦床返回的权威档位（0..3）→ 显示角，供 tick 原子读取；-1 表示尚未捕获 */
static volatile int32_t  s_hook_deg = -1;
static volatile uint32_t s_hook_calls = 0u;
/* 上一次已打印的档位：只有档位跳变时才打日志。
 * 回放里同一档位会被每帧反复调用，逐条打印会瞬间刷屏；改成跳变触发后
 * 日志量恒定，且 0/90/180/270 每一档的第一次出现都不会漏（含 270°）。 */
static volatile int32_t  s_last_logged_idx = -1;
static bool              s_hook_installed = false;
static uint32_t          s_hook_addr = 0u;

/* viewUnified2.so PAS_IndexFooter 缩放图光标挂钩（零 I/O 纯观测） */
static const uint8_t k_idx_clip_orig[16] = {
    0xF0u, 0xB5u, 0x05u, 0x46u, 0x89u, 0xB0u, 0x00u, 0xF5u,
    0x30u, 0x60u, 0x0Eu, 0x46u, 0x00u, 0xAFu, 0x08u, 0x30u
};
static const uint8_t k_idx_dcf_orig[16] = {
    0x2Du, 0xE9u, 0xF0u, 0x41u, 0x06u, 0x46u, 0x8Cu, 0xB0u,
    0x00u, 0xF5u, 0x30u, 0x60u, 0x14u, 0x46u, 0x00u, 0xAFu
};
static const uint8_t k_idx_raw_orig[16] = {
    0x2Du, 0xE9u, 0xF0u, 0x41u, 0x9Eu, 0xB0u, 0x00u, 0xAFu,
    0x04u, 0x46u, 0x07u, 0xF1u, 0x54u, 0x00u, 0x0Eu, 0x46u
};
extern void     zvp_idx_clip_tramp(void *self, const char *clip_name);
extern uint32_t zvp_idx_clip_resume;
extern void     zvp_idx_dcf_tramp(void *self, uint32_t dir_num, uint32_t file_num);
extern uint32_t zvp_idx_dcf_resume;
extern void     zvp_idx_raw_tramp(void *self, const char *raw_name);
extern uint32_t zvp_idx_raw_resume;

static bool              s_grid_hooks_installed = false;
static uint32_t          s_idx_clip_addr = 0u;
static uint32_t          s_idx_dcf_addr = 0u;
static uint32_t          s_idx_raw_addr = 0u;
static volatile int      s_grid_lock = 0;
static uint8_t           s_grid_kind = 0u; /* 0=none, 1=dcf photo, 2=clip mp4 */
static uint32_t          s_grid_dir = 0u;
static uint32_t          s_grid_file = 0u;
static char              s_grid_clip[48];

typedef int (*pbf_fn_pb_open_t)(void);
static pbf_fn_pb_open_t s_fn_pb_open = NULL;

static void pbf_clear_state(void);
static void pbf_clear_pending_and_locked_cur(void);

void zvp_pb_focus_set_enabled(bool enabled)
{
    if (s_enabled == enabled) {
        return;
    }
    s_enabled = enabled;
    if (!enabled) {
        /* 立即清框 + 隐藏：screen_rect() / is_active() 也会因开关关闭直接返回 false，
         * 因此调用方紧接着的 zvp_ui_sync_overlay() 一定能撤掉浮层。 */
        pbf_clear_state();
        pbf_clear_pending_and_locked_cur();
        s_preview_visible = false;
        s_last_preview_check_ms = 0u;
        s_last_parse_ms = 0u;
        zvp_logf("[pbf] disabled -> clear focus frame, skip sd read");
    } else {
        /* 重新开启：清掉限流时间戳，下一次 JPEG 打开立即重新解析 */
        s_last_parse_ms = 0u;
        s_last_preview_check_ms = 0u;
        zvp_logf("[pbf] enabled -> resume on next jpeg open");
    }
}

static bool pbf_is_sendable_media_path(const char *path)
{
    if (!path || !path[0]) return false;
    /* 必须来自 SD 卡盘符（A:/ 或 B:/），防止 /usr/share/aveffect/film_bg2.jpg 等系统资源覆盖当前视频路径 */
    if (!((path[0] == 'A' || path[0] == 'a' || path[0] == 'B' || path[0] == 'b') &&
          path[1] == ':' && (path[2] == '/' || path[2] == '\\'))) {
        return false;
    }
    if (pbf_has_dir_segment(path, "THMBNL")) return false;
    if (!pbf_has_dir_segment(path, "DCIM") &&
        !pbf_has_dir_segment(path, "CLIP") &&
        !pbf_has_dir_segment(path, "DOUBLE") &&
        !pbf_has_dir_segment(path, "LIVE") &&
        !pbf_has_dir_segment(path, "BEAUTY")) {
        return false;
    }
    return pbf_ext_is(path, "jpg") || pbf_ext_is(path, "jpeg") ||
           pbf_ext_is(path, "jpe") || pbf_ext_is(path, "arw") ||
           pbf_ext_is(path, "mp4") || pbf_ext_is(path, "hif") ||
           pbf_ext_is(path, "heif");
}

static void pbf_note_media_path(const char *path)
{
    if (!pbf_is_sendable_media_path(path)) return;
    bool changed = false;
    while (__sync_lock_test_and_set(&s_pb_media_lock, 1)) {}
    if (strcmp(s_pb_media_path, path) != 0) {
        snprintf(s_pb_media_path, sizeof(s_pb_media_path), "%s", path);
        changed = true;
    }
    __sync_lock_release(&s_pb_media_lock);
    if (changed && pbf_ext_is(path, "mp4")) {
        zvp_logf("[pbf] track mp4: %s", path);
    }
}

static void pbf_clear_media_path(void)
{
    while (__sync_lock_test_and_set(&s_pb_media_lock, 1)) {}
    s_pb_media_path[0] = '\0';
    __sync_lock_release(&s_pb_media_lock);
}

void zvp_pb_focus_note_open_ex(const char *path, int mode)
{
    /* 忽略插件自身 FTP/后台读卡线程的 Fsys_Open，防止上传队列反向污染当前回放媒体路径 */
    unsigned long itid = __atomic_load_n(&s_pb_internal_open_tid, __ATOMIC_ACQUIRE);
    if (itid != 0u && itid == (unsigned long)(uintptr_t)pthread_self()) {
        return;
    }
    /* 非回放态直接短路，避免拍照写卡、设置存盘等非回放 I/O 污染队列 */
    if (!__atomic_load_n(&s_pb_open_atomic, __ATOMIC_ACQUIRE)) {
        return;
    }
    pbf_note_media_path(path);
    if (!s_enabled) {
        return;
    }
    zvp_pbf_media_kind_t kind = zvp_pb_focus_classify_path(path);
    if (kind == ZVP_PBF_MEDIA_IGNORE) {
        return;
    }
    while (__sync_lock_test_and_set(&s_pending_lock, 1)) {
        /* 极短临界区，自旋即可 */
    }
    zvp_pbf_queue_note_open(&s_queue, path, mode);
    __sync_synchronize();
    __sync_lock_release(&s_pending_lock);
}

void zvp_pb_focus_note_open(const char *path)
{
    zvp_pb_focus_note_open_ex(path, -1);
}

void zvp_pb_focus_note_remove(const char *path)
{
    if (!s_enabled) {
        return;
    }
    uint64_t now_ms = zvp_monotonic_ms();
    bool canceled = false;
    bool cleared = false;
    while (__sync_lock_test_and_set(&s_pending_lock, 1)) {
        /* 极短临界区，自旋即可 */
    }
    zvp_pbf_queue_note_remove(&s_queue, path, now_ms, &canceled, &cleared);
    __sync_synchronize();
    __sync_lock_release(&s_pending_lock);
    /* 不在索尼 Fsys_Remove 删除线程内调用 zvp_logf() 写盘，清框由 UI 线程 tick 统一记录 (#154) */
}

static bool pbf_take_pending(uint64_t now_ms,
                             char *out,
                             size_t out_sz,
                             int *out_mode,
                             bool *out_clear,
                             char *clear_path,
                             size_t clear_sz)
{
    while (__sync_lock_test_and_set(&s_pending_lock, 1)) {
    }
    bool got = zvp_pbf_queue_take(&s_queue, now_ms, out, out_sz, out_mode,
                                  out_clear, clear_path, clear_sz, NULL);
    __sync_lock_release(&s_pending_lock);
    return got;
}

static void pbf_sync_locked_cur_path(const char *cur_path)
{
    while (__sync_lock_test_and_set(&s_pending_lock, 1)) {
    }
    if (cur_path && cur_path[0] != '\0') {
        snprintf(s_queue.locked_cur_path, sizeof(s_queue.locked_cur_path), "%s", cur_path);
    } else {
        s_queue.locked_cur_path[0] = '\0';
    }
    __sync_lock_release(&s_pending_lock);
}

static bool pbf_playback_open(void)
{
    if (!s_fn_pb_open) {
        s_fn_pb_open = (pbf_fn_pb_open_t)dlsym(RTLD_DEFAULT,
                                               "_ZN18WrapperSettingUtil14isPlaybackOpenEv");
    }
    return s_fn_pb_open ? (s_fn_pb_open() != 0) : false;
}

static void pbf_clear_state(void)
{
    s_cur_path[0] = '\0';
    memset(&s_cur_info, 0, sizeof(s_cur_info));
    s_cur_valid = false;
    s_disp_deg = -1;
}

static void pbf_clear_pending_and_locked_cur(void)
{
    while (__sync_lock_test_and_set(&s_pending_lock, 1)) {
    }
    zvp_pbf_queue_reset(&s_queue);
    __sync_lock_release(&s_pending_lock);
}

/* 按当前生效来源刷新显示角；返回是否发生变化。 */
static bool pbf_refresh_disp_deg(void)
{
    int deg;
    if (s_disp_override >= 0) {
        deg = s_disp_override;
    } else if (s_cur_valid) {
        deg = zvp_pb_focus_orient_to_deg(s_cur_info.orientation);
    } else {
        deg = -1;
    }
    if (deg == s_disp_deg) {
        return false;
    }
    s_disp_deg = deg;
    return true;
}

/* ============================================================================
 * 0xe49750 内联 Hook 安装
 * ========================================================================== */

/* Thumb 绝对跳转：ldr.w pc, [pc, #0] + .word target + nop + nop（共 12 字节） */
static void pbf_encode_thumb_abs_branch(uint8_t out[12], uint32_t target)
{
    uint32_t tgt = target | 1u;
    out[0] = 0xDFu; out[1] = 0xF8u; out[2] = 0x00u; out[3] = 0xF0u;
    memcpy(out + 4, &tgt, 4u);
    out[8] = 0x00u; out[9] = 0xBFu; out[10] = 0x00u; out[11] = 0xBFu;
}

/* 内联 Hook 本体：只观测，不改语义。
 * 返回值直接来自蹦床（执行完原函数前 12 字节并跳回 +12 的真实结果），
 * 因此相机自身的画面旋转完全不受影响。 */
__attribute__((noinline, used))
static uint32_t zvp_pbf_hook_e49750(uint32_t a, uint32_t rot_deg, uint32_t auto_rot,
                                    uint32_t feasible, uint32_t temp_rot,
                                    uint32_t disp_orient)
{
    int idx = zvp_pbf_e49750_tramp(a, rot_deg, auto_rot, feasible, temp_rot, disp_orient);

    if (idx >= 0 && idx <= 3) {
        __atomic_store_n(&s_hook_deg, (int32_t)(idx * 90), __ATOMIC_RELEASE);
        __atomic_fetch_add(&s_hook_calls, 1u, __ATOMIC_RELAXED);
    }
    /* 只在档位跳变时打印：首帧必然打印（-1 → idx），之后 0/90/180/270
     * 每一次切换都留痕，同档位重复调用静默，避免回放时刷屏。 */
    if (__atomic_exchange_n(&s_last_logged_idx, (int32_t)idx, __ATOMIC_ACQ_REL) != (int32_t)idx) {
        zvp_logf("[pbf] e49750(a=%u,rot=%u,auto=%u,feas=%u,tmp=%u,ori=%u) -> idx=%d deg=%d",
                 (unsigned)a, (unsigned)rot_deg, (unsigned)auto_rot,
                 (unsigned)feasible, (unsigned)temp_rot, (unsigned)disp_orient,
                 idx, (idx >= 0 && idx <= 3) ? idx * 90 : -1);
    }
    return (uint32_t)idx;
}

static void pbf_record_grid_clip(const char *tag, const char *clip_name)
{
    if (!clip_name || !clip_name[0]) return;
    char snap[48];
    size_t n = 0u;
    while (n + 1u < sizeof(snap) && clip_name[n]) {
        unsigned char c = (unsigned char)clip_name[n];
        if (c < 0x20u || c > 0x7Eu) break;
        snap[n++] = (char)c;
    }
    snap[n] = '\0';
    if (n < 4u) return;
    bool changed = false;
    while (__sync_lock_test_and_set(&s_grid_lock, 1)) {}
    if (s_grid_kind != 2u || strcmp(s_grid_clip, snap) != 0) {
        s_grid_kind = 2u;
        snprintf(s_grid_clip, sizeof(s_grid_clip), "%s", snap);
        s_grid_dir = 0u;
        s_grid_file = 0u;
        changed = true;
    }
    __sync_lock_release(&s_grid_lock);
    if (changed) {
        zvp_logf("[pbf] grid %s: %s", tag, snap);
    }
}

__attribute__((noinline, used))
static void zvp_idx_clip_hook(void *self, const char *clip_name)
{
    pbf_record_grid_clip("clip", clip_name);
    zvp_idx_clip_tramp(self, clip_name);
}

__attribute__((noinline, used))
static void zvp_idx_raw_hook(void *self, const char *raw_name)
{
    pbf_record_grid_clip("raw", raw_name);
    zvp_idx_raw_tramp(self, raw_name);
}

__attribute__((noinline, used))
static void zvp_idx_dcf_hook(void *self, uint32_t dir_num, uint32_t file_num)
{
    if (dir_num >= 1u && dir_num <= 999u && file_num >= 1u && file_num <= 9999u) {
        bool changed = false;
        while (__sync_lock_test_and_set(&s_grid_lock, 1)) {}
        if (s_grid_kind != 1u || s_grid_dir != dir_num || s_grid_file != file_num) {
            s_grid_kind = 1u;
            s_grid_dir = dir_num;
            s_grid_file = file_num;
            s_grid_clip[0] = '\0';
            changed = true;
        }
        __sync_lock_release(&s_grid_lock);
        if (changed) {
            zvp_logf("[pbf] grid dcf: %03u-%04u", (unsigned)dir_num, (unsigned)file_num);
        }
    }
    zvp_idx_dcf_tramp(self, dir_num, file_num);
}

static void pbf_install_grid_hooks(void)
{
    if (s_grid_hooks_installed) return;
    uintptr_t v2_base = zvp_hal_find_module_base("viewUnified2.so");
    if (!v2_base) {
        return;
    }
    uintptr_t clip_addr = v2_base + 0x008BE3E4u;
    uintptr_t dcf_addr  = v2_base + 0x008BE6E8u;
    uintptr_t raw_addr  = v2_base + 0x008BE490u;
    uint8_t p1[16], p2[16], p3[16];
    if (zvp_hal_read_mem(clip_addr, p1, sizeof(p1)) != 0 ||
        zvp_hal_read_mem(dcf_addr, p2, sizeof(p2)) != 0 ||
        zvp_hal_read_mem(raw_addr, p3, sizeof(p3)) != 0) {
        zvp_logf("[pbf] grid hooks skipped: read preamble failed");
        return;
    }
    if (memcmp(p1, k_idx_clip_orig, sizeof(k_idx_clip_orig)) != 0 ||
        memcmp(p2, k_idx_dcf_orig, sizeof(k_idx_dcf_orig)) != 0 ||
        memcmp(p3, k_idx_raw_orig, sizeof(k_idx_raw_orig)) != 0) {
        zvp_logf("[pbf] grid hooks skipped: preamble mismatch");
        return;
    }
    uint32_t r1 = (uint32_t)(clip_addr + 12u) | 1u;
    uint32_t r2 = (uint32_t)(dcf_addr + 12u) | 1u;
    uint32_t r3 = (uint32_t)(raw_addr + 14u) | 1u;
    if (zvp_hal_write_mem((uintptr_t)&zvp_idx_clip_resume, &r1, sizeof(r1)) != 0 ||
        zvp_hal_write_mem((uintptr_t)&zvp_idx_dcf_resume, &r2, sizeof(r2)) != 0 ||
        zvp_hal_write_mem((uintptr_t)&zvp_idx_raw_resume, &r3, sizeof(r3)) != 0) {
        zvp_logf("[pbf] grid hooks skipped: resume write failed");
        return;
    }
    uint8_t b1[12], b2[12], b3[14];
    pbf_encode_thumb_abs_branch(b1, (uint32_t)(uintptr_t)&zvp_idx_clip_hook);
    pbf_encode_thumb_abs_branch(b2, (uint32_t)(uintptr_t)&zvp_idx_dcf_hook);
    pbf_encode_thumb_abs_branch(b3, (uint32_t)(uintptr_t)&zvp_idx_raw_hook);
    b3[12] = 0x00u; b3[13] = 0xBFu; /* trailing 2B nop to match 14B boundary */
    if (zvp_hal_write_mem(clip_addr, b1, sizeof(b1)) != 0) {
        zvp_logf("[pbf] grid clip hook write failed");
        return;
    }
    if (zvp_hal_write_mem(dcf_addr, b2, sizeof(b2)) != 0) {
        (void)zvp_hal_write_mem(clip_addr, k_idx_clip_orig, 12u);
        zvp_logf("[pbf] grid dcf hook write failed");
        return;
    }
    if (zvp_hal_write_mem(raw_addr, b3, sizeof(b3)) != 0) {
        (void)zvp_hal_write_mem(clip_addr, k_idx_clip_orig, 12u);
        (void)zvp_hal_write_mem(dcf_addr, k_idx_dcf_orig, 12u);
        zvp_logf("[pbf] grid raw hook write failed");
        return;
    }
    __sync_synchronize();
    s_idx_clip_addr = (uint32_t)clip_addr;
    s_idx_dcf_addr  = (uint32_t)dcf_addr;
    s_idx_raw_addr  = (uint32_t)raw_addr;
    s_grid_hooks_installed = true;
    zvp_logf("[pbf] grid footer hooks installed: v2=0x%x clip=0x%x dcf=0x%x raw=0x%x",
             (unsigned)v2_base, (unsigned)clip_addr, (unsigned)dcf_addr, (unsigned)raw_addr);
}

int zvp_pb_focus_install_hook(void)
{
    pbf_install_grid_hooks();
    if (s_hook_installed) {
        return 0;
    }
    uintptr_t lib_base = zvp_hal_find_module_base("libObj.so");
    if (!lib_base) {
        zvp_logf("[pbf] e49750 hook skipped: libObj.so base missing");
        return -1;
    }
    uintptr_t addr = lib_base + 0x00E49750u;

    uint8_t probe[16];
    if (zvp_hal_read_mem(addr, probe, sizeof(probe)) != 0) {
        zvp_logf("[pbf] e49750 hook skipped: read preamble failed");
        return -1;
    }
    /* Fail-Closed：前导码不符绝对不写 */
    if (memcmp(probe, k_e49750_orig, sizeof(k_e49750_orig)) != 0) {
        zvp_logf("[pbf] e49750 hook skipped: preamble mismatch "
                 "(%02x%02x%02x%02x %02x%02x%02x%02x)",
                 probe[0], probe[1], probe[2], probe[3],
                 probe[4], probe[5], probe[6], probe[7]);
        return -1;
    }

    /* 蹦床复原槽：原函数 +12 的入口（Thumb 位置需置 bit0） */
    uint32_t resume = (uint32_t)(addr + 12u) | 1u;
    if (zvp_hal_write_mem((uintptr_t)&zvp_pbf_e49750_resume, &resume, sizeof(resume)) != 0) {
        zvp_logf("[pbf] e49750 hook skipped: resume slot write failed");
        return -1;
    }

    uint8_t branch[12];
    pbf_encode_thumb_abs_branch(branch, (uint32_t)(uintptr_t)&zvp_pbf_hook_e49750);
    if (zvp_hal_write_mem(addr, branch, sizeof(branch)) != 0) {
        zvp_logf("[pbf] e49750 hook skipped: patch write failed");
        return -1;
    }
    __sync_synchronize();
    s_hook_addr = (uint32_t)addr;
    s_hook_installed = true;
    zvp_logf("[pbf] e49750 hook installed: libObj=0x%x fn=0x%x",
             (unsigned)lib_base, (unsigned)addr);
    return 0;
}

void zvp_pb_focus_uninstall_hook(void)
{
    if (s_grid_hooks_installed) {
        s_grid_hooks_installed = false;
        __sync_synchronize();
        if (s_idx_clip_addr) (void)zvp_hal_write_mem((uintptr_t)s_idx_clip_addr, k_idx_clip_orig, 12u);
        if (s_idx_dcf_addr)  (void)zvp_hal_write_mem((uintptr_t)s_idx_dcf_addr, k_idx_dcf_orig, 12u);
        if (s_idx_raw_addr)  (void)zvp_hal_write_mem((uintptr_t)s_idx_raw_addr, k_idx_raw_orig, 14u);
    }
    if (!s_hook_installed || !s_hook_addr) {
        return;
    }
    s_hook_installed = false;
    __sync_synchronize();
    /* 先摘 Hook 再复原前导码；复原失败也不改 s_hook_installed，避免状态错乱 */
    if (zvp_hal_write_mem((uintptr_t)s_hook_addr, k_e49750_orig, 12u) != 0) {
        zvp_logf("[pbf] e49750 hook restore failed");
    } else {
        zvp_logf("[pbf] e49750 hook removed");
    }
    s_hook_addr = 0u;
}

/* 每帧检查相机算出的档位是否变化；变化时刷新 disp_deg 并请求重绘。 */
static bool pbf_refresh_hook_deg(void)
{
    int32_t deg = __atomic_load_n(&s_hook_deg, __ATOMIC_ACQUIRE);
    if (deg < 0) {
        return false;   /* Hook 尚未捕获，维持 EXIF 推导 */
    }
    if (deg == s_disp_override) {
        return false;
    }
    s_disp_override = deg;
    return pbf_refresh_disp_deg();
}

/* 单图预览可见性轮询。放大 / 原生菜单 / 网格视图期间为 false。 */
static bool pbf_refresh_preview_visible(uint64_t now_ms)
{
    if (s_last_preview_check_ms != 0u && now_ms >= s_last_preview_check_ms &&
        (now_ms - s_last_preview_check_ms) < ZVP_PB_FOCUS_STATE_POLL_MS) {
        return false;
    }
    s_last_preview_check_ms = now_ms;
    bool vis = zvp_menu_touch_is_single_pb_preview();
    if (vis) {
        s_preview_seen = true;
    } else if (!s_preview_seen) {
        /* 从未识别成功过：不阻断显示（Fail-Open 兜底） */
        vis = true;
    }
    if (vis == s_preview_visible) {
        return false;
    }
    s_preview_visible = vis;
    if (s_preview_logs < 16u) {
        s_preview_logs++;
        zvp_logf("[pbf] single-pb preview %s", vis ? "enter" : "leave");
    }
    return true;
}

bool zvp_pb_focus_tick(uint64_t now_ms)
{
    bool changed = false;

    /* 关闭时不轮询、不读卡：note_open() 也已短路，此处再兜一层，
     * 保证「关闭状态下零 SD 访问」不依赖调用顺序。 */
    if (!s_enabled) {
        return false;
    }

    if (s_last_pb_check_ms == 0u || now_ms < s_last_pb_check_ms ||
        (now_ms - s_last_pb_check_ms) >= ZVP_PB_FOCUS_STATE_POLL_MS) {
        s_last_pb_check_ms = now_ms;
        bool pb = pbf_playback_open();
        __atomic_store_n(&s_pb_open_atomic, pb ? 1 : 0, __ATOMIC_RELEASE);
        if (pb != s_pb_open) {
            s_pb_open = pb;
            if (!pb) {
                pbf_clear_state();
                pbf_clear_pending_and_locked_cur();
                s_preview_visible = false;
                s_last_preview_check_ms = 0u;
                s_last_parse_ms = 0u;
                /* 退出回放时重置跳变基线：下次进入回放必定打一条当前档位 */
                s_last_logged_idx = -1;
                changed = true;
            } else {
                s_pb_enter_ms = now_ms;
                s_no_path_logged = false;
                s_open_logs = 0u;
                s_last_parse_ms = 0u;
                s_preview_logs = 0u;
                pbf_install_grid_hooks();
                zvp_logf("[pbf] playback open");
            }
        }
    }
    if (!s_pb_open) {
        return changed;
    }

    /* 单图预览可见性：离开时只隐藏，缓存保留；回来时立即恢复。 */
    if (pbf_refresh_preview_visible(now_ms)) {
        changed = true;
    }
    /* 相机侧实时显示角（0xe49750 内联 Hook 捕获）。 */
    if (pbf_refresh_hook_deg()) {
        changed = true;
    }

    if (s_cur_path[0] == '\0' && !s_no_path_logged && s_pb_enter_ms != 0u &&
        now_ms >= s_pb_enter_ms && (now_ms - s_pb_enter_ms) >= 2000u) {
        s_no_path_logged = true;
        zvp_logf("[pbf] playback open 2s but no jpeg Fsys_Open captured");
    }

    char path[ZVP_PB_FOCUS_PATH_MAX];
    char clear_path[ZVP_PB_FOCUS_PATH_MAX];
    int open_mode = -1;
    bool want_clear = false;
    if (!pbf_take_pending(now_ms, path, sizeof(path), &open_mode,
                          &want_clear, clear_path, sizeof(clear_path))) {
        return changed;
    }
    if (want_clear) {
        if (s_cur_valid || s_cur_path[0] != '\0') {
            pbf_clear_state();
            changed = true;
            zvp_logf("[pbf] clear focus frame (%s)",
                     clear_path[0] ? clear_path : "-");
        }
        return changed;
    }

    /* 第 1 层：已安装 0xe49750 实时显示角 Hook 且当前已有效解析时，同路径直接跳过读卡；
     * 回退路径保留 ZVP_PB_FOCUS_REOPEN_MIN_MS 限流。 */
    if (zvp_pb_focus_should_skip_reopen(s_hook_installed, s_cur_valid, path, s_cur_path,
                                        now_ms, s_last_parse_ms)) {
        return changed;
    }

    /* 第 2 层：读卡前强制实时校验单图预览态与回放状态，严禁在删除弹窗 / 批量删除 /
     * 菜单 / 网格视图期间调用 zvp_hal_read_sd_head()。 */
    if (!pbf_playback_open()) {
        pbf_clear_state();
        pbf_clear_media_path();
        pbf_clear_pending_and_locked_cur();
        s_pb_open = false;
        __atomic_store_n(&s_pb_open_atomic, 0, __ATOMIC_RELEASE);
        s_preview_visible = false;
        return true;
    }
    bool live_prev = zvp_menu_touch_is_single_pb_preview();
    if (live_prev) {
        s_preview_seen = true;
    } else if (!s_preview_seen) {
        live_prev = true;
    }
    if (!live_prev) {
        pbf_sync_locked_cur_path(s_cur_path);
        if (s_preview_visible) {
            s_preview_visible = false;
            changed = true;
        }
        return changed;
    }

    snprintf(s_cur_path, sizeof(s_cur_path), "%s", path);
    memset(&s_cur_info, 0, sizeof(s_cur_info));
    s_cur_valid = false;
    s_last_parse_ms = now_ms;

    size_t got = 0u;
    int rrc = zvp_hal_read_sd_head(path, s_head_buf, sizeof(s_head_buf), &got);
    if (rrc == 0 && got > 0u) {
        int prc = zvp_pb_focus_parse_jpeg(s_head_buf, got, &s_cur_info);
        if (prc == 0) {
            s_cur_valid = true;
        } else {
            zvp_logf("[pbf] %s parse rc=%d len=%u", path, prc, (unsigned)got);
        }
    } else {
        zvp_logf("[pbf] %s read rc=%d len=%u", path, rrc, (unsigned)got);
    }

    (void)pbf_refresh_disp_deg();

    if (s_cur_valid) {
        int rx = 0, ry = 0, rw = 0, rh = 0;
        bool has_rect = zvp_pb_focus_screen_rect(&rx, &ry, &rw, &rh);
        zvp_logf("[pbf] %s ok: ref=%dx%d focus=(%d,%d) frame=%dx%d jpeg_orient=%u "
                 "disp_deg=%d preview=%d rect=(%d,%d,%d,%d)",
                 path, (int)s_cur_info.ref_w, (int)s_cur_info.ref_h,
                 (int)s_cur_info.cx, (int)s_cur_info.cy,
                 (int)s_cur_info.fw, (int)s_cur_info.fh,
                 (unsigned)s_cur_info.orientation, s_disp_deg,
                 s_preview_visible ? 1 : 0,
                 has_rect ? rx : -1, has_rect ? ry : -1,
                 has_rect ? rw : -1, has_rect ? rh : -1);
    }

    if (s_open_logs < 8u) {
        s_open_logs++;
        zvp_logf("[pbf] jpg open #%u: %s mode=0x%x",
                 (unsigned)s_open_logs, path, (unsigned)open_mode);
    }
    return true;
}

void zvp_pb_focus_set_display_deg(int deg)
{
    if (deg < 0) {
        s_disp_override = -1;
        return;
    }
    /* 归一到 0/90/180/270，与 map_screen() 的离散档位保持一致 */
    s_disp_override = zvp_pb_focus_orient_to_deg(zvp_pb_focus_deg_to_orient(deg));
}

int zvp_pb_focus_get_display_deg(void)
{
    return s_disp_deg;
}

bool zvp_pb_focus_screen_rect(int *x, int *y, int *w, int *h)
{
    if (!zvp_pb_focus_should_show(s_enabled, s_cur_valid, s_preview_visible)) {
        return false;
    }
    bool rot180 = false;
#if ZVP_PB_FOCUS_ROT180_COMPENSATE
    const zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) {
        rot180 = zvp_input_is_ui_rotated_180(&rt->input);
    }
#endif
    zvp_pb_focus_info_t info = s_cur_info;
    if (s_disp_override >= 0) {
        /* 实时显示角覆盖 EXIF：折回等效 Orientation 后走同一套映射 */
        info.orientation = zvp_pb_focus_deg_to_orient(s_disp_override);
    }
    return zvp_pb_focus_map_screen_ex(&info, ZVP_SCREEN_WIDTH, ZVP_SCREEN_HEIGHT,
                                      rot180, x, y, w, h);
}

bool zvp_pb_focus_is_active(void)
{
    return zvp_pb_focus_should_show(s_enabled, s_cur_valid, s_preview_visible);
}

const char *zvp_pb_focus_current_path(void)
{
    return s_preview_visible ? s_cur_path : "";
}

const char *zvp_pb_focus_current_media_path(void)
{
    static char s_out[ZVP_PB_FOCUS_PATH_MAX];
    while (__sync_lock_test_and_set(&s_pb_media_lock, 1)) {}
    snprintf(s_out, sizeof(s_out), "%s", s_pb_media_path);
    __sync_lock_release(&s_pb_media_lock);
    if (s_out[0]) return s_out;
    return s_preview_visible ? s_cur_path : "";
}

bool zvp_pb_focus_is_single_preview(void)
{
    return s_preview_visible;
}

void zvp_pb_focus_set_internal_open_tid(unsigned long tid)
{
    __atomic_store_n(&s_pb_internal_open_tid, tid, __ATOMIC_RELEASE);
}

int zvp_pb_focus_get_grid_cursor(uint32_t *out_dir, uint32_t *out_file,
                                 char *out_clip, size_t clip_cap)
{
    if (out_dir) *out_dir = 0u;
    if (out_file) *out_file = 0u;
    if (out_clip && clip_cap > 0u) out_clip[0] = '\0';
    int kind = 0;
    while (__sync_lock_test_and_set(&s_grid_lock, 1)) {}
    kind = (int)s_grid_kind;
    if (kind == 1) {
        if (out_dir) *out_dir = s_grid_dir;
        if (out_file) *out_file = s_grid_file;
    } else if (kind == 2 && out_clip && clip_cap > 0u) {
        snprintf(out_clip, clip_cap, "%s", s_grid_clip);
    }
    __sync_lock_release(&s_grid_lock);
    return kind;
}

bool zvp_pb_focus_is_playback_open(void)
{
    return __atomic_load_n(&s_pb_open_atomic, __ATOMIC_ACQUIRE) != 0;
}

void zvp_pb_focus_reset(void)
{
    pbf_clear_state();
    pbf_clear_media_path();
    s_pb_open = false;
    __atomic_store_n(&s_pb_open_atomic, 0, __ATOMIC_RELEASE);
    s_last_pb_check_ms = 0u;
    s_open_logs = 0u;
    s_preview_visible = false;
    s_last_preview_check_ms = 0u;
    s_preview_logs = 0u;
    s_preview_seen = false;
    s_disp_override = -1;
    s_last_parse_ms = 0u;
    /* 每次退出回放都重置跳变基线（见 tick 里 !pb 分支）：
     * 下次进入回放必定打一条当前档位，便于逐次核对，又不会在单次回放内刷屏。 */
    s_last_logged_idx = -1;
    pbf_clear_pending_and_locked_cur();
}

#else /* ZVP_HOST_TEST */

void zvp_pb_focus_set_enabled(bool enabled)
{
    s_enabled = enabled;
}

void zvp_pb_focus_note_open(const char *path)
{
    (void)path;
}

void zvp_pb_focus_note_open_ex(const char *path, int mode)
{
    (void)path;
    (void)mode;
}

void zvp_pb_focus_note_remove(const char *path)
{
    (void)path;
}

bool zvp_pb_focus_tick(uint64_t now_ms)
{
    (void)now_ms;
    return false;
}

int zvp_pb_focus_install_hook(void)
{
    return -1;
}

void zvp_pb_focus_uninstall_hook(void)
{
}

void zvp_pb_focus_set_display_deg(int deg)
{
    (void)deg;
}

int zvp_pb_focus_get_display_deg(void)
{
    return -1;
}

bool zvp_pb_focus_screen_rect(int *x, int *y, int *w, int *h)
{
    (void)x; (void)y; (void)w; (void)h;
    return false;
}

bool zvp_pb_focus_is_active(void)
{
    return false;
}

const char *zvp_pb_focus_current_path(void)
{
    return "";
}

bool zvp_pb_focus_is_single_preview(void)
{
    return false;
}

void zvp_pb_focus_set_internal_open_tid(unsigned long tid)
{
    (void)tid;
}

int zvp_pb_focus_get_grid_cursor(uint32_t *out_dir, uint32_t *out_file,
                                 char *out_clip, size_t clip_cap)
{
    (void)out_dir; (void)out_file;
    if (out_clip && clip_cap > 0u) out_clip[0] = '\0';
    return 0;
}

bool zvp_pb_focus_is_playback_open(void)
{
    return false;
}

void zvp_pb_focus_reset(void)
{
}

#endif /* ZVP_HOST_TEST */
