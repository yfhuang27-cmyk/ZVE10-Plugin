#ifndef ZVP_SHARE_H
#define ZVP_SHARE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZVP_SHARE_INI_PATH          "/setting/zvc/share.ini"
#define ZVP_SHARE_DEFAULT_HTTP_PORT 8080u
#define ZVP_SHARE_MAX_MEDIA         16384u
#define ZVP_SHARE_STATUS_LEN        96u
#define ZVP_SHARE_CHANNEL_COUNT     12u
#define ZVP_SHARE_MAX_SCAN_APS      16u
#define ZVP_FTP_LIVE_VIDEO_MAX_BYTES (200u * 1024u * 1024u)
#define ZVP_SHARE_TOKEN_LEN         6u

typedef enum {
    ZVP_SHARE_WIFI_AP = 0,
    ZVP_SHARE_WIFI_STA = 1
} zvp_share_wifi_mode_t;

typedef enum {
    ZVP_SHARE_OFF = 0,
    ZVP_SHARE_STARTING = 1,
    ZVP_SHARE_READY = 2,
    ZVP_SHARE_STOPPING = 3,
    ZVP_SHARE_ERR = 4
} zvp_share_state_t;

typedef enum {
    ZVP_MEDIA_OTHER = 0,
    ZVP_MEDIA_JPG = 1,
    ZVP_MEDIA_ARW = 2,
    ZVP_MEDIA_MP4 = 3,
    ZVP_MEDIA_DOUBLE = 4,
    ZVP_MEDIA_LIVE = 5,
    ZVP_MEDIA_BEAUTY = 6
} zvp_share_media_kind_t;

typedef enum {
    ZVP_FTP_DEST_NETDISK = 0,
    ZVP_FTP_DEST_PHONE   = 1,
    ZVP_FTP_DEST_BOTH    = 2,
    ZVP_FTP_DEST_COUNT   = 3
} zvp_ftp_dest_t;

typedef enum {
    ZVP_FTP_WM_OFF        = 0,
    ZVP_FTP_WM_CORNER     = 1,
    ZVP_FTP_WM_CORNER_BR  = 2,
    ZVP_FTP_WM_FRAME      = 3,
    ZVP_FTP_WM_FRAME_EXIF = 4,
    ZVP_FTP_WM_FRAME_DARK = 5,
    ZVP_FTP_WM_GLASS      = 6,
    ZVP_FTP_WM_COUNT      = 7
} zvp_ftp_wm_style_t;

typedef enum {
    ZVP_FTP_LIVE_OFF  = 0,  /* 关闭 · 仅传照片 */
    ZVP_FTP_LIVE_ONLY = 1,  /* 仅实况 (4K MVIMG) */
    ZVP_FTP_LIVE_BOTH = 2,  /* 双导出 (4K实况 + rtmd 原片) */
    ZVP_FTP_LIVE_RAW  = 3,  /* 仅原片 (保留 rtmd 给 Gyroflow) */
    ZVP_FTP_LIVE_COUNT = 4
} zvp_ftp_live_mode_t;

typedef struct zvp_share_config {
    uint8_t  wifi_mode;       /* zvp_share_wifi_mode_t: AP / STA */
    uint8_t  ap_channel;      /* 默认 36 (5180 MHz) */
    uint8_t  ftp_enabled;
    uint8_t  ftp_auto_push;
    uint8_t  ftp_include_raw;
    uint8_t  ftp_dest;        /* zvp_ftp_dest_t: 0=netdisk 1=phone 2=both */
    uint8_t  auto_start;      /* 开机自动开启文件共享 (0=关, 1=开) */
    uint16_t http_port;       /* 默认 8080 */
    char     http_pin[8];     /* 固定访问 PIN（6 位数字）；空则每次开启随机生成 */
    char     ap_ssid[33];
    char     ap_pass[65];
    char     sta_ssid[33];
    char     sta_pass[65];
    char     ftp_url[128];
    char     ftp_user[48];
    char     ftp_pass[48];
    char     ftp_remote_dir[96];
    uint8_t  ftp_wm_style;    /* zvp_ftp_wm_style_t: 0=off .. 6=glass */
    uint8_t  ftp_live_video;  /* zvp_ftp_live_mode_t: 0=off, 1=live only, 2=both (live+raw), 3=raw only */
    uint8_t  pb_send_key;     /* 0=off, 1=REC(default), 2=Fn */
} zvp_share_config_t;

typedef struct zvp_share_media_item {
    char     path[96];        /* e.g. "A:/DCIM/100MSDCF/DSC00001.JPG" */
    char     name[32];
    char     folder[20];
    uint64_t size_bytes;
    uint16_t year;
    uint8_t  month;
    uint8_t  day;
    uint8_t  hour;
    uint8_t  min;
    uint8_t  sec;
    uint8_t  kind;            /* zvp_share_media_kind_t */
    uint8_t  dest_override;   /* 0=follow cfg.ftp_dest, 1=netdisk, 2=phone, 3=both */
    uint8_t  live_override;   /* 0=follow cfg.ftp_live_video, 1=live, 2=both, 3=raw */
} zvp_share_media_item_t;

typedef struct zvp_share_ap_item {
    char     ssid[33];
    int16_t  rssi;
    uint16_t freq;
    uint8_t  secured;
    uint8_t  pad;
} zvp_share_ap_item_t;

typedef struct zvp_share_ctx zvp_share_ctx_t;

typedef struct zvp_share_media_vec {
    zvp_share_media_item_t *items;
    uint32_t                count;
    uint32_t                capacity;
} zvp_share_media_vec_t;

typedef struct zvp_share_fs_entry {
    char     name[64];
    char     path[128];
    uint64_t size_bytes;
    uint8_t  is_dir;
    uint8_t  kind; /* zvp_share_media_kind_t */
} zvp_share_fs_entry_t;

typedef struct zvp_share_platform_ops {
    /* 同步启停 Wi-Fi（由异步任务线程或单测直接调用） */
    int (*wifi_up)(const zvp_share_config_t *cfg,
                   char *out_ip, size_t ip_cap,
                   char *out_ssid, size_t ssid_cap,
                   char *out_err, size_t err_cap);
    int (*wifi_down)(void);
    /* 可选异步启停回调；为 NULL 时直接在当前上下文同步执行 wifi_up/down */
    int (*async_request)(zvp_share_ctx_t *ctx, bool enable);
    /* 扫描周围 Wi-Fi 热点（含 5G/2.4G 与 RSSI）及从 SD 卡导入 zvp_wifi.conf */
    int (*scan_wifi)(zvp_share_ap_item_t *out_items, uint32_t max_items, uint32_t *out_count);
    int (*import_sd_wifi_conf)(char *buf, size_t cap, size_t *out_len);
    /* HTTP 网页相册与配置服务启停 */
    int (*http_start)(zvp_share_ctx_t *ctx, uint16_t port);
    void (*http_stop)(void);
    /* Phase 4: FTP 主动边拍边推队列与后台线程启停 */
    int (*ftp_start)(zvp_share_ctx_t *ctx);
    void (*ftp_stop)(void);
    int (*ftp_enqueue)(const zvp_share_media_item_t *item);
    int (*ftp_push_pending)(zvp_share_ctx_t *ctx);
    /* 扫描 A:/DCIM 照片与 PRIVATE/M4ROOT/CLIP 视频列表（动态扩容，无 512 硬上限） */
    int (*scan_dcim)(zvp_share_media_vec_t *io_vec, uint32_t max_items);
    /* 列出 SD 卡任意目录（path 为空或 "/" 时返回已挂载盘符） */
    int (*list_dir)(const char *dir_path, zvp_share_fs_entry_t *out_items, uint32_t max_items, uint32_t *out_count);
    /* Fsys 流式只读文件接口 */
    int (*open_ro)(const char *path, int *out_fh);
    int (*read_ro)(int fh, void *buf, uint32_t size);
    int (*seek_ro)(int fh, int64_t offset, int whence, int64_t *out_pos);
    int (*close_ro)(int fh);
    int (*stat_path)(const char *path, uint64_t *out_size, zvp_share_media_item_t *opt_time);
    /* 配置文件持久化 */
    int (*load_ini)(char *buf, size_t cap, size_t *out_len);
    int (*save_ini)(const char *buf, size_t len);
    void (*delete_ini)(void);
    /* 工具回调 */
    uint64_t (*mono_ms)(void);
    void (*log_msg)(const char *msg);
} zvp_share_platform_ops_t;

struct zvp_share_ctx {
    zvp_share_platform_ops_t ops;
    zvp_share_config_t cfg;
    volatile zvp_share_state_t state;
    volatile bool desired_enabled;
    volatile bool busy;
    volatile bool http_running;
    bool config_dirty;

    char active_ip[32];
    /* HTTPS 真的起来了才置 1：二维码里的 scheme 必须跟实际监听的协议一致 */
    bool https_on;
    char active_ssid[36];
    char status_text[ZVP_SHARE_STATUS_LEN];
    char last_error[ZVP_SHARE_STATUS_LEN];
    uint64_t last_op_ms;

    uint32_t media_count;
    uint32_t media_capacity;
    uint32_t media_jpg_count;
    uint32_t media_arw_count;
    uint32_t media_mp4_count;
    uint32_t media_double_count;
    uint32_t media_live_count;
    uint32_t media_beauty_count;
    uint64_t last_scan_ms;
    zvp_share_media_item_t *media_items;

    /* HTTP 实时传输遥测与会话访问令牌（固定 PIN 或随机 6 位数字） */
    volatile uint32_t http_last_kbps;
    volatile uint32_t http_active_reqs;
    volatile uint64_t http_bytes_sent;
    char              http_token[16];

    /* 周围 Wi-Fi 扫描结果（供插件内选路由器） */
    bool                wifi_reused;
    uint32_t            scan_ap_count;
    zvp_share_ap_item_t scan_aps[ZVP_SHARE_MAX_SCAN_APS];

    /* Phase 4: FTP 实时推送状态 */
    volatile bool     ftp_uploading;
    volatile uint32_t ftp_queued;
    volatile uint32_t ftp_sent_ok;
    volatile uint32_t ftp_sent_fail;
    volatile uint32_t ftp_last_kbps;
    volatile uint64_t ftp_cur_sent_bytes;
    volatile uint64_t ftp_cur_total_bytes;
    char              ftp_cur_file[36];
    char              ftp_status_text[64];
    char              pb_toast_text[64];
    uint64_t          pb_toast_until_ms;
    uint8_t           pb_toast_tone; /* 0=white, 1=amber, 2=green, 3=red */
    volatile uint32_t pb_batch_count;
};

void zvp_share_config_set_defaults(zvp_share_config_t *cfg);
int  zvp_share_config_parse_ini(zvp_share_config_t *cfg, const char *ini_text, size_t len);
int  zvp_share_config_format_ini(const zvp_share_config_t *cfg, char *out_buf, size_t cap, size_t *out_len);

const uint8_t *zvp_share_get_channels(size_t *out_count);
bool     zvp_share_is_valid_channel(uint8_t ch);
uint32_t zvp_share_channel_to_freq(uint8_t ch);
uint8_t  zvp_share_cycle_channel(uint8_t cur_ch, int delta);

zvp_share_media_kind_t zvp_share_classify_media(const char *filename);
zvp_share_media_kind_t zvp_share_classify_media_path(const char *path);
const char *zvp_share_media_kind_str(zvp_share_media_kind_t kind);
bool zvp_share_media_kind_is_jpeg(zvp_share_media_kind_t kind);
size_t zvp_share_find_jpeg_end(const uint8_t *buf, size_t len);
bool zvp_share_decode_fat_datetime(uint16_t fat_date, uint16_t fat_time,
                                   zvp_share_media_item_t *out);
int  zvp_share_media_vec_push(zvp_share_media_vec_t *vec,
                              const zvp_share_media_item_t *item,
                              uint32_t max_items);
void zvp_share_media_vec_free(zvp_share_media_vec_t *vec);
void zvp_share_free_media(zvp_share_ctx_t *ctx);
void zvp_share_sort_media_desc(zvp_share_media_item_t *items, uint32_t count);

void zvp_share_init(zvp_share_ctx_t *ctx, const zvp_share_platform_ops_t *ops);
int  zvp_share_load_config(zvp_share_ctx_t *ctx);
int  zvp_share_save_config(zvp_share_ctx_t *ctx);
int  zvp_share_set_enabled(zvp_share_ctx_t *ctx, bool enable);
int  zvp_share_toggle_wifi_mode(zvp_share_ctx_t *ctx);
int  zvp_share_select_channel(zvp_share_ctx_t *ctx, uint8_t ch);
int  zvp_share_refresh_media(zvp_share_ctx_t *ctx);
void zvp_share_complete_async(zvp_share_ctx_t *ctx, bool enable, int rc,
                              const char *ip, const char *ssid, const char *err);
int  zvp_share_full_reset(zvp_share_ctx_t *ctx);
void zvp_share_mark_quiesced(zvp_share_ctx_t *ctx);

/* Phase 2: 二维码格式化、EXIF 缩略图提取与 HTTP JSON/Range/鉴权纯逻辑辅助 */
void zvp_share_format_wifi_qr(const zvp_share_ctx_t *ctx, char *out_buf, size_t cap);
void zvp_share_format_url_qr(const zvp_share_ctx_t *ctx, char *out_buf, size_t cap);

void zvp_share_rotate_token(zvp_share_ctx_t *ctx);
bool zvp_share_token_matches(const zvp_share_ctx_t *ctx, const char *candidate);
bool zvp_share_extract_cookie_param(const char *cookie_hdr, const char *key,
                                    char *out, size_t cap);
bool zvp_share_check_http_auth(const zvp_share_ctx_t *ctx,
                               const char *query_token,
                               const char *hdr_token,
                               const char *cookie_hdr);
bool zvp_share_origin_matches_host(const char *origin_hdr, const char *host_hdr);

bool zvp_share_extract_thumb_range(const uint8_t *hdr, size_t hdr_len,
                                   zvp_share_media_kind_t kind,
                                   uint32_t *out_offset, uint32_t *out_len);

size_t zvp_share_url_decode(const char *src, size_t src_len, char *dst, size_t cap);
bool   zvp_share_parse_range(const char *range_hdr, uint64_t total_size,
                             uint64_t *out_start, uint64_t *out_end);
size_t zvp_share_build_media_json(const zvp_share_ctx_t *ctx, const char *type_filter,
                                  uint32_t offset, uint32_t limit,
                                  char *out_buf, size_t cap);
size_t zvp_share_build_media_json_ex(const zvp_share_ctx_t *ctx, const char *type_filter,
                                     const char *date_filter,
                                     uint32_t offset, uint32_t limit,
                                     char *out_buf, size_t cap);
size_t zvp_share_build_config_json(const zvp_share_ctx_t *ctx, char *out_buf, size_t cap);
int    zvp_share_apply_config_json(zvp_share_ctx_t *ctx, const char *json, size_t len);

/* Phase 4: FTP 推图控制、目标 URL 构造与进度 JSON */
bool   zvp_share_ftp_should_push_kind(const zvp_share_config_t *cfg, zvp_share_media_kind_t kind);
int    zvp_share_build_ftp_url(const zvp_share_config_t *cfg, const char *filename,
                               char *out_url, size_t cap);
size_t zvp_share_build_ftp_status_json(const zvp_share_ctx_t *ctx, char *out_buf, size_t cap);
int    zvp_share_toggle_ftp_auto(zvp_share_ctx_t *ctx);
int    zvp_share_toggle_ftp_live_video(zvp_share_ctx_t *ctx);
int    zvp_share_cycle_ftp_live_video(zvp_share_ctx_t *ctx, int delta);
const char *zvp_share_ftp_live_mode_slug(uint8_t mode);
int    zvp_share_resolve_ftp_target(const zvp_share_config_t *cfg,
                                    char *out_base_url, size_t base_cap,
                                    char *out_remote_dir, size_t dir_cap);
bool   zvp_share_is_ftp_watermark_on(const zvp_share_ctx_t *ctx);
int    zvp_share_toggle_ftp_watermark(zvp_share_ctx_t *ctx);
int    zvp_share_cycle_ftp_dest(zvp_share_ctx_t *ctx, int delta);
int    zvp_share_cycle_ftp_wm_style(zvp_share_ctx_t *ctx, int delta);
int    zvp_share_cycle_pb_send_key(zvp_share_ctx_t *ctx, int delta);
void   zvp_share_set_pb_toast(zvp_share_ctx_t *ctx, const char *text, uint8_t tone,
                              uint64_t now_ms, uint32_t dur_ms);
const char *zvp_share_ftp_dest_slug(uint8_t dest);
const char *zvp_share_ftp_wm_style_slug(uint8_t style);
int    zvp_share_toggle_auto_start(zvp_share_ctx_t *ctx);
int    zvp_share_trigger_ftp_push(zvp_share_ctx_t *ctx);
bool   zvp_share_ftp_is_running(void);
int    zvp_share_resolve_dcf_path(uint32_t dir_num, uint32_t file_num,
                                  char *out_path, size_t cap);
int    zvp_share_resolve_clip_path(const char *clip_name,
                                   char *out_path, size_t cap);

/* 传输优化辅助：ETag 指纹与综合状态 JSON */
size_t zvp_share_build_etag(const char *path, uint64_t size_bytes, char *out_buf, size_t cap);
size_t zvp_share_build_status_json(const zvp_share_ctx_t *ctx, char *out_buf, size_t cap);

/* 插件内选路由器 Wi-Fi：scan_results 解析、SD zvp_wifi.conf 导入与 STA 凭据保存 */
uint32_t zvp_share_parse_scan_results(const char *text, zvp_share_ap_item_t *out_items,
                                      uint32_t max_items);
bool   zvp_share_parse_wifi_conf_text(const char *text, size_t len,
                                      char *out_ssid, size_t ssid_cap,
                                      char *out_pass, size_t pass_cap);
int    zvp_share_scan_wifi(zvp_share_ctx_t *ctx);
int    zvp_share_import_sd_wifi_conf(zvp_share_ctx_t *ctx);
int    zvp_share_set_sta_credentials(zvp_share_ctx_t *ctx, const char *ssid, const char *pass,
                                     bool switch_to_sta);

#if !defined(ZVP_HOST_TEST)
int  zvp_share_http_start(zvp_share_ctx_t *ctx, uint16_t port);
void zvp_share_http_stop(void);
int  zvp_share_ftp_start(zvp_share_ctx_t *ctx);
void zvp_share_ftp_stop(void);
int  zvp_share_ftp_enqueue(const zvp_share_media_item_t *item);
int  zvp_share_ftp_push_pending(zvp_share_ctx_t *ctx);
void zvp_share_plat_shutdown(void);
void zvp_share_plat_quiesce(void);
void zvp_share_plat_on_resume(void);
bool zvp_share_plat_is_wifi_active(void);
int  zvp_bridge_init_share_ops(zvp_share_platform_ops_t *out_ops);
#endif

#ifdef __cplusplus
}
#endif

#endif /* ZVP_SHARE_H */
