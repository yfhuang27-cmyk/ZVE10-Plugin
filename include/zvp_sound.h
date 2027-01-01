#ifndef ZVP_SOUND_H
#define ZVP_SOUND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZVP_SOUND_MAX_ITEMS      32u
#define ZVP_SOUND_NAME_LEN       64u
#define ZVP_SOUND_PATH_LEN       384u
#define ZVP_SOUND_MAX_WAV_BYTES  (1024u * 1024u)
#define ZVP_SOUND_TARGET_RATE    24000u
#define ZVP_SOUND_MAX_SECONDS    5u
#define ZVP_SOUND_F0_BLOCK_BYTES 32u
#define ZVP_SOUND_F0_SAMPLES_PER_BLOCK 31u
/* ZV-E10 DMM APP 音频池 (MEMID 0x00070817, slot 0xe7) 真机实测单块容量 0xc800 (51,200 B)；
 * Sony AvbbcFileReader::Read 存在 read <= max_size 死循环缺陷，F0 文件必须严格 < block_size
 * （默认安全上限 1,599 块 = 51,168 B，约 2.065 秒 @ 24 kHz） */
#define ZVP_SOUND_APP_BLOCK_DEFAULT_BYTES 51200u
#define ZVP_SOUND_F0_GUARD_BYTES          ZVP_SOUND_F0_BLOCK_BYTES

#define ZVP_SOUND_ACTIVE_BIN_PATH "/tmp/zvp_shutter.bin"
#define ZVP_SOUND_SLOT_PREFIX     "/usr/share/avsystemsound/zvp_slot_"
#define ZVP_SOUND_CACHE_SLOTS     4u

typedef struct {
    bool     occupied;
    uint8_t  slot;
    bool     is_builtin;
    uint8_t  builtin_id;
    char     path[ZVP_SOUND_PATH_LEN];
    uint32_t f0_bytes;
    uint32_t last_seq;
} zvp_sound_slot_cache_t;

typedef struct {
    uint16_t channels;
    uint32_t sample_rate;
    uint16_t bits_per_sample;
    uint16_t block_align;
    uint32_t data_offset;
    uint32_t data_bytes;
    uint32_t frames;
} zvp_wav_format_t;

typedef struct {
    char name[ZVP_SOUND_NAME_LEN];
    char path[ZVP_SOUND_PATH_LEN];
    bool is_builtin;
    uint8_t builtin_id;
} zvp_sound_item_t;

typedef struct {
    zvp_sound_item_t items[ZVP_SOUND_MAX_ITEMS];
    uint32_t count;
    uint32_t selected_idx;
    char selected_name[ZVP_SOUND_NAME_LEN];

    bool scanned;
    bool prepared;
    uint8_t active_slot;
    uint32_t slot_cursor;
    uint32_t cache_seq;
    uint32_t evict_count;
    zvp_sound_slot_cache_t slot_cache[ZVP_SOUND_CACHE_SLOTS];
    uint32_t last_f0_bytes;
    int32_t last_error;
    uint32_t play_count;
    uint64_t last_play_ms;

    char override_dir[ZVP_SOUND_PATH_LEN];
    char active_bin_path[ZVP_SOUND_PATH_LEN];
    char last_source_label[64];
} zvp_sound_mgr_t;

/* WAV 解析与 Sony 24kHz F0 32 字节块编码 */
int zvp_wav_parse(const uint8_t *wav, size_t len, zvp_wav_format_t *out);
int zvp_wav_to_f0(const uint8_t *wav,
                  size_t wav_len,
                  uint8_t *out_f0,
                  size_t out_cap,
                  size_t *out_len);

/* 生成内置预设快门音效 F0 数据 (preset_id: 0=苏哈, 1=传奇连拍王) */
size_t zvp_sound_build_builtin_f0(uint8_t preset_id, uint8_t *out_f0, size_t out_cap);
uint32_t zvp_sound_hook_get_app_block_bytes(void);
size_t   zvp_sound_safe_f0_limit_for_block(uint32_t block_bytes);
size_t   zvp_sound_max_f0_bytes(void);

/* 快门音管理接口 */
void zvp_sound_init(zvp_sound_mgr_t *mgr);
void zvp_sound_scan(zvp_sound_mgr_t *mgr);
bool zvp_sound_select(zvp_sound_mgr_t *mgr, uint32_t idx);
bool zvp_sound_select_by_name(zvp_sound_mgr_t *mgr, const char *name);
void zvp_sound_prev(zvp_sound_mgr_t *mgr);
void zvp_sound_next(zvp_sound_mgr_t *mgr);
bool zvp_sound_prepare_current(zvp_sound_mgr_t *mgr);
/* UI/预览线程调用：如尚未就绪可先同步准备再触发播放 */
bool zvp_sound_play(zvp_sound_mgr_t *mgr, uint64_t now_ms);
/* 输入快路径调用：仅在已就绪时零阻塞触发播放，绝不执行磁盘或重采样 I/O */
bool zvp_sound_play_prepared(zvp_sound_mgr_t *mgr, uint64_t now_ms);
/* 全量恢复系统 SoundTable 原始槽位、关闭重映射并清理临时音频缓存 */
void zvp_sound_reset(zvp_sound_mgr_t *mgr);
/* 休眠/暖启动/电源开关复位唤醒后，清理失效 adf 缓存并可选重新准备当前音效 */
void zvp_sound_invalidate_for_resume(zvp_sound_mgr_t *mgr, bool reprepare, const char *reason);
void zvp_sound_hook_reset(void);
/* 唤醒期同步 hook 状态：清除瞬态标志，同时按存活 adfTable 条目保留 g_zvp_adf_mask 以确保 0x0204 解除静音有效 */
void zvp_sound_hook_sync_resume(uint32_t alive_adf_mask);
uint32_t zvp_sound_hook_get_resume_seq(void);
uint32_t zvp_sound_hook_take_resume_reasons(void);
bool zvp_sound_hook_unregist_adf(uint8_t adf_id);

#define ZVP_OSAL_NOTIFY_CAPTURE_START 0x1000u
#define ZVP_OSAL_NOTIFY_EXPOSURE      0x1001u
#define ZVP_OSAL_NOTIFY_CONT_COUNT    0x1007u
#define ZVP_OSAL_NOTIFY_FLAG_EXPOSURE 0x0000F000u

#define ZVP_SHUTTER_BURST_MIN_GAP_MS       45u
/* S2 全按抢先发声后，核销首张 0x1001 曝光通知的超时窗口（覆盖暗光/AF 100-500ms 快门延迟，Issue #131） */
#define ZVP_SHUTTER_FIRST_EXP_SUPPRESS_MS  600u

typedef struct {
    uint16_t cmd;
    uint32_t seq;
    uint32_t flag;
    uint32_t member;
    uint32_t ordinal;
} zvp_shutter_exp_pkt_t;

typedef struct {
    volatile int lock;
    uint64_t last_trig_ms;
    uint64_t last_key_trig_ms;
    uint32_t last_seq;
    uint32_t last_member;
    uint32_t last_ordinal;
    bool     has_last_pkt;
    bool     awaiting_first_exp;
    uint32_t key_trig_count;
    uint32_t exp_trig_count;
    uint32_t exp_dup_count;
} zvp_shutter_burst_tracker_t;

/* 解析 Sony OSAL 底层曝光/抓拍通知包 (28B, type==4, flag==0xF000) */
static inline bool zvp_osal_parse_exposure_pkt_inline(const uint8_t *pkt,
                                                      uint32_t len,
                                                      zvp_shutter_exp_pkt_t *out)
{
    if (!pkt || len < 28u || pkt[0] != 4u) {
        return false;
    }
    uint16_t cmd = (uint16_t)(((uint16_t)pkt[3] << 8) | (uint16_t)pkt[2]);
    if (cmd != ZVP_OSAL_NOTIFY_CAPTURE_START &&
        cmd != ZVP_OSAL_NOTIFY_EXPOSURE &&
        cmd != ZVP_OSAL_NOTIFY_CONT_COUNT) {
        return false;
    }
    uint32_t flag = (uint32_t)pkt[8] |
                    ((uint32_t)pkt[9] << 8) |
                    ((uint32_t)pkt[10] << 16) |
                    ((uint32_t)pkt[11] << 24);
    if (flag != ZVP_OSAL_NOTIFY_FLAG_EXPOSURE) {
        return false;
    }
    if (out) {
        out->cmd     = cmd;
        out->seq     = (uint32_t)pkt[4] |
                       ((uint32_t)pkt[5] << 8) |
                       ((uint32_t)pkt[6] << 16) |
                       ((uint32_t)pkt[7] << 24);
        out->flag    = flag;
        out->member  = (uint32_t)pkt[12] |
                       ((uint32_t)pkt[13] << 8) |
                       ((uint32_t)pkt[14] << 16) |
                       ((uint32_t)pkt[15] << 24);
        out->ordinal = (uint32_t)pkt[16] |
                       ((uint32_t)pkt[17] << 8) |
                       ((uint32_t)pkt[18] << 16) |
                       ((uint32_t)pkt[19] << 24);
    }
    return true;
}

bool zvp_shutter_parse_osal_exposure_pkt(const uint8_t *pkt,
                                         uint32_t len,
                                         zvp_shutter_exp_pkt_t *out);

/* 连拍快门音去重与节流状态机（线程安全无锁） */
void zvp_shutter_burst_init(zvp_shutter_burst_tracker_t *tr);
bool zvp_shutter_should_play_on_key(zvp_shutter_burst_tracker_t *tr, uint64_t now_ms);
bool zvp_shutter_should_play_on_exposure(zvp_shutter_burst_tracker_t *tr,
                                         const zvp_shutter_exp_pkt_t *pkt,
                                         uint64_t now_ms);

/* 固件运行时桥接回调（由 zvp_entry.c / zvp_capture_probe.c 注入） */
void zvp_sound_on_sys_data(void *sys_snd_data);
void zvp_sound_on_obj_if(void *obj_if);
bool zvp_sound_has_active_remap(void);
const char *zvp_sound_remap_fopen_path(const char *path);
bool zvp_runtime_on_exposure_osal_msg(uint32_t msg_id,
                                      const uint8_t *pkt,
                                      uint32_t pkt_len,
                                      const char *src_tag);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_SOUND_H */
