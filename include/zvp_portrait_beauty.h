#ifndef ZVP_PORTRAIT_BEAUTY_H
#define ZVP_PORTRAIT_BEAUTY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 阶段 2：插件自研人像美颜引擎（回放一键美化 / 拍后自动美化，另存副本不覆盖原图）
 *
 * 特点：
 *   - 复用现有 tjpgd / zvp_dexp_encode_jpeg / zvp_dexp_exif_build_app1 / Fsys_* I/O
 *   - 默认处理 JPEG 内嵌高画质预览（1616x1080，RGB ~5.2MB），峰值内存 < 12MB，适配 ZV-E10
 *   - 纯 C 保边引导滤波磨皮（O(1) 滑窗）+ 自适应美白 + 肤色冷暖/红润 + 去油光
 *     + 双源人脸定位（原厂 40B 人脸坐标优先，自研肤色+眼部双峰定位兜底）+ 大眼 + 瘦脸
 *   - 严格只写 A:/ZVP/BEAUTY/（或 B:/ZVP/BEAUTY/），文件名 _BTY.JPG 递增，绝不覆盖原图
 * ========================================================================== */

#define ZVP_PB_DIR_ROOT_A        "A:/ZVP"
#define ZVP_PB_DIR_A             "A:/ZVP/BEAUTY"
#define ZVP_PB_DIR_ROOT_B        "B:/ZVP"
#define ZVP_PB_DIR_B             "B:/ZVP/BEAUTY"
#define ZVP_PB_SOFTWARE_TAG      "ZVE10-Plugin Beauty"
#define ZVP_PB_PATH_MAX          256u
#define ZVP_PB_NAME_MAX          96u
#define ZVP_PB_AUTO_QUIET_MS     350u
#define ZVP_PB_PRESET_SLOTS      4u
#define ZVP_PB_MAX_LIST_JPGS     64u
#define ZVP_PB_PRESET_FILE       "/setting/zvc/beauty_presets.cfg"

typedef struct zvp_pb_params {
    uint8_t smooth;     /* 磨皮强度 0..100（保边引导滤波） */
    uint8_t whiten;     /* 美白提亮 0..100（肤色软曲线） */
    int8_t  tone;       /* 肤色红润/冷暖 -50..+50（正暖粉，负冷白） */
    uint8_t deoil;      /* 去油光 0..100（肤色高光柔压） */
    uint8_t big_eye;    /* 大眼强度 0..100（需要双眼坐标） */
    uint8_t thin_face;  /* 瘦脸强度 0..100（需要人脸框） */
    uint8_t jpeg_q;     /* 输出 JPEG 质量 60..96（默认 90） */
    bool    auto_after; /* 拍后自动美化开关（默认关） */
} zvp_pb_params_t;

typedef struct zvp_pb_preset_store {
    uint8_t         active_slot;                  /* 0..3 当前选中的拍照/修图预设槽 */
    bool            used[ZVP_PB_PRESET_SLOTS];    /* 该槽位是否已由用户保存 */
    zvp_pb_params_t slots[ZVP_PB_PRESET_SLOTS];   /* P1..P4 用户自定义参数 */
} zvp_pb_preset_store_t;

typedef struct zvp_pb_face {
    bool     has_box;
    bool     has_eyes;
    uint16_t x, y, w, h;
    uint16_t lex, ley;
    uint16_t rex, rey;
    uint16_t eye_dist;
    uint8_t  source;    /* 0=none, 1=stock OBJEFFECT 40B, 2=auto detector */
} zvp_pb_face_t;

typedef enum zvp_pb_state {
    ZVP_PB_IDLE = 0,
    ZVP_PB_RUNNING,
    ZVP_PB_DONE,
    ZVP_PB_ERROR
} zvp_pb_state_t;

typedef struct zvp_pb_status {
    zvp_pb_state_t state;
    bool           busy;
    bool           auto_after;
    int            last_rc;
    uint32_t       last_ms;
    uint16_t       last_w;
    uint16_t       last_h;
    uint8_t        last_face_src;
    char           last_src_path[ZVP_PB_PATH_MAX];
    char           last_out_name[ZVP_PB_NAME_MAX];
    char           last_out_path[ZVP_PB_PATH_MAX];
    char           status_msg[128];
} zvp_pb_status_t;

typedef struct zvp_pb_ops {
    int  (*read_sd_range)(const char *path, size_t offset, void *buf, size_t len, size_t *out_len);
    int  (*write_sd_file)(const char *dir, const char *path, const void *buf, size_t len);
    int  (*mkdir)(const char *path);
    int  (*file_exists)(const char *path);
    int  (*scan_jpeg_offsets)(const char *path, size_t start_off,
                              uint64_t *out_offsets, int max_offsets, int *out_count);
    bool (*find_latest_jpg)(char *out_path, size_t cap);
    int  (*list_jpgs)(char (*out_paths)[ZVP_PB_PATH_MAX], int max_cnt);
    /* 可选硬件 JPEG 解码：out_max_w/h > 0 时可直接一步降采样输出 RGB888；失败返回非 0 自动回退软解 */
    int  (*hw_decode_jpg_rgb)(const uint8_t *jpg, size_t jpg_len,
                              int out_max_w, int out_max_h,
                              uint8_t **out_rgb, int *out_w, int *out_h);
    /* 可选硬件 JPEG 编码：输入 1920x1080 RGB888 + 可选 APP1 段，输出完整标准 JPEG；失败返回非 0 自动回退软编 */
    int  (*hw_encode_jpg_rgb)(const uint8_t *rgb, int w, int h, int quality,
                              const uint8_t *app1, size_t app1_len,
                              uint8_t **out_jpg, size_t *out_len);
    /* 可选全链路硬件直通：硬解->UYVY->原地美颜回调->硬编（零 RGB 转换 + 复用 DMM 池）；失败返回非 0 自动回退 */
    int  (*hw_transcode_jpg_uyvy)(const uint8_t *in_jpg, size_t in_len, int quality,
                                  const uint8_t *app1, size_t app1_len,
                                  int (*uyvy_fn)(uint8_t *uyvy, int w, int h, void *ctx),
                                  void *ctx,
                                  uint8_t **out_jpg, size_t *out_len);
    bool (*is_movie_recording)(void);
    bool (*is_dexp_active)(void);
    void (*log_msg)(const char *msg);
} zvp_pb_ops_t;

/* ----------------------------------------------------------------------------
 * 纯算法 / 工具 API（宿主 ctest 直接覆盖）
 * -------------------------------------------------------------------------- */
void zvp_pb_default_params(zvp_pb_params_t *p);
void zvp_pb_apply_preset_params(zvp_pb_params_t *p, int preset_id); /* 0=自然, 1=精致, 2=网红强力 */
void zvp_pb_sanitize_params(zvp_pb_params_t *p);

/* 生成不覆盖原图的输出目录与唯一路径（如 A:/ZVP/BEAUTY/DSC00637_BTY.JPG） */
int zvp_pb_build_output_path(const char *src_path,
                             int (*file_exists)(const char *path),
                             char *out_dir, size_t dir_cap,
                             char *out_path, size_t path_cap,
                             char *out_name, size_t name_cap);

/* 自动人脸框 + 眼部定位（纯 C YCbCr 肤色连通域 + 局部眼部双峰） */
bool zvp_pb_detect_face(const uint8_t *rgb, int w, int h, zvp_pb_face_t *out);

/* 核心原地人像美颜管线（RGB888，外部若提供有效 face 则优先使用，否则内部自动检测） */
int zvp_pb_apply_inplace(uint8_t *rgb, int w, int h,
                         const zvp_pb_params_t *params,
                         const zvp_pb_face_t *opt_face,
                         zvp_pb_face_t *out_used_face);

/* 核心原地人像美颜管线（UYVY 4:2:2 packed，零 RGB 转换，直连 BIONZ X 硬解/硬编） */
int zvp_pb_apply_inplace_uyvy(uint8_t *uyvy, int w, int h,
                              const zvp_pb_params_t *params,
                              const zvp_pb_face_t *opt_face,
                              zvp_pb_face_t *out_used_face);

/* 将原厂 OBJEFFECT 40B 人脸坐标按帧尺寸等比换算到目标图尺寸 */
bool zvp_pb_face_from_stock(uint16_t frame_w, uint16_t frame_h,
                            int dst_w, int dst_h,
                            uint16_t fx, uint16_t fy, uint16_t fw, uint16_t fh,
                            uint16_t lex, uint16_t ley, uint16_t rex, uint16_t rey,
                            uint8_t is_eye, zvp_pb_face_t *out);

/* 预览工作台：扫描 DCIM 下的 JPG 列表（按时间/文件名降序，最多 max_cnt 张，零解码） */
int zvp_pb_list_jpgs(char (*out_paths)[ZVP_PB_PATH_MAX], int max_cnt);

/* 预览工作台：同步读取当前/最新照片缩略图（等比 <= max_w x max_h，RGB888） */
int zvp_pb_preview_load(const char *src_path, int max_w, int max_h,
                        uint8_t **out_orig_rgb, int *out_w, int *out_h,
                        zvp_pb_face_t *out_face,
                        char *out_resolved_path, size_t path_cap);

/* 预览工作台：将原图/美颜图转为 RGB565（view_mode: 0=美颜后, 1=原图, 2=左右分屏） */
void zvp_pb_preview_to_rgb565(const uint8_t *orig_rgb, const uint8_t *bty_rgb,
                              int w, int h, int view_mode, uint16_t *out_565);

/* 硬件解码 UYVY 4:2:2 packed <-> RGB888（编译期 -O3 + 按需 4 核并行，零后台线程） */
void zvp_pb_uyvy_to_rgb_full(const uint8_t *uyvy, int w, int h, uint8_t *out_rgb);
void zvp_pb_uyvy_1080_to_480x270(const uint8_t *uyvy, uint8_t *out_rgb);
void zvp_pb_rgb_to_uyvy_1080(const uint8_t *rgb, int w, int h, uint8_t *out_uyvy_1088);

/* ----------------------------------------------------------------------------
 * 运行期生命周期与异步任务 API
 * -------------------------------------------------------------------------- */
int  zvp_pb_init(const zvp_pb_ops_t *ops);
void zvp_pb_shutdown(void);
void zvp_pb_on_power_quiesce(void);
void zvp_pb_reset_factory(void);

void zvp_pb_get_params(zvp_pb_params_t *out);
void zvp_pb_set_params(const zvp_pb_params_t *p);
void zvp_pb_set_preset(int preset_id);
void zvp_pb_set_auto_after(bool on);
void zvp_pb_get_status(zvp_pb_status_t *out);

/* 用户自定义预设槽（P1..P4，重启持久化） */
void zvp_pb_preset_store_init(zvp_pb_preset_store_t *s);
int  zvp_pb_preset_store_save_file(const zvp_pb_preset_store_t *s, const char *path);
int  zvp_pb_preset_store_load_file(zvp_pb_preset_store_t *s, const char *path);
void zvp_pb_get_preset_store(zvp_pb_preset_store_t *out);
int  zvp_pb_save_user_preset(int slot_idx);
int  zvp_pb_select_user_preset(int slot_idx);
int  zvp_pb_cycle_active_preset(int delta);

/* Fsys_Open 钩子零阻塞通知（seqlock 单槽） */
void zvp_pb_note_jpg_write(const char *path, int mode);
void zvp_pb_note_jpg_open(const char *path, int mode);

/* 触发异步美化任务：src_path=NULL 时优先取最近回放/打开/拍摄的 JPG，否则扫描最新 JPG */
int  zvp_pb_start_job(const char *src_path, const zvp_pb_face_t *opt_face);
bool zvp_pb_tick(uint64_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_PORTRAIT_BEAUTY_H */
