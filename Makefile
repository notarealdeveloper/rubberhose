.DEFAULT_GOAL := all

CC ?= cc
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -g
BABYLON_URL ?= https://github.com/old-world-books/babylon.git
BABYLON_REV ?= cc0ce3ab1b00e5c81b8551d0a2a5e600758a33d5

.PHONY: all babylon clean test
all: .build/hose

.build/hose: modern/hose.c modern/extent.c modern/extent.h Makefile
	@$(PKG_CONFIG) --print-errors --exists 'libcrypto >= 3'
	@mkdir -p .build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -Wpedantic -pthread \
	    $$($(PKG_CONFIG) --cflags libcrypto) $(LDFLAGS) -o $@ \
	    modern/hose.c modern/extent.c $$($(PKG_CONFIG) --libs libcrypto) $(LDLIBS)

babylon:
	@if [ -d babylon/.git ]; then exit 0; fi; \
	    set -eu; staging=$$(mktemp -d .babylon.XXXXXX); \
	    trap 'rm -rf "$$staging"' EXIT; \
	    git clone --no-checkout --single-branch --branch master "$(BABYLON_URL)" "$$staging"; \
	    git -C "$$staging" -c advice.detachedHead=false checkout --detach "$(BABYLON_REV)"; \
	    mv -T --no-clobber "$$staging" babylon; \
	    test -d babylon/.git

test: .build/hose
	scripts/test-vm.sh

clean:
	rm -rf .build
