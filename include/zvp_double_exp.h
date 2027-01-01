#ifndef ZVP_DOUBLE_EXP_H
#define ZVP_DOUBLE_EXP_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * ZV-E10 双重曝光（Double Exposure）
 *
 * 纯逻辑状态机 + 纯整数像素管线（宿主 ctest 可直接单测），
 * 平台 I/O 与后台线程通过 zvp_dexp_platform_ops_t / 内部 pthread 解耦。
 *
 * 状态流转：
 *   IDLE -> ARMED_1（等待第 1 张）
 *        -> [Fsys_Open 记录 DCIM 目录 JPG + WriteStill seq + 150ms 静默]
 *        -> DECODE_GHOST（后台线程提取内嵌预览/降采样主图，生成 640x480 ARGB 鬼影）
 *        -> ARMED_2（取景叠加半透明鬼影，等待第 2 张）
 *        -> [第 2 张落盘]
 *        -> BLENDING（后台线程解码/混合/EXIF 改写/编码写入 A:/ZVP/DOUBLE/）
 *        -> ARMED_1（清空鬼影，保持武装态可继续下一组）
 *
 * 武装开关绝不跨开机持久化；仅持久化 blend/alpha/quality 配置。
 * ========================================================================== */

#define ZVP_DEXP_GHOST_W                640u
#define ZVP_DEXP_GHOST_H                480u
#define ZVP_DEXP_GHOST_PIXELS           (ZVP_DEXP_GHOST_W * ZVP_DEXP_GHOST_H)
#define ZVP_DEXP_GHOST_BYTES            (ZVP_DEXP_GHOST_PIXELS * 4u)
#define ZVP_DEXP_GHOST_RGB565_BYTES     (ZVP_DEXP_GHOST_PIXELS * 2u)

#define ZVP_DEXP_QUIET_MS               150u
#define ZVP_DEXP_CAPTURE_TIMEOUT_MS     3000u
#define ZVP_DEXP_TOAST_MS               3500u

#define ZVP_DEXP_DIR_ROOT_A             "A:/ZVP"
#define ZVP_DEXP_DIR_A                  "A:/ZVP/DOUBLE"
#define ZVP_DEXP_DIR_ROOT_B             "B:/ZVP"
#define ZVP_DEXP_DIR_B                  "B:/ZVP/DOUBLE"
#define ZVP_DEXP_SOFTWARE_TAG           "ZVE10-Plugin DoubleExp"
#define ZVP_DEXP_PATH_MAX               256u
#define ZVP_DEXP_NAME_MAX               96u
#define ZVP_DEXP_MAX_LIST_JPGS          64u

/* RGBA4444 16 阶离散透明度：0x00/0x44/0x66/0x99 对应 0/25/40/60% */
#define ZVP_DEXP_ALPHA_OFF_BYTE         0x00u
#define ZVP_DEXP_ALPHA_25_BYTE          0x44u
#define ZVP_DEXP_ALPHA_40_BYTE          0x66u
#define ZVP_DEXP_ALPHA_60_BYTE          0x99u

typedef enum zvp_dexp_state {
    ZVP_DEXP_IDLE = 0,
    ZVP_DEXP_ARMED_1,
    ZVP_DEXP_DECODE_GHOST,
    ZVP_DEXP_ARMED_2,
    ZVP_DEXP_BLENDING
} zvp_dexp_state_t;

typedef enum zvp_dexp_blend {
    ZVP_DEXP_BLEND_SCREEN = 0, /* 滤色（默认） */
    ZVP_DEXP_BLEND_LIGHTEN,    /* 变亮 */
    ZVP_DEXP_BLEND_AVERAGE,    /* 平均 */
    ZVP_DEXP_BLEND_WEIGHTED,   /* 加权 65/35 */
    ZVP_DEXP_BLEND_MULTIPLY,   /* 正片叠底 */
    ZVP_DEXP_BLEND_COUNT
} zvp_dexp_blend_t;

typedef enum zvp_dexp_alpha {
    ZVP_DEXP_ALPHA_OFF = 0,
    ZVP_DEXP_ALPHA_25,
    ZVP_DEXP_ALPHA_40,
    ZVP_DEXP_ALPHA_60,
    ZVP_DEXP_ALPHA_COUNT
} zvp_dexp_alpha_t;

typedef enum zvp_dexp_quality {
    ZVP_DEXP_QUALITY_STANDARD = 0, /* 内嵌预览 1.7MP，最稳 */
    ZVP_DEXP_QUALITY_HD,           /* 1/2 降采样 ~3000x2000，分配失败自动回退标准 */
    ZVP_DEXP_QUALITY_COUNT
} zvp_dexp_quality_t;

typedef enum zvp_dexp_err {
    ZVP_DEXP_ERR_NONE = 0,
    ZVP_DEXP_ERR_IN_PLAYBACK,
    ZVP_DEXP_ERR_RECORDING,
    ZVP_DEXP_ERR_FB_RUNNING,
    ZVP_DEXP_ERR_FBRK_ACTIVE,
    ZVP_DEXP_ERR_NO_JPG,
    ZVP_DEXP_ERR_NO_JPG_SECOND,
    ZVP_DEXP_ERR_READ_FAILED,
    ZVP_DEXP_ERR_DECODE_FAILED,
    ZVP_DEXP_ERR_ALLOC_FAILED,
    ZVP_DEXP_ERR_ENCODE_FAILED,
    ZVP_DEXP_ERR_WRITE_FAILED,
    ZVP_DEXP_ERR_CANCELED,
    ZVP_DEXP_ERR_PLAYBACK_ENTER,
    ZVP_DEXP_ERR_BUSY,
    ZVP_DEXP_ERR_POSE_ACTIVE
} zvp_dexp_err_t;

typedef struct zvp_dexp_config {
    uint8_t blend_mode;      /* zvp_dexp_blend_t */
    uint8_t ghost_alpha;     /* zvp_dexp_alpha_t（兼容旧偏好） */
    uint8_t quality;         /* zvp_dexp_quality_t */
    uint8_t ghost_alpha_pct; /* 自定义鬼影透明度 0..100（0=关闭） */
} zvp_dexp_config_t;

typedef struct zvp_dexp_jpeg_meta {
    uint16_t width;          /* 主图 SOF 尺寸 */
    uint16_t height;
    uint8_t  orientation;    /* EXIF Orientation 1..8，缺省 1 */
    size_t   app1_offset;    /* 主图 APP1 Exif 负载在文件中的偏移（不含 marker/length） */
    size_t   app1_len;
    bool     has_app1;
    size_t   preview_offset; /* 内嵌预览在文件中的绝对偏移 */
    size_t   preview_len;    /* 已知长度；0 表示未知（按 EOI 结束） */
    uint16_t preview_w;
    uint16_t preview_h;
    bool     has_preview;
} zvp_dexp_jpeg_meta_t;

typedef struct zvp_dexp_exif_info {
    uint32_t image_width;
    uint32_t image_length;
    uint32_t pixel_x_dimension;
    uint32_t pixel_y_dimension;
    uint16_t orientation;
    bool     has_orientation;
    char     software[64];
} zvp_dexp_exif_info_t;

/* 平台 I/O 与调度注入（宿主测试使用内存 mock） */
typedef struct zvp_dexp_platform_ops {
    int  (*read_sd_range)(const char *path, size_t offset, void *buf, size_t len, size_t *out_len);
    int  (*write_sd_file)(const char *dir, const char *path, const void *buf, size_t len);
    int  (*mkdir)(const char *path);
    int  (*file_exists)(const char *path);
    uint32_t (*get_write_still_seq)(void);
    bool (*take_noted_jpg)(char *out_path, size_t cap);
    bool (*is_playback_open)(void);
    bool (*is_movie_recording)(void);
    bool (*is_focus_bracket_running)(void);
    bool (*is_film_bracket_active)(void);
    bool (*is_pose_active)(void);
    void *(*alloc)(size_t size);
    void  (*free)(void *ptr);
    /* 可选：单句柄顺序扫描 JPEG 内嵌 FFD8FF 候选偏移，降低 Fsys_Open 次数 */
    int  (*scan_jpeg_offsets)(const char *path, size_t start_off,
                              uint64_t *out_offsets, int max_offsets, int *out_count);
    /* 可选：释放鬼影缓冲前立即解绑 LVGL 图像源并隐藏控件，避免 UAF（仅 UI 线程调用） */
    void  (*before_ghost_free)(void);
    /* 可选：扫描 DCIM/100MSDCF 下的 JPG 列表（按时间/文件名降序，零解码） */
    int  (*list_jpgs)(char (*out_paths)[ZVP_DEXP_PATH_MAX], int max_cnt);
    /* 可选：BIONZ X 硬件 JPEG 解码（out_max_w/h=480/270 时直接一步缩略输出 RGB888） */
    int  (*hw_decode_jpg_rgb)(const uint8_t *jpg, size_t jpg_len,
                              int out_max_w, int out_max_h,
                              uint8_t **out_rgb, int *out_w, int *out_h);
    /* 可选：BIONZ X 硬件 JPEG 编码（输入 1920x1080 RGB888 + 含 FF E1 头的完整 APP1 段） */
    int  (*hw_encode_jpg_rgb)(const uint8_t *rgb, int w, int h, int quality,
                              const uint8_t *app1, size_t app1_len,
                              uint8_t **out_jpg, size_t *out_len);
    /* 可选：全链路 BIONZ X 硬件双图直通（硬解1 -> 硬解2 -> UYVY混合回调 -> 硬编） */
    int  (*hw_blend_jpg_uyvy)(const uint8_t *jpg1, size_t len1,
                              const uint8_t *jpg2, size_t len2,
                              int quality,
                              const uint8_t *app1, size_t app1_len,
                              int (*blend_fn)(uint8_t *dst_uyvy, const uint8_t *src_uyvy,
                                              int w, int h, void *ctx),
                              void *ctx,
                              uint8_t **out_jpg, size_t *out_len);
    void  (*log_msg)(const char *msg);
} zvp_dexp_platform_ops_t;

typedef struct zvp_dexp_ctx {
    bool initialized;
    zvp_dexp_platform_ops_t ops;
    zvp_dexp_config_t cfg;

    zvp_dexp_state_t state;
    zvp_dexp_err_t   last_err;
    char status_msg[128];

    char first_path[ZVP_DEXP_PATH_MAX];
    char second_path[ZVP_DEXP_PATH_MAX];

    char last_output_name[ZVP_DEXP_NAME_MAX];
    char last_output_path[ZVP_DEXP_PATH_MAX];
    uint32_t last_blend_ms;

    char toast_msg[128];
    uint64_t toast_until_ms;

    /* 鬼影缓冲（RGB565 紧凑尺寸，配合 LVGL image_opa 控制透明度，较 ARGB8888 省一半内存） */
    uint16_t *ghost_buf;
    bool ghost_ready;
    uint8_t ghost_alpha_byte;
    uint32_t ghost_generation;
    uint8_t ghost_orientation;
    uint16_t ghost_src_w;
    uint16_t ghost_src_h;
    uint16_t ghost_w;
    uint16_t ghost_h;
    int16_t  ghost_x;
    int16_t  ghost_y;

    /* 拍摄路径捕获窗口 */
    uint32_t base_write_seq;
    bool write_pending;
    bool path_seen;
    uint64_t write_seq_ms;
    uint64_t path_seen_ms;
    char pending_jpg_path[ZVP_DEXP_PATH_MAX];

    uint64_t state_enter_ms;
    uint64_t blend_start_ms;

    /* 后台 pthread 工作线程 */
    pthread_t worker_thread;
    bool worker_started;
    bool worker_stop;
    bool job_pending;
    bool job_active;
    bool job_done;
    volatile int job_cancel;
    int job_kind; /* 1 = ghost, 2 = blend */
    bool job_is_manual; /* true = 机内预览台主动发起的合成保存，完成后不干扰拍摄状态机 */
    bool manual_blending;
    bool manual_done_flag;
    int job_rc;
    zvp_dexp_config_t job_cfg;
    char job_path1[ZVP_DEXP_PATH_MAX];
    char job_path2[ZVP_DEXP_PATH_MAX];
    char job_out_name[ZVP_DEXP_NAME_MAX];
    char job_out_path[ZVP_DEXP_PATH_MAX];
    uint32_t job_out_ms;
    bool job_used_fallback;
    uint64_t job_start_ms;

    /* 同步原语 */
    pthread_mutex_t sync_mutex;
    pthread_cond_t sync_cond;
    bool sync_ready;
} zvp_dexp_ctx_t;

/* ----------------------------------------------------------------------------
 * 配置与状态机 API
 * -------------------------------------------------------------------------- */
void zvp_dexp_default_config(zvp_dexp_config_t *cfg);
void zvp_dexp_sanitize_config(zvp_dexp_config_t *cfg);
void zvp_dexp_set_config(zvp_dexp_ctx_t *ctx, const zvp_dexp_config_t *cfg);
int  zvp_dexp_init(zvp_dexp_ctx_t *ctx, const zvp_dexp_platform_ops_t *ops);
void zvp_dexp_shutdown(zvp_dexp_ctx_t *ctx);
int  zvp_dexp_reset_factory(zvp_dexp_ctx_t *ctx);

int  zvp_dexp_arm(zvp_dexp_ctx_t *ctx, uint64_t now_ms);
int  zvp_dexp_cancel(zvp_dexp_ctx_t *ctx, zvp_dexp_err_t err);
int  zvp_dexp_rewind_first(zvp_dexp_ctx_t *ctx, uint64_t now_ms);
bool zvp_dexp_tick(zvp_dexp_ctx_t *ctx, uint64_t now_ms);

bool zvp_dexp_is_active(const zvp_dexp_ctx_t *ctx);
bool zvp_dexp_ghost_visible(const zvp_dexp_ctx_t *ctx);
bool zvp_dexp_needs_fast_tick(const zvp_dexp_ctx_t *ctx, uint64_t now_ms);
void zvp_dexp_on_power_quiesce(zvp_dexp_ctx_t *ctx);

const char *zvp_dexp_state_name(zvp_dexp_state_t st);
const char *zvp_dexp_err_name(zvp_dexp_err_t err);
const char *zvp_dexp_blend_name(zvp_dexp_blend_t mode);
const char *zvp_dexp_alpha_name(zvp_dexp_alpha_t a);
const char *zvp_dexp_quality_name(zvp_dexp_quality_t q);
uint8_t zvp_dexp_alpha_byte(zvp_dexp_alpha_t a);
uint8_t zvp_dexp_alpha_pct_byte(uint8_t pct);
uint8_t zvp_dexp_alpha_enum_to_pct(zvp_dexp_alpha_t a);
zvp_dexp_alpha_t zvp_dexp_alpha_pct_to_enum(uint8_t pct);

/* Fsys_Open 钩子零阻塞原子路径记录（seqlock 单槽） */
void zvp_dexp_note_jpg_write(const char *path, int mode);
bool zvp_dexp_take_noted_jpg(char *out_path, size_t cap);
void zvp_dexp_reset_noted_jpg(void);

/* ----------------------------------------------------------------------------
 * 纯整数像素/JPEG/EXIF 管线 API（宿主单测可直接调用）
 * -------------------------------------------------------------------------- */
uint8_t zvp_dexp_blend_channel(uint8_t a, uint8_t b, zvp_dexp_blend_t mode);
/* 输出尺寸 = A 尺寸；B 若尺寸不同按最近邻对齐；结果原地写回 A */
void zvp_dexp_blend_inplace(uint8_t *a, int aw, int ah,
                            const uint8_t *b, int bw, int bh,
                            zvp_dexp_blend_t mode);
/* 将 RGB888 图像按 EXIF Orientation 摆正并等比居中写入 640x480 ARGB8888 鬼影缓冲 */
int zvp_dexp_build_ghost_argb(const uint8_t *rgb, int w, int h,
                              int orientation, uint8_t alpha,
                              uint32_t *out_argb, int gw, int gh);
/* 将 RGB888 图像按 EXIF Orientation 摆正并等比缩放到紧凑 dw x dh RGB565 缓冲（零黑边） */
int zvp_dexp_build_ghost_rgb565(const uint8_t *rgb, int w, int h,
                                int orientation, int max_w, int max_h,
                                uint16_t *out_rgb565,
                                int *out_dw, int *out_dh,
                                int *out_ox, int *out_oy);
/* 解析内存中的完整 JPEG：主图尺寸/APP1/EXIF Orientation/MPF 或内嵌 SOI 预览 */
int zvp_dexp_parse_jpeg_meta(const uint8_t *jpg, size_t len, zvp_dexp_jpeg_meta_t *out);
/* 在内存 JPEG 中提取内嵌预览（MPF 优先，其次最大有效内嵌 SOI/EOI） */
int zvp_dexp_extract_embedded_preview(const uint8_t *jpg, size_t len,
                                      const uint8_t **out_ptr, size_t *out_len,
                                      uint16_t *out_w, uint16_t *out_h);
/* 克隆并改写 APP1 Exif 负载（含 "Exif\0\0" 头）：尺寸 + Software，保留 Orientation */
int zvp_dexp_exif_build_app1(const uint8_t *src_payload, size_t src_len,
                             uint32_t width, uint32_t height,
                             const char *software,
                             uint8_t **out_payload, size_t *out_len);
int zvp_dexp_exif_parse_info(const uint8_t *app1_payload, size_t len,
                             zvp_dexp_exif_info_t *out);
/* 最小 Baseline YUV420/422 整数 JPEG 编码器（quality 1..100，subsample 420/422） */
int zvp_dexp_encode_jpeg(const uint8_t *rgb, int w, int h, int quality, int subsample,
                         const uint8_t *exif_app1, size_t exif_len,
                         uint8_t **out_jpg, size_t *out_len);
/* tjpgd 解码封装（scale 0..3 -> 1/1,1/2,1/4,1/8），返回 RGB888 缓冲区 */
int zvp_dexp_decode_jpeg_rgb(const uint8_t *jpg, size_t len, int scale,
                             uint8_t **out_rgb, int *out_w, int *out_h);
/* UYVY 4:2:2 packed <-> RGB888（BT.601 Full-Range 定点，供 BIONZ X 硬解/硬编复用） */
void zvp_dexp_uyvy_to_rgb_full(const uint8_t *uyvy, int w, int h, uint8_t *out_rgb);
void zvp_dexp_uyvy_1080_to_480x270(const uint8_t *uyvy, uint8_t *out_rgb);
void zvp_dexp_uyvy_1080_to_640x360(const uint8_t *uyvy, uint8_t *out_rgb);
void zvp_dexp_rgb_to_uyvy_1080(const uint8_t *rgb, int w, int h, uint8_t *out_uyvy);
/* 全链路 UYVY 域原地混合（Average/Weighted 纯线性零 RGB 转换，其余 2px 局部精确 BT.601 混合；4 核并行） */
void zvp_dexp_blend_uyvy_inplace(uint8_t *dst_uyvy, const uint8_t *src_uyvy,
                                 int w, int h, zvp_dexp_blend_t mode);

/* ----------------------------------------------------------------------------
 * 机内合成预览台 API（内置 8 槽 LRU 缩略图缓存，绝不做后台预解码）
 * -------------------------------------------------------------------------- */
int  zvp_dexp_list_jpgs(zvp_dexp_ctx_t *ctx, char (*out_paths)[ZVP_DEXP_PATH_MAX], int max_cnt);
int  zvp_dexp_preview_load(zvp_dexp_ctx_t *ctx, const char *path, int max_w, int max_h,
                           uint8_t **out_rgb, int *out_w, int *out_h, uint8_t *out_orient);
void zvp_dexp_preview_clear_cache(void);
/* view_mode: 0=合成效果, 1=图 A, 2=图 B, 3=左右分屏（左 A 右合成） */
void zvp_dexp_preview_render_rgb565(const uint8_t *a_rgb, int aw, int ah,
                                    const uint8_t *b_rgb, int bw, int bh,
                                    zvp_dexp_blend_t mode, int view_mode,
                                    uint16_t *out_565);
/* 从预览台发起后台高清合成导出到 A:/ZVP/DOUBLE/，绝不覆盖原图且不扰动当前武装状态 */
int  zvp_dexp_start_preview_blend(zvp_dexp_ctx_t *ctx, const char *path1,
                                  const char *path2, uint64_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_DOUBLE_EXP_H */
