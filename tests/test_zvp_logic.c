#include <math.h>
#include "zvp_core.h"
#include "zvp_abi.h"
#if ZVP_FEAT_SOUND || ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET
#include "zvp_sound.h"
#endif
#if ZVP_FEAT_SOUND
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif
#endif
#if ZVP_FEAT_ASPECT
#include "zvp_aspect.h"
#endif
#if ZVP_FEAT_HIRES
#include "zvp_hires.h"
#include "zvp_opengate.h"
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
#include "zvp_safety_shutter.h"
#endif
#if ZVP_FEAT_FOCUS_BRACKET
#include "zvp_focus_bracket.h"
#endif
#if ZVP_FEAT_FILM_BRACKET
#include "zvp_film_bracket.h"
#endif
#if ZVP_FEAT_DOUBLE_EXP
#include "zvp_double_exp.h"
#include <unistd.h>
#endif
#if ZVP_FEAT_POSE_GUIDE
#include "zvp_pose.h"
#endif
#if ZVP_FEAT_FILE_SHARE
#include "zvp_share.h"
#endif
#if ZVP_FEAT_LUT
#include "zvp_lut.h"
#include "zvp_color_blob.h"
#include "zvp_zplook_builtins.h"
#endif
#if ZVP_FEAT_PALETTE
#include "zvp_palette.h"
#endif
#if ZVP_FEAT_PB_FOCUS
#include "zvp_pb_focus.h"
#endif
#if ZVP_FEAT_FILTER_LOG
#include "zvp_filter_log.h"
#endif
#if ZVP_FEAT_REC_LOCK
#include "zvp_rec_lock.h"
#endif
#if ZVP_ENABLE_RAW14_PATCH
#include "zvp_raw14_patch.h"
#endif
#if ZVP_ENABLE_AWB_PATCH
#include "zvp_awb_patch.h"
#endif

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * Mock 硬件环境（模拟模块映射、只读/可写内存与 Sony Backup）
 * ========================================================================== */

static uint32_t g_mock_mounts = 0;
static bool g_mock_zvp_off_exists = false;
static uint32_t g_mock_sleep_calls = 0;

static uint8_t g_mock_netsvc_mem[64];
static uint8_t g_mock_caution_mem[64];
static bool g_mock_netsvc_loaded = false;
static bool g_mock_caution_loaded = false;

static uint8_t g_mock_bk_5g_enable = 0;
static uint8_t g_mock_bk_ap_pair[2] = { ZVP_WIFI_BAND_24G, 6 };
static uint8_t g_mock_bk_nvram_go = 0x09u;
static uint8_t g_mock_bk_nvram_sta = 0x09u;
static uint8_t g_mock_bk_band_menu = 0x00u;
static uint8_t g_mock_bk_zoom_vals[4] = { 0xFFu, 0xFFu, 0xFFu, 0xFFu };
static uint8_t g_mock_bk_movie_vals[2] = { 0x33u, 0x44u };
static uint32_t g_mock_bk_fail_id = 0u;
static int g_mock_backup_read_count = 0;
static int g_mock_backup_write_count = 0;
static int g_mock_bk_5g_enable_write_count = 0;
static int g_mock_bk_movie_key_write_count = 0;
static int g_mock_bk_zoom_write_counts[4] = { 0, 0, 0, 0 };

static const char *g_mock_kill_path = NULL;

static uint32_t mock_get_mounts(void) { return g_mock_mounts; }
static int mock_file_exists(const char *path)
{
    if (!path) return 0;
    if (!g_mock_zvp_off_exists) {
        return 0;
    }
    const char *target = g_mock_kill_path ? g_mock_kill_path : ZVP_GATE_DISABLE_PATH_FSYS;
    if (strcmp(path, target) == 0) {
        return 1;
    }
    return 0;
}
static void mock_sleep(uint32_t ms) { (void)ms; g_mock_sleep_calls++; }

static uintptr_t mock_find_base(const char *name)
{
    if (strcmp(name, "libNetService.so") == 0 && g_mock_netsvc_loaded) {
        return (uintptr_t)0x10000000u;
    }
    if (strcmp(name, "CautionConfig.so") == 0 && g_mock_caution_loaded) {
        return (uintptr_t)0x20000000u;
    }
    return 0;
}

static int mock_read_mem(uintptr_t addr, void *out, size_t len)
{
    uintptr_t net_target = 0x10000000u + ZVP_OFF_NETSVC_ISVALID_5GHZ;
    uintptr_t cau_target = 0x20000000u + ZVP_OFF_CAUTION_WIFI_CASE;
    if (addr == net_target && len <= sizeof(g_mock_netsvc_mem)) {
        memcpy(out, g_mock_netsvc_mem, len);
        return 0;
    }
    if (addr == cau_target && len <= sizeof(g_mock_caution_mem)) {
        memcpy(out, g_mock_caution_mem, len);
        return 0;
    }
    return -1;
}

static int mock_write_mem(uintptr_t addr, const void *buf, size_t len)
{
    uintptr_t net_target = 0x10000000u + ZVP_OFF_NETSVC_ISVALID_5GHZ;
    uintptr_t cau_target = 0x20000000u + ZVP_OFF_CAUTION_WIFI_CASE;
    if (addr == net_target && len <= sizeof(g_mock_netsvc_mem)) {
        memcpy(g_mock_netsvc_mem, buf, len);
        return 0;
    }
    if (addr == cau_target && len <= sizeof(g_mock_caution_mem)) {
        memcpy(g_mock_caution_mem, buf, len);
        return 0;
    }
    return -1;
}

static int mock_backup_read(uint32_t bkid, void *buf)
{
    g_mock_backup_read_count++;
    if (bkid == ZVP_BKID_WIFI_5G_ENABLE) {
        *(uint8_t *)buf = g_mock_bk_5g_enable;
        return 1;
    }
    if (bkid == ZVP_BKID_WIFI_AP_CH_BAND) {
        memcpy(buf, g_mock_bk_ap_pair, 2);
        return 2;
    }
    if (bkid == ZVP_BKID_WIFI_NVRAM_GO) {
        *(uint8_t *)buf = g_mock_bk_nvram_go;
        return 1;
    }
    if (bkid == ZVP_BKID_WIFI_NVRAM_STA) {
        *(uint8_t *)buf = g_mock_bk_nvram_sta;
        return 1;
    }
    if (bkid == ZVP_BKID_WIFI_BAND_MENU) {
        *(uint8_t *)buf = g_mock_bk_band_menu;
        return 1;
    }
    if (bkid == g_mock_bk_fail_id && g_mock_bk_fail_id != 0u) {
        return -1;
    }
    if (bkid == ZVP_BKID_KEY_C4_STILL)      { *(uint32_t *)buf = g_mock_bk_zoom_vals[0]; return 1; }
    if (bkid == ZVP_BKID_KEY_C4_MOVIE)      { *(uint32_t *)buf = g_mock_bk_zoom_vals[1]; return 1; }
    if (bkid == ZVP_BKID_KEY_VSLOT_B_STILL) { *(uint32_t *)buf = g_mock_bk_zoom_vals[2]; return 1; }
    if (bkid == ZVP_BKID_KEY_VSLOT_B_MOVIE) { *(uint32_t *)buf = g_mock_bk_zoom_vals[3]; return 1; }
    if (bkid == 0x010709A7u)                { *(uint32_t *)buf = g_mock_bk_movie_vals[0]; return 1; }
    if (bkid == 0x01071CE7u)                { *(uint32_t *)buf = g_mock_bk_movie_vals[1]; return 1; }
    return -1;
}

static int mock_backup_write(uint32_t subsys, uint32_t bkid, const void *buf)
{
    assert(subsys == (bkid >> 16));
    g_mock_backup_write_count++;
    if (bkid == ZVP_BKID_WIFI_5G_ENABLE) {
        g_mock_bk_5g_enable_write_count++;
        g_mock_bk_5g_enable = *(const uint8_t *)buf;
        return 1;
    }
    if (bkid == ZVP_BKID_WIFI_AP_CH_BAND) {
        memcpy(g_mock_bk_ap_pair, buf, 2);
        return 2;
    }
    if (bkid == ZVP_BKID_WIFI_NVRAM_GO) {
        g_mock_bk_nvram_go = *(const uint8_t *)buf;
        return 1;
    }
    if (bkid == ZVP_BKID_WIFI_NVRAM_STA) {
        g_mock_bk_nvram_sta = *(const uint8_t *)buf;
        return 1;
    }
    if (bkid == ZVP_BKID_WIFI_BAND_MENU) {
        g_mock_bk_band_menu = *(const uint8_t *)buf;
        return 1;
    }
    if (bkid == g_mock_bk_fail_id && g_mock_bk_fail_id != 0u) {
        return -1;
    }
    if (bkid == ZVP_BKID_KEY_C4_STILL)      { g_mock_bk_zoom_write_counts[0]++; g_mock_bk_zoom_vals[0] = (uint8_t)(*(const uint32_t *)buf); return 1; }
    if (bkid == ZVP_BKID_KEY_C4_MOVIE)      { g_mock_bk_zoom_write_counts[1]++; g_mock_bk_zoom_vals[1] = (uint8_t)(*(const uint32_t *)buf); return 1; }
    if (bkid == ZVP_BKID_KEY_VSLOT_B_STILL) { g_mock_bk_zoom_write_counts[2]++; g_mock_bk_zoom_vals[2] = (uint8_t)(*(const uint32_t *)buf); return 1; }
    if (bkid == ZVP_BKID_KEY_VSLOT_B_MOVIE) { g_mock_bk_zoom_write_counts[3]++; g_mock_bk_zoom_vals[3] = (uint8_t)(*(const uint32_t *)buf); return 1; }
    if (bkid == 0x010709A7u)                { g_mock_bk_movie_key_write_count++; g_mock_bk_movie_vals[0] = (uint8_t)(*(const uint32_t *)buf); return 1; }
    if (bkid == 0x01071CE7u)                { g_mock_bk_movie_key_write_count++; g_mock_bk_movie_vals[1] = (uint8_t)(*(const uint32_t *)buf); return 1; }
    return -1;
}

static void reset_mocks(void)
{
    g_mock_mounts = 0;
    g_mock_zvp_off_exists = false;
    g_mock_kill_path = NULL;
    g_mock_sleep_calls = 0;
    g_mock_netsvc_loaded = true;
    g_mock_caution_loaded = true;
    memcpy(g_mock_netsvc_mem, ZVP_ORIG_ISVALID_5GHZ, 4);
    g_mock_caution_mem[0] = ZVP_ORIG_CAUTION_BYTE;
    g_mock_bk_5g_enable = 0;
    g_mock_bk_ap_pair[0] = ZVP_WIFI_BAND_24G;
    g_mock_bk_ap_pair[1] = 6;
    g_mock_bk_nvram_go = 0x09u;
    g_mock_bk_nvram_sta = 0x09u;
    g_mock_bk_band_menu = 0x00u;
    memset(g_mock_bk_zoom_vals, 0xFF, sizeof(g_mock_bk_zoom_vals));
    g_mock_bk_movie_vals[0] = 0x33u;
    g_mock_bk_movie_vals[1] = 0x44u;
    g_mock_bk_fail_id = 0u;
    g_mock_backup_read_count = 0;
    g_mock_backup_write_count = 0;
    g_mock_bk_5g_enable_write_count = 0;
    g_mock_bk_movie_key_write_count = 0;
    memset(g_mock_bk_zoom_write_counts, 0, sizeof(g_mock_bk_zoom_write_counts));
}

/* ============================================================================
 * 测试用例集
 * ========================================================================== */

static void test_gate_logic(void)
{
    zvp_gate_ops_t ops = { mock_get_mounts, mock_file_exists, mock_sleep };

    /* 1. 仅存在机内虚拟 A: 盘 (bit 0) 模拟未插 SD 卡，应静默禁用 */
    reset_mocks();
    g_mock_mounts = ZVP_FSYS_DRIVE_A_BIT;
    assert(zvp_gate_evaluate_boot(&ops, 300, 100) == ZVP_GATE_DISABLED_NO_CARD);
    assert(g_mock_sleep_calls == 3);

    /* 2. 有 SD 卡 (B: bit 1) 但存在 B:/ZVP_OFF 应熔断禁用 */
    reset_mocks();
    g_mock_mounts = ZVP_FSYS_DRIVE_A_BIT | ZVP_FSYS_DRIVE_B_BIT;
    g_mock_zvp_off_exists = true;
    g_mock_kill_path = "B:/ZVP_OFF";
    assert(zvp_gate_evaluate_boot(&ops, 300, 100) == ZVP_GATE_DISABLED_KILL_FILE);

    /* 3. 兼容 Windows 新建空文件误存为 B:/ZVP_OFF.TXT 时同样应熔断禁用 */
    reset_mocks();
    g_mock_mounts = ZVP_FSYS_DRIVE_A_BIT | ZVP_FSYS_DRIVE_B_BIT;
    g_mock_zvp_off_exists = true;
    g_mock_kill_path = "B:/ZVP_OFF.TXT";
    assert(zvp_gate_evaluate_boot(&ops, 300, 100) == ZVP_GATE_DISABLED_KILL_FILE);

    /* 4. 存在 ZVP_UNINSTALL 时应优先判定彻底卸载模式 */
    reset_mocks();
    g_mock_mounts = ZVP_FSYS_DRIVE_A_BIT | ZVP_FSYS_DRIVE_B_BIT;
    g_mock_zvp_off_exists = true;
    g_mock_kill_path = "B:/ZVP_UNINSTALL";
    assert(zvp_gate_evaluate_boot(&ops, 300, 100) == ZVP_GATE_DISABLED_UNINSTALL);

    /* 5. 有 SD 卡 (A: + B:) 且无禁用文件应允许加载 */
    reset_mocks();
    g_mock_mounts = ZVP_FSYS_DRIVE_A_BIT | ZVP_FSYS_DRIVE_B_BIT;
    g_mock_zvp_off_exists = false;
    assert(zvp_gate_evaluate_boot(&ops, 300, 100) == ZVP_GATE_ALLOW);
}

#if ZVP_FEAT_WIFI5G
static void test_wifi5g_cn_lazy_patch_and_recovery(void)
{
    reset_mocks();
    zvp_wifi5g_platform_ops_t pops = {
        mock_find_base, mock_read_mem, mock_write_mem, mock_backup_read, mock_backup_write
    };
    zvp_wifi5g_ctx_t wifi;
    zvp_wifi5g_init(&wifi, &pops);

    /* 模拟 libNetService.so 懒加载场景，默认固定中国区 XR76/143 + Auto 信道 */
    g_mock_netsvc_loaded = false;
    assert(zvp_wifi5g_set_enabled(&wifi, true) == 0);
    assert(wifi.state == ZVP_PATCH_WAIT_NETSVC);
    assert(!wifi.net_patched && wifi.caution_patched);
    assert(g_mock_bk_ap_pair[0] == ZVP_WIFI_BAND_5G);
    assert(g_mock_bk_ap_pair[1] == ZVP_WIFI_CH_AUTO);
    assert(g_mock_bk_nvram_go == ZVP_WIFI_NVRAM_CN_GO);
    assert(g_mock_bk_nvram_sta == ZVP_WIFI_NVRAM_CN_STA);
    assert(g_mock_bk_band_menu == 0x01u);
    assert(g_mock_bk_5g_enable_write_count == 0);
    assert(wifi.backup_applied);
    int writes_after_enable = g_mock_backup_write_count;
    assert(writes_after_enable == 4);

    /* 等待 libNetService.so 期间多次 poll 绝不得重复写 NVRAM Backup */
    for (int i = 0; i < 5; ++i) {
        zvp_wifi5g_poll(&wifi);
    }
    assert(wifi.state == ZVP_PATCH_WAIT_NETSVC);
    assert(g_mock_backup_write_count == writes_after_enable);

    /* libNetService.so 加载后 poll 自动补齐补丁，且仍不重复写 Backup */
    g_mock_netsvc_loaded = true;
    zvp_wifi5g_poll(&wifi);
    assert(wifi.state == ZVP_PATCH_ACTIVE);
    assert(wifi.net_patched);
    assert(g_mock_backup_write_count == writes_after_enable);
    assert(memcmp(g_mock_netsvc_mem, ZVP_PATCH_ISVALID_5GHZ, 4) == 0);
    assert(g_mock_caution_mem[0] == ZVP_PATCH_CAUTION_BYTE);

    /* 关闭 5GHz 后再开启：先验证恢复至原厂 2.4GHz {1, 6} 及原厂 NVRAM 0x09/0x09/0x00 */
    assert(zvp_wifi5g_set_enabled(&wifi, false) == 0);
    assert(g_mock_bk_ap_pair[0] == ZVP_WIFI_BAND_24G);
    assert(g_mock_bk_ap_pair[1] == 6);
    assert(g_mock_bk_nvram_go == 0x09u);
    assert(g_mock_bk_nvram_sta == 0x09u);
    assert(g_mock_bk_band_menu == 0x00u);
    assert(zvp_wifi5g_set_enabled(&wifi, true) == 0);
    assert(g_mock_bk_nvram_go == ZVP_WIFI_NVRAM_CN_GO);
    assert(g_mock_bk_nvram_sta == ZVP_WIFI_NVRAM_CN_STA);

    /* 安全复位两步确认：超时重设 + 3秒内二次点击回滚原字节 */
    zvp_recovery_ctx_t rec;
    zvp_recovery_init(&rec);
    assert(zvp_recovery_trigger(&rec, &wifi, 1000) == ZVP_REC_ARMED);
    zvp_recovery_tick(&rec, 4100);
    assert(rec.phase == ZVP_REC_IDLE);

    assert(zvp_recovery_trigger(&rec, &wifi, 5000) == ZVP_REC_ARMED);
    assert(zvp_recovery_trigger(&rec, &wifi, 6200) == ZVP_REC_DONE);
    assert(!wifi.enabled && wifi.state == ZVP_PATCH_IDLE);
    assert(memcmp(g_mock_netsvc_mem, ZVP_ORIG_ISVALID_5GHZ, 4) == 0);
    assert(g_mock_caution_mem[0] == ZVP_ORIG_CAUTION_BYTE);
    assert(g_mock_bk_ap_pair[0] == ZVP_WIFI_BAND_24G);
    assert(g_mock_bk_ap_pair[1] == 6);
    assert(g_mock_bk_nvram_go == 0x09u);
    assert(g_mock_bk_nvram_sta == 0x09u);
    assert(g_mock_bk_band_menu == 0x00u);
    assert(g_mock_bk_5g_enable_write_count == 0);
}

static void test_wifi5g_byte_mismatch_guard(void)
{
    reset_mocks();
    zvp_wifi5g_platform_ops_t pops = {
        mock_find_base, mock_read_mem, mock_write_mem, mock_backup_read, mock_backup_write
    };
    zvp_wifi5g_ctx_t wifi;
    zvp_wifi5g_init(&wifi, &pops);

    /* 破坏原机器码（模拟未知固件偏移），必须拒绝写入并返回错误 */
    g_mock_netsvc_mem[0] = 0xAA;
    assert(zvp_wifi5g_set_enabled(&wifi, true) != 0);
    assert(wifi.state == ZVP_PATCH_ERROR);
    assert(g_mock_netsvc_mem[0] == 0xAA);

    /* 按需激活模式：仅开启能力偏好时不写入 Backup、不激活补丁；启用 Wi-Fi 时才启动 */
    reset_mocks();
    g_mock_netsvc_loaded = false;
    g_mock_caution_loaded = false;
    zvp_wifi5g_init(&wifi, &pops);
    zvp_wifi5g_set_armed(&wifi, true);
    assert(wifi.enabled && wifi.armed_only && wifi.state == ZVP_PATCH_IDLE);
    assert(!wifi.backup_applied && !wifi.net_patched && !wifi.caution_patched);
    assert(g_mock_backup_write_count == 0);
    zvp_wifi5g_poll(&wifi);
    assert(wifi.armed_only && wifi.state == ZVP_PATCH_IDLE && g_mock_backup_write_count == 0);

    /* 未实际激活直接关闭：零 Backup 恢复写入 */
    zvp_wifi5g_set_armed(&wifi, false);
    assert(!wifi.enabled && !wifi.armed_only && wifi.state == ZVP_PATCH_IDLE);
    assert(g_mock_backup_write_count == 0);

    /* 再次待命，模拟原厂加载 libNetService.so 后自动激活 */
    zvp_wifi5g_set_armed(&wifi, true);
    assert(wifi.armed_only && g_mock_backup_write_count == 0);
    g_mock_netsvc_loaded = true;
    g_mock_caution_loaded = true;
    zvp_wifi5g_poll(&wifi);
    assert(!wifi.armed_only && wifi.state == ZVP_PATCH_ACTIVE);
    assert(wifi.backup_applied && wifi.net_patched && wifi.caution_patched);
    assert(g_mock_backup_write_count > 0);
    assert(g_mock_bk_ap_pair[0] == ZVP_WIFI_BAND_5G);

    /* 模拟插件无线文件共享主动调用 Wi-Fi（libNetService.so 未加载时也立即激活） */
    reset_mocks();
    g_mock_netsvc_loaded = false;
    g_mock_caution_loaded = false;
    zvp_wifi5g_init(&wifi, &pops);
    zvp_wifi5g_set_armed(&wifi, true);
    assert(wifi.armed_only && g_mock_backup_write_count == 0);
    assert(zvp_wifi5g_activate_if_armed(&wifi) == 0);
    assert(!wifi.armed_only && wifi.backup_applied && wifi.state == ZVP_PATCH_WAIT_NETSVC);
    assert(g_mock_bk_ap_pair[0] == ZVP_WIFI_BAND_5G);
}
#endif /* ZVP_FEAT_WIFI5G */

static void test_input_c1_and_flip(void)
{
    zvp_input_state_t st;
    zvp_input_init(&st, ZVP_KEY_C1_DEFAULT);

    /* 1. 默认：C1 短按为「插件菜单呼出键」槽位；按下暂扣，短按松手时切换菜单并吞掉事件，
     *    伴生散焦码 0x15010310 同样被吞掉 */
    assert(zvp_key_remap_slot_is_menu_hotkey(&st.remap_cfg, ZVP_RK_C1, false));
    uint32_t act = zvp_input_process_key(&st, ZVP_KEY_C1_DEFAULT, true, 0);
    assert(act == ZVP_ACT_CONSUME_SYS);
    assert(!st.menu_visible);
    assert(zvp_input_process_key(&st, ZVP_KEY_C1_DEFOCUS_AUX, true, 4) == ZVP_ACT_CONSUME_SYS);
    act = zvp_input_process_key(&st, ZVP_KEY_C1_DEFAULT, false, 50);
    assert((act & ZVP_ACT_TOGGLE_MENU) && (act & ZVP_ACT_CONSUME_SYS));
    assert(st.menu_visible);
    assert(zvp_input_process_key(&st, ZVP_KEY_C1_DEFOCUS_AUX, false, 54) == ZVP_ACT_CONSUME_SYS);

    /* 再按关闭菜单 */
    assert(zvp_input_process_key(&st, ZVP_KEY_C1_DEFAULT, true, 100) == ZVP_ACT_CONSUME_SYS);
    act = zvp_input_process_key(&st, ZVP_KEY_C1_DEFAULT, false, 150);
    assert((act & ZVP_ACT_TOGGLE_MENU) && (act & ZVP_ACT_CONSUME_SYS));
    assert(!st.menu_visible);

    /* 2. 长按未配置功能：按住超过 500ms 松手仍回落短按功能（按住呼出键不会没反应） */
    assert(zvp_input_process_key(&st, ZVP_KEY_C1_DEFAULT, true, 200) == ZVP_ACT_CONSUME_SYS);
    act = zvp_input_process_key(&st, ZVP_KEY_C1_DEFAULT, false, 900);
    assert((act & ZVP_ACT_TOGGLE_MENU) && (act & ZVP_ACT_CONSUME_SYS));
    assert(st.menu_visible);
    assert(zvp_input_process_key(&st, ZVP_KEY_C1_DEFAULT, true, 1000) == ZVP_ACT_CONSUME_SYS);
    act = zvp_input_process_key(&st, ZVP_KEY_C1_DEFAULT, false, 1050);
    assert(!st.menu_visible);

    /* 3. 长按配置为插件功能：按住超 500ms 由 tick 立即触发；松手及伴生散焦事件全被吞掉 */
    st.remap_cfg.keys[ZVP_RK_C1].long_act = zvp_ract_plugin(ZVP_RPF_TOGGLE_MENU);
    memset(&st.remap_state, 0, sizeof(st.remap_state));
    assert(zvp_input_process_key(&st, ZVP_KEY_C1_DEFAULT, true, 1100) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_C1_DEFOCUS_AUX, true, 1102) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_tick(&st, 1599) == ZVP_ACT_NONE);
    act = zvp_input_tick(&st, 1600);
    assert((act & ZVP_ACT_TOGGLE_MENU) && (act & ZVP_ACT_CONSUME_SYS));
    assert(st.menu_visible);
    assert(zvp_input_process_key(&st, ZVP_KEY_C1_DEFAULT, false, 1700) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_C1_DEFOCUS_AUX, false, 1702) == ZVP_ACT_CONSUME_SYS);

    /* 4. 菜单开启时拦截方向键、OK键、滚轮与触摸，且 MENU 键不关闭菜单（只用 C1 开关） */
    assert(zvp_input_process_key(&st, ZVP_KEY_DOWN, true, 2700) == (ZVP_ACT_NAV_DOWN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_LEFT, true, 2702) == (ZVP_ACT_NAV_LEFT | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_RIGHT, true, 2704) == (ZVP_ACT_NAV_RIGHT | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ENTER, true, 2706) == (ZVP_ACT_NAV_ENTER | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_MENU, true, 2710) == ZVP_ACT_CONSUME_SYS);
    assert(st.menu_visible);
    assert(zvp_input_process_key(&st, ZVP_KEY_LEGACY_MENU, true, 2720) == ZVP_ACT_CONSUME_SYS);
    assert(st.menu_visible);

    /* 4b. 菜单开启时按电源/关机键绝不消费（无 CONSUME_SYS），顺手关菜单刷盘并直通原厂关机 */
    act = zvp_input_process_key(&st, ZVP_KEY_POWER, true, 2730);
    assert(act == ZVP_ACT_CLOSE_MENU);
    assert((act & ZVP_ACT_CONSUME_SYS) == 0u);
    assert(!st.menu_visible);
    assert(zvp_input_process_key(&st, ZVP_KEY_POWER, false, 2740) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, 0x15010012u, true, 2745) == ZVP_ACT_NONE);

    /* 4c. 关机瞬态静默状态机：关机置位后传感器噪声/0码维持静默，电源复位或实体按键唤醒恢复 */
    volatile bool pwr_off_seen = false;
    assert(!zvp_input_step_power_state(&pwr_off_seen, 0x150780c0u, 1u));
    assert(!pwr_off_seen);
    assert(!zvp_input_step_power_state(&pwr_off_seen, ZVP_KEY_POWER, 1u));
    assert(pwr_off_seen);
    assert(!zvp_input_step_power_state(&pwr_off_seen, 0x150780c0u, 1u));
    assert(!zvp_input_step_power_state(&pwr_off_seen, 0u, 0u));
    assert(pwr_off_seen);
    assert(zvp_input_step_power_state(&pwr_off_seen, ZVP_KEY_C1_DEFAULT, 1u));
    assert(!pwr_off_seen);
    assert(!zvp_input_step_power_state(&pwr_off_seen, 0x15010012u, 1u));
    assert(pwr_off_seen);
    assert(zvp_input_step_power_state(&pwr_off_seen, 0x15010012u, 0u));
    assert(!pwr_off_seen);

    /* 4d. 自动省电挂起静默 (Issue #152)：传感器噪声/0码/电源关机按下保持挂起，实体键或电源松开解除 */
    volatile bool susp_active = false;
    assert(!zvp_input_clear_suspend_on_input(&susp_active, ZVP_KEY_C1_DEFAULT, 1u));
    susp_active = true;
    assert(!zvp_input_clear_suspend_on_input(&susp_active, 0x150780c0u, 1u));
    assert(!zvp_input_clear_suspend_on_input(&susp_active, 0u, 0u));
    assert(!zvp_input_clear_suspend_on_input(&susp_active, ZVP_KEY_POWER, 1u));
    assert(susp_active);
    assert(zvp_input_clear_suspend_on_input(&susp_active, ZVP_KEY_C1_DEFAULT, 1u));
    assert(!susp_active);
    assert(!zvp_input_clear_suspend_on_input(&susp_active, ZVP_KEY_C1_DEFAULT, 1u));
    susp_active = true;
    assert(zvp_input_clear_suspend_on_input(&susp_active, 0x15010012u, 0u));
    assert(!susp_active);

    /* 重新按 C1（长按插件动作）打开菜单继续后续滚轮与触摸测试 */
    assert(zvp_input_process_key(&st, ZVP_KEY_C1_DEFAULT, true, 2750) == ZVP_ACT_CONSUME_SYS);
    assert((zvp_input_tick(&st, 3260) & ZVP_ACT_TOGGLE_MENU) != 0u);
    assert(zvp_input_process_key(&st, ZVP_KEY_C1_DEFAULT, false, 3300) == ZVP_ACT_CONSUME_SYS);
    assert(st.menu_visible);
    assert(zvp_input_process_dial(&st, ZVP_KEY_DIAL_WHEEL, 1) == (ZVP_ACT_DIAL_NEXT | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_dial(&st, ZVP_KEY_DIAL_TOP, -1) == (ZVP_ACT_DIAL_PREV | ZVP_ACT_CONSUME_SYS));
    zvp_input_update_flip(&st, true);
    assert(zvp_input_is_ui_rotated_180(&st));
    uint32_t tact = zvp_input_process_touch(&st, 100, 50, true);
    assert((tact & ZVP_ACT_TOUCH_DOWN) && (tact & ZVP_ACT_CONSUME_SYS));
    assert(st.touch_x == 539 && st.touch_y == 429);
    zvp_input_process_touch(&st, 100, 50, false);

    /* 取消翻转跟随，坐标应保持原样，并校验 w1 高16位=X / 低16位=Y 解包 */
    zvp_input_set_auto_flip(&st, false);
    assert(!zvp_input_is_ui_rotated_180(&st));
    uint32_t packed_w1 = ((uint32_t)550u << 16) | 75u; /* 右上角开关胶囊 (x=550, y=75) */
    assert(ZVP_TOUCH_UNPACK_X(packed_w1) == 550);
    assert(ZVP_TOUCH_UNPACK_Y(packed_w1) == 75);
    zvp_input_process_touch(&st, ZVP_TOUCH_UNPACK_X(packed_w1), ZVP_TOUCH_UNPACK_Y(packed_w1), true);
    assert(st.touch_x == 550 && st.touch_y == 75);
    assert(ZVP_EV_ENTER_PRESS == 0x15010042u);
    assert(ZVP_EV_ENTER_RELEASE == 0x15010041u);
}

#if ZVP_FEAT_WIFI5G
static void test_wifi5g_dirty_backup_self_heal(void)
{
    reset_mocks();
    /* 模拟旧版插件遗留的脏数据 {0x00, 0x01} */
    g_mock_bk_ap_pair[0] = 0x00u;
    g_mock_bk_ap_pair[1] = 0x01u;
    zvp_wifi5g_platform_ops_t pops = {
        mock_find_base, mock_read_mem, mock_write_mem, mock_backup_read, mock_backup_write
    };
    zvp_wifi5g_ctx_t wifi;
    zvp_wifi5g_init(&wifi, &pops);

    /* 开机心跳 poll 自动把非法 {0x00, 0x01} 自愈回 {band=1, ch=0xFF} */
    zvp_wifi5g_poll(&wifi);
    assert(wifi.backup_initialized);
    assert(g_mock_bk_ap_pair[0] == ZVP_WIFI_BAND_24G);
    assert(g_mock_bk_ap_pair[1] == ZVP_WIFI_CH_AUTO);
    assert(g_mock_bk_5g_enable_write_count == 0);
}
#endif /* ZVP_FEAT_WIFI5G */

#if ZVP_FEAT_SOUND
static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}
#endif

static void test_mini_widget_touch_isolation(void)
{
    zvp_input_state_t st;
    zvp_input_init(&st, ZVP_KEY_C1_DEFAULT);
    assert(!st.menu_visible);

    /* 悬浮窗显示在左上角 (10, 10, 252x46) */
    zvp_input_set_mini_widget(&st, true, 10, 10, 252, 46);
    assert(zvp_input_point_in_mini(&st, 10, 10));
    assert(zvp_input_point_in_mini(&st, 261, 55));
    assert(!zvp_input_point_in_mini(&st, 262, 55));
    assert(!zvp_input_point_in_mini(&st, 320, 240));

    /* 1. 悬浮窗外点击：必须完全透传 ZVP_ACT_NONE 给索尼触摸对焦 */
    assert(zvp_input_process_touch(&st, 320, 240, true) == ZVP_ACT_NONE);
    assert(!st.mini_touch_active);
    assert(zvp_input_process_touch(&st, 320, 240, false) == ZVP_ACT_NONE);

    /* 2. 悬浮窗内点击：必须独占消费 DOWN -> MOVE -> UP */
    uint32_t d = zvp_input_process_touch(&st, 50, 30, true);
    assert((d & ZVP_ACT_CONSUME_SYS) && (d & ZVP_ACT_TOUCH_DOWN));
    assert(st.mini_touch_active && st.mini_suppress_release);
    assert(st.touch_x == 50 && st.touch_y == 30);

    uint32_t m = zvp_input_process_touch(&st, 55, 32, true);
    assert((m & ZVP_ACT_CONSUME_SYS) && (m & ZVP_ACT_TOUCH_MOVE));

    uint32_t u = zvp_input_process_touch(&st, 55, 32, false);
    assert((u & ZVP_ACT_CONSUME_SYS) && (u & ZVP_ACT_TOUCH_UP));
    assert(!st.mini_touch_active);
    assert(st.mini_suppress_release);

    /* 3. 开启 180 度翻转时，物理右下角 (620, 460) -> 逻辑 (19, 19)，命中悬浮窗 */
    zvp_input_update_flip(&st, true);
    uint32_t d_flip = zvp_input_process_touch(&st, 620, 460, true);
    assert((d_flip & ZVP_ACT_CONSUME_SYS) && (d_flip & ZVP_ACT_TOUCH_DOWN));
    assert(st.touch_x == 19 && st.touch_y == 19);
    (void)zvp_input_process_touch(&st, 620, 460, false);

    /* 4. 菜单关闭且未开启悬浮窗时，左上角也必须透传 */
    zvp_input_set_mini_widget(&st, false, 10, 10, 252, 46);
    assert(zvp_input_process_touch(&st, 620, 460, true) == ZVP_ACT_NONE);
}

#if ZVP_FEAT_SOUND
static void test_sound_wav_and_f0_conversion(void)
{
    /* 1. 构造 44.1kHz Stereo 16-bit PCM WAV (441 帧 ≈ 10ms) */
    const uint32_t frames = 441u;
    const uint32_t data_bytes = frames * 4u;
    const uint32_t wav_bytes = 44u + data_bytes;
    uint8_t wav[44u + 441u * 4u];
    memset(wav, 0, sizeof(wav));
    memcpy(wav, "RIFF", 4);
    put_le32(wav + 4, wav_bytes - 8u);
    memcpy(wav + 8, "WAVE", 4);
    memcpy(wav + 12, "fmt ", 4);
    put_le32(wav + 16, 16u);
    put_le16(wav + 20, 1u);
    put_le16(wav + 22, 2u);
    put_le32(wav + 24, 44100u);
    put_le32(wav + 28, 44100u * 4u);
    put_le16(wav + 32, 4u);
    put_le16(wav + 34, 16u);
    memcpy(wav + 36, "data", 4);
    put_le32(wav + 40, data_bytes);
    for (uint32_t i = 0; i < frames; i++) {
        int16_t s = (int16_t)((i % 20u < 10u) ? 12000 : -12000);
        put_le16(wav + 44u + i * 4u, (uint16_t)s);
        put_le16(wav + 44u + i * 4u + 2u, (uint16_t)s);
    }

    zvp_wav_format_t fmt;
    assert(zvp_wav_parse(wav, sizeof(wav), &fmt) == 0);
    assert(fmt.channels == 2u && fmt.sample_rate == 44100u && fmt.bits_per_sample == 16u);
    assert(fmt.frames == frames);

    uint8_t f0[4096];
    size_t f0_len = 0u;
    assert(zvp_wav_to_f0(wav, sizeof(wav), f0, sizeof(f0), &f0_len) == 0);
    /* 10ms @ 24kHz = 240 samples -> ceil(240 / 31) = 8 blocks = 256 bytes */
    assert(f0_len == 8u * 32u);
    for (size_t b = 0; b < f0_len / 32u; b++) {
        assert(f0[b * 32u] <= 7u);
    }

    /* 2. 验证内置 F0 预设解码与 fopen 路径映射 */
    static uint8_t f0_builtin[32768];
    size_t b0 = zvp_sound_build_builtin_f0(0u, f0_builtin, sizeof(f0_builtin));
    /* 苏哈.WAV: 24kHz 4080 帧 -> ceil(4080 / 31) = 132 块 = 4224 字节 */
    assert(b0 == 132u * 32u);
    for (size_t b = 0; b < b0 / 32u; b++) {
        assert(f0_builtin[b * 32u] <= 7u);
    }
    size_t b1 = zvp_sound_build_builtin_f0(1u, f0_builtin, sizeof(f0_builtin));
    /* 传奇连拍王.wav: 24kHz 24000 帧 -> ceil(24000 / 31) = 775 块 = 24800 字节 */
    assert(b1 == 775u * 32u);
    for (size_t b = 0; b < b1 / 32u; b++) {
        assert(f0_builtin[b * 32u] <= 7u);
    }
    assert(strcmp(zvp_sound_remap_fopen_path("/usr/share/avsystemsound/zvp_slot_2d.bin"),
                  ZVP_SOUND_ACTIVE_BIN_PATH) == 0);
    assert(strcmp(zvp_sound_remap_fopen_path("/usr/share/avsystemsound/beeplist.txt"),
                  "/usr/share/avsystemsound/beeplist.txt") == 0);

    /* 3. 验证音频列表初始化、默认首位顺序（苏哈在前）、切换与写盘 */
    zvp_sound_mgr_t mgr;
    memset(&mgr, 0, sizeof(mgr));
    snprintf(mgr.override_dir, sizeof(mgr.override_dir), "/nonexistent_zvp_dir");
    snprintf(mgr.active_bin_path, sizeof(mgr.active_bin_path), "zvp_test_shutter.bin");
    zvp_sound_scan(&mgr);
    assert(mgr.count == 2u);
    assert(mgr.items[0].is_builtin && mgr.items[0].builtin_id == 0u);
    assert(mgr.items[1].is_builtin && mgr.items[1].builtin_id == 1u);
    assert(strcmp(mgr.items[0].name, "内置: 苏哈") == 0);
    assert(strcmp(mgr.items[1].name, "内置: 传奇连拍王") == 0);
    assert(strcmp(mgr.selected_name, "内置: 苏哈") == 0);
    assert(zvp_sound_select(&mgr, 0u));
    assert(mgr.prepared && mgr.last_f0_bytes == 132u * 32u);
    assert(zvp_sound_has_active_remap());
    zvp_sound_next(&mgr);
    assert(mgr.selected_idx == 1u);
    assert(mgr.prepared && mgr.last_f0_bytes == 775u * 32u);
    zvp_sound_prev(&mgr);
    assert(mgr.selected_idx == 0u);

    /* 4. 回归测试：SysSndData 布局 (ZVP_SYSSND_ADF_OFF == 10860) 与错位低地址指针防护 */
    static uint8_t mock_sys_snd[11248];
    memset(mock_sys_snd, 0, sizeof(mock_sys_snd));
    for (uint32_t sid = 0u; sid < 67u; sid++) {
        uint8_t *ent = mock_sys_snd + 140u + (size_t)sid * 160u;
        *(uint32_t *)(ent + 0u) = sid;
        snprintf((char *)(ent + 8u), 32u, "None");
    }
    /* 在旧错误偏移 10856 放入非指针小整数 2 (模拟 SoundTable[66].field_156)，并在 adfTable[0].isFixed 放 1 */
    *(uint32_t *)(mock_sys_snd + 10856u) = 2u;
    *(uint32_t *)(mock_sys_snd + 10860u + 12u) = 1u; /* adfTable[0].isFixed = 1 -> 旧代码在 i=1 时将其当指针 */
    *(uint32_t *)(mock_sys_snd + 10860u + 16u + 4u) = 0x100u; /* adfTable[1].unitHandle != 0 */
    /* adfTable[0] 指向 0x2d 槽位且 status=3，验证会安全跳过 0x2d 并选到 0x2e */
    uint8_t *slot2d = mock_sys_snd + 140u + (size_t)0x2du * 160u;
    memcpy(mock_sys_snd + 10860u + 0u, &slot2d, sizeof(slot2d));
    *(uint32_t *)(mock_sys_snd + 10860u + 8u) = 3u;
    /* adfTable[2] 放入越界野指针，验证边界防护不会解引用 */
    uintptr_t wild_ptr = 0x12345u;
    memcpy(mock_sys_snd + 10860u + 32u + 0u, &wild_ptr, sizeof(wild_ptr));
    *(uint32_t *)(mock_sys_snd + 10860u + 32u + 8u) = 3u;

    zvp_sound_on_sys_data(mock_sys_snd);
    mgr.slot_cursor = 0u;
    assert(zvp_sound_select(&mgr, 0u));
    assert(mgr.active_slot == 0x2eu);
    assert(strcmp((const char *)(mock_sys_snd + 140u + (size_t)0x2eu * 160u + 8u), "zvp_slot_2e.bin") == 0);
    assert(*(uint32_t *)(mock_sys_snd + 140u + (size_t)0x2eu * 160u + 4u) == 0x00070817u);
    assert(*(uint32_t *)(mock_sys_snd + 140u + (size_t)0x2eu * 160u + 136u) == 2u);

    /* 5. 测试 zvp_sound_play_prepared 非阻塞边界与主机端模拟播音计数 */
    mgr.prepared = false;
    assert(!zvp_sound_play_prepared(&mgr, 1000u));
    assert(zvp_sound_prepare_current(&mgr));
#ifdef _WIN32
    assert(zvp_sound_play_prepared(&mgr, 1000u));
    assert(mgr.play_count == 1u);
#endif

    /* 6. 校验整理后的 assets/sounds 全部示例 WAV 均可成功扫描与转码为 Sony F0，
     *    并模拟 4 个音效多轮回绕与 7 个音效（>4）淘汰 LRU 轮换不溢出、不阻塞 */
    const char *sample_dirs[] = { "assets/sounds", "../assets/sounds" };
    bool checked_samples = false;
    for (size_t d = 0u; d < 2u; d++) {
        zvp_sound_mgr_t smgr;
        memset(&smgr, 0, sizeof(smgr));
        snprintf(smgr.override_dir, sizeof(smgr.override_dir), "%s", sample_dirs[d]);
        snprintf(smgr.active_bin_path, sizeof(smgr.active_bin_path), "%s", "zvp_test_sample.bin");
        zvp_sound_scan(&smgr);
        if (smgr.count > 2u) {
            assert(smgr.count == 7u);
            /* 先在清理后的 mock_sys_snd 上测试 4 个音效多轮切换命中复用（绝不超 4 个且不淘汰） */
            memset(mock_sys_snd, 0, sizeof(mock_sys_snd));
            for (uint32_t sid = 0u; sid < 67u; sid++) {
                uint8_t *ent = mock_sys_snd + 140u + (size_t)sid * 160u;
                *(uint32_t *)(ent + 0u) = sid;
                snprintf((char *)(ent + 8u), 32u, "None");
            }
            zvp_sound_on_sys_data(mock_sys_snd);

            /* 连续切并模拟进入 adfTable (indices 8..11) 前 4 个，再切 8 轮(32次)验证始终命中原 4 槽位且零淘汰 */
            uint8_t round1_slots[4];
            for (uint32_t idx = 0u; idx < 4u; idx++) {
                assert(zvp_sound_select(&smgr, idx));
                round1_slots[idx] = smgr.active_slot;
                uint8_t *ent_addr = mock_sys_snd + 140u + (size_t)smgr.active_slot * 160u;
                uint8_t *adf_ent = mock_sys_snd + 10860u + (size_t)(8u + idx) * 16u;
                memcpy(adf_ent + 0u, &ent_addr, sizeof(ent_addr));
                if (sizeof(ent_addr) <= 4u) {
                    adf_ent[6u] = (uint8_t)(9u + idx);
                }
                *(uint32_t *)(adf_ent + 8u) = 3u;
            }
            assert(smgr.evict_count == 0u);
            for (uint32_t r = 0u; r < 8u; r++) {
                for (uint32_t idx = 0u; idx < 4u; idx++) {
                    assert(zvp_sound_select(&smgr, idx));
                    assert(smgr.active_slot == round1_slots[idx]);
                }
            }
            assert(smgr.evict_count == 0u);

            /* 场景 A: 4 槽均已进 adfTable 后，仅切不听连续切换第 5~7 个：
             * 仅第 5 个淘汰 1 个最旧槽位(evict_count=1)，第 6、7 个原地复用该未播槽位不再增加淘汰 */
            for (uint32_t idx = 4u; idx < smgr.count; idx++) {
                assert(zvp_sound_select(&smgr, idx));
                assert(smgr.prepared);
            }
            assert(smgr.evict_count == 1u);

            /* 场景 B: 模拟每次切换后真实播放(进 adfTable) 2 轮共 7 个音色，并按原厂 LRU 回收模拟 */
            uint32_t evict_before_b = smgr.evict_count;
            uint32_t mock_lru[20];
            memset(mock_lru, 0, sizeof(mock_lru));
            for (uint32_t r = 0u; r < 2u; r++) {
                for (uint32_t idx = 0u; idx < smgr.count; idx++) {
                    assert(zvp_sound_select(&smgr, idx));
                    assert(smgr.prepared);
                    assert(smgr.last_f0_bytes > 0u && (smgr.last_f0_bytes % ZVP_SOUND_F0_BLOCK_BYTES) == 0u);
                    bool found_in_cache = false;
                    for (uint32_t c = 0u; c < ZVP_SOUND_CACHE_SLOTS; c++) {
                        if (smgr.slot_cache[c].occupied && smgr.slot_cache[c].slot == smgr.active_slot) {
                            found_in_cache = true;
                        }
                    }
                    assert(found_in_cache);

                    uint8_t *ent_addr = mock_sys_snd + 140u + (size_t)smgr.active_slot * 160u;
                    bool in_adf = false;
                    uint32_t free_adf = 99u;
                    uint32_t active_adf_cnt = 0u;
                    for (uint32_t a = 0u; a < 20u; a++) {
                        uint8_t *adf_ent = mock_sys_snd + 10860u + (size_t)a * 16u;
                        uint32_t st = *(uint32_t *)(adf_ent + 8u);
                        void *ptr = NULL;
                        memcpy(&ptr, adf_ent + 0u, sizeof(ptr));
                        if (st != 0u) {
                            active_adf_cnt++;
                            if (ptr == ent_addr) {
                                in_adf = true;
                            }
                        } else if (free_adf == 99u && a >= 8u) {
                            free_adf = a;
                        }
                    }
                    if (!in_adf) {
                        /* 当 mock adfTable 8..19 全满时，模拟原厂 ObjSystemSound (0x312434) 持锁 LRU 回收最旧 isFixed=0 槽位
                         * （64 位宿主机下指针占 8B 会覆盖 ent[6..7]，用独立 mock_lru[] 记录 LRU 避免破坏指针高字节） */
                        if (free_adf >= 20u) {
                            uint32_t victim_a = 8u;
                            uint32_t best_lru = 0u;
                            for (uint32_t a = 8u; a < 20u; a++) {
                                uint8_t *cand = mock_sys_snd + 10860u + (size_t)a * 16u;
                                if (cand[12u] == 0u && *(uint32_t *)(cand + 8u) == 3u && mock_lru[a] >= best_lru) {
                                    best_lru = mock_lru[a];
                                    victim_a = a;
                                }
                            }
                            uint8_t *vent = mock_sys_snd + 10860u + (size_t)victim_a * 16u;
                            memset(vent, 0, 16u);
                            mock_lru[victim_a] = 0u;
                            free_adf = victim_a;
                            active_adf_cnt--;
                        }
                        assert(free_adf < 20u);
                        for (uint32_t a = 8u; a < 20u; a++) {
                            uint8_t *ae = mock_sys_snd + 10860u + (size_t)a * 16u;
                            if (*(uint32_t *)(ae + 8u) == 3u) {
                                mock_lru[a]++;
                            }
                        }
                        uint8_t *adf_ent = mock_sys_snd + 10860u + (size_t)free_adf * 16u;
                        memcpy(adf_ent + 0u, &ent_addr, sizeof(ent_addr));
                        if (sizeof(ent_addr) <= 4u) {
                            adf_ent[6u] = (uint8_t)(free_adf + 1u);
                            adf_ent[7u] = 1u;
                        }
                        mock_lru[free_adf] = 1u;
                        *(uint32_t *)(adf_ent + 8u) = 3u;
                        active_adf_cnt++;
                    }
                    /* 插件本地缓存槽位数严格 <= 4，且绝不无锁抹零 adfTable（由原厂持锁 LRU 回收） */
                    uint32_t local_cache_cnt = 0u;
                    for (uint32_t c = 0u; c < ZVP_SOUND_CACHE_SLOTS; c++) {
                        if (smgr.slot_cache[c].occupied) {
                            local_cache_cnt++;
                        }
                    }
                    assert(local_cache_cnt <= ZVP_SOUND_CACHE_SLOTS);
                    assert(active_adf_cnt <= 20u);
                }
            }
            assert(smgr.evict_count > evict_before_b);
            checked_samples = true;
            break;
        }
    }
    assert(checked_samples);
    zvp_sound_on_sys_data(mock_sys_snd);

    /* 6b. 模拟息屏/浅休眠唤醒：在 adfTable[3] 放置系统固定槽位 0x02(isFixed=1)，
     *     在 adfTable[8] 放入插件当前占用的非固定槽位 0x2e(status=3) 并删除缓存 bin，
     *     验证 zvp_sound_invalidate_for_resume() 绝不无锁抹零 adfTable（防止 Linux/RTOS Split-Brain
     *     导致重复注册 adf_id、DMM 泄漏与二次息屏无法亮屏），而是保留旧 adfTable 并自动切换到
     *     全新空闲 SoundTable 槽位（让 ObjSystemSound 持锁重跑 0201 -> 0204(vol 0->7) -> 0203 恢复发声） */
    {
        uint8_t *sys02 = mock_sys_snd + 140u + (size_t)0x02u * 160u;
        uint8_t *adf3 = mock_sys_snd + 10860u + 3u * 16u;
        memcpy(adf3 + 0u, &sys02, sizeof(sys02));
        adf3[6u] = 4u;
        adf3[12u] = 1u; /* isFixed = 1 */
        *(uint32_t *)(adf3 + 8u) = 3u;

        uint8_t old_slot = mgr.active_slot;
        assert(old_slot == 0x2eu);
        uint8_t *old_ent = mock_sys_snd + 140u + (size_t)old_slot * 160u;
        uint8_t *adf8 = mock_sys_snd + 10860u + 8u * 16u;
        memcpy(adf8 + 0u, &old_ent, sizeof(old_ent));
        if (sizeof(old_ent) <= 4u) {
            adf8[6u] = 9u;
        }
        adf8[12u] = 0u; /* isFixed = 0 */
        *(uint32_t *)(adf8 + 8u) = 3u;
        remove("zvp_test_shutter.bin");

        /* 第一次唤醒：旧 adfTable[8] 保持 status=3 不抹零，原地复用 old_slot（永远只占 1 块 APP DMM）并重建 bin */
        zvp_sound_invalidate_for_resume(&mgr, true, "test_resume");
        assert(*(uint32_t *)(adf8 + 8u) == 3u);
        assert(*(uint32_t *)(adf3 + 8u) == 3u);
        assert(mgr.prepared);
        assert(mgr.active_slot == old_slot);
        bool found_old_cache = false;
        for (uint32_t ci = 0u; ci < ZVP_SOUND_CACHE_SLOTS; ci++) {
            if (mgr.slot_cache[ci].occupied && mgr.slot_cache[ci].slot == old_slot) {
                found_old_cache = true;
                break;
            }
        }
        assert(found_old_cache);
        FILE *rebuilt = fopen("zvp_test_shutter.bin", "rb");
        assert(rebuilt != NULL);
        fclose(rebuilt);

        /* 连续第二次唤醒：仍复用同一存活槽位，零新增 APP DMM 占用 */
        zvp_sound_invalidate_for_resume(&mgr, true, "test_resume_2");
        assert(*(uint32_t *)(adf8 + 8u) == 3u);
        assert(mgr.prepared);
        assert(mgr.active_slot == old_slot);

        /* reprepare=false：仅关闭 remap 与 prepared，绝不无锁抹零 adfTable */
        zvp_sound_invalidate_for_resume(&mgr, false, "test_clear");
        assert(!mgr.prepared);
        assert(!zvp_sound_has_active_remap());
        assert(*(uint32_t *)(adf8 + 8u) == 3u);
        assert(*(uint32_t *)(adf3 + 8u) == 3u);
    }

    /* 7. 验证 zvp_sound_reset() 还原 SoundTable 槽位、关闭重映射、重置选择并删除缓存文件 */
    zvp_sound_reset(&mgr);
    assert(!zvp_sound_has_active_remap());
    assert(!mgr.prepared);
    assert(mgr.play_count == 0u);
    assert(mgr.last_f0_bytes == 0u);
    assert(strcmp((const char *)(mock_sys_snd + 140u + (size_t)0x2eu * 160u + 8u), "None") == 0);
    assert(*(uint32_t *)(mock_sys_snd + 140u + (size_t)0x2eu * 160u + 4u) == 0u);
    assert(*(uint32_t *)(mock_sys_snd + 140u + (size_t)0x2eu * 160u + 136u) == 0u);
    assert(fopen("zvp_test_shutter.bin", "rb") == NULL);

    remove("zvp_test_sample.bin");
    remove("zvp_test_shutter.bin");

    /* 8. 回归测试：DMM 单块安全上限与超长 WAV 平滑截断（防 Sony AvbbcFileReader::Read 死循环） */
    assert(zvp_sound_safe_f0_limit_for_block(0u) == 51168u);
    assert(zvp_sound_safe_f0_limit_for_block(51200u) == 51168u);
    assert(zvp_sound_safe_f0_limit_for_block(29440u) == 29408u);
    assert(zvp_sound_max_f0_bytes() == 51168u);
    {
        const char *tmp_dir = "zvp_test_snd_limit_dir";
        const char *tmp_wav = "zvp_test_snd_limit_dir/long_30s.wav";
#ifdef _WIN32
        _mkdir(tmp_dir);
#else
        mkdir(tmp_dir, 0755);
#endif
        const uint32_t l_frames = 72000u; /* 3.0s @ 24kHz mono 16-bit (F0 ~74,336 B > 51,200 B) */
        const uint32_t l_data = l_frames * 2u;
        const uint32_t l_total = 44u + l_data;
        uint8_t *lbuf = (uint8_t *)calloc(1u, l_total);
        assert(lbuf != NULL);
        memcpy(lbuf, "RIFF", 4);
        put_le32(lbuf + 4, l_total - 8u);
        memcpy(lbuf + 8, "WAVE", 4);
        memcpy(lbuf + 12, "fmt ", 4);
        put_le32(lbuf + 16, 16u);
        put_le16(lbuf + 20, 1u);
        put_le16(lbuf + 22, 1u);
        put_le32(lbuf + 24, 24000u);
        put_le32(lbuf + 28, 24000u * 2u);
        put_le16(lbuf + 32, 2u);
        put_le16(lbuf + 34, 16u);
        memcpy(lbuf + 36, "data", 4);
        put_le32(lbuf + 40, l_data);
        for (uint32_t i = 0u; i < l_frames; i++) {
            int16_t s = (int16_t)((i % 48u < 24u) ? 10000 : -10000);
            put_le16(lbuf + 44u + i * 2u, (uint16_t)s);
        }
        FILE *lfp = fopen(tmp_wav, "wb");
        assert(lfp != NULL);
        assert(fwrite(lbuf, 1u, l_total, lfp) == l_total);
        fclose(lfp);
        free(lbuf);

        zvp_sound_mgr_t lmgr;
        memset(&lmgr, 0, sizeof(lmgr));
        snprintf(lmgr.override_dir, sizeof(lmgr.override_dir), "%s", tmp_dir);
        snprintf(lmgr.active_bin_path, sizeof(lmgr.active_bin_path), "zvp_test_shutter_trim.bin");
        zvp_sound_scan(&lmgr);
        assert(lmgr.count == 3u);
        assert(zvp_sound_select(&lmgr, 0u));
        assert(lmgr.prepared);
        assert(lmgr.last_f0_bytes == 51168u);
        assert(lmgr.last_f0_bytes < ZVP_SOUND_APP_BLOCK_DEFAULT_BYTES);

        remove("zvp_test_shutter_trim.bin");
        remove(tmp_wav);
#ifdef _WIN32
        _rmdir(tmp_dir);
#else
        rmdir(tmp_dir);
#endif
    }
}
#endif /* ZVP_FEAT_SOUND */

static bool g_mock_extra_reset_called = false;
static int mock_extra_reset_cb(void *user_data)
{
    int *flag = (int *)user_data;
    g_mock_extra_reset_called = true;
    if (flag) {
        *flag = 1;
    }
    return 0;
}

static void test_full_recovery_callback(void)
{
    reset_mocks();
#if ZVP_FEAT_WIFI5G
    zvp_wifi5g_platform_ops_t pops = {
        mock_find_base, mock_read_mem, mock_write_mem, mock_backup_read, mock_backup_write
    };
    zvp_wifi5g_ctx_t wifi;
    zvp_wifi5g_init(&wifi, &pops);
    zvp_wifi5g_ctx_t *wifi_ptr = &wifi;
#else
    zvp_wifi5g_ctx_t *wifi_ptr = NULL;
#endif

    /* 即使未开启 5GHz，仅打开其他功能时触发全量安全复位，也应触发扩展全量回退并成功 */
    int extra_flag = 0;
    g_mock_extra_reset_called = false;
    zvp_recovery_ctx_t rec;
    zvp_recovery_init(&rec);
    zvp_recovery_set_full_reset_cb(&rec, mock_extra_reset_cb, &extra_flag);

    assert(zvp_recovery_trigger(&rec, wifi_ptr, 1000) == ZVP_REC_ARMED);
    assert(!g_mock_extra_reset_called);
    assert(zvp_recovery_trigger(&rec, wifi_ptr, 2000) == ZVP_REC_DONE);
    assert(g_mock_extra_reset_called);
    assert(extra_flag == 1);
#if ZVP_FEAT_WIFI5G
    assert(wifi.state == ZVP_PATCH_IDLE);
#endif
}

static int mock_fail_reset_cb(void *user_data)
{
    (void)user_data;
    return -1;
}

static int mock_post_success_cb(void *user_data)
{
    int *cnt = (int *)user_data;
    if (cnt) {
        (*cnt)++;
    }
    return 0;
}

#if ZVP_FEAT_WIFI5G
static int mock_backup_write_always_fail(uint32_t subsys, uint32_t bkid, const void *buf)
{
    (void)subsys;
    (void)bkid;
    (void)buf;
    return -1;
}
#endif

static void test_recovery_post_success_cleanup(void)
{
    reset_mocks();
    int post_cnt = 0;
#if ZVP_FEAT_WIFI5G
    zvp_wifi5g_platform_ops_t pops = {
        mock_find_base, mock_read_mem, mock_write_mem, mock_backup_read, mock_backup_write
    };
    zvp_wifi5g_ctx_t wifi;
    zvp_wifi5g_init(&wifi, &pops);
    zvp_wifi5g_ctx_t *wifi_ptr = &wifi;
#else
    zvp_wifi5g_ctx_t *wifi_ptr = NULL;
#endif

    /* 1. 全量回滚失败时不得执行收尾清理（prefs 必须保留供下次开机回滚） */
    zvp_recovery_ctx_t rec_fail;
    zvp_recovery_init(&rec_fail);
    zvp_recovery_set_full_reset_cb(&rec_fail, mock_fail_reset_cb, NULL);
    zvp_recovery_set_post_success_cb(&rec_fail, mock_post_success_cb, &post_cnt);
    assert(zvp_recovery_trigger(&rec_fail, wifi_ptr, 1000) == ZVP_REC_ARMED);
    assert(zvp_recovery_trigger(&rec_fail, wifi_ptr, 2000) == ZVP_REC_FAILED);
    assert(post_cnt == 0);

    /* 2. 全部成功后才执行收尾清理 */
    zvp_recovery_ctx_t rec_ok;
    zvp_recovery_init(&rec_ok);
    zvp_recovery_set_full_reset_cb(&rec_ok, mock_extra_reset_cb, NULL);
    zvp_recovery_set_post_success_cb(&rec_ok, mock_post_success_cb, &post_cnt);
    assert(zvp_recovery_trigger(&rec_ok, wifi_ptr, 3000) == ZVP_REC_ARMED);
    assert(zvp_recovery_trigger(&rec_ok, wifi_ptr, 4000) == ZVP_REC_DONE);
    assert(post_cnt == 1);

#if ZVP_FEAT_WIFI5G
    /* 3. Wi-Fi Backup 回写失败同样属于部分失败：不删 prefs */
    zvp_wifi5g_platform_ops_t bad_ops = pops;
    bad_ops.backup_write = mock_backup_write_always_fail;
    zvp_wifi5g_ctx_t wifi_bad;
    zvp_wifi5g_init(&wifi_bad, &bad_ops);
    wifi_bad.backup_initialized = true;
    zvp_recovery_ctx_t rec_bk;
    zvp_recovery_init(&rec_bk);
    zvp_recovery_set_full_reset_cb(&rec_bk, mock_extra_reset_cb, NULL);
    zvp_recovery_set_post_success_cb(&rec_bk, mock_post_success_cb, &post_cnt);
    assert(zvp_recovery_trigger(&rec_bk, &wifi_bad, 5000) == ZVP_REC_ARMED);
    assert(zvp_recovery_trigger(&rec_bk, &wifi_bad, 6000) == ZVP_REC_FAILED);
    assert(post_cnt == 1);
#endif
}

static uint8_t g_bg_guard_buf[64];
static size_t  g_bg_guard_len = 0u;
static char    g_bg_dmode[16] = "3p\n";
static char    g_bg_preload[128] = "/usr/tool/libmcheckb.so:/tmp/libzve10plugin.so";

static int mock_bg_read(const char *path, void *buf, size_t cap, size_t *out_len)
{
    if (strcmp(path, "mock_guard") == 0 && g_bg_guard_len > 0u) {
        size_t n = (g_bg_guard_len < cap) ? g_bg_guard_len : cap;
        memcpy(buf, g_bg_guard_buf, n);
        if (out_len) *out_len = n;
        return 0;
    }
    return -1;
}

static int mock_bg_write(const char *path, const void *buf, size_t len)
{
    if (strcmp(path, "mock_guard") == 0 && len <= sizeof(g_bg_guard_buf)) {
        memcpy(g_bg_guard_buf, buf, len);
        g_bg_guard_len = len;
        return 0;
    }
    if (strcmp(path, "mock_dmode") == 0 && len < sizeof(g_bg_dmode)) {
        memcpy(g_bg_dmode, buf, len);
        g_bg_dmode[len] = '\0';
        return 0;
    }
    if (strcmp(path, "mock_preload") == 0 && len < sizeof(g_bg_preload)) {
        memcpy(g_bg_preload, buf, len);
        g_bg_preload[len] = '\0';
        return 0;
    }
    return -1;
}

static int mock_bg_unlink(const char *path)
{
    if (strcmp(path, "mock_guard") == 0) {
        g_bg_guard_len = 0u;
        return 0;
    }
    return -1;
}

static void test_boot_guard_and_backup_rollback(void)
{
    zvp_boot_guard_ops_t bg_ops = { mock_bg_read, mock_bg_write, mock_bg_unlink };
    zvp_boot_guard_state_t st;

    /* 1. 正常启动并在存活后清零：连续反复启动也不会触发熔断 */
    g_bg_guard_len = 0u;
    snprintf(g_bg_dmode, sizeof(g_bg_dmode), "3p\n");
    snprintf(g_bg_preload, sizeof(g_bg_preload), "/usr/tool/libmcheckb.so:/tmp/libzve10plugin.so");
    for (int i = 0; i < 4; i++) {
        assert(!zvp_boot_guard_enter(&bg_ops, "mock_guard", "mock_dmode", "mock_preload", 2u, &st));
        assert(st.fail_count == 1u && st.trip_count == 0u);
        zvp_boot_guard_mark_healthy(&bg_ops, "mock_guard");
    }
    assert(strcmp(g_bg_dmode, "3p\n") == 0);

    /* 2. 连续两次未完成健康清零（模拟开机崩溃/卡死重启），第 3 次必须自动熔断清 preload */
    assert(!zvp_boot_guard_enter(&bg_ops, "mock_guard", "mock_dmode", "mock_preload", 2u, &st));
    assert(st.fail_count == 1u);
    assert(!zvp_boot_guard_enter(&bg_ops, "mock_guard", "mock_dmode", "mock_preload", 2u, &st));
    assert(st.fail_count == 2u);
    assert(zvp_boot_guard_enter(&bg_ops, "mock_guard", "mock_dmode", "mock_preload", 2u, &st));
    assert(st.fail_count == 0u && st.trip_count == 1u);
    assert(strcmp(g_bg_dmode, "3\n") == 0);
    assert(strcmp(g_bg_preload, "\n") == 0);

    /* 3. 验证门禁还原 Backup 共用 helper 准确写回原厂 2.4GHz 与 NVRAM 参数 */
    reset_mocks();
    zvp_wifi5g_platform_ops_t pops = {
        mock_find_base, mock_read_mem, mock_write_mem, mock_backup_read, mock_backup_write
    };
    g_mock_bk_ap_pair[0] = ZVP_WIFI_BAND_5G;
    g_mock_bk_ap_pair[1] = 149u;
    g_mock_bk_nvram_go = ZVP_WIFI_NVRAM_CN_GO;
    g_mock_bk_nvram_sta = ZVP_WIFI_NVRAM_CN_STA;
    g_mock_bk_band_menu = 1u;
    uint8_t orig_pair[2] = { ZVP_WIFI_BAND_24G, 6u };
    assert(zvp_recovery_restore_backup_vals(&pops, true, 0x09u, 0x09u, 0x00u, orig_pair) == 0);
    assert(g_mock_bk_ap_pair[0] == ZVP_WIFI_BAND_24G && g_mock_bk_ap_pair[1] == 6u);
    assert(g_mock_bk_nvram_go == 0x09u && g_mock_bk_nvram_sta == 0x09u && g_mock_bk_band_menu == 0u);
}

#if ZVP_FEAT_ASPECT
static void test_aspect_ratio_layout_and_state(void)
{
    zvp_aspect_ctx_t ctx;
    zvp_aspect_init(&ctx);

    size_t pcnt = 0;
    const zvp_aspect_preset_t *presets = zvp_aspect_get_presets(&pcnt);
    assert(presets != NULL && pcnt == ZVP_ASPECT_PRESET_COUNT);
    assert(!ctx.enabled);
    assert(ctx.style == ZVP_ASPECT_STYLE_DIM_45);
    assert(ctx.guide == ZVP_ASPECT_GUIDE_BORDER);
    assert(ctx.par_mode == ZVP_ASPECT_PAR_AUTO);

    /* 1. 默认去底栏实际拍摄画面 (0, 0, 640, 428) 居中校验（绝不覆盖底部 52px 参数栏） */
    assert(ctx.layout.valid);
    assert(ctx.layout.view_rect.x == 0 && ctx.layout.view_rect.y == 0);
    assert(ctx.layout.view_rect.w == 640 && ctx.layout.view_rect.h == 428);
    /* 默认 21:9 (7:3)：640 * 3 / 7 = 274 -> y = (428 - 274)/2 = 77，上下黑边各 77 */
    assert(ctx.layout.frame_rect.x == 0 && ctx.layout.frame_rect.w == 640);
    assert(ctx.layout.frame_rect.y == 77 && ctx.layout.frame_rect.h == 274);
    assert(ctx.layout.bar_top.h == 77 && ctx.layout.bar_bottom.y == 351 && ctx.layout.bar_bottom.h == 77);

    /* 在 640x428 下 16:9 居中：640x360 -> y=34，底部 y=394 (<428)；1:1 正方形 -> 428x428 (左右各 106) */
    zvp_aspect_rect_t lv_3_2 = { 0, 0, 640, 428 };
    zvp_aspect_layout_t ly;
    zvp_aspect_compute_layout(&lv_3_2, 1, 1, 16, 9, false, &ly);
    assert(ly.frame_rect.x == 0 && ly.frame_rect.y == 34);
    assert(ly.frame_rect.w == 640 && ly.frame_rect.h == 360);
    assert(ly.bar_bottom.y + ly.bar_bottom.h == 428);

    zvp_aspect_compute_layout(&lv_3_2, 1, 1, 1, 1, false, &ly);
    assert(ly.frame_rect.x == 106 && ly.frame_rect.y == 0);
    assert(ly.frame_rect.w == 428 && ly.frame_rect.h == 428);
    assert(ly.bar_left.w == 106 && ly.bar_right.w == 106);

    /* 2. 16:9 物理面板映射验证及 180° 翻转时不重复倒置（由底层 blit 统一整屏翻转） */
    zvp_aspect_rect_t full = { 0, 0, 640, 480 };
    zvp_aspect_compute_layout(&full, 4, 3, 16, 9, false, &ly);
    assert(ly.frame_rect.w == 640 && ly.frame_rect.h == 480);

    zvp_aspect_compute_layout(&lv_3_2, 1, 1, 21, 9, true, &ly);
    assert(ly.view_rect.x == 0 && ly.view_rect.y == 0 && ly.view_rect.h == 428);
    assert(ly.frame_rect.y == 77 && ly.frame_rect.h == 274);

    /* 3. 四档取景基准切换验证：自动 -> 实拍去底栏 -> 全屏无底栏 -> 16:9 画面 */
    zvp_aspect_select_preset(&ctx, 5u); /* 16:9 */
    zvp_aspect_cycle_par_mode(&ctx, 1); /* 实拍去底栏 640x428 */
    zvp_aspect_recompute(&ctx, false);
    assert(ctx.layout.view_rect.h == 428 && ctx.layout.frame_rect.y == 34 && ctx.layout.frame_rect.h == 360);
    zvp_aspect_cycle_par_mode(&ctx, 1); /* 全屏无底栏 640x480 */
    zvp_aspect_recompute(&ctx, false);
    assert(ctx.layout.view_rect.h == 480 && ctx.layout.frame_rect.y == 60 && ctx.layout.frame_rect.h == 360);
    zvp_aspect_cycle_par_mode(&ctx, 1); /* 16:9 画面 (0,34,640,360) */
    zvp_aspect_select_preset(&ctx, 4u); /* 21:9 */
    zvp_aspect_recompute(&ctx, false);
    assert(ctx.layout.view_rect.y == 34 && ctx.layout.view_rect.h == 360);
    assert(ctx.layout.frame_rect.y == 77 && ctx.layout.frame_rect.h == 274);
    zvp_aspect_cycle_par_mode(&ctx, 1); /* 回到自动 */
    assert(ctx.par_mode == ZVP_ASPECT_PAR_AUTO);

    /* 3b. 验证新增 18 预设中的 4:3 与 2:1 计算准确 */
    assert(pcnt == 18u);
    assert(strcmp(presets[12].label, "4:3") == 0);
    zvp_aspect_compute_layout(&lv_3_2, 1, 1, presets[12].ratio_num, presets[12].ratio_den, false, &ly);
    assert(ly.frame_rect.w == 570 && ly.frame_rect.h == 428);
    assert(strcmp(presets[14].label, "2:1") == 0);
    zvp_aspect_compute_layout(&lv_3_2, 1, 1, presets[14].ratio_num, presets[14].ratio_den, false, &ly);
    assert(ly.frame_rect.w == 640 && ly.frame_rect.h == 320);

    /* 4. 验证样式/辅助线/原厂 MENU/回放上下文隐藏隔离 */
    zvp_aspect_set_enabled(&ctx, true);
    zvp_aspect_update_camera_ui_state(&ctx, false, false);
    assert(zvp_aspect_should_display(&ctx, false));

    zvp_aspect_update_camera_ui_state(&ctx, true, false);
    assert(!zvp_aspect_should_display(&ctx, false));
    assert(zvp_aspect_should_display(&ctx, true)); /* 插件菜单打开允许底部实时预览 */

    zvp_aspect_update_camera_ui_state(&ctx, false, true);
    assert(!zvp_aspect_should_display(&ctx, false));

    zvp_aspect_cycle_style(&ctx, 1);
    assert(ctx.style == ZVP_ASPECT_STYLE_DIM_75);
    assert(zvp_aspect_style_opa(ZVP_ASPECT_STYLE_SOLID_BLACK) == 255u);
    zvp_aspect_cycle_guide(&ctx, -1);
    assert(ctx.guide == ZVP_ASPECT_GUIDE_NONE);
    zvp_aspect_cycle_par_mode(&ctx, 3);
    assert(ctx.par_mode == ZVP_ASPECT_PAR_4_3);

    /* 5. 安全复位后回到默认关闭，同时保留硬件面板探测快照 */
    zvp_aspect_update_vdf_rect(&ctx, 50, 0, 540, 480);
    zvp_aspect_update_panel_aspect(&ctx, true, 0u, 2u);
    zvp_aspect_reset_defaults(&ctx);
    assert(!ctx.enabled);
    assert(ctx.preset_idx == 4u);
    assert(ctx.style == ZVP_ASPECT_STYLE_DIM_45);
    assert(ctx.hw.vdf_rect_valid && ctx.hw.vdf_rect.w == 540);
    assert(ctx.hw.panel_aspect_valid && ctx.hw.panel_is_16_9);
}
#endif /* ZVP_FEAT_ASPECT */

#if ZVP_FEAT_LUT
/* ============================================================================
 * Custom LUT (LIRO Hook + Ping-Pong SHM + ZPLOOK01 + zvp_color.cfg) 阶段3 单元测试
 * ========================================================================== */

static uint32_t g_mock_cap_vt_raw[8];
static uint32_t g_mock_live_vt_raw[24];
static uint32_t g_mock_ec_dir[ZVP_COLOR_EC_DIR_SLOTS];
static zvp_color_shm_t g_mock_color_shm;
static uint8_t  g_mock_color_code[ZVP_COLOR_CODE_SIZE];

static int      g_mock_lut_phys_writes = 0;
static int      g_mock_lut_force_shm_err = 0;
static int      g_mock_lut_refresh_calls = 0;
static int32_t  g_mock_lut_last_sharp = 0;
static uint8_t  g_mock_lut_yap_grain = 0u;
static uint8_t  g_mock_lut_dcv_mode  = 0u;
static int      g_mock_lut_yap_calls = 0;
static int      g_mock_lut_dcv_calls = 0;

static uint8_t  g_mock_lut_bundle_disk[ZVP_LUT_BUNDLE_MAX_BYTES];
static size_t   g_mock_lut_bundle_disk_len = 0u;
static uint8_t  g_mock_lut_sd_disk[ZVP_LUT_BUNDLE_MAX_BYTES];
static size_t   g_mock_lut_sd_disk_len = 0u;
static uint8_t  g_mock_lut_cfg_disk[8192];
static size_t   g_mock_lut_cfg_disk_len = 0u;

static void reset_mock_lut_rtos_mem_only(void)
{
    memset(g_mock_cap_vt_raw, 0, sizeof(g_mock_cap_vt_raw));
    memset(g_mock_live_vt_raw, 0, sizeof(g_mock_live_vt_raw));
    for (uint32_t i = 0u; i < ZVP_COLOR_CAP_ACTIVE_SLOTS; i++) {
        uint32_t off_idx = (g_zvp_stock_cap_slot_vas[i] - ZVP_COLOR_VTABLE_A_VA) / 4u;
        g_mock_cap_vt_raw[off_idx] = g_zvp_stock_cap_orig_fn[i];
    }
    for (uint32_t i = 0u; i < ZVP_COLOR_LIVE_ACTIVE_SLOTS; i++) {
        uint32_t off_idx = (g_zvp_stock_live_slot_vas[i] - ZVP_COLOR_VTABLE_B_VA) / 4u;
        g_mock_live_vt_raw[off_idx] = g_zvp_stock_live_slot_orig_fn[i];
    }
    memcpy(g_mock_ec_dir, g_zvp_stock_ec_dir_orig, sizeof(g_mock_ec_dir));
    memset(&g_mock_color_shm, 0, sizeof(g_mock_color_shm));
    memset(g_mock_color_code, 0, sizeof(g_mock_color_code));
    g_mock_lut_yap_grain = 0u;
}

static void reset_mock_lut_hw_and_disk(void)
{
    reset_mock_lut_rtos_mem_only();

    g_mock_lut_phys_writes = 0;
    g_mock_lut_force_shm_err = 0;
    g_mock_lut_refresh_calls = 0;
    g_mock_lut_last_sharp = 0;
    g_mock_lut_dcv_mode  = 0u;
    g_mock_lut_yap_calls = 0;
    g_mock_lut_dcv_calls = 0;
    g_mock_lut_bundle_disk_len = 0u;
    g_mock_lut_sd_disk_len = 0u;
    g_mock_lut_cfg_disk_len = 0u;
}

static int mock_lut_phys_rw(uint32_t paddr, void *buf, size_t len, bool is_write)
{
    uint32_t cap_pa  = ZVP_COLOR_VMA_TO_PA(ZVP_COLOR_VTABLE_A_VA);
    uint32_t live_pa = ZVP_COLOR_VMA_TO_PA(ZVP_COLOR_VTABLE_B_VA);
    uint32_t ec_pa   = ZVP_COLOR_VMA_TO_PA(ZVP_COLOR_EC_DIR_VA);

    struct {
        uint32_t base;
        size_t   size;
        uint8_t *mem;
    } regions[5] = {
        { ZVP_COLOR_CODE_PA, sizeof(g_mock_color_code), g_mock_color_code },
        { ZVP_COLOR_SHM_PA,  sizeof(g_mock_color_shm),  (uint8_t *)&g_mock_color_shm },
        { cap_pa,            sizeof(g_mock_cap_vt_raw), (uint8_t *)g_mock_cap_vt_raw },
        { live_pa,           sizeof(g_mock_live_vt_raw),(uint8_t *)g_mock_live_vt_raw },
        { ec_pa,             sizeof(g_mock_ec_dir),     (uint8_t *)g_mock_ec_dir }
    };

    if (is_write && g_mock_lut_force_shm_err != 0 &&
        paddr >= ZVP_COLOR_SHM_PA + (uint32_t)offsetof(zvp_color_shm_t, banks[0]) &&
        paddr < ZVP_COLOR_SHM_PA + (uint32_t)sizeof(zvp_color_shm_t)) {
        return g_mock_lut_force_shm_err;
    }

    for (size_t i = 0u; i < 5u; i++) {
        if (paddr >= regions[i].base && paddr + len <= regions[i].base + regions[i].size) {
            size_t off = (size_t)(paddr - regions[i].base);
            if (is_write) {
                memcpy(regions[i].mem + off, buf, len);
                g_mock_lut_phys_writes++;
            } else {
                memcpy(buf, regions[i].mem + off, len);
            }
            return 0;
        }
    }
    return -14; /* -EFAULT */
}

static int mock_lut_phys_read(uint32_t paddr, void *buf, size_t len)
{
    return mock_lut_phys_rw(paddr, buf, len, false);
}

static int mock_lut_phys_write(uint32_t paddr, const void *buf, size_t len)
{
    return mock_lut_phys_rw(paddr, (void *)(uintptr_t)buf, len, true);
}

static int mock_lut_read_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    if (strcmp(path, ZVP_LUT_BUNDLE_PATH) == 0 && g_mock_lut_bundle_disk_len > 0u) {
        if (g_mock_lut_bundle_disk_len > cap) return -27;
        memcpy(buf, g_mock_lut_bundle_disk, g_mock_lut_bundle_disk_len);
        if (out_len) *out_len = g_mock_lut_bundle_disk_len;
        return 0;
    }
    if (strcmp(path, ZVP_LUT_CFG_PATH) == 0 && g_mock_lut_cfg_disk_len > 0u) {
        if (g_mock_lut_cfg_disk_len > cap) return -27;
        memcpy(buf, g_mock_lut_cfg_disk, g_mock_lut_cfg_disk_len);
        if (out_len) *out_len = g_mock_lut_cfg_disk_len;
        return 0;
    }
    return -2;
}

static int mock_lut_atomic_write(const char *dir, const char *path, const void *buf, size_t len)
{
    assert(strcmp(dir, ZVP_LUT_DIR_PATH) == 0);
    if (strcmp(path, ZVP_LUT_BUNDLE_PATH) == 0) {
        assert(len <= sizeof(g_mock_lut_bundle_disk));
        memcpy(g_mock_lut_bundle_disk, buf, len);
        g_mock_lut_bundle_disk_len = len;
        return 0;
    }
    if (strcmp(path, ZVP_LUT_CFG_PATH) == 0) {
        assert(len <= sizeof(g_mock_lut_cfg_disk));
        memcpy(g_mock_lut_cfg_disk, buf, len);
        g_mock_lut_cfg_disk_len = len;
        return 0;
    }
    return -22;
}

static int mock_lut_remove_file(const char *path)
{
    if (strcmp(path, ZVP_LUT_BUNDLE_PATH) == 0) {
        g_mock_lut_bundle_disk_len = 0u;
        return 0;
    }
    if (strcmp(path, ZVP_LUT_CFG_PATH) == 0) {
        g_mock_lut_cfg_disk_len = 0u;
        return 0;
    }
    return -2;
}

static int mock_lut_refresh_preview(int8_t req_sharpness,
                                    int8_t *io_native_sharpness,
                                    zvp_lut_preview_info_t *out_info)
{
    g_mock_lut_refresh_calls++;
    if (io_native_sharpness && *io_native_sharpness == ZVP_LUT_SHARPNESS_NATIVE) {
        *io_native_sharpness = 0;
    }
    g_mock_lut_last_sharp = (req_sharpness == ZVP_LUT_SHARPNESS_NATIVE) ? 0 : req_sharpness;
    if (out_info) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->rc = 0;
        out_info->style = 0;
        out_info->stock_sharpness = 0;
        out_info->applied_sharpness = g_mock_lut_last_sharp;
    }
    return 0;
}

static int mock_lut_scan_sd(zvp_lut_sd_item_t *out_items, uint32_t max_items, uint32_t *out_count)
{
    if (out_count) *out_count = 0u;
    if (!out_items || max_items == 0u || g_mock_lut_sd_disk_len == 0u) return 0;
    uint32_t lcnt = 0u;
    if (zvp_lut_validate_bundle(g_mock_lut_sd_disk, g_mock_lut_sd_disk_len, &lcnt, NULL) != 0) return 0;
    snprintf(out_items[0].name, sizeof(out_items[0].name), "custom_pack.zplook");
    snprintf(out_items[0].path, sizeof(out_items[0].path), "B:/ZVP/custom_pack.zplook");
    out_items[0].size = (uint32_t)g_mock_lut_sd_disk_len;
    out_items[0].look_count = (uint8_t)lcnt;
    out_items[0].is_embedded = false;
    if (out_count) *out_count = 1u;
    return 0;
}

static int mock_lut_read_sd(const char *path, void *buf, size_t cap, size_t *out_len)
{
    if (strcmp(path, "B:/ZVP/custom_pack.zplook") == 0 && g_mock_lut_sd_disk_len > 0u) {
        if (g_mock_lut_sd_disk_len > cap) return -27;
        memcpy(buf, g_mock_lut_sd_disk, g_mock_lut_sd_disk_len);
        if (out_len) *out_len = g_mock_lut_sd_disk_len;
        return 0;
    }
    return -2;
}

static void wr_le32_test(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static uint32_t rd_le32_test(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static size_t build_test_sd_bundle(uint8_t *out_buf)
{
    const uint32_t count = 3u;
    const uint32_t src_esz = rd_le32_test(g_zvp_zplook_default_blob + 16u);
    size_t total = ZVP_LUT_BUNDLE_HEADER + count * ZVP_LUT_BUNDLE_ENTRY + 4u;
    memcpy(out_buf, g_zvp_zplook_default_blob, ZVP_LUT_BUNDLE_HEADER);
    wr_le32_test(out_buf + 8u, 1u);
    wr_le32_test(out_buf + 12u, count);
    wr_le32_test(out_buf + 16u, ZVP_LUT_BUNDLE_ENTRY);

    /* 第 1 槽：自定义滤镜 "custom-2383" / "Kodak2383" / "K2383"；第 2 槽保留 "fuji-nc" (entry 20)；第 3 槽保留 "ricoh-gr-pos" (entry 28) */
    uint8_t *e0 = out_buf + ZVP_LUT_BUNDLE_HEADER;
    uint8_t *e1 = e0 + ZVP_LUT_BUNDLE_ENTRY;
    uint8_t *e2 = e1 + ZVP_LUT_BUNDLE_ENTRY;
    memcpy(e0, g_zvp_zplook_default_blob + ZVP_LUT_BUNDLE_HEADER + 0u * src_esz, 2600u);
    memcpy(e1, g_zvp_zplook_default_blob + ZVP_LUT_BUNDLE_HEADER + 20u * src_esz, 2600u);
    memcpy(e2, g_zvp_zplook_default_blob + ZVP_LUT_BUNDLE_HEADER + 28u * src_esz, 2600u);

    memset(e0, 0, 104u);
    snprintf((char *)e0, 32u, "custom-2383");
    snprintf((char *)(e0 + 32u), 64u, "Kodak2383");
    snprintf((char *)(e0 + 96u), 8u, "K2383");
    wr_le32_test(e0 + ZVP_LUT_BUNDLE_ENTRY - 4u, zvp_lut_crc32(e0, ZVP_LUT_BUNDLE_ENTRY - 4u));
    wr_le32_test(e1 + ZVP_LUT_BUNDLE_ENTRY - 4u, zvp_lut_crc32(e1, ZVP_LUT_BUNDLE_ENTRY - 4u));
    wr_le32_test(e2 + ZVP_LUT_BUNDLE_ENTRY - 4u, zvp_lut_crc32(e2, ZVP_LUT_BUNDLE_ENTRY - 4u));
    wr_le32_test(out_buf + total - 4u, zvp_lut_crc32(out_buf, total - 4u));
    return total;
}

static int mock_lut_apply_yap_grain(uint8_t level)
{
    g_mock_lut_yap_grain = level;
    g_mock_lut_yap_calls++;
    return 0;
}

static int mock_lut_apply_dcv_mode(uint8_t mode)
{
    g_mock_lut_dcv_mode = mode;
    g_mock_lut_dcv_calls++;
    return 0;
}

static void init_default_lut_ops(zvp_lut_platform_ops_t *ops)
{
    memset(ops, 0, sizeof(*ops));
    ops->phys_read           = mock_lut_phys_read;
    ops->phys_write          = mock_lut_phys_write;
    ops->read_file           = mock_lut_read_file;
    ops->atomic_write_file   = mock_lut_atomic_write;
    ops->refresh_preview     = mock_lut_refresh_preview;
    ops->scan_sd_bundles     = mock_lut_scan_sd;
    ops->read_sd_file        = mock_lut_read_sd;
    ops->remove_file         = mock_lut_remove_file;
    ops->apply_yap_grain     = mock_lut_apply_yap_grain;
    ops->apply_dcv_mode      = mock_lut_apply_dcv_mode;
    ops->hook_blob_data      = g_zvp_color_hook_blob;
    ops->hook_blob_len       = ZVP_COLOR_BLOB_SIZE;
    ops->default_bundle_data   = g_zvp_zplook_default_blob;
    ops->default_bundle_len    = G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE;
#if ZVP_FEAT_LUT_LEGACY_V1
    ops->legacy_v1_bundle_data = g_zvp_zplook_legacy_v1_blob;
    ops->legacy_v1_bundle_len  = G_ZVP_ZPLOOK_LEGACY_V1_BLOB_SIZE;
#endif
#if ZVP_FEAT_LUT_LEGACY_V2
    ops->legacy_v2_bundle_data = g_zvp_zplook_legacy_v2_blob;
    ops->legacy_v2_bundle_len  = G_ZVP_ZPLOOK_LEGACY_V2_BLOB_SIZE;
#endif
#if ZVP_FEAT_LUT_FUJI_SLOG3
    ops->fuji_slog3_bundle_data = g_zvp_zplook_fuji_slog3_blob;
    ops->fuji_slog3_bundle_len  = G_ZVP_ZPLOOK_FUJI_SLOG3_BLOB_SIZE;
#endif
}

static int8_t test_sext7(uint32_t b);

static void test_lut_core_and_bundle(void)
{
    reset_mock_lut_hw_and_disk();

    zvp_lut_platform_ops_t ops;
    init_default_lut_ops(&ops);

    zvp_lut_ctx_t ctx;
    zvp_lut_init(&ctx, &ops);

    /* 1. 首次开机默认关闭 LUT: 释放内置 68 款 ZPLOOK01 至闪存，延迟安装 LIRO Hook */
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(ctx.bundle_ready && ctx.bundle_from_embedded);
    assert(ctx.num_slots == 69u);
    assert(ctx.active_sel == 0u);
    assert(!ctx.hook_installed && g_mock_lut_phys_writes == 0);
    assert(g_mock_lut_bundle_disk_len == G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE);

    /* 2. 损坏闪存包首字节或 CRC 测试时应回退使用内嵌默认包 */
    g_mock_lut_bundle_disk[100] ^= 0x5Au;
    assert(zvp_lut_load_bundle_and_cfg(&ctx) == 0);
    assert(ctx.bundle_from_embedded);
    assert(ctx.num_slots == 69u);

    /* 3. 选中第 21 款 ClassicNeg: 触发按需安装 LIRO Hook + 写入 Ping-Pong SHM + 预览刷新 + 写 zvp_color.cfg */
    assert(strcmp(ctx.look_ids[21], "fuji-nc") == 0);
    assert(zvp_lut_select_slot(&ctx, 21u, true, true) == 0);
    assert(ctx.hook_installed);
    assert(g_mock_color_shm.magic == ZVP_COLOR_MAGIC);
    assert(g_mock_color_shm.mode == ZVP_COLOR_MODE_ACTIVE);
    assert(g_mock_color_shm.active_bank == 1u);
    assert(g_mock_color_shm.generation == 1u);
    assert(g_mock_lut_refresh_calls == 1);
    assert(g_mock_lut_cfg_disk_len == sizeof(zvp_lut_cfg_disk_t));
    assert(memcmp(g_mock_color_code, g_zvp_color_hook_blob, ZVP_COLOR_BLOB_SIZE) == 0);

    /* 3b. Issue #127 硬件 3D LUT 边界安全域校验：iy=0 dy>=-2 且 iy=4 dy<=0（近中性 3x3>=-10，白点>=-8），
     *     同时验证 Log 电影风格（如 arri-neutral / fuji-acros）被抬升的高光压暗量精确折算进 EC_Gamma 且单调不越界 */
    {
        const zvp_color_bank_t *bk = &g_mock_color_shm.banks[g_mock_color_shm.active_bank & 1u];
        for (uint32_t icb = 0u; icb < 9u; icb++) {
            for (uint32_t icr = 0u; icr < 9u; icr++) {
                uint16_t idx0 = g_zvp_stock_lut3d_perm[0u * 81u + icb * 9u + icr];
                uint16_t idx4 = g_zvp_stock_lut3d_perm[4u * 81u + icb * 9u + icr];
                int8_t dy0 = test_sext7(bk->lut3d_hw[idx0] >> 16);
                int8_t dy4 = test_sext7(bk->lut3d_hw[idx4] >> 16);
                assert(dy0 >= -2);
                assert(dy4 <= 0);
                if (icb >= 3u && icb <= 5u && icr >= 3u && icr <= 5u) {
                    assert(dy4 >= ((icb == 4u && icr == 4u) ? -8 : -10));
                }
            }
        }
    }

    zvp_color_header_t hdr;
    memcpy(&hdr, g_zvp_color_hook_blob, sizeof(hdr));
    for (uint32_t i = 0u; i < ZVP_COLOR_CAP_ACTIVE_SLOTS; i++) {
        uint32_t off_idx = (g_zvp_stock_cap_slot_vas[i] - ZVP_COLOR_VTABLE_A_VA) / 4u;
        assert(g_mock_cap_vt_raw[off_idx] == hdr.cap_thunks[i]);
    }
    for (uint32_t i = 0u; i < ZVP_COLOR_LIVE_ACTIVE_SLOTS; i++) {
        uint32_t off_idx = (g_zvp_stock_live_slot_vas[i] - ZVP_COLOR_VTABLE_B_VA) / 4u;
        assert(g_mock_live_vt_raw[off_idx] == hdr.live_thunks[g_zvp_stock_live_slot_hook_idx[i]]);
    }

    /* 4. 模拟软件重启 (重置 ctx 状态，但保留物理内存 Hook 与闪存配置/包) */
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(!ctx.bundle_from_embedded);
    assert(ctx.active_sel == 21u);
    assert(ctx.hook_installed);
    assert(g_mock_color_shm.mode == ZVP_COLOR_MODE_ACTIVE);
    assert(g_mock_color_shm.active_bank == 0u);
    assert(g_mock_color_shm.generation == 2u);

    /* 4b. 切换至 V3 内置 arri-neutral (slot 44)，验证根源已消除深负白点且曲线严格单调；
     *     再构造合成异常包 (原始 dy[4,4,4]=-42)，验证运行时 #127 安全网仍严格钳位至 -8 并折算 EC_Gamma。 */
    {
        assert(strcmp(ctx.look_ids[44], "arri-neutral") == 0);
        assert(zvp_lut_select_slot(&ctx, 44u, false, false) == 0);
        const zvp_color_bank_t *bk_arri = &g_mock_color_shm.banks[g_mock_color_shm.active_bank & 1u];
        uint16_t idx4_n = g_zvp_stock_lut3d_perm[4u * 81u + 4u * 9u + 4u];
        int8_t dy4_n = test_sext7(bk_arri->lut3d_hw[idx4_n] >> 16);
        assert(dy4_n >= -8 && dy4_n <= 0);
        for (uint32_t icb = 3u; icb <= 5u; icb++) {
            for (uint32_t icr = 3u; icr <= 5u; icr++) {
                uint16_t idx4 = g_zvp_stock_lut3d_perm[4u * 81u + icb * 9u + icr];
                int8_t dy4 = test_sext7(bk_arri->lut3d_hw[idx4] >> 16);
                assert(dy4 >= -10 && dy4 <= 0);
            }
        }
        for (uint32_t icb = 0u; icb < 9u; icb++) {
            for (uint32_t icr = 0u; icr < 9u; icr++) {
                uint16_t idx3 = g_zvp_stock_lut3d_perm[3u * 81u + icb * 9u + icr];
                assert(test_sext7(bk_arri->lut3d_hw[idx3] >> 16) <= 8);
            }
        }
        for (uint32_t i = 1u; i < 96u; i++) {
            assert(bk_arri->ec_rec_sub0.y[i] >= bk_arri->ec_rec_sub0.y[i - 1u]);
            assert(bk_arri->ec_rec_sub1.y[i] >= bk_arri->ec_rec_sub1.y[i - 1u]);
        }

        /* 合成异常 dy=-42 回归测试（基于 ZPLOOK01 v2 头部 24B + 2656B/条 + grid1620 偏移 192B） */
        uint8_t *syn = (uint8_t *)malloc(G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE);
        assert(syn != NULL);
        memcpy(syn, g_zvp_zplook_default_blob, G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE);
        uint32_t entry_sz = (uint32_t)syn[16] | ((uint32_t)syn[17] << 8) | ((uint32_t)syn[18] << 16) | ((uint32_t)syn[19] << 24);
        assert(entry_sz == 2656u);
        uint8_t *e43 = syn + 24u + 43u * entry_sz;
        uint32_t bad_w = (uint32_t)((-42) & 0x7F) << 16;
        uint8_t *wp = e43 + 192u + (size_t)idx4_n * 4u;
        wp[0] = (uint8_t)(bad_w & 0xFFu);
        wp[1] = (uint8_t)((bad_w >> 8) & 0xFFu);
        wp[2] = (uint8_t)((bad_w >> 16) & 0xFFu);
        wp[3] = (uint8_t)((bad_w >> 24) & 0xFFu);
        uint32_t ecrc = zvp_lut_crc32(e43, entry_sz - 4u);
        uint8_t *ecp = e43 + entry_sz - 4u;
        ecp[0] = (uint8_t)(ecrc & 0xFFu);
        ecp[1] = (uint8_t)((ecrc >> 8) & 0xFFu);
        ecp[2] = (uint8_t)((ecrc >> 16) & 0xFFu);
        ecp[3] = (uint8_t)((ecrc >> 24) & 0xFFu);
        uint32_t bcrc = zvp_lut_crc32(syn, G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE - 4u);
        uint8_t *bcp = syn + G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE - 4u;
        bcp[0] = (uint8_t)(bcrc & 0xFFu);
        bcp[1] = (uint8_t)((bcrc >> 8) & 0xFFu);
        bcp[2] = (uint8_t)((bcrc >> 16) & 0xFFu);
        bcp[3] = (uint8_t)((bcrc >> 24) & 0xFFu);

        zvp_lut_platform_ops_t ops_syn = ops;
        ops_syn.default_bundle_data = syn;
        ops_syn.default_bundle_len = G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE;
        g_mock_lut_bundle_disk[100] ^= 0xFFu; /* 触发回退至合成默认包 */
        zvp_lut_ctx_t ctx_syn;
        zvp_lut_init(&ctx_syn, &ops_syn);
        assert(zvp_lut_load_bundle_and_cfg(&ctx_syn) == 0);
        assert(ctx_syn.bundle_from_embedded);
        assert(zvp_lut_select_slot(&ctx_syn, 44u, false, false) == 0);
        const zvp_color_bank_t *bk_syn = &g_mock_color_shm.banks[g_mock_color_shm.active_bank & 1u];
        assert(test_sext7(bk_syn->lut3d_hw[idx4_n] >> 16) == -8);
        assert(bk_syn->ec_rec_sub0.y[95] < 60000u && bk_syn->ec_rec_sub1.y[95] < 60000u);
        for (uint32_t i = 1u; i < 96u; i++) {
            assert(bk_syn->ec_rec_sub0.y[i] >= bk_syn->ec_rec_sub0.y[i - 1u]);
            assert(bk_syn->ec_rec_sub1.y[i] >= bk_syn->ec_rec_sub1.y[i - 1u]);
        }
        g_mock_lut_bundle_disk[100] ^= 0xFFu; /* 还原闪存盘数据，避免影响后续重启测试 */
        free(syn);
    }

    /* 5. 安全关闭与卸载复位应切至 BYPASS 并将 active_sel=0 落盘 */
    assert(zvp_lut_shutdown_reset(&ctx) == 0);
    assert(ctx.active_sel == 0u);
    assert(g_mock_color_shm.mode == ZVP_COLOR_MODE_BYPASS);
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(ctx.active_sel == 0u);
    assert(zvp_lut_select_slot(&ctx, 21u, true, true) == 0);
    ctx.hook_installed = false;
    assert(zvp_lut_shutdown_reset(&ctx) == 0);
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(ctx.active_sel == 0u);

    /* 6. 进程白名单过滤断言（防止误注入 sh/busybox 等非 im.elf 进程） */
    assert(zvp_is_target_im_exe_path("/usr/bin/im.elf"));
    assert(zvp_is_target_im_exe_path("im.elf"));
    assert(!zvp_is_target_im_exe_path("/bin/sh"));
    assert(!zvp_is_target_im_exe_path("/bin/busybox"));
    assert(!zvp_is_target_im_exe_path("/usr/bin/bootin.elf"));
    assert(!zvp_is_target_im_exe_path("/usr/bin/im.elf.bak"));
    assert(!zvp_is_target_im_exe_path(""));
    assert(!zvp_is_target_im_exe_path(NULL));

    /* 6b. 滚到即预览延迟落盘 (persist_cfg=false -> cfg_dirty=true -> flush) */
    g_mock_lut_cfg_disk_len = 0u;
    assert(zvp_lut_select_slot(&ctx, 4u, false, true) == 0);
    assert(ctx.cfg_dirty);
    assert(g_mock_lut_cfg_disk_len == 0u);
    assert(zvp_lut_flush_pending_cfg(&ctx) == 0);
    assert(!ctx.cfg_dirty);
    assert(g_mock_lut_cfg_disk_len == sizeof(zvp_lut_cfg_disk_t));

    /* 7. 三级独立微调: 改 7 项参数 / 锐度(-5再减保持钳位-5, 0为默认) / 取消回滚 / 保存持久化 */
    assert(!zvp_lut_slot_is_modified(&ctx, 4u));
    assert(ctx.sharpness[4] == 0);
    assert(zvp_lut_begin_fine_tune(&ctx, 4u) == 0);
    assert(ctx.fine_editing && ctx.fine_sel == 4u);
    assert(zvp_lut_adjust_param_step(&ctx, ZVP_LUT_PARAM_CONTRAST, 2) == 0);
    assert(zvp_lut_adjust_param_step(&ctx, ZVP_LUT_PARAM_STRENGTH, -3) == 0);
    assert(zvp_lut_adjust_param_step(&ctx, ZVP_LUT_PARAM_FADE, 4) == 0);
    assert(zvp_lut_adjust_param_step(&ctx, ZVP_LUT_PARAM_SHARPNESS, 1) == 0);
    assert(ctx.sharpness[4] == 1);
    assert(zvp_lut_slot_is_modified(&ctx, 4u));
    ctx.sharpness[4] = ZVP_LUT_SHARPNESS_MIN;
    assert(zvp_lut_adjust_param_step(&ctx, ZVP_LUT_PARAM_SHARPNESS, -1) == 0);
    assert(ctx.sharpness[4] == ZVP_LUT_SHARPNESS_MIN);
    assert(zvp_lut_cancel_fine_tune(&ctx) == 0);
    assert(!ctx.fine_editing);
    assert(ctx.sharpness[4] == 0);
    assert(!zvp_lut_slot_is_modified(&ctx, 4u));

    /* 再次进入并修改对比度 +3 & 阴影 -2 -> 保存并重启验证 */
    assert(zvp_lut_begin_fine_tune(&ctx, 4u) == 0);
    int8_t expect_c = (int8_t)(ctx.default_adjust[4].contrast + 3);
    int8_t expect_sh = (int8_t)(ctx.default_adjust[4].shadows - 2);
    assert(zvp_lut_adjust_param_step(&ctx, ZVP_LUT_PARAM_CONTRAST, 3) == 0);
    assert(zvp_lut_adjust_param_step(&ctx, ZVP_LUT_PARAM_SHADOWS, -2) == 0);
    assert(zvp_lut_adjust_param_step(&ctx, ZVP_LUT_PARAM_SHARPNESS, 2) == 0);
    assert(zvp_lut_commit_fine_tune(&ctx) == 0);
    assert(!ctx.fine_editing && !ctx.cfg_dirty);

    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(ctx.active_sel == 4u);
    assert(ctx.adjust[4].contrast == expect_c);
    assert(ctx.adjust[4].shadows == expect_sh);
    assert(ctx.sharpness[4] == 2);
    assert(zvp_lut_slot_is_modified(&ctx, 4u));

    /* 8. SD 卡 ZPLOOK01 扫盘 + 在线热导入 + 失败拒绝与内置富士12/默认18切换 */
    g_mock_lut_sd_disk_len = build_test_sd_bundle(g_mock_lut_sd_disk);
    zvp_lut_sd_item_t sd_items[ZVP_LUT_SD_MAX_ITEMS];
    uint32_t sd_cnt = 0u;
    assert(zvp_lut_scan_sd_bundles(&ctx, sd_items, ZVP_LUT_SD_MAX_ITEMS, &sd_cnt) == 0);
    {
        uint32_t exp_idx = 0u;
        assert(!sd_items[exp_idx].is_embedded && sd_items[exp_idx].look_count == 3u);
        exp_idx++;
        assert(sd_items[exp_idx].is_embedded && sd_items[exp_idx].look_count == 68u &&
               strcmp(sd_items[exp_idx].path, ZVP_LUT_EMBED_DEFAULT_PATH) == 0);
        exp_idx++;
#if ZVP_FEAT_LUT_LEGACY_V2
        assert(sd_items[exp_idx].is_embedded && sd_items[exp_idx].look_count == 67u &&
               strcmp(sd_items[exp_idx].path, ZVP_LUT_EMBED_LEGACY_V2_PATH) == 0);
        exp_idx++;
#endif
#if ZVP_FEAT_LUT_LEGACY_V1
        assert(sd_items[exp_idx].is_embedded && sd_items[exp_idx].look_count == 11u &&
               strcmp(sd_items[exp_idx].path, ZVP_LUT_EMBED_LEGACY_V1_PATH) == 0);
        exp_idx++;
#endif
#if ZVP_FEAT_LUT_FUJI_SLOG3
        assert(sd_items[exp_idx].is_embedded && sd_items[exp_idx].look_count == 10u &&
               strcmp(sd_items[exp_idx].path, ZVP_LUT_EMBED_FUJI_SLOG3_PATH) == 0);
        exp_idx++;
#endif
        assert(sd_cnt == exp_idx);
    }

    /* 8a. 损坏的 SD 卡包校验失败时不得破坏现行 SHM 与目录状态 */
    uint32_t old_digest = ctx.bundle_digest;
    uint32_t old_gen = g_mock_color_shm.generation;
    g_mock_lut_sd_disk[ZVP_LUT_BUNDLE_HEADER + 120u] ^= 0x33u;
    assert(zvp_lut_hot_import_item(&ctx, &sd_items[0]) < 0);
    assert(ctx.bundle_digest == old_digest && ctx.num_slots == 69u && ctx.active_sel == 4u);
    assert(g_mock_color_shm.generation == old_gen);

    /* 8b. 恢复有效 SD 包后正常热导入 3 款自定义包 -> 原子切至 Kodak2383 并刷新 SHM */
    g_mock_lut_sd_disk_len = build_test_sd_bundle(g_mock_lut_sd_disk);
    assert(zvp_lut_hot_import_item(&ctx, &sd_items[0]) == 0);
    assert(!ctx.bundle_from_embedded && ctx.num_slots == 4u && ctx.active_sel == 1u);
    assert(strcmp(ctx.look_ids[1], "custom-2383") == 0);
    assert(strcmp(ctx.look_names[1], "Kodak2383") == 0);
    assert(strcmp(ctx.look_short_names[1], "K2383") == 0);
    assert(g_mock_color_shm.mode == ZVP_COLOR_MODE_ACTIVE);
    assert(g_mock_color_shm.generation == old_gen + 1u);
    assert(g_mock_lut_bundle_disk_len == g_mock_lut_sd_disk_len);

    /* 8c. 一键恢复内置默认 68 款 */
    assert(zvp_lut_hot_import_item(&ctx, &sd_items[1]) == 0);
    assert(ctx.bundle_from_embedded && ctx.num_slots == 69u && ctx.active_sel == 1u);
    assert(ctx.active_embed_kind == 1u);

    /* 8d. 可选附加扩展包（如外部测试包）：验证单默认包仅 1 项内置，挂载可选包后亦可正常热切 */
    static uint8_t mock_opt_sub1[ZVP_LUT_BUNDLE_HEADER + 2u * ZVP_LUT_BUNDLE_ENTRY_V2 + 4u];
    static uint8_t mock_opt_sub2[ZVP_LUT_BUNDLE_HEADER + 1u * ZVP_LUT_BUNDLE_ENTRY_V2 + 4u];
    {
        const uint32_t src_esz = rd_le32_test(g_zvp_zplook_default_blob + 16u);
        memcpy(mock_opt_sub1, g_zvp_zplook_default_blob, ZVP_LUT_BUNDLE_HEADER);
        wr_le32_test(mock_opt_sub1 + 12u, 2u);
        memcpy(mock_opt_sub1 + ZVP_LUT_BUNDLE_HEADER,
               g_zvp_zplook_default_blob + ZVP_LUT_BUNDLE_HEADER + 18u * src_esz, src_esz); /* fuji-eterna */
        memcpy(mock_opt_sub1 + ZVP_LUT_BUNDLE_HEADER + src_esz,
               g_zvp_zplook_default_blob + ZVP_LUT_BUNDLE_HEADER + 0u * src_esz, src_esz);  /* zve10m2-st */
        wr_le32_test(mock_opt_sub1 + sizeof(mock_opt_sub1) - 4u,
                     zvp_lut_crc32(mock_opt_sub1, sizeof(mock_opt_sub1) - 4u));

        memcpy(mock_opt_sub2, g_zvp_zplook_default_blob, ZVP_LUT_BUNDLE_HEADER);
        wr_le32_test(mock_opt_sub2 + 12u, 1u);
        memcpy(mock_opt_sub2 + ZVP_LUT_BUNDLE_HEADER,
               g_zvp_zplook_default_blob + ZVP_LUT_BUNDLE_HEADER + 43u * src_esz, src_esz); /* arri-neutral */
        wr_le32_test(mock_opt_sub2 + sizeof(mock_opt_sub2) - 4u,
                     zvp_lut_crc32(mock_opt_sub2, sizeof(mock_opt_sub2) - 4u));
    }
    ops.fuji12_bundle_data = mock_opt_sub1;
    ops.fuji12_bundle_len  = sizeof(mock_opt_sub1);
    ops.arri10_bundle_data = mock_opt_sub2;
    ops.arri10_bundle_len  = sizeof(mock_opt_sub2);
    ctx.ops = ops;
    assert(zvp_lut_scan_sd_bundles(&ctx, sd_items, ZVP_LUT_SD_MAX_ITEMS, &sd_cnt) == 0);
    uint32_t base_builtins = 1u
#if ZVP_FEAT_LUT_LEGACY_V2
        + 1u
#endif
#if ZVP_FEAT_LUT_LEGACY_V1
        + 1u
#endif
#if ZVP_FEAT_LUT_FUJI_SLOG3
        + 1u
#endif
        ;
    const uint32_t opt1_idx = 1u + base_builtins;
    const uint32_t opt2_idx = opt1_idx + 1u;
    const uint32_t opt_total = opt2_idx + 1u;
    assert(sd_cnt == opt_total);
    assert(!sd_items[0].is_embedded && !sd_items[0].is_current);
    assert(sd_items[1].is_embedded && sd_items[1].look_count == 68u && sd_items[1].is_current);
    for (uint32_t bi = 2u; bi < opt1_idx; bi++) {
        assert(sd_items[bi].is_embedded && !sd_items[bi].is_current);
    }
    assert(sd_items[opt1_idx].is_embedded && sd_items[opt1_idx].look_count == 2u && !sd_items[opt1_idx].is_current);
    assert(sd_items[opt2_idx].is_embedded && sd_items[opt2_idx].look_count == 1u && !sd_items[opt2_idx].is_current);

    assert(zvp_lut_hot_import_item(&ctx, &sd_items[opt1_idx]) == 0);
    assert(ctx.bundle_from_embedded && ctx.active_embed_kind == 2u);
    assert(ctx.num_slots == 3u);
    assert(strcmp(ctx.look_ids[1], "fuji-eterna") == 0);
    assert(strcmp(ctx.look_ids[2], "zve10m2-st") == 0);
    assert(strcmp(ctx.look_names[2], "ST") == 0);

    assert(zvp_lut_hot_import_item(&ctx, &sd_items[opt2_idx]) == 0);
    assert(ctx.bundle_from_embedded && ctx.active_embed_kind == 3u);
    assert(ctx.num_slots == 2u);
    assert(strcmp(ctx.look_names[1], "Neutral") == 0);
    assert(zvp_lut_scan_sd_bundles(&ctx, sd_items, ZVP_LUT_SD_MAX_ITEMS, &sd_cnt) == 0);
    assert(sd_cnt == opt_total && !sd_items[1].is_current &&
           !sd_items[opt1_idx].is_current && sd_items[opt2_idx].is_current);
    ops.fuji12_bundle_data = NULL;
    ops.fuji12_bundle_len  = 0u;
    ops.arri10_bundle_data = NULL;
    ops.arri10_bundle_len  = 0u;
    ctx.ops = ops;

    /* 8e. 模拟闪存损坏或非法 Magic 格式包：启动时安全拒绝并自动替换为内置 ZPLOOK01 */
    memcpy(g_mock_lut_bundle_disk, "BADMAGIC", 8u);
    g_mock_lut_bundle_disk_len = G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE;
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(ctx.bundle_from_embedded && ctx.active_embed_kind == 1u);
    assert(ctx.num_slots == 69u);
    assert(strcmp(ctx.look_ids[22], "fuji-nn") == 0 && strcmp(ctx.look_names[22], "NostalgicNeg") == 0);
    assert(strcmp(ctx.look_ids[23], "fuji-ebb") == 0 && strcmp(ctx.look_names[23], "BleachBypass") == 0);
    assert(strcmp(ctx.look_ids[24], "fuji-acros") == 0 && strcmp(ctx.look_short_names[24], "ACROS") == 0);
    assert(strcmp(ctx.look_ids[25], "ricoh-gr-std") == 0);
    assert(strcmp(ctx.look_ids[32], "g9m2-classic-neo") == 0);
    assert(strcmp(ctx.look_ids[39], "pentax-bright") == 0);
    assert(strcmp(ctx.look_ids[44], "arri-neutral") == 0 && strcmp(ctx.look_names[44], "Neutral") == 0);
    assert(strcmp(ctx.look_ids[53], "arri-visionteal") == 0 && strcmp(ctx.look_names[53], "VisionTeal") == 0);
    assert(strcmp(ctx.look_ids[54], "hasselblad-natural") == 0 && strcmp(ctx.look_short_names[54], "Hassel") == 0);
    assert(strcmp(ctx.look_ids[55], "hasselblad-x2d") == 0 && strcmp(ctx.look_short_names[55], "HNCS+") == 0);
    assert(strcmp(ctx.look_ids[56], "hasselblad-hncsf") == 0 && strcmp(ctx.look_names[56], "HNCS") == 0 && strcmp(ctx.look_short_names[56], "HNCS") == 0);
    assert(strcmp(ctx.look_ids[57], "hasselblad-thncs") == 0 && strcmp(ctx.look_names[57], "THNCS") == 0 && strcmp(ctx.look_short_names[57], "THNCS") == 0);
    assert(strcmp(ctx.look_ids[58], "leica-m8") == 0 && strcmp(ctx.look_short_names[58], "M8") == 0);
    assert(strcmp(ctx.look_ids[59], "leica-classic") == 0 && strcmp(ctx.look_short_names[59], "L-Cls") == 0);
    assert(strcmp(ctx.look_ids[60], "leica-natural") == 0 && strcmp(ctx.look_short_names[60], "L-Nat") == 0);
    assert(strcmp(ctx.look_ids[61], "red-ipp2-soft") == 0);
    assert(strcmp(ctx.look_ids[65], "red-achromic") == 0 && strcmp(ctx.look_short_names[65], "RED-BW") == 0);
    assert(strcmp(ctx.look_ids[66], "cineon-2383") == 0 && strcmp(ctx.look_short_names[66], "2383") == 0);
    assert(strcmp(ctx.look_ids[67], "cineon-3513") == 0 && strcmp(ctx.look_short_names[67], "3513") == 0);
    assert(strcmp(ctx.look_ids[68], "nikon-nlog709") == 0 && strcmp(ctx.look_short_names[68], "NLog") == 0);
    assert(memcmp(g_mock_lut_bundle_disk, g_zvp_zplook_default_blob, G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE) == 0);
    /* 二次冷启动时已持久化的新版默认包不得误触发 stale_builtin，须直接走闪存缓存并保持 embed_kind==1 */
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(!ctx.bundle_from_embedded && ctx.active_embed_kind == 1u);

    /* 8e1. 模拟旧版 56 款 V2 默认包升级：冷启动应自动识别 stale_builtin 并无缝迁移至 67 款新版 */
    {
        static uint8_t old_v2_56[ZVP_LUT_BUNDLE_HEADER + 56u * ZVP_LUT_BUNDLE_ENTRY_V2 + 4u];
        memcpy(old_v2_56, g_zvp_zplook_default_blob, ZVP_LUT_BUNDLE_HEADER + 56u * ZVP_LUT_BUNDLE_ENTRY_V2);
        /* 旧版前 56 条结尾为 hasselblad-hncsf（当前 V3 位于 0-based index 55 / slot 56） */
        memcpy(old_v2_56 + ZVP_LUT_BUNDLE_HEADER + 55u * ZVP_LUT_BUNDLE_ENTRY_V2,
               g_zvp_zplook_default_blob + ZVP_LUT_BUNDLE_HEADER + 55u * ZVP_LUT_BUNDLE_ENTRY_V2,
               ZVP_LUT_BUNDLE_ENTRY_V2);
        wr_le32_test(old_v2_56 + 12u, 56u);
        wr_le32_test(old_v2_56 + sizeof(old_v2_56) - 4u,
                     zvp_lut_crc32(old_v2_56, sizeof(old_v2_56) - 4u));
        memcpy(g_mock_lut_bundle_disk, old_v2_56, sizeof(old_v2_56));
        g_mock_lut_bundle_disk_len = sizeof(old_v2_56);
        zvp_lut_init(&ctx, &ops);
        assert(zvp_lut_boot_activate(&ctx) == 0);
        assert(ctx.bundle_from_embedded && ctx.num_slots == 69u);
        assert(g_mock_lut_bundle_disk_len == G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE);
    }

    /* 8e1b. 模拟旧版 70 款内置默认包（含 NC+/VLV+/AST+）：重启应自动升级至 67 款新 V3（BAL 富士） */
    {
        static uint8_t old_v3_70[ZVP_LUT_BUNDLE_HEADER + 70u * ZVP_LUT_BUNDLE_ENTRY_V2 + 4u];
        const uint32_t esz_v2 = ZVP_LUT_BUNDLE_ENTRY_V2;
        const char *plus_ids[3] = { "fuji-nc-plus", "fuji-velvia-plus", "fuji-astia-plus" };
        memcpy(old_v3_70, g_zvp_zplook_default_blob, ZVP_LUT_BUNDLE_HEADER + 23u * esz_v2);
        for (uint32_t k = 0u; k < 3u; k++) {
            uint8_t *dst = old_v3_70 + ZVP_LUT_BUNDLE_HEADER + (23u + k) * esz_v2;
            memcpy(dst, g_zvp_zplook_default_blob + ZVP_LUT_BUNDLE_HEADER + 20u * esz_v2, esz_v2);
            memset(dst, 0, 32u);
            memcpy(dst, plus_ids[k], strlen(plus_ids[k]));
            uint32_t ecrc = zvp_lut_crc32(dst, esz_v2 - 4u);
            dst[esz_v2 - 4u] = (uint8_t)(ecrc & 0xFFu);
            dst[esz_v2 - 3u] = (uint8_t)((ecrc >> 8) & 0xFFu);
            dst[esz_v2 - 2u] = (uint8_t)((ecrc >> 16) & 0xFFu);
            dst[esz_v2 - 1u] = (uint8_t)((ecrc >> 24) & 0xFFu);
        }
        memcpy(old_v3_70 + ZVP_LUT_BUNDLE_HEADER + 26u * esz_v2,
               g_zvp_zplook_default_blob + ZVP_LUT_BUNDLE_HEADER + 23u * esz_v2,
               44u * esz_v2);
        wr_le32_test(old_v3_70 + 12u, 70u);
        wr_le32_test(old_v3_70 + sizeof(old_v3_70) - 4u,
                     zvp_lut_crc32(old_v3_70, sizeof(old_v3_70) - 4u));
        memcpy(g_mock_lut_bundle_disk, old_v3_70, sizeof(old_v3_70));
        g_mock_lut_bundle_disk_len = sizeof(old_v3_70);
        g_mock_lut_cfg_disk_len = 0u;
        zvp_lut_init(&ctx, &ops);
        assert(zvp_lut_boot_activate(&ctx) == 0);
        assert(ctx.bundle_from_embedded && ctx.num_slots == 69u);
        assert(g_mock_lut_bundle_disk_len == G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE);
        assert(strcmp(ctx.look_ids[25], "ricoh-gr-std") == 0);
        assert(strcmp(ctx.look_ids[44], "arri-neutral") == 0);
    }

    /* 8e2. 内置 V3 / V1Fuji 切换与持久化（旧独立 V2 / 富士 SL3 已移除内置） */
    assert(zvp_lut_scan_sd_bundles(&ctx, sd_items, ZVP_LUT_SD_MAX_ITEMS, &sd_cnt) == 0);
    {
        int32_t idx_v3 = -1, idx_v2 = -1, idx_v1 = -1, idx_fsl3 = -1;
        for (uint32_t si = 0u; si < sd_cnt; si++) {
            if (!sd_items[si].is_embedded) continue;
            if (strcmp(sd_items[si].path, ZVP_LUT_EMBED_DEFAULT_PATH) == 0) idx_v3 = (int32_t)si;
            else if (strcmp(sd_items[si].path, ZVP_LUT_EMBED_LEGACY_V2_PATH) == 0) idx_v2 = (int32_t)si;
            else if (strcmp(sd_items[si].path, ZVP_LUT_EMBED_LEGACY_V1_PATH) == 0) idx_v1 = (int32_t)si;
            else if (strcmp(sd_items[si].path, ZVP_LUT_EMBED_FUJI_SLOG3_PATH) == 0) idx_fsl3 = (int32_t)si;
        }
        (void)idx_v2;
        (void)idx_fsl3;
        assert(idx_v3 == 1);

#if ZVP_FEAT_LUT_LEGACY_V1
        assert(idx_v1 >= 0);
        assert(zvp_lut_hot_import_item(&ctx, &sd_items[idx_v1]) == 0);
        assert(ctx.bundle_from_embedded && ctx.active_embed_kind == 4u);
        assert(g_mock_lut_bundle_disk_len == G_ZVP_ZPLOOK_LEGACY_V1_BLOB_SIZE);
        assert(ctx.num_slots == 12u);
        assert(strcmp(ctx.look_ids[1], "fuji-provia") == 0);
        assert(strcmp(ctx.look_ids[11], "fuji-ebb") == 0);

        /* 主动切到 V1Fuji 后重启：应持久化保留 V1Fuji 而不被自动覆盖为 V3 */
        zvp_lut_init(&ctx, &ops);
        assert(zvp_lut_boot_activate(&ctx) == 0);
        assert(!ctx.bundle_from_embedded && ctx.active_embed_kind == 4u);
        assert(ctx.num_slots == 12u && strcmp(ctx.look_ids[1], "fuji-provia") == 0);
        assert(zvp_lut_scan_sd_bundles(&ctx, sd_items, ZVP_LUT_SD_MAX_ITEMS, &sd_cnt) == 0);
        assert(!sd_items[idx_v3].is_current && sd_items[idx_v1].is_current);

        /* 模拟闪存 V1Fuji 包损坏但 cfg 保留 V1Fuji 标志：启动应回退刷新为 V1Fuji 而非 V3 */
        g_mock_lut_bundle_disk[0] ^= 0xFFu;
        g_mock_lut_bundle_disk_len = G_ZVP_ZPLOOK_LEGACY_V1_BLOB_SIZE;
        zvp_lut_init(&ctx, &ops);
        assert(zvp_lut_boot_activate(&ctx) == 0);
        assert(ctx.bundle_from_embedded && ctx.active_embed_kind == 4u && ctx.num_slots == 12u);
        assert(strcmp(ctx.look_ids[1], "fuji-provia") == 0);
        assert(g_mock_lut_bundle_disk_len == G_ZVP_ZPLOOK_LEGACY_V1_BLOB_SIZE);
        assert(memcmp(g_mock_lut_bundle_disk, g_zvp_zplook_legacy_v1_blob, G_ZVP_ZPLOOK_LEGACY_V1_BLOB_SIZE) == 0);

        /* 切回 V3 后重启：标志清除并保持 V3 */
        assert(zvp_lut_hot_import_item(&ctx, &sd_items[idx_v3]) == 0);
        assert(ctx.bundle_from_embedded && ctx.active_embed_kind == 1u);
        zvp_lut_init(&ctx, &ops);
        assert(zvp_lut_boot_activate(&ctx) == 0);
        assert(!ctx.bundle_from_embedded && ctx.active_embed_kind == 1u);
#endif

#if ZVP_FEAT_LUT_LEGACY_V2
        assert(idx_v2 >= 0);
        assert(zvp_lut_hot_import_item(&ctx, &sd_items[idx_v2]) == 0);
        assert(ctx.bundle_from_embedded && ctx.active_embed_kind == 5u);
        assert(g_mock_lut_bundle_disk_len == G_ZVP_ZPLOOK_LEGACY_V2_BLOB_SIZE);

        /* 主动切到 V2 后重启：持久化保留 V2 而不被自动覆盖为 V3 */
        zvp_lut_init(&ctx, &ops);
        assert(zvp_lut_boot_activate(&ctx) == 0);
        assert(!ctx.bundle_from_embedded && ctx.active_embed_kind == 5u);
        assert(zvp_lut_scan_sd_bundles(&ctx, sd_items, ZVP_LUT_SD_MAX_ITEMS, &sd_cnt) == 0);
        assert(!sd_items[idx_v3].is_current && sd_items[idx_v2].is_current);

        /* 模拟老用户磁盘保留 V2 包但 cfg 无显式 V2 标志：冷启动须自动升级至 V3 */
        memcpy(g_mock_lut_bundle_disk, g_zvp_zplook_legacy_v2_blob, G_ZVP_ZPLOOK_LEGACY_V2_BLOB_SIZE);
        g_mock_lut_bundle_disk_len = G_ZVP_ZPLOOK_LEGACY_V2_BLOB_SIZE;
        g_mock_lut_cfg_disk_len = 0u;
        zvp_lut_init(&ctx, &ops);
        assert(zvp_lut_boot_activate(&ctx) == 0);
        assert(ctx.bundle_from_embedded && ctx.active_embed_kind == 1u);
        assert(g_mock_lut_bundle_disk_len == G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE);
#endif

#if ZVP_FEAT_LUT_FUJI_SLOG3
        assert(idx_fsl3 >= 0);
        assert(zvp_lut_hot_import_item(&ctx, &sd_items[idx_fsl3]) == 0);
        assert(ctx.bundle_from_embedded && ctx.active_embed_kind == 6u);
        assert(ctx.num_slots == 11u);
        assert(strcmp(ctx.look_ids[1], "fuji-provia") == 0);
        assert(strcmp(ctx.look_ids[10], "fuji-acros") == 0);

        /* 切到富士 SL3 后重启：应持久保留 10 款富士 SL3 包 */
        zvp_lut_init(&ctx, &ops);
        assert(zvp_lut_boot_activate(&ctx) == 0);
        assert(!ctx.bundle_from_embedded && ctx.active_embed_kind == 6u);
        assert(ctx.num_slots == 11u && strcmp(ctx.look_ids[1], "fuji-provia") == 0);
        assert(zvp_lut_scan_sd_bundles(&ctx, sd_items, ZVP_LUT_SD_MAX_ITEMS, &sd_cnt) == 0);
        assert(!sd_items[idx_v3].is_current && sd_items[idx_fsl3].is_current);

        /* 切回 V3 默认 67 款，供后续用例继续 */
        assert(zvp_lut_hot_import_item(&ctx, &sd_items[idx_v3]) == 0);
        assert(ctx.bundle_from_embedded && ctx.active_embed_kind == 1u && ctx.num_slots == 69u);
#endif
    }

    /* 8f. 同 CRC32 碰撞保护: 即使新旧包 digest 碰巧相等，只要字节不同，hot_import 仍须执行物理 SHM 更新 */
    assert(zvp_lut_hot_import_bytes(&ctx, g_mock_lut_sd_disk, g_mock_lut_sd_disk_len, 1, false) == 0);
    uint32_t gen_before = g_mock_color_shm.generation;
    ctx.bundle_digest = zvp_lut_crc32(g_zvp_zplook_default_blob, G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE - 4u);
    assert(zvp_lut_hot_import_bytes(&ctx, g_zvp_zplook_default_blob, G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE, 21, true) == 0);
    assert(g_mock_color_shm.generation == gen_before + 1u);
    assert(strcmp(ctx.look_ids[21], "fuji-nc") == 0);
    assert(strcmp(ctx.look_ids[32], "g9m2-classic-neo") == 0);
    assert(strcmp(ctx.look_ids[39], "pentax-bright") == 0);
    assert(strcmp(ctx.look_ids[58], "leica-m8") == 0);

    /* 8g. UI 简写映射: 富士/理光/索尼/松下/宾徕按 ID 与原名双匹配简写，自定义包原样透传 */
    assert(strcmp(zvp_lut_short_display_name("zve10m2-st", "ST"), "ST") == 0);
    assert(strcmp(zvp_lut_short_display_name("zve10m2-vv", "VV"), "VV") == 0);
    assert(strcmp(zvp_lut_short_display_name("zv1m2-vv", "M2_VV"), "VV") == 0);
    assert(strcmp(zvp_lut_short_display_name("fuji-cc", "ClassicChrome"), "CC") == 0);
    assert(strcmp(zvp_lut_short_display_name("fuji-nc", "ClassicNeg"), "NC") == 0);
    assert(strcmp(zvp_lut_short_display_name("fuji-nn", "NostalgicNeg"), "NN") == 0);
    assert(strcmp(zvp_lut_short_display_name("fuji-pnhi", "ProNegHi"), "PNH") == 0);
    assert(strcmp(zvp_lut_short_display_name("fuji-reala", "RealaAce"), "RA") == 0);
    assert(strcmp(zvp_lut_short_display_name("fuji-ebb", "BleachBypass"), "EBB") == 0);
    assert(strcmp(zvp_lut_short_display_name("ricoh-gr-pos", "GR_Positive"), "GR+") == 0);
    assert(strcmp(zvp_lut_short_display_name("ricoh-gr-neg", "GR_Negative"), "GR-") == 0);
    assert(strcmp(zvp_lut_short_display_name("ricoh-gr-hmono", "GR_HardMono"), "GRMH") == 0);
    assert(strcmp(zvp_lut_short_display_name("g9m2-classic-neo", "G9_ClassicNeo"), "G9N") == 0);
    assert(strcmp(zvp_lut_short_display_name("g9m2-leica-mono", "G9_LeicaMono"), "G9LM") == 0);
    assert(strcmp(zvp_lut_short_display_name("pentax-vibrant", "PX_Vibrant"), "PXV") == 0);
    assert(strcmp(zvp_lut_short_display_name("leica-m8", "Leica_M8"), "M8") == 0);
    assert(strcmp(zvp_lut_short_display_name("leica-classic", "Leica_Classic"), "L-Cls") == 0);
    assert(strcmp(zvp_lut_short_display_name("cineon-2383", "Kodak_2383"), "2383") == 0);
    assert(strcmp(zvp_lut_short_display_name("fuji-acros", "Acros"), "ACROS") == 0);
    assert(strcmp(zvp_lut_short_display_name("red-achromic", "RED_Achromic"), "RED-BW") == 0);
    assert(zvp_lut_look_is_monochrome("fuji-acros", NULL));
    assert(zvp_lut_look_is_monochrome("red-achromic", NULL));
    assert(strcmp(zvp_lut_short_display_name("custom-new-id", "ClassicChrome"), "CC") == 0);
    assert(strcmp(zvp_lut_short_display_name("custom-2383", "Kodak2383"), "Kodak2383") == 0);

    /* 8h. 息屏/休眠唤醒与半复位自愈检测 (VTable/Code/SHM 清零 + 残留 EC_Dir + YAP 颗粒重刷 + 外部冲突拦截) */
    ctx.grain[21] = 2u;
    assert(zvp_lut_force_refresh(&ctx) == 0);
    assert(g_mock_lut_yap_grain == 2u);
    bool intact = false;
    assert(zvp_lut_probe_kernel_intact(&ctx, &intact) == 0 && intact);

    /* 模拟 STR/息屏唤醒导致 RTOS 重加载：VTable、Code、SHM 与 YAP 全部回退 */
    reset_mock_lut_rtos_mem_only();
    assert(g_mock_lut_yap_grain == 0u);
    assert(zvp_lut_probe_kernel_intact(&ctx, &intact) == 0 && !intact);
    assert(!ctx.hook_installed);
    int prev_ref = g_mock_lut_refresh_calls;
    assert(zvp_lut_force_refresh(&ctx) == 0);
    assert(ctx.hook_installed && g_mock_color_shm.magic == ZVP_COLOR_MAGIC);
    assert(g_mock_color_shm.mode == ZVP_COLOR_MODE_ACTIVE && g_mock_color_shm.generation == 1u);
    assert(g_mock_lut_yap_grain == 2u);
    assert(g_mock_lut_refresh_calls == prev_ref + 1);
    assert(zvp_lut_probe_kernel_intact(&ctx, &intact) == 0 && intact);

    /* 模拟半复位 1：VTable 仍在 Hook，但 SHM 被清零 */
    memset(&g_mock_color_shm, 0, sizeof(g_mock_color_shm));
    assert(zvp_lut_probe_kernel_intact(&ctx, &intact) == 0 && !intact);
    assert(zvp_lut_force_refresh(&ctx) == 0);
    assert(zvp_lut_probe_kernel_intact(&ctx, &intact) == 0 && intact);

    /* 模拟半复位 2：VTable 退回原厂，但 EC_Dir 仍残留我方 SHM 重定向指针 */
    reset_mock_lut_rtos_mem_only();
    g_mock_ec_dir[0] = ZVP_COLOR_SHM_VMA + 0x888u;
    assert(zvp_lut_probe_kernel_intact(&ctx, &intact) == 0 && !intact);
    assert(zvp_lut_force_refresh(&ctx) == 0);
    assert(g_mock_ec_dir[0] == g_zvp_stock_ec_dir_orig[0]);
    assert(zvp_lut_probe_kernel_intact(&ctx, &intact) == 0 && intact);

    /* #193/#192: 唤醒恢复不调用 viewUnified2 原型刷新；休眠静默切 BYPASS、唤醒可恢复 ACTIVE */
    int prev_ref_np = g_mock_lut_refresh_calls;
    assert(zvp_lut_force_refresh_ex(&ctx, false) == 0);
    assert(g_mock_lut_refresh_calls == prev_ref_np);
    assert(g_mock_color_shm.mode == ZVP_COLOR_MODE_ACTIVE);
    zvp_lut_power_quiesce(&ctx);
    assert(ctx.power_quiesced && g_mock_color_shm.mode == ZVP_COLOR_MODE_BYPASS);
    assert(zvp_lut_force_refresh_ex(&ctx, false) == 0);
    assert(g_mock_color_shm.mode == ZVP_COLOR_MODE_ACTIVE && !ctx.power_quiesced);
    assert(g_mock_lut_refresh_calls == prev_ref_np);

    /* 模拟第三方冲突：VTable B[1] 被未知外部地址占用时应继续安全拒绝 */
    g_mock_live_vt_raw[1] = 0x12345678u;
    assert(zvp_lut_ensure_kernel_ready(&ctx) == -EBUSY);
    reset_mock_lut_rtos_mem_only();
    ctx.grain[21] = 0u;
    assert(zvp_lut_select_slot(&ctx, 0u, true, true) == 0);
}
#endif /* ZVP_FEAT_LUT */

#if ZVP_FEAT_NATIVE_TOUCH
#include "zvp_menu_touch.h"

static void test_menu_touch_logic(void)
{
    /* 1. Fn 快捷菜单 2x6 网格命中与退出区校验 */
    assert(zvp_menu_touch_fn_tile_index(320, 120) == -1); /* 上方退出区域 */
    assert(zvp_menu_touch_fn_tile_index(0, 260) == 0);
    assert(zvp_menu_touch_fn_tile_index(109, 369) == 0);
    assert(zvp_menu_touch_fn_tile_index(110, 300) == 1);
    assert(zvp_menu_touch_fn_tile_index(530, 300) == 5);
    assert(zvp_menu_touch_fn_tile_index(639, 479) == 11);
    assert(zvp_menu_touch_fn_tile_index(250, 370) == 8);

    /* 2. 主菜单左右滑翻页 vs 点击容差判定 */
    assert(zvp_menu_touch_classify_main_swipe(-60, 10, true) == ZVP_MTF_GESTURE_SWIPE_LEFT);
    assert(zvp_menu_touch_classify_main_swipe(55, -12, true) == ZVP_MTF_GESTURE_SWIPE_RIGHT);
    assert(zvp_menu_touch_classify_main_swipe(-47, 0, true) == ZVP_MTF_GESTURE_TAP);
    assert(zvp_menu_touch_classify_main_swipe(-60, 35, true) == ZVP_MTF_GESTURE_TAP);
    assert(zvp_menu_touch_classify_main_swipe(-80, 0, false) == ZVP_MTF_GESTURE_TAP);

    /* 3. 二级弹窗上下滑滚动 vs 点击判定 */
    assert(zvp_menu_touch_classify_popup_swipe(5, -40, true) == ZVP_MTF_GESTURE_SWIPE_UP);
    assert(zvp_menu_touch_classify_popup_swipe(10, 42, true) == ZVP_MTF_GESTURE_SWIPE_DOWN);
    assert(zvp_menu_touch_classify_popup_swipe(20, 20, true) == ZVP_MTF_GESTURE_TAP);

    /* 4. Fn 12 格环形最短路径方向与步数 */
    int dir = -1;
    assert(zvp_menu_touch_fn_ring_steps(0u, 2u, &dir) == 2 && dir == 1);
    assert(zvp_menu_touch_fn_ring_steps(0u, 11u, &dir) == 1 && dir == 0);
    assert(zvp_menu_touch_fn_ring_steps(10u, 1u, &dir) == 3 && dir == 1);
    assert(zvp_menu_touch_fn_ring_steps(1u, 10u, &dir) == 3 && dir == 0);

    /* 5. 开关策略状态 */
    assert(zvp_menu_touch_is_enabled());
    zvp_menu_touch_set_enabled(false);
    assert(!zvp_menu_touch_is_enabled());
    zvp_menu_touch_set_enabled(true);
    assert(zvp_menu_touch_is_enabled());

    /* 6. 回放单图左右滑切图手势判定 */
    assert(zvp_menu_touch_classify_pb_swipe(-60, 10, 60, true) == ZVP_MTF_GESTURE_SWIPE_LEFT);
    assert(zvp_menu_touch_classify_pb_swipe(55, -12, 55, true) == ZVP_MTF_GESTURE_SWIPE_RIGHT);
    assert(zvp_menu_touch_classify_pb_swipe(-47, 0, 47, true) == ZVP_MTF_GESTURE_TAP);
    assert(zvp_menu_touch_classify_pb_swipe(-60, 35, 60, true) == ZVP_MTF_GESTURE_TAP);
    assert(zvp_menu_touch_classify_pb_swipe(-80, 0, 80, false) == ZVP_MTF_GESTURE_TAP);

    /* 7. 回放双击进入/退出放大手势判定 */
    assert(zvp_menu_touch_is_double_tap(200u, 320, 240, 315, 245, true, 5));
    assert(zvp_menu_touch_is_double_tap(380u, 360, 200, 320, 240, true, 20));
    assert(!zvp_menu_touch_is_double_tap(0u, 320, 240, 320, 240, true, 0));
    assert(!zvp_menu_touch_is_double_tap(381u, 320, 240, 320, 240, true, 0));
    assert(!zvp_menu_touch_is_double_tap(180u, 320, 240, 320, 240, false, 0));
    assert(!zvp_menu_touch_is_double_tap(180u, 320, 240, 320, 240, true, 21));
    assert(!zvp_menu_touch_is_double_tap(180u, 361, 240, 320, 240, true, 0));
    assert(!zvp_menu_touch_is_double_tap(180u, 320, 281, 320, 240, true, 0));

    /* 8. 放大回放触摸拖动平移量化器 */
    int adx = 35, ady = 10;
    assert(zvp_menu_touch_zoom_pan_step(&adx, &ady, 28) == 2 && adx == 7 && ady == 10);
    adx = -30; ady = -10;
    assert(zvp_menu_touch_zoom_pan_step(&adx, &ady, 28) == 3 && adx == -2 && ady == -10);
    adx = 5; ady = 32;
    assert(zvp_menu_touch_zoom_pan_step(&adx, &ady, 28) == 0 && adx == 5 && ady == 4);
    adx = -5; ady = -29;
    assert(zvp_menu_touch_zoom_pan_step(&adx, &ady, 28) == 1 && adx == -5 && ady == -1);
    adx = 27; ady = -27;
    assert(zvp_menu_touch_zoom_pan_step(&adx, &ady, 28) == -1 && adx == 27 && ady == -27);
    assert(zvp_menu_touch_zoom_pan_step(NULL, &ady, 28) == -1);
    assert(zvp_menu_touch_zoom_pan_step(&adx, &ady, 0) == -1);

    /* 9. 菜单页可见行钳制（兼容拍照第 4 页 rows=7） */
    assert(zvp_menu_touch_visible_rows(0) == 0);
    assert(zvp_menu_touch_visible_rows(6) == 6);
    assert(zvp_menu_touch_visible_rows(7) == 6);
    assert(zvp_menu_touch_visible_rows(16) == 6);
    assert(zvp_menu_touch_visible_rows(-1) == -1);
    assert(zvp_menu_touch_visible_rows(17) == -1);

    /* 10. 单图回放滑动手势对应的 ViewSinglePb::slot73 action 映射 */
    assert(zvp_menu_touch_pb_swipe_action(ZVP_MTF_GESTURE_SWIPE_LEFT) == 14);
    assert(zvp_menu_touch_pb_swipe_action(ZVP_MTF_GESTURE_SWIPE_RIGHT) == 12);
    assert(zvp_menu_touch_pb_swipe_action(ZVP_MTF_GESTURE_TAP) == -1);
    assert(zvp_menu_touch_pb_swipe_action(ZVP_MTF_GESTURE_SWIPE_UP) == -1);

    /* 11. Fn 2x6 瓷砖主菜单状态判定（仅 state == 1 允许格间切换/确认，2/3 为二级子界面） */
    assert(zvp_menu_touch_is_fn_grid_state(1u));
    assert(!zvp_menu_touch_is_fn_grid_state(0u));
    assert(!zvp_menu_touch_is_fn_grid_state(2u));
    assert(!zvp_menu_touch_is_fn_grid_state(3u));
}

/* 回放图层栈顶层活跃视图判定。
 * roles 与 ViewManager.layers_arr 同序：索引 0 = 最底层，count-1 = 最顶层。
 *
 * 真机 bug 现场：删除一张图 → ViewDeleteThis4Single 确认框关闭后，它的图层槽位
 * 仍留在 layers_arr 顶层但 `[view+4] == 0`（非激活）。旧实现「遇到第一个非空
 * wrap 就判否」被这个残留槽位永久挡住，对焦框再也不回来，必须退出重进回放。 */
static void test_menu_touch_top_layer(void)
{
    const uint8_t SKIP = (uint8_t)ZVP_MTF_LAYER_SKIP;
    const uint8_t TGT  = (uint8_t)ZVP_MTF_LAYER_TARGET;
    const uint8_t ACT  = (uint8_t)ZVP_MTF_LAYER_ACTIVE;

    /* 1. 底层为单图预览、上层全是空槽位 → 目标就是最顶层活跃视图 */
    {
        const uint8_t r[] = { SKIP, TGT, SKIP };
        assert(zvp_mtf_resolve_top_layer(r, 3) == ZVP_MTF_LAYER_TARGET);
    }

    /* 2. 只有一层且就是目标 */
    {
        const uint8_t r[] = { TGT };
        assert(zvp_mtf_resolve_top_layer(r, 1) == ZVP_MTF_LAYER_TARGET);
    }

    /* 3. 删图后的现场：顶层残留一个已关闭视图（st=0），必须跳过 → 仍显示 */
    {
        const uint8_t r[] = { SKIP, TGT, SKIP, SKIP };
        assert(zvp_mtf_resolve_top_layer(r, 4) == ZVP_MTF_LAYER_TARGET);
    }
    /* 连续两个残留层也要能穿透（确认框 + Caution 叠加过的情况） */
    {
        const uint8_t r[] = { TGT, SKIP, SKIP, SKIP, SKIP };
        assert(zvp_mtf_resolve_top_layer(r, 5) == ZVP_MTF_LAYER_TARGET);
    }

    /* 4. 高层有活跃的放大 / 删除确认框 / 菜单 / 九宫格 → 必须隐藏 */
    {
        const uint8_t r[] = { SKIP, TGT, ACT };
        assert(zvp_mtf_resolve_top_layer(r, 3) == ZVP_MTF_LAYER_ACTIVE);
    }
    /* 活跃层在中间、上面还压着残留层：结论仍然是隐藏（残留层不改变判定） */
    {
        const uint8_t r[] = { TGT, ACT, SKIP, SKIP };
        assert(zvp_mtf_resolve_top_layer(r, 4) == ZVP_MTF_LAYER_ACTIVE);
    }
    /* 两个活跃层：取最上面那个（同为 ACTIVE，语义一致） */
    {
        const uint8_t r[] = { TGT, ACT, ACT };
        assert(zvp_mtf_resolve_top_layer(r, 3) == ZVP_MTF_LAYER_ACTIVE);
    }

    /* 5. 目标层在活跃层上方（放大退出后残留的放大层在下、预览在上）→ 显示 */
    {
        const uint8_t r[] = { ACT, TGT, SKIP };
        assert(zvp_mtf_resolve_top_layer(r, 3) == ZVP_MTF_LAYER_TARGET);
    }

    /* 6. 整栈没有活跃层 / 目标不在栈里 → SKIP（Fail-Closed） */
    {
        const uint8_t r[] = { SKIP, SKIP, SKIP };
        assert(zvp_mtf_resolve_top_layer(r, 3) == ZVP_MTF_LAYER_SKIP);
    }
    {
        const uint8_t r[] = { SKIP, ACT, SKIP };   /* ACT 下面没有目标 */
        assert(zvp_mtf_resolve_top_layer(r, 3) == ZVP_MTF_LAYER_ACTIVE);
    }

    /* 7. 边界：空指针 / 非正 count 一律 SKIP，不得越界读 */
    assert(zvp_mtf_resolve_top_layer(NULL, 4) == ZVP_MTF_LAYER_SKIP);
    assert(zvp_mtf_resolve_top_layer(NULL, 0) == ZVP_MTF_LAYER_SKIP);
    {
        const uint8_t r[] = { TGT };
        assert(zvp_mtf_resolve_top_layer(r, 0) == ZVP_MTF_LAYER_SKIP);
        assert(zvp_mtf_resolve_top_layer(r, -1) == ZVP_MTF_LAYER_SKIP);
    }
}

/* 回放单图预览可见性（zvp_mtf_pb_preview_visible）。
 *
 * 真机 bug 现场（第七轮日志实证）：删除一张图后，ViewSinglePb 被相机重新挂进
 * 上层容器视图——layer[1] 的 cur_idx 变成 -1，pb 槽位仍在 entries[14] 且虚表
 * 不变（0x177178a8），wrap 与 st 重建（st 由 1 变 5）。于是
 * get_topmost_pb_view() 扫完 layers_arr 直接 NOTFOUND 返回 0，
 * 「最顶层活跃视图必须是 pb」这条判据永远不成立 → 对焦框永久消失。
 *
 * 修法：判据 A（在栈上）保持原样；判据 B（不在栈上）回退原厂状态。
 * 这里的用例把两条分支的边界全部钉死，尤其确认回退不会把框画到
 * 九宫格索引 / 放大 / 菜单 / 确认框上面，也不会在符号缺失时误开。 */
static void test_menu_touch_pb_visible(void)
{
    const zvp_mtf_pb_miss_t NONE     = ZVP_MTF_PB_MISS_NONE;
    const zvp_mtf_pb_miss_t BADVM    = ZVP_MTF_PB_MISS_BADVM;
    const zvp_mtf_pb_miss_t SETMENU  = ZVP_MTF_PB_MISS_SETMENU;
    const zvp_mtf_pb_miss_t ZOOM     = ZVP_MTF_PB_MISS_ZOOM;
    const zvp_mtf_pb_miss_t NOTFOUND = ZVP_MTF_PB_MISS_NOTFOUND;

    /* ---- 判据 A：视图还在图层栈上，只认「最顶层活跃视图就是它」 ---- */
    /* 正常单图预览（健康基线 pb_ok）：不管原厂符号是否解析都要显示 */
    assert(zvp_mtf_pb_preview_visible(true, true, NONE, 16, false, false, true));
    assert(zvp_mtf_pb_preview_visible(true, true, NONE, -1, false, false, false));
    /* 上方压着活跃的放大 / 菜单 / 九宫格 / 确认框 → 隐藏 */
    assert(!zvp_mtf_pb_preview_visible(true, false, NONE, 16, false, false, true));
    /* 判据 A 不受 miss 取值影响（hit 非 0 时 miss 必为 NONE，这里只是加固） */
    assert(zvp_mtf_pb_preview_visible(true, true, NOTFOUND, 16, false, false, true));

    /* ---- 判据 B：不在栈上（删图后视图被容器重挂） ---- */
    /* 删图自动切到下一张：pbBase=16、菜单/确认框关、回放中 → 立刻恢复 */
    assert(zvp_mtf_pb_preview_visible(false, false, NOTFOUND, 16, false, false, true));
    /* 取消删除后同理（状态与上面完全一致，确认框关闭即恢复） */
    assert(zvp_mtf_pb_preview_visible(false, false, NOTFOUND, 16, false, false, true));

    /* 退出回放（取景/其它模式）：pbBase 可能滞后一帧，必须隐藏 */
    assert(!zvp_mtf_pb_preview_visible(false, false, NOTFOUND, 16, false, false, false));
    /* 原生菜单打开 */
    assert(!zvp_mtf_pb_preview_visible(false, false, NOTFOUND, 16, true, false, true));
    /* 删除确认框（Caution）弹出 */
    assert(!zvp_mtf_pb_preview_visible(false, false, NOTFOUND, 16, false, true, true));

    /* 九宫格索引 / 其它回放基底：原厂明确报 0x20 或其它值 → 隐藏 */
    assert(!zvp_mtf_pb_preview_visible(false, false, NOTFOUND, 0x20, false, false, true));
    assert(!zvp_mtf_pb_preview_visible(false, false, NOTFOUND, 0x00, false, false, true));
    assert(!zvp_mtf_pb_preview_visible(false, false, NOTFOUND, 0x11, false, false, true));
    /* 符号未解析（-1）→ Fail-Closed，绝不靠猜 */
    assert(!zvp_mtf_pb_preview_visible(false, false, NOTFOUND, -1, false, false, true));

    /* 被活跃的放大 / 原生菜单明确挡下：原因码不是 NOTFOUND，回退不成立 */
    assert(!zvp_mtf_pb_preview_visible(false, false, ZOOM, 16, false, false, true));
    assert(!zvp_mtf_pb_preview_visible(false, false, SETMENU, 16, false, false, true));
    /* ViewManager 结构异常：连图层都读不到，一律隐藏 */
    assert(!zvp_mtf_pb_preview_visible(false, false, BADVM, 16, false, false, true));
    /* 不可能态（不在栈上却又没有 miss 原因）：按 Fail-Closed 处理 */
    assert(!zvp_mtf_pb_preview_visible(false, false, NONE, 16, false, false, true));

    /* ---- 判据 B 的全真值表：任一原厂条件不满足都必须隐藏 ---- */
    for (int pb_base = -1; pb_base <= 0x21; ++pb_base) {
        for (int menu = 0; menu <= 1; ++menu) {
            for (int caution = 0; caution <= 1; ++caution) {
                for (int open = 0; open <= 1; ++open) {
                    bool expect = (pb_base == ZVP_MTF_PB_BASE_SINGLE) &&
                                  !menu && !caution && open;
                    bool got = zvp_mtf_pb_preview_visible(false, false, NOTFOUND, pb_base,
                                                          menu != 0, caution != 0, open != 0);
                    assert(got == expect);
                }
            }
        }
    }
}
#endif /* ZVP_FEAT_NATIVE_TOUCH */

#if ZVP_FEAT_COLOR_CAL
#include "zvp_color_cal.h"

static uint8_t g_mock_vph_ram[0x1000];
static uint8_t g_mock_cal_slot0_lut[ZVP_CAL_LUT_BUF_BYTES];
static uint8_t g_mock_cal_slot0_mtxa[ZVP_CAL_MTXA_BYTES];
static uint8_t g_mock_cal_dirty_flag = 0u;
static uint32_t g_mock_cal_dirty_slot = 99u;
static uint8_t g_mock_cal_cfg_file[256];
static size_t  g_mock_cal_cfg_len = 0u;
static bool    g_mock_cal_cfg_exists = false;

static int mock_cal_phys_read(uint32_t pa, void *out_buf, size_t len)
{
    (void)g_mock_vph_ram;
    if (pa >= ZVP_CAL_VPH_PA_SLOT0_LUT &&
        pa + len <= ZVP_CAL_VPH_PA_SLOT0_LUT + sizeof(g_mock_cal_slot0_lut)) {
        memcpy(out_buf, g_mock_cal_slot0_lut + (pa - ZVP_CAL_VPH_PA_SLOT0_LUT), len);
        return 0;
    }
    if (pa >= ZVP_CAL_VPH_PA_SLOT0_MTXA &&
        pa + len <= ZVP_CAL_VPH_PA_SLOT0_MTXA + sizeof(g_mock_cal_slot0_mtxa)) {
        memcpy(out_buf, g_mock_cal_slot0_mtxa + (pa - ZVP_CAL_VPH_PA_SLOT0_MTXA), len);
        return 0;
    }
    if (pa == ZVP_CAL_VPH_PA_DIRTY_FLAG && len == 1u) {
        *(uint8_t *)out_buf = g_mock_cal_dirty_flag;
        return 0;
    }
    if (pa == ZVP_CAL_VPH_PA_DIRTY_SLOT && len == 4u) {
        *(uint32_t *)out_buf = g_mock_cal_dirty_slot;
        return 0;
    }
    if (pa == ZVP_CAL_VPH_PA_ACTIVE_SLOT && len == 4u) {
        *(uint32_t *)out_buf = 0u;
        return 0;
    }
    return -1;
}

static int mock_cal_phys_write(uint32_t pa, const void *buf, size_t len)
{
    if (pa >= ZVP_CAL_VPH_PA_SLOT0_LUT &&
        pa + len <= ZVP_CAL_VPH_PA_SLOT0_LUT + sizeof(g_mock_cal_slot0_lut)) {
        memcpy(g_mock_cal_slot0_lut + (pa - ZVP_CAL_VPH_PA_SLOT0_LUT), buf, len);
        return 0;
    }
    if (pa >= ZVP_CAL_VPH_PA_SLOT0_MTXA &&
        pa + len <= ZVP_CAL_VPH_PA_SLOT0_MTXA + sizeof(g_mock_cal_slot0_mtxa)) {
        memcpy(g_mock_cal_slot0_mtxa + (pa - ZVP_CAL_VPH_PA_SLOT0_MTXA), buf, len);
        return 0;
    }
    if (pa == ZVP_CAL_VPH_PA_DIRTY_FLAG && len == 1u) {
        g_mock_cal_dirty_flag = *(const uint8_t *)buf;
        return 0;
    }
    if (pa == ZVP_CAL_VPH_PA_DIRTY_SLOT && len == 4u) {
        g_mock_cal_dirty_slot = *(const uint32_t *)buf;
        return 0;
    }
    return -1;
}

static int mock_cal_read_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    if (!path || strcmp(path, ZVP_CAL_CFG_PATH) != 0 || !g_mock_cal_cfg_exists) {
        return -2;
    }
    if (g_mock_cal_cfg_len > cap) return -7;
    memcpy(buf, g_mock_cal_cfg_file, g_mock_cal_cfg_len);
    if (out_len) *out_len = g_mock_cal_cfg_len;
    return 0;
}

static int mock_cal_write_file(const char *dir, const char *path, const void *buf, size_t len)
{
    (void)dir;
    if (!path || strcmp(path, ZVP_CAL_CFG_PATH) != 0 || len > sizeof(g_mock_cal_cfg_file)) {
        return -5;
    }
    memcpy(g_mock_cal_cfg_file, buf, len);
    g_mock_cal_cfg_len = len;
    g_mock_cal_cfg_exists = true;
    return 0;
}

static int mock_cal_remove_file(const char *path)
{
    if (path && strcmp(path, ZVP_CAL_CFG_PATH) == 0) {
        g_mock_cal_cfg_exists = false;
        g_mock_cal_cfg_len = 0u;
        return 0;
    }
    return -2;
}

static const char *g_mock_fc_sd_text = NULL;
static int mock_cal_read_sd_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    if (!path || strcmp(path, ZVP_CAL_FC_SD_PATH) != 0 || !g_mock_fc_sd_text) {
        return -2;
    }
    size_t n = strlen(g_mock_fc_sd_text);
    if (n > cap) {
        return -7;
    }
    memcpy(buf, g_mock_fc_sd_text, n);
    if (out_len) {
        *out_len = n;
    }
    return 0;
}

static void init_mock_factory_slot0(void)
{
    memset(g_mock_cal_slot0_lut, 0xAA, sizeof(g_mock_cal_slot0_lut));
    uint16_t id_mtx[9] = { 512, 0, 0, 0, 512, 0, 0, 0, 512 };
    memcpy(g_mock_cal_slot0_mtxa, id_mtx, sizeof(id_mtx));

    for (uint32_t ch = 0u; ch < 3u; ch++) {
        uint16_t pts[ZVP_CAL_LUT_POINTS];
        for (uint32_t i = 0u; i < ZVP_CAL_LUT_POINTS; i++) {
            pts[i] = (uint16_t)((i == ZVP_CAL_LUT_POINTS - 1u) ? 2047u : (i * 64u));
        }
        pts[1] = (uint16_t)(80u + ch * 10u);
        memcpy(g_mock_cal_slot0_lut + ch * ZVP_CAL_LUT_CH_STRIDE, pts, ZVP_CAL_LUT_CH_BYTES);
    }
    g_mock_cal_dirty_flag = 0u;
    g_mock_cal_dirty_slot = 99u;
}

static int16_t s11(uint16_t v)
{
    return (v & 0x400u) ? (int16_t)((int32_t)(v & 0x7ffu) - 2048) : (int16_t)(v & 0x7ffu);
}

static void test_color_cal_logic(void)
{
    init_mock_factory_slot0();
    g_mock_cal_cfg_exists = false;
    g_mock_cal_cfg_len = 0u;

    zvp_color_cal_platform_ops_t ops = {
        .phys_read         = mock_cal_phys_read,
        .phys_write        = mock_cal_phys_write,
        .read_file         = mock_cal_read_file,
        .atomic_write_file = mock_cal_write_file,
        .remove_file       = mock_cal_remove_file,
    };

    zvp_color_cal_ctx_t ctx;
    zvp_color_cal_init(&ctx, &ops);
    assert(zvp_color_cal_boot_activate(&ctx) == 0);
    assert(ctx.factory_captured && !ctx.enabled);

    zvp_cal_hw_payload_t pay;
    zvp_cal_build_payload(&ctx.factory_slot0, &ctx.params, &pay);
    assert(memcmp(&pay, &ctx.factory_slot0, sizeof(pay)) == 0);

    assert(zvp_color_cal_step_param(&ctx, ZVP_CAL_PARAM_TEMP, 10, 1000u) == 0);
    assert(ctx.enabled && !ctx.compare_original && ctx.preset_idx == ZVP_CAL_PRESET_CUSTOM);
    assert(g_mock_cal_dirty_flag == 1u && g_mock_cal_dirty_slot == 0u);
    assert(g_mock_cal_slot0_lut[0x44] == 0xAA && g_mock_cal_slot0_lut[0x96] == 0xAA);

    uint16_t cur_mtx[9];
    memcpy(cur_mtx, g_mock_cal_slot0_mtxa, sizeof(cur_mtx));
    assert(s11(cur_mtx[ZVP_CAL_HW_CH_R * 3u + ZVP_CAL_HW_CH_R]) > 512);
    assert(s11(cur_mtx[ZVP_CAL_HW_CH_B * 3u + ZVP_CAL_HW_CH_B]) < 512);

    assert(zvp_color_cal_step_param(&ctx, ZVP_CAL_PARAM_GAMMA, 10, 1100u) == 0);
    uint16_t ch0_pts[ZVP_CAL_LUT_POINTS];
    memcpy(ch0_pts, g_mock_cal_slot0_lut, sizeof(ch0_pts));
    assert(ch0_pts[16] > ctx.factory_slot0.lut_ch[0][16]);
    assert(ch0_pts[0] == 0u && ch0_pts[32] == 2047u);

    assert(zvp_color_cal_step_param(&ctx, ZVP_CAL_PARAM_SAT, -20, 1200u) == 0);
    memcpy(cur_mtx, g_mock_cal_slot0_mtxa, sizeof(cur_mtx));
    assert(s11(cur_mtx[ZVP_CAL_HW_CH_G * 3u + ZVP_CAL_HW_CH_R]) > 0);
    int32_t white_out_g = s11(cur_mtx[ZVP_CAL_HW_CH_R * 3u + ZVP_CAL_HW_CH_G]) +
                          s11(cur_mtx[ZVP_CAL_HW_CH_G * 3u + ZVP_CAL_HW_CH_G]) +
                          s11(cur_mtx[ZVP_CAL_HW_CH_B * 3u + ZVP_CAL_HW_CH_G]);
    assert(white_out_g >= 500 && white_out_g <= 525);

    assert(zvp_color_cal_toggle_compare(&ctx, 1300u) == 0);
    assert(ctx.compare_original);
    memcpy(cur_mtx, g_mock_cal_slot0_mtxa, sizeof(cur_mtx));
    assert(cur_mtx[0] == 512 && cur_mtx[4] == 512 && cur_mtx[8] == 512);
    assert(zvp_color_cal_toggle_compare(&ctx, 1400u) == 0);
    assert(!ctx.compare_original);
    memcpy(cur_mtx, g_mock_cal_slot0_mtxa, sizeof(cur_mtx));
    int32_t out_sum_r = s11(cur_mtx[ZVP_CAL_HW_CH_R * 3u + ZVP_CAL_HW_CH_R]) +
                        s11(cur_mtx[ZVP_CAL_HW_CH_G * 3u + ZVP_CAL_HW_CH_R]) +
                        s11(cur_mtx[ZVP_CAL_HW_CH_B * 3u + ZVP_CAL_HW_CH_R]);
    int32_t out_sum_b = s11(cur_mtx[ZVP_CAL_HW_CH_R * 3u + ZVP_CAL_HW_CH_B]) +
                        s11(cur_mtx[ZVP_CAL_HW_CH_G * 3u + ZVP_CAL_HW_CH_B]) +
                        s11(cur_mtx[ZVP_CAL_HW_CH_B * 3u + ZVP_CAL_HW_CH_B]);
    assert(out_sum_r > 512 && out_sum_b < 512);

    zvp_color_cal_tick(&ctx, 1400u + 700u);
    assert(!ctx.cfg_dirty && g_mock_cal_cfg_exists);

    /* 默认正常运行期 tick 不再周期性读取/重刷 Slot0 (0 后台耗电) */
    init_mock_factory_slot0();
    zvp_color_cal_tick(&ctx, 3000u);
    assert(ctx.reapply_count == 0u);
    assert(!zvp_color_cal_needs_fast_tick(&ctx));

    /* 仅当电源唤醒等显式触发 verify_once 时按需检查并重注 */
    assert(zvp_color_cal_verify_once(&ctx) == 1);
    assert(ctx.reapply_count == 1u && ctx.wake_reapply_count == 1u);
    assert(g_mock_cal_dirty_flag == 1u);
    memcpy(cur_mtx, g_mock_cal_slot0_mtxa, sizeof(cur_mtx));
    assert(s11(cur_mtx[ZVP_CAL_HW_CH_G * 3u + ZVP_CAL_HW_CH_R]) > 0);
    /* #204: VPH dirty_flag=1 忙态下绝不并发抢写，返回 -EBUSY */
    assert(zvp_color_cal_verify_once(&ctx) == -EBUSY);
    /* 模拟 VPH 主循环消费完 dirty_flag 清零 */
    g_mock_cal_dirty_flag = 0u;
    assert(zvp_color_cal_verify_once(&ctx) == 0);
    assert(ctx.reapply_count == 1u);
    /* #203: 第二次唤醒在 VPH 空闲稳态下同样按需恢复，不再被 1 次硬上限永久锁死 */
    init_mock_factory_slot0();
    g_mock_cal_dirty_flag = 0u;
    assert(zvp_color_cal_verify_once(&ctx) == 1);
    assert(ctx.reapply_count == 2u && ctx.wake_reapply_count == 2u && ctx.settle_pending);

    init_mock_factory_slot0();
    zvp_color_cal_ctx_t ctx2;
    zvp_color_cal_init(&ctx2, &ops);
    assert(zvp_color_cal_boot_activate(&ctx2) == 0);
    assert(ctx2.enabled && ctx2.params.vals[ZVP_CAL_PARAM_TEMP] == 10);
    assert(ctx2.params.vals[ZVP_CAL_PARAM_GAMMA] == 10);
    assert(ctx2.params.vals[ZVP_CAL_PARAM_SAT] == -20);

    g_mock_cal_cfg_file[sizeof(zvp_cal_cfg_disk_t) - 1u] ^= 0xFFu;
    zvp_color_cal_ctx_t ctx_bad;
    zvp_color_cal_init(&ctx_bad, &ops);
    assert(zvp_color_cal_boot_activate(&ctx_bad) != 0);
    assert(!ctx_bad.enabled);

    assert(zvp_color_cal_shutdown_reset(&ctx2, true) == 0);
    assert(!g_mock_cal_cfg_exists && !ctx2.enabled);
    assert(ctx2.reapply_count == 0u && ctx2.last_retry_ms == 0u);
    memcpy(cur_mtx, g_mock_cal_slot0_mtxa, sizeof(cur_mtx));
    assert(cur_mtx[0] == 512 && cur_mtx[4] == 512 && cur_mtx[8] == 512);

    assert(ctx.reapply_count == 2u);
    assert(zvp_color_cal_shutdown_reset(&ctx, true) == 0);
    assert(ctx.reapply_count == 0u && ctx.last_retry_ms == 0u);
}

#define MOCK_VPH_SRC_BASE_PA  0x044B93C0u
#define MOCK_VPH_SRC_SPAN     0x00008000u
static uint8_t g_mock_src_dram[MOCK_VPH_SRC_SPAN];
static uint8_t g_mock_src_dirty_flag = 0u;
static uint32_t g_mock_src_dirty_slot = 0u;
static uint32_t g_mock_src_read_calls = 0u;

static const struct {
    uint32_t mtx_pa;
    uint32_t lut_pa;
} k_test_src_pairs[ZVP_CAL_VPH_SRC_COUNT] = {
    { 0x044BC9F4u, 0x044B93C0u }, { 0x044BCA64u, 0x044BFE4Au },
    { 0x044BCAD4u, 0x044BFF4Au }, { 0x044BCB44u, 0x044C004Au },
    { 0x044BF364u, 0x044B94C2u }, { 0x044BF3D4u, 0x044C014Au },
    { 0x044BFCFAu, 0x044C024Au }, { 0x044BFD6Au, 0x044C034Au },
    { 0x044BFDDAu, 0x044C044Au }, { 0x044C054Au, 0x044C07EAu },
    { 0x044C05BAu, 0x044B9726u }, { 0x044BDE9Cu, 0x044C08EAu },
    { 0x044C062Au, 0x044C09EAu }, { 0x044C069Au, 0x044C0AEAu },
    { 0x044C070Au, 0x044C0BEAu }, { 0x044C077Au, 0x044C0CEAu },
};

static int mock_src_phys_read(uint32_t pa, void *out_buf, size_t len)
{
    g_mock_src_read_calls++;
    if (pa >= MOCK_VPH_SRC_BASE_PA &&
        pa + len <= MOCK_VPH_SRC_BASE_PA + MOCK_VPH_SRC_SPAN) {
        memcpy(out_buf, g_mock_src_dram + (pa - MOCK_VPH_SRC_BASE_PA), len);
        return 0;
    }
    if (pa == ZVP_CAL_VPH_PA_DIRTY_FLAG && len == 1u) {
        *(uint8_t *)out_buf = g_mock_src_dirty_flag;
        return 0;
    }
    if (pa == ZVP_CAL_VPH_PA_DIRTY_SLOT && len == 4u) {
        *(uint32_t *)out_buf = g_mock_src_dirty_slot;
        return 0;
    }
    if (pa == ZVP_CAL_VPH_PA_ACTIVE_SLOT && len == 4u) {
        *(uint32_t *)out_buf = 0u;
        return 0;
    }
    return -1;
}

static int mock_src_phys_write(uint32_t pa, const void *buf, size_t len)
{
    if (pa >= MOCK_VPH_SRC_BASE_PA &&
        pa + len <= MOCK_VPH_SRC_BASE_PA + MOCK_VPH_SRC_SPAN) {
        memcpy(g_mock_src_dram + (pa - MOCK_VPH_SRC_BASE_PA), buf, len);
        return 0;
    }
    if (pa == ZVP_CAL_VPH_PA_DIRTY_FLAG && len == 1u) {
        g_mock_src_dirty_flag = *(const uint8_t *)buf;
        return 0;
    }
    if (pa == ZVP_CAL_VPH_PA_DIRTY_SLOT && len == 4u) {
        g_mock_src_dirty_slot = *(const uint32_t *)buf;
        return 0;
    }
    return -1;
}

static void init_mock_src_slot(uint32_t mtx_pa, uint32_t lut_pa, uint16_t diag_q9, uint16_t pt1_base)
{
    uint16_t mtx[9] = { diag_q9, 0, 0, 0, diag_q9, 0, 0, 0, diag_q9 };
    memcpy(g_mock_src_dram + (mtx_pa + 0x2au - MOCK_VPH_SRC_BASE_PA), mtx, sizeof(mtx));
    for (uint32_t ch = 0u; ch < 3u; ch++) {
        uint16_t pts[ZVP_CAL_LUT_POINTS];
        for (uint32_t i = 0u; i < ZVP_CAL_LUT_POINTS; i++) {
            pts[i] = (uint16_t)((i == ZVP_CAL_LUT_POINTS - 1u) ? 2047u : (i * 64u));
        }
        pts[1] = (uint16_t)(pt1_base + ch * 10u);
        memcpy(g_mock_src_dram + (lut_pa - MOCK_VPH_SRC_BASE_PA) + ch * ZVP_CAL_LUT_CH_STRIDE,
               pts, ZVP_CAL_LUT_CH_BYTES);
    }
}

static void test_color_cal_source_templates(void)
{
    memset(g_mock_src_dram, 0xAA, sizeof(g_mock_src_dram));
    g_mock_cal_cfg_exists = false;
    g_mock_cal_cfg_len = 0u;
    g_mock_src_dirty_flag = 0u;
    g_mock_src_dirty_slot = 99u;

    init_mock_src_slot(ZVP_CAL_VPH_PA_SLOT0_MTX, ZVP_CAL_VPH_PA_SLOT0_LUT, 512u, 80u);
    for (uint32_t i = 0u; i < ZVP_CAL_VPH_SRC_COUNT; i++) {
        uint16_t pt1 = (i >= 9u) ? 77u : 80u;
        uint16_t diag = (i == 15u) ? 400u : 512u; /* #15 模拟非单位矩阵指纹不匹配 */
        init_mock_src_slot(k_test_src_pairs[i].mtx_pa, k_test_src_pairs[i].lut_pa, diag, pt1);
    }

    zvp_color_cal_platform_ops_t ops = {
        .phys_read         = mock_src_phys_read,
        .phys_write        = mock_src_phys_write,
        .read_file         = mock_cal_read_file,
        .atomic_write_file = mock_cal_write_file,
        .remove_file       = mock_cal_remove_file,
    };

    zvp_color_cal_ctx_t ctx;
    zvp_color_cal_init(&ctx, &ops);
    assert(zvp_color_cal_boot_activate(&ctx) == 0);
    assert(ctx.factory_captured && ctx.src_probed);
    assert(ctx.src_active_count == 15u);
    assert(ctx.src_active[15] == 0u);

    /* 开启校色并调伽马+色温：所有 15 对合格源模板被同步更新 */
    assert(zvp_color_cal_step_param(&ctx, ZVP_CAL_PARAM_TEMP, 12, 1000u) == 0);
    assert(zvp_color_cal_step_param(&ctx, ZVP_CAL_PARAM_GAMMA, 8, 1050u) == 0);
    assert(ctx.src_patched);
    assert(zvp_color_cal_flush_cfg(&ctx) == 0);
    assert(!zvp_color_cal_needs_fast_tick(&ctx));
    assert(g_mock_src_dram[k_test_src_pairs[0].lut_pa - MOCK_VPH_SRC_BASE_PA + 0x44u] == 0xAAu);

    /* 连续多次运行周期 tick，验证 0 次 /dev/mem 读取 (彻底零后台巡检耗电) */
    uint32_t reads_before = g_mock_src_read_calls;
    for (uint32_t i = 0u; i < 50u; i++) {
        zvp_color_cal_tick(&ctx, 1100u + i * 100u);
    }
    assert(g_mock_src_read_calls == reads_before);

    /* 读取 #09 原厂未污染前的 #15 仍应保持未被改动 */
    uint16_t mtx15[9];
    memcpy(mtx15, g_mock_src_dram + (k_test_src_pairs[15].mtx_pa + 0x2au - MOCK_VPH_SRC_BASE_PA), sizeof(mtx15));
    assert(mtx15[0] == 400u);

    /* 模拟固件切相册/半按快门：依次将 #00 和 #09 拷贝到 Slot0，verify_once 同样零重刷 */
    g_mock_src_dirty_flag = 0u;
    memcpy(g_mock_src_dram + (ZVP_CAL_VPH_PA_SLOT0_MTX - MOCK_VPH_SRC_BASE_PA),
           g_mock_src_dram + (k_test_src_pairs[0].mtx_pa - MOCK_VPH_SRC_BASE_PA), 112u);
    memcpy(g_mock_src_dram + (ZVP_CAL_VPH_PA_SLOT0_LUT - MOCK_VPH_SRC_BASE_PA),
           g_mock_src_dram + (k_test_src_pairs[0].lut_pa - MOCK_VPH_SRC_BASE_PA), 256u);
    assert(zvp_color_cal_verify_once(&ctx) == 0);
    assert(ctx.reapply_count == 0u);

    memcpy(g_mock_src_dram + (ZVP_CAL_VPH_PA_SLOT0_MTX - MOCK_VPH_SRC_BASE_PA),
           g_mock_src_dram + (k_test_src_pairs[9].mtx_pa - MOCK_VPH_SRC_BASE_PA), 112u);
    memcpy(g_mock_src_dram + (ZVP_CAL_VPH_PA_SLOT0_LUT - MOCK_VPH_SRC_BASE_PA),
           g_mock_src_dram + (k_test_src_pairs[9].lut_pa - MOCK_VPH_SRC_BASE_PA), 256u);
    assert(zvp_color_cal_verify_once(&ctx) == 0);
    assert(ctx.reapply_count == 0u);

    /* 切到对比原色与恢复关闭时：所有活跃源模板完整还原为各自出厂原貌 */
    assert(zvp_color_cal_toggle_compare(&ctx, 1600u) == 0);
    assert(!ctx.src_patched);
    uint16_t src9_ch0[ZVP_CAL_LUT_POINTS], src0_mtx[9];
    memcpy(src9_ch0, g_mock_src_dram + (k_test_src_pairs[9].lut_pa - MOCK_VPH_SRC_BASE_PA), sizeof(src9_ch0));
    memcpy(src0_mtx, g_mock_src_dram + (k_test_src_pairs[0].mtx_pa + 0x2au - MOCK_VPH_SRC_BASE_PA), sizeof(src0_mtx));
    assert(src9_ch0[1] == 77u);
    assert(src0_mtx[0] == 512u && src0_mtx[4] == 512u && src0_mtx[8] == 512u);

    /* 高频预览步进（延迟同步源模板）：先只写 Slot0，80ms settle tick 后自动补齐源模板 */
    assert(zvp_color_cal_toggle_compare(&ctx, 1650u) == 0); /* 退出对比恢复开启 */
    assert(zvp_color_cal_step_param_ex(&ctx, ZVP_CAL_PARAM_TEMP, -4, false, 1700u) == 0);
    assert(ctx.src_sync_pending);
    assert(zvp_color_cal_needs_fast_tick(&ctx));
    zvp_color_cal_tick(&ctx, 1720u); /* 未到 80ms，仍挂起 */
    assert(ctx.src_sync_pending);
    zvp_color_cal_tick(&ctx, 1790u); /* 到期自动补写 15 对源模板 */
    assert(!ctx.src_sync_pending);
    assert(ctx.src_patched);
    assert(zvp_cal_pow(0.42, 1.0) == 0.42);

    assert(zvp_color_cal_shutdown_reset(&ctx, true) == 0);
    assert(!ctx.src_patched && !ctx.enabled);
}

static uint8_t  g_mock_hw_bright = ZVP_CAL_BRIGHT_0;
static uint32_t g_mock_hw_bright_set_calls = 0u;
static uint32_t g_mock_src_sel_idx = 6u;

static int mock_src_phys_read_with_sel(uint32_t pa, void *out_buf, size_t len)
{
    if (pa == ZVP_CAL_VPH_PA_SRC_SEL && len == 4u) {
        *(uint32_t *)out_buf = g_mock_src_sel_idx;
        return 0;
    }
    return mock_src_phys_read(pa, out_buf, len);
}

static int mock_get_bright_level(uint8_t *out_level)
{
    if (!out_level) return -1;
    *out_level = g_mock_hw_bright;
    return 0;
}

static int mock_set_bright_level(uint8_t level)
{
    if (level >= ZVP_CAL_BRIGHT_COUNT) return -1;
    g_mock_hw_bright = level;
    g_mock_hw_bright_set_calls++;
    /* 模拟晴朗天气切换到源模板 #09 (lut[1]=77)，手动档使用 #06 (lut[1]=96) */
    g_mock_src_sel_idx = (level == ZVP_CAL_BRIGHT_SUNNY) ? 9u : 6u;
    return 0;
}

static void test_color_cal_multi_brightness(void)
{
    memset(g_mock_src_dram, 0xAA, sizeof(g_mock_src_dram));
    g_mock_cal_cfg_exists = false;
    g_mock_cal_cfg_len = 0u;
    g_mock_hw_bright = ZVP_CAL_BRIGHT_0;
    g_mock_hw_bright_set_calls = 0u;
    g_mock_src_sel_idx = 6u;

    init_mock_src_slot(ZVP_CAL_VPH_PA_SLOT0_MTX, ZVP_CAL_VPH_PA_SLOT0_LUT, 512u, 96u);
    for (uint32_t i = 0u; i < ZVP_CAL_VPH_SRC_COUNT; i++) {
        uint16_t pt1 = (i >= 9u) ? 77u : 96u;
        init_mock_src_slot(k_test_src_pairs[i].mtx_pa, k_test_src_pairs[i].lut_pa, 512u, pt1);
    }

    /* 1. 验证旧版 v1 cal.cfg 自动迁移到 v2 */
    zvp_cal_cfg_disk_v1_t v1;
    memset(&v1, 0, sizeof(v1));
    v1.magic = ZVP_CAL_CFG_MAGIC;
    v1.version = ZVP_CAL_CFG_VERSION_V1;
    v1.enabled = 1u;
    v1.preset_idx = ZVP_CAL_PRESET_CUSTOM;
    v1.params.vals[ZVP_CAL_PARAM_TEMP] = 9;
    v1.crc32 = zvp_cal_crc32(&v1, offsetof(zvp_cal_cfg_disk_v1_t, crc32));
    memcpy(g_mock_cal_cfg_file, &v1, sizeof(v1));
    g_mock_cal_cfg_len = sizeof(v1);
    g_mock_cal_cfg_exists = true;

    zvp_color_cal_platform_ops_t ops = {
        .phys_read         = mock_src_phys_read_with_sel,
        .phys_write        = mock_src_phys_write,
        .read_file         = mock_cal_read_file,
        .atomic_write_file = mock_cal_write_file,
        .remove_file       = mock_cal_remove_file,
        .get_bright_level  = mock_get_bright_level,
        .set_bright_level  = mock_set_bright_level,
    };

    zvp_color_cal_ctx_t ctx;
    zvp_color_cal_init(&ctx, &ops);
    assert(zvp_color_cal_boot_activate(&ctx) == 0);
    assert(ctx.enabled && ctx.has_hw_bright && ctx.active_bright == ZVP_CAL_BRIGHT_0);
    assert(ctx.params.vals[ZVP_CAL_PARAM_TEMP] == 9);
    assert(ctx.cfg_dirty);
    zvp_color_cal_tick(&ctx, 1000u);
    assert(!ctx.cfg_dirty && g_mock_cal_cfg_len == sizeof(zvp_cal_cfg_disk_t));

    /* 2. 在 6 个亮度档位设置各自独立校色参数与预设 */
    assert(zvp_color_cal_select_bright(&ctx, ZVP_CAL_BRIGHT_M2, true, true, 1100u) == 0);
    assert(g_mock_hw_bright == ZVP_CAL_BRIGHT_M2 && g_mock_hw_bright_set_calls == 1u);
    assert(zvp_color_cal_step_param(&ctx, ZVP_CAL_PARAM_TEMP, -15, 1120u) == 0); /* 9 - 15 = -6 */
    assert(ctx.params.vals[ZVP_CAL_PARAM_TEMP] == -6);

    assert(zvp_color_cal_select_bright(&ctx, ZVP_CAL_BRIGHT_SUNNY, true, true, 1200u) == 0);
    assert(g_mock_hw_bright == ZVP_CAL_BRIGHT_SUNNY && g_mock_src_sel_idx == 9u);
    assert(zvp_color_cal_select_preset(&ctx, ZVP_CAL_PRESET_HIGH_CONTRAST, true, 1220u) == 0);
    assert(ctx.preset_idx == ZVP_CAL_PRESET_HIGH_CONTRAST);
    assert(ctx.params.vals[ZVP_CAL_PARAM_CONTRAST] == 12);

    /* 3. 验证晴朗天气基于 src#09 (pt1=77) 叠加高对比度 */
    assert(zvp_color_cal_toggle_compare(&ctx, 1300u) == 0); /* 对比原色：应还原到 77 */
    uint16_t slot0_lut[ZVP_CAL_LUT_POINTS];
    memcpy(slot0_lut, g_mock_src_dram + (ZVP_CAL_VPH_PA_SLOT0_LUT - MOCK_VPH_SRC_BASE_PA), sizeof(slot0_lut));
    assert(slot0_lut[1] == 77u);
    assert(zvp_color_cal_toggle_compare(&ctx, 1320u) == 0);

    /* 4. 切回 标准 0：依然保持 v1 迁移的 TEMP=9，与 -2 / 晴天 完全隔离 */
    assert(zvp_color_cal_select_bright(&ctx, ZVP_CAL_BRIGHT_0, true, true, 1400u) == 0);
    assert(ctx.params.vals[ZVP_CAL_PARAM_TEMP] == 9);
    assert(ctx.preset_idx == ZVP_CAL_PRESET_CUSTOM);
    assert(zvp_color_cal_toggle_compare(&ctx, 1420u) == 0);
    memcpy(slot0_lut, g_mock_src_dram + (ZVP_CAL_VPH_PA_SLOT0_LUT - MOCK_VPH_SRC_BASE_PA), sizeof(slot0_lut));
    assert(slot0_lut[1] == 96u);
    assert(zvp_color_cal_toggle_compare(&ctx, 1440u) == 0);

    /* 5. 模拟在原厂菜单把亮度改为 晴朗天气 后，外部同步立即切到高对比预设 */
    g_mock_hw_bright = ZVP_CAL_BRIGHT_SUNNY;
    g_mock_src_sel_idx = 9u;
    assert(zvp_color_cal_sync_external_bright(&ctx, 1500u));
    assert(ctx.active_bright == ZVP_CAL_BRIGHT_SUNNY);
    assert(ctx.preset_idx == ZVP_CAL_PRESET_HIGH_CONTRAST);
    assert(ctx.params.vals[ZVP_CAL_PARAM_CONTRAST] == 12);

    /* 5.5 模拟 VPH 主循环并发清零吞掉单次 toggle_compare/step_param 脏位：80ms 后 tick 应自动补触发并重归 0 轮询 */
    g_mock_src_dirty_flag = 0u;
    zvp_color_cal_tick(&ctx, 1520u); /* 未到 +80ms（1500+80=1580），不提前补刷 */
    assert(g_mock_src_dirty_flag == 0u);
    zvp_color_cal_tick(&ctx, 1590u); /* 到期触发一次有界补刷，重新置位 dirty_flag=1 */
    assert(g_mock_src_dirty_flag == 1u);
    g_mock_src_dirty_flag = 0u;
    zvp_color_cal_tick(&ctx, 1700u); /* 补刷完成后已回归零轮询，不再重复置位 */
    assert(g_mock_src_dirty_flag == 0u);

    /* 5.6 验证 @老陈 预设（亮度 +1 与 8 轴参数），并自动切档且保留原档位参数 */
    const zvp_cal_preset_info_t *lc = zvp_cal_get_preset(ZVP_CAL_PRESET_LAOCHEN);
    assert(lc != NULL && lc->bright_level == ZVP_CAL_BRIGHT_P1);
    assert(strcmp(lc->short_name, "@老陈") == 0);
    assert(lc->params.vals[ZVP_CAL_PARAM_TEMP]     == -1);
    assert(lc->params.vals[ZVP_CAL_PARAM_TINT]     == -3);
    assert(lc->params.vals[ZVP_CAL_PARAM_SAT]      == -3);
    assert(lc->params.vals[ZVP_CAL_PARAM_CONTRAST] == -2);
    assert(lc->params.vals[ZVP_CAL_PARAM_GAMMA]    == -15);
    assert(lc->params.vals[ZVP_CAL_PARAM_GAIN_R]   == 0);
    assert(lc->params.vals[ZVP_CAL_PARAM_GAIN_G]   == 1);
    assert(lc->params.vals[ZVP_CAL_PARAM_GAIN_B]   == 0);

    assert(zvp_color_cal_select_bright(&ctx, ZVP_CAL_BRIGHT_0, true, true, 1750u) == 0);
    assert(ctx.active_bright == ZVP_CAL_BRIGHT_0 && ctx.params.vals[ZVP_CAL_PARAM_TEMP] == 9);
    assert(zvp_color_cal_select_preset(&ctx, ZVP_CAL_PRESET_LAOCHEN, true, 1800u) == 0);
    assert(g_mock_hw_bright == ZVP_CAL_BRIGHT_P1);
    assert(ctx.active_bright == ZVP_CAL_BRIGHT_P1 && ctx.bright_mode == ZVP_CAL_BRIGHT_MODE_MANUAL);
    assert(ctx.preset_idx == ZVP_CAL_PRESET_LAOCHEN);
    assert(ctx.params.vals[ZVP_CAL_PARAM_GAMMA] == -15 && ctx.params.vals[ZVP_CAL_PARAM_GAIN_G] == 1);
    assert(ctx.profiles[ZVP_CAL_BRIGHT_0].params.vals[ZVP_CAL_PARAM_TEMP] == 9);
    assert(ctx.profiles[ZVP_CAL_BRIGHT_P1].preset_idx == ZVP_CAL_PRESET_LAOCHEN);
    assert(!ctx.cfg_dirty);

    /* 6. 持久化落盘 + 新实例开机按原厂当时亮度 (-2) 自动加载 -2 专属参数 */
    assert(zvp_color_cal_flush_cfg(&ctx) == 0);
    g_mock_hw_bright = ZVP_CAL_BRIGHT_M2;
    g_mock_src_sel_idx = 6u;
    zvp_color_cal_ctx_t ctx_re;
    zvp_color_cal_init(&ctx_re, &ops);
    assert(zvp_color_cal_boot_activate(&ctx_re) == 0);
    assert(ctx_re.active_bright == ZVP_CAL_BRIGHT_M2);
    assert(ctx_re.params.vals[ZVP_CAL_PARAM_TEMP] == -6);
    assert(ctx_re.profiles[ZVP_CAL_BRIGHT_SUNNY].preset_idx == ZVP_CAL_PRESET_HIGH_CONTRAST);
    assert(ctx_re.profiles[ZVP_CAL_BRIGHT_0].params.vals[ZVP_CAL_PARAM_TEMP] == 9);

    /* 正常关机 (delete_cfg=false) 不得篡改硬件亮度档位，仅安全复位 (delete_cfg=true) 才回退标准 0 档 */
    g_mock_hw_bright = ZVP_CAL_BRIGHT_P1;
    ctx_re.active_bright = ZVP_CAL_BRIGHT_P1;
    assert(zvp_color_cal_shutdown_reset(&ctx_re, false) == 0);
    assert(g_mock_hw_bright == ZVP_CAL_BRIGHT_P1);
    assert(g_mock_cal_cfg_exists);

    ctx_re.active_bright = ZVP_CAL_BRIGHT_P1;
    assert(zvp_color_cal_shutdown_reset(&ctx_re, true) == 0);
    assert(g_mock_hw_bright == ZVP_CAL_BRIGHT_0);
    assert(!g_mock_cal_cfg_exists);
    /* 复位必须把预设改写过的原生显示器亮度同步还原到标准档（手动 0） */
    assert(ctx_re.active_bright == ZVP_CAL_BRIGHT_0);
    assert(g_mock_hw_bright == ZVP_CAL_BRIGHT_0);
}

static uint32_t g_mock_sync_hw_backup_calls = 0u;
static int mock_sync_hw_backup(void)
{
    g_mock_sync_hw_backup_calls++;
    return 0;
}

static bool g_mock_hw_bright_ready = true;
static int mock_get_bright_level_gated(uint8_t *out_level)
{
    if (!g_mock_hw_bright_ready || !out_level) {
        return -1;
    }
    *out_level = g_mock_hw_bright;
    return 0;
}

static void test_color_cal_sunny_persistence(void)
{
    memset(g_mock_src_dram, 0xAA, sizeof(g_mock_src_dram));
    g_mock_cal_cfg_exists = false;
    g_mock_cal_cfg_len = 0u;
    g_mock_hw_bright = ZVP_CAL_BRIGHT_0;
    g_mock_hw_bright_set_calls = 0u;
    g_mock_hw_bright_ready = true;
    g_mock_src_sel_idx = 6u;

    init_mock_src_slot(ZVP_CAL_VPH_PA_SLOT0_MTX, ZVP_CAL_VPH_PA_SLOT0_LUT, 512u, 96u);
    for (uint32_t i = 0u; i < ZVP_CAL_VPH_SRC_COUNT; i++) {
        uint16_t pt1 = (i >= 9u) ? 77u : 96u;
        init_mock_src_slot(k_test_src_pairs[i].mtx_pa, k_test_src_pairs[i].lut_pa, 512u, pt1);
    }

    zvp_color_cal_platform_ops_t ops = {
        .phys_read         = mock_src_phys_read_with_sel,
        .phys_write        = mock_src_phys_write,
        .read_file         = mock_cal_read_file,
        .atomic_write_file = mock_cal_write_file,
        .remove_file       = mock_cal_remove_file,
        .get_bright_level  = mock_get_bright_level_gated,
        .set_bright_level  = mock_set_bright_level,
    };

    zvp_color_cal_ctx_t ctx;
    zvp_color_cal_init(&ctx, &ops);
    assert(zvp_color_cal_boot_activate(&ctx) == 0);

    /* 1. 手动 +2 -> 切入晴朗模式：mode/manual 解耦互不覆盖，且点击后即时原子落盘 */
    assert(zvp_color_cal_select_bright(&ctx, ZVP_CAL_BRIGHT_P2, true, true, 1000u) == 0);
    assert(ctx.bright_mode == ZVP_CAL_BRIGHT_MODE_MANUAL);
    assert(ctx.manual_bright == ZVP_CAL_BRIGHT_P2);
    assert(ctx.active_bright == ZVP_CAL_BRIGHT_P2);
    assert(!ctx.cfg_dirty && g_mock_cal_cfg_exists);

    assert(zvp_color_cal_select_bright(&ctx, ZVP_CAL_BRIGHT_SUNNY, true, true, 1100u) == 0);
    assert(ctx.bright_mode == ZVP_CAL_BRIGHT_MODE_SUNNY);
    assert(ctx.manual_bright == ZVP_CAL_BRIGHT_P2);
    assert(ctx.active_bright == ZVP_CAL_BRIGHT_SUNNY);
    assert(g_mock_hw_bright == ZVP_CAL_BRIGHT_SUNNY);
    assert(!ctx.cfg_dirty);
    const zvp_cal_cfg_disk_t *saved = (const zvp_cal_cfg_disk_t *)g_mock_cal_cfg_file;
    assert((saved->bright_flags & ZVP_CAL_CFG_BRF_VALID) != 0u);
    assert((saved->bright_flags & ZVP_CAL_CFG_BRF_SUNNY) != 0u);
    assert((saved->bright_flags & ZVP_CAL_CFG_BRF_MANUAL_MASK) == ZVP_CAL_BRIGHT_P2);

    /* 2. 重启时硬件(NVRAM)保持晴朗：boot_activate 后稳态保持晴朗、不会回落 +2，且不覆写硬件 */
    uint32_t set_calls_before_boot = g_mock_hw_bright_set_calls;
    zvp_color_cal_ctx_t ctx_boot;
    zvp_color_cal_init(&ctx_boot, &ops);
    assert(zvp_color_cal_boot_activate(&ctx_boot) == 0);
    assert(g_mock_hw_bright_set_calls == set_calls_before_boot);
    assert(ctx_boot.has_hw_bright);
    assert(ctx_boot.bright_mode == ZVP_CAL_BRIGHT_MODE_SUNNY);
    assert(ctx_boot.manual_bright == ZVP_CAL_BRIGHT_P2);
    assert(ctx_boot.active_bright == ZVP_CAL_BRIGHT_SUNNY);

    /* 3. 开机早期硬件接口尚未就绪：先保留 cal.cfg 中的晴朗，待硬件就绪由 tick 重试读取 */
    g_mock_hw_bright_ready = false;
    zvp_color_cal_ctx_t ctx_early;
    zvp_color_cal_init(&ctx_early, &ops);
    assert(zvp_color_cal_boot_activate(&ctx_early) == 0);
    assert(!ctx_early.has_hw_bright);
    assert(ctx_early.bright_mode == ZVP_CAL_BRIGHT_MODE_SUNNY);
    assert(ctx_early.active_bright == ZVP_CAL_BRIGHT_SUNNY);
    g_mock_hw_bright_ready = true;
    zvp_color_cal_tick(&ctx_early, 500u);
    assert(ctx_early.has_hw_bright);
    assert(ctx_early.active_bright == ZVP_CAL_BRIGHT_SUNNY);
    assert(g_mock_hw_bright_set_calls == set_calls_before_boot);

    /* 4. 晴朗 -> 手动(-1)往返切换，关机重启后应稳定停留在 -1 绝不弹回晴朗或旧 +2 */
    assert(zvp_color_cal_select_bright(&ctx_early, ZVP_CAL_BRIGHT_M1, true, true, 1200u) == 0);
    assert(ctx_early.bright_mode == ZVP_CAL_BRIGHT_MODE_MANUAL);
    assert(ctx_early.manual_bright == ZVP_CAL_BRIGHT_M1);
    assert(ctx_early.active_bright == ZVP_CAL_BRIGHT_M1);
    assert(g_mock_hw_bright == ZVP_CAL_BRIGHT_M1);

    zvp_color_cal_ctx_t ctx_manual_re;
    zvp_color_cal_init(&ctx_manual_re, &ops);
    assert(zvp_color_cal_boot_activate(&ctx_manual_re) == 0);
    assert(ctx_manual_re.bright_mode == ZVP_CAL_BRIGHT_MODE_MANUAL);
    assert(ctx_manual_re.manual_bright == ZVP_CAL_BRIGHT_M1);
    assert(ctx_manual_re.active_bright == ZVP_CAL_BRIGHT_M1);

    /* 5. 原生菜单把亮度从晴朗改回 -1 后立即关机(未更新 cal.cfg)：开机以硬件真源为准且绝不回弹 */
    assert(zvp_color_cal_select_bright(&ctx_manual_re, ZVP_CAL_BRIGHT_SUNNY, true, true, 1300u) == 0);
    assert(ctx_manual_re.active_bright == ZVP_CAL_BRIGHT_SUNNY);
    g_mock_hw_bright = ZVP_CAL_BRIGHT_M1; /* 模拟关机前在原生菜单切到 -1 */
    g_mock_src_sel_idx = 6u;
    uint32_t calls_before_native = g_mock_hw_bright_set_calls;
    zvp_color_cal_ctx_t ctx_native_override;
    zvp_color_cal_init(&ctx_native_override, &ops);
    assert(zvp_color_cal_boot_activate(&ctx_native_override) == 0);
    assert(g_mock_hw_bright_set_calls == calls_before_native); /* 绝不能用旧 cal.cfg 顶回硬件 */
    assert(g_mock_hw_bright == ZVP_CAL_BRIGHT_M1);
    assert(ctx_native_override.bright_mode == ZVP_CAL_BRIGHT_MODE_MANUAL);
    assert(ctx_native_override.manual_bright == ZVP_CAL_BRIGHT_M1);
    assert(ctx_native_override.active_bright == ZVP_CAL_BRIGHT_M1);

    /* 6. 旧版 cal.cfg (bright_flags == 0, active_bright == SUNNY) 兼容读取 */
    zvp_cal_cfg_disk_t legacy_sunny;
    memset(&legacy_sunny, 0, sizeof(legacy_sunny));
    legacy_sunny.magic = ZVP_CAL_CFG_MAGIC;
    legacy_sunny.version = ZVP_CAL_CFG_VERSION;
    legacy_sunny.enabled = 1u;
    legacy_sunny.active_bright = ZVP_CAL_BRIGHT_SUNNY;
    legacy_sunny.bright_flags = 0u;
    legacy_sunny.crc32 = zvp_cal_crc32(&legacy_sunny, offsetof(zvp_cal_cfg_disk_t, crc32));
    memcpy(g_mock_cal_cfg_file, &legacy_sunny, sizeof(legacy_sunny));
    g_mock_cal_cfg_len = sizeof(legacy_sunny);
    g_mock_cal_cfg_exists = true;
    g_mock_hw_bright = ZVP_CAL_BRIGHT_SUNNY;
    g_mock_src_sel_idx = 9u;
    zvp_color_cal_ctx_t ctx_legacy;
    zvp_color_cal_init(&ctx_legacy, &ops);
    assert(zvp_color_cal_boot_activate(&ctx_legacy) == 0);
    assert(ctx_legacy.bright_mode == ZVP_CAL_BRIGHT_MODE_SUNNY);
    assert(ctx_legacy.manual_bright == ZVP_CAL_BRIGHT_0);
    assert(ctx_legacy.active_bright == ZVP_CAL_BRIGHT_SUNNY);

    /* 7. 验证异步 ModelDisplay 落定前不提前 sync_hw_backup、不被旧回读反覆盖，落定后立即刷盘 */
    g_mock_sync_hw_backup_calls = 0u;
    g_mock_hw_bright = ZVP_CAL_BRIGHT_0;
    zvp_color_cal_platform_ops_t ops_async = ops;
    ops_async.set_bright_level = NULL;
    ops_async.sync_hw_backup = mock_sync_hw_backup;
    /* 用原 set_bright_level 后人工回退 g_mock_hw_bright 模拟异步投递尚未落定 */
    ops_async.set_bright_level = mock_set_bright_level;

    zvp_color_cal_ctx_t ctx_async;
    zvp_color_cal_init(&ctx_async, &ops_async);
    assert(zvp_color_cal_boot_activate(&ctx_async) == 0);
    assert(zvp_color_cal_select_bright(&ctx_async, ZVP_CAL_BRIGHT_P2, true, true, 2000u) == 0);
    g_mock_hw_bright = ZVP_CAL_BRIGHT_P1; /* 模拟 ModelDisplay 异步写 0x01070055=4 尚未完成，此时仍返回旧值 3 */
    assert(ctx_async.hw_bright_sync_pending);
    assert(zvp_color_cal_needs_fast_tick(&ctx_async));
    assert(!zvp_color_cal_sync_external_bright(&ctx_async, 2010u)); /* 未落定期间绝不被旧硬件值反覆盖 */
    assert(ctx_async.active_bright == ZVP_CAL_BRIGHT_P2);
    zvp_color_cal_tick(&ctx_async, 2030u); /* hw=3 != target=4，不提前刷 Flash */
    assert(g_mock_sync_hw_backup_calls == 0u);
    assert(ctx_async.hw_bright_sync_pending);
    g_mock_hw_bright = ZVP_CAL_BRIGHT_P2; /* ModelDisplay 异步写入完成，info=10 读回为 4 */
    zvp_color_cal_tick(&ctx_async, 2060u);
    assert(g_mock_sync_hw_backup_calls == 1u);
    assert(!ctx_async.hw_bright_sync_pending);
    assert(!zvp_color_cal_needs_fast_tick(&ctx_async));
}

static void test_color_cal_boot_reapply(void)
{
    memset(g_mock_src_dram, 0xAA, sizeof(g_mock_src_dram));
    g_mock_cal_cfg_exists = false;
    g_mock_cal_cfg_len = 0u;
    g_mock_hw_bright = ZVP_CAL_BRIGHT_0;
    g_mock_hw_bright_ready = true;
    g_mock_src_sel_idx = 6u;
    g_mock_src_dirty_flag = 0u;

    init_mock_src_slot(ZVP_CAL_VPH_PA_SLOT0_MTX, ZVP_CAL_VPH_PA_SLOT0_LUT, 512u, 96u);
    for (uint32_t i = 0u; i < ZVP_CAL_VPH_SRC_COUNT; i++) {
        init_mock_src_slot(k_test_src_pairs[i].mtx_pa, k_test_src_pairs[i].lut_pa, 512u, 96u);
    }

    zvp_color_cal_platform_ops_t ops = {
        .phys_read         = mock_src_phys_read_with_sel,
        .phys_write        = mock_src_phys_write,
        .read_file         = mock_cal_read_file,
        .atomic_write_file = mock_cal_write_file,
        .remove_file       = mock_cal_remove_file,
        .get_bright_level  = mock_get_bright_level_gated,
        .set_bright_level  = mock_set_bright_level,
    };

    /* 先生成一份 en=1, TEMP=+12, GAMMA=+6 的持久化 cal.cfg */
    zvp_color_cal_ctx_t setup;
    zvp_color_cal_init(&setup, &ops);
    assert(zvp_color_cal_boot_activate(&setup) == 0);
    assert(zvp_color_cal_step_param(&setup, ZVP_CAL_PARAM_TEMP, 12, 500u) == 0);
    assert(zvp_color_cal_step_param(&setup, ZVP_CAL_PARAM_GAMMA, 6, 510u) == 0);
    assert(zvp_color_cal_flush_cfg(&setup) == 0);
    uint16_t expect_mtx[9];
    memcpy(expect_mtx, g_mock_src_dram + (ZVP_CAL_VPH_PA_SLOT0_MTX + 0x2au - MOCK_VPH_SRC_BASE_PA), sizeof(expect_mtx));
    assert(expect_mtx[0] != 512u);

    /* 1. 模拟冷启动重启：恢复 DRAM 为出厂单位阵后执行 boot_activate */
    init_mock_src_slot(ZVP_CAL_VPH_PA_SLOT0_MTX, ZVP_CAL_VPH_PA_SLOT0_LUT, 512u, 96u);
    for (uint32_t i = 0u; i < ZVP_CAL_VPH_SRC_COUNT; i++) {
        init_mock_src_slot(k_test_src_pairs[i].mtx_pa, k_test_src_pairs[i].lut_pa, 512u, 96u);
    }
    zvp_color_cal_ctx_t ctx;
    zvp_color_cal_init(&ctx, &ops);
    assert(zvp_color_cal_boot_activate(&ctx) == 0);
    assert(ctx.enabled && ctx.boot_reapply_stage == 1u && ctx.boot_reapply_due_ms == 0u);
    assert(!zvp_color_cal_needs_fast_tick(&ctx)); /* 不拉高 fast tick */

    /* 锚定首跳 t=100 -> settle=180, stage1=1300 */
    zvp_color_cal_tick(&ctx, 100u);
    assert(ctx.boot_reapply_stage == 1u && ctx.boot_reapply_due_ms == 1300u);
    g_mock_src_dirty_flag = 0u;
    zvp_color_cal_tick(&ctx, 180u); /* 消耗既有 80ms settle 补刷 */
    assert(!ctx.settle_pending && g_mock_src_dirty_flag == 1u);
    g_mock_src_dirty_flag = 0u;
    zvp_color_cal_tick(&ctx, 1299u);
    assert(g_mock_src_dirty_flag == 0u && ctx.boot_reapply_stage == 1u);

    /* Stage 1 (+1.2s): 模拟 Slot0 DRAM 未被改写但早期 DIRTY_FLAG 被硬件吞掉 */
    zvp_color_cal_tick(&ctx, 1300u);
    assert(g_mock_src_dirty_flag == 1u);
    assert(ctx.reapply_count == 0u); /* Slot0 DRAM 一致时不误递增 reapply_count */
    assert(ctx.boot_reapply_stage == 2u && ctx.boot_reapply_due_ms == 3100u);

    /* Stage 2 (+3.0s): 模拟原厂 VPH 初始化把 Slot0 与 src#0 覆盖回 512 单位阵 */
    init_mock_src_slot(ZVP_CAL_VPH_PA_SLOT0_MTX, ZVP_CAL_VPH_PA_SLOT0_LUT, 512u, 96u);
    init_mock_src_slot(k_test_src_pairs[0].mtx_pa, k_test_src_pairs[0].lut_pa, 512u, 96u);
    g_mock_src_dirty_flag = 0u;
    zvp_color_cal_tick(&ctx, 3100u);
    uint16_t cur_slot0[9], cur_src0[9];
    memcpy(cur_slot0, g_mock_src_dram + (ZVP_CAL_VPH_PA_SLOT0_MTX + 0x2au - MOCK_VPH_SRC_BASE_PA), sizeof(cur_slot0));
    memcpy(cur_src0, g_mock_src_dram + (k_test_src_pairs[0].mtx_pa + 0x2au - MOCK_VPH_SRC_BASE_PA), sizeof(cur_src0));
    assert(memcmp(cur_slot0, expect_mtx, sizeof(expect_mtx)) == 0);
    assert(memcmp(cur_src0, expect_mtx, sizeof(expect_mtx)) == 0);
    assert(g_mock_src_dirty_flag == 1u);
    assert(ctx.reapply_count == 1u);
    assert(ctx.boot_reapply_stage == 3u && ctx.boot_reapply_due_ms == 9100u);

    /* Stage 3 (+6.0s): 最后一次强触发并彻底收工归零 */
    g_mock_src_dirty_flag = 0u;
    zvp_color_cal_tick(&ctx, 9100u);
    assert(g_mock_src_dirty_flag == 1u);
    assert(ctx.boot_reapply_stage == 0u && ctx.boot_reapply_due_ms == 0u);
    assert(ctx.reapply_count == 1u);

    /* 9s 结束后彻底恢复 0 轮询与 0 触发 */
    uint32_t reads_done = g_mock_src_read_calls;
    g_mock_src_dirty_flag = 0u;
    for (uint32_t i = 0u; i < 30u; i++) {
        zvp_color_cal_tick(&ctx, 9200u + i * 200u);
    }
    assert(g_mock_src_read_calls == reads_done);
    assert(g_mock_src_dirty_flag == 0u);

    /* 1.5 (#203/#204): 超过 9s 窗口后收到 LiveView 就绪事件，仅在覆盖时补刷；忙态返回 -EBUSY 不误写入 */
    init_mock_src_slot(ZVP_CAL_VPH_PA_SLOT0_MTX, ZVP_CAL_VPH_PA_SLOT0_LUT, 512u, 96u);
    init_mock_src_slot(k_test_src_pairs[0].mtx_pa, k_test_src_pairs[0].lut_pa, 512u, 96u);
    g_mock_src_sel_idx = 0u;
    g_mock_src_dirty_flag = 1u;
    assert(zvp_color_cal_on_liveview_ready(&ctx, 18091u) == -EBUSY);
    assert(ctx.reapply_count == 1u);
    g_mock_src_dirty_flag = 0u;
    assert(zvp_color_cal_on_liveview_ready(&ctx, 18200u) == 1);
    assert(ctx.reapply_count == 2u && ctx.last_verify_src_restored);
    /* 完好状态下再次回调零写入 */
    g_mock_src_dirty_flag = 0u;
    assert(zvp_color_cal_on_liveview_ready(&ctx, 18300u) == 0);
    assert(g_mock_src_dirty_flag == 0u && ctx.reapply_count == 2u);

    /* 1.6 (#203/#204): 唤醒 verify_once 在 DIRTY_FLAG!=0 时返回 -EBUSY 不耗 wake_reapply_count；
     * 空闲后逐槽检查并精准恢复被固件还原的 src#0、src#1 + Slot0，且后续再次唤醒同样生效 */
    init_mock_src_slot(ZVP_CAL_VPH_PA_SLOT0_MTX, ZVP_CAL_VPH_PA_SLOT0_LUT, 512u, 96u);
    init_mock_src_slot(k_test_src_pairs[0].mtx_pa, k_test_src_pairs[0].lut_pa, 512u, 96u);
    init_mock_src_slot(k_test_src_pairs[1].mtx_pa, k_test_src_pairs[1].lut_pa, 512u, 96u);
    g_mock_src_sel_idx = 0u;
    g_mock_src_dirty_flag = 1u;
    assert(zvp_color_cal_verify_once(&ctx) == -EBUSY);
    assert(ctx.wake_reapply_count == 0u);
    g_mock_src_dirty_flag = 0u;
    assert(zvp_color_cal_verify_once(&ctx) == 1);
    assert(ctx.wake_reapply_count == 1u && ctx.last_verify_src_restored && ctx.settle_pending);
    uint16_t src0_after[ZVP_CAL_MTX_ELEMS];
    uint16_t src1_after[ZVP_CAL_MTX_ELEMS];
    memcpy(src0_after, g_mock_src_dram + (k_test_src_pairs[0].mtx_pa + 0x2au - MOCK_VPH_SRC_BASE_PA), sizeof(src0_after));
    memcpy(src1_after, g_mock_src_dram + (k_test_src_pairs[1].mtx_pa + 0x2au - MOCK_VPH_SRC_BASE_PA), sizeof(src1_after));
    assert(memcmp(src0_after, expect_mtx, sizeof(expect_mtx)) == 0);
    assert(memcmp(src1_after, expect_mtx, sizeof(expect_mtx)) == 0);
    /* 完好状态下再次校验零写入 */
    g_mock_src_dirty_flag = 0u;
    assert(zvp_color_cal_verify_once(&ctx) == 0);
    assert(g_mock_src_dirty_flag == 0u && ctx.wake_reapply_count == 1u);
    /* 第二次唤醒再次被重置时依然可以按需恢复 */
    init_mock_src_slot(ZVP_CAL_VPH_PA_SLOT0_MTX, ZVP_CAL_VPH_PA_SLOT0_LUT, 512u, 96u);
    init_mock_src_slot(k_test_src_pairs[0].mtx_pa, k_test_src_pairs[0].lut_pa, 512u, 96u);
    g_mock_src_dirty_flag = 0u;
    assert(zvp_color_cal_verify_once(&ctx) == 1);
    assert(ctx.wake_reapply_count == 2u && ctx.last_verify_src_restored);

    /* 2. 用户在冷启动窗口内手动关闭校色：立即取消剩余阶段，后续不再重开或刷写 */
    init_mock_src_slot(ZVP_CAL_VPH_PA_SLOT0_MTX, ZVP_CAL_VPH_PA_SLOT0_LUT, 512u, 96u);
    zvp_color_cal_ctx_t ctx_cancel;
    zvp_color_cal_init(&ctx_cancel, &ops);
    assert(zvp_color_cal_boot_activate(&ctx_cancel) == 0);
    assert(ctx_cancel.boot_reapply_stage == 1u);
    zvp_color_cal_tick(&ctx_cancel, 100u);
    assert(zvp_color_cal_set_enabled(&ctx_cancel, false, false, 200u) == 0);
    assert(!ctx_cancel.enabled && ctx_cancel.boot_reapply_stage == 0u);
    zvp_color_cal_tick(&ctx_cancel, 300u); /* 消耗关闭操作自身的 80ms settle */
    assert(!ctx_cancel.settle_pending);
    g_mock_src_dirty_flag = 0u;
    zvp_color_cal_tick(&ctx_cancel, 2000u);
    zvp_color_cal_tick(&ctx_cancel, 6000u);
    assert(!ctx_cancel.enabled && g_mock_src_dirty_flag == 0u);

    /* 3. 用户微调参数同样立即取消剩余冷启动补刷 */
    zvp_color_cal_ctx_t ctx_step;
    zvp_color_cal_init(&ctx_step, &ops);
    assert(zvp_color_cal_boot_activate(&ctx_step) == 0);
    assert(ctx_step.boot_reapply_stage == 1u);
    assert(zvp_color_cal_step_param(&ctx_step, ZVP_CAL_PARAM_SAT, -5, 300u) == 0);
    assert(ctx_step.boot_reapply_stage == 0u);
}
#endif /* ZVP_FEAT_COLOR_CAL */

#if ZVP_FEAT_SOUND || ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET
static void put_u16_le_test(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_u32_le_test(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* 回归测试 Issue #173：ZVP_FEAT_SOUND=OFF 时包围模块仍必须使用真实 OSAL 曝光常量解析 */
static void test_osal_exposure_pkt_parser_shared(void)
{
    uint8_t pkt[28];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 4u;
    put_u16_le_test(pkt + 2u, ZVP_OSAL_NOTIFY_EXPOSURE);
    put_u32_le_test(pkt + 4u, 42u);
    put_u32_le_test(pkt + 8u, ZVP_OSAL_NOTIFY_FLAG_EXPOSURE);
    put_u32_le_test(pkt + 12u, 2u);
    put_u32_le_test(pkt + 16u, 1u);

    zvp_shutter_exp_pkt_t parsed;
    assert(zvp_osal_parse_exposure_pkt_inline(pkt, sizeof(pkt), &parsed));
    assert(parsed.cmd == ZVP_OSAL_NOTIFY_EXPOSURE);
    assert(parsed.seq == 42u && parsed.flag == ZVP_OSAL_NOTIFY_FLAG_EXPOSURE);
    assert(parsed.member == 2u && parsed.ordinal == 1u);
    assert(zvp_osal_parse_exposure_pkt_inline(pkt, sizeof(pkt), NULL));

    put_u16_le_test(pkt + 2u, ZVP_OSAL_NOTIFY_CAPTURE_START);
    assert(zvp_osal_parse_exposure_pkt_inline(pkt, sizeof(pkt), &parsed));
    put_u16_le_test(pkt + 2u, ZVP_OSAL_NOTIFY_CONT_COUNT);
    assert(zvp_osal_parse_exposure_pkt_inline(pkt, sizeof(pkt), &parsed));

    /* 历史错误常量 (0x0502/0x0503/0x0504, 0x00000101) 必须被拒绝 */
    put_u16_le_test(pkt + 2u, 0x0502u);
    put_u32_le_test(pkt + 8u, 0x00000101u);
    assert(!zvp_osal_parse_exposure_pkt_inline(pkt, sizeof(pkt), &parsed));
    put_u16_le_test(pkt + 2u, ZVP_OSAL_NOTIFY_EXPOSURE);
    assert(!zvp_osal_parse_exposure_pkt_inline(pkt, sizeof(pkt), &parsed));
    put_u32_le_test(pkt + 8u, ZVP_OSAL_NOTIFY_FLAG_EXPOSURE);
    assert(!zvp_osal_parse_exposure_pkt_inline(pkt, 27u, &parsed));
    assert(!zvp_osal_parse_exposure_pkt_inline(NULL, sizeof(pkt), &parsed));
}
#endif

#if ZVP_FEAT_SOUND

static void test_shutter_burst_exposure_logic(void)
{
    uint8_t pkt[28];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 4u;
    put_u16_le_test(pkt + 2u, ZVP_OSAL_NOTIFY_EXPOSURE);
    put_u32_le_test(pkt + 4u, 1001u);
    put_u32_le_test(pkt + 8u, ZVP_OSAL_NOTIFY_FLAG_EXPOSURE);
    put_u32_le_test(pkt + 12u, 1u);
    put_u32_le_test(pkt + 16u, 0u);

    zvp_shutter_exp_pkt_t exp_pkt;
    assert(zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));
    assert(exp_pkt.cmd == ZVP_OSAL_NOTIFY_EXPOSURE);
    assert(exp_pkt.seq == 1001u && exp_pkt.member == 1u && exp_pkt.ordinal == 0u);

    /* 非法包长度/类型/标志位过滤 */
    assert(!zvp_shutter_parse_osal_exposure_pkt(pkt, 27u, &exp_pkt));
    pkt[0] = 6u;
    assert(!zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));
    pkt[0] = 4u;
    put_u32_le_test(pkt + 8u, 0xF001u);
    assert(!zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));
    put_u32_le_test(pkt + 8u, ZVP_OSAL_NOTIFY_FLAG_EXPOSURE);
    put_u16_le_test(pkt + 2u, ZVP_OSAL_NOTIFY_CAPTURE_START);
    assert(zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));

    zvp_shutter_burst_tracker_t tr;
    zvp_shutter_burst_init(&tr);

    /* 1. 非 0x1001 指令 (如 0x1000) 不直接触发播音 */
    assert(!zvp_shutter_should_play_on_exposure(&tr, &exp_pkt, 1000u));

    /* 2. 单拍：t=1000 按下 S2 发声，t=1030 首张 0x1001 确认包不重响 */
    put_u16_le_test(pkt + 2u, ZVP_OSAL_NOTIFY_EXPOSURE);
    assert(zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));
    assert(zvp_shutter_should_play_on_key(&tr, 1000u));
    assert(!zvp_shutter_should_play_on_exposure(&tr, &exp_pkt, 1030u));

    /* 同一序号重传也不重复发声 */
    assert(!zvp_shutter_should_play_on_exposure(&tr, &exp_pkt, 1200u));

    /* 3. 长按 Hi+ (11fps ≈ 91ms) 连拍第 2/3/4 张 0x1001 逐帧发声 */
    put_u32_le_test(pkt + 4u, 1002u);
    put_u32_le_test(pkt + 16u, 1u);
    assert(zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));
    assert(zvp_shutter_should_play_on_exposure(&tr, &exp_pkt, 1121u));

    /* 节流保护：小于 45ms 的抖动包屏蔽 */
    put_u32_le_test(pkt + 4u, 1003u);
    assert(zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));
    assert(!zvp_shutter_should_play_on_exposure(&tr, &exp_pkt, 1150u));

    /* 正常下一帧 @ 1212ms (+91ms) 响起，第 4 帧 @ 1303ms 响起 */
    put_u32_le_test(pkt + 4u, 1004u);
    put_u32_le_test(pkt + 16u, 2u);
    assert(zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));
    assert(zvp_shutter_should_play_on_exposure(&tr, &exp_pkt, 1212u));

    put_u32_le_test(pkt + 4u, 1005u);
    put_u32_le_test(pkt + 16u, 3u);
    assert(zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));
    assert(zvp_shutter_should_play_on_exposure(&tr, &exp_pkt, 1303u));

    assert(tr.key_trig_count == 1u);
    assert(tr.exp_trig_count == 3u);
    assert(tr.exp_dup_count == 3u);

    /* 4. Issue #131 回归：单拍 135ms 延迟首张 0x1001 应精确核销不重响 */
    zvp_shutter_burst_init(&tr);
    assert(zvp_shutter_should_play_on_key(&tr, 2000u));
    put_u32_le_test(pkt + 4u, 2001u);
    put_u32_le_test(pkt + 16u, 0u);
    assert(zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));
    assert(!zvp_shutter_should_play_on_exposure(&tr, &exp_pkt, 2135u));
    assert(tr.key_trig_count == 1u && tr.exp_trig_count == 0u && tr.exp_dup_count == 1u);

    /* 5. Issue #131 回归：暗光 420ms 延迟 + 连拍第 2/3 帧逐帧响起（仅核销首帧，不吞后续帧） */
    zvp_shutter_burst_init(&tr);
    assert(zvp_shutter_should_play_on_key(&tr, 3000u));
    put_u32_le_test(pkt + 4u, 3001u);
    put_u32_le_test(pkt + 16u, 0u);
    assert(zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));
    assert(!zvp_shutter_should_play_on_exposure(&tr, &exp_pkt, 3420u));
    put_u32_le_test(pkt + 4u, 3002u);
    put_u32_le_test(pkt + 16u, 1u);
    assert(zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));
    assert(zvp_shutter_should_play_on_exposure(&tr, &exp_pkt, 3511u));
    put_u32_le_test(pkt + 4u, 3003u);
    put_u32_le_test(pkt + 16u, 2u);
    assert(zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));
    assert(zvp_shutter_should_play_on_exposure(&tr, &exp_pkt, 3602u));
    assert(tr.key_trig_count == 1u && tr.exp_trig_count == 2u && tr.exp_dup_count == 1u);

    /* 6. 超时兜底：按键后 >=600ms 未见 0x1001，后续独立曝光仍正常发声 */
    zvp_shutter_burst_init(&tr);
    assert(zvp_shutter_should_play_on_key(&tr, 4000u));
    put_u32_le_test(pkt + 4u, 4001u);
    put_u32_le_test(pkt + 16u, 0u);
    assert(zvp_shutter_parse_osal_exposure_pkt(pkt, sizeof(pkt), &exp_pkt));
    assert(zvp_shutter_should_play_on_exposure(&tr, &exp_pkt, 4700u));
    assert(tr.key_trig_count == 1u && tr.exp_trig_count == 1u);
}
#endif /* ZVP_FEAT_SOUND */

#if ZVP_FEAT_PALETTE
static void test_palette_and_multi_float_touch(void)
{
    /* 1. 调色盘状态、双模式独立坐标、钳位、节流及单模重置 */
    zvp_palette_ctx_t pal;
    zvp_palette_init(&pal);
    assert(!pal.enabled);
    assert(pal.mode == ZVP_PALETTE_MODE_STYLE);
    assert(zvp_palette_is_neutral(&pal));

    zvp_palette_set_active_coords(&pal, 120, -150);
    assert(pal.style_x10 == 90);
    assert(pal.style_y10 == -90);
    assert(!zvp_palette_is_neutral(&pal));
    assert(zvp_palette_should_apply_now(&pal, 100u, false));
    zvp_palette_mark_applied(&pal, 100u);

    zvp_palette_toggle_mode(&pal);
    assert(pal.mode == ZVP_PALETTE_MODE_WB);
    assert(zvp_palette_active_is_neutral(&pal));
    zvp_palette_set_active_coords(&pal, -45, 35);
    assert(pal.wb_x10 == -45 && pal.wb_y10 == 35);
    assert(pal.style_x10 == 90 && pal.style_y10 == -90); /* 另一模式独立保留 */

    /* 100ms 节流保护 + force=true 绕过节流 */
    assert(!zvp_palette_should_apply_now(&pal, 150u, false));
    assert(zvp_palette_should_apply_now(&pal, 150u, true));
    assert(zvp_palette_should_apply_now(&pal, 200u, false));

    /* 1b. Issue #159 回归：非中性调色盘稳态已应用后若内核 hook 掉线或强制恢复，必须重新置位 dirty */
    zvp_palette_mark_applied(&pal, 200u);
    assert(!pal.dirty);
    assert(!zvp_palette_needs_resync(&pal, 25u, 25u, true, true, false));
    assert(zvp_palette_needs_resync(&pal, 25u, 25u, false, true, false));
    assert(zvp_palette_needs_resync(&pal, 25u, 25u, true, true, true));
    assert(zvp_palette_needs_resync(&pal, 25u, 24u, true, true, false));
    assert(zvp_palette_needs_resync(&pal, 25u, 25u, true, false, false));

    /* 重置仅归零当前激活模式(WB)，保留 STYLE */
    zvp_palette_reset_active(&pal);
    assert(pal.wb_x10 == 0 && pal.wb_y10 == 0);
    assert(pal.style_x10 == 90 && pal.style_y10 == -90);
    assert(!zvp_palette_is_neutral(&pal));

    /* 2. 合成矩阵与 16-bit EC_Gamma96 硬件边界及严格单调性校验 */
    static const int16_t k_expect_stock_coef[8] = { -30, -45, -107, 11, 95, 90, 141, 89 };
    zvp_lut_slot_packet_t stock_pkt, only_style_pkt, both_pkt;
    zvp_palette_set_coords(&pal, ZVP_PALETTE_MODE_STYLE, 0, 0);
    zvp_palette_set_coords(&pal, ZVP_PALETTE_MODE_WB, 0, 0);
    assert(!zvp_palette_needs_resync(&pal, 25u, 25u, true, false, true));
    assert(zvp_palette_needs_resync(&pal, 25u, 25u, true, true, false));
    zvp_palette_compose_packet(&pal, NULL, &stock_pkt);
    assert(stock_pkt.photo_matrix[0] == 1024 && stock_pkt.photo_matrix[4] == 1024 && stock_pkt.photo_matrix[8] == 1024);
    assert(stock_pkt.live_matrix[0] == 1024 && stock_pkt.live_matrix[4] == 1024 && stock_pkt.live_matrix[8] == 1024);
    assert(stock_pkt.photo_matrix[1] == 0 && stock_pkt.photo_matrix[2] == 0);
    for (int i = 0; i < 8; i++) {
        assert(stock_pkt.photo_coef[i] == k_expect_stock_coef[i]);
        assert(stock_pkt.live_coef[i] == k_expect_stock_coef[i]);
    }
    assert(stock_pkt.ec_sub1_y96[0] == 933u && stock_pkt.ec_sub1_y96[79] == 65500u);

    zvp_palette_set_coords(&pal, ZVP_PALETTE_MODE_STYLE, 55, -60);
    zvp_palette_compose_packet(&pal, NULL, &only_style_pkt);
    zvp_palette_set_coords(&pal, ZVP_PALETTE_MODE_WB, 60, -40);
    zvp_palette_compose_packet(&pal, NULL, &both_pkt);
    assert(both_pkt.photo_matrix[0] > only_style_pkt.photo_matrix[0]); /* WB 琥珀+洋红确实额外叠加强度 */
    assert(both_pkt.live_matrix[0] > only_style_pkt.live_matrix[0]);
    for (int i = 0; i < 9; i++) {
        assert(both_pkt.photo_matrix[i] >= -4096 && both_pkt.photo_matrix[i] <= 4096);
        assert(both_pkt.live_matrix[i] >= -4096 && both_pkt.live_matrix[i] <= 4096);
    }
    for (int i = 0; i < 96; i++) {
        assert(both_pkt.ec_sub0_y96[i] <= 65500u && both_pkt.ec_sub1_y96[i] <= 65500u);
        if (i > 0) {
            assert(both_pkt.ec_sub0_y96[i] >= both_pkt.ec_sub0_y96[i - 1]);
            assert(both_pkt.ec_sub1_y96[i] >= both_pkt.ec_sub1_y96[i - 1]);
        }
    }

    /* 3. LUT 单槽热覆盖 Ping-Pong SHM 演进与还原闭环 */
    reset_mock_lut_hw_and_disk();

    zvp_lut_platform_ops_t ops;
    init_default_lut_ops(&ops);

    zvp_lut_ctx_t lut;
    zvp_lut_init(&lut, &ops);
    assert(zvp_lut_boot_activate(&lut) == 0);
    assert(lut.num_slots > 2u);

    /* 在 sel==0 (原厂基底) 上下发单槽调色盘热覆盖 */
    assert(zvp_lut_select_slot(&lut, 0u, false, false) == 0);
    assert(!zvp_lut_get_base_slot_packet(&lut, 0u, &both_pkt));
    zvp_palette_compose_packet(&pal, NULL, &both_pkt);
    assert(zvp_lut_apply_palette_override(&lut, &both_pkt, true) == 0);
    assert(lut.pal_override_active);
    assert(lut.hook_installed);
    assert(g_mock_color_shm.mode == ZVP_COLOR_MODE_ACTIVE);
    assert(g_mock_color_shm.active_bank == 1u && g_mock_color_shm.generation == 1u);
    assert(lut.active_sel == 0u);            /* 对外仍保持用户选中的 0 号原厂基底 */

    /* 连续第 2 次拖动下发：Ping-Pong 翻转至 bank=0, gen=2 */
    zvp_palette_set_coords(&pal, ZVP_PALETTE_MODE_WB, -70, 50);
    zvp_palette_compose_packet(&pal, NULL, &both_pkt);
    assert(zvp_lut_apply_palette_override(&lut, &both_pkt, false) == 0);
    assert(g_mock_color_shm.active_bank == 0u && g_mock_color_shm.generation == 2u);

    /* 在覆盖态直接切槽到 sel=2，应恢复完整包状态并激活 2 号槽 */
    assert(zvp_lut_select_slot(&lut, 2u, false, true) == 0);
    assert(!lut.pal_override_active);
    assert(lut.kernel_catalog_digest == lut.bundle_digest);
    assert(g_mock_color_shm.active_bank == 1u && g_mock_color_shm.generation == 3u);

    /* 基于 sel=2 滤镜再叠加一次调色盘，然后归零还原 */
    zvp_lut_slot_packet_t base_lut2;
    assert(zvp_lut_get_base_slot_packet(&lut, 2u, &base_lut2));
    zvp_palette_compose_packet(&pal, &base_lut2, &both_pkt);
    assert(zvp_lut_apply_palette_override(&lut, &both_pkt, true) == 0);
    assert(lut.pal_override_active);
    assert(g_mock_color_shm.active_bank == 0u && g_mock_color_shm.generation == 4u);
    assert(zvp_lut_apply_palette_override(&lut, NULL, true) == 0);
    assert(!lut.pal_override_active);
    assert(g_mock_color_shm.active_bank == 1u && g_mock_color_shm.generation == 5u);
    assert(lut.kernel_catalog_digest == lut.bundle_digest);

    /* 4. 多悬浮热区触控隔离：主菜单关闭时，调色盘 + 弹出滤镜窗拦截，空白区透传 */
    zvp_input_state_t in;
    zvp_input_init(&in, ZVP_KEY_C1_DEFAULT);
    in.menu_visible = false;
    zvp_input_set_extra_float(&in, 0u, true, 8, 162, 216, 258);
    zvp_input_set_extra_float(&in, 1u, true, 230, 162, 112, 258);
    assert(zvp_input_has_active_overlay(&in));

    /* 点中取景中心 (450, 200) -> 透传对焦 */
    assert(zvp_input_process_touch(&in, 450, 200, true) == ZVP_ACT_NONE);
    assert(zvp_input_process_touch(&in, 450, 200, false) == ZVP_ACT_NONE);

    /* 点中调色盘方格内部 (100, 320) -> 拦截消费；手指滑出方格边界到 (260, 460) -> 继续跟随拦截直至松手 */
    assert((zvp_input_process_touch(&in, 100, 320, true) & ZVP_ACT_CONSUME_SYS) != 0u);
    assert((zvp_input_process_touch(&in, 260, 460, true) & ZVP_ACT_CONSUME_SYS) != 0u);
    assert((zvp_input_process_touch(&in, 260, 460, false) & ZVP_ACT_CONSUME_SYS) != 0u);

    /* 点中快捷滤镜窗 (280, 250) -> 拦截消费 */
    assert((zvp_input_process_touch(&in, 280, 250, true) & ZVP_ACT_CONSUME_SYS) != 0u);
    assert((zvp_input_process_touch(&in, 280, 250, false) & ZVP_ACT_CONSUME_SYS) != 0u);
}
#endif /* ZVP_FEAT_PALETTE */

static void test_fn_long_press_palette_and_short_replay(void)
{
    zvp_input_state_t in;
    zvp_input_init(&in, ZVP_KEY_C1_DEFAULT);
    assert(!in.menu_visible);

#if ZVP_FEAT_PALETTE
    /* 1. 短按 FN (<500ms)：按下暂扣 + 消费，未满阈值 tick 无动作，松手触发 REPLAY_FN 回放原厂 */
    uint32_t act = zvp_input_process_key(&in, ZVP_KEY_FN, true, 1000u);
    assert(act == (ZVP_ACT_DEFER_FN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_tick(&in, 1300u) == ZVP_ACT_NONE);
    act = zvp_input_process_key(&in, ZVP_KEY_FN, false, 1320u);
    assert(act == ZVP_ACT_REPLAY_FN);
    assert((act & ZVP_ACT_CONSUME_SYS) == 0u);
    assert((act & ZVP_ACT_TOGGLE_PALETTE) == 0u);

    /* 2. 长按 FN (>=500ms)：tick 立即触发 TOGGLE_PALETTE 并吞掉后续松手 */
    act = zvp_input_process_key(&in, ZVP_KEY_FN, true, 2000u);
    assert(act == (ZVP_ACT_DEFER_FN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_tick(&in, 2499u) == ZVP_ACT_NONE);
    act = zvp_input_tick(&in, 2500u);
    assert(act == (ZVP_ACT_TOGGLE_PALETTE | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_tick(&in, 2600u) == ZVP_ACT_NONE); /* 不重复触发 */
    act = zvp_input_process_key(&in, ZVP_KEY_FN, false, 2700u);
    assert(act == ZVP_ACT_CONSUME_SYS);

    /* 3. 无 tick 情况下直接长按松手 (>=500ms) 也能可靠触发 */
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 3000u) == (ZVP_ACT_DEFER_FN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 3550u) == (ZVP_ACT_TOGGLE_PALETTE | ZVP_ACT_CONSUME_SYS));
    assert(!in.fn_is_down);

    /* 4. 关闭 Fn 长按后：FN 按键直接零延迟透传原厂，tick 亦不再触发 */
    zvp_input_set_fn_long_mode(&in, ZVP_FN_LONG_OFF);
    assert(in.fn_long_mode == ZVP_FN_LONG_OFF && !in.fn_long_enabled);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 4000u) == ZVP_ACT_NONE);
    assert(zvp_input_tick(&in, 4600u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 4700u) == ZVP_ACT_NONE);

    /* 5. 长按打开滤镜 (ZVP_FN_LONG_LUT)：不依赖左滑开关；短按仍回放原厂 Fn，长按开关滤镜抽屉 */
    zvp_input_set_fn_long_mode(&in, ZVP_FN_LONG_LUT);
    assert(in.fn_long_mode == ZVP_FN_LONG_LUT && in.fn_long_enabled);

    /* 5b. 长按启动文件共享 (ZVP_FN_LONG_FILE_SHARE)：短按回放原厂 Fn，长按仅递增一次 share_toggle_seq */
    zvp_input_set_fn_long_mode(&in, ZVP_FN_LONG_FILE_SHARE);
    assert(in.fn_long_mode == ZVP_FN_LONG_FILE_SHARE && in.fn_long_enabled);
    uint32_t seq_before = in.share_toggle_seq;
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 5000u) == (ZVP_ACT_DEFER_FN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 5120u) == ZVP_ACT_REPLAY_FN);
    assert(in.share_toggle_seq == seq_before);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 6000u) == (ZVP_ACT_DEFER_FN | ZVP_ACT_CONSUME_SYS));
    (void)zvp_input_tick(&in, 6600u);
    assert(in.share_toggle_seq == seq_before + 1u);
    (void)zvp_input_tick(&in, 6800u);
    assert(in.share_toggle_seq == seq_before + 1u);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 6900u) == ZVP_ACT_CONSUME_SYS);
    assert(in.share_toggle_seq == seq_before + 1u);
    zvp_input_set_fn_long_mode(&in, ZVP_FN_LONG_LUT);
    zvp_input_set_edge_swipe_enabled(&in, false);

    /* 5a. 短按仍回放原厂 Fn */
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 5000u) == (ZVP_ACT_DEFER_FN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 5200u) == ZVP_ACT_REPLAY_FN);
    assert(!in.lut_drawer_open);

    /* 5b. 长按 >=500ms 打开滤镜抽屉（左滑已关闭亦生效） */
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 6000u) == (ZVP_ACT_DEFER_FN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_tick(&in, 6500u) == (ZVP_ACT_TOGGLE_LUT_DRAWER | ZVP_ACT_CONSUME_SYS));
    assert(in.lut_drawer_open);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 6600u) == ZVP_ACT_CONSUME_SYS);

    /* 5c. 抽屉开启态短按 Fn 仅消费不回放原厂，长按 >=500ms 关闭抽屉 */
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 7000u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 7150u) == ZVP_ACT_CONSUME_SYS);
    assert(in.lut_drawer_open);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 7500u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_tick(&in, 8000u) == (ZVP_ACT_TOGGLE_LUT_DRAWER | ZVP_ACT_CONSUME_SYS));
    assert(!in.lut_drawer_open);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 8100u) == ZVP_ACT_CONSUME_SYS);

    /* 5d. 插件主菜单打开时，长按 Fn 关闭主菜单并打开滤镜抽屉 */
    in.menu_visible = true;
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 9000u) == ZVP_ACT_CONSUME_SYS);
    act = zvp_input_tick(&in, 9500u);
    assert(act == (ZVP_ACT_CLOSE_MENU | ZVP_ACT_TOGGLE_LUT_DRAWER | ZVP_ACT_CONSUME_SYS));
    assert(!in.menu_visible && in.lut_drawer_open);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 9600u) == ZVP_ACT_CONSUME_SYS);
    zvp_input_set_lut_drawer_open(&in, false);

    /* 5e. 回放或原厂菜单开启时，Fn 零延迟透传不打开滤镜抽屉 */
    in.playback_active = true;
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 10000u) == ZVP_ACT_NONE);
    assert(zvp_input_tick(&in, 10600u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 10700u) == ZVP_ACT_NONE);
    in.playback_active = false;
    in.native_ui_open = true;
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 11000u) == ZVP_ACT_NONE);
    assert(zvp_input_tick(&in, 11600u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 11700u) == ZVP_ACT_NONE);
    in.native_ui_open = false;

    zvp_input_set_edge_swipe_enabled(&in, true);
    zvp_input_set_fn_long_enabled(&in, true);
    assert(in.fn_long_mode == ZVP_FN_LONG_PALETTE);
#elif ZVP_FEAT_LUT
    /* 精简版 / 关闭调色盘但启用 LUT 时：Fn 默认关闭长按（原厂零延迟透传），支持手动切换为长按呼出滤镜 */
    assert(!in.fn_long_enabled && in.fn_long_mode == ZVP_FN_LONG_OFF);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 1000u) == ZVP_ACT_NONE);
    assert(zvp_input_tick(&in, 1600u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 1700u) == ZVP_ACT_NONE);

    /* 调色盘档与旧 bool 开关在未启用调色盘时自动回落关闭 */
    zvp_input_set_fn_long_mode(&in, ZVP_FN_LONG_PALETTE);
    assert(!in.fn_long_enabled && in.fn_long_mode == ZVP_FN_LONG_OFF);
    zvp_input_set_fn_long_enabled(&in, true);
    assert(!in.fn_long_enabled && in.fn_long_mode == ZVP_FN_LONG_OFF);

    /* 手动在操控页开启「长按打开滤镜」后生效：短按回放原厂 Fn，长按 >=500ms 开关滤镜抽屉 */
    zvp_input_set_fn_long_mode(&in, ZVP_FN_LONG_LUT);
    assert(in.fn_long_enabled && in.fn_long_mode == ZVP_FN_LONG_LUT);
    zvp_input_set_edge_swipe_enabled(&in, false);

    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 2000u) == (ZVP_ACT_DEFER_FN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 2200u) == ZVP_ACT_REPLAY_FN);
    assert(!in.lut_drawer_open);

    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 3000u) == (ZVP_ACT_DEFER_FN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_tick(&in, 3500u) == (ZVP_ACT_TOGGLE_LUT_DRAWER | ZVP_ACT_CONSUME_SYS));
    assert(in.lut_drawer_open);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 3600u) == ZVP_ACT_CONSUME_SYS);

    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 4000u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_tick(&in, 4500u) == (ZVP_ACT_TOGGLE_LUT_DRAWER | ZVP_ACT_CONSUME_SYS));
    assert(!in.lut_drawer_open);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 4600u) == ZVP_ACT_CONSUME_SYS);

    /* 回放与原厂菜单避让 */
    in.playback_active = true;
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 5000u) == ZVP_ACT_NONE);
    assert(zvp_input_tick(&in, 5600u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 5700u) == ZVP_ACT_NONE);
    in.playback_active = false;
    zvp_input_set_edge_swipe_enabled(&in, true);
    zvp_input_set_fn_long_mode(&in, ZVP_FN_LONG_OFF);
#else
    /* 调色盘与滤镜均关闭时：Fn 物理键编译期 100% 透传原厂，绝不拦截或延迟 */
    assert(!in.fn_long_enabled && in.fn_long_mode == ZVP_FN_LONG_OFF);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 1000u) == ZVP_ACT_NONE);
    assert(zvp_input_tick(&in, 1600u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 1700u) == ZVP_ACT_NONE);
    zvp_input_set_fn_long_mode(&in, ZVP_FN_LONG_LUT);
    assert(!in.fn_long_enabled && in.fn_long_mode == ZVP_FN_LONG_OFF);
    zvp_input_set_fn_long_enabled(&in, true);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, true, 2000u) == ZVP_ACT_NONE);
    assert(zvp_input_tick(&in, 2600u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&in, ZVP_KEY_FN, false, 2700u) == ZVP_ACT_NONE);
#endif
}

static void test_full_reset_completeness(void)
{
    /* 1. 未曾抓取过原厂 Wi-Fi 备份时，zvp_recovery_restore_backup_vals 不得盲写覆盖未知地区 NVRAM */
    reset_mocks();
    zvp_wifi5g_platform_ops_t pops = {
        mock_find_base, mock_read_mem, mock_write_mem, mock_backup_read, mock_backup_write
    };
    g_mock_bk_nvram_go = 0x12u;
    g_mock_bk_nvram_sta = 0x34u;
    g_mock_bk_band_menu = 0x01u;
    g_mock_bk_ap_pair[0] = ZVP_WIFI_BAND_24G;
    g_mock_bk_ap_pair[1] = 11u;
    uint8_t dummy_pair[2] = { ZVP_WIFI_BAND_24G, 6u };
    assert(zvp_recovery_restore_backup_vals(&pops, false, 0x09u, 0x09u, 0x00u, dummy_pair) == 0);
    assert(g_mock_bk_nvram_go == 0x12u && g_mock_bk_nvram_sta == 0x34u);
    assert(g_mock_bk_band_menu == 0x01u && g_mock_bk_ap_pair[1] == 11u);

    /* 1b. zvp_recovery_restore_zoom_backup_vals 仅按 written_mask 还原受改写虚拟槽（C4/B），零写入 MOVIE 键 */
    const uint8_t orig_zoom[4] = { 0x1Bu, 0x19u, 0x22u, 0x77u };
    for (int i = 0; i < 4; ++i) {
        g_mock_bk_zoom_vals[i] = (uint8_t)(0x55u + (uint8_t)i);
    }
    g_mock_backup_write_count = 0;
    g_mock_bk_movie_key_write_count = 0;
    assert(zvp_recovery_restore_zoom_backup_vals(&pops, 0u, orig_zoom) == 0);
    assert(g_mock_backup_write_count == 0);
    assert(g_mock_bk_zoom_vals[0] == 0x55u && g_mock_bk_zoom_vals[3] == 0x58u);
    /* 仅 bit 0 (C4) 置位时，VSLOT_B 必须零触碰 */
    assert(zvp_recovery_restore_zoom_backup_vals(&pops, 0x1u, orig_zoom) == 0);
    assert(g_mock_backup_write_count == 2);
    assert(g_mock_bk_zoom_vals[0] == orig_zoom[0] && g_mock_bk_zoom_vals[1] == orig_zoom[1]);
    assert(g_mock_bk_zoom_vals[2] == 0x57u && g_mock_bk_zoom_vals[3] == 0x58u);
    /* 双槽均置位时同时还原 2 槽，且写失败正确返回 < 0 */
    assert(zvp_recovery_restore_zoom_backup_vals(&pops, 0x3u, orig_zoom) == 0);
    assert(memcmp(g_mock_bk_zoom_vals, orig_zoom, 4) == 0);
    assert(g_mock_bk_movie_key_write_count == 0);
    g_mock_bk_fail_id = ZVP_BKID_KEY_C4_STILL;
    assert(zvp_recovery_restore_zoom_backup_vals(&pops, 0x3u, orig_zoom) < 0);
    g_mock_bk_fail_id = ZVP_BKID_KEY_VSLOT_B_MOVIE;
    assert(zvp_recovery_restore_zoom_backup_vals(&pops, 0x3u, orig_zoom) < 0);
    g_mock_bk_fail_id = 0u;

#if ZVP_FEAT_LUT
    /* 2. zvp_lut_full_reset 彻底回退微调、pal_override、LIRO Hook/VTable/EC_Dir、SD导入包与闪存配置/包 */
    reset_mock_lut_hw_and_disk();
    g_mock_lut_sd_disk_len = build_test_sd_bundle(g_mock_lut_sd_disk);

    zvp_lut_platform_ops_t ops;
    init_default_lut_ops(&ops);

    zvp_lut_ctx_t ctx;
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(zvp_lut_select_slot(&ctx, 5u, true, true) == 0);
    assert(zvp_lut_hot_import_bytes(&ctx, g_mock_lut_sd_disk, g_mock_lut_sd_disk_len, 1, false) == 0);
    assert(!ctx.bundle_from_embedded && ctx.num_slots == 4u);
    assert(zvp_lut_begin_fine_tune(&ctx, 1u) == 0);
    assert(zvp_lut_adjust_param_step(&ctx, ZVP_LUT_PARAM_CONTRAST, 4) == 0);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_GRAIN, 4) == 0);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_SOFT, 2) == 0);
    assert(g_mock_lut_yap_grain == 4u && g_mock_lut_dcv_mode == 2u);
    assert(zvp_lut_commit_fine_tune(&ctx) == 0);

#if ZVP_FEAT_PALETTE
    zvp_palette_ctx_t pal;
    zvp_palette_init(&pal);
    zvp_palette_set_coords(&pal, ZVP_PALETTE_MODE_STYLE, 50, -30);
    zvp_lut_slot_packet_t bpkt, cpkt;
    assert(zvp_lut_get_base_slot_packet(&ctx, 1u, &bpkt));
    zvp_palette_compose_packet(&pal, &bpkt, &cpkt);
    assert(zvp_lut_apply_palette_override(&ctx, &cpkt, false) == 0);
    assert(ctx.pal_override_active);
#endif
    assert(g_mock_lut_cfg_disk_len > 0u && g_mock_lut_bundle_disk_len > 0u);

    assert(zvp_lut_full_reset(&ctx) == 0);
    assert(ctx.active_sel == 0u);
    assert(!ctx.hook_installed);
    assert(!ctx.pal_override_active);
    assert(ctx.bundle_from_embedded && ctx.active_embed_kind == 1u);
    assert(ctx.num_slots == 69u);
    assert(g_mock_color_shm.magic == 0u);
    for (uint32_t i = 0u; i < ZVP_COLOR_CAP_ACTIVE_SLOTS; i++) {
        uint32_t off_idx = (g_zvp_stock_cap_slot_vas[i] - ZVP_COLOR_VTABLE_A_VA) / 4u;
        assert(g_mock_cap_vt_raw[off_idx] == g_zvp_stock_cap_orig_fn[i]);
    }
    for (uint32_t i = 0u; i < ZVP_COLOR_LIVE_ACTIVE_SLOTS; i++) {
        uint32_t off_idx = (g_zvp_stock_live_slot_vas[i] - ZVP_COLOR_VTABLE_B_VA) / 4u;
        assert(g_mock_live_vt_raw[off_idx] == g_zvp_stock_live_slot_orig_fn[i]);
    }
    assert(memcmp(g_mock_ec_dir, g_zvp_stock_ec_dir_orig, sizeof(g_mock_ec_dir)) == 0);
    assert(g_mock_lut_cfg_disk_len == 0u);
    assert(g_mock_lut_bundle_disk_len == 0u);
    assert(ctx.adjust[1].contrast == ctx.default_adjust[1].contrast);
    assert(ctx.sharpness[0] == ZVP_LUT_SHARPNESS_NATIVE);
    assert(ctx.sharpness[1] == 0);
    assert(ctx.grain[1] == 0u && ctx.soft[1] == 0u);
    assert(g_mock_lut_yap_grain == 0u && g_mock_lut_dcv_mode == 0u);
#endif /* ZVP_FEAT_LUT */
}

#if ZVP_FEAT_LUT
static int8_t test_sext7(uint32_t b)
{
    uint32_t v = b & 0x7Fu;
    return (v & 0x40u) ? (int8_t)(v | 0xFFFFFF80u) : (int8_t)v;
}

static void test_lut_param_bounds_and_set_value(void)
{
    reset_mock_lut_hw_and_disk();

    zvp_lut_platform_ops_t ops;
    init_default_lut_ops(&ops);

    zvp_lut_ctx_t ctx;
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(zvp_lut_select_slot(&ctx, 1u, true, false) == 0);

    int cur = 0, lo = 0, hi = 0, zero = 0;
    bool bipolar = false;

    /* 1. 强度为单向 1..20 (10%..200%, 默认 10=100%) */
    assert(zvp_lut_get_param_bounds(&ctx, ZVP_LUT_PARAM_STRENGTH, &cur, &lo, &hi, &zero, &bipolar) == 0);
    assert(lo == 1 && hi == 20 && zero == 1 && !bipolar);
    assert(cur == 10);
    int writes_before = g_mock_lut_phys_writes;
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_STRENGTH, cur) == 0);
    assert(g_mock_lut_phys_writes == writes_before); /* 同值幂等不重复刷核 */
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_STRENGTH, 0) == 0);
    assert(ctx.adjust[1].strength10 == 1u);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_STRENGTH, 20) == 0);
    assert(ctx.adjust[1].strength10 == 20u);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_STRENGTH, 99) == 0);
    assert(ctx.adjust[1].strength10 == 20u);

    /* 验证 strength10=20 (200%) 的位打包往返与硬件外推无溢出 */
    {
        zvp_lut_adjust_t a20 = { 0, 0, 0, 0, 0, 20u };
        assert(zvp_lut_adjust_valid(a20));
        zvp_lut_adjust_t rt_a = zvp_lut_unpack_adjust(zvp_lut_pack_adjust(a20));
        assert(rt_a.strength10 == 20u);

        zvp_lut_slot_packet_t base_pkt, ext_pkt;
        zvp_lut_fill_stock_packet(&base_pkt);
        base_pkt.photo_matrix[0] = 1224; /* 相对于单位矩阵 1024 偏移 +200 */
        base_pkt.live_matrix[0]  = 1124; /* +100 */
        base_pkt.photo_coef[4]   = 150;  /* 相对于 6500K 基准偏移 */
        base_pkt.grid1620[0]     = (((uint32_t)10 & 0x7Fu) << 16) | (((uint32_t)20 & 0x7Fu) << 8) | 50u;
        base_pkt.ec_sub0_y96[48] = g_zvp_stock_ec_gamma_sub0[48] + 1000u;
        zvp_lut_apply_adjust_to_packet(&base_pkt, a20, &ext_pkt);
        assert(ext_pkt.photo_matrix[0] == 1424); /* 1024 + 200*2 */
        assert(ext_pkt.live_matrix[0]  == 1224); /* 1024 + 100*2 */
        int8_t s20_dy  = test_sext7(ext_pkt.grid1620[0] >> 16);
        int8_t s20_dcb = test_sext7(ext_pkt.grid1620[0] >> 8);
        int8_t s20_dcr = test_sext7(ext_pkt.grid1620[0]);
        assert(s20_dy > 10 && s20_dy <= 20);
        assert(s20_dcb > 20 && s20_dcr > 50 && s20_dcr <= 63);
        double s20_ratio = (double)s20_dcr / (double)s20_dcb;
        double s20_diff = (s20_ratio > 2.5) ? (s20_ratio - 2.5) : (2.5 - s20_ratio);
        assert(s20_diff < 0.08); /* 63*tanh 矢量软膝保色相角 (2.50) */
    }

    /* 2. 对比/饱和度等为双向 -9..+9 (zero=0) */
    assert(zvp_lut_get_param_bounds(&ctx, ZVP_LUT_PARAM_CONTRAST, &cur, &lo, &hi, &zero, &bipolar) == 0);
    assert(lo == -9 && hi == 9 && zero == 0 && bipolar);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_CONTRAST, -12) == 0);
    assert(ctx.adjust[1].contrast == -9);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_SATURATION, 7) == 0);
    assert(ctx.adjust[1].saturation == 7);

    /* 3. 褪色为单向 0..9 */
    assert(zvp_lut_get_param_bounds(&ctx, ZVP_LUT_PARAM_FADE, &cur, &lo, &hi, &zero, &bipolar) == 0);
    assert(lo == 0 && hi == 9 && zero == 0 && !bipolar);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_FADE, 5) == 0);
    assert(ctx.adjust[1].fade == 5u);

    /* 4. 锐度收口为 -5..+5 (默认 0, 越界直接钳位至 [-5, +5]) */
    assert(zvp_lut_reset_current_adjust(&ctx, false) == 0);
    assert(zvp_lut_get_param_bounds(&ctx, ZVP_LUT_PARAM_SHARPNESS, &cur, &lo, &hi, &zero, &bipolar) == 0);
    assert(lo == ZVP_LUT_SHARPNESS_MIN && hi == ZVP_LUT_SHARPNESS_MAX && zero == 0 && bipolar);
    assert(cur == 0);
    assert(!zvp_lut_slot_is_modified(&ctx, 1u));
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_SHARPNESS, 3) == 0);
    assert(ctx.sharpness[1] == 3);
    assert(zvp_lut_slot_is_modified(&ctx, 1u));
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_SHARPNESS, -99) == 0);
    assert(ctx.sharpness[1] == ZVP_LUT_SHARPNESS_MIN);
    assert(zvp_lut_reset_current_adjust(&ctx, false) == 0);
    assert(ctx.sharpness[1] == 0);
    assert(!zvp_lut_slot_is_modified(&ctx, 1u));

    /* 5. 颗粒 0..5 与 黑柔 0..2 */
    assert(zvp_lut_get_param_bounds(&ctx, ZVP_LUT_PARAM_GRAIN, &cur, &lo, &hi, &zero, &bipolar) == 0);
    assert(cur == 0 && lo == 0 && hi == 5 && zero == 0 && !bipolar);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_GRAIN, 9) == 0);
    assert(ctx.grain[1] == 5u && g_mock_lut_yap_grain == 5u);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_GRAIN, -3) == 0);
    assert(ctx.grain[1] == 0u && g_mock_lut_yap_grain == 0u);

    assert(zvp_lut_get_param_bounds(&ctx, ZVP_LUT_PARAM_SOFT, &cur, &lo, &hi, &zero, &bipolar) == 0);
    assert(cur == 0 && lo == 0 && hi == 2 && zero == 0 && !bipolar);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_SOFT, 5) == 0);
    assert(ctx.soft[1] == 2u && g_mock_lut_dcv_mode == 2u);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_SOFT, 1) == 0);
    assert(ctx.soft[1] == 1u && g_mock_lut_dcv_mode == 1u);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_SOFT, 0) == 0);
    assert(ctx.soft[1] == 0u && g_mock_lut_dcv_mode == 0u);
}

static void test_lut_grain_soft_and_v2_migration(void)
{
    /* A. v2 磁盘配置无缝迁移至 v3 */
    reset_mock_lut_hw_and_disk();
    zvp_lut_platform_ops_t ops;
    init_default_lut_ops(&ops);

    zvp_lut_ctx_t ctx;
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);

    zvp_lut_cfg_disk_v2_t v2;
    memset(&v2, 0, sizeof(v2));
    v2.magic = ZVP_LUT_CFG_MAGIC;
    v2.version = 2u;
    memcpy(v2.selected_id, ctx.look_ids[21], ZVP_LUT_ID_BYTES);
    memcpy(v2.looks[0].id, ctx.look_ids[21], ZVP_LUT_ID_BYTES);
    v2.looks[0].adjust = ctx.default_adjust[21];
    v2.looks[0].adjust.contrast = 3;
    v2.sharpness[0] = -2;
    v2.crc32 = zvp_lut_crc32(&v2, sizeof(v2) - sizeof(v2.crc32));
    memcpy(g_mock_lut_cfg_disk, &v2, sizeof(v2));
    g_mock_lut_cfg_disk_len = sizeof(v2);

    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(ctx.active_sel == 21u);
    assert(ctx.adjust[21].contrast == 3);
    assert(ctx.sharpness[21] == -2);
    assert(ctx.grain[21] == 0u && ctx.soft[21] == 0u);

    /* B. 修改 颗粒/黑柔 -> 持久化 v3 -> 切到 sel=0 应强制恢复硬件 -> 切回恢复 */
    assert(zvp_lut_begin_fine_tune(&ctx, 21u) == 0);
    assert(zvp_lut_adjust_param_step(&ctx, ZVP_LUT_PARAM_GRAIN, 4) == 0);
    assert(zvp_lut_adjust_param_step(&ctx, ZVP_LUT_PARAM_SOFT, 2) == 0);
    assert(g_mock_lut_yap_grain == 4u && g_mock_lut_dcv_mode == 2u);
    assert(zvp_lut_slot_is_modified(&ctx, 21u));
    assert(zvp_lut_commit_fine_tune(&ctx) == 0);
    assert(g_mock_lut_cfg_disk_len == sizeof(zvp_lut_cfg_disk_t));

    assert(zvp_lut_select_slot(&ctx, 0u, false, false) == 0);
    assert(g_mock_lut_yap_grain == 0u && g_mock_lut_dcv_mode == 0u);
    assert(zvp_lut_select_slot(&ctx, 21u, false, false) == 0);
    assert(g_mock_lut_yap_grain == 4u && g_mock_lut_dcv_mode == 2u);

    /* C. 微调取消应精确回滚颗粒与黑柔及底层硬件状态 */
    assert(zvp_lut_begin_fine_tune(&ctx, 21u) == 0);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_GRAIN, 1) == 0);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_SOFT, 0) == 0);
    assert(g_mock_lut_yap_grain == 1u && g_mock_lut_dcv_mode == 0u);
    assert(zvp_lut_cancel_fine_tune(&ctx) == 0);
    assert(ctx.grain[21] == 4u && ctx.soft[21] == 2u);
    assert(g_mock_lut_yap_grain == 4u && g_mock_lut_dcv_mode == 2u);

    /* D. 重置开关与停机复位同样清 0 */
    assert(zvp_lut_shutdown_reset(&ctx) == 0);
    assert(g_mock_lut_yap_grain == 0u && g_mock_lut_dcv_mode == 0u);
}

static void test_lut_dyn_chroma_compensation(void)
{
    assert(sizeof(zvp_color_bank_t) == 2640u);
    assert(sizeof(zvp_color_shm_t) <= ZVP_COLOR_SHM_SIZE);

    /* 1. 原厂 ST 6500K 标定零漂移验证 */
    zvp_lut_slot_packet_t stock_pkt;
    zvp_lut_fill_stock_packet(&stock_pkt);
    assert((stock_pkt.flags & ZVP_COLOR_FLAG_DYN_CHROMA) != 0u);

    const int16_t corr_6500k[8] = { -32, -32, -32, -32, 128, 128, 128, 128 };
    const uint16_t w_6500k[5] = { 337u, 0u, 0u, 256u, 0u };
    int16_t out_coef[8] = { 0 };
    assert(zvp_lut_eval_dyn_coef8(&stock_pkt, true, corr_6500k, w_6500k, out_coef) == 1u);
    for (uint32_t i = 0u; i < 8u; i++) {
        assert(out_coef[i] == stock_pkt.photo_coef[i]);
    }

    /* 2. 非零 blend 线性插值公式精度验证（与 av-cam 0x63B0083D ASR#8 对齐） */
    const int16_t corr_shift[8] = { -10, -20, -30, -40, 110, 120, 130, 140 };
    const uint16_t w_blend[5] = { 200u, 0u, 100u, 156u, 128u };
    assert(zvp_lut_eval_dyn_coef8(&stock_pkt, false, corr_shift, w_blend, out_coef) == 1u);
    assert(out_coef[0] == -2);
    assert(out_coef[4] == 80);

    /* 3. 权重越界安全回退 + 输出上下限钳位 */
    const uint16_t bad_r1[5] = { 1025u, 0u, 0u, 256u, 0u };
    const uint16_t bad_blend[5] = { 200u, 0u, 0u, 256u, 257u };
    const uint16_t bad_wsum[5] = { 200u, 0u, 128u, 129u, 0u };
    assert(zvp_lut_eval_dyn_coef8(&stock_pkt, true, corr_shift, bad_r1, out_coef) == 0u);
    assert(memcmp(out_coef, stock_pkt.photo_coef, sizeof(out_coef)) == 0);
    assert(zvp_lut_eval_dyn_coef8(&stock_pkt, true, corr_shift, bad_blend, out_coef) == 0u);
    assert(zvp_lut_eval_dyn_coef8(&stock_pkt, true, corr_shift, bad_wsum, out_coef) == 0u);

    zvp_lut_slot_packet_t clamp_pkt = stock_pkt;
    memset(clamp_pkt.dyn_d1, 0, sizeof(clamp_pkt.dyn_d1));
    memset(clamp_pkt.dyn_d2, 0, sizeof(clamp_pkt.dyn_d2));
    memset(clamp_pkt.dyn_ref_offset, 0, sizeof(clamp_pkt.dyn_ref_offset));
    clamp_pkt.photo_coef[0] = 250;
    clamp_pkt.photo_coef[3] = -250;
    clamp_pkt.photo_coef[4] = 250;
    clamp_pkt.photo_coef[5] = 10;
    const int16_t corr_clamp[8] = { 50, 0, 0, -50, 50, -50, 0, 0 };
    const uint16_t w_zero[5] = { 0u, 0u, 0u, 0u, 0u };
    assert(zvp_lut_eval_dyn_coef8(&clamp_pkt, true, corr_clamp, w_zero, out_coef) == 1u);
    assert(out_coef[0] == 255);
    assert(out_coef[3] == -256);
    assert(out_coef[4] == 255);
    assert(out_coef[5] == 0);

    /* 4. 黑白/单色门控验证（ID + 灰阶矩阵）与真实 SHM 槽位写入验证 */
    static const int16_t gray_mat[9] = { 306, 601, 117, 306, 601, 117, 306, 601, 117 };
    static const int16_t color_mat[9] = { 1024, 0, 0, 0, 1024, 0, 0, 0, 1024 };
    assert(zvp_lut_look_is_monochrome("zve10m2-bw", color_mat));
    assert(zvp_lut_look_is_monochrome("zve10m2-se", color_mat));
    assert(zvp_lut_look_is_monochrome("ricoh-gr-mono", color_mat));
    assert(zvp_lut_look_is_monochrome("ricoh-gr-se", color_mat));
    assert(zvp_lut_look_is_monochrome("unknown-look", gray_mat));
    assert(!zvp_lut_look_is_monochrome("fuji-preset-nn", color_mat));
    assert(!zvp_lut_look_is_monochrome("sony-base-look", color_mat));

    reset_mock_lut_hw_and_disk();
    zvp_lut_platform_ops_t ops;
    init_default_lut_ops(&ops);
    zvp_lut_ctx_t ctx;
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);

    uint32_t color_sel = 0u;
    uint32_t mono_sel = 0u;
    for (uint32_t s = 1u; s < ctx.num_slots; s++) {
        zvp_lut_slot_packet_t pkt;
        assert(zvp_lut_get_base_slot_packet(&ctx, s, &pkt));
        if (zvp_lut_look_is_monochrome(ctx.look_ids[s], pkt.photo_matrix)) {
            assert((pkt.flags & ZVP_COLOR_FLAG_DYN_CHROMA) == 0u);
            assert(memcmp(pkt.live_matrix, pkt.photo_matrix, sizeof(pkt.live_matrix)) == 0);
            assert(memcmp(pkt.live_coef, pkt.photo_coef, sizeof(pkt.live_coef)) == 0);
            if (mono_sel == 0u) mono_sel = s;
        } else {
            assert((pkt.flags & ZVP_COLOR_FLAG_DYN_CHROMA) != 0u);
            if (color_sel == 0u) color_sel = s;
        }
    }
    assert(color_sel != 0u && mono_sel != 0u);

    zvp_color_shm_t shm;
    zvp_lut_slot_packet_t pkt_c;
    assert(zvp_lut_get_base_slot_packet(&ctx, color_sel, &pkt_c));
    assert(zvp_lut_select_slot(&ctx, color_sel, false, false) == 0);
    assert(ops.phys_read(ZVP_COLOR_SHM_PA, &shm, sizeof(shm)) == 0);
    const zvp_color_bank_t *bank = &shm.banks[shm.active_bank & 1u];
    assert((bank->flags & ZVP_COLOR_FLAG_DYN_CHROMA) != 0u);
    assert(bank->dyn_sat_mul_q10 == 1024u);
    assert(bank->dyn_d1[0] == pkt_c.dyn_d1[0] &&
           bank->dyn_d2[0] == pkt_c.dyn_d2[0] &&
           bank->dyn_ref_offset[0] == pkt_c.dyn_ref_offset[0]);
    assert(zvp_lut_eval_dyn_coef8(&pkt_c, true, corr_6500k, w_6500k, out_coef) == 1u);
    for (uint32_t i = 0u; i < 8u; i++) {
        int32_t diff = (int32_t)out_coef[i] - (int32_t)pkt_c.photo_coef[i];
        if (diff < 0) diff = -diff;
        assert(diff <= 1);
    }

    assert(zvp_lut_select_slot(&ctx, mono_sel, false, false) == 0);
    assert(ops.phys_read(ZVP_COLOR_SHM_PA, &shm, sizeof(shm)) == 0);
    bank = &shm.banks[shm.active_bank & 1u];
    assert((bank->flags & ZVP_COLOR_FLAG_DYN_CHROMA) == 0u);
    assert(memcmp(bank->live_mat3x3, bank->photo_mat3x3, sizeof(bank->live_mat3x3)) == 0);
    assert(memcmp(bank->live_coef8, bank->photo_coef8, sizeof(bank->live_coef8)) == 0);
}
#endif /* ZVP_FEAT_LUT */

#if ZVP_FEAT_ZOOM_LEVER
static void test_zoom_lever_remap(void)
{
    zvp_input_state_t st;
    zvp_input_init(&st, 0u);
    assert(st.zoom_w_func == ZVP_ZOOM_FUNC_STOCK);
    assert(st.zoom_t_func == ZVP_ZOOM_FUNC_STOCK);
    assert(zvp_input_is_zoom_keycode(ZVP_KEY_ZOOM_W));
    assert(zvp_input_is_zoom_keycode(ZVP_KEY_ZOOM_W_AUX));
    assert(zvp_input_is_zoom_keycode(ZVP_KEY_ZOOM_T));
    assert(zvp_input_is_zoom_keycode(ZVP_KEY_ZOOM_T_AUX));
    assert(!zvp_input_is_zoom_keycode(ZVP_KEY_ISO));

    /* 验证全部 33 个配置项的标签与目标键码表有效性（虚拟模式拨盘、姿势引导、手动 AWB 锁定、伪色、MF 拨杆对焦、A-B 拉焦与文件共享不占原厂键槽） */
    assert(ZVP_ZOOM_FUNC_COUNT == 33);
    for (uint32_t f = 0u; f < ZVP_ZOOM_FUNC_COUNT; f++) {
        const char *zh = zvp_zoom_func_label((zvp_zoom_func_t)f, ZVP_LABEL_ZH);
        const char *en = zvp_zoom_func_label((zvp_zoom_func_t)f, ZVP_LABEL_EN);
        assert(zh && zh[0] != '\0');
        assert(en && en[0] != '\0');
        zvp_input_set_zoom_map(&st, (zvp_zoom_func_t)f, ZVP_ZOOM_FUNC_STOCK);
        uint32_t kc = zvp_zoom_func_target_keycode(&st, true);
        if (!zvp_zoom_func_selectable((zvp_zoom_func_t)f) ||
            f == ZVP_ZOOM_FUNC_STOCK || f == ZVP_ZOOM_FUNC_DISABLE ||
            f == ZVP_ZOOM_FUNC_SAFETY_SHUTTER || f == ZVP_ZOOM_FUNC_LUT_DRAWER ||
            f == ZVP_ZOOM_FUNC_MODE_DIAL || f == ZVP_ZOOM_FUNC_POSE_GUIDE ||
            f == ZVP_ZOOM_FUNC_AWB_LOCK || f == ZVP_ZOOM_FUNC_FALSE_COLOR ||
            f == ZVP_ZOOM_FUNC_FOCUS_FAR || f == ZVP_ZOOM_FUNC_FOCUS_NEAR ||
            f == ZVP_ZOOM_FUNC_RACK_AB || f == ZVP_ZOOM_FUNC_FILE_SHARE) {
            assert(kc == 0u);
        } else {
            assert((kc & 0xFFFF0000u) == 0x15010000u);
        }
    }

#if ZVP_FEAT_ZOOM_LEVER && ZVP_FEAT_COLOR_CAL
    /* False Color on T: one count per press, repeats and release swallowed, W untouched, stock zoom in playback */
    zvp_input_state_t fst;
    zvp_input_init(&fst, ZVP_KEY_C1_DEFAULT);
    zvp_input_set_zoom_map(&fst, ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_FALSE_COLOR);
    assert(zvp_input_process_key(&fst, ZVP_KEY_ZOOM_T, true, 1000u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&fst, ZVP_KEY_ZOOM_T, true, 1020u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&fst, ZVP_KEY_ZOOM_T_AUX, true, 1021u) == ZVP_ACT_CONSUME_SYS);
    assert(fst.false_color_toggle_seq == 1u);
    assert(zvp_input_process_key(&fst, ZVP_KEY_ZOOM_T, false, 1050u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&fst, ZVP_KEY_ZOOM_T, true, 1200u) == ZVP_ACT_CONSUME_SYS);
    assert(fst.false_color_toggle_seq == 2u && fst.awb_lock_toggle_seq == 0u);
    (void)zvp_input_process_key(&fst, ZVP_KEY_ZOOM_T, false, 1250u);
    fst.playback_active = true;
    assert(zvp_input_process_key(&fst, ZVP_KEY_ZOOM_T, true, 1300u) == ZVP_ACT_NONE);
    assert(fst.false_color_toggle_seq == 2u);
#endif

#if ZVP_FEAT_ZOOM_LEVER
    /* MF Focus Far / Near on Zoom Lever: zero virtual slot, sequence + hold state, clears on release/menu */
    assert(zvp_zoom_func_selectable(ZVP_ZOOM_FUNC_FOCUS_FAR));
    assert(zvp_zoom_func_selectable(ZVP_ZOOM_FUNC_FOCUS_NEAR));
    assert(zvp_zoom_is_focus_func(ZVP_ZOOM_FUNC_FOCUS_FAR));
    assert(zvp_zoom_is_focus_func(ZVP_ZOOM_FUNC_FOCUS_NEAR));
    assert(!zvp_zoom_is_focus_func(ZVP_ZOOM_FUNC_STOCK));
    zvp_zoom_slot_plan_t fplan;
    zvp_zoom_build_slot_plan(ZVP_ZOOM_FUNC_FOCUS_FAR, ZVP_ZOOM_FUNC_FOCUS_NEAR, &fplan);
    assert(fplan.vslot_used == 0u && fplan.w_keycode == 0u && fplan.t_keycode == 0u);

    zvp_input_state_t fist;
    zvp_input_init(&fist, ZVP_KEY_C1_DEFAULT);
    assert(fist.zoom_focus_speed == 1u);
    assert(zvp_zoom_focus_drive_speed_for_preset(0u) == 0);
    assert(zvp_zoom_focus_drive_speed_for_preset(1u) == 2);
    assert(zvp_zoom_focus_drive_speed_for_preset(2u) == 3);
    assert(zvp_zoom_focus_drive_speed_for_preset(3u) == 3);
    assert(zvp_zoom_focus_drive_speed_for_preset(4u) == 3);
    assert(zvp_zoom_focus_step_gap_ms(0u) == 100u);
    assert(zvp_zoom_focus_step_gap_ms(1u) == 75u);
    assert(zvp_zoom_focus_step_gap_ms(2u) == 50u);
    assert(zvp_zoom_focus_step_gap_ms(3u) == 25u);
    assert(zvp_zoom_focus_step_gap_ms(4u) == 10u);
    zvp_input_set_zoom_focus_speed(&fist, 99u);
    assert(fist.zoom_focus_speed == 1u);
    zvp_input_set_zoom_focus_speed(&fist, 4u);
    assert(fist.zoom_focus_speed == 4u);

    zvp_input_set_zoom_map(&fist, ZVP_ZOOM_FUNC_FOCUS_FAR, ZVP_ZOOM_FUNC_FOCUS_NEAR);
    assert(zvp_input_process_key(&fist, ZVP_KEY_ZOOM_W, true, 15000u) == ZVP_ACT_CONSUME_SYS);
    assert(fist.zoom_focus_far_req_seq == 1u && fist.zoom_focus_far_held == 1u && fist.zoom_focus_near_held == 0u);
    assert(zvp_input_process_key(&fist, ZVP_KEY_ZOOM_W_AUX, true, 15003u) == ZVP_ACT_CONSUME_SYS);
    assert(fist.zoom_focus_far_req_seq == 1u);
    assert(zvp_input_process_key(&fist, ZVP_KEY_ZOOM_W, false, 15300u) == ZVP_ACT_CONSUME_SYS);
    assert(fist.zoom_focus_far_held == 0u);

    assert(zvp_input_process_key(&fist, ZVP_KEY_ZOOM_T, true, 16000u) == ZVP_ACT_CONSUME_SYS);
    assert(fist.zoom_focus_near_req_seq == 1u && fist.zoom_focus_near_held == 1u);
    fist.menu_visible = true;
    assert(zvp_input_process_key(&fist, ZVP_KEY_ZOOM_T, false, 16100u) == ZVP_ACT_CONSUME_SYS);
    assert(fist.zoom_focus_near_held == 0u);
    fist.menu_visible = false;
#endif

    /* 虚拟槽分配：只使用活跃 getFuncEvent 表里存活的 3 个槽（C4 / B / C），
     * 绝不再分配失效的 AEL(0x15010120) / C2(0x15010320) / C3(0x15010350) */
    zvp_zoom_slot_plan_t plan;
    zvp_zoom_build_slot_plan(ZVP_ZOOM_FUNC_ZEBRA, ZVP_ZOOM_FUNC_WB, &plan);
    assert(plan.vslot_used == 0x3u);
    assert(plan.w_keycode == ZVP_KEY_CUSTOM4);
    assert(plan.vslot_still_fid[0] == 0xA8u && plan.vslot_movie_fid[0] == 0xA8u);
    assert(plan.t_keycode == ZVP_KEY_VSLOT_B);
    assert(plan.vslot_still_fid[1] == 0x0Bu && plan.vslot_movie_fid[1] == 0x0Bu);

    zvp_zoom_build_slot_plan(ZVP_ZOOM_FUNC_EXP_FOCUS, ZVP_ZOOM_FUNC_PEAKING, &plan);
    assert(plan.vslot_used == 0x3u);
    assert(plan.w_keycode == ZVP_KEY_CUSTOM4 && plan.vslot_still_fid[0] == 0x1Du);
    assert(plan.t_keycode == ZVP_KEY_VSLOT_B && plan.vslot_still_fid[1] == 0xA9u);

    /* 两端同一功能 → 共享一个槽，键码相同 */
    zvp_zoom_build_slot_plan(ZVP_ZOOM_FUNC_WB, ZVP_ZOOM_FUNC_WB, &plan);
    assert(plan.vslot_used == 0x1u);
    assert(plan.w_keycode == ZVP_KEY_CUSTOM4 && plan.t_keycode == ZVP_KEY_CUSTOM4);
    assert(plan.vslot_still_fid[0] == 0x0Bu && plan.vslot_movie_fid[0] == 0x0Bu);

    /* 一端虚拟一端原厂 → 只占一个槽，原厂端键码为 0 */
    zvp_zoom_build_slot_plan(ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_AEL, &plan);
    assert(plan.vslot_used == 0x1u && plan.w_keycode == 0u && plan.t_keycode == ZVP_KEY_CUSTOM4);
    assert(plan.vslot_still_fid[0] == 0x13u && plan.vslot_movie_fid[0] == 0x13u);

    /* 两端都要不同虚拟功能：分别落到槽 0 / 槽 1，键码互不相同 */
    zvp_zoom_build_slot_plan(ZVP_ZOOM_FUNC_AEL, ZVP_ZOOM_FUNC_AF_MF, &plan);
    assert(plan.vslot_used == 0x3u);
    assert(plan.w_keycode == ZVP_KEY_CUSTOM4 && plan.t_keycode == ZVP_KEY_VSLOT_B);
    assert(plan.vslot_still_fid[0] == 0x13u && plan.vslot_still_fid[1] == 0x18u);
    assert(plan.vslot_movie_fid[0] == 0x13u && plan.vslot_movie_fid[1] == 0x18u);
    assert(plan.w_keycode != plan.t_keycode);

    /* 失效槽位在任何组合下都不得出现 */
    {
        static const uint32_t k_dead[] = { ZVP_KEY_AEL, ZVP_KEY_CUSTOM2, ZVP_KEY_CUSTOM3 };
        for (uint32_t w = 0u; w < ZVP_ZOOM_FUNC_COUNT; ++w) {
            for (uint32_t t = 0u; t < ZVP_ZOOM_FUNC_COUNT; ++t) {
                zvp_zoom_build_slot_plan((zvp_zoom_func_t)w, (zvp_zoom_func_t)t, &plan);
                for (uint32_t k = 0u; k < 3u; ++k) {
                    assert(plan.w_keycode != k_dead[k]);
                    assert(plan.t_keycode != k_dead[k]);
                }
                if (plan.w_keycode) {
                    assert(plan.w_keycode == ZVP_KEY_CUSTOM4 ||
                           plan.w_keycode == ZVP_KEY_VSLOT_B);
                }
                if (plan.t_keycode) {
                    assert(plan.t_keycode == ZVP_KEY_CUSTOM4 ||
                           plan.t_keycode == ZVP_KEY_VSLOT_B);
                }
                assert(plan.w_keycode != 0x150104C0u && plan.t_keycode != 0x150104C0u);
                assert((plan.vslot_used & ~0x3u) == 0u);
            }
        }
    }

    /* 已删除枚举（虚拟C2=8 / 虚拟C3=9）归一为原厂默认，且不可再选 */
    assert(ZVP_ZOOM_FUNC_REMOVED_C2 == 8 && ZVP_ZOOM_FUNC_REMOVED_C3 == 9);
    assert(zvp_zoom_migrate_removed_func(ZVP_ZOOM_FUNC_REMOVED_C2) == ZVP_ZOOM_FUNC_STOCK);
    assert(zvp_zoom_migrate_removed_func(ZVP_ZOOM_FUNC_REMOVED_C3) == ZVP_ZOOM_FUNC_STOCK);
    assert(zvp_zoom_migrate_removed_func(ZVP_ZOOM_FUNC_EXP_FOCUS) == ZVP_ZOOM_FUNC_EXP_FOCUS);
    assert(zvp_zoom_migrate_removed_func((zvp_zoom_func_t)99) == ZVP_ZOOM_FUNC_STOCK);
    assert(!zvp_zoom_func_selectable(ZVP_ZOOM_FUNC_REMOVED_C2));
    assert(!zvp_zoom_func_selectable(ZVP_ZOOM_FUNC_REMOVED_C3));
    assert(!zvp_zoom_func_selectable((zvp_zoom_func_t)99));
    assert(zvp_zoom_func_selectable(ZVP_ZOOM_FUNC_EXP_FOCUS));
    assert(zvp_zoom_func_selectable(ZVP_ZOOM_FUNC_LUT_DRAWER));
    /* 旧配置里的 8/9 经 set_zoom_map 归一后不会再落到失效槽 */
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_REMOVED_C2, ZVP_ZOOM_FUNC_REMOVED_C3);
    assert(st.zoom_w_func == ZVP_ZOOM_FUNC_STOCK);
    assert(st.zoom_t_func == ZVP_ZOOM_FUNC_STOCK);
    assert(zvp_zoom_func_target_keycode(&st, true) == 0u);
    assert(zvp_zoom_func_target_keycode(&st, false) == 0u);

    /* 槽位与备份 ID 的对应关系（仅 C4 与按需 Focus Hold 各自的 still+movie，严禁出现 MOVIE 键） */
    assert(ZVP_BKID_KEY_C4_STILL == 0x01070C15u && ZVP_BKID_KEY_C4_MOVIE == 0x010719A7u);
    assert(ZVP_BKID_KEY_VSLOT_B_STILL == 0x01071741u && ZVP_BKID_KEY_VSLOT_B_MOVIE == 0x0107199Au);
    assert(ZVP_ZOOM_VSLOT_COUNT == 2);

    assert(ZVP_CUST_FID_NOT_SET == 0x00u);

    /* 原厂自定义键高频功能 FuncID（viewUnified2.so 0x6fa68c / 0x6ff8f0 + 0xd55e0c 实证） */
    assert(ZVP_CUST_FID_ISO == 0x08u);
    assert(ZVP_CUST_FID_EXP_COMP == 0x01u);
    assert(ZVP_CUST_FID_METERING == 0x09u);
    assert(ZVP_CUST_FID_DRIVE_MODE == 0x02u);
    assert(ZVP_CUST_FID_CREATIVE_STYLE == 0x0Du);
    assert(ZVP_CUST_FID_PICTURE_PROFILE == 0x61u);
    assert(ZVP_CUST_FID_FOCUS_MODE == 0x04u);
    assert(ZVP_CUST_FID_FOCUS_AREA == 0x05u);
    assert(ZVP_CUST_FID_FACE_DETECT == 0x07u);
    assert(ZVP_CUST_FID_SOFT_SKIN == 0x21u);
    assert(ZVP_CUST_FID_PORTRAIT_FRAME == 0x26u);
    assert(ZVP_CUST_FID_LOCK_ON_AF == 0x16u);
    assert(ZVP_CUST_FID_AEL_HOLD == 0x12u);
    assert(ZVP_CUST_FID_AFMF_HOLD == 0x17u);

    /* 新增枚举均追加在 12 之后，旧值不变 */
    assert(ZVP_ZOOM_FUNC_ISO == 13 && ZVP_ZOOM_FUNC_EXP_COMP == 14);
    assert(ZVP_ZOOM_FUNC_METERING == 15 && ZVP_ZOOM_FUNC_DRIVE_MODE == 16);
    assert(ZVP_ZOOM_FUNC_CREATIVE_STYLE == 17 && ZVP_ZOOM_FUNC_PICTURE_PROFILE == 18);
    assert(ZVP_ZOOM_FUNC_FOCUS_MODE == 19 && ZVP_ZOOM_FUNC_FOCUS_AREA == 20);
    assert(ZVP_ZOOM_FUNC_FACE_DETECT == 21 && ZVP_ZOOM_FUNC_SOFT_SKIN == 22);
    assert(ZVP_ZOOM_FUNC_PORTRAIT_FRAME == 23 && ZVP_ZOOM_FUNC_LOCK_ON_AF == 24);
    assert(ZVP_ZOOM_FUNC_MODE_DIAL == 25); /* 本地枚举接续在 24 之后，勿与上游同值复用 */

    /* 每个新增功能都必须可选，且单独分配时写入对应 FuncID 到存活槽 */
    {
        static const struct { zvp_zoom_func_t f; uint8_t fid; } k_new[] = {
            { ZVP_ZOOM_FUNC_ISO,             0x08u },
            { ZVP_ZOOM_FUNC_EXP_COMP,        0x01u },
            { ZVP_ZOOM_FUNC_METERING,        0x09u },
            { ZVP_ZOOM_FUNC_DRIVE_MODE,      0x02u },
            { ZVP_ZOOM_FUNC_CREATIVE_STYLE,  0x0Du },
            { ZVP_ZOOM_FUNC_PICTURE_PROFILE, 0x61u },
            { ZVP_ZOOM_FUNC_FOCUS_MODE,      0x04u },
            { ZVP_ZOOM_FUNC_FOCUS_AREA,      0x05u },
            { ZVP_ZOOM_FUNC_FACE_DETECT,     0x07u },
            { ZVP_ZOOM_FUNC_SOFT_SKIN,       0x21u },
            { ZVP_ZOOM_FUNC_PORTRAIT_FRAME,  0x26u },
            { ZVP_ZOOM_FUNC_LOCK_ON_AF,      0x16u },
        };
        for (uint32_t k = 0u; k < (uint32_t)(sizeof(k_new) / sizeof(k_new[0])); ++k) {
            assert(zvp_zoom_func_selectable(k_new[k].f));
            zvp_zoom_build_slot_plan(k_new[k].f, ZVP_ZOOM_FUNC_STOCK, &plan);
            assert(plan.vslot_used == 0x1u);
            assert(plan.w_keycode == ZVP_KEY_CUSTOM4 && plan.t_keycode == 0u);
            assert(plan.vslot_still_fid[0] == k_new[k].fid);
            assert(plan.vslot_movie_fid[0] == k_new[k].fid);
        }
        /* 两个不同新功能：各占一个存活槽，互不串扰 */
        zvp_zoom_build_slot_plan(ZVP_ZOOM_FUNC_ISO, ZVP_ZOOM_FUNC_FOCUS_AREA, &plan);
        assert(plan.vslot_used == 0x3u);
        assert(plan.w_keycode == ZVP_KEY_CUSTOM4 && plan.t_keycode == ZVP_KEY_VSLOT_B);
        assert(plan.vslot_still_fid[0] == 0x08u && plan.vslot_still_fid[1] == 0x05u);
        /* 新功能与旧功能混用 */
        zvp_zoom_build_slot_plan(ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_ISO, &plan);
        assert(plan.vslot_used == 0x1u && plan.w_keycode == 0u && plan.t_keycode == ZVP_KEY_CUSTOM4);
        assert(plan.vslot_movie_fid[0] == 0x08u);
    }
    assert(zvp_zoom_migrate_v5_func(2u) == ZVP_ZOOM_FUNC_STOCK);   /* 原 V5 ISO 已删除 */
    assert(zvp_zoom_migrate_v5_func(6u) == ZVP_ZOOM_FUNC_STOCK);   /* 原 V5 EXP_COMP 已删除 */
    assert(zvp_zoom_migrate_v5_func(7u) == ZVP_ZOOM_FUNC_STOCK);   /* 原 V5 DRIVE 已删除 */
    assert(zvp_zoom_migrate_v5_func(10u) == ZVP_ZOOM_FUNC_STOCK);  /* 原 V5 DISP 已删除 */
    assert(!zvp_zoom_func_selectable(ZVP_ZOOM_FUNC_EXP_MODE));
    assert(zvp_zoom_migrate_removed_func(ZVP_ZOOM_FUNC_EXP_MODE) == ZVP_ZOOM_FUNC_MODE_DIAL);
    assert(zvp_zoom_migrate_v5_func(11u) == ZVP_ZOOM_FUNC_MODE_DIAL);
    assert(zvp_zoom_migrate_v5_func(12u) == ZVP_ZOOM_FUNC_STOCK);  /* 原 V5 虚拟C2 已删除 */
    assert(zvp_zoom_migrate_v5_func(13u) == ZVP_ZOOM_FUNC_STOCK);  /* 原 V5 虚拟C3 已删除 */

    /* 1. 原厂默认：主包和 +4 辅包全部透传 */
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_STOCK);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 100u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, true, 102u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, false, 150u) == ZVP_ACT_NONE);

    /* 2. 配置 W=WB，T=DISABLE */
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_WB, ZVP_ZOOM_FUNC_DISABLE);
    assert(zvp_zoom_func_target_keycode(&st, true) == ZVP_KEY_CUSTOM4);
    assert(zvp_zoom_func_target_keycode(&st, false) == 0u);

    /* W 首次按下 -> 转发 REMAP 并拦截原厂变焦 */
    uint32_t act = zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 200u);
    assert(act == (ZVP_ACT_ZOOM_W_REMAP | ZVP_ACT_CONSUME_SYS));
    /* W 伴生辅包 -> 纯吞掉，防止双触 */
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, true, 202u) == ZVP_ACT_CONSUME_SYS);
    /* W 按住不放产生的连发 -> 去重吞掉 */
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 350u) == ZVP_ACT_CONSUME_SYS);
    /* W 松手 -> 转发释放边沿 */
    act = zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 400u);
    assert(act == (ZVP_ACT_ZOOM_W_REMAP | ZVP_ACT_CONSUME_SYS));
    /* W 释放辅包及多余释放 -> 吞掉 */
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, false, 402u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 410u) == ZVP_ACT_CONSUME_SYS);

    /* T 禁用：始终拦截 */
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, true, 500u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T_AUX, false, 510u) == ZVP_ACT_CONSUME_SYS);

    /* 3. 回放模式：重映射端与禁用端均恢复透传原厂缩放 */
    st.playback_active = true;
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 600u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, true, 610u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T_AUX, false, 615u) == ZVP_ACT_NONE);
    st.playback_active = false;

    /* 4. 菜单开启状态：W/T 全吞掉以免透传 */
    st.menu_visible = true;
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 700u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, false, 710u) == ZVP_ACT_CONSUME_SYS);

    /* 5. 安全快门裁剪联动：关闭 ZVP_FEAT_SAFETY_SHUTTER 时 W 设为安全快门必须直接透传原厂 */
    st.menu_visible = false;
    st.playback_active = false;
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_SAFETY_SHUTTER, ZVP_ZOOM_FUNC_STOCK);
#if ZVP_FEAT_SAFETY_SHUTTER
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 800u) ==
           (ZVP_ACT_CYCLE_SAFETY_SHUTTER | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 820u) == ZVP_ACT_CONSUME_SYS);
#else
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 800u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 820u) == ZVP_ACT_NONE);
#endif
}

static void test_mode_dial_lever_edges(void)
{
    zvp_input_state_t st;
    zvp_input_init(&st, 0u);
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_MODE_DIAL, ZVP_ZOOM_FUNC_MODE_DIAL);
    zvp_input_set_mode_dial_ready(&st, true);
    const uint32_t w_edge = ZVP_ACT_MODE_DIAL_W | ZVP_ACT_CONSUME_SYS;
    const uint32_t t_edge = ZVP_ACT_MODE_DIAL_T | ZVP_ACT_CONSUME_SYS;

    /* The auxiliary packet can arrive on either side of the primary press. */
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, true, 10u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 11u) == w_edge);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 12u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, true, 14u) == t_edge);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T_AUX, true, 15u) == ZVP_ACT_CONSUME_SYS);

    /* Leaving standby while both ends are held preserves both release routes. */
    zvp_input_set_mode_dial_ready(&st, false);
    st.playback_active = true;
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, false, 25u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 26u) == w_edge);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 27u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, false, 28u) == t_edge);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T_AUX, false, 29u) == ZVP_ACT_CONSUME_SYS);

    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_WB, ZVP_ZOOM_FUNC_DISABLE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, true, 30u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, false, 31u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 32u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, true, 33u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 34u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, false, 35u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, true, 36u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, false, 37u) == ZVP_ACT_NONE);

    st.playback_active = false;
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_MODE_DIAL, ZVP_ZOOM_FUNC_MODE_DIAL);
    zvp_input_set_mode_dial_ready(&st, true);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 40u) == w_edge);
    st.menu_visible = true;
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 41u) == w_edge);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, false, 42u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, true, 43u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, false, 44u) == ZVP_ACT_CONSUME_SYS);

    st.menu_visible = false;
    zvp_input_set_mode_dial_ready(&st, false);
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_WB, ZVP_ZOOM_FUNC_DISABLE);
    assert(zvp_zoom_func_target_keycode(&st, true) == ZVP_KEY_CUSTOM4);
    assert(zvp_zoom_func_target_keycode(&st, false) == 0u);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 50u) ==
           (ZVP_ACT_ZOOM_W_REMAP | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 51u) ==
           (ZVP_ACT_ZOOM_W_REMAP | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, true, 52u) == ZVP_ACT_CONSUME_SYS);
}

static void test_mode_dial_arming_keeps_inflight_zoom_route(void)
{
    zvp_input_state_t st;
    zvp_input_init(&st, 0u);
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_MODE_DIAL, ZVP_ZOOM_FUNC_STOCK);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 10u) == ZVP_ACT_NONE);
    zvp_input_set_mode_dial_ready(&st, true);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 11u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, true, 12u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 13u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, false, 14u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 15u) ==
           (ZVP_ACT_MODE_DIAL_W | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 16u) ==
           (ZVP_ACT_MODE_DIAL_W | ZVP_ACT_CONSUME_SYS));
    /* T 端仍为原厂变焦，即使 dial_ready=true 也不受 W 端模式拨盘干扰 */
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, true, 17u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, false, 18u) == ZVP_ACT_NONE);

    zvp_input_set_mode_dial_ready(&st, false);
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_WB);
    const uint32_t legacy_t = ZVP_ACT_ZOOM_T_REMAP | ZVP_ACT_CONSUME_SYS;
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, true, 20u) == legacy_t);
    zvp_input_set_mode_dial_ready(&st, true);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, false, 21u) == legacy_t);
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_MODE_DIAL);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, true, 30u) ==
           (ZVP_ACT_MODE_DIAL_T | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, false, 31u) ==
           (ZVP_ACT_MODE_DIAL_T | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 32u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 33u) == ZVP_ACT_NONE);
}
#endif /* ZVP_FEAT_ZOOM_LEVER */

#if ZVP_FEAT_HIRES
typedef struct mock_hires_mem {
    uint8_t oril_hdr[0xC0];
    uint8_t site_buf[ZVP_HIRES_SITE_COUNT][ZVP_HIRES_MAX_SITE_BYTES];
    uint32_t write_calls;
    int32_t fail_write_site;
    bool    corrupt_verify_once;
} mock_hires_mem_t;

static mock_hires_mem_t g_mock_hires;

static void mock_hires_wr32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void mock_hires_reset(void)
{
    memset(&g_mock_hires, 0, sizeof(g_mock_hires));
    mock_hires_wr32(g_mock_hires.oril_hdr + 0x00u, ZVP_HIRES_ORIL_MAGIC_0);
    mock_hires_wr32(g_mock_hires.oril_hdr + 0x04u, ZVP_HIRES_ORIL_MAGIC_1);
    mock_hires_wr32(g_mock_hires.oril_hdr + 0x08u, ZVP_HIRES_ORIL_VERSION);
    mock_hires_wr32(g_mock_hires.oril_hdr + 0xB8u, ZVP_HIRES_ORIL_DATA_VA);
    mock_hires_wr32(g_mock_hires.oril_hdr + 0xBCu, ZVP_HIRES_ORIL_DATA_SZ);
    g_mock_hires.fail_write_site = -1;

    uint32_t cnt = 0u;
    const zvp_hires_site_t *sites = zvp_hires_get_sites(&cnt);
    assert(cnt == ZVP_HIRES_SITE_COUNT);
    for (uint32_t i = 0u; i < cnt; i++) {
        memcpy(g_mock_hires.site_buf[i], sites[i].stock, sites[i].len);
    }
}

static int mock_hires_phys_read(uint32_t pa, void *out_buf, size_t len)
{
    if (!out_buf) return -1;
    if (pa == ZVP_HIRES_AVCAM_PA_BASE && len <= sizeof(g_mock_hires.oril_hdr)) {
        memcpy(out_buf, g_mock_hires.oril_hdr, len);
        return 0;
    }
    uint32_t cnt = 0u;
    const zvp_hires_site_t *sites = zvp_hires_get_sites(&cnt);
    for (uint32_t i = 0u; i < cnt; i++) {
        if (pa == sites[i].pa && len == sites[i].len) {
            memcpy(out_buf, g_mock_hires.site_buf[i], len);
            if (g_mock_hires.corrupt_verify_once && i == 4u) {
                ((uint8_t *)out_buf)[0] ^= 0xFFu;
                g_mock_hires.corrupt_verify_once = false;
            }
            return 0;
        }
    }
    return -1;
}

static int mock_hires_phys_write(uint32_t pa, const void *in_buf, size_t len)
{
    if (!in_buf) return -1;
    g_mock_hires.write_calls++;
    uint32_t cnt = 0u;
    const zvp_hires_site_t *sites = zvp_hires_get_sites(&cnt);
    for (uint32_t i = 0u; i < cnt; i++) {
        if (pa == sites[i].pa && len == sites[i].len) {
            if (g_mock_hires.fail_write_site == (int32_t)i) {
                return -1;
            }
            memcpy(g_mock_hires.site_buf[i], in_buf, len);
            return 0;
        }
    }
    return -1;
}

static void test_hires_49k_oversample_and_guards(void)
{
    /* 1. 静态位点表与单页边界验证 */
    uint32_t cnt = 0u;
    const zvp_hires_site_t *sites = zvp_hires_get_sites(&cnt);
    assert(sites != NULL);
    assert(cnt == ZVP_HIRES_SITE_COUNT);
    assert(cnt == 33u);
    for (uint32_t i = 0u; i < cnt; i++) {
        assert(sites[i].len > 0u && sites[i].len <= ZVP_HIRES_MAX_SITE_BYTES);
        assert(((sites[i].pa & 0xFFFu) + sites[i].len) <= 0x1000u);
        assert(memcmp(sites[i].stock, sites[i].patched, sites[i].len) != 0);
    }

    zvp_hires_platform_ops_t ops = {
        .phys_read = mock_hires_phys_read,
        .phys_write = mock_hires_phys_write
    };
    zvp_hires_ctx_t ctx;

    /* 2. ORIL 指纹异常：零写入即中止 */
    mock_hires_reset();
    mock_hires_wr32(g_mock_hires.oril_hdr + 0xB8u, 0x64000000u);
    zvp_hires_init(&ctx, &ops);
    assert(!zvp_hires_is_enabled(&ctx));
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_100M) < 0);
    assert(ctx.last_err == ZVP_HIRES_ERR_ORIL_HDR);
    assert(g_mock_hires.write_calls == 0u);
    assert(!zvp_hires_is_enabled(&ctx));

    /* 3. 位点预检字节异常（非 stock 也非 patched）：零写入即中止并定位到出错位点 */
    mock_hires_reset();
    g_mock_hires.site_buf[6][0] = 0xAAu;
    zvp_hires_init(&ctx, &ops);
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_150M) < 0);
    assert(ctx.last_err == ZVP_HIRES_ERR_PREFLIGHT);
    assert(ctx.last_err_site == 6);
    assert(g_mock_hires.write_calls == 0u);

    /* 4. 正常热切换 100M (写入 13 位点，含 4K 29.97p/25p/23.98p) -> 150M (补写 5 码率位点) -> 回切 100M -> 关闭全还原 */
    mock_hires_reset();
    zvp_hires_init(&ctx, &ops);
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_100M) == 0);
    assert(zvp_hires_is_enabled(&ctx));
    assert(ctx.mode == ZVP_HIRES_MODE_49K_100M);
    assert(ctx.last_err == ZVP_HIRES_ERR_NONE);
    assert(ctx.last_written == 13u);
    for (uint32_t i = 0u; i < cnt; i++) {
        bool is_4k_site = (i < ZVP_HIRES_CORE_SITE_COUNT) || (i >= 26u && i <= 31u) || (i == ZVP_HIRES_MP4_DIM_SITE);
        bool is_rate = (i == 7u || i == 8u || i == 9u || i == 27u || i == 30u);
        const uint8_t *exp = (is_4k_site && !is_rate) ? sites[i].patched : sites[i].stock;
        assert(memcmp(g_mock_hires.site_buf[i], exp, sites[i].len) == 0);
    }

    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_150M) == 0);
    assert(ctx.mode == ZVP_HIRES_MODE_49K_150M);
    assert(ctx.last_written == 5u);
    for (uint32_t i = 0u; i < cnt; i++) {
        bool is_4k_site = (i < ZVP_HIRES_CORE_SITE_COUNT) || (i >= 26u && i <= 31u) || (i == ZVP_HIRES_MP4_DIM_SITE);
        const uint8_t *exp = is_4k_site ? sites[i].patched : sites[i].stock;
        assert(memcmp(g_mock_hires.site_buf[i], exp, sites[i].len) == 0);
    }

    uint32_t prev_writes = g_mock_hires.write_calls;
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_150M) == 0);
    assert(ctx.last_written == 0u);
    assert(g_mock_hires.write_calls == prev_writes);

    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_100M) == 0);
    assert(ctx.mode == ZVP_HIRES_MODE_49K_100M);
    assert(ctx.last_written == 5u);
    for (uint32_t i = 0u; i < cnt; i++) {
        bool is_4k_site = (i < ZVP_HIRES_CORE_SITE_COUNT) || (i >= 26u && i <= 31u) || (i == ZVP_HIRES_MP4_DIM_SITE);
        bool is_rate = (i == 7u || i == 8u || i == 9u || i == 27u || i == 30u);
        const uint8_t *exp = (is_4k_site && !is_rate) ? sites[i].patched : sites[i].stock;
        assert(memcmp(g_mock_hires.site_buf[i], exp, sites[i].len) == 0);
    }

    /* 4.5 切到 4.9K 超采 4K 8-bit 150M：13 个 1080p 位点（含 MP4 容器钳位）回退原厂，5 个码率位点 (29.97p/25p/23.98p) 激活 */
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_4K_150M) == 0);
    assert(zvp_hires_is_enabled(&ctx));
    assert(ctx.mode == ZVP_HIRES_MODE_49K_4K_150M);
    assert(ctx.last_written == 18u);
    for (uint32_t i = 0u; i < cnt; i++) {
        const uint8_t *exp = (i == 7u || i == 8u || i == 9u || i == 27u || i == 30u) ? sites[i].patched : sites[i].stock;
        assert(memcmp(g_mock_hires.site_buf[i], exp, sites[i].len) == 0);
    }

    /* 4.6 切到 4.9K 超采 1080p 10-bit 200M，验证 preflight、row 0/1/4 200M 字节与切回 150M */
    static const uint8_t r200_7[4] = { 0x11u, 0x41u, 0x2Eu, 0x00u };
    static const uint8_t r200_8[4] = { 0x5Du, 0x5Fu, 0x00u, 0x00u };
    static const uint8_t r200_9[4] = { 0xE9u, 0x32u, 0x06u, 0x00u };
    static const uint8_t r200_w20[20] = {
        0xD1u, 0x40u, 0x2Eu, 0x00u, 0x07u, 0x00u, 0x00u, 0x00u, 0x5Du, 0x5Fu, 0x00u, 0x00u,
        0x05u, 0x00u, 0x00u, 0x00u, 0xE9u, 0x32u, 0x06u, 0x00u
    };
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_200M) == 0);
    assert(zvp_hires_is_enabled(&ctx));
    assert(ctx.mode == ZVP_HIRES_MODE_49K_200M);
    assert(ctx.last_written == 18u);
    assert(memcmp(g_mock_hires.site_buf[7], r200_7, 4u) == 0);
    assert(memcmp(g_mock_hires.site_buf[8], r200_8, 4u) == 0);
    assert(memcmp(g_mock_hires.site_buf[9], r200_9, 4u) == 0);
    assert(memcmp(g_mock_hires.site_buf[27], r200_w20, 20u) == 0); /* 4K 25p 200M */
    assert(memcmp(g_mock_hires.site_buf[30], r200_w20, 20u) == 0); /* 4K 23.98p 200M */

    /* 从 200M 切回 150M 必须通过 preflight 并改写位点 7/8/9/27/30 */
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_150M) == 0);
    assert(ctx.last_written == 5u);
    assert(memcmp(g_mock_hires.site_buf[7], sites[7].patched, 4u) == 0);
    assert(memcmp(g_mock_hires.site_buf[27], sites[27].patched, 20u) == 0);
    assert(memcmp(g_mock_hires.site_buf[30], sites[30].patched, 20u) == 0);

    /* 4.7 切到 4.9K 超采 1080p 8-bit 4:2:2 三档码率 (100M/150M/200M)，并验证 row 0/1/4 与 10-bit 互切 */
    static const uint8_t b8_site6[6]  = { 0x7Au, 0x33u, 0x02u, 0x00u, 0x05u, 0x07u };
    static const uint8_t b8_site10[6] = { 0x00u, 0x02u, 0x01u, 0x03u, 0x05u, 0x07u };
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_8B_150M) == 0);
    assert(zvp_hires_is_enabled(&ctx));
    assert(ctx.mode == ZVP_HIRES_MODE_49K_8B_150M);
    assert(ctx.last_written == 6u); /* 位点 6/10/26/28/29/31 从 10-bit 4:2:2 切为 8-bit 4:2:2 */
    assert(memcmp(g_mock_hires.site_buf[6], b8_site6, 6u) == 0);
    assert(memcmp(g_mock_hires.site_buf[10], b8_site10, 6u) == 0);
    assert(memcmp(g_mock_hires.site_buf[26], b8_site6, 6u) == 0);
    assert(memcmp(g_mock_hires.site_buf[28], b8_site10, 6u) == 0);
    assert(memcmp(g_mock_hires.site_buf[29], b8_site6, 6u) == 0);
    assert(memcmp(g_mock_hires.site_buf[31], b8_site10, 6u) == 0);
    assert(memcmp(g_mock_hires.site_buf[7], sites[7].patched, 4u) == 0);

    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_8B_100M) == 0);
    assert(ctx.mode == ZVP_HIRES_MODE_49K_8B_100M);
    assert(ctx.last_written == 5u);
    assert(memcmp(g_mock_hires.site_buf[6], b8_site6, 6u) == 0);
    assert(memcmp(g_mock_hires.site_buf[7], sites[7].stock, 4u) == 0);
    assert(memcmp(g_mock_hires.site_buf[8], sites[8].stock, 4u) == 0);
    assert(memcmp(g_mock_hires.site_buf[9], sites[9].stock, 4u) == 0);
    assert(memcmp(g_mock_hires.site_buf[10], b8_site10, 6u) == 0);
    assert(memcmp(g_mock_hires.site_buf[27], sites[27].stock, 20u) == 0);
    assert(memcmp(g_mock_hires.site_buf[30], sites[30].stock, 20u) == 0);

    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_8B_200M) == 0);
    assert(ctx.mode == ZVP_HIRES_MODE_49K_8B_200M);
    assert(ctx.last_written == 5u);
    assert(memcmp(g_mock_hires.site_buf[6], b8_site6, 6u) == 0);
    assert(memcmp(g_mock_hires.site_buf[7], r200_7, 4u) == 0);
    assert(memcmp(g_mock_hires.site_buf[8], r200_8, 4u) == 0);
    assert(memcmp(g_mock_hires.site_buf[9], r200_9, 4u) == 0);
    assert(memcmp(g_mock_hires.site_buf[10], b8_site10, 6u) == 0);
    assert(memcmp(g_mock_hires.site_buf[27], r200_w20, 20u) == 0);
    assert(memcmp(g_mock_hires.site_buf[30], r200_w20, 20u) == 0);

    /* 8-bit 4:2:2 200M 直接切回 10-bit 4:2:2 100M (位点 6/7/8/9/10/26..31 共 11 处)，从 100M shutdown 应还原 13 处 */
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_100M) == 0);
    assert(ctx.last_written == 11u);

    assert(zvp_hires_shutdown(&ctx) == 0);
    assert(!zvp_hires_is_enabled(&ctx));
    assert(ctx.last_err == ZVP_HIRES_ERR_NONE);
    assert(ctx.last_written == 13u);
    for (uint32_t i = 0u; i < cnt; i++) {
        assert(memcmp(g_mock_hires.site_buf[i], sites[i].stock, sites[i].len) == 0);
    }

    /* 再验证从 8-bit 4:2:2 200M shutdown 应全量还原 18 处 */
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_8B_200M) == 0);
    assert(ctx.last_written == 18u);
    assert(zvp_hires_shutdown(&ctx) == 0);
    assert(ctx.last_written == 18u);
    for (uint32_t i = 0u; i < cnt; i++) {
        assert(memcmp(g_mock_hires.site_buf[i], sites[i].stock, sites[i].len) == 0);
    }

    /* 4.7b 验证 4.9K -> 4K 8-bit 4:2:0 200M 启用、切回 150M 与 shutdown 完整还原 */
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_4K_200M) == 0);
    assert(zvp_hires_is_enabled(&ctx));
    assert(ctx.mode == ZVP_HIRES_MODE_49K_4K_200M);
    assert(ctx.last_written == 5u);
    for (uint32_t i = 0u; i < cnt; i++) {
        if (i == 7u) assert(memcmp(g_mock_hires.site_buf[i], r200_7, 4u) == 0);
        else if (i == 8u) assert(memcmp(g_mock_hires.site_buf[i], r200_8, 4u) == 0);
        else if (i == 9u) assert(memcmp(g_mock_hires.site_buf[i], r200_9, 4u) == 0);
        else if (i == 27u || i == 30u) assert(memcmp(g_mock_hires.site_buf[i], r200_w20, 20u) == 0);
        else assert(memcmp(g_mock_hires.site_buf[i], sites[i].stock, sites[i].len) == 0);
    }
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_4K_150M) == 0);
    assert(ctx.last_written == 5u);
    assert(zvp_hires_shutdown(&ctx) == 0);
    assert(ctx.last_written == 5u);
    for (uint32_t i = 0u; i < cnt; i++) {
        assert(memcmp(g_mock_hires.site_buf[i], sites[i].stock, sites[i].len) == 0);
    }

    /* 4.8 全幅合并采样 HD 8-bit 4:2:0 提码率 (100M/150M/200M)：仅改 HD rows 12/13/14 (6 处)，不碰 4K/SSYC/IMOLA */
    static const uint8_t hd_l51_420[6] = { 0x64u, 0x33u, 0x01u, 0x00u, 0x05u, 0x07u };
    static const uint8_t hd_w150[20] = {
        0x9Cu, 0xB0u, 0x22u, 0x00u, 0x07u, 0x00u, 0x00u, 0x00u, 0x85u, 0x47u, 0x00u, 0x00u,
        0x05u, 0x00u, 0x00u, 0x00u, 0x2Eu, 0xA6u, 0x04u, 0x00u
    };
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_HD_8B_420_150M) == 0);
    assert(zvp_hires_is_hd_mode(ctx.mode));
    assert(ctx.last_written == 6u);
    for (uint32_t i = 0u; i < 17u; i++) {
        assert(memcmp(g_mock_hires.site_buf[i], sites[i].stock, sites[i].len) == 0);
    }
    assert(memcmp(g_mock_hires.site_buf[17], hd_l51_420, 6u) == 0);
    assert(memcmp(g_mock_hires.site_buf[18], hd_w150, 20u) == 0);
    assert(memcmp(g_mock_hires.site_buf[19], sites[19].stock, 6u) == 0);

    /* 4.9 切到 HD 10-bit 4:2:2 50M (全 32 位点全数切换：SSYC HD + VFX/APL0/IMOLA + HD W50 + 4K W100 联动) */
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_HD_10B_422_50M) == 0);
    assert(ctx.mode == ZVP_HIRES_MODE_HD_10B_422_50M);
    assert(memcmp(g_mock_hires.site_buf[11], sites[11].patched, 4u) == 0); /* 0x295 -> 0x2d9 */
    assert(memcmp(g_mock_hires.site_buf[12], sites[12].patched, 1u) == 0); /* comp 1 -> 0 */
    assert(memcmp(g_mock_hires.site_buf[18], sites[18].stock, 20u) == 0);  /* HD 保持 50M */
    assert(memcmp(g_mock_hires.site_buf[26], sites[26].patched, 6u) == 0); /* 4K row 1 同步 10b422 */

    /* 4.10 切到 HD 8-bit 4:2:2 200M 再直接切回 4.9K 10-bit 150M，校验 HD 与 SSYC .bss 还原，4K rows 1/4 与 MP4 容器钳位位点保持激活 */
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_HD_8B_422_200M) == 0);
    assert(memcmp(g_mock_hires.site_buf[ZVP_HIRES_MP4_DIM_SITE], sites[ZVP_HIRES_MP4_DIM_SITE].patched, sites[ZVP_HIRES_MP4_DIM_SITE].len) == 0);
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_150M) == 0);
    assert(zvp_hires_is_49k_mode(ctx.mode));
    for (uint32_t i = 11u; i < 26u; i++) {
        assert(memcmp(g_mock_hires.site_buf[i], sites[i].stock, sites[i].len) == 0);
    }
    for (uint32_t i = 26u; i <= 31u; i++) {
        assert(memcmp(g_mock_hires.site_buf[i], sites[i].patched, sites[i].len) == 0);
    }
    assert(memcmp(g_mock_hires.site_buf[ZVP_HIRES_MP4_DIM_SITE], sites[ZVP_HIRES_MP4_DIM_SITE].patched, sites[ZVP_HIRES_MP4_DIM_SITE].len) == 0);
    assert(zvp_hires_shutdown(&ctx) == 0);
    for (uint32_t i = 0u; i < cnt; i++) {
        assert(memcmp(g_mock_hires.site_buf[i], sites[i].stock, sites[i].len) == 0);
    }

    /* 5. 中途写入失败（第 5 号位点写失败）：自动全量回滚已改写的 0..4 位点至原厂字节 */
    mock_hires_reset();
    g_mock_hires.fail_write_site = 5;
    zvp_hires_init(&ctx, &ops);
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_150M) < 0);
    assert(!zvp_hires_is_enabled(&ctx));
    assert(ctx.last_err == ZVP_HIRES_ERR_WRITE_ROLLED);
    assert(ctx.last_err_site == 5);
    for (uint32_t i = 0u; i < cnt; i++) {
        assert(memcmp(g_mock_hires.site_buf[i], sites[i].stock, sites[i].len) == 0);
    }

    /* 6. 索尼原生录制规格自动联动推导 */
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_OFF, ZVP_OPENGATE_MODE_OFF) == ZVP_MOVIE_SPEC_STOCK);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_49K_150M, ZVP_OPENGATE_MODE_OFF) == ZVP_MOVIE_SPEC_4K_30P);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_49K_4K_150M, ZVP_OPENGATE_MODE_OFF) == ZVP_MOVIE_SPEC_4K_30P);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_49K_4K_200M, ZVP_OPENGATE_MODE_OFF) == ZVP_MOVIE_SPEC_4K_30P);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_HD_10B_422_150M, ZVP_OPENGATE_MODE_BINNING_24P) == ZVP_MOVIE_SPEC_HD_24P);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_HD_8B_420_100M, ZVP_OPENGATE_MODE_BINNING_30P) == ZVP_MOVIE_SPEC_HD_30P);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_OFF, ZVP_OPENGATE_MODE_BINNING_24P) == ZVP_MOVIE_SPEC_HD_24P);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_OFF, ZVP_OPENGATE_MODE_BINNING_30P) == ZVP_MOVIE_SPEC_HD_30P);
    /* 已移除的旧版 1/2/3 值不再覆盖录制规格 */
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_OFF, 1u) == ZVP_MOVIE_SPEC_STOCK);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_OFF, 2u) == ZVP_MOVIE_SPEC_STOCK);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_OFF, 3u) == ZVP_MOVIE_SPEC_STOCK);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_49K_150M, 2u) == ZVP_MOVIE_SPEC_4K_30P);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_HD_8B_422_50M, ZVP_OPENGATE_MODE_OFF) == ZVP_MOVIE_SPEC_HD_30P);
}

typedef struct mock_libmpr_mem {
    uintptr_t fake_base;
    uint8_t   prologue[8];
    uint32_t  log_ptr;
    uint32_t *resume_slot;
    uint32_t *log_slot;
    bool      bypassed;
    uint32_t  seen_rec_mode;
    uint32_t  seen_w;
    uint32_t  seen_h;
    void     *seen_self;
    uint32_t  call_cnt;
} mock_libmpr_mem_t;

static mock_libmpr_mem_t g_mock_mpr;

static uintptr_t mock_mpr_find_base(const char *soname)
{
    if (soname && strcmp(soname, "libmpr.so") == 0) {
        return g_mock_mpr.fake_base;
    }
    return 0u;
}

static int mock_mpr_read_mem(uintptr_t addr, void *out_buf, size_t len)
{
    if (!out_buf) return -1;
    if (g_mock_mpr.fake_base != 0u &&
        addr == g_mock_mpr.fake_base + ZVP_HIRES_LIBMPR_SETPARAM_OFF &&
        len == sizeof(g_mock_mpr.prologue)) {
        memcpy(out_buf, g_mock_mpr.prologue, len);
        return 0;
    }
    if (g_mock_mpr.fake_base != 0u &&
        addr == g_mock_mpr.fake_base + ZVP_HIRES_LIBMPR_SETPARAM_LOG_OFF &&
        len == sizeof(g_mock_mpr.log_ptr)) {
        memcpy(out_buf, &g_mock_mpr.log_ptr, len);
        return 0;
    }
    return -1;
}

static int mock_mpr_write_mem(uintptr_t addr, const void *in_buf, size_t len)
{
    if (!in_buf) return -1;
    if (g_mock_mpr.fake_base != 0u &&
        addr == g_mock_mpr.fake_base + ZVP_HIRES_LIBMPR_SETPARAM_OFF &&
        len == sizeof(g_mock_mpr.prologue)) {
        memcpy(g_mock_mpr.prologue, in_buf, len);
        return 0;
    }
    if (g_mock_mpr.resume_slot && addr == (uintptr_t)g_mock_mpr.resume_slot && len == sizeof(uint32_t)) {
        memcpy(g_mock_mpr.resume_slot, in_buf, len);
        return 0;
    }
    if (g_mock_mpr.log_slot && addr == (uintptr_t)g_mock_mpr.log_slot && len == sizeof(uint32_t)) {
        memcpy(g_mock_mpr.log_slot, in_buf, len);
        return 0;
    }
    return -1;
}

static bool mock_mpr_is_bypassed(void)
{
    return g_mock_mpr.bypassed;
}

static int mock_mpr_orig_set_param(void *self, const uint8_t *param)
{
    g_mock_mpr.call_cnt++;
    g_mock_mpr.seen_self = self;
    if (param) {
        uint32_t rec_mode = 0u, w = 0u, h = 0u;
        memcpy(&rec_mode, param + ZVP_HIRES_WRITER_PARAM_RECMODE_OFF, 4u);
        memcpy(&w, param + ZVP_HIRES_WRITER_PARAM_W_OFF, 4u);
        memcpy(&h, param + ZVP_HIRES_WRITER_PARAM_H_OFF, 4u);
        g_mock_mpr.seen_rec_mode = rec_mode;
        g_mock_mpr.seen_w = w;
        g_mock_mpr.seen_h = h;
    }
    return 0;
}

static void mock_mpr_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t mock_mpr_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void test_hires_writer_container_hook(void)
{
    /* 1. 模式门控矩阵验证：仅 4.9K->1080p 与含 APL0 的 422 同步模式修正容器，4K 150M / OFF / HD 420 不触发 */
    assert(!zvp_hires_needs_1080p_container(ZVP_HIRES_MODE_OFF));
    assert(zvp_hires_needs_1080p_container(ZVP_HIRES_MODE_49K_100M));
    assert(zvp_hires_needs_1080p_container(ZVP_HIRES_MODE_49K_150M));
    assert(zvp_hires_needs_1080p_container(ZVP_HIRES_MODE_49K_200M));
    assert(zvp_hires_needs_1080p_container(ZVP_HIRES_MODE_49K_8B_100M));
    assert(zvp_hires_needs_1080p_container(ZVP_HIRES_MODE_49K_8B_150M));
    assert(zvp_hires_needs_1080p_container(ZVP_HIRES_MODE_49K_8B_200M));
    assert(!zvp_hires_needs_1080p_container(ZVP_HIRES_MODE_49K_4K_150M));
    assert(!zvp_hires_needs_1080p_container(ZVP_HIRES_MODE_49K_4K_200M));
    assert(!zvp_hires_needs_1080p_container(ZVP_HIRES_MODE_HD_8B_420_100M));
    assert(!zvp_hires_needs_1080p_container(ZVP_HIRES_MODE_HD_8B_420_150M));
    assert(!zvp_hires_needs_1080p_container(ZVP_HIRES_MODE_HD_8B_420_200M));
    assert(zvp_hires_needs_1080p_container(ZVP_HIRES_MODE_HD_10B_422_150M));

    /* 2. 纯改写辅助函数边界验证（含 recMode 同步与原生 1080p 不误伤校验） */
    uint8_t p[ZVP_HIRES_WRITER_PARAM_SIZE];
    memset(p, 0, sizeof(p));
    mock_mpr_wr32(p + ZVP_HIRES_WRITER_PARAM_RECMODE_OFF, 49u); /* P100MBPS (4K 100M) */
    mock_mpr_wr32(p + ZVP_HIRES_WRITER_PARAM_W_OFF, 3840u);
    mock_mpr_wr32(p + ZVP_HIRES_WRITER_PARAM_H_OFF, 2160u);
    assert(!zvp_hires_rewrite_writer_param_dims(ZVP_HIRES_MODE_OFF, p, sizeof(p), false));
    assert(!zvp_hires_rewrite_writer_param_dims(ZVP_HIRES_MODE_49K_4K_150M, p, sizeof(p), false));
    assert(!zvp_hires_rewrite_writer_param_dims(ZVP_HIRES_MODE_49K_150M, p, sizeof(p), true));
    assert(!zvp_hires_rewrite_writer_param_dims(ZVP_HIRES_MODE_49K_150M, p, 16u, false));
    assert(mock_mpr_rd32(p + ZVP_HIRES_WRITER_PARAM_RECMODE_OFF) == 49u);
    assert(mock_mpr_rd32(p + ZVP_HIRES_WRITER_PARAM_W_OFF) == 3840u);

    assert(zvp_hires_rewrite_writer_param_dims(ZVP_HIRES_MODE_49K_8B_150M, p, sizeof(p), false));
    assert(mock_mpr_rd32(p + ZVP_HIRES_WRITER_PARAM_RECMODE_OFF) == ZVP_HIRES_WRITER_RECMODE_HD_50M);
    assert(mock_mpr_rd32(p + ZVP_HIRES_WRITER_PARAM_W_OFF) == 1920u);
    assert(mock_mpr_rd32(p + ZVP_HIRES_WRITER_PARAM_H_OFF) == 1080u);
    assert(!zvp_hires_rewrite_writer_param_dims(ZVP_HIRES_MODE_49K_8B_150M, p, sizeof(p), false));

    /* 4K 60M (recMode=51) 同样在改写容器尺寸时同步为 P50MBPS (52) */
    mock_mpr_wr32(p + ZVP_HIRES_WRITER_PARAM_RECMODE_OFF, 51u);
    mock_mpr_wr32(p + ZVP_HIRES_WRITER_PARAM_W_OFF, 3840u);
    mock_mpr_wr32(p + ZVP_HIRES_WRITER_PARAM_H_OFF, 2160u);
    assert(zvp_hires_rewrite_writer_param_dims(ZVP_HIRES_MODE_49K_100M, p, sizeof(p), false));
    assert(mock_mpr_rd32(p + ZVP_HIRES_WRITER_PARAM_RECMODE_OFF) == ZVP_HIRES_WRITER_RECMODE_HD_50M);
    assert(mock_mpr_rd32(p + ZVP_HIRES_WRITER_PARAM_W_OFF) == 1920u);
    assert(mock_mpr_rd32(p + ZVP_HIRES_WRITER_PARAM_H_OFF) == 1080u);

    /* 原生 1920x1080（例如 S&Q 120p 100M recMode=49 或 Proxy 1280x720）绝不改写 recMode */
    mock_mpr_wr32(p + ZVP_HIRES_WRITER_PARAM_RECMODE_OFF, 49u);
    assert(!zvp_hires_rewrite_writer_param_dims(ZVP_HIRES_MODE_HD_10B_422_150M, p, sizeof(p), false));
    assert(mock_mpr_rd32(p + ZVP_HIRES_WRITER_PARAM_RECMODE_OFF) == 49u);

    /* 3. 内联钩子 Fail-Closed 序言校验与完整挂载/触发/回滚闭环 */
    static const uint8_t stock_prolog[8] = { 0xF8u, 0xB5u, 0x04u, 0x46u, 0x00u, 0xAFu, 0x9Au, 0x48u };
    memset(&g_mock_mpr, 0, sizeof(g_mock_mpr));
    zvp_hires_host_set_orig_cb(mock_mpr_orig_set_param, &g_mock_mpr.resume_slot, &g_mock_mpr.log_slot);
    g_mock_mpr.fake_base = (uintptr_t)0x41000000u;
    g_mock_mpr.log_ptr = 0x41A99AE4u;
    memcpy(g_mock_mpr.prologue, stock_prolog, 8u);
    g_mock_mpr.prologue[0] = 0xFFu; /* 故意破坏第 0 字节触发 Fail-Closed */

    mock_hires_reset();
    zvp_hires_platform_ops_t ops = {
        .phys_read = mock_hires_phys_read,
        .phys_write = mock_hires_phys_write,
        .find_module_base = mock_mpr_find_base,
        .read_mem = mock_mpr_read_mem,
        .write_mem = mock_mpr_write_mem,
        .is_bypassed = mock_mpr_is_bypassed
    };
    zvp_hires_ctx_t ctx;
    zvp_hires_init(&ctx, &ops);
    assert(!ctx.writer_hook_installed);
    assert(g_mock_mpr.prologue[0] == 0xFFu);

    /* 恢复合法序言后挂载成功 */
    memcpy(g_mock_mpr.prologue, stock_prolog, 8u);
    assert(zvp_hires_ensure_writer_hook(&ctx) == 0);
    assert(ctx.writer_hook_installed);
    assert(g_mock_mpr.prologue[0] == 0xDFu && g_mock_mpr.prologue[1] == 0xF8u);
    assert(*g_mock_mpr.resume_slot == ((uint32_t)(g_mock_mpr.fake_base + ZVP_HIRES_LIBMPR_SETPARAM_OFF + 8u) | 1u));
    assert(*g_mock_mpr.log_slot == g_mock_mpr.log_ptr);
    /* 幂等二次检查 */
    assert(zvp_hires_ensure_writer_hook(&ctx) == 0);

    uint8_t caller_param[ZVP_HIRES_WRITER_PARAM_SIZE];
    memset(caller_param, 0, sizeof(caller_param));
    mock_mpr_wr32(caller_param + ZVP_HIRES_WRITER_PARAM_RECMODE_OFF, 49u);
    mock_mpr_wr32(caller_param + ZVP_HIRES_WRITER_PARAM_W_OFF, 3840u);
    mock_mpr_wr32(caller_param + ZVP_HIRES_WRITER_PARAM_H_OFF, 2160u);
    void *fake_self = (void *)(uintptr_t)0x12345678u;

    /* OFF 态原样透传 recMode=49 与 3840x2160 */
    assert(zvp_hires_hook_set_param(fake_self, caller_param) == 0);
    assert(g_mock_mpr.seen_rec_mode == 49u);
    assert(g_mock_mpr.seen_w == 3840u && g_mock_mpr.seen_h == 2160u);
    assert(ctx.writer_hook_rewrites == 0u);

    /* 4.9K -> 1080p 8-bit 150M 态：下游收到 recMode=52 + 1920x1080，且调用方缓冲区未被篡改 */
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_8B_150M) == 0);
    assert(zvp_hires_hook_set_param(fake_self, caller_param) == 0);
    assert(g_mock_mpr.seen_self == fake_self);
    assert(g_mock_mpr.seen_rec_mode == ZVP_HIRES_WRITER_RECMODE_HD_50M);
    assert(g_mock_mpr.seen_w == 1920u && g_mock_mpr.seen_h == 1080u);
    assert(mock_mpr_rd32(caller_param + ZVP_HIRES_WRITER_PARAM_RECMODE_OFF) == 49u);
    assert(mock_mpr_rd32(caller_param + ZVP_HIRES_WRITER_PARAM_W_OFF) == 3840u);
    assert(mock_mpr_rd32(caller_param + ZVP_HIRES_WRITER_PARAM_H_OFF) == 2160u);
    assert(ctx.writer_hook_rewrites == 1u);

    /* 4.9K -> 1080p 10-bit 150M 态：同样修正为 recMode=52 + 1920x1080 */
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_150M) == 0);
    assert(zvp_hires_hook_set_param(fake_self, caller_param) == 0);
    assert(g_mock_mpr.seen_rec_mode == ZVP_HIRES_WRITER_RECMODE_HD_50M);
    assert(g_mock_mpr.seen_w == 1920u && g_mock_mpr.seen_h == 1080u);
    assert(ctx.writer_hook_rewrites == 2u);

    /* bypassed=true 时自动旁路 */
    g_mock_mpr.bypassed = true;
    assert(zvp_hires_hook_set_param(fake_self, caller_param) == 0);
    assert(g_mock_mpr.seen_rec_mode == 49u);
    assert(g_mock_mpr.seen_w == 3840u && g_mock_mpr.seen_h == 2160u);
    g_mock_mpr.bypassed = false;

    /* 切到 4.9K -> 4K 150M 时保留 recMode=49 与 3840x2160 */
    assert(zvp_hires_set_mode(&ctx, ZVP_HIRES_MODE_49K_4K_150M) == 0);
    assert(zvp_hires_hook_set_param(fake_self, caller_param) == 0);
    assert(g_mock_mpr.seen_rec_mode == 49u);
    assert(g_mock_mpr.seen_w == 3840u && g_mock_mpr.seen_h == 2160u);
    assert(ctx.writer_hook_rewrites == 2u);

    /* 安全卸载恢复原厂 8 字节序言 */
    assert(zvp_hires_shutdown(&ctx) == 0);
    zvp_hires_uninstall_writer_hook(&ctx);
    assert(!ctx.writer_hook_installed);
    assert(memcmp(g_mock_mpr.prologue, stock_prolog, 8u) == 0);
}

typedef struct mock_og_mem {
    uint8_t oril_hdr[0xC0];
    uint8_t site_buf[ZVP_OPENGATE_SITE_COUNT][ZVP_OPENGATE_MAX_SITE_BYTES];
    uint32_t write_calls;
    int32_t fail_write_site;
} mock_og_mem_t;

static mock_og_mem_t g_mock_og;

static void mock_og_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void mock_og_reset(void)
{
    memset(&g_mock_og, 0, sizeof(g_mock_og));
    mock_og_wr32(g_mock_og.oril_hdr + 0x00u, ZVP_OPENGATE_ORIL_MAGIC_0);
    mock_og_wr32(g_mock_og.oril_hdr + 0x04u, ZVP_OPENGATE_ORIL_MAGIC_1);
    mock_og_wr32(g_mock_og.oril_hdr + 0x08u, ZVP_OPENGATE_ORIL_VERSION);
    mock_og_wr32(g_mock_og.oril_hdr + 0xB8u, ZVP_OPENGATE_ORIL_DATA_VA);
    mock_og_wr32(g_mock_og.oril_hdr + 0xBCu, ZVP_OPENGATE_ORIL_DATA_SZ);
    g_mock_og.fail_write_site = -1;

    uint32_t cnt = 0u;
    const zvp_opengate_site_t *sites = zvp_opengate_get_sites(&cnt);
    assert(cnt == ZVP_OPENGATE_SITE_COUNT);
    for (uint32_t i = 0u; i < cnt; i++) {
        memcpy(g_mock_og.site_buf[i], sites[i].stock, sites[i].len);
    }
}

static int mock_og_phys_read(uint32_t pa, void *out_buf, size_t len)
{
    if (!out_buf) return -1;
    if (pa == ZVP_OPENGATE_AVCAM_PA_BASE && len <= sizeof(g_mock_og.oril_hdr)) {
        memcpy(out_buf, g_mock_og.oril_hdr, len);
        return 0;
    }
    uint32_t cnt = 0u;
    const zvp_opengate_site_t *sites = zvp_opengate_get_sites(&cnt);
    for (uint32_t i = 0u; i < cnt; i++) {
        if (pa == sites[i].pa && len == sites[i].len) {
            memcpy(out_buf, g_mock_og.site_buf[i], len);
            return 0;
        }
    }
    return -1;
}

static int mock_og_phys_write(uint32_t pa, const void *in_buf, size_t len)
{
    if (!in_buf) return -1;
    g_mock_og.write_calls++;
    uint32_t cnt = 0u;
    const zvp_opengate_site_t *sites = zvp_opengate_get_sites(&cnt);
    for (uint32_t i = 0u; i < cnt; i++) {
        if (pa == sites[i].pa && len == sites[i].len) {
            if (g_mock_og.fail_write_site == (int32_t)i) {
                return -1;
            }
            memcpy(g_mock_og.site_buf[i], in_buf, len);
            return 0;
        }
    }
    return -1;
}

typedef struct mock_og_tkhd_mem {
    uintptr_t fake_base;
    uint8_t   prologue[8];
    uint32_t *resume_slot;
    bool      bypassed;
    uint32_t  seen_w;
    uint32_t  seen_h;
    uint32_t  call_cnt;
} mock_og_tkhd_mem_t;

static mock_og_tkhd_mem_t g_mock_og_tkhd;

static uintptr_t mock_og_find_base(const char *soname)
{
    if (soname && strcmp(soname, "libmpr.so") == 0) {
        return g_mock_og_tkhd.fake_base;
    }
    return 0u;
}

static int mock_og_read_mem(uintptr_t addr, void *out_buf, size_t len)
{
    if (!out_buf) return -1;
    if (g_mock_og_tkhd.fake_base != 0u &&
        addr == g_mock_og_tkhd.fake_base + ZVP_OPENGATE_LIBMPR_TKHD_OFF &&
        len == sizeof(g_mock_og_tkhd.prologue)) {
        memcpy(out_buf, g_mock_og_tkhd.prologue, len);
        return 0;
    }
    return -1;
}

static int mock_og_write_mem(uintptr_t addr, const void *in_buf, size_t len)
{
    if (!in_buf) return -1;
    if (g_mock_og_tkhd.fake_base != 0u &&
        addr == g_mock_og_tkhd.fake_base + ZVP_OPENGATE_LIBMPR_TKHD_OFF &&
        len == sizeof(g_mock_og_tkhd.prologue)) {
        memcpy(g_mock_og_tkhd.prologue, in_buf, len);
        return 0;
    }
    if (g_mock_og_tkhd.resume_slot &&
        addr == (uintptr_t)g_mock_og_tkhd.resume_slot &&
        len == sizeof(uint32_t)) {
        memcpy(g_mock_og_tkhd.resume_slot, in_buf, len);
        return 0;
    }
    return -1;
}

static bool mock_og_is_bypassed(void)
{
    return g_mock_og_tkhd.bypassed;
}

static uint32_t mock_og_orig_tkhd_ser(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                      uint8_t *desc, uint32_t a5, uint32_t a6)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a5; (void)a6;
    g_mock_og_tkhd.call_cnt++;
    if (desc) {
        g_mock_og_tkhd.seen_w = (uint32_t)desc[ZVP_OPENGATE_TKHD_DESC_W_OFF]
                              | ((uint32_t)desc[ZVP_OPENGATE_TKHD_DESC_W_OFF + 1u] << 8)
                              | ((uint32_t)desc[ZVP_OPENGATE_TKHD_DESC_W_OFF + 2u] << 16)
                              | ((uint32_t)desc[ZVP_OPENGATE_TKHD_DESC_W_OFF + 3u] << 24);
        g_mock_og_tkhd.seen_h = (uint32_t)desc[ZVP_OPENGATE_TKHD_DESC_H_OFF]
                              | ((uint32_t)desc[ZVP_OPENGATE_TKHD_DESC_H_OFF + 1u] << 8)
                              | ((uint32_t)desc[ZVP_OPENGATE_TKHD_DESC_H_OFF + 2u] << 16)
                              | ((uint32_t)desc[ZVP_OPENGATE_TKHD_DESC_H_OFF + 3u] << 24);
    }
    return 0u;
}

static void test_opengate_32_modes_and_guards(void)
{
    uint32_t cnt = 0u;
    const zvp_opengate_site_t *sites = zvp_opengate_get_sites(&cnt);
    assert(sites != NULL && cnt == ZVP_OPENGATE_SITE_COUNT && cnt == 26u);
    for (uint32_t i = 0u; i < cnt; i++) {
        assert(sites[i].pa >= ZVP_OPENGATE_AVCAM_PA_BASE);
        assert(sites[i].len == 2u || sites[i].len == 4u);
        assert((sites[i].pa & (sites[i].len - 1u)) == 0u);
        assert((sites[i].pa >> 12) == ((sites[i].pa + sites[i].len - 1u) >> 12));
        assert(memcmp(sites[i].stock, sites[i].patched, sites[i].len) != 0);
        assert(sites[i].group == ZVP_OPENGATE_GRP_MODE10 ||
               sites[i].group == ZVP_OPENGATE_GRP_TIMING24P ||
               sites[i].group == ZVP_OPENGATE_GRP_SYNCRC32 ||
               sites[i].group == ZVP_OPENGATE_GRP_LCD_DESQ ||
               sites[i].group == ZVP_OPENGATE_GRP_SPS_SAR32);
    }

    mock_og_reset();
    memset(&g_mock_og_tkhd, 0, sizeof(g_mock_og_tkhd));
    zvp_opengate_platform_ops_t ops = {
        .phys_read = mock_og_phys_read,
        .phys_write = mock_og_phys_write
    };
    zvp_opengate_ctx_t ctx;
    zvp_opengate_init(&ctx, &ops);
    assert(!zvp_opengate_is_enabled(&ctx));

    /* 1. 旧配置 1/2/3 与越界值自动归零回归测试（仅保留 0 / 4 / 5 布局兼容） */
    assert(zvp_opengate_sanitize_mode(0u) == ZVP_OPENGATE_MODE_OFF);
    assert(zvp_opengate_sanitize_mode(1u) == ZVP_OPENGATE_MODE_OFF);
    assert(zvp_opengate_sanitize_mode(2u) == ZVP_OPENGATE_MODE_OFF);
    assert(zvp_opengate_sanitize_mode(3u) == ZVP_OPENGATE_MODE_OFF);
    assert(zvp_opengate_sanitize_mode(4u) == ZVP_OPENGATE_MODE_OG32_24P);
    assert(zvp_opengate_sanitize_mode(5u) == ZVP_OPENGATE_MODE_OG32_30P);
    assert(zvp_opengate_sanitize_mode(6u) == ZVP_OPENGATE_MODE_OFF);
    assert(zvp_opengate_sanitize_mode(255u) == ZVP_OPENGATE_MODE_OFF);

    /* 已废弃的 1/2/3 与非法枚举值必须在写入前直接拒绝 */
    assert(zvp_opengate_set_mode(&ctx, (zvp_opengate_mode_t)1) < 0);
    assert(zvp_opengate_set_mode(&ctx, (zvp_opengate_mode_t)2) < 0);
    assert(zvp_opengate_set_mode(&ctx, (zvp_opengate_mode_t)3) < 0);
    assert(zvp_opengate_set_mode(&ctx, ZVP_OPENGATE_MODE_COUNT) < 0);
    assert(g_mock_og.write_calls == 0u);
    assert(!zvp_opengate_is_enabled(&ctx));

    /* 2. ORIL 头不匹配必须拒绝任何写入 */
    g_mock_og.oril_hdr[0xB8] ^= 0x11u;
    assert(zvp_opengate_set_mode(&ctx, ZVP_OPENGATE_MODE_OG32_24P) < 0);
    assert(ctx.last_err == ZVP_OPENGATE_ERR_ORIL_HDR);
    assert(g_mock_og.write_calls == 0u);
    mock_og_reset();

    /* 3. preflight 发现异常字节时必须零写入拒绝 */
    g_mock_og.site_buf[2][0] = 0xAAu;
    assert(zvp_opengate_set_mode(&ctx, ZVP_OPENGATE_MODE_OG32_24P) < 0);
    assert(ctx.last_err == ZVP_OPENGATE_ERR_PREFLIGHT);
    assert(ctx.last_err_site == 2);
    assert(g_mock_og.write_calls == 0u);

    /* 4. 开启 OpenGate 3:2 24p：写入 Mode10(13) + Timing24p(4) + SyncRC32(1) + LCD(2) + SPS SAR(6) = 26 处 */
    mock_og_reset();
    assert(zvp_opengate_set_mode(&ctx, ZVP_OPENGATE_MODE_OG32_24P) == 0);
    assert(zvp_opengate_is_enabled(&ctx));
    assert(ctx.mode == ZVP_OPENGATE_MODE_OG32_24P);
    assert(ctx.last_written == 26u);
    for (uint32_t i = 0u; i < cnt; i++) {
        assert(memcmp(g_mock_og.site_buf[i], sites[i].patched, sites[i].len) == 0);
    }

    /* 5. 从 OpenGate 3:2 24p 切至 25/30p：仅恢复 Timing24p(4)，其余保持 */
    assert(zvp_opengate_set_mode(&ctx, ZVP_OPENGATE_MODE_OG32_30P) == 0);
    assert(ctx.mode == ZVP_OPENGATE_MODE_OG32_30P);
    assert(ctx.last_written == 4u);
    for (uint32_t i = 0u; i < cnt; i++) {
        bool active = (sites[i].group == ZVP_OPENGATE_GRP_MODE10 ||
                       sites[i].group == ZVP_OPENGATE_GRP_SYNCRC32 ||
                       sites[i].group == ZVP_OPENGATE_GRP_LCD_DESQ ||
                       sites[i].group == ZVP_OPENGATE_GRP_SPS_SAR32);
        const uint8_t *exp = active ? sites[i].patched : sites[i].stock;
        assert(memcmp(g_mock_og.site_buf[i], exp, sites[i].len) == 0);
    }

    /* 6. 写失败精确回滚至前一个有效状态 (OpenGate 3:2 25/30p) */
    g_mock_og.fail_write_site = 14; /* 位于 Group C (TIMING24P: 13..16) */
    assert(zvp_opengate_set_mode(&ctx, ZVP_OPENGATE_MODE_OG32_24P) < 0);
    assert(ctx.last_err == ZVP_OPENGATE_ERR_WRITE_ROLLED);
    assert(ctx.last_err_site == 14);
    assert(ctx.mode == ZVP_OPENGATE_MODE_OG32_30P);
    for (uint32_t i = 0u; i < cnt; i++) {
        const uint8_t *exp = (sites[i].group == ZVP_OPENGATE_GRP_TIMING24P) ? sites[i].stock : sites[i].patched;
        assert(memcmp(g_mock_og.site_buf[i], exp, sites[i].len) == 0);
    }

    /* 7. shutdown 完整还原全部位点回原厂，且写失败时返回负值并可重试还原 */
    g_mock_og.fail_write_site = -1;
    assert(zvp_opengate_shutdown(&ctx) == 0);
    assert(!zvp_opengate_is_enabled(&ctx));
    assert(ctx.last_err == ZVP_OPENGATE_ERR_NONE);
    assert(ctx.last_written == 22u);
    for (uint32_t i = 0u; i < cnt; i++) {
        assert(memcmp(g_mock_og.site_buf[i], sites[i].stock, sites[i].len) == 0);
    }

    assert(zvp_opengate_set_mode(&ctx, ZVP_OPENGATE_MODE_OG32_24P) == 0);
    assert(ctx.last_written == 26u);
    g_mock_og.fail_write_site = 1;
    assert(zvp_opengate_shutdown(&ctx) < 0);
    assert(ctx.last_err == ZVP_OPENGATE_ERR_WRITE_ROLLED);
    g_mock_og.fail_write_site = -1;
    assert(zvp_opengate_shutdown(&ctx) == 0);
    assert(ctx.last_written == 26u);

    /* 8. libmpr.so tkhd 3:2 DAR (1920x1080 -> 1920x1280) 钩子与纯逻辑判定测试 */
    assert(!zvp_opengate_should_rewrite_tkhd_dar(ZVP_OPENGATE_MODE_OFF, 0u,
                                                 ZVP_OPENGATE_FP16_1920, ZVP_OPENGATE_FP16_1080, false));
    assert(zvp_opengate_should_rewrite_tkhd_dar(ZVP_OPENGATE_MODE_OG32_30P, 0u,
                                                ZVP_OPENGATE_FP16_1920, ZVP_OPENGATE_FP16_1080, false));
    assert(zvp_opengate_should_rewrite_tkhd_dar(ZVP_OPENGATE_MODE_OG32_24P, 1u,
                                                ZVP_OPENGATE_FP16_1920, ZVP_OPENGATE_FP16_1080, false));
    assert(!zvp_opengate_should_rewrite_tkhd_dar(ZVP_OPENGATE_MODE_OG32_30P, 2u,
                                                 ZVP_OPENGATE_FP16_1920, ZVP_OPENGATE_FP16_1080, false));
    assert(!zvp_opengate_should_rewrite_tkhd_dar(ZVP_OPENGATE_MODE_OG32_30P, 0u,
                                                 0u, 0u, false));
    assert(!zvp_opengate_should_rewrite_tkhd_dar(ZVP_OPENGATE_MODE_OG32_30P, 0u,
                                                 ZVP_OPENGATE_FP16_1920, ZVP_OPENGATE_FP16_1080, true));

    static const uint8_t stock_tkhd_prolog[8] = {
        0x2Du, 0xE9u, 0xF0u, 0x4Fu, 0xB7u, 0xB0u, 0x04u, 0xAFu
    };
    memset(&g_mock_og_tkhd, 0, sizeof(g_mock_og_tkhd));
    g_mock_og_tkhd.fake_base = 0x07100000u;
    memcpy(g_mock_og_tkhd.prologue, stock_tkhd_prolog, 8u);
    zvp_opengate_host_set_tkhd_cb(mock_og_orig_tkhd_ser, &g_mock_og_tkhd.resume_slot);

    zvp_opengate_platform_ops_t full_ops = {
        .phys_read        = mock_og_phys_read,
        .phys_write       = mock_og_phys_write,
        .find_module_base = mock_og_find_base,
        .read_mem         = mock_og_read_mem,
        .write_mem        = mock_og_write_mem,
        .is_bypassed      = mock_og_is_bypassed,
        .log_msg          = NULL
    };

    /* 序言不匹配必须拒绝挂载 */
    g_mock_og_tkhd.prologue[0] ^= 0xFFu;
    zvp_opengate_init(&ctx, &full_ops);
    assert(!ctx.tkhd_hook_installed);

    /* 序言匹配时挂载成功并填入正确恢复地址 */
    memcpy(g_mock_og_tkhd.prologue, stock_tkhd_prolog, 8u);
    assert(zvp_opengate_ensure_tkhd_hook(&ctx) == 0);
    assert(ctx.tkhd_hook_installed);
    assert(*g_mock_og_tkhd.resume_slot ==
           ((uint32_t)(g_mock_og_tkhd.fake_base + ZVP_OPENGATE_LIBMPR_TKHD_OFF + 8u) | 1u));

    /* OFF 态调用透传 1920x1080 不改写 */
    uint8_t desc[0x68];
    memset(desc, 0, sizeof(desc));
    desc[0] = 0u;
    mock_og_wr32(desc + ZVP_OPENGATE_TKHD_DESC_W_OFF, ZVP_OPENGATE_FP16_1920);
    mock_og_wr32(desc + ZVP_OPENGATE_TKHD_DESC_H_OFF, ZVP_OPENGATE_FP16_1080);
    assert(zvp_opengate_hook_tkhd_ser(0u, 0u, 0u, 0u, desc, 0u, 0u) == 0u);
    assert(g_mock_og_tkhd.seen_w == ZVP_OPENGATE_FP16_1920);
    assert(g_mock_og_tkhd.seen_h == ZVP_OPENGATE_FP16_1080);
    assert(ctx.tkhd_hook_rewrites == 0u);

    /* 开启 OpenGate 3:2 后：调用期间改写为 1920x1280，返回后恢复原 desc+0x60 */
    assert(zvp_opengate_set_mode(&ctx, ZVP_OPENGATE_MODE_OG32_30P) == 0);
    assert(zvp_opengate_hook_tkhd_ser(0u, 0u, 0u, 0u, desc, 0u, 0u) == 0u);
    assert(g_mock_og_tkhd.seen_w == ZVP_OPENGATE_FP16_1920);
    assert(g_mock_og_tkhd.seen_h == ZVP_OPENGATE_FP16_1280);
    assert(ctx.tkhd_hook_rewrites == 1u);
    assert(desc[ZVP_OPENGATE_TKHD_DESC_H_OFF + 2u] == 0x38u &&
           desc[ZVP_OPENGATE_TKHD_DESC_H_OFF + 3u] == 0x04u);

    /* 音轨/元数据轨 (0x0) 与 bypass 态不得改写 */
    uint8_t audio_desc[0x68];
    memset(audio_desc, 0, sizeof(audio_desc));
    assert(zvp_opengate_hook_tkhd_ser(0u, 0u, 0u, 0u, audio_desc, 0u, 0u) == 0u);
    assert(g_mock_og_tkhd.seen_w == 0u && g_mock_og_tkhd.seen_h == 0u);
    assert(ctx.tkhd_hook_rewrites == 1u);

    g_mock_og_tkhd.bypassed = true;
    assert(zvp_opengate_hook_tkhd_ser(0u, 0u, 0u, 0u, desc, 0u, 0u) == 0u);
    assert(g_mock_og_tkhd.seen_h == ZVP_OPENGATE_FP16_1080);
    assert(ctx.tkhd_hook_rewrites == 1u);

    /* 卸载钩子完整还原原厂 8 字节序言 */
    assert(zvp_opengate_shutdown(&ctx) == 0);
    zvp_opengate_uninstall_tkhd_hook(&ctx);
    assert(!ctx.tkhd_hook_installed);
    assert(memcmp(g_mock_og_tkhd.prologue, stock_tkhd_prolog, 8u) == 0);

    /* 9. Issue #47 试运行熔断标志判定测试 */
    assert(!zvp_hires_trial_should_downgrade(0u, ZVP_HIRES_MODE_HD_8B_420_100M, ZVP_OPENGATE_MODE_OG32_30P));
    assert(!zvp_hires_trial_should_downgrade(ZVP_HIRES_TRIAL_FLAG_PENDING, ZVP_HIRES_MODE_OFF, ZVP_OPENGATE_MODE_OFF));
    assert(zvp_hires_trial_should_downgrade(ZVP_HIRES_TRIAL_FLAG_PENDING, ZVP_HIRES_MODE_OFF, ZVP_OPENGATE_MODE_OG32_30P));
    assert(zvp_hires_trial_should_downgrade(ZVP_HIRES_TRIAL_FLAG_PENDING, ZVP_HIRES_MODE_49K_150M, ZVP_OPENGATE_MODE_OFF));
}
#endif /* ZVP_FEAT_HIRES */

#if ZVP_FEAT_LUT
static void test_lut_favorites_and_v3_migration(void)
{
    reset_mock_lut_hw_and_disk();
    zvp_lut_platform_ops_t ops;
    init_default_lut_ops(&ops);

    zvp_lut_ctx_t ctx;
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(ctx.num_slots > 12u);
    assert(zvp_lut_favorite_count(&ctx) == 0u);
    assert(!zvp_lut_is_favorite(&ctx, 0u));
    assert(!zvp_lut_is_favorite(&ctx, ctx.num_slots));

    bool fav_out = false;
    assert(zvp_lut_toggle_favorite(&ctx, 0u, &fav_out) == -EINVAL);
    assert(zvp_lut_toggle_favorite(&ctx, ctx.num_slots, &fav_out) == -EINVAL);

    /* 1. 收藏两款滤镜并落盘 v4 配置 */
    assert(zvp_lut_toggle_favorite(&ctx, 3u, &fav_out) == 0 && fav_out);
    assert(zvp_lut_toggle_favorite(&ctx, 10u, &fav_out) == 0 && fav_out);
    assert(zvp_lut_is_favorite(&ctx, 3u) && zvp_lut_is_favorite(&ctx, 10u));
    assert(!zvp_lut_is_favorite(&ctx, 4u));
    assert(zvp_lut_favorite_count(&ctx) == 2u);
    assert(g_mock_lut_cfg_disk_len == sizeof(zvp_lut_cfg_disk_t));

    /* 2. 重载后收藏状态精准恢复 */
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(zvp_lut_favorite_count(&ctx) == 2u);
    assert(zvp_lut_is_favorite(&ctx, 3u) && zvp_lut_is_favorite(&ctx, 10u));

    /* 3. 取消收藏并再次验证持久化 */
    assert(zvp_lut_toggle_favorite(&ctx, 3u, &fav_out) == 0 && !fav_out);
    assert(zvp_lut_favorite_count(&ctx) == 1u);
    assert(!zvp_lut_is_favorite(&ctx, 3u) && zvp_lut_is_favorite(&ctx, 10u));

    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(zvp_lut_favorite_count(&ctx) == 1u);
    assert(zvp_lut_is_favorite(&ctx, 10u));

    /* 4. 兼容读取旧版 v3 配置文件并无缝迁移到 v4 */
    zvp_lut_cfg_disk_v3_t v3;
    memset(&v3, 0, sizeof(v3));
    v3.magic = ZVP_LUT_CFG_MAGIC;
    v3.version = ZVP_LUT_CFG_VERSION_V3;
    memcpy(v3.selected_id, ctx.look_ids[5], ZVP_LUT_ID_BYTES);
    memcpy(v3.looks[0].id, ctx.look_ids[5], ZVP_LUT_ID_BYTES);
    v3.looks[0].adjust = ctx.default_adjust[5];
    v3.sharpness[0] = 2;
    v3.grain[0] = 3u;
    v3.soft[0] = 1u;
    v3.crc32 = zvp_lut_crc32(&v3, sizeof(v3) - sizeof(v3.crc32));
    memcpy(g_mock_lut_cfg_disk, &v3, sizeof(v3));
    g_mock_lut_cfg_disk_len = sizeof(v3);

    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(ctx.active_sel == 5u);
    assert(ctx.sharpness[5] == 2 && ctx.grain[5] == 3u && ctx.soft[5] == 1u);
    assert(zvp_lut_favorite_count(&ctx) == 0u);

    /* 5. 安全复位应彻底清空收藏 */
    assert(zvp_lut_toggle_favorite(&ctx, 5u, &fav_out) == 0 && fav_out);
    assert(zvp_lut_favorite_count(&ctx) == 1u);
    assert(zvp_lut_full_reset(&ctx) == 0);
    assert(zvp_lut_favorite_count(&ctx) == 0u);
    assert(!zvp_lut_is_favorite(&ctx, 5u));
}


static void test_lut_negative_contrast_curve(void)
{
    zvp_lut_slot_packet_t base;
    zvp_lut_fill_stock_packet(&base);

    /* 1. 默认 / 零点恒等性 */
    {
        zvp_lut_adjust_t zero_adj = { .strength10 = 10u };
        zvp_lut_slot_packet_t out;
        zvp_lut_apply_adjust_to_packet(&base, zero_adj, &out);
        for (uint32_t i = 0u; i < 96u; i++) {
            assert(out.ec_sub0_y96[i] == base.ec_sub0_y96[i]);
            assert(out.ec_sub1_y96[i] == base.ec_sub1_y96[i]);
        }
    }

    /* 2. 暗部与高光端区保护 + 中调降反差效果（原厂 sub1 曲线） */
    zvp_lut_slot_packet_t neg9_pkt, neg5_pkt, pos9_pkt;
    zvp_lut_adjust_t a_neg9 = { .contrast = -9, .strength10 = 10u };
    zvp_lut_adjust_t a_neg5 = { .contrast = -5, .strength10 = 10u };
    zvp_lut_adjust_t a_pos9 = { .contrast =  9, .strength10 = 10u };
    zvp_lut_apply_adjust_to_packet(&base, a_neg9, &neg9_pkt);
    zvp_lut_apply_adjust_to_packet(&base, a_neg5, &neg5_pkt);
    zvp_lut_apply_adjust_to_packet(&base, a_pos9, &pos9_pkt);

    assert(neg9_pkt.ec_sub1_y96[0] >= base.ec_sub1_y96[0] && neg9_pkt.ec_sub1_y96[0] < 1050u);
    assert(neg9_pkt.ec_sub1_y96[2] < 3500u);
    assert(neg9_pkt.ec_sub1_y96[75] > 63500u);

    uint32_t span_neg9 = neg9_pkt.ec_sub1_y96[60] - neg9_pkt.ec_sub1_y96[20];
    uint32_t span_neg5 = neg5_pkt.ec_sub1_y96[60] - neg5_pkt.ec_sub1_y96[20];
    uint32_t span_base = base.ec_sub1_y96[60] - base.ec_sub1_y96[20];
    uint32_t span_pos9 = pos9_pkt.ec_sub1_y96[60] - pos9_pkt.ec_sub1_y96[20];
    assert(span_neg9 < span_neg5 && span_neg5 < span_base && span_base < span_pos9);
    assert(neg9_pkt.ec_sub1_y96[20] > base.ec_sub1_y96[20]);
    assert(neg9_pkt.ec_sub1_y96[60] < base.ec_sub1_y96[60]);

    /* 3. 正对比度保持不变 */
    assert(pos9_pkt.ec_sub1_y96[20] < base.ec_sub1_y96[20]);
    assert(pos9_pkt.ec_sub1_y96[60] > base.ec_sub1_y96[60]);

    /* 4. 全档位单调性与极端多参数组合无硬削平平台 */
    for (int c = -9; c <= 9; c++) {
        zvp_lut_adjust_t adj = { .contrast = (int8_t)c, .strength10 = 10u };
        zvp_lut_slot_packet_t pkt;
        zvp_lut_apply_adjust_to_packet(&base, adj, &pkt);
        for (uint32_t i = 0u; i < 96u; i++) {
            assert(pkt.ec_sub0_y96[i] <= 65500u && pkt.ec_sub1_y96[i] <= 65500u);
            if (i > 0u) {
                assert(pkt.ec_sub0_y96[i] >= pkt.ec_sub0_y96[i - 1u]);
                assert(pkt.ec_sub1_y96[i] >= pkt.ec_sub1_y96[i - 1u]);
            }
        }
    }

    {
        zvp_lut_slot_packet_t lin_pkt, ext_out;
        zvp_lut_fill_stock_packet(&lin_pkt);
        for (uint32_t i = 0u; i < 96u; i++) {
            lin_pkt.ec_sub1_y96[i] = (i * 65500u) / 95u;
        }
        zvp_lut_adjust_t ext_adj = { .contrast = -9, .highlights = -9, .shadows = 9, .strength10 = 10u };
        zvp_lut_apply_adjust_to_packet(&lin_pkt, ext_adj, &ext_out);
        assert(ext_out.ec_sub1_y96[0] == 0u);
        assert(ext_out.ec_sub1_y96[95] == 65500u);
        for (uint32_t i = 1u; i < 96u; i++) {
            assert(ext_out.ec_sub1_y96[i] > ext_out.ec_sub1_y96[i - 1u]);
        }
    }
}

static void test_lut_strength_blend_coef8_sat_wb_split_v4_migration(void)
{
    /* 1. 二.1: <=100% 强度优先走硬件 lut_blend_y/c (保留 7-bit 网格无量化损失)，>100% 缩放网格 */
    zvp_lut_slot_packet_t base, out5, out1;
    zvp_lut_fill_stock_packet(&base);
    for (uint32_t i = 0u; i < ZVP_COLOR_LUT3D_ENTRIES; i++) {
        base.grid1620[i] = (((uint32_t)(-5) & 0x7Fu) << 16) |
                           (((uint32_t)9 & 0x7Fu) << 8) |
                           ((uint32_t)(-7) & 0x7Fu);
    }
    base.lut_blend_y = 32u;
    base.lut_blend_c = 28u;

    zvp_lut_adjust_t a5 = { .strength10 = 5u };
    zvp_lut_apply_adjust_ext_to_packet(&base, a5, NULL, &out5);
    assert(memcmp(out5.grid1620, base.grid1620, sizeof(base.grid1620)) == 0);
    assert(out5.lut_blend_y == 16u);
    assert(out5.lut_blend_c == 14u);

    zvp_lut_adjust_t a1 = { .strength10 = 1u };
    zvp_lut_apply_adjust_ext_to_packet(&base, a1, NULL, &out1);
    assert(memcmp(out1.grid1620, base.grid1620, sizeof(base.grid1620)) == 0);
    assert(out1.lut_blend_y >= 1u && out1.lut_blend_c >= 1u);

    /* 2. 二.2: 饱和度改走 YCbCr 8-Coef，保 3x3 矩阵不动，同时联动 dyn_sat_mul_q10 与低饱和 lut_blend_c */
    zvp_lut_slot_packet_t out_sat_hi, out_sat_lo;
    zvp_lut_adjust_t a_sat_hi = { .saturation = 5, .strength10 = 10u };
    zvp_lut_adjust_t a_sat_lo = { .saturation = -5, .strength10 = 10u };
    zvp_lut_apply_adjust_ext_to_packet(&base, a_sat_hi, NULL, &out_sat_hi);
    assert(memcmp(out_sat_hi.photo_matrix, base.photo_matrix, sizeof(base.photo_matrix)) == 0);
    assert(memcmp(out_sat_hi.live_matrix, base.live_matrix, sizeof(base.live_matrix)) == 0);
    assert(out_sat_hi.photo_coef[4] > base.photo_coef[4] && out_sat_hi.live_coef[7] > base.live_coef[7]);
    assert(out_sat_hi.dyn_sat_mul_q10 > base.dyn_sat_mul_q10);

    zvp_lut_apply_adjust_ext_to_packet(&base, a_sat_lo, NULL, &out_sat_lo);
    assert(memcmp(out_sat_lo.photo_matrix, base.photo_matrix, sizeof(base.photo_matrix)) == 0);
    assert(out_sat_lo.photo_coef[4] < base.photo_coef[4]);
    assert(out_sat_lo.lut_blend_c < base.lut_blend_c && out_sat_lo.lut_blend_c >= 1u);
    assert(out_sat_lo.dyn_sat_mul_q10 < base.dyn_sat_mul_q10);

#if ZVP_FEAT_PALETTE
    /* 调色盘负对比度（STYLE ny > 0）4v(1-v) 端区防起雾保护 */
    zvp_palette_ctx_t pal;
    zvp_palette_init(&pal);
    zvp_palette_set_enabled(&pal, true);
    zvp_palette_set_coords(&pal, ZVP_PALETTE_MODE_STYLE, 0, 80);
    zvp_lut_slot_packet_t lin_base, pal_out;
    zvp_lut_fill_stock_packet(&lin_base);
    for (uint32_t i = 0u; i < 96u; i++) {
        lin_base.ec_sub1_y96[i] = (i * 65500u) / 95u;
    }
    zvp_palette_compose_packet(&pal, &lin_base, &pal_out);
    assert(pal_out.ec_sub1_y96[0] == 0u);
    assert(pal_out.ec_sub1_y96[95] == 65500u);
#endif

    /* 3. 二.3: Per-Look WB Shift + Split-Toning (经 g_zvp_stock_lut3d_perm 置换写入) */
    zvp_lut_slot_packet_t zero_lut_base, ext_out;
    zvp_lut_fill_stock_packet(&zero_lut_base);
    memset(zero_lut_base.grid1620, 0, sizeof(zero_lut_base.grid1620));
    zvp_lut_ext_adjust_t ext = { .wb_ba = 5, .wb_gm = -3, .split_sh = -4, .split_hi = 4 };
    zvp_lut_adjust_t adj10 = { .strength10 = 10u };
    zvp_lut_apply_adjust_ext_to_packet(&zero_lut_base, adj10, &ext, &ext_out);
    assert(ext_out.photo_matrix[0] > 1024 && ext_out.photo_matrix[4] > 1024 && ext_out.photo_matrix[8] < 1024);
    assert(ext_out.live_matrix[0] == ext_out.photo_matrix[0]);

    uint16_t hw_sh1 = g_zvp_stock_lut3d_perm[1u * 81u + 4u * 9u + 4u];
    uint16_t hw_sh0 = g_zvp_stock_lut3d_perm[0u * 81u + 4u * 9u + 4u];
    uint16_t hw_hi3 = g_zvp_stock_lut3d_perm[3u * 81u + 4u * 9u + 4u];
    uint16_t hw_hi4 = g_zvp_stock_lut3d_perm[4u * 81u + 4u * 9u + 4u];
    int8_t sh1_cb = test_sext7(ext_out.grid1620[hw_sh1] >> 8);
    int8_t sh1_cr = test_sext7(ext_out.grid1620[hw_sh1]);
    int8_t sh0_cb = test_sext7(ext_out.grid1620[hw_sh0] >> 8);
    int8_t hi3_cb = test_sext7(ext_out.grid1620[hw_hi3] >> 8);
    int8_t hi3_cr = test_sext7(ext_out.grid1620[hw_hi3]);
    int8_t hi4_cb = test_sext7(ext_out.grid1620[hw_hi4] >> 8);
    assert(sh1_cb > 0 && sh1_cr < 0);
    assert(sh0_cb > 0 && sh0_cb < sh1_cb);
    assert(hi3_cb < 0 && hi3_cr > 0);
    assert(hi4_cb == 0);

    /* 4. zvp_color.cfg v4 -> v5 迁移 + 13 参数调节/取消回滚/重启持久化 */
    reset_mock_lut_hw_and_disk();
    zvp_lut_platform_ops_t ops;
    init_default_lut_ops(&ops);
    zvp_lut_ctx_t ctx;
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_load_bundle_and_cfg(&ctx) == 0);

    zvp_lut_cfg_disk_v4_t v4;
    memset(&v4, 0, sizeof(v4));
    v4.magic = ZVP_LUT_CFG_MAGIC;
    v4.version = ZVP_LUT_CFG_VERSION_V4;
    memcpy(v4.selected_id, ctx.look_ids[6], ZVP_LUT_ID_BYTES);
    memcpy(v4.looks[0].id, ctx.look_ids[6], ZVP_LUT_ID_BYTES);
    v4.looks[0].adjust = ctx.default_adjust[6];
    v4.looks[0].adjust.contrast = 3;
    v4.sharpness[0] = -2;
    memcpy(v4.looks[1].id, ctx.look_ids[7], ZVP_LUT_ID_BYTES);
    v4.looks[1].adjust = ctx.default_adjust[7];
    v4.sharpness[1] = ZVP_LUT_SHARPNESS_NATIVE;
    v4.favorite_count = 1u;
    memcpy(v4.favorite_ids[0], ctx.look_ids[6], ZVP_LUT_ID_BYTES);
    v4.crc32 = zvp_lut_crc32(&v4, sizeof(v4) - sizeof(v4.crc32));
    memcpy(g_mock_lut_cfg_disk, &v4, sizeof(v4));
    g_mock_lut_cfg_disk_len = sizeof(v4);

    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(ctx.active_sel == 6u);
    assert(ctx.adjust[6].contrast == 3 && ctx.sharpness[6] == -2);
    assert(ctx.sharpness[7] == 0);
    assert(ctx.ext_adjust[6].wb_ba == 0 && ctx.ext_adjust[6].split_hi == 0);
    assert(zvp_lut_is_favorite(&ctx, 6u));

    /* 验证新扩展参数边界、草稿回滚与 v5 持久化 */
    int cur = 0, lo = 0, hi = 0, zero = 0;
    bool bipolar = false;
    assert(zvp_lut_get_param_bounds(&ctx, ZVP_LUT_PARAM_WB_BA, &cur, &lo, &hi, &zero, &bipolar) == 0);
    assert(lo == -5 && hi == 5 && zero == 0 && bipolar && cur == 0);
    assert(zvp_lut_begin_fine_tune(&ctx, 6u) == 0);
    assert(zvp_lut_adjust_param_step(&ctx, ZVP_LUT_PARAM_WB_BA, 4) == 0);
    assert(zvp_lut_adjust_param_step(&ctx, ZVP_LUT_PARAM_SPLIT_SH, -3) == 0);
    assert(ctx.ext_adjust[6].wb_ba == 4 && ctx.ext_adjust[6].split_sh == -3);
    assert(zvp_lut_slot_is_modified(&ctx, 6u));
    assert(zvp_lut_cancel_fine_tune(&ctx) == 0);
    assert(ctx.ext_adjust[6].wb_ba == 0 && ctx.ext_adjust[6].split_sh == 0);

    assert(zvp_lut_begin_fine_tune(&ctx, 6u) == 0);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_WB_GM, -4) == 0);
    assert(zvp_lut_set_param_value(&ctx, ZVP_LUT_PARAM_SPLIT_HI, 5) == 0);
    assert(zvp_lut_commit_fine_tune(&ctx) == 0);
    assert(g_mock_lut_cfg_disk_len == sizeof(zvp_lut_cfg_disk_t));

    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(ctx.ext_adjust[6].wb_gm == -4 && ctx.ext_adjust[6].split_hi == 5);

    /* 验证 v5 (64槽) -> v6 (72槽) 配置平滑迁移，保留收藏、锐度与扩展微调不丢失 */
    zvp_lut_cfg_disk_v5_t v5;
    memset(&v5, 0, sizeof(v5));
    v5.magic = ZVP_LUT_CFG_MAGIC;
    v5.version = ZVP_LUT_CFG_VERSION_V5;
    memcpy(v5.selected_id, ctx.look_ids[10], ZVP_LUT_ID_BYTES);
    memcpy(v5.looks[0].id, ctx.look_ids[10], ZVP_LUT_ID_BYTES);
    v5.looks[0].adjust = ctx.default_adjust[10];
    v5.looks[0].adjust.fade = 3;
    v5.sharpness[0] = -1;
    v5.grain[0] = 2u;
    v5.soft[0] = 1u;
    v5.favorite_count = 1u;
    memcpy(v5.favorite_ids[0], ctx.look_ids[10], ZVP_LUT_ID_BYTES);
    v5.ext_looks[0].wb_ba = 2;
    v5.ext_looks[0].split_hi = -3;
    v5.crc32 = zvp_lut_crc32(&v5, sizeof(v5) - sizeof(v5.crc32));
    memcpy(g_mock_lut_cfg_disk, &v5, sizeof(v5));
    g_mock_lut_cfg_disk_len = sizeof(v5);

    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(ctx.active_sel == 10u);
    assert(ctx.adjust[10].fade == 3 && ctx.sharpness[10] == -1);
    assert(ctx.grain[10] == 2u && ctx.soft[10] == 1u);
    assert(ctx.ext_adjust[10].wb_ba == 2 && ctx.ext_adjust[10].split_hi == -3);
    assert(zvp_lut_is_favorite(&ctx, 10u));
}

static void test_lut_p0_color_engine_upgrades(void)
{
    zvp_lut_slot_packet_t base, out;
    zvp_lut_fill_stock_packet(&base);

    /* 1. EC_Gamma 4096..8192 高光余量解锁：highlights=-9 时 sub1[79..94] 不再全为 65500 且全表严格单调递增 */
    {
        zvp_lut_adjust_t adj_hi = { .highlights = -9, .strength10 = 10u };
        zvp_lut_apply_adjust_ext_to_packet(&base, adj_hi, NULL, &out);
        for (uint32_t i = 79u; i <= 94u; i++) {
            assert(out.ec_sub1_y96[i] < 65500u);
        }
        assert(out.ec_sub1_y96[95] == 65500u);
        for (uint32_t i = 87u; i <= 94u; i++) {
            assert(out.ec_sub0_y96[i] < 65500u);
        }
        assert(out.ec_sub0_y96[95] == 65500u);
        for (uint32_t i = 1u; i < 96u; i++) {
            assert(out.ec_sub0_y96[i] > out.ec_sub0_y96[i - 1u]);
            assert(out.ec_sub1_y96[i] > out.ec_sub1_y96[i - 1u]);
        }

        /* highlights = -1, -2, -3 时严格满足 y_new[i] <= y_orig[i]（无中亮部鼓包提亮） */
        const int8_t mild_hs[3] = { -1, -2, -3 };
        for (uint32_t k = 0u; k < 3u; k++) {
            zvp_lut_slot_packet_t out_mild;
            zvp_lut_adjust_t adj_mild = { .highlights = mild_hs[k], .strength10 = 10u };
            zvp_lut_apply_adjust_ext_to_packet(&base, adj_mild, NULL, &out_mild);
            for (uint32_t i = 0u; i < 96u; i++) {
                assert(out_mild.ec_sub0_y96[i] <= base.ec_sub0_y96[i]);
                assert(out_mild.ec_sub1_y96[i] <= base.ec_sub1_y96[i]);
                if (i > 0u) {
                    assert(out_mild.ec_sub0_y96[i] >= out_mild.ec_sub0_y96[i - 1u]);
                    assert(out_mild.ec_sub1_y96[i] >= out_mild.ec_sub1_y96[i - 1u]);
                }
            }
        }

        /* highlights=+9 维持平滑提亮与单调不减 */
        zvp_lut_adjust_t adj_hi_pos = { .highlights = 9, .strength10 = 10u };
        zvp_lut_apply_adjust_ext_to_packet(&base, adj_hi_pos, NULL, &out);
        assert(out.ec_sub1_y96[60] >= base.ec_sub1_y96[60]);
        for (uint32_t i = 1u; i < 96u; i++) {
            assert(out.ec_sub0_y96[i] >= out.ec_sub0_y96[i - 1u] && out.ec_sub0_y96[i] <= 65500u);
            assert(out.ec_sub1_y96[i] >= out.ec_sub1_y96[i - 1u] && out.ec_sub1_y96[i] <= 65500u);
        }
    }

    /* 2. coef8[0..3] 统一 [-255, 255] 上下界：高饱和与高强度不再被 -127 提前截断 */
    {
        /* 原厂 k_stock_coef8_6500k[2] = -107，在 saturation=+9 (sat_mul=1.63) 时应约为 -174 */
        zvp_lut_adjust_t adj_sat = { .saturation = 9, .strength10 = 10u };
        zvp_lut_apply_adjust_ext_to_packet(&base, adj_sat, NULL, &out);
        assert(out.photo_coef[2] < -127 && out.photo_coef[2] >= -255);
        assert(out.live_coef[2]  < -127 && out.live_coef[2]  >= -255);

        /* strength10=20 插值负交叉项也应突破 -127 到达 [-255, -128] */
        zvp_lut_slot_packet_t neg_coef_base = base;
        neg_coef_base.photo_coef[2] = -160;
        neg_coef_base.live_coef[2]  = -160;
        zvp_lut_adjust_t adj_str = { .strength10 = 20u };
        zvp_lut_apply_adjust_ext_to_packet(&neg_coef_base, adj_str, NULL, &out);
        assert(out.photo_coef[2] == -213 && out.live_coef[2] == -213);
    }

    /* 3. strength10=20 超 100% 强度：3D LUT 大矢量 (dCb, dCr) 软膝保色相角不拐折 */
    {
        zvp_lut_slot_packet_t lut_src = base;
        memset(lut_src.grid1620, 0, sizeof(lut_src.grid1620));
        uint16_t hw_test = g_zvp_stock_lut3d_perm[2u * 81u + 6u * 9u + 5u];
        lut_src.grid1620[hw_test] = (((uint32_t)50 & 0x7Fu) << 16) |
                                    (((uint32_t)45 & 0x7Fu) << 8) |
                                    ((uint32_t)27 & 0x7Fu);
        zvp_lut_adjust_t adj_20 = { .strength10 = 20u };
        zvp_lut_apply_adjust_ext_to_packet(&lut_src, adj_20, NULL, &out);
        int8_t dy  = test_sext7(out.grid1620[hw_test] >> 16);
        int8_t dcb = test_sext7(out.grid1620[hw_test] >> 8);
        int8_t dcr = test_sext7(out.grid1620[hw_test]);
        assert(dy > 50 && dy <= 63);
        assert(dcb > 45 && dcb < 63 && dcr > 27 && dcr < 54);
        double ratio = (double)dcb / (double)dcr;
        double expect_ratio = 45.0 / 27.0;
        double diff = (ratio > expect_ratio) ? (ratio - expect_ratio) : (expect_ratio - ratio);
        assert(diff < 0.06);
    }

    /* 4. strength10=3 + split_sh=5 解耦：保持 lut_blend_c=32 完整生效且 iy=4 纯白层零染色 */
    {
        zvp_lut_slot_packet_t src_colored = base;
        memset(src_colored.grid1620, 0, sizeof(src_colored.grid1620));
        uint16_t hw_mid = g_zvp_stock_lut3d_perm[2u * 81u + 7u * 9u + 2u];
        src_colored.grid1620[hw_mid] = (((uint32_t)20 & 0x7Fu) << 16) |
                                       (((uint32_t)30 & 0x7Fu) << 8) |
                                       ((uint32_t)(-20) & 0x7Fu);
        src_colored.lut_blend_y = 32u;
        src_colored.lut_blend_c = 32u;

        zvp_lut_adjust_t adj_low = { .strength10 = 3u };
        zvp_lut_ext_adjust_t ext_split = { .split_sh = 5, .split_hi = -5 };
        zvp_lut_apply_adjust_ext_to_packet(&src_colored, adj_low, &ext_split, &out);
        assert(out.lut_blend_y == 32u && out.lut_blend_c == 32u);

        uint16_t hw_sh0 = g_zvp_stock_lut3d_perm[0u * 81u + 4u * 9u + 4u];
        uint16_t hw_sh1 = g_zvp_stock_lut3d_perm[1u * 81u + 4u * 9u + 4u];
        uint16_t hw_hi4 = g_zvp_stock_lut3d_perm[4u * 81u + 4u * 9u + 4u];
        int8_t sh1_cb = test_sext7(out.grid1620[hw_sh1] >> 8);
        int8_t sh1_cr = test_sext7(out.grid1620[hw_sh1]);
        int8_t hi4_cb = test_sext7(out.grid1620[hw_hi4] >> 8);
        int8_t hi4_cr = test_sext7(out.grid1620[hw_hi4]);
        assert(sh1_cb <= -10 && sh1_cr >= 11);
        assert(hi4_cb == 0 && hi4_cr == 0);

        /* fade=9 放开 iy=0 黑位染色上限；fade=0 保持 iy=0 极暗收敛 */
        zvp_lut_slot_packet_t out_fade9;
        zvp_lut_adjust_t adj_fade9 = { .fade = 9u, .strength10 = 3u };
        zvp_lut_apply_adjust_ext_to_packet(&src_colored, adj_fade9, &ext_split, &out_fade9);
        int8_t sh0_f0 = test_sext7(out.grid1620[hw_sh0] >> 8);
        int8_t sh0_f9 = test_sext7(out_fade9.grid1620[hw_sh0] >> 8);
        assert(-sh0_f0 >= 1 && -sh0_f0 <= 2);
        assert(-sh0_f9 > -sh0_f0);

        /* strength10=3 + highlights=-9 (非黑白)：bake_lut3d 必须保持 lut_blend_c==32 且高光去饱和完整生效 */
        zvp_lut_slot_packet_t out_low_hi;
        zvp_lut_adjust_t adj_low_hi = { .highlights = -9, .strength10 = 3u };
        zvp_lut_apply_adjust_ext_to_packet(&src_colored, adj_low_hi, NULL, &out_low_hi);
        assert(out_low_hi.lut_blend_y == 32u && out_low_hi.lut_blend_c == 32u);
        uint16_t hw_hi_sat_low = g_zvp_stock_lut3d_perm[4u * 81u + 8u * 9u + 4u];
        int8_t dcb_low_hi = test_sext7(out_low_hi.grid1620[hw_hi_sat_low] >> 8);
        assert(dcb_low_hi < 0 && (128.0 + (double)dcb_low_hi * 0.75) > 0.0);
    }

    /* 5. 非黑白耦合补偿 + 黑白滤镜在 contrast=+9, highlights=-9 下零彩色偏移 */
    {
        /* 5a. 非黑白滤镜正对比度抑制饱和 + 压高光柔和去饱和 (不反转符号) */
        zvp_lut_slot_packet_t out_color;
        zvp_lut_adjust_t adj_cc = { .contrast = 9, .highlights = -9, .strength10 = 10u };
        zvp_lut_apply_adjust_ext_to_packet(&base, adj_cc, NULL, &out_color);
        assert(out_color.photo_coef[4] < base.photo_coef[4]);
        uint16_t hw_hi_sat = g_zvp_stock_lut3d_perm[4u * 81u + 8u * 9u + 4u]; /* iy=4, icb=8 (Cb=+128), icr=4 */
        uint16_t hw_hi_gray = g_zvp_stock_lut3d_perm[4u * 81u + 4u * 9u + 4u];
        int8_t sat_dcb = test_sext7(out_color.grid1620[hw_hi_sat] >> 8);
        int8_t sat_dcr = test_sext7(out_color.grid1620[hw_hi_sat]);
        int8_t gray_dcb = test_sext7(out_color.grid1620[hw_hi_gray] >> 8);
        int8_t gray_dcr = test_sext7(out_color.grid1620[hw_hi_gray]);
        assert(sat_dcb < 0 && sat_dcr == 0);
        assert((128.0 + (double)sat_dcb * 0.75) > 0.0);
        assert(gray_dcb == 0 && gray_dcr == 0);

        /* 5b. 黑白滤镜在 contrast=+9, highlights=-9 下绝对保持中性零色彩偏移 */
        zvp_lut_slot_packet_t mono_src = base;
        for (uint32_t r = 0u; r < 3u; r++) {
            mono_src.photo_matrix[r * 3u + 0u] = 306;
            mono_src.photo_matrix[r * 3u + 1u] = 601;
            mono_src.photo_matrix[r * 3u + 2u] = 117;
            mono_src.live_matrix[r * 3u + 0u]  = 306;
            mono_src.live_matrix[r * 3u + 1u]  = 601;
            mono_src.live_matrix[r * 3u + 2u]  = 117;
        }
        memset(mono_src.grid1620, 0, sizeof(mono_src.grid1620));
        zvp_lut_slot_packet_t mono_out;
        zvp_lut_apply_adjust_ext_to_packet(&mono_src, adj_cc, NULL, &mono_out);
        assert(memcmp(mono_out.photo_matrix, mono_src.photo_matrix, sizeof(mono_src.photo_matrix)) == 0);
        assert(memcmp(mono_out.photo_coef, mono_src.photo_coef, sizeof(mono_src.photo_coef)) == 0);
        assert(memcmp(mono_out.live_coef, mono_src.live_coef, sizeof(mono_src.live_coef)) == 0);
        for (uint32_t i = 0u; i < ZVP_COLOR_LUT3D_ENTRIES; i++) {
            assert(test_sext7(mono_out.grid1620[i] >> 8) == 0);
            assert(test_sext7(mono_out.grid1620[i]) == 0);
        }
    }
}

static void wr_le16s_test(uint8_t *p, int16_t v)
{
    uint16_t u = (uint16_t)v;
    p[0] = (uint8_t)(u & 0xFFu);
    p[1] = (uint8_t)((u >> 8) & 0xFFu);
}

static double fabs_test(double v)
{
    return (v < 0.0) ? -v : v;
}

static void test_lut_p1_orthogonality_and_adaptive_dyn_coef(void)
{
    assert(sizeof(zvp_color_bank_t) == 2640u);
    assert(sizeof(zvp_color_shm_t) <= ZVP_COLOR_SHM_SIZE);
    assert(offsetof(zvp_color_bank_t, lut_bypass_hi) == 83u);

    /* 1. T_mat 共轭中性态恒等性：M_srgb=I 时 M_hw=I 零漂移 */
    {
        const double id_srgb[3][3] = {
            { 1.0, 0.0, 0.0 },
            { 0.0, 1.0, 0.0 },
            { 0.0, 0.0, 1.0 },
        };
        double hw_id[3][3];
        zvp_lut_srgb_to_hw_matrix3x3(id_srgb, hw_id);
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                double expect = (r == c) ? 1.0 : 0.0;
                assert(fabs_test(hw_id[r][c] - expect) < 1e-12);
            }
        }
        int16_t qmat[9] = { 1024, 0, 0, 0, 1024, 0, 0, 0, 1024 };
        zvp_lut_conjugate_srgb_left_mul_q10(id_srgb, qmat);
        assert(qmat[0] == 1024 && qmat[4] == 1024 && qmat[8] == 1024);
        assert(qmat[1] == 0 && qmat[2] == 0 && qmat[3] == 0 &&
               qmat[5] == 0 && qmat[6] == 0 && qmat[7] == 0);
    }

    /* 2. WB (wb_ba 单独调节) 与调色盘冷暖轴在 T * M_hw * T^{-1} 下三通道严格正交无蓝->绿串色 */
    {
        zvp_lut_slot_packet_t base, wb_out;
        zvp_lut_fill_stock_packet(&base);
        zvp_lut_ext_adjust_t ext_ba = { .wb_ba = 9 };
        zvp_lut_adjust_t adj10 = { .strength10 = 10u };
        zvp_lut_apply_adjust_ext_to_packet(&base, adj10, &ext_ba, &wb_out);

        double hw_wb[3][3], srgb_wb[3][3];
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                hw_wb[r][c] = (double)wb_out.photo_matrix[r * 3 + c] / 1024.0;
            }
        }
        zvp_lut_hw_to_srgb_matrix3x3(hw_wb, srgb_wb);
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                if (r != c) {
                    assert(fabs_test(srgb_wb[r][c]) < 2.5e-3);
                }
            }
        }
        assert(srgb_wb[0][0] > 1.0 && srgb_wb[2][2] < 1.0);
        assert(srgb_wb[1][1] > 0.85 && srgb_wb[1][1] < 1.10);
        /* 仅调 WB-BA 时蓝->绿与绿->蓝串色在等效 sRGB 空间几乎为零 */
        assert(fabs_test(srgb_wb[1][2]) < 2.5e-3 && fabs_test(srgb_wb[2][1]) < 2.5e-3);

#if ZVP_FEAT_PALETTE
        /* 调色盘纯冷暖轴 (style_x=0 避免降饱和混合，wb_x=90, wb_y=0) 同理正交 */
        zvp_palette_ctx_t pal;
        zvp_palette_init(&pal);
        zvp_palette_set_enabled(&pal, true);
        zvp_palette_set_coords(&pal, ZVP_PALETTE_MODE_STYLE, 0, 0);
        zvp_palette_set_coords(&pal, ZVP_PALETTE_MODE_WB, 90, 0);
        zvp_lut_slot_packet_t pal_out;
        zvp_palette_compose_packet(&pal, &base, &pal_out);
        double hw_pal[3][3], srgb_pal[3][3];
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                hw_pal[r][c] = (double)pal_out.photo_matrix[r * 3 + c] / 1024.0;
            }
        }
        zvp_lut_hw_to_srgb_matrix3x3(hw_pal, srgb_pal);
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                if (r != c) {
                    assert(fabs_test(srgb_pal[r][c]) < 2.5e-3);
                }
            }
        }
        assert(srgb_pal[0][0] > 1.0 && srgb_pal[2][2] < 1.0);
#endif
    }

    /* 3. 24-Coef 分象限比例自适应 + lut_bypass_hi 从 ZPLOOK01 到 SHM Bank 完整透传 */
    {
        reset_mock_lut_hw_and_disk();
        zvp_lut_platform_ops_t ops;
        init_default_lut_ops(&ops);
        zvp_lut_ctx_t ctx;
        zvp_lut_init(&ctx, &ops);
        assert(zvp_lut_boot_activate(&ctx) == 0);

        /* 基于默认内嵌包首条构造 1-look v1 ZPLOOK01：低饱和胶片 + 非对称象限 + lut_bypass_hi=0x07 */
        static uint8_t test_bundle[ZVP_LUT_BUNDLE_HEADER + ZVP_LUT_BUNDLE_ENTRY + 4u];
        memcpy(test_bundle, g_zvp_zplook_default_blob, ZVP_LUT_BUNDLE_HEADER);
        wr_le32_test(test_bundle + 8u, 1u);
        wr_le32_test(test_bundle + 12u, 1u);
        wr_le32_test(test_bundle + 16u, ZVP_LUT_BUNDLE_ENTRY);
        uint8_t *e = test_bundle + ZVP_LUT_BUNDLE_HEADER;
        memcpy(e, g_zvp_zplook_default_blob + ZVP_LUT_BUNDLE_HEADER, 2600u);

        /* 构造低饱和胶片 8-Coef：交叉项约 0.4x，对角项分别为 ~0.40x / ~0.50x / ~1.60x / ~0.20x(触发下限 0.25) */
        const int16_t low_sat_coef[8] = { -12, -18, -43, 4, 38, 45, 226, 18 };
        for (uint32_t i = 0u; i < 8u; i++) {
            wr_le16s_test(e + 156u + i * 2u, low_sat_coef[i]);
            wr_le16s_test(e + 172u + i * 2u, low_sat_coef[i]);
        }
        e[191] = 0x07u; /* lut_bypass_hi */
        wr_le32_test(e + ZVP_LUT_BUNDLE_ENTRY - 4u, zvp_lut_crc32(e, ZVP_LUT_BUNDLE_ENTRY - 4u));
        wr_le32_test(test_bundle + sizeof(test_bundle) - 4u,
                     zvp_lut_crc32(test_bundle, sizeof(test_bundle) - 4u));

        assert(zvp_lut_hot_import_bytes(&ctx, test_bundle, sizeof(test_bundle), 1, false) == 0);
        zvp_lut_slot_packet_t pkt;
        assert(zvp_lut_get_base_slot_packet(&ctx, 1u, &pkt));
        assert((pkt.flags & ZVP_COLOR_FLAG_DYN_CHROMA) != 0u);
        assert(pkt.lut_bypass_hi == 0x07u);

        /* 检查 packet_to_bank 透传 lut_bypass_hi 至 SHM */
        zvp_color_shm_t shm;
        assert(ops.phys_read(ZVP_COLOR_SHM_PA, &shm, sizeof(shm)) == 0);
        const zvp_color_bank_t *bank = &shm.banks[shm.active_bank & 1u];
        assert(bank->lut_bypass_hi == 0x07u);

        /* 6500K 锚点还原精度必须 <= 1 LSB */
        const int16_t corr_6500k[8] = { -32, -32, -32, -32, 128, 128, 128, 128 };
        const uint16_t w_6500k[5]   = { 337u, 0u, 0u, 256u, 0u };
        int16_t out_6500[8] = { 0 };
        assert(zvp_lut_eval_dyn_coef8(&pkt, true, corr_6500k, w_6500k, out_6500) == 1u);
        for (uint32_t i = 0u; i < 8u; i++) {
            int32_t err = (int32_t)out_6500[i] - (int32_t)pkt.photo_coef[i];
            if (err < 0) err = -err;
            assert(err <= 1);
        }

        /* 校验 3200K / 8000K 温漂随各象限饱和度比例等比收敛：i=5 (0.50x) 小于 Standard，i=6 (1.60x) 大于 Standard */
        zvp_lut_slot_packet_t stock_pkt;
        zvp_lut_fill_stock_packet(&stock_pkt);
        const uint16_t w_3200k[5] = { 600u, 0u, 200u, 56u, 200u };
        const uint16_t w_8000k[5] = { 120u, 0u, 50u, 206u, 80u };
        int16_t pkt_3200[8], st_3200[8], pkt_8000[8], st_8000[8];
        assert(zvp_lut_eval_dyn_coef8(&pkt,       true, corr_6500k, w_3200k, pkt_3200) == 1u);
        assert(zvp_lut_eval_dyn_coef8(&stock_pkt, true, corr_6500k, w_3200k, st_3200)  == 1u);
        assert(zvp_lut_eval_dyn_coef8(&pkt,       true, corr_6500k, w_8000k, pkt_8000) == 1u);
        assert(zvp_lut_eval_dyn_coef8(&stock_pkt, true, corr_6500k, w_8000k, st_8000)  == 1u);

        int32_t swing_pkt_5 = (int32_t)pkt_3200[5] - (int32_t)pkt.photo_coef[5];
        int32_t swing_st_5  = (int32_t)st_3200[5]  - (int32_t)stock_pkt.photo_coef[5];
        int32_t swing_pkt_6 = (int32_t)pkt_8000[6] - (int32_t)pkt.photo_coef[6];
        int32_t swing_st_6  = (int32_t)st_8000[6]  - (int32_t)stock_pkt.photo_coef[6];
        if (swing_pkt_5 < 0) swing_pkt_5 = -swing_pkt_5;
        if (swing_st_5  < 0) swing_st_5  = -swing_st_5;
        if (swing_pkt_6 < 0) swing_pkt_6 = -swing_pkt_6;
        if (swing_st_6  < 0) swing_st_6  = -swing_st_6;
        assert(swing_pkt_5 < swing_st_5);
        assert(swing_pkt_6 > swing_st_6);

        /* r_cross 跟随对角饱和度均值 clamp(r_diag_mean, 0.75, 1.25)：
         * 该用例 ratio_diag = {0.40, 0.50, 1.60, 0.25} -> r_diag_mean = 0.6881 -> 触发下限 0.75 */
        assert(pkt.dyn_d1[0] == -15);
        /* i=7 下限 0.25：d2[7] = round(-11 * 0.25) = -3 */
        assert(pkt.dyn_d2[7] == -3);

        /* 4b. r_cross 回归防护：对角 ~1.0x 但交叉项极低的滤镜不得腰斩色温斜率；高低饱和度钳位在 [0.75, 1.25] */
        const int16_t low_cross_unit_diag[8] = { 0, 0, -5, 0, 95, 90, 141, 89 };
        for (uint32_t i = 0u; i < 8u; i++) {
            wr_le16s_test(e + 156u + i * 2u, low_cross_unit_diag[i]);
            wr_le16s_test(e + 172u + i * 2u, low_cross_unit_diag[i]);
        }
        wr_le32_test(e + ZVP_LUT_BUNDLE_ENTRY - 4u, zvp_lut_crc32(e, ZVP_LUT_BUNDLE_ENTRY - 4u));
        wr_le32_test(test_bundle + sizeof(test_bundle) - 4u,
                     zvp_lut_crc32(test_bundle, sizeof(test_bundle) - 4u));
        assert(zvp_lut_hot_import_bytes(&ctx, test_bundle, sizeof(test_bundle), 1, false) == 0);
        assert(zvp_lut_get_base_slot_packet(&ctx, 1u, &pkt));
        assert(pkt.dyn_d1[0] == -20 && pkt.dyn_d1[1] == 21 && pkt.dyn_d1[2] == -33 && pkt.dyn_d1[3] == 26);
        assert(pkt.dyn_d2[0] == -34 && pkt.dyn_d2[1] == 22 && pkt.dyn_d2[2] == -11 && pkt.dyn_d2[3] == -18);

        /* 超高饱和对角项 (ratio_diag 均触发 1.85 上限)：r_cross 封顶 1.25 */
        const int16_t high_sat_coef[8] = { -5, 0, -10, 0, 220, 220, 250, 220 };
        for (uint32_t i = 0u; i < 8u; i++) {
            wr_le16s_test(e + 156u + i * 2u, high_sat_coef[i]);
            wr_le16s_test(e + 172u + i * 2u, high_sat_coef[i]);
        }
        wr_le32_test(e + ZVP_LUT_BUNDLE_ENTRY - 4u, zvp_lut_crc32(e, ZVP_LUT_BUNDLE_ENTRY - 4u));
        wr_le32_test(test_bundle + sizeof(test_bundle) - 4u,
                     zvp_lut_crc32(test_bundle, sizeof(test_bundle) - 4u));
        assert(zvp_lut_hot_import_bytes(&ctx, test_bundle, sizeof(test_bundle), 1, false) == 0);
        assert(zvp_lut_get_base_slot_packet(&ctx, 1u, &pkt));
        assert(pkt.dyn_d1[0] == -25 && pkt.dyn_d2[0] == -43);
    }

    /* 5. ZPLOOK01 v2 混装包校验、热导入、自定义 24-Coef 透传与 ext_flags=0 回退 P1 */
    {
        reset_mock_lut_hw_and_disk();
        zvp_lut_platform_ops_t ops;
        init_default_lut_ops(&ops);
        static zvp_lut_ctx_t ctx;
        zvp_lut_init(&ctx, &ops);
        assert(zvp_lut_boot_activate(&ctx) == 0);

        static uint8_t v2_bundle[ZVP_LUT_BUNDLE_HEADER + 2u * ZVP_LUT_BUNDLE_ENTRY_V2 + 4u];
        memset(v2_bundle, 0, sizeof(v2_bundle));
        memcpy(v2_bundle, ZVP_LUT_BUNDLE_MAGIC, 8u);
        wr_le32_test(v2_bundle + 8u, 2u); /* version = 2 */
        wr_le32_test(v2_bundle + 12u, 2u);
        wr_le32_test(v2_bundle + 16u, ZVP_LUT_BUNDLE_ENTRY_V2);

        const uint32_t src_esz = rd_le32_test(g_zvp_zplook_default_blob + 16u);
        uint8_t *e0 = v2_bundle + ZVP_LUT_BUNDLE_HEADER;
        uint8_t *e1 = e0 + ZVP_LUT_BUNDLE_ENTRY_V2;
        memcpy(e0, g_zvp_zplook_default_blob + ZVP_LUT_BUNDLE_HEADER, 2600u);
        memcpy(e1, g_zvp_zplook_default_blob + ZVP_LUT_BUNDLE_HEADER + 1u * src_esz, 2600u);

        /* 条目 0：显式携带专属 24-Coef 参数 (ext_flags = 1) */
        const int16_t custom_d1[8]  = { -12, 18, -25, 19, 3, -15, -4, -2 };
        const int16_t custom_d2[8]  = { -28, 15, -9, -12, 14, -21, 5, -7 };
        const int16_t custom_ref[8] = { -48, -8, -65, -7, 132, 108, 123, 125 };
        wr_le32_test(e0 + 2600u, ZVP_LUT_ENTRY_EXT_DYN_CHROMA);
        for (uint32_t i = 0u; i < 8u; i++) {
            wr_le16s_test(e0 + 2604u + i * 2u, custom_d1[i]);
            wr_le16s_test(e0 + 2620u + i * 2u, custom_d2[i]);
            wr_le16s_test(e0 + 2636u + i * 2u, custom_ref[i]);
        }
        wr_le32_test(e0 + ZVP_LUT_BUNDLE_ENTRY_V2 - 4u, zvp_lut_crc32(e0, ZVP_LUT_BUNDLE_ENTRY_V2 - 4u));

        /* 条目 1：ext_flags = 0 -> 回退 P1 自适应缩放 */
        wr_le32_test(e1 + 2600u, 0u);
        wr_le32_test(e1 + ZVP_LUT_BUNDLE_ENTRY_V2 - 4u, zvp_lut_crc32(e1, ZVP_LUT_BUNDLE_ENTRY_V2 - 4u));

        wr_le32_test(v2_bundle + sizeof(v2_bundle) - 4u,
                     zvp_lut_crc32(v2_bundle, sizeof(v2_bundle) - 4u));

        uint32_t v2_cnt = 0u, v2_dig = 0u;
        assert(zvp_lut_validate_bundle(v2_bundle, sizeof(v2_bundle), &v2_cnt, &v2_dig) == 0);
        assert(v2_cnt == 2u);

        assert(zvp_lut_hot_import_bytes(&ctx, v2_bundle, sizeof(v2_bundle), 1, false) == 0);
        assert(ctx.bundle_version == 2u);
        assert(ctx.bundle_entry_size == ZVP_LUT_BUNDLE_ENTRY_V2);

        zvp_lut_slot_packet_t pkt0, pkt1;
        assert(zvp_lut_get_base_slot_packet(&ctx, 1u, &pkt0));
        assert(zvp_lut_get_base_slot_packet(&ctx, 2u, &pkt1));
        assert((pkt0.flags & ZVP_COLOR_FLAG_DYN_CHROMA) != 0u);
        for (uint32_t i = 0u; i < 8u; i++) {
            assert(pkt0.dyn_d1[i] == custom_d1[i]);
            assert(pkt0.dyn_d2[i] == custom_d2[i]);
            assert(pkt0.dyn_ref_offset[i] == custom_ref[i]);
        }
        zvp_color_shm_t shm2;
        assert(ops.phys_read(ZVP_COLOR_SHM_PA, &shm2, sizeof(shm2)) == 0);
        const zvp_color_bank_t *bank2 = &shm2.banks[shm2.active_bank & 1u];
        for (uint32_t i = 0u; i < 8u; i++) {
            assert(bank2->dyn_d1[i] == custom_d1[i]);
            assert(bank2->dyn_d2[i] == custom_d2[i]);
            assert(bank2->dyn_ref_offset[i] == custom_ref[i]);
        }

        /* 第 2 条 (ext_flags = 0) 必须回退至 P1 缩放结果（不等于全 0 扩展区） */
        assert((pkt1.flags & ZVP_COLOR_FLAG_DYN_CHROMA) != 0u);
        assert(pkt1.dyn_d1[0] != 0 || pkt1.dyn_d2[0] != 0);

        /* 非法扩展标志位（如 bit 1）必须被 zvp_lut_validate_bundle 拒绝 */
        wr_le32_test(e0 + 2600u, 2u);
        wr_le32_test(e0 + ZVP_LUT_BUNDLE_ENTRY_V2 - 4u, zvp_lut_crc32(e0, ZVP_LUT_BUNDLE_ENTRY_V2 - 4u));
        wr_le32_test(v2_bundle + sizeof(v2_bundle) - 4u,
                     zvp_lut_crc32(v2_bundle, sizeof(v2_bundle) - 4u));
        assert(zvp_lut_validate_bundle(v2_bundle, sizeof(v2_bundle), NULL, NULL) == -EINVAL);
    }
}

static double test_eval_ec_x_at_y(const uint32_t y96[96], const uint8_t exps[9], double y_target_01)
{
    double x_phys[96];
    uint32_t idx = 0u;
    for (uint32_t s = 0u; s < 9u; s++) {
        uint32_t n = 1u << exps[s];
        double step = (double)g_zvp_stock_ec_seg_width[s] / (double)n;
        for (uint32_t j = 0u; j < n; j++) {
            x_phys[idx++] = (double)g_zvp_stock_ec_seg_start[s] + step * (double)(j + 1u);
        }
    }
    double yt = y_target_01 * 65500.0;
    if (yt <= (double)y96[0]) {
        return ((double)y96[0] > 0.0) ? x_phys[0] * (yt / (double)y96[0]) : 0.0;
    }
    for (uint32_t i = 0u; i < 95u; i++) {
        if (yt <= (double)y96[i + 1u]) {
            double dy = (double)y96[i + 1u] - (double)y96[i];
            if (dy <= 1e-9) {
                return x_phys[i];
            }
            return x_phys[i] + (x_phys[i + 1u] - x_phys[i]) * ((yt - (double)y96[i]) / dy);
        }
    }
    return x_phys[95];
}

static void test_lut_v3_real_presets_and_iy3_guard(void)
{
    reset_mock_lut_hw_and_disk();
    zvp_lut_platform_ops_t ops;
    init_default_lut_ops(&ops);
    static zvp_lut_ctx_t ctx;
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);

    const char *check_ids[] = {
        "ricoh-gr-pos", "fuji-nc", "arri-neutral", "hasselblad-x2d", "fuji-acros", "zve10m2-se",
    };
    const uint32_t n_check = (uint32_t)(sizeof(check_ids) / sizeof(check_ids[0]));

    for (uint32_t c = 0u; c < n_check; c++) {
        uint32_t sel = 0u;
        for (uint32_t s = 1u; s < ctx.num_slots; s++) {
            if (strcmp(ctx.look_ids[s], check_ids[c]) == 0) {
                sel = s;
                break;
            }
        }
        assert(sel > 0u);

        zvp_lut_slot_packet_t base_pkt, out_pkt;
        assert(zvp_lut_get_base_slot_packet(&ctx, sel, &base_pkt));

        /* 1. 验证 (-9,-9,-9) 在实表 sub0/sub1 上均严格单调且有效解锁高光 */
        zvp_lut_adjust_t a_nnn = { .contrast = -9, .highlights = -9, .shadows = -9, .strength10 = 10u };
        zvp_lut_apply_adjust_ext_to_packet(&base_pkt, a_nnn, NULL, &out_pkt);
        for (uint32_t i = 1u; i < 96u; i++) {
            assert(out_pkt.ec_sub0_y96[i] >= out_pkt.ec_sub0_y96[i - 1u] && out_pkt.ec_sub0_y96[i] <= 65500u);
            assert(out_pkt.ec_sub1_y96[i] >= out_pkt.ec_sub1_y96[i - 1u] && out_pkt.ec_sub1_y96[i] <= 65500u);
        }

        if (strcmp(check_ids[c], "ricoh-gr-pos") == 0) {
            double x90_b1 = test_eval_ec_x_at_y(base_pkt.ec_sub1_y96, base_pkt.ec_sub1_exps, 0.90);
            double x90_n1 = test_eval_ec_x_at_y(out_pkt.ec_sub1_y96, out_pkt.ec_sub1_exps, 0.90);
            double x50_b1 = test_eval_ec_x_at_y(base_pkt.ec_sub1_y96, base_pkt.ec_sub1_exps, 0.50);
            double x50_n1 = test_eval_ec_x_at_y(out_pkt.ec_sub1_y96, out_pkt.ec_sub1_exps, 0.50);
            double x90_b0 = test_eval_ec_x_at_y(base_pkt.ec_sub0_y96, base_pkt.ec_sub0_exps, 0.90);
            double x90_n0 = test_eval_ec_x_at_y(out_pkt.ec_sub0_y96, out_pkt.ec_sub0_exps, 0.90);
            double x50_b0 = test_eval_ec_x_at_y(base_pkt.ec_sub0_y96, base_pkt.ec_sub0_exps, 0.50);
            double x50_n0 = test_eval_ec_x_at_y(out_pkt.ec_sub0_y96, out_pkt.ec_sub0_exps, 0.50);
            /* 高光推进 >= +0.8 EV (2^0.8 ≈ 1.741), 中灰压暗 >= -0.50 EV (2^0.50 ≈ 1.414) */
            assert(x90_n1 >= x90_b1 * 1.741);
            assert(x90_n0 >= x90_b0 * 1.741);
            assert(x50_n1 <= x50_b1 * 1.414);
            assert(x50_n0 <= x50_b0 * 1.414);

            /* 2. 验证 sanitize_lut3d_hw_bounds_and_ec 将 iy=3 正 dY 钳位至 <= 8 */
            assert(zvp_lut_select_slot(&ctx, sel, false, false) == 0);
            const zvp_color_bank_t *bk = &g_mock_color_shm.banks[g_mock_color_shm.active_bank & 1u];
            for (uint32_t icb = 0u; icb < 9u; icb++) {
                for (uint32_t icr = 0u; icr < 9u; icr++) {
                    uint16_t idx3 = g_zvp_stock_lut3d_perm[3u * 81u + icb * 9u + icr];
                    assert(test_sext7(bk->lut3d_hw[idx3] >> 16) <= 8);
                }
            }

            /* 3. 验证 highlights=-9 将 iy=3 正 dY 进一步压至 <= 0 */
            for (uint32_t icb = 0u; icb < 9u; icb++) {
                for (uint32_t icr = 0u; icr < 9u; icr++) {
                    uint16_t idx3 = g_zvp_stock_lut3d_perm[3u * 81u + icb * 9u + icr];
                    assert(test_sext7(out_pkt.grid1620[idx3] >> 16) <= 0);
                }
            }

            /* 4. 验证轻度压高光 -1..-3 无鼓包提亮 */
            const int8_t mild[3] = { -1, -2, -3 };
            for (uint32_t k = 0u; k < 3u; k++) {
                zvp_lut_slot_packet_t mp;
                zvp_lut_adjust_t ma = { .highlights = mild[k], .strength10 = 10u };
                zvp_lut_apply_adjust_ext_to_packet(&base_pkt, ma, NULL, &mp);
                for (uint32_t i = 0u; i < 96u; i++) {
                    assert(mp.ec_sub0_y96[i] <= base_pkt.ec_sub0_y96[i]);
                    assert(mp.ec_sub1_y96[i] <= base_pkt.ec_sub1_y96[i]);
                }
            }
        }

        /* 5. 验证极端 4 角组合全单调不越界 */
        const zvp_lut_adjust_t corners[4] = {
            { .contrast = -9, .highlights = -9, .shadows = -9, .strength10 = 10u },
            { .contrast = -9, .highlights = -9, .shadows =  9, .strength10 = 10u },
            { .contrast =  9, .highlights =  9, .shadows = -9, .strength10 = 10u },
            { .contrast =  9, .highlights = -9, .shadows =  9, .strength10 = 10u },
        };
        for (uint32_t k = 0u; k < 4u; k++) {
            zvp_lut_slot_packet_t cp;
            zvp_lut_apply_adjust_ext_to_packet(&base_pkt, corners[k], NULL, &cp);
            for (uint32_t i = 1u; i < 96u; i++) {
                assert(cp.ec_sub0_y96[i] >= cp.ec_sub0_y96[i - 1u] && cp.ec_sub0_y96[i] <= 65500u);
                assert(cp.ec_sub1_y96[i] >= cp.ec_sub1_y96[i - 1u] && cp.ec_sub1_y96[i] <= 65500u);
            }
        }
    }
}
#endif /* ZVP_FEAT_LUT */

#if ZVP_FEAT_COLOR_CAL
static void test_color_cal_monitor_lut_slog(void)
{
    init_mock_factory_slot0();
    g_mock_cal_cfg_exists = false;
    g_mock_cal_cfg_len = 0u;

    zvp_cal_hw_payload_t linear_base;
    memset(&linear_base, 0, sizeof(linear_base));
    linear_base.mtx_a[0] = linear_base.mtx_a[4] = linear_base.mtx_a[8] = ZVP_CAL_MTX_UNIT_Q9;
    for (uint32_t ch = 0u; ch < 3u; ch++) {
        for (uint32_t i = 0u; i < ZVP_CAL_LUT_POINTS; i++) {
            linear_base.lut_ch[ch][i] = (uint16_t)((i == 32u) ? ZVP_CAL_LUT_MAX_VAL : (i * 64u));
        }
    }

    /* 1. 验证 4 种监看 LUT 曲线严格单调、边界安全、S-Log3 18% 灰映射与灰轴矩阵保真 */
    for (uint8_t m = ZVP_CAL_MON_SLOG3_CINE; m < ZVP_CAL_MON_COUNT; m++) {
        zvp_cal_hw_payload_t out;
        zvp_cal_params_t zp;
        zvp_cal_params_zero(&zp);
        zvp_cal_build_payload_ex(&linear_base, &zp, false, m, &out);
        assert(out.lut_ch[0][0] == 0u);
        assert(out.lut_ch[0][32] <= ZVP_CAL_LUT_MAX_VAL && out.lut_ch[0][32] > 1700u);
        for (uint32_t i = 1u; i < ZVP_CAL_LUT_POINTS; i++) {
            assert(out.lut_ch[0][i] >= out.lut_ch[0][i - 1u]);
            assert(out.lut_ch[0][i] == out.lut_ch[1][i] && out.lut_ch[0][i] == out.lut_ch[2][i]);
        }
        /* 每行之和必须为 1.0 (512 +/- 6)，中性灰无偏色 */
        for (uint32_t r = 0u; r < 3u; r++) {
            int32_t row_sum = s11(out.mtx_a[0u * 3u + r]) +
                              s11(out.mtx_a[1u * 3u + r]) +
                              s11(out.mtx_a[2u * 3u + r]);
            assert(row_sum >= 506 && row_sum <= 518);
        }
        if (m == ZVP_CAL_MON_SLOG3_CINE || m == ZVP_CAL_MON_SLOG3) {
            /* 索引 13 (x=0.40625 约 18% 灰) 应落在 Rec.709 中灰区间 [0.35, 0.50] = [716, 1024] */
            assert(out.lut_ch[0][13] >= 716u && out.lut_ch[0][13] <= 1024u);
            /* 暗部 (i=3) 黑位极低，不发灰 */
            assert(out.lut_ch[0][3] <= 40u);
        }
    }

    /* 1b. 模式表与 PP 自带伽马一一对应：10 项（关闭 + 9 种还原），标签齐全 */
    assert(ZVP_CAL_MON_COUNT == 10u);
    for (uint8_t m = 0u; m < ZVP_CAL_MON_COUNT; ++m) {
        const char *fn = zvp_cal_monitor_label(m, false);
        const char *sn = zvp_cal_monitor_label(m, true);
        assert(fn && fn[0] && sn && sn[0]);
    }
    {
        zvp_cal_hw_payload_t out_c1, out_c4;
        zvp_cal_params_t zp0;
        zvp_cal_params_zero(&zp0);
        zvp_cal_build_payload_ex(&linear_base, &zp0, false, ZVP_CAL_MON_CINE1, &out_c1);
        zvp_cal_build_payload_ex(&linear_base, &zp0, false, ZVP_CAL_MON_CINE4, &out_c4);
        /* Cine1 归一化提亮中灰、Cine4 压暗中灰 */
        assert(out_c1.lut_ch[0][16] > 1050u);
        assert(out_c4.lut_ch[0][16] < 1000u);
    }

    /* 2. 验证不开启屏幕校色时可单独激活 S-Log 仅监看还原、对比原色与持久化复原 */
    zvp_color_cal_platform_ops_t ops = {
        .phys_read         = mock_cal_phys_read,
        .phys_write        = mock_cal_phys_write,
        .read_file         = mock_cal_read_file,
        .atomic_write_file = mock_cal_write_file,
        .remove_file       = mock_cal_remove_file,
    };
    zvp_color_cal_ctx_t ctx;
    zvp_color_cal_init(&ctx, &ops);
    assert(zvp_color_cal_boot_activate(&ctx) == 0);
    assert(!ctx.enabled && ctx.monitor_lut == ZVP_CAL_MON_OFF);

    assert(zvp_color_cal_set_monitor_lut(&ctx, ZVP_CAL_MON_SLOG3_CINE, true, 1000u) == 0);
    assert(!ctx.enabled && ctx.monitor_lut == ZVP_CAL_MON_SLOG3_CINE);
    assert(g_mock_cal_dirty_flag == 1u);
    uint16_t cur_mtx[9];
    memcpy(cur_mtx, g_mock_cal_slot0_mtxa, sizeof(cur_mtx));
    assert(s11(cur_mtx[0]) > 512);

    /* 一键对比原色恢复出厂基准，再切回 S-Log3.Cine */
    assert(zvp_color_cal_toggle_compare(&ctx, 1100u) == 0);
    assert(ctx.compare_original);
    memcpy(cur_mtx, g_mock_cal_slot0_mtxa, sizeof(cur_mtx));
    assert(cur_mtx[0] == 512 && cur_mtx[4] == 512 && cur_mtx[8] == 512);
    assert(zvp_color_cal_toggle_compare(&ctx, 1200u) == 0);
    assert(!ctx.compare_original);

    /* 与屏幕校色叠加不溢出 Q2.9 */
    assert(zvp_color_cal_step_param(&ctx, ZVP_CAL_PARAM_TEMP, 10, 1300u) == 0);
    assert(ctx.enabled && ctx.monitor_lut == ZVP_CAL_MON_SLOG3_CINE);
    assert(zvp_color_cal_flush_cfg(&ctx) == 0);

    init_mock_factory_slot0();
    zvp_color_cal_ctx_t ctx2;
    zvp_color_cal_init(&ctx2, &ops);
    assert(zvp_color_cal_boot_activate(&ctx2) == 0);
    assert(ctx2.enabled && ctx2.monitor_lut == ZVP_CAL_MON_SLOG3_CINE);
    assert(ctx2.params.vals[ZVP_CAL_PARAM_TEMP] == 10);

    /* 3. 验证旧 cal.cfg v2 (monitor_lut=0) 无损兼容性与关机卸载清理 */
    zvp_cal_cfg_disk_t old_v2;
    memset(&old_v2, 0, sizeof(old_v2));
    old_v2.magic = ZVP_CAL_CFG_MAGIC;
    old_v2.version = ZVP_CAL_CFG_VERSION;
    old_v2.enabled = 1u;
    old_v2.active_bright = ZVP_CAL_BRIGHT_0;
    old_v2.monitor_lut = 0u; /* 旧版 reserved[0] = 0 */
    old_v2.crc32 = zvp_cal_crc32(&old_v2, offsetof(zvp_cal_cfg_disk_t, crc32));
    memcpy(g_mock_cal_cfg_file, &old_v2, sizeof(old_v2));
    g_mock_cal_cfg_len = sizeof(old_v2);
    g_mock_cal_cfg_exists = true;

    init_mock_factory_slot0(); /* reboot: slot0 is factory again */
    zvp_color_cal_init(&ctx2, &ops);
    assert(zvp_color_cal_boot_activate(&ctx2) == 0);
    assert(ctx2.enabled && ctx2.monitor_lut == ZVP_CAL_MON_OFF);
    assert(zvp_color_cal_shutdown_reset(&ctx2, true) == 0);
    assert(ctx2.monitor_lut == ZVP_CAL_MON_OFF);
}

static void test_color_cal_falsecolor(void)
{
    /* 1. 默认阈值与文本解析 */
    zvp_cal_falsecolor_cfg_t cfg;
    zvp_cal_falsecolor_defaults(&cfg);
    assert(cfg.below_black == 2.0 && cfg.black == 10.0 && cfg.skin_low == 35.0 &&
           cfg.skin_high == 55.0 && cfg.near_clip == 97.0 && cfg.clip == 99.0);

    const char *txt =
        "# False color thresholds (Rec.709 IRE)\n"
        "below_black = 1.5\n"
        "BLACK=8\n"
        "unknown_key=123\n"
        "skin_low=60.5\n"
        "skin_high=72\n"
        "near_clip=88 # comment\n"
        "clip=97.25\n";
    assert(zvp_cal_falsecolor_parse(txt, &cfg) == 0);
    assert(cfg.below_black == 1.5 && cfg.black == 8.0 && cfg.skin_low == 60.5 &&
           cfg.skin_high == 72.0 && cfg.near_clip == 88.0 && cfg.clip == 97.25);

    zvp_cal_falsecolor_cfg_t bad = cfg;
    assert(zvp_cal_falsecolor_parse("skin_low=80\nskin_high=70\n", &bad) == -EINVAL);
    assert(bad.skin_low == 60.5); /* 解析失败不改动输出 */
    assert(zvp_cal_falsecolor_parse("clip=120\n", &bad) == -EINVAL);
    assert(zvp_cal_falsecolor_parse("black=abc\n", &bad) == -EINVAL);

    /* 2. 面板 payload：MatrixA 三行亮度权重 + LUT 色带/灰度映射 */
    zvp_cal_hw_payload_t linear_base;
    memset(&linear_base, 0, sizeof(linear_base));
    linear_base.mtx_a[0] = linear_base.mtx_a[4] = linear_base.mtx_a[8] = ZVP_CAL_MTX_UNIT_Q9;
    for (uint32_t ch = 0u; ch < 3u; ch++) {
        for (uint32_t i = 0u; i < ZVP_CAL_LUT_POINTS; i++) {
            linear_base.lut_ch[ch][i] = (uint16_t)((i == 32u) ? ZVP_CAL_LUT_MAX_VAL : (i * 64u));
        }
    }
    zvp_cal_falsecolor_defaults(&cfg);
    zvp_cal_hw_payload_t out;
    zvp_cal_params_t zp;
    zvp_cal_params_zero(&zp);
    zvp_cal_build_payload_falsecolor(&linear_base, &zp, true, ZVP_CAL_MON_OFF, &cfg, &out);
    /* 硬件转置布局：mtx_a[c*3+r] = 权重 w[c]，三行均为 [109, 366, 37]（和=512） */
    for (uint32_t r = 0u; r < 3u; ++r) {
        assert(s11(out.mtx_a[0u * 3u + r]) == 109);
        assert(s11(out.mtx_a[1u * 3u + r]) == 366);
        assert(s11(out.mtx_a[2u * 3u + r]) == 37);
    }
    /* i=0 pure black stays black (letterbox bars), not purple */
    assert(out.lut_ch[0][0] <= 20u && out.lut_ch[1][0] <= 20u && out.lut_ch[2][0] <= 20u);
    /* LUT position = (10-bit video code + 64) / 2047: point i is code 64*(i-1), IRE = (64*i - 128) / 8.76 */
    /* i=3 (code 128, 7.3 IRE ∈ [2,10)) 蓝 */
    assert(out.lut_ch[0][3] <= 20u && out.lut_ch[1][3] <= 20u && out.lut_ch[2][3] >= 2000u);
    /* i=5 (code 256, 21.9 IRE ∈ [10,35)) 灰度：监看关闭时灰度即原厂画面 (LUT 点不变) */
    assert(out.lut_ch[0][5] == out.lut_ch[1][5] && out.lut_ch[1][5] == out.lut_ch[2][5]);
    assert(out.lut_ch[0][5] >= 290u && out.lut_ch[0][5] <= 350u);
    /* i=8 (code 448, 43.8 IRE ∈ [35,55)) 绿 */
    assert(out.lut_ch[0][8] <= 20u && out.lut_ch[1][8] >= 2000u && out.lut_ch[2][8] <= 20u);
    /* i=14/15 (code 832/896, 87.6/95.0 IRE < 97) stay grey: no warning below video white */
    assert(out.lut_ch[0][14] == out.lut_ch[1][14] && out.lut_ch[1][14] == out.lut_ch[2][14]);
    assert(out.lut_ch[0][15] == out.lut_ch[1][15] && out.lut_ch[1][15] == out.lut_ch[2][15]);
    /* i=16 (code 960, at video white) and the headroom above: 红 */
    for (uint32_t i = 16u; i < ZVP_CAL_LUT_POINTS; ++i) {
        assert(out.lut_ch[0][i] >= 2000u && out.lut_ch[1][i] <= 20u && out.lut_ch[2][i] <= 20u);
    }

    /* 监看还原曲线白点归一化：HLG->709 白点 < 1.0，输入 100% 仍应映射到红带（IRE 100） */
    zvp_cal_hw_payload_t out_hlg;
    zvp_cal_build_payload_falsecolor(&linear_base, &zp, true, ZVP_CAL_MON_HLG, &cfg, &out_hlg);
    assert(out_hlg.lut_ch[0][32] >= 2000u && out_hlg.lut_ch[1][32] <= 20u && out_hlg.lut_ch[2][32] <= 20u);
    /* HLG is BT.2020: luma weights 135/347/30 (sum 512) */
    for (uint32_t r = 0u; r < 3u; ++r) {
        assert(s11(out_hlg.mtx_a[0u * 3u + r]) == 135);
        assert(s11(out_hlg.mtx_a[1u * 3u + r]) == 347);
        assert(s11(out_hlg.mtx_a[2u * 3u + r]) == 30);
    }

    /* Skin target in stops: skin=72 IRE +/- 1/3 stop under HLG -> green only at i=12 (code 704, 69.8 IRE) */
    zvp_cal_falsecolor_cfg_t sk;
    zvp_cal_falsecolor_defaults(&sk);
    assert(sk.skin == 0.0);
    assert(zvp_cal_falsecolor_parse("skin = 72\nskin_tol_stops = 0.33\n", &sk) == 0);
    assert(sk.skin == 72.0 && sk.skin_tol_stops > 0.33 - 1e-9 && sk.skin_tol_stops < 0.33 + 1e-9);
    zvp_cal_hw_payload_t out_sk;
    zvp_cal_build_payload_falsecolor(&linear_base, &zp, true, ZVP_CAL_MON_HLG, &sk, &out_sk);
    for (uint32_t i = 1u; i < ZVP_CAL_LUT_POINTS; ++i) {
        bool green = out_sk.lut_ch[0][i] <= 20u && out_sk.lut_ch[1][i] >= 2000u && out_sk.lut_ch[2][i] <= 20u;
        assert(green == (i == 12u));
    }
    zvp_cal_falsecolor_cfg_t sk_bad = sk;
    assert(zvp_cal_falsecolor_parse("skin=98\n", &sk_bad) == -EINVAL);          /* above near_clip (97) */
    assert(zvp_cal_falsecolor_parse("skin=72\nskin_tol_stops=0\n", &sk_bad) == -EINVAL);

    /* Glare warning: skin_hot stops above skin turns orange up to near_clip, above the green band */
    zvp_cal_falsecolor_cfg_t hot;
    zvp_cal_falsecolor_defaults(&hot);
    assert(zvp_cal_falsecolor_parse("skin=72\nskin_tol_stops=0.33\nskin_hot=0.85\nnear_clip=92\nclip=98\n", &hot) == 0);
    assert(hot.skin_hot > 0.85 - 1e-9 && hot.skin_hot < 0.85 + 1e-9);
    zvp_cal_hw_payload_t out_hot;
    zvp_cal_build_payload_falsecolor(&linear_base, &zp, true, ZVP_CAL_MON_HLG, &hot, &out_hot);
    uint32_t hot_first = 0u, hot_last = 0u, hot_n = 0u;
    for (uint32_t i = 0u; i < ZVP_CAL_LUT_POINTS; ++i) {
        uint16_t r = out_hot.lut_ch[0][i], g = out_hot.lut_ch[1][i], b = out_hot.lut_ch[2][i];
        if (r >= 2000u && g >= 900u && g <= 1150u && b <= 20u) {
            if (hot_n == 0u) hot_first = i;
            hot_last = i;
            hot_n++;
        }
    }
    printf("skin_hot orange LUT points: %u..%u\n", hot_first, hot_last);
    assert(hot_n > 0u && hot_last - hot_first + 1u == hot_n); /* one contiguous band */
    assert(hot_first > 12u);                                    /* above the green band (12) */
    assert(out_hot.lut_ch[1][hot_first - 1u] < 2000u || out_hot.lut_ch[0][hot_first - 1u] > 20u); /* not green right below */
    zvp_cal_falsecolor_cfg_t hot_bad = hot;
    assert(zvp_cal_falsecolor_parse("skin_hot=0.85\n", &hot_bad) == -EINVAL);                  /* needs skin */
    hot_bad = sk;
    assert(zvp_cal_falsecolor_parse("skin=72\nskin_hot=0.2\n", &hot_bad) == -EINVAL);         /* inside skin band */
    /* off by default: no orange in the skin-only config */
    for (uint32_t i = 0u; i < ZVP_CAL_LUT_POINTS; ++i) {
        assert(!(out_sk.lut_ch[0][i] >= 2000u && out_sk.lut_ch[1][i] >= 900u && out_sk.lut_ch[1][i] <= 1150u && out_sk.lut_ch[2][i] <= 20u));
    }

    /* Bands follow the recorded 10-bit code (camera, 18.12.2026): bright HLG3 forehead at code 761 is green,
     * glare 0.85 stop above (code 896) orange, a clipped window at code 945 mostly red. */
    zvp_cal_falsecolor_cfg_t rec;
    zvp_cal_falsecolor_defaults(&rec);
    assert(zvp_cal_falsecolor_parse("below_black=1\nblack=4\nskin=79\nskin_tol_stops=0.4\nskin_hot=0.85\n"
                                    "near_clip=96\nclip=98\n", &rec) == 0);
    zvp_cal_hw_payload_t out_rec;
    zvp_cal_build_payload_falsecolor(&linear_base, &zp, true, ZVP_CAL_MON_HLG, &rec, &out_rec);
    static const struct { double code; double r, g, b; } k_rec[] = {
        { 768.0, 0.0, 1.0, 0.0 },   /* forehead: green */
        { 896.0, 1.0, 0.5, 0.0 },   /* glare: orange */
        { 960.0, 1.0, 0.0, 0.0 },   /* video white and above: red */
    };
    for (uint32_t n = 0u; n < sizeof(k_rec) / sizeof(k_rec[0]); ++n) {
        double pos = (k_rec[n].code + 64.0) / 2047.0 * 32.0;
        uint32_t i0 = (uint32_t)pos;
        double f = pos - (double)i0;
        double rgb[3];
        for (uint32_t ch = 0u; ch < 3u; ++ch) {
            rgb[ch] = ((1.0 - f) * out_rec.lut_ch[ch][i0] + f * out_rec.lut_ch[ch][i0 + 1u]) / 2047.0;
        }
        printf("code %.0f -> %.2f %.2f %.2f\n", k_rec[n].code, rgb[0], rgb[1], rgb[2]);
        assert(fabs(rgb[0] - k_rec[n].r) < 0.05 && fabs(rgb[1] - k_rec[n].g) < 0.05 && fabs(rgb[2] - k_rec[n].b) < 0.05);
    }
    assert(out_rec.lut_ch[0][5] == out_rec.lut_ch[1][5] && out_rec.lut_ch[0][6] == out_rec.lut_ch[2][6]); /* wall 291, idx 5.55 */
    /* The monitor picture keeps the v1.0.7 mapping (#119 lifted its black on the camera): HLG video
     * black (point 2) stays near black, white reaches the top. */
    zvp_cal_hw_payload_t out_mon;
    zvp_cal_build_payload_ex(&linear_base, &zp, false, ZVP_CAL_MON_HLG, &out_mon);
    assert(out_mon.lut_ch[1][2] < 64u);
    assert(out_mon.lut_ch[1][32] > 1700u);

    /* 3. 集成：SD 配置加载、开关、持久化与还原 */
    init_mock_factory_slot0();
    g_mock_cal_cfg_exists = false;
    g_mock_cal_cfg_len = 0u;
    g_mock_cal_dirty_flag = 0u;
    g_mock_fc_sd_text = "skin_low=60\nskin_high=72\n";
    zvp_color_cal_platform_ops_t ops = {
        .phys_read         = mock_cal_phys_read,
        .phys_write        = mock_cal_phys_write,
        .read_file         = mock_cal_read_file,
        .atomic_write_file = mock_cal_write_file,
        .remove_file       = mock_cal_remove_file,
        .read_sd_file      = mock_cal_read_sd_file,
    };
    zvp_color_cal_ctx_t ctx;
    zvp_color_cal_init(&ctx, &ops);
    assert(zvp_color_cal_boot_activate(&ctx) == 0);
    assert(ctx.fc_cfg.skin_low == 60.0 && ctx.fc_cfg.skin_high == 72.0);
    assert(!ctx.false_color && ctx.monitor_lut == ZVP_CAL_MON_OFF);

    assert(zvp_color_cal_set_monitor_lut(&ctx, ZVP_CAL_MON_HLG, false, 1000u) == 0);
    assert(zvp_color_cal_set_false_color(&ctx, true, true, 1100u) == 0);
    assert(ctx.false_color && ctx.monitor_lut == ZVP_CAL_MON_HLG);
    uint16_t cur_mtx[9];
    memcpy(cur_mtx, g_mock_cal_slot0_mtxa, sizeof(cur_mtx));
    assert(s11(cur_mtx[0]) == 135 && s11(cur_mtx[3]) == 347 && s11(cur_mtx[6]) == 30);   /* HLG: BT.2020 luma */
    assert(!ctx.fc_cfg_bad);
    /* 关闭伪色后恢复为 HLG 监看还原 payload（矩阵不再是纯亮度权重） */
    assert(zvp_color_cal_set_false_color(&ctx, false, true, 1200u) == 0);
    memcpy(cur_mtx, g_mock_cal_slot0_mtxa, sizeof(cur_mtx));
    assert(!(s11(cur_mtx[0]) == 135 && s11(cur_mtx[3]) == 347 && s11(cur_mtx[6]) == 30));

    /* Invalid FALSECOLOR.TXT: old thresholds stay, the status line says so */
    g_mock_fc_sd_text = "clip=120\n";
    assert(zvp_color_cal_set_false_color(&ctx, true, false, 1250u) == 0);
    assert(ctx.fc_cfg_bad && ctx.fc_cfg.skin_low == 60.0);
    assert(strstr(ctx.last_msg, "TXT") != NULL);
    assert(zvp_color_cal_set_false_color(&ctx, false, false, 1260u) == 0);
    g_mock_fc_sd_text = "skin_low=60\nskin_high=72\n";
    assert(zvp_color_cal_set_false_color(&ctx, true, false, 1270u) == 0);
    assert(!ctx.fc_cfg_bad && strstr(ctx.last_msg, "TXT") == NULL);
    assert(zvp_color_cal_set_false_color(&ctx, false, true, 1280u) == 0);

    /* 再开启并持久化，重建 ctx（模拟重启后硬件恢复出厂槽位）验证 cal.cfg 恢复伪色开关 */
    assert(zvp_color_cal_set_false_color(&ctx, true, true, 1300u) == 0);
    assert(g_mock_cal_cfg_exists);
    init_mock_factory_slot0();
    zvp_color_cal_ctx_t ctx2;
    zvp_color_cal_init(&ctx2, &ops);
    assert(zvp_color_cal_boot_activate(&ctx2) == 0);
    assert(ctx2.false_color && ctx2.monitor_lut == ZVP_CAL_MON_HLG);
    assert(zvp_color_cal_shutdown_reset(&ctx2, false) == 0);
    assert(!ctx2.false_color);
    g_mock_fc_sd_text = NULL;
}
#endif /* ZVP_FEAT_COLOR_CAL */


#if ZVP_FEAT_SAFETY_SHUTTER
typedef struct {
    uint8_t  oril_hdr[256];
    uint8_t  still_win[8];  /* 0x03BC9570..0x03BC9577 (cover unaligned 0x03BC9572..0x03BC9575) */
    uint8_t  ae_en_win[4];  /* 0x04528D04..0x04528D07 (+2 = 0x04528D06 mode_en) */
    uint8_t  ae_val_win[4]; /* 0x04528D14..0x04528D17 (+3 = 0x04528D17 mode_val) */
    uint8_t  ae_den_win[4]; /* 0x04469B30..0x04469B33 (still_denom) */
    uint8_t  ae_num_win[4]; /* 0x044C6CC8..0x044C6CCB (+2 = 0x044C6CCA still_numer) */
    uint8_t  ae_out_win[8]; /* 0x041ED1AC..0x041ED1B3 (t_us + raw_tv) */
    uint8_t  shm_buf[32];
    uint8_t  still_stat_buf[32];
    uint8_t  code_buf[512];
    uint32_t write_calls;
    uint32_t fail_write_pa; /* 非 0 时命中该对齐地址或所属字写失败，用于测试中途回滚 */
    uint32_t shm_write_addrs[32];
    uint32_t shm_write_vals[32];
    size_t   shm_write_cnt;
    uint32_t log_calls;
    char     last_log[160];
    uint32_t focal_x10;
    bool     has_elec;
} mock_safety_hw_t;

static mock_safety_hw_t g_mock_safety;

static void mock_safety_reset(void)
{
    memset(&g_mock_safety, 0, sizeof(g_mock_safety));
    uint32_t m0 = ZVP_SAFETY_ORIL_MAGIC_0;
    uint32_t m1 = ZVP_SAFETY_ORIL_MAGIC_1;
    uint32_t ver = ZVP_SAFETY_ORIL_VERSION;
    uint32_t dva = ZVP_SAFETY_ORIL_DATA_VA;
    uint32_t dsz = ZVP_SAFETY_ORIL_DATA_SZ;
    memcpy(g_mock_safety.oril_hdr + 0x00, &m0, 4u);
    memcpy(g_mock_safety.oril_hdr + 0x04, &m1, 4u);
    memcpy(g_mock_safety.oril_hdr + 0x08, &ver, 4u);
    memcpy(g_mock_safety.oril_hdr + 0xB8, &dva, 4u);
    memcpy(g_mock_safety.oril_hdr + 0xBC, &dsz, 4u);

    g_mock_safety.still_win[0] = 0xAAu;
    g_mock_safety.still_win[1] = 0xBBu;
    g_mock_safety.still_win[2] = 0x0Au;
    g_mock_safety.still_win[3] = 0xF0u;
    g_mock_safety.still_win[4] = 0x33u;
    g_mock_safety.still_win[5] = 0xFDu;
    g_mock_safety.still_win[6] = 0xCCu;
    g_mock_safety.still_win[7] = 0xDDu;

    /* 预置邻近哨兵字节 0x5A，并故意填入脏 AE DRAM 覆写值 (1/999)，验证开启/OFF/shutdown 均被强制清零 */
    memset(g_mock_safety.ae_en_win, 0x5Au, sizeof(g_mock_safety.ae_en_win));
    memset(g_mock_safety.ae_val_win, 0x5Au, sizeof(g_mock_safety.ae_val_win));
    memset(g_mock_safety.ae_num_win, 0x5Au, sizeof(g_mock_safety.ae_num_win));
    uint32_t dirty_den = 999u;
    uint16_t dirty_num = 2u;
    memcpy(g_mock_safety.ae_den_win, &dirty_den, sizeof(dirty_den));
    g_mock_safety.ae_en_win[2] = 1u;
    g_mock_safety.ae_val_win[3] = 1u;
    memcpy(g_mock_safety.ae_num_win + 2u, &dirty_num, sizeof(dirty_num));

    g_mock_safety.focal_x10 = 160u;
    g_mock_safety.has_elec = true;
}

static uint8_t *mock_safety_ptr(uint32_t pa, size_t len)
{
    if (pa >= ZVP_SAFETY_AVCAM_PA_BASE &&
        (pa + len) <= (ZVP_SAFETY_AVCAM_PA_BASE + sizeof(g_mock_safety.oril_hdr))) {
        return g_mock_safety.oril_hdr + (pa - ZVP_SAFETY_AVCAM_PA_BASE);
    }
    if (pa >= 0x03BC9570u && (pa + len) <= 0x03BC9578u) {
        return g_mock_safety.still_win + (pa - 0x03BC9570u);
    }
    if (pa >= 0x04528D04u && (pa + len) <= 0x04528D08u) {
        return g_mock_safety.ae_en_win + (pa - 0x04528D04u);
    }
    if (pa >= 0x04528D14u && (pa + len) <= 0x04528D18u) {
        return g_mock_safety.ae_val_win + (pa - 0x04528D14u);
    }
    if (pa >= 0x04469B30u && (pa + len) <= 0x04469B34u) {
        return g_mock_safety.ae_den_win + (pa - 0x04469B30u);
    }
    if (pa >= 0x044C6CC8u && (pa + len) <= 0x044C6CCCu) {
        return g_mock_safety.ae_num_win + (pa - 0x044C6CC8u);
    }
    if (pa >= ZVP_SAFETY_AE_OUT_STAT_PA &&
        (pa + len) <= (ZVP_SAFETY_AE_OUT_STAT_PA + sizeof(g_mock_safety.ae_out_win))) {
        return g_mock_safety.ae_out_win + (pa - ZVP_SAFETY_AE_OUT_STAT_PA);
    }
    if (pa >= ZVP_SAFETY_SHM_PA && (pa + len) <= (ZVP_SAFETY_SHM_PA + sizeof(g_mock_safety.shm_buf))) {
        return g_mock_safety.shm_buf + (pa - ZVP_SAFETY_SHM_PA);
    }
    if (pa >= ZVP_SAFETY_STILL_STAT_PA &&
        (pa + len) <= (ZVP_SAFETY_STILL_STAT_PA + sizeof(g_mock_safety.still_stat_buf))) {
        return g_mock_safety.still_stat_buf + (pa - ZVP_SAFETY_STILL_STAT_PA);
    }
    if (pa >= ZVP_SAFETY_CODE_PA && (pa + len) <= (ZVP_SAFETY_CODE_PA + sizeof(g_mock_safety.code_buf))) {
        return g_mock_safety.code_buf + (pa - ZVP_SAFETY_CODE_PA);
    }
    return NULL;
}

static int mock_safety_phys_read(uint32_t pa, void *out_buf, size_t len)
{
    uint8_t *p = mock_safety_ptr(pa, len);
    if (!p || !out_buf) return -1;
    memcpy(out_buf, p, len);
    return 0;
}

static int mock_safety_phys_write(uint32_t pa, const void *buf, size_t len)
{
    assert((pa & 3u) == 0u);
    assert((len & 3u) == 0u);
    if (g_mock_safety.fail_write_pa != 0u &&
        (g_mock_safety.fail_write_pa & ~3u) == pa) {
        return -1;
    }
    uint8_t *p = mock_safety_ptr(pa, len);
    if (!p || !buf) return -1;
    g_mock_safety.write_calls++;
    if (pa >= ZVP_SAFETY_SHM_PA && pa < (ZVP_SAFETY_SHM_PA + sizeof(g_mock_safety.shm_buf)) && len == 4u) {
        if (g_mock_safety.shm_write_cnt < 32u) {
            uint32_t val = 0u;
            memcpy(&val, buf, 4u);
            g_mock_safety.shm_write_addrs[g_mock_safety.shm_write_cnt] = pa;
            g_mock_safety.shm_write_vals[g_mock_safety.shm_write_cnt]  = val;
            g_mock_safety.shm_write_cnt++;
        }
    }
    memcpy(p, buf, len);
    return 0;
}

static void mock_safety_log(const char *msg)
{
    if (!msg) return;
    g_mock_safety.log_calls++;
    snprintf(g_mock_safety.last_log, sizeof(g_mock_safety.last_log), "%s", msg);
}

static int mock_safety_read_lens(uint32_t *out_focal_x10, bool *out_has_electronic)
{
    if (!out_focal_x10 || !out_has_electronic) return -1;
    *out_focal_x10 = g_mock_safety.focal_x10;
    *out_has_electronic = g_mock_safety.has_elec;
    return 0;
}

static void test_safety_shutter_logic(void)
{
    /* 1. APEX Tv 验证：与 av-cam 0x63B94564 (1s == 0x1000) 精确对齐 */
    assert(zvp_safety_frac_to_tv(1u, 1u) == 0x1000u);
    assert(zvp_safety_frac_to_tv(1u, 60u) == 0x15E8u);
    assert(zvp_safety_frac_to_tv(1u, 125u) == 0x16F7u);
    assert(zvp_safety_frac_to_tv(1u, 250u) == 0x17F7u);
    assert(zvp_safety_frac_to_tv(1u, 4000u) == 0x1BF7u);

    mock_safety_reset();
    /* 预置遥测脏数据，验证首次装 Stub 前会被清零 */
    memset(g_mock_safety.still_stat_buf, 0xAAu, sizeof(g_mock_safety.still_stat_buf));
    zvp_safety_platform_ops_t ops = {
        .phys_read = mock_safety_phys_read,
        .phys_write = mock_safety_phys_write,
        .read_lens_focal = mock_safety_read_lens,
        .log_msg = mock_safety_log
    };
    zvp_safety_shutter_ctx_t ctx;
    zvp_safety_init(&ctx, &ops);
    /* 自引用重初始化回归：传入 &ctx.ops 不得将 ops 清空 */
    zvp_safety_init(&ctx, &ctx.ops);
    assert(ctx.ops.phys_read == mock_safety_phys_read);
    assert(ctx.ops.phys_write == mock_safety_phys_write);
    assert(ctx.ops.read_lens_focal == mock_safety_read_lens);
    assert(ctx.ops.log_msg == mock_safety_log);

    /* 2. ORIL v4 头校验失败时严禁写入任何字节 */
    g_mock_safety.oril_hdr[0x04] ^= 0x01u;
    ctx.preset = ZVP_SAFETY_PRESET_AUTO_LENS;
    assert(zvp_safety_apply(&ctx) < 0);
    assert(g_mock_safety.write_calls == 0u);
    mock_safety_reset();
    g_mock_safety.oril_hdr[0xB8] ^= 0x10u;
    assert(zvp_safety_apply(&ctx) < 0);
    assert(g_mock_safety.write_calls == 0u);
    mock_safety_reset();

    /* 3. Still BL 原始字节不匹配时严禁写入 */
    g_mock_safety.still_win[2] = 0x12u;
    assert(zvp_safety_apply(&ctx) < 0);
    assert(g_mock_safety.write_calls == 0u);
    mock_safety_reset();

    /* 3b. Still BL 写入失败时：Still 保持原厂且 SHM flags 归零 */
    g_mock_safety.fail_write_pa = ZVP_SAFETY_SITE_STILL_BL_PA & ~3u;
    assert(zvp_safety_apply(&ctx) < 0);
    assert(!ctx.hooks_installed);
    assert(ctx.active_flags == 0u);
    assert(g_mock_safety.ae_en_win[2] == 0u);
    assert(g_mock_safety.still_win[2] == 0x0Au && g_mock_safety.still_win[3] == 0xF0u &&
           g_mock_safety.still_win[4] == 0x33u && g_mock_safety.still_win[5] == 0xFDu);
    mock_safety_reset();
    zvp_safety_init(&ctx, &ops);

    /* 4. 焦距联动计算：35.0mm 电子镜头 * 1.5x = 1/53s；无触点手动 50mm * 1.5x * 2.0x = 1/150s */
    g_mock_safety.focal_x10 = 350u;
    ctx.preset = ZVP_SAFETY_PRESET_AUTO_LENS;
    ctx.crop_15x = true;
    ctx.mult_idx = 2u; /* 1.0x */
    g_mock_safety.shm_write_cnt = 0u;
    assert(zvp_safety_apply(&ctx) == 0);
    assert(ctx.hooks_installed);
    assert(ctx.eff_still_numer == 1u && ctx.eff_still_denom == 53u);
    assert(strcmp(ctx.status_msg, "S:1/53s") == 0);
    /* 验证 SHM 启用写序：先写全部 7 个数据/magic 字，最后一笔才写 flags (+0x04) */
    assert(g_mock_safety.shm_write_cnt == 8u);
    assert(g_mock_safety.shm_write_addrs[7] == ZVP_SAFETY_SHM_PA + 4u);
    assert(g_mock_safety.shm_write_vals[7] == ZVP_SAFETY_FLAG_STILL_ACT);
    /* 验证首次装 Stub 前遥测行已被清零，且 128B Still Stub 全部落盘 */
    for (size_t i = 0u; i < 32u; i++) {
        assert(g_mock_safety.still_stat_buf[i] == 0u);
    }
    /* 验证 Still Stub (+0x000) 第 2 条指令 mov r4, r1 (0x0C 0x46)、[EC_ctx+0x2e0] 门控指令与末尾 magic 字 */
    assert(sizeof(zvp_safety_shm_t) == 32u && sizeof(zvp_safety_still_stat_t) == 32u);
    assert(g_mock_safety.code_buf[0x002u] == 0x0Cu && g_mock_safety.code_buf[0x003u] == 0x46u);
    assert(g_mock_safety.code_buf[0x016u] == 0xD4u && g_mock_safety.code_buf[0x017u] == 0xF8u &&
           g_mock_safety.code_buf[0x018u] == 0xE0u && g_mock_safety.code_buf[0x019u] == 0x32u); /* ldr.w r3, [r4, #0x2e0] */
    assert(g_mock_safety.code_buf[0x026u] == 0x10u && g_mock_safety.code_buf[0x027u] == 0xD9u); /* bls skip_override */
    assert(g_mock_safety.code_buf[124u] == 0x53u && g_mock_safety.code_buf[125u] == 0x53u &&
           g_mock_safety.code_buf[126u] == 0x56u && g_mock_safety.code_buf[127u] == 0x5Au);
    assert(g_mock_safety.code_buf[128u] == 0u);
    /* 验证非对齐 PA 0x03BC9572 的 4B RMW 未破坏相邻字节 */
    assert(g_mock_safety.still_win[0] == 0xAAu && g_mock_safety.still_win[1] == 0xBBu);
    assert(g_mock_safety.still_win[6] == 0xCCu && g_mock_safety.still_win[7] == 0xDDu);
    assert(g_mock_safety.still_win[2] == 0x61u && g_mock_safety.still_win[3] == 0xF3u);
    /* 验证全局 AE DRAM 覆盖保持被强制清零 (mode_en=0, denom=0, numer=0)，且不破坏相邻哨兵字节 */
    assert(g_mock_safety.ae_en_win[0] == 0x5Au && g_mock_safety.ae_en_win[1] == 0x5Au &&
           g_mock_safety.ae_en_win[2] == 0u && g_mock_safety.ae_en_win[3] == 0x5Au);
    assert(g_mock_safety.ae_val_win[0] == 0x5Au && g_mock_safety.ae_val_win[2] == 0x5Au &&
           g_mock_safety.ae_val_win[3] == 0u);
    uint32_t ae_den = 0u;
    uint16_t ae_num = 0u;
    memcpy(&ae_den, g_mock_safety.ae_den_win, sizeof(ae_den));
    memcpy(&ae_num, g_mock_safety.ae_num_win + 2u, sizeof(ae_num));
    assert(ae_den == 0u && ae_num == 0u);
    assert(g_mock_safety.ae_num_win[0] == 0x5Au && g_mock_safety.ae_num_win[1] == 0x5Au);

    /* 拔除镜头触点 -> 自动切回手动焦距 (50mm) * 1.5x * 2.0x = 150 */
    assert(zvp_safety_mult_count() == 5u);
    assert(zvp_safety_mult_x100_at(0u) == 25u && zvp_safety_mult_x100_at(2u) == 100u);
    g_mock_safety.has_elec = false;
    g_mock_safety.focal_x10 = 0u;
    ctx.mult_idx = 3u; /* 较快 2.0x */
    assert(zvp_safety_poll_lens(&ctx));
    assert(ctx.eff_still_denom == 150u);
    assert(!zvp_safety_poll_lens(&ctx));
    ctx.mult_idx = 0u; /* 最慢 0.25x: 50 * 1.5 * 0.25 = 18.75 -> ceil = 19 */
    assert(zvp_safety_apply(&ctx) == 0);
    assert(ctx.eff_still_denom == 19u);
    ctx.mult_idx = 2u; /* 恢复标准 1.0x */

    /* 5. 预设循环到 1/4000s 与完整安全卸载 */
    ctx.action_speed_idx = (uint8_t)(zvp_safety_speed_count() - 1u); /* 1/4000 */
    assert(zvp_safety_cycle_preset(&ctx) == 0); /* -> STEADY */
    assert(ctx.preset == ZVP_SAFETY_PRESET_STEADY);
    assert(zvp_safety_cycle_preset(&ctx) == 0); /* -> ACTION */
    assert(ctx.preset == ZVP_SAFETY_PRESET_ACTION);
    assert(ctx.eff_still_denom == 4000u);
    assert(strcmp(ctx.status_msg, "S:1/4000s") == 0);

    /* 5b. mock 遥测读取：CPU1 更新 still 遥测行 -> 仅首次 hits>0 / 0->非0 / 字段或 active_flags 变化时打日志 */
    {
        /* 初始全 0 不应重复打无意义 hits=0 日志 */
        uint32_t logs_zero = g_mock_safety.log_calls;
        (void)zvp_safety_poll_lens(&ctx);
        assert(g_mock_safety.log_calls == logs_zero);

        zvp_safety_still_stat_t sstat;
        memset(&sstat, 0, sizeof(sstat));
        sstat.still_hits   = 7u;
        sstat.last_orig_tv = 0x1600u;
        sstat.last_out_tv  = 0x1C00u;
        sstat.last_r0      = 2u;
        sstat.last_r1      = 2u; /* ZV-E10 P/A 拍照态 SET_SHUT_DRIVE_MODE 常为 2，不再阻断覆写 */
        sstat.last_mode    = 0u; /* EC_ctx+0x2e0 = 0 (拍照) */
        memcpy(g_mock_safety.still_stat_buf, &sstat, sizeof(sstat));

        uint32_t logs_before = g_mock_safety.log_calls;
        (void)zvp_safety_poll_lens(&ctx);
        assert(ctx.still_stat_seen && ctx.last_still_hits == 7u &&
               ctx.last_still_r0 == 2u && ctx.last_still_r1 == 2u && ctx.last_still_mode == 0u &&
               ctx.last_still_orig_tv == 0x1600u && ctx.last_still_out_tv == 0x1C00u);
        assert(g_mock_safety.log_calls == logs_before + 1u);

        /* 仅 hits 递增，其余字段和 flags 不变 -> 绝对不写日志（修复每 250ms 刷盘） */
        sstat.still_hits = 25u;
        memcpy(g_mock_safety.still_stat_buf, &sstat, sizeof(sstat));
        (void)zvp_safety_poll_lens(&ctx);
        assert(ctx.last_still_hits == 25u);
        assert(g_mock_safety.log_calls == logs_before + 1u);

        /* mode 切换为 1 (视频模式下原厂透传) -> 字段变化，输出 1 条 still 日志 */
        sstat.still_hits   = 30u;
        sstat.last_mode    = 1u;
        sstat.last_out_tv  = 0x1600u;
        memcpy(g_mock_safety.still_stat_buf, &sstat, sizeof(sstat));
        (void)zvp_safety_poll_lens(&ctx);
        assert(ctx.last_still_mode == 1u && ctx.last_still_out_tv == 0x1600u);
        assert(g_mock_safety.log_calls == logs_before + 2u);

        /* hits 先清 0 再变非 0（0->非0）应再次输出日志 */
        sstat.still_hits = 0u;
        memcpy(g_mock_safety.still_stat_buf, &sstat, sizeof(sstat));
        (void)zvp_safety_poll_lens(&ctx);
        assert(ctx.last_still_hits == 0u);
        assert(g_mock_safety.log_calls == logs_before + 2u);
        sstat.still_hits = 1u;
        memcpy(g_mock_safety.still_stat_buf, &sstat, sizeof(sstat));
        (void)zvp_safety_poll_lens(&ctx);
        assert(ctx.last_still_hits == 1u);
        assert(g_mock_safety.log_calls == logs_before + 3u);
    }

    /* 5c. 正常切为 OFF：清 flags 与 DRAM 覆盖（写序先清 flags 再清其他字段），但保留 Still BL 持久驻留 */
    ctx.preset = ZVP_SAFETY_PRESET_OFF;
    g_mock_safety.shm_write_cnt = 0u;
    assert(zvp_safety_apply(&ctx) == 0);
    assert(ctx.hooks_installed); /* 正常 OFF 绝不卸载 BL */
    assert(ctx.active_flags == 0u);
    assert(g_mock_safety.still_win[2] == 0x61u && g_mock_safety.still_win[3] == 0xF3u);
    assert(g_mock_safety.shm_write_cnt == 8u);
    assert(g_mock_safety.shm_write_addrs[0] == ZVP_SAFETY_SHM_PA + 4u &&
           g_mock_safety.shm_write_vals[0] == 0u);
    for (size_t i = 0u; i < 32u; i++) {
        assert(g_mock_safety.shm_buf[i] == 0u);
    }
    assert(g_mock_safety.ae_en_win[2] == 0u);

    /* 5d. 仅 zvp_safety_shutdown() 时才真正卸载 Still BL 还原原厂字节 */
    assert(zvp_safety_shutdown(&ctx) == 0);
    assert(!ctx.hooks_installed);
    assert(g_mock_safety.ae_en_win[2] == 0u);
    assert(g_mock_safety.ae_en_win[0] == 0x5Au && g_mock_safety.ae_en_win[3] == 0x5Au);
    memcpy(&ae_den, g_mock_safety.ae_den_win, sizeof(ae_den));
    memcpy(&ae_num, g_mock_safety.ae_num_win + 2u, sizeof(ae_num));
    assert(ae_den == 0u && ae_num == 0u);
    assert(g_mock_safety.still_win[2] == 0x0Au && g_mock_safety.still_win[3] == 0xF0u &&
           g_mock_safety.still_win[4] == 0x33u && g_mock_safety.still_win[5] == 0xFDu);

    /* 6. 快捷键 (DEL短按 / DEL长按 / FN双击) 与 变焦拨杆映射状态机 */
    zvp_input_state_t ist;
    zvp_input_init(&ist, ZVP_KEY_C1_DEFAULT);

    /* DEL 短按：拍摄态触发，回放态放行 */
    zvp_input_set_safety_hotkey(&ist, (uint8_t)ZVP_SAFETY_HK_DEL_SHORT);
    assert(zvp_input_process_key(&ist, ZVP_KEY_DELETE, true, 100u) ==
           (ZVP_ACT_CYCLE_SAFETY_SHUTTER | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&ist, ZVP_KEY_DELETE, false, 150u) == ZVP_ACT_CONSUME_SYS);
    ist.playback_active = true;
    assert(zvp_input_process_key(&ist, ZVP_KEY_DELETE, true, 200u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&ist, ZVP_KEY_DELETE, false, 240u) == ZVP_ACT_NONE);
    ist.playback_active = false;

    /* DEL 长按：短按回放给系统，长按 >=500ms tick 触发切换 */
    zvp_input_set_safety_hotkey(&ist, (uint8_t)ZVP_SAFETY_HK_DEL_LONG);
    assert(zvp_input_process_key(&ist, ZVP_KEY_DELETE, true, 1000u) ==
           (ZVP_ACT_DEFER_DEL | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&ist, ZVP_KEY_DELETE, false, 1180u) == ZVP_ACT_REPLAY_DEL);
    assert(zvp_input_process_key(&ist, ZVP_KEY_DELETE, true, 2000u) ==
           (ZVP_ACT_DEFER_DEL | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_tick(&ist, 2550u) == (ZVP_ACT_CYCLE_SAFETY_SHUTTER | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&ist, ZVP_KEY_DELETE, false, 2700u) == ZVP_ACT_CONSUME_SYS);

    /* FN 双击：单按只回放，450ms 内第二次短按回放关原厂菜单并切换预设 */
    zvp_input_set_safety_hotkey(&ist, (uint8_t)ZVP_SAFETY_HK_FN_DBL);
    assert(zvp_input_process_key(&ist, ZVP_KEY_FN, true, 3000u) ==
           (ZVP_ACT_DEFER_FN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&ist, ZVP_KEY_FN, false, 3080u) == ZVP_ACT_REPLAY_FN);
    assert(zvp_input_process_key(&ist, ZVP_KEY_FN, true, 3200u) ==
           (ZVP_ACT_DEFER_FN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&ist, ZVP_KEY_FN, false, 3260u) ==
           (ZVP_ACT_REPLAY_FN | ZVP_ACT_CYCLE_SAFETY_SHUTTER));

#if ZVP_FEAT_ZOOM_LEVER
    /* 变焦拨杆 W 设为安全快门切换：按下不转发虚拟键码 */
    zvp_input_set_zoom_map(&ist, ZVP_ZOOM_FUNC_SAFETY_SHUTTER, ZVP_ZOOM_FUNC_STOCK);
    assert(zvp_zoom_func_target_keycode(&ist, true) == 0u);
    assert(zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, true, 4000u) ==
           (ZVP_ACT_CYCLE_SAFETY_SHUTTER | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, false, 4100u) == ZVP_ACT_CONSUME_SYS);
#endif
}
#endif /* ZVP_FEAT_SAFETY_SHUTTER */

#if ZVP_FEAT_FOCUS_BRACKET
/* ----------------------------------------------------------------------------
 * 对焦包围 (Focus Bracketing) 状态机确定性单元测试
 * -------------------------------------------------------------------------- */
typedef struct mock_fb_hw {
    zvp_fb_lens_info_t lens;
    int32_t  focus_mode_set_calls;
    int32_t  last_focus_mode_set;
    int32_t  next_set_mode_rc;
    int32_t  step_start_calls;
    int32_t  step_stop_calls;
    zvp_fb_dir_t last_step_dir;
    uint8_t  last_step_size;
    bool     next_step_needs_stop;
    bool     next_step_limit;
    int32_t  next_step_rc;
    uint32_t s1_press_cnt;
    uint32_t s2_press_cnt;
    uint32_t rel_cnt;
    bool     keys_currently_held;
    bool     drive_running;
    bool     no_move;          /* 模拟相机受理了驱动但马达没动（指令被丢/顶到限位） */
    uint32_t write_seq;
    uint32_t exp_seq;
} mock_fb_hw_t;

static mock_fb_hw_t g_mock_fb;

static int mock_fb_read_lens(zvp_fb_lens_info_t *out_info)
{
    *out_info = g_mock_fb.lens;
    return 0;
}

static int mock_fb_set_mode(int32_t mode)
{
    g_mock_fb.focus_mode_set_calls++;
    g_mock_fb.last_focus_mode_set = mode;
    if (g_mock_fb.next_set_mode_rc != 0) {
        return g_mock_fb.next_set_mode_rc;
    }
    g_mock_fb.lens.focus_mode = mode;
    return 0;
}

static int mock_fb_step_start(zvp_fb_focus_method_t method, zvp_fb_dir_t dir, uint8_t step_size,
                              bool *out_needs_stop, bool *out_limit, uint32_t *out_diag)
{
    (void)method;
    g_mock_fb.step_start_calls++;
    g_mock_fb.last_step_dir = dir;
    g_mock_fb.last_step_size = step_size;
    if (out_diag) *out_diag = 0x1234u;
    if (out_limit) *out_limit = g_mock_fb.next_step_limit;
    if (g_mock_fb.next_step_limit) {
        if (out_needs_stop) *out_needs_stop = false;
        return 0;
    }
    if (g_mock_fb.next_step_rc != 0) {
        return g_mock_fb.next_step_rc;
    }
    if (out_needs_stop) *out_needs_stop = g_mock_fb.next_step_needs_stop;
    if (g_mock_fb.next_step_needs_stop) {
        g_mock_fb.drive_running = true;
    }
    if (g_mock_fb.no_move) {
        return 0;   /* 受理但不移动 */
    }
    g_mock_fb.lens.focus_dist += (dir == ZVP_FB_DIR_NEAR_TO_FAR) ? (int32_t)step_size * 10 : -(int32_t)step_size * 10;
    return 0;
}

static int mock_fb_step_stop(zvp_fb_dir_t dir)
{
    (void)dir;
    g_mock_fb.step_stop_calls++;
    g_mock_fb.drive_running = false;
    return 0;
}

static int mock_fb_shutter(zvp_fb_shutter_mode_t mode, bool s1, bool s2, bool rel)
{
    (void)mode;
    if (rel) {
        g_mock_fb.rel_cnt++;
        g_mock_fb.keys_currently_held = false;
        return 0;
    }
    if (s2) {
        g_mock_fb.s2_press_cnt++;
        g_mock_fb.keys_currently_held = true;
        return 0;
    }
    if (s1) {
        g_mock_fb.s1_press_cnt++;
        g_mock_fb.keys_currently_held = true;
    }
    return 0;
}

static uint32_t mock_fb_write_seq(void) { return g_mock_fb.write_seq; }
static uint32_t mock_fb_exp_seq(void)   { return g_mock_fb.exp_seq; }

static void test_focus_bracketing_logic(void)
{
    zvp_fb_platform_ops_t ops;
    memset(&ops, 0, sizeof(ops));
    ops.read_lens_info      = mock_fb_read_lens;
    ops.set_focus_mode      = mock_fb_set_mode;
    ops.step_focus_start    = mock_fb_step_start;
    ops.step_focus_stop     = mock_fb_step_stop;
    ops.trigger_shutter     = mock_fb_shutter;
    ops.get_write_still_seq = mock_fb_write_seq;
    ops.get_exposure_seq    = mock_fb_exp_seq;

    zvp_fb_ctx_t ctx;
    zvp_fb_init(&ctx, &ops);
    assert(ctx.initialized);
    assert(ctx.state == ZVP_FB_STATE_IDLE);
    assert(!zvp_fb_is_running(&ctx));
    /* 自引用重初始化回归：传入 &ctx.ops 不得将 ops 清空 */
    zvp_fb_init(&ctx, &ctx.ops);
    assert(ctx.ops.read_lens_info == mock_fb_read_lens);
    assert(ctx.ops.set_focus_mode == mock_fb_set_mode);
    assert(ctx.ops.step_focus_start == mock_fb_step_start);
    assert(ctx.ops.step_focus_stop == mock_fb_step_stop);
    assert(ctx.ops.trigger_shutter == mock_fb_shutter);
    assert(ctx.ops.get_write_still_seq == mock_fb_write_seq);
    assert(ctx.ops.get_exposure_seq == mock_fb_exp_seq);

    /* 1. 配置边界限幅验证 */
    zvp_fb_config_t cfg;
    zvp_fb_default_config(&cfg);
    cfg.shot_count = 1u;
    cfg.step_size  = 99u;
    cfg.settle_ms  = 5000u;
    zvp_fb_set_config(&ctx, &cfg);
    assert(ctx.cfg.shot_count == ZVP_FB_SHOTS_MIN);
    assert(ctx.cfg.step_size == ZVP_FB_STEP_MAX);
    assert(ctx.cfg.settle_ms == ZVP_FB_SETTLE_MAX_MS);

    /* 2. 前置校验：无电子触点镜头 / 回放态拦截 */
    memset(&g_mock_fb, 0, sizeof(g_mock_fb));
    assert(zvp_fb_start(&ctx, 100u) == 0);
    zvp_fb_tick(&ctx, 100u);
    assert(ctx.state == ZVP_FB_STATE_ERROR && ctx.last_err == ZVP_FB_ERR_NO_ELECTRONIC_LENS);

    zvp_fb_ack_finished(&ctx);
    assert(ctx.state == ZVP_FB_STATE_IDLE);
    g_mock_fb.lens.has_electronic_lens = true;
    g_mock_fb.lens.in_playback = true;
    assert(zvp_fb_start(&ctx, 200u) == 0);
    zvp_fb_tick(&ctx, 200u);
    assert(ctx.state == ZVP_FB_STATE_ERROR && ctx.last_err == ZVP_FB_ERR_IN_PLAYBACK);

    /* 3. 完整 3 张拍摄闭环（AF(2) 自动切 MF(1) -> S1 -> S2 -> Release -> WriteStill -> FocusDrive 脉冲+停止 -> Settle -> 恢复 AF(2)） */
    zvp_fb_ack_finished(&ctx);
    memset(&g_mock_fb, 0, sizeof(g_mock_fb));
    g_mock_fb.lens.has_electronic_lens = true;
    g_mock_fb.lens.focal_x10 = 160u;
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_AF; /* 实机 AF=2 */
    g_mock_fb.lens.focus_mode_valid = true;
    g_mock_fb.lens.focus_dist = 100;
    /* fdist 无效 -> 自动包围回退为「归位 + 盲步进」，本用例验证的是快门闭环 */
    g_mock_fb.lens.focus_dist_valid = false;
    g_mock_fb.next_step_needs_stop = true;

    zvp_fb_default_config(&cfg);
    cfg.shot_count = 3u;
    cfg.step_size  = 4u;
    cfg.settle_ms  = 200u;
    cfg.direction  = ZVP_FB_DIR_NEAR_TO_FAR;
    cfg.auto_switch_mf = true;
    zvp_fb_set_config(&ctx, &cfg);

    uint64_t t = 1000u;
    assert(zvp_fb_start(&ctx, t) == 0);
    zvp_fb_tick(&ctx, t); /* PRECHECK -> 切入 MF(1) -> SWITCH_MF_WAIT */
    assert(ctx.state == ZVP_FB_STATE_SWITCH_MF_WAIT &&
           g_mock_fb.focus_mode_set_calls == 1 &&
           g_mock_fb.last_focus_mode_set == ZVP_FB_FOCUS_MODE_MF);

    t += ZVP_FB_POST_MF_WAIT_MS;
    zvp_fb_tick(&ctx, t); /* -> 归位 STEP_START */
    assert(ctx.state == ZVP_FB_STATE_STEP_START && ctx.homing);
    zvp_fb_tick(&ctx, t); /* -> 归位 STEP_STOP_WAIT */
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
    t += ZVP_FB_STEP_GAP_MS;
    zvp_fb_tick(&ctx, t); /* 归位完成 -> SHOOT_S1 */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1 && !ctx.homing);

    for (uint32_t shot = 0u; shot < 3u; shot++) {
        zvp_fb_tick(&ctx, t); /* S1 press -> SHOOT_S2 */
        assert(ctx.state == ZVP_FB_STATE_SHOOT_S2 && g_mock_fb.s1_press_cnt == shot + 1u);
        t += ZVP_FB_S1_HOLD_MS;
        zvp_fb_tick(&ctx, t); /* S2 press -> SHOOT_ARM_WAIT（等待受理曝光后才允许释放） */
        assert(ctx.state == ZVP_FB_STATE_SHOOT_ARM_WAIT && g_mock_fb.s2_press_cnt == shot + 1u);
        assert(g_mock_fb.rel_cnt == shot); /* 未受理曝光前严禁释放 */
        g_mock_fb.exp_seq++;  /* 模拟相机受理曝光 */
        zvp_fb_tick(&ctx, t); /* ARM -> SHOOT_REL */
        assert(ctx.state == ZVP_FB_STATE_SHOOT_REL);
        t += ZVP_FB_S2_HOLD_MS;
        zvp_fb_tick(&ctx, t); /* release -> WAIT_CAPTURE */
        assert(ctx.state == ZVP_FB_STATE_WAIT_CAPTURE && g_mock_fb.rel_cnt == shot + 1u);

        g_mock_fb.write_seq++;
        t += 50u;
        zvp_fb_tick(&ctx, t);
        if (shot < 2u) {
            assert(ctx.state == ZVP_FB_STATE_STEP_START && ctx.shots_done == shot + 1u);
            /* 写卡后 800ms 收尾窗内不得驱动对焦 */
            zvp_fb_tick(&ctx, t + 100u);
            assert(ctx.state == ZVP_FB_STATE_STEP_START && g_mock_fb.step_start_calls == (int32_t)(1u + shot));
            t += 800u;
            zvp_fb_tick(&ctx, t); /* 解除等待 -> STEP_STOP_WAIT（单发自停，不下发假 STOP） */
            assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT && g_mock_fb.step_stop_calls == 0);
            t += ZVP_FB_STEP_GAP_MS;
            zvp_fb_tick(&ctx, t); /* STEP_STOP_WAIT -> SETTLE */
            assert(ctx.state == ZVP_FB_STATE_SETTLE && g_mock_fb.step_stop_calls == 0);
            t += 200u;
            zvp_fb_tick(&ctx, t); /* SETTLE -> SHOOT_S1 */
            assert(ctx.state == ZVP_FB_STATE_SHOOT_S1);
        } else {
            assert(ctx.state == ZVP_FB_STATE_DONE && ctx.shots_done == 3u);
        }
    }
    /* 3 张含 1 次开拍前反向归位：共 3 次步进（归位 1 + 张间 2），全程不发 spd=0 假 STOP，净位移 -40+40+40 */
    assert(g_mock_fb.step_start_calls == 3 && g_mock_fb.step_stop_calls == 0);
    assert(g_mock_fb.focus_mode_set_calls == 2 && g_mock_fb.last_focus_mode_set == ZVP_FB_FOCUS_MODE_AF); /* 已恢复 AF */
    assert(g_mock_fb.lens.focus_dist == 140);

    /* 4. 拍摄途中用户强行停止：确保释放按键、不发假 STOP、恢复原对焦模式 */
    zvp_fb_ack_finished(&ctx);
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_AF;
    t = 5000u;
    assert(zvp_fb_start(&ctx, t) == 0);
    zvp_fb_tick(&ctx, t);
    t += ZVP_FB_POST_MF_WAIT_MS;
    zvp_fb_tick(&ctx, t); /* -> 归位 STEP_START */
    zvp_fb_tick(&ctx, t); /* -> 归位 STEP_STOP_WAIT */
    t += ZVP_FB_STEP_GAP_MS;
    zvp_fb_tick(&ctx, t); /* -> SHOOT_S1 */
    zvp_fb_tick(&ctx, t); /* SHOOT_S1 -> SHOOT_S2 (key held!) */
    assert(g_mock_fb.keys_currently_held);
    assert(zvp_fb_stop(&ctx, false, ZVP_FB_ERR_NONE) == 0);
    assert(ctx.state == ZVP_FB_STATE_ABORTED);
    assert(!g_mock_fb.keys_currently_held);
    assert(g_mock_fb.step_stop_calls == 0);
    assert(g_mock_fb.lens.focus_mode == ZVP_FB_FOCUS_MODE_AF);

    /* 5. 马达限位触发提前优雅结束 + 单步测试校验 */
    zvp_fb_ack_finished(&ctx);
    g_mock_fb.next_step_limit = true;
    t = 6000u;
    assert(zvp_fb_start(&ctx, t) == 0);
    zvp_fb_tick(&ctx, t); /* PRECHECK */
    t += ZVP_FB_POST_MF_WAIT_MS;
    zvp_fb_tick(&ctx, t); /* -> 归位 STEP_START */
    zvp_fb_tick(&ctx, t); /* 归位阶段触限位不结束拍摄，经 280ms 等待后进入 S1 */
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
    t += ZVP_FB_STEP_GAP_MS;
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1);
    zvp_fb_tick(&ctx, t); /* S1 -> S2 */
    t += ZVP_FB_S1_HOLD_MS;
    zvp_fb_tick(&ctx, t); /* S2 -> ARM_WAIT */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_ARM_WAIT);
    g_mock_fb.exp_seq++;
    zvp_fb_tick(&ctx, t); /* ARM -> REL */
    t += ZVP_FB_S2_HOLD_MS;
    zvp_fb_tick(&ctx, t); /* REL -> WAIT */
    g_mock_fb.write_seq++;
    t += 50u;
    zvp_fb_tick(&ctx, t); /* WAIT -> STEP_START（收尾窗内不驱动） */
    t += 800u;
    zvp_fb_tick(&ctx, t); /* hit_limit -> DONE */
    assert(ctx.state == ZVP_FB_STATE_DONE && ctx.hit_limit);
    assert(g_mock_fb.step_stop_calls == 0);

    /* 5b. 单步测试校验：AF 下单步自动切 MF 并等待后步进且停留在 MF；MF 下单步直接步进且不发假 STOP */
    zvp_fb_ack_finished(&ctx);
    g_mock_fb.next_step_limit = false;
    g_mock_fb.next_step_needs_stop = true;
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_AF;
    int prev_starts = g_mock_fb.step_start_calls;
    assert(zvp_fb_manual_step_once(&ctx, ZVP_FB_DIR_FAR_TO_NEAR, 7000u) == 0);
    assert(ctx.state == ZVP_FB_STATE_SWITCH_MF_WAIT);
    assert(g_mock_fb.lens.focus_mode == ZVP_FB_FOCUS_MODE_MF);
    zvp_fb_tick(&ctx, 7000u + ZVP_FB_POST_MF_WAIT_MS);
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
    zvp_fb_tick(&ctx, 7000u + ZVP_FB_POST_MF_WAIT_MS + ZVP_FB_STEP_GAP_MS);
    assert(ctx.state == ZVP_FB_STATE_IDLE &&
           g_mock_fb.step_start_calls == prev_starts + 1 &&
           g_mock_fb.step_stop_calls == 0);
    assert(g_mock_fb.last_step_dir == ZVP_FB_DIR_FAR_TO_NEAR);
    assert(g_mock_fb.lens.focus_mode == ZVP_FB_FOCUS_MODE_MF); /* 保持停留在 MF */

    /* 已在 MF 下直接触发第二步单步微调 */
    assert(zvp_fb_manual_step_once(&ctx, ZVP_FB_DIR_NEAR_TO_FAR, 7500u) == 0);
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
    zvp_fb_tick(&ctx, 7500u + ZVP_FB_STEP_GAP_MS);
    assert(ctx.state == ZVP_FB_STATE_IDLE &&
           g_mock_fb.step_start_calls == prev_starts + 2 &&
           g_mock_fb.step_stop_calls == 0);
    assert(g_mock_fb.last_step_dir == ZVP_FB_DIR_NEAR_TO_FAR);

    /* 6. 切入 MF 失败必须直接报错中止（绝不吞错），并校验错误名格式化 */
    zvp_fb_ack_finished(&ctx);
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_AF;
    g_mock_fb.next_set_mode_rc = -5;
    assert(zvp_fb_start(&ctx, 8000u) == 0);
    zvp_fb_tick(&ctx, 8000u);
    assert(ctx.state == ZVP_FB_STATE_ERROR && ctx.last_err == ZVP_FB_ERR_FOCUS_CMD_FAILED);
    assert(ctx.last_diag_rc == (uint32_t)-5);
    assert(strcmp(zvp_fb_err_name(ZVP_FB_ERR_IN_PLAYBACK), "IN_PLAYBACK") == 0);
    assert(strcmp(zvp_fb_err_name(ZVP_FB_ERR_FOCUS_CMD_FAILED), "FOCUS_CMD_FAILED") == 0);
}

/* 遥控快门释放时序：必须等到相机受理曝光（曝光序号变化）后再发 stopCapture，
 * 否则释放被丢弃、遥控键状态残留"按住"，后续 startStillCaptureBT 被静默忽略。 */
static void test_focus_bracket_release_after_exposure(void)
{
    zvp_fb_platform_ops_t ops;
    memset(&ops, 0, sizeof(ops));
    ops.read_lens_info      = mock_fb_read_lens;
    ops.set_focus_mode      = mock_fb_set_mode;
    ops.step_focus_start    = mock_fb_step_start;
    ops.step_focus_stop     = mock_fb_step_stop;
    ops.trigger_shutter     = mock_fb_shutter;
    ops.get_write_still_seq = mock_fb_write_seq;
    ops.get_exposure_seq    = mock_fb_exp_seq;

    zvp_fb_ctx_t ctx;
    zvp_fb_init(&ctx, &ops);

    memset(&g_mock_fb, 0, sizeof(g_mock_fb));
    g_mock_fb.lens.has_electronic_lens = true;
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_MF;
    g_mock_fb.lens.focus_mode_valid = true;
    g_mock_fb.next_step_needs_stop = false;

    zvp_fb_config_t cfg;
    zvp_fb_default_config(&cfg);
    cfg.shot_count = 2u;
    cfg.auto_switch_mf = false;
    zvp_fb_set_config(&ctx, &cfg);

    uint64_t t = 1000u;
    assert(zvp_fb_start(&ctx, t) == 0);
    zvp_fb_tick(&ctx, t);        /* PRECHECK -> 归位 STEP_START */
    assert(ctx.state == ZVP_FB_STATE_STEP_START && ctx.homing);
    zvp_fb_tick(&ctx, t);        /* 归位 -> STEP_STOP_WAIT (280ms) */
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
    t += ZVP_FB_STEP_GAP_MS;
    zvp_fb_tick(&ctx, t);        /* 归位完成 -> SHOOT_S1 */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1 && !ctx.homing);
    zvp_fb_tick(&ctx, t);        /* S1 -> SHOOT_S2 */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S2);
    t += ZVP_FB_S1_HOLD_MS;
    zvp_fb_tick(&ctx, t);        /* S2 -> SHOOT_ARM_WAIT */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_ARM_WAIT);
    assert(g_mock_fb.s2_press_cnt == 1u && g_mock_fb.rel_cnt == 0u);

    /* 相机未受理曝光期间：连续 tick 均不得释放 */
    for (uint32_t i = 1u; i <= 6u; i++) {
        zvp_fb_tick(&ctx, t + i * 180u);
        assert(ctx.state == ZVP_FB_STATE_SHOOT_ARM_WAIT);
        assert(g_mock_fb.rel_cnt == 0u);
    }

    /* 受理曝光后进入 REL，并在 S2_HOLD 后释放 */
    g_mock_fb.exp_seq++;
    zvp_fb_tick(&ctx, t + 1200u);
    assert(ctx.state == ZVP_FB_STATE_SHOOT_REL && g_mock_fb.rel_cnt == 0u);
    zvp_fb_tick(&ctx, t + 1200u + ZVP_FB_S2_HOLD_MS);
    assert(ctx.state == ZVP_FB_STATE_WAIT_CAPTURE && g_mock_fb.rel_cnt == 1u);

    g_mock_fb.write_seq++;
    zvp_fb_tick(&ctx, t + 1300u);
    assert(ctx.state == ZVP_FB_STATE_STEP_START && ctx.shots_done == 1u);

    /* 第 2 张：写卡收尾窗内不驱动，收尾完成后经 STEP_STOP_WAIT -> SETTLE -> SHOOT_S1，超时后仍强制释放 */
    zvp_fb_tick(&ctx, t + 1400u);       /* 仍在收尾窗，状态保持 STEP_START */
    assert(ctx.state == ZVP_FB_STATE_STEP_START);
    zvp_fb_tick(&ctx, t + 2200u);       /* 收尾完成 -> STEP_STOP_WAIT */
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
    zvp_fb_tick(&ctx, t + 2200u + ZVP_FB_STEP_GAP_MS); /* -> SETTLE */
    assert(ctx.state == ZVP_FB_STATE_SETTLE);
    uint64_t t2 = t + 2200u + ZVP_FB_STEP_GAP_MS + cfg.settle_ms;
    zvp_fb_tick(&ctx, t2);              /* SETTLE -> SHOOT_S1 */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1);
    zvp_fb_tick(&ctx, t2);              /* S1 -> SHOOT_S2 */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S2);
    t2 += ZVP_FB_S1_HOLD_MS;
    zvp_fb_tick(&ctx, t2);              /* S2 -> SHOOT_ARM_WAIT */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_ARM_WAIT && g_mock_fb.rel_cnt == 1u);

    zvp_fb_tick(&ctx, t2 + ZVP_FB_SHUTTER_ARM_TIMEOUT_MS);
    assert(ctx.state == ZVP_FB_STATE_SHOOT_REL); /* 超时兜底释放 */
    zvp_fb_tick(&ctx, t2 + ZVP_FB_SHUTTER_ARM_TIMEOUT_MS + ZVP_FB_S2_HOLD_MS);
    assert(ctx.state == ZVP_FB_STATE_WAIT_CAPTURE && g_mock_fb.rel_cnt == 2u);

    zvp_fb_tick(&ctx, t2 + ZVP_FB_SHUTTER_ARM_TIMEOUT_MS + ZVP_FB_S2_HOLD_MS +
                          ZVP_FB_CAPTURE_TIMEOUT_MS);
    assert(ctx.state == ZVP_FB_STATE_ERROR && ctx.last_err == ZVP_FB_ERR_CAPTURE_TIMEOUT);
    assert(!g_mock_fb.keys_currently_held);

    zvp_fb_ack_finished(&ctx);
    assert(ctx.state == ZVP_FB_STATE_IDLE);
}

/* 手动预设对焦点：闭环驱动到 fdist 目标，张数由预设点数量决定 */
static void test_focus_bracket_preset_points(void)
{
    zvp_fb_platform_ops_t ops;
    memset(&ops, 0, sizeof(ops));
    ops.read_lens_info      = mock_fb_read_lens;
    ops.set_focus_mode      = mock_fb_set_mode;
    ops.step_focus_start    = mock_fb_step_start;
    ops.step_focus_stop     = mock_fb_step_stop;
    ops.trigger_shutter     = mock_fb_shutter;
    ops.get_write_still_seq = mock_fb_write_seq;
    ops.get_exposure_seq    = mock_fb_exp_seq;

    zvp_fb_ctx_t ctx;
    zvp_fb_init(&ctx, &ops);
    memset(&g_mock_fb, 0, sizeof(g_mock_fb));
    g_mock_fb.lens.has_electronic_lens = true;
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_MF;
    g_mock_fb.lens.focus_mode_valid = true;
    g_mock_fb.lens.focus_dist_valid = true;
    g_mock_fb.lens.focus_dist = 520;
    g_mock_fb.next_step_needs_stop = true;

    zvp_fb_config_t cfg;
    zvp_fb_default_config(&cfg);
    cfg.auto_switch_mf = false;
    cfg.step_size = 2u;               /* mock 每次步进 20 单位，正好命中目标 */
    cfg.shot_count = 2u;              /* 应被预设点数量 3 覆盖 */
    zvp_fb_set_config(&ctx, &cfg);

    ctx.preset_fd[0] = 500;
    ctx.preset_fd[1] = 480;
    ctx.preset_fd[2] = 520;             /* 第 3 点大于 480：验证离散 280ms 多步与 NEAR_TO_FAR 方向 */
    ctx.preset_count = 3u;

    uint64_t t = 2000u;
    assert(zvp_fb_start(&ctx, t) == 0);
    assert(ctx.shots_planned == 3u && ctx.preset_active && ctx.preset_target == 500);

    /* 第 1 点：520 -> 500 (FAR_TO_NEAR, 1 步) */
    zvp_fb_tick(&ctx, t);                 /* PRECHECK -> STEP_START（预设模式不归位） */
    assert(ctx.state == ZVP_FB_STATE_STEP_START);
    zvp_fb_tick(&ctx, t);                 /* 寻的 -> STEP_STOP_WAIT */
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT && g_mock_fb.last_step_dir == ZVP_FB_DIR_FAR_TO_NEAR);
    t += ZVP_FB_STEP_GAP_MS;
    zvp_fb_tick(&ctx, t);                 /* 到位 -> SHOOT_S1 */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1 && g_mock_fb.lens.focus_dist == 500);
    zvp_fb_tick(&ctx, t);
    t += ZVP_FB_S1_HOLD_MS;
    zvp_fb_tick(&ctx, t);
    g_mock_fb.exp_seq++;
    zvp_fb_tick(&ctx, t);
    t += ZVP_FB_S2_HOLD_MS;
    zvp_fb_tick(&ctx, t);
    g_mock_fb.write_seq++;
    t += 50u;
    zvp_fb_tick(&ctx, t);                 /* shot 1 done -> STEP_START (target=480) */
    assert(ctx.shots_done == 1u && ctx.state == ZVP_FB_STATE_STEP_START && ctx.preset_target == 480);

    /* 第 2 点：500 -> 480 (FAR_TO_NEAR, 1 步) */
    t += 800u;
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT && g_mock_fb.last_step_dir == ZVP_FB_DIR_FAR_TO_NEAR);
    t += ZVP_FB_STEP_GAP_MS;
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1 && g_mock_fb.lens.focus_dist == 480);
    zvp_fb_tick(&ctx, t);
    t += ZVP_FB_S1_HOLD_MS;
    zvp_fb_tick(&ctx, t);
    g_mock_fb.exp_seq++;
    zvp_fb_tick(&ctx, t);
    t += ZVP_FB_S2_HOLD_MS;
    zvp_fb_tick(&ctx, t);
    g_mock_fb.write_seq++;
    t += 50u;
    zvp_fb_tick(&ctx, t);                 /* shot 2 done -> STEP_START (target=520) */
    assert(ctx.shots_done == 2u && ctx.state == ZVP_FB_STATE_STEP_START && ctx.preset_target == 520);

    /* 第 3 点：480 -> 500 -> 520 (NEAR_TO_FAR, 按 280ms 节拍离散走 2 步且不发假 STOP) */
    t += 800u;
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT && g_mock_fb.last_step_dir == ZVP_FB_DIR_NEAR_TO_FAR);
    t += ZVP_FB_STEP_GAP_MS;
    zvp_fb_tick(&ctx, t);                 /* 500 未到位 -> 回 STEP_START */
    assert(ctx.state == ZVP_FB_STATE_STEP_START && g_mock_fb.lens.focus_dist == 500);
    zvp_fb_tick(&ctx, t);                 /* 第 2 步 -> STEP_STOP_WAIT */
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
    t += ZVP_FB_STEP_GAP_MS;
    zvp_fb_tick(&ctx, t);                 /* 520 到位 -> SHOOT_S1 */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1 && g_mock_fb.lens.focus_dist == 520);
    zvp_fb_tick(&ctx, t);
    t += ZVP_FB_S1_HOLD_MS;
    zvp_fb_tick(&ctx, t);
    g_mock_fb.exp_seq++;
    zvp_fb_tick(&ctx, t);
    t += ZVP_FB_S2_HOLD_MS;
    zvp_fb_tick(&ctx, t);
    g_mock_fb.write_seq++;
    t += 50u;
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_DONE && ctx.shots_done == 3u);
    assert(g_mock_fb.lens.focus_dist == 520);
    assert(g_mock_fb.s2_press_cnt == 3u && g_mock_fb.rel_cnt == 3u);
    assert(g_mock_fb.step_stop_calls == 0);
    zvp_fb_ack_finished(&ctx);
}

/* AF 模式下记录对焦点：fdist 恒为哨兵，必须临时切 MF 读到真实值再切回 */
static void test_focus_bracket_preset_add_af_switch(void)
{
    zvp_fb_platform_ops_t ops;
    memset(&ops, 0, sizeof(ops));
    ops.read_lens_info = mock_fb_read_lens;
    ops.set_focus_mode = mock_fb_set_mode;

    zvp_fb_ctx_t ctx;
    zvp_fb_init(&ctx, &ops);
    ctx.preset_count = 0u;
    ctx.preset_add_pending = false;
    memset(&g_mock_fb, 0, sizeof(g_mock_fb));
    g_mock_fb.lens.has_electronic_lens = true;
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_AF;
    g_mock_fb.lens.focus_mode_valid = true;
    g_mock_fb.lens.focus_dist = 65536000;   /* AF 模式下的哨兵读数 */
    g_mock_fb.lens.focus_dist_valid = true;

    uint64_t t = 1000u;
    /* AF 模式请求记录 -> 挂起并切 MF，尚未记录 */
    assert(zvp_fb_preset_request_add(&ctx, t) == 0);
    assert(ctx.preset_add_pending);
    assert(ctx.preset_count == 0u);
    assert(g_mock_fb.focus_mode_set_calls == 1);
    assert(g_mock_fb.last_focus_mode_set == ZVP_FB_FOCUS_MODE_MF);

    /* 切 MF 后 450ms 内不读取，避免拿到旧哨兵值 */
    assert(zvp_fb_preset_poll_pending(&ctx, t + 100u) == 0);
    assert(zvp_fb_preset_poll_pending(&ctx, t + 400u) == 0);
    assert(ctx.preset_count == 0u);

    /* 模拟读数更新为真实镜片位置，450ms 后记录成功并切回 AF */
    g_mock_fb.lens.focus_dist = 480;
    assert(zvp_fb_preset_poll_pending(&ctx, t + ZVP_FB_POST_MF_WAIT_MS) == 1);
    assert(ctx.preset_count == 1u && ctx.preset_fd[0] == 480);
    assert(!ctx.preset_add_pending);
    assert(g_mock_fb.focus_mode_set_calls == 2);
    assert(g_mock_fb.last_focus_mode_set == ZVP_FB_FOCUS_MODE_AF);

    /* MF 模式直接记录，不应再切换模式 */
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_MF;
    g_mock_fb.lens.focus_dist = 520;
    int set_before = g_mock_fb.focus_mode_set_calls;
    assert(zvp_fb_preset_request_add(&ctx, t + 400u) == 1);
    assert(ctx.preset_count == 2u && ctx.preset_fd[1] == 520);
    assert(g_mock_fb.focus_mode_set_calls == set_before);

    /* 撤销与清空 */
    assert(zvp_fb_preset_undo(&ctx) == 1u);
    assert(zvp_fb_preset_undo(&ctx) == 0u);
    assert(zvp_fb_preset_undo(&ctx) == 0u);  /* 空撤销不越界 */
    ctx.preset_fd[0] = 400;
    ctx.preset_count = 1u;
    zvp_fb_preset_clear(&ctx);
    assert(ctx.preset_count == 0u);

    /* 超时：切 MF 失败导致读数始终不可用，超时放弃并尝试切回原模式 */
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_AF;
    g_mock_fb.lens.focus_dist = 65536000;
    g_mock_fb.next_set_mode_rc = -1;   /* 相机拒绝切 MF */
    uint64_t t2 = 5000u;
    int set_before2 = g_mock_fb.focus_mode_set_calls;
    assert(zvp_fb_preset_request_add(&ctx, t2) == 0);
    assert(ctx.preset_add_pending);
    assert(zvp_fb_preset_poll_pending(&ctx, t2 + ZVP_FB_PRESET_ADD_TIMEOUT_MS + 50u) == -1);
    assert(!ctx.preset_add_pending);
    assert(ctx.preset_count == 0u);
    /* 超时后仍应尝试切回原 AF 模式 */
    assert(g_mock_fb.last_focus_mode_set == ZVP_FB_FOCUS_MODE_AF);
    assert(g_mock_fb.focus_mode_set_calls == set_before2 + 2);
    g_mock_fb.next_set_mode_rc = 0;
}

/* 自动包围单张推进：S1 -> S2 -> ARM -> REL -> WAIT -> 下一状态 */
static void fb_test_shoot_one(zvp_fb_ctx_t *ctx, uint64_t *t)
{
    zvp_fb_tick(ctx, *t);                 /* S1 -> S2 */
    assert(ctx->state == ZVP_FB_STATE_SHOOT_S2);
    *t += ZVP_FB_S1_HOLD_MS;
    zvp_fb_tick(ctx, *t);                 /* S2 -> ARM */
    g_mock_fb.exp_seq++;
    zvp_fb_tick(ctx, *t);                 /* ARM -> REL */
    *t += ZVP_FB_S2_HOLD_MS;
    zvp_fb_tick(ctx, *t);                 /* REL -> WAIT */
    g_mock_fb.write_seq++;
    *t += 50u;
    zvp_fb_tick(ctx, *t);                 /* WAIT -> 完成或下一状态 */
}

/* 自动包围：按 1~10 档查表映射 (spd, repeat)，每步固定 280ms 自停、绝不发假 STOP，
 * 全部连发后再进 SETTLE 等满 cfg.settle_ms，取停稳后 fdist 更新并判限位。 */
static void test_focus_bracket_auto_bracket(void)
{
    zvp_fb_platform_ops_t ops;
    memset(&ops, 0, sizeof(ops));
    ops.read_lens_info      = mock_fb_read_lens;
    ops.set_focus_mode      = mock_fb_set_mode;
    ops.step_focus_start    = mock_fb_step_start;
    ops.step_focus_stop     = mock_fb_step_stop;
    ops.trigger_shutter     = mock_fb_shutter;
    ops.get_write_still_seq = mock_fb_write_seq;
    ops.get_exposure_seq    = mock_fb_exp_seq;

    zvp_fb_ctx_t ctx;
    zvp_fb_config_t cfg;

    /* ---- 用例 0：1~10 档 (spd, repeat) 真相映射表及越界钳位 ---- */
    {
        static const struct { uint8_t inc; int spd; uint8_t rep; } k_map[] = {
            { 0u,  0, 1u }, /* 低于下界钳位到 1 */
            { 1u,  0, 1u }, { 2u,  0, 2u }, { 3u,  0, 3u },
            { 4u,  2, 1u }, { 5u,  3, 1u }, { 6u,  3, 2u },
            { 7u,  3, 3u }, { 8u,  3, 4u }, { 9u,  3, 6u },
            { 10u, 3, 8u }, { 11u, 3, 8u } /* 高于上界钳位到 10 */
        };
        for (uint32_t i = 0u; i < sizeof(k_map) / sizeof(k_map[0]); i++) {
            int spd = -1;
            uint8_t rep = 0u;
            zvp_fb_step_profile(k_map[i].inc, &spd, &rep);
            assert(spd == k_map[i].spd && rep == k_map[i].rep);
            assert(zvp_fb_calc_pulse_ms(k_map[i].inc) == (uint32_t)k_map[i].rep * ZVP_FB_STEP_GAP_MS);
        }
    }

    /* ---- 用例 1：0→+ 档位 6 (spd=3, rep=2) 三张，280ms 不追帧间隔 + SETTLE 后才更新/拍摄 ---- */
    zvp_fb_init(&ctx, &ops);
    memset(&g_mock_fb, 0, sizeof(g_mock_fb));
    g_mock_fb.lens.has_electronic_lens = true;
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_MF;
    g_mock_fb.lens.focus_mode_valid = true;
    g_mock_fb.lens.focus_dist_valid = true;
    g_mock_fb.lens.focus_dist = 2000;
    g_mock_fb.next_step_needs_stop = true;

    zvp_fb_default_config(&cfg);
    cfg.auto_switch_mf = false;
    cfg.step_size  = 6u;               /* (spd=3, rep=2) -> 每张 2 发，总预计 560ms */
    cfg.settle_ms  = 300u;
    cfg.shot_count = 3u;
    cfg.order      = ZVP_FB_ORDER_0_TO_PLUS;
    zvp_fb_set_config(&ctx, &cfg);

    uint64_t t = 3000u;
    assert(zvp_fb_start(&ctx, t) == 0);
    zvp_fb_tick(&ctx, t);             /* PRECHECK -> STEP_START */
    assert(ctx.state == ZVP_FB_STATE_STEP_START);
    assert(ctx.preset_active && ctx.auto_bracket && !ctx.auto_three);
    assert(ctx.preset_count == 0u);
    assert(ctx.auto_base_fd == 2000);
    assert(ctx.auto_step_pulse_ms == 2u * ZVP_FB_STEP_GAP_MS);
    assert(ctx.shots_planned == 3u);
    assert(!ctx.homing_pending);

    zvp_fb_tick(&ctx, t);             /* 第 1 张：当前焦点，不驱动 */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1);
    assert(g_mock_fb.step_start_calls == 0);
    fb_test_shoot_one(&ctx, &t);
    assert(ctx.shots_done == 1u);
    assert(ctx.state == ZVP_FB_STATE_STEP_START);
    assert(ctx.auto_repeat_left == 1u);

    for (uint32_t shot = 1u; shot < 3u; shot++) {
        t += 800u;                    /* 写卡收尾窗 */
        zvp_fb_tick(&ctx, t);         /* 第 1 发 -> STEP_STOP_WAIT */
        assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
        assert(g_mock_fb.last_step_dir == ZVP_FB_DIR_NEAR_TO_FAR);
        assert(ctx.step_pulse_ms == ZVP_FB_STEP_GAP_MS);
        /* 故意超过 280ms (等 400ms) 再 tick，验证不因上步超期而压缩下一发 280ms 间隔 */
        t += ZVP_FB_STEP_GAP_MS + 120u;
        zvp_fb_tick(&ctx, t);         /* 第 1 发完成 -> 回 STEP_START */
        assert(ctx.state == ZVP_FB_STATE_STEP_START && ctx.auto_repeat_left == 0u);

        zvp_fb_tick(&ctx, t);         /* 第 2 发 -> STEP_STOP_WAIT */
        assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
        /* 即使上一发延迟 120ms，不到 280ms 绝不提前完成 */
        zvp_fb_tick(&ctx, t + ZVP_FB_STEP_GAP_MS - 1u);
        assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
        t += ZVP_FB_STEP_GAP_MS;
        zvp_fb_tick(&ctx, t);         /* 全部连发完成 -> 必须进 SETTLE */
        assert(ctx.state == ZVP_FB_STATE_SETTLE);
        /* SETTLE 未满前不得读数更新 auto_last_fd 或进 SHOOT_S1 */
        zvp_fb_tick(&ctx, t + cfg.settle_ms - 1u);
        assert(ctx.state == ZVP_FB_STATE_SETTLE);
        t += cfg.settle_ms;
        zvp_fb_tick(&ctx, t);         /* SETTLE 完成 -> 停稳判限位后进 SHOOT_S1 */
        assert(ctx.state == ZVP_FB_STATE_SHOOT_S1);
        assert(ctx.auto_last_fd == 2000 + (int32_t)shot * 120);
        assert(!ctx.auto_step_pending);
        fb_test_shoot_one(&ctx, &t);
        assert(ctx.shots_done == shot + 1u);
    }
    assert(ctx.state == ZVP_FB_STATE_DONE && ctx.shots_done == 3u);
    assert(g_mock_fb.lens.focus_dist == 2240);   /* 2000 -> 2120 -> 2240 */
    assert(g_mock_fb.s2_press_cnt == 3u && g_mock_fb.rel_cnt == 3u);
    assert(g_mock_fb.step_start_calls == 4 && g_mock_fb.step_stop_calls == 0);
    zvp_fb_ack_finished(&ctx);

    /* ---- 用例 2：0→-→+ 档位 6 (K=2)，第 2 张近 2 发，第 3 张远 2*K=4 发 ---- */
    zvp_fb_init(&ctx, &ops);
    memset(&g_mock_fb, 0, sizeof(g_mock_fb));
    g_mock_fb.lens.has_electronic_lens = true;
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_MF;
    g_mock_fb.lens.focus_mode_valid = true;
    g_mock_fb.lens.focus_dist_valid = true;
    g_mock_fb.lens.focus_dist = 2000;
    g_mock_fb.next_step_needs_stop = true;

    zvp_fb_default_config(&cfg);
    cfg.auto_switch_mf = false;
    cfg.step_size  = 6u;               /* K = 2 */
    cfg.settle_ms  = 300u;
    cfg.shot_count = 7u;              /* 应被 3 张覆盖 */
    cfg.order      = ZVP_FB_ORDER_0_MINUS_PLUS;
    zvp_fb_set_config(&ctx, &cfg);

    t = 6000u;
    assert(zvp_fb_start(&ctx, t) == 0);
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_STEP_START);
    assert(ctx.preset_active && ctx.auto_three && !ctx.auto_bracket);
    assert(ctx.shots_planned == 3u);
    assert(ctx.auto_step_pulse_ms == 2u * ZVP_FB_STEP_GAP_MS);

    /* 第 1 张：当前焦点 2000 */
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1);
    fb_test_shoot_one(&ctx, &t);
    assert(ctx.state == ZVP_FB_STATE_STEP_START);
    assert(ctx.auto_repeat_left == 1u);   /* 第 2 张往近走 K=2 发 */

    /* 第 2 张：往近 2 发 (2000 -> 1940 -> 1880) + SETTLE */
    t += 800u;
    for (uint32_t k = 0u; k < 2u; k++) {
        zvp_fb_tick(&ctx, t);
        assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
        assert(g_mock_fb.last_step_dir == ZVP_FB_DIR_FAR_TO_NEAR);
        t += ZVP_FB_STEP_GAP_MS;
        zvp_fb_tick(&ctx, t);
        if (k == 0u) {
            assert(ctx.state == ZVP_FB_STATE_STEP_START && ctx.auto_repeat_left == 0u);
        } else {
            assert(ctx.state == ZVP_FB_STATE_SETTLE);
        }
    }
    t += cfg.settle_ms;
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1);
    assert(g_mock_fb.lens.focus_dist == 1880);
    fb_test_shoot_one(&ctx, &t);
    assert(ctx.state == ZVP_FB_STATE_STEP_START);
    assert(ctx.auto_repeat_left == 3u);   /* 第 3 张往远走 2*K=4 发 -> repeat_left=3 */

    /* 第 3 张：近点 -> 原位 -> 远侧 4 发 (1880 -> 1940 -> 2000 -> 2060 -> 2120) + SETTLE */
    t += 800u;
    for (uint32_t k = 0u; k < 4u; k++) {
        zvp_fb_tick(&ctx, t);
        assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
        assert(g_mock_fb.last_step_dir == ZVP_FB_DIR_NEAR_TO_FAR);
        t += ZVP_FB_STEP_GAP_MS;
        zvp_fb_tick(&ctx, t);
        if (k < 3u) {
            assert(ctx.state == ZVP_FB_STATE_STEP_START && ctx.auto_repeat_left == 2u - k);
        } else {
            assert(ctx.state == ZVP_FB_STATE_SETTLE);
        }
    }
    t += cfg.settle_ms;
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1);
    assert(g_mock_fb.lens.focus_dist == 2120);   /* 对称越过原位 2000 (+120) */
    fb_test_shoot_one(&ctx, &t);

    assert(ctx.state == ZVP_FB_STATE_DONE && ctx.shots_done == 3u);
    assert(g_mock_fb.step_start_calls == 6 && g_mock_fb.step_stop_calls == 0);   /* 近 2 发 + 远 4 发 */
    zvp_fb_ack_finished(&ctx);

    /* ---- 用例 3：触远限位提前结束，不等拍满张数 ---- */
    zvp_fb_init(&ctx, &ops);
    memset(&g_mock_fb, 0, sizeof(g_mock_fb));
    g_mock_fb.lens.has_electronic_lens = true;
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_MF;
    g_mock_fb.lens.focus_mode_valid = true;
    g_mock_fb.lens.focus_dist_valid = true;
    g_mock_fb.lens.focus_dist = 2000;
    g_mock_fb.next_step_needs_stop = true;

    zvp_fb_default_config(&cfg);
    cfg.auto_switch_mf = false;
    cfg.step_size  = 4u;
    cfg.shot_count = 20u;
    cfg.order      = ZVP_FB_ORDER_0_TO_PLUS;
    zvp_fb_set_config(&ctx, &cfg);

    t = 9000u;
    assert(zvp_fb_start(&ctx, t) == 0);
    zvp_fb_tick(&ctx, t);
    assert(ctx.shots_planned == 20u);
    zvp_fb_tick(&ctx, t);             /* 第 1 张原位 */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1);
    fb_test_shoot_one(&ctx, &t);
    assert(ctx.state == ZVP_FB_STATE_STEP_START);

    g_mock_fb.next_step_limit = true;  /* 第 2 张驱动即报限位 */
    t += 800u;
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_DONE);
    assert(ctx.hit_limit);
    assert(ctx.shots_done == 1u);      /* 只拍了第 1 张就收尾 */
    assert(g_mock_fb.step_stop_calls == 0);
    zvp_fb_ack_finished(&ctx);

    /* ---- 用例 4：向远连发中途到达无穷远 (65536000) 截断剩余连发并拍下无穷远帧，下一张直接收尾 ---- */
    zvp_fb_init(&ctx, &ops);
    memset(&g_mock_fb, 0, sizeof(g_mock_fb));
    g_mock_fb.lens.has_electronic_lens = true;
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_MF;
    g_mock_fb.lens.focus_mode_valid = true;
    g_mock_fb.lens.focus_dist_valid = true;
    g_mock_fb.lens.focus_dist = ZVP_FB_FD_FAR_END - 100; /* 第 1 发 +80=FAR-20，第 2 发 >=FAR */

    zvp_fb_default_config(&cfg);
    cfg.auto_switch_mf = false;
    cfg.step_size  = 8u;               /* (spd=3, rep=4) */
    cfg.settle_ms  = 300u;
    cfg.shot_count = 10u;
    cfg.order      = ZVP_FB_ORDER_0_TO_PLUS;
    zvp_fb_set_config(&ctx, &cfg);

    t = 12000u;
    assert(zvp_fb_start(&ctx, t) == 0);
    zvp_fb_tick(&ctx, t);
    zvp_fb_tick(&ctx, t);             /* 第 1 张：FAR-100 */
    fb_test_shoot_one(&ctx, &t);
    assert(ctx.shots_done == 1u && ctx.auto_repeat_left == 3u);

    t += 800u;
    zvp_fb_tick(&ctx, t);             /* 第 2 张第 1 发 -> FAR-20 */
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
    t += ZVP_FB_STEP_GAP_MS;
    zvp_fb_tick(&ctx, t);             /* 未到无穷远，继续第 2 发 */
    assert(ctx.state == ZVP_FB_STATE_STEP_START && ctx.auto_repeat_left == 2u);

    zvp_fb_tick(&ctx, t);             /* 第 2 发 -> FAR+60 >= 65536000 */
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
    t += ZVP_FB_STEP_GAP_MS;
    zvp_fb_tick(&ctx, t);             /* 途经无穷远立刻截断剩余连发，直接进 SETTLE */
    assert(ctx.state == ZVP_FB_STATE_SETTLE && ctx.auto_repeat_left == 0u);
    assert(g_mock_fb.step_start_calls == 2); /* 只发了 2 枪，没打满 4 枪 */

    t += cfg.settle_ms;
    zvp_fb_tick(&ctx, t);             /* pre_fd < FAR -> 必须允许拍下无穷远这一张 */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1);
    fb_test_shoot_one(&ctx, &t);
    assert(ctx.shots_done == 2u);

    /* 第 3 张：已在无穷远，发驱动经 SETTLE 发现 pre>=FAR && cur>=FAR -> 直接干净收尾，无废片 */
    t += 800u;
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
    t += ZVP_FB_STEP_GAP_MS;
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_SETTLE && ctx.auto_repeat_left == 0u);
    t += cfg.settle_ms;
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_DONE && ctx.hit_limit);
    assert(strcmp(ctx.status_msg, "done (focus limit)") == 0);
    assert(ctx.shots_done == 2u);     /* 仅 2 张，未拍多余废片 */
    zvp_fb_ack_finished(&ctx);

    /* ---- 用例 5：fdist 不可用 -> 回退归位盲步进，不进入自动包围 ---- */
    zvp_fb_init(&ctx, &ops);
    memset(&g_mock_fb, 0, sizeof(g_mock_fb));
    g_mock_fb.lens.has_electronic_lens = true;
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_MF;
    g_mock_fb.lens.focus_mode_valid = true;
    g_mock_fb.lens.focus_dist_valid = false;
    g_mock_fb.lens.focus_dist = 0;
    g_mock_fb.next_step_needs_stop = true;

    zvp_fb_default_config(&cfg);
    cfg.auto_switch_mf = false;
    cfg.step_size  = 4u;
    cfg.shot_count = 5u;
    cfg.order      = ZVP_FB_ORDER_0_TO_PLUS;
    zvp_fb_set_config(&ctx, &cfg);

    t = 15000u;
    assert(zvp_fb_start(&ctx, t) == 0);
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_STEP_START);
    assert(!ctx.auto_bracket && !ctx.auto_three);
    assert(!ctx.preset_active);
    assert(ctx.homing);               /* 回退到归位盲步进 */
    assert(ctx.shots_planned == 5u);  /* 仍按设定张数拍 */
    zvp_fb_stop(&ctx, false, ZVP_FB_ERR_NONE);
    zvp_fb_ack_finished(&ctx);

    /* ---- 用例 6：spd>=2 驱动受理但零位移 -> SETTLE 后才判停滞，重发一次仍不动则判限位收尾 ---- */
    zvp_fb_init(&ctx, &ops);
    memset(&g_mock_fb, 0, sizeof(g_mock_fb));
    g_mock_fb.lens.has_electronic_lens = true;
    g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_MF;
    g_mock_fb.lens.focus_mode_valid = true;
    g_mock_fb.lens.focus_dist_valid = true;
    g_mock_fb.lens.focus_dist = 2000;
    g_mock_fb.next_step_needs_stop = true;
    g_mock_fb.no_move = true;

    zvp_fb_default_config(&cfg);
    cfg.auto_switch_mf = false;
    cfg.step_size  = 4u;              /* spd=2, rep=1 */
    cfg.settle_ms  = 300u;
    cfg.shot_count = 5u;
    cfg.order      = ZVP_FB_ORDER_0_TO_PLUS;
    zvp_fb_set_config(&ctx, &cfg);

    t = 30000u;
    assert(zvp_fb_start(&ctx, t) == 0);
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_STEP_START);

    zvp_fb_tick(&ctx, t);             /* 第 1 张原位 */
    assert(ctx.state == ZVP_FB_STATE_SHOOT_S1);
    fb_test_shoot_one(&ctx, &t);
    assert(ctx.shots_done == 1u);
    assert(ctx.state == ZVP_FB_STATE_STEP_START);

    /* 第 2 张：经 STEP_STOP_WAIT -> SETTLE 后发现零位移 -> 重发一次；重发经 SETTLE 仍零位移 -> 收尾 */
    t += 800u;
    zvp_fb_tick(&ctx, t);
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
    t += ZVP_FB_STEP_GAP_MS;
    zvp_fb_tick(&ctx, t);             /* -> SETTLE */
    assert(ctx.state == ZVP_FB_STATE_SETTLE);
    t += cfg.settle_ms;
    zvp_fb_tick(&ctx, t);             /* SETTLE 结束判定零位移并重发 */
    assert(ctx.state == ZVP_FB_STATE_STEP_START);
    assert(ctx.auto_retry == 1u && ctx.auto_stall == 1u);
    zvp_fb_tick(&ctx, t);             /* 重发驱动 */
    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
    t += ZVP_FB_STEP_GAP_MS;
    zvp_fb_tick(&ctx, t);             /* -> SETTLE */
    assert(ctx.state == ZVP_FB_STATE_SETTLE);
    t += cfg.settle_ms;
    zvp_fb_tick(&ctx, t);             /* 再次零位移：连续两次 -> 收尾 */
    assert(ctx.state == ZVP_FB_STATE_DONE && ctx.hit_limit);
    assert(strcmp(ctx.status_msg, "done (focus limit)") == 0);
    assert(ctx.auto_stall == 2u && ctx.shots_done == 1u); /* 第 2 张未拍，无重复帧 */
    zvp_fb_ack_finished(&ctx);

    /* ---- 用例 7：spd==0 微步近端量化台阶场景：禁止重发，按累计微步脉冲数 (>=16 枪) 判限位 ---- */
    {
        static const struct { uint8_t inc; uint8_t rep; uint32_t limit; } k_spd0_cases[] = {
            { 1u, 1u, 16u },
            { 2u, 2u,  8u },
            { 3u, 3u,  6u }
        };
        for (uint32_t ci = 0u; ci < sizeof(k_spd0_cases) / sizeof(k_spd0_cases[0]); ci++) {
            uint8_t  inc   = k_spd0_cases[ci].inc;
            uint8_t  rep   = k_spd0_cases[ci].rep;
            uint32_t limit = k_spd0_cases[ci].limit;

            zvp_fb_init(&ctx, &ops);
            memset(&g_mock_fb, 0, sizeof(g_mock_fb));
            g_mock_fb.lens.has_electronic_lens = true;
            g_mock_fb.lens.focus_mode = ZVP_FB_FOCUS_MODE_MF;
            g_mock_fb.lens.focus_mode_valid = true;
            g_mock_fb.lens.focus_dist_valid = true;
            g_mock_fb.lens.focus_dist = 250;  /* 近端 */
            g_mock_fb.no_move = true;         /* 模拟连续步进未跨过量化台阶 */

            zvp_fb_default_config(&cfg);
            cfg.auto_switch_mf = false;
            cfg.step_size  = inc;
            cfg.settle_ms  = 300u;
            cfg.shot_count = 20u;
            cfg.order      = ZVP_FB_ORDER_0_TO_PLUS;
            zvp_fb_set_config(&ctx, &cfg);

            t = 40000u + (uint64_t)ci * 50000u;
            assert(zvp_fb_start(&ctx, t) == 0);
            zvp_fb_tick(&ctx, t);
            zvp_fb_tick(&ctx, t);             /* 第 1 张 */
            fb_test_shoot_one(&ctx, &t);
            assert(ctx.shots_done == 1u);

            /* 前 limit - 1 次零位移 (shot 2..limit) 禁止重发且不断拍 */
            for (uint32_t s = 2u; s <= limit; s++) {
                t += 800u;
                for (uint8_t k = 0u; k < rep; k++) {
                    zvp_fb_tick(&ctx, t);
                    assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
                    t += ZVP_FB_STEP_GAP_MS;
                    zvp_fb_tick(&ctx, t);
                    if ((uint32_t)k + 1u < (uint32_t)rep) {
                        assert(ctx.state == ZVP_FB_STATE_STEP_START);
                    } else {
                        assert(ctx.state == ZVP_FB_STATE_SETTLE);
                    }
                }
                t += cfg.settle_ms;
                zvp_fb_tick(&ctx, t);
                assert(ctx.state == ZVP_FB_STATE_SHOOT_S1);
                assert(ctx.auto_retry == 0u && ctx.auto_stall == (uint8_t)(s - 1u));
                fb_test_shoot_one(&ctx, &t);
                assert(ctx.shots_done == s);
            }

            /* 第 limit + 1 张尝试推进：累计满 stall_limit 次 (总脉冲 >= 16 枪) -> 干净收尾 */
            t += 800u;
            for (uint8_t k = 0u; k < rep; k++) {
                zvp_fb_tick(&ctx, t);
                assert(ctx.state == ZVP_FB_STATE_STEP_STOP_WAIT);
                t += ZVP_FB_STEP_GAP_MS;
                zvp_fb_tick(&ctx, t);
            }
            assert(ctx.state == ZVP_FB_STATE_SETTLE);
            t += cfg.settle_ms;
            zvp_fb_tick(&ctx, t);
            assert(ctx.state == ZVP_FB_STATE_DONE && ctx.hit_limit);
            assert(ctx.auto_stall == (uint8_t)limit && ctx.auto_retry == 0u);
            assert(ctx.shots_done == (uint16_t)limit);
            assert(strcmp(ctx.status_msg, "done (focus limit)") == 0);
            assert(g_mock_fb.step_stop_calls == 0);
            zvp_fb_ack_finished(&ctx);
        }
    }
}
#endif /* ZVP_FEAT_FOCUS_BRACKET */


#if ZVP_FEAT_LUT
static void test_lut_drawer_swipe_gates_and_keys(void)
{
    zvp_input_state_t st;
    zvp_input_init(&st, ZVP_KEY_C1_DEFAULT);
    assert(zvp_input_can_open_lut_drawer(&st));

    /* 1. 触发区边界与门禁检查：y<56 (左上角快门浮窗区)、y>416 (Sony底栏)、x>48 均透传 */
    assert(zvp_input_process_touch(&st, 10, 30, true) == ZVP_ACT_NONE);
    assert(zvp_input_process_touch(&st, 10, 30, false) == ZVP_ACT_NONE);
    assert(zvp_input_process_touch(&st, 10, 425, true) == ZVP_ACT_NONE);
    assert(zvp_input_process_touch(&st, 10, 425, false) == ZVP_ACT_NONE);
    assert(zvp_input_process_touch(&st, 60, 200, true) == ZVP_ACT_NONE);
    assert(zvp_input_process_touch(&st, 60, 200, false) == ZVP_ACT_NONE);

    /* 轻点触发区内部 (x=36) 后直接松手：取消监听并置 mini_suppress_release 防止释放漏穿透 */
    assert(zvp_input_process_touch(&st, 36, 200, true) == ZVP_ACT_CONSUME_SYS);
    assert(st.edge_watch_active);
    assert(zvp_input_process_touch(&st, 36, 200, false) == ZVP_ACT_CONSUME_SYS);
    assert(!st.edge_watch_active && !st.lut_drawer_open && st.mini_suppress_release);
    st.mini_suppress_release = false;

    /* 四种全局门禁均禁止左滑呼出：主菜单 / 回放 / 原厂菜单或Fn / 手势总开关关 */
    st.menu_visible = true;
    assert(!zvp_input_can_open_lut_drawer(&st));
    assert(zvp_input_process_touch(&st, 10, 200, true) == (ZVP_ACT_TOUCH_DOWN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_touch(&st, 10, 200, false) == (ZVP_ACT_TOUCH_UP | ZVP_ACT_CONSUME_SYS));
    st.menu_visible = false;

    /* 调色盘激活时：y>155 不再进入左缘监听（透传调色盘或取景）；y∈[56,155] 仍允许左滑呼出并关闭调色盘 */
    st.palette_active = true;
    assert(zvp_input_can_open_lut_drawer(&st));
    assert(zvp_input_process_touch(&st, 10, 200, true) == ZVP_ACT_NONE);
    assert(!st.edge_watch_active);
    assert(zvp_input_process_touch(&st, 10, 200, false) == ZVP_ACT_NONE);
    assert(zvp_input_process_touch(&st, 16, 100, true) == ZVP_ACT_CONSUME_SYS);
    assert(st.edge_watch_active);
    assert(zvp_input_process_touch(&st, 60, 100, true) == (ZVP_ACT_OPEN_LUT_DRAWER | ZVP_ACT_CONSUME_SYS));
    assert(st.lut_drawer_open && !st.palette_active);
    assert(zvp_input_process_touch(&st, 60, 100, false) == ZVP_ACT_CONSUME_SYS);
    zvp_input_set_lut_drawer_open(&st, false);

    st.playback_active = true;
    assert(!zvp_input_can_open_lut_drawer(&st));
    assert(zvp_input_process_touch(&st, 10, 200, true) == ZVP_ACT_NONE);
    assert(zvp_input_process_touch(&st, 10, 200, false) == ZVP_ACT_NONE);
    st.playback_active = false;

    st.native_ui_open = true;
    assert(!zvp_input_can_open_lut_drawer(&st));
    assert(zvp_input_process_touch(&st, 10, 200, true) == ZVP_ACT_NONE);
    assert(zvp_input_process_touch(&st, 10, 200, false) == ZVP_ACT_NONE);
    st.native_ui_open = false;

    zvp_input_set_edge_swipe_enabled(&st, false);
    assert(!zvp_input_can_open_lut_drawer(&st));
    assert(zvp_input_process_touch(&st, 10, 200, true) == ZVP_ACT_NONE);
    assert(zvp_input_process_touch(&st, 10, 200, false) == ZVP_ACT_NONE);
    zvp_input_set_edge_swipe_enabled(&st, true);
    assert(zvp_input_can_open_lut_drawer(&st));

    /* 2. 纵向偏移过大(|dy|>=28)或反向左滑(dx<-12)主动放弃监听，不再误触发 */
    assert(zvp_input_process_touch(&st, 40, 200, true) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_touch(&st, 52, 232, true) == ZVP_ACT_CONSUME_SYS);
    assert(!st.edge_watch_active && st.edge_swipe_consumed_until_up && !st.lut_drawer_open);
    assert(zvp_input_process_touch(&st, 90, 232, true) == ZVP_ACT_CONSUME_SYS);
    assert(!st.lut_drawer_open);
    assert(zvp_input_process_touch(&st, 90, 232, false) == ZVP_ACT_CONSUME_SYS);
    assert(!st.edge_swipe_consumed_until_up && st.mini_suppress_release);
    st.mini_suppress_release = false;

    assert(zvp_input_process_touch(&st, 40, 200, true) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_touch(&st, 24, 200, true) == ZVP_ACT_CONSUME_SYS);
    assert(!st.edge_watch_active && st.edge_swipe_consumed_until_up && !st.lut_drawer_open);
    assert(zvp_input_process_touch(&st, 24, 200, false) == ZVP_ACT_CONSUME_SYS);
    st.mini_suppress_release = false;

    /* 3. 放宽后左缘起手(x=44)向右微弧滑入(dx=38, dy=20 -> dx>=36 && dx>|dy|)触发秒开，并吞掉至松手 */
    assert(zvp_input_process_touch(&st, 44, 200, true) == ZVP_ACT_CONSUME_SYS);
    uint32_t act = zvp_input_process_touch(&st, 82, 220, true);
    assert(act == (ZVP_ACT_OPEN_LUT_DRAWER | ZVP_ACT_CONSUME_SYS));
    assert(st.lut_drawer_open && zvp_input_has_active_overlay(&st));
    assert(zvp_input_process_touch(&st, 110, 220, true) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_touch(&st, 110, 220, false) == ZVP_ACT_CONSUME_SYS);

    /* 4. 抽屉开启期间：S1 半按直通原厂对焦并关闭抽屉回拍摄；S2 放行；滚轮与导航键接入抽屉 */
    assert(zvp_input_process_key(&st, 0x15010020u, true, 1000u) == ZVP_ACT_CLOSE_LUT_DRAWER);
    assert(!st.lut_drawer_open);
    zvp_input_set_lut_drawer_open(&st, true);
    assert(zvp_input_process_key(&st, 0x15010030u, true, 1010u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_RIGHT, true, 1020u) == (ZVP_ACT_NAV_RIGHT | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_dial(&st, ZVP_KEY_DIAL_WHEEL, 1) == (ZVP_ACT_DIAL_NEXT | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_dial(&st, ZVP_KEY_DIAL_WHEEL, -1) == (ZVP_ACT_DIAL_PREV | ZVP_ACT_CONSUME_SYS));

    /* 5. 横向刻度尺激活时，从刻度区 (108..639, 338..378) 起手的左滑必须放行给 LVGL 调参，不可误关抽屉 */
    zvp_input_set_lut_ruler_active(&st, true);
    assert(zvp_input_process_touch(&st, 160, 355, true) == (ZVP_ACT_TOUCH_DOWN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_touch(&st, 115, 355, true) == (ZVP_ACT_TOUCH_MOVE | ZVP_ACT_CONSUME_SYS));
    assert(st.lut_drawer_open);
    assert(zvp_input_process_touch(&st, 115, 355, false) == (ZVP_ACT_TOUCH_UP | ZVP_ACT_CONSUME_SYS));
    zvp_input_set_lut_ruler_active(&st, false);

    /* 6. 抽屉内非刻度区域左滑 (dx <= -36) 关闭抽屉 */
    assert(zvp_input_process_touch(&st, 260, 180, true) == (ZVP_ACT_TOUCH_DOWN | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_touch(&st, 210, 182, true) == (ZVP_ACT_CLOSE_LUT_DRAWER | ZVP_ACT_CONSUME_SYS));
    assert(!st.lut_drawer_open);
    assert(zvp_input_process_touch(&st, 210, 182, false) == ZVP_ACT_CONSUME_SYS);

    /* 7. 180° 翻转态镜像坐标左缘滑动（物理右缘 x=629 -> x=585 映射为逻辑 x=10 -> x=54） */
    zvp_input_set_auto_flip(&st, true);
    zvp_input_update_flip(&st, true);
    assert(zvp_input_is_ui_rotated_180(&st));
    assert(zvp_input_process_touch(&st, 629, 279, true) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_touch(&st, 585, 275, true) == (ZVP_ACT_OPEN_LUT_DRAWER | ZVP_ACT_CONSUME_SYS));
    assert(st.lut_drawer_open);
    assert(zvp_input_process_touch(&st, 585, 275, false) == ZVP_ACT_CONSUME_SYS);

    /* MENU 键直接退出抽屉；电源键同步关闭抽屉并放行系统 */
    assert(zvp_input_process_key(&st, ZVP_KEY_MENU, true, 1200u) == (ZVP_ACT_CLOSE_LUT_DRAWER | ZVP_ACT_CONSUME_SYS));
    assert(!st.lut_drawer_open);
    assert(zvp_input_process_key(&st, ZVP_KEY_MENU, false, 1210u) == ZVP_ACT_NONE);

    zvp_input_set_auto_flip(&st, false);

    /* 7.5 虚拟模式拨盘可见或后台应用期间：全屏拦截触控，禁止透传取景器且屏蔽左滑打开抽屉 */
    st.mode_dial_visible = true;
    assert(!zvp_input_can_open_lut_drawer(&st));
    assert(zvp_input_process_touch(&st, 320, 240, true) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_touch(&st, 340, 240, true) == ZVP_ACT_CONSUME_SYS);
    st.mode_dial_visible = false;
    assert(zvp_input_process_touch(&st, 340, 240, false) == ZVP_ACT_CONSUME_SYS);
    st.mini_suppress_release = false;
    st.mode_dial_applying = true;
    assert(zvp_input_process_touch(&st, 100, 120, true) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_touch(&st, 100, 120, false) == ZVP_ACT_CONSUME_SYS);
    st.mode_dial_applying = false;
    st.mini_suppress_release = false;

#if ZVP_FEAT_ZOOM_LEVER
    /* 8. 变焦拨杆重映射 ZVP_ZOOM_FUNC_LUT_DRAWER（支持开关，回放/菜单打开时门禁生效） */
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_LUT_DRAWER, ZVP_ZOOM_FUNC_STOCK);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 1300u) == (ZVP_ACT_TOGGLE_LUT_DRAWER | ZVP_ACT_CONSUME_SYS));
    assert(st.lut_drawer_open);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 1350u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 1400u) == (ZVP_ACT_TOGGLE_LUT_DRAWER | ZVP_ACT_CONSUME_SYS));
    assert(!st.lut_drawer_open);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 1450u) == ZVP_ACT_CONSUME_SYS);

    st.native_ui_open = true;
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 1500u) == ZVP_ACT_CONSUME_SYS);
    assert(!st.lut_drawer_open);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 1550u) == ZVP_ACT_CONSUME_SYS);
    st.native_ui_open = false;
#endif

    /* C1 与独立抽屉互斥：抽屉打开时切换至主菜单自动清空抽屉状态；电源键关抽屉放行 */
    zvp_input_set_lut_drawer_open(&st, true);
    assert(st.lut_drawer_open && !st.menu_visible);
    assert(zvp_input_process_key(&st, ZVP_KEY_POWER, true, 1600u) == ZVP_ACT_CLOSE_LUT_DRAWER);
    assert(!st.lut_drawer_open);

#if ZVP_FEAT_POSE_GUIDE
    /* 9. 右缘内滑开关姿势引导：门禁、防误触取消、触发与 180° 翻转对称校验 */
    assert(st.pose_edge_swipe_enabled && zvp_input_can_toggle_pose_edge(&st));

    /* 关闭开关时完全透传，不进入监听 */
    zvp_input_set_pose_edge_swipe_enabled(&st, false);
    assert(!zvp_input_can_toggle_pose_edge(&st));
    assert(zvp_input_process_touch(&st, 620, 200, true) == ZVP_ACT_NONE);
    assert(!st.edge_watch_active);
    assert(zvp_input_process_touch(&st, 560, 200, true) == ZVP_ACT_NONE);
    assert(zvp_input_process_touch(&st, 560, 200, false) == ZVP_ACT_NONE);
    zvp_input_set_pose_edge_swipe_enabled(&st, true);

    /* 2x3 选姿弹窗打开 (extra_floats[6]) 或拨盘可见时禁止右缘误触发 */
    zvp_input_set_extra_float(&st, 6u, true, 20, 50, 600, 328);
    assert(!zvp_input_can_toggle_pose_edge(&st));
    assert(zvp_input_process_touch(&st, 630, 200, true) == ZVP_ACT_NONE);
    assert(zvp_input_process_touch(&st, 630, 200, false) == ZVP_ACT_NONE);
    zvp_input_set_extra_float(&st, 6u, false, 20, 50, 600, 328);
    assert(zvp_input_can_toggle_pose_edge(&st));

    /* 纵向偏移过大 (|dy|>=28) 或反向右滑 (dx>12) 取消监听 */
    assert(zvp_input_process_touch(&st, 610, 200, true) == ZVP_ACT_CONSUME_SYS);
    assert(st.edge_watch_active && st.edge_watch_side == 1u);
    assert(zvp_input_process_touch(&st, 600, 232, true) == ZVP_ACT_CONSUME_SYS);
    assert(!st.edge_watch_active && st.edge_swipe_consumed_until_up);
    assert(zvp_input_process_touch(&st, 550, 232, true) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_touch(&st, 550, 232, false) == ZVP_ACT_CONSUME_SYS);
    st.mini_suppress_release = false;

    assert(zvp_input_process_touch(&st, 600, 200, true) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_touch(&st, 616, 200, true) == ZVP_ACT_CONSUME_SYS);
    assert(!st.edge_watch_active && st.edge_swipe_consumed_until_up);
    assert(zvp_input_process_touch(&st, 616, 200, false) == ZVP_ACT_CONSUME_SYS);
    st.mini_suppress_release = false;

    /* 正常右缘起手 (x=615) 向内左滑 (dx=-40, dy=10 -> dx<=-36 && |dx|>|dy|) 触发开关姿势引导 */
    assert(zvp_input_process_touch(&st, 615, 200, true) == ZVP_ACT_CONSUME_SYS);
    assert(st.edge_watch_active && st.edge_watch_side == 1u);
    assert(zvp_input_process_touch(&st, 575, 210, true) == (ZVP_ACT_TOGGLE_POSE_GUIDE | ZVP_ACT_CONSUME_SYS));
    assert(!st.edge_watch_active && st.edge_swipe_consumed_until_up);
    assert(zvp_input_process_touch(&st, 540, 210, true) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_touch(&st, 540, 210, false) == ZVP_ACT_CONSUME_SYS);
    st.mini_suppress_release = false;

    /* 180° 翻转态：物理左缘 x=10 -> x=54 映射为逻辑右缘 x=629 -> x=585，向内滑触发姿势引导 */
    zvp_input_set_auto_flip(&st, true);
    zvp_input_update_flip(&st, true);
    assert(zvp_input_process_touch(&st, 10, 260, true) == ZVP_ACT_CONSUME_SYS);
    assert(st.edge_watch_active && st.edge_watch_side == 1u);
    assert(zvp_input_process_touch(&st, 54, 265, true) == (ZVP_ACT_TOGGLE_POSE_GUIDE | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_touch(&st, 54, 265, false) == ZVP_ACT_CONSUME_SYS);
#endif
}
#endif /* ZVP_FEAT_LUT */

#if ZVP_FEAT_PB_FOCUS
static void pbf_put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8);
}

static void pbf_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void pbf_tiff_entry(uint8_t *p, uint16_t tag, uint16_t type, uint32_t count, uint32_t value)
{
    pbf_put16(p, tag);
    pbf_put16(p + 2, type);
    pbf_put32(p + 4, count);
    pbf_put32(p + 8, value);
}

/* 构造 Sony MakerNote：SONY DSC 头 + TIFF IFD(0x2027/0x2037) */
static size_t pbf_build_mn(uint8_t *b)
{
    memcpy(b, "SONY DSC \0\0\0", 12);
    uint8_t *t = b + 12;
    t[0] = 'I'; t[1] = 'I'; t[2] = 0x2A; t[3] = 0x00;
    pbf_put32(t + 4, 8);

    size_t ifd = 8;
    pbf_put16(t + ifd, 2);
    uint8_t *e1 = t + ifd + 2;
    uint8_t *e2 = e1 + 12;
    pbf_put32(e2 + 12, 0);   /* next IFD */

    size_t data = ifd + 2u + 24u + 4u;   /* 38 */
    pbf_tiff_entry(e1, 0x2027u, 3u, 4u, (uint32_t)data);
    pbf_tiff_entry(e2, 0x2037u, 3u, 3u, (uint32_t)(data + 8u));

    pbf_put16(t + data + 0u, 6000u);
    pbf_put16(t + data + 2u, 4000u);
    pbf_put16(t + data + 4u, 1500u);
    pbf_put16(t + data + 6u, 1000u);
    pbf_put16(t + data + 8u, 400u);
    pbf_put16(t + data + 10u, 300u);
    pbf_put16(t + data + 12u, 257u);
    return 12u + data + 14u;
}

/* 构造 ZV-E10 风格的裸 IFD MakerNote：没有 II*\0 子 TIFF 头，
 * 条目数据偏移相对【外层 EXIF TIFF 头】，因此必须知道 MakerNote 在 EXIF 内的偏移。 */
static size_t pbf_build_mn_bare(uint8_t *mn, size_t mn_off, bool sony_prefix)
{
    size_t base = sony_prefix ? 12u : 0u;
    if (sony_prefix) {
        memcpy(mn, "SONY DSC \0\0\0", 12);
    }
    uint8_t *p = mn + base;
    pbf_put16(p, 2);                        /* IFD 条目数 */
    uint8_t *e1 = p + 2;
    uint8_t *e2 = e1 + 12;
    pbf_put32(e2 + 12, 0);                  /* next IFD */

    size_t data_local = base + 2u + 24u + 4u;   /* 相对 MakerNote 起始 */
    pbf_tiff_entry(e1, 0x2027u, 3u, 4u, (uint32_t)(mn_off + data_local));
    pbf_tiff_entry(e2, 0x2037u, 3u, 3u, (uint32_t)(mn_off + data_local + 8u));

    pbf_put16(mn + data_local + 0u, 6000u);
    pbf_put16(mn + data_local + 2u, 4000u);
    pbf_put16(mn + data_local + 4u, 1500u);
    pbf_put16(mn + data_local + 6u, 1000u);
    pbf_put16(mn + data_local + 8u, 400u);
    pbf_put16(mn + data_local + 10u, 300u);
    pbf_put16(mn + data_local + 12u, 257u);
    return data_local + 14u;
}

/* 构造 EXIF TIFF：IFD0(Orientation/ExifIFD) + ExifIFD(PixelX/Y/MakerNote) */
static size_t pbf_build_exif_core(uint8_t *b, const uint8_t *mn, size_t mn_len, size_t *out_mn_off)
{
    b[0] = 'I'; b[1] = 'I'; b[2] = 0x2A; b[3] = 0x00;
    pbf_put32(b + 4, 8);

    size_t ifd0 = 8;
    pbf_put16(b + ifd0, 3);
    uint8_t *e = b + ifd0 + 2;
    size_t exif_ifd = ifd0 + 2u + 3u * 12u + 4u;   /* 50 */
    pbf_tiff_entry(e + 0, 0x0112u, 3u, 1u, 1u);
    pbf_tiff_entry(e + 12, 0x8769u, 4u, 1u, (uint32_t)exif_ifd);
    pbf_tiff_entry(e + 24, 0x0100u, 4u, 1u, 6000u);
    pbf_put32(b + ifd0 + 2u + 36u, 0);

    pbf_put16(b + exif_ifd, 3);
    uint8_t *f = b + exif_ifd + 2;
    size_t mn_off = exif_ifd + 2u + 3u * 12u + 4u;   /* 92 */
    pbf_tiff_entry(f + 0, 0xA002u, 4u, 1u, 6000u);
    pbf_tiff_entry(f + 12, 0xA003u, 4u, 1u, 4000u);
    pbf_tiff_entry(f + 24, 0x927Cu, 7u, (uint32_t)mn_len, (uint32_t)mn_off);
    pbf_put32(b + exif_ifd + 2u + 36u, 0);

    memcpy(b + mn_off, mn, mn_len);
    if (out_mn_off) {
        *out_mn_off = mn_off;
    }
    return mn_off + mn_len;
}

static size_t pbf_build_exif(uint8_t *b, const uint8_t *mn, size_t mn_len)
{
    return pbf_build_exif_core(b, mn, mn_len, NULL);
}

static size_t pbf_build_jpeg(uint8_t *b, const uint8_t *exif, size_t exif_len)
{
    size_t n = 0;
    b[n++] = 0xFF; b[n++] = 0xD8;
    b[n++] = 0xFF; b[n++] = 0xC0;
    size_t lenpos = n;
    n += 2;
    b[n++] = 8;
    b[n++] = 0x0F; b[n++] = 0xA0;   /* 4000 */
    b[n++] = 0x17; b[n++] = 0x70;   /* 6000 */
    b[n++] = 3;
    for (int i = 0; i < 3; ++i) {
        b[n++] = (uint8_t)(i + 1);
        b[n++] = 0x11;
        b[n++] = 0x00;
    }
    uint16_t seg = (uint16_t)(n - lenpos);
    b[lenpos] = (uint8_t)(seg >> 8);
    b[lenpos + 1] = (uint8_t)(seg & 0xFFu);

    b[n++] = 0xFF; b[n++] = 0xE1;
    size_t l2 = n;
    n += 2;
    memcpy(b + n, "Exif\0\0", 6);
    n += 6;
    memcpy(b + n, exif, exif_len);
    n += exif_len;
    uint16_t seg2 = (uint16_t)(n - l2);
    b[l2] = (uint8_t)(seg2 >> 8);
    b[l2 + 1] = (uint8_t)(seg2 & 0xFFu);

    b[n++] = 0xFF; b[n++] = 0xD9;
    return n;
}

static void test_pb_focus_makernote(void)
{
    uint8_t mn[256];
    uint8_t exif[512];
    uint8_t jpg[1024];
    size_t mn_len = pbf_build_mn(mn);
    size_t exif_len = pbf_build_exif(exif, mn, mn_len);
    size_t jpg_len = pbf_build_jpeg(jpg, exif, exif_len);

    zvp_pb_focus_info_t info;
    assert(zvp_pb_focus_parse_jpeg(jpg, jpg_len, &info) == 0);
    assert(info.valid);
    assert(info.img_w == 6000 && info.img_h == 4000);
    assert(info.ref_w == 6000 && info.ref_h == 4000);
    assert(info.cx == 1500 && info.cy == 1000);
    assert(info.fw == 400 && info.fh == 300);
    assert(info.orientation == 1);

    int x = 0, y = 0, w = 0, h = 0;
    assert(zvp_pb_focus_map_screen(&info, 640, 480, &x, &y, &w, &h));
    assert(x == 139 && y == 118 && w == 42 && h == 31);

    /* 屏幕翻折 180°：矩形整体倒置 */
    assert(zvp_pb_focus_map_screen_ex(&info, 640, 480, true, &x, &y, &w, &h));
    assert(x == 459 && y == 331 && w == 42 && h == 31);

    /* 竖拍：Orientation 6 需要交换显示宽高并旋转坐标 */
    zvp_pb_focus_info_t rot = info;
    rot.orientation = 6;
    assert(zvp_pb_focus_map_screen(&rot, 640, 480, &x, &y, &w, &h));
    assert(x == 388 && y == 104 && w == 24 && h == 32);
    /* 竖拍框宽高比必须与原图一致：旧实现两轴用错分母会把框拉变形 */
    assert((int64_t)w * rot.fw == (int64_t)h * rot.fh);

    /* 竖拍 + 翻折 180° */
    assert(zvp_pb_focus_map_screen_ex(&rot, 640, 480, true, &x, &y, &w, &h));
    assert(x == 640 - 388 - 24 && y == 480 - 104 - 32 && w == 24 && h == 32);

    /* 无 EXIF / 非 JPEG 必须安全失败 */
    assert(zvp_pb_focus_parse_jpeg((const uint8_t *)"hello", 5u, &info) != 0);
    assert(!info.valid);
}

/* 显示角 ↔ EXIF Orientation 的互转，以及 0/90/180/270 四档映射。
 * 这两张表必须严格同源：map_screen() 用 Orientation 分支，
 * 平台层日志与变化检测用角度，任何一张表改动都会让两者失配。 */
static void test_pb_focus_display_deg(void)
{
    /* 1. Orientation → 角度 */
    const uint8_t orients[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    const int expect_deg[8] = { 0, 0, 180, 180, 270, 90, 90, 270 };
    for (int i = 0; i < 8; ++i) {
        assert(zvp_pb_focus_orient_to_deg(orients[i]) == expect_deg[i]);
    }
    assert(zvp_pb_focus_orient_to_deg(0) == 0);
    assert(zvp_pb_focus_orient_to_deg(9) == 0);
    assert(zvp_pb_focus_orient_to_deg(255) == 0);

    /* 2. 角度 → Orientation，并对四个合法档位往返闭合 */
    assert(zvp_pb_focus_deg_to_orient(0) == 1);
    assert(zvp_pb_focus_deg_to_orient(90) == 6);
    assert(zvp_pb_focus_deg_to_orient(180) == 3);
    assert(zvp_pb_focus_deg_to_orient(270) == 8);
    assert(zvp_pb_focus_deg_to_orient(360) == 1);
    assert(zvp_pb_focus_deg_to_orient(720) == 1);
    assert(zvp_pb_focus_deg_to_orient(-90) == 8);
    assert(zvp_pb_focus_deg_to_orient(-180) == 3);
    assert(zvp_pb_focus_deg_to_orient(-270) == 6);
    /* 非 90 倍数就近归一到最近的 90° 档 */
    assert(zvp_pb_focus_deg_to_orient(44) == 1);
    assert(zvp_pb_focus_deg_to_orient(46) == 6);
    assert(zvp_pb_focus_deg_to_orient(134) == 6);
    assert(zvp_pb_focus_deg_to_orient(226) == 8);
    assert(zvp_pb_focus_deg_to_orient(224) == 3);
    assert(zvp_pb_focus_deg_to_orient(316) == 1);

    const int degs[4] = { 0, 90, 180, 270 };
    for (int i = 0; i < 4; ++i) {
        uint8_t o = zvp_pb_focus_deg_to_orient(degs[i]);
        assert(zvp_pb_focus_orient_to_deg(o) == degs[i]);
    }

    /* 3. 四档角度对应的屏幕矩形（同一份 6000x4000 对焦数据，640x480 屏幕）
     *    - 0°   ：横向铺满，框 42x31
     *    - 90°  ：竖向居中，框 24x32（宽高比与原图一致）
     *    - 180° ：与 0° 的 rot180 结果完全重合
     *    - 270° ：与 90° 镜像位置 */
    uint8_t mn[256];
    uint8_t exif[512];
    uint8_t jpg[1024];
    size_t mn_len = pbf_build_mn(mn);
    size_t exif_len = pbf_build_exif(exif, mn, mn_len);
    size_t jpg_len = pbf_build_jpeg(jpg, exif, exif_len);

    zvp_pb_focus_info_t base;
    assert(zvp_pb_focus_parse_jpeg(jpg, jpg_len, &base) == 0);

    const int ex_x[4] = { 139, 388, 459, 228 };
    const int ex_y[4] = { 118, 104, 331, 344 };
    const int ex_w[4] = {  42,  24,  42,  24 };
    const int ex_h[4] = {  31,  32,  31,  32 };

    int x = 0, y = 0, w = 0, h = 0;
    for (int i = 0; i < 4; ++i) {
        zvp_pb_focus_info_t info = base;
        info.orientation = zvp_pb_focus_deg_to_orient(degs[i]);
        assert(zvp_pb_focus_map_screen(&info, 640, 480, &x, &y, &w, &h));
        assert(x == ex_x[i] && y == ex_y[i] && w == ex_w[i] && h == ex_h[i]);
        /* 框的显示宽高比必须跟随原图：横拍 w/h == fw/fh，竖拍轴交换后
         * w/h == fh/fw。允许 5% 误差以覆盖整数截断。 */
        bool swap = (info.orientation >= 5 && info.orientation <= 8);
        int64_t lhs = swap ? ((int64_t)w * info.fw) : ((int64_t)w * info.fh);
        int64_t rhs = swap ? ((int64_t)h * info.fh) : ((int64_t)h * info.fw);
        int64_t diff = (lhs > rhs) ? (lhs - rhs) : (rhs - lhs);
        assert(diff * 100 <= rhs * 5);
    }

    /* 4. 180° 与「0° + 整屏倒置」必须是同一个矩形（两条路径不得分叉） */
    {
        zvp_pb_focus_info_t info = base;
        info.orientation = 1;
        assert(zvp_pb_focus_map_screen_ex(&info, 640, 480, true, &x, &y, &w, &h));
        assert(x == ex_x[2] && y == ex_y[2] && w == ex_w[2] && h == ex_h[2]);
    }

    /* 5. 90° 与 270° 必须落在屏幕的对角象限（互为 180° 镜像），不能重合 */
    assert(ex_x[1] + ex_w[1] / 2 > 320 && ex_y[1] + ex_h[1] / 2 < 240);
    assert(ex_x[3] + ex_w[3] / 2 < 320 && ex_y[3] + ex_h[3] / 2 > 240);
}

/* 无 0x2037（真机 frame=0x0）时的默认框必须随显示轴交换：
 * 横拍 44x32，竖拍 32x44。旧实现竖拍仍画 44x32，等于给竖图套了个横框。 */
static void test_pb_focus_default_frame_swap(void)
{
    uint8_t mn[256];
    uint8_t exif[512];
    uint8_t jpg[1024];
    size_t mn_len = pbf_build_mn(mn);
    size_t exif_len = pbf_build_exif(exif, mn, mn_len);
    size_t jpg_len = pbf_build_jpeg(jpg, exif, exif_len);

    zvp_pb_focus_info_t base;
    assert(zvp_pb_focus_parse_jpeg(jpg, jpg_len, &base) == 0);

    /* 模拟 ZV-E10 实拍：MakerNote 里没有 0x2037 */
    zvp_pb_focus_info_t info = base;
    info.fw = 0;
    info.fh = 0;

    const uint8_t orients[4] = { 1, 3, 6, 8 };
    const int ex_x[4] = { 138, 458, 384, 224 };
    const int ex_y[4] = { 117, 330,  98, 338 };
    const int ex_w[4] = {  44,  44,  32,  32 };
    const int ex_h[4] = {  32,  32,  44,  44 };

    int x = 0, y = 0, w = 0, h = 0;
    for (int i = 0; i < 4; ++i) {
        zvp_pb_focus_info_t t = info;
        t.orientation = orients[i];
        assert(zvp_pb_focus_map_screen(&t, 640, 480, &x, &y, &w, &h));
        assert(x == ex_x[i] && y == ex_y[i] && w == ex_w[i] && h == ex_h[i]);

        bool swap = (orients[i] >= 5 && orients[i] <= 8);
        if (swap) {
            /* 竖拍必须是竖框 */
            assert(h > w);
            assert(w == ZVP_PB_FOCUS_DEF_FRAME_H && h == ZVP_PB_FOCUS_DEF_FRAME_W);
        } else {
            /* 横拍必须是横框 */
            assert(w > h);
            assert(w == ZVP_PB_FOCUS_DEF_FRAME_W && h == ZVP_PB_FOCUS_DEF_FRAME_H);
        }
    }

    /* 有 0x2037 时仍按记录值缩放，不受默认尺寸交换影响 */
    {
        zvp_pb_focus_info_t t = base;
        t.orientation = 6;
        assert(zvp_pb_focus_map_screen(&t, 640, 480, &x, &y, &w, &h));
        assert(w == 24 && h == 32);
    }
}

/* 回放对焦框总开关：默认开启，关闭后所有对外接口必须立刻"无框"，
 * 且 tick()/note_open() 短路（平台侧靠这两处跳过 SD 读头）。 */
static void test_pb_focus_enabled_gate(void)
{
    /* 0. 显示判定的真值表：三个条件任一不成立都不能画框。
     * 这条是「关掉开关就一定不画框」的唯一实现，平台侧 screen_rect()/
     * is_active() 都复用它，所以这里压住等于压住整条链路。 */
    assert(zvp_pb_focus_should_show(true, true, true));
    assert(!zvp_pb_focus_should_show(false, true, true));   /* 开关关闭 */
    assert(!zvp_pb_focus_should_show(true, false, true));   /* 没解析到对焦点 */
    assert(!zvp_pb_focus_should_show(true, true, false));   /* 非单图预览 */
    assert(!zvp_pb_focus_should_show(false, false, false));

    /* 1. 默认必须是开启（首启无配置文件时的行为） */
    zvp_pb_focus_set_enabled(true);
    assert(zvp_pb_focus_is_enabled());

    /* 2. 关闭后对外一律返回「无框」 */
    zvp_pb_focus_set_enabled(false);
    assert(!zvp_pb_focus_is_enabled());
    assert(!zvp_pb_focus_is_active());
    int x = 1, y = 2, w = 3, h = 4;
    assert(!zvp_pb_focus_screen_rect(&x, &y, &w, &h));
    /* 出参不得被写入（关闭状态下调用方拿到的仍是自己的初值） */
    assert(x == 1 && y == 2 && w == 3 && h == 4);
    assert(!zvp_pb_focus_tick(1000u));
    assert(!zvp_pb_focus_tick(2000u));
    /* 关闭期间记录打开事件也不应产生任何副作用（不读卡） */
    zvp_pb_focus_note_open("A:\\DCIM\\100MSDCF\\DSC00001.JPG");
    assert(!zvp_pb_focus_tick(3000u));

    /* 3. 重新开启后恢复可用状态（开关可来回切，不粘滞） */
    zvp_pb_focus_set_enabled(true);
    assert(zvp_pb_focus_is_enabled());
    zvp_pb_focus_reset();
    assert(!zvp_pb_focus_is_active());
}

/* 持久化字段解析：v12 之前没有 pb_focus_enabled 字段，必须按默认「开启」，
 * 不能因为读到 0（结构体 memset 后的残留）就把功能关掉。 */
static void test_pb_focus_prefs_default(void)
{
    /* 旧版配置（文件更短，字段不存在）→ 无论残留值是什么都开启 */
    assert(zvp_pb_focus_enabled_from_prefs(false, 0u));
    assert(zvp_pb_focus_enabled_from_prefs(false, 1u));
    assert(zvp_pb_focus_enabled_from_prefs(false, 0xFFu));

    /* v12 配置：显式写入的值说了算 */
    assert(zvp_pb_focus_enabled_from_prefs(true, 1u));
    assert(zvp_pb_focus_enabled_from_prefs(true, 2u));   /* 非 0 一律按开启 */
    assert(!zvp_pb_focus_enabled_from_prefs(true, 0u));
}

/* 相机备份区旋转字节 → 显示角索引。算法逐条照搬 libObj.so 0xe49750 的反汇编，
 * 这里锁定全部分支，避免后续"顺手简化"改坏语义。 */static void test_pb_focus_live_rot_index(void)
{
    /* rotate_deg == 0 恒为 0 档，其余输入不影响 */
    assert(zvp_pb_focus_live_rot_index(0, 0, 0, 0, 0) == 0);
    assert(zvp_pb_focus_live_rot_index(2, 0, 1, 1, 0) == 0);

    /* disp_deg == 0 直接返回 a = (1 - rotate_deg) & 3 */
    assert(zvp_pb_focus_live_rot_index(1, 1, 0, 0, 2) == 0);
    assert(zvp_pb_focus_live_rot_index(1, 2, 0, 0, 2) == 3);
    assert(zvp_pb_focus_live_rot_index(1, 3, 0, 0, 2) == 2);

    /* idx = (jpeg_deg + a) & 3；jpeg_deg 为 1/3 且 disp_orient != 2 时再 +2 */
    assert(zvp_pb_focus_live_rot_index(1, 1, 1, 0, 2) == 1);
    assert(zvp_pb_focus_live_rot_index(1, 1, 1, 0, 0) == 3);
    assert(zvp_pb_focus_live_rot_index(2, 2, 1, 0, 2) == 1);
    assert(zvp_pb_focus_live_rot_index(3, 1, 1, 0, 2) == 3);
    assert(zvp_pb_focus_live_rot_index(3, 1, 1, 0, 1) == 1);

    /* flag_1013 != 0 再叠加 270°（+3） */
    assert(zvp_pb_focus_live_rot_index(1, 1, 1, 1, 2) == 0);
    assert(zvp_pb_focus_live_rot_index(0, 2, 1, 1, 2) == 2);

    /* 越界输入必须拒绝，由调用方回退到 EXIF 推导 */
    assert(zvp_pb_focus_live_rot_index(0, 4, 0, 0, 0) == -1);
    assert(zvp_pb_focus_live_rot_index(5, 0, 0, 0, 0) == -1);
    assert(zvp_pb_focus_live_rot_index(255, 255, 255, 255, 255) == -1);
}

/* ZV-E10 实测形态：0x927C 是裸 IFD（无 II*\0 子 TIFF 头），
 * 条目数据偏移相对外层 EXIF TIFF 头；另有 "SONY DSC \0\0\0" 前缀变体。 */
static void test_pb_focus_bare_ifd_makernote(void)
{
    uint8_t mn[256];
    uint8_t exif[512];
    uint8_t jpg[1024];
    zvp_pb_focus_info_t info;
    size_t mn_off = 0u;

    for (int variant = 0; variant < 2; ++variant) {
        bool prefix = (variant == 1);
        /* 第一遍只为求 MakerNote 在 EXIF 内的偏移（由 EXIF 结构决定） */
        size_t mn_len = pbf_build_mn_bare(mn, 0u, prefix);
        (void)pbf_build_exif_core(exif, mn, mn_len, &mn_off);
        /* 第二遍用真实偏移重建：数据偏移 = mn_off + 局部偏移 */
        mn_len = pbf_build_mn_bare(mn, mn_off, prefix);
        size_t exif_len = pbf_build_exif(exif, mn, mn_len);
        size_t jpg_len = pbf_build_jpeg(jpg, exif, exif_len);

        memset(&info, 0, sizeof(info));
        assert(zvp_pb_focus_parse_jpeg(jpg, jpg_len, &info) == 0);
        assert(info.valid);
        assert(info.img_w == 6000 && info.img_h == 4000);
        assert(info.ref_w == 6000 && info.ref_h == 4000);
        assert(info.cx == 1500 && info.cy == 1000);
        assert(info.fw == 400 && info.fh == 300);
        assert(info.orientation == 1);
    }

    /* 裸 IFD 但偏移写成 MakerNote 局部坐标（错误基准）时不能崩，也不能给出错误框 */
    size_t mn_len = pbf_build_mn_bare(mn, 0u, false);
    mn[0] = 0x00;   /* 条目数改成 0：无有效 IFD，应安全失败 */
    mn[1] = 0x00;
    size_t exif_len = pbf_build_exif(exif, mn, mn_len);
    size_t jpg_len = pbf_build_jpeg(jpg, exif, exif_len);
    memset(&info, 0, sizeof(info));
    assert(zvp_pb_focus_parse_jpeg(jpg, jpg_len, &info) == -3);
    assert(!info.valid);
}

static void test_pb_focus_path_filters_and_companion_raw(void)
{
    /* 1. Fsys 盘符路径兼容反斜杠与正斜杠（真机回放传入 A:\DCIM\...） */
    assert(zvp_hal_is_fsys_drive_path("A:\\DCIM\\100MSDCF\\DSC00294.JPG"));
    assert(zvp_hal_is_fsys_drive_path("B:/ZVP/LOOKS.ZPLOOK"));
    assert(!zvp_hal_is_fsys_drive_path("/mnt/sd/DCIM/DSC00294.JPG"));
    assert(!zvp_hal_is_fsys_drive_path("A:DSC00294.JPG"));
    assert(!zvp_hal_is_fsys_drive_path("a:\\DCIM\\DSC00294.JPG"));
    assert(!zvp_hal_is_fsys_drive_path(""));
    assert(!zvp_hal_is_fsys_drive_path(NULL));

    /* 2. 仅 DCIM 下的 JPG 视为照片；THMBNL 视频缩略图 JPG 直接清框；其余非媒体忽略 */
    assert(zvp_pb_focus_classify_path("A:\\DCIM\\100MSDCF\\DSC00294.JPG") == ZVP_PBF_MEDIA_PHOTO_JPEG);
    assert(zvp_pb_focus_classify_path("A:/dcim/101msdcf/img_0001.jpeg") == ZVP_PBF_MEDIA_PHOTO_JPEG);
    assert(zvp_pb_focus_classify_path("A:\\DCIM\\100MSDCF\\THMBNL.JPG") == ZVP_PBF_MEDIA_PHOTO_JPEG);
    assert(zvp_pb_focus_classify_path("A:\\PRIVATE\\M4ROOT\\THMBNL\\C0026T01.JPG") == ZVP_PBF_MEDIA_CLEAR);
    assert(zvp_pb_focus_classify_path("A:/private/m4root/thmbnl/c0027t01.jpg") == ZVP_PBF_MEDIA_CLEAR);
    assert(zvp_pb_focus_classify_path("A:\\DCIM\\100MSDCF\\DSC00294.ARW") == ZVP_PBF_MEDIA_CLEAR);
    assert(zvp_pb_focus_classify_path("A:\\PRIVATE\\M4ROOT\\CLIP\\C0026.MP4") == ZVP_PBF_MEDIA_CLEAR);
    assert(zvp_pb_focus_classify_path("A:\\DCIM_BAK\\DSC00294.JPG") == ZVP_PBF_MEDIA_IGNORE);
    assert(zvp_pb_focus_classify_path("A:\\PRIVATE\\SONY\\CACHE.JPG") == ZVP_PBF_MEDIA_IGNORE);
    assert(zvp_pb_focus_classify_path("/usr/share/avsystemsound/beeplist.txt") == ZVP_PBF_MEDIA_IGNORE);
    assert(zvp_pb_focus_classify_path("") == ZVP_PBF_MEDIA_IGNORE);
    assert(zvp_pb_focus_classify_path(NULL) == ZVP_PBF_MEDIA_IGNORE);

    /* 3. RAW+JPEG 同名 .ARW 伴生文件不误清框；异名/异目录纯 RAW 或视频触发清框 */
    assert(zvp_pb_focus_same_stem("A:\\DCIM\\100MSDCF\\DSC00294.JPG",
                                  "A:\\DCIM\\100MSDCF\\DSC00294.ARW"));
    assert(zvp_pb_focus_same_stem("A:/dcim/100msdcf/dsc00294.jpg",
                                  "A:\\DCIM\\100MSDCF\\DSC00294.ARW"));
    assert(!zvp_pb_focus_same_stem("A:\\DCIM\\100MSDCF\\DSC00294.JPG",
                                   "A:\\DCIM\\100MSDCF\\DSC00295.ARW"));
    assert(!zvp_pb_focus_same_stem("A:\\DCIM\\100MSDCF\\DSC00294.JPG",
                                   "A:\\DCIM\\101MSDCF\\DSC00294.ARW"));

    const char *cur = "A:\\DCIM\\100MSDCF\\DSC00294.JPG";
    assert(zvp_pb_focus_is_companion_raw("A:\\DCIM\\100MSDCF\\DSC00294.ARW",
                                         cur, NULL, false));
    assert(zvp_pb_focus_is_companion_raw("A:\\DCIM\\100MSDCF\\DSC00294.ARW",
                                         NULL, cur, false));
    assert(!zvp_pb_focus_is_companion_raw("A:\\DCIM\\100MSDCF\\DSC00294.ARW",
                                          NULL, cur, true));
    assert(!zvp_pb_focus_is_companion_raw("A:\\DCIM\\100MSDCF\\DSC00295.ARW",
                                          cur, cur, false));
    assert(!zvp_pb_focus_is_companion_raw("A:\\DCIM\\101MSDCF\\DSC00294.ARW",
                                          cur, cur, false));
    assert(!zvp_pb_focus_is_companion_raw("A:\\PRIVATE\\M4ROOT\\THMBNL\\C0026T01.JPG",
                                          cur, cur, false));
    assert(!zvp_pb_focus_is_companion_raw("A:\\PRIVATE\\M4ROOT\\CLIP\\C0026.MP4",
                                          cur, cur, false));
}

static void test_pb_focus_reopen_skip_and_remove_quiet(void)
{
    const char *jpg_a = "A:\\DCIM\\100MSDCF\\DSC00306.JPG";
    const char *jpg_a_slash = "A:/dcim/100msdcf/dsc00306.jpg";
    const char *jpg_b = "A:\\DCIM\\100MSDCF\\DSC00307.JPG";

    /* 1. 同路径跳过重读：
     * 已安装 0xe49750 Hook 且当前帧有效解析时，超过 REOPEN_MIN_MS 也必须跳过读卡。 */
    assert(zvp_pb_focus_should_skip_reopen(true, true, jpg_a, jpg_a, 5000u, 1000u));
    assert(zvp_pb_focus_should_skip_reopen(true, true, jpg_a_slash, jpg_a, 5000u, 1000u));
    /* 未装 Hook 回退路径：250ms 内限流跳过，超过 250ms 允许重读拿旋转角。 */
    assert(zvp_pb_focus_should_skip_reopen(false, true, jpg_a, jpg_a, 1100u, 1000u));
    assert(!zvp_pb_focus_should_skip_reopen(false, true, jpg_a, jpg_a, 1300u, 1000u));
    /* 上次解析失败（cur_valid == false）时，即使装了 Hook 也允许超过 250ms 后重试。 */
    assert(zvp_pb_focus_should_skip_reopen(true, false, jpg_a, jpg_a, 1100u, 1000u));
    assert(!zvp_pb_focus_should_skip_reopen(true, false, jpg_a, jpg_a, 1300u, 1000u));
    /* 不同照片从不跳过。 */
    assert(!zvp_pb_focus_should_skip_reopen(true, true, jpg_b, jpg_a, 1005u, 1000u));

    /* 2. note_remove 取消待读 + 清当前激活框 + 300ms 删图静默窗： */
    zvp_pbf_queue_t q;
    zvp_pbf_queue_reset(&q);
    char out_path[ZVP_PB_FOCUS_PATH_MAX];
    char clear_path[ZVP_PB_FOCUS_PATH_MAX];
    int out_mode = -1;
    bool want_clear = false;
    bool quiet_suppressed = false;
    bool canceled = false;
    bool cleared = false;

    /* (a) 写模式打开 (mode & 2 != 0) 必须被忽略，防止写盘/改写触发读卡 (#154) */
    zvp_pbf_queue_note_open(&q, jpg_a, 0x02);
    zvp_pbf_queue_note_open(&q, jpg_a, 0x06);
    assert(!zvp_pbf_queue_take(&q, 900u, out_path, sizeof(out_path), &out_mode,
                               &want_clear, clear_path, sizeof(clear_path),
                               &quiet_suppressed));

    /* (b) 命中待读队列：立即取消待读并开启静默窗（即使删的是另一路径） */
    zvp_pbf_queue_note_open(&q, jpg_a, 0x11);
    assert(zvp_pbf_queue_note_remove(&q, jpg_b, 1000u, &canceled, &cleared));
    assert(canceled && !cleared);
    assert(q.remove_quiet_until_ms == 1000u + ZVP_PB_FOCUS_REMOVE_QUIET_MS);
    assert(!zvp_pbf_queue_take(&q, 1050u, out_path, sizeof(out_path), &out_mode,
                               &want_clear, clear_path, sizeof(clear_path),
                               &quiet_suppressed));
    assert(!quiet_suppressed);

    /* (c) 先出队激活 jpg_a，再删 jpg_a，同时紧接着预打开 jpg_b：
     * 必须优先立即放行清框（不受静默窗阻断），并把 jpg_b 暂缓到静默窗结束后再读。 */
    zvp_pbf_queue_note_open(&q, jpg_a, 0x01);
    assert(zvp_pbf_queue_take(&q, 2300u, out_path, sizeof(out_path), &out_mode,
                              &want_clear, clear_path, sizeof(clear_path),
                              &quiet_suppressed));
    assert(!want_clear && out_mode == 0x01);

    assert(zvp_pbf_queue_note_remove(&q, jpg_a_slash, 3000u, &canceled, &cleared));
    assert(!canceled && cleared);
    zvp_pbf_queue_note_open(&q, jpg_b, 0x05);

    assert(zvp_pbf_queue_take(&q, 3010u, out_path, sizeof(out_path), &out_mode,
                              &want_clear, clear_path, sizeof(clear_path),
                              &quiet_suppressed));
    assert(want_clear);
    assert(strcmp(clear_path, jpg_a_slash) == 0);

    /* 3500ms 处于 [3000, 4200) 静默窗内：阻止对 jpg_b 读卡 */
    assert(!zvp_pbf_queue_take(&q, 3500u, out_path, sizeof(out_path), &out_mode,
                               &want_clear, clear_path, sizeof(clear_path),
                               &quiet_suppressed));
    assert(quiet_suppressed);

    /* 4200ms 静默窗期满：正常出队 jpg_b 并透传 open mode */
    assert(zvp_pbf_queue_take(&q, 4200u, out_path, sizeof(out_path), &out_mode,
                              &want_clear, clear_path, sizeof(clear_path),
                              &quiet_suppressed));
    assert(!want_clear && !quiet_suppressed && out_mode == 0x05);
    assert(strcmp(out_path, jpg_b) == 0);

    /* (d) 连续删除时再次命中待读，顺延静默窗 */
    zvp_pbf_queue_note_open(&q, jpg_b, 0x09);
    assert(zvp_pbf_queue_note_remove(&q, jpg_b, 4400u, &canceled, &cleared));
    assert(canceled && cleared);
    assert(q.remove_quiet_until_ms == 4400u + ZVP_PB_FOCUS_REMOVE_QUIET_MS);
}
#endif /* ZVP_FEAT_PB_FOCUS */

/* ============================================================================
 * 胶片模拟包围 (Film Simulation Bracketing) 单元测试
 * ========================================================================== */
#if ZVP_FEAT_FILM_BRACKET

typedef struct mock_fbrk_hw {
    int apply_calls;
    int apply_slot_log[32];
    int apply_rc;
    int restore_calls;
    int active_sel;
    int current_slot;
    int trigger_calls;
    int s2_press_cnt;
    int rel_cnt;
    int trigger_rc;
    bool shutter_pressed;
    uint32_t write_seq;
    uint32_t exp_seq;
    uint32_t live_hits;
    bool playback_open;
    bool movie_recording;
    bool fb_running;
    char last_log[160];
} mock_fbrk_hw_t;

static mock_fbrk_hw_t g_mock_fbrk;

static int mock_fbrk_apply(int sel)
{
    g_mock_fbrk.apply_calls++;
    if (g_mock_fbrk.apply_rc != 0) {
        int rc = g_mock_fbrk.apply_rc;
        g_mock_fbrk.apply_rc = 0;
        return rc;
    }
    if (g_mock_fbrk.apply_calls <= 32) {
        g_mock_fbrk.apply_slot_log[g_mock_fbrk.apply_calls - 1] = sel;
    }
    g_mock_fbrk.current_slot = sel;
    return 0;
}

static int mock_fbrk_restore(void)
{
    g_mock_fbrk.restore_calls++;
    g_mock_fbrk.current_slot = g_mock_fbrk.active_sel;
    return 0;
}

static int mock_fbrk_get_active(void)
{
    return g_mock_fbrk.active_sel;
}

static int mock_fbrk_trigger(bool s1_down, bool s2_down, bool is_release_edge)
{
    (void)s1_down;
    g_mock_fbrk.trigger_calls++;
    if (g_mock_fbrk.trigger_rc != 0) {
        int rc = g_mock_fbrk.trigger_rc;
        g_mock_fbrk.trigger_rc = 0;
        return rc;
    }
    if (is_release_edge) {
        g_mock_fbrk.rel_cnt++;
        g_mock_fbrk.shutter_pressed = false;
    } else if (s2_down) {
        g_mock_fbrk.s2_press_cnt++;
        g_mock_fbrk.shutter_pressed = true;
    }
    return 0;
}

static uint32_t mock_fbrk_write_seq(void) { return g_mock_fbrk.write_seq; }
static uint32_t mock_fbrk_exp_seq(void)   { return g_mock_fbrk.exp_seq; }
static uint32_t mock_fbrk_live_hits(void) { return g_mock_fbrk.live_hits; }
static bool mock_fbrk_is_playback(void)   { return g_mock_fbrk.playback_open; }
static bool mock_fbrk_is_recording(void)  { return g_mock_fbrk.movie_recording; }
static bool mock_fbrk_is_fb_running(void) { return g_mock_fbrk.fb_running; }

static void mock_fbrk_log(const char *msg)
{
    snprintf(g_mock_fbrk.last_log, sizeof(g_mock_fbrk.last_log), "%s", msg ? msg : "");
}

static void init_mock_fbrk_ops(zvp_fbrk_platform_ops_t *ops)
{
    memset(ops, 0, sizeof(*ops));
    ops->apply_temp_slot          = mock_fbrk_apply;
    ops->restore_active_slot      = mock_fbrk_restore;
    ops->get_active_sel           = mock_fbrk_get_active;
    ops->trigger_shutter          = mock_fbrk_trigger;
    ops->get_write_still_seq      = mock_fbrk_write_seq;
    ops->get_exposure_seq         = mock_fbrk_exp_seq;
    ops->get_live_hits            = mock_fbrk_live_hits;
    ops->is_playback_open         = mock_fbrk_is_playback;
    ops->is_movie_recording       = mock_fbrk_is_recording;
    ops->is_focus_bracket_running = mock_fbrk_is_fb_running;
    ops->log_msg                  = mock_fbrk_log;
}

static void reset_mock_fbrk(void)
{
    memset(&g_mock_fbrk, 0, sizeof(g_mock_fbrk));
    g_mock_fbrk.active_sel = 5;   /* 进入武装前的原始滤镜槽位 */
    g_mock_fbrk.current_slot = 5;
    g_mock_fbrk.write_seq = 100u;
    g_mock_fbrk.exp_seq = 200u;
    g_mock_fbrk.live_hits = 50u;
}

static void fbrk_test_arm_default(zvp_fbrk_ctx_t *ctx, uint64_t *now)
{
    zvp_fbrk_config_t cfg;
    zvp_fbrk_default_config(&cfg); /* A=1 B=2 C=3 */
    zvp_fbrk_set_config(ctx, &cfg);
    int apply_before = g_mock_fbrk.apply_calls;
    *now += 10u;
    assert(zvp_fbrk_arm(ctx, *now) == 0);
    assert(ctx->state == ZVP_FBRK_ARMED);
    assert(ctx->saved_sel == 5);
    assert(ctx->temp_slot_active);
    assert(ctx->shots_total == 3u);
    assert(ctx->progress == 0u);
    assert(g_mock_fbrk.apply_calls == apply_before + 1);
    if (apply_before < 32) {
        assert(g_mock_fbrk.apply_slot_log[apply_before] == 1);
    }
    assert(g_mock_fbrk.current_slot == 1);
}

/* 从 SWITCH_WAIT 驱动一次完整的 BT 补拍（滤镜生效 -> 按下 -> 曝光受理 -> 释放 -> 写卡） */
static void fbrk_test_run_bt_shot(zvp_fbrk_ctx_t *ctx, uint64_t *now)
{
    g_mock_fbrk.live_hits += ZVP_FBRK_SETTLE_FRAMES;
    *now += 10u;
    assert(zvp_fbrk_tick(ctx, *now, false));
    assert(ctx->state == ZVP_FBRK_SHOOT_PRESS);

    int press_before = g_mock_fbrk.s2_press_cnt;
    *now += 10u;
    (void)zvp_fbrk_tick(ctx, *now, false);
    assert(ctx->state == ZVP_FBRK_SHOOT_WAIT_EXP);
    assert(g_mock_fbrk.s2_press_cnt == press_before + 1);
    assert(ctx->shutter_pressed);

    g_mock_fbrk.exp_seq++;
    *now += 10u;
    (void)zvp_fbrk_tick(ctx, *now, false);
    assert(ctx->state == ZVP_FBRK_SHOOT_RELEASE);

    int rel_before = g_mock_fbrk.rel_cnt;
    *now += ZVP_FBRK_S2_HOLD_MS;
    (void)zvp_fbrk_tick(ctx, *now, false);
    assert(ctx->state == ZVP_FBRK_WAIT_WRITE);
    assert(g_mock_fbrk.rel_cnt == rel_before + 1);
    assert(!ctx->shutter_pressed);

    g_mock_fbrk.write_seq++;
    *now += 10u;
    (void)zvp_fbrk_tick(ctx, *now, false);
}

static void test_film_bracket_temp_slot_zero_flash_wear(void)
{
    reset_mock_lut_hw_and_disk();

    zvp_lut_platform_ops_t ops;
    init_default_lut_ops(&ops);

    zvp_lut_ctx_t ctx;
    zvp_lut_init(&ctx, &ops);
    assert(zvp_lut_boot_activate(&ctx) == 0);
    assert(ctx.num_slots == 69u);

    /* 先持久化选中第 21 款，作为“进入武装前的原始滤镜” */
    assert(zvp_lut_select_slot(&ctx, 21u, true, true) == 0);
    assert(ctx.active_sel == 21u);
    assert(ctx.hook_installed);
    ctx.cfg_dirty = false;
    g_mock_lut_cfg_disk_len = 0u; /* 清掉 select 写盘计数，之后任何写盘都算违规 */

    uint32_t gen0 = g_mock_color_shm.generation;
    uint8_t bank0 = g_mock_color_shm.active_bank;
    int yap0 = g_mock_lut_yap_calls;
    int dcv0 = g_mock_lut_dcv_calls;

    /* 临时切到槽位 3：仅更新内存 SHM / 硬件参数，不改 active_sel、不置 cfg_dirty、不写盘 */
    assert(zvp_lut_apply_temp_slot(&ctx, 3) == 0);
    assert(ctx.active_sel == 21u);
    assert(!ctx.cfg_dirty);
    assert(g_mock_lut_cfg_disk_len == 0u);
    assert(g_mock_color_shm.magic == ZVP_COLOR_MAGIC);
    assert(g_mock_color_shm.mode == ZVP_COLOR_MODE_ACTIVE);
    assert(g_mock_color_shm.generation == gen0 + 1u);
    assert(g_mock_color_shm.active_bank == (uint8_t)(bank0 ^ 1u));
    assert(ctx.last_apply_rc == 0);
    assert((g_mock_lut_yap_calls + g_mock_lut_dcv_calls) >= (yap0 + dcv0));

    /* live_hits 只读读取（magic 有效时返回 SHM 中的帧计数） */
    g_mock_color_shm.live_hits = 7u;
    assert(zvp_lut_get_live_hits(&ctx) == 7u);
    g_mock_color_shm.magic = 0u;
    assert(zvp_lut_get_live_hits(&ctx) == 0u);
    g_mock_color_shm.magic = ZVP_COLOR_MAGIC;

    /* 临时切到原厂 ST（槽位 0） */
    uint32_t gen1 = g_mock_color_shm.generation;
    assert(zvp_lut_apply_temp_slot(&ctx, 0) == 0);
    assert(ctx.active_sel == 21u);
    assert(!ctx.cfg_dirty);
    assert(g_mock_lut_cfg_disk_len == 0u);
    assert(g_mock_color_shm.mode == ZVP_COLOR_MODE_BYPASS || g_mock_color_shm.mode == ZVP_COLOR_MODE_ACTIVE);
    (void)gen1;

    /* 越界槽位拒绝，且不产生副作用 */
    assert(zvp_lut_apply_temp_slot(&ctx, -1) == -EINVAL);
    assert(zvp_lut_apply_temp_slot(&ctx, 999) == -EINVAL);
    assert(ctx.active_sel == 21u);
    assert(!ctx.cfg_dirty);

    /* 恢复：直接按 active_sel(21) 刷回原状态，仍然零写盘 */
    uint32_t gen2 = g_mock_color_shm.generation;
    assert(zvp_lut_restore_active_slot(&ctx) == 0);
    assert(ctx.active_sel == 21u);
    assert(!ctx.cfg_dirty);
    assert(g_mock_lut_cfg_disk_len == 0u);
    assert(g_mock_color_shm.generation == gen2 + 1u);
    assert(g_mock_color_shm.mode == ZVP_COLOR_MODE_ACTIVE);
}

static void test_film_bracket_three_shot_cycle_and_rearm(void)
{
    reset_mock_fbrk();

    zvp_fbrk_platform_ops_t ops;
    init_mock_fbrk_ops(&ops);
    zvp_fbrk_ctx_t ctx;
    zvp_fbrk_init(&ctx, &ops);

    uint64_t now = 1000u;
    fbrk_test_arm_default(&ctx, &now);

    /* 物理快门第 1 张：先见 exposure_seq 递增 -> WAIT_FIRST_WRITE */
    g_mock_fbrk.exp_seq++;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_WAIT_FIRST_WRITE);
    assert(g_mock_fbrk.apply_calls == 1); /* 写卡完成前不得提前切槽 */

    /* 写卡完成 -> progress=1，自动切至槽位 B(2) */
    g_mock_fbrk.write_seq++;
    now += 10u;
    assert(zvp_fbrk_tick(&ctx, now, false));
    assert(ctx.state == ZVP_FBRK_SWITCH_WAIT);
    assert(ctx.progress == 1u);
    assert(ctx.cur_slot_idx == 1u);
    assert(g_mock_fbrk.apply_calls == 2);
    assert(g_mock_fbrk.apply_slot_log[1] == 2);

    /* 槽位 B 补拍 */
    fbrk_test_run_bt_shot(&ctx, &now);
    assert(ctx.progress == 2u);
    assert(ctx.state == ZVP_FBRK_SWITCH_WAIT);
    assert(ctx.cur_slot_idx == 2u);
    assert(g_mock_fbrk.apply_calls == 3);
    assert(g_mock_fbrk.apply_slot_log[2] == 3);

    /* 槽位 C 补拍 -> 本组完成，自动切回槽位 A 并进入 REARM_WAIT */
    fbrk_test_run_bt_shot(&ctx, &now);
    assert(ctx.progress == 3u);
    assert(ctx.state == ZVP_FBRK_REARM_WAIT);
    assert(ctx.cur_slot_idx == 0u);
    assert(g_mock_fbrk.apply_calls == 4);
    assert(g_mock_fbrk.apply_slot_log[3] == 1);
    assert(g_mock_fbrk.s2_press_cnt == 2);
    assert(g_mock_fbrk.rel_cnt == 2);
    assert(!ctx.shutter_pressed);
    assert(g_mock_fbrk.restore_calls == 0);

    /* 帧稳定后刷新基线，重新进入 ARMED，等待下一次物理快门 */
    g_mock_fbrk.live_hits += ZVP_FBRK_SETTLE_FRAMES;
    now += 10u;
    assert(zvp_fbrk_tick(&ctx, now, false));
    assert(ctx.state == ZVP_FBRK_ARMED);
    assert(ctx.progress == 0u);
    assert(ctx.base_write_seq == g_mock_fbrk.write_seq);
    assert(ctx.base_exp_seq == g_mock_fbrk.exp_seq);
    assert(ctx.saved_sel == 5);
    assert(ctx.temp_slot_active);

    /* 第二次物理快门无缝触发第二组（无需重新武装） */
    g_mock_fbrk.write_seq++;
    now += 10u;
    assert(zvp_fbrk_tick(&ctx, now, false));
    assert(ctx.state == ZVP_FBRK_SWITCH_WAIT);
    assert(ctx.progress == 1u);
    assert(g_mock_fbrk.apply_calls == 5);
    assert(g_mock_fbrk.apply_slot_log[4] == 2);

    fbrk_test_run_bt_shot(&ctx, &now);
    assert(ctx.progress == 2u && ctx.state == ZVP_FBRK_SWITCH_WAIT);
    fbrk_test_run_bt_shot(&ctx, &now);
    assert(ctx.progress == 3u && ctx.state == ZVP_FBRK_REARM_WAIT);

    g_mock_fbrk.live_hits += ZVP_FBRK_SETTLE_FRAMES;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_ARMED);
    assert(g_mock_fbrk.s2_press_cnt == 4);
    assert(g_mock_fbrk.rel_cnt == 4);
    assert(g_mock_fbrk.restore_calls == 0);
}

static void test_film_bracket_two_shot_mode(void)
{
    reset_mock_fbrk();

    zvp_fbrk_platform_ops_t ops;
    init_mock_fbrk_ops(&ops);
    zvp_fbrk_ctx_t ctx;
    zvp_fbrk_init(&ctx, &ops);

    zvp_fbrk_config_t cfg = { 1, 2, ZVP_FBRK_SLOT_NONE };
    zvp_fbrk_set_config(&ctx, &cfg);
    assert(zvp_fbrk_slot_for_stage(&ctx, 2u) == ZVP_FBRK_SLOT_NONE);

    uint64_t now = 2000u;
    now += 10u;
    assert(zvp_fbrk_arm(&ctx, now) == 0);
    assert(ctx.shots_total == 2u);
    assert(g_mock_fbrk.apply_slot_log[0] == 1);

    /* 物理快门首张写卡 -> 切槽 B */
    g_mock_fbrk.write_seq++;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_SWITCH_WAIT);
    assert(ctx.progress == 1u);
    assert(g_mock_fbrk.apply_slot_log[1] == 2);

    /* 仅补拍 1 张即完成整组，直接切回 A */
    fbrk_test_run_bt_shot(&ctx, &now);
    assert(ctx.progress == 2u);
    assert(ctx.state == ZVP_FBRK_REARM_WAIT);
    assert(g_mock_fbrk.apply_calls == 3);
    assert(g_mock_fbrk.apply_slot_log[2] == 1);
    assert(g_mock_fbrk.s2_press_cnt == 1);
    assert(g_mock_fbrk.rel_cnt == 1);

    g_mock_fbrk.live_hits += ZVP_FBRK_SETTLE_FRAMES;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_ARMED);
    assert(ctx.progress == 0u);
    assert(g_mock_fbrk.s2_press_cnt == 1);
}

static void test_film_bracket_cancel_playback_recording(void)
{
    reset_mock_fbrk();

    zvp_fbrk_platform_ops_t ops;
    init_mock_fbrk_ops(&ops);
    zvp_fbrk_ctx_t ctx;
    zvp_fbrk_init(&ctx, &ops);

    uint64_t now = 3000u;

    /* (a) BT 快门已按下时中途取消：必须释放快门、恢复原滤镜、回 IDLE */
    fbrk_test_arm_default(&ctx, &now);
    g_mock_fbrk.write_seq++;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_SWITCH_WAIT);
    g_mock_fbrk.live_hits += ZVP_FBRK_SETTLE_FRAMES;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_SHOOT_PRESS);
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_SHOOT_WAIT_EXP);
    assert(ctx.shutter_pressed);
    assert(g_mock_fbrk.shutter_pressed);

    assert(zvp_fbrk_cancel(&ctx, ZVP_FBRK_ERR_USER_CANCEL) == 0);
    assert(ctx.state == ZVP_FBRK_IDLE);
    assert(!ctx.shutter_pressed);
    assert(!g_mock_fbrk.shutter_pressed);
    assert(g_mock_fbrk.rel_cnt == 1);
    assert(g_mock_fbrk.restore_calls == 1);
    assert(g_mock_fbrk.current_slot == g_mock_fbrk.active_sel);
    assert(ctx.saved_sel == 5);
    assert(!ctx.temp_slot_active);
    assert(ctx.last_err == ZVP_FBRK_ERR_USER_CANCEL);
    assert(!zvp_fbrk_is_active(&ctx));
    assert(!zvp_fbrk_tick(&ctx, now + 100u, false)); /* 取消后 tick 为无操作 */

    /* (b) 武装态进入回放：自动取消并恢复 */
    now += 200u;
    fbrk_test_arm_default(&ctx, &now);
    int restore_before = g_mock_fbrk.restore_calls;
    g_mock_fbrk.playback_open = true;
    now += 10u;
    assert(zvp_fbrk_tick(&ctx, now, false));
    assert(ctx.state == ZVP_FBRK_IDLE);
    assert(ctx.last_err == ZVP_FBRK_ERR_PLAYBACK_ENTER);
    assert(!ctx.temp_slot_active);
    assert(g_mock_fbrk.restore_calls == restore_before + 1);
    assert(g_mock_fbrk.current_slot == g_mock_fbrk.active_sel);
    g_mock_fbrk.playback_open = false;

    /* (c) 补拍切槽期间开始录像：立即取消（快门尚未按下，无需释放） */
    now += 200u;
    fbrk_test_arm_default(&ctx, &now);
    g_mock_fbrk.write_seq++;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_SWITCH_WAIT);
    restore_before = g_mock_fbrk.restore_calls;
    int rel_before = g_mock_fbrk.rel_cnt;
    g_mock_fbrk.movie_recording = true;
    now += 10u;
    assert(zvp_fbrk_tick(&ctx, now, false));
    assert(ctx.state == ZVP_FBRK_IDLE);
    assert(ctx.last_err == ZVP_FBRK_ERR_RECORDING_START);
    assert(g_mock_fbrk.restore_calls == restore_before + 1);
    assert(g_mock_fbrk.rel_cnt == rel_before);
    g_mock_fbrk.movie_recording = false;

    /* (d) 打开 C1 主菜单（menu_open=true）：立即取消并恢复 */
    now += 200u;
    fbrk_test_arm_default(&ctx, &now);
    restore_before = g_mock_fbrk.restore_calls;
    now += 10u;
    assert(zvp_fbrk_tick(&ctx, now, true));
    assert(ctx.state == ZVP_FBRK_IDLE);
    assert(ctx.last_err == ZVP_FBRK_ERR_MENU_OPEN);
    assert(g_mock_fbrk.restore_calls == restore_before + 1);
    assert(g_mock_fbrk.current_slot == g_mock_fbrk.active_sel);
}

static void test_film_bracket_timeouts_and_faults(void)
{
    reset_mock_fbrk();

    zvp_fbrk_platform_ops_t ops;
    init_mock_fbrk_ops(&ops);
    zvp_fbrk_ctx_t ctx;
    zvp_fbrk_init(&ctx, &ops);

    uint64_t now = 4000u;

    /* (a) 曝光受理超时（BT S2 已按下但 exposure_seq 不递增） */
    fbrk_test_arm_default(&ctx, &now);
    g_mock_fbrk.write_seq++;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    g_mock_fbrk.live_hits += ZVP_FBRK_SETTLE_FRAMES;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_SHOOT_PRESS);
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_SHOOT_WAIT_EXP);
    assert(ctx.shutter_pressed);
    int restore_before = g_mock_fbrk.restore_calls;
    int rel_before = g_mock_fbrk.rel_cnt;
    now = ctx.state_enter_ms + ZVP_FBRK_EXP_TIMEOUT_MS;
    assert(zvp_fbrk_tick(&ctx, now, false));
    assert(ctx.state == ZVP_FBRK_IDLE);
    assert(ctx.last_err == ZVP_FBRK_ERR_EXP_TIMEOUT);
    assert(!ctx.shutter_pressed);
    assert(!g_mock_fbrk.shutter_pressed);
    assert(g_mock_fbrk.rel_cnt == rel_before + 1); /* 超时也必须释放 BT 快门 */
    assert(g_mock_fbrk.restore_calls == restore_before + 1);
    assert(g_mock_fbrk.current_slot == g_mock_fbrk.active_sel);

    /* (b) 单张写卡超时（BT 补拍已释放但 write_still_seq 不递增） */
    now += 200u;
    fbrk_test_arm_default(&ctx, &now);
    g_mock_fbrk.write_seq++;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    g_mock_fbrk.live_hits += ZVP_FBRK_SETTLE_FRAMES;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    g_mock_fbrk.exp_seq++;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    now += ZVP_FBRK_S2_HOLD_MS;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_WAIT_WRITE);
    restore_before = g_mock_fbrk.restore_calls;
    now = ctx.state_enter_ms + ZVP_FBRK_WRITE_TIMEOUT_MS;
    assert(zvp_fbrk_tick(&ctx, now, false));
    assert(ctx.state == ZVP_FBRK_IDLE);
    assert(ctx.last_err == ZVP_FBRK_ERR_WRITE_TIMEOUT);
    assert(g_mock_fbrk.restore_calls == restore_before + 1);

    /* (c) 物理快门首张写卡超时 */
    now += 200u;
    fbrk_test_arm_default(&ctx, &now);
    g_mock_fbrk.exp_seq++;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_WAIT_FIRST_WRITE);
    restore_before = g_mock_fbrk.restore_calls;
    now = ctx.state_enter_ms + ZVP_FBRK_WRITE_TIMEOUT_MS;
    assert(zvp_fbrk_tick(&ctx, now, false));
    assert(ctx.state == ZVP_FBRK_IDLE);
    assert(ctx.last_err == ZVP_FBRK_ERR_FIRST_WRITE_TIMEOUT);
    assert(g_mock_fbrk.restore_calls == restore_before + 1);

    /* (d) BT 快门触发失败：取消并恢复，不残留按下态 */
    now += 200u;
    fbrk_test_arm_default(&ctx, &now);
    g_mock_fbrk.write_seq++;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    g_mock_fbrk.live_hits += ZVP_FBRK_SETTLE_FRAMES;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_SHOOT_PRESS);
    restore_before = g_mock_fbrk.restore_calls;
    rel_before = g_mock_fbrk.rel_cnt;
    g_mock_fbrk.trigger_rc = -5;
    now += 10u;
    (void)zvp_fbrk_tick(&ctx, now, false);
    assert(ctx.state == ZVP_FBRK_IDLE);
    assert(ctx.last_err == ZVP_FBRK_ERR_SHUTTER_FAILED);
    assert(!ctx.shutter_pressed);
    assert(!g_mock_fbrk.shutter_pressed);
    assert(g_mock_fbrk.rel_cnt == rel_before);
    assert(g_mock_fbrk.restore_calls == restore_before + 1);
}

static void test_film_bracket_mutex_and_config(void)
{
    reset_mock_fbrk();

    zvp_fbrk_platform_ops_t ops;
    init_mock_fbrk_ops(&ops);
    zvp_fbrk_ctx_t ctx;
    zvp_fbrk_init(&ctx, &ops);

    /* 默认配置与槽位归一化 */
    zvp_fbrk_config_t def;
    zvp_fbrk_default_config(&def);
    assert(def.slot_a == 1 && def.slot_b == 2 && def.slot_c == 3);

    zvp_fbrk_config_t bad = { 99, 99, 99 };
    zvp_fbrk_sanitize_config(&bad, 57u);
    assert(bad.slot_a == 0 && bad.slot_b == 1 && bad.slot_c == ZVP_FBRK_SLOT_NONE);

    zvp_fbrk_config_t okc = { 5, 6, -1 };
    zvp_fbrk_sanitize_config(&okc, 57u);
    assert(okc.slot_a == 5 && okc.slot_b == 6 && okc.slot_c == ZVP_FBRK_SLOT_NONE);

    uint64_t now = 5000u;

    /* 与对焦包围互斥：对焦包围运行中禁止武装，且不触碰 LUT 临时切槽 */
    g_mock_fbrk.fb_running = true;
    assert(zvp_fbrk_arm(&ctx, now) == -EBUSY);
    assert(ctx.state == ZVP_FBRK_IDLE);
    assert(ctx.last_err == ZVP_FBRK_ERR_FB_RUNNING);
    assert(g_mock_fbrk.apply_calls == 0);
    assert(g_mock_fbrk.restore_calls == 0);
    g_mock_fbrk.fb_running = false;

    /* 回放/录像中禁止武装 */
    g_mock_fbrk.playback_open = true;
    assert(zvp_fbrk_arm(&ctx, now) == -EPERM);
    assert(ctx.state == ZVP_FBRK_IDLE);
    assert(ctx.last_err == ZVP_FBRK_ERR_IN_PLAYBACK);
    g_mock_fbrk.playback_open = false;

    g_mock_fbrk.movie_recording = true;
    assert(zvp_fbrk_arm(&ctx, now) == -EPERM);
    assert(ctx.state == ZVP_FBRK_IDLE);
    assert(ctx.last_err == ZVP_FBRK_ERR_RECORDING);
    g_mock_fbrk.movie_recording = false;
    assert(g_mock_fbrk.apply_calls == 0);

    /* 正常武装后重复武装返回 -EBUSY */
    now += 10u;
    assert(zvp_fbrk_arm(&ctx, now) == 0);
    assert(zvp_fbrk_arm(&ctx, now + 10u) == -EBUSY);
    assert(g_mock_fbrk.apply_calls == 1);
    assert(zvp_fbrk_cancel(&ctx, ZVP_FBRK_ERR_USER_CANCEL) == 0);
    assert(ctx.state == ZVP_FBRK_IDLE);
}

#endif /* ZVP_FEAT_FILM_BRACKET */

static int g_mock_before_write_cb_calls = 0;
static uint8_t g_mock_before_write_seen_mask = 0u;
static zvp_zoom_bk_state_t *g_mock_before_write_state_ptr = NULL;

static void mock_zoom_before_write_cb(void *user_data)
{
    (void)user_data;
    g_mock_before_write_cb_calls++;
    /* 回调必须在任何 backup_write 执行之前触发，以便 orig 先落盘 */
    assert(g_mock_backup_write_count == 0);
    if (g_mock_before_write_state_ptr) {
        g_mock_before_write_seen_mask = g_mock_before_write_state_ptr->written_mask;
    }
}

static void test_zoom_bk_dirty_mask_and_movie_key_protection(void)
{
    reset_mocks();
    zvp_wifi5g_platform_ops_t ops = {
        NULL, NULL, NULL, mock_backup_read, mock_backup_write
    };

    /* 初始化模拟相机原厂按键状态：C4={0x12,0x34}, FocusHold={0x56,0x78}, 物理MOVIE键={0x33,0x44} */
    g_mock_bk_zoom_vals[0] = 0x12u;
    g_mock_bk_zoom_vals[1] = 0x34u;
    g_mock_bk_zoom_vals[2] = 0x56u;
    g_mock_bk_zoom_vals[3] = 0x78u;
    g_mock_bk_movie_vals[0] = 0x33u;
    g_mock_bk_movie_vals[1] = 0x44u;

    zvp_zoom_bk_state_t bk;
    memset(&bk, 0, sizeof(bk));
    bool dirty = false;

    /* 1. W/T 为原厂默认或纯插件功能（虚拟模式拨盘 / 滤镜抽屉 / 安全快门 / 禁用）：Backup_write 严格为 0 */
    static const zvp_zoom_func_t k_plugin_only[5] = {
        ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_MODE_DIAL, ZVP_ZOOM_FUNC_LUT_DRAWER,
        ZVP_ZOOM_FUNC_SAFETY_SHUTTER, ZVP_ZOOM_FUNC_DISABLE
    };
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 5; ++j) {
            g_mock_backup_read_count = 0;
            g_mock_backup_write_count = 0;
            g_mock_before_write_cb_calls = 0;
            assert(zvp_zoom_sync_slots(&ops, k_plugin_only[i], k_plugin_only[j],
                                       &bk, mock_zoom_before_write_cb, NULL, &dirty) == 0);
            assert(!dirty && bk.written_mask == 0u);
            assert(g_mock_backup_read_count == 0 && g_mock_backup_write_count == 0);
            assert(g_mock_before_write_cb_calls == 0);
            assert(g_mock_bk_movie_key_write_count == 0);
        }
    }

    /* 2. 仅绑定单个原厂功能（W=白平衡, T=虚拟模式拨盘）：仅占槽 0 (C4)，槽 1 (FocusHold) 零读写，MOVIE 键零触碰 */
    g_mock_backup_read_count = 0;
    g_mock_backup_write_count = 0;
    g_mock_before_write_cb_calls = 0;
    g_mock_before_write_state_ptr = &bk;
    assert(zvp_zoom_sync_slots(&ops, ZVP_ZOOM_FUNC_WB, ZVP_ZOOM_FUNC_MODE_DIAL,
                               &bk, mock_zoom_before_write_cb, NULL, &dirty) == 0);
    assert(dirty && bk.written_mask == 0x1u);
    assert(bk.orig[0] == 0x12u && bk.orig[1] == 0x34u);
    assert(g_mock_before_write_cb_calls == 1 && g_mock_before_write_seen_mask == 0x1u);
    assert(g_mock_backup_read_count == 2 && g_mock_backup_write_count == 2);
    assert(g_mock_bk_zoom_write_counts[0] == 1 && g_mock_bk_zoom_write_counts[1] == 1);
    assert(g_mock_bk_zoom_write_counts[2] == 0 && g_mock_bk_zoom_write_counts[3] == 0);
    assert(g_mock_bk_zoom_vals[0] == ZVP_CUST_FID_WB && g_mock_bk_zoom_vals[1] == ZVP_CUST_FID_WB);
    assert(g_mock_bk_zoom_vals[2] == 0x56u && g_mock_bk_zoom_vals[3] == 0x78u);
    assert(g_mock_bk_movie_key_write_count == 0);

    /* 3a. 切回原厂默认 (STOCK, STOCK)：精确还原 {0x12, 0x34} 到 C4，FocusHold 保持 untouched，written_mask 清 0 */
    g_mock_backup_read_count = 0;
    g_mock_backup_write_count = 0;
    assert(zvp_zoom_sync_slots(&ops, ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_STOCK,
                               &bk, mock_zoom_before_write_cb, NULL, &dirty) == 0);
    assert(dirty && bk.written_mask == 0u);
    assert(bk.orig[0] == 0u && bk.orig[1] == 0u);
    assert(g_mock_backup_read_count == 0 && g_mock_backup_write_count == 2);
    assert(g_mock_bk_zoom_vals[0] == 0x12u && g_mock_bk_zoom_vals[1] == 0x34u);
    assert(g_mock_bk_zoom_vals[2] == 0x56u && g_mock_bk_zoom_vals[3] == 0x78u);

    /* 3b. 再次模拟冷启动执行同步 (STOCK, STOCK)：不再写回，Backup_write 严格为 0 */
    g_mock_backup_read_count = 0;
    g_mock_backup_write_count = 0;
    assert(zvp_zoom_sync_slots(&ops, ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_STOCK,
                               &bk, mock_zoom_before_write_cb, NULL, &dirty) == 0);
    assert(!dirty && bk.written_mask == 0u);
    assert(g_mock_backup_read_count == 0 && g_mock_backup_write_count == 0);

    /* 3c. 双原厂功能同时占用再释放其中之一（ISO + WB -> STOCK + WB -> STOCK + STOCK） */
    assert(zvp_zoom_sync_slots(&ops, ZVP_ZOOM_FUNC_ISO, ZVP_ZOOM_FUNC_WB,
                               &bk, mock_zoom_before_write_cb, NULL, &dirty) == 0);
    assert(bk.written_mask == 0x3u);
    assert(bk.orig[0] == 0x12u && bk.orig[1] == 0x34u);
    assert(bk.orig[2] == 0x56u && bk.orig[3] == 0x78u);
    assert(g_mock_bk_zoom_vals[0] == ZVP_CUST_FID_ISO && g_mock_bk_zoom_vals[2] == ZVP_CUST_FID_WB);
    /* 释放为仅 W=STOCK, T=WB：仅剩 1 槽 (C4) 承接 WB，槽 1 应精准归还原值 {0x56, 0x78} 并清 bit 1 */
    assert(zvp_zoom_sync_slots(&ops, ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_WB,
                               &bk, mock_zoom_before_write_cb, NULL, &dirty) == 0);
    assert(dirty && bk.written_mask == 0x1u);
    assert(g_mock_bk_zoom_vals[0] == ZVP_CUST_FID_WB && g_mock_bk_zoom_vals[1] == ZVP_CUST_FID_WB);
    assert(g_mock_bk_zoom_vals[2] == 0x56u && g_mock_bk_zoom_vals[3] == 0x78u);

    /* 4. 旧版 07512df (v8..v12) / cb51100 (v13) 遗留配置：即使带全 0 orig 与脏 mask，也必须强制清 0 零回写 */
    const uint8_t dirty_zeros[4] = { 0u, 0u, 0u, 0u };
    for (uint32_t old_ver = 8u; old_ver <= 13u; ++old_ver) {
        zvp_zoom_load_bk_from_prefs_fields(old_ver, ZVP_ZOOM_BK_V2_MAGIC, 0x07u, dirty_zeros, &bk);
        assert(bk.written_mask == 0u);
    }
    /* v14 但魔数错误同样不得信任 */
    zvp_zoom_load_bk_from_prefs_fields(ZVP_ZOOM_BK_PREFS_V2_VERSION, 0x00u, 0x03u, dirty_zeros, &bk);
    assert(bk.written_mask == 0u);
    /* 加载旧配置后再同步默认 STOCK/STOCK 或安全恢复：绝不写回任何历史 0x00 */
    g_mock_backup_write_count = 0;
    assert(zvp_zoom_sync_slots(&ops, ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_STOCK,
                               &bk, NULL, NULL, &dirty) == 0);
    assert(zvp_recovery_restore_zoom_backup_vals(&ops, bk.written_mask, bk.orig) == 0);
    assert(g_mock_backup_write_count == 0);
    assert(g_mock_bk_movie_vals[0] == 0x33u && g_mock_bk_movie_vals[1] == 0x44u);
    assert(g_mock_bk_movie_key_write_count == 0);

    /* 5. v14 合法加载 + zvp_recovery_restore_zoom_backup_vals 仅还原 written_mask 置位槽 */
    const uint8_t v2_orig[4] = { 0x11u, 0x22u, 0x56u, 0x78u };
    zvp_zoom_load_bk_from_prefs_fields(ZVP_ZOOM_BK_PREFS_V2_VERSION, ZVP_ZOOM_BK_V2_MAGIC,
                                       0x2u, v2_orig, &bk);
    assert(bk.written_mask == 0x2u);
    assert(bk.orig[0] == 0u && bk.orig[1] == 0u); /* bit 0 未置位不拷贝 */
    assert(bk.orig[2] == 0x56u && bk.orig[3] == 0x78u);
    g_mock_bk_zoom_vals[0] = 0xAAu;
    g_mock_bk_zoom_vals[1] = 0xBBu;
    g_mock_bk_zoom_vals[2] = ZVP_CUST_FID_WB;
    g_mock_bk_zoom_vals[3] = ZVP_CUST_FID_WB;
    g_mock_backup_write_count = 0;
    assert(zvp_recovery_restore_zoom_backup_vals(&ops, bk.written_mask, bk.orig) == 0);
    assert(g_mock_backup_write_count == 2);
    assert(g_mock_bk_zoom_vals[0] == 0xAAu && g_mock_bk_zoom_vals[1] == 0xBBu); /* 未置位槽零写入 */
    assert(g_mock_bk_zoom_vals[2] == 0x56u && g_mock_bk_zoom_vals[3] == 0x78u);
    assert(g_mock_bk_movie_key_write_count == 0);
}

#if ZVP_FEAT_DOUBLE_EXP
/* ============================================================================
 * 双重曝光（Double Exposure）完整单测
 * ========================================================================== */

static void test_dexp_blend_math(void)
{
    const uint8_t vals[] = { 0u, 1u, 17u, 50u, 127u, 128u, 200u, 254u, 255u };
    for (size_t i = 0; i < sizeof(vals); ++i) {
        for (size_t j = 0; j < sizeof(vals); ++j) {
            uint32_t a = vals[i], b = vals[j];
            uint32_t screen = 255u - ((((255u - a) * (255u - b) + 128u) * 257u) >> 16);
            uint32_t multiply = (((a * b + 128u) * 257u) >> 16);
            uint32_t weighted = ((a * 166u + b * 90u + 128u) >> 8);
            uint32_t average = ((a + b + 1u) >> 1);
            uint32_t lighten = (a > b) ? a : b;
            assert(zvp_dexp_blend_channel(vals[i], vals[j], ZVP_DEXP_BLEND_SCREEN) == (uint8_t)screen);
            assert(zvp_dexp_blend_channel(vals[i], vals[j], ZVP_DEXP_BLEND_MULTIPLY) == (uint8_t)multiply);
            assert(zvp_dexp_blend_channel(vals[i], vals[j], ZVP_DEXP_BLEND_WEIGHTED) == (uint8_t)weighted);
            assert(zvp_dexp_blend_channel(vals[i], vals[j], ZVP_DEXP_BLEND_AVERAGE) == (uint8_t)average);
            assert(zvp_dexp_blend_channel(vals[i], vals[j], ZVP_DEXP_BLEND_LIGHTEN) == (uint8_t)lighten);
        }
    }

    /* 同尺寸快速通道：验证 5 种混合模式与逐通道公式逐字节一致 */
    for (int m = 0; m < (int)ZVP_DEXP_BLEND_COUNT; ++m) {
        uint8_t sa[4 * 3] = { 10u, 80u, 200u,  0u, 128u, 255u,  64u, 192u, 33u,  240u, 15u, 127u };
        const uint8_t sb[4 * 3] = { 200u, 50u, 10u,  255u, 128u, 0u,  192u, 64u, 210u,  20u, 230u, 128u };
        uint8_t exp[4 * 3];
        for (int k = 0; k < 12; ++k) {
            exp[k] = zvp_dexp_blend_channel(sa[k], sb[k], (zvp_dexp_blend_t)m);
        }
        zvp_dexp_blend_inplace(sa, 2, 2, sb, 2, 2, (zvp_dexp_blend_t)m);
        assert(memcmp(sa, exp, sizeof(sa)) == 0);
    }

    /* 双线性重采样对齐：A 4x2 (全 100), B 2x1 ({10,20,30}, {200,100,50}) */
    uint8_t a[4 * 2 * 3];
    uint8_t b[1 * 2 * 3] = { 10u, 20u, 30u,  200u, 100u, 50u };
    for (int i = 0; i < 4 * 2; ++i) {
        a[i * 3 + 0] = 100u;
        a[i * 3 + 1] = 100u;
        a[i * 3 + 2] = 100u;
    }
    zvp_dexp_blend_inplace(a, 4, 2, b, 2, 1, ZVP_DEXP_BLEND_LIGHTEN);
    /* x=0 -> B=(10,20,30) -> max=100; x=1 -> B R≈73 -> 100; x=2 -> B R≈137; x=3 -> B R=200 */
    for (int y = 0; y < 2; ++y) {
        const uint8_t *p0 = a + (y * 4 + 0) * 3;
        const uint8_t *p1 = a + (y * 4 + 1) * 3;
        const uint8_t *p2 = a + (y * 4 + 2) * 3;
        const uint8_t *p3 = a + (y * 4 + 3) * 3;
        assert(p0[0] == 100u && p0[1] == 100u && p0[2] == 100u);
        assert(p1[0] == 100u);
        assert(p2[0] >= 135u && p2[0] <= 138u);
        assert(p3[0] == 200u && p3[1] == 100u && p3[2] == 100u);
    }

    /* 尺寸不匹配的 Screen/Average 输出尺寸恒为 A */
    uint8_t a2[2 * 2 * 3];
    uint8_t b2[3 * 1 * 3];
    memset(a2, 80, sizeof(a2));
    memset(b2, 160, sizeof(b2));
    zvp_dexp_blend_inplace(a2, 2, 2, b2, 3, 1, ZVP_DEXP_BLEND_AVERAGE);
    assert(a2[0] == 120u && a2[sizeof(a2) - 1] == 120u);

    /* 1x1 / 非对称尺寸边界：dw=dh=1 与 sw=sh=1 均不得越界或跳过 */
    uint8_t one_a[3] = { 10u, 20u, 30u };
    uint8_t one_b[3] = { 150u, 60u, 90u };
    zvp_dexp_blend_inplace(one_a, 1, 1, one_b, 1, 1, ZVP_DEXP_BLEND_AVERAGE);
    assert(one_a[0] == 80u && one_a[1] == 40u && one_a[2] == 60u);

    uint8_t b_3x4[3 * 4 * 3];
    memset(b_3x4, 0, sizeof(b_3x4));
    b_3x4[0] = 200u; b_3x4[1] = 50u; b_3x4[2] = 10u;
    uint8_t one_a2[3] = { 10u, 20u, 30u };
    zvp_dexp_blend_inplace(one_a2, 1, 1, b_3x4, 3, 4, ZVP_DEXP_BLEND_LIGHTEN);
    assert(one_a2[0] == 200u && one_a2[1] == 50u && one_a2[2] == 30u);

    uint8_t a_3x4[3 * 4 * 3];
    memset(a_3x4, 0, sizeof(a_3x4));
    uint8_t b_1x1[3] = { 60u, 120u, 240u };
    zvp_dexp_blend_inplace(a_3x4, 3, 4, b_1x1, 1, 1, ZVP_DEXP_BLEND_AVERAGE);
    for (size_t i = 0u; i < sizeof(a_3x4); ++i) {
        assert(a_3x4[i] == b_1x1[i % 3u] / 2u);
    }
}

static void test_dexp_ghost_orientation_and_alpha(void)
{
    /* 2x2: TL 红, TR 绿, BL 蓝, BR 白 */
    const uint8_t rgb[2 * 2 * 3] = {
        255, 0, 0,   0, 255, 0,
        0, 0, 255,   255, 255, 255
    };
    uint32_t out[4 * 2];
    assert(zvp_dexp_build_ghost_argb(rgb, 2, 2, 1, ZVP_DEXP_ALPHA_40_BYTE, out, 4, 2) == 0);
    assert(out[0] == 0u && out[3] == 0u); /* 居中两侧透明 */
    assert(out[1] == (((uint32_t)0x66u << 24) | 0xFF0000u)); /* TL 红 */
    assert(out[2] == (((uint32_t)0x66u << 24) | 0x00FF00u)); /* TR 绿 */
    assert(out[5] == (((uint32_t)0x66u << 24) | 0x0000FFu)); /* BL 蓝 */
    assert(out[6] == (((uint32_t)0x66u << 24) | 0xFFFFFFu)); /* BR 白 */

    /* 关闭透明度：全透明 */
    assert(zvp_dexp_build_ghost_argb(rgb, 2, 2, 1, 0u, out, 4, 2) == 0);
    for (int i = 0; i < 8; ++i) assert(out[i] == 0u);

    /* Orientation=6 (90° CW): 2x1 源 -> 摆正后 1x2；源左红右绿，旋转后上绿下红 */
    const uint8_t row[2 * 3] = { 255, 0, 0,  0, 255, 0 };
    uint32_t rot[1 * 4];
    assert(zvp_dexp_build_ghost_argb(row, 2, 1, 6, ZVP_DEXP_ALPHA_60_BYTE, rot, 1, 4) == 0);
    /* fit: ow=1, oh=2 in 1x4 -> dh=2, dw=1, off_y=1（上下留透明） */
    assert(rot[0] == 0u && rot[3] == 0u);
    assert(rot[1] == (((uint32_t)0x99u << 24) | 0xFF0000u));
    assert(rot[2] == (((uint32_t)0x99u << 24) | 0x00FF00u));
}

static void dexp_test_patch_exif_orientation(uint8_t *payload, size_t len, uint16_t orient)
{
    assert(len > 60u && memcmp(payload, "Exif\0\0", 6u) == 0);
    bool le = (payload[6] == 'I');
    assert(le);
    uint8_t *t = payload + 6u;
    uint32_t ifd0 = (uint32_t)t[4] | ((uint32_t)t[5] << 8) | ((uint32_t)t[6] << 16) | ((uint32_t)t[7] << 24);
    uint16_t cnt = (uint16_t)(t[ifd0] | (t[ifd0 + 1] << 8));
    for (uint16_t i = 0; i < cnt; ++i) {
        uint8_t *e = t + ifd0 + 2u + i * 12u;
        uint16_t tag = (uint16_t)(e[0] | (e[1] << 8));
        if (tag == 0x0112u) {
            e[8] = (uint8_t)(orient & 0xFFu);
            e[9] = (uint8_t)(orient >> 8);
            return;
        }
    }
    assert(0);
}

static void test_dexp_jpeg_roundtrip_and_exif(void)
{
    const int w = 64, h = 48;
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * (size_t)h * 3u);
    assert(rgb != NULL);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t *p = rgb + ((size_t)y * (size_t)w + (size_t)x) * 3u;
            p[0] = (uint8_t)(40 + x * 3);
            p[1] = (uint8_t)(30 + y * 4);
            p[2] = (uint8_t)(40 + x * 2);
        }
    }
    uint8_t *exif = NULL;
    size_t exif_len = 0u;
    assert(zvp_dexp_exif_build_app1(NULL, 0u, (uint32_t)w, (uint32_t)h,
                                    "OLD-SOFT", &exif, &exif_len) == 0);
    assert(exif && exif_len > 32u);
    dexp_test_patch_exif_orientation(exif, exif_len, 6u);
    zvp_dexp_exif_info_t info;
    assert(zvp_dexp_exif_parse_info(exif, exif_len, &info) == 0);
    assert(info.image_width == (uint32_t)w && info.image_length == (uint32_t)h);
    assert(info.pixel_x_dimension == (uint32_t)w && info.pixel_y_dimension == (uint32_t)h);
    assert(info.orientation == 6u && info.has_orientation);
    assert(strcmp(info.software, "OLD-SOFT") == 0);

    /* 克隆 EXIF：更新尺寸与 Software，保留 Orientation=6 */
    uint8_t *exif2 = NULL;
    size_t exif2_len = 0u;
    assert(zvp_dexp_exif_build_app1(exif, exif_len, 128u, 96u,
                                    ZVP_DEXP_SOFTWARE_TAG, &exif2, &exif2_len) == 0);
    assert(zvp_dexp_exif_parse_info(exif2, exif2_len, &info) == 0);
    assert(info.image_width == 128u && info.image_length == 96u);
    assert(info.pixel_x_dimension == 128u && info.pixel_y_dimension == 96u);
    assert(info.orientation == 6u);
    assert(strcmp(info.software, ZVP_DEXP_SOFTWARE_TAG) == 0);

    /* 基线 JPEG 编码 -> 解析 -> 解码闭环 */
    uint8_t *jpg = NULL;
    size_t jpg_len = 0u;
    assert(zvp_dexp_encode_jpeg(rgb, w, h, 90, 420, exif2, exif2_len, &jpg, &jpg_len) == 0);
    assert(jpg && jpg_len > 200u);
    assert(jpg[0] == 0xFFu && jpg[1] == 0xD8u);
    assert(jpg[jpg_len - 2u] == 0xFFu && jpg[jpg_len - 1u] == 0xD9u);

    zvp_dexp_jpeg_meta_t meta;
    assert(zvp_dexp_parse_jpeg_meta(jpg, jpg_len, &meta) == 0);
    assert(meta.width == w && meta.height == h);
    assert(meta.has_app1 && meta.app1_len > 32u);
    assert(meta.orientation == 6u);
    assert(!meta.has_preview);

    uint8_t *dec = NULL;
    int dw = 0, dh = 0;
    assert(zvp_dexp_decode_jpeg_rgb(jpg, jpg_len, 0, &dec, &dw, &dh) == 0);
    assert(dw == w && dh == h);
    int max_err = 0;
    for (int i = 0; i < w * h * 3; ++i) {
        int diff = (int)dec[i] - (int)rgb[i];
        if (diff < 0) diff = -diff;
        if (diff > max_err) max_err = diff;
    }
    assert(max_err <= 12); /* 快速 32-bit Loeffler FDCT + YUV420 色度抽样 + 量化容差 */

    /* 422 模式也能编码/解码 */
    uint8_t *jpg422 = NULL;
    size_t jpg422_len = 0u;
    assert(zvp_dexp_encode_jpeg(rgb, w, h, 90, 422, NULL, 0u, &jpg422, &jpg422_len) == 0);
    uint8_t *dec422 = NULL;
    int dw422 = 0, dh422 = 0;
    assert(zvp_dexp_decode_jpeg_rgb(jpg422, jpg422_len, 0, &dec422, &dw422, &dh422) == 0);
    assert(dw422 == w && dh422 == h);

    /* 内嵌预览（尾部追加 SOI/EOI）提取 */
    const int pw = 320, ph = 240;
    uint8_t *prgb = (uint8_t *)malloc((size_t)pw * (size_t)ph * 3u);
    assert(prgb != NULL);
    for (int y = 0; y < ph; ++y) {
        for (int x = 0; x < pw; ++x) {
            uint8_t *p = prgb + ((size_t)y * (size_t)pw + (size_t)x) * 3u;
            p[0] = (uint8_t)(x / 2);
            p[1] = (uint8_t)(y / 2);
            p[2] = 128u;
        }
    }
    uint8_t *pjpg = NULL;
    size_t pjpg_len = 0u;
    assert(zvp_dexp_encode_jpeg(prgb, pw, ph, 85, 420, NULL, 0u, &pjpg, &pjpg_len) == 0);
    uint8_t *combined = (uint8_t *)malloc(jpg_len + pjpg_len);
    assert(combined != NULL);
    memcpy(combined, jpg, jpg_len);
    memcpy(combined + jpg_len, pjpg, pjpg_len);
    size_t combined_len = jpg_len + pjpg_len;
    assert(zvp_dexp_parse_jpeg_meta(combined, combined_len, &meta) == 0);
    assert(meta.has_preview);
    assert(meta.preview_offset == jpg_len);
    assert(meta.preview_len == pjpg_len);
    assert(meta.preview_w == pw && meta.preview_h == ph);
    const uint8_t *pp = NULL;
    size_t plen = 0u;
    uint16_t mw = 0, mh = 0;
    assert(zvp_dexp_extract_embedded_preview(combined, combined_len, &pp, &plen, &mw, &mh) == 0);
    assert(pp == combined + jpg_len && plen == pjpg_len && mw == pw && mh == ph);

    /* 构造 APP2/MPF 指向尾部预览：优先按 MPF 解析 */
    size_t mpf_entries_off = 8u + 2u + 12u + 4u; /* TIFF hdr + IFD0(count1+entry)+next */
    size_t mpf_tiff_len = mpf_entries_off + 32u;
    size_t mpf_payload_len = 4u + mpf_tiff_len; /* "MPF\0" + TIFF */
    size_t app2_total = 2u + 2u + mpf_payload_len; /* marker + len + payload */
    size_t new_main_len = jpg_len + app2_total; /* SOI + APP2 + rest */
    size_t mpf_base_in_file = 2u + 4u; /* SOI(2) + FF E2 + len(2) => "MPF\0" offset */
    size_t preview_off_from_mpf = new_main_len - mpf_base_in_file;
    uint8_t *mpf_payload = (uint8_t *)calloc(1u, mpf_payload_len);
    assert(mpf_payload != NULL);
    memcpy(mpf_payload, "MPF\0", 4u);
    uint8_t *mt = mpf_payload + 4u;
    mt[0] = 'I'; mt[1] = 'I';
    mt[2] = 42u; mt[3] = 0u;
    mt[4] = 8u; /* IFD0 offset */
    mt[8] = 1u; /* entry count */
    /* tag 0xB002, type UNDEFINED(7), count=32, value offset=mpf_entries_off */
    mt[10] = 0x02u; mt[11] = 0xB0u;
    mt[12] = 7u; mt[13] = 0u;
    mt[14] = 32u; mt[15] = 0u; mt[16] = 0u; mt[17] = 0u;
    mt[18] = (uint8_t)(mpf_entries_off & 0xFFu);
    mt[19] = (uint8_t)((mpf_entries_off >> 8) & 0xFFu);
    uint8_t *me = mt + mpf_entries_off;
    /* entry 0 (primary) */
    me[0] = 0x03u; me[1] = 0x00u;
    me[4] = (uint8_t)(jpg_len & 0xFFu); me[5] = (uint8_t)((jpg_len >> 8) & 0xFFu);
    me[6] = (uint8_t)((jpg_len >> 16) & 0xFFu); me[7] = (uint8_t)((jpg_len >> 24) & 0xFFu);
    me[8] = 0u;
    /* entry 1 (preview) */
    uint8_t *e1 = me + 16u;
    e1[0] = 0x00u;
    e1[4] = (uint8_t)(pjpg_len & 0xFFu); e1[5] = (uint8_t)((pjpg_len >> 8) & 0xFFu);
    e1[6] = (uint8_t)((pjpg_len >> 16) & 0xFFu); e1[7] = (uint8_t)((pjpg_len >> 24) & 0xFFu);
    e1[8] = (uint8_t)(preview_off_from_mpf & 0xFFu);
    e1[9] = (uint8_t)((preview_off_from_mpf >> 8) & 0xFFu);
    e1[10] = (uint8_t)((preview_off_from_mpf >> 16) & 0xFFu);
    e1[11] = (uint8_t)((preview_off_from_mpf >> 24) & 0xFFu);

    uint8_t *with_mpf = (uint8_t *)malloc(new_main_len + pjpg_len);
    assert(with_mpf != NULL);
    with_mpf[0] = 0xFFu; with_mpf[1] = 0xD8u;
    with_mpf[2] = 0xFFu; with_mpf[3] = 0xE2u;
    with_mpf[4] = (uint8_t)((mpf_payload_len + 2u) >> 8);
    with_mpf[5] = (uint8_t)((mpf_payload_len + 2u) & 0xFFu);
    memcpy(with_mpf + 6u, mpf_payload, mpf_payload_len);
    memcpy(with_mpf + 2u + app2_total, jpg + 2u, jpg_len - 2u);
    memcpy(with_mpf + new_main_len, pjpg, pjpg_len);
    assert(zvp_dexp_parse_jpeg_meta(with_mpf, new_main_len + pjpg_len, &meta) == 0);
    assert(meta.has_preview);
    assert(meta.preview_offset == new_main_len);
    assert(meta.preview_len == pjpg_len);
    assert(meta.preview_w == pw && meta.preview_h == ph);

    free(with_mpf);
    free(mpf_payload);
    free(combined);
    free(pjpg);
    free(prgb);
    free(dec422);
    free(jpg422);
    free(dec);
    free(jpg);
    free(exif2);
    free(exif);
    free(rgb);
}

/* ---------- 状态机内存 mock ---------- */

#define ZVP_DEXP_TEST_FILES 12

typedef struct dexp_test_file {
    char path[256];
    uint8_t *data;
    size_t len;
} dexp_test_file_t;

static dexp_test_file_t g_dx_files[ZVP_DEXP_TEST_FILES];
static int g_dx_file_count = 0;
static uint32_t g_dx_seq = 0u;
static bool g_dx_playback = false;
static bool g_dx_recording = false;
static bool g_dx_fb_running = false;
static bool g_dx_fbrk_active = false;
static bool g_dx_fail_alloc_next = false;
static size_t g_dx_fail_alloc_size = 0u;
static int g_dx_mkdir_calls = 0;
static char g_dx_last_write_dir[256];
static int g_dx_detach_calls = 0;
static zvp_dexp_ctx_t *g_dx_detach_ctx = NULL;
static bool g_dx_fat32_strict = false;

static void dx_mock_ghost_detach(void)
{
    /* 必须在释放 ghost_buf 之前被调用，否则 LVGL 下一帧会读到已释放像素 */
    assert(g_dx_detach_ctx != NULL && g_dx_detach_ctx->ghost_buf != NULL);
    g_dx_detach_calls++;
}

static void dx_mock_reset(void)
{
    for (int i = 0; i < g_dx_file_count; ++i) {
        free(g_dx_files[i].data);
        g_dx_files[i].data = NULL;
        g_dx_files[i].len = 0u;
        g_dx_files[i].path[0] = '\0';
    }
    g_dx_file_count = 0;
    g_dx_seq = 0u;
    g_dx_playback = false;
    g_dx_recording = false;
    g_dx_fb_running = false;
    g_dx_fbrk_active = false;
    g_dx_fail_alloc_next = false;
    g_dx_fail_alloc_size = 0u;
    g_dx_mkdir_calls = 0;
    g_dx_last_write_dir[0] = '\0';
    g_dx_detach_calls = 0;
    g_dx_detach_ctx = NULL;
    g_dx_fat32_strict = false;
    zvp_dexp_reset_noted_jpg();
}

static dexp_test_file_t *dx_mock_find(const char *path)
{
    if (!path) return NULL;
    for (int i = 0; i < g_dx_file_count; ++i) {
        if (strcmp(g_dx_files[i].path, path) == 0) return &g_dx_files[i];
    }
    return NULL;
}

static int dx_mock_put(const char *path, const uint8_t *data, size_t len)
{
    dexp_test_file_t *f = dx_mock_find(path);
    if (!f) {
        assert(g_dx_file_count < ZVP_DEXP_TEST_FILES);
        f = &g_dx_files[g_dx_file_count++];
        memset(f, 0, sizeof(*f));
        snprintf(f->path, sizeof(f->path), "%s", path);
    } else {
        free(f->data);
    }
    f->data = (uint8_t *)malloc(len ? len : 1u);
    assert(f->data != NULL);
    if (len) memcpy(f->data, data, len);
    f->len = len;
    return 0;
}

static int dx_mock_read_range(const char *path, size_t offset, void *buf, size_t len, size_t *out_len)
{
    if (out_len) *out_len = 0u;
    dexp_test_file_t *f = dx_mock_find(path);
    if (!f) return -ENOENT;
    if (offset >= f->len) return 0;
    size_t avail = f->len - offset;
    size_t take = len < avail ? len : avail;
    if (take) memcpy(buf, f->data + offset, take);
    if (out_len) *out_len = take;
    return 0;
}

static int dx_mock_write(const char *dir, const char *path, const void *buf, size_t len)
{
    if (dir) snprintf(g_dx_last_write_dir, sizeof(g_dx_last_write_dir), "%s", dir);
    if (g_dx_fat32_strict && path) {
        const char *base = strrchr(path, '/');
        const char *bs = strrchr(path, '\\');
        if (bs && (!base || bs > base)) base = bs;
        base = base ? (base + 1) : path;
        if (!zvp_fsys_is_valid_83_segment(base)) {
            return ZVP_FSYS_ERR_INVALID_PATH;
        }
    }
    return dx_mock_put(path, (const uint8_t *)buf, len);
}

static int dx_mock_mkdir(const char *path)
{
    (void)path;
    g_dx_mkdir_calls++;
    return 0;
}

static int dx_mock_exists(const char *path)
{
    return dx_mock_find(path) != NULL ? 1 : 0;
}

static uint32_t dx_mock_seq(void) { return g_dx_seq; }
static bool dx_mock_playback(void) { return g_dx_playback; }
static bool dx_mock_recording(void) { return g_dx_recording; }
static bool dx_mock_fb(void) { return g_dx_fb_running; }
static bool dx_mock_fbrk(void) { return g_dx_fbrk_active; }

static void *dx_mock_alloc(size_t size)
{
    if (g_dx_fail_alloc_next) {
        g_dx_fail_alloc_next = false;
        return NULL;
    }
    if (g_dx_fail_alloc_size != 0u && size == g_dx_fail_alloc_size) {
        return NULL;
    }
    return malloc(size);
}

static void dx_mock_free(void *ptr) { free(ptr); }
static void dx_mock_log(const char *msg) { (void)msg; }

static zvp_dexp_platform_ops_t dx_mock_ops(void)
{
    zvp_dexp_platform_ops_t ops;
    memset(&ops, 0, sizeof(ops));
    ops.read_sd_range = dx_mock_read_range;
    ops.write_sd_file = dx_mock_write;
    ops.mkdir = dx_mock_mkdir;
    ops.file_exists = dx_mock_exists;
    ops.get_write_still_seq = dx_mock_seq;
    ops.take_noted_jpg = zvp_dexp_take_noted_jpg;
    ops.is_playback_open = dx_mock_playback;
    ops.is_movie_recording = dx_mock_recording;
    ops.is_focus_bracket_running = dx_mock_fb;
    ops.is_film_bracket_active = dx_mock_fbrk;
    ops.alloc = dx_mock_alloc;
    ops.free = dx_mock_free;
    ops.before_ghost_free = dx_mock_ghost_detach;
    ops.log_msg = dx_mock_log;
    return ops;
}

static void dx_make_src_jpeg(const char *path, uint8_t r, uint8_t g, uint8_t b)
{
    const int w = 64, h = 48;
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * (size_t)h * 3u);
    assert(rgb != NULL);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t *p = rgb + ((size_t)y * (size_t)w + (size_t)x) * 3u;
            p[0] = (uint8_t)((r + x) > 255 ? 255 : (r + x));
            p[1] = (uint8_t)((g + y) > 255 ? 255 : (g + y));
            p[2] = (uint8_t)((b + (x ^ y)) > 255 ? 255 : (b + (x ^ y)));
        }
    }
    uint8_t *exif = NULL;
    size_t exif_len = 0u;
    assert(zvp_dexp_exif_build_app1(NULL, 0u, (uint32_t)w, (uint32_t)h,
                                    "SRC", &exif, &exif_len) == 0);
    uint8_t *jpg = NULL;
    size_t jpg_len = 0u;
    assert(zvp_dexp_encode_jpeg(rgb, w, h, 90, 420, exif, exif_len, &jpg, &jpg_len) == 0);
    assert(dx_mock_put(path, jpg, jpg_len) == 0);
    free(jpg);
    free(exif);
    free(rgb);
}

static bool dx_wait_state(zvp_dexp_ctx_t *ctx, zvp_dexp_state_t target, uint64_t *now_ms)
{
    for (int i = 0; i < 600; ++i) {
        *now_ms += 5u;
        (void)zvp_dexp_tick(ctx, *now_ms);
        if (ctx->state == target) return true;
        usleep(1000);
    }
    fprintf(stderr, "[dexp debug] wait %d failed: state=%d err=%d job_done=%d job_rc=%d worker=%d status=%s\n",
            (int)target, (int)ctx->state, (int)ctx->last_err, ctx->job_done ? 1 : 0,
            ctx->job_rc, ctx->worker_started ? 1 : 0, ctx->status_msg);
    return ctx->state == target;
}

static void test_dexp_state_machine_and_fallback(void)
{
    dx_mock_reset();
    /* 真机反斜杠路径作为状态机回归输入；正斜杠路径由下方钩子过滤单独覆盖 */
    const char *p1 = "A:\\DCIM\\100MSDCF\\DSC00326.JPG";
    const char *p2 = "A:\\DCIM\\100MSDCF\\DSC00327.JPG";
    dx_make_src_jpeg(p1, 40u, 60u, 80u);
    dx_make_src_jpeg(p2, 150u, 30u, 90u);

    zvp_dexp_platform_ops_t ops = dx_mock_ops();
    zvp_dexp_ctx_t ctx;
    assert(zvp_dexp_init(&ctx, &ops) == 0);
    g_dx_detach_ctx = &ctx;
    zvp_dexp_config_t cfg;
    zvp_dexp_default_config(&cfg);
    assert(cfg.blend_mode == ZVP_DEXP_BLEND_SCREEN);
    assert(cfg.ghost_alpha == ZVP_DEXP_ALPHA_40);
    assert(cfg.quality == ZVP_DEXP_QUALITY_STANDARD);
    zvp_dexp_set_config(&ctx, &cfg);

    /* 钩子记录过滤：读模式与 .ARW 不记录 */
    zvp_dexp_note_jpg_write(p1, 1);
    char noted[256];
    assert(!zvp_dexp_take_noted_jpg(noted, sizeof(noted)));
    zvp_dexp_note_jpg_write("A:/DCIM/100MSDCF/DSC00326.ARW", 6);
    assert(!zvp_dexp_take_noted_jpg(noted, sizeof(noted)));
    zvp_dexp_note_jpg_write(p1, 6);
    assert(zvp_dexp_take_noted_jpg(noted, sizeof(noted)));
    assert(strcmp(noted, p1) == 0); /* 反斜杠路径命中 */
    assert(!zvp_dexp_take_noted_jpg(noted, sizeof(noted)));

    /* 正斜杠 / 大小写混合 / 不同盘符均能命中，非 DCIM 不命中 */
    zvp_dexp_note_jpg_write("B:/dcim/100MSDCF/DSC00303.JPG", 6);
    assert(zvp_dexp_take_noted_jpg(noted, sizeof(noted)));
    assert(strcmp(noted, "B:/dcim/100MSDCF/DSC00303.JPG") == 0);
    zvp_dexp_note_jpg_write("A:\\PRIVATE\\AVF_INFO\\DSC00304.JPG", 6);
    assert(!zvp_dexp_take_noted_jpg(noted, sizeof(noted)));

    /* 互斥：对焦包围 / 胶片包围 / 回放 / 录像 */
    g_dx_fb_running = true;
    assert(zvp_dexp_arm(&ctx, 0u) == -EBUSY && ctx.last_err == ZVP_DEXP_ERR_FB_RUNNING);
    g_dx_fb_running = false;
    g_dx_fbrk_active = true;
    assert(zvp_dexp_arm(&ctx, 0u) == -EBUSY && ctx.last_err == ZVP_DEXP_ERR_FBRK_ACTIVE);
    g_dx_fbrk_active = false;
    g_dx_playback = true;
    assert(zvp_dexp_arm(&ctx, 0u) == -EPERM && ctx.last_err == ZVP_DEXP_ERR_IN_PLAYBACK);
    g_dx_playback = false;
    g_dx_recording = true;
    assert(zvp_dexp_arm(&ctx, 0u) == -EPERM && ctx.last_err == ZVP_DEXP_ERR_RECORDING);
    g_dx_recording = false;

    /* 全链路：IDLE -> ARMED_1 -> DECODE_GHOST -> ARMED_2 -> BLENDING -> ARMED_1 */
    assert(zvp_dexp_arm(&ctx, 1000u) == 0);
    assert(ctx.state == ZVP_DEXP_ARMED_1 && zvp_dexp_is_active(&ctx));
    uint64_t now = 1000u;
    g_dx_seq = 1u;
    zvp_dexp_note_jpg_write(p1, 6);
    (void)zvp_dexp_tick(&ctx, now);
    assert(ctx.state == ZVP_DEXP_ARMED_1 && ctx.write_pending && ctx.path_seen);
    now += ZVP_DEXP_QUIET_MS - 1u;
    (void)zvp_dexp_tick(&ctx, now);
    assert(ctx.state == ZVP_DEXP_ARMED_1);
    now += 1u;
    assert(zvp_dexp_tick(&ctx, now));
    assert(ctx.state == ZVP_DEXP_DECODE_GHOST);
    assert(dx_wait_state(&ctx, ZVP_DEXP_ARMED_2, &now));
    assert(ctx.ghost_buf != NULL && ctx.ghost_ready && zvp_dexp_ghost_visible(&ctx));
    assert(ctx.ghost_alpha_byte == ZVP_DEXP_ALPHA_40_BYTE);
    assert(ctx.ghost_generation > 0u);
    assert(ctx.ghost_buf != NULL && g_dx_detach_calls == 0);
    assert(strcmp(ctx.first_path, p1) == 0);

    /* 第 2 张：同样等待 150ms 静默窗 */
    g_dx_seq = 2u;
    zvp_dexp_note_jpg_write(p2, 6);
    now += 10u;
    (void)zvp_dexp_tick(&ctx, now);
    now += ZVP_DEXP_QUIET_MS - 1u;
    (void)zvp_dexp_tick(&ctx, now);
    assert(ctx.state == ZVP_DEXP_ARMED_2 && zvp_dexp_ghost_visible(&ctx));
    now += 1u;
    assert(zvp_dexp_tick(&ctx, now));
    assert(ctx.state == ZVP_DEXP_BLENDING);
    assert(ctx.ghost_buf == NULL && !zvp_dexp_ghost_visible(&ctx)); /* 合成阶段即释放鬼影 */
    assert(g_dx_detach_calls >= 1); /* LVGL 图像源先解绑再 free */
    assert(dx_wait_state(&ctx, ZVP_DEXP_ARMED_1, &now));
    assert(ctx.last_err == ZVP_DEXP_ERR_NONE);
    assert(strcmp(ctx.last_output_name, "DE_0326_0327.JPG") == 0);
    assert(strstr(ctx.last_output_path, "A:/ZVP/DOUBLE/DE_0326_0327.JPG") != NULL);
    assert(strstr(g_dx_last_write_dir, "A:/ZVP/DOUBLE") != NULL);
    assert(ctx.last_blend_ms > 0u);
    assert(strstr(ctx.toast_msg, "DE_0326_0327.JPG") != NULL);
    assert(ctx.ghost_buf == NULL && !ctx.ghost_ready);
    assert(zvp_dexp_is_active(&ctx)); /* 保持武装态 */

    /* 输出 JPEG 落盘、EXIF 与像素混合校验 */
    dexp_test_file_t *outf = dx_mock_find("A:/ZVP/DOUBLE/DE_0326_0327.JPG");
    assert(outf != NULL && outf->len > 300u);
    assert(outf->data[0] == 0xFFu && outf->data[1] == 0xD8u);
    assert(outf->data[outf->len - 2u] == 0xFFu && outf->data[outf->len - 1u] == 0xD9u);
    zvp_dexp_jpeg_meta_t om;
    assert(zvp_dexp_parse_jpeg_meta(outf->data, outf->len, &om) == 0);
    assert(om.width == 64 && om.height == 48);
    assert(om.has_app1);
    zvp_dexp_exif_info_t oi;
    assert(zvp_dexp_exif_parse_info(outf->data + om.app1_offset, om.app1_len, &oi) == 0);
    assert(oi.image_width == 64u && oi.image_length == 48u);
    assert(oi.pixel_x_dimension == 64u && oi.pixel_y_dimension == 48u);
    assert(strcmp(oi.software, ZVP_DEXP_SOFTWARE_TAG) == 0);
    assert(oi.orientation == 1u);

    /* RGB565 紧凑鬼影尺寸校验 */
    assert(ctx.ghost_w > 0u && ctx.ghost_h > 0u);

    uint8_t *d1 = NULL, *d2 = NULL, *dout = NULL;
    int w1 = 0, h1 = 0, w2 = 0, h2 = 0, wo = 0, ho = 0;
    dexp_test_file_t *f1 = dx_mock_find(p1);
    dexp_test_file_t *f2 = dx_mock_find(p2);
    assert(zvp_dexp_decode_jpeg_rgb(f1->data, f1->len, 0, &d1, &w1, &h1) == 0);
    assert(zvp_dexp_decode_jpeg_rgb(f2->data, f2->len, 0, &d2, &w2, &h2) == 0);
    assert(zvp_dexp_decode_jpeg_rgb(outf->data, outf->len, 0, &dout, &wo, &ho) == 0);
    assert(wo == w1 && ho == h1 && w2 == w1 && h2 == h1);
    zvp_dexp_blend_inplace(d1, w1, h1, d2, w2, h2, ZVP_DEXP_BLEND_SCREEN);
    int max_err = 0;
    for (int i = 0; i < w1 * h1 * 3; ++i) {
        int diff = (int)dout[i] - (int)d1[i];
        if (diff < 0) diff = -diff;
        if (diff > max_err) max_err = diff;
    }
    assert(max_err <= 30);
    free(d1); free(d2); free(dout);

    /* 连续第 2 组：保持武装态直接再拍，重名自动追加 _1 */
    now += 100u;
    g_dx_seq = 3u;
    zvp_dexp_note_jpg_write(p1, 6);
    (void)zvp_dexp_tick(&ctx, now);
    now += ZVP_DEXP_QUIET_MS;
    assert(zvp_dexp_tick(&ctx, now));
    assert(ctx.state == ZVP_DEXP_DECODE_GHOST);
    assert(dx_wait_state(&ctx, ZVP_DEXP_ARMED_2, &now));
    g_dx_seq = 4u;
    zvp_dexp_note_jpg_write(p2, 6);
    now += 5u;
    (void)zvp_dexp_tick(&ctx, now);
    now += ZVP_DEXP_QUIET_MS;
    assert(zvp_dexp_tick(&ctx, now));
    assert(ctx.state == ZVP_DEXP_BLENDING);
    assert(dx_wait_state(&ctx, ZVP_DEXP_ARMED_1, &now));
    assert(strcmp(ctx.last_output_name, "DE_0326_0327_1.JPG") == 0);
    assert(dx_mock_find("A:/ZVP/DOUBLE/DE_0326_0327_1.JPG") != NULL);

    /* 重拍第 1 张：丢弃鬼影回 ARMED_1 */
    now += 50u;
    g_dx_seq = 5u;
    zvp_dexp_note_jpg_write(p1, 6);
    (void)zvp_dexp_tick(&ctx, now);
    now += ZVP_DEXP_QUIET_MS;
    assert(zvp_dexp_tick(&ctx, now));
    assert(ctx.state == ZVP_DEXP_DECODE_GHOST);
    assert(dx_wait_state(&ctx, ZVP_DEXP_ARMED_2, &now));
    assert(zvp_dexp_ghost_visible(&ctx));
    {
        int before = g_dx_detach_calls;
        assert(zvp_dexp_rewind_first(&ctx, now) == 0);
        assert(g_dx_detach_calls == before + 1);
    }
    assert(ctx.state == ZVP_DEXP_ARMED_1);
    assert(ctx.ghost_buf == NULL && !ctx.ghost_ready);
    assert(ctx.first_path[0] == '\0');

    /* 第 2 张 RAW/无 JPG 超时：保持 ARMED_2 与鬼影 */
    now += 20u;
    g_dx_seq = 6u;
    zvp_dexp_note_jpg_write(p1, 6);
    (void)zvp_dexp_tick(&ctx, now);
    now += ZVP_DEXP_QUIET_MS;
    assert(zvp_dexp_tick(&ctx, now));
    assert(dx_wait_state(&ctx, ZVP_DEXP_ARMED_2, &now));
    g_dx_seq = 7u;
    now += 10u;
    (void)zvp_dexp_tick(&ctx, now);
    now += ZVP_DEXP_CAPTURE_TIMEOUT_MS;
    (void)zvp_dexp_tick(&ctx, now);
    assert(ctx.state == ZVP_DEXP_ARMED_2);
    assert(ctx.last_err == ZVP_DEXP_ERR_NO_JPG_SECOND);
    assert(zvp_dexp_ghost_visible(&ctx));
    assert(strstr(ctx.toast_msg, "第 2 张") != NULL);

    /* 进入回放：tick 自动清理并释放鬼影 */
    g_dx_playback = true;
    {
        int before = g_dx_detach_calls;
        (void)zvp_dexp_tick(&ctx, now + 1u);
        assert(g_dx_detach_calls == before + 1);
    }
    assert(ctx.state == ZVP_DEXP_IDLE);
    assert(ctx.ghost_buf == NULL && !ctx.ghost_ready);
    assert(ctx.last_err == ZVP_DEXP_ERR_PLAYBACK_ENTER);
    g_dx_playback = false;

    /* 第 1 张无 JPG 超时：保持 ARMED_1 安全 */
    assert(zvp_dexp_arm(&ctx, now + 100u) == 0);
    g_dx_seq = 8u;
    now += 200u;
    (void)zvp_dexp_tick(&ctx, now);
    now += ZVP_DEXP_CAPTURE_TIMEOUT_MS;
    (void)zvp_dexp_tick(&ctx, now);
    assert(ctx.state == ZVP_DEXP_ARMED_1);
    assert(ctx.last_err == ZVP_DEXP_ERR_NO_JPG);
    assert(strstr(ctx.toast_msg, "RAW") != NULL);

    /* 高清档分配失败：无缝回退标准档并成功落盘 */
    zvp_dexp_cancel(&ctx, ZVP_DEXP_ERR_CANCELED);
    cfg.quality = ZVP_DEXP_QUALITY_HD;
    zvp_dexp_set_config(&ctx, &cfg);
    assert(zvp_dexp_arm(&ctx, now + 100u) == 0);
    now += 200u;
    g_dx_seq = 9u;
    zvp_dexp_note_jpg_write(p1, 6);
    (void)zvp_dexp_tick(&ctx, now);
    now += ZVP_DEXP_QUIET_MS;
    assert(zvp_dexp_tick(&ctx, now));
    assert(ctx.state == ZVP_DEXP_DECODE_GHOST);
    assert(dx_wait_state(&ctx, ZVP_DEXP_ARMED_2, &now));
    g_dx_seq = 10u;
    g_dx_fail_alloc_size = (size_t)(64 / 2) * (size_t)(48 / 2) * 3u; /* 高清 1/2 解码缓冲 2304B 分配失败 */
    zvp_dexp_note_jpg_write(p2, 6);
    now += 5u;
    (void)zvp_dexp_tick(&ctx, now);
    now += ZVP_DEXP_QUIET_MS;
    assert(zvp_dexp_tick(&ctx, now));
    assert(ctx.state == ZVP_DEXP_BLENDING);
    assert(dx_wait_state(&ctx, ZVP_DEXP_ARMED_1, &now));
    assert(ctx.last_err == ZVP_DEXP_ERR_NONE);
    assert(ctx.job_used_fallback);
    assert(strcmp(ctx.last_output_name, "DE_0326_0327_2.JPG") == 0);

    /* Issue #114: FAT32 严格 8.3 校验 + 原片在 B: 盘时优先写 B:/ZVP/DOUBLE 8.3 短名 */
    {
        const char *bp1 = "B:\\DCIM\\10461218\\DSC00468.JPG";
        const char *bp2 = "B:\\DCIM\\10461218\\DSC00469.JPG";
        dx_make_src_jpeg(bp1, 50u, 70u, 90u);
        dx_make_src_jpeg(bp2, 120u, 40u, 60u);
        g_dx_fat32_strict = true;
        zvp_dexp_config_t std_cfg;
        zvp_dexp_default_config(&std_cfg);
        zvp_dexp_set_config(&ctx, &std_cfg);

        /* 第 1 组：DE_0468_0469.JPG 返回 0x80000041 -> 同盘符回退 DE046869.JPG */
        g_dx_seq = 20u;
        zvp_dexp_note_jpg_write(bp1, 6);
        now += 10u;
        (void)zvp_dexp_tick(&ctx, now);
        now += ZVP_DEXP_QUIET_MS;
        assert(zvp_dexp_tick(&ctx, now));
        assert(dx_wait_state(&ctx, ZVP_DEXP_ARMED_2, &now));

        g_dx_seq = 21u;
        zvp_dexp_note_jpg_write(bp2, 6);
        now += 10u;
        (void)zvp_dexp_tick(&ctx, now);
        now += ZVP_DEXP_QUIET_MS;
        assert(zvp_dexp_tick(&ctx, now));
        assert(dx_wait_state(&ctx, ZVP_DEXP_ARMED_1, &now));
        assert(ctx.last_err == ZVP_DEXP_ERR_NONE);
        assert(strcmp(ctx.last_output_name, "DE046869.JPG") == 0);
        assert(strcmp(ctx.last_output_path, "B:/ZVP/DOUBLE/DE046869.JPG") == 0);
        assert(dx_mock_find("B:/ZVP/DOUBLE/DE046869.JPG") != NULL);

        /* 第 2 组同编号冲突：自动递增为 8.3 短名 D0468_01.JPG */
        g_dx_seq = 22u;
        zvp_dexp_note_jpg_write(bp1, 6);
        now += 10u;
        (void)zvp_dexp_tick(&ctx, now);
        now += ZVP_DEXP_QUIET_MS;
        assert(zvp_dexp_tick(&ctx, now));
        assert(dx_wait_state(&ctx, ZVP_DEXP_ARMED_2, &now));

        g_dx_seq = 23u;
        zvp_dexp_note_jpg_write(bp2, 6);
        now += 10u;
        (void)zvp_dexp_tick(&ctx, now);
        now += ZVP_DEXP_QUIET_MS;
        assert(zvp_dexp_tick(&ctx, now));
        assert(dx_wait_state(&ctx, ZVP_DEXP_ARMED_1, &now));
        assert(ctx.last_err == ZVP_DEXP_ERR_NONE);
        assert(strcmp(ctx.last_output_name, "D0468_01.JPG") == 0);
        assert(strcmp(ctx.last_output_path, "B:/ZVP/DOUBLE/D0468_01.JPG") == 0);
        assert(dx_mock_find("B:/ZVP/DOUBLE/D0468_01.JPG") != NULL);
        g_dx_fat32_strict = false;
    }

    /* 关机/退出清理：停止后台线程并释放缓冲 */
    g_dx_seq = 11u;
    zvp_dexp_note_jpg_write(p1, 6);
    now += 10u;
    (void)zvp_dexp_tick(&ctx, now);
    now += ZVP_DEXP_QUIET_MS;
    assert(zvp_dexp_tick(&ctx, now));
    assert(ctx.state == ZVP_DEXP_DECODE_GHOST);
    zvp_dexp_on_power_quiesce(&ctx);
    assert(ctx.state == ZVP_DEXP_IDLE);
    assert(ctx.ghost_buf == NULL && !ctx.worker_started);

    zvp_dexp_shutdown(&ctx);
    assert(!ctx.initialized);
    dx_mock_reset();
}

static void test_dexp_uyvy_blend_and_preview(void)
{
    /* 1) 4 核同尺寸 RGB 混合与单通道逐字节一致（>= 262144 px 触发 4 核路径） */
    const int w = 640, h = 480;
    const size_t n = (size_t)w * (size_t)h * 3u;
    uint8_t *a = (uint8_t *)malloc(n);
    uint8_t *b = (uint8_t *)malloc(n);
    assert(a && b);
    for (size_t i = 0u; i < n; ++i) {
        a[i] = (uint8_t)((i * 37u + 13u) & 0xFFu);
        b[i] = (uint8_t)((i * 73u + 91u) & 0xFFu);
    }
    zvp_dexp_blend_inplace(a, w, h, b, w, h, ZVP_DEXP_BLEND_SCREEN);
    for (size_t i = 0u; i < n; i += 251u) {
        uint8_t oa = (uint8_t)((i * 37u + 13u) & 0xFFu);
        uint8_t ob = (uint8_t)((i * 73u + 91u) & 0xFFu);
        assert(a[i] == zvp_dexp_blend_channel(oa, ob, ZVP_DEXP_BLEND_SCREEN));
    }
    free(a);
    free(b);

    /* 2) UYVY 域双图混合（5 种模式精度校验） */
    const int uw = 320, uh = 160;
    const size_t un = (size_t)uw * (size_t)uh * 2u;
    uint8_t *ua = (uint8_t *)malloc(un);
    uint8_t *ub = (uint8_t *)malloc(un);
    uint8_t *ra = (uint8_t *)malloc((size_t)uw * (size_t)uh * 3u);
    uint8_t *rb = (uint8_t *)malloc((size_t)uw * (size_t)uh * 3u);
    uint8_t *ro = (uint8_t *)malloc((size_t)uw * (size_t)uh * 3u);
    assert(ua && ub && ra && rb && ro);
    for (size_t i = 0u; i < un; i += 4u) {
        ua[i + 0] = 128u; ua[i + 1] = 80u;  ua[i + 2] = 128u; ua[i + 3] = 120u;
        ub[i + 0] = 128u; ub[i + 1] = 160u; ub[i + 2] = 128u; ub[i + 3] = 200u;
    }
    zvp_dexp_uyvy_to_rgb_full(ua, uw, uh, ra);
    zvp_dexp_uyvy_to_rgb_full(ub, uw, uh, rb);
    for (int m = 0; m < (int)ZVP_DEXP_BLEND_COUNT; ++m) {
        uint8_t *tmp = (uint8_t *)malloc(un);
        assert(tmp);
        memcpy(tmp, ua, un);
        zvp_dexp_blend_uyvy_inplace(tmp, ub, uw, uh, (zvp_dexp_blend_t)m);
        zvp_dexp_uyvy_to_rgb_full(tmp, uw, uh, ro);
        uint8_t er = zvp_dexp_blend_channel(ra[0], rb[0], (zvp_dexp_blend_t)m);
        int diff = (int)ro[0] - (int)er;
        if (diff < 0) diff = -diff;
        assert(diff <= 2);
        free(tmp);
    }
    free(ua); free(ub); free(ra); free(rb); free(ro);

    /* 3) 机内预览台 RGB565 4 种视图模式（含分屏中线 0xFFFF） */
    uint8_t pa[8 * 4 * 3], pb[8 * 4 * 3];
    uint16_t p565[8 * 4];
    for (int i = 0; i < 8 * 4; ++i) {
        pa[i * 3 + 0] = 248u; pa[i * 3 + 1] = 0u;   pa[i * 3 + 2] = 0u;   /* 纯红 */
        pb[i * 3 + 0] = 0u;   pb[i * 3 + 1] = 0u;   pb[i * 3 + 2] = 248u; /* 纯蓝 */
    }
    zvp_dexp_preview_render_rgb565(pa, 8, 4, pb, 8, 4, ZVP_DEXP_BLEND_LIGHTEN, 1, p565);
    assert(p565[0] == 0xF800u); /* 图 A = 红 */
    zvp_dexp_preview_render_rgb565(pa, 8, 4, pb, 8, 4, ZVP_DEXP_BLEND_LIGHTEN, 2, p565);
    assert(p565[0] == 0x001Fu); /* 图 B = 蓝 */
    zvp_dexp_preview_render_rgb565(pa, 8, 4, pb, 8, 4, ZVP_DEXP_BLEND_LIGHTEN, 0, p565);
    assert(p565[0] == (0xF800u | 0x001Fu)); /* 红+蓝 Lighten = 品红 */
    zvp_dexp_preview_render_rgb565(pa, 8, 4, pb, 8, 4, ZVP_DEXP_BLEND_LIGHTEN, 3, p565);
    assert(p565[0] == 0xF800u && p565[4] == 0xFFFFu && p565[5] == (0xF800u | 0x001Fu));

    /* 4) IDLE 态手动预览合成（不改动武装状态） */
    dx_mock_reset();
    const char *p1 = "A:/DCIM/100MSDCF/DSC00901.JPG";
    const char *p2 = "A:/DCIM/100MSDCF/DSC00902.JPG";
    dx_make_src_jpeg(p1, 200u, 80u, 40u);
    dx_make_src_jpeg(p2, 40u, 120u, 220u);

    zvp_dexp_platform_ops_t ops = dx_mock_ops();

    zvp_dexp_ctx_t ctx;
    assert(zvp_dexp_init(&ctx, &ops) == 0);
    assert(ctx.state == ZVP_DEXP_IDLE);
    assert(zvp_dexp_start_preview_blend(&ctx, p1, p2, 1000u) == 0);
    assert(ctx.manual_blending && ctx.state == ZVP_DEXP_IDLE);
    uint64_t now = 1000u;
    for (int i = 0; i < 400 && ctx.manual_blending; ++i) {
        now += 10u;
        (void)zvp_dexp_tick(&ctx, now);
        usleep(5000);
    }
    assert(!ctx.manual_blending && ctx.manual_done_flag);
    assert(ctx.state == ZVP_DEXP_IDLE);
    assert(ctx.last_err == ZVP_DEXP_ERR_NONE);
    assert(strcmp(ctx.last_output_name, "DE_0901_0902.JPG") == 0);

    zvp_dexp_shutdown(&ctx);
    dx_mock_reset();

    /* 5) Issue #197 回归：竖拍第 1 张 (EXIF Orientation=8) 鬼影必须保持传感器方向与 Live View 对齐 */
    {
        const int sw = 64, sh = 48;
        uint8_t *rgb = (uint8_t *)malloc((size_t)sw * (size_t)sh * 3u);
        assert(rgb != NULL);
        memset(rgb, 128, (size_t)sw * (size_t)sh * 3u);
        uint8_t *exif = NULL;
        size_t exif_len = 0u;
        assert(zvp_dexp_exif_build_app1(NULL, 0u, (uint32_t)sw, (uint32_t)sh,
                                        "SRC", &exif, &exif_len) == 0);
        dexp_test_patch_exif_orientation(exif, exif_len, 8u);
        uint8_t *jpg = NULL;
        size_t jpg_len = 0u;
        assert(zvp_dexp_encode_jpeg(rgb, sw, sh, 90, 420, exif, exif_len, &jpg, &jpg_len) == 0);
        const char *vp1 = "A:/DCIM/100MSDCF/DSC00910.JPG";
        assert(dx_mock_put(vp1, jpg, jpg_len) == 0);
        free(jpg); free(exif); free(rgb);

        zvp_dexp_platform_ops_t vops = dx_mock_ops();
        zvp_dexp_ctx_t vctx;
        assert(zvp_dexp_init(&vctx, &vops) == 0);
        g_dx_detach_ctx = &vctx;
        g_dx_seq = 0u;
        assert(zvp_dexp_arm(&vctx, 2000u) == 0);
        g_dx_seq = 1u;
        zvp_dexp_note_jpg_write(vp1, 6);
        uint64_t tnow = 2000u;
        (void)zvp_dexp_tick(&vctx, tnow);
        tnow += ZVP_DEXP_QUIET_MS;
        assert(zvp_dexp_tick(&vctx, tnow));
        assert(dx_wait_state(&vctx, ZVP_DEXP_ARMED_2, &tnow));
        assert(vctx.ghost_orientation == 8u);
        assert(vctx.ghost_w == ZVP_DEXP_GHOST_W && vctx.ghost_h == ZVP_DEXP_GHOST_H);
        assert(vctx.ghost_x == 0 && vctx.ghost_y == 0);
        zvp_dexp_shutdown(&vctx);
        dx_mock_reset();
    }

    /* 6) 回归：LVGL tjpgd scale=1/2 横纹花屏修复（精确 Box 降采样，零锯齿错位） */
    {
        const int sw = 64, sh = 48;
        uint8_t *rgb = (uint8_t *)malloc((size_t)sw * (size_t)sh * 3u);
        assert(rgb != NULL);
        for (int y = 0; y < sh; ++y) {
            for (int x = 0; x < sw; ++x) {
                uint8_t *p = rgb + ((size_t)y * (size_t)sw + (size_t)x) * 3u;
                p[0] = (x < sw / 2) ? 240u : 20u;
                p[1] = (y < sh / 2) ? 200u : 30u;
                p[2] = (uint8_t)((x + y) * 2);
            }
        }
        uint8_t *jpg = NULL;
        size_t jpg_len = 0u;
        assert(zvp_dexp_encode_jpeg(rgb, sw, sh, 92, 420, NULL, 0u, &jpg, &jpg_len) == 0);
        for (int sc = 1; sc <= 2; ++sc) {
            uint8_t *dec = NULL;
            int dw = 0, dh = 0;
            assert(zvp_dexp_decode_jpeg_rgb(jpg, jpg_len, sc, &dec, &dw, &dh) == 0);
            assert(dw == (sw >> sc) && dh == (sh >> sc));
            /* 左上象限必须为亮黄 (R>200, G>160)，右下象限必须为暗 (R<60, G<70) */
            const uint8_t *tl = dec + (1 * dw + 1) * 3;
            const uint8_t *br = dec + ((dh - 2) * dw + (dw - 2)) * 3;
            assert(tl[0] > 200u && tl[1] > 160u);
            assert(br[0] < 60u && br[1] < 70u);
            free(dec);
        }
        free(jpg);
        free(rgb);
    }

    /* 7) UYVY 1920x1080 -> 640x360 3x3 Box 精确降采样校验 */
    {
        uint8_t *uyvy = (uint8_t *)malloc(1920u * 1080u * 2u);
        uint8_t *rgb640 = (uint8_t *)malloc(640u * 360u * 3u);
        assert(uyvy && rgb640);
        for (size_t i = 0u; i < 1920u * 1080u * 2u; i += 4u) {
            uyvy[i + 0] = 128u; uyvy[i + 1] = 180u; uyvy[i + 2] = 128u; uyvy[i + 3] = 180u;
        }
        zvp_dexp_uyvy_1080_to_640x360(uyvy, rgb640);
        assert(rgb640[0] == 180u && rgb640[1] == 180u && rgb640[2] == 180u);
        size_t last = (640u * 360u - 1u) * 3u;
        assert(rgb640[last] == 180u && rgb640[last + 1] == 180u && rgb640[last + 2] == 180u);
        free(uyvy);
        free(rgb640);
    }

    /* 8) 自定义鬼影透明度百分比映射与边界夹紧 */
    {
        zvp_dexp_config_t c;
        zvp_dexp_default_config(&c);
        assert(c.ghost_alpha_pct == 40u && c.ghost_alpha == ZVP_DEXP_ALPHA_40);
        assert(zvp_dexp_alpha_pct_byte(0u) == 0u);
        assert(zvp_dexp_alpha_pct_byte(40u) == ZVP_DEXP_ALPHA_40_BYTE);
        assert(zvp_dexp_alpha_pct_byte(100u) == 255u);
        c.ghost_alpha_pct = 73u;
        zvp_dexp_sanitize_config(&c);
        assert(c.ghost_alpha_pct == 73u && c.ghost_alpha == ZVP_DEXP_ALPHA_60);
        c.ghost_alpha_pct = 150u;
        zvp_dexp_sanitize_config(&c);
        assert(c.ghost_alpha_pct == 60u); /* 回退枚举 ZVP_DEXP_ALPHA_60 -> 60% */
    }
}
#endif /* ZVP_FEAT_DOUBLE_EXP */

#if ZVP_FEAT_POSE_GUIDE
static bool g_pose_dexp_active_mock = false;
static bool g_pose_movie_rec_mock = false;
static int  g_pose_detach_calls = 0;
static const zvp_pose_ctx_t *g_pose_watch_ctx = NULL;
static int  g_pose_alloc_cnt = 0;
static int  g_pose_free_cnt = 0;
static int  g_pose_read_range_calls = 0;

static void pose_test_before_free(void)
{
    g_pose_detach_calls++;
    /* 验证在释放 argb_buf 之前已回调解绑 LVGL 图像源 */
    if (g_pose_watch_ctx) {
        assert(g_pose_watch_ctx->argb_buf != NULL);
    }
}

static void *pose_test_alloc(size_t sz)
{
    g_pose_alloc_cnt++;
    return malloc(sz);
}

static void pose_test_free(void *p)
{
    if (p) g_pose_free_cnt++;
    free(p);
}

static bool pose_test_is_dexp_active(void) { return g_pose_dexp_active_mock; }
static bool pose_test_is_movie_rec(void)   { return g_pose_movie_rec_mock; }

static const uint8_t *g_pose_mock_bundle = NULL;
static size_t g_pose_mock_bundle_len = 0u;
static const uint8_t *g_pose_mock_jpg = NULL;
static size_t g_pose_mock_jpg_len = 0u;
static const uint8_t *g_pose_mock_png = NULL;
static size_t g_pose_mock_png_len = 0u;

static int pose_test_scan_sd(zvp_pose_sd_item_t *out_items, uint32_t max_items, uint32_t *out_count)
{
    uint32_t n = 0u;
    if (g_pose_mock_bundle && n < max_items) {
        memset(&out_items[n], 0, sizeof(out_items[n]));
        snprintf(out_items[n].name, sizeof(out_items[n].name), "custom.zppose");
        snprintf(out_items[n].path, sizeof(out_items[n].path), "A:/ZVP/POSES/custom.zppose");
        out_items[n].img_fmt = (uint8_t)ZVP_POSE_FMT_RLE;
        n++;
    }
    if (g_pose_mock_png && n < max_items) {
        memset(&out_items[n], 0, sizeof(out_items[n]));
        snprintf(out_items[n].name, sizeof(out_items[n].name), "full_single_P002.png");
        snprintf(out_items[n].path, sizeof(out_items[n].path), "A:/ZVP/POSES/full_single_P002.png");
        out_items[n].img_fmt = (uint8_t)ZVP_POSE_FMT_PNG;
        n++;
    }
    if (g_pose_mock_jpg && n < max_items) {
        memset(&out_items[n], 0, sizeof(out_items[n]));
        snprintf(out_items[n].name, sizeof(out_items[n].name), "sketch.jpg");
        snprintf(out_items[n].path, sizeof(out_items[n].path), "A:/ZVP/POSES/sketch.jpg");
        out_items[n].img_fmt = (uint8_t)ZVP_POSE_FMT_JPG;
        n++;
    }
    if (out_count) *out_count = n;
    return 0;
}

static int pose_test_read_range(const char *path, size_t offset, void *buf, size_t len, size_t *out_len)
{
    g_pose_read_range_calls++;
    if (out_len) *out_len = 0u;
    const uint8_t *src = NULL;
    size_t slen = 0u;
    if (path && strstr(path, "custom.zppose")) {
        src = g_pose_mock_bundle;
        slen = g_pose_mock_bundle_len;
    } else if (path && strstr(path, "full_single_P002.png")) {
        src = g_pose_mock_png;
        slen = g_pose_mock_png_len;
    } else if (path && strstr(path, "sketch.jpg")) {
        src = g_pose_mock_jpg;
        slen = g_pose_mock_jpg_len;
    }
    if (!src || offset >= slen) return -ENOENT;
    size_t take = slen - offset;
    if (take > len) take = len;
    memcpy(buf, src + offset, take);
    if (out_len) *out_len = take;
    return 0;
}

static void pose_mask_set_px(uint8_t *mask, int x, int y, uint8_t val)
{
    uint32_t idx = (uint32_t)y * ZVP_POSE_W + (uint32_t)x;
    mask[idx >> 2] &= (uint8_t)~(0x03u << ((idx & 3u) * 2u));
    mask[idx >> 2] |= (uint8_t)((val & 0x03u) << ((idx & 3u) * 2u));
}

static uint8_t pose_mask_get_px_test(const uint8_t *mask, int x, int y)
{
    uint32_t idx = (uint32_t)y * ZVP_POSE_W + (uint32_t)x;
    return (uint8_t)((mask[idx >> 2] >> ((idx & 3u) * 2u)) & 0x03u);
}

static void pose_put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void pose_put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void pose_put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24) & 0xFFu);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

/* 在内存中拼装一份合法的 2 条目 ZPPOS01 姿势包供测试（不依赖内置简笔画头文件） */
static uint8_t *pose_build_test_bundle(size_t *out_len)
{
    uint8_t *m0 = (uint8_t *)calloc(1u, ZVP_POSE_MASK_BYTES);
    uint8_t *m1 = (uint8_t *)calloc(1u, ZVP_POSE_MASK_BYTES);
    uint8_t *r0 = (uint8_t *)malloc(ZVP_POSE_MASK_BYTES + 1024u);
    uint8_t *r1 = (uint8_t *)malloc(ZVP_POSE_MASK_BYTES + 1024u);
    assert(m0 && m1 && r0 && r1);

    for (int y = 80; y < 400; ++y) {
        pose_mask_set_px(m0, 320, y, 2u);
        pose_mask_set_px(m0, 319, y, 1u);
        pose_mask_set_px(m0, 321, y, 1u);
        if (y >= 160 && y < 320) pose_mask_set_px(m0, 360, y, 3u);
    }
    for (int x = 120; x < 520; ++x) {
        pose_mask_set_px(m1, x, 240, 2u);
        pose_mask_set_px(m1, x, 239, 1u);
        pose_mask_set_px(m1, x, 241, 1u);
    }

    size_t l0 = 0u, l1 = 0u;
    assert(zvp_pose_rle_encode(m0, r0, ZVP_POSE_MASK_BYTES + 1024u, &l0) == 0);
    assert(zvp_pose_rle_encode(m1, r1, ZVP_POSE_MASK_BYTES + 1024u, &l1) == 0);

    size_t tbl_end = sizeof(zvp_pose_bundle_header_t) + 2u * sizeof(zvp_pose_bundle_entry_t);
    size_t total = tbl_end + l0 + l1;
    uint8_t *buf = (uint8_t *)calloc(1u, total);
    assert(buf);

    memcpy(buf, ZVP_POSE_MAGIC, 8u);
    pose_put_le32(buf + 8u, ZVP_POSE_VERSION);
    pose_put_le16(buf + 12u, 2u);
    pose_put_le16(buf + 14u, (uint16_t)ZVP_POSE_W);
    pose_put_le16(buf + 16u, (uint16_t)ZVP_POSE_H);
    pose_put_le32(buf + 28u, zvp_pose_crc32(buf, 28u));

    uint8_t *e0 = buf + sizeof(zvp_pose_bundle_header_t);
    snprintf((char *)e0, 32u, "full_stand");
    e0[32] = (uint8_t)ZVP_POSE_CAT_FULL;
    e0[33] = 0u;
    pose_put_le32(e0 + 36u, (uint32_t)tbl_end);
    pose_put_le32(e0 + 40u, (uint32_t)l0);
    pose_put_le32(e0 + 44u, zvp_pose_crc32(r0, l0));

    uint8_t *e1 = e0 + sizeof(zvp_pose_bundle_entry_t);
    snprintf((char *)e1, 32u, "half_portrait");
    e1[32] = (uint8_t)ZVP_POSE_CAT_HALF;
    e1[33] = (uint8_t)ZVP_POSE_FLAG_PORTRAIT_SRC;
    pose_put_le32(e1 + 36u, (uint32_t)(tbl_end + l0));
    pose_put_le32(e1 + 40u, (uint32_t)l1);
    pose_put_le32(e1 + 44u, zvp_pose_crc32(r1, l1));

    memcpy(buf + tbl_end, r0, l0);
    memcpy(buf + tbl_end + l0, r1, l1);

    free(m0); free(m1); free(r0); free(r1);
    if (out_len) *out_len = total;
    return buf;
}

/* 构造真实合法的无压缩 PNG（RGBA8），验证 LodePNG 解码与双层黑/灰线稿提取 */
static uint8_t *pose_build_test_png_rgba(const uint8_t *rgba, uint32_t w, uint32_t h, size_t *out_len)
{
    size_t row_raw = 1u + (size_t)w * 4u;
    size_t raw_len = row_raw * (size_t)h;
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    assert(raw);
    for (uint32_t y = 0u; y < h; ++y) {
        raw[y * row_raw] = 0u; /* filter type 0 */
        memcpy(raw + y * row_raw + 1u, rgba + (size_t)y * (size_t)w * 4u, (size_t)w * 4u);
    }

    /* Adler-32 */
    uint32_t s1 = 1u, s2 = 0u;
    for (size_t i = 0u; i < raw_len; ++i) {
        s1 = (s1 + raw[i]) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    uint32_t adler = (s2 << 16) | s1;

    /* Zlib stored blocks (<= 65535B per block) */
    size_t n_blk = (raw_len + 65534u) / 65535u;
    size_t zlen = 2u + raw_len + n_blk * 5u + 4u;
    uint8_t *zbuf = (uint8_t *)malloc(zlen);
    assert(zbuf);
    size_t zp = 0u;
    zbuf[zp++] = 0x78u;
    zbuf[zp++] = 0x01u;
    size_t rem = raw_len, off = 0u;
    while (rem > 0u) {
        size_t chunk = (rem > 65535u) ? 65535u : rem;
        zbuf[zp++] = (rem <= 65535u) ? 0x01u : 0x00u;
        pose_put_le16(zbuf + zp, (uint16_t)chunk); zp += 2u;
        pose_put_le16(zbuf + zp, (uint16_t)(~chunk & 0xFFFFu)); zp += 2u;
        memcpy(zbuf + zp, raw + off, chunk);
        zp += chunk;
        off += chunk;
        rem -= chunk;
    }
    pose_put_be32(zbuf + zp, adler); zp += 4u;
    assert(zp == zlen);
    free(raw);

    size_t png_len = 8u + (12u + 13u) + (12u + zlen) + 12u;
    uint8_t *png = (uint8_t *)malloc(png_len);
    assert(png);
    static const uint8_t sig[8] = { 0x89u, 0x50u, 0x4Eu, 0x47u, 0x0Du, 0x0Au, 0x1Au, 0x0Au };
    size_t pp = 0u;
    memcpy(png + pp, sig, 8u); pp += 8u;

    /* IHDR */
    pose_put_be32(png + pp, 13u); pp += 4u;
    memcpy(png + pp, "IHDR", 4u);
    pose_put_be32(png + pp + 4u, w);
    pose_put_be32(png + pp + 8u, h);
    png[pp + 12u] = 8u; /* 8-bit */
    png[pp + 13u] = 6u; /* RGBA */
    png[pp + 14u] = 0u;
    png[pp + 15u] = 0u;
    png[pp + 16u] = 0u;
    pose_put_be32(png + pp + 17u, zvp_pose_crc32(png + pp, 17u));
    pp += 21u;

    /* IDAT */
    pose_put_be32(png + pp, (uint32_t)zlen); pp += 4u;
    memcpy(png + pp, "IDAT", 4u);
    memcpy(png + pp + 4u, zbuf, zlen);
    pose_put_be32(png + pp + 4u + zlen, zvp_pose_crc32(png + pp, 4u + zlen));
    pp += 8u + zlen;
    free(zbuf);

    /* IEND */
    pose_put_be32(png + pp, 0u); pp += 4u;
    memcpy(png + pp, "IEND", 4u);
    pose_put_be32(png + pp + 4u, zvp_pose_crc32(png + pp, 4u));
    pp += 8u;
    assert(pp == png_len);
    if (out_len) *out_len = png_len;
    return png;
}

static void test_pose_rle_roundtrip_and_crc(void)
{
    size_t blen = 0u;
    uint8_t *bundle = pose_build_test_bundle(&blen);
    uint32_t cnt = 0u;
    assert(zvp_pose_parse_bundle_header(bundle, blen, &cnt) == 0);
    assert(cnt == 2u);

    uint8_t *mask = (uint8_t *)malloc(ZVP_POSE_MASK_BYTES);
    uint8_t *mask2 = (uint8_t *)malloc(ZVP_POSE_MASK_BYTES);
    uint8_t *rle = (uint8_t *)malloc(ZVP_POSE_MASK_BYTES + 4096u);
    assert(mask && mask2 && rle);

    for (uint32_t i = 0u; i < cnt; ++i) {
        const uint8_t *ep = bundle + sizeof(zvp_pose_bundle_header_t) +
                            i * sizeof(zvp_pose_bundle_entry_t);
        uint32_t d_off = (uint32_t)ep[36] | ((uint32_t)ep[37] << 8) |
                         ((uint32_t)ep[38] << 16) | ((uint32_t)ep[39] << 24);
        uint32_t d_len = (uint32_t)ep[40] | ((uint32_t)ep[41] << 8) |
                         ((uint32_t)ep[42] << 16) | ((uint32_t)ep[43] << 24);
        uint32_t d_crc = (uint32_t)ep[44] | ((uint32_t)ep[45] << 8) |
                         ((uint32_t)ep[46] << 16) | ((uint32_t)ep[47] << 24);
        assert(d_off + d_len <= blen);
        assert(zvp_pose_crc32(bundle + d_off, d_len) == d_crc);
        assert(zvp_pose_rle_decode(bundle + d_off, d_len, mask, ZVP_POSE_MASK_BYTES) == 0);
    }

    /* 构造复杂混合模式（超长零、短零、非零重复、混合字面量）测 RLE 往返 */
    memset(mask, 0, ZVP_POSE_MASK_BYTES);
    memset(mask + 17000u, 0xAAu, 80u); /* val=2 重复 */
    for (int x = 0; x < 150; ++x) {
        pose_mask_set_px(mask, x, 100, (uint8_t)(x % 4));
        pose_mask_set_px(mask, 639 - x, 479, (uint8_t)((x + 1) % 4));
    }
    size_t rle_len = 0u;
    assert(zvp_pose_rle_encode(mask, rle, ZVP_POSE_MASK_BYTES + 4096u, &rle_len) == 0);
    assert(rle_len > 0u && rle_len < 1024u);
    assert(zvp_pose_rle_decode(rle, rle_len, mask2, ZVP_POSE_MASK_BYTES) == 0);
    assert(memcmp(mask, mask2, ZVP_POSE_MASK_BYTES) == 0);

    /* CRC 篡改与非法版本号拒绝 */
    uint8_t bad_hdr[64];
    memcpy(bad_hdr, bundle, sizeof(bad_hdr));
    bad_hdr[28] ^= 0x01u;
    assert(zvp_pose_parse_bundle_header(bad_hdr, sizeof(bad_hdr), &cnt) == -EILSEQ);
    memcpy(bad_hdr, bundle, sizeof(bad_hdr));
    bad_hdr[10] ^= 0x01u;
    assert(zvp_pose_parse_bundle_header(bad_hdr, sizeof(bad_hdr), &cnt) == -EINVAL);

    uint8_t *bad_b = (uint8_t *)malloc(blen);
    assert(bad_b);
    memcpy(bad_b, bundle, blen);
    bad_b[blen - 1u] ^= 0x55u;
    zvp_pose_ctx_t ctx;
    assert(zvp_pose_init(&ctx, NULL) == 0);
    assert(zvp_pose_load_bundle_bytes(&ctx, "Bad", bad_b, blen) == 0);
    assert(zvp_pose_select_index(&ctx, 1u) == 0);
    assert(zvp_pose_set_enabled(&ctx, true) == -EILSEQ);
    assert(ctx.last_err == ZVP_POSE_ERR_BAD_FORMAT);
    assert(!ctx.enabled && ctx.argb_buf == NULL && ctx.mask_buf == NULL);
    zvp_pose_shutdown(&ctx);
    free(bad_b);
    free(bundle);
    free(mask);
    free(mask2);
    free(rle);
    printf("  [PASS] pose_rle_roundtrip_and_crc\n");
}

static void test_pose_render_colors_alphas_mirror_portrait_outline(void)
{
    uint8_t *mask = (uint8_t *)calloc(1u, ZVP_POSE_MASK_BYTES);
    uint32_t *argb = (uint32_t *)malloc(ZVP_POSE_ARGB_BYTES);
    assert(mask && argb);

    /* 在 4:3 掩码中布置互不重叠的主线(2)/描边(1)/细结构(3)，并测试 16:9 居中映射 (x=80..559, y=34..393) */
    pose_mask_set_px(mask, 160, 100, 2u); /* 3/4 映射 -> dx=200, dy=109 */
    pose_mask_set_px(mask, 156, 100, 1u); /* 3/4 映射 -> dx=197, dy=109 */
    pose_mask_set_px(mask, 164, 100, 3u); /* 3/4 映射 -> dx=203, dy=109 */
    pose_mask_set_px(mask, 320, 476, 2u); /* 底部边缘像素也必须收敛到 y<394，绝不压 y=428..479 参数栏 */

    zvp_pose_config_t cfg;
    zvp_pose_default_config(&cfg);
    zvp_pose_render_argb(mask, &cfg, argb);
    /* 默认琥珀 #FFAA00 @ 60%(0x99), 柔和暗描边 @ 0x66, 细结构/AA @ 0x44 */
    assert(argb[109u * ZVP_POSE_W + 200u] == 0x99FFAA00u);
    assert(argb[109u * ZVP_POSE_W + 197u] == 0x66000000u);
    assert((argb[109u * ZVP_POSE_W + 203u] & 0x00FFFFFFu) == 0x00FFAA00u);
    assert((argb[109u * ZVP_POSE_W + 203u] >> 24) == 0x44u);
    assert(argb[0] == 0x00000000u);
    /* 16:9 区域外：顶部 y=0..33、底部参数栏 y=428..479 以及左右边栏 x<80 / x>=560 恒全透明 */
    for (uint32_t y = 0u; y < ZVP_POSE_VIEW_Y; ++y) {
        assert(argb[y * ZVP_POSE_W + 320u] == 0x00000000u);
    }
    for (uint32_t y = 428u; y < ZVP_POSE_H; ++y) {
        assert(argb[y * ZVP_POSE_W + 320u] == 0x00000000u);
    }

    /* 4 配色 + 4 透明度 + 关描边 */
    const uint32_t exp_rgb[4] = { 0x00FFAA00u, 0x00FFFFFFu, 0x0044DD88u, 0x0044CCFFu };
    const uint8_t exp_a[4]    = { 0x44u, 0x66u, 0x99u, 0xDDu };
    for (int ci = 0; ci < 4; ++ci) {
        for (int ai = 0; ai < 4; ++ai) {
            cfg.color = (uint8_t)ci;
            cfg.alpha = (uint8_t)ai;
            cfg.outline = 0u;
            zvp_pose_render_argb(mask, &cfg, argb);
            assert(argb[109u * ZVP_POSE_W + 200u] == (((uint32_t)exp_a[ai] << 24) | exp_rgb[ci]));
            assert(argb[109u * ZVP_POSE_W + 197u] == 0x00000000u);
        }
    }

    /* 水平镜像：dx=200 (kx=120) 镜像至 dx=439 (kx=359) */
    zvp_pose_default_config(&cfg);
    cfg.mirror = 1u;
    zvp_pose_render_argb(mask, &cfg, argb);
    bool mir_hit = false;
    for (uint32_t dx = 438u; dx <= 440u; ++dx) {
        if (argb[109u * ZVP_POSE_W + dx] == 0x99FFAA00u) mir_hit = true;
    }
    assert(mir_hit);
    assert(argb[109u * ZVP_POSE_W + 200u] == 0x00000000u);

    /* 横版 90° 竖拍旋转适配至 16:9 画面：左右边栏 (x<185, x>=455) 与底部参数栏恒透明 */
    cfg.mirror = 0u;
    cfg.portrait = 1u;
    zvp_pose_render_argb(mask, &cfg, argb);
    for (int y = 0; y < (int)ZVP_POSE_H; ++y) {
        assert(argb[(size_t)y * ZVP_POSE_W + 100u] == 0x00000000u);
        assert(argb[(size_t)y * ZVP_POSE_W + 520u] == 0x00000000u);
    }
    for (uint32_t y = 428u; y < ZVP_POSE_H; ++y) {
        assert(argb[y * ZVP_POSE_W + 320u] == 0x00000000u);
    }
    bool hit = false;
    for (int dy = 120; dy <= 128; ++dy) {
        for (int dx = 394; dx <= 402; ++dx) {
            if (argb[(size_t)dy * ZVP_POSE_W + (size_t)dx] == 0x99FFAA00u) hit = true;
        }
    }
    assert(hit);

    /* 预旋转竖拍原图 (ZVP_POSE_FLAG_PORTRAIT_SRC):
     * - rot=0(默认): 拟合 16:9 (x=80..559, y=34..393)，镜像对应 Y 轴翻转
     * - rot=1(90°):  逆时针转正为横屏竖立 (x=185..454, y=34..393)
     * - rot=2(180°): 180° 倒转 (x=80..559, y=34..393) */
    zvp_pose_default_config(&cfg);
    cfg.portrait = 0u;
    cfg.mirror = 0u;
    zvp_pose_render_argb_ex(mask, &cfg, ZVP_POSE_FLAG_PORTRAIT_SRC, argb);
    assert(argb[109u * ZVP_POSE_W + 200u] == 0x99FFAA00u);
    for (uint32_t y = 428u; y < ZVP_POSE_H; ++y) {
        assert(argb[y * ZVP_POSE_W + 320u] == 0x00000000u);
    }
    cfg.mirror = 1u;
    zvp_pose_render_argb_ex(mask, &cfg, ZVP_POSE_FLAG_PORTRAIT_SRC, argb);
    bool pmir_hit = false;
    for (uint32_t dy = 317u; dy <= 319u; ++dy) {
        if (argb[dy * ZVP_POSE_W + 200u] == 0x99FFAA00u) pmir_hit = true;
    }
    assert(pmir_hit);
    assert(argb[109u * ZVP_POSE_W + 200u] == 0x00000000u);

    cfg.mirror = 0u;
    cfg.portrait = 1u;
    zvp_pose_render_argb_ex(mask, &cfg, ZVP_POSE_FLAG_PORTRAIT_SRC, argb);
    assert(argb[109u * ZVP_POSE_W + 200u] == 0x00000000u);
    bool prot1_hit = false;
    for (uint32_t dy = 300u; dy <= 306u; ++dy) {
        for (uint32_t dx = 238u; dx <= 244u; ++dx) {
            if (argb[dy * ZVP_POSE_W + dx] == 0x99FFAA00u) prot1_hit = true;
        }
    }
    assert(prot1_hit);

    cfg.portrait = 2u;
    zvp_pose_render_argb_ex(mask, &cfg, ZVP_POSE_FLAG_PORTRAIT_SRC, argb);
    bool prot2_hit = false;
    for (uint32_t dy = 316u; dy <= 320u; ++dy) {
        for (uint32_t dx = 437u; dx <= 441u; ++dx) {
            if (argb[dy * ZVP_POSE_W + dx] == 0x99FFAA00u) prot2_hit = true;
        }
    }
    assert(prot2_hit);

    free(mask);
    free(argb);
    printf("  [PASS] pose_render_colors_alphas_mirror_portrait_outline\n");
}

static void test_pose_jpg_auto_extract_and_sd_loading(void)
{
    uint8_t *mask = (uint8_t *)malloc(ZVP_POSE_MASK_BYTES);
    uint8_t *rgb = (uint8_t *)malloc(320u * 240u * 3u);
    assert(mask && rgb);

    /* 1. 白底黑线提取 */
    memset(rgb, 248, 320u * 240u * 3u);
    for (int y = 40; y < 200; ++y) {
        for (int x = 156; x <= 162; ++x) {
            uint8_t *p = rgb + ((size_t)y * 320u + (size_t)x) * 3u;
            p[0] = p[1] = p[2] = 16u;
        }
    }
    assert(zvp_pose_extract_from_rgb(rgb, 320, 240, mask) == 0);
    assert(pose_mask_get_px_test(mask, 320, 240) == 2u);
    assert(pose_mask_get_px_test(mask, 20, 20) == 0u);
    bool has_outline_w = false;
    for (int x = 300; x <= 336; ++x) {
        if (pose_mask_get_px_test(mask, x, 240) == 1u) has_outline_w = true;
    }
    assert(has_outline_w);

    /* 2. 黑底白线提取 */
    memset(rgb, 12, 320u * 240u * 3u);
    for (int x = 60; x < 260; ++x) {
        for (int y = 117; y <= 122; ++y) {
            uint8_t *p = rgb + ((size_t)y * 320u + (size_t)x) * 3u;
            p[0] = p[1] = p[2] = 240u;
        }
    }
    assert(zvp_pose_extract_from_rgb(rgb, 320, 240, mask) == 0);
    assert(pose_mask_get_px_test(mask, 320, 240) == 2u);
    assert(pose_mask_get_px_test(mask, 20, 20) == 0u);

    /* 3. 竖版双层 3D 人偶风格 PNG（粗黑外轮廓 + 浅灰内部结构线 + 自动竖拍满屏） */
    const uint32_t pw = 240u, ph = 320u;
    uint8_t *rgba = (uint8_t *)malloc((size_t)pw * (size_t)ph * 4u);
    assert(rgba);
    for (size_t i = 0u; i < (size_t)pw * (size_t)ph; ++i) {
        rgba[i * 4u + 0u] = 252u;
        rgba[i * 4u + 1u] = 252u;
        rgba[i * 4u + 2u] = 252u;
        rgba[i * 4u + 3u] = 255u;
    }
    /* 粗黑外轮廓 (lum=16) */
    for (uint32_t y = 40u; y < 280u; ++y) {
        for (uint32_t x = 70u; x <= 74u; ++x) {
            uint8_t *p = rgba + ((size_t)y * pw + x) * 4u;
            p[0] = p[1] = p[2] = 16u;
        }
    }
    /* 浅灰内部 3D 关节/十字结构线 (lum=150, diff≈102 -> 落在 18%..60% -> val=3 无黑边) */
    for (uint32_t x = 100u; x < 180u; ++x) {
        for (uint32_t y = 158u; y <= 161u; ++y) {
            uint8_t *p = rgba + ((size_t)y * pw + x) * 4u;
            p[0] = p[1] = p[2] = 150u;
        }
    }
    size_t png_len = 0u;
    uint8_t *png_buf = pose_build_test_png_rgba(rgba, pw, ph, &png_len);
    free(rgba);

    uint8_t *dec_rgba = NULL;
    int dw = 0, dh = 0;
    assert(zvp_pose_decode_png_rgba(png_buf, png_len, &dec_rgba, &dw, &dh) == 0);
    assert(dw == (int)pw && dh == (int)ph && dec_rgba != NULL);
    uint8_t det_flags = 0u;
    assert(zvp_pose_extract_from_rgba_oriented(dec_rgba, dw, dh, 1, true, mask, &det_flags) == 0);
    free(dec_rgba);
    assert(det_flags == ZVP_POSE_FLAG_PORTRAIT_SRC);
    size_t cnt1 = 0u, cnt2 = 0u, cnt3 = 0u;
    for (size_t i = 0u; i < ZVP_POSE_MASK_PIXELS; ++i) {
        uint8_t v = (uint8_t)((mask[i >> 2] >> ((i & 3u) * 2u)) & 0x03u);
        if (v == 1u) cnt1++;
        else if (v == 2u) cnt2++;
        else if (v == 3u) cnt3++;
    }
    assert(cnt2 > 200u && cnt1 > 200u && cnt3 > 100u);

    size_t blen = 0u;
    uint8_t *bundle = pose_build_test_bundle(&blen);
    g_pose_mock_bundle = bundle;
    g_pose_mock_bundle_len = blen;
    g_pose_mock_png = png_buf;
    g_pose_mock_png_len = png_len;
    uint8_t *jbuf = NULL;
    size_t jlen = 0u;
    (void)jbuf;
    (void)jlen;
#if ZVP_FEAT_DOUBLE_EXP
    /* 编码真实 JPG 测试通过 ZVP_POSE_SRC_IMG_DIR 直读抠线 */
    assert(zvp_dexp_encode_jpeg(rgb, 320, 240, 90, 420, NULL, 0u, &jbuf, &jlen) == 0);
    g_pose_mock_jpg = jbuf;
    g_pose_mock_jpg_len = jlen;
#else
    g_pose_mock_jpg = NULL;
    g_pose_mock_jpg_len = 0u;
#endif

    zvp_pose_platform_ops_t pops;
    memset(&pops, 0, sizeof(pops));
    pops.scan_sd_poses = pose_test_scan_sd;
    pops.read_sd_range = pose_test_read_range;

    zvp_pose_ctx_t ctx;
    assert(zvp_pose_init(&ctx, &pops) == 0);
    /* 纯 SD 模式：初始化时不内置任何姿势 */
    assert(ctx.source_count == 0u && ctx.item_count == 0u);
    assert(zvp_pose_scan_sd(&ctx) == 0);
    assert(ctx.source_count == 2u); /* custom.zppose + SD Images */
    assert(zvp_pose_set_enabled(&ctx, true) == 0);
    assert(ctx.item_count == 2u);

    /* 切到 SD Images 目录：验证 PNG(LodePNG + 自动竖拍) 与 JPG(TJpgDec) 双格式直读 */
    assert(zvp_pose_select_source(&ctx, 1u) == 0);
    assert(ctx.sources[1].kind == ZVP_POSE_SRC_IMG_DIR);
    assert(ctx.items[0].img_fmt == ZVP_POSE_FMT_PNG);
    assert(ctx.items[0].category == ZVP_POSE_CAT_FULL);
    assert((ctx.items[0].flags & ZVP_POSE_FLAG_PORTRAIT_SRC) != 0u);
    assert(ctx.argb_buf != NULL && ctx.mask_valid);

#if ZVP_FEAT_DOUBLE_EXP
    assert(ctx.item_count == 2u && ctx.items[1].img_fmt == ZVP_POSE_FMT_JPG);
    assert(zvp_pose_select_index(&ctx, 1u) == 0);
    /* 16:9 居中映射下，原 (320, 240) 落于 (320, 34 + 180 = 214) */
    assert((ctx.argb_buf[214u * ZVP_POSE_W + 320u] & 0x00FFFFFFu) == 0x00FFAA00u);
    free(jbuf);
#endif
    (void)jlen;

    zvp_pose_shutdown(&ctx);
    free(bundle);
    free(png_buf);
    g_pose_mock_bundle = NULL;
    g_pose_mock_png = NULL;
    g_pose_mock_jpg = NULL;
    free(rgb);
    free(mask);
    printf("  [PASS] pose_jpg_auto_extract_and_sd_loading\n");
}

static void test_pose_memory_lifecycle_mutex_and_zoom_lever(void)
{
    g_pose_dexp_active_mock = false;
    g_pose_movie_rec_mock = false;
    g_pose_detach_calls = 0;
    g_pose_alloc_cnt = 0;
    g_pose_free_cnt = 0;

    zvp_pose_platform_ops_t pops;
    memset(&pops, 0, sizeof(pops));
    pops.is_dexp_active = pose_test_is_dexp_active;
    pops.is_movie_recording = pose_test_is_movie_rec;
    pops.before_buf_free = pose_test_before_free;
    pops.alloc = pose_test_alloc;
    pops.free = pose_test_free;

    zvp_pose_ctx_t ctx;
    g_pose_watch_ctx = &ctx;
    assert(zvp_pose_init(&ctx, &pops) == 0);
    /* 冷启动绝不分配全屏缓冲；无 SD 素材时报错 EMPTY 且不分配 */
    assert(!ctx.enabled && !zvp_pose_is_active(&ctx));
    assert(ctx.argb_buf == NULL && ctx.mask_buf == NULL);
    assert(zvp_pose_set_enabled(&ctx, true) == -ENOENT);
    assert(ctx.last_err == ZVP_POSE_ERR_EMPTY);
    assert(g_pose_alloc_cnt == 0);

    size_t blen = 0u;
    uint8_t *bundle = pose_build_test_bundle(&blen);
    assert(zvp_pose_load_bundle_bytes(&ctx, "TestPack", bundle, blen) == 0);

    /* 双重曝光开启中时拒绝分配 */
    g_pose_dexp_active_mock = true;
    assert(zvp_pose_set_enabled(&ctx, true) == -EBUSY);
    assert(ctx.last_err == ZVP_POSE_ERR_DEXP_ACTIVE);
    assert(!zvp_pose_is_active(&ctx) && ctx.argb_buf == NULL && ctx.mask_buf == NULL);
    g_pose_dexp_active_mock = false;

    /* 正常开启按需分配 + 生成渲染 */
    assert(zvp_pose_set_enabled(&ctx, true) == 0);
    assert(zvp_pose_is_active(&ctx));
    assert(ctx.argb_buf != NULL && ctx.mask_buf != NULL);
    uint32_t gen1 = ctx.render_generation;
    assert(gen1 >= 1u);

    /* 分类与姿势切换 */
    zvp_pose_cycle_category(&ctx, 1); /* 切到全身 */
    assert(ctx.filter_cat == ZVP_POSE_CAT_FULL);
    assert(zvp_pose_lever_trigger(&ctx) == 0); /* 已开启时拨杆切下一张 */
    assert(ctx.render_generation > gen1);

    /* 录像轮询检测状态跃迁 */
    assert(!zvp_pose_poll_movie_recording(&ctx, 100u));
    g_pose_movie_rec_mock = true;
    assert(zvp_pose_poll_movie_recording(&ctx, 400u));
    assert(ctx.movie_recording_cached);

    /* 关闭即释放且先解绑 UI 防 UAF */
    assert(zvp_pose_set_enabled(&ctx, false) == 0);
    assert(g_pose_detach_calls == 1);
    assert(ctx.argb_buf == NULL && ctx.mask_buf == NULL);
    assert(g_pose_alloc_cnt == g_pose_free_cnt);

    /* 掉电休眠释放验证 */
    assert(zvp_pose_set_enabled(&ctx, true) == 0);
    assert(ctx.argb_buf != NULL);
    zvp_pose_on_power_quiesce(&ctx);
    assert(g_pose_detach_calls == 2);
    assert(ctx.argb_buf == NULL && ctx.mask_buf == NULL);
    assert(g_pose_alloc_cnt == g_pose_free_cnt);
    zvp_pose_shutdown(&ctx);
    free(bundle);
    g_pose_watch_ctx = NULL;

#if ZVP_FEAT_DOUBLE_EXP
    /* 反向互斥：姿势引导开启时，双重曝光武装必须拒绝 */
    g_pose_dexp_active_mock = true;
    zvp_dexp_ctx_t dctx;
    zvp_dexp_platform_ops_t dops;
    memset(&dops, 0, sizeof(dops));
    dops.is_pose_active = pose_test_is_dexp_active;
    assert(zvp_dexp_init(&dctx, &dops) == 0);
    assert(zvp_dexp_arm(&dctx, 100u) == -EBUSY);
    assert(dctx.last_err == ZVP_DEXP_ERR_POSE_ACTIVE);
    zvp_dexp_shutdown(&dctx);
    g_pose_dexp_active_mock = false;
#endif

#if ZVP_FEAT_ZOOM_LEVER
    /* 变焦拨杆 ZVP_ZOOM_FUNC_POSE_GUIDE 不占 Sony Backup 虚拟槽 */
    assert(zvp_zoom_func_selectable(ZVP_ZOOM_FUNC_POSE_GUIDE));
    zvp_zoom_slot_plan_t plan;
    zvp_zoom_build_slot_plan(ZVP_ZOOM_FUNC_POSE_GUIDE, ZVP_ZOOM_FUNC_STOCK, &plan);
    assert(plan.vslot_used == 0u);
    assert(plan.w_keycode == 0u && plan.t_keycode == 0u);

    zvp_input_state_t ist;
    zvp_input_init(&ist, ZVP_KEY_C1_DEFAULT);
    zvp_input_set_zoom_map(&ist, ZVP_ZOOM_FUNC_POSE_GUIDE, ZVP_ZOOM_FUNC_STOCK);
    uint32_t act = zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, true, 1000u);
    assert(act == (ZVP_ACT_CYCLE_POSE_GUIDE | ZVP_ACT_CONSUME_SYS));
    uint32_t rel = zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, false, 1050u);
    assert(rel == ZVP_ACT_CONSUME_SYS);
#endif

    printf("  [PASS] pose_memory_lifecycle_mutex_and_zoom_lever\n");
}

static uint8_t *pose_build_multi_angle_bundle(size_t *out_len)
{
    /* 3 组共 8 条乱序输入：
     *   full_P002: side, front (2 视角)
     *   solo_pose: 无视角后缀 (1 视角)
     *   upper80v2_P014: low, side, high, front, diag (5 视角)
     */
    static const struct {
        const char *name;
        uint8_t     cat;
        uint8_t     angle_hdr; /* 故意留 0 测试名称解析，或填显式枚举 */
    } k_specs[8] = {
        { "upper80v2_P014_low",   ZVP_POSE_CAT_HALF,   0u },
        { "full_P002_side",       ZVP_POSE_CAT_FULL,   0u },
        { "upper80v2_P014_high",  ZVP_POSE_CAT_HALF,   0u },
        { "solo_pose",            ZVP_POSE_CAT_CUSTOM, 0u },
        { "upper80v2_P014_diag",  ZVP_POSE_CAT_HALF,   0u },
        { "full_P002_front",      ZVP_POSE_CAT_FULL,   ZVP_POSE_ANGLE_FRONT },
        { "upper80v2_P014_side",  ZVP_POSE_CAT_HALF,   0u },
        { "upper80v2_P014_front", ZVP_POSE_CAT_HALF,   0u },
    };

    uint8_t *m = (uint8_t *)calloc(1u, ZVP_POSE_MASK_BYTES);
    uint8_t *rle = (uint8_t *)malloc(ZVP_POSE_MASK_BYTES + 1024u);
    assert(m && rle);
    for (int x = 200; x < 440; ++x) {
        pose_mask_set_px(m, x, 240, 2u);
        pose_mask_set_px(m, x, 239, 1u);
    }
    size_t rlen = 0u;
    assert(zvp_pose_rle_encode(m, rle, ZVP_POSE_MASK_BYTES + 1024u, &rlen) == 0);
    uint32_t rcrc = zvp_pose_crc32(rle, rlen);

    size_t tbl_end = sizeof(zvp_pose_bundle_header_t) + 8u * sizeof(zvp_pose_bundle_entry_t);
    size_t total = tbl_end + 8u * rlen;
    uint8_t *buf = (uint8_t *)calloc(1u, total);
    assert(buf);

    memcpy(buf, ZVP_POSE_MAGIC, 8u);
    pose_put_le32(buf + 8u, ZVP_POSE_VERSION);
    pose_put_le16(buf + 12u, 8u);
    pose_put_le16(buf + 14u, (uint16_t)ZVP_POSE_W);
    pose_put_le16(buf + 16u, (uint16_t)ZVP_POSE_H);
    pose_put_le32(buf + 28u, zvp_pose_crc32(buf, 28u));

    for (uint32_t i = 0u; i < 8u; ++i) {
        uint8_t *ep = buf + sizeof(zvp_pose_bundle_header_t) + i * sizeof(zvp_pose_bundle_entry_t);
        snprintf((char *)ep, 32u, "%s", k_specs[i].name);
        ep[32] = k_specs[i].cat;
        ep[33] = (uint8_t)ZVP_POSE_FLAG_PORTRAIT_SRC;
        ep[34] = k_specs[i].angle_hdr;
        uint32_t off = (uint32_t)(tbl_end + i * rlen);
        pose_put_le32(ep + 36u, off);
        pose_put_le32(ep + 40u, (uint32_t)rlen);
        pose_put_le32(ep + 44u, rcrc);
        memcpy(buf + off, rle, rlen);
    }

    free(m);
    free(rle);
    if (out_len) *out_len = total;
    return buf;
}

static void test_pose_multi_angle_groups(void)
{
    char gbuf[ZVP_POSE_NAME_LEN];
    assert(zvp_pose_parse_name_angle("upper80v2_P014_front.png", gbuf, sizeof(gbuf)) == ZVP_POSE_ANGLE_FRONT);
    assert(strcmp(gbuf, "upper80v2_P014") == 0);
    assert(zvp_pose_parse_name_angle("upper80v2_P014_diag.png", gbuf, sizeof(gbuf)) == ZVP_POSE_ANGLE_DIAG);
    assert(zvp_pose_parse_name_angle("upper80v2_P014_side.PNG", gbuf, sizeof(gbuf)) == ZVP_POSE_ANGLE_SIDE);
    assert(zvp_pose_parse_name_angle("upper80v2_P014_high.jpg", gbuf, sizeof(gbuf)) == ZVP_POSE_ANGLE_HIGH);
    assert(zvp_pose_parse_name_angle("upper80v2_P014_low.jpeg", gbuf, sizeof(gbuf)) == ZVP_POSE_ANGLE_LOW);
    assert(zvp_pose_parse_name_angle("upper80v2_P014-back.png", gbuf, sizeof(gbuf)) == ZVP_POSE_ANGLE_BACK);
    assert(zvp_pose_parse_name_angle("solo_pose.png", gbuf, sizeof(gbuf)) == ZVP_POSE_ANGLE_NONE);
    assert(strcmp(gbuf, "solo_pose") == 0);

    size_t blen = 0u;
    uint8_t *bundle = pose_build_multi_angle_bundle(&blen);
    zvp_pose_ctx_t ctx;
    assert(zvp_pose_init(&ctx, NULL) == 0);
    assert(zvp_pose_load_bundle_bytes(&ctx, "MultiAngle", bundle, blen) == 0);
    assert(ctx.item_count == 8u);
    assert(ctx.group_count == 3u);

    /* 分组顺序应为字典序：full_P002 (2) -> solo_pose (1) -> upper80v2_P014 (5) */
    assert(strcmp(ctx.items[0].group_name, "full_P002") == 0 && ctx.items[0].angle == ZVP_POSE_ANGLE_FRONT);
    assert(strcmp(ctx.items[1].group_name, "full_P002") == 0 && ctx.items[1].angle == ZVP_POSE_ANGLE_SIDE);
    assert(strcmp(ctx.items[2].group_name, "solo_pose") == 0 && ctx.items[2].angle == ZVP_POSE_ANGLE_NONE);

    /* upper80v2_P014 组内严格按 正面 -> 斜侧 -> 侧面 -> 俯视 -> 仰视 排序 */
    const uint8_t k_exp_order[5] = {
        ZVP_POSE_ANGLE_FRONT,
        ZVP_POSE_ANGLE_DIAG,
        ZVP_POSE_ANGLE_SIDE,
        ZVP_POSE_ANGLE_HIGH,
        ZVP_POSE_ANGLE_LOW
    };
    for (uint8_t k = 0u; k < 5u; ++k) {
        const zvp_pose_item_t *it = &ctx.items[3u + k];
        assert(strcmp(it->group_name, "upper80v2_P014") == 0);
        assert(it->angle == k_exp_order[k]);
        assert(it->angle_pos == k && it->angle_total == 5u);
    }

    assert(zvp_pose_set_enabled(&ctx, true) == 0);

    /* 跳到 upper80v2_P014 正面并逐一循环 5 个视角 */
    assert(zvp_pose_select_index(&ctx, 3u) == 0);
    for (uint8_t k = 0u; k < 5u; ++k) {
        uint16_t gp = 0u, gt = 0u;
        uint8_t ap = 0u, at = 0u;
        zvp_pose_get_group_progress(&ctx, &gp, &gt, &ap, &at);
        assert(gp == 3u && gt == 3u && ap == (uint8_t)(k + 1u) && at == 5u);
        assert(ctx.items[ctx.cfg.sel_idx].angle == k_exp_order[k]);
        assert(zvp_pose_cycle_angle(&ctx, 1) == 0);
    }
    /* 循环 5 次后回到正面且仍在本套组内 */
    assert(ctx.cfg.sel_idx == 3u && ctx.items[ctx.cfg.sel_idx].angle == ZVP_POSE_ANGLE_FRONT);

    /* 切到 upper80v2_P014 侧面，再按姿势套组切下一个(full_P002)：应保持侧面视角 */
    assert(zvp_pose_select_index(&ctx, 5u) == 0);
    assert(ctx.items[ctx.cfg.sel_idx].angle == ZVP_POSE_ANGLE_SIDE);
    assert(zvp_pose_cycle_pose(&ctx, 1) == 0);
    assert(strcmp(ctx.items[ctx.cfg.sel_idx].group_name, "full_P002") == 0);
    assert(ctx.items[ctx.cfg.sel_idx].angle == ZVP_POSE_ANGLE_SIDE);

    /* 切到 upper80v2_P014 俯视，再切到 full_P002（无俯视）：自动回退到首视角(正面) */
    assert(zvp_pose_select_index(&ctx, 6u) == 0);
    assert(ctx.items[ctx.cfg.sel_idx].angle == ZVP_POSE_ANGLE_HIGH);
    assert(zvp_pose_cycle_pose(&ctx, 1) == 0);
    assert(strcmp(ctx.items[ctx.cfg.sel_idx].group_name, "full_P002") == 0);
    assert(ctx.items[ctx.cfg.sel_idx].angle == ZVP_POSE_ANGLE_FRONT);

    /* 单视角 solo_pose 调 cycle_angle 应安全保持不动 */
    assert(zvp_pose_cycle_pose(&ctx, 1) == 0);
    assert(strcmp(ctx.items[ctx.cfg.sel_idx].group_name, "solo_pose") == 0);
    assert(zvp_pose_cycle_angle(&ctx, 1) == 0);
    assert(strcmp(ctx.items[ctx.cfg.sel_idx].group_name, "solo_pose") == 0);

    /* 2x3 多预览图套组首项与本套视角收集 + 120x90 缩略图生成断言 */
    uint16_t heads[8];
    assert(zvp_pose_collect_group_heads(&ctx, heads, 8u) == 3u);
    assert(heads[0] == 0u && heads[1] == 2u && heads[2] == 3u);
    assert(zvp_pose_select_index(&ctx, 3u) == 0);
    uint16_t angs[8];
    assert(zvp_pose_collect_cur_angles(&ctx, angs, 8u) == 5u);
    assert(angs[0] == 3u && angs[4] == 7u);

    uint32_t *thumb = (uint32_t *)malloc(ZVP_POSE_THUMB_BYTES);
    assert(thumb != NULL);
    assert(zvp_pose_render_item_thumb(&ctx, 3u, thumb) == 0);
    size_t lit_px = 0u;
    for (size_t i = 0u; i < (size_t)ZVP_POSE_THUMB_W * (size_t)ZVP_POSE_THUMB_H; ++i) {
        if (thumb[i] == 0xFFFFAA00u) lit_px++;
    }
    assert(lit_px > 20u);
    free(thumb);

    zvp_pose_shutdown(&ctx);
    free(bundle);
    printf("  [PASS] pose_multi_angle_groups\n");
}

static void test_pose_sd_bundle_ram_cache_zero_io(void)
{
    g_pose_dexp_active_mock = false;
    g_pose_movie_rec_mock = false;
    g_pose_detach_calls = 0;
    g_pose_alloc_cnt = 0;
    g_pose_free_cnt = 0;
    g_pose_read_range_calls = 0;

    size_t blen = 0u;
    uint8_t *bundle = pose_build_multi_angle_bundle(&blen);
    assert(bundle != NULL && blen > 0u && blen <= ZVP_POSE_MAX_BUNDLE_CACHE_BYTES);

    uint8_t rgba[16u * 16u * 4u];
    memset(rgba, 250, sizeof(rgba));
    for (int y = 2; y < 14; ++y) {
        rgba[(y * 16 + 8) * 4 + 0] = 20u;
        rgba[(y * 16 + 8) * 4 + 1] = 20u;
        rgba[(y * 16 + 8) * 4 + 2] = 20u;
    }
    size_t png_len = 0u;
    uint8_t *png_buf = pose_build_test_png_rgba(rgba, 16u, 16u, &png_len);
    assert(png_buf != NULL && png_len > 0u);

    g_pose_mock_bundle = bundle;
    g_pose_mock_bundle_len = blen;
    g_pose_mock_png = png_buf;
    g_pose_mock_png_len = png_len;
    g_pose_mock_jpg = NULL;
    g_pose_mock_jpg_len = 0u;

    zvp_pose_platform_ops_t pops;
    memset(&pops, 0, sizeof(pops));
    pops.scan_sd_poses = pose_test_scan_sd;
    pops.read_sd_range = pose_test_read_range;
    pops.is_dexp_active = pose_test_is_dexp_active;
    pops.before_buf_free = pose_test_before_free;
    pops.alloc = pose_test_alloc;
    pops.free = pose_test_free;

    zvp_pose_ctx_t ctx;
    g_pose_watch_ctx = &ctx;
    assert(zvp_pose_init(&ctx, &pops) == 0);
    assert(zvp_pose_scan_sd(&ctx) == 0);
    assert(ctx.source_count == 2u);
    assert(ctx.sources[0].kind == ZVP_POSE_SRC_BUNDLE);
    assert(ctx.sources[1].kind == ZVP_POSE_SRC_IMG_DIR);
    assert(ctx.bundle_cache == NULL && ctx.bundle_cache_source_idx == -1);

    /* 开启姿势引导：首次加载 <=512 KiB 的 .zppose 并整包常驻 RAM */
    assert(zvp_pose_set_enabled(&ctx, true) == 0);
    assert(ctx.bundle_cache != NULL);
    assert(ctx.bundle_cache_len == blen);
    assert(ctx.bundle_cache_source_idx == 0);

    int reads_after_enable = g_pose_read_range_calls;
    assert(reads_after_enable >= 2); /* scan_sd 读包头 + 启用时整包读入 */

    /* 连续切换多条姿势与多角度：零额外 read_sd_range I/O */
    assert(zvp_pose_select_index(&ctx, 3u) == 0);
    assert(zvp_pose_cycle_angle(&ctx, 1) == 0);
    assert(zvp_pose_cycle_angle(&ctx, 1) == 0);
    assert(zvp_pose_cycle_pose(&ctx, 1) == 0);
    assert(zvp_pose_lever_trigger(&ctx) == 0);
    assert(g_pose_read_range_calls == reads_after_enable);
    assert(ctx.bundle_cache != NULL);

    /* 切换至散图目录来源时立即释放 bundle_cache */
    assert(zvp_pose_select_source(&ctx, 1u) == 0);
    assert(ctx.bundle_cache == NULL);
    assert(ctx.bundle_cache_len == 0u);
    assert(ctx.bundle_cache_source_idx == -1);

    /* 切回 .zppose 来源时重建整包缓存且后续切换仍零额外 I/O */
    assert(zvp_pose_select_source(&ctx, 0u) == 0);
    assert(ctx.bundle_cache != NULL);
    assert(ctx.bundle_cache_len == blen);
    assert(ctx.bundle_cache_source_idx == 0);
    int reads_after_reselect = g_pose_read_range_calls;
    assert(zvp_pose_cycle_pose(&ctx, 1) == 0);
    assert(zvp_pose_cycle_angle(&ctx, 1) == 0);
    assert(g_pose_read_range_calls == reads_after_reselect);

    /* 关闭姿势引导释放整包缓存且 alloc/free 完全配平 */
    assert(zvp_pose_set_enabled(&ctx, false) == 0);
    assert(ctx.bundle_cache == NULL && ctx.bundle_cache_len == 0u);
    assert(ctx.bundle_cache_source_idx == -1);
    assert(ctx.argb_buf == NULL && ctx.mask_buf == NULL);
    assert(g_pose_alloc_cnt == g_pose_free_cnt);

    /* 重启并触发掉电休眠 (on_power_quiesce)：同步释放整包缓存且 alloc/free 完全配平 */
    assert(zvp_pose_set_enabled(&ctx, true) == 0);
    assert(ctx.bundle_cache != NULL);
    zvp_pose_on_power_quiesce(&ctx);
    assert(ctx.bundle_cache == NULL && ctx.bundle_cache_len == 0u);
    assert(ctx.bundle_cache_source_idx == -1);
    assert(ctx.argb_buf == NULL && ctx.mask_buf == NULL);
    assert(g_pose_alloc_cnt == g_pose_free_cnt);

    zvp_pose_shutdown(&ctx);
    assert(ctx.bundle_cache == NULL);
    assert(g_pose_alloc_cnt == g_pose_free_cnt);

    free(bundle);
    free(png_buf);
    g_pose_mock_bundle = NULL;
    g_pose_mock_bundle_len = 0u;
    g_pose_mock_png = NULL;
    g_pose_mock_png_len = 0u;
    g_pose_watch_ctx = NULL;
    printf("  [PASS] pose_sd_bundle_ram_cache_zero_io\n");
}

static uint8_t g_pose_ori_mock = 1u;
static uint8_t pose_test_read_ori(void) { return g_pose_ori_mock; }

static void test_pose_v2_gravity_rocker_and_fade(void)
{
    /* 1. 有效旋转映射：横版原图 vs PORTRAIT_SRC 预旋竖版包 × EXIF 1/6/8 + 手动锁角 */
    assert(zvp_pose_effective_rotation(ZVP_POSE_ROT_AUTO, 1u, 0u, 0u) == 0u);
    assert(zvp_pose_effective_rotation(ZVP_POSE_ROT_AUTO, 6u, 0u, 0u) == 3u);
    assert(zvp_pose_effective_rotation(ZVP_POSE_ROT_AUTO, 8u, 0u, 0u) == 1u);
    assert(zvp_pose_effective_rotation(ZVP_POSE_ROT_AUTO, 1u, ZVP_POSE_FLAG_PORTRAIT_SRC, 0u) == 1u);
    assert(zvp_pose_effective_rotation(ZVP_POSE_ROT_AUTO, 6u, ZVP_POSE_FLAG_PORTRAIT_SRC, 0u) == 2u);
    assert(zvp_pose_effective_rotation(ZVP_POSE_ROT_AUTO, 8u, ZVP_POSE_FLAG_PORTRAIT_SRC, 0u) == 0u);
    assert(zvp_pose_effective_rotation(ZVP_POSE_ROT_0,   6u, 0u, 0u) == 0u);
    assert(zvp_pose_effective_rotation(ZVP_POSE_ROT_90,  1u, 0u, 0u) == 1u);
    assert(zvp_pose_effective_rotation(ZVP_POSE_ROT_180, 8u, 0u, 0u) == 2u);
    assert(zvp_pose_effective_rotation(ZVP_POSE_ROT_270, 1u, 0u, 0u) == 3u);

    /* 2. 300ms 防抖 + 死区锁角 + 选项 A 顺序遍历 + 1.8s 调参淡出 + 1.2s 胶囊 */
    size_t blen = 0u;
    uint8_t *bundle = pose_build_multi_angle_bundle(&blen);
    assert(bundle && blen > 0u);

    zvp_pose_platform_ops_t pops;
    memset(&pops, 0, sizeof(pops));
    pops.read_orientation_exif = pose_test_read_ori;
    pops.alloc = pose_test_alloc;
    pops.free = pose_test_free;
    g_pose_alloc_cnt = 0;
    g_pose_free_cnt = 0;
    g_pose_ori_mock = 8u;

    zvp_pose_ctx_t ctx;
    assert(zvp_pose_init(&ctx, &pops) == 0);
    assert(ctx.cfg.rot_mode == ZVP_POSE_ROT_AUTO);
    assert(ctx.cfg.rocker_switch == 1u && ctx.cfg.param_fade == 1u);
    assert(zvp_pose_load_bundle_bytes(&ctx, "V2Pack", bundle, blen) == 0);
    assert(ctx.item_count == 8u);

    /* 开启瞬间自动读取当前 EXIF=8 */
    assert(zvp_pose_set_enabled(&ctx, true) == 0);
    assert(ctx.gravity_exif == 8u);
    uint32_t gen0 = ctx.render_generation;

    /* 晃动 <300ms 不切换；遇到死区 0 清除候选并锁在 8 */
    assert(!zvp_pose_feed_orientation(&ctx, 6u, 1000u));
    assert(!zvp_pose_feed_orientation(&ctx, 6u, 1250u));
    assert(!zvp_pose_feed_orientation(&ctx, 0u, 1280u));
    assert(ctx.gravity_exif == 8u && ctx.gravity_cand_exif == 0u);
    assert(ctx.render_generation == gen0);

    /* 稳定保持 >=300ms 后触发重绘切换至 EXIF=6 */
    assert(!zvp_pose_feed_orientation(&ctx, 6u, 2000u));
    assert(!zvp_pose_feed_orientation(&ctx, 6u, 2200u));
    assert(zvp_pose_feed_orientation(&ctx, 6u, 2300u));
    assert(ctx.gravity_exif == 6u);
    assert(ctx.render_generation == gen0 + 1u);

    /* 选项 A 顺序遍历：逐条前进/后退循环覆盖全部 8 条 */
    assert(ctx.cfg.sel_idx == 0u);
    assert(zvp_pose_cycle_item(&ctx, 1) == 0 && ctx.cfg.sel_idx == 1u);
    assert(zvp_pose_cycle_item(&ctx, 1) == 0 && ctx.cfg.sel_idx == 2u);
    assert(zvp_pose_cycle_item(&ctx, -1) == 0 && ctx.cfg.sel_idx == 1u);
    assert(zvp_pose_cycle_item(&ctx, -2) == 0 && ctx.cfg.sel_idx == 7u);

    /* 调参淡出 1.8s 到期与 S1 即时恢复 + 1.2s 胶囊到期 */
    assert(zvp_pose_notify_param_adjust(&ctx, 3000u));
    assert(ctx.param_faded);
    assert(!zvp_pose_notify_param_adjust(&ctx, 3500u)); /* 续期至 5300ms */
    zvp_pose_show_toast(&ctx, 3500u);                  /* 胶囊到期 4700ms */
    assert(ctx.toast_visible);
    g_pose_ori_mock = 6u;
    assert(!zvp_pose_tick(&ctx, 4600u));
    assert(ctx.toast_visible && ctx.param_faded);
    assert(zvp_pose_tick(&ctx, 4700u));
    assert(!ctx.toast_visible && ctx.param_faded);
    assert(zvp_pose_tick(&ctx, 5300u));
    assert(!ctx.param_faded);

    /* 手动锁角时忽略重力变化 */
    assert(zvp_pose_cycle_rot_mode(&ctx, 1) == 0);
    assert(ctx.cfg.rot_mode == ZVP_POSE_ROT_0);
    uint32_t gen_m = ctx.render_generation;
    assert(!zvp_pose_feed_orientation(&ctx, 1u, 6000u));
    assert(!zvp_pose_feed_orientation(&ctx, 1u, 6500u));
    assert(ctx.render_generation == gen_m);

    /* 3. 输入钩子：W/T 无冲突临时接管 + 毫秒归还原功能 + 调参淡出/S1 直通 */
    zvp_input_state_t st;
    zvp_input_init(&st, ZVP_KEY_C1_DEFAULT);
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_AWB_LOCK, ZVP_ZOOM_FUNC_AEL);
    zvp_input_set_pose_runtime_flags(&st, true, true, true);

    /* 线稿开启：W=-1, T=+1 且吃尽主包与 +4 辅包，绝不触发原 AWB_LOCK / AEL */
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 100u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, true, 102u) == ZVP_ACT_CONSUME_SYS);
    assert(st.pose_step_delta == -1 && st.awb_lock_toggle_seq == 0u);
    /* 按住期间若外部关掉线稿，松手和辅包松手仍必须配对吃掉防半包泄漏 */
    zvp_input_set_pose_runtime_flags(&st, false, true, true);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 150u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, false, 152u) == ZVP_ACT_CONSUME_SYS);
    assert(st.awb_lock_toggle_seq == 0u);

#if ZVP_FEAT_ZOOM_LEVER && ZVP_FEAT_REC_LOCK
    /* 线稿关闭后的下一次按下：毫秒归还原 W/T 自定义功能 */
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 200u) == ZVP_ACT_CONSUME_SYS);
    assert(st.awb_lock_toggle_seq == 1u);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 230u) == ZVP_ACT_CONSUME_SYS);
#endif

    /* 线稿开启 + 纯净态：转拨轮与按 ISO 触发淡出信号且透传，S1 触发立即恢复且透传 */
    zvp_input_set_pose_runtime_flags(&st, true, true, true);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, true, 300u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, false, 320u) == ZVP_ACT_CONSUME_SYS);
    assert(st.pose_step_delta == 0);
    assert(zvp_input_process_dial(&st, ZVP_KEY_DIAL_TOP, 1) == ZVP_ACT_NONE);
    assert(st.pose_param_adjust_seq == 1u);
    assert(zvp_input_process_key(&st, ZVP_KEY_ISO, true, 350u) == ZVP_ACT_NONE);
    assert(st.pose_param_adjust_seq == 2u);
    assert(zvp_input_process_key(&st, 0x15010020u, true, 360u) == ZVP_ACT_NONE);
    assert(st.pose_shutter_s1_seq == 1u);

    zvp_pose_shutdown(&ctx);
    assert(g_pose_alloc_cnt == g_pose_free_cnt);
    free(bundle);
    printf("  [PASS] pose_v2_gravity_rocker_and_fade\n");
}
#endif /* ZVP_FEAT_POSE_GUIDE */

#if ZVP_FEAT_FILTER_LOG
static struct {
    char     cfg_bytes[64];
    size_t   cfg_len;
    bool     has_cfg;
    char     csv_buf[4096];
    size_t   csv_len;
    char     csv_path[128];
    uint32_t append_calls;
    char     logs[16][256];
    uint32_t log_count;
    bool     fat32_strict;
    zvp_filter_log_snap_t snap;
} g_flog_mock;

static int mock_flog_read(const char *path, void *buf, size_t cap, size_t *out_len)
{
    (void)path;
    if (!g_flog_mock.has_cfg || g_flog_mock.cfg_len > cap) return -ENOENT;
    memcpy(buf, g_flog_mock.cfg_bytes, g_flog_mock.cfg_len);
    if (out_len) *out_len = g_flog_mock.cfg_len;
    return 0;
}

static int mock_flog_write(const char *dir, const char *path, const void *buf, size_t len)
{
    (void)dir;
    (void)path;
    if (len > sizeof(g_flog_mock.cfg_bytes)) return -ENOSPC;
    memcpy(g_flog_mock.cfg_bytes, buf, len);
    g_flog_mock.cfg_len = len;
    g_flog_mock.has_cfg = true;
    return 0;
}

static int mock_flog_remove(const char *path)
{
    (void)path;
    g_flog_mock.has_cfg = false;
    g_flog_mock.cfg_len = 0u;
    return 0;
}

static int mock_flog_append_hdr(const char *dir, const char *path,
                                const void *hdr, size_t hdr_len,
                                const void *data, size_t data_len)
{
    (void)dir;
    if (g_flog_mock.fat32_strict && path) {
        const char *base = strrchr(path, '/');
        const char *bs = strrchr(path, '\\');
        if (bs && (!base || bs > base)) base = bs;
        base = base ? (base + 1) : path;
        if (!zvp_fsys_is_valid_83_segment(base)) {
            return ZVP_FSYS_ERR_INVALID_PATH;
        }
    }
    snprintf(g_flog_mock.csv_path, sizeof(g_flog_mock.csv_path), "%s", path);
    g_flog_mock.append_calls++;
    if (g_flog_mock.csv_len == 0u && hdr && hdr_len > 0u) {
        assert(g_flog_mock.csv_len + hdr_len < sizeof(g_flog_mock.csv_buf));
        memcpy(g_flog_mock.csv_buf + g_flog_mock.csv_len, hdr, hdr_len);
        g_flog_mock.csv_len += hdr_len;
    }
    if (data && data_len > 0u) {
        assert(g_flog_mock.csv_len + data_len < sizeof(g_flog_mock.csv_buf));
        memcpy(g_flog_mock.csv_buf + g_flog_mock.csv_len, data, data_len);
        g_flog_mock.csv_len += data_len;
    }
    g_flog_mock.csv_buf[g_flog_mock.csv_len] = '\0';
    return 0;
}

static bool mock_flog_read_snap(zvp_filter_log_snap_t *out_snap)
{
    *out_snap = g_flog_mock.snap;
    return true;
}

static void mock_flog_log(const char *msg)
{
    if (g_flog_mock.log_count < 16u && msg) {
        snprintf(g_flog_mock.logs[g_flog_mock.log_count++], 256u, "%s", msg);
    }
}

static void test_filter_log_pipeline(void)
{
    /* 1. 路径判定 */
    assert(zvp_filter_log_is_photo_path("A:\\DCIM\\100MSDCF\\DSC03479.JPG"));
    assert(zvp_filter_log_is_photo_path("A:/DCIM/100MSDCF/DSC03479.ARW"));
    assert(zvp_filter_log_is_photo_path("B:\\DCIM\\101MSDCF\\_DSC0001.HIF"));
    assert(zvp_filter_log_is_photo_path("/mnt/sd/DCIM/100MSDCF/IMG_0001.jpeg"));
    assert(!zvp_filter_log_is_photo_path("A:/DCIM/100MSDCF/._DSC03479.JPG"));
    assert(!zvp_filter_log_is_photo_path("A:/PRIVATE/M4ROOT/CLIP/C0043.MP4"));
    assert(!zvp_filter_log_is_photo_path("A:/ZVP/POSES/pose01.JPG"));

    /* 2. RAW+J 双格式入队 + 仅写模式过滤 */
    zvp_filter_log_reset_queue();
    zvp_filter_log_note_photo_write("A:\\DCIM\\100MSDCF\\DSC03479.JPG", 1); /* 只读忽略 */
    char popped[256];
    assert(!zvp_filter_log_pop_noted_path(popped, sizeof(popped)));

    zvp_filter_log_note_photo_write("A:\\DCIM\\100MSDCF\\DSC03479.ARW", 6);
    zvp_filter_log_note_photo_write("A:\\DCIM\\100MSDCF\\DSC03479.JPG", 6);
    assert(zvp_filter_log_pop_noted_path(popped, sizeof(popped)));
    assert(strcmp(popped, "A:\\DCIM\\100MSDCF\\DSC03479.ARW") == 0);
    assert(zvp_filter_log_pop_noted_path(popped, sizeof(popped)));
    assert(strcmp(popped, "A:\\DCIM\\100MSDCF\\DSC03479.JPG") == 0);
    assert(!zvp_filter_log_pop_noted_path(popped, sizeof(popped)));

    /* 3. 初始化、RAW+J 消费、CSV 写入与去重 */
    memset(&g_flog_mock, 0, sizeof(g_flog_mock));
    g_flog_mock.snap.slot = 55u;
    snprintf(g_flog_mock.snap.short_name, sizeof(g_flog_mock.snap.short_name), "HNCS_X2D");
    snprintf(g_flog_mock.snap.look_name, sizeof(g_flog_mock.snap.look_name), "Hasselblad, \"X2D\"");
    g_flog_mock.snap.strength_pct = 100u;
    g_flog_mock.snap.contrast     = 1;
    g_flog_mock.snap.sharpness    = 127;

    zvp_filter_log_ops_t ops = {
        .read_file          = mock_flog_read,
        .atomic_write_file  = mock_flog_write,
        .remove_file        = mock_flog_remove,
        .append_sd_file_hdr = mock_flog_append_hdr,
        .read_lut_snapshot  = mock_flog_read_snap,
        .log_line           = mock_flog_log,
    };
    zvp_filter_log_ctx_t ctx;
    assert(zvp_filter_log_init(&ctx, &ops) == 0);
    assert(ctx.enabled);

    zvp_filter_log_note_photo_write("A:\\DCIM\\100MSDCF\\DSC03479.ARW", 6);
    zvp_filter_log_note_photo_write("A:\\DCIM\\100MSDCF\\DSC03479.JPG", 6);
    /* 重复同一 JPG 应在 3s 窗口内被去重 */
    zvp_filter_log_note_photo_write("A:\\DCIM\\100MSDCF\\DSC03479.JPG", 6);

    assert(zvp_filter_log_tick(&ctx, 1000u));
    assert(ctx.recorded_count == 2u);
    assert(ctx.failed_count == 0u);
    assert(strcmp(ctx.last_file, "DSC03479.JPG") == 0);
    assert(strcmp(ctx.last_look, "HNCS_X2D") == 0);
    assert(strcmp(g_flog_mock.csv_path, "A:/ZVP/LOGS/FLOG.CSV") == 0);
    assert(g_flog_mock.append_calls == 2u);
    assert(strstr(g_flog_mock.logs[1], "[cap] DSC03479.ARW <- slot=55 HNCS_X2D con=+1") != NULL);
    assert(strstr(g_flog_mock.logs[2], "[cap] DSC03479.JPG <- slot=55 HNCS_X2D con=+1") != NULL);
    /* CSV 转义与单表头校验 */
    assert(strstr(g_flog_mock.csv_buf, "\"Hasselblad, \"\"X2D\"\"\"") != NULL);
    const char *first_hdr = strstr(g_flog_mock.csv_buf, "file,path,slot,");
    assert(first_hdr != NULL);
    assert(strstr(first_hdr + 10, "file,path,slot,") == NULL);

    /* 4. B 盘路径与严格 8.3 短名验证：统一写入 ZVP/LOGS/FLOG.CSV */
    g_flog_mock.fat32_strict = true;
    zvp_filter_log_note_photo_write("B:\\DCIM\\10461218\\DSC00468.JPG", 6);
    assert(zvp_filter_log_tick(&ctx, 2000u));
    assert(ctx.recorded_count == 3u);
    assert(ctx.failed_count == 0u);
    assert(strcmp(g_flog_mock.csv_path, "B:/ZVP/LOGS/FLOG.CSV") == 0);
    assert(strcmp(ctx.last_sd_path, "B:/ZVP/LOGS/FLOG.CSV") == 0);
    g_flog_mock.fat32_strict = false;

    /* 5. 开关持久化与复位 */
    assert(!zvp_filter_log_toggle(&ctx));
    assert(g_flog_mock.has_cfg);
    zvp_filter_log_ctx_t ctx2;
    assert(zvp_filter_log_init(&ctx2, &ops) == 0);
    assert(!ctx2.enabled);
    zvp_filter_log_note_photo_write("A:\\DCIM\\100MSDCF\\DSC03480.JPG", 6);
    assert(!zvp_filter_log_tick(&ctx2, 5000u));
    assert(ctx2.recorded_count == 0u);

    assert(zvp_filter_log_reset_factory(&ctx2) == 0);
    assert(ctx2.enabled);
    assert(!g_flog_mock.has_cfg);
    zvp_filter_log_shutdown(&ctx2);
    zvp_filter_log_shutdown(&ctx);
    printf("  [OK] test_filter_log_pipeline\n");
}
#endif /* ZVP_FEAT_FILTER_LOG */

static void test_skip_sq_mode_remap(void)
{
    zvp_input_state_t st;
    zvp_input_init(&st, ZVP_KEY_C1_DEFAULT);
    assert(!st.skip_sq_enabled);

    uint8_t fix_cat = 0xFFu;
    bool need_fixup = true;

    /* 1. 关闭状态：拍照(0) / 录像(1) / S&Q(2) 均原样透传且不做备份修正 */
    assert(zvp_input_remap_shooting_mode(false, 0u, &fix_cat, &need_fixup) == 0u);
    assert(!need_fixup);
    assert(zvp_input_remap_shooting_mode(false, 1u, &fix_cat, &need_fixup) == 1u);
    assert(!need_fixup);
    assert(zvp_input_remap_shooting_mode(false, 2u, &fix_cat, &need_fixup) == 2u);
    assert(!need_fixup);

    /* 2. Issue #115：开启状态同样透传原厂模式（1 -> 2 改写与 Backup 预写已停用） */
    zvp_input_set_skip_sq_enabled(&st, true);
    assert(st.skip_sq_enabled);

    assert(zvp_input_remap_shooting_mode(st.skip_sq_enabled, 0u, &fix_cat, &need_fixup) == 0u);
    assert(!need_fixup);

    fix_cat = 0xFFu;
    need_fixup = true;
    assert(zvp_input_remap_shooting_mode(st.skip_sq_enabled, 1u, &fix_cat, &need_fixup) == 1u);
    assert(!need_fixup);

    assert(zvp_input_remap_shooting_mode(st.skip_sq_enabled, 2u, &fix_cat, &need_fixup) == 2u);
    assert(!need_fixup);

    /* 空指针安全 */
    assert(zvp_input_remap_shooting_mode(true, 1u, NULL, NULL) == 1u);

    /* 3. Issue #115 两阶段跳过 S&Q 判定 */
    assert(zvp_input_skip_sq_should_arm(true, 1u));
    assert(!zvp_input_skip_sq_should_arm(true, 0u));
    assert(!zvp_input_skip_sq_should_arm(true, 2u));
    assert(!zvp_input_skip_sq_should_arm(false, 1u));

    assert(zvp_input_skip_sq_pending_valid(true, true, 1000u, 1000u, 1500u));
    assert(zvp_input_skip_sq_pending_valid(true, true, 1000u, 2499u, 1500u));
    assert(!zvp_input_skip_sq_pending_valid(true, true, 1000u, 2501u, 1500u));
    assert(!zvp_input_skip_sq_pending_valid(true, true, 1000u, 999u, 1500u));
    assert(!zvp_input_skip_sq_pending_valid(true, false, 1000u, 1200u, 1500u));
    assert(!zvp_input_skip_sq_pending_valid(false, true, 1000u, 1200u, 1500u));

    zvp_input_set_skip_sq_enabled(&st, false);
    assert(!st.skip_sq_enabled);
    assert(st.sq_action == ZVP_SQ_ACTION_OFF);
#if ZVP_FEAT_FILE_SHARE
    zvp_input_set_sq_action(&st, ZVP_SQ_ACTION_FILE_SHARE);
    assert(st.sq_action == ZVP_SQ_ACTION_FILE_SHARE && st.skip_sq_enabled);
    assert(zvp_input_skip_sq_should_arm(st.skip_sq_enabled, 1u));
#endif
    zvp_input_set_sq_action(&st, (zvp_sq_action_t)99);
    assert(st.sq_action == ZVP_SQ_ACTION_OFF && !st.skip_sq_enabled);
    printf("  [OK] test_skip_sq_mode_remap\n");
}

#if ZVP_FEAT_HIRES
static void test_movie_snapshot_persist_and_guard(void)
{
    /* CRC32 标准测试向量 "123456789" -> 0xCBF43926 */
    assert(zvp_movie_snap_crc32("123456789", 9u) == 0xCBF43926u);

    /* tv_sys 读取校验：仅读取成功且取值 0/1 才可信 */
    assert(!zvp_movie_sync_tv_sys_valid(-EIO, 0u));
    assert(!zvp_movie_sync_tv_sys_valid(-ENOSYS, 1u));
    assert(!zvp_movie_sync_tv_sys_valid(0, 2u));
    assert(!zvp_movie_sync_tv_sys_valid(0, 0xFFu));
    assert(zvp_movie_sync_tv_sys_valid(0, 0u));
    assert(zvp_movie_sync_tv_sys_valid(0, 1u));

    /* 制式保护：仅 NTSC 允许写入 4K30P/HD24P/HD30P 表；PAL 一律拒绝；STOCK/越界拒绝 */
    assert(zvp_movie_sync_spec_allowed(true, ZVP_MOVIE_SPEC_4K_30P));
    assert(zvp_movie_sync_spec_allowed(true, ZVP_MOVIE_SPEC_HD_24P));
    assert(zvp_movie_sync_spec_allowed(true, ZVP_MOVIE_SPEC_HD_30P));
    assert(!zvp_movie_sync_spec_allowed(true, ZVP_MOVIE_SPEC_STOCK));
    assert(!zvp_movie_sync_spec_allowed(true, (zvp_movie_spec_t)4));
    assert(!zvp_movie_sync_spec_allowed(false, ZVP_MOVIE_SPEC_4K_30P));
    assert(!zvp_movie_sync_spec_allowed(false, ZVP_MOVIE_SPEC_HD_24P));
    assert(!zvp_movie_sync_spec_allowed(false, ZVP_MOVIE_SPEC_HD_30P));

    /* OpenGate 自动切原厂 HD 所需的规格推导与 HD 档位判定 */
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_OFF, 0u) == ZVP_MOVIE_SPEC_STOCK);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_49K_150M, 0u) == ZVP_MOVIE_SPEC_4K_30P);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_HD_10B_422_150M, 0u) == ZVP_MOVIE_SPEC_HD_30P);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_HD_10B_422_150M, 4u) == ZVP_MOVIE_SPEC_HD_24P);
    assert(zvp_hires_required_movie_spec(ZVP_HIRES_MODE_HD_10B_422_150M, 5u) == ZVP_MOVIE_SPEC_HD_30P);
    assert(zvp_movie_format_is_hd(9u, 10u, 0u, false));
    assert(zvp_movie_format_is_hd(9u, 0u, 0u, true));
    assert(!zvp_movie_format_is_hd(9u, 11u, 4u, false));
    assert(!zvp_movie_format_is_hd(9u, 10u, 4u, false));

    /* 快照序列化 / 校验 / dirty 重封 */
    uint8_t vals[ZVP_MOVIE_SNAP_MAX_KEYS];
    uint8_t valid[ZVP_MOVIE_SNAP_MAX_KEYS];
    memset(vals, 0, sizeof(vals));
    memset(valid, 0, sizeof(valid));
    const uint8_t sample[6] = { 9u, 10u, 14u, 2u, 3u, 1u };
    memcpy(vals, sample, sizeof(sample));
    for (size_t i = 0u; i < sizeof(sample); ++i) {
        valid[i] = 1u;
    }

    zvp_movie_snap_disk_t snap;
    zvp_movie_snap_finalize(&snap, 6u, 0u, 1u, vals, valid);
    assert(snap.magic == ZVP_MOVIE_SNAP_MAGIC);
    assert(snap.version == (uint16_t)ZVP_MOVIE_SNAP_VERSION);
    assert(snap.count == 6u && snap.dirty == 0u && snap.tv_sys == 1u);
    assert(memcmp(snap.vals, sample, sizeof(sample)) == 0);
    assert(zvp_movie_snap_validate(&snap, sizeof(snap)));
    assert(!zvp_movie_snap_validate(&snap, sizeof(snap) - 1u));
    assert(!zvp_movie_snap_validate(&snap, sizeof(snap) + 1u));

    /* 任意数据字节损坏都应被 CRC 捕获 */
    zvp_movie_snap_disk_t bad = snap;
    bad.vals[0] ^= 0x01u;
    assert(!zvp_movie_snap_validate(&bad, sizeof(bad)));

    /* dirty 重封后 CRC 仍有效，且可跨「断电」字节级还原 */
    zvp_movie_snap_set_dirty(&snap, 1u);
    assert(snap.dirty == 1u);
    assert(zvp_movie_snap_validate(&snap, sizeof(snap)));
    uint8_t raw[sizeof(snap)];
    memcpy(raw, &snap, sizeof(raw));
    zvp_movie_snap_disk_t restored;
    memcpy(&restored, raw, sizeof(restored));
    assert(zvp_movie_snap_validate(&restored, sizeof(restored)));
    assert(restored.dirty == 1u && restored.count == 6u);
    assert(memcmp(restored.vals, sample, sizeof(sample)) == 0);

    /* 头字段非法必须拒绝 */
    bad = snap;
    bad.magic ^= 1u;
    assert(!zvp_movie_snap_validate(&bad, sizeof(bad)));
    bad = snap;
    bad.version = 2u;
    assert(!zvp_movie_snap_validate(&bad, sizeof(bad)));
    bad = snap;
    bad.count = 0u;
    assert(!zvp_movie_snap_validate(&bad, sizeof(bad)));
    bad = snap;
    bad.count = ZVP_MOVIE_SNAP_MAX_KEYS + 1u;
    assert(!zvp_movie_snap_validate(&bad, sizeof(bad)));
    bad = snap;
    bad.crc32 ^= 1u;
    assert(!zvp_movie_snap_validate(&bad, sizeof(bad)));

    printf("  [OK] test_movie_snapshot_persist_and_guard\n");
}
#endif /* ZVP_FEAT_HIRES */

#if ZVP_ENABLE_RAW14_PATCH
typedef struct raw14_mock_region {
    uint32_t pa;
    uint32_t len;
    uint8_t  data[0x460];
} raw14_mock_region_t;

static raw14_mock_region_t s_raw14_mock[16];
static uint32_t s_raw14_mock_cnt = 0u;
static uint32_t s_raw14_mock_writes = 0u;

static void raw14_mock_put_le32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static raw14_mock_region_t *raw14_mock_add(uint32_t pa, uint32_t len)
{
    assert(s_raw14_mock_cnt < 16u);
    assert(len <= sizeof(s_raw14_mock[0].data));
    raw14_mock_region_t *r = &s_raw14_mock[s_raw14_mock_cnt++];
    memset(r, 0, sizeof(*r));
    r->pa = pa;
    r->len = len;
    return r;
}

static int raw14_mock_rd(uint32_t pa, void *out_buf, size_t len)
{
    for (uint32_t i = 0u; i < s_raw14_mock_cnt; ++i) {
        raw14_mock_region_t *r = &s_raw14_mock[i];
        if (pa >= r->pa && (pa - r->pa) + len <= r->len) {
            memcpy(out_buf, r->data + (pa - r->pa), len);
            return 0;
        }
    }
    return -1;
}

static int raw14_mock_wr(uint32_t pa, const void *buf, size_t len)
{
    for (uint32_t i = 0u; i < s_raw14_mock_cnt; ++i) {
        raw14_mock_region_t *r = &s_raw14_mock[i];
        if (pa >= r->pa && (pa - r->pa) + len <= r->len) {
            memcpy(r->data + (pa - r->pa), buf, len);
            s_raw14_mock_writes++;
            return 0;
        }
    }
    return -1;
}

static void raw14_mock_init_stock(void)
{
    s_raw14_mock_cnt = 0u;
    s_raw14_mock_writes = 0u;

    /* ORIL v4 header at PA 0x035C6000 */
    raw14_mock_region_t *hdr = raw14_mock_add(0x035C6000u, 0xC0u);
    raw14_mock_put_le32(hdr->data + 0x00u, 0xEA00000Au);
    raw14_mock_put_le32(hdr->data + 0x04u, 0x4C49524Fu);
    raw14_mock_put_le32(hdr->data + 0x08u, 0x00000004u);
    raw14_mock_put_le32(hdr->data + 0xB8u, 0x64560700u);
    raw14_mock_put_le32(hdr->data + 0xBCu, 0x000D7A20u);

    /* Object at VA 0x6426B384 (PA 0x0426B384) -> acc at VA 0x64300000 -> entries at VA 0x64310000 */
    raw14_mock_region_t *obj = raw14_mock_add(0x0426B384u, 0x440u);
    raw14_mock_put_le32(obj->data + 0x000u, 0x64588E88u);
    raw14_mock_put_le32(obj->data + 0x284u, 0x64300000u);

    raw14_mock_region_t *acc = raw14_mock_add(0x04300000u, 0x18u);
    raw14_mock_put_le32(acc->data + 0x04u, 23u);
    raw14_mock_put_le32(acc->data + 0x10u, 0x64310000u);

    raw14_mock_region_t *sgc = raw14_mock_add(0x04310000u + 2u * 0x30u, 0x30u);
    sgc->data[0x1Bu] = 0x0Cu;

    /* src_idx2 at VA 0x63E779A8 (PA 0x03E779A8) */
    raw14_mock_region_t *src = raw14_mock_add(0x03E779A8u, 0x20u);
    src->data[0x15u] = 0x0Cu;

    /* Code region covering 0x6390B26C..0x6390B400 (PA 0x0390B26C) */
    raw14_mock_region_t *code = raw14_mock_add(0x0390B26Cu, 0x1A0u);
    static const uint8_t k_silent_stock[36] = {
        0x01, 0x9B, 0xC4, 0xF8, 0x04, 0x35, 0x09, 0x4B, 0xEB, 0x58, 0x93, 0xF8,
        0x86, 0x30, 0x0B, 0xB1, 0xC4, 0xF8, 0x04, 0x35, 0xD4, 0xF8, 0x04, 0x05,
        0xC4, 0xF7, 0x14, 0xFB, 0xC4, 0xF8, 0x88, 0x07, 0x3E, 0xBD, 0x00, 0xBF
    };
    static const uint8_t k_348_stock[4] = { 0xC4, 0xF8, 0xD0, 0x39 };
    static const uint8_t k_366_stock[8] = { 0x68, 0x23, 0x02, 0xE0, 0x01, 0x23, 0x00, 0xE0 };
    static const uint8_t k_3a6_stock[8] = { 0x01, 0x23, 0xC4, 0xF8, 0xD0, 0x39, 0x70, 0xBD };
    static const uint8_t k_3c6_stock[2] = { 0x36, 0xD1 };
    static const uint8_t k_3d0_stock[24] = {
        0x9D, 0x42, 0x30, 0xD0, 0x9F, 0xF6, 0x20, 0xFC,
        0x29, 0x46, 0x1F, 0xF0, 0x21, 0xF1, 0x00, 0x28,
        0x29, 0xD0, 0x28, 0x46, 0xC4, 0xF8, 0x04, 0x55
    };
    memcpy(code->data + (0x6390B26Cu - 0x6390B26Cu), k_silent_stock, sizeof(k_silent_stock));
    memcpy(code->data + (0x6390B348u - 0x6390B26Cu), k_348_stock, sizeof(k_348_stock));
    memcpy(code->data + (0x6390B366u - 0x6390B26Cu), k_366_stock, sizeof(k_366_stock));
    memcpy(code->data + (0x6390B3A6u - 0x6390B26Cu), k_3a6_stock, sizeof(k_3a6_stock));
    memcpy(code->data + (0x6390B3C6u - 0x6390B26Cu), k_3c6_stock, sizeof(k_3c6_stock));
    memcpy(code->data + (0x6390B3D0u - 0x6390B26Cu), k_3d0_stock, sizeof(k_3d0_stock));

    zvp_raw14_patch_set_test_ops(raw14_mock_rd, raw14_mock_wr);
}

static void test_raw14_patch_guards_and_legacy_restore(void)
{
    /* 1. 默认值必须关闭且静音固定 12-bit (Issue #116) */
    zvp_raw14_config_t cfg;
    zvp_raw14_patch_defaults(&cfg);
    assert(cfg.enabled == 0u);
    assert(cfg.mech_single == 1u && cfg.mech_burst == 1u && cfg.mech_bracket == 1u);
    assert(cfg.silent_single == 0u && cfg.silent_burst == 0u && cfg.silent_bracket == 0u);

    /* 2. sanitize 强制拦截静音 14-bit */
    cfg.enabled = 3u;
    cfg.silent_single = 1u;
    cfg.silent_burst = 1u;
    cfg.silent_bracket = 1u;
    zvp_raw14_patch_sanitize(&cfg);
    assert(cfg.enabled == 1u);
    assert(cfg.silent_single == 0u && cfg.silent_burst == 0u && cfg.silent_bracket == 0u);

    /* 3. 开启补丁：仅修改机械 idx2/路径 A/路径 B(r5==0x68 守卫)，严禁改动 0x6390b3c6 与静音位点 */
    raw14_mock_init_stock();
    assert(zvp_raw14_patch_apply(&cfg));
    assert(zvp_raw14_patch_is_applied());

    uint8_t b3c6[2] = { 0 };
    assert(raw14_mock_rd(0x0390B3C6u, b3c6, 2u) == 0);
    assert(b3c6[0] == 0x36u && b3c6[1] == 0xD1u); /* 绝不能被改成 0xEE 0xE7 */

    uint8_t b3d0[24] = { 0 };
    assert(raw14_mock_rd(0x0390B3D0u, b3d0, 24u) == 0);
    assert(b3d0[18] == 0x68u && b3d0[19] == 0x2Du); /* cmp r5, #0x68 */
    assert(b3d0[20] == 0xDFu && b3d0[21] == 0xD0u); /* beq.n 0x6390b3a6 */

    uint8_t silent_cur[36] = { 0 };
    assert(raw14_mock_rd(0x0390B26Cu, silent_cur, 36u) == 0);
    assert(silent_cur[6] == 0x09u && silent_cur[7] == 0x4Bu); /* 静音位点保持原厂 */

    uint8_t enob = 0u;
    assert(raw14_mock_rd(0x03E779A8u + 0x15u, &enob, 1u) == 0 && enob == 0x0Eu);

    /* 4. 恢复原厂字节 */
    assert(zvp_raw14_patch_restore());
    assert(!zvp_raw14_patch_is_applied());
    assert(raw14_mock_rd(0x03E779A8u + 0x15u, &enob, 1u) == 0 && enob == 0x0Cu);
    assert(raw14_mock_rd(0x0390B3D0u, b3d0, 24u) == 0);
    assert(b3d0[0] == 0x9Du && b3d0[1] == 0x42u);

    /* 5. 兼容旧版 v1.0.7 已污染的 RAM（0x6390b3c6=EE E7, 0x6390b3e2=C4 F8 04 55 DE E7, 静音钩子）并自动修复 */
    static const uint8_t k_old_3c6[2] = { 0xEE, 0xE7 };
    static const uint8_t k_old_3e2[6] = { 0xC4, 0xF8, 0x04, 0x55, 0xDE, 0xE7 };
    static const uint8_t k_old_silent[36] = {
        0x01, 0x9B, 0xC4, 0xF8, 0x04, 0x35, 0x44, 0x2B, 0x01, 0xD0, 0x4E, 0x2B,
        0x02, 0xD1, 0x01, 0x23, 0xC4, 0xF8, 0xD0, 0x39, 0xD4, 0xF8, 0x04, 0x05,
        0xC4, 0xF7, 0x14, 0xFB, 0xC4, 0xF8, 0x88, 0x07, 0x3E, 0xBD, 0x00, 0xBF
    };
    assert(raw14_mock_wr(0x0390B3C6u, k_old_3c6, 2u) == 0);
    assert(raw14_mock_wr(0x0390B3E2u, k_old_3e2, 6u) == 0);
    assert(raw14_mock_wr(0x0390B26Cu, k_old_silent, 36u) == 0);

    assert(zvp_raw14_patch_apply(&cfg));
    assert(raw14_mock_rd(0x0390B3C6u, b3c6, 2u) == 0 && b3c6[0] == 0x36u && b3c6[1] == 0xD1u);
    assert(raw14_mock_rd(0x0390B26Cu, silent_cur, 36u) == 0 && silent_cur[6] == 0x09u && silent_cur[7] == 0x4Bu);

    /* 6. preflight 拦截未知字节，写前中止零写入 */
    raw14_mock_init_stock();
    const uint8_t bad[2] = { 0xAA, 0xBB };
    assert(raw14_mock_wr(0x0390B3C6u, bad, 2u) == 0);
    s_raw14_mock_writes = 0u;
    assert(!zvp_raw14_patch_apply(&cfg));
    assert(s_raw14_mock_writes == 0u);

    zvp_raw14_patch_set_test_ops(NULL, NULL);
    printf("  [OK] test_raw14_patch_guards_and_legacy_restore\n");
}
#endif /* ZVP_ENABLE_RAW14_PATCH */

#if ZVP_ENABLE_AWB_PATCH
static uint8_t  s_awb_mock_hdr[0xC0];
static uint8_t  s_awb_mock_win[38];
static uint32_t s_awb_mock_writes = 0u;
static uint32_t s_awb_mock_fail_pa = 0u;

static void awb_mock_put_le32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static int awb_mock_rd(uint32_t pa, void *out_buf, size_t len)
{
    if (pa >= 0x035C6000u && (pa - 0x035C6000u) + len <= sizeof(s_awb_mock_hdr)) {
        memcpy(out_buf, s_awb_mock_hdr + (pa - 0x035C6000u), len);
        return 0;
    }
    if (pa >= 0x03B27174u && (pa - 0x03B27174u) + len <= sizeof(s_awb_mock_win)) {
        memcpy(out_buf, s_awb_mock_win + (pa - 0x03B27174u), len);
        return 0;
    }
    return -1;
}

static int awb_mock_wr(uint32_t pa, const void *buf, size_t len)
{
    if (s_awb_mock_fail_pa != 0u && pa == s_awb_mock_fail_pa) {
        return -1;
    }
    if (pa >= 0x03B27174u && (pa - 0x03B27174u) + len <= sizeof(s_awb_mock_win)) {
        memcpy(s_awb_mock_win + (pa - 0x03B27174u), buf, len);
        s_awb_mock_writes++;
        return 0;
    }
    return -1;
}

static void awb_mock_init_stock(void)
{
    static const uint8_t k_stock[38] = {
        0x99, 0xF8, 0x21, 0x30, 0x01, 0x2B, 0x06, 0xD0, 0x02, 0x2B, 0x09, 0xD1,
        0x94, 0xF8, 0x30, 0x59,
        0x94, 0xF8, 0x32, 0xA9, 0x07, 0xE0,
        0x94, 0xF8, 0x31, 0x59,
        0x94, 0xF8, 0x33, 0xA9, 0x02, 0xE0,
        0x4F, 0xF0, 0x00, 0x0A, 0x55, 0x46
    };
    memset(s_awb_mock_hdr, 0, sizeof(s_awb_mock_hdr));
    awb_mock_put_le32(s_awb_mock_hdr + 0x00u, 0xEA00000Au);
    awb_mock_put_le32(s_awb_mock_hdr + 0x04u, 0x4C49524Fu);
    awb_mock_put_le32(s_awb_mock_hdr + 0x08u, 0x00000004u);
    awb_mock_put_le32(s_awb_mock_hdr + 0xB8u, 0x64560700u);
    awb_mock_put_le32(s_awb_mock_hdr + 0xBCu, 0x000D7A20u);
    memcpy(s_awb_mock_win, k_stock, sizeof(k_stock));
    s_awb_mock_writes = 0u;
    s_awb_mock_fail_pa = 0u;
    zvp_awb_patch_set_test_ops(awb_mock_rd, awb_mock_wr);
}

static void test_awb_patch_apply_restore_and_guards(void)
{
    /* 1. 正常开启：写入 white=+97, ambience=-1, std=+38，副参数与 sl=0 不变 */
    awb_mock_init_stock();
    assert(!zvp_awb_patch_is_applied());
    assert(zvp_awb_patch_apply());
    assert(zvp_awb_patch_is_applied());
    assert(s_awb_mock_writes == 3u);
    assert(s_awb_mock_win[12] == 0x4Fu && s_awb_mock_win[13] == 0xF0u &&
           s_awb_mock_win[14] == 0x61u && s_awb_mock_win[15] == 0x05u);
    assert(s_awb_mock_win[22] == 0x4Fu && s_awb_mock_win[23] == 0xF0u &&
           s_awb_mock_win[24] == 0xFFu && s_awb_mock_win[25] == 0x05u);
    /* 标准分支 sl=0 (0x63B27194) 原样保留，r5 (0x63B27198) 改为 movs r5, #38 */
    assert(s_awb_mock_win[32] == 0x4Fu && s_awb_mock_win[33] == 0xF0u &&
           s_awb_mock_win[34] == 0x00u && s_awb_mock_win[35] == 0x0Au);
    assert(s_awb_mock_win[36] == 38u && s_awb_mock_win[37] == 0x25u);

    /* 2. 幂等重复调用零冗余写入 */
    assert(zvp_awb_patch_apply());
    assert(s_awb_mock_writes == 3u);

    /* 2b. 切换至闪光专调 (std=+6, amb=-16, white=+89) 与暖肤 (std=-6->0xFA, amb=-20, white=+88) */
    assert(zvp_awb_patch_apply_level(ZVP_AWB_LEVEL_FLASH));
    assert(zvp_awb_patch_get_level() == ZVP_AWB_LEVEL_FLASH);
    assert(s_awb_mock_win[14] == 89u && s_awb_mock_win[24] == (uint8_t)(-16) &&
           s_awb_mock_win[36] == 6u && s_awb_mock_win[37] == 0x25u);

    assert(zvp_awb_patch_apply_level(ZVP_AWB_LEVEL_PORTRAIT));
    assert(zvp_awb_patch_get_level() == ZVP_AWB_LEVEL_PORTRAIT);
    assert(s_awb_mock_win[14] == 88u && s_awb_mock_win[24] == (uint8_t)(-20) &&
           s_awb_mock_win[36] == (uint8_t)(-6) && s_awb_mock_win[37] == 0x25u);

    /* 3. 关闭还原原厂字节 */
    assert(zvp_awb_patch_restore());
    assert(!zvp_awb_patch_is_applied());
    assert(s_awb_mock_win[12] == 0x94u && s_awb_mock_win[13] == 0xF8u &&
           s_awb_mock_win[14] == 0x30u && s_awb_mock_win[15] == 0x59u);
    assert(s_awb_mock_win[22] == 0x94u && s_awb_mock_win[23] == 0xF8u &&
           s_awb_mock_win[24] == 0x31u && s_awb_mock_win[25] == 0x59u);
    assert(s_awb_mock_win[36] == 0x55u && s_awb_mock_win[37] == 0x46u);

    /* 4. 第二位点写失败时自动回滚第一位点 */
    awb_mock_init_stock();
    s_awb_mock_fail_pa = 0x03B2718Au;
    assert(!zvp_awb_patch_apply());
    assert(!zvp_awb_patch_is_applied());
    assert(s_awb_mock_win[12] == 0x94u && s_awb_mock_win[13] == 0xF8u &&
           s_awb_mock_win[14] == 0x30u && s_awb_mock_win[15] == 0x59u);

    /* 5. 上下文锚点或 ORIL 指纹失配时拒绝写入 */
    awb_mock_init_stock();
    s_awb_mock_win[0] ^= 0xFFu;
    assert(!zvp_awb_patch_apply());
    assert(s_awb_mock_writes == 0u);

    awb_mock_init_stock();
    s_awb_mock_hdr[4] = 0x00u;
    assert(!zvp_awb_patch_apply());
    assert(s_awb_mock_writes == 0u);

    zvp_awb_patch_set_test_ops(NULL, NULL);
    printf("  [OK] test_awb_patch_apply_restore_and_guards\n");
}
#endif /* ZVP_ENABLE_AWB_PATCH */

#if ZVP_FEAT_REC_LOCK
static struct {
    bool     recording;
    bool     wb_valid;
    int      wb_mode;
    int      ael_state;
    int      awbl_state;
    bool     async_lag;
    int      set_ael_calls;
    int      last_ael_val;
    int      set_awbl_calls;
    int      last_awbl_lock;
    uint8_t  cfg_buf[64];
    size_t   cfg_len;
    bool     cfg_exists;
    int      cfg_removes;
} s_rl_mock;

static void rl_mock_reset(void)
{
    memset(&s_rl_mock, 0, sizeof(s_rl_mock));
    s_rl_mock.wb_valid = true;
    s_rl_mock.wb_mode = ZVP_RECLOCK_WB_MODE_AUTO;
    s_rl_mock.ael_state = ZVP_RECLOCK_AEL_UNLOCKED;
    s_rl_mock.awbl_state = ZVP_RECLOCK_AWBL_OFF;
    s_rl_mock.last_ael_val = -1;
    s_rl_mock.last_awbl_lock = -1;
}

static int rl_mock_read_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    (void)path;
    if (!s_rl_mock.cfg_exists || s_rl_mock.cfg_len > cap) return -ENOENT;
    memcpy(buf, s_rl_mock.cfg_buf, s_rl_mock.cfg_len);
    if (out_len) *out_len = s_rl_mock.cfg_len;
    return 0;
}

static int rl_mock_write_file(const char *dir, const char *path, const void *buf, size_t len)
{
    (void)dir; (void)path;
    if (len > sizeof(s_rl_mock.cfg_buf)) return -ENOMEM;
    memcpy(s_rl_mock.cfg_buf, buf, len);
    s_rl_mock.cfg_len = len;
    s_rl_mock.cfg_exists = true;
    return 0;
}

static int rl_mock_remove_file(const char *path)
{
    (void)path;
    s_rl_mock.cfg_exists = false;
    s_rl_mock.cfg_len = 0u;
    s_rl_mock.cfg_removes++;
    return 0;
}

static bool rl_mock_is_rec(void) { return s_rl_mock.recording; }
static bool rl_mock_read_wb(int *out_mode)
{
    if (!s_rl_mock.wb_valid) return false;
    if (out_mode) *out_mode = s_rl_mock.wb_mode;
    return true;
}
static int rl_mock_get_ael(void) { return s_rl_mock.ael_state; }
static int rl_mock_set_ael(int v)
{
    s_rl_mock.set_ael_calls++;
    s_rl_mock.last_ael_val = v;
    if (!s_rl_mock.async_lag) {
        s_rl_mock.ael_state = v;
    }
    return 0;
}
static int rl_mock_get_awbl(void) { return s_rl_mock.awbl_state; }
static int rl_mock_set_awbl(bool lock)
{
    s_rl_mock.set_awbl_calls++;
    s_rl_mock.last_awbl_lock = lock ? 1 : 0;
    if (!s_rl_mock.async_lag) {
        s_rl_mock.awbl_state = lock ? ZVP_RECLOCK_AWBL_ON : ZVP_RECLOCK_AWBL_OFF;
    }
    return 0;
}

static void test_rec_lock_state_machine_and_zoom_lever(void)
{
    rl_mock_reset();
    zvp_rec_lock_ops_t ops;
    memset(&ops, 0, sizeof(ops));
    ops.read_file         = rl_mock_read_file;
    ops.atomic_write_file = rl_mock_write_file;
    ops.remove_file       = rl_mock_remove_file;
    ops.is_recording      = rl_mock_is_rec;
    ops.read_wb_mode      = rl_mock_read_wb;
    ops.get_ael           = rl_mock_get_ael;
    ops.set_ael           = rl_mock_set_ael;
    ops.get_awbl          = rl_mock_get_awbl;
    ops.set_awbl          = rl_mock_set_awbl;

    zvp_rec_lock_ctx_t ctx;
    assert(zvp_rec_lock_init(&ctx, &ops) == 0);
    assert(ctx.mode == ZVP_REC_LOCK_OFF);
    assert(!zvp_rec_lock_is_awb_locked(&ctx));

    /* 1. 默认 OFF 时开录不触发任何锁定 */
    s_rl_mock.recording = true;
    assert(!zvp_rec_lock_tick(&ctx, 1000u, true));
    assert(s_rl_mock.set_ael_calls == 0 && s_rl_mock.set_awbl_calls == 0);
    s_rl_mock.recording = false;
    (void)zvp_rec_lock_tick(&ctx, 1100u, true);

    /* 2. 4 档循环与持久化回读 */
    assert(zvp_rec_lock_cycle_mode(&ctx, 1200u) == ZVP_REC_LOCK_AWB);
    assert(zvp_rec_lock_cycle_mode(&ctx, 1210u) == ZVP_REC_LOCK_AE);
    assert(zvp_rec_lock_cycle_mode(&ctx, 1220u) == ZVP_REC_LOCK_BOTH);
    assert(s_rl_mock.cfg_exists);

    zvp_rec_lock_ctx_t reloaded;
    assert(zvp_rec_lock_init(&reloaded, &ops) == 0);
    assert(reloaded.mode == ZVP_REC_LOCK_BOTH);

    /* 3. BOTH 模式：开录同步锁 AWB + AE，停录自动释放 */
    s_rl_mock.recording = true;
    assert(zvp_rec_lock_tick(&reloaded, 2000u, true));
    assert(s_rl_mock.set_ael_calls == 1 && s_rl_mock.last_ael_val == ZVP_RECLOCK_AEL_LOCKED_NORMAL);
    assert(s_rl_mock.set_awbl_calls == 1 && s_rl_mock.last_awbl_lock == 1);
    assert(zvp_rec_lock_is_awb_locked(&reloaded));

    s_rl_mock.recording = false;
    assert(zvp_rec_lock_tick(&reloaded, 2500u, true));
    assert(s_rl_mock.set_ael_calls == 2 && s_rl_mock.last_ael_val == ZVP_RECLOCK_AEL_UNLOCKED);
    assert(s_rl_mock.set_awbl_calls == 2 && s_rl_mock.last_awbl_lock == 0);
    assert(!zvp_rec_lock_is_awb_locked(&reloaded));

    /* 4. 非 AWB 模式（手动色温）跳过 AWB Lock，仅锁 AE */
    s_rl_mock.wb_mode = 5;
    s_rl_mock.recording = true;
    assert(!zvp_rec_lock_tick(&reloaded, 5000u, true));
    assert(s_rl_mock.set_ael_calls == 3 && s_rl_mock.last_ael_val == ZVP_RECLOCK_AEL_LOCKED_NORMAL);
    assert(s_rl_mock.set_awbl_calls == 2); /* 未新增 AWB 锁 */
    assert(!zvp_rec_lock_is_awb_locked(&reloaded));
    s_rl_mock.recording = false;
    (void)zvp_rec_lock_tick(&reloaded, 5300u, true);
    assert(s_rl_mock.set_ael_calls == 4 && s_rl_mock.last_ael_val == ZVP_RECLOCK_AEL_UNLOCKED);
    s_rl_mock.wb_mode = ZVP_RECLOCK_WB_MODE_AUTO;

    /* 5. 用户手动已锁 AE / 手动 AWB 锁：录像停录不得越权解锁 */
    s_rl_mock.ael_state = ZVP_RECLOCK_AEL_LOCKED_NORMAL; /* 用户已手动 AEL */
    assert(zvp_rec_lock_toggle_manual_awb(&reloaded, 8000u) == 1);
    assert(zvp_rec_lock_is_awb_locked(&reloaded));
    int ael_before = s_rl_mock.set_ael_calls;
    int awb_before = s_rl_mock.set_awbl_calls;
    s_rl_mock.recording = true;
    (void)zvp_rec_lock_tick(&reloaded, 8200u, true);
    assert(s_rl_mock.set_ael_calls == ael_before);
    assert(s_rl_mock.set_awbl_calls == awb_before);
    s_rl_mock.recording = false;
    (void)zvp_rec_lock_tick(&reloaded, 8600u, true);
    assert(s_rl_mock.set_ael_calls == ael_before); /* 未越权解用户 AEL */
    assert(s_rl_mock.set_awbl_calls == awb_before); /* 保留手动 AWB 锁 */
    assert(zvp_rec_lock_is_awb_locked(&reloaded));
    /* 手动再次切换解锁 */
    assert(zvp_rec_lock_toggle_manual_awb(&reloaded, 9000u) == 0);
    assert(!zvp_rec_lock_is_awb_locked(&reloaded));
    s_rl_mock.ael_state = ZVP_RECLOCK_AEL_UNLOCKED;

    /* 6. 停录 <1200ms 宽限期内快速重录：即便模型缓存尚未刷新（停在 0 / 2），仍须再次加锁 */
    s_rl_mock.async_lag = true;
    s_rl_mock.ael_state = ZVP_RECLOCK_AEL_UNLOCKED;
    s_rl_mock.awbl_state = ZVP_RECLOCK_AWBL_OFF;
    s_rl_mock.recording = true;
    (void)zvp_rec_lock_tick(&reloaded, 12000u, true);
    /* 模拟异步刷新滞后：停录后缓存停在锁态 */
    s_rl_mock.ael_state = ZVP_RECLOCK_AEL_LOCKED_NORMAL;
    s_rl_mock.awbl_state = ZVP_RECLOCK_AWBL_ON;
    s_rl_mock.recording = false;
    (void)zvp_rec_lock_tick(&reloaded, 12500u, true);
    int ael_after_stop = s_rl_mock.set_ael_calls;
    int awb_after_stop = s_rl_mock.set_awbl_calls;
    /* 400ms 后立刻重录（宽限期内） */
    s_rl_mock.recording = true;
    (void)zvp_rec_lock_tick(&reloaded, 12900u, true);
    assert(s_rl_mock.set_ael_calls == ael_after_stop + 1 &&
           s_rl_mock.last_ael_val == ZVP_RECLOCK_AEL_LOCKED_NORMAL);
    assert(s_rl_mock.set_awbl_calls == awb_after_stop + 1 &&
           s_rl_mock.last_awbl_lock == 1);
    s_rl_mock.async_lag = false;

    /* 7. 休眠静默 release_all 与安全复位 reset_factory 彻底释放并删配置 */
    assert(zvp_rec_lock_toggle_manual_awb(&reloaded, 13000u) == 0); /* 解当前录像/手动 AWB 锁 */
    assert(zvp_rec_lock_toggle_manual_awb(&reloaded, 13100u) == 1); /* 重新手动加锁 */
    assert(zvp_rec_lock_reset_factory(&reloaded, 13200u) == 0);
    assert(reloaded.mode == ZVP_REC_LOCK_OFF);
    assert(!zvp_rec_lock_is_awb_locked(&reloaded));
    assert(!s_rl_mock.cfg_exists && s_rl_mock.cfg_removes >= 1);

#if ZVP_FEAT_ZOOM_LEVER
    /* 8. 变焦拨杆 ZVP_ZOOM_FUNC_AWB_LOCK：不占虚拟槽，按下递增原子计数并吞掉按键 */
    assert(zvp_zoom_func_selectable(ZVP_ZOOM_FUNC_AWB_LOCK));
    zvp_zoom_slot_plan_t plan;
    zvp_zoom_build_slot_plan(ZVP_ZOOM_FUNC_AWB_LOCK, ZVP_ZOOM_FUNC_STOCK, &plan);
    assert(plan.vslot_used == 0u && plan.w_keycode == 0u && plan.t_keycode == 0u);

    zvp_input_state_t ist;
    zvp_input_init(&ist, ZVP_KEY_C1_DEFAULT);
    zvp_input_set_zoom_map(&ist, ZVP_ZOOM_FUNC_AWB_LOCK, ZVP_ZOOM_FUNC_STOCK);
    assert(ist.awb_lock_toggle_seq == 0u);
    uint32_t act_p = zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, true, 14000u);
    assert(act_p == ZVP_ACT_CONSUME_SYS);
    assert(ist.awb_lock_toggle_seq == 1u);
    uint32_t act_r = zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, false, 14050u);
    assert(act_r == ZVP_ACT_CONSUME_SYS);
    assert(ist.awb_lock_toggle_seq == 1u);

    /* 9. 变焦拨杆 ZVP_ZOOM_FUNC_FILE_SHARE：不占虚拟槽，按下递增原子计数并吞掉按键 */
    assert(zvp_zoom_func_selectable(ZVP_ZOOM_FUNC_FILE_SHARE));
    zvp_zoom_build_slot_plan(ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_FILE_SHARE, &plan);
    assert(plan.vslot_used == 0u && plan.w_keycode == 0u && plan.t_keycode == 0u);
    zvp_input_set_zoom_map(&ist, ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_FILE_SHARE);
    assert(ist.share_toggle_seq == 0u);
    assert(zvp_input_process_key(&ist, ZVP_KEY_ZOOM_T, true, 15000u) == ZVP_ACT_CONSUME_SYS);
    assert(ist.share_toggle_seq == 1u);
    assert(zvp_input_process_key(&ist, ZVP_KEY_ZOOM_T, false, 15050u) == ZVP_ACT_CONSUME_SYS);
    assert(ist.share_toggle_seq == 1u);

    /* 10. A-B Programmable Rack Focus: Zoom Lever toggle + pure closed-loop step logic */
    assert(zvp_zoom_func_selectable(ZVP_ZOOM_FUNC_RACK_AB));
    assert(zvp_zoom_is_focus_func(ZVP_ZOOM_FUNC_RACK_AB));
    zvp_zoom_build_slot_plan(ZVP_ZOOM_FUNC_RACK_AB, ZVP_ZOOM_FUNC_STOCK, &plan);
    assert(plan.vslot_used == 0u && plan.w_keycode == 0u);
    zvp_input_set_zoom_map(&ist, ZVP_ZOOM_FUNC_RACK_AB, ZVP_ZOOM_FUNC_STOCK);
    assert(ist.zoom_rack_toggle_seq == 0u);
    assert(zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, true, 17000u) == ZVP_ACT_CONSUME_SYS);
    assert(ist.zoom_rack_toggle_seq == 1u);
    assert(zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, false, 17100u) == ZVP_ACT_CONSUME_SYS);
    assert(ist.zoom_rack_toggle_seq == 1u);

    uint8_t rdir = 0u;
    int rspd = -1;
    assert(zvp_rack_step_gap_ms(0u) == 280u);
    assert(zvp_rack_step_gap_ms(1u) == 190u);
    assert(zvp_rack_step_gap_ms(2u) == 130u);
    assert(zvp_rack_step_gap_ms(3u) == 85u);
    assert(zvp_rack_step_gap_ms(4u) == 55u);
    assert(zvp_rack_eval_step(0, 500, 500, 4u, &rdir, &rspd) == -1);
    assert(zvp_rack_eval_step(1500, 500, 500, 4u, &rdir, &rspd) == 0);
    assert(rdir == 1u && rspd == 3);
    assert(zvp_rack_eval_step(1500, 1460, 500, 4u, &rdir, &rspd) == 0);
    assert(rdir == 1u && rspd == 3);
    assert(zvp_rack_eval_step(1500, 1485, 500, 4u, &rdir, &rspd) == 1);
    assert(zvp_rack_eval_step(1500, 1600, 500, 4u, &rdir, &rspd) == 1);
    assert(zvp_rack_eval_step(500, 1500, 1500, 2u, &rdir, &rspd) == 0);
    assert(rdir == 2u && rspd == 3);
    assert(zvp_rack_eval_step(500, 505, 1500, 2u, &rdir, &rspd) == 1);
    assert(zvp_rack_eval_step(65536000, 2000, 500, 4u, &rdir, &rspd) == 0);
    assert(rdir == 1u);
    assert(zvp_rack_eval_step(65536000, 65536000, 500, 4u, &rdir, &rspd) == 1);
    assert(zvp_rack_eval_step(800, 65536000, 65536000, 2u, &rdir, &rspd) == 0);
    assert(rdir == 2u);
#endif

    printf("  [OK] test_rec_lock_state_machine_and_zoom_lever\n");
}
#endif /* ZVP_FEAT_REC_LOCK */

static void test_fsys_fat32_83_helpers(void)
{
    /* 1. 合法 8.3 段 */
    assert(zvp_fsys_is_valid_83_segment("CANON.WAV"));
    assert(zvp_fsys_is_valid_83_segment("DE046869.JPG"));
    assert(zvp_fsys_is_valid_83_segment("D0468_01.JPG"));
    assert(zvp_fsys_is_valid_83_segment("FLOG.CSV"));
    assert(zvp_fsys_is_valid_83_segment("C0036.JSN"));
    assert(zvp_fsys_is_valid_83_segment("ZVP_AR~1.ZPL"));
    assert(zvp_fsys_is_valid_83_segment("DOUBLE"));

    /* 2. 非法（超 8.3 / 空 / 多点 / 空格 / 非法字符） */
    assert(!zvp_fsys_is_valid_83_segment(NULL));
    assert(!zvp_fsys_is_valid_83_segment(""));
    assert(!zvp_fsys_is_valid_83_segment(".hidden"));
    assert(!zvp_fsys_is_valid_83_segment("DE_0468_0469.JPG"));
    assert(!zvp_fsys_is_valid_83_segment("filter_log.csv"));
    assert(!zvp_fsys_is_valid_83_segment("zvp_arri10.zplook"));
    assert(!zvp_fsys_is_valid_83_segment("C0036.JSON"));
    assert(!zvp_fsys_is_valid_83_segment("a.b.c"));
    assert(!zvp_fsys_is_valid_83_segment("bad name.jpg"));
    assert(!zvp_fsys_is_valid_83_segment("trail."));

    /* 3. find_info + 0x4A2 提取 FAT 8.3 SFN */
    uint8_t fi[2088];
    memset(fi, 0, sizeof(fi));
    memcpy(fi + ZVP_FSYS_FIND_INFO_SFN_OFF, "ZVP_AR~1.ZPL", 12u);
    char sfn[16];
    assert(zvp_fsys_extract_find_info_sfn(fi, sfn, sizeof(sfn)));
    assert(strcmp(sfn, "ZVP_AR~1.ZPL") == 0);

    /* 非法 SFN（全零或超长无合法结构）必须拒绝 */
    memset(fi, 0, sizeof(fi));
    assert(!zvp_fsys_extract_find_info_sfn(fi, sfn, sizeof(sfn)));
    memcpy(fi + ZVP_FSYS_FIND_INFO_SFN_OFF, "bad name.jpg", 12u);
    assert(!zvp_fsys_extract_find_info_sfn(fi, sfn, sizeof(sfn)));

    printf("  [OK] test_fsys_fat32_83_helpers\n");
}

int main(void)
{
    test_gate_logic();
    test_fsys_fat32_83_helpers();
#if ZVP_FEAT_WIFI5G
    test_wifi5g_cn_lazy_patch_and_recovery();
    test_wifi5g_byte_mismatch_guard();
    test_wifi5g_dirty_backup_self_heal();
#endif
    test_input_c1_and_flip();
    test_skip_sq_mode_remap();
#if ZVP_FEAT_HIRES
    test_movie_snapshot_persist_and_guard();
#endif
#if ZVP_ENABLE_RAW14_PATCH
    test_raw14_patch_guards_and_legacy_restore();
#endif
#if ZVP_ENABLE_AWB_PATCH
    test_awb_patch_apply_restore_and_guards();
#endif
    test_mini_widget_touch_isolation();
#if ZVP_FEAT_SOUND
    test_sound_wav_and_f0_conversion();
#endif
    test_full_recovery_callback();
    test_recovery_post_success_cleanup();
    test_boot_guard_and_backup_rollback();
#if ZVP_FEAT_ASPECT
    test_aspect_ratio_layout_and_state();
#endif
#if ZVP_FEAT_LUT
    test_lut_core_and_bundle();
    test_lut_param_bounds_and_set_value();
    test_lut_grain_soft_and_v2_migration();
    test_lut_favorites_and_v3_migration();
    test_lut_dyn_chroma_compensation();
    test_lut_negative_contrast_curve();
    test_lut_strength_blend_coef8_sat_wb_split_v4_migration();
    test_lut_p0_color_engine_upgrades();
    test_lut_p1_orthogonality_and_adaptive_dyn_coef();
    test_lut_v3_real_presets_and_iy3_guard();
#endif
#if ZVP_FEAT_NATIVE_TOUCH
    test_menu_touch_logic();
    test_menu_touch_top_layer();
    test_menu_touch_pb_visible();
#endif
#if ZVP_FEAT_COLOR_CAL
    test_color_cal_logic();
    test_color_cal_source_templates();
    test_color_cal_multi_brightness();
    test_color_cal_sunny_persistence();
    test_color_cal_boot_reapply();
    test_color_cal_monitor_lut_slog();
    test_color_cal_falsecolor();
#endif
#if ZVP_FEAT_SOUND || ZVP_FEAT_FOCUS_BRACKET || ZVP_FEAT_FILM_BRACKET
    test_osal_exposure_pkt_parser_shared();
#endif
#if ZVP_FEAT_SOUND
    test_shutter_burst_exposure_logic();
#endif
#if ZVP_FEAT_PALETTE
    test_palette_and_multi_float_touch();
#endif
    test_fn_long_press_palette_and_short_replay();
    test_full_reset_completeness();
#if ZVP_FEAT_ZOOM_LEVER
    test_zoom_lever_remap();
    test_mode_dial_lever_edges();
    test_mode_dial_arming_keeps_inflight_zoom_route();
#endif
#if ZVP_FEAT_LUT
    test_lut_drawer_swipe_gates_and_keys();
#endif
#if ZVP_FEAT_HIRES
    test_hires_49k_oversample_and_guards();
    test_hires_writer_container_hook();
    test_opengate_32_modes_and_guards();
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    test_safety_shutter_logic();
#endif
#if ZVP_FEAT_FOCUS_BRACKET
    test_focus_bracketing_logic();
    test_focus_bracket_release_after_exposure();
    test_focus_bracket_preset_points();
    test_focus_bracket_preset_add_af_switch();
    test_focus_bracket_auto_bracket();
#endif
#if ZVP_FEAT_FILM_BRACKET
    test_film_bracket_temp_slot_zero_flash_wear();
    test_film_bracket_three_shot_cycle_and_rearm();
    test_film_bracket_two_shot_mode();
    test_film_bracket_cancel_playback_recording();
    test_film_bracket_timeouts_and_faults();
    test_film_bracket_mutex_and_config();
#endif
#if ZVP_FEAT_DOUBLE_EXP
    test_dexp_blend_math();
    test_dexp_ghost_orientation_and_alpha();
    test_dexp_jpeg_roundtrip_and_exif();
    test_dexp_state_machine_and_fallback();
    test_dexp_uyvy_blend_and_preview();
#endif
#if ZVP_FEAT_PB_FOCUS
    test_pb_focus_makernote();
    test_pb_focus_display_deg();
    test_pb_focus_default_frame_swap();
    test_pb_focus_enabled_gate();
    test_pb_focus_prefs_default();
    test_pb_focus_live_rot_index();
    test_pb_focus_bare_ifd_makernote();
    test_pb_focus_path_filters_and_companion_raw();
    test_pb_focus_reopen_skip_and_remove_quiet();
#endif
    test_zoom_bk_dirty_mask_and_movie_key_protection();
#if ZVP_FEAT_POSE_GUIDE
    test_pose_rle_roundtrip_and_crc();
    test_pose_render_colors_alphas_mirror_portrait_outline();
    test_pose_jpg_auto_extract_and_sd_loading();
    test_pose_memory_lifecycle_mutex_and_zoom_lever();
    test_pose_multi_angle_groups();
    test_pose_sd_bundle_ram_cache_zero_io();
    test_pose_v2_gravity_rocker_and_fade();
#endif
#if ZVP_FEAT_FILTER_LOG
    test_filter_log_pipeline();
#endif
#if ZVP_FEAT_REC_LOCK
    test_rec_lock_state_machine_and_zoom_lever();
#endif
#if ZVP_FEAT_FILE_SHARE
    {
        /* 文件共享纯逻辑 + 传输优化辅助全量单元测试 */
        zvp_share_ctx_t sh;
        zvp_share_init(&sh, NULL);
        assert(sh.state == ZVP_SHARE_OFF);
        assert(sh.cfg.http_port == ZVP_SHARE_DEFAULT_HTTP_PORT);
        assert(zvp_share_is_valid_channel(36u) && zvp_share_channel_to_freq(149u) == 5745u);
        assert(zvp_share_cycle_channel(149u, 1) == 153u);

        /* wpa_cli scan_results 解析：去重保最强、降序排列、忽略隐藏 SSID */
        const char *scan_txt =
            "bssid / frequency / signal level / flags / ssid\n"
            "aa:bb:cc:dd:ee:01\t2412\t-68\t[WPA2-PSK-CCMP][ESS]\tHomeNet\n"
            "aa:bb:cc:dd:ee:02\t5745\t-42\t[WPA2-PSK-CCMP][ESS]\tHomeNet\n"
            "aa:bb:cc:dd:ee:03\t5180\t-55\t[ESS]\tCafeFree\n"
            "aa:bb:cc:dd:ee:04\t2437\t-30\t[WPA2-PSK-CCMP][ESS]\t\\x00\\x00\n";
        zvp_share_ap_item_t aps[8];
        uint32_t ap_n = zvp_share_parse_scan_results(scan_txt, aps, 8u);
        assert(ap_n == 2u);
        assert(strcmp(aps[0].ssid, "HomeNet") == 0 && aps[0].rssi == -42 && aps[0].freq == 5745u && aps[0].secured == 1u);
        assert(strcmp(aps[1].ssid, "CafeFree") == 0 && aps[1].rssi == -55 && aps[1].secured == 0u);

        /* 超过 max_items 时：前 16 条弱 2.4G 不应挤掉第 17 条强 5G 热点 */
        {
            char big_scan[2048];
            size_t pos = (size_t)snprintf(big_scan, sizeof(big_scan),
                                          "bssid / frequency / signal level / flags / ssid\n");
            for (int i = 0; i < 16; ++i) {
                pos += (size_t)snprintf(big_scan + pos, sizeof(big_scan) - pos,
                                        "00:11:22:33:44:%02x\t2412\t-%d\t[WPA2-PSK-CCMP][ESS]\tWeak24G_%02d\n",
                                        i, 70 + i, i);
            }
            (void)snprintf(big_scan + pos, sizeof(big_scan) - pos,
                           "00:11:22:33:44:ff\t5745\t-38\t[WPA2-PSK-CCMP][ESS]\tTarget5G\n");
            zvp_share_ap_item_t top16[16];
            uint32_t tn = zvp_share_parse_scan_results(big_scan, top16, 16u);
            assert(tn == 16u);
            assert(strcmp(top16[0].ssid, "Target5G") == 0 && top16[0].freq == 5745u && top16[0].rssi == -38);
        }

        /* 兼容解析 zvp_wifi.conf (ssid=/psk=) */
        const char *wconf = "mode=sta\nssid=\"Studio5G\"\npsk=secret1234\n";
        char wssid[33] = { 0 }, wpass[65] = { 0 };
        assert(zvp_share_parse_wifi_conf_text(wconf, strlen(wconf), wssid, sizeof(wssid), wpass, sizeof(wpass)));
        assert(strcmp(wssid, "Studio5G") == 0 && strcmp(wpass, "secret1234") == 0);

        /* INI 序列化与解析往返 */
        sh.cfg.wifi_mode = ZVP_SHARE_WIFI_STA;
        snprintf(sh.cfg.sta_ssid, sizeof(sh.cfg.sta_ssid), "StudioWiFi");
        snprintf(sh.cfg.ftp_url, sizeof(sh.cfg.ftp_url), "ftp://192.168.1.9:2121");
        snprintf(sh.cfg.ftp_remote_dir, sizeof(sh.cfg.ftp_remote_dir), "dcim/out");
        sh.cfg.ftp_enabled = 1u;
        sh.cfg.ftp_auto_push = 1u;
        sh.cfg.ftp_include_raw = 0u;
        sh.cfg.auto_start = 1u;
        char ini[1024];
        size_t ilen = 0u;
        assert(zvp_share_config_format_ini(&sh.cfg, ini, sizeof(ini), &ilen) == 0 && ilen > 0u);
        assert(strstr(ini, "auto_start=1\n") != NULL);
        zvp_share_config_t parsed;
        zvp_share_config_set_defaults(&parsed);
        assert(parsed.auto_start == 0u);
        assert(zvp_share_config_parse_ini(&parsed, ini, ilen) == 0);
        assert(parsed.wifi_mode == ZVP_SHARE_WIFI_STA);
        assert(strcmp(parsed.sta_ssid, "StudioWiFi") == 0);
        assert(parsed.ftp_auto_push == 1u && parsed.ftp_include_raw == 0u);
        assert(parsed.auto_start == 1u);

        /* toggle_auto_start 与 config JSON 往返 */
        sh.cfg.auto_start = 0u;
        assert(zvp_share_toggle_auto_start(&sh) == 0 && sh.cfg.auto_start == 1u);
        char cjson[1024] = { 0 };
        assert(zvp_share_build_config_json(&sh, cjson, sizeof(cjson)) > 0u);
        assert(strstr(cjson, "\"auto_start\":1") != NULL);
        assert(zvp_share_apply_config_json(&sh, "{\"auto_start\":0}", 16u) == 0);
        assert(sh.cfg.auto_start == 0u);
        assert(zvp_share_apply_config_json(&sh, "{\"auto_start\":true}", 19u) == 0);
        assert(sh.cfg.auto_start == 1u);

        /* 固定 6 位数字 PIN 的 INI 序列化/解析与非法值保护 */
        zvp_share_config_t pin_ini_cfg;
        zvp_share_config_set_defaults(&pin_ini_cfg);
        assert(pin_ini_cfg.http_pin[0] == '\0');
        snprintf(pin_ini_cfg.http_pin, sizeof(pin_ini_cfg.http_pin), "654321");
        char pin_ini[512] = { 0 };
        size_t pin_ini_len = 0u;
        assert(zvp_share_config_format_ini(&pin_ini_cfg, pin_ini, sizeof(pin_ini), &pin_ini_len) == 0);
        assert(strstr(pin_ini, "http_pin=654321\n") != NULL);
        zvp_share_config_t pin_parsed;
        zvp_share_config_set_defaults(&pin_parsed);
        assert(zvp_share_config_parse_ini(&pin_parsed, pin_ini, pin_ini_len) == 0);
        assert(strcmp(pin_parsed.http_pin, "654321") == 0);
        const char *pin_bad_ini = "http_pin=12ab56\n";
        assert(zvp_share_config_parse_ini(&pin_parsed, pin_bad_ini, strlen(pin_bad_ini)) == 0);
        assert(strcmp(pin_parsed.http_pin, "654321") == 0);

        /* FTP 过滤与 URL 构造 */
        assert(zvp_share_ftp_should_push_kind(&parsed, ZVP_MEDIA_JPG));
        assert(!zvp_share_ftp_should_push_kind(&parsed, ZVP_MEDIA_ARW));
        char ftp_url[256];
        assert(zvp_share_build_ftp_url(&parsed, "DSC0001.JPG", ftp_url, sizeof(ftp_url)) == 0);
        assert(strcmp(ftp_url, "ftp://192.168.1.9:2121/dcim/out/DSC0001.JPG") == 0);

        /* Range 解析（含越界拒绝 -> 416） */
        uint64_t rs = 0u, re = 0u;
        assert(zvp_share_parse_range("bytes=0-99", 1000u, &rs, &re) && rs == 0u && re == 99u);
        assert(zvp_share_parse_range("bytes=500-", 1000u, &rs, &re) && rs == 500u && re == 999u);
        assert(!zvp_share_parse_range("bytes=1200-1500", 1000u, &rs, &re));

        /* ETag 确定性指纹 */
        char e1[40], e2[40], e3[40];
        assert(zvp_share_build_etag("A:/DCIM/100MSDCF/DSC0001.JPG", 4096u, e1, sizeof(e1)) > 4u);
        assert(zvp_share_build_etag("A:/DCIM/100MSDCF/DSC0001.JPG", 4096u, e2, sizeof(e2)) > 4u);
        assert(zvp_share_build_etag("A:/DCIM/100MSDCF/DSC0001.JPG", 4097u, e3, sizeof(e3)) > 4u);
        assert(strcmp(e1, e2) == 0 && strcmp(e1, e3) != 0);

        /* 综合状态 JSON */
        snprintf(sh.active_ip, sizeof(sh.active_ip), "192.168.43.1");
        char jbuf[512];
        size_t sj = zvp_share_build_status_json(&sh, jbuf, sizeof(jbuf));
        assert(sj > 0u && strstr(jbuf, "\"http_kbps\":") != NULL);
        assert(strstr(jbuf, "\"ftp_enabled\":1") != NULL);

        /* Issue #145: 超过 512 文件不截断 + FAT 日期解码 + 按拍摄日期倒序混排与日期过滤 */
        {
            zvp_share_media_item_t dt_it;
            memset(&dt_it, 0, sizeof(dt_it));
            /* 2026-12-22 14:30:10 -> fat_date=((46<<9)|(12<<5)|22), fat_time=((14<<11)|(30<<5)|5) */
            uint16_t fdate = (uint16_t)(((2026u - 1980u) << 9) | (12u << 5) | 22u);
            uint16_t ftime = (uint16_t)((14u << 11) | (30u << 5) | 5u);
            assert(zvp_share_decode_fat_datetime(fdate, ftime, &dt_it));
            assert(dt_it.year == 2026u && dt_it.month == 12u && dt_it.day == 22u);
            assert(dt_it.hour == 14u && dt_it.min == 30u && dt_it.sec == 10u);
            assert(!zvp_share_decode_fat_datetime(0u, 0u, &dt_it));
            assert(!zvp_share_decode_fat_datetime(0xFFFFu, 0u, &dt_it));

            zvp_share_media_vec_t vec = { NULL, 0u, 0u };
            for (uint32_t i = 0u; i < 600u; ++i) {
                zvp_share_media_item_t mi;
                memset(&mi, 0, sizeof(mi));
                snprintf(mi.path, sizeof(mi.path), "A:/DCIM/100MSDCF/DSC%05u.JPG", (unsigned)i);
                snprintf(mi.name, sizeof(mi.name), "DSC%05u.JPG", (unsigned)i);
                snprintf(mi.folder, sizeof(mi.folder), "100MSDCF");
                mi.kind = ZVP_MEDIA_JPG;
                mi.size_bytes = 1024u + i;
                mi.year = 2026u;
                mi.month = 12u;
                mi.day = (i < 300u) ? 20u : 21u;
                mi.hour = 10u;
                mi.min = (uint8_t)(i % 60u);
                mi.sec = 0u;
                assert(zvp_share_media_vec_push(&vec, &mi, ZVP_SHARE_MAX_MEDIA) == 0);
            }
            /* 加入 2026-12-22 的 MP4（最新），应排在全部 600 张 JPG 之前 */
            for (uint32_t m = 0u; m < 10u; ++m) {
                zvp_share_media_item_t mv;
                memset(&mv, 0, sizeof(mv));
                snprintf(mv.path, sizeof(mv.path), "A:/PRIVATE/M4ROOT/CLIP/C%04u.MP4", (unsigned)m);
                snprintf(mv.name, sizeof(mv.name), "C%04u.MP4", (unsigned)m);
                snprintf(mv.folder, sizeof(mv.folder), "CLIP");
                mv.kind = ZVP_MEDIA_MP4;
                mv.size_bytes = 5000000u + m;
                mv.year = 2026u; mv.month = 12u; mv.day = 22u;
                mv.hour = 15u; mv.min = (uint8_t)m; mv.sec = 0u;
                assert(zvp_share_media_vec_push(&vec, &mv, ZVP_SHARE_MAX_MEDIA) == 0);
            }
            assert(vec.count == 610u && vec.capacity >= 610u);
            zvp_share_sort_media_desc(vec.items, vec.count);
            assert(vec.items[0].kind == ZVP_MEDIA_MP4 && strcmp(vec.items[0].name, "C0009.MP4") == 0);

            /* 补充 double / live / beauty 路径分类与 JSON 过滤/计数回归测试 */
            assert(zvp_share_classify_media_path("A:/DCIM/100MSDCF/DSC00001.JPG") == ZVP_MEDIA_JPG);
            assert(zvp_share_classify_media_path("A:/ZVP/DOUBLE/DE_0001.JPG") == ZVP_MEDIA_DOUBLE);
            assert(zvp_share_classify_media_path("a:/zvp/live/lvc0001.jpg") == ZVP_MEDIA_LIVE);
            assert(zvp_share_classify_media_path("A:/ZVP/BEAUTY/BT_0001.JPEG") == ZVP_MEDIA_BEAUTY);
            assert(zvp_share_classify_media_path("A:/ZVP/LIVE/C0001.MP4") == ZVP_MEDIA_MP4);
            assert(zvp_share_media_kind_is_jpeg(ZVP_MEDIA_DOUBLE));
            assert(zvp_share_media_kind_is_jpeg(ZVP_MEDIA_LIVE));
            assert(zvp_share_media_kind_is_jpeg(ZVP_MEDIA_BEAUTY));
            assert(!zvp_share_media_kind_is_jpeg(ZVP_MEDIA_MP4));

            /* Motion Photo 封面 JPEG EOI 扫描（必须截断尾部 MP4） */
            static const uint8_t k_mp_buf[] = {
                0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x04, 0x01, 0x02,
                0xFF, 0xDA, 0x00, 0x03, 0xAA, 0xFF, 0x00, 0xBB, 0xFF, 0xD9,
                'f', 't', 'y', 'p', 'm', 'p', '4', '2'
            };
            assert(zvp_share_find_jpeg_end(k_mp_buf, sizeof(k_mp_buf)) == 18u);
            assert(zvp_share_find_jpeg_end(k_mp_buf, 10u) == 0u);

            zvp_share_media_item_t extra_items[3];
            memset(extra_items, 0, sizeof(extra_items));
            snprintf(extra_items[0].path, sizeof(extra_items[0].path), "A:/ZVP/DOUBLE/DE_0001.JPG");
            snprintf(extra_items[0].name, sizeof(extra_items[0].name), "DE_0001.JPG");
            snprintf(extra_items[0].folder, sizeof(extra_items[0].folder), "DOUBLE");
            extra_items[0].kind = ZVP_MEDIA_DOUBLE;
            extra_items[0].size_bytes = 2048u;
            extra_items[0].year = 2026u; extra_items[0].month = 12u; extra_items[0].day = 23u;
            extra_items[0].hour = 9u; extra_items[0].min = 0u; extra_items[0].sec = 1u;

            snprintf(extra_items[1].path, sizeof(extra_items[1].path), "A:/ZVP/LIVE/LVC0001.JPG");
            snprintf(extra_items[1].name, sizeof(extra_items[1].name), "LVC0001.JPG");
            snprintf(extra_items[1].folder, sizeof(extra_items[1].folder), "LIVE");
            extra_items[1].kind = ZVP_MEDIA_LIVE;
            extra_items[1].size_bytes = 4096u;
            extra_items[1].year = 2026u; extra_items[1].month = 12u; extra_items[1].day = 23u;
            extra_items[1].hour = 9u; extra_items[1].min = 1u; extra_items[1].sec = 2u;

            snprintf(extra_items[2].path, sizeof(extra_items[2].path), "A:/ZVP/BEAUTY/BT_0001.JPG");
            snprintf(extra_items[2].name, sizeof(extra_items[2].name), "BT_0001.JPG");
            snprintf(extra_items[2].folder, sizeof(extra_items[2].folder), "BEAUTY");
            extra_items[2].kind = ZVP_MEDIA_BEAUTY;
            extra_items[2].size_bytes = 3072u;
            extra_items[2].year = 2026u; extra_items[2].month = 12u; extra_items[2].day = 23u;
            extra_items[2].hour = 9u; extra_items[2].min = 2u; extra_items[2].sec = 3u;

            for (size_t ei = 0u; ei < 3u; ++ei) {
                assert(zvp_share_media_vec_push(&vec, &extra_items[ei], ZVP_SHARE_MAX_MEDIA) == 0);
            }
            zvp_share_sort_media_desc(vec.items, vec.count);

            sh.media_items = vec.items;
            sh.media_count = vec.count;
            sh.media_capacity = vec.capacity;
            sh.media_jpg_count = 600u;
            sh.media_arw_count = 0u;
            sh.media_mp4_count = 10u;
            sh.media_double_count = 1u;
            sh.media_live_count = 1u;
            sh.media_beauty_count = 1u;

            char mj[4096];
            size_t mn = zvp_share_build_media_json_ex(&sh, "all", NULL, 0u, 5u, mj, sizeof(mj));
            assert(mn > 0u);
            assert(strstr(mj, "\"total\":613") != NULL);
            assert(strstr(mj, "\"mp4\":10") != NULL);
            assert(strstr(mj, "\"double\":1,\"live\":1,\"beauty\":1") != NULL);
            assert(strstr(mj, "\"filtered\":613") != NULL);
            assert(strstr(mj, "\"dates\":[\"2026-12-23\",\"2026-12-22\",\"2026-12-21\",\"2026-12-20\"]") != NULL);
            assert(strstr(mj, "\"date\":\"2026-12-23\"") != NULL);

            /* 按新分类过滤验证 */
            assert(zvp_share_build_media_json_ex(&sh, "double", NULL, 0u, 5u, mj, sizeof(mj)) > 0u);
            assert(strstr(mj, "\"filtered\":1") != NULL && strstr(mj, "\"kind\":\"double\"") != NULL);
            assert(zvp_share_build_media_json_ex(&sh, "live", NULL, 0u, 5u, mj, sizeof(mj)) > 0u);
            assert(strstr(mj, "\"filtered\":1") != NULL && strstr(mj, "\"kind\":\"live\"") != NULL);
            assert(zvp_share_build_media_json_ex(&sh, "beauty", NULL, 0u, 5u, mj, sizeof(mj)) > 0u);
            assert(strstr(mj, "\"filtered\":1") != NULL && strstr(mj, "\"kind\":\"beauty\"") != NULL);

            char sj[1024];
            assert(zvp_share_build_status_json(&sh, sj, sizeof(sj)) > 0u);
            assert(strstr(sj, "\"media_double\":1,\"media_live\":1,\"media_beauty\":1") != NULL);

            /* 按指定日期过滤 */
            size_t dn = zvp_share_build_media_json_ex(&sh, "all", "2026-12-20", 0u, 5u, mj, sizeof(mj));
            assert(dn > 0u && strstr(mj, "\"filtered\":300") != NULL);
            assert(strstr(mj, "\"date\":\"2026-12-20\"") != NULL);
            assert(strstr(mj, "\"date\":\"2026-12-22\"") == NULL);

            zvp_share_free_media(&sh);
            assert(sh.media_items == NULL && sh.media_count == 0u && sh.media_capacity == 0u);
        }

        /* HTTP 会话令牌、Cookie/Origin 校验与 /api/config 密码脱敏回归测试 */
        {
            /* 初始未启动时 fail-closed */
            assert(sh.http_token[0] == '\0');
            assert(!zvp_share_check_http_auth(&sh, "", NULL, NULL));

            assert(sh.cfg.http_pin[0] == '\0');
            zvp_share_rotate_token(&sh);
            assert(strlen(sh.http_token) == ZVP_SHARE_TOKEN_LEN);
            for (size_t ti = 0u; ti < ZVP_SHARE_TOKEN_LEN; ++ti) {
                assert(sh.http_token[ti] >= '0' && sh.http_token[ti] <= '9');
            }
            char tok1[16];
            snprintf(tok1, sizeof(tok1), "%s", sh.http_token);

            /* URL 二维码自动携带一次性令牌 */
            char qr_url[128] = { 0 };
            zvp_share_format_url_qr(&sh, qr_url, sizeof(qr_url));
            char expect_q[32];
            snprintf(expect_q, sizeof(expect_q), "/?t=%s", tok1);
            assert(strstr(qr_url, expect_q) != NULL);
            assert(strncmp(qr_url, "http://", 7u) == 0);
            sh.https_on = true;
            zvp_share_format_url_qr(&sh, qr_url, sizeof(qr_url));
            assert(strncmp(qr_url, "https://", 8u) == 0);
            assert(strstr(qr_url, expect_q) != NULL);
            sh.https_on = false;
            zvp_share_format_url_qr(&sh, qr_url, sizeof(qr_url));
            assert(strncmp(qr_url, "http://", 7u) == 0);

            /* 令牌鉴权：Query / Header / Cookie 均支持，错误或前缀不匹配拒绝 */
            assert(zvp_share_check_http_auth(&sh, tok1, NULL, NULL));
            assert(zvp_share_check_http_auth(&sh, NULL, tok1, NULL));
            char ck_ok[64], ck_bad[64];
            snprintf(ck_ok, sizeof(ck_ok), "foo=1; zvp_tok=%s; bar=2\r\n", tok1);
            snprintf(ck_bad, sizeof(ck_bad), "my_zvp_tok=%s\r\n", tok1);
            assert(zvp_share_check_http_auth(&sh, NULL, NULL, ck_ok));
            assert(!zvp_share_check_http_auth(&sh, NULL, NULL, ck_bad));
            assert(!zvp_share_check_http_auth(&sh, "000000", NULL, NULL));
            assert(!zvp_share_check_http_auth(&sh, "abcdef", NULL, NULL));

            /* 固定 6 位数字 PIN：直接作为会话令牌；清空后恢复随机 6 位数字 */
            snprintf(sh.cfg.http_pin, sizeof(sh.cfg.http_pin), "654321");
            zvp_share_rotate_token(&sh);
            assert(strcmp(sh.http_token, "654321") == 0);
            assert(zvp_share_check_http_auth(&sh, "654321", NULL, NULL));
            sh.cfg.http_pin[0] = '\0';
            zvp_share_rotate_token(&sh);
            assert(strlen(sh.http_token) == ZVP_SHARE_TOKEN_LEN);
            for (size_t ti = 0u; ti < ZVP_SHARE_TOKEN_LEN; ++ti) {
                assert(sh.http_token[ti] >= '0' && sh.http_token[ti] <= '9');
            }

            /* Origin vs Host 防跨站 CSRF 校验 */
            assert(zvp_share_origin_matches_host(NULL, "192.168.43.1:8080"));
            assert(zvp_share_origin_matches_host("http://192.168.43.1:8080\r\n", "192.168.43.1:8080\r\n"));
            assert(zvp_share_origin_matches_host("http://192.168.43.1:80\r\n", "192.168.43.1\r\n"));
            assert(!zvp_share_origin_matches_host("https://evil.example\r\n", "192.168.43.1:8080\r\n"));
            assert(!zvp_share_origin_matches_host("null\r\n", "192.168.43.1:8080\r\n"));
            assert(!zvp_share_origin_matches_host("http://192.168.43.1:8080@evil.example\r\n", "192.168.43.1:8080\r\n"));

            /* GET /api/config 不得回传明文 Wi-Fi/FTP 密码，须输出 *_set 掩码 */
            snprintf(sh.cfg.ap_pass, sizeof(sh.cfg.ap_pass), "ApSecret99");
            snprintf(sh.cfg.sta_ssid, sizeof(sh.cfg.sta_ssid), "StudioWiFi");
            snprintf(sh.cfg.sta_pass, sizeof(sh.cfg.sta_pass), "StaSecret88");
            snprintf(sh.cfg.ftp_pass, sizeof(sh.cfg.ftp_pass), "FtpSecret77");
            snprintf(sh.cfg.http_pin, sizeof(sh.cfg.http_pin), "654321");
            char cfg_json[1024] = { 0 };
            size_t clen = zvp_share_build_config_json(&sh, cfg_json, sizeof(cfg_json));
            assert(clen > 0u);
            assert(strstr(cfg_json, "\"http_pin\":\"654321\"") != NULL);
            assert(strstr(cfg_json, "ApSecret99") == NULL);
            assert(strstr(cfg_json, "StaSecret88") == NULL);
            assert(strstr(cfg_json, "FtpSecret77") == NULL);
            assert(strstr(cfg_json, "\"ap_pass_set\":1") != NULL);
            assert(strstr(cfg_json, "\"sta_pass_set\":1") != NULL);
            assert(strstr(cfg_json, "\"ftp_pass_set\":1") != NULL);

            /* POST /api/config 留空密码（同 SSID）时保留机内原密码，不被误清空 */
            const char *keep_json =
                "{\"wifi_mode\":1,\"ap_channel\":36,\"ap_ssid\":\"ZVE10-Share\",\"ap_pass\":\"\","
                "\"sta_ssid\":\"StudioWiFi\",\"sta_pass\":\"\",\"ftp_pass\":\"\"}";
            assert(zvp_share_apply_config_json(&sh, keep_json, strlen(keep_json)) == 0);
            assert(strcmp(sh.cfg.ap_pass, "ApSecret99") == 0);
            assert(strcmp(sh.cfg.sta_pass, "StaSecret88") == 0);
            assert(strcmp(sh.cfg.ftp_pass, "FtpSecret77") == 0);

            /* 切换新 STA SSID 且密码留空（开放热点）或显式 ftp_pass_clear:1 时清空旧密码 */
            const char *chg_json =
                "{\"sta_ssid\":\"OpenCafe\",\"sta_pass\":\"\",\"ftp_pass\":\"\",\"ftp_pass_clear\":1}";
            assert(zvp_share_apply_config_json(&sh, chg_json, strlen(chg_json)) == 0);
            assert(strcmp(sh.cfg.sta_ssid, "OpenCafe") == 0 && sh.cfg.sta_pass[0] == '\0');
            assert(sh.cfg.ftp_pass[0] == '\0');

            /* 显式提交新非空密码时正常更新 */
            const char *upd_json =
                "{\"ap_pass\":\"NewApPass12\",\"sta_pass\":\"NewStaPass\",\"ftp_pass\":\"NewFtpPass\"}";
            assert(zvp_share_apply_config_json(&sh, upd_json, strlen(upd_json)) == 0);
            assert(strcmp(sh.cfg.ap_pass, "NewApPass12") == 0);
            assert(strcmp(sh.cfg.sta_pass, "NewStaPass") == 0);
            assert(strcmp(sh.cfg.ftp_pass, "NewFtpPass") == 0);

            /* POST /api/config 设置/校验固定 6 位数字 PIN，并立即刷新令牌 */
            snprintf(sh.http_token, sizeof(sh.http_token), "654321");
            const char *pin_json = "{\"http_pin\":\"246810\"}";
            assert(zvp_share_apply_config_json(&sh, pin_json, strlen(pin_json)) == 0);
            assert(strcmp(sh.cfg.http_pin, "246810") == 0);
            assert(strcmp(sh.http_token, "246810") == 0);
            const char *pin_bad = "{\"http_pin\":\"12ab56\"}";
            assert(zvp_share_apply_config_json(&sh, pin_bad, strlen(pin_bad)) != 0);
            assert(strcmp(sh.cfg.http_pin, "246810") == 0 && strcmp(sh.http_token, "246810") == 0);
            const char *pin_auto = "{\"http_pin\":\"\"}";
            assert(zvp_share_apply_config_json(&sh, pin_auto, strlen(pin_auto)) == 0);
            assert(sh.cfg.http_pin[0] == '\0');
            assert(strlen(sh.http_token) == ZVP_SHARE_TOKEN_LEN);
            for (size_t ti = 0u; ti < ZVP_SHARE_TOKEN_LEN; ++ti) {
                assert(sh.http_token[ti] >= '0' && sh.http_token[ti] <= '9');
            }
        }

        /* 休眠静默标记：清空运行态但必须保留用户配置（免闪存重读） */
        sh.desired_enabled = true;
        sh.busy = true;
        sh.state = ZVP_SHARE_READY;
        sh.http_running = true;
        sh.ftp_uploading = true;
        snprintf(sh.active_ip, sizeof(sh.active_ip), "192.168.1.49");
        snprintf(sh.active_ssid, sizeof(sh.active_ssid), "B10-2306");
        snprintf(sh.cfg.sta_ssid, sizeof(sh.cfg.sta_ssid), "B10-2306");
        sh.cfg.wifi_mode = ZVP_SHARE_WIFI_STA;
        zvp_share_mark_quiesced(&sh);
        assert(sh.state == ZVP_SHARE_OFF && !sh.desired_enabled && !sh.busy);
        assert(!sh.http_running && !sh.ftp_uploading && sh.http_token[0] == '\0');
        assert(sh.active_ip[0] == '\0' && sh.active_ssid[0] == '\0');
        assert(sh.cfg.wifi_mode == ZVP_SHARE_WIFI_STA && strcmp(sh.cfg.sta_ssid, "B10-2306") == 0);

        /* 复位回到默认待机 */
        assert(zvp_share_full_reset(&sh) == 0 && sh.state == ZVP_SHARE_OFF);
        assert(sh.cfg.wifi_mode == ZVP_SHARE_WIFI_AP);
    }
#endif
#if ZVP_FEAT_LUT
    /* 回归测试：Fn+拨杆 W/T 绑定「滤镜抽屉」时必须正确翻转 lut_drawer_open 状态位 */
    {
        zvp_input_state_t ist;
        zvp_input_init(&ist, ZVP_KEY_C1_DEFAULT);
        zvp_key_remap_set_combos_enabled(&ist.remap_cfg, true);
        zvp_key_remap_set_combo_act(&ist.remap_cfg, ZVP_COMBO_FN_W, zvp_ract_plugin(ZVP_RPF_LUT_DRAWER));
        zvp_key_remap_set_combo_act(&ist.remap_cfg, ZVP_COMBO_FN_T, zvp_ract_plugin(ZVP_RPF_LUT_DRAWER));

        /* 按住 Fn -> 按 W 应打开滤镜抽屉 (lut_drawer_open=true) */
        (void)zvp_input_process_key(&ist, ZVP_KEY_FN, true, 1000u);
        uint32_t act = zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, true, 1050u);
        assert((act & ZVP_ACT_TOGGLE_LUT_DRAWER) != 0u);
        assert(ist.lut_drawer_open == true);
        (void)zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, false, 1120u);

        /* 再次按 T 应关闭滤镜抽屉 (lut_drawer_open=false) */
        act = zvp_input_process_key(&ist, ZVP_KEY_ZOOM_T, true, 1200u);
        assert((act & ZVP_ACT_TOGGLE_LUT_DRAWER) != 0u);
        assert(ist.lut_drawer_open == false);
        (void)zvp_input_process_key(&ist, ZVP_KEY_ZOOM_T, false, 1260u);
        (void)zvp_input_process_key(&ist, ZVP_KEY_FN, false, 1300u);
    }
#endif
    /* 回归测试：Fn+W 绑定「开关插件菜单」可开可关；普通键绑定「虚拟模式转盘」松手跨阈值转为请求；
     * 滤镜抽屉打开时导航/返回键不被自定义长按拦截 */
    {
        zvp_input_state_t ist;
        zvp_input_init(&ist, ZVP_KEY_C1_DEFAULT);
        zvp_key_remap_set_combos_enabled(&ist.remap_cfg, true);
        zvp_key_remap_set_combo_act(&ist.remap_cfg, ZVP_COMBO_FN_W, zvp_ract_plugin(ZVP_RPF_TOGGLE_MENU));

        (void)zvp_input_process_key(&ist, ZVP_KEY_FN, true, 2000u);
        uint32_t act = zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, true, 2040u);
        assert((act & ZVP_ACT_TOGGLE_MENU) != 0u && ist.menu_visible == true);
        (void)zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, false, 2090u);
        act = zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, true, 2150u);
        assert((act & ZVP_ACT_TOGGLE_MENU) != 0u && ist.menu_visible == false);
        (void)zvp_input_process_key(&ist, ZVP_KEY_ZOOM_W, false, 2200u);
        (void)zvp_input_process_key(&ist, ZVP_KEY_FN, false, 2250u);

        /* 普通按键长按绑定「虚拟模式转盘」：松手刚跨阈值也必须置 mode_dial_open_request 并清拨杆位 */
        zvp_input_init(&ist, ZVP_KEY_C1_DEFAULT);
        ist.remap_cfg.keys[ZVP_RK_DELETE].long_act = zvp_ract_plugin(ZVP_RPF_MODE_DIAL);
        (void)zvp_input_process_key(&ist, ZVP_KEY_DELETE, true, 3000u);
        act = zvp_input_process_key(&ist, ZVP_KEY_DELETE, false, 3000u + ZVP_C1_LONG_PRESS_MS + 10u);
        assert((act & (ZVP_ACT_MODE_DIAL_W | ZVP_ACT_MODE_DIAL_T)) == 0u);
        assert(ist.mode_dial_open_request == true);

#if ZVP_FEAT_LUT
        /* 滤镜抽屉打开时：PLAY/UP/MENU 等导航键不应被长按自定义拦截 */
        zvp_input_init(&ist, ZVP_KEY_C1_DEFAULT);
        ist.remap_cfg.keys[ZVP_RK_PLAY].long_act = zvp_ract_plugin(ZVP_RPF_TOGGLE_PALETTE);
        ist.remap_cfg.keys[ZVP_RK_UP].long_act = zvp_ract_plugin(ZVP_RPF_TOGGLE_PALETTE);
        zvp_input_set_lut_drawer_open(&ist, true);
        act = zvp_input_process_key(&ist, ZVP_KEY_UP, true, 4000u);
        assert((act & ZVP_ACT_NAV_UP) != 0u);
        act = zvp_input_process_key(&ist, ZVP_KEY_PLAY, true, 4050u);
        assert((act & ZVP_ACT_CLOSE_LUT_DRAWER) != 0u && ist.lut_drawer_open == false);
#endif
    }
    printf("[通过] zvp 全部核心逻辑单元测试通过！\n");
    return 0;
}
