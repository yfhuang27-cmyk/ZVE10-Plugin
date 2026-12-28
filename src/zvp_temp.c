/* 温度监测：通过 OSAL 同步消息 0x92026f 读取内核 upm.ko 的传感器温度
 *   cmd 28 -> 机身温度（out[0x10] 16-bit LE，10 位 NTC ADC 计数，反比于温度）
 *   cmd 1  -> 电池温度（out[0x10] 1 byte，单位 °F；输入 slot=byte[0x1c]）
 * 读数换算为摄氏×10 存入 runtime，供右上角状态浮窗显示。
 *
 * 重要：osal_snd_sync_msg 只是同步投递回调，既不入队也不释放消息；消息归调用方所有，
 * 每次 osal_valloc_msg_wait 申请的消息无论发送成败都必须用 osal_free_msg(msg_id, msg) 归还。
 * 不归还的话每轮泄漏 2 条 64 字节消息，UIPC vpool（256 KiB 共享池）约十几分钟耗尽，
 * 随后 osal_valloc_msg_wait(wait=1) 永久阻塞，录制等依赖 UIPC 的相机线程一起卡死。
 */
#include <dlfcn.h>
#include <pthread.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include "zvp_runtime.h"

#if defined(__arm__) && !defined(ZVP_HOST_TEST)
__asm__(".symver dlsym, dlsym@GLIBC_2.4");
__asm__(".symver pthread_create, pthread_create@GLIBC_2.4");
__asm__(".symver pthread_detach, pthread_detach@GLIBC_2.4");
#endif

#define ZVP_TEMP_OSAL_MSG_ID 0x92026fu

typedef int (*zvp_osal_valloc_fn)(unsigned int, void **, unsigned int, unsigned int);
typedef int (*zvp_osal_snd_fn)(unsigned int, void *);
typedef int (*zvp_osal_free_fn)(unsigned int, void *);

static int temp_query_byte(zvp_osal_valloc_fn va, zvp_osal_snd_fn sn,
                           zvp_osal_free_fn fr, unsigned char cmd,
                           unsigned char *out16)
{
    void *msg = NULL;
    if (!va || !sn || !fr) return -1;
    if (va(ZVP_TEMP_OSAL_MSG_ID, &msg, 64u, 1u) != 0 || !msg) return -1;
    memset(msg, 0, 64);
    uint8_t *b = (uint8_t *)msg;
    b[0] = 0x01;
    b[1] = 0x01;
    b[0x1a] = cmd;
    b[0x1c] = 0u; /* battery slot 0 */
    int rc = sn(ZVP_TEMP_OSAL_MSG_ID, msg);
    if (rc == 0) {
        out16[0] = b[0x10];
        out16[1] = b[0x11];
    }
    /* 同步发送不释放消息：无论成功失败都必须归还到 UIPC 共享池 */
    int frc = fr(ZVP_TEMP_OSAL_MSG_ID, msg);
    {
        static int s_free_ok_logged = 0, s_free_err_logged = 0;
        if (frc == 0 && !s_free_ok_logged) {
            s_free_ok_logged = 1;
            zvp_logf("[temp] osal_free_msg ok rc=0 msg=%p", msg);
        } else if (frc != 0 && s_free_err_logged < 3) {
            s_free_err_logged++;
            zvp_logf("[temp] osal_free_msg FAIL rc=%d msg=%p", frc, msg);
        }
    }
    return rc;
}

/* 机身温度：cmd28 的原始值是 10 位 NTC 热敏电阻 ADC 计数（温度升高 → 阻值/计数下降）。
 * 按 NTC β 模型反算（上拉 4.7k、R25=10k、B=3435 为电路假设值）：绝对精度约±2~3°C，
 * 升温/回落趋势与相对变化可靠；raw694（静置）约 25.2°C。 */
static int conv_box_c10(int raw)
{
    if (raw < 20 || raw > 1015) return -1;
    double alpha = (double)raw / 1023.0;
    if (alpha <= 0.02 || alpha >= 0.985) return -1;
    double r = 4700.0 * alpha / (1.0 - alpha);
    double inv_t = 0.003354016 + __builtin_log(r / 10000.0) / 3435.0; /* 1/298.15K + ln(R/R25)/B */
    if (inv_t <= 0.0) return -1;
    double tc = 1.0 / inv_t - 273.15;
    int c10 = (int)(tc * 10.0 + (tc >= 0.0 ? 0.5 : -0.5));
    if (c10 < -400 || c10 > 1200) return -1;
    return c10;
}

/* 电池温度：cmd1 的原始值为 °F 整数，直接换算 °C ×10 */
static int conv_batt_c10(int raw)
{
    if (raw <= 0 || raw >= 200) return -1;
    int num = (raw - 32) * 50;
    return (num >= 0) ? (num + 4) / 9 : (num - 4) / 9;
}

static void *zvp_temp_monitor_thread(void *arg)
{
    (void)arg;
    zvp_osal_valloc_fn va = (zvp_osal_valloc_fn)dlsym(RTLD_NEXT, "osal_valloc_msg_wait");
    zvp_osal_snd_fn sn = (zvp_osal_snd_fn)dlsym(RTLD_NEXT, "osal_snd_sync_msg");
    zvp_osal_free_fn fr = (zvp_osal_free_fn)dlsym(RTLD_NEXT, "osal_free_msg");
    if (!fr) {
        fr = (zvp_osal_free_fn)dlsym(RTLD_DEFAULT, "osal_free_msg");
    }
    zvp_logf("[temp] monitor start va=%p sn=%p fr=%p", (void *)va, (void *)sn, (void *)fr);
    if (!va || !sn || !fr) {
        /* 拿不到 free 就绝不轮询：宁可没有温度读数，也不能泄漏 UIPC 消息池 */
        zvp_logf("[temp] osal syms missing -> monitor disabled");
        return NULL;
    }

    int last_box = -9999, last_batt = -9999;
    for (;;) {
        zvp_runtime_t *rt = zvp_runtime_get();
        /* 浮窗未开启时拉长休眠至 3s，节省待机功耗与 UIPC 消息池 */
        if (!rt || !rt->temp_display_enabled) {
            sleep(3);
            continue;
        }

        unsigned char out[2];
        int box_c10 = -1, batt_c10 = -1;

        out[0] = out[1] = 0;
        if (temp_query_byte(va, sn, fr, 28u, out) == 0) {
            int raw = (int)(out[0] | ((int)out[1] << 8));
            if (raw >= 20 && raw <= 1015) {
                box_c10 = conv_box_c10(raw);
            }
        }
        out[0] = out[1] = 0;
        if (temp_query_byte(va, sn, fr, 1u, out) == 0) {
            int raw = (int)out[0];
            if (raw > 0 && raw < 200) {
                batt_c10 = conv_batt_c10(raw);
            }
        }

        if (rt) {
            /* UI 同步由 runtime_on_animate_at 在 UI 线程检测数值变化后触发 */
            rt->temp_box_c10 = box_c10;
            rt->temp_batt_c10 = batt_c10;
            rt->temp_valid = (box_c10 >= 0 || batt_c10 >= 0);
            int dbox = (box_c10 >= last_box) ? (box_c10 - last_box) : (last_box - box_c10);
            int dbatt = (batt_c10 >= last_batt) ? (batt_c10 - last_batt) : (last_batt - batt_c10);
            if ((dbox >= 5 || dbatt >= 5) &&
                (box_c10 >= 0 || batt_c10 >= 0)) {
                zvp_logf("[temp] box=%d.%dC batt=%d.%dC", box_c10 / 10, box_c10 % 10,
                         batt_c10 / 10, batt_c10 % 10);
                last_box = box_c10;
                last_batt = batt_c10;
            }
        }
        /* 5s 采样一次：机身/电池热容变化缓慢，大幅减少 IPC 唤醒并兼顾温控及时性 */
        sleep(5);
    }
    return NULL;
}

void zvp_temp_monitor_launch(void)
{
    static int started = 0;
    if (started) return;
    started = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, zvp_temp_monitor_thread, NULL) == 0) {
        pthread_detach(th);
    }
}
