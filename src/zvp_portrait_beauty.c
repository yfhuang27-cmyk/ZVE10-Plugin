#define _GNU_SOURCE
#include "zvp_portrait_beauty.h"
#include "zvp_double_exp.h"

#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#if defined(__arm__) && !defined(ZVP_HOST_TEST)
__asm__(".symver pthread_create, pthread_create@GLIBC_2.4");
__asm__(".symver pthread_join, pthread_join@GLIBC_2.4");
__asm__(".symver pthread_attr_setstacksize, pthread_attr_setstacksize@GLIBC_2.4");
#endif

#if !defined(ZVP_HOST_TEST)
#include "zvp_beauty_probe.h"
#endif

#define PB_MAX_PREVIEW_READ  (4u * 1024u * 1024u)
#define PB_MAX_FALLBACK_READ (6u * 1024u * 1024u)
#define PB_WORKER_STACK_SZ   (192u * 1024u)
#define PB_DET_MAX_W         160
#define PB_DET_MAX_H         120

/* ============================================================================
 * 1. seqlock 单槽：零阻塞捕获 Fsys_Open 拍后写 / 回放读 DCIM JPG 路径
 * ========================================================================== */
typedef struct pb_note_slot {
    volatile uint32_t seq;
    volatile uint32_t gen;
    char path[ZVP_PB_PATH_MAX];
} pb_note_slot_t;

static pb_note_slot_t s_write_note;
static pb_note_slot_t s_open_note;
static volatile uint32_t s_note_gen = 0u;

static bool pb_is_dcim_jpg(const char *path)
{
    if (!path || path[0] == '\0') return false;
    size_t n = strlen(path);
    if (n < 9u || n >= ZVP_PB_PATH_MAX) return false;
    if (path[1] != ':' || path[2] != '/') return false;
    /* 排除我们自己写的目录，防递归触发拍后自动美化 */
    if (strstr(path, "/ZVP/") != NULL || strstr(path, "\\ZVP\\") != NULL) return false;
    if (strstr(path, "DCIM") == NULL && strstr(path, "dcim") == NULL) return false;
    const char *ext = path + n - 4u;
    if (ext[0] != '.') return false;
    return (tolower((unsigned char)ext[1]) == 'j' &&
            tolower((unsigned char)ext[2]) == 'p' &&
            tolower((unsigned char)ext[3]) == 'g');
}

static void pb_slot_write(pb_note_slot_t *slot, const char *path)
{
    uint32_t s = __atomic_load_n(&slot->seq, __ATOMIC_RELAXED);
    if (s & 1u) return;
    __atomic_store_n(&slot->seq, s + 1u, __ATOMIC_RELEASE);
    size_t i = 0u;
    for (; i + 1u < sizeof(slot->path) && path[i] != '\0'; ++i) {
        slot->path[i] = path[i];
    }
    slot->path[i] = '\0';
    __atomic_store_n(&slot->gen, __atomic_add_fetch(&s_note_gen, 1u, __ATOMIC_RELAXED), __ATOMIC_RELEASE);
    __atomic_store_n(&slot->seq, s + 2u, __ATOMIC_RELEASE);
}

static bool pb_slot_take(pb_note_slot_t *slot, char *out, size_t cap)
{
    if (!out || cap == 0u) return false;
    for (int tries = 0; tries < 4; ++tries) {
        uint32_t s1 = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
        if (s1 == 0u || (s1 & 1u)) continue;
        char tmp[ZVP_PB_PATH_MAX];
        memcpy(tmp, slot->path, sizeof(tmp));
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint32_t s2 = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
        if (s1 == s2 && tmp[0] != '\0') {
            snprintf(out, cap, "%s", tmp);
            __atomic_store_n(&slot->seq, 0u, __ATOMIC_RELEASE);
            return true;
        }
    }
    return false;
}

static bool pb_slot_peek(const pb_note_slot_t *slot, char *out, size_t cap, uint32_t *out_gen)
{
    if (!out || cap == 0u) return false;
    for (int tries = 0; tries < 4; ++tries) {
        uint32_t s1 = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
        if (s1 == 0u || (s1 & 1u)) continue;
        char tmp[ZVP_PB_PATH_MAX];
        memcpy(tmp, slot->path, sizeof(tmp));
        uint32_t g = __atomic_load_n(&slot->gen, __ATOMIC_ACQUIRE);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint32_t s2 = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
        if (s1 == s2 && tmp[0] != '\0') {
            snprintf(out, cap, "%s", tmp);
            if (out_gen) *out_gen = g;
            return true;
        }
    }
    return false;
}

void zvp_pb_note_jpg_write(const char *path, int mode)
{
    if ((mode & 0x02) == 0) return;
    if (!pb_is_dcim_jpg(path)) return;
    pb_slot_write(&s_write_note, path);
}

void zvp_pb_note_jpg_open(const char *path, int mode)
{
    if ((mode & 0x02) != 0) return;
    if (!pb_is_dcim_jpg(path)) return;
    pb_slot_write(&s_open_note, path);
}

/* ============================================================================
 * 2. 参数预设与输出路径（严格防覆盖）
 * ========================================================================== */
static int pb_clampi(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static uint8_t pb_u8(int v)
{
    return (uint8_t)pb_clampi(v, 0, 255);
}

void zvp_pb_default_params(zvp_pb_params_t *p)
{
    if (!p) return;
    p->smooth     = 55u;
    p->whiten     = 28u;
    p->tone       = 10;
    p->deoil      = 35u;
    p->big_eye    = 0u;
    p->thin_face  = 0u;
    p->jpeg_q     = 90u;
    p->auto_after = false;
}

void zvp_pb_apply_preset_params(zvp_pb_params_t *p, int preset_id)
{
    if (!p) return;
    bool keep_auto = p->auto_after;
    if (preset_id == 0) {
        /* 自然清透（仅肤质/肤色，绝不误变形） */
        p->smooth = 48u; p->whiten = 22u; p->tone = 8;
        p->deoil = 30u; p->big_eye = 0u; p->thin_face = 0u;
    } else if (preset_id == 1) {
        /* 精致磨皮（强保边磨皮 + 提亮 + 去油光） */
        p->smooth = 78u; p->whiten = 42u; p->tone = 14;
        p->deoil = 55u; p->big_eye = 18u; p->thin_face = 15u;
    } else {
        /* 网红强力（丝滑奶油肌 + 保留自然微纹理 + 柔白粉嫩 + 适度大眼瘦脸） */
        p->smooth = 86u; p->whiten = 56u; p->tone = 15;
        p->deoil = 75u; p->big_eye = 36u; p->thin_face = 30u;
    }
    p->jpeg_q = 90u;
    p->auto_after = keep_auto;
}

void zvp_pb_sanitize_params(zvp_pb_params_t *p)
{
    if (!p) return;
    if (p->smooth > 100u)    p->smooth = 100u;
    if (p->whiten > 100u)    p->whiten = 100u;
    if (p->tone < -50)       p->tone = -50;
    if (p->tone > 50)        p->tone = 50;
    if (p->deoil > 100u)     p->deoil = 100u;
    if (p->big_eye > 100u)   p->big_eye = 100u;
    if (p->thin_face > 100u) p->thin_face = 100u;
    if (p->jpeg_q < 60u)     p->jpeg_q = 60u;
    if (p->jpeg_q > 96u)     p->jpeg_q = 96u;
}

int zvp_pb_build_output_path(const char *src_path,
                             int (*file_exists)(const char *path),
                             char *out_dir, size_t dir_cap,
                             char *out_path, size_t path_cap,
                             char *out_name, size_t name_cap)
{
    if (!src_path || !out_dir || !out_path || !out_name) return -1;
    bool use_b = (src_path[0] == 'B' || src_path[0] == 'b');
    const char *dir = use_b ? ZVP_PB_DIR_B : ZVP_PB_DIR_A;

    const char *slash = strrchr(src_path, '/');
    const char *base = slash ? (slash + 1) : src_path;
    char stem[64];
    size_t slen = 0u;
    while (base[slen] && base[slen] != '.' && slen + 1u < sizeof(stem)) {
        stem[slen] = base[slen];
        slen++;
    }
    stem[slen] = '\0';
    if (slen == 0u) snprintf(stem, sizeof(stem), "PHOTO");

    snprintf(out_dir, dir_cap, "%s", dir);
    for (int idx = 1; idx <= 99; ++idx) {
        if (idx == 1) {
            snprintf(out_name, name_cap, "%s_BTY.JPG", stem);
        } else {
            snprintf(out_name, name_cap, "%s_BTY%d.JPG", stem, idx);
        }
        snprintf(out_path, path_cap, "%s/%s", dir, out_name);
        if (!file_exists || !file_exists(out_path)) {
            return 0;
        }
    }
    return -2;
}

/* ============================================================================
 * 3. 纯 C 自动人脸框 + 眼部双峰定位（零依赖，主机直接验证）
 * ========================================================================== */
static void rgb_to_ycbcr(uint8_t r, uint8_t g, uint8_t b, int *y, int *cb, int *cr)
{
    /* BT.601 定点 >> 8 */
    *y  = (77 * r + 150 * g + 29 * b + 128) >> 8;
    *cb = 128 + ((-43 * r - 85 * g + 128 * b + 128) >> 8);
    *cr = 128 + ((128 * r - 107 * g - 21 * b + 128) >> 8);
}

static uint8_t skin_weight_ycbcr(int y, int cb, int cr)
{
    if (y < 32 || y > 250 || cb < 75 || cb > 132 || cr < 128 || cr > 180) {
        return 0u;
    }
    /* Cb 核心 [90, 122], 边缘羽化 15/10 */
    int wc = 255;
    if (cb < 90) wc = (cb - 75) * 255 / 15;
    else if (cb > 122) wc = (132 - cb) * 255 / 10;

    /* Cr 核心 [138, 168], 边缘羽化 10/12 */
    int wr = 255;
    if (cr < 138) wr = (cr - 128) * 255 / 10;
    else if (cr > 168) wr = (180 - cr) * 255 / 12;

    /* Y 暗部线性衰减（y < 76 开始柔和收敛，保护金发丝、眉梢与眼窝阴影） */
    int wy = 255;
    if (y < 76) wy = (y - 32) * 255 / 44;
    else if (y > 240) wy = (250 - y) * 255 / 10;

    int m = wc;
    if (wr < m) m = wr;
    if (wy < m) m = wy;
    return (uint8_t)pb_clampi(m, 0, 255);
}

bool zvp_pb_detect_face(const uint8_t *rgb, int w, int h, zvp_pb_face_t *out)
{
    if (!rgb || w < 32 || h < 32 || !out) return false;
    memset(out, 0, sizeof(*out));

    int step = 1;
    while ((w / step) > PB_DET_MAX_W || (h / step) > PB_DET_MAX_H) step++;
    int dw = w / step;
    int dh = h / step;
    if (dw < 16 || dh < 16) return false;

    size_t dn = (size_t)dw * (size_t)dh;
    uint8_t *mask = (uint8_t *)calloc(dn, 1u);
    uint8_t *luma = (uint8_t *)malloc(dn);
    uint8_t *crm  = (uint8_t *)malloc(dn);
    uint8_t *vis  = (uint8_t *)calloc(dn, 1u);
    int *qx = (int *)malloc(dn * sizeof(int));
    int *qy = (int *)malloc(dn * sizeof(int));
    if (!mask || !luma || !crm || !vis || !qx || !qy) {
        free(mask); free(luma); free(crm); free(vis); free(qx); free(qy);
        return false;
    }

    for (int dy = 0; dy < dh; ++dy) {
        int sy = dy * step;
        for (int dx = 0; dx < dw; ++dx) {
            int sx = dx * step;
            const uint8_t *px = rgb + ((size_t)sy * (size_t)w + (size_t)sx) * 3u;
            int y, cb, cr;
            rgb_to_ycbcr(px[0], px[1], px[2], &y, &cb, &cr);
            size_t i = (size_t)dy * (size_t)dw + (size_t)dx;
            luma[i] = (uint8_t)pb_clampi(y, 0, 255);
            crm[i]  = (uint8_t)pb_clampi(cr, 0, 255);
            /* 亮度 >= 78 初步排除偏暗金发与阴影 */
            if (y >= 78 && skin_weight_ycbcr(y, cb, cr) >= 135u) {
                mask[i] = 1u;
            }
        }
    }

    /* 平滑度门控：踢出高纹理发丝（金发/棕发 CbCr 与脸颊接近但梯度大） */
    for (int dy = 1; dy < dh - 1; ++dy) {
        for (int dx = 1; dx < dw - 1; ++dx) {
            size_t i = (size_t)dy * (size_t)dw + (size_t)dx;
            if (!mask[i]) continue;
            int gx = abs((int)luma[i + 1] - (int)luma[i - 1]);
            int gy = abs((int)luma[i + dw] - (int)luma[i - dw]);
            if (gx + gy >= 44) {
                mask[i] = 0u;
            }
        }
    }

    /* 找最大肤色连通域（4 邻域 BFS） */
    int best_area = 0;
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    for (int sy = 0; sy < dh; ++sy) {
        for (int sx = 0; sx < dw; ++sx) {
            size_t si = (size_t)sy * (size_t)dw + (size_t)sx;
            if (!mask[si] || vis[si]) continue;
            int head = 0, tail = 0;
            qx[tail] = sx; qy[tail] = sy; tail++;
            vis[si] = 1u;
            int x0 = sx, x1 = sx, y0 = sy, y1 = sy;
            while (head < tail) {
                int cx = qx[head], cy = qy[head]; head++;
                if (cx < x0) x0 = cx;
                if (cx > x1) x1 = cx;
                if (cy < y0) y0 = cy;
                if (cy > y1) y1 = cy;
                static const int dxs[4] = { -1, 1, 0, 0 };
                static const int dys[4] = { 0, 0, -1, 1 };
                for (int k = 0; k < 4; ++k) {
                    int nx = cx + dxs[k], ny = cy + dys[k];
                    if (nx < 0 || nx >= dw || ny < 0 || ny >= dh) continue;
                    size_t ni = (size_t)ny * (size_t)dw + (size_t)nx;
                    if (mask[ni] && !vis[ni]) {
                        vis[ni] = 1u;
                        qx[tail] = nx; qy[tail] = ny; tail++;
                    }
                }
            }
            int cw = x1 - x0 + 1;
            int ch = y1 - y0 + 1;
            if (cw >= 6 && ch >= 6 && tail > best_area) {
                float ar = (float)cw / (float)ch;
                /* 严格长宽比排除头发合并导致的大宽框 */
                if (ar >= 0.50f && ar <= 1.30f) {
                    best_area = tail;
                    bx0 = x0; by0 = y0; bx1 = x1; by1 = y1;
                }
            }
        }
    }

    int min_area = (dw * dh) / 140;
    if (best_area < min_area) {
        free(mask); free(luma); free(crm); free(vis); free(qx); free(qy);
        return false;
    }

    int fw = (bx1 - bx0 + 1) * step;
    int fh = (by1 - by0 + 1) * step;
    int fx = bx0 * step;
    int fy = by0 * step;
    out->has_box = true;
    out->x = (uint16_t)pb_clampi(fx, 0, w - 1);
    out->y = (uint16_t)pb_clampi(fy, 0, h - 1);
    out->w = (uint16_t)pb_clampi(fw, 1, w - (int)out->x);
    out->h = (uint16_t)pb_clampi(fh, 1, h - (int)out->y);
    out->source = 2u;

    /* 在脸框上半区左/右半幅分别找眼部暗+高梯度响应峰值 */
    int bw = bx1 - bx0 + 1;
    int bh = by1 - by0 + 1;
    int ey0 = by0 + (bh * 20) / 100;
    int ey1 = by0 + (bh * 54) / 100;
    int lx0 = bx0 + (bw * 12) / 100;
    int lx1 = bx0 + (bw * 48) / 100;
    int rx0 = bx0 + (bw * 52) / 100;
    int rx1 = bx0 + (bw * 88) / 100;

    int l_best = -1, l_ex = -1, l_ey = -1;
    int r_best = -1, r_ex = -1, r_ey = -1;
    for (int y = ey0; y <= ey1; ++y) {
        if (y <= 0 || y >= dh - 1) continue;
        for (int x = lx0; x <= rx1; ++x) {
            if (x <= 0 || x >= dw - 1) continue;
            if (x > lx1 && x < rx0) continue;
            size_t i = (size_t)y * (size_t)dw + (size_t)x;
            int gx = abs((int)luma[i + 1] - (int)luma[i - 1]);
            int gy = abs((int)luma[i + dw] - (int)luma[i - dw]);
            int score = (255 - (int)luma[i]) * 2 + (148 - (int)crm[i]) + gx + gy;
            if (x <= lx1) {
                if (score > l_best) { l_best = score; l_ex = x; l_ey = y; }
            } else {
                if (score > r_best) { r_best = score; r_ex = x; r_ey = y; }
            }
        }
    }

    if (l_ex >= 0 && r_ex >= 0) {
        int dx_e = (r_ex - l_ex) * step;
        int dy_e = abs(r_ey - l_ey) * step;
        int dist = (int)(sqrtf((float)(dx_e * dx_e + dy_e * dy_e)) + 0.5f);
        if (dx_e >= (fw * 22) / 100 && dx_e <= (fw * 78) / 100 && dy_e <= (fh * 18) / 100) {
            out->has_eyes = true;
            out->lex = (uint16_t)pb_clampi(l_ex * step + step / 2, 0, w - 1);
            out->ley = (uint16_t)pb_clampi(l_ey * step + step / 2, 0, h - 1);
            out->rex = (uint16_t)pb_clampi(r_ex * step + step / 2, 0, w - 1);
            out->rey = (uint16_t)pb_clampi(r_ey * step + step / 2, 0, h - 1);
            out->eye_dist = (uint16_t)dist;
        }
    }

    free(mask); free(luma); free(crm); free(vis); free(qx); free(qy);
    return true;
}

/* ============================================================================
 * 4. 快速 O(1) 盒式滤波与半分辨率 Guided Filter（低内存、强保边）
 * ========================================================================== */
static void box_blur_u32(const uint32_t *src, uint32_t *tmp, uint32_t *dst,
                         int w, int h, int r)
{
    if (r <= 0) {
        memcpy(dst, src, (size_t)w * (size_t)h * sizeof(uint32_t));
        return;
    }
    const uint32_t win = (uint32_t)(r * 2 + 1);
    /* 用 64 位定点倒数替代 400 万+ 次 Cortex-A5 软件 __aeabi_uidiv 除法 */
    const uint64_t inv_win = ((1ull << 24) + (uint64_t)(win >> 1)) / (uint64_t)win;
    /* 水平滑窗（主体区间免边界分支） */
    for (int y = 0; y < h; ++y) {
        const uint32_t *sr = src + (size_t)y * (size_t)w;
        uint32_t *tr = tmp + (size_t)y * (size_t)w;
        uint32_t sum = sr[0] * (uint32_t)(r + 1);
        for (int x = 1; x <= r; ++x) {
            sum += sr[(x < w) ? x : (w - 1)];
        }
        if (w > r * 2 + 2) {
            int x = 0;
            for (; x <= r; ++x) {
                tr[x] = (uint32_t)(((uint64_t)sum * inv_win) >> 24);
                sum -= sr[0];
                sum += sr[x + r + 1];
            }
            const int mid_end = w - r - 1;
            for (; x < mid_end; ++x) {
                tr[x] = (uint32_t)(((uint64_t)sum * inv_win) >> 24);
                sum -= sr[x - r];
                sum += sr[x + r + 1];
            }
            const uint32_t last = sr[w - 1];
            for (; x < w; ++x) {
                tr[x] = (uint32_t)(((uint64_t)sum * inv_win) >> 24);
                int out_x = x - r;
                sum -= sr[(out_x > 0) ? out_x : 0];
                sum += last;
            }
        } else {
            for (int x = 0; x < w; ++x) {
                tr[x] = (uint32_t)(((uint64_t)sum * inv_win) >> 24);
                int out_x = x - r;
                int in_x  = x + r + 1;
                sum -= sr[(out_x > 0) ? out_x : 0];
                sum += sr[(in_x < w) ? in_x : (w - 1)];
            }
        }
    }
    /* 垂直滑窗：按行外层顺序遍历 + 行累加缓冲 col_sum，消除 3840B 步长 L1 Cache 抖动 */
    uint32_t *col_sum = (uint32_t *)malloc((size_t)w * sizeof(uint32_t));
    if (col_sum) {
        const uint32_t *top = tmp;
        for (int x = 0; x < w; ++x) {
            col_sum[x] = top[x] * (uint32_t)(r + 1);
        }
        for (int y = 1; y <= r; ++y) {
            const uint32_t *row = tmp + (size_t)((y < h) ? y : (h - 1)) * (size_t)w;
            for (int x = 0; x < w; ++x) col_sum[x] += row[x];
        }
        for (int y = 0; y < h; ++y) {
            uint32_t *dr = dst + (size_t)y * (size_t)w;
            for (int x = 0; x < w; ++x) {
                dr[x] = (uint32_t)(((uint64_t)col_sum[x] * inv_win) >> 24);
            }
            int out_y = y - r;
            int in_y  = y + r + 1;
            const uint32_t *orow = tmp + (size_t)((out_y > 0) ? out_y : 0) * (size_t)w;
            const uint32_t *irow = tmp + (size_t)((in_y < h) ? in_y : (h - 1)) * (size_t)w;
            for (int x = 0; x < w; ++x) {
                col_sum[x] = col_sum[x] - orow[x] + irow[x];
            }
        }
        free(col_sum);
    } else {
        for (int x = 0; x < w; ++x) {
            uint32_t sum = tmp[x] * (uint32_t)(r + 1);
            for (int y = 1; y <= r; ++y) {
                sum += tmp[(size_t)((y < h) ? y : (h - 1)) * (size_t)w + (size_t)x];
            }
            for (int y = 0; y < h; ++y) {
                dst[(size_t)y * (size_t)w + (size_t)x] = (uint32_t)(((uint64_t)sum * inv_win) >> 24);
                int out_y = y - r;
                int in_y  = y + r + 1;
                sum -= tmp[(size_t)((out_y > 0) ? out_y : 0) * (size_t)w + (size_t)x];
                sum += tmp[(size_t)((in_y < h) ? in_y : (h - 1)) * (size_t)w + (size_t)x];
            }
        }
    }
}

/* 轻量 8-bit 原地盒式滤波（tmp 仅需 uint16_t，32 位定点倒数，顺序行访问极速 Cache 友好） */
static void box_blur_u8_inplace(uint8_t *buf, uint16_t *tmp, int w, int h, int r)
{
    if (r <= 0) return;
    const uint32_t win = (uint32_t)(r * 2 + 1);
    const uint32_t inv_win = (uint32_t)(((1u << 16) + (win >> 1)) / win);
    /* 水平滑窗：buf -> tmp */
    for (int y = 0; y < h; ++y) {
        const uint8_t *sr = buf + (size_t)y * (size_t)w;
        uint16_t *tr = tmp + (size_t)y * (size_t)w;
        uint32_t sum = (uint32_t)sr[0] * (uint32_t)(r + 1);
        for (int x = 1; x <= r; ++x) sum += sr[(x < w) ? x : (w - 1)];
        if (w > r * 2 + 2) {
            int x = 0;
            const uint32_t first = sr[0];
            for (; x <= r; ++x) {
                tr[x] = (uint16_t)((sum * inv_win) >> 16);
                sum = sum - first + sr[x + r + 1];
            }
            const int mid_end = w - r - 1;
            for (; x < mid_end; ++x) {
                tr[x] = (uint16_t)((sum * inv_win) >> 16);
                sum = sum - sr[x - r] + sr[x + r + 1];
            }
            const uint32_t last = sr[w - 1];
            for (; x < w; ++x) {
                tr[x] = (uint16_t)((sum * inv_win) >> 16);
                int out_x = x - r;
                sum = sum - sr[(out_x > 0) ? out_x : 0] + last;
            }
        } else {
            for (int x = 0; x < w; ++x) {
                tr[x] = (uint16_t)((sum * inv_win) >> 16);
                int out_x = x - r;
                int in_x  = x + r + 1;
                sum = sum - sr[(out_x > 0) ? out_x : 0] + sr[(in_x < w) ? in_x : (w - 1)];
            }
        }
    }
    /* 垂直滑窗：tmp -> buf（顺序行访问 + col_sum） */
    uint32_t *col_sum = (uint32_t *)malloc((size_t)w * sizeof(uint32_t));
    if (col_sum) {
        const uint16_t *top = tmp;
        for (int x = 0; x < w; ++x) col_sum[x] = (uint32_t)top[x] * (uint32_t)(r + 1);
        for (int y = 1; y <= r; ++y) {
            const uint16_t *row = tmp + (size_t)((y < h) ? y : (h - 1)) * (size_t)w;
            for (int x = 0; x < w; ++x) col_sum[x] += row[x];
        }
        for (int y = 0; y < h; ++y) {
            uint8_t *dr = buf + (size_t)y * (size_t)w;
            for (int x = 0; x < w; ++x) {
                uint32_t v = (col_sum[x] * inv_win) >> 16;
                dr[x] = (uint8_t)((v > 255u) ? 255u : v);
            }
            int out_y = y - r;
            int in_y  = y + r + 1;
            const uint16_t *orow = tmp + (size_t)((out_y > 0) ? out_y : 0) * (size_t)w;
            const uint16_t *irow = tmp + (size_t)((in_y < h) ? in_y : (h - 1)) * (size_t)w;
            for (int x = 0; x < w; ++x) col_sum[x] = col_sum[x] - orow[x] + irow[x];
        }
        free(col_sum);
    } else {
        for (int x = 0; x < w; ++x) {
            uint32_t sum = (uint32_t)tmp[x] * (uint32_t)(r + 1);
            for (int y = 1; y <= r; ++y) sum += tmp[(size_t)((y < h) ? y : (h - 1)) * (size_t)w + (size_t)x];
            for (int y = 0; y < h; ++y) {
                uint32_t v = (sum * inv_win) >> 16;
                buf[(size_t)y * (size_t)w + (size_t)x] = (uint8_t)((v > 255u) ? 255u : v);
                int out_y = y - r;
                int in_y  = y + r + 1;
                sum = sum - tmp[(size_t)((out_y > 0) ? out_y : 0) * (size_t)w + (size_t)x]
                          + tmp[(size_t)((in_y < h) ? in_y : (h - 1)) * (size_t)w + (size_t)x];
            }
        }
    }
}

typedef struct pb_guided_init_job {
    const uint8_t *rgb;
    int w, h, hw, hh, y0, y1;
    uint8_t *yi, *cbm, *crm;
    uint32_t *yi2;
} pb_guided_init_job_t;

static void *pb_guided_init_worker(void *arg)
{
    pb_guided_init_job_t *j = (pb_guided_init_job_t *)arg;
    const int w = j->w, h = j->h, hw = j->hw;
    for (int y = j->y0; y < j->y1; ++y) {
        int sy = y * 2;
        if (sy >= h) sy = h - 1;
        const uint8_t *rowp = j->rgb + (size_t)sy * (size_t)w * 3u;
        size_t base_i = (size_t)y * (size_t)hw;
        for (int x = 0; x < hw; ++x) {
            int sx = x * 2;
            if (sx >= w) sx = w - 1;
            const uint8_t *px = rowp + (size_t)sx * 3u;
            int yv, cbv, crv;
            rgb_to_ycbcr(px[0], px[1], px[2], &yv, &cbv, &crv);
            size_t i = base_i + (size_t)x;
            uint32_t yu = (uint32_t)pb_clampi(yv, 0, 255);
            j->yi[i]  = (uint8_t)yu;
            j->yi2[i] = yu * yu;
            j->cbm[i] = pb_u8(cbv);
            j->crm[i] = pb_u8(crv);
        }
    }
    return NULL;
}

typedef struct pb_blur_job {
    int is_u32;
    uint8_t  *u8_buf;
    uint16_t *u16_tmp;
    const uint32_t *u32_src;
    uint32_t *u32_tmp;
    uint32_t *u32_dst;
    int hw, hh, r;
} pb_blur_job_t;

static void *pb_blur_worker(void *arg)
{
    pb_blur_job_t *j = (pb_blur_job_t *)arg;
    if (j->is_u32) {
        box_blur_u32(j->u32_src, j->u32_tmp, j->u32_dst, j->hw, j->hh, j->r);
    } else {
        box_blur_u8_inplace(j->u8_buf, j->u16_tmp, j->hw, j->hh, j->r);
    }
    return NULL;
}

/* 在半分辨率计算引导滤波系数 (a_q8: 0..256, b: 0..255) 与局部色度均值（4 核按通道并行） */
static int pb_compute_guided_half(const uint8_t *rgb, int w, int h,
                                  int smooth_0_100,
                                  int *out_hw, int *out_hh,
                                  uint16_t **out_a, uint8_t **out_b,
                                  uint8_t **out_cb, uint8_t **out_cr)
{
    int hw = (w + 1) / 2;
    int hh = (h + 1) / 2;
    size_t hn = (size_t)hw * (size_t)hh;

    uint8_t  *yi     = (uint8_t  *)malloc(hn);
    uint32_t *yi2    = (uint32_t *)malloc(hn * sizeof(uint32_t));
    uint32_t *my2    = (uint32_t *)malloc(hn * sizeof(uint32_t));
    uint32_t *tmp_y2 = (uint32_t *)malloc(hn * sizeof(uint32_t));
    uint16_t *tmp_y  = (uint16_t *)malloc(hn * sizeof(uint16_t));
    uint16_t *tmp_cb = (uint16_t *)malloc(hn * sizeof(uint16_t));
    uint16_t *tmp_cr = (uint16_t *)malloc(hn * sizeof(uint16_t));
    uint16_t *aq     = (uint16_t *)malloc(hn * sizeof(uint16_t));
    uint8_t  *bq     = (uint8_t  *)malloc(hn);
    uint8_t  *cbm    = (uint8_t  *)malloc(hn);
    uint8_t  *crm    = (uint8_t  *)malloc(hn);
    if (!yi || !yi2 || !my2 || !tmp_y2 || !tmp_y || !tmp_cb || !tmp_cr ||
        !aq || !bq || !cbm || !crm) {
        free(yi); free(yi2); free(my2); free(tmp_y2);
        free(tmp_y); free(tmp_cb); free(tmp_cr);
        free(aq); free(bq); free(cbm); free(crm);
        return -1;
    }

    const bool use_mt = (w >= 640 && h >= 256);
    if (use_mt) {
        pb_guided_init_job_t ij[4];
        pthread_t tids[3];
        bool spawned[3] = { false, false, false };
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        (void)pthread_attr_setstacksize(&attr, 65536u);
        for (int i = 0; i < 4; ++i) {
            ij[i].rgb = rgb; ij[i].w = w; ij[i].h = h; ij[i].hw = hw; ij[i].hh = hh;
            ij[i].y0 = (i * hh) / 4; ij[i].y1 = ((i + 1) * hh) / 4;
            ij[i].yi = yi; ij[i].yi2 = yi2; ij[i].cbm = cbm; ij[i].crm = crm;
        }
        for (int i = 1; i < 4; ++i) {
            if (pthread_create(&tids[i - 1], &attr, pb_guided_init_worker, &ij[i]) == 0) {
                spawned[i - 1] = true;
            } else {
                pb_guided_init_worker(&ij[i]);
            }
        }
        pthread_attr_destroy(&attr);
        pb_guided_init_worker(&ij[0]);
        for (int i = 1; i < 4; ++i) {
            if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
        }
    } else {
        pb_guided_init_job_t ij = { rgb, w, h, hw, hh, 0, hh, yi, cbm, crm, yi2 };
        pb_guided_init_worker(&ij);
    }

    /* 半径随强度自适应（半分辨率 r=4..8，等效全分辨率 8..16px） */
    int r = 4 + (smooth_0_100 * 4) / 100;

    if (use_mt) {
        /* 4 通道完全独立，4 核每人领 1 个通道，零锁零边界同步！ */
        pb_blur_job_t bj[4];
        memset(bj, 0, sizeof(bj));
        bj[0].is_u32 = 1; bj[0].u32_src = yi2; bj[0].u32_tmp = tmp_y2; bj[0].u32_dst = my2;
        bj[1].is_u32 = 0; bj[1].u8_buf  = yi;  bj[1].u16_tmp = tmp_y;
        bj[2].is_u32 = 0; bj[2].u8_buf  = cbm; bj[2].u16_tmp = tmp_cb;
        bj[3].is_u32 = 0; bj[3].u8_buf  = crm; bj[3].u16_tmp = tmp_cr;
        for (int i = 0; i < 4; ++i) { bj[i].hw = hw; bj[i].hh = hh; bj[i].r = r; }

        pthread_t tids[3];
        bool spawned[3] = { false, false, false };
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        (void)pthread_attr_setstacksize(&attr, 65536u);
        for (int i = 1; i < 4; ++i) {
            if (pthread_create(&tids[i - 1], &attr, pb_blur_worker, &bj[i]) == 0) {
                spawned[i - 1] = true;
            } else {
                pb_blur_worker(&bj[i]);
            }
        }
        pthread_attr_destroy(&attr);
        pb_blur_worker(&bj[0]);
        for (int i = 1; i < 4; ++i) {
            if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
        }
    } else {
        box_blur_u32(yi2, tmp_y2, my2, hw, hh, r);
        box_blur_u8_inplace(yi, tmp_y, hw, hh, r);
        box_blur_u8_inplace(cbm, tmp_cb, hw, hh, r);
        box_blur_u8_inplace(crm, tmp_cr, hw, hh, r);
    }

    /* eps = (strength * 0.40)^2：100 时 eps=1600，足够磨平斑点且强力保护眼眉/唇线 */
    int s_eps = (smooth_0_100 * 40) / 100;
    uint32_t eps = (uint32_t)(s_eps * s_eps + 16);

    for (size_t i = 0; i < hn; ++i) {
        uint32_t m = yi[i];
        uint32_t m2 = my2[i];
        uint32_t mm = m * m;
        uint32_t var = (m2 > mm) ? (m2 - mm) : 0u;
        uint32_t a256 = (var * 256u) / (var + eps);
        if (a256 > 256u) a256 = 256u;
        int b = (int)(((256u - a256) * m + 128u) >> 8);
        aq[i] = (uint16_t)a256;
        bq[i] = pb_u8(b);
    }

    free(yi); free(yi2); free(my2); free(tmp_y2);
    free(tmp_y); free(tmp_cb); free(tmp_cr);
    *out_hw = hw;
    *out_hh = hh;
    *out_a  = aq;
    *out_b  = bq;
    *out_cb = cbm;
    *out_cr = crm;
    return 0;
}

/* ============================================================================
 * 5. 局部 ROI 双线性变形：大眼 + 瘦脸（零整图复制，极省内存）
 * ========================================================================== */
static void sample_bilinear(const uint8_t *src, int sw, int sh,
                            float fx, float fy, uint8_t out[3])
{
    if (fx < 0.0f) fx = 0.0f;
    if (fy < 0.0f) fy = 0.0f;
    if (fx > (float)(sw - 1)) fx = (float)(sw - 1);
    if (fy > (float)(sh - 1)) fy = (float)(sh - 1);
    int x0 = (int)fx, y0 = (int)fy;
    int x1 = (x0 + 1 < sw) ? (x0 + 1) : x0;
    int y1 = (y0 + 1 < sh) ? (y0 + 1) : y0;
    float dx = fx - (float)x0;
    float dy = fy - (float)y0;
    float w00 = (1.0f - dx) * (1.0f - dy);
    float w10 = dx * (1.0f - dy);
    float w01 = (1.0f - dx) * dy;
    float w11 = dx * dy;
    const uint8_t *p00 = src + ((size_t)y0 * (size_t)sw + (size_t)x0) * 3u;
    const uint8_t *p10 = src + ((size_t)y0 * (size_t)sw + (size_t)x1) * 3u;
    const uint8_t *p01 = src + ((size_t)y1 * (size_t)sw + (size_t)x0) * 3u;
    const uint8_t *p11 = src + ((size_t)y1 * (size_t)sw + (size_t)x1) * 3u;
    for (int c = 0; c < 3; ++c) {
        float v = p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11 + 0.5f;
        out[c] = pb_u8((int)v);
    }
}

static void warp_big_eye(uint8_t *rgb, int w, int h,
                         int cx, int cy, float radius, float strength)
{
    if (radius < 6.0f || strength <= 0.001f) return;
    int x0 = pb_clampi((int)(cx - radius - 2.0f), 0, w - 1);
    int y0 = pb_clampi((int)(cy - radius - 2.0f), 0, h - 1);
    int x1 = pb_clampi((int)(cx + radius + 2.0f), 0, w - 1);
    int y1 = pb_clampi((int)(cy + radius + 2.0f), 0, h - 1);
    int rw = x1 - x0 + 1;
    int rh = y1 - y0 + 1;
    if (rw < 4 || rh < 4) return;

    uint8_t *roi = (uint8_t *)malloc((size_t)rw * (size_t)rh * 3u);
    if (!roi) return;
    for (int y = 0; y < rh; ++y) {
        memcpy(roi + (size_t)y * (size_t)rw * 3u,
               rgb + ((size_t)(y0 + y) * (size_t)w + (size_t)x0) * 3u,
               (size_t)rw * 3u);
    }

    float r2_max = radius * radius;
    float lcx = (float)(cx - x0);
    float lcy = (float)(cy - y0);
    for (int y = 0; y < rh; ++y) {
        float dy = (float)y - lcy;
        for (int x = 0; x < rw; ++x) {
            float dx = (float)x - lcx;
            float r2 = dx * dx + dy * dy;
            if (r2 >= r2_max) continue;
            float t = 1.0f - r2 / r2_max;
            float scale = 1.0f - strength * t * t;
            float sx = lcx + dx * scale;
            float sy = lcy + dy * scale;
            sample_bilinear(roi, rw, rh, sx, sy,
                            rgb + ((size_t)(y0 + y) * (size_t)w + (size_t)(x0 + x)) * 3u);
        }
    }
    free(roi);
}

static void warp_cheek_pull(uint8_t *rgb, int w, int h,
                            float sx0, float sy0, float dir_x,
                            float radius, float amount)
{
    if (radius < 10.0f || amount <= 0.01f) return;
    int x0 = pb_clampi((int)(sx0 - radius - 2.0f), 0, w - 1);
    int y0 = pb_clampi((int)(sy0 - radius - 2.0f), 0, h - 1);
    int x1 = pb_clampi((int)(sx0 + radius + 2.0f), 0, w - 1);
    int y1 = pb_clampi((int)(sy0 + radius + 2.0f), 0, h - 1);
    int rw = x1 - x0 + 1;
    int rh = y1 - y0 + 1;
    if (rw < 8 || rh < 8) return;

    uint8_t *roi = (uint8_t *)malloc((size_t)rw * (size_t)rh * 3u);
    if (!roi) return;
    for (int y = 0; y < rh; ++y) {
        memcpy(roi + (size_t)y * (size_t)rw * 3u,
               rgb + ((size_t)(y0 + y) * (size_t)w + (size_t)x0) * 3u,
               (size_t)rw * 3u);
    }

    float r2_max = radius * radius;
    float lcx = sx0 - (float)x0;
    float lcy = sy0 - (float)y0;
    for (int y = 0; y < rh; ++y) {
        float dy = (float)y - lcy;
        for (int x = 0; x < rw; ++x) {
            float dx = (float)x - lcx;
            float r2 = dx * dx + dy * dy;
            if (r2 >= r2_max) continue;
            float t = 1.0f - r2 / r2_max;
            /* 向内拉动：目标像素取源方向为外侧（-dir_x） */
            float shift = amount * t * t;
            float src_x = (float)x - dir_x * shift;
            sample_bilinear(roi, rw, rh, src_x, (float)y,
                            rgb + ((size_t)(y0 + y) * (size_t)w + (size_t)(x0 + x)) * 3u);
        }
    }
    free(roi);
}

/* ============================================================================
 * 6. 核心原地人像美颜管线
 * ========================================================================== */
typedef struct pb_color_job {
    uint8_t *rgb;
    int w, h, y0, y1;
    int hw, hh;
    const uint16_t *aq;
    const uint8_t *bq, *cbm, *crm;
    const uint8_t *whiten_lut;
    const uint8_t *g_top_in;   /* y0-1 行只读 G 通道（防跨线程写后读竞争） */
    const uint8_t *g_bot_in;   /* y1 行只读 G 通道（防跨线程写后读竞争） */
    zvp_pb_params_t p;
    int smooth_q8, deoil_q8, whiten_cb, whiten_cr, tone_cb, tone_cr;
    int eye_r2, f_lex, f_ley, f_rex, f_rey;
} pb_color_job_t;

static void *pb_color_worker(void *arg)
{
    pb_color_job_t *j = (pb_color_job_t *)arg;
    const int w = j->w, h = j->h, hw = j->hw, hh = j->hh;
    const zvp_pb_params_t p = j->p;
    uint8_t *g_prev = (uint8_t *)malloc((size_t)w);
    uint8_t *g_curr = (uint8_t *)malloc((size_t)w);
    uint8_t *g_next = (uint8_t *)malloc((size_t)w);
    if (g_prev && g_curr && g_next) {
        if (j->g_top_in) {
            memcpy(g_prev, j->g_top_in, (size_t)w);
        } else {
            int py = (j->y0 > 0) ? (j->y0 - 1) : 0;
            const uint8_t *prp = j->rgb + (size_t)py * (size_t)w * 3u;
            for (int x = 0; x < w; ++x) g_prev[x] = prp[(size_t)x * 3u + 1u];
        }
        const uint8_t *crp = j->rgb + (size_t)j->y0 * (size_t)w * 3u;
        for (int x = 0; x < w; ++x) g_curr[x] = crp[(size_t)x * 3u + 1u];
    }

    for (int y = j->y0; y < j->y1; ++y) {
        if (g_prev && g_curr && g_next) {
            if (y + 1 == j->y1 && j->g_bot_in) {
                memcpy(g_next, j->g_bot_in, (size_t)w);
            } else {
                int ny_row = (y + 1 < h) ? (y + 1) : (h - 1);
                const uint8_t *nrp = j->rgb + (size_t)ny_row * (size_t)w * 3u;
                for (int x = 0; x < w; ++x) g_next[x] = nrp[(size_t)x * 3u + 1u];
            }
        }
        int hy = y >> 1;
        if (hh > 0 && hy >= hh) hy = hh - 1;
        uint8_t *row_rgb = j->rgb + (size_t)y * (size_t)w * 3u;
        for (int x = 0; x < w; ++x) {
            uint8_t *px = row_rgb + (size_t)x * 3u;
            if (px[0] <= px[1] || (int)px[0] - (int)px[2] < 10) continue;
            int yv, cbv, crv;
            rgb_to_ycbcr(px[0], px[1], px[2], &yv, &cbv, &crv);
            uint8_t sw = skin_weight_ycbcr(yv, cbv, crv);
            if (sw == 0u) continue;

            if (g_prev && g_curr && g_next && x > 0 && x + 1 < w) {
                int gx = abs((int)g_curr[x + 1] - (int)g_curr[x - 1]);
                int gy = abs((int)g_next[x] - (int)g_prev[x]);
                int gl = gx + gy;
                if (gl >= 78) {
                    sw = (uint8_t)(sw / 7u);
                } else if (gl > 26) {
                    int keep = 256 - ((gl - 26) * 218) / 52;
                    sw = (uint8_t)(((int)sw * keep) >> 8);
                }
            }
            if (sw == 0u) continue;

            if (j->eye_r2 > 0) {
                int dxl = x - j->f_lex, dyl = y - j->f_ley;
                int dxr = x - j->f_rex, dyr = y - j->f_rey;
                if (dxl * dxl + dyl * dyl < j->eye_r2 || dxr * dxr + dyr * dyr < j->eye_r2) {
                    sw = (uint8_t)(sw >> 3);
                }
            }
            if (sw == 0u) continue;

            int ny = yv, ncb = cbv, ncr = crv;
            if (j->aq) {
                int hx = x >> 1;
                if (hx >= hw) hx = hw - 1;
                size_t hi = (size_t)hy * (size_t)hw + (size_t)hx;
                int qy = (int)(((uint32_t)j->aq[hi] * (uint32_t)pb_clampi(yv, 0, 255) + 128u) >> 8) + (int)j->bq[hi];
                int blend_s = (j->smooth_q8 * (int)sw) >> 8;
                blend_s = (blend_s * 222) >> 8;
                ny = yv + (((qy - yv) * blend_s) >> 8);
                int cb_blend = (blend_s * 170) >> 8;
                ncb = cbv + ((((int)j->cbm[hi] - cbv) * cb_blend) >> 8);
                ncr = crv + ((((int)j->crm[hi] - crv) * cb_blend) >> 8);
            }
            if (p.deoil > 0u && ny > 192) {
                int excess = ny - 192;
                int shine_q8 = pb_clampi((excess * 256) / 56, 0, 256);
                int k = (((shine_q8 * j->deoil_q8) >> 8) * (int)sw) >> 8;
                int target_y = 192 + (excess * 35) / 100;
                ny = ny + (((target_y - ny) * k) >> 8);
                ncr += (k * 3) >> 8;
            }
            if (p.whiten > 0u) {
                int wy = (int)j->whiten_lut[pb_clampi(ny, 0, 255)];
                ny = ny + (((wy - ny) * (int)sw) >> 8);
                ncb += (j->whiten_cb * (int)sw) >> 8;
                ncr -= (j->whiten_cr * (int)sw) >> 8;
            }
            if (p.tone != 0) {
                ncb += (j->tone_cb * (int)sw) >> 8;
                ncr += (j->tone_cr * (int)sw) >> 8;
            }
            ny  = pb_clampi(ny, 0, 255);
            ncb = pb_clampi(ncb, 0, 255) - 128;
            ncr = pb_clampi(ncr, 0, 255) - 128;
            int r = ny + ((359 * ncr + 128) >> 8);
            int g = ny - ((88 * ncb + 183 * ncr + 128) >> 8);
            int b = ny + ((454 * ncb + 128) >> 8);
            px[0] = pb_u8(r);
            px[1] = pb_u8(g);
            px[2] = pb_u8(b);
        }
        if (g_prev && g_curr && g_next) {
            uint8_t *t = g_prev;
            g_prev = g_curr;
            g_curr = g_next;
            g_next = t;
        }
    }
    free(g_prev); free(g_curr); free(g_next);
    return NULL;
}

int zvp_pb_apply_inplace(uint8_t *rgb, int w, int h,
                         const zvp_pb_params_t *params,
                         const zvp_pb_face_t *opt_face,
                         zvp_pb_face_t *out_used_face)
{
    if (!rgb || w < 16 || h < 16 || !params) return -1;
    zvp_pb_params_t p = *params;
    zvp_pb_sanitize_params(&p);

    zvp_pb_face_t face;
    memset(&face, 0, sizeof(face));
    if (opt_face && opt_face->has_box) {
        face = *opt_face;
    } else if (p.big_eye > 0u || p.thin_face > 0u) {
        (void)zvp_pb_detect_face(rgb, w, h, &face);
    }
    if (out_used_face) *out_used_face = face;

    /* 预先复制一份只读行源用于高频梯度羽化抑制，避免眼眉/发丝边界白边与就地读写互相干扰 */
    bool need_color = (p.smooth > 0u || p.whiten > 0u || p.tone != 0 || p.deoil > 0u);
    if (need_color) {
        int hw = 0, hh = 0;
        uint16_t *aq = NULL;
        uint8_t  *bq = NULL, *cbm = NULL, *crm = NULL;
        if (p.smooth > 0u) {
            if (pb_compute_guided_half(rgb, w, h, (int)p.smooth,
                                       &hw, &hh, &aq, &bq, &cbm, &crm) != 0) {
                return -2;
            }
        }

        /* 预计算美白 Gamma LUT */
        uint8_t whiten_lut[256];
        float gamma = 1.0f - 0.32f * ((float)p.whiten / 100.0f);
        for (int i = 0; i < 256; ++i) {
            if (p.whiten == 0u) {
                whiten_lut[i] = (uint8_t)i;
            } else {
                float nv = powf((float)i / 255.0f, gamma) * 255.0f;
                whiten_lut[i] = pb_u8((int)(nv + 0.5f));
            }
        }

        int eye_r2 = 0;
        if (face.has_eyes && face.eye_dist > 12u) {
            int er = ((int)face.eye_dist * 24) / 100;
            eye_r2 = er * er;
        }

        pb_color_job_t base_job;
        memset(&base_job, 0, sizeof(base_job));
        base_job.rgb = rgb; base_job.w = w; base_job.h = h;
        base_job.hw = hw; base_job.hh = hh;
        base_job.aq = aq; base_job.bq = bq; base_job.cbm = cbm; base_job.crm = crm;
        base_job.whiten_lut = whiten_lut;
        base_job.p = p;
        base_job.smooth_q8 = ((int)p.smooth * 256) / 100;
        base_job.deoil_q8  = ((int)p.deoil * 256) / 100;
        base_job.whiten_cb = ((int)p.whiten * 6) / 100;
        base_job.whiten_cr = ((int)p.whiten * 4) / 100;
        base_job.tone_cr   = (p.tone >= 0) ? ((int)p.tone * 22) / 100 : ((int)p.tone * 14) / 100;
        base_job.tone_cb   = (p.tone >= 0) ? -((int)p.tone * 5) / 100 : (-(int)p.tone * 18) / 100;
        base_job.eye_r2    = eye_r2;
        base_job.f_lex     = (int)face.lex; base_job.f_ley = (int)face.ley;
        base_job.f_rex     = (int)face.rex; base_job.f_rey = (int)face.rey;

        if (w >= 640 && h >= 256) {
            /* 大图启用 4 核按行切片并行（仅快照 3 条边界的 6 行 G 通道，零数据竞争） */
            const int nthr = 4;
            pb_color_job_t jobs[4];
            uint8_t *borders[6] = { NULL, NULL, NULL, NULL, NULL, NULL };
            for (int i = 0; i < nthr; ++i) {
                jobs[i] = base_job;
                jobs[i].y0 = (i * h) / nthr;
                jobs[i].y1 = ((i + 1) * h) / nthr;
            }
            for (int i = 1; i < nthr; ++i) {
                int by_top = jobs[i].y0 - 1;
                int by_bot = jobs[i].y0;
                uint8_t *bt = (uint8_t *)malloc((size_t)w);
                uint8_t *bb = (uint8_t *)malloc((size_t)w);
                if (bt && bb) {
                    const uint8_t *rt = rgb + (size_t)by_top * (size_t)w * 3u;
                    const uint8_t *rb = rgb + (size_t)by_bot * (size_t)w * 3u;
                    for (int x = 0; x < w; ++x) {
                        bt[x] = rt[(size_t)x * 3u + 1u];
                        bb[x] = rb[(size_t)x * 3u + 1u];
                    }
                    borders[(i - 1) * 2] = bt;
                    borders[(i - 1) * 2 + 1] = bb;
                    jobs[i - 1].g_bot_in = bb;
                    jobs[i].g_top_in = bt;
                } else {
                    free(bt); free(bb);
                }
            }
            pthread_t tids[3];
            bool spawned[3] = { false, false, false };
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            (void)pthread_attr_setstacksize(&attr, 65536u);
            for (int i = 1; i < nthr; ++i) {
                if (pthread_create(&tids[i - 1], &attr, pb_color_worker, &jobs[i]) == 0) {
                    spawned[i - 1] = true;
                } else {
                    pb_color_worker(&jobs[i]);
                }
            }
            pthread_attr_destroy(&attr);
            pb_color_worker(&jobs[0]);
            for (int i = 1; i < nthr; ++i) {
                if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
            }
            for (int i = 0; i < 6; ++i) free(borders[i]);
        } else {
            base_job.y0 = 0;
            base_job.y1 = h;
            pb_color_worker(&base_job);
        }
        free(aq); free(bq); free(cbm); free(crm);
    }

    /* 2) 大眼（需双眼坐标） */
    if (p.big_eye > 0u && face.has_eyes && face.eye_dist > 14u) {
        float radius = (float)face.eye_dist * 0.28f;
        if (radius > 180.0f) radius = 180.0f;
        float strength = 0.36f * ((float)p.big_eye / 100.0f);
        warp_big_eye(rgb, w, h, (int)face.lex, (int)face.ley, radius, strength);
        warp_big_eye(rgb, w, h, (int)face.rex, (int)face.rey, radius, strength);
    }

    /* 3) 瘦脸：优先基于双眼中心与眼距定位左右脸颊（防侧脸/头发误拉扯） */
    if (p.thin_face > 0u && face.has_eyes && face.eye_dist >= 24u) {
        float ed = (float)face.eye_dist;
        float emx = ((float)face.lex + (float)face.rex) * 0.5f;
        float emy = ((float)face.ley + (float)face.rey) * 0.5f;
        float radius = ed * 0.52f;
        if (radius > 200.0f) radius = 200.0f;
        float amount = ed * 0.22f * ((float)p.thin_face / 100.0f);
        /* 左脸颊向右(+1)内收，右脸颊向左(-1)内收 */
        warp_cheek_pull(rgb, w, h, emx - ed * 0.68f, emy + ed * 0.62f,  1.0f, radius, amount);
        warp_cheek_pull(rgb, w, h, emx + ed * 0.68f, emy + ed * 0.62f, -1.0f, radius, amount);
    }

    return 0;
}

/* ============================================================================
 * 6b. UYVY 4:2:2 packed 原地人像美颜管线（零 RGB 转换，直连 BIONZ X 硬解/硬编）
 * ========================================================================== */
typedef struct pb_guided_init_uyvy_job {
    const uint8_t *uyvy;
    int w, h, hw, hh;
    int y0, y1;
    uint8_t *yi, *cbm, *crm;
    uint32_t *yi2;
} pb_guided_init_uyvy_job_t;

static void *pb_guided_init_uyvy_worker(void *arg)
{
    pb_guided_init_uyvy_job_t *j = (pb_guided_init_uyvy_job_t *)arg;
    const int w = j->w, h = j->h, hw = j->hw;
    const size_t stride = (size_t)w * 2u;
    for (int y = j->y0; y < j->y1; ++y) {
        int sy = y * 2;
        if (sy >= h) sy = h - 1;
        const uint8_t *rowp = j->uyvy + (size_t)sy * stride;
        size_t base_i = (size_t)y * (size_t)hw;
        for (int x = 0; x < hw; ++x) {
            int sx = x * 2;
            if (sx + 1 >= w) sx = w - 2;
            const uint8_t *px = rowp + (size_t)sx * 2u; /* [Cb, Y0, Cr, Y1] */
            uint32_t yu = px[1];
            size_t i = base_i + (size_t)x;
            j->yi[i]  = (uint8_t)yu;
            j->yi2[i] = yu * yu;
            j->cbm[i] = px[0];
            j->crm[i] = px[2];
        }
    }
    return NULL;
}

static int pb_compute_guided_half_uyvy(const uint8_t *uyvy, int w, int h,
                                       int smooth_0_100,
                                       int *out_hw, int *out_hh,
                                       uint16_t **out_a, uint8_t **out_b,
                                       uint8_t **out_cb, uint8_t **out_cr)
{
    int hw = (w + 1) / 2;
    int hh = (h + 1) / 2;
    size_t hn = (size_t)hw * (size_t)hh;

    uint8_t  *yi     = (uint8_t  *)malloc(hn);
    uint32_t *yi2    = (uint32_t *)malloc(hn * sizeof(uint32_t));
    uint32_t *my2    = (uint32_t *)malloc(hn * sizeof(uint32_t));
    uint32_t *tmp_y2 = (uint32_t *)malloc(hn * sizeof(uint32_t));
    uint16_t *tmp_y  = (uint16_t *)malloc(hn * sizeof(uint16_t));
    uint16_t *tmp_cb = (uint16_t *)malloc(hn * sizeof(uint16_t));
    uint16_t *tmp_cr = (uint16_t *)malloc(hn * sizeof(uint16_t));
    uint16_t *aq     = (uint16_t *)malloc(hn * sizeof(uint16_t));
    uint8_t  *bq     = (uint8_t  *)malloc(hn);
    uint8_t  *cbm    = (uint8_t  *)malloc(hn);
    uint8_t  *crm    = (uint8_t  *)malloc(hn);
    if (!yi || !yi2 || !my2 || !tmp_y2 || !tmp_y || !tmp_cb || !tmp_cr ||
        !aq || !bq || !cbm || !crm) {
        free(yi); free(yi2); free(my2); free(tmp_y2);
        free(tmp_y); free(tmp_cb); free(tmp_cr);
        free(aq); free(bq); free(cbm); free(crm);
        return -1;
    }

    const bool use_mt = (w >= 640 && h >= 256);
    if (use_mt) {
        pb_guided_init_uyvy_job_t ij[4];
        pthread_t tids[3];
        bool spawned[3] = { false, false, false };
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        (void)pthread_attr_setstacksize(&attr, 65536u);
        for (int i = 0; i < 4; ++i) {
            ij[i].uyvy = uyvy; ij[i].w = w; ij[i].h = h; ij[i].hw = hw; ij[i].hh = hh;
            ij[i].y0 = (i * hh) / 4; ij[i].y1 = ((i + 1) * hh) / 4;
            ij[i].yi = yi; ij[i].yi2 = yi2; ij[i].cbm = cbm; ij[i].crm = crm;
        }
        for (int i = 1; i < 4; ++i) {
            if (pthread_create(&tids[i - 1], &attr, pb_guided_init_uyvy_worker, &ij[i]) == 0) {
                spawned[i - 1] = true;
            } else {
                pb_guided_init_uyvy_worker(&ij[i]);
            }
        }
        pthread_attr_destroy(&attr);
        pb_guided_init_uyvy_worker(&ij[0]);
        for (int i = 1; i < 4; ++i) {
            if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
        }
    } else {
        pb_guided_init_uyvy_job_t ij = { uyvy, w, h, hw, hh, 0, hh, yi, cbm, crm, yi2 };
        pb_guided_init_uyvy_worker(&ij);
    }

    int r = 4 + (smooth_0_100 * 4) / 100;
    if (use_mt) {
        pb_blur_job_t bj[4];
        memset(bj, 0, sizeof(bj));
        bj[0].is_u32 = 1; bj[0].u32_src = yi2; bj[0].u32_tmp = tmp_y2; bj[0].u32_dst = my2;
        bj[1].is_u32 = 0; bj[1].u8_buf  = yi;  bj[1].u16_tmp = tmp_y;
        bj[2].is_u32 = 0; bj[2].u8_buf  = cbm; bj[2].u16_tmp = tmp_cb;
        bj[3].is_u32 = 0; bj[3].u8_buf  = crm; bj[3].u16_tmp = tmp_cr;
        for (int i = 0; i < 4; ++i) { bj[i].hw = hw; bj[i].hh = hh; bj[i].r = r; }

        pthread_t tids[3];
        bool spawned[3] = { false, false, false };
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        (void)pthread_attr_setstacksize(&attr, 65536u);
        for (int i = 1; i < 4; ++i) {
            if (pthread_create(&tids[i - 1], &attr, pb_blur_worker, &bj[i]) == 0) {
                spawned[i - 1] = true;
            } else {
                pb_blur_worker(&bj[i]);
            }
        }
        pthread_attr_destroy(&attr);
        pb_blur_worker(&bj[0]);
        for (int i = 1; i < 4; ++i) {
            if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
        }
    } else {
        box_blur_u32(yi2, tmp_y2, my2, hw, hh, r);
        box_blur_u8_inplace(yi, tmp_y, hw, hh, r);
        box_blur_u8_inplace(cbm, tmp_cb, hw, hh, r);
        box_blur_u8_inplace(crm, tmp_cr, hw, hh, r);
    }

    int s_eps = (smooth_0_100 * 40) / 100;
    uint32_t eps = (uint32_t)(s_eps * s_eps + 16);
    for (size_t i = 0; i < hn; ++i) {
        uint32_t m = yi[i];
        uint32_t m2 = my2[i];
        uint32_t mm = m * m;
        uint32_t var = (m2 > mm) ? (m2 - mm) : 0u;
        uint32_t a256 = (var * 256u) / (var + eps);
        if (a256 > 256u) a256 = 256u;
        int b = (int)(((256u - a256) * m + 128u) >> 8);
        aq[i] = (uint16_t)a256;
        bq[i] = pb_u8(b);
    }

    free(yi); free(yi2); free(my2); free(tmp_y2);
    free(tmp_y); free(tmp_cb); free(tmp_cr);
    *out_hw = hw; *out_hh = hh;
    *out_a  = aq; *out_b  = bq;
    *out_cb = cbm; *out_cr = crm;
    return 0;
}

typedef struct pb_color_uyvy_job {
    uint8_t *uyvy;
    int w, h, y0, y1;
    int hw, hh;
    const uint16_t *aq;
    const uint8_t *bq, *cbm, *crm;
    const uint8_t *whiten_lut;
    const uint8_t *y_top_in;
    const uint8_t *y_bot_in;
    zvp_pb_params_t p;
    int smooth_q8, deoil_q8, whiten_cb, whiten_cr, tone_cb, tone_cr;
    int eye_r2, f_lex, f_ley, f_rex, f_rey;
} pb_color_uyvy_job_t;

static inline int pb_apply_one_y_uyvy(int yv, int cbv, int crv, int sw,
                                      size_t hi, const pb_color_uyvy_job_t *j,
                                      int *io_cb_delta, int *io_cr_delta)
{
    int ny = yv;
    if (j->aq) {
        int qy = (int)(((uint32_t)j->aq[hi] * (uint32_t)yv + 128u) >> 8) + (int)j->bq[hi];
        int blend_s = (j->smooth_q8 * sw) >> 8;
        blend_s = (blend_s * 222) >> 8;
        ny = yv + (((qy - yv) * blend_s) >> 8);
        int cb_blend = (blend_s * 170) >> 8;
        *io_cb_delta += (((int)j->cbm[hi] - cbv) * cb_blend) >> 8;
        *io_cr_delta += (((int)j->crm[hi] - crv) * cb_blend) >> 8;
    }
    if (j->p.deoil > 0u && ny > 192) {
        int excess = ny - 192;
        int shine_q8 = pb_clampi((excess * 256) / 56, 0, 256);
        int k = (((shine_q8 * j->deoil_q8) >> 8) * sw) >> 8;
        int target_y = 192 + (excess * 35) / 100;
        ny = ny + (((target_y - ny) * k) >> 8);
        *io_cr_delta += (k * 3) >> 8;
    }
    if (j->p.whiten > 0u) {
        int wy = (int)j->whiten_lut[pb_clampi(ny, 0, 255)];
        ny = ny + (((wy - ny) * sw) >> 8);
        *io_cb_delta += (j->whiten_cb * sw) >> 8;
        *io_cr_delta -= (j->whiten_cr * sw) >> 8;
    }
    if (j->p.tone != 0) {
        *io_cb_delta += (j->tone_cb * sw) >> 8;
        *io_cr_delta += (j->tone_cr * sw) >> 8;
    }
    return pb_clampi(ny, 0, 255);
}

static void *pb_color_uyvy_worker(void *arg)
{
    pb_color_uyvy_job_t *j = (pb_color_uyvy_job_t *)arg;
    const int w = j->w, h = j->h, hw = j->hw, hh = j->hh;
    const size_t stride = (size_t)w * 2u;

    uint8_t *y_prev = (uint8_t *)malloc((size_t)w);
    uint8_t *y_curr = (uint8_t *)malloc((size_t)w);
    uint8_t *y_next = (uint8_t *)malloc((size_t)w);
    if (y_prev && y_curr && y_next) {
        if (j->y_top_in) {
            memcpy(y_prev, j->y_top_in, (size_t)w);
        } else {
            int py = (j->y0 > 0) ? (j->y0 - 1) : 0;
            const uint8_t *prp = j->uyvy + (size_t)py * stride;
            for (int x = 0; x < w; ++x) y_prev[x] = prp[(size_t)x * 2u + 1u];
        }
        const uint8_t *crp = j->uyvy + (size_t)j->y0 * stride;
        for (int x = 0; x < w; ++x) y_curr[x] = crp[(size_t)x * 2u + 1u];
    }

    for (int y = j->y0; y < j->y1; ++y) {
        if (y_prev && y_curr && y_next) {
            if (y + 1 == j->y1 && j->y_bot_in) {
                memcpy(y_next, j->y_bot_in, (size_t)w);
            } else {
                int ny_row = (y + 1 < h) ? (y + 1) : (h - 1);
                const uint8_t *nrp = j->uyvy + (size_t)ny_row * stride;
                for (int x = 0; x < w; ++x) y_next[x] = nrp[(size_t)x * 2u + 1u];
            }
        }
        int hy = y >> 1;
        if (hh > 0 && hy >= hh) hy = hh - 1;
        size_t hbase = (size_t)hy * (size_t)hw;
        uint8_t *rp = j->uyvy + (size_t)y * stride;

        for (int x = 0; x < w; x += 2) {
            int cb = rp[0];
            int cr = rp[2];
            /* 纯色度快拒：90% 以上背景像素 2 条指令直接跳过 */
            if (cb >= 75 && cb <= 132 && cr >= 128 && cr <= 180) {
                int yv0 = rp[1];
                int yv1 = rp[3];
                uint8_t sw0 = skin_weight_ycbcr(yv0, cb, cr);
                uint8_t sw1 = skin_weight_ycbcr(yv1, cb, cr);
                if (sw0 > 0u || sw1 > 0u) {
                    if (y_prev && y_curr && y_next) {
                        if (sw0 > 0u && x > 0) {
                            int gl = abs((int)y_curr[x + 1] - (int)y_curr[x - 1]) +
                                     abs((int)y_next[x] - (int)y_prev[x]);
                            if (gl >= 78) sw0 = (uint8_t)(sw0 / 7u);
                            else if (gl > 26) sw0 = (uint8_t)(((int)sw0 * (256 - ((gl - 26) * 218) / 52)) >> 8);
                        }
                        if (sw1 > 0u && x + 2 < w) {
                            int gl = abs((int)y_curr[x + 2] - (int)y_curr[x]) +
                                     abs((int)y_next[x + 1] - (int)y_prev[x + 1]);
                            if (gl >= 78) sw1 = (uint8_t)(sw1 / 7u);
                            else if (gl > 26) sw1 = (uint8_t)(((int)sw1 * (256 - ((gl - 26) * 218) / 52)) >> 8);
                        }
                    }
                    if (j->eye_r2 > 0) {
                        int dyl = y - j->f_ley, dyr = y - j->f_rey;
                        int dxl0 = x - j->f_lex, dxr0 = x - j->f_rex;
                        if (sw0 > 0u && (dxl0 * dxl0 + dyl * dyl < j->eye_r2 || dxr0 * dxr0 + dyr * dyr < j->eye_r2)) {
                            sw0 = (uint8_t)(sw0 >> 3);
                        }
                        int dxl1 = x + 1 - j->f_lex, dxr1 = x + 1 - j->f_rex;
                        if (sw1 > 0u && (dxl1 * dxl1 + dyl * dyl < j->eye_r2 || dxr1 * dxr1 + dyr * dyr < j->eye_r2)) {
                            sw1 = (uint8_t)(sw1 >> 3);
                        }
                    }
                    int hx = x >> 1;
                    if (hw > 0 && hx >= hw) hx = hw - 1;
                    size_t hi = hbase + (size_t)hx;
                    int dcb = 0, dcr = 0, cnt = 0;
                    if (sw0 > 0u) {
                        rp[1] = (uint8_t)pb_apply_one_y_uyvy(yv0, cb, cr, (int)sw0, hi, j, &dcb, &dcr);
                        cnt++;
                    }
                    if (sw1 > 0u) {
                        rp[3] = (uint8_t)pb_apply_one_y_uyvy(yv1, cb, cr, (int)sw1, hi, j, &dcb, &dcr);
                        cnt++;
                    }
                    if (cnt == 2) {
                        rp[0] = pb_u8(cb + (dcb >> 1));
                        rp[2] = pb_u8(cr + (dcr >> 1));
                    } else if (cnt == 1) {
                        rp[0] = pb_u8(cb + dcb);
                        rp[2] = pb_u8(cr + dcr);
                    }
                }
            }
            rp += 4;
        }
        if (y_prev && y_curr && y_next) {
            uint8_t *t = y_prev; y_prev = y_curr; y_curr = y_next; y_next = t;
        }
    }
    free(y_prev); free(y_curr); free(y_next);
    return NULL;
}

static void uyvy_roi_extract(const uint8_t *uyvy, int w, int x0, int y0, int rw, int rh, uint8_t *ycc)
{
    const size_t stride = (size_t)w * 2u;
    for (int y = 0; y < rh; ++y) {
        const uint8_t *sp = uyvy + (size_t)(y0 + y) * stride + (size_t)x0 * 2u;
        uint8_t *dp = ycc + (size_t)y * (size_t)rw * 3u;
        for (int x = 0; x < rw; x += 2) {
            uint8_t cb = sp[0], y0v = sp[1], cr = sp[2], y1v = sp[3];
            dp[0] = y0v; dp[1] = cb; dp[2] = cr;
            dp[3] = y1v; dp[4] = cb; dp[5] = cr;
            sp += 4; dp += 6;
        }
    }
}

static void uyvy_roi_store(uint8_t *uyvy, int w, int x0, int y0, int rw, int rh, const uint8_t *ycc)
{
    const size_t stride = (size_t)w * 2u;
    for (int y = 0; y < rh; ++y) {
        uint8_t *dp = uyvy + (size_t)(y0 + y) * stride + (size_t)x0 * 2u;
        const uint8_t *sp = ycc + (size_t)y * (size_t)rw * 3u;
        for (int x = 0; x < rw; x += 2) {
            dp[0] = (uint8_t)(((int)sp[1] + (int)sp[4] + 1) >> 1);
            dp[1] = sp[0];
            dp[2] = (uint8_t)(((int)sp[2] + (int)sp[5] + 1) >> 1);
            dp[3] = sp[3];
            sp += 6; dp += 4;
        }
    }
}

static void warp_big_eye_uyvy(uint8_t *uyvy, int w, int h,
                              int cx, int cy, float radius, float strength)
{
    if (radius < 6.0f || strength <= 0.001f) return;
    int x0 = pb_clampi((int)(cx - radius - 2.0f), 0, w - 2) & ~1;
    int y0 = pb_clampi((int)(cy - radius - 2.0f), 0, h - 1);
    int x1 = pb_clampi((int)(cx + radius + 2.0f), 1, w - 1) | 1;
    int y1 = pb_clampi((int)(cy + radius + 2.0f), 0, h - 1);
    int rw = x1 - x0 + 1;
    int rh = y1 - y0 + 1;
    if (rw < 4 || rh < 4) return;

    size_t sz = (size_t)rw * (size_t)rh * 3u;
    uint8_t *src = (uint8_t *)malloc(sz);
    uint8_t *dst = (uint8_t *)malloc(sz);
    if (!src || !dst) { free(src); free(dst); return; }
    uyvy_roi_extract(uyvy, w, x0, y0, rw, rh, src);
    memcpy(dst, src, sz);

    float r2_max = radius * radius;
    float lcx = (float)(cx - x0);
    float lcy = (float)(cy - y0);
    for (int y = 0; y < rh; ++y) {
        float dy = (float)y - lcy;
        for (int x = 0; x < rw; ++x) {
            float dx = (float)x - lcx;
            float r2 = dx * dx + dy * dy;
            if (r2 >= r2_max) continue;
            float t = 1.0f - r2 / r2_max;
            float scale = 1.0f - strength * t * t;
            sample_bilinear(src, rw, rh, lcx + dx * scale, lcy + dy * scale,
                            dst + ((size_t)y * (size_t)rw + (size_t)x) * 3u);
        }
    }
    uyvy_roi_store(uyvy, w, x0, y0, rw, rh, dst);
    free(src); free(dst);
}

static void warp_cheek_pull_uyvy(uint8_t *uyvy, int w, int h,
                                 float sx0, float sy0, float dir_x,
                                 float radius, float amount)
{
    if (radius < 10.0f || amount <= 0.01f) return;
    int x0 = pb_clampi((int)(sx0 - radius - 2.0f), 0, w - 2) & ~1;
    int y0 = pb_clampi((int)(sy0 - radius - 2.0f), 0, h - 1);
    int x1 = pb_clampi((int)(sx0 + radius + 2.0f), 1, w - 1) | 1;
    int y1 = pb_clampi((int)(sy0 + radius + 2.0f), 0, h - 1);
    int rw = x1 - x0 + 1;
    int rh = y1 - y0 + 1;
    if (rw < 8 || rh < 8) return;

    size_t sz = (size_t)rw * (size_t)rh * 3u;
    uint8_t *src = (uint8_t *)malloc(sz);
    uint8_t *dst = (uint8_t *)malloc(sz);
    if (!src || !dst) { free(src); free(dst); return; }
    uyvy_roi_extract(uyvy, w, x0, y0, rw, rh, src);
    memcpy(dst, src, sz);

    float r2_max = radius * radius;
    float lcx = sx0 - (float)x0;
    float lcy = sy0 - (float)y0;
    for (int y = 0; y < rh; ++y) {
        float dy = (float)y - lcy;
        for (int x = 0; x < rw; ++x) {
            float dx = (float)x - lcx;
            float r2 = dx * dx + dy * dy;
            if (r2 >= r2_max) continue;
            float t = 1.0f - r2 / r2_max;
            float shift = amount * t * t;
            sample_bilinear(src, rw, rh, (float)x - dir_x * shift, (float)y,
                            dst + ((size_t)y * (size_t)rw + (size_t)x) * 3u);
        }
    }
    uyvy_roi_store(uyvy, w, x0, y0, rw, rh, dst);
    free(src); free(dst);
}

int zvp_pb_apply_inplace_uyvy(uint8_t *uyvy, int w, int h,
                              const zvp_pb_params_t *params,
                              const zvp_pb_face_t *opt_face,
                              zvp_pb_face_t *out_used_face)
{
    if (!uyvy || w < 16 || (w & 1) != 0 || h < 16 || !params) return -1;
    zvp_pb_params_t p = *params;
    zvp_pb_sanitize_params(&p);

    zvp_pb_face_t face;
    memset(&face, 0, sizeof(face));
    if (opt_face && opt_face->has_box) {
        face = *opt_face;
    } else if ((p.big_eye > 0u || p.thin_face > 0u) && w == 1920 && h == 1080) {
        uint8_t *thumb = (uint8_t *)malloc(480u * 270u * 3u);
        if (thumb) {
            zvp_pb_uyvy_1080_to_480x270(uyvy, thumb);
            if (zvp_pb_detect_face(thumb, 480, 270, &face)) {
                face.x = (uint16_t)(face.x * 4u); face.y = (uint16_t)(face.y * 4u);
                face.w = (uint16_t)(face.w * 4u); face.h = (uint16_t)(face.h * 4u);
                face.lex = (uint16_t)(face.lex * 4u); face.ley = (uint16_t)(face.ley * 4u);
                face.rex = (uint16_t)(face.rex * 4u); face.rey = (uint16_t)(face.rey * 4u);
                face.eye_dist = (uint16_t)(face.eye_dist * 4u);
            }
            free(thumb);
        }
    }
    if (out_used_face) *out_used_face = face;

    bool need_color = (p.smooth > 0u || p.whiten > 0u || p.tone != 0 || p.deoil > 0u);
    if (need_color) {
        int hw = 0, hh = 0;
        uint16_t *aq = NULL;
        uint8_t  *bq = NULL, *cbm = NULL, *crm = NULL;
        if (p.smooth > 0u) {
            if (pb_compute_guided_half_uyvy(uyvy, w, h, (int)p.smooth,
                                            &hw, &hh, &aq, &bq, &cbm, &crm) != 0) {
                return -2;
            }
        }

        uint8_t whiten_lut[256];
        float gamma = 1.0f - 0.32f * ((float)p.whiten / 100.0f);
        for (int i = 0; i < 256; ++i) {
            if (p.whiten == 0u) {
                whiten_lut[i] = (uint8_t)i;
            } else {
                float nv = powf((float)i / 255.0f, gamma) * 255.0f;
                whiten_lut[i] = pb_u8((int)(nv + 0.5f));
            }
        }

        int eye_r2 = 0;
        if (face.has_eyes && face.eye_dist > 12u) {
            int er = ((int)face.eye_dist * 24) / 100;
            eye_r2 = er * er;
        }

        pb_color_uyvy_job_t base_job;
        memset(&base_job, 0, sizeof(base_job));
        base_job.uyvy = uyvy; base_job.w = w; base_job.h = h;
        base_job.hw = hw; base_job.hh = hh;
        base_job.aq = aq; base_job.bq = bq; base_job.cbm = cbm; base_job.crm = crm;
        base_job.whiten_lut = whiten_lut;
        base_job.p = p;
        base_job.smooth_q8 = ((int)p.smooth * 256) / 100;
        base_job.deoil_q8  = ((int)p.deoil * 256) / 100;
        base_job.whiten_cb = ((int)p.whiten * 6) / 100;
        base_job.whiten_cr = ((int)p.whiten * 4) / 100;
        base_job.tone_cr   = (p.tone >= 0) ? ((int)p.tone * 22) / 100 : ((int)p.tone * 14) / 100;
        base_job.tone_cb   = (p.tone >= 0) ? -((int)p.tone * 5) / 100 : (-(int)p.tone * 18) / 100;
        base_job.eye_r2    = eye_r2;
        base_job.f_lex     = (int)face.lex; base_job.f_ley = (int)face.ley;
        base_job.f_rex     = (int)face.rex; base_job.f_rey = (int)face.rey;

        if (w >= 640 && h >= 256) {
            const int nthr = 4;
            const size_t stride = (size_t)w * 2u;
            pb_color_uyvy_job_t jobs[4];
            uint8_t *borders[6] = { NULL, NULL, NULL, NULL, NULL, NULL };
            for (int i = 0; i < nthr; ++i) {
                jobs[i] = base_job;
                jobs[i].y0 = (i * h) / nthr;
                jobs[i].y1 = ((i + 1) * h) / nthr;
            }
            for (int i = 1; i < nthr; ++i) {
                int by_top = jobs[i].y0 - 1;
                int by_bot = jobs[i].y0;
                uint8_t *bt = (uint8_t *)malloc((size_t)w);
                uint8_t *bb = (uint8_t *)malloc((size_t)w);
                if (bt && bb) {
                    const uint8_t *rt = uyvy + (size_t)by_top * stride;
                    const uint8_t *rb = uyvy + (size_t)by_bot * stride;
                    for (int x = 0; x < w; ++x) {
                        bt[x] = rt[(size_t)x * 2u + 1u];
                        bb[x] = rb[(size_t)x * 2u + 1u];
                    }
                    borders[(i - 1) * 2] = bt;
                    borders[(i - 1) * 2 + 1] = bb;
                    jobs[i - 1].y_bot_in = bb;
                    jobs[i].y_top_in = bt;
                } else {
                    free(bt); free(bb);
                }
            }
            pthread_t tids[3];
            bool spawned[3] = { false, false, false };
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            (void)pthread_attr_setstacksize(&attr, 65536u);
            for (int i = 1; i < nthr; ++i) {
                if (pthread_create(&tids[i - 1], &attr, pb_color_uyvy_worker, &jobs[i]) == 0) {
                    spawned[i - 1] = true;
                } else {
                    pb_color_uyvy_worker(&jobs[i]);
                }
            }
            pthread_attr_destroy(&attr);
            pb_color_uyvy_worker(&jobs[0]);
            for (int i = 1; i < nthr; ++i) {
                if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
            }
            for (int i = 0; i < 6; ++i) free(borders[i]);
        } else {
            base_job.y0 = 0;
            base_job.y1 = h;
            pb_color_uyvy_worker(&base_job);
        }
        free(aq); free(bq); free(cbm); free(crm);
    }

    if (p.big_eye > 0u && face.has_eyes && face.eye_dist > 14u) {
        float radius = (float)face.eye_dist * 0.28f;
        if (radius > 180.0f) radius = 180.0f;
        float strength = 0.36f * ((float)p.big_eye / 100.0f);
        warp_big_eye_uyvy(uyvy, w, h, (int)face.lex, (int)face.ley, radius, strength);
        warp_big_eye_uyvy(uyvy, w, h, (int)face.rex, (int)face.rey, radius, strength);
    }
    if (p.thin_face > 0u && face.has_eyes && face.eye_dist >= 24u) {
        float ed = (float)face.eye_dist;
        float emx = ((float)face.lex + (float)face.rex) * 0.5f;
        float emy = ((float)face.ley + (float)face.rey) * 0.5f;
        float radius = ed * 0.52f;
        if (radius > 200.0f) radius = 200.0f;
        float amount = ed * 0.22f * ((float)p.thin_face / 100.0f);
        warp_cheek_pull_uyvy(uyvy, w, h, emx - ed * 0.68f, emy + ed * 0.62f,  1.0f, radius, amount);
        warp_cheek_pull_uyvy(uyvy, w, h, emx + ed * 0.68f, emy + ed * 0.62f, -1.0f, radius, amount);
    }
    return 0;
}

/* ============================================================================
 * 7. 异步后台工作线程与 SD 卡读写封装
 * ========================================================================== */
static zvp_pb_ops_t     s_ops;
static zvp_pb_params_t  s_params;
static zvp_pb_status_t  s_status;
static pthread_mutex_t  s_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_t        s_worker_tid;
static bool             s_worker_running = false;
static volatile bool    s_quiescing = false;

static bool             s_auto_pending = false;
static uint64_t         s_auto_seen_ms = 0u;
static char             s_auto_path[ZVP_PB_PATH_MAX];

typedef struct pb_job_args {
    char            src_path[ZVP_PB_PATH_MAX];
    zvp_pb_params_t params;
    zvp_pb_face_t   opt_face;
} pb_job_args_t;

static void pb_log(const char *msg)
{
    if (s_ops.log_msg && msg) s_ops.log_msg(msg);
}

static uint64_t pb_mono_ms(void)
{
#if defined(__arm__) && defined(SYS_clock_gettime)
    /* 兼容 ARM32 glibc 2.34 time64：直接传 32-bit [sec, nsec] 给旧内核 SYS_clock_gettime */
    int32_t ts32[2] = { 0, 0 };
    if (syscall(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC */, ts32) == 0) {
        return (uint64_t)(uint32_t)ts32[0] * 1000u + (uint64_t)((uint32_t)ts32[1] / 1000000u);
    }
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
    }
#endif
    return 0u;
}

bool zvp_pb_face_from_stock(uint16_t frame_w, uint16_t frame_h,
                            int dst_w, int dst_h,
                            uint16_t fx, uint16_t fy, uint16_t fw, uint16_t fh,
                            uint16_t lex, uint16_t ley, uint16_t rex, uint16_t rey,
                            uint8_t is_eye, zvp_pb_face_t *out)
{
    if (!out || frame_w == 0u || frame_h == 0u || dst_w <= 0 || dst_h <= 0 || fw == 0u || fh == 0u) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    float sx = (float)dst_w / (float)frame_w;
    float sy = (float)dst_h / (float)frame_h;
    int x = pb_clampi((int)(fx * sx + 0.5f), 0, dst_w - 1);
    int y = pb_clampi((int)(fy * sy + 0.5f), 0, dst_h - 1);
    int w = pb_clampi((int)(fw * sx + 0.5f), 1, dst_w - x);
    int h = pb_clampi((int)(fh * sy + 0.5f), 1, dst_h - y);
    if (w < 16 || h < 16) return false;
    out->has_box = true;
    out->x = (uint16_t)x; out->y = (uint16_t)y;
    out->w = (uint16_t)w; out->h = (uint16_t)h;
    out->source = 1u; /* 原厂 OBJEFFECT 40B 人脸 */

    if (is_eye && lex != rex) {
        int lx = pb_clampi((int)(lex * sx + 0.5f), 0, dst_w - 1);
        int ly = pb_clampi((int)(ley * sy + 0.5f), 0, dst_h - 1);
        int rx = pb_clampi((int)(rex * sx + 0.5f), 0, dst_w - 1);
        int ry = pb_clampi((int)(rey * sy + 0.5f), 0, dst_h - 1);
        if (lx > rx) {
            int tx = lx, ty = ly;
            lx = rx; ly = ry; rx = tx; ry = ty;
        }
        int dx = rx - lx, dy = ry - ly;
        int dist = (int)(sqrtf((float)(dx * dx + dy * dy)) + 0.5f);
        if (dist >= 10) {
            out->has_eyes = true;
            out->lex = (uint16_t)lx; out->ley = (uint16_t)ly;
            out->rex = (uint16_t)rx; out->rey = (uint16_t)ry;
            out->eye_dist = (uint16_t)dist;
        }
    }
    return true;
}

static bool pb_try_stock_face(int dst_w, int dst_h, zvp_pb_face_t *out)
{
#if !defined(ZVP_HOST_TEST)
    zvp_beauty_probe_snapshot_t bs;
    zvp_beauty_probe_get_snapshot(&bs);
    if (bs.has_thin && bs.thin_raw_count > 0u && bs.frame_w > 0u && bs.frame_h > 0u) {
        const zvp_beauty_face_info_t *f = &bs.faces[0];
        if (f->w > 0u && f->h > 0u && f->is_eye) {
            return zvp_pb_face_from_stock(bs.frame_w, bs.frame_h, dst_w, dst_h,
                                          f->x, f->y, f->w, f->h,
                                          f->lex, f->ley, f->rex, f->rey,
                                          f->is_eye, out);
        }
    }
#else
    (void)dst_w; (void)dst_h; (void)out;
#endif
    return false;
}

static void pb_resolve_src_path(const char *src_path, char *resolved, size_t cap)
{
    resolved[0] = '\0';
    if (src_path && src_path[0]) {
        snprintf(resolved, cap, "%s", src_path);
        return;
    }
    char po[ZVP_PB_PATH_MAX] = { 0 }, pw[ZVP_PB_PATH_MAX] = { 0 };
    uint32_t go = 0u, gw = 0u;
    bool has_o = pb_slot_peek(&s_open_note, po, sizeof(po), &go);
    bool has_w = pb_slot_peek(&s_write_note, pw, sizeof(pw), &gw);
    if (has_w && (!has_o || gw >= go)) {
        snprintf(resolved, cap, "%s", pw);
    } else if (has_o) {
        snprintf(resolved, cap, "%s", po);
    } else if (s_ops.find_latest_jpg && !s_ops.find_latest_jpg(resolved, cap)) {
        resolved[0] = '\0';
    }
}

static bool pb_parse_mpf_from_head(const uint8_t *head, size_t len,
                                   size_t *out_off, size_t *out_len)
{
    if (!head || len < 32u || head[0] != 0xFFu || head[1] != 0xD8u) return false;
    size_t pos = 2u;
    while (pos + 4u < len) {
        if (head[pos] != 0xFFu) break;
        uint8_t mk = head[pos + 1u];
        if (mk == 0xDAu || mk == 0xD9u) break;
        size_t seglen = ((size_t)head[pos + 2u] << 8) | (size_t)head[pos + 3u];
        if (seglen < 2u || pos + 2u + seglen > len) break;
        if (mk == 0xE2u && seglen >= 16u && memcmp(head + pos + 4u, "MPF\0", 4u) == 0) {
            const uint8_t *mp = head + pos + 8u;
            size_t mlen = seglen - 6u;
            if (mlen < 8u) break;
            bool le = (mp[0] == 'I' && mp[1] == 'I');
            uint32_t ifd_off = le
                ? ((uint32_t)mp[4] | ((uint32_t)mp[5] << 8) | ((uint32_t)mp[6] << 16) | ((uint32_t)mp[7] << 24))
                : (((uint32_t)mp[4] << 24) | ((uint32_t)mp[5] << 16) | ((uint32_t)mp[6] << 8) | (uint32_t)mp[7]);
            if ((size_t)ifd_off + 2u > mlen) break;
            uint16_t cnt = le
                ? (uint16_t)((uint16_t)mp[ifd_off] | ((uint16_t)mp[ifd_off + 1u] << 8))
                : (uint16_t)(((uint16_t)mp[ifd_off] << 8) | (uint16_t)mp[ifd_off + 1u]);
            for (uint16_t i = 0u; i < cnt; ++i) {
                size_t eo = (size_t)ifd_off + 2u + (size_t)i * 12u;
                if (eo + 12u > mlen) break;
                uint16_t tag = le
                    ? (uint16_t)((uint16_t)mp[eo] | ((uint16_t)mp[eo + 1u] << 8))
                    : (uint16_t)(((uint16_t)mp[eo] << 8) | (uint16_t)mp[eo + 1u]);
                if (tag != 0xB002u) continue;
                uint32_t num = le
                    ? ((uint32_t)mp[eo + 4u] | ((uint32_t)mp[eo + 5u] << 8) | ((uint32_t)mp[eo + 6u] << 16) | ((uint32_t)mp[eo + 7u] << 24))
                    : (((uint32_t)mp[eo + 4u] << 24) | ((uint32_t)mp[eo + 5u] << 16) | ((uint32_t)mp[eo + 6u] << 8) | (uint32_t)mp[eo + 7u]);
                uint32_t val = le
                    ? ((uint32_t)mp[eo + 8u] | ((uint32_t)mp[eo + 9u] << 8) | ((uint32_t)mp[eo + 10u] << 16) | ((uint32_t)mp[eo + 11u] << 24))
                    : (((uint32_t)mp[eo + 8u] << 24) | ((uint32_t)mp[eo + 9u] << 16) | ((uint32_t)mp[eo + 10u] << 8) | (uint32_t)mp[eo + 11u]);
                /* MPF img[0] 为主图，img[1..n] 为内嵌预览；选最大预览项 */
                size_t best_sz = 0u, best_abs = 0u;
                for (uint32_t j = 1u; j < (num / 16u); ++j) {
                    size_t io = (size_t)val + (size_t)j * 16u;
                    if (io + 12u > mlen) break;
                    uint32_t isz = le
                        ? ((uint32_t)mp[io + 4u] | ((uint32_t)mp[io + 5u] << 8) | ((uint32_t)mp[io + 6u] << 16) | ((uint32_t)mp[io + 7u] << 24))
                        : (((uint32_t)mp[io + 4u] << 24) | ((uint32_t)mp[io + 5u] << 16) | ((uint32_t)mp[io + 6u] << 8) | (uint32_t)mp[io + 7u]);
                    uint32_t ioff = le
                        ? ((uint32_t)mp[io + 8u] | ((uint32_t)mp[io + 9u] << 8) | ((uint32_t)mp[io + 10u] << 16) | ((uint32_t)mp[io + 11u] << 24))
                        : (((uint32_t)mp[io + 8u] << 24) | ((uint32_t)mp[io + 9u] << 16) | ((uint32_t)mp[io + 10u] << 8) | (uint32_t)mp[io + 11u]);
                    if (ioff > 0u && isz > best_sz && isz <= PB_MAX_PREVIEW_READ) {
                        best_sz = (size_t)isz;
                        best_abs = pos + 8u + (size_t)ioff;
                    }
                }
                if (best_abs > 0u && best_sz > 4096u) {
                    *out_off = best_abs;
                    *out_len = best_sz;
                    return true;
                }
            }
        }
        pos += 2u + seglen;
    }
    return false;
}

static char   s_mpf_cache_path[ZVP_PB_PATH_MAX];
static size_t s_mpf_cache_off = 0u;
static size_t s_mpf_cache_len = 0u;

static int pb_load_preview_rgb_opt(const char *path, int tjpgd_scale,
                                   int target_max_w, int target_max_h,
                                   uint8_t **out_rgb, int *out_w, int *out_h,
                                   uint8_t **out_app1, size_t *out_app1_len,
                                   int *out_used_hw)
{
    *out_rgb = NULL; *out_w = 0; *out_h = 0;
    *out_app1 = NULL; *out_app1_len = 0u;
    if (out_used_hw) *out_used_hw = 0;
    if (!s_ops.read_sd_range) return -1;

    /* 读取 192KB 文件头（Sony ZV-E10 APP1 Exif + XMP + APP2 MPF 约在 100~120KB 处！） */
    const size_t head_cap = 196608u;
    uint8_t *head = (uint8_t *)malloc(head_cap);
    if (!head) return -2;
    size_t hgot = 0u;
    int rc = s_ops.read_sd_range(path, 0u, head, head_cap, &hgot);
    if (rc != 0 || hgot < 64u) {
        free(head);
        return -3;
    }

    zvp_dexp_jpeg_meta_t meta;
    memset(&meta, 0, sizeof(meta));
    (void)zvp_dexp_parse_jpeg_meta(head, hgot, &meta);

    /* 1) 优先直接解析 192KB 头内的 APP2 MPF 精确偏移与长度（0 毫秒直跳，免扫 20MB 文件！） */
    size_t best_off = 0u;
    size_t best_len = 0u;
    bool hit_mpf = pb_parse_mpf_from_head(head, hgot, &best_off, &best_len);
    if (!hit_mpf && meta.has_preview && meta.preview_offset > 0u) {
        best_off = meta.preview_offset;
        best_len = meta.preview_len;
        hit_mpf = true;
    } else if (!hit_mpf && s_mpf_cache_off > 0u && strcmp(s_mpf_cache_path, path) == 0) {
        best_off = s_mpf_cache_off;
        best_len = s_mpf_cache_len;
        hit_mpf = true;
    }
    if (meta.has_app1 && meta.app1_len > 0u && meta.app1_len <= 65536u) {
        uint8_t *ab = (uint8_t *)malloc(meta.app1_len);
        size_t ag = 0u;
        if (ab && s_ops.read_sd_range(path, meta.app1_offset, ab, meta.app1_len, &ag) == 0 &&
            ag == meta.app1_len) {
            *out_app1 = ab;
            *out_app1_len = ag;
        } else {
            free(ab);
        }
    }
    free(head);

    /* 2) MPF 未命中时才回退全文件扫描 */
    if (best_off == 0u && s_ops.scan_jpeg_offsets) {
        uint64_t cands[32];
        int nc = 0;
        uint16_t best_w = 0u, best_h = 0u;
        if (s_ops.scan_jpeg_offsets(path, 2u, cands, 32, &nc) == 0 && nc > 0) {
            uint8_t sig[4096];
            for (int i = 0; i < nc; ++i) {
                size_t off = (size_t)cands[i];
                size_t sg = 0u;
                if (s_ops.read_sd_range(path, off, sig, sizeof(sig), &sg) != 0 || sg < 64u) continue;
                zvp_dexp_jpeg_meta_t sm;
                memset(&sm, 0, sizeof(sm));
                if (zvp_dexp_parse_jpeg_meta(sig, sg, &sm) == 0 &&
                    sm.width >= 320u && sm.height >= 240u) {
                    if ((uint32_t)sm.width * (uint32_t)sm.height > (uint32_t)best_w * (uint32_t)best_h) {
                        best_w = sm.width;
                        best_h = sm.height;
                        best_off = off;
                    }
                }
            }
        }
    }

    if (best_off > 0u) {
        size_t rlen = (best_len > 0u && best_len <= PB_MAX_PREVIEW_READ) ? best_len : PB_MAX_PREVIEW_READ;
        uint8_t *pbuf = (uint8_t *)malloc(rlen);
        if (pbuf) {
            size_t got = 0u;
            int prc = s_ops.read_sd_range(path, best_off, pbuf, rlen, &got);
            if (prc == 0 && got > 4096u) {
                int drc = -1;
                if (s_ops.hw_decode_jpg_rgb && tjpgd_scale == 0 &&
                    (!s_ops.is_movie_recording || !s_ops.is_movie_recording())) {
                    drc = s_ops.hw_decode_jpg_rgb(pbuf, got, target_max_w, target_max_h,
                                                  out_rgb, out_w, out_h);
                    if (drc == 0 && *out_rgb && *out_w > 0 && *out_h > 0) {
                        if (out_used_hw) *out_used_hw = 1;
                    } else {
                        free(*out_rgb);
                        *out_rgb = NULL; *out_w = 0; *out_h = 0;
                        drc = -1;
                    }
                }
                if (drc != 0) {
                    drc = zvp_dexp_decode_jpeg_rgb(pbuf, got, tjpgd_scale, out_rgb, out_w, out_h);
                }
                free(pbuf);
                if (drc == 0 && *out_rgb && *out_w > 0 && *out_h > 0) {
                    snprintf(s_mpf_cache_path, sizeof(s_mpf_cache_path), "%s", path);
                    s_mpf_cache_off = best_off;
                    s_mpf_cache_len = got;
                    return 0;
                }
            } else {
                free(pbuf);
            }
        }
    }

    /* 兜底：读主图前 6MB 以至少 scale=2 解码 */
    int fb_scale = (tjpgd_scale < 2) ? 2 : tjpgd_scale;
    uint8_t *fbuf = (uint8_t *)malloc(PB_MAX_FALLBACK_READ);
    if (!fbuf) return -4;
    size_t fgot = 0u;
    int frc = s_ops.read_sd_range(path, 0u, fbuf, PB_MAX_FALLBACK_READ, &fgot);
    if (frc != 0 || fgot < 4096u) {
        free(fbuf);
        return -5;
    }
    int drc = zvp_dexp_decode_jpeg_rgb(fbuf, fgot, fb_scale, out_rgb, out_w, out_h);
    free(fbuf);
    return (drc == 0 && *out_rgb) ? 0 : -6;
}

/* 8 张 LRU 480x270 预览缓存（~3.1 MB 上限）：回切已浏览照片 0ms 秒开，零后台耗电 */
#define PB_PREV_CACHE_SLOTS 8u
typedef struct pb_prev_cache_entry {
    char          path[ZVP_PB_PATH_MAX];
    uint8_t      *rgb;
    int           w;
    int           h;
    zvp_pb_face_t face;
    uint32_t      stamp;
} pb_prev_cache_entry_t;

static pb_prev_cache_entry_t s_prev_cache[PB_PREV_CACHE_SLOTS];
static uint32_t              s_prev_cache_clk = 0u;

static void pb_prev_cache_clear(void)
{
    for (unsigned i = 0u; i < PB_PREV_CACHE_SLOTS; ++i) {
        free(s_prev_cache[i].rgb);
        memset(&s_prev_cache[i], 0, sizeof(s_prev_cache[i]));
    }
    s_prev_cache_clk = 0u;
}

static bool pb_prev_cache_get(const char *path, int max_w, int max_h,
                              uint8_t **out_rgb, int *out_w, int *out_h,
                              zvp_pb_face_t *out_face)
{
    for (unsigned i = 0u; i < PB_PREV_CACHE_SLOTS; ++i) {
        pb_prev_cache_entry_t *e = &s_prev_cache[i];
        if (!e->rgb || e->w <= 0 || e->h <= 0) continue;
        if (e->w > max_w || e->h > max_h) continue;
        if (strcmp(e->path, path) != 0) continue;
        size_t sz = (size_t)e->w * (size_t)e->h * 3u;
        uint8_t *dup = (uint8_t *)malloc(sz);
        if (!dup) return false;
        memcpy(dup, e->rgb, sz);
        e->stamp = ++s_prev_cache_clk;
        *out_rgb = dup;
        *out_w = e->w;
        *out_h = e->h;
        if (out_face) *out_face = e->face;
        return true;
    }
    return false;
}

static void pb_prev_cache_put(const char *path, const uint8_t *rgb, int w, int h,
                              const zvp_pb_face_t *face)
{
    if (!path || !path[0] || !rgb || w <= 0 || h <= 0) return;
    unsigned victim = 0u;
    uint32_t oldest = 0xFFFFFFFFu;
    for (unsigned i = 0u; i < PB_PREV_CACHE_SLOTS; ++i) {
        if (s_prev_cache[i].rgb && strcmp(s_prev_cache[i].path, path) == 0) {
            victim = i;
            break;
        }
        if (!s_prev_cache[i].rgb) {
            victim = i;
            break;
        }
        if (s_prev_cache[i].stamp < oldest) {
            oldest = s_prev_cache[i].stamp;
            victim = i;
        }
    }
    pb_prev_cache_entry_t *e = &s_prev_cache[victim];
    size_t sz = (size_t)w * (size_t)h * 3u;
    uint8_t *buf = (uint8_t *)malloc(sz);
    if (!buf) return;
    memcpy(buf, rgb, sz);
    free(e->rgb);
    e->rgb = buf;
    e->w = w;
    e->h = h;
    if (face) e->face = *face;
    else memset(&e->face, 0, sizeof(e->face));
    snprintf(e->path, sizeof(e->path), "%s", path);
    e->stamp = ++s_prev_cache_clk;
}

int zvp_pb_list_jpgs(char (*out_paths)[ZVP_PB_PATH_MAX], int max_cnt)
{
    if (!out_paths || max_cnt <= 0) return 0;
    if (s_ops.list_jpgs) {
        int n = s_ops.list_jpgs(out_paths, max_cnt);
        if (n > 0) return (n <= max_cnt) ? n : max_cnt;
    }
    char one[ZVP_PB_PATH_MAX] = { 0 };
    if (s_ops.find_latest_jpg && s_ops.find_latest_jpg(one, sizeof(one)) && one[0]) {
        snprintf(out_paths[0], ZVP_PB_PATH_MAX, "%s", one);
        return 1;
    }
    return 0;
}

int zvp_pb_preview_load(const char *src_path, int max_w, int max_h,
                        uint8_t **out_orig_rgb, int *out_w, int *out_h,
                        zvp_pb_face_t *out_face,
                        char *out_resolved_path, size_t path_cap)
{
    if (!out_orig_rgb || !out_w || !out_h || max_w < 32 || max_h < 32) return -1;
    *out_orig_rgb = NULL; *out_w = 0; *out_h = 0;
    if (out_face) memset(out_face, 0, sizeof(*out_face));

    char resolved[ZVP_PB_PATH_MAX];
    pb_resolve_src_path(src_path, resolved, sizeof(resolved));
    if (resolved[0] == '\0') return -2;
    if (out_resolved_path && path_cap > 0u) {
        snprintf(out_resolved_path, path_cap, "%s", resolved);
    }

    uint64_t t0 = pb_mono_ms();
    if (pb_prev_cache_get(resolved, max_w, max_h, out_orig_rgb, out_w, out_h, out_face)) {
        pb_log("[pbeauty] preview_load CACHE HIT (0ms)");
        return 0;
    }

    uint8_t *rgb = NULL, *app1 = NULL;
    size_t app1_len = 0u;
    int sw = 0, sh = 0, used_hw = 0;
    /* 优先 BIONZ X 硬件解码并一步降采样到 max_w x max_h；失败则回退 scale=0 全解 + Area/Box */
    int rc = pb_load_preview_rgb_opt(resolved, 0, max_w, max_h, &rgb, &sw, &sh, &app1, &app1_len, &used_hw);
    free(app1);
    if (rc != 0 || !rgb || sw <= 0 || sh <= 0) {
        free(rgb);
        return -3;
    }

    if (sw > max_w || sh > max_h) {
        float sc_x = (float)max_w / (float)sw;
        float sc_y = (float)max_h / (float)sh;
        float sc = (sc_x < sc_y) ? sc_x : sc_y;
        int nw = (int)((float)sw * sc + 0.5f);
        int nh = (int)((float)sh * sc + 0.5f);
        if (nw < 16) nw = 16;
        if (nh < 16) nh = 16;
        uint8_t *dst = (uint8_t *)malloc((size_t)nw * (size_t)nh * 3u);
        if (!dst) {
            free(rgb);
            return -4;
        }
        /* 真·整数 Area/Box 均值降采样（抗混叠、丝滑零锯齿） */
        for (int dy = 0; dy < nh; ++dy) {
            int sy0 = (dy * sh) / nh;
            int sy1 = ((dy + 1) * sh) / nh;
            if (sy1 <= sy0) sy1 = sy0 + 1;
            if (sy1 > sh) sy1 = sh;
            for (int dx = 0; dx < nw; ++dx) {
                int sx0 = (dx * sw) / nw;
                int sx1 = ((dx + 1) * sw) / nw;
                if (sx1 <= sx0) sx1 = sx0 + 1;
                if (sx1 > sw) sx1 = sw;
                uint32_t sr = 0u, sg = 0u, sb = 0u, cnt = 0u;
                for (int sy = sy0; sy < sy1; ++sy) {
                    const uint8_t *rowp = rgb + (size_t)sy * (size_t)sw * 3u;
                    for (int sx = sx0; sx < sx1; ++sx) {
                        const uint8_t *sp = rowp + (size_t)sx * 3u;
                        sr += sp[0]; sg += sp[1]; sb += sp[2];
                        cnt++;
                    }
                }
                uint8_t *dp = dst + ((size_t)dy * (size_t)nw + (size_t)dx) * 3u;
                if (cnt > 0u) {
                    dp[0] = (uint8_t)(sr / cnt);
                    dp[1] = (uint8_t)(sg / cnt);
                    dp[2] = (uint8_t)(sb / cnt);
                }
            }
        }
        free(rgb);
        rgb = dst;
        sw = nw;
        sh = nh;
    }

    zvp_pb_face_t det_face;
    memset(&det_face, 0, sizeof(det_face));
    if (!pb_try_stock_face(sw, sh, &det_face)) {
        (void)zvp_pb_detect_face(rgb, sw, sh, &det_face);
    }
    if (out_face) *out_face = det_face;

    /* 写入 8 槽 LRU 预览缓存，回切已浏览照片秒开 */
    pb_prev_cache_put(resolved, rgb, sw, sh, &det_face);

    *out_orig_rgb = rgb;
    *out_w = sw;
    *out_h = sh;
    {
        char lm[160];
        snprintf(lm, sizeof(lm), "[pbeauty] preview_load %dx%d hw=%d mpf=%d %llums",
                 sw, sh, used_hw, (s_mpf_cache_off > 0u) ? 1 : 0,
                 (unsigned long long)(pb_mono_ms() - t0));
        pb_log(lm);
    }
    return 0;
}

void zvp_pb_preview_to_rgb565(const uint8_t *orig_rgb, const uint8_t *bty_rgb,
                              int w, int h, int view_mode, uint16_t *out_565)
{
    if (!out_565 || w <= 0 || h <= 0) return;
    /* 4x4 Bayer 有序抖动：打散相机 RGBA4444 画布 16 阶色带（仅作用于预览显示，不影响保存 JPG） */
    static const int8_t k_bayer4[4][4] = {
        { -8,  0, -6,  2 },
        {  4, -4,  6, -2 },
        { -5,  3, -7,  1 },
        {  7, -1,  5, -3 },
    };
    int split_x = w / 2;
    for (int y = 0; y < h; ++y) {
        const int8_t *brow = k_bayer4[y & 3];
        for (int x = 0; x < w; ++x) {
            size_t i = (size_t)y * (size_t)w + (size_t)x;
            const uint8_t *p = NULL;
            if (view_mode == 2 && x == split_x) {
                out_565[i] = 0xFFFFu; /* 亮白分屏分隔线 */
                continue;
            } else if (view_mode == 1) {
                p = orig_rgb ? (orig_rgb + i * 3u) : (bty_rgb + i * 3u);
            } else if (view_mode == 2) {
                p = (x < split_x) ? (orig_rgb + i * 3u) : (bty_rgb + i * 3u);
            } else {
                p = bty_rgb ? (bty_rgb + i * 3u) : (orig_rgb + i * 3u);
            }
            int d = (int)brow[x & 3];
            int r = (p[0] > 8u && p[0] < 247u) ? pb_clampi((int)p[0] + d, 0, 255) : (int)p[0];
            int g = (p[1] > 8u && p[1] < 247u) ? pb_clampi((int)p[1] + d, 0, 255) : (int)p[1];
            int b = (p[2] > 8u && p[2] < 247u) ? pb_clampi((int)p[2] + d, 0, 255) : (int)p[2];
            uint16_t r5 = (uint16_t)((r >> 3) & 0x1Fu);
            uint16_t g6 = (uint16_t)((g >> 2) & 0x3Fu);
            uint16_t b5 = (uint16_t)((b >> 3) & 0x1Fu);
            out_565[i] = (uint16_t)((r5 << 11) | (g6 << 5) | b5);
        }
    }
}

typedef struct pb_xc_ctx {
    const zvp_pb_params_t *params;
    zvp_pb_face_t          opt_face;
    zvp_pb_face_t          used_face;
    uint64_t               t_bty0;
    uint64_t               t_bty1;
    int                    w;
    int                    h;
} pb_xc_ctx_t;

static int pb_xc_uyvy_cb(uint8_t *uyvy, int w, int h, void *ctx)
{
    pb_xc_ctx_t *xc = (pb_xc_ctx_t *)ctx;
    xc->w = w;
    xc->h = h;
    if (!xc->opt_face.has_box) {
        (void)pb_try_stock_face(w, h, &xc->opt_face);
    }
    xc->t_bty0 = pb_mono_ms();
    int rc = zvp_pb_apply_inplace_uyvy(uyvy, w, h, xc->params, &xc->opt_face, &xc->used_face);
    xc->t_bty1 = pb_mono_ms();
    return rc;
}

static bool pb_read_mpf_and_app1(const char *path,
                                 uint8_t **out_mpf, size_t *out_mpf_len,
                                 uint8_t **out_app1, size_t *out_app1_len)
{
    *out_mpf = NULL; *out_mpf_len = 0u;
    *out_app1 = NULL; *out_app1_len = 0u;
    if (!s_ops.read_sd_range) return false;

    const size_t head_cap = 196608u;
    uint8_t *head = (uint8_t *)malloc(head_cap);
    if (!head) return false;
    size_t hgot = 0u;
    if (s_ops.read_sd_range(path, 0u, head, head_cap, &hgot) != 0 || hgot < 64u) {
        free(head);
        return false;
    }

    zvp_dexp_jpeg_meta_t meta;
    memset(&meta, 0, sizeof(meta));
    (void)zvp_dexp_parse_jpeg_meta(head, hgot, &meta);

    size_t best_off = 0u, best_len = 0u;
    bool hit_mpf = pb_parse_mpf_from_head(head, hgot, &best_off, &best_len);
    if (!hit_mpf && meta.has_preview && meta.preview_offset > 0u) {
        best_off = meta.preview_offset;
        best_len = meta.preview_len;
        hit_mpf = true;
    } else if (!hit_mpf && s_mpf_cache_off > 0u && strcmp(s_mpf_cache_path, path) == 0) {
        best_off = s_mpf_cache_off;
        best_len = s_mpf_cache_len;
        hit_mpf = true;
    }
    if (meta.has_app1 && meta.app1_len > 0u && meta.app1_len <= 65536u) {
        uint8_t *ab = (uint8_t *)malloc(meta.app1_len);
        size_t ag = 0u;
        if (ab && s_ops.read_sd_range(path, meta.app1_offset, ab, meta.app1_len, &ag) == 0 &&
            ag == meta.app1_len) {
            *out_app1 = ab;
            *out_app1_len = ag;
        } else {
            free(ab);
        }
    }
    free(head);

    if (!hit_mpf || best_off == 0u) {
        free(*out_app1); *out_app1 = NULL; *out_app1_len = 0u;
        return false;
    }
    size_t rlen = (best_len > 0u && best_len <= PB_MAX_PREVIEW_READ) ? best_len : PB_MAX_PREVIEW_READ;
    uint8_t *pbuf = (uint8_t *)malloc(rlen);
    if (!pbuf) {
        free(*out_app1); *out_app1 = NULL; *out_app1_len = 0u;
        return false;
    }
    size_t got = 0u;
    if (s_ops.read_sd_range(path, best_off, pbuf, rlen, &got) != 0 || got <= 4096u) {
        free(pbuf);
        free(*out_app1); *out_app1 = NULL; *out_app1_len = 0u;
        return false;
    }
    *out_mpf = pbuf;
    *out_mpf_len = got;
    snprintf(s_mpf_cache_path, sizeof(s_mpf_cache_path), "%s", path);
    s_mpf_cache_off = best_off;
    s_mpf_cache_len = got;
    return true;
}

static void *pb_worker_fn(void *arg)
{
    pb_job_args_t *job = (pb_job_args_t *)arg;
    uint64_t t0 = pb_mono_ms();
    uint64_t t_dec = t0, t_bty = t0, t_enc = t0, t_wr = t0;
    int rc = -1;
    int w = 0, h = 0, used_hw = 0, enc_hw = 0, used_xc = 0;
    zvp_pb_face_t used_face;
    memset(&used_face, 0, sizeof(used_face));
    char out_dir[ZVP_PB_PATH_MAX] = { 0 };
    char out_path[ZVP_PB_PATH_MAX] = { 0 };
    char out_name[ZVP_PB_NAME_MAX] = { 0 };

    uint8_t *rgb = NULL, *app1 = NULL, *out_app1 = NULL, *out_jpg = NULL, *mpf_buf = NULL;
    size_t app1_len = 0u, out_app1_len = 0u, out_jpg_len = 0u, mpf_len = 0u;

    /* 优先走全链路 BIONZ X UYVY 直通（零 RGB888 转换 + 单次 DMM 分配复用） */
    if (s_ops.hw_transcode_jpg_uyvy &&
        (!s_ops.is_movie_recording || !s_ops.is_movie_recording()) &&
        pb_read_mpf_and_app1(job->src_path, &mpf_buf, &mpf_len, &app1, &app1_len)) {
        if (app1 && app1_len > 0u) {
            (void)zvp_dexp_exif_build_app1(app1, app1_len, 1920u, 1080u,
                                           ZVP_PB_SOFTWARE_TAG, &out_app1, &out_app1_len);
        }
        pb_xc_ctx_t xc;
        memset(&xc, 0, sizeof(xc));
        xc.params = &job->params;
        xc.opt_face = job->opt_face;
        int xrc = s_ops.hw_transcode_jpg_uyvy(mpf_buf, mpf_len, (int)job->params.jpeg_q,
                                              out_app1, out_app1_len,
                                              pb_xc_uyvy_cb, &xc,
                                              &out_jpg, &out_jpg_len);
        free(mpf_buf); mpf_buf = NULL;
        if (xrc == 0 && out_jpg && out_jpg_len > 0u) {
            used_xc = 1; used_hw = 1; enc_hw = 1;
            w = xc.w; h = xc.h;
            used_face = xc.used_face;
            t_dec = xc.t_bty0;
            t_bty = xc.t_bty1;
            t_enc = pb_mono_ms();
            goto write_out;
        }
        free(out_jpg); out_jpg = NULL; out_jpg_len = 0u;
        free(out_app1); out_app1 = NULL; out_app1_len = 0u;
        free(app1); app1 = NULL; app1_len = 0u;
    }

    if (pb_load_preview_rgb_opt(job->src_path, 0, 0, 0, &rgb, &w, &h, &app1, &app1_len, &used_hw) != 0) {
        rc = -10;
        goto done;
    }
    t_dec = pb_mono_ms();
    if (__atomic_load_n(&s_quiescing, __ATOMIC_ACQUIRE)) {
        rc = -11;
        goto done;
    }

    zvp_pb_face_t opt_f = job->opt_face;
    if (!opt_f.has_box) {
        (void)pb_try_stock_face(w, h, &opt_f);
    }
    rc = zvp_pb_apply_inplace(rgb, w, h, &job->params, &opt_f, &used_face);
    t_bty = pb_mono_ms();
    if (rc != 0) {
        rc = -12;
        goto done;
    }

    if (app1 && app1_len > 0u) {
        (void)zvp_dexp_exif_build_app1(app1, app1_len, (uint32_t)w, (uint32_t)h,
                                       ZVP_PB_SOFTWARE_TAG, &out_app1, &out_app1_len);
    }

    if (s_ops.hw_encode_jpg_rgb && w == 1920 && h == 1080) {
        rc = s_ops.hw_encode_jpg_rgb(rgb, w, h, (int)job->params.jpeg_q,
                                     out_app1, out_app1_len, &out_jpg, &out_jpg_len);
        if (rc == 0 && out_jpg && out_jpg_len > 0u) {
            enc_hw = 1;
        } else {
            free(out_jpg);
            out_jpg = NULL;
            out_jpg_len = 0u;
            rc = -1;
        }
    }
    if (!enc_hw) {
        rc = zvp_dexp_encode_jpeg(rgb, w, h, (int)job->params.jpeg_q, 420,
                                  out_app1, out_app1_len, &out_jpg, &out_jpg_len);
    }
    free(rgb); rgb = NULL;
    t_enc = pb_mono_ms();
    if (rc != 0 || !out_jpg || out_jpg_len == 0u) {
        rc = -13;
        goto done;
    }

write_out:
    if (zvp_pb_build_output_path(job->src_path, s_ops.file_exists,
                                 out_dir, sizeof(out_dir),
                                 out_path, sizeof(out_path),
                                 out_name, sizeof(out_name)) != 0) {
        rc = -14;
        goto done;
    }
    if (s_ops.mkdir) {
        const char *root = (out_dir[0] == 'B') ? ZVP_PB_DIR_ROOT_B : ZVP_PB_DIR_ROOT_A;
        (void)s_ops.mkdir(root);
        (void)s_ops.mkdir(out_dir);
    }
    if (!s_ops.write_sd_file) {
        rc = -15;
        goto done;
    }
    rc = s_ops.write_sd_file(out_dir, out_path, out_jpg, out_jpg_len);
    t_wr = pb_mono_ms();
    if (rc != 0) {
        rc = -16;
        goto done;
    }

done:
    free(rgb);
    free(app1);
    free(out_app1);
    free(out_jpg);

    uint32_t dt = (uint32_t)(pb_mono_ms() - t0);
    pthread_mutex_lock(&s_mu);
    s_status.busy = false;
    s_status.last_rc = rc;
    s_status.last_ms = dt;
    s_status.last_w = (uint16_t)w;
    s_status.last_h = (uint16_t)h;
    s_status.last_face_src = used_face.source;
    snprintf(s_status.last_src_path, sizeof(s_status.last_src_path), "%s", job->src_path);
    if (rc == 0) {
        s_status.state = ZVP_PB_DONE;
        snprintf(s_status.last_out_name, sizeof(s_status.last_out_name), "%s", out_name);
        snprintf(s_status.last_out_path, sizeof(s_status.last_out_path), "%s", out_path);
        snprintf(s_status.status_msg, sizeof(s_status.status_msg),
                 "OK %s (%ux%u %ums f=%u)", out_name, (unsigned)w, (unsigned)h,
                 (unsigned)dt, (unsigned)used_face.source);
    } else {
        s_status.state = ZVP_PB_ERROR;
        snprintf(s_status.status_msg, sizeof(s_status.status_msg),
                 "ERR rc=%d (%ums)", rc, (unsigned)dt);
    }
    s_worker_running = false;
    pthread_mutex_unlock(&s_mu);

    char logb[640];
    uint32_t d_ms = (t_dec >= t0) ? (uint32_t)(t_dec - t0) : 0u;
    uint32_t b_ms = (t_bty >= t_dec) ? (uint32_t)(t_bty - t_dec) : 0u;
    uint32_t e_ms = (t_enc >= t_bty) ? (uint32_t)(t_enc - t_bty) : 0u;
    uint32_t w_ms = (t_wr >= t_enc) ? (uint32_t)(t_wr - t_enc) : 0u;
    snprintf(logb, sizeof(logb),
             "[pbeauty] %s -> %s rc=%d %ux%u %ums (dec=%u bty=%u enc=%u wr=%u) hw=%d ehw=%d xc=%d face=%u(%s)",
             job->src_path, out_path[0] ? out_path : "-", rc,
             (unsigned)w, (unsigned)h, (unsigned)dt,
             (unsigned)d_ms, (unsigned)b_ms, (unsigned)e_ms, (unsigned)w_ms,
             used_hw, enc_hw, used_xc,
             (unsigned)used_face.source,
             used_face.has_eyes ? "eyes" : (used_face.has_box ? "box" : "skin"));
    pb_log(logb);

    free(job);
    return NULL;
}

static zvp_pb_preset_store_t s_presets;

void zvp_pb_preset_store_init(zvp_pb_preset_store_t *s)
{
    if (!s) return;
    memset(s, 0, sizeof(*s));
    s->active_slot = 0u;
    for (unsigned i = 0u; i < ZVP_PB_PRESET_SLOTS; ++i) {
        zvp_pb_default_params(&s->slots[i]);
        s->used[i] = false;
    }
}

int zvp_pb_preset_store_save_file(const zvp_pb_preset_store_t *s, const char *path)
{
    if (!s || !path || !path[0]) return -1;
    char tmp[ZVP_PB_PATH_MAX + 8u];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *fp = fopen(tmp, "wb");
    if (!fp) return -2;
    fprintf(fp, "active=%u\n", (unsigned)(s->active_slot % ZVP_PB_PRESET_SLOTS));
    for (unsigned i = 0u; i < ZVP_PB_PRESET_SLOTS; ++i) {
        const zvp_pb_params_t *p = &s->slots[i];
        fprintf(fp, "p%u=%u,%u,%u,%d,%u,%u,%u,%u\n",
                i + 1u,
                s->used[i] ? 1u : 0u,
                (unsigned)p->smooth,
                (unsigned)p->whiten,
                (int)p->tone,
                (unsigned)p->deoil,
                (unsigned)p->big_eye,
                (unsigned)p->thin_face,
                (unsigned)p->jpeg_q);
    }
    if (fflush(fp) != 0 || fclose(fp) != 0) {
        remove(tmp);
        return -3;
    }
    if (rename(tmp, path) != 0) {
        remove(tmp);
        return -4;
    }
    return 0;
}

static bool pb_parse_uint(const char **pp, unsigned *out)
{
    const char *p = *pp;
    if (!p || *p < '0' || *p > '9') return false;
    unsigned v = 0u;
    while (*p >= '0' && *p <= '9') {
        v = v * 10u + (unsigned)(*p - '0');
        ++p;
    }
    *pp = p;
    *out = v;
    return true;
}

static bool pb_parse_int(const char **pp, int *out)
{
    const char *p = *pp;
    if (!p) return false;
    bool neg = false;
    if (*p == '-') { neg = true; ++p; }
    else if (*p == '+') { ++p; }
    unsigned v = 0u;
    if (!pb_parse_uint(&p, &v)) return false;
    *pp = p;
    *out = neg ? -(int)v : (int)v;
    return true;
}

int zvp_pb_preset_store_load_file(zvp_pb_preset_store_t *s, const char *path)
{
    if (!s || !path || !path[0]) return -1;
    FILE *fp = fopen(path, "rb");
    if (!fp) return -2;
    zvp_pb_preset_store_t tmp;
    zvp_pb_preset_store_init(&tmp);
    char line[128];
    while (fgets(line, sizeof(line), fp)) {
        const char *p = line;
        if (strncmp(p, "active=", 7) == 0) {
            unsigned act = 0u;
            p += 7;
            if (pb_parse_uint(&p, &act)) {
                tmp.active_slot = (uint8_t)(act % ZVP_PB_PRESET_SLOTS);
            }
            continue;
        }
        if (p[0] == 'p' && p[1] >= '1' && p[1] <= '9' && p[2] == '=') {
            unsigned idx = (unsigned)(p[1] - '0');
            if (idx < 1u || idx > ZVP_PB_PRESET_SLOTS) continue;
            p += 3;
            unsigned used = 0u, sm = 0u, wh = 0u, deo = 0u, eye = 0u, thin = 0u, jq = 90u;
            int tone = 0;
            bool ok = pb_parse_uint(&p, &used) && *p++ == ',' &&
                      pb_parse_uint(&p, &sm)   && *p++ == ',' &&
                      pb_parse_uint(&p, &wh)   && *p++ == ',' &&
                      pb_parse_int(&p, &tone)  && *p++ == ',' &&
                      pb_parse_uint(&p, &deo)  && *p++ == ',' &&
                      pb_parse_uint(&p, &eye)  && *p++ == ',' &&
                      pb_parse_uint(&p, &thin) && *p++ == ',' &&
                      pb_parse_uint(&p, &jq);
            if (ok) {
                unsigned si = idx - 1u;
                tmp.used[si] = (used != 0u);
                tmp.slots[si].smooth    = (uint8_t)sm;
                tmp.slots[si].whiten    = (uint8_t)wh;
                tmp.slots[si].tone      = (int8_t)tone;
                tmp.slots[si].deoil     = (uint8_t)deo;
                tmp.slots[si].big_eye   = (uint8_t)eye;
                tmp.slots[si].thin_face = (uint8_t)thin;
                tmp.slots[si].jpeg_q    = (uint8_t)jq;
                zvp_pb_sanitize_params(&tmp.slots[si]);
            }
        }
    }
    fclose(fp);
    *s = tmp;
    return 0;
}

void zvp_pb_get_preset_store(zvp_pb_preset_store_t *out)
{
    if (!out) return;
    pthread_mutex_lock(&s_mu);
    *out = s_presets;
    pthread_mutex_unlock(&s_mu);
}

int zvp_pb_save_user_preset(int slot_idx)
{
    if (slot_idx < 0 || slot_idx >= (int)ZVP_PB_PRESET_SLOTS) return -1;
    pthread_mutex_lock(&s_mu);
    s_presets.active_slot = (uint8_t)slot_idx;
    s_presets.used[slot_idx] = true;
    s_presets.slots[slot_idx] = s_params;
    s_presets.slots[slot_idx].auto_after = false;
    zvp_pb_preset_store_t snap = s_presets;
    pthread_mutex_unlock(&s_mu);

    int rc = 0;
#if !defined(ZVP_HOST_TEST)
    rc = zvp_pb_preset_store_save_file(&snap, ZVP_PB_PRESET_FILE);
    char lm[128];
    snprintf(lm, sizeof(lm), "[pbeauty] save preset P%d rc=%d sm=%u wh=%u tn=%d eo=%u ey=%u th=%u",
             slot_idx + 1, rc,
             (unsigned)snap.slots[slot_idx].smooth,
             (unsigned)snap.slots[slot_idx].whiten,
             (int)snap.slots[slot_idx].tone,
             (unsigned)snap.slots[slot_idx].deoil,
             (unsigned)snap.slots[slot_idx].big_eye,
             (unsigned)snap.slots[slot_idx].thin_face);
    pb_log(lm);
#else
    (void)snap;
#endif
    return rc;
}

int zvp_pb_select_user_preset(int slot_idx)
{
    if (slot_idx < 0 || slot_idx >= (int)ZVP_PB_PRESET_SLOTS) return -1;
    pthread_mutex_lock(&s_mu);
    bool keep_auto = s_params.auto_after;
    s_presets.active_slot = (uint8_t)slot_idx;
    if (s_presets.used[slot_idx]) {
        s_params = s_presets.slots[slot_idx];
        s_params.auto_after = keep_auto;
        zvp_pb_sanitize_params(&s_params);
    }
    zvp_pb_preset_store_t snap = s_presets;
    pthread_mutex_unlock(&s_mu);
#if !defined(ZVP_HOST_TEST)
    (void)zvp_pb_preset_store_save_file(&snap, ZVP_PB_PRESET_FILE);
#else
    (void)snap;
#endif
    return 0;
}

int zvp_pb_cycle_active_preset(int delta)
{
    pthread_mutex_lock(&s_mu);
    int cur = (int)s_presets.active_slot;
    pthread_mutex_unlock(&s_mu);
    int next = (cur + delta) % (int)ZVP_PB_PRESET_SLOTS;
    if (next < 0) next += (int)ZVP_PB_PRESET_SLOTS;
    return zvp_pb_select_user_preset(next);
}

int zvp_pb_init(const zvp_pb_ops_t *ops)
{
    pthread_mutex_lock(&s_mu);
    if (ops) s_ops = *ops;
    zvp_pb_default_params(&s_params);
    zvp_pb_preset_store_init(&s_presets);
#if !defined(ZVP_HOST_TEST)
    if (zvp_pb_preset_store_load_file(&s_presets, ZVP_PB_PRESET_FILE) == 0) {
        uint8_t a = (uint8_t)(s_presets.active_slot % ZVP_PB_PRESET_SLOTS);
        if (s_presets.used[a]) {
            s_params = s_presets.slots[a];
            s_params.auto_after = false;
            zvp_pb_sanitize_params(&s_params);
        }
    }
#endif
    memset(&s_status, 0, sizeof(s_status));
    snprintf(s_status.status_msg, sizeof(s_status.status_msg), "就绪");
    s_auto_pending = false;
    __atomic_store_n(&s_quiescing, false, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&s_mu);
    return 0;
}

void zvp_pb_shutdown(void)
{
    __atomic_store_n(&s_quiescing, true, __ATOMIC_RELEASE);
    /* 工作线程以 detached 模式创建，短轮询等待退出以免 UB pthread_join */
    for (int i = 0; i < 100; ++i) {
        pthread_mutex_lock(&s_mu);
        bool running = s_worker_running;
        pthread_mutex_unlock(&s_mu);
        if (!running) break;
        usleep(20000u);
    }
    pb_prev_cache_clear();
}

void zvp_pb_on_power_quiesce(void)
{
    __atomic_store_n(&s_quiescing, true, __ATOMIC_RELEASE);
    pthread_mutex_lock(&s_mu);
    s_auto_pending = false;
    pthread_mutex_unlock(&s_mu);
}

void zvp_pb_reset_factory(void)
{
    pthread_mutex_lock(&s_mu);
    zvp_pb_default_params(&s_params);
    s_status.auto_after = false;
    s_auto_pending = false;
    pthread_mutex_unlock(&s_mu);
}

void zvp_pb_get_params(zvp_pb_params_t *out)
{
    if (!out) return;
    pthread_mutex_lock(&s_mu);
    *out = s_params;
    pthread_mutex_unlock(&s_mu);
}

void zvp_pb_set_params(const zvp_pb_params_t *p)
{
    if (!p) return;
    pthread_mutex_lock(&s_mu);
    s_params = *p;
    zvp_pb_sanitize_params(&s_params);
    s_status.auto_after = s_params.auto_after;
    pthread_mutex_unlock(&s_mu);
}

void zvp_pb_set_preset(int preset_id)
{
    pthread_mutex_lock(&s_mu);
    zvp_pb_apply_preset_params(&s_params, preset_id);
    pthread_mutex_unlock(&s_mu);
}

void zvp_pb_set_auto_after(bool on)
{
    pthread_mutex_lock(&s_mu);
    s_params.auto_after = on;
    s_status.auto_after = on;
    if (!on) s_auto_pending = false;
    pthread_mutex_unlock(&s_mu);
}

void zvp_pb_get_status(zvp_pb_status_t *out)
{
    if (!out) return;
    pthread_mutex_lock(&s_mu);
    *out = s_status;
    pthread_mutex_unlock(&s_mu);
}

int zvp_pb_start_job(const char *src_path, const zvp_pb_face_t *opt_face)
{
    if (__atomic_load_n(&s_quiescing, __ATOMIC_ACQUIRE)) {
        return -1;
    }
    char resolved[ZVP_PB_PATH_MAX];
    pb_resolve_src_path(src_path, resolved, sizeof(resolved));
    if (resolved[0] == '\0') {
        pthread_mutex_lock(&s_mu);
        s_status.state = ZVP_PB_ERROR;
        s_status.last_rc = -2;
        snprintf(s_status.status_msg, sizeof(s_status.status_msg), "未找到照片，请先拍照或回放");
        pthread_mutex_unlock(&s_mu);
        return -2;
    }

    pthread_mutex_lock(&s_mu);
    if (s_worker_running) {
        pthread_mutex_unlock(&s_mu);
        return -3;
    }
    pb_job_args_t *job = (pb_job_args_t *)calloc(1u, sizeof(*job));
    if (!job) {
        pthread_mutex_unlock(&s_mu);
        return -4;
    }
    snprintf(job->src_path, sizeof(job->src_path), "%s", resolved);
    job->params = s_params;
    if (opt_face && opt_face->has_box) {
        job->opt_face = *opt_face;
    }

    s_status.busy = true;
    s_status.state = ZVP_PB_RUNNING;
    snprintf(s_status.last_src_path, sizeof(s_status.last_src_path), "%s", resolved);
    snprintf(s_status.status_msg, sizeof(s_status.status_msg), "美化处理中...");
    s_worker_running = true;

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    (void)pthread_attr_setstacksize(&attr, PB_WORKER_STACK_SZ);
    (void)pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int trc = pthread_create(&s_worker_tid, &attr, pb_worker_fn, job);
    pthread_attr_destroy(&attr);
    if (trc != 0) {
        s_worker_running = false;
        s_status.busy = false;
        s_status.state = ZVP_PB_ERROR;
        s_status.last_rc = trc;
        snprintf(s_status.status_msg, sizeof(s_status.status_msg), "创建线程失败 %d", trc);
        free(job);
        pthread_mutex_unlock(&s_mu);
        return trc;
    }
    pthread_mutex_unlock(&s_mu);
    return 0;
}

bool zvp_pb_tick(uint64_t now_ms)
{
    if (__atomic_load_n(&s_quiescing, __ATOMIC_ACQUIRE)) {
        return false;
    }
    bool auto_on = false;
    bool busy = false;
    pthread_mutex_lock(&s_mu);
    auto_on = s_params.auto_after;
    busy = s_worker_running;
    pthread_mutex_unlock(&s_mu);

    if (!auto_on) {
        s_auto_pending = false;
        return false;
    }
    if (s_ops.is_movie_recording && s_ops.is_movie_recording()) return false;
    if (s_ops.is_dexp_active && s_ops.is_dexp_active()) return false;

    char noted[ZVP_PB_PATH_MAX];
    if (pb_slot_take(&s_write_note, noted, sizeof(noted))) {
        snprintf(s_auto_path, sizeof(s_auto_path), "%s", noted);
        s_auto_seen_ms = now_ms;
        s_auto_pending = true;
        return false;
    }
    if (s_auto_pending && !busy && (now_ms - s_auto_seen_ms) >= ZVP_PB_AUTO_QUIET_MS) {
        s_auto_pending = false;
        (void)zvp_pb_start_job(s_auto_path, NULL);
        return true;
    }
    return false;
}

/* ============================================================================
 * 硬件解码 UYVY 4:2:2 packed -> RGB888（本文件编译期 -O3 + 按需 4 核并行）
 * ========================================================================== */
typedef struct pb_uyvy_job {
    const uint8_t *src;
    uint8_t       *dst;
    int            w;
    int            y0;
    int            y1;
} pb_uyvy_job_t;

static void *pb_uyvy_full_worker(void *arg)
{
    const pb_uyvy_job_t *j = (const pb_uyvy_job_t *)arg;
    const int w = j->w;
    for (int y = j->y0; y < j->y1; ++y) {
        const uint8_t *rp = j->src + (size_t)y * (size_t)w * 2u;
        uint8_t *dp = j->dst + (size_t)y * (size_t)w * 3u;
        for (int x = 0; x < w; x += 2) {
            int cb = (int)rp[0] - 128;
            int y0 = (int)rp[1];
            int cr = (int)rp[2] - 128;
            int y1 = (int)rp[3];
            int dr = (359 * cr + 128) >> 8;
            int dg = (88 * cb + 183 * cr + 128) >> 8;
            int db = (454 * cb + 128) >> 8;
            dp[0] = pb_u8(y0 + dr);
            dp[1] = pb_u8(y0 - dg);
            dp[2] = pb_u8(y0 + db);
            dp[3] = pb_u8(y1 + dr);
            dp[4] = pb_u8(y1 - dg);
            dp[5] = pb_u8(y1 + db);
            rp += 4;
            dp += 6;
        }
    }
    return NULL;
}

void zvp_pb_uyvy_to_rgb_full(const uint8_t *uyvy, int w, int h, uint8_t *out_rgb)
{
    if (!uyvy || !out_rgb || w <= 0 || (w & 1) != 0 || h <= 0) return;
    if (h < 128 || w < 320) {
        pb_uyvy_job_t j = { uyvy, out_rgb, w, 0, h };
        (void)pb_uyvy_full_worker(&j);
        return;
    }
    pb_uyvy_job_t jobs[4];
    pthread_t tids[3];
    bool spawned[3] = { false, false, false };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    (void)pthread_attr_setstacksize(&attr, 65536u);
    for (int i = 0; i < 4; ++i) {
        jobs[i].src = uyvy;
        jobs[i].dst = out_rgb;
        jobs[i].w   = w;
        jobs[i].y0  = (i * h) / 4;
        jobs[i].y1  = ((i + 1) * h) / 4;
    }
    for (int i = 1; i < 4; ++i) {
        if (pthread_create(&tids[i - 1], &attr, pb_uyvy_full_worker, &jobs[i]) == 0) {
            spawned[i - 1] = true;
        } else {
            (void)pb_uyvy_full_worker(&jobs[i]);
        }
    }
    pthread_attr_destroy(&attr);
    (void)pb_uyvy_full_worker(&jobs[0]);
    for (int i = 1; i < 4; ++i) {
        if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
    }
}

static void *pb_uyvy_480_worker(void *arg)
{
    const pb_uyvy_job_t *j = (const pb_uyvy_job_t *)arg;
    const size_t stride = 1920u * 2u;
    for (int dy = j->y0; dy < j->y1; ++dy) {
        const uint8_t *r0 = j->src + (size_t)(dy * 4) * stride;
        const uint8_t *r1 = r0 + stride;
        const uint8_t *r2 = r1 + stride;
        const uint8_t *r3 = r2 + stride;
        uint8_t *dp = j->dst + (size_t)dy * 480u * 3u;
        for (int dx = 0; dx < 480; ++dx) {
            uint32_t su = (uint32_t)r0[0] + r0[4] + r1[0] + r1[4] +
                          r2[0] + r2[4] + r3[0] + r3[4];
            uint32_t sv = (uint32_t)r0[2] + r0[6] + r1[2] + r1[6] +
                          r2[2] + r2[6] + r3[2] + r3[6];
            uint32_t sy = (uint32_t)r0[1] + r0[3] + r0[5] + r0[7] +
                          r1[1] + r1[3] + r1[5] + r1[7] +
                          r2[1] + r2[3] + r2[5] + r2[7] +
                          r3[1] + r3[3] + r3[5] + r3[7];
            int y_v = (int)((sy + 8u) >> 4);
            int cb  = (int)((su + 4u) >> 3) - 128;
            int cr  = (int)((sv + 4u) >> 3) - 128;
            dp[0] = pb_u8(y_v + ((359 * cr + 128) >> 8));
            dp[1] = pb_u8(y_v - ((88 * cb + 183 * cr + 128) >> 8));
            dp[2] = pb_u8(y_v + ((454 * cb + 128) >> 8));
            r0 += 8; r1 += 8; r2 += 8; r3 += 8;
            dp += 3;
        }
    }
    return NULL;
}

void zvp_pb_uyvy_1080_to_480x270(const uint8_t *uyvy, uint8_t *out_rgb)
{
    if (!uyvy || !out_rgb) return;
    pb_uyvy_job_t jobs[4];
    pthread_t tids[3];
    bool spawned[3] = { false, false, false };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    (void)pthread_attr_setstacksize(&attr, 65536u);
    for (int i = 0; i < 4; ++i) {
        jobs[i].src = uyvy;
        jobs[i].dst = out_rgb;
        jobs[i].w   = 1920;
        jobs[i].y0  = (i * 270) / 4;
        jobs[i].y1  = ((i + 1) * 270) / 4;
    }
    for (int i = 1; i < 4; ++i) {
        if (pthread_create(&tids[i - 1], &attr, pb_uyvy_480_worker, &jobs[i]) == 0) {
            spawned[i - 1] = true;
        } else {
            (void)pb_uyvy_480_worker(&jobs[i]);
        }
    }
    pthread_attr_destroy(&attr);
    (void)pb_uyvy_480_worker(&jobs[0]);
    for (int i = 1; i < 4; ++i) {
        if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
    }
}

/* ============================================================================
 * RGB888 (1920x1080) -> UYVY 4:2:2 packed (1920x1088, BT.601 Full-Range)
 *   - 精确匹配 BIONZ X 硬件 JPEG 编码器 inputColorSpace=1, +0x39=0 (实测 MAE=0.542/255)
 *   - 底部 8 行对齐填充直接复制末行，避免 1088 宏块边界渗黑边
 * ========================================================================== */
static void *pb_rgb2uyvy_worker(void *arg)
{
    const pb_uyvy_job_t *j = (const pb_uyvy_job_t *)arg;
    const size_t dst_stride = 1920u * 2u;
    for (int y = j->y0; y < j->y1; ++y) {
        const uint8_t *sp = j->src + (size_t)y * 1920u * 3u;
        uint8_t *dp = j->dst + (size_t)y * dst_stride;
        for (int x = 0; x < 1920; x += 2) {
            int r0 = sp[0], g0 = sp[1], b0 = sp[2];
            int r1 = sp[3], g1 = sp[4], b1 = sp[5];
            int y0 = (19595 * r0 + 38470 * g0 + 7471 * b0 + 32768) >> 16;
            int y1 = (19595 * r1 + 38470 * g1 + 7471 * b1 + 32768) >> 16;
            int rm = (r0 + r1 + 1) >> 1;
            int gm = (g0 + g1 + 1) >> 1;
            int bm = (b0 + b1 + 1) >> 1;
            int cb = ((-11056 * rm - 21712 * gm + 32768 * bm + 32768) >> 16) + 128;
            int cr = (( 32768 * rm - 27440 * gm -  5328 * bm + 32768) >> 16) + 128;
            dp[0] = pb_u8(cb);
            dp[1] = pb_u8(y0);
            dp[2] = pb_u8(cr);
            dp[3] = pb_u8(y1);
            sp += 6;
            dp += 4;
        }
    }
    return NULL;
}

void zvp_pb_rgb_to_uyvy_1080(const uint8_t *rgb, int w, int h, uint8_t *out_uyvy_1088)
{
    if (!rgb || !out_uyvy_1088 || w != 1920 || h != 1080) return;
    pb_uyvy_job_t jobs[4];
    pthread_t tids[3];
    bool spawned[3] = { false, false, false };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    (void)pthread_attr_setstacksize(&attr, 65536u);
    for (int i = 0; i < 4; ++i) {
        jobs[i].src = rgb;
        jobs[i].dst = out_uyvy_1088;
        jobs[i].w   = 1920;
        jobs[i].y0  = (i * 1080) / 4;
        jobs[i].y1  = ((i + 1) * 1080) / 4;
    }
    for (int i = 1; i < 4; ++i) {
        if (pthread_create(&tids[i - 1], &attr, pb_rgb2uyvy_worker, &jobs[i]) == 0) {
            spawned[i - 1] = true;
        } else {
            (void)pb_rgb2uyvy_worker(&jobs[i]);
        }
    }
    pthread_attr_destroy(&attr);
    (void)pb_rgb2uyvy_worker(&jobs[0]);
    for (int i = 1; i < 4; ++i) {
        if (spawned[i - 1]) pthread_join(tids[i - 1], NULL);
    }
    /* 1080 -> 1088 补齐：复制第 1079 行 */
    const uint8_t *last_row = out_uyvy_1088 + 1079u * 1920u * 2u;
    for (int y = 1080; y < 1088; ++y) {
        memcpy(out_uyvy_1088 + (size_t)y * 1920u * 2u, last_row, 1920u * 2u);
    }
}
