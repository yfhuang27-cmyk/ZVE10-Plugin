#define _GNU_SOURCE
#include "zvp_wifi_shell.h"
#include "zvp_i18n.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(ZVP_HOST_TEST)
#include <arpa/inet.h>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__arm__)
#include <sys/mman.h>
#include "hal/zvp_hal.h"
#include "zvp_craw_shm.h"
__asm__(".symver dlopen, dlopen@GLIBC_2.4");
__asm__(".symver dlsym, dlsym@GLIBC_2.4");
#endif
#endif

/* ============================================================================
 * 纯逻辑辅助（主机单测与 ARM 实机共享）
 * ========================================================================== */

uint32_t zvp_wifi_shell_crc32_update(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = ~crc;
    for (size_t i = 0u; i < len; ++i) {
        c ^= p[i];
        for (uint32_t b = 0u; b < 8u; ++b) {
            c = (c >> 1) ^ ((0u - (c & 1u)) & 0xEDB88320u);
        }
    }
    return ~c;
}

uint32_t zvp_wifi_shell_crc32(const void *data, size_t len)
{
    return zvp_wifi_shell_crc32_update(0u, data, len);
}

bool zvp_wifi_shell_is_safe_path(const char *path)
{
    if (!path || path[0] != '/') {
        return false;
    }
    size_t n = strlen(path);
    if (n < 2u || n >= 240u) {
        return false;
    }
    if (strstr(path, "..") != NULL) {
        return false;
    }
    for (size_t i = 0u; i < n; ++i) {
        unsigned char ch = (unsigned char)path[i];
        if (ch < 0x20u || ch == 0x7Fu) {
            return false;
        }
    }
    static const char *const k_allowed[] = {
        "/log/",
        "/tmp/",
        "/tmp_network/",
        "/setting/",
        "/mnt/",
    };
    for (size_t i = 0u; i < sizeof(k_allowed) / sizeof(k_allowed[0]); ++i) {
        size_t plen = strlen(k_allowed[i]);
        if (strncmp(path, k_allowed[i], plen) == 0 && n > plen) {
            return true;
        }
    }
    return false;
}

static void ws_trim_inplace(char *s)
{
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0u && (s[len - 1u] == '\r' || s[len - 1u] == '\n' ||
                        s[len - 1u] == ' '  || s[len - 1u] == '\t')) {
        s[--len] = '\0';
    }
    size_t start = 0u;
    while (s[start] == ' ' || s[start] == '\t') {
        start++;
    }
    if (start > 0u) {
        memmove(s, s + start, len - start + 1u);
    }
}

static void ws_trim_conf_val(char *s)
{
    ws_trim_inplace(s);
    size_t n = strlen(s);
    if (n >= 2u && ((s[0] == '"' && s[n - 1u] == '"') ||
                    (s[0] == '\'' && s[n - 1u] == '\''))) {
        memmove(s, s + 1u, n - 2u);
        s[n - 2u] = '\0';
    }
}

static void ws_copy_safe_trunc(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0u) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1u;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static bool ws_parse_u32_dec(const char *s, const char **out_end, uint32_t *out_val)
{
    if (!s || !out_val) return false;
    while (*s == ' ' || *s == '\t') s++;
    if (*s < '0' || *s > '9') return false;
    uint64_t v = 0u;
    while (*s >= '0' && *s <= '9') {
        v = v * 10u + (uint64_t)(*s - '0');
        if (v > 0xFFFFFFFFULL) return false;
        s++;
    }
    *out_val = (uint32_t)v;
    if (out_end) *out_end = s;
    return true;
}

static bool ws_parse_u32_hex(const char *s, const char **out_end, uint32_t *out_val)
{
    if (!s || !out_val) return false;
    while (*s == ' ' || *s == '\t') s++;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    uint64_t v = 0u;
    size_t digits = 0u;
    while (*s) {
        uint32_t d;
        if (*s >= '0' && *s <= '9') d = (uint32_t)(*s - '0');
        else if (*s >= 'a' && *s <= 'f') d = 10u + (uint32_t)(*s - 'a');
        else if (*s >= 'A' && *s <= 'F') d = 10u + (uint32_t)(*s - 'A');
        else break;
        v = (v << 4) | d;
        if (v > 0xFFFFFFFFULL) return false;
        digits++;
        s++;
    }
    if (digits == 0u) return false;
    *out_val = (uint32_t)v;
    if (out_end) *out_end = s;
    return true;
}

bool zvp_wifi_shell_parse_cmd_line(const char *line, zvp_ws_cmd_t *out_cmd)
{
    if (!line || !out_cmd) {
        return false;
    }
    memset(out_cmd, 0, sizeof(*out_cmd));

    char buf[640];
    ws_copy_safe_trunc(buf, sizeof(buf), line);
    ws_trim_inplace(buf);
    if (buf[0] == '\0') {
        return false;
    }

    if (strcmp(buf, "PING") == 0) {
        out_cmd->kind = ZVP_WS_CMD_PING;
        return true;
    }
    if (strcmp(buf, "REBOOT") == 0) {
        out_cmd->kind = ZVP_WS_CMD_REBOOT;
        return true;
    }
    if (strcmp(buf, "QUIT") == 0 || strcmp(buf, "EXIT") == 0) {
        out_cmd->kind = ZVP_WS_CMD_QUIT;
        return true;
    }
    if (strncmp(buf, "EXEC ", 5) == 0 || strncmp(buf, "SH ", 3) == 0) {
        const char *cmd_str = (buf[0] == 'E') ? (buf + 5) : (buf + 3);
        while (*cmd_str == ' ' || *cmd_str == '\t') cmd_str++;
        if (cmd_str[0] == '\0') {
            return false;
        }
        out_cmd->kind = ZVP_WS_CMD_EXEC;
        ws_copy_safe_trunc(out_cmd->arg, sizeof(out_cmd->arg), cmd_str);
        return true;
    }
    if (strncmp(buf, "GET ", 4) == 0) {
        const char *p = buf + 4;
        while (*p == ' ' || *p == '\t') p++;
        if (p[0] == '\0') {
            return false;
        }
        out_cmd->kind = ZVP_WS_CMD_GET;
        ws_copy_safe_trunc(out_cmd->arg, sizeof(out_cmd->arg), p);
        return true;
    }
    if (strncmp(buf, "PUT ", 4) == 0) {
        const char *p = buf + 4;
        while (*p == ' ' || *p == '\t') p++;
        const char *ps = p;
        while (*p != '\0' && *p != ' ' && *p != '\t') p++;
        size_t plen = (size_t)(p - ps);
        if (plen == 0u || plen >= 256u) {
            return false;
        }
        char path_buf[256];
        memcpy(path_buf, ps, plen);
        path_buf[plen] = '\0';

        uint32_t sz = 0u;
        const char *after_sz = NULL;
        if (!ws_parse_u32_dec(p, &after_sz, &sz) || sz > ZVP_WIFI_SHELL_MAX_PUT_BYTES) {
            return false;
        }
        uint32_t crc = 0u;
        const char *q = after_sz;
        while (*q == ' ' || *q == '\t') q++;
        if (*q != '\0') {
            const char *after_crc = NULL;
            if (!ws_parse_u32_hex(q, &after_crc, &crc)) {
                return false;
            }
        }
        out_cmd->kind = ZVP_WS_CMD_PUT;
        ws_copy_safe_trunc(out_cmd->arg, sizeof(out_cmd->arg), path_buf);
        out_cmd->size = sz;
        out_cmd->crc32 = crc;
        return true;
    }
    return false;
}

bool zvp_wifi_shell_parse_wifi_conf(const char *text, zvp_ws_wifi_conf_t *out_conf)
{
    if (!out_conf) {
        return false;
    }
    memset(out_conf, 0, sizeof(*out_conf));
    ws_copy_safe_trunc(out_conf->ap_ssid, sizeof(out_conf->ap_ssid), ZVP_WIFI_SHELL_DEF_AP_SSID);
    ws_copy_safe_trunc(out_conf->ap_psk, sizeof(out_conf->ap_psk), ZVP_WIFI_SHELL_DEF_AP_PSK);
    if (!text) {
        return false;
    }

    bool any = false;
    const char *p = text;
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t l = nl ? (size_t)(nl - p) : strlen(p);
        char line[192];
        if (l >= sizeof(line)) l = sizeof(line) - 1u;
        memcpy(line, p, l);
        line[l] = '\0';
        ws_trim_inplace(line);
        p = nl ? (nl + 1) : (p + l);

        if (line[0] == '\0' || line[0] == '#' || line[0] == ';') {
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = line;
        char *v = eq + 1;
        ws_trim_inplace(k);
        ws_trim_conf_val(v);

        if (strcmp(k, "mode") == 0) {
            if (strcmp(v, "sta") == 0 || strcmp(v, "STA") == 0) {
                out_conf->mode = 1u;
                any = true;
            } else if (strcmp(v, "ap") == 0 || strcmp(v, "AP") == 0) {
                out_conf->mode = 0u;
                any = true;
            }
        } else if (strcmp(k, "ssid") == 0) {
            ws_copy_safe_trunc(out_conf->ssid, sizeof(out_conf->ssid), v);
            if (out_conf->ssid[0] != '\0') {
                out_conf->mode = 1u;
                any = true;
            }
        } else if (strcmp(k, "psk") == 0 || strcmp(k, "pass") == 0 || strcmp(k, "password") == 0) {
            ws_copy_safe_trunc(out_conf->psk, sizeof(out_conf->psk), v);
            any = true;
        } else if (strcmp(k, "ap_ssid") == 0 && v[0] != '\0') {
            ws_copy_safe_trunc(out_conf->ap_ssid, sizeof(out_conf->ap_ssid), v);
            any = true;
        } else if (strcmp(k, "ap_psk") == 0 && strlen(v) >= 8u) {
            ws_copy_safe_trunc(out_conf->ap_psk, sizeof(out_conf->ap_psk), v);
            any = true;
        }
    }
    return any;
}

void zvp_wifi_shell_format_status(const zvp_wifi_shell_ctx_t *ctx, char *out, size_t cap)
{
    if (!out || cap == 0u) return;
    if (!ctx || !ctx->enabled || ctx->state == ZVP_WS_STATE_OFF) {
        snprintf(out, cap, ZVP_TR("未开启 · 自动Wi-Fi Shell TCP:%u",
                                  "OFF · Auto-WiFi Shell TCP:%u",
                                  "Tắt · Wi-Fi Shell TCP:%u",
                                  "OFF · 自動Wi-Fi Shell TCP:%u",
                                  "ปิด · Wi-Fi Shell TCP:%u",
                                  "OFF · Auto-WiFi Shell TCP:%u", "未開啟 · 自動Wi-Fi Shell TCP:%u"),
                 (unsigned)(ctx ? ctx->port : ZVP_WIFI_SHELL_DEFAULT_PORT));
        return;
    }
    if (ctx->state == ZVP_WS_STATE_STARTING) {
        snprintf(out, cap, ZVP_TR("正在启动 Wi-Fi... :%u",
                                  "Starting Wi-Fi... :%u",
                                  "Đang bật Wi-Fi... :%u",
                                  "Wi-Fi 起動中... :%u",
                                  "กำลังเปิด Wi-Fi... :%u",
                                  "Memulai Wi-Fi... :%u", "正在啟動 Wi-Fi... :%u"),
                 (unsigned)ctx->port);
        return;
    }
    if (ctx->state == ZVP_WS_STATE_ERROR) {
        snprintf(out, cap, ZVP_TR("监听失败 err=%d (:%u)",
                                  "Listen err=%d on :%u",
                                  "Lỗi nghe err=%d (:%u)",
                                  "待機エラー err=%d (:%u)",
                                  "ผิดพลาด err=%d (:%u)",
                                  "Gagal listen err=%d (:%u)", "監聽失敗 err=%d (:%u)"),
                 ctx->last_err, (unsigned)ctx->port);
        return;
    }
    const char *ip = ctx->local_ip[0] ? ctx->local_ip : "0.0.0.0";
    if (ctx->net_mode == ZVP_WS_NET_AP && ctx->active_ssid[0]) {
        snprintf(out, cap, "AP %.16s(%s) %s:%u",
                 ctx->active_ssid,
                 ctx->active_psk[0] ? ctx->active_psk : ZVP_WIFI_SHELL_DEF_AP_PSK,
                 ip, (unsigned)ctx->port);
    } else if (ctx->net_mode == ZVP_WS_NET_STA && ctx->active_ssid[0]) {
        snprintf(out, cap, "STA %.16s %s:%u",
                 ctx->active_ssid, ip, (unsigned)ctx->port);
    } else if (ctx->local_ip[0] && strcmp(ctx->local_ip, "0.0.0.0") != 0) {
        snprintf(out, cap, "%s:%u (%s, cmd:%u)",
                 ip, (unsigned)ctx->port,
                 ctx->local_if[0] ? ctx->local_if : "net",
                 (unsigned)ctx->cmds_served);
    } else if (ctx->wifi_err != 0) {
        snprintf(out, cap, ZVP_TR("Wi-Fi err=%d · 监听 :%u",
                                  "Wi-Fi err=%d · Listening :%u",
                                  "Wi-Fi err=%d · Đang nghe :%u",
                                  "Wi-Fi err=%d · 待機 :%u",
                                  "Wi-Fi err=%d · รอรับ :%u",
                                  "Wi-Fi err=%d · Mendengar :%u", "Wi-Fi err=%d · 監聽 :%u"),
                 ctx->wifi_err, (unsigned)ctx->port);
    } else {
        snprintf(out, cap, ZVP_TR("监听 :%u · 请开启相机 Wi-Fi",
                                  "Listening :%u · Open camera Wi-Fi",
                                  "Đang nghe :%u · Bật Wi-Fi máy",
                                  "待機 :%u · カメラWi-Fiを開いてください",
                                  "รอรับ :%u · เปิด Wi-Fi กล้อง",
                                  "Mendengar :%u · Nyalakan Wi-Fi kamera", "監聽 :%u · 請開啟相機 Wi-Fi"),
                 (unsigned)ctx->port);
    }
}

/* ============================================================================
 * Linux / 相机实机服务端与无线自动拉起
 * ========================================================================== */

#if !defined(ZVP_HOST_TEST)

static void ws_logf(const zvp_wifi_shell_ctx_t *ctx, const char *fmt, ...)
{
    if (!ctx || !ctx->log_fn || !fmt) return;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ctx->log_fn(buf);
}

static bool ends_with(const char *s, const char *suf)
{
    if (!s || !suf) return false;
    size_t ns = strlen(s);
    size_t nf = strlen(suf);
    return (ns >= nf) && (strcmp(s + ns - nf, suf) == 0);
}

static void ws_set_cloexec(int fd)
{
    if (fd < 0) return;
    long fl = syscall(SYS_fcntl, fd, F_GETFD, 0);
    if (fl >= 0) {
        (void)syscall(SYS_fcntl, fd, F_SETFD, fl | FD_CLOEXEC);
    }
}

static void ws_sleep_interruptible(const zvp_wifi_shell_ctx_t *ctx, uint32_t total_ms)
{
    uint32_t waited = 0u;
    while (waited < total_ms) {
        if (ctx && __atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE)) {
            break;
        }
        uint32_t step = (total_ms - waited > 50u) ? 50u : (total_ms - waited);
        usleep((useconds_t)step * 1000u);
        waited += step;
    }
}

static bool ws_file_readable(const char *path)
{
    return path && access(path, R_OK) == 0;
}

static int ws_read_small_text(const char *path, char *out, size_t cap)
{
    if (!path || !out || cap == 0u) return -1;
    out[0] = '\0';
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, out, cap - 1u);
    close(fd);
    if (n < 0) {
        out[0] = '\0';
        return -1;
    }
    out[n] = '\0';
    return (int)n;
}

static int ws_write_small_text(const char *path, const char *text)
{
    if (!path || !text) return -1;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    size_t len = strlen(text);
    ssize_t wr = write(fd, text, len);
    (void)fsync(fd);
    close(fd);
    return (wr == (ssize_t)len) ? 0 : -1;
}

static pid_t ws_read_pid_file(const char *path)
{
    char buf[32];
    if (ws_read_small_text(path, buf, sizeof(buf)) <= 0) {
        return -1;
    }
    uint32_t v = 0u;
    if (!ws_parse_u32_dec(buf, NULL, &v) || v <= 1u) {
        return -1;
    }
    return (pid_t)v;
}

static void ws_kill_pid_safe(const char *pid_file)
{
    pid_t pid = ws_read_pid_file(pid_file);
    if (pid > 1) {
        (void)kill(pid, SIGTERM);
        for (int i = 0; i < 4; ++i) {
            usleep(50000);
            if (kill(pid, 0) != 0 && errno == ESRCH) {
                break;
            }
        }
        if (kill(pid, 0) == 0 || errno == EPERM) {
            (void)kill(pid, SIGKILL);
            (void)waitpid(pid, NULL, WNOHANG);
        }
    }
    if (pid_file) {
        (void)unlink(pid_file);
    }
}

static void ws_kill_stray_daemons(void)
{
    DIR *d = opendir("/proc");
    if (!d) return;

    pid_t self_pid = getpid();
    pid_t pids[12];
    int count = 0;
    struct dirent *ent = NULL;
    while ((ent = readdir(d)) != NULL && count < 12) {
        if (ent->d_name[0] < '0' || ent->d_name[0] > '9') continue;
        pid_t pid = (pid_t)atoi(ent->d_name);
        if (pid <= 1 || pid == self_pid) continue;

        char comm_path[64];
        snprintf(comm_path, sizeof(comm_path), "/proc/%d/comm", (int)pid);
        char comm[32];
        if (ws_read_small_text(comm_path, comm, sizeof(comm)) <= 0) continue;
        ws_trim_inplace(comm);
        if (strcmp(comm, "pump") == 0) {
            pids[count++] = pid;
            continue;
        }
        if (strcmp(comm, "wpa_supplicant") == 0 || strcmp(comm, "dhcpd") == 0) {
            char cmd_path[64];
            snprintf(cmd_path, sizeof(cmd_path), "/proc/%d/cmdline", (int)pid);
            int fd = open(cmd_path, O_RDONLY);
            if (fd >= 0) {
                char buf[256];
                ssize_t n = read(fd, buf, sizeof(buf) - 1u);
                close(fd);
                if (n > 0) {
                    for (ssize_t k = 0; k < n; ++k) {
                        if (buf[k] == '\0') buf[k] = ' ';
                    }
                    buf[n] = '\0';
                    if (strstr(buf, "zvp_sta.conf") != NULL ||
                        strstr(buf, "zvp_p2p.conf") != NULL ||
                        strstr(buf, "zvp_dhcpd.conf") != NULL) {
                        pids[count++] = pid;
                    }
                }
            }
        }
    }
    closedir(d);

    if (count == 0) return;
    for (int i = 0; i < count; ++i) {
        (void)kill(pids[i], SIGTERM);
    }
    for (int step = 0; step < 4; ++step) {
        bool any = false;
        for (int i = 0; i < count; ++i) {
            if (pids[i] > 1 && (kill(pids[i], 0) == 0 || errno == EPERM)) {
                any = true;
            } else {
                pids[i] = -1;
            }
        }
        if (!any) return;
        usleep(50000);
    }
    for (int i = 0; i < count; ++i) {
        if (pids[i] > 1) {
            (void)kill(pids[i], SIGKILL);
        }
    }
}

static void ws_set_if_down(const char *ifname)
{
    if (!ifname || !ifname[0]) return;
    char fpath[64];
    snprintf(fpath, sizeof(fpath), "/sys/class/net/%s/flags", ifname);
    if (!ws_file_readable(fpath)) return;

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return;
    ws_set_cloexec(s);
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    ws_copy_safe_trunc(ifr.ifr_name, sizeof(ifr.ifr_name), ifname);
    if (syscall(SYS_ioctl, s, (unsigned long)SIOCGIFFLAGS, &ifr) == 0) {
        if (ifr.ifr_flags & IFF_UP) {
            ifr.ifr_flags &= (short)~IFF_UP;
            (void)syscall(SYS_ioctl, s, (unsigned long)SIOCSIFFLAGS, &ifr);
        }
    }
    close(s);
}

static uint32_t ws_loaded_wlan_kmod_mask(void)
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

static int ws_rmmod_with_retry(const char *mod_name, const char *sys_path, int max_tries)
{
#if defined(__linux__) && defined(SYS_delete_module)
    if (access(sys_path, F_OK) != 0) {
        return 0;
    }
    int last_rc = 0;
    for (int i = 0; i < max_tries; ++i) {
        errno = 0;
        long rc = syscall(SYS_delete_module, mod_name, O_NONBLOCK);
        last_rc = (rc == 0) ? 0 : -(errno > 0 ? errno : EFAULT);
        if (last_rc == 0 || last_rc == -ENOENT || access(sys_path, F_OK) != 0) {
            return 0;
        }
        usleep(50000);
    }
    return last_rc;
#else
    (void)mod_name; (void)sys_path; (void)max_tries;
    return -ENOSYS;
#endif
}

static int ws_run_argv_wait(const zvp_wifi_shell_ctx_t *ctx, char *const argv[], int timeout_ms)
{
    if (ctx && __atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE)) {
        return -ECANCELED;
    }
    pid_t pid = fork();
    if (pid < 0) {
        return -errno;
    }
    if (pid == 0) {
        sigset_t ss;
        sigemptyset(&ss);
        sigprocmask(SIG_SETMASK, &ss, NULL);
        signal(SIGPIPE, SIG_DFL);
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, 0);
            dup2(devnull, 1);
            dup2(devnull, 2);
            if (devnull > 2) close(devnull);
        }
        execv(argv[0], argv);
        _exit(127);
    }
    int elapsed = 0;
    int status = 0;
    while (elapsed < timeout_ms) {
        if (ctx && __atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE)) {
            (void)kill(pid, SIGTERM);
            usleep(50000);
            (void)kill(pid, SIGKILL);
            (void)waitpid(pid, &status, WNOHANG);
            return -ECANCELED;
        }
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        }
        if (r < 0) {
            if (errno == EINTR) continue;
            /* im.elf 设置了 SIGCHLD=SIG_IGN，子进程退出后会被内核自动回收并返回 ECHILD */
            if (errno == ECHILD) return 0;
            return -errno;
        }
        usleep(50000);
        elapsed += 50;
    }
    (void)kill(pid, SIGKILL);
    (void)waitpid(pid, &status, 0);
    return -ETIMEDOUT;
}

static int ws_send_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0u;
    while (done < len) {
        ssize_t n = send(fd, p + done, len - done, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

static int ws_send_fmt(int fd, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return -1;
    size_t len = ((size_t)n < sizeof(buf)) ? (size_t)n : (sizeof(buf) - 1u);
    return ws_send_all(fd, buf, len);
}

static int ws_recv_exact(int fd, void *buf, size_t len, const zvp_wifi_shell_ctx_t *ctx)
{
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0u;
    while (done < len) {
        if (ctx && __atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE)) {
            return -1;
        }
        struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
        int pr = poll(&pfd, 1, 200);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (pr == 0) {
            continue;
        }
        ssize_t n = recv(fd, p + done, len - done, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

static int ws_recv_line(int fd, char *out, size_t cap, const zvp_wifi_shell_ctx_t *ctx)
{
    size_t pos = 0u;
    while (pos + 1u < cap) {
        if (ctx && __atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE)) {
            return -1;
        }
        struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
        int pr = poll(&pfd, 1, 200);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (pr == 0) {
            continue;
        }
        char ch = 0;
        ssize_t n = recv(fd, &ch, 1, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return (pos > 0u) ? (int)pos : -1;
        }
        if (ch == '\n') {
            break;
        }
        out[pos++] = ch;
    }
    out[pos] = '\0';
    return (int)pos;
}

static bool ws_detect_local_ipv4(char *out_ip, size_t ip_cap, char *out_if, size_t if_cap)
{
    static const char *const k_ifs[] = {
        "wlan0", "p2p-p2p0-0", "p2p-p2p0-1", "p2p-p2p0-2", "p2p0"
    };
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return false;
    ws_set_cloexec(s);

    bool found = false;
    for (size_t i = 0u; i < sizeof(k_ifs) / sizeof(k_ifs[0]); ++i) {
        struct ifreq ifr;
        memset(&ifr, 0, sizeof(ifr));
        ws_copy_safe_trunc(ifr.ifr_name, sizeof(ifr.ifr_name), k_ifs[i]);
        if (syscall(SYS_ioctl, s, (unsigned long)SIOCGIFADDR, &ifr) == 0) {
            struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
            char ipbuf[32];
            if (inet_ntop(AF_INET, &sin->sin_addr, ipbuf, sizeof(ipbuf)) != NULL) {
                if (strcmp(ipbuf, "0.0.0.0") != 0 &&
                    strcmp(ipbuf, "127.0.0.1") != 0 &&
                    strncmp(ipbuf, "169.254.", 8) != 0) {
                    ws_copy_safe_trunc(out_ip, ip_cap, ipbuf);
                    ws_copy_safe_trunc(out_if, if_cap, k_ifs[i]);
                    found = true;
                    break;
                }
            }
        }
    }
    close(s);
    return found;
}

static int ws_wpa_ctrl_cmd(const char *sock_path, const char *cmd, char *reply, size_t reply_cap)
{
    if (!sock_path || !cmd) return -1;
    int s = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    ws_set_cloexec(s);

    struct sockaddr_un local_addr;
    memset(&local_addr, 0, sizeof(local_addr));
    local_addr.sun_family = AF_UNIX;
    ws_copy_safe_trunc(local_addr.sun_path, sizeof(local_addr.sun_path),
                       "/tmp_network/run/zvp_wctrl.sock");
    (void)unlink(local_addr.sun_path);

    if (bind(s, (struct sockaddr *)&local_addr, sizeof(local_addr)) != 0) {
        close(s);
        return -2;
    }

    struct sockaddr_un dst;
    memset(&dst, 0, sizeof(dst));
    dst.sun_family = AF_UNIX;
    ws_copy_safe_trunc(dst.sun_path, sizeof(dst.sun_path), sock_path);
    if (connect(s, (struct sockaddr *)&dst, sizeof(dst)) != 0) {
        close(s);
        (void)unlink(local_addr.sun_path);
        return -3;
    }

    ssize_t sw = send(s, cmd, strlen(cmd), 0);
    if (sw < 0) {
        close(s);
        (void)unlink(local_addr.sun_path);
        return -4;
    }

    struct pollfd pfd = { .fd = s, .events = POLLIN, .revents = 0 };
    int pr = poll(&pfd, 1, 2000);
    int rc = -5;
    if (pr > 0 && reply && reply_cap > 1u) {
        ssize_t n = recv(s, reply, reply_cap - 1u, 0);
        if (n >= 0) {
            reply[n] = '\0';
            ws_trim_inplace(reply);
            rc = 0;
        }
    } else if (pr > 0) {
        rc = 0;
    }
    close(s);
    (void)unlink(local_addr.sun_path);
    return rc;
}

static void ws_extract_kv_quoted(const char *hay, const char *key, char *out, size_t cap)
{
    if (!hay || !key || !out || cap == 0u) return;
    const char *p = strstr(hay, key);
    if (!p) return;
    p += strlen(key);
    const char *e = strchr(p, '"');
    if (!e || e <= p) return;
    size_t n = (size_t)(e - p);
    if (n >= cap) n = cap - 1u;
    memcpy(out, p, n);
    out[n] = '\0';
}

typedef int (*fn_wlan_init_t)(void);
typedef int (*fn_wlan_pm_t)(int, uint8_t *);
typedef int (*fn_wlan_start_t)(bool, uint8_t, uint8_t);
typedef int (*fn_wlan_stop_t)(bool);
typedef int (*fn_wlan_fini_t)(void);
typedef int (*fn_wlan_port_stop_bcm_t)(void);

static pthread_mutex_t s_ws_ctl_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile long   s_ws_server_os_tid = 0;

static void *ws_open_wlan_resource(void)
{
    void *h = dlopen("libWlanResource.so", RTLD_LAZY | RTLD_NOLOAD);
    if (!h) {
        h = dlopen("libWlanResource.so", RTLD_LAZY);
    }
    if (!h) {
        h = dlopen("/usr/lib/libWlanResource.so", RTLD_LAZY);
    }
    return h;
}

static void ws_wifi_power_down(zvp_wifi_shell_ctx_t *ctx)
{
    if (!ctx || !ctx->wlan_started_by_us) {
        return;
    }
    ws_kill_pid_safe("/tmp_network/run/zvp_dhcpd.pid");
    ws_kill_pid_safe("/tmp_network/run/zvp_wpa.pid");
    ws_kill_stray_daemons();

    ws_set_if_down("p2p-p2p0-0");
    ws_set_if_down("p2p0");
    ws_set_if_down("wlan0");

    uint32_t pre_mask = ws_loaded_wlan_kmod_mask();
    void *h = ws_open_wlan_resource();
    fn_wlan_stop_t fn_stop = h ? (fn_wlan_stop_t)dlsym(h, "_Z8stopWlanb") : NULL;
    fn_wlan_port_stop_bcm_t fn_pstop =
        h ? (fn_wlan_port_stop_bcm_t)dlsym(h, "_Z25setPortToStopWlan_bcm4339v") : NULL;
    fn_wlan_fini_t fn_fini = h ? (fn_wlan_fini_t)dlsym(h, "_Z12finalizeWlanv") : NULL;

    int src = fn_stop ? fn_stop(false) : -1;

    static const struct { const char *name; const char *sys; } k_unload[5] = {
        { "bcmdhd",       "/sys/module/bcmdhd"       },
        { "mmcioWrapper", "/sys/module/mmcioWrapper" },
        { "mmc_core",     "/sys/module/mmc_core"     },
        { "cfg80211",     "/sys/module/cfg80211"     },
        { "compat",       "/sys/module/compat"       },
    };
    int rcs[5] = { 0, 0, 0, 0, 0 };
    for (int i = 0; i < 5; ++i) {
        rcs[i] = ws_rmmod_with_retry(k_unload[i].name, k_unload[i].sys, 8);
    }

    int prc = fn_pstop ? fn_pstop() : -ENOSYS;
    int frc = fn_fini ? fn_fini() : -1;
    uint32_t rem_mask = ws_loaded_wlan_kmod_mask();

    ws_logf(ctx, "[wifi_shell] hw_down: pre=0x%x stop=%d rmmod=(%d,%d,%d,%d,%d) pstop=%d fini=%d rem=0x%x",
            (unsigned)pre_mask, src, rcs[0], rcs[1], rcs[2], rcs[3], rcs[4], prc, frc, (unsigned)rem_mask);
    ctx->wlan_started_by_us = false;
    ctx->local_ip[0] = '\0';
    ctx->local_if[0] = '\0';
}

static void ws_load_conf_sources(zvp_wifi_shell_ctx_t *ctx)
{
    static const char *const k_sd_paths[] = {
        "B:/ZVP/CONFIG/WIFI.CNF",
        "A:/ZVP/CONFIG/WIFI.CNF",
    };

    char text[1024];
    bool loaded = false;
    int b_rc = -1, a_rc = -1;

    if (ctx->sd_reader) {
        for (size_t i = 0u; i < sizeof(k_sd_paths) / sizeof(k_sd_paths[0]); ++i) {
            size_t got = 0u;
            int rc = ctx->sd_reader(k_sd_paths[i], text, sizeof(text) - 1u, &got);
            if (k_sd_paths[i][0] == 'B' && b_rc != 0) b_rc = rc;
            if (k_sd_paths[i][0] == 'A' && a_rc != 0) a_rc = rc;
            if (rc == 0 && got > 0u) {
                text[got] = '\0';
                if (zvp_wifi_shell_parse_wifi_conf(text, &ctx->conf)) {
                    ws_logf(ctx, "[wifi_shell] loaded %s (ssid=%s mode=%u)",
                            k_sd_paths[i], ctx->conf.ssid, (unsigned)ctx->conf.mode);
                    if (ws_write_small_text(ZVP_WIFI_SHELL_CONF_CACHE, text) == 0) {
                        ws_logf(ctx, "[wifi_shell] cached %s -> %s",
                                k_sd_paths[i], ZVP_WIFI_SHELL_CONF_CACHE);
                    }
                    loaded = true;
                    break;
                }
            }
        }
        if (!loaded) {
            ws_logf(ctx, "[wifi_shell] no sd conf (B_rc=%d A_rc=%d)", b_rc, a_rc);
        }
    }

    if (!loaded && ws_read_small_text(ZVP_WIFI_SHELL_CONF_CACHE, text, sizeof(text)) > 0) {
        if (zvp_wifi_shell_parse_wifi_conf(text, &ctx->conf)) {
            ws_logf(ctx, "[wifi_shell] loaded %s ssid=%s mode=%u",
                    ZVP_WIFI_SHELL_CONF_CACHE, ctx->conf.ssid, (unsigned)ctx->conf.mode);
            loaded = true;
        }
    }

    if (!loaded) {
        (void)zvp_wifi_shell_parse_wifi_conf(NULL, &ctx->conf);
    }
}

static int ws_wifi_bringup(zvp_wifi_shell_ctx_t *ctx)
{
    if (ws_detect_local_ipv4(ctx->local_ip, sizeof(ctx->local_ip),
                             ctx->local_if, sizeof(ctx->local_if))) {
        ctx->net_mode = ZVP_WS_NET_REUSE;
        ws_logf(ctx, "[wifi_shell] reuse existing network ip=%s if=%s",
                ctx->local_ip, ctx->local_if);
        return 0;
    }

    ws_logf(ctx, "[wifi_shell] auto bringup start...");
    ws_load_conf_sources(ctx);

    if (!ws_file_readable("/sys/class/net/wlan0/flags")) {
        void *h = ws_open_wlan_resource();
        fn_wlan_init_t fn_init = h ? (fn_wlan_init_t)dlsym(h, "_Z14initializeWlanv") : NULL;
        fn_wlan_pm_t fn_pm = h ? (fn_wlan_pm_t)dlsym(h, "convertPowerModeToPowerModeEachFreq") : NULL;
        fn_wlan_start_t fn_start = h ? (fn_wlan_start_t)dlsym(h, "_Z9startWlanbhh") : NULL;
        if (!fn_init || !fn_start) {
            ws_logf(ctx, "[wifi_shell] libWlanResource symbols missing init=%p start=%p",
                    (void *)fn_init, (void *)fn_start);
            return -ENOSYS;
        }
        int irc = fn_init();
        uint8_t pm = 0u;
        int pm_rc = fn_pm ? fn_pm(0xFF, &pm) : -1;
        if (pm_rc != 0) pm = 0u;
        int src = fn_start(false, pm, 0u);
        ws_logf(ctx, "[wifi_shell] WlanResource init=%d pm_rc=%d pm=%u start=%d",
                irc, pm_rc, (unsigned)pm, src);
        ctx->wlan_started_by_us = true;

        bool up = false;
        for (int t = 0; t < 40 && !__atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE); ++t) {
            if (ws_file_readable("/sys/class/net/wlan0/flags")) {
                up = true;
                break;
            }
            usleep(100000);
        }
        if (!up) {
            ws_logf(ctx, "[wifi_shell] hw bringup failed err=%d", -ETIMEDOUT);
            return -ETIMEDOUT;
        }
    } else {
        ws_logf(ctx, "[wifi_shell] wlan0 already registered");
    }

    (void)mkdir("/tmp_network", 0755);
    (void)mkdir("/tmp_network/run", 0755);
    (void)mkdir("/tmp_network/run/wpa_supplicant", 0755);
    (void)mkdir("/tmp_network/dhcpd", 0755);
    if (!ws_file_readable("/tmp_network/dhcpd/dhcpd.leases")) {
        (void)ws_write_small_text("/tmp_network/dhcpd/dhcpd.leases", "");
    }

    /* 1) 若配置了 STA 模式，优先尝试连接路由器 */
    if (ctx->conf.mode == 1u && ctx->conf.ssid[0] != '\0') {
        ws_logf(ctx, "[wifi_shell] trying STA connect ssid=%s", ctx->conf.ssid);
        char sta_cfg[512];
        if (ctx->conf.psk[0] != '\0') {
            snprintf(sta_cfg, sizeof(sta_cfg),
                     "ctrl_interface=/tmp_network/run/wpa_supplicant\n"
                     "ap_scan=1\n"
                     "network={\n"
                     "    ssid=\"%s\"\n"
                     "    psk=\"%s\"\n"
                     "}\n",
                     ctx->conf.ssid, ctx->conf.psk);
        } else {
            snprintf(sta_cfg, sizeof(sta_cfg),
                     "ctrl_interface=/tmp_network/run/wpa_supplicant\n"
                     "ap_scan=1\n"
                     "network={\n"
                     "    ssid=\"%s\"\n"
                     "    key_mgmt=NONE\n"
                     "}\n",
                     ctx->conf.ssid);
        }
        ws_kill_pid_safe("/tmp_network/run/zvp_wpa.pid");
        (void)unlink("/tmp_network/zvp_wpa.log");
        (void)unlink("/tmp_network/run/wpa_supplicant/wlan0");
        (void)ws_write_small_text("/tmp_network/zvp_sta.conf", sta_cfg);
        char *wpa_sta_argv[] = {
            "/usr/bin/wpa_supplicant", "-B", "-Dnl80211", "-iwlan0",
            "-c/tmp_network/zvp_sta.conf",
            "-P/tmp_network/run/zvp_wpa.pid",
            "-f/tmp_network/zvp_wpa.log",
            NULL
        };
        int wrc = ws_run_argv_wait(ctx, wpa_sta_argv, 5000);
        ws_logf(ctx, "[wifi_shell] STA wpa_supplicant start rc=%d", wrc);
        if (wrc == 0 || ws_file_readable("/tmp_network/run/wpa_supplicant/wlan0")) {
            bool associated = false;
            char last_st[192] = {0};
            for (int t = 0; t < 120 && !__atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE); ++t) {
                char st[32];
                if (ws_read_small_text("/sys/class/net/wlan0/operstate", st, sizeof(st)) > 0 &&
                    strncmp(st, "up", 2) == 0) {
                    associated = true;
                    break;
                }
                if ((t % 5) == 2 && ws_file_readable("/tmp_network/run/wpa_supplicant/wlan0")) {
                    last_st[0] = '\0';
                    if (ws_wpa_ctrl_cmd("/tmp_network/run/wpa_supplicant/wlan0",
                                        "STATUS", last_st, sizeof(last_st)) == 0 &&
                        strstr(last_st, "wpa_state=COMPLETED") != NULL) {
                        associated = true;
                        break;
                    }
                }
                char logbuf[2048];
                if (ws_read_small_text("/tmp_network/zvp_wpa.log", logbuf, sizeof(logbuf)) > 0 &&
                    strstr(logbuf, "CTRL-EVENT-CONNECTED") != NULL) {
                    associated = true;
                    break;
                }
                usleep(100000);
            }
            if (!associated) {
                ws_logf(ctx, "[wifi_shell] STA associate timeout ssid=%s", ctx->conf.ssid);
            } else {
                char *pump_argv[] = {
                    "/usr/sbin/pump", "-i", "wlan0",
                    "-c", "/usr/lib/netconf/pump.conf",
                    "-h", "ZVE10",
                    NULL
                };
                int prc = ws_run_argv_wait(ctx, pump_argv, 8000);
                ws_logf(ctx, "[wifi_shell] STA pump rc=%d", prc);
                for (int t = 0; t < 30 && !__atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE); ++t) {
                    if (ws_detect_local_ipv4(ctx->local_ip, sizeof(ctx->local_ip),
                                             ctx->local_if, sizeof(ctx->local_if))) {
                        ctx->net_mode = ZVP_WS_NET_STA;
                        ws_copy_safe_trunc(ctx->active_ssid, sizeof(ctx->active_ssid), ctx->conf.ssid);
                        ws_logf(ctx, "[wifi_shell] STA ready ssid=%s ip=%s if=%s",
                                ctx->active_ssid, ctx->local_ip, ctx->local_if);
                        return 0;
                    }
                    usleep(100000);
                }
                ws_logf(ctx, "[wifi_shell] STA DHCP timeout");
            }
        }
        ws_kill_pid_safe("/tmp_network/run/zvp_wpa.pid");
    }

    /* 2) 回退到 P2P GO / AP 热点模式 (192.168.122.1) */
    if (!ws_file_readable("/sys/class/net/p2p0/flags")) {
        ws_logf(ctx, "[wifi_shell] p2p0 interface missing");
        return -ENODEV;
    }

    const char *ap_ssid = ctx->conf.ap_ssid[0] ? ctx->conf.ap_ssid : ZVP_WIFI_SHELL_DEF_AP_SSID;
    const char *ap_psk  = (strlen(ctx->conf.ap_psk) >= 8u) ? ctx->conf.ap_psk : ZVP_WIFI_SHELL_DEF_AP_PSK;
    char p2p_cfg[512];
    snprintf(p2p_cfg, sizeof(p2p_cfg),
             "ctrl_interface=/tmp_network/run/wpa_supplicant\n"
             "p2p_go_intent=15\n"
             "p2p_oper_reg_class=81\n"
             "p2p_oper_channel=6\n"
             "device_name=%s\n"
             "network={\n"
             "    mode=3\n"
             "    ssid=\"%s\"\n"
             "    psk=\"%s\"\n"
             "    proto=RSN\n"
             "    key_mgmt=WPA-PSK\n"
             "    pairwise=CCMP\n"
             "    disabled=2\n"
             "}\n",
             ap_ssid, ap_ssid, ap_psk);
    (void)ws_write_small_text("/tmp_network/zvp_p2p.conf", p2p_cfg);

    ws_kill_pid_safe("/tmp_network/run/zvp_wpa.pid");
    ws_kill_pid_safe("/tmp_network/run/zvp_dhcpd.pid");
    (void)unlink("/tmp_network/zvp_wpa.log");

    char *wpa_p2p_argv[] = {
        "/usr/bin/wpa_supplicant", "-B",
        "-Dnl80211", "-iwlan0", "-c/usr/lib/netconf/bss.conf",
        "-N",
        "-Dnl80211", "-ip2p0", "-c/tmp_network/zvp_p2p.conf",
        "-P/tmp_network/run/zvp_wpa.pid",
        "-f/tmp_network/zvp_wpa.log",
        NULL
    };
    int drc = ws_run_argv_wait(ctx, wpa_p2p_argv, 5000);
    ws_logf(ctx, "[wifi_shell] dual wpa_supplicant rc=%d", drc);

    for (int t = 0; t < 30 && !__atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE); ++t) {
        if (ws_file_readable("/tmp_network/run/wpa_supplicant/p2p0")) {
            break;
        }
        usleep(100000);
    }

    char reply[128] = {0};
    int grc = ws_wpa_ctrl_cmd("/tmp_network/run/wpa_supplicant/p2p0",
                              "P2P_GROUP_ADD persistent=0 freq=2437",
                              reply, sizeof(reply));
    ws_logf(ctx, "[wifi_shell] p2p0 P2P_GROUP_ADD persistent=0 rc=%d reply=%s", grc, reply);
    if (grc != 0 || strncmp(reply, "OK", 2) != 0) {
        reply[0] = '\0';
        grc = ws_wpa_ctrl_cmd("/tmp_network/run/wpa_supplicant/p2p0",
                              "P2P_GROUP_ADD freq=2437",
                              reply, sizeof(reply));
        ws_logf(ctx, "[wifi_shell] p2p0 P2P_GROUP_ADD fallback rc=%d reply=%s", grc, reply);
    }

    static const char *const k_p2p_ifs[] = { "p2p-p2p0-0", "p2p-p2p0-1", "p2p-p2p0-2", "p2p0" };
    char ap_if[24] = {0};
    for (int t = 0; t < 40 && !__atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE); ++t) {
        for (size_t i = 0u; i < 3u; ++i) {
            char fpath[64];
            snprintf(fpath, sizeof(fpath), "/sys/class/net/%s/flags", k_p2p_ifs[i]);
            if (ws_file_readable(fpath)) {
                ws_copy_safe_trunc(ap_if, sizeof(ap_if), k_p2p_ifs[i]);
                break;
            }
        }
        if (ap_if[0] != '\0') break;
        char wlog[2048];
        if (ws_read_small_text("/tmp_network/zvp_wpa.log", wlog, sizeof(wlog)) > 0) {
            if (strstr(wlog, "P2P-GROUP-STARTED p2p0 ") != NULL) {
                ws_copy_safe_trunc(ap_if, sizeof(ap_if), "p2p0");
                break;
            }
        }
        usleep(100000);
    }

    if (ap_if[0] == '\0') {
        ws_logf(ctx, "[wifi_shell] failed to bring up AP/P2P interface");
        return -EIO;
    }

    /* 解析实际生成的 P2P SSID 与 passphrase（若 wpa_supplicant 覆写了 DIRECT- 前缀） */
    ws_copy_safe_trunc(ctx->active_ssid, sizeof(ctx->active_ssid), ap_ssid);
    ws_copy_safe_trunc(ctx->active_psk, sizeof(ctx->active_psk), ap_psk);
    {
        char wlog[4096];
        if (ws_read_small_text("/tmp_network/zvp_wpa.log", wlog, sizeof(wlog)) > 0) {
            const char *gs = strstr(wlog, "P2P-GROUP-STARTED ");
            if (gs) {
                ws_extract_kv_quoted(gs, "ssid=\"", ctx->active_ssid, sizeof(ctx->active_ssid));
                ws_extract_kv_quoted(gs, "passphrase=\"", ctx->active_psk, sizeof(ctx->active_psk));
            }
        }
    }

    char *ifc_argv[] = {
        "/sbin/ifconfig", ap_if, ZVP_WIFI_SHELL_AP_IP, "netmask", "255.255.255.0", "up", NULL
    };
    int irc = ws_run_argv_wait(ctx, ifc_argv, 3000);
    ws_logf(ctx, "[wifi_shell] ifconfig %s %s rc=%d", ap_if, ZVP_WIFI_SHELL_AP_IP, irc);

    static const char k_dhcpd_cfg[] =
        "subnet 192.168.122.0 netmask 255.255.255.0 {\n"
        "    range 192.168.122.100 192.168.122.150;\n"
        "    option routers 192.168.122.1;\n"
        "    option subnet-mask 255.255.255.0;\n"
        "    default-lease-time 86400;\n"
        "    max-lease-time 86400;\n"
        "}\n";
    (void)ws_write_small_text("/tmp_network/zvp_dhcpd.conf", k_dhcpd_cfg);

    char *dhcpd_argv[] = {
        "/usr/sbin/dhcpd",
        "-lf", "/tmp_network/dhcpd/dhcpd.leases",
        "-pf", "/tmp_network/run/zvp_dhcpd.pid",
        "-cf", "/tmp_network/zvp_dhcpd.conf",
        ap_if,
        NULL
    };
    int dhrc = ws_run_argv_wait(ctx, dhcpd_argv, 3000);
    pid_t dhpid = ws_read_pid_file("/tmp_network/run/zvp_dhcpd.pid");
    ws_logf(ctx, "[wifi_shell] dhcpd(%s) rc=%d pid=%d", ap_if, dhrc, (int)dhpid);

    ws_copy_safe_trunc(ctx->local_ip, sizeof(ctx->local_ip), ZVP_WIFI_SHELL_AP_IP);
    ws_copy_safe_trunc(ctx->local_if, sizeof(ctx->local_if), ap_if);
    ctx->net_mode = ZVP_WS_NET_AP;
    ws_logf(ctx, "[wifi_shell] AP ready ssid=%s psk=%s ip=%s if=%s",
            ctx->active_ssid, ctx->active_psk, ctx->local_ip, ctx->local_if);
    return 0;
}

static void ws_handle_exec(zvp_wifi_shell_ctx_t *ctx, int cfd, const char *cmd_str)
{
    int pfd[2] = { -1, -1 };
    if (pipe(pfd) != 0) {
        (void)ws_send_fmt(cfd, "ERR pipe errno=%d\n", errno);
        return;
    }
    ws_set_cloexec(pfd[0]);

    pid_t pid = fork();
    if (pid < 0) {
        int e = errno;
        close(pfd[0]);
        close(pfd[1]);
        (void)ws_send_fmt(cfd, "ERR fork errno=%d\n", e);
        return;
    }
    if (pid == 0) {
        setsid();
        sigset_t ss;
        sigemptyset(&ss);
        sigprocmask(SIG_SETMASK, &ss, NULL);
        signal(SIGPIPE, SIG_DFL);
        close(pfd[0]);
        dup2(pfd[1], 1);
        dup2(pfd[1], 2);
        if (pfd[1] > 2) close(pfd[1]);
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, 0);
            if (devnull > 2) close(devnull);
        }
        execl("/bin/sh", "sh", "-c", cmd_str, (char *)NULL);
        _exit(127);
    }

    close(pfd[1]);
    uint8_t chunk[2048];
    for (;;) {
        if (__atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE)) {
            (void)kill(-pid, SIGKILL);
            break;
        }
        struct pollfd fds = { .fd = pfd[0], .events = POLLIN, .revents = 0 };
        int pr = poll(&fds, 1, 500);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) {
            continue;
        }
        ssize_t n = read(pfd[0], chunk, sizeof(chunk));
        if (n <= 0) {
            break;
        }
        if (ws_send_fmt(cfd, "OUT %u\n", (unsigned)n) != 0 ||
            ws_send_all(cfd, chunk, (size_t)n) != 0) {
            (void)kill(-pid, SIGKILL);
            break;
        }
    }
    close(pfd[0]);
    int st = 0;
    pid_t wr = waitpid(pid, &st, 0);
    int exit_code = (wr == pid && WIFEXITED(st))
                        ? WEXITSTATUS(st)
                        : ((wr < 0 && errno == ECHILD) ? 0 : -1);
    (void)ws_send_fmt(cfd, "EXIT %d\n", exit_code);
}

static void ws_handle_put(zvp_wifi_shell_ctx_t *ctx, int cfd, const zvp_ws_cmd_t *cmd)
{
    if (!zvp_wifi_shell_is_safe_path(cmd->arg)) {
        (void)ws_send_fmt(cfd, "ERR unsafe_path\n");
        return;
    }
    char tmp_path[280];
    snprintf(tmp_path, sizeof(tmp_path), "%.255s.zvp_tmp", cmd->arg);
    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        (void)ws_send_fmt(cfd, "ERR open errno=%d\n", errno);
        return;
    }
    if (ws_send_fmt(cfd, "READY\n") != 0) {
        close(fd);
        (void)unlink(tmp_path);
        return;
    }

    uint8_t buf[4096];
    uint32_t rem = cmd->size;
    uint32_t crc = 0u;
    bool ok = true;
    while (rem > 0u) {
        size_t want = (rem > sizeof(buf)) ? sizeof(buf) : (size_t)rem;
        if (ws_recv_exact(cfd, buf, want, ctx) != 0) {
            ok = false;
            break;
        }
        crc = zvp_wifi_shell_crc32_update(crc, buf, want);
        size_t written = 0u;
        while (written < want) {
            ssize_t w = write(fd, buf + written, want - written);
            if (w <= 0) {
                if (w < 0 && errno == EINTR) continue;
                ok = false;
                break;
            }
            written += (size_t)w;
        }
        if (!ok) break;
        rem -= (uint32_t)want;
    }
    (void)fsync(fd);
    close(fd);

    if (!ok) {
        (void)unlink(tmp_path);
        (void)ws_send_fmt(cfd, "ERR recv_or_write_failed\n");
        return;
    }
    if (cmd->crc32 != 0u && crc != cmd->crc32) {
        (void)unlink(tmp_path);
        (void)ws_send_fmt(cfd, "ERR crc_mismatch got=%08x exp=%08x\n",
                          (unsigned)crc, (unsigned)cmd->crc32);
        return;
    }
    if (ends_with(cmd->arg, ".so") || ends_with(cmd->arg, ".sh") || ends_with(cmd->arg, ".elf")) {
        (void)chmod(tmp_path, 0755);
    }
    if (rename(tmp_path, cmd->arg) != 0) {
        int e = errno;
        (void)unlink(tmp_path);
        (void)ws_send_fmt(cfd, "ERR rename errno=%d\n", e);
        return;
    }
    ws_logf(ctx, "[wifi_shell] PUT ok path=%s bytes=%u crc=%08x",
            cmd->arg, (unsigned)cmd->size, (unsigned)crc);
    (void)ws_send_fmt(cfd, "OK %u %08x\n", (unsigned)cmd->size, (unsigned)crc);
}

static void ws_handle_get(zvp_wifi_shell_ctx_t *ctx, int cfd, const char *path)
{
    if (!zvp_wifi_shell_is_safe_path(path)) {
        (void)ws_send_fmt(cfd, "ERR unsafe_path\n");
        return;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        (void)ws_send_fmt(cfd, "ERR open errno=%d\n", errno);
        return;
    }
    uint8_t buf[4096];
    uint64_t total = 0u;
    uint32_t crc = 0u;
    for (;;) {
        if (__atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE)) {
            break;
        }
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        crc = zvp_wifi_shell_crc32_update(crc, buf, (size_t)n);
        total += (uint64_t)n;
        if (ws_send_fmt(cfd, "OUT %u\n", (unsigned)n) != 0 ||
            ws_send_all(cfd, buf, (size_t)n) != 0) {
            close(fd);
            return;
        }
    }
    close(fd);
    (void)ws_send_fmt(cfd, "END %llu %08x\n", (unsigned long long)total, (unsigned)crc);
}

#if defined(__arm__) && ZVP_FEAT_CRAW
static const char *p5_parse_u32(const char *p, unsigned base, unsigned *out)
{
    while (*p == ' ' || *p == '\t') p++;
    unsigned v = 0u;
    int any = 0;
    while (*p) {
        unsigned d = 99u;
        if (*p >= '0' && *p <= '9') d = (unsigned)(*p - '0');
        else if (base == 16u && *p >= 'a' && *p <= 'f') d = 10u + (unsigned)(*p - 'a');
        else if (base == 16u && *p >= 'A' && *p <= 'F') d = 10u + (unsigned)(*p - 'A');
        if (d >= base) break;
        v = v * base + d;
        any = 1;
        p++;
    }
    if (any) *out = v;
    return p;
}

/* 方案 B 单帧只读安全验证：分配真实 DMM :uc 缓冲，触发 Port 5 (0xFC0A9200) + RdcW0 (0xFC0A8000) 抓 1 帧 */
static void ws_handle_p5probe(zvp_wifi_shell_ctx_t *ctx, int cfd, const char *line)
{
    unsigned w = 6048u, h = 256u, ctrl = 0x12u, rdc_mode = 1u, flags = 0x01u;
    {
        const char *p = line + 7;
        p = p5_parse_u32(p, 10u, &w);
        p = p5_parse_u32(p, 10u, &h);
        p = p5_parse_u32(p, 16u, &ctrl);
        p = p5_parse_u32(p, 10u, &rdc_mode);
        (void)p5_parse_u32(p, 16u, &flags);
    }
    unsigned do_gate = (flags & 0x01u) ? 1u : 0u;
    if (w < 256u || w > 6144u || (w & 31u) != 0u || h < 64u || h > 3500u) {
        (void)ws_send_fmt(cfd, "ERR bad_dims w=%u h=%u\n", w, h);
        return;
    }

    static const uint32_t k_uts[] = { 0x307u, 0x308u, 0x288u, 0x3C2u, 0x3C8u };
    uint32_t frame_bytes = w * h; /* encType=2: 1.000 B/px */
    uint16_t uh = 0u;
    uint32_t dmm_pa = 0u, dmm_sz = 0u, used_ut = 0u;
    for (size_t i = 0; i < sizeof(k_uts) / sizeof(k_uts[0]); ++i) {
        uint16_t u = 0u;
        uint32_t p = 0u, s = 0u;
        int rc = zvp_hal_dmm_alloc(k_uts[i], &u, &p, &s);
        if (rc == 0 && p != 0u && s >= frame_bytes) {
            uh = u;
            dmm_pa = p;
            dmm_sz = s;
            used_ut = k_uts[i];
            break;
        }
        if (rc == 0 && u != 0u) {
            (void)zvp_hal_dmm_free(u);
        }
    }
    if (uh == 0u) {
        (void)ws_send_fmt(cfd, "ERR dmm_alloc_failed need=%u\n", frame_bytes);
        return;
    }

    uint32_t aif0_en = 0u, aif0_win = 0u, tg_fmt = 0u;
    (void)zvp_hal_phys_read(0xFC0A1404u, &aif0_en, 4u);
    (void)zvp_hal_phys_read(0xFC0A143Cu, &aif0_win, 4u);
    (void)zvp_hal_phys_read(0xFC0A7064u, &tg_fmt, 4u);
    if ((aif0_en & 1u) == 0u) {
        (void)zvp_hal_dmm_free(uh);
        (void)ws_send_fmt(cfd, "ERR aif0_off en=0x%08x win=0x%08x tg=0x%x\n",
                          aif0_en, aif0_win, tg_fmt);
        return;
    }

    int memfd = open("/dev/mem", O_RDWR | O_SYNC);
    if (memfd < 0) {
        (void)zvp_hal_dmm_free(uh);
        (void)ws_send_fmt(cfd, "ERR open_mem errno=%d\n", errno);
        return;
    }

    uint32_t map_sz = (frame_bytes + 0xFFFu) & ~0xFFFu;
    uint8_t *dmm_va = (uint8_t *)mmap(NULL, map_sz, PROT_READ | PROT_WRITE, MAP_SHARED, memfd, (off_t)dmm_pa);
    if (dmm_va == MAP_FAILED) {
        close(memfd);
        (void)zvp_hal_dmm_free(uh);
        (void)ws_send_fmt(cfd, "ERR mmap_dmm pa=0x%08x sz=0x%x errno=%d\n", dmm_pa, map_sz, errno);
        return;
    }

    memset(dmm_va, 0xA5, frame_bytes);
    __sync_synchronize();

    /* 备份原始寄存器 */
    uint32_t bak_8014 = 0u, bak_8700 = 0u, bak_8714 = 0u, bak_8800 = 0u, bak_8810 = 0u;
    uint32_t bak_9200 = 0u, bak_9204 = 0u, bak_9208 = 0u, bak_a000 = 0u;
    (void)zvp_hal_phys_read(0xFC0A8014u, &bak_8014, 4u);
    (void)zvp_hal_phys_read(0xFC0A8700u, &bak_8700, 4u);
    (void)zvp_hal_phys_read(0xFC0A8714u, &bak_8714, 4u);
    (void)zvp_hal_phys_read(0xFC0A8800u, &bak_8800, 4u);
    (void)zvp_hal_phys_read(0xFC0A8810u, &bak_8810, 4u);
    (void)zvp_hal_phys_read(0xFC0A9200u, &bak_9200, 4u);
    (void)zvp_hal_phys_read(0xFC0A9204u, &bak_9204, 4u);
    (void)zvp_hal_phys_read(0xFC0A9208u, &bak_9208, 4u);
    (void)zvp_hal_phys_read(0xFC0A0000u, &bak_a000, 4u);

    /* 1) RdcW0 配置 (保持现有 0xFC0A8720..30 曲线不动) */
    uint32_t v_8014 = (bak_8014 & ~3u) | (rdc_mode & 3u);
    uint32_t v_blks = (w * h) / 32u - 1u;
    uint32_t zero = 0u;
    uint32_t v_9204 = (flags & 0x02u) ? (bak_9204 | 1u) : (bak_9204 & ~1u);
    uint32_t v_9208 = (flags & 0x04u) ? (bak_9208 | 0x80000000u) : bak_9208;
    uint32_t v_hm1 = h - 1u;
    uint32_t v_ctrl = ctrl;
    uint32_t v_w = w;
    uint32_t v_pa = dmm_pa;

    (void)zvp_hal_phys_write(0xFC0A8014u, &v_8014, 4u);
    (void)zvp_hal_phys_write(0xFC0A8714u, &v_blks, 4u);
    (void)zvp_hal_phys_write(0xFC0A8700u, &zero, 4u);
    if (flags & 0x08u) {
        uint32_t v_8800 = bak_8800 | 0x00010000u;
        uint32_t v_8810 = (((w >> 2) - 1u) << 16) | (h - 1u);
        (void)zvp_hal_phys_write(0xFC0A8800u, &v_8800, 4u);
        (void)zvp_hal_phys_write(0xFC0A8810u, &v_8810, 4u);
    }

    /* 2) Port 5 DMA 单帧配置 (numFrames=1, outer_repeat=0) */
    (void)zvp_hal_phys_write(0xFC0A9204u, &v_9204, 4u);
    if (!(flags & 0x20u)) {
        (void)zvp_hal_phys_write(0xFC0A9200u, &v_ctrl, 4u);
    }
    (void)zvp_hal_phys_write(0xFC0A9220u, &v_pa, 4u);
    (void)zvp_hal_phys_write(0xFC0A9224u, &v_w, 4u);
    (void)zvp_hal_phys_write(0xFC0A9228u, &zero, 4u);
    (void)zvp_hal_phys_write(0xFC0A922Cu, &v_hm1, 4u);
    (void)zvp_hal_phys_write(0xFC0A9230u, &zero, 4u);
    (void)zvp_hal_phys_write(0xFC0A9234u, &zero, 4u);
    (void)zvp_hal_phys_write(0xFC0A9238u, &zero, 4u);
    (void)zvp_hal_phys_write(0xFC0A923Cu, &zero, 4u);
    if (flags & 0x04u) {
        (void)zvp_hal_phys_write(0xFC0A9208u, &v_9208, 4u);
    }
    __sync_synchronize();

    /* 3) 启动：DMA reset+start -> RdcW0 start -> CamAif gate (bit 7 & bit 15) */
    uint32_t v_rst = 4u, v_go = 2u, v_rgo = 0x100u, v_g7 = (1u << 7), v_g15 = (1u << 15);
    if (!(flags & 0x40u)) {
        (void)zvp_hal_phys_write(0xFC0A9000u, &v_rst, 4u);
        (void)zvp_hal_phys_write(0xFC0A9000u, &v_go, 4u);
    }
    (void)zvp_hal_phys_write(0xFC0A8700u, &v_rgo, 4u);
    if (do_gate != 0u) {
        (void)zvp_hal_phys_write(0xFC0A0000u, &v_g7, 4u);
        (void)zvp_hal_phys_write(0xFC0A0000u, &v_g15, 4u);
    }
    if (flags & 0x20u) {
        (void)zvp_hal_phys_write(0xFC0A9200u, &v_ctrl, 4u);
    }

    uint32_t st_first = 0u, cu_first = 0u, st_last = 0u, cu_last = 0u, cu_max = 0u;
    uint32_t rdc_st = 0u, top_st = 0u, a000_now = 0u, c9200_mid = 0u, c9208_mid = 0u;
    int busy_seen = 0, done_seen = 0;
    for (int t = 0; t < 60; ++t) {
        usleep(5000);
        uint32_t st = 0u, cu = 0u;
        (void)zvp_hal_phys_read(0xFC0A9204u, &st, 4u);
        (void)zvp_hal_phys_read(0xFC0A9210u, &cu, 4u);
        if (t == 0) {
            st_first = st;
            cu_first = cu;
            (void)zvp_hal_phys_read(0xFC0A9200u, &c9200_mid, 4u);
            (void)zvp_hal_phys_read(0xFC0A9208u, &c9208_mid, 4u);
        }
        st_last = st;
        cu_last = cu;
        if (cu > cu_max) cu_max = cu;
        if (st & 0x80000000u) busy_seen = 1;
        if ((flags & 0x02u) ? ((st & 0x80000000u) == 0u && t >= 2 && cu != 0u) : ((st & 1u) != 0u)) {
            done_seen = 1;
            break;
        }
    }
    (void)zvp_hal_phys_read(0xFC0A8700u, &rdc_st, 4u);
    (void)zvp_hal_phys_read(0xFC0A9004u, &top_st, 4u);
    (void)zvp_hal_phys_read(0xFC0A0000u, &a000_now, 4u);

    /* 4) 安全停止并还原 */
    if (do_gate != 0u) {
        (void)zvp_hal_phys_write(0xFC0A0004u, &v_g15, 4u);
    }
    (void)zvp_hal_phys_write(0xFC0A9200u, &zero, 4u);
    (void)zvp_hal_phys_write(0xFC0A9208u, &bak_9208, 4u);
    (void)zvp_hal_phys_write(0xFC0A8700u, &bak_8700, 4u);
    usleep(10000);
    (void)zvp_hal_phys_write(0xFC0A8014u, &bak_8014, 4u);
    (void)zvp_hal_phys_write(0xFC0A8714u, &bak_8714, 4u);
    (void)zvp_hal_phys_write(0xFC0A8800u, &bak_8800, 4u);
    (void)zvp_hal_phys_write(0xFC0A8810u, &bak_8810, 4u);
    (void)zvp_hal_phys_write(0xFC0A9204u, &bak_9204, 4u);
    __sync_synchronize();

    /* 5) 统计被 DMA 改写的字节数 */
    uint32_t changed = 0u;
    for (uint32_t i = 0u; i < frame_bytes; ++i) {
        if (dmm_va[i] != 0xA5u) changed++;
    }
    const uint32_t *wptr = (const uint32_t *)dmm_va;
    uint32_t w0 = wptr[0], w1 = wptr[1], w2 = wptr[2], w3 = wptr[3];

    if (changed > 0u) {
        int out_fd = open("/tmp/p5_probe.bin", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out_fd >= 0) {
            uint32_t left = frame_bytes;
            const uint8_t *p = dmm_va;
            while (left > 0u) {
                ssize_t wr = write(out_fd, p, left > 65536u ? 65536u : left);
                if (wr <= 0) break;
                p += wr;
                left -= (uint32_t)wr;
            }
            close(out_fd);
        }
    }

    munmap(dmm_va, map_sz);
    close(memfd);
    (void)zvp_hal_dmm_free(uh);

    ws_logf(ctx, "[p5probe] ut=0x%x pa=0x%08x sz=0x%x %ux%u ctrl=0x%x rm=%u gate=%u chg=%u/%u busy=%d done=%d st=%08x/%08x cu=%08x/%08x/%08x rdc=%08x top=%08x a0=%08x->%08x w=%08x,%08x,%08x,%08x",
            used_ut, dmm_pa, dmm_sz, w, h, ctrl, rdc_mode, do_gate,
            changed, frame_bytes, busy_seen, done_seen,
            st_first, st_last, cu_first, cu_max, cu_last,
            rdc_st, top_st, bak_a000, a000_now, w0, w1, w2, w3);
    (void)ws_send_fmt(cfd, "OK P5 ut=0x%x pa=0x%08x sz=0x%x %ux%u f=%x chg=%u/%u busy=%d done=%d c=%08x/%08x st=%08x->%08x cu=%08x->%08x rdc=%08x top=%08x a0=%08x->%08x w=%08x,%08x,%08x,%08x\n",
                      used_ut, dmm_pa, dmm_sz, w, h, flags, changed, frame_bytes,
                      busy_seen, done_seen, c9200_mid, c9208_mid, st_first, st_last, cu_first, cu_max,
                      rdc_st, top_st, bak_a000, a000_now, w0, w1, w2, w3);
}

/* 方案 B 真机实证：CamCore::RdcW0 (0xF3010000/400) + CamCore::W0 (0xF3002380) 单帧抓拍 */
static void ws_handle_w0probe(zvp_wifi_shell_ctx_t *ctx, int cfd, const char *line)
{
    unsigned w = 6048u, h = 512u, ctrl = 0x3u, rdc_mode = 1u, flags = 0x07u;
    {
        const char *p = line + 7;
        p = p5_parse_u32(p, 10u, &w);
        p = p5_parse_u32(p, 10u, &h);
        p = p5_parse_u32(p, 16u, &ctrl);
        p = p5_parse_u32(p, 10u, &rdc_mode);
        (void)p5_parse_u32(p, 16u, &flags);
    }
    if (w < 256u || w > 6144u || (w & 31u) != 0u || h < 64u || h > 4100u) {
        (void)ws_send_fmt(cfd, "ERR bad_dims w=%u h=%u\n", w, h);
        return;
    }

    static const uint32_t k_uts[] = { 0x307u, 0x308u, 0x288u, 0x3C2u, 0x3C8u };
    uint32_t frame_bytes = w * h; /* cRAW encType=2: 1.000 B/px */
    uint16_t uh = 0u;
    uint32_t dmm_pa = 0u;
    for (size_t i = 0; i < sizeof(k_uts) / sizeof(k_uts[0]); ++i) {
        uint16_t u = 0u;
        uint32_t p = 0u, s = 0u;
        int rc = zvp_hal_dmm_alloc(k_uts[i], &u, &p, &s);
        if (rc == 0 && p != 0u && s >= frame_bytes) {
            uh = u; dmm_pa = p;
            break;
        }
        if (rc == 0 && u != 0u) (void)zvp_hal_dmm_free(u);
    }
    if (uh == 0u) {
        (void)ws_send_fmt(cfd, "ERR dmm_alloc_failed need=%u\n", frame_bytes);
        return;
    }

    int memfd = open("/dev/mem", O_RDWR | O_SYNC);
    if (memfd < 0) {
        (void)zvp_hal_dmm_free(uh);
        (void)ws_send_fmt(cfd, "ERR open_mem errno=%d\n", errno);
        return;
    }
    uint32_t map_sz = (frame_bytes + 0xFFFu) & ~0xFFFu;
    uint8_t *dmm_va = (uint8_t *)mmap(NULL, map_sz, PROT_READ | PROT_WRITE, MAP_SHARED, memfd, (off_t)dmm_pa);
    if (dmm_va == MAP_FAILED) {
        close(memfd);
        (void)zvp_hal_dmm_free(uh);
        (void)ws_send_fmt(cfd, "ERR mmap_dmm pa=0x%08x sz=0x%x errno=%d\n", dmm_pa, map_sz, errno);
        return;
    }
    memset(dmm_va, 0xA5, frame_bytes);
    __sync_synchronize();

    /* 备份现场寄存器 */
    uint32_t bak_top0 = 0u, bak_top8 = 0u, bak_h478 = 0u, bak_c04 = 0u, bak_c10 = 0u;
    uint32_t bak_0c = 0u, bak_404 = 0u, bak_414 = 0u;
    uint32_t bak_w0c = 0u, bak_w0pa = 0u, bak_w0w = 0u, bak_w0h = 0u;
    (void)zvp_hal_phys_read(0xF3000000u, &bak_top0, 4u);
    (void)zvp_hal_phys_read(0xF3000008u, &bak_top8, 4u);
    (void)zvp_hal_phys_read(0xF3000478u, &bak_h478, 4u);
    (void)zvp_hal_phys_read(0xF3000C04u, &bak_c04, 4u);
    (void)zvp_hal_phys_read(0xF3000C10u, &bak_c10, 4u);
    (void)zvp_hal_phys_read(0xF301000Cu, &bak_0c, 4u);
    (void)zvp_hal_phys_read(0xF3010404u, &bak_404, 4u);
    (void)zvp_hal_phys_read(0xF3010414u, &bak_414, 4u);
    (void)zvp_hal_phys_read(0xF3002380u, &bak_w0c, 4u);
    (void)zvp_hal_phys_read(0xF30023A0u, &bak_w0pa, 4u);
    (void)zvp_hal_phys_read(0xF30023A4u, &bak_w0w, 4u);
    (void)zvp_hal_phys_read(0xF30023ACu, &bak_w0h, 4u);

    uint32_t zero = 0u, one = 1u, v_18 = 0x18u;
    uint32_t v_blks = (w * h) / 32u - 1u;
    uint32_t v_hm1 = h - 1u, v_w = w, v_pa = dmm_pa;
    uint32_t v_h478 = bak_h478 | 1u;
    uint32_t v_w0c = ctrl, v_w0prep = ctrl & ~1u;

    /* 1) RdcW0: cRAW mode=1, enable=0 (W0_HIT 实测), blks=(w*h)/32-1, 脉冲锁存 0xF3010004 */
    (void)zvp_hal_phys_write(0xF301000Cu, &rdc_mode, 4u);
    (void)zvp_hal_phys_write(0xF3010404u, &zero, 4u);
    (void)zvp_hal_phys_write(0xF3010414u, &v_blks, 4u);
    (void)zvp_hal_phys_write(0xF3010004u, &zero, 4u);
    __sync_synchronize();
    (void)zvp_hal_phys_write(0xF3010004u, &one, 4u);

    /* 2) W0 DMA (0xF3002380) */
    (void)zvp_hal_phys_write(0xF3002380u, &v_w0prep, 4u);
    (void)zvp_hal_phys_write(0xF30023A0u, &v_pa, 4u);
    (void)zvp_hal_phys_write(0xF30023A4u, &v_w, 4u);
    (void)zvp_hal_phys_write(0xF30023A8u, &zero, 4u);
    (void)zvp_hal_phys_write(0xF30023ACu, &v_hm1, 4u);
    __sync_synchronize();

    /* 3) 上游开关: flags bit0=HEAD0 0x478|=1, bit1=TOP 0x00/0x08|=0x18, bit2=C0 0xC10=1 */
    if (flags & 0x01u) (void)zvp_hal_phys_write(0xF3000478u, &v_h478, 4u);
    if (flags & 0x04u) {
        (void)zvp_hal_phys_write(0xF3000C04u, &zero, 4u);
        (void)zvp_hal_phys_write(0xF3000C10u, &one, 4u);
    }
    if (flags & 0x02u) {
        (void)zvp_hal_phys_write(0xF3000008u, &v_18, 4u);
        (void)zvp_hal_phys_write(0xF3000000u, &v_18, 4u);
    }
    if (flags & 0x08u) {
        uint32_t v_38 = 0x100u;
        (void)zvp_hal_phys_write(0xF3000038u, &v_38, 4u);
    }
    __sync_synchronize();
    (void)zvp_hal_phys_write(0xF3002380u, &v_w0c, 4u);
    __sync_synchronize();

    uint32_t st0 = 0u, st_last = 0u, cu0 = 0u, cu_max = 0u, f8_max = 0u;
    uint32_t top_mid = 0u, h478_mid = 0u, r404_mid = 0u;
    int busy_seen = 0, done_seen = 0;
    for (int t = 0; t < 60; ++t) {
        usleep(5000);
        uint32_t st = 0u, cu = 0u, f8 = 0u;
        (void)zvp_hal_phys_read(0xF3002384u, &st, 4u);
        (void)zvp_hal_phys_read(0xF3002388u, &f8, 4u);
        (void)zvp_hal_phys_read(0xF3002390u, &cu, 4u);
        if (t == 0) {
            st0 = st; cu0 = cu;
            (void)zvp_hal_phys_read(0xF3000000u, &top_mid, 4u);
            (void)zvp_hal_phys_read(0xF3000478u, &h478_mid, 4u);
            (void)zvp_hal_phys_read(0xF3010404u, &r404_mid, 4u);
        }
        st_last = st;
        if (cu > cu_max) cu_max = cu;
        if (f8 > f8_max) f8_max = f8;
        if (st & 0x80000000u) busy_seen = 1;
        if (busy_seen && !(st & 0x80000000u)) { done_seen = 1; break; }
    }

    /* 4) 安全停止并还原 */
    uint32_t v_stop = 2u;
    (void)zvp_hal_phys_write(0xF3002380u, &v_stop, 4u);
    usleep(10000);
    if (flags & 0x01u) (void)zvp_hal_phys_write(0xF3000478u, &bak_h478, 4u);
    if (flags & 0x04u) {
        (void)zvp_hal_phys_write(0xF3000C10u, &bak_c10, 4u);
        (void)zvp_hal_phys_write(0xF3000C04u, &bak_c04, 4u);
    }
    if (flags & 0x02u) {
        if ((bak_top0 & 0x18u) == 0u) {
            uint32_t clr = 0x18u;
            (void)zvp_hal_phys_write(0xF3000004u, &clr, 4u);
        }
        if ((bak_top8 & 0x18u) == 0u) {
            uint32_t clr = 0x18u;
            (void)zvp_hal_phys_write(0xF300000Cu, &clr, 4u);
        }
    }
    (void)zvp_hal_phys_write(0xF3010404u, &bak_404, 4u);
    (void)zvp_hal_phys_write(0xF3010414u, &bak_414, 4u);
    (void)zvp_hal_phys_write(0xF301000Cu, &bak_0c, 4u);
    (void)zvp_hal_phys_write(0xF30023A0u, &bak_w0pa, 4u);
    (void)zvp_hal_phys_write(0xF30023A4u, &bak_w0w, 4u);
    (void)zvp_hal_phys_write(0xF30023ACu, &bak_w0h, 4u);
    (void)zvp_hal_phys_write(0xF3002380u, &bak_w0c, 4u);
    __sync_synchronize();

    uint32_t changed = 0u;
    for (uint32_t i = 0u; i < frame_bytes; ++i) {
        if (dmm_va[i] != 0xA5u) changed++;
    }
    const uint32_t *wptr = (const uint32_t *)dmm_va;
    uint32_t w0 = wptr[0], w1 = wptr[1], w2 = wptr[2], w3 = wptr[3];
    if (changed > 0u) {
        int out_fd = open("/log/w0_probe.bin", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out_fd >= 0) {
            uint32_t left = (frame_bytes > (4u * 1024u * 1024u)) ? (4u * 1024u * 1024u) : frame_bytes;
            const uint8_t *p = dmm_va;
            while (left > 0u) {
                ssize_t wr = write(out_fd, p, left > 65536u ? 65536u : left);
                if (wr <= 0) break;
                p += wr;
                left -= (uint32_t)wr;
            }
            close(out_fd);
        }
    }
    munmap(dmm_va, map_sz);
    close(memfd);
    (void)zvp_hal_dmm_free(uh);

    ws_logf(ctx, "[w0probe] pa=0x%08x %ux%u f=%x chg=%u/%u busy=%d done=%d st=%08x->%08x cu=%08x->%08x f8=%08x top=%08x h478=%08x r404=%08x w=%08x,%08x,%08x,%08x",
            dmm_pa, w, h, flags, changed, frame_bytes, busy_seen, done_seen,
            st0, st_last, cu0, cu_max, f8_max, top_mid, h478_mid, r404_mid, w0, w1, w2, w3);
    (void)ws_send_fmt(cfd, "OK W0 pa=0x%08x %ux%u f=%x chg=%u/%u busy=%d done=%d st=%08x->%08x cu=%08x->%08x f8=%08x top=%08x h478=%08x r404=%08x w=%08x,%08x,%08x,%08x\n",
                      dmm_pa, w, h, flags, changed, frame_bytes, busy_seen, done_seen,
                      st0, st_last, cu0, cu_max, f8_max, top_mid, h478_mid, r404_mid, w0, w1, w2, w3);
}

/* 方案 B 连续多帧硬件 3D 自动回绕环形缓冲实测:
 * W0RING <width_bytes> <height> <num_slots> <dur_ms> <rdc_mode> <flags_hex> [ctrl_hex]
 * rdc_mode: 0=RdcW0 bypass(0x000C=0), 1=RdcW0 case2 cRAW(0x000C=1,0x400=0x000),
 *           2=RdcW0 case5 bypass(0x000C=1,0x400=0x100), 3=RdcW0 case1(0x000C=2,0x500)
 * flags: bit0=HEAD0 0x478|=1, bit1=TOP 0x00/08|=0x18, bit2=C0 0xC10=1,
 *        bit3=0xF3000038=0x100, bit4=0xF3000118/178|=0x10 (RdcW0),
 *        bit5=soft-reset W0 (bit30) before arm, bit6=tightly packed (frame_skip=0),
 *        bit7=keep HEAD0 bit0 set in poll loop, bit8=trace events to log,
 *        bit9=re-arm W0 ctrl when f8 bit17 (frame done) or not busy,
 *        bit10=0xF3000118/178|=0x08 (RdcW0 0x400 clock bit) */
static void ws_handle_w0ring(zvp_wifi_shell_ctx_t *ctx, int cfd, const char *line)
{
    unsigned wb = 4032u, h = 1134u, nslots = 8u, dur_ms = 1000u, rdc_mode = 0u, flags = 0x2Fu, ctrl_val = 3u;
    {
        const char *p = line + 6;
        p = p5_parse_u32(p, 10u, &wb);
        p = p5_parse_u32(p, 10u, &h);
        p = p5_parse_u32(p, 10u, &nslots);
        p = p5_parse_u32(p, 10u, &dur_ms);
        p = p5_parse_u32(p, 10u, &rdc_mode);
        p = p5_parse_u32(p, 16u, &flags);
        (void)p5_parse_u32(p, 16u, &ctrl_val);
    }
    if (wb < 256u || wb > 8192u || (wb & 7u) != 0u ||
        h < 64u || h > 2900u || nslots < 2u || nslots > 32u ||
        dur_ms < 100u || dur_ms > 5000u) {
        (void)ws_send_fmt(cfd, "ERR bad_args wb=%u h=%u slots=%u dur=%u\n", wb, h, nslots, dur_ms);
        return;
    }

    uint32_t frame_bytes = wb * h;
    uint32_t slot_stride = (flags & 0x40u) ? frame_bytes : ((frame_bytes + 0xFFFu) & ~0xFFFu);
    uint32_t frame_skip  = slot_stride - frame_bytes;
    uint32_t total_bytes = slot_stride * nslots;
    if (total_bytes > (96u * 1024u * 1024u)) {
        (void)ws_send_fmt(cfd, "ERR ring_too_big total=%u\n", total_bytes);
        return;
    }

    static const uint32_t k_uts[] = { 0x307u, 0x308u, 0x288u, 0x3C2u, 0x3C8u };
    uint16_t uh = 0u;
    uint32_t dmm_pa = 0u, dmm_sz = 0u;
    for (size_t i = 0; i < sizeof(k_uts) / sizeof(k_uts[0]); ++i) {
        uint16_t u = 0u;
        uint32_t p = 0u, s = 0u;
        int rc = zvp_hal_dmm_alloc(k_uts[i], &u, &p, &s);
        if (rc == 0 && p != 0u && s >= total_bytes) {
            uh = u; dmm_pa = p; dmm_sz = s;
            break;
        }
        if (rc == 0 && u != 0u) (void)zvp_hal_dmm_free(u);
    }
    if (uh == 0u) {
        (void)ws_send_fmt(cfd, "ERR dmm_alloc_failed need=%u\n", total_bytes);
        return;
    }

    int memfd = open("/dev/mem", O_RDWR | O_SYNC);
    if (memfd < 0) {
        (void)zvp_hal_dmm_free(uh);
        (void)ws_send_fmt(cfd, "ERR open_mem errno=%d\n", errno);
        return;
    }
    uint32_t map_sz = (total_bytes + 0xFFFu) & ~0xFFFu;
    uint8_t *ring_va = (uint8_t *)mmap(NULL, map_sz, PROT_READ | PROT_WRITE, MAP_SHARED, memfd, (off_t)dmm_pa);
    if (ring_va == MAP_FAILED) {
        close(memfd);
        (void)zvp_hal_dmm_free(uh);
        (void)ws_send_fmt(cfd, "ERR mmap errno=%d\n", errno);
        return;
    }

    /* 为每个槽写入唯一哨兵字节 0xA0 + slot_idx，精确验证硬件是否逐槽写入 */
    for (uint32_t s = 0u; s < nslots; ++s) {
        memset(ring_va + s * slot_stride, (int)(0xA0u + (s & 0x0Fu)), frame_bytes);
    }
    __sync_synchronize();

    uint32_t bak_top0 = 0u, bak_top8 = 0u, bak_38 = 0u, bak_118 = 0u, bak_178 = 0u;
    uint32_t bak_h478 = 0u, bak_c04 = 0u, bak_c10 = 0u;
    uint32_t bak_0c = 0u, bak_400 = 0u, bak_404 = 0u, bak_40c = 0u, bak_414 = 0u, bak_430 = 0u, bak_434 = 0u;
    uint32_t bak_w0[16] = {0};
    (void)zvp_hal_phys_read(0xF3000000u, &bak_top0, 4u);
    (void)zvp_hal_phys_read(0xF3000008u, &bak_top8, 4u);
    (void)zvp_hal_phys_read(0xF3000038u, &bak_38, 4u);
    (void)zvp_hal_phys_read(0xF3000118u, &bak_118, 4u);
    (void)zvp_hal_phys_read(0xF3000178u, &bak_178, 4u);
    (void)zvp_hal_phys_read(0xF3000478u, &bak_h478, 4u);
    (void)zvp_hal_phys_read(0xF3000C04u, &bak_c04, 4u);
    (void)zvp_hal_phys_read(0xF3000C10u, &bak_c10, 4u);
    (void)zvp_hal_phys_read(0xF301000Cu, &bak_0c, 4u);
    (void)zvp_hal_phys_read(0xF3010400u, &bak_400, 4u);
    (void)zvp_hal_phys_read(0xF3010404u, &bak_404, 4u);
    (void)zvp_hal_phys_read(0xF301040Cu, &bak_40c, 4u);
    (void)zvp_hal_phys_read(0xF3010414u, &bak_414, 4u);
    (void)zvp_hal_phys_read(0xF3010430u, &bak_430, 4u);
    (void)zvp_hal_phys_read(0xF3010434u, &bak_434, 4u);
    for (uint32_t i = 0u; i < 16u; ++i) {
        (void)zvp_hal_phys_read(0xF3002380u + i * 4u, &bak_w0[i], 4u);
    }

    uint32_t zero = 0u, one = 1u, v_18 = 0x18u, v_stop = 2u;
    /* 软复位 W0 (清除上次可能遗留的 BUSY) */
    (void)zvp_hal_phys_write(0xF3002380u, &v_stop, 4u);
    if (flags & 0x20u) {
        uint32_t sr = (1u << 30);
        (void)zvp_hal_phys_write(0xF3002384u, &sr, 4u);
        for (int k = 0; k < 20; ++k) {
            uint32_t st = 0u;
            (void)zvp_hal_phys_read(0xF3002384u, &st, 4u);
            if (!(st & 0x80000000u)) break;
            usleep(1000);
        }
    }

    /* 1) RdcW0 配置 (对齐 av-cam.bin CamCore::RdcW0::slot[7] 0x637760E0) */
    uint32_t clk_add = ((flags & 0x10u) ? 0x10u : 0u) | ((flags & 0x400u) ? 0x08u : 0u);
    if (clk_add != 0u) {
        uint32_t v118 = bak_118 | clk_add, v178 = bak_178 | clk_add;
        (void)zvp_hal_phys_write(0xF3000118u, &v118, 4u);
        (void)zvp_hal_phys_write(0xF3000178u, &v178, 4u);
    }
    if (rdc_mode == 1u || rdc_mode == 2u) {
        /* case 2 (cRAW 1B/px): 0x000C=1, 0x400=0x000; case 5 (bypass): 0x000C=1, 0x400=0x100 */
        uint32_t px_w = (rdc_mode == 1u) ? wb : (wb >> 1);
        uint32_t v_blks = (px_w * h) / 32u - 1u;
        uint32_t v_400 = (rdc_mode == 1u) ? 0u : 0x100u;
        uint32_t v_430 = 0x00030000u, v_434 = 0x000028A0u;
        uint32_t c0 = 0x0C8007D0u, c1 = 0x1FA41644u, c2 = 0x1C200FA0u, c3 = 0x2F2B2742u;
        (void)zvp_hal_phys_write(0xF301000Cu, &one, 4u);
        (void)zvp_hal_phys_write(0xF301040Cu, &zero, 4u);
        (void)zvp_hal_phys_write(0xF3010400u, &v_400, 4u);
        (void)zvp_hal_phys_write(0xF3010404u, &zero, 4u);
        (void)zvp_hal_phys_write(0xF3010414u, &v_blks, 4u);
        (void)zvp_hal_phys_write(0xF3010420u, &c0, 4u);
        (void)zvp_hal_phys_write(0xF3010424u, &c1, 4u);
        (void)zvp_hal_phys_write(0xF3010428u, &c2, 4u);
        (void)zvp_hal_phys_write(0xF301042Cu, &c3, 4u);
        (void)zvp_hal_phys_write(0xF3010430u, &v_430, 4u);
        (void)zvp_hal_phys_write(0xF3010434u, &v_434, 4u);
    } else if (rdc_mode == 3u) {
        /* case 1 (0x500 子通道): 0x000C=2 */
        uint32_t two = 2u;
        uint32_t v_510 = (((wb >> 2) - 1u) << 16) | (h - 1u);
        uint32_t s0 = 0x0C000400u, s1 = 0x3FFC1800u, s2 = 0x14000800u, s3 = 0x2FFF2000u;
        (void)zvp_hal_phys_write(0xF301000Cu, &two, 4u);
        (void)zvp_hal_phys_write(0xF301050Cu, &zero, 4u);
        (void)zvp_hal_phys_write(0xF301054Cu, &one, 4u);
        (void)zvp_hal_phys_write(0xF3010510u, &v_510, 4u);
        (void)zvp_hal_phys_write(0xF3010500u, &zero, 4u);
        (void)zvp_hal_phys_write(0xF3010504u, &zero, 4u);
        (void)zvp_hal_phys_write(0xF301052Cu, &s0, 4u);
        (void)zvp_hal_phys_write(0xF3010530u, &s1, 4u);
        (void)zvp_hal_phys_write(0xF3010534u, &s2, 4u);
        (void)zvp_hal_phys_write(0xF3010538u, &s3, 4u);
    } else {
        /* bypass: 0x000C=0 */
        uint32_t v_blks = ((wb >> 1) * h) / 32u - 1u;
        (void)zvp_hal_phys_write(0xF301000Cu, &zero, 4u);
        (void)zvp_hal_phys_write(0xF3010404u, &zero, 4u);
        (void)zvp_hal_phys_write(0xF3010414u, &v_blks, 4u);
    }
    (void)zvp_hal_phys_write(0xF3010004u, &zero, 4u);
    __sync_synchronize();
    (void)zvp_hal_phys_write(0xF3010004u, &one, 4u);

    /* 2) W0 3D 自动回绕环形描述符 (严格对齐 av-cam.bin 0x63d23518 mls 公式) */
    uint32_t v_hm1 = h - 1u;
    uint32_t v_nm1 = nslots - 1u;
    uint32_t v_wrap = (uint32_t)((int32_t)frame_skip - (int32_t)(slot_stride * nslots));
    uint32_t v_outer = 0xFFFFu;
    (void)zvp_hal_phys_write(0xF30023A0u, &dmm_pa, 4u);
    (void)zvp_hal_phys_write(0xF30023A4u, &wb, 4u);
    (void)zvp_hal_phys_write(0xF30023A8u, &zero, 4u);
    (void)zvp_hal_phys_write(0xF30023ACu, &v_hm1, 4u);
    (void)zvp_hal_phys_write(0xF30023B0u, &frame_skip, 4u);
    (void)zvp_hal_phys_write(0xF30023B4u, &v_nm1, 4u);
    (void)zvp_hal_phys_write(0xF30023B8u, &v_wrap, 4u);
    (void)zvp_hal_phys_write(0xF30023BCu, &v_outer, 4u);
    __sync_synchronize();

    /* 3) 打开 HEAD0/C0/TOP0/mux 并在最后置 W0 GO=ctrl_val */
    if (flags & 0x04u) {
        (void)zvp_hal_phys_write(0xF3000C04u, &zero, 4u);
        (void)zvp_hal_phys_write(0xF3000C10u, &one, 4u);
    }
    if (flags & 0x02u) {
        (void)zvp_hal_phys_write(0xF3000008u, &v_18, 4u);
        (void)zvp_hal_phys_write(0xF3000000u, &v_18, 4u);
    }
    if (flags & 0x08u) {
        uint32_t v_38 = 0x100u;
        (void)zvp_hal_phys_write(0xF3000038u, &v_38, 4u);
    }
    if (flags & 0x01u) {
        /* 重试确保 HEAD0 bit0 锁存为 1，消除与 VSYNC 竞态 */
        for (int r = 0; r < 6; ++r) {
            uint32_t v = bak_h478 | 1u, chk = 0u;
            (void)zvp_hal_phys_write(0xF3000478u, &v, 4u);
            __sync_synchronize();
            (void)zvp_hal_phys_read(0xF3000478u, &chk, 4u);
            if (chk & 1u) break;
            usleep(5000);
        }
    }
    uint32_t v_go = ctrl_val;
    __sync_synchronize();
    (void)zvp_hal_phys_write(0xF3002380u, &v_go, 4u);
    __sync_synchronize();

    /* 4) 以内核 SYS_clock_gettime(CLOCK_MONOTONIC) 轮询 cu 推进与回绕次数（规避 __clock_gettime64@GLIBC_2.34） */
    uint32_t ts0[2] = { 0u, 0u }, tsn[2] = { 0u, 0u };
    (void)syscall(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC */, ts0);
    uint32_t prev_slot = 0xFFFFFFFFu, slot_transitions = 0u, wraps = 0u;
    uint32_t cu_min = 0xFFFFFFFFu, cu_max = 0u, cu_last = 0u, st_last = 0u, h478_mid = 0u, f8_mid = 0u;
    uint32_t h478_drop = 0u, rearm_cnt = 0u, prev_cu = 0u, prev_f8 = 0xFFFFFFFFu, prev_st = 0xFFFFFFFFu;
    uint32_t tr_t[12] = {0}, tr_cu[12] = {0}, tr_st[12] = {0}, tr_f8[12] = {0}, tr_h[12] = {0};
    int tr_n = 0;
    for (;;) {
        (void)syscall(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC */, tsn);
        uint32_t dt = (uint32_t)((int32_t)(tsn[0] - ts0[0]) * 1000 + ((int32_t)tsn[1] - (int32_t)ts0[1]) / 1000000);
        if (dt >= dur_ms) break;
        uint32_t cu = 0u, st = 0u, f8 = 0u, hnow = 0u;
        (void)zvp_hal_phys_read(0xF3002390u, &cu, 4u);
        (void)zvp_hal_phys_read(0xF3002384u, &st, 4u);
        (void)zvp_hal_phys_read(0xF3002388u, &f8, 4u);
        (void)zvp_hal_phys_read(0xF3000478u, &hnow, 4u);
        if (cu_last == 0u) {
            h478_mid = hnow;
            f8_mid = f8;
        }
        if (!(hnow & 1u)) {
            h478_drop++;
            if (flags & 0x80u) {
                uint32_t vh = hnow | 1u;
                (void)zvp_hal_phys_write(0xF3000478u, &vh, 4u);
            }
        }
        if ((flags & 0x100u) && tr_n < 12 &&
            (cu != prev_cu || st != prev_st || f8 != prev_f8)) {
            tr_t[tr_n] = dt; tr_cu[tr_n] = cu; tr_st[tr_n] = st; tr_f8[tr_n] = f8; tr_h[tr_n] = hnow;
            tr_n++;
        }
        prev_f8 = f8;
        prev_st = st;
        cu_last = cu;
        st_last = st;
        if (f8 > f8_mid) f8_mid = f8;
        if (cu >= dmm_pa && cu < (dmm_pa + total_bytes)) {
            if (cu < cu_min) cu_min = cu;
            if (cu > cu_max) cu_max = cu;
            uint32_t cur_slot = (cu - dmm_pa) / slot_stride;
            if (prev_slot != 0xFFFFFFFFu && cur_slot != prev_slot) {
                slot_transitions++;
                if (cur_slot < prev_slot) wraps++;
            } else if (prev_cu > cu + (slot_stride >> 1)) {
                wraps++;
            }
            prev_slot = cur_slot;
            prev_cu = cu;
        }
        if ((flags & 0x200u) && ((f8 & 0x20000u) || !(st & 0x80000000u))) {
            uint32_t vh = bak_h478 | 1u;
            (void)zvp_hal_phys_write(0xF3000478u, &vh, 4u);
            (void)zvp_hal_phys_write(0xF3002380u, &v_go, 4u);
            rearm_cnt++;
        }
        usleep(1000);
    }

    /* 5) 安全停止并还原 */
    (void)zvp_hal_phys_write(0xF3002380u, &v_stop, 4u);
    usleep(10000);
    if (flags & 0x01u) (void)zvp_hal_phys_write(0xF3000478u, &bak_h478, 4u);
    if (flags & 0x08u) (void)zvp_hal_phys_write(0xF3000038u, &bak_38, 4u);
    if (flags & 0x04u) {
        (void)zvp_hal_phys_write(0xF3000C10u, &bak_c10, 4u);
        (void)zvp_hal_phys_write(0xF3000C04u, &bak_c04, 4u);
    }
    if (flags & 0x02u) {
        if ((bak_top0 & 0x18u) == 0u) (void)zvp_hal_phys_write(0xF3000004u, &v_18, 4u);
        if ((bak_top8 & 0x18u) == 0u) (void)zvp_hal_phys_write(0xF300000Cu, &v_18, 4u);
    }
    if (flags & 0x410u) {
        (void)zvp_hal_phys_write(0xF3000118u, &bak_118, 4u);
        (void)zvp_hal_phys_write(0xF3000178u, &bak_178, 4u);
    }
    (void)zvp_hal_phys_write(0xF3010400u, &bak_400, 4u);
    (void)zvp_hal_phys_write(0xF3010404u, &bak_404, 4u);
    (void)zvp_hal_phys_write(0xF301040Cu, &bak_40c, 4u);
    (void)zvp_hal_phys_write(0xF3010414u, &bak_414, 4u);
    (void)zvp_hal_phys_write(0xF3010430u, &bak_430, 4u);
    (void)zvp_hal_phys_write(0xF3010434u, &bak_434, 4u);
    (void)zvp_hal_phys_write(0xF301000Cu, &bak_0c, 4u);
    for (uint32_t i = 0u; i < 16u; ++i) {
        if (i != 1u && i != 4u) {
            (void)zvp_hal_phys_write(0xF3002380u + i * 4u, &bak_w0[i], 4u);
        }
    }
    __sync_synchronize();

    /* 6) 逐槽统计写入完成度并保存 slot 0 和 slot 3 用于离线解码与帧间差异验证 */
    uint32_t filled_slots = 0u;
    uint32_t s_pct[16] = {0};
    for (uint32_t s = 0u; s < nslots; ++s) {
        uint8_t mark = (uint8_t)(0xA0u + (s & 0x0Fu));
        const uint8_t *sp = ring_va + s * slot_stride;
        uint32_t chg = 0u, samples = 0u;
        for (uint32_t off = 0u; off < frame_bytes; off += 64u) {
            if (sp[off] != mark) chg++;
            samples++;
        }
        uint32_t pct = samples ? (chg * 100u / samples) : 0u;
        if (s < 16u) s_pct[s] = pct;
        if (pct >= 90u) filled_slots++;
    }
    if (filled_slots > 0u) {
        const char *paths[2] = { "/log/w0_ring_s0.bin", "/log/w0_ring_s3.bin" };
        uint32_t idxs[2] = { 0u, (nslots > 3u) ? 3u : (nslots - 1u) };
        for (int k = 0; k < 2; ++k) {
            int out_fd = open(paths[k], O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (out_fd >= 0) {
                const uint8_t *p = ring_va + idxs[k] * slot_stride;
                uint32_t left = frame_bytes;
                while (left > 0u) {
                    ssize_t wr = write(out_fd, p, left > 65536u ? 65536u : left);
                    if (wr <= 0) break;
                    p += wr;
                    left -= (uint32_t)wr;
                }
                close(out_fd);
            }
        }
    }

    /* 计算 slot0 与 slot1 采样差值 (证实不是同一帧重复) */
    uint32_t diff_cnt = 0u;
    const uint8_t *p0 = ring_va;
    const uint8_t *p1 = ring_va + slot_stride;
    for (uint32_t off = 0u; off < frame_bytes; off += 256u) {
        if (p0[off] != p1[off]) diff_cnt++;
    }

    munmap(ring_va, map_sz);
    close(memfd);
    (void)zvp_hal_dmm_free(uh);

    if (flags & 0x100u) {
        for (int i = 0; i < tr_n; ++i) {
            ws_logf(ctx, "[w0ring-tr] #%d t=%ums cu=%08x st=%08x f8=%08x h478=%08x",
                    i, tr_t[i], tr_cu[i], tr_st[i], tr_f8[i], tr_h[i]);
        }
    }
    ws_logf(ctx, "[w0ring] pa=0x%08x sz=0x%x wb=%u h=%u slots=%u stride=0x%x skip=0x%x wrap=0x%08x dur=%u rm=%u f=%x c=%x filled=%u/%u trans=%u wraps=%u diff01=%u hdrop=%u rearm=%u cu=%08x..%08x->%08x st=%08x h478=%08x f8=%08x",
            dmm_pa, dmm_sz, wb, h, nslots, slot_stride, frame_skip, v_wrap, dur_ms, rdc_mode, flags, ctrl_val,
            filled_slots, nslots, slot_transitions, wraps, diff_cnt, h478_drop, rearm_cnt, cu_min, cu_max, cu_last, st_last, h478_mid, f8_mid);
    (void)ws_send_fmt(cfd, "OK RING pa=0x%08x %ux%u slots=%u stride=0x%x c=%x f=%x filled=%u/%u trans=%u wraps=%u diff01=%u hdrop=%u rearm=%u cu=%08x..%08x->%08x st=%08x h478=%08x f8=%08x pct=%u,%u,%u,%u,%u,%u,%u,%u\n",
                      dmm_pa, wb, h, nslots, slot_stride, ctrl_val, flags, filled_slots, nslots, slot_transitions, wraps, diff_cnt,
                      h478_drop, rearm_cnt, cu_min, cu_max, cu_last, st_last, h478_mid, f8_mid,
                      s_pct[0], s_pct[1], s_pct[2], s_pct[3], s_pct[4], s_pct[5], s_pct[6], s_pct[7]);
}
/* 端到端实测 200Hz LIRO Hook (W0 硬件 cRAW 3D 自动回绕连续环, 零 SD 卡 I/O):
 * W0LIRO <dur_ms> [uncomp] */
static void ws_handle_w0liro(zvp_wifi_shell_ctx_t *ctx, int cfd, const char *line)
{
    unsigned dur_ms = 2000u, uncomp = 0u;
    {
        const char *p = line + 6;
        p = p5_parse_u32(p, 10u, &dur_ms);
        (void)p5_parse_u32(p, 10u, &uncomp);
    }
    if (dur_ms < 200u || dur_ms > 10000u) {
        (void)ws_send_fmt(cfd, "ERR bad_dur dur=%u\n", dur_ms);
        return;
    }

    zvp_craw_shm_t shm;
    memset(&shm, 0, sizeof(shm));
    if (zvp_hal_phys_read(ZVP_CRAW_SHM_PA, &shm, sizeof(shm)) != 0 ||
        shm.magic != ZVP_CRAW_SHM_MAGIC) {
        (void)ws_send_fmt(cfd, "ERR liro_not_installed magic=0x%08x\n", shm.magic);
        return;
    }
    if (shm.mode != ZVP_CRAW_LIRO_RAW_W0 || shm.ring_base_pa == 0u || shm.slot_count < 2u) {
        (void)ws_send_fmt(cfd, "ERR bad_shm mode=%u pa=0x%08x slots=%u\n",
                          shm.mode, shm.ring_base_pa, shm.slot_count);
        return;
    }

    /* 设置 bit18 选择无压 12-bit Bayer 或默认硬件 cRAW */
    uint32_t flags = uncomp ? (shm.flags | (1u << 18)) : (shm.flags & ~(1u << 18));
    uint32_t one = 1u, zero = 0u;
    (void)zvp_hal_phys_write(ZVP_CRAW_SHM_PA + offsetof(zvp_craw_shm_t, flags), &flags, 4u);
    (void)zvp_hal_phys_write(ZVP_CRAW_SHM_PA + offsetof(zvp_craw_shm_t, rec_state), &one, 4u);

    uint32_t ts0[2] = { 0u, 0u }, tsn[2] = { 0u, 0u };
    (void)syscall(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC */, ts0);
    for (;;) {
        (void)syscall(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC */, tsn);
        uint32_t dt = (uint32_t)((int32_t)(tsn[0] - ts0[0]) * 1000 + ((int32_t)tsn[1] - (int32_t)ts0[1]) / 1000000);
        if (dt >= dur_ms) break;
        usleep(20000);
    }

    /* 读取运行态遥测后再置 rec_state=0 触发 ~189Hz LIRO Hook 自动 disarm */
    zvp_craw_shm_t shm_end;
    memset(&shm_end, 0, sizeof(shm_end));
    (void)zvp_hal_phys_read(ZVP_CRAW_SHM_PA, &shm_end, sizeof(shm_end));
    uint32_t arm_cnt = 0u, done_cnt = 0u, last_cu = 0u, last_st = 0u;
    (void)zvp_hal_phys_read(ZVP_CRAW_DBG_PA + offsetof(zvp_craw_dbg_t, rec_w0_arm_cnt), &arm_cnt, 4u);
    (void)zvp_hal_phys_read(ZVP_CRAW_DBG_PA + offsetof(zvp_craw_dbg_t, rec_w0_done_cnt), &done_cnt, 4u);
    (void)zvp_hal_phys_read(ZVP_CRAW_DBG_PA + offsetof(zvp_craw_dbg_t, rec_w0_last_cu), &last_cu, 4u);
    (void)zvp_hal_phys_read(ZVP_CRAW_DBG_PA + offsetof(zvp_craw_dbg_t, rec_w0_last_stat), &last_st, 4u);

    (void)zvp_hal_phys_write(ZVP_CRAW_SHM_PA + offsetof(zvp_craw_shm_t, rec_state), &zero, 4u);
    usleep(80000); /* 等 LIRO Hook 完成自动停机与还原 */

    /* 若已有产出帧，保存槽 0 与槽 3 用于离线解包验证 */
    if (shm_end.write_seq > 0u && shm_end.target_w > 0u && shm_end.target_h > 0u) {
        uint32_t fb = (shm_end.target_enc_type == 2u)
                          ? (shm_end.target_w * shm_end.target_h)
                          : (shm_end.target_w * shm_end.target_h * 2u);
        int memfd = open("/dev/mem", O_RDONLY | O_SYNC);
        if (memfd >= 0 && fb > 0u && fb <= shm_end.frame_stride) {
            uint32_t map_sz = (shm_end.ring_total_bytes + 0xFFFu) & ~0xFFFu;
            const uint8_t *ring_va = (const uint8_t *)mmap(NULL, map_sz, PROT_READ, MAP_SHARED, memfd, (off_t)shm_end.ring_base_pa);
            if (ring_va != MAP_FAILED) {
                const char *paths[2] = { "/log/w0_liro_s0.bin", "/log/w0_liro_s3.bin" };
                uint32_t idxs[2] = { 0u, (shm_end.slot_count > 3u) ? 3u : 1u };
                for (int k = 0; k < 2; ++k) {
                    int out_fd = open(paths[k], O_WRONLY | O_CREAT | O_TRUNC, 0644);
                    if (out_fd >= 0) {
                        const uint8_t *p = ring_va + idxs[k] * shm_end.frame_stride;
                        uint32_t left = fb;
                        while (left > 0u) {
                            ssize_t wr = write(out_fd, p, left > 65536u ? 65536u : left);
                            if (wr <= 0) break;
                            p += wr;
                            left -= (uint32_t)wr;
                        }
                        close(out_fd);
                    }
                }
                munmap((void *)ring_va, map_sz);
            }
            close(memfd);
        }
    }

    uint32_t h478_after = 0u, w0c_after = 0u, rdc0c_after = 0u;
    (void)zvp_hal_phys_read(0xF3000478u, &h478_after, 4u);
    (void)zvp_hal_phys_read(0xF3002380u, &w0c_after, 4u);
    (void)zvp_hal_phys_read(0xF301000Cu, &rdc0c_after, 4u);

    ws_logf(ctx, "[w0liro] dur=%u uncomp=%u w=%u h=%u enc=%u slots=%u stride=0x%x arm=%u done=%u wseq=%u dseq=%u last_pa=0x%08x cu=0x%08x st=0x%08x after=(h478=%08x,w0c=%08x,rdc=%08x)",
            dur_ms, uncomp, shm_end.target_w, shm_end.target_h, shm_end.target_enc_type,
            shm_end.slot_count, shm_end.frame_stride, arm_cnt, done_cnt,
            shm_end.write_seq, shm_end.drop_seq, shm_end.last_ring_pa_written, last_cu, last_st,
            h478_after, w0c_after, rdc0c_after);
    (void)ws_send_fmt(cfd, "OK LIRO dur=%u %ux%u enc=%u slots=%u arm=%u done=%u wseq=%u dseq=%u last_pa=0x%08x cu=0x%08x st=0x%08x after_w0c=%08x after_rdc=%08x\n",
                      dur_ms, shm_end.target_w, shm_end.target_h, shm_end.target_enc_type,
                      shm_end.slot_count, arm_cnt, done_cnt,
                      shm_end.write_seq, shm_end.drop_seq, shm_end.last_ring_pa_written,
                      last_cu, last_st, w0c_after, rdc0c_after);
}
#endif

static void ws_serve_client(zvp_wifi_shell_ctx_t *ctx, int cfd)
{
    char line[640];
    while (!__atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE)) {
        int n = ws_recv_line(cfd, line, sizeof(line), ctx);
        if (n < 0) break;
#if defined(__arm__) && ZVP_FEAT_CRAW
        if (strncmp(line, "P5PROBE", 7) == 0 && (line[7] == '\0' || line[7] == ' ')) {
            __atomic_fetch_add(&ctx->cmds_served, 1u, __ATOMIC_RELAXED);
            ws_handle_p5probe(ctx, cfd, line);
            continue;
        }
        if (strncmp(line, "W0PROBE", 7) == 0 && (line[7] == '\0' || line[7] == ' ')) {
            __atomic_fetch_add(&ctx->cmds_served, 1u, __ATOMIC_RELAXED);
            ws_handle_w0probe(ctx, cfd, line);
            continue;
        }
        if (strncmp(line, "W0RING", 6) == 0 && (line[6] == '\0' || line[6] == ' ')) {
            __atomic_fetch_add(&ctx->cmds_served, 1u, __ATOMIC_RELAXED);
            ws_handle_w0ring(ctx, cfd, line);
            continue;
        }
        if (strncmp(line, "W0LIRO", 6) == 0 && (line[6] == '\0' || line[6] == ' ')) {
            __atomic_fetch_add(&ctx->cmds_served, 1u, __ATOMIC_RELAXED);
            ws_handle_w0liro(ctx, cfd, line);
            continue;
        }
#endif
        zvp_ws_cmd_t cmd;
        if (!zvp_wifi_shell_parse_cmd_line(line, &cmd)) {
            if (ws_send_fmt(cfd, "ERR invalid_cmd\n") != 0) break;
            continue;
        }
        __atomic_fetch_add(&ctx->cmds_served, 1u, __ATOMIC_RELAXED);
        if (cmd.kind == ZVP_WS_CMD_PING) {
            const char *ip = ctx->local_ip[0] ? ctx->local_ip : "0.0.0.0";
            const char *ifn = ctx->local_if[0] ? ctx->local_if : "none";
            if (ws_send_fmt(cfd, "OK PONG ip=%s if=%s port=%u cmds=%u\n",
                            ip, ifn, (unsigned)ctx->port,
                            (unsigned)ctx->cmds_served) != 0) {
                break;
            }
        } else if (cmd.kind == ZVP_WS_CMD_QUIT) {
            (void)ws_send_fmt(cfd, "OK bye\n");
            break;
        } else if (cmd.kind == ZVP_WS_CMD_EXEC) {
            ws_handle_exec(ctx, cfd, cmd.arg);
        } else if (cmd.kind == ZVP_WS_CMD_PUT) {
            ws_handle_put(ctx, cfd, &cmd);
        } else if (cmd.kind == ZVP_WS_CMD_GET) {
            ws_handle_get(ctx, cfd, cmd.arg);
        } else if (cmd.kind == ZVP_WS_CMD_REBOOT) {
            ws_logf(ctx, "[wifi_shell] remote REBOOT requested");
            (void)ws_send_fmt(cfd, "OK rebooting\n");
            pid_t pid = fork();
            if (pid == 0) {
                usleep(200000);
                execl("/bin/sh", "sh", "-c", "sync; sync; reboot", (char *)NULL);
                _exit(0);
            }
            break;
        }
    }
}

static void *ws_server_thread_fn(void *arg)
{
    zvp_wifi_shell_ctx_t *ctx = (zvp_wifi_shell_ctx_t *)arg;
#if defined(SYS_gettid)
    __atomic_store_n(&s_ws_server_os_tid, (long)syscall(SYS_gettid), __ATOMIC_RELEASE);
#endif
    ctx->state = ZVP_WS_STATE_STARTING;

    int werr = ws_wifi_bringup(ctx);
    ctx->wifi_err = werr;

    if (__atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE)) {
        ws_wifi_power_down(ctx);
        ctx->state = ZVP_WS_STATE_OFF;
        __atomic_store_n(&s_ws_server_os_tid, 0, __ATOMIC_RELEASE);
        return NULL;
    }

    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) {
        ctx->last_err = errno;
        ctx->state = ZVP_WS_STATE_ERROR;
        ws_logf(ctx, "[wifi_shell] socket failed errno=%d", ctx->last_err);
        ws_wifi_power_down(ctx);
        __atomic_store_n(&s_ws_server_os_tid, 0, __ATOMIC_RELEASE);
        return NULL;
    }
    ws_set_cloexec(sfd);
    int opt = 1;
    (void)syscall(SYS_setsockopt, sfd, SOL_SOCKET, SO_REUSEADDR, &opt, (socklen_t)sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(ctx->port);

    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(sfd, 4) != 0) {
        ctx->last_err = errno;
        ctx->state = ZVP_WS_STATE_ERROR;
        ws_logf(ctx, "[wifi_shell] bind/listen port=%u failed errno=%d",
                (unsigned)ctx->port, ctx->last_err);
        close(sfd);
        ws_wifi_power_down(ctx);
        __atomic_store_n(&s_ws_server_os_tid, 0, __ATOMIC_RELEASE);
        return NULL;
    }

    ctx->listen_fd = sfd;
    ctx->state = ZVP_WS_STATE_LISTENING;
    ws_logf(ctx, "[wifi_shell] listening on 0.0.0.0:%u (ip=%s if=%s)",
            (unsigned)ctx->port,
            ctx->local_ip[0] ? ctx->local_ip : "0.0.0.0",
            ctx->local_if[0] ? ctx->local_if : "none");

    uint32_t idle_ticks = 0u;
    while (!__atomic_load_n(&ctx->stop_req, __ATOMIC_ACQUIRE)) {
        struct pollfd pfd = { .fd = sfd, .events = POLLIN, .revents = 0 };
        int pr = poll(&pfd, 1, 150);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) {
            idle_ticks++;
            if ((idle_ticks % 20u) == 0u &&
                (!ctx->local_ip[0] || strcmp(ctx->local_ip, "0.0.0.0") == 0)) {
                (void)ws_detect_local_ipv4(ctx->local_ip, sizeof(ctx->local_ip),
                                           ctx->local_if, sizeof(ctx->local_if));
            }
            continue;
        }
        int cfd = accept(sfd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            ws_sleep_interruptible(ctx, 50u);
            continue;
        }
        ws_set_cloexec(cfd);
        ws_serve_client(ctx, cfd);
        close(cfd);
    }

    close(sfd);
    ctx->listen_fd = -1;

    ws_wifi_power_down(ctx);

    ctx->state = ZVP_WS_STATE_OFF;
    ws_logf(ctx, "[wifi_shell] server stopped");
    __atomic_store_n(&s_ws_server_os_tid, 0, __ATOMIC_RELEASE);
    return NULL;
}

static void *ws_resolve_pthread_sym(const char *name)
{
    void *fn = dlsym(RTLD_DEFAULT, name);
    if (!fn) {
        void *h = dlopen("libpthread.so.0", RTLD_LAZY);
        if (h) fn = dlsym(h, name);
    }
    return fn;
}

typedef int (*ws_fn_pthread_create_t)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
typedef int (*ws_fn_pthread_join_t)(pthread_t, void **);

#endif /* !ZVP_HOST_TEST */

void zvp_wifi_shell_init(zvp_wifi_shell_ctx_t *ctx, uint16_t port, zvp_ws_log_fn_t log_fn)
{
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->initialized = true;
    ctx->port = (port > 0u) ? port : ZVP_WIFI_SHELL_DEFAULT_PORT;
    ctx->listen_fd = -1;
    ctx->state = ZVP_WS_STATE_OFF;
    ctx->net_mode = ZVP_WS_NET_NONE;
    ctx->log_fn = log_fn;
    (void)zvp_wifi_shell_parse_wifi_conf(NULL, &ctx->conf);
}

void zvp_wifi_shell_set_sd_reader(zvp_wifi_shell_ctx_t *ctx, zvp_ws_sd_reader_fn_t reader)
{
    if (!ctx) return;
    ctx->sd_reader = reader;
}

static void ws_stop_locked(zvp_wifi_shell_ctx_t *ctx)
{
    __atomic_store_n(&ctx->stop_req, true, __ATOMIC_RELEASE);
    ctx->enabled = false;
#if !defined(ZVP_HOST_TEST)
    if (ctx->thread_running) {
        long cur_tid = 0;
#if defined(SYS_gettid)
        cur_tid = (long)syscall(SYS_gettid);
#endif
        long srv_tid = __atomic_load_n(&s_ws_server_os_tid, __ATOMIC_ACQUIRE);
        if (srv_tid == 0 || srv_tid != cur_tid) {
            ws_fn_pthread_join_t fn_join =
                (ws_fn_pthread_join_t)ws_resolve_pthread_sym("pthread_join");
            pthread_t tid = (pthread_t)(uintptr_t)ctx->thread_tid;
            if (fn_join) {
                (void)fn_join(tid, NULL);
            }
            ctx->thread_running = false;
            ctx->thread_tid = 0u;
        }
    }
    if (ctx->wlan_started_by_us) {
        ws_wifi_power_down(ctx);
    }
#endif
    ctx->state = ZVP_WS_STATE_OFF;
    ctx->net_mode = ZVP_WS_NET_NONE;
}

int zvp_wifi_shell_set_enabled(zvp_wifi_shell_ctx_t *ctx, bool enable)
{
    if (!ctx || !ctx->initialized) return -EINVAL;
#if !defined(ZVP_HOST_TEST)
    pthread_mutex_lock(&s_ws_ctl_lock);
#endif
    __atomic_store_n(&ctx->quiesced_for_sleep, false, __ATOMIC_RELEASE);
    ctx->resume_after_ms = 0u;
    if (enable == ctx->enabled) {
#if !defined(ZVP_HOST_TEST)
        pthread_mutex_unlock(&s_ws_ctl_lock);
#endif
        return 0;
    }

    if (enable) {
        __atomic_store_n(&ctx->stop_req, false, __ATOMIC_RELEASE);
        ctx->last_err = 0;
        ctx->wifi_err = 0;
        ctx->local_ip[0] = '\0';
        ctx->local_if[0] = '\0';
        ctx->active_ssid[0] = '\0';
        ctx->active_psk[0] = '\0';
        ctx->net_mode = ZVP_WS_NET_NONE;
        ctx->enabled = true;
        ctx->state = ZVP_WS_STATE_STARTING;
#if !defined(ZVP_HOST_TEST)
        ws_fn_pthread_create_t fn_create =
            (ws_fn_pthread_create_t)ws_resolve_pthread_sym("pthread_create");
        if (!fn_create) {
            ctx->enabled = false;
            ctx->state = ZVP_WS_STATE_ERROR;
            ctx->last_err = ENOSYS;
            pthread_mutex_unlock(&s_ws_ctl_lock);
            return -ENOSYS;
        }
        pthread_t tid;
        int rc = fn_create(&tid, NULL, ws_server_thread_fn, ctx);
        if (rc != 0) {
            ctx->enabled = false;
            ctx->state = ZVP_WS_STATE_ERROR;
            ctx->last_err = rc;
            pthread_mutex_unlock(&s_ws_ctl_lock);
            return -rc;
        }
        ctx->thread_tid = (uint64_t)(uintptr_t)tid;
        ctx->thread_running = true;
        pthread_mutex_unlock(&s_ws_ctl_lock);
#else
        ctx->state = ZVP_WS_STATE_LISTENING;
        ws_copy_safe_trunc(ctx->local_ip, sizeof(ctx->local_ip), ZVP_WIFI_SHELL_AP_IP);
        ws_copy_safe_trunc(ctx->local_if, sizeof(ctx->local_if), "p2p0");
        ctx->net_mode = ZVP_WS_NET_AP;
        ws_copy_safe_trunc(ctx->active_ssid, sizeof(ctx->active_ssid), ctx->conf.ap_ssid);
        ws_copy_safe_trunc(ctx->active_psk, sizeof(ctx->active_psk), ctx->conf.ap_psk);
#endif
        return 0;
    }

    ws_stop_locked(ctx);
#if !defined(ZVP_HOST_TEST)
    pthread_mutex_unlock(&s_ws_ctl_lock);
#endif
    return 0;
}

bool zvp_wifi_shell_is_wifi_active(const zvp_wifi_shell_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized) return false;
    return ctx->enabled || ctx->thread_running || ctx->wlan_started_by_us;
}

void zvp_wifi_shell_quiesce(zvp_wifi_shell_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized) return;
#if !defined(ZVP_HOST_TEST)
    pthread_mutex_lock(&s_ws_ctl_lock);
#endif
    bool was_active = ctx->enabled || ctx->thread_running || ctx->wlan_started_by_us;
    if (was_active) {
        if (ctx->enabled || ctx->thread_running) {
            __atomic_store_n(&ctx->quiesced_for_sleep, true, __ATOMIC_RELEASE);
        }
        ctx->resume_after_ms = 0u;
        ws_stop_locked(ctx);
    }
#if !defined(ZVP_HOST_TEST)
    pthread_mutex_unlock(&s_ws_ctl_lock);
#endif
}

void zvp_wifi_shell_poll(zvp_wifi_shell_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx) return;
    ctx->last_poll_ms = now_ms;
}

void zvp_wifi_shell_shutdown(zvp_wifi_shell_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized) return;
    (void)zvp_wifi_shell_set_enabled(ctx, false);
}
