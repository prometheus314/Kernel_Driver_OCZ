// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (C) 2026 Melowsyne Unipessoal Lda */
/* Userspace runner for driver/revo_layout_test.c (TAP output). */
#include <kunit/test.h>

int main(void)
{
	struct kunit_case *c;
	int nr = 0, failed = 0;

	printf("TAP version 13\n# suite %s\n", revo_shim_suite->name);
	for (c = revo_shim_suite->test_cases; c->run_case; c++) {
		struct kunit test = { .name = c->name };

		c->run_case(&test);
		nr++;
		if (test.failed)
			failed++;
		printf("%s %d %s\n", test.failed ? "not ok" : "ok", nr, c->name);
	}
	printf("1..%d\n# %d passed, %d failed\n", nr, nr - failed, failed);
	return failed ? 1 : 0;
}
