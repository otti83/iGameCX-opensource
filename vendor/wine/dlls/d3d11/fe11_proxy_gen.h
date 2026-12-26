static void STDMETHODCALLTYPE d11thin_device_CheckCounterInfo(
        ID3D11Device *This,
        D3D11_COUNTER_INFO *pCounterInfo)
{
    FIXME("%p ID3D11Device::CheckCounterInfo: unimplemented.\n", This);
    if (pCounterInfo) memset(pCounterInfo, 0, sizeof(*pCounterInfo));
}
static HRESULT STDMETHODCALLTYPE d11thin_device_CheckCounter(
        ID3D11Device *This,
        const D3D11_COUNTER_DESC *pDesc,
        D3D11_COUNTER_TYPE *pType,
        UINT *pActiveCounters,
        LPSTR szName,
        UINT *pNameLength,
        LPSTR szUnits,
        UINT *pUnitsLength,
        LPSTR szDescription,
        UINT *pDescriptionLength)
{
    FIXME("%p ID3D11Device::CheckCounter: unimplemented.\n", This);
    return E_INVALIDARG;
}

static const ID3D11DeviceVtbl d11thin_device_vtbl =
{
    d11thin_device_QueryInterface,
    d11thin_device_AddRef,
    d11thin_device_Release,
    d11thin_device_CreateBuffer,
    d11thin_device_CreateTexture1D,
    d11thin_device_CreateTexture2D,
    d11thin_device_CreateTexture3D,
    d11thin_device_CreateShaderResourceView,
    d11thin_device_CreateUnorderedAccessView,
    d11thin_device_CreateRenderTargetView,
    d11thin_device_CreateDepthStencilView,
    d11thin_device_CreateInputLayout,
    d11thin_device_CreateVertexShader,
    d11thin_device_CreateGeometryShader,
    d11thin_device_CreateGeometryShaderWithStreamOutput,
    d11thin_device_CreatePixelShader,
    d11thin_device_CreateHullShader,
    d11thin_device_CreateDomainShader,
    d11thin_device_CreateComputeShader,
    d11thin_device_CreateClassLinkage,
    d11thin_device_CreateBlendState,
    d11thin_device_CreateDepthStencilState,
    d11thin_device_CreateRasterizerState,
    d11thin_device_CreateSamplerState,
    d11thin_device_CreateQuery,
    d11thin_device_CreatePredicate,
    d11thin_device_CreateCounter,
    d11thin_device_CreateDeferredContext,
    d11thin_device_OpenSharedResource,
    d11thin_device_CheckFormatSupport,
    d11thin_device_CheckMultisampleQualityLevels,
    d11thin_device_CheckCounterInfo,
    d11thin_device_CheckCounter,
    d11thin_device_CheckFeatureSupport,
    d11thin_device_GetPrivateData,
    d11thin_device_SetPrivateData,
    d11thin_device_SetPrivateDataInterface,
    d11thin_device_GetFeatureLevel,
    d11thin_device_GetCreationFlags,
    d11thin_device_GetDeviceRemovedReason,
    d11thin_device_GetImmediateContext,
    d11thin_device_SetExceptionMode,
    d11thin_device_GetExceptionMode,
};

static void STDMETHODCALLTYPE d11thin_context_SetResourceMinLOD(
        ID3D11DeviceContext *This,
        ID3D11Resource *pResource,
        FLOAT MinLOD)
{
    FIXME("%p ID3D11DeviceContext::SetResourceMinLOD: unimplemented.\n", This);
}
static FLOAT STDMETHODCALLTYPE d11thin_context_GetResourceMinLOD(
        ID3D11DeviceContext *This,
        ID3D11Resource *pResource)
{
    FIXME("%p ID3D11DeviceContext::GetResourceMinLOD: unimplemented.\n", This);
    return (FLOAT)0;
}

static const ID3D11DeviceContextVtbl d11thin_context_vtbl =
{
    d11thin_context_QueryInterface,
    d11thin_context_AddRef,
    d11thin_context_Release,
    d11thin_context_GetDevice,
    d11thin_context_GetPrivateData,
    d11thin_context_SetPrivateData,
    d11thin_context_SetPrivateDataInterface,
    d11thin_context_VSSetConstantBuffers,
    d11thin_context_PSSetShaderResources,
    d11thin_context_PSSetShader,
    d11thin_context_PSSetSamplers,
    d11thin_context_VSSetShader,
    d11thin_context_DrawIndexed,
    d11thin_context_Draw,
    d11thin_context_Map,
    d11thin_context_Unmap,
    d11thin_context_PSSetConstantBuffers,
    d11thin_context_IASetInputLayout,
    d11thin_context_IASetVertexBuffers,
    d11thin_context_IASetIndexBuffer,
    d11thin_context_DrawIndexedInstanced,
    d11thin_context_DrawInstanced,
    d11thin_context_GSSetConstantBuffers,
    d11thin_context_GSSetShader,
    d11thin_context_IASetPrimitiveTopology,
    d11thin_context_VSSetShaderResources,
    d11thin_context_VSSetSamplers,
    d11thin_context_Begin,
    d11thin_context_End,
    d11thin_context_GetData,
    d11thin_context_SetPredication,
    d11thin_context_GSSetShaderResources,
    d11thin_context_GSSetSamplers,
    d11thin_context_OMSetRenderTargets,
    d11thin_context_OMSetRenderTargetsAndUnorderedAccessViews,
    d11thin_context_OMSetBlendState,
    d11thin_context_OMSetDepthStencilState,
    d11thin_context_SOSetTargets,
    d11thin_context_DrawAuto,
    d11thin_context_DrawIndexedInstancedIndirect,
    d11thin_context_DrawInstancedIndirect,
    d11thin_context_Dispatch,
    d11thin_context_DispatchIndirect,
    d11thin_context_RSSetState,
    d11thin_context_RSSetViewports,
    d11thin_context_RSSetScissorRects,
    d11thin_context_CopySubresourceRegion,
    d11thin_context_CopyResource,
    d11thin_context_UpdateSubresource,
    d11thin_context_CopyStructureCount,
    d11thin_context_ClearRenderTargetView,
    d11thin_context_ClearUnorderedAccessViewUint,
    d11thin_context_ClearUnorderedAccessViewFloat,
    d11thin_context_ClearDepthStencilView,
    d11thin_context_GenerateMips,
    d11thin_context_SetResourceMinLOD,
    d11thin_context_GetResourceMinLOD,
    d11thin_context_ResolveSubresource,
    d11thin_context_ExecuteCommandList,
    d11thin_context_HSSetShaderResources,
    d11thin_context_HSSetShader,
    d11thin_context_HSSetSamplers,
    d11thin_context_HSSetConstantBuffers,
    d11thin_context_DSSetShaderResources,
    d11thin_context_DSSetShader,
    d11thin_context_DSSetSamplers,
    d11thin_context_DSSetConstantBuffers,
    d11thin_context_CSSetShaderResources,
    d11thin_context_CSSetUnorderedAccessViews,
    d11thin_context_CSSetShader,
    d11thin_context_CSSetSamplers,
    d11thin_context_CSSetConstantBuffers,
    d11thin_context_VSGetConstantBuffers,
    d11thin_context_PSGetShaderResources,
    d11thin_context_PSGetShader,
    d11thin_context_PSGetSamplers,
    d11thin_context_VSGetShader,
    d11thin_context_PSGetConstantBuffers,
    d11thin_context_IAGetInputLayout,
    d11thin_context_IAGetVertexBuffers,
    d11thin_context_IAGetIndexBuffer,
    d11thin_context_GSGetConstantBuffers,
    d11thin_context_GSGetShader,
    d11thin_context_IAGetPrimitiveTopology,
    d11thin_context_VSGetShaderResources,
    d11thin_context_VSGetSamplers,
    d11thin_context_GetPredication,
    d11thin_context_GSGetShaderResources,
    d11thin_context_GSGetSamplers,
    d11thin_context_OMGetRenderTargets,
    d11thin_context_OMGetRenderTargetsAndUnorderedAccessViews,
    d11thin_context_OMGetBlendState,
    d11thin_context_OMGetDepthStencilState,
    d11thin_context_SOGetTargets,
    d11thin_context_RSGetState,
    d11thin_context_RSGetViewports,
    d11thin_context_RSGetScissorRects,
    d11thin_context_HSGetShaderResources,
    d11thin_context_HSGetShader,
    d11thin_context_HSGetSamplers,
    d11thin_context_HSGetConstantBuffers,
    d11thin_context_DSGetShaderResources,
    d11thin_context_DSGetShader,
    d11thin_context_DSGetSamplers,
    d11thin_context_DSGetConstantBuffers,
    d11thin_context_CSGetShaderResources,
    d11thin_context_CSGetUnorderedAccessViews,
    d11thin_context_CSGetShader,
    d11thin_context_CSGetSamplers,
    d11thin_context_CSGetConstantBuffers,
    d11thin_context_ClearState,
    d11thin_context_Flush,
    d11thin_context_GetType,
    d11thin_context_GetContextFlags,
    d11thin_context_FinishCommandList,
};

static const ID3D11Texture2DVtbl d11thin_texture_vtbl =
{
    d11thin_texture_QueryInterface,
    d11thin_texture_AddRef,
    d11thin_texture_Release,
    d11thin_texture_GetDevice,
    d11thin_texture_GetPrivateData,
    d11thin_texture_SetPrivateData,
    d11thin_texture_SetPrivateDataInterface,
    d11thin_texture_GetType,
    d11thin_texture_SetEvictionPriority,
    d11thin_texture_GetEvictionPriority,
    d11thin_texture_GetDesc,
};

static const ID3D11Texture1DVtbl d11thin_tex1d_vtbl =
{
    d11thin_tex1d_QueryInterface,
    d11thin_tex1d_AddRef,
    d11thin_tex1d_Release,
    d11thin_tex1d_GetDevice,
    d11thin_tex1d_GetPrivateData,
    d11thin_tex1d_SetPrivateData,
    d11thin_tex1d_SetPrivateDataInterface,
    d11thin_tex1d_GetType,
    d11thin_tex1d_SetEvictionPriority,
    d11thin_tex1d_GetEvictionPriority,
    d11thin_tex1d_GetDesc,
};

static const ID3D11Texture3DVtbl d11thin_tex3d_vtbl =
{
    d11thin_tex3d_QueryInterface,
    d11thin_tex3d_AddRef,
    d11thin_tex3d_Release,
    d11thin_tex3d_GetDevice,
    d11thin_tex3d_GetPrivateData,
    d11thin_tex3d_SetPrivateData,
    d11thin_tex3d_SetPrivateDataInterface,
    d11thin_tex3d_GetType,
    d11thin_tex3d_SetEvictionPriority,
    d11thin_tex3d_GetEvictionPriority,
    d11thin_tex3d_GetDesc,
};

static const ID3D11BufferVtbl d11thin_buffer_vtbl =
{
    d11thin_buffer_QueryInterface,
    d11thin_buffer_AddRef,
    d11thin_buffer_Release,
    d11thin_buffer_GetDevice,
    d11thin_buffer_GetPrivateData,
    d11thin_buffer_SetPrivateData,
    d11thin_buffer_SetPrivateDataInterface,
    d11thin_buffer_GetType,
    d11thin_buffer_SetEvictionPriority,
    d11thin_buffer_GetEvictionPriority,
    d11thin_buffer_GetDesc,
};

static const ID3D11RenderTargetViewVtbl d11thin_rtv_vtbl =
{
    d11thin_rtv_QueryInterface,
    d11thin_rtv_AddRef,
    d11thin_rtv_Release,
    d11thin_rtv_GetDevice,
    d11thin_rtv_GetPrivateData,
    d11thin_rtv_SetPrivateData,
    d11thin_rtv_SetPrivateDataInterface,
    d11thin_rtv_GetResource,
    d11thin_rtv_GetDesc,
};

static const ID3D11ShaderResourceViewVtbl d11thin_srv_vtbl =
{
    d11thin_srv_QueryInterface,
    d11thin_srv_AddRef,
    d11thin_srv_Release,
    d11thin_srv_GetDevice,
    d11thin_srv_GetPrivateData,
    d11thin_srv_SetPrivateData,
    d11thin_srv_SetPrivateDataInterface,
    d11thin_srv_GetResource,
    d11thin_srv_GetDesc,
};

static const ID3D11DepthStencilViewVtbl d11thin_dsv_vtbl =
{
    d11thin_dsv_QueryInterface,
    d11thin_dsv_AddRef,
    d11thin_dsv_Release,
    d11thin_dsv_GetDevice,
    d11thin_dsv_GetPrivateData,
    d11thin_dsv_SetPrivateData,
    d11thin_dsv_SetPrivateDataInterface,
    d11thin_dsv_GetResource,
    d11thin_dsv_GetDesc,
};

static const ID3D11UnorderedAccessViewVtbl d11thin_uav_vtbl =
{
    d11thin_uav_QueryInterface,
    d11thin_uav_AddRef,
    d11thin_uav_Release,
    d11thin_uav_GetDevice,
    d11thin_uav_GetPrivateData,
    d11thin_uav_SetPrivateData,
    d11thin_uav_SetPrivateDataInterface,
    d11thin_uav_GetResource,
    d11thin_uav_GetDesc,
};

static const ID3D11VertexShaderVtbl d11thin_vs_vtbl =
{
    d11thin_vs_QueryInterface,
    d11thin_vs_AddRef,
    d11thin_vs_Release,
    d11thin_vs_GetDevice,
    d11thin_vs_GetPrivateData,
    d11thin_vs_SetPrivateData,
    d11thin_vs_SetPrivateDataInterface,
};

static const ID3D11PixelShaderVtbl d11thin_ps_vtbl =
{
    d11thin_ps_QueryInterface,
    d11thin_ps_AddRef,
    d11thin_ps_Release,
    d11thin_ps_GetDevice,
    d11thin_ps_GetPrivateData,
    d11thin_ps_SetPrivateData,
    d11thin_ps_SetPrivateDataInterface,
};

static const ID3D11GeometryShaderVtbl d11thin_gs_vtbl =
{
    d11thin_gs_QueryInterface,
    d11thin_gs_AddRef,
    d11thin_gs_Release,
    d11thin_gs_GetDevice,
    d11thin_gs_GetPrivateData,
    d11thin_gs_SetPrivateData,
    d11thin_gs_SetPrivateDataInterface,
};

static const ID3D11HullShaderVtbl d11thin_hs_vtbl =
{
    d11thin_hs_QueryInterface,
    d11thin_hs_AddRef,
    d11thin_hs_Release,
    d11thin_hs_GetDevice,
    d11thin_hs_GetPrivateData,
    d11thin_hs_SetPrivateData,
    d11thin_hs_SetPrivateDataInterface,
};

static const ID3D11DomainShaderVtbl d11thin_ds_vtbl =
{
    d11thin_ds_QueryInterface,
    d11thin_ds_AddRef,
    d11thin_ds_Release,
    d11thin_ds_GetDevice,
    d11thin_ds_GetPrivateData,
    d11thin_ds_SetPrivateData,
    d11thin_ds_SetPrivateDataInterface,
};

static const ID3D11ComputeShaderVtbl d11thin_cs_vtbl =
{
    d11thin_cs_QueryInterface,
    d11thin_cs_AddRef,
    d11thin_cs_Release,
    d11thin_cs_GetDevice,
    d11thin_cs_GetPrivateData,
    d11thin_cs_SetPrivateData,
    d11thin_cs_SetPrivateDataInterface,
};

static const ID3D11InputLayoutVtbl d11thin_il_vtbl =
{
    d11thin_il_QueryInterface,
    d11thin_il_AddRef,
    d11thin_il_Release,
    d11thin_il_GetDevice,
    d11thin_il_GetPrivateData,
    d11thin_il_SetPrivateData,
    d11thin_il_SetPrivateDataInterface,
};

static const ID3D11SamplerStateVtbl d11thin_sampler_vtbl =
{
    d11thin_sampler_QueryInterface,
    d11thin_sampler_AddRef,
    d11thin_sampler_Release,
    d11thin_sampler_GetDevice,
    d11thin_sampler_GetPrivateData,
    d11thin_sampler_SetPrivateData,
    d11thin_sampler_SetPrivateDataInterface,
    d11thin_sampler_GetDesc,
};

static const ID3D11RasterizerStateVtbl d11thin_rs_vtbl =
{
    d11thin_rs_QueryInterface,
    d11thin_rs_AddRef,
    d11thin_rs_Release,
    d11thin_rs_GetDevice,
    d11thin_rs_GetPrivateData,
    d11thin_rs_SetPrivateData,
    d11thin_rs_SetPrivateDataInterface,
    d11thin_rs_GetDesc,
};

static const ID3D11DepthStencilStateVtbl d11thin_dss_vtbl =
{
    d11thin_dss_QueryInterface,
    d11thin_dss_AddRef,
    d11thin_dss_Release,
    d11thin_dss_GetDevice,
    d11thin_dss_GetPrivateData,
    d11thin_dss_SetPrivateData,
    d11thin_dss_SetPrivateDataInterface,
    d11thin_dss_GetDesc,
};

static const ID3D11BlendStateVtbl d11thin_bs_vtbl =
{
    d11thin_bs_QueryInterface,
    d11thin_bs_AddRef,
    d11thin_bs_Release,
    d11thin_bs_GetDevice,
    d11thin_bs_GetPrivateData,
    d11thin_bs_SetPrivateData,
    d11thin_bs_SetPrivateDataInterface,
    d11thin_bs_GetDesc,
};

static const ID3D11QueryVtbl d11thin_query_vtbl =
{
    d11thin_query_QueryInterface,
    d11thin_query_AddRef,
    d11thin_query_Release,
    d11thin_query_GetDevice,
    d11thin_query_GetPrivateData,
    d11thin_query_SetPrivateData,
    d11thin_query_SetPrivateDataInterface,
    d11thin_query_GetDataSize,
    d11thin_query_GetDesc,
};

static const ID3D11PredicateVtbl d11thin_predicate_vtbl =
{
    d11thin_predicate_QueryInterface,
    d11thin_predicate_AddRef,
    d11thin_predicate_Release,
    d11thin_predicate_GetDevice,
    d11thin_predicate_GetPrivateData,
    d11thin_predicate_SetPrivateData,
    d11thin_predicate_SetPrivateDataInterface,
    d11thin_predicate_GetDataSize,
    d11thin_predicate_GetDesc,
};

static const ID3D11CommandListVtbl d11thin_cmdlist_vtbl =
{
    d11thin_cmdlist_QueryInterface,
    d11thin_cmdlist_AddRef,
    d11thin_cmdlist_Release,
    d11thin_cmdlist_GetDevice,
    d11thin_cmdlist_GetPrivateData,
    d11thin_cmdlist_SetPrivateData,
    d11thin_cmdlist_SetPrivateDataInterface,
    d11thin_cmdlist_GetContextFlags,
};

static const ID3DDeviceContextStateVtbl d11thin_ctxstate_vtbl =
{
    d11thin_ctxstate_QueryInterface,
    d11thin_ctxstate_AddRef,
    d11thin_ctxstate_Release,
    d11thin_ctxstate_GetDevice,
    d11thin_ctxstate_GetPrivateData,
    d11thin_ctxstate_SetPrivateData,
    d11thin_ctxstate_SetPrivateDataInterface,
};

static const ID3D11FenceVtbl d11thin_fence_vtbl =
{
    d11thin_fence_QueryInterface,
    d11thin_fence_AddRef,
    d11thin_fence_Release,
    d11thin_fence_GetDevice,
    d11thin_fence_GetPrivateData,
    d11thin_fence_SetPrivateData,
    d11thin_fence_SetPrivateDataInterface,
    d11thin_fence_CreateSharedHandle,
    d11thin_fence_GetCompletedValue,
    d11thin_fence_SetEventOnCompletion,
};

static const ID3D11ClassLinkageVtbl d11thin_linkage_vtbl =
{
    d11thin_linkage_QueryInterface,
    d11thin_linkage_AddRef,
    d11thin_linkage_Release,
    d11thin_linkage_GetDevice,
    d11thin_linkage_GetPrivateData,
    d11thin_linkage_SetPrivateData,
    d11thin_linkage_SetPrivateDataInterface,
    d11thin_linkage_GetClassInstance,
    d11thin_linkage_CreateClassInstance,
};

static HRESULT STDMETHODCALLTYPE d11thin_device5_OpenSharedResource1(
        ID3D11Device5 *This,
        HANDLE hResource,
        REFIID returnedInterface,
        void **ppResource)
{
    FIXME("%p ID3D11Device5::OpenSharedResource1: unimplemented.\n", This);
    if (ppResource) *ppResource = NULL;
    return E_NOTIMPL;
}
static HRESULT STDMETHODCALLTYPE d11thin_device5_OpenSharedResourceByName(
        ID3D11Device5 *This,
        LPCWSTR lpName,
        DWORD dwDesiredAccess,
        REFIID returnedInterface,
        void **ppResource)
{
    FIXME("%p ID3D11Device5::OpenSharedResourceByName: unimplemented.\n", This);
    if (ppResource) *ppResource = NULL;
    return E_NOTIMPL;
}
static void STDMETHODCALLTYPE d11thin_device5_WriteToSubresource(
        ID3D11Device5 *This,
        ID3D11Resource *dst_resource,
        UINT dst_subresource,
        const D3D11_BOX *dst_box,
        const void *src_data,
        UINT src_row_pitch,
        UINT src_depth_pitch)
{
    FIXME("%p ID3D11Device5::WriteToSubresource: unimplemented.\n", This);
}
static void STDMETHODCALLTYPE d11thin_device5_ReadFromSubresource(
        ID3D11Device5 *This,
        void *dst_data,
        UINT dst_row_pitch,
        UINT dst_depth_pitch,
        ID3D11Resource *src_resource,
        UINT src_subresource,
        const D3D11_BOX *src_box)
{
    FIXME("%p ID3D11Device5::ReadFromSubresource: unimplemented.\n", This);
}
static HRESULT STDMETHODCALLTYPE d11thin_device5_RegisterDeviceRemovedEvent(
        ID3D11Device5 *This,
        HANDLE event,
        DWORD *cookie)
{
    FIXME("%p ID3D11Device5::RegisterDeviceRemovedEvent: unimplemented.\n", This);
    return E_NOTIMPL;
}
static void STDMETHODCALLTYPE d11thin_device5_UnregisterDeviceRemoved(
        ID3D11Device5 *This,
        DWORD cookie)
{
    FIXME("%p ID3D11Device5::UnregisterDeviceRemoved: unimplemented.\n", This);
}
static HRESULT STDMETHODCALLTYPE d11thin_device5_OpenSharedFence(
        ID3D11Device5 *This,
        HANDLE handle,
        REFIID iid,
        void **fence)
{
    FIXME("%p ID3D11Device5::OpenSharedFence: unimplemented.\n", This);
    if (fence) *fence = NULL;
    return E_NOTIMPL;
}

static const ID3D11Device5Vtbl d11thin_device5_vtbl =
{
    (void *)d11thin_device_QueryInterface,
    (void *)d11thin_device_AddRef,
    (void *)d11thin_device_Release,
    (void *)d11thin_device_CreateBuffer,
    (void *)d11thin_device_CreateTexture1D,
    (void *)d11thin_device_CreateTexture2D,
    (void *)d11thin_device_CreateTexture3D,
    (void *)d11thin_device_CreateShaderResourceView,
    (void *)d11thin_device_CreateUnorderedAccessView,
    (void *)d11thin_device_CreateRenderTargetView,
    (void *)d11thin_device_CreateDepthStencilView,
    (void *)d11thin_device_CreateInputLayout,
    (void *)d11thin_device_CreateVertexShader,
    (void *)d11thin_device_CreateGeometryShader,
    (void *)d11thin_device_CreateGeometryShaderWithStreamOutput,
    (void *)d11thin_device_CreatePixelShader,
    (void *)d11thin_device_CreateHullShader,
    (void *)d11thin_device_CreateDomainShader,
    (void *)d11thin_device_CreateComputeShader,
    (void *)d11thin_device_CreateClassLinkage,
    (void *)d11thin_device_CreateBlendState,
    (void *)d11thin_device_CreateDepthStencilState,
    (void *)d11thin_device_CreateRasterizerState,
    (void *)d11thin_device_CreateSamplerState,
    (void *)d11thin_device_CreateQuery,
    (void *)d11thin_device_CreatePredicate,
    (void *)d11thin_device_CreateCounter,
    (void *)d11thin_device_CreateDeferredContext,
    (void *)d11thin_device_OpenSharedResource,
    (void *)d11thin_device_CheckFormatSupport,
    (void *)d11thin_device_CheckMultisampleQualityLevels,
    (void *)d11thin_device_CheckCounterInfo,
    (void *)d11thin_device_CheckCounter,
    (void *)d11thin_device_CheckFeatureSupport,
    (void *)d11thin_device_GetPrivateData,
    (void *)d11thin_device_SetPrivateData,
    (void *)d11thin_device_SetPrivateDataInterface,
    (void *)d11thin_device_GetFeatureLevel,
    (void *)d11thin_device_GetCreationFlags,
    (void *)d11thin_device_GetDeviceRemovedReason,
    (void *)d11thin_device_GetImmediateContext,
    (void *)d11thin_device_SetExceptionMode,
    (void *)d11thin_device_GetExceptionMode,
    d11thin_device5_GetImmediateContext1,
    d11thin_device5_CreateDeferredContext1,
    d11thin_device5_CreateBlendState1,
    d11thin_device5_CreateRasterizerState1,
    d11thin_device5_CreateDeviceContextState,
    d11thin_device5_OpenSharedResource1,
    d11thin_device5_OpenSharedResourceByName,
    d11thin_device5_GetImmediateContext2,
    d11thin_device5_CreateDeferredContext2,
    d11thin_device5_GetResourceTiling,
    d11thin_device5_CheckMultisampleQualityLevels1,
    d11thin_device5_CreateTexture2D1,
    d11thin_device5_CreateTexture3D1,
    d11thin_device5_CreateRasterizerState2,
    d11thin_device5_CreateShaderResourceView1,
    d11thin_device5_CreateUnorderedAccessView1,
    d11thin_device5_CreateRenderTargetView1,
    d11thin_device5_CreateQuery1,
    d11thin_device5_GetImmediateContext3,
    d11thin_device5_CreateDeferredContext3,
    d11thin_device5_WriteToSubresource,
    d11thin_device5_ReadFromSubresource,
    d11thin_device5_RegisterDeviceRemovedEvent,
    d11thin_device5_UnregisterDeviceRemoved,
    d11thin_device5_OpenSharedFence,
    d11thin_device5_CreateFence,
};

static HRESULT STDMETHODCALLTYPE d11thin_context4_UpdateTileMappings(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *resource,
        UINT region_count,
        const D3D11_TILED_RESOURCE_COORDINATE *region_start_coordinates,
        const D3D11_TILE_REGION_SIZE *region_sizes,
        ID3D11Buffer *pool,
        UINT range_count,
        const UINT *range_flags,
        const UINT *pool_start_offsets,
        const UINT *range_tile_counts,
        UINT flags)
{
    FIXME("%p ID3D11DeviceContext4::UpdateTileMappings: unimplemented.\n", This);
    return E_NOTIMPL;
}
static HRESULT STDMETHODCALLTYPE d11thin_context4_CopyTileMappings(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *dst_resource,
        const D3D11_TILED_RESOURCE_COORDINATE *dst_start_coordinate,
        ID3D11Resource *src_resource,
        const D3D11_TILED_RESOURCE_COORDINATE *src_start_coordinate,
        const D3D11_TILE_REGION_SIZE *region_size,
        UINT flags)
{
    FIXME("%p ID3D11DeviceContext4::CopyTileMappings: unimplemented.\n", This);
    return E_NOTIMPL;
}
static void STDMETHODCALLTYPE d11thin_context4_CopyTiles(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *resource,
        const D3D11_TILED_RESOURCE_COORDINATE *start_coordinate,
        const D3D11_TILE_REGION_SIZE *size,
        ID3D11Buffer *buffer,
        UINT64 start_offset,
        UINT flags)
{
    FIXME("%p ID3D11DeviceContext4::CopyTiles: unimplemented.\n", This);
}
static void STDMETHODCALLTYPE d11thin_context4_UpdateTiles(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *dst_resource,
        const D3D11_TILED_RESOURCE_COORDINATE *dst_start_coordinate,
        const D3D11_TILE_REGION_SIZE *dst_region_size,
        const void *src_data,
        UINT flags)
{
    FIXME("%p ID3D11DeviceContext4::UpdateTiles: unimplemented.\n", This);
}
static HRESULT STDMETHODCALLTYPE d11thin_context4_ResizeTilePool(
        ID3D11DeviceContext4 *This,
        ID3D11Buffer *pool,
        UINT64 size)
{
    FIXME("%p ID3D11DeviceContext4::ResizeTilePool: unimplemented.\n", This);
    return E_NOTIMPL;
}
static void STDMETHODCALLTYPE d11thin_context4_TiledResourceBarrier(
        ID3D11DeviceContext4 *This,
        ID3D11DeviceChild *before_barrier,
        ID3D11DeviceChild *after_barrier)
{
    FIXME("%p ID3D11DeviceContext4::TiledResourceBarrier: unimplemented.\n", This);
}

static const ID3D11DeviceContext4Vtbl d11thin_context4_vtbl =
{
    (void *)d11thin_context_QueryInterface,
    (void *)d11thin_context_AddRef,
    (void *)d11thin_context_Release,
    (void *)d11thin_context_GetDevice,
    (void *)d11thin_context_GetPrivateData,
    (void *)d11thin_context_SetPrivateData,
    (void *)d11thin_context_SetPrivateDataInterface,
    (void *)d11thin_context_VSSetConstantBuffers,
    (void *)d11thin_context_PSSetShaderResources,
    (void *)d11thin_context_PSSetShader,
    (void *)d11thin_context_PSSetSamplers,
    (void *)d11thin_context_VSSetShader,
    (void *)d11thin_context_DrawIndexed,
    (void *)d11thin_context_Draw,
    (void *)d11thin_context_Map,
    (void *)d11thin_context_Unmap,
    (void *)d11thin_context_PSSetConstantBuffers,
    (void *)d11thin_context_IASetInputLayout,
    (void *)d11thin_context_IASetVertexBuffers,
    (void *)d11thin_context_IASetIndexBuffer,
    (void *)d11thin_context_DrawIndexedInstanced,
    (void *)d11thin_context_DrawInstanced,
    (void *)d11thin_context_GSSetConstantBuffers,
    (void *)d11thin_context_GSSetShader,
    (void *)d11thin_context_IASetPrimitiveTopology,
    (void *)d11thin_context_VSSetShaderResources,
    (void *)d11thin_context_VSSetSamplers,
    (void *)d11thin_context_Begin,
    (void *)d11thin_context_End,
    (void *)d11thin_context_GetData,
    (void *)d11thin_context_SetPredication,
    (void *)d11thin_context_GSSetShaderResources,
    (void *)d11thin_context_GSSetSamplers,
    (void *)d11thin_context_OMSetRenderTargets,
    (void *)d11thin_context_OMSetRenderTargetsAndUnorderedAccessViews,
    (void *)d11thin_context_OMSetBlendState,
    (void *)d11thin_context_OMSetDepthStencilState,
    (void *)d11thin_context_SOSetTargets,
    (void *)d11thin_context_DrawAuto,
    (void *)d11thin_context_DrawIndexedInstancedIndirect,
    (void *)d11thin_context_DrawInstancedIndirect,
    (void *)d11thin_context_Dispatch,
    (void *)d11thin_context_DispatchIndirect,
    (void *)d11thin_context_RSSetState,
    (void *)d11thin_context_RSSetViewports,
    (void *)d11thin_context_RSSetScissorRects,
    (void *)d11thin_context_CopySubresourceRegion,
    (void *)d11thin_context_CopyResource,
    (void *)d11thin_context_UpdateSubresource,
    (void *)d11thin_context_CopyStructureCount,
    (void *)d11thin_context_ClearRenderTargetView,
    (void *)d11thin_context_ClearUnorderedAccessViewUint,
    (void *)d11thin_context_ClearUnorderedAccessViewFloat,
    (void *)d11thin_context_ClearDepthStencilView,
    (void *)d11thin_context_GenerateMips,
    (void *)d11thin_context_SetResourceMinLOD,
    (void *)d11thin_context_GetResourceMinLOD,
    (void *)d11thin_context_ResolveSubresource,
    (void *)d11thin_context_ExecuteCommandList,
    (void *)d11thin_context_HSSetShaderResources,
    (void *)d11thin_context_HSSetShader,
    (void *)d11thin_context_HSSetSamplers,
    (void *)d11thin_context_HSSetConstantBuffers,
    (void *)d11thin_context_DSSetShaderResources,
    (void *)d11thin_context_DSSetShader,
    (void *)d11thin_context_DSSetSamplers,
    (void *)d11thin_context_DSSetConstantBuffers,
    (void *)d11thin_context_CSSetShaderResources,
    (void *)d11thin_context_CSSetUnorderedAccessViews,
    (void *)d11thin_context_CSSetShader,
    (void *)d11thin_context_CSSetSamplers,
    (void *)d11thin_context_CSSetConstantBuffers,
    (void *)d11thin_context_VSGetConstantBuffers,
    (void *)d11thin_context_PSGetShaderResources,
    (void *)d11thin_context_PSGetShader,
    (void *)d11thin_context_PSGetSamplers,
    (void *)d11thin_context_VSGetShader,
    (void *)d11thin_context_PSGetConstantBuffers,
    (void *)d11thin_context_IAGetInputLayout,
    (void *)d11thin_context_IAGetVertexBuffers,
    (void *)d11thin_context_IAGetIndexBuffer,
    (void *)d11thin_context_GSGetConstantBuffers,
    (void *)d11thin_context_GSGetShader,
    (void *)d11thin_context_IAGetPrimitiveTopology,
    (void *)d11thin_context_VSGetShaderResources,
    (void *)d11thin_context_VSGetSamplers,
    (void *)d11thin_context_GetPredication,
    (void *)d11thin_context_GSGetShaderResources,
    (void *)d11thin_context_GSGetSamplers,
    (void *)d11thin_context_OMGetRenderTargets,
    (void *)d11thin_context_OMGetRenderTargetsAndUnorderedAccessViews,
    (void *)d11thin_context_OMGetBlendState,
    (void *)d11thin_context_OMGetDepthStencilState,
    (void *)d11thin_context_SOGetTargets,
    (void *)d11thin_context_RSGetState,
    (void *)d11thin_context_RSGetViewports,
    (void *)d11thin_context_RSGetScissorRects,
    (void *)d11thin_context_HSGetShaderResources,
    (void *)d11thin_context_HSGetShader,
    (void *)d11thin_context_HSGetSamplers,
    (void *)d11thin_context_HSGetConstantBuffers,
    (void *)d11thin_context_DSGetShaderResources,
    (void *)d11thin_context_DSGetShader,
    (void *)d11thin_context_DSGetSamplers,
    (void *)d11thin_context_DSGetConstantBuffers,
    (void *)d11thin_context_CSGetShaderResources,
    (void *)d11thin_context_CSGetUnorderedAccessViews,
    (void *)d11thin_context_CSGetShader,
    (void *)d11thin_context_CSGetSamplers,
    (void *)d11thin_context_CSGetConstantBuffers,
    (void *)d11thin_context_ClearState,
    (void *)d11thin_context_Flush,
    (void *)d11thin_context_GetType,
    (void *)d11thin_context_GetContextFlags,
    (void *)d11thin_context_FinishCommandList,
    d11thin_context4_CopySubresourceRegion1,
    d11thin_context4_UpdateSubresource1,
    d11thin_context4_DiscardResource,
    d11thin_context4_DiscardView,
    d11thin_context4_VSSetConstantBuffers1,
    d11thin_context4_HSSetConstantBuffers1,
    d11thin_context4_DSSetConstantBuffers1,
    d11thin_context4_GSSetConstantBuffers1,
    d11thin_context4_PSSetConstantBuffers1,
    d11thin_context4_CSSetConstantBuffers1,
    d11thin_context4_VSGetConstantBuffers1,
    d11thin_context4_HSGetConstantBuffers1,
    d11thin_context4_DSGetConstantBuffers1,
    d11thin_context4_GSGetConstantBuffers1,
    d11thin_context4_PSGetConstantBuffers1,
    d11thin_context4_CSGetConstantBuffers1,
    d11thin_context4_SwapDeviceContextState,
    d11thin_context4_ClearView,
    d11thin_context4_DiscardView1,
    d11thin_context4_UpdateTileMappings,
    d11thin_context4_CopyTileMappings,
    d11thin_context4_CopyTiles,
    d11thin_context4_UpdateTiles,
    d11thin_context4_ResizeTilePool,
    d11thin_context4_TiledResourceBarrier,
    d11thin_context4_IsAnnotationEnabled,
    d11thin_context4_SetMarkerInt,
    d11thin_context4_BeginEventInt,
    d11thin_context4_EndEvent,
    d11thin_context4_Flush1,
    d11thin_context4_SetHardwareProtectionState,
    d11thin_context4_GetHardwareProtectionState,
    d11thin_context4_Signal,
    d11thin_context4_Wait,
};

static const ID3D11BlendState1Vtbl d11thin_bs1_vtbl =
{
    (void *)d11thin_bs_QueryInterface,
    (void *)d11thin_bs_AddRef,
    (void *)d11thin_bs_Release,
    (void *)d11thin_bs_GetDevice,
    (void *)d11thin_bs_GetPrivateData,
    (void *)d11thin_bs_SetPrivateData,
    (void *)d11thin_bs_SetPrivateDataInterface,
    (void *)d11thin_bs_GetDesc,
    d11thin_bs1_GetDesc1,
};

static const ID3D11RasterizerState2Vtbl d11thin_rs2_vtbl =
{
    (void *)d11thin_rs_QueryInterface,
    (void *)d11thin_rs_AddRef,
    (void *)d11thin_rs_Release,
    (void *)d11thin_rs_GetDevice,
    (void *)d11thin_rs_GetPrivateData,
    (void *)d11thin_rs_SetPrivateData,
    (void *)d11thin_rs_SetPrivateDataInterface,
    (void *)d11thin_rs_GetDesc,
    d11thin_rs2_GetDesc1,
    d11thin_rs2_GetDesc2,
};

static const ID3D11Texture2D1Vtbl d11thin_texture1_vtbl =
{
    (void *)d11thin_texture_QueryInterface,
    (void *)d11thin_texture_AddRef,
    (void *)d11thin_texture_Release,
    (void *)d11thin_texture_GetDevice,
    (void *)d11thin_texture_GetPrivateData,
    (void *)d11thin_texture_SetPrivateData,
    (void *)d11thin_texture_SetPrivateDataInterface,
    (void *)d11thin_texture_GetType,
    (void *)d11thin_texture_SetEvictionPriority,
    (void *)d11thin_texture_GetEvictionPriority,
    (void *)d11thin_texture_GetDesc,
    d11thin_texture1_GetDesc1,
};

static const ID3D11Texture3D1Vtbl d11thin_tex3d1_vtbl =
{
    (void *)d11thin_tex3d_QueryInterface,
    (void *)d11thin_tex3d_AddRef,
    (void *)d11thin_tex3d_Release,
    (void *)d11thin_tex3d_GetDevice,
    (void *)d11thin_tex3d_GetPrivateData,
    (void *)d11thin_tex3d_SetPrivateData,
    (void *)d11thin_tex3d_SetPrivateDataInterface,
    (void *)d11thin_tex3d_GetType,
    (void *)d11thin_tex3d_SetEvictionPriority,
    (void *)d11thin_tex3d_GetEvictionPriority,
    (void *)d11thin_tex3d_GetDesc,
    d11thin_tex3d1_GetDesc1,
};

static const ID3D11ShaderResourceView1Vtbl d11thin_srv1_vtbl =
{
    (void *)d11thin_srv_QueryInterface,
    (void *)d11thin_srv_AddRef,
    (void *)d11thin_srv_Release,
    (void *)d11thin_srv_GetDevice,
    (void *)d11thin_srv_GetPrivateData,
    (void *)d11thin_srv_SetPrivateData,
    (void *)d11thin_srv_SetPrivateDataInterface,
    (void *)d11thin_srv_GetResource,
    (void *)d11thin_srv_GetDesc,
    d11thin_srv1_GetDesc1,
};

static const ID3D11RenderTargetView1Vtbl d11thin_rtv1_vtbl =
{
    (void *)d11thin_rtv_QueryInterface,
    (void *)d11thin_rtv_AddRef,
    (void *)d11thin_rtv_Release,
    (void *)d11thin_rtv_GetDevice,
    (void *)d11thin_rtv_GetPrivateData,
    (void *)d11thin_rtv_SetPrivateData,
    (void *)d11thin_rtv_SetPrivateDataInterface,
    (void *)d11thin_rtv_GetResource,
    (void *)d11thin_rtv_GetDesc,
    d11thin_rtv1_GetDesc1,
};

static const ID3D11UnorderedAccessView1Vtbl d11thin_uav1_vtbl =
{
    (void *)d11thin_uav_QueryInterface,
    (void *)d11thin_uav_AddRef,
    (void *)d11thin_uav_Release,
    (void *)d11thin_uav_GetDevice,
    (void *)d11thin_uav_GetPrivateData,
    (void *)d11thin_uav_SetPrivateData,
    (void *)d11thin_uav_SetPrivateDataInterface,
    (void *)d11thin_uav_GetResource,
    (void *)d11thin_uav_GetDesc,
    d11thin_uav1_GetDesc1,
};

static const ID3D11Query1Vtbl d11thin_query1_vtbl =
{
    (void *)d11thin_query_QueryInterface,
    (void *)d11thin_query_AddRef,
    (void *)d11thin_query_Release,
    (void *)d11thin_query_GetDevice,
    (void *)d11thin_query_GetPrivateData,
    (void *)d11thin_query_SetPrivateData,
    (void *)d11thin_query_SetPrivateDataInterface,
    (void *)d11thin_query_GetDataSize,
    (void *)d11thin_query_GetDesc,
    d11thin_query1_GetDesc1,
};

static void STDMETHODCALLTYPE d11thin_locked_VSSetConstantBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer *const *ppConstantBuffers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_VSSetConstantBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppConstantBuffers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_PSSetShaderResources(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumViews,
        ID3D11ShaderResourceView *const *ppShaderResourceViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_PSSetShaderResources( (ID3D11DeviceContext *)This, StartSlot, NumViews, ppShaderResourceViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_PSSetShader(
        ID3D11DeviceContext4 *This,
        ID3D11PixelShader *pPixelShader,
        ID3D11ClassInstance *const *ppClassInstances,
        UINT NumClassInstances)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_PSSetShader( (ID3D11DeviceContext *)This, pPixelShader, ppClassInstances, NumClassInstances );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_PSSetSamplers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumSamplers,
        ID3D11SamplerState *const *ppSamplers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_PSSetSamplers( (ID3D11DeviceContext *)This, StartSlot, NumSamplers, ppSamplers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_VSSetShader(
        ID3D11DeviceContext4 *This,
        ID3D11VertexShader *pVertexShader,
        ID3D11ClassInstance *const *ppClassInstances,
        UINT NumClassInstances)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_VSSetShader( (ID3D11DeviceContext *)This, pVertexShader, ppClassInstances, NumClassInstances );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DrawIndexed(
        ID3D11DeviceContext4 *This,
        UINT IndexCount,
        UINT StartIndexLocation,
        INT BaseVertexLocation)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DrawIndexed( (ID3D11DeviceContext *)This, IndexCount, StartIndexLocation, BaseVertexLocation );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_Draw(
        ID3D11DeviceContext4 *This,
        UINT VertexCount,
        UINT StartVertexLocation)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_Draw( (ID3D11DeviceContext *)This, VertexCount, StartVertexLocation );
    LeaveCriticalSection( lock );
}
static HRESULT STDMETHODCALLTYPE d11thin_locked_Map(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *pResource,
        UINT Subresource,
        D3D11_MAP MapType,
        UINT MapFlags,
        D3D11_MAPPED_SUBRESOURCE *pMappedResource)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    HRESULT result;
    EnterCriticalSection( lock );
    result = d11thin_context_Map( (ID3D11DeviceContext *)This, pResource, Subresource, MapType, MapFlags, pMappedResource );
    LeaveCriticalSection( lock );
    return result;
}
static void STDMETHODCALLTYPE d11thin_locked_Unmap(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *pResource,
        UINT Subresource)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_Unmap( (ID3D11DeviceContext *)This, pResource, Subresource );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_PSSetConstantBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer *const *ppConstantBuffers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_PSSetConstantBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppConstantBuffers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_IASetInputLayout(
        ID3D11DeviceContext4 *This,
        ID3D11InputLayout *pInputLayout)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_IASetInputLayout( (ID3D11DeviceContext *)This, pInputLayout );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_IASetVertexBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer *const *ppVertexBuffers,
        const UINT *pStrides,
        const UINT *pOffsets)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_IASetVertexBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppVertexBuffers, pStrides, pOffsets );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_IASetIndexBuffer(
        ID3D11DeviceContext4 *This,
        ID3D11Buffer *pIndexBuffer,
        DXGI_FORMAT Format,
        UINT Offset)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_IASetIndexBuffer( (ID3D11DeviceContext *)This, pIndexBuffer, Format, Offset );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DrawIndexedInstanced(
        ID3D11DeviceContext4 *This,
        UINT IndexCountPerInstance,
        UINT InstanceCount,
        UINT StartIndexLocation,
        INT BaseVertexLocation,
        UINT StartInstanceLocation)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DrawIndexedInstanced( (ID3D11DeviceContext *)This, IndexCountPerInstance, InstanceCount, StartIndexLocation, BaseVertexLocation, StartInstanceLocation );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DrawInstanced(
        ID3D11DeviceContext4 *This,
        UINT VertexCountPerInstance,
        UINT InstanceCount,
        UINT StartVertexLocation,
        UINT StartInstanceLocation)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DrawInstanced( (ID3D11DeviceContext *)This, VertexCountPerInstance, InstanceCount, StartVertexLocation, StartInstanceLocation );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_GSSetConstantBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer *const *ppConstantBuffers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_GSSetConstantBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppConstantBuffers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_GSSetShader(
        ID3D11DeviceContext4 *This,
        ID3D11GeometryShader *pShader,
        ID3D11ClassInstance *const *ppClassInstances,
        UINT NumClassInstances)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_GSSetShader( (ID3D11DeviceContext *)This, pShader, ppClassInstances, NumClassInstances );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_IASetPrimitiveTopology(
        ID3D11DeviceContext4 *This,
        D3D11_PRIMITIVE_TOPOLOGY Topology)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_IASetPrimitiveTopology( (ID3D11DeviceContext *)This, Topology );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_VSSetShaderResources(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumViews,
        ID3D11ShaderResourceView *const *ppShaderResourceViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_VSSetShaderResources( (ID3D11DeviceContext *)This, StartSlot, NumViews, ppShaderResourceViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_VSSetSamplers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumSamplers,
        ID3D11SamplerState *const *ppSamplers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_VSSetSamplers( (ID3D11DeviceContext *)This, StartSlot, NumSamplers, ppSamplers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_Begin(
        ID3D11DeviceContext4 *This,
        ID3D11Asynchronous *pAsync)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_Begin( (ID3D11DeviceContext *)This, pAsync );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_End(
        ID3D11DeviceContext4 *This,
        ID3D11Asynchronous *pAsync)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_End( (ID3D11DeviceContext *)This, pAsync );
    LeaveCriticalSection( lock );
}
static HRESULT STDMETHODCALLTYPE d11thin_locked_GetData(
        ID3D11DeviceContext4 *This,
        ID3D11Asynchronous *pAsync,
        void *pData,
        UINT DataSize,
        UINT GetDataFlags)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    HRESULT result;
    EnterCriticalSection( lock );
    result = d11thin_context_GetData( (ID3D11DeviceContext *)This, pAsync, pData, DataSize, GetDataFlags );
    LeaveCriticalSection( lock );
    return result;
}
static void STDMETHODCALLTYPE d11thin_locked_SetPredication(
        ID3D11DeviceContext4 *This,
        ID3D11Predicate *pPredicate,
        BOOL PredicateValue)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_SetPredication( (ID3D11DeviceContext *)This, pPredicate, PredicateValue );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_GSSetShaderResources(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumViews,
        ID3D11ShaderResourceView *const *ppShaderResourceViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_GSSetShaderResources( (ID3D11DeviceContext *)This, StartSlot, NumViews, ppShaderResourceViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_GSSetSamplers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumSamplers,
        ID3D11SamplerState *const *ppSamplers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_GSSetSamplers( (ID3D11DeviceContext *)This, StartSlot, NumSamplers, ppSamplers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_OMSetRenderTargets(
        ID3D11DeviceContext4 *This,
        UINT NumViews,
        ID3D11RenderTargetView *const *ppRenderTargetViews,
        ID3D11DepthStencilView *pDepthStencilView)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_OMSetRenderTargets( (ID3D11DeviceContext *)This, NumViews, ppRenderTargetViews, pDepthStencilView );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_OMSetRenderTargetsAndUnorderedAccessViews(
        ID3D11DeviceContext4 *This,
        UINT NumRTVs,
        ID3D11RenderTargetView *const *ppRenderTargetViews,
        ID3D11DepthStencilView *pDepthStencilView,
        UINT UAVStartSlot,
        UINT NumUAVs,
        ID3D11UnorderedAccessView *const *ppUnorderedAccessViews,
        const UINT *pUAVInitialCounts)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_OMSetRenderTargetsAndUnorderedAccessViews( (ID3D11DeviceContext *)This, NumRTVs, ppRenderTargetViews, pDepthStencilView, UAVStartSlot, NumUAVs, ppUnorderedAccessViews, pUAVInitialCounts );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_OMSetBlendState(
        ID3D11DeviceContext4 *This,
        ID3D11BlendState *pBlendState,
        const FLOAT BlendFactor[4],
        UINT SampleMask)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_OMSetBlendState( (ID3D11DeviceContext *)This, pBlendState, BlendFactor, SampleMask );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_OMSetDepthStencilState(
        ID3D11DeviceContext4 *This,
        ID3D11DepthStencilState *pDepthStencilState,
        UINT StencilRef)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_OMSetDepthStencilState( (ID3D11DeviceContext *)This, pDepthStencilState, StencilRef );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_SOSetTargets(
        ID3D11DeviceContext4 *This,
        UINT NumBuffers,
        ID3D11Buffer *const *ppSOTargets,
        const UINT *pOffsets)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_SOSetTargets( (ID3D11DeviceContext *)This, NumBuffers, ppSOTargets, pOffsets );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DrawAuto(
        ID3D11DeviceContext4 *This)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DrawAuto( (ID3D11DeviceContext *)This );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DrawIndexedInstancedIndirect(
        ID3D11DeviceContext4 *This,
        ID3D11Buffer *pBufferForArgs,
        UINT AlignedByteOffsetForArgs)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DrawIndexedInstancedIndirect( (ID3D11DeviceContext *)This, pBufferForArgs, AlignedByteOffsetForArgs );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DrawInstancedIndirect(
        ID3D11DeviceContext4 *This,
        ID3D11Buffer *pBufferForArgs,
        UINT AlignedByteOffsetForArgs)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DrawInstancedIndirect( (ID3D11DeviceContext *)This, pBufferForArgs, AlignedByteOffsetForArgs );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_Dispatch(
        ID3D11DeviceContext4 *This,
        UINT ThreadGroupCountX,
        UINT ThreadGroupCountY,
        UINT ThreadGroupCountZ)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_Dispatch( (ID3D11DeviceContext *)This, ThreadGroupCountX, ThreadGroupCountY, ThreadGroupCountZ );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DispatchIndirect(
        ID3D11DeviceContext4 *This,
        ID3D11Buffer *pBufferForArgs,
        UINT AlignedByteOffsetForArgs)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DispatchIndirect( (ID3D11DeviceContext *)This, pBufferForArgs, AlignedByteOffsetForArgs );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_RSSetState(
        ID3D11DeviceContext4 *This,
        ID3D11RasterizerState *pRasterizerState)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_RSSetState( (ID3D11DeviceContext *)This, pRasterizerState );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_RSSetViewports(
        ID3D11DeviceContext4 *This,
        UINT NumViewports,
        const D3D11_VIEWPORT *pViewports)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_RSSetViewports( (ID3D11DeviceContext *)This, NumViewports, pViewports );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_RSSetScissorRects(
        ID3D11DeviceContext4 *This,
        UINT NumRects,
        const D3D11_RECT *pRects)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_RSSetScissorRects( (ID3D11DeviceContext *)This, NumRects, pRects );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CopySubresourceRegion(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *pDstResource,
        UINT DstSubresource,
        UINT DstX,
        UINT DstY,
        UINT DstZ,
        ID3D11Resource *pSrcResource,
        UINT SrcSubresource,
        const D3D11_BOX *pSrcBox)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_CopySubresourceRegion( (ID3D11DeviceContext *)This, pDstResource, DstSubresource, DstX, DstY, DstZ, pSrcResource, SrcSubresource, pSrcBox );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CopyResource(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *pDstResource,
        ID3D11Resource *pSrcResource)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_CopyResource( (ID3D11DeviceContext *)This, pDstResource, pSrcResource );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_UpdateSubresource(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *pDstResource,
        UINT DstSubresource,
        const D3D11_BOX *pDstBox,
        const void *pSrcData,
        UINT SrcRowPitch,
        UINT SrcDepthPitch)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_UpdateSubresource( (ID3D11DeviceContext *)This, pDstResource, DstSubresource, pDstBox, pSrcData, SrcRowPitch, SrcDepthPitch );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CopyStructureCount(
        ID3D11DeviceContext4 *This,
        ID3D11Buffer *pDstBuffer,
        UINT DstAlignedByteOffset,
        ID3D11UnorderedAccessView *pSrcView)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_CopyStructureCount( (ID3D11DeviceContext *)This, pDstBuffer, DstAlignedByteOffset, pSrcView );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_ClearRenderTargetView(
        ID3D11DeviceContext4 *This,
        ID3D11RenderTargetView *pRenderTargetView,
        const FLOAT ColorRGBA[4])
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_ClearRenderTargetView( (ID3D11DeviceContext *)This, pRenderTargetView, ColorRGBA );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_ClearUnorderedAccessViewUint(
        ID3D11DeviceContext4 *This,
        ID3D11UnorderedAccessView *pUnorderedAccessView,
        const UINT Values[4])
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_ClearUnorderedAccessViewUint( (ID3D11DeviceContext *)This, pUnorderedAccessView, Values );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_ClearUnorderedAccessViewFloat(
        ID3D11DeviceContext4 *This,
        ID3D11UnorderedAccessView *pUnorderedAccessView,
        const FLOAT Values[4])
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_ClearUnorderedAccessViewFloat( (ID3D11DeviceContext *)This, pUnorderedAccessView, Values );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_ClearDepthStencilView(
        ID3D11DeviceContext4 *This,
        ID3D11DepthStencilView *pDepthStencilView,
        UINT ClearFlags,
        FLOAT Depth,
        UINT8 Stencil)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_ClearDepthStencilView( (ID3D11DeviceContext *)This, pDepthStencilView, ClearFlags, Depth, Stencil );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_GenerateMips(
        ID3D11DeviceContext4 *This,
        ID3D11ShaderResourceView *pShaderResourceView)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_GenerateMips( (ID3D11DeviceContext *)This, pShaderResourceView );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_SetResourceMinLOD(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *pResource,
        FLOAT MinLOD)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_SetResourceMinLOD( (ID3D11DeviceContext *)This, pResource, MinLOD );
    LeaveCriticalSection( lock );
}
static FLOAT STDMETHODCALLTYPE d11thin_locked_GetResourceMinLOD(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *pResource)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    FLOAT result;
    EnterCriticalSection( lock );
    result = d11thin_context_GetResourceMinLOD( (ID3D11DeviceContext *)This, pResource );
    LeaveCriticalSection( lock );
    return result;
}
static void STDMETHODCALLTYPE d11thin_locked_ResolveSubresource(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *pDstResource,
        UINT DstSubresource,
        ID3D11Resource *pSrcResource,
        UINT SrcSubresource,
        DXGI_FORMAT Format)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_ResolveSubresource( (ID3D11DeviceContext *)This, pDstResource, DstSubresource, pSrcResource, SrcSubresource, Format );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_ExecuteCommandList(
        ID3D11DeviceContext4 *This,
        ID3D11CommandList *pCommandList,
        BOOL RestoreContextState)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_ExecuteCommandList( (ID3D11DeviceContext *)This, pCommandList, RestoreContextState );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_HSSetShaderResources(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumViews,
        ID3D11ShaderResourceView *const *ppShaderResourceViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_HSSetShaderResources( (ID3D11DeviceContext *)This, StartSlot, NumViews, ppShaderResourceViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_HSSetShader(
        ID3D11DeviceContext4 *This,
        ID3D11HullShader *pHullShader,
        ID3D11ClassInstance *const *ppClassInstances,
        UINT NumClassInstances)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_HSSetShader( (ID3D11DeviceContext *)This, pHullShader, ppClassInstances, NumClassInstances );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_HSSetSamplers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumSamplers,
        ID3D11SamplerState *const *ppSamplers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_HSSetSamplers( (ID3D11DeviceContext *)This, StartSlot, NumSamplers, ppSamplers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_HSSetConstantBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer *const *ppConstantBuffers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_HSSetConstantBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppConstantBuffers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DSSetShaderResources(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumViews,
        ID3D11ShaderResourceView *const *ppShaderResourceViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DSSetShaderResources( (ID3D11DeviceContext *)This, StartSlot, NumViews, ppShaderResourceViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DSSetShader(
        ID3D11DeviceContext4 *This,
        ID3D11DomainShader *pDomainShader,
        ID3D11ClassInstance *const *ppClassInstances,
        UINT NumClassInstances)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DSSetShader( (ID3D11DeviceContext *)This, pDomainShader, ppClassInstances, NumClassInstances );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DSSetSamplers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumSamplers,
        ID3D11SamplerState *const *ppSamplers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DSSetSamplers( (ID3D11DeviceContext *)This, StartSlot, NumSamplers, ppSamplers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DSSetConstantBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer *const *ppConstantBuffers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DSSetConstantBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppConstantBuffers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CSSetShaderResources(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumViews,
        ID3D11ShaderResourceView *const *ppShaderResourceViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_CSSetShaderResources( (ID3D11DeviceContext *)This, StartSlot, NumViews, ppShaderResourceViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CSSetUnorderedAccessViews(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumUAVs,
        ID3D11UnorderedAccessView *const *ppUnorderedAccessViews,
        const UINT *pUAVInitialCounts)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_CSSetUnorderedAccessViews( (ID3D11DeviceContext *)This, StartSlot, NumUAVs, ppUnorderedAccessViews, pUAVInitialCounts );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CSSetShader(
        ID3D11DeviceContext4 *This,
        ID3D11ComputeShader *pComputeShader,
        ID3D11ClassInstance *const *ppClassInstances,
        UINT NumClassInstances)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_CSSetShader( (ID3D11DeviceContext *)This, pComputeShader, ppClassInstances, NumClassInstances );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CSSetSamplers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumSamplers,
        ID3D11SamplerState *const *ppSamplers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_CSSetSamplers( (ID3D11DeviceContext *)This, StartSlot, NumSamplers, ppSamplers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CSSetConstantBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer *const *ppConstantBuffers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_CSSetConstantBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppConstantBuffers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_VSGetConstantBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer **ppConstantBuffers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_VSGetConstantBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppConstantBuffers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_PSGetShaderResources(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumViews,
        ID3D11ShaderResourceView **ppShaderResourceViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_PSGetShaderResources( (ID3D11DeviceContext *)This, StartSlot, NumViews, ppShaderResourceViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_PSGetShader(
        ID3D11DeviceContext4 *This,
        ID3D11PixelShader **ppPixelShader,
        ID3D11ClassInstance **ppClassInstances,
        UINT *pNumClassInstances)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_PSGetShader( (ID3D11DeviceContext *)This, ppPixelShader, ppClassInstances, pNumClassInstances );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_PSGetSamplers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumSamplers,
        ID3D11SamplerState **ppSamplers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_PSGetSamplers( (ID3D11DeviceContext *)This, StartSlot, NumSamplers, ppSamplers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_VSGetShader(
        ID3D11DeviceContext4 *This,
        ID3D11VertexShader **ppVertexShader,
        ID3D11ClassInstance **ppClassInstances,
        UINT *pNumClassInstances)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_VSGetShader( (ID3D11DeviceContext *)This, ppVertexShader, ppClassInstances, pNumClassInstances );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_PSGetConstantBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer **ppConstantBuffers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_PSGetConstantBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppConstantBuffers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_IAGetInputLayout(
        ID3D11DeviceContext4 *This,
        ID3D11InputLayout **ppInputLayout)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_IAGetInputLayout( (ID3D11DeviceContext *)This, ppInputLayout );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_IAGetVertexBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer **ppVertexBuffers,
        UINT *pStrides,
        UINT *pOffsets)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_IAGetVertexBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppVertexBuffers, pStrides, pOffsets );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_IAGetIndexBuffer(
        ID3D11DeviceContext4 *This,
        ID3D11Buffer **pIndexBuffer,
        DXGI_FORMAT *Format,
        UINT *Offset)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_IAGetIndexBuffer( (ID3D11DeviceContext *)This, pIndexBuffer, Format, Offset );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_GSGetConstantBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer **ppConstantBuffers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_GSGetConstantBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppConstantBuffers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_GSGetShader(
        ID3D11DeviceContext4 *This,
        ID3D11GeometryShader **ppGeometryShader,
        ID3D11ClassInstance **ppClassInstances,
        UINT *pNumClassInstances)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_GSGetShader( (ID3D11DeviceContext *)This, ppGeometryShader, ppClassInstances, pNumClassInstances );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_IAGetPrimitiveTopology(
        ID3D11DeviceContext4 *This,
        D3D11_PRIMITIVE_TOPOLOGY *pTopology)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_IAGetPrimitiveTopology( (ID3D11DeviceContext *)This, pTopology );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_VSGetShaderResources(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumViews,
        ID3D11ShaderResourceView **ppShaderResourceViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_VSGetShaderResources( (ID3D11DeviceContext *)This, StartSlot, NumViews, ppShaderResourceViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_VSGetSamplers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumSamplers,
        ID3D11SamplerState **ppSamplers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_VSGetSamplers( (ID3D11DeviceContext *)This, StartSlot, NumSamplers, ppSamplers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_GetPredication(
        ID3D11DeviceContext4 *This,
        ID3D11Predicate **ppPredicate,
        BOOL *pPredicateValue)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_GetPredication( (ID3D11DeviceContext *)This, ppPredicate, pPredicateValue );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_GSGetShaderResources(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumViews,
        ID3D11ShaderResourceView **ppShaderResourceViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_GSGetShaderResources( (ID3D11DeviceContext *)This, StartSlot, NumViews, ppShaderResourceViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_GSGetSamplers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumSamplers,
        ID3D11SamplerState **ppSamplers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_GSGetSamplers( (ID3D11DeviceContext *)This, StartSlot, NumSamplers, ppSamplers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_OMGetRenderTargets(
        ID3D11DeviceContext4 *This,
        UINT NumViews,
        ID3D11RenderTargetView **ppRenderTargetViews,
        ID3D11DepthStencilView **ppDepthStencilView)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_OMGetRenderTargets( (ID3D11DeviceContext *)This, NumViews, ppRenderTargetViews, ppDepthStencilView );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_OMGetRenderTargetsAndUnorderedAccessViews(
        ID3D11DeviceContext4 *This,
        UINT NumRTVs,
        ID3D11RenderTargetView **ppRenderTargetViews,
        ID3D11DepthStencilView **ppDepthStencilView,
        UINT UAVStartSlot,
        UINT NumUAVs,
        ID3D11UnorderedAccessView **ppUnorderedAccessViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_OMGetRenderTargetsAndUnorderedAccessViews( (ID3D11DeviceContext *)This, NumRTVs, ppRenderTargetViews, ppDepthStencilView, UAVStartSlot, NumUAVs, ppUnorderedAccessViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_OMGetBlendState(
        ID3D11DeviceContext4 *This,
        ID3D11BlendState **ppBlendState,
        FLOAT BlendFactor[4],
        UINT *pSampleMask)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_OMGetBlendState( (ID3D11DeviceContext *)This, ppBlendState, BlendFactor, pSampleMask );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_OMGetDepthStencilState(
        ID3D11DeviceContext4 *This,
        ID3D11DepthStencilState **ppDepthStencilState,
        UINT *pStencilRef)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_OMGetDepthStencilState( (ID3D11DeviceContext *)This, ppDepthStencilState, pStencilRef );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_SOGetTargets(
        ID3D11DeviceContext4 *This,
        UINT NumBuffers,
        ID3D11Buffer **ppSOTargets)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_SOGetTargets( (ID3D11DeviceContext *)This, NumBuffers, ppSOTargets );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_RSGetState(
        ID3D11DeviceContext4 *This,
        ID3D11RasterizerState **ppRasterizerState)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_RSGetState( (ID3D11DeviceContext *)This, ppRasterizerState );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_RSGetViewports(
        ID3D11DeviceContext4 *This,
        UINT *pNumViewports,
        D3D11_VIEWPORT *pViewports)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_RSGetViewports( (ID3D11DeviceContext *)This, pNumViewports, pViewports );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_RSGetScissorRects(
        ID3D11DeviceContext4 *This,
        UINT *pNumRects,
        D3D11_RECT *pRects)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_RSGetScissorRects( (ID3D11DeviceContext *)This, pNumRects, pRects );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_HSGetShaderResources(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumViews,
        ID3D11ShaderResourceView **ppShaderResourceViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_HSGetShaderResources( (ID3D11DeviceContext *)This, StartSlot, NumViews, ppShaderResourceViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_HSGetShader(
        ID3D11DeviceContext4 *This,
        ID3D11HullShader **ppHullShader,
        ID3D11ClassInstance **ppClassInstances,
        UINT *pNumClassInstances)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_HSGetShader( (ID3D11DeviceContext *)This, ppHullShader, ppClassInstances, pNumClassInstances );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_HSGetSamplers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumSamplers,
        ID3D11SamplerState **ppSamplers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_HSGetSamplers( (ID3D11DeviceContext *)This, StartSlot, NumSamplers, ppSamplers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_HSGetConstantBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer **ppConstantBuffers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_HSGetConstantBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppConstantBuffers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DSGetShaderResources(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumViews,
        ID3D11ShaderResourceView **ppShaderResourceViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DSGetShaderResources( (ID3D11DeviceContext *)This, StartSlot, NumViews, ppShaderResourceViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DSGetShader(
        ID3D11DeviceContext4 *This,
        ID3D11DomainShader **ppDomainShader,
        ID3D11ClassInstance **ppClassInstances,
        UINT *pNumClassInstances)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DSGetShader( (ID3D11DeviceContext *)This, ppDomainShader, ppClassInstances, pNumClassInstances );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DSGetSamplers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumSamplers,
        ID3D11SamplerState **ppSamplers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DSGetSamplers( (ID3D11DeviceContext *)This, StartSlot, NumSamplers, ppSamplers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DSGetConstantBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer **ppConstantBuffers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_DSGetConstantBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppConstantBuffers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CSGetShaderResources(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumViews,
        ID3D11ShaderResourceView **ppShaderResourceViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_CSGetShaderResources( (ID3D11DeviceContext *)This, StartSlot, NumViews, ppShaderResourceViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CSGetUnorderedAccessViews(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumUAVs,
        ID3D11UnorderedAccessView **ppUnorderedAccessViews)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_CSGetUnorderedAccessViews( (ID3D11DeviceContext *)This, StartSlot, NumUAVs, ppUnorderedAccessViews );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CSGetShader(
        ID3D11DeviceContext4 *This,
        ID3D11ComputeShader **ppComputeShader,
        ID3D11ClassInstance **ppClassInstances,
        UINT *pNumClassInstances)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_CSGetShader( (ID3D11DeviceContext *)This, ppComputeShader, ppClassInstances, pNumClassInstances );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CSGetSamplers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumSamplers,
        ID3D11SamplerState **ppSamplers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_CSGetSamplers( (ID3D11DeviceContext *)This, StartSlot, NumSamplers, ppSamplers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CSGetConstantBuffers(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer **ppConstantBuffers)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_CSGetConstantBuffers( (ID3D11DeviceContext *)This, StartSlot, NumBuffers, ppConstantBuffers );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_ClearState(
        ID3D11DeviceContext4 *This)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_ClearState( (ID3D11DeviceContext *)This );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_Flush(
        ID3D11DeviceContext4 *This)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context_Flush( (ID3D11DeviceContext *)This );
    LeaveCriticalSection( lock );
}
static D3D11_DEVICE_CONTEXT_TYPE STDMETHODCALLTYPE d11thin_locked_GetType(
        ID3D11DeviceContext4 *This)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    D3D11_DEVICE_CONTEXT_TYPE result;
    EnterCriticalSection( lock );
    result = d11thin_context_GetType( (ID3D11DeviceContext *)This );
    LeaveCriticalSection( lock );
    return result;
}
static UINT STDMETHODCALLTYPE d11thin_locked_GetContextFlags(
        ID3D11DeviceContext4 *This)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    UINT result;
    EnterCriticalSection( lock );
    result = d11thin_context_GetContextFlags( (ID3D11DeviceContext *)This );
    LeaveCriticalSection( lock );
    return result;
}
static HRESULT STDMETHODCALLTYPE d11thin_locked_FinishCommandList(
        ID3D11DeviceContext4 *This,
        BOOL RestoreDeferredContextState,
        ID3D11CommandList **ppCommandList)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    HRESULT result;
    EnterCriticalSection( lock );
    result = d11thin_context_FinishCommandList( (ID3D11DeviceContext *)This, RestoreDeferredContextState, ppCommandList );
    LeaveCriticalSection( lock );
    return result;
}
static void STDMETHODCALLTYPE d11thin_locked_CopySubresourceRegion1(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *pDstResource,
        UINT DstSubresource,
        UINT DstX,
        UINT DstY,
        UINT DstZ,
        ID3D11Resource *pSrcResource,
        UINT SrcSubresource,
        const D3D11_BOX *pSrcBox,
        UINT CopyFlags)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_CopySubresourceRegion1( This, pDstResource, DstSubresource, DstX, DstY, DstZ, pSrcResource, SrcSubresource, pSrcBox, CopyFlags );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_UpdateSubresource1(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *pDstResource,
        UINT DstSubresource,
        const D3D11_BOX *pDstBox,
        const void *pSrcData,
        UINT SrcRowPitch,
        UINT SrcDepthPitch,
        UINT CopyFlags)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_UpdateSubresource1( This, pDstResource, DstSubresource, pDstBox, pSrcData, SrcRowPitch, SrcDepthPitch, CopyFlags );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DiscardResource(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *pResource)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_DiscardResource( This, pResource );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DiscardView(
        ID3D11DeviceContext4 *This,
        ID3D11View *pResourceView)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_DiscardView( This, pResourceView );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_VSSetConstantBuffers1(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer *const *ppConstantBuffers,
        const UINT *pFirstConstant,
        const UINT *pNumConstants)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_VSSetConstantBuffers1( This, StartSlot, NumBuffers, ppConstantBuffers, pFirstConstant, pNumConstants );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_HSSetConstantBuffers1(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer *const *ppConstantBuffers,
        const UINT *pFirstConstant,
        const UINT *pNumConstants)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_HSSetConstantBuffers1( This, StartSlot, NumBuffers, ppConstantBuffers, pFirstConstant, pNumConstants );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DSSetConstantBuffers1(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer *const *ppConstantBuffers,
        const UINT *pFirstConstant,
        const UINT *pNumConstants)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_DSSetConstantBuffers1( This, StartSlot, NumBuffers, ppConstantBuffers, pFirstConstant, pNumConstants );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_GSSetConstantBuffers1(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer *const *ppConstantBuffers,
        const UINT *pFirstConstant,
        const UINT *pNumConstants)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_GSSetConstantBuffers1( This, StartSlot, NumBuffers, ppConstantBuffers, pFirstConstant, pNumConstants );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_PSSetConstantBuffers1(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer *const *ppConstantBuffers,
        const UINT *pFirstConstant,
        const UINT *pNumConstants)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_PSSetConstantBuffers1( This, StartSlot, NumBuffers, ppConstantBuffers, pFirstConstant, pNumConstants );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CSSetConstantBuffers1(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer *const *ppConstantBuffers,
        const UINT *pFirstConstant,
        const UINT *pNumConstants)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_CSSetConstantBuffers1( This, StartSlot, NumBuffers, ppConstantBuffers, pFirstConstant, pNumConstants );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_VSGetConstantBuffers1(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer **ppConstantBuffers,
        UINT *pFirstConstant,
        UINT *pNumConstants)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_VSGetConstantBuffers1( This, StartSlot, NumBuffers, ppConstantBuffers, pFirstConstant, pNumConstants );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_HSGetConstantBuffers1(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer **ppConstantBuffers,
        UINT *pFirstConstant,
        UINT *pNumConstants)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_HSGetConstantBuffers1( This, StartSlot, NumBuffers, ppConstantBuffers, pFirstConstant, pNumConstants );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DSGetConstantBuffers1(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer **ppConstantBuffers,
        UINT *pFirstConstant,
        UINT *pNumConstants)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_DSGetConstantBuffers1( This, StartSlot, NumBuffers, ppConstantBuffers, pFirstConstant, pNumConstants );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_GSGetConstantBuffers1(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer **ppConstantBuffers,
        UINT *pFirstConstant,
        UINT *pNumConstants)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_GSGetConstantBuffers1( This, StartSlot, NumBuffers, ppConstantBuffers, pFirstConstant, pNumConstants );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_PSGetConstantBuffers1(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer **ppConstantBuffers,
        UINT *pFirstConstant,
        UINT *pNumConstants)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_PSGetConstantBuffers1( This, StartSlot, NumBuffers, ppConstantBuffers, pFirstConstant, pNumConstants );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_CSGetConstantBuffers1(
        ID3D11DeviceContext4 *This,
        UINT StartSlot,
        UINT NumBuffers,
        ID3D11Buffer **ppConstantBuffers,
        UINT *pFirstConstant,
        UINT *pNumConstants)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_CSGetConstantBuffers1( This, StartSlot, NumBuffers, ppConstantBuffers, pFirstConstant, pNumConstants );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_SwapDeviceContextState(
        ID3D11DeviceContext4 *This,
        ID3DDeviceContextState *pState,
        ID3DDeviceContextState **ppPreviousState)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_SwapDeviceContextState( This, pState, ppPreviousState );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_ClearView(
        ID3D11DeviceContext4 *This,
        ID3D11View *pView,
        const FLOAT Color[4],
        const D3D11_RECT *pRect,
        UINT NumRects)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_ClearView( This, pView, Color, pRect, NumRects );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_DiscardView1(
        ID3D11DeviceContext4 *This,
        ID3D11View *pResourceView,
        const D3D11_RECT *pRects,
        UINT NumRects)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_DiscardView1( This, pResourceView, pRects, NumRects );
    LeaveCriticalSection( lock );
}
static HRESULT STDMETHODCALLTYPE d11thin_locked_UpdateTileMappings(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *resource,
        UINT region_count,
        const D3D11_TILED_RESOURCE_COORDINATE *region_start_coordinates,
        const D3D11_TILE_REGION_SIZE *region_sizes,
        ID3D11Buffer *pool,
        UINT range_count,
        const UINT *range_flags,
        const UINT *pool_start_offsets,
        const UINT *range_tile_counts,
        UINT flags)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    HRESULT result;
    EnterCriticalSection( lock );
    result = d11thin_context4_UpdateTileMappings( This, resource, region_count, region_start_coordinates, region_sizes, pool, range_count, range_flags, pool_start_offsets, range_tile_counts, flags );
    LeaveCriticalSection( lock );
    return result;
}
static HRESULT STDMETHODCALLTYPE d11thin_locked_CopyTileMappings(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *dst_resource,
        const D3D11_TILED_RESOURCE_COORDINATE *dst_start_coordinate,
        ID3D11Resource *src_resource,
        const D3D11_TILED_RESOURCE_COORDINATE *src_start_coordinate,
        const D3D11_TILE_REGION_SIZE *region_size,
        UINT flags)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    HRESULT result;
    EnterCriticalSection( lock );
    result = d11thin_context4_CopyTileMappings( This, dst_resource, dst_start_coordinate, src_resource, src_start_coordinate, region_size, flags );
    LeaveCriticalSection( lock );
    return result;
}
static void STDMETHODCALLTYPE d11thin_locked_CopyTiles(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *resource,
        const D3D11_TILED_RESOURCE_COORDINATE *start_coordinate,
        const D3D11_TILE_REGION_SIZE *size,
        ID3D11Buffer *buffer,
        UINT64 start_offset,
        UINT flags)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_CopyTiles( This, resource, start_coordinate, size, buffer, start_offset, flags );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_UpdateTiles(
        ID3D11DeviceContext4 *This,
        ID3D11Resource *dst_resource,
        const D3D11_TILED_RESOURCE_COORDINATE *dst_start_coordinate,
        const D3D11_TILE_REGION_SIZE *dst_region_size,
        const void *src_data,
        UINT flags)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_UpdateTiles( This, dst_resource, dst_start_coordinate, dst_region_size, src_data, flags );
    LeaveCriticalSection( lock );
}
static HRESULT STDMETHODCALLTYPE d11thin_locked_ResizeTilePool(
        ID3D11DeviceContext4 *This,
        ID3D11Buffer *pool,
        UINT64 size)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    HRESULT result;
    EnterCriticalSection( lock );
    result = d11thin_context4_ResizeTilePool( This, pool, size );
    LeaveCriticalSection( lock );
    return result;
}
static void STDMETHODCALLTYPE d11thin_locked_TiledResourceBarrier(
        ID3D11DeviceContext4 *This,
        ID3D11DeviceChild *before_barrier,
        ID3D11DeviceChild *after_barrier)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_TiledResourceBarrier( This, before_barrier, after_barrier );
    LeaveCriticalSection( lock );
}
static BOOL STDMETHODCALLTYPE d11thin_locked_IsAnnotationEnabled(
        ID3D11DeviceContext4 *This)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    BOOL result;
    EnterCriticalSection( lock );
    result = d11thin_context4_IsAnnotationEnabled( This );
    LeaveCriticalSection( lock );
    return result;
}
static void STDMETHODCALLTYPE d11thin_locked_SetMarkerInt(
        ID3D11DeviceContext4 *This,
        const WCHAR *label,
        int data)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_SetMarkerInt( This, label, data );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_BeginEventInt(
        ID3D11DeviceContext4 *This,
        const WCHAR *label,
        int data)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_BeginEventInt( This, label, data );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_EndEvent(
        ID3D11DeviceContext4 *This)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_EndEvent( This );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_Flush1(
        ID3D11DeviceContext4 *This,
        D3D11_CONTEXT_TYPE type,
        HANDLE event)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_Flush1( This, type, event );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_SetHardwareProtectionState(
        ID3D11DeviceContext4 *This,
        BOOL enable)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_SetHardwareProtectionState( This, enable );
    LeaveCriticalSection( lock );
}
static void STDMETHODCALLTYPE d11thin_locked_GetHardwareProtectionState(
        ID3D11DeviceContext4 *This,
        BOOL *enable)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    EnterCriticalSection( lock );
    d11thin_context4_GetHardwareProtectionState( This, enable );
    LeaveCriticalSection( lock );
}
static HRESULT STDMETHODCALLTYPE d11thin_locked_Signal(
        ID3D11DeviceContext4 *This,
        ID3D11Fence *fence,
        UINT64 value)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    HRESULT result;
    EnterCriticalSection( lock );
    result = d11thin_context4_Signal( This, fence, value );
    LeaveCriticalSection( lock );
    return result;
}
static HRESULT STDMETHODCALLTYPE d11thin_locked_Wait(
        ID3D11DeviceContext4 *This,
        ID3D11Fence *fence,
        UINT64 value)
{
    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;
    HRESULT result;
    EnterCriticalSection( lock );
    result = d11thin_context4_Wait( This, fence, value );
    LeaveCriticalSection( lock );
    return result;
}

static const ID3D11DeviceContext4Vtbl d11thin_locked_vtbl =
{
    (void *)d11thin_context_QueryInterface,
    (void *)d11thin_context_AddRef,
    (void *)d11thin_context_Release,
    (void *)d11thin_context_GetDevice,
    (void *)d11thin_context_GetPrivateData,
    (void *)d11thin_context_SetPrivateData,
    (void *)d11thin_context_SetPrivateDataInterface,
    d11thin_locked_VSSetConstantBuffers,
    d11thin_locked_PSSetShaderResources,
    d11thin_locked_PSSetShader,
    d11thin_locked_PSSetSamplers,
    d11thin_locked_VSSetShader,
    d11thin_locked_DrawIndexed,
    d11thin_locked_Draw,
    d11thin_locked_Map,
    d11thin_locked_Unmap,
    d11thin_locked_PSSetConstantBuffers,
    d11thin_locked_IASetInputLayout,
    d11thin_locked_IASetVertexBuffers,
    d11thin_locked_IASetIndexBuffer,
    d11thin_locked_DrawIndexedInstanced,
    d11thin_locked_DrawInstanced,
    d11thin_locked_GSSetConstantBuffers,
    d11thin_locked_GSSetShader,
    d11thin_locked_IASetPrimitiveTopology,
    d11thin_locked_VSSetShaderResources,
    d11thin_locked_VSSetSamplers,
    d11thin_locked_Begin,
    d11thin_locked_End,
    d11thin_locked_GetData,
    d11thin_locked_SetPredication,
    d11thin_locked_GSSetShaderResources,
    d11thin_locked_GSSetSamplers,
    d11thin_locked_OMSetRenderTargets,
    d11thin_locked_OMSetRenderTargetsAndUnorderedAccessViews,
    d11thin_locked_OMSetBlendState,
    d11thin_locked_OMSetDepthStencilState,
    d11thin_locked_SOSetTargets,
    d11thin_locked_DrawAuto,
    d11thin_locked_DrawIndexedInstancedIndirect,
    d11thin_locked_DrawInstancedIndirect,
    d11thin_locked_Dispatch,
    d11thin_locked_DispatchIndirect,
    d11thin_locked_RSSetState,
    d11thin_locked_RSSetViewports,
    d11thin_locked_RSSetScissorRects,
    d11thin_locked_CopySubresourceRegion,
    d11thin_locked_CopyResource,
    d11thin_locked_UpdateSubresource,
    d11thin_locked_CopyStructureCount,
    d11thin_locked_ClearRenderTargetView,
    d11thin_locked_ClearUnorderedAccessViewUint,
    d11thin_locked_ClearUnorderedAccessViewFloat,
    d11thin_locked_ClearDepthStencilView,
    d11thin_locked_GenerateMips,
    d11thin_locked_SetResourceMinLOD,
    d11thin_locked_GetResourceMinLOD,
    d11thin_locked_ResolveSubresource,
    d11thin_locked_ExecuteCommandList,
    d11thin_locked_HSSetShaderResources,
    d11thin_locked_HSSetShader,
    d11thin_locked_HSSetSamplers,
    d11thin_locked_HSSetConstantBuffers,
    d11thin_locked_DSSetShaderResources,
    d11thin_locked_DSSetShader,
    d11thin_locked_DSSetSamplers,
    d11thin_locked_DSSetConstantBuffers,
    d11thin_locked_CSSetShaderResources,
    d11thin_locked_CSSetUnorderedAccessViews,
    d11thin_locked_CSSetShader,
    d11thin_locked_CSSetSamplers,
    d11thin_locked_CSSetConstantBuffers,
    d11thin_locked_VSGetConstantBuffers,
    d11thin_locked_PSGetShaderResources,
    d11thin_locked_PSGetShader,
    d11thin_locked_PSGetSamplers,
    d11thin_locked_VSGetShader,
    d11thin_locked_PSGetConstantBuffers,
    d11thin_locked_IAGetInputLayout,
    d11thin_locked_IAGetVertexBuffers,
    d11thin_locked_IAGetIndexBuffer,
    d11thin_locked_GSGetConstantBuffers,
    d11thin_locked_GSGetShader,
    d11thin_locked_IAGetPrimitiveTopology,
    d11thin_locked_VSGetShaderResources,
    d11thin_locked_VSGetSamplers,
    d11thin_locked_GetPredication,
    d11thin_locked_GSGetShaderResources,
    d11thin_locked_GSGetSamplers,
    d11thin_locked_OMGetRenderTargets,
    d11thin_locked_OMGetRenderTargetsAndUnorderedAccessViews,
    d11thin_locked_OMGetBlendState,
    d11thin_locked_OMGetDepthStencilState,
    d11thin_locked_SOGetTargets,
    d11thin_locked_RSGetState,
    d11thin_locked_RSGetViewports,
    d11thin_locked_RSGetScissorRects,
    d11thin_locked_HSGetShaderResources,
    d11thin_locked_HSGetShader,
    d11thin_locked_HSGetSamplers,
    d11thin_locked_HSGetConstantBuffers,
    d11thin_locked_DSGetShaderResources,
    d11thin_locked_DSGetShader,
    d11thin_locked_DSGetSamplers,
    d11thin_locked_DSGetConstantBuffers,
    d11thin_locked_CSGetShaderResources,
    d11thin_locked_CSGetUnorderedAccessViews,
    d11thin_locked_CSGetShader,
    d11thin_locked_CSGetSamplers,
    d11thin_locked_CSGetConstantBuffers,
    d11thin_locked_ClearState,
    d11thin_locked_Flush,
    d11thin_locked_GetType,
    d11thin_locked_GetContextFlags,
    d11thin_locked_FinishCommandList,
    d11thin_locked_CopySubresourceRegion1,
    d11thin_locked_UpdateSubresource1,
    d11thin_locked_DiscardResource,
    d11thin_locked_DiscardView,
    d11thin_locked_VSSetConstantBuffers1,
    d11thin_locked_HSSetConstantBuffers1,
    d11thin_locked_DSSetConstantBuffers1,
    d11thin_locked_GSSetConstantBuffers1,
    d11thin_locked_PSSetConstantBuffers1,
    d11thin_locked_CSSetConstantBuffers1,
    d11thin_locked_VSGetConstantBuffers1,
    d11thin_locked_HSGetConstantBuffers1,
    d11thin_locked_DSGetConstantBuffers1,
    d11thin_locked_GSGetConstantBuffers1,
    d11thin_locked_PSGetConstantBuffers1,
    d11thin_locked_CSGetConstantBuffers1,
    d11thin_locked_SwapDeviceContextState,
    d11thin_locked_ClearView,
    d11thin_locked_DiscardView1,
    d11thin_locked_UpdateTileMappings,
    d11thin_locked_CopyTileMappings,
    d11thin_locked_CopyTiles,
    d11thin_locked_UpdateTiles,
    d11thin_locked_ResizeTilePool,
    d11thin_locked_TiledResourceBarrier,
    d11thin_locked_IsAnnotationEnabled,
    d11thin_locked_SetMarkerInt,
    d11thin_locked_BeginEventInt,
    d11thin_locked_EndEvent,
    d11thin_locked_Flush1,
    d11thin_locked_SetHardwareProtectionState,
    d11thin_locked_GetHardwareProtectionState,
    d11thin_locked_Signal,
    d11thin_locked_Wait,
};

