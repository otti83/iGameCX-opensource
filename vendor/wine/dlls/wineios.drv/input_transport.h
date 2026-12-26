#ifndef IGX_INPUT_TRANSPORT_H
#define IGX_INPUT_TRANSPORT_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>

#define IGX_INPUT_MAGIC 0x49475849u
#define IGX_INPUT_VERSION 2u
#define IGX_INPUT_READY 2
struct ios_input_shm
{
    uint32_t magic, version, bytes;
    int32_t owner_pid;
    char incarnation[33];
    int32_t ready, drain_busy, fd_read, fd_write;
};

static int igx_input_nonce_valid(const char *nonce)
{
    unsigned int i;
    if (!nonce || strlen(nonce) != 32) return 0;
    for (i = 0; i < 32; ++i)
        if (!((nonce[i] >= '0' && nonce[i] <= '9') ||
              (nonce[i] >= 'a' && nonce[i] <= 'f'))) return 0;
    return 1;
}

static int igx_input_identity(const struct ios_input_shm *p, const char *nonce)
{
    return igx_input_nonce_valid(nonce) && p->magic == IGX_INPUT_MAGIC &&
        p->version == IGX_INPUT_VERSION && p->bytes == sizeof(*p) &&
        p->owner_pid == getpid() && !memcmp(p->incarnation, nonce, 33);
}

static int igx_input_ready(const struct ios_input_shm *p)
{
    return p && __atomic_load_n(&p->ready, __ATOMIC_ACQUIRE) == IGX_INPUT_READY &&
        igx_input_identity(p, getenv("IGAMECX_INPUT_INCARNATION")) &&
        p->fd_read >= 0 && p->fd_write >= 0;
}

static int igx_input_begin_init(struct ios_input_shm *p)
{
    if (!igx_input_identity(p, getenv("IGAMECX_INPUT_INCARNATION"))) return -1;
    for (;;)
    {
        const struct timespec pause = {0, 1000000};
        int32_t expected = 0;
        if (__atomic_compare_exchange_n(&p->ready, &expected, 1, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return 1;
        if (igx_input_ready(p)) return 0;
        if (expected != 1) return -1;
        nanosleep(&pause, NULL);
    }
}

static struct ios_input_shm *igx_input_map(void)
{
    const char *dir = getenv("IGAMECX_WINE_RUNTIME_DIR");
    const char *nonce = getenv("IGAMECX_INPUT_INCARNATION");
    struct ios_input_shm *p = MAP_FAILED;
    struct stat st;
    char path[PATH_MAX];
    int fd, n;
    if (!dir || !*dir || !igx_input_nonce_valid(nonce)) return NULL;
    n = snprintf(path, sizeof(path), "%s/inpipe-v2-%d-%s", dir, (int)getpid(), nonce);
    if (n < 0 || (size_t)n >= sizeof(path)) return NULL;
    fd = open(path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return NULL;
    if (flock(fd, LOCK_EX)) { close(fd); return NULL; }
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) goto done;
    if (!st.st_size && ftruncate(fd, sizeof(*p))) goto done;
    if (st.st_size && st.st_size != sizeof(*p)) goto done;
    p = mmap(NULL, sizeof(*p), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) goto done;
    if (!st.st_size)
    {
        memset(p, 0, sizeof(*p));
        p->magic = IGX_INPUT_MAGIC;
        p->version = IGX_INPUT_VERSION;
        p->bytes = sizeof(*p);
        p->owner_pid = getpid();
        memcpy(p->incarnation, nonce, 33);
        p->fd_read = p->fd_write = -1;
    }
    if (!igx_input_identity(p, nonce))
    {
        munmap(p, sizeof(*p));
        p = MAP_FAILED;
    }
done:
    flock(fd, LOCK_UN);
    close(fd);
    return p == MAP_FAILED ? NULL : p;
}
#endif
