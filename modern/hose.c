#define _GNU_SOURCE
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <linux/fs.h>
#include <linux/major.h>
#include <linux/nbd.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "extent.h"

/* The Linux NBD queue allows requests up to 65536 sectors. */
#define MAX_REQUEST (32U * 1024 * 1024)
#define RUBBERHOSE_SYSFS "/sys/kernel/rubberhose"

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

static int nbd_open(const char *path, int flags)
{
    int fd = open(path, flags | O_CLOEXEC);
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

static int attach(struct extent *extent, int fd, unsigned long timeout)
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
        ioctl(fd, NBD_SET_TIMEOUT, timeout) < 0) {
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

static int read_line(const char *path, char *line, int length)
{
    FILE *file = fopen(path, "re");
    if (!file)
        return -1;

    char *end = fgets(line, length, file) ? strchr(line, '\n') : NULL;
    int error = ferror(file) ? errno : EINVAL;
    fclose(file);
    if (!end) {
        errno = error;
        return -1;
    }
    *end = '\0';
    return 0;
}

static int attach_timeout(unsigned long *timeout)
{
    char line[32];
    uint64_t seconds;

    if (read_line(RUBBERHOSE_SYSFS "/timeout_seconds", line, sizeof(line)) < 0) {
        if (errno != ENOENT)
            return -1;
        *timeout = 30;
        return 0;
    }
    if (number(line, &seconds) < 0 || !seconds || seconds > UINT_MAX) {
        errno = EINVAL;
        return -1;
    }
    *timeout = (unsigned long)seconds;
    return 0;
}

static int nbd_attribute(int fd, const char *attribute, char *line, int length)
{
    struct stat st;
    char path[128];

    if (fstat(fd, &st) < 0)
        return -1;
    snprintf(path, sizeof(path), "/sys/dev/block/%u:%u/%s",
             major(st.st_rdev), minor(st.st_rdev), attribute);
    return read_line(path, line, length);
}

static pid_t nbd_pid(int fd)
{
    char line[32];
    uint64_t pid;

    if (nbd_attribute(fd, "pid", line, sizeof(line)) < 0)
        return -1;
    if (number(line, &pid) < 0 || !pid || pid > INT_MAX) {
        errno = EINVAL;
        return -1;
    }
    return (pid_t)pid;
}

static int is_hose(pid_t pid)
{
    struct stat ours, server;
    char path[64];

    if (pid < 1)
        return 0;
    snprintf(path, sizeof(path), "/proc/%d/exe", (int)pid);
    return stat("/proc/self/exe", &ours) == 0 && stat(path, &server) == 0 &&
           ours.st_dev == server.st_dev && ours.st_ino == server.st_ino;
}

/* Unlock at the terminal before forking. Return only when the disk is ready. */
static int attach_background(struct extent *extent, int fd, unsigned long timeout)
{
    int errors[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, errors) < 0)
        return -1;

    pid_t child = fork();
    if (child <= 0) {
        int error = errno;
        close(errors[0]);
        if (child < 0) {
            close(errors[1]);
            errno = error;
            return -1;
        }

        int null = open("/dev/null", O_RDWR | O_CLOEXEC);
        int result = -1;
        if (null >= 0 && setsid() >= 0 && dup2(null, STDIN_FILENO) >= 0 &&
            dup2(null, STDOUT_FILENO) >= 0 && dup2(null, STDERR_FILENO) >= 0) {
            if (null > STDERR_FILENO)
                close(null);
            result = attach(extent, fd, timeout);
        }
        if (result < 0) {
            error = errno;
            (void)send(errors[1], &error, sizeof(error), MSG_NOSIGNAL);
        }
        extent_close(extent);
        _exit(result < 0);
    }

    close(errors[1]);
    for (int attempt = 0; attempt < 200; ++attempt) {
        uint64_t bytes;
        pid_t state = waitpid(child, NULL, WNOHANG);
        if (state < 0 && errno == EINTR)
            continue;
        if (state != 0) {
            int error = errno;
            if (state == child && read(errors[0], &error, sizeof(error)) != sizeof(error))
                error = EIO;
            close(errors[0]);
            errno = error;
            return -1;
        }
        if (nbd_pid(fd) == child && ioctl(fd, BLKGETSIZE64, &bytes) == 0 &&
            bytes == extent->size) {
            close(errors[0]);
            return 0;
        }
        nanosleep(&(struct timespec){ .tv_nsec = 50000000L }, NULL);
    }

    kill(child, SIGTERM);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR)
        continue;
    close(errors[0]);
    errno = ETIMEDOUT;
    return -1;
}

static int status(const char *path, int embedded)
{
    if (!path) {
        char name[64];
        unsigned long timeout;

        if (attach_timeout(&timeout) < 0)
            return report("hose read policy", -1);
        printf("transport nbd\nformat rubberhose-%d\ncipher aes-256-gcm\n", embedded ? 2 : 1);
        if (read_line(RUBBERHOSE_SYSFS "/name", name, sizeof(name)) == 0)
            printf("name %s\n", name);
        printf("timeout_seconds %lu\n", timeout);
        return 0;
    }

    int fd = nbd_open(path, O_RDONLY);
    if (fd < 0)
        return report(path, -1);
    uint64_t bytes;
    unsigned int sector;
    if (ioctl(fd, BLKGETSIZE64, &bytes) < 0 || ioctl(fd, BLKSSZGET, &sector) < 0) {
        int result = report("hose status", -1);
        close(fd);
        return result;
    }
    pid_t pid = nbd_pid(fd);
    printf("device %s\nstate %s\nsize_bytes %llu\nlogical_block_bytes %u\n",
           path, bytes ? "attached" : "detached", (unsigned long long)bytes, sector);
    if (pid > 0) {
        char timeout[32];
        printf("pid %d\nservice %s\n", (int)pid, is_hose(pid) ? "rubberhose" : "nbd");
        if (nbd_attribute(fd, "queue/io_timeout", timeout, sizeof(timeout)) == 0)
            printf("timeout_ms %s\n", timeout);
    }
    close(fd);
    return 0;
}

static int format(char *path, int luks, const char *owner_option)
{
    int fd = nbd_open(path, O_RDONLY);
    if (fd < 0)
        return report(path, -1);
    pid_t pid = nbd_pid(fd);
    uint64_t bytes;
    if (!is_hose(pid) || ioctl(fd, BLKGETSIZE64, &bytes) < 0 || !bytes) {
        close(fd);
        fprintf(stderr, "hose format: %s needs an active aspect opened by this hose\n", path);
        return 1;
    }
    if (luks) {
        execlp("cryptsetup", "cryptsetup", "luksFormat", "--type", "luks2",
               "--sector-size", "4096", "--", path, (char *)NULL);
        return report("cryptsetup", -1);
    }
    if (owner_option) {
        execlp("mkfs.ext4", "mkfs.ext4", "-b", "4096", "-E", owner_option,
               "--", path, (char *)NULL);
        return report("mkfs.ext4", -1);
    }
    execlp("mkfs.ext4", "mkfs.ext4", "-b", "4096", "--", path, (char *)NULL);
    return report("mkfs.ext4", -1);
}

static int report_unlock(const char *operation)
{
    if (errno == EBADMSG || errno == ENOTUNIQ) {
        fprintf(stderr, "%s: %s\n", operation, errno == EBADMSG
                ? "passphrase or keymap rejected"
                : "passphrase matches multiple aspects. Give a slot.");
        return 1;
    }
    return report(operation, -1);
}

static int attach_available(struct extent *extent, unsigned long timeout)
{
    glob_t devices = { 0 };
    int found = glob("/dev/nbd[0-9]*", 0, NULL, &devices);
    int error = found == GLOB_NOSPACE ? ENOMEM : ENODEV;
    for (size_t i = 0; found == 0 && i < devices.gl_pathc; ++i) {
        const char *path = devices.gl_pathv[i];
        const char *index = path + sizeof("/dev/nbd") - 1;
        uint64_t number_unused, bytes;
        if (number(index, &number_unused) < 0)
            continue;
        int fd = nbd_open(path, O_RDWR);
        if (fd < 0) {
            error = errno;
            continue;
        }
        if (ioctl(fd, BLKGETSIZE64, &bytes) < 0)
            error = errno;
        else if (bytes)
            error = EBUSY;
        else if (attach_background(extent, fd, timeout) == 0) {
            close(fd);
            puts(path);
            globfree(&devices);
            return 0;
        } else {
            error = errno;
        }
        close(fd);
    }
    globfree(&devices);
    errno = error;
    return -1;
}

static int container_open(const char *path, const char *device, unsigned int slot)
{
    struct extent extent;
    unsigned long timeout;
    if (attach_timeout(&timeout) < 0)
        return report("rubberhose read policy", -1);
    if (extent_open_container(&extent, path, slot) < 0)
        return report_unlock("rubberhose open");

    int result;
    if (!strcmp(device, "auto")) {
        result = report("rubberhose attach to a free NBD device",
                        attach_available(&extent, timeout));
    } else {
        int fd = nbd_open(device, O_RDWR);
        result = report(device, fd);
        if (fd >= 0) {
            result = report("rubberhose attach", attach_background(&extent, fd, timeout));
            close(fd);
            if (!result)
                puts(device);
        }
    }
    extent_close(&extent);
    return result;
}

static int close_device(const char *path, int wait_for_server)
{
    int fd = nbd_open(path, O_RDWR), server = -1;
    if (fd < 0)
        return report(path, -1);
    if (wait_for_server) {
        pid_t pid = nbd_pid(fd);
        if (pid >= 0)
            server = (int)syscall(SYS_pidfd_open, pid, 0);
        if (server < 0) {
            int result = report("rubberhose identify the NBD server", -1);
            close(fd);
            return result;
        }
    }

    int result = report("hose flush", fsync(fd));
    if (!result)
        result = report("hose disconnect", ioctl(fd, NBD_DISCONNECT));
    close(fd);
    if (server >= 0) {
        if (!result) {
            /* A raw backing device stays claimed until the NBD server exits. */
            struct pollfd process = { .fd = server, .events = POLLIN };
            int ready;
            do {
                ready = poll(&process, 1, 10000);
            } while (ready < 0 && errno == EINTR);
            if (!ready)
                errno = ETIMEDOUT;
            else if (ready > 0 && !(process.revents & POLLIN))
                errno = EIO;
            if (ready <= 0 || !(process.revents & POLLIN))
                result = report("rubberhose wait for the NBD server", -1);
        }
        close(server);
    }
    return result;
}

int main(int argc, char **argv)
{
    /* The rubberhose front end owns the public single-container interface. */
    if (argc == 2 && !strcmp(argv[1], "--container-status"))
        return status(NULL, 1);
    if (argc == 3 && !strcmp(argv[1], "--container-close"))
        return close_device(argv[2], 1);
    if (argc >= 4 && !strcmp(argv[1], "--container-init")) {
        size_t count = (size_t)(argc - 4);
        uint64_t size, aspects[EXTENT_SLOTS];
        if (count > EXTENT_SLOTS || number(argv[3], &size) < 0)
            goto usage;
        for (size_t slot = 0; slot < count; ++slot)
            if (number(argv[slot + 4], &aspects[slot]) < 0)
                goto usage;
        return report("rubberhose create", extent_init_container(argv[2], size, aspects, count));
    }
    if ((argc == 4 || argc == 5) && !strcmp(argv[1], "--container-open")) {
        uint64_t slot = EXTENT_FIND_SLOT;
        if (argc == 5 && (number(argv[4], &slot) < 0 || slot >= EXTENT_SLOTS))
            goto usage;
        return container_open(argv[2], argv[3], (unsigned int)slot);
    }
    if (argc == 5 && !strcmp(argv[1], "--container-format")) {
        uint64_t uid, gid;
        if (number(argv[3], &uid) < 0 || number(argv[4], &gid) < 0 ||
            uid >= UINT32_MAX || gid >= UINT32_MAX)
            goto usage;
        char option[64];
        snprintf(option, sizeof(option), "root_owner=%lu:%lu,root_perms=0700",
                 (unsigned long)uid, (unsigned long)gid);
        return format(argv[2], 0, option);
    }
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
    if (argc >= 2 && !strcmp(argv[1], "open")) {
        int background = argc >= 3 && !strcmp(argv[2], "--background");
        int operands = argc - 2 - background;
        char **args = argv + 2 + background;
        unsigned int slot = EXTENT_FIND_SLOT;
        unsigned long timeout;
        struct extent extent;

        if (operands == 4) {
            uint64_t index;
            if (number(args[2], &index) < 0 || index >= EXTENT_SLOTS)
                goto usage;
            slot = (unsigned int)index;
        } else if (operands != 3) {
            goto usage;
        }
        const char *device = args[operands - 1];
        if (attach_timeout(&timeout) < 0)
            return report("hose read policy", -1);
        if (extent_open(&extent, args[0], args[1], slot) < 0)
            return report_unlock("hose open aspect");
        int fd = nbd_open(device, O_RDWR);
        int result = report(device, fd);
        if (fd >= 0) {
            result = report("hose attach", background ? attach_background(&extent, fd, timeout)
                                                      : attach(&extent, fd, timeout));
            close(fd);
        }
        extent_close(&extent);
        return result;
    }
    if (argc == 3 && !strcmp(argv[1], "close"))
        return close_device(argv[2], 0);
    if ((argc == 2 || argc == 3) && !strcmp(argv[1], "status"))
        return status(argv[2], 0);
    if ((argc == 3 || argc == 4) && !strcmp(argv[1], "format")) {
        if (argc == 3 || !strcmp(argv[3], "ext4"))
            return format(argv[2], 0, NULL);
        if (!strcmp(argv[3], "luks2"))
            return format(argv[2], 1, NULL);
    }

usage: {
    int help = argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "help"));
    fputs("usage\n"
          "  hose init EXTENT KEYMAP EXTENT_MIB ASPECT_MIB [ASPECT_MIB ...]\n"
          "  hose open [--background] EXTENT KEYMAP [SLOT] /dev/nbdN\n"
          "  hose close /dev/nbdN\n"
          "  hose status [/dev/nbdN]\n"
          "  hose format /dev/nbdN [ext4|luks2]\n", help ? stdout : stderr);
    if (help) {
        fputs("\n"
              "Two passphrases, two streams\n"
              "Load the Linux nbd module and choose a free device for dev.\n"
              "Run one line at a time. At hose init, choose and confirm two different\n"
              "passphrases. Both aspects share the same extent and keymap. The passphrase\n"
              "alone selects which text you get back.\n"
              "\n"
              "  cd \"$(mktemp -d)\"\n"
              "  dev=/dev/nbd0\n"
              "  hose init embassy embassy.keymap 64 12 32\n"
              "\n"
              "  sudo hose open --background embassy embassy.keymap \"$dev\"  # first passphrase\n"
              "  printf 'First message\\n' | sudo dd of=\"$dev\" bs=4096 conv=sync,notrunc status=none\n"
              "  sudo hose close \"$dev\"\n"
              "\n"
              "  sudo hose open --background embassy embassy.keymap \"$dev\"  # second passphrase\n"
              "  printf 'Second message\\n' | sudo dd of=\"$dev\" bs=4096 conv=sync,notrunc status=none\n"
              "  sudo hose close \"$dev\"\n"
              "\n"
              "  sudo hose open --background embassy embassy.keymap \"$dev\"  # first passphrase\n"
              "  sudo head -n 1 \"$dev\"  # prints First message\n"
              "  sudo hose close \"$dev\"\n"
              "\n"
              "  sudo hose open --background embassy embassy.keymap \"$dev\"  # second passphrase\n"
              "  sudo head -n 1 \"$dev\"  # prints Second message\n"
              "  sudo hose close \"$dev\"\n", stdout);
    }
    return help ? 0 : 2;
}
}
