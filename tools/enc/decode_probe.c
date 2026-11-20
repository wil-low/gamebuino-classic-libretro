/* GBUC — decode-table probe for tools/enc/harness.py (M1-b T13 gate).
 *
 * Host verification only (tools/enc/README.md): never built by the Makefile's
 * default target, never shipped, never linked into gbuc_libretro.so.
 *
 * This is the "decode with the C engine's own tables, zero formula drift"
 * half of the harness: it links the real engine and answers harness.py's
 * per-word queries from gbuc_cpu_table_get()/gbuc_cpu_table_mnemonic().
 *
 * stdin: one hex word per line ("e080"). stdout: "WORD ID MNEMONIC SIZE CYC"
 * per line ("e080 43 ldi 1 1"); unknown words print ".word" with the id.
 */
#include <stdio.h>
#include <string.h>

#include "cpu.h"

int main(void)
{
	char line[64];

	while (fgets(line, sizeof(line), stdin)) {
		unsigned w = 0;
		uint8_t id = 0, size = 0, cycles = 0;
		int ok;

		if (sscanf(line, "%x", &w) != 1)
			continue;
		gbuc_cpu_init();
		ok = gbuc_cpu_table_get((uint16_t)w, &id, &size, &cycles);
		printf("%04x %u %s %u %u\n", w, ok ? (unsigned)id : 0xFFu,
		       gbuc_cpu_table_mnemonic((uint16_t)w), size, cycles);
	}
	return 0;
}
