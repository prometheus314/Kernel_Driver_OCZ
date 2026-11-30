/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * OpenRevo - kernel API compatibility wrappers.
 *
 * One wrapper per API break inside the supported window (6.12 LTS and
 * newer). The switches come from compile probes (the files in compat/probes/,
 * run by the Makefile), not from LINUX_VERSION_CODE, because distribution kernels
 * carry backports. No other file contains version dependent code.
 */
#ifndef REVO_COMPAT_H
#define REVO_COMPAT_H

#include <linux/blkdev.h>
#include <linux/blk-mq.h>

#include "revo_compat_gen.h"

/*
 * After v6.12: blk_mq_freeze_queue() returns the memalloc flags that
 * blk_mq_unfreeze_queue() takes back.
 *
 * Freezing and unfreezing waits until every request that entered the queue
 * has completed. Used at teardown to wait for in-flight I/O of a member.
 */
static inline void revo_compat_drain_queue(struct request_queue *q)
{
#ifdef REVO_HAVE_FREEZE_MEMFLAGS
	unsigned int memflags = blk_mq_freeze_queue(q);

	blk_mq_unfreeze_queue(q, memflags);
#else
	blk_mq_freeze_queue(q);
	blk_mq_unfreeze_queue(q);
#endif
}

/*
 * After v6.12: queue_limits gained max_hw_wzeroes_unmap_sectors, which must not
 * exceed max_write_zeroes_sectors.
 */
static inline void revo_compat_clear_wzeroes_unmap(struct queue_limits *lim)
{
#ifdef REVO_HAVE_LIM_WZEROES_UNMAP
	lim->max_hw_wzeroes_unmap_sectors = 0;
#endif
}

#endif /* REVO_COMPAT_H */
