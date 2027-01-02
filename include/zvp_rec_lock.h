#ifndef ZVP_REC_LOCK_H
#define ZVP_REC_LOCK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 录像自动锁定 AWB/AE 与手动 AWB 锁定模块 (Issue #124)
 *
 * 全链路走原厂 Linux 模型接口（viewUnified2.so -> libObj.so -> av-cam.bin），
 * 零 /dev/mem 写入、零固件偏移硬编码、零写入相机 NVRAM/Backup。
 * ========================================================================== */

#define ZVP_RECLOCK_CFG_PATH           "/setting/zvp/zvp_rec_lock.cfg"
#define ZVP_RECLOCK_CFG_MAGIC          0x524C434Bu /* "RLCK" */
#define ZVP_RECLOCK_CFG_VERSION        1u

#define ZVP_RECLOCK_POLL_MS            50u
#define ZVP_RECLOCK_GRACE_MS           1200u
#define ZVP_RECLOCK_VERIFY_FIRST_MS    500u  /* 实机实测: <300ms 处于编码器切换盲区会被丢弃 */
#define ZVP_RECLOCK_VERIFY_GAP_MS      320u  /* 实机实测: 两次回读间隔 >=267ms 才能看到异步生效 */
#define ZVP_RECLOCK_VERIFY_MAX_RETRY   4u
#define ZVP_RECLOCK_SETTLE_CHECK_MS    1500u

/* 原厂模型返回值约定 */
#define ZVP_RECLOCK_WB_MODE_AUTO       1
#define ZVP_RECLOCK_WB_MODE_UW_AUTO    11  /* 水下自动 / AWB 自动变体（实机日志 wb=(1,11)） */
#define ZVP_RECLOCK_AEL_LOCKED_NORMAL  0
#define ZVP_RECLOCK_AEL_UNLOCKED       1
#define ZVP_RECLOCK_AEL_LOCKED_SPOT    2
#define ZVP_RECLOCK_AWBL_OFF           1
#define ZVP_RECLOCK_AWBL_ON            2

typedef enum zvp_rec_lock_mode {
    ZVP_REC_LOCK_OFF  = 0, /* 关闭（默认） */
    ZVP_REC_LOCK_AWB  = 1, /* 仅录像自动锁定 AWB */
    ZVP_REC_LOCK_AE   = 2, /* 仅录像自动锁定 AE */
    ZVP_REC_LOCK_BOTH = 3, /* 录像自动同步锁定 AWB + AE */
    ZVP_REC_LOCK_MODE_COUNT = 4
} zvp_rec_lock_mode_t;

typedef struct zvp_rec_lock_ops {
    int  (*read_file)(const char *path, void *buf, size_t cap, size_t *out_len);
    int  (*atomic_write_file)(const char *dir, const char *path, const void *buf, size_t len);
    int  (*remove_file)(const char *path);
    bool (*is_recording)(void);
    bool (*read_wb_mode)(int *out_mode);
    int  (*get_ael)(void);
    int  (*set_ael)(int val);
    int  (*get_awbl)(void);
    int  (*set_awbl)(bool lock);
    void (*log_line)(const char *msg);
} zvp_rec_lock_ops_t;

typedef struct zvp_rec_lock_ctx {
    zvp_rec_lock_ops_t  ops;
    bool                initialized;
    zvp_rec_lock_mode_t mode;

    bool     prev_recording;
    bool     rec_ae_locked;
    bool     rec_awb_locked;
    bool     manual_awb_locked;

    uint64_t last_poll_ms;
    uint64_t last_unlock_ms;
    uint64_t manual_awb_lock_ms;
    uint64_t rec_start_ms;
    uint64_t last_apply_ms;
    uint64_t stop_ms;
    uint8_t  rec_verify_stage;   /* 0=完成, 1..VERIFY_MAX_RETRY+1=回读/补锁轮次 */
    bool     settle_check_pending;
    bool     settle_expect_ae_unlock;
    bool     settle_expect_awb_unlock;
} zvp_rec_lock_ctx_t;

int  zvp_rec_lock_init(zvp_rec_lock_ctx_t *ctx, const zvp_rec_lock_ops_t *ops);
void zvp_rec_lock_shutdown(zvp_rec_lock_ctx_t *ctx, uint64_t now_ms);

void zvp_rec_lock_set_mode(zvp_rec_lock_ctx_t *ctx, zvp_rec_lock_mode_t mode, uint64_t now_ms);
zvp_rec_lock_mode_t zvp_rec_lock_cycle_mode(zvp_rec_lock_ctx_t *ctx, uint64_t now_ms);

/* 轮询录制边沿并执行自动锁/解锁。返回 true 表示 AWB 锁态发生视觉变化（需同步状态浮窗）。 */
bool zvp_rec_lock_tick(zvp_rec_lock_ctx_t *ctx, uint64_t now_ms, bool guard_cleared);

/* 手动切换 AWB 锁定（变焦拨杆快捷键调用）。
 * 返回 1=已锁定, 0=已解锁, <0=失败（如非 AWB 模式返回 -EINVAL）。 */
int  zvp_rec_lock_toggle_manual_awb(zvp_rec_lock_ctx_t *ctx, uint64_t now_ms);

bool zvp_rec_lock_is_awb_locked(const zvp_rec_lock_ctx_t *ctx);
bool zvp_rec_lock_needs_fast_tick(const zvp_rec_lock_ctx_t *ctx);

void zvp_rec_lock_release_all(zvp_rec_lock_ctx_t *ctx, uint64_t now_ms, const char *reason);
int  zvp_rec_lock_reset_factory(zvp_rec_lock_ctx_t *ctx, uint64_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_REC_LOCK_H */
