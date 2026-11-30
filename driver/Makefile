# SPDX-License-Identifier: GPL-2.0-only
# Copyright (C) 2026 Melowsyne Unipessoal Lda
#
# OpenRevo external module build.
#
#   make                         build against the running kernel
#   make KDIR=/path/to/build     build against another kernel build tree
#   make KARGS="ARCH=um"         extra arguments for kbuild
#   make W=1 C=1                 extra warnings / sparse (passed through)
#
# The compile probes in compat/ run first; the module needs their result.

KDIR  ?= /lib/modules/$(shell uname -r)/build
KARGS ?=
PWD   := $(CURDIR)

KMAKE := $(MAKE) -C $(KDIR) M=$(PWD) $(KARGS)

.PHONY: modules probe clean modules_install symbols

modules: probe
	$(KMAKE) modules

probe:
	MAKE="$(MAKE)" sh compat/probe.sh $(KDIR) compat/revo_compat_gen.h $(KARGS)

modules_install: modules
	$(KMAKE) modules_install

# Every kernel symbol the module needs (docs/SYMBOLS.txt).
symbols: modules
	@nm -u openrevo.ko | awk '{print $$2}' | sort -u

clean:
	@touch compat/revo_compat_gen.h
	$(KMAKE) clean
	rm -f compat/revo_compat_gen.h
