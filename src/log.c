/* GBUC — logging backend (plan.md §6.12)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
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
	/* Always format into our own buffer first: the frontend's callback is variadic
	 * and takes the format string, so a mismatch dies inside the frontend and takes
	 * the whole process with it (that is how the core dies when minarch crashes).
	 * 1024, not 512: measured 2026-11-26 (plan2-port §4 P3 unit 5) the audio
	 * transition WARN is ~640 bytes with its repro command, and at 512 the line was
	 * CUT mid-path — a truncated repro command in a device log is worse than a long
	 * one. The longest line the core has measured since then is the same WARN at 641 B
	 * and the perf line at ~700 B, both inside this buffer. */
	char buf[1024];
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);

	/* Mirror EVERY line to stderr, flushed, before touching the frontend callback.
	 * Two reasons, both learned from a device crash investigation:
	 *  - launch.sh redirects minarch's stdout/stderr into $LOGS_PATH/GBUC.txt, so
	 *    stderr is the only sink the core controls. The frontend's own sink is
	 *    stdio-buffered: when the frontend segfaults, everything the core logged
	 *    through its callback is lost, and a log that ends mid-startup tells you
	 *    nothing. This mirror is what makes "the last line is the last thing we
	 *    did before the crash" true.
	 *  - plan.md §6.12 asks for the log to mirror $LOGS_PATH/GBUC.txt anyway.
	 * Lines therefore appear twice when the frontend also prints them: accepted, a
	 * diagnosable device log is worth the duplication. */
	fputs("gbuc: ", stderr);
	fputs(buf, stderr);
	fputc('\n', stderr);
	fflush(stderr);

	if (g_have_iface) {
		/* The frontend's own sink (minarch: its log + UI). The API has no
		 * vprintf variant, so hand over one already-formatted line. */
		g_cb.log(level, "%s", buf);
	}
}
