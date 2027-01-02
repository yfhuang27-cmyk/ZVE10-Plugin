#ifndef ZVP_PB_FOCUS_H
#define ZVP_PB_FOCUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ============================================================================
 * 回放对焦框（Playback Focus Frame）
 *
 * 数据来源：JPEG 的 Sony MakerNote
 *   0x2027 FocusLocation  int16u[4] = { refW, refH, x, y }
 *          ExifTool 注释：相机记录的对焦位置，专供「回放放大起始位置」使用；
 *          取不到时回放会退回画面中心。
 *   0x2037 FocusFrameSize int16u[3] = { w, h, valid }（valid == 257）
 *          w/h 与 0x2027 使用同一参考坐标系。
 *
 * 相机菜单「放大初始位置 = 对焦位置」用的就是这份数据，因此对任意一张
 * 机内拍摄的 JPEG 都成立，不依赖插件在拍摄时是否在线。
 * ========================================================================== */

#define ZVP_PB_FOCUS_PATH_MAX        192
#define ZVP_PB_FOCUS_REOPEN_MIN_MS   250u
#define ZVP_PB_FOCUS_REMOVE_QUIET_MS 1200u

/* 无 0x2037 FocusFrameSize 时的默认对焦框尺寸（横拍）。
 * 竖拍（Orientation 5..8）会交换成 DEF_FRAME_H x DEF_FRAME_W。 */
#define ZVP_PB_FOCUS_DEF_FRAME_W 44
#define ZVP_PB_FOCUS_DEF_FRAME_H 32

typedef struct zvp_pb_focus_info {
    bool     valid;
    int32_t  img_w;        /* JPEG SOF / EXIF 像素宽（未旋转） */
    int32_t  img_h;
    int32_t  ref_w;        /* 0x2027 的参考坐标系宽高 */
    int32_t  ref_h;
    int32_t  cx;           /* 对焦点中心（参考系） */
    int32_t  cy;
    int32_t  fw;           /* 对焦框宽高（参考系），0 表示未记录 */
    int32_t  fh;
    uint8_t  orientation;  /* EXIF Orientation 1..8，缺省 1 */
} zvp_pb_focus_info_t;

/* 纯逻辑：解析 JPEG 头部（EXIF + Sony MakerNote）。
 * 返回 0 表示解析到有效对焦点；-1 表示无 EXIF；-2 表示无 Sony MakerNote；
 * -3 表示 MakerNote 中没有可用的 0x2027。 */
int zvp_pb_focus_parse_jpeg(const uint8_t *buf, size_t len, zvp_pb_focus_info_t *out);

/* 纯逻辑：把参考系对焦点映射到屏幕矩形（含 EXIF 旋转）。
 * rotated_180 为 true 时对最终矩形再做一次整屏 180° 倒置
 * （x -> screen_w - x - w, y -> screen_h - y - h），用于屏幕翻折场景。
 * 返回 false 表示数据不可显示。 */
bool zvp_pb_focus_map_screen_ex(const zvp_pb_focus_info_t *info,
                                int screen_w, int screen_h,
                                bool rotated_180,
                                int *out_x, int *out_y, int *out_w, int *out_h);

/* 等价于 map_screen_ex(..., rotated_180 = false)。 */
bool zvp_pb_focus_map_screen(const zvp_pb_focus_info_t *info,
                             int screen_w, int screen_h,
                             int *out_x, int *out_y, int *out_w, int *out_h);

/* 纯逻辑：EXIF Orientation(1..8) → 回放显示角（0/90/180/270，顺时针）。
 * 该角度与 map_screen() 内部使用的坐标变换严格一致：
 *   Orientation 6 → 90、Orientation 8 → 270、Orientation 3 → 180，
 *   Orientation 2/4（纯镜像）与 5/7（转置）取最接近的 0/90/180/270 档。
 * 越界输入按 1 处理（返回 0）。 */
int zvp_pb_focus_orient_to_deg(uint8_t orientation);

/* 纯逻辑：显示角 → 用于 map_screen() 的等效 EXIF Orientation。
 * deg 取 0/90/180/270 的最近档（自动取模归一），其余角度按 0 处理。 */
uint8_t zvp_pb_focus_deg_to_orient(int deg);

/* 纯逻辑：由相机备份区 5 个旋转相关字节折算「显示角索引」(0..3)。
 * 算法还原自 libObj.so 反汇编（见 zvp_pb_focus.c 注释）。
 * 参数：jpeg_deg = backup(0x1014)、rotate_deg = backup(0x101b)、
 *       disp_deg = backup(0x1015)、flag_1013 = backup(0x1013)、
 *       disp_orient = backup(0x106b)。
 * 返回 0..3；输入非法（rotate_deg / jpeg_deg 超出 0..3）返回 -1，
 * 调用方应回退到 EXIF Orientation 推导。 */
int zvp_pb_focus_live_rot_index(uint8_t jpeg_deg, uint8_t rotate_deg,
                                uint8_t disp_deg, uint8_t flag_1013,
                                uint8_t disp_orient);

typedef enum zvp_pbf_media_kind {
    ZVP_PBF_MEDIA_IGNORE = 0,     /* 非媒体文件（系统音、配置等） */
    ZVP_PBF_MEDIA_PHOTO_JPEG = 1, /* DCIM 目录下的照片 JPEG（解析 0x2027） */
    ZVP_PBF_MEDIA_CLEAR = 2       /* THMBNL 缩略图 / RAW / 视频等，触发清框 */
} zvp_pbf_media_kind_t;

/* 纯逻辑：按路径分类媒体类型（仅 DCIM 下非 THMBNL 的 .JPG 为照片，
 * THMBNL 目录下 .JPG 直接视作非照片媒体清框且不读文件头）。 */
zvp_pbf_media_kind_t zvp_pb_focus_classify_path(const char *path);

/* 纯逻辑：判断两路径去扩展名后的主路径是否一致（忽略斜杠方向与 ASCII 大小写）。 */
bool zvp_pb_focus_same_stem(const char *a, const char *b);

/* 纯逻辑：判断新打开的 path 是否为与当前或待处理照片同主名的伴生 .ARW（应保留框）。 */
bool zvp_pb_focus_is_companion_raw(const char *path,
                                   const char *cur_path,
                                   const char *pending_path,
                                   bool pending_clear);

/* 纯逻辑：同路径重读过滤。
 * 当 0xe49750 实时显示角 Hook 已安装且当前帧已有效解析（cur_valid）时，
 * 同路径直接跳过读卡；未装 Hook 时退回 ZVP_PB_FOCUS_REOPEN_MIN_MS 限流保护。 */
bool zvp_pb_focus_should_skip_reopen(bool hook_installed,
                                     bool cur_valid,
                                     const char *path,
                                     const char *cur_path,
                                     uint64_t now_ms,
                                     uint64_t last_parse_ms);

/* 纯逻辑：待读队列与删图静默窗状态（实机在自旋锁保护下调用，host 单测直调）。 */
typedef struct zvp_pbf_queue {
    char     pending_path[ZVP_PB_FOCUS_PATH_MAX];
    char     pending_clear_path[ZVP_PB_FOCUS_PATH_MAX];
    char     locked_cur_path[ZVP_PB_FOCUS_PATH_MAX];
    uint32_t pending_seq;
    int      pending_mode;
    bool     pending_clear;
    bool     clear_cur_frame;
    uint64_t remove_quiet_until_ms;
} zvp_pbf_queue_t;

void zvp_pbf_queue_reset(zvp_pbf_queue_t *q);
void zvp_pbf_queue_note_open(zvp_pbf_queue_t *q, const char *path, int mode);
bool zvp_pbf_queue_note_remove(zvp_pbf_queue_t *q,
                               const char *path,
                               uint64_t now_ms,
                               bool *out_canceled_pending,
                               bool *out_cleared_cur);
bool zvp_pbf_queue_take(zvp_pbf_queue_t *q,
                        uint64_t now_ms,
                        char *out_path,
                        size_t out_sz,
                        int *out_mode,
                        bool *out_clear,
                        char *clear_path,
                        size_t clear_sz,
                        bool *out_quiet_suppressed);

/* 平台侧：功能总开关（默认开启）。
 * 关闭时立即清空当前对焦框并隐藏浮层，同时让 note_open() / tick() 直接
 * 短路返回，不再为每张回放图去读 SD 卡头部。
 * 开启后需等下一次 JPEG 打开（切图 / 旋转 / 放大退出）才会重新解析。 */
void zvp_pb_focus_set_enabled(bool enabled);
bool zvp_pb_focus_is_enabled(void);

/* 纯逻辑：把持久化字段解析成开关值。
 * field_present == false 表示读到的是没有该字段的旧版配置（文件更短），
 * 此时必须按默认值「开启」处理，不能因为缺字段就把功能关掉。 */
bool zvp_pb_focus_enabled_from_prefs(bool field_present, uint8_t value);

/* 纯逻辑：是否允许显示对焦框。三个条件必须同时成立：
 * 功能开关打开、已解析到对焦点、当前处于单图预览。
 * 平台侧 screen_rect() / is_active() 共用此判定，host 测试也直接压它，
 * 保证「关掉开关就一定不画框」这条规则只有一处实现。 */
bool zvp_pb_focus_should_show(bool enabled, bool has_frame, bool preview_visible);

/* 平台侧：记录一次 JPEG 打开 / 文件删除（任意线程可调用，只更新无阻塞队列）。 */
void zvp_pb_focus_note_open(const char *path);
void zvp_pb_focus_note_open_ex(const char *path, int mode);
void zvp_pb_focus_note_remove(const char *path);

/* 平台侧：UI 线程每帧调用；返回 true 表示显示状态变化，需要重新同步浮层。 */
bool zvp_pb_focus_tick(uint64_t now_ms);

/* 平台侧：注入相机回放的实时显示角（0/90/180/270，顺时针）。
 * deg < 0 表示取消注入，回到「按 EXIF Orientation 推导」。
 * 用途：当相机侧提供了权威显示角（自动旋转 / 显示旋转设置 / 回放手动旋转）
 * 时，由平台层直接喂入，避免重复推导。注入值会参与 tick() 的变化检测。 */
void zvp_pb_focus_set_display_deg(int deg);

/* 平台侧：取当前生效的显示角（0/90/180/270）。无有效对焦框时返回 -1。 */
int zvp_pb_focus_get_display_deg(void);

/* 平台侧：取当前应显示的屏幕矩形；false 表示当前不显示。 */
bool zvp_pb_focus_screen_rect(int *x, int *y, int *w, int *h);

/* 平台侧：当前是否有可显示的对焦框（不计算坐标，供主循环判断是否需要跑 LVGL）。 */
bool zvp_pb_focus_is_active(void);

/* 平台侧：当前回放单图文件路径（无有效预览时返回空串）。 */
const char *zvp_pb_focus_current_path(void);
/* 回放态最近打开的任意媒体路径（JPG/JPEG/ARW/MP4/HIF，不含缩略图；仅退出回放时清空）。 */
const char *zvp_pb_focus_current_media_path(void);
/* 当前是否处于单张照片/视频预览视图（false 表示缩略图网格/放大/菜单等，避免盲读网格背景缩略图）。 */
bool zvp_pb_focus_is_single_preview(void);
/* 标记当前正在执行插件内部只读 Fsys_Open 的线程（避免 FTP 上传读卡污染回放当前路径与对焦框）。 */
void zvp_pb_focus_set_internal_open_tid(unsigned long tid);
/* 读取原厂 30 格缩放图页面 (PAS_IndexFooter) 当前橙色光标指向的媒体：
 * 返回 2=视频 clip (写入 out_clip)，1=DCF 照片 (写入 out_dir/out_file)，0=未捕获。 */
int  zvp_pb_focus_get_grid_cursor(uint32_t *out_dir, uint32_t *out_file,
                                  char *out_clip, size_t clip_cap);

/* 平台侧：当前是否处于回放模式（同步自 WrapperSettingUtil::isPlaybackOpen）。 */
bool zvp_pb_focus_is_playback_open(void);

/* 平台侧：清空状态（回放退出 / 关闭功能）。 */
void zvp_pb_focus_reset(void);

/* 平台侧：安装 / 卸载 libObj.so + 0xe49750 显示旋转档位内联 Hook。
 * 安装前严格比对 16 字节前导码，失配 Fail-Closed 直接跳过；
 * Hook 只观测返回值，相机自身的画面旋转行为不受影响。
 * 返回 0 表示已安装（或本来就已安装），-1 表示跳过。 */
int  zvp_pb_focus_install_hook(void);
void zvp_pb_focus_uninstall_hook(void);

#endif /* ZVP_PB_FOCUS_H */
