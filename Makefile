.DEFAULT_GOAL := all

CC ?= cc
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -g

.PHONY: all clean test
all: .build/hose

.build/hose: modern/hose.c modern/extent.c modern/extent.h Makefile
	@$(PKG_CONFIG) --print-errors --exists 'libcrypto >= 3'
	@mkdir -p .build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -Wpedantic -pthread \
	    $$($(PKG_CONFIG) --cflags libcrypto) $(LDFLAGS) -o $@ \
	    modern/hose.c modern/extent.c $$($(PKG_CONFIG) --libs libcrypto) $(LDLIBS)

test: .build/hose
	scripts/test-vm.sh

clean:
	rm -rf .build
