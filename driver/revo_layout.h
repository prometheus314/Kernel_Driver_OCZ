/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * OpenRevo - striping geometry and on-disk metadata ("OpenRevo v1").
 *
 * This file and revo_layout.c are free of block layer dependencies so that
 * the same code runs under KUnit and in the userspace harness in tests/unit.
 * The on-disk format is specified in docs/LAYOUT.md.
 */
#ifndef REVO_LAYOUT_H
#define REVO_LAYOUT_H

#include <linux/types.h>
#include <linux/math64.h>

#define REVO_MIN_MEMBERS		2
#define REVO_MAX_MEMBERS		8

/* All sector values are 512-byte Linux sectors. */
#define REVO_SB_SIZE			4096U
#define REVO_SB_SECTORS			(REVO_SB_SIZE >> 9)
#define REVO_SB_PRIMARY_SECTOR		8ULL	/* byte offset 4 KiB */
#define REVO_SB_BACKUP_SECTOR		1024ULL	/* byte offset 512 KiB */
#define REVO_DATA_OFFSET_ALIGN		2048ULL	/* 1 MiB */
#define REVO_DATA_OFFSET_DEFAULT	2048ULL

#define REVO_CHUNK_SECTORS_MIN		8U	/* 4 KiB */
#define REVO_CHUNK_SECTORS_MAX		8192U	/* 4 MiB */
#define REVO_CHUNK_SECTORS_DEFAULT	256U	/* 128 KiB */

#define REVO_SB_MAGIC			"OPENREVO"
#define REVO_SB_MAGIC_LEN		8
#define REVO_SB_VERSION			1U
#define REVO_UUID_LEN			16

/*
 * On-disk superblock, little endian, exactly REVO_SB_SIZE bytes. The CRC-32C
 * (Castagnoli, seed ~0, final inversion) covers bytes 0..4091.
 */
struct revo_sb {
	__u8	magic[REVO_SB_MAGIC_LEN];	/*   0 */
	__le32	version;			/*   8 */
	__le32	sb_size;			/*  12 */
	__u8	array_uuid[REVO_UUID_LEN];	/*  16 */
	__u8	member_uuid[REVO_UUID_LEN];	/*  32 */
	__le32	nr_members;			/*  48 */
	__le32	member_index;			/*  52 */
	__le32	chunk_sectors;			/*  56 */
	__le32	copy;				/*  60: 0 primary, 1 backup */
	__le64	data_offset;			/*  64 */
	__le64	member_data_sectors;		/*  72 */
	__le64	array_sectors;			/*  80 */
	__le64	generation;			/*  88 */
	__le64	member_dev_sectors;		/*  96 */
	__u8	reserved[REVO_SB_SIZE - 104 - 4];
	__le32	csum;				/* 4092 */
} __packed;

/* CPU-endian view of one superblock copy. */
struct revo_sb_info {
	u8	array_uuid[REVO_UUID_LEN];
	u8	member_uuid[REVO_UUID_LEN];
	u32	nr_members;
	u32	member_index;
	u32	chunk_sectors;
	u32	copy;
	u64	data_offset;
	u64	member_data_sectors;
	u64	array_sectors;
	u64	generation;
	u64	member_dev_sectors;
};

enum revo_sb_status {
	REVO_SB_OK = 0,
	REVO_SB_NONE,		/* no magic: not an OpenRevo superblock */
	REVO_SB_BAD_CSUM,
	REVO_SB_BAD_VERSION,
	REVO_SB_BAD_FIELDS,	/* checksum fine, contents implausible */
	REVO_SB_DEV_TOO_SMALL,	/* device smaller than the layout needs */
	REVO_SB_IO_ERROR,	/* set by the caller, never by the parser */
};

enum revo_set_status {
	REVO_SET_OK = 0,
	REVO_SET_COUNT,		/* number of members != nr_members */
	REVO_SET_MIXED_ARRAY,	/* members of different arrays */
	REVO_SET_MISMATCH,	/* geometry differs between members */
	REVO_SET_GENERATION,	/* generation differs between members */
	REVO_SET_DUP_INDEX,	/* same member_index twice */
	REVO_SET_DUP_MEMBER,	/* same member_uuid twice (cloned disk) */
};

/* Derived values for the I/O path. Read-only after initialisation. */
struct revo_geometry {
	u64	chunk_mask;		/* chunk_sectors - 1 */
	u32	chunk_shift;
	u32	nr_members;
	u32	member_mask;		/* valid if members_pow2 */
	u32	member_shift;		/* valid if members_pow2 */
	bool	members_pow2;
	u32	chunk_sectors;
	u64	member_data_sectors;	/* per member, multiple of chunk */
	u64	array_sectors;
};

/**
 * revo_map - map a logical array sector to (member, sector within data area)
 * @g: geometry of the array
 * @sector: logical sector of the array
 * @member_sector: result, relative to the start of the member's data area
 *
 * No division for power-of-two member counts. The caller adds the member's
 * data offset. A request must not cross a chunk boundary.
 */
static inline u32 revo_map(const struct revo_geometry *g, u64 sector,
			   u64 *member_sector)
{
	u64 chunk = sector >> g->chunk_shift;
	u32 member;

	if (likely(g->members_pow2)) {
		member = (u32)chunk & g->member_mask;
		chunk >>= g->member_shift;
	} else {
		member = do_div(chunk, g->nr_members);
	}
	*member_sector = (chunk << g->chunk_shift) + (sector & g->chunk_mask);
	return member;
}

/* Inverse of revo_map(); diagnostics and tests only. */
static inline u64 revo_unmap(const struct revo_geometry *g, u32 member,
			     u64 member_sector)
{
	u64 chunk = member_sector >> g->chunk_shift;

	return ((chunk * g->nr_members + member) << g->chunk_shift) +
	       (member_sector & g->chunk_mask);
}

bool revo_chunk_valid(u32 chunk_sectors);
u64 revo_member_data_sectors(u64 min_dev_sectors, u64 data_offset,
			     u32 chunk_sectors);
int revo_geometry_init(struct revo_geometry *g, u32 nr_members,
		       u32 chunk_sectors, u64 member_data_sectors);

void revo_sb_format(void *buf, const struct revo_sb_info *info);
enum revo_sb_status revo_sb_parse(const void *buf, u64 dev_sectors,
				  struct revo_sb_info *info);
enum revo_sb_status revo_sb_select(enum revo_sb_status st_primary,
				   const struct revo_sb_info *primary,
				   enum revo_sb_status st_backup,
				   const struct revo_sb_info *backup,
				   struct revo_sb_info *out, bool *degraded);
enum revo_set_status revo_set_validate(const struct revo_sb_info *infos,
				       u32 nr, u32 *order);

const char *revo_sb_status_str(enum revo_sb_status st);
const char *revo_set_status_str(enum revo_set_status st);

#endif /* REVO_LAYOUT_H */
