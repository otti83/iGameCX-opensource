// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>

static const GUID IID_D12MTPresentLatencyControl =
    {0xd474c84e, 0x20ac, 0x41e9, {0x9d, 0x2e, 0x7b, 0x46, 0xc8, 0x67, 0x31, 0xa4}};

#ifdef __cplusplus
struct ID12MTPresentLatencyControl : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Activate(uint32_t limit) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetLimit(uint32_t limit) = 0;
    virtual HRESULT STDMETHODCALLTYPE WaitRetirement(uint32_t timeout_ms) = 0;
    virtual void STDMETHODCALLTYPE Cancel() = 0;
};
#else
typedef struct ID12MTPresentLatencyControl ID12MTPresentLatencyControl;
typedef struct ID12MTPresentLatencyControlVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID12MTPresentLatencyControl *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID12MTPresentLatencyControl *);
    ULONG (STDMETHODCALLTYPE *Release)(ID12MTPresentLatencyControl *);
    HRESULT (STDMETHODCALLTYPE *Activate)(ID12MTPresentLatencyControl *, uint32_t);
    HRESULT (STDMETHODCALLTYPE *SetLimit)(ID12MTPresentLatencyControl *, uint32_t);
    HRESULT (STDMETHODCALLTYPE *WaitRetirement)(ID12MTPresentLatencyControl *, uint32_t);
    void (STDMETHODCALLTYPE *Cancel)(ID12MTPresentLatencyControl *);
} ID12MTPresentLatencyControlVtbl;
struct ID12MTPresentLatencyControl { const ID12MTPresentLatencyControlVtbl *lpVtbl; };
#endif
