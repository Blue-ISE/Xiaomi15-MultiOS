/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef F2FS_BACKING_ENVELOPE_CORE_H
#define F2FS_BACKING_ENVELOPE_CORE_H

/* An identified Thin RO mount must use the native hardware-readonly gates,
 * even when the pool cannot report healthy capacity. Unknown/non-Thin stays
 * on its original path. This decision needs no filesystem metadata. */
static inline int f2fs_envelope_early_readonly(int requested_ro,
		int identified_thin)
{
	return requested_ro && identified_thin;
}

enum f2fs_envelope_chunk_action {
	F2FS_ENVELOPE_KEEP,
	F2FS_ENVELOPE_REJECT_MISSING,
	F2FS_ENVELOPE_RESTORE_METADATA,
	F2FS_ENVELOPE_ZERO_INVALID,
};

static inline enum f2fs_envelope_chunk_action f2fs_envelope_chunk_policy(
		int created, int required, int metadata)
{
	if (!created)
		return F2FS_ENVELOPE_KEEP;
	if (required)
		return F2FS_ENVELOPE_REJECT_MISSING;
	return metadata ? F2FS_ENVELOPE_RESTORE_METADATA :
		F2FS_ENVELOPE_ZERO_INVALID;
}

/* Portable arithmetic shared verbatim by the kernel and host probe. */
static inline unsigned long long f2fs_envelope_sub(unsigned long long a,
		unsigned long long b)
{
	return a > b ? a - b : 0;
}

static inline unsigned long long f2fs_envelope_limit(unsigned long long original,
		unsigned long long admitted, unsigned long long ovp)
{
	unsigned long long limit = f2fs_envelope_sub(admitted, ovp);

	return original < limit ? original : limit;
}

static inline unsigned long long f2fs_envelope_spare_sections(
		unsigned long long reserved, unsigned long long logs,
		unsigned long long root, unsigned long long current_reserve,
		unsigned long long section_blocks)
{
	unsigned long long retained = root + current_reserve;

	return reserved + logs + 1 + retained / section_blocks +
		!!(retained % section_blocks);
}
#endif
