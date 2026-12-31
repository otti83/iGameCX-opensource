/*
 * Copyright 2020 Nikolay Sivov for CodeWeavers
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
 */
#include <stdarg.h>
#include <stdlib.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "objidl.h"
#include "dxgi1_2.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(dcomp);

static const GUID igx_composition_window =
        {0x9c1d4a52, 0x6f1e, 0x4b6a, {0x9d, 0x0e, 0x1a, 0x5b, 0x2c, 0x7e, 0x4f, 0x10}};
static const GUID iid_unknown =
        {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID iid_swapchain1 =
        {0x790a45f7, 0x0d42, 0x4876, {0x98, 0x3a, 0x0a, 0x55, 0xcf, 0xe6, 0xf4, 0xaa}};
static const GUID iid_device =
        {0xc37ea93a, 0xe7aa, 0x450d, {0xb1, 0x6f, 0x97, 0x46, 0xcb, 0x04, 0x07, 0xf3}};
static const GUID iid_device2 =
        {0x75f6468d, 0x1b8e, 0x447c, {0x9b, 0xc6, 0x75, 0xfe, 0xa8, 0x0b, 0x5b, 0x25}};
static const GUID iid_desktop_device =
        {0x5f4633fe, 0x1e08, 0x4cb8, {0x8c, 0x75, 0xce, 0x24, 0x33, 0x3f, 0x56, 0x02}};
static const GUID iid_target =
        {0xeacdd04c, 0x117e, 0x4e17, {0x88, 0xf4, 0xd1, 0xb1, 0x2b, 0x0e, 0x3d, 0x89}};
static const GUID iid_visual =
        {0x4d93059d, 0x097b, 0x4651, {0x9a, 0x60, 0xf0, 0xf2, 0x51, 0x16, 0xe2, 0xf3}};
static const GUID iid_visual2 =
        {0xe8de1639, 0x4331, 0x4b26, {0xbc, 0x5f, 0x6a, 0x32, 0x1d, 0x34, 0x7a, 0x85}};

typedef HRESULT (WINAPI *method)(void);

struct visual
{
    const method *lpVtbl;
    LONG refcount;
    float x, y, matrix[6];
    IUnknown *content;
    struct visual **children;
    unsigned int count, capacity;
};

struct target
{
    const method *lpVtbl;
    LONG refcount;
    struct device *device;
    struct target *next;
    HWND window;
    struct visual *root;
};

struct device
{
    const method *vtbl_device;
    const method *vtbl_desktop;
    LONG refcount;
    struct target *targets;
    HWND *shown, *now;
    unsigned int shown_count, shown_capacity, now_count, now_capacity;
};

static CRITICAL_SECTION dcomp_cs;
static CRITICAL_SECTION_DEBUG dcomp_cs_debug =
{
    0, 0, &dcomp_cs,
    { &dcomp_cs_debug.ProcessLocksList, &dcomp_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": dcomp_cs") }
};
static CRITICAL_SECTION dcomp_cs = { &dcomp_cs_debug, -1, 0, 0, 0, 0 };

#define DEFINE_STUB(n, ...) \
static HRESULT WINAPI stub##n(__VA_ARGS__) { FIXME("not implemented (%u arguments).\n", n); return E_NOTIMPL; }
DEFINE_STUB(0, void *iface)
DEFINE_STUB(1, void *iface, void *a)
DEFINE_STUB(2, void *iface, void *a, void *b)
DEFINE_STUB(3, void *iface, void *a, void *b, void *c)
DEFINE_STUB(5, void *iface, UINT a, UINT b, UINT c, UINT d, void *e)

static HRESULT WINAPI ignore1(void *iface, void *a) { return S_OK; }

static HRESULT WINAPI visual_QueryInterface(struct visual *visual, REFIID iid, void **out)
{
    if (IsEqualGUID(iid, &iid_unknown) || IsEqualGUID(iid, &iid_visual) || IsEqualGUID(iid, &iid_visual2))
    {
        InterlockedIncrement(&visual->refcount);
        *out = visual;
        return S_OK;
    }
    WARN("%s is not implemented.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI visual_AddRef(struct visual *visual)
{
    return InterlockedIncrement(&visual->refcount);
}

static ULONG WINAPI visual_Release(struct visual *visual)
{
    ULONG refcount = InterlockedDecrement(&visual->refcount);
    unsigned int i;

    if (!refcount)
    {
        for (i = 0; i < visual->count; ++i)
            visual_Release(visual->children[i]);
        if (visual->content)
            IUnknown_Release(visual->content);
        free(visual->children);
        free(visual);
    }
    return refcount;
}

static HRESULT WINAPI visual_SetOffsetX(struct visual *visual, float x)
{
    visual->x = x;
    return S_OK;
}

static HRESULT WINAPI visual_SetOffsetY(struct visual *visual, float y)
{
    visual->y = y;
    return S_OK;
}

static HRESULT WINAPI visual_SetTransform(struct visual *visual, const float *matrix)
{
    if (!matrix)
        return E_INVALIDARG;
    if (matrix[1] || matrix[2])
    {
        FIXME("Rotation and skew are not implemented.\n");
        return E_NOTIMPL;
    }
    memcpy(visual->matrix, matrix, sizeof(visual->matrix));
    return S_OK;
}

static HRESULT WINAPI visual_SetContent(struct visual *visual, IUnknown *content)
{
    EnterCriticalSection(&dcomp_cs);
    if (content)
        IUnknown_AddRef(content);
    if (visual->content)
        IUnknown_Release(visual->content);
    visual->content = content;
    LeaveCriticalSection(&dcomp_cs);
    return S_OK;
}

static HRESULT WINAPI visual_AddVisual(struct visual *visual, struct visual *child, BOOL above,
        struct visual *reference)
{
    unsigned int i, at;
    HRESULT hr = S_OK;

    if (!child)
        return E_INVALIDARG;
    EnterCriticalSection(&dcomp_cs);
    if (visual->count == visual->capacity)
    {
        unsigned int capacity = visual->capacity ? visual->capacity * 2 : 4;
        struct visual **children = realloc(visual->children, capacity * sizeof(*children));

        if (!children)
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        visual->children = children;
        visual->capacity = capacity;
    }
    at = above ? 0 : visual->count;
    if (reference)
    {
        for (i = 0; i < visual->count && visual->children[i] != reference; ++i);
        if (i == visual->count)
        {
            hr = E_INVALIDARG;
            goto done;
        }
        at = above ? i + 1 : i;
    }
    memmove(visual->children + at + 1, visual->children + at, (visual->count - at) * sizeof(*visual->children));
    visual->children[at] = child;
    ++visual->count;
    visual_AddRef(child);
done:
    LeaveCriticalSection(&dcomp_cs);
    return hr;
}

static HRESULT WINAPI visual_RemoveVisual(struct visual *visual, struct visual *child)
{
    unsigned int i;

    EnterCriticalSection(&dcomp_cs);
    for (i = 0; i < visual->count && visual->children[i] != child; ++i);
    if (i == visual->count)
    {
        LeaveCriticalSection(&dcomp_cs);
        return E_INVALIDARG;
    }
    memmove(visual->children + i, visual->children + i + 1, (--visual->count - i) * sizeof(*visual->children));
    visual_Release(child);
    LeaveCriticalSection(&dcomp_cs);
    return S_OK;
}

static HRESULT WINAPI visual_RemoveAllVisuals(struct visual *visual)
{
    EnterCriticalSection(&dcomp_cs);
    while (visual->count)
        visual_Release(visual->children[--visual->count]);
    LeaveCriticalSection(&dcomp_cs);
    return S_OK;
}

#define M(x) ((method)(x))
static const method visual_vtbl[] =
{
    M(visual_QueryInterface), M(visual_AddRef), M(visual_Release),
    M(stub1) , M(visual_SetOffsetX),
    M(stub1), M(visual_SetOffsetY),
    M(stub1) , M(visual_SetTransform),
    M(stub1) , M(stub1) ,
    M(ignore1) , M(ignore1) ,
    M(stub1) , M(stub1) ,
    M(visual_SetContent), M(visual_AddVisual), M(visual_RemoveVisual), M(visual_RemoveAllVisuals),
    M(ignore1) , M(ignore1) , M(ignore1) ,
};

static HRESULT create_visual(void **out)
{
    struct visual *visual;

    if (!out)
        return E_INVALIDARG;
    if (!(*out = visual = calloc(1, sizeof(*visual))))
        return E_OUTOFMEMORY;
    visual->lpVtbl = visual_vtbl;
    visual->refcount = 1;
    visual->matrix[0] = visual->matrix[3] = 1.0f;
    return S_OK;
}

static ULONG WINAPI device_AddRef(struct device *device)
{
    return InterlockedIncrement(&device->refcount);
}

static ULONG WINAPI device_Release(struct device *device)
{
    ULONG refcount = InterlockedDecrement(&device->refcount);

    if (!refcount)
    {
        free(device->shown);
        free(device->now);
        free(device);
    }
    return refcount;
}

static HRESULT WINAPI target_QueryInterface(struct target *target, REFIID iid, void **out)
{
    if (IsEqualGUID(iid, &iid_unknown) || IsEqualGUID(iid, &iid_target))
    {
        InterlockedIncrement(&target->refcount);
        *out = target;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI target_AddRef(struct target *target)
{
    return InterlockedIncrement(&target->refcount);
}

static ULONG WINAPI target_Release(struct target *target)
{
    ULONG refcount = InterlockedDecrement(&target->refcount);
    struct target **p;

    if (!refcount)
    {
        EnterCriticalSection(&dcomp_cs);
        for (p = &target->device->targets; *p && *p != target; p = &(*p)->next);
        if (*p)
            *p = target->next;
        LeaveCriticalSection(&dcomp_cs);
        if (target->root)
            visual_Release(target->root);
        device_Release(target->device);
        free(target);
    }
    return refcount;
}

static HRESULT WINAPI target_SetRoot(struct target *target, struct visual *visual)
{
    EnterCriticalSection(&dcomp_cs);
    if (visual)
        visual_AddRef(visual);
    if (target->root)
        visual_Release(target->root);
    target->root = visual;
    LeaveCriticalSection(&dcomp_cs);
    return S_OK;
}

static const method target_vtbl[] =
{
    M(target_QueryInterface), M(target_AddRef), M(target_Release), M(target_SetRoot),
};

static HRESULT create_target(struct device *device, HWND window, void **out)
{
    struct target *target;

    if (!out)
        return E_INVALIDARG;
    *out = NULL;
    if (!IsWindow(window))
        return E_INVALIDARG;
    if (!(target = calloc(1, sizeof(*target))))
        return E_OUTOFMEMORY;
    target->lpVtbl = target_vtbl;
    target->refcount = 1;
    target->device = device;
    target->window = window;
    device_AddRef(device);
    EnterCriticalSection(&dcomp_cs);
    target->next = device->targets;
    device->targets = target;
    LeaveCriticalSection(&dcomp_cs);
    *out = target;
    return S_OK;
}

static void show_visual(struct device *device, HWND parent, const struct visual *visual, float x, float y,
        float sx, float sy, unsigned int depth)
{
    IDXGISwapChain1 *swapchain;
    DXGI_SWAP_CHAIN_DESC1 desc;
    HWND window;
    unsigned int i;
    UINT size;

    if (depth > 32)
        return;
    x += (visual->x + visual->matrix[4]) * sx;
    y += (visual->y + visual->matrix[5]) * sy;
    sx *= visual->matrix[0];
    sy *= visual->matrix[3];

    if (visual->content && SUCCEEDED(IUnknown_QueryInterface(visual->content, &iid_swapchain1,
            (void **)&swapchain)))
    {
        size = sizeof(window);
        if (SUCCEEDED(IDXGISwapChain1_GetPrivateData(swapchain, &igx_composition_window, &size, &window))
                && SUCCEEDED(IDXGISwapChain1_GetDesc1(swapchain, &desc))
                && device->now_count < device->now_capacity)
        {
            if (GetAncestor(window, GA_PARENT) != parent)
            {
                SetWindowLongW(window, GWL_STYLE, (GetWindowLongW(window, GWL_STYLE) & ~WS_POPUP) | WS_CHILD);
                SetParent(window, parent);
            }
            SetWindowPos(window, HWND_TOP, x, y, desc.Width * sx, desc.Height * sy,
                    SWP_NOACTIVATE | SWP_SHOWWINDOW);
            device->now[device->now_count++] = window;
        }
        IDXGISwapChain1_Release(swapchain);
    }
    else if (visual->content)
    {
        FIXME("Content %p is not a composition swap chain.\n", visual->content);
    }

    for (i = 0; i < visual->count; ++i)
        show_visual(device, parent, visual->children[i], x, y, sx, sy, depth + 1);
}

static HRESULT WINAPI device_Commit(struct device *device)
{
    struct target *target;
    unsigned int i, j, count;
    HWND *swap;

    TRACE("device %p.\n", device);

    EnterCriticalSection(&dcomp_cs);
    if (!device->now)
    {
        device->now = malloc(64 * sizeof(*device->now));
        device->shown = malloc(64 * sizeof(*device->shown));
        device->now_capacity = device->shown_capacity = device->now && device->shown ? 64 : 0;
    }
    device->now_count = 0;
    for (target = device->targets; target; target = target->next)
    {
        if (target->root)
            show_visual(device, target->window, target->root, 0.0f, 0.0f, 1.0f, 1.0f, 0);
    }
    for (i = 0; i < device->shown_count; ++i)
    {
        for (j = 0; j < device->now_count && device->now[j] != device->shown[i]; ++j);
        if (j == device->now_count && IsWindow(device->shown[i]))
            ShowWindow(device->shown[i], SW_HIDE);
    }
    swap = device->shown;
    device->shown = device->now;
    device->now = swap;
    count = device->now_count;
    device->shown_count = count;
    LeaveCriticalSection(&dcomp_cs);
    return S_OK;
}

static HRESULT query_device(struct device *device, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, &iid_unknown) || IsEqualGUID(iid, &iid_device))
        *out = &device->vtbl_device;
    else if (IsEqualGUID(iid, &iid_device2) || IsEqualGUID(iid, &iid_desktop_device))
        *out = &device->vtbl_desktop;
    else
    {
        WARN("%s is not implemented.\n", debugstr_guid(iid));
        *out = NULL;
        return E_NOINTERFACE;
    }
    device_AddRef(device);
    return S_OK;
}

static HRESULT WINAPI device_wait(void *iface)
{
    return S_OK;
}

static HRESULT WINAPI device_CheckDeviceState(void *iface, BOOL *valid)
{
    if (!valid)
        return E_INVALIDARG;
    *valid = TRUE;
    return S_OK;
}

#define FROM_DEVICE(iface) CONTAINING_RECORD(iface, struct device, vtbl_device)
#define FROM_DESKTOP(iface) CONTAINING_RECORD(iface, struct device, vtbl_desktop)

static HRESULT WINAPI v1_QueryInterface(const method **iface, REFIID iid, void **out)
{
    return query_device(FROM_DEVICE(iface), iid, out);
}

static ULONG WINAPI v1_AddRef(const method **iface)
{
    return device_AddRef(FROM_DEVICE(iface));
}

static ULONG WINAPI v1_Release(const method **iface)
{
    return device_Release(FROM_DEVICE(iface));
}

static HRESULT WINAPI v1_Commit(const method **iface)
{
    return device_Commit(FROM_DEVICE(iface));
}

static HRESULT WINAPI v1_CreateTargetForHwnd(const method **iface, HWND window, BOOL topmost, void **out)
{
    return create_target(FROM_DEVICE(iface), window, out);
}

static HRESULT WINAPI v1_CreateVisual(const method **iface, void **out)
{
    return create_visual(out);
}

static HRESULT WINAPI v2_QueryInterface(const method **iface, REFIID iid, void **out)
{
    return query_device(FROM_DESKTOP(iface), iid, out);
}

static ULONG WINAPI v2_AddRef(const method **iface)
{
    return device_AddRef(FROM_DESKTOP(iface));
}

static ULONG WINAPI v2_Release(const method **iface)
{
    return device_Release(FROM_DESKTOP(iface));
}

static HRESULT WINAPI v2_Commit(const method **iface)
{
    return device_Commit(FROM_DESKTOP(iface));
}

static HRESULT WINAPI v2_CreateVisual(const method **iface, void **out)
{
    return create_visual(out);
}

static HRESULT WINAPI v2_CreateTargetForHwnd(const method **iface, HWND window, BOOL topmost, void **out)
{
    return create_target(FROM_DESKTOP(iface), window, out);
}

static const method device_vtbl[] =
{
    M(v1_QueryInterface), M(v1_AddRef), M(v1_Release), M(v1_Commit), M(device_wait),
    M(stub1) , M(v1_CreateTargetForHwnd), M(v1_CreateVisual),
    M(stub5) , M(stub5) ,
    M(stub2) , M(stub2) ,
    M(stub1), M(stub1), M(stub1), M(stub1), M(stub1), M(stub3),
    M(stub1), M(stub1), M(stub1), M(stub1), M(stub3),
    M(stub1) , M(stub1) , M(stub1) , M(device_CheckDeviceState),
};

static const method desktop_vtbl[] =
{
    M(v2_QueryInterface), M(v2_AddRef), M(v2_Release), M(v2_Commit), M(device_wait),
    M(stub1) , M(v2_CreateVisual), M(stub2) ,
    M(stub5), M(stub5),
    M(stub1), M(stub1), M(stub1), M(stub1), M(stub1), M(stub3),
    M(stub1), M(stub1), M(stub1), M(stub1), M(stub3),
    M(stub1), M(stub1), M(stub1),
    M(v2_CreateTargetForHwnd), M(stub2), M(stub2),
};

static HRESULT create_device(REFIID iid, void **out)
{
    struct device *device;
    HRESULT hr;

    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!(device = calloc(1, sizeof(*device))))
        return E_OUTOFMEMORY;
    device->vtbl_device = device_vtbl;
    device->vtbl_desktop = desktop_vtbl;
    device->refcount = 1;
    hr = query_device(device, iid, out);
    device_Release(device);
    return hr;
}

HRESULT WINAPI DCompositionCreateDevice(IDXGIDevice *dxgi_device, REFIID iid, void **device)
{
    TRACE("%p, %s, %p.\n", dxgi_device, debugstr_guid(iid), device);

    return create_device(iid, device);
}

HRESULT WINAPI DCompositionCreateDevice2(IUnknown *rendering_device, REFIID iid, void **device)
{
    TRACE("%p, %s, %p.\n", rendering_device, debugstr_guid(iid), device);

    return create_device(iid, device);
}

HRESULT WINAPI DCompositionCreateDevice3(IUnknown *rendering_device, REFIID iid, void **device)
{
    TRACE("%p, %s, %p.\n", rendering_device, debugstr_guid(iid), device);

    return create_device(iid, device);
}
