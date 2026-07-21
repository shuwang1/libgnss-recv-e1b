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

#ifndef LOGGER_H
#define LOGGER_H

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>

typedef enum {
    LOG_DEBUG,
    LOG_INFO,
    LOG_WARN,
    LOG_ERROR
} log_level_t;

/**
 * @brief Initialize the logger.
 * @param level The minimum log level to display.
 */
void logger_init(log_level_t level);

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
int logger_set_file(const char *path, log_level_t level);

/**
 * @brief Close the log file if open.
 */
void logger_close(void);

/**
 * @brief Log a message with metadata.
 */
void log_msg(log_level_t level, const char *file, int line, const char *func, const char *format, ...);

/**
 * @brief Log a hex dump of a buffer.
 */
void log_hex(log_level_t level, const char *file, int line, const char *func, const char *label, const void *data, size_t len);

/**
 * @brief Convenience macros for logging.
 */

#ifndef NDEBUG
    #define LOG_D(fmt, ...) log_msg(LOG_DEBUG, __FILE__, __LINE__, __func__, fmt, ##__VA_ARGS__)
    #define LOG_HEX(label, data, len) log_hex(LOG_DEBUG, __FILE__, __LINE__, __func__, label, data, len)
#else
    #define LOG_D(fmt, ...) ((void)0)
    #define LOG_HEX(label, data, len) ((void)0)
#endif

#define LOG_I(fmt, ...) log_msg(LOG_INFO,  __FILE__, __LINE__, __func__, fmt, ##__VA_ARGS__)
#define LOG_W(fmt, ...) log_msg(LOG_WARN,  __FILE__, __LINE__, __func__, fmt, ##__VA_ARGS__)
#define LOG_E(fmt, ...) log_msg(LOG_ERROR, __FILE__, __LINE__, __func__, fmt, ##__VA_ARGS__)

/**
 * @brief Semantic GNSS macros.
 */
#define LOG_ACQ(prn, dop, cn0) \
    LOG_I("ACQUISITION: PRN=%02d, Doppler=%+7.1f Hz, C/N0=%4.1f dB-Hz", prn, dop, cn0)

#define LOG_TRK(prn, phase_err) \
    LOG_D("TRACKING: PRN=%02d, Phase Error=%+6.3f rad", prn, phase_err)


/** @brief Available log levels */
typedef enum {
    GNSS_LOG_LEVEL_NONE = 0,    /**< No logging */
    GNSS_LOG_LEVEL_ERROR,       /**< Critical errors */
    GNSS_LOG_LEVEL_WARN,        /**< Warning messages */
    GNSS_LOG_LEVEL_INFO,        /**< Informational messages */
    GNSS_LOG_LEVEL_DEBUG,       /**< Debugging traces */
    GNSS_LOG_LEVEL_TRACE        /**< Verbose bit-level tracing */
} gnss_log_level_t;

/**
 * @brief Callback signature for log messages.
 * @param userdata User-provided pointer passed back during callback.
 * @param level The log level of the message.
 * @param msg The formatted log message string.
 */
typedef void (*gnss_log_cb)(void *userdata, gnss_log_level_t level, const char *msg);

/**
 * @brief Sets the callback function for log messages.
 * @param cb The callback function to receive logs.
 * @param userdata Optional user data passed back to the callback.
 */
void gnss_log_set_callback(gnss_log_cb cb, void *userdata);

/**
 * @brief Sets the global minimum log level.
 * 
 * Messages below this level will be ignored.
 * 
 * @param level The minimum level to log.
 */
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
/** @def GNSS_LOGE(...) @brief Log an error message */
#define GNSS_LOGE(...) gnss_log_message(GNSS_LOG_LEVEL_ERROR, __VA_ARGS__)
/** @def GNSS_LOGW(...) @brief Log a warning message */
#define GNSS_LOGW(...) gnss_log_message(GNSS_LOG_LEVEL_WARN,  __VA_ARGS__)
/** @def GNSS_LOGI(...) @brief Log an informational message */
#define GNSS_LOGI(...) gnss_log_message(GNSS_LOG_LEVEL_INFO,  __VA_ARGS__)
/** @def GNSS_LOGD(...) @brief Log a debug message */
#define GNSS_LOGD(...) gnss_log_message(GNSS_LOG_LEVEL_DEBUG, __VA_ARGS__)
/** @def GNSS_LOGT(...) @brief Log a trace message */
#define GNSS_LOGT(...) gnss_log_message(GNSS_LOG_LEVEL_TRACE, __VA_ARGS__)




#endif
