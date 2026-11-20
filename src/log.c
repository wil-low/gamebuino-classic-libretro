/* GBUC — logging backend (plan.md §6.12)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE, NOTICE, THIRD-PARTY.md.
 */
#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static struct retro_log_callback g_cb;
static int g_have_iface;
static int g_verbose;

void gbuc_log_set_verbose(int verbose)
{
	g_verbose = verbose ? 1 : 0;
}

void gbuc_log_set_interface(const struct retro_log_callback *cb)
{
	if (cb && cb->log) {
		g_cb = *cb;
		g_have_iface = 1;
	} else {
		memset(&g_cb, 0, sizeof(g_cb));
		g_have_iface = 0;
	}
}

void gbuc_log(enum retro_log_level level, const char *fmt, ...)
{
	va_list ap;

	if (level == RETRO_LOG_DEBUG && !g_verbose)
		return;

	va_start(ap, fmt);
	if (g_have_iface) {
		/* The frontend's own sink (minarch: its log + UI). The API has no
		 * vprintf variant, so format first, then hand over one line. */
		char buf[512];
		vsnprintf(buf, sizeof(buf), fmt, ap);
		g_cb.log(level, "%s", buf);
	} else {
		/* Host, and tg5040 via launch.sh's `> $LOGS_PATH/GBUC.txt 2>&1`. */
		fputs("gbuc: ", stderr);
		vfprintf(stderr, fmt, ap);
		fputc('\n', stderr);
		fflush(stderr);
	}
	va_end(ap);
}
