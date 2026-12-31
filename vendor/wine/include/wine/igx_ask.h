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

#ifndef __WINE_IGX_ASK_H
#define __WINE_IGX_ASK_H

#include <stdio.h>
#include <windef.h>
#include <winbase.h>

static inline BOOL igx_app_opens( const WCHAR *what )
{
    static LONG count;
    WCHAR dir[MAX_PATH], tmp[MAX_PATH + 48], req[MAX_PATH + 48], *p;
    char *text = NULL, *path = NULL;
    HANDLE file;
    DWORD len, written;
    BOOL ret = FALSE;

    len = GetEnvironmentVariableW( L"IGAMECX_ASK_DIR", dir, ARRAY_SIZE(dir) );
    if (!len || len >= ARRAY_SIZE(dir) || dir[0] != '/') return FALSE;
    for (p = dir; *p; p++) if (*p == '/') *p = '\\';

    if (!wcsnicmp( what, L"http://", 7 ) || !wcsnicmp( what, L"https://", 8 ) || !wcsnicmp( what, L"mailto:", 7 ))
    {
        len = WideCharToMultiByte( CP_UTF8, 0, what, -1, NULL, 0, NULL, NULL );
        if (!(text = HeapAlloc( GetProcessHeap(), 0, len + 8 ))) return FALSE;
        strcpy( text, "open\t" );
        WideCharToMultiByte( CP_UTF8, 0, what, -1, text + 5, len, NULL, NULL );
    }
    else
    {
        if (GetFileAttributesW( what ) == INVALID_FILE_ATTRIBUTES || !(path = wine_get_unix_file_name( what ))) return FALSE;
        if ((text = HeapAlloc( GetProcessHeap(), 0, strlen(path) + 8 ))) sprintf( text, "open\t%s", path );
        HeapFree( GetProcessHeap(), 0, path );
        if (!text) return FALSE;
    }

    len = InterlockedIncrement( &count );
    swprintf( tmp, ARRAY_SIZE(tmp), L"\\\\?\\unix%s\\%lu-o%lu.tmp", dir, GetCurrentProcessId(), len );
    swprintf( req, ARRAY_SIZE(req), L"\\\\?\\unix%s\\%lu-o%lu.req", dir, GetCurrentProcessId(), len );
    if (!strpbrk( text + 5, "\t\r\n" ) &&
        (file = CreateFileW( tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, 0 )) != INVALID_HANDLE_VALUE)
    {
        ret = WriteFile( file, text, strlen(text), &written, NULL ) && written == strlen(text);
        CloseHandle( file );
        ret = ret && MoveFileExW( tmp, req, MOVEFILE_REPLACE_EXISTING );
        if (!ret) DeleteFileW( tmp );
    }
    HeapFree( GetProcessHeap(), 0, text );
    return ret;
}

#endif
