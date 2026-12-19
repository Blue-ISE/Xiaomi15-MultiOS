/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef F2FS_BACKING_GROWTH_CORE_H
#define F2FS_BACKING_GROWTH_CORE_H

/* Serialized by the mount's segmap_lock. Only the one work item calls
 * reserve/commit/finish. A stop is permanent for this mount instance. */
enum f2fs_growth_phase {
	F2FS_GROWTH_CLOSED,
	F2FS_GROWTH_IDLE,
	F2FS_GROWTH_QUEUED,
	F2FS_GROWTH_PREPARING,
	F2FS_GROWTH_COMMITTED,
};

struct f2fs_growth_state {
	enum f2fs_growth_phase phase;
	unsigned int section;
	unsigned long long generation;
	int stopping, invalidated;
};

static inline void f2fs_growth_open(struct f2fs_growth_state *s)
{
	if (!s->stopping && s->phase == F2FS_GROWTH_CLOSED)
		s->phase = F2FS_GROWTH_IDLE;
}

static inline void f2fs_growth_stop(struct f2fs_growth_state *s)
{
	s->stopping = 1;
	if (s->phase <= F2FS_GROWTH_IDLE)
		s->phase = F2FS_GROWTH_CLOSED;
}

static inline int f2fs_growth_queue(struct f2fs_growth_state *s)
{
	if (s->stopping || s->phase != F2FS_GROWTH_IDLE)
		return 0;
	s->phase = F2FS_GROWTH_QUEUED;
	return 1;
}

static inline unsigned long long f2fs_growth_reserve(struct f2fs_growth_state *s,
		unsigned int section)
{
	if (s->stopping || s->phase != F2FS_GROWTH_QUEUED ||
			s->generation == ~0ULL)
		return 0;
	s->section = section;
	s->invalidated = 0;
	s->phase = F2FS_GROWTH_PREPARING;
	return ++s->generation;
}

static inline void f2fs_growth_inuse(struct f2fs_growth_state *s,
		unsigned int section)
{
	if (s->phase == F2FS_GROWTH_PREPARING && s->section == section)
		s->invalidated = 1;
}

static inline int f2fs_growth_can_publish(const struct f2fs_growth_state *s,
		unsigned int section, unsigned long long generation)
{
	return s->phase == F2FS_GROWTH_PREPARING && !s->stopping &&
		!s->invalidated && s->section == section && s->generation == generation;
}

static inline int f2fs_growth_commit_map(struct f2fs_growth_state *s,
		unsigned int section, unsigned long long generation)
{
	if (!f2fs_growth_can_publish(s, section, generation))
		return 0;
	s->phase = F2FS_GROWTH_COMMITTED;
	return 1;
}

static inline int f2fs_growth_finish(struct f2fs_growth_state *s,
		int budget_published)
{
	if (s->phase < F2FS_GROWTH_QUEUED ||
			(s->phase == F2FS_GROWTH_COMMITTED) != !!budget_published)
		return 0;
	s->phase = s->stopping ? F2FS_GROWTH_CLOSED : F2FS_GROWTH_IDLE;
	return 1;
}

struct f2fs_growth_range {
	unsigned int seg, nr_segs, chunk, nr_chunks;
};

/* The existing v5 F2FS/DM helpers index segments and chunks with u32.
 * Widen before multiplying. The two block products each fit in u64 once
 * the end segment has been bounded by the u32 main segment count. */
static inline int f2fs_growth_range(unsigned int section, unsigned int main_segs,
		unsigned int segs_per_sec, unsigned int blocks_per_seg,
		unsigned int main_block, unsigned int chunk_blocks,
		unsigned int total_chunks, struct f2fs_growth_range *out)
{
	unsigned long long seg = (unsigned long long)section * segs_per_sec;
	unsigned long long start, length, first, count;

	if (!segs_per_sec || !blocks_per_seg || !chunk_blocks ||
			seg + segs_per_sec > main_segs)
		return 0;
	start = seg * blocks_per_seg + main_block;
	length = (unsigned long long)segs_per_sec * blocks_per_seg;
	if (start % chunk_blocks || length % chunk_blocks)
		return 0;
	first = start / chunk_blocks;
	count = length / chunk_blocks;
	if (first > total_chunks || count > total_chunks - first)
		return 0;
	out->seg = (unsigned int)seg;
	out->nr_segs = segs_per_sec;
	out->chunk = (unsigned int)first;
	out->nr_chunks = (unsigned int)count;
	return 1;
}

/* A cached direct-write extent can span several segments. Every segment
 * must be admitted, including any interior ones. Bits only grow this mount. */
static inline int f2fs_growth_write_extent(unsigned int block, unsigned int nr,
		unsigned int main_block, unsigned int main_segs,
		unsigned int blocks_per_seg, const unsigned long *admitted)
{
	unsigned long long end = (unsigned long long)block + nr;
	unsigned int seg, last;

	if (!nr || !blocks_per_seg || block < main_block || end > (1ULL << 32) ||
			end - main_block > (unsigned long long)main_segs * blocks_per_seg)
		return 0;
	seg = (block - main_block) / blocks_per_seg;
	last = (unsigned int)(end - 1 - main_block) / blocks_per_seg;
	for (; seg <= last; seg++) {
#ifdef __KERNEL__
		if (!test_bit(seg, admitted))
#else
		const unsigned int width = sizeof(*admitted) * 8;
		if (!(admitted[seg / width] & (1UL << (seg % width))))
#endif
			return 0;
	}
	return 1;
}
#endif
