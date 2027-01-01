#ifndef ZVP_HAL_H
#define ZVP_HAL_H

#include "zvp_runtime.h"
#if ZVP_FEAT_CRAW
#include "zvp_craw.h"
#endif

/* 日志辅助 */
void zvp_hal_log_msg(const char *msg);

/* 底层内存与模块定位 (hal_phys.c) */
uintptr_t zvp_hal_find_module_base(const char *soname);
int       zvp_hal_read_mem(uintptr_t addr, void *out_buf, size_t len);
int       zvp_hal_write_mem(uintptr_t addr, const void *buf, size_t len);
int       zvp_hal_phys_read(uint32_t pa, void *out_buf, size_t len);
int       zvp_hal_phys_write(uint32_t pa, const void *buf, size_t len);
#if ZVP_FEAT_CRAW || ZVP_NEED_IMG_CODEC
int       zvp_hal_dmm_alloc(uint32_t unit_type, uint16_t *out_uhdl, uint32_t *out_pa, uint32_t *out_sz);
int       zvp_hal_dmm_free(uint16_t uhdl);
#endif
void      zvp_hal_sleep_ms(uint32_t ms);

/* Sony libbackup / InfraFsys / POSIX 文件桥接 (hal_fsys.c) */
uint32_t zvp_hal_get_mount_drives(void);
int      zvp_hal_file_exists(const char *path);
int      zvp_hal_remove_file(const char *path);
/* Sony RTOS 本地日期/时间只读查询（osal_snd_sync_direct 0x0090013d sub=2，与 libgenuinetime.so 一致） */
int      zvp_hal_get_camera_rtc(uint32_t *out_ymd, uint8_t *out_hour, uint8_t *out_min,
                                uint8_t *out_sec, int16_t *out_tz_min, uint16_t *out_status);
/* 扫描 SD 卡 DCIM 统计指定日期（target_ymd==0 时自动取最新日期）的独立照片张数（RAW+JPG 计 1 张） */
int      zvp_hal_count_dcim_day(uint32_t target_ymd, uint32_t *out_ymd, uint32_t *out_count,
                                uint32_t *out_dirs, uint32_t *out_files);
#if ZVP_FEAT_CRAW
int      zvp_hal_fsys_seek(int fh, uint64_t offset, int whence);
int      zvp_hal_fsys_open_direct(const char *path, int *out_fh);
int      zvp_hal_fsys_write_direct(int fh, uint32_t align_sz,
                                   const zvp_craw_extent_t *exts, uint32_t count,
                                   uint32_t total_bytes);
int      zvp_hal_fsys_close(int fh);
int      zvp_hal_fsys_write_file_direct(const char *path, uint32_t total_bytes,
                                        const zvp_craw_extent_t *exts, uint32_t count);
#endif
int      zvp_hal_fsys_get_free_mb(uint32_t *out_free_mb);
int      zvp_hal_fsys_get_free_mb_drv(int drv_char, uint32_t *out_free_mb);
int      zvp_hal_read_file(const char *path, void *buf, size_t cap, size_t *out_len);
int      zvp_hal_atomic_write_file(const char *dir, const char *path, const void *buf, size_t len);
int      zvp_hal_read_sd_file(const char *path, void *buf, size_t cap, size_t *out_len);
/* 只读文件头部 cap 字节（不因文件更大而报 -EFBIG），用于解析 JPEG EXIF */
int      zvp_hal_read_sd_head(const char *path, void *buf, size_t cap, size_t *out_len);
/* 只读文件尾部最多 cap 字节（用于 filter_log.csv 等持续追加文件） */
int      zvp_hal_read_sd_tail(const char *path, void *buf, size_t cap, size_t *out_len);
/* 双重曝光独立目录 I/O（受 zvp_hal_fsys_io_lock 保护，不触碰 DCIM/AVF_INFO） */
int      zvp_hal_fsys_mkdir(const char *path);
int      zvp_hal_write_sd_file(const char *dir, const char *path, const void *buf, size_t len);
int      zvp_hal_append_sd_file_hdr(const char *dir, const char *path,
                                    const void *hdr, size_t hdr_len,
                                    const void *data, size_t data_len);
int      zvp_hal_read_sd_range(const char *path, size_t offset, void *buf, size_t len, size_t *out_len);
#if ZVP_NEED_IMG_CODEC
int      zvp_hal_scan_sd_jpeg_offsets(const char *path, size_t start_off,
                                      uint64_t *out_offsets, int max_offsets, int *out_count);
#endif
void     zvp_hal_fsys_io_lock(void);
void     zvp_hal_fsys_io_unlock(void);
#if ZVP_FEAT_LUT
int      zvp_hal_scan_sd_bundles(zvp_lut_sd_item_t *out_items, uint32_t max_items, uint32_t *out_count);
#endif
#if ZVP_FEAT_POSE_GUIDE
int      zvp_hal_scan_sd_poses(zvp_pose_sd_item_t *out_items, uint32_t max_items, uint32_t *out_count);
#endif
#if ZVP_FEAT_VIDEO_META || ZVP_FEAT_LIVE_PHOTO
int      zvp_hal_scan_m4root_clips(zvp_clip_baseline_t *io_base,
                                   char *out_new_stem, size_t stem_cap,
                                   char *out_dir, size_t dir_cap,
                                   uint32_t *out_total_clips);
void     zvp_hal_m4root_baseline_mark(zvp_clip_baseline_t *base, const char *stem);
#endif
#if ZVP_FEAT_LIVE_PHOTO
int      zvp_hal_get_sd_file_size(const char *path, uint64_t *out_size);
int      zvp_hal_remove_sd_file(const char *path);
int      zvp_hal_write_motion_photo_sd(const char *parent_dir, const char *dir,
                                       const char *out_path,
                                       const void *hdr_buf, size_t hdr_len,
                                       const char *src_mp4, uint64_t expected_mp4_size,
                                       uint64_t *out_total_size);
#endif

/* Sony Model / Backup / CacheMgr / ViewStatus 统一抽象 (hal_sony_model.c) */
#define ZVP_SONY_MODEL_DISPLAY        6
#define ZVP_SONY_MODEL_CAMERA_VIEW    11
#define ZVP_SONY_MODEL_ZOOMBAR_REC    0x0B
#define ZVP_SONY_MODEL_FOCAL_PB       0xE9

#define ZVP_SONY_INFO_MANUAL_BRIGHT   10
#define ZVP_SONY_INFO_AUTO_BRIGHT     11
#define ZVP_SONY_INFO_OUTDOOR_BRIGHT  31
#define ZVP_SONY_INFO_FOCUS_DIST      4
#define ZVP_SONY_INFO_FOCUS_MODE      14
#define ZVP_SONY_INFO_FOCAL_REC       0x53
#define ZVP_SONY_INFO_BARZOOM_C_REC   0x8F
#define ZVP_SONY_INFO_MF_BAR          172
#define ZVP_SONY_INFO_FOCAL_PB        0xD0A

#define ZVP_SONY_EXEC_MANUAL_BRIGHT   17u
#define ZVP_SONY_EXEC_AUTO_BRIGHT     18u
#define ZVP_SONY_EXEC_OUTDOOR_BRIGHT  44u
#define ZVP_SONY_EXEC_REMOTE_CAP      7u
#define ZVP_SONY_EXEC_REMOTE_REL      8u
#define ZVP_SONY_EXEC_FOCUS_MODE      14u
#define ZVP_SONY_EXEC_WPH_FOCUS_DRV   25u

#define ZVP_SONY_PKEY_MANUAL_LEVEL    0x12006011u
#define ZVP_SONY_PKEY_OUTDOOR_AUTO    0x12006010u
#define ZVP_SONY_PKEY_FOCUS_DIST      0x10Au
#define ZVP_SONY_PKEY_FOCUS_MODE_SET  0x124u
#define ZVP_SONY_PKEY_FOCUS_MODE_CUR  0x126u
#define ZVP_SONY_PKEY_WPH_DRV_DIR     0x161u
#define ZVP_SONY_PKEY_WPH_DRV_VAL     0x162u
#define ZVP_SONY_PKEY_REMOTE_ACT      0x262u
#define ZVP_SONY_PKEY_REMOTE_OPT      0x109u
#define ZVP_SONY_PKEY_MF_BAR          0x37Fu
#define ZVP_SONY_PKEY_FOCAL_REC       0x24Fu
#define ZVP_SONY_PKEY_BARZOOM_C_NUMER 0x3CEu
#define ZVP_SONY_PKEY_BARZOOM_C_DENOM 0x3CFu
#define ZVP_SONY_PKEY_FOCAL_PB        0x11FFFE36u

#define ZVP_SONY_PARAM_TYPE_INT       1u
#define ZVP_SONY_PARAM_TYPE_FOCAL_OBJ 6u
#define ZVP_SONY_CACHE_ITEM_MODE      0x3b8
#define ZVP_SONY_CACHE_ITEM_LEVEL     0x99

void *zvp_hal_find_sym(const char *sym_name, const char *fallback_so);
void *zvp_hal_find_next_sym(const char *sym_name);
int   zvp_hal_backup_read(uint32_t bkid, void *buf);
int   zvp_hal_backup_write(uint32_t subsys, uint32_t bkid, const void *buf);
int   zvp_hal_backup_sync_all(void);

bool  zvp_hal_sony_ensure_syms(void);
bool  zvp_hal_has_widget_get_info(void);
bool  zvp_hal_has_model_get_info(void);
void  zvp_hal_cache_update_i(int item_id, int val);

bool  zvp_hal_model_query_int(int model_id, int info_id, unsigned long key, int *out_val);
bool  zvp_hal_model_query_int_via(bool prefer_widget, int model_id, int info_id,
                                  unsigned long key_num, unsigned long key_den,
                                  int *out_rc, uint32_t *out_numer, uint32_t *out_denom);
bool  zvp_hal_model_query_focal_obj(bool prefer_widget, int model_id, int info_id, unsigned long key,
                                    int *out_rc, void **out_p, void **out_obj,
                                    uint8_t *out_valid, uint32_t *out_numer, uint32_t *out_denom);
int   zvp_hal_model_exec_display_int(unsigned long exec_id, int sample_info_id,
                                     int fallback_sample_info_id,
                                     unsigned long key, int val);
int   zvp_hal_model_exec_ints(bool use_view_mgr,
                              int model_id,
                              unsigned long exec_id,
                              size_t n_pairs,
                              const unsigned long *keys,
                              const int *vals,
                              int *out_native_rc);

int   zvp_hal_still_rec_model_id(void);
bool  zvp_hal_is_playback_open(void);
bool  zvp_hal_is_movie_recording(void);
bool  zvp_hal_is_mr_mode(void);
int   zvp_hal_mwrap_bk_read(int bkid, void *buf);
int   zvp_hal_mwrap_bk_write(int bkid, const void *buf);
int   zvp_hal_bkup_read(int bkid, void *buf);
int   zvp_hal_bkup_write(int bkid, const void *buf);

/* 重力朝向只读查询（InputService::getInputEventStatus(0x150702c0, 8)，零写入/零额外订阅）：
 * 返回 EXIF 朝向码：1=横拍0°(手柄在右), 6=手柄朝下竖拍(CW 90°), 8=手柄朝上竖拍(CCW 90°)，
 * 不可用/读取失败返回 0。 */
uint8_t zvp_hal_read_camera_orientation(void);

#endif /* ZVP_HAL_H */
