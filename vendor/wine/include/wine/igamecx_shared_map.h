#ifndef __WINE_IGAMECX_SHARED_MAP_H
#define __WINE_IGAMECX_SHARED_MAP_H
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static void *igamecx_shared_map_impl(const char *shm_name, const char *file_leaf,
                                     size_t bytes, int *first_time)
{
    int   first = 0;
    int   fd    = -1;
    const char *backing = "shm";
    const char *rtdir = getenv( "IGAMECX_WINE_RUNTIME_DIR" );

    if ((!rtdir || !*rtdir) && getenv( "IGAMECX_SIM_SCM_PROFILE" ))
    {
        if (first_time) *first_time = 0;
        errno = EINVAL;
        fprintf( stderr, "iGameCX: SCM shared mapping requires a runtime directory\n" );
        return MAP_FAILED;
    }

    if (rtdir && rtdir[0])
    {
        char path[PATH_MAX];
        int length = snprintf( path, sizeof(path), "%s/%s", rtdir, file_leaf );
        if (length < 0 || (size_t)length >= sizeof(path))
        {
            if (first_time) *first_time = 0;
            errno = ENAMETOOLONG;
            return MAP_FAILED;
        }
        fd = open( path, O_CREAT | O_RDWR, 0600 );
        backing = "file";
        if (fd < 0)
            fprintf( stderr, "wineios: shared map open(%s) failed errno=%d\n", path, errno );
    }
    else
    {
        fd = shm_open( shm_name, O_CREAT | O_RDWR, 0600 );
        if (fd < 0)
            fprintf( stderr, "wineios: shared map shm_open(%s) failed errno=%d\n", shm_name, errno );
    }
    if (fd < 0) { if (first_time) *first_time = 0; return MAP_FAILED; }

    struct stat st;
    if (fstat(fd, &st) || ((size_t)st.st_size < bytes && ftruncate(fd, (off_t)bytes)))
    {
        int error = errno;
        close(fd);
        if (first_time) *first_time = 0;
        errno = error;
        return MAP_FAILED;
    }
    first = (size_t)st.st_size < bytes;
    void *p = mmap( NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0 );
    close( fd );
    if (p == MAP_FAILED)
    {
        fprintf( stderr, "wineios: shared map mmap(%s) failed errno=%d\n", file_leaf, errno );
        if (first_time) *first_time = 0;
        return MAP_FAILED;
    }
    fprintf( stderr, "wineios: shared map '%s' backing=%s bytes=%zu first=%d @%p (rtdir=%s)\n",
             file_leaf, backing, bytes, first, p, rtdir ? rtdir : "(none)" );
    if (first_time) *first_time = first;
    return p;
}

#endif
