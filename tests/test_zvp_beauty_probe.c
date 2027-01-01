#include "zvp_beauty_probe.h"
#include "zvp_core.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* test_zvp_beauty_probe 独立可执行文件提供 zvp_logf / zvp_monotonic_ms 桩，避免链接 HAL */
void zvp_logf(const char *fmt, ...)
{
    (void)fmt;
}

static uint64_t g_fake_now_ms = 10000u;
uint64_t zvp_monotonic_ms(void)
{
    return g_fake_now_ms;
}

#define MOCK_LIB_BASE 0x40000000u

static uint8_t  g_mock_mem[0x01000000u]; /* 映射 libObj 相关低偏移区（<16MB） */
static uint32_t g_mock_base = MOCK_LIB_BASE;
static bool     g_mock_loaded = true;
static int      g_mock_write_calls = 0;
static int      g_mock_fail_write_at = -1;

static uint8_t  g_mock_bk_th = 12u;
static int      g_mock_bk_rc = 0;

static uint32_t g_mock_avcam_ss = 2u;
static bool     g_mock_phys_ok = true;
static uint8_t  g_mock_smooth[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
#define MOCK_KKNR_PTR 0x644a6000u
#define MOCK_KKNR_PA  (MOCK_KKNR_PTR - 0x60000000u)
static uint8_t  g_mock_kknr[ZVP_BEAUTY_KKNR_SNAP_LEN];
static int      g_mock_kknr_writes = 0;

static int      g_log_count = 0;
static char     g_last_log[512];

static uintptr_t mock_find_base(const char *soname)
{
    if (g_mock_loaded && soname && strcmp(soname, "libObj.so") == 0) {
        return (uintptr_t)g_mock_base;
    }
    return 0u;
}

static size_t mock_off(uintptr_t addr)
{
    assert(addr >= (uintptr_t)g_mock_base);
    size_t o = (size_t)(addr - (uintptr_t)g_mock_base);
    assert(o < sizeof(g_mock_mem));
    return o;
}

static int mock_read_mem(uintptr_t addr, void *out_buf, size_t len)
{
    size_t o = mock_off(addr);
    assert(o + len <= sizeof(g_mock_mem));
    memcpy(out_buf, g_mock_mem + o, len);
    return 0;
}

static int mock_write_mem(uintptr_t addr, const void *buf, size_t len)
{
    g_mock_write_calls++;
    if (g_mock_fail_write_at >= 0 && g_mock_write_calls == g_mock_fail_write_at) {
        return -1;
    }
    size_t o = mock_off(addr);
    assert(o + len <= sizeof(g_mock_mem));
    memcpy(g_mock_mem + o, buf, len);
    return 0;
}

static int mock_phys_read(uint32_t pa, void *out_buf, size_t len)
{
    if (!g_mock_phys_ok) return -1;
    if (pa == ZVP_BEAUTY_PA_AVCAM_SS_LEVEL && len == 4u) {
        memcpy(out_buf, &g_mock_avcam_ss, 4u);
        return 0;
    }
    if (pa == (ZVP_BEAUTY_PA_SMOOTH_BASE + 0x56u) && len == 8u) {
        memcpy(out_buf, g_mock_smooth, 8u);
        return 0;
    }
    if (pa == ZVP_BEAUTY_PA_KKNR_GOT && len == 4u) {
        uint32_t ptr = MOCK_KKNR_PTR;
        memcpy(out_buf, &ptr, 4u);
        return 0;
    }
    if (pa >= MOCK_KKNR_PA && (pa - MOCK_KKNR_PA) + len <= sizeof(g_mock_kknr)) {
        memcpy(out_buf, g_mock_kknr + (pa - MOCK_KKNR_PA), len);
        return 0;
    }
    return -2;
}

static int mock_phys_write(uint32_t pa, const void *buf, size_t len)
{
    if (!g_mock_phys_ok) return -1;
    if (pa >= MOCK_KKNR_PA && (pa - MOCK_KKNR_PA) + len <= sizeof(g_mock_kknr)) {
        memcpy(g_mock_kknr + (pa - MOCK_KKNR_PA), buf, len);
        g_mock_kknr_writes++;
        return 0;
    }
    return -2;
}

static int mock_backup_read(uint32_t bkid, void *buf)
{
    assert(bkid == ZVP_BKID_BEAUTY_THIN_FACE_TH);
    if (g_mock_bk_rc != 0) return g_mock_bk_rc;
    memcpy(buf, &g_mock_bk_th, 1u);
    return 0;
}

static void mock_log(const char *msg)
{
    g_log_count++;
    snprintf(g_last_log, sizeof(g_last_log), "%s", msg ? msg : "");
}

/* --------------------------------------------------------------------------
 * 原函数 Mock：模拟 libObj 原厂行为并校验入参透传
 * ------------------------------------------------------------------------ */
static uint32_t g_orig_begin_calls = 0;
static uint32_t g_orig_pack_calls = 0;
static uint32_t g_orig_pin_calls = 0;
static uint32_t g_orig_thin_calls = 0;
static uint32_t g_orig_ss_calls = 0;

static int stub_begin(void *self)
{
    g_orig_begin_calls++;
    /* 模拟原厂 BeginExecCommand 往 this+0x5e / this+0x5f 写入读取到的参数 */
    uint8_t *p = (uint8_t *)self;
    p[0x5e] = 1u; /* faceId */
    static const uint8_t k_stock14[14] = { 2, 1, 1, 0, 1, 5, 0, 7, 8, 9, 1, 1, 0, 1 };
    memcpy(p + 0x5f, k_stock14, 14u);
    return 0;
}

static int stub_pack76(void *self, uint8_t *out76)
{
    g_orig_pack_calls++;
    const uint8_t *p = (const uint8_t *)self;
    memset(out76, 0xEE, 76u); /* 填充哨兵 */
    memset(out76, 0, 0x20u);
    out76[0x20] = p[0x5f];
    for (unsigned i = 1; i < 14; ++i) {
        out76[0x21u + i] = p[0x5f + i];
    }
    out76[0x21] = 0x55u; /* 原厂跳过的 padding 字节 */
    out76[0x30] = 100; out76[0x31] = 0;
    out76[0x32] = 200; out76[0x33] = 0;
    out76[0x34] = 0x90; out76[0x35] = 1; /* 400 */
    out76[0x36] = 0x2C; out76[0x37] = 1; /* 300 */
    return 0;
}

static void stub_pin_param(void *self, uint8_t *out76, const uint8_t *faceInfo)
{
    (void)self;
    (void)faceInfo;
    g_orig_pin_calls++;
    memset(out76, 0, 76u);
    out76[0x20] = 9u;
    out76[0x22] = 3u;
}

static uint8_t stub_thin(void *self, const uint8_t *inFaces, uint8_t *outFlags)
{
    (void)self;
    g_orig_thin_calls++;
    uint8_t n = inFaces[4];
    if (n > 8u) n = 8u;
    uint16_t fw16 = (uint16_t)(inFaces[0] | ((uint16_t)inFaces[1] << 8));
    uint16_t fh16 = (uint16_t)(inFaces[2] | ((uint16_t)inFaces[3] << 8));
    uint8_t hit = 0;
    uint16_t mw = (uint16_t)(fw16 / 12u);
    uint16_t mh = (uint16_t)(fh16 / 12u);
    for (uint8_t i = 0; i < 8u; ++i) {
        uint8_t f = 0u;
        if (i < n) {
            uint16_t w = (uint16_t)(inFaces[8u + i * 40u + 4u] | (inFaces[8u + i * 40u + 5u] << 8));
            uint16_t h = (uint16_t)(inFaces[8u + i * 40u + 6u] | (inFaces[8u + i * 40u + 7u] << 8));
            if (w >= mw && h >= mh) f = 1u;
        }
        outFlags[i] = f;
        hit = (uint8_t)(hit + f);
    }
    return hit;
}

static uint32_t g_test_ss_value_id = 0x187u; /* 模拟 ObjMsg PARAMID 0x963c 的值 */

static int stub_ss_conv(const void *objMsg, uint8_t *out9, uint32_t ch)
{
    (void)objMsg;
    g_orig_ss_calls++;
    if (g_test_ss_value_id < 0x185u || g_test_ss_value_id > 0x188u) {
        return 4;
    }
    memset(out9, 0, 9u);
    out9[0] = 5u;
    out9[2] = 0x57u;
    out9[3] = 0x40u;
    out9[4] = (uint8_t)ch;
    out9[8] = (uint8_t)(g_test_ss_value_id - 0x185u);
    return 0;
}

static void reset_mock_env(void)
{
    zvp_beauty_probe_test_reset();
    memset(g_mock_mem, 0, sizeof(g_mock_mem));
    g_mock_base = MOCK_LIB_BASE;
    g_mock_loaded = true;
    g_mock_write_calls = 0;
    g_mock_fail_write_at = -1;
    g_mock_bk_th = 12u;
    g_mock_bk_rc = 0;
    g_mock_avcam_ss = 2u;
    g_mock_phys_ok = true;
    g_mock_kknr_writes = 0;
    memset(g_mock_kknr, 0, sizeof(g_mock_kknr));
    /* 构造通过双重指纹校验的 mock 原厂 KKNR 复合表 */
    for (unsigned i = 0u; i < 8u; ++i) {
        uint16_t w = (uint16_t)(4096u - i * 320u);
        g_mock_kknr[0x5au + i * 2u] = (uint8_t)(w & 0xFFu);
        g_mock_kknr[0x5bu + i * 2u] = (uint8_t)(w >> 8);
    }
    g_mock_kknr[0x4c8u] = 0x00u; g_mock_kknr[0x4c9u] = 0x01u; /* T0 high = 256 */
    g_mock_kknr[0x33cu] = 64u;   g_mock_kknr[0x33du] = 0u;    /* T1 high = 64 */
    g_mock_kknr[0x35cu] = 75u;   g_mock_kknr[0x35du] = 0u;    /* T2 high = 75 */
    g_mock_kknr[0x37cu] = 200u;  g_mock_kknr[0x37du] = 0u;    /* T3 high = 200 */
    g_mock_kknr[0x12u]  = 128u;
    g_mock_kknr[0x3cu]  = 75u;
    g_mock_kknr[0x48u]  = 200u;
    g_mock_kknr[0x6au]  = 80u;
    g_mock_kknr[0x92u]  = 44u;   g_mock_kknr[0x93u] = 1u;     /* lpf_mp = 300 */
    g_mock_kknr[0x7au]  = 48u;
    g_log_count = 0;
    g_last_log[0] = '\0';

    const uint8_t *prologues[5] = {
        (const uint8_t[]){ 0x2d, 0xe9, 0xf0, 0x43, 0x8b, 0xb0, 0x04, 0xaf },
        (const uint8_t[]){ 0xf0, 0xb5, 0x87, 0xb0, 0x02, 0xaf, 0x05, 0x46 },
        (const uint8_t[]){ 0xf0, 0xb5, 0x85, 0xb0, 0x02, 0xaf, 0x06, 0x46 },
        (const uint8_t[]){ 0x2d, 0xe9, 0xf0, 0x4f, 0x89, 0xb0, 0x04, 0xaf },
        (const uint8_t[]){ 0xf8, 0xb5, 0x00, 0xaf, 0x05, 0x46, 0x0c, 0x46 },
    };
    const uint32_t offs[5] = {
        ZVP_BEAUTY_OFF_BEGIN_EXEC,
        ZVP_BEAUTY_OFF_APP_PACK76,
        ZVP_BEAUTY_OFF_PIN_SET_PARAM,
        ZVP_BEAUTY_OFF_THIN_FACE_DATA,
        ZVP_BEAUTY_OFF_SS_CAMMSGCONV,
    };
    for (int i = 0; i < 5; ++i) {
        memcpy(g_mock_mem + offs[i], prologues[i], 8u);
    }

    zvp_beauty_test_ops_t ops = {
        .find_module_base = mock_find_base,
        .read_mem = mock_read_mem,
        .write_mem = mock_write_mem,
        .phys_read = mock_phys_read,
        .phys_write = mock_phys_write,
        .backup_read = mock_backup_read,
        .log = mock_log,
    };
    zvp_beauty_probe_set_test_ops(&ops);
    zvp_beauty_test_set_orig_stubs(stub_begin, stub_pack76, stub_pin_param, stub_thin, stub_ss_conv);
}

static void test_pure_helpers(void)
{
    bool ok = false;
    assert(zvp_beauty_softskin_tbb_level(0x185u, &ok) == 0u && ok);
    assert(zvp_beauty_softskin_tbb_level(0x186u, &ok) == 1u && ok);
    assert(zvp_beauty_softskin_tbb_level(0x187u, &ok) == 2u && ok);
    assert(zvp_beauty_softskin_tbb_level(0x188u, &ok) == 3u && ok);
    assert(zvp_beauty_softskin_tbb_level(0x184u, &ok) == 0u && !ok);
    assert(zvp_beauty_softskin_tbb_level(0x189u, &ok) == 0u && !ok);

    assert(zvp_beauty_thin_min_dim(1920u, 10u) == 192u);
    assert(zvp_beauty_thin_min_dim(1080u, 10u) == 108u);
    assert(zvp_beauty_thin_min_dim(1920u, 0u) == 0u);
    assert(zvp_beauty_thin_min_dim(1920u, 255u) == (1920u / 255u));

    uint8_t l[14] = { 2, 1, 2, 3, 1, 5, 4, 9, 8, 7, 1, 2, 1, 1 };
    uint8_t sdf[76];
    memset(sdf, 0xAA, sizeof(sdf));
    zvp_beauty_list_to_sdf_offsets(l, sdf);
    assert(sdf[0x20] == 2u);
    assert(sdf[0x21] == 0xAAu); /* 0x21 保持不动 */
    for (unsigned i = 1; i < 14u; ++i) {
        assert(sdf[0x21u + i] == l[i]);
    }
    assert(sdf[0x2f] == 0xAAu);

    char buf[160];
    zvp_beauty_format_list_summary(l, buf, sizeof(buf));
    assert(strstr(buf, "磨2/3") != NULL);
    assert(strlen(buf) < sizeof(buf));
}

static void test_install_fail_closed(void)
{
    /* 1. libObj 未加载 -> 拒绝 */
    reset_mock_env();
    g_mock_loaded = false;
    assert(zvp_beauty_probe_init() != 0);
    assert(!zvp_beauty_probe_is_hooked());
    assert(g_mock_write_calls == 0);

    /* 2. 第 3 个位点序言失配 -> fail-closed，零写入 */
    reset_mock_env();
    g_mock_mem[ZVP_BEAUTY_OFF_PIN_SET_PARAM] ^= 0xFFu;
    assert(zvp_beauty_probe_init() == -3);
    assert(!zvp_beauty_probe_is_hooked());
    assert(g_mock_write_calls == 0);

    /* 3. 第 4 个位点写入中途失败 -> 全部回滚已写位点 */
    reset_mock_env();
    g_mock_fail_write_at = 4;
    assert(zvp_beauty_probe_init() == -5);
    assert(!zvp_beauty_probe_is_hooked());
    assert(g_mock_mem[ZVP_BEAUTY_OFF_BEGIN_EXEC] == 0x2Du);
    assert(g_mock_mem[ZVP_BEAUTY_OFF_APP_PACK76] == 0xF0u);
    assert(g_mock_mem[ZVP_BEAUTY_OFF_PIN_SET_PARAM] == 0xF0u);
    assert(g_mock_mem[ZVP_BEAUTY_OFF_THIN_FACE_DATA] == 0x2Du);
    assert(g_mock_mem[ZVP_BEAUTY_OFF_SS_CAMMSGCONV] == 0xF8u);
}

static void test_install_and_uninstall(void)
{
    reset_mock_env();
    assert(zvp_beauty_probe_init() == 0);
    assert(zvp_beauty_probe_is_hooked());
    assert(zvp_beauty_probe_hook_mask() == 0x1Fu);
    assert(zvp_beauty_probe_init() == 0); /* 幂等 */

    /* 验证 5 个位点均已改写为 DF F8 00 F0 + Thumb 地址 */
    const uint32_t offs[5] = {
        ZVP_BEAUTY_OFF_BEGIN_EXEC, ZVP_BEAUTY_OFF_APP_PACK76,
        ZVP_BEAUTY_OFF_PIN_SET_PARAM, ZVP_BEAUTY_OFF_THIN_FACE_DATA,
        ZVP_BEAUTY_OFF_SS_CAMMSGCONV,
    };
    for (int i = 0; i < 5; ++i) {
        const uint8_t *p = g_mock_mem + offs[i];
        assert(p[0] == 0xDFu && p[1] == 0xF8u && p[2] == 0x00u && p[3] == 0xF0u);
        uint32_t tgt = (uint32_t)p[4] | ((uint32_t)p[5] << 8) | ((uint32_t)p[6] << 16) | ((uint32_t)p[7] << 24);
        assert((tgt & 1u) == 1u);
        assert(tgt != 0u);
    }

    /* 卸载后 5 处序言完整复原 */
    zvp_beauty_probe_uninstall();
    assert(!zvp_beauty_probe_is_hooked());
    assert(g_mock_mem[offs[0]] == 0x2Du && g_mock_mem[offs[0] + 1] == 0xE9u);
    assert(g_mock_mem[offs[1]] == 0xF0u && g_mock_mem[offs[1] + 1] == 0xB5u);
    assert(g_mock_mem[offs[4]] == 0xF8u && g_mock_mem[offs[4] + 1] == 0xB5u);
}

static void test_hooks_observation_and_overrides(void)
{
    reset_mock_env();
    assert(zvp_beauty_probe_init() == 0);

    /* 1. BeginExec 观测 */
    uint8_t self_buf[0x200];
    memset(self_buf, 0, sizeof(self_buf));
    assert(zvp_beauty_test_call_begin(self_buf) == 0);
    assert(g_orig_begin_calls == 1u);

    zvp_beauty_probe_snapshot_t s;
    zvp_beauty_probe_get_snapshot(&s);
    assert(s.has_list);
    assert(s.face_id == 1u);
    assert(s.last_list[0] == 2u && s.last_list[5] == 5u);
    assert(s.thin_th_bk == 12u && s.thin_th_bk_rc == 0);

    /* 2. App 76B 打包：默认只读不改写 */
    uint8_t out76[76];
    memset(out76, 0, sizeof(out76));
    assert(zvp_beauty_test_call_pack76(self_buf, out76) == 0);
    assert(out76[0x20] == 2u && out76[0x22] == 1u && out76[0x2e] == 1u);
    assert(out76[0x21] == 0x55u);
    zvp_beauty_probe_get_snapshot(&s);
    assert(s.has_sdf && !s.sdf_applied_override);

    /* 开启静态覆盖后，out76 被替换，0x21 padding 保持原样 */
    zvp_beauty_probe_set_static_byte(2, 99u);
    zvp_beauty_probe_set_static_byte(13, 77u);
    zvp_beauty_probe_set_static_override(true);
    assert(zvp_beauty_test_call_pack76(self_buf, out76) == 0);
    assert(out76[0x20] == s.static_override_list[0]);
    assert(out76[0x23] == 99u); /* list[2]=99 -> 0x21+2 = 0x23 */
    assert(out76[0x2e] == 77u);
    assert(out76[0x21] == 0x55u); /* 原厂 padding 未被破坏 */

    /* 3. Pin 76B 观测 */
    uint8_t pin76[76];
    uint8_t fInfo[64] = { 0 };
    zvp_beauty_test_call_pin_param(NULL, pin76, fInfo);
    assert(g_orig_pin_calls == 1u);
    zvp_beauty_probe_get_snapshot(&s);
    assert(s.has_pin_sdf && s.last_pin_list[0] == 9u && s.last_pin_list[1] == 3u);

    /* 4. ThinFace 观测：构造 2 张脸（一大一小） */
    uint8_t raw[8 + 40 * 8];
    memset(raw, 0, sizeof(raw));
    raw[0] = 0x80; raw[1] = 0x07; /* w=1920 */
    raw[2] = 0x38; raw[3] = 0x04; /* h=1080 */
    raw[4] = 2u;                  /* count=2 */
    /* face0: x=100, y=50, w=200, h=200 (>= 1920/12=160 且 >= 1080/12=90) */
    uint8_t *r0 = raw + 8;
    r0[0] = 100; r0[2] = 50; r0[4] = 200; r0[6] = 200;
    r0[32] = 15; r0[36] = 1; r0[37] = 1;
    /* face1: w=80, h=80 (< min 160x90) */
    uint8_t *r1 = raw + 8 + 40;
    r1[0] = 0xF4; r1[1] = 1; r1[2] = 60; r1[4] = 80; r1[6] = 80; /* x=500, y=60, w=80, h=80 */

    uint8_t flags[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    uint8_t hit = zvp_beauty_test_call_thin(NULL, raw, flags);
    assert(g_orig_thin_calls == 1u);
    assert(hit == 1u && flags[0] == 1u && flags[1] == 0u && flags[7] == 0u);
    zvp_beauty_probe_get_snapshot(&s);
    assert(s.has_thin && s.thin_raw_count == 2u && s.thin_flagged_count == 1u);
    assert(s.thin_min_w == 160u && s.thin_min_h == 90u);
    assert(s.faces[0].x == 100u && s.faces[0].w == 200u && s.faces[0].is_lips == 1u);
    assert(s.faces[0].thin_flag == 1u && s.faces[1].thin_flag == 0u);

    /* 5. SoftSkin 转换：观测 0x185..0x188 与覆盖 */
    uint8_t out9[9];
    g_test_ss_value_id = 0x186u; /* LOW -> 1 */
    assert(zvp_beauty_test_call_ss_conv(NULL, out9, 0x02u) == 0);
    assert(out9[0] == 5u && out9[2] == 0x57u && out9[3] == 0x40u && out9[8] == 1u);
    zvp_beauty_probe_get_snapshot(&s);
    assert(s.has_ss && s.ss_last_level == 1u);

    /* 越界值：原厂返回 4，覆盖也不生效 */
    g_test_ss_value_id = 0x184u;
    zvp_beauty_probe_set_ss_override(true, 3u);
    assert(zvp_beauty_test_call_ss_conv(NULL, out9, 0x02u) == 4);
    zvp_beauty_probe_get_snapshot(&s);
    assert(s.ss_last_rc == 4);

    /* 正常值：覆盖为 3 后 out[8]=3，ss_last_level 仍记录原厂值 */
    g_test_ss_value_id = 0x185u; /* OFF -> 原厂 0 */
    assert(zvp_beauty_test_call_ss_conv(NULL, out9, 0x02u) == 0);
    assert(out9[8] == 3u);
    zvp_beauty_probe_get_snapshot(&s);
    assert(s.ss_last_level == 0u);
    assert(s.ss_last_pkt[8] == 3u);

    /* 6. 物理内存轮询 & 覆盖清理 */
    zvp_beauty_probe_refresh_physical();
    zvp_beauty_probe_get_snapshot(&s);
    assert(s.avcam_ss_valid && s.avcam_ss_level == 2u);
    assert(s.smooth_src_valid && s.smooth_src[0] == 1u && s.smooth_src[7] == 8u);

    /* tick 200ms 节流与菜单可见性 */
    assert(zvp_beauty_probe_tick(20000u, true));
    assert(!zvp_beauty_probe_tick(20100u, true));
    assert(zvp_beauty_probe_tick(20300u, true));
    assert(!zvp_beauty_probe_tick(20400u, false));

    zvp_beauty_probe_clear_overrides("test");
    zvp_beauty_probe_get_snapshot(&s);
    assert(!s.ss_override_on && !s.static_override_on);
}

static void test_auto_install_retry(void)
{
    reset_mock_env();
    g_mock_loaded = false;
    assert(zvp_beauty_probe_init() != 0);
    zvp_beauty_probe_set_auto_install(true);
    assert(zvp_beauty_probe_get_auto_install());

    /* 模拟 tick 首次重试失败，随后 libObj 就绪再 tick -> 自动挂载成功 */
    (void)zvp_beauty_probe_tick(30000u, false);
    assert(!zvp_beauty_probe_is_hooked());
    g_mock_loaded = true;
    (void)zvp_beauty_probe_tick(32050u, false);
    assert(zvp_beauty_probe_is_hooked());
}

static void test_kknr_levels_and_presets(void)
{
    reset_mock_env();

    /* 1. 低/中/高三档数值递增 */
    zvp_beauty_kknr_params_t lo, md, hi;
    zvp_beauty_kknr_default_params(&lo);
    md = lo; hi = lo;
    zvp_beauty_kknr_fill_level_params(&lo, 0);
    zvp_beauty_kknr_fill_level_params(&md, 1);
    zvp_beauty_kknr_fill_level_params(&hi, 2);
    assert(lo.ss_hi < md.ss_hi && md.ss_hi < hi.ss_hi);
    assert(lo.flat_mylev < md.flat_mylev && md.flat_mylev < hi.flat_mylev);
    assert(lo.lpf_yy < md.lpf_yy && md.lpf_yy < hi.lpf_yy);

    /* 2. sanitize 边界钳位 */
    zvp_beauty_kknr_params_t bad;
    zvp_beauty_kknr_default_params(&bad);
    bad.ss_hi = 9999u; bad.ss_lo = 5000u;
    bad.ss_sz_min = 0u; bad.ss_sz_max = 1u;
    bad.flat_mylev = 9999u; bad.edge_mylev = 9999u;
    bad.lpf_yy = 9999u; bad.lpf_mp = 9999u;
    zvp_beauty_kknr_sanitize_params(&bad);
    assert(bad.ss_hi == 2047u && bad.ss_lo == 2047u);
    assert(bad.ss_sz_min == 1u && bad.ss_sz_max == 2u);
    assert(bad.flat_mylev == 4095u && bad.edge_mylev == 4095u);
    assert(bad.lpf_yy == 2047u && bad.lpf_mp == 2047u);

    /* 3. F1..F4 持久化文件往返 */
    zvp_beauty_kknr_preset_store_t st, rd;
    zvp_beauty_kknr_preset_store_init(&st);
    st.active_slot = 2u;
    st.used[0] = true; st.slots[0] = lo;
    st.used[2] = true; st.slots[2] = hi;
    st.slots[2].ss_hi = 1333u;
    const char *tmp_path = "/tmp/test_beauty_fc_presets.cfg";
    assert(zvp_beauty_kknr_preset_store_save_file(&st, tmp_path) == 0);
    assert(zvp_beauty_kknr_preset_store_load_file(&rd, tmp_path) == 0);
    assert(rd.active_slot == 2u);
    assert(rd.used[0] && !rd.used[1] && rd.used[2] && !rd.used[3]);
    assert(rd.slots[0].ss_hi == lo.ss_hi);
    assert(rd.slots[2].ss_hi == 1333u);
    assert(zvp_beauty_kknr_preset_store_load_file(&rd, "/tmp/no_such_fc_presets.cfg") != 0);
    remove(tmp_path);

    /* 4. 探针快照 + 保存 F2 + restore 保留预设 + enable_active 恢复 F2（不再硬编码重置） */
    assert(zvp_beauty_kknr_probe_and_snapshot() == 0);
    assert(zvp_beauty_kknr_apply_level(1) == 0);
    zvp_beauty_kknr_params_t custom;
    zvp_beauty_kknr_get_params(&custom);
    custom.ss_hi = 910u; custom.ss_lo = 222u; custom.flat_mylev = 333u;
    assert(zvp_beauty_kknr_apply(&custom) == 0);
    assert(zvp_beauty_kknr_save_user_preset(1) == 0); /* 保存到 F2 */

    /* 关掉 FC 开关 -> 硬件还原原厂，但预设 F2 仍在 */
    assert(zvp_beauty_kknr_restore("test_off") == 0);
    zvp_beauty_kknr_params_t cur;
    zvp_beauty_kknr_get_params(&cur);
    assert(!cur.enabled);
    assert(g_mock_kknr[0x4c8u] == 0x00u && g_mock_kknr[0x4c9u] == 0x01u); /* 硬件已还原 256 */

    /* 关闭态切到 F1（空槽）不误开 FC 开关 */
    assert(zvp_beauty_kknr_select_user_preset(0) == 0);
    zvp_beauty_kknr_get_params(&cur);
    assert(!cur.enabled);

    /* 切回 F2（已存）依然不误开 FC 开关，但预载入数值 */
    assert(zvp_beauty_kknr_select_user_preset(1) == 0);
    zvp_beauty_kknr_get_params(&cur);
    assert(!cur.enabled && cur.ss_hi == 910u && cur.flat_mylev == 333u);

    /* 重新开启 FC -> 精准恢复 F2（910/222/333），而非硬编码中/强档 */
    assert(zvp_beauty_kknr_enable_active() == 0);
    zvp_beauty_kknr_get_params(&cur);
    assert(cur.enabled && cur.ss_hi == 910u && cur.ss_lo == 222u && cur.flat_mylev == 333u);
}

int main(void)
{
    test_pure_helpers();
    test_install_fail_closed();
    test_install_and_uninstall();
    test_hooks_observation_and_overrides();
    test_auto_install_retry();
    test_kknr_levels_and_presets();
    zvp_beauty_probe_test_reset();
    printf("[通过] zvp_beauty_probe 全部单元测试通过！\n");
    return 0;
}
