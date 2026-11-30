// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * OpenRevo - tests for the layout library.
 *
 * Runs under KUnit as part of the module and, unchanged, in userspace
 * (tests/unit) against a small shim of the kernel headers.
 */
#include <kunit/test.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/errno.h>

#include "revo_crc32c.h"
#include "revo_layout.h"

/* The size the four members of the reference card report. */
#define REF_DEV_SECTORS		234441648ULL

/* Straightforward model with divisions, as written in the plan. */
static u32 ref_map(u32 n, u32 chunk, u64 sector, u64 *member_sector)
{
	u64 chunk_index = sector / chunk;

	*member_sector = (chunk_index / n) * chunk + sector % chunk;
	return (u32)(chunk_index % n);
}

static u64 test_rand(u64 *state)
{
	*state = *state * 6364136223846793005ULL + 1442695040888963407ULL;
	return *state >> 11;
}

static void revo_test_chunk_valid(struct kunit *test)
{
	KUNIT_EXPECT_TRUE(test, revo_chunk_valid(8));
	KUNIT_EXPECT_TRUE(test, revo_chunk_valid(256));
	KUNIT_EXPECT_TRUE(test, revo_chunk_valid(8192));
	KUNIT_EXPECT_FALSE(test, revo_chunk_valid(0));
	KUNIT_EXPECT_FALSE(test, revo_chunk_valid(4));
	KUNIT_EXPECT_FALSE(test, revo_chunk_valid(255));
	KUNIT_EXPECT_FALSE(test, revo_chunk_valid(384));
	KUNIT_EXPECT_FALSE(test, revo_chunk_valid(16384));
}

static void revo_test_geometry_args(struct kunit *test)
{
	struct revo_geometry g;

	KUNIT_EXPECT_EQ(test, revo_geometry_init(&g, 4, 256, 256 * 100), 0);
	KUNIT_EXPECT_EQ(test, g.array_sectors, (u64)4 * 256 * 100);
	KUNIT_EXPECT_TRUE(test, g.members_pow2);
	KUNIT_EXPECT_EQ(test, g.chunk_shift, 8U);

	KUNIT_EXPECT_EQ(test, revo_geometry_init(&g, 3, 256, 256 * 100), 0);
	KUNIT_EXPECT_FALSE(test, g.members_pow2);

	KUNIT_EXPECT_EQ(test, revo_geometry_init(&g, 1, 256, 25600), -EINVAL);
	KUNIT_EXPECT_EQ(test, revo_geometry_init(&g, 9, 256, 25600), -EINVAL);
	KUNIT_EXPECT_EQ(test, revo_geometry_init(&g, 4, 100, 25600), -EINVAL);
	KUNIT_EXPECT_EQ(test, revo_geometry_init(&g, 4, 256, 0), -EINVAL);
	/* not a whole number of chunks */
	KUNIT_EXPECT_EQ(test, revo_geometry_init(&g, 4, 256, 25601), -EINVAL);
}

static void revo_test_geometry_overflow(struct kunit *test)
{
	struct revo_geometry g;
	u64 huge = (U64_MAX >> 1) & ~255ULL;

	KUNIT_EXPECT_EQ(test, revo_geometry_init(&g, 4, 256, huge),
			-EOVERFLOW);
	KUNIT_EXPECT_EQ(test, revo_geometry_init(&g, 8, 256, 1ULL << 52),
			-EOVERFLOW);
	/* 2^50 sectors per member is fine */
	KUNIT_EXPECT_EQ(test, revo_geometry_init(&g, 4, 256, 1ULL << 50), 0);
	KUNIT_EXPECT_EQ(test, g.array_sectors, 1ULL << 52);
}

/* Hand-computed cases for the reference card: 4 members, 128 KiB chunks. */
static void revo_test_map_reference(struct kunit *test)
{
	struct revo_geometry g;
	u64 ms;

	KUNIT_ASSERT_EQ(test, revo_geometry_init(&g, 4, 256, 256 * 1000), 0);

	KUNIT_EXPECT_EQ(test, revo_map(&g, 0, &ms), 0U);
	KUNIT_EXPECT_EQ(test, ms, 0ULL);
	KUNIT_EXPECT_EQ(test, revo_map(&g, 255, &ms), 0U);
	KUNIT_EXPECT_EQ(test, ms, 255ULL);
	KUNIT_EXPECT_EQ(test, revo_map(&g, 256, &ms), 1U);
	KUNIT_EXPECT_EQ(test, ms, 0ULL);
	KUNIT_EXPECT_EQ(test, revo_map(&g, 3 * 256 + 17, &ms), 3U);
	KUNIT_EXPECT_EQ(test, ms, 17ULL);
	/* second stripe starts on member 0 again, one chunk further in */
	KUNIT_EXPECT_EQ(test, revo_map(&g, 4 * 256, &ms), 0U);
	KUNIT_EXPECT_EQ(test, ms, 256ULL);
	KUNIT_EXPECT_EQ(test, revo_map(&g, 4 * 256 + 255, &ms), 0U);
	KUNIT_EXPECT_EQ(test, ms, 511ULL);
	KUNIT_EXPECT_EQ(test, revo_map(&g, 5 * 256, &ms), 1U);
	KUNIT_EXPECT_EQ(test, ms, 256ULL);

	/* last sector of the array is the last sector of the last member */
	KUNIT_EXPECT_EQ(test, revo_map(&g, g.array_sectors - 1, &ms), 3U);
	KUNIT_EXPECT_EQ(test, ms, g.member_data_sectors - 1);
}

static void revo_check_against_model(struct kunit *test, u32 n, u32 chunk,
				     u64 member_data)
{
	struct revo_geometry g;
	u64 state = 0x9e3779b97f4a7c15ULL ^ ((u64)n << 32) ^ chunk;
	unsigned int i;

	KUNIT_ASSERT_EQ(test, revo_geometry_init(&g, n, chunk, member_data), 0);

	for (i = 0; i < 20000; i++) {
		u64 sector, ms, ref_ms;
		u32 m, ref_m;

		if (i < 4096)			/* start of the array */
			sector = i;
		else if (i < 8192)		/* end of the array */
			sector = g.array_sectors - 1 - (i - 4096);
		else
			sector = test_rand(&state) % g.array_sectors;

		m = revo_map(&g, sector, &ms);
		ref_m = ref_map(n, chunk, sector, &ref_ms);
		if (m != ref_m || ms != ref_ms || m >= n ||
		    ms >= g.member_data_sectors ||
		    revo_unmap(&g, m, ms) != sector) {
			KUNIT_EXPECT_EQ(test, m, ref_m);
			KUNIT_EXPECT_EQ(test, ms, ref_ms);
			KUNIT_EXPECT_TRUE(test, ms < g.member_data_sectors);
			KUNIT_EXPECT_EQ(test, revo_unmap(&g, m, ms), sector);
			return;
		}
	}
}

static void revo_test_map_model(struct kunit *test)
{
	static const u32 chunks[] = { 8, 128, 256, 512, 1024, 8192 };
	unsigned int n, c;

	for (n = REVO_MIN_MEMBERS; n <= REVO_MAX_MEMBERS; n++)
		for (c = 0; c < ARRAY_SIZE(chunks); c++) {
			revo_check_against_model(test, n, chunks[c],
						 (u64)chunks[c] * 4099);
			/* far beyond 32 bit sector numbers */
			revo_check_against_model(test, n, chunks[c],
						 1ULL << 44);
		}
}

/* Every array sector maps to a distinct member sector: nothing overlaps. */
static void revo_test_map_bijective(struct kunit *test)
{
	static u8 seen[5][8 * 37];
	struct revo_geometry g;
	u64 sector, ms;
	u32 m;

	memset(seen, 0, sizeof(seen));
	KUNIT_ASSERT_EQ(test, revo_geometry_init(&g, 5, 8, 8 * 37), 0);
	KUNIT_ASSERT_EQ(test, g.array_sectors, (u64)5 * 8 * 37);

	for (sector = 0; sector < g.array_sectors; sector++) {
		m = revo_map(&g, sector, &ms);
		KUNIT_ASSERT_TRUE(test, m < 5 && ms < 8 * 37);
		KUNIT_ASSERT_EQ(test, (int)seen[m][ms], 0);
		seen[m][ms] = 1;
	}
}

static void revo_test_member_data(struct kunit *test)
{
	/* reference card: 1 MiB offset, 128 KiB chunks */
	KUNIT_EXPECT_EQ(test,
			revo_member_data_sectors(REF_DEV_SECTORS, 2048, 256),
			(u64)234439424);
	/* unequal members: the caller passes the smallest one */
	KUNIT_EXPECT_EQ(test, revo_member_data_sectors(10000, 2048, 256),
			(u64)7936);
	KUNIT_EXPECT_EQ(test, revo_member_data_sectors(2048, 2048, 256),
			(u64)0);
	KUNIT_EXPECT_EQ(test, revo_member_data_sectors(100, 2048, 256),
			(u64)0);
	KUNIT_EXPECT_EQ(test, revo_member_data_sectors(2048 + 255, 2048, 256),
			(u64)0);
	KUNIT_EXPECT_EQ(test, revo_member_data_sectors(10000, 2048, 100),
			(u64)0);
}

/*
 * The capacity contradiction from the plan: the PCI name database says
 * "240 GB", the four members report 4 x 111.8 GiB. Capacity must come from
 * what the members report and from nothing else.
 */
static void revo_test_capacity_from_members(struct kunit *test)
{
	struct revo_geometry g;
	u64 data = revo_member_data_sectors(REF_DEV_SECTORS, 2048, 256);

	KUNIT_ASSERT_EQ(test, revo_geometry_init(&g, 4, 256, data), 0);
	KUNIT_EXPECT_EQ(test, g.array_sectors, (u64)937757696);
	/* ~447 GiB, not 240 GB */
	KUNIT_EXPECT_TRUE(test, (g.array_sectors >> 21) == 447);
}

static void test_fill_info(struct revo_sb_info *info, u32 nr, u32 index)
{
	memset(info, 0, sizeof(*info));
	memset(info->array_uuid, 0xa5, REVO_UUID_LEN);
	memset(info->member_uuid, 0x10 + index, REVO_UUID_LEN);
	info->nr_members = nr;
	info->member_index = index;
	info->chunk_sectors = 256;
	info->data_offset = REVO_DATA_OFFSET_DEFAULT;
	info->member_data_sectors =
		revo_member_data_sectors(REF_DEV_SECTORS, 2048, 256);
	info->array_sectors = info->member_data_sectors * nr;
	info->generation = 1;
	info->member_dev_sectors = REF_DEV_SECTORS;
}

static u8 test_buf[REVO_SB_SIZE];

static void revo_test_crc_vector(struct kunit *test)
{
	/* CRC-32C check value, RFC 3720 */
	KUNIT_EXPECT_EQ(test, ~crc32c(~0U, "123456789", 9), 0xe3069283U);
}

static void revo_test_sb_roundtrip(struct kunit *test)
{
	struct revo_sb_info in, out;

	test_fill_info(&in, 4, 2);
	in.copy = 1;
	revo_sb_format(test_buf, &in);

	KUNIT_EXPECT_EQ(test, memcmp(test_buf, "OPENREVO", 8), 0);
	memset(&out, 0, sizeof(out));
	KUNIT_ASSERT_EQ(test,
			(int)revo_sb_parse(test_buf, REF_DEV_SECTORS, &out),
			(int)REVO_SB_OK);
	KUNIT_EXPECT_EQ(test, memcmp(&in, &out, sizeof(in)), 0);
}

static void revo_test_sb_rejects(struct kunit *test)
{
	struct revo_sb_info in, out;
	struct revo_sb *sb = (struct revo_sb *)test_buf;

	/* blank or foreign data is "none", never an error and never a layout */
	memset(test_buf, 0, sizeof(test_buf));
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf, REF_DEV_SECTORS,
						  &out), (int)REVO_SB_NONE);
	memset(test_buf, 0xff, sizeof(test_buf));
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf, REF_DEV_SECTORS,
						  &out), (int)REVO_SB_NONE);

	/* a single flipped bit anywhere in the block */
	test_fill_info(&in, 4, 0);
	revo_sb_format(test_buf, &in);
	test_buf[2000] ^= 0x01;
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf, REF_DEV_SECTORS,
						  &out), (int)REVO_SB_BAD_CSUM);
	test_buf[2000] ^= 0x01;
	test_buf[57] ^= 0x40;
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf, REF_DEV_SECTORS,
						  &out), (int)REVO_SB_BAD_CSUM);

	/* device shrank: still large enough, then one sector too small */
	revo_sb_format(test_buf, &in);
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf,
						  in.data_offset +
						  in.member_data_sectors,
						  &out), (int)REVO_SB_OK);
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf,
						  in.data_offset +
						  in.member_data_sectors - 1,
						  &out),
			(int)REVO_SB_DEV_TOO_SMALL);
	/* device grew: fine, the recorded geometry stays */
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf, REF_DEV_SECTORS * 2,
						  &out), (int)REVO_SB_OK);

	/* correct checksum, implausible contents */
	test_fill_info(&in, 4, 4);			/* index out of range */
	revo_sb_format(test_buf, &in);
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf, REF_DEV_SECTORS,
						  &out), (int)REVO_SB_BAD_FIELDS);
	test_fill_info(&in, 4, 0);
	in.chunk_sectors = 384;				/* not a power of two */
	revo_sb_format(test_buf, &in);
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf, REF_DEV_SECTORS,
						  &out), (int)REVO_SB_BAD_FIELDS);
	test_fill_info(&in, 4, 0);
	in.data_offset = 1024;				/* overlaps the backup copy */
	revo_sb_format(test_buf, &in);
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf, REF_DEV_SECTORS,
						  &out), (int)REVO_SB_BAD_FIELDS);
	test_fill_info(&in, 4, 0);
	in.array_sectors += 256;			/* does not add up */
	revo_sb_format(test_buf, &in);
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf, REF_DEV_SECTORS,
						  &out), (int)REVO_SB_BAD_FIELDS);
	test_fill_info(&in, 4, 0);
	in.member_data_sectors = U64_MAX & ~255ULL;	/* overflow */
	revo_sb_format(test_buf, &in);
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf, REF_DEV_SECTORS,
						  &out), (int)REVO_SB_BAD_FIELDS);
	test_fill_info(&in, 4, 0);
	in.generation = 0;
	revo_sb_format(test_buf, &in);
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf, REF_DEV_SECTORS,
						  &out), (int)REVO_SB_BAD_FIELDS);

	/* unknown version with a valid checksum */
	test_fill_info(&in, 4, 0);
	revo_sb_format(test_buf, &in);
	sb->version = cpu_to_le32(2);
	sb->csum = cpu_to_le32(~crc32c(~0U, sb, REVO_SB_SIZE - 4));
	KUNIT_EXPECT_EQ(test, (int)revo_sb_parse(test_buf, REF_DEV_SECTORS,
						  &out),
			(int)REVO_SB_BAD_VERSION);
}

static void revo_test_sb_select(struct kunit *test)
{
	struct revo_sb_info p, b, out;
	bool degraded;

	test_fill_info(&p, 4, 1);
	b = p;
	b.copy = 1;

	KUNIT_EXPECT_EQ(test, (int)revo_sb_select(REVO_SB_OK, &p, REVO_SB_OK,
						   &b, &out, &degraded),
			(int)REVO_SB_OK);
	KUNIT_EXPECT_FALSE(test, degraded);

	KUNIT_EXPECT_EQ(test, (int)revo_sb_select(REVO_SB_BAD_CSUM, &p,
						   REVO_SB_OK, &b, &out,
						   &degraded),
			(int)REVO_SB_OK);
	KUNIT_EXPECT_TRUE(test, degraded);
	KUNIT_EXPECT_EQ(test, out.member_index, 1U);

	KUNIT_EXPECT_EQ(test, (int)revo_sb_select(REVO_SB_OK, &p, REVO_SB_NONE,
						   &b, &out, &degraded),
			(int)REVO_SB_OK);
	KUNIT_EXPECT_TRUE(test, degraded);

	KUNIT_EXPECT_EQ(test, (int)revo_sb_select(REVO_SB_NONE, &p,
						   REVO_SB_NONE, &b, &out,
						   &degraded),
			(int)REVO_SB_NONE);

	/* one damaged copy and no good one is not "blank" */
	KUNIT_EXPECT_EQ(test, (int)revo_sb_select(REVO_SB_NONE, &p,
						   REVO_SB_BAD_CSUM, &b, &out,
						   &degraded),
			(int)REVO_SB_BAD_CSUM);

	/* two valid copies that disagree are not trusted */
	b.generation = 2;
	KUNIT_EXPECT_EQ(test, (int)revo_sb_select(REVO_SB_OK, &p, REVO_SB_OK,
						   &b, &out, &degraded),
			(int)REVO_SB_BAD_FIELDS);

	/* a primary copy found at the backup location (block copied around) */
	b = p;
	KUNIT_EXPECT_EQ(test, (int)revo_sb_select(REVO_SB_NONE, &p, REVO_SB_OK,
						   &b, &out, &degraded),
			(int)REVO_SB_BAD_FIELDS);
}

static void revo_test_set_validate(struct kunit *test)
{
	struct revo_sb_info infos[4];
	u32 order[REVO_MAX_MEMBERS];
	unsigned int i;

	/* discovered in the order 2, 0, 3, 1 */
	static const u32 found[4] = { 2, 0, 3, 1 };

	for (i = 0; i < 4; i++)
		test_fill_info(&infos[i], 4, found[i]);
	KUNIT_ASSERT_EQ(test, (int)revo_set_validate(infos, 4, order),
			(int)REVO_SET_OK);
	KUNIT_EXPECT_EQ(test, order[0], 1U);
	KUNIT_EXPECT_EQ(test, order[1], 3U);
	KUNIT_EXPECT_EQ(test, order[2], 0U);
	KUNIT_EXPECT_EQ(test, order[3], 2U);

	/* missing member */
	KUNIT_EXPECT_EQ(test, (int)revo_set_validate(infos, 3, order),
			(int)REVO_SET_COUNT);

	/* member of another card */
	memset(infos[2].array_uuid, 0x5a, REVO_UUID_LEN);
	KUNIT_EXPECT_EQ(test, (int)revo_set_validate(infos, 4, order),
			(int)REVO_SET_MIXED_ARRAY);
	test_fill_info(&infos[2], 4, found[2]);

	/* cloned member: same identity twice */
	infos[3] = infos[0];
	KUNIT_EXPECT_EQ(test, (int)revo_set_validate(infos, 4, order),
			(int)REVO_SET_DUP_MEMBER);
	test_fill_info(&infos[3], 4, found[3]);

	/* two different members claim the same slot */
	infos[3].member_index = infos[0].member_index;
	KUNIT_EXPECT_EQ(test, (int)revo_set_validate(infos, 4, order),
			(int)REVO_SET_DUP_INDEX);
	test_fill_info(&infos[3], 4, found[3]);

	infos[1].generation = 7;
	KUNIT_EXPECT_EQ(test, (int)revo_set_validate(infos, 4, order),
			(int)REVO_SET_GENERATION);
	test_fill_info(&infos[1], 4, found[1]);

	infos[1].chunk_sectors = 512;
	KUNIT_EXPECT_EQ(test, (int)revo_set_validate(infos, 4, order),
			(int)REVO_SET_MISMATCH);
}

static struct kunit_case revo_layout_cases[] = {
	KUNIT_CASE(revo_test_chunk_valid),
	KUNIT_CASE(revo_test_geometry_args),
	KUNIT_CASE(revo_test_geometry_overflow),
	KUNIT_CASE(revo_test_map_reference),
	KUNIT_CASE(revo_test_map_model),
	KUNIT_CASE(revo_test_map_bijective),
	KUNIT_CASE(revo_test_member_data),
	KUNIT_CASE(revo_test_capacity_from_members),
	KUNIT_CASE(revo_test_crc_vector),
	KUNIT_CASE(revo_test_sb_roundtrip),
	KUNIT_CASE(revo_test_sb_rejects),
	KUNIT_CASE(revo_test_sb_select),
	KUNIT_CASE(revo_test_set_validate),
	{}
};

static struct kunit_suite revo_layout_suite = {
	.name = "openrevo_layout",
	.test_cases = revo_layout_cases,
};

kunit_test_suite(revo_layout_suite);
