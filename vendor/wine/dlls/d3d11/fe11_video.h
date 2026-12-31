HRESULT d3d11_video_device_query(void **slot, ID3D11Device *device, REFIID riid, void **out);
HRESULT d3d11_video_context_query(void **slot, ID3D11DeviceContext *context, REFIID riid, void **out);
BOOL d3d11_video_format(DXGI_FORMAT format, BOOL *output);
