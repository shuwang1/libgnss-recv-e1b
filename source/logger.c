/******************************************************************************
 * Copyright (c) 2019-2026 Shu Wang. All rights reserved.
 *
 * PROPRIETARY AND CONFIDENTIAL. Use is subject to license terms.
 * See LICENSE file in the project root for full details.
 *****************************************************************************/

#include <stdio.h>
#include <stdarg.h>
#include <time.h>
#include <sys/time.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

#ifdef _WIN32
#include <io.h>
#define ISATTY _isatty
#define FILENO _fileno
#else
#include <unistd.h>
#define ISATTY isatty
#define FILENO fileno
#endif

#include "logger.h"

static log_level_t stderr_log_level = LOG_INFO;
static log_level_t file_log_level = LOG_DEBUG;
static double current_sim_time = -1.0; 
static FILE *log_file = NULL;
static int stderr_is_tty = 1;

// ANSI Color Codes
#define CLR_RESET  "\x1b[0m"
#define CLR_DEBUG  "\x1b[90m" 
#define CLR_INFO   "\x1b[32m" 
#define CLR_WARN   "\x1b[33m" 
#define CLR_ERROR  "\x1b[31m" 

void logger_init(log_level_t level) {
    stderr_log_level = level;
    stderr_is_tty = ISATTY(FILENO(stderr));
}

void logger_set_sim_time(double seconds) {
    current_sim_time = seconds;
}

int logger_set_file(const char *path, log_level_t level) {
    if (log_file) fclose(log_file);
    log_file = fopen(path, "w");
    if (!log_file) return -1;
    file_log_level = level;
    return 0;
}

void logger_close(void) {
    if (log_file) {
        fclose(log_file);
        log_file = NULL;
    }
}

static void print_header(FILE *out, log_level_t level, const char *file, int line, const char *func, const char *time_str, long ms, int use_color) {
    const char *level_strings[] = { "DEBUG", "INFO ", "WARN ", "ERROR" };
    const char *level_colors[]  = { CLR_DEBUG, CLR_INFO, CLR_WARN, CLR_ERROR };

    if (use_color) fprintf(out, "%s", level_colors[level]);

    if (current_sim_time >= 0.0) {
        fprintf(out, "[T+%06.1fs] ", current_sim_time);
    }

    fprintf(out, "[%s.%03ld] [%s] [%s:%d:%s()] ", 
            time_str, ms,
            level_strings[level],
            file, line, func);
}

void log_msg(log_level_t level, const char *file, int line, const char *func, const char *format, ...) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    
    struct tm *tm_info;
#if defined(_WIN32)
    struct tm tm_buf;
    localtime_s(&tm_buf, &tv.tv_sec);
    tm_info = &tm_buf;
#elif defined(_POSIX_C_SOURCE) || defined(_BSD_SOURCE) || defined(_SVID_SOURCE) || defined(_XOPEN_SOURCE) || defined(__APPLE__) || defined(__linux__)
    struct tm tm_buf;
    localtime_r(&tv.tv_sec, &tm_buf);
    tm_info = &tm_buf;
#else
    tm_info = localtime(&tv.tv_sec); // Fallback
#endif

    char time_str[32];
    strftime(time_str, sizeof(time_str), "%H:%M:%S", tm_info);

    const char *base_file = strrchr(file, '/');
#ifdef _WIN32
    const char *base_file_win = strrchr(file, '\\');
    if (base_file_win > base_file) base_file = base_file_win;
#endif
    base_file = (base_file) ? base_file + 1 : file;

    va_list args;

    // 1. stderr
    if (level >= stderr_log_level) {
        print_header(stderr, level, base_file, line, func, time_str, tv.tv_usec / 1000, stderr_is_tty);
        va_start(args, format);
        vfprintf(stderr, format, args);
        va_end(args);
        if (stderr_is_tty) fprintf(stderr, "%s\n", CLR_RESET);
        else fprintf(stderr, "\n");
        fflush(stderr);
    }

    // 2. file
    if (log_file && level >= file_log_level) {
        print_header(log_file, level, base_file, line, func, time_str, tv.tv_usec / 1000, 0);
        va_start(args, format);
        vfprintf(log_file, format, args);
        va_end(args);
        fprintf(log_file, "\n");
        fflush(log_file);
    }
}

static void dump_hex(FILE *out, const char *label, const void *data, size_t len) {
    const uint8_t *b = (const uint8_t *)data;
    fprintf(out, "%s (%zu bytes):\n", label, len);
    for (size_t i = 0; i < len; i += 16) {
        fprintf(out, "    %04zX  ", i);
        // Hexadecimal bytes
        for (size_t j = 0; j < 16; j++) {
            if (i + j < len) {
                fprintf(out, "%02X ", b[i + j]);
            } else {
                fprintf(out, "   ");
            }
            if (j == 7) fprintf(out, " ");
        }
        fprintf(out, "  |");
        // Printable ASCII
        for (size_t j = 0; j < 16; j++) {
            if (i + j < len) {
                fprintf(out, "%c", isprint(b[i + j]) ? b[i + j] : '.');
            } else {
                break;
            }
        }
        fprintf(out, "|\n");
    }
}

void log_hex(log_level_t level, const char *file, int line, const char *func, const char *label, const void *data, size_t len) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    
    struct tm *tm_info;
#if defined(_WIN32)
    struct tm tm_buf;
    localtime_s(&tm_buf, &tv.tv_sec);
    tm_info = &tm_buf;
#elif defined(_POSIX_C_SOURCE) || defined(_BSD_SOURCE) || defined(_SVID_SOURCE) || defined(_XOPEN_SOURCE) || defined(__APPLE__) || defined(__linux__)
    struct tm tm_buf;
    localtime_r(&tv.tv_sec, &tm_buf);
    tm_info = &tm_buf;
#else
    tm_info = localtime(&tv.tv_sec); // Fallback
#endif

    char time_str[32];
    strftime(time_str, sizeof(time_str), "%H:%M:%S", tm_info);

    const char *base_file = strrchr(file, '/');
#ifdef _WIN32
    const char *base_file_win = strrchr(file, '\\');
    if (base_file_win > base_file) base_file = base_file_win;
#endif
    base_file = (base_file) ? base_file + 1 : file;

    // 1. stderr
    if (level >= stderr_log_level) {
        print_header(stderr, level, base_file, line, func, time_str, tv.tv_usec / 1000, stderr_is_tty);
        dump_hex(stderr, label, data, len);
        if (stderr_is_tty) fprintf(stderr, "%s", CLR_RESET);
        fflush(stderr);
    }

    // 2. file
    if (log_file && level >= file_log_level) {
        print_header(log_file, level, base_file, line, func, time_str, tv.tv_usec / 1000, 0);
        dump_hex(log_file, label, data, len);
        fflush(log_file);
    }
}

static gnss_log_cb g_log_cb = NULL;
static void *g_userdata = NULL;
static gnss_log_level_t g_log_level = GNSS_LOG_LEVEL_ERROR;

void gnss_log_set_callback(gnss_log_cb cb, void *userdata)
{
    g_log_cb = cb;
    g_userdata = userdata;
}

void gnss_log_set_level(gnss_log_level_t level)
{
    g_log_level = level;
}

void gnss_log_message(gnss_log_level_t level, const char *format, ...)
{
    if (level > g_log_level || g_log_cb == NULL) {
        return;
    }

    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    g_log_cb(g_userdata, level, buffer);
}
