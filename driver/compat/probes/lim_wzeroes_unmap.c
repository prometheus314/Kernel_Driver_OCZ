// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (C) 2026 Melowsyne Unipessoal Lda */
/* REVO_HAVE_LIM_WZEROES_UNMAP: queue_limits.max_hw_wzeroes_unmap_sectors. */
#include <linux/module.h>
#include <linux/blkdev.h>

void revo_probe(struct queue_limits *lim);
void revo_probe(struct queue_limits *lim)
{
	lim->max_hw_wzeroes_unmap_sectors = 0;
}
MODULE_LICENSE("GPL");
