// SPDX-License-Identifier: MIT
#ifndef D12MT_PROXY_LINK_ABI_H
#define D12MT_PROXY_LINK_ABI_H

#include <stdint.h>

#define D12MT_PROXY_LINK_VERSION 1u

#define D12MT_PROXY_QUEUE_GUID \
    { 0x63aeea96, 0xa288, 0x46a0, { 0x86, 0x6a, 0x96, 0x8c, 0x42, 0x05, 0x42, 0x83 } }
#define D12MT_PROXY_LINK_GUID \
    { 0x8f4c6d87, 0x6c55, 0x420a, { 0xbc, 0x82, 0x25, 0xfb, 0x0e, 0xfa, 0x34, 0xe4 } }

#if defined(__cplusplus) && !defined(CINTERFACE)
struct ID12MTProxyQueue : IUnknown {
    virtual UINT STDMETHODCALLTYPE TakeDead(uint64_t *cookies, UINT max) = 0;
};
#else
typedef interface ID12MTProxyQueue ID12MTProxyQueue;
typedef struct ID12MTProxyQueueVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTProxyQueue *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTProxyQueue *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTProxyQueue *);
    UINT (STDMETHODCALLTYPE *TakeDead)(ID12MTProxyQueue *, uint64_t *, UINT);
} ID12MTProxyQueueVtbl;
interface ID12MTProxyQueue {
    const ID12MTProxyQueueVtbl *lpVtbl;
};
#endif

struct d12mt_proxy_link
{
    uint32_t struct_size;
    uint32_t version;
    ID12MTProxyQueue *queue;
    uint64_t cookie;
};

#endif
