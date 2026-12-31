/*
 * Copyright 2018 Nikolay Sivov for CodeWeavers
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

#include "d2d1_private.h"
#include <d3dcompiler.h>

typedef enum
{
    D2D1_BORDER_EDGE_MODE_CLAMP, D2D1_BORDER_EDGE_MODE_WRAP, D2D1_BORDER_EDGE_MODE_MIRROR,
} D2D1_BORDER_EDGE_MODE;
enum { D2D1_BORDER_PROP_EDGE_MODE_X, D2D1_BORDER_PROP_EDGE_MODE_Y };

WINE_DEFAULT_DEBUG_CHANNEL(d2d);

static inline struct d2d_transform *impl_from_ID2D1OffsetTransform(ID2D1OffsetTransform *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_transform, ID2D1TransformNode_iface);
}

static inline struct d2d_transform *impl_from_ID2D1BlendTransform(ID2D1BlendTransform *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_transform, ID2D1TransformNode_iface);
}

static inline struct d2d_transform *impl_from_ID2D1BorderTransform(ID2D1BorderTransform *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_transform, ID2D1TransformNode_iface);
}

static inline struct d2d_transform *impl_from_ID2D1BoundsAdjustmentTransform(
        ID2D1BoundsAdjustmentTransform *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_transform, ID2D1TransformNode_iface);
}

static inline struct d2d_vertex_buffer *impl_from_ID2D1VertexBuffer(ID2D1VertexBuffer *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_vertex_buffer, ID2D1VertexBuffer_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_vertex_buffer_QueryInterface(ID2D1VertexBuffer *iface,
        REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1VertexBuffer)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        *out = iface;
        ID2D1VertexBuffer_AddRef(iface);
        return S_OK;
    }

    WARN("Unsupported interface %s.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_vertex_buffer_AddRef(ID2D1VertexBuffer *iface)
{
    struct d2d_vertex_buffer *buffer = impl_from_ID2D1VertexBuffer(iface);
    ULONG refcount = InterlockedIncrement(&buffer->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_vertex_buffer_Release(ID2D1VertexBuffer *iface)
{
    struct d2d_vertex_buffer *buffer = impl_from_ID2D1VertexBuffer(iface);
    ULONG refcount = InterlockedDecrement(&buffer->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
        free(buffer);

    return refcount;
}

static HRESULT STDMETHODCALLTYPE d2d_vertex_buffer_Map(ID2D1VertexBuffer *iface, BYTE **data, UINT32 size)
{
    FIXME("iface %p, data %p, size %u.\n", iface, data, size);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_vertex_buffer_Unmap(ID2D1VertexBuffer *iface)
{
    FIXME("iface %p.\n", iface);

    return E_NOTIMPL;
}

static const ID2D1VertexBufferVtbl d2d_vertex_buffer_vtbl =
{
    d2d_vertex_buffer_QueryInterface,
    d2d_vertex_buffer_AddRef,
    d2d_vertex_buffer_Release,
    d2d_vertex_buffer_Map,
    d2d_vertex_buffer_Unmap,
};

static HRESULT d2d_vertex_buffer_create(ID2D1VertexBuffer **buffer)
{
    struct d2d_vertex_buffer *object;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    object->ID2D1VertexBuffer_iface.lpVtbl = &d2d_vertex_buffer_vtbl;
    object->refcount = 1;

    *buffer = &object->ID2D1VertexBuffer_iface;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_offset_transform_QueryInterface(ID2D1OffsetTransform *iface,
        REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1OffsetTransform)
            || IsEqualGUID(iid, &IID_ID2D1TransformNode)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        *out = iface;
        ID2D1OffsetTransform_AddRef(iface);
        return S_OK;
    }

    WARN("Unsupported interface %s.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_offset_transform_AddRef(ID2D1OffsetTransform *iface)
{
    struct d2d_transform *transform = impl_from_ID2D1OffsetTransform(iface);
    ULONG refcount = InterlockedIncrement(&transform->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_offset_transform_Release(ID2D1OffsetTransform *iface)
{
    struct d2d_transform *transform = impl_from_ID2D1OffsetTransform(iface);
    ULONG refcount = InterlockedDecrement(&transform->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
        free(transform);

    return refcount;
}

static UINT32 STDMETHODCALLTYPE d2d_offset_transform_GetInputCount(ID2D1OffsetTransform *iface)
{
    TRACE("iface %p.\n", iface);

    return 1;
}

static void STDMETHODCALLTYPE d2d_offset_transform_SetOffset(ID2D1OffsetTransform *iface,
        D2D1_POINT_2L offset)
{
    struct d2d_transform *transform = impl_from_ID2D1OffsetTransform(iface);

    TRACE("iface %p, offset %s.\n", iface, debug_d2d_point_2l(&offset));

    transform->offset = offset;
}

static D2D1_POINT_2L * STDMETHODCALLTYPE d2d_offset_transform_GetOffset(ID2D1OffsetTransform *iface,
        D2D1_POINT_2L *offset)
{
    struct d2d_transform *transform = impl_from_ID2D1OffsetTransform(iface);

    TRACE("iface %p.\n", iface);

    *offset = transform->offset;
    return offset;
}

static const ID2D1OffsetTransformVtbl d2d_offset_transform_vtbl =
{
    d2d_offset_transform_QueryInterface,
    d2d_offset_transform_AddRef,
    d2d_offset_transform_Release,
    d2d_offset_transform_GetInputCount,
    d2d_offset_transform_SetOffset,
    d2d_offset_transform_GetOffset,
};

static HRESULT d2d_offset_transform_create(D2D1_POINT_2L offset, ID2D1OffsetTransform **transform)
{
    struct d2d_transform *object;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    object->ID2D1TransformNode_iface.lpVtbl = (ID2D1TransformNodeVtbl *)&d2d_offset_transform_vtbl;
    object->refcount = 1;
    object->offset = offset;

    *transform = (ID2D1OffsetTransform *)&object->ID2D1TransformNode_iface;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_blend_transform_QueryInterface(ID2D1BlendTransform *iface,
        REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1BlendTransform)
            || IsEqualGUID(iid, &IID_ID2D1ConcreteTransform)
            || IsEqualGUID(iid, &IID_ID2D1TransformNode)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        *out = iface;
        ID2D1BlendTransform_AddRef(iface);
        return S_OK;
    }

    WARN("Unsupported interface %s.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_blend_transform_AddRef(ID2D1BlendTransform *iface)
{
    struct d2d_transform *transform = impl_from_ID2D1BlendTransform(iface);
    ULONG refcount = InterlockedIncrement(&transform->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_blend_transform_Release(ID2D1BlendTransform *iface)
{
    struct d2d_transform *transform = impl_from_ID2D1BlendTransform(iface);
    ULONG refcount = InterlockedDecrement(&transform->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
        free(transform);

    return refcount;
}

static UINT32 STDMETHODCALLTYPE d2d_blend_transform_GetInputCount(ID2D1BlendTransform *iface)
{
    struct d2d_transform *transform = impl_from_ID2D1BlendTransform(iface);

    TRACE("iface %p.\n", iface);

    return transform->input_count;
}

static HRESULT STDMETHODCALLTYPE d2d_blend_transform_SetOutputBuffer(ID2D1BlendTransform *iface,
        D2D1_BUFFER_PRECISION precision, D2D1_CHANNEL_DEPTH depth)
{
    FIXME("iface %p, precision %u, depth %u stub.\n", iface, precision, depth);

    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE d2d_blend_transform_SetCached(ID2D1BlendTransform *iface,
        BOOL is_cached)
{
    FIXME("iface %p, is_cached %d stub.\n", iface, is_cached);
}

static void STDMETHODCALLTYPE d2d_blend_transform_SetDescription(ID2D1BlendTransform *iface,
        const D2D1_BLEND_DESCRIPTION *description)
{
    struct d2d_transform *transform = impl_from_ID2D1BlendTransform(iface);

    TRACE("iface %p, description %p.\n", iface, description);

    transform->blend_desc = *description;
}

static void STDMETHODCALLTYPE d2d_blend_transform_GetDescription(ID2D1BlendTransform *iface,
        D2D1_BLEND_DESCRIPTION *description)
{
    struct d2d_transform *transform = impl_from_ID2D1BlendTransform(iface);

    TRACE("iface %p, description %p.\n", iface, description);

    *description = transform->blend_desc;
}

static const ID2D1BlendTransformVtbl d2d_blend_transform_vtbl =
{
    d2d_blend_transform_QueryInterface,
    d2d_blend_transform_AddRef,
    d2d_blend_transform_Release,
    d2d_blend_transform_GetInputCount,
    d2d_blend_transform_SetOutputBuffer,
    d2d_blend_transform_SetCached,
    d2d_blend_transform_SetDescription,
    d2d_blend_transform_GetDescription,
};

static HRESULT d2d_blend_transform_create(UINT32 input_count, const D2D1_BLEND_DESCRIPTION *blend_desc,
        ID2D1BlendTransform **transform)
{
    struct d2d_transform *object;

    *transform = NULL;

    if (!input_count)
        return E_INVALIDARG;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    object->ID2D1TransformNode_iface.lpVtbl = (ID2D1TransformNodeVtbl *)&d2d_blend_transform_vtbl;
    object->refcount = 1;
    object->input_count = input_count;
    object->blend_desc = *blend_desc;

    *transform = (ID2D1BlendTransform *)&object->ID2D1TransformNode_iface;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_border_transform_QueryInterface(ID2D1BorderTransform *iface,
        REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1BorderTransform)
            || IsEqualGUID(iid, &IID_ID2D1ConcreteTransform)
            || IsEqualGUID(iid, &IID_ID2D1TransformNode)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        *out = iface;
        ID2D1BorderTransform_AddRef(iface);
        return S_OK;
    }

    WARN("Unsupported interface %s.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_border_transform_AddRef(ID2D1BorderTransform *iface)
{
    struct d2d_transform *transform = impl_from_ID2D1BorderTransform(iface);
    ULONG refcount = InterlockedIncrement(&transform->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_border_transform_Release(ID2D1BorderTransform *iface)
{
    struct d2d_transform *transform = impl_from_ID2D1BorderTransform(iface);
    ULONG refcount = InterlockedDecrement(&transform->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
        free(transform);

    return refcount;
}

static UINT32 STDMETHODCALLTYPE d2d_border_transform_GetInputCount(ID2D1BorderTransform *iface)
{
    TRACE("iface %p.\n", iface);

    return 1;
}

static HRESULT STDMETHODCALLTYPE d2d_border_transform_SetOutputBuffer(
        ID2D1BorderTransform *iface, D2D1_BUFFER_PRECISION precision, D2D1_CHANNEL_DEPTH depth)
{
    FIXME("iface %p, precision %u, depth %u stub.\n", iface, precision, depth);

    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE d2d_border_transform_SetCached(
        ID2D1BorderTransform *iface, BOOL is_cached)
{
    FIXME("iface %p, is_cached %d stub.\n", iface, is_cached);
}

static void STDMETHODCALLTYPE d2d_border_transform_SetExtendModeX(
        ID2D1BorderTransform *iface, D2D1_EXTEND_MODE mode)
{
    struct d2d_transform *transform = impl_from_ID2D1BorderTransform(iface);

    TRACE("iface %p.\n", iface);

    switch (mode)
    {
        case D2D1_EXTEND_MODE_CLAMP:
        case D2D1_EXTEND_MODE_WRAP:
        case D2D1_EXTEND_MODE_MIRROR:
            transform->border.mode_x = mode;
            break;
        default:
            ;
    }
}

static void STDMETHODCALLTYPE d2d_border_transform_SetExtendModeY(
        ID2D1BorderTransform *iface, D2D1_EXTEND_MODE mode)
{
    struct d2d_transform *transform = impl_from_ID2D1BorderTransform(iface);

    TRACE("iface %p.\n", iface);

    switch (mode)
    {
        case D2D1_EXTEND_MODE_CLAMP:
        case D2D1_EXTEND_MODE_WRAP:
        case D2D1_EXTEND_MODE_MIRROR:
            transform->border.mode_y = mode;
            break;
        default:
            ;
    }
}

static D2D1_EXTEND_MODE STDMETHODCALLTYPE d2d_border_transform_GetExtendModeX(
        ID2D1BorderTransform *iface)
{
    struct d2d_transform *transform = impl_from_ID2D1BorderTransform(iface);

    TRACE("iface %p.\n", iface);

    return transform->border.mode_x;
}

static D2D1_EXTEND_MODE STDMETHODCALLTYPE d2d_border_transform_GetExtendModeY(
        ID2D1BorderTransform *iface)
{
    struct d2d_transform *transform = impl_from_ID2D1BorderTransform(iface);

    TRACE("iface %p.\n", iface);

    return transform->border.mode_y;
}

static const ID2D1BorderTransformVtbl d2d_border_transform_vtbl =
{
    d2d_border_transform_QueryInterface,
    d2d_border_transform_AddRef,
    d2d_border_transform_Release,
    d2d_border_transform_GetInputCount,
    d2d_border_transform_SetOutputBuffer,
    d2d_border_transform_SetCached,
    d2d_border_transform_SetExtendModeX,
    d2d_border_transform_SetExtendModeY,
    d2d_border_transform_GetExtendModeX,
    d2d_border_transform_GetExtendModeY,
};

static HRESULT d2d_border_transform_create(D2D1_EXTEND_MODE mode_x, D2D1_EXTEND_MODE mode_y,
        ID2D1BorderTransform **transform)
{
    struct d2d_transform *object;

    *transform = NULL;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    object->ID2D1TransformNode_iface.lpVtbl = (ID2D1TransformNodeVtbl *)&d2d_border_transform_vtbl;
    object->refcount = 1;
    object->border.mode_x = mode_x;
    object->border.mode_y = mode_y;

    *transform = (ID2D1BorderTransform *)&object->ID2D1TransformNode_iface;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_bounds_adjustment_transform_QueryInterface(
        ID2D1BoundsAdjustmentTransform *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1BoundsAdjustmentTransform)
            || IsEqualGUID(iid, &IID_ID2D1TransformNode)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        *out = iface;
        ID2D1BoundsAdjustmentTransform_AddRef(iface);
        return S_OK;
    }

    WARN("Unsupported interface %s.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_bounds_adjustment_transform_AddRef(
        ID2D1BoundsAdjustmentTransform *iface)
{
    struct d2d_transform *transform = impl_from_ID2D1BoundsAdjustmentTransform(iface);
    ULONG refcount = InterlockedIncrement(&transform->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_bounds_adjustment_transform_Release(
        ID2D1BoundsAdjustmentTransform *iface)
{
    struct d2d_transform *transform = impl_from_ID2D1BoundsAdjustmentTransform(iface);
    ULONG refcount = InterlockedDecrement(&transform->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
        free(transform);

    return refcount;
}

static UINT32 STDMETHODCALLTYPE d2d_bounds_adjustment_transform_GetInputCount(
        ID2D1BoundsAdjustmentTransform *iface)
{
    TRACE("iface %p.\n", iface);

    return 1;
}

static void STDMETHODCALLTYPE d2d_bounds_adjustment_transform_SetOutputBounds(
        ID2D1BoundsAdjustmentTransform *iface, const D2D1_RECT_L *bounds)
{
    struct d2d_transform *transform = impl_from_ID2D1BoundsAdjustmentTransform(iface);

    TRACE("iface %p.\n", iface);

    transform->bounds = *bounds;
}

static void STDMETHODCALLTYPE d2d_bounds_adjustment_transform_GetOutputBounds(
        ID2D1BoundsAdjustmentTransform *iface, D2D1_RECT_L *bounds)
{
    struct d2d_transform *transform = impl_from_ID2D1BoundsAdjustmentTransform(iface);

    TRACE("iface %p.\n", iface);

    *bounds = transform->bounds;
}

static const ID2D1BoundsAdjustmentTransformVtbl d2d_bounds_adjustment_transform_vtbl =
{
    d2d_bounds_adjustment_transform_QueryInterface,
    d2d_bounds_adjustment_transform_AddRef,
    d2d_bounds_adjustment_transform_Release,
    d2d_bounds_adjustment_transform_GetInputCount,
    d2d_bounds_adjustment_transform_SetOutputBounds,
    d2d_bounds_adjustment_transform_GetOutputBounds,
};

static HRESULT d2d_bounds_adjustment_transform_create(const D2D1_RECT_L *rect,
        ID2D1BoundsAdjustmentTransform **transform)
{
    struct d2d_transform *object;

    *transform = NULL;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    object->ID2D1TransformNode_iface.lpVtbl = (ID2D1TransformNodeVtbl *)&d2d_bounds_adjustment_transform_vtbl;
    object->refcount = 1;
    object->bounds = *rect;

    *transform = (ID2D1BoundsAdjustmentTransform *)&object->ID2D1TransformNode_iface;

    return S_OK;
}

static struct d2d_transform_node * d2d_transform_graph_get_node(const struct d2d_transform_graph *graph,
        ID2D1TransformNode *object)
{
    struct d2d_transform_node *node;

    LIST_FOR_EACH_ENTRY(node, &graph->nodes, struct d2d_transform_node, entry)
    {
        if (node->object == object)
            return node;
    }

    return NULL;
}

static HRESULT d2d_effect_render_info_create(struct d2d_render_info **obj);

static HRESULT d2d_effect_transform_graph_node_set_render_info(struct d2d_transform_node *node)
{
    ID2D1DrawTransform *draw_transform;
    IUnknown *object = NULL;
    HRESULT hr = S_OK;

    if (SUCCEEDED(ID2D1TransformNode_QueryInterface(node->object, &IID_ID2D1DrawTransform,
            (void **)&draw_transform)))
    {
        if (SUCCEEDED(hr = d2d_effect_render_info_create(&node->render_info)))
        {
            hr = ID2D1DrawTransform_SetDrawInfo(draw_transform, &node->render_info->ID2D1DrawInfo_iface);
            if (FAILED(hr))
                WARN("Failed to set draw info, hr %#lx.\n", hr);
        }
        ID2D1DrawTransform_Release(draw_transform);
    }
    else if (SUCCEEDED(ID2D1TransformNode_QueryInterface(node->object, &IID_ID2D1SourceTransform,
            (void **)&object)))
    {
        FIXME("Source transform nodes are not supported.\n");
        hr = E_NOTIMPL;
    }
    else if (SUCCEEDED(ID2D1TransformNode_QueryInterface(node->object, &IID_ID2D1ComputeTransform,
            (void **)&object)))
    {
        FIXME("Compute transform nodes are not supported.\n");
        hr = E_NOTIMPL;
    }

    if (object)
        IUnknown_Release(object);

    return hr;
}

static HRESULT d2d_transform_graph_add_node(struct d2d_transform_graph *graph,
        ID2D1TransformNode *object)
{
    struct d2d_transform_node *node;
    HRESULT hr;

    if (!(node = calloc(1, sizeof(*node))))
        return E_OUTOFMEMORY;
    node->input_count = ID2D1TransformNode_GetInputCount(object);
    if (!(node->inputs = calloc(node->input_count, sizeof(*node->inputs))))
    {
        free(node);
        return E_OUTOFMEMORY;
    }

    node->object = object;
    ID2D1TransformNode_AddRef(node->object);
    if (SUCCEEDED(hr = d2d_effect_transform_graph_node_set_render_info(node)))
    {
        list_add_tail(&graph->nodes, &node->entry);
    }
    else
    {
        ID2D1TransformNode_Release(node->object);
        free(node->inputs);
        free(node);
    }

    return hr;
}

static void d2d_transform_node_disconnect(struct d2d_transform_node *node)
{
    struct d2d_transform_node *output = node->output;
    unsigned int i;

    if (!output)
        return;

    for (i = 0; i < output->input_count; ++i)
    {
        if (output->inputs[i] == node)
        {
            output->inputs[i] = NULL;
            break;
        }
    }
}

static void d2d_transform_graph_delete_node(struct d2d_transform_graph *graph,
        struct d2d_transform_node *node)
{
    unsigned int i;

    list_remove(&node->entry);
    ID2D1TransformNode_Release(node->object);

    for (i = 0; i < graph->input_count; ++i)
    {
        if (graph->inputs[i].node == node)
            memset(&graph->inputs[i].node, 0, sizeof(graph->inputs[i].node));
    }

    if (graph->output == node)
        graph->output = NULL;

    if (node->render_info)
        ID2D1DrawInfo_Release(&node->render_info->ID2D1DrawInfo_iface);

    d2d_transform_node_disconnect(node);

    free(node->inputs);
    free(node);
}

static void d2d_transform_graph_clear(struct d2d_transform_graph *graph)
{
    struct d2d_transform_node *node, *node_next;

    LIST_FOR_EACH_ENTRY_SAFE(node, node_next, &graph->nodes, struct d2d_transform_node, entry)
    {
        d2d_transform_graph_delete_node(graph, node);
    }
    graph->passthrough = false;
}

static inline struct d2d_transform_graph *impl_from_ID2D1TransformGraph(ID2D1TransformGraph *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_transform_graph, ID2D1TransformGraph_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_transform_graph_QueryInterface(ID2D1TransformGraph *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1TransformGraph)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1TransformGraph_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_transform_graph_AddRef(ID2D1TransformGraph *iface)
{
    struct d2d_transform_graph *graph =impl_from_ID2D1TransformGraph(iface);
    ULONG refcount = InterlockedIncrement(&graph->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_transform_graph_Release(ID2D1TransformGraph *iface)
{
    struct d2d_transform_graph *graph = impl_from_ID2D1TransformGraph(iface);
    ULONG refcount = InterlockedDecrement(&graph->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        d2d_transform_graph_clear(graph);
        free(graph->inputs);
        free(graph);
    }

    return refcount;
}

static UINT32 STDMETHODCALLTYPE d2d_transform_graph_GetInputCount(ID2D1TransformGraph *iface)
{
    struct d2d_transform_graph *graph = impl_from_ID2D1TransformGraph(iface);

    TRACE("iface %p.\n", iface);

    return graph->input_count;
}

static HRESULT STDMETHODCALLTYPE d2d_transform_graph_SetSingleTransformNode(ID2D1TransformGraph *iface,
        ID2D1TransformNode *object)
{
    struct d2d_transform_graph *graph = impl_from_ID2D1TransformGraph(iface);
    struct d2d_transform_node *node;
    unsigned int i, input_count;
    HRESULT hr;

    TRACE("iface %p, object %p.\n", iface, object);

    d2d_transform_graph_clear(graph);
    if (FAILED(hr = d2d_transform_graph_add_node(graph, object)))
        return hr;

    node = d2d_transform_graph_get_node(graph, object);
    graph->output = node;

    input_count = ID2D1TransformNode_GetInputCount(object);
    if (graph->input_count != input_count)
        return E_INVALIDARG;

    for (i = 0; i < graph->input_count; ++i)
    {
        graph->inputs[i].node = node;
        graph->inputs[i].index = i;
    }

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_transform_graph_AddNode(ID2D1TransformGraph *iface,
        ID2D1TransformNode *object)
{
    struct d2d_transform_graph *graph = impl_from_ID2D1TransformGraph(iface);

    TRACE("iface %p, object %p.\n", iface, object);

    if (d2d_transform_graph_get_node(graph, object))
        return E_INVALIDARG;

    return d2d_transform_graph_add_node(graph, object);
}

static HRESULT STDMETHODCALLTYPE d2d_transform_graph_RemoveNode(ID2D1TransformGraph *iface,
        ID2D1TransformNode *object)
{
    struct d2d_transform_graph *graph = impl_from_ID2D1TransformGraph(iface);
    struct d2d_transform_node *node;

    TRACE("iface %p, object %p.\n", iface, object);

    if (!(node = d2d_transform_graph_get_node(graph, object)))
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    d2d_transform_graph_delete_node(graph, node);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_transform_graph_SetOutputNode(ID2D1TransformGraph *iface,
        ID2D1TransformNode *object)
{
    struct d2d_transform_graph *graph = impl_from_ID2D1TransformGraph(iface);
    struct d2d_transform_node *node;

    TRACE("iface %p, object %p.\n", iface, object);

    if (!(node = d2d_transform_graph_get_node(graph, object)))
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    graph->output = node;
    graph->passthrough = false;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_transform_graph_ConnectNode(ID2D1TransformGraph *iface,
        ID2D1TransformNode *from_node, ID2D1TransformNode *to_node, UINT32 index)
{
    struct d2d_transform_graph *graph = impl_from_ID2D1TransformGraph(iface);
    struct d2d_transform_node *from, *to;

    TRACE("iface %p, from_node %p, to_node %p, index %u.\n", iface, from_node, to_node, index);

    if (!(from = d2d_transform_graph_get_node(graph, from_node)))
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    if (!(to = d2d_transform_graph_get_node(graph, to_node)))
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    if (index >= to->input_count)
        return E_INVALIDARG;

    d2d_transform_node_disconnect(from);
    to->inputs[index] = from;
    from->output = to;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_transform_graph_ConnectToEffectInput(ID2D1TransformGraph *iface,
        UINT32 input_index, ID2D1TransformNode *object, UINT32 node_index)
{
    struct d2d_transform_graph *graph = impl_from_ID2D1TransformGraph(iface);
    struct d2d_transform_node *node;
    unsigned int count;

    TRACE("iface %p, input_index %u, object %p, node_index %u.\n", iface, input_index, object, node_index);

    if (!(node = d2d_transform_graph_get_node(graph, object)))
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    if (input_index >= graph->input_count)
        return E_INVALIDARG;

    count = ID2D1TransformNode_GetInputCount(object);
    if (node_index >= count)
        return E_INVALIDARG;

    graph->inputs[input_index].node = node;
    graph->inputs[input_index].index = node_index;
    graph->passthrough = false;

    return S_OK;
}

static void STDMETHODCALLTYPE d2d_transform_graph_Clear(ID2D1TransformGraph *iface)
{
    struct d2d_transform_graph *graph = impl_from_ID2D1TransformGraph(iface);

    TRACE("iface %p.\n", iface);

    d2d_transform_graph_clear(graph);
}

static HRESULT STDMETHODCALLTYPE d2d_transform_graph_SetPassthroughGraph(ID2D1TransformGraph *iface, UINT32 index)
{
    struct d2d_transform_graph *graph = impl_from_ID2D1TransformGraph(iface);

    TRACE("iface %p, index %u.\n", iface, index);

    if (index >= graph->input_count)
        return E_INVALIDARG;

    d2d_transform_graph_clear(graph);

    graph->passthrough = true;
    graph->passthrough_input = index;

    return S_OK;
}

static const ID2D1TransformGraphVtbl d2d_transform_graph_vtbl =
{
    d2d_transform_graph_QueryInterface,
    d2d_transform_graph_AddRef,
    d2d_transform_graph_Release,
    d2d_transform_graph_GetInputCount,
    d2d_transform_graph_SetSingleTransformNode,
    d2d_transform_graph_AddNode,
    d2d_transform_graph_RemoveNode,
    d2d_transform_graph_SetOutputNode,
    d2d_transform_graph_ConnectNode,
    d2d_transform_graph_ConnectToEffectInput,
    d2d_transform_graph_Clear,
    d2d_transform_graph_SetPassthroughGraph,
};

static HRESULT d2d_transform_graph_create(UINT32 input_count, struct d2d_transform_graph **graph)
{
    struct d2d_transform_graph *object;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    object->ID2D1TransformGraph_iface.lpVtbl = &d2d_transform_graph_vtbl;
    object->refcount = 1;
    list_init(&object->nodes);

    if (!(object->inputs = calloc(input_count, sizeof(*object->inputs))))
    {
        free(object);
        return E_OUTOFMEMORY;
    }
    object->input_count = input_count;

    *graph = object;

    return S_OK;
}

struct d2d_effect_impl
{
    ID2D1EffectImpl ID2D1EffectImpl_iface;
    LONG refcount;

    /* Followed by properties block, its size and format depends on particular effect. */
};

static inline struct d2d_effect_impl *impl_from_ID2D1EffectImpl(ID2D1EffectImpl *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_effect_impl, ID2D1EffectImpl_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_impl_QueryInterface(ID2D1EffectImpl *iface,
        REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1EffectImpl)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1EffectImpl_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_effect_impl_AddRef(ID2D1EffectImpl *iface)
{
    struct d2d_effect_impl *effect = impl_from_ID2D1EffectImpl(iface);
    return InterlockedIncrement(&effect->refcount);
}

static ULONG STDMETHODCALLTYPE d2d_effect_impl_Release(ID2D1EffectImpl *iface)
{
    struct d2d_effect_impl *effect = impl_from_ID2D1EffectImpl(iface);
    LONG refcount = InterlockedDecrement(&effect->refcount);

    if (!refcount)
        free(effect);

    return refcount;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_impl_Initialize(ID2D1EffectImpl *iface,
        ID2D1EffectContext *context, ID2D1TransformGraph *graph)
{
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_impl_PrepareForRender(ID2D1EffectImpl *iface, D2D1_CHANGE_TYPE type)
{
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_impl_SetGraph(ID2D1EffectImpl *iface, ID2D1TransformGraph *graph)
{
    return S_OK;
}

static const ID2D1EffectImplVtbl d2d_effect_impl_vtbl =
{
    d2d_effect_impl_QueryInterface,
    d2d_effect_impl_AddRef,
    d2d_effect_impl_Release,
    d2d_effect_impl_Initialize,
    d2d_effect_impl_PrepareForRender,
    d2d_effect_impl_SetGraph,
};

static HRESULT d2d_effect_create_impl(IUnknown **effect_impl, const void *props,
        size_t props_size)
{
    struct d2d_effect_impl *object;

    if (!(object = calloc(1, sizeof(*object) + props_size)))
        return E_OUTOFMEMORY;

    object->ID2D1EffectImpl_iface.lpVtbl = &d2d_effect_impl_vtbl;
    object->refcount = 1;
    if (props_size) memcpy(object + 1, props, props_size);

    *effect_impl = (IUnknown *)&object->ID2D1EffectImpl_iface;

    return S_OK;
}

static UINT32 effect_property_type_size(D2D1_PROPERTY_TYPE prop_type)
{
    static const UINT32 sizes[D2D1_PROPERTY_TYPE_MATRIX_5X4 + 1] =
    {
        [D2D1_PROPERTY_TYPE_BOOL]       = sizeof(BOOL),
        [D2D1_PROPERTY_TYPE_UINT32]     = sizeof(UINT32),
        [D2D1_PROPERTY_TYPE_INT32]      = sizeof(INT32),
        [D2D1_PROPERTY_TYPE_FLOAT]      = sizeof(float),
        [D2D1_PROPERTY_TYPE_VECTOR2]    = sizeof(D2D_VECTOR_2F),
        [D2D1_PROPERTY_TYPE_VECTOR3]    = sizeof(D2D_VECTOR_3F),
        [D2D1_PROPERTY_TYPE_VECTOR4]    = sizeof(D2D_VECTOR_4F),
        [D2D1_PROPERTY_TYPE_ENUM]       = sizeof(UINT32),
        [D2D1_PROPERTY_TYPE_MATRIX_3X2] = sizeof(D2D_MATRIX_3X2_F),
        [D2D1_PROPERTY_TYPE_MATRIX_4X3] = sizeof(D2D_MATRIX_4X3_F),
        [D2D1_PROPERTY_TYPE_MATRIX_4X4] = sizeof(D2D_MATRIX_4X4_F),
        [D2D1_PROPERTY_TYPE_MATRIX_5X4] = sizeof(D2D_MATRIX_5X4_F),
    };

    if (prop_type >= ARRAY_SIZE(sizes))
        return 0;

    return sizes[prop_type];
}

static HRESULT effect_impl_prop_get_helper(const void *prop_data, D2D1_PROPERTY_TYPE prop_type,
        BYTE *data, UINT32 data_size, UINT32 *actual_size)
{
    UINT32 size = effect_property_type_size(prop_type);

    if (actual_size)
        *actual_size = size;

    if (data && data_size)
    {
        if (data_size < size)
            return E_NOT_SUFFICIENT_BUFFER;
        memcpy(data, prop_data, size);
    }

    return S_OK;
}

static HRESULT effect_impl_prop_set_helper(void *prop_data, D2D1_PROPERTY_TYPE prop_type,
        const BYTE *data, UINT32 data_size)
{
    if (data_size != effect_property_type_size(prop_type))
        return E_INVALIDARG;

    memcpy(prop_data, data, data_size);
    return S_OK;
}

#define EFFECT_PROPERTY_SET(name, prop, type) \
    static HRESULT __stdcall name##_##prop##_set(IUnknown *iface, const BYTE *data, UINT32 data_size) \
    { \
        struct d2d_effect_impl *effect = impl_from_ID2D1EffectImpl((ID2D1EffectImpl *)iface); \
        struct name##_properties *props = (struct name##_properties *)(effect + 1); \
        return effect_impl_prop_set_helper(&props->prop, D2D1_PROPERTY_TYPE_##type, data, data_size); \
    } \

#define EFFECT_PROPERTY_GET(name, prop, type) \
    static HRESULT __stdcall name##_##prop##_get(const IUnknown *iface, BYTE *data, \
            UINT32 data_size, UINT32 *actual_size) \
    { \
        struct d2d_effect_impl *effect = impl_from_ID2D1EffectImpl((ID2D1EffectImpl *)iface); \
        struct name##_properties *props = (struct name##_properties *)(effect + 1); \
        return effect_impl_prop_get_helper(&props->prop, D2D1_PROPERTY_TYPE_##type, data, data_size, actual_size); \
    } \

#define EFFECT_PROPERTY_RW(name, prop, type) \
    EFFECT_PROPERTY_SET(name, prop, type) \
    EFFECT_PROPERTY_GET(name, prop, type)

#define BINDING_RW(name, prop) name##_##prop##_set, name##_##prop##_get

static const WCHAR _2d_affine_transform_description[] =
L"<?xml version='1.0'?>                                                      \
  <Effect>                                                                   \
    <Property name='DisplayName' type='string' value='2D Affine Transform'/> \
    <Property name='Author'      type='string' value='The Wine Project'/>    \
    <Property name='Category'    type='string' value='Stub'/>                \
    <Property name='Description' type='string' value='2D Affine Transform'/> \
    <Inputs>                                                                 \
      <Input name='Source'/>                                                 \
    </Inputs>                                                                \
    <Property name='InterpolationMode' type='enum' />                        \
    <Property name='BorderMode' type='enum' />                               \
    <Property name='TransformMatrix' type='matrix3x2' />                     \
    <Property name='Sharpness' type='float' />                               \
  </Effect>";

struct _2d_affine_transform_properties
{
    D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE interpolation_mode;
    D2D1_BORDER_MODE border_mode;
    D2D1_MATRIX_3X2_F transform_matrix;
    float sharpness;
};

EFFECT_PROPERTY_RW(_2d_affine_transform, interpolation_mode, ENUM)
EFFECT_PROPERTY_RW(_2d_affine_transform, border_mode, ENUM)
EFFECT_PROPERTY_RW(_2d_affine_transform, transform_matrix, MATRIX_3X2)
EFFECT_PROPERTY_RW(_2d_affine_transform, sharpness, FLOAT)

static const D2D1_PROPERTY_BINDING _2d_affine_transform_bindings[] =
{
    { L"InterpolationMode", BINDING_RW(_2d_affine_transform, interpolation_mode) },
    { L"BorderMode", BINDING_RW(_2d_affine_transform, border_mode) },
    { L"TransformMatrix", BINDING_RW(_2d_affine_transform, transform_matrix) },
    { L"Sharpness", BINDING_RW(_2d_affine_transform, sharpness) },
};

static HRESULT __stdcall _2d_affine_transform_factory(IUnknown **effect)
{
    static const struct _2d_affine_transform_properties properties =
    {
        .interpolation_mode = D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_LINEAR,
        .border_mode = D2D1_BORDER_MODE_SOFT,
        .transform_matrix = { ._11 = 1.0f, ._22 = 1.0f },
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR _3d_perspective_transform_description[] =
L"<?xml version='1.0'?>                                                           \
  <Effect>                                                                        \
    <Property name='DisplayName' type='string' value='3D Perspective Transform'/> \
    <Property name='Author'      type='string' value='The Wine Project'/>         \
    <Property name='Category'    type='string' value='Stub'/>                     \
    <Property name='Description' type='string' value='3D Perspective Transform'/> \
    <Inputs>                                                                      \
      <Input name='Source'/>                                                      \
    </Inputs>                                                                     \
    <Property name='InterpolationMode' type='enum' />                             \
    <Property name='BorderMode' type='enum' />                                    \
    <Property name='Depth' type='float' />                                        \
    <Property name='PerspectiveOrigin' type='vector2' />                          \
    <Property name='LocalOffset' type='vector3' />                                \
    <Property name='GlobalOffset' type='vector3' />                               \
    <Property name='RotationOrigin' type='vector3' />                             \
    <Property name='Rotation' type='vector3' />                                   \
  </Effect>";

struct _3d_perspective_transform_properties
{
    D2D1_3DPERSPECTIVETRANSFORM_INTERPOLATION_MODE interpolation_mode;
    D2D1_BORDER_MODE border_mode;
    float depth;
    D2D1_VECTOR_2F perspective_origin;
    D2D1_VECTOR_3F local_offset;
    D2D1_VECTOR_3F global_offset;
    D2D1_VECTOR_3F rotation_origin;
    D2D1_VECTOR_3F rotation;
};

EFFECT_PROPERTY_RW(_3d_perspective_transform, interpolation_mode, ENUM)
EFFECT_PROPERTY_RW(_3d_perspective_transform, border_mode, ENUM)
EFFECT_PROPERTY_RW(_3d_perspective_transform, depth, FLOAT)
EFFECT_PROPERTY_RW(_3d_perspective_transform, perspective_origin, VECTOR2)
EFFECT_PROPERTY_RW(_3d_perspective_transform, local_offset, VECTOR3)
EFFECT_PROPERTY_RW(_3d_perspective_transform, global_offset, VECTOR3)
EFFECT_PROPERTY_RW(_3d_perspective_transform, rotation_origin, VECTOR3)
EFFECT_PROPERTY_RW(_3d_perspective_transform, rotation, VECTOR3)

static const D2D1_PROPERTY_BINDING _3d_perspective_transform_bindings[] =
{
    { L"InterpolationMode", BINDING_RW(_3d_perspective_transform, interpolation_mode) },
    { L"BorderMode", BINDING_RW(_3d_perspective_transform, border_mode) },
    { L"Depth", BINDING_RW(_3d_perspective_transform, depth) },
    { L"PerspectiveOrigin", BINDING_RW(_3d_perspective_transform, perspective_origin) },
    { L"LocalOffset", BINDING_RW(_3d_perspective_transform, local_offset) },
    { L"GlobalOffset", BINDING_RW(_3d_perspective_transform, global_offset) },
    { L"RotationOrigin", BINDING_RW(_3d_perspective_transform, rotation_origin) },
    { L"Rotation", BINDING_RW(_3d_perspective_transform, rotation) },
};

static HRESULT __stdcall _3d_perspective_transform_factory(IUnknown **effect)
{
    static const struct _3d_perspective_transform_properties properties =
    {
        .interpolation_mode = D2D1_3DPERSPECTIVETRANSFORM_INTERPOLATION_MODE_LINEAR,
        .border_mode = D2D1_BORDER_MODE_SOFT,
        .depth = 1000.0f,
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR composite_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Composite'/>        \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Composite'/>        \
    <Inputs minimum='1' maximum='0xffffffff' >                            \
      <Input name='Source1'/>                                             \
      <Input name='Source2'/>                                             \
    </Inputs>                                                             \
    <Property name='Mode' type='enum' />                                  \
  </Effect>";

struct composite_properties
{
    D2D1_COMPOSITE_MODE mode;
};

EFFECT_PROPERTY_RW(composite, mode, ENUM)

static const D2D1_PROPERTY_BINDING composite_bindings[] =
{
    { L"Mode", BINDING_RW(composite, mode) },
};

static HRESULT __stdcall composite_factory(IUnknown **effect)
{
    static const struct composite_properties properties =
    {
        .mode = D2D1_COMPOSITE_MODE_SOURCE_OVER,
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR crop_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Crop'/>             \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Crop'/>             \
    <Inputs >                                                             \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
    <Property name='Rect' type='vector4' />                               \
    <Property name='BorderMode' type='enum' />                            \
  </Effect>";

struct crop_properties
{
    D2D1_VECTOR_4F rect;
    D2D1_BORDER_MODE border_mode;
};

EFFECT_PROPERTY_RW(crop, rect, VECTOR4)
EFFECT_PROPERTY_RW(crop, border_mode, ENUM)

static const D2D1_PROPERTY_BINDING crop_bindings[] =
{
    { L"Rect", BINDING_RW(crop, rect) },
    { L"BorderMode", BINDING_RW(crop, border_mode) },
};

static HRESULT __stdcall crop_factory(IUnknown **effect)
{
    static const struct crop_properties properties =
    {
        .rect = { -INFINITY, -INFINITY, INFINITY, INFINITY },
        .border_mode = D2D1_BORDER_MODE_SOFT,
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR shadow_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Shadow'/>           \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Shadow'/>           \
    <Inputs >                                                             \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
    <Property name='BlurStandardDeviation' type='float' />                \
    <Property name='Color' type='vector4' />                              \
    <Property name='Optimization' type='enum' />                          \
  </Effect>";

struct shadow_properties
{
    float blur_standard_deviation;
    D2D_VECTOR_4F color;
    D2D1_SHADOW_OPTIMIZATION optimization;
};

EFFECT_PROPERTY_RW(shadow, blur_standard_deviation, FLOAT)
EFFECT_PROPERTY_RW(shadow, color, VECTOR4)
EFFECT_PROPERTY_RW(shadow, optimization, ENUM)

static const D2D1_PROPERTY_BINDING shadow_bindings[] =
{
    { L"BlurStandardDeviation", BINDING_RW(shadow, blur_standard_deviation) },
    { L"Color", BINDING_RW(shadow, color) },
    { L"Optimization", BINDING_RW(shadow, optimization) },
};

static HRESULT __stdcall shadow_factory(IUnknown **effect)
{
    static const struct shadow_properties properties =
    {
        .blur_standard_deviation = 3.0f,
        .color = { 0.0f, 0.0f, 0.0f, 1.0f },
        .optimization = D2D1_SHADOW_OPTIMIZATION_BALANCED,
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR grayscale_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Grayscale'/>        \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Grayscale'/>        \
    <Inputs >                                                             \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
  </Effect>";

static HRESULT __stdcall grayscale_factory(IUnknown **effect)
{
    return d2d_effect_create_impl(effect, NULL, 0);
}

static const WCHAR color_matrix_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Color Matrix'/>     \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Color Matrix'/>     \
    <Inputs >                                                             \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
    <Property name='ColorMatrix' type='matrix5x4' />                      \
    <Property name='AlphaMode' type='enum' />                             \
    <Property name='ClampOutput' type='bool' />                           \
  </Effect>";

struct color_matrix_properties
{
    D2D1_MATRIX_5X4_F color_matrix;
    D2D1_COLORMATRIX_ALPHA_MODE alpha_mode;
    BOOL clamp_output;
};

EFFECT_PROPERTY_RW(color_matrix, color_matrix, MATRIX_5X4)
EFFECT_PROPERTY_RW(color_matrix, alpha_mode, ENUM)
EFFECT_PROPERTY_RW(color_matrix, clamp_output, BOOL)

static const D2D1_PROPERTY_BINDING color_matrix_bindings[] =
{
    { L"ColorMatrix", BINDING_RW(color_matrix, color_matrix) },
    { L"AlphaMode", BINDING_RW(color_matrix, alpha_mode) },
    { L"ClampOutput", BINDING_RW(color_matrix, clamp_output) },
};

static HRESULT __stdcall color_matrix_factory(IUnknown **effect)
{
    static const struct color_matrix_properties properties =
    {
        .color_matrix = { ._11 = 1.0f, ._22 = 1.0f, ._33 = 1.0f, ._44 = 1.0f },
        .alpha_mode = D2D1_COLORMATRIX_ALPHA_MODE_PREMULTIPLIED,
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR flood_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Flood'/>            \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Flood'/>            \
    <Inputs minimum='0' maximum='0' >                                     \
    </Inputs>                                                             \
    <Property name='Color' type='vector4' />                              \
  </Effect>";

struct flood_properties
{
    D2D_VECTOR_4F color;
};

EFFECT_PROPERTY_RW(flood, color, VECTOR4)

static const D2D1_PROPERTY_BINDING flood_bindings[] =
{
    { L"Color", BINDING_RW(flood, color) },
};

static HRESULT __stdcall flood_factory(IUnknown **effect)
{
    static const struct flood_properties properties =
    {
        .color = {0.0f, 0.0f, 0.0f, 1.0f},
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR gaussian_blur_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Gaussian Blur'/>    \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Gaussian Blur'/>    \
    <Inputs>                                                              \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
    <Property name='StandardDeviation' type='float' />                    \
    <Property name='Optimization' type='enum' />                          \
    <Property name='BorderMode' type='enum' />                            \
  </Effect>";

struct gaussian_blur_properties
{
    float standard_deviation;
    D2D1_GAUSSIANBLUR_OPTIMIZATION optimization;
    D2D1_BORDER_MODE border_mode;
};

EFFECT_PROPERTY_RW(gaussian_blur, standard_deviation, FLOAT)
EFFECT_PROPERTY_RW(gaussian_blur, optimization, ENUM)
EFFECT_PROPERTY_RW(gaussian_blur, border_mode, ENUM)

static const D2D1_PROPERTY_BINDING gaussian_blur_bindings[] =
{
    { L"StandardDeviation", BINDING_RW(gaussian_blur, standard_deviation) },
    { L"Optimization", BINDING_RW(gaussian_blur, optimization) },
    { L"BorderMode", BINDING_RW(gaussian_blur, border_mode) },
};

static HRESULT __stdcall gaussian_blur_factory(IUnknown **effect)
{
    static const struct gaussian_blur_properties properties =
    {
        .standard_deviation = 3.0f,
        .optimization = D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED,
        .border_mode = D2D1_BORDER_MODE_SOFT,
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR point_specular_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Point Specular'/>   \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Point Specular'/>   \
    <Inputs>                                                              \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
    <Property name='LightPosition' type='vector3' />                      \
    <Property name='SpecularExponent' type='float' />                     \
    <Property name='SpecularConstant' type='float' />                     \
    <Property name='SurfaceScale' type='float' />                         \
    <Property name='Color' type='vector3' />                              \
    <Property name='KernelUnitLength' type='vector2' />                   \
    <Property name='ScaleMode' type='enum' />                             \
  </Effect>";

struct point_specular_properties
{
    D2D_VECTOR_3F light_position;
    float specular_exponent;
    float specular_constant;
    float surface_scale;
    D2D_VECTOR_3F color;
    D2D_VECTOR_2F kernel_unit_length;
    D2D1_POINTSPECULAR_SCALE_MODE scale_mode;
};

EFFECT_PROPERTY_RW(point_specular, light_position, VECTOR3)
EFFECT_PROPERTY_RW(point_specular, specular_exponent, FLOAT)
EFFECT_PROPERTY_RW(point_specular, specular_constant, FLOAT)
EFFECT_PROPERTY_RW(point_specular, surface_scale, FLOAT)
EFFECT_PROPERTY_RW(point_specular, color, VECTOR3)
EFFECT_PROPERTY_RW(point_specular, kernel_unit_length, VECTOR2)
EFFECT_PROPERTY_RW(point_specular, scale_mode, ENUM)

static const D2D1_PROPERTY_BINDING point_specular_bindings[] =
{
    { L"LightPosition", BINDING_RW(point_specular, light_position) },
    { L"SpecularExponent", BINDING_RW(point_specular, specular_exponent) },
    { L"SpecularConstant", BINDING_RW(point_specular, specular_constant) },
    { L"SurfaceScale", BINDING_RW(point_specular, surface_scale) },
    { L"Color", BINDING_RW(point_specular, color) },
    { L"KernelUnitLength", BINDING_RW(point_specular, kernel_unit_length) },
    { L"ScaleMode", BINDING_RW(point_specular, scale_mode) },
};

static HRESULT __stdcall point_specular_factory(IUnknown **effect)
{
    static const struct point_specular_properties properties =
    {
        .specular_exponent = 1.0f,
        .specular_constant = 1.0f,
        .surface_scale = 1.0f,
        .color = { 1.0f, 1.0f, 1.0f },
        .kernel_unit_length = { 1.0f, 1.0f },
        .scale_mode = D2D1_POINTSPECULAR_SCALE_MODE_LINEAR,
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR arithmetic_composite_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Arithmetic Composite'/> \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Arithmetic Composite'/> \
    <Inputs minimum='2' maximum='2' >                                     \
      <Input name='Source1'/>                                             \
      <Input name='Source2'/>                                             \
    </Inputs>                                                             \
    <Property name='Coefficients' type='vector4' />                       \
    <Property name='ClampOutput' type='bool' />                           \
  </Effect>";

struct arithmetic_composite_properties
{
    D2D_VECTOR_4F coefficients;
    BOOL clamp_output;
};

EFFECT_PROPERTY_RW(arithmetic_composite, coefficients, VECTOR4)
EFFECT_PROPERTY_RW(arithmetic_composite, clamp_output, BOOL)

static const D2D1_PROPERTY_BINDING arithmetic_composite_bindings[] =
{
    { L"Coefficients", BINDING_RW(arithmetic_composite, coefficients) },
    { L"ClampOutput", BINDING_RW(arithmetic_composite, clamp_output) },
};

static HRESULT __stdcall arithmetic_composite_factory(IUnknown **effect)
{
    static const struct arithmetic_composite_properties properties =
    {
        .coefficients = { 1.0f, 0.0f, 0.0f, 0.0f },
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR blend_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Blend'/>            \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Blend'/>            \
    <Inputs minimum='2' maximum='2' >                                     \
      <Input name='Source1'/>                                             \
      <Input name='Source2'/>                                             \
    </Inputs>                                                             \
    <Property name='Mode' type='enum' />                                  \
  </Effect>";

struct blend_properties
{
    D2D1_BLEND_MODE mode;
};

EFFECT_PROPERTY_RW(blend, mode, ENUM)

static const D2D1_PROPERTY_BINDING blend_bindings[] =
{
    { L"Mode", BINDING_RW(blend, mode) },
};

static HRESULT __stdcall blend_factory(IUnknown **effect)
{
    static const struct blend_properties properties = {};
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR brightness_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Brightness'/>       \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Brightness'/>       \
    <Inputs>                                                              \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
    <Property name='WhitePoint' type='vector2' />                         \
    <Property name='BlackPoint' type='vector2' />                         \
  </Effect>";

struct brightness_properties
{
    D2D_VECTOR_2F white_point;
    D2D_VECTOR_2F black_point;
};

EFFECT_PROPERTY_RW(brightness, white_point, VECTOR2)
EFFECT_PROPERTY_RW(brightness, black_point, VECTOR2)

static const D2D1_PROPERTY_BINDING brightness_bindings[] =
{
    { L"WhitePoint", BINDING_RW(brightness, white_point) },
    { L"BlackPoint", BINDING_RW(brightness, black_point) },
};

static HRESULT __stdcall brightness_factory(IUnknown **effect)
{
    static const struct brightness_properties properties =
    {
        .white_point = { 1.0f, 1.0f },
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR directional_blur_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Directional Blur'/> \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Directional Blur'/> \
    <Inputs>                                                              \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
    <Property name='StandardDeviation' type='float' />                    \
    <Property name='Angle' type='float' />                                \
    <Property name='Optimization' type='enum' />                          \
    <Property name='BorderMode' type='enum' />                            \
  </Effect>";

struct directional_blur_properties
{
    float standard_deviation;
    float angle;
    D2D1_DIRECTIONALBLUR_OPTIMIZATION optimization;
    D2D1_BORDER_MODE border_mode;
};

EFFECT_PROPERTY_RW(directional_blur, standard_deviation, FLOAT)
EFFECT_PROPERTY_RW(directional_blur, angle, FLOAT)
EFFECT_PROPERTY_RW(directional_blur, optimization, ENUM)
EFFECT_PROPERTY_RW(directional_blur, border_mode, ENUM)

static const D2D1_PROPERTY_BINDING directional_blur_bindings[] =
{
    { L"StandardDeviation", BINDING_RW(directional_blur, standard_deviation) },
    { L"Angle", BINDING_RW(directional_blur, angle) },
    { L"Optimization", BINDING_RW(directional_blur, optimization) },
    { L"BorderMode", BINDING_RW(directional_blur, border_mode) },
};

static HRESULT __stdcall directional_blur_factory(IUnknown **effect)
{
    static const struct directional_blur_properties properties =
    {
        .standard_deviation = 3.0f,
        .optimization = D2D1_DIRECTIONALBLUR_OPTIMIZATION_BALANCED,
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR hue_rotation_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Hue Rotation'/>     \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Hue Rotation'/>     \
    <Inputs>                                                              \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
    <Property name='Angle' type='float' />                                \
  </Effect>";

struct hue_rotation_properties
{
    float angle;
};

EFFECT_PROPERTY_RW(hue_rotation, angle, FLOAT)

static const D2D1_PROPERTY_BINDING hue_rotation_bindings[] =
{
    { L"Angle", BINDING_RW(hue_rotation, angle) },
};

static HRESULT __stdcall hue_rotation_factory(IUnknown **effect)
{
    static const struct hue_rotation_properties properties = {};
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR saturation_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Saturation'/>       \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Saturation'/>       \
    <Inputs>                                                              \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
    <Property name='Saturation' type='float' />                           \
  </Effect>";

struct saturation_properties
{
    float saturation;
};

EFFECT_PROPERTY_RW(saturation, saturation, FLOAT)

static const D2D1_PROPERTY_BINDING saturation_bindings[] =
{
    { L"Saturation", BINDING_RW(saturation, saturation) },
};

static HRESULT __stdcall saturation_factory(IUnknown **effect)
{
    static const struct saturation_properties properties =
    {
        .saturation = 0.5f,
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR scale_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Scale'/>            \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Scale'/>            \
    <Inputs>                                                              \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
    <Property name='Scale' type='vector2' />                              \
    <Property name='CenterPoint' type='vector2' />                        \
    <Property name='InterpolationMode' type='enum' />                     \
    <Property name='BorderMode' type='enum' />                            \
    <Property name='Sharpness' type='float' />                            \
  </Effect>";

struct scale_properties
{
    D2D_VECTOR_2F scale;
    D2D_VECTOR_2F center_point;
    D2D1_BORDER_MODE border_mode;
    float sharpness;
    D2D1_SCALE_INTERPOLATION_MODE interpolation_mode;
};

EFFECT_PROPERTY_RW(scale, scale, VECTOR2)
EFFECT_PROPERTY_RW(scale, center_point, VECTOR2)
EFFECT_PROPERTY_RW(scale, border_mode, ENUM)
EFFECT_PROPERTY_RW(scale, sharpness, FLOAT)
EFFECT_PROPERTY_RW(scale, interpolation_mode, ENUM)

static const D2D1_PROPERTY_BINDING scale_bindings[] =
{
    { L"Scale", BINDING_RW(scale, scale) },
    { L"CenterPoint", BINDING_RW(scale, center_point) },
    { L"BorderMode", BINDING_RW(scale, border_mode) },
    { L"Sharpness", BINDING_RW(scale, sharpness) },
    { L"InterpolationMode", BINDING_RW(scale, interpolation_mode) },
};

static HRESULT __stdcall scale_factory(IUnknown **effect)
{
    static const struct scale_properties properties =
    {
        .scale = { 1.0f, 1.0f },
        .border_mode = D2D1_BORDER_MODE_SOFT,
        .interpolation_mode = D2D1_SCALE_INTERPOLATION_MODE_LINEAR,
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR premultiply_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Premultiply'/>      \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Premultiply'/>      \
    <Inputs >                                                             \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
  </Effect>";

static HRESULT __stdcall premultiply_factory(IUnknown **effect)
{
    return d2d_effect_create_impl(effect, NULL, 0);
}

static const WCHAR _3d_transform_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='3D Transform'/>     \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='3D Transform'/>     \
    <Inputs>                                                              \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
    <Property name='InterpolationMode' type='enum' />                     \
    <Property name='BorderMode' type='enum' />                            \
    <Property name='TransformMatrix' type='matrix4x4' />                  \
  </Effect>";

struct _3d_transform_properties
{
    D2D1_3DTRANSFORM_INTERPOLATION_MODE interpolation_mode;
    D2D1_BORDER_MODE border_mode;
    D2D_MATRIX_4X4_F transform_matrix;
};

EFFECT_PROPERTY_RW(_3d_transform, interpolation_mode, ENUM)
EFFECT_PROPERTY_RW(_3d_transform, border_mode, ENUM)
EFFECT_PROPERTY_RW(_3d_transform, transform_matrix, MATRIX_4X4)

static const D2D1_PROPERTY_BINDING _3d_transform_bindings[] =
{
    { L"InterpolationMode", BINDING_RW(_3d_transform, interpolation_mode) },
    { L"BorderMode", BINDING_RW(_3d_transform, border_mode) },
    { L"TransformMatrix", BINDING_RW(_3d_transform, transform_matrix) },
};

static HRESULT __stdcall _3d_transform_factory(IUnknown **effect)
{
    static const struct _3d_transform_properties properties =
    {
        .interpolation_mode = D2D1_3DTRANSFORM_INTERPOLATION_MODE_LINEAR,
        .border_mode = D2D1_BORDER_MODE_SOFT,
        .transform_matrix = { ._11 = 1.0f, ._22 = 1.0f, ._33 = 1.0f, ._44 = 1.0f },
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR color_management_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Color Management'/> \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Color Management'/> \
    <Inputs>                                                              \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
    <Property name='SourceColorContext' type='iunknown' />                \
    <Property name='SourceRenderingIntent' type='enum' />                 \
    <Property name='DestinationColorContext' type='iunknown' />           \
    <Property name='DestinationRenderingIntent' type='enum' />            \
    <Property name='AlphaMode' type='enum' />                             \
    <Property name='Quality' type='enum' />                               \
  </Effect>";

struct color_management_properties
{
    ID2D1ColorContext *source_color_context;
    D2D1_COLORMANAGEMENT_RENDERING_INTENT source_rendering_intent;
    ID2D1ColorContext *destination_color_context;
    D2D1_COLORMANAGEMENT_RENDERING_INTENT destination_rendering_intent;
    D2D1_COLORMANAGEMENT_ALPHA_MODE alpha_mode;
    D2D1_COLORMANAGEMENT_QUALITY quality;
};

EFFECT_PROPERTY_RW(color_management, source_rendering_intent, ENUM)
EFFECT_PROPERTY_RW(color_management, destination_rendering_intent, ENUM)
EFFECT_PROPERTY_RW(color_management, alpha_mode, ENUM)
EFFECT_PROPERTY_RW(color_management, quality, ENUM)

static const D2D1_PROPERTY_BINDING color_management_bindings[] =
{
    { L"SourceRenderingIntent", BINDING_RW(color_management, source_rendering_intent) },
    { L"DestinationRenderingIntent", BINDING_RW(color_management, destination_rendering_intent) },
    { L"AlphaMode", BINDING_RW(color_management, alpha_mode) },
    { L"Quality", BINDING_RW(color_management, quality) },
};

static HRESULT __stdcall color_management_factory(IUnknown **effect)
{
    static const struct color_management_properties properties =
    {
        .source_rendering_intent = D2D1_COLORMANAGEMENT_RENDERING_INTENT_PERCEPTUAL,
        .destination_rendering_intent = D2D1_COLORMANAGEMENT_RENDERING_INTENT_PERCEPTUAL,
        .alpha_mode = D2D1_COLORMANAGEMENT_ALPHA_MODE_PREMULTIPLIED,
        .quality = D2D1_COLORMANAGEMENT_QUALITY_NORMAL,
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR atlas_description[] =
L"<?xml version='1.0'?>                                         \
  <Effect>                                                      \
    <Property name='DisplayName' type='string' value='Atlas'/>  \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>   \
    <Property name='Description' type='string' value='Atlas'/>  \
    <Inputs>                                                    \
      <Input name='Source'/>                                    \
    </Inputs>                                                   \
    <Property name='InputRect' type='vector4' />                \
    <Property name='InputPaddingRect' type='vector4' />         \
  </Effect>";

struct atlas_properties
{
    D2D1_VECTOR_4F input_rect;
    D2D1_VECTOR_4F input_padding_rect;
};

EFFECT_PROPERTY_RW(atlas, input_rect, VECTOR4)
EFFECT_PROPERTY_RW(atlas, input_padding_rect, VECTOR4)

static const D2D1_PROPERTY_BINDING atlas_bindings[] =
{
    { L"InputRect", BINDING_RW(atlas, input_rect) },
    { L"InputPaddingRect", BINDING_RW(atlas, input_padding_rect) },
};

static HRESULT __stdcall atlas_factory(IUnknown **effect)
{
    static const struct atlas_properties properties =
    {
        .input_rect = { 0.0f, 0.0f, INFINITY, INFINITY },
        .input_padding_rect = { 0.0f, 0.0f, INFINITY, INFINITY },
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR tile_description[] =
L"<?xml version='1.0'?>                                         \
  <Effect>                                                      \
    <Property name='DisplayName' type='string' value='Tile'/>   \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>   \
    <Property name='Description' type='string' value='Tile'/>   \
    <Inputs>                                                    \
      <Input name='Source'/>                                    \
    </Inputs>                                                   \
    <Property name='Rect' type='vector4' />                     \
  </Effect>";

struct tile_properties
{
    D2D1_VECTOR_4F rect;
};

EFFECT_PROPERTY_RW(tile, rect, VECTOR4)

static const D2D1_PROPERTY_BINDING tile_bindings[] =
{
    { L"Rect", BINDING_RW(tile, rect) },
};

static HRESULT __stdcall tile_factory(IUnknown **effect)
{
    static const struct tile_properties properties =
    {
        .rect = { 0.0f, 0.0f, 100.0f, 100.0f },
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

static const WCHAR border_description[] =
L"<?xml version='1.0'?>                                                   \
  <Effect>                                                                \
    <Property name='DisplayName' type='string' value='Border'/>           \
    <Property name='Author'      type='string' value='The Wine Project'/> \
    <Property name='Category'    type='string' value='Stub'/>             \
    <Property name='Description' type='string' value='Border'/>           \
    <Inputs>                                                              \
      <Input name='Source'/>                                              \
    </Inputs>                                                             \
    <Property name='EdgeModeX' type='enum' />                             \
    <Property name='EdgeModeY' type='enum' />                             \
  </Effect>";

struct border_properties
{
    D2D1_BORDER_EDGE_MODE mode_x;
    D2D1_BORDER_EDGE_MODE mode_y;
};

EFFECT_PROPERTY_RW(border, mode_x, ENUM)
EFFECT_PROPERTY_RW(border, mode_y, ENUM)

static const D2D1_PROPERTY_BINDING border_bindings[] =
{
    { L"EdgeModeX", BINDING_RW(border, mode_x) },
    { L"EdgeModeY", BINDING_RW(border, mode_y) },
};

static HRESULT __stdcall border_factory(IUnknown **effect)
{
    static const struct border_properties properties =
    {
        .mode_x = D2D1_BORDER_EDGE_MODE_CLAMP,
        .mode_y = D2D1_BORDER_EDGE_MODE_CLAMP,
    };
    return d2d_effect_create_impl(effect, &properties, sizeof(properties));
}

void d2d_effects_init_builtins(struct d2d_factory *factory)
{
    static const struct builtin_description
    {
        const CLSID *clsid;
        const WCHAR *description;
        PD2D1_EFFECT_FACTORY factory;
        const D2D1_PROPERTY_BINDING *bindings;
        UINT32 binding_count;
    }
    builtin_effects[] =
    {
#define X(name) name##_description, name##_factory
#define X2(name) name##_description, name##_factory, name##_bindings, ARRAY_SIZE(name##_bindings)
        { &CLSID_D2D12DAffineTransform, X2(_2d_affine_transform) },
        { &CLSID_D2D13DPerspectiveTransform, X2(_3d_perspective_transform) },
        { &CLSID_D2D1Composite, X2(composite) },
        { &CLSID_D2D1Crop, X2(crop) },
        { &CLSID_D2D1Shadow, X2(shadow) },
        { &CLSID_D2D1Grayscale, X(grayscale) },
        { &CLSID_D2D1ColorMatrix, X2(color_matrix) },
        { &CLSID_D2D1Flood, X2(flood) },
        { &CLSID_D2D1GaussianBlur, X2(gaussian_blur) },
        { &CLSID_D2D1PointSpecular, X2(point_specular) },
        { &CLSID_D2D1ArithmeticComposite, X2(arithmetic_composite) },
        { &CLSID_D2D1Blend, X2(blend) },
        { &CLSID_D2D1Brightness, X2(brightness) },
        { &CLSID_D2D1DirectionalBlur, X2(directional_blur) },
        { &CLSID_D2D1HueRotation, X2(hue_rotation) },
        { &CLSID_D2D1Saturation, X2(saturation) },
        { &CLSID_D2D1Scale, X2(scale) },
        { &CLSID_D2D1Premultiply, X(premultiply) },
        { &CLSID_D2D13DTransform, X2(_3d_transform) },
        { &CLSID_D2D1ColorManagement, X2(color_management) },
        { &CLSID_D2D1Atlas, X2(atlas) },
        { &CLSID_D2D1Tile, X2(tile) },
        { &CLSID_D2D1Border, X2(border) },
#undef X2
#undef X
    };
    unsigned int i;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(builtin_effects); ++i)
    {
        const struct builtin_description *desc = &builtin_effects[i];

        if (FAILED(hr = d2d_factory_register_builtin_effect(factory, desc->clsid, desc->description,
                desc->bindings, desc->binding_count, desc->factory)))
        {
            WARN("Failed to register the effect %s, hr %#lx.\n", wine_dbgstr_guid(desc->clsid), hr);
        }
    }
}

/* Same syntax is used for value and default values. */
static HRESULT d2d_effect_parse_float_array(D2D1_PROPERTY_TYPE type, const WCHAR *value,
        float *vec)
{
    unsigned int i, num_components;
    WCHAR *end_ptr;

    /* Type values are sequential. */
    switch (type)
    {
        case D2D1_PROPERTY_TYPE_VECTOR2:
        case D2D1_PROPERTY_TYPE_VECTOR3:
        case D2D1_PROPERTY_TYPE_VECTOR4:
            num_components = (type - D2D1_PROPERTY_TYPE_VECTOR2) + 2;
            break;
        case D2D1_PROPERTY_TYPE_MATRIX_3X2:
            num_components = 6;
            break;
        case D2D1_PROPERTY_TYPE_MATRIX_4X3:
        case D2D1_PROPERTY_TYPE_MATRIX_4X4:
        case D2D1_PROPERTY_TYPE_MATRIX_5X4:
            num_components = (type - D2D1_PROPERTY_TYPE_MATRIX_4X3) * 4 + 12;
            break;
        default:
            return E_UNEXPECTED;
    }

    if (*(value++) != '(') return E_INVALIDARG;

    for (i = 0; i < num_components; ++i)
    {
        vec[i] = wcstof(value, &end_ptr);
        if (value == end_ptr) return E_INVALIDARG;
        value = end_ptr;

        /* Trailing characters after last component are ignored. */
        if (i == num_components - 1) continue;
        if (*(value++) != ',') return E_INVALIDARG;
    }

    return S_OK;
}

static HRESULT d2d_effect_properties_internal_add(struct d2d_effect_properties *props,
        const WCHAR *name, UINT32 index, BOOL subprop, D2D1_PROPERTY_TYPE type, const WCHAR *value)
{
    static const UINT32 sizes[] =
    {
        [D2D1_PROPERTY_TYPE_UNKNOWN]       = 0,
        [D2D1_PROPERTY_TYPE_STRING]        = 0,
        [D2D1_PROPERTY_TYPE_BOOL]          = sizeof(BOOL),
        [D2D1_PROPERTY_TYPE_UINT32]        = sizeof(UINT32),
        [D2D1_PROPERTY_TYPE_INT32]         = sizeof(INT32),
        [D2D1_PROPERTY_TYPE_FLOAT]         = sizeof(float),
        [D2D1_PROPERTY_TYPE_VECTOR2]       = sizeof(D2D_VECTOR_2F),
        [D2D1_PROPERTY_TYPE_VECTOR3]       = sizeof(D2D_VECTOR_3F),
        [D2D1_PROPERTY_TYPE_VECTOR4]       = sizeof(D2D_VECTOR_4F),
        [D2D1_PROPERTY_TYPE_BLOB]          = 0,
        [D2D1_PROPERTY_TYPE_IUNKNOWN]      = sizeof(IUnknown *),
        [D2D1_PROPERTY_TYPE_ENUM]          = sizeof(UINT32),
        [D2D1_PROPERTY_TYPE_ARRAY]         = sizeof(UINT32),
        [D2D1_PROPERTY_TYPE_CLSID]         = sizeof(CLSID),
        [D2D1_PROPERTY_TYPE_MATRIX_3X2]    = sizeof(D2D_MATRIX_3X2_F),
        [D2D1_PROPERTY_TYPE_MATRIX_4X3]    = sizeof(D2D_MATRIX_4X3_F),
        [D2D1_PROPERTY_TYPE_MATRIX_4X4]    = sizeof(D2D_MATRIX_4X4_F),
        [D2D1_PROPERTY_TYPE_MATRIX_5X4]    = sizeof(D2D_MATRIX_5X4_F),
        [D2D1_PROPERTY_TYPE_COLOR_CONTEXT] = sizeof(ID2D1ColorContext *),
    };
    struct d2d_effect_property *p;
    HRESULT hr;

    assert(type >= D2D1_PROPERTY_TYPE_STRING && type <= D2D1_PROPERTY_TYPE_COLOR_CONTEXT);

    if (!d2d_array_reserve((void **)&props->properties, &props->size, props->count + 1,
            sizeof(*props->properties)))
    {
        return E_OUTOFMEMORY;
    }

    /* TODO: we could save some space for properties that have both getter and setter. */
    if (!d2d_array_reserve((void **)&props->data.ptr, &props->data.size,
            props->data.count + sizes[type], sizeof(*props->data.ptr)))
    {
        return E_OUTOFMEMORY;
    }
    props->data.count += sizes[type];

    p = &props->properties[props->count++];
    memset(p, 0, sizeof(*p));
    p->index = index;
    if (p->index < 0x80000000)
    {
        props->custom_count++;
        /* FIXME: this should probably be controlled by subproperty */
        p->readonly = FALSE;
    }
    else if (subprop)
        p->readonly = TRUE;
    else
        p->readonly = index != D2D1_PROPERTY_CACHED && index != D2D1_PROPERTY_PRECISION;
    p->name = wcsdup(name);
    p->type = type;
    if (p->type == D2D1_PROPERTY_TYPE_STRING)
    {
        p->data.ptr = wcsdup(value);
        p->size = value ? (wcslen(value) + 1) * sizeof(WCHAR) : sizeof(WCHAR);
    }
    else if (p->type == D2D1_PROPERTY_TYPE_BLOB)
    {
        p->data.ptr = NULL;
        p->size = 0;
    }
    else
    {
        void *src = NULL;
        WCHAR *end_ptr;
        UINT32 _uint32;
        float _vec[20];
        CLSID _clsid;
        BOOL _bool;

        p->data.offset = props->offset;
        p->size = sizes[type];
        props->offset += p->size;

        if (value)
        {
            switch (p->type)
            {
                case D2D1_PROPERTY_TYPE_UINT32:
                case D2D1_PROPERTY_TYPE_INT32:
                    _uint32 = wcstoul(value, NULL, 0);
                    src = &_uint32;
                    break;
                case D2D1_PROPERTY_TYPE_FLOAT:
                    _vec[0] = wcstof(value, &end_ptr);
                    src = &_vec[0];
                    break;
                case D2D1_PROPERTY_TYPE_ENUM:
                    _uint32 = wcstoul(value, NULL, 10);
                    src = &_uint32;
                    break;
                case D2D1_PROPERTY_TYPE_BOOL:
                    if (!wcscmp(value, L"true")) _bool = TRUE;
                    else if (!wcscmp(value, L"false")) _bool = FALSE;
                    else return E_INVALIDARG;
                    src = &_bool;
                    break;
                case D2D1_PROPERTY_TYPE_CLSID:
                    CLSIDFromString(value, &_clsid);
                    src = &_clsid;
                    break;
                case D2D1_PROPERTY_TYPE_VECTOR2:
                case D2D1_PROPERTY_TYPE_VECTOR3:
                case D2D1_PROPERTY_TYPE_VECTOR4:
                case D2D1_PROPERTY_TYPE_MATRIX_3X2:
                case D2D1_PROPERTY_TYPE_MATRIX_4X3:
                case D2D1_PROPERTY_TYPE_MATRIX_4X4:
                case D2D1_PROPERTY_TYPE_MATRIX_5X4:
                    if (FAILED(hr = d2d_effect_parse_float_array(p->type, value, _vec)))
                    {
                        WARN("Failed to parse float array %s for type %u.\n",
                                wine_dbgstr_w(value), p->type);
                        return hr;
                    }
                    src = _vec;
                    break;
                case D2D1_PROPERTY_TYPE_IUNKNOWN:
                case D2D1_PROPERTY_TYPE_COLOR_CONTEXT:
                    break;
                default:
                    FIXME("Initial value for property type %u is not handled.\n", p->type);
            }

            if (src && p->size) memcpy(props->data.ptr + p->data.offset, src, p->size);
        }
        else if (p->size)
            memset(props->data.ptr + p->data.offset, 0, p->size);
    }

    return S_OK;
}

HRESULT d2d_effect_properties_add(struct d2d_effect_properties *props, const WCHAR *name,
        UINT32 index, D2D1_PROPERTY_TYPE type, const WCHAR *value)
{
    return d2d_effect_properties_internal_add(props, name, index, FALSE, type, value);
}

HRESULT d2d_effect_subproperties_add(struct d2d_effect_properties *props, const WCHAR *name,
        UINT32 index, D2D1_PROPERTY_TYPE type, const WCHAR *value)
{
    return d2d_effect_properties_internal_add(props, name, index, TRUE, type, value);
}

static HRESULT d2d_effect_duplicate_properties(struct d2d_effect *effect,
        struct d2d_effect_properties *dst, const struct d2d_effect_properties *src)
{
    HRESULT hr;
    size_t i;

    *dst = *src;
    dst->effect = effect;

    if (!(dst->data.ptr = malloc(dst->data.size)))
        return E_OUTOFMEMORY;
    memcpy(dst->data.ptr, src->data.ptr, dst->data.size);

    if (!(dst->properties = calloc(dst->size, sizeof(*dst->properties))))
        return E_OUTOFMEMORY;

    for (i = 0; i < dst->count; ++i)
    {
        struct d2d_effect_property *d = &dst->properties[i];
        const struct d2d_effect_property *s = &src->properties[i];

        *d = *s;
        d->name = wcsdup(s->name);
        if (d->type == D2D1_PROPERTY_TYPE_STRING)
            d->data.ptr = wcsdup((WCHAR *)s->data.ptr);

        if (s->subproperties)
        {
            if (!(d->subproperties = calloc(1, sizeof(*d->subproperties))))
                return E_OUTOFMEMORY;
            if (FAILED(hr = d2d_effect_duplicate_properties(effect, d->subproperties, s->subproperties)))
                return hr;
        }
    }

    return S_OK;
}

static struct d2d_effect_property * d2d_effect_properties_get_property_by_index(
        const struct d2d_effect_properties *properties, UINT32 index)
{
    unsigned int i;

    for (i = 0; i < properties->count; ++i)
    {
        if (properties->properties[i].index == index)
            return &properties->properties[i];
    }

    return NULL;
}

struct d2d_effect_property * d2d_effect_properties_get_property_by_name(
        const struct d2d_effect_properties *properties, const WCHAR *name)
{
    unsigned int i;

    for (i = 0; i < properties->count; ++i)
    {
        if (!wcscmp(properties->properties[i].name, name))
            return &properties->properties[i];
    }

    return NULL;
}

static UINT32 d2d_effect_properties_get_value_size(const struct d2d_effect_properties *properties,
        UINT32 index)
{
    struct d2d_effect *effect = properties->effect;
    struct d2d_effect_property *prop;
    UINT32 size;

    if (!(prop = d2d_effect_properties_get_property_by_index(properties, index)))
        return 0;

    if (prop->get_function)
    {
        if (FAILED(prop->get_function((IUnknown *)effect->impl, NULL, 0, &size))) return 0;
        return size;
    }

    return prop->size;
}

static HRESULT d2d_effect_return_string(const WCHAR *str, WCHAR *buffer, UINT32 buffer_size)
{
    UINT32 size = str ? wcslen(str) : 0;
    if (size >= buffer_size) return D2DERR_INSUFFICIENT_BUFFER;
    if (str) memcpy(buffer, str, (size + 1) * sizeof(*buffer));
    else *buffer = 0;
    return S_OK;
}

static HRESULT d2d_effect_property_get_value(const struct d2d_effect_properties *properties,
        const struct d2d_effect_property *prop, D2D1_PROPERTY_TYPE type, BYTE *value, UINT32 size)
{
    struct d2d_effect *effect = properties->effect;
    PD2D1_PROPERTY_GET_FUNCTION get_function = effect ? prop->get_function : NULL;
    UINT32 actual_size;

    memset(value, 0, size);

    if (type != D2D1_PROPERTY_TYPE_UNKNOWN && prop->type != type) return E_INVALIDARG;
    /* Do not check sizes for variable-length properties. */
    if (prop->type != D2D1_PROPERTY_TYPE_STRING
            && prop->type != D2D1_PROPERTY_TYPE_BLOB
            && prop->size != size)
    {
        return E_INVALIDARG;
    }

    if (get_function)
        return get_function((IUnknown *)effect->impl, value, size, &actual_size);

    switch (prop->type)
    {
        case D2D1_PROPERTY_TYPE_BLOB:
            break;
        case D2D1_PROPERTY_TYPE_STRING:
            return d2d_effect_return_string(prop->data.ptr, (WCHAR *)value, size / sizeof(WCHAR));
        default:
            memcpy(value, properties->data.ptr + prop->data.offset, size);
            break;
    }

    return S_OK;
}

HRESULT d2d_effect_property_get_uint32_value(const struct d2d_effect_properties *properties,
        const struct d2d_effect_property *prop, UINT32 *value)
{
    return d2d_effect_property_get_value(properties, prop, D2D1_PROPERTY_TYPE_UINT32,
            (BYTE *)value, sizeof(*value));
}

static HRESULT d2d_effect_property_set_value(struct d2d_effect_properties *properties,
        struct d2d_effect_property *prop, D2D1_PROPERTY_TYPE type, const BYTE *value, UINT32 size)
{
    struct d2d_effect *effect = properties->effect;
    if (prop->readonly || !effect) return E_INVALIDARG;
    if (type != D2D1_PROPERTY_TYPE_UNKNOWN && prop->type != type) return E_INVALIDARG;
    if (prop->get_function && !prop->set_function) return E_INVALIDARG;
    if (prop->index < 0x80000000 && !prop->set_function) return E_INVALIDARG;

    if (prop->set_function)
        return prop->set_function((IUnknown *)effect->impl, value, size);

    if (prop->size != size) return E_INVALIDARG;

    switch (prop->type)
    {
        case D2D1_PROPERTY_TYPE_BOOL:
        case D2D1_PROPERTY_TYPE_UINT32:
        case D2D1_PROPERTY_TYPE_ENUM:
            memcpy(properties->data.ptr + prop->data.offset, value, size);
            break;
        default:
            FIXME("Unhandled type %u.\n", prop->type);
    }

    return S_OK;
}

void d2d_effect_properties_cleanup(struct d2d_effect_properties *props)
{
    struct d2d_effect_property *p;
    size_t i;

    for (i = 0; i < props->count; ++i)
    {
        p = &props->properties[i];
        free(p->name);
        if (p->type == D2D1_PROPERTY_TYPE_STRING)
            free(p->data.ptr);
        if (p->subproperties)
        {
            d2d_effect_properties_cleanup(p->subproperties);
            free(p->subproperties);
        }
    }
    free(props->properties);
    free(props->data.ptr);
}

static inline struct d2d_effect_context *impl_from_ID2D1EffectContext(ID2D1EffectContext *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_effect_context, ID2D1EffectContext_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_QueryInterface(ID2D1EffectContext *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1EffectContext)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1EffectContext_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_effect_context_AddRef(ID2D1EffectContext *iface)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);
    ULONG refcount = InterlockedIncrement(&effect_context->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_effect_context_Release(ID2D1EffectContext *iface)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);
    ULONG refcount = InterlockedDecrement(&effect_context->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        ID2D1DeviceContext6_Release(&effect_context->device_context->ID2D1DeviceContext6_iface);
        free(effect_context);
    }

    return refcount;
}

static void STDMETHODCALLTYPE d2d_effect_context_GetDpi(ID2D1EffectContext *iface, float *dpi_x, float *dpi_y)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);

    TRACE("iface %p, dpi_x %p, dpi_y %p.\n", iface, dpi_x, dpi_y);

    ID2D1DeviceContext6_GetDpi(&effect_context->device_context->ID2D1DeviceContext6_iface, dpi_x, dpi_y);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_CreateEffect(ID2D1EffectContext *iface,
        REFCLSID clsid, ID2D1Effect **effect)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);

    TRACE("iface %p, clsid %s, effect %p.\n", iface, debugstr_guid(clsid), effect);

    return ID2D1DeviceContext6_CreateEffect(&effect_context->device_context->ID2D1DeviceContext6_iface,
            clsid, effect);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_GetMaximumSupportedFeatureLevel(ID2D1EffectContext *iface,
        const D3D_FEATURE_LEVEL *levels, UINT32 level_count, D3D_FEATURE_LEVEL *max_level)
{
    FIXME("iface %p, levels %p, level_count %u, max_level %p stub!\n", iface, levels, level_count, max_level);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_CreateTransformNodeFromEffect(ID2D1EffectContext *iface,
        ID2D1Effect *effect, ID2D1TransformNode **node)
{
    FIXME("iface %p, effect %p, node %p stub!\n", iface, effect, node);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_CreateBlendTransform(ID2D1EffectContext *iface,
        UINT32 num_inputs, const D2D1_BLEND_DESCRIPTION *description, ID2D1BlendTransform **transform)
{
    TRACE("iface %p, num_inputs %u, description %p, transform %p,\n", iface, num_inputs, description, transform);

    return d2d_blend_transform_create(num_inputs, description, transform);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_CreateBorderTransform(ID2D1EffectContext *iface,
        D2D1_EXTEND_MODE mode_x, D2D1_EXTEND_MODE mode_y, ID2D1BorderTransform **transform)
{
    TRACE("iface %p, mode_x %#x, mode_y %#x, transform %p.\n", iface, mode_x, mode_y, transform);

    return d2d_border_transform_create(mode_x, mode_y, transform);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_CreateOffsetTransform(ID2D1EffectContext *iface,
        D2D1_POINT_2L offset, ID2D1OffsetTransform **transform)
{
    TRACE("iface %p, offset %s, transform %p.\n", iface, debug_d2d_point_2l(&offset), transform);

    return d2d_offset_transform_create(offset, transform);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_CreateBoundsAdjustmentTransform(ID2D1EffectContext *iface,
        const D2D1_RECT_L *output_rect, ID2D1BoundsAdjustmentTransform **transform)
{
    TRACE("iface %p, output_rect %s, transform %p.\n", iface, debug_d2d_rect_l(output_rect), transform);

    return d2d_bounds_adjustment_transform_create(output_rect, transform);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_LoadPixelShader(ID2D1EffectContext *iface,
        REFGUID shader_id, const BYTE *buffer, UINT32 buffer_size)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);
    struct d2d_device *device = effect_context->device_context->device;
    ID3D11PixelShader *shader;
    HRESULT hr;

    TRACE("iface %p, shader_id %s, buffer %p, buffer_size %u.\n",
            iface, debugstr_guid(shader_id), buffer, buffer_size);

    if (d2d_device_get_indexed_object(&device->shaders, shader_id, NULL))
        return S_OK;

    if (FAILED(hr = ID3D11Device1_CreatePixelShader(effect_context->device_context->d3d_device,
            buffer, buffer_size, NULL, &shader)))
    {
        WARN("Failed to create a pixel shader, hr %#lx.\n", hr);
        return hr;
    }

    hr = d2d_device_add_indexed_object(&device->shaders, shader_id, (IUnknown *)shader);
    ID3D11PixelShader_Release(shader);

    return hr;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_LoadVertexShader(ID2D1EffectContext *iface,
        REFGUID shader_id, const BYTE *buffer, UINT32 buffer_size)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);
    struct d2d_device *device = effect_context->device_context->device;
    ID3D11VertexShader *shader;
    HRESULT hr;

    TRACE("iface %p, shader_id %s, buffer %p, buffer_size %u.\n",
            iface, debugstr_guid(shader_id), buffer, buffer_size);

    if (d2d_device_get_indexed_object(&device->shaders, shader_id, NULL))
        return S_OK;

    if (FAILED(hr = ID3D11Device1_CreateVertexShader(effect_context->device_context->d3d_device,
            buffer, buffer_size, NULL, &shader)))
    {
        WARN("Failed to create vertex shader, hr %#lx.\n", hr);
        return hr;
    }

    hr = d2d_device_add_indexed_object(&device->shaders, shader_id, (IUnknown *)shader);
    ID3D11VertexShader_Release(shader);

    return hr;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_LoadComputeShader(ID2D1EffectContext *iface,
        REFGUID shader_id, const BYTE *buffer, UINT32 buffer_size)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);
    struct d2d_device *device = effect_context->device_context->device;
    ID3D11ComputeShader *shader;
    HRESULT hr;

    TRACE("iface %p, shader_id %s, buffer %p, buffer_size %u.\n",
            iface, debugstr_guid(shader_id), buffer, buffer_size);

    if (d2d_device_get_indexed_object(&device->shaders, shader_id, NULL))
        return S_OK;

    if (FAILED(hr = ID3D11Device1_CreateComputeShader(effect_context->device_context->d3d_device,
            buffer, buffer_size, NULL, &shader)))
    {
        WARN("Failed to create a compute shader, hr %#lx.\n", hr);
        return hr;
    }

    hr = d2d_device_add_indexed_object(&device->shaders, shader_id, (IUnknown *)shader);
    ID3D11ComputeShader_Release(shader);

    return hr;
}

static BOOL STDMETHODCALLTYPE d2d_effect_context_IsShaderLoaded(ID2D1EffectContext *iface, REFGUID shader_id)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);
    struct d2d_device *device = effect_context->device_context->device;

    TRACE("iface %p, shader_id %s.\n", iface, debugstr_guid(shader_id));

    return d2d_device_get_indexed_object(&device->shaders, shader_id, NULL);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_CreateResourceTexture(ID2D1EffectContext *iface,
        const GUID *id,  const D2D1_RESOURCE_TEXTURE_PROPERTIES *texture_properties,
        const BYTE *data, const UINT32 *strides, UINT32 data_size, ID2D1ResourceTexture **texture)
{
    FIXME("iface %p, id %s, texture_properties %p, data %p, strides %p, data_size %u, texture %p stub!\n",
            iface, debugstr_guid(id), texture_properties, data, strides, data_size, texture);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_FindResourceTexture(ID2D1EffectContext *iface,
        const GUID *id, ID2D1ResourceTexture **texture)
{
    FIXME("iface %p, id %s, texture %p stub!\n", iface, debugstr_guid(id), texture);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_CreateVertexBuffer(ID2D1EffectContext *iface,
        const D2D1_VERTEX_BUFFER_PROPERTIES *buffer_properties, const GUID *id,
        const D2D1_CUSTOM_VERTEX_BUFFER_PROPERTIES *custom_buffer_properties,
        ID2D1VertexBuffer **buffer)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);
    struct d2d_device_context *context = effect_context->device_context;
    HRESULT hr;

    FIXME("iface %p, buffer_properties %p, id %s, custom_buffer_properties %p, buffer %p stub!\n",
            iface, buffer_properties, debugstr_guid(id), custom_buffer_properties, buffer);

    if (id && d2d_device_get_indexed_object(&context->vertex_buffers, id, (IUnknown **)buffer))
        return S_OK;

    if (FAILED(hr = d2d_vertex_buffer_create(buffer)))
        return hr;

    if (id)
        hr = d2d_device_add_indexed_object(&context->vertex_buffers, id, (IUnknown *)*buffer);

    if (FAILED(hr))
    {
        ID2D1VertexBuffer_Release(*buffer);
        *buffer = NULL;
    }

    return hr;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_FindVertexBuffer(ID2D1EffectContext *iface,
        const GUID *id, ID2D1VertexBuffer **buffer)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);
    struct d2d_device_context *context = effect_context->device_context;

    TRACE("iface %p, id %s, buffer %p.\n", iface, debugstr_guid(id), buffer);

    if (!d2d_device_get_indexed_object(&context->vertex_buffers, id, (IUnknown **)buffer))
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_CreateColorContext(ID2D1EffectContext *iface,
        D2D1_COLOR_SPACE space, const BYTE *profile, UINT32 profile_size, ID2D1ColorContext **color_context)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);

    TRACE("iface %p, space %#x, profile %p, profile_size %u, color_context %p.\n",
            iface, space, profile, profile_size, color_context);

    return ID2D1DeviceContext6_CreateColorContext(&effect_context->device_context->ID2D1DeviceContext6_iface,
            space, profile, profile_size, color_context);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_CreateColorContextFromFilename(ID2D1EffectContext *iface,
        const WCHAR *filename, ID2D1ColorContext **color_context)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);

    TRACE("iface %p, filename %s, color_context %p.\n", iface, debugstr_w(filename), color_context);

    return ID2D1DeviceContext6_CreateColorContextFromFilename(&effect_context->device_context->ID2D1DeviceContext6_iface,
            filename, color_context);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_CreateColorContextFromWicColorContext(ID2D1EffectContext *iface,
        IWICColorContext *wic_color_context, ID2D1ColorContext **color_context)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);

    TRACE("iface %p, wic_color_context %p, color_context %p.\n", iface, wic_color_context, color_context);

    return ID2D1DeviceContext6_CreateColorContextFromWicColorContext(&effect_context->device_context->ID2D1DeviceContext6_iface,
            wic_color_context, color_context);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_context_CheckFeatureSupport(ID2D1EffectContext *iface,
        D2D1_FEATURE feature, void *data, UINT32 data_size)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);
    D3D11_FEATURE d3d11_feature;

    TRACE("iface %p, feature %#x, data %p, data_size %u.\n", iface, feature, data, data_size);

    /* Data structures are compatible. */
    switch (feature)
    {
        case D2D1_FEATURE_DOUBLES: d3d11_feature = D3D11_FEATURE_DOUBLES; break;
        case D2D1_FEATURE_D3D10_X_HARDWARE_OPTIONS: d3d11_feature = D3D11_FEATURE_D3D10_X_HARDWARE_OPTIONS; break;
        default:
            WARN("Unexpected feature index %d.\n", feature);
            return E_INVALIDARG;
    }

    return ID3D11Device1_CheckFeatureSupport(effect_context->device_context->d3d_device,
            d3d11_feature, data, data_size);
}

static BOOL STDMETHODCALLTYPE d2d_effect_context_IsBufferPrecisionSupported(ID2D1EffectContext *iface,
        D2D1_BUFFER_PRECISION precision)
{
    struct d2d_effect_context *effect_context = impl_from_ID2D1EffectContext(iface);

    TRACE("iface %p, precision %u.\n", iface, precision);

    return ID2D1DeviceContext6_IsBufferPrecisionSupported(&effect_context->device_context->ID2D1DeviceContext6_iface,
            precision);
}

static const ID2D1EffectContextVtbl d2d_effect_context_vtbl =
{
    d2d_effect_context_QueryInterface,
    d2d_effect_context_AddRef,
    d2d_effect_context_Release,
    d2d_effect_context_GetDpi,
    d2d_effect_context_CreateEffect,
    d2d_effect_context_GetMaximumSupportedFeatureLevel,
    d2d_effect_context_CreateTransformNodeFromEffect,
    d2d_effect_context_CreateBlendTransform,
    d2d_effect_context_CreateBorderTransform,
    d2d_effect_context_CreateOffsetTransform,
    d2d_effect_context_CreateBoundsAdjustmentTransform,
    d2d_effect_context_LoadPixelShader,
    d2d_effect_context_LoadVertexShader,
    d2d_effect_context_LoadComputeShader,
    d2d_effect_context_IsShaderLoaded,
    d2d_effect_context_CreateResourceTexture,
    d2d_effect_context_FindResourceTexture,
    d2d_effect_context_CreateVertexBuffer,
    d2d_effect_context_FindVertexBuffer,
    d2d_effect_context_CreateColorContext,
    d2d_effect_context_CreateColorContextFromFilename,
    d2d_effect_context_CreateColorContextFromWicColorContext,
    d2d_effect_context_CheckFeatureSupport,
    d2d_effect_context_IsBufferPrecisionSupported,
};

void d2d_effect_context_init(struct d2d_effect_context *effect_context, struct d2d_device_context *device_context)
{
    effect_context->ID2D1EffectContext_iface.lpVtbl = &d2d_effect_context_vtbl;
    effect_context->refcount = 1;
    effect_context->device_context = device_context;
    ID2D1DeviceContext6_AddRef(&device_context->ID2D1DeviceContext6_iface);
}

static inline struct d2d_effect *impl_from_ID2D1Effect(ID2D1Effect *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_effect, ID2D1Effect_iface);
}

static void d2d_effect_cleanup(struct d2d_effect *effect)
{
    unsigned int i;

    for (i = 0; i < effect->input_count; ++i)
    {
        if (effect->inputs[i])
            ID2D1Image_Release(effect->inputs[i]);
    }
    free(effect->inputs);
    ID2D1EffectContext_Release(&effect->effect_context->ID2D1EffectContext_iface);
    if (effect->graph)
        ID2D1TransformGraph_Release(&effect->graph->ID2D1TransformGraph_iface);
    d2d_effect_properties_cleanup(&effect->properties);
    if (effect->impl)
        ID2D1EffectImpl_Release(effect->impl);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_QueryInterface(ID2D1Effect *iface, REFIID iid, void **out)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1Effect)
            || IsEqualGUID(iid, &IID_ID2D1Properties)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1Effect_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    if (IsEqualGUID(iid, &IID_ID2D1Image)
            || IsEqualGUID(iid, &IID_ID2D1Resource))
    {
        ID2D1Image_AddRef(&effect->ID2D1Image_iface);
        *out = &effect->ID2D1Image_iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_effect_AddRef(ID2D1Effect *iface)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);
    ULONG refcount = InterlockedIncrement(&effect->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_effect_Release(ID2D1Effect *iface)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);
    ULONG refcount = InterlockedDecrement(&effect->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        d2d_effect_cleanup(effect);
        free(effect);
    }

    return refcount;
}

static UINT32 STDMETHODCALLTYPE d2d_effect_GetPropertyCount(ID2D1Effect *iface)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p.\n", iface);

    return ID2D1Properties_GetPropertyCount(&effect->properties.ID2D1Properties_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_GetPropertyName(ID2D1Effect *iface, UINT32 index,
        WCHAR *name, UINT32 name_count)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p, index %u, name %p, name_count %u.\n", iface, index, name, name_count);

    return ID2D1Properties_GetPropertyName(&effect->properties.ID2D1Properties_iface,
            index, name, name_count);
}

static UINT32 STDMETHODCALLTYPE d2d_effect_GetPropertyNameLength(ID2D1Effect *iface, UINT32 index)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p, index %u.\n", iface, index);

    return ID2D1Properties_GetPropertyNameLength(&effect->properties.ID2D1Properties_iface, index);
}

static D2D1_PROPERTY_TYPE STDMETHODCALLTYPE d2d_effect_GetType(ID2D1Effect *iface, UINT32 index)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p, index %#x.\n", iface, index);

    return ID2D1Properties_GetType(&effect->properties.ID2D1Properties_iface, index);
}

static UINT32 STDMETHODCALLTYPE d2d_effect_GetPropertyIndex(ID2D1Effect *iface, const WCHAR *name)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p, name %s.\n", iface, debugstr_w(name));

    return ID2D1Properties_GetPropertyIndex(&effect->properties.ID2D1Properties_iface, name);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_SetValueByName(ID2D1Effect *iface, const WCHAR *name,
        D2D1_PROPERTY_TYPE type, const BYTE *value, UINT32 value_size)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p, name %s, type %u, value %p, value_size %u.\n", iface, debugstr_w(name),
            type, value, value_size);

    return ID2D1Properties_SetValueByName(&effect->properties.ID2D1Properties_iface, name,
            type, value, value_size);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_SetValue(ID2D1Effect *iface, UINT32 index, D2D1_PROPERTY_TYPE type,
        const BYTE *value, UINT32 value_size)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p, index %#x, type %u, value %p, value_size %u.\n", iface, index, type, value, value_size);

    return ID2D1Properties_SetValue(&effect->properties.ID2D1Properties_iface, index, type,
            value, value_size);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_GetValueByName(ID2D1Effect *iface, const WCHAR *name,
        D2D1_PROPERTY_TYPE type, BYTE *value, UINT32 value_size)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p, name %s, type %#x, value %p, value_size %u.\n", iface, debugstr_w(name), type,
            value, value_size);

    return ID2D1Properties_GetValueByName(&effect->properties.ID2D1Properties_iface, name, type,
            value, value_size);
}

static HRESULT d2d_effect_get_value(struct d2d_effect *effect, UINT32 index, D2D1_PROPERTY_TYPE type,
        BYTE *value, UINT32 value_size)
{
    return ID2D1Properties_GetValue(&effect->properties.ID2D1Properties_iface, index, type, value, value_size);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_GetValue(ID2D1Effect *iface, UINT32 index, D2D1_PROPERTY_TYPE type,
        BYTE *value, UINT32 value_size)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p, index %#x, type %u, value %p, value_size %u.\n", iface, index, type, value, value_size);

    return d2d_effect_get_value(effect, index, type, value, value_size);
}

static UINT32 STDMETHODCALLTYPE d2d_effect_GetValueSize(ID2D1Effect *iface, UINT32 index)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p, index %#x.\n", iface, index);

    return ID2D1Properties_GetValueSize(&effect->properties.ID2D1Properties_iface, index);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_GetSubProperties(ID2D1Effect *iface, UINT32 index,
        ID2D1Properties **props)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p, index %u, props %p.\n", iface, index, props);

    return ID2D1Properties_GetSubProperties(&effect->properties.ID2D1Properties_iface, index, props);
}

static void STDMETHODCALLTYPE d2d_effect_SetInput(ID2D1Effect *iface, UINT32 index, ID2D1Image *input, BOOL invalidate)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p, index %u, input %p, invalidate %#x.\n", iface, index, input, invalidate);

    if (index >= effect->input_count)
        return;

    if (input)
        ID2D1Image_AddRef(input);
    if (effect->inputs[index])
        ID2D1Image_Release(effect->inputs[index]);
    effect->inputs[index] = input;
}

static HRESULT d2d_effect_set_input_count(struct d2d_effect *effect, UINT32 count)
{
    bool initialized = effect->inputs != NULL;
    HRESULT hr = S_OK;
    unsigned int i;

    if (count == effect->input_count)
        return S_OK;

    if (count < effect->input_count)
    {
        for (i = count; i < effect->input_count; ++i)
        {
            if (effect->inputs[i])
                ID2D1Image_Release(effect->inputs[i]);
        }
    }
    else
    {
        if (!d2d_array_reserve((void **)&effect->inputs, &effect->inputs_size,
                count, sizeof(*effect->inputs)))
        {
            ERR("Failed to resize inputs array.\n");
            return E_OUTOFMEMORY;
        }

        memset(&effect->inputs[effect->input_count], 0, sizeof(*effect->inputs) * (count - effect->input_count));
    }
    effect->input_count = count;

    if (initialized)
    {
        ID2D1TransformGraph_Release(&effect->graph->ID2D1TransformGraph_iface);
        effect->graph = NULL;

        if (SUCCEEDED(hr = d2d_transform_graph_create(count, &effect->graph)))
        {
            if (FAILED(hr = ID2D1EffectImpl_SetGraph(effect->impl, &effect->graph->ID2D1TransformGraph_iface)))
                WARN("Failed to set a new transform graph, hr %#lx.\n", hr);
        }
    }

    return hr;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_SetInputCount(ID2D1Effect *iface, UINT32 count)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);
    unsigned int min_inputs, max_inputs;

    TRACE("iface %p, count %u.\n", iface, count);

    d2d_effect_get_value(effect, D2D1_PROPERTY_MIN_INPUTS, D2D1_PROPERTY_TYPE_UINT32,
            (BYTE *)&min_inputs, sizeof(min_inputs));
    d2d_effect_get_value(effect, D2D1_PROPERTY_MAX_INPUTS, D2D1_PROPERTY_TYPE_UINT32,
            (BYTE *)&max_inputs, sizeof(max_inputs));

    if (count < min_inputs || count > max_inputs)
        return E_INVALIDARG;

    return d2d_effect_set_input_count(effect, count);
}

static void STDMETHODCALLTYPE d2d_effect_GetInput(ID2D1Effect *iface, UINT32 index, ID2D1Image **input)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p, index %u, input %p.\n", iface, index, input);

    if (index < effect->input_count && effect->inputs[index])
        ID2D1Image_AddRef(*input = effect->inputs[index]);
    else
        *input = NULL;
}

static UINT32 STDMETHODCALLTYPE d2d_effect_GetInputCount(ID2D1Effect *iface)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p.\n", iface);

    return effect->input_count;
}

static void STDMETHODCALLTYPE d2d_effect_GetOutput(ID2D1Effect *iface, ID2D1Image **output)
{
    struct d2d_effect *effect = impl_from_ID2D1Effect(iface);

    TRACE("iface %p, output %p.\n", iface, output);

    ID2D1Image_AddRef(*output = &effect->ID2D1Image_iface);
}

static const ID2D1EffectVtbl d2d_effect_vtbl =
{
    d2d_effect_QueryInterface,
    d2d_effect_AddRef,
    d2d_effect_Release,
    d2d_effect_GetPropertyCount,
    d2d_effect_GetPropertyName,
    d2d_effect_GetPropertyNameLength,
    d2d_effect_GetType,
    d2d_effect_GetPropertyIndex,
    d2d_effect_SetValueByName,
    d2d_effect_SetValue,
    d2d_effect_GetValueByName,
    d2d_effect_GetValue,
    d2d_effect_GetValueSize,
    d2d_effect_GetSubProperties,
    d2d_effect_SetInput,
    d2d_effect_SetInputCount,
    d2d_effect_GetInput,
    d2d_effect_GetInputCount,
    d2d_effect_GetOutput,
};

static inline struct d2d_effect *impl_from_ID2D1Image(ID2D1Image *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_effect, ID2D1Image_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_image_QueryInterface(ID2D1Image *iface, REFIID iid, void **out)
{
    struct d2d_effect *effect = impl_from_ID2D1Image(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    return d2d_effect_QueryInterface(&effect->ID2D1Effect_iface, iid, out);
}

static ULONG STDMETHODCALLTYPE d2d_effect_image_AddRef(ID2D1Image *iface)
{
    struct d2d_effect *effect = impl_from_ID2D1Image(iface);

    TRACE("iface %p.\n", iface);

    return d2d_effect_AddRef(&effect->ID2D1Effect_iface);
}

static ULONG STDMETHODCALLTYPE d2d_effect_image_Release(ID2D1Image *iface)
{
    struct d2d_effect *effect = impl_from_ID2D1Image(iface);

    TRACE("iface %p.\n", iface);

    return d2d_effect_Release(&effect->ID2D1Effect_iface);
}

static void STDMETHODCALLTYPE d2d_effect_image_GetFactory(ID2D1Image *iface, ID2D1Factory **factory)
{
    struct d2d_effect *effect = impl_from_ID2D1Image(iface);

    TRACE("iface %p, factory %p.\n", iface, factory);

    ID2D1Factory_AddRef(*factory = effect->effect_context->device_context->factory);
}

static const ID2D1ImageVtbl d2d_effect_image_vtbl =
{
    d2d_effect_image_QueryInterface,
    d2d_effect_image_AddRef,
    d2d_effect_image_Release,
    d2d_effect_image_GetFactory,
};

static inline struct d2d_effect_properties *impl_from_ID2D1Properties(ID2D1Properties *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_effect_properties, ID2D1Properties_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_properties_QueryInterface(ID2D1Properties *iface,
        REFIID riid, void **obj)
{
    if (IsEqualGUID(riid, &IID_ID2D1Properties) ||
            IsEqualGUID(riid, &IID_IUnknown))
    {
        *obj = iface;
        ID2D1Properties_AddRef(iface);
        return S_OK;
    }

    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_effect_properties_AddRef(ID2D1Properties *iface)
{
    struct d2d_effect_properties *properties = impl_from_ID2D1Properties(iface);

    if (properties->effect)
        return ID2D1Effect_AddRef(&properties->effect->ID2D1Effect_iface);

    return InterlockedIncrement(&properties->refcount);
}

static ULONG STDMETHODCALLTYPE d2d_effect_properties_Release(ID2D1Properties *iface)
{
    struct d2d_effect_properties *properties = impl_from_ID2D1Properties(iface);
    ULONG refcount;

    if (properties->effect)
        return ID2D1Effect_Release(&properties->effect->ID2D1Effect_iface);

    refcount = InterlockedDecrement(&properties->refcount);

    if (!refcount)
    {
        d2d_effect_properties_cleanup(properties);
        free(properties);
    }

    return refcount;
}

static UINT32 STDMETHODCALLTYPE d2d_effect_properties_GetPropertyCount(ID2D1Properties *iface)
{
    struct d2d_effect_properties *properties = impl_from_ID2D1Properties(iface);

    TRACE("iface %p.\n", iface);

    return properties->custom_count;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_properties_GetPropertyName(ID2D1Properties *iface,
        UINT32 index, WCHAR *name, UINT32 name_count)
{
    struct d2d_effect_properties *properties = impl_from_ID2D1Properties(iface);
    struct d2d_effect_property *prop;

    TRACE("iface %p, index %u, name %p, name_count %u.\n", iface, index, name, name_count);

    if (!(prop = d2d_effect_properties_get_property_by_index(properties, index)))
        return D2DERR_INVALID_PROPERTY;

    return d2d_effect_return_string(prop->name, name, name_count);
}

static UINT32 STDMETHODCALLTYPE d2d_effect_properties_GetPropertyNameLength(ID2D1Properties *iface,
        UINT32 index)
{
    struct d2d_effect_properties *properties = impl_from_ID2D1Properties(iface);
    struct d2d_effect_property *prop;

    TRACE("iface %p, index %u.\n", iface, index);

    prop = d2d_effect_properties_get_property_by_index(properties, index);
    return prop ? wcslen(prop->name) : 0;
}

static D2D1_PROPERTY_TYPE STDMETHODCALLTYPE d2d_effect_properties_GetType(ID2D1Properties *iface,
        UINT32 index)
{
    struct d2d_effect_properties *properties = impl_from_ID2D1Properties(iface);
    struct d2d_effect_property *prop;

    TRACE("iface %p, index %#x.\n", iface, index);

    if (!(prop = d2d_effect_properties_get_property_by_index(properties, index)))
        return D2D1_PROPERTY_TYPE_UNKNOWN;

    return prop->type;
}

static UINT32 STDMETHODCALLTYPE d2d_effect_properties_GetPropertyIndex(ID2D1Properties *iface,
        const WCHAR *name)
{
    struct d2d_effect_properties *properties = impl_from_ID2D1Properties(iface);
    struct d2d_effect_property *prop;

    TRACE("iface %p, name %s.\n", iface, debugstr_w(name));

    if (!(prop = d2d_effect_properties_get_property_by_name(properties, name)))
        return D2D1_INVALID_PROPERTY_INDEX;

    return prop->index;
}

static HRESULT STDMETHODCALLTYPE d2d_effect_properties_SetValueByName(ID2D1Properties *iface,
        const WCHAR *name, D2D1_PROPERTY_TYPE type, const BYTE *value, UINT32 value_size)
{
    struct d2d_effect_properties *properties = impl_from_ID2D1Properties(iface);
    struct d2d_effect_property *prop;

    TRACE("iface %p, name %s, type %u, value %p, value_size %u.\n", iface, debugstr_w(name),
            type, value, value_size);

    if (!(prop = d2d_effect_properties_get_property_by_name(properties, name)))
        return D2DERR_INVALID_PROPERTY;

    return d2d_effect_property_set_value(properties, prop, type, value, value_size);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_properties_SetValue(ID2D1Properties *iface,
        UINT32 index, D2D1_PROPERTY_TYPE type, const BYTE *value, UINT32 value_size)
{
    struct d2d_effect_properties *properties = impl_from_ID2D1Properties(iface);
    struct d2d_effect_property *prop;

    TRACE("iface %p, index %#x, type %u, value %p, value_size %u.\n", iface, index, type, value, value_size);

    if (!(prop = d2d_effect_properties_get_property_by_index(properties, index)))
        return D2DERR_INVALID_PROPERTY;

    return d2d_effect_property_set_value(properties, prop, type, value, value_size);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_properties_GetValueByName(ID2D1Properties *iface,
        const WCHAR *name, D2D1_PROPERTY_TYPE type, BYTE *value, UINT32 value_size)
{
    struct d2d_effect_properties *properties = impl_from_ID2D1Properties(iface);
    struct d2d_effect_property *prop;

    TRACE("iface %p, name %s, type %#x, value %p, value_size %u.\n", iface, debugstr_w(name), type,
            value, value_size);

    if (!(prop = d2d_effect_properties_get_property_by_name(properties, name)))
        return D2DERR_INVALID_PROPERTY;

    return d2d_effect_property_get_value(properties, prop, type, value, value_size);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_properties_GetValue(ID2D1Properties *iface,
        UINT32 index, D2D1_PROPERTY_TYPE type, BYTE *value, UINT32 value_size)
{
    struct d2d_effect_properties *properties = impl_from_ID2D1Properties(iface);
    struct d2d_effect_property *prop;

    TRACE("iface %p, index %#x, type %u, value %p, value_size %u.\n", iface, index, type, value, value_size);

    if (!(prop = d2d_effect_properties_get_property_by_index(properties, index)))
        return D2DERR_INVALID_PROPERTY;

    return d2d_effect_property_get_value(properties, prop, type, value, value_size);
}

static UINT32 STDMETHODCALLTYPE d2d_effect_properties_GetValueSize(ID2D1Properties *iface,
        UINT32 index)
{
    struct d2d_effect_properties *properties = impl_from_ID2D1Properties(iface);

    TRACE("iface %p, index %#x.\n", iface, index);

    return d2d_effect_properties_get_value_size(properties, index);
}

static HRESULT STDMETHODCALLTYPE d2d_effect_properties_GetSubProperties(ID2D1Properties *iface,
        UINT32 index, ID2D1Properties **props)
{
    struct d2d_effect_properties *properties = impl_from_ID2D1Properties(iface);
    struct d2d_effect_property *prop;

    TRACE("iface %p, index %u, props %p.\n", iface, index, props);

    if (!(prop = d2d_effect_properties_get_property_by_index(properties, index)))
        return D2DERR_INVALID_PROPERTY;

    if (!prop->subproperties) return D2DERR_NO_SUBPROPERTIES;

    *props = &prop->subproperties->ID2D1Properties_iface;
    ID2D1Properties_AddRef(*props);
    return S_OK;
}

static const ID2D1PropertiesVtbl d2d_effect_properties_vtbl =
{
    d2d_effect_properties_QueryInterface,
    d2d_effect_properties_AddRef,
    d2d_effect_properties_Release,
    d2d_effect_properties_GetPropertyCount,
    d2d_effect_properties_GetPropertyName,
    d2d_effect_properties_GetPropertyNameLength,
    d2d_effect_properties_GetType,
    d2d_effect_properties_GetPropertyIndex,
    d2d_effect_properties_SetValueByName,
    d2d_effect_properties_SetValue,
    d2d_effect_properties_GetValueByName,
    d2d_effect_properties_GetValue,
    d2d_effect_properties_GetValueSize,
    d2d_effect_properties_GetSubProperties,
};

void d2d_effect_init_properties(struct d2d_effect *effect,
        struct d2d_effect_properties *properties)
{
    properties->ID2D1Properties_iface.lpVtbl = &d2d_effect_properties_vtbl;
    properties->effect = effect;
    properties->refcount = 1;
}

static struct d2d_render_info *impl_from_ID2D1DrawInfo(ID2D1DrawInfo *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_render_info, ID2D1DrawInfo_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_draw_info_QueryInterface(ID2D1DrawInfo *iface, REFIID iid,
        void **obj)
{
    TRACE("iface %p, iid %s, obj %p.\n", iface, debugstr_guid(iid), obj);

    if (IsEqualGUID(iid, &IID_ID2D1DrawInfo)
            || IsEqualGUID(iid, &IID_ID2D1RenderInfo)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        *obj = iface;
        ID2D1DrawInfo_AddRef(iface);
        return S_OK;
    }

    WARN("Unsupported interface %s.\n", debugstr_guid(iid));

    *obj = NULL;

    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_draw_info_AddRef(ID2D1DrawInfo *iface)
{
    struct d2d_render_info *render_info = impl_from_ID2D1DrawInfo(iface);
    ULONG refcount = InterlockedIncrement(&render_info->refcount);

    TRACE("iface %p refcount %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_draw_info_Release(ID2D1DrawInfo *iface)
{
    struct d2d_render_info *render_info = impl_from_ID2D1DrawInfo(iface);
    ULONG refcount = InterlockedDecrement(&render_info->refcount);

    TRACE("iface %p refcount %lu.\n", iface, refcount);

    if (!refcount)
        free(render_info);

    return refcount;
}

static HRESULT STDMETHODCALLTYPE d2d_draw_info_SetInputDescription(ID2D1DrawInfo *iface,
        UINT32 index, D2D1_INPUT_DESCRIPTION description)
{
    FIXME("iface %p, index %u stub.\n", iface, index);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_draw_info_SetOutputBuffer(ID2D1DrawInfo *iface,
        D2D1_BUFFER_PRECISION precision, D2D1_CHANNEL_DEPTH depth)
{
    FIXME("iface %p, precision %u, depth %u stub.\n", iface, precision, depth);

    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE d2d_draw_info_SetCached(ID2D1DrawInfo *iface, BOOL is_cached)
{
    FIXME("iface %p, is_cached %d stub.\n", iface, is_cached);
}

static void STDMETHODCALLTYPE d2d_draw_info_SetInstructionCountHint(ID2D1DrawInfo *iface,
        UINT32 count)
{
    FIXME("iface %p, count %u stub.\n", iface, count);
}

static HRESULT STDMETHODCALLTYPE d2d_draw_info_SetPixelShaderConstantBuffer(ID2D1DrawInfo *iface,
        const BYTE *buffer, UINT32 size)
{
    FIXME("iface %p, buffer %p, size %u stub.\n", iface, buffer, size);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_draw_info_SetResourceTexture(ID2D1DrawInfo *iface,
        UINT32 index, ID2D1ResourceTexture *texture)
{
    FIXME("iface %p, index %u, texture %p stub.\n", iface, index, texture);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_draw_info_SetVertexShaderConstantBuffer(ID2D1DrawInfo *iface,
        const BYTE *buffer, UINT32 size)
{
    FIXME("iface %p, buffer %p, size %u stub.\n", iface, buffer, size);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_draw_info_SetPixelShader(ID2D1DrawInfo *iface,
        REFGUID id, D2D1_PIXEL_OPTIONS options)
{
    struct d2d_render_info *render_info = impl_from_ID2D1DrawInfo(iface);

    TRACE("iface %p, id %s, options %u.\n", iface, debugstr_guid(id), options);

    render_info->mask |= D2D_RENDER_INFO_PIXEL_SHADER;
    render_info->pixel_shader = *id;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_draw_info_SetVertexProcessing(ID2D1DrawInfo *iface,
        ID2D1VertexBuffer *buffer, D2D1_VERTEX_OPTIONS options,
        const D2D1_BLEND_DESCRIPTION *description, const D2D1_VERTEX_RANGE *range,
        const GUID *shader)
{
    FIXME("iface %p, buffer %p, options %#x, description %p, range %p, shader %s stub.\n",
            iface, buffer, options, description, range, debugstr_guid(shader));

    return E_NOTIMPL;
}

static const ID2D1DrawInfoVtbl d2d_draw_info_vtbl =
{
    d2d_draw_info_QueryInterface,
    d2d_draw_info_AddRef,
    d2d_draw_info_Release,
    d2d_draw_info_SetInputDescription,
    d2d_draw_info_SetOutputBuffer,
    d2d_draw_info_SetCached,
    d2d_draw_info_SetInstructionCountHint,
    d2d_draw_info_SetPixelShaderConstantBuffer,
    d2d_draw_info_SetResourceTexture,
    d2d_draw_info_SetVertexShaderConstantBuffer,
    d2d_draw_info_SetPixelShader,
    d2d_draw_info_SetVertexProcessing,
};

static HRESULT d2d_effect_render_info_create(struct d2d_render_info **obj)
{
    struct d2d_render_info *object;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    object->ID2D1DrawInfo_iface.lpVtbl = &d2d_draw_info_vtbl;
    object->refcount = 1;

    *obj = object;

    return S_OK;
}

HRESULT d2d_effect_create(struct d2d_device_context *context, const CLSID *effect_id,
        ID2D1Effect **effect)
{
    struct d2d_effect_context *effect_context;
    const struct d2d_effect_registration *reg;
    struct d2d_effect *object;
    UINT32 input_count;
    WCHAR clsidW[39];
    HRESULT hr;

    if (!(reg = d2d_factory_get_registered_effect(context->factory, effect_id)))
    {
        WARN("Effect id %s not found.\n", wine_dbgstr_guid(effect_id));
        return D2DERR_EFFECT_IS_NOT_REGISTERED;
    }

    if (!(effect_context = calloc(1, sizeof(*effect_context))))
        return E_OUTOFMEMORY;
    d2d_effect_context_init(effect_context, context);

    if (!(object = calloc(1, sizeof(*object))))
    {
        ID2D1EffectContext_Release(&effect_context->ID2D1EffectContext_iface);
        return E_OUTOFMEMORY;
    }

    object->ID2D1Effect_iface.lpVtbl = &d2d_effect_vtbl;
    object->ID2D1Image_iface.lpVtbl = &d2d_effect_image_vtbl;
    object->refcount = 1;
    object->effect_context = effect_context;

    /* Create properties */
    d2d_effect_duplicate_properties(object, &object->properties, reg->properties);

    StringFromGUID2(effect_id, clsidW, ARRAY_SIZE(clsidW));
    d2d_effect_properties_add(&object->properties, L"CLSID", D2D1_PROPERTY_CLSID, D2D1_PROPERTY_TYPE_CLSID, clsidW);
    d2d_effect_properties_add(&object->properties, L"Cached", D2D1_PROPERTY_CACHED, D2D1_PROPERTY_TYPE_BOOL, L"false");
    d2d_effect_properties_add(&object->properties, L"Precision", D2D1_PROPERTY_PRECISION, D2D1_PROPERTY_TYPE_ENUM, L"0");

    /* Sync instance input count with default input count from the description. */
    d2d_effect_get_value(object, D2D1_PROPERTY_INPUTS, D2D1_PROPERTY_TYPE_ARRAY, (BYTE *)&input_count, sizeof(input_count));
    d2d_effect_set_input_count(object, input_count);

    if (FAILED(hr = d2d_transform_graph_create(input_count, &object->graph)))
    {
        ID2D1Effect_Release(&object->ID2D1Effect_iface);
        return hr;
    }

    if (FAILED(hr = reg->factory((IUnknown **)&object->impl)))
    {
        WARN("Failed to create implementation object, hr %#lx.\n", hr);
        ID2D1Effect_Release(&object->ID2D1Effect_iface);
        return hr;
    }

    if (FAILED(hr = ID2D1EffectImpl_Initialize(object->impl, &effect_context->ID2D1EffectContext_iface,
            &object->graph->ID2D1TransformGraph_iface)))
    {
        WARN("Failed to initialize effect, hr %#lx.\n", hr);
        ID2D1Effect_Release(&object->ID2D1Effect_iface);
        return hr;
    }

    *effect = &object->ID2D1Effect_iface;

    TRACE("Created effect %p.\n", *effect);

    return S_OK;
}

enum fx_shader
{
    FX_SAMPLE, FX_BLUR, FX_MATRIX, FX_PAIR, FX_BLEND, FX_FLOOD, FX_CURVE, FX_SPECULAR, FX_SHADER_COUNT
};

C_ASSERT(FX_SHADER_COUNT == D2D_EFFECT_SHADER_COUNT);

static const char fx_hlsl[] =
"cbuffer cb : register(b0) { float4 c[16]; };\n"
"Texture2D t0 : register(t0);\n"
"Texture2D t1 : register(t1);\n"
"SamplerState s0 : register(s0);\n"
"float4 vs(uint id : SV_VertexID) : SV_Position\n"
"{\n"
"    return float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0.0, 1.0);\n"
"}\n"
"float4 ps_sample(float4 pos : SV_Position) : SV_Target\n"
"{\n"
"    float2 p = pos.xy + c[0].xy;\n"
"    float2 q = float2(dot(c[1].xy, p) + c[1].z, dot(c[2].xy, p) + c[2].z);\n"
"    float2 size = c[4].zw - c[4].xy;\n"
"    float2 n;\n"
"    float4 r;\n"
"    float w = 1.0 + dot(c[7].xy, p) + c[7].z;\n"
"    if (w <= 0.0) return float4(0, 0, 0, 0);\n"
"    q /= w;\n"
"    if (p.x < c[5].x || p.y < c[5].y || p.x > c[5].z || p.y > c[5].w) return float4(0, 0, 0, 0);\n"
"    if (c[3].x > 0.5)\n"
"    {\n"
"        n = (q - c[4].xy) / size;\n"
"        if (c[3].x > 2.5) n.x = 1.0 - abs(frac(n.x * 0.5) * 2.0 - 1.0);\n"
"        else if (c[3].x > 1.5) n.x = frac(n.x);\n"
"        if (c[3].z > 2.5) n.y = 1.0 - abs(frac(n.y * 0.5) * 2.0 - 1.0);\n"
"        else if (c[3].z > 1.5) n.y = frac(n.y);\n"
"        q = c[4].xy + clamp(n * size, float2(0.5, 0.5), size - 0.5);\n"
"    }\n"
"    r = t0.SampleLevel(s0, (q - c[6].xy) / c[6].zw, 0);\n"
"    if (c[3].y > 0.5 && all(q >= c[6].xy) && all(q <= c[6].xy + c[6].zw)) r.a = 1.0;\n"
"    return r;\n"
"}\n"
"float4 ps_blur(float4 pos : SV_Position) : SV_Target\n"
"{\n"
"    float2 p = pos.xy + c[0].xy;\n"
"    float4 sum = float4(0, 0, 0, 0);\n"
"    float total = 0.0;\n"
"    int radius = (int)c[1].w;\n"
"    int i;\n"
"    [loop] for (i = -radius; i <= radius; ++i)\n"
"    {\n"
"        float w = exp(-(float)(i * i) / (2.0 * c[1].z * c[1].z));\n"
"        sum += w * t0.SampleLevel(s0, (p + c[1].xy * (float)i - c[6].xy) / c[6].zw, 0);\n"
"        total += w;\n"
"    }\n"
"    return sum / total;\n"
"}\n"
"float4 ps_matrix(float4 pos : SV_Position) : SV_Target\n"
"{\n"
"    float4 v = t0.Load(int3(pos.xy, 0));\n"
"    float4 r;\n"
"    if (c[6].x > 1.5) return float4(v.rgb * v.a, v.a);\n"
"    if (c[6].x < 0.5 && v.a > 0.0) v.rgb /= v.a;\n"
"    r = v.r * c[1] + v.g * c[2] + v.b * c[3] + v.a * c[4] + c[5];\n"
"    if (c[6].y > 0.5) r = saturate(r);\n"
"    r.a = saturate(r.a);\n"
"    if (c[6].x < 0.5) r.rgb *= r.a;\n"
"    return r;\n"
"}\n"
"float4 ps_pair(float4 pos : SV_Position) : SV_Target\n"
"{\n"
"    float4 d = t0.Load(int3(pos.xy, 0));\n"
"    float4 s = t1.Load(int3(pos.xy, 0));\n"
"    float4 r;\n"
"    if (c[2].x > 1.5)\n"
"    {\n"
"        r = c[3].x * d * s + c[3].y * d + c[3].z * s + c[3].w;\n"
"        if (c[2].y > 0.5) r = saturate(r);\n"
"        return r;\n"
"    }\n"
"    if (c[2].x > 0.5) return saturate(s * (c[1].x + c[1].y * d.a) + d * (c[1].z + c[1].w * s.a));\n"
"    return s * (c[1].x + c[1].y * d.a) + d * (c[1].z + c[1].w * s.a);\n"
"}\n"
"float lum(float3 v) { return dot(v, float3(0.3, 0.59, 0.11)); }\n"
"float3 clip_colour(float3 v)\n"
"{\n"
"    float l = lum(v), n = min(v.r, min(v.g, v.b)), x = max(v.r, max(v.g, v.b));\n"
"    if (n < 0.0) v = l + (v - l) * l / (l - n);\n"
"    if (x > 1.0) v = l + (v - l) * (1.0 - l) / (x - l);\n"
"    return v;\n"
"}\n"
"float3 set_lum(float3 v, float l) { return clip_colour(v + (l - lum(v))); }\n"
"float sat(float3 v) { return max(v.r, max(v.g, v.b)) - min(v.r, min(v.g, v.b)); }\n"
"float3 set_sat(float3 v, float s)\n"
"{\n"
"    float n = min(v.r, min(v.g, v.b)), x = max(v.r, max(v.g, v.b));\n"
"    return x > n ? (v - n) * s / (x - n) : float3(0, 0, 0);\n"
"}\n"
"float dodge(float b, float s) { return b == 0.0 ? 0.0 : s >= 1.0 ? 1.0 : min(1.0, b / (1.0 - s)); }\n"
"float burn(float b, float s) { return b >= 1.0 ? 1.0 : s <= 0.0 ? 0.0 : 1.0 - min(1.0, (1.0 - b) / s); }\n"
"float overlay_hard(float b, float s) { return s <= 0.5 ? 2.0 * b * s : 1.0 - 2.0 * (1.0 - b) * (1.0 - s); }\n"
"float soft(float b, float s)\n"
"{\n"
"    float d = b <= 0.25 ? ((16.0 * b - 12.0) * b + 4.0) * b : sqrt(b);\n"
"    return s <= 0.5 ? b - (1.0 - 2.0 * s) * b * (1.0 - b) : b + (2.0 * s - 1.0) * (d - b);\n"
"}\n"
"float vivid(float b, float s) { return s <= 0.5 ? burn(b, 2.0 * s) : dodge(b, 2.0 * s - 1.0); }\n"
"float pin(float b, float s) { return s <= 0.5 ? min(b, 2.0 * s) : max(b, 2.0 * s - 1.0); }\n"
"#define EACH(f) B = float3(f(Cb.r, Cs.r), f(Cb.g, Cs.g), f(Cb.b, Cs.b))\n"
"float4 ps_blend(float4 pos : SV_Position) : SV_Target\n"
"{\n"
"    float4 d = t0.Load(int3(pos.xy, 0));\n"
"    float4 s = t1.Load(int3(pos.xy, 0));\n"
"    float3 Cb = d.a > 0.0 ? saturate(d.rgb / d.a) : float3(0, 0, 0);\n"
"    float3 Cs = s.a > 0.0 ? saturate(s.rgb / s.a) : float3(0, 0, 0);\n"
"    float3 B = Cs;\n"
"    int mode = (int)c[2].x;\n"
"    float a;\n"
"    if (mode == 4)\n"
"    {\n"
"        float n = frac(sin(dot(pos.xy, float2(12.9898, 78.233))) * 43758.5453);\n"
"        return n < s.a ? float4(Cs, 1.0) : d;\n"
"    }\n"
"    if (mode == 0) B = Cb * Cs;\n"
"    else if (mode == 1) B = Cb + Cs - Cb * Cs;\n"
"    else if (mode == 2) B = min(Cb, Cs);\n"
"    else if (mode == 3) B = max(Cb, Cs);\n"
"    else if (mode == 5) EACH(burn);\n"
"    else if (mode == 6) B = max(Cb + Cs - 1.0, 0.0);\n"
"    else if (mode == 7) B = lum(Cs) < lum(Cb) ? Cs : Cb;\n"
"    else if (mode == 8) B = lum(Cs) > lum(Cb) ? Cs : Cb;\n"
"    else if (mode == 9) EACH(dodge);\n"
"    else if (mode == 10) B = min(Cb + Cs, 1.0);\n"
"    else if (mode == 11) B = float3(overlay_hard(Cs.r, Cb.r), overlay_hard(Cs.g, Cb.g), overlay_hard(Cs.b, Cb.b));\n"
"    else if (mode == 12) EACH(soft);\n"
"    else if (mode == 13) EACH(overlay_hard);\n"
"    else if (mode == 14) EACH(vivid);\n"
"    else if (mode == 15) B = saturate(Cb + 2.0 * Cs - 1.0);\n"
"    else if (mode == 16) EACH(pin);\n"
"    else if (mode == 17) B = step(1.0, Cb + Cs);\n"
"    else if (mode == 18) B = abs(Cb - Cs);\n"
"    else if (mode == 19) B = Cb + Cs - 2.0 * Cb * Cs;\n"
"    else if (mode == 20) B = set_lum(set_sat(Cs, sat(Cb)), lum(Cb));\n"
"    else if (mode == 21) B = set_lum(set_sat(Cb, sat(Cs)), lum(Cb));\n"
"    else if (mode == 22) B = set_lum(Cs, lum(Cb));\n"
"    else if (mode == 23) B = set_lum(Cb, lum(Cs));\n"
"    else if (mode == 24) B = max(Cb - Cs, 0.0);\n"
"    else if (mode == 25) B = float3(Cs.r > 0.0 ? min(Cb.r / Cs.r, 1.0) : 1.0,\n"
"            Cs.g > 0.0 ? min(Cb.g / Cs.g, 1.0) : 1.0, Cs.b > 0.0 ? min(Cb.b / Cs.b, 1.0) : 1.0);\n"
"    a = s.a + d.a * (1.0 - s.a);\n"
"    return float4((1.0 - d.a) * s.rgb + (1.0 - s.a) * d.rgb + s.a * d.a * B, a);\n"
"}\n"
"float4 ps_flood(float4 pos : SV_Position) : SV_Target\n"
"{\n"
"    return c[1];\n"
"}\n"
"float4 ps_curve(float4 pos : SV_Position) : SV_Target\n"
"{\n"
"    float4 v = t0.Load(int3(pos.xy, 0));\n"
"    if (c[2].x > 0.5) return float4(c[3].rgb, 1.0) * (c[3].a * v.a);\n"
"    if (v.a > 0.0) v.rgb /= v.a;\n"
"    v.rgb = saturate(c[1].y + (v.rgb - c[1].x) * (c[1].w - c[1].y) / max(c[1].z - c[1].x, 0.00001));\n"
"    v.rgb *= v.a;\n"
"    return v;\n"
"}\n"
"float height(float2 p)\n"
"{\n"
"    p = clamp(p, c[4].xy + 0.5, c[4].zw - 0.5);\n"
"    return t0.SampleLevel(s0, (p - c[6].xy) / c[6].zw, 0).a * c[2].y;\n"
"}\n"
"float4 ps_specular(float4 pos : SV_Position) : SV_Target\n"
"{\n"
"    float2 p = pos.xy + c[0].xy, k = c[2].zw;\n"
"    float a = height(p - k), b = height(p - float2(0, k.y)), d = height(p + float2(k.x, -k.y));\n"
"    float e = height(p - float2(k.x, 0)), f = height(p + float2(k.x, 0));\n"
"    float g = height(p + float2(-k.x, k.y)), h = height(p + float2(0, k.y)), i = height(p + k);\n"
"    float3 n = normalize(float3((a + 2.0 * e + g - d - 2.0 * f - i) / (4.0 * k.x),\n"
"            (a + 2.0 * b + d - g - 2.0 * h - i) / (4.0 * k.y), 1.0));\n"
"    float3 l = normalize(c[1].xyz - float3(p, height(p)));\n"
"    float3 v = saturate(c[2].x * pow(saturate(dot(n, normalize(l + float3(0, 0, 1)))), c[1].w) * c[3].rgb);\n"
"    return float4(v, max(v.r, max(v.g, v.b)));\n"
"}\n";

enum fx_kind
{
    FX_UNKNOWN, FX_BITMAP_NODE, FX_GAUSSIAN, FX_DIRECTIONAL, FX_SHADOW, FX_COLOR_MATRIX, FX_SATURATION, FX_GRAYSCALE,
    FX_HUE, FX_PREMULTIPLY, FX_BRIGHTNESS, FX_BLEND_NODE, FX_COMPOSITE, FX_ARITHMETIC, FX_CROP, FX_SCALE, FX_AFFINE,
    FX_FLOOD_NODE, FX_TILE, FX_BORDER, FX_3D, FX_3D_PERSPECTIVE, FX_POINT_SPECULAR, FX_LIST
};

struct fx_target
{
    ID3D11Texture2D *texture;
    ID3D11ShaderResourceView *srv;
    ID3D11RenderTargetView *rtv;
    RECT region;
};

struct fx_run
{
    struct d2d_device_context *context;
    ID3D11DeviceContext1 *d3d;
    ID3D11Buffer *cb;
    ID3D11SamplerState *linear, *point;
    float scale;
    unsigned int depth;
};

#define FX_INFINITE 1000000
#define FX_LIMIT 4096

static void fx_target_release(struct fx_target *t)
{
    if (t->rtv) ID3D11RenderTargetView_Release(t->rtv);
    if (t->srv) ID3D11ShaderResourceView_Release(t->srv);
    if (t->texture) ID3D11Texture2D_Release(t->texture);
    memset(t, 0, sizeof(*t));
}

static HRESULT fx_target_create(struct fx_run *run, const RECT *region, struct fx_target *t)
{
    D3D11_TEXTURE2D_DESC desc = {0};
    HRESULT hr;

    memset(t, 0, sizeof(*t));
    t->region = *region;
    desc.Width = min(max(region->right - region->left, 1), FX_LIMIT);
    desc.Height = min(max(region->bottom - region->top, 1), FX_LIMIT);
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if (FAILED(hr = ID3D11Device1_CreateTexture2D(run->context->d3d_device, &desc, NULL, &t->texture))
            || FAILED(hr = ID3D11Device1_CreateShaderResourceView(run->context->d3d_device,
                    (ID3D11Resource *)t->texture, NULL, &t->srv))
            || FAILED(hr = ID3D11Device1_CreateRenderTargetView(run->context->d3d_device,
                    (ID3D11Resource *)t->texture, NULL, &t->rtv)))
        fx_target_release(t);
    return hr;
}

static HRESULT fx_shaders(struct d2d_device_context *context)
{
    static const char *const entries[FX_SHADER_COUNT] =
    {
        "ps_sample", "ps_blur", "ps_matrix", "ps_pair", "ps_blend", "ps_flood", "ps_curve", "ps_specular",
    };
    struct d2d_device *device = context->device;
    ID3D10Blob *code, *errors;
    unsigned int i;
    HRESULT hr;

    for (i = 0; i <= FX_SHADER_COUNT; ++i)
    {
        if (i < FX_SHADER_COUNT ? !!device->effect_ps[i] : !!device->effect_vs)
            continue;
        errors = NULL;
        if (FAILED(hr = D3DCompile(fx_hlsl, sizeof(fx_hlsl) - 1, "d2d effects", NULL, NULL,
                i < FX_SHADER_COUNT ? entries[i] : "vs", i < FX_SHADER_COUNT ? "ps_4_0" : "vs_4_0", 0, 0, &code, &errors)))
        {
            ERR("Failed to compile an effect shader, hr %#lx: %s\n", hr,
                    errors ? (const char *)ID3D10Blob_GetBufferPointer(errors) : "");
            if (errors)
                ID3D10Blob_Release(errors);
            return hr;
        }
        if (errors)
            ID3D10Blob_Release(errors);
        if (i < FX_SHADER_COUNT)
            hr = ID3D11Device1_CreatePixelShader(context->d3d_device, ID3D10Blob_GetBufferPointer(code),
                    ID3D10Blob_GetBufferSize(code), NULL, &device->effect_ps[i]);
        else
            hr = ID3D11Device1_CreateVertexShader(context->d3d_device, ID3D10Blob_GetBufferPointer(code),
                    ID3D10Blob_GetBufferSize(code), NULL, &device->effect_vs);
        ID3D10Blob_Release(code);
        if (FAILED(hr))
            return hr;
    }
    return S_OK;
}

static void fx_pass(struct fx_run *run, enum fx_shader shader, float c[16][4], ID3D11ShaderResourceView *t0,
        ID3D11ShaderResourceView *t1, ID3D11SamplerState *sampler, struct fx_target *out)
{
    ID3D11ShaderResourceView *views[2] = {t0, t1}, *none[2] = {NULL, NULL};
    D3D11_VIEWPORT vp = {0};

    c[0][0] = out->region.left;
    c[0][1] = out->region.top;
    vp.Width = min(max(out->region.right - out->region.left, 1), FX_LIMIT);
    vp.Height = min(max(out->region.bottom - out->region.top, 1), FX_LIMIT);
    vp.MaxDepth = 1.0f;
    if (!sampler)
        sampler = run->linear;
    ID3D11DeviceContext1_UpdateSubresource(run->d3d, (ID3D11Resource *)run->cb, 0, NULL, c, 0, 0);
    ID3D11DeviceContext1_IASetPrimitiveTopology(run->d3d, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext1_VSSetShader(run->d3d, run->context->device->effect_vs, NULL, 0);
    ID3D11DeviceContext1_PSSetShader(run->d3d, run->context->device->effect_ps[shader], NULL, 0);
    ID3D11DeviceContext1_PSSetConstantBuffers(run->d3d, 0, 1, &run->cb);
    ID3D11DeviceContext1_PSSetShaderResources(run->d3d, 0, 2, none);
    ID3D11DeviceContext1_OMSetRenderTargets(run->d3d, 1, &out->rtv, NULL);
    ID3D11DeviceContext1_PSSetShaderResources(run->d3d, 0, 2, views);
    ID3D11DeviceContext1_PSSetSamplers(run->d3d, 0, 1, &sampler);
    ID3D11DeviceContext1_RSSetViewports(run->d3d, 1, &vp);
    ID3D11DeviceContext1_Draw(run->d3d, 3, 0);
    ID3D11DeviceContext1_PSSetShaderResources(run->d3d, 0, 2, none);
    ID3D11DeviceContext1_OMSetRenderTargets(run->d3d, 0, NULL, NULL);
}

static struct d2d_effect *fx_effect_from_image(ID2D1Image *image)
{
    ID2D1Effect *iface;

    if (FAILED(ID2D1Image_QueryInterface(image, &IID_ID2D1Effect, (void **)&iface)))
        return NULL;
    ID2D1Effect_Release(iface);
    return impl_from_ID2D1Effect(iface);
}

static enum fx_kind fx_kind(ID2D1Image *image)
{
    static const struct
    {
        const CLSID *clsid;
        enum fx_kind kind;
    }
    kinds[] =
    {
        {&CLSID_D2D1GaussianBlur, FX_GAUSSIAN},
        {&CLSID_D2D1DirectionalBlur, FX_DIRECTIONAL},
        {&CLSID_D2D1Shadow, FX_SHADOW},
        {&CLSID_D2D1ColorMatrix, FX_COLOR_MATRIX},
        {&CLSID_D2D1Saturation, FX_SATURATION},
        {&CLSID_D2D1Grayscale, FX_GRAYSCALE},
        {&CLSID_D2D1HueRotation, FX_HUE},
        {&CLSID_D2D1Premultiply, FX_PREMULTIPLY},
        {&CLSID_D2D1Brightness, FX_BRIGHTNESS},
        {&CLSID_D2D1Blend, FX_BLEND_NODE},
        {&CLSID_D2D1Composite, FX_COMPOSITE},
        {&CLSID_D2D1ArithmeticComposite, FX_ARITHMETIC},
        {&CLSID_D2D1Crop, FX_CROP},
        {&CLSID_D2D1Scale, FX_SCALE},
        {&CLSID_D2D12DAffineTransform, FX_AFFINE},
        {&CLSID_D2D1Flood, FX_FLOOD_NODE},
        {&CLSID_D2D1Tile, FX_TILE},
        {&CLSID_D2D1Border, FX_BORDER},
        {&CLSID_D2D1Atlas, FX_CROP},
        {&CLSID_D2D13DTransform, FX_3D},
        {&CLSID_D2D13DPerspectiveTransform, FX_3D_PERSPECTIVE},
        {&CLSID_D2D1PointSpecular, FX_POINT_SPECULAR},
    };
    struct d2d_effect *effect;
    ID2D1Bitmap *bitmap;
    CLSID clsid = {0};
    unsigned int i;

    if (SUCCEEDED(ID2D1Image_QueryInterface(image, &IID_ID2D1Bitmap, (void **)&bitmap)))
    {
        ID2D1Bitmap_Release(bitmap);
        return FX_BITMAP_NODE;
    }
    {
        ID2D1CommandList *list;

        if (SUCCEEDED(ID2D1Image_QueryInterface(image, &IID_ID2D1CommandList, (void **)&list)))
        {
            ID2D1CommandList_Release(list);
            return FX_LIST;
        }
    }
    if (!(effect = fx_effect_from_image(image)))
        return FX_UNKNOWN;
    d2d_effect_get_value(effect, D2D1_PROPERTY_CLSID, D2D1_PROPERTY_TYPE_CLSID, (BYTE *)&clsid, sizeof(clsid));
    for (i = 0; i < ARRAY_SIZE(kinds); ++i)
        if (IsEqualGUID(&clsid, kinds[i].clsid))
            return kinds[i].kind;
    ERR("Effect %s is not implemented.\n", debugstr_guid(&clsid));
    return FX_UNKNOWN;
}

static void fx_value(struct d2d_effect *effect, unsigned int index, D2D1_PROPERTY_TYPE type, void *value,
        unsigned int size)
{
    BYTE buffer[sizeof(D2D_MATRIX_5X4_F)];

    if (SUCCEEDED(d2d_effect_get_value(effect, index, type, buffer, size)))
        memcpy(value, buffer, size);
}

static float fx_float(struct d2d_effect *effect, unsigned int index, float value)
{
    fx_value(effect, index, D2D1_PROPERTY_TYPE_FLOAT, &value, sizeof(value));
    return value;
}

static unsigned int fx_enum(struct d2d_effect *effect, unsigned int index, unsigned int value)
{
    fx_value(effect, index, D2D1_PROPERTY_TYPE_ENUM, &value, sizeof(value));
    return value;
}

static void fx_rect_value(struct d2d_effect *effect, float scale, float *rect)
{
    unsigned int i;

    fx_value(effect, 0, D2D1_PROPERTY_TYPE_VECTOR4, rect, 4 * sizeof(float));
    for (i = 0; i < 4; ++i)
        rect[i] = rect[i] * scale;
}

static LONG fx_coord(float v)
{
    if (!(v > -FX_INFINITE)) return -FX_INFINITE;
    if (!(v < FX_INFINITE)) return FX_INFINITE;
    return v;
}

static void fx_transform(struct fx_run *run, struct d2d_effect *effect, enum fx_kind kind, D2D1_MATRIX_3X2_F *m)
{
    memset(m, 0, sizeof(*m));
    m->_11 = m->_22 = 1.0f;
    if (kind == FX_AFFINE)
    {
        fx_value(effect, D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, D2D1_PROPERTY_TYPE_MATRIX_3X2, m, sizeof(*m));
    }
    else
    {
        D2D_VECTOR_2F scale = {1.0f, 1.0f}, centre = {0.0f, 0.0f};

        fx_value(effect, D2D1_SCALE_PROP_SCALE, D2D1_PROPERTY_TYPE_VECTOR2, &scale, sizeof(scale));
        fx_value(effect, D2D1_SCALE_PROP_CENTER_POINT, D2D1_PROPERTY_TYPE_VECTOR2, &centre, sizeof(centre));
        m->_11 = scale.x;
        m->_22 = scale.y;
        m->_31 = centre.x * (1.0f - scale.x);
        m->_32 = centre.y * (1.0f - scale.y);
    }
    m->_31 *= run->scale;
    m->_32 *= run->scale;
}

static void fx_transform_rect(const D2D1_MATRIX_3X2_F *m, const RECT *in, RECT *out)
{
    float x, y, l = FX_INFINITE, t = FX_INFINITE, r = -FX_INFINITE, b = -FX_INFINITE;
    unsigned int i;

    for (i = 0; i < 4; ++i)
    {
        x = i & 1 ? in->right : in->left;
        y = i & 2 ? in->bottom : in->top;
        l = min(l, x * m->_11 + y * m->_21 + m->_31);
        r = max(r, x * m->_11 + y * m->_21 + m->_31);
        t = min(t, x * m->_12 + y * m->_22 + m->_32);
        b = max(b, x * m->_12 + y * m->_22 + m->_32);
    }
    SetRect(out, fx_coord(floorf(l)), fx_coord(floorf(t)), fx_coord(ceilf(r)), fx_coord(ceilf(b)));
}

static float fx_sigma(struct fx_run *run, struct d2d_effect *effect)
{
    float sigma = fx_float(effect, 0, 3.0f) * run->scale;

    return min(max(sigma, 0.0f), 250.0f);
}

static void fx_matrix_multiply(D2D_MATRIX_4X4_F *m, const D2D_MATRIX_4X4_F *b)
{
    D2D_MATRIX_4X4_F a = *m;
    const float *fa = &a._11, *fb = &b->_11;
    float *out = &m->_11;
    unsigned int i, j;

    for (i = 0; i < 4; ++i)
        for (j = 0; j < 4; ++j)
            out[4 * i + j] = fa[4 * i] * fb[j] + fa[4 * i + 1] * fb[4 + j]
                    + fa[4 * i + 2] * fb[8 + j] + fa[4 * i + 3] * fb[12 + j];
}

static void fx_matrix_translate(D2D_MATRIX_4X4_F *m, float x, float y, float z)
{
    D2D_MATRIX_4X4_F t = {{{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, x, y, z, 1.0f}}};

    fx_matrix_multiply(m, &t);
}

static void fx_matrix_rotate(D2D_MATRIX_4X4_F *m, unsigned int axis, float degrees)
{
    D2D_MATRIX_4X4_F r = {{{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f}}};
    float c = cosf(degrees * 3.14159265358979f / 180.0f), sn = sinf(degrees * 3.14159265358979f / 180.0f);
    unsigned int a = (axis + 1) % 3, b = (axis + 2) % 3;
    float *v = &r._11;

    v[4 * a + a] = v[4 * b + b] = c;
    v[4 * a + b] = sn;
    v[4 * b + a] = -sn;
    fx_matrix_multiply(m, &r);
}

static void fx_homography(struct fx_run *run, struct d2d_effect *effect, enum fx_kind kind, float h[3][3])
{
    D2D_MATRIX_4X4_F m = {{{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f}}};

    if (kind == FX_3D)
    {
        fx_value(effect, D2D1_3DTRANSFORM_PROP_TRANSFORM_MATRIX, D2D1_PROPERTY_TYPE_MATRIX_4X4, &m, sizeof(m));
    }
    else
    {
        float depth, origin[2] = {0}, local[3] = {0}, global[3] = {0}, centre[3] = {0}, angle[3] = {0};
        D2D_MATRIX_4X4_F projection = m;

        depth = fx_float(effect, D2D1_3DPERSPECTIVETRANSFORM_PROP_DEPTH, 1000.0f);
        fx_value(effect, D2D1_3DPERSPECTIVETRANSFORM_PROP_PERSPECTIVE_ORIGIN, D2D1_PROPERTY_TYPE_VECTOR2,
                origin, sizeof(origin));
        fx_value(effect, D2D1_3DPERSPECTIVETRANSFORM_PROP_LOCAL_OFFSET, D2D1_PROPERTY_TYPE_VECTOR3, local,
                sizeof(local));
        fx_value(effect, D2D1_3DPERSPECTIVETRANSFORM_PROP_GLOBAL_OFFSET, D2D1_PROPERTY_TYPE_VECTOR3, global,
                sizeof(global));
        fx_value(effect, D2D1_3DPERSPECTIVETRANSFORM_PROP_ROTATION_ORIGIN, D2D1_PROPERTY_TYPE_VECTOR3, centre,
                sizeof(centre));
        fx_value(effect, D2D1_3DPERSPECTIVETRANSFORM_PROP_ROTATION, D2D1_PROPERTY_TYPE_VECTOR3, angle,
                sizeof(angle));

        fx_matrix_translate(&m, local[0] - centre[0], local[1] - centre[1], local[2] - centre[2]);
        fx_matrix_rotate(&m, 0, angle[0]);
        fx_matrix_rotate(&m, 1, angle[1]);
        fx_matrix_rotate(&m, 2, angle[2]);
        fx_matrix_translate(&m, centre[0] + global[0] - origin[0], centre[1] + global[1] - origin[1],
                centre[2] + global[2]);
        if (depth > 0.0f)
            projection._34 = -1.0f / depth;
        fx_matrix_multiply(&m, &projection);
        fx_matrix_translate(&m, origin[0], origin[1], 0.0f);
    }

    h[0][0] = m._11; h[0][1] = m._12; h[0][2] = m._14 / run->scale;
    h[1][0] = m._21; h[1][1] = m._22; h[1][2] = m._24 / run->scale;
    h[2][0] = m._41 * run->scale; h[2][1] = m._42 * run->scale; h[2][2] = m._44;
}

static void fx_bounds(struct fx_run *run, ID2D1Image *image, RECT *bounds)
{
    enum fx_kind kind = image ? fx_kind(image) : FX_UNKNOWN;
    struct d2d_effect *effect;
    D2D1_MATRIX_3X2_F m;
    RECT other;
    unsigned int i;
    float rect[4];
    LONG radius;

    SetRectEmpty(bounds);
    if (run->depth > 32 || !image)
        return;
    if (kind == FX_BITMAP_NODE)
    {
        struct d2d_bitmap *bitmap;
        ID2D1Bitmap *iface;

        if (FAILED(ID2D1Image_QueryInterface(image, &IID_ID2D1Bitmap, (void **)&iface)))
            return;
        bitmap = unsafe_impl_from_ID2D1Bitmap(iface);
        SetRect(bounds, 0, 0, ceilf(bitmap->pixel_size.width * 96.0f / bitmap->dpi_x * run->scale - 0.01f),
                ceilf(bitmap->pixel_size.height * 96.0f / bitmap->dpi_y * run->scale - 0.01f));
        ID2D1Bitmap_Release(iface);
        return;
    }
    if (kind == FX_LIST)
    {
        SetRect(bounds, -FX_INFINITE, -FX_INFINITE, FX_INFINITE, FX_INFINITE);
        return;
    }
    if (!(effect = fx_effect_from_image(image)))
        return;

    ++run->depth;
    switch (kind)
    {
        case FX_FLOOD_NODE:
        case FX_TILE:
        case FX_BORDER:
            SetRect(bounds, -FX_INFINITE, -FX_INFINITE, FX_INFINITE, FX_INFINITE);
            break;

        case FX_GAUSSIAN:
        case FX_SHADOW:
        case FX_DIRECTIONAL:
            fx_bounds(run, effect->inputs[0], bounds);
            radius = ceilf(3.0f * fx_sigma(run, effect));
            if (kind == FX_SHADOW || !fx_enum(effect, kind == FX_GAUSSIAN ? 2 : 3, 0))
                InflateRect(bounds, radius, radius);
            break;

        case FX_BLEND_NODE:
        case FX_COMPOSITE:
        case FX_ARITHMETIC:
            for (i = 0; i < effect->input_count; ++i)
            {
                fx_bounds(run, effect->inputs[i], &other);
                if (IsRectEmpty(bounds))
                    *bounds = other;
                else if (!IsRectEmpty(&other))
                    SetRect(bounds, min(bounds->left, other.left), min(bounds->top, other.top),
                            max(bounds->right, other.right), max(bounds->bottom, other.bottom));
            }
            break;

        case FX_CROP:
            fx_bounds(run, effect->inputs[0], &other);
            fx_rect_value(effect, run->scale, rect);
            SetRect(bounds, max(other.left, fx_coord(floorf(rect[0]))), max(other.top, fx_coord(floorf(rect[1]))),
                    min(other.right, fx_coord(ceilf(rect[2]))), min(other.bottom, fx_coord(ceilf(rect[3]))));
            break;

        case FX_SCALE:
        case FX_AFFINE:
            fx_bounds(run, effect->inputs[0], &other);
            if (IsRectEmpty(&other))
                break;
            fx_transform(run, effect, kind, &m);
            fx_transform_rect(&m, &other, bounds);
            break;

        case FX_3D:
        case FX_3D_PERSPECTIVE:
        {
            float h[3][3], x, y, w, l = FX_INFINITE, t = FX_INFINITE, r = -FX_INFINITE, b = -FX_INFINITE;

            fx_bounds(run, effect->inputs[0], &other);
            if (IsRectEmpty(&other))
                break;
            fx_homography(run, effect, kind, h);
            for (i = 0; i < 4; ++i)
            {
                x = i & 1 ? other.right : other.left;
                y = i & 2 ? other.bottom : other.top;
                w = x * h[0][2] + y * h[1][2] + h[2][2];
                if (w <= 0.0001f)
                {
                    l = t = -FX_INFINITE;
                    r = b = FX_INFINITE;
                    break;
                }
                l = min(l, (x * h[0][0] + y * h[1][0] + h[2][0]) / w);
                r = max(r, (x * h[0][0] + y * h[1][0] + h[2][0]) / w);
                t = min(t, (x * h[0][1] + y * h[1][1] + h[2][1]) / w);
                b = max(b, (x * h[0][1] + y * h[1][1] + h[2][1]) / w);
            }
            SetRect(bounds, fx_coord(floorf(l)), fx_coord(floorf(t)), fx_coord(ceilf(r)), fx_coord(ceilf(b)));
            break;
        }

        default:
            fx_bounds(run, effect->inputs[0], bounds);
            break;
    }
    --run->depth;
}

static HRESULT fx_eval(struct fx_run *run, ID2D1Image *image, const RECT *region, struct fx_target *out);

static HRESULT fx_eval_bitmap(struct fx_run *run, ID2D1Image *image, const RECT *region, struct fx_target *out)
{
    float c[16][4] = {{0}};
    struct d2d_bitmap *bitmap;
    ID2D1Bitmap *iface;
    float sx, sy;
    HRESULT hr;

    if (FAILED(hr = ID2D1Image_QueryInterface(image, &IID_ID2D1Bitmap, (void **)&iface)))
        return hr;
    bitmap = unsafe_impl_from_ID2D1Bitmap(iface);
    ID2D1Bitmap_Release(iface);
    if (!bitmap->srv || bitmap == run->context->target.bitmap)
        return E_INVALIDARG;
    if (FAILED(hr = fx_target_create(run, region, out)))
        return hr;

    sx = bitmap->dpi_x / 96.0f / run->scale;
    sy = bitmap->dpi_y / 96.0f / run->scale;
    c[1][0] = sx;
    c[2][1] = sy;
    c[3][1] = bitmap->format.alphaMode == D2D1_ALPHA_MODE_IGNORE;
    c[5][0] = c[5][1] = -FX_INFINITE;
    c[5][2] = c[5][3] = FX_INFINITE;
    c[6][2] = bitmap->pixel_size.width;
    c[6][3] = bitmap->pixel_size.height;
    fx_pass(run, FX_SAMPLE, c, bitmap->srv, NULL, NULL, out);
    return S_OK;
}

static HRESULT fx_eval_list(struct fx_run *run, ID2D1Image *image, const RECT *region, struct fx_target *out)
{
    ID2D1Device6 *device = &run->context->device->ID2D1Device6_iface;
    D2D1_BITMAP_PROPERTIES1 desc = {{DXGI_FORMAT_R16G16B16A16_FLOAT, D2D1_ALPHA_MODE_PREMULTIPLIED}};
    D2D1_MATRIX_3X2_F base = {{{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f}}};
    D2D1_COLOR_F transparent = {0.0f, 0.0f, 0.0f, 0.0f};
    struct d2d_bitmap *bitmap = NULL;
    ID2D1DeviceContext *context = NULL;
    ID2D1CommandList *list;
    IDXGISurface *surface = NULL;
    struct d2d_device_context *impl;
    HRESULT hr;

    if (FAILED(hr = ID2D1Image_QueryInterface(image, &IID_ID2D1CommandList, (void **)&list)))
        return hr;
    if (FAILED(hr = fx_target_create(run, region, out)))
        goto done;
    if (FAILED(hr = ID2D1Device6_CreateDeviceContext(device, D2D1_DEVICE_CONTEXT_OPTIONS_NONE, (ID2D1DeviceContext6 **)&context)))
        goto done;
    impl = CONTAINING_RECORD((ID2D1DeviceContext6 *)context, struct d2d_device_context, ID2D1DeviceContext6_iface);
    if (FAILED(hr = ID3D11Texture2D_QueryInterface(out->texture, &IID_IDXGISurface, (void **)&surface)))
        goto done;
    desc.dpiX = desc.dpiY = run->context->drawing_state.unitMode == D2D1_UNIT_MODE_PIXELS ? 96.0f : run->context->desc.dpiX;
    desc.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
    if (FAILED(hr = d2d_bitmap_create_shared(impl, &IID_IDXGISurface, surface, &desc, &bitmap)))
        goto done;
    ID2D1DeviceContext_SetDpi(context, desc.dpiX, desc.dpiY);
    ID2D1DeviceContext_SetTarget(context, (ID2D1Image *)&bitmap->ID2D1Bitmap1_iface);
    base._31 = -region->left / run->scale;
    base._32 = -region->top / run->scale;
    ID2D1DeviceContext_BeginDraw(context);
    ID2D1DeviceContext_Clear(context, &transparent);
    hr = d2d_command_list_replay(list, context, &base);
    if (SUCCEEDED(hr))
        hr = ID2D1DeviceContext_EndDraw(context, NULL, NULL);
    else
        ID2D1DeviceContext_EndDraw(context, NULL, NULL);

done:
    if (bitmap) ID2D1Bitmap1_Release(&bitmap->ID2D1Bitmap1_iface);
    if (surface) IDXGISurface_Release(surface);
    if (context) ID2D1DeviceContext_Release(context);
    ID2D1CommandList_Release(list);
    if (FAILED(hr))
        fx_target_release(out);
    return hr;
}

static void fx_sample_constants(float c[16][4], const struct fx_target *in)
{
    c[1][0] = c[2][1] = 1.0f;
    c[5][0] = c[5][1] = -FX_INFINITE;
    c[5][2] = c[5][3] = FX_INFINITE;
    c[6][0] = in->region.left;
    c[6][1] = in->region.top;
    c[6][2] = max(in->region.right - in->region.left, 1);
    c[6][3] = max(in->region.bottom - in->region.top, 1);
}

static HRESULT fx_blur_pass(struct fx_run *run, const struct fx_target *in, const RECT *region, float dx, float dy,
        float sigma, struct fx_target *out)
{
    float c[16][4] = {{0}};
    HRESULT hr;

    if (FAILED(hr = fx_target_create(run, region, out)))
        return hr;
    c[1][0] = dx;
    c[1][1] = dy;
    c[1][2] = max(sigma, 0.1f);
    c[1][3] = sigma > 0.0f ? ceilf(3.0f * sigma) : 0;
    c[6][0] = in->region.left;
    c[6][1] = in->region.top;
    c[6][2] = max(in->region.right - in->region.left, 1);
    c[6][3] = max(in->region.bottom - in->region.top, 1);
    fx_pass(run, FX_BLUR, c, in->srv, NULL, NULL, out);
    return S_OK;
}

static HRESULT fx_eval_blur(struct fx_run *run, struct d2d_effect *effect, enum fx_kind kind, const RECT *region,
        struct fx_target *out)
{
    float sigma = fx_sigma(run, effect), angle;
    struct fx_target source = {0}, middle = {0};
    LONG radius = ceilf(3.0f * sigma);
    RECT needed = *region, bounds, wide;
    float c[16][4] = {{0}};
    unsigned int border;
    HRESULT hr;

    InflateRect(&needed, radius, radius);
    if (kind == FX_DIRECTIONAL)
    {
        angle = fx_float(effect, 1, 0.0f) * (float)(M_PI / 180.0);
        if (FAILED(hr = fx_eval(run, effect->inputs[0], &needed, &source)))
            return hr;
        hr = fx_blur_pass(run, &source, region, cosf(angle), -sinf(angle), sigma, out);
        fx_target_release(&source);
        return hr;
    }

    border = kind == FX_GAUSSIAN ? fx_enum(effect, 2, 0) : 0;
    if (border)
    {
        struct fx_target inner = {0};

        fx_bounds(run, effect->inputs[0], &bounds);
        if (bounds.right - bounds.left < FX_LIMIT && bounds.bottom - bounds.top < FX_LIMIT && !IsRectEmpty(&bounds))
        {
            if (FAILED(hr = fx_eval(run, effect->inputs[0], &bounds, &inner)))
                return hr;
            if (SUCCEEDED(hr = fx_target_create(run, &needed, &source)))
            {
                fx_sample_constants(c, &inner);
                c[3][0] = 1.0f;
                c[4][0] = bounds.left;
                c[4][1] = bounds.top;
                c[4][2] = bounds.right;
                c[4][3] = bounds.bottom;
                fx_pass(run, FX_SAMPLE, c, inner.srv, NULL, NULL, &source);
            }
            fx_target_release(&inner);
            if (FAILED(hr))
                return hr;
        }
    }
    if (!source.srv && FAILED(hr = fx_eval(run, effect->inputs[0], &needed, &source)))
        return hr;

    wide = *region;
    InflateRect(&wide, 0, radius);
    if (SUCCEEDED(hr = fx_blur_pass(run, &source, &wide, 1.0f, 0.0f, sigma, &middle)))
        hr = fx_blur_pass(run, &middle, region, 0.0f, 1.0f, sigma, out);
    fx_target_release(&source);
    fx_target_release(&middle);
    return hr;
}

static void fx_luminance_matrix(float c[16][4], float s)
{
    static const float w[3] = {0.213f, 0.715f, 0.072f};
    unsigned int i, j;

    for (i = 0; i < 3; ++i)
        for (j = 0; j < 3; ++j)
            c[1 + i][j] = w[i] * (1.0f - s) + (i == j ? s : 0.0f);
    c[4][3] = 1.0f;
}

static HRESULT fx_eval_colour(struct fx_run *run, struct d2d_effect *effect, enum fx_kind kind, const RECT *region,
        struct fx_target *out)
{
    float c[16][4] = {{0}};
    struct fx_target source;
    enum fx_shader shader = FX_MATRIX;
    HRESULT hr;

    if (FAILED(hr = fx_eval(run, effect->inputs[0], region, &source)))
        return hr;
    if (FAILED(hr = fx_target_create(run, region, out)))
    {
        fx_target_release(&source);
        return hr;
    }

    c[6][1] = 1.0f;
    switch (kind)
    {
        case FX_COLOR_MATRIX:
        {
            D2D_MATRIX_5X4_F m = {._11 = 1.0f, ._22 = 1.0f, ._33 = 1.0f, ._44 = 1.0f};
            BOOL clamp = FALSE;

            fx_value(effect, D2D1_COLORMATRIX_PROP_COLOR_MATRIX, D2D1_PROPERTY_TYPE_MATRIX_5X4, &m, sizeof(m));
            fx_value(effect, D2D1_COLORMATRIX_PROP_CLAMP_OUTPUT, D2D1_PROPERTY_TYPE_BOOL, &clamp, sizeof(clamp));
            memcpy(c[1], m.m, sizeof(m));
            c[6][0] = fx_enum(effect, D2D1_COLORMATRIX_PROP_ALPHA_MODE,
                    D2D1_COLORMATRIX_ALPHA_MODE_PREMULTIPLIED) == D2D1_COLORMATRIX_ALPHA_MODE_STRAIGHT;
            c[6][1] = clamp;
            break;
        }

        case FX_SATURATION:
            fx_luminance_matrix(c, fx_float(effect, 0, 0.5f));
            break;

        case FX_GRAYSCALE:
            fx_luminance_matrix(c, 0.0f);
            break;

        case FX_HUE:
        {
            static const float w[3] = {0.213f, 0.715f, 0.072f};
            static const float k[3][3] = {{-0.213f, 0.143f, -0.787f}, {-0.715f, 0.140f, 0.715f}, {0.928f, -0.283f, 0.072f}};
            float angle = fx_float(effect, 0, 0.0f) * (float)(M_PI / 180.0);
            unsigned int i, j;

            for (i = 0; i < 3; ++i)
                for (j = 0; j < 3; ++j)
                    c[1 + i][j] = w[i] + cosf(angle) * ((i == j) - w[i]) + sinf(angle) * k[i][j];
            c[4][3] = 1.0f;
            break;
        }

        case FX_PREMULTIPLY:
            c[6][0] = 2.0f;
            break;

        case FX_BRIGHTNESS:
        {
            D2D_VECTOR_2F white = {1.0f, 1.0f}, black = {0.0f, 0.0f};

            fx_value(effect, D2D1_BRIGHTNESS_PROP_WHITE_POINT, D2D1_PROPERTY_TYPE_VECTOR2, &white, sizeof(white));
            fx_value(effect, D2D1_BRIGHTNESS_PROP_BLACK_POINT, D2D1_PROPERTY_TYPE_VECTOR2, &black, sizeof(black));
            c[1][0] = black.x;
            c[1][1] = black.y;
            c[1][2] = white.x;
            c[1][3] = white.y;
            shader = FX_CURVE;
            break;
        }

        default:
            break;
    }

    fx_pass(run, shader, c, source.srv, NULL, NULL, out);
    fx_target_release(&source);
    return hr;
}

static void fx_composite_factors(D2D1_COMPOSITE_MODE mode, float *f)
{
    static const float factors[][4] =
    {
        [D2D1_COMPOSITE_MODE_SOURCE_OVER]         = {1.0f, 0.0f, 1.0f, -1.0f},
        [D2D1_COMPOSITE_MODE_DESTINATION_OVER]    = {1.0f, -1.0f, 1.0f, 0.0f},
        [D2D1_COMPOSITE_MODE_SOURCE_IN]           = {0.0f, 1.0f, 0.0f, 0.0f},
        [D2D1_COMPOSITE_MODE_DESTINATION_IN]      = {0.0f, 0.0f, 0.0f, 1.0f},
        [D2D1_COMPOSITE_MODE_SOURCE_OUT]          = {1.0f, -1.0f, 0.0f, 0.0f},
        [D2D1_COMPOSITE_MODE_DESTINATION_OUT]     = {0.0f, 0.0f, 1.0f, -1.0f},
        [D2D1_COMPOSITE_MODE_SOURCE_ATOP]         = {0.0f, 1.0f, 1.0f, -1.0f},
        [D2D1_COMPOSITE_MODE_DESTINATION_ATOP]    = {1.0f, -1.0f, 0.0f, 1.0f},
        [D2D1_COMPOSITE_MODE_XOR]                 = {1.0f, -1.0f, 1.0f, -1.0f},
        [D2D1_COMPOSITE_MODE_PLUS]                = {1.0f, 0.0f, 1.0f, 0.0f},
        [D2D1_COMPOSITE_MODE_SOURCE_COPY]         = {1.0f, 0.0f, 0.0f, 0.0f},
        [D2D1_COMPOSITE_MODE_BOUNDED_SOURCE_COPY] = {1.0f, 0.0f, 0.0f, 0.0f},
    };

    if (mode >= ARRAY_SIZE(factors))
        mode = D2D1_COMPOSITE_MODE_SOURCE_OVER;
    memcpy(f, factors[mode], sizeof(factors[mode]));
}

static HRESULT fx_eval_pairs(struct fx_run *run, struct d2d_effect *effect, enum fx_kind kind, const RECT *region,
        struct fx_target *out)
{
    struct fx_target result, source, next;
    float c[16][4] = {{0}};
    D2D1_COMPOSITE_MODE mode;
    unsigned int i;
    HRESULT hr;

    if (!effect->input_count)
        return E_INVALIDARG;
    if (FAILED(hr = fx_eval(run, effect->inputs[0], region, &result)))
        return hr;

    if (kind == FX_BLEND_NODE)
    {
        c[2][0] = fx_enum(effect, D2D1_BLEND_PROP_MODE, D2D1_BLEND_MODE_MULTIPLY);
    }
    else if (kind == FX_ARITHMETIC)
    {
        D2D_VECTOR_4F k = {1.0f, 0.0f, 0.0f, 0.0f};
        BOOL clamp = FALSE;

        fx_value(effect, D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS, D2D1_PROPERTY_TYPE_VECTOR4, &k, sizeof(k));
        fx_value(effect, D2D1_ARITHMETICCOMPOSITE_PROP_CLAMP_OUTPUT, D2D1_PROPERTY_TYPE_BOOL, &clamp, sizeof(clamp));
        c[2][0] = 2.0f;
        c[2][1] = clamp;
        memcpy(c[3], &k, sizeof(k));
    }
    else
    {
        mode = fx_enum(effect, D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_SOURCE_OVER);
        if (mode == D2D1_COMPOSITE_MODE_MASK_INVERT)
        {
            fx_target_release(&result);
            ERR("Composite mode mask-invert is not implemented.\n");
            return E_NOTIMPL;
        }
        fx_composite_factors(mode, c[1]);
        c[2][0] = mode == D2D1_COMPOSITE_MODE_PLUS;
    }

    for (i = 1; i < effect->input_count; ++i)
    {
        if (FAILED(hr = fx_eval(run, effect->inputs[i], region, &source)))
            break;
        if (SUCCEEDED(hr = fx_target_create(run, region, &next)))
            fx_pass(run, kind == FX_BLEND_NODE ? FX_BLEND : FX_PAIR, c, result.srv, source.srv, NULL, &next);
        fx_target_release(&source);
        if (FAILED(hr))
            break;
        fx_target_release(&result);
        result = next;
    }
    if (FAILED(hr))
        fx_target_release(&result);
    else
        *out = result;
    return hr;
}

static HRESULT fx_eval_geometry(struct fx_run *run, struct d2d_effect *effect, enum fx_kind kind, const RECT *region,
        struct fx_target *out)
{
    struct fx_target source = {0};
    D2D1_MATRIX_3X2_F m = {{{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f}}}, inverse;
    float c[16][4] = {{0}};
    ID3D11SamplerState *sampler = NULL;
    RECT needed = *region, bounds;
    unsigned int wrap = 0;
    float rect[4], det;
    HRESULT hr;

    if (kind == FX_SCALE || kind == FX_AFFINE)
    {
        fx_transform(run, effect, kind, &m);
        det = m._11 * m._22 - m._12 * m._21;
        if (!det)
            return fx_target_create(run, region, out);
        inverse._11 = m._22 / det;
        inverse._12 = -m._12 / det;
        inverse._21 = -m._21 / det;
        inverse._22 = m._11 / det;
        inverse._31 = -(m._31 * inverse._11 + m._32 * inverse._21);
        inverse._32 = -(m._31 * inverse._12 + m._32 * inverse._22);
        fx_transform_rect(&inverse, region, &needed);
        InflateRect(&needed, 2, 2);
        fx_bounds(run, effect->inputs[0], &bounds);
        InflateRect(&bounds, 2, 2);
        if (!IntersectRect(&needed, &needed, &bounds))
            return fx_target_create(run, region, out);
        if (kind == FX_AFFINE ? fx_enum(effect, D2D1_2DAFFINETRANSFORM_PROP_INTERPOLATION_MODE, 1) == 0
                : fx_enum(effect, D2D1_SCALE_PROP_INTERPOLATION_MODE, 1) == 0)
            sampler = run->point;
    }
    else if (kind == FX_TILE || kind == FX_BORDER)
    {
        if (kind == FX_TILE)
        {
            fx_rect_value(effect, run->scale, rect);
            SetRect(&needed, floorf(rect[0]), floorf(rect[1]), ceilf(rect[2]), ceilf(rect[3]));
            wrap = 2;
        }
        else
        {
            fx_bounds(run, effect->inputs[0], &needed);
        }
        if (IsRectEmpty(&needed) || needed.right - needed.left > FX_LIMIT || needed.bottom - needed.top > FX_LIMIT)
            return fx_target_create(run, region, out);
    }

    if (FAILED(hr = fx_eval(run, effect->inputs[0], &needed, &source)))
        return hr;
    if (FAILED(hr = fx_target_create(run, region, out)))
    {
        fx_target_release(&source);
        return hr;
    }

    fx_sample_constants(c, &source);
    if (kind == FX_SCALE || kind == FX_AFFINE)
    {
        c[1][0] = inverse._11;
        c[1][1] = inverse._21;
        c[1][2] = inverse._31;
        c[2][0] = inverse._12;
        c[2][1] = inverse._22;
        c[2][2] = inverse._32;
    }
    else if (kind == FX_CROP)
    {
        fx_rect_value(effect, run->scale, rect);
        memcpy(c[5], rect, sizeof(rect));
    }
    else
    {
        c[4][0] = needed.left;
        c[4][1] = needed.top;
        c[4][2] = needed.right;
        c[4][3] = needed.bottom;
        c[3][0] = c[3][2] = wrap;
        if (kind == FX_BORDER)
        {
            c[3][0] = 1.0f + fx_enum(effect, D2D1_BORDER_PROP_EDGE_MODE_X, 0);
            c[3][2] = 1.0f + fx_enum(effect, D2D1_BORDER_PROP_EDGE_MODE_Y, 0);
        }
    }
    fx_pass(run, FX_SAMPLE, c, source.srv, NULL, sampler, out);
    fx_target_release(&source);
    return S_OK;
}

static HRESULT fx_eval_3d(struct fx_run *run, struct d2d_effect *effect, enum fx_kind kind, const RECT *region,
        struct fx_target *out)
{
    float c[16][4] = {{0}}, h[3][3], inv[3][3], det;
    ID3D11SamplerState *sampler = NULL;
    struct fx_target source = {0};
    unsigned int i, j;
    RECT needed;
    HRESULT hr;

    fx_homography(run, effect, kind, h);
    det = h[0][0] * (h[1][1] * h[2][2] - h[1][2] * h[2][1]) - h[0][1] * (h[1][0] * h[2][2] - h[1][2] * h[2][0])
            + h[0][2] * (h[1][0] * h[2][1] - h[1][1] * h[2][0]);
    fx_bounds(run, effect->inputs[0], &needed);
    needed.left = max(needed.left, -FX_LIMIT / 2);
    needed.top = max(needed.top, -FX_LIMIT / 2);
    needed.right = min(needed.right, needed.left + FX_LIMIT);
    needed.bottom = min(needed.bottom, needed.top + FX_LIMIT);
    if (fabsf(det) < 1e-12f || IsRectEmpty(&needed))
        return fx_target_create(run, region, out);
    for (i = 0; i < 3; ++i)
        for (j = 0; j < 3; ++j)
            inv[j][i] = (h[(i + 1) % 3][(j + 1) % 3] * h[(i + 2) % 3][(j + 2) % 3]
                    - h[(i + 1) % 3][(j + 2) % 3] * h[(i + 2) % 3][(j + 1) % 3]) / det;
    InflateRect(&needed, 1, 1);
    if (FAILED(hr = fx_eval(run, effect->inputs[0], &needed, &source)))
        return hr;
    if (FAILED(hr = fx_target_create(run, region, out)))
    {
        fx_target_release(&source);
        return hr;
    }
    if (!fx_enum(effect, 0, 1))
        sampler = run->point;
    fx_sample_constants(c, &source);
    c[1][0] = inv[0][0]; c[1][1] = inv[1][0]; c[1][2] = inv[2][0];
    c[2][0] = inv[0][1]; c[2][1] = inv[1][1]; c[2][2] = inv[2][1];
    c[7][0] = inv[0][2]; c[7][1] = inv[1][2]; c[7][2] = inv[2][2] - 1.0f;
    fx_pass(run, FX_SAMPLE, c, source.srv, NULL, sampler, out);
    fx_target_release(&source);
    return S_OK;
}

static HRESULT fx_eval_specular(struct fx_run *run, struct d2d_effect *effect, const RECT *region,
        struct fx_target *out)
{
    float light[3] = {0}, colour[3] = {1.0f, 1.0f, 1.0f}, unit[2] = {1.0f, 1.0f}, c[16][4] = {{0}};
    struct fx_target source = {0};
    RECT needed = *region, bounds;
    HRESULT hr;

    fx_value(effect, D2D1_POINTSPECULAR_PROP_LIGHT_POSITION, D2D1_PROPERTY_TYPE_VECTOR3, light, sizeof(light));
    fx_value(effect, D2D1_POINTSPECULAR_PROP_COLOR, D2D1_PROPERTY_TYPE_VECTOR3, colour, sizeof(colour));
    fx_value(effect, D2D1_POINTSPECULAR_PROP_KERNEL_UNIT_LENGTH, D2D1_PROPERTY_TYPE_VECTOR2, unit, sizeof(unit));
    unit[0] = min(max(unit[0] * run->scale, 0.01f), 100.0f);
    unit[1] = min(max(unit[1] * run->scale, 0.01f), 100.0f);

    fx_bounds(run, effect->inputs[0], &bounds);
    InflateRect(&needed, ceilf(unit[0]) + 1, ceilf(unit[1]) + 1);
    if (!IntersectRect(&needed, &needed, &bounds))
        return fx_target_create(run, region, out);
    if (FAILED(hr = fx_eval(run, effect->inputs[0], &needed, &source)))
        return hr;
    if (FAILED(hr = fx_target_create(run, region, out)))
    {
        fx_target_release(&source);
        return hr;
    }
    fx_sample_constants(c, &source);
    c[1][0] = light[0] * run->scale;
    c[1][1] = light[1] * run->scale;
    c[1][2] = light[2] * run->scale;
    c[1][3] = fx_float(effect, D2D1_POINTSPECULAR_PROP_SPECULAR_EXPONENT, 1.0f);
    c[2][0] = fx_float(effect, D2D1_POINTSPECULAR_PROP_SPECULAR_CONSTANT, 1.0f);
    c[2][1] = fx_float(effect, D2D1_POINTSPECULAR_PROP_SURFACE_SCALE, 1.0f) * run->scale;
    c[2][2] = unit[0];
    c[2][3] = unit[1];
    memcpy(c[3], colour, sizeof(colour));
    c[4][0] = needed.left;
    c[4][1] = needed.top;
    c[4][2] = needed.right;
    c[4][3] = needed.bottom;
    fx_pass(run, FX_SPECULAR, c, source.srv, NULL, NULL, out);
    fx_target_release(&source);
    return S_OK;
}

static HRESULT fx_eval(struct fx_run *run, ID2D1Image *image, const RECT *region, struct fx_target *out)
{
    enum fx_kind kind = image ? fx_kind(image) : FX_UNKNOWN;
    float c[16][4] = {{0}};
    struct d2d_effect *effect;
    HRESULT hr;

    memset(out, 0, sizeof(*out));
    if (!image)
        return fx_target_create(run, region, out);
    if (kind == FX_BITMAP_NODE)
        return fx_eval_bitmap(run, image, region, out);
    if (kind == FX_UNKNOWN || run->depth > 32)
        return E_NOTIMPL;
    if (kind == FX_LIST)
        return fx_eval_list(run, image, region, out);
    effect = fx_effect_from_image(image);

    ++run->depth;
    switch (kind)
    {
        case FX_GAUSSIAN:
        case FX_DIRECTIONAL:
            hr = fx_eval_blur(run, effect, kind, region, out);
            break;

        case FX_SHADOW:
        {
            D2D_VECTOR_4F colour = {0.0f, 0.0f, 0.0f, 1.0f};
            struct fx_target blurred;

            fx_value(effect, D2D1_SHADOW_PROP_COLOR, D2D1_PROPERTY_TYPE_VECTOR4, &colour, sizeof(colour));
            if (FAILED(hr = fx_eval_blur(run, effect, kind, region, &blurred)))
                break;
            if (SUCCEEDED(hr = fx_target_create(run, region, out)))
            {
                c[2][0] = 1.0f;
                memcpy(c[3], &colour, sizeof(colour));
                fx_pass(run, FX_CURVE, c, blurred.srv, NULL, NULL, out);
            }
            fx_target_release(&blurred);
            break;
        }

        case FX_FLOOD_NODE:
        {
            D2D_VECTOR_4F colour = {0.0f, 0.0f, 0.0f, 1.0f};

            fx_value(effect, D2D1_FLOOD_PROP_COLOR, D2D1_PROPERTY_TYPE_VECTOR4, &colour, sizeof(colour));
            if (FAILED(hr = fx_target_create(run, region, out)))
                break;
            c[1][0] = colour.x * colour.w;
            c[1][1] = colour.y * colour.w;
            c[1][2] = colour.z * colour.w;
            c[1][3] = colour.w;
            fx_pass(run, FX_FLOOD, c, NULL, NULL, NULL, out);
            break;
        }

        case FX_BLEND_NODE:
        case FX_COMPOSITE:
        case FX_ARITHMETIC:
            hr = fx_eval_pairs(run, effect, kind, region, out);
            break;

        case FX_CROP:
        case FX_SCALE:
        case FX_AFFINE:
        case FX_TILE:
        case FX_BORDER:
            hr = fx_eval_geometry(run, effect, kind, region, out);
            break;

        case FX_3D:
        case FX_3D_PERSPECTIVE:
            hr = fx_eval_3d(run, effect, kind, region, out);
            break;

        case FX_POINT_SPECULAR:
            hr = fx_eval_specular(run, effect, region, out);
            break;

        default:
            hr = fx_eval_colour(run, effect, kind, region, out);
            break;
    }
    --run->depth;
    return hr;
}

HRESULT d2d_effect_render(struct d2d_device_context *context, ID2D1Image *image, const D2D1_RECT_F *wanted,
        BOOL unbounded, struct d2d_bitmap **bitmap, D2D1_POINT_2F *origin)
{
    D3D11_SAMPLER_DESC sampler = {0};
    D3D11_BUFFER_DESC buffer = {0};
    D2D1_BITMAP_PROPERTIES1 desc = {{0}};
    ID3DDeviceContextState *previous;
    struct fx_target result = {0};
    struct fx_run run = {context};
    IDXGISurface *surface;
    RECT region, bounds;
    float dpi_x, dpi_y;
    HRESULT hr;

    *bitmap = NULL;
    dpi_x = context->desc.dpiX;
    dpi_y = context->desc.dpiY;
    run.scale = context->drawing_state.unitMode == D2D1_UNIT_MODE_PIXELS ? 1.0f : dpi_x / 96.0f;

    if (FAILED(hr = fx_shaders(context)))
        return hr;

    fx_bounds(&run, image, &bounds);
    SetRect(&region, fx_coord(floorf(wanted->left * run.scale)), fx_coord(floorf(wanted->top * run.scale)),
            fx_coord(ceilf(wanted->right * run.scale)), fx_coord(ceilf(wanted->bottom * run.scale)));
    if (fx_kind(image) == FX_UNKNOWN)
        return E_NOTIMPL;
    if (unbounded ? IsRectEmpty(&region) : !IntersectRect(&region, &region, &bounds))
        return S_FALSE;
    region.right = min(region.right, region.left + FX_LIMIT);
    region.bottom = min(region.bottom, region.top + FX_LIMIT);

    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(hr = ID3D11Device1_CreateSamplerState(context->d3d_device, &sampler, &run.linear)))
        return hr;
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    buffer.ByteWidth = 16 * 4 * sizeof(float);
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(hr = ID3D11Device1_CreateSamplerState(context->d3d_device, &sampler, &run.point))
            || FAILED(hr = ID3D11Device1_CreateBuffer(context->d3d_device, &buffer, NULL, &run.cb)))
        goto done;

    if (context->cs)
        EnterCriticalSection(context->cs);
    ID3D11Device1_GetImmediateContext1(context->d3d_device, &run.d3d);
    ID3D11DeviceContext1_SwapDeviceContextState(run.d3d, context->d3d_state, &previous);
    ID3D11DeviceContext1_ClearState(run.d3d);

    hr = fx_eval(&run, image, &region, &result);

    ID3D11DeviceContext1_ClearState(run.d3d);
    ID3D11DeviceContext1_SwapDeviceContextState(run.d3d, previous, NULL);
    ID3D11DeviceContext1_Release(run.d3d);
    ID3DDeviceContextState_Release(previous);
    if (context->cs)
        LeaveCriticalSection(context->cs);

    if (SUCCEEDED(hr) && SUCCEEDED(hr = ID3D11Texture2D_QueryInterface(result.texture, &IID_IDXGISurface,
            (void **)&surface)))
    {
        desc.pixelFormat.format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        desc.dpiX = dpi_x;
        desc.dpiY = dpi_y;
        hr = d2d_bitmap_create_shared(context, &IID_IDXGISurface, surface, &desc, bitmap);
        IDXGISurface_Release(surface);
        origin->x = region.left / run.scale;
        origin->y = region.top / run.scale;
    }
    fx_target_release(&result);

done:
    if (run.cb) ID3D11Buffer_Release(run.cb);
    if (run.linear) ID3D11SamplerState_Release(run.linear);
    if (run.point) ID3D11SamplerState_Release(run.point);
    return hr;
}

