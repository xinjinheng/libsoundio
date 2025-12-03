#include "log.h"

static LogLevel current_level = LOG_LEVEL_INFO;
static FILE *log_output = stderr;

const char *log_level_str(LogLevel level) {
    switch (level) {
        case LOG_LEVEL_DEBUG: return "DEBUG";
        case LOG_LEVEL_INFO: return "INFO";
        case LOG_LEVEL_WARN: return "WARN";
        case LOG_LEVEL_ERROR: return "ERROR";
        case LOG_LEVEL_FATAL: return "FATAL";
        default: return "UNKNOWN";
    }
}

void log_set_level(LogLevel level) {
    current_level = level;
}

void log_set_output(FILE *output) {
    if (output) {
        log_output = output;
    }
}

void log_message(LogLevel level, const char *module, const char *file, int line, const char *fmt, ...) {
    if (level < current_level) {
        return;
    }

    // 获取当前时间
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char time_buf[64];
    strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", tm_info);

    // 打印日志头部
    fprintf(log_output, "[%s] [%s] [%s:%d] [%s] ", time_buf, log_level_str(level), file, line, module);

    // 打印用户日志内容
    va_list args;
    va_start(args, fmt);
    vfprintf(log_output, fmt, args);
    va_end(args);

    fprintf(log_output, "\n");
    fflush(log_output);

    // 致命错误直接退出
    if (level == LOG_LEVEL_FATAL) {
        exit(EXIT_FAILURE);
    }
}
