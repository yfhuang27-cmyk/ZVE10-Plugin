/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ZVP_SHARE_TLS_H
#define ZVP_SHARE_TLS_H

#include <stdbool.h>
#include <stddef.h>

/*
 * 无线快传的机会式 TLS。
 *
 * iOS 只在安全上下文里提供 navigator.share，而安全上下文要求 HTTPS，
 * 所以明文 HTTP 下「选中多张一键存入相册」在 iPhone 上根本无法实现
 * （参见 #179）。这里用固件自带的 OpenSSL 3.0 把快传端口升级为 TLS：
 * 相机 /usr/lib 下已有 libssl.so.3 与 libcrypto.so.3，全部符号运行时
 * dlopen/dlsym 取得，因此插件体积不变，也不引入任何交叉编译依赖。
 *
 * 一切失败都退回明文 HTTP：取不到库、生成不了证书、握手不成，
 * 快传都照常可用，只是没有 HTTPS。相机绝不会因为这个特性失联。
 */

/* 为 ip 准备证书与 SSL_CTX。ip 变了会重新签发（证书的 SAN 必须与浏览器
 * 访问的地址一致，否则 Safari 直接拒绝）。返回 false 表示调用方继续走明文。 */
bool zvp_tls_start(const char *ip);

void zvp_tls_stop(void);

/* 请求中断进行中的握手（停服/休眠前在 join 工作线程之前调用），可让
 * 阻塞在 zvp_tls_accept() 中的线程尽快返回 NULL。 */
void zvp_tls_abort(void);

/* TLS 是否已就绪；未就绪时下面几个函数都不该被调用。 */
bool zvp_tls_ready(void);

/* 在已 accept 的 fd 上完成握手，返回不透明会话句柄，失败返回 NULL。
 * fd 可以是非阻塞的，内部会等待握手所需的可读/可写。 */
void *zvp_tls_accept(int fd);

/*
 * 下面两个刻意做成与 recv/send 同样的语义：
 *   >0  传输的字节数
 *    0  对端关闭
 *   -1  出错，errno 已设置；需要等待时 errno == EAGAIN
 * 这样调用方原有的 poll 非阻塞循环不必改写，只需改调用点。
 */
int zvp_tls_read(void *ssl, void *buf, size_t len);
int zvp_tls_write(void *ssl, const void *buf, size_t len);

void zvp_tls_free(void *ssl);

#endif /* ZVP_SHARE_TLS_H */
