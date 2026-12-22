#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "gl_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static FILE *g_lf;
static char  g_path[256];

long long gl_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void gl_log_open(const char *name)
{
    const char *dir = getenv("GL_LOGDIR");
    if (dir && *dir)
        snprintf(g_path, sizeof g_path, "%s/%s", dir, name);
    else
        snprintf(g_path, sizeof g_path, "%s", name);

    g_lf = fopen(g_path, "w");
    if (!g_lf)
        g_path[0] = '\0';          /* 降级：仅终端 */
}

void gl_log_close(void)
{
    if (g_lf) { fclose(g_lf); g_lf = NULL; }
}

const char *gl_log_path(void) { return g_path; }

/* 统一输出：终端 + 文件，二者都立刻 flush（panic 前必须落盘） */
static void emit(FILE *term, const char *tag, const char *fmt, va_list ap)
{
    va_list ap2;
    va_copy(ap2, ap);
    fputs(tag, term);
    vfprintf(term, fmt, ap);
    fputc('\n', term);
    fflush(term);

    if (g_lf) {
        fputs(tag, g_lf);
        vfprintf(g_lf, fmt, ap2);
        fputc('\n', g_lf);
        fflush(g_lf);
    }
    va_end(ap2);
}

void gl_info(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    emit(stdout, "[gl] ", fmt, ap);
    va_end(ap);
}

void gl_warn(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    emit(stderr, "[gl] !! ", fmt, ap);
    va_end(ap);
}

void gl_die(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    emit(stderr, "[gl] !! ", fmt, ap);
    va_end(ap);
    gl_log_close();
    exit(1);
}
