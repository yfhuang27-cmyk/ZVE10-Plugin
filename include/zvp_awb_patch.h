#ifndef ZVP_AWB_PATCH_H
#define ZVP_AWB_PATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 白平衡优先运行期补丁（仅改 av-cam RAM 8 字节，重启/关机即恢复原厂）
 *
 * 目标位点（ZV-E10 2.02/2.03 av-cam.bin，ORIL v4）：
 *  - 0x63B27180 (PA 0x03B27180): 白色优先参数读取
 *      原厂: ldrb.w r5, [r4, #0x930] (读 +88, 局部主系数 432)
 *      补丁: mov.w  r5, #97          (固定 +97, 局部主系数 450)
 *  - 0x63B2718A (PA 0x03B2718A): 氛围优先参数读取
 *      原厂: ldrb.w r5, [r4, #0x931] (读 -24, 局部主系数 208)
 *      补丁: mov.w  r5, #imm8        (柔和 -12 / 均衡 -6 / 强力 -1)
 *  - 0x63B27198 (PA 0x03B27198): 标准分支 B/A 偏移 (原厂 mov r5, sl = 0)
 *      补丁: movs   r5, #imm8        (柔和 +12 / 均衡 +24 / 强力 +38; sl=0 不动)
 *      已实机反汇编验证 0x63B2719A 为 ldr/ldrb/str/cbnz（不读 NZCV 标志），
 *      0x63B271B2 为 sxtb r5, r5，安全覆盖默认 AWB 标准模式与闪灯场景。
 *  - 副参数 (+0x932/+0x933) 与 sl 均保持原厂不变。
 *
 * 默认关闭（纯原厂零写入）；所有写操作均经 ORIL v4 头指纹、上下文锚点预检、
 * 写后回读校验与失败回滚保护，不写入机身 NVRAM/Backup。
 * ========================================================================== */

#define ZVP_AWB_PATCH_WHITE_VAL     97
#define ZVP_AWB_PATCH_AMBIENCE_VAL  (-1)
#define ZVP_AWB_PATCH_STD_VAL       38
#define ZVP_AWB_STOCK_WHITE_VAL     88
#define ZVP_AWB_STOCK_AMBIENCE_VAL  (-24)
#define ZVP_AWB_STOCK_STD_VAL       0

enum {
    ZVP_AWB_LEVEL_OFF      = 0, /* 原厂: 标准 +0  / 氛围 -24 / 白色 +88 */
    ZVP_AWB_LEVEL_SOFT     = 1, /* 柔和: 标准 +12 / 氛围 -12 / 白色 +91（人像/直出/闪灯） */
    ZVP_AWB_LEVEL_BALANCED = 2, /* 均衡: 标准 +24 / 氛围 -6  / 白色 +94（日常通用） */
    ZVP_AWB_LEVEL_STRONG   = 3, /* 强力: 标准 +38 / 氛围 -1  / 白色 +97（去暖/白色优先） */
    ZVP_AWB_LEVEL_FLASH    = 4, /* 闪光: 标准 +6  / 氛围 -16 / 白色 +89（V1mid S 实测专调，轻去暖防发蓝） */
    ZVP_AWB_LEVEL_PORTRAIT = 5, /* 暖肤: 标准 -6  / 氛围 -20 / 白色 +88（搭 v5/v3 闪光夜景暖润肤色） */
    ZVP_AWB_LEVEL_COUNT
};

bool    zvp_awb_patch_apply_level(uint8_t level);
uint8_t zvp_awb_patch_get_level(void);
bool    zvp_awb_patch_apply(void);
bool    zvp_awb_patch_restore(void);
bool    zvp_awb_patch_is_applied(void);

#if defined(ZVP_HOST_TEST)
typedef int (*zvp_awb_phys_read_fn)(uint32_t pa, void *out_buf, size_t len);
typedef int (*zvp_awb_phys_write_fn)(uint32_t pa, const void *buf, size_t len);
void zvp_awb_patch_set_test_ops(zvp_awb_phys_read_fn rd, zvp_awb_phys_write_fn wr);
#endif

#ifdef __cplusplus
}
#endif

#endif /* ZVP_AWB_PATCH_H */
