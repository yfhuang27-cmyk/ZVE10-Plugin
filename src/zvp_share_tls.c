/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * 无线快传的机会式 TLS，全部建立在固件自带的 OpenSSL 3.0 之上。
 *
 * 为什么要有这个文件：iOS 只在安全上下文（HTTPS）里提供 navigator.share，
 * 明文 HTTP 下 iPhone 根本拿不到系统共享面板，#179 想要的「选中多张一键
 * 存入相册」就无从实现，只能退化成逐张长按。相机 /usr/lib 下本来就躺着
 * libssl.so.3 / libcrypto.so.3（OpenSSL 3.0.2），把它用起来即可，既不必
 * 引入 mbedTLS，也不增加 .so 体积，更不触碰 GLIBC 2.11.2 的 ABI 底线。
 *
 * 编译期没有 OpenSSL 头文件（交叉工具链里没有 ARM 版 openssl-dev），
 * 所以这里不包含任何 openssl 头文件：句柄一律 void 指针，常量按 OpenSSL 的
 * 公开取值写死并注明出处，函数全部 dlsym 取得。
 *
 * 失败路径一律退回明文 HTTP。取不到库、生成不了证书、握手不成，
 * 快传都照常工作，只是没有 HTTPS —— 相机不会因为这个特性失联。
 */

#include "zvp_share_tls.h"
#include "zvp_runtime.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* 相机的 glibc 停在 2.11.2，而新工具链默认把 dlopen/dlsym 绑到 GLIBC_2.34
 * （2.34 起这两个符号从 libdl 并入 libc），会被 verify_elf_abi.py 挡下。
 * 和仓库里其它用到动态符号的文件一样，钉回 GLIBC_2.4。 */
#if defined(__arm__)
__asm__(".symver dlopen, dlopen@GLIBC_2.4");
__asm__(".symver dlsym, dlsym@GLIBC_2.4");
#endif

/* ------------------------------------------------------------ OpenSSL 常量
 * 取自 OpenSSL 公开头文件，这些值属于 ABI 的一部分，不会变。 */
#define ZVP_EVP_PKEY_EC              408   /* obj_mac.h  NID_X9_62_id_ecPublicKey */
#define ZVP_NID_P256                 415   /* obj_mac.h  NID_X9_62_prime256v1     */
#define ZVP_NID_COMMON_NAME           13   /* obj_mac.h  NID_commonName           */
#define ZVP_NID_SUBJECT_ALT_NAME      85   /* obj_mac.h  NID_subject_alt_name     */
#define ZVP_MBSTRING_ASC          0x1001   /* asn1.h     MBSTRING_ASC             */
#define ZVP_SSL_ERROR_NONE             0
#define ZVP_SSL_ERROR_WANT_READ        2
#define ZVP_SSL_ERROR_WANT_WRITE       3
#define ZVP_SSL_ERROR_ZERO_RETURN      6
#define ZVP_SSL_CTRL_SET_MIN_PROTO   123   /* ssl.h  SSL_CTRL_SET_MIN_PROTO_VERSION */
#define ZVP_TLS1_2_VERSION        0x0303

#ifndef ZVP_TLS_STORE
#define ZVP_TLS_STORE  "/setting/zvp/zvp_tls.der"
#endif
#define ZVP_TLS_MAGIC  "ZVPTLS2"
/* 相机 RTC 常常未校时（可能停在 1970），按当前时间签发会让证书立即过期；
 * 使用固定绝对有效期，无论相机时钟是否同步都能被浏览器接受。 */
#define ZVP_TLS_NOT_BEFORE "20200101000000Z"
#define ZVP_TLS_NOT_AFTER  "20991231235959Z"
#define ZVP_HANDSHAKE_TIMEOUT_MS 8000

/* ------------------------------------------------------------ 符号表 */

struct tls_syms {
    /* libssl */
    int   (*OPENSSL_init_ssl)(uint64_t opts, const void *settings);
    void *(*TLS_server_method)(void);
    void *(*SSL_CTX_new)(const void *meth);
    void  (*SSL_CTX_free)(void *ctx);
    long  (*SSL_CTX_ctrl)(void *ctx, int cmd, long larg, void *parg);
    int   (*SSL_CTX_use_certificate)(void *ctx, void *x);
    int   (*SSL_CTX_use_PrivateKey)(void *ctx, void *pkey);
    void *(*SSL_new)(void *ctx);
    void  (*SSL_free)(void *ssl);
    int   (*SSL_set_fd)(void *ssl, int fd);
    int   (*SSL_accept)(void *ssl);
    int   (*SSL_read)(void *ssl, void *buf, int num);
    int   (*SSL_write)(void *ssl, const void *buf, int num);
    int   (*SSL_shutdown)(void *ssl);
    int   (*SSL_get_error)(const void *ssl, int ret);
    int   (*SSL_get_fd)(const void *ssl);
    /* libcrypto —— 密钥 */
    void *(*EVP_PKEY_CTX_new_id)(int id, void *e);
    void  (*EVP_PKEY_CTX_free)(void *ctx);
    int   (*EVP_PKEY_keygen_init)(void *ctx);
    int   (*EVP_PKEY_CTX_set_ec_paramgen_curve_nid)(void *ctx, int nid);
    int   (*EVP_PKEY_keygen)(void *ctx, void **ppkey);
    void  (*EVP_PKEY_free)(void *pkey);
    const void *(*EVP_sha256)(void);
    /* libcrypto —— 证书 */
    void *(*X509_new)(void);
    void  (*X509_free)(void *x);
    int   (*X509_set_version)(void *x, long v);
    void *(*X509_get_serialNumber)(void *x);
    int   (*ASN1_INTEGER_set)(void *a, long v);
    void *(*X509_getm_notBefore)(const void *x);
    void *(*X509_getm_notAfter)(const void *x);
    int   (*ASN1_TIME_set_string)(void *s, const char *str);
    int   (*X509_set_pubkey)(void *x, void *pkey);
    void *(*X509_get_subject_name)(const void *x);
    int   (*X509_NAME_add_entry_by_txt)(void *name, const char *field, int type,
                                        const unsigned char *bytes, int len, int loc, int set);
    int   (*X509_set_issuer_name)(void *x, void *name);
    void *(*X509V3_EXT_conf_nid)(void *conf, void *ctx, int ext_nid, const char *value);
    int   (*X509_add_ext)(void *x, void *ex, int loc);
    void  (*X509_EXTENSION_free)(void *ex);
    int   (*X509_sign)(void *x, void *pkey, const void *md);
    /* libcrypto —— 编解码，用于把证书落盘 */
    int   (*i2d_X509)(void *x, unsigned char **out);
    void *(*d2i_X509)(void **x, const unsigned char **in, long len);
    int   (*i2d_PrivateKey)(void *pkey, unsigned char **out);
    void *(*d2i_AutoPrivateKey)(void **a, const unsigned char **in, long len);
};

static struct tls_syms S;
static void *s_h_ssl;
static void *s_h_crypto;
static void *s_ctx;
static int   s_ready;
static int   s_abort_handshake;
static int   s_syms_ok;   /* 整张表都取到了才置 1，见 load_syms 的早返回 */
static char  s_cert_ip[64];

/* dlsym 返回的是对象指针，赋给函数指针需要绕开 ISO C 的告警。 */
static void *sym(void *h, const char *n)
{
    void *p = dlsym(h, n);
    if (p == NULL) zvp_logf("[tls] 符号缺失: %s", n);
    return p;
}

#define GET(h, f) do {                                   \
        void *p_ = sym((h), #f);                         \
        if (p_ == NULL) return false;                    \
        memcpy(&S.f, &p_, sizeof(p_));                   \
    } while (0)

static bool load_syms(void)
{
    /* 只认「整张表都取到」这一个状态。曾经这里判的是两个 dlopen 句柄非空，
     * 可句柄拿到了而中途某个符号缺失时 load_syms 已经返回 false，下一次调用
     * 却会凭句柄判定成功，拿着半张表直接调用空指针 —— 那是会打死 im.elf 的。 */
    if (s_syms_ok) return true;

    /* 先按 soname 找，交给动态装载器；失败再退到绝对路径。 */
    /* 名字做成可覆盖，宿主上的单元测试才能指向本机的 OpenSSL 跑真逻辑。 */
#ifndef ZVP_TLS_CRYPTO_NAMES
#define ZVP_TLS_CRYPTO_NAMES "libcrypto.so.3", "/usr/lib/libcrypto.so.3", "libcrypto.so"
#endif
#ifndef ZVP_TLS_SSL_NAMES
#define ZVP_TLS_SSL_NAMES "libssl.so.3", "/usr/lib/libssl.so.3", "libssl.so"
#endif
    static const char *const crypto_names[] = { ZVP_TLS_CRYPTO_NAMES, NULL };
    static const char *const ssl_names[] = { ZVP_TLS_SSL_NAMES, NULL };
    int i;

    /* RTLD_LOCAL 而不是 GLOBAL：没有任何理由把 OpenSSL 的符号推进 im.elf 的
     * 全局命名空间去遮挡固件自己的函数。libssl 对 libcrypto 的依赖写在
     * DT_NEEDED 里，装载器会自己解决，用不着 GLOBAL。 */
    for (i = 0; crypto_names[i] != NULL && s_h_crypto == NULL; i++)
        s_h_crypto = dlopen(crypto_names[i], RTLD_NOW | RTLD_LOCAL);
    for (i = 0; ssl_names[i] != NULL && s_h_ssl == NULL; i++)
        s_h_ssl = dlopen(ssl_names[i], RTLD_NOW | RTLD_LOCAL);

    if (s_h_crypto == NULL || s_h_ssl == NULL) {
        zvp_logf("[tls] dlopen 失败 crypto=%p ssl=%p —— 退回明文 HTTP",
                 s_h_crypto, s_h_ssl);
        return false;
    }

    GET(s_h_ssl, OPENSSL_init_ssl);
    GET(s_h_ssl, TLS_server_method);
    GET(s_h_ssl, SSL_CTX_new);
    GET(s_h_ssl, SSL_CTX_free);
    GET(s_h_ssl, SSL_CTX_ctrl);
    GET(s_h_ssl, SSL_CTX_use_certificate);
    GET(s_h_ssl, SSL_CTX_use_PrivateKey);
    GET(s_h_ssl, SSL_new);
    GET(s_h_ssl, SSL_free);
    GET(s_h_ssl, SSL_set_fd);
    GET(s_h_ssl, SSL_accept);
    GET(s_h_ssl, SSL_read);
    GET(s_h_ssl, SSL_write);
    GET(s_h_ssl, SSL_shutdown);
    GET(s_h_ssl, SSL_get_error);
    GET(s_h_ssl, SSL_get_fd);

    GET(s_h_crypto, EVP_PKEY_CTX_new_id);
    GET(s_h_crypto, EVP_PKEY_CTX_free);
    GET(s_h_crypto, EVP_PKEY_keygen_init);
    GET(s_h_crypto, EVP_PKEY_CTX_set_ec_paramgen_curve_nid);
    GET(s_h_crypto, EVP_PKEY_keygen);
    GET(s_h_crypto, EVP_PKEY_free);
    GET(s_h_crypto, EVP_sha256);
    GET(s_h_crypto, X509_new);
    GET(s_h_crypto, X509_free);
    GET(s_h_crypto, X509_set_version);
    GET(s_h_crypto, X509_get_serialNumber);
    GET(s_h_crypto, ASN1_INTEGER_set);
    GET(s_h_crypto, X509_getm_notBefore);
    GET(s_h_crypto, X509_getm_notAfter);
    GET(s_h_crypto, ASN1_TIME_set_string);
    GET(s_h_crypto, X509_set_pubkey);
    GET(s_h_crypto, X509_get_subject_name);
    GET(s_h_crypto, X509_NAME_add_entry_by_txt);
    GET(s_h_crypto, X509_set_issuer_name);
    GET(s_h_crypto, X509V3_EXT_conf_nid);
    GET(s_h_crypto, X509_add_ext);
    GET(s_h_crypto, X509_EXTENSION_free);
    GET(s_h_crypto, X509_sign);
    GET(s_h_crypto, i2d_X509);
    GET(s_h_crypto, d2i_X509);
    GET(s_h_crypto, i2d_PrivateKey);
    GET(s_h_crypto, d2i_AutoPrivateKey);

    s_syms_ok = 1;

    return true;
}

/* ------------------------------------------------------------ 密钥与证书 */

/* P-256 而不是 RSA：相机这颗 ARM 没有硬件加速，RSA-2048 生成要几秒，
 * 握手也慢得多；P-256 生成是毫秒级，Safari 与 Chrome 都支持多年了。 */
static void *gen_key(void)
{
    void *kctx = S.EVP_PKEY_CTX_new_id(ZVP_EVP_PKEY_EC, NULL);
    void *pkey = NULL;
    if (kctx == NULL) return NULL;
    if (S.EVP_PKEY_keygen_init(kctx) <= 0 ||
        S.EVP_PKEY_CTX_set_ec_paramgen_curve_nid(kctx, ZVP_NID_P256) <= 0 ||
        S.EVP_PKEY_keygen(kctx, &pkey) <= 0) {
        S.EVP_PKEY_CTX_free(kctx);
        return NULL;
    }
    S.EVP_PKEY_CTX_free(kctx);
    return pkey;
}

/* SAN 必须带上访问时用的那个 IP：Safari 早就不看 CN 了，没有匹配的
 * subjectAltName 会直接判定证书无效，连「仍要访问」的入口都不给。 */
static void *gen_cert(void *pkey, const char *ip)
{
    void *x = S.X509_new();
    void *name;
    void *ext;
    char san[80];

    if (x == NULL) return NULL;

    S.X509_set_version(x, 2L);                       /* v3 */
    /* 序列号只要求非零、且同一签发者下不重复。这里由 IP 派生（FNV-1a），
     * 刻意不调用 time()：32 位 ARM 上新工具链会把 time() 重定向到
     * __time64@GLIBC_2.34，而相机的 glibc 停在 2.11.2，装不进去。
     * 换了 IP 本来就会重新签发，派生值足以区分。 */
    {
        unsigned long sn = 2166136261UL;
        const char *q;
        for (q = ip; *q != '\0'; q++) {
            sn ^= (unsigned long)(unsigned char)*q;
            sn *= 16777619UL;
        }
        sn &= 0x7FFFFFFFUL;
        if (sn == 0UL) sn = 1UL;
        S.ASN1_INTEGER_set(S.X509_get_serialNumber(x), (long)sn);
    }
    if (S.ASN1_TIME_set_string(S.X509_getm_notBefore(x), ZVP_TLS_NOT_BEFORE) != 1 ||
        S.ASN1_TIME_set_string(S.X509_getm_notAfter(x), ZVP_TLS_NOT_AFTER) != 1) {
        S.X509_free(x);
        return NULL;
    }
    S.X509_set_pubkey(x, pkey);

    name = S.X509_get_subject_name(x);
    S.X509_NAME_add_entry_by_txt(name, "CN", ZVP_MBSTRING_ASC,
                                 (const unsigned char *)ip, -1, -1, 0);
    S.X509_set_issuer_name(x, name);                 /* 自签：issuer 即 subject */

    snprintf(san, sizeof(san), "IP:%s", ip);
    ext = S.X509V3_EXT_conf_nid(NULL, NULL, ZVP_NID_SUBJECT_ALT_NAME, san);
    if (ext == NULL) { S.X509_free(x); return NULL; }
    S.X509_add_ext(x, ext, -1);
    S.X509_EXTENSION_free(ext);

    if (S.X509_sign(x, pkey, S.EVP_sha256()) <= 0) { S.X509_free(x); return NULL; }
    return x;
}

/* 落盘格式：magic | ip | key DER | cert DER，各段前置 4 字节长度。
 * 用 memcpy 读写长度，ARM 上不能假定缓冲区对齐。 */
static void put_u32(unsigned char *p, uint32_t v) { memcpy(p, &v, 4); }
static uint32_t get_u32(const unsigned char *p) { uint32_t v; memcpy(&v, p, 4); return v; }

static void save_pair(const char *ip, void *pkey, void *x)
{
    unsigned char *kd = NULL, *cd = NULL;
    int kn, cn;
    size_t iplen = strlen(ip);
    int fd;

    kn = S.i2d_PrivateKey(pkey, &kd);
    cn = S.i2d_X509(x, &cd);
    if (kn <= 0 || cn <= 0 || kd == NULL || cd == NULL) { free(kd); free(cd); return; }

    fd = open(ZVP_TLS_STORE, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        unsigned char hdr[4];
        bool ok = (write(fd, ZVP_TLS_MAGIC, 7) == 7);
        put_u32(hdr, (uint32_t)iplen);
        ok = ok && (write(fd, hdr, 4) == 4) && (write(fd, ip, iplen) == (ssize_t)iplen);
        put_u32(hdr, (uint32_t)kn);
        ok = ok && (write(fd, hdr, 4) == 4) && (write(fd, kd, (size_t)kn) == kn);
        put_u32(hdr, (uint32_t)cn);
        ok = ok && (write(fd, hdr, 4) == 4) && (write(fd, cd, (size_t)cn) == cn);
        close(fd);
        if (!ok) unlink(ZVP_TLS_STORE);
    }
    free(kd);
    free(cd);
}

/* 读回上次签发的证书。IP 对不上就当没有：换了网络就得换证书，
 * 否则 Safari 会因为 SAN 不匹配拒绝，连手动放行都不给。 */
static bool load_pair(const char *ip, void **out_key, void **out_x)
{
    unsigned char *buf = NULL;
    long sz;
    size_t off = 0;
    uint32_t n;
    const unsigned char *p;
    void *pkey = NULL, *x = NULL;
    FILE *f = fopen(ZVP_TLS_STORE, "rb");

    if (f == NULL) return false;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    sz = ftell(f);
    if (sz <= 19 || sz > 65536L) { fclose(f); return false; }
    rewind(f);
    buf = (unsigned char *)malloc((size_t)sz);
    if (buf == NULL) { fclose(f); return false; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(buf); return false; }
    fclose(f);

    if (memcmp(buf, ZVP_TLS_MAGIC, 7) != 0) { free(buf); return false; }
    off = 7;

    /* ip */
    if (off + 4 > (size_t)sz) { free(buf); return false; }
    n = get_u32(buf + off); off += 4;
    if (n >= sizeof(s_cert_ip) || off + n > (size_t)sz) { free(buf); return false; }
    if (strlen(ip) != n || memcmp(buf + off, ip, n) != 0) {
        zvp_logf("[tls] 已存证书属于别的地址，重新签发");
        free(buf);
        return false;
    }
    off += n;

    /* key */
    if (off + 4 > (size_t)sz) { free(buf); return false; }
    n = get_u32(buf + off); off += 4;
    if (off + n > (size_t)sz) { free(buf); return false; }
    p = buf + off;
    pkey = S.d2i_AutoPrivateKey(NULL, &p, (long)n);
    off += n;

    /* cert */
    if (pkey == NULL || off + 4 > (size_t)sz) { free(buf); S.EVP_PKEY_free(pkey); return false; }
    n = get_u32(buf + off); off += 4;
    if (off + n > (size_t)sz) { free(buf); S.EVP_PKEY_free(pkey); return false; }
    p = buf + off;
    x = S.d2i_X509(NULL, &p, (long)n);

    free(buf);
    if (x == NULL) { S.EVP_PKEY_free(pkey); return false; }

    *out_key = pkey;
    *out_x = x;
    return true;
}

/* ------------------------------------------------------------ 对外接口 */

bool zvp_tls_ready(void) { return s_ready != 0; }

bool zvp_tls_start(const char *ip)
{
    void *pkey = NULL;
    void *x = NULL;
    bool fresh = false;

    if (ip == NULL || ip[0] == '\0') return false;
    if (s_ready && strcmp(s_cert_ip, ip) == 0) return true;   /* 地址没变，沿用 */

    zvp_tls_stop();
    __atomic_store_n(&s_abort_handshake, 0, __ATOMIC_RELEASE);
    if (!load_syms()) return false;

    S.OPENSSL_init_ssl(0, NULL);

    if (!load_pair(ip, &pkey, &x)) {
        pkey = gen_key();
        if (pkey == NULL) { zvp_logf("[tls] 生成密钥失败"); return false; }
        x = gen_cert(pkey, ip);
        if (x == NULL) { S.EVP_PKEY_free(pkey); zvp_logf("[tls] 签发证书失败"); return false; }
        fresh = true;
    }

    s_ctx = S.SSL_CTX_new(S.TLS_server_method());
    if (s_ctx == NULL) {
        S.X509_free(x); S.EVP_PKEY_free(pkey);
        zvp_logf("[tls] SSL_CTX_new 失败");
        return false;
    }
    /* 不接受 TLS 1.1 及更早：iOS/Android 现役浏览器都支持 1.2，没必要留旧协议。 */
    S.SSL_CTX_ctrl(s_ctx, ZVP_SSL_CTRL_SET_MIN_PROTO, ZVP_TLS1_2_VERSION, NULL);

    if (S.SSL_CTX_use_certificate(s_ctx, x) != 1 ||
        S.SSL_CTX_use_PrivateKey(s_ctx, pkey) != 1) {
        S.SSL_CTX_free(s_ctx); s_ctx = NULL;
        S.X509_free(x); S.EVP_PKEY_free(pkey);
        zvp_logf("[tls] 证书装入 SSL_CTX 失败");
        return false;
    }

    /* SSL_CTX 自己持有引用，这里可以放手；落盘要在释放之前。 */
    if (fresh) save_pair(ip, pkey, x);
    S.X509_free(x);
    S.EVP_PKEY_free(pkey);

    snprintf(s_cert_ip, sizeof(s_cert_ip), "%s", ip);
    s_ready = 1;
    zvp_logf("[tls] 就绪 ip=%s 证书=%s", ip, fresh ? "新签发" : "沿用已存");
    return true;
}

void zvp_tls_stop(void)
{
    __atomic_store_n(&s_abort_handshake, 1, __ATOMIC_RELEASE);
    if (s_ctx != NULL && S.SSL_CTX_free != NULL) S.SSL_CTX_free(s_ctx);
    s_ctx = NULL;
    s_ready = 0;
    s_cert_ip[0] = '\0';
}

void zvp_tls_abort(void)
{
    __atomic_store_n(&s_abort_handshake, 1, __ATOMIC_RELEASE);
}

void *zvp_tls_accept(int fd)
{
    void *ssl;
    int waited = 0;

    if (!s_ready || s_ctx == NULL) return NULL;
    ssl = S.SSL_new(s_ctx);
    if (ssl == NULL) return NULL;
    if (S.SSL_set_fd(ssl, fd) != 1) { S.SSL_free(ssl); return NULL; }

    /* fd 是非阻塞的，握手要自己转圈等。 */
    for (;;) {
        int r;
        int e;
        int pr;
        struct pollfd pfd;

        if (__atomic_load_n(&s_abort_handshake, __ATOMIC_ACQUIRE)) {
            S.SSL_free(ssl);
            return NULL;
        }
        r = S.SSL_accept(ssl);
        if (r == 1) return ssl;
        e = S.SSL_get_error(ssl, r);
        if (e != ZVP_SSL_ERROR_WANT_READ && e != ZVP_SSL_ERROR_WANT_WRITE) {
            zvp_logf("[tls] 握手失败 err=%d", e);
            S.SSL_free(ssl);
            return NULL;
        }
        pfd.fd = fd;
        pfd.events = (e == ZVP_SSL_ERROR_WANT_READ) ? POLLIN : POLLOUT;
        pfd.revents = 0;
        pr = poll(&pfd, 1, 250);
        if (pr == 0) {
            waited += 250;
            if (waited >= ZVP_HANDSHAKE_TIMEOUT_MS) {
                zvp_logf("[tls] 握手超时");
                S.SSL_free(ssl);
                return NULL;
            }
        } else if (pr < 0 && errno != EINTR) {
            zvp_logf("[tls] 握手 poll 失败 errno=%d", errno);
            S.SSL_free(ssl);
            return NULL;
        }
    }
}

/* 把 SSL 的错误码翻译成 recv/send 的语义，调用方的 poll 循环就不用改。 */
static int map_err(void *ssl, int r)
{
    int e = S.SSL_get_error(ssl, r);
    if (e == ZVP_SSL_ERROR_WANT_READ || e == ZVP_SSL_ERROR_WANT_WRITE) {
        /* TLS 想要的方向未必是调用方正在等的方向：握手之后的会话票据、
         * 密钥更新都会让一次 SSL_write 反过来要求可读。若直接返回 EAGAIN，
         * 上层只会去 poll(POLLOUT)，而 POLLOUT 恒为就绪，于是空转吃满 CPU。
         * 这里按 SSL 自己要的方向先等一小会儿，把这个死循环掐掉。 */
        struct pollfd pfd;
        pfd.fd = S.SSL_get_fd(ssl);
        pfd.events = (e == ZVP_SSL_ERROR_WANT_READ) ? POLLIN : POLLOUT;
        pfd.revents = 0;
        if (pfd.fd >= 0) (void)poll(&pfd, 1, 50);
        errno = EAGAIN;
        return -1;
    }
    if (e == ZVP_SSL_ERROR_ZERO_RETURN) return 0;   /* 对端正常关闭 */
    errno = EIO;
    return -1;
}

int zvp_tls_read(void *ssl, void *buf, size_t len)
{
    int r;
    if (ssl == NULL) { errno = EINVAL; return -1; }
    if (len > (size_t)INT32_MAX) len = (size_t)INT32_MAX;
    r = S.SSL_read(ssl, buf, (int)len);
    if (r > 0) return r;
    return map_err(ssl, r);
}

int zvp_tls_write(void *ssl, const void *buf, size_t len)
{
    int r;
    if (ssl == NULL) { errno = EINVAL; return -1; }
    if (len > (size_t)INT32_MAX) len = (size_t)INT32_MAX;
    r = S.SSL_write(ssl, buf, (int)len);
    if (r > 0) return r;
    return map_err(ssl, r);
}

void zvp_tls_free(void *ssl)
{
    if (ssl == NULL) return;
    S.SSL_shutdown(ssl);
    S.SSL_free(ssl);
}
