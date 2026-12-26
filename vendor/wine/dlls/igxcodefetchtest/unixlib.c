#if 0
#pragma makedep unix
#endif

#include "config.h"
#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "wine/unixlib.h"
#include "igxcodefetchtest.h"

typedef NTSTATUS (WINAPI *nt_query_virtual_memory_fn)(HANDLE, const void *, MEMORY_INFORMATION_CLASS,
                                                       void *, SIZE_T, SIZE_T *);
typedef NTSTATUS (WINAPI *nt_read_virtual_memory_fn)(HANDLE, const void *, void *, SIZE_T, SIZE_T *);

enum authority_status
{
    AUTH_QUERY_ERROR = 1,
    AUTH_UNMAPPED = 2,
    AUTH_NONEXEC = 3,
    AUTH_EXECUTABLE = 4,
    AUTH_GUARDED = 5,
    AUTH_COPY_FAILED = 6,
};

static int resolve_query(nt_query_virtual_memory_fn *query)
{
    const char *expected = getenv("IGAMECX_FIXTURE_STABLE_NTDLL");
    Dl_info info;
    char actual_path[PATH_MAX], expected_path[PATH_MAX];

    *query = (nt_query_virtual_memory_fn)dlsym(RTLD_DEFAULT, "NtQueryVirtualMemory");
    if (!*query || !expected || !*expected || !dladdr((const void *)*query, &info) || !info.dli_fname)
        return 0;
    if (!realpath(info.dli_fname, actual_path) || !realpath(expected, expected_path)) return 0;
    return !strcmp(actual_path, expected_path);
}

static int managed_address(const struct igx_code_fetch_test_query_params *params, uintptr_t *managed)
{
    const char *base_text, *end;
    unsigned long long base;

    if (params->guest_bits == 32)
    {
        if (params->guest_ea > UINT32_MAX || !(base_text = getenv("IGAMECX_GUEST_BASE")) || !*base_text)
            return 0;
        errno = 0;
        base = strtoull(base_text, (char **)&end, 16);
        if (errno || *end || base > UINTPTR_MAX || (base & UINT64_C(0xffffffff))) return 0;
        if ((uintptr_t)base > UINTPTR_MAX - (uint32_t)params->guest_ea) return 0;
        *managed = (uintptr_t)base + (uint32_t)params->guest_ea;
        return *managed >= (uintptr_t)base && *managed - (uintptr_t)base < UINT64_C(0x100000000);
    }
    if (params->guest_bits != 64 || params->guest_ea > UINTPTR_MAX) return 0;
    *managed = (uintptr_t)params->guest_ea;
    return (uint64_t)*managed == params->guest_ea;
}

static NTSTATUS code_fetch_query(void *args)
{
    struct igx_code_fetch_test_query_params *params = args;
    nt_query_virtual_memory_fn query;
    MEMORY_BASIC_INFORMATION info;
    uintptr_t managed, region_base, region_end;
    SIZE_T returned = 0;
    NTSTATUS status;

    params->query_api_present = resolve_query(&query);
    params->status = AUTH_QUERY_ERROR;
    params->ntstatus = 0;
    if (!params->query_api_present || !managed_address(params, &managed)) return STATUS_SUCCESS;

    memset(&info, 0, sizeof(info));
    status = query(NtCurrentProcess(), (const void *)managed, MemoryBasicInformation,
                   &info, sizeof(info), &returned);
    params->ntstatus = status;
    if (status || returned != sizeof(info)) return STATUS_SUCCESS;
    region_base = (uintptr_t)info.BaseAddress;
    if (info.RegionSize > UINTPTR_MAX - region_base) return STATUS_SUCCESS;
    region_end = region_base + info.RegionSize;
    if (managed < region_base || managed >= region_end) return STATUS_SUCCESS;

    if (info.State == MEM_FREE || info.State == MEM_RESERVE) params->status = AUTH_UNMAPPED;
    else if (info.State != MEM_COMMIT) params->status = AUTH_QUERY_ERROR;
    else if (info.Protect & PAGE_GUARD) params->status = AUTH_GUARDED;
    else if (info.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                            PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
        params->status = AUTH_EXECUTABLE;
    else params->status = AUTH_NONEXEC;
    return STATUS_SUCCESS;
}

static NTSTATUS code_fetch_copy(void *args)
{
    struct igx_code_fetch_test_copy_params *params = args;
    nt_query_virtual_memory_fn query;
    nt_read_virtual_memory_fn read;
    uintptr_t managed;
    SIZE_T bytes_read = 0;
    NTSTATUS status;

    params->status = AUTH_COPY_FAILED;
    params->bytes_read = 0;
    params->ntstatus = 0;
    params->query_api_present = resolve_query(&query);
    read = (nt_read_virtual_memory_fn)dlsym(RTLD_DEFAULT, "NtReadVirtualMemory");
    if (!params->query_api_present || !read || params->length > sizeof(params->bytes) ||
        !managed_address((const struct igx_code_fetch_test_query_params *)params, &managed))
        return STATUS_SUCCESS;
    status = read(NtCurrentProcess(), (const void *)managed, params->bytes, params->length, &bytes_read);
    params->ntstatus = status;
    params->bytes_read = bytes_read;
    if (!status && bytes_read == params->length) params->status = AUTH_EXECUTABLE;
    return STATUS_SUCCESS;
}

static NTSTATUS code_fetch_stats(void *args)
{
    struct igx_code_fetch_test_stats_params *params = args;
    uint64_t (*invalidations)(void);
    uint64_t (*bytes)(void);

    memset(params, 0, sizeof(*params));
    invalidations = (uint64_t (*)(void))dlsym(RTLD_DEFAULT, "igamecx_jit_smc_invalidations");
    bytes = (uint64_t (*)(void))dlsym(RTLD_DEFAULT, "igamecx_jit_smc_bytes");
    if (invalidations && bytes)
    {
        params->invalidations = invalidations();
        params->bytes = bytes();
        params->api_present = 1;
    }
    return STATUS_SUCCESS;
}

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    code_fetch_query,
    code_fetch_copy,
    code_fetch_stats,
};

const unixlib_entry_t __wine_unix_call_wow64_funcs[] =
{
    code_fetch_query,
    code_fetch_copy,
    code_fetch_stats,
};

C_ASSERT(ARRAY_SIZE(__wine_unix_call_funcs) == unix_igx_code_fetch_test_func_count);
C_ASSERT(ARRAY_SIZE(__wine_unix_call_wow64_funcs) == unix_igx_code_fetch_test_func_count);
C_ASSERT(sizeof(struct igx_code_fetch_test_query_params) == 24);
C_ASSERT(sizeof(struct igx_code_fetch_test_copy_params) == 96);
C_ASSERT(sizeof(struct igx_code_fetch_test_stats_params) == 24);
C_ASSERT(sizeof(MEMORY_BASIC_INFORMATION) == 48);
C_ASSERT(offsetof(MEMORY_BASIC_INFORMATION, RegionSize) == 24);
C_ASSERT(offsetof(MEMORY_BASIC_INFORMATION, Protect) == 36);
