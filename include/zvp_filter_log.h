#ifndef ZVP_FILTER_LOG_H
#define ZVP_FILTER_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 滤镜记录模块 (Filter Record / Issue #74)：
 *  - 在 Fsys_Open(mode & 2) 零阻塞捕获 DCIM 照片写盘路径 (.JPG/.JPEG/.ARW/.HIF)；
 *  - 在机内日志输出 `[cap] DSCxxxx.JPG <- slot=N SHORT_NAME ...`；
 *  - 同时在 SD 卡 `A:/ZVP/filter_log.csv` 追加 UTF-8 CSV 映射记录，供电脑读卡直查。 */

#define ZVP_FLOG_CFG_PATH       "/setting/zvp/zvp_filter_log.cfg"
#define ZVP_FLOG_CFG_MAGIC      0x464C4F47u /* "FLOG" */
#define ZVP_FLOG_CFG_VERSION    1u
#define ZVP_FLOG_PATH_MAX       256u
#define ZVP_FLOG_QUEUE_CAP      16u
#define ZVP_FLOG_RECENT_DEDUP   4u
#define ZVP_FLOG_DEDUP_MS       3000u

typedef struct zvp_filter_log_snap {
    uint32_t slot;          /* 0=原厂 STOCK, 1..64=滤镜槽位 */
    char     short_name[16];
    char     look_name[64];
    uint16_t strength_pct;  /* 10..200 */
    int8_t   contrast;
    int8_t   highlights;
    int8_t   shadows;
    uint8_t  fade;
    int8_t   saturation;
    int8_t   sharpness;     /* 127=原厂锐度, -5..+5=自定义 */
    uint8_t  grain;
    uint8_t  soft;
    int8_t   wb_ba;
    int8_t   wb_gm;
} zvp_filter_log_snap_t;

typedef struct zvp_filter_log_ops {
    int  (*read_file)(const char *path, void *buf, size_t cap, size_t *out_len);
    int  (*atomic_write_file)(const char *dir, const char *path, const void *buf, size_t len);
    int  (*remove_file)(const char *path);
    int  (*append_sd_file_hdr)(const char *dir, const char *path,
                               const void *hdr, size_t hdr_len,
                               const void *data, size_t data_len);
    int  (*read_sd_head)(const char *path, void *buf, size_t cap, size_t *out_len);
    int  (*read_sd_tail)(const char *path, void *buf, size_t cap, size_t *out_len);
    bool (*read_lut_snapshot)(zvp_filter_log_snap_t *out_snap);
    void (*log_line)(const char *msg);
} zvp_filter_log_ops_t;

typedef struct zvp_flog_dedup_entry {
    uint32_t hash;
    uint64_t ts_ms;
} zvp_flog_dedup_entry_t;

typedef struct zvp_filter_log_ctx {
    bool     initialized;
    bool     enabled;
    uint64_t last_poll_ms;
    uint32_t recorded_count;
    uint32_t failed_count;
    uint32_t dropped_count;
    uint32_t last_slot;
    char     last_file[40];
    char     last_look[24];
    char     last_sd_path[64];
    uint8_t  dedup_next;
    zvp_flog_dedup_entry_t recent[ZVP_FLOG_RECENT_DEDUP];
    zvp_filter_log_ops_t   ops;
} zvp_filter_log_ctx_t;

/* 公共纯逻辑与钩子接口 */
bool zvp_filter_log_is_photo_path(const char *path);
void zvp_filter_log_note_photo_write(const char *path, int mode);
bool zvp_filter_log_pop_noted_path(char *out_path, size_t cap);
void zvp_filter_log_reset_queue(void);

size_t zvp_filter_log_format_cap_line(char *out, size_t cap,
                                      const char *filename,
                                      const zvp_filter_log_snap_t *snap);
size_t zvp_filter_log_format_csv_line(char *out, size_t cap,
                                      const char *filename,
                                      const char *full_path,
                                      const zvp_filter_log_snap_t *snap,
                                      uint64_t uptime_ms);
const char *zvp_filter_log_csv_header(size_t *out_len);

/* 模块生命周期与控制 */
int  zvp_filter_log_init(zvp_filter_log_ctx_t *ctx, const zvp_filter_log_ops_t *ops);
void zvp_filter_log_shutdown(zvp_filter_log_ctx_t *ctx);
bool zvp_filter_log_toggle(zvp_filter_log_ctx_t *ctx);
void zvp_filter_log_set_enabled(zvp_filter_log_ctx_t *ctx, bool enabled);
int  zvp_filter_log_reset_factory(zvp_filter_log_ctx_t *ctx);
bool zvp_filter_log_tick(zvp_filter_log_ctx_t *ctx, uint64_t now_ms);

/* 查询某张照片对应的插件滤镜短名（回放角标用；未命中或原厂 slot=0 返回 false）。 */
bool zvp_filter_log_lookup_name(const char *photo_path, char *out_name, size_t cap);
void zvp_filter_log_cache_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_FILTER_LOG_H */
