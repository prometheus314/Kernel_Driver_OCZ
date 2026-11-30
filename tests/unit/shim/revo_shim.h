/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * Just enough of the kernel headers to compile driver/revo_layout.c and its
 * KUnit test file as an ordinary program. Not used by the kernel build.
 */
#ifndef REVO_SHIM_H
#define REVO_SHIM_H

#include <endian.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <linux/types.h>	/* __u8, __le32, __le64 from the UAPI headers */

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

#define __packed		__attribute__((packed))
#define likely(x)		__builtin_expect(!!(x), 1)
#define unlikely(x)		__builtin_expect(!!(x), 0)
#define U64_MAX			UINT64_MAX
#define ARRAY_SIZE(a)		(sizeof(a) / sizeof((a)[0]))
#define BUILD_BUG_ON(c)		_Static_assert(!(c), #c)

#define cpu_to_le32(x)		htole32(x)
#define le32_to_cpu(x)		le32toh(x)
#define cpu_to_le64(x)		htole64(x)
#define le64_to_cpu(x)		le64toh(x)

/* Kernel semantics: divides n in place, returns the remainder. */
#define do_div(n, base) ({			\
	u32 __base = (base);			\
	u32 __rem = (u32)((n) % __base);	\
	(n) = (n) / __base;			\
	__rem;					\
})

#define is_power_of_2(n)	((n) != 0 && (((n) & ((n) - 1)) == 0))
#define ilog2(n)		(63 - __builtin_clzll((u64)(n)))
#define check_mul_overflow(a, b, d)	__builtin_mul_overflow(a, b, d)
#define check_add_overflow(a, b, d)	__builtin_add_overflow(a, b, d)

/* Same contract as the kernel's crc32c(): raw update, no inversions. */
static inline u32 crc32c(u32 crc, const void *data, size_t len)
{
	const u8 *p = data;
	int k;

	while (len--) {
		crc ^= *p++;
		for (k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (0x82f63b78U & -(crc & 1));
	}
	return crc;
}

#endif /* REVO_SHIM_H */
