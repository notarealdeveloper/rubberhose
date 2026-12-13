#ifndef RUBBERHOSE_EXTENT_H
#define RUBBERHOSE_EXTENT_H

#include <stddef.h>
#include <stdint.h>

enum {
	EXTENT_SLOTS = 8,
	EXTENT_FIND_SLOT = EXTENT_SLOTS,
	EXTENT_BLOCK_SIZE = 4096,
};

struct extent {
	uint64_t size;
	int fd;
	struct extent_private *private;
};

int extent_init(const char *extent_path, const char *keymap_path,
		uint64_t extent_mib, const uint64_t *aspect_mib, size_t count);
/* A nonzero size creates a new file. Zero uses an existing file or device.
 * With no aspect sizes, split the available space between two aspects. */
int extent_init_container(const char *path, uint64_t create_mib,
			  const uint64_t *aspect_mib, size_t count);
/* EXTENT_FIND_SLOT requires exactly one slot to authenticate. */
int extent_open(struct extent *extent, const char *extent_path,
		const char *keymap_path, unsigned int slot);
int extent_open_container(struct extent *extent, const char *path, unsigned int slot);
void extent_close(struct extent *extent);
int extent_read(struct extent *extent, uint64_t offset, void *data, size_t len);
int extent_write(struct extent *extent, uint64_t offset, const void *data,
		 size_t len);
int extent_flush(struct extent *extent);

#endif
