# SPDX-License-Identifier: GPL-2.0-only
# Copyright (C) 2026 Melowsyne Unipessoal Lda
# Layout library tests as a normal program: no kernel, no root.
DRIVER := ../../driver
BUILD  ?= $(or $(TMPDIR),/tmp)/openrevo-unit
CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter \
	  -Wno-sign-compare -fsanitize=address,undefined -fno-sanitize-recover=all \
	  -Ishim -I$(DRIVER) -I$(DRIVER)/compat

.PHONY: check clean
check: $(BUILD)/layout_test
	$(BUILD)/layout_test

$(BUILD)/layout_test: main.c $(DRIVER)/revo_layout.c $(DRIVER)/revo_layout_test.c \
		$(DRIVER)/revo_layout.h shim/revo_shim.h shim/kunit/test.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ main.c $(DRIVER)/revo_layout.c $(DRIVER)/revo_layout_test.c

clean:
	rm -rf $(BUILD)
