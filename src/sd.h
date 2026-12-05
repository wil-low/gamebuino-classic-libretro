/* GBUC — the SD card device: READ-ONLY, plan.md §6.7 + doc/sdcard.md (P4b)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/SdDevice.cs (MIT, Copyright (c) 2014-2015 Mark Feldman, 230 L).
 * The translation map, with the upstream line numbers of the pinned tree:
 *   - SdDevice.cs:20-21   CS_PORT = AtmelContext.B, CS_BIT = 2 (PB2)
 *                        -> GBUC_SD_CS_BIT + this model's own PORTB/DDRB hooks
 *   - SdDevice.cs:23-28   Index / Received[10] / Status / Buffer[550] /
 *                         BytesToSend / SendIndex / AppCommand
 *                        -> the same seven fields in struct gbuc_sd
 *   - SdDevice.cs:31      public string ImgFile  -> struct gbuc_sd.path + fd
 *   - SdDevice.cs:34      spi.OnReceivedByte +=  -> board.c's subscriber sink
 *   - SdDevice.cs:37-43   Reset()                -> gbuc_sd_reset() (four fields,
 *                         AppCommand is NOT reset upstream: verbatim)
 *   - SdDevice.cs:54-227  spi_OnReceivedByte     -> gbuc_sd_mosi()
 *       :57        CS gate, high = deselected, return
 *       :60-65     a queued response byte pops (BytesToSend--, ReceiveByte(Buffer[SendIndex++]))
 *       :67        Received[Index++] = data
 *       :73-95     CMD0 -> 0x01 · CMD8 -> the two engines DIFFER (see knob 2)
 *       :104-113   CMD16 -> 0x00
 *       :116-143   CMD17 -> 0x00, 0xFE, 512 image bytes, 00 00
 *       :127-134   File.Open(ImgFile) + Seek(offset) + Read(buf,0,512)
 *       :136       catch -> 512 ZERO bytes
 *       :145-151   CMD23 -> Status 0x01 only (no response byte is queued)
 *       :154-165   CMD55 -> 0x00 + AppCommand = true
 *       :167-176   CMD58 -> ONE 0 byte (JS answers SIX, see knob 3)
 *       :178-181   0xff -> Index = 0, Status = 0xff (the master's filler byte)
 *       :183-190   default -> Status = 0x04 "illegal" at Index == 6
 *       :198-208   ACMD41 -> 0x00 (R1_READY) + AppCommand = false
 *       :227       SPI.ReceiveByte(this.Status) on EVERY byte, command frames included
 *
 * The JS engine (~/Arduino/Simbuino4Web-patched/Index_files/SdDevice.js, 212 L) is the
 * same class; the two axes where they disagree are knobs 2 and 3 below, both measured.
 *
 * What is taken verbatim, quirk included:
 *   - The CS gate is a PORTB bit test only (SdDevice.cs:57). The DDRB direction is
 *     ignored upstream; here it is knob 1, because on real hardware a CS line that is
 *     an INPUT floats (the card's own 50 k pull-up deselects it) and plan.md §6.7's whole
 *     census (diag's `sd cs=… active=`) counts PB2 as active only when DDRB makes it an
 *     output. Default = the hardware/diag rule, so the corpus census (five titles,
 *     `active=no`, doc/sdcard.md) stays the machine this core ships.
 *   - The gate is tested at the ENTRY of a byte only, so a response queue that was
 *     filled while CS was low keeps pumping after the master deselected. Upstream
 *     tri-states nothing; a real card releases MISO. Kept verbatim, counted
 *     (`cs_bytes`), named in THIRD-PARTY.md.
 *   - `Received[10]` with an unbounded `Index++`: upstream writes Received[10] and
 *     throws (C# IndexOutOfRange, JS grows the array). C cannot, so an overflow wraps
 *     to 0 and is counted (`index_wrap`).
 *   - `Index` only resets on a matched command at Index == 6, on the 0xff filler and in
 *     `default`. A 7-byte command (SDS/SDI with CRC, CMD12/13) leaves it running.
 *
 * What is ours (plan.md §6.7/§6.6, the datasheet, doc/sdcard.md):
 *   - ONE cached fd, opened once (`SdDevice.cs:127` opens the image INSIDE every CMD17 —
 *     a 512-byte read is 512 opens per block on a real card). Divergence row.
 *   - The image is a raw block image (`Saves/GBUC/SDCARD.IMG`, the accepted shape of
 *     doc/sdcard.md: the guest owns the FAT16, the core owns 512-byte blocks). The
 *     address of CMD17 is used as a BYTE offset, verbatim golden (`SdDevice.cs:129`
 *     `file.Seek(offset)`); with a ≤ 2 GB image that is the SDSC addressing real cards
 *     use, and knobs 2+3 keep the guest in SDSC.
 *   - NO write command exists (CMD24/25, ACMD23, CMD12/13, CSD/CID = CMD9/10): upstream
 *     has none (doc/sdcard.md's census of both engines) and plan.md §2 says "no SD
 *     writes", so a write command lands in the `default` row as Status 0x04, exactly as
 *     upstream answers an unknown command.
 *   - No card, card disabled: the model never publishes a byte, so SPDR reads keep
 *     answering 0xFF, which is plan.md §6.7's shipped rule ("MISO reads return 0xFF so
 *     probing loops terminate"), and diag keeps printing `sd cs=… active=`.
 */
#ifndef GBUC_SD_H
#define GBUC_SD_H

#include <stdint.h>

#include "eeprom.h"   /* GBUC_EE_PATH_MAX — the same path budget as §6.6's file */

struct gbuc_ctx;
struct gbuc_diag;
struct gbuc_spi;

/* --- Knob 0: the compiled default of the device-visible switch (AGENTS.md "new
 * features get a device-visible switch"): gbuc_sd_enabled, seeded from this and read
 * back from the frontend in src/options.c.
 * 1 (default): a card image in the save directory is answered (plan2-port P4b).
 * 0: plan.md §6.7's shipped answer — no command answered, MISO keeps answering 0xFF, so
 *   a card-probing loop terminates and the corpus census is the 2026-11-26 measurement.
 * Both values are inert on a machine with no image: the model publishes nothing. */
#ifndef GBUC_SD_ENABLED
#define GBUC_SD_ENABLED 1
#endif

/* --- Knob 1: what makes CS active.
 * 1 (default, hardware + diag): PB2 is an OUTPUT (DDRB bit 2) and PORTB bit 2 is low.
 *   This is exactly the rule diag's `sd cs=… active=` counts (src/diag.c), i.e. the
 *   axis doc/sdcard.md measured on five titles + the three OS apps (`active=no`).
 * 0 (golden parity, SdDevice.cs:57): the PORTB bit alone. A board whose PORTB bit 2 is
 *   low at reset (the reset fill is 0x00) then answers the panel's SPI traffic as SD
 *   commands — which is what golden does, and the reason the corpus gate has to be
 *   measured on this knob. */
#ifndef GBUC_SD_CS_DDR
#define GBUC_SD_CS_DDR 1
#endif

/* --- Knob 2: the CMD8 (SEND_IF_COND) answer, the two engines' first disagreement.
 * 0 (default, JS SdDevice.js:70-84 = real hardware): R1 0x00 + the 0xAAAAAAAA echo.
 *   SdFat v1 Sd2Card::init reads the 4 R7 bytes, sees 0xAA and takes SD_CARD_TYPE_SD2.
 * 1 (C# SdDevice.cs:85-103): one 0x04 byte, upstream's own comment `// invalid`.
 *   Measured here: SdFat v1's CMD8 loop wants 0x05 (ILLEGAL|IDLE) to take the SD1 path
 *   and 0xAA to take the SD2 path; 0x04 is neither, so `sd.begin()` retries CMD8 until
 *   SD_INIT_TIMEOUT and fails. The knob is the A/B that shows it. */
#ifndef GBUC_SD_CMD8_GOLDEN
#define GBUC_SD_CMD8_GOLDEN 0
#endif

/* --- Knob 3: the CMD58 (READ_OCR) answer length, the second disagreement.
 * 6 (default, JS): R1 + 5 bytes, all zero. The guest's `(ocr0 & 0xC0) == 0xC0` test is
 *   false, so it stays SD2/SDSC: byte addresses, which is what a ≤ 2 GB card really
 *   uses and what golden's byte-offset seek is.
 * 1 (C#): the R1 byte only; the four OCR reads then fall into the 0xff filler, so the
 *   guest reads 0xFF… and takes SD_CARD_TYPE_SDHC = block addressing, which
 *   golden's byte-offset seek then reads at the WRONG offset. Measured, named. */
#ifndef GBUC_SD_CMD58_LEN
#define GBUC_SD_CMD58_LEN 6
#endif

/* The card's declared size. doc/sdcard.md freezes 8 MB = 16 384 blocks as
 * GBUC_SD_BLOCKS; the real size of the file is what the model uses (a smaller file
 * answers zeros beyond its end, golden's `catch` shape, SdDevice.cs:136), so this is
 * the CAP: a CMD17 asking for a block beyond it is out of range and counted. */
#ifndef GBUC_SD_BLOCKS
#define GBUC_SD_BLOCKS 16384u
#endif

/* The card's file name inside the save directory (plan.md §6.6's directory,
 * /mnt/SDCARD/Saves/GBUC on tg5040): the shape doc/sdcard.md settled — ONE shared
 * image per machine, not a folder, not per-ROM. Upper-case 8+3 like every other file
 * of this console (LOADER.HEX, SETTINGS.HEX, <ROM>.SAV). */
#define GBUC_SD_NAME "SDCARD.IMG"

#define GBUC_SD_PATH_MAX GBUC_EE_PATH_MAX
#define GBUC_SD_BLOCK    512u
#define GBUC_SD_BUF      550u   /* SdDevice.cs:26 Buffer[550]: R1 + 0xFE + 512 + 2 CRC */
#define GBUC_SD_RX       10u    /* SdDevice.cs:23 Received[10] */

/* Command census ids (gbuc_sd_cmd_id / diag's counters). Upstream answers exactly these
 * seven commands + ACMD41; everything else is the 0x04 row. */
enum gbuc_sd_cmd {
	GBUC_SD_CMD0 = 0,    /* GO_IDLE_STATE    */
	GBUC_SD_CMD8,        /* SEND_IF_COND     */
	GBUC_SD_CMD16,       /* SET_BLOCKLEN     */
	GBUC_SD_CMD17,       /* READ_SINGLE_BLOCK */
	GBUC_SD_CMD23,       /* SET_BLOCK_COUNT  */
	GBUC_SD_CMD55,       /* APP_CMD          */
	GBUC_SD_CMD58,       /* READ_OCR         */
	GBUC_SD_ACMD41,      /* SD_SEND_OP_COND  */
	GBUC_SD_FILLER,      /* the 0xff filler byte */
	GBUC_SD_OTHER,       /* everything else, incl. every write command */
	GBUC_SD_N_CMD
};

/* One machine's card. struct gbuc_ctx is per-machine (handoff §7.1), so nothing here
 * is static; the fd is per-machine too. */
struct gbuc_sd {
	/* --- the golden engine, field for field (SdDevice.cs:23-28) --- */
	uint8_t  received[GBUC_SD_RX];
	uint8_t  buffer[GBUC_SD_BUF];
	uint8_t  status;
	uint32_t index;
	uint32_t bytes_to_send;
	uint32_t send_index;
	int      app_command;

	/* --- the CS line (SdDevice.cs:20-21,57) --- */
	uint8_t  portb;        /* the PORTB byte the gate reads */
	uint8_t  ddrb;         /* knob 1's direction byte */
	int      selected;     /* the last gate answer, for the edge census */

	/* --- the image (SdDevice.cs:31 ImgFile) --- */
	char     path[GBUC_SD_PATH_MAX];   /* empty = no card target */
	int      fd;                       /* one cached fd; -1 = closed */
	uint64_t bytes;                    /* the file's size */
	uint64_t blocks;                   /* bytes / 512, capped at GBUC_SD_BLOCKS */
	int      present;                  /* fd >= 0: the card is in the slot */
	int      enabled;                  /* GBUC_SD_ENABLED, then gbuc_sd_enabled */

	/* --- models wiring --- */
	struct gbuc_ctx *ctx;
	struct gbuc_spi *spi;
	struct gbuc_diag *diag;            /* census sink, may be NULL */

	/* --- census (diag's `sd` column, src/diag.c) --- */
	uint64_t cmd[GBUC_SD_N_CMD];
	uint64_t cs_gate;      /* MOSI bytes dropped because CS was not active */
	uint64_t reads;        /* CMD17 block reads served from the file */
	uint64_t zeros;        /* blocks (of 512 B) answered as zeros: past EOF, short read, no fd */
	uint64_t out_of_range; /* CMD17 with an offset the image cannot answer */
	uint64_t bytes_sent;   /* bytes published to MISO (response + data + filler) */
	uint64_t index_wrap;   /* the Received[10] overflow guard */
	int      logged;       /* log the first command once, not every byte */
};

/* Zero the model. gbuc_board_init()/models_attach() calls it. */
void gbuc_sd_init(struct gbuc_sd *sd);

/* Attach the model to one machine: its own PORTB + DDRB write hooks (the CS line).
 * Call after gbuc_ctx_init()/gbuc_ctx_reset() like every other model (src/board.c's
 * models_attach). board.c then SUBSCRIBES gbuc_sd_mosi() to the SPI model, which is
 * upstream's shape (SdDevice.cs:34 `spi.OnReceivedByte +=`). `spi` is the model whose
 * MISO buffer this device drives. */
void gbuc_sd_attach(struct gbuc_sd *sd, struct gbuc_ctx *ctx,
	struct gbuc_spi *spi, struct gbuc_diag *diag);

/* The SPI subscriber sink (upstream's spi_OnReceivedByte, SdDevice.cs:54-227). It is
 * the whole device: CS gate, response queue, command decoder, image read. */
void gbuc_sd_mosi(void *user, uint8_t byte);

/* The command decoder alone, exported for the unit stage (tests/sd_test.c), which
 * drives it byte by byte without a CPU. Returns 0 when the byte was consumed by a
 * queued response, 1 when it reached the command decoder. */
int gbuc_sd_feed(struct gbuc_sd *sd, uint8_t byte);

/* Reset the session, upstream's Reset() verbatim (SdDevice.cs:37-43): Status, Index,
 * BytesToSend, SendIndex. AppCommand keeps its value upstream and here. */
void gbuc_sd_reset(struct gbuc_sd *sd);

/* The device-visible switch (AGENTS.md "new features get a device-visible switch"):
 * 0 = plan.md §6.7's shipped answer (no command answered, MISO keeps answering 0xFF),
 * 1 = the card model runs. It never opens a file, and it is inert without one. */
void gbuc_sd_set_enabled(struct gbuc_sd *sd, int on);

/* --------------------------------------------------------- the image (§6.6 path) */

/* Point the model at <dir>/SDCARD.IMG, open it, measure it. Like §6.6's EEPROM file,
 * the directory comes from the frontend (RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY) and a
 * NULL dir means "no card target", which is the no-card branch. Returns 1 = card in
 * the slot, 0 = no target, -1 = a target that would not open (the WARN names it).
 * A read-only model has no flush: nothing here ever writes the file. */
int gbuc_sd_file_open(struct gbuc_sd *sd, const char *dir);

/* An explicit full image path (tests/probe_* --sdimg=, argv is the only argument
 * channel on tg5040): closes any old fd, opens the new file. Same return shape. */
int gbuc_sd_set_path(struct gbuc_sd *sd, const char *path);

/* Close the fd, keep the path and the census (the unload path). */
void gbuc_sd_file_close(struct gbuc_sd *sd);

/* Read-only card geometry for diag/logs. */
uint64_t gbuc_sd_blocks(const struct gbuc_sd *sd);
int gbuc_sd_present(const struct gbuc_sd *sd);
int gbuc_sd_enabled(const struct gbuc_sd *sd);   /* the switch as the model holds it */

#endif /* GBUC_SD_H */
