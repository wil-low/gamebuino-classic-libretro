/* GBUC — logging (plan.md §6.12: GET_LOG_INTERFACE, mirrored to $LOGS_PATH/GBUC.txt)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE, NOTICE, THIRD-PARTY.md.
 *
 * On device, launch.sh redirects minarch's stdout/stderr into
 * $LOGS_PATH/GBUC.txt, so stderr is the log file; when the frontend hands us a
 * retro_log_interface we use it instead (it goes to the frontend's own log).
 */
#ifndef GBUC_LOG_H
#define GBUC_LOG_H

#include "libretro.h"

/* Install the frontend log backend (RETRO_ENVIRONMENT_GET_LOG_INTERFACE
 * hands back a struct retro_log_callback). */
void gbuc_log_set_interface(const struct retro_log_callback *cb);

/* Log one printf-formatted line. level DEBUG is dropped unless
 * gbuc_logging is enabled (plan.md §6.10), in which case DEBUG lines print. */
void gbuc_log(enum retro_log_level level, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

/* Enable emission of RETRO_LOG_DEBUG lines (core option gbuc_logging). */
void gbuc_log_set_verbose(int verbose);

#define LOGI(...) gbuc_log(RETRO_LOG_INFO, __VA_ARGS__)
#define LOGW(...) gbuc_log(RETRO_LOG_WARN, __VA_ARGS__)
#define LOGE(...) gbuc_log(RETRO_LOG_ERROR, __VA_ARGS__)
#define LOGD(...) gbuc_log(RETRO_LOG_DEBUG, __VA_ARGS__)

#endif /* GBUC_LOG_H */
