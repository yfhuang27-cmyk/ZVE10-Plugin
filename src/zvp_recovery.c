#include "zvp_core.h"
#include "zvp_abi.h"
#include "zvp_i18n.h"
#include <string.h>
#include <stdio.h>

void zvp_recovery_init(zvp_recovery_ctx_t *rec)
{
    if (!rec) {
        return;
    }
    memset(rec, 0, sizeof(*rec));
    rec->phase = ZVP_REC_IDLE;
    snprintf(rec->status_text, sizeof(rec->status_text), "%s",
             ZVP_TR("就绪 (双击全量恢复默认)", "Ready (tap twice to reset all)", "Sẵn sàng (chạm hai lần để đặt lại)", "準備完了 (2回タップで全初期化)", "พร้อม (แตะ 2 ครั้งเพื่อรีเซ็ต)", "Siap (ketuk 2x untuk reset)", "就緒 (雙擊全量恢復預設)"));
}

void zvp_recovery_set_full_reset_cb(zvp_recovery_ctx_t *rec,
                                    zvp_recovery_extra_fn cb,
                                    void *user_data)
{
    if (!rec) {
        return;
    }
    rec->full_reset_cb = cb;
    rec->full_reset_user = user_data;
}

void zvp_recovery_set_post_success_cb(zvp_recovery_ctx_t *rec,
                                      zvp_recovery_extra_fn cb,
                                      void *user_data)
{
    if (!rec) {
        return;
    }
    rec->post_success_cb = cb;
    rec->post_success_user = user_data;
}

void zvp_recovery_tick(zvp_recovery_ctx_t *rec, uint64_t now_ms)
{
    if (!rec) {
        return;
    }
    if (rec->phase == ZVP_REC_ARMED) {
        if (now_ms >= rec->armed_at_ms &&
            (now_ms - rec->armed_at_ms) >= ZVP_RECOVERY_ARM_TIMEOUT_MS) {
            rec->phase = ZVP_REC_IDLE;
            snprintf(rec->status_text, sizeof(rec->status_text), "%s",
                     ZVP_TR("已取消确认，再次点击开始复位", "Canceled, tap to start reset", "Đã hủy, chạm để đặt lại", "確認をキャンセル、再タップで開始", "ยกเลิกแล้ว แตะใหม่เพื่อรีเซ็ต", "Dibatalkan, ketuk untuk reset", "已取消確認，再次點選開始復位"));
        }
    }
}

static int restore_bytes(zvp_wifi5g_ctx_t *wifi)
{
    int err = 0;

    if (wifi->ops.find_module_base && wifi->ops.read_mem && wifi->ops.write_mem) {
        uintptr_t base = wifi->ops.find_module_base("libNetService.so");
        if (base) {
            uintptr_t target = base + ZVP_OFF_NETSVC_ISVALID_5GHZ;
            uint8_t cur[4] = { 0 };
            if (wifi->ops.read_mem(target, cur, 4) == 0) {
                if (memcmp(cur, ZVP_PATCH_ISVALID_5GHZ, 4) == 0) {
                    if (wifi->ops.write_mem(target, wifi->orig_netsvc, 4) != 0) {
                        err = -1;
                    } else {
                        wifi->net_patched = false;
                    }
                } else if (memcmp(cur, wifi->orig_netsvc, 4) == 0) {
                    wifi->net_patched = false;
                } else if (wifi->net_patched) {
                    err = -1;
                }
            } else if (wifi->net_patched) {
                err = -1;
            }
        } else {
            wifi->net_patched = false;
        }
    }

    if (wifi->ops.find_module_base && wifi->ops.read_mem && wifi->ops.write_mem) {
        uintptr_t base = wifi->ops.find_module_base("CautionConfig.so");
        if (base) {
            uintptr_t target = base + ZVP_OFF_CAUTION_WIFI_CASE;
            uint8_t cur = 0;
            if (wifi->ops.read_mem(target, &cur, 1) == 0) {
                if (cur == ZVP_PATCH_CAUTION_BYTE) {
                    if (wifi->ops.write_mem(target, &wifi->orig_caution, 1) != 0) {
                        err = -1;
                    } else {
                        wifi->caution_patched = false;
                    }
                } else if (cur == wifi->orig_caution) {
                    wifi->caution_patched = false;
                } else if (wifi->caution_patched) {
                    err = -1;
                }
            } else if (wifi->caution_patched) {
                err = -1;
            }
        } else {
            wifi->caution_patched = false;
        }
    }

    return err;
}

zvp_recovery_phase_t zvp_recovery_trigger(zvp_recovery_ctx_t *rec,
                                          zvp_wifi5g_ctx_t *wifi,
                                          uint64_t now_ms)
{
    if (!rec) {
        return ZVP_REC_FAILED;
    }

    zvp_recovery_tick(rec, now_ms);

    if (rec->phase != ZVP_REC_ARMED) {
        rec->phase = ZVP_REC_ARMED;
        rec->armed_at_ms = now_ms;
        snprintf(rec->status_text, sizeof(rec->status_text), "%s",
                 ZVP_TR("再次点击确认全量复位 (3秒内)", "Tap again to confirm (3s)", "Chạm lại trong 3 giây để xác nhận", "3秒以内に再タップで確定", "แตะอีกครั้งใน 3 วินาทีเพื่อยืนยัน", "Ketuk lagi konfirmasi (3d)", "再次點選確認全量復位 (3秒內)"));
        return rec->phase;
    }

    /* 二次确认窗口内，执行内存补丁、Backup 与全量功能状态原子回滚 */
    int rc_mem = wifi ? restore_bytes(wifi) : 0;
    int rc_bk = wifi ? zvp_recovery_restore_backup_vals(
        &wifi->ops, wifi->backup_initialized,
        wifi->orig_nvram_go, wifi->orig_nvram_sta,
        wifi->orig_band_menu, wifi->orig_ap_ch_band) : 0;
    int rc_extra = 0;

    if (wifi) {
        wifi->enabled = false;
        wifi->backup_applied = false;
        wifi->last_poll_ms = 0u;
    }

    if (rec->full_reset_cb) {
        if (rec->full_reset_cb(rec->full_reset_user) != 0) {
            rc_extra = -1;
        }
    }

    /* 仅全部回滚成功后才执行收尾清理（删除 prefs 等）；部分失败保留 prefs，
     * 让下次开机门禁回滚仍能取到其中的原厂 Wi-Fi / 缩放 Backup 备份字段 */
    if (rc_mem == 0 && rc_bk == 0 && rc_extra == 0 && rec->post_success_cb) {
        if (rec->post_success_cb(rec->post_success_user) != 0) {
            rc_extra = -1;
        }
    }

    if (rc_mem == 0 && rc_bk == 0 && rc_extra == 0) {
        if (wifi) {
            wifi->state = ZVP_PATCH_IDLE;
            snprintf(wifi->last_msg, sizeof(wifi->last_msg), "%s",
                     ZVP_TR("待机 (已恢复原厂 2.4GHz)", "Standby (Stock 2.4GHz)", "Chờ (2.4GHz gốc)", "待機 (純正 2.4GHz 復元済)", "รอใช้งาน (คืนค่า 2.4GHz เดิม)", "Siaga (2.4GHz Bawaan)", "待機 (已恢復原廠 2.4GHz)"));
        }
        rec->phase = ZVP_REC_DONE;
        snprintf(rec->status_text, sizeof(rec->status_text), "%s",
                 ZVP_TR("已全量回退所有修改与配置", "All mods & cfg restored", "Đã khôi phục cài đặt gốc", "全変更と設定を初期化しました", "คืนค่าการปรับแต่งทั้งหมดแล้ว", "Semua mod & cfg dipulihkan", "已全量回退所有修改與配置"));
    } else {
        if (wifi) {
            wifi->state = ZVP_PATCH_ERROR;
        }
        rec->phase = ZVP_REC_FAILED;
        snprintf(rec->status_text, sizeof(rec->status_text), "%s",
                 ZVP_TR("复位部分失败，建议重启相机", "Partial reset failed, reboot", "Đặt lại chưa xong, hãy khởi động lại", "一部初期化失敗・再起動を推奨", "รีเซ็ตไม่ครบ แนะนำรีสตาร์ท", "Sebagian reset gagal, reboot", "復位部分失敗，建議重啟相機"));
    }

    return rec->phase;
}

int zvp_recovery_restore_backup_vals(const zvp_wifi5g_platform_ops_t *ops,
                                     bool backup_initialized,
                                     uint8_t orig_nvram_go,
                                     uint8_t orig_nvram_sta,
                                     uint8_t orig_band_menu,
                                     const uint8_t orig_ap_ch_band[2])
{
    if (!ops || !ops->backup_write || !backup_initialized) {
        return 0;
    }
    int rc_bk = 0;
    uint8_t orig_pair[2];
    orig_pair[0] = ZVP_WIFI_BAND_24G;
    orig_pair[1] = (orig_ap_ch_band &&
                    orig_ap_ch_band[0] == ZVP_WIFI_BAND_24G &&
                    orig_ap_ch_band[1] != 0x00u)
                       ? orig_ap_ch_band[1]
                       : ZVP_WIFI_CH_AUTO;
    uint8_t nv_go = (orig_nvram_go >= 1u && orig_nvram_go <= 26u) ? orig_nvram_go : 0x09u;
    uint8_t nv_sta = (orig_nvram_sta >= 1u && orig_nvram_sta <= 26u) ? orig_nvram_sta : 0x09u;
    uint8_t bmenu = orig_band_menu ? 1u : 0u;

    if (ops->backup_write(ZVP_BKID_SUBSYS_NET, ZVP_BKID_WIFI_AP_CH_BAND, orig_pair) < 0) {
        rc_bk = -1;
    }
    if (ops->backup_write(ZVP_BKID_SUBSYS_NVRAM, ZVP_BKID_WIFI_NVRAM_GO, &nv_go) < 0) {
        rc_bk = -1;
    }
    if (ops->backup_write(ZVP_BKID_SUBSYS_NVRAM, ZVP_BKID_WIFI_NVRAM_STA, &nv_sta) < 0) {
        rc_bk = -1;
    }
    if (ops->backup_write(ZVP_BKID_SUBSYS_SYS, ZVP_BKID_WIFI_BAND_MENU, &bmenu) < 0) {
        rc_bk = -1;
    }
    return rc_bk;
}

static const uint32_t k_zoom_bk_slot_ids[ZVP_ZOOM_VSLOT_COUNT][2] = {
    { ZVP_BKID_KEY_C4_STILL,      ZVP_BKID_KEY_C4_MOVIE      }, /* 槽 0：C4 (0x150103A0) */
    { ZVP_BKID_KEY_VSLOT_B_STILL, ZVP_BKID_KEY_VSLOT_B_MOVIE }, /* 槽 1：Focus Hold (0x150103B0) */
};

static uint8_t zoom_valid_slot_mask(void)
{
    return (uint8_t)((1u << ZVP_ZOOM_VSLOT_COUNT) - 1u);
}

int zvp_recovery_restore_zoom_backup_vals(const zvp_wifi5g_platform_ops_t *ops,
                                          uint8_t zoom_bk_written_mask,
                                          const uint8_t zoom_bk_orig[ZVP_ZOOM_VSLOT_COUNT * 2])
{
    uint8_t mask = (uint8_t)(zoom_bk_written_mask & zoom_valid_slot_mask());
    if (!ops || !ops->backup_write || !zoom_bk_orig || mask == 0u) {
        return 0;
    }
    int rc_bk = 0;
    for (int i = 0; i < ZVP_ZOOM_VSLOT_COUNT; i++) {
        if ((mask & (uint8_t)(1u << i)) == 0u) {
            continue;
        }
        for (int j = 0; j < 2; j++) {
            uint32_t val = (uint32_t)zoom_bk_orig[i * 2 + j];
            if (ops->backup_write(ZVP_BKID_SUBSYS_SYS, k_zoom_bk_slot_ids[i][j], &val) < 0) {
                rc_bk = -1;
            }
        }
    }
    return rc_bk;
}

void zvp_zoom_load_bk_from_prefs_fields(uint32_t prefs_version,
                                        uint8_t v2_magic,
                                        uint8_t v2_written_mask,
                                        const uint8_t v2_orig[ZVP_ZOOM_VSLOT_COUNT * 2],
                                        zvp_zoom_bk_state_t *out_state)
{
    if (!out_state) {
        return;
    }
    memset(out_state, 0, sizeof(*out_state));
    if (prefs_version < ZVP_ZOOM_BK_PREFS_V2_VERSION ||
        v2_magic != ZVP_ZOOM_BK_V2_MAGIC ||
        !v2_orig) {
        return;
    }
    uint8_t mask = (uint8_t)(v2_written_mask & zoom_valid_slot_mask());
    out_state->written_mask = mask;
    for (int i = 0; i < ZVP_ZOOM_VSLOT_COUNT; ++i) {
        if ((mask & (uint8_t)(1u << i)) != 0u) {
            out_state->orig[i * 2]     = v2_orig[i * 2];
            out_state->orig[i * 2 + 1] = v2_orig[i * 2 + 1];
        }
    }
}

static int zoom_sync_slots_impl(const zvp_wifi5g_platform_ops_t *ops,
                                zvp_zoom_func_t w_func,
                                zvp_zoom_func_t t_func,
                                const zvp_key_remap_cfg_t *keymap,
                                zvp_zoom_bk_state_t *bk_state,
                                zvp_zoom_before_write_fn before_write_cb,
                                void *cb_user,
                                bool *out_prefs_dirty)
{
    if (out_prefs_dirty) {
        *out_prefs_dirty = false;
    }
    if (!bk_state || !ops || !ops->backup_read || !ops->backup_write) {
        return 0;
    }

    zvp_zoom_slot_plan_t plan;
    zvp_zoom_build_slot_plan_keymap(w_func, t_func, keymap, &plan);

    uint8_t valid_mask = zoom_valid_slot_mask();
    bk_state->written_mask &= valid_mask;

    int err = 0;
    bool captured_new = false;
    bool released_old = false;

    /* 阶段 1：仅对新近需要占用的槽位实时读取并记录原厂绑定 */
    for (int i = 0; i < ZVP_ZOOM_VSLOT_COUNT; ++i) {
        uint8_t bit = (uint8_t)(1u << i);
        bool want_use = (plan.vslot_used & bit) != 0u;
        bool was_written = (bk_state->written_mask & bit) != 0u;
        if (!want_use || was_written) {
            continue;
        }
        uint32_t vs = 0u, vm = 0u;
        if (ops->backup_read(k_zoom_bk_slot_ids[i][0], &vs) < 0 ||
            ops->backup_read(k_zoom_bk_slot_ids[i][1], &vm) < 0) {
            err = -1;
            continue;
        }
        bk_state->orig[i * 2]     = (uint8_t)(vs & 0xFFu);
        bk_state->orig[i * 2 + 1] = (uint8_t)(vm & 0xFFu);
        bk_state->written_mask |= bit;
        captured_new = true;
    }

    /* 先落盘新增捕获的原厂值，防止刚改写 RAM Backup 后尚未写盘即断电 */
    if (captured_new && before_write_cb) {
        before_write_cb(cb_user);
    }

    /* 阶段 2：按槽位掩码写入目标 FuncID 或还原已释放槽位，未使用且未写过的槽位零操作 */
    for (int i = 0; i < ZVP_ZOOM_VSLOT_COUNT; ++i) {
        uint8_t bit = (uint8_t)(1u << i);
        bool want_use = (plan.vslot_used & bit) != 0u;
        bool was_written = (bk_state->written_mask & bit) != 0u;
        if (!want_use && !was_written) {
            continue;
        }
        if (want_use) {
            if (!was_written) {
                /* 阶段 1 读取原厂值失败时保持保守，不盲目覆写用户原厂按键 */
                continue;
            }
            uint32_t vs = (uint32_t)plan.vslot_still_fid[i];
            uint32_t vm = (uint32_t)plan.vslot_movie_fid[i];
            if (ops->backup_write(ZVP_BKID_SUBSYS_SYS, k_zoom_bk_slot_ids[i][0], &vs) < 0) {
                err = -1;
            }
            if (ops->backup_write(ZVP_BKID_SUBSYS_SYS, k_zoom_bk_slot_ids[i][1], &vm) < 0) {
                err = -1;
            }
        } else {
            uint32_t vs = (uint32_t)bk_state->orig[i * 2];
            uint32_t vm = (uint32_t)bk_state->orig[i * 2 + 1];
            int wrc = 0;
            if (ops->backup_write(ZVP_BKID_SUBSYS_SYS, k_zoom_bk_slot_ids[i][0], &vs) < 0) {
                wrc = -1;
            }
            if (ops->backup_write(ZVP_BKID_SUBSYS_SYS, k_zoom_bk_slot_ids[i][1], &vm) < 0) {
                wrc = -1;
            }
            if (wrc == 0) {
                bk_state->written_mask &= (uint8_t)~bit;
                bk_state->orig[i * 2] = 0u;
                bk_state->orig[i * 2 + 1] = 0u;
                released_old = true;
            } else {
                err = -1;
            }
        }
    }

    if (out_prefs_dirty) {
        *out_prefs_dirty = (captured_new || released_old);
    }
    return err;
}

int zvp_zoom_sync_slots(const zvp_wifi5g_platform_ops_t *ops,
                        zvp_zoom_func_t w_func,
                        zvp_zoom_func_t t_func,
                        zvp_zoom_bk_state_t *bk_state,
                        zvp_zoom_before_write_fn before_write_cb,
                        void *cb_user,
                        bool *out_prefs_dirty)
{
    return zoom_sync_slots_impl(ops, w_func, t_func, NULL, bk_state,
                                before_write_cb, cb_user, out_prefs_dirty);
}

int zvp_zoom_sync_slots_keymap(const zvp_wifi5g_platform_ops_t *ops,
                               zvp_zoom_func_t w_func,
                               zvp_zoom_func_t t_func,
                               const zvp_key_remap_cfg_t *keymap,
                               zvp_zoom_bk_state_t *bk_state,
                               zvp_zoom_before_write_fn before_write_cb,
                               void *cb_user,
                               bool *out_prefs_dirty)
{
    return zoom_sync_slots_impl(ops, w_func, t_func, keymap, bk_state,
                                before_write_cb, cb_user, out_prefs_dirty);
}

#define ZVP_BOOT_GUARD_MAGIC   0x5A564247u
#define ZVP_BOOT_GUARD_VERSION 1u

static void load_boot_guard_state(const zvp_boot_guard_ops_t *ops,
                                  const char *guard_path,
                                  zvp_boot_guard_state_t *st)
{
    memset(st, 0, sizeof(*st));
    st->magic = ZVP_BOOT_GUARD_MAGIC;
    st->version = ZVP_BOOT_GUARD_VERSION;
    if (!ops || !ops->read_file || !guard_path) {
        return;
    }
    zvp_boot_guard_state_t disk;
    size_t got = 0u;
    if (ops->read_file(guard_path, &disk, sizeof(disk), &got) == 0 &&
        got == sizeof(disk) &&
        disk.magic == ZVP_BOOT_GUARD_MAGIC &&
        disk.version == ZVP_BOOT_GUARD_VERSION) {
        *st = disk;
    }
}

bool zvp_boot_guard_disable_preload(const zvp_boot_guard_ops_t *ops,
                                    const char *dmode_path,
                                    const char *preload_path)
{
    if (!ops || !ops->write_file) {
        return false;
    }
    bool ok = true;
    if (dmode_path && dmode_path[0]) {
        if (ops->write_file(dmode_path, "3\n", 2u) != 0) {
            ok = false;
        }
    }
    if (preload_path && preload_path[0]) {
        if (ops->write_file(preload_path, "\n", 1u) != 0) {
            ok = false;
        }
    }
    return ok;
}

bool zvp_boot_guard_enter(const zvp_boot_guard_ops_t *ops,
                          const char *guard_path,
                          const char *dmode_path,
                          const char *preload_path,
                          uint32_t max_fails,
                          zvp_boot_guard_state_t *out_state)
{
    zvp_boot_guard_state_t st;
    load_boot_guard_state(ops, guard_path, &st);
    if (max_fails == 0u) {
        max_fails = 2u;
    }

    bool tripped = false;
    if (st.fail_count >= max_fails) {
        tripped = true;
        (void)zvp_boot_guard_disable_preload(ops, dmode_path, preload_path);
        st.fail_count = 0u;
        st.trip_count++;
    } else {
        st.fail_count++;
    }

    if (ops && ops->write_file && guard_path) {
        (void)ops->write_file(guard_path, &st, sizeof(st));
    }
    if (out_state) {
        *out_state = st;
    }
    return tripped;
}

void zvp_boot_guard_mark_healthy(const zvp_boot_guard_ops_t *ops,
                                 const char *guard_path)
{
    if (!ops || !ops->write_file || !guard_path) {
        return;
    }
    zvp_boot_guard_state_t st;
    load_boot_guard_state(ops, guard_path, &st);
    if (st.fail_count != 0u) {
        st.fail_count = 0u;
        (void)ops->write_file(guard_path, &st, sizeof(st));
    }
}
