/* GBUC — Intel HEX loader test (plan.md §6.1; gate for §10, refusals for §9 M4)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Not a derived work of Simbuino except in one place: mk_record() is our C
 * translation of HexDecoder.cs's Packet() helper (MIT, Copyright (c) 2014-2015
 * Mark Feldman), used here to synthesise records with correct checksums.
 *
 * Usage: tests/ihex_test [games-dir]        (default: tests/games)
 *
 * stage 1  CRC32 self-test (published check value + streaming fold).
 * stage 2  the plan.md §10.4 corpus: every game loads, sane census, JMP reset
 *          vector, no warnings, reproducible CRC32.
 * stage 3  the §6.1 rules the corpus cannot exercise: record types 02/03/04/05,
 *          boot-region drop (>= 0x7800), bytes outside the 32 KB window, blank
 *          reset vector, non-JMP reset vector, EOF handling, CRLF.
 * stage 4  refusals (§9 M4: report, never crash): malformed lines, non-hex,
 *          odd length, too short, byte-count mismatch, bad checksum, truncation,
 *          no data at all.
 * Exit code: 0 = all good, 1 = any failure.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/ihex.h"

static int g_fails;
static int g_checks;

#define CHECK(cond, msg) do {                                                   \
	g_checks++;                                                                \
	if (!(cond)) {                                                             \
		g_fails++;                                                          \
		printf("  FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__);        \
	}                                                                        \
} while (0)

/* ------------------------------------------------------------- record builder */

/* C translation of Simbuino HexDecoder.cs Packet(RecordType, address, data):
 * emits ":" + count + 4-digit address + type + data + checksum + '\n' + NUL.
 * Returns the line length, or -1 if the buffer is too small. */
static int mk_record(char *dst, size_t cap, unsigned type, uint16_t addr,
	const uint8_t *data, unsigned n)
{
	char line[600];
	uint8_t bytes[260];
	unsigned i, sum = 0;
	int len;

	if (n > 255)
		return -1;
	bytes[0] = (uint8_t)n;
	bytes[1] = (uint8_t)(addr >> 8);
	bytes[2] = (uint8_t)(addr & 0xFFu);
	bytes[3] = (uint8_t)type;
	for (i = 0; i < n; i++)
		bytes[4 + i] = data[i];
	for (i = 0; i < n + 4; i++)
		sum += bytes[i];
	bytes[n + 4] = (uint8_t)((0x100u - (sum & 0xFFu)) & 0xFFu);

	len = sprintf(line, ":%02X%04X%02X", n, (unsigned)addr, type);
	for (i = 0; i < n; i++)
		len += sprintf(line + len, "%02X", data[i]);
	len += sprintf(line + len, "%02X\n", bytes[n + 4]);
	if ((size_t)len >= cap)
		return -1;
	memcpy(dst, line, (size_t)len + 1u);
	return len;
}

static void eof_record(char *dst)
{
	mk_record(dst, 32, GBUC_IHEX_EOF, 0, NULL, 0);
}

/* Concatenate pre-built lines into a text buffer; returns the total length. */
static size_t join(char *out, size_t cap, const char *const *lines, size_t nlines)
{
	size_t pos = 0, i;

	for (i = 0; i < nlines; i++) {
		size_t l = strlen(lines[i]);

		if (pos + l >= cap)
			break;
		memcpy(out + pos, lines[i], l);
		pos += l;
	}
	out[pos] = '\0';
	return pos;
}

/* ------------------------------------------------------------------- helpers */

struct load {
	uint8_t flash[GBUC_FLASH_SIZE];
	struct ihex_stats st;
	int rc;
};

static void run(struct load *l, const char *text, size_t len)
{
	memset(l, 0, sizeof(*l));
	l->rc = ihex_load(text, len, l->flash, GBUC_FLASH_SIZE, &l->st);
}

static int has(const char *hay, const char *needle)
{
	return strstr(hay, needle) != NULL;
}

static void expect_ok(struct load *l, const char *name, const char *text, size_t len)
{
	run(l, text, len);
	CHECK(l->rc == 0, name);
	CHECK(l->st.error[0] == '\0', name);
	if (l->rc != 0)
		printf("    %s -> error: %s\n", name, l->st.error);
}

static void expect_err(struct load *l, const char *name, const char *text,
	size_t len, const char *why)
{
	run(l, text, len);
	CHECK(l->rc == -1, name);
	CHECK(l->st.error[0] && has(l->st.error, why), name);
	printf("    %s -> %s\n", name, l->st.error);
}

/* --------------------------------------------------------------- stage 1: CRC */

static void stage_crc(void)
{
	static const uint8_t probe[9] = { '1','2','3','4','5','6','7','8','9' };
	uint32_t fold;

	printf("== stage 1: CRC32 (plan.md §6.1 loader, §6.11 state header)\n");
	CHECK(gbuc_crc32(probe, sizeof(probe)) == 0xCBF43926u,
		"CRC32 check value of \"123456789\" is 0xCBF43926");
	fold = gbuc_crc32_finish(gbuc_crc32_update(
		gbuc_crc32_update(GBUC_CRC32_INIT, probe, 4), probe + 4, 5));
	CHECK(fold == gbuc_crc32(probe, sizeof(probe)),
		"CRC32 streaming fold equals the one-shot form");
	CHECK(gbuc_crc32((const uint8_t *)"", 0) == 0u, "CRC32 of an empty buffer is 0");
}

/* ------------------------------------------------------------- stage 2: corpus */

/* plan.md §10.4 corpus, minus one turn #14 title that is out of it (2026-11-21,
 * user): it is not a working app, so it is no gate subject and no sample ROM. */
static const char *const g_games[] = {
	"blocks.hex", "a2k.hex", "braverats.ino.hex",
	"moumou.ino.hex", "sndfx.ino.hex"
};
#define GBUC_GAMES ((int)(sizeof(g_games) / sizeof(g_games[0])))

static char *read_file(const char *path, size_t *out_len)
{
	FILE *f = fopen(path, "rb");
	long sz;
	char *buf;
	size_t got;

	if (!f)
		return NULL;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return NULL;
	}
	sz = ftell(f);
	if (sz <= 0) {
		fclose(f);
		return NULL;
	}
	rewind(f);
	buf = malloc((size_t)sz + 1u);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	got = fread(buf, 1, (size_t)sz, f);
	fclose(f);
	buf[got] = '\0';
	*out_len = got;
	return buf;
}

static void stage_corpus(const char *dir)
{
	struct load a, b;
	char path[512];
	size_t i;

	printf("== stage 2: corpus %s (plan.md §10.4)\n", dir);
	printf("  game                 lines  recs  bytes      min      max    "
		"  size   crc32\n");
	for (i = 0; i < GBUC_GAMES; i++) {
		char *text;
		size_t len = 0;

		snprintf(path, sizeof(path), "%s/%s", dir, g_games[i]);
		text = read_file(path, &len);
		if (!text) {
			g_fails++;
			g_checks++;
			printf("  FAIL: corpus game readable: %s\n", path);
			continue;
		}
		run(&a, text, len);
		run(&b, text, len);       /* determinism: same input, same image */

		if (a.rc != 0) {
			g_fails++;
			g_checks++;
			printf("  LOADER ERROR %-18s %s\n", g_games[i], a.st.error);
			free(text);
			continue;
		}
		printf("  %-20s %5u %5u %7u 0x%04X 0x%04X %7u 0x%08X\n", g_games[i],
			(unsigned)a.st.lines, (unsigned)a.st.data_records,
			(unsigned)a.st.bytes_written, (unsigned)a.st.min_addr,
			(unsigned)a.st.max_addr, (unsigned)a.st.size, a.st.crc32);

		CHECK(a.st.bytes_written == a.st.size, g_games[i]);
		CHECK(a.st.min_addr == 0, g_games[i]);
		CHECK(a.st.max_addr < GBUC_BOOT_REGION, g_games[i]);
		CHECK(a.st.bytes_dropped_boot == 0, g_games[i]);
		CHECK(a.st.bytes_dropped_far == 0, g_games[i]);
		CHECK(a.st.ignored_records == 0, g_games[i]);
		CHECK(a.st.lines_after_eof == 0, g_games[i]);
		CHECK(a.st.warning[0] == '\0', g_games[i]);
		if (a.st.warning[0])
			printf("    warning: %s\n", a.st.warning);
		CHECK(a.flash[0] == 0x0Cu && a.flash[1] == 0x94u,
			"reset vector is a JMP long (0C 94)");
		CHECK(a.flash[2] != 0xFFu && a.flash[3] != 0xFFu,
			"reset vector word at 0x0002 is loaded");
		CHECK(a.st.crc32 == b.st.crc32 && a.st.size == b.st.size,
			"loader is deterministic over the same .hex");
		CHECK(a.st.crc32 != 0u, "non-zero CRC32");
		free(text);
	}
}

/* ------------------------------------------------------------- stage 3: cases */

static void stage_records(void)
{
	char text[4096];
	char l0[80], l1[80], l2[80], l3[80], l4[80], l5[80];
	const char *lines[8];
	uint8_t jmpv[4] = { 0x0C, 0x94, 0x73, 0x02 };
	uint8_t seg[2]  = { 0x04, 0x00 };     /* segment 0x0400 -> base 0x4000 */
	uint8_t zero[2] = { 0x00, 0x00 };     /* linear base 0                  */
	uint8_t far[2]  = { 0x00, 0x01 };     /* linear base 0x10000 (off image) */
	uint8_t junk[4] = { 0xDE, 0xAD, 0xBE, 0xEF };
	struct load L;
	size_t n;
	unsigned i;

	printf("== stage 3: record types and the flash window (plan.md §6.1)\n");

	/* extended segment (02) then extended linear (04): base handling */
	mk_record(l0, sizeof(l0), GBUC_IHEX_DATA, 0x0000, jmpv, 4);
	mk_record(l1, sizeof(l1), GBUC_IHEX_EXT_SEG_ADDR, 0, seg, 2);
	mk_record(l2, sizeof(l2), GBUC_IHEX_DATA, 0x0000, jmpv, 4);
	mk_record(l3, sizeof(l3), GBUC_IHEX_EXT_LIN_ADDR, 0, zero, 2);
	mk_record(l4, sizeof(l4), GBUC_IHEX_DATA, 0x0010, jmpv, 4);
	eof_record(l5);
	lines[0] = l0; lines[1] = l1; lines[2] = l2;
	lines[3] = l3; lines[4] = l4; lines[5] = l5;
	n = join(text, sizeof(text), lines, 6);
	expect_ok(&L, "extended segment (02) + extended linear (04) load", text, n);
	CHECK(L.st.ext_seg_records == 1, "one extended segment record counted");
	CHECK(L.st.ext_lin_records == 1, "one extended linear record counted");
	CHECK(L.st.data_records == 3, "three data records counted");
	CHECK(L.st.bytes_written == 12, "twelve bytes loaded");
	CHECK(L.flash[0x4000] == 0x0Cu && L.flash[0x4003] == 0x02u,
		"segment base 0x0400 << 4 = 0x4000 applied");
	CHECK(L.flash[0x0010] == 0x0Cu, "linear base 0 applied to the next record");
	CHECK(L.flash[0x0004] == 0xFFu, "gap between records stays 0xFF (plan.md §6.1)");
	CHECK(L.st.warning[0] != '\0', "extended addresses are reported as a warning");
	printf("    warning: %s\n", L.st.warning);

	/* start linear (05) recorded, start segment (03) ignored */
	mk_record(l0, sizeof(l0), GBUC_IHEX_DATA, 0x0000, jmpv, 4);
	mk_record(l1, sizeof(l1), GBUC_IHEX_START_LIN_ADDR, 0, jmpv, 4);
	mk_record(l2, sizeof(l2), GBUC_IHEX_START_SEG_ADDR, 0, jmpv, 4);
	eof_record(l3);
	lines[0] = l0; lines[1] = l1; lines[2] = l2; lines[3] = l3;
	n = join(text, sizeof(text), lines, 4);
	expect_ok(&L, "start linear (05) + start segment (03) accepted", text, n);
	CHECK(L.st.start_lin_records == 1, "start linear counted");
	CHECK(L.st.have_start_linear == 1, "start linear value recorded");
	CHECK(L.st.start_linear == 0x0C947302u,
		"start linear value is the record data, most significant byte first (Intel spec)");
	CHECK(L.st.ignored_records == 1, "start segment record ignored");
	CHECK(L.st.warning[0] != '\0', "start linear reports a warning");
	printf("    warning: %s\n", L.st.warning);

	/* boot region (>= 0x7800) dropped, not loaded (plan.md §6.1) */
	mk_record(l0, sizeof(l0), GBUC_IHEX_DATA, 0x0000, jmpv, 4);
	mk_record(l1, sizeof(l1), GBUC_IHEX_DATA, 0x7800, junk, 4);
	eof_record(l2);
	lines[0] = l0; lines[1] = l1; lines[2] = l2;
	n = join(text, sizeof(text), lines, 3);
	expect_ok(&L, "a bootloader-region record does not fail the load", text, n);
	CHECK(L.st.bytes_dropped_boot == 4, "4 bytes dropped in the boot region");
	CHECK(L.st.bytes_written == 4, "only the application bytes loaded");
	CHECK(L.st.max_addr == 3, "max address ignores the dropped record");
	CHECK(has(L.st.warning, "bootloader"), "warning names the bootloader");
	for (i = 0; i < 4; i++)
		CHECK(L.flash[GBUC_BOOT_REGION + i] == 0xFFu, "boot region left 0xFF");
	printf("    warning: %s\n", L.st.warning);

	/* keep_boot is an INPUT flag: the boot section loads only when the caller set it in
	 * the stats struct BEFORE the call (plan.md §12 OD-10 - the user's LOADER file is
	 * why the flag exists). ihex_load keeps its own census, so a version that read the
	 * flag only from its zeroed local struct silently dropped the boot section and left
	 * word 0x3FFE erased even with the file loaded: these lines are that measurement. */
	{
		static const uint8_t vec[4] = { 0x1A, 0xCD, 0x08, 0x95 };
		uint8_t f[GBUC_FLASH_SIZE];
		struct ihex_stats st;
		int rc;

		memset(f, 0xFF, sizeof(f));
		memset(&st, 0, sizeof(st));
		st.keep_boot = 1;
		mk_record(l1, sizeof(l1), GBUC_IHEX_DATA, 0x7FFC, vec, 4);
		lines[0] = l0; lines[1] = l1; lines[2] = l2;
		n = join(text, sizeof(text), lines, 3);
		rc = ihex_load(text, n, f, sizeof(f), &st);
		CHECK(rc == 0, "keep_boot: a boot-region record loads without failing");
		CHECK(st.keep_boot == 1, "keep_boot survives ihex_load's own census reset");
		CHECK(st.bytes_kept_boot == 4, "keep_boot: the 4 boot-section bytes are kept");
		CHECK(st.bytes_dropped_boot == 0, "keep_boot: nothing is dropped");
		CHECK(f[0x7FFC] == 0x1Au && f[0x7FFD] == 0xCDu,
			"keep_boot: the LOADER vector bytes (word 0x3FFE) are in the image");
		CHECK(st.bytes_written == 4 && st.max_addr == 3,
			"the identity census (bytes_written/max_addr) stays app-only");
		printf("    keep_boot: kept=%u dropped=%u vec=%02X %02X\n",
			(unsigned)st.bytes_kept_boot, (unsigned)st.bytes_dropped_boot,
			f[0x7FFC], f[0x7FFD]);
	}

	/* data above the flash window (an EEPROM .hex-style export) */
	mk_record(l0, sizeof(l0), GBUC_IHEX_EXT_LIN_ADDR, 0, far, 2);
	mk_record(l1, sizeof(l1), GBUC_IHEX_DATA, 0x0000, junk, 4);
	eof_record(l2);
	lines[0] = l0; lines[1] = l1; lines[2] = l2;
	n = join(text, sizeof(text), lines, 3);
	expect_err(&L, "data only above the flash window is refused", text, n, "outside");
	CHECK(L.st.bytes_dropped_far == 4, "4 out-of-window bytes counted");

	/* blank reset vector */
	mk_record(l0, sizeof(l0), GBUC_IHEX_DATA, 0x0100, jmpv, 4);
	eof_record(l1);
	lines[0] = l0; lines[1] = l1;
	n = join(text, sizeof(text), lines, 2);
	expect_err(&L, "blank reset vector is refused", text, n, "reset vector");

	/* reset vector present but not a JMP long: warn, load */
	mk_record(l0, sizeof(l0), GBUC_IHEX_DATA, 0x0000, junk, 4);
	eof_record(l1);
	lines[0] = l0; lines[1] = l1;
	n = join(text, sizeof(text), lines, 2);
	expect_ok(&L, "a non-JMP reset vector warns but loads", text, n);
	CHECK(has(L.st.warning, "JMP"), "non-JMP reset vector warning");
	printf("    warning: %s\n", L.st.warning);

	/* trailing records after the EOF record are ignored */
	mk_record(l0, sizeof(l0), GBUC_IHEX_DATA, 0x0000, jmpv, 4);
	eof_record(l1);
	mk_record(l2, sizeof(l2), GBUC_IHEX_DATA, 0x0000, junk, 4);
	lines[0] = l0; lines[1] = l1; lines[2] = l2;
	n = join(text, sizeof(text), lines, 3);
	expect_ok(&L, "records after the EOF record are ignored", text, n);
	CHECK(L.st.lines_after_eof == 1, "trailing line after EOF counted");
	CHECK(L.st.bytes_written == 4, "trailing record did not load");

	/* CRLF endings, last line unterminated */
	{
		char e[64];
		size_t pos = 0;

		mk_record(l0, sizeof(l0), GBUC_IHEX_DATA, 0x0000, jmpv, 4);
		eof_record(e);
		e[strlen(e) - 1u] = '\0';                  /* drop the '\n' */
		strcat(e, "\r\n");                         /* CRLF, no final newline */
		memcpy(text + pos, l0, strlen(l0)); pos += strlen(l0);
		memcpy(text + pos, e, strlen(e)); pos += strlen(e);
		text[pos] = '\0';
		expect_ok(&L, "CRLF endings and an unterminated last line", text, pos);
		CHECK(L.st.bytes_written == 4, "CRLF file loaded its data record");
	}
}

/* ---------------------------------------------------------- stage 4: refusals */

static void stage_refusals(void)
{
	static const char *no_colon[] = { "100000000C94730224\n" };
	static const char *non_hex[]  = { ":100000000C9473022Z\n" };
	static const char *odd_len[]  = { ":100000000C94730224F\n" };
	static const char *short_ln[] = { ":0000\n" };
	static const char *bad_cnt[]  = { ":100000000C94730224FF\n" };
	static const char *no_eof[]   = { ":040000000C947302E7\n" };
	static const char *blank[]    = { "\n\n   \n" };
	char text[4096];
	char good[80];
	uint8_t jmpv[4] = { 0x0C, 0x94, 0x73, 0x02 };
	struct load L;
	size_t n;

	printf("== stage 4: refusals (plan.md §6.1, §9 M4: report, never crash)\n");

	n = join(text, sizeof(text), no_colon, 1);
	expect_err(&L, "line without a leading colon", text, n, "colon");

	n = join(text, sizeof(text), non_hex, 1);
	expect_err(&L, "non-hex character in record", text, n, "non-hex");

	n = join(text, sizeof(text), odd_len, 1);
	expect_err(&L, "odd-length line", text, n, "malformed");

	n = join(text, sizeof(text), short_ln, 1);
	expect_err(&L, "too-short line", text, n, "malformed");

	n = join(text, sizeof(text), bad_cnt, 1);
	expect_err(&L, "byte count / data length mismatch", text, n, "byte count");

	/* valid layout, deliberately broken checksum byte */
	mk_record(good, sizeof(good), GBUC_IHEX_DATA, 0x0000, jmpv, 4);
	memcpy(text, good, strlen(good) + 1);
	n = strlen(good);
	text[n - 3] = (char)(text[n - 3] ^ 1);       /* flip one crc hex digit */
	expect_err(&L, "record checksum is wrong", text, n, "checksum");

	n = join(text, sizeof(text), no_eof, 1);
	expect_err(&L, "truncated file: no EOF record", text, n, "end-of-file");

	n = join(text, sizeof(text), blank, 1);
	expect_err(&L, "content with no records at all", text, n, "end-of-file");

	/* NULL / zero-length content (libretro hands us data + size) */
	run(&L, NULL, 0);
	CHECK(L.rc == -1 && has(L.st.error, "no .hex data"), "NULL content refused");
	printf("    %s\n", L.st.error);
	run(&L, text, 0);
	CHECK(L.rc == -1 && has(L.st.error, "no .hex data"), "zero-length content refused");
}

int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : "tests/games";

	printf("gbuc ihex loader test (plan.md §6.1)\n");
	stage_crc();
	stage_records();
	stage_refusals();
	stage_corpus(dir);

	printf("\n%d checks, %d failures\n", g_checks, g_fails);
	return g_fails ? 1 : 0;
}
