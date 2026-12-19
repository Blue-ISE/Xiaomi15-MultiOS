/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <limits.h>
#include <stdio.h>
#include "f2fs_backing_growth_core.h"

static unsigned int checks, failures;
#define CHECK(expr) do { \
	checks++; \
	if (!(expr)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); failures++; } \
} while (0)

int main(void)
{
	struct f2fs_growth_state s = { 0 }, other = { 0 }, unused = { 0 };
	unsigned long long token, old;
	unsigned long admitted = 5; /* segments 0 and 2 */
	struct f2fs_growth_range r;

	CHECK(!f2fs_growth_queue(&s));
	f2fs_growth_open(&s);
	CHECK(f2fs_growth_queue(&s));
	CHECK(!f2fs_growth_queue(&s));
	CHECK(!f2fs_growth_queue(&other));
	token = f2fs_growth_reserve(&s, 7);
	CHECK(token != 0);
	CHECK(!f2fs_growth_can_publish(&s, 8, token));
	f2fs_growth_inuse(&s, 8);
	CHECK(f2fs_growth_can_publish(&s, 7, token));
	f2fs_growth_inuse(&s, 7);
	CHECK(!f2fs_growth_can_publish(&s, 7, token));
	CHECK(!f2fs_growth_commit_map(&s, 7, token));
	CHECK(f2fs_growth_finish(&s, 0));
	CHECK(f2fs_growth_queue(&s));
	old = token;
	token = f2fs_growth_reserve(&s, 7);
	CHECK(token && token != old);
	CHECK(!f2fs_growth_commit_map(&s, 7, old));
	CHECK(f2fs_growth_commit_map(&s, 7, token));
	f2fs_growth_stop(&s);
	CHECK(!f2fs_growth_finish(&s, 0));
	CHECK(s.phase == F2FS_GROWTH_COMMITTED);
	CHECK(f2fs_growth_finish(&s, 1));
	f2fs_growth_open(&s);
	CHECK(!f2fs_growth_queue(&s));

	f2fs_growth_open(&other);
	CHECK(f2fs_growth_queue(&other));
	CHECK(f2fs_growth_finish(&other, 0)); /* freeze won before selection */
	CHECK(f2fs_growth_queue(&other));
	token = f2fs_growth_reserve(&other, 0);
	f2fs_growth_stop(&other);
	CHECK(!f2fs_growth_commit_map(&other, 0, token));
	CHECK(f2fs_growth_finish(&other, 0));
	CHECK(!f2fs_growth_queue(&other));

	f2fs_growth_open(&unused);
	f2fs_growth_stop(&unused);
	CHECK(unused.phase == F2FS_GROWTH_CLOSED);
	f2fs_growth_stop(&unused);
	CHECK(unused.phase == F2FS_GROWTH_CLOSED);

	{
		struct f2fs_growth_state canceled = { 0 };

		f2fs_growth_open(&canceled);
		CHECK(f2fs_growth_queue(&canceled));
		f2fs_growth_stop(&canceled);
		CHECK(f2fs_growth_finish(&canceled, 0));
		CHECK(canceled.phase == F2FS_GROWTH_CLOSED);
		CHECK(!f2fs_growth_queue(&canceled));
	}

	CHECK(f2fs_growth_range(2, 9, 4, 512, 4096, 32, 272, &r) == 0);
	CHECK(f2fs_growth_range(1, 9, 4, 512, 4096, 32, 272, &r));
	CHECK(r.seg == 4 && r.nr_segs == 4 && r.chunk == 192 && r.nr_chunks == 64);
	CHECK(!f2fs_growth_range(1, 9, 4, 512, 4095, 32, 272, &r));
	CHECK(!f2fs_growth_range(1, 9, 4, 512, 4096, 32, 255, &r));
	CHECK(!f2fs_growth_range(UINT_MAX, UINT_MAX, UINT_MAX, UINT_MAX,
			UINT_MAX, 1, UINT_MAX, &r));
	CHECK(!f2fs_growth_range(0, 1, 0, 512, 4096, 32, 272, &r));
	CHECK(!f2fs_growth_range(0, 1, 1, 512, 4096, 0, 272, &r));
	CHECK(f2fs_growth_write_extent(4096, 512, 4096, 3, 512, &admitted));
	CHECK(f2fs_growth_write_extent(5120, 512, 4096, 3, 512, &admitted));
	CHECK(!f2fs_growth_write_extent(4607, 2, 4096, 3, 512, &admitted));
	CHECK(!f2fs_growth_write_extent(4096, 1536, 4096, 3, 512, &admitted));
	CHECK(!f2fs_growth_write_extent(4095, 2, 4096, 3, 512, &admitted));
	CHECK(!f2fs_growth_write_extent(5631, 2, 4096, 3, 512, &admitted));
	CHECK(!f2fs_growth_write_extent(UINT_MAX, 2, 1, UINT_MAX, 1, &admitted));
	CHECK(!f2fs_growth_write_extent(4096, 0, 4096, 3, 512, &admitted));
	printf("checks=%u failures=%u\n", checks, failures);
	return failures != 0;
}
