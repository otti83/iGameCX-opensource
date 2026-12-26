// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
static const GUID IID_D12MTSharedFenceArchive =
    {0x92e1650c, 0x3e1d, 0x4d9a, {0xa1, 0x68, 0x57, 0x3b, 0x4c, 0xc8, 0xd4, 0x02}};

#ifdef __cplusplus
struct ID12MTSharedFenceArchive : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE ExportArchive(uint32_t capacity, void *bytes,
            uint32_t *size) = 0;
    virtual HRESULT STDMETHODCALLTYPE ImportArchive(uint32_t size, const void *bytes) = 0;
};
#else
typedef struct ID12MTSharedFenceArchive ID12MTSharedFenceArchive;
typedef struct ID12MTSharedFenceArchiveVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTSharedFenceArchive *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTSharedFenceArchive *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTSharedFenceArchive *);
    HRESULT (STDMETHODCALLTYPE *ExportArchive)(ID12MTSharedFenceArchive *, uint32_t, void *, uint32_t *);
    HRESULT (STDMETHODCALLTYPE *ImportArchive)(ID12MTSharedFenceArchive *, uint32_t, const void *);
} ID12MTSharedFenceArchiveVtbl;
struct ID12MTSharedFenceArchive { const ID12MTSharedFenceArchiveVtbl *lpVtbl; };
#endif
