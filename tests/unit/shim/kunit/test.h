/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (C) 2026 Melowsyne Unipessoal Lda */
/* The subset of the KUnit API that revo_layout_test.c uses. */
#ifndef REVO_SHIM_KUNIT_H
#define REVO_SHIM_KUNIT_H

#include "revo_shim.h"

struct kunit {
	const char *name;
	int failed;
};

struct kunit_case {
	void (*run_case)(struct kunit *test);
	const char *name;
};

struct kunit_suite {
	const char *name;
	struct kunit_case *test_cases;
};

#define KUNIT_CASE(fn)	{ .run_case = fn, .name = #fn }

#define REVO_SHIM_CHECK(test, cond, text, fatal) do {			\
	if (!(cond)) {							\
		(test)->failed++;					\
		fprintf(stderr, "    # %s:%d: %s\n", __FILE__, __LINE__, text); \
		if (fatal)						\
			return;						\
	}								\
} while (0)

#define KUNIT_EXPECT_EQ(t, a, b)   REVO_SHIM_CHECK(t, (a) == (b), #a " == " #b, 0)
#define KUNIT_EXPECT_TRUE(t, c)	   REVO_SHIM_CHECK(t, (c), #c, 0)
#define KUNIT_EXPECT_FALSE(t, c)   REVO_SHIM_CHECK(t, !(c), "!(" #c ")", 0)
#define KUNIT_ASSERT_EQ(t, a, b)   REVO_SHIM_CHECK(t, (a) == (b), #a " == " #b, 1)
#define KUNIT_ASSERT_TRUE(t, c)	   REVO_SHIM_CHECK(t, (c), #c, 1)

extern struct kunit_suite *revo_shim_suite;
#define kunit_test_suite(suite)	struct kunit_suite *revo_shim_suite = &(suite)

#endif /* REVO_SHIM_KUNIT_H */
