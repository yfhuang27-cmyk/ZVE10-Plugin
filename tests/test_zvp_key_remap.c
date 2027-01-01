/* 独立单元测试：按键自定义核心逻辑。
 * 编译：gcc -std=c11 -Iinclude tests/test_zvp_key_remap.c src/zvp_key_remap.c -o /tmp/tkr && /tmp/tkr
 * 不依赖 LVGL / 相机桥接，仅验证纯逻辑。 */
#include "zvp_key_remap.h"
#include "zvp_abi.h"
#include "zvp_core.h"
#include <stdio.h>
#include <string.h>

static int g_fail = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); g_fail++; } } while (0)

int main(void)
{
    /* --- 键码 <-> 逻辑键 --- */
    zvp_remap_key_t k;
    CHECK(zvp_key_remap_key_from_keycode(ZVP_KEY_MENU, &k) && k == ZVP_RK_MENU, "MENU keycode");
    CHECK(zvp_key_remap_key_from_keycode(ZVP_KEY_FN, &k) && k == ZVP_RK_FN, "FN keycode");
    CHECK(zvp_key_remap_key_from_keycode(ZVP_KEY_LEGACY_MENU, &k) && k == ZVP_RK_MENU, "legacy MENU alias");
    CHECK(!zvp_key_remap_key_from_keycode(ZVP_KEY_POWER, &k), "power key not remappable");
    CHECK(!zvp_key_remap_key_from_keycode(0x15010020u, &k), "shutter S1 not remappable");
    CHECK(!zvp_key_remap_key_from_keycode(ZVP_KEY_DIAL_TOP, &k), "dial not remappable");
    CHECK(!zvp_key_remap_key_from_keycode(ZVP_KEY_ISO, &k), "ISO function code is not a physical key");
    CHECK(zvp_key_remap_key_from_keycode(ZVP_KEY_C1_DEFAULT, &k) && k == ZVP_RK_C1, "C1 keycode");
    CHECK(zvp_key_remap_key_from_keycode(ZVP_KEY_ENTER, &k) && k == ZVP_RK_OK, "center OK keycode");

    /* --- 默认配置：MENU 短按固定原厂菜单，呼出键默认 C1 --- */
    {
        zvp_key_remap_cfg_t d;
        zvp_key_remap_reset(&d);
        CHECK(d.keys[ZVP_RK_MENU].short_act == ZVP_RACT_DEFAULT, "MENU short virtual-fixed (stored unchanged)");
        CHECK(d.keys[ZVP_RK_MENU].long_act == ZVP_RACT_DEFAULT, "MENU long default unchanged");
        CHECK(!zvp_key_remap_has_custom_any(&d, ZVP_RK_MENU), "MENU untouched by default (passes through)");
        /* 配置 MENU 长按后：短按仍按原厂 MENU 重放（固定不可改） */
        d.keys[ZVP_RK_MENU].long_act = zvp_ract_plugin(ZVP_RPF_TOGGLE_MENU);
        {
            zvp_key_remap_state_t st; zvp_remap_result_t r;
            memset(&st, 0, sizeof(st));
            CHECK(zvp_key_remap_has_custom_any(&d, ZVP_RK_MENU), "MENU intercepted once long configured");
            CHECK(zvp_key_remap_process(&st, &d, ZVP_RK_MENU, true, 0, 500, false, &r), "MENU press taken");
            CHECK(zvp_key_remap_process(&st, &d, ZVP_RK_MENU, false, 100, 500, false, &r), "MENU short release taken");
            CHECK(r.replay_keycode == ZVP_KEY_MENU, "MENU short still replays stock MENU");
        }
        CHECK(d.menu_hotkey_key == (uint8_t)ZVP_RK_C1 && d.menu_hotkey_long == 0u, "menu hotkey default is C1 short");
        CHECK(d.keys[ZVP_RK_C1].short_act == zvp_ract_plugin(ZVP_RPF_TOGGLE_MENU), "C1 short occupied by menu hotkey");
        CHECK(d.keys[ZVP_RK_C1].long_act == ZVP_RACT_DEFAULT, "C1 long default unchanged");
        CHECK(zvp_key_remap_slot_is_menu_hotkey(&d, ZVP_RK_C1, false), "slot reports hotkey (C1 short)");
        CHECK(!zvp_key_remap_slot_is_menu_hotkey(&d, ZVP_RK_C1, true), "C1 long not hotkey");
        /* 切换呼出键：旧槽位释放，新槽位写入；MENU 短按不可作呼出键 */
        zvp_key_remap_set_menu_hotkey(&d, ZVP_RK_FN, true);
        CHECK(d.menu_hotkey_key == (uint8_t)ZVP_RK_FN && d.menu_hotkey_long == 1u, "hotkey moved to Fn long");
        CHECK(d.keys[ZVP_RK_C1].short_act == ZVP_RACT_DEFAULT, "old hotkey slot released");
        CHECK(d.keys[ZVP_RK_FN].long_act == zvp_ract_plugin(ZVP_RPF_TOGGLE_MENU), "new hotkey slot occupied");
        zvp_key_remap_set_menu_hotkey(&d, ZVP_RK_MENU, false);
        CHECK(d.menu_hotkey_key == (uint8_t)ZVP_RK_FN, "MENU short rejected as hotkey");
    }

    /* --- 长按未配置功能时回落短按功能（按住菜单呼出键仍能用） --- */
    {
        zvp_key_remap_cfg_t cfg; zvp_key_remap_state_t st; zvp_remap_result_t r;
        memset(&st, 0, sizeof(st));
        zvp_key_remap_reset(&cfg); /* C1 短按=呼出键，长按未配置 */
        zvp_key_remap_process(&st, &cfg, ZVP_RK_C1, true, 1000, 500, false, &r);
        CHECK(r.consumed && r.act_mask == 0u, "press consumed");
        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_C1, false, 1700, 500, false, &r), "long-held release taken");
        CHECK((r.act_mask & ZVP_ACT_TOGGLE_MENU) != 0u, "long held falls back to short action");
    }

    /* --- 动作编码 --- */
    uint16_t iso = zvp_ract_stock(ZVP_RSF_ISO);
    CHECK(ZVP_RACT_KIND(iso) == ZVP_RKIND_STOCK_FUNC, "stock kind");
    CHECK(zvp_ract_stock_keycode(iso) == ZVP_KEY_ISO, "stock ISO keycode");
    CHECK(zvp_ract_is_active(iso), "stock active");
    CHECK(zvp_ract_stock_needs_vslot(ZVP_RSF_ISO), "ISO is assignable func needing virtual slot");
    CHECK(zvp_ract_stock_needs_vslot(ZVP_RSF_EXP_FOCUS), "EXP_FOCUS needs virtual slot");
    CHECK(!zvp_ract_stock_needs_vslot(ZVP_RSF_MENU), "MENU direct physical key");
    CHECK(!zvp_ract_stock_needs_vslot(ZVP_RSF_PLAY), "PLAY direct physical key");
    {
        uint8_t sf = 0u, mf = 0u;
        CHECK(zvp_ract_stock_vslot_fids(ZVP_RSF_EXP_FOCUS, &sf, &mf) &&
              sf == ZVP_CUST_FID_FOCUS_MAG_S && mf == ZVP_CUST_FID_FOCUS_MAG_M,
              "EXP_FOCUS virtual slot FuncIDs");
        CHECK(!zvp_ract_stock_vslot_fids(ZVP_RSF_MENU, &sf, &mf), "MENU has no virtual slot FuncID");
    }
    {
        /* 运行时槽位解析就绪：原厂可分配功能重放虚拟槽键码而非直接键码 */
        zvp_key_remap_cfg_t c; zvp_key_remap_state_t st; zvp_remap_result_t r;
        zvp_key_remap_reset(&c);
        c.stock_kc_ready = true;
        c.stock_replay_kc[ZVP_RSF_ISO] = ZVP_KEY_CUSTOM4;
        c.keys[ZVP_RK_PLAY].long_act = iso;
        memset(&st, 0, sizeof(st));
        CHECK(zvp_key_remap_process(&st, &c, ZVP_RK_PLAY, true, 0, 500, false, &r), "press taken");
        CHECK(zvp_key_remap_process(&st, &c, ZVP_RK_PLAY, false, 600, 500, false, &r), "long release");
        CHECK(r.replay_keycode == ZVP_KEY_CUSTOM4, "long stock replay uses virtual slot keycode");
        /* 无可用槽位（0）时原厂功能不重放 */
        c.stock_replay_kc[ZVP_RSF_ISO] = 0u;
        memset(&st, 0, sizeof(st));
        zvp_key_remap_process(&st, &c, ZVP_RK_PLAY, true, 0, 500, false, &r);
        zvp_key_remap_process(&st, &c, ZVP_RK_PLAY, false, 600, 500, false, &r);
        CHECK(r.replay_keycode == 0u, "missing virtual slot yields no replay");
    }
    CHECK(!zvp_ract_is_active(ZVP_RACT_DEFAULT), "default inactive");

    uint16_t menu = zvp_ract_plugin(ZVP_RPF_TOGGLE_MENU);
    CHECK(ZVP_RACT_KIND(menu) == ZVP_RKIND_PLUGIN, "plugin kind");
    CHECK((zvp_ract_plugin_mask(menu) & ZVP_ACT_TOGGLE_MENU) != 0u, "plugin mask toggle menu");
    CHECK(zvp_ract_stock_keycode(menu) == 0u, "plugin has no stock keycode");

    uint16_t dis = zvp_ract_disable();
    CHECK(ZVP_RACT_KIND(dis) == ZVP_RKIND_DISABLE, "disable kind");
    CHECK(zvp_ract_is_active(dis), "disable is active (must consume)");

    /* --- 状态机：短按 --- */
    {
        zvp_key_remap_cfg_t cfg; zvp_key_remap_state_t st; zvp_remap_result_t r;
        memset(&st, 0, sizeof(st));
        zvp_key_remap_reset(&cfg);
        cfg.keys[ZVP_RK_C1].short_act = iso;   /* ISO 键短按 -> ISO 功能(重放 ISO 键码) */

        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_C1, true, 1000, 500, false, &r), "short press down taken");
        CHECK(r.consumed && r.replay_keycode == 0u, "down consumed, no replay yet");
        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_C1, false, 1100, 500, false, &r), "short release taken");
        CHECK(r.replay_keycode == ZVP_KEY_ISO, "short release replays ISO");
        CHECK(r.act_mask == 0u, "short release no plugin mask");
    }

    /* --- 状态机：长按触发插件动作 --- */
    {
        zvp_key_remap_cfg_t cfg; zvp_key_remap_state_t st; zvp_remap_result_t r;
        memset(&st, 0, sizeof(st));
        zvp_key_remap_reset(&cfg);
        cfg.keys[ZVP_RK_MENU].short_act = zvp_ract_disable();  /* 短按禁用(吞) */
        cfg.keys[ZVP_RK_MENU].long_act  = menu;                /* 长按开菜单 */

        zvp_key_remap_process(&st, &cfg, ZVP_RK_MENU, true, 0, 500, false, &r);
        zvp_key_remap_process(&st, &cfg, ZVP_RK_MENU, true, 300, 500, false, &r);
        CHECK(r.act_mask == 0u, "before threshold no action");
        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_MENU, true, 600, 500, false, &r), "at threshold taken");
        CHECK((r.act_mask & ZVP_ACT_TOGGLE_MENU) != 0u, "long fires toggle menu");
        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_MENU, false, 700, 500, false, &r), "release after long taken");
        CHECK(r.act_mask == 0u && r.replay_keycode == 0u, "release after long no double fire");
    }

    /* --- 状态机：只配 long，短按松手回放原按键（恢复原厂短按行为） --- */
    {
        zvp_key_remap_cfg_t cfg; zvp_key_remap_state_t st; zvp_remap_result_t r;
        memset(&st, 0, sizeof(st));
        zvp_key_remap_reset(&cfg);
        cfg.keys[ZVP_RK_PLAY].long_act = menu;
        zvp_key_remap_process(&st, &cfg, ZVP_RK_PLAY, true, 0, 500, false, &r);
        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_PLAY, false, 200, 500, false, &r), "short release taken");
        CHECK(r.consumed && r.act_mask == 0u && r.replay_keycode == 0u && r.replay_original,
              "short release requests original replay");
    }

    /* --- 状态机：无配置 -> 不接管 --- */
    {
        zvp_key_remap_cfg_t cfg; zvp_key_remap_state_t st; zvp_remap_result_t r;
        memset(&st, 0, sizeof(st));
        zvp_key_remap_reset(&cfg);
        CHECK(!zvp_key_remap_has_custom_any(&cfg, ZVP_RK_RIGHT), "no custom any");
        CHECK(!zvp_key_remap_process(&st, &cfg, ZVP_RK_RIGHT, true, 0, 500, false, &r), "unconfigured press not taken");
    }

    /* --- 菜单内过滤：原厂功能键在菜单打开时不接管 --- */
    {
        zvp_key_remap_cfg_t cfg; zvp_key_remap_state_t st; zvp_remap_result_t r;
        memset(&st, 0, sizeof(st));
        zvp_key_remap_reset(&cfg);
        cfg.keys[ZVP_RK_C1].short_act = iso;
        CHECK(!zvp_key_remap_process(&st, &cfg, ZVP_RK_C1, true, 0, 500, true, &r), "stock func blocked in menu");
        cfg.keys[ZVP_RK_MENU].short_act = menu;
        CHECK(zvp_key_remap_action_allowed_in_menu(menu), "toggle menu allowed in menu");
    }

    /* --- 菜单打开时方向键等导航键不接管（即使被设为呼出键） --- */
    {
        zvp_key_remap_cfg_t cfg; zvp_key_remap_state_t st; zvp_remap_result_t r;
        zvp_key_remap_reset(&cfg);
        zvp_key_remap_set_menu_hotkey(&cfg, ZVP_RK_UP, false);
        CHECK(zvp_key_remap_menu_nav_key(ZVP_RK_UP), "UP is menu nav key");
        CHECK(!zvp_key_remap_menu_nav_key(ZVP_RK_C1), "C1 not menu nav key");
        memset(&st, 0, sizeof(st));
        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_UP, true, 100, 500, false, &r), "UP hotkey press outside menu");
        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_UP, false, 150, 500, false, &r) && (r.act_mask & ZVP_ACT_TOGGLE_MENU), "UP hotkey toggles menu outside");
        memset(&st, 0, sizeof(st));
        CHECK(!zvp_key_remap_process(&st, &cfg, ZVP_RK_UP, true, 100, 500, true, &r), "UP not intercepted while menu open (navigation)");
        CHECK(!zvp_key_remap_process(&st, &cfg, ZVP_RK_UP, false, 150, 500, true, &r), "UP release not intercepted while menu open");
        /* C1 呼出键在菜单内仍可关闭菜单 */
        zvp_key_remap_reset(&cfg);
        memset(&st, 0, sizeof(st));
        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_C1, true, 100, 500, true, &r), "C1 press taken in menu");
        CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_C1, false, 150, 500, true, &r) && (r.act_mask & ZVP_ACT_TOGGLE_MENU), "C1 short toggles menu while open");
    }

    /* --- 组合键（Fn 联动）：总开关、4 项独立单一动作、Fn 长按让位 --- */
    {
        zvp_key_remap_cfg_t cfg; zvp_remap_result_t r;
        zvp_key_remap_reset(&cfg);
        CHECK(!zvp_key_remap_combos_enabled(&cfg), "combos disabled by default");
        for (int c = 0; c < (int)ZVP_COMBO_COUNT; ++c) {
            CHECK(zvp_key_remap_combo_act(&cfg, (zvp_remap_combo_t)c) == ZVP_RACT_DEFAULT, "combo default unconfigured");
        }
        CHECK(zvp_remap_combo_label(ZVP_COMBO_FN_W, 1) != NULL, "combo label W");
        CHECK(zvp_remap_combo_label(ZVP_COMBO_FN_REC, 1) != NULL, "combo label REC");

        CHECK(!zvp_key_remap_combo_evaluate(ZVP_RACT_DEFAULT, &r), "default combo not evaluated");
        CHECK(zvp_key_remap_combo_evaluate(zvp_ract_stock(ZVP_RSF_ISO), &r) && r.replay_keycode == ZVP_KEY_ISO && r.consumed, "combo stock ISO replays");
        CHECK(zvp_key_remap_combo_evaluate(zvp_ract_plugin(ZVP_RPF_TOGGLE_PALETTE), &r) && (r.act_mask & ZVP_ACT_TOGGLE_PALETTE) && r.consumed, "combo plugin palette");
        CHECK(zvp_key_remap_combo_evaluate(zvp_ract_disable(), &r) && r.act_mask == 0u && r.replay_keycode == 0u && r.consumed, "combo disable consumes");

        zvp_key_remap_set_combo_act(&cfg, ZVP_COMBO_FN_W, zvp_ract_plugin(ZVP_RPF_LUT_DRAWER));
        zvp_key_remap_set_combo_act(&cfg, ZVP_COMBO_FN_T, zvp_ract_stock(ZVP_RSF_WB));
        zvp_key_remap_set_combo_act(&cfg, ZVP_COMBO_FN_C1, zvp_ract_stock(ZVP_RSF_AEL));
        zvp_key_remap_set_combo_act(&cfg, ZVP_COMBO_FN_REC, zvp_ract_disable());
        CHECK(zvp_key_remap_combo_act(&cfg, ZVP_COMBO_FN_W) == zvp_ract_plugin(ZVP_RPF_LUT_DRAWER), "combo W set");
        CHECK(zvp_key_remap_combo_act(&cfg, ZVP_COMBO_FN_T) == zvp_ract_stock(ZVP_RSF_WB), "combo T set");
        CHECK(zvp_key_remap_combo_act(&cfg, ZVP_COMBO_FN_C1) == zvp_ract_stock(ZVP_RSF_AEL), "combo C1 set");
        CHECK(zvp_key_remap_combo_act(&cfg, ZVP_COMBO_FN_REC) == zvp_ract_disable(), "combo REC set");

        zvp_key_remap_set_combo_act(&cfg, ZVP_COMBO_FN_W, ZVP_RACT_DEFAULT);
        cfg.keys[ZVP_RK_FN].short_act = zvp_ract_plugin(ZVP_RPF_TOGGLE_PALETTE);
        cfg.keys[ZVP_RK_FN].long_act  = zvp_ract_plugin(ZVP_RPF_TOGGLE_MENU);
        zvp_key_remap_set_combos_enabled(&cfg, true);
        CHECK(zvp_key_remap_combos_enabled(&cfg), "combos enabled");
        CHECK(zvp_key_remap_has_custom_any(&cfg, ZVP_RK_FN), "Fn short custom active in combo mode");
        {
            zvp_key_remap_state_t st; memset(&st, 0, sizeof(st));
            CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_FN, true, 100, 500, false, &r), "Fn press taken");
            CHECK(r.act_mask == 0u && r.replay_keycode == 0u, "Fn press deferred no action");
            CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_FN, true, 900, 500, false, &r), "Fn hold repeat taken");
            CHECK(r.act_mask == 0u && r.replay_keycode == 0u, "Fn combo mode has no long fallback");
            CHECK(zvp_key_remap_process(&st, &cfg, ZVP_RK_FN, false, 950, 500, false, &r), "Fn release taken");
            CHECK((r.act_mask & ZVP_ACT_TOGGLE_PALETTE) != 0u, "Fn release triggers short action not long");
        }
        {
            zvp_key_remap_cfg_t c3;
            zvp_key_remap_reset(&c3);
            c3.keys[ZVP_RK_FN].long_act = zvp_ract_plugin(ZVP_RPF_TOGGLE_PALETTE);
            zvp_key_remap_set_combos_enabled(&c3, true);
            CHECK(!zvp_key_remap_has_custom_any(&c3, ZVP_RK_FN), "Fn long ignored in combo mode");
        }
        {
            zvp_key_remap_cfg_t c4;
            zvp_key_remap_reset(&c4);
            zvp_key_remap_set_menu_hotkey(&c4, ZVP_RK_FN, true);
            CHECK(c4.keys[ZVP_RK_FN].long_act == zvp_ract_plugin(ZVP_RPF_TOGGLE_MENU), "Fn long hotkey assigned");
            zvp_key_remap_set_combos_enabled(&c4, true);
            CHECK(c4.menu_hotkey_key == (uint8_t)ZVP_RK_C1 && c4.menu_hotkey_long == 0u, "hotkey falls back to C1 short");
            CHECK(c4.keys[ZVP_RK_FN].long_act == ZVP_RACT_DEFAULT, "old Fn long hotkey slot released");
            CHECK(c4.keys[ZVP_RK_C1].short_act == zvp_ract_plugin(ZVP_RPF_TOGGLE_MENU), "C1 short now hotkey");
            zvp_key_remap_set_menu_hotkey(&c4, ZVP_RK_FN, true);
            CHECK(c4.menu_hotkey_key == (uint8_t)ZVP_RK_C1, "Fn long rejected while combos enabled");
            zvp_key_remap_set_combos_enabled(&c4, false);
            CHECK(!zvp_key_remap_combos_enabled(&c4), "combos disabled again");
        }
    }

    /* --- 支持性过滤 --- */
    CHECK(zvp_ract_stock_supported(ZVP_RSF_ISO), "ISO supported");
    CHECK(!zvp_ract_stock_supported(ZVP_RSF_METERING), "metering unsupported (no keycode)");

    if (g_fail == 0) printf("ALL KEY_REMAP TESTS PASSED\n");
    else printf("%d TEST(S) FAILED\n", g_fail);
    return g_fail ? 1 : 0;
}
