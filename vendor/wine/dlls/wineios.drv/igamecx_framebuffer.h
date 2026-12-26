#ifndef IGAMECX_FRAMEBUFFER_H
#define IGAMECX_FRAMEBUFFER_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

struct igx_fb_header {
    uint32_t magic, version, width, height, stride, frames, writing, paints;
    uint64_t generation;
    uint64_t padding[3];
};
struct igx_fb_transport {
    int fd;
    pthread_mutex_t local;
    struct igx_fb_header *header;
    uint32_t *pixels;
    size_t size, pixel_bytes;
    uint32_t width, height, stride;
    int writing;
};
_Static_assert(sizeof(struct igx_fb_header) == 64, "framebuffer header ABI");
#define IGX_FB_INITIALIZER { .fd = -1, .local = PTHREAD_MUTEX_INITIALIZER }

static inline int igx_fb_flock(int fd, int operation)
{
    int rc;
    do rc = flock(fd, operation); while (rc && errno == EINTR);
    return rc;
}

static inline int igx_fb_open(struct igx_fb_transport *t, const char *path,
                             uint32_t w, uint32_t h, uint32_t fill)
{
    struct stat st;
    struct igx_fb_header *header = MAP_FAILED;
    size_t size, pixels;
    int fd, fresh;
    if (t->fd != -1 || !w || !h || w > 4096 || h > 4096) return 0;
    pixels = (size_t)w * h * 4;
    size = sizeof(*header) + pixels;
    fd = open(path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return 0;
    if (igx_fb_flock(fd, LOCK_EX)) goto failed;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
        st.st_nlink != 1 || (st.st_mode & 077)) goto failed;
    fresh = st.st_size == 0;
    if (fresh) { if (ftruncate(fd, size)) goto failed; }
    else if (st.st_size != (off_t)size) goto failed;
    header = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (header == MAP_FAILED) goto failed;
    if (fresh) {
        size_t i;
        memset(header, 0, size);
        header->version = 1; header->width = w; header->height = h; header->stride = w * 4;
        arc4random_buf(&header->generation, sizeof(header->generation));
        if (!header->generation) header->generation = 1;
        for (i = 0; i < (size_t)w * h; ++i) ((uint32_t *)(header + 1))[i] = fill;
        __atomic_store_n(&header->magic, 0x49474642, __ATOMIC_RELEASE);
    }
    if (__atomic_load_n(&header->magic, __ATOMIC_ACQUIRE) != 0x49474642 ||
        header->version != 1 || header->width != w || header->height != h ||
        header->stride != w * 4 || !header->generation) goto failed;
    t->fd = fd; t->header = header; t->pixels = (uint32_t *)(header + 1);
    t->size = size; t->pixel_bytes = pixels; t->width = w; t->height = h; t->stride = w * 4;
    igx_fb_flock(fd, LOCK_UN);
    return 1;
failed:
    if (header != MAP_FAILED) munmap(header, size);
    close(fd);
    return 0;
}

static inline int igx_fb_begin_write(struct igx_fb_transport *t)
{
    if (t->fd < 0 || pthread_mutex_lock(&t->local)) return 0;
    if (igx_fb_flock(t->fd, LOCK_EX)) { pthread_mutex_unlock(&t->local); return 0; }
    if (__atomic_load_n(&t->header->writing, __ATOMIC_ACQUIRE)) {
        igx_fb_flock(t->fd, LOCK_UN); pthread_mutex_unlock(&t->local); return 0;
    }
    __atomic_store_n(&t->header->writing, 1, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    t->writing = 1;
    return 1;
}

static inline void igx_fb_end_write(struct igx_fb_transport *t)
{
    uint32_t next = __atomic_load_n(&t->header->frames, __ATOMIC_RELAXED) + 1;
    __atomic_store_n(&t->header->frames, next ? next : 1, __ATOMIC_RELAXED);
    __atomic_store_n(&t->header->writing, 0, __ATOMIC_RELEASE);
    t->writing = 0;
    igx_fb_flock(t->fd, LOCK_UN);
    pthread_mutex_unlock(&t->local);
}

static inline void igx_fb_note_paint(struct igx_fb_transport *t)
{
    __atomic_store_n(&t->header->paints, __atomic_load_n(&t->header->paints, __ATOMIC_RELAXED) + 1,
                     __ATOMIC_RELAXED);
}

static inline int igx_fb_counters(const struct igx_fb_transport *t, uint32_t *frames,
                                  uint32_t *paints, uint32_t *w, uint32_t *h)
{
    if (t->fd < 0 || !t->header) return 0;
    *frames = __atomic_load_n(&t->header->frames, __ATOMIC_RELAXED);
    *paints = __atomic_load_n(&t->header->paints, __ATOMIC_RELAXED);
    *w = t->width; *h = t->height;
    return 1;
}

static inline void *igx_fb_snapshot(struct igx_fb_transport *t, uint32_t *count)
{
    void *copy = NULL;
    uint32_t frames;
    *count = 0;
    if (t->fd < 0 || pthread_mutex_trylock(&t->local)) return NULL;
    if (igx_fb_flock(t->fd, LOCK_SH | LOCK_NB)) { pthread_mutex_unlock(&t->local); return NULL; }
    frames = __atomic_load_n(&t->header->frames, __ATOMIC_ACQUIRE);
    if (frames && !__atomic_load_n(&t->header->writing, __ATOMIC_ACQUIRE) &&
        (copy = malloc(t->pixel_bytes))) {
        memcpy(copy, t->pixels, t->pixel_bytes);
        *count = frames;
    }
    igx_fb_flock(t->fd, LOCK_UN);
    pthread_mutex_unlock(&t->local);
    return copy;
}

static inline void igx_fb_close(struct igx_fb_transport *t)
{
    if (t->fd < 0) return;
    if (t->writing) __atomic_store_n(&t->header->writing, 0, __ATOMIC_RELEASE);
    t->writing = 0;
    munmap(t->header, t->size); close(t->fd); t->fd = -1;
}
#endif
