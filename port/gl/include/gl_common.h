/*
 * gl_common.h — 公共头（聚合）：配置在 gl_config.h，这里只留工具宏与声明
 *
 * 约定：
 *   · **所有常量/地址/偏移/掩码/时间预算 → gl_config.h**（唯一配置入口，2026-10-25 拆出）
 *   · 本文件只做 include 聚合与跨文件声明，不再放任何与设备相关的数值
 */
#ifndef GL_COMMON_H
#define GL_COMMON_H

#include <stddef.h>

#include "gl_config.h"

/* ── 通用小工具 ─────────────────────────────────────────────────── */
#define GL_ARRAY_LEN(a)     (sizeof(a) / sizeof((a)[0]))

/* 关闭继承来的敏感 fd（writer 子进程用；不依赖 FD_CLOEXEC） */
void gl_close_inherited(void);

#endif /* GL_COMMON_H */
