/******************************************************************************
 * Copyright (c) 2019-2026 Shu Wang. All rights reserved.
 *
 * PROPRIETARY AND CONFIDENTIAL. Use is subject to license terms.
 * See LICENSE file in the project root for full details.
 *****************************************************************************/

/**
 * @file logger.h
 * @brief Enhanced logging framework for gps-gen.
 */

#ifndef LIBGNSS_LOGGER_H_
#define LIBGNSS_LOGGER_H_

#define GNSS_LOGGER_VERSION "2.1.0"

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdbool.h>
#include <time.h>

/** @brief Available log levels */
typedef enum {
    GNSS_LOG_LEVEL_TRACE = 0,
    GNSS_LOG_LEVEL_DEBUG,
    GNSS_LOG_LEVEL_INFO,
    GNSS_LOG_LEVEL_WARN,
    GNSS_LOG_LEVEL_ERROR,
    GNSS_LOG_LEVEL_FATAL
} gnss_log_level_t;

typedef struct {
    va_list ap;
    const char *fmt;
    const char *file;
    const char *func;
    struct tm *time;
    long ms;               // From gettimeofday
    double sim_time;       // Simulation time (if >= 0)
    void *udata;
    int line;
    int level;
} log_Event;

typedef void (*log_LogFn)(log_Event *ev);
typedef void (*log_LockFn)(bool lock, void *udata);

/**
 * @brief Initialize the logger.
 * @param level The minimum log level to display.
 */
void logger_init(gnss_log_level_t level);

/**
 * @brief Set the current simulation time to be displayed in logs.
 * @param seconds Seconds relative to the start of the simulation.
 */
void logger_set_sim_time(double seconds);

/**
 * @brief Mirror logs to a file.
 * @param path Path to the log file.
 * @param level The minimum log level to record in the file.
 * @return 0 on success, -1 on error.
 */
int logger_set_file(const char *path, gnss_log_level_t level);

/**
 * @brief Close the log file if open.
 */
void logger_close(void);

/**
 * @brief Reset the logger (clear callbacks, reset levels).
 */
void logger_reset(void);

void logger_set_lock(log_LockFn fn, void *udata);
void logger_set_level(gnss_log_level_t level);
void logger_set_quiet(bool enable);
int logger_add_callback(log_LogFn fn, void *udata, int level);
int logger_add_fp(FILE *fp, int level);

void e1b_log(int level, const char *file, int line, const char *func, const char *fmt, ...);

/**
 * @brief Log a hex dump of a buffer.
 */
void log_hex(gnss_log_level_t level, const char *file, int line, const char *func, const char *label, const void *data, size_t len);

/**
 * @brief Semantic GNSS macros.
 */
#define LOG_ACQ(prn, dop, cn0) \
    GNSS_LOGI("ACQUISITION: PRN=%02d, Doppler=%+7.1f Hz, C/N0=%4.1f dB-Hz", prn, dop, cn0)

#define LOG_TRK(prn, phase_err) \
    GNSS_LOGD("TRACKING: PRN=%02d, Phase Error=%+6.3f rad", prn, phase_err)

/**
 * @brief Callback signature for gnss_log messages.
 */
typedef void (*gnss_log_cb)(void *userdata, gnss_log_level_t level, const char *msg);

void gnss_log_set_callback(gnss_log_cb cb, void *userdata);
void gnss_log_set_level(gnss_log_level_t level);

/**
 * @brief Internal function to handle log messages (do not use directly).
 * 
 * @param level The log level.
 * @param format Printf-style format string.
 * @param ... Arguments for the format string.
 */
void gnss_log_message(gnss_log_level_t level, const char *format, ...);

/* Logging Macros */
#define GNSS_LOGT(...) e1b_log(GNSS_LOG_LEVEL_TRACE, __FILE__, __LINE__, __func__, __VA_ARGS__)
#define GNSS_LOGD(...) e1b_log(GNSS_LOG_LEVEL_DEBUG, __FILE__, __LINE__, __func__, __VA_ARGS__)
#define GNSS_LOGI(...) e1b_log(GNSS_LOG_LEVEL_INFO,  __FILE__, __LINE__, __func__, __VA_ARGS__)
#define GNSS_LOGW(...) e1b_log(GNSS_LOG_LEVEL_WARN,  __FILE__, __LINE__, __func__, __VA_ARGS__)
#define GNSS_LOGE(...) e1b_log(GNSS_LOG_LEVEL_ERROR, __FILE__, __LINE__, __func__, __VA_ARGS__)
#define GNSS_LOGF(...) e1b_log(GNSS_LOG_LEVEL_FATAL, __FILE__, __LINE__, __func__, __VA_ARGS__)

#ifndef NDEBUG
    #define LOG_HEX(label, data, len) log_hex(GNSS_LOG_LEVEL_DEBUG, __FILE__, __LINE__, __func__, label, data, len)
#else
    #define LOG_HEX(label, data, len) ((void)0)
#endif

/* Backward Compatibility Macros */
#define LOG_TRACE GNSS_LOG_LEVEL_TRACE
#define LOG_DEBUG GNSS_LOG_LEVEL_DEBUG
#define LOG_INFO  GNSS_LOG_LEVEL_INFO
#define LOG_WARN  GNSS_LOG_LEVEL_WARN
#define LOG_ERROR GNSS_LOG_LEVEL_ERROR
#define LOG_FATAL GNSS_LOG_LEVEL_FATAL

#define LOG_T GNSS_LOGT
#define LOG_D GNSS_LOGD
#define LOG_I GNSS_LOGI
#define LOG_W GNSS_LOGW
#define LOG_E GNSS_LOGE
#define LOG_F GNSS_LOGF

#endif
