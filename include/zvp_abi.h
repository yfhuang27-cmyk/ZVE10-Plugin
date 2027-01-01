#ifndef ZVP_ABI_H
#define ZVP_ABI_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Sony ZV-E10 (ILCE-ZV-E10 / Gen 1 BIONZ X) 离线反汇编已确认之二进制偏移与签名
 * 注意：运行期仅在校验基址、机器码前缀并成功 dlsym 后才触发操作
 * ========================================================================== */

#define ZVP_SCREEN_WIDTH  640
#define ZVP_SCREEN_HEIGHT 480

/* libNetService.so :: isValidWifi5GHz() Thumb-2 补丁点 */
#define ZVP_OFF_NETSVC_ISVALID_5GHZ  0x00065AB8u
static const uint8_t ZVP_ORIG_ISVALID_5GHZ[4]  = { 0x90u, 0xB5u, 0x95u, 0xB0u }; /* push {r4,r7,lr}; sub sp, #0x54 */
static const uint8_t ZVP_PATCH_ISVALID_5GHZ[4] = { 0x01u, 0x20u, 0x70u, 0x47u }; /* movs r0, #1; bx lr */

/* CautionConfig.so :: Wi-Fi 国家限制表 TBB case 12 (0x20 TypeRK -> 0x1B TypeNB) */
#define ZVP_OFF_CAUTION_WIFI_CASE    0x00D778E4u
#define ZVP_ORIG_CAUTION_BYTE        0x20u
#define ZVP_PATCH_CAUTION_BYTE       0x1Bu

/* libbackup.so Backup ID 常量（所有写操作均不调用 Backup_sync_subsystem） */
#define ZVP_BKID_SUBSYS_NET          0x013Eu
#define ZVP_BKID_WIFI_5G_ENABLE      0x013E003Au /* 实为 5GHz Ch36 AP 允许位（CN 出厂=0，149..165=1），勿作开关覆写 */
#define ZVP_BKID_WIFI_AP_CH_BAND     0x013E0061u /* 2B 小端格式：[0]=band(1=2.4G,2=5G), [1]=channel(0xFF=Auto) */
#define ZVP_WIFI_BAND_24G            0x01u
#define ZVP_WIFI_BAND_5G             0x02u
#define ZVP_WIFI_CH_AUTO             0xFFu

/* ZV-E10 无线 NVRAM 地区配置与原生频段菜单开关（参照 dino2048 方案适配中国大陆 CN1/CN2） */
#define ZVP_BKID_SUBSYS_NVRAM        0x00A5u
#define ZVP_BKID_WIFI_NVRAM_GO       0x00A5000Bu /* 热点(GO) NVRAM 编号：原厂=0x09(XR/83 仅2.4G), CN=0x02(XR/76) */
#define ZVP_BKID_WIFI_NVRAM_STA      0x00A5000Cu /* 访问点扫描/路由器(STA) NVRAM：原厂=0x09(XR/83), CN=0x16(22,XR/143) */
#define ZVP_WIFI_NVRAM_CN_GO         0x02u
#define ZVP_WIFI_NVRAM_CN_STA        0x16u       /* 十进制 22 */

#define ZVP_BKID_SUBSYS_SYS          0x0107u
#define ZVP_BKID_WIFI_BAND_MENU      0x01071C54u /* 原生 2.4G/5G 频段菜单启用属性：1=启用, 0=禁用 */

/* libObj.so 关键原生偏移与结构体成员布局（已由反汇编实证确认） */
#define ZVP_CACHEIMG_ALLOC_SIZE      0x0400u /* GEN_CacheInsImg 安全上界（已知使用至 +0x20e） */
#define ZVP_CACHEIMG_OFF_IMGDATA     0x015Cu /* 内嵌 libra::ImageData */
#define ZVP_CACHEIMG_OFF_SPRITE      0x0164u /* 内嵌 ux::gfxeng::Sprite */
#define ZVP_CACHEIMG_OFF_INIT_FLAG1  0x020Cu
#define ZVP_CACHEIMG_OFF_INIT_FLAG2  0x020Du
#define ZVP_CACHEIMG_OFF_INIT_DONE   0x020Eu
#define ZVP_GFXIMG_OFF_BMP           0x0018u /* GraphicsImage::sys_getInternalObject 实证偏移 */
#define ZVP_GFXIMG_OFF_DIRTY         0x0022u /* GraphicsImage dirty flag (0x6427ce: strh r3, [r0, #34]) */

/* Sprite / Element 内部刷新函数（libObj.so 未导出但可通过前缀机器码校验） */
#define ZVP_OFF_SPRITE_SET_IMG       0x00624DD5u /* Thumb (+1) */
#define ZVP_OFF_SPRITE_INVALIDATE    0x00624EB5u /* Thumb (+1) ImageSprite::reloadFromResource */
#define ZVP_OFF_ELEMENT_INVALIDATE   0x0062798Bu /* Thumb (+1) Element::invalidate(elem, check_rect) */
#define ZVP_OFF_ELEMENT_MARK_DIRTY   0x008646F1u /* Thumb (+1) Element::markDirty(elem) -> 置位 +0x8 bit0 */
#define ZVP_OFF_GFXIMG_SET_DIRTY     0x006427C9u /* Thumb (+1) 置位 GraphicsImage +0x22 = 1 */
#define ZVP_WIDGETBASE_ONANIMATE_SLOT_DEFAULT 32u /* 0x80 / 4 */

/* CreateImageParam 像素格式：7 = RGBA4444 (4-4-4-4 带 Alpha 透明通道) */
#define ZVP_PIXEL_FMT_RGBA4444       7

/* PrFILE2 / libInfraFsys.so 盘符掩码与禁用门禁文件
 * 注意：ZV-E10 真机上 A: (bit 0) 为机内虚拟 INFO/LICENSE 盘（无论是否插卡均存在），
 *       物理 SD 卡槽为 B: (bit 1 = 0x02)。 */
#define ZVP_FSYS_DRIVE_A_BIT         0x01u
#define ZVP_FSYS_DRIVE_B_BIT         0x02u
#define ZVP_FSYS_DRIVE_SD_MASK       0x02u
#define ZVP_GATE_DISABLE_FILE_NAME   "ZVP_OFF"
#define ZVP_GATE_UNINSTALL_NAME      "ZVP_UNINSTALL"
#define ZVP_GATE_DISABLE_PATH_FSYS   "B:/ZVP_OFF"
#define ZVP_GATE_DISABLE_PATH_POSIX1 "/mnt/sd/ZVP_OFF"
#define ZVP_GATE_DISABLE_PATH_POSIX2 "/tmp/ZVP_OFF"

/* 启动看门狗自熔断与持久化启动模式文件 */
#define ZVP_BOOT_GUARD_PATH          "/tmp/zvp_boot_guard"
#define ZVP_MODE_DMODE_PATH          "/setting/mode/dmode"
#define ZVP_MODE_PRELOAD_PATH        "/setting/mode/preload"
#define ZVP_BOOT_GUARD_MAX_FAILS     2u
#define ZVP_BOOT_GUARD_HEALTHY_MS    5000u

/* ============================================================================
 * Sony _InfraInputEvent 结构体布局（实机与 touch_bridge.c 一致，24 字节）
 * ========================================================================== */
typedef struct zvp_infra_input_event {
    uint32_t w0;
    uint32_t w1;
    uint32_t w2;
    uint32_t w3;
    uint32_t w4;
    uint32_t w5;
} zvp_infra_input_event_t;

/* 实机日志 + viewUnified2.so 0xc2c384..0xc2c848 确认的 ZV-E10 面板按键、拨轮与触摸事件常量 */
#define ZVP_KEY_POWER                0x15010010u /* KEY_TACT_POWER (0x0002) / SLIKEY_SLI_POWER_OFF (0x01d2) 电源关机开关 */
#define ZVP_KEY_ENTER                0x15010040u /* KEY_TACT_ENTER (0x01ac) 方向键中心 OK 键 */
#define ZVP_KEY_UP                   0x15010050u /* KEY_TACT_UP    (0x0003) */
#define ZVP_KEY_DOWN                 0x15010060u /* KEY_TACT_DOWN  (0x0030) */
#define ZVP_KEY_RIGHT                0x15010070u /* KEY_TACT_RIGHT (0x01af) */
#define ZVP_KEY_LEFT                 0x15010080u /* KEY_TACT_LEFT  (0x0015) */
#define ZVP_KEY_PLAY                 0x150100D0u /* KEY_TACT_PLAY  (0x01f7) */
#define ZVP_KEY_DELETE               0x150100E0u /* KEY_TACT_DELETE(0x01f8) */
#define ZVP_KEY_MENU                 0x150100F0u /* KEY_TACT_MENU  (0x01ab) */
#define ZVP_KEY_FN                   0x15010100u /* KEY_TACT_FN    (0x7095) Fn 功能键 */
#define ZVP_KEY_C1_DEFAULT           0x150102A0u /* 实机 C1 主事件码 */
#define ZVP_KEY_C1_DEFOCUS_AUX       0x15010310u /* 实机 C1 伴生散焦功能码 */
#define ZVP_KEY_MOVIE                0x150104C0u /* 机顶独立 MOVIE 录制键（仅作 Fn 联动组合键时由输入层拦截，绝不改写原厂槽位） */

/* 实机日志 + viewUnified2.so (0xc2c850..0xc2d1bc) 确认的变焦拨杆及各自定义目标按键码 */
#define ZVP_KEY_AF_MF                0x15010110u /* KEY_TACT_AF_MF (0x7091) */
#define ZVP_KEY_AEL                  0x15010120u /* KEY_TACT_AEL (0x7090) */
#define ZVP_KEY_EXP_COMP             0x15010130u /* KEY_TACT_EXP (0x7093) 曝光补偿 */
#define ZVP_KEY_ISO                  0x15010140u /* KEY_TACT_ISO (0x704f) */
#define ZVP_KEY_WB                   0x15010150u /* KEY_TACT_WB (0x7098) 白平衡 */
#define ZVP_KEY_DRIVE                0x15010160u /* KEY_TACT_DRIVE (0x7092) 驱动模式 */
#define ZVP_KEY_EXP_FOCUS            0x15010170u /* KEY_TACT_EXP_FOCUS (0x7061) 放大对焦主码 */
#define ZVP_KEY_EXP_FOCUS_ALT        0x150102F0u /* KEY_TACT_EXP_FOCUS 备用事件码 */
#define ZVP_KEY_DISP                 0x15010180u /* KEY_TACT_DISP (0x01f9) */
#define ZVP_KEY_ZOOM_T               0x15010200u /* KEY_TACT_TELE (0x01f5) 变焦拨杆 T 端主码 */
#define ZVP_KEY_ZOOM_T_AUX           0x15010204u /* 变焦拨杆 T 端伴生辅码 (+2~3ms) */
#define ZVP_KEY_ZOOM_W               0x15010210u /* KEY_TACT_WIDE (0x01f3) 变焦拨杆 W 端主码 */
#define ZVP_KEY_ZOOM_W_AUX           0x15010214u /* 变焦拨杆 W 端伴生辅码 (+2~3ms) */
#define ZVP_KEY_PEAKING              0x150102D0u /* KEY_TACT_PEAKING (0x70ce) */
#define ZVP_KEY_ZEBRA                0x150102E0u /* KEY_TACT_ZEBRA (0x70cf) */
#define ZVP_KEY_CUSTOM2              0x15010320u /* 已失效：ZV-E10 活跃 getFuncEvent 表无此键 */
#define ZVP_KEY_CUSTOM3              0x15010350u /* 已失效：ZV-E10 活跃 getFuncEvent 表无此键 */
#define ZVP_KEY_CUSTOM4              0x150103A0u /* KEY_TACT_CUSTOM4 虚拟槽 0（ZV-E10 无物理 C4 键，活跃表命中） */
#define ZVP_KEY_VSLOT_B              0x150103B0u /* 虚拟槽 1（镜头 Focus Hold 键 hw=0x0f000004，活跃表命中，仅双功能占用时按需启用） */
#define ZVP_KEY_EXP_MODE             0x150104B0u /* KEY_TACT_EXPOSURE_MODE (0x7100) 模式切换（活跃表无此键） */

/* 虚拟槽位存活实证（viewUnified2.so 0xc47258，206 项 × 0xfc 字节的 getFuncEvent 缓存表）：
 * 每项首字为 keycode|state，同一按键有 state 1/2/4 三条。
 *   ✅ 0x150103A0 (C4，机身无物理键) / 0x150103B0 (镜头 Focus Hold 键 hw=0x0f000004，按需作为槽 1)
 *   ⛔ 0x150104C0 (hw=0x01f0, 0x010709A7/0x01071CE7) 为机顶独立 MOVIE 录像物理键，严禁插件触碰或改写！
 *   ❌ 0x15010120 (AEL) / 0x15010320 (C2) / 0x15010350 (C3) / 0x150102A0 (C1) / 0x150104B0
 * 写 Backup 只能激活表内槽位，表外的槽位按下永远没有事件 —— 这就是
 * 「放大对焦 / 曝光模式 / 虚拟 C2 / 虚拟 C3 全失效」的根因。 */

/* 自定义键 Backup ID 映射（viewUnified2.so 0x2f9f10..0x2fa040 与 TriggerTable 实证）：
 * ZV-E10 无 AEL/AFMF/C4 物理键，仅通过 RAM Backup_write 激活 TriggerTable 自定义功能 */
#define ZVP_BKID_KEY_AEL_STILL       0x01070671u /* 已失效槽位，仅保留供日志对照 */
#define ZVP_BKID_KEY_AEL_MOVIE       0x01071998u
#define ZVP_BKID_KEY_AFMF_STILL      0x01070672u /* prop 0x08810020 -> 0x15010110 */
#define ZVP_BKID_KEY_AFMF_MOVIE      0x01071999u
#define ZVP_BKID_KEY_C4_STILL        0x01070C15u /* prop 0x0881002c -> 0x150103A0 */
#define ZVP_BKID_KEY_C4_MOVIE        0x010719A7u
#define ZVP_BKID_KEY_C1_STILL        0x01070C71u
#define ZVP_BKID_KEY_C1_MOVIE        0x0107199Cu
#define ZVP_BKID_KEY_C2_STILL        0x01070C72u /* 已失效槽位 */
#define ZVP_BKID_KEY_C2_MOVIE        0x0107199Fu
#define ZVP_BKID_KEY_C3_STILL        0x010713C6u /* 已失效槽位 */
#define ZVP_BKID_KEY_C3_MOVIE        0x0107199Eu
/* 虚拟槽 1 的 Backup ID（镜头 Focus Hold 键，viewUnified2.so prop 0x0881002d -> hw 0x0f000004） */
#define ZVP_BKID_KEY_VSLOT_B_STILL   0x01071741u /* -> 0x150103B0 */
#define ZVP_BKID_KEY_VSLOT_B_MOVIE   0x0107199Au

/* Sony viewUnified2 Backup 存储层自定义键 FuncID（FW 2.02/2.03 通用；勿填 CautionConfig UI 枚举值）
 * 实证来源：viewUnified2.so (0x42c6d4 getFuncEvent -> t_c4 0xd55e0c / t_ael 0xd56738 与
 * CmnViewProcessDataElementCustom* get/set 转换表；Still/Movie 与 AEL/C4 在 Backup 层统一) */
#define ZVP_CUST_FID_SHOOT_MODE      0x1Fu /* 拍摄/曝光模式 Shootingmode (t_c4=0x150a0042 / t_ael=0x150a0b12，仍保留仅 AEL 分配) */
#define ZVP_CUST_FID_WB              0x0Bu /* 白平衡 WhiteBalance (C4 ui=0x11 / AEL ui=0x10 -> bk=0x0B) */
#define ZVP_CUST_FID_AEL_TOGGLE_M    0x13u /* Movie AE 锁定切换 AELToggle (ui=0x19 -> bk=0x13) */
#define ZVP_CUST_FID_AEL_TOGGLE_S    0x13u /* Still AE 锁定切换 AELToggle (ui=0x1B -> bk=0x13) */
#define ZVP_CUST_FID_AFMF_TOGGLE     0x18u /* AF/MF 切换 AFMFToggle (Still ui=0x24 / Movie ui=0x22 -> bk=0x18) */
#define ZVP_CUST_FID_FOCUS_MAG_M     0x1Du /* Movie 对焦放大 FocusMagnifier (ui=0x2C -> bk=0x1D) */
#define ZVP_CUST_FID_FOCUS_MAG_S     0x1Du /* Still 对焦放大 FocusMagnifier (ui=0x2E -> bk=0x1D) */
#define ZVP_CUST_FID_NOT_SET         0x00u /* 未设定 NotSet (C4/AEL Still/Movie 统一 bk=0x00) */
#define ZVP_CUST_FID_PEAKING_M       0xA9u /* Movie 峰值开关 PeakingDisplaySel (ui=0x67 -> bk=0xA9) */
#define ZVP_CUST_FID_ZEBRA_M         0xA8u /* Movie 斑马纹开关 ZebraDisplaySel (ui=0x68 -> bk=0xA8) */
#define ZVP_CUST_FID_PEAKING_S       0xA9u /* Still 峰值开关 PeakingDisplaySel (ui=0x69 -> bk=0xA9) */
#define ZVP_CUST_FID_ZEBRA_S         0xA8u /* Still 斑马纹开关 ZebraDisplaySel (ui=0x6A -> bk=0xA8) */

/* 原厂「自定义操作 → 自定义键」高频功能 FuncID（viewUnified2.so 0x6fa68c / 0x6ff8f0 + 0xd55e0c 实证）：
 * 实证说明：原厂自定义键 FuncID 由 getFuncEvent (0xd55e0c t_c4 / 0xd56738 t_ael) 与
 *           CustomKey 属性映射函数 (0x6fa68c prop=0x181 / 0x6ff8f0 prop=0x196) 直接确定，
 *           不能按 0xd83c28 数组下标与 CautionConfig 名称表强行对齐。
 * 说明：0x05 (AFarea) 与 0x43 (AFareaPhase) 在 t_c4/t_ael 均映射相同事件 0x150A00F2/0x150A05D2；
 *       0x16 (ObjectTracking) -> 0x150A0202 与 0x62 (LockOnAFwCenter) -> 0x150A1102 为不同事件。 */
#define ZVP_CUST_FID_ISO             0x08u /* ISO 感光度 ISOsensitivity (t_c4=0x150A0122) */
#define ZVP_CUST_FID_EXP_COMP        0x01u /* 曝光补偿 ExposureComp (t_c4=0x150A00B2) */
#define ZVP_CUST_FID_METERING        0x09u /* 测光模式 Meteringmode (t_c4=0x150A0132) */
#define ZVP_CUST_FID_DRIVE_MODE      0x02u /* 驱动模式 Drivemode (t_c4=0x150A00C2) */
#define ZVP_CUST_FID_CREATIVE_STYLE  0x0Du /* 创意风格 CreativeStyle (t_c4=0x150A0172) */
#define ZVP_CUST_FID_FOCUS_MODE      0x04u /* 对焦模式 Focusmode (t_c4=0x150A00E2) */
#define ZVP_CUST_FID_FOCUS_AREA      0x05u /* 对焦区域 AFarea (t_c4=0x150A00F2) */
#define ZVP_CUST_FID_FACE_DETECT     0x07u /* 人脸检测/笑脸快门 FaceDetectionSmileShutter (t_c4=0x150A0112) */
#define ZVP_CUST_FID_SOFT_SKIN       0x21u /* 柔肤效果 SoftSkinMode (t_c4=0x150A0512) */
#define ZVP_CUST_FID_PORTRAIT_FRAME  0x26u /* 肖像构图 PortraitiFraming (t_c4=0x150A02D2) */
#define ZVP_CUST_FID_LOCK_ON_AF      0x16u /* 对象跟踪 Lock-on AF / ObjectTracking (t_c4=0x150A0202) */
#define ZVP_CUST_FID_AEL_HOLD        0x12u /* AE 锁定按住 AELHold */
#define ZVP_CUST_FID_AFMF_HOLD       0x17u /* AF/MF 按住 AFMFHold */
#define ZVP_CUST_FID_PICTURE_PROFILE 0x61u /* 图像配置文件 PictureProfile (t_c4=0x150A10E2) */

/* ZV-E10 FW 2.03，正常与 180° 翻转事件码。
 * TOP 为机顶控制拨盘，WHEEL 为中央键外圈。对应关系由 R208 实机操作确认。 */
#define ZVP_KEY_DIAL_TOP             0x15070030u /* hw 0x10000013 */
#define ZVP_KEY_DIAL_WHEEL           0x15070040u /* hw 0x10000016 */
#define ZVP_KEY_DIAL_TOP_R180        0x150700D0u
#define ZVP_KEY_DIAL_WHEEL_R180      0x150701C0u

/* 兼容旧版 16-bit 键码备选 */
#define ZVP_KEY_LEGACY_UP            0x0003u
#define ZVP_KEY_LEGACY_DOWN          0x0030u
#define ZVP_KEY_LEGACY_LEFT          0x0015u
#define ZVP_KEY_LEGACY_RIGHT         0x01AFu
#define ZVP_KEY_LEGACY_ENTER         0x01ACu
#define ZVP_KEY_LEGACY_MENU          0x01ABu

#define ZVP_EV_W0_TOUCH_MAGIC        0x11013001u
#define ZVP_EV_TYPE_TOUCH            0x0002u

/* libObj.so 0x11cb80 / 0x11e6ae 实测布局：w1 高16位为 X (0..639)，低16位为 Y (0..479) */
#define ZVP_TOUCH_UNPACK_X(w1)       ((int16_t)(((uint32_t)(w1) >> 16) & 0xFFFFu))
#define ZVP_TOUCH_UNPACK_Y(w1)       ((int16_t)((uint32_t)(w1) & 0xFFFFu))

/* viewUnified2.so 0x429b14 私有回调直接送入 InputService::createEvent 的中心 OK 键事件码 */
#define ZVP_EV_ENTER_RELEASE         (ZVP_KEY_ENTER | 0x1u) /* 0x15010041u */
#define ZVP_EV_ENTER_PRESS           (ZVP_KEY_ENTER | 0x2u) /* 0x15010042u */

/* Sony libbackup.so / libInfraFsys.so 原生签名 */
typedef int      (*zvp_fn_backup_read_t)(uint32_t bkid, void *buf);
typedef uint32_t (*zvp_fn_backup_datasize_t)(uint32_t bkid);
typedef int      (*zvp_fn_backup_write_t)(uint32_t subsys, uint32_t bkid, const void *buf);
typedef uint32_t (*zvp_fn_fsys_mounts_t)(void);
typedef int      (*zvp_fn_fsys_open_t)(const char *path, int *p_handle, int flags);
typedef int      (*zvp_fn_fsys_close_t)(int handle);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_ABI_H */
