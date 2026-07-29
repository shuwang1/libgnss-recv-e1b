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

#define MAX_CALLBACKS 32

typedef struct {
    log_LogFn fn;
    void *udata;
    int level;
} Callback;

static struct {
    void *udata;
    log_LockFn lock;
    int level;
    bool quiet;
    Callback callbacks[MAX_CALLBACKS];
} L;

static double current_sim_time = -1.0; 
static FILE *log_file = NULL;
static int stderr_is_tty = 1;

static const char *level_strings[] = {
  "TRACE", "DEBUG", "INFO ", "WARN ", "ERROR", "FATAL"
};

// ANSI Color Codes
#define CLR_RESET  "\x1b[0m"
#define CLR_TRACE  "\x1b[94m" 
#define CLR_DEBUG  "\x1b[36m" 
#define CLR_INFO   "\x1b[32m" 
#define CLR_WARN   "\x1b[33m" 
#define CLR_ERROR  "\x1b[31m" 
#define CLR_FATAL  "\x1b[35m" 

static const char *level_colors[] = {
  CLR_TRACE, CLR_DEBUG, CLR_INFO, CLR_WARN, CLR_ERROR, CLR_FATAL
};

static void stdout_callback(log_Event *ev) {
    char buf[64];
    buf[strftime(buf, sizeof(buf), "%H:%M:%S", ev->time)] = '\0';
    
    if (stderr_is_tty) {
        fprintf(ev->udata, "%s", level_colors[ev->level]);
    }
    
    if (ev->sim_time >= 0.0) {
        fprintf(ev->udata, "[T+%06.1fs] ", ev->sim_time);
    }
    
    fprintf(ev->udata, "[%s.%03ld] [%-5s] [%s:%d:%s()] ", 
            buf, ev->ms,
            level_strings[ev->level],
            ev->file, ev->line, ev->func);
            
    vfprintf(ev->udata, ev->fmt, ev->ap);
    
    if (stderr_is_tty) {
        fprintf(ev->udata, "%s\n", CLR_RESET);
    } else {
        fprintf(ev->udata, "\n");
    }
    fflush(ev->udata);
}

static void file_callback(log_Event *ev) {
    char buf[64];
    buf[strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", ev->time)] = '\0';
    
    if (ev->sim_time >= 0.0) {
        fprintf(ev->udata, "[T+%06.1fs] ", ev->sim_time);
    }
    
    fprintf(ev->udata, "[%s.%03ld] [%-5s] [%s:%d:%s()] ", 
            buf, ev->ms,
            level_strings[ev->level],
            ev->file, ev->line, ev->func);
            
    vfprintf(ev->udata, ev->fmt, ev->ap);
    fprintf(ev->udata, "\n");
    fflush(ev->udata);
}

static void lock(void) {
    if (L.lock) { L.lock(true, L.udata); }
}

static void unlock(void) {
    if (L.lock) { L.lock(false, L.udata); }
}

void logger_set_lock(log_LockFn fn, void *udata) {
    L.lock = fn;
    L.udata = udata;
}

void logger_set_level(gnss_log_level_t level) {
    L.level = level;
}

void logger_set_quiet(bool enable) {
    L.quiet = enable;
}

int logger_add_callback(log_LogFn fn, void *udata, int level) {
    for (int i = 0; i < MAX_CALLBACKS; i++) {
        if (!L.callbacks[i].fn) {
            L.callbacks[i] = (Callback) { fn, udata, level };
            return 0;
        }
    }
    return -1;
}

int logger_add_fp(FILE *fp, int level) {
    return logger_add_callback(file_callback, fp, level);
}

void logger_init(gnss_log_level_t level) {
    L.level = level;
    stderr_is_tty = ISATTY(FILENO(stderr));
    GNSS_LOGI("Logger initialized (version: %s)", GNSS_LOGGER_VERSION);
}

void logger_set_sim_time(double seconds) {
    current_sim_time = seconds;
}

int logger_set_file(const char *path, gnss_log_level_t level) {
    if (log_file) fclose(log_file);
    log_file = fopen(path, "w");
    if (!log_file) return -1;
    logger_add_fp(log_file, level);
    return 0;
}

void logger_close(void) {
    if (log_file) {
        fclose(log_file);
        log_file = NULL;
    }
    lock();
    for (int i = 0; i < MAX_CALLBACKS; i++) {
        if (L.callbacks[i].fn == file_callback) {
            for (int j = i; j < MAX_CALLBACKS - 1; j++) {
                L.callbacks[j] = L.callbacks[j + 1];
            }
            L.callbacks[MAX_CALLBACKS - 1].fn = NULL;
            i--;
        }
    }
    unlock();
}

void logger_reset(void) {
    logger_close();
    memset(&L, 0, sizeof(L));
}

static void init_event(log_Event *ev, void *udata, struct tm *tm_info_buf) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    
#if defined(_WIN32)
    localtime_s(tm_info_buf, &tv.tv_sec);
#elif defined(_POSIX_C_SOURCE) || defined(_BSD_SOURCE) || defined(_SVID_SOURCE) || defined(_XOPEN_SOURCE) || defined(__APPLE__) || defined(__linux__)
    localtime_r(&tv.tv_sec, tm_info_buf);
#else
    struct tm* t = localtime(&tv.tv_sec);
    if(t) *tm_info_buf = *t;
#endif

    ev->time = tm_info_buf;
    ev->ms = tv.tv_usec / 1000;
    ev->sim_time = current_sim_time;
    ev->udata = udata;
    
    const char *base_file = strrchr(ev->file, '/');
#ifdef _WIN32
    const char *base_file_win = strrchr(ev->file, '\\');
    if (base_file_win > base_file) base_file = base_file_win;
#endif
    ev->file = (base_file) ? base_file + 1 : ev->file;
}

/* --- gnss_log callback state (declared early so e1b_log can dispatch) --- */
static gnss_log_cb g_log_cb = NULL;
static void *g_userdata = NULL;
static gnss_log_level_t g_log_level = GNSS_LOG_LEVEL_ERROR;

void e1b_log(int level, const char *file, int line, const char *func, const char *fmt, ...) {
    struct tm tm_buf;
    log_Event ev = {
        .fmt   = fmt,
        .file  = file,
        .func  = func,
        .line  = line,
        .level = level,
    };

    lock();

    if (!L.quiet && level >= L.level) {
        init_event(&ev, stderr, &tm_buf);
        va_start(ev.ap, fmt);
        stdout_callback(&ev);
        va_end(ev.ap);
    }

    for (int i = 0; i < MAX_CALLBACKS && L.callbacks[i].fn; i++) {
        Callback *cb = &L.callbacks[i];
        if (level >= cb->level) {
            init_event(&ev, cb->udata, &tm_buf);
            va_start(ev.ap, fmt);
            cb->fn(&ev);
            va_end(ev.ap);
        }
    }

    /* gnss_log callback (GNSS_LOG* macros route here) */
    if (g_log_cb && level >= (int)g_log_level) {
        char buf[512];
        va_list ap2;
        va_start(ap2, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap2);
        va_end(ap2);
        g_log_cb(g_userdata, (gnss_log_level_t)level, buf);
    }

    unlock();
}

/* --- gnss_log callback system --- */

void gnss_log_set_callback(gnss_log_cb cb, void *userdata) {
    g_log_cb = cb;
    g_userdata = userdata;
}

void gnss_log_set_level(gnss_log_level_t level) {
    g_log_level = level;
}

void gnss_log_message(gnss_log_level_t level, const char *format, ...) {
    struct tm tm_buf;
    log_Event ev = {
        .fmt   = format,
        .file  = "gnss",
        .func  = "",
        .line  = 0,
        .level = level,
    };

    lock();

    if (!L.quiet && level >= L.level) {
        init_event(&ev, stderr, &tm_buf);
        va_start(ev.ap, format);
        stdout_callback(&ev);
        va_end(ev.ap);
    }

    for (int i = 0; i < MAX_CALLBACKS && L.callbacks[i].fn; i++) {
        Callback *cb = &L.callbacks[i];
        if (level >= cb->level) {
            init_event(&ev, cb->udata, &tm_buf);
            va_start(ev.ap, format);
            cb->fn(&ev);
            va_end(ev.ap);
        }
    }

    unlock();
}

void log_hex(gnss_log_level_t level, const char *file, int line, const char *func, const char *label, const void *data, size_t len) {
    (void)func; // fix unused parameter warning
    if (L.quiet || (int)level < (int)L.level) return;

    e1b_log(level, file, line, "%s (%zu bytes):", label, len);
    
    const uint8_t *b = (const uint8_t *)data;
    char hex_line[128];
    for (size_t i = 0; i < len; i += 16) {
        int pos = snprintf(hex_line, sizeof(hex_line), "    %04zX  ", i);
        // Hexadecimal bytes
        for (size_t j = 0; j < 16; j++) {
            if (i + j < len) {
                pos += snprintf(hex_line + pos, sizeof(hex_line) - pos, "%02X ", b[i + j]);
            } else {
                pos += snprintf(hex_line + pos, sizeof(hex_line) - pos, "   ");
            }
            if (j == 7) pos += snprintf(hex_line + pos, sizeof(hex_line) - pos, " ");
        }
        pos += snprintf(hex_line + pos, sizeof(hex_line) - pos, "  |");
        // Printable ASCII
        for (size_t j = 0; j < 16; j++) {
            if (i + j < len) {
                pos += snprintf(hex_line + pos, sizeof(hex_line) - pos, "%c", isprint(b[i + j]) ? b[i + j] : '.');
            } else {
                break;
            }
        }
        snprintf(hex_line + pos, sizeof(hex_line) - pos, "|");
        
        e1b_log(level, file, line, "%s", hex_line);
    }
}
