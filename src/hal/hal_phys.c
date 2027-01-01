#define _GNU_SOURCE
#include "zvp_hal.h"

#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/* ============================================================================
 * 模块定位与页对齐内存热补丁（基于 mprotect + __builtin___clear_cache）
 * ========================================================================== */

struct dl_find_ctx {
    const char *target_name;
    uintptr_t   found_base;
};

static int dl_find_cb(struct dl_phdr_info *info, size_t size, void *data)
{
    (void)size;
    struct dl_find_ctx *ctx = (struct dl_find_ctx *)data;
    if (!info || !info->dlpi_name || !ctx || !ctx->target_name) {
        return 0;
    }
    if (strstr(info->dlpi_name, ctx->target_name) != NULL) {
        ctx->found_base = (uintptr_t)info->dlpi_addr;
        return 1;
    }
    return 0;
}

uintptr_t zvp_hal_find_module_base(const char *soname)
{
    if (!soname) {
        return 0;
    }
    struct dl_find_ctx ctx;
    ctx.target_name = soname;
    ctx.found_base = 0;
    dl_iterate_phdr(dl_find_cb, &ctx);
    return ctx.found_base;
}

int zvp_hal_read_mem(uintptr_t addr, void *out_buf, size_t len)
{
    if (!addr || !out_buf || len == 0) {
        return -1;
    }
    memcpy(out_buf, (const void *)addr, len);
    return 0;
}

int zvp_hal_write_mem(uintptr_t addr, const void *buf, size_t len)
{
    if (!addr || !buf || len == 0) {
        return -1;
    }
    const size_t page_sz = 4096u;
    uintptr_t start = addr & ~(page_sz - 1u);
    uintptr_t end = (addr + len + page_sz - 1u) & ~(page_sz - 1u);
    size_t span = (size_t)(end - start);

    if (mprotect((void *)start, span, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        if (mprotect((void *)start, span, PROT_READ | PROT_WRITE) != 0) {
            return -1;
        }
    }
    memcpy((void *)addr, buf, len);
    __builtin___clear_cache((char *)addr, (char *)(addr + len));
    /* 恢复 RX */
    (void)mprotect((void *)start, span, PROT_READ | PROT_EXEC);
    return 0;
}

/* ============================================================================
 * /dev/mem 物理内存读写与 OSAL/DMM 异步单元池分配
 * ========================================================================== */

#define ZVP_PHYS_CACHE_SLOTS 16u

typedef struct zvp_phys_page_slot {
    uint32_t page_pa;
    void    *va;
    bool     used;
} zvp_phys_page_slot_t;

static pthread_mutex_t s_phys_mu = PTHREAD_MUTEX_INITIALIZER;
static int s_phys_fd = -1;
static zvp_phys_page_slot_t s_phys_cache[ZVP_PHYS_CACHE_SLOTS];
static uint32_t s_phys_fifo = 0u;

static void *phys_map_page_locked(uint32_t page_pa)
{
    for (uint32_t i = 0u; i < ZVP_PHYS_CACHE_SLOTS; ++i) {
        if (s_phys_cache[i].used && s_phys_cache[i].page_pa == page_pa) {
            return s_phys_cache[i].va;
        }
    }
    if (s_phys_fd < 0) {
        s_phys_fd = open("/dev/mem", O_RDWR | O_SYNC);
        if (s_phys_fd < 0) {
            return NULL;
        }
    }
    void *va = mmap(NULL, 4096u, PROT_READ | PROT_WRITE, MAP_SHARED, s_phys_fd, (off_t)page_pa);
    if (va == MAP_FAILED) {
        return NULL;
    }
    uint32_t slot = s_phys_fifo % ZVP_PHYS_CACHE_SLOTS;
    s_phys_fifo++;
    if (s_phys_cache[slot].used && s_phys_cache[slot].va) {
        munmap(s_phys_cache[slot].va, 4096u);
    }
    s_phys_cache[slot].page_pa = page_pa;
    s_phys_cache[slot].va = va;
    s_phys_cache[slot].used = true;
    return va;
}

static int phys_rw(uint32_t pa, void *rw_buf, size_t len, bool is_write)
{
    if (len == 0u) {
        return 0;
    }
    if (!rw_buf) {
        return -1;
    }

    pthread_mutex_lock(&s_phys_mu);
    size_t done = 0u;
    uint8_t *p = (uint8_t *)rw_buf;
    int rc = 0;
    while (done < len) {
        uint32_t cur_pa = pa + (uint32_t)done;
        uint32_t page_pa = cur_pa & ~0xFFFu;
        uint32_t page_off = cur_pa & 0xFFFu;
        size_t chunk = 4096u - page_off;
        if (chunk > (len - done)) {
            chunk = len - done;
        }
        void *va = phys_map_page_locked(page_pa);
        if (!va) {
            rc = (s_phys_fd < 0) ? -2 : -3;
            break;
        }
        volatile uint8_t *vptr = (volatile uint8_t *)va + page_off;
        if (is_write) {
            __sync_synchronize();
            if (chunk == 4u && (cur_pa & 3u) == 0u) {
                uint32_t v32 = 0u;
                memcpy(&v32, p + done, 4u);
                *(volatile uint32_t *)(uintptr_t)vptr = v32;
            } else {
                memcpy((void *)(uintptr_t)vptr, p + done, chunk);
            }
            __sync_synchronize();
        } else {
            if (chunk == 4u && (cur_pa & 3u) == 0u) {
                uint32_t v32 = *(volatile uint32_t *)(uintptr_t)vptr;
                memcpy(p + done, &v32, 4u);
            } else {
                memcpy(p + done, (const void *)(uintptr_t)vptr, chunk);
            }
        }
        done += chunk;
    }
    pthread_mutex_unlock(&s_phys_mu);
    return rc;
}

int zvp_hal_phys_read(uint32_t pa, void *out_buf, size_t len)
{
    return phys_rw(pa, out_buf, len, false);
}

int zvp_hal_phys_write(uint32_t pa, const void *buf, size_t len)
{
    return phys_rw(pa, (void *)(uintptr_t)buf, len, true);
}

#if ZVP_FEAT_CRAW || ZVP_NEED_IMG_CODEC
#define ZVP_DMM_OSAL_QUEUE_ID   0x0061003Cu
#define ZVP_DMM_ALLOC_TMO_MS    500u

typedef int (*zvp_fn_dmm_close_free_t)(uint32_t unit_handle);
typedef int (*zvp_fn_osal_dyn_id_t)(uint32_t op, uint32_t arg1, uintptr_t arg2);
typedef int (*zvp_fn_osal_valloc_t)(uint32_t msg_id, void **pp_msg, uint32_t size, uint32_t wait);
typedef int (*zvp_fn_osal_snd_t)(uint32_t msg_id, void *msg);
typedef int (*zvp_fn_osal_rcv_tmo_t)(uint32_t que_id, void **pp_msg, uint32_t tmo_ms);
typedef int (*zvp_fn_osal_free_t)(uint32_t msg_id, void *msg);

static zvp_fn_dmm_close_free_t s_dmm_free = NULL;
static zvp_fn_osal_dyn_id_t    s_osal_dyn_id = NULL;
static zvp_fn_osal_valloc_t    s_osal_valloc = NULL;
static zvp_fn_osal_snd_t       s_osal_snd = NULL;
static zvp_fn_osal_rcv_tmo_t   s_osal_rcv_tmo = NULL;
static zvp_fn_osal_free_t      s_osal_free = NULL;

static void resolve_dmm_syms(void)
{
    if (!s_dmm_free)     s_dmm_free     = (zvp_fn_dmm_close_free_t)zvp_hal_find_sym("_ZN9DmmAccess15DmmCloseAndFreeEj", NULL);
    /* 必须优先使用 RTLD_NEXT 跳过本插件内 zvp_capture_probe 的同名拦截符号 */
    if (!s_osal_dyn_id)  s_osal_dyn_id  = (zvp_fn_osal_dyn_id_t)zvp_hal_find_next_sym("osal_dynamic_id");
    if (!s_osal_valloc)  s_osal_valloc  = (zvp_fn_osal_valloc_t)zvp_hal_find_next_sym("osal_valloc_msg_wait");
    if (!s_osal_snd)     s_osal_snd     = (zvp_fn_osal_snd_t)zvp_hal_find_next_sym("osal_snd_msg");
    if (!s_osal_rcv_tmo) s_osal_rcv_tmo = (zvp_fn_osal_rcv_tmo_t)zvp_hal_find_next_sym("osal_rcv_msg_tmo");
    if (!s_osal_free)    s_osal_free    = (zvp_fn_osal_free_t)zvp_hal_find_next_sym("osal_free_msg");
}

int zvp_hal_dmm_alloc(uint32_t unit_type, uint16_t *out_uhdl, uint32_t *out_pa, uint32_t *out_sz)
{
    resolve_dmm_syms();
    if (!s_dmm_free || !s_osal_dyn_id || !s_osal_valloc ||
        !s_osal_snd || !s_osal_rcv_tmo || !s_osal_free) {
        zvp_logf("[craw] ipc_dmm sym missing free=%p dyn=%p val=%p snd=%p rcv=%p fmsg=%p",
                 (void *)s_dmm_free, (void *)s_osal_dyn_id, (void *)s_osal_valloc,
                 (void *)s_osal_snd, (void *)s_osal_rcv_tmo, (void *)s_osal_free);
        return -1;
    }

    uint32_t res_que = 0u;
    int qrc = s_osal_dyn_id(0x2Au, 0xC7u, (uintptr_t)&res_que);
    if (qrc != 0 || res_que == 0u) {
        zvp_logf("[craw] ipc_dmm dyn_id failed qrc=%d", qrc);
        return -2;
    }

    void *msg = NULL;
    int vrc = s_osal_valloc(ZVP_DMM_OSAL_QUEUE_ID, &msg, 24u, 1u);
    if (vrc != 0 || !msg) {
        zvp_logf("[craw] ipc_dmm valloc failed vrc=%d", vrc);
        (void)s_osal_dyn_id(0x4Au, 0u, (uintptr_t)res_que);
        return -3;
    }

    /* 对齐 libmprctrl.so (0x205fc & 0x1fdd2)：timeout=0 非阻塞 + open=1 + reply queue 在 msg-4 */
    memset(msg, 0, 24u);
    uint8_t *m = (uint8_t *)msg;
    *(uint16_t *)(m + 0)  = 1u;         /* AllocUnitNew */
    *(uint32_t *)(m + 4)  = unit_type;
    *(uint32_t *)(m + 12) = 0u;         /* timeout=0 */
    *(uint32_t *)(m - 4)  = res_que;    /* OSAL 消息头回包队列 ID */
    *(uint16_t *)(m + 20) = 0u;
    *(uint16_t *)(m + 22) = 1u;         /* open_flag=1 */

    int src = s_osal_snd(ZVP_DMM_OSAL_QUEUE_ID, msg);
    if (src != 0) {
        zvp_logf("[craw] ipc_dmm snd failed ut=0x%x src=%d", (unsigned)unit_type, src);
        (void)s_osal_dyn_id(0x4Au, 0u, (uintptr_t)res_que);
        return -4;
    }

    void *reply = NULL;
    int rrc = s_osal_rcv_tmo(res_que, &reply, ZVP_DMM_ALLOC_TMO_MS);
    if (rrc != 0 || !reply) {
        zvp_logf("[craw] ipc_dmm rcv timeout/err ut=0x%x rrc=%d", (unsigned)unit_type, rrc);
        (void)s_osal_dyn_id(0x4Au, 0u, (uintptr_t)res_que);
        return -5;
    }

    const uint8_t *rp = (const uint8_t *)reply;
    uint16_t r_id  = *(const uint16_t *)(rp + 0);
    int16_t  r_ret = *(const int16_t  *)(rp + 2);
    uint16_t uh    = *(const uint16_t *)(rp + 4);
    uint16_t ec    = *(const uint16_t *)(rp + 8);
    uint32_t pa    = (ec > 0u) ? *(const uint32_t *)(rp + 16) : 0u;
    uint32_t sz    = (ec > 0u) ? *(const uint32_t *)(rp + 20) : 0u;

    (void)s_osal_free(ZVP_DMM_OSAL_QUEUE_ID, reply);
    (void)s_osal_dyn_id(0x4Au, 0u, (uintptr_t)res_que);

    zvp_logf("[craw] ipc_dmm ut=0x%x msg=0x%x ret=%d uh=0x%x ec=%u pa=0x%08x sz=0x%x",
             (unsigned)unit_type, (unsigned)r_id, (int)r_ret,
             (unsigned)uh, (unsigned)ec, (unsigned)pa, (unsigned)sz);

    if (r_id < 0x8001u || r_id > 0x8005u || r_ret != 0 || ec == 0u || pa == 0u || sz == 0u) {
        if (uh != 0u) {
            (void)s_dmm_free((uint32_t)uh);
        }
        return (r_ret != 0) ? ((int)r_ret - 10) : -6;
    }

    if (out_uhdl) *out_uhdl = uh;
    if (out_pa)   *out_pa = pa;
    if (out_sz)   *out_sz = sz;
    return 0;
}

int zvp_hal_dmm_free(uint16_t uhdl)
{
    resolve_dmm_syms();
    if (!s_dmm_free) {
        return -1;
    }
    return s_dmm_free((uint32_t)uhdl);
}
#endif /* ZVP_FEAT_CRAW || ZVP_NEED_IMG_CODEC */

void zvp_hal_sleep_ms(uint32_t ms)
{
    usleep((useconds_t)ms * 1000u);
}
