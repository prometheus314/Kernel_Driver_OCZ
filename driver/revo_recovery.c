// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * OpenRevo - member failure, quiesce and removal.
 *
 * Error handling proper (timeouts, resets, retries) stays in SCSI EH and
 * libata. A dead member kills the whole array: there is no degraded RAID0.
 */
#include <linux/blkdev.h>
#include <linux/device.h>
#include <linux/idr.h>

#include "revo.h"

/* Fail new I/O from now on. Safe from any context, idempotent. */
static void revo_card_kill_io(struct revo_card *card)
{
	if (!test_and_set_bit(REVO_F_KILLED, &card->flags))
		percpu_ref_kill(&card->io_ref);
}

/*
 * A member is going away (hot unplug, PCI removal, SCSI offline + delete).
 * Called by the block layer with bdev->bd_holder_lock held; the callee has
 * to drop it.
 */
static void revo_member_mark_dead(struct block_device *bdev, bool surprise)
{
	struct revo_card *card = bdev->bd_holder;

	set_bit(REVO_F_MEMBER_DEAD, &card->flags);
	revo_card_kill_io(card);
	dev_err(&card->dev, "member %pg %s, array failed\n", bdev,
		surprise ? "vanished" : "was removed");

	/*
	 * The claim keeps the card alive until bd_holder_lock is dropped;
	 * the work carries its own reference beyond that.
	 */
	get_device(&card->dev);
	if (!queue_work(revo_wq, &card->fail_work))
		put_device(&card->dev);
	mutex_unlock(&bdev->bd_holder_lock);
}

static void revo_member_sync(struct block_device *bdev)
{
	/* Nothing cached here; the file system on the aggregate syncs itself. */
	mutex_unlock(&bdev->bd_holder_lock);
}

const struct blk_holder_ops revo_holder_ops = {
	.mark_dead	= revo_member_mark_dead,
	.sync		= revo_member_sync,
};

void revo_fail_work(struct work_struct *work)
{
	struct revo_card *card = container_of(work, struct revo_card,
					      fail_work);
	LIST_HEAD(dead);

	mutex_lock(&revo_mutex);
	if (card->state != REVO_REMOVED && card->state != REVO_QUIESCING) {
		card->state = REVO_FAILED;
		revo_card_teardown(card, true, &dead);
	}
	mutex_unlock(&revo_mutex);

	revo_cards_destroy(&dead);
	put_device(&card->dev);		/* from revo_member_mark_dead() */
}

/**
 * revo_card_teardown - stop a card and release its members
 * @card: the card, in any state
 * @failed: a member died; mark the disk dead instead of removing it cleanly
 * @dead: list the card is moved to; pass it to revo_cards_destroy() after
 *        dropping revo_mutex
 *
 * Order: no new I/O, wait for I/O inside the driver, wait for I/O in flight
 * on the members, only then give the members back.
 */
void revo_card_teardown(struct revo_card *card, bool failed,
			struct list_head *dead)
{
	unsigned int i;

	lockdep_assert_held(&revo_mutex);

	card->state = REVO_QUIESCING;
	WRITE_ONCE(card->writable, false);

	if (card->disk) {
		if (failed)
			blk_mark_disk_dead(card->disk);
		del_gendisk(card->disk);
	}

	revo_card_kill_io(card);
	wait_for_completion(&card->io_drained);

	for (i = 0; i < card->nr_members; i++) {
		struct revo_member *m = &card->members[i];

		if (!m->file)
			continue;
		revo_compat_drain_queue(bdev_get_queue(m->bdev));
		bdev_fput(m->file);
		m->file = NULL;
		m->bdev = NULL;
	}

	if (card->disk) {
		put_disk(card->disk);
		card->disk = NULL;
	}

	card->state = REVO_REMOVED;
	list_move(&card->node, dead);
}

/*
 * Unregister torn-down cards. Must run without revo_mutex: device_del()
 * waits for sysfs handlers, and those take revo_mutex.
 */
void revo_cards_destroy(struct list_head *dead)
{
	struct revo_card *card, *tmp;

	list_for_each_entry_safe(card, tmp, dead, node) {
		list_del_init(&card->node);
		/* A pending fail_work holds its own reference and is a no-op. */
		device_unregister(&card->dev);
	}
}

/* Orderly release on request. Refused while the disk is in use. */
int revo_card_release(const char *name)
{
	struct revo_card *card;
	LIST_HEAD(dead);
	int ret = 0;

	mutex_lock(&revo_mutex);
	card = revo_card_find_name(name);
	if (!card)
		ret = -ENODEV;
	else if (card->disk && disk_openers(card->disk))
		ret = -EBUSY;
	else
		revo_card_teardown(card, false, &dead);
	mutex_unlock(&revo_mutex);

	revo_cards_destroy(&dead);
	return ret;
}

/*
 * Give up an array for good: erase the OpenRevo metadata of all members and
 * release them. Only for a read-only array that nobody has open, and only
 * with the array UUID as confirmation. The data area is not touched; the
 * members are blank for the next scan and can be initialised anew, e.g.
 * with a different chunk size.
 */
int revo_card_destroy(const char *name, const char *confirm)
{
	struct revo_card *card;
	LIST_HEAD(dead);
	char uuid[40];
	unsigned int i;
	int ret = 0;

	mutex_lock(&revo_mutex);
	card = revo_card_find_name(name);
	if (!card) {
		ret = -ENODEV;
		goto out;
	}
	if (card->state != REVO_READ_ONLY || !card->disk) {
		ret = -EINVAL;
		goto out;
	}
	if (disk_openers(card->disk)) {
		ret = -EBUSY;
		goto out;
	}
	snprintf(uuid, sizeof(uuid), "%pUb", card->members[0].sb.array_uuid);
	if (strcmp(confirm, uuid)) {
		ret = -EPERM;
		goto out;
	}

	dev_warn(&card->dev, "destroying array %s on request\n", uuid);
	for (i = 0; i < card->geo.nr_members; i++) {
		int err = revo_meta_erase(&card->members[i]);

		if (err) {
			dev_err(&card->dev, "member %u: erasing metadata failed: %d\n",
				i, err);
			ret = ret ? : err;
		}
	}
	revo_card_teardown(card, false, &dead);
out:
	mutex_unlock(&revo_mutex);
	revo_cards_destroy(&dead);
	return ret;
}

void revo_release_all(void)
{
	struct revo_card *card, *tmp;
	LIST_HEAD(dead);

	mutex_lock(&revo_mutex);
	list_for_each_entry_safe(card, tmp, &revo_cards, node)
		revo_card_teardown(card, false, &dead);
	mutex_unlock(&revo_mutex);

	revo_cards_destroy(&dead);
}
