#include "dxgi_private.h"
#include "wine/unixlib.h"
#include "d12mt_provider.h"

WINE_DEFAULT_DEBUG_CHANNEL(dxgi);

BOOL dxgi_d12mt_provider_requested(void)
{
    const char *backend = getenv("IGAMECX_D3D12_BACKEND");
    return backend && (!strcmp(backend, "d12mt") || !strcmp(backend, "d12mt-thin"));
}

HRESULT dxgi_d12mt_provider_get_snapshot(struct dxgi_d12mt_snapshot *snapshot)
{
    struct dxgi_d12mt_snapshot_params params;
    NTSTATUS status;

    if (__wine_init_unix_call())
    {
        ERR("d12mt DXGI provider unixlib is unavailable.\n");
        return DXGI_ERROR_UNSUPPORTED;
    }

    memset(&params, 0, sizeof(params));
    params.snapshot.size = sizeof(params.snapshot);
    params.snapshot.version = DXGI_D12MT_SNAPSHOT_VERSION;
    if ((status = WINE_UNIX_CALL(unix_dxgi_d12mt_get_snapshot, &params)))
    {
        ERR("d12mt snapshot unix call failed, status %#lx.\n", status);
        return DXGI_ERROR_UNSUPPORTED;
    }
    if (params.result)
    {
        ERR("d12mt snapshot failed (%u): %s.\n", params.result, params.error);
        return DXGI_ERROR_UNSUPPORTED;
    }
    *snapshot = params.snapshot;
    return S_OK;
}
