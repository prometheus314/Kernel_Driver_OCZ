/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * crc32c() moved from <linux/crc32c.h> (libcrc32c) into <linux/crc32.h>
 * after v6.12; the old header became an empty wrapper and may disappear.
 */
#ifndef REVO_CRC32C_H
#define REVO_CRC32C_H

#include <linux/crc32.h>
#if __has_include(<linux/crc32c.h>)
#include <linux/crc32c.h>
#endif

#endif /* REVO_CRC32C_H */
