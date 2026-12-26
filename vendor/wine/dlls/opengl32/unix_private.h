/*
 *    Copyright (c) 2000 Lionel Ulmer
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
#ifndef __WINE_OPENGL32_UNIX_PRIVATE_H
#define __WINE_OPENGL32_UNIX_PRIVATE_H

#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>
#include <pthread.h>

#include "ntstatus.h"
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "wingdi.h"
#include "ntgdi.h"

#include "wine/opengl_driver.h"
#ifdef WINE_UNIX_LIB
#include "wine/igamecx_guest_ptr.h"
#endif
#include "unix_thunks.h"

extern struct opengl_funcs null_opengl_funcs;

static inline const struct opengl_funcs *get_dc_funcs( HDC hdc )
{
    DWORD has_opengl;

    if (NtGdiGetDCDword( hdc, NtGdiHasOpenGL, &has_opengl ) && has_opengl)
        return __wine_get_opengl_driver( WINE_OPENGL_DRIVER_VERSION );

    RtlSetLastWin32Error( ERROR_INVALID_HANDLE );
    return &null_opengl_funcs;
}

static inline const struct opengl_funcs *get_pbuffer_funcs( HPBUFFERARB client_pbuffer )
{
    struct opengl_client_pbuffer *client = opengl_client_pbuffer_from_client( client_pbuffer );
    return client_pbuffer ? (struct opengl_funcs *)(UINT_PTR)client->unix_funcs : NULL;
}

static inline const struct opengl_funcs *get_context_funcs( HGLRC client_context )
{
    struct opengl_client_context *client = opengl_client_context_from_client( client_context );
    return client_context ? (struct opengl_funcs *)(UINT_PTR)client->unix_funcs : NULL;
}

static inline GLsync get_unix_sync( GLsync sync )
{
    return (GLsync)(UINT_PTR)sync->unix_handle;
}

#ifdef _WIN64

#define WOW64_VALUES   0
#define WOW64_POINTERS 1

extern void *wow64_buffer_pointer( TEB *teb, GLenum binding, PTR32 ptr );

static inline void *copy_wow64_ptr32s( TEB *teb, GLenum kind, PTR32 address, ULONG count )
{
    ULONG *ptrs = igamecx_guest_to_host32( address );
    void **tmp;

    if (!ptrs || !(tmp = calloc( count, sizeof(*tmp) ))) return NULL;
    while (count--)
    {
        if (kind == WOW64_VALUES) tmp[count] = ULongToPtr(ptrs[count]);
        else if (kind == WOW64_POINTERS) tmp[count] = igamecx_guest_to_host32( ptrs[count] );
        else tmp[count] = wow64_buffer_pointer( teb, kind, ptrs[count] );
    }
    return tmp;
}

static inline TEB *get_teb64( ULONG teb32 )
{
    TEB32 *teb32_ptr;

#ifdef WINE_UNIX_LIB
    teb32_ptr = igamecx_guest_to_host32( teb32 );
#else
    teb32_ptr = ULongToPtr( teb32 );
#endif
    return (TEB *)((char *)teb32_ptr + teb32_ptr->WowTebOffset);
}

extern NTSTATUS return_wow64_string( const void *str, PTR32 *wow64_str );

#endif

extern NTSTATUS process_attach( void *args );
extern NTSTATUS thread_attach( void *args );
extern NTSTATUS process_detach( void *args );
extern NTSTATUS thread_detach( void *args );
extern NTSTATUS set_root_context( void *args );
extern NTSTATUS get_pixel_formats( void *args );
extern void set_current_fbo( TEB *teb, GLenum target, GLuint framebuffer );
extern GLuint get_default_fbo( TEB *teb, GLenum target );
extern void push_default_fbo( TEB *teb );
extern void pop_default_fbo( TEB *teb );
extern void resolve_default_fbo( TEB *teb );

#endif /* __WINE_OPENGL32_UNIX_PRIVATE_H */
