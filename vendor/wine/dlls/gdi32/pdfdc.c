/*
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#include <zlib.h>
#include <stdio.h>

#include "gdi_private.h"
#include "winreg.h"
#include "winnls.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(gdi);

#define PDF_DPI 300
#define MAX_PAGES 2000

struct pdf
{
    HDC hdc;
    HBITMAP bitmap;
    BYTE *bits;
    int width, height;
    HANDLE file;
    ULONGLONG pos;
    ULONGLONG *offsets;
    unsigned int objects;
    unsigned int pages;
    BOOL failed;
    WCHAR path[MAX_PATH];
    WCHAR title[128];
};

static void page_size( const DEVMODEW *devmode, int *width, int *height )
{
    static const struct { short id, width, height; } papers[] =
    {
        { DMPAPER_LETTER, 2159, 2794 }, { DMPAPER_LEGAL, 2159, 3556 }, { DMPAPER_EXECUTIVE, 1842, 2667 },
        { DMPAPER_A3, 2970, 4200 }, { DMPAPER_A4, 2100, 2970 }, { DMPAPER_A5, 1480, 2100 }, { DMPAPER_A6, 1050, 1480 },
        { DMPAPER_B4, 2570, 3640 }, { DMPAPER_B5, 1820, 2570 }, { DMPAPER_JAPANESE_POSTCARD, 1000, 1480 },
    };
    int w = 2100, h = 2970, i;
    WCHAR measure[2];

    if (GetLocaleInfoW( LOCALE_USER_DEFAULT, LOCALE_IMEASURE, measure, 2 ) && measure[0] == '1') { w = 2159; h = 2794; }
    if (devmode)
    {
        if (devmode->dmFields & DM_PAPERSIZE)
            for (i = 0; i < ARRAY_SIZE(papers); i++)
                if (papers[i].id == devmode->dmPaperSize) { w = papers[i].width; h = papers[i].height; break; }
        if ((devmode->dmFields & (DM_PAPERWIDTH | DM_PAPERLENGTH)) == (DM_PAPERWIDTH | DM_PAPERLENGTH) &&
            devmode->dmPaperWidth > 0 && devmode->dmPaperLength > 0)
        {
            w = devmode->dmPaperWidth;
            h = devmode->dmPaperLength;
        }
        if ((devmode->dmFields & DM_ORIENTATION) && devmode->dmOrientation == DMORIENT_LANDSCAPE)
        {
            i = w; w = h; h = i;
        }
    }
    *width = MulDiv( w, PDF_DPI, 254 );
    *height = MulDiv( h, PDF_DPI, 254 );
}

static BOOL set_page( struct pdf *pdf, const DEVMODEW *devmode )
{
    BITMAPINFO info = {{ sizeof(info.bmiHeader) }};
    int width, height;
    HBITMAP bitmap;
    void *bits;

    page_size( devmode, &width, &height );
    if (pdf->bitmap && width == pdf->width && height == pdf->height) return TRUE;
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    if (!(bitmap = CreateDIBSection( pdf->hdc, &info, DIB_RGB_COLORS, &bits, NULL, 0 ))) return FALSE;
    SelectObject( pdf->hdc, bitmap );
    if (pdf->bitmap) DeleteObject( pdf->bitmap );
    pdf->bitmap = bitmap;
    pdf->bits = bits;
    pdf->width = width;
    pdf->height = height;
    memset( bits, 0xff, (SIZE_T)width * height * 4 );
    return TRUE;
}

struct pdf *pdf_create( const DEVMODEW *devmode )
{
    struct pdf *pdf;

    if (!(pdf = HeapAlloc( GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pdf) ))) return NULL;
    pdf->file = INVALID_HANDLE_VALUE;
    if (!(pdf->hdc = NtGdiCreateCompatibleDC( 0 )) || !set_page( pdf, devmode ))
    {
        if (pdf->hdc) DeleteDC( pdf->hdc );
        HeapFree( GetProcessHeap(), 0, pdf );
        return NULL;
    }
    return pdf;
}

HDC pdf_get_dc( struct pdf *pdf )
{
    return pdf->hdc;
}

BOOL pdf_reset( struct pdf *pdf, const DEVMODEW *devmode )
{
    return set_page( pdf, devmode );
}

static void put( struct pdf *pdf, const void *data, DWORD size )
{
    DWORD written;

    if (!WriteFile( pdf->file, data, size, &written, NULL ) || written != size) pdf->failed = TRUE;
    pdf->pos += written;
}

static void WINAPIV putf( struct pdf *pdf, const char *format, ... )
{
    char buffer[512];
    va_list args;
    int len;

    va_start( args, format );
    len = vsnprintf( buffer, sizeof(buffer), format, args );
    va_end( args );
    put( pdf, buffer, len );
}

static void start_object( struct pdf *pdf, unsigned int number )
{
    pdf->offsets[number - 1] = pdf->pos;
    if (number > pdf->objects) pdf->objects = number;
    putf( pdf, "%u 0 obj\n", number );
}

static void documents_path( WCHAR *path )
{
    DWORD size = MAX_PATH * sizeof(WCHAR);

    if (!RegGetValueW( HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders",
                       L"Personal", RRF_RT_REG_SZ, NULL, path, &size ) && path[0])
        return;
    if (!ExpandEnvironmentStringsW( L"%USERPROFILE%\\Documents", path, MAX_PATH )) path[0] = 0;
}

static HANDLE create_in_documents( struct pdf *pdf, const WCHAR *name )
{
    WCHAR dir[MAX_PATH], base[96];
    HANDLE file;
    int i, len = 0;

    for (; name && *name && len < ARRAY_SIZE(base) - 1; name++)
        base[len++] = (*name < 32 || wcschr( L"\\/:*?\"<>|", *name )) ? '_' : *name;
    while (len && (base[len - 1] == ' ' || base[len - 1] == '.')) len--;
    base[len] = 0;
    if (!len) lstrcpyW( base, L"print" );
    documents_path( dir );
    CreateDirectoryW( dir, NULL );
    for (i = 1; i < 1000; i++)
    {
        if (i == 1) swprintf( pdf->path, MAX_PATH, L"%s\\%s.pdf", dir, base );
        else swprintf( pdf->path, MAX_PATH, L"%s\\%s (%d).pdf", dir, base, i );
        file = CreateFileW( pdf->path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
        if (file != INVALID_HANDLE_VALUE || GetLastError() != ERROR_FILE_EXISTS) return file;
    }
    return INVALID_HANDLE_VALUE;
}

static void discard( struct pdf *pdf )
{
    if (pdf->file == INVALID_HANDLE_VALUE) return;
    CloseHandle( pdf->file );
    DeleteFileW( pdf->path );
    pdf->file = INVALID_HANDLE_VALUE;
}

INT pdf_start_doc( struct pdf *pdf, const WCHAR *name, const WCHAR *output )
{
    static LONG job;

    if (pdf->file != INVALID_HANDLE_VALUE) return SP_ERROR;
    if (!pdf->offsets && !(pdf->offsets = HeapAlloc( GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                    (3 * MAX_PAGES + 3) * sizeof(*pdf->offsets) )))
        return SP_ERROR;
    if (output && output[0] && wcsicmp( output, L"FILE:" ) && wcsicmp( output, L"PORTPROMPT:" ))
    {
        lstrcpynW( pdf->path, output, MAX_PATH );
        pdf->file = CreateFileW( output, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
    }
    else pdf->file = create_in_documents( pdf, name );
    if (pdf->file == INVALID_HANDLE_VALUE)
    {
        ERR( "iGameCX: cannot create the PDF file %s, error %lu\n", debugstr_w(pdf->path), GetLastError() );
        return SP_ERROR;
    }
    lstrcpynW( pdf->title, name ? name : L"", ARRAY_SIZE(pdf->title) );
    pdf->pos = 0;
    pdf->objects = 2;
    pdf->pages = 0;
    pdf->failed = FALSE;
    put( pdf, "%PDF-1.4\n%\xc3\xa9\xc3\xa9\n", 15 );
    return InterlockedIncrement( &job );
}

INT pdf_start_page( struct pdf *pdf )
{
    if (pdf->file == INVALID_HANDLE_VALUE) return SP_ERROR;
    memset( pdf->bits, 0xff, (SIZE_T)pdf->width * pdf->height * 4 );
    return 1;
}

static void *zlib_alloc( void *opaque, unsigned int items, unsigned int size )
{
    return HeapAlloc( GetProcessHeap(), 0, (SIZE_T)items * size );
}

static void zlib_free( void *opaque, void *ptr )
{
    HeapFree( GetProcessHeap(), 0, ptr );
}

static BYTE *compress_page( struct pdf *pdf, uLong *size )
{
    uLong raw = (uLong)pdf->width * pdf->height * 3, bound = raw + raw / 1000 + 1024;
    BYTE *out, *row;
    z_stream z = {0};
    int x, y, ret = Z_OK;

    row = HeapAlloc( GetProcessHeap(), 0, pdf->width * 3 );
    out = HeapAlloc( GetProcessHeap(), 0, bound );
    z.zalloc = zlib_alloc;
    z.zfree = zlib_free;
    if (!row || !out || deflateInit( &z, 4 ) != Z_OK)
    {
        HeapFree( GetProcessHeap(), 0, row );
        HeapFree( GetProcessHeap(), 0, out );
        return NULL;
    }
    z.next_out = out;
    z.avail_out = bound;
    for (y = 0; y < pdf->height && ret == Z_OK; y++)
    {
        const BYTE *src = pdf->bits + (SIZE_T)y * pdf->width * 4;

        for (x = 0; x < pdf->width; x++)
        {
            row[3 * x] = src[4 * x + 2];
            row[3 * x + 1] = src[4 * x + 1];
            row[3 * x + 2] = src[4 * x];
        }
        z.next_in = row;
        z.avail_in = pdf->width * 3;
        ret = deflate( &z, y == pdf->height - 1 ? Z_FINISH : Z_NO_FLUSH );
    }
    *size = z.total_out;
    deflateEnd( &z );
    HeapFree( GetProcessHeap(), 0, row );
    if (ret == Z_STREAM_END) return out;
    HeapFree( GetProcessHeap(), 0, out );
    return NULL;
}

INT pdf_end_page( struct pdf *pdf )
{
    unsigned int page = 3 + pdf->pages * 3;
    double width = pdf->width * 72.0 / PDF_DPI, height = pdf->height * 72.0 / PDF_DPI;
    char content[128];
    uLong size;
    BYTE *data;
    int len;

    if (pdf->file == INVALID_HANDLE_VALUE || pdf->pages == MAX_PAGES) return SP_ERROR;
    NtGdiFlush();
    if (!(data = compress_page( pdf, &size ))) return SP_OUTOFMEMORY;

    start_object( pdf, page );
    putf( pdf, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %.2f %.2f] /Resources << /XObject << /P %u 0 R >> >> "
          "/Contents %u 0 R >>\nendobj\n", width, height, page + 1, page + 2 );
    start_object( pdf, page + 1 );
    putf( pdf, "<< /Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceRGB /BitsPerComponent 8 "
          "/Filter /FlateDecode /Length %lu >>\nstream\n", pdf->width, pdf->height, size );
    put( pdf, data, size );
    putf( pdf, "\nendstream\nendobj\n" );
    len = snprintf( content, sizeof(content), "q %.2f 0 0 %.2f 0 0 cm /P Do Q", width, height );
    start_object( pdf, page + 2 );
    putf( pdf, "<< /Length %d >>\nstream\n%s\nendstream\nendobj\n", len, content );
    HeapFree( GetProcessHeap(), 0, data );
    pdf->pages++;
    return pdf->failed ? SP_OUTOFDISK : 1;
}

INT pdf_end_doc( struct pdf *pdf )
{
    unsigned int i, count;
    ULONGLONG xref;
    BOOL failed;

    if (pdf->file == INVALID_HANDLE_VALUE) return SP_ERROR;
    start_object( pdf, 1 );
    putf( pdf, "<< /Type /Catalog /Pages 2 0 R >>\nendobj\n" );
    start_object( pdf, 2 );
    putf( pdf, "<< /Type /Pages /Count %u /Kids [", pdf->pages );
    for (i = 0; i < pdf->pages; i++) putf( pdf, "%u 0 R ", 3 + i * 3 );
    putf( pdf, "] >>\nendobj\n" );
    count = pdf->objects + 1;
    start_object( pdf, count );
    putf( pdf, "<< /Producer (iGameCX) /Title <FEFF" );
    for (i = 0; pdf->title[i]; i++) putf( pdf, "%04X", pdf->title[i] );
    putf( pdf, "> >>\nendobj\n" );
    xref = pdf->pos;
    putf( pdf, "xref\n0 %u\n0000000000 65535 f \n", count + 1 );
    for (i = 0; i < count; i++) putf( pdf, "%010I64u 00000 n \n", pdf->offsets[i] );
    putf( pdf, "trailer\n<< /Size %u /Root 1 0 R /Info %u 0 R >>\nstartxref\n%I64u\n%%%%EOF\n", count + 1, count, xref );
    failed = pdf->failed;
    if (failed || !CloseHandle( pdf->file ))
    {
        if (failed) CloseHandle( pdf->file );
        DeleteFileW( pdf->path );
        pdf->file = INVALID_HANDLE_VALUE;
        return SP_OUTOFDISK;
    }
    pdf->file = INVALID_HANDLE_VALUE;
    MESSAGE( "iGameCX: printed %u page(s) to %s\n", pdf->pages, debugstr_w(pdf->path) );
    return 1;
}

void pdf_abort( struct pdf *pdf )
{
    discard( pdf );
}

void pdf_destroy( struct pdf *pdf )
{
    discard( pdf );
    DeleteObject( pdf->bitmap );
    HeapFree( GetProcessHeap(), 0, pdf->offsets );
    HeapFree( GetProcessHeap(), 0, pdf );
}

INT pdf_get_caps( struct pdf *pdf, INT cap, BOOL *handled )
{
    *handled = TRUE;
    switch (cap)
    {
    case TECHNOLOGY: return DT_RASPRINTER;
    case HORZRES: case DESKTOPHORZRES: case PHYSICALWIDTH: return pdf->width;
    case VERTRES: case DESKTOPVERTRES: case PHYSICALHEIGHT: return pdf->height;
    case HORZSIZE: return MulDiv( pdf->width, 254, PDF_DPI * 10 );
    case VERTSIZE: return MulDiv( pdf->height, 254, PDF_DPI * 10 );
    case LOGPIXELSX: case LOGPIXELSY: case ASPECTX: case ASPECTY: return PDF_DPI;
    case ASPECTXY: return 424;
    case PHYSICALOFFSETX: case PHYSICALOFFSETY: case SCALINGFACTORX: case SCALINGFACTORY: return 0;
    case BITSPIXEL: return 24;
    case PLANES: return 1;
    case NUMCOLORS: return -1;
    case RASTERCAPS:
        return RC_BITBLT | RC_BITMAP64 | RC_GDI20_OUTPUT | RC_DI_BITMAP | RC_DIBTODEV | RC_STRETCHBLT | RC_STRETCHDIB;
    }
    *handled = FALSE;
    return 0;
}
