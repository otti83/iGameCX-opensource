/*
 * Copyright 2018 Józef Kucia for CodeWeavers
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 *
 */

#define COBJMACROS
#define VKD3D_NO_VULKAN_H
#define VKD3D_NO_WIN32_TYPES

#include "windef.h"
#include "dxgi1_6.h"
#include "d3d12.h"
#include "wine/vulkan.h"

#include <vkd3d.h>

#include "initguid.h"
#include "dxcore.h"
#include "wine/wined3d.h"
#include "wine/winedxgi.h"
#include "wine/debug.h"

#include "d12mt_proxy.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d12);
WINE_DECLARE_DEBUG_CHANNEL(winediag);

HRESULT WINAPI D3D12EnableExperimentalFeatures(UINT feature_count, const IID *iids, void *configurations,
        UINT *configurations_sizes);

static HMODULE vulkan_module;

static __typeof__(vkd3d_create_instance) *p_vkd3d_create_instance;
static __typeof__(vkd3d_instance_decref) *p_vkd3d_instance_decref;
static __typeof__(vkd3d_instance_get_vk_instance) *p_vkd3d_instance_get_vk_instance;
static __typeof__(vkd3d_create_device) *p_vkd3d_create_device;
static __typeof__(vkd3d_serialize_root_signature) *p_vkd3d_serialize_root_signature;
static __typeof__(vkd3d_serialize_versioned_root_signature) *p_vkd3d_serialize_versioned_root_signature;
static __typeof__(vkd3d_create_root_signature_deserializer) *p_vkd3d_create_root_signature_deserializer;
static __typeof__(vkd3d_create_versioned_root_signature_deserializer) *p_vkd3d_create_versioned_root_signature_deserializer;

static BOOL WINAPI load_vkd3d_once(INIT_ONCE *once, void *param, void **context)
{
    HMODULE module = LoadLibraryW(L"wined3d.dll");

    if (!module)
    {
        ERR_(winediag)("Failed to load wined3d.dll (disabled via WINEDLLOVERRIDES?) — the vkd3d D3D12 backend is unavailable.\n");
        return TRUE;
    }
#define LOAD_FUNC(f) p_##f = (void *)GetProcAddress(module, #f)
    LOAD_FUNC(vkd3d_create_instance);
    LOAD_FUNC(vkd3d_instance_decref);
    LOAD_FUNC(vkd3d_instance_get_vk_instance);
    LOAD_FUNC(vkd3d_create_device);
    LOAD_FUNC(vkd3d_serialize_root_signature);
    LOAD_FUNC(vkd3d_serialize_versioned_root_signature);
    LOAD_FUNC(vkd3d_create_root_signature_deserializer);
    LOAD_FUNC(vkd3d_create_versioned_root_signature_deserializer);
#undef LOAD_FUNC
    if (!p_vkd3d_create_instance || !p_vkd3d_instance_decref || !p_vkd3d_instance_get_vk_instance
            || !p_vkd3d_create_device || !p_vkd3d_serialize_root_signature
            || !p_vkd3d_serialize_versioned_root_signature || !p_vkd3d_create_root_signature_deserializer
            || !p_vkd3d_create_versioned_root_signature_deserializer)
    {
        ERR("wined3d.dll is missing vkd3d entry points.\n");
        p_vkd3d_create_device = NULL;
    }
    return TRUE;
}

static BOOL vkd3d_funcs_ready(void)
{
    static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;

    InitOnceExecuteOnce(&init_once, load_vkd3d_once, NULL, NULL);
    return p_vkd3d_create_device != NULL;
}

/* FIXME: We should unload vulkan-1.dll. */
static BOOL WINAPI load_vulkan_dll_once(INIT_ONCE *once, void *param, void **context)
{
    return TRUE;
}

static PFN_vkGetInstanceProcAddr load_vulkan(void)
{
    static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;

    InitOnceExecuteOnce(&init_once, load_vulkan_dll_once, NULL, NULL);

    if (vulkan_module)
        return (void *)GetProcAddress(vulkan_module, "vkGetInstanceProcAddr");

    return NULL;
}

HRESULT WINAPI D3D12GetDebugInterface(REFIID iid, void **debug)
{
    TRACE("iid %s, debug %p.\n", debugstr_guid(iid), debug);

    WARN("Returning DXGI_ERROR_SDK_COMPONENT_MISSING.\n");
    return DXGI_ERROR_SDK_COMPONENT_MISSING;
}

struct igx_device_factory
{
    ID3D12DeviceFactory ID3D12DeviceFactory_iface;
    LONG refcount;
    D3D12_DEVICE_FACTORY_FLAGS flags;
};

static inline struct igx_device_factory *impl_from_factory(ID3D12DeviceFactory *iface)
{
    return CONTAINING_RECORD(iface, struct igx_device_factory, ID3D12DeviceFactory_iface);
}

static HRESULT STDMETHODCALLTYPE factory_QueryInterface(ID3D12DeviceFactory *iface, REFIID iid, void **object)
{
    if (IsEqualGUID(iid, &IID_ID3D12DeviceFactory) || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID3D12DeviceFactory_AddRef(iface);
        *object = iface;
        return S_OK;
    }
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE factory_AddRef(ID3D12DeviceFactory *iface)
{
    return InterlockedIncrement(&impl_from_factory(iface)->refcount);
}

static ULONG STDMETHODCALLTYPE factory_Release(ID3D12DeviceFactory *iface)
{
    ULONG refcount = InterlockedDecrement(&impl_from_factory(iface)->refcount);

    if (!refcount) free(impl_from_factory(iface));
    return refcount;
}

static HRESULT STDMETHODCALLTYPE factory_InitializeFromGlobalState(ID3D12DeviceFactory *iface) { return S_OK; }
static HRESULT STDMETHODCALLTYPE factory_ApplyToGlobalState(ID3D12DeviceFactory *iface) { return S_OK; }

static HRESULT STDMETHODCALLTYPE factory_SetFlags(ID3D12DeviceFactory *iface, D3D12_DEVICE_FACTORY_FLAGS flags)
{
    impl_from_factory(iface)->flags = flags;
    return S_OK;
}

static D3D12_DEVICE_FACTORY_FLAGS STDMETHODCALLTYPE factory_GetFlags(ID3D12DeviceFactory *iface)
{
    return impl_from_factory(iface)->flags;
}

static HRESULT STDMETHODCALLTYPE factory_GetConfigurationInterface(ID3D12DeviceFactory *iface, REFCLSID clsid,
        REFIID iid, void **object)
{
    return D3D12GetInterface(clsid, iid, object);
}

static HRESULT STDMETHODCALLTYPE factory_EnableExperimentalFeatures(ID3D12DeviceFactory *iface, UINT count,
        const IID *iids, void *structs, UINT *sizes)
{
    return D3D12EnableExperimentalFeatures(count, iids, structs, sizes);
}

static HRESULT STDMETHODCALLTYPE factory_CreateDevice(ID3D12DeviceFactory *iface, IUnknown *adapter,
        D3D_FEATURE_LEVEL level, REFIID iid, void **device)
{
    return D3D12CreateDevice(adapter, level, iid, device);
}

static const ID3D12DeviceFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_InitializeFromGlobalState,
    factory_ApplyToGlobalState,
    factory_SetFlags,
    factory_GetFlags,
    factory_GetConfigurationInterface,
    factory_EnableExperimentalFeatures,
    factory_CreateDevice,
};

static HRESULT STDMETHODCALLTYPE config_QueryInterface(ID3D12SDKConfiguration1 *iface, REFIID iid, void **object)
{
    if (IsEqualGUID(iid, &IID_ID3D12SDKConfiguration1) || IsEqualGUID(iid, &IID_ID3D12SDKConfiguration)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        *object = iface;
        return S_OK;
    }
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE config_AddRef(ID3D12SDKConfiguration1 *iface) { return 2; }
static ULONG STDMETHODCALLTYPE config_Release(ID3D12SDKConfiguration1 *iface) { return 1; }

static HRESULT STDMETHODCALLTYPE config_SetSDKVersion(ID3D12SDKConfiguration1 *iface, UINT version, const char *path)
{
    ERR_(winediag)("iGameCX: ID3D12SDKConfiguration::SetSDKVersion(%u, %s): refused (needs developer mode on Windows).\n",
            version, debugstr_a(path));
    return E_FAIL;
}

static HRESULT STDMETHODCALLTYPE config_CreateDeviceFactory(ID3D12SDKConfiguration1 *iface, UINT version,
        const char *path, REFIID iid, void **object)
{
    struct igx_device_factory *factory;
    HRESULT hr;

    if (!object) return E_POINTER;
    *object = NULL;
    if (!version) return E_INVALIDARG;
    ERR_(winediag)("iGameCX: D3D12 SDK %u (%s) asked for a device factory; the built-in runtime serves it.\n",
            version, debugstr_a(path));
    if (!(factory = calloc(1, sizeof(*factory)))) return E_OUTOFMEMORY;
    factory->ID3D12DeviceFactory_iface.lpVtbl = &factory_vtbl;
    factory->refcount = 1;
    hr = factory_QueryInterface(&factory->ID3D12DeviceFactory_iface, iid, object);
    factory_Release(&factory->ID3D12DeviceFactory_iface);
    return hr;
}

static void STDMETHODCALLTYPE config_FreeUnusedSDKs(ID3D12SDKConfiguration1 *iface) {}

static const ID3D12SDKConfiguration1Vtbl config_vtbl =
{
    config_QueryInterface,
    config_AddRef,
    config_Release,
    config_SetSDKVersion,
    config_CreateDeviceFactory,
    config_FreeUnusedSDKs,
};

static ID3D12SDKConfiguration1 sdk_configuration = { &config_vtbl };

HRESULT WINAPI D3D12GetInterface(REFCLSID clsid, REFIID iid, void **object)
{
    TRACE("clsid %s, iid %s, object %p.\n", debugstr_guid(clsid), debugstr_guid(iid), object);

    if (IsEqualGUID(clsid, &CLSID_D3D12SDKConfiguration))
        return config_QueryInterface(&sdk_configuration, iid, object);

    ERR_(winediag)("iGameCX: D3D12GetInterface(clsid %s, iid %s) -- not provided, returning E_NOINTERFACE.\n",
            debugstr_guid(clsid), debugstr_guid(iid));
    if (object)
        *object = NULL;
    return E_NOINTERFACE;
}

HRESULT WINAPI D3D12EnableExperimentalFeatures(UINT feature_count,
        const IID *iids, void *configurations, UINT *configurations_sizes)
{
    FIXME("feature_count %u, iids %p, configurations %p, configurations_sizes %p stub!\n",
            feature_count, iids, configurations, configurations_sizes);

    return E_NOINTERFACE;
}

static HRESULT d3d12_signal_event(HANDLE event)
{
    return SetEvent(event) ? S_OK : E_FAIL;
}

static HRESULT d3d12_get_dxgi_adapter_for_dxcore_adapter(IDXCoreAdapter *adapter,
        IDXGIAdapter **dxgi_adapter)
{
    IDXGIFactory4 *factory;
    HRESULT hr;
    LUID luid;

    if (FAILED(hr = IDXCoreAdapter_GetProperty(adapter, InstanceLuid, sizeof(luid), &luid)))
    {
        WARN("Failed to get LUID for dxcore adapter, hr %#lx.\n", hr);
        return hr;
    }

    if (FAILED(hr = CreateDXGIFactory2(0, &IID_IDXGIFactory4, (void **)&factory)))
    {
        WARN("Failed to create DXGI factory, hr %#lx.\n", hr);
        return hr;
    }

    if (FAILED(hr = IDXGIFactory4_EnumAdapterByLuid(factory, luid, &IID_IDXGIAdapter,
            (void **)dxgi_adapter)))
    {
        WARN("Failed to enumerate adapter by LUID, hr %#lx.\n", hr);
    }

    IDXGIFactory4_Release(factory);

    return hr;
}

static HRESULT d3d12_get_adapter(IWineDXGIAdapter **wine_adapter, IUnknown *adapter)
{
    IDXGIAdapter *dxgi_adapter = NULL;
    IDXGIFactory4 *factory = NULL;
    IDXCoreAdapter *dxcore_adapter;
    HRESULT hr;

    if (!adapter)
    {
        if (FAILED(hr = CreateDXGIFactory2(0, &IID_IDXGIFactory4, (void **)&factory)))
        {
            WARN("Failed to create DXGI factory, hr %#lx.\n", hr);
            goto done;
        }

        if (FAILED(hr = IDXGIFactory4_EnumAdapters(factory, 0, &dxgi_adapter)))
        {
            WARN("Failed to enumerate primary adapter, hr %#lx.\n", hr);
            goto done;
        }

        adapter = (IUnknown *)dxgi_adapter;
    }
    else if (SUCCEEDED(IUnknown_QueryInterface(adapter, &IID_IDXCoreAdapter, (void **)&dxcore_adapter)))
    {
        if (FAILED(hr = d3d12_get_dxgi_adapter_for_dxcore_adapter(dxcore_adapter, &dxgi_adapter)))
        {
            WARN("Failed to create DXGI adapter for DXCore adapter, hr %#lx.\n", hr);
            goto done;
        }
        IDXCoreAdapter_Release(dxcore_adapter);

        adapter = (IUnknown *)dxgi_adapter;
    }

    if (FAILED(hr = IUnknown_QueryInterface(adapter, &IID_IWineDXGIAdapter, (void **)wine_adapter)))
        WARN("Invalid adapter %p, hr %#lx.\n", adapter, hr);

done:
    if (dxgi_adapter)
        IDXGIAdapter_Release(dxgi_adapter);
    if (factory)
        IDXGIFactory4_Release(factory);

    return hr;
}

static BOOL check_vk_instance_extension(VkInstance vk_instance,
        PFN_vkGetInstanceProcAddr pfn_vkGetInstanceProcAddr, const char *name)
{
    PFN_vkEnumerateInstanceExtensionProperties pfn_vkEnumerateInstanceExtensionProperties;
    VkExtensionProperties *properties;
    BOOL ret = FALSE;
    unsigned int i;
    uint32_t count;

    pfn_vkEnumerateInstanceExtensionProperties
            = (void *)pfn_vkGetInstanceProcAddr(vk_instance, "vkEnumerateInstanceExtensionProperties");

    if (pfn_vkEnumerateInstanceExtensionProperties(NULL, &count, NULL) < 0)
        return FALSE;

    if (!(properties = calloc(count, sizeof(*properties))))
        return FALSE;

    if (pfn_vkEnumerateInstanceExtensionProperties(NULL, &count, properties) >= 0)
    {
        for (i = 0; i < count; ++i)
        {
            if (!strcmp(properties[i].extensionName, name))
            {
                ret = TRUE;
                break;
            }
        }
    }

    free(properties);
    return ret;
}

static VkPhysicalDevice d3d12_get_vk_physical_device(struct vkd3d_instance *instance,
        PFN_vkGetInstanceProcAddr pfn_vkGetInstanceProcAddr, const struct wine_dxgi_adapter_info *adapter_info)
{
    PFN_vkGetPhysicalDeviceProperties2 pfn_vkGetPhysicalDeviceProperties2 = NULL;
    PFN_vkGetPhysicalDeviceProperties pfn_vkGetPhysicalDeviceProperties;
    PFN_vkEnumeratePhysicalDevices pfn_vkEnumeratePhysicalDevices;
    VkPhysicalDevice vk_physical_device = VK_NULL_HANDLE;
    VkPhysicalDeviceIDProperties id_properties;
    VkPhysicalDeviceProperties2 properties2;
    VkPhysicalDeviceProperties properties;
    VkPhysicalDevice *vk_physical_devices;
    VkInstance vk_instance;
    unsigned int i;
    uint32_t count;
    VkResult vr;

    vk_instance = p_vkd3d_instance_get_vk_instance(instance);

    pfn_vkEnumeratePhysicalDevices = (void *)pfn_vkGetInstanceProcAddr(vk_instance, "vkEnumeratePhysicalDevices");

    pfn_vkGetPhysicalDeviceProperties = (void *)pfn_vkGetInstanceProcAddr(vk_instance, "vkGetPhysicalDeviceProperties");
    if (check_vk_instance_extension(vk_instance, pfn_vkGetInstanceProcAddr, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME))
        pfn_vkGetPhysicalDeviceProperties2 = (void *)pfn_vkGetInstanceProcAddr(vk_instance, "vkGetPhysicalDeviceProperties2KHR");

    if ((vr = pfn_vkEnumeratePhysicalDevices(vk_instance, &count, NULL)) < 0)
    {
        WARN("Failed to get device count, vr %d.\n", vr);
        return VK_NULL_HANDLE;
    }
    if (!count)
    {
        WARN("No physical device available.\n");
        return VK_NULL_HANDLE;
    }

    if (!(vk_physical_devices = calloc(count, sizeof(*vk_physical_devices))))
        return VK_NULL_HANDLE;

    if ((vr = pfn_vkEnumeratePhysicalDevices(vk_instance, &count, vk_physical_devices)) < 0)
        goto done;

    if (!IsEqualGUID(&adapter_info->driver_uuid, &GUID_NULL) && pfn_vkGetPhysicalDeviceProperties2
            && check_vk_instance_extension(vk_instance, pfn_vkGetInstanceProcAddr,
                    VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME))
    {
        TRACE("Matching adapters by UUIDs.\n");

        for (i = 0; i < count; ++i)
        {
            memset(&id_properties, 0, sizeof(id_properties));
            id_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;

            properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            properties2.pNext = &id_properties;

            pfn_vkGetPhysicalDeviceProperties2(vk_physical_devices[i], &properties2);

            if (!memcmp(id_properties.driverUUID, &adapter_info->driver_uuid, VK_UUID_SIZE)
                    && !memcmp(id_properties.deviceUUID, &adapter_info->device_uuid, VK_UUID_SIZE))
            {
                vk_physical_device = vk_physical_devices[i];
                break;
            }
        }
    }

    if (!vk_physical_device)
    {
        WARN("Matching adapters by PCI IDs.\n");

        for (i = 0; i < count; ++i)
        {
            pfn_vkGetPhysicalDeviceProperties(vk_physical_devices[i], &properties);

            if (properties.vendorID == adapter_info->vendor_id && properties.deviceID == adapter_info->device_id)
            {
                vk_physical_device = vk_physical_devices[i];
                break;
            }
        }
    }

    if (!vk_physical_device)
        FIXME("Could not find Vulkan physical device for DXGI adapter.\n");

done:
    free(vk_physical_devices);
    return vk_physical_device;
}

HRESULT WINAPI D3D12CreateDevice(IUnknown *adapter, D3D_FEATURE_LEVEL minimum_feature_level,
        REFIID iid, void **device)
{
    struct vkd3d_optional_instance_extensions_info optional_extensions_info;
    struct vkd3d_instance_create_info instance_create_info;
    PFN_vkGetInstanceProcAddr pfn_vkGetInstanceProcAddr;
    struct vkd3d_device_create_info device_create_info;
    struct wine_dxgi_adapter_info adapter_info;
    struct vkd3d_instance *instance;
    IWineDXGIAdapter *wine_adapter;
    HRESULT hr;
    HRESULT d12mt_hr;

    static const char * const instance_extensions[] =
    {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
    };
    static const char * const optional_instance_extensions[] =
    {
        VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME,
        VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
    };
    static const char * const device_extensions[] =
    {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
    };
    static const struct vkd3d_application_info application_info =
    {
        .type = VKD3D_STRUCTURE_TYPE_APPLICATION_INFO,
        .api_version = VKD3D_API_VERSION_1_2,
    };

    TRACE("adapter %p, minimum_feature_level %#x, iid %s, device %p.\n",
            adapter, minimum_feature_level, debugstr_guid(iid), device);

#ifndef _WIN64
    ERR_(winediag)("iGameCX: D3D12CreateDevice from a 32-bit program: not supported by this build, returning DXGI_ERROR_UNSUPPORTED.\n");
    if (device) *device = NULL;
    return DXGI_ERROR_UNSUPPORTED;
#endif

    {
        const UINT *sdk = (const UINT *)GetProcAddress(GetModuleHandleW(NULL), "D3D12SDKVersion");
        static LONG logged;

        if (sdk && !InterlockedExchange(&logged, 1))
            ERR_(winediag)("iGameCX: the program ships D3D12 SDK %u; the built-in runtime serves it.\n", *sdk);
    }

    if (igamecx_d12mt_try_create_device(adapter, minimum_feature_level, iid, device, &d12mt_hr))
        return d12mt_hr;

    if (!vkd3d_funcs_ready())
    {
        ERR_(winediag)("vkd3d entry points unavailable (wined3d disabled/missing) — cannot create a D3D12 device.\n");
        return E_FAIL;
    }

    if (!(pfn_vkGetInstanceProcAddr = load_vulkan()))
    {
        ERR_(winediag)("Failed to load Vulkan library.\n");
        return E_FAIL;
    }

    if (FAILED(hr = d3d12_get_adapter(&wine_adapter, adapter)))
        return hr;

    if (FAILED(hr = IWineDXGIAdapter_get_adapter_info(wine_adapter, &adapter_info)))
    {
        WARN("Failed to get adapter info, hr %#lx.\n", hr);
        goto done;
    }

    optional_extensions_info.type = VKD3D_STRUCTURE_TYPE_OPTIONAL_INSTANCE_EXTENSIONS_INFO;
    optional_extensions_info.next = &application_info;
    optional_extensions_info.extensions = optional_instance_extensions;
    optional_extensions_info.extension_count = ARRAY_SIZE(optional_instance_extensions);

    instance_create_info.type = VKD3D_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance_create_info.next = &optional_extensions_info;
    instance_create_info.pfn_signal_event = d3d12_signal_event;
    instance_create_info.pfn_create_thread = NULL;
    instance_create_info.pfn_join_thread = NULL;
    instance_create_info.wchar_size = sizeof(WCHAR);
    instance_create_info.pfn_vkGetInstanceProcAddr = pfn_vkGetInstanceProcAddr;
    instance_create_info.instance_extensions = instance_extensions;
    instance_create_info.instance_extension_count = ARRAY_SIZE(instance_extensions);

    if (FAILED(hr = p_vkd3d_create_instance(&instance_create_info, &instance)))
    {
        WARN("Failed to create vkd3d instance, hr %#lx.\n", hr);
        goto done;
    }

    device_create_info.type = VKD3D_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device_create_info.next = NULL;
    device_create_info.minimum_feature_level = minimum_feature_level;
    device_create_info.instance = instance;
    device_create_info.instance_create_info = NULL;
    device_create_info.vk_physical_device = d3d12_get_vk_physical_device(instance, pfn_vkGetInstanceProcAddr, &adapter_info);
    device_create_info.device_extensions = device_extensions;
    device_create_info.device_extension_count = ARRAY_SIZE(device_extensions);
    device_create_info.parent = (IUnknown *)wine_adapter;
    device_create_info.adapter_luid = adapter_info.luid;

    hr = p_vkd3d_create_device(&device_create_info, iid, device);

    p_vkd3d_instance_decref(instance);

done:
    IWineDXGIAdapter_Release(wine_adapter);
    return hr;
}

HRESULT WINAPI D3D12CreateRootSignatureDeserializer(const void *data, SIZE_T data_size,
        REFIID iid, void **deserializer)
{
    TRACE("data %p, data_size %Iu, iid %s, deserializer %p.\n",
            data, data_size, debugstr_guid(iid), deserializer);

    if (!vkd3d_funcs_ready()) return E_FAIL;
    return p_vkd3d_create_root_signature_deserializer(data, data_size, iid, deserializer);
}

HRESULT WINAPI D3D12CreateVersionedRootSignatureDeserializer(const void *data, SIZE_T data_size,
        REFIID iid, void **deserializer)
{
    TRACE("data %p, data_size %Iu, iid %s, deserializer %p.\n",
            data, data_size, debugstr_guid(iid), deserializer);

    if (!vkd3d_funcs_ready()) return E_FAIL;
    return p_vkd3d_create_versioned_root_signature_deserializer(data, data_size, iid, deserializer);
}

HRESULT WINAPI D3D12SerializeRootSignature(const D3D12_ROOT_SIGNATURE_DESC *root_signature_desc,
        D3D_ROOT_SIGNATURE_VERSION version, ID3DBlob **blob, ID3DBlob **error_blob)
{
    TRACE("root_signature_desc %p, version %#x, blob %p, error_blob %p.\n",
            root_signature_desc, version, blob, error_blob);

    {
        HRESULT d12mt_hr;
        if (igamecx_d12mt_serialize_root_signature(root_signature_desc, version, blob, error_blob, &d12mt_hr))
            return d12mt_hr;
    }
    if (!vkd3d_funcs_ready()) return E_FAIL;
    return p_vkd3d_serialize_root_signature(root_signature_desc, version, blob, error_blob);
}

HRESULT WINAPI D3D12SerializeVersionedRootSignature(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *desc,
        ID3DBlob **blob, ID3DBlob **error_blob)
{
    TRACE("desc %p, blob %p, error_blob %p.\n", desc, blob, error_blob);

    if (!vkd3d_funcs_ready()) return E_FAIL;
    return p_vkd3d_serialize_versioned_root_signature(desc, blob, error_blob);
}
