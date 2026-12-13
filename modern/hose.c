#define _GNU_SOURCE
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/major.h>
#include <linux/nbd.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include "extent.h"

/* The Linux NBD queue allows requests up to 65536 sectors. */
#define MAX_REQUEST (32U * 1024 * 1024)

struct service {
    struct extent *extent;
    int socket;
    int error;
};

/* This socketpair is private to hose and the kernel. */
static int transfer(int socket, void *data, size_t length, int sending)
{
    unsigned char *bytes = data;

    while (length) {
        ssize_t n = sending ? send(socket, bytes, length, MSG_NOSIGNAL)
                            : recv(socket, bytes, length, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            if (!n)
                errno = ECONNRESET;
            return -1;
        }
        length -= (size_t)n;
        bytes += n;
    }
    return 0;
}

static int serve(struct service *service, unsigned char *data)
{
    struct extent *extent = service->extent;
    int socket = service->socket;

    for (;;) {
        struct nbd_request request;
        struct nbd_reply reply = { .magic = htobe32(NBD_REPLY_MAGIC) };

        if (transfer(socket, &request, sizeof(request), 0) < 0)
            return -1;

        uint32_t type = be32toh(request.type);
        uint32_t command = type & 0xffff;
        uint32_t length = be32toh(request.len);
        uint64_t offset = be64toh(request.from);

        if (be32toh(request.magic) != NBD_REQUEST_MAGIC || length > MAX_REQUEST) {
            errno = EPROTO;
            return -1;
        }
        if (command == NBD_CMD_DISC)
            return extent_flush(extent);

        int error = 0;
        switch (command) {
        case NBD_CMD_WRITE:
            if (transfer(socket, data, length, 0) < 0)
                return -1;
            if (extent_write(extent, offset, data, length) < 0 ||
                ((type & NBD_CMD_FLAG_FUA) && extent_flush(extent) < 0))
                error = EIO;
            break;
        case NBD_CMD_READ:
            if (extent_read(extent, offset, data, length) < 0)
                error = EIO;
            break;
        case NBD_CMD_FLUSH:
            if (extent_flush(extent) < 0)
                error = EIO;
            break;
        default:
            error = EINVAL;
            break;
        }

        memcpy(reply.handle, request.handle, sizeof(reply.handle));
        reply.error = htobe32(error);
        if (transfer(socket, &reply, sizeof(reply), 1) < 0 ||
            (!error && command == NBD_CMD_READ &&
             transfer(socket, data, length, 1) < 0))
            return -1;
    }
}

static void *run_service(void *arg)
{
    struct service *service = arg;
    unsigned char *data = malloc(MAX_REQUEST);

    if (!data || serve(service, data) < 0)
        service->error = errno;
    if (data) {
        explicit_bzero(data, MAX_REQUEST);
        free(data);
    }
    shutdown(service->socket, SHUT_RDWR);
    return NULL;
}

static int nbd_open(const char *path)
{
    int fd = open(path, O_RDWR | O_CLOEXEC);
    struct stat st;

    if (fd < 0)
        return -1;
    if (fstat(fd, &st) == 0) {
        if (S_ISBLK(st.st_mode) && major(st.st_rdev) == NBD_MAJOR)
            return fd;
        errno = ENOTBLK;
    }
    int error = errno;
    close(fd);
    errno = error;
    return -1;
}

static int attach(struct extent *extent, int fd)
{
    int pair[2];
    pthread_t thread;
    struct service service = { .extent = extent };
    int error;

    if (flock(fd, LOCK_EX | LOCK_NB) < 0 ||
        socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) < 0)
        return -1;

    if (ioctl(fd, NBD_SET_SOCK, (unsigned long)pair[0]) < 0) {
        error = errno;
        goto close_pair;
    }
    if (ioctl(fd, NBD_SET_BLKSIZE, (unsigned long)EXTENT_BLOCK_SIZE) < 0 ||
        ioctl(fd, NBD_SET_SIZE_BLOCKS, (unsigned long)(extent->size / EXTENT_BLOCK_SIZE)) < 0 ||
        ioctl(fd, NBD_SET_FLAGS, (unsigned long)(NBD_FLAG_HAS_FLAGS |
              NBD_FLAG_SEND_FLUSH | NBD_FLAG_SEND_FUA)) < 0 ||
        ioctl(fd, NBD_SET_TIMEOUT, 30UL) < 0) {
        error = errno;
        goto clear_socket;
    }

    service.socket = pair[1];
    error = pthread_create(&thread, NULL, run_service, &service);
    if (error)
        goto clear_socket;

    close(pair[0]); /* NBD_SET_SOCK keeps its own reference. */
    pair[0] = -1;
    if (ioctl(fd, NBD_DO_IT) < 0)
        error = errno;
    shutdown(pair[1], SHUT_RDWR);
    pthread_join(thread, NULL);
    if (!error)
        error = service.error;

clear_socket:
    if (ioctl(fd, NBD_CLEAR_SOCK) < 0 && !error)
        error = errno;
close_pair:
    if (pair[0] >= 0)
        close(pair[0]);
    close(pair[1]);
    errno = error;
    return error ? -1 : 0;
}

static int number(const char *text, uint64_t *value)
{
    char *end;

    if (*text < '0' || *text > '9')
        return -1;
    errno = 0;
    *value = strtoull(text, &end, 10);
    return errno || *end ? -1 : 0;
}

static int report(const char *operation, int result)
{
    if (result < 0)
        perror(operation);
    return result < 0;
}

int main(int argc, char **argv)
{
    if (argc >= 6 && !strcmp(argv[1], "init")) {
        size_t count = (size_t)(argc - 5);
        uint64_t size, aspects[EXTENT_SLOTS];

        if (count > EXTENT_SLOTS || number(argv[4], &size) < 0)
            goto usage;
        for (size_t slot = 0; slot < count; ++slot)
            if (number(argv[slot + 5], &aspects[slot]) < 0)
                goto usage;
        return report("hose init", extent_init(argv[2], argv[3], size, aspects, count));
    }
    if (argc == 6 && !strcmp(argv[1], "open")) {
        uint64_t slot;
        struct extent extent;

        if (number(argv[4], &slot) < 0 || slot >= EXTENT_SLOTS)
            goto usage;
        if (extent_open(&extent, argv[2], argv[3], (unsigned)slot) < 0) {
            if (errno == EBADMSG) {
                fputs("hose open aspect: passphrase or keymap rejected\n", stderr);
                return 1;
            }
            return report("hose open aspect", -1);
        }
        int fd = nbd_open(argv[5]);
        int status = report(argv[5], fd);
        if (fd >= 0) {
            status = report("hose attach", attach(&extent, fd));
            close(fd);
        }
        extent_close(&extent);
        return status;
    }
    if (argc == 3 && !strcmp(argv[1], "close")) {
        int fd = nbd_open(argv[2]);
        if (fd < 0)
            return report(argv[2], fd);
        int status = report("hose flush", fsync(fd));
        if (!status)
            status = report("hose disconnect", ioctl(fd, NBD_DISCONNECT));
        close(fd);
        return status;
    }

usage:
    fputs("usage\n"
          "  hose init EXTENT KEYMAP EXTENT_MIB ASPECT_MIB [ASPECT_MIB ...]\n"
          "  hose open EXTENT KEYMAP SLOT /dev/nbdN\n"
          "  hose close /dev/nbdN\n", stderr);
    return 2;
}
