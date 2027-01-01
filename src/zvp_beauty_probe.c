#include "zvp_beauty_probe.h"
#include "zvp_core.h"

#include <stdio.h>
#include <string.h>

#if !defined(ZVP_HOST_TEST)
#include "hal/zvp_hal.h"
#include "zvp_runtime.h"
#endif

/* ============================================================================
 * 8 字节原序言（已用 Capstone 对 FW 2.02/2.03 libObj.so 逐一核验，非 PC 相对）
 * ========================================================================== */
typedef enum {
    BK_HOOK_BEGIN = 0,
    BK_HOOK_PACK76,
    BK_HOOK_PIN_PARAM,
    BK_HOOK_THIN,
    BK_HOOK_SS_CONV,
    BK_HOOK_COUNT
} bk_hook_id_t;

typedef struct bk_hook_site {
    uint32_t    off;
    const char *tag;
    uint8_t     prologue[8];
} bk_hook_site_t;

static const bk_hook_site_t k_sites[BK_HOOK_COUNT] = {
    { ZVP_BEAUTY_OFF_BEGIN_EXEC,     "begin",    { 0x2d, 0xe9, 0xf0, 0x43, 0x8b, 0xb0, 0x04, 0xaf } },
    { ZVP_BEAUTY_OFF_APP_PACK76,     "pack76",   { 0xf0, 0xb5, 0x87, 0xb0, 0x02, 0xaf, 0x05, 0x46 } },
    { ZVP_BEAUTY_OFF_PIN_SET_PARAM,  "pin76",    { 0xf0, 0xb5, 0x85, 0xb0, 0x02, 0xaf, 0x06, 0x46 } },
    { ZVP_BEAUTY_OFF_THIN_FACE_DATA, "thin",     { 0x2d, 0xe9, 0xf0, 0x4f, 0x89, 0xb0, 0x04, 0xaf } },
    { ZVP_BEAUTY_OFF_SS_CAMMSGCONV,  "ssconv",   { 0xf8, 0xb5, 0x00, 0xaf, 0x05, 0x46, 0x0c, 0x46 } },
};

#if !defined(ZVP_HOST_TEST)
extern int     zvp_beauty_orig_begin(void *self);
extern int     zvp_beauty_orig_pack76(void *self, uint8_t *out76);
extern void    zvp_beauty_orig_pin_param(void *self, uint8_t *out76, const uint8_t *faceInfo);
extern uint8_t zvp_beauty_orig_thin(void *self, const uint8_t *inFaces, uint8_t *outFlags);
extern int     zvp_beauty_orig_ss_conv(const void *objMsg, uint8_t *out9, uint32_t ch);
extern int     zvp_beauty_orig_cmp(void *self, void *msg);
extern int     zvp_beauty_orig_layout(void *self);

extern uint32_t zvp_beauty_resume_begin;
extern uint32_t zvp_beauty_resume_pack76;
extern uint32_t zvp_beauty_resume_pin_param;
extern uint32_t zvp_beauty_resume_thin;
extern uint32_t zvp_beauty_resume_ss_conv;
extern uint32_t zvp_beauty_resume_cmp;
extern uint32_t zvp_beauty_resume_layout;

#define ZVP_BEAUTY_OFF_CMP_EXEC        0x001a6430u
#define ZVP_BEAUTY_OFF_LAYOUT_DELIVER  0x001a64bcu
static const uint8_t k_pro_cmp[8]    = { 0x2d, 0xe9, 0xf0, 0x41, 0x82, 0xb0, 0x02, 0xaf };
static const uint8_t k_pro_layout[8] = { 0xb0, 0xb5, 0x8a, 0xb0, 0x02, 0xaf, 0x04, 0x46 };
static bool     s_diag_cmp_hooked = false;
static bool     s_diag_layout_hooked = false;
static uint32_t s_diag_cmp_cnt = 0u;
static uint32_t s_diag_layout_cnt = 0u;
#endif

static zvp_beauty_probe_snapshot_t s_snap;
static uint32_t s_lib_base = 0;
static uint64_t s_last_log_ms[BK_HOOK_COUNT] = { 0 };
static uint8_t  s_last_logged_sdf[ZVP_BEAUTY_SDF_LEN] = { 0 };
static bool     s_has_logged_sdf = false;
static uint8_t  s_prev_sdf_seen[ZVP_BEAUTY_SDF_LEN] = { 0 };
static bool     s_prev_sdf_valid = false;
static uint8_t  s_last_logged_ss_pkt[9] = { 0 };
static bool     s_last_logged_ss_valid = false;
static bool     s_auto_install = true;
static uint64_t s_last_poll_ms = 0u;
static uint64_t s_last_retry_ms = 0u;

/* 直接向原厂 ModelBeautyEffect (0xf9) 发送静态美颜命令的异步状态机 */
typedef struct bk_stock_exec_ctx {
    bool     active;
    int      next_step;
    uint64_t next_ms;
    uint8_t  list14[ZVP_BEAUTY_LIST_LEN];
    uint8_t  face_id;
    zvp_beauty_stock_exec_result_t res;
} bk_stock_exec_ctx_t;

static bk_stock_exec_ctx_t s_stock;
static int s_last_begin_fc = -1;
static bool s_mode6_active = false;
static bool s_mode6_fc_ok = false;

static void bk_stock_exec_tick(uint64_t now_ms);

static uint16_t bk_rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void bk_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* --------------------------------------------------------------------------
 * 平台抽象（实机走 zvp_hal_*，主机测试走注入的 mock ops）
 * ------------------------------------------------------------------------ */
#if defined(ZVP_HOST_TEST)
static zvp_beauty_test_ops_t s_test_ops;
static int (*s_stub_begin)(void *) = NULL;
static int (*s_stub_pack76)(void *, uint8_t *) = NULL;
static void (*s_stub_pin_param)(void *, uint8_t *, const uint8_t *) = NULL;
static uint8_t (*s_stub_thin)(void *, const uint8_t *, uint8_t *) = NULL;
static int (*s_stub_ss_conv)(const void *, uint8_t *, uint32_t) = NULL;

void zvp_beauty_probe_set_test_ops(const zvp_beauty_test_ops_t *ops)
{
    if (ops) s_test_ops = *ops;
}

static void bk_kknr_test_reset(void);

void zvp_beauty_probe_test_reset(void)
{
    memset(&s_snap, 0, sizeof(s_snap));
    s_lib_base = 0;
    memset(s_last_log_ms, 0, sizeof(s_last_log_ms));
    s_has_logged_sdf = false;
    s_prev_sdf_valid = false;
    s_last_logged_ss_valid = false;
    s_auto_install = true;
    s_last_poll_ms = 0u;
    s_last_retry_ms = 0u;
    memset(&s_stock, 0, sizeof(s_stock));
    memset(&s_test_ops, 0, sizeof(s_test_ops));
    bk_kknr_test_reset();
    s_stub_begin = NULL;
    s_stub_pack76 = NULL;
    s_stub_pin_param = NULL;
    s_stub_thin = NULL;
    s_stub_ss_conv = NULL;
}

void zvp_beauty_test_set_orig_stubs(
    int (*begin)(void *),
    int (*pack76)(void *, uint8_t *),
    void (*pin_param)(void *, uint8_t *, const uint8_t *),
    uint8_t (*thin)(void *, const uint8_t *, uint8_t *),
    int (*ss_conv)(const void *, uint8_t *, uint32_t))
{
    s_stub_begin = begin;
    s_stub_pack76 = pack76;
    s_stub_pin_param = pin_param;
    s_stub_thin = thin;
    s_stub_ss_conv = ss_conv;
}

static uintptr_t plat_find_base(const char *soname)
{
    return s_test_ops.find_module_base ? s_test_ops.find_module_base(soname) : 0u;
}
static int plat_read_mem(uintptr_t addr, void *out_buf, size_t len)
{
    return s_test_ops.read_mem ? s_test_ops.read_mem(addr, out_buf, len) : -1;
}
static int plat_write_mem(uintptr_t addr, const void *buf, size_t len)
{
    return s_test_ops.write_mem ? s_test_ops.write_mem(addr, buf, len) : -1;
}
static int plat_phys_read(uint32_t pa, void *out_buf, size_t len)
{
    return s_test_ops.phys_read ? s_test_ops.phys_read(pa, out_buf, len) : -1;
}
static int plat_phys_write(uint32_t pa, const void *buf, size_t len)
{
    return s_test_ops.phys_write ? s_test_ops.phys_write(pa, buf, len) : -1;
}
static int plat_backup_read(uint32_t bkid, void *buf)
{
    return s_test_ops.backup_read ? s_test_ops.backup_read(bkid, buf) : -1;
}
static void plat_log(const char *msg)
{
    if (s_test_ops.log) s_test_ops.log(msg);
}
#else
static uintptr_t plat_find_base(const char *soname) { return zvp_hal_find_module_base(soname); }
static int plat_read_mem(uintptr_t addr, void *out_buf, size_t len) { return zvp_hal_read_mem(addr, out_buf, len); }
static int plat_write_mem(uintptr_t addr, const void *buf, size_t len) { return zvp_hal_write_mem(addr, buf, len); }
static int plat_phys_read(uint32_t pa, void *out_buf, size_t len) { return zvp_hal_phys_read(pa, out_buf, len); }
static int plat_phys_write(uint32_t pa, const void *buf, size_t len) { return zvp_hal_phys_write(pa, buf, len); }
static int plat_backup_read(uint32_t bkid, void *buf)
{
    /* 优先与 thinFaceData 原厂完全一致的 AvbbcBackup::Read1ByteEmPh（0=成功，非0=失败）；
     * 回退 Backup_read（返回读取字节数 >0 为成功，负数为失败）。 */
    static int (*s_fn_read1_emph)(uint32_t, uint8_t *) = NULL;
    static bool s_sym_probed = false;
    if (!s_sym_probed) {
        s_sym_probed = true;
        s_fn_read1_emph = (int (*)(uint32_t, uint8_t *))
            zvp_hal_find_sym("_ZN11AvbbcBackup9Read1ByteEmPh", "libBizFw.so");
    }
    if (s_fn_read1_emph) {
        return s_fn_read1_emph(bkid, (uint8_t *)buf) == 0 ? 0 : -1;
    }
    int rc = zvp_hal_backup_read(bkid, buf);
    return (rc >= 0) ? 0 : rc;
}
static void plat_log(const char *msg) { zvp_logf("%s", msg); }
#endif

static bool bk_should_log(bk_hook_id_t id, uint64_t min_gap_ms)
{
    uint64_t now = 0;
#if defined(ZVP_HOST_TEST)
    now = (uint64_t)(s_last_log_ms[id] + min_gap_ms); /* 单测中默认放行每次状态变化 */
#else
    now = zvp_monotonic_ms();
    if (s_last_log_ms[id] != 0u && (now - s_last_log_ms[id]) < min_gap_ms) {
        return false;
    }
#endif
    s_last_log_ms[id] = (uint64_t)now;
    return true;
}

/* ============================================================================
 * 纯逻辑辅助函数
 * ========================================================================== */

/* CamMsgConv SoftSkin 映射（0xb171c4 实测）：
 *   指令 `tbb [pc, r3]` 位于 0xb17206..0xb17209，表首地址 = 0xb1720a，字节 {2, 5, 7, 9}，
 *   TBB 基址 PC = 0xb17206 + 4 = 0xb1720a，四路目标：
 *     0x185 -> tbl[0]=2 -> 0xb1720e: movs r0,#0 ; strb r0,[r4,#8]  => out[8]=0 (OFF)
 *     0x186 -> tbl[1]=5 -> 0xb17214: movs r3,#1 ; b 0xb1721e     => out[8]=1 (LOW)
 *     0x187 -> tbl[2]=7 -> 0xb17218: movs r3,#2 ; b 0xb1721e     => out[8]=2 (MID)
 *     0x188 -> tbl[3]=9 -> 0xb1721c: movs r3,#3 ; strb r3,[r4,#8] => out[8]=3 (HIGH)
 *   越界值跳转 0xb17224 记录错误并返回 4。
 */
uint8_t zvp_beauty_softskin_tbb_level(uint32_t value_id, bool *ok)
{
    if (value_id >= 0x185u && value_id <= 0x188u) {
        if (ok) *ok = true;
        return (uint8_t)(value_id - 0x185u);
    }
    if (ok) *ok = false;
    return 0u;
}

/* 瘦脸阈值 minDim：
 * 实机反汇编 0x1a2030..0x1a204c：
 *   th = BK 值；cbz th -> minW=minH=0；否则 bl 0xe49ef8（整数除法 r0/r1）：
 *     r0 = frameW, r1 = th -> minW = frameW / th
 *     r0 = frameH, r1 = th -> minH = frameH / th
 *   随后 0x1a1f94 判定 `face.w >= minW && face.h >= minH`（face rect +4/+6 为宽高）。
 * 注意：此处按精确指令 `udiv`（0xe49ef8 首段 cmp r1,#0 -> 软件整数除法）计算 frame_dim / th。 */
uint16_t zvp_beauty_thin_min_dim(uint16_t frame_dim, uint8_t th)
{
    if (th == 0u) {
        return 0u;
    }
    return (uint16_t)(frame_dim / (uint16_t)th);
}

void zvp_beauty_list_to_sdf_offsets(const uint8_t list[14], uint8_t sdf[76])
{
    if (!list || !sdf) return;
    sdf[0x20] = list[0];
    for (unsigned i = 1u; i < 14u; ++i) {
        sdf[0x21u + i] = list[i]; /* i=1 -> 0x22 ... i=13 -> 0x2e */
    }
}

void zvp_beauty_format_list_summary(const uint8_t list[14], char *buf, size_t cap)
{
    if (!buf || cap == 0u) return;
    if (!list) {
        snprintf(buf, cap, "--");
        return;
    }
    /* list: [0]=optLv, [1..3]=smooth(mod,type,lv), [4..6]=tone(mod,type,lv),
     *       [7..9]=found(R,G,B), [10]=teeth, [11]=eyeEnh, [12]=eyeEnlar, [13]=deflash */
    snprintf(buf, cap,
             "磨%d/%d 肤%d/%d 底%d/%d/%d 齿%d 眼%d/%d 光%d",
             list[2], list[3], list[5], list[6],
             list[7], list[8], list[9],
             list[10], list[11], list[12], list[13]);
}

/* ============================================================================
 * 解析 40B 人脸记录（精确对应 0x1a216c..0x1a2268）
 * ========================================================================== */
static void bk_parse_faces_locked(const uint8_t *inFaces, const uint8_t *flags)
{
    if (!inFaces) return;
    uint16_t fw = bk_rd16(inFaces + 0);
    uint16_t fh = bk_rd16(inFaces + 2);
    uint8_t cnt = inFaces[4];
    if (cnt > ZVP_BEAUTY_MAX_FACES) cnt = ZVP_BEAUTY_MAX_FACES;

    s_snap.frame_w = fw;
    s_snap.frame_h = fh;
    s_snap.thin_raw_count = cnt;
    s_snap.last_face_count = cnt;

    for (uint8_t i = 0; i < cnt; ++i) {
        const uint8_t *rec = inFaces + 8u + (size_t)i * ZVP_BEAUTY_FACE_REC_BYTES;
        zvp_beauty_face_info_t *f = &s_snap.faces[i];
        f->x   = bk_rd16(rec + 0);
        f->y   = bk_rd16(rec + 2);
        f->w   = bk_rd16(rec + 4);
        f->h   = bk_rd16(rec + 6);
        f->lex = bk_rd16(rec + 8);
        f->ley = bk_rd16(rec + 10);
        f->lew = bk_rd16(rec + 12);
        f->leh = bk_rd16(rec + 14);
        f->rex = bk_rd16(rec + 16);
        f->rey = bk_rd16(rec + 18);
        f->rew = bk_rd16(rec + 20);
        f->reh = bk_rd16(rec + 22);
        f->lx  = bk_rd16(rec + 24);
        f->ly  = bk_rd16(rec + 26);
        f->lw  = bk_rd16(rec + 28);
        f->lh  = bk_rd16(rec + 30);
        f->roll = bk_rd16(rec + 32);
        f->yaw  = bk_rd16(rec + 34);
        f->is_eye  = rec[36];
        f->is_lips = rec[37];
        f->thin_flag = flags ? flags[i] : 0u;
        s_snap.thin_flags[i] = f->thin_flag;
    }
    for (uint8_t i = cnt; i < ZVP_BEAUTY_MAX_FACES; ++i) {
        memset(&s_snap.faces[i], 0, sizeof(s_snap.faces[i]));
        s_snap.thin_flags[i] = 0u;
    }
}

/* ============================================================================
 * Hook 核心逻辑（与 trampoline 解耦，主机单测可直接驱动）
 * ========================================================================== */

static int bk_impl_begin(void *self)
{
    uint8_t local_list[14];
    uint8_t local_face_id = 0;
    uint32_t diag_st = 0u;
    uint32_t diag_p14 = 0u;
    uint32_t diag_p54 = 0u;
    uint32_t diag_p58 = 0u;
    (void)diag_p14;
    (void)diag_p54;
    (void)diag_p58;
    uint32_t diag_fcnt = 0xffffffffu;
    uint8_t  diag_b5c = 0u;
    uint8_t  diag_b5d = 0u;
#if defined(ZVP_HOST_TEST)
    int rc = s_stub_begin ? s_stub_begin(self) : 0;
    if (self) {
        const uint8_t *p = (const uint8_t *)self;
        local_face_id = p[0x5e];
        memcpy(local_list, p + 0x5f, 14);
    } else {
        memset(local_list, 0, sizeof(local_list));
    }
#else
    int rc = zvp_beauty_orig_begin(self);
    memset(local_list, 0, sizeof(local_list));
    if (self) {
        const uint8_t *p = (const uint8_t *)self;
        memcpy(&local_face_id, p + 0x5e, 1);
        memcpy(local_list, p + 0x5f, 14);
        memcpy(&diag_st, p + 0x50, 4);
        memcpy(&diag_p14, p + 0x14, 4);
        memcpy(&diag_p54, p + 0x54, 4);
        memcpy(&diag_p58, p + 0x58, 4);
        diag_b5c = p[0x5c];
        diag_b5d = p[0x5d];
        if (diag_p54 > 0x10000u) {
            diag_fcnt = (uint32_t)(*(const uint8_t *)((uintptr_t)diag_p54 + 0x0cu));
        }
    }
#endif

    __atomic_add_fetch(&s_snap.call_counts[BK_HOOK_BEGIN], 1u, __ATOMIC_RELAXED);
    if (diag_fcnt != 0xffffffffu) {
        s_last_begin_fc = (int)diag_fcnt;
    }
    bool changed = (!s_snap.has_list || s_snap.face_id != local_face_id ||
                    memcmp(s_snap.last_list, local_list, 14) != 0);
    memcpy(s_snap.last_list, local_list, 14);
    s_snap.face_id = local_face_id;
    s_snap.has_list = true;
    if (changed) {
        s_snap.list_seq++;
    }

    if (bk_should_log(BK_HOOK_BEGIN, 120u)) {
        char line[384];
        snprintf(line, sizeof(line),
                 "[beauty] list fid=%u rc=%d st=0x%x fc=%d b5c=%u b5d=%u p14=0x%x p54=0x%x p58=0x%x: "
                 "%02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x",
                 (unsigned)local_face_id, rc, (unsigned)diag_st,
                 (diag_fcnt == 0xffffffffu) ? -1 : (int)diag_fcnt,
                 (unsigned)diag_b5c, (unsigned)diag_b5d,
                 (unsigned)diag_p14, (unsigned)diag_p54, (unsigned)diag_p58,
                 local_list[0], local_list[1], local_list[2], local_list[3],
                 local_list[4], local_list[5], local_list[6], local_list[7],
                 local_list[8], local_list[9], local_list[10], local_list[11],
                 local_list[12], local_list[13]);
        plat_log(line);
    }
    return rc;
}

static int bk_impl_pack76(void *self, uint8_t *out76)
{
#if defined(ZVP_HOST_TEST)
    int rc = s_stub_pack76 ? s_stub_pack76(self, out76) : 0;
#else
    int rc = zvp_beauty_orig_pack76(self, out76);
#endif
    __atomic_add_fetch(&s_snap.call_counts[BK_HOOK_PACK76], 1u, __ATOMIC_RELAXED);

    uint8_t copy76[ZVP_BEAUTY_SDF_LEN];
    if (out76) memcpy(copy76, out76, ZVP_BEAUTY_SDF_LEN);
    else memset(copy76, 0, sizeof(copy76));

    bool applied = false;
    /* 可选实验覆盖：在 76B 打包完成后、发送 SDF 消息前替换参数区（不写 Backup） */
    if (s_snap.static_override_on && out76) {
        uint8_t ovr[14];
        memcpy(ovr, s_snap.static_override_list, 14);
        out76[0x20] = ovr[0];
        for (unsigned i = 1u; i < 14u; ++i) {
            out76[0x21u + i] = ovr[i];
        }
        memcpy(copy76, out76, ZVP_BEAUTY_SDF_LEN);
        applied = true;
        __atomic_fetch_add(&s_snap.sdf_seq, 1u, __ATOMIC_RELAXED);
    }

    memcpy(s_snap.last_sdf, copy76, ZVP_BEAUTY_SDF_LEN);
    s_snap.has_sdf = true;
    s_snap.sdf_applied_override = applied;
    if (!applied) {
        if (!s_prev_sdf_valid || memcmp(s_prev_sdf_seen, copy76, ZVP_BEAUTY_SDF_LEN) != 0) {
            memcpy(s_prev_sdf_seen, copy76, ZVP_BEAUTY_SDF_LEN);
            s_prev_sdf_valid = true;
            s_snap.sdf_seq++;
        }
    }

    bool log_chg = (!s_has_logged_sdf ||
                    memcmp(s_last_logged_sdf, copy76, ZVP_BEAUTY_SDF_LEN) != 0);
    if (log_chg && bk_should_log(BK_HOOK_PACK76, 150u)) {
        memcpy(s_last_logged_sdf, copy76, ZVP_BEAUTY_SDF_LEN);
        s_has_logged_sdf = true;
        char line[200];
        snprintf(line, sizeof(line),
                 "[beauty] sdf rc=%d ovr=%d p=%02x,%02x..%02x..%02x,%02x,%02x face=%u,%u,%u,%u ang=%u,%u",
                 rc, applied ? 1 : 0,
                 copy76[0x20], copy76[0x22], copy76[0x25], copy76[0x28],
                 copy76[0x2b], copy76[0x2e],
                 (unsigned)bk_rd16(copy76 + 0x30), (unsigned)bk_rd16(copy76 + 0x32),
                 (unsigned)bk_rd16(copy76 + 0x34), (unsigned)bk_rd16(copy76 + 0x36),
                 (unsigned)bk_rd16(copy76 + 0x38), (unsigned)bk_rd16(copy76 + 0x3a));
        plat_log(line);
        /* 再补一行完整 14B 参数映射，保证所有字节不丢精度 */
        uint8_t l14[14];
        l14[0] = copy76[0x20];
        for (unsigned i = 1u; i < 14u; ++i) l14[i] = copy76[0x21u + i];
        char l2[128];
        snprintf(l2, sizeof(l2),
                 "[beauty] sdf14: %u %u %u %u %u %u %u %u %u %u %u %u %u %u",
                 l14[0], l14[1], l14[2], l14[3], l14[4], l14[5], l14[6],
                 l14[7], l14[8], l14[9], l14[10], l14[11], l14[12], l14[13]);
        plat_log(l2);
    }
    return rc;
}

static void bk_impl_pin_param(void *self, uint8_t *out76, const uint8_t *faceInfo)
{
#if defined(ZVP_HOST_TEST)
    if (s_stub_pin_param) s_stub_pin_param(self, out76, faceInfo);
#else
    zvp_beauty_orig_pin_param(self, out76, faceInfo);
#endif
    __atomic_add_fetch(&s_snap.call_counts[BK_HOOK_PIN_PARAM], 1u, __ATOMIC_RELAXED);
    if (out76) {
        memcpy(s_snap.last_pin_sdf, out76, ZVP_BEAUTY_SDF_LEN);
        s_snap.last_pin_list[0] = out76[0x20];
        for (unsigned i = 1u; i < 14u; ++i) {
            s_snap.last_pin_list[i] = out76[0x21u + i];
        }
        s_snap.has_pin_sdf = true;
        s_snap.pin_seq++;
    }
}

static uint8_t bk_impl_thin(void *self, const uint8_t *inFaces, uint8_t *outFlags)
{
#if defined(ZVP_HOST_TEST)
    uint8_t rc = s_stub_thin ? s_stub_thin(self, inFaces, outFlags) : 0u;
#else
    uint8_t rc = zvp_beauty_orig_thin(self, inFaces, outFlags);
#endif
    __atomic_add_fetch(&s_snap.call_counts[BK_HOOK_THIN], 1u, __ATOMIC_RELAXED);

    uint8_t local_flags[ZVP_BEAUTY_MAX_FACES];
    memset(local_flags, 0, sizeof(local_flags));
    if (outFlags) memcpy(local_flags, outFlags, ZVP_BEAUTY_MAX_FACES);

    uint16_t fw = inFaces ? bk_rd16(inFaces) : 0u;
    uint16_t fh = inFaces ? bk_rd16(inFaces + 2) : 0u;
    uint8_t raw_cnt = inFaces ? inFaces[4] : 0u;
    if (raw_cnt > 8u) raw_cnt = 8u;

    bk_parse_faces_locked(inFaces, local_flags);
    s_snap.thin_flagged_count = rc;
    s_snap.has_thin = true;
    s_snap.thin_seq++;

    /* 与原厂同公式：th = fallback(10)，除非 BK 覆盖（原厂内部从 BK 读，读不到回退 10；
     * 这里在快照中显示原厂标志与按 BK/10 估算的 minWH 供对照） */
    uint8_t th = (s_snap.thin_th_bk_rc == 0)
                     ? s_snap.thin_th_bk : (uint8_t)ZVP_BEAUTY_THIN_DEFAULT_TH;
    uint16_t mw = zvp_beauty_thin_min_dim(fw, th);
    uint16_t mh = zvp_beauty_thin_min_dim(fh, th);
    s_snap.thin_min_w = mw;
    s_snap.thin_min_h = mh;

    if (bk_should_log(BK_HOOK_THIN, 1000u) && (raw_cnt > 0u || s_snap.call_counts[BK_HOOK_THIN] <= 2u)) {
        char line[200];
        snprintf(line, sizeof(line),
                 "[beauty] thin frame=%ux%u n=%u hit=%u th~%u min=%ux%u flg=%u%u%u%u%u%u%u%u",
                 fw, fh, raw_cnt, (unsigned)rc, (unsigned)th, mw, mh,
                 local_flags[0], local_flags[1], local_flags[2], local_flags[3],
                 local_flags[4], local_flags[5], local_flags[6], local_flags[7]);
        plat_log(line);
    }
    return rc;
}

static int bk_impl_ss_conv(const void *objMsg, uint8_t *out9, uint32_t ch)
{
#if defined(ZVP_HOST_TEST)
    int rc = s_stub_ss_conv ? s_stub_ss_conv(objMsg, out9, ch) : 4;
#else
    int rc = zvp_beauty_orig_ss_conv(objMsg, out9, ch);
#endif
    __atomic_add_fetch(&s_snap.call_counts[BK_HOOK_SS_CONV], 1u, __ATOMIC_RELAXED);

    uint8_t pkt[9];
    memset(pkt, 0, sizeof(pkt));
    if (out9) memcpy(pkt, out9, 9);

    uint8_t orig_level = pkt[8];
    bool ovr = false;
    if (rc == 0 && s_snap.ss_override_on && s_snap.ss_override_level <= 3u && out9) {
        out9[8] = s_snap.ss_override_level;
        pkt[8] = out9[8];
        ovr = true;
    }

    memcpy(s_snap.ss_last_pkt, pkt, 9);
    s_snap.ss_last_level = orig_level;
    s_snap.ss_last_rc = rc;
    s_snap.has_ss = true;
    s_snap.ss_seq++;

    if (!s_last_logged_ss_valid || memcmp(s_last_logged_ss_pkt, pkt, 9) != 0) {
        memcpy(s_last_logged_ss_pkt, pkt, 9);
        s_last_logged_ss_valid = true;
        char line[160];
        snprintf(line, sizeof(line),
                 "[beauty] ss_conv rc=%d ch=0x%x pkt=%02x %02x %02x %02x %02x %02x %02x %02x lvl=%u ovr=%d",
                 rc, (unsigned)ch,
                 pkt[0], pkt[1], pkt[2], pkt[3], pkt[4], pkt[5], pkt[6], pkt[7],
                 (unsigned)pkt[8], ovr ? 1 : 0);
        plat_log(line);
    }
    return rc;
}

/* ============================================================================
 * 对外包装函数（实机由 libObj 内联分支跳入；跳板调原函数）
 * ========================================================================== */
__attribute__((visibility("hidden"))) int zvp_beauty_hook_begin(void *self)
{
    return bk_impl_begin(self);
}
__attribute__((visibility("hidden"))) int zvp_beauty_hook_pack76(void *self, uint8_t *out76)
{
    return bk_impl_pack76(self, out76);
}
__attribute__((visibility("hidden"))) void zvp_beauty_hook_pin_param(void *self, uint8_t *out76, const uint8_t *faceInfo)
{
    bk_impl_pin_param(self, out76, faceInfo);
}
__attribute__((visibility("hidden"))) uint8_t zvp_beauty_hook_thin(void *self, const uint8_t *inFaces, uint8_t *outFlags)
{
    return bk_impl_thin(self, inFaces, outFlags);
}
__attribute__((visibility("hidden"))) int zvp_beauty_hook_ss_conv(const void *objMsg, uint8_t *out9, uint32_t ch)
{
    return bk_impl_ss_conv(objMsg, out9, ch);
}

#if !defined(ZVP_HOST_TEST)
__attribute__((visibility("hidden"))) int zvp_beauty_hook_cmp(void *self, void *msg)
{
    int rc = zvp_beauty_orig_cmp(self, msg);
    uint32_t st = 0u;
    if (self) {
        memcpy(&st, (const uint8_t *)self + 0x50, 4u);
    }
    uint32_t c = __atomic_add_fetch(&s_diag_cmp_cnt, 1u, __ATOMIC_RELAXED);
    char line[128];
    snprintf(line, sizeof(line), "[beauty] cmp #%u rc=%d st=0x%x", (unsigned)c, rc, (unsigned)st);
    plat_log(line);
    return rc;
}

__attribute__((visibility("hidden"))) int zvp_beauty_hook_layout(void *self)
{
    int rc = zvp_beauty_orig_layout(self);
    uint32_t c = __atomic_add_fetch(&s_diag_layout_cnt, 1u, __ATOMIC_RELAXED);
    char line[128];
    snprintf(line, sizeof(line), "[beauty] layout #%u rc=%d", (unsigned)c, rc);
    plat_log(line);
    return rc;
}
#endif

#if defined(ZVP_HOST_TEST)
int      zvp_beauty_test_call_begin(void *self) { return bk_impl_begin(self); }
int      zvp_beauty_test_call_pack76(void *self, uint8_t *out76) { return bk_impl_pack76(self, out76); }
void     zvp_beauty_test_call_pin_param(void *self, uint8_t *out76, const uint8_t *faceInfo) { bk_impl_pin_param(self, out76, faceInfo); }
uint8_t  zvp_beauty_test_call_thin(void *self, const uint8_t *inFaces, uint8_t *outFlags) { return bk_impl_thin(self, inFaces, outFlags); }
int      zvp_beauty_test_call_ss_conv(const void *objMsg, uint8_t *out9, uint32_t ch) { return bk_impl_ss_conv(objMsg, out9, ch); }
#endif

/* ============================================================================
 * 安装 / 卸载（8 字节精确补丁：ldr.w pc, [pc, #0] + .word hook|1）
 * ========================================================================== */
static void bk_encode_branch8(uint8_t out[8], uintptr_t fn)
{
    uint32_t tgt = (uint32_t)fn | 1u;
    out[0] = 0xDFu;
    out[1] = 0xF8u;
    out[2] = 0x00u;
    out[3] = 0xF0u;
    bk_wr32(out + 4, tgt);
}

static void bk_refresh_bk_cache(void)
{
    uint8_t th = 0u;
    int rc = plat_backup_read(ZVP_BKID_BEAUTY_THIN_FACE_TH, &th);
    s_snap.thin_th_bk_rc = rc;
    if (rc == 0) {
        s_snap.thin_th_bk = th;
    }
}

int zvp_beauty_probe_init(void)
{
    if (s_snap.hook_installed) {
        return 0;
    }
    uintptr_t base = plat_find_base("libObj.so");
    if (!base) {
        plat_log("[beauty] 跳过探针安装: libObj.so 未加载");
        return -1;
    }
    s_lib_base = (uint32_t)base;

    uint8_t cur[BK_HOOK_COUNT][8];
    for (int i = 0; i < BK_HOOK_COUNT; ++i) {
        uintptr_t addr = base + k_sites[i].off;
        if ((addr & 3u) != 0u || plat_read_mem(addr, cur[i], 8u) != 0) {
            plat_log("[beauty] 读取序言失败，拒绝安装");
            return -2;
        }
        if (memcmp(cur[i], k_sites[i].prologue, 8u) != 0) {
            char msg[128];
            snprintf(msg, sizeof(msg),
                     "[beauty] 序言失配 site=%s off=0x%x (%02x%02x %02x%02x)，fail-closed",
                     k_sites[i].tag, (unsigned)k_sites[i].off,
                     cur[i][0], cur[i][1], cur[i][2], cur[i][3]);
            plat_log(msg);
            return -3;
        }
    }

#if !defined(ZVP_HOST_TEST)
    /* 写入 resume 槽 = target + 8 | 1（Thumb 状态） */
    uint32_t r0 = (uint32_t)(base + k_sites[BK_HOOK_BEGIN].off + 8u) | 1u;
    uint32_t r1 = (uint32_t)(base + k_sites[BK_HOOK_PACK76].off + 8u) | 1u;
    uint32_t r2 = (uint32_t)(base + k_sites[BK_HOOK_PIN_PARAM].off + 8u) | 1u;
    uint32_t r3 = (uint32_t)(base + k_sites[BK_HOOK_THIN].off + 8u) | 1u;
    uint32_t r4 = (uint32_t)(base + k_sites[BK_HOOK_SS_CONV].off + 8u) | 1u;
    if (zvp_hal_write_mem((uintptr_t)&zvp_beauty_resume_begin, &r0, 4u) != 0 ||
        zvp_hal_write_mem((uintptr_t)&zvp_beauty_resume_pack76, &r1, 4u) != 0 ||
        zvp_hal_write_mem((uintptr_t)&zvp_beauty_resume_pin_param, &r2, 4u) != 0 ||
        zvp_hal_write_mem((uintptr_t)&zvp_beauty_resume_thin, &r3, 4u) != 0 ||
        zvp_hal_write_mem((uintptr_t)&zvp_beauty_resume_ss_conv, &r4, 4u) != 0) {
        plat_log("[beauty] resume 槽写入失败，拒绝安装");
        return -4;
    }
#endif

    const void *fns[BK_HOOK_COUNT] = {
        (const void *)&zvp_beauty_hook_begin,
        (const void *)&zvp_beauty_hook_pack76,
        (const void *)&zvp_beauty_hook_pin_param,
        (const void *)&zvp_beauty_hook_thin,
        (const void *)&zvp_beauty_hook_ss_conv,
    };

    uint8_t mask = 0u;
    for (int i = 0; i < BK_HOOK_COUNT; ++i) {
        uint8_t br[8];
        bk_encode_branch8(br, (uintptr_t)fns[i]);
        uintptr_t addr = base + k_sites[i].off;
        if (plat_write_mem(addr, br, 8u) != 0) {
            /* 回滚已写入的位点 */
            for (int j = 0; j < i; ++j) {
                (void)plat_write_mem(base + k_sites[j].off, k_sites[j].prologue, 8u);
            }
            plat_log("[beauty] 内联补丁写入失败，已回滚全部位点");
            return -5;
        }
        mask |= (uint8_t)(1u << i);
    }

    __sync_synchronize();
    s_snap.lib_base = (uint32_t)base;
    s_snap.hook_mask = mask;
    s_snap.hook_installed = true;

#if !defined(ZVP_HOST_TEST)
    /* 附加只读诊断钩子：观察 DSP 回包 checkBeautyEffectCmp 与 execLayoutAndDeliver */
    {
        uint8_t pro[8];
        uintptr_t a_cmp = base + ZVP_BEAUTY_OFF_CMP_EXEC;
        if (plat_read_mem(a_cmp, pro, 8u) == 0 && memcmp(pro, k_pro_cmp, 8u) == 0) {
            uint32_t r_cmp = (uint32_t)(a_cmp + 8u) | 1u;
            uint8_t br[8];
            bk_encode_branch8(br, (uintptr_t)&zvp_beauty_hook_cmp);
            if (zvp_hal_write_mem((uintptr_t)&zvp_beauty_resume_cmp, &r_cmp, 4u) == 0 &&
                plat_write_mem(a_cmp, br, 8u) == 0) {
                s_diag_cmp_hooked = true;
            }
        }
        uintptr_t a_lay = base + ZVP_BEAUTY_OFF_LAYOUT_DELIVER;
        if (plat_read_mem(a_lay, pro, 8u) == 0 && memcmp(pro, k_pro_layout, 8u) == 0) {
            uint32_t r_lay = (uint32_t)(a_lay + 8u) | 1u;
            uint8_t br[8];
            bk_encode_branch8(br, (uintptr_t)&zvp_beauty_hook_layout);
            if (zvp_hal_write_mem((uintptr_t)&zvp_beauty_resume_layout, &r_lay, 4u) == 0 &&
                plat_write_mem(a_lay, br, 8u) == 0) {
                s_diag_layout_hooked = true;
            }
        }
    }
#endif

    /* 默认覆盖列表取原厂构造默认值 [2,1,1,0,1,5,0,0,0,0,0,0,0,0]，方便用户手动开启后微调 */
    static const uint8_t k_def_list[14] = { 2, 1, 1, 0, 1, 5, 0, 0, 0, 0, 0, 0, 0, 0 };
    memcpy(s_snap.static_override_list, k_def_list, 14);
    s_snap.ss_override_level = 3u;

    bk_refresh_bk_cache();
    s_snap.thin_th_fallback = ZVP_BEAUTY_THIN_DEFAULT_TH;

    {
        char msg[160];
        snprintf(msg, sizeof(msg),
                 "[beauty] 只读探针激活成功 libObj=0x%x mask=0x%x bk350045(th)=%u(rc=%d)",
                 (unsigned)base, (unsigned)mask,
                 (unsigned)s_snap.thin_th_bk, s_snap.thin_th_bk_rc);
        plat_log(msg);
    }
    return 0;
}

bool zvp_beauty_probe_is_hooked(void)
{
    return s_snap.hook_installed;
}

uint8_t zvp_beauty_probe_hook_mask(void)
{
    return s_snap.hook_mask;
}

void zvp_beauty_probe_uninstall(void)
{
    s_snap.ss_override_on = false;
    s_snap.static_override_on = false;
    __sync_synchronize();

    if (!s_snap.hook_installed || !s_lib_base) {
        return;
    }
    for (int i = 0; i < BK_HOOK_COUNT; ++i) {
        if (s_snap.hook_mask & (1u << i)) {
            uintptr_t addr = (uintptr_t)(s_lib_base + k_sites[i].off);
            uint8_t cur[8];
            /* 仅当当前字节仍是我们的跳板时才恢复，避免覆盖第三方后续补丁 */
            uint8_t want[8];
            bk_encode_branch8(want, (uintptr_t)(
                i == 0 ? (const void *)&zvp_beauty_hook_begin :
                i == 1 ? (const void *)&zvp_beauty_hook_pack76 :
                i == 2 ? (const void *)&zvp_beauty_hook_pin_param :
                i == 3 ? (const void *)&zvp_beauty_hook_thin :
                         (const void *)&zvp_beauty_hook_ss_conv));
            if (plat_read_mem(addr, cur, 8u) == 0 && memcmp(cur, want, 8u) == 0) {
                (void)plat_write_mem(addr, k_sites[i].prologue, 8u);
            }
        }
    }
    __sync_synchronize();
#if !defined(ZVP_HOST_TEST)
    if (s_diag_cmp_hooked) {
        uintptr_t a = (uintptr_t)(s_lib_base + ZVP_BEAUTY_OFF_CMP_EXEC);
        uint8_t cur[8], want[8];
        bk_encode_branch8(want, (uintptr_t)&zvp_beauty_hook_cmp);
        if (plat_read_mem(a, cur, 8u) == 0 && memcmp(cur, want, 8u) == 0) {
            (void)plat_write_mem(a, k_pro_cmp, 8u);
        }
        s_diag_cmp_hooked = false;
    }
    if (s_diag_layout_hooked) {
        uintptr_t a = (uintptr_t)(s_lib_base + ZVP_BEAUTY_OFF_LAYOUT_DELIVER);
        uint8_t cur[8], want[8];
        bk_encode_branch8(want, (uintptr_t)&zvp_beauty_hook_layout);
        if (plat_read_mem(a, cur, 8u) == 0 && memcmp(cur, want, 8u) == 0) {
            (void)plat_write_mem(a, k_pro_layout, 8u);
        }
        s_diag_layout_hooked = false;
    }
#endif
    /* 注意：resume 槽保持原值，供仍在途中的 wrapper 安全返回原函数 +8 */
    s_snap.hook_mask = 0u;
    s_snap.hook_installed = false;
    plat_log("[beauty] 探针 Hook 已卸载并还原原序言");
}

void zvp_beauty_probe_set_auto_install(bool enabled)
{
    s_auto_install = enabled;
}

bool zvp_beauty_probe_get_auto_install(void)
{
    return s_auto_install;
}

void zvp_beauty_probe_refresh_physical(void)
{
    bk_refresh_bk_cache();
    s_snap.thin_th_fallback = ZVP_BEAUTY_THIN_DEFAULT_TH;

    uint32_t lvl = 0u;
    if (plat_phys_read(ZVP_BEAUTY_PA_AVCAM_SS_LEVEL, &lvl, sizeof(lvl)) == 0) {
        s_snap.avcam_ss_level = lvl;
        s_snap.avcam_ss_valid = true;
    } else {
        s_snap.avcam_ss_valid = false;
    }

    uint8_t sm[8];
    if (plat_phys_read(ZVP_BEAUTY_PA_SMOOTH_BASE + 0x56u, sm, sizeof(sm)) == 0) {
        memcpy(s_snap.smooth_src, sm, sizeof(sm));
        s_snap.smooth_src_valid = true;
    } else {
        s_snap.smooth_src_valid = false;
    }
}

bool zvp_beauty_probe_tick(uint64_t now_ms, bool menu_visible)
{
    bk_stock_exec_tick(now_ms);

    /* 自动补挂：开机早期 libObj.so 尚未就绪或短暂安装失败时，每 2s 重试一次 */
    if (!s_snap.hook_installed && s_auto_install) {
        if (s_last_retry_ms == 0u || (now_ms - s_last_retry_ms) >= 2000u || now_ms < s_last_retry_ms) {
            s_last_retry_ms = now_ms;
            (void)zvp_beauty_probe_init();
        }
    }

    if (!menu_visible) {
        s_last_poll_ms = 0u;
        return false;
    }
    if (s_last_poll_ms != 0u && (now_ms - s_last_poll_ms) < 200u) {
        return false;
    }
    s_last_poll_ms = now_ms;
    zvp_beauty_probe_refresh_physical();
    return true;
}

void zvp_beauty_probe_get_snapshot(zvp_beauty_probe_snapshot_t *out)
{
    if (!out) return;
    uint32_t c0 = 0, c1 = 0;
    int guard = 0;
    /* seqlock-lite：通过 call_counts 总和奇偶变化检测写中冲突（短临界区） */
    do {
        c0 = s_snap.call_counts[0] + s_snap.call_counts[4] + s_snap.ss_seq + s_snap.thin_seq + s_snap.list_seq;
        memcpy(out, &s_snap, sizeof(*out));
        c1 = s_snap.call_counts[0] + s_snap.call_counts[4] + s_snap.ss_seq + s_snap.thin_seq + s_snap.list_seq;
    } while (c0 != c1 && ++guard < 8);
}

void zvp_beauty_probe_set_ss_override(bool on, uint8_t level)
{
    if (level > 3u) level = 3u;
    s_snap.ss_override_level = level;
    s_snap.ss_override_on = on;
    {
        char msg[96];
        snprintf(msg, sizeof(msg), "[beauty] SoftSkin override -> on=%d level=%u",
                 on ? 1 : 0, (unsigned)level);
        plat_log(msg);
    }
}

void zvp_beauty_probe_set_static_override(bool on)
{
    s_snap.static_override_on = on;
    {
        char msg[96];
        snprintf(msg, sizeof(msg), "[beauty] Static Beauty override -> on=%d", on ? 1 : 0);
        plat_log(msg);
    }
}

void zvp_beauty_probe_set_static_byte(unsigned idx, uint8_t val)
{
    if (idx >= ZVP_BEAUTY_LIST_LEN) return;
    s_snap.static_override_list[idx] = val;
}

void zvp_beauty_probe_clear_overrides(const char *reason)
{
    bool had = s_snap.ss_override_on || s_snap.static_override_on;
    s_snap.ss_override_on = false;
    s_snap.static_override_on = false;
    if (had) {
        char msg[128];
        snprintf(msg, sizeof(msg), "[beauty] overrides cleared (%s)",
                 reason ? reason : "?");
        plat_log(msg);
    }
}

/* ============================================================================
 * 直接向原厂 ModelBeautyEffect (model_id=0xf9) 发起静态美颜命令
 *
 * 调用序列（依据原厂 ViewBeautyEffect 与 ModelBeautyEffect 反汇编）：
 *   step1: requestModelExecute(0xf9, 0xf01,
 *            {0x12000001: 0(media), 0x11ffff08: 4, 0x11ffff09: 0, 0x104: 0})
 *          -> 内部 cmd 0x34 -> 0x43beb8 解析初始化参数并置 [this+0x10]=1
 *   step2: requestModelExecute(0xf9, 2, {0x105: 0, 0x106: face_id})
 *          -> 内部 cmd 0x1d -> 0x43966c 设置 faceId ([this+0x30])
 *   step3: requestModelExecute(0xf9, 4, {0x300..0x30d: list14[0..13]})
 *          -> 内部 cmd 0x1f -> 0x43ae4c 写入 14B 美颜列表 ([this+0x38..0x45])
 *   step4: getModelInfo(0xf9, 1..4) 回读校验并记录探针快照
 * ========================================================================== */
#if defined(ZVP_HOST_TEST)
static void bk_stock_exec_tick(uint64_t now_ms)
{
    (void)now_ms;
}
#else
typedef void *(*bk_fn_model_factory_t)(void *a0, void *a1);
typedef void *(*bk_fn_event_ctor_t)(void *self, unsigned long id, unsigned char a, unsigned char b);
typedef void  (*bk_fn_event_dtor_t)(void *self);
typedef void  (*bk_fn_event_add_t)(void *self, unsigned long key, void *param);
typedef void  (*bk_fn_slot_exec_t)(void *model_pb, uint32_t cmd);

static void    *s_beauty_pb = NULL;    /* ModelPbCommon* = complete_obj + 0x54 */
static uint32_t s_beauty_obj = 0u;     /* complete ModelBeautyEffect* */
static bk_fn_model_factory_t s_fn_beauty_factory = NULL;
static bk_fn_event_ctor_t    s_fn_event_ctor = NULL;
static bk_fn_event_dtor_t    s_fn_event_dtor = NULL;
static bk_fn_event_add_t     s_fn_event_add = NULL;
static bk_fn_slot_exec_t     s_fn_slot_exec = NULL;
static bk_fn_slot_exec_t     s_fn_slot_init = NULL;

static void bk_stock_read_obj_fields(uint32_t *out_flag10, uint32_t *out_face30,
                                     uint32_t *out_media20, uint8_t out14[14])
{
    if (out_flag10) *out_flag10 = 0u;
    if (out_face30) *out_face30 = 0u;
    if (out_media20) *out_media20 = 0u;
    if (out14) memset(out14, 0, 14u);
    if (!s_beauty_obj) {
        return;
    }
    const volatile uint8_t *obj = (const volatile uint8_t *)(uintptr_t)s_beauty_obj;
    if (out_flag10) *out_flag10 = (uint32_t)obj[0x10];
    if (out_face30) *out_face30 = (uint32_t)obj[0x30];
    if (out_media20) *out_media20 = *(const volatile uint32_t *)(obj + 0x20);
    if (out14) {
        for (unsigned i = 0u; i < 14u; ++i) {
            out14[i] = obj[0x38u + i];
        }
    }
}

static int bk_stock_ensure_model(void)
{
    if (s_beauty_pb) {
        return 0;
    }
    if (!s_lib_base) {
        s_lib_base = (uint32_t)plat_find_base("libObj.so");
    }
    if (!s_lib_base) {
        plat_log("[beauty] direct fail: libObj.so base not found");
        return -1;
    }
    if (!s_fn_beauty_factory) {
        s_fn_beauty_factory = (bk_fn_model_factory_t)
            zvp_hal_find_sym("ModelBeautyEffectToInstance", "/usr/lib/libObj.so");
        if (!s_fn_beauty_factory) {
            s_fn_beauty_factory = (bk_fn_model_factory_t)(uintptr_t)(s_lib_base + 0x43c645u);
        }
    }
    if (!s_fn_event_ctor) {
        s_fn_event_ctor = (bk_fn_event_ctor_t)
            zvp_hal_find_sym("_ZN5EventC1Emhh", "/usr/lib/libObj.so");
        if (!s_fn_event_ctor) {
            s_fn_event_ctor = (bk_fn_event_ctor_t)(uintptr_t)(s_lib_base + 0x8a01e9u);
        }
    }
    if (!s_fn_event_dtor) {
        s_fn_event_dtor = (bk_fn_event_dtor_t)
            zvp_hal_find_sym("_ZN5EventD1Ev", "/usr/lib/libObj.so");
        if (!s_fn_event_dtor) {
            s_fn_event_dtor = (bk_fn_event_dtor_t)(uintptr_t)(s_lib_base + 0x8a023fu);
        }
    }
    if (!s_fn_event_add) {
        s_fn_event_add = (bk_fn_event_add_t)
            zvp_hal_find_sym("_ZN5Event12addParameterEmP9ParamBase", "/usr/lib/libObj.so");
        if (!s_fn_event_add) {
            s_fn_event_add = (bk_fn_event_add_t)(uintptr_t)(s_lib_base + 0x112d65u);
        }
    }
    if (!s_fn_beauty_factory || !s_fn_event_ctor || !s_fn_event_dtor || !s_fn_event_add) {
        char msg[192];
        snprintf(msg, sizeof(msg),
                 "[beauty] direct syms missing: fac=%d ctor=%d dtor=%d add=%d base=0x%x",
                 s_fn_beauty_factory != NULL, s_fn_event_ctor != NULL,
                 s_fn_event_dtor != NULL, s_fn_event_add != NULL, (unsigned)s_lib_base);
        plat_log(msg);
        return -2;
    }

    void *pb = s_fn_beauty_factory(NULL, NULL);
    if (!pb) {
        plat_log("[beauty] direct fail: ModelBeautyEffectToInstance returned NULL");
        return -3;
    }
    uint32_t vptr = *(const volatile uint32_t *)pb;
    uint32_t expect_vptr = s_lib_base + 0x13ad940u;
    uint32_t obj = (uint32_t)(uintptr_t)pb - 0x54u;
    uint32_t main_vptr = *(const volatile uint32_t *)(uintptr_t)obj;
    uint32_t expect_main = s_lib_base + 0x13ad8ccu;
    uint32_t slot_init = *(const volatile uint32_t *)(uintptr_t)(vptr + 0x30u);
    uint32_t slot_exec = *(const volatile uint32_t *)(uintptr_t)(vptr + 0x44u);
    uint32_t want_slot_init = s_lib_base + 0x43d74du; /* thunk -> 0x43c05c */
    uint32_t want_slot_exec = s_lib_base + 0x43d725u; /* thunk -> 0x43d500 */
    {
        char msg[224];
        snprintf(msg, sizeof(msg),
                 "[beauty] direct create pb=0x%x obj=0x%x vptr_off=0x%x main_off=0x%x "
                 "s_init=0x%x s_exec=0x%x",
                 (unsigned)(uintptr_t)pb, (unsigned)obj,
                 (unsigned)(vptr - s_lib_base), (unsigned)(main_vptr - s_lib_base),
                 (unsigned)slot_init, (unsigned)slot_exec);
        plat_log(msg);
    }
    (void)expect_vptr;
    (void)expect_main;
    /* vtable 绝对地址因固件数据段略异（实测差 0x48），改按实际槽位 thunk 地址校验 */
    if (slot_init != want_slot_init || slot_exec != want_slot_exec) {
        char msg[160];
        snprintf(msg, sizeof(msg),
                 "[beauty] direct fail: slot thunk mismatch init=0x%x(want 0x%x) exec=0x%x(want 0x%x)",
                 (unsigned)slot_init, (unsigned)want_slot_init,
                 (unsigned)slot_exec, (unsigned)want_slot_exec);
        plat_log(msg);
        return -4;
    }
    s_fn_slot_init = (bk_fn_slot_exec_t)(uintptr_t)slot_init;
    s_fn_slot_exec = (bk_fn_slot_exec_t)(uintptr_t)slot_exec;

    /* 补齐 ModelManager 未加载路径下未写入的基础字段（保持内存安全） */
    volatile uint32_t *fields = (volatile uint32_t *)(uintptr_t)((uint32_t)(uintptr_t)pb + 0x14u);
    fields[0] = 0u;      /* +0x14 current Event* */
    fields[1] = 0xf9u;   /* +0x18 model_type */
    fields[2] = 0u;      /* +0x1c model instance id */
    fields[3] = 0u;      /* +0x20 ModelManager* (直连路径不依赖) */

    /* 调用原厂槽 12 (thunk -> 0x43c05c) 复位内部状态/注册事件过滤/恢复默认 14B 列表 */
    uint32_t tmp_out = 0u;
    s_fn_slot_init(pb, (uint32_t)(uintptr_t)&tmp_out);

    s_beauty_pb = pb;
    s_beauty_obj = obj;
    return 0;
}

static int bk_stock_call_cmd(uint32_t cmd, unsigned long ev_id,
                             const unsigned long *keys, const int *vals, size_t n_pairs)
{
    if (!s_beauty_pb || !s_fn_slot_exec) {
        return -1;
    }
    uint32_t ev[4] __attribute__((aligned(4)));
    memset(ev, 0, sizeof(ev));
    s_fn_event_ctor(ev, ev_id, 2u, 0u);
    for (size_t i = 0u; i < n_pairs; ++i) {
        void *p = zvp_bridge_clone_param_int(vals[i]);
        if (!p) {
            s_fn_event_dtor(ev);
            return -2;
        }
        s_fn_event_add(ev, keys[i], p);
    }
    volatile uint32_t *ev_field = (volatile uint32_t *)(uintptr_t)((uint32_t)(uintptr_t)s_beauty_pb + 0x14u);
    *ev_field = (uint32_t)(uintptr_t)ev;
    __sync_synchronize();
    s_fn_slot_exec(s_beauty_pb, cmd);
    __sync_synchronize();
    *ev_field = 0u;
    s_fn_event_dtor(ev);
    return 0;
}

static void bk_stock_exec_tick(uint64_t now_ms)
{
    if (!s_stock.active) {
        return;
    }
    if (now_ms < s_stock.next_ms) {
        return;
    }

    if (s_stock.next_step == 1) {
        s_stock.res.attempted = true;
        int mrc = bk_stock_ensure_model();
        s_stock.res.post_info1_found = (mrc == 0) ? 1 : 0;
        if (mrc != 0) {
            s_stock.res.init_rc = mrc;
            s_stock.res.done = true;
            s_stock.res.step = 4;
            s_stock.active = false;
            char msg[128];
            snprintf(msg, sizeof(msg), "[beauty] direct abort: create rc=%d", mrc);
            plat_log(msg);
            return;
        }

        /* 若当前回放态已进入 mode 6 且确认有人脸，跳过 cmd 0x0f 避免重复清脸，秒级生效 */
        bool need_mode6 = (!s_mode6_active || !s_mode6_fc_ok || !zvp_hal_is_playback_open());
        if (need_mode6) {
            /* 1) 内部命令 0x34: 初始化（原厂 0xf01 参数） */
            static const unsigned long init_keys[4] = { 0x12000001ul, 0x11ffff08ul, 0x11ffff09ul, 0x104ul };
            static const int init_vals[4] = { 0, 4, 0, 0 };
            int rc_init = bk_stock_call_cmd(0x34u, 0x12000000u | (0xf9u << 12) | 0xf01u,
                                            init_keys, init_vals, 4u);
            s_stock.res.init_rc = rc_init;

            /* 2) 内部命令 0x0f: 发送 ObjMsg(0x3900/0x3003, 0x1025=6) 切 OBJEFFECT 到 BeautyEffect 模式
             *    该模式会重置 BeautyEffectParameter 并向 0x2002 发送 0x2001/0x1011 触发图像送入/人脸检测 */
            typedef void *(*bk_fn_get_objif_t)(int id);
            bk_fn_get_objif_t fn_get_objif = (bk_fn_get_objif_t)(uintptr_t)(s_lib_base + 0x3c7507u);
            void *objif9 = fn_get_objif ? fn_get_objif(9) : NULL;
            int rc_mode = bk_stock_call_cmd(0x0fu, 0x12000000u | (0xf9u << 12) | 0xf02u, NULL, NULL, 0u);
            s_mode6_active = (rc_mode == 0);
            s_mode6_fc_ok = false;
            {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "[beauty] direct mode6 34=%d 0f=%d objif9=0x%x pb=%d | pre_counts=%u/%u/%u/%u/%u",
                         rc_init, rc_mode, (unsigned)(uintptr_t)objif9,
                         zvp_hal_is_playback_open() ? 1 : 0,
                         (unsigned)s_snap.call_counts[0], (unsigned)s_snap.call_counts[1],
                         (unsigned)s_snap.call_counts[2], (unsigned)s_snap.call_counts[3],
                         (unsigned)s_snap.call_counts[4]);
                plat_log(msg);
            }

            s_stock.res.step = 1;
            s_stock.next_step = 2;
            s_stock.next_ms = now_ms + 1200u;
            return;
        }

        s_stock.res.init_rc = 0;
        s_stock.res.step = 1;
        s_stock.next_step = 2;
        s_stock.next_ms = now_ms;
        return;
    }

    if (s_stock.next_step == 2) {
        s_last_begin_fc = -1;
        /* 3) 内部命令 0x1d: 设置 faceId（键 0x105=0, 0x106=face_id） */
        unsigned long face_keys[2] = { 0x105ul, 0x106ul };
        int face_vals[2] = { 0, (int)s_stock.face_id };
        int rc_face = bk_stock_call_cmd(0x1du, 0x12000000u | (0xf9u << 12) | 2u,
                                        face_keys, face_vals, 2u);
        s_stock.res.face_rc = rc_face;

        /* 4) 内部命令 0x1f: 写入 14B 美颜列表（键 0x300..0x30d） */
        unsigned long list_keys[ZVP_BEAUTY_LIST_LEN];
        int list_vals[ZVP_BEAUTY_LIST_LEN];
        for (unsigned i = 0u; i < ZVP_BEAUTY_LIST_LEN; ++i) {
            list_keys[i] = 0x300ul + i;
            list_vals[i] = (int)s_stock.list14[i];
        }
        int rc_list = bk_stock_call_cmd(0x1fu, 0x12000000u | (0xf9u << 12) | 4u,
                                        list_keys, list_vals, ZVP_BEAUTY_LIST_LEN);
        s_stock.res.list_rc = rc_list;

        uint32_t flag10 = 0u, face30 = 0u, media20 = 0u;
        uint8_t rb14[ZVP_BEAUTY_LIST_LEN];
        bk_stock_read_obj_fields(&flag10, &face30, &media20, rb14);
        int match = 0;
        char rb[160];
        size_t pos = 0u;
        rb[0] = '\0';
        for (unsigned i = 0u; i < ZVP_BEAUTY_LIST_LEN; ++i) {
            s_stock.res.post_list[i] = (int)rb14[i];
            if (rb14[i] == s_stock.list14[i]) match++;
            if (pos < sizeof(rb)) {
                int n = snprintf(rb + pos, sizeof(rb) - pos, "%s%u",
                                 (i == 0u) ? "" : " ", (unsigned)rb14[i]);
                if (n > 0) pos += (size_t)n;
            }
        }
        s_stock.res.post_val_101 = (int)flag10;
        s_stock.res.post_val_102 = (int)face30;
        s_stock.res.post_val_103 = (int)media20;
        s_stock.res.post_match_count = match;
        s_stock.res.post_info2_found = (flag10 == 1u) ? 1 : 0;
        s_stock.res.post_info3_found = (match == (int)ZVP_BEAUTY_LIST_LEN) ? 1 : 0;

        /* 5) 内部命令 0x1e: 发送 MWF ObjMsg(0x3900/0x301f) 给 OBJEFFECT */
        typedef void *(*bk_fn_get_objif_t)(int id);
        bk_fn_get_objif_t fn_get_objif = (bk_fn_get_objif_t)(uintptr_t)(s_lib_base + 0x3c7507u);
        void *objif9 = fn_get_objif ? fn_get_objif(9) : NULL;
        int rc_exec = bk_stock_call_cmd(0x1eu, 0x12000000u | (0xf9u << 12) | 3u, NULL, NULL, 0u);
        s_stock.res.init_native_rc = rc_exec;
        s_stock.res.post_info4_found = (rc_exec == 0) ? 1 : 0;
        if (s_last_begin_fc > 0 || s_snap.last_face_count > 0u) {
            s_mode6_fc_ok = true;
        } else if (s_last_begin_fc == 0) {
            s_mode6_fc_ok = false;
        }

        char msg[448];
        snprintf(msg, sizeof(msg),
                 "[beauty] direct cmds 1d=%d 1f=%d 1e=%d objif9=0x%x | flag10=%u face30=%u media=%u "
                 "match=%d/14 rb=[%s] pb=%d fc=%d",
                 rc_face, rc_list, rc_exec, (unsigned)(uintptr_t)objif9,
                 (unsigned)flag10, (unsigned)face30, (unsigned)media20,
                 match, rb, zvp_hal_is_playback_open() ? 1 : 0, s_last_begin_fc);
        plat_log(msg);

        s_stock.res.step = 2;
        s_stock.next_step = 3;
        s_stock.next_ms = now_ms + 600u;
        return;
    }

    if (s_stock.next_step == 3) {
        uint32_t flag10 = 0u, face30 = 0u, media20 = 0u;
        uint8_t rb14[ZVP_BEAUTY_LIST_LEN];
        bk_stock_read_obj_fields(&flag10, &face30, &media20, rb14);
        int match = 0;
        for (unsigned i = 0u; i < ZVP_BEAUTY_LIST_LEN; ++i) {
            if (rb14[i] == s_stock.list14[i]) match++;
        }
        s_stock.res.post_match_count = match;
        s_stock.res.done = true;
        s_stock.res.step = 4;
        s_stock.active = false;

        char msg[288];
        snprintf(msg, sizeof(msg),
                 "[beauty] direct done match=%d/14 flag10=%u face30=%u | snap[hk=%d mask=0x%x "
                 "list=%d sdf=%d thin=%d counts=%u/%u/%u/%u/%u cmp=%u lay=%u]",
                 match, (unsigned)flag10, (unsigned)face30,
                 s_snap.hook_installed ? 1 : 0, (unsigned)s_snap.hook_mask,
                 s_snap.has_list ? 1 : 0, s_snap.has_sdf ? 1 : 0, s_snap.has_thin ? 1 : 0,
                 (unsigned)s_snap.call_counts[0], (unsigned)s_snap.call_counts[1],
                 (unsigned)s_snap.call_counts[2], (unsigned)s_snap.call_counts[3],
                 (unsigned)s_snap.call_counts[4],
                 (unsigned)s_diag_cmp_cnt, (unsigned)s_diag_layout_cnt);
        plat_log(msg);
        return;
    }

    s_stock.active = false;
}
#endif

int zvp_beauty_probe_start_stock_beauty(const uint8_t list14[ZVP_BEAUTY_LIST_LEN],
                                        uint8_t face_id)
{
#if defined(ZVP_HOST_TEST)
    (void)list14;
    (void)face_id;
    return -38; /* -ENOSYS */
#else
    if (!list14) {
        return -22; /* -EINVAL */
    }
    if (s_stock.active) {
        plat_log("[beauty] stock already running, request ignored");
        return -16; /* -EBUSY */
    }
    memset(&s_stock, 0, sizeof(s_stock));
    memcpy(s_stock.list14, list14, ZVP_BEAUTY_LIST_LEN);
    s_stock.face_id = face_id;
    s_stock.active = true;
    s_stock.next_step = 1;
    s_stock.next_ms = zvp_monotonic_ms() + 60u;
    s_stock.res.attempted = true;
    s_stock.res.done = false;
    s_stock.res.step = 0;
    {
        char msg[160];
        snprintf(msg, sizeof(msg),
                 "[beauty] stock request queued fid=%u list=[%u %u %u %u %u %u %u %u %u %u %u %u %u %u]",
                 (unsigned)face_id,
                 (unsigned)list14[0], (unsigned)list14[1], (unsigned)list14[2], (unsigned)list14[3],
                 (unsigned)list14[4], (unsigned)list14[5], (unsigned)list14[6], (unsigned)list14[7],
                 (unsigned)list14[8], (unsigned)list14[9], (unsigned)list14[10], (unsigned)list14[11],
                 (unsigned)list14[12], (unsigned)list14[13]);
        plat_log(msg);
    }
    return 0;
#endif
}

int zvp_beauty_probe_exit_stock_beauty(void)
{
#if defined(ZVP_HOST_TEST)
    s_mode6_active = false;
    s_mode6_fc_ok = false;
    return -38;
#else
    s_mode6_active = false;
    s_mode6_fc_ok = false;
    if (!s_beauty_pb || !s_fn_slot_exec) {
        plat_log("[beauty] exit mode6: model not created");
        return 0;
    }
    int rc = bk_stock_call_cmd(0x10u, 0x12000000u | (0xf9u << 12) | 0xf03u, NULL, NULL, 0u);
    char msg[96];
    snprintf(msg, sizeof(msg), "[beauty] exit mode6 cmd 0x10 rc=%d", rc);
    plat_log(msg);
    return rc;
#endif
}

bool zvp_beauty_probe_stock_beauty_busy(void)
{
    return s_stock.active;
}

void zvp_beauty_probe_get_stock_result(zvp_beauty_stock_exec_result_t *out)
{
    if (!out) {
        return;
    }
    memcpy(out, &s_stock.res, sizeof(*out));
}

/* ============================================================================
 * 自定义 KKNR 硬件实时柔肤（av-cam.bin GOT[0x04642bb8] -> 0x558B 复合调参表）
 *   - 上半表 +0x000..+0x0a1: STL_KKNR (0x6399d79c) 双边/LPF/倍率参数
 *   - 下半表 +0x21c..+0x527: AV_SS 档位函数 (0x639732b0) T0/T1/T2/T3 四档主矩阵
 * ========================================================================== */
static zvp_beauty_kknr_params_t       s_kknr;
static zvp_beauty_kknr_params_t       s_kknr_last_custom;
static bool                           s_kknr_has_custom = false;
static zvp_beauty_kknr_preset_store_t s_kknr_presets;
static bool                           s_kknr_presets_loaded = false;
static uint8_t                        s_kknr_orig[ZVP_BEAUTY_KKNR_SNAP_LEN];

#if defined(ZVP_HOST_TEST)
static void bk_kknr_test_reset(void)
{
    memset(&s_kknr, 0, sizeof(s_kknr));
    zvp_beauty_kknr_default_params(&s_kknr);
    memset(&s_kknr_last_custom, 0, sizeof(s_kknr_last_custom));
    s_kknr_has_custom = false;
    zvp_beauty_kknr_preset_store_init(&s_kknr_presets);
    s_kknr_presets_loaded = false;
    memset(s_kknr_orig, 0, sizeof(s_kknr_orig));
}
#endif

static void bk_wr16_le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void bk_kknr_load_from_buf(zvp_beauty_kknr_params_t *p, const uint8_t buf[ZVP_BEAUTY_KKNR_SNAP_LEN])
{
    p->ss_hi      = bk_rd16(buf + 0x4c8u);
    p->ss_lo      = bk_rd16(buf + 0x33cu);
    p->ss_sz_min  = bk_rd16(buf + 0x35cu);
    p->ss_sz_max  = bk_rd16(buf + 0x37cu);
    p->gain       = buf[0x12];
    p->flat_mylev = bk_rd16(buf + 0x3cu);
    p->flat_diff  = buf[0x40];
    p->edge_mylev = bk_rd16(buf + 0x48u);
    p->edge_diff  = buf[0x4c];
    p->lpf_yy     = bk_rd16(buf + 0x6au);
    p->lpf_mp     = bk_rd16(buf + 0x92u);
    p->eps_th     = buf[0x7a];
}

static int bk_kknr_write_slices(uint32_t pa, const uint8_t buf[ZVP_BEAUTY_KKNR_SNAP_LEN])
{
    /* 仅写入受控的 3 段区间，不触碰 +0x12c..+0x27b 与 +0x548..+0x557 */
    int rc = plat_phys_write(pa + 0x000u, buf + 0x000u, 0x0a2u);
    if (rc != 0) return rc;
    rc = plat_phys_write(pa + 0x27cu, buf + 0x27cu, 0x120u); /* T1/T2/T3 lvl1..3 (+0x27c..+0x39b) */
    if (rc != 0) return rc;
    rc = plat_phys_write(pa + 0x3fcu, buf + 0x3fcu, 0x00au); /* ref [min,max,hi] (+0x3fc..+0x405) */
    if (rc != 0) return rc;
    return plat_phys_write(pa + 0x448u, buf + 0x448u, 0x0a0u); /* T0 lvl1..3 (+0x448..+0x4e7) */
}

static bool bk_kknr_check_fingerprint(const uint8_t buf[ZVP_BEAUTY_KKNR_SNAP_LEN])
{
    /* 1) 上半表 +0x5a..+0x69: 8 个随 ISO 递减的 u16 权重（实测 4096..1536） */
    uint16_t prev = 0xFFFFu;
    for (unsigned i = 0u; i < 8u; ++i) {
        uint16_t v = bk_rd16(buf + 0x5au + i * 2u);
        if (v < 0x0100u || v > 0x2000u || v > prev) {
            return false;
        }
        prev = v;
    }
    if (bk_rd16(buf + 0x5au) <= bk_rd16(buf + 0x68u)) {
        return false;
    }
    /* 2) 下半表 T0/T2/T3 指纹（0x639732b0）：OFF 档为 0，HIGH 档 T0 在 64..2047 且 T3 > T2 */
    uint16_t t0_off  = bk_rd16(buf + 0x408u);
    uint16_t t0_high = bk_rd16(buf + 0x4c8u);
    uint16_t t2_high = bk_rd16(buf + 0x35cu);
    uint16_t t3_high = bk_rd16(buf + 0x37cu);
    if (t0_off != 0u || t0_high < 64u || t0_high > 2047u) {
        return false;
    }
    if (t2_high == 0u || t3_high <= t2_high || t3_high > 2000u) {
        return false;
    }
    return true;
}

void zvp_beauty_kknr_default_params(zvp_beauty_kknr_params_t *p)
{
    if (!p) return;
    memset(p, 0, sizeof(*p));
    p->ss_hi      = 256u;
    p->ss_lo      = 64u;
    p->ss_sz_min  = 75u;
    p->ss_sz_max  = 200u;
    p->gain       = 128u;
    p->flat_mylev = 75u;
    p->flat_diff  = 128u;
    p->edge_mylev = 200u;
    p->edge_diff  = 40u;
    p->lpf_yy     = 80u;
    p->lpf_mp     = 300u;
    p->eps_th     = 48u;
}

void zvp_beauty_kknr_sanitize_params(zvp_beauty_kknr_params_t *p)
{
    if (!p) return;
    if (p->ss_hi > 2047u) p->ss_hi = 2047u;
    if (p->ss_lo > p->ss_hi) p->ss_lo = p->ss_hi;
    if (p->ss_sz_min < 1u) p->ss_sz_min = 1u;
    if (p->ss_sz_min > 1000u) p->ss_sz_min = 1000u;
    if (p->ss_sz_max <= p->ss_sz_min) p->ss_sz_max = (uint16_t)(p->ss_sz_min + 1u);
    if (p->ss_sz_max > 2000u) p->ss_sz_max = 2000u;
    if (p->flat_mylev > 4095u) p->flat_mylev = 4095u;
    if (p->edge_mylev > 4095u) p->edge_mylev = 4095u;
    if (p->lpf_yy > 2047u) p->lpf_yy = 2047u;
    if (p->lpf_mp > 2047u) p->lpf_mp = 2047u;
}

void zvp_beauty_kknr_fill_level_params(zvp_beauty_kknr_params_t *p, int level)
{
    if (!p) return;
    if (level <= 0) {
        /* 低档（对齐原型 low） */
        p->ss_hi = 180u; p->ss_lo = 45u; p->ss_sz_min = 75u; p->ss_sz_max = 200u;
        p->flat_mylev = 60u; p->flat_diff = 120u;
        p->edge_mylev = 140u; p->edge_diff = 36u;
        p->lpf_yy = 60u; p->lpf_mp = 240u; p->eps_th = 56u; p->gain = 128u;
    } else if (level == 1) {
        /* 中档（对齐原型 mid） */
        p->ss_hi = 512u; p->ss_lo = 128u; p->ss_sz_min = 65u; p->ss_sz_max = 190u;
        p->flat_mylev = 240u; p->flat_diff = 145u;
        p->edge_mylev = 380u; p->edge_diff = 44u;
        p->lpf_yy = 200u; p->lpf_mp = 480u; p->eps_th = 44u; p->gain = 136u;
    } else {
        /* 高档（对齐原型 high） */
        p->ss_hi = 1200u; p->ss_lo = 320u; p->ss_sz_min = 50u; p->ss_sz_max = 160u;
        p->flat_mylev = 800u; p->flat_diff = 190u;
        p->edge_mylev = 1000u; p->edge_diff = 56u;
        p->lpf_yy = 600u; p->lpf_mp = 900u; p->eps_th = 34u; p->gain = 160u;
    }
    zvp_beauty_kknr_sanitize_params(p);
}

static bool bk_kknr_parse_uint(const char **pp, unsigned *out)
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

void zvp_beauty_kknr_preset_store_init(zvp_beauty_kknr_preset_store_t *s)
{
    if (!s) return;
    memset(s, 0, sizeof(*s));
    s->active_slot = 0u;
    for (unsigned i = 0u; i < ZVP_BEAUTY_KKNR_PRESET_SLOTS; ++i) {
        zvp_beauty_kknr_default_params(&s->slots[i]);
        s->used[i] = false;
    }
}

int zvp_beauty_kknr_preset_store_save_file(const zvp_beauty_kknr_preset_store_t *s, const char *path)
{
    if (!s || !path || !path[0]) return -1;
    char tmp[264];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *fp = fopen(tmp, "wb");
    if (!fp) return -2;
    fprintf(fp, "active=%u\n", (unsigned)(s->active_slot % ZVP_BEAUTY_KKNR_PRESET_SLOTS));
    for (unsigned i = 0u; i < ZVP_BEAUTY_KKNR_PRESET_SLOTS; ++i) {
        const zvp_beauty_kknr_params_t *p = &s->slots[i];
        fprintf(fp, "f%u=%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n",
                i + 1u,
                s->used[i] ? 1u : 0u,
                (unsigned)p->ss_hi,
                (unsigned)p->ss_lo,
                (unsigned)p->ss_sz_min,
                (unsigned)p->ss_sz_max,
                (unsigned)p->flat_mylev,
                (unsigned)p->flat_diff,
                (unsigned)p->edge_mylev,
                (unsigned)p->edge_diff,
                (unsigned)p->lpf_yy,
                (unsigned)p->lpf_mp,
                (unsigned)p->eps_th,
                (unsigned)p->gain);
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

int zvp_beauty_kknr_preset_store_load_file(zvp_beauty_kknr_preset_store_t *s, const char *path)
{
    if (!s || !path || !path[0]) return -1;
    FILE *fp = fopen(path, "rb");
    if (!fp) return -2;
    zvp_beauty_kknr_preset_store_t tmp;
    zvp_beauty_kknr_preset_store_init(&tmp);
    char line[192];
    while (fgets(line, sizeof(line), fp)) {
        const char *p = line;
        if (strncmp(p, "active=", 7) == 0) {
            unsigned act = 0u;
            p += 7;
            if (bk_kknr_parse_uint(&p, &act)) {
                tmp.active_slot = (uint8_t)(act % ZVP_BEAUTY_KKNR_PRESET_SLOTS);
            }
            continue;
        }
        if (p[0] == 'f' && p[1] >= '1' && p[1] <= '9' && p[2] == '=') {
            unsigned idx = (unsigned)(p[1] - '0');
            if (idx < 1u || idx > ZVP_BEAUTY_KKNR_PRESET_SLOTS) continue;
            p += 3;
            unsigned used = 0u, v[12];
            bool ok = bk_kknr_parse_uint(&p, &used);
            for (unsigned k = 0u; ok && k < 12u; ++k) {
                ok = (*p++ == ',') && bk_kknr_parse_uint(&p, &v[k]);
            }
            if (ok) {
                unsigned si = idx - 1u;
                zvp_beauty_kknr_params_t *dp = &tmp.slots[si];
                tmp.used[si]   = (used != 0u);
                dp->ss_hi      = (uint16_t)v[0];
                dp->ss_lo      = (uint16_t)v[1];
                dp->ss_sz_min  = (uint16_t)v[2];
                dp->ss_sz_max  = (uint16_t)v[3];
                dp->flat_mylev = (uint16_t)v[4];
                dp->flat_diff  = (uint8_t)v[5];
                dp->edge_mylev = (uint16_t)v[6];
                dp->edge_diff  = (uint8_t)v[7];
                dp->lpf_yy     = (uint16_t)v[8];
                dp->lpf_mp     = (uint16_t)v[9];
                dp->eps_th     = (uint8_t)v[10];
                dp->gain       = (uint8_t)v[11];
                zvp_beauty_kknr_sanitize_params(dp);
            }
        }
    }
    fclose(fp);
    *s = tmp;
    return 0;
}

static void bk_kknr_ensure_init(void)
{
    if (s_kknr_presets_loaded) return;
    s_kknr_presets_loaded = true;
    if (s_kknr.ss_sz_min == 0u) {
        zvp_beauty_kknr_default_params(&s_kknr);
    }
    zvp_beauty_kknr_preset_store_init(&s_kknr_presets);
#if !defined(ZVP_HOST_TEST)
    if (zvp_beauty_kknr_preset_store_load_file(&s_kknr_presets, ZVP_BEAUTY_KKNR_PRESET_FILE) == 0) {
        uint8_t a = (uint8_t)(s_kknr_presets.active_slot % ZVP_BEAUTY_KKNR_PRESET_SLOTS);
        if (s_kknr_presets.used[a]) {
            s_kknr_last_custom = s_kknr_presets.slots[a];
            s_kknr_has_custom = true;
            if (!s_kknr.enabled) {
                s_kknr.ss_hi      = s_kknr_last_custom.ss_hi;
                s_kknr.ss_lo      = s_kknr_last_custom.ss_lo;
                s_kknr.ss_sz_min  = s_kknr_last_custom.ss_sz_min;
                s_kknr.ss_sz_max  = s_kknr_last_custom.ss_sz_max;
                s_kknr.flat_mylev = s_kknr_last_custom.flat_mylev;
                s_kknr.flat_diff  = s_kknr_last_custom.flat_diff;
                s_kknr.edge_mylev = s_kknr_last_custom.edge_mylev;
                s_kknr.edge_diff  = s_kknr_last_custom.edge_diff;
                s_kknr.lpf_yy     = s_kknr_last_custom.lpf_yy;
                s_kknr.lpf_mp     = s_kknr_last_custom.lpf_mp;
                s_kknr.eps_th     = s_kknr_last_custom.eps_th;
                s_kknr.gain       = s_kknr_last_custom.gain;
            }
        }
    }
#endif
}

void zvp_beauty_kknr_get_preset_store(zvp_beauty_kknr_preset_store_t *out)
{
    if (!out) return;
    bk_kknr_ensure_init();
    memcpy(out, &s_kknr_presets, sizeof(*out));
}

int zvp_beauty_kknr_save_user_preset(int slot_idx)
{
    if (slot_idx < 0 || slot_idx >= (int)ZVP_BEAUTY_KKNR_PRESET_SLOTS) return -1;
    bk_kknr_ensure_init();
    zvp_beauty_kknr_params_t p = s_kknr;
    zvp_beauty_kknr_sanitize_params(&p);
    p.enabled = false;
    p.orig_valid = false;
    p.fingerprint_ok = false;
    p.table_pa = 0u;
    p.last_rc = 0;

    s_kknr_presets.active_slot = (uint8_t)slot_idx;
    s_kknr_presets.used[slot_idx] = true;
    s_kknr_presets.slots[slot_idx] = p;
    s_kknr_last_custom = p;
    s_kknr_has_custom = true;

    int rc = 0;
#if !defined(ZVP_HOST_TEST)
    rc = zvp_beauty_kknr_preset_store_save_file(&s_kknr_presets, ZVP_BEAUTY_KKNR_PRESET_FILE);
    char lm[160];
    snprintf(lm, sizeof(lm),
             "[beauty] save FC preset F%d rc=%d T=%u/%u flat=%u edge=%u lpf=%u/%u g=%u",
             slot_idx + 1, rc,
             (unsigned)p.ss_hi, (unsigned)p.ss_lo,
             (unsigned)p.flat_mylev, (unsigned)p.edge_mylev,
             (unsigned)p.lpf_yy, (unsigned)p.lpf_mp, (unsigned)p.gain);
    plat_log(lm);
#endif
    return rc;
}

int zvp_beauty_kknr_select_user_preset(int slot_idx)
{
    if (slot_idx < 0 || slot_idx >= (int)ZVP_BEAUTY_KKNR_PRESET_SLOTS) return -1;
    bk_kknr_ensure_init();
    s_kknr_presets.active_slot = (uint8_t)slot_idx;
    int rc = 0;
    if (s_kknr_presets.used[slot_idx]) {
        zvp_beauty_kknr_params_t p = s_kknr_presets.slots[slot_idx];
        s_kknr_last_custom = p;
        s_kknr_has_custom = true;
        if (s_kknr.enabled) {
            rc = zvp_beauty_kknr_apply(&p);
        } else {
            /* 关着时切槽位不强制打开 FC 开关，只预载入 12 项滑块数值 */
            s_kknr.ss_hi      = p.ss_hi;
            s_kknr.ss_lo      = p.ss_lo;
            s_kknr.ss_sz_min  = p.ss_sz_min;
            s_kknr.ss_sz_max  = p.ss_sz_max;
            s_kknr.flat_mylev = p.flat_mylev;
            s_kknr.flat_diff  = p.flat_diff;
            s_kknr.edge_mylev = p.edge_mylev;
            s_kknr.edge_diff  = p.edge_diff;
            s_kknr.lpf_yy     = p.lpf_yy;
            s_kknr.lpf_mp     = p.lpf_mp;
            s_kknr.eps_th     = p.eps_th;
            s_kknr.gain       = p.gain;
        }
    }
#if !defined(ZVP_HOST_TEST)
    (void)zvp_beauty_kknr_preset_store_save_file(&s_kknr_presets, ZVP_BEAUTY_KKNR_PRESET_FILE);
#endif
    return rc;
}

int zvp_beauty_kknr_enable_active(void)
{
    bk_kknr_ensure_init();
    uint8_t a = (uint8_t)(s_kknr_presets.active_slot % ZVP_BEAUTY_KKNR_PRESET_SLOTS);
    zvp_beauty_kknr_params_t p;
    if (s_kknr_presets.used[a]) {
        p = s_kknr_presets.slots[a];
    } else if (s_kknr_has_custom) {
        p = s_kknr_last_custom;
    } else {
        zvp_beauty_kknr_default_params(&p);
        zvp_beauty_kknr_fill_level_params(&p, 1); /* 首次无预设时默认「中」档 */
    }
    return zvp_beauty_kknr_apply(&p);
}

void zvp_beauty_kknr_get_params(zvp_beauty_kknr_params_t *out)
{
    if (!out) {
        return;
    }
    bk_kknr_ensure_init();
    memcpy(out, &s_kknr, sizeof(*out));
}

int zvp_beauty_kknr_probe_and_snapshot(void)
{
    bk_kknr_ensure_init();
    if (s_kknr.orig_valid && s_kknr.fingerprint_ok && s_kknr.table_pa != 0u) {
        return 0;
    }
    uint32_t ptr = 0u;
    int rc = plat_phys_read(ZVP_BEAUTY_PA_KKNR_GOT, &ptr, 4u);
    if (rc != 0 || ptr < 0x60000000u || ptr >= 0x70000000u) {
        s_kknr.last_rc = (rc != 0) ? rc : -2;
        s_kknr.fingerprint_ok = false;
        char msg[128];
        snprintf(msg, sizeof(msg), "[beauty] KKNR GOT read fail rc=%d ptr=0x%x", rc, (unsigned)ptr);
        plat_log(msg);
        return s_kknr.last_rc;
    }
    uint32_t pa = ptr - 0x60000000u;
    uint8_t buf[ZVP_BEAUTY_KKNR_SNAP_LEN];
    rc = plat_phys_read(pa, buf, sizeof(buf));
    if (rc != 0) {
        s_kknr.last_rc = rc;
        s_kknr.fingerprint_ok = false;
        return rc;
    }
    if (!bk_kknr_check_fingerprint(buf)) {
        s_kknr.last_rc = -3;
        s_kknr.fingerprint_ok = false;
        s_kknr.table_pa = pa;
        char msg[128];
        snprintf(msg, sizeof(msg), "[beauty] KKNR fingerprint mismatch @ pa=0x%x (fail-closed)", (unsigned)pa);
        plat_log(msg);
        return -3;
    }
    memcpy(s_kknr_orig, buf, sizeof(s_kknr_orig));
    s_kknr.table_pa       = pa;
    s_kknr.orig_valid     = true;
    s_kknr.fingerprint_ok = true;
    s_kknr.last_rc        = 0;

    if (!s_kknr.enabled && !s_kknr_has_custom) {
        bk_kknr_load_from_buf(&s_kknr, buf);
    }

    char msg[224];
    snprintf(msg, sizeof(msg),
             "[beauty] KKNR snap OK pa=0x%x T=%u/%u sz=%u..%u flat=%u/%u edge=%u/%u lpf=%u/%u eps=%u g=%u",
             (unsigned)pa,
             (unsigned)s_kknr.ss_hi, (unsigned)s_kknr.ss_lo,
             (unsigned)s_kknr.ss_sz_min, (unsigned)s_kknr.ss_sz_max,
             (unsigned)s_kknr.flat_mylev, (unsigned)s_kknr.flat_diff,
             (unsigned)s_kknr.edge_mylev, (unsigned)s_kknr.edge_diff,
             (unsigned)s_kknr.lpf_yy, (unsigned)s_kknr.lpf_mp,
             (unsigned)s_kknr.eps_th, (unsigned)s_kknr.gain);
    plat_log(msg);
    return 0;
}

int zvp_beauty_kknr_apply(const zvp_beauty_kknr_params_t *req)
{
    if (!req) {
        return -22;
    }
    int rc = zvp_beauty_kknr_probe_and_snapshot();
    if (rc != 0) {
        return rc;
    }
    uint8_t buf[ZVP_BEAUTY_KKNR_SNAP_LEN];
    memcpy(buf, s_kknr_orig, sizeof(buf));

    uint16_t ss_hi      = (req->ss_hi > 2047u) ? 2047u : req->ss_hi;
    uint16_t ss_lo      = (req->ss_lo > ss_hi) ? ss_hi : req->ss_lo;
    uint16_t ss_sz_min  = (req->ss_sz_min < 1u) ? 1u : ((req->ss_sz_min > 1000u) ? 1000u : req->ss_sz_min);
    uint16_t ss_sz_max  = (req->ss_sz_max <= ss_sz_min) ? (uint16_t)(ss_sz_min + 1u)
                        : ((req->ss_sz_max > 2000u) ? 2000u : req->ss_sz_max);

    uint8_t  gain       = req->gain;
    uint16_t flat_mylev = (req->flat_mylev > 4095u) ? 4095u : req->flat_mylev;
    uint8_t  flat_diff  = req->flat_diff;
    uint16_t edge_mylev = (req->edge_mylev > 4095u) ? 4095u : req->edge_mylev;
    uint8_t  edge_diff  = req->edge_diff;
    uint16_t lpf_yy     = (req->lpf_yy > 2047u) ? 2047u : req->lpf_yy;
    uint16_t lpf_mp     = (req->lpf_mp > 2047u) ? 2047u : req->lpf_mp;
    uint8_t  eps_th     = req->eps_th;

    /* 1) 上半表 +0x00..+0x17: 4 个档位 × 6 个缩放乘子 (128 = 1.0x) */
    for (unsigned i = 0u; i < 0x18u; ++i) {
        buf[i] = gain;
    }
    /* 2) 上半表 +0x36..+0x4d: 档位 0..3 的双边滤波基值 */
    for (unsigned i = 0u; i < 4u; ++i) {
        bk_wr16_le(buf + 0x36u + i * 2u, flat_mylev);
        buf[0x3eu + i] = flat_diff;
        bk_wr16_le(buf + 0x42u + i * 2u, edge_mylev);
        buf[0x4au + i] = edge_diff;
    }
    /* 3) 上半表 +0x6a..+0xa1: 8 档 ISO 的 LPF / 融合 / 细节保护阈值 */
    for (unsigned i = 0u; i < 8u; ++i) {
        bk_wr16_le(buf + 0x6au + i * 2u, lpf_yy);
        buf[0x7au + i] = eps_th;
        bk_wr16_le(buf + 0x92u + i * 2u, lpf_mp);
    }

    /* 4) 下半表 T0/T1/T2/T3（0x639732b0）：按 AV_SS 低/中/高 0.5x / 0.75x / 1.0x 阶梯填充，保留 lvl0 全 0 为真关 */
    static const unsigned k_t0_off[3] = { 0x448u, 0x488u, 0x4c8u };
    static const unsigned k_t1_off[3] = { 0x27cu, 0x2dcu, 0x33cu };
    static const unsigned k_t2_off[3] = { 0x29cu, 0x2fcu, 0x35cu };
    static const unsigned k_t3_off[3] = { 0x2bcu, 0x31cu, 0x37cu };
    static const uint32_t k_scale_q2[3] = { 2u, 3u, 4u }; /* /4 -> 0.5x, 0.75x, 1.0x */
    for (unsigned li = 0u; li < 3u; ++li) {
        uint16_t hi_v = (uint16_t)(((uint32_t)ss_hi * k_scale_q2[li]) / 4u);
        uint16_t lo_v = (uint16_t)(((uint32_t)ss_lo * k_scale_q2[li]) / 4u);
        if (lo_v > hi_v) lo_v = hi_v;
        for (unsigned j = 0u; j < 16u; ++j) {
            bk_wr16_le(buf + k_t0_off[li] + j * 2u, hi_v);
            bk_wr16_le(buf + k_t1_off[li] + j * 2u, lo_v);
            bk_wr16_le(buf + k_t2_off[li] + j * 2u, ss_sz_min);
            bk_wr16_le(buf + k_t3_off[li] + j * 2u, ss_sz_max);
        }
    }
    /* 参考区 +0x3fe..+0x405 同步高档尺寸区间与上限强度（避免分母或斜率失配） */
    bk_wr16_le(buf + 0x3feu, ss_sz_min);
    bk_wr16_le(buf + 0x400u, ss_sz_max);
    bk_wr16_le(buf + 0x404u, ss_hi);

    rc = bk_kknr_write_slices(s_kknr.table_pa, buf);
    s_kknr.last_rc = rc;
    if (rc != 0) {
        plat_log("[beauty] KKNR phys_write failed");
        return rc;
    }
    s_kknr.enabled    = true;
    s_kknr.ss_hi      = ss_hi;
    s_kknr.ss_lo      = ss_lo;
    s_kknr.ss_sz_min  = ss_sz_min;
    s_kknr.ss_sz_max  = ss_sz_max;
    s_kknr.gain       = gain;
    s_kknr.flat_mylev = flat_mylev;
    s_kknr.flat_diff  = flat_diff;
    s_kknr.edge_mylev = edge_mylev;
    s_kknr.edge_diff  = edge_diff;
    s_kknr.lpf_yy     = lpf_yy;
    s_kknr.lpf_mp     = lpf_mp;
    s_kknr.eps_th     = eps_th;
    s_kknr_last_custom = s_kknr;
    s_kknr_has_custom  = true;

    char msg[224];
    snprintf(msg, sizeof(msg),
             "[beauty] KKNR applied pa=0x%x T=%u/%u sz=%u..%u flat=%u/%u edge=%u/%u lpf=%u/%u eps=%u g=%u",
             (unsigned)s_kknr.table_pa,
             (unsigned)ss_hi, (unsigned)ss_lo,
             (unsigned)ss_sz_min, (unsigned)ss_sz_max,
             (unsigned)flat_mylev, (unsigned)flat_diff,
             (unsigned)edge_mylev, (unsigned)edge_diff,
             (unsigned)lpf_yy, (unsigned)lpf_mp,
             (unsigned)eps_th, (unsigned)gain);
    plat_log(msg);
    return 0;
}

int zvp_beauty_kknr_apply_level(int level)
{
    bk_kknr_ensure_init();
    zvp_beauty_kknr_params_t p = s_kknr;
    zvp_beauty_kknr_fill_level_params(&p, level);
    return zvp_beauty_kknr_apply(&p);
}

int zvp_beauty_kknr_apply_preset(int preset_id)
{
    return zvp_beauty_kknr_apply_level(preset_id);
}

int zvp_beauty_kknr_restore(const char *reason)
{
    if (!s_kknr.enabled && !s_kknr.orig_valid) {
        return 0;
    }
    int rc = 0;
    if (s_kknr.orig_valid && s_kknr.table_pa != 0u) {
        rc = bk_kknr_write_slices(s_kknr.table_pa, s_kknr_orig);
        s_kknr.last_rc = rc;
        if (rc == 0) {
            bk_kknr_load_from_buf(&s_kknr, s_kknr_orig);
        }
    }
    s_kknr.enabled = false;
    char msg[128];
    snprintf(msg, sizeof(msg), "[beauty] KKNR restored (%s) rc=%d",
             reason ? reason : "manual", rc);
    plat_log(msg);
    return rc;
}
