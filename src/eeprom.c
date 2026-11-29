/* GBUC — EEPROM model implementation (see eeprom.h for the port map + the rows)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Three bus hooks - the three subscriptions of EEPROM.cs:14-20 - and one piece of
 * machine state: the in-flight write. The register bytes (EECR/EEDR/EEARL/EEARH)
 * stay in ctx->io[] (ctx.h's handoff §6 note forbids duplicating them), and the
 * self-clearing bits are applied to them with PLAIN stores, the dispatcher's
 * shape in src/cpu.c ("Plain store: the bus veto path belongs to the IN/OUT
 * instruction handlers"): hardware clearing EERE/EEPE/EEMPE is not a bus event,
 * so it must not fire the chain, and diag's counters keep counting guest writes
 * only (the spi.c/usart.c precedent, taken further - here the model's own writes
 * never enter the chain at all).
 */
#include "eeprom.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <errno.h>
#include <sys/stat.h>

#include "bus.h"
#include "ctx.h"
#include "diag.h"
#include "log.h"

#define EERE  (1u << GBUC_EE_EERE)
#define EEPE  (1u << GBUC_EE_EEPE)
#define EEMPE (1u << GBUC_EE_EEMPE)
#define EERIE (1u << GBUC_EE_BIT_EERIE)

/* EEAR is 10 bits on this chip: EEARH note 5 (only bits 1:0 exist) + 8 bits of
 * EEARL, and the array is 1 KB (plan.md §2), so the address is already in range. */
static uint16_t eear(const struct gbuc_ctx *ctx)
{
	return (uint16_t)(((uint16_t)(ctx->io[GBUC_IO_EEARH] & 0x03u) << 8) |
		ctx->io[GBUC_IO_EEARL]);
}

/* Commit what the clock says is done: the in-flight write lands on the array, and
 * EEMPE times out four cycles after the guest wrote it. The guest poll that waits
 * for a write to finish is `sbic EECR,EEPE` + `rjmp` - src/cpu.c's GBUC_OP_SBIC
 * reads ctx->io[] DIRECTLY (it is a skip-if-bit-clear, not a bus access), so no
 * hook sees that loop: the busy bit must live in the register byte, and clearing
 * it here (at the next bus event after the deadline) is the only place this model
 * has. Measured with GBUC_EE_DELAY=52800, see progress.txt. */
void gbuc_eeprom_flush(struct gbuc_eeprom *e, struct gbuc_ctx *ctx)
{
	uint8_t v;

	if (e == NULL || ctx == NULL) {
		return;
	}

	if (e->writing != 0u && ctx->cycles >= e->commit_cycle) {
		if (e->latch_addr < GBUC_EEPROM_SIZE) {
			ctx->eeprom[e->latch_addr] = e->latch_data;
		}
		e->writing = 0u;
		e->write_ok++;
		e->dirty++;
		e->ever_dirty++;   /* plan.md §6.6: the file is created on the first write */
		/* "EEPE is cleared by hardware when the write is completed" (the EEPE row) -
		 * and this is the last place the bit is standing, so the clearing has to
		 * happen here: the guest's poll is `sbic EECR,EEPE`, which src/cpu.c
		 * evaluates on ctx->io[] directly. */
		ctx->io[GBUC_IO_EECR] = (uint8_t)(ctx->io[GBUC_IO_EECR] & ~EEPE);
		if (e->diag != NULL) {
			gbuc_diag_eeprom_commit(e->diag);
		}
		/* EERDY: the access is over. The chip has no readable flag bit for this
		 * source (Table 12-1 #23 has an enable, EERIE, and no flag), so the flag
		 * is model state - see GBUC_EE_EERIE in the header. */
		ctx->eeardy = 1u;
		e->eardy++;
		if (e->diag != NULL) {
			gbuc_diag_eeprom_eardy(e->diag);
		}
		/* The queue half: gbuc_irq_rearm() recomputes interrupt_pending from the
		 * five sources upstream knows, and EEPROM is not one of them
		 * (AtmelContext.cs:118-141), so a source this model raises has to arm the
		 * flag itself - exactly src/adc.c's shape with ADIF. */
		ctx->interrupt_pending = 1u;
	}

	if (e->armed != 0u && ctx->cycles >= e->eempe_cycle) {
		e->armed = 0u;
		v = ctx->io[GBUC_IO_EECR];
		if ((v & EEMPE) != 0u) {
			/* "When EEMPE has been written to one by software, hardware clears the
			 * bit to zero after four clock cycles" (the EEMPE row). */
			ctx->io[GBUC_IO_EECR] = (uint8_t)(v & ~EEMPE);
		}
	}
}

/* --------------------------------------------------------- EECR write hook */

static void eeprom_eecr_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_eeprom *e = (struct gbuc_eeprom *)user;
	uint16_t a;

	(void)addr;
	(void)oldv;

#if GBUC_EE_GOLDEN
	/* EEPROM.cs:37-55 verbatim. The EEMPE guard is upstream's own commented-out
	 * block (:39-43), so EEPE alone writes; the data is R[EEDR], "the actual
	 * value written, not what it returns if we read it" (:50); the write is
	 * instantaneous (:9); nothing is cleared, no flag, no interrupt, no re-arm
	 * (upstream's EEPROM model calls no UpdateInterruptFlags at all). */
	e->eecr_w++;
	if ((newv & EEPE) != 0u) {
		if (!ctx->active) {
			e->held++;
			if (e->diag != NULL) {
				gbuc_diag_eeprom_held(e->diag);
			}
			return;   /* plan2-port §2 D11: the side effect is refused, the byte stands */
		}
		a = eear(ctx);
		if (a < GBUC_EEPROM_SIZE) {
			ctx->eeprom[a] = ctx->io[GBUC_IO_EEDR];
			e->write_ok++;
			e->dirty++;
			e->ever_dirty++;
			if (e->diag != NULL) {
				gbuc_diag_eeprom_commit(e->diag);
			}
		}
	}
#else
	uint8_t armed_now;
	uint8_t byte = newv;   /* what io[EECR] ends up holding: the strobes this model
	                        * consumed are cleared, every other bit stands */

	gbuc_eeprom_flush(e, ctx);   /* the byte the guest is about to write must be current */

	e->eecr_w++;

	if (!ctx->active) {
		/* plan2-port §2 D11 + §3 P0.2: an access made outside the running machine
		 * spends no side effect. Here that is the read strobe (which loads EEDR),
		 * the write (which commits to the array) and every self-clear. The EECR
		 * READ answer stays ungated, like the ADCH/ADCL hooks: a read must answer
		 * something, it just spends nothing. */
		e->held++;
		if (e->diag != NULL) {
			gbuc_diag_eeprom_held(e->diag);
		}
		return;
	}

	if ((newv & EEMPE) != 0u) {
		/* "When EEMPE has been written to one by software, hardware clears the bit to
		 * zero after four clock cycles" (the EEMPE row). The window is what makes
		 * avr-libc's `sbi EECR,EEMPE` + `sbi EECR,EEPE` pair work at all: the second
		 * sbi writes back THE BYTE THIS MODEL ANSWERED at its read (src/cpu.c
		 * GBUC_OP_SBI is a read-modify-write through the bus), so EEMPE has to be in
		 * that answer for the guard to be satisfiable.
		 *
		 * armed_now is the window BEFORE this byte: "The EEMPE bit must be written
		 * to one BEFORE a logical one is written to EEPE, otherwise no EEPROM write
		 * takes place", so setting both in one write is a write that does nothing -
		 * the state this write creates cannot authorize itself. */
		armed_now = (uint8_t)((e->armed != 0u && ctx->cycles < e->eempe_cycle) ? 1u : 0u);
		e->armed = 1u;
		e->eempe_cycle = ctx->cycles + GBUC_EE_EEMPE_WINDOW;
	} else {
		armed_now = 0u;
		e->armed = 0u;
	}

	if ((newv & EEPE) != 0u) {
		/* The write strobe. The datasheet's guard has two halves, and both are
		 * enforced: EEMPE must be set in the byte ("If EEMPE is zero, setting EEPE
		 * will have no effect"), and it must still be inside its four-cycle window
		 * ("setting EEPE within four clock cycles will write data"). */
		if ((newv & EEMPE) != 0u && armed_now != 0u &&
		    ctx->cycles < e->eempe_cycle) {
			e->latch_addr = eear(ctx);
			e->latch_data = ctx->io[GBUC_IO_EEDR];
			if (GBUC_EE_DELAY == 0u) {
				if (e->latch_addr < GBUC_EEPROM_SIZE) {
					ctx->eeprom[e->latch_addr] = e->latch_data;
				}
				e->write_ok++;
				e->dirty++;
				e->ever_dirty++;
				if (e->diag != NULL) {
					gbuc_diag_eeprom_commit(e->diag);
				}
				byte = (uint8_t)(byte & ~(EEPE | EEMPE));
				e->armed = 0u;
				ctx->eeardy = 1u;
				e->eardy++;
				if (e->diag != NULL) {
					gbuc_diag_eeprom_eardy(e->diag);
				}
				ctx->interrupt_pending = 1u;
			} else {
				/* Table 7-2: 26 368 calibrated RC cycles = 3.3 ms typ. EEPE stands
				 * in the byte for that long - it is the bit the guest polls - and
				 * EEMPE keeps its own four-cycle timeout. */
				e->writing = 1u;
				e->commit_cycle = ctx->cycles + e->delay;
			}
		} else {
			/* No EEMPE, or the window already timed out: "setting EEPE will have no
			 * effect". Both are strobes, so neither stays in the byte. */
			e->write_no++;
			byte = (uint8_t)(byte & ~(EEPE | EEMPE));
			if (e->diag != NULL) {
				gbuc_diag_eeprom_reject(e->diag);
			}
		}
	}

	if ((newv & EERE) != 0u) {
		if (e->writing != 0u) {
			/* "If a write operation is in progress, it is neither possible to read
			 * the EEPROM, nor to change the EEAR Register" (the EERE row). The byte
			 * stands, EERE included: the read was accepted by nobody. (EEAR is not
			 * locked by this model - only the read is refused.) */
			e->read_op++;
		} else {
			a = eear(ctx);
			if (a < GBUC_EEPROM_SIZE) {
				ctx->io[GBUC_IO_EEDR] = ctx->eeprom[a];   /* "the requested data is
				                                              * available immediately" */
			}
			byte = (uint8_t)(byte & ~EERE);   /* the strobe self-clears */
			e->read_op++;
			e->eardy++;
			ctx->eeardy = 1u;
			if (e->diag != NULL) {
				gbuc_diag_eeprom_eardy(e->diag);
			}
			ctx->interrupt_pending = 1u;
		}
	}

	ctx->io[GBUC_IO_EECR] = byte;

	/* EERIE, EEPM1/EEPM0 and bit 7 are the guest's own bits: the byte ctx.c
	 * stored stands. The mode bits (Table 7-1: erase-only / write-only) are
	 * counted by diag and not honoured - this model always does the atomic
	 * erase+write, the shape the 3.3 ms number of Table 7-2 is quoted for. */
#endif
}

/* ---------------------------------------------------------- EECR read hook */

static uint8_t eeprom_eecr_read(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	struct gbuc_eeprom *e = (struct gbuc_eeprom *)user;

	(void)addr;

	e->eecr_r++;

#if GBUC_EE_GOLDEN
	(void)cur;
	(void)ctx;
	return 0u;   /* EEPROM.cs:25 verbatim: "eeprom is alreadys ready to read and
	              * write", the constant 0 - it answers EERIE = 0 too, so a reader
	              * of EERIE sees the enable as always clear. */
#else
	gbuc_eeprom_flush(e, ctx);
	if ((cur & EEPE) != 0u) {
		e->busy_poll++;
		if (e->diag != NULL) {
			gbuc_diag_eeprom_busy(e->diag);
		}
	}
	return cur;   /* the live byte: self-clearing bits are cleared by the model,
	               * EERIE and the mode bits are the guest's own */
#endif
}

/* ---------------------------------------------------------- EEDR read hook */

#if GBUC_EE_GOLDEN
/* EEPROM.cs:28-35 verbatim: "yes, grab the address and data" - reading EEDR
 * answers EEPROM[EEAR] whatever the register byte holds, with no read strobe
 * involved. The hardware shape (the default side) has no hook here at all: the
 * EERE strobe loads the array byte INTO the register, and the reader sees the
 * register. */
static uint8_t eeprom_eedr_read(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	struct gbuc_eeprom *e = (struct gbuc_eeprom *)user;
	uint16_t a;

	(void)addr;
	(void)cur;

	e->read_op++;   /* diag counts the same touch with its own EEDR read hook (it is
	                 * registered first, this one answers last): no double count here */
	a = eear(ctx);
	return (a < GBUC_EEPROM_SIZE) ? ctx->eeprom[a] : 0xFFu;
}
#endif

/* ------------------------------------------------------------------ wiring */

void gbuc_eeprom_attach(struct gbuc_eeprom *e, struct gbuc_ctx *ctx,
	struct gbuc_diag *diag)
{
	if (e == NULL || ctx == NULL) {
		return;
	}

	e->diag = diag;
	e->ctx = ctx;
	e->writing = 0u;
	e->armed = 0u;
	e->commit_cycle = 0u;
	e->eempe_cycle = 0u;
	e->latch_addr = 0u;
	e->latch_data = 0u;
	e->delay = (uint64_t)GBUC_EE_DELAY;

	e->read_op = 0u;
	e->write_ok = 0u;
	e->write_no = 0u;
	e->busy_poll = 0u;
	e->eardy = 0u;
	e->held = 0u;
	e->eecr_r = 0u;
	e->eecr_w = 0u;
	/* The plan.md §6.6 persistence block is deliberately NOT reset here: attach runs
	 * on EVERY reset (src/board.c's models_attach), and a reset must not forget the
	 * file it is supposed to restore the array from — that is what "the high score
	 * survives reboot" (plan.md §9 M2) means. gbuc_eeprom_file_open() owns these
	 * fields. */

	/* EECR resets to 0x00 (Register Summary "Initial Value" row); the golden
	 * side's reset byte is its ClearRAM value, which is also 0x00. A plain
	 * store, like usart.c's UCSR0A seed: seeding must not fire the chain. */
	ctx->io[GBUC_IO_EECR] = 0u;

	gbuc_bus_attach_write(ctx, GBUC_IO_EECR, eeprom_eecr_write, e);
	gbuc_bus_attach_read (ctx, GBUC_IO_EECR, eeprom_eecr_read, e);
#if GBUC_EE_GOLDEN
	gbuc_bus_attach_read (ctx, GBUC_IO_EEDR, eeprom_eedr_read, e);
#endif
}

/* ================================================ plan.md §6.6 persistence
 *
 * NOT a Simbuino port: EEPROM.cs has no file at all — its array lives exactly as
 * long as the process. The authority for everything below is plan.md §6.6 alone
 * (turn #29): path `$SAVES_PATH/GBUC/<rom basename>.SAV` — the extension is the
 * legacy wiki's own convention for the loader's EEPROM dump, "<GAME NAME>.SAV"
 * (legacy.gamebuino.com/Memory, "How Game Switching Works"); renamed from `.eeprom`
 * 2026-11-29. "Create on first write", "0xFF-initialised if absent", flush "on retro_unload_context, on
 * retro_serialize, and every ~10 s of gameplay", "write via temp file + rename".
 * libc only (plan.md §8): fopen/fwrite/fclose/rename/remove/mkdir/strerror.
 */

static uint32_t ee_fnv1a(const uint8_t *p, size_t n)
{
	uint32_t h = 2166136261u;   /* FNV-1a 32-bit offset basis + prime */
	size_t i;

	for (i = 0u; i < n; i++) {
		h = (h ^ (uint32_t)p[i]) * 16777619u;
	}
	return h;
}

/* The one directory level above the file. plan.md §7 has launch.sh creating
 * $SAVES_PATH/GBUC; if that did not happen (host run, pak edited by hand), the
 * first save creates it and the retry is what makes the save land. */
static int ee_mkdir_for(const char *path)
{
	char dir[GBUC_EE_PATH_MAX];
	const char *slash = strrchr(path, '/');   /* the LAST separator: the file's directory */
	size_t n;

	if (slash == NULL || slash == path) {
		return -1;   /* no directory part (or the root, which exists) */
	}
	n = (size_t)(slash - path);
	if (n + 1u >= sizeof(dir)) {
		return -1;
	}
	memcpy(dir, path, n);
	dir[n] = '\0';
	if (mkdir(dir, 0775) == 0) {
		return 0;
	}
	return -1;   /* EEXIST included: the directory is there and fopen still failed */
}

size_t gbuc_eeprom_path(char *out, size_t n, const char *dir, const char *rom_path)
{
	const char *p = rom_path;
	const char *base = rom_path;
	char name[96];
	size_t kept = 0u;

	if (out == NULL || n == 0u) {
		return 0u;
	}
	out[0] = '\0';
	if (dir == NULL || dir[0] == '\0') {
		return 0u;   /* no save directory: the array is not persisted */
	}
	if (p == NULL || p[0] == '\0') {
		base = "game";
	} else {
		for (p = rom_path; *p != '\0'; p++) {
			if (*p == '/' || *p == '\\') {
				base = p + 1;   /* basename = everything after the LAST separator */
			}
		}
	}
	p = base;
	while (*p != '\0' && kept + 1u < sizeof(name)) {
		const char c = (*p >= 'a' && *p <= 'z') ? *p
			: ((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')
			   || *p == '_' || *p == '-' || *p == '.') ? *p : '_';

		if (c == '.' && kept == 0u) {
			p++;   /* no leading dots: ".hidden" and "../x.hex" cannot escape the dir */
			continue;
		}
		name[kept++] = c;
		p++;
	}
	name[kept] = '\0';
	while (kept > 0u && name[kept - 1u] == '.') {
		name[--kept] = '\0';   /* a trailing dot is not part of a name */
	}
	if (kept > 0u) {
		char *dot = strrchr(name, '.');

		if (dot != NULL && dot != name) {
			*dot = '\0';   /* "<rom basename>.SAV": drop the last extension only */
		}
	}
	if (name[0] == '\0') {
		snprintf(name, sizeof(name), "game");
	}
	snprintf(out, n, "%s/%s." GBUC_EE_EXT, dir, name);
	return strlen(out);
}

int gbuc_eeprom_file_open(struct gbuc_eeprom *e, struct gbuc_ctx *ctx,
	const char *dir, const char *rom_path)
{
	uint8_t buf[GBUC_EEPROM_SIZE + 1u];   /* +1 so a file longer than 1 KB is DETECTED */
	size_t got;
	FILE *f;

	if (e == NULL || ctx == NULL) {
		return -1;
	}

	e->ctx = ctx;
	e->last_flush_cycle = ctx->cycles;
	e->dirty = 0u;
	e->ever_dirty = 0u;
	e->load_ok = 0u;
	e->load_missing = 0u;
	e->load_reject = 0u;
	e->save_ok = 0u;
	e->save_fail = 0u;
	e->flush_tick = 0u;
	e->skip_clean = 0u;
	e->bytes_written = 0u;
	e->fingerprint = 0u;

	if (gbuc_eeprom_path(e->path, sizeof(e->path), dir, rom_path) == 0u) {
		e->path[0] = '\0';
		LOGW("eeprom: no save directory — the 1 KB array is NOT persisted (plan.md §6.6)");
		return -1;
	}

#if !GBUC_EE_FILE
	LOGI("eeprom: GBUC_EE_FILE=0 — no file is opened, read or written (path would be %s)",
		e->path);
	return 0;
#endif

	f = fopen(e->path, "rb");
	if (f == NULL) {
		e->load_missing++;
		LOGI("eeprom: no file at %s — the array keeps the reset fill (erased 0xFF)",
			e->path);
		return 0;
	}
	got = fread(buf, 1u, sizeof(buf), f);
	(void)fclose(f);
	if (got != GBUC_EEPROM_SIZE) {
		e->load_reject++;
		LOGW("eeprom: %s holds %u byte(s), want %u — refused, the array keeps the "
			"reset fill (plan.md §6.6)", e->path, (unsigned)got,
			(unsigned)GBUC_EEPROM_SIZE);
		return 0;
	}
	memcpy(ctx->eeprom, buf, GBUC_EEPROM_SIZE);
	e->load_ok++;
	e->fingerprint = ee_fnv1a(buf, GBUC_EEPROM_SIZE);
	LOGI("eeprom: loaded %u B from %s (fnv1a 0x%08X)", (unsigned)GBUC_EEPROM_SIZE,
		e->path, (unsigned)e->fingerprint);
	return 1;
}

/* plan2-port §4 P5: the save-state restore leg of the §6.6 persistence.
 *
 * The §6.11 payload carries the 1 KB array, so a restored machine's array is the
 * STATE's. The file on disk is the image of the moment the last flush ran, i.e. the
 * older fact, so the array is marked dirty and the next flush (unload / serialize /
 * the ~10 s tick) brings the file up to it. Reading the file here — what
 * gbuc_eeprom_file_open() does, and what plan.md §9 M2's survive-reboot path needs —
 * would replace the state the user just loaded, which is the opposite of §6.11. */
int gbuc_eeprom_file_sync(struct gbuc_eeprom *e, struct gbuc_ctx *ctx,
	const char *dir, const char *rom_path)
{
	if (e == NULL || ctx == NULL) {
		return -1;
	}

	e->ctx = ctx;
	e->last_flush_cycle = ctx->cycles;
	e->dirty = 0u;
	e->ever_dirty = 0u;
	e->load_ok = 0u;
	e->load_missing = 0u;
	e->load_reject = 0u;
	e->save_ok = 0u;
	e->save_fail = 0u;
	e->flush_tick = 0u;
	e->skip_clean = 0u;
	e->bytes_written = 0u;
	e->fingerprint = 0u;

	if (gbuc_eeprom_path(e->path, sizeof(e->path), dir, rom_path) == 0u) {
		e->path[0] = '\0';
		LOGW("eeprom: no save directory — a restored array is NOT persisted (plan.md §6.6)");
		return -1;
	}

#if !GBUC_EE_FILE
	LOGI("eeprom: GBUC_EE_FILE=0 — a state restore opens no file (path would be %s)",
		e->path);
	return 0;
#endif

	e->dirty = 1u;
	e->ever_dirty = 1u;
	e->fingerprint = ee_fnv1a(ctx->eeprom, GBUC_EEPROM_SIZE);
	LOGI("eeprom: state restore — the 1 KB array comes from the STATE (fnv1a 0x%08X); "
		"%s is dirty and saves on the next flush (plan.md §6.6/§6.11)",
		(unsigned)e->fingerprint, e->path);
	return 1;
}

int gbuc_eeprom_file_save(struct gbuc_eeprom *e)
{
	char tmp[GBUC_EE_PATH_MAX + 8u];
	FILE *f;

	if (e == NULL || e->ctx == NULL) {
		return -1;
	}
#if !GBUC_EE_FILE
	return 0;   /* knob 0: no file I/O at all, plan2-port §4 P2 unit 2's A/B side */
#endif
	if (e->path[0] == '\0') {
		return 0;   /* no target: no save directory */
	}
	if (e->ever_dirty == 0u || e->dirty == 0u) {
		e->skip_clean++;
		return 0;   /* plan.md §6.6: "Create on first write", then only on a change */
	}

	/* plan.md §6.6: "write via temp file + rename" — a save that dies half way
	 * leaves the previous file intact, which is the whole point of the temp name. */
	snprintf(tmp, sizeof(tmp), "%s.tmp", e->path);
	f = fopen(tmp, "wb");
	if (f == NULL && ee_mkdir_for(e->path) == 0) {
		f = fopen(tmp, "wb");
	}
	if (f == NULL) {
		e->save_fail++;
		LOGW("eeprom: cannot open %s for writing: %s", tmp, strerror(errno));
		return -1;
	}
	if (fwrite(e->ctx->eeprom, 1u, GBUC_EEPROM_SIZE, f) != GBUC_EEPROM_SIZE) {
		(void)fclose(f);
		(void)remove(tmp);
		e->save_fail++;
		LOGW("eeprom: short write to %s", tmp);
		return -1;
	}
	if (fclose(f) != 0) {
		(void)remove(tmp);
		e->save_fail++;
		LOGW("eeprom: close of %s failed: %s", tmp, strerror(errno));
		return -1;
	}
	if (rename(tmp, e->path) != 0) {
		(void)remove(tmp);
		e->save_fail++;
		LOGW("eeprom: rename(%s -> %s) failed: %s", tmp, e->path, strerror(errno));
		return -1;
	}

	e->save_ok++;
	e->bytes_written += (uint64_t)GBUC_EEPROM_SIZE;
	e->dirty = 0u;
	e->fingerprint = ee_fnv1a(e->ctx->eeprom, GBUC_EEPROM_SIZE);
	e->last_flush_cycle = e->ctx->cycles;
	LOGI("eeprom: saved %u B to %s (fnv1a 0x%08X, %llu write(s) since the last save)",
		(unsigned)GBUC_EEPROM_SIZE, e->path, (unsigned)e->fingerprint,
		(unsigned long long)e->ever_dirty);
	return 1;
}

int gbuc_eeprom_maybe_flush(struct gbuc_eeprom *e, struct gbuc_ctx *ctx)
{
	if (e == NULL || ctx == NULL) {
		return -1;
	}
	if (ctx->cycles < e->last_flush_cycle) {
		/* The machine clock went backwards: a reset. The file stays where it is,
		 * the ~10 s window starts over from this cycle. */
		e->last_flush_cycle = ctx->cycles;
		return 0;
	}
	if ((ctx->cycles - e->last_flush_cycle) < (uint64_t)GBUC_EE_FLUSH_CYCLES) {
		return 0;
	}
	e->flush_tick++;
	e->last_flush_cycle = ctx->cycles;   /* the tick is spent whether it wrote or not */
	return gbuc_eeprom_file_save(e);
}
