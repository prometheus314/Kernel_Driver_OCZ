// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (C) 2026 Melowsyne Unipessoal Lda */
/* REVO_HAVE_FREEZE_MEMFLAGS: blk_mq_freeze_queue() returns memalloc flags. */
#include <linux/module.h>
#include <linux/blk-mq.h>

void revo_probe(struct request_queue *q);
void revo_probe(struct request_queue *q)
{
	unsigned int memflags = blk_mq_freeze_queue(q);

	blk_mq_unfreeze_queue(q, memflags);
}
MODULE_LICENSE("GPL");
