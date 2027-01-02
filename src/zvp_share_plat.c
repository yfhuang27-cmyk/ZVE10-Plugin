#define _GNU_SOURCE
#include "zvp_runtime.h"
#include "hal/zvp_hal.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <pthread.h>
#include "zvp_pb_focus.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

__asm__(".symver dlsym, dlsym@GLIBC_2.4");

#ifndef SIOCGIFADDR
#define SIOCGIFADDR 0x8915
#endif

#define ZVP_SHARE_RUN_DIR       "/tmp/zvp_net"
#define ZVP_SHARE_WPA_RUN_DIR   "/tmp/zvp_net/run"
#define ZVP_SHARE_WPA_CONF      "/tmp/zvp_net/wpa.conf"
#define ZVP_SHARE_WPA_LOG       "/tmp/zvp_net/wpa.log"
#define ZVP_SHARE_DHCPD_CONF    "/tmp/zvp_net/dhcpd.conf"
#define ZVP_SHARE_DHCPD_LEASES  "/tmp/zvp_net/dhcpd.leases"
#define ZVP_SHARE_DHCPD_PID     "/tmp/zvp_net/dhcpd.pid"
#define ZVP_SHARE_DHCPD_LOG     "/tmp/zvp_net/dhcpd.log"
#define ZVP_SHARE_PUMP_LOG      "/tmp/zvp_net/pump.log"
#define ZVP_SHARE_INI_DIR       "/setting/zvc"

/* libWlanResource.so 导出 C++ 符号 */
typedef int (*fn_init_wlan_t)(void);
typedef int (*fn_start_wlan_t)(bool mfg_mode, uint8_t pwr_mode, uint8_t flag);
typedef int (*fn_stop_wlan_t)(bool test_mode);
typedef int (*fn_port_start_bcm_t)(void);
typedef int (*fn_port_stop_bcm_t)(void);
typedef int (*fn_load_drv_bcm_t)(bool mfg_mode, uint8_t pwr_mode, uint8_t flag);
typedef int (*fn_unload_drv_bcm_t)(void);
typedef int (*fn_get_bcmdhd_args_t)(uint8_t pwr_mode, char *out_buf, bool mfg_mode, char flag4, uint8_t flag5);

/* libInfraFsys.so 导出符号 */
typedef uint32_t (*fn_fsys_mounts_t)(void);
typedef int      (*fn_fsys_find_first_t)(const char *pattern, uint32_t attr_mask, void *find_info);
typedef int      (*fn_fsys_find_next_t)(void *find_info);
typedef int      (*fn_fsys_stat_t)(const char *path, void *stat32);
typedef int      (*fn_fsys_open_t)(const char *path, int *out_fh, uint32_t mode);
typedef int      (*fn_fsys_read_t)(int fh, void *buf, uint32_t size);
typedef int      (*fn_fsys_seek_t)(int fh, int64_t offset, int whence, int64_t *out_pos);
typedef int      (*fn_fsys_close_t)(int fh);

/* libObj.so 导出 UpmWrapper 自动节电抑制接口 */
typedef int (*fn_upm_gen_id_t)(uint32_t owner_id, uint32_t *out_id);
typedef int (*fn_upm_rel_id_t)(uint32_t id);
typedef int (*fn_upm_set_dis_apo_t)(uint32_t id);
typedef int (*fn_upm_clr_dis_apo_t)(uint32_t id);

static pthread_mutex_t s_ctl_lock  = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t s_wifi_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t s_upm_lock  = PTHREAD_MUTEX_INITIALIZER;

static pid_t s_wpa_pid = -1;
static pid_t s_dhcpd_pid = -1;
static bool  s_started_by_us = false;
static bool  s_hw_owned_by_us = false;
static bool  s_pump_started = false;

static uint32_t      s_upm_apo_id = 0u;
static bool          s_upm_apo_disabled = false;
static volatile bool s_upm_need_release_on_resume = false;

static pthread_t s_worker_tid;
static bool s_worker_active = false;
static volatile bool s_worker_running = false;
static volatile bool s_worker_cancel = false;

static void share_upm_acquire_no_sleep(void)
{
    pthread_mutex_lock(&s_upm_lock);
    __atomic_store_n(&s_upm_need_release_on_resume, false, __ATOMIC_RELEASE);
    if (s_upm_apo_disabled) {
        pthread_mutex_unlock(&s_upm_lock);
        return;
    }
    fn_upm_gen_id_t fn_gen = (fn_upm_gen_id_t)dlsym(RTLD_DEFAULT, "_ZN10UpmWrapper10GenerateIdEjPj");
    fn_upm_set_dis_apo_t fn_set = (fn_upm_set_dis_apo_t)dlsym(RTLD_DEFAULT, "_ZN10UpmWrapper22SetDisableAutoPowerOffEj");
    if (!fn_gen || !fn_set) {
        zvp_logf("[share] UPM symbols missing gen=%p set=%p", (void *)fn_gen, (void *)fn_set);
        pthread_mutex_unlock(&s_upm_lock);
        return;
    }
    if (s_upm_apo_id == 0u) {
        uint32_t id = 0u;
        int grc = fn_gen(0x13eu, &id);
        zvp_logf("[share] UpmWrapper::GenerateId(0x13e) rc=%d id=0x%x", grc, (unsigned)id);
        if (grc != 0 || id == 0u) {
            pthread_mutex_unlock(&s_upm_lock);
            return;
        }
        s_upm_apo_id = id;
    }
    int src = fn_set(s_upm_apo_id);
    if (src == 0) {
        s_upm_apo_disabled = true;
    }
    zvp_logf("[share] UpmWrapper::SetDisableAutoPowerOff(0x%x) rc=%d", (unsigned)s_upm_apo_id, src);
    pthread_mutex_unlock(&s_upm_lock);
}

static void share_upm_release_no_sleep(bool defer_if_quiescing)
{
    pthread_mutex_lock(&s_upm_lock);
    if (s_upm_apo_id == 0u) {
        s_upm_apo_disabled = false;
        __atomic_store_n(&s_upm_need_release_on_resume, false, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&s_upm_lock);
        return;
    }
    if (defer_if_quiescing) {
        /* 休眠钩子线程严禁向 UPM 邮箱发同步 IPC 以防死锁，改为唤醒后首帧释放 */
        __atomic_store_n(&s_upm_need_release_on_resume, true, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&s_upm_lock);
        return;
    }
    uint32_t id = s_upm_apo_id;
    bool was_dis = s_upm_apo_disabled;
    s_upm_apo_disabled = false;
    s_upm_apo_id = 0u;
    __atomic_store_n(&s_upm_need_release_on_resume, false, __ATOMIC_RELEASE);
    fn_upm_clr_dis_apo_t fn_clr = (fn_upm_clr_dis_apo_t)dlsym(RTLD_DEFAULT, "_ZN10UpmWrapper24ClearDisableAutoPowerOffEj");
    fn_upm_rel_id_t fn_rel = (fn_upm_rel_id_t)dlsym(RTLD_DEFAULT, "_ZN10UpmWrapper9ReleaseIdEj");
    int crc = (was_dis && fn_clr) ? fn_clr(id) : 0;
    int rrc = fn_rel ? fn_rel(id) : 0;
    zvp_logf("[share] UpmWrapper release id=0x%x clr_rc=%d rel_rc=%d", (unsigned)id, crc, rrc);
    pthread_mutex_unlock(&s_upm_lock);
}

static fn_fsys_mounts_t     s_fs_mounts = NULL;
static fn_fsys_find_first_t s_fs_first  = NULL;
static fn_fsys_find_next_t  s_fs_next   = NULL;
static fn_fsys_stat_t       s_fs_stat   = NULL;
static fn_fsys_open_t       s_fs_open   = NULL;
static fn_fsys_read_t       s_fs_read   = NULL;
static fn_fsys_seek_t       s_fs_seek   = NULL;
static fn_fsys_close_t      s_fs_close  = NULL;

static void resolve_fsys(void)
{
    if (!s_fs_mounts) s_fs_mounts = (fn_fsys_mounts_t)dlsym(RTLD_DEFAULT, "Fsys_GetMountDrives");
    if (!s_fs_first)  s_fs_first  = (fn_fsys_find_first_t)dlsym(RTLD_DEFAULT, "Fsys_FindFirst");
    if (!s_fs_next)   s_fs_next   = (fn_fsys_find_next_t)dlsym(RTLD_DEFAULT, "Fsys_FindNext");
    if (!s_fs_stat)   s_fs_stat   = (fn_fsys_stat_t)dlsym(RTLD_DEFAULT, "Fsys_Stat");
    if (!s_fs_open)   s_fs_open   = (fn_fsys_open_t)dlsym(RTLD_DEFAULT, "Fsys_Open");
    if (!s_fs_read)   s_fs_read   = (fn_fsys_read_t)dlsym(RTLD_DEFAULT, "Fsys_Read");
    if (!s_fs_seek)   s_fs_seek   = (fn_fsys_seek_t)dlsym(RTLD_DEFAULT, "Fsys_Seek");
    if (!s_fs_close)  s_fs_close  = (fn_fsys_close_t)dlsym(RTLD_DEFAULT, "Fsys_Close");
}

static void share_plat_log(const char *msg)
{
    if (msg) zvp_logf("%s", msg);
}

static const char *find_bin_path(const char *const *cands, size_t n)
{
    for (size_t i = 0u; i < n; ++i) {
        if (access(cands[i], X_OK) == 0) return cands[i];
    }
    return NULL;
}

static const char *bin_ifconfig(void)
{
    static const char *const k[] = { "/sbin/ifconfig", "/usr/sbin/ifconfig", "/bin/ifconfig", "/usr/bin/ifconfig" };
    return find_bin_path(k, sizeof(k) / sizeof(k[0]));
}

static const char *bin_wpa(void)
{
    static const char *const k[] = { "/usr/sbin/wpa_supplicant", "/usr/bin/wpa_supplicant", "/sbin/wpa_supplicant" };
    return find_bin_path(k, sizeof(k) / sizeof(k[0]));
}

static const char *bin_dhcpd(void)
{
    static const char *const k[] = { "/usr/sbin/dhcpd", "/usr/bin/dhcpd", "/sbin/dhcpd" };
    return find_bin_path(k, sizeof(k) / sizeof(k[0]));
}

static const char *bin_pump(void)
{
    static const char *const k[] = { "/sbin/pump", "/usr/sbin/pump", "/usr/bin/pump" };
    return find_bin_path(k, sizeof(k) / sizeof(k[0]));
}

static int ensure_dir_p(const char *path, mode_t mode)
{
    DIR *d = opendir(path);
    if (d) {
        closedir(d);
        return 0;
    }
    return (mkdir(path, mode) == 0 || errno == EEXIST) ? 0 : -1;
}

static int write_text_file(const char *path, const char *content, size_t len)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -errno;
    size_t off = 0u;
    while (off < len) {
        ssize_t wr = write(fd, content + off, len - off);
        if (wr < 0) {
            if (errno == EINTR) continue;
            int e = -errno;
            close(fd);
            return e;
        }
        off += (size_t)wr;
    }
    close(fd);
    return 0;
}

static void log_file_tail(const char *tag, const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    char buf[512];
    off_t sz = lseek(fd, 0, SEEK_END);
    if (sz > 0) {
        off_t start = (sz > (off_t)(sizeof(buf) - 1u)) ? (sz - (off_t)(sizeof(buf) - 1u)) : 0;
        lseek(fd, start, SEEK_SET);
        ssize_t n = read(fd, buf, sizeof(buf) - 1u);
        if (n > 0) {
            buf[n] = '\0';
            zvp_logf("[share] %s tail:\n%s", tag, buf);
        }
    }
    close(fd);
}

struct zvp_linux_dirent64 {
    uint64_t d_ino;
    int64_t  d_off;
    uint16_t d_reclen;
    uint8_t  d_type;
    char     d_name[];
};

static void close_inherited_fds_async_safe(void)
{
#if defined(__linux__) && defined(SYS_getdents64)
    int dir_fd = open("/proc/self/fd", O_RDONLY | O_DIRECTORY);
    if (dir_fd >= 0) {
        char buf[1024];
        for (;;) {
            long nread = syscall(SYS_getdents64, dir_fd, buf, (long)sizeof(buf));
            if (nread <= 0) break;
            long pos = 0;
            while (pos < nread) {
                const struct zvp_linux_dirent64 *d = (const struct zvp_linux_dirent64 *)(buf + pos);
                if (d->d_reclen == 0u) break;
                const char *p = d->d_name;
                if (p[0] >= '0' && p[0] <= '9') {
                    int fd = 0;
                    bool ok = true;
                    while (*p) {
                        if (*p < '0' || *p > '9') {
                            ok = false;
                            break;
                        }
                        fd = fd * 10 + (*p - '0');
                        ++p;
                    }
                    if (ok && fd > STDERR_FILENO && fd != dir_fd) {
                        (void)close(fd);
                    }
                }
                pos += (long)d->d_reclen;
            }
        }
        (void)close(dir_fd);
        return;
    }
#endif
    for (int fd = STDERR_FILENO + 1; fd < 256; ++fd) {
        (void)close(fd);
    }
}

static int spawn_bg_process(const char *const argv[], const char *log_path, pid_t *out_pid)
{
    if (!argv || !argv[0] || !out_pid) return -EINVAL;
    pid_t pid = fork();
    if (pid < 0) {
        return -errno;
    }
    if (pid == 0) {
        (void)setsid();
        int fd = open(log_path ? log_path : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            if (fd > STDERR_FILENO) close(fd);
        }
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        close_inherited_fds_async_safe();
        execv(argv[0], (char *const *)argv);
        _exit(127);
    }
    *out_pid = pid;
    return 0;
}

static bool is_pid_alive(pid_t pid)
{
    if (pid <= 1) return false;
    int st = 0;
    pid_t w = waitpid(pid, &st, WNOHANG);
    if (w == pid) return false;
    if (w == 0) return true;
    /* w < 0 (例如 ECHILD: SIGCHLD 被设为 SIG_IGN 自动回收)，用 kill(pid, 0) 判断 */
    return (kill(pid, 0) == 0 || errno == EPERM);
}

static int run_cmd_wait(const char *const argv[], const char *log_path, int timeout_ms)
{
    pid_t pid = -1;
    int rc = spawn_bg_process(argv, log_path, &pid);
    if (rc != 0) return rc;

    int elapsed = 0;
    int status = 0;
    while (elapsed < timeout_ms) {
        if (__atomic_load_n(&s_worker_cancel, __ATOMIC_ACQUIRE)) {
            (void)kill(pid, SIGTERM);
            usleep(100000);
            if (is_pid_alive(pid)) {
                (void)kill(pid, SIGKILL);
                (void)waitpid(pid, &status, WNOHANG);
            }
            return -ECANCELED;
        }
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid) {
            if (WIFEXITED(status)) return WEXITSTATUS(status);
            return -ECHILD;
        }
        if (w < 0) {
            if (errno == ECHILD) {
                /* 被父进程 SIG_IGN 自动回收：轮询 kill(0) 直至子进程结束 */
                if (kill(pid, 0) != 0 && errno == ESRCH) {
                    return 0;
                }
            } else {
                return -errno;
            }
        }
        int step_ms = (elapsed < 50) ? 10 : 50;
        usleep((useconds_t)(step_ms * 1000));
        elapsed += step_ms;
    }
    (void)kill(pid, SIGKILL);
    (void)waitpid(pid, &status, 0);
    return -ETIMEDOUT;
}

static void kill_managed_pid_ex(pid_t *p_pid, const char *name, int max_wait_steps)
{
    if (!p_pid || *p_pid <= 1) return;
    pid_t pid = *p_pid;
    *p_pid = -1;
    if (!is_pid_alive(pid)) {
        return;
    }
    (void)kill(pid, SIGTERM);
    for (int i = 0; i < max_wait_steps; ++i) {
        usleep(50000);
        if (!is_pid_alive(pid)) {
            zvp_logf("[share] %s (pid=%d) stopped cleanly", name, (int)pid);
            return;
        }
    }
    (void)kill(pid, SIGKILL);
    (void)waitpid(pid, NULL, WNOHANG);
    zvp_logf("[share] %s (pid=%d) force killed", name, (int)pid);
}

static void kill_managed_pid(pid_t *p_pid, const char *name)
{
    kill_managed_pid_ex(p_pid, name, 12);
}

static void kill_stray_pump_daemons(int max_wait_steps)
{
    DIR *d = opendir("/proc");
    if (!d) return;

    pid_t self_pid = getpid();
    pid_t pids[8];
    int count = 0;
    struct dirent *ent = NULL;
    while ((ent = readdir(d)) != NULL && count < 8) {
        if (ent->d_name[0] < '0' || ent->d_name[0] > '9') continue;
        pid_t pid = (pid_t)atoi(ent->d_name);
        if (pid <= 1 || pid == self_pid) continue;

        char comm_path[64];
        snprintf(comm_path, sizeof(comm_path), "/proc/%d/comm", (int)pid);
        int fd = open(comm_path, O_RDONLY);
        if (fd < 0) continue;
        char comm[32] = { 0 };
        ssize_t n = read(fd, comm, sizeof(comm) - 1u);
        close(fd);
        if (n <= 0) continue;
        while (n > 0 && (comm[n - 1] == '\n' || comm[n - 1] == '\r')) {
            comm[--n] = '\0';
        }
        if (strcmp(comm, "pump") == 0) {
            pids[count++] = pid;
        }
    }
    closedir(d);

    if (count == 0) return;

    for (int i = 0; i < count; ++i) {
        (void)kill(pids[i], SIGTERM);
    }
    for (int step = 0; step < max_wait_steps; ++step) {
        bool any_alive = false;
        for (int i = 0; i < count; ++i) {
            if (pids[i] > 1 && (kill(pids[i], 0) == 0 || errno == EPERM)) {
                any_alive = true;
            } else {
                pids[i] = -1;
            }
        }
        if (!any_alive) {
            zvp_logf("[share] pump daemon (%d) stopped cleanly", count);
            return;
        }
        usleep(50000);
    }
    for (int i = 0; i < count; ++i) {
        if (pids[i] > 1) {
            (void)kill(pids[i], SIGKILL);
            zvp_logf("[share] pump daemon (pid=%d) force killed", (int)pids[i]);
        }
    }
}

static bool has_net_if(const char *ifname)
{
    char p[96];
    snprintf(p, sizeof(p), "/sys/class/net/%s/address", ifname);
    return access(p, F_OK) == 0;
}

static void stop_pump_daemon(bool allow_fork)
{
    if (!s_pump_started) return;
    s_pump_started = false;

    if (allow_fork && has_net_if("wlan0")) {
        const char *pump = bin_pump();
        if (pump) {
            const char *const argv_rel[] = { pump, "-i", "wlan0", "-r", NULL };
            int rc = run_cmd_wait(argv_rel, "/dev/null", 1500);
            zvp_logf("[share] pump -i wlan0 -r rc=%d", rc);
        }
    }
    kill_stray_pump_daemons(allow_fork ? 8 : 4);
}

typedef int (*fn_ioctl_t)(int fd, unsigned long req, ...);

#ifndef SIOCGIFFLAGS
#define SIOCGIFFLAGS 0x8913
#endif
#ifndef SIOCSIFFLAGS
#define SIOCSIFFLAGS 0x8914
#endif
#ifndef SIOCSIFADDR
#define SIOCSIFADDR 0x8916
#endif
#ifndef SIOCSIFNETMASK
#define SIOCSIFNETMASK 0x891c
#endif

static bool get_if_ipv4(const char *ifname, char *out_ip, size_t cap)
{
    fn_ioctl_t fn_ioctl = (fn_ioctl_t)dlsym(RTLD_DEFAULT, "ioctl");
    if (!fn_ioctl) return false;
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return false;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);
    bool ok = false;
    if (fn_ioctl(sock, SIOCGIFADDR, &ifr) == 0) {
        struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
        const char *s = inet_ntoa(sin->sin_addr);
        if (s && s[0] && strcmp(s, "0.0.0.0") != 0) {
            snprintf(out_ip, cap, "%s", s);
            ok = true;
        }
    }
    close(sock);
    return ok;
}

static int set_if_ipv4_up(const char *ifname, const char *ip_str, const char *mask_str)
{
    fn_ioctl_t fn_ioctl = (fn_ioctl_t)dlsym(RTLD_DEFAULT, "ioctl");
    if (!fn_ioctl) return -ENOSYS;
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return -errno;

    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);

    struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
    sin->sin_family = AF_INET;
    sin->sin_addr.s_addr = inet_addr(ip_str);
    if (fn_ioctl(sock, SIOCSIFADDR, &ifr) != 0) {
        int e = -errno;
        close(sock);
        return e;
    }

    sin->sin_addr.s_addr = inet_addr(mask_str);
    if (fn_ioctl(sock, SIOCSIFNETMASK, &ifr) != 0) {
        int e = -errno;
        close(sock);
        return e;
    }

    if (fn_ioctl(sock, SIOCGIFFLAGS, &ifr) == 0) {
        ifr.ifr_flags |= (IFF_UP | IFF_RUNNING);
        (void)fn_ioctl(sock, SIOCSIFFLAGS, &ifr);
    }
    close(sock);
    return 0;
}

static int set_if_down(const char *ifname)
{
    if (!ifname || !ifname[0]) return -EINVAL;
    fn_ioctl_t fn_ioctl = (fn_ioctl_t)dlsym(RTLD_DEFAULT, "ioctl");
    if (!fn_ioctl) return -ENOSYS;
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return -errno;

    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);
    int rc = 0;
    if (fn_ioctl(sock, SIOCGIFFLAGS, &ifr) == 0) {
        if (ifr.ifr_flags & IFF_UP) {
            ifr.ifr_flags &= (short)~IFF_UP;
            if (fn_ioctl(sock, SIOCSIFFLAGS, &ifr) != 0) {
                rc = -errno;
            }
        }
    } else {
        rc = -errno;
    }
    close(sock);
    return rc;
}

static int insmod_ko_file(const char *ko_path, const char *opts)
{
#if defined(__linux__) && defined(SYS_init_module)
    int fd = open(ko_path, O_RDONLY);
    if (fd < 0) return -errno;
    off_t sz = lseek(fd, 0, SEEK_END);
    if (sz <= 0 || sz > 4 * 1024 * 1024) {
        close(fd);
        return -EINVAL;
    }
    lseek(fd, 0, SEEK_SET);
    void *buf = malloc((size_t)sz);
    if (!buf) {
        close(fd);
        return -ENOMEM;
    }
    size_t off = 0u;
    while (off < (size_t)sz) {
        ssize_t n = read(fd, (uint8_t *)buf + off, (size_t)sz - off);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            free(buf);
            close(fd);
            return -EIO;
        }
        off += (size_t)n;
    }
    close(fd);
    errno = 0;
    long rc = syscall(SYS_init_module, buf, (unsigned long)sz, opts ? opts : "");
    int err = (rc == 0) ? 0 : -(errno > 0 ? errno : EFAULT);
    free(buf);
    if (err == -EEXIST) err = 0;
    zvp_logf("[share] insmod %s (%s) -> rc=%d", ko_path, opts ? opts : "", err);
    return err;
#else
    (void)ko_path; (void)opts;
    return -ENOSYS;
#endif
}

static int rmmod_by_name(const char *mod_name)
{
#if defined(__linux__) && defined(SYS_delete_module)
    errno = 0;
    long rc = syscall(SYS_delete_module, mod_name, O_NONBLOCK);
    return (rc == 0) ? 0 : -(errno > 0 ? errno : EFAULT);
#else
    (void)mod_name;
    return -ENOSYS;
#endif
}

static bool file_contains_str(const char *path, const char *needle)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    char buf[2048];
    bool found = false;
    ssize_t n = 0;
    size_t keep = 0u;
    while ((n = read(fd, buf + keep, sizeof(buf) - 1u - keep)) > 0) {
        size_t total = keep + (size_t)n;
        buf[total] = '\0';
        if (strstr(buf, needle) != NULL) {
            found = true;
            break;
        }
        keep = (total > 64u) ? 64u : total;
        if (keep > 0u) memmove(buf, buf + total - keep, keep);
    }
    close(fd);
    return found;
}

static char s_active_country[4] = "US";

static void run_wl_preinit(void)
{
    static const char *const wl_path = "/usr/bin/wl";
    if (access(wl_path, X_OK) != 0) return;

    /* 单次 shell 合并全部 preinit wl 命令（省去 5 次 fork/exec，约 -1.1~1.3s 启动耗时）；
     * BCM4339 老 CLM 表中 CN 仅开 149..165，优先 US（覆盖 36..64 与 149..165），失败回退 CN。 */
    const char *const argv_pre[] = {
        "/bin/sh", "-c",
        "W=/usr/bin/wl; "
        "CC=US; $W -i wlan0 country US >/dev/null 2>&1 || { CC=CN; $W -i wlan0 country CN >/dev/null 2>&1 || CC=XR; }; "
        "$W -i wlan0 mpc 0 >/dev/null 2>&1; RC_M=$?; "
        "$W -i wlan0 dynamic_bw 1 >/dev/null 2>&1; RC_B=$?; "
        "$W -i wlan0 bw_cap 5g 7 >/dev/null 2>&1; RC_C=$?; "
        "echo \"cc=$CC mpc=$RC_M dyn_bw=$RC_B bw_cap5g=$RC_C\"",
        NULL
    };
    int rc_pre = run_cmd_wait(argv_pre, "/tmp/zvp_net/wl.log", 2500);
    if (rc_pre == 0) {
        FILE *fp = fopen("/tmp/zvp_net/wl.log", "r");
        if (fp) {
            char line[64] = { 0 };
            if (fgets(line, sizeof(line), fp) && strncmp(line, "cc=", 3) == 0) {
                char cc[4] = { 0 };
                size_t n = 0u;
                while (n < 2u && line[3u + n] >= 'A' && line[3u + n] <= 'Z') {
                    cc[n] = line[3u + n];
                    n++;
                }
                if (n == 2u) {
                    snprintf(s_active_country, sizeof(s_active_country), "%s", cc);
                }
            }
            fclose(fp);
        }
        log_file_tail("wl_preinit", "/tmp/zvp_net/wl.log");
    } else {
        zvp_logf("[share] wl preinit rc=%d", rc_pre);
    }
}

static void log_wl_chanspec(const char *tag)
{
    static const char *const wl_path = "/usr/bin/wl";
    if (access(wl_path, X_OK) != 0) return;
    const char *const argv_cs[] = { wl_path, "-i", "wlan0", "chanspec", NULL };
    if (run_cmd_wait(argv_cs, "/tmp/zvp_net/wl.log", 1000) == 0) {
        log_file_tail(tag, "/tmp/zvp_net/wl.log");
    }
}

static void tune_tcp_and_sdio_irq(const char *mode_tag)
{
    /* RAM-only TCP + SDIO IRQ tuning on Linux 3.0.27:
     * - 4MB wmem/tcp_wmem + 4096 backlog + 2000 txqueuelen for burst headroom
     * - tcp_abc=1 (RFC 3465) doubles Slow Start cwnd ramp under Wi-Fi 6 AMPDU delayed ACKs
     * - tcp_low_latency=1 delivers ACKs directly to TCP without prequeue delay
     * - Dedicated CPU3 (mask 8) for mmc0 Wi-Fi SDIO IRQ (FTP workers pinned to CPU2/CPU1) */
    int rc_wmax = write_text_file("/proc/sys/net/core/wmem_max", "4194304\n", 8u);
    int rc_tw = write_text_file("/proc/sys/net/ipv4/tcp_wmem", "1048576 2097152 4194304\n", 24u);
    int rc_bl = write_text_file("/proc/sys/net/core/netdev_max_backlog", "4096\n", 5u);
    int rc_nms = write_text_file("/proc/sys/net/ipv4/tcp_no_metrics_save", "1\n", 2u);
    int rc_ssai = write_text_file("/proc/sys/net/ipv4/tcp_slow_start_after_idle", "0\n", 2u);
    int rc_abc = write_text_file("/proc/sys/net/ipv4/tcp_abc", "1\n", 2u);
    int rc_ll = write_text_file("/proc/sys/net/ipv4/tcp_low_latency", "1\n", 2u);
    const char *const argv_irq[] = {
        "/bin/sh", "-c",
        "ifconfig wlan0 txqueuelen 2000 >/dev/null 2>&1 || true; "
        "IRQ=$(grep 'mmc0' /proc/interrupts | sed 's/^ *\\([0-9][0-9]*\\):.*/\\1/'); "
        "[ -n \"$IRQ\" ] && [ -w \"/proc/irq/$IRQ/smp_affinity\" ] && echo 8 > \"/proc/irq/$IRQ/smp_affinity\"",
        NULL
    };
    int rc_irq = run_cmd_wait(argv_irq, "/dev/null", 1000);
    zvp_logf("[share] io-tune(%s): wmax=%d tw=%d bl=%d nms=%d ssai=%d abc=%d ll=%d mmc0_cpu3=%d",
             mode_tag ? mode_tag : "wifi", rc_wmax, rc_tw, rc_bl, rc_nms, rc_ssai, rc_abc, rc_ll, rc_irq);
}

static void run_wl_post_ap_tune(uint8_t ch)
{
    (void)ch;
    static const char *const wl_path = "/usr/bin/wl";
    if (access(wl_path, X_OK) != 0) return;

    const char *const argv_pm[] = { wl_path, "-i", "wlan0", "PM", "0", NULL };
    int rc_pm = run_cmd_wait(argv_pm, "/tmp/zvp_net/wl.log", 1000);
    zvp_logf("[share] wl post AP PM=0 rc=%d", rc_pm);
    tune_tcp_and_sdio_irq("AP");
    log_wl_chanspec("ap_chanspec");
}

static void log_wl_link_stats(const char *prefix)
{
    static const char *const wl_path = "/usr/bin/wl";
    if (access(wl_path, X_OK) != 0) return;
    /* 单次 shell 合并全部 wl 查询，直接确认 PM/重传/速率 */
    const char *const argv_batch[] = {
        "/bin/sh", "-c",
        "W=/usr/bin/wl; echo -n 'cs='; $W -i wlan0 chanspec 2>/dev/null; "
        "echo -n 'rate='; $W -i wlan0 rate 2>/dev/null; "
        "echo -n 'nrate='; $W -i wlan0 nrate 2>/dev/null; "
        "echo -n 'rssi='; $W -i wlan0 rssi 2>/dev/null; "
        "echo -n 'noise='; $W -i wlan0 noise 2>/dev/null; "
        "echo -n 'PM='; $W -i wlan0 PM 2>/dev/null; "
        "echo -n 'pm2='; $W -i wlan0 pm2_sleep_ret 2>/dev/null; "
        "echo -n 'mpc='; $W -i wlan0 mpc 2>/dev/null; "
        "echo -n 'sgi='; $W -i wlan0 sgi_tx 2>/dev/null; "
        "echo -n 'ba='; $W -i wlan0 ampdu_ba_wsize 2>/dev/null; "
        "echo -n 'roam='; $W -i wlan0 roam_off 2>/dev/null; "
        "$W -i wlan0 counters 2>/dev/null | grep -o -E 'txframe [0-9]+|txretrans [0-9]+|txfail [0-9]+|txnoack [0-9]+|rxbadfcs [0-9]+|rxbadplcp [0-9]+|rxcrsglitch [0-9]+'",
        NULL
    };
    if (run_cmd_wait(argv_batch, "/tmp/zvp_net/wl.log", 2000) == 0) {
        char tag[48];
        snprintf(tag, sizeof(tag), "%s_stats", prefix ? prefix : "wl");
        log_file_tail(tag, "/tmp/zvp_net/wl.log");
    }
}

void zvp_share_plat_log_wl_diag(const char *tag)
{
    log_wl_link_stats(tag ? tag : "diag");
}

/* Re-apply PM=0 (and pm2_sleep_ret=2000) because bcmdhd/wpa_supplicant reverts PM=0 -> PM=2 (Fast-PS) */
void zvp_share_plat_enforce_pm0(void)
{
    static const char *const wl_path = "/usr/bin/wl";
    if (access(wl_path, X_OK) != 0) return;
    const char *const argv_pm[] = {
        "/bin/sh", "-c",
        "/usr/bin/wl -i wlan0 PM 0 2>/dev/null; /usr/bin/wl -i wlan0 pm2_sleep_ret 2000 2>/dev/null",
        NULL
    };
    (void)run_cmd_wait(argv_pm, "/tmp/zvp_net/wl_pm.log", 800);
}

static void run_wl_post_sta_tune(void)
{
    static const char *const wl_path = "/usr/bin/wl";
    if (access(wl_path, X_OK) != 0) return;

    const char *const argv_tune[] = {
        "/bin/sh", "-c",
        "/usr/bin/wl -i wlan0 PM 0; /usr/bin/wl -i wlan0 pm2_sleep_ret 2000 2>/dev/null; "
        "/usr/bin/wl -i wlan0 mpc 0; /usr/bin/wl -i wlan0 roam_off 1; "
        "/usr/bin/wl -i wlan0 wme_apsd 0 2>/dev/null; /usr/bin/wl -i wlan0 frameburst 1 2>/dev/null; "
        "/usr/bin/wl -i wlan0 rtsthresh 2347 2>/dev/null; /usr/bin/wl -i wlan0 fragthresh 2346 2>/dev/null; "
        "/usr/bin/wl -i wlan0 sgi_tx 1 2>/dev/null; /usr/bin/wl -i wlan0 PM 0",
        NULL
    };
    int rc_tune = run_cmd_wait(argv_tune, "/tmp/zvp_net/wl.log", 2000);
    tune_tcp_and_sdio_irq("STA");
    zvp_logf("[share] wl post STA tune=%d", rc_tune);
    log_wl_link_stats("sta");
}

static int load_custom_kmods(fn_get_bcmdhd_args_t fn_args, bool ap_mode)
{
    char orig_args[160] = { 0 };
    if (!fn_args || fn_args(1u, orig_args, false, 0, 0u) != 0 || !orig_args[0]) {
        snprintf(orig_args, sizeof(orig_args),
                 "firmware_path=/usr/wlan/bcm/bcm4339.bin "
                 "nvram_path=/usr/share/network/nvram/2_4GHz_high_5GHz_high/bcm4339_H_H_09.txt");
    }
    char mod_args[256];
    if (ap_mode) {
        snprintf(mod_args, sizeof(mod_args), "%s op_mode=2", orig_args);
    } else {
        /* Bypass PropTX/WLFC host credit queuing on SDIO to reduce RTT jitter and push bursts straight out */
        snprintf(mod_args, sizeof(mod_args), "%s disable_proptx=1", orig_args);
    }

    /* bcmdhd 仅依赖 mmc_core/cfg80211，不加载 wlanIrq.ko 以免向 0xf8001280 写入卸载时不清除的中断位 */
    int l2 = insmod_ko_file("/usr/kmod/compat.ko", "");
    int l3 = insmod_ko_file("/usr/kmod/cfg80211.ko", "ieee80211_regdom=US");
    int l4 = insmod_ko_file("/usr/kmod/mmc_core.ko", "");
    int l5 = insmod_ko_file("/usr/kmod/mmcioWrapper.ko", "");
    int l6 = (l5 == 0) ? insmod_ko_file("/usr/kmod/bcmdhd.ko", mod_args) : -ENODEV;
    zvp_logf("[share] %s custom kmods args='%s' rc=(%d,%d,%d,%d,%d)",
             ap_mode ? "AP" : "STA", mod_args, l2, l3, l4, l5, l6);
    return (l2 == 0 && l3 == 0 && l4 == 0 && l5 == 0 && l6 == 0) ? 0 : -EIO;
}

static uint32_t wlan_loaded_kmod_mask(void)
{
    static const char *const k_mods[5] = {
        "/sys/module/bcmdhd",
        "/sys/module/mmcioWrapper",
        "/sys/module/mmc_core",
        "/sys/module/cfg80211",
        "/sys/module/compat",
    };
    uint32_t mask = 0u;
    for (uint32_t i = 0u; i < 5u; ++i) {
        if (access(k_mods[i], F_OK) == 0) {
            mask |= (1u << i);
        }
    }
    return mask;
}

static int hw_power_and_load_wifi(bool ap_mode)
{
    if (has_net_if("wlan0")) {
        zvp_logf("[share] wlan0 already exists before startWlan");
        run_wl_preinit();
        return 0;
    }

    fn_init_wlan_t fn_init = (fn_init_wlan_t)dlsym(RTLD_DEFAULT, "_Z14initializeWlanv");
    fn_start_wlan_t fn_start = (fn_start_wlan_t)dlsym(RTLD_DEFAULT, "_Z9startWlanbhh");
    fn_stop_wlan_t fn_stop = (fn_stop_wlan_t)dlsym(RTLD_DEFAULT, "_Z8stopWlanb");
    fn_port_start_bcm_t fn_port = (fn_port_start_bcm_t)dlsym(RTLD_DEFAULT, "_Z26setPortToStartWlan_bcm4339v");
    fn_port_stop_bcm_t fn_pstop = (fn_port_stop_bcm_t)dlsym(RTLD_DEFAULT, "_Z25setPortToStopWlan_bcm4339v");
    fn_load_drv_bcm_t fn_ld = (fn_load_drv_bcm_t)dlsym(RTLD_DEFAULT, "_Z27loadWlanHostDrivers_bcm4339bhh");
    fn_unload_drv_bcm_t fn_unld = (fn_unload_drv_bcm_t)dlsym(RTLD_DEFAULT, "_Z29unloadWlanHostDrivers_bcm4339v");
    fn_get_bcmdhd_args_t fn_args = (fn_get_bcmdhd_args_t)dlsym(RTLD_DEFAULT, "_Z22get_bcmdhd_insmod_argshPcbch");

    zvp_logf("[share] sym init=%p start=%p port_bcm=%p ld_bcm=%p args=%p",
             (void *)fn_init, (void *)fn_start, (void *)fn_port, (void *)fn_ld, (void *)fn_args);

    s_hw_owned_by_us = true;

    /* 优先直接走端口上电 + 自定义 regdom 加载 (AP 附带 op_mode=2)，使 2.4G/5G 扫描与热点均能启用 CN/US 5GHz 信道 */
    if (fn_port) {
        int prc = fn_port();
        zvp_logf("[share] direct setPortToStartWlan_bcm4339(%s) rc=%d", ap_mode ? "AP" : "STA", prc);
        if (prc == 0 && load_custom_kmods(fn_args, ap_mode) == 0) {
            for (int i = 0; i < 40; ++i) {
                if (s_worker_cancel) return -ECANCELED;
                if (has_net_if("wlan0")) {
                    zvp_logf("[share] wlan0 (direct %s) ready in %d ms",
                             ap_mode ? "AP op_mode=2" : "STA", i * 100);
                    run_wl_preinit();
                    return 0;
                }
                usleep(100000);
            }
        }
        /* 若失败，清理半加载驱动并下电，走完整 startWlan->stopWlan->portStart 序列 */
        if (fn_unld) (void)fn_unld();
        if (fn_pstop) (void)fn_pstop();
        usleep(300000);
    }

    int rc = -1;
    if (fn_start) {
        rc = fn_start(false, 1u, 0u);
        zvp_logf("[share] startWlan(false, 1, 0) rc=%d", rc);
        if (rc != 0 && fn_init) {
            int irc = fn_init();
            rc = fn_start(false, 1u, 0u);
            zvp_logf("[share] retry after initializeWlan(%d) -> startWlan rc=%d", irc, rc);
        }
    }

    if ((rc != 0 || !has_net_if("wlan0")) && fn_port && fn_ld) {
        int prc = fn_port();
        int lrc = fn_ld(false, 1u, 0u);
        zvp_logf("[share] fallback bcm4339 port=%d ld=%d", prc, lrc);
        if (prc == 0 && lrc == 0) rc = 0;
    }

    for (int i = 0; i < 40; ++i) {
        if (s_worker_cancel) return -ECANCELED;
        if (has_net_if("wlan0")) {
            break;
        }
        usleep(100000);
    }
    if (!has_net_if("wlan0")) {
        zvp_logf("[share] timeout waiting for /sys/class/net/wlan0");
        return -ENODEV;
    }

    if (ap_mode) {
        /* 用完整 stopWlan(false) 彻底复位下电后再上电加载 op_mode=2 */
        if (fn_stop) (void)fn_stop(false);
        if (access("/sys/module/bcmdhd", F_OK) == 0 && fn_unld) (void)fn_unld();
        if (fn_pstop) (void)fn_pstop();
        usleep(350000);
        if (fn_port) (void)fn_port();
        usleep(100000);

        if (load_custom_kmods(fn_args, true) == 0) {
            for (int i = 0; i < 40; ++i) {
                if (s_worker_cancel) return -ECANCELED;
                if (has_net_if("wlan0")) {
                    zvp_logf("[share] wlan0 (AP op_mode=2) ready in %d ms", i * 100);
                    run_wl_preinit();
                    return 0;
                }
                usleep(100000);
            }
        }
        return -ENODEV;
    }

    zvp_logf("[share] wlan0 (STA fallback) ready");
    run_wl_preinit();
    return 0;
}

static int rmmod_with_retry(const char *mod_name, const char *sys_path, int max_tries)
{
    if (access(sys_path, F_OK) != 0) {
        return 0;
    }
    int last_rc = 0;
    for (int i = 0; i < max_tries; ++i) {
        last_rc = rmmod_by_name(mod_name);
        if (last_rc == 0 || last_rc == -ENOENT || access(sys_path, F_OK) != 0) {
            return 0;
        }
        usleep(50000);
    }
    return last_rc;
}

static int hw_power_down_wifi(bool force_port_stop)
{
    uint32_t pre_mask = wlan_loaded_kmod_mask();
    if (!force_port_stop && !has_net_if("wlan0") && pre_mask == 0u) {
        s_hw_owned_by_us = false;
        return 0;
    }
    if (has_net_if("wlan0")) {
        (void)set_if_down("wlan0");
    }

    fn_stop_wlan_t fn_stop = (fn_stop_wlan_t)dlsym(RTLD_DEFAULT, "_Z8stopWlanb");
    fn_port_stop_bcm_t fn_pstop = (fn_port_stop_bcm_t)dlsym(RTLD_DEFAULT, "_Z25setPortToStopWlan_bcm4339v");

    int stop_rc = 0;
    if (fn_stop) {
        stop_rc = fn_stop(false);
    }

    /* 按严格逆序带 EBUSY 重试卸载全部 5 个内核模块（不触碰未加载的 wlanIrq.ko） */
    static const struct { const char *name; const char *sys; } k_unload[5] = {
        { "bcmdhd",       "/sys/module/bcmdhd"       },
        { "mmcioWrapper", "/sys/module/mmcioWrapper" },
        { "mmc_core",     "/sys/module/mmc_core"     },
        { "cfg80211",     "/sys/module/cfg80211"     },
        { "compat",       "/sys/module/compat"       },
    };
    int rcs[5] = { 0, 0, 0, 0, 0 };
    for (int i = 0; i < 5; ++i) {
        rcs[i] = rmmod_with_retry(k_unload[i].name, k_unload[i].sys, 10);
    }

    /* 无论 bcmdhd 之前是否已卸载，只要本模块曾上电即强制关闭 BCM4339 供电/SDIO 端口 */
    int prc = fn_pstop ? fn_pstop() : -ENOSYS;
    uint32_t rem_mask = wlan_loaded_kmod_mask();
    zvp_logf("[share] hw_down: pre=0x%x stopWlan=%d rmmod=(%d,%d,%d,%d,%d) port_stop=%d rem=0x%x",
             (unsigned)pre_mask, stop_rc, rcs[0], rcs[1], rcs[2], rcs[3], rcs[4], prc, (unsigned)rem_mask);
    if (rem_mask == 0u) {
        s_hw_owned_by_us = false;
    }
    return (rem_mask == 0u) ? 0 : -1;
}

static int share_plat_wifi_down_ex(bool allow_fork)
{
    pthread_mutex_lock(&s_wifi_lock);
    int wait_steps = allow_fork ? 12 : 4;
    if (allow_fork && s_started_by_us && has_net_if("wlan0")) {
        log_wl_link_stats("sta_end");
    }
    stop_pump_daemon(allow_fork);
    kill_managed_pid_ex(&s_dhcpd_pid, "dhcpd", wait_steps);
    kill_managed_pid_ex(&s_wpa_pid, "wpa_supplicant", wait_steps);
    if (allow_fork) {
        log_file_tail("dhcpd_stop", ZVP_SHARE_DHCPD_LOG);
        log_file_tail("dhcpd_leases", ZVP_SHARE_DHCPD_LEASES);
    }

    int hw_rc = 0;
    if (s_hw_owned_by_us || s_started_by_us) {
        if (has_net_if("wlan0")) {
            int down_rc = set_if_down("wlan0");
            if (down_rc != 0) {
                zvp_logf("[share] ioctl wlan0 down rc=%d", down_rc);
            }
        }
        hw_rc = hw_power_down_wifi(true);
    }
    s_started_by_us = false;

    (void)unlink(ZVP_SHARE_WPA_CONF);
    (void)unlink(ZVP_SHARE_DHCPD_CONF);
    (void)unlink(ZVP_SHARE_DHCPD_LEASES);
    (void)unlink(ZVP_SHARE_DHCPD_PID);
    pthread_mutex_unlock(&s_wifi_lock);

    share_upm_release_no_sleep(!allow_fork);
    return hw_rc;
}

static int share_plat_wifi_down(void)
{
    return share_plat_wifi_down_ex(true);
}

static int wpa_ctrl_query(const char *ctrl_path, const char *cmd, char *reply, size_t cap)
{
    if (!ctrl_path || !cmd || !reply || cap == 0u) return -1;
    int s = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (s < 0) return -1;

    struct sockaddr_un local;
    memset(&local, 0, sizeof(local));
    local.sun_family = AF_UNIX;
    snprintf(local.sun_path, sizeof(local.sun_path), ZVP_SHARE_RUN_DIR "/cli_%d", (int)getpid());
    (void)unlink(local.sun_path);
    if (bind(s, (struct sockaddr *)&local, sizeof(local)) != 0) {
        close(s);
        return -1;
    }

    struct sockaddr_un dest;
    memset(&dest, 0, sizeof(dest));
    dest.sun_family = AF_UNIX;
    snprintf(dest.sun_path, sizeof(dest.sun_path), "%s", ctrl_path);
    if (connect(s, (struct sockaddr *)&dest, sizeof(dest)) != 0) {
        close(s);
        (void)unlink(local.sun_path);
        return -1;
    }

    ssize_t sn = send(s, cmd, strlen(cmd), 0);
    ssize_t rn = -1;
    if (sn > 0) {
        for (int tries = 0; tries < 20; ++tries) {
            rn = recv(s, reply, cap - 1u, MSG_DONTWAIT);
            if (rn >= 0) break;
            if (errno != EAGAIN && errno != EWOULDBLOCK) break;
            usleep(10000);
        }
    }
    close(s);
    (void)unlink(local.sun_path);
    if (rn <= 0) {
        reply[0] = '\0';
        return -1;
    }
    reply[rn] = '\0';
    return 0;
}

static bool try_start_ap_p2p_ht40(const char *wpa, const char *eff_ssid, const char *eff_pass, uint32_t freq)
{
    if (freq < 5000u || freq == 5825u) return false; /* Ch.165 无 HT40 副信道 */

    char wpa_buf[640];
    int wn = snprintf(
        wpa_buf, sizeof(wpa_buf),
        "ctrl_interface=%s\n"
        "ap_scan=0\n"
        "p2p_go_ht40=1\n"
        "p2p_no_group_iface=1\n"
        "p2p_intra_bss=1\n"
        "country=US\n"
        "device_name=ZVE10\n"
        "network={\n"
        "    ssid=\"%s\"\n"
        "    mode=3\n"
        "    disabled=2\n"
        "    key_mgmt=WPA-PSK\n"
        "    proto=RSN\n"
        "    pairwise=CCMP\n"
        "    auth_alg=OPEN\n"
        "    psk=\"%s\"\n"
        "}\n",
        ZVP_SHARE_WPA_RUN_DIR, eff_ssid, eff_pass);
    if (wn <= 0 || write_text_file(ZVP_SHARE_WPA_CONF, wpa_buf, (size_t)wn) != 0) {
        return false;
    }
    (void)unlink(ZVP_SHARE_WPA_LOG);
    (void)unlink(ZVP_SHARE_WPA_RUN_DIR "/wlan0");

    const char *const argv_wpa[] = {
        wpa, "-Dnl80211", "-iwlan0", "-c", ZVP_SHARE_WPA_CONF, "-dd", "-f", ZVP_SHARE_WPA_LOG, NULL
    };
    if (spawn_bg_process(argv_wpa, "/dev/null", &s_wpa_pid) != 0) {
        return false;
    }

    bool ctrl_ready = false;
    for (int i = 0; i < 25; ++i) {
        if (s_worker_cancel || !is_pid_alive(s_wpa_pid)) break;
        if (access(ZVP_SHARE_WPA_RUN_DIR "/wlan0", F_OK) == 0) {
            ctrl_ready = true;
            break;
        }
        usleep(100000);
    }
    if (!ctrl_ready) {
        zvp_logf("[share] P2P_HT40 ctrl socket timeout");
        kill_managed_pid(&s_wpa_pid, "wpa_p2p_ht40");
        return false;
    }

    char cmd[96], reply[256] = { 0 };
    snprintf(cmd, sizeof(cmd), "P2P_GROUP_ADD persistent=0 ht40 freq=%u", (unsigned)freq);
    int qrc = wpa_ctrl_query(ZVP_SHARE_WPA_RUN_DIR "/wlan0", cmd, reply, sizeof(reply));
    zvp_logf("[share] P2P_HT40 cmd='%s' rc=%d reply='%s'", cmd, qrc, reply);
    if (qrc != 0 || strstr(reply, "OK") == NULL) {
        log_file_tail("wpa_p2p_ht40", ZVP_SHARE_WPA_LOG);
        kill_managed_pid(&s_wpa_pid, "wpa_p2p_ht40");
        return false;
    }

    for (int i = 0; i < 30; ++i) {
        if (s_worker_cancel || !is_pid_alive(s_wpa_pid)) break;
        char st_buf[512] = { 0 };
        if (wpa_ctrl_query(ZVP_SHARE_WPA_RUN_DIR "/wlan0", "STATUS", st_buf, sizeof(st_buf)) == 0) {
            if (strstr(st_buf, "wpa_state=COMPLETED") != NULL) {
                zvp_logf("[share] P2P_HT40 COMPLETED freq=%u!", (unsigned)freq);
                return true;
            }
        }
        usleep(100000);
    }
    zvp_logf("[share] P2P_HT40 wait COMPLETED timeout, fallback to mode=2");
    log_file_tail("wpa_p2p_ht40_tmo", ZVP_SHARE_WPA_LOG);
    kill_managed_pid(&s_wpa_pid, "wpa_p2p_ht40");
    return false;
}

static int start_ap_mode(const zvp_share_config_t *cfg,
                         char *out_ip, size_t ip_cap,
                         char *out_ssid, size_t ssid_cap,
                         char *out_err, size_t err_cap)
{
    const char *wpa = bin_wpa();
    const char *dhcpd = bin_dhcpd();
    if (!wpa || !dhcpd) {
        snprintf(out_err, err_cap, "Missing wpa=%p dhcpd=%p",
                 (const void *)wpa, (const void *)dhcpd);
        return -ENOENT;
    }

    char eff_ssid[40];
    snprintf(eff_ssid, sizeof(eff_ssid), "%s", cfg->ap_ssid[0] ? cfg->ap_ssid : "ZVE10-Share");
    const char *eff_pass = (strlen(cfg->ap_pass) >= 8u) ? cfg->ap_pass : "12345678";

    uint8_t cand_chs[4] = { cfg->ap_channel, 149u, 36u, 6u };
    uint8_t active_ch = cfg->ap_channel;
    uint32_t active_freq = zvp_share_channel_to_freq(active_ch);
    bool ap_started = false;

    for (size_t c = 0u; c < 4u; ++c) {
        uint8_t ch = cand_chs[c];
        bool dup = false;
        for (size_t prev = 0u; prev < c; ++prev) {
            if (cand_chs[prev] == ch) {
                dup = true;
                break;
            }
        }
        if (dup) continue;

        uint32_t freq = zvp_share_channel_to_freq(ch);
        if (try_start_ap_p2p_ht40(wpa, eff_ssid, eff_pass, freq)) {
            active_ch = ch;
            active_freq = freq;
            ap_started = true;
            break;
        }

        char wpa_buf[512];
        int wn = snprintf(
            wpa_buf, sizeof(wpa_buf),
            "ctrl_interface=%s\n"
            "ap_scan=2\n"
            "p2p_disabled=1\n"
            "country=US\n"
            "network={\n"
            "    ssid=\"%s\"\n"
            "    mode=2\n"
            "    frequency=%u\n"
            "    key_mgmt=WPA-PSK\n"
            "    proto=RSN\n"
            "    pairwise=CCMP\n"
            "    group=CCMP\n"
            "    psk=\"%s\"\n"
            "}\n",
            ZVP_SHARE_WPA_RUN_DIR, eff_ssid, (unsigned)freq, eff_pass);
        if (wn <= 0 || write_text_file(ZVP_SHARE_WPA_CONF, wpa_buf, (size_t)wn) != 0) {
            snprintf(out_err, err_cap, "Failed to write wpa.conf");
            return -EIO;
        }
        (void)unlink(ZVP_SHARE_WPA_LOG);
        (void)unlink(ZVP_SHARE_WPA_RUN_DIR "/wlan0");

        const char *const argv_wpa[] = {
            wpa, "-Dnl80211", "-iwlan0", "-c", ZVP_SHARE_WPA_CONF, "-dd", "-f", ZVP_SHARE_WPA_LOG, NULL
        };
        if (spawn_bg_process(argv_wpa, "/dev/null", &s_wpa_pid) != 0) {
            snprintf(out_err, err_cap, "Failed to spawn wpa_supplicant");
            return -EIO;
        }

        /* 轮询 STATUS 与日志，精准判断是否完成 AP 建网还是失败 */
        bool failed = false;
        bool confirmed_ok = false;
        for (int i = 0; i < 40; ++i) {
            if (s_worker_cancel) return -ECANCELED;
            if (!is_pid_alive(s_wpa_pid)) {
                s_wpa_pid = -1;
                failed = true;
                break;
            }
            if (file_contains_str(ZVP_SHARE_WPA_LOG, "Failed to start AP") ||
                file_contains_str(ZVP_SHARE_WPA_LOG, "Failed to set channel")) {
                failed = true;
                break;
            }
            if (access(ZVP_SHARE_WPA_RUN_DIR "/wlan0", F_OK) == 0) {
                char status_buf[512];
                if (wpa_ctrl_query(ZVP_SHARE_WPA_RUN_DIR "/wlan0", "STATUS", status_buf, sizeof(status_buf)) == 0) {
                    if (strstr(status_buf, "wpa_state=COMPLETED") != NULL) {
                        confirmed_ok = true;
                        break;
                    }
                }
            }
            usleep(100000);
        }

        if (confirmed_ok && !failed && s_wpa_pid > 0) {
            active_ch = ch;
            active_freq = freq;
            ap_started = true;
            break;
        }

        zvp_logf("[share] AP try ch=%u freq=%u failed (ok=%d pid=%d)",
                 (unsigned)ch, (unsigned)freq, confirmed_ok ? 1 : 0, (int)s_wpa_pid);
        log_file_tail("wpa_ap_try", ZVP_SHARE_WPA_LOG);
        kill_managed_pid(&s_wpa_pid, "wpa_retry");
    }

    if (!ap_started) {
        snprintf(out_err, err_cap, "wpa_supplicant AP failed on all chans");
        zvp_logf("[share] error: %s", out_err);
        return -EIO;
    }

    int irc = set_if_ipv4_up("wlan0", "192.168.43.1", "255.255.255.0");
    if (irc != 0) {
        snprintf(out_err, err_cap, "set_if_ipv4_up wlan0 192.168.43.1 rc=%d", irc);
        zvp_logf("[share] error: %s", out_err);
        return -EIO;
    }

    static const char k_dhcpd_cfg[] =
        "subnet 192.168.43.0 netmask 255.255.255.0 {\n"
        "    range 192.168.43.20 192.168.43.100;\n"
        "    option routers 192.168.43.1;\n"
        "    option subnet-mask 255.255.255.0;\n"
        "    default-lease-time 86400;\n"
        "    max-lease-time 86400;\n"
        "    ping-timeout 0;\n"
        "}\n";
    (void)write_text_file(ZVP_SHARE_DHCPD_CONF, k_dhcpd_cfg, sizeof(k_dhcpd_cfg) - 1u);
    (void)write_text_file(ZVP_SHARE_DHCPD_LEASES, "", 0u);

    const char *const argv_dhcpd[] = {
        dhcpd, "-f", "-cf", ZVP_SHARE_DHCPD_CONF,
        "-lf", ZVP_SHARE_DHCPD_LEASES, "-pf", ZVP_SHARE_DHCPD_PID, "wlan0", NULL
    };
    if (spawn_bg_process(argv_dhcpd, ZVP_SHARE_DHCPD_LOG, &s_dhcpd_pid) != 0) {
        log_file_tail("dhcpd_spawn", ZVP_SHARE_DHCPD_LOG);
        snprintf(out_err, err_cap, "Failed to spawn dhcpd");
        zvp_logf("[share] error: %s", out_err);
        return -EIO;
    }
    usleep(300000);
    if (!is_pid_alive(s_dhcpd_pid)) {
        s_dhcpd_pid = -1;
        log_file_tail("dhcpd_exit", ZVP_SHARE_DHCPD_LOG);
        snprintf(out_err, err_cap, "dhcpd exited early (check log)");
        zvp_logf("[share] error: %s", out_err);
        return -EIO;
    }

    snprintf(out_ip, ip_cap, "192.168.43.1");
    snprintf(out_ssid, ssid_cap, "%s", eff_ssid);
    run_wl_post_ap_tune(active_ch);
    zvp_logf("[share] AP ready: ssid=%s ch=%u freq=%u ip=%s wpa_pid=%d dhcpd_pid=%d",
             eff_ssid, (unsigned)active_ch, (unsigned)active_freq, out_ip, (int)s_wpa_pid, (int)s_dhcpd_pid);
    return 0;
}

static int start_sta_mode(const zvp_share_config_t *cfg,
                          char *out_ip, size_t ip_cap,
                          char *out_ssid, size_t ssid_cap,
                          char *out_err, size_t err_cap)
{
    const char *wpa = bin_wpa();
    const char *pump = bin_pump();
    const char *ifcfg = bin_ifconfig();
    if (!wpa || !pump || !ifcfg) {
        snprintf(out_err, err_cap, "Missing STA binaries");
        return -ENOENT;
    }

    const char *cc = s_active_country[0] ? s_active_country : "US";
    char wpa_buf[512];
    int wn;
    if (cfg->sta_pass[0]) {
        wn = snprintf(
            wpa_buf, sizeof(wpa_buf),
            "ctrl_interface=%s\n"
            "ap_scan=1\n"
            "country=%s\n"
            "network={\n"
            "    ssid=\"%s\"\n"
            "    psk=\"%s\"\n"
            "}\n",
            ZVP_SHARE_WPA_RUN_DIR, cc, cfg->sta_ssid, cfg->sta_pass);
    } else {
        wn = snprintf(
            wpa_buf, sizeof(wpa_buf),
            "ctrl_interface=%s\n"
            "ap_scan=1\n"
            "country=%s\n"
            "network={\n"
            "    ssid=\"%s\"\n"
            "    key_mgmt=NONE\n"
            "}\n",
            ZVP_SHARE_WPA_RUN_DIR, cc, cfg->sta_ssid);
    }
    if (wn <= 0 || write_text_file(ZVP_SHARE_WPA_CONF, wpa_buf, (size_t)wn) != 0) {
        snprintf(out_err, err_cap, "Failed to write sta wpa.conf");
        return -EIO;
    }

    const char *const argv_wpa[] = {
        wpa, "-Dnl80211", "-iwlan0", "-c", ZVP_SHARE_WPA_CONF, NULL
    };
    if (spawn_bg_process(argv_wpa, ZVP_SHARE_WPA_LOG, &s_wpa_pid) != 0) {
        snprintf(out_err, err_cap, "Failed to spawn wpa_supplicant STA");
        return -EIO;
    }

    const char *const argv_up[] = { ifcfg, "wlan0", "up", NULL };
    (void)run_cmd_wait(argv_up, "/dev/null", 2000);

    bool associated = false;
    for (int i = 0; i < 80; ++i) {
        if (s_worker_cancel) return -ECANCELED;
        if (!is_pid_alive(s_wpa_pid)) {
            s_wpa_pid = -1;
            break;
        }
        int fd = open("/sys/class/net/wlan0/operstate", O_RDONLY);
        if (fd >= 0) {
            char op[16] = { 0 };
            ssize_t r = read(fd, op, sizeof(op) - 1u);
            close(fd);
            if (r >= 2 && strncmp(op, "up", 2) == 0) {
                associated = true;
                break;
            }
        }
        usleep(100000);
    }

    if (!associated) {
        log_file_tail("wpa_sta_fail", ZVP_SHARE_WPA_LOG);
        snprintf(out_err, err_cap, "STA association timeout (%s)", cfg->sta_ssid);
        return -ETIMEDOUT;
    }

    const char *const argv_pump[] = {
        pump, "-i", "wlan0", "-c", "/usr/lib/netconf/pump.conf", NULL
    };
    s_pump_started = true;
    int prc = run_cmd_wait(argv_pump, ZVP_SHARE_PUMP_LOG, 10000);
    char ip_buf[32] = { 0 };
    if (!get_if_ipv4("wlan0", ip_buf, sizeof(ip_buf))) {
        log_file_tail("pump_fail", ZVP_SHARE_PUMP_LOG);
        snprintf(out_err, err_cap, "DHCP failed rc=%d", prc);
        return -EIO;
    }

    snprintf(out_ip, ip_cap, "%s", ip_buf);
    snprintf(out_ssid, ssid_cap, "%s", cfg->sta_ssid);
    run_wl_post_sta_tune();
    zvp_logf("[share] STA ready: ssid=%s ip=%s", out_ssid, out_ip);
    return 0;
}

static bool detect_existing_ipv4(char *out_ip, size_t ip_cap, char *out_if, size_t if_cap)
{
    static const char *const k_ifs[] = {
        "wlan0", "p2p-p2p0-0", "p2p-p2p0-1", "p2p-p2p0-2", "p2p0"
    };
    for (size_t i = 0u; i < sizeof(k_ifs) / sizeof(k_ifs[0]); ++i) {
        char ipbuf[32] = { 0 };
        if (get_if_ipv4(k_ifs[i], ipbuf, sizeof(ipbuf))) {
            if (strcmp(ipbuf, "127.0.0.1") != 0 && strncmp(ipbuf, "169.254.", 8) != 0) {
                snprintf(out_ip, ip_cap, "%s", ipbuf);
                if (out_if && if_cap > 0u) snprintf(out_if, if_cap, "%s", k_ifs[i]);
                return true;
            }
        }
    }
    return false;
}

static int share_plat_import_sd_wifi_conf(char *buf, size_t cap, size_t *out_len)
{
    static const char *const k_paths[] = {
        "B:/ZVP/CONFIG/WIFI.CNF",
        "A:/ZVP/CONFIG/WIFI.CNF",
    };
    if (!buf || cap == 0u || !out_len) return -EINVAL;
    for (size_t i = 0u; i < sizeof(k_paths) / sizeof(k_paths[0]); ++i) {
        size_t got = 0u;
        int rc = zvp_hal_read_sd_file(k_paths[i], buf, cap, &got);
        if (rc == 0 && got > 0u) {
            *out_len = got;
            zvp_logf("[share] imported Wi-Fi config from %s (%uB)", k_paths[i], (unsigned)got);
            return 0;
        }
    }
    return -ENOENT;
}

static bool probe_any_wpa_ctrl(char *out_sock, size_t cap)
{
    static const char *const k_dirs[] = {
        ZVP_SHARE_WPA_RUN_DIR, "/tmp_network/run", "/var/run/wpa_supplicant"
    };
    static const char *const k_ifs[] = { "wlan0", "p2p0" };
    for (size_t d = 0u; d < sizeof(k_dirs) / sizeof(k_dirs[0]); ++d) {
        for (size_t i = 0u; i < sizeof(k_ifs) / sizeof(k_ifs[0]); ++i) {
            char p[128];
            snprintf(p, sizeof(p), "%s/%s", k_dirs[d], k_ifs[i]);
            if (access(p, F_OK) == 0) {
                char pong[32] = { 0 };
                if (wpa_ctrl_query(p, "PING", pong, sizeof(pong)) == 0 &&
                    strstr(pong, "PONG") != NULL) {
                    snprintf(out_sock, cap, "%s", p);
                    return true;
                }
                /* 清理自身目录下的陈旧死 socket，避免下次误判 */
                if (d == 0u) {
                    zvp_logf("[share] removing stale wpa ctrl socket %s", p);
                    (void)unlink(p);
                }
            }
        }
    }
    return false;
}

static void log_wl_channels(void)
{
    static const char *const wl_path = "/usr/bin/wl";
    if (access(wl_path, X_OK) != 0) return;
    const char *const argv_ch[] = { wl_path, "-i", "wlan0", "channels", NULL };
    if (run_cmd_wait(argv_ch, "/tmp/zvp_net/wl.log", 1200) == 0) {
        log_file_tail("wl_channels", "/tmp/zvp_net/wl.log");
    }
}

static void log_scan_freqs_summary(const char *raw_results)
{
    if (!raw_results || !raw_results[0]) return;
    int freqs[32];
    int fn = 0;
    const char *p = raw_results;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t llen = eol ? (size_t)(eol - p) : strlen(p);
        if (llen > 10u && strncmp(p, "bssid", 5u) != 0) {
            const char *t1 = (const char *)memchr(p, '\t', llen);
            if (t1) {
                int f = atoi(t1 + 1);
                if (f > 2000 && f < 6000) {
                    bool dup = false;
                    for (int k = 0; k < fn; ++k) {
                        if (freqs[k] == f) { dup = true; break; }
                    }
                    if (!dup && fn < 32) freqs[fn++] = f;
                }
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    char buf[256];
    size_t off = 0u;
    buf[0] = '\0';
    for (int i = 0; i < fn && off + 8u < sizeof(buf); ++i) {
        off += (size_t)snprintf(buf + off, sizeof(buf) - off, "%s%d", (i > 0) ? "," : "", freqs[i]);
    }
    zvp_logf("[share] wpa raw freqs(%d)=%s", fn, buf[0] ? buf : "none");
}

static void log_wl_scanresults_band_count(void)
{
    static const char *const wl_path = "/usr/bin/wl";
    static const char *const sr_path = "/tmp/zvp_net/wl_sr.log";
    if (access(wl_path, X_OK) != 0) return;
    const char *const argv_sr[] = { wl_path, "-i", "wlan0", "scanresults", NULL };
    if (run_cmd_wait(argv_sr, sr_path, 1500) != 0) return;
    FILE *fp = fopen(sr_path, "r");
    if (!fp) return;
    uint32_t c24 = 0u, c5 = 0u;
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        const char *cp = strstr(line, "Chanspec:");
        if (!cp) continue;
        const char *gh = strstr(cp, "5GHz");
        if (gh) {
            c5++;
        } else if (strstr(cp, "2.4GHz") || strstr(cp, "2GHz")) {
            c24++;
        } else {
            /* 兼容无 GHz 后缀格式: "Chanspec: 36/80 ..." */
            int ch = atoi(cp + 9);
            if (ch >= 36) c5++;
            else if (ch >= 1 && ch <= 14) c24++;
        }
    }
    fclose(fp);
    (void)unlink(sr_path);
    zvp_logf("[share] wl scanresults bands: 2.4g=%u 5g=%u", (unsigned)c24, (unsigned)c5);
}

static int share_plat_scan_wifi(zvp_share_ap_item_t *out_items, uint32_t max_items, uint32_t *out_count)
{
    if (!out_items || max_items == 0u || !out_count) return -EINVAL;
    *out_count = 0u;
    if (zvp_runtime_is_power_quiescing()) return -ECANCELED;

    pthread_mutex_lock(&s_wifi_lock);
    bool temp_started = false;
    char ctrl_sock[128] = { 0 };
    if (!probe_any_wpa_ctrl(ctrl_sock, sizeof(ctrl_sock))) {
        const char *wpa = bin_wpa();
        const char *ifcfg = bin_ifconfig();
        if (!wpa || !ifcfg) {
            pthread_mutex_unlock(&s_wifi_lock);
            return -ENOENT;
        }
        (void)ensure_dir_p(ZVP_SHARE_RUN_DIR, 0755);
        (void)ensure_dir_p(ZVP_SHARE_WPA_RUN_DIR, 0755);
        (void)unlink(ZVP_SHARE_WPA_RUN_DIR "/wlan0");
        (void)unlink(ZVP_SHARE_WPA_LOG);
        int hrc = hw_power_and_load_wifi(false);
        if (hrc != 0) {
            zvp_logf("[share] scan hw_power_and_load_wifi(STA) failed rc=%d", hrc);
            pthread_mutex_unlock(&s_wifi_lock);
            return hrc;
        }
        const char *cc = s_active_country[0] ? s_active_country : "US";
        char scan_conf[160];
        int scn = snprintf(scan_conf, sizeof(scan_conf),
                           "ctrl_interface=%s\nap_scan=1\np2p_disabled=1\ncountry=%s\n",
                           ZVP_SHARE_WPA_RUN_DIR, cc);
        if (scn > 0) {
            (void)write_text_file(ZVP_SHARE_RUN_DIR "/scan.conf", scan_conf, (size_t)scn);
        }
        const char *const argv_up[] = { ifcfg, "wlan0", "up", NULL };
        (void)run_cmd_wait(argv_up, "/dev/null", 2000);
        log_wl_channels();

        const char *const argv_wpa[] = {
            wpa, "-Dnl80211", "-iwlan0", "-c", ZVP_SHARE_RUN_DIR "/scan.conf", NULL
        };
        if (spawn_bg_process(argv_wpa, ZVP_SHARE_WPA_LOG, &s_wpa_pid) != 0) {
            (void)hw_power_down_wifi(true);
            pthread_mutex_unlock(&s_wifi_lock);
            return -EIO;
        }
        temp_started = true;
        for (int i = 0; i < 35; ++i) {
            if (__atomic_load_n(&s_worker_cancel, __ATOMIC_ACQUIRE) || zvp_runtime_is_power_quiescing()) {
                break;
            }
            if (!is_pid_alive(s_wpa_pid)) {
                zvp_logf("[share] wpa_scan exited early");
                log_file_tail("wpa_scan_early", ZVP_SHARE_WPA_LOG);
                break;
            }
            if (probe_any_wpa_ctrl(ctrl_sock, sizeof(ctrl_sock))) break;
            usleep(100000);
        }
    }

    int rc = -EIO;
    if (ctrl_sock[0] && !__atomic_load_n(&s_worker_cancel, __ATOMIC_ACQUIRE) && !zvp_runtime_is_power_quiescing()) {
        /* 使用堆缓冲避免占用工作线程 192KiB 栈，防止 5G+2.4G 结果超过 4KiB 被截断 */
        const size_t reply_cap = 16384u;
        char *reply = (char *)malloc(reply_cap);
        if (!reply) {
            rc = -ENOMEM;
        } else {
            bool scan_sent = false;
            for (int stry = 0; stry < 4; ++stry) {
                if (__atomic_load_n(&s_worker_cancel, __ATOMIC_ACQUIRE) || zvp_runtime_is_power_quiescing()) {
                    rc = -ECANCELED;
                    break;
                }
                reply[0] = '\0';
                int qrc = wpa_ctrl_query(ctrl_sock, "SCAN", reply, reply_cap);
                zvp_logf("[share] SCAN attempt=%d rc=%d reply='%s'", stry, qrc, reply);
                if (qrc == 0 && (strstr(reply, "OK") != NULL || strstr(reply, "FAIL-BUSY") != NULL)) {
                    scan_sent = true;
                    break;
                }
                usleep(350000);
            }

            if (scan_sent) {
                uint32_t best_cnt = 0u;
                uint32_t last_len = 0u;
                bool seen_5g = false;
                /* 全频段 (2.4G + 5G 含 36..64 与 149..165) 最长等待约 6.0s；未见 5G 前不提前退出 */
                for (int p = 0; p < 10; ++p) {
                    bool cancelled = false;
                    for (int sl = 0; sl < 6; ++sl) {
                        if (__atomic_load_n(&s_worker_cancel, __ATOMIC_ACQUIRE) || zvp_runtime_is_power_quiescing()) {
                            cancelled = true;
                            break;
                        }
                        usleep(100000);
                    }
                    if (cancelled) {
                        rc = -ECANCELED;
                        break;
                    }
                    reply[0] = '\0';
                    if (wpa_ctrl_query(ctrl_sock, "SCAN_RESULTS", reply, reply_cap) == 0 && reply[0]) {
                        size_t rlen = strlen(reply);
                        uint32_t c = zvp_share_parse_scan_results(reply, out_items, max_items);
                        best_cnt = c;
                        last_len = (uint32_t)rlen;
                        rc = 0;
                        seen_5g = false;
                        for (uint32_t k = 0u; k < c; ++k) {
                            if (out_items[k].freq >= 5000u) { seen_5g = true; break; }
                        }
                        if (seen_5g && p >= 5) break;
                    }
                }
                if (rc != -ECANCELED) {
                    log_scan_freqs_summary(reply);
                    log_wl_scanresults_band_count();
                    uint32_t c24 = 0u, c5 = 0u;
                    for (uint32_t i = 0u; i < best_cnt; ++i) {
                        if (out_items[i].freq >= 5000u) c5++;
                        else c24++;
                    }
                    *out_count = best_cnt;
                    zvp_logf("[share] Wi-Fi scan done rc=%d total=%u (2.4g=%u 5g=%u) raw=%uB via %s",
                             rc, (unsigned)best_cnt, (unsigned)c24, (unsigned)c5,
                             (unsigned)last_len, ctrl_sock);
                }
            } else if (rc != -ECANCELED) {
                log_file_tail("wpa_scan_fail", ZVP_SHARE_WPA_LOG);
            }
            free(reply);
        }
    } else if (!__atomic_load_n(&s_worker_cancel, __ATOMIC_ACQUIRE) && !zvp_runtime_is_power_quiescing()) {
        zvp_logf("[share] Wi-Fi scan failed: no live wpa ctrl socket");
        log_file_tail("wpa_scan_nosock", ZVP_SHARE_WPA_LOG);
    }

    if (temp_started) {
        kill_managed_pid(&s_wpa_pid, "wpa_scan");
        (void)unlink(ZVP_SHARE_WPA_RUN_DIR "/wlan0");
        if (!s_started_by_us) {
            if (has_net_if("wlan0")) {
                (void)set_if_down("wlan0");
            }
            (void)hw_power_down_wifi(true);
        }
    }
    pthread_mutex_unlock(&s_wifi_lock);
    return rc;
}

static int share_plat_wifi_up(const zvp_share_config_t *cfg,
                              char *out_ip, size_t ip_cap,
                              char *out_ssid, size_t ssid_cap,
                              char *out_err, size_t err_cap)
{
    if (!cfg) return -EINVAL;
    pthread_mutex_lock(&s_wifi_lock);

    /* 借鉴 zvp_wifi_shell.c：若原厂 Wi-Fi 已连接并获得局域网 IPv4，STA 模式下直接复用；
     * 但若已配置目标 STA SSID 且检测到的只是原厂 Wi-Fi Direct (p2p*) AP 接口，则不可复用，
     * 先安全卸载驱动再走 wlan0 STA 连接目标热点。 */
    if (cfg->wifi_mode == ZVP_SHARE_WIFI_STA) {
        char ex_ip[32] = { 0 }, ex_if[24] = { 0 };
        if (!s_started_by_us && detect_existing_ipv4(ex_ip, sizeof(ex_ip), ex_if, sizeof(ex_if))) {
            bool is_p2p = (strncmp(ex_if, "p2p", 3) == 0);
            if (!(is_p2p && cfg->sta_ssid[0] != '\0')) {
                snprintf(out_ip, ip_cap, "%s", ex_ip);
                snprintf(out_ssid, ssid_cap, "%s", cfg->sta_ssid[0] ? cfg->sta_ssid : ex_if);
                zvp_logf("[share] reusing existing Wi-Fi %s (%s)", ex_if, ex_ip);
                pthread_mutex_unlock(&s_wifi_lock);
                share_upm_acquire_no_sleep();
                return 0;
            }
            zvp_logf("[share] STA mode skipping stock %s (%s), tearing down before connecting %s",
                     ex_if, ex_ip, cfg->sta_ssid);
            (void)hw_power_down_wifi(true);
            usleep(200000);
        }
    }

    share_upm_acquire_no_sleep();

    (void)ensure_dir_p(ZVP_SHARE_RUN_DIR, 0755);
    (void)ensure_dir_p(ZVP_SHARE_WPA_RUN_DIR, 0755);
    (void)unlink(ZVP_SHARE_WPA_LOG);
    (void)unlink("/tmp/zvp_net/wl.log");
    kill_managed_pid(&s_dhcpd_pid, "dhcpd_prev");
    kill_managed_pid(&s_wpa_pid, "wpa_prev");

    int rc = hw_power_and_load_wifi(cfg->wifi_mode != ZVP_SHARE_WIFI_STA);
    if (rc != 0) {
        snprintf(out_err, err_cap, "BCM4339 power/driver init failed (%d)", rc);
        (void)hw_power_down_wifi(true);
        pthread_mutex_unlock(&s_wifi_lock);
        share_upm_release_no_sleep(false);
        return rc;
    }
    s_started_by_us = true;

    if (cfg->wifi_mode == ZVP_SHARE_WIFI_STA) {
        rc = start_sta_mode(cfg, out_ip, ip_cap, out_ssid, ssid_cap, out_err, err_cap);
    } else {
        rc = start_ap_mode(cfg, out_ip, ip_cap, out_ssid, ssid_cap, out_err, err_cap);
    }

    if (rc != 0) {
        pthread_mutex_unlock(&s_wifi_lock);
        (void)share_plat_wifi_down();
        return rc;
    }

    pthread_mutex_unlock(&s_wifi_lock);
    return 0;
}

typedef struct share_async_arg {
    zvp_share_ctx_t *ctx;
    bool enable;
} share_async_arg_t;

static void *share_worker_thread(void *arg)
{
    share_async_arg_t *req = (share_async_arg_t *)arg;
    zvp_share_ctx_t *ctx = req->ctx;
    bool enable = req->enable;
    free(req);

    if (enable) {
        char ip[32] = { 0 };
        char ssid[36] = { 0 };
        char err[ZVP_SHARE_STATUS_LEN] = { 0 };
        zvp_share_config_t cfg_copy = ctx->cfg;
        int rc = share_plat_wifi_up(&cfg_copy, ip, sizeof(ip), ssid, sizeof(ssid), err, sizeof(err));
        if (!s_worker_cancel) {
            if (rc == 0) {
                (void)zvp_share_refresh_media(ctx);
            }
            zvp_share_complete_async(ctx, true, rc, ip, ssid, err);
        }
    } else {
        /* 严格按先应用层服务后网卡下电顺序关闭，避免断网后 libcurl/socket 阻塞在 pthread_join */
        zvp_logf("[share] async stop begin: stopping ftp/http");
        if (ctx->ops.ftp_stop) ctx->ops.ftp_stop();
        if (ctx->ops.http_stop) ctx->ops.http_stop();
        zvp_logf("[share] async stop services done, powering down Wi-Fi");
        int rc = share_plat_wifi_down();
        zvp_logf("[share] async stop done rc=%d", rc);
        if (!s_worker_cancel) {
            zvp_share_complete_async(ctx, false, rc, NULL, NULL, "wifi_down failed");
        }
    }
#if defined(__GNUC__)
    __sync_synchronize();
#endif
    s_worker_running = false;
    return NULL;
}

typedef int (*fn_pthread_create_t)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
typedef int (*fn_pthread_join_t)(pthread_t, void **);
typedef int (*fn_pthread_attr_init_t)(pthread_attr_t *);
typedef int (*fn_pthread_attr_setstack_t)(pthread_attr_t *, size_t);
typedef int (*fn_pthread_attr_destroy_t)(pthread_attr_t *);

static int share_plat_async_request(zvp_share_ctx_t *ctx, bool enable)
{
    if (!ctx) return -EINVAL;
    fn_pthread_create_t fn_create = (fn_pthread_create_t)dlsym(RTLD_DEFAULT, "pthread_create");
    fn_pthread_join_t fn_join = (fn_pthread_join_t)dlsym(RTLD_DEFAULT, "pthread_join");
    if (!fn_create || !fn_join) return -ENOSYS;

    pthread_mutex_lock(&s_ctl_lock);
    if (s_worker_running) {
        pthread_mutex_unlock(&s_ctl_lock);
        return -EBUSY;
    }
    if (s_worker_active) {
        (void)fn_join(s_worker_tid, NULL);
        s_worker_active = false;
    }
    __atomic_store_n(&s_worker_cancel, false, __ATOMIC_RELEASE);

    share_async_arg_t *arg = (share_async_arg_t *)malloc(sizeof(*arg));
    if (!arg) {
        pthread_mutex_unlock(&s_ctl_lock);
        return -ENOMEM;
    }
    arg->ctx = ctx;
    arg->enable = enable;

    s_worker_running = true;
    fn_pthread_attr_init_t fn_ai = (fn_pthread_attr_init_t)dlsym(RTLD_DEFAULT, "pthread_attr_init");
    fn_pthread_attr_setstack_t fn_as = (fn_pthread_attr_setstack_t)dlsym(RTLD_DEFAULT, "pthread_attr_setstacksize");
    fn_pthread_attr_destroy_t fn_ad = (fn_pthread_attr_destroy_t)dlsym(RTLD_DEFAULT, "pthread_attr_destroy");
    pthread_attr_t attr;
    bool use_attr = (fn_ai && fn_as && fn_ai(&attr) == 0);
    if (use_attr) (void)fn_as(&attr, 262144u);
    int rc = fn_create(&s_worker_tid, use_attr ? &attr : NULL, share_worker_thread, arg);
    if (use_attr && fn_ad) (void)fn_ad(&attr);
    if (rc != 0) {
        s_worker_running = false;
        free(arg);
        pthread_mutex_unlock(&s_ctl_lock);
        return -rc;
    }
    s_worker_active = true;
    pthread_mutex_unlock(&s_ctl_lock);
    return 0;
}

static void share_plat_shutdown_internal(bool allow_fork)
{
    fn_pthread_join_t fn_join = (fn_pthread_join_t)dlsym(RTLD_DEFAULT, "pthread_join");
    __atomic_store_n(&s_worker_cancel, true, __ATOMIC_RELEASE);
    pthread_mutex_lock(&s_ctl_lock);
    if (s_worker_active && fn_join) {
        (void)fn_join(s_worker_tid, NULL);
        s_worker_active = false;
    }
    zvp_share_ftp_stop();
    zvp_share_http_stop();
    (void)share_plat_wifi_down_ex(allow_fork);
    __atomic_store_n(&s_worker_cancel, false, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&s_ctl_lock);
}

bool zvp_share_plat_is_wifi_active(void)
{
    return s_hw_owned_by_us || s_started_by_us || s_worker_running ||
           s_wpa_pid > 1 || s_dhcpd_pid > 1 || s_pump_started;
}

void zvp_share_plat_quiesce(void)
{
    share_plat_shutdown_internal(false);
}

void zvp_share_plat_shutdown(void)
{
    share_plat_shutdown_internal(true);
}

void zvp_share_plat_on_resume(void)
{
    if (!__atomic_load_n(&s_upm_need_release_on_resume, __ATOMIC_ACQUIRE)) {
        return;
    }
    share_upm_release_no_sleep(false);
}

static int fsys_find_first_any(const char *dir_path, uint8_t *find_info, char *used_pat, size_t pat_cap)
{
    static const char *const k_globs[] = { "*.*", "*" };
    for (size_t g = 0u; g < sizeof(k_globs) / sizeof(k_globs[0]); ++g) {
        char pat[96];
        int pn = snprintf(pat, sizeof(pat), "%s/%s", dir_path, k_globs[g]);
        if (pn <= 0 || (size_t)pn >= sizeof(pat)) continue;
        memset(find_info, 0, 2088u);
        int rc = s_fs_first(pat, 0x80u, find_info);
        if (rc == 0) {
            if (used_pat && pat_cap > 0u) snprintf(used_pat, pat_cap, "%s", pat);
            return 0;
        }
    }
    return -1;
}

static void decode_fsys_time_fields(const uint8_t *base_4u16, zvp_share_media_item_t *out)
{
    if (!base_4u16 || !out) return;
    uint16_t c_date = 0u, c_time = 0u, m_date = 0u, m_time = 0u;
    memcpy(&c_date, base_4u16 + 0u, 2u);
    memcpy(&c_time, base_4u16 + 2u, 2u);
    memcpy(&m_date, base_4u16 + 4u, 2u);
    memcpy(&m_time, base_4u16 + 6u, 2u);
    if (!zvp_share_decode_fat_datetime(m_date, m_time, out)) {
        (void)zvp_share_decode_fat_datetime(c_date, c_time, out);
    }
}

static void scan_media_folder(const char *dir_path, const char *folder_label,
                              zvp_share_media_vec_t *io_vec, uint32_t max_items,
                              uint8_t force_kind,
                              uint8_t *fi_file,
                              int *io_debug_logged, uint32_t *io_skip_empty, bool verbose_log)
{
    if (!dir_path || !folder_label || !io_vec || !fi_file || io_vec->count >= max_items) {
        return;
    }
    char used_pat[96] = { 0 };
    if (fsys_find_first_any(dir_path, fi_file, used_pat, sizeof(used_pat)) != 0) {
        if (verbose_log) zvp_logf("[share] scan folder empty/err: %s", dir_path);
        return;
    }
    uint32_t added = 0u;
    do {
        const char *fname = NULL;
        memcpy(&fname, fi_file, sizeof(fname));
        uint8_t fattr = fi_file[38u];
        if (!fname || !fname[0] || strcmp(fname, ".") == 0 || strcmp(fname, "..") == 0) {
            continue;
        }
        if ((fattr & (0x10u | 0x08u)) != 0u) {
            continue;
        }
        zvp_share_media_kind_t kind = zvp_share_classify_media(fname);
        if (force_kind != 0u) {
            if (kind != ZVP_MEDIA_JPG) {
                continue;
            }
            kind = (zvp_share_media_kind_t)force_kind;
        } else if (kind == ZVP_MEDIA_OTHER) {
            continue;
        }

        zvp_share_media_item_t it;
        memset(&it, 0, sizeof(it));
        snprintf(it.folder, sizeof(it.folder), "%s", folder_label);
        snprintf(it.name, sizeof(it.name), "%s", fname);
        snprintf(it.path, sizeof(it.path), "%s/%s", dir_path, fname);
        it.kind = (uint8_t)kind;

        /* 直接从 PrFILE2 find_info (+8=u64 size, +16..23=cdate/ctime/mdate/mtime) 提取，
         * 避免对 1000+ 文件逐个跨核调用 Fsys_Stat */
        memcpy(&it.size_bytes, fi_file + 8u, 8u);
        if (it.size_bytes == 0u) {
            /* 过滤 Sony 删空视频/未落盘后残留的 0B 幽灵目录项 (如 C0067.MP4 0B) */
            if (io_skip_empty) (*io_skip_empty)++;
            continue;
        }
        decode_fsys_time_fields(fi_file + 16u, &it);

        if (verbose_log && io_debug_logged && *io_debug_logged < 3) {
            uint16_t cd = 0u, ct = 0u, md = 0u, mt = 0u;
            memcpy(&cd, fi_file + 16u, 2u);
            memcpy(&ct, fi_file + 18u, 2u);
            memcpy(&md, fi_file + 20u, 2u);
            memcpy(&mt, fi_file + 22u, 2u);
            zvp_logf("[share] sample %s size=%llu dt=%04u-%02u-%02u %02u:%02u:%02u (raw cd=%04x ct=%04x md=%04x mt=%04x)",
                     it.path, (unsigned long long)it.size_bytes,
                     (unsigned)it.year, (unsigned)it.month, (unsigned)it.day,
                     (unsigned)it.hour, (unsigned)it.min, (unsigned)it.sec,
                     (unsigned)cd, (unsigned)ct, (unsigned)md, (unsigned)mt);
            (*io_debug_logged)++;
        }

        if (zvp_share_media_vec_push(io_vec, &it, max_items) != 0) {
            break;
        }
        added++;
    } while (io_vec->count < max_items && s_fs_next(fi_file) == 0);
    if (verbose_log) zvp_logf("[share] scan %s -> +%u items", used_pat, (unsigned)added);
}

static int share_plat_scan_dcim(zvp_share_media_vec_t *io_vec, uint32_t max_items)
{
    if (!io_vec || max_items == 0u) return -EINVAL;
    io_vec->count = 0u;

    zvp_hal_fsys_io_lock();
    resolve_fsys();
    if (!s_fs_mounts || !s_fs_first || !s_fs_next) {
        zvp_hal_fsys_io_unlock();
        return -ENOSYS;
    }

    uint8_t *fi_dir = (uint8_t *)calloc(1u, 2088u);
    uint8_t *fi_file = (uint8_t *)calloc(1u, 2088u);
    if (!fi_dir || !fi_file) {
        free(fi_dir);
        free(fi_file);
        zvp_hal_fsys_io_unlock();
        return -ENOMEM;
    }

    static uint64_t s_last_scan_log_ms = 0u;
    static uint32_t s_last_scan_total = 0xFFFFFFFFu;
    uint64_t now_ms = zvp_monotonic_ms();
    bool verbose_log = (s_last_scan_total == 0xFFFFFFFFu) || (now_ms - s_last_scan_log_ms >= 30000u);

    uint32_t drives = s_fs_mounts();
    uint32_t skipped_empty = 0u;
    int debug_logged = 0;
    if (verbose_log) zvp_logf("[share] scan_media drives=0x%x max=%u", (unsigned)drives, (unsigned)max_items);

    /* 优先扫描 A:..Z: 中非 B: 的扩展卡驱动器，若空则兜底检查 B: */
    for (int pass = 0; pass < 2 && io_vec->count < max_items; ++pass) {
        for (uint32_t d = 0u; d < 26u && io_vec->count < max_items; ++d) {
            if ((drives & (1u << d)) == 0u) continue;
            if ((pass == 0 && d == 1u) || (pass == 1 && d != 1u)) continue;

            /* 1) 先扫描 XAVC S 视频目录 PRIVATE/M4ROOT/CLIP (*.MP4)，确保大卡海量照片永不挤占视频名额 */
            char clip_root[40];
            snprintf(clip_root, sizeof(clip_root), "%c:/PRIVATE/M4ROOT/CLIP", (char)('A' + d));
            scan_media_folder(clip_root, "CLIP", io_vec, max_items, 0u,
                              fi_file, &debug_logged, &skipped_empty, verbose_log);

            /* 2) 扫描插件扩展成片目录：双重曝光 / Live 实况 / 人像美颜（确保不被海量 DCIM 挤占） */
            static const struct {
                const char *rel;
                const char *label;
                uint8_t     kind;
            } k_zvp_dirs[] = {
                { "ZVP/DOUBLE", "DOUBLE", (uint8_t)ZVP_MEDIA_DOUBLE },
                { "ZVP/LIVE",   "LIVE",   (uint8_t)ZVP_MEDIA_LIVE },
                { "ZVP/BEAUTY", "BEAUTY", (uint8_t)ZVP_MEDIA_BEAUTY },
            };
            for (size_t z = 0u; z < (sizeof(k_zvp_dirs) / sizeof(k_zvp_dirs[0])) && io_vec->count < max_items; ++z) {
                char zvp_dir[40];
                snprintf(zvp_dir, sizeof(zvp_dir), "%c:/%s", (char)('A' + d), k_zvp_dirs[z].rel);
                scan_media_folder(zvp_dir, k_zvp_dirs[z].label, io_vec, max_items, k_zvp_dirs[z].kind,
                                  fi_file, &debug_logged, &skipped_empty, verbose_log);
            }

            /* 3) 再收集 DCIM 下全部子目录名，避免嵌套调用 Fsys_FindFirst 覆盖游标 */
            if (io_vec->count >= max_items) continue;
            char dcim_root[24];
            snprintf(dcim_root, sizeof(dcim_root), "%c:/DCIM", (char)('A' + d));
            char sub_dirs[64][32];
            uint32_t sub_cnt = 0u;
            char used_pat[96] = { 0 };
            if (fsys_find_first_any(dcim_root, fi_dir, used_pat, sizeof(used_pat)) == 0) {
                do {
                    const char *sub_name = NULL;
                    memcpy(&sub_name, fi_dir, sizeof(sub_name));
                    uint8_t sub_attr = fi_dir[38u];
                    if (!sub_name || !sub_name[0] || strcmp(sub_name, ".") == 0 || strcmp(sub_name, "..") == 0) {
                        continue;
                    }
                    if ((sub_attr & 0x10u) == 0u) {
                        continue;
                    }
                    if (sub_cnt < 64u) {
                        snprintf(sub_dirs[sub_cnt], sizeof(sub_dirs[sub_cnt]), "%s", sub_name);
                        sub_cnt++;
                    }
                } while (s_fs_next(fi_dir) == 0);
                if (verbose_log) zvp_logf("[share] scan %s -> %u subdirs", used_pat, (unsigned)sub_cnt);
            } else if (verbose_log) {
                zvp_logf("[share] scan %s no match", dcim_root);
            }

            /* 逐个扫描 DCIM 子目录中的 JPG/ARW */
            for (uint32_t s = 0u; s < sub_cnt && io_vec->count < max_items; ++s) {
                char folder_path[64];
                snprintf(folder_path, sizeof(folder_path), "%s/%s", dcim_root, sub_dirs[s]);
                scan_media_folder(folder_path, sub_dirs[s], io_vec, max_items, 0u,
                                  fi_file, &debug_logged, &skipped_empty, verbose_log);
            }
        }
    }

    if (verbose_log || io_vec->count != s_last_scan_total) {
        zvp_logf("[share] scan_media done total=%u cap=%u skipped_empty=%u",
                 (unsigned)io_vec->count, (unsigned)io_vec->capacity, (unsigned)skipped_empty);
        s_last_scan_log_ms = now_ms;
        s_last_scan_total = io_vec->count;
    }

    free(fi_dir);
    free(fi_file);
    zvp_hal_fsys_io_unlock();
    return 0;
}

/* 边拍边推专用轻量快扫：跳过 M4ROOT/CLIP 和历史空目录，仅扫描最新 DCIM 子目录 */
int zvp_share_plat_scan_latest_photos(zvp_share_media_vec_t *io_vec, uint32_t max_items,
                                      const char *cached_dir, char *out_dir, size_t out_dir_cap)
{
    if (!io_vec || max_items == 0u) return -EINVAL;
    io_vec->count = 0u;

    zvp_hal_fsys_io_lock();
    resolve_fsys();
    if (!s_fs_mounts || !s_fs_first || !s_fs_next) {
        zvp_hal_fsys_io_unlock();
        return -ENOSYS;
    }
    uint8_t *fi_dir = (uint8_t *)calloc(1u, 2088u);
    uint8_t *fi_file = (uint8_t *)calloc(1u, 2088u);
    if (!fi_dir || !fi_file) {
        free(fi_dir);
        free(fi_file);
        zvp_hal_fsys_io_unlock();
        return -ENOMEM;
    }

    char target_dir[64] = { 0 };
    char target_label[32] = { 0 };
    if (cached_dir && cached_dir[0]) {
        snprintf(target_dir, sizeof(target_dir), "%s", cached_dir);
        const char *sl = strrchr(target_dir, '/');
        snprintf(target_label, sizeof(target_label), "%s", sl ? (sl + 1) : target_dir);
    } else {
        uint32_t drives = s_fs_mounts();
        for (int pass = 0; pass < 2 && !target_dir[0]; ++pass) {
            for (uint32_t d = 0u; d < 26u && !target_dir[0]; ++d) {
                if ((drives & (1u << d)) == 0u) continue;
                if ((pass == 0 && d == 1u) || (pass == 1 && d != 1u)) continue;
                char dcim_root[24];
                snprintf(dcim_root, sizeof(dcim_root), "%c:/DCIM", (char)('A' + d));
                char used_pat[96] = { 0 };
                char best_name[32] = { 0 };
                if (fsys_find_first_any(dcim_root, fi_dir, used_pat, sizeof(used_pat)) == 0) {
                    do {
                        const char *sub_name = NULL;
                        memcpy(&sub_name, fi_dir, sizeof(sub_name));
                        uint8_t sub_attr = fi_dir[38u];
                        if (!sub_name || !sub_name[0] || strcmp(sub_name, ".") == 0 || strcmp(sub_name, "..") == 0) {
                            continue;
                        }
                        if ((sub_attr & 0x10u) == 0u) continue;
                        if (sub_name[0] >= '0' && sub_name[0] <= '9') {
                            if (!best_name[0] || strcmp(sub_name, best_name) > 0) {
                                snprintf(best_name, sizeof(best_name), "%s", sub_name);
                            }
                        }
                    } while (s_fs_next(fi_dir) == 0);
                }
                if (best_name[0]) {
                    snprintf(target_dir, sizeof(target_dir), "%s/%s", dcim_root, best_name);
                    snprintf(target_label, sizeof(target_label), "%s", best_name);
                }
            }
        }
    }

    int debug_logged = 0;
    uint32_t skipped_empty = 0u;
    int rc = -ENOENT;
    if (target_dir[0]) {
        scan_media_folder(target_dir, target_label, io_vec, max_items, 0u,
                          fi_file, &debug_logged, &skipped_empty, false);
        if (out_dir && out_dir_cap > 0u) {
            snprintf(out_dir, out_dir_cap, "%s", target_dir);
        }
        rc = 0;
    }

    free(fi_dir);
    free(fi_file);
    zvp_hal_fsys_io_unlock();
    return rc;
}

static int fs_entry_cmp(const void *a, const void *b)
{
    const zvp_share_fs_entry_t *ea = (const zvp_share_fs_entry_t *)a;
    const zvp_share_fs_entry_t *eb = (const zvp_share_fs_entry_t *)b;
    if (ea->is_dir != eb->is_dir) {
        return eb->is_dir - ea->is_dir; /* 目录优先 */
    }
    return strcasecmp(ea->name, eb->name);
}

static int share_plat_list_dir(const char *dir_path,
                               zvp_share_fs_entry_t *out_items,
                               uint32_t max_items,
                               uint32_t *out_count)
{
    if (!out_items || max_items == 0u || !out_count) return -EINVAL;
    *out_count = 0u;

    zvp_hal_fsys_io_lock();
    resolve_fsys();
    if (!s_fs_mounts || !s_fs_first || !s_fs_next) {
        zvp_hal_fsys_io_unlock();
        return -ENOSYS;
    }

    uint32_t drives = s_fs_mounts();
    uint32_t count = 0u;

    /* 虚拟根路径：返回所有已挂载盘符（优先 A: 等非 B: 扩展卡，B: 放后） */
    if (!dir_path || !dir_path[0] || strcmp(dir_path, "/") == 0) {
        for (int pass = 0; pass < 2 && count < max_items; ++pass) {
            for (uint32_t d = 0u; d < 26u && count < max_items; ++d) {
                if ((drives & (1u << d)) == 0u) continue;
                if ((pass == 0 && d == 1u) || (pass == 1 && d != 1u)) continue;
                zvp_share_fs_entry_t *it = &out_items[count++];
                memset(it, 0, sizeof(*it));
                snprintf(it->name, sizeof(it->name), "%c:/", (char)('A' + d));
                snprintf(it->path, sizeof(it->path), "%c:/", (char)('A' + d));
                it->is_dir = 1u;
                it->kind = (uint8_t)ZVP_MEDIA_OTHER;
            }
        }
        zvp_hal_fsys_io_unlock();
        *out_count = count;
        return 0;
    }

    size_t dlen = strlen(dir_path);
    if (dlen < 3u || dlen >= 120u ||
        dir_path[0] < 'A' || dir_path[0] > 'Z' || dir_path[1] != ':' || dir_path[2] != '/' ||
        strstr(dir_path, "..") != NULL || strchr(dir_path, '\\') != NULL) {
        zvp_hal_fsys_io_unlock();
        return -EINVAL;
    }
    uint32_t drv_bit = 1u << (uint32_t)(dir_path[0] - 'A');
    if ((drives & drv_bit) == 0u) {
        zvp_hal_fsys_io_unlock();
        return -ENOENT;
    }

    char clean_dir[120];
    snprintf(clean_dir, sizeof(clean_dir), "%s", dir_path);
    size_t clen = strlen(clean_dir);
    while (clen > 2u && clean_dir[clen - 1u] == '/') {
        clean_dir[--clen] = '\0';
    }
    /* Sony Fsys_FindFirst 根目录传 "A:"，配合通配符扫描 */
    uint8_t *fi = (uint8_t *)calloc(1u, 2088u);
    if (!fi) {
        zvp_hal_fsys_io_unlock();
        return -ENOMEM;
    }

    char used_pat[128] = { 0 };
    if (fsys_find_first_any(clean_dir, fi, used_pat, sizeof(used_pat)) == 0) {
        do {
            const char *fname = NULL;
            memcpy(&fname, fi, sizeof(fname));
            uint8_t fattr = fi[38u];
            if (!fname || !fname[0] || strcmp(fname, ".") == 0 || strcmp(fname, "..") == 0) {
                continue;
            }
            if ((fattr & 0x08u) != 0u) { /* 卷标 */
                continue;
            }
            bool is_dir = ((fattr & 0x10u) != 0u);
            zvp_share_fs_entry_t *it = &out_items[count];
            memset(it, 0, sizeof(*it));
            snprintf(it->name, sizeof(it->name), "%s", fname);
            snprintf(it->path, sizeof(it->path), "%s/%s", clean_dir, fname);
            it->is_dir = is_dir ? 1u : 0u;
            it->kind = is_dir ? (uint8_t)ZVP_MEDIA_OTHER : (uint8_t)zvp_share_classify_media_path(it->path);
            if (!is_dir) {
                memcpy(&it->size_bytes, fi + 8u, 8u);
            }
            count++;
        } while (count < max_items && s_fs_next(fi) == 0);
    }

    free(fi);
    zvp_hal_fsys_io_unlock();
    if (count > 1u) {
        qsort(out_items, count, sizeof(out_items[0]), fs_entry_cmp);
    }
    *out_count = count;
    return 0;
}

static int share_plat_open_ro(const char *path, int *out_fh)
{
    if (!path || !out_fh) return -EINVAL;
    zvp_hal_fsys_io_lock();
    resolve_fsys();
    int fh = -1;
#if ZVP_FEAT_PB_FOCUS
    zvp_pb_focus_set_internal_open_tid((unsigned long)(uintptr_t)pthread_self());
#endif
    int rc = s_fs_open ? s_fs_open(path, &fh, 0u) : -ENOSYS;
#if ZVP_FEAT_PB_FOCUS
    zvp_pb_focus_set_internal_open_tid(0u);
#endif
    zvp_hal_fsys_io_unlock();
    if (rc != 0 || fh < 0) return rc ? rc : -ENOENT;
    *out_fh = fh;
    return 0;
}

static int share_plat_read_ro(int fh, void *buf, uint32_t size)
{
    zvp_hal_fsys_io_lock();
    resolve_fsys();
    int rc = s_fs_read ? s_fs_read(fh, buf, size) : -ENOSYS;
    zvp_hal_fsys_io_unlock();
    return rc;
}

static int share_plat_seek_ro(int fh, int64_t offset, int whence, int64_t *out_pos)
{
    zvp_hal_fsys_io_lock();
    resolve_fsys();
    int64_t pos = 0;
    int rc = s_fs_seek ? s_fs_seek(fh, offset, whence, &pos) : -ENOSYS;
    zvp_hal_fsys_io_unlock();
    if (out_pos) *out_pos = pos;
    return rc;
}

static int share_plat_close_ro(int fh)
{
    zvp_hal_fsys_io_lock();
    resolve_fsys();
    int rc = s_fs_close ? s_fs_close(fh) : -ENOSYS;
    zvp_hal_fsys_io_unlock();
    return rc;
}

static int share_plat_stat_path(const char *path, uint64_t *out_size, zvp_share_media_item_t *opt_time)
{
    if (!path || !out_size) return -EINVAL;
    zvp_hal_fsys_io_lock();
    resolve_fsys();
    if (!s_fs_stat) {
        zvp_hal_fsys_io_unlock();
        return -ENOSYS;
    }
    uint8_t st32[32] = { 0 };
    int rc = s_fs_stat(path, st32);
    zvp_hal_fsys_io_unlock();
    if (rc == 0) {
        memcpy(out_size, st32, 8u);
        if (opt_time) {
            decode_fsys_time_fields(st32 + 8u, opt_time);
        }
    }
    return rc;
}

static int share_plat_load_ini(char *buf, size_t cap, size_t *out_len)
{
    if (!buf || cap == 0u || !out_len) return -EINVAL;
    int fd = open(ZVP_SHARE_INI_PATH, O_RDONLY);
    if (fd < 0) return -errno;
    ssize_t n = read(fd, buf, cap);
    close(fd);
    if (n < 0) return -EIO;
    *out_len = (size_t)n;
    return 0;
}

static int share_plat_save_ini(const char *buf, size_t len)
{
    if (!buf) return -EINVAL;
    if (ensure_dir_p(ZVP_SHARE_INI_DIR, 0755) != 0) return -EIO;
    const char *tmp_path = ZVP_SHARE_INI_PATH ".tmp";
    int rc = write_text_file(tmp_path, buf, len);
    if (rc != 0) return rc;
    if (rename(tmp_path, ZVP_SHARE_INI_PATH) != 0) {
        int e = -errno;
        (void)unlink(tmp_path);
        return e;
    }
    return 0;
}

static void share_plat_delete_ini(void)
{
    (void)unlink(ZVP_SHARE_INI_PATH);
    (void)unlink(ZVP_SHARE_INI_PATH ".tmp");
    (void)unlink(ZVP_SHARE_INI_DIR "/.share.ini.tmp");
}

int zvp_bridge_init_share_ops(zvp_share_platform_ops_t *out_ops)
{
    if (!out_ops) return -1;
    memset(out_ops, 0, sizeof(*out_ops));
    out_ops->wifi_up             = share_plat_wifi_up;
    out_ops->wifi_down           = share_plat_wifi_down;
    out_ops->async_request       = share_plat_async_request;
    out_ops->scan_wifi           = share_plat_scan_wifi;
    out_ops->import_sd_wifi_conf = share_plat_import_sd_wifi_conf;
    out_ops->http_start       = zvp_share_http_start;
    out_ops->http_stop        = zvp_share_http_stop;
    out_ops->ftp_start        = zvp_share_ftp_start;
    out_ops->ftp_stop         = zvp_share_ftp_stop;
    out_ops->ftp_enqueue      = zvp_share_ftp_enqueue;
    out_ops->ftp_push_pending = zvp_share_ftp_push_pending;
    out_ops->scan_dcim     = share_plat_scan_dcim;
    out_ops->list_dir      = share_plat_list_dir;
    out_ops->open_ro       = share_plat_open_ro;
    out_ops->read_ro       = share_plat_read_ro;
    out_ops->seek_ro       = share_plat_seek_ro;
    out_ops->close_ro      = share_plat_close_ro;
    out_ops->stat_path     = share_plat_stat_path;
    out_ops->load_ini      = share_plat_load_ini;
    out_ops->save_ini      = share_plat_save_ini;
    out_ops->delete_ini    = share_plat_delete_ini;
    out_ops->mono_ms       = zvp_monotonic_ms;
    out_ops->log_msg       = share_plat_log;
    return 0;
}

int zvp_share_resolve_clip_path(const char *clip_name, char *out_path, size_t cap)
{
    if (!clip_name || !clip_name[0] || !out_path || cap == 0u) return -EINVAL;
    out_path[0] = '\0';
    char base[64];
    snprintf(base, sizeof(base), "%s", clip_name);
    char *dot = strrchr(base, '.');
    if (dot && (strcasecmp(dot, ".MP4") == 0 || strcasecmp(dot, ".XML") == 0)) {
        *dot = '\0';
    }
    char cand[128];
    for (int d = 0; d < 2; ++d) {
        snprintf(cand, sizeof(cand), "%c:/PRIVATE/M4ROOT/CLIP/%s.MP4", (char)('A' + d), base);
        uint64_t sz = 0u;
        if (share_plat_stat_path(cand, &sz, NULL) == 0 && sz > 0u) {
            snprintf(out_path, cap, "%s", cand);
            return 0;
        }
    }
    return -ENOENT;
}

int zvp_share_resolve_dcf_path(uint32_t dir_num, uint32_t file_num, char *out_path, size_t cap)
{
    if (dir_num < 1u || dir_num > 999u || file_num < 1u || file_num > 9999u ||
        !out_path || cap == 0u) {
        return -EINVAL;
    }
    out_path[0] = '\0';
    static const char *const k_pats[4] = {
        "%c:/DCIM/%03uMSDCF/_DSC%04u.JPG",
        "%c:/DCIM/%03uMSDCF/DSC0%04u.JPG",
        "%c:/DCIM/%03uMSDCF/_DSC%04u.HIF",
        "%c:/DCIM/%03uMSDCF/_DSC%04u.ARW",
    };
    char cand[128];
    for (int d = 0; d < 2; ++d) {
        char drv = (char)('A' + d);
        for (int p = 0; p < 4; ++p) {
            snprintf(cand, sizeof(cand), k_pats[p], drv, (unsigned)dir_num, (unsigned)file_num);
            uint64_t sz = 0u;
            if (share_plat_stat_path(cand, &sz, NULL) == 0 && sz > 0u) {
                snprintf(out_path, cap, "%s", cand);
                return 0;
            }
        }
    }
    /* 回退：扫描非标准前缀目录（如 107_FUJI）并匹配文件名末尾 4 位编号 */
    char dir_pfx[8];
    char num_sfx[8];
    snprintf(dir_pfx, sizeof(dir_pfx), "%03u", (unsigned)dir_num);
    snprintf(num_sfx, sizeof(num_sfx), "%04u", (unsigned)file_num);
    zvp_hal_fsys_io_lock();
    resolve_fsys();
    if (!s_fs_first || !s_fs_next) {
        zvp_hal_fsys_io_unlock();
        return -ENOSYS;
    }
    uint8_t fi_dir[128];
    uint8_t fi_file[128];
    char best_arw[128] = { 0 };
    for (int d = 0; d < 2; ++d) {
        char dcim_root[24];
        snprintf(dcim_root, sizeof(dcim_root), "%c:/DCIM", (char)('A' + d));
        char matched_dirs[8][32];
        uint32_t mcnt = 0u;
        char used_pat[96] = { 0 };
        if (fsys_find_first_any(dcim_root, fi_dir, used_pat, sizeof(used_pat)) == 0) {
            do {
                const char *sn = NULL;
                memcpy(&sn, fi_dir, sizeof(sn));
                uint8_t attr = fi_dir[38u];
                if (!sn || !(attr & 0x10u)) continue;
                if (strncmp(sn, dir_pfx, 3u) == 0 && mcnt < 8u) {
                    snprintf(matched_dirs[mcnt++], sizeof(matched_dirs[0]), "%s", sn);
                }
            } while (s_fs_next(fi_dir) == 0);
        }
        for (uint32_t s = 0u; s < mcnt; ++s) {
            char folder[64];
            snprintf(folder, sizeof(folder), "%s/%s", dcim_root, matched_dirs[s]);
            char up2[96] = { 0 };
            if (fsys_find_first_any(folder, fi_file, up2, sizeof(up2)) != 0) continue;
            do {
                const char *fn = NULL;
                memcpy(&fn, fi_file, sizeof(fn));
                uint8_t attr = fi_file[38u];
                if (!fn || (attr & 0x10u)) continue;
                const char *dot = strrchr(fn, '.');
                if (!dot || (size_t)(dot - fn) < 4u) continue;
                if (strncmp(dot - 4, num_sfx, 4u) != 0) continue;
                if (strcasecmp(dot, ".JPG") == 0 || strcasecmp(dot, ".JPEG") == 0 ||
                    strcasecmp(dot, ".HIF") == 0 || strcasecmp(dot, ".HEIF") == 0) {
                    snprintf(out_path, cap, "%s/%s", folder, fn);
                    zvp_hal_fsys_io_unlock();
                    return 0;
                }
                if (strcasecmp(dot, ".ARW") == 0 && !best_arw[0]) {
                    snprintf(best_arw, sizeof(best_arw), "%s/%s", folder, fn);
                }
            } while (s_fs_next(fi_file) == 0);
        }
    }
    zvp_hal_fsys_io_unlock();
    if (best_arw[0]) {
        snprintf(out_path, cap, "%s", best_arw);
        return 0;
    }
    return -ENOENT;
}
