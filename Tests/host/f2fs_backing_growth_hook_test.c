/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* The companion probe extracts the actual generated map/selection hooks and
 * the complete target f2fs_do_shutdown into the included local header. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "f2fs_backing_growth_core.h"
typedef unsigned int block_t;

struct f2fs_backing_envelope {
	unsigned long *admitted, *alloc_segmap, *alloc_secmap;
	unsigned int free_segments, free_sections, growth_watermark, growth;
};
struct free_segmap_info {
	unsigned long *free_segmap, *free_secmap;
	unsigned int free_segments, free_sections;
};
struct super_block { int s_bdev, s_umount; };
struct f2fs_sb_info {
	struct f2fs_backing_envelope *backing_envelope;
	struct free_segmap_info maps;
	struct super_block *sb;
};
static unsigned int requests, stops, bug, freezes;
static int freeze_err, sync_err;
static bool stopped;
#define GET_SEC_FROM_SEG(sbi, i) ((i) / 2U)
#define GET_SEG_FROM_SEC(sbi, i) ((i) * 2U)
#define MAIN_SEGS(sbi) 6U
#define MAIN_BLKADDR(sbi) 4096U
#define BLKS_PER_SEG(sbi) 512U
#define SEGS_PER_SEC(sbi) 2U
#define FREE_I(sbi) (&(sbi)->maps)
#define min(a,b) ((a) < (b) ? (a) : (b))
#define test_bit(i,p) ((*(p) >> (i)) & 1U)
#define set_bit(i,p) (*(p) |= 1UL << (i))
#define clear_bit(i,p) (*(p) &= ~(1UL << (i)))
static bool test_and_set_bit(unsigned int i, unsigned long *p)
{ bool old = test_bit(i, p); set_bit(i, p); return old; }
#define WRITE_ONCE(x,v) ((x) = (v))
#define f2fs_growth_inuse(s,sec) ((void)(s), (void)(sec))
#define f2fs_backing_active(sbi) ((sbi)->backing_envelope != NULL)
static void growth_queue_locked(struct f2fs_backing_envelope *e)
{ (void)e; requests++; }
static void f2fs_backing_growth_stop(struct f2fs_sb_info *sbi)
{ (void)sbi; stopped = true; stops++; }
#define F2FS_GOING_DOWN_FULLSYNC 0
#define F2FS_GOING_DOWN_METASYNC 1
#define F2FS_GOING_DOWN_NOSYNC 2
#define F2FS_GOING_DOWN_METAFLUSH 3
#define F2FS_GOING_DOWN_NEED_FSCK 4
#define EINVAL 22
#define EIO 5
#define EFSCORRUPTED 117
#define IOMAP_WRITE 1
#define F2FS_I_SB(inode) (inode)
#define freeze_bdev(x) ((void)(x), freezes++, freeze_err)
#define thaw_bdev(x) ((void)(x), freezes--)
#define f2fs_sync_fs(sb,n) ((void)(sb), (void)(n), sync_err)
#define f2fs_stop_checkpoint(sbi,flag,why) do { if (!stopped) bug++; } while (0)
#define f2fs_sync_meta_pages(sbi,type,n,why) ((void)0)
#define set_sbi_flag(sbi,f) ((void)0)
#define down_write(lock) ((void)0)
#define up_write(lock) ((void)0)
#define f2fs_stop_gc_thread(sbi) do { if (!stopped) bug++; } while (0)
#define f2fs_stop_discard_thread(sbi) do { if (!stopped) bug++; } while (0)
#define f2fs_drop_discard_cmd(sbi) ((void)0)
#define clear_opt(sbi,o) ((void)0)
#define f2fs_update_time(sbi,t) ((void)0)
#define trace_f2fs_shutdown(sbi,f,r) ((void)0)
#include "growth-hooks-under-test.h"

static unsigned int checks, failures;
#define CHECK(expr) do { checks++; if (!(expr)) { \
	fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); failures++; } } while (0)

int main(void)
{
	unsigned long admitted = 63, seg = 0, sec = 0, true_seg = 0, true_sec = 0;
	struct f2fs_backing_envelope e = { &admitted, &seg, &sec, 6, 3, 3, 0 };
	struct super_block sb = { 0 };
	struct f2fs_sb_info sbi = { &e, { &true_seg, &true_sec, 6, 3 }, &sb };
	int mode;

	/* __f2fs_restore_inmem_curseg reaches only the generic map hook. */
	set_bit(1, &true_seg);
	set_bit(0, &true_sec);
	f2fs_backing_map_changed(&sbi, 1);
	CHECK(e.free_sections == 2 && e.free_segments == 5);
	CHECK(requests == 0);
	/* Actual successful get_new_segment code, first time vs already in use. */
	probe_select(&sbi, 4);
	CHECK(requests == 1);
	probe_select(&sbi, 5);
	CHECK(requests == 1);
	for (mode = 0; mode <= 4; mode++) {
		stopped = false; stops = bug = freezes = 0;
		CHECK(!f2fs_do_shutdown(&sbi, mode, false, true));
		CHECK(stops == 1 && stopped && !bug && !freezes);
	}
	stopped = false; stops = 0;
	CHECK(f2fs_do_shutdown(&sbi, 99, false, true) == -EINVAL && !stops);
	freeze_err = -5;
	CHECK(f2fs_do_shutdown(&sbi, 0, false, true) == -5 && !stops);
	sync_err = -16;
	CHECK(f2fs_do_shutdown(&sbi, 1, false, true) == -16 && !stops);
	admitted = 5; /* gap in the middle of a mapped cached extent */
	CHECK(!probe_dio(&sbi, 0, 4096, 1536));
	CHECK(!probe_dio(&sbi, IOMAP_WRITE, 4096, 512));
	CHECK(!probe_dio(&sbi, IOMAP_WRITE, 5120, 512));
	CHECK(probe_dio(&sbi, IOMAP_WRITE, 4096, 1536) == -EFSCORRUPTED);
	CHECK(probe_dio(&sbi, IOMAP_WRITE, 4607, 2) == -EFSCORRUPTED);
	printf("checks=%u failures=%u\n", checks, failures);
	return failures != 0;
}
