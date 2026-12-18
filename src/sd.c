/* GBUC — the SD card device, READ-ONLY (see sd.h for the port map)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE, THIRD-PARTY.md.
 *
 * Translation of Myndale/Simbuino's Simbuino.Emulator/SdDevice.cs (MIT, Copyright
 * (c) 2014-2015 Mark Feldman), plan.md §4 OD-1 Option A; the line-by-line map is in
 * sd.h. The rules this file implements, with their authority named (plan.md §4's
 * fidelity order: hardware > golden > invent):
 *
 *   CS (PB2) not active -> the byte is not ours. Upstream's gate, SdDevice.cs:57,
 *     widened by knob GBUC_SD_CS_DDR to the direction-aware rule diag counts
 *     (src/diag.c) and plan.md §6.7 documents. This is what keeps the panel's SPI
 *     traffic out of the command decoder: the Gamebuino drives the LCD and the card
 *     on ONE bus (plan.md §2 pin map, §6.4).
 *   A queued response byte pops before anything else (SdDevice.cs:60-65). The master
 *     clocks with 0xFF bytes, the card answers from its buffer; 516 of them per CMD17
 *     (R1, the 0xFE data token, 512 data bytes, two CRC bytes).
 *   A command frame is SIX bytes and is decoded on the sixth (SdDevice.cs:67-226):
 *     CMD0 -> 0x01 idle · CMD8 -> knob GBUC_SD_CMD8_GOLDEN · CMD16 -> 0x00 ·
 *     CMD17 -> 0x00 + 0xFE + 512 image bytes + 00 00 · CMD23 -> Status only ·
 *     CMD55 -> 0x00 + ACMD latch · CMD58 -> knob GBUC_SD_CMD58_LEN · 0xFF -> filler.
 *     Any other command, INCLUDING every write command (CMD24/25, ACMD23, CMD12/13),
 *     answers the 0x04 "illegal" row (SdDevice.cs:183-190) — plan.md §2's "no SD
 *     writes" needs no new code, upstream already answers writes as illegal.
 *   Every byte ends with SPI.ReceiveByte(Status) (SdDevice.cs:227), command frames
 *     included. Status 0xFF is the card's "not ready" filler the master polls with
 *     (SdFat v1's cardCommand waits for `(r & 0x80) == 0`), so the shape is: the
 *     command's own frame answers 0xFF, the next clock hands out the R1 from Buffer[].
 *   The image is read at a BYTE offset, verbatim golden (`file.Seek(offset)`,
 *     SdDevice.cs:129). A read that cannot be answered (no fd, past EOF, short read)
 *     answers 512 ZERO bytes, golden's `catch` (SdDevice.cs:136), and is counted.
 *   No card / card off: publish NOTHING. Then SPDR reads keep answering 0xFF, which is
 *     plan.md §6.7's shipped rule (the Fat16 probe loops terminate), so switching the
 *     model off reproduces §6.7 exactly.
 */
#include "sd.h"

#include "bus.h"
#include "ctx.h"
#include "diag.h"
#include "log.h"
#include "spi.h"

#include <errno.h>
#include <stdio.h>   /* snprintf, the path builder */
#include <fcntl.h>
#include <stddef.h>
#include <string.h>
#include <unistd.h>

#define SD_CS_BIT 2u                    /* SdDevice.cs:21 CS_BIT = 2, plan.md §2 pin map */
#define SD_CS_MASK (1u << SD_CS_BIT)

/* --------------------------------------------------------------- CS gate */

/* The gate's answer for the byte that is coming in (sd.h knob 1). */
static int cs_active(const struct gbuc_sd *sd)
{
	if ((sd->portb & SD_CS_MASK) != 0u) {
		return 0;   /* CS high = deselected, upstream's test (SdDevice.cs:57) */
	}
#if GBUC_SD_CS_DDR
	return (sd->ddrb & SD_CS_MASK) != 0u;   /* a floating input deselects the card */
#else
	return 1;
#endif
}

/* The model's own view of the CS line. Same shape as every other model: a write hook
 * per address, attached in gbuc_sd_attach (board.c fires it after its ioport mirror,
 * src/bus.c's chain order). DDRB matters on the default side of knob 1. */
static void sd_port_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_sd *sd = (struct gbuc_sd *)user;
	int was, now;

	(void)ctx;
	(void)oldv;

	if (addr == GBUC_IO_PORTB) {
		sd->portb = newv;
	} else {
		sd->ddrb = newv;
	}

	was = sd->selected;
	now = cs_active(sd);
	sd->selected = now;
	if (now && !was) {
		if (!sd->logged) {
			sd->logged = 1;
			LOGI("sd: CS (PB2) driven active at PC=0x%X — %s",
				(unsigned)(ctx ? ctx->pc : 0u),
				sd->present ? "read-only card model answers it (plan2-port P4b, "
					"doc/sdcard.md)"
					: "no card image, MISO keeps answering 0xFF (plan.md §6.7)");
		}
	}
}

/* -------------------------------------------------------- the MISO publisher */

static void publish(struct gbuc_sd *sd, uint8_t v)
{
	if (sd->spi == NULL || sd->ctx == NULL) {
		return;   /* out of band (a unit stage drives the decoder with no bus):
		              * the decoder state is the point of that test */
	}
	gbuc_spi_receive_byte(sd->spi, sd->ctx, v);   /* SPI.cs:52-59, spi.h */
	sd->bytes_sent++;
	if (sd->diag != NULL) {
		gbuc_diag_sd_bytes(sd->diag, 1u);
	}
}

/* --------------------------------------------------------- the image reader */

/* 512 bytes of the image at a BYTE offset (golden's `Seek(offset)+Read`, SdDevice.cs:129-134).
 * One cached fd, not one open per command (sd.h's divergence row). Answers golden's
 * `catch` shape — 512 zeros — for every read the image cannot serve. */
static void read_block(struct gbuc_sd *sd, uint64_t offset, uint8_t *dst)
{
	uint8_t *p = dst;
	size_t want = GBUC_SD_BLOCK;

	if (sd->fd < 0) {
		memset(dst, 0, GBUC_SD_BLOCK);
		sd->zeros += GBUC_SD_BLOCK;
		if (sd->diag != NULL) {
			gbuc_diag_sd_read(sd->diag, 0, 0u);
		}
		return;
	}
	if (offset >= sd->bytes) {
		memset(dst, 0, GBUC_SD_BLOCK);
		sd->zeros += GBUC_SD_BLOCK;
		if (sd->diag != NULL) {
			gbuc_diag_sd_read(sd->diag, 1, 0u);
		}
		return;
	}
	while (want > 0u) {
		ssize_t r = pread(sd->fd, p, want, (off_t)(offset + (GBUC_SD_BLOCK - want)));
		if (r <= 0) {
			if (r < 0 && errno == EINTR) {
				continue;
			}
			break;   /* EOF (r == 0) or a failed read: golden fills the rest with zeros */
		}
		p += (size_t)r;
		want -= (size_t)r;
	}
	if (want > 0u) {
		memset(p, 0, want);
		sd->zeros += (uint64_t)want;
	}
	sd->reads++;
	if (sd->diag != NULL) {
		gbuc_diag_sd_read(sd->diag, 0, (unsigned)(GBUC_SD_BLOCK - want));
	}
}

/* --------------------------------------------------- the command decoder */

int gbuc_sd_feed(struct gbuc_sd *sd, uint8_t data)
{
	uint64_t offset;

	if (sd == NULL) {
		return 0;
	}

	/* SdDevice.cs:60-65 — a queued response byte wins over the command decoder. */
	if (sd->bytes_to_send > 0u) {
		if (sd->send_index < GBUC_SD_BUF) {
			publish(sd, sd->buffer[sd->send_index]);
			sd->send_index++;
		} else {
			publish(sd, 0x00u);   /* cannot happen with a 550 B buffer and a 516 B transfer;
			                      * a bound is better than an out-of-bounds read */
		}
		sd->bytes_to_send--;
		return 0;
	}

	/* SdDevice.cs:67 `Received[Index++]` on an int[10]: upstream runs off the end
	 * (C# throws, JS grows the array). C wraps and counts it (sd.h). */
	if (sd->index >= GBUC_SD_RX) {
		sd->index = 0u;
		sd->index_wrap++;
		if (sd->diag != NULL) {
			gbuc_diag_sd_wrap(sd->diag);
		}
	}
	sd->received[sd->index++] = data;

	if (!sd->app_command) {
		switch (sd->received[0]) {
		case 0x40:   /* CMD0 - GO_IDLE_STATE (SdDevice.cs:73-83) */
			if (sd->index == 6u) {
				sd->status = 0xFFu;
				sd->index = 0u;
				sd->send_index = 0u;
				sd->bytes_to_send = 0u;
				sd->buffer[0u] = 0x01u;   /* R1_IDLE */
				sd->bytes_to_send = 1u;
				sd->send_index = 0u;
				sd->cmd[GBUC_SD_CMD0]++;
				if (sd->diag != NULL) {
					gbuc_diag_sd_cmd(sd->diag, (unsigned)GBUC_SD_CMD0);
				}
			}
			break;

		case 0x48:   /* CMD8 - SEND_IF_COND (SdDevice.cs:85-103 C# "invalid" vs
	                 * SdDevice.js:70-84 the R7 echo; sd.h knob 2) */
			if (sd->index == 6u) {
				sd->status = 0xFFu;
				sd->index = 0u;
				sd->send_index = 0u;
				sd->bytes_to_send = 0u;
#if GBUC_SD_CMD8_GOLDEN
				sd->buffer[0u] = 0x04u;   /* C#: ILLEGAL_COMMAND, its own comment */
				sd->bytes_to_send = 1u;
#else
				sd->buffer[0u] = 0x00u;   /* R1 ok */
				sd->buffer[1u] = 0xAAu;   /* the 4 R7 check-pattern bytes, JS verbatim */
				sd->buffer[2u] = 0xAAu;
				sd->buffer[3u] = 0xAAu;
				sd->buffer[4u] = 0xAAu;
				sd->bytes_to_send = 5u;
#endif
				sd->cmd[GBUC_SD_CMD8]++;
				if (sd->diag != NULL) {
					gbuc_diag_sd_cmd(sd->diag, (unsigned)GBUC_SD_CMD8);
				}
			}
			break;

		case 0x50:   /* CMD16 - SET_BLOCKLEN (SdDevice.cs:104-113) */
			if (sd->index == 6u) {
				sd->status = 0x01u;
				sd->index = 0u;
				sd->send_index = 0u;
				sd->bytes_to_send = 0u;
				sd->buffer[0u] = 0x00u;
				sd->bytes_to_send = 1u;
				sd->cmd[GBUC_SD_CMD16]++;
				if (sd->diag != NULL) {
					gbuc_diag_sd_cmd(sd->diag, (unsigned)GBUC_SD_CMD16);
				}
			}
			break;

		case 0x51:   /* CMD17 - READ_SINGLE_BLOCK (SdDevice.cs:116-143), the whole
	                 * read-only product: R1, the 0xFE data token, 512 image bytes,
	                 * two CRC bytes. */
			if (sd->index == 6u) {
				sd->status = 0x01u;
				sd->index = 0u;
				sd->send_index = 0u;
				sd->bytes_to_send = 0u;
				sd->buffer[0u] = 0x00u;
				sd->buffer[1u] = 0xFEu;
				sd->bytes_to_send = 2u;
				offset = ((uint64_t)sd->received[1] << 24)
					| ((uint64_t)sd->received[2] << 16)
					| ((uint64_t)sd->received[3] << 8)
					| (uint64_t)sd->received[4];
				if (offset / GBUC_SD_BLOCK >= sd->blocks) {
					sd->out_of_range++;   /* past THIS card: the census of golden's zeros */
				}
				read_block(sd, offset, &sd->buffer[2u]);
				/* plan2-port §4 P4b (2026-12-06): the first eight sectors the guest asks for, named on the
			 * device. The FAT lives in the guest, so a "the card is not the card I seeded" report can only
			 * be answered by the sector sequence the driver walks (MBR 0, boot sector, the root-directory
			 * scan, then the file's clusters) — measured on COMMUNIT: 49 CMD17 in the first 120 frames, then
			 * the census freezes, and nothing in the log says WHICH sectors those were. Bounded by design:
			 * eight lines, counted, never a per-byte log. */
				if (sd->cmd[GBUC_SD_CMD17] < 8u) {
					LOGI("sd: CMD17 #%llu sector=%llu (byte 0x%llX) answered %s",
						(unsigned long long)(sd->cmd[GBUC_SD_CMD17] + 1u),
						(unsigned long long)(offset / GBUC_SD_BLOCK),
						(unsigned long long)offset,
						(sd->fd < 0) ? "as zeros (no card image)"
						:(offset >= sd->bytes) ? "as zeros (past EOF)" : "from the image");
				}
				sd->bytes_to_send += GBUC_SD_BLOCK;
				sd->buffer[GBUC_SD_BLOCK + 2u] = 0x00u;   /* CRC16, the two filler */
				sd->buffer[GBUC_SD_BLOCK + 3u] = 0x00u;   /* bytes upstream sends */
				sd->bytes_to_send += 2u;
				sd->cmd[GBUC_SD_CMD17]++;
				if (sd->diag != NULL) {
					gbuc_diag_sd_cmd(sd->diag, (unsigned)GBUC_SD_CMD17);
				}
			}
			break;

		case 0x57:   /* CMD23 - SET_BLOCK_COUNT (SdDevice.cs:145-151): the Status byte
	                 * only, upstream queues NO response. Kept verbatim; it is inert
	                 * without CMD18/25, which this card does not implement. */
			if (sd->index == 6u) {
				sd->status = 0x01u;
				sd->index = 0u;
				sd->cmd[GBUC_SD_CMD23]++;
				if (sd->diag != NULL) {
					gbuc_diag_sd_cmd(sd->diag, (unsigned)GBUC_SD_CMD23);
				}
			}
			break;

		case 0x77:   /* CMD55 - APP_CMD (SdDevice.js:130 `case 0x40 + 55`).
		             * The byte is 0x77, NOT 0x59: the command frame is `0x40 | cmd`, so
		             * 55 -> 0x77 (SdFat v1 Sd2Card.cpp cardCommand: `m_spi.send(cmd | 0x40)`).
		             * Measured 2026-12-05: a 0x59 row here decodes 0x40+25, never the master's
		             * 0x77, so app_command never latches, ACMD41 falls to the default row
		             * (Status 0x04 ILLEGAL_COMMAND), SdFat's
		             * `while (cardAcmd(ACMD41, arg) != R1_READY_STATE)` loop never exits and
		             * the card never initialises — tests/sd_test.c leg 6 and the
		             * sd_read_test.hex run on tests/probe_sdcensus are that measurement. */
			if (sd->index == 6u) {
				sd->status = 0xFFu;
				sd->index = 0u;
				sd->send_index = 0u;
				sd->bytes_to_send = 0u;
				sd->buffer[0u] = 0x00u;
				sd->bytes_to_send = 1u;
				sd->app_command = 1;
				sd->cmd[GBUC_SD_CMD55]++;
				if (sd->diag != NULL) {
					gbuc_diag_sd_cmd(sd->diag, (unsigned)GBUC_SD_CMD55);
				}
			}
			break;

		case 0x7A:   /* CMD58 - READ_OCR (SdDevice.js:143 `case 0x40 + 58`, SdDevice.cs:167-176
		             * C# one byte vs SdDevice.js:150-160 six; sd.h knob 3).
		             * 0x40 | 58 = 0x7A. The 0x5A this row carried is the same digit/hex
		             * confusion as the CMD55 row above: 0x5A = 0x40+26, so the master's real
		             * 0x7A frame fell to the default row (ILLEGAL_COMMAND 0x04) and SdFat v1's
		             * `cardCommand(CMD58,0)` never got its OCR. Measured 2026-12-05,
		             * tests/sd_test.c leg 8. */
			if (sd->index == 6u) {
				sd->status = 0xFFu;
				sd->index = 0u;
				sd->send_index = 0u;
				sd->bytes_to_send = 0u;
#if GBUC_SD_CMD58_LEN == 6
				sd->buffer[0u] = 0x00u;
				sd->buffer[1u] = 0x00u;
				sd->buffer[2u] = 0x00u;
				sd->buffer[3u] = 0x00u;
				sd->buffer[4u] = 0x00u;
				sd->buffer[5u] = 0x00u;
				sd->bytes_to_send = 6u;
#else
				sd->buffer[0u] = 0x00u;
				sd->bytes_to_send = 1u;
#endif
				sd->cmd[GBUC_SD_CMD58]++;
				if (sd->diag != NULL) {
					gbuc_diag_sd_cmd(sd->diag, (unsigned)GBUC_SD_CMD58);
				}
			}
			break;

		case 0xFF:   /* the master's filler byte (SdDevice.cs:178-181) */
			sd->index = 0u;
			sd->status = 0xFFu;
			sd->cmd[GBUC_SD_FILLER]++;
			if (sd->diag != NULL) {
				gbuc_diag_sd_cmd(sd->diag, (unsigned)GBUC_SD_FILLER);
			}
			break;

		default:     /* everything else, every write command included (sd.h) */
			if (sd->index == 6u) {
				sd->status = 0x04u;
				sd->index = 0u;
				sd->cmd[GBUC_SD_OTHER]++;
				if (sd->diag != NULL) {
					gbuc_diag_sd_cmd(sd->diag, (unsigned)GBUC_SD_OTHER);
				}
			}
			break;
		}
	} else {
		switch (sd->received[0]) {
		case 0x69:   /* ACMD41 - SD_SEND_OP_COND (SdDevice.cs:198-208): R1_READY = 0x00,
	                 * the answer SdFat v1's `while (cardAcmd(ACMD41, arg) != R1_READY_STATE)`
	                 * loop waits for. CCS = 0, i.e. an SDSC card = byte addressing, which
	                 * is what a <= 2 GB image really is (sd.h). */
			if (sd->index == 6u) {
				sd->status = 0xFFu;
				sd->index = 0u;
				sd->send_index = 0u;
				sd->bytes_to_send = 0u;
				sd->buffer[0u] = 0x00u;
				sd->bytes_to_send = 1u;
				sd->app_command = 0;
				sd->cmd[GBUC_SD_ACMD41]++;
				if (sd->diag != NULL) {
					gbuc_diag_sd_cmd(sd->diag, (unsigned)GBUC_SD_ACMD41);
				}
			}
			break;

		case 0xFF:
			sd->index = 0u;
			sd->status = 0xFFu;
			sd->cmd[GBUC_SD_FILLER]++;
			if (sd->diag != NULL) {
				gbuc_diag_sd_cmd(sd->diag, (unsigned)GBUC_SD_FILLER);
			}
			break;

		default:
			if (sd->index == 6u) {
				sd->status = 0x04u;
				sd->index = 0u;
				sd->app_command = 0;
				sd->cmd[GBUC_SD_OTHER]++;
				if (sd->diag != NULL) {
					gbuc_diag_sd_cmd(sd->diag, (unsigned)GBUC_SD_OTHER);
				}
			}
			break;
		}
	}

	/* SdDevice.cs:227 — every byte ends by publishing Status, command frames included. */
	publish(sd, sd->status);
	return 1;
}

void gbuc_sd_mosi(void *user, uint8_t byte)
{
	struct gbuc_sd *sd = (struct gbuc_sd *)user;

	if (sd == NULL) {
		return;
	}
	if (!sd->enabled || !sd->present) {
		/* plan.md §6.7's shipped answer: the model publishes nothing, so SPDR reads keep
		 * answering 0xFF and a probing loop terminates. Counted separately from the CS
		 * gate so the census names which of the two is holding the line. */
		if (sd->diag != NULL) {
			gbuc_diag_sd_off(sd->diag);
		}
		return;
	}
	if (!cs_active(sd)) {
		sd->cs_gate++;
		if (sd->diag != NULL) {
			gbuc_diag_sd_gate(sd->diag);
		}
		return;
	}
	(void)gbuc_sd_feed(sd, byte);
}

/* ------------------------------------------------------------- lifecycle */

void gbuc_sd_reset(struct gbuc_sd *sd)
{
	if (sd == NULL) {
		return;
	}
	sd->status = 0u;         /* SdDevice.cs:39-42 verbatim: four fields. AppCommand is */
	sd->index = 0u;          /* NOT reset upstream, so it is not reset here (sd.h). */
	sd->bytes_to_send = 0u;
	sd->send_index = 0u;
}

void gbuc_sd_init(struct gbuc_sd *sd)
{
	unsigned i;

	if (sd == NULL) {
		return;
	}
	memset(sd, 0, sizeof(*sd));
	for (i = 0u; i < GBUC_SD_N_CMD; i++) {
		sd->cmd[i] = 0u;
	}
	sd->fd = -1;
	sd->enabled = GBUC_SD_ENABLED;   /* the compiled default of the switch (sd.h knob 0);
	                                 * measured 2026-12-05: a literal 1 here made the
	                                 * -DGBUC_SD_ENABLED=0 build run the card, i.e. the
	                                 * knob was inert in the machine (the A/B compared a
	                                 * machine against itself). gbuc_sd_set_enabled() and
	                                 * the menu row are what change it at runtime. */
	sd->selected = 0;
}

void gbuc_sd_attach(struct gbuc_sd *sd, struct gbuc_ctx *ctx,
	struct gbuc_spi *spi, struct gbuc_diag *diag)
{
	if (sd == NULL || ctx == NULL) {
		return;
	}
	sd->ctx = ctx;
	sd->spi = spi;
	sd->diag = diag;
	sd->portb = ctx->io[GBUC_IO_PORTB];
	sd->ddrb = ctx->io[GBUC_IO_DDRB];
	sd->selected = cs_active(sd);

	gbuc_bus_attach_write(ctx, GBUC_IO_PORTB, sd_port_write, sd);
	gbuc_bus_attach_write(ctx, GBUC_IO_DDRB, sd_port_write, sd);
}

void gbuc_sd_set_enabled(struct gbuc_sd *sd, int on)
{
	if (sd == NULL) {
		return;
	}
	if (sd->enabled == on) {
		return;
	}
	sd->enabled = on;
	gbuc_sd_reset(sd);   /* a switch mid-transfer must not leave a response queued */
	LOGI("sd: read-only card model %s (gbuc_sd_enabled, plan2-port P4b); image %s%s",
		on ? "ON" : "OFF (plan.md §6.7: MISO answers 0xFF)",
		sd->path[0] ? sd->path : "<none>",
		sd->present ? "" : " — no card image, the model stays silent");
}

/* ----------------------------------------------------------- the image file */

int gbuc_sd_set_path(struct gbuc_sd *sd, const char *path)
{
	off_t bytes;
	int fd;

	if (sd == NULL) {
		return 0;
	}
	gbuc_sd_file_close(sd);
	sd->path[0] = '\0';
	if (path == NULL || path[0] == '\0') {
		return 0;
	}
	snprintf(sd->path, sizeof(sd->path), "%s", path);

	fd = open(sd->path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		LOGW("sd: cannot open %s: %s (no card, plan.md §6.7)", sd->path, strerror(errno));
		return -1;
	}
	/* Size via lseek(SEEK_END), not stat()/fstat(): measured 2026-12-18 — the tg5050
	 * image's sysroot binds fstat() to fstat@GLIBC_2.33 (the tg5040 image's older
	 * <sys/stat.h> expands it to the unversioned __fxstat), which fails the §8 gate
	 * (plan.md §8, tools/audit-so.sh caps every shipped .so at GLIBC_2.17).
	 * lseek() binds to GLIBC_2.17 in the toolchain images; reads go through pread()
	 * with explicit offsets, so the moved file position matters to nobody. */
	bytes = lseek(fd, 0, SEEK_END);
	if (bytes < 0) {
		LOGW("sd: seek-to-end(%s) failed: %s", sd->path, strerror(errno));
		(void)close(fd);
		return -1;
	}
	if (bytes < (off_t)GBUC_SD_BLOCK) {
		LOGW("sd: %s is %lld bytes, below one 512-byte block: no card",
			sd->path, (long long)bytes);
		(void)close(fd);
		return -1;
	}
	sd->fd = fd;
	sd->bytes = (uint64_t)bytes;
	sd->blocks = sd->bytes / GBUC_SD_BLOCK;
	if (sd->blocks > GBUC_SD_BLOCKS) {
		sd->blocks = GBUC_SD_BLOCKS;   /* the cap of sd.h; reads beyond it are counted */
	}
	sd->present = 1;
	gbuc_sd_reset(sd);
	if (sd->diag != NULL) {
		gbuc_diag_sd_card(sd->diag, 1, sd->blocks);   /* diag prints `card=read-only` */
	}
	LOGI("sd: card image %s: %lld bytes, %llu blocks (512 B), read-only "
		"(GBUC_SD_BLOCKS=%u, doc/sdcard.md)", sd->path, (long long)bytes,
		(unsigned long long)sd->blocks, (unsigned)GBUC_SD_BLOCKS);
	return 1;
}

int gbuc_sd_file_open(struct gbuc_sd *sd, const char *dir)
{
	char path[GBUC_SD_PATH_MAX];

	if (sd == NULL) {
		return 0;
	}
	if (dir == NULL || dir[0] == '\0') {
		gbuc_sd_file_close(sd);
		sd->path[0] = '\0';
		return 0;
	}
	snprintf(path, sizeof(path), "%s/%s", dir, GBUC_SD_NAME);
	return gbuc_sd_set_path(sd, path);
}

void gbuc_sd_file_close(struct gbuc_sd *sd)
{
	if (sd == NULL) {
		return;
	}
	if (sd->fd >= 0) {
		(void)close(sd->fd);
	}
	sd->fd = -1;
	sd->present = 0;
	sd->bytes = 0u;
	sd->blocks = 0u;
	if (sd->diag != NULL) {
		gbuc_diag_sd_card(sd->diag, 0, 0u);
	}
	gbuc_sd_reset(sd);
}

uint64_t gbuc_sd_blocks(const struct gbuc_sd *sd)
{
	return (sd == NULL) ? 0u : sd->blocks;
}

int gbuc_sd_present(const struct gbuc_sd *sd)
{
	return (sd == NULL) ? 0 : sd->present;
}

int gbuc_sd_enabled(const struct gbuc_sd *sd)
{
	return (sd == NULL) ? 0 : sd->enabled;
}
