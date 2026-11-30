// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * OpenRevo - gendisk and queue limits of the aggregate.
 */
#include <linux/blkdev.h>
#include <linux/module.h>

#include "revo.h"

static void revo_free_disk(struct gendisk *disk)
{
	struct revo_card *card = disk->private_data;

	/* Pairs with get_device() in revo_block_create(). */
	put_device(&card->dev);
}

static const struct block_device_operations revo_fops = {
	.owner		= THIS_MODULE,
	.submit_bio	= revo_submit_bio,
	.free_disk	= revo_free_disk,
};

/*
 * Limits are derived from the members with the stacking helpers. Only what
 * the striping itself defines is set by hand.
 */
static void revo_set_limits(struct revo_card *card, struct queue_limits *lim)
{
	const struct revo_geometry *g = &card->geo;
	unsigned int i;

	blk_set_stacking_limits(lim);
	/* Cleared again by the stacking if a member cannot do NOWAIT. */
	lim->features |= BLK_FEAT_NOWAIT;
	lim->io_min = g->chunk_sectors << SECTOR_SHIFT;
	lim->io_opt = lim->io_min * g->nr_members;
	if (!test_bit(REVO_F_NO_CHUNK_LIMIT, &card->flags))
		lim->chunk_sectors = g->chunk_sectors;

	for (i = 0; i < g->nr_members; i++)
		queue_limits_stack_bdev(lim, card->members[i].bdev,
					card->members[i].data_offset,
					dev_name(&card->dev));

	/* DISCARD/TRIM, WRITE ZEROES and friends are not part of 1.0. */
	lim->max_hw_discard_sectors = 0;
	lim->max_user_discard_sectors = 0;
	lim->max_secure_erase_sectors = 0;
	lim->max_write_zeroes_sectors = 0;
	revo_compat_clear_wzeroes_unmap(lim);
}

/* Create the read-only disk for a card with a validated layout. */
int revo_block_create(struct revo_card *card)
{
	struct queue_limits lim;
	struct gendisk *disk;
	int ret;

	lockdep_assert_held(&revo_mutex);

	revo_set_limits(card, &lim);
	disk = blk_alloc_disk(&lim, NUMA_NO_NODE);
	if (IS_ERR(disk))
		return PTR_ERR(disk);

	disk->major = revo_major;
	disk->first_minor = card->index * REVO_MINORS;
	disk->minors = REVO_MINORS;
	disk->fops = &revo_fops;
	disk->private_data = card;
	snprintf(disk->disk_name, sizeof(disk->disk_name), "revo%d",
		 card->index);
	set_capacity(disk, card->geo.array_sectors);
	set_disk_ro(disk, true);

	/* The disk may outlive the card's teardown while it is still open. */
	get_device(&card->dev);
	card->disk = disk;
	WRITE_ONCE(card->writable, false);

	ret = device_add_disk(&card->dev, disk, NULL);
	if (ret) {
		/* ->free_disk() only runs for disks that were added. */
		card->disk = NULL;
		put_disk(disk);
		put_device(&card->dev);
		return ret;
	}
	return 0;
}
