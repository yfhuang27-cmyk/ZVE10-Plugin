#include "zvp_rec_lock.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* ============================================================================
 * 1. 配置持久化（独立小文件 /setting/zvp/zvp_rec_lock.cfg，零影响 PREFS）
 * ========================================================================== */

typedef struct zvp_reclock_cfg_disk {
    uint32_t magic;
    uint16_t version;
    uint8_t  mode;
    uint8_t  reserved;
    uint32_t checksum;
} zvp_reclock_cfg_disk_t;

static uint32_t cfg_checksum(const zvp_reclock_cfg_disk_t *c)
{
    return c->magic ^ ((uint32_t)c->version << 16u) ^ ((uint32_t)c->mode * 0x9E3779B1u);
}

static void rl_logf(const zvp_rec_lock_ctx_t *ctx, const char *fmt, ...)
{
    if (!ctx || !ctx->ops.log_line || !fmt) {
        return;
    }
    char buf[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ctx->ops.log_line(buf);
}

static const char *mode_tag(zvp_rec_lock_mode_t m)
{
    switch (m) {
    case ZVP_REC_LOCK_OFF:  return "OFF";
    case ZVP_REC_LOCK_AWB:  return "AWB";
    case ZVP_REC_LOCK_AE:   return "AE";
    case ZVP_REC_LOCK_BOTH: return "AWB+AE";
    default:                return "?";
    }
}

static void cfg_load(zvp_rec_lock_ctx_t *ctx)
{
    ctx->mode = ZVP_REC_LOCK_OFF; /* 默认关闭 */
    if (!ctx->ops.read_file) {
        return;
    }
    zvp_reclock_cfg_disk_t disk;
    size_t got = 0u;
    if (ctx->ops.read_file(ZVP_RECLOCK_CFG_PATH, &disk, sizeof(disk), &got) != 0) {
        return;
    }
    if (got == sizeof(disk) &&
        disk.magic == ZVP_RECLOCK_CFG_MAGIC &&
        disk.version == ZVP_RECLOCK_CFG_VERSION &&
        disk.checksum == cfg_checksum(&disk) &&
        disk.mode < (uint8_t)ZVP_REC_LOCK_MODE_COUNT) {
        ctx->mode = (zvp_rec_lock_mode_t)disk.mode;
    }
}

static void cfg_save(const zvp_rec_lock_ctx_t *ctx)
{
    if (!ctx || !ctx->ops.atomic_write_file) {
        return;
    }
    zvp_reclock_cfg_disk_t disk;
    memset(&disk, 0, sizeof(disk));
    disk.magic    = ZVP_RECLOCK_CFG_MAGIC;
    disk.version  = ZVP_RECLOCK_CFG_VERSION;
    disk.mode     = (uint8_t)ctx->mode;
    disk.checksum = cfg_checksum(&disk);
    (void)ctx->ops.atomic_write_file("/setting/zvp", ZVP_RECLOCK_CFG_PATH,
                                     &disk, sizeof(disk));
}

static bool is_auto_wb_mode(int mode)
{
    return mode == ZVP_RECLOCK_WB_MODE_AUTO || mode == ZVP_RECLOCK_WB_MODE_UW_AUTO;
}

static bool in_unlock_grace(const zvp_rec_lock_ctx_t *ctx, uint64_t now_ms)
{
    return ctx->last_unlock_ms != 0u &&
           now_ms >= ctx->last_unlock_ms &&
           (now_ms - ctx->last_unlock_ms) < ZVP_RECLOCK_GRACE_MS;
}

static void release_rec_locks(zvp_rec_lock_ctx_t *ctx, uint64_t now_ms, const char *reason)
{
    bool unlocked_any = false;
    int ael_rc = -999;
    int awb_rc = -999;

    if (ctx->rec_ae_locked) {
        if (ctx->ops.set_ael) {
            ael_rc = ctx->ops.set_ael(ZVP_RECLOCK_AEL_UNLOCKED);
        }
        ctx->rec_ae_locked = false;
        ctx->settle_expect_ae_unlock = true;
        unlocked_any = true;
    }
    if (ctx->rec_awb_locked) {
        if (!ctx->manual_awb_locked) {
            if (ctx->ops.set_awbl) {
                awb_rc = ctx->ops.set_awbl(false);
            }
            ctx->settle_expect_awb_unlock = true;
            unlocked_any = true;
        }
        ctx->rec_awb_locked = false;
    }
    ctx->rec_verify_stage = 0u;
    if (unlocked_any) {
        ctx->last_unlock_ms = now_ms;
        rl_logf(ctx, "[reclock] release_rec(%s) ael_rc=%d awb_rc=%d manual_awb=%d",
                reason ? reason : "?", ael_rc, awb_rc, ctx->manual_awb_locked ? 1 : 0);
    }
}

/* ============================================================================
 * 2. 公开接口
 * ========================================================================== */

int zvp_rec_lock_init(zvp_rec_lock_ctx_t *ctx, const zvp_rec_lock_ops_t *ops)
{
    if (!ctx) {
        return -EINVAL;
    }
    memset(ctx, 0, sizeof(*ctx));
    if (ops) {
        ctx->ops = *ops;
    }
    cfg_load(ctx);
    ctx->initialized = true;
    rl_logf(ctx, "[reclock] init mode=%s(%u)", mode_tag(ctx->mode), (unsigned)ctx->mode);
    return 0;
}

void zvp_rec_lock_release_all(zvp_rec_lock_ctx_t *ctx, uint64_t now_ms, const char *reason)
{
    if (!ctx) {
        return;
    }
    bool had_any = ctx->rec_ae_locked || ctx->rec_awb_locked || ctx->manual_awb_locked;
    if (!had_any) {
        return;
    }

    int ael_rc = -999;
    int awb_rc = -999;

    if (ctx->rec_ae_locked) {
        if (ctx->ops.set_ael) {
            ael_rc = ctx->ops.set_ael(ZVP_RECLOCK_AEL_UNLOCKED);
        }
        ctx->rec_ae_locked = false;
    }
    if (ctx->rec_awb_locked || ctx->manual_awb_locked) {
        if (ctx->ops.set_awbl) {
            awb_rc = ctx->ops.set_awbl(false);
        }
        ctx->rec_awb_locked = false;
        ctx->manual_awb_locked = false;
    }
    ctx->last_unlock_ms = now_ms;
    ctx->settle_check_pending = false;
    rl_logf(ctx, "[reclock] release_all(%s) ael_rc=%d awb_rc=%d",
            reason ? reason : "?", ael_rc, awb_rc);
}

void zvp_rec_lock_shutdown(zvp_rec_lock_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx) {
        return;
    }
    zvp_rec_lock_release_all(ctx, now_ms, "shutdown");
    ctx->initialized = false;
}

void zvp_rec_lock_set_mode(zvp_rec_lock_ctx_t *ctx, zvp_rec_lock_mode_t mode, uint64_t now_ms)
{
    if (!ctx) {
        return;
    }
    if ((uint32_t)mode >= (uint32_t)ZVP_REC_LOCK_MODE_COUNT) {
        mode = ZVP_REC_LOCK_OFF;
    }
    ctx->mode = mode;
    cfg_save(ctx);

    /* 若在录像途中切到不含 AE/AWB 的模式，立刻释放对应录像自动锁 */
    bool want_ae  = (mode == ZVP_REC_LOCK_AE  || mode == ZVP_REC_LOCK_BOTH);
    bool want_awb = (mode == ZVP_REC_LOCK_AWB || mode == ZVP_REC_LOCK_BOTH);
    if (!want_ae && ctx->rec_ae_locked) {
        if (ctx->ops.set_ael) {
            (void)ctx->ops.set_ael(ZVP_RECLOCK_AEL_UNLOCKED);
        }
        ctx->rec_ae_locked = false;
        ctx->last_unlock_ms = now_ms;
    }
    if (!want_awb && ctx->rec_awb_locked) {
        if (!ctx->manual_awb_locked && ctx->ops.set_awbl) {
            (void)ctx->ops.set_awbl(false);
        }
        ctx->rec_awb_locked = false;
        ctx->last_unlock_ms = now_ms;
    }
    rl_logf(ctx, "[reclock] set_mode=%s(%u)", mode_tag(mode), (unsigned)mode);
}

zvp_rec_lock_mode_t zvp_rec_lock_cycle_mode(zvp_rec_lock_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx) {
        return ZVP_REC_LOCK_OFF;
    }
    zvp_rec_lock_mode_t next = (zvp_rec_lock_mode_t)(((uint32_t)ctx->mode + 1u) %
                                                     (uint32_t)ZVP_REC_LOCK_MODE_COUNT);
    zvp_rec_lock_set_mode(ctx, next, now_ms);
    return next;
}

bool zvp_rec_lock_is_awb_locked(const zvp_rec_lock_ctx_t *ctx)
{
    return ctx && (ctx->rec_awb_locked || ctx->manual_awb_locked);
}

bool zvp_rec_lock_needs_fast_tick(const zvp_rec_lock_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized) {
        return false;
    }
    return ctx->mode != ZVP_REC_LOCK_OFF ||
           ctx->rec_ae_locked ||
           ctx->rec_awb_locked ||
           ctx->manual_awb_locked;
}

int zvp_rec_lock_toggle_manual_awb(zvp_rec_lock_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    if (!ctx->ops.set_awbl) {
        return -ENOSYS;
    }

    if (ctx->manual_awb_locked || ctx->rec_awb_locked) {
        int rc = ctx->ops.set_awbl(false);
        ctx->manual_awb_locked = false;
        ctx->rec_awb_locked = false;
        ctx->last_unlock_ms = now_ms;
        rl_logf(ctx, "[reclock] manual_awb -> OFF rc=%d", rc);
        return (rc == 0) ? 0 : rc;
    }

    int wb_mode = 0;
    bool wb_ok = ctx->ops.read_wb_mode && ctx->ops.read_wb_mode(&wb_mode);
    if (!wb_ok || !is_auto_wb_mode(wb_mode)) {
        rl_logf(ctx, "[reclock] manual_awb skip (not AWB: ok=%d mode=%d)",
                wb_ok ? 1 : 0, wb_mode);
        return -EINVAL;
    }

    int rc = ctx->ops.set_awbl(true);
    if (rc != 0) {
        rl_logf(ctx, "[reclock] manual_awb -> ON failed rc=%d", rc);
        return rc;
    }
    ctx->manual_awb_locked = true;
    ctx->manual_awb_lock_ms = now_ms;
    rl_logf(ctx, "[reclock] manual_awb -> ON");
    return 1;
}

bool zvp_rec_lock_tick(zvp_rec_lock_ctx_t *ctx, uint64_t now_ms, bool guard_cleared)
{
    if (!ctx || !ctx->initialized || !guard_cleared) {
        return false;
    }

    bool active = (ctx->mode != ZVP_REC_LOCK_OFF) ||
                  ctx->prev_recording ||
                  ctx->rec_ae_locked ||
                  ctx->rec_awb_locked ||
                  ctx->manual_awb_locked ||
                  ctx->settle_check_pending;
    if (!active) {
        return false;
    }

    if (ctx->last_poll_ms != 0u && now_ms >= ctx->last_poll_ms &&
        (now_ms - ctx->last_poll_ms) < ZVP_RECLOCK_POLL_MS) {
        return false;
    }
    ctx->last_poll_ms = now_ms;

    bool prev_awb_vis = zvp_rec_lock_is_awb_locked(ctx);
    bool rec = ctx->ops.is_recording ? ctx->ops.is_recording() : false;

    /* 1. 上升沿：进入录像 */
    if (rec && !ctx->prev_recording) {
        ctx->prev_recording = true;
        ctx->rec_start_ms = now_ms;
        ctx->last_apply_ms = now_ms;
        ctx->rec_verify_stage = 0u;
        ctx->settle_check_pending = false;
        ctx->settle_expect_ae_unlock = false;
        ctx->settle_expect_awb_unlock = false;

        bool grace = in_unlock_grace(ctx, now_ms);
        bool want_ae  = (ctx->mode == ZVP_REC_LOCK_AE  || ctx->mode == ZVP_REC_LOCK_BOTH);
        bool want_awb = (ctx->mode == ZVP_REC_LOCK_AWB || ctx->mode == ZVP_REC_LOCK_BOTH);

        int ael_pre = ctx->ops.get_ael ? ctx->ops.get_ael() : -1;
        int awbl_pre = ctx->ops.get_awbl ? ctx->ops.get_awbl() : -1;
        int wb_mode = 0;
        bool wb_ok = ctx->ops.read_wb_mode ? ctx->ops.read_wb_mode(&wb_mode) : false;

        int ael_rc = -999;
        if (want_ae && ctx->ops.set_ael) {
            bool already_user_locked = !grace &&
                                       (ael_pre == ZVP_RECLOCK_AEL_LOCKED_NORMAL ||
                                        ael_pre == ZVP_RECLOCK_AEL_LOCKED_SPOT);
            if (!already_user_locked && (grace || ael_pre == ZVP_RECLOCK_AEL_UNLOCKED)) {
                ael_rc = ctx->ops.set_ael(ZVP_RECLOCK_AEL_LOCKED_NORMAL);
                ctx->rec_ae_locked = true;
            }
        }

        int awb_rc = -999;
        if (want_awb && ctx->ops.set_awbl && wb_ok && is_auto_wb_mode(wb_mode)) {
            if (!ctx->manual_awb_locked) {
                bool already_user_locked = !grace && (awbl_pre == ZVP_RECLOCK_AWBL_ON);
                if (!already_user_locked) {
                    awb_rc = ctx->ops.set_awbl(true);
                    if (awb_rc == 0) {
                        ctx->rec_awb_locked = true;
                    }
                }
            }
        }

        if (ctx->rec_ae_locked || ctx->rec_awb_locked) {
            ctx->rec_verify_stage = 1u;
        }

        rl_logf(ctx, "[reclock] REC_START mode=%s grace=%d wb=(%d,%d) pre=(ael=%d awbl=%d) "
                     "act=(ae=%d/%d awb=%d/%d manual=%d)",
                mode_tag(ctx->mode), grace ? 1 : 0,
                wb_ok ? 1 : 0, wb_mode, ael_pre, awbl_pre,
                ctx->rec_ae_locked ? 1 : 0, ael_rc,
                ctx->rec_awb_locked ? 1 : 0, awb_rc,
                ctx->manual_awb_locked ? 1 : 0);

        return zvp_rec_lock_is_awb_locked(ctx) != prev_awb_vis;
    }

    /* 1b. 录像中自适应回读核验：避开索尼编码器 0..450ms 盲区，每次补锁后至少隔 320ms 再验 */
    if (rec && ctx->rec_verify_stage != 0u && now_ms >= ctx->rec_start_ms) {
        uint64_t dt_start = now_ms - ctx->rec_start_ms;
        uint64_t dt_apply = (now_ms >= ctx->last_apply_ms) ? (now_ms - ctx->last_apply_ms) : 0u;
        uint64_t need_gap = (ctx->rec_verify_stage == 1u)
                                ? ZVP_RECLOCK_VERIFY_FIRST_MS
                                : ZVP_RECLOCK_VERIFY_GAP_MS;
        if (dt_start >= ZVP_RECLOCK_VERIFY_FIRST_MS && dt_apply >= need_gap) {
            uint8_t stage = ctx->rec_verify_stage;
            int ael_now = ctx->ops.get_ael ? ctx->ops.get_ael() : -1;
            int awbl_now = ctx->ops.get_awbl ? ctx->ops.get_awbl() : -1;
            bool need_ae = ctx->rec_ae_locked && ctx->ops.set_ael &&
                           (ael_now != ZVP_RECLOCK_AEL_LOCKED_NORMAL &&
                            ael_now != ZVP_RECLOCK_AEL_LOCKED_SPOT);
            bool need_awb = ctx->rec_awb_locked && !ctx->manual_awb_locked &&
                            ctx->ops.set_awbl && (awbl_now != ZVP_RECLOCK_AWBL_ON);
            if (!need_ae && !need_awb) {
                rl_logf(ctx, "[reclock] REC_LOCK_OK s%u dt=%llums ael=%d awbl=%d",
                        (unsigned)stage, (unsigned long long)dt_start, ael_now, awbl_now);
                ctx->rec_verify_stage = 0u;
            } else if (stage <= ZVP_RECLOCK_VERIFY_MAX_RETRY) {
                if (need_ae) (void)ctx->ops.set_ael(ZVP_RECLOCK_AEL_LOCKED_NORMAL);
                if (need_awb) (void)ctx->ops.set_awbl(true);
                ctx->last_apply_ms = now_ms;
                ctx->rec_verify_stage = (uint8_t)(stage + 1u);
                rl_logf(ctx, "[reclock] REC_VERIFY s%u dt=%llums gap=%llums ael=%d awbl=%d reapply=(ae=%d awb=%d)",
                        (unsigned)stage, (unsigned long long)dt_start, (unsigned long long)dt_apply,
                        ael_now, awbl_now, need_ae ? 1 : 0, need_awb ? 1 : 0);
            } else {
                rl_logf(ctx, "[reclock] REC_LOCK_TIMEOUT s%u dt=%llums ael=%d awbl=%d",
                        (unsigned)stage, (unsigned long long)dt_start, ael_now, awbl_now);
                ctx->rec_verify_stage = 0u;
            }
        }
    }

    /* 2. 下降沿：停止录像 */
    if (!rec && ctx->prev_recording) {
        ctx->prev_recording = false;
        ctx->stop_ms = now_ms;
        bool had_rec = ctx->rec_ae_locked || ctx->rec_awb_locked;
        release_rec_locks(ctx, now_ms, "rec_stop");
        if (had_rec) {
            ctx->settle_check_pending = true;
        }
        return zvp_rec_lock_is_awb_locked(ctx) != prev_awb_vis;
    }

    /* 3. 停录 1.5s 后回读一次原厂模型确认归位（残留锁定则自动补解一次） */
    if (!rec && ctx->settle_check_pending &&
        now_ms >= ctx->stop_ms &&
        (now_ms - ctx->stop_ms) >= ZVP_RECLOCK_SETTLE_CHECK_MS) {
        ctx->settle_check_pending = false;
        int ael_now = ctx->ops.get_ael ? ctx->ops.get_ael() : -1;
        int awbl_now = ctx->ops.get_awbl ? ctx->ops.get_awbl() : -1;
        bool fix_ae = false, fix_awb = false;
        if (ctx->settle_expect_ae_unlock && ctx->ops.set_ael &&
            ael_now == ZVP_RECLOCK_AEL_LOCKED_NORMAL) {
            (void)ctx->ops.set_ael(ZVP_RECLOCK_AEL_UNLOCKED);
            fix_ae = true;
        }
        if (ctx->settle_expect_awb_unlock && !ctx->manual_awb_locked &&
            ctx->ops.set_awbl && awbl_now == ZVP_RECLOCK_AWBL_ON) {
            (void)ctx->ops.set_awbl(false);
            fix_awb = true;
        }
        ctx->settle_expect_ae_unlock = false;
        ctx->settle_expect_awb_unlock = false;
        rl_logf(ctx, "[reclock] REC_STOP_SETTLED ael=%d awbl=%d manual_awb=%d retry=(ae=%d awb=%d)",
                ael_now, awbl_now, ctx->manual_awb_locked ? 1 : 0, fix_ae ? 1 : 0, fix_awb ? 1 : 0);
    }

    /* 4. 手动 AWB 锁自同步：若用户切出 AWB 模式或系统在 1.2s 宽限后自行解除，则同步熄灭 AWB-L 图标 */
    if (ctx->manual_awb_locked &&
        now_ms >= ctx->manual_awb_lock_ms &&
        (now_ms - ctx->manual_awb_lock_ms) >= ZVP_RECLOCK_GRACE_MS) {
        int wb_mode = 0;
        if (ctx->ops.read_wb_mode && ctx->ops.read_wb_mode(&wb_mode) &&
            !is_auto_wb_mode(wb_mode)) {
            ctx->manual_awb_locked = false;
            rl_logf(ctx, "[reclock] manual_awb cleared (wb_mode=%d)", wb_mode);
        } else if (ctx->ops.get_awbl && ctx->ops.get_awbl() == ZVP_RECLOCK_AWBL_OFF) {
            ctx->manual_awb_locked = false;
            rl_logf(ctx, "[reclock] manual_awb cleared (native awbl=OFF)");
        }
    }

    return zvp_rec_lock_is_awb_locked(ctx) != prev_awb_vis;
}

int zvp_rec_lock_reset_factory(zvp_rec_lock_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx) {
        return -EINVAL;
    }
    zvp_rec_lock_release_all(ctx, now_ms, "reset_factory");
    ctx->mode = ZVP_REC_LOCK_OFF;
    ctx->prev_recording = false;
    ctx->last_unlock_ms = 0u;
    ctx->settle_check_pending = false;
    if (ctx->ops.remove_file) {
        (void)ctx->ops.remove_file(ZVP_RECLOCK_CFG_PATH);
    }
    rl_logf(ctx, "[reclock] reset_factory -> OFF");
    return 0;
}
