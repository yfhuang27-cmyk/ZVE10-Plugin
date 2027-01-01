#include "zvp_hal.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

#if !defined(ZVP_HOST_TEST)
#include <dlfcn.h>
#if defined(__arm__)
__asm__(".symver dlopen, dlopen@GLIBC_2.4");
__asm__(".symver dlsym, dlsym@GLIBC_2.4");
#endif
#endif

typedef int   (*zvp_fn_backup_read_t)(uint32_t bkid, void *buf);
typedef int   (*zvp_fn_backup_write_t)(uint32_t subsys, uint32_t bkid, const void *buf);
typedef int   (*zvp_fn_backup_sync_all_t)(void);
typedef int   (*zvp_fn_get_model_info_t)(int model_id, int info_id, void *out_list, const void *in_list);
typedef int   (*zvp_fn_widget_get_model_info_t)(void *widget, int model_id, int info_id,
                                                void *out_list, const void *in_list);
typedef int   (*zvp_fn_req_model_exec_t)(int model_id, unsigned long exec_id, void *list);
typedef void  (*zvp_fn_viewmgr_exec_t)(int model_id, unsigned long exec_id, void *list);
typedef void *(*zvp_fn_param_list_ctor_t)(void *self, uint32_t reserve);
typedef void *(*zvp_fn_param_list_dtor_t)(void *self);
typedef void  (*zvp_fn_param_list_add_t)(void *self, unsigned long key, void *param);
typedef void *(*zvp_fn_param_list_get_t)(const void *self, unsigned long key, unsigned long type);
typedef void *(*zvp_fn_op_new_t)(size_t sz);
typedef void  (*zvp_fn_cache_update_i_t)(int item_id, int val);
typedef int   (*zvp_fn_mwrap_bk_read_t)(int bkid, void *buf);
typedef int   (*zvp_fn_mwrap_bk_write_t)(int bkid, const void *buf);
typedef int   (*zvp_fn_bkup_read_t)(int bkid, void *buf);
typedef int   (*zvp_fn_bkup_write_t)(int bkid, const void *buf);
typedef void *(*zvp_fn_wrap_util_ctor_t)(void *self);
typedef void *(*zvp_fn_wrap_util_dtor_t)(void *self);
typedef int   (*zvp_fn_wrap_util_is_rec_t)(void *self, void *view_product);
typedef int   (*zvp_fn_is_pb_open_t)(void);
typedef void *(*zvp_fn_tree_get_inst_t)(void);
typedef int   (*zvp_fn_tree_is_mr_t)(void *self);
typedef int   (*zvp_fn_tree_still_rec_t)(void *self);

#if !defined(ZVP_HOST_TEST)
static struct {
    bool                            probed;
    bool                            ready;
    bool                            extra_probed;
    bool                            bk_probed;
    bool                            bk_ready;
    zvp_fn_backup_read_t            backup_read;
    zvp_fn_backup_write_t           backup_write;
    zvp_fn_backup_sync_all_t        backup_sync_all;
    zvp_fn_get_model_info_t         get_model_info;
    zvp_fn_widget_get_model_info_t  widget_get_info;
    zvp_fn_req_model_exec_t         req_model_exec;
    zvp_fn_viewmgr_exec_t           viewmgr_req_exec;
    zvp_fn_param_list_ctor_t        plist_ctor;
    zvp_fn_param_list_dtor_t        plist_dtor;
    zvp_fn_param_list_add_t         plist_add;
    zvp_fn_param_list_get_t         plist_get;
    zvp_fn_op_new_t                 op_new;
    zvp_fn_cache_update_i_t         cache_update_i;
    zvp_fn_mwrap_bk_read_t          mwrap_bk_read;
    zvp_fn_mwrap_bk_write_t         mwrap_bk_write;
    zvp_fn_bkup_read_t              bkup_read;
    zvp_fn_bkup_write_t             bkup_write;
    zvp_fn_wrap_util_ctor_t         wrap_ctor;
    zvp_fn_wrap_util_dtor_t         wrap_dtor;
    zvp_fn_wrap_util_is_rec_t       is_rec;
    zvp_fn_is_pb_open_t             is_pb_open;
    zvp_fn_tree_get_inst_t          tree_inst;
    zvp_fn_tree_is_mr_t             tree_is_mr;
    zvp_fn_tree_still_rec_t         tree_still_rec;
} s_sony_syms;

static void sony_ensure_extra_syms(void)
{
    if (s_sony_syms.extra_probed) {
        return;
    }
    s_sony_syms.extra_probed = true;
    s_sony_syms.widget_get_info = (zvp_fn_widget_get_model_info_t)zvp_hal_find_sym(
        "_ZN20LayoutableWidgetBase12getModelInfoEiiP9ParamListPKS0_", "/usr/lib/libObj.so");
    s_sony_syms.viewmgr_req_exec = (zvp_fn_viewmgr_exec_t)zvp_hal_find_sym(
        "_ZN13viewManagerIf19requestModelExecuteEimP9ParamList", "/usr/lib/libObj.so");
    s_sony_syms.is_pb_open = (zvp_fn_is_pb_open_t)zvp_hal_find_sym(
        "_ZN18WrapperSettingUtil14isPlaybackOpenEv", "/usr/lib/viewUnified2.so");
    s_sony_syms.tree_inst = (zvp_fn_tree_get_inst_t)zvp_hal_find_sym(
        "_ZN17CmnModelAndTreeId11getInstanceEv", "/usr/lib/viewUnified2.so");
    s_sony_syms.tree_is_mr = (zvp_fn_tree_is_mr_t)zvp_hal_find_sym(
        "_ZN17CmnModelAndTreeId8isModeMREv", "/usr/lib/viewUnified2.so");
    s_sony_syms.tree_still_rec = (zvp_fn_tree_still_rec_t)zvp_hal_find_sym(
        "_ZN17CmnModelAndTreeId25getCurrentStillRecModelIdEv", "/usr/lib/viewUnified2.so");
    zvp_logf("[fb] syms: view_exec=%p mgr_exec=%p plist_add=%p pb=%p",
             (void *)s_sony_syms.req_model_exec,
             (void *)s_sony_syms.viewmgr_req_exec,
             (void *)s_sony_syms.plist_add,
             (void *)s_sony_syms.is_pb_open);
}

static bool sony_ensure_bk_syms(void)
{
    if (s_sony_syms.bk_ready) {
        return true;
    }
    (void)zvp_hal_sony_ensure_syms();
    sony_ensure_extra_syms();
    if (!s_sony_syms.mwrap_bk_read) {
        s_sony_syms.mwrap_bk_read = (zvp_fn_mwrap_bk_read_t)zvp_hal_find_sym(
            "_ZN21CmnViewModelIfWrapper10backupReadEiPv", "/usr/lib/viewUnified2.so");
    }
    if (!s_sony_syms.mwrap_bk_write) {
        s_sony_syms.mwrap_bk_write = (zvp_fn_mwrap_bk_write_t)zvp_hal_find_sym(
            "_ZN21CmnViewModelIfWrapper11backupWriteEiPKv", "/usr/lib/viewUnified2.so");
    }
    if (!s_sony_syms.bkup_read) {
        s_sony_syms.bkup_read = (zvp_fn_bkup_read_t)zvp_hal_find_sym(
            "_ZN13BackupManager9Bkup_ReadEiPv", "/usr/lib/libObj.so");
    }
    if (!s_sony_syms.bkup_write) {
        s_sony_syms.bkup_write = (zvp_fn_bkup_write_t)zvp_hal_find_sym(
            "_ZN13BackupManager10Bkup_WriteEiPKv", "/usr/lib/libObj.so");
    }
    if (!s_sony_syms.wrap_ctor) {
        s_sony_syms.wrap_ctor = (zvp_fn_wrap_util_ctor_t)zvp_hal_find_sym(
            "_ZN18WrapperSettingUtilC1Ev", "/usr/lib/viewUnified2.so");
    }
    if (!s_sony_syms.wrap_dtor) {
        s_sony_syms.wrap_dtor = (zvp_fn_wrap_util_dtor_t)zvp_hal_find_sym(
            "_ZN18WrapperSettingUtilD1Ev", "/usr/lib/viewUnified2.so");
    }
    if (!s_sony_syms.is_rec) {
        s_sony_syms.is_rec = (zvp_fn_wrap_util_is_rec_t)zvp_hal_find_sym(
            "_ZN18WrapperSettingUtil16isMovieRecordingEP15ViewBaseProduct", "/usr/lib/viewUnified2.so");
    }
    s_sony_syms.bk_ready = (s_sony_syms.mwrap_bk_read != NULL &&
                            s_sony_syms.mwrap_bk_write != NULL &&
                            s_sony_syms.bkup_read != NULL &&
                            s_sony_syms.bkup_write != NULL);
    if (!s_sony_syms.bk_ready && !s_sony_syms.bk_probed) {
        s_sony_syms.bk_probed = true;
        zvp_logf("[movie_sync] syms partial: mr=%d mw=%d br=%d bw=%d cu=%d",
                 s_sony_syms.mwrap_bk_read != NULL,
                 s_sony_syms.mwrap_bk_write != NULL,
                 s_sony_syms.bkup_read != NULL,
                 s_sony_syms.bkup_write != NULL,
                 s_sony_syms.cache_update_i != NULL);
    }
    return s_sony_syms.bk_ready;
}

static bool sony_read_plist_int(const uint32_t *list_buf, unsigned long key, int *out_val)
{
    void *p = s_sony_syms.plist_get(list_buf, key, ZVP_SONY_PARAM_TYPE_INT);
    if (!p || (uintptr_t)p < 0x10000u) {
        return false;
    }
    int val = 0;
    memcpy(&val, (const uint8_t *)p + 16, sizeof(val));
    *out_val = val;
    return true;
}

static void *sony_clone_sample_param_int(int model_id, int info_id, int fallback_info_id,
                                         unsigned long key, int val)
{
    int info_candidates[2] = { info_id, fallback_info_id };
    uint32_t sample_list[8];
    void *cloned = NULL;
    for (size_t i = 0u; i < 2u && !cloned; ++i) {
        if (info_candidates[i] < 0) {
            continue;
        }
        memset(sample_list, 0, sizeof(sample_list));
        s_sony_syms.plist_ctor(sample_list, 0u);
        if (s_sony_syms.get_model_info(model_id, info_candidates[i], sample_list, NULL) != 0) {
            void *sample = s_sony_syms.plist_get(sample_list, key, ZVP_SONY_PARAM_TYPE_INT);
            if (sample && *(void **)sample) {
                typedef void *(*fn_clone_t)(const void *);
                void **vptr = *(void ***)sample;
                if (vptr && vptr[0]) {
                    cloned = ((fn_clone_t)vptr[0])(sample);
                }
            }
        }
        s_sony_syms.plist_dtor(sample_list);
    }
    if (cloned) {
        *(int32_t *)((uint8_t *)cloned + 16) = (int32_t)val;
    }
    return cloned;
}
#endif

void *zvp_hal_find_sym(const char *sym_name, const char *fallback_so)
{
#if defined(ZVP_HOST_TEST)
    (void)sym_name;
    (void)fallback_so;
    return NULL;
#else
    if (!sym_name) {
        return NULL;
    }
    void *p = dlsym(RTLD_DEFAULT, sym_name);
    if (p) {
        return p;
    }
    if (fallback_so) {
        void *h = dlopen(fallback_so, RTLD_NOLOAD | RTLD_LAZY);
        if (h) {
            p = dlsym(h, sym_name);
        }
    }
    return p;
#endif
}

void *zvp_hal_find_next_sym(const char *sym_name)
{
#if defined(ZVP_HOST_TEST)
    (void)sym_name;
    return NULL;
#else
    if (!sym_name) {
        return NULL;
    }
    void *sym = dlsym(RTLD_NEXT, sym_name);
    if (!sym) {
        sym = dlsym(RTLD_DEFAULT, sym_name);
    }
    return sym;
#endif
}

int zvp_hal_backup_read(uint32_t bkid, void *buf)
{
#if defined(ZVP_HOST_TEST)
    (void)bkid;
    (void)buf;
    return -ENOSYS;
#else
    if (!s_sony_syms.backup_read) {
        s_sony_syms.backup_read = (zvp_fn_backup_read_t)dlsym(RTLD_DEFAULT, "Backup_read");
    }
    if (!s_sony_syms.backup_read) {
        return -1;
    }
    return s_sony_syms.backup_read(bkid, buf);
#endif
}

int zvp_hal_backup_write(uint32_t subsys, uint32_t bkid, const void *buf)
{
#if defined(ZVP_HOST_TEST)
    (void)subsys;
    (void)bkid;
    (void)buf;
    return -ENOSYS;
#else
    if (!s_sony_syms.backup_write) {
        s_sony_syms.backup_write = (zvp_fn_backup_write_t)dlsym(RTLD_DEFAULT, "Backup_write");
    }
    if (!s_sony_syms.backup_write) {
        return -1;
    }
    return s_sony_syms.backup_write(subsys, bkid, buf);
#endif
}

int zvp_hal_backup_sync_all(void)
{
#if defined(ZVP_HOST_TEST)
    return -ENOSYS;
#else
    if (!zvp_hal_sony_ensure_syms() || !s_sony_syms.backup_sync_all) {
        return -ENOSYS;
    }
    return s_sony_syms.backup_sync_all();
#endif
}

bool zvp_hal_sony_ensure_syms(void)
{
#if defined(ZVP_HOST_TEST)
    return false;
#else
    if (s_sony_syms.ready) {
        return true;
    }
    if (!s_sony_syms.get_model_info) {
        s_sony_syms.get_model_info = (zvp_fn_get_model_info_t)zvp_hal_find_sym(
            "_ZN21CmnViewModelIfWrapper12getModelInfoEiiP9ParamListPKS0_", "/usr/lib/viewUnified2.so");
    }
    if (!s_sony_syms.req_model_exec) {
        s_sony_syms.req_model_exec = (zvp_fn_req_model_exec_t)zvp_hal_find_sym(
            "_ZN21CmnViewModelIfWrapper19requestModelExecuteEimP9ParamList", "/usr/lib/viewUnified2.so");
    }
    if (!s_sony_syms.plist_ctor) {
        s_sony_syms.plist_ctor = (zvp_fn_param_list_ctor_t)zvp_hal_find_sym(
            "_ZN9ParamListC1Ej", "/usr/lib/libObj.so");
    }
    if (!s_sony_syms.plist_dtor) {
        s_sony_syms.plist_dtor = (zvp_fn_param_list_dtor_t)zvp_hal_find_sym(
            "_ZN9ParamListD1Ev", "/usr/lib/libObj.so");
    }
    if (!s_sony_syms.plist_add) {
        s_sony_syms.plist_add = (zvp_fn_param_list_add_t)zvp_hal_find_sym(
            "_ZN9ParamList3addEmP9ParamBase", "/usr/lib/libObj.so");
    }
    if (!s_sony_syms.plist_get) {
        s_sony_syms.plist_get = (zvp_fn_param_list_get_t)zvp_hal_find_sym(
            "_ZNK9ParamList3getEmm", "/usr/lib/libObj.so");
    }
    if (!s_sony_syms.op_new) {
        s_sony_syms.op_new = (zvp_fn_op_new_t)dlsym(RTLD_DEFAULT, "_Znwj");
    }
    if (!s_sony_syms.cache_update_i) {
        s_sony_syms.cache_update_i = (zvp_fn_cache_update_i_t)zvp_hal_find_sym(
            "_ZN22CmnViewCacheMgrSetSave28updateStructValAtValueChangeENS_7ITEM_IDEi", "/usr/lib/viewUnified2.so");
    }
    if (!s_sony_syms.backup_sync_all) {
        s_sony_syms.backup_sync_all = (zvp_fn_backup_sync_all_t)zvp_hal_find_sym(
            "Backup_sync_all", "/usr/lib/libbackup.so");
    }
    s_sony_syms.ready = (s_sony_syms.get_model_info != NULL &&
                         s_sony_syms.req_model_exec != NULL &&
                         s_sony_syms.plist_ctor != NULL &&
                         s_sony_syms.plist_dtor != NULL &&
                         s_sony_syms.plist_add != NULL &&
                         s_sony_syms.plist_get != NULL &&
                         s_sony_syms.op_new != NULL);
    if (!s_sony_syms.ready && !s_sony_syms.probed) {
        s_sony_syms.probed = true;
        zvp_logf("[cal_br] bright syms partial: gi=%d re=%d pc=%d pd=%d pa=%d pg=%d new=%d",
                 s_sony_syms.get_model_info != NULL,
                 s_sony_syms.req_model_exec != NULL,
                 s_sony_syms.plist_ctor != NULL,
                 s_sony_syms.plist_dtor != NULL,
                 s_sony_syms.plist_add != NULL,
                 s_sony_syms.plist_get != NULL,
                 s_sony_syms.op_new != NULL);
    }
    sony_ensure_extra_syms();
    return s_sony_syms.ready;
#endif
}

bool zvp_hal_has_widget_get_info(void)
{
#if defined(ZVP_HOST_TEST)
    return false;
#else
    (void)zvp_hal_sony_ensure_syms();
    return s_sony_syms.widget_get_info != NULL;
#endif
}

bool zvp_hal_has_model_get_info(void)
{
#if defined(ZVP_HOST_TEST)
    return false;
#else
    (void)zvp_hal_sony_ensure_syms();
    return s_sony_syms.get_model_info != NULL;
#endif
}

void zvp_hal_cache_update_i(int item_id, int val)
{
#if defined(ZVP_HOST_TEST)
    (void)item_id;
    (void)val;
#else
    if (!zvp_hal_sony_ensure_syms() || !s_sony_syms.cache_update_i) {
        return;
    }
    s_sony_syms.cache_update_i(item_id, val);
#endif
}

bool zvp_hal_model_query_int(int model_id, int info_id, unsigned long key, int *out_val)
{
#if defined(ZVP_HOST_TEST)
    (void)model_id;
    (void)info_id;
    (void)key;
    (void)out_val;
    return false;
#else
    if (!zvp_hal_sony_ensure_syms() || !out_val) {
        return false;
    }
    uint32_t list_buf[8];
    memset(list_buf, 0, sizeof(list_buf));
    s_sony_syms.plist_ctor(list_buf, 0u);
    int rc = s_sony_syms.get_model_info(model_id, info_id, list_buf, NULL);
    bool ok = (rc != 0) && sony_read_plist_int(list_buf, key, out_val);
    s_sony_syms.plist_dtor(list_buf);
    if (!ok && model_id == ZVP_SONY_MODEL_DISPLAY) {
        static uint32_t s_qerr_cnt = 0u;
        if (s_qerr_cnt < 6u) {
            s_qerr_cnt++;
            zvp_logf("[cal_br] query info=%d key=0x%lx rc=%d p=%p",
                     info_id, key, rc, (void *)NULL);
        }
    }
    return ok;
#endif
}

bool zvp_hal_model_query_int_via(bool prefer_widget, int model_id, int info_id,
                                 unsigned long key_num, unsigned long key_den,
                                 int *out_rc, uint32_t *out_numer, uint32_t *out_denom)
{
#if defined(ZVP_HOST_TEST)
    (void)prefer_widget;
    (void)model_id;
    (void)info_id;
    (void)key_num;
    (void)key_den;
    if (out_rc) *out_rc = 0;
    if (out_numer) *out_numer = 0u;
    if (out_denom) *out_denom = 0u;
    return false;
#else
    if (!zvp_hal_sony_ensure_syms()) {
        if (out_rc) *out_rc = 0;
        if (out_numer) *out_numer = 0u;
        if (out_denom) *out_denom = 0u;
        return false;
    }
    uint32_t list_buf[8];
    memset(list_buf, 0, sizeof(list_buf));
    s_sony_syms.plist_ctor(list_buf, 0u);

    int rc = 0;
    if (prefer_widget && s_sony_syms.widget_get_info) {
        rc = s_sony_syms.widget_get_info(NULL, model_id, info_id, list_buf, NULL);
    } else if (!prefer_widget && s_sony_syms.get_model_info) {
        rc = s_sony_syms.get_model_info(model_id, info_id, list_buf, NULL);
    }
    if (out_rc) {
        *out_rc = rc;
    }

    uint32_t numer = 0u;
    uint32_t denom = 0u;
    bool hit = false;
    if (rc != 0) {
        int raw_num = 0;
        int raw_den = 0;
        bool has_num = sony_read_plist_int(list_buf, key_num, &raw_num);
        bool has_den = (key_den != 0u) && sony_read_plist_int(list_buf, key_den, &raw_den);
        /* 分母缺失或 <=0 时默认 10 */
        denom = (has_den && raw_den > 0) ? (uint32_t)raw_den : 10u;
        if (has_num && raw_num > 0) {
            numer = (uint32_t)raw_num;
            hit = true;
        }
    }
    if (out_numer) *out_numer = numer;
    if (out_denom) *out_denom = denom;
    s_sony_syms.plist_dtor(list_buf);
    return hit;
#endif
}

bool zvp_hal_model_query_focal_obj(bool prefer_widget, int model_id, int info_id, unsigned long key,
                                   int *out_rc, void **out_p, void **out_obj,
                                   uint8_t *out_valid, uint32_t *out_numer, uint32_t *out_denom)
{
#if defined(ZVP_HOST_TEST)
    (void)prefer_widget;
    (void)model_id;
    (void)info_id;
    (void)key;
    if (out_rc) *out_rc = 0;
    if (out_p) *out_p = NULL;
    if (out_obj) *out_obj = NULL;
    if (out_valid) *out_valid = 0u;
    if (out_numer) *out_numer = 0u;
    if (out_denom) *out_denom = 0u;
    return false;
#else
    if (!zvp_hal_sony_ensure_syms()) {
        if (out_rc) *out_rc = 0;
        if (out_p) *out_p = NULL;
        if (out_obj) *out_obj = NULL;
        if (out_valid) *out_valid = 0u;
        if (out_numer) *out_numer = 0u;
        if (out_denom) *out_denom = 0u;
        return false;
    }
    uint32_t list_buf[8];
    memset(list_buf, 0, sizeof(list_buf));
    s_sony_syms.plist_ctor(list_buf, 0u);

    int rc = 0;
    if (prefer_widget && s_sony_syms.widget_get_info) {
        rc = s_sony_syms.widget_get_info(NULL, model_id, info_id, list_buf, NULL);
    } else if (!prefer_widget && s_sony_syms.get_model_info) {
        rc = s_sony_syms.get_model_info(model_id, info_id, list_buf, NULL);
    }
    if (out_rc) {
        *out_rc = rc;
    }

    void *p = NULL;
    void *obj = NULL;
    uint8_t valid = 0u;
    uint32_t numer = 0u;
    uint32_t denom = 0u;
    if (rc != 0) {
        p = s_sony_syms.plist_get(list_buf, key, ZVP_SONY_PARAM_TYPE_FOCAL_OBJ);
        if (p && (uintptr_t)p >= 0x10000u) {
            memcpy(&obj, (const uint8_t *)p + 16, sizeof(obj));
            if (obj && (uintptr_t)obj >= 0x10000u) {
                valid = *((const uint8_t *)obj + 0x34);
                memcpy(&numer, (const uint8_t *)obj + 0x38, sizeof(numer));
                memcpy(&denom, (const uint8_t *)obj + 0x3C, sizeof(denom));
            }
        }
    }
    if (out_p) *out_p = p;
    if (out_obj) *out_obj = obj;
    if (out_valid) *out_valid = valid;
    if (out_numer) *out_numer = numer;
    if (out_denom) *out_denom = denom;
    s_sony_syms.plist_dtor(list_buf);
    return (obj != NULL);
#endif
}

int zvp_hal_model_exec_display_int(unsigned long exec_id, int sample_info_id,
                                   int fallback_sample_info_id,
                                   unsigned long key, int val)
{
#if defined(ZVP_HOST_TEST)
    (void)exec_id;
    (void)sample_info_id;
    (void)fallback_sample_info_id;
    (void)key;
    (void)val;
    return -ENOSYS;
#else
    if (!zvp_hal_sony_ensure_syms()) {
        return -ENOSYS;
    }
    void *cloned = sony_clone_sample_param_int(ZVP_SONY_MODEL_DISPLAY, sample_info_id,
                                               fallback_sample_info_id, key, val);
    if (!cloned) {
        return -EIO;
    }
    void *exec_list = s_sony_syms.op_new(20u);
    if (!exec_list) {
        zvp_bridge_destroy_param(cloned);
        return -ENOMEM;
    }
    s_sony_syms.plist_ctor(exec_list, 0u);
    s_sony_syms.plist_add(exec_list, key, cloned);
    /* requestModelExecute 接管 heap ParamList 生命周期，此处不得再行释放 */
    int rc = s_sony_syms.req_model_exec(ZVP_SONY_MODEL_DISPLAY, exec_id, exec_list);
    return (rc != 0) ? 0 : -EIO;
#endif
}

int zvp_hal_model_exec_ints(bool use_view_mgr,
                            int model_id,
                            unsigned long exec_id,
                            size_t n_pairs,
                            const unsigned long *keys,
                            const int *vals,
                            int *out_native_rc)
{
#if defined(ZVP_HOST_TEST)
    (void)use_view_mgr;
    (void)model_id;
    (void)exec_id;
    (void)n_pairs;
    (void)keys;
    (void)vals;
    if (out_native_rc) *out_native_rc = 0;
    return -ENOSYS;
#else
    if (!zvp_hal_sony_ensure_syms() || n_pairs > 16u ||
        (use_view_mgr ? (s_sony_syms.viewmgr_req_exec == NULL)
                      : (s_sony_syms.req_model_exec == NULL))) {
        return -ENOSYS;
    }

    void *params[16];
    memset(params, 0, sizeof(params));
    for (size_t i = 0u; i < n_pairs; ++i) {
        params[i] = zvp_bridge_clone_param_int(vals[i]);
        if (!params[i]) {
            for (size_t j = 0u; j < i; ++j) {
                zvp_bridge_destroy_param(params[j]);
            }
            return -EIO;
        }
    }

    void *exec_list = s_sony_syms.op_new(20u);
    if (!exec_list) {
        for (size_t i = 0u; i < n_pairs; ++i) {
            zvp_bridge_destroy_param(params[i]);
        }
        return -ENOMEM;
    }
    s_sony_syms.plist_ctor(exec_list, 0u);
    for (size_t i = 0u; i < n_pairs; ++i) {
        s_sony_syms.plist_add(exec_list, keys[i], params[i]);
    }
    /* requestModelExecute 接管 heap ParamList 生命周期，此处不再手动释放。
     * 反汇编实锤 viewManagerIf::requestModelExecute 返回 void，严禁按 r0!=0 判失败。 */
    if (use_view_mgr) {
        s_sony_syms.viewmgr_req_exec(model_id, exec_id, exec_list);
        if (out_native_rc) {
            *out_native_rc = 0;
        }
        return 0;
    }
    int rc = s_sony_syms.req_model_exec(model_id, exec_id, exec_list);
    if (out_native_rc) {
        *out_native_rc = rc;
    }
    return 0;
#endif
}

int zvp_hal_still_rec_model_id(void)
{
#if defined(ZVP_HOST_TEST)
    return 0x0F;
#else
    (void)zvp_hal_sony_ensure_syms();
    if (s_sony_syms.tree_inst && s_sony_syms.tree_still_rec) {
        void *ti = s_sony_syms.tree_inst();
        if (ti && (uintptr_t)ti >= 0x10000u) {
            int mid = s_sony_syms.tree_still_rec(ti);
            if (mid > 0) {
                return mid;
            }
        }
    }
    return 0x0F;
#endif
}

bool zvp_hal_is_playback_open(void)
{
#if defined(ZVP_HOST_TEST)
    return false;
#else
    (void)zvp_hal_sony_ensure_syms();
    return (s_sony_syms.is_pb_open != NULL) ? (s_sony_syms.is_pb_open() != 0) : false;
#endif
}

bool zvp_hal_is_movie_recording(void)
{
#if defined(ZVP_HOST_TEST)
    return false;
#else
    if (!sony_ensure_bk_syms() ||
        !s_sony_syms.wrap_ctor || !s_sony_syms.wrap_dtor || !s_sony_syms.is_rec) {
        return false;
    }
    uint8_t util_buf[32];
    memset(util_buf, 0, sizeof(util_buf));
    s_sony_syms.wrap_ctor(util_buf);
    int rec = s_sony_syms.is_rec(util_buf, NULL);
    s_sony_syms.wrap_dtor(util_buf);
    return rec != 0;
#endif
}

bool zvp_hal_is_mr_mode(void)
{
#if defined(ZVP_HOST_TEST)
    return false;
#else
    (void)sony_ensure_bk_syms();
    if (!s_sony_syms.tree_inst || !s_sony_syms.tree_is_mr) {
        return false;
    }
    void *inst = s_sony_syms.tree_inst();
    return inst ? (s_sony_syms.tree_is_mr(inst) != 0) : false;
#endif
}

int zvp_hal_mwrap_bk_read(int bkid, void *buf)
{
#if defined(ZVP_HOST_TEST)
    (void)bkid;
    (void)buf;
    return -ENOSYS;
#else
    if (!sony_ensure_bk_syms() || !s_sony_syms.mwrap_bk_read) {
        return -ENOSYS;
    }
    return s_sony_syms.mwrap_bk_read(bkid, buf);
#endif
}

int zvp_hal_mwrap_bk_write(int bkid, const void *buf)
{
#if defined(ZVP_HOST_TEST)
    (void)bkid;
    (void)buf;
    return -ENOSYS;
#else
    if (!sony_ensure_bk_syms() || !s_sony_syms.mwrap_bk_write) {
        return -ENOSYS;
    }
    return s_sony_syms.mwrap_bk_write(bkid, buf);
#endif
}

int zvp_hal_bkup_read(int bkid, void *buf)
{
#if defined(ZVP_HOST_TEST)
    (void)bkid;
    (void)buf;
    return -ENOSYS;
#else
    if (!sony_ensure_bk_syms() || !s_sony_syms.bkup_read) {
        return -ENOSYS;
    }
    return s_sony_syms.bkup_read(bkid, buf);
#endif
}

int zvp_hal_bkup_write(int bkid, const void *buf)
{
#if defined(ZVP_HOST_TEST)
    (void)bkid;
    (void)buf;
    return -ENOSYS;
#else
    if (!sony_ensure_bk_syms() || !s_sony_syms.bkup_write) {
        return -ENOSYS;
    }
    return s_sony_syms.bkup_write(bkid, buf);
#endif
}

void *zvp_bridge_clone_param_int(int val)
{
#if defined(ZVP_HOST_TEST)
    (void)val;
    return NULL;
#else
    if (!zvp_hal_sony_ensure_syms()) {
        return NULL;
    }
    typedef void *(*fn_clone_t)(const void *);
    static const struct {
        int           mid;
        int           info;
        unsigned long key;
    } k_samples[] = {
        { ZVP_SONY_MODEL_DISPLAY,     ZVP_SONY_INFO_MANUAL_BRIGHT,  ZVP_SONY_PKEY_MANUAL_LEVEL },
        { ZVP_SONY_MODEL_DISPLAY,     ZVP_SONY_INFO_OUTDOOR_BRIGHT, ZVP_SONY_PKEY_OUTDOOR_AUTO },
        { ZVP_SONY_MODEL_DISPLAY,     ZVP_SONY_INFO_AUTO_BRIGHT,    ZVP_SONY_PKEY_OUTDOOR_AUTO },
        { ZVP_SONY_MODEL_CAMERA_VIEW, ZVP_SONY_INFO_FOCUS_MODE,     ZVP_SONY_PKEY_FOCUS_MODE_CUR },
    };

    void *cloned = NULL;
    uint32_t sample_list[8];
    for (size_t i = 0u; i < sizeof(k_samples) / sizeof(k_samples[0]) && !cloned; ++i) {
        memset(sample_list, 0, sizeof(sample_list));
        s_sony_syms.plist_ctor(sample_list, 0u);
        if (s_sony_syms.get_model_info(k_samples[i].mid, k_samples[i].info, sample_list, NULL) != 0) {
            void *sample = s_sony_syms.plist_get(sample_list, k_samples[i].key, ZVP_SONY_PARAM_TYPE_INT);
            if (sample) {
                void **vptr = *(void ***)sample;
                if (vptr && vptr[0]) {
                    cloned = ((fn_clone_t)vptr[0])(sample);
                }
            }
        }
        s_sony_syms.plist_dtor(sample_list);
    }
    if (cloned) {
        *(int32_t *)((uint8_t *)cloned + 16) = (int32_t)val;
    }
    return cloned;
#endif
}

void zvp_bridge_destroy_param(void *param)
{
    if (!param) {
        return;
    }
#if !defined(ZVP_HOST_TEST)
    typedef void (*fn_dtor_del_t)(void *);
    void **vptr = *(void ***)param;
    if (vptr && vptr[2]) {
        ((fn_dtor_del_t)vptr[2])(param);
    }
#endif
}

bool zvp_bridge_plist_read_int(const void *list_buf, unsigned long key, int *out_val)
{
#if defined(ZVP_HOST_TEST)
    (void)list_buf;
    (void)key;
    (void)out_val;
    return false;
#else
    if (!list_buf || !out_val || !zvp_hal_sony_ensure_syms()) {
        return false;
    }
    void *p = s_sony_syms.plist_get((const void *)list_buf, key, ZVP_SONY_PARAM_TYPE_INT);
    if (!p || (uintptr_t)p < 0x10000u) {
        return false;
    }
    int val = 0;
    memcpy(&val, (const uint8_t *)p + 16, sizeof(val));
    *out_val = val;
    return true;
#endif
}

bool zvp_bridge_plist_set_int(void *list_buf, unsigned long key, int val)
{
#if defined(ZVP_HOST_TEST)
    (void)list_buf;
    (void)key;
    (void)val;
    return false;
#else
    if (!list_buf || !zvp_hal_sony_ensure_syms()) {
        return false;
    }
    void *p = s_sony_syms.plist_get(list_buf, key, ZVP_SONY_PARAM_TYPE_INT);
    if (p && (uintptr_t)p >= 0x10000u) {
        int32_t v32 = (int32_t)val;
        memcpy((uint8_t *)p + 16, &v32, sizeof(v32));
        return true;
    }
    if (!s_sony_syms.plist_add) {
        return false;
    }
    void *cloned = zvp_bridge_clone_param_int(val);
    if (!cloned) {
        return false;
    }
    s_sony_syms.plist_add(list_buf, key, cloned);
    return true;
#endif
}

uint8_t zvp_hal_read_camera_orientation(void)
{
#if defined(ZVP_HOST_TEST)
    return 0u;
#else
    typedef int (*fn_get_input_stat2_t)(void *out_list, const void *in_list);

    static bool s_probed = false;
    static fn_get_input_stat2_t s_get_input_stat = NULL;

    if (!s_probed) {
        s_probed = true;
        s_get_input_stat = (fn_get_input_stat2_t)zvp_hal_find_next_sym(
            "_ZN12InputService19getInputEventStatusEP9ParamListPKS0_");
        if (!s_get_input_stat) {
            s_get_input_stat = (fn_get_input_stat2_t)zvp_hal_find_sym(
                "_ZN12InputService19getInputEventStatusEP9ParamListPKS0_",
                "/usr/lib/libObj.so");
        }
    }
    if (!s_get_input_stat || !zvp_hal_sony_ensure_syms()) {
        return 0u;
    }

    void *p_id = zvp_bridge_clone_param_int(0x150702c0);
    void *p_sz = p_id ? zvp_bridge_clone_param_int(8) : NULL;
    if (!p_id || !p_sz) {
        if (p_id) zvp_bridge_destroy_param(p_id);
        if (p_sz) zvp_bridge_destroy_param(p_sz);
        return 0u;
    }

    uint32_t in_list[8];
    uint32_t out_list[8];
    memset(in_list, 0, sizeof(in_list));
    memset(out_list, 0, sizeof(out_list));
    s_sony_syms.plist_ctor(in_list, 0u);
    s_sony_syms.plist_ctor(out_list, 0u);
    s_sony_syms.plist_add(in_list, 0x17005003u, p_id);
    s_sony_syms.plist_add(in_list, 0x1700500cu, p_sz);

    uint8_t exif = 0u;
    if (s_get_input_stat(out_list, in_list) != 0) {
        void *pv = s_sony_syms.plist_get(out_list, 0x17005004u, 5u);
        uint8_t valid = (pv && (uintptr_t)pv >= 0x10000u) ? *((const uint8_t *)pv + 16) : 0u;
        if (valid != 0u) {
            void *pr = s_sony_syms.plist_get(out_list, 0x1700500au, 1u);
            if (pr && (uintptr_t)pr >= 0x10000u) {
                uint32_t raw = 0u;
                memcpy(&raw, (const uint8_t *)pr + 16, sizeof(raw));
                uint16_t lo = (uint16_t)(raw & 0xFFFFu);
                if (lo == 1u || lo == 6u || lo == 8u) {
                    exif = (uint8_t)lo;
                }
            }
        }
    }
    s_sony_syms.plist_dtor(out_list);
    s_sony_syms.plist_dtor(in_list);
    return exif;
#endif
}
