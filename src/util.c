/*
 * Copyright (c) 2015 Andrew Kelley
 *
 * This file is part of libsoundio, which is MIT licensed.
 * See http://opensource.org/licenses/MIT
 */

#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <time.h>

#include "util.h"

// 当前日志级别
static enum SoundIoLogLevel current_log_level = SoundIoLogLevelInfo;

// 日志级别字符串
static const char *log_level_strings[] = {
    "DEBUG",
    "INFO",
    "WARN",
    "ERROR",
    "FATAL",
};

// 设置日志级别
void soundio_set_log_level(enum SoundIoLogLevel level) {
    if (level >= SoundIoLogLevelDebug && level <= SoundIoLogLevelFatal) {
        current_log_level = level;
    }
}

// 获取当前日志级别
enum SoundIoLogLevel soundio_get_log_level() {
    return current_log_level;
}

// 日志输出函数
void soundio_log(enum SoundIoLogLevel level, const char *module, const char *format, ...) {
    if (level < current_log_level) {
        return; // 不输出低于当前日志级别的信息
    }

    // 获取当前时间
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char time_str[20];
    strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", tm_info);

    // 输出日志信息
    fprintf(stderr, "%s [%s] %s: ", time_str, log_level_strings[level], module);

    va_list ap;
    va_start(ap, format);
    vfprintf(stderr, format, ap);
    va_end(ap);

    fprintf(stderr, "\n");
}

// 错误处理函数，返回错误码并记录日志
int soundio_error(enum SoundIoError err, const char *module, const char *location, const char *format, ...) {
    if (err == SoundIoErrorNone) {
        return err; // 没有错误，直接返回
    }

    // 获取当前时间
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char time_str[20];
    strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", tm_info);

    // 输出错误信息
    fprintf(stderr, "%s [ERROR] %s: %s at %s\n", time_str, module, soundio_strerror(err), location);

    // 输出额外的错误信息
    if (format != NULL) {
        fprintf(stderr, "%s [ERROR] %s: ", time_str, module);

        va_list ap;
        va_start(ap, format);
        vfprintf(stderr, format, ap);
        va_end(ap);

        fprintf(stderr, "\n");
    }

    return err;
}

void soundio_panic(const char *format, ...) {
    // 获取当前时间
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char time_str[20];
    strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", tm_info);

    // 输出致命错误信息
    fprintf(stderr, "%s [FATAL] PANIC: ", time_str);

    va_list ap;
    va_start(ap, format);
    vfprintf(stderr, format, ap);
    va_end(ap);

    fprintf(stderr, "\n");
    abort();
}

char *soundio_alloc_sprintf(int *len, const char *format, ...) {
    va_list ap, ap2;
    va_start(ap, format);
    va_copy(ap2, ap);

    int len1 = vsnprintf(NULL, 0, format, ap);
    assert(len1 >= 0);

    size_t required_size = len1 + 1;
    char *mem = ALLOCATE(char, required_size);
    if (!mem)
        return NULL;

    int len2 = vsnprintf(mem, required_size, format, ap2);
    assert(len2 == len1);

    va_end(ap2);
    va_end(ap);

    if (len)
        *len = len1;
    return mem;
}
