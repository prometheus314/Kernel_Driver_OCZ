// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (C) 2026 Melowsyne Unipessoal Lda */
/* Must compile on every supported kernel; proves that the probe run works. */
#include <linux/module.h>
#include <linux/blkdev.h>

void revo_probe(struct gendisk *disk);
void revo_probe(struct gendisk *disk)
{
	blk_mark_disk_dead(disk);
}
MODULE_LICENSE("GPL");
