/*
 * Implementation of IDirect3DRMViewport Interface
 *
 * Copyright 2012 André Hentschel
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

#include "d3drm_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3drm);

static inline struct d3drm_viewport *impl_from_IDirect3DRMViewport(IDirect3DRMViewport *iface)
{
    return CONTAINING_RECORD(iface, struct d3drm_viewport, IDirect3DRMViewport_iface);
}

static inline struct d3drm_viewport *impl_from_IDirect3DRMViewport2(IDirect3DRMViewport2 *iface)
{
    return CONTAINING_RECORD(iface, struct d3drm_viewport, IDirect3DRMViewport2_iface);
}

static inline void d3drm_normalize_d3d_color(D3DCOLORVALUE *color_value, D3DCOLOR color)
{
    color_value->r = RGBA_GETRED(color) / 255.0f;
    color_value->g = RGBA_GETGREEN(color) / 255.0f;
    color_value->b = RGBA_GETBLUE(color) / 255.0f;
    color_value->a = RGBA_GETALPHA(color) / 255.0f;
}

static HRESULT d3drm_update_background_material(struct d3drm_viewport *viewport)
{
    IDirect3DRMFrame *root_frame;
    D3DCOLOR color;
    D3DMATERIAL mat;
    HRESULT hr;

    if (FAILED(hr = IDirect3DRMFrame_GetScene(viewport->camera, &root_frame)))
        return hr;
    color = IDirect3DRMFrame_GetSceneBackground(root_frame);
    IDirect3DRMFrame_Release(root_frame);

    memset(&mat, 0, sizeof(mat));
    mat.dwSize = sizeof(mat);
    d3drm_normalize_d3d_color(&mat.diffuse, color);

    return IDirect3DMaterial_SetMaterial(viewport->material, &mat);
}

static void d3drm_viewport_destroy(struct d3drm_viewport *viewport)
{
    TRACE("viewport %p releasing attached interfaces.\n", viewport);

    d3drm_object_cleanup((IDirect3DRMObject *)&viewport->IDirect3DRMViewport_iface, &viewport->obj);

    if (viewport->d3d_viewport)
    {
        IDirect3DViewport_Release(viewport->d3d_viewport);
        IDirect3DMaterial_Release(viewport->material);
        IDirect3DRMFrame_Release(viewport->camera);
        IDirect3DRM_Release(viewport->d3drm);
    }

    free(viewport);
}

static HRESULT WINAPI d3drm_viewport2_QueryInterface(IDirect3DRMViewport2 *iface, REFIID riid, void **out)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, riid %s, out %p.\n", iface, debugstr_guid(riid), out);

    if (IsEqualGUID(riid, &IID_IDirect3DRMViewport)
            || IsEqualGUID(riid, &IID_IDirect3DRMObject)
            || IsEqualGUID(riid, &IID_IUnknown))
    {
        *out = &viewport->IDirect3DRMViewport_iface;
    }
    else if (IsEqualGUID(riid, &IID_IDirect3DRMViewport2))
    {
        *out = &viewport->IDirect3DRMViewport2_iface;
    }
    else
    {
        *out = NULL;
        WARN("%s not implemented, returning CLASS_E_CLASSNOTAVAILABLE.\n", debugstr_guid(riid));
        return CLASS_E_CLASSNOTAVAILABLE;
    }

    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static HRESULT WINAPI d3drm_viewport1_QueryInterface(IDirect3DRMViewport *iface, REFIID riid, void **out)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, riid %s, out %p.\n", iface, debugstr_guid(riid), out);

    return d3drm_viewport2_QueryInterface(&viewport->IDirect3DRMViewport2_iface, riid, out);
}

static ULONG WINAPI d3drm_viewport2_AddRef(IDirect3DRMViewport2 *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);
    ULONG refcount = InterlockedIncrement(&viewport->obj.ref);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG WINAPI d3drm_viewport1_AddRef(IDirect3DRMViewport *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p.\n", iface);

    return d3drm_viewport2_AddRef(&viewport->IDirect3DRMViewport2_iface);
}

static ULONG WINAPI d3drm_viewport2_Release(IDirect3DRMViewport2 *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);
    ULONG refcount = InterlockedDecrement(&viewport->obj.ref);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
        d3drm_viewport_destroy(viewport);

    return refcount;
}

static ULONG WINAPI d3drm_viewport1_Release(IDirect3DRMViewport *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p.\n", iface);

    return d3drm_viewport2_Release(&viewport->IDirect3DRMViewport2_iface);
}

static HRESULT WINAPI d3drm_viewport2_Clone(IDirect3DRMViewport2 *iface,
        IUnknown *outer, REFIID iid, void **out)
{
    FIXME("iface %p, outer %p, iid %s, out %p stub!\n", iface, outer, debugstr_guid(iid), out);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport1_Clone(IDirect3DRMViewport *iface,
        IUnknown *outer, REFIID iid, void **out)
{
    FIXME("iface %p, outer %p, iid %s, out %p stub!\n", iface, outer, debugstr_guid(iid), out);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport2_AddDestroyCallback(IDirect3DRMViewport2 *iface,
        D3DRMOBJECTCALLBACK cb, void *ctx)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, cb %p, ctx %p\n", iface, cb, ctx);

    return d3drm_object_add_destroy_callback(&viewport->obj, cb, ctx);
}

static HRESULT WINAPI d3drm_viewport1_AddDestroyCallback(IDirect3DRMViewport *iface,
        D3DRMOBJECTCALLBACK cb, void *ctx)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, cb %p, ctx %p\n", iface, cb, ctx);

    return d3drm_viewport2_AddDestroyCallback(&viewport->IDirect3DRMViewport2_iface, cb, ctx);
}

static HRESULT WINAPI d3drm_viewport2_DeleteDestroyCallback(IDirect3DRMViewport2 *iface,
        D3DRMOBJECTCALLBACK cb, void *ctx)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, cb %p, ctx %p\n", iface, cb, ctx);

    return d3drm_object_delete_destroy_callback(&viewport->obj, cb, ctx);
}

static HRESULT WINAPI d3drm_viewport1_DeleteDestroyCallback(IDirect3DRMViewport *iface,
        D3DRMOBJECTCALLBACK cb, void *ctx)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, cb %p, ctx %p\n", iface, cb, ctx);

    return d3drm_viewport2_DeleteDestroyCallback(&viewport->IDirect3DRMViewport2_iface, cb, ctx);
}

static HRESULT WINAPI d3drm_viewport2_SetAppData(IDirect3DRMViewport2 *iface, DWORD data)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, data %#lx\n", iface, data);

    viewport->obj.appdata = data;
    return S_OK;
}

static HRESULT WINAPI d3drm_viewport1_SetAppData(IDirect3DRMViewport *iface, DWORD data)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, data %#lx\n", iface, data);

    return d3drm_viewport2_SetAppData(&viewport->IDirect3DRMViewport2_iface, data);
}

static DWORD WINAPI d3drm_viewport2_GetAppData(IDirect3DRMViewport2 *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p\n", iface);

    return viewport->obj.appdata;
}

static DWORD WINAPI d3drm_viewport1_GetAppData(IDirect3DRMViewport *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p.\n", iface);

    return d3drm_viewport2_GetAppData(&viewport->IDirect3DRMViewport2_iface);
}

static HRESULT WINAPI d3drm_viewport2_SetName(IDirect3DRMViewport2 *iface, const char *name)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, name %s.\n", iface, debugstr_a(name));

    return d3drm_object_set_name(&viewport->obj, name);
}

static HRESULT WINAPI d3drm_viewport1_SetName(IDirect3DRMViewport *iface, const char *name)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, name %s.\n", iface, debugstr_a(name));

    return d3drm_viewport2_SetName(&viewport->IDirect3DRMViewport2_iface, name);
}

static HRESULT WINAPI d3drm_viewport2_GetName(IDirect3DRMViewport2 *iface, DWORD *size, char *name)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, size %p, name %p.\n", iface, size, name);

    return d3drm_object_get_name(&viewport->obj, size, name);
}

static HRESULT WINAPI d3drm_viewport1_GetName(IDirect3DRMViewport *iface, DWORD *size, char *name)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, size %p, name %p.\n", iface, size, name);

    return d3drm_viewport2_GetName(&viewport->IDirect3DRMViewport2_iface, size, name);
}

static HRESULT WINAPI d3drm_viewport2_GetClassName(IDirect3DRMViewport2 *iface, DWORD *size, char *name)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, size %p, name %p.\n", iface, size, name);

    return d3drm_object_get_class_name(&viewport->obj, size, name);
}

static HRESULT WINAPI d3drm_viewport1_GetClassName(IDirect3DRMViewport *iface, DWORD *size, char *name)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, size %p, name %p.\n", iface, size, name);

    return d3drm_viewport2_GetClassName(&viewport->IDirect3DRMViewport2_iface, size, name);
}

static HRESULT WINAPI d3drm_viewport2_Init(IDirect3DRMViewport2 *iface, IDirect3DRMDevice3 *device,
        IDirect3DRMFrame3 *camera, DWORD x, DWORD y, DWORD width, DWORD height)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);
    struct d3drm_device *device_obj = unsafe_impl_from_IDirect3DRMDevice3(device);
    D3DVIEWPORT vp;
    D3DVALUE scale;
    IDirect3D *d3d1 = NULL;
    IDirect3DDevice *d3d_device = NULL;
    IDirect3DMaterial *material = NULL;
    D3DMATERIALHANDLE hmat;
    HRESULT hr = D3DRM_OK;

    TRACE("iface %p, device %p, camera %p, x %lu, y %lu, width %lu, height %lu.\n",
            iface, device, camera, x, y, width, height);

    if (!device_obj || !camera
            || width > device_obj->width
            || height > device_obj->height)
    {
        return D3DRMERR_BADOBJECT;
    }

    if (viewport->d3d_viewport)
        return D3DRMERR_BADOBJECT;

    IDirect3DRM_AddRef(viewport->d3drm);

    if (FAILED(hr = IDirect3DRMDevice3_GetDirect3DDevice(device, &d3d_device)))
        goto cleanup;

    if (FAILED(hr = IDirect3DDevice_GetDirect3D(d3d_device, &d3d1)))
        goto cleanup;

    if (FAILED(hr = IDirect3D_CreateViewport(d3d1, &viewport->d3d_viewport, NULL)))
        goto cleanup;

    if (FAILED(hr = IDirect3DDevice_AddViewport(d3d_device, viewport->d3d_viewport)))
        goto cleanup;

    vp.dwSize = sizeof(vp);
    vp.dwWidth = width;
    vp.dwHeight = height;
    vp.dwX = x;
    vp.dwY = y;
    scale = width > height ? (float)width / 2.0f : (float)height / 2.0f;
    vp.dvScaleX = scale;
    vp.dvScaleY = scale;
    vp.dvMaxX = vp.dwWidth / (2.0f * vp.dvScaleX);
    vp.dvMaxY = vp.dwHeight / (2.0f * vp.dvScaleY);
    vp.dvMinZ = 0.0f;
    vp.dvMaxZ = 1.0f;

    if (FAILED(hr = IDirect3DViewport_SetViewport(viewport->d3d_viewport, &vp)))
        goto cleanup;

    if (FAILED(hr = IDirect3DRMFrame3_QueryInterface(camera, &IID_IDirect3DRMFrame, (void **)&viewport->camera)))
        goto cleanup;

    if (FAILED(hr = IDirect3D_CreateMaterial(d3d1, &material, NULL)))
        goto cleanup;

    if (FAILED(hr = IDirect3DMaterial_GetHandle(material, d3d_device, &hmat)))
        goto cleanup;

    hr = IDirect3DViewport_SetBackground(viewport->d3d_viewport, hmat);
    viewport->material = material;
    viewport->device = device_obj;

    viewport->clip.left = -0.5f;
    viewport->clip.top = 0.5f;
    viewport->clip.right = 0.5f;
    viewport->clip.bottom = -0.5f;
    viewport->clip.front = 1.0f;
    viewport->clip.back = 100.0f;

cleanup:

    if (FAILED(hr))
    {
        if (viewport->d3d_viewport)
        {
            IDirect3DViewport_Release(viewport->d3d_viewport);
            viewport->d3d_viewport = NULL;
        }
        if (viewport->camera)
            IDirect3DRMFrame_Release(viewport->camera);
        if (material)
            IDirect3DMaterial_Release(material);
        IDirect3DRM_Release(viewport->d3drm);
    }
    if (d3d_device)
        IDirect3DDevice_Release(d3d_device);
    if (d3d1)
        IDirect3D_Release(d3d1);

    return hr;
}

static HRESULT WINAPI d3drm_viewport1_Init(IDirect3DRMViewport *iface, IDirect3DRMDevice *device,
        IDirect3DRMFrame *camera, DWORD x, DWORD y, DWORD width, DWORD height)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);
    struct d3drm_frame *frame = unsafe_impl_from_IDirect3DRMFrame(camera);
    IDirect3DRMDevice3 *device3;
    HRESULT hr;

    TRACE("iface %p, device %p, camera %p, x %lu, y %lu, width %lu, height %lu.\n",
          iface, device, camera, x, y, width, height);

    if (!device || !frame)
        return D3DRMERR_BADOBJECT;

    if (FAILED(hr = IDirect3DRMDevice_QueryInterface(device, &IID_IDirect3DRMDevice3, (void **)&device3)))
        return hr;

    hr = d3drm_viewport2_Init(&viewport->IDirect3DRMViewport2_iface, device3, &frame->IDirect3DRMFrame3_iface,
            x, y, width, height);
    IDirect3DRMDevice3_Release(device3);

    return hr;
}

static HRESULT WINAPI d3drm_viewport2_Clear(IDirect3DRMViewport2 *iface, DWORD flags)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);
    DDSCAPS caps = { DDSCAPS_ZBUFFER };
    HRESULT hr;
    D3DRECT clear_rect;
    IDirectDrawSurface *ds;
    DWORD clear_flags = 0;

    TRACE("iface %p, flags %#lx.\n", iface, flags);

    clear_rect.x1 = clear_rect.y1 = 0;
    clear_rect.x2 = viewport->device->width;
    clear_rect.y2 = viewport->device->height;

    if (flags & D3DRMCLEAR_TARGET)
    {
        clear_flags |= D3DCLEAR_TARGET;
        d3drm_update_background_material(viewport);
    }
    if (flags & D3DRMCLEAR_ZBUFFER)
    {
        hr = IDirectDrawSurface_GetAttachedSurface(viewport->device->render_target, &caps, &ds);
        if (SUCCEEDED(hr))
        {
            clear_flags |= D3DCLEAR_ZBUFFER;
            IDirectDrawSurface_Release(ds);
        }
    }
    if (flags & D3DRMCLEAR_DIRTYRECTS)
        FIXME("Flag D3DRMCLEAR_DIRTYRECT not implemented yet.\n");

    if (FAILED(hr = IDirect3DViewport_Clear(viewport->d3d_viewport, 1, &clear_rect, clear_flags)))
        return hr;

    return D3DRM_OK;
}

static HRESULT WINAPI d3drm_viewport1_Clear(IDirect3DRMViewport *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p.\n", iface);

    return d3drm_viewport2_Clear(&viewport->IDirect3DRMViewport2_iface, D3DRMCLEAR_ALL);
}

struct rm_light
{
    D3DRMLIGHTTYPE type;
    float r, g, b, range, c, l, q, umbra, penumbra;
    D3DVECTOR position, direction;
};

struct rm_render
{
    struct d3drm_viewport *viewport;
    IDirect3DDevice *device;
    IDirect3DExecuteBuffer *buffer;
    D3DMATRIXHANDLE matrices[3];
    struct rm_light lights[32];
    unsigned int light_count;
    float ambient[3];
    D3DVECTOR eye;
    D3DLVERTEX vertices[999];
    unsigned int count;
    D3DTEXTUREHANDLE texture;
    D3DRMRENDERQUALITY quality;
    D3DMATRIX world;
};

#define RM_BUFFER_SIZE (999 * sizeof(D3DLVERTEX) + 333 * sizeof(D3DTRIANGLE) + 512)

static BYTE *rm_instruction(BYTE *p, BYTE op, BYTE size, WORD count)
{
    D3DINSTRUCTION *i = (D3DINSTRUCTION *)p;

    i->bOpcode = op;
    i->bSize = size;
    i->wCount = count;
    return p + sizeof(*i);
}

static BYTE *rm_state(BYTE *p, DWORD type, DWORD value)
{
    D3DSTATE *s = (D3DSTATE *)p;

    s->drstRenderStateType = type;
    s->dwArg[0] = value;
    return p + sizeof(*s);
}

static void rm_flush(struct rm_render *r)
{
    D3DEXECUTEBUFFERDESC desc = {sizeof(desc)};
    D3DEXECUTEDATA data = {sizeof(data)};
    D3DPROCESSVERTICES *pv;
    D3DTRIANGLE *triangle;
    BYTE *base, *p;
    unsigned int i;

    if (!r->count || FAILED(IDirect3DExecuteBuffer_Lock(r->buffer, &desc)))
    {
        r->count = 0;
        return;
    }
    base = desc.lpData;
    memcpy(base, r->vertices, r->count * sizeof(*r->vertices));
    p = base + r->count * sizeof(*r->vertices);
    data.dwInstructionOffset = p - base;
    p = rm_instruction(p, D3DOP_STATERENDER, sizeof(D3DSTATE), 9);
    p = rm_state(p, D3DRENDERSTATE_ZENABLE, TRUE);
    p = rm_state(p, D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    p = rm_state(p, D3DRENDERSTATE_CULLMODE, D3DCULL_CCW);
    p = rm_state(p, D3DRENDERSTATE_TEXTUREHANDLE, r->texture);
    p = rm_state(p, D3DRENDERSTATE_TEXTUREPERSPECTIVE, TRUE);
    p = rm_state(p, D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATE);
    p = rm_state(p, D3DRENDERSTATE_SPECULARENABLE, TRUE);
    p = rm_state(p, D3DRENDERSTATE_SHADEMODE,
            (r->quality & D3DRMSHADE_MASK) == D3DRMSHADE_FLAT ? D3DSHADE_FLAT : D3DSHADE_GOURAUD);
    p = rm_state(p, D3DRENDERSTATE_FILLMODE, (r->quality & D3DRMFILL_MASK) == D3DRMFILL_POINTS ? D3DFILL_POINT
            : (r->quality & D3DRMFILL_MASK) == D3DRMFILL_WIREFRAME ? D3DFILL_WIREFRAME : D3DFILL_SOLID);
    p = rm_instruction(p, D3DOP_STATETRANSFORM, sizeof(D3DSTATE), 3);
    p = rm_state(p, D3DTRANSFORMSTATE_WORLD, r->matrices[0]);
    p = rm_state(p, D3DTRANSFORMSTATE_VIEW, r->matrices[1]);
    p = rm_state(p, D3DTRANSFORMSTATE_PROJECTION, r->matrices[2]);
    p = rm_instruction(p, D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), 1);
    pv = (D3DPROCESSVERTICES *)p;
    memset(pv, 0, sizeof(*pv));
    pv->dwFlags = D3DPROCESSVERTICES_TRANSFORM;
    pv->dwCount = r->count;
    p += sizeof(*pv);
    p = rm_instruction(p, D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), r->count / 3);
    for (i = 0; i < r->count / 3; ++i, p += sizeof(*triangle))
    {
        triangle = (D3DTRIANGLE *)p;
        triangle->v1 = i * 3;
        triangle->v2 = i * 3 + 1;
        triangle->v3 = i * 3 + 2;
        triangle->wFlags = D3DTRIFLAG_EDGEENABLETRIANGLE;
    }
    p = rm_instruction(p, D3DOP_EXIT, 0, 0);
    IDirect3DExecuteBuffer_Unlock(r->buffer);

    data.dwVertexCount = r->count;
    data.dwInstructionLength = p - base - data.dwInstructionOffset;
    IDirect3DExecuteBuffer_SetExecuteData(r->buffer, &data);
    if (FAILED(IDirect3DDevice_Execute(r->device, r->buffer, r->viewport->d3d_viewport, D3DEXECUTE_CLIPPED)))
        ERR("Failed to draw %u vertices.\n", r->count);
    r->count = 0;
}

static float rm_dot(const D3DVECTOR *a, const D3DVECTOR *b)
{
    return a->x * b->x + a->y * b->y + a->z * b->z;
}

static D3DVECTOR rm_transform(const D3DVECTOR *v, const D3DMATRIX *m, float w)
{
    D3DVECTOR r;

    r.x = v->x * m->_11 + v->y * m->_21 + v->z * m->_31 + w * m->_41;
    r.y = v->x * m->_12 + v->y * m->_22 + v->z * m->_32 + w * m->_42;
    r.z = v->x * m->_13 + v->y * m->_23 + v->z * m->_33 + w * m->_43;
    return r;
}

static DWORD rm_colour(float a, float r, float g, float b)
{
    DWORD ia = min(max(a, 0.0f), 1.0f) * 255.0f + 0.5f, ir = min(max(r, 0.0f), 1.0f) * 255.0f + 0.5f;
    DWORD ig = min(max(g, 0.0f), 1.0f) * 255.0f + 0.5f, ib = min(max(b, 0.0f), 1.0f) * 255.0f + 0.5f;

    return ia << 24 | ir << 16 | ig << 8 | ib;
}

static void rm_shade(struct rm_render *r, const D3DVECTOR *position, const D3DVECTOR *normal, D3DCOLOR base,
        const struct d3drm_material *material, D3DCOLOR *colour, D3DCOLOR *specular)
{
    D3DVECTOR p = rm_transform(position, &r->world, 1.0f), n = rm_transform(normal, &r->world, 0.0f), view, l, half;
    float diffuse[3] = {r->ambient[0], r->ambient[1], r->ambient[2]}, shine[3] = {0.0f}, d, a, spot;
    const struct rm_light *light;
    unsigned int i;
    float cr = ((base >> 16) & 0xff) / 255.0f, cg = ((base >> 8) & 0xff) / 255.0f, cb = (base & 0xff) / 255.0f;
    float ca = (base >> 24) / 255.0f;

    if ((r->quality & D3DRMLIGHT_MASK) == D3DRMLIGHT_OFF)
    {
        *colour = rm_colour(ca, cr, cg, cb);
        *specular = 0;
        return;
    }

    D3DRMVectorNormalize(&n);
    view.x = r->eye.x - p.x;
    view.y = r->eye.y - p.y;
    view.z = r->eye.z - p.z;
    D3DRMVectorNormalize(&view);
    for (i = 0; i < r->light_count; ++i)
    {
        light = &r->lights[i];
        a = 1.0f;
        if (light->type == D3DRMLIGHT_DIRECTIONAL)
        {
            l.x = -light->direction.x;
            l.y = -light->direction.y;
            l.z = -light->direction.z;
        }
        else
        {
            l.x = light->position.x - p.x;
            l.y = light->position.y - p.y;
            l.z = light->position.z - p.z;
            d = D3DRMVectorModulus(&l);
            if (light->range > 0.0f && d > light->range && light->type != D3DRMLIGHT_PARALLELPOINT)
                continue;
            if (light->type != D3DRMLIGHT_PARALLELPOINT)
            {
                float fade = light->c + light->l * d + light->q * d * d;
                if (fade > 0.0f)
                    a = 1.0f / fade;
            }
        }
        D3DRMVectorNormalize(&l);
        if (light->type == D3DRMLIGHT_SPOT)
        {
            spot = -rm_dot(&l, &light->direction);
            if (spot <= cosf(light->penumbra / 2.0f))
                continue;
            if (spot < cosf(light->umbra / 2.0f))
                a *= (spot - cosf(light->penumbra / 2.0f)) / (cosf(light->umbra / 2.0f) - cosf(light->penumbra / 2.0f));
        }
        if ((d = rm_dot(&n, &l)) <= 0.0f)
            continue;
        diffuse[0] += light->r * d * a;
        diffuse[1] += light->g * d * a;
        diffuse[2] += light->b * d * a;
        if (material && material->power > 0.0f)
        {
            half.x = l.x + view.x;
            half.y = l.y + view.y;
            half.z = l.z + view.z;
            D3DRMVectorNormalize(&half);
            d = rm_dot(&n, &half);
            d = d > 0.0f ? powf(d, material->power) * a : 0.0f;
            shine[0] += light->r * d;
            shine[1] += light->g * d;
            shine[2] += light->b * d;
        }
    }

    *colour = rm_colour(ca, cr * diffuse[0] + (material ? material->emissive.r : 0.0f),
            cg * diffuse[1] + (material ? material->emissive.g : 0.0f),
            cb * diffuse[2] + (material ? material->emissive.b : 0.0f));
    *specular = material ? rm_colour(0.0f, shine[0] * material->specular.r, shine[1] * material->specular.g,
            shine[2] * material->specular.b) : 0;
}

static D3DTEXTUREHANDLE rm_texture(struct rm_render *r, IDirect3DRMTexture3 *iface)
{
    struct d3drm_texture *texture;
    DDSURFACEDESC desc = {sizeof(desc)};
    IDirect3DTexture *d3d_texture;
    const D3DRMIMAGE *image;
    unsigned int width = 1, height = 1, x, y, bytes, i;

    if (!iface)
        return 0;
    texture = CONTAINING_RECORD(iface, struct d3drm_texture, IDirect3DRMTexture3_iface);
    if (texture->upload_device == r->device)
        return texture->handle;

    if (texture->upload)
        IDirectDrawSurface_Release(texture->upload);
    texture->upload = NULL;
    texture->upload_device = r->device;
    texture->handle = 0;

    image = texture->image;
    if (!image && !texture->surface)
        return 0;
    if (image)
    {
        while (width < image->width && width < 1024) width *= 2;
        while (height < image->height && height < 1024) height *= 2;
    }
    else
    {
        if (FAILED(IDirectDrawSurface_GetSurfaceDesc(texture->surface, &desc)))
            return 0;
        width = desc.dwWidth;
        height = desc.dwHeight;
    }

    memset(&desc, 0, sizeof(desc));
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    desc.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
    desc.dwWidth = width;
    desc.dwHeight = height;
    desc.ddpfPixelFormat.dwSize = sizeof(desc.ddpfPixelFormat);
    desc.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
    desc.ddpfPixelFormat.dwRGBBitCount = 32;
    desc.ddpfPixelFormat.dwRBitMask = 0x00ff0000;
    desc.ddpfPixelFormat.dwGBitMask = 0x0000ff00;
    desc.ddpfPixelFormat.dwBBitMask = 0x000000ff;
    desc.ddpfPixelFormat.dwRGBAlphaBitMask = 0xff000000;
    if (FAILED(IDirectDraw_CreateSurface(r->viewport->device->ddraw, &desc, &texture->upload, NULL)))
        return 0;

    if (!image)
    {
        IDirectDrawSurface_Blt(texture->upload, NULL, texture->surface, NULL, DDBLT_WAIT, NULL);
    }
    else if (SUCCEEDED(IDirectDrawSurface_Lock(texture->upload, NULL, &desc, DDLOCK_WAIT, NULL)))
    {
        bytes = (image->depth + 7) / 8;
        for (y = 0; y < height; ++y)
        {
            const BYTE *src = (const BYTE *)image->buffer1 + y * image->height / height * image->bytes_per_line;
            DWORD *dst = (DWORD *)((BYTE *)desc.lpSurface + y * desc.lPitch);

            for (x = 0; x < width; ++x)
            {
                const BYTE *s = src + x * image->width / width * bytes;
                DWORD v = 0;

                if (!image->rgb && image->depth <= 8)
                {
                    if (*s < image->palette_size)
                        v = image->palette[*s].red << 16 | image->palette[*s].green << 8 | image->palette[*s].blue;
                }
                else
                {
                    DWORD pixel = 0, masks[3] = {image->red_mask, image->green_mask, image->blue_mask};

                    memcpy(&pixel, s, min(bytes, 4));
                    for (i = 0; i < 3; ++i)
                    {
                        DWORD mask = masks[i], shift = 0, value;

                        if (!mask)
                            continue;
                        while (!(mask & 1)) { mask >>= 1; ++shift; }
                        value = (pixel >> shift) & mask;
                        v |= value * 255 / mask << (16 - 8 * i);
                    }
                }
                dst[x] = 0xff000000 | v;
            }
        }
        IDirectDrawSurface_Unlock(texture->upload, NULL);
    }
    if (SUCCEEDED(IDirectDrawSurface_QueryInterface(texture->upload, &IID_IDirect3DTexture, (void **)&d3d_texture)))
    {
        IDirect3DTexture_GetHandle(d3d_texture, r->device, &texture->handle);
        IDirect3DTexture_Release(d3d_texture);
    }
    return texture->handle;
}

struct rm_corner
{
    D3DVECTOR position, normal;
    float u, v;
};

static void rm_polygon(struct rm_render *r, const struct rm_corner *corners, unsigned int count, D3DCOLOR colour,
        const struct d3drm_material *material, IDirect3DRMTexture3 *texture)
{
    BOOL flat = (r->quality & D3DRMSHADE_MASK) == D3DRMSHADE_FLAT;
    D3DTEXTUREHANDLE handle = rm_texture(r, texture);
    D3DCOLOR shaded[32], specular[32];
    D3DVECTOR a, b, face;
    unsigned int i, j;

    if (count < 3 || count > ARRAY_SIZE(shaded))
        return;
    a.x = corners[2].position.x - corners[1].position.x;
    a.y = corners[2].position.y - corners[1].position.y;
    a.z = corners[2].position.z - corners[1].position.z;
    b.x = corners[0].position.x - corners[1].position.x;
    b.y = corners[0].position.y - corners[1].position.y;
    b.z = corners[0].position.z - corners[1].position.z;
    D3DRMVectorCrossProduct(&face, &a, &b);
    D3DRMVectorNormalize(&face);

    for (i = 0; i < count; ++i)
    {
        const D3DVECTOR *n = flat || !D3DRMVectorModulus((D3DVECTOR *)&corners[i].normal) ? &face : &corners[i].normal;

        rm_shade(r, &corners[flat ? 0 : i].position, n, colour, material, &shaded[i], &specular[i]);
    }

    for (i = 1; i + 1 < count; ++i)
    {
        const unsigned int fan[3] = {0, i, i + 1};

        if (handle != r->texture || r->count == ARRAY_SIZE(r->vertices))
        {
            rm_flush(r);
            r->texture = handle;
        }
        for (j = 0; j < 3; ++j)
        {
            D3DLVERTEX *v = &r->vertices[r->count++];

            memset(v, 0, sizeof(*v));
            v->x = corners[fan[j]].position.x;
            v->y = corners[fan[j]].position.y;
            v->z = corners[fan[j]].position.z;
            v->color = shaded[flat ? 0 : fan[j]];
            v->specular = specular[flat ? 0 : fan[j]];
            v->tu = corners[fan[j]].u;
            v->tv = corners[fan[j]].v;
        }
    }
}

static const struct d3drm_material *rm_material(IDirect3DRMMaterial2 *iface)
{
    return iface ? CONTAINING_RECORD(iface, struct d3drm_material, IDirect3DRMMaterial2_iface) : NULL;
}

static void rm_builder_corner(const struct d3drm_mesh_builder *mesh, DWORD vertex, DWORD normal, struct rm_corner *c)
{
    memset(c, 0, sizeof(*c));
    if (vertex < mesh->nb_vertices)
        c->position = mesh->vertices[vertex];
    if (normal < mesh->nb_normals)
        c->normal = mesh->normals[normal];
    if (vertex < mesh->nb_coords2d)
    {
        c->u = mesh->pCoords2d[vertex].u;
        c->v = mesh->pCoords2d[vertex].v;
    }
}

static void rm_mesh_builder(struct rm_render *r, const struct d3drm_mesh_builder *mesh)
{
    const DWORD *data = mesh->pFaceData;
    D3DRMRENDERQUALITY device = r->viewport->device->quality;
    D3DCOLOR base = mesh->color ? mesh->color : 0xffffffff;
    struct rm_corner corners[32];
    unsigned int i, j, n;

    r->quality = device && device < mesh->quality ? device : mesh->quality;

    for (i = 0; data && i < mesh->nb_faces; ++i, data += 1 + data[0] * 2)
    {
        const struct mesh_material *m = NULL;

        if (mesh->material_indices && mesh->material_indices[i] < mesh->nb_materials)
            m = &mesh->materials[mesh->material_indices[i]];
        n = min(data[0], ARRAY_SIZE(corners));
        for (j = 0; j < n; ++j)
            rm_builder_corner(mesh, data[1 + 2 * j], data[2 + 2 * j], &corners[j]);
        rm_polygon(r, corners, n, m ? m->color : base, rm_material(m && m->material ? m->material : mesh->material),
                m && m->texture ? m->texture : mesh->texture);
    }

    for (i = 0; i < mesh->nb_added; ++i)
    {
        const struct d3drm_face *face = mesh->faces[i];

        for (j = 0; j < face->vertex_count; ++j)
            rm_builder_corner(mesh, face->corners[j][0], face->corners[j][1], &corners[j]);
        rm_polygon(r, corners, face->vertex_count, face->color ? face->color : base, rm_material(mesh->material),
                face->texture ? face->texture : mesh->texture);
    }
}

static void rm_mesh(struct rm_render *r, const struct d3drm_mesh *mesh)
{
    D3DRMRENDERQUALITY device = r->viewport->device->quality;
    struct rm_corner corners[32];
    unsigned int g, i, j, n;

    r->quality = device ? device : D3DRMRENDER_GOURAUD;
    for (g = 0; g < mesh->nb_groups; ++g)
    {
        const struct mesh_group *group = &mesh->groups[g];
        const unsigned int *data = group->face_data;

        for (i = 0; i < group->nb_faces; ++i, data += n)
        {
            n = group->vertex_per_face ? group->vertex_per_face : *data++;
            if (n > ARRAY_SIZE(corners))
                continue;
            for (j = 0; j < n; ++j)
            {
                const D3DRMVERTEX *v = &group->vertices[data[j] < group->nb_vertices ? data[j] : 0];

                corners[j].position = v->position;
                corners[j].normal = v->normal;
                corners[j].u = v->tu;
                corners[j].v = v->tv;
            }
            rm_polygon(r, corners, n, group->color ? group->color : 0xffffffff, rm_material(group->material),
                    group->texture);
        }
    }
}

static void rm_matrix(struct rm_render *r, unsigned int index, D3DMATRIX *matrix)
{
    IDirect3DDevice_SetMatrix(r->device, r->matrices[index], matrix);
}

static void rm_frame(struct rm_render *r, const struct d3drm_frame *frame)
{
    struct d3drm_matrix world;
    SIZE_T i;

    d3drm_frame_world(frame, &world);
    for (i = 0; i < frame->nb_visuals; ++i)
    {
        IDirect3DRMMeshBuilder3 *builder;
        IDirect3DRMMesh *mesh;
        IDirect3DRMFrame3 *child;
        IUnknown *visual = (IUnknown *)frame->visuals[i];

        memcpy(&r->world, &world, sizeof(r->world));
        rm_matrix(r, 0, &r->world);
        if (SUCCEEDED(IUnknown_QueryInterface(visual, &IID_IDirect3DRMMeshBuilder3, (void **)&builder)))
        {
            rm_mesh_builder(r, CONTAINING_RECORD(builder, struct d3drm_mesh_builder, IDirect3DRMMeshBuilder3_iface));
            IDirect3DRMMeshBuilder3_Release(builder);
        }
        else if (SUCCEEDED(IUnknown_QueryInterface(visual, &IID_IDirect3DRMMesh, (void **)&mesh)))
        {
            rm_mesh(r, CONTAINING_RECORD(mesh, struct d3drm_mesh, IDirect3DRMMesh_iface));
            IDirect3DRMMesh_Release(mesh);
        }
        else if (SUCCEEDED(IUnknown_QueryInterface(visual, &IID_IDirect3DRMFrame3, (void **)&child)))
        {
            rm_frame(r, unsafe_impl_from_IDirect3DRMFrame3(child));
            IDirect3DRMFrame3_Release(child);
        }
        else
        {
            static int once;

            if (!once++)
                FIXME("Visual %p is of a kind that is not drawn.\n", visual);
        }
        rm_flush(r);
    }
    for (i = 0; i < frame->nb_children; ++i)
        rm_frame(r, unsafe_impl_from_IDirect3DRMFrame3(frame->children[i]));
}

static void rm_collect_lights(struct rm_render *r, const struct d3drm_frame *frame)
{
    struct d3drm_matrix world;
    SIZE_T i;

    d3drm_frame_world(frame, &world);
    for (i = 0; i < frame->nb_lights; ++i)
    {
        const struct d3drm_light *light = CONTAINING_RECORD(frame->lights[i], struct d3drm_light, IDirect3DRMLight_iface);
        float red = ((light->color >> 16) & 0xff) / 255.0f, green = ((light->color >> 8) & 0xff) / 255.0f;
        float blue = (light->color & 0xff) / 255.0f;
        struct rm_light *out;

        if (light->type == D3DRMLIGHT_AMBIENT)
        {
            r->ambient[0] += red;
            r->ambient[1] += green;
            r->ambient[2] += blue;
            continue;
        }
        if (r->light_count == ARRAY_SIZE(r->lights))
            continue;
        out = &r->lights[r->light_count++];
        out->type = light->type;
        out->r = red;
        out->g = green;
        out->b = blue;
        out->range = light->range;
        out->c = light->cattenuation;
        out->l = light->lattenuation;
        out->q = light->qattenuation;
        out->umbra = light->umbra;
        out->penumbra = light->penumbra;
        out->position.x = world._41;
        out->position.y = world._42;
        out->position.z = world._43;
        out->direction.x = world._31;
        out->direction.y = world._32;
        out->direction.z = world._33;
        D3DRMVectorNormalize(&out->direction);
    }
    for (i = 0; i < frame->nb_children; ++i)
        rm_collect_lights(r, unsafe_impl_from_IDirect3DRMFrame3(frame->children[i]));
}

static HRESULT rm_render_scene(struct d3drm_viewport *viewport, struct d3drm_frame *frame)
{
    struct d3drm_frame *camera = unsafe_impl_from_IDirect3DRMFrame(viewport->camera), *root;
    float front = viewport->clip.front, back = viewport->clip.back;
    D3DEXECUTEBUFFERDESC desc = {sizeof(desc)};
    D3DMATRIX view = {0}, projection = {0};
    struct d3drm_matrix world;
    float half_width, half_height, x, y;
    struct rm_render *r;
    unsigned int i;
    HRESULT hr;

    if (!viewport->d3d_viewport || !camera || !frame)
        return D3DRMERR_BADOBJECT;
    if (!(r = calloc(1, sizeof(*r))))
        return E_OUTOFMEMORY;
    r->viewport = viewport;
    r->device = viewport->device->device;

    desc.dwFlags = D3DDEB_BUFSIZE;
    desc.dwBufferSize = RM_BUFFER_SIZE;
    if (FAILED(hr = IDirect3DDevice_CreateExecuteBuffer(r->device, &desc, &r->buffer, NULL)))
        goto done;
    for (i = 0; i < ARRAY_SIZE(r->matrices); ++i)
        if (FAILED(hr = IDirect3DDevice_CreateMatrix(r->device, &r->matrices[i])))
            goto done;

    d3drm_frame_world(camera, &world);
    r->eye.x = world._41;
    r->eye.y = world._42;
    r->eye.z = world._43;
    {
        float lx = world._11 * world._11 + world._12 * world._12 + world._13 * world._13;
        float ly = world._21 * world._21 + world._22 * world._22 + world._23 * world._23;
        float lz = world._31 * world._31 + world._32 * world._32 + world._33 * world._33;

        view._11 = world._11 / lx; view._21 = world._12 / lx; view._31 = world._13 / lx;
        view._12 = world._21 / ly; view._22 = world._22 / ly; view._32 = world._23 / ly;
        view._13 = world._31 / lz; view._23 = world._32 / lz; view._33 = world._33 / lz;
    }
    view._41 = -(r->eye.x * view._11 + r->eye.y * view._21 + r->eye.z * view._31);
    view._42 = -(r->eye.x * view._12 + r->eye.y * view._22 + r->eye.z * view._32);
    view._43 = -(r->eye.x * view._13 + r->eye.y * view._23 + r->eye.z * view._33);
    view._44 = 1.0f;

    half_width = (viewport->clip.right - viewport->clip.left) / 2.0f;
    half_height = (viewport->clip.top - viewport->clip.bottom) / 2.0f;
    x = (viewport->clip.right + viewport->clip.left) / 2.0f;
    y = (viewport->clip.top + viewport->clip.bottom) / 2.0f;
    projection._11 = front / half_width;
    projection._22 = front / half_height;
    projection._31 = -x / half_width;
    projection._32 = -y / half_height;
    projection._33 = back / (back - front);
    projection._34 = 1.0f;
    projection._43 = -front * back / (back - front);
    rm_matrix(r, 1, &view);
    rm_matrix(r, 2, &projection);

    for (root = frame; root->parent; root = root->parent)
        ;
    rm_collect_lights(r, root);

    IDirect3DDevice_BeginScene(r->device);
    rm_frame(r, frame);
    IDirect3DDevice_EndScene(r->device);
    hr = D3DRM_OK;

done:
    for (i = 0; i < ARRAY_SIZE(r->matrices); ++i)
        if (r->matrices[i])
            IDirect3DDevice_DeleteMatrix(r->device, r->matrices[i]);
    if (r->buffer)
        IDirect3DExecuteBuffer_Release(r->buffer);
    free(r);
    return hr;
}

static HRESULT WINAPI d3drm_viewport2_Render(IDirect3DRMViewport2 *iface, IDirect3DRMFrame3 *frame)
{
    TRACE("iface %p, frame %p.\n", iface, frame);

    return rm_render_scene(impl_from_IDirect3DRMViewport2(iface), unsafe_impl_from_IDirect3DRMFrame3(frame));
}

static HRESULT WINAPI d3drm_viewport1_Render(IDirect3DRMViewport *iface, IDirect3DRMFrame *frame)
{
    TRACE("iface %p, frame %p.\n", iface, frame);

    return rm_render_scene(impl_from_IDirect3DRMViewport(iface), unsafe_impl_from_IDirect3DRMFrame(frame));
}

static HRESULT WINAPI d3drm_viewport2_SetFront(IDirect3DRMViewport2 *iface, D3DVALUE front)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, front %.8e.\n", iface, front);

    if (!viewport->d3d_viewport)
        return D3DRMERR_BADOBJECT;

    if (front <= 0.0f)
        return D3DRMERR_BADVALUE;

    viewport->clip.front = front;

    return D3DRM_OK;
}

static HRESULT WINAPI d3drm_viewport1_SetFront(IDirect3DRMViewport *iface, D3DVALUE front)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, front %.8e.\n", iface, front);

    return d3drm_viewport2_SetFront(&viewport->IDirect3DRMViewport2_iface, front);
}

static HRESULT WINAPI d3drm_viewport2_SetBack(IDirect3DRMViewport2 *iface, D3DVALUE back)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, back %.8e.\n", iface, back);

    if (!viewport->d3d_viewport)
        return D3DRMERR_BADOBJECT;

    if (back <= viewport->clip.front)
        return D3DRMERR_BADVALUE;

    viewport->clip.back = back;

    return D3DRM_OK;
}

static HRESULT WINAPI d3drm_viewport1_SetBack(IDirect3DRMViewport *iface, D3DVALUE back)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, back %.8e.\n", iface, back);

    return d3drm_viewport2_SetBack(&viewport->IDirect3DRMViewport2_iface, back);
}

static HRESULT WINAPI d3drm_viewport2_SetField(IDirect3DRMViewport2 *iface, D3DVALUE field)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, field %.8e.\n", iface, field);

    if (!viewport->d3d_viewport)
        return D3DRMERR_BADOBJECT;

    if (field <= 0.0f)
        return D3DRMERR_BADVALUE;

    viewport->clip.left = -field;
    viewport->clip.right = field;
    viewport->clip.bottom = -field;
    viewport->clip.top = field;

    return D3DRM_OK;
}

static HRESULT WINAPI d3drm_viewport1_SetField(IDirect3DRMViewport *iface, D3DVALUE field)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, field %.8e.\n", iface, field);

    return d3drm_viewport2_SetField(&viewport->IDirect3DRMViewport2_iface, field);
}

static HRESULT WINAPI d3drm_viewport2_SetUniformScaling(IDirect3DRMViewport2 *iface, BOOL b)
{
    FIXME("iface %p, b %#x stub!\n", iface, b);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport1_SetUniformScaling(IDirect3DRMViewport *iface, BOOL b)
{
    FIXME("iface %p, b %#x stub!\n", iface, b);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport2_SetCamera(IDirect3DRMViewport2 *iface, IDirect3DRMFrame3 *camera)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);
    struct d3drm_frame *frame = unsafe_impl_from_IDirect3DRMFrame3(camera);

    TRACE("iface %p, camera %p.\n", iface, camera);

    if (!camera || !viewport->camera)
        return D3DRMERR_BADOBJECT;

    IDirect3DRMFrame_AddRef(&frame->IDirect3DRMFrame_iface);
    IDirect3DRMFrame_Release(viewport->camera);
    viewport->camera = &frame->IDirect3DRMFrame_iface;

    return D3DRM_OK;
}

static HRESULT WINAPI d3drm_viewport1_SetCamera(IDirect3DRMViewport *iface, IDirect3DRMFrame *camera)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);
    struct d3drm_frame *frame = unsafe_impl_from_IDirect3DRMFrame(camera);

    TRACE("iface %p, camera %p.\n", iface, camera);

    return d3drm_viewport2_SetCamera(&viewport->IDirect3DRMViewport2_iface,
            frame ? &frame->IDirect3DRMFrame3_iface : NULL);
}

static HRESULT WINAPI d3drm_viewport2_SetProjection(IDirect3DRMViewport2 *iface, D3DRMPROJECTIONTYPE type)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, type %#x.\n", iface, type);

    if (!viewport->d3d_viewport)
        return D3DRMERR_BADOBJECT;

    viewport->projection = type;

    return D3DRM_OK;
}

static HRESULT WINAPI d3drm_viewport1_SetProjection(IDirect3DRMViewport *iface, D3DRMPROJECTIONTYPE type)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, type %#x.\n", iface, type);

    return d3drm_viewport2_SetProjection(&viewport->IDirect3DRMViewport2_iface, type);
}

static HRESULT WINAPI d3drm_viewport2_Transform(IDirect3DRMViewport2 *iface, D3DRMVECTOR4D *d, D3DVECTOR *s)
{
    FIXME("iface %p, d %p, s %p stub!\n", iface, d, s);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport1_Transform(IDirect3DRMViewport *iface, D3DRMVECTOR4D *d, D3DVECTOR *s)
{
    FIXME("iface %p, d %p, s %p stub!\n", iface, d, s);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport2_InverseTransform(IDirect3DRMViewport2 *iface, D3DVECTOR *d, D3DRMVECTOR4D *s)
{
    FIXME("iface %p, d %p, s %p stub!\n", iface, d, s);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport1_InverseTransform(IDirect3DRMViewport *iface, D3DVECTOR *d, D3DRMVECTOR4D *s)
{
    FIXME("iface %p, d %p, s %p stub!\n", iface, d, s);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport2_Configure(IDirect3DRMViewport2 *iface,
        LONG x, LONG y, DWORD width, DWORD height)
{
    FIXME("iface %p, x %ld, y %ld, width %lu, height %lu stub!\n", iface, x, y, width, height);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport1_Configure(IDirect3DRMViewport *iface,
        LONG x, LONG y, DWORD width, DWORD height)
{
    FIXME("iface %p, x %ld, y %ld, width %lu, height %lu stub!\n", iface, x, y, width, height);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport2_ForceUpdate(IDirect3DRMViewport2* iface,
        DWORD x1, DWORD y1, DWORD x2, DWORD y2)
{
    FIXME("iface %p, x1 %lu, y1 %lu, x2 %lu, y2 %lu stub!\n", iface, x1, y1, x2, y2);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport1_ForceUpdate(IDirect3DRMViewport *iface,
        DWORD x1, DWORD y1, DWORD x2, DWORD y2)
{
    FIXME("iface %p, x1 %lu, y1 %lu, x2 %lu, y2 %lu stub!\n", iface, x1, y1, x2, y2);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport2_SetPlane(IDirect3DRMViewport2 *iface,
        D3DVALUE left, D3DVALUE right, D3DVALUE bottom, D3DVALUE top)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, left %.8e, right %.8e, bottom %.8e, top %.8e.\n",
            iface, left, right, bottom, top);

    if (!viewport->d3d_viewport)
        return D3DRMERR_BADOBJECT;

    viewport->clip.left = left;
    viewport->clip.right = right;
    viewport->clip.bottom = bottom;
    viewport->clip.top = top;

    return D3DRM_OK;
}

static HRESULT WINAPI d3drm_viewport1_SetPlane(IDirect3DRMViewport *iface,
        D3DVALUE left, D3DVALUE right, D3DVALUE bottom, D3DVALUE top)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, left %.8e, right %.8e, bottom %.8e, top %.8e.\n",
            iface, left, right, bottom, top);

    return d3drm_viewport2_SetPlane(&viewport->IDirect3DRMViewport2_iface, left, right, bottom, top);
}

static HRESULT WINAPI d3drm_viewport2_GetCamera(IDirect3DRMViewport2 *iface, IDirect3DRMFrame3 **camera)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, camera %p.\n", iface, camera);

    if (!camera)
        return D3DRMERR_BADVALUE;

    if (!viewport->camera)
        return D3DRMERR_BADOBJECT;

    return IDirect3DRMFrame_QueryInterface(viewport->camera, &IID_IDirect3DRMFrame3, (void **)camera);
}

static HRESULT WINAPI d3drm_viewport1_GetCamera(IDirect3DRMViewport *iface, IDirect3DRMFrame **camera)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);
    struct d3drm_frame *camera_impl;
    IDirect3DRMFrame3 *camera3;
    HRESULT hr;

    TRACE("iface %p, camera %p.\n", iface, camera);

    if (!camera)
        return D3DRMERR_BADVALUE;

    if (FAILED(hr = d3drm_viewport2_GetCamera(&viewport->IDirect3DRMViewport2_iface, &camera3)))
        return hr;

    camera_impl = unsafe_impl_from_IDirect3DRMFrame3(camera3);
    *camera = &camera_impl->IDirect3DRMFrame_iface;

    return D3DRM_OK;
}

static HRESULT WINAPI d3drm_viewport2_GetDevice(IDirect3DRMViewport2 *iface, IDirect3DRMDevice3 **device)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, device %p.\n", iface, device);

    if (!device)
        return D3DRMERR_BADVALUE;

    if (!viewport->device)
        return D3DRMERR_BADOBJECT;

    *device = &viewport->device->IDirect3DRMDevice3_iface;
    IDirect3DRMDevice3_AddRef(*device);

    return D3DRM_OK;
}

static HRESULT WINAPI d3drm_viewport1_GetDevice(IDirect3DRMViewport *iface, IDirect3DRMDevice **device)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, device %p.\n\n", iface, device);

    if (!device)
        return D3DRMERR_BADVALUE;

    if (!viewport->device)
        return D3DRMERR_BADOBJECT;

    *device = &viewport->device->IDirect3DRMDevice_iface;
    IDirect3DRMDevice_AddRef(*device);

    return D3DRM_OK;
}

static HRESULT WINAPI d3drm_viewport2_GetPlane(IDirect3DRMViewport2 *iface,
        D3DVALUE *left, D3DVALUE *right, D3DVALUE *bottom, D3DVALUE *top)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, left %p, right %p, bottom %p, top %p.\n",
            iface, left, right, bottom, top);

    if (!viewport->d3d_viewport)
        return D3DRMERR_BADOBJECT;

    *left = viewport->clip.left;
    *right = viewport->clip.right;
    *bottom = viewport->clip.bottom;
    *top = viewport->clip.top;

    return D3DRM_OK;
}

static HRESULT WINAPI d3drm_viewport1_GetPlane(IDirect3DRMViewport *iface,
        D3DVALUE *left, D3DVALUE *right, D3DVALUE *bottom, D3DVALUE *top)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, left %p, right %p, bottom %p, top %p.\n",
            iface, left, right, bottom, top);

    return d3drm_viewport2_GetPlane(&viewport->IDirect3DRMViewport2_iface, left, right, bottom, top);
}

static HRESULT WINAPI d3drm_viewport2_Pick(IDirect3DRMViewport2 *iface,
        LONG x, LONG y, IDirect3DRMPickedArray **visuals)
{
    FIXME("iface %p, x %ld, y %ld, visuals %p stub!\n", iface, x, y, visuals);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport1_Pick(IDirect3DRMViewport *iface,
        LONG x, LONG y, IDirect3DRMPickedArray **visuals)
{
    FIXME("iface %p, x %ld, y %ld, visuals %p stub!\n", iface, x, y, visuals);

    return E_NOTIMPL;
}

static BOOL WINAPI d3drm_viewport2_GetUniformScaling(IDirect3DRMViewport2 *iface)
{
    FIXME("iface %p stub!\n", iface);

    return FALSE;
}

static BOOL WINAPI d3drm_viewport1_GetUniformScaling(IDirect3DRMViewport *iface)
{
    FIXME("iface %p stub!\n", iface);

    return FALSE;
}

static LONG WINAPI d3drm_viewport2_GetX(IDirect3DRMViewport2 *iface)
{
    FIXME("iface %p stub!\n", iface);

    return E_NOTIMPL;
}

static LONG WINAPI d3drm_viewport1_GetX(IDirect3DRMViewport *iface)
{
    FIXME("iface %p stub!\n", iface);

    return E_NOTIMPL;
}

static LONG WINAPI d3drm_viewport2_GetY(IDirect3DRMViewport2 *iface)
{
    FIXME("iface %p stub!\n", iface);

    return E_NOTIMPL;
}

static LONG WINAPI d3drm_viewport1_GetY(IDirect3DRMViewport *iface)
{
    FIXME("iface %p stub!\n", iface);

    return E_NOTIMPL;
}

static DWORD WINAPI d3drm_viewport2_GetWidth(IDirect3DRMViewport2 *iface)
{
    FIXME("iface %p stub!\n", iface);

    return E_NOTIMPL;
}

static DWORD WINAPI d3drm_viewport1_GetWidth(IDirect3DRMViewport *iface)
{
    FIXME("iface %p stub!\n", iface);

    return E_NOTIMPL;
}

static DWORD WINAPI d3drm_viewport2_GetHeight(IDirect3DRMViewport2 *iface)
{
    FIXME("iface %p stub!\n", iface);

    return E_NOTIMPL;
}

static DWORD WINAPI d3drm_viewport1_GetHeight(IDirect3DRMViewport *iface)
{
    FIXME("iface %p stub!\n", iface);

    return E_NOTIMPL;
}

static D3DVALUE WINAPI d3drm_viewport2_GetField(IDirect3DRMViewport2 *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p.\n", iface);

    if (!viewport->d3d_viewport)
        return -1.0f;

    return (viewport->clip.right - viewport->clip.left
            + viewport->clip.top - viewport->clip.bottom) / 4.0f;
}

static D3DVALUE WINAPI d3drm_viewport1_GetField(IDirect3DRMViewport *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p.\n", iface);

    return d3drm_viewport2_GetField(&viewport->IDirect3DRMViewport2_iface);
}

static D3DVALUE WINAPI d3drm_viewport2_GetBack(IDirect3DRMViewport2 *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p.\n", iface);

    if (!viewport->d3d_viewport)
        return -1.0f;

    return viewport->clip.back;
}

static D3DVALUE WINAPI d3drm_viewport1_GetBack(IDirect3DRMViewport *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p.\n", iface);

    return d3drm_viewport2_GetBack(&viewport->IDirect3DRMViewport2_iface);
}

static D3DVALUE WINAPI d3drm_viewport2_GetFront(IDirect3DRMViewport2 *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p.\n", iface);

    if (!viewport->d3d_viewport)
        return -1.0f;

    return viewport->clip.front;
}

static D3DVALUE WINAPI d3drm_viewport1_GetFront(IDirect3DRMViewport *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p.\n", iface);

    return d3drm_viewport2_GetFront(&viewport->IDirect3DRMViewport2_iface);
}

static D3DRMPROJECTIONTYPE WINAPI d3drm_viewport2_GetProjection(IDirect3DRMViewport2 *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p.\n", iface);

    if (!viewport->d3d_viewport)
        return ~0u;

    return viewport->projection;
}

static D3DRMPROJECTIONTYPE WINAPI d3drm_viewport1_GetProjection(IDirect3DRMViewport *iface)
{
    struct d3drm_viewport *viewport = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p.\n", iface);

    return d3drm_viewport2_GetProjection(&viewport->IDirect3DRMViewport2_iface);
}

static HRESULT WINAPI d3drm_viewport2_GetDirect3DViewport(IDirect3DRMViewport2 *iface,
        IDirect3DViewport **viewport)
{
    struct d3drm_viewport *viewport_object = impl_from_IDirect3DRMViewport2(iface);

    TRACE("iface %p, viewport %p.\n", iface, viewport);

    if (!viewport)
        return D3DRMERR_BADVALUE;

    if (!viewport_object->d3d_viewport)
        return D3DRMERR_BADOBJECT;

    *viewport = viewport_object->d3d_viewport;
    IDirect3DViewport_AddRef(*viewport);

    return D3DRM_OK;
}

static HRESULT WINAPI d3drm_viewport1_GetDirect3DViewport(IDirect3DRMViewport *iface,
        IDirect3DViewport **viewport)
{
    struct d3drm_viewport *viewport_object = impl_from_IDirect3DRMViewport(iface);

    TRACE("iface %p, viewport %p.\n", iface, viewport);

    return d3drm_viewport2_GetDirect3DViewport(&viewport_object->IDirect3DRMViewport2_iface, viewport);
}

static HRESULT WINAPI d3drm_viewport2_TransformVectors(IDirect3DRMViewport2 *iface,
        DWORD vector_count, D3DRMVECTOR4D *dst, D3DVECTOR *src)
{
    FIXME("iface %p, vector_count %lu, dst %p, src %p stub!\n", iface, vector_count, dst, src);

    return E_NOTIMPL;
}

static HRESULT WINAPI d3drm_viewport2_InverseTransformVectors(IDirect3DRMViewport2 *iface,
        DWORD vector_count, D3DVECTOR *dst, D3DRMVECTOR4D *src)
{
    FIXME("iface %p, vector_count %lu, dst %p, src %p stub!\n", iface, vector_count, dst, src);

    return E_NOTIMPL;
}

static const struct IDirect3DRMViewport2Vtbl d3drm_viewport2_vtbl =
{
    d3drm_viewport2_QueryInterface,
    d3drm_viewport2_AddRef,
    d3drm_viewport2_Release,
    d3drm_viewport2_Clone,
    d3drm_viewport2_AddDestroyCallback,
    d3drm_viewport2_DeleteDestroyCallback,
    d3drm_viewport2_SetAppData,
    d3drm_viewport2_GetAppData,
    d3drm_viewport2_SetName,
    d3drm_viewport2_GetName,
    d3drm_viewport2_GetClassName,
    d3drm_viewport2_Init,
    d3drm_viewport2_Clear,
    d3drm_viewport2_Render,
    d3drm_viewport2_SetFront,
    d3drm_viewport2_SetBack,
    d3drm_viewport2_SetField,
    d3drm_viewport2_SetUniformScaling,
    d3drm_viewport2_SetCamera,
    d3drm_viewport2_SetProjection,
    d3drm_viewport2_Transform,
    d3drm_viewport2_InverseTransform,
    d3drm_viewport2_Configure,
    d3drm_viewport2_ForceUpdate,
    d3drm_viewport2_SetPlane,
    d3drm_viewport2_GetCamera,
    d3drm_viewport2_GetDevice,
    d3drm_viewport2_GetPlane,
    d3drm_viewport2_Pick,
    d3drm_viewport2_GetUniformScaling,
    d3drm_viewport2_GetX,
    d3drm_viewport2_GetY,
    d3drm_viewport2_GetWidth,
    d3drm_viewport2_GetHeight,
    d3drm_viewport2_GetField,
    d3drm_viewport2_GetBack,
    d3drm_viewport2_GetFront,
    d3drm_viewport2_GetProjection,
    d3drm_viewport2_GetDirect3DViewport,
    d3drm_viewport2_TransformVectors,
    d3drm_viewport2_InverseTransformVectors,
};

static const struct IDirect3DRMViewportVtbl d3drm_viewport1_vtbl =
{
    d3drm_viewport1_QueryInterface,
    d3drm_viewport1_AddRef,
    d3drm_viewport1_Release,
    d3drm_viewport1_Clone,
    d3drm_viewport1_AddDestroyCallback,
    d3drm_viewport1_DeleteDestroyCallback,
    d3drm_viewport1_SetAppData,
    d3drm_viewport1_GetAppData,
    d3drm_viewport1_SetName,
    d3drm_viewport1_GetName,
    d3drm_viewport1_GetClassName,
    d3drm_viewport1_Init,
    d3drm_viewport1_Clear,
    d3drm_viewport1_Render,
    d3drm_viewport1_SetFront,
    d3drm_viewport1_SetBack,
    d3drm_viewport1_SetField,
    d3drm_viewport1_SetUniformScaling,
    d3drm_viewport1_SetCamera,
    d3drm_viewport1_SetProjection,
    d3drm_viewport1_Transform,
    d3drm_viewport1_InverseTransform,
    d3drm_viewport1_Configure,
    d3drm_viewport1_ForceUpdate,
    d3drm_viewport1_SetPlane,
    d3drm_viewport1_GetCamera,
    d3drm_viewport1_GetDevice,
    d3drm_viewport1_GetPlane,
    d3drm_viewport1_Pick,
    d3drm_viewport1_GetUniformScaling,
    d3drm_viewport1_GetX,
    d3drm_viewport1_GetY,
    d3drm_viewport1_GetWidth,
    d3drm_viewport1_GetHeight,
    d3drm_viewport1_GetField,
    d3drm_viewport1_GetBack,
    d3drm_viewport1_GetFront,
    d3drm_viewport1_GetProjection,
    d3drm_viewport1_GetDirect3DViewport,
};

HRESULT d3drm_viewport_create(struct d3drm_viewport **viewport, IDirect3DRM *d3drm)
{
    static const char classname[] = "Viewport";
    struct d3drm_viewport *object;

    TRACE("viewport %p, d3drm %p.\n", viewport, d3drm);

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    object->IDirect3DRMViewport_iface.lpVtbl = &d3drm_viewport1_vtbl;
    object->IDirect3DRMViewport2_iface.lpVtbl = &d3drm_viewport2_vtbl;
    object->d3drm = d3drm;
    d3drm_object_init(&object->obj, classname);

    *viewport = object;

    return S_OK;
}
