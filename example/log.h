#ifndef EXAMPLE_LOG_H
#define EXAMPLE_LOG_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdarg.h>
#include <soundio/soundio.h>

/// 日志级别
typedef enum {
    LOG_LEVEL_DEBUG,
    LOG_LEVEL_INFO,
    LOG_LEVEL_WARN,
    LOG_LEVEL_ERROR,
    LOG_LEVEL_FATAL
} LogLevel;

/// 设置全局日志级别
void log_set_level(LogLevel level);

/// 设置日志输出目标
void log_set_output(FILE *output);

/// 基础日志函数
void log_message(LogLevel level, const char *module, const char *file, int line, const char *fmt, ...);

/// 便捷日志宏
#define log_debug(module, fmt, ...) log_message(LOG_LEVEL_DEBUG, module, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#define log_info(module, fmt, ...) log_message(LOG_LEVEL_INFO, module, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#define log_warn(module, fmt, ...) log_message(LOG_LEVEL_WARN, module, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#define log_error(module, fmt, ...) log_message(LOG_LEVEL_ERROR, module, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#define log_fatal(module, fmt, ...) log_message(LOG_LEVEL_FATAL, module, __FILE__, __LINE__, fmt, ##__VA_ARGS__)

/// 错误处理宏，自动包含错误位置和错误码信息
#define handle_error(err, module, msg) do { 
    if (err != SoundIoErrorNone) { 
        log_error(module, "%s at %s:%d - Error: %s (code: %d)", msg, __FILE__, __LINE__, soundio_strerror(err), err); 
    } 
} while(0)

/// 致命错误处理，会退出程序
#define handle_fatal_error(err, module, msg) do { 
    if (err != SoundIoErrorNone) { 
        log_fatal(module, "%s at %s:%d - Fatal Error: %s (code: %d)", msg, __FILE__, __LINE__, soundio_strerror(err), err); 
        exit(EXIT_FAILURE); 
    } 
} while(0)

#endif // EXAMPLE_LOG_H
