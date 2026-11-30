/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * OpenRevo - one logical disk per OCZ RevoDrive PCIe card.
 *
 * Stand-alone stacking driver on top of the sd block devices that the
 * unmodified mvsas driver provides. See OCZ_PLAN.md.
 */
#ifndef REVO_H
#define REVO_H

#include <linux/types.h>
#include <linux/atomic.h>
#include <linux/bio.h>
#include <linux/blkdev.h>
#include <linux/completion.h>
#include <linux/device.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/percpu-refcount.h>
#include <linux/workqueue.h>

#include "revo_compat.h"
#include "revo_layout.h"

#define REVO_NAME		"openrevo"
#define REVO_VERSION		"0.6.0"
#define REVO_MAX_CARDS		16
#define REVO_MINORS		16
#define REVO_TOPO_ID_LEN	48
#define REVO_REASON_LEN		96

/*
 * DISCOVERING -> VALIDATED -> READ_ONLY -> ACTIVE
 *
 * VALIDATED: topology complete and unambiguous, members claimed, no OpenRevo
 *            layout yet. No disk. Explicit initialisation is possible.
 * LOCKED:    incomplete or ambiguous topology, or untrustworthy metadata.
 *            Members stay claimed, no disk.
 * READ_ONLY: valid layout, disk exists, every write is rejected.
 * ACTIVE:    as READ_ONLY, writes allowed after an explicit request.
 * FAILED:    a member died. Transient; teardown follows immediately.
 * QUIESCING: teardown in progress.
 * REMOVED:   torn down, object waits for its last reference.
 */
enum revo_state {
	REVO_DISCOVERING,
	REVO_VALIDATED,
	REVO_LOCKED,
	REVO_READ_ONLY,
	REVO_ACTIVE,
	REVO_FAILED,
	REVO_QUIESCING,
	REVO_REMOVED,
};

enum revo_lock_class {
	REVO_LOCK_NONE,
	REVO_LOCK_TOPOLOGY,	/* never initialisable */
	REVO_LOCK_METADATA,	/* initialisable with the stronger confirmation */
};

enum {
	REVO_F_KILLED,		/* io_ref has been killed */
	REVO_F_MEMBER_DEAD,	/* a member reported mark_dead */
	REVO_F_NO_CHUNK_LIMIT,	/* test: exercise the split fallback */
};

struct revo_member {
	/* hot */
	struct block_device	*bdev;
	sector_t		data_offset;
	/* cold */
	struct file		*file;
	dev_t			devt;
	u32			port;
	u64			dev_sectors;
	enum revo_sb_status	st_primary;
	enum revo_sb_status	st_backup;
	enum revo_sb_status	st_selected;
	bool			sb_degraded;
	bool			foreign;	/* non-zero, non-OpenRevo data at a metadata location */
	struct revo_sb_info	sb;
};

struct revo_card {
	/* hot: read-only in the I/O path */
	struct percpu_ref	io_ref;
	bool			writable;
	struct revo_geometry	geo;
	struct revo_member	members[REVO_MAX_MEMBERS];
	struct bio_set		split_bs;	/* defensive split fallback */
	struct bio_set		clone_bs;	/* per-member flush clones */
	struct bio_set		flush_bs;	/* PREFLUSH+data contexts */

	/* cold: protected by revo_mutex unless noted */
	struct device		dev;
	struct gendisk		*disk;
	struct list_head	node;
	enum revo_state		state;
	enum revo_lock_class	lock_class;
	char			reason[REVO_REASON_LEN];
	char			topo_id[REVO_TOPO_ID_LEN];
	int			index;
	unsigned int		nr_members;
	unsigned int		expected;
	bool			pci;
	bool			foreign;	/* a blank card with foreign metadata */
	bool			biosets_ready;
	unsigned long		flags;		/* REVO_F_*, atomic bitops */
	struct completion	io_drained;
	struct work_struct	fail_work;
	atomic64_t		stat_flush;
	atomic64_t		stat_preflush_data;
	atomic64_t		stat_split_fallback;
	atomic64_t		stat_rejected;
};

#define dev_to_revo_card(d)	container_of(d, struct revo_card, dev)

/* One candidate set as produced by a topology provider. */
struct revo_candidate {
	dev_t	devt;
	u32	port;
};

struct revo_topology {
	char			id[REVO_TOPO_ID_LEN];
	unsigned int		expected;	/* 0: take what is there */
	unsigned int		nr;		/* may exceed REVO_MAX_MEMBERS */
	bool			pci;
	const char		*ambiguous;	/* reason, or NULL */
	struct revo_candidate	cand[REVO_MAX_MEMBERS];
};

/* revo_core.c */
extern struct mutex revo_mutex;
extern struct list_head revo_cards;
extern struct workqueue_struct *revo_wq;
extern const struct class revo_class;
extern int revo_major;
extern bool revo_test_mode;
extern bool revo_test_no_chunk_limit;

const char *revo_state_str(enum revo_state state);
void revo_card_set_locked(struct revo_card *card, enum revo_lock_class cls,
			  const char *fmt, ...) __printf(3, 4);
int revo_card_assemble(const struct revo_topology *topo);
int revo_card_evaluate(struct revo_card *card);
int revo_card_initialize(struct revo_card *card, u32 chunk_sectors);
int revo_card_set_writable(struct revo_card *card, bool writable);
struct revo_card *revo_card_find_topo(const char *topo_id);
struct revo_card *revo_card_find_name(const char *name);

/* revo_discovery.c */
int revo_discover_pci(struct revo_topology *topos, unsigned int max);
int revo_discover_scsi_host(unsigned int hostno, unsigned int expected,
			    struct revo_topology *topo);
int revo_discover_manual(char *paths, struct revo_topology *topo);
bool revo_topology_matches(const struct revo_card *card,
			   const struct revo_topology *topo);

/* revo_io.c */
void revo_submit_bio(struct bio *bio);
int revo_io_init_card(struct revo_card *card);
void revo_io_exit_card(struct revo_card *card);
int revo_meta_read(struct revo_member *m);
int revo_meta_write(struct revo_member *m, const struct revo_sb_info *info);
int revo_meta_erase(struct revo_member *m);

/* revo_block.c */
int revo_block_create(struct revo_card *card);

/* revo_recovery.c */
extern const struct blk_holder_ops revo_holder_ops;
void revo_fail_work(struct work_struct *work);
void revo_card_teardown(struct revo_card *card, bool failed,
			struct list_head *dead);
void revo_cards_destroy(struct list_head *dead);
int revo_card_release(const char *name);
int revo_card_destroy(const char *name, const char *confirm);
void revo_release_all(void);

/* revo_sysfs.c */
extern const struct attribute_group *revo_card_groups[];

#endif /* REVO_H */
