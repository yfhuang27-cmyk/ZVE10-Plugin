#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__arm__) && !defined(ZVP_HOST_TEST)
__asm__(".symver dlsym, dlsym@GLIBC_2.4");
#endif

#if !defined(ZVP_HOST_TEST) && !defined(_WIN32)
extern void zvp_logf(const char *fmt, ...);
extern bool zvp_runtime_is_power_quiescing(void);
extern void zvp_capture_probe_on_osal(uintptr_t lr, const char *tag,
                                      uint32_t msg_id, const uint8_t *data, uint32_t len);
#endif

#include "zvp_core.h"

#if ZVP_FEAT_SOUND
extern bool zvp_sound_has_active_remap(void);
extern const char *zvp_sound_remap_fopen_path(const char *path);
#endif
extern bool zvp_runtime_is_bypassed(void);
#if ZVP_FEAT_PB_FOCUS
extern void zvp_pb_focus_note_open(const char *path);
extern void zvp_pb_focus_note_open_ex(const char *path, int mode);
extern void zvp_pb_focus_note_remove(const char *path);
#endif
extern void zvp_hal_fsys_io_lock(void);
extern void zvp_hal_fsys_io_unlock(void);
#if defined(ZVP_FEAT_DOUBLE_EXP) && ZVP_FEAT_DOUBLE_EXP
extern void zvp_dexp_note_jpg_write(const char *path, int mode);
#endif
#if defined(ZVP_FEAT_VIDEO_META) && ZVP_FEAT_VIDEO_META
extern void zvp_video_meta_note_mp4_write(const char *path, int mode);
#endif
#if defined(ZVP_FEAT_FILTER_LOG) && ZVP_FEAT_FILTER_LOG
extern void zvp_filter_log_note_photo_write(const char *path, int mode);
#endif
#if defined(ZVP_FEAT_FILE_SHARE) && ZVP_FEAT_FILE_SHARE
extern void zvp_share_ftp_note_photo_write(const char *path, int mode);
extern void zvp_share_ftp_note_photo_open_fh(const char *path, int mode, int fh);
extern void zvp_share_ftp_note_fsys_write_pre(int fh, const void *buf, unsigned int size);
extern void zvp_share_ftp_note_fsys_write_post(int fh, unsigned int size, int rc);
extern void zvp_share_ftp_note_fsys_close(int fh);
#endif

/* 不包含 <stdio.h>，避免 glibc 的 __REDIRECT 将 fopen 改名为 fopen64 */
typedef void *(*zvp_fn_fopen_t)(const char *path, const char *mode);

static __thread int s_in_fopen_resolve = 0;
static volatile unsigned int g_fopen_diag_count = 0;
static volatile unsigned int g_zvp_pending_adf_load = 0;
static volatile unsigned int g_zvp_adf_mask = 0;
static volatile unsigned int g_zvp_audio_pin_stopped = 0;
static volatile unsigned int g_zvp_audio_resume_seq = 0;
static volatile unsigned int g_zvp_audio_resume_reasons = 0;
static volatile unsigned int g_zvp_last_snd_mem_pool = 0u;
static volatile unsigned int g_zvp_app_block_bytes = 0u;
static volatile unsigned int g_zvp_pin_block_bytes = 0u;
static volatile unsigned int g_zvp_phycmem_diag_count = 0u;

void zvp_sound_hook_reset(void)
{
    __atomic_store_n(&g_zvp_pending_adf_load, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_zvp_adf_mask, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_zvp_audio_pin_stopped, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_zvp_last_snd_mem_pool, 0u, __ATOMIC_RELEASE);
}

uint32_t zvp_sound_hook_get_app_block_bytes(void)
{
    return (uint32_t)__atomic_load_n(&g_zvp_app_block_bytes, __ATOMIC_ACQUIRE);
}

uint32_t zvp_sound_hook_get_resume_seq(void)
{
    return (uint32_t)__atomic_load_n(&g_zvp_audio_resume_seq, __ATOMIC_ACQUIRE);
}

uint32_t zvp_sound_hook_take_resume_reasons(void)
{
    return (uint32_t)__atomic_exchange_n(&g_zvp_audio_resume_reasons, 0u, __ATOMIC_ACQ_REL);
}

#if !defined(ZVP_HOST_TEST) && !defined(_WIN32) && ZVP_FEAT_SOUND
static bool path_has_substr(const char *s, const char *needle)
{
    if (!s || !needle || !needle[0]) {
        return false;
    }
    for (size_t i = 0; s[i] != '\0'; ++i) {
        size_t j = 0;
        while (needle[j] != '\0' && s[i + j] == needle[j]) {
            ++j;
        }
        if (needle[j] == '\0') {
            return true;
        }
    }
    return false;
}

static bool is_sound_diag_path(const char *path)
{
    return path_has_substr(path, "avsystemsound") || path_has_substr(path, "zvp_slot_");
}
#endif

static void log_sound_fopen(const char *tag, const char *path, const char *actual,
                            const char *mode, void *fp)
{
#if !defined(ZVP_HOST_TEST) && !defined(_WIN32) && ZVP_FEAT_SOUND
    if (__atomic_load_n(&g_fopen_diag_count, __ATOMIC_RELAXED) >= 256u) {
        return;
    }
    if (!is_sound_diag_path(path) && !is_sound_diag_path(actual)) {
        return;
    }
    unsigned int idx = __atomic_fetch_add(&g_fopen_diag_count, 1u, __ATOMIC_RELAXED);
    if (idx < 256u) {
        zvp_logf("fopen[%s] #%u remap=%d mode=%s path=%s actual=%s fp=%p",
                 tag, idx, zvp_sound_has_active_remap() ? 1 : 0,
                 mode ? mode : "(null)",
                 path ? path : "(null)",
                 actual ? actual : "(null)",
                 fp);
    }
#else
    (void)tag;
    (void)path;
    (void)actual;
    (void)mode;
    (void)fp;
#endif
}

static zvp_fn_fopen_t resolve_next_fopen(zvp_fn_fopen_t *cache, const char *sym)
{
    zvp_fn_fopen_t fn = __atomic_load_n(cache, __ATOMIC_ACQUIRE);
    if (!fn) {
        if (s_in_fopen_resolve) {
            return NULL;
        }
        s_in_fopen_resolve = 1;
        fn = (zvp_fn_fopen_t)dlsym(RTLD_NEXT, sym);
        s_in_fopen_resolve = 0;
        if (fn) {
            __atomic_store_n(cache, fn, __ATOMIC_RELEASE);
        }
    }
    return fn;
}

void *fopen(const char *path, const char *mode)
{
    static zvp_fn_fopen_t real_fn = NULL;
    zvp_fn_fopen_t fn = resolve_next_fopen(&real_fn, "fopen");
    if (zvp_runtime_is_bypassed()) {
        return fn ? fn(path, mode) : NULL;
    }
#if ZVP_FEAT_SOUND
    bool remap = zvp_sound_has_active_remap();
    const char *actual = remap ? zvp_sound_remap_fopen_path(path) : path;
#else
    bool remap = false;
    const char *actual = path;
#endif
    void *fp = fn ? fn(actual, mode) : NULL;
    if (remap && path && actual != path && fp != NULL) {
        __atomic_store_n(&g_zvp_pending_adf_load, 1u, __ATOMIC_RELEASE);
    }
#if ZVP_FEAT_PB_FOCUS
    if (fp) {
        zvp_pb_focus_note_open(path);
    }
#endif
    log_sound_fopen("fopen", path, actual, mode, fp);
    return fp;
}

void *fopen64(const char *path, const char *mode)
{
    static zvp_fn_fopen_t real_fn = NULL;
    zvp_fn_fopen_t fn = resolve_next_fopen(&real_fn, "fopen64");
    if (zvp_runtime_is_bypassed()) {
        return fn ? fn(path, mode) : NULL;
    }
#if ZVP_FEAT_SOUND
    bool remap = zvp_sound_has_active_remap();
    const char *actual = remap ? zvp_sound_remap_fopen_path(path) : path;
#else
    bool remap = false;
    const char *actual = path;
#endif
    void *fp = fn ? fn(actual, mode) : NULL;
    if (remap && path && actual != path && fp != NULL) {
        __atomic_store_n(&g_zvp_pending_adf_load, 1u, __ATOMIC_RELEASE);
    }
#if ZVP_FEAT_PB_FOCUS
    if (fp) {
        zvp_pb_focus_note_open(path);
    }
#endif
    log_sound_fopen("fopen64", path, actual, mode, fp);
    return fp;
}

typedef int (*zvp_fn_osalsnd_t)(void *self, unsigned int msg_id, const unsigned char *data, unsigned int len);
typedef void (*zvp_fn_setseqid_t)(void *self, unsigned short mid, unsigned int seq);
static volatile unsigned int g_osalsnd_diag_count = 0;
static void *volatile g_osalsnd_cmn_self = NULL;
static volatile unsigned int g_osalsnd_0201_msg_id = 0u;
static unsigned char g_osalsnd_0201_hdr[8] = { 0 };
static volatile int g_osalsnd_0201_ready = 0;

bool zvp_sound_hook_unregist_adf(uint8_t adf_id)
{
#if !defined(ZVP_HOST_TEST) && !defined(_WIN32)
    if (zvp_runtime_is_power_quiescing()) {
        return false;
    }
    static zvp_fn_osalsnd_t real_fn = NULL;
    static zvp_fn_setseqid_t setseq_fn = NULL;
    void *cmn = __atomic_load_n(&g_osalsnd_cmn_self, __ATOMIC_ACQUIRE);
    unsigned int msg_id = __atomic_load_n(&g_osalsnd_0201_msg_id, __ATOMIC_ACQUIRE);
    if (!cmn || __atomic_load_n(&g_osalsnd_0201_ready, __ATOMIC_ACQUIRE) == 0 || adf_id == 0u || adf_id > 20u) {
        return false;
    }
    zvp_fn_osalsnd_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (zvp_fn_osalsnd_t)dlsym(RTLD_NEXT, "_ZN11ObjAvbbcCmn10OsalSndMsgEjPKhj");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    if (!fn) {
        return false;
    }
    zvp_fn_setseqid_t sfn = __atomic_load_n(&setseq_fn, __ATOMIC_ACQUIRE);
    if (!sfn) {
        sfn = (zvp_fn_setseqid_t)dlsym(RTLD_DEFAULT, "_ZN11ObjAvbbcCmn8SetSeqIdEtj");
        if (sfn) {
            __atomic_store_n(&setseq_fn, sfn, __ATOMIC_RELEASE);
        }
    }
    unsigned char pkt[36];
    for (unsigned int i = 0u; i < 36u; ++i) {
        pkt[i] = 0u;
    }
    for (unsigned int i = 0u; i < 8u; ++i) {
        pkt[i] = g_osalsnd_0201_hdr[i];
    }
    pkt[24] = adf_id;
    pkt[26] = 0u; /* SetTableUnregist */
    if (sfn) {
        sfn(cmn, 0x8209u, 0u);
    }
    int rc = fn(cmn, msg_id, pkt, 36u);
    __atomic_fetch_and(&g_zvp_adf_mask, ~(1u << adf_id), __ATOMIC_ACQ_REL);
    zvp_logf("osal_snd 主动卸载旧 adf=0x%02x (0x8209 reg=0) rc=%d", (unsigned)adf_id, rc);
    return rc >= 0;
#else
    (void)adf_id;
    return false;
#endif
}

int _ZN11ObjAvbbcCmn10OsalSndMsgEjPKhj(void *self, unsigned int msg_id,
                                        const unsigned char *data, unsigned int len)
{
    static zvp_fn_osalsnd_t real_fn = NULL;
    zvp_fn_osalsnd_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (zvp_fn_osalsnd_t)dlsym(RTLD_NEXT, "_ZN11ObjAvbbcCmn10OsalSndMsgEjPKhj");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    if (zvp_runtime_is_bypassed()) {
        return fn ? fn(self, msg_id, data, len) : -1;
    }

    unsigned char patched[16];
    const unsigned char *send_data = data;
    unsigned int prev_vol = 0u;
    bool fixed_vol = false;
    unsigned char fixed_adf = 0u;
    bool is_zvp_msg = false;

    if (data && len >= 4u && (msg_id & 0x0fffffffu) == 0x0058003fu) {
        unsigned int cmd = ((unsigned int)data[3] << 8) | data[2];
        bool has_zvp_adf = (__atomic_load_n(&g_zvp_adf_mask, __ATOMIC_ACQUIRE) != 0u);
        if (data[0] == 0x00u && data[1] == 0x10u) {
            if (cmd == 0x0002u && len >= 16u && data[8] == 5u && data[12] == 2u) {
                /* 仅锁定 ObjSpeaker 主输出 Pin (pin=5, dir=2) Stop，避免切照片/视频模式的辅流噪声 */
                __atomic_store_n(&g_zvp_audio_pin_stopped, 1u, __ATOMIC_RELEASE);
            } else if ((cmd == 0x0000u || cmd == 0x0001u) &&
                       __atomic_exchange_n(&g_zvp_audio_pin_stopped, 0u, __ATOMIC_ACQ_REL) != 0u &&
                       has_zvp_adf) {
                __atomic_fetch_or(&g_zvp_audio_resume_reasons, 0x01u, __ATOMIC_ACQ_REL);
                __atomic_add_fetch(&g_zvp_audio_resume_seq, 1u, __ATOMIC_ACQ_REL);
            }
        } else if (len == 36u && data[0] == 0x04u && data[1] == 0x20u && cmd == 0x0201u) {
            if (self && data[26] == 1u) {
                __atomic_store_n(&g_osalsnd_cmn_self, self, __ATOMIC_RELEASE);
                __atomic_store_n(&g_osalsnd_0201_msg_id, msg_id, __ATOMIC_RELEASE);
                for (unsigned int i = 0u; i < 8u; ++i) {
                    g_osalsnd_0201_hdr[i] = data[i];
                }
                __atomic_store_n(&g_osalsnd_0201_ready, 1, __ATOMIC_RELEASE);
            }
            /* 0x8209 (0x0201) AdfSetTable: 记录自定义槽位分配到的 adf_id，非自定义则清除 */
            unsigned char adf_id = data[24];
            if (adf_id < 32u) {
                bool is_zvp = (__atomic_exchange_n(&g_zvp_pending_adf_load, 0u, __ATOMIC_ACQ_REL) != 0u);
                if (is_zvp) {
                    __atomic_fetch_or(&g_zvp_adf_mask, 1u << adf_id, __ATOMIC_ACQ_REL);
                    is_zvp_msg = true;
                } else {
                    __atomic_fetch_and(&g_zvp_adf_mask, ~(1u << adf_id), __ATOMIC_ACQ_REL);
                }
            }
        } else if (len == 12u && data[0] == 0x04u && data[1] == 0x20u && cmd == 0x0204u) {
            /* 0x820c (0x0204) SetPerSoundVolume: 将 Backup 默认静音 (0x00) 覆盖为满音量 (0x07) */
            unsigned char adf_id = data[9];
            unsigned int mask = __atomic_load_n(&g_zvp_adf_mask, __ATOMIC_ACQUIRE);
            if (adf_id < 32u && (mask & (1u << adf_id)) != 0u) {
                is_zvp_msg = true;
                if (data[8] < 7u) {
                    for (unsigned int i = 0u; i < 12u; ++i) {
                        patched[i] = data[i];
                    }
                    prev_vol = patched[8];
                    patched[8] = 0x07u;
                    send_data = patched;
                    fixed_vol = true;
                    fixed_adf = adf_id;
                }
            }
        } else if (len == 16u && data[0] == 0x04u && data[1] == 0x20u && cmd == 0x0203u) {
            unsigned char adf_id = data[10];
            unsigned int mask = __atomic_load_n(&g_zvp_adf_mask, __ATOMIC_ACQUIRE);
            if (adf_id < 32u && (mask & (1u << adf_id)) != 0u) {
                is_zvp_msg = true;
            }
        } else if (data[0] == 0x04u && data[1] == 0x20u && has_zvp_adf) {
            if (cmd == 0x020bu || cmd == 0x0202u) {
                /* 暖启动 SequenceResumeSystemSound (SetDefaultVolume) 或重设音频通路 */
                __atomic_fetch_or(&g_zvp_audio_resume_reasons, 0x02u, __ATOMIC_ACQ_REL);
                __atomic_add_fetch(&g_zvp_audio_resume_seq, 1u, __ATOMIC_ACQ_REL);
            } else if (cmd == 0x0301u &&
                       __atomic_exchange_n(&g_zvp_audio_pin_stopped, 0u, __ATOMIC_ACQ_REL) != 0u) {
                __atomic_fetch_or(&g_zvp_audio_resume_reasons, 0x01u, __ATOMIC_ACQ_REL);
                __atomic_add_fetch(&g_zvp_audio_resume_seq, 1u, __ATOMIC_ACQ_REL);
            }
        }
    } else if (data && len >= 8u && (msg_id & 0x0fffffffu) == 0x0061003cu && data[0] == 0x01u) {
        unsigned int pool = (unsigned int)data[4] | ((unsigned int)data[5] << 8) |
                            ((unsigned int)data[6] << 16) | ((unsigned int)data[7] << 24);
        if (pool == 0x00070817u || pool == 0x00072317u) {
            __atomic_store_n(&g_zvp_last_snd_mem_pool, pool, __ATOMIC_RELEASE);
        }
        if (pool == 0x00214e17u &&
            __atomic_load_n(&g_zvp_adf_mask, __ATOMIC_ACQUIRE) != 0u &&
            __atomic_exchange_n(&g_zvp_audio_pin_stopped, 0u, __ATOMIC_ACQ_REL) != 0u) {
            /* 电源开关从 OFF 拨回 ON 时的采集与音频管线上电重建 */
            __atomic_fetch_or(&g_zvp_audio_resume_reasons, 0x04u, __ATOMIC_ACQ_REL);
            __atomic_add_fetch(&g_zvp_audio_resume_seq, 1u, __ATOMIC_ACQ_REL);
        }
    }

    int rc = fn ? fn(self, msg_id, send_data, len) : -1;
#if !defined(ZVP_HOST_TEST) && !defined(_WIN32)
    zvp_capture_probe_on_osal((uintptr_t)__builtin_return_address(0), "Osal",
                              msg_id, send_data, len);
    if (__atomic_load_n(&g_osalsnd_diag_count, __ATOMIC_RELAXED) < 256u &&
        data && ((msg_id & 0x0fffffffu) == 0x0058003fu ||
                 (msg_id & 0x0fffffffu) == 0x0061003cu) && len >= 4u) {
        unsigned int mid_low = (msg_id & 0x0fffffffu);
        unsigned int cmd = ((unsigned int)send_data[3] << 8) | send_data[2];
        if (mid_low == 0x0061003cu || (cmd & 0xFF00u) == 0x0200u ||
            (cmd & 0xFF00u) == 0x0400u || is_zvp_msg) {
            if (cmd != 0x0424u) {
                unsigned int idx = __atomic_fetch_add(&g_osalsnd_diag_count, 1u, __ATOMIC_RELAXED);
                if (idx < 256u) {
                    if (mid_low == 0x0061003cu) {
                        unsigned int pool = 0u;
                        unsigned int hdl = 0u;
                        if (len >= 8u) {
                            pool = (unsigned int)send_data[4] | ((unsigned int)send_data[5] << 8) |
                                   ((unsigned int)send_data[6] << 16) | ((unsigned int)send_data[7] << 24);
                        }
                        if (len >= 4u) {
                            hdl = (unsigned int)send_data[2] | ((unsigned int)send_data[3] << 8);
                        }
                        zvp_logf("osal_snd #%u MEM(0x61003c) d0..3=%02x%02x_%04x len=%u p4=%08x rc=%d",
                                 idx, send_data[0], send_data[1], hdl, len, pool, rc);
                    } else if (fixed_vol) {
                        zvp_logf("osal_snd #%u 解除静音 adf=0x%02x vol %u->7 rc=%d",
                                 idx, (unsigned)fixed_adf, prev_vol, rc);
                    } else if (len == 36u && cmd == 0x0201u) {
                        zvp_logf("osal_snd #%u 0201(AdfTbl) zvp=%d adf=0x%02x reg=%u sz=%u rc=%d",
                                 idx, is_zvp_msg ? 1 : 0, (unsigned)send_data[24],
                                 (unsigned)send_data[26],
                                 (unsigned)(send_data[20] | ((unsigned)send_data[21] << 8) |
                                            ((unsigned)send_data[22] << 16) | ((unsigned)send_data[23] << 24)),
                                 rc);
                    } else if (len == 16u && cmd == 0x0203u) {
                        zvp_logf("osal_snd #%u 0203(Play) zvp=%d adf=0x%02x rc=%d",
                                 idx, is_zvp_msg ? 1 : 0, (unsigned)send_data[10], rc);
                    } else if (len == 12u && cmd == 0x0204u) {
                        zvp_logf("osal_snd #%u 0204(Vol) zvp=%d adf=0x%02x vol=%u rc=%d",
                                 idx, is_zvp_msg ? 1 : 0, (unsigned)send_data[9], (unsigned)send_data[8], rc);
                    } else {
                        zvp_logf("osal_snd #%u mid=0x%08x cmd=0x%04x len=%u d0..7=%02x%02x%02x%02x_%02x%02x%02x%02x rc=%d",
                                 idx, msg_id, cmd, len,
                                 send_data[0], send_data[1], send_data[2], send_data[3],
                                 len > 4 ? send_data[4] : 0, len > 5 ? send_data[5] : 0,
                                 len > 6 ? send_data[6] : 0, len > 7 ? send_data[7] : 0, rc);
                    }
                }
            }
        }
    }
#else
    (void)prev_vol;
    (void)fixed_vol;
    (void)fixed_adf;
#endif
    return rc;
}

#if !defined(ZVP_HOST_TEST) && !defined(_WIN32) && ZVP_FEAT_SOUND
typedef void *(*zvp_fn_phycmem_ctor_t)(void *self, unsigned int phys_addr,
                                       unsigned int size, unsigned int cache_mode,
                                       unsigned int id);

void *_ZN12AvbbcPhycMemC1EjjNS_10CACHE_MODEEj(void *self, unsigned int phys_addr,
                                             unsigned int size, unsigned int cache_mode,
                                             unsigned int id)
{
    static zvp_fn_phycmem_ctor_t real_fn = NULL;
    zvp_fn_phycmem_ctor_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (zvp_fn_phycmem_ctor_t)dlsym(RTLD_NEXT, "_ZN12AvbbcPhycMemC1EjjNS_10CACHE_MODEEj");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    if (!zvp_runtime_is_bypassed() && id == 41u && size >= 1024u) {
        unsigned int pool = __atomic_exchange_n(&g_zvp_last_snd_mem_pool, 0u, __ATOMIC_ACQ_REL);
        bool changed = false;
        const char *tag = "UNK";
        if (pool == 0x00070817u) {
            tag = "APP";
            /* 仅在自定义快门音激活（单独请求 APP 槽位、无开机 PIN/APP 并发交错）时更新上限，
             * 防止开机阶段 PIN(29,440 B) 异步回包误覆盖 APP(51,200 B) 默认容量 */
            if (zvp_sound_has_active_remap()) {
                changed = (__atomic_exchange_n(&g_zvp_app_block_bytes, size, __ATOMIC_ACQ_REL) != size);
            }
        } else if (pool == 0x00072317u) {
            tag = "PIN";
            changed = (__atomic_exchange_n(&g_zvp_pin_block_bytes, size, __ATOMIC_ACQ_REL) != size);
        }
        unsigned int cnt = __atomic_fetch_add(&g_zvp_phycmem_diag_count, 1u, __ATOMIC_RELAXED);
        if (changed || cnt < 16u) {
            zvp_logf("sound DMM 探测: pool=0x%08x(%s) phys=0x%08x block_size=%u B (0x%x)",
                     pool, tag, phys_addr, size, size);
        }
    }
    return fn ? fn(self, phys_addr, size, cache_mode, id) : self;
}
#endif

/* ============================================================================
 * Sony InfraFsys 打开钩子：回放时播放器通过 Fsys_Open 读取 JPEG，
 * 在此记录路径，供回放对焦框模块解析该图的 MakerNote。
 * 签名由 libInfraFsys.so 反汇编确认：int Fsys_Open(const char *path, int *out_fh, int mode)
 *
 * 注意：
 *  - 本函数导出为全局符号（GLOBAL），插件内部读取 SD 文件时必须用
 *    dlsym(RTLD_NEXT) 绕过它，否则会重入回放对焦框状态机（见 hal_fsys.c）。
 *  - 打开 .ARW / .MP4 等非 JPEG 媒体时也会上报，由 zvp_pb_focus 主动清空残留框。
 * ========================================================================== */
typedef int (*zvp_fn_fsys_open_t)(const char *path, int *out_fh, int mode);
typedef int (*zvp_fn_fsys_remove_t)(const char *path);

static void *resolve_fsys_next_sym(const char *name)
{
    void *fn = dlsym(RTLD_NEXT, name);
    if (!fn) {
        /* RTLD_NEXT 在部分加载顺序下看不到 libInfraFsys，用 NOLOAD 取已有句柄 */
        void *h = dlopen("libInfraFsys.so", RTLD_LAZY | RTLD_NOLOAD);
        if (!h) {
            h = dlopen("/usr/lib/libInfraFsys.so", RTLD_LAZY | RTLD_NOLOAD);
        }
        if (h) {
            fn = dlsym(h, name);
        }
    }
    return fn;
}

int Fsys_Open(const char *path, int *out_fh, int mode)
{
    static zvp_fn_fsys_open_t real_fn = NULL;
    zvp_fn_fsys_open_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (zvp_fn_fsys_open_t)resolve_fsys_next_sym("Fsys_Open");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    if (!fn) {
        return -1;
    }
    /* 旁路态（如关机/升级流程）下不介入任何 I/O，直接透传 */
    if (zvp_runtime_is_bypassed()) {
        return fn(path, out_fh, mode);
    }
    int rc = fn(path, out_fh, mode);
    if (rc == 0) {
#if ZVP_FEAT_PB_FOCUS
        zvp_pb_focus_note_open_ex(path, mode);
#endif
#if defined(ZVP_FEAT_DOUBLE_EXP) && ZVP_FEAT_DOUBLE_EXP
        /* 仅零阻塞原子记录写模式打开的 DCIM 目录 JPG 路径，重活交给后台线程 */
        zvp_dexp_note_jpg_write(path, mode);
#endif
#if defined(ZVP_FEAT_VIDEO_META) && ZVP_FEAT_VIDEO_META
        /* 零阻塞记录视频片段写路径，供录像停止时生成调色元数据 sidecar */
        zvp_video_meta_note_mp4_write(path, mode);
#endif
#if defined(ZVP_FEAT_FILTER_LOG) && ZVP_FEAT_FILTER_LOG
        /* 零阻塞记录 DCIM 照片写盘路径，供滤镜记录映射日志与 CSV 输出 */
        zvp_filter_log_note_photo_write(path, mode);
#endif
#if defined(ZVP_FEAT_FILE_SHARE) && ZVP_FEAT_FILE_SHARE
        /* 零阻塞记录新拍 DCIM 照片写盘路径，FTP 模式直接即拍即传、零扫盘 */
        zvp_share_ftp_note_photo_write(path, mode);
        if (out_fh) zvp_share_ftp_note_photo_open_fh(path, mode, *out_fh);
#endif
    }
    return rc;
}

#if defined(ZVP_FEAT_FILE_SHARE) && ZVP_FEAT_FILE_SHARE
typedef int (*zvp_fn_fsys_write_t)(int fh, const void *buf, unsigned int size);
typedef int (*zvp_fn_fsys_close_t)(int fh);

int Fsys_Write(int fh, const void *buf, unsigned int size)
{
    static zvp_fn_fsys_write_t real_fn = NULL;
    zvp_fn_fsys_write_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (zvp_fn_fsys_write_t)resolve_fsys_next_sym("Fsys_Write");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    if (!fn) return -1;
    if (zvp_runtime_is_bypassed()) return fn(fh, buf, size);
    zvp_share_ftp_note_fsys_write_pre(fh, buf, size);
    int rc = fn(fh, buf, size);
    zvp_share_ftp_note_fsys_write_post(fh, size, rc);
    return rc;
}

int Fsys_Close(int fh)
{
    static zvp_fn_fsys_close_t real_fn = NULL;
    zvp_fn_fsys_close_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (zvp_fn_fsys_close_t)resolve_fsys_next_sym("Fsys_Close");
        if (fn) __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
    }
    if (!fn) return -1;
    if (!zvp_runtime_is_bypassed()) {
        zvp_share_ftp_note_fsys_close(fh);
    }
    return fn(fh);
}
#endif

/* 拦截索尼删除文件：仅在进入前零阻塞通知回放对焦模块取消待读/清框并开启静默窗。
 * libInfraFsys.so 内部已自带设备互斥锁 (fsys_GetDeviceMutexId / fsysDep_UnlockDevice)，
 * 外层不得再加非递归 s_fsys_io_lock，以免与插件读卡路径形成跨线程阻塞/锁反转 (#154)。 */
int Fsys_Remove(const char *path)
{
    static zvp_fn_fsys_remove_t real_fn = NULL;
    zvp_fn_fsys_remove_t fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (zvp_fn_fsys_remove_t)resolve_fsys_next_sym("Fsys_Remove");
        if (fn) {
            __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        }
    }
    if (!fn) {
        return -1;
    }
    if (zvp_runtime_is_bypassed()) {
        return fn(path);
    }
#if ZVP_FEAT_PB_FOCUS
    zvp_pb_focus_note_remove(path);
#endif
    return fn(path);
}
