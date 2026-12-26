/*
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#ifndef __IGX_COVERED_WINDOW_H
#define __IGX_COVERED_WINDOW_H

struct covered_window
{
    LONG ref;
    HWND window;
    BOOL covered;
    BOOL keep_rect;
    BOOL no_zorder;
    BOOL quiet;
    LONG style, exstyle;
    RECT rect;
};

struct window_change
{
    struct covered_window *w;
    HANDLE previous;
    BOOL cover;
    RECT output;
};

static inline struct covered_window *covered_window_create( HWND window )
{
    struct covered_window *w = calloc( 1, sizeof(*w) );

    if (w)
    {
        w->ref = 1;
        w->window = window;
    }
    return w;
}

static inline void covered_window_release( struct covered_window *w )
{
    if (w && !InterlockedDecrement( &w->ref )) free( w );
}

static inline LONG fullscreen_style( LONG style )
{
    return (style | WS_POPUP | WS_SYSMENU) & ~(WS_CAPTION | WS_THICKFRAME);
}

static inline LONG fullscreen_exstyle( LONG exstyle )
{
    return exstyle & ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE);
}

static inline void set_styles( HWND window, LONG style, LONG exstyle )
{
    SetWindowLongW( window, GWL_STYLE, style );
    SetWindowLongW( window, GWL_EXSTYLE, exstyle );
}

static LRESULT CALLBACK quiet_window_proc( HWND window, UINT message, WPARAM wparam, LPARAM lparam )
{
    return IsWindowUnicode( window ) ? DefWindowProcW( window, message, wparam, lparam )
                                     : DefWindowProcA( window, message, wparam, lparam );
}

static void change_window( struct covered_window *w, BOOL cover, const RECT *output )
{
    LONG style = GetWindowLongW( w->window, GWL_STYLE ), exstyle = GetWindowLongW( w->window, GWL_EXSTYLE );
    const RECT *rect = cover ? output : &w->rect;
    UINT flags = SWP_FRAMECHANGED | SWP_NOACTIVATE;
    HWND after = HWND_TOPMOST;
    BOOL unicode = IsWindowUnicode( w->window );
    LONG_PTR proc = 0;

    if (!cover && !w->covered) return;
    if (w->quiet && GetWindowThreadProcessId( w->window, NULL ) == GetCurrentThreadId())
        proc = unicode ? SetWindowLongPtrW( w->window, GWLP_WNDPROC, (LONG_PTR)quiet_window_proc )
                       : SetWindowLongPtrA( w->window, GWLP_WNDPROC, (LONG_PTR)quiet_window_proc );
    if (cover)
    {
        if (!w->covered)
        {
            w->style = style;
            w->exstyle = exstyle;
            GetWindowRect( w->window, &w->rect );
            w->covered = TRUE;
            set_styles( w->window, fullscreen_style( style ), fullscreen_exstyle( exstyle ) );
        }
        flags |= w->no_zorder ? SWP_NOZORDER : SWP_SHOWWINDOW;
    }
    else
    {
        w->covered = FALSE;
        if (w->keep_rect) flags |= SWP_NOMOVE | SWP_NOSIZE;
        if (w->no_zorder) flags |= SWP_NOZORDER;
        if (!(w->exstyle & WS_EX_TOPMOST)) after = HWND_NOTOPMOST;
        w->style ^= (w->style ^ style) & WS_VISIBLE;
        w->exstyle ^= (w->exstyle ^ exstyle) & WS_EX_TOPMOST;
        if (style == fullscreen_style( w->style ) && exstyle == fullscreen_exstyle( w->exstyle ))
            set_styles( w->window, w->style, w->exstyle );
    }
    SetWindowPos( w->window, after, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top, flags );
    if (proc)
    {
        if (unicode) SetWindowLongPtrW( w->window, GWLP_WNDPROC, proc );
        else SetWindowLongPtrA( w->window, GWLP_WNDPROC, proc );
    }
}

static DWORD WINAPI window_change_thread( void *arg )
{
    struct window_change *change = arg;

    if (change->previous)
    {
        WaitForSingleObject( change->previous, INFINITE );
        CloseHandle( change->previous );
    }
    change_window( change->w, change->cover, &change->output );
    covered_window_release( change->w );
    free( change );
    return 0;
}

static HRESULT covered_window_change( struct covered_window *w, HANDLE *last, BOOL cover, const RECT *output )
{
    HANDLE previous = InterlockedExchangePointer( last, NULL ), thread;
    struct window_change *change;
    HMODULE module;
    MSG msg;

    if (GetWindowThreadProcessId( w->window, NULL ) == GetCurrentThreadId())
    {
        if (previous)
        {
            while (MsgWaitForMultipleObjects( 1, &previous, FALSE, INFINITE, QS_SENDMESSAGE ) == WAIT_OBJECT_0 + 1)
                PeekMessageW( &msg, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE );
            CloseHandle( previous );
        }
        change_window( w, cover, output );
        return S_OK;
    }

    if ((change = malloc( sizeof(*change) )))
    {
        InterlockedIncrement( &w->ref );
        change->w = w;
        change->previous = previous;
        change->cover = cover;
        if (output) change->output = *output;
        GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            (const WCHAR *)window_change_thread, &module );
        if ((thread = CreateThread( NULL, 0, window_change_thread, change, 0, NULL )))
        {
            *last = thread;
            return S_OK;
        }
        covered_window_release( w );
        free( change );
    }
    *last = previous;
    return E_OUTOFMEMORY;
}

#endif
