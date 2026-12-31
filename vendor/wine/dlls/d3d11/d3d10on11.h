/*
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

#ifndef __WINE_D3D11_D3D10ON11_H
#define __WINE_D3D11_D3D10ON11_H

#include "d3d11_4.h"
#include "d3d10_1.h"

enum d3d10on11_kind
{
    D3D10ON11_buffer, D3D10ON11_tex1d, D3D10ON11_texture, D3D10ON11_tex3d,
    D3D10ON11_rtv, D3D10ON11_srv, D3D10ON11_dsv, D3D10ON11_uav,
    D3D10ON11_vs, D3D10ON11_ps, D3D10ON11_gs, D3D10ON11_hs, D3D10ON11_ds, D3D10ON11_cs,
    D3D10ON11_il, D3D10ON11_sampler, D3D10ON11_rs, D3D10ON11_dss, D3D10ON11_bs,
    D3D10ON11_query, D3D10ON11_predicate, D3D10ON11_cmdlist, D3D10ON11_ctxstate, D3D10ON11_fence, D3D10ON11_linkage,
};

struct d3d10on11_device
{
    const ID3D10Device1Vtbl *vtbl;
    ID3D11Device *d11;
    ID3D11DeviceContext *context;
    ID3D11Multithread *multithread;
    UINT flags;
    D3D10_FEATURE_LEVEL1 level;
    UINT so_offsets[D3D10_SO_BUFFER_SLOT_COUNT];
    UINT text_filter_width, text_filter_height;
};

const void *d3d10on11_face( enum d3d10on11_kind kind, REFIID riid );

void d3d10on11_device_init( struct d3d10on11_device *device, ID3D11Device *d11, ID3D11DeviceContext *context,
        ID3D11Multithread *multithread, UINT flags, D3D10_FEATURE_LEVEL1 level );

#endif
