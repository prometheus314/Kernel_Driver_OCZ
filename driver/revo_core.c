// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * OpenRevo - card object, state machine, module entry points.
 *
 * Loading the module changes nothing. Members are only claimed by an
 * explicit scan (or scan_on_load=1), a disk only appears for a complete set
 * with valid OpenRevo metadata, and it is read-only until asked otherwise.
 */
#include <linux/module.h>
#include <linux/blkdev.h>
#include <linux/device.h>
#include <linux/idr.h>
#include <linux/random.h>
#include <linux/slab.h>
#include <linux/stdarg.h>

#include "revo.h"

/* Protects the card list and every state change of a card. */
DEFINE_MUTEX(revo_mutex);
LIST_HEAD(revo_cards);
struct workqueue_struct *revo_wq;
int revo_major;

static DEFINE_IDA(revo_ida);
static bool revo_ready;

const struct class revo_class = {
	.name = REVO_NAME,
};

bool revo_test_mode;
module_param_named(test_mode, revo_test_mode, bool, 0444);
MODULE_PARM_DESC(test_mode, "Enable the test topology providers (virtual devices only)");

bool revo_test_no_chunk_limit;
module_param_named(test_no_chunk_limit, revo_test_no_chunk_limit, bool, 0644);
MODULE_PARM_DESC(test_no_chunk_limit, "test_mode only: do not announce the chunk limit, exercises the split fallback");

static bool revo_scan_on_load;
module_param_named(scan_on_load, revo_scan_on_load, bool, 0444);
MODULE_PARM_DESC(scan_on_load, "Scan for supported cards when the module is loaded");

const char *revo_state_str(enum revo_state state)
{
	switch (state) {
	case REVO_DISCOVERING:	return "DISCOVERING";
	case REVO_VALIDATED:	return "VALIDATED";
	case REVO_LOCKED:	return "LOCKED";
	case REVO_READ_ONLY:	return "READ_ONLY";
	case REVO_ACTIVE:	return "ACTIVE";
	case REVO_FAILED:	return "FAILED";
	case REVO_QUIESCING:	return "QUIESCING";
	case REVO_REMOVED:	return "REMOVED";
	}
	return "?";
}

/* Lock the aggregate. The first reason wins, topology beats metadata. */
void revo_card_set_locked(struct revo_card *card, enum revo_lock_class cls,
			  const char *fmt, ...)
{
	va_list args;

	card->state = REVO_LOCKED;
	if (card->lock_class != REVO_LOCK_NONE)
		return;
	card->lock_class = cls;
	va_start(args, fmt);
	vscnprintf(card->reason, sizeof(card->reason), fmt, args);
	va_end(args);
	dev_warn(&card->dev, "locked: %s\n", card->reason);
}

struct revo_card *revo_card_find_topo(const char *topo_id)
{
	struct revo_card *card;

	lockdep_assert_held(&revo_mutex);
	list_for_each_entry(card, &revo_cards, node)
		if (!strcmp(card->topo_id, topo_id))
			return card;
	return NULL;
}

struct revo_card *revo_card_find_name(const char *name)
{
	struct revo_card *card;

	lockdep_assert_held(&revo_mutex);
	list_for_each_entry(card, &revo_cards, node)
		if (sysfs_streq(dev_name(&card->dev), name))
			return card;
	return NULL;
}

static void revo_io_ref_release(struct percpu_ref *ref)
{
	struct revo_card *card = container_of(ref, struct revo_card, io_ref);

	complete(&card->io_drained);
}

static void revo_card_dev_release(struct device *dev)
{
	struct revo_card *card = dev_to_revo_card(dev);

	revo_io_exit_card(card);
	percpu_ref_exit(&card->io_ref);
	ida_free(&revo_ida, card->index);
	kfree(card);
}

/*
 * Claim one member exclusively. The holder makes the claim race free: from
 * here on the device cannot be mounted or claimed by md, dm or LVM. With
 * bdev_allow_write_mounted=0 the kernel also refuses foreign writers.
 */
static int revo_member_claim(struct revo_card *card,
			     const struct revo_candidate *cand)
{
	blk_mode_t mode = BLK_OPEN_READ | BLK_OPEN_RESTRICT_WRITES;
	struct revo_member *m = &card->members[card->nr_members];
	struct block_device *bdev;
	struct file *file;

	file = bdev_file_open_by_dev(cand->devt, mode | BLK_OPEN_WRITE, card,
				     &revo_holder_ops);
	if (IS_ERR(file) &&
	    (PTR_ERR(file) == -EACCES || PTR_ERR(file) == -EROFS))
		file = bdev_file_open_by_dev(cand->devt, mode, card,
					     &revo_holder_ops);
	if (IS_ERR(file)) {
		revo_card_set_locked(card, REVO_LOCK_TOPOLOGY,
				     "cannot claim member %u:%u on port %u (%ld)",
				     MAJOR(cand->devt), MINOR(cand->devt),
				     cand->port, PTR_ERR(file));
		return PTR_ERR(file);
	}

	bdev = file_bdev(file);
	memset(m, 0, sizeof(*m));
	m->file = file;
	m->bdev = bdev;
	m->devt = cand->devt;
	m->port = cand->port;
	m->dev_sectors = bdev_nr_sectors(bdev);
	m->st_primary = REVO_SB_NONE;
	m->st_backup = REVO_SB_NONE;
	m->st_selected = REVO_SB_NONE;
	card->nr_members++;

	if (bdev_is_partition(bdev))
		revo_card_set_locked(card, REVO_LOCK_TOPOLOGY,
				     "member %pg is a partition", bdev);
	else if (bdev_is_zoned(bdev))
		revo_card_set_locked(card, REVO_LOCK_TOPOLOGY,
				     "member %pg is a zoned device", bdev);
	else if (REVO_SB_SIZE % bdev_logical_block_size(bdev))
		revo_card_set_locked(card, REVO_LOCK_TOPOLOGY,
				     "member %pg: unsupported block size %u",
				     bdev, bdev_logical_block_size(bdev));
	else if (m->dev_sectors < 2 * REVO_DATA_OFFSET_DEFAULT)
		revo_card_set_locked(card, REVO_LOCK_TOPOLOGY,
				     "member %pg is too small", bdev);
	return 0;
}

/* Scratch space of revo_card_evaluate(), too large for the stack. */
struct revo_eval {
	struct revo_member	sorted[REVO_MAX_MEMBERS];
	struct revo_sb_info	infos[REVO_MAX_MEMBERS];
	u32			order[REVO_MAX_MEMBERS];
};

/*
 * Read the metadata of all members and decide what the card is: blank
 * (VALIDATED), a valid array (READ_ONLY, disk created) or not trustworthy
 * (LOCKED). Old data is never interpreted as a new layout.
 */
int revo_card_evaluate(struct revo_card *card)
{
	unsigned int n = card->nr_members, i, blank = 0;
	enum revo_set_status set;
	struct revo_eval *ev;
	bool degraded = false;
	int ret = 0;

	lockdep_assert_held(&revo_mutex);
	if (WARN_ON(card->disk))
		return -EBUSY;

	ev = kmalloc(sizeof(*ev), GFP_KERNEL);
	if (!ev)
		return -ENOMEM;

	for (i = 0; i < n; i++) {
		ret = revo_meta_read(&card->members[i]);
		if (ret)
			goto out;
		if (card->members[i].st_selected == REVO_SB_NONE)
			blank++;
	}

	if (blank == n) {
		card->state = REVO_VALIDATED;
		card->foreign = false;
		for (i = 0; i < n; i++)
			card->foreign |= card->members[i].foreign;
		strscpy(card->reason, card->foreign ?
			"no OpenRevo layout, but foreign data at the metadata locations (see wipefs)" :
			"no OpenRevo layout, explicit initialisation required",
			sizeof(card->reason));
		goto out;
	}

	for (i = 0; i < n; i++) {
		struct revo_member *m = &card->members[i];

		if (m->st_selected != REVO_SB_OK) {
			revo_card_set_locked(card, REVO_LOCK_METADATA,
					     "member %pg: metadata %s (primary %s, backup %s)",
					     m->bdev,
					     revo_sb_status_str(m->st_selected),
					     revo_sb_status_str(m->st_primary),
					     revo_sb_status_str(m->st_backup));
			goto out;
		}
		ev->infos[i] = m->sb;
		degraded |= m->sb_degraded;
	}

	set = revo_set_validate(ev->infos, n, ev->order);
	if (set != REVO_SET_OK) {
		revo_card_set_locked(card, REVO_LOCK_METADATA, "%s",
				     revo_set_status_str(set));
		goto out;
	}

	/* From here on the order comes from the metadata, not from the ports. */
	for (i = 0; i < n; i++) {
		ev->sorted[i] = card->members[ev->order[i]];
		ev->sorted[i].data_offset = ev->sorted[i].sb.data_offset;
	}
	memcpy(card->members, ev->sorted, n * sizeof(ev->sorted[0]));

	ret = revo_geometry_init(&card->geo, n, ev->infos[0].chunk_sectors,
				 ev->infos[0].member_data_sectors);
	if (ret || card->geo.array_sectors != ev->infos[0].array_sectors) {
		revo_card_set_locked(card, REVO_LOCK_METADATA,
				     "metadata describes an impossible geometry");
		ret = 0;
		goto out;
	}

	if (test_bit(REVO_F_MEMBER_DEAD, &card->flags)) {
		ret = -ENODEV;
		goto out;
	}

	ret = revo_block_create(card);
	if (ret) {
		revo_card_set_locked(card, REVO_LOCK_METADATA,
				     "cannot create the disk (%d)", ret);
		goto out;
	}

	card->state = REVO_READ_ONLY;
	card->reason[0] = '\0';
	if (degraded)
		dev_warn(&card->dev,
			 "one metadata copy is missing or damaged on at least one member\n");
	dev_info(&card->dev,
		 "%u members, chunk %u KiB, %llu sectors, read-only\n",
		 n, card->geo.chunk_sectors >> 1,
		 (unsigned long long)card->geo.array_sectors);
out:
	kfree(ev);
	return ret;
}

/* Create a card object for one topology and claim what belongs to it. */
int revo_card_assemble(const struct revo_topology *topo)
{
	struct revo_card *card;
	unsigned int i, n;
	int ret;

	lockdep_assert_held(&revo_mutex);

	card = kzalloc(sizeof(*card), GFP_KERNEL);
	if (!card)
		return -ENOMEM;

	ret = ida_alloc_max(&revo_ida, REVO_MAX_CARDS - 1, GFP_KERNEL);
	if (ret < 0)
		goto err_free;
	card->index = ret;

	init_completion(&card->io_drained);
	ret = percpu_ref_init(&card->io_ref, revo_io_ref_release, 0,
			      GFP_KERNEL);
	if (ret)
		goto err_ida;
	ret = revo_io_init_card(card);
	if (ret)
		goto err_ref;

	INIT_LIST_HEAD(&card->node);
	INIT_WORK(&card->fail_work, revo_fail_work);
	card->state = REVO_DISCOVERING;
	card->expected = topo->expected;
	card->pci = topo->pci;
	strscpy(card->topo_id, topo->id, sizeof(card->topo_id));
	if (revo_test_mode && revo_test_no_chunk_limit)
		set_bit(REVO_F_NO_CHUNK_LIMIT, &card->flags);

	/* From here on revo_card_dev_release() frees everything. */
	device_initialize(&card->dev);
	card->dev.class = &revo_class;
	card->dev.groups = revo_card_groups;
	card->dev.release = revo_card_dev_release;
	ret = dev_set_name(&card->dev, "revo%d", card->index);
	if (!ret)
		ret = device_add(&card->dev);
	if (ret) {
		put_device(&card->dev);
		return ret;
	}
	list_add_tail(&card->node, &revo_cards);

	if (topo->ambiguous)
		revo_card_set_locked(card, REVO_LOCK_TOPOLOGY, "%s",
				     topo->ambiguous);
	else if (topo->nr > REVO_MAX_MEMBERS)
		revo_card_set_locked(card, REVO_LOCK_TOPOLOGY,
				     "%u members found, at most %u supported",
				     topo->nr, REVO_MAX_MEMBERS);
	else if (topo->expected && topo->nr != topo->expected)
		revo_card_set_locked(card, REVO_LOCK_TOPOLOGY,
				     "%u of %u members found", topo->nr,
				     topo->expected);
	else if (topo->nr < REVO_MIN_MEMBERS)
		revo_card_set_locked(card, REVO_LOCK_TOPOLOGY,
				     "%u member(s) found, at least %u needed",
				     topo->nr, REVO_MIN_MEMBERS);

	/* Claim also in the locked case: nobody shall mount a partial set. */
	n = min_t(unsigned int, topo->nr, REVO_MAX_MEMBERS);
	for (i = 0; i < n; i++)
		revo_member_claim(card, &topo->cand[i]);

	if (card->lock_class == REVO_LOCK_NONE) {
		ret = revo_card_evaluate(card);
		if (ret && card->state == REVO_DISCOVERING)
			revo_card_set_locked(card, REVO_LOCK_METADATA,
					     "cannot evaluate the metadata (%d)",
					     ret);
	}

	dev_info(&card->dev, "%s: %s, %u member(s) claimed%s%s\n",
		 card->topo_id, revo_state_str(card->state), card->nr_members,
		 card->reason[0] ? ": " : "", card->reason);
	return 0;

err_ref:
	percpu_ref_exit(&card->io_ref);
err_ida:
	ida_free(&revo_ida, card->index);
err_free:
	kfree(card);
	return ret;
}

/*
 * Explicit initialisation: write OpenRevo v1 metadata to all members. This
 * is the only place where the driver writes to a member on its own, and it
 * only runs on request.
 */
int revo_card_initialize(struct revo_card *card, u32 chunk_sectors)
{
	struct revo_geometry geo;
	struct revo_sb_info info = { };
	unsigned int n = card->nr_members, i;
	u64 min_sectors = U64_MAX, data;
	int ret;

	lockdep_assert_held(&revo_mutex);

	if (card->disk || n < REVO_MIN_MEMBERS)
		return -EINVAL;
	if (card->expected && n != card->expected)
		return -EINVAL;
	if (!revo_chunk_valid(chunk_sectors))
		return -EINVAL;

	for (i = 0; i < n; i++) {
		if (bdev_read_only(card->members[i].bdev))
			return -EROFS;
		min_sectors = min(min_sectors, card->members[i].dev_sectors);
	}
	data = revo_member_data_sectors(min_sectors, REVO_DATA_OFFSET_DEFAULT,
					chunk_sectors);
	ret = revo_geometry_init(&geo, n, chunk_sectors, data);
	if (ret)
		return data ? ret : -ENOSPC;

	do {
		get_random_bytes(info.array_uuid, REVO_UUID_LEN);
	} while (!memchr_inv(info.array_uuid, 0, REVO_UUID_LEN));
	info.nr_members = n;
	info.chunk_sectors = chunk_sectors;
	info.data_offset = REVO_DATA_OFFSET_DEFAULT;
	info.member_data_sectors = data;
	info.array_sectors = geo.array_sectors;
	info.generation = 1;

	dev_notice(&card->dev,
		   "initialising: %u members, chunk %u KiB, %llu sectors\n",
		   n, chunk_sectors >> 1,
		   (unsigned long long)geo.array_sectors);

	/*
	 * The index follows the port order. A card that was locked after its
	 * metadata had been read may be in the old metadata order.
	 */
	for (i = 1; i < n; i++) {
		struct revo_member tmp = card->members[i];
		unsigned int j;

		for (j = i; j > 0 && card->members[j - 1].port > tmp.port; j--)
			card->members[j] = card->members[j - 1];
		card->members[j] = tmp;
	}

	card->lock_class = REVO_LOCK_NONE;
	card->reason[0] = '\0';
	for (i = 0; i < n; i++) {
		struct revo_member *m = &card->members[i];

		do {
			get_random_bytes(info.member_uuid, REVO_UUID_LEN);
		} while (!memchr_inv(info.member_uuid, 0, REVO_UUID_LEN));
		info.member_index = i;
		info.member_dev_sectors = m->dev_sectors;
		ret = revo_meta_write(m, &info);
		if (ret) {
			revo_card_set_locked(card, REVO_LOCK_METADATA,
					     "metadata write failed on %pg (%d)",
					     m->bdev, ret);
			return ret;
		}
	}

	/* Trust only what can be read back. */
	card->state = REVO_DISCOVERING;
	ret = revo_card_evaluate(card);
	if (ret)
		return ret;
	return card->state == REVO_READ_ONLY ? 0 : -EIO;
}

int revo_card_set_writable(struct revo_card *card, bool writable)
{
	unsigned int i;

	lockdep_assert_held(&revo_mutex);

	if (card->state != REVO_READ_ONLY && card->state != REVO_ACTIVE)
		return -EINVAL;
	if (writable && card->state == REVO_ACTIVE)
		return 0;
	if (!writable && card->state == REVO_READ_ONLY)
		return 0;

	if (writable) {
		if (test_bit(REVO_F_MEMBER_DEAD, &card->flags))
			return -ENODEV;
		for (i = 0; i < card->nr_members; i++)
			if (bdev_read_only(card->members[i].bdev))
				return -EROFS;
		set_disk_ro(card->disk, false);
		WRITE_ONCE(card->writable, true);
		card->state = REVO_ACTIVE;
	} else {
		/* Do not pull write access from under a user of the disk. */
		if (disk_openers(card->disk))
			return -EBUSY;
		WRITE_ONCE(card->writable, false);
		set_disk_ro(card->disk, true);
		card->state = REVO_READ_ONLY;
	}
	dev_notice(&card->dev, "now %s\n", revo_state_str(card->state));
	return 0;
}

/* Tear down a card without a disk so that it can be assembled afresh. */
static int revo_replace_diskless(const char *topo_id)
{
	struct revo_card *card;
	LIST_HEAD(dead);
	int ret = 0;

	mutex_lock(&revo_mutex);
	card = revo_card_find_topo(topo_id);
	if (card) {
		if (card->disk)
			ret = -EEXIST;
		else
			revo_card_teardown(card, false, &dead);
	}
	mutex_unlock(&revo_mutex);
	revo_cards_destroy(&dead);
	return ret;
}

static int revo_scan(void)
{
	struct revo_topology *topos;
	struct revo_card *card, *tmp;
	LIST_HEAD(dead);
	int nr, i, ret = 0;

	topos = kcalloc(REVO_MAX_CARDS, sizeof(*topos), GFP_KERNEL);
	if (!topos)
		return -ENOMEM;

	/* Wait for asynchronous probing instead of sleeping for a guess. */
	wait_for_device_probe();
	nr = revo_discover_pci(topos, REVO_MAX_CARDS);
	if (nr < 0) {
		ret = nr;
		goto out;
	}

	/*
	 * Cards with a disk are left alone. Cards without one are rebuilt if
	 * their topology changed (members appeared late or went away).
	 */
	mutex_lock(&revo_mutex);
	list_for_each_entry_safe(card, tmp, &revo_cards, node) {
		const struct revo_topology *topo = NULL;

		if (!card->pci || card->disk)
			continue;
		for (i = 0; i < nr; i++)
			if (!strcmp(topos[i].id, card->topo_id))
				topo = &topos[i];
		if (!topo || !revo_topology_matches(card, topo))
			revo_card_teardown(card, false, &dead);
	}
	mutex_unlock(&revo_mutex);
	revo_cards_destroy(&dead);

	mutex_lock(&revo_mutex);
	for (i = 0; i < nr; i++) {
		if (revo_card_find_topo(topos[i].id))
			continue;
		ret = revo_card_assemble(&topos[i]);
		if (ret)
			break;
	}
	mutex_unlock(&revo_mutex);
out:
	kfree(topos);
	return ret;
}

static int revo_param_scan(const char *val, const struct kernel_param *kp)
{
	if (!revo_ready)
		return -EBUSY;
	return revo_scan();
}

static int revo_param_release(const char *val, const struct kernel_param *kp)
{
	if (!revo_ready)
		return -EBUSY;
	return revo_card_release(val);
}

/* "<card> <array uuid>" */
static int revo_param_destroy(const char *val, const struct kernel_param *kp)
{
	char buf[80], *p, *name;

	if (!revo_ready)
		return -EBUSY;
	if (strscpy(buf, val, sizeof(buf)) < 0)
		return -EINVAL;
	p = strim(buf);
	name = strsep(&p, " ");
	if (!p)
		return -EINVAL;
	return revo_card_destroy(name, strim(p));
}

static int revo_assemble_test(struct revo_topology *topo)
{
	int ret;

	ret = revo_replace_diskless(topo->id);
	if (ret)
		return ret;
	mutex_lock(&revo_mutex);
	ret = revo_card_find_topo(topo->id) ? -EEXIST :
					      revo_card_assemble(topo);
	mutex_unlock(&revo_mutex);
	return ret;
}

/* "<host number> [<expected members>]": treat one SCSI host as a card. */
static int revo_param_test_scsi_host(const char *val,
				     const struct kernel_param *kp)
{
	struct revo_topology *topo;
	unsigned int host, expected = 0;
	int ret;

	if (!revo_ready || !revo_test_mode)
		return -EPERM;
	if (sscanf(val, "%u %u", &host, &expected) < 1)
		return -EINVAL;

	topo = kzalloc(sizeof(*topo), GFP_KERNEL);
	if (!topo)
		return -ENOMEM;
	wait_for_device_probe();
	ret = revo_discover_scsi_host(host, expected, topo);
	if (!ret)
		ret = revo_assemble_test(topo);
	kfree(topo);
	return ret;
}

/* "<path> <path> ...": explicit member list, port number = position. */
static int revo_param_test_manual(const char *val,
				  const struct kernel_param *kp)
{
	struct revo_topology *topo;
	char *paths;
	int ret;

	if (!revo_ready || !revo_test_mode)
		return -EPERM;

	topo = kzalloc(sizeof(*topo), GFP_KERNEL);
	paths = kstrdup(val, GFP_KERNEL);
	if (!topo || !paths) {
		ret = -ENOMEM;
		goto out;
	}
	ret = revo_discover_manual(paths, topo);
	if (!ret)
		ret = revo_assemble_test(topo);
out:
	kfree(paths);
	kfree(topo);
	return ret;
}

static const struct kernel_param_ops revo_scan_ops = {
	.set = revo_param_scan,
};

static const struct kernel_param_ops revo_release_ops = {
	.set = revo_param_release,
};

static const struct kernel_param_ops revo_destroy_ops = {
	.set = revo_param_destroy,
};

static const struct kernel_param_ops revo_test_scsi_host_ops = {
	.set = revo_param_test_scsi_host,
};

static const struct kernel_param_ops revo_test_manual_ops = {
	.set = revo_param_test_manual,
};

module_param_cb(scan, &revo_scan_ops, NULL, 0200);
MODULE_PARM_DESC(scan, "Write anything: scan for supported cards and claim their members");
module_param_cb(release, &revo_release_ops, NULL, 0200);
MODULE_PARM_DESC(release, "Write a card name (revoN): remove the aggregate and release its members");
module_param_cb(destroy, &revo_destroy_ops, NULL, 0200);
MODULE_PARM_DESC(destroy, "Write '<revoN> <array uuid>': erase the metadata of a read-only, unused array and release its members");
module_param_cb(test_scsi_host, &revo_test_scsi_host_ops, NULL, 0200);
MODULE_PARM_DESC(test_scsi_host, "test_mode only: '<host> [<expected>]', treat a SCSI host as a card");
module_param_cb(test_manual, &revo_test_manual_ops, NULL, 0200);
MODULE_PARM_DESC(test_manual, "test_mode only: list of block device paths forming a card");

static int __init revo_init(void)
{
	int ret;

	/*
	 * Rare work only (member failure, the data part of PREFLUSH writes).
	 * Unbound: newer kernels insist on an explicit choice between
	 * WQ_PERCPU and WQ_UNBOUND, and only the latter exists everywhere.
	 */
	revo_wq = alloc_workqueue("openrevo", WQ_UNBOUND | WQ_MEM_RECLAIM, 0);
	if (!revo_wq)
		return -ENOMEM;

	ret = class_register(&revo_class);
	if (ret)
		goto err_wq;

	ret = register_blkdev(0, "revo");
	if (ret < 0)
		goto err_class;
	revo_major = ret;

	pr_info("openrevo %s loaded%s\n", REVO_VERSION,
		revo_test_mode ? " (TEST MODE)" : "");

	revo_ready = true;
	if (revo_scan_on_load)
		revo_scan();
	return 0;

err_class:
	class_unregister(&revo_class);
err_wq:
	destroy_workqueue(revo_wq);
	return ret;
}

static void __exit revo_exit(void)
{
	revo_ready = false;
	revo_release_all();
	destroy_workqueue(revo_wq);
	unregister_blkdev(revo_major, "revo");
	class_unregister(&revo_class);
	ida_destroy(&revo_ida);
}

module_init(revo_init);
module_exit(revo_exit);

MODULE_DESCRIPTION("OpenRevo: one striped disk per OCZ RevoDrive PCIe card");
MODULE_AUTHOR("Melowsyne Unipessoal Lda");
MODULE_LICENSE("GPL");
MODULE_VERSION(REVO_VERSION);
