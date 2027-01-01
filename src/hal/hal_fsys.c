#define _GNU_SOURCE
#include "zvp_hal.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__arm__)
__asm__(".symver dlopen, dlopen@GLIBC_2.4");
__asm__(".symver dlsym, dlsym@GLIBC_2.4");
#endif

typedef uint32_t (*zvp_fn_fsys_mounts_t)(void);
typedef int      (*zvp_fn_fsys_find_first_t)(const char *pattern, uint32_t attr_mask, void *find_info);
typedef int      (*zvp_fn_fsys_find_next_t)(void *find_info);
typedef int      (*zvp_fn_fsys_open_t)(const char *path, int *out_handle, int mode);
typedef int      (*zvp_fn_fsys_read_t)(int handle, void *buf, uint32_t size);
typedef int      (*zvp_fn_fsys_write_t)(int handle, const void *buf, uint32_t size);
typedef int      (*zvp_fn_fsys_seek_t)(int handle, int64_t offset, int whence, int64_t *out_pos);
typedef int      (*zvp_fn_fsys_close_t)(int handle);
typedef int      (*zvp_fn_fsys_get_free_t)(int drv_char, uint32_t *out_info);
typedef int      (*zvp_fn_fsys_remove_t)(const char *path);
typedef int      (*zvp_fn_fsys_mkdir_t)(const char *path);
#if ZVP_FEAT_CRAW
typedef int      (*zvp_fn_fsys_wdirect_t)(const char *path, const void *time24,
                                          uint32_t filesize, const zvp_craw_extent_t *exts,
                                          uint32_t count);
typedef int      (*zvp_fn_mcmn_set_dir_t)(uint32_t filesize, uint32_t align_size,
                                          const zvp_craw_extent_t *exts, uint32_t count,
                                          uint32_t *out_token, uint32_t *out_aligned_size);
typedef int      (*zvp_fn_mcmn_clr_dir_t)(uint32_t token);
#endif

static zvp_fn_fsys_mounts_t     s_fsys_mounts     = NULL;
static zvp_fn_fsys_find_first_t s_fsys_find_first = NULL;
static zvp_fn_fsys_find_next_t  s_fsys_find_next  = NULL;
static zvp_fn_fsys_open_t       s_fsys_open       = NULL;
static zvp_fn_fsys_read_t       s_fsys_read       = NULL;
static zvp_fn_fsys_write_t      s_fsys_write      = NULL;
static zvp_fn_fsys_seek_t       s_fsys_seek       = NULL;
static zvp_fn_fsys_close_t      s_fsys_close      = NULL;
static zvp_fn_fsys_get_free_t   s_fsys_free       = NULL;
static zvp_fn_fsys_remove_t     s_fsys_remove     = NULL;
static zvp_fn_fsys_mkdir_t      s_fsys_mkdir      = NULL;
#if ZVP_FEAT_CRAW
static zvp_fn_fsys_wdirect_t    s_fsys_wdirect    = NULL;
static zvp_fn_mcmn_set_dir_t    s_mcmn_set        = NULL;
static zvp_fn_mcmn_clr_dir_t    s_mcmn_clr        = NULL;
#endif

/* Fsys_Open / Fsys_Remove 必须解析到 libInfraFsys 的原始实现，不能用
 * zvp_hal_find_sym(RTLD_DEFAULT)：插件自身导出了同名钩子（zvp_fopen_hook.c），
 * 走 RTLD_DEFAULT 会命中钩子，导致读头重入状态机或 Fsys_Remove 自递归。 */
static pthread_mutex_t       s_fsys_io_lock   = PTHREAD_MUTEX_INITIALIZER;
static zvp_fn_fsys_open_t    s_fsys_open_raw  = NULL;
static zvp_fn_fsys_remove_t  s_fsys_remove_raw = NULL;

void zvp_hal_fsys_io_lock(void)
{
    (void)pthread_mutex_lock(&s_fsys_io_lock);
}

void zvp_hal_fsys_io_unlock(void)
{
    (void)pthread_mutex_unlock(&s_fsys_io_lock);
}

static void *resolve_libinfrafsys_sym(const char *name)
{
    void *fn = dlsym(RTLD_NEXT, name);
    if (!fn) {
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

static zvp_fn_fsys_open_t resolve_fsys_open_raw(void)
{
    zvp_fn_fsys_open_t fn = __atomic_load_n(&s_fsys_open_raw, __ATOMIC_ACQUIRE);
    if (fn) {
        return fn;
    }
    fn = (zvp_fn_fsys_open_t)resolve_libinfrafsys_sym("Fsys_Open");
    if (fn) {
        __atomic_store_n(&s_fsys_open_raw, fn, __ATOMIC_RELEASE);
    }
    return fn;
}

static zvp_fn_fsys_remove_t resolve_fsys_remove_raw(void)
{
    zvp_fn_fsys_remove_t fn = __atomic_load_n(&s_fsys_remove_raw, __ATOMIC_ACQUIRE);
    if (fn) {
        return fn;
    }
    fn = (zvp_fn_fsys_remove_t)resolve_libinfrafsys_sym("Fsys_Remove");
    if (fn) {
        __atomic_store_n(&s_fsys_remove_raw, fn, __ATOMIC_RELEASE);
    }
    return fn;
}

static void resolve_fsys_syms(void)
{
    if (!s_fsys_mounts)     s_fsys_mounts     = (zvp_fn_fsys_mounts_t)zvp_hal_find_sym("Fsys_GetMountDrives", NULL);
    if (!s_fsys_find_first) s_fsys_find_first = (zvp_fn_fsys_find_first_t)zvp_hal_find_sym("Fsys_FindFirst", NULL);
    if (!s_fsys_find_next)  s_fsys_find_next  = (zvp_fn_fsys_find_next_t)zvp_hal_find_sym("Fsys_FindNext", NULL);
    if (!s_fsys_open)       s_fsys_open       = resolve_fsys_open_raw();
    if (!s_fsys_read)       s_fsys_read       = (zvp_fn_fsys_read_t)zvp_hal_find_sym("Fsys_Read", NULL);
    if (!s_fsys_write)      s_fsys_write      = (zvp_fn_fsys_write_t)resolve_libinfrafsys_sym("Fsys_Write");
    if (!s_fsys_seek)       s_fsys_seek       = (zvp_fn_fsys_seek_t)resolve_libinfrafsys_sym("Fsys_Seek");
    if (!s_fsys_close)      s_fsys_close      = (zvp_fn_fsys_close_t)zvp_hal_find_sym("Fsys_Close", NULL);
    if (!s_fsys_free)       s_fsys_free       = (zvp_fn_fsys_get_free_t)zvp_hal_find_sym("Fsys_GetFreeSpace", NULL);
    if (!s_fsys_remove)     s_fsys_remove     = resolve_fsys_remove_raw();
    if (!s_fsys_mkdir)      s_fsys_mkdir      = (zvp_fn_fsys_mkdir_t)resolve_libinfrafsys_sym("Fsys_Mkdir");
#if ZVP_FEAT_CRAW
    if (!s_fsys_wdirect)    s_fsys_wdirect    = (zvp_fn_fsys_wdirect_t)zvp_hal_find_sym("Fsys_WriteDirectFile", NULL);
    if (!s_mcmn_set)        s_mcmn_set        = (zvp_fn_mcmn_set_dir_t)zvp_hal_find_sym("mcmn_buf_SetDirectFileArea", NULL);
    if (!s_mcmn_clr)        s_mcmn_clr        = (zvp_fn_mcmn_clr_dir_t)zvp_hal_find_sym("mcmn_buf_ClearDirectFileArea", NULL);
#endif
}

static bool is_fsys_drive_path(const char *p)
{
    return zvp_hal_is_fsys_drive_path(p);
}

uint32_t zvp_hal_get_mount_drives(void)
{
    resolve_fsys_syms();
    if (s_fsys_mounts) {
        return s_fsys_mounts();
    }
    int fd = open("/mnt/sd", O_RDONLY);
    if (fd >= 0) {
        close(fd);
        return ZVP_FSYS_DRIVE_B_BIT;
    }
    return 0;
}

int zvp_hal_file_exists(const char *path)
{
    if (!path || !path[0]) {
        return 0;
    }
    /* 任意 PrFILE2 盘符路径 ("A:/" .. "Z:/") 均走 Sony Fsys_Open / Fsys_FindFirst */
    if (is_fsys_drive_path(path)) {
        resolve_fsys_syms();
        if (s_fsys_open && s_fsys_close) {
            int handle = -1;
            int rc = s_fsys_open(path, &handle, 0);
            if (rc == 0 && handle >= 0) {
                s_fsys_close(handle);
                return 1;
            }
        }
        if (s_fsys_find_first) {
            uint8_t *fi = (uint8_t *)calloc(1u, 2088u);
            if (fi) {
                int frc = s_fsys_find_first(path, 0x80u, fi);
                free(fi);
                if (frc == 0) {
                    return 1;
                }
            }
        }
        return 0;
    }
    int fd = open(path, O_RDONLY);
    if (fd >= 0) {
        close(fd);
        return 1;
    }
    return 0;
}

int zvp_hal_remove_file(const char *path)
{
    if (!path || !path[0]) {
        return -EINVAL;
    }
    if (unlink(path) != 0 && errno != ENOENT) {
        return -(errno > 0 ? errno : EIO);
    }
    return 0;
}

#if ZVP_FEAT_CRAW
int zvp_hal_fsys_seek(int fh, uint64_t offset, int whence)
{
    resolve_fsys_syms();
    if (!s_fsys_seek) {
        return -1;
    }
    int64_t new_pos = 0;
    return s_fsys_seek(fh, (int64_t)offset, whence, &new_pos);
}

int zvp_hal_fsys_open_direct(const char *path, int *out_fh)
{
    resolve_fsys_syms();
    if (!s_fsys_open || !path || !out_fh) {
        return -1;
    }
    int fh = -1;
    int rc = s_fsys_open(path, &fh, 0x26);
    if (rc != 0 || fh < 0) {
        return rc ? rc : -2;
    }
    *out_fh = fh;
    return 0;
}

int zvp_hal_fsys_write_direct(int fh, uint32_t align_sz,
                              const zvp_craw_extent_t *exts, uint32_t count,
                              uint32_t total_bytes)
{
    resolve_fsys_syms();
    if (!s_mcmn_set || !s_mcmn_clr || !s_fsys_write ||
        !exts || count == 0u || count > 8u || total_bytes == 0u) {
        return -1;
    }
    uint32_t tok = 0u;
    uint32_t aligned_sz = 0u;
    int sdc = s_mcmn_set(total_bytes, align_sz, exts, count, &tok, &aligned_sz);
    if (sdc != 0 || tok == 0u) {
        return sdc ? sdc : -2;
    }
    int wr = s_fsys_write(fh, (const void *)(uintptr_t)tok, aligned_sz);
    (void)s_mcmn_clr(tok);
    return wr;
}

int zvp_hal_fsys_close(int fh)
{
    resolve_fsys_syms();
    if (!s_fsys_close) {
        return -1;
    }
    return s_fsys_close(fh);
}

int zvp_hal_fsys_write_file_direct(const char *path, uint32_t total_bytes,
                                   const zvp_craw_extent_t *exts, uint32_t count)
{
    resolve_fsys_syms();
    if (!s_fsys_wdirect || !path || !exts || count == 0u || count > 8u || total_bytes == 0u) {
        return -1;
    }
    uint8_t fsys_time[24];
    memset(fsys_time, 0, sizeof(fsys_time));
    return s_fsys_wdirect(path, fsys_time, total_bytes, exts, count);
}
#endif /* ZVP_FEAT_CRAW */

int zvp_hal_fsys_get_free_mb_drv(int drv_char, uint32_t *out_free_mb)
{
    resolve_fsys_syms();
    if (!s_fsys_free || !out_free_mb) {
        return -1;
    }
    uint32_t info[10];
    memset(info, 0, sizeof(info));
    int rc = s_fsys_free(drv_char, info);
    if (rc != 0 || info[3] == 0u || info[4] == 0u) {
        return rc ? rc : -2;
    }
    uint64_t bytes = (uint64_t)info[1] * (uint64_t)info[3] * (uint64_t)info[4];
    *out_free_mb = (uint32_t)(bytes / 1048576ull);
    return 0;
}

int zvp_hal_fsys_get_free_mb(uint32_t *out_free_mb)
{
    return zvp_hal_fsys_get_free_mb_drv('A', out_free_mb);
}

void zvp_bridge_cleanup_internal_drive_b(void)
{
    resolve_fsys_syms();
    if (!s_fsys_remove) {
        zvp_logf("[cleanup] B:/ Fsys_Remove 不可用，跳过");
        return;
    }

    static const char *const k_b_targets[] = {
        "B:/ZVP00001.RAW",
        "B:/ZVP00001.WAV",
        "B:/ZVP00002.RAW",
        "B:/ZVP00002.WAV",
        "B:/ZVPD07.BIN"
    };

    uint32_t before_mb = 0u, after_mb = 0u;
    int has_before = (zvp_hal_fsys_get_free_mb_drv('B', &before_mb) == 0);
    uint32_t removed = 0u;

    for (size_t i = 0; i < sizeof(k_b_targets) / sizeof(k_b_targets[0]); ++i) {
        if (zvp_hal_file_exists(k_b_targets[i])) {
            int rrc = s_fsys_remove(k_b_targets[i]);
            zvp_logf("[cleanup] Fsys_Remove(%s) rc=%d", k_b_targets[i], rrc);
            if (rrc == 0) {
                removed++;
            }
        }
    }

    if (removed > 0u) {
        int has_after = (zvp_hal_fsys_get_free_mb_drv('B', &after_mb) == 0);
        zvp_logf("[cleanup] B:/ 清理完成: deleted=%u free_mb=%u->%u",
                 (unsigned)removed,
                 has_before ? (unsigned)before_mb : 0u,
                 has_after ? (unsigned)after_mb : 0u);
    } else if (has_before) {
        zvp_logf("[cleanup] B:/ 已干净 (无残留测试文件, free_mb=%u)", (unsigned)before_mb);
    }
}

int zvp_hal_read_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    if (!path || !buf || cap == 0u) {
        return -EINVAL;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return -(errno > 0 ? errno : ENOENT);
    }
    size_t total = 0u;
    int err = 0;
    while (total < cap) {
        ssize_t n = read(fd, (uint8_t *)buf + total, cap - total);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            err = -(errno > 0 ? errno : EIO);
            break;
        }
        if (n == 0) {
            break;
        }
        total += (size_t)n;
    }
    if (err == 0 && total == cap) {
        uint8_t extra = 0u;
        ssize_t n;
        do {
            n = read(fd, &extra, 1u);
        } while (n < 0 && errno == EINTR);
        if (n > 0) {
            err = -EFBIG;
        }
    }
    close(fd);
    if (err == 0 && out_len) {
        *out_len = total;
    }
    return err;
}

int zvp_hal_atomic_write_file(const char *dir, const char *path, const void *buf, size_t len)
{
    if (zvp_runtime_is_power_quiescing()) {
        return 0;
    }
    if (!dir || !path || !buf || len == 0u) {
        return -EINVAL;
    }
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
        int err = -(errno > 0 ? errno : EIO);
        zvp_logf("[lut] mkdir(%s) failed rc=%d", dir, err);
        return err;
    }
    char tmp[256];
    int pn = snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if (pn <= 0 || (size_t)pn >= sizeof(tmp)) {
        return -ENAMETOOLONG;
    }
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return -(errno > 0 ? errno : EIO);
    }
    size_t done = 0u;
    int err = 0;
    while (done < len) {
        ssize_t n = write(fd, (const uint8_t *)buf + done, len - done);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            err = -(errno > 0 ? errno : EIO);
            break;
        }
        if (n == 0) {
            err = -EIO;
            break;
        }
        done += (size_t)n;
    }
    if (err == 0 && fsync(fd) != 0) {
        err = -(errno > 0 ? errno : EIO);
    }
    if (close(fd) != 0 && err == 0) {
        err = -(errno > 0 ? errno : EIO);
    }
    if (err == 0 && rename(tmp, path) != 0) {
        err = -(errno > 0 ? errno : EIO);
    }
    if (err != 0) {
        (void)unlink(tmp);
        return err;
    }
    int dfd = open(dir, O_RDONLY);
    if (dfd >= 0) {
        (void)fsync(dfd);
        close(dfd);
    }
    return 0;
}

static int read_fsys_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    resolve_fsys_syms();
    if (!s_fsys_open || !s_fsys_read || !s_fsys_close || !path || !buf || cap == 0u) {
        return -ENOSYS;
    }
    int fh = -1;
    int rc = s_fsys_open(path, &fh, 0);
    if (rc != 0 || fh < 0) {
        return rc ? rc : -ENOENT;
    }
    size_t total = 0u;
    int err = 0;
    while (total < cap) {
        size_t want = cap - total;
        if (want > 16384u) want = 16384u;
        int rd = s_fsys_read(fh, (uint8_t *)buf + total, (uint32_t)want);
        if (rd < 0) {
            err = rd;
            break;
        }
        if (rd == 0) {
            break;
        }
        total += (size_t)rd;
    }
    if (err == 0 && total == cap) {
        uint8_t extra = 0u;
        int rd = s_fsys_read(fh, &extra, 1u);
        if (rd > 0) {
            err = -EFBIG;
        }
    }
    (void)s_fsys_close(fh);
    if (err == 0 && out_len) {
        *out_len = total;
    }
    return err;
}

int zvp_hal_read_sd_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    if (is_fsys_drive_path(path)) {
        return read_fsys_file(path, buf, cap, out_len);
    }
    return zvp_hal_read_file(path, buf, cap, out_len);
}

int zvp_bridge_read_sd_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    return zvp_hal_read_sd_file(path, buf, cap, out_len);
}

/* 读取文件头部（最多 cap 字节）：JPEG 的 EXIF 位于文件开头，不需要整文件读取。
 * 与 zvp_hal_read_sd_file 的区别：文件更大时不返回 -EFBIG，而是正常返回已读长度。 */
int zvp_hal_read_sd_head(const char *path, void *buf, size_t cap, size_t *out_len)
{
    if (!path || !buf || cap == 0u) {
        return -EINVAL;
    }
    if (out_len) {
        *out_len = 0u;
    }
    if (is_fsys_drive_path(path)) {
        resolve_fsys_syms();
        if (!s_fsys_open || !s_fsys_read || !s_fsys_close) {
            return -ENOSYS;
        }
        zvp_hal_fsys_io_lock();
        int fh = -1;
        int rc = s_fsys_open(path, &fh, 0);
        if (rc != 0 || fh < 0) {
            zvp_hal_fsys_io_unlock();
            return rc ? rc : -ENOENT;
        }
        size_t total = 0u;
        int err = 0;
        while (total < cap) {
            size_t want = cap - total;
            if (want > 16384u) want = 16384u;
            int rd = s_fsys_read(fh, (uint8_t *)buf + total, (uint32_t)want);
            if (rd < 0) {
                err = rd;
                break;
            }
            if (rd == 0) {
                break;
            }
            total += (size_t)rd;
        }
        (void)s_fsys_close(fh);
        zvp_hal_fsys_io_unlock();
        if (err != 0) {
            return err;
        }
        if (out_len) {
            *out_len = total;
        }
        return 0;
    }

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return -(errno > 0 ? errno : ENOENT);
    }
    size_t total = 0u;
    int err = 0;
    while (total < cap) {
        ssize_t n = read(fd, (uint8_t *)buf + total, cap - total);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            err = -(errno > 0 ? errno : EIO);
            break;
        }
        if (n == 0) {
            break;
        }
        total += (size_t)n;
    }
    close(fd);
    if (err != 0) {
        return err;
    }
    if (out_len) {
        *out_len = total;
    }
    return 0;
}

int zvp_hal_fsys_mkdir(const char *path)
{
    if (!path || !path[0]) {
        return -EINVAL;
    }
    if (is_fsys_drive_path(path)) {
        resolve_fsys_syms();
        if (!s_fsys_mkdir) {
            return -ENOSYS;
        }
        zvp_hal_fsys_io_lock();
        int rc = s_fsys_mkdir(path);
        zvp_hal_fsys_io_unlock();
        if (rc == 0) {
            return 0;
        }
        /* 已存在目录按成功处理，避免重复建目录中断写盘流程 */
        if (zvp_hal_file_exists(path)) {
            return 0;
        }
        return rc;
    }
    if (mkdir(path, 0755) != 0 && errno != EEXIST) {
        return -(errno > 0 ? errno : EIO);
    }
    return 0;
}

int zvp_hal_write_sd_file(const char *dir, const char *path, const void *buf, size_t len)
{
    if (!path || !path[0] || (!buf && len > 0u)) {
        return -EINVAL;
    }
    if (zvp_runtime_is_power_quiescing()) {
        return -ESHUTDOWN;
    }
    if (is_fsys_drive_path(path)) {
        resolve_fsys_syms();
        if (!s_fsys_open || !s_fsys_write || !s_fsys_close) {
            return -ENOSYS;
        }
        zvp_hal_fsys_io_lock();
        if (dir && dir[0] && s_fsys_mkdir) {
            const char *slash = strrchr(dir, '/');
            if (slash && slash > dir + 2) {
                char parent[128];
                size_t plen = (size_t)(slash - dir);
                if (plen < sizeof(parent)) {
                    memcpy(parent, dir, plen);
                    parent[plen] = '\0';
                    (void)s_fsys_mkdir(parent);
                }
            }
            (void)s_fsys_mkdir(dir);
        }
        int fh = -1;
        /* libObj.so 实机调用序列证实：mode=1 只读，mode=6 (0x02|0x04) 写入并创建 */
        int rc = s_fsys_open(path, &fh, 6);
        if (rc != 0 || fh < 0) {
            zvp_hal_fsys_io_unlock();
            return rc ? rc : -EIO;
        }
        size_t done = 0u;
        int err = 0;
        while (done < len) {
            size_t chunk = len - done;
            if (chunk > 65536u) chunk = 65536u;
            int wr = s_fsys_write(fh, (const uint8_t *)buf + done, (uint32_t)chunk);
            if (wr <= 0) {
                err = (wr < 0) ? wr : -EIO;
                break;
            }
            done += (size_t)wr;
        }
        int crc = s_fsys_close(fh);
        if (err == 0 && crc != 0) {
            err = crc;
        }
        if (err != 0 && s_fsys_remove) {
            (void)s_fsys_remove(path);
        }
        zvp_hal_fsys_io_unlock();
        return err;
    }
    if (dir && dir[0]) {
        const char *slash = strrchr(dir, '/');
        if (slash && slash > dir + 1) {
            char parent[128];
            size_t plen = (size_t)(slash - dir);
            if (plen < sizeof(parent)) {
                memcpy(parent, dir, plen);
                parent[plen] = '\0';
                (void)mkdir(parent, 0755);
            }
        }
        if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
            return -(errno > 0 ? errno : EIO);
        }
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return -(errno > 0 ? errno : EIO);
    }
    size_t done = 0u;
    int err = 0;
    while (done < len) {
        ssize_t n = write(fd, (const uint8_t *)buf + done, len - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            err = -(errno > 0 ? errno : EIO);
            break;
        }
        if (n == 0) {
            err = -EIO;
            break;
        }
        done += (size_t)n;
    }
    if (err == 0 && fsync(fd) != 0) {
        err = -(errno > 0 ? errno : EIO);
    }
    if (close(fd) != 0 && err == 0) {
        err = -(errno > 0 ? errno : EIO);
    }
    if (err != 0) {
        (void)unlink(path);
    }
    return err;
}

static int fsys_write_buf(int fh, const void *buf, size_t len)
{
    size_t done = 0u;
    while (done < len) {
        size_t chunk = len - done;
        if (chunk > 65536u) chunk = 65536u;
        int wr = s_fsys_write(fh, (const uint8_t *)buf + done, (uint32_t)chunk);
        if (wr <= 0) {
            return (wr < 0) ? wr : -EIO;
        }
        done += (size_t)wr;
    }
    return 0;
}

static int posix_write_buf(int fd, const void *buf, size_t len)
{
    size_t done = 0u;
    while (done < len) {
        ssize_t n = write(fd, (const uint8_t *)buf + done, len - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -(errno > 0 ? errno : EIO);
        }
        if (n == 0) return -EIO;
        done += (size_t)n;
    }
    return 0;
}

int zvp_hal_append_sd_file_hdr(const char *dir, const char *path,
                               const void *hdr, size_t hdr_len,
                               const void *data, size_t data_len)
{
    if (!path || !path[0] || (!data && data_len > 0u)) {
        return -EINVAL;
    }
    if (zvp_runtime_is_power_quiescing()) {
        return -ESHUTDOWN;
    }
    if (is_fsys_drive_path(path)) {
        resolve_fsys_syms();
        if (!s_fsys_open || !s_fsys_write || !s_fsys_close || !s_fsys_seek) {
            return -ENOSYS;
        }
        zvp_hal_fsys_io_lock();
        if (dir && dir[0] && s_fsys_mkdir) {
            const char *slash = strrchr(dir, '/');
            if (slash && slash > dir + 2) {
                char parent[128];
                size_t plen = (size_t)(slash - dir);
                if (plen < sizeof(parent)) {
                    memcpy(parent, dir, plen);
                    parent[plen] = '\0';
                    (void)s_fsys_mkdir(parent);
                }
            }
            (void)s_fsys_mkdir(dir);
        }
        int fh = -1;
        /* mode=6 (0x02|0x04): 不存在时创建，存在时保留原数据打开 */
        int rc = s_fsys_open(path, &fh, 6);
        if (rc != 0 || fh < 0) {
            zvp_hal_fsys_io_unlock();
            return rc ? rc : -EIO;
        }
        int64_t end_pos = 0;
        int err = s_fsys_seek(fh, 0, 2, &end_pos);
        if (err == 0 && end_pos == 0 && hdr && hdr_len > 0u) {
            err = fsys_write_buf(fh, hdr, hdr_len);
        }
        if (err == 0 && data && data_len > 0u) {
            err = fsys_write_buf(fh, data, data_len);
        }
        int crc = s_fsys_close(fh);
        if (err == 0 && crc != 0) err = crc;
        zvp_hal_fsys_io_unlock();
        return err;
    }

    if (dir && dir[0]) {
        const char *slash = strrchr(dir, '/');
        if (slash && slash > dir + 1) {
            char parent[128];
            size_t plen = (size_t)(slash - dir);
            if (plen < sizeof(parent)) {
                memcpy(parent, dir, plen);
                parent[plen] = '\0';
                (void)mkdir(parent, 0755);
            }
        }
        if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
            return -(errno > 0 ? errno : EIO);
        }
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) {
        return -(errno > 0 ? errno : EIO);
    }
    off_t end_pos = lseek(fd, 0, SEEK_END);
    int err = (end_pos < 0) ? -(errno > 0 ? errno : EIO) : 0;
    if (err == 0 && end_pos == 0 && hdr && hdr_len > 0u) {
        err = posix_write_buf(fd, hdr, hdr_len);
    }
    if (err == 0 && data && data_len > 0u) {
        err = posix_write_buf(fd, data, data_len);
    }
    if (err == 0 && fsync(fd) != 0) {
        err = -(errno > 0 ? errno : EIO);
    }
    if (close(fd) != 0 && err == 0) {
        err = -(errno > 0 ? errno : EIO);
    }
    return err;
}

int zvp_hal_read_sd_range(const char *path, size_t offset, void *buf, size_t len, size_t *out_len)
{
    if (out_len) *out_len = 0u;
    if (!path || !path[0] || !buf || len == 0u) {
        return -EINVAL;
    }
    if (is_fsys_drive_path(path)) {
        resolve_fsys_syms();
        if (!s_fsys_open || !s_fsys_read || !s_fsys_close) {
            return -ENOSYS;
        }
        zvp_hal_fsys_io_lock();
        int fh = -1;
        int rc = s_fsys_open(path, &fh, 0);
        if (rc != 0 || fh < 0) {
            zvp_hal_fsys_io_unlock();
            return rc ? rc : -ENOENT;
        }
        if (offset > 0u) {
            bool seek_ok = false;
            if (s_fsys_seek) {
                int64_t pos = 0;
                int src = s_fsys_seek(fh, (int64_t)offset, 0, &pos);
                if (src == 0) seek_ok = true;
            }
            if (!seek_ok) {
                /* 兜底顺序丢弃；避免整读 10MB JPG */
                uint8_t skip[4096];
                size_t left = offset;
                while (left > 0u) {
                    size_t want = left > sizeof(skip) ? sizeof(skip) : left;
                    int rd = s_fsys_read(fh, skip, (uint32_t)want);
                    if (rd <= 0) {
                        (void)s_fsys_close(fh);
                        zvp_hal_fsys_io_unlock();
                        if (out_len) *out_len = 0u;
                        return 0;
                    }
                    left -= (size_t)rd;
                }
            }
        }
        size_t total = 0u;
        int err = 0;
        while (total < len) {
            size_t want = len - total;
            if (want > 16384u) want = 16384u;
            int rd = s_fsys_read(fh, (uint8_t *)buf + total, (uint32_t)want);
            if (rd < 0) {
                err = rd;
                break;
            }
            if (rd == 0) {
                break;
            }
            total += (size_t)rd;
        }
        (void)s_fsys_close(fh);
        zvp_hal_fsys_io_unlock();
        if (err != 0) {
            return err;
        }
        if (out_len) *out_len = total;
        return 0;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return -(errno > 0 ? errno : ENOENT);
    }
    if (offset > 0u && lseek(fd, (off_t)offset, SEEK_SET) < 0) {
        int err = -(errno > 0 ? errno : EIO);
        close(fd);
        return err;
    }
    size_t total = 0u;
    int err = 0;
    while (total < len) {
        ssize_t n = read(fd, (uint8_t *)buf + total, len - total);
        if (n < 0) {
            if (errno == EINTR) continue;
            err = -(errno > 0 ? errno : EIO);
            break;
        }
        if (n == 0) break;
        total += (size_t)n;
    }
    close(fd);
    if (err != 0) return err;
    if (out_len) *out_len = total;
    return 0;
}

int zvp_hal_read_sd_tail(const char *path, void *buf, size_t cap, size_t *out_len)
{
    if (out_len) *out_len = 0u;
    if (!path || !path[0] || !buf || cap == 0u) {
        return -EINVAL;
    }
    if (is_fsys_drive_path(path)) {
        resolve_fsys_syms();
        if (!s_fsys_open || !s_fsys_read || !s_fsys_close) {
            return -ENOSYS;
        }
        zvp_hal_fsys_io_lock();
        int fh = -1;
        int rc = s_fsys_open(path, &fh, 0);
        if (rc != 0 || fh < 0) {
            zvp_hal_fsys_io_unlock();
            return rc ? rc : -ENOENT;
        }
        int64_t fsz = -1;
        if (s_fsys_seek) {
            int64_t pos = 0;
            if (s_fsys_seek(fh, 0, 2, &pos) == 0 && pos >= 0) {
                fsz = pos;
                int64_t start = (fsz > (int64_t)cap) ? (fsz - (int64_t)cap) : 0;
                int64_t dummy = 0;
                (void)s_fsys_seek(fh, start, 0, &dummy);
            }
        }
        size_t total = 0u;
        int err = 0;
        while (total < cap) {
            size_t want = cap - total;
            if (want > 16384u) want = 16384u;
            int rd = s_fsys_read(fh, (uint8_t *)buf + total, (uint32_t)want);
            if (rd < 0) {
                err = rd;
                break;
            }
            if (rd == 0) {
                break;
            }
            total += (size_t)rd;
        }
        (void)s_fsys_close(fh);
        zvp_hal_fsys_io_unlock();
        if (err != 0) return err;
        /* 若从文件中间截断读取，丢弃首行残缺片段 */
        if (fsz > (int64_t)cap && total > 0u) {
            uint8_t *nl = (uint8_t *)memchr(buf, '\n', total);
            if (nl && (size_t)(nl - (uint8_t *)buf + 1) < total) {
                size_t skip = (size_t)(nl - (uint8_t *)buf + 1);
                memmove(buf, (uint8_t *)buf + skip, total - skip);
                total -= skip;
            }
        }
        if (out_len) *out_len = total;
        return 0;
    }
    return zvp_hal_read_sd_head(path, buf, cap, out_len);
}

#if ZVP_FEAT_LUT
static bool ends_with_zplook_ci(const char *name)
{
    if (!name) return false;
    size_t len = strlen(name);
    if (len < 7u) return false;
    const char *ext = name + len - 7u;
    return ext[0] == '.' &&
           (ext[1] == 'z' || ext[1] == 'Z') &&
           (ext[2] == 'p' || ext[2] == 'P') &&
           (ext[3] == 'l' || ext[3] == 'L') &&
           (ext[4] == 'o' || ext[4] == 'O') &&
           (ext[5] == 'o' || ext[5] == 'O') &&
           (ext[6] == 'k' || ext[6] == 'K');
}

static void try_add_sd_bundle(zvp_lut_sd_item_t *items,
                              uint32_t max_items,
                              uint32_t *io_count,
                              uint8_t *scratch_buf,
                              const char *name,
                              const char *full_path,
                              const char *alt_sfn_path)
{
    if (!items || !io_count || *io_count >= max_items || !scratch_buf || !name || !full_path) {
        return;
    }
    for (uint32_t i = 0u; i < *io_count; i++) {
        if (strcmp(items[i].path, full_path) == 0 ||
            (alt_sfn_path && alt_sfn_path[0] && strcmp(items[i].path, alt_sfn_path) == 0)) {
            return;
        }
    }
    const char *used_path = full_path;
    size_t got = 0u;
    int rrc = zvp_hal_read_sd_file(full_path, scratch_buf, ZVP_LUT_BUNDLE_MAX_BYTES, &got);
    if (rrc == ZVP_FSYS_ERR_INVALID_PATH && alt_sfn_path && alt_sfn_path[0]) {
        /* FAT32 分区拒绝长文件名 (0x80000041)：回退用 PrFILE2 SFN 别名读取，UI 保留可读长名 */
        got = 0u;
        rrc = zvp_hal_read_sd_file(alt_sfn_path, scratch_buf, ZVP_LUT_BUNDLE_MAX_BYTES, &got);
        if (rrc == 0) {
            used_path = alt_sfn_path;
            zvp_logf("[lut] sd FAT32 SFN 回退成功: %s -> %s", full_path, alt_sfn_path);
        }
    }
    if (rrc != 0) {
        zvp_logf("[lut] sd read(%s) skip rc=%d", full_path, rrc);
        return;
    }
    uint32_t lcnt = 0u;
    int vrc = zvp_lut_validate_bundle(scratch_buf, got, &lcnt, NULL);
    if (vrc != 0) {
        zvp_logf("[lut] sd validate(%s len=%u) skip rc=%d", used_path, (unsigned)got, vrc);
        return;
    }
    zvp_lut_sd_item_t *it = &items[(*io_count)++];
    memset(it, 0, sizeof(*it));
    snprintf(it->name, sizeof(it->name), "%s", name);
    snprintf(it->path, sizeof(it->path), "%s", used_path);
    it->size = (uint32_t)got;
    it->look_count = (uint8_t)lcnt;
    it->is_embedded = false;
    zvp_logf("[lut] sd 发现有效包: %s (%u款, %uB)", used_path, (unsigned)lcnt, (unsigned)got);
}

static void scan_fsys_dir(const char *dir_path,
                          zvp_lut_sd_item_t *items,
                          uint32_t max_items,
                          uint32_t *io_count,
                          uint8_t *scratch_buf)
{
    if (!is_fsys_drive_path(dir_path) || !s_fsys_find_first || !s_fsys_find_next || *io_count >= max_items) {
        return;
    }
    static const char *const k_globs[] = { "*.ZPL*", "*.zpl*", "*.*" };
    uint8_t *find_info = (uint8_t *)calloc(1u, 2088u);
    if (!find_info) return;

    int rc = -1;
    for (size_t g = 0u; g < sizeof(k_globs) / sizeof(k_globs[0]); g++) {
        char pat[ZVP_LUT_SD_PATH_LEN];
        int pn = snprintf(pat, sizeof(pat), "%s/%s", dir_path, k_globs[g]);
        if (pn <= 0 || (size_t)pn >= sizeof(pat)) continue;
        memset(find_info, 0, 2088u);
        rc = s_fsys_find_first(pat, 0x80u, find_info);
        if (rc == 0) break;
    }
    if (rc == 0) {
        do {
            const char *fname = NULL;
            memcpy(&fname, find_info + 0u, sizeof(fname));
            uint8_t attr = find_info[38u];
            if (fname && fname[0] && fname[0] != '.' && (attr & 0x10u) == 0u && ends_with_zplook_ci(fname)) {
                char full[ZVP_LUT_SD_PATH_LEN];
                char sfn[16];
                char alt_full[ZVP_LUT_SD_PATH_LEN];
                alt_full[0] = '\0';
                if (zvp_fsys_extract_find_info_sfn(find_info, sfn, sizeof(sfn)) &&
                    strcmp(sfn, fname) != 0) {
                    int an = snprintf(alt_full, sizeof(alt_full), "%s/%s", dir_path, sfn);
                    if (an <= 0 || (size_t)an >= sizeof(alt_full)) {
                        alt_full[0] = '\0';
                    }
                }
                int fn = snprintf(full, sizeof(full), "%s/%s", dir_path, fname);
                if (fn > 0 && (size_t)fn < sizeof(full)) {
                    try_add_sd_bundle(items, max_items, io_count, scratch_buf, fname, full,
                                      alt_full[0] ? alt_full : NULL);
                }
            }
        } while (*io_count < max_items && s_fsys_find_next(find_info) == 0);
    }
    free(find_info);
}

static void scan_posix_dir(const char *dir_path,
                           zvp_lut_sd_item_t *items,
                           uint32_t max_items,
                           uint32_t *io_count,
                           uint8_t *scratch_buf)
{
    if (!dir_path || *io_count >= max_items) return;
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *ent;
    while (*io_count < max_items && (ent = readdir(d)) != NULL) {
        if (ent->d_name[0] != '.' && ends_with_zplook_ci(ent->d_name)) {
            char full[ZVP_LUT_SD_PATH_LEN];
            int n = snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
            if (n > 0 && (size_t)n < sizeof(full)) {
                try_add_sd_bundle(items, max_items, io_count, scratch_buf, ent->d_name, full, NULL);
            }
        }
    }
    closedir(d);
}

int zvp_hal_scan_sd_bundles(zvp_lut_sd_item_t *out_items, uint32_t max_items, uint32_t *out_count)
{
    if (out_count) *out_count = 0u;
    if (!out_items || max_items == 0u) return -EINVAL;

    uint8_t *scratch = (uint8_t *)malloc(ZVP_LUT_BUNDLE_MAX_BYTES);
    if (!scratch) return -ENOMEM;

    resolve_fsys_syms();
    uint32_t count = 0u;

    if (s_fsys_mounts && s_fsys_find_first && s_fsys_find_next) {
        uint32_t drives = s_fsys_mounts();
        static const char *const k_sub_dirs[] = { "ZVP/LUTS" };
        /* 优先扫 B:..Z:（真机 SD 卡多位于 B:），再扫 A: */
        for (uint32_t pass = 0u; pass < 2u && count < max_items; pass++) {
            uint32_t start = (pass == 0u) ? 1u : 0u;
            uint32_t end = (pass == 0u) ? 26u : 1u;
            for (uint32_t d = start; d < end && count < max_items; d++) {
                if ((drives & (1u << d)) == 0u) continue;
                for (size_t s = 0u; s < sizeof(k_sub_dirs) / sizeof(k_sub_dirs[0]); s++) {
                    char dir_buf[ZVP_LUT_SD_PATH_LEN];
                    snprintf(dir_buf, sizeof(dir_buf), "%c:/%s", (char)('A' + d), k_sub_dirs[s]);
                    scan_fsys_dir(dir_buf, out_items, max_items, &count, scratch);
                }
            }
        }
    }

    static const char *const k_posix_dirs[] = {
        "/setting/zvp/bundles", "/mnt/sd/ZVP/LUTS"
    };
    for (size_t i = 0u; i < sizeof(k_posix_dirs) / sizeof(k_posix_dirs[0]) && count < max_items; i++) {
        scan_posix_dir(k_posix_dirs[i], out_items, max_items, &count, scratch);
    }

    free(scratch);
    if (out_count) *out_count = count;
    zvp_logf("[lut] SD扫盘完成: found=%u", (unsigned)count);
    return 0;
}
#endif /* ZVP_FEAT_LUT */

#if ZVP_FEAT_POSE_GUIDE
static bool ends_with_ci(const char *s, const char *suffix)
{
    if (!s || !suffix) return false;
    size_t sl = strlen(s);
    size_t xl = strlen(suffix);
    if (sl < xl) return false;
    const char *p = s + sl - xl;
    for (size_t i = 0u; i < xl; ++i) {
        char a = p[i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

static bool classify_pose_filename(const char *name, uint8_t *out_fmt)
{
    if (!name || !name[0] || name[0] == '.') return false;
    if (ends_with_ci(name, ".zppose")) {
        if (out_fmt) *out_fmt = (uint8_t)ZVP_POSE_FMT_RLE;
        return true;
    }
    if (ends_with_ci(name, ".png")) {
        if (out_fmt) *out_fmt = (uint8_t)ZVP_POSE_FMT_PNG;
        return true;
    }
    if (ends_with_ci(name, ".jpg") || ends_with_ci(name, ".jpeg")) {
        if (out_fmt) *out_fmt = (uint8_t)ZVP_POSE_FMT_JPG;
        return true;
    }
    return false;
}

static void add_pose_sd_entry(zvp_pose_sd_item_t *items, uint32_t max_items,
                              uint32_t *io_count, uint32_t *io_bundles, uint32_t *io_imgs,
                              const char *name, const char *full_path, uint8_t img_fmt)
{
    if (!items || !io_count || *io_count >= max_items || !name || !full_path) return;
    bool is_bundle = (img_fmt == (uint8_t)ZVP_POSE_FMT_RLE);
    if (is_bundle && io_bundles && *io_bundles >= ZVP_POSE_MAX_SD_BUNDLES) return;
    if (!is_bundle && io_imgs && *io_imgs >= ZVP_POSE_MAX_SD_IMAGES) return;

    for (uint32_t i = 0u; i < *io_count; ++i) {
        if (strcmp(items[i].path, full_path) == 0) return;
    }
    zvp_pose_sd_item_t *dst = &items[(*io_count)++];
    memset(dst, 0, sizeof(*dst));
    snprintf(dst->name, sizeof(dst->name), "%s", name);
    snprintf(dst->path, sizeof(dst->path), "%s", full_path);
    dst->img_fmt = img_fmt;
    if (is_bundle) {
        if (io_bundles) (*io_bundles)++;
    } else {
        if (io_imgs) (*io_imgs)++;
    }
}

static void scan_pose_fsys_dir(const char *dir_path,
                               zvp_pose_sd_item_t *items, uint32_t max_items,
                               uint32_t *io_count, uint32_t *io_bundles, uint32_t *io_imgs)
{
    if (!is_fsys_drive_path(dir_path) || !s_fsys_find_first || !s_fsys_find_next ||
        *io_count >= max_items) {
        return;
    }
    uint8_t *find_info = (uint8_t *)calloc(1u, 2088u);
    if (!find_info) return;

    char pat[ZVP_POSE_PATH_LEN];
    int pn = snprintf(pat, sizeof(pat), "%s/*.*", dir_path);
    if (pn > 0 && (size_t)pn < sizeof(pat)) {
        int lfn_state = 0; /* 0=未探测, 1=支持LFN(exFAT), 2=需SFN(FAT32) */
        zvp_hal_fsys_io_lock();
        int rc = s_fsys_find_first(pat, 0x80u, find_info);
        if (rc == 0) {
            do {
                const char *fname = NULL;
                memcpy(&fname, find_info + 0u, sizeof(fname));
                uint8_t attr = find_info[38u];
                uint8_t fmt = 0u;
                if (fname && (attr & 0x10u) == 0u && classify_pose_filename(fname, &fmt)) {
                    char full[ZVP_POSE_PATH_LEN];
                    int fn = snprintf(full, sizeof(full), "%s/%s", dir_path, fname);
                    if (fn > 0 && (size_t)fn < sizeof(full)) {
                        const char *open_path = full;
                        char alt_full[ZVP_POSE_PATH_LEN];
                        alt_full[0] = '\0';
                        if (!zvp_fsys_is_valid_83_segment(fname)) {
                            char sfn[16];
                            if (zvp_fsys_extract_find_info_sfn(find_info, sfn, sizeof(sfn)) &&
                                strcmp(sfn, fname) != 0) {
                                int an = snprintf(alt_full, sizeof(alt_full), "%s/%s", dir_path, sfn);
                                if (an <= 0 || (size_t)an >= sizeof(alt_full)) {
                                    alt_full[0] = '\0';
                                }
                            }
                            if (alt_full[0] != '\0') {
                                if (lfn_state == 0 && s_fsys_open && s_fsys_close) {
                                    int fh = -1;
                                    int orc = s_fsys_open(full, &fh, 0);
                                    if (orc == ZVP_FSYS_ERR_INVALID_PATH) {
                                        lfn_state = 2;
                                    } else {
                                        if (orc == 0 && fh >= 0) {
                                            (void)s_fsys_close(fh);
                                        }
                                        lfn_state = 1;
                                    }
                                }
                                if (lfn_state == 2) {
                                    open_path = alt_full;
                                }
                            }
                        }
                        add_pose_sd_entry(items, max_items, io_count, io_bundles, io_imgs,
                                          fname, open_path, fmt);
                    }
                }
            } while (*io_count < max_items && s_fsys_find_next(find_info) == 0);
        }
        zvp_hal_fsys_io_unlock();
    }
    free(find_info);
}

static void scan_pose_posix_dir(const char *dir_path,
                                zvp_pose_sd_item_t *items, uint32_t max_items,
                                uint32_t *io_count, uint32_t *io_bundles, uint32_t *io_imgs)
{
    if (!dir_path || *io_count >= max_items) return;
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *ent;
    while (*io_count < max_items && (ent = readdir(d)) != NULL) {
        uint8_t fmt = 0u;
        if (classify_pose_filename(ent->d_name, &fmt)) {
            char full[ZVP_POSE_PATH_LEN];
            int n = snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
            if (n > 0 && (size_t)n < sizeof(full)) {
                add_pose_sd_entry(items, max_items, io_count, io_bundles, io_imgs,
                                  ent->d_name, full, fmt);
            }
        }
    }
    closedir(d);
}

int zvp_hal_scan_sd_poses(zvp_pose_sd_item_t *out_items, uint32_t max_items, uint32_t *out_count)
{
    if (out_count) *out_count = 0u;
    if (!out_items || max_items == 0u) return -EINVAL;

    resolve_fsys_syms();
    uint32_t count = 0u;
    uint32_t n_bundles = 0u;
    uint32_t n_imgs = 0u;

    if (s_fsys_mounts && s_fsys_find_first && s_fsys_find_next) {
        uint32_t drives = s_fsys_mounts();
        /* 优先扫描 A:/ZVP/POSES/，再回退 B:..Z:/ZVP/POSES/ */
        for (uint32_t d = 0u; d < 26u && count < max_items; ++d) {
            if ((drives & (1u << d)) == 0u) continue;
            char dir_buf[ZVP_POSE_PATH_LEN];
            snprintf(dir_buf, sizeof(dir_buf), "%c:/ZVP/POSES", (char)('A' + d));
            scan_pose_fsys_dir(dir_buf, out_items, max_items, &count, &n_bundles, &n_imgs);
        }
    }

    static const char *const k_posix_pose_dirs[] = {
        "/setting/zvp/poses", "/mnt/sd/ZVP/POSES"
    };
    for (size_t i = 0u; i < sizeof(k_posix_pose_dirs) / sizeof(k_posix_pose_dirs[0]) && count < max_items; ++i) {
        scan_pose_posix_dir(k_posix_pose_dirs[i], out_items, max_items, &count, &n_bundles, &n_imgs);
    }

    if (out_count) *out_count = count;
    zvp_logf("[pose] SD 扫描完成: total=%u (zppose=%u, img=%u)",
             (unsigned)count, (unsigned)n_bundles, (unsigned)n_imgs);
    return 0;
}
#endif /* ZVP_FEAT_POSE_GUIDE */

#if ZVP_FEAT_VIDEO_META || ZVP_FEAT_LIVE_PHOTO
static char vm_ascii_upper(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

static bool vm_extract_mp4_stem(const char *fname, char *out_stem, size_t cap)
{
    if (!fname || !fname[0] || fname[0] == '.' || !out_stem || cap == 0u) {
        return false;
    }
    size_t len = strlen(fname);
    if (len < 5u || len - 4u >= cap) return false;
    const char *ext = fname + len - 4u;
    if (ext[0] != '.' ||
        vm_ascii_upper(ext[1]) != 'M' ||
        vm_ascii_upper(ext[2]) != 'P' ||
        ext[3] != '4') {
        return false;
    }
    size_t slen = len - 4u;
    memcpy(out_stem, fname, slen);
    out_stem[slen] = '\0';
    return true;
}

static void vm_stem_hashes(const char *stem, uint32_t *out_h1, uint32_t *out_h2)
{
    uint32_t h1 = 2166136261u;
    uint32_t h2 = 5381u;
    for (size_t i = 0u; stem[i]; ++i) {
        uint8_t c = (uint8_t)vm_ascii_upper(stem[i]);
        h1 ^= c;
        h1 *= 16777619u;
        h2 = ((h2 << 5u) + h2) ^ c;
    }
    *out_h1 = h1;
    *out_h2 = h2;
}

static bool vm_bloom_has(const zvp_clip_baseline_t *base, const char *stem)
{
    uint32_t h1 = 0u, h2 = 0u;
    vm_stem_hashes(stem, &h1, &h2);
    uint32_t b1 = h1 & 4095u;
    uint32_t b2 = h2 & 4095u;
    return ((base->bloom[b1 >> 6u] & (1ULL << (b1 & 63u))) != 0ULL) &&
           ((base->bloom[b2 >> 6u] & (1ULL << (b2 & 63u))) != 0ULL);
}

static bool vm_stem_is_newer(const char *cand, const char *cur)
{
    if (!cand || !cand[0]) return false;
    if (!cur || !cur[0]) return true;
    size_t lc = strlen(cand);
    size_t lo = strlen(cur);
    if (lc != lo) return lc > lo;
    for (size_t i = 0u; i < lc; ++i) {
        char a = vm_ascii_upper(cand[i]);
        char b = vm_ascii_upper(cur[i]);
        if (a != b) return (uint8_t)a > (uint8_t)b;
    }
    return false;
}

void zvp_hal_m4root_baseline_mark(zvp_clip_baseline_t *base, const char *stem)
{
    if (!base || !stem || !stem[0]) return;
    uint32_t h1 = 0u, h2 = 0u;
    vm_stem_hashes(stem, &h1, &h2);
    uint32_t b1 = h1 & 4095u;
    uint32_t b2 = h2 & 4095u;
    base->bloom[b1 >> 6u] |= (1ULL << (b1 & 63u));
    base->bloom[b2 >> 6u] |= (1ULL << (b2 & 63u));
    base->count++;
    if (vm_stem_is_newer(stem, base->max_stem)) {
        snprintf(base->max_stem, sizeof(base->max_stem), "%s", stem);
    }
    base->initialized = true;
}

int zvp_hal_scan_m4root_clips(zvp_clip_baseline_t *io_base,
                              char *out_new_stem, size_t stem_cap,
                              char *out_dir, size_t dir_cap,
                              uint32_t *out_total_clips)
{
    if (out_total_clips) *out_total_clips = 0u;
    if (!io_base) return -EINVAL;

    resolve_fsys_syms();
    if (!s_fsys_mounts || !s_fsys_find_first || !s_fsys_find_next) {
        return -ENOSYS;
    }

    uint32_t drives = s_fsys_mounts();
    if (drives == 0u) return -ENODEV;

    uint8_t *find_info = (uint8_t *)calloc(1u, 2088u);
    if (!find_info) return -ENOMEM;

    bool init_only = (out_new_stem == NULL || stem_cap == 0u);
    if (init_only) {
        memset(io_base, 0, sizeof(*io_base));
    }

    uint32_t total = 0u;
    char best_new[64] = { 0 };
    char best_new_dir[64] = { 0 };
    char cur_max[64] = { 0 };
    char cur_max_dir[64] = { 0 };

    for (uint32_t d = 0u; d < 26u; ++d) {
        if ((drives & (1u << d)) == 0u) continue;
        char dir_buf[64];
        char pat[96];
        snprintf(dir_buf, sizeof(dir_buf), "%c:/PRIVATE/M4ROOT/CLIP", (char)('A' + d));
        snprintf(pat, sizeof(pat), "%s/*.*", dir_buf);

        zvp_hal_fsys_io_lock();
        memset(find_info, 0, 2088u);
        int rc = s_fsys_find_first(pat, 0x80u, find_info);
        if (rc == 0) {
            do {
                const char *fname = NULL;
                memcpy(&fname, find_info + 0u, sizeof(fname));
                uint8_t attr = find_info[38u];
                char stem[64];
                if (fname && (attr & 0x10u) == 0u &&
                    vm_extract_mp4_stem(fname, stem, sizeof(stem))) {
                    total++;
                    if (init_only) {
                        zvp_hal_m4root_baseline_mark(io_base, stem);
                    } else {
                        if (vm_stem_is_newer(stem, cur_max)) {
                            snprintf(cur_max, sizeof(cur_max), "%s", stem);
                            snprintf(cur_max_dir, sizeof(cur_max_dir), "%s", dir_buf);
                        }
                        if (!io_base->initialized || !vm_bloom_has(io_base, stem)) {
                            if (vm_stem_is_newer(stem, best_new)) {
                                snprintf(best_new, sizeof(best_new), "%s", stem);
                                snprintf(best_new_dir, sizeof(best_new_dir), "%s", dir_buf);
                            }
                        }
                    }
                }
            } while (s_fsys_find_next(find_info) == 0);
        }
        zvp_hal_fsys_io_unlock();
    }
    free(find_info);

    if (out_total_clips) *out_total_clips = total;
    if (init_only) {
        io_base->initialized = true;
        return 0;
    }

    const char *picked = NULL;
    const char *picked_dir = NULL;
    if (best_new[0] != '\0') {
        picked = best_new;
        picked_dir = best_new_dir;
    } else if (total > io_base->count && vm_stem_is_newer(cur_max, io_base->max_stem)) {
        picked = cur_max;
        picked_dir = cur_max_dir;
    }

    if (!picked) {
        return -ENOENT;
    }
    snprintf(out_new_stem, stem_cap, "%s", picked);
    if (out_dir && dir_cap > 0u) {
        snprintf(out_dir, dir_cap, "%s", picked_dir ? picked_dir : "");
    }
    return 0;
}
#endif /* ZVP_FEAT_VIDEO_META || ZVP_FEAT_LIVE_PHOTO */

#if ZVP_NEED_IMG_CODEC
/* 单句柄顺序扫描 JPEG 文件中的内嵌 FFD8FF 候选偏移，把 100+ 次 Fsys_Open 压成 1 次 */
int zvp_hal_scan_sd_jpeg_offsets(const char *path, size_t start_off,
                                 uint64_t *out_offsets, int max_offsets, int *out_count)
{
    if (out_count) *out_count = 0;
    if (!path || !path[0] || !out_offsets || max_offsets <= 0) return -EINVAL;

    uint8_t *buf = (uint8_t *)malloc(65536u + 2u);
    if (!buf) return -ENOMEM;

    int found = 0;
    size_t pos = start_off;
    size_t tail_len = 0u;
    int err = 0;

    if (is_fsys_drive_path(path)) {
        resolve_fsys_syms();
        if (!s_fsys_open || !s_fsys_read || !s_fsys_close) {
            free(buf);
            return -ENOSYS;
        }
        zvp_hal_fsys_io_lock();
        int fh = -1;
        int rc = s_fsys_open(path, &fh, 0);
        if (rc != 0 || fh < 0) {
            zvp_hal_fsys_io_unlock();
            free(buf);
            return rc ? rc : -ENOENT;
        }
        if (start_off > 0u && s_fsys_seek) {
            int64_t out_pos = 0;
            (void)s_fsys_seek(fh, (int64_t)start_off, 0, &out_pos);
        }
        while (found < max_offsets) {
            size_t got = 0u;
            while (got < 65536u) {
                size_t want = 65536u - got;
                if (want > 16384u) want = 16384u;
                int rd = s_fsys_read(fh, buf + tail_len + got, (uint32_t)want);
                if (rd < 0) {
                    err = rd;
                    break;
                }
                if (rd == 0) break;
                got += (size_t)rd;
            }
            if (got == 0u) break;
            size_t wlen = tail_len + got;
            size_t base = pos - tail_len;
            for (size_t i = 0u; i + 2u < wlen && found < max_offsets; ++i) {
                if (buf[i] == 0xFFu && buf[i + 1u] == 0xD8u && buf[i + 2u] == 0xFFu) {
                    size_t abs_off = base + i;
                    if (abs_off > 0u) {
                        out_offsets[found++] = (uint64_t)abs_off;
                    }
                }
            }
            if (err != 0) break;
            tail_len = wlen >= 2u ? 2u : wlen;
            if (tail_len > 0u) memmove(buf, buf + wlen - tail_len, tail_len);
            pos += got;
            if (got < 65536u) break;
        }
        (void)s_fsys_close(fh);
        zvp_hal_fsys_io_unlock();
    } else {
        int fd = open(path, O_RDONLY);
        if (fd < 0) {
            free(buf);
            return -(errno > 0 ? errno : ENOENT);
        }
        if (start_off > 0u) (void)lseek(fd, (off_t)start_off, SEEK_SET);
        while (found < max_offsets) {
            ssize_t n = read(fd, buf + tail_len, 65536u);
            if (n < 0) {
                if (errno == EINTR) continue;
                err = -(errno > 0 ? errno : EIO);
                break;
            }
            if (n == 0) break;
            size_t got = (size_t)n;
            size_t wlen = tail_len + got;
            size_t base = pos - tail_len;
            for (size_t i = 0u; i + 2u < wlen && found < max_offsets; ++i) {
                if (buf[i] == 0xFFu && buf[i + 1u] == 0xD8u && buf[i + 2u] == 0xFFu) {
                    size_t abs_off = base + i;
                    if (abs_off > 0u) {
                        out_offsets[found++] = (uint64_t)abs_off;
                    }
                }
            }
            tail_len = wlen >= 2u ? 2u : wlen;
            if (tail_len > 0u) memmove(buf, buf + wlen - tail_len, tail_len);
            pos += got;
        }
        close(fd);
    }

    free(buf);
    if (out_count) *out_count = found;
    return err;
}
#endif /* ZVP_NEED_IMG_CODEC */

typedef int (*zvp_fn_osal_snd_sync_direct_t)(uint32_t msg_id, void *msg);
static zvp_fn_osal_snd_sync_direct_t s_osal_snd_sync_raw = NULL;

static zvp_fn_osal_snd_sync_direct_t resolve_osal_snd_sync_raw(void)
{
    zvp_fn_osal_snd_sync_direct_t fn = __atomic_load_n(&s_osal_snd_sync_raw, __ATOMIC_ACQUIRE);
    if (fn) {
        return fn;
    }
    fn = (zvp_fn_osal_snd_sync_direct_t)dlsym(RTLD_NEXT, "osal_snd_sync_direct");
    if (!fn) {
        void *h = dlopen("libosal_uipc.so", RTLD_LAZY | RTLD_NOLOAD);
        if (!h) {
            h = dlopen("/usr/lib/libosal_uipc.so", RTLD_LAZY | RTLD_NOLOAD);
        }
        if (h) {
            fn = (zvp_fn_osal_snd_sync_direct_t)dlsym(h, "osal_snd_sync_direct");
        }
    }
    if (fn) {
        __atomic_store_n(&s_osal_snd_sync_raw, fn, __ATOMIC_RELEASE);
    }
    return fn;
}

int zvp_hal_get_camera_rtc(uint32_t *out_ymd, uint8_t *out_hour, uint8_t *out_min,
                           uint8_t *out_sec, int16_t *out_tz_min, uint16_t *out_status)
{
    zvp_fn_osal_snd_sync_direct_t fn = resolve_osal_snd_sync_raw();
    if (!fn) {
        return -ENOSYS;
    }
    uint8_t pkt[0x2cu];
    memset(pkt, 0, sizeof(pkt));
    uint32_t pkt_sz = (uint32_t)sizeof(pkt);
    uint16_t sub_cmd = 2u; /* osal_get_date */
    memcpy(pkt + 0x00u, &pkt_sz, sizeof(pkt_sz));
    memcpy(pkt + 0x10u, &sub_cmd, sizeof(sub_cmd));

    int rc = fn(0x0090013du, pkt);
    if (rc != 0) {
        return rc;
    }
    int16_t err = 0;
    uint16_t year = 0u;
    uint16_t st = 0u;
    int16_t tz_min = 0;
    memcpy(&err, pkt + 0x12u, sizeof(err));
    if (err != 0) {
        return (int)err;
    }
    memcpy(&year, pkt + 0x14u, sizeof(year));
    uint8_t mon = pkt[0x16u];
    uint8_t day = pkt[0x17u];
    uint8_t hour = pkt[0x18u];
    uint8_t min = pkt[0x19u];
    uint8_t sec = pkt[0x1au];
    memcpy(&st, pkt + 0x1eu, sizeof(st));
    memcpy(&tz_min, pkt + 0x20u, sizeof(tz_min));
    if (year < 2000u || year > 2099u || mon < 1u || mon > 12u || day < 1u || day > 31u) {
        return -EINVAL;
    }
    if (out_ymd)    *out_ymd    = (uint32_t)year * 10000u + (uint32_t)mon * 100u + (uint32_t)day;
    if (out_hour)   *out_hour   = hour;
    if (out_min)    *out_min    = min;
    if (out_sec)    *out_sec    = sec;
    if (out_tz_min) *out_tz_min = tz_min;
    if (out_status) *out_status = st;
    return 0;
}

static int dcim_find_first_any(const char *dir_path, uint8_t *find_info)
{
    static const char *const k_globs[] = { "*.*", "*" };
    for (size_t g = 0u; g < sizeof(k_globs) / sizeof(k_globs[0]); ++g) {
        char pat[96];
        int pn = snprintf(pat, sizeof(pat), "%s/%s", dir_path, k_globs[g]);
        if (pn <= 0 || (size_t)pn >= sizeof(pat)) continue;
        memset(find_info, 0, 2088u);
        if (s_fsys_find_first(pat, 0x80u, find_info) == 0) {
            return 0;
        }
    }
    return -1;
}

static uint32_t dcim_decode_fat_ymd(uint16_t d)
{
    uint32_t y   = 1980u + ((uint32_t)(d >> 9) & 0x7Fu);
    uint32_t m   = ((uint32_t)(d >> 5) & 0x0Fu);
    uint32_t day = (uint32_t)(d & 0x1Fu);
    if (y < 2000u || y > 2099u || m < 1u || m > 12u || day < 1u || day > 31u) {
        return 0u;
    }
    return y * 10000u + m * 100u + day;
}

static size_t dcim_photo_stem_len(const char *fname)
{
    if (!fname) return 0u;
    size_t n = strlen(fname);
    if (n < 5u) return 0u;
    size_t dot = 0u;
    for (size_t i = n; i > 0u; --i) {
        if (fname[i - 1u] == '.') {
            dot = i - 1u;
            break;
        }
    }
    if (dot == 0u || dot + 1u >= n) return 0u;
    const char *ext = fname + dot + 1u;
    size_t elen = n - dot - 1u;
    if (elen == 3u) {
        char e0 = (ext[0] >= 'a' && ext[0] <= 'z') ? (char)(ext[0] - 32) : ext[0];
        char e1 = (ext[1] >= 'a' && ext[1] <= 'z') ? (char)(ext[1] - 32) : ext[1];
        char e2 = (ext[2] >= 'a' && ext[2] <= 'z') ? (char)(ext[2] - 32) : ext[2];
        if ((e0 == 'J' && e1 == 'P' && e2 == 'G') ||
            (e0 == 'A' && e1 == 'R' && e2 == 'W')) {
            return dot;
        }
    } else if (elen == 4u) {
        char e0 = (ext[0] >= 'a' && ext[0] <= 'z') ? (char)(ext[0] - 32) : ext[0];
        char e1 = (ext[1] >= 'a' && ext[1] <= 'z') ? (char)(ext[1] - 32) : ext[1];
        char e2 = (ext[2] >= 'a' && ext[2] <= 'z') ? (char)(ext[2] - 32) : ext[2];
        char e3 = (ext[3] >= 'a' && ext[3] <= 'z') ? (char)(ext[3] - 32) : ext[3];
        if (e0 == 'J' && e1 == 'P' && e2 == 'E' && e3 == 'G') {
            return dot;
        }
    }
    return 0u;
}

static uint32_t dcim_stem_hash(const char *subdir, const char *fname, size_t stem_len)
{
    uint32_t h = 2166136261u;
    if (subdir) {
        for (const char *p = subdir; *p; ++p) {
            unsigned char c = (unsigned char)*p;
            if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 32u);
            h ^= c;
            h *= 16777619u;
        }
    }
    h ^= (uint32_t)'/';
    h *= 16777619u;
    for (size_t i = 0u; i < stem_len; ++i) {
        unsigned char c = (unsigned char)fname[i];
        if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 32u);
        h ^= c;
        h *= 16777619u;
    }
    return h ? h : 1u;
}

int zvp_hal_count_dcim_day(uint32_t target_ymd, uint32_t *out_ymd, uint32_t *out_count,
                           uint32_t *out_dirs, uint32_t *out_files)
{
    if (out_ymd)   *out_ymd   = (target_ymd >= 20000101u) ? target_ymd : 0u;
    if (out_count) *out_count = 0u;
    if (out_dirs)  *out_dirs  = 0u;
    if (out_files) *out_files = 0u;

    zvp_hal_fsys_io_lock();
    resolve_fsys_syms();
    if (!s_fsys_mounts || !s_fsys_find_first || !s_fsys_find_next) {
        zvp_hal_fsys_io_unlock();
        return -ENOSYS;
    }
    uint32_t drives = s_fsys_mounts();
    if (drives == 0u) {
        zvp_hal_fsys_io_unlock();
        return -ENODEV;
    }

    enum { k_max_stems = 4096u, k_max_subdirs = 64u, k_max_files = 16000u };
    uint8_t *fi_dir = (uint8_t *)calloc(1u, 2088u);
    uint8_t *fi_file = (uint8_t *)calloc(1u, 2088u);
    uint32_t *hashes = (uint32_t *)malloc(k_max_stems * sizeof(uint32_t));
    if (!fi_dir || !fi_file || !hashes) {
        free(fi_dir);
        free(fi_file);
        free(hashes);
        zvp_hal_fsys_io_unlock();
        return -ENOMEM;
    }

    uint32_t best_ymd = (target_ymd >= 20000101u) ? target_ymd : 0u;
    uint32_t hash_cnt = 0u;
    uint32_t unique_cnt = 0u;
    uint32_t total_dirs = 0u;
    uint32_t total_files = 0u;
    bool has_ext = (drives & ~ZVP_FSYS_DRIVE_B_BIT) != 0u;

    for (uint32_t d = 0u; d < 26u && total_files < k_max_files; ++d) {
        if ((drives & (1u << d)) == 0u) continue;
        if (has_ext && d == 1u) continue;
        if (!has_ext && d != 1u) continue;

        char dcim_root[24];
        snprintf(dcim_root, sizeof(dcim_root), "%c:/DCIM", (char)('A' + d));
        char sub_dirs[k_max_subdirs][32];
        uint32_t sub_cnt = 0u;
        if (dcim_find_first_any(dcim_root, fi_dir) == 0) {
            do {
                const char *sname = NULL;
                memcpy(&sname, fi_dir, sizeof(sname));
                uint8_t fattr = fi_dir[38u];
                if (!sname || !sname[0] || strcmp(sname, ".") == 0 || strcmp(sname, "..") == 0) {
                    continue;
                }
                if ((fattr & 0x10u) == 0u) continue;
                if (sub_cnt < k_max_subdirs) {
                    snprintf(sub_dirs[sub_cnt], sizeof(sub_dirs[sub_cnt]), "%s", sname);
                    sub_cnt++;
                }
            } while (s_fsys_find_next(fi_dir) == 0);
        }
        total_dirs += sub_cnt;

        for (uint32_t s = 0u; s < sub_cnt && total_files < k_max_files; ++s) {
            char folder_path[64];
            snprintf(folder_path, sizeof(folder_path), "%s/%s", dcim_root, sub_dirs[s]);
            if (dcim_find_first_any(folder_path, fi_file) != 0) {
                continue;
            }
            do {
                const char *fname = NULL;
                memcpy(&fname, fi_file, sizeof(fname));
                uint8_t fattr = fi_file[38u];
                if (!fname || !fname[0] || strcmp(fname, ".") == 0 || strcmp(fname, "..") == 0) {
                    continue;
                }
                if ((fattr & (0x10u | 0x08u)) != 0u) continue;
                uint64_t fsz = 0u;
                memcpy(&fsz, fi_file + 8u, sizeof(fsz));
                if (fsz == 0u) continue;
                size_t slen = dcim_photo_stem_len(fname);
                if (slen == 0u) continue;

                total_files++;
                uint16_t c_date = 0u, m_date = 0u;
                memcpy(&c_date, fi_file + 16u, sizeof(c_date));
                memcpy(&m_date, fi_file + 20u, sizeof(m_date));
                uint32_t fymd = dcim_decode_fat_ymd(m_date);
                if (fymd == 0u) fymd = dcim_decode_fat_ymd(c_date);
                if (fymd == 0u) continue;

                if (target_ymd >= 20000101u) {
                    if (fymd != target_ymd) continue;
                } else {
                    if (fymd < best_ymd) continue;
                    if (fymd > best_ymd) {
                        best_ymd = fymd;
                        hash_cnt = 0u;
                        unique_cnt = 0u;
                    }
                }

                uint32_t h = dcim_stem_hash(sub_dirs[s], fname, slen);
                bool dup = false;
                for (uint32_t k = 0u; k < hash_cnt; ++k) {
                    if (hashes[k] == h) {
                        dup = true;
                        break;
                    }
                }
                if (!dup) {
                    if (hash_cnt < k_max_stems) {
                        hashes[hash_cnt++] = h;
                    }
                    unique_cnt++;
                }
            } while (total_files < k_max_files && s_fsys_find_next(fi_file) == 0);
        }
    }

    free(fi_dir);
    free(fi_file);
    free(hashes);
    zvp_hal_fsys_io_unlock();

    if (out_ymd)   *out_ymd   = best_ymd;
    if (out_count) *out_count = unique_cnt;
    if (out_dirs)  *out_dirs  = total_dirs;
    if (out_files) *out_files = total_files;
    return 0;
}
#if ZVP_FEAT_LIVE_PHOTO
int zvp_hal_get_sd_file_size(const char *path, uint64_t *out_size)
{
    if (out_size) *out_size = 0u;
    if (!path || !path[0] || !out_size) return -EINVAL;
    if (is_fsys_drive_path(path)) {
        resolve_fsys_syms();
        if (!s_fsys_open || !s_fsys_seek || !s_fsys_close) {
            return -ENOSYS;
        }
        zvp_hal_fsys_io_lock();
        int fh = -1;
        int rc = s_fsys_open(path, &fh, 0);
        if (rc != 0 || fh < 0) {
            zvp_hal_fsys_io_unlock();
            return rc ? rc : -ENOENT;
        }
        int64_t end_pos = 0;
        int src = s_fsys_seek(fh, 0, 2 /* SEEK_END */, &end_pos);
        (void)s_fsys_close(fh);
        zvp_hal_fsys_io_unlock();
        if (src != 0 || end_pos < 0) {
            return src ? src : -EIO;
        }
        *out_size = (uint64_t)end_pos;
        return 0;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return -(errno > 0 ? errno : ENOENT);
    }
    off_t end_pos = lseek(fd, 0, SEEK_END);
    int saved = errno;
    close(fd);
    if (end_pos < 0) {
        return -(saved > 0 ? saved : EIO);
    }
    *out_size = (uint64_t)end_pos;
    return 0;
}

int zvp_hal_remove_sd_file(const char *path)
{
    if (!path || !path[0]) return -EINVAL;
    if (is_fsys_drive_path(path)) {
        resolve_fsys_syms();
        if (!s_fsys_remove) return -ENOSYS;
        zvp_hal_fsys_io_lock();
        int rc = s_fsys_remove(path);
        zvp_hal_fsys_io_unlock();
        return rc;
    }
    return zvp_hal_remove_file(path);
}

int zvp_hal_write_motion_photo_sd(const char *parent_dir, const char *dir,
                                  const char *out_path,
                                  const void *hdr_buf, size_t hdr_len,
                                  const char *src_mp4, uint64_t expected_mp4_size,
                                  uint64_t *out_total_size)
{
    if (out_total_size) *out_total_size = 0u;
    if (!out_path || !out_path[0] || !hdr_buf || hdr_len == 0u ||
        !src_mp4 || !src_mp4[0] || expected_mp4_size == 0u) {
        return -EINVAL;
    }
    uint8_t *chunk = (uint8_t *)malloc(65536u);
    if (!chunk) return -ENOMEM;

    int err = 0;
    uint64_t copied = 0u;

    if (is_fsys_drive_path(out_path) || is_fsys_drive_path(src_mp4)) {
        resolve_fsys_syms();
        if (!s_fsys_open || !s_fsys_read || !s_fsys_write || !s_fsys_close) {
            free(chunk);
            return -ENOSYS;
        }
        zvp_hal_fsys_io_lock();
        if (parent_dir && parent_dir[0] && s_fsys_mkdir) {
            (void)s_fsys_mkdir(parent_dir);
        }
        if (dir && dir[0] && s_fsys_mkdir) {
            const char *slash = strrchr(dir, '/');
            if (slash && slash > dir + 2) {
                char parent[128];
                size_t plen = (size_t)(slash - dir);
                if (plen < sizeof(parent)) {
                    memcpy(parent, dir, plen);
                    parent[plen] = '\0';
                    (void)s_fsys_mkdir(parent);
                }
            }
            (void)s_fsys_mkdir(dir);
        }
        int rfh = -1;
        int orc = s_fsys_open(src_mp4, &rfh, 0);
        if (orc != 0 || rfh < 0) {
            zvp_hal_fsys_io_unlock();
            free(chunk);
            return orc ? orc : -ENOENT;
        }
        int wfh = -1;
        int wrc = s_fsys_open(out_path, &wfh, 6);
        if (wrc != 0 || wfh < 0) {
            (void)s_fsys_close(rfh);
            zvp_hal_fsys_io_unlock();
            free(chunk);
            return wrc ? wrc : -EIO;
        }
        err = fsys_write_buf(wfh, hdr_buf, hdr_len);
        while (err == 0) {
            size_t got = 0u;
            while (got < 65536u) {
                size_t want = 65536u - got;
                if (want > 16384u) want = 16384u;
                int rd = s_fsys_read(rfh, chunk + got, (uint32_t)want);
                if (rd < 0) {
                    err = rd;
                    break;
                }
                if (rd == 0) break;
                got += (size_t)rd;
            }
            if (got == 0u) break;
            err = fsys_write_buf(wfh, chunk, got);
            if (err == 0) copied += (uint64_t)got;
            if (got < 65536u) break;
        }
        int crc_w = s_fsys_close(wfh);
        (void)s_fsys_close(rfh);
        if (err == 0 && crc_w != 0) err = crc_w;
        if (err == 0 && copied != expected_mp4_size) err = -EIO;
        if (err != 0 && s_fsys_remove) {
            (void)s_fsys_remove(out_path);
        }
        zvp_hal_fsys_io_unlock();
    } else {
        if (parent_dir && parent_dir[0]) {
            (void)mkdir(parent_dir, 0755);
        }
        if (dir && dir[0]) {
            if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
                free(chunk);
                return -(errno > 0 ? errno : EIO);
            }
        }
        int rfd = open(src_mp4, O_RDONLY);
        if (rfd < 0) {
            free(chunk);
            return -(errno > 0 ? errno : ENOENT);
        }
        int wfd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (wfd < 0) {
            close(rfd);
            free(chunk);
            return -(errno > 0 ? errno : EIO);
        }
        err = posix_write_buf(wfd, hdr_buf, hdr_len);
        while (err == 0) {
            ssize_t n = read(rfd, chunk, 65536u);
            if (n < 0) {
                if (errno == EINTR) continue;
                err = -(errno > 0 ? errno : EIO);
                break;
            }
            if (n == 0) break;
            err = posix_write_buf(wfd, chunk, (size_t)n);
            if (err == 0) copied += (uint64_t)n;
        }
        if (err == 0 && fsync(wfd) != 0) err = -(errno > 0 ? errno : EIO);
        if (close(wfd) != 0 && err == 0) err = -(errno > 0 ? errno : EIO);
        close(rfd);
        if (err == 0 && copied != expected_mp4_size) err = -EIO;
        if (err != 0) {
            (void)unlink(out_path);
        }
    }

    free(chunk);
    if (err != 0) return err;

    uint64_t final_sz = 0u;
    int s_rc = zvp_hal_get_sd_file_size(out_path, &final_sz);
    if (s_rc != 0 || final_sz != (uint64_t)hdr_len + expected_mp4_size) {
        (void)zvp_hal_remove_sd_file(out_path);
        return s_rc ? s_rc : -EIO;
    }
    if (out_total_size) *out_total_size = final_sz;
    return 0;
}
#endif /* ZVP_FEAT_LIVE_PHOTO */
