#ifndef __WINE_D3D12_D12MT_PROXY_H
#define __WINE_D3D12_D12MT_PROXY_H

#include "windef.h"
#include "d3d12.h"

BOOL igamecx_d12mt_try_create_device( IUnknown *adapter, D3D_FEATURE_LEVEL minimum_feature_level,
                                      REFIID iid, void **device, HRESULT *hr );

BOOL igamecx_d12mt_serialize_root_signature( const D3D12_ROOT_SIGNATURE_DESC *desc,
                                             D3D_ROOT_SIGNATURE_VERSION version,
                                             ID3DBlob **blob, ID3DBlob **error_blob, HRESULT *hr );

#endif
