#ifndef ZVP_BEAUTY_PROBE_H
#define ZVP_BEAUTY_PROBE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 阶段 1：人像美颜 / 瘦脸 / 柔肤 运行期探针（ZV-E10 Gen 1，libObj.so）
 *
 * 默认模式为「只读观测」：
 *   - 5 个 libObj Thumb 函数入口前 8 字节内联 Hook（Fail-Closed 序言比对 + 跳板复现）；
 *   - 观测 BeautyEffectList 14B、76B SDF 美颜包、ThinFace 阈值与人脸判定、
 *     CamMsgConv 柔肤 Liro 0x4057 转换结果与 av-cam 物理内存实时等级；
 *   - 不写机身 Backup / NVRAM，不修改原厂函数输出。
 *
 * 可选实验覆盖（默认全部关闭，关闭菜单/休眠/安全复位立即自动恢复纯原厂）：
 *   - SoftSkin 等级覆盖（0..3 -> Liro 0x4057 payload[8]，关菜单自动关）；
 *   - 静态美颜 14B 列表覆盖（仅在 AppBeauty76Pack 发送前替换 14B 参数，关菜单自动关）。
 * ========================================================================== */

#define ZVP_BKID_BEAUTY_THIN_FACE_TH   0x00350045u
#define ZVP_BEAUTY_MODEL_ID            0xf9u
#define ZVP_BEAUTY_LIST_LEN            14u
#define ZVP_BEAUTY_SDF_LEN             76u
#define ZVP_BEAUTY_MAX_FACES           8u
#define ZVP_BEAUTY_FACE_REC_BYTES      40u
#define ZVP_BEAUTY_THIN_DEFAULT_TH     10u   /* BK 读取失败时原厂回退阈值 10 */

/* libObj.so 函数偏移（FW 2.02 / 2.03 实测 ELF VA == 文件偏移） */
#define ZVP_BEAUTY_OFF_BEGIN_EXEC      0x001a69c4u /* SequenceAppExecBeautyEffectCmd::BeginExecCommand */
#define ZVP_BEAUTY_OFF_APP_PACK76      0x001a6624u /* App 侧 76B SDF 美颜参数打包 */
#define ZVP_BEAUTY_OFF_PIN_SET_PARAM   0x001a72e4u /* Pin 侧 setParamForBeautyEffect 76B 打包 */
#define ZVP_BEAUTY_OFF_THIN_FACE_DATA  0x001a1fb0u /* SequencePinDeliverBeautyEffectCmd::thinFaceData */
#define ZVP_BEAUTY_OFF_SS_CAMMSGCONV   0x00b171c4u /* CamMsgConv SetSoftSkinEffectLevelForLiro */

/* av-cam 物理地址（VMA 0x6448ed5c - 0x60000000 = 0x0448ed5c，Liro 0x4057 等级 u32） */
#define ZVP_BEAUTY_PA_AVCAM_SS_LEVEL   0x0448ed5cu
/* 平滑源参数基址（VMA 0x64469bec - 0x60000000）：+0x56..+0x5b 共 6B 强度、+0x5c u32 */
#define ZVP_BEAUTY_PA_SMOOTH_BASE      0x04469becu

typedef struct zvp_beauty_face_info {
    uint16_t x, y, w, h;
    uint16_t lex, ley, lew, leh;
    uint16_t rex, rey, rew, reh;
    uint16_t lx, ly, lw, lh;
    uint16_t roll, yaw;
    uint8_t  is_eye;
    uint8_t  is_lips;
    uint8_t  thin_flag;
} zvp_beauty_face_info_t;

typedef struct zvp_beauty_probe_snapshot {
    bool     hook_installed;
    uint8_t  hook_mask;          /* bit0..4 对应 5 个 Hook 点是否安装成功 */
    uint32_t lib_base;
    uint32_t call_counts[5];     /* begin / pack76 / pin_param / thin / ss_conv */
    uint32_t suppress_logs;

    /* 1. BeautyEffectList 与 76B SDF 包 */
    uint32_t list_seq;
    uint8_t  last_list[ZVP_BEAUTY_LIST_LEN];     /* BeginExec 读到的 14B */
    uint8_t  face_id;
    bool     has_list;
    uint8_t  last_sdf[ZVP_BEAUTY_SDF_LEN];       /* AppBeauty76Pack 打包后的 76B */
    bool     has_sdf;
    bool     sdf_applied_override;
    uint32_t sdf_seq;

    /* Pin 侧 76B 与 pin 参数 */
    uint8_t  last_pin_sdf[ZVP_BEAUTY_SDF_LEN];
    uint8_t  last_pin_list[ZVP_BEAUTY_LIST_LEN];
    bool     has_pin_sdf;
    uint32_t pin_seq;

    /* 2. ThinFace */
    uint8_t  thin_th_bk;                         /* zvp_hal_backup_read 读取值 */
    int      thin_th_bk_rc;
    uint8_t  thin_th_fallback;                   /* 触发 thinFaceData 时使用的回退值 10 */
    uint8_t  thin_raw_count;
    uint8_t  thin_flagged_count;
    uint8_t  thin_flags[ZVP_BEAUTY_MAX_FACES];
    uint16_t thin_min_w;
    uint16_t thin_min_h;
    uint16_t frame_w;
    uint16_t frame_h;
    bool     has_thin;
    uint32_t thin_seq;
    uint8_t  last_face_count;
    zvp_beauty_face_info_t faces[ZVP_BEAUTY_MAX_FACES];

    /* 3. 实时 SoftSkin (Liro 0x4057) */
    uint8_t  ss_last_pkt[9];                     /* out[0..8] */
    uint8_t  ss_last_level;                      /* 原厂输出 out[8]（映射后为 3/2/1/0） */
    int      ss_last_rc;
    bool     has_ss;
    uint32_t ss_seq;
    uint32_t avcam_ss_level;                     /* /dev/mem 读取 av-cam+0x928 */
    bool     avcam_ss_valid;
    uint8_t  smooth_src[8];                      /* 平滑源参数 +0x56..+0x5d */
    bool     smooth_src_valid;

    /* 4. 覆盖状态（内存态，不落盘） */
    bool     ss_override_on;
    uint8_t  ss_override_level;                  /* 0..3 -> out[8] */
    bool     static_override_on;
    uint8_t  static_override_list[ZVP_BEAUTY_LIST_LEN];
} zvp_beauty_probe_snapshot_t;

/* 直接向原厂 ModelBeautyEffect (model_id=0xf9) 发起静态美颜命令的异步结果 */
typedef struct zvp_beauty_stock_exec_result {
    bool     attempted;
    bool     done;
    int      step;               /* 已完成步数：1=0xf01 初始化, 2=faceId, 3=14B 列表, 4=回读完成 */
    int      init_rc;
    int      init_native_rc;
    int      init_fallback_rc;
    int      face_rc;
    int      list_rc;
    int      pre_info1_found;
    int      pre_info4_found;
    int      post_info1_found;
    int      post_info2_found;
    int      post_info3_found;
    int      post_info4_found;
    int      post_val_101;
    int      post_val_102;
    int      post_val_103;
    int      post_list[ZVP_BEAUTY_LIST_LEN];
    int      post_match_count;
} zvp_beauty_stock_exec_result_t;

/* 生命周期与运行期接口 */
int  zvp_beauty_probe_init(void);
bool zvp_beauty_probe_is_hooked(void);
uint8_t zvp_beauty_probe_hook_mask(void);
void zvp_beauty_probe_uninstall(void);
void zvp_beauty_probe_set_auto_install(bool enabled);
bool zvp_beauty_probe_get_auto_install(void);

/* 周期 tick：在 UI 菜单打开时轮询 Backup / av-cam 物理内存并决定是否刷新界面。
 * 返回 true 表示快照有更新。 */
bool zvp_beauty_probe_tick(uint64_t now_ms, bool menu_visible);
void zvp_beauty_probe_refresh_physical(void);

/* 快照拷贝（线程安全，关中断禁用下纯自旋短临界区） */
void zvp_beauty_probe_get_snapshot(zvp_beauty_probe_snapshot_t *out);

/* 实验性覆盖控制（默认全关；菜单关闭或休眠时必须关闭） */
void zvp_beauty_probe_set_ss_override(bool on, uint8_t level);
void zvp_beauty_probe_set_static_override(bool on);
void zvp_beauty_probe_set_static_byte(unsigned idx, uint8_t val);
void zvp_beauty_probe_clear_overrides(const char *reason);

/* 一键直接驱动原厂 ModelBeautyEffect (model_id=0xf9) 执行静态美颜（异步主循环触发）：
 *   1) 通过原厂导出 ModelBeautyEffectToInstance 创建实例并初始化（不依赖 ModelManager 预加载）
 *   2) 直接调用内部命令 0x34(初始化) / 0x1d(faceId) / 0x1f(写 14B 美颜列表 0x300..0x30d)
 *   3) 直接调用内部命令 0x1e 发送 MWF ObjMsg(0x3900/0x301f) 给 OBJEFFECT 模块
 *   4) 回读 Model 字段与探针快照，校验 14B 列表与下游执行情况 */
int  zvp_beauty_probe_start_stock_beauty(const uint8_t list14[ZVP_BEAUTY_LIST_LEN],
                                         uint8_t face_id);
int  zvp_beauty_probe_exit_stock_beauty(void);
bool zvp_beauty_probe_stock_beauty_busy(void);
void zvp_beauty_probe_get_stock_result(zvp_beauty_stock_exec_result_t *out);

/* 自定义 KKNR 硬件实时柔肤参数（av-cam.bin GOT[0x04642bb8] -> 复合 RAM 调参表）
 * 上半表 +0x000..+0x0a1: STL_KKNR (0x6399d79c) 几何/双边/LPF 参数
 * 下半表 +0x21c..+0x527: AV_SS 档位函数 (0x639732b0) T0/T1/T2/T3 四档主强度矩阵
 * 默认关闭；启用前校验上下半表双重指纹并快照原厂 0x558B，还原/休眠/安全复位/卸载时自动写回原厂。
 * 关菜单去拍照时不自动还原，以便实拍/录像生效。 */
#define ZVP_BEAUTY_PA_KKNR_GOT         0x04642bb8u
#define ZVP_BEAUTY_KKNR_SNAP_LEN       0x0558u
#define ZVP_BEAUTY_KKNR_PRESET_SLOTS   4u
#define ZVP_BEAUTY_KKNR_PRESET_FILE    "/setting/zvc/beauty_fc_presets.cfg"

typedef struct zvp_beauty_kknr_params {
    bool     enabled;          /* 是否已写入自定义值到运行期 RAM */
    bool     orig_valid;       /* 是否已成功快照原厂 0x558B */
    bool     fingerprint_ok;   /* 上下半表指纹校验是否通过（Fail-Closed） */
    uint32_t table_pa;         /* 实际物理地址（如 0x044a6b46） */
    /* 下半表 AV_SS 主控矩阵（0x639732b0，决定关/低/中/高真正强度！） */
    uint16_t ss_hi;            /* T0 (+0x4c8/+0x404) 高档上限柔肤强度（0..2047, 原厂 256） */
    uint16_t ss_lo;            /* T1 (+0x33c) 高档基础柔肤强度（0..2047, 原厂 64, <=ss_hi） */
    uint16_t ss_sz_min;        /* T2 (+0x35c/+0x3fe) 人脸尺寸下限（1..1000, 原厂 75） */
    uint16_t ss_sz_max;        /* T3 (+0x37c/+0x400) 人脸尺寸上限（>ss_sz_min..2000, 原厂 200） */
    /* 上半表 STL_KKNR 参数（0x6399d79c） */
    uint8_t  gain;             /* +0x00..+0x17 统一倍率（128=1.0x, 0..255） */
    uint16_t flat_mylev;       /* +0x36..+0x3d 平坦区磨皮强度（0..4095, 原厂 75） */
    uint8_t  flat_diff;        /* +0x3e..+0x41 平坦区容差范围（0..255, 原厂 128..255） */
    uint16_t edge_mylev;       /* +0x42..+0x49 边缘区磨皮强度（0..4095, 原厂 200） */
    uint8_t  edge_diff;        /* +0x4a..+0x4d 边缘保边容差（0..255, 原厂 28..64） */
    uint16_t lpf_yy;           /* +0x6a..+0x79 亮度柔化强度（0..2047, 原厂 80） */
    uint16_t lpf_mp;           /* +0x92..+0xa1 皮肤融合强度（0..2047, 原厂 300） */
    uint8_t  eps_th;           /* +0x7a..+0x81 细节保护阈值（0..255, 原厂 48） */
    int      last_rc;          /* 最近一次读取/写入返回码 */
} zvp_beauty_kknr_params_t;

typedef struct zvp_beauty_kknr_preset_store {
    uint8_t                  active_slot;                        /* 0..3 当前选中的 FC 预设槽 */
    bool                     used[ZVP_BEAUTY_KKNR_PRESET_SLOTS]; /* 该槽位是否已由用户保存 */
    zvp_beauty_kknr_params_t slots[ZVP_BEAUTY_KKNR_PRESET_SLOTS];
} zvp_beauty_kknr_preset_store_t;

void zvp_beauty_kknr_get_params(zvp_beauty_kknr_params_t *out);
void zvp_beauty_kknr_default_params(zvp_beauty_kknr_params_t *p);
void zvp_beauty_kknr_sanitize_params(zvp_beauty_kknr_params_t *p);
void zvp_beauty_kknr_fill_level_params(zvp_beauty_kknr_params_t *p, int level); /* 0=低, 1=中, 2=高 */
int  zvp_beauty_kknr_probe_and_snapshot(void);
int  zvp_beauty_kknr_apply(const zvp_beauty_kknr_params_t *req);
int  zvp_beauty_kknr_apply_level(int level);   /* 0=低, 1=中, 2=高 */
int  zvp_beauty_kknr_apply_preset(int preset_id); /* 兼容旧接口，内部转调 apply_level */
int  zvp_beauty_kknr_enable_active(void);      /* 开启 FC：优先恢复当前 F 槽已保存预设，否则用当前参数 */
int  zvp_beauty_kknr_restore(const char *reason);

/* FC 独立用户预设槽（F1..F4，重启持久化至 /setting/zvc/beauty_fc_presets.cfg） */
void zvp_beauty_kknr_preset_store_init(zvp_beauty_kknr_preset_store_t *s);
int  zvp_beauty_kknr_preset_store_save_file(const zvp_beauty_kknr_preset_store_t *s, const char *path);
int  zvp_beauty_kknr_preset_store_load_file(zvp_beauty_kknr_preset_store_t *s, const char *path);
void zvp_beauty_kknr_get_preset_store(zvp_beauty_kknr_preset_store_t *out);
int  zvp_beauty_kknr_save_user_preset(int slot_idx);
int  zvp_beauty_kknr_select_user_preset(int slot_idx);

/* 纯逻辑辅助函数（主机单测直接覆盖） */
uint8_t zvp_beauty_softskin_tbb_level(uint32_t value_id, bool *ok);
uint16_t zvp_beauty_thin_min_dim(uint16_t frame_dim, uint8_t th);
void zvp_beauty_list_to_sdf_offsets(const uint8_t list[14], uint8_t sdf[76]);
void zvp_beauty_format_list_summary(const uint8_t list[14], char *buf, size_t cap);

#if defined(ZVP_HOST_TEST)
typedef struct zvp_beauty_test_ops {
    uintptr_t (*find_module_base)(const char *soname);
    int (*read_mem)(uintptr_t addr, void *out_buf, size_t len);
    int (*write_mem)(uintptr_t addr, const void *buf, size_t len);
    int (*phys_read)(uint32_t pa, void *out_buf, size_t len);
    int (*phys_write)(uint32_t pa, const void *buf, size_t len);
    int (*backup_read)(uint32_t bkid, void *buf);
    void (*log)(const char *msg);
} zvp_beauty_test_ops_t;

void zvp_beauty_probe_set_test_ops(const zvp_beauty_test_ops_t *ops);
void zvp_beauty_probe_test_reset(void);

/* 直接调用包装后的处理函数（模拟 trampoline 调用） */
int      zvp_beauty_test_call_begin(void *self);
int      zvp_beauty_test_call_pack76(void *self, uint8_t *out76);
void     zvp_beauty_test_call_pin_param(void *self, uint8_t *out76, const uint8_t *faceInfo);
uint8_t  zvp_beauty_test_call_thin(void *self, const uint8_t *inFaces, uint8_t *outFlags);
int      zvp_beauty_test_call_ss_conv(const void *objMsg, uint8_t *out9, uint32_t ch);

/* 测试专用：替换「调用原函数」桩，验证跳板透传参数/返回值 */
void zvp_beauty_test_set_orig_stubs(
    int (*begin)(void *),
    int (*pack76)(void *, uint8_t *),
    void (*pin_param)(void *, uint8_t *, const uint8_t *),
    uint8_t (*thin)(void *, const uint8_t *, uint8_t *),
    int (*ss_conv)(const void *, uint8_t *, uint32_t));
#endif

#ifdef __cplusplus
}
#endif

#endif /* ZVP_BEAUTY_PROBE_H */
