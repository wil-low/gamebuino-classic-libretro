/* GBUC — Intel HEX loader (plan.md §6.1)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A): the record model, the record-type
 * set, the data-record packing into the (word-addressed) flash image and the
 * checksum rule follow Myndale/Simbuino's Simbuino.Emulator/HexDecoder.cs +
 * RecordType.cs (MIT, Copyright (c) 2014-2015 Mark Feldman). The C11 here is our
 * own translation: Simbuino's LINQ/string decoding and its C# exception throwing
 * are replaced by a buffer walk, counters and a returned error string, and it
 * accepts the extended-address records Simbuino throws NotSupportedException on.
 * No GPL source is involved (plan.md §4).
 *
 * Contract with the rest of the core:
 *   - the caller owns the flash array; ihex.c only fills it (ctx.c takes
 *     ownership of flash[] at plan.md §6.2; until then libretro.c owns it)
 *   - gaps are filled with 0xFF (plan.md §6.1)
 *   - bytes in the ATmega328P boot section (>= 0x7800) are loaded only when the
 *     caller asks for it (ihex_stats.keep_boot, plan.md §12 OD-10). keep_boot is an INPUT:
 *     set it in the stats struct BEFORE the call - ihex_load seeds its local census from
 *     out->keep_boot and then fills the rest of the struct. An Arduino
 *     export appends the Gamebuino/Uno bootloader there, and a plain game .hex
 *     leaves it erased. Default (keep_boot = 0) keeps the §2 v1 contract: skip it.
 *     The identity census (min/max/size/crc32) ALWAYS covers the app region only,
 *     so a with-bootloader export and a plain .hex of the same game keep the same
 *     ROM identity (the save-state header §6.11 and the .SAV/.eeprom names).
 *   - CRC32 of the loaded image + its size feed the save-state header (§6.11)
 */
#ifndef GBUC_IHEX_H
#define GBUC_IHEX_H

#include <stddef.h>
#include <stdint.h>

/* ATmega328P: 32 KB flash, 2 KB boot section at the top of it (plan.md §2). */
#define GBUC_FLASH_SIZE   32768u
#define GBUC_BOOT_SIZE     2048u
#define GBUC_BOOT_REGION (GBUC_FLASH_SIZE - GBUC_BOOT_SIZE)   /* 0x7800 */

/* Intel HEX record types (Intel HEX object file spec; same values as
 * Simbuino's RecordType.cs). */
enum gbuc_ihex_record {
	GBUC_IHEX_DATA            = 0,
	GBUC_IHEX_EOF             = 1,
	GBUC_IHEX_EXT_SEG_ADDR    = 2,
	GBUC_IHEX_START_SEG_ADDR  = 3,
	GBUC_IHEX_EXT_LIN_ADDR    = 4,
	GBUC_IHEX_START_LIN_ADDR  = 5
};

struct ihex_stats {
	/* record census */
	uint32_t lines;                    /* non-empty lines seen                */
	uint32_t data_records;
	uint32_t ext_seg_records;          /* type 02                           */
	uint32_t ext_lin_records;          /* type 04                           */
	uint32_t start_lin_records;        /* type 05, recorded and ignored     */
	uint32_t ignored_records;          /* type 03 and any EEPROM-type seg   */
	uint32_t lines_after_eof;          /* trailing junk after :00000001FF   */
	int      have_eof;

	/* flash image result */
	uint32_t bytes_written;
	uint32_t bytes_dropped_boot;       /* >= 0x7800: bootloader region      */
	uint32_t bytes_kept_boot;          /* keep_boot: bytes written >= 0x7800 */
	uint32_t boot_min_addr;            /* boot-region extent (census only)   */
	uint32_t boot_max_addr;
	int      have_boot;
	uint32_t bytes_dropped_far;        /* >= flash_size: out of image       */
	uint32_t min_addr;                 /* first/last loaded byte, inclusive */
	uint32_t max_addr;
	uint32_t size;                     /* max_addr + 1                      */
	uint32_t crc32;                    /* CRC32 over flash[0..max_addr]     */
	uint32_t start_linear;             /* type 05 value, recorded only      */
	int      have_start_linear;

	/* diagnostics; error[0] == '\0' on success */
	char error[192];
	char warning[192];

	/* INPUT, set by the caller before ihex_load(): load the >= 0x7800 bytes into
	 * flash instead of dropping them (plan.md §12 OD-10, the loader vector). */
	int      keep_boot;
};

/* CRC32 (IEEE 802.3 / zlib convention: reflected, polynomial 0xEDB88320,
 * init 0xFFFFFFFF, final complement). Streaming so callers can fold several
 * buffers into one checksum; state.c's header (§6.11) uses the same function.
 *
 *   uint32_t c = gbuc_crc32_update(GBUC_CRC32_INIT, a, n);
 *   c = gbuc_crc32_update(c, b, m);
 *   uint32_t sum = gbuc_crc32_finish(c);
 *
 * gbuc_crc32(buf, len) is the one-shot form. The check value for the ASCII
 * string "123456789" is 0xCBF43926 (verified by tests/ihex_test.c). */
#define GBUC_CRC32_INIT 0xFFFFFFFFu

uint32_t gbuc_crc32_update(uint32_t crc, const uint8_t *data, size_t len);
uint32_t gbuc_crc32_finish(uint32_t crc);
uint32_t gbuc_crc32(const uint8_t *data, size_t len);

/* Decode an Intel HEX text image (buffer, not necessarily NUL-terminated) into
 * flash[0..flash_size-1], which this fills with 0xFF first.
 *
 * Returns 0 on success (and fills *out if out is non-NULL), -1 on a hard error.
 * Hard errors (plan.md §6.1, §9 M4: report, never crash): malformed line, bad
 * checksum, byte-count mismatch, no data record, missing end-of-file record, and
 * a blank reset vector — reported as "not a Gamebuino game .hex".
 * Warnings (boot-region bytes dropped, extended addresses, trailing junk) are
 * counted and reported in out->warning; they never fail the load. */
int ihex_load(const char *text, size_t len, uint8_t *flash, size_t flash_size,
	struct ihex_stats *out);

#endif /* GBUC_IHEX_H */
