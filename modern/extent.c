#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64

#include "extent.h"

#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <openssl/evp.h>
#include <openssl/rand.h>

enum {
	MIB = 1024 * 1024,
	ID_SIZE = 32,
	KEY_SIZE = 32,
	SALT_SIZE = 16,
	NONCE_SIZE = 12,
	TAG_SIZE = 16,
	PASS_SIZE = 1024,
	PAYLOAD_BASE = KEY_SIZE + sizeof(uint32_t),
};

struct record {
	unsigned char nonce[NONCE_SIZE];
	unsigned char tag[TAG_SIZE];
	unsigned char data[EXTENT_BLOCK_SIZE];
};

struct slot_record {
	unsigned char salt[SALT_SIZE];
	unsigned char nonce[NONCE_SIZE];
	unsigned char tag[TAG_SIZE];
	unsigned char payload[];
};

struct extent_private {
	EVP_CIPHER_CTX *cipher;
	unsigned char key[KEY_SIZE];
	uint32_t map[];
};

struct new_aspect {
	uint32_t end;
	unsigned char salt[SALT_SIZE];
	unsigned char key[KEY_SIZE];
	unsigned char wrapping_key[KEY_SIZE];
};

static volatile sig_atomic_t init_interrupted;

static void interrupt_init(int signal)
{
	init_interrupted = signal;
}

static int fail(int error)
{
	errno = error;
	return -1;
}

static int transfer(int fd, void *data, size_t len, off_t offset, int write)
{
	unsigned char *buf = data;

	while (len) {
		ssize_t n = write ? pwrite(fd, buf, len, offset)
				  : pread(fd, buf, len, offset);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			return -1;
		if (!n)
			return fail(EIO);
		buf += n;
		len -= n;
		offset += n;
	}
	return 0;
}

static uint32_t decode32(const void *source)
{
	uint32_t value;

	memcpy(&value, source, sizeof(value));
	return le32toh(value);
}

static void encode32(void *destination, uint32_t value)
{
	value = htole32(value);
	memcpy(destination, &value, sizeof(value));
}

static int random_bytes(void *data, size_t len)
{
	return RAND_bytes(data, len) == 1 ? 0 : fail(EIO);
}

static uint32_t record_count(uint64_t size)
{
	uint64_t count;

	if (size < ID_SIZE)
		return 0;
	count = (size - ID_SIZE) / sizeof(struct record);
	/* EVP's AEAD update takes a signed int length. */
	if (count > (INT_MAX - PAYLOAD_BASE - sizeof(struct slot_record)) /
		    sizeof(uint32_t))
		return 0;
	return count;
}

static size_t slot_size(uint32_t records)
{
	return sizeof(struct slot_record) + PAYLOAD_BASE +
	       records * sizeof(uint32_t);
}

static int lock_extent(int fd, off_t first, off_t len)
{
	struct flock lock = {
		.l_type = F_WRLCK,
		.l_whence = SEEK_SET,
		.l_start = first,
		.l_len = len,
	};

	return fcntl(fd, F_OFD_SETLK, &lock);
}

static int passphrase(char pass[PASS_SIZE], unsigned int slot, int confirm)
{
	char prompt[48] = "Passphrase: ";
	size_t len = 0;

	if (isatty(STDIN_FILENO)) {
		if (slot != EXTENT_FIND_SLOT)
			snprintf(prompt, sizeof(prompt), "Aspect %u passphrase: ", slot);
		if (EVP_read_pw_string(pass, PASS_SIZE, prompt, confirm) != 0 || !*pass)
			return fail(EINVAL);
		return 0;
	}
	for (;;) {
		char ch;
		ssize_t n = read(STDIN_FILENO, &ch, 1);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			return -1;
		if (!n || ch == '\n')
			break;
		if (!ch || len == PASS_SIZE - 1)
			return fail(EINVAL);
		pass[len++] = ch;
	}
	pass[len] = '\0';
	return len ? 0 : fail(EINVAL);
}

static int derive_wrapping_key(const char *pass, const unsigned char salt[SALT_SIZE],
			       unsigned char key[KEY_SIZE])
{
	return EVP_PBE_scrypt(pass, strlen(pass), salt, SALT_SIZE,
			      1U << 17, 8, 1, 256U * MIB, key, KEY_SIZE) == 1 ? 0 : fail(EIO);
}

static int prepare_aspect(struct new_aspect *aspect, unsigned int slot)
{
	char pass[PASS_SIZE];
	int result;

	if (random_bytes(aspect->salt, SALT_SIZE) < 0 || random_bytes(aspect->key, KEY_SIZE) < 0)
		return -1;
	result = passphrase(pass, slot, 1);
	if (!result)
		result = derive_wrapping_key(pass, aspect->salt, aspect->wrapping_key);
	OPENSSL_cleanse(pass, sizeof(pass));
	return result;
}

static int aead(EVP_CIPHER_CTX *ctx, const unsigned char key[KEY_SIZE],
		unsigned char nonce[NONCE_SIZE], unsigned char tag[TAG_SIZE],
		const void *aad, int aad_len, const void *in, void *out, int len,
		int encrypt)
{
	unsigned char tail[EVP_MAX_BLOCK_LENGTH];
	int n;

	if (encrypt && random_bytes(nonce, NONCE_SIZE) < 0)
		return -1;
	if (EVP_CipherInit_ex(ctx, EVP_aes_256_gcm(), NULL, key, nonce, encrypt) != 1 ||
	    EVP_CipherUpdate(ctx, NULL, &n, aad, aad_len) != 1 ||
	    EVP_CipherUpdate(ctx, out, &n, in, len) != 1 || n != len)
		return fail(EIO);
	if (!encrypt && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, TAG_SIZE, tag) != 1)
		return fail(EIO);
	if (EVP_CipherFinal_ex(ctx, tail, &n) != 1 || n != 0)
		return fail(encrypt ? EIO : EBADMSG);
	if (encrypt && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, TAG_SIZE, tag) != 1)
		return fail(EIO);
	return 0;
}

static int crypt_slot(EVP_CIPHER_CTX *ctx, struct slot_record *record, size_t len,
		      unsigned int slot, const unsigned char id[ID_SIZE],
		      const unsigned char key[KEY_SIZE], int encrypt)
{
	/* The version and slot number bind the layout to this extent. */
	unsigned char aad[ID_SIZE + sizeof("Rubberhose 1") + sizeof(uint32_t)];
	memcpy(aad, id, ID_SIZE);
	memcpy(aad + ID_SIZE, "Rubberhose 1", sizeof("Rubberhose 1"));
	encode32(aad + sizeof(aad) - sizeof(uint32_t), slot);
	return aead(ctx, key, record->nonce, record->tag, aad, sizeof(aad),
		    record->payload, record->payload, len - sizeof(*record), encrypt);
}

static int unlock_slot(EVP_CIPHER_CTX *ctx, struct slot_record *record, size_t len,
		       unsigned int slot, const unsigned char id[ID_SIZE], const char *pass)
{
	unsigned char key[KEY_SIZE];
	int result = derive_wrapping_key(pass, record->salt, key);

	if (!result)
		result = crypt_slot(ctx, record, len, slot, id, key, 0);
	OPENSSL_cleanse(key, sizeof(key));
	return result;
}

static int crypt_record(EVP_CIPHER_CTX *ctx, const unsigned char key[KEY_SIZE],
			uint32_t block, struct record *record, void *data, int encrypt)
{
	uint32_t aad = htole32(block);

	return aead(ctx, key, record->nonce, record->tag, &aad, sizeof(aad),
		    encrypt ? data : record->data, encrypt ? record->data : data,
		    sizeof(record->data), encrypt);
}

static off_t record_offset(uint32_t block)
{
	return ID_SIZE + (uint64_t)block * sizeof(struct record);
}

/* Draw one random permutation so every aspect receives disjoint records. */
static int shuffle(uint32_t *physical, uint32_t records)
{
	uint32_t entropy[1024];
	size_t available = 0;

	for (uint32_t n = 0; n < records; n++)
		physical[n] = n;
	for (uint32_t n = records; n > 1; n--) {
		uint32_t value, minimum = (uint32_t)-n % n;

		/* Reject the uneven tail when the sample space is not a multiple of n. */
		do {
			if (!available) {
				if (random_bytes(entropy, sizeof(entropy)) < 0)
					return -1;
				available = sizeof(entropy) / sizeof(entropy[0]);
			}
			value = entropy[--available];
		} while (value < minimum);
		value %= n;
		uint32_t saved = physical[n - 1];

		physical[n - 1] = physical[value];
		physical[value] = saved;
	}
	OPENSSL_cleanse(entropy, sizeof(entropy));
	return 0;
}

static int init_write(int fd, void *data, size_t len, off_t offset)
{
	return init_interrupted ? fail(EINTR) : transfer(fd, data, len, offset, 1);
}

static int write_keymap(int fd, EVP_CIPHER_CTX *cipher,
			const unsigned char id[ID_SIZE], const uint32_t *physical,
			uint32_t records, const struct new_aspect *aspects, size_t count)
{
	size_t len = slot_size(records);
	struct slot_record *record = OPENSSL_malloc(len);
	uint32_t first = 0;
	int result = -1;

	if (!record)
		return fail(ENOMEM);
	for (unsigned int slot = 0; slot < EXTENT_SLOTS; slot++) {
		if (slot < count) {
			const struct new_aspect *aspect = &aspects[slot];
			uint32_t blocks = aspect->end - first;
			unsigned char *map = record->payload + PAYLOAD_BASE;

			memset(record, 0, len);
			memcpy(record->salt, aspect->salt, SALT_SIZE);
			memcpy(record->payload, aspect->key, KEY_SIZE);
			encode32(record->payload + KEY_SIZE, blocks);
			for (uint32_t n = 0; n < blocks; n++)
				encode32(map + n * sizeof(uint32_t), physical[first + n]);
			if (crypt_slot(cipher, record, len, slot, id, aspect->wrapping_key, 1) < 0)
				goto out;
			first = aspect->end;
		} else if (random_bytes(record, len) < 0) {
			goto out;
		}
		if (init_write(fd, record, len, (off_t)len * slot) < 0)
			goto out;
	}
	result = 0;
out:
	OPENSSL_clear_free(record, len);
	return result;
}

static int write_extent(int fd, EVP_CIPHER_CTX *cipher, uint64_t size,
			const unsigned char id[ID_SIZE], const uint32_t *physical,
			uint32_t records, const struct new_aspect *aspects, size_t count)
{
	uint32_t *logical = OPENSSL_malloc(records * sizeof(*logical));
	uint32_t allocated = aspects[count - 1].end;
	unsigned char zeros[EXTENT_BLOCK_SIZE] = { 0 };
	struct record record;
	int result = -1;

	if (!logical)
		return fail(ENOMEM);
	for (uint32_t n = 0; n < records; n++)
		logical[physical[n]] = n;
	if (init_write(fd, (void *)id, ID_SIZE, 0) < 0)
		goto out;
	for (uint32_t p = 0; p < records; p++) {
		uint32_t n = logical[p];

		if (n < allocated) {
			unsigned int slot = 0;

			while (n >= aspects[slot].end)
				slot++;
			if (slot)
				n -= aspects[slot - 1].end;
			if (crypt_record(cipher, aspects[slot].key, n, &record, zeros, 1) < 0)
				goto out;
		} else if (random_bytes(&record, sizeof(record)) < 0) {
			goto out;
		}
		if (init_write(fd, &record, sizeof(record), record_offset(p)) < 0)
			goto out;
	}
	size_t remainder = size - record_offset(records);

	if (remainder && (random_bytes(&record, remainder) < 0 ||
			  init_write(fd, &record, remainder, record_offset(records)) < 0))
		goto out;
	result = 0;
out:
	OPENSSL_clear_free(logical, records * sizeof(*logical));
	return result;
}

static void remove_created_file(int fd, const char *path)
{
	struct stat created, named;

	if (fstat(fd, &created) == 0 && lstat(path, &named) == 0 &&
	    created.st_dev == named.st_dev && created.st_ino == named.st_ino)
		unlink(path);
}

static int require_new_file(const char *path)
{
	struct stat st;

	if (lstat(path, &st) == 0)
		return fail(EEXIST);
	return errno == ENOENT ? 0 : -1;
}

int extent_init(const char *extent_path, const char *keymap_path,
		uint64_t extent_mib, const uint64_t *aspect_mib, size_t count)
{
	const int signals[] = { SIGHUP, SIGINT, SIGTERM };
	struct sigaction action = { .sa_handler = interrupt_init };
	struct sigaction previous[sizeof(signals) / sizeof(*signals)];
	size_t handlers = 0;
	struct new_aspect aspects[EXTENT_SLOTS];
	unsigned char id[ID_SIZE];
	uint32_t total = 0, records;
	uint32_t *physical = NULL;
	EVP_CIPHER_CTX *cipher = NULL;
	int extent_fd = -1, keymap_fd = -1, result = -1, error;
	uint64_t size;

	if (!count || count > EXTENT_SLOTS || extent_mib > INT64_MAX / MIB)
		return fail(EINVAL);
	size = extent_mib * MIB;
	records = record_count(size);
	if (!records)
		return fail(EINVAL);
	for (size_t slot = 0; slot < count; slot++) {
		if (!aspect_mib[slot] ||
		    aspect_mib[slot] > (records - total) / (MIB / EXTENT_BLOCK_SIZE))
			return fail(EINVAL);
		total += aspect_mib[slot] * (MIB / EXTENT_BLOCK_SIZE);
		aspects[slot].end = total;
	}

	if (require_new_file(extent_path) < 0 || require_new_file(keymap_path) < 0)
		return -1;
	/* Finish passphrase prompts before either output exists. */
	for (size_t slot = 0; slot < count; ++slot)
		if (prepare_aspect(&aspects[slot], slot) < 0)
			goto out;
	cipher = EVP_CIPHER_CTX_new();
	physical = OPENSSL_malloc(records * sizeof(*physical));
	if (!physical || !cipher) {
		errno = ENOMEM;
		goto out;
	}
	if (random_bytes(id, sizeof(id)) < 0 || shuffle(physical, records) < 0)
		goto out;

	sigemptyset(&action.sa_mask);
	for (; handlers < sizeof(signals) / sizeof(*signals); ++handlers)
		if (sigaction(signals[handlers], &action, &previous[handlers]) < 0)
			goto out;
	extent_fd = open(extent_path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (extent_fd < 0 || lock_extent(extent_fd, 0, 0) < 0)
		goto out;
	keymap_fd = open(keymap_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (keymap_fd < 0 ||
	    write_keymap(keymap_fd, cipher, id, physical, records, aspects, count) < 0 ||
	    write_extent(extent_fd, cipher, size, id, physical, records, aspects, count) < 0 ||
	    fsync(extent_fd) < 0 || fsync(keymap_fd) < 0 || init_interrupted)
		goto out;
	result = 0;
out:
	error = init_interrupted ? EINTR : errno;
	if (keymap_fd >= 0) {
		if (result < 0)
			remove_created_file(keymap_fd, keymap_path);
		close(keymap_fd);
	}
	if (extent_fd >= 0) {
		if (result < 0)
			remove_created_file(extent_fd, extent_path);
		close(extent_fd);
	}
	OPENSSL_cleanse(aspects, sizeof(aspects));
	OPENSSL_clear_free(physical, records * sizeof(*physical));
	EVP_CIPHER_CTX_free(cipher);
	while (handlers) {
		--handlers;
		sigaction(signals[handlers], &previous[handlers], NULL);
	}
	init_interrupted = 0;
	errno = error;
	return result;
}

static uint32_t extent_records(int fd)
{
	struct stat st;

	if (fstat(fd, &st) < 0)
		return 0;
	if (!S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size % MIB) {
		errno = EINVAL;
		return 0;
	}
	uint32_t records = record_count(st.st_size);

	if (!records)
		errno = EINVAL;
	return records;
}

static size_t private_size(uint32_t blocks)
{
	return sizeof(struct extent_private) + blocks * sizeof(uint32_t);
}

static struct extent_private *decode_aspect(const struct slot_record *record,
					    uint32_t records, uint32_t *blocks)
{
	uint32_t count = decode32(record->payload + KEY_SIZE);
	struct extent_private *priv;

	if (!count || count > records) {
		errno = EINVAL;
		return NULL;
	}
	priv = OPENSSL_malloc(private_size(count));
	if (!priv) {
		errno = ENOMEM;
		return NULL;
	}
	for (uint32_t n = 0; n < count; n++) {
		priv->map[n] = decode32(record->payload + PAYLOAD_BASE + n * sizeof(uint32_t));
		if (priv->map[n] >= records) {
			OPENSSL_clear_free(priv, private_size(count));
			errno = EINVAL;
			return NULL;
		}
	}
	memcpy(priv->key, record->payload, KEY_SIZE);
	*blocks = count;
	return priv;
}

int extent_open(struct extent *extent, const char *extent_path,
		const char *keymap_path, unsigned int slot)
{
	unsigned char id[ID_SIZE];
	char pass[PASS_SIZE];
	struct stat st;
	struct slot_record *record = NULL;
	struct extent_private *priv = NULL;
	EVP_CIPHER_CTX *cipher = NULL;
	uint32_t records, blocks = 0;
	int keymap = -1, fd = -1, result = -1, error;
	unsigned int start = slot, end = slot + 1, matches = 0;
	size_t len = 0;

	*extent = (struct extent){ .fd = -1 };
	if (slot > EXTENT_FIND_SLOT)
		return fail(EINVAL);
	if (slot == EXTENT_FIND_SLOT) {
		start = 0;
		end = EXTENT_SLOTS;
	}
	fd = open(extent_path, O_RDWR | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0 || !(records = extent_records(fd)))
		goto out;
	keymap = open(keymap_path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (keymap < 0 || fstat(keymap, &st) < 0)
		goto out;
	len = slot_size(records);
	if (!S_ISREG(st.st_mode) || st.st_size != (off_t)len * EXTENT_SLOTS) {
		errno = EINVAL;
		goto out;
	}
	cipher = EVP_CIPHER_CTX_new();
	record = OPENSSL_malloc(len);
	if (!cipher || !record) {
		errno = ENOMEM;
		goto out;
	}
	if (transfer(fd, id, sizeof(id), 0, 0) < 0 || passphrase(pass, slot, 0) < 0)
		goto out;
	/* Auto mode examines every slot, including the unused ones. */
	for (unsigned int candidate = start; candidate < end; candidate++) {
		if (transfer(keymap, record, len, (off_t)len * candidate, 0) < 0)
			goto out;
		if (unlock_slot(cipher, record, len, candidate, id, pass) < 0) {
			if (errno == EBADMSG)
				continue;
			goto out;
		}
		if (++matches == 1) {
			priv = decode_aspect(record, records, &blocks);
			if (!priv)
				goto out;
		}
	}
	if (matches != 1) {
		errno = matches ? ENOTUNIQ : EBADMSG;
		goto out;
	}
	/* The first physical record is unique to this aspect, even if the
	 * caller used a copy of the keymap to unlock it.
	 */
	if (lock_extent(fd, record_offset(priv->map[0]), 1) < 0)
		goto out;
	priv->cipher = cipher;
	extent->private = priv;
	extent->fd = fd;
	extent->size = (uint64_t)blocks * EXTENT_BLOCK_SIZE;
	result = 0;
out:
	error = errno;
	OPENSSL_cleanse(pass, sizeof(pass));
	if (keymap >= 0)
		close(keymap);
	if (result < 0) {
		if (fd >= 0)
			close(fd);
		OPENSSL_clear_free(priv, private_size(blocks));
		EVP_CIPHER_CTX_free(cipher);
	}
	OPENSSL_clear_free(record, len);
	errno = error;
	return result;
}

void extent_close(struct extent *extent)
{
	if (extent->private) {
		EVP_CIPHER_CTX_free(extent->private->cipher);
		OPENSSL_clear_free(extent->private, private_size(extent->size / EXTENT_BLOCK_SIZE));
		close(extent->fd);
	}
	*extent = (struct extent){ .fd = -1 };
}

static int io(struct extent *extent, uint64_t offset, void *data, size_t len,
	      int write)
{
	struct extent_private *priv = extent->private;
	unsigned char *bytes = data;
	struct record record;
	unsigned char plain[EXTENT_BLOCK_SIZE];
	int result = -1;

	if (!priv || offset % EXTENT_BLOCK_SIZE || len % EXTENT_BLOCK_SIZE ||
	    offset > extent->size || len > extent->size - offset)
		return fail(EINVAL);
	for (uint32_t n = offset / EXTENT_BLOCK_SIZE; len; n++) {
		off_t physical = record_offset(priv->map[n]);

		if (write) {
			if (crypt_record(priv->cipher, priv->key, n, &record, bytes, 1) < 0 ||
			    transfer(extent->fd, &record, sizeof(record), physical, 1) < 0)
				goto out;
		} else {
			if (transfer(extent->fd, &record, sizeof(record), physical, 0) < 0 ||
			    crypt_record(priv->cipher, priv->key, n, &record, plain, 0) < 0)
				goto out;
			memcpy(bytes, plain, sizeof(plain));
		}
		bytes += EXTENT_BLOCK_SIZE;
		len -= EXTENT_BLOCK_SIZE;
	}
	result = 0;
out:
	OPENSSL_cleanse(plain, sizeof(plain));
	return result;
}

int extent_read(struct extent *extent, uint64_t offset, void *data, size_t len)
{
	return io(extent, offset, data, len, 0);
}

int extent_write(struct extent *extent, uint64_t offset, const void *data,
		 size_t len)
{
	return io(extent, offset, (void *)data, len, 1);
}

int extent_flush(struct extent *extent)
{
	return fdatasync(extent->fd);
}
