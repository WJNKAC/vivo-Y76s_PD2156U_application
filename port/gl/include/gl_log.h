/*
 * gl_log.h — 统一日志
 *
 * 约定：
 *   gl_info()  正常进度，带 [gl] 前缀，写 stdout + 日志文件
 *   gl_warn()  异常但不致命，写 stderr + 日志文件
 *   gl_die()   致命，写 stderr + 日志文件后 exit(1)
 *
 * 日志文件路径由 gl_log_open() 决定；未打开则只写终端。
 * 落点规则与旧版一致：优先 $GL_LOGDIR，否则当前目录。
 */
#ifndef GL_LOG_H
#define GL_LOG_H

#include <stdarg.h>

/* 打开日志文件。name 为文件名（不含目录），如 "gl.log"。
 * 路径解析：$GL_LOGDIR/<name> → ./<name>。失败则静默降级为"仅终端"。 */
void gl_log_open(const char *name);

/* 关闭日志文件（幂等）。 */
void gl_log_close(void);

/* 取日志文件路径（未打开时返回空串），供调用方打印。 */
const char *gl_log_path(void);

void gl_info(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void gl_warn(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void gl_die(const char *fmt, ...)  __attribute__((format(printf, 1, 2), noreturn));

/* 毫秒级单调时钟，用于耗时统计（app 域读不到 /proc/uptime，故用 CLOCK_MONOTONIC）。 */
long long gl_now_ms(void);

#endif /* GL_LOG_H */
