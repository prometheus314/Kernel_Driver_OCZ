// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * OpenRevo - striping geometry and metadata validation.
 *
 * Pure functions only: no I/O, no allocation, no locking.
 */
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/log2.h>
#include <linux/overflow.h>
#include <linux/build_bug.h>
#include <asm/byteorder.h>

#include "revo_crc32c.h"
#include "revo_layout.h"

bool revo_chunk_valid(u32 chunk_sectors)
{
	return chunk_sectors >= REVO_CHUNK_SECTORS_MIN &&
	       chunk_sectors <= REVO_CHUNK_SECTORS_MAX &&
	       is_power_of_2(chunk_sectors);
}

/*
 * Usable sectors per member: what is left of the smallest member behind the
 * data offset, rounded down to whole chunks. Returns 0 if nothing is left.
 */
u64 revo_member_data_sectors(u64 min_dev_sectors, u64 data_offset,
			     u32 chunk_sectors)
{
	if (!revo_chunk_valid(chunk_sectors) || min_dev_sectors <= data_offset)
		return 0;
	return (min_dev_sectors - data_offset) & ~((u64)chunk_sectors - 1);
}

int revo_geometry_init(struct revo_geometry *g, u32 nr_members,
		       u32 chunk_sectors, u64 member_data_sectors)
{
	u64 total;

	if (nr_members < REVO_MIN_MEMBERS || nr_members > REVO_MAX_MEMBERS)
		return -EINVAL;
	if (!revo_chunk_valid(chunk_sectors))
		return -EINVAL;
	if (!member_data_sectors ||
	    (member_data_sectors & ((u64)chunk_sectors - 1)))
		return -EINVAL;
	if (check_mul_overflow(member_data_sectors, (u64)nr_members, &total))
		return -EOVERFLOW;
	/* Keep byte offsets (sector << 9) representable in a signed 64 bit. */
	if (total > (U64_MAX >> 10))
		return -EOVERFLOW;

	memset(g, 0, sizeof(*g));
	g->chunk_sectors = chunk_sectors;
	g->chunk_shift = ilog2(chunk_sectors);
	g->chunk_mask = (u64)chunk_sectors - 1;
	g->nr_members = nr_members;
	g->members_pow2 = is_power_of_2(nr_members);
	if (g->members_pow2) {
		g->member_shift = ilog2(nr_members);
		g->member_mask = nr_members - 1;
	}
	g->member_data_sectors = member_data_sectors;
	g->array_sectors = total;
	return 0;
}

static u32 revo_sb_csum(const struct revo_sb *sb)
{
	return ~crc32c(~0U, sb, offsetof(struct revo_sb, csum));
}

void revo_sb_format(void *buf, const struct revo_sb_info *info)
{
	struct revo_sb *sb = buf;

	BUILD_BUG_ON(sizeof(struct revo_sb) != REVO_SB_SIZE);
	BUILD_BUG_ON(offsetof(struct revo_sb, csum) != REVO_SB_SIZE - 4);

	memset(sb, 0, REVO_SB_SIZE);
	memcpy(sb->magic, REVO_SB_MAGIC, REVO_SB_MAGIC_LEN);
	sb->version = cpu_to_le32(REVO_SB_VERSION);
	sb->sb_size = cpu_to_le32(REVO_SB_SIZE);
	memcpy(sb->array_uuid, info->array_uuid, REVO_UUID_LEN);
	memcpy(sb->member_uuid, info->member_uuid, REVO_UUID_LEN);
	sb->nr_members = cpu_to_le32(info->nr_members);
	sb->member_index = cpu_to_le32(info->member_index);
	sb->chunk_sectors = cpu_to_le32(info->chunk_sectors);
	sb->copy = cpu_to_le32(info->copy);
	sb->data_offset = cpu_to_le64(info->data_offset);
	sb->member_data_sectors = cpu_to_le64(info->member_data_sectors);
	sb->array_sectors = cpu_to_le64(info->array_sectors);
	sb->generation = cpu_to_le64(info->generation);
	sb->member_dev_sectors = cpu_to_le64(info->member_dev_sectors);
	sb->csum = cpu_to_le32(revo_sb_csum(sb));
}

static bool revo_uuid_is_zero(const u8 *uuid)
{
	unsigned int i;

	for (i = 0; i < REVO_UUID_LEN; i++)
		if (uuid[i])
			return false;
	return true;
}

/**
 * revo_sb_parse - validate one superblock copy
 * @buf: REVO_SB_SIZE bytes as read from the device
 * @dev_sectors: current size of the device the copy was read from
 * @info: result, only valid for REVO_SB_OK and REVO_SB_DEV_TOO_SMALL
 */
enum revo_sb_status revo_sb_parse(const void *buf, u64 dev_sectors,
				  struct revo_sb_info *info)
{
	const struct revo_sb *sb = buf;
	u64 end, total;

	if (memcmp(sb->magic, REVO_SB_MAGIC, REVO_SB_MAGIC_LEN))
		return REVO_SB_NONE;
	if (le32_to_cpu(sb->csum) != revo_sb_csum(sb))
		return REVO_SB_BAD_CSUM;
	if (le32_to_cpu(sb->version) != REVO_SB_VERSION ||
	    le32_to_cpu(sb->sb_size) != REVO_SB_SIZE)
		return REVO_SB_BAD_VERSION;

	memcpy(info->array_uuid, sb->array_uuid, REVO_UUID_LEN);
	memcpy(info->member_uuid, sb->member_uuid, REVO_UUID_LEN);
	info->nr_members = le32_to_cpu(sb->nr_members);
	info->member_index = le32_to_cpu(sb->member_index);
	info->chunk_sectors = le32_to_cpu(sb->chunk_sectors);
	info->copy = le32_to_cpu(sb->copy);
	info->data_offset = le64_to_cpu(sb->data_offset);
	info->member_data_sectors = le64_to_cpu(sb->member_data_sectors);
	info->array_sectors = le64_to_cpu(sb->array_sectors);
	info->generation = le64_to_cpu(sb->generation);
	info->member_dev_sectors = le64_to_cpu(sb->member_dev_sectors);

	if (info->nr_members < REVO_MIN_MEMBERS ||
	    info->nr_members > REVO_MAX_MEMBERS ||
	    info->member_index >= info->nr_members ||
	    info->copy > 1 || !info->generation ||
	    !revo_chunk_valid(info->chunk_sectors) ||
	    revo_uuid_is_zero(info->array_uuid) ||
	    revo_uuid_is_zero(info->member_uuid))
		return REVO_SB_BAD_FIELDS;

	/* The data area must start behind both metadata copies, 1 MiB aligned. */
	if (info->data_offset < REVO_SB_BACKUP_SECTOR + REVO_SB_SECTORS ||
	    (info->data_offset & (REVO_DATA_OFFSET_ALIGN - 1)))
		return REVO_SB_BAD_FIELDS;
	if (!info->member_data_sectors ||
	    (info->member_data_sectors & ((u64)info->chunk_sectors - 1)))
		return REVO_SB_BAD_FIELDS;
	if (check_mul_overflow(info->member_data_sectors,
			       (u64)info->nr_members, &total) ||
	    total != info->array_sectors)
		return REVO_SB_BAD_FIELDS;
	if (check_add_overflow(info->data_offset, info->member_data_sectors,
			       &end) ||
	    end > info->member_dev_sectors)
		return REVO_SB_BAD_FIELDS;

	/* A member that shrank must never be mapped beyond its end. */
	if (end > dev_sectors)
		return REVO_SB_DEV_TOO_SMALL;
	return REVO_SB_OK;
}

static bool revo_sb_info_same(const struct revo_sb_info *a,
			      const struct revo_sb_info *b)
{
	return !memcmp(a->array_uuid, b->array_uuid, REVO_UUID_LEN) &&
	       !memcmp(a->member_uuid, b->member_uuid, REVO_UUID_LEN) &&
	       a->nr_members == b->nr_members &&
	       a->member_index == b->member_index &&
	       a->chunk_sectors == b->chunk_sectors &&
	       a->data_offset == b->data_offset &&
	       a->member_data_sectors == b->member_data_sectors &&
	       a->array_sectors == b->array_sectors &&
	       a->generation == b->generation &&
	       a->member_dev_sectors == b->member_dev_sectors;
}

/**
 * revo_sb_select - combine primary and backup copy of one member
 * @st_primary: parse result of the primary copy
 * @primary: contents of the primary copy, if it parsed
 * @st_backup: parse result of the backup copy
 * @backup: contents of the backup copy, if it parsed
 * @out: the selected contents
 * @degraded: set if only one of the two copies is usable
 *
 * REVO_SB_OK: at least one copy is valid and two valid copies agree; *out is
 * set and *degraded tells whether one copy is missing or damaged.
 * REVO_SB_NONE: neither location carries the magic (blank member).
 * Anything else: the member carries OpenRevo metadata that cannot be trusted.
 */
enum revo_sb_status revo_sb_select(enum revo_sb_status st_primary,
				   const struct revo_sb_info *primary,
				   enum revo_sb_status st_backup,
				   const struct revo_sb_info *backup,
				   struct revo_sb_info *out, bool *degraded)
{
	*degraded = false;

	if (st_primary == REVO_SB_OK && st_backup == REVO_SB_OK) {
		if (primary->copy != 0 || backup->copy != 1 ||
		    !revo_sb_info_same(primary, backup))
			return REVO_SB_BAD_FIELDS;
		*out = *primary;
		return REVO_SB_OK;
	}
	if (st_primary == REVO_SB_OK) {
		if (primary->copy != 0)
			return REVO_SB_BAD_FIELDS;
		*out = *primary;
		*degraded = true;
		return REVO_SB_OK;
	}
	if (st_backup == REVO_SB_OK) {
		if (backup->copy != 1)
			return REVO_SB_BAD_FIELDS;
		*out = *backup;
		*degraded = true;
		return REVO_SB_OK;
	}
	if (st_primary == REVO_SB_NONE && st_backup == REVO_SB_NONE)
		return REVO_SB_NONE;
	return st_primary != REVO_SB_NONE ? st_primary : st_backup;
}

/**
 * revo_set_validate - check that the selected superblocks form one array
 * @infos: one selected superblock per member, in discovery order
 * @nr: number of members found
 * @order: on success, order[member_index] = position in @infos
 */
enum revo_set_status revo_set_validate(const struct revo_sb_info *infos,
				       u32 nr, u32 *order)
{
	const struct revo_sb_info *first = &infos[0];
	bool seen[REVO_MAX_MEMBERS] = { false };
	u32 i, j;

	if (nr < REVO_MIN_MEMBERS || nr > REVO_MAX_MEMBERS ||
	    nr != first->nr_members)
		return REVO_SET_COUNT;

	for (i = 0; i < nr; i++) {
		const struct revo_sb_info *s = &infos[i];

		if (memcmp(s->array_uuid, first->array_uuid, REVO_UUID_LEN))
			return REVO_SET_MIXED_ARRAY;
		if (s->nr_members != first->nr_members ||
		    s->chunk_sectors != first->chunk_sectors ||
		    s->member_data_sectors != first->member_data_sectors ||
		    s->array_sectors != first->array_sectors)
			return REVO_SET_MISMATCH;
		if (s->generation != first->generation)
			return REVO_SET_GENERATION;
		for (j = 0; j < i; j++)
			if (!memcmp(s->member_uuid, infos[j].member_uuid,
				    REVO_UUID_LEN))
				return REVO_SET_DUP_MEMBER;
		if (s->member_index >= nr || seen[s->member_index])
			return REVO_SET_DUP_INDEX;
		seen[s->member_index] = true;
		order[s->member_index] = i;
	}
	return REVO_SET_OK;
}

const char *revo_sb_status_str(enum revo_sb_status st)
{
	switch (st) {
	case REVO_SB_OK:		return "ok";
	case REVO_SB_NONE:		return "none";
	case REVO_SB_BAD_CSUM:		return "bad-checksum";
	case REVO_SB_BAD_VERSION:	return "unknown-version";
	case REVO_SB_BAD_FIELDS:	return "inconsistent";
	case REVO_SB_DEV_TOO_SMALL:	return "device-too-small";
	case REVO_SB_IO_ERROR:		return "io-error";
	}
	return "?";
}

const char *revo_set_status_str(enum revo_set_status st)
{
	switch (st) {
	case REVO_SET_OK:		return "ok";
	case REVO_SET_COUNT:		return "member count does not match metadata";
	case REVO_SET_MIXED_ARRAY:	return "members belong to different arrays";
	case REVO_SET_MISMATCH:		return "members disagree about the geometry";
	case REVO_SET_GENERATION:	return "members disagree about the generation";
	case REVO_SET_DUP_INDEX:	return "duplicate member index";
	case REVO_SET_DUP_MEMBER:	return "duplicate member identity";
	}
	return "?";
}
