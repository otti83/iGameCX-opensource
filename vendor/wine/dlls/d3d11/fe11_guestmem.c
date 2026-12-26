#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/mman.h>
#include <mach/mach.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winternl.h"

#include "wine/debug.h"
#include "wine/igamecx_guest_ptr.h"
#include "fe11_unixlib.h"
#include "fe11_unix_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d11);

#define GUEST_GRANULARITY 0x10000

enum { MAP_READ = 1, MAP_WRITE, MAP_READ_WRITE, MAP_WRITE_DISCARD, MAP_WRITE_NO_OVERWRITE };

struct guest_block
{
    char  *host;
    char  *alias;
    SIZE_T size;
};

struct guest_copy
{
    uint64_t context, resource;
    uint32_t subresource, map_type;
    char    *native;
    char    *view;
    SIZE_T   bytes, size;
};

struct guest_memory
{
    pthread_mutex_t     lock;
    struct guest_block *blocks;
    unsigned int        block_count, block_max, recent;
    struct guest_copy  *copies;
    unsigned int        copy_count, copy_max;
    uint64_t            copied_maps;
};

static struct guest_memory *guest_memory;

static struct guest_memory *get_guest_memory(void)
{
    struct guest_memory *mem = __atomic_load_n( &guest_memory, __ATOMIC_ACQUIRE ), *expected = NULL;

    if (mem) return mem;
    if (!(mem = (calloc)( 1, sizeof(*mem) ))) return NULL;
    pthread_mutex_init( &mem->lock, NULL );
    if (__atomic_compare_exchange_n( &guest_memory, &expected, mem, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE )) return mem;
    pthread_mutex_destroy( &mem->lock );
    free( mem );
    return expected;
}

static void *window_alloc( SIZE_T *size )
{
    static ULONG_PTR zero_bits;
    void *ptr = NULL;

    if (!zero_bits)
    {
        SYSTEM_BASIC_INFORMATION info;
        NtQuerySystemInformation( SystemEmulationBasicInformation, &info, sizeof(info), NULL );
        zero_bits = (ULONG_PTR)info.HighestUserAddress | 0x7fffffff;
    }
    if (NtAllocateVirtualMemory( GetCurrentProcess(), &ptr, zero_bits, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE )) return NULL;
    return ptr;
}

static void window_free( void *ptr )
{
    SIZE_T size = 0;
    NtFreeVirtualMemory( GetCurrentProcess(), &ptr, &size, MEM_RELEASE );
}

static unsigned int reap_blocks( struct guest_memory *mem )
{
    unsigned int count;

    for (count = 0;; count++)
    {
        char *alias = NULL;
        unsigned int i;

        pthread_mutex_lock( &mem->lock );
        for (i = 0; i < mem->block_count; i++)
        {
            if (mem->blocks[i].host) continue;
            alias = mem->blocks[i].alias;
            mem->blocks[i] = mem->blocks[--mem->block_count];
            break;
        }
        pthread_mutex_unlock( &mem->lock );
        if (!alias) return count;
        window_free( alias );
    }
}

static BOOL add_block( struct guest_memory *mem, char *host, char *alias, SIZE_T size )
{
    BOOL ret = TRUE;

    pthread_mutex_lock( &mem->lock );
    if (mem->block_count == mem->block_max)
    {
        unsigned int max = mem->block_max ? mem->block_max * 2 : 64;
        struct guest_block *blocks = (realloc)( mem->blocks, max * sizeof(*blocks) );
        if (blocks) { mem->blocks = blocks; mem->block_max = max; }
        else ret = FALSE;
    }
    if (ret) mem->blocks[mem->block_count++] = (struct guest_block){ host, alias, size };
    pthread_mutex_unlock( &mem->lock );
    return ret;
}

static void *block_allocate( void *context, size_t bytes )
{
    struct guest_memory *mem = context;
    SIZE_T size = (bytes + GUEST_GRANULARITY - 1) & ~(SIZE_T)(GUEST_GRANULARITY - 1), alias_size = size;
    vm_prot_t cur, max;
    vm_address_t at;
    char *host, *alias;

    if (!bytes || size < bytes || !NtCurrentTeb()) return NULL;
    reap_blocks( mem );
    if ((host = (mmap)( NULL, size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0 )) == MAP_FAILED) return NULL;
    if (!(alias = window_alloc( &alias_size )))
    {
        WARN( "no room for %#lx bytes in the 32-bit address space, Map will copy.\n", (long)size );
        (munmap)( host, size );
        return NULL;
    }
    at = (vm_address_t)alias;
    if (vm_remap( mach_task_self(), &at, size, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, mach_task_self(), (vm_address_t)host,
                  FALSE, &cur, &max, VM_INHERIT_NONE ) || at != (vm_address_t)alias || !add_block( mem, host, alias, size ))
    {
        ERR( "cannot map %#lx bytes at %p, Map will copy.\n", (long)size, alias );
        window_free( alias );
        (munmap)( host, size );
        return NULL;
    }
    return host;
}

static void block_release( void *context, void *address, size_t bytes )
{
    struct guest_memory *mem = context;
    SIZE_T size = 0;
    unsigned int i;

    pthread_mutex_lock( &mem->lock );
    for (i = 0; i < mem->block_count && mem->blocks[i].host != address; i++) ;
    if (i < mem->block_count)
    {
        size = mem->blocks[i].size;
        mem->blocks[i].host = NULL;
    }
    pthread_mutex_unlock( &mem->lock );
    if (size) (munmap)( address, size );
}

void fe11_guest_attach_device( uint64_t device )
{
    struct guest_memory *mem = get_guest_memory();
    uint32_t hr = mem ? igx_fe11_set_host_memory( device, mem, block_allocate, block_release ) : 0x8007000e;

    if ((int32_t)hr < 0) ERR( "the front end does not take memory from here (hr %#x), every Map of this 32-bit program copies.\n", hr );
}

static uint32_t guest_address( struct guest_memory *mem, const char *ptr, SIZE_T bytes )
{
    uint64_t base = igamecx_guest_base32();
    uint32_t ret = 0;
    unsigned int i;

    if ((uint64_t)(uintptr_t)ptr >= base && (uint64_t)(uintptr_t)ptr - base < 0x100000000ull)
        return (uint32_t)((uint64_t)(uintptr_t)ptr - base);
    pthread_mutex_lock( &mem->lock );
    for (i = 0; i <= mem->block_count && !ret; i++)
    {
        const struct guest_block *block;
        unsigned int n = i ? i - 1 : mem->recent;

        if (n >= mem->block_count) continue;
        block = &mem->blocks[n];
        if (!block->host || ptr < block->host || ptr - block->host > block->size || bytes > block->size - (ptr - block->host)) continue;
        ret = (uint32_t)((uint64_t)(uintptr_t)block->alias - base + (ptr - block->host));
        mem->recent = n;
    }
    pthread_mutex_unlock( &mem->lock );
    return ret;
}

static char *copy_begin( struct guest_memory *mem, const struct fe11_context_map_params *params, char *native, SIZE_T bytes )
{
    struct guest_copy *copy = NULL;
    SIZE_T size = (bytes + GUEST_GRANULARITY - 1) & ~(SIZE_T)(GUEST_GRANULARITY - 1);
    char *view = NULL, *old = NULL;
    unsigned int i;

    if (size < bytes) return NULL;
    pthread_mutex_lock( &mem->lock );
    for (i = 0; i < mem->copy_count; i++)
    {
        struct guest_copy *c = &mem->copies[i];
        if (c->resource || c->size < bytes || c->size > size * 4) continue;
        if (!copy || c->size < copy->size) copy = c;
    }
    if (!copy)
    {
        for (i = 0; i < mem->copy_count && mem->copies[i].resource; i++) ;
        if (i < mem->copy_count && mem->copy_count >= 16) { copy = &mem->copies[i]; old = copy->view; copy->view = NULL; copy->size = 0; }
        else
        {
            if (mem->copy_count == mem->copy_max)
            {
                unsigned int max = mem->copy_max ? mem->copy_max * 2 : 16;
                struct guest_copy *copies = realloc( mem->copies, max * sizeof(*copies) );
                if (!copies) { pthread_mutex_unlock( &mem->lock ); return NULL; }
                mem->copies = copies;
                mem->copy_max = max;
            }
            copy = &mem->copies[mem->copy_count++];
            memset( copy, 0, sizeof(*copy) );
        }
    }
    i = copy - mem->copies;
    copy->context = params->context;
    copy->resource = params->resource;
    copy->subresource = params->subresource;
    copy->map_type = params->map_type;
    copy->native = native;
    copy->bytes = bytes;
    view = copy->view;
    if (!mem->copied_maps++) WARN( "a mapped resource is not in window memory, copying (first of this process).\n" );
    pthread_mutex_unlock( &mem->lock );

    if (old) window_free( old );
    if (!view)
    {
        reap_blocks( mem );
        view = window_alloc( &size );
        pthread_mutex_lock( &mem->lock );
        mem->copies[i].view = view;
        mem->copies[i].size = view ? size : 0;
        if (!view) mem->copies[i].resource = 0;
        pthread_mutex_unlock( &mem->lock );
        if (!view) return NULL;
    }
    if (params->map_type != MAP_WRITE_DISCARD) memcpy( view, native, bytes );
    return view;
}

static char *copy_begin_wait( struct guest_memory *mem, const struct fe11_context_map_params *params, char *native, SIZE_T bytes )
{
    struct fe11_context_flush_params flush = { .context = params->context };
    char *view = copy_begin( mem, params, native, bytes );
    unsigned int i;

    for (i = 0; !view && i < 1000 && igx_fe11_context_is_immediate( params->context ); i++)
    {
        igx_fe11_op_context_flush( &flush );
        if (i) usleep( 1000 );
        if (!reap_blocks( mem ) && i % 100) continue;
        view = copy_begin( mem, params, native, bytes );
    }
    return view;
}

static void copy_changed( char *dst, const char *src, SIZE_T bytes )
{
    SIZE_T i, j;

    for (i = 0; i < bytes; i += 64)
    {
        SIZE_T n = min( bytes - i, 64 );
        if (!memcmp( dst + i, src + i, n )) continue;
        for (j = i; j < i + n; j++) if (dst[j] != src[j]) dst[j] = src[j];
    }
}

void fe11_guest_map( struct fe11_context_map_params *params )
{
    struct guest_memory *mem = get_guest_memory();
    char *native = (char *)(uintptr_t)params->data_ptr, *view;
    SIZE_T bytes = igx_fe11_mapped_bytes( params->resource, params->subresource, params->depth_pitch );
    uint32_t guest = 0;

    if (mem && !(guest = guest_address( mem, native, bytes )) && (view = copy_begin_wait( mem, params, native, bytes )))
        guest = (uint32_t)((uint64_t)(uintptr_t)view - igamecx_guest_base32());
    if (!guest)
    {
        struct fe11_context_unmap_params unmap = { .context = params->context, .resource = params->resource, .subresource = params->subresource };
        ERR( "no room for %#lx mapped bytes in the 32-bit address space.\n", (long)bytes );
        igx_fe11_op_context_unmap( &unmap );
        params->hr = 0x8007000e;
        params->row_pitch = params->depth_pitch = 0;
    }
    params->data_ptr = guest;
}

void fe11_guest_unmap( const struct fe11_context_unmap_params *params )
{
    struct guest_memory *mem = get_guest_memory();
    struct guest_copy copy = { 0 };
    unsigned int i;

    if (!mem) return;
    pthread_mutex_lock( &mem->lock );
    for (i = 0; i < mem->copy_count; i++)
        if (mem->copies[i].resource && mem->copies[i].resource == params->resource && mem->copies[i].context == params->context &&
            mem->copies[i].subresource == params->subresource) break;
    if (i < mem->copy_count) copy = mem->copies[i];
    pthread_mutex_unlock( &mem->lock );
    if (!copy.resource) return;

    if (copy.map_type == MAP_WRITE_NO_OVERWRITE) copy_changed( copy.native, copy.view, copy.bytes );
    else if (copy.map_type != MAP_READ) memcpy( copy.native, copy.view, copy.bytes );
    pthread_mutex_lock( &mem->lock );
    mem->copies[i].resource = 0;
    pthread_mutex_unlock( &mem->lock );
}
