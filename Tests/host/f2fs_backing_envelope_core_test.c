/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include <stdlib.h>
#include "f2fs_backing_envelope_core.h"

static unsigned int checks, failures;
#define CHECK(name, actual, expected) do { \
	unsigned long long got = (actual), want = (expected); \
	checks++; \
	if (got != want) { \
		fprintf(stderr, "FAIL %s got=%llu want=%llu\n", name, got, want); \
		failures++; \
	} \
} while (0)

int main(void)
{
	CHECK("early RO identified thin", f2fs_envelope_early_readonly(1, 1), 1);
	CHECK("ordinary RO unchanged", f2fs_envelope_early_readonly(1, 0), 0);
	CHECK("thin RW unchanged", f2fs_envelope_early_readonly(0, 1), 0);
	CHECK("ordinary RW unchanged", f2fs_envelope_early_readonly(0, 0), 0);
	/* Mutations caught: using original geometry, ovp scaling, underflow,
	 * omitting current/root rounding, subtracting ordinary reserves twice. */
	CHECK("static domain caps original quota", f2fs_envelope_limit(10000, 4096, 512), 3584);
	CHECK("original smaller quota preserved", f2fs_envelope_limit(1000, 4096, 512), 1000);
	CHECK("native absolute ovp retained", f2fs_envelope_limit(10000, 1536, 512), 1024);
	CHECK("too small domain saturates", f2fs_envelope_limit(10000, 511, 512), 0);
	CHECK("equal ovp has no user capacity", f2fs_envelope_limit(10000, 512, 512), 0);
	CHECK("sub reserve underflow saturates", f2fs_envelope_sub(7, 8), 0);
	CHECK("sub retains original absolute reserve", f2fs_envelope_sub(1000, 200), 800);
	CHECK("sub equal zero", f2fs_envelope_sub(7, 7), 0);
	CHECK("native reserve plus all logs and spare", f2fs_envelope_spare_sections(17, 8, 0, 0, 512), 26);
	CHECK("root rounding costs whole section", f2fs_envelope_spare_sections(17, 8, 513, 0, 512), 28);
	CHECK("current and root combine before rounding", f2fs_envelope_spare_sections(17, 8, 255, 257, 512), 27);
	CHECK("actual A minimum by native reserves", f2fs_envelope_spare_sections(483, 8, 32768, 0, 512), 556);
	CHECK("history mapping never zeroed", f2fs_envelope_chunk_policy(0, 0, 0), F2FS_ENVELOPE_KEEP);
	CHECK("existing metadata never rewritten", f2fs_envelope_chunk_policy(0, 1, 1), F2FS_ENVELOPE_KEEP);
	CHECK("valid missing mapping rejects", f2fs_envelope_chunk_policy(1, 1, 0), F2FS_ENVELOPE_REJECT_MISSING);
	CHECK("metadata missing restores prior plaintext", f2fs_envelope_chunk_policy(1, 0, 1), F2FS_ENVELOPE_RESTORE_METADATA);
	CHECK("invalid missing mapping zeroes plaintext", f2fs_envelope_chunk_policy(1, 0, 0), F2FS_ENVELOPE_ZERO_INVALID);
	printf("checks=%u failures=%u\n", checks, failures);
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
