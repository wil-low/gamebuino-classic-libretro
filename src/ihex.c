/* GBUC — Intel HEX loader (plan.md §6.1)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A): record model, record-type set,
 * data packing and the checksum rule come from Myndale/Simbuino's
 * Simbuino.Emulator/HexDecoder.cs + RecordType.cs (MIT, Copyright (c) 2014-2015
 * Mark Feldman). This C11 is our own translation, not a copy:
 *   - Simbuino decodes via LINQ/string helpers and signals failures by throwing;
 *     this walks the buffer and returns an error string the frontend can show.
 *   - Simbuino throws NotSupportedException on record types 02/03/04/05; we
 *     implement 02/04 (extended addresses), record 05, and ignore 03, because
 *     arduino/avrdude exports emit them.
 *   - Simbuino writes straight into the global flash array; this fills a
 *     caller-owned array and reports a census (plan.md §6.1 warnings).
 * No GPL-licensed source is linked, included or translated (plan.md §4).
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ihex.h"

#define IH_MAX_DATA 255      /* Intel HEX data records carry at most 255 bytes */
#define IH_MIN_LEN   10      /* ":" + count + addr + type + crc, empty record  */

/* --------------------------------------------------------------- CRC32 (§6.1) */

uint32_t gbuc_crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
	size_t i;
	unsigned b;

	for (i = 0; i < len; i++) {
		crc ^= (uint32_t)data[i];
		for (b = 0; b < 8; b++)
			crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
	}
	return crc;
}

uint32_t gbuc_crc32_finish(uint32_t crc)
{
	return crc ^ 0xFFFFFFFFu;
}

uint32_t gbuc_crc32(const uint8_t *data, size_t len)
{
	return gbuc_crc32_finish(gbuc_crc32_update(GBUC_CRC32_INIT, data, len));
}

/* --------------------------------------------------------------- diagnostics */

static void ih_err(struct ihex_stats *st, uint32_t line_no, const char *what)
{
	if (st->error[0] == '\0')
		snprintf(st->error, sizeof(st->error),
			"line %u: %s", line_no, what);
}

static void ih_warn(struct ihex_stats *st, const char *fmt, ...)
	__attribute__((format(printf, 2, 3)));

static void ih_warn(struct ihex_stats *st, const char *fmt, ...)
{
	va_list ap;

	if (st->warning[0] != '\0')
		return;                      /* report the first warning only */
	va_start(ap, fmt);
	vsnprintf(st->warning, sizeof(st->warning), fmt, ap);
	va_end(ap);
}

/* ------------------------------------------------------------------ decoding */

static int nibble(int c, unsigned *out)
{
	if (c >= '0' && c <= '9') { *out = (unsigned)(c - '0'); return 1; }
	if (c >= 'A' && c <= 'F') { *out = (unsigned)(c - 'A') + 10u; return 1; }
	if (c >= 'a' && c <= 'f') { *out = (unsigned)(c - 'a') + 10u; return 1; }
	return 0;
}

/* One record line, whitespace-stripped, s[0] == ':', n >= IH_MIN_LEN. */
static int parse_line(const char *s, size_t n, struct ihex_stats *st,
	uint32_t line_no, uint8_t *out_count, uint16_t *out_offset,
	uint8_t *out_type, uint8_t *out_data)
{
	size_t nbytes, i;
	unsigned hi, lo;
	uint8_t bytes[IH_MAX_DATA + 5];
	uint8_t count;
	unsigned sum = 0;

	nbytes = (n - 1) / 2;
	if (s[0] != ':') {
		ih_err(st, line_no, "record does not start with a colon");
		return -1;
	}
	if (n < IH_MIN_LEN || (n - 1) % 2 != 0) {
		ih_err(st, line_no, "line is malformed (odd length or too short)");
		return -1;
	}
	if (nbytes > IH_MAX_DATA + 5) {
		ih_err(st, line_no, "line declares more bytes than an Intel HEX record holds");
		return -1;
	}
	for (i = 0; i < nbytes; i++) {
		if (!nibble(s[1 + i * 2], &hi) || !nibble(s[2 + i * 2], &lo)) {
			ih_err(st, line_no, "non-hex character in record");
			return -1;
		}
		bytes[i] = (uint8_t)((hi << 4) | lo);
	}

	count = bytes[0];
	if (nbytes != (size_t)count + 5u) {
		ih_err(st, line_no, "byte count does not match the data length");
		return -1;
	}
	for (i = 0; i < nbytes; i++)
		sum += bytes[i];
	if ((sum & 0xFFu) != 0u) {
		ih_err(st, line_no, "record checksum is wrong");
		return -1;
	}

	*out_count = count;
	*out_offset = (uint16_t)((uint16_t)bytes[1] * 256u + (uint16_t)bytes[2]);
	*out_type = bytes[3];
	if (count)
		memcpy(out_data, &bytes[4], count);
	return 0;
}

/* Reset vector sanity, plan.md §6.1. The instruction word at 0x0000 is stored
 * little-endian, so word = flash[0] | flash[1] << 8. On the ATmega328P (16K words
 * of flash) the reset vector is a long JMP k, opcode 1001 0100 kkkk kkkk
 * (0x9400..0x97FF); a relative RJMP, 1100 0000 kkkk kkkk (0xC000..0xCFFF), reaches
 * only +/-2048 words and cannot cover 16K words, so it is unusual here. Both are
 * accepted; anything else warns. Warn, never fail: an unusual reset word is odd,
 * not proof of a non-game. (ATmega328P instruction set, vendor/simbuino/reference/.) */
static void check_reset_vector(const uint8_t *flash, struct ihex_stats *st)
{
	unsigned word = (unsigned)flash[0] | ((unsigned)flash[1] << 8);

	if (flash[0] == 0xFFu || flash[1] == 0xFFu ||
	    flash[2] == 0xFFu || flash[3] == 0xFFu) {
		snprintf(st->error, sizeof(st->error),
			"not a Gamebuino game .hex: reset vector at 0x0000/0x0002 is blank (0xFF)");
		return;
	}
	if ((word & 0xF000u) != 0x9000u && (word & 0xF000u) != 0xC000u)
		ih_warn(st, "reset vector at 0x0000 is not a JMP/RJMP (word 0x%04X %02X %02X)",
			word, flash[2], flash[3]);
}

int ihex_load(const char *text, size_t len, uint8_t *flash, size_t flash_size,
	struct ihex_stats *out)
{
	struct ihex_stats st;
	uint8_t data[IH_MAX_DATA];
	uint32_t base = 0;              /* extended segment / linear address base */
	size_t pos = 0;
	uint32_t line_no = 0;

	/* Every failure path publishes the partial census + error text to the caller. */
#define IH_FAIL() do { if (out) *out = st; return -1; } while (0)

	memset(&st, 0, sizeof(st));
	/* keep_boot is an INPUT flag (plan.md §12 OD-10): the caller sets it in *out BEFORE
	 * the call and ihex_load seeds its local census with it. Measured 2026-11-28, the
	 * first version set it on the caller's struct only, so the boot section was silently
	 * dropped and a loaded gamebuino_boot.hex left word 0x3FFE erased (18496 of the
	 * file's 20472 non-0xFF bytes overlaid). tests/ihex_test stage: keep_boot 0 vs 1. */
	if (out)
		st.keep_boot = out->keep_boot;
	if (!text || !flash || !flash_size || len == 0) {
		snprintf(st.error, sizeof(st.error), "no .hex data to load");
		if (out)
			*out = st;
		return -1;
	}

	memset(flash, 0xFF, flash_size);      /* gaps are 0xFF (plan.md §6.1) */
	if (flash_size != GBUC_FLASH_SIZE)
		ih_warn(&st, "flash window is %u bytes, not the ATmega328P 32768",
			(unsigned)flash_size);

	while (pos < len) {
		const char *s;
		size_t n;
		unsigned i;
		uint8_t count, type;
		uint16_t offset;

		/* Split one line: '\n' terminated, CRLF and trailing blanks stripped. */
		s = text + pos;
		n = 0;
		while (pos + n < len && text[pos + n] != '\n')
			n++;
		pos += n;
		if (pos < len)
			pos++;                          /* consume the '\n' */
		while (n && (s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t' ||
			       s[n - 1] == '\0'))
			n--;
		line_no++;
		if (n == 0)
			continue;                       /* blank line: ignore */
		st.lines++;

		if (st.have_eof) {
			st.lines_after_eof++;           /* trailing junk after EOF */
			continue;
		}

		if (parse_line(s, n, &st, line_no, &count, &offset, &type, data) != 0)
			IH_FAIL();

		switch (type) {
		case GBUC_IHEX_DATA:
			st.data_records++;
			for (i = 0; i < (unsigned)count; i++) {
				uint32_t addr = base + (uint32_t)offset + (uint32_t)i;

				if (addr >= flash_size) {
					st.bytes_dropped_far++;
					continue;
				}
				if (addr >= GBUC_BOOT_REGION) {
					/* The ATmega328P boot section: an Arduino export appends the
					 * Gamebuino/Uno bootloader here. Default keeps the §2 v1 contract
					 * (skip it); ihex_stats.keep_boot = 1 (plan.md §12 OD-10) loads those
					 * bytes, because the library's load_game() icalls flash word 0x3FFE
					 * (byte 0x7FFC) inside this section. The identity census
					 * (min/max/size/crc32) deliberately stays app-only, so a
					 * with-bootloader export keeps the same ROM identity as the plain
					 * .hex (§6.11 header, the .eeprom/.SAV names). */
					if (st.keep_boot) {
						flash[addr] = data[i];
						if (!st.have_boot)
							st.boot_min_addr = addr;
						st.boot_max_addr = addr;
						st.have_boot = 1;
						st.bytes_kept_boot++;
						continue;
					}
					st.bytes_dropped_boot++;
					if (st.bytes_dropped_boot == 1)
						ih_warn(&st, "dropped the bootloader image at 0x%04X "
							"(GBUC does not emulate a bootloader)",
							(unsigned)(base + offset));
					continue;
				}
				flash[addr] = data[i];
				if (st.bytes_written == 0)
					st.min_addr = addr;
				st.max_addr = addr;
				st.bytes_written++;
			}
			break;

		case GBUC_IHEX_EOF:
			st.have_eof = 1;
			break;

		case GBUC_IHEX_EXT_SEG_ADDR:
			if (count != 2) {
				ih_err(&st, line_no,
					"extended segment address record must hold 2 bytes");
				IH_FAIL();
			}
			base = ((uint32_t)data[0] << 8u | (uint32_t)data[1]) << 4u;
			st.ext_seg_records++;
			ih_warn(&st, "extended segment address record: base is 0x%X",
				(unsigned)base);
			break;

		case GBUC_IHEX_START_SEG_ADDR:
			st.ignored_records++;             /* type 03: not our entry point */
			break;

		case GBUC_IHEX_EXT_LIN_ADDR:
			if (count != 2) {
				ih_err(&st, line_no,
					"extended linear address record must hold 2 bytes");
				IH_FAIL();
			}
			base = ((uint32_t)data[0] << 8u | (uint32_t)data[1]) << 16u;
			st.ext_lin_records++;
			ih_warn(&st, "extended linear address record: base is 0x%X",
				(unsigned)base);
			break;

		case GBUC_IHEX_START_LIN_ADDR:
			if (count != 4) {
				ih_err(&st, line_no,
					"start linear address record must hold 4 bytes");
				IH_FAIL();
			}
			st.start_linear = (uint32_t)data[0] << 24u | (uint32_t)data[1] << 16u |
				(uint32_t)data[2] << 8u | (uint32_t)data[3];
			st.have_start_linear = 1;
			st.start_lin_records++;
			ih_warn(&st, "start linear address 0x%X recorded and ignored "
				"(GBUC starts at the reset vector)", (unsigned)st.start_linear);
			break;

		default:
			ih_err(&st, line_no, "unrecognised record type");
			IH_FAIL();
		}
	}

	if (!st.have_eof) {
		snprintf(st.error, sizeof(st.error),
			"truncated .hex: no end-of-file record (:00000001FF)");
		IH_FAIL();
	}
	if (st.bytes_written == 0) {
		if (st.bytes_dropped_far)
			snprintf(st.error, sizeof(st.error),
				"not a Gamebuino game .hex: %u data bytes outside the %u byte "
				"flash window (an .eeprom export?)",
				(unsigned)st.bytes_dropped_far, (unsigned)flash_size);
		else
			snprintf(st.error, sizeof(st.error),
				"not a Gamebuino game .hex: no data records to load");
		IH_FAIL();
	}
	if (st.error[0] == '\0')
		check_reset_vector(flash, &st);
	if (st.error[0] != '\0')
		IH_FAIL();

	st.size = st.max_addr + 1u;
	st.crc32 = gbuc_crc32(flash, (size_t)st.max_addr + 1u);
	if (out)
		*out = st;
#undef IH_FAIL
	return 0;
}
