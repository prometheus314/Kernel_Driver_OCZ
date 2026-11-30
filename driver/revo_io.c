// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * OpenRevo - I/O path.
 *
 * READ/WRITE: the block layer splits at chunk boundaries (chunk_sectors in
 * the queue limits), so every bio hits exactly one member. The bio is
 * remapped in place and passed down: no clone, no completion hook, no
 * allocation, no lock. The design follows the remap path of
 * drivers/md/raid0.c; no code was copied from it (see docs/PROVENANCE.md).
 *
 * FLUSH is fanned out to all members; this is the only regular path that
 * allocates.
 */
#include <linux/bio.h>
#include <linux/blkdev.h>
#include <linux/gfp.h>
#include <linux/mm.h>

#include "revo.h"

/* Context of a write that carries REQ_PREFLUSH together with data. */
struct revo_flush {
	struct revo_card	*card;
	struct bio		*orig;
	struct work_struct	work;
	struct bio		bio;	/* must be last: bio_set front pad */
};

static inline void revo_remap(struct revo_card *card, struct bio *bio)
{
	const struct revo_member *m;
	u64 msec;

	m = &card->members[revo_map(&card->geo, bio->bi_iter.bi_sector, &msec)];
	bio_set_dev(bio, m->bdev);
	bio->bi_iter.bi_sector = msec + m->data_offset;
}

/*
 * Remap @bio and pass it down. Bios that cross a chunk boundary although the
 * queue limits forbid it are split here; with correct limits this fallback
 * never runs.
 */
static void revo_map_and_submit(struct revo_card *card, struct bio *bio)
{
	unsigned int chunk_off = bio->bi_iter.bi_sector & card->geo.chunk_mask;
	unsigned int sectors = bio_sectors(bio);

	if (unlikely(chunk_off + sectors > card->geo.chunk_sectors)) {
		bool nowait = bio->bi_opf & REQ_NOWAIT;
		struct bio *split;

		split = bio_split(bio, card->geo.chunk_sectors - chunk_off,
				  nowait ? GFP_NOWAIT : GFP_NOIO,
				  &card->split_bs);
		if (IS_ERR_OR_NULL(split)) {
			if (nowait)
				bio_wouldblock_error(bio);
			else
				bio_io_error(bio);
			return;
		}
		atomic64_inc(&card->stat_split_fallback);
		bio_chain(split, bio);
		/* The remainder re-enters revo_submit_bio(). */
		submit_bio_noacct(bio);
		bio = split;
	}

	revo_remap(card, bio);
	submit_bio_noacct(bio);
}

/* Send an empty flush to every member, chained to @parent. */
static void revo_flush_members(struct revo_card *card, struct bio *parent)
{
	unsigned int i;

	for (i = 0; i < card->geo.nr_members; i++) {
		struct bio *clone;

		clone = bio_alloc_bioset(card->members[i].bdev, 0,
					 REQ_OP_WRITE | REQ_PREFLUSH | REQ_SYNC,
					 GFP_NOIO, &card->clone_bs);
		bio_chain(clone, parent);
		submit_bio_noacct(clone);
	}
}

static void revo_preflush_work(struct work_struct *work)
{
	struct revo_flush *fl = container_of(work, struct revo_flush, work);
	struct revo_card *card = fl->card;
	struct bio *orig = fl->orig;

	bio_put(&fl->bio);
	orig->bi_opf &= ~REQ_PREFLUSH;
	revo_map_and_submit(card, orig);
	percpu_ref_put(&card->io_ref);
}

static void revo_preflush_endio(struct bio *bio)
{
	struct revo_flush *fl = bio->bi_private;
	struct revo_card *card = fl->card;

	if (bio->bi_status) {
		struct bio *orig = fl->orig;

		/* No successful completion before the required persistence. */
		orig->bi_status = bio->bi_status;
		bio_put(bio);
		bio_endio(orig);
		percpu_ref_put(&card->io_ref);
		return;
	}
	/* Completion context may be atomic; the data bio needs a process. */
	queue_work(revo_wq, &fl->work);
}

static void revo_handle_flush(struct revo_card *card, struct bio *bio)
{
	struct revo_flush *fl;
	struct bio *parent;

	/* The fan-out allocates; a NOWAIT caller must retry in a context that may block. */
	if (unlikely(bio->bi_opf & REQ_NOWAIT)) {
		bio_wouldblock_error(bio);
		return;
	}

	if (!bio_sectors(bio)) {
		atomic64_inc(&card->stat_flush);
		revo_flush_members(card, bio);
		bio_endio(bio);
		return;
	}

	/*
	 * Write with PREFLUSH: flush all members first, then send the data
	 * without PREFLUSH to its member. REQ_FUA stays on the data bio.
	 */
	atomic64_inc(&card->stat_preflush_data);
	parent = bio_alloc_bioset(card->disk->part0, 0,
				  REQ_OP_WRITE | REQ_PREFLUSH | REQ_SYNC,
				  GFP_NOIO, &card->flush_bs);
	fl = container_of(parent, struct revo_flush, bio);
	fl->card = card;
	fl->orig = bio;
	INIT_WORK(&fl->work, revo_preflush_work);
	parent->bi_private = fl;
	parent->bi_end_io = revo_preflush_endio;

	/* Dropped when the data bio has been passed down or failed. */
	percpu_ref_get(&card->io_ref);
	revo_flush_members(card, parent);
	bio_endio(parent);
}

void revo_submit_bio(struct bio *bio)
{
	struct revo_card *card = bio->bi_bdev->bd_disk->private_data;

	if (unlikely(!percpu_ref_tryget_live(&card->io_ref))) {
		bio_io_error(bio);
		return;
	}

	switch (bio_op(bio)) {
	case REQ_OP_READ:
		break;
	case REQ_OP_WRITE:
		/* An empty flush changes nothing and is allowed read-only. */
		if (unlikely(!READ_ONCE(card->writable) && bio_sectors(bio))) {
			atomic64_inc(&card->stat_rejected);
			bio->bi_status = BLK_STS_PROTECTION;
			bio_endio(bio);
			goto out;
		}
		break;
	default:
		/* DISCARD, WRITE ZEROES, ...: not part of 1.0. */
		atomic64_inc(&card->stat_rejected);
		bio->bi_status = BLK_STS_NOTSUPP;
		bio_endio(bio);
		goto out;
	}

	bio = bio_split_to_limits(bio);
	if (!bio)
		goto out;

	if (unlikely(bio->bi_opf & REQ_PREFLUSH))
		revo_handle_flush(card, bio);
	else
		revo_map_and_submit(card, bio);
out:
	percpu_ref_put(&card->io_ref);
}

int revo_io_init_card(struct revo_card *card)
{
	int ret;

	ret = bioset_init(&card->split_bs, BIO_POOL_SIZE, 0, 0);
	if (ret)
		return ret;
	/*
	 * Several clones are allocated before any of them is dispatched
	 * (they queue up on current->bio_list), hence the rescuer.
	 */
	ret = bioset_init(&card->clone_bs, 2 * REVO_MAX_MEMBERS, 0,
			  BIOSET_NEED_RESCUER);
	if (ret)
		goto err_split;
	ret = bioset_init(&card->flush_bs, BIO_POOL_SIZE,
			  offsetof(struct revo_flush, bio), 0);
	if (ret)
		goto err_clone;
	card->biosets_ready = true;
	return 0;

err_clone:
	bioset_exit(&card->clone_bs);
err_split:
	bioset_exit(&card->split_bs);
	return ret;
}

void revo_io_exit_card(struct revo_card *card)
{
	if (!card->biosets_ready)
		return;
	bioset_exit(&card->flush_bs);
	bioset_exit(&card->clone_bs);
	bioset_exit(&card->split_bs);
	card->biosets_ready = false;
}

/* Synchronous metadata I/O, cold path only. */
static int revo_meta_io(struct block_device *bdev, sector_t sector,
			struct page *page, blk_opf_t opf)
{
	struct bio_vec bvec;
	struct bio bio;
	int ret;

	bio_init(&bio, bdev, &bvec, 1, opf);
	bio.bi_iter.bi_sector = sector;
	__bio_add_page(&bio, page, REVO_SB_SIZE, 0);
	ret = submit_bio_wait(&bio);
	bio_uninit(&bio);
	return ret;
}

static enum revo_sb_status revo_meta_read_one(struct revo_member *m,
					      sector_t sector,
					      struct page *page,
					      struct revo_sb_info *info)
{
	enum revo_sb_status st;

	if (sector + REVO_SB_SECTORS > m->dev_sectors)
		return REVO_SB_NONE;
	if (revo_meta_io(m->bdev, sector, page, REQ_OP_READ | REQ_SYNC))
		return REVO_SB_IO_ERROR;
	st = revo_sb_parse(page_address(page), m->dev_sectors, info);
	/* Somebody else's metadata (md, LVM, a file system) may live here. */
	if (st == REVO_SB_NONE &&
	    memchr_inv(page_address(page), 0, REVO_SB_SIZE))
		m->foreign = true;
	return st;
}

/* Read and judge both metadata copies of one member. */
int revo_meta_read(struct revo_member *m)
{
	struct revo_sb_info primary, backup;
	struct page *page;

	page = alloc_page(GFP_KERNEL);
	if (!page)
		return -ENOMEM;

	m->foreign = false;
	m->st_primary = revo_meta_read_one(m, REVO_SB_PRIMARY_SECTOR, page,
					   &primary);
	m->st_backup = revo_meta_read_one(m, REVO_SB_BACKUP_SECTOR, page,
					  &backup);
	m->st_selected = revo_sb_select(m->st_primary, &primary, m->st_backup,
					&backup, &m->sb, &m->sb_degraded);
	__free_page(page);
	return 0;
}

/* Write both copies, backup first, and make them durable. */
int revo_meta_write(struct revo_member *m, const struct revo_sb_info *info)
{
	static const sector_t where[] = {
		REVO_SB_BACKUP_SECTOR, REVO_SB_PRIMARY_SECTOR,
	};
	struct revo_sb_info copy = *info;
	struct page *page;
	unsigned int i;
	int ret = 0;

	page = alloc_page(GFP_KERNEL);
	if (!page)
		return -ENOMEM;

	for (i = 0; i < ARRAY_SIZE(where) && !ret; i++) {
		copy.copy = where[i] == REVO_SB_BACKUP_SECTOR;
		revo_sb_format(page_address(page), &copy);
		ret = revo_meta_io(m->bdev, where[i], page,
				   REQ_OP_WRITE | REQ_SYNC | REQ_FUA);
	}
	__free_page(page);
	if (!ret)
		ret = blkdev_issue_flush(m->bdev);
	return ret;
}

/* Zero both copies, primary first: a half-erased member no longer validates. */
int revo_meta_erase(struct revo_member *m)
{
	static const sector_t where[] = {
		REVO_SB_PRIMARY_SECTOR, REVO_SB_BACKUP_SECTOR,
	};
	struct page *page;
	unsigned int i;
	int ret = 0;

	page = alloc_page(GFP_KERNEL | __GFP_ZERO);
	if (!page)
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(where) && !ret; i++)
		ret = revo_meta_io(m->bdev, where[i], page,
				   REQ_OP_WRITE | REQ_SYNC | REQ_FUA);
	__free_page(page);
	if (!ret)
		ret = blkdev_issue_flush(m->bdev);
	return ret;
}
