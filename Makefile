# SPDX-License-Identifier: GPL-2.0-only
# Copyright (C) 2026 Melowsyne Unipessoal Lda
#
# Convenience targets for the whole tree.
#
#   make                 userspace tests, then the module if a kernel
#                        build tree exists at KDIR (otherwise skipped)
#   make check           layout tests (ASan/UBSan) and tool tests only
#   make module          module only, fails without a kernel build tree
#   make KDIR=/path ...  build against another kernel
#   sudo make install    permanent installation through DKMS, plus tools,
#                        systemd unit and udev rule (packaging/install.sh);
#                        loads nothing and touches no disk
#   sudo make install-udev   the same, plus the optional udev rules
#   sudo make uninstall  remove all of it again (/etc/openrevo is kept)
#   make clean
#
# The module itself is built by driver/Makefile (compile probes first);
# DKMS calls that directly and does not run the tests.

KDIR ?= /lib/modules/$(shell uname -r)/build

.PHONY: all check unit tools-test module install install-udev uninstall clean

all: check
	@if [ -f "$(KDIR)/Makefile" ]; then \
		$(MAKE) -C driver KDIR=$(KDIR); \
	else \
		echo "make: no kernel build tree at $(KDIR), module not built" \
		     "(install the kernel headers or pass KDIR=...)"; \
	fi

check: unit tools-test

unit:
	$(MAKE) -C tests/unit check

tools-test:
	PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests/tools

module:
	$(MAKE) -C driver KDIR=$(KDIR)

# DKMS builds the module itself, for the running kernel; a previous "make"
# is not required.
install:
	sh packaging/install.sh

install-udev:
	sh packaging/install.sh --udev

uninstall:
	sh packaging/install.sh --uninstall

clean:
	$(MAKE) -C tests/unit clean
	@if [ -f "$(KDIR)/Makefile" ]; then $(MAKE) -C driver KDIR=$(KDIR) clean; fi
