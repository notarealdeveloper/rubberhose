.DEFAULT_GOAL := all

CC ?= cc
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -g
INSTALL ?= install
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
MANDIR ?= $(PREFIX)/share/man
BASH_COMPLETION_DIR ?= $(PREFIX)/share/bash-completion/completions
BABYLON_URL ?= https://github.com/old-world-books/babylon.git
BABYLON_REV ?= cc0ce3ab1b00e5c81b8551d0a2a5e600758a33d5

.PHONY: all babylon clean install module shell test
all: .build/hose .build/rubberhose

.build/hose: modern/hose.c modern/extent.c modern/extent.h Makefile
	@$(PKG_CONFIG) --print-errors --exists 'libcrypto >= 3'
	@mkdir -p .build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -Wpedantic -pthread \
	    $$($(PKG_CONFIG) --cflags libcrypto) $(LDFLAGS) -o $@ \
	    modern/hose.c modern/extent.c $$($(PKG_CONFIG) --libs libcrypto) $(LDLIBS)

.build/rubberhose: modern/rubberhose
	$(INSTALL) -Dm755 $< $@

install: all
	$(INSTALL) -Dm755 .build/hose "$(DESTDIR)$(BINDIR)/hose"
	$(INSTALL) -Dm755 .build/rubberhose "$(DESTDIR)$(BINDIR)/rubberhose"
	$(INSTALL) -Dm644 modern/rubberhose.8 "$(DESTDIR)$(MANDIR)/man8/rubberhose.8"
	$(INSTALL) -Dm644 modern/rubberhose.bash "$(DESTDIR)$(BASH_COMPLETION_DIR)/rubberhose"

babylon:
	@if [ -d babylon/.git ]; then exit 0; fi; \
	    set -eu; staging=$$(mktemp -d .babylon.XXXXXX); \
	    trap 'rm -rf "$$staging"' EXIT; \
	    git clone --no-checkout --single-branch --branch master "$(BABYLON_URL)" "$$staging"; \
	    git -C "$$staging" -c advice.detachedHead=false checkout --detach "$(BABYLON_REV)"; \
	    mv -T --no-clobber "$$staging" babylon; \
	    test -d babylon/.git

module:
	scripts/module-build.sh

test: all module
	RUBBERHOSE_MODULE=.build/module/rubberhose.ko scripts/test-vm.sh

shell: all module
	RUBBERHOSE_MODULE=.build/module/rubberhose.ko scripts/test-vm.sh shell

clean:
	rm -rf .build


.PHONY: db
db: ; @cat -- README.md
