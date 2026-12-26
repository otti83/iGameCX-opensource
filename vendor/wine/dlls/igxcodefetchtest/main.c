#include "ntstatus.h"
#define WIN32_NO_STATUS
#include <stdarg.h>
#include <string.h>
#include "windef.h"
#include "winbase.h"
#include "wine/unixlib.h"
#include "igxcodefetchtest.h"

static BOOL unix_ready;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(instance);
        unix_ready = !__wine_init_unix_call();
    }
    return TRUE;
}

UINT32 WINAPI igxCodeFetchQuery(UINT64 guest_ea, UINT32 guest_bits, UINT32 *query_api_present)
{
    struct igx_code_fetch_test_query_params params = {guest_ea, guest_bits, 0, 0, 0};

    if (!unix_ready || WINE_UNIX_CALL(unix_igx_code_fetch_query, &params))
    {
        if (query_api_present) *query_api_present = 0;
        return 1;
    }
    if (query_api_present) *query_api_present = params.query_api_present;
    return params.status;
}

UINT32 WINAPI igxCodeFetchCopy(UINT64 guest_ea, UINT32 guest_bits, UINT32 length,
                              void *bytes, UINT32 *bytes_read)
{
    struct igx_code_fetch_test_copy_params params;

    memset(&params, 0, sizeof(params));
    params.guest_ea = guest_ea;
    params.guest_bits = guest_bits;
    params.length = length;
    if (!unix_ready || length > sizeof(params.bytes) ||
        WINE_UNIX_CALL(unix_igx_code_fetch_copy, &params)) return 6;
    if (bytes_read) *bytes_read = params.bytes_read;
    if (bytes && params.bytes_read) memcpy(bytes, params.bytes, params.bytes_read);
    return params.status;
}

UINT32 WINAPI igxCodeFetchStats(UINT64 *invalidations, UINT64 *bytes)
{
    struct igx_code_fetch_test_stats_params params;

    memset(&params, 0, sizeof(params));
    if (!unix_ready || WINE_UNIX_CALL(unix_igx_code_fetch_stats, &params) || !params.api_present)
        return 0;
    if (invalidations) *invalidations = params.invalidations;
    if (bytes) *bytes = params.bytes;
    return 1;
}
