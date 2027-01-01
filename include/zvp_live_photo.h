#ifndef ZVP_LIVE_PHOTO_H
#define ZVP_LIVE_PHOTO_H

#include "zvp_video_meta.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 实况照片（Android Motion Photo 单文件 .JPG）输出目录（FAT32 8.3 短名合规） */
#define ZVP_LIVE_CFG_PATH       "/tmp/zvp_live_photo.cfg"
#define ZVP_LIVE_PARENT_A       "A:/ZVP"
#define ZVP_LIVE_DIR_A          "A:/ZVP/LIVE"
#define ZVP_LIVE_PARENT_B       "B:/ZVP"
#define ZVP_LIVE_DIR_B          "B:/ZVP/LIVE"
#define ZVP_LIVE_MAX_DUR_MS     2600u   /* 兜底上限（禁用手动模式） */
#define ZVP_LIVE_AUTO_PAD_MS    2200u   /* 自动停录模式封装上限 = 目标秒数 + 2.2s 容差 */
#define ZVP_LIVE_DUR_MIN        1u      /* 1=1.5s, 2=2.0s, 3=3.0s, 4=5.0s（禁用 0=手动） */
#define ZVP_LIVE_DUR_PRESETS    5u
#define ZVP_LIVE_MAX_JPG_BYTES  (4u * 1024u * 1024u)
#define ZVP_LIVE_MAX_MP4_BYTES  (128u * 1024u * 1024u)
#define ZVP_LIVE_XMP_HDR_STR    "http://ns.adobe.com/xap/1.0/"

typedef struct zvp_live_photo_ctx {
    bool                 enabled;
    bool                 cfg_loaded;
    uint8_t              dur_preset;        /* 1=1.5s, 2=2.0s(默认), 3=3.0s, 4=5.0s（禁用手动） */
    bool                 hd_owned;          /* 是否由实况照片自动切至原厂 HD（关闭时自动还原） */
    bool                 hd_sync_done;      /* 开机后是否已完成一次 HD 同步检查 */
    int32_t              hd_sync_rc;        /* 最近一次 HD 规格同步返回码 */
    bool                 prev_recording;
    uint64_t             last_poll_ms;
    uint64_t             rec_start_ms;
    uint64_t             rec_dur_ms;
    uint8_t              auto_stop_phase;   /* 0=未发, 1=已发 press 待发 release, 2=已完成 */
    uint64_t             auto_stop_press_ms;
    bool                 wait_clip;
    uint32_t             wait_tries;
    char                 clip_stem[32];
    char                 clip_dir[64];
    zvp_clip_baseline_t  baseline;

    /* 后台封装工作线程状态 */
    pthread_mutex_t      mu;
    bool                 mu_ready;
    pthread_t            worker;
    bool                 worker_running;
    bool                 job_pending;
    char                 job_stem[32];
    char                 job_dir[64];
    uint32_t             job_dur_ms;

    /* 供 UI 轮询展示的 Toast 消息 */
    bool                 toast_ready;
    char                 toast_msg[96];

    /* 统计 */
    uint32_t             created_count;
    uint32_t             skipped_count;
    uint32_t             failed_count;
    char                 last_output[64];
} zvp_live_photo_ctx_t;

/* 纯函数：获取预设对应的自动停录目标毫秒数（固定 1.5s/2.0s/3.0s/5.0s，无手动模式）与显示文案 */
uint32_t    zvp_live_preset_ms(uint8_t preset);
const char *zvp_live_preset_label(uint8_t preset);

/* 纯函数：生成双标准（MotionPhoto v1 + MicroVideo）XMP XML 文本（不含 NUL 长度） */
size_t zvp_live_build_xmp(uint64_t mp4_size, char *out_buf, size_t cap);

/* 纯函数：在 JPEG SOI (FF D8) 后插入标准 APP1 XMP 段，调用方负责 free(*out_buf) */
int zvp_live_inject_xmp_jpg(const uint8_t *src_jpg, size_t src_len,
                            uint64_t mp4_size,
                            uint8_t **out_buf, size_t *out_len);

/* 纯函数：从 clip_stem 生成 FAT32 8.3 短名（短名如 C0087 -> LVC0087.JPG；日期长名如 C20270101_0540 -> LV010540.JPG） */
void zvp_live_make_out_name(const char *stem, char *out_name, size_t cap);

/* 在 out_dir 内生成不与已有文件冲突的 FAT32 8.3 文件名（冲突时递增 L001xxxx.JPG .. L999xxxx.JPG） */
int  zvp_live_resolve_unique_out_name(const char *out_dir, const char *stem,
                                      char *out_name, size_t cap);

/* 零阻塞：由 Fsys_Open 钩子记录新写入的 MP4 路径（独立 seqlock 单槽） */
void zvp_live_photo_note_mp4_write(const char *path, int mode);
bool zvp_live_photo_take_clip_path(char *out_stem, size_t stem_cap,
                                   char *out_dir, size_t dir_cap);

int     zvp_live_photo_init(zvp_live_photo_ctx_t *ctx);
void    zvp_live_photo_shutdown(zvp_live_photo_ctx_t *ctx);
void    zvp_live_photo_set_enabled(zvp_live_photo_ctx_t *ctx, bool enabled);
bool    zvp_live_photo_toggle(zvp_live_photo_ctx_t *ctx);
void    zvp_live_photo_set_preset(zvp_live_photo_ctx_t *ctx, uint8_t preset);
uint8_t zvp_live_photo_cycle_preset(zvp_live_photo_ctx_t *ctx);
bool    zvp_live_photo_tick(zvp_live_photo_ctx_t *ctx, uint64_t now_ms,
                            char *out_toast, size_t toast_cap);

/* 直接同步封装指定封面 JPG + MP4（封装校验通过后可选删源 MP4 与缩略图 JPG） */
int  zvp_live_pack_files(const char *cover_jpg_path,
                         const char *src_mp4_path,
                         const char *parent_dir,
                         const char *out_dir,
                         const char *out_jpg_path,
                         bool remove_src_mp4,
                         bool remove_cover_jpg,
                         uint64_t *out_total_size);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_LIVE_PHOTO_H */
