/*
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#include <stdarg.h>
#include <stdio.h>

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winspool.h"
#include "winreg.h"
#include "winnls.h"
#include "winternl.h"
#include "ddk/winsplp.h"

#include "wspool.h"

#define PDF_NAME L"Microsoft Print to PDF"
#define PDF_PORT L"PORTPROMPT:"

static const struct
{
    WORD id;
    POINT size;
    const WCHAR *name;
} papers[] =
{
    { DMPAPER_LETTER, { 2159, 2794 }, L"Letter" }, { DMPAPER_LEGAL, { 2159, 3556 }, L"Legal" },
    { DMPAPER_EXECUTIVE, { 1842, 2667 }, L"Executive" }, { DMPAPER_A3, { 2970, 4200 }, L"A3" },
    { DMPAPER_A4, { 2100, 2970 }, L"A4" }, { DMPAPER_A5, { 1480, 2100 }, L"A5" }, { DMPAPER_A6, { 1050, 1480 }, L"A6" },
    { DMPAPER_B4, { 2570, 3640 }, L"B4 (JIS)" }, { DMPAPER_B5, { 1820, 2570 }, L"B5 (JIS)" },
    { DMPAPER_JAPANESE_POSTCARD, { 1000, 1480 }, L"Japanese Postcard" },
};

BOOL is_pdf_printer( const WCHAR *name )
{
    return name && !wcsicmp( name, PDF_NAME );
}

static void default_devmode( DEVMODEW *dm )
{
    WCHAR measure[2];
    BOOL letter = GetLocaleInfoW( LOCALE_USER_DEFAULT, LOCALE_IMEASURE, measure, 2 ) && measure[0] == '1';

    memset( dm, 0, sizeof(*dm) );
    lstrcpyW( dm->dmDeviceName, PDF_NAME );
    dm->dmSpecVersion = DM_SPECVERSION;
    dm->dmDriverVersion = 0x600;
    dm->dmSize = sizeof(*dm);
    dm->dmFields = DM_ORIENTATION | DM_PAPERSIZE | DM_PAPERLENGTH | DM_PAPERWIDTH | DM_COPIES | DM_DEFAULTSOURCE |
                   DM_PRINTQUALITY | DM_COLOR | DM_YRESOLUTION | DM_FORMNAME;
    dm->dmOrientation = DMORIENT_PORTRAIT;
    dm->dmPaperSize = letter ? DMPAPER_LETTER : DMPAPER_A4;
    dm->dmPaperWidth = letter ? 2159 : 2100;
    dm->dmPaperLength = letter ? 2794 : 2970;
    lstrcpyW( dm->dmFormName, letter ? L"Letter" : L"A4" );
    dm->dmCopies = 1;
    dm->dmDefaultSource = DMBIN_AUTO;
    dm->dmPrintQuality = dm->dmYResolution = 300;
    dm->dmColor = DMCOLOR_COLOR;
}

static void merge_devmode( DEVMODEW *dm, const DEVMODEW *in )
{
    unsigned int i;

    if ((in->dmFields & DM_ORIENTATION) &&
        (in->dmOrientation == DMORIENT_PORTRAIT || in->dmOrientation == DMORIENT_LANDSCAPE))
        dm->dmOrientation = in->dmOrientation;
    if (in->dmFields & DM_PAPERSIZE)
        for (i = 0; i < ARRAY_SIZE(papers); i++)
        {
            if (papers[i].id != in->dmPaperSize) continue;
            dm->dmPaperSize = papers[i].id;
            dm->dmPaperWidth = papers[i].size.x;
            dm->dmPaperLength = papers[i].size.y;
            lstrcpyW( dm->dmFormName, papers[i].name );
        }
    if ((in->dmFields & (DM_PAPERWIDTH | DM_PAPERLENGTH)) == (DM_PAPERWIDTH | DM_PAPERLENGTH) &&
        in->dmPaperWidth > 0 && in->dmPaperLength > 0)
    {
        dm->dmPaperWidth = in->dmPaperWidth;
        dm->dmPaperLength = in->dmPaperLength;
        if (!(in->dmFields & DM_PAPERSIZE)) dm->dmPaperSize = DMPAPER_USER;
    }
    if (in->dmFields & DM_COLOR) dm->dmColor = in->dmColor;
}

LONG pdf_document_properties( DEVMODEW *out, const DEVMODEW *in, DWORD mode )
{
    DEVMODEW dm;

    if (!mode || !(mode & (DM_OUT_BUFFER | DM_IN_PROMPT))) return mode ? IDOK : sizeof(dm);
    default_devmode( &dm );
    if ((mode & DM_IN_BUFFER) && in) merge_devmode( &dm, in );
    if ((mode & DM_OUT_BUFFER) && out) memcpy( out, &dm, sizeof(dm) );
    return IDOK;
}

int pdf_device_capabilities( WORD cap, void *output, const DEVMODEW *devmode )
{
    unsigned int i, count = ARRAY_SIZE(papers);

    switch (cap)
    {
    case DC_PAPERS:
        if (output) for (i = 0; i < count; i++) ((WORD *)output)[i] = papers[i].id;
        return count;
    case DC_PAPERSIZE:
        if (output) for (i = 0; i < count; i++) ((POINT *)output)[i] = papers[i].size;
        return count;
    case DC_PAPERNAMES:
        if (output) for (i = 0; i < count; i++) lstrcpynW( (WCHAR *)output + 64 * i, papers[i].name, 64 );
        return count;
    case DC_BINS:
        if (output) *(WORD *)output = DMBIN_AUTO;
        return 1;
    case DC_BINNAMES:
        if (output) lstrcpyW( output, L"Automatically Select" );
        return 1;
    case DC_ENUMRESOLUTIONS:
        if (output) ((LONG *)output)[0] = ((LONG *)output)[1] = 300;
        return 1;
    case DC_ORIENTATION: return 90;
    case DC_COPIES: return 1;
    case DC_COLORDEVICE: return 1;
    case DC_DUPLEX: case DC_COLLATE: case DC_EXTRA: case DC_STAPLE: return 0;
    case DC_SIZE: return sizeof(DEVMODEW);
    case DC_VERSION: return DM_SPECVERSION;
    case DC_DRIVER: return 0x600;
    case DC_TRUETYPE: return DCTT_BITMAP;
    case DC_FIELDS:
    {
        DEVMODEW dm;
        default_devmode( &dm );
        return dm.dmFields;
    }
    case DC_MINEXTENT: return MAKELONG( 254, 254 );
    case DC_MAXEXTENT: return MAKELONG( 8410, 11890 );
    }
    return -1;
}

BOOL pdf_get_driver( DWORD level, BYTE *buffer, DWORD size, DWORD *needed )
{
    static const WCHAR dir[] = L"C:\\windows\\system32\\winspool.drv";
    static const WCHAR * const environment =
#ifdef __i386__
        L"Windows NT x86";
#elif defined __aarch64__
        L"Windows ARM64";
#else
        L"Windows x64";
#endif
    const WCHAR *strings[8] = {0};
    WCHAR **fields[8] = {0};
    DRIVER_INFO_3W *info = (DRIVER_INFO_3W *)buffer;
    DWORD head, total, len, count = 0, i;
    WCHAR *p;

    switch (level)
    {
    case 1: head = sizeof(DRIVER_INFO_1W); break;
    case 2: head = sizeof(DRIVER_INFO_2W); break;
    case 3: head = sizeof(DRIVER_INFO_3W); break;
    default: SetLastError( ERROR_INVALID_LEVEL ); return FALSE;
    }
#define FIELD(field, value) fields[count] = &info->field; strings[count++] = value
    if (level == 1) { fields[count] = &((DRIVER_INFO_1W *)buffer)->pName; strings[count++] = PDF_NAME; }
    else
    {
        FIELD( pName, PDF_NAME );
        FIELD( pEnvironment, environment );
        FIELD( pDriverPath, dir );
        FIELD( pDataFile, dir );
        FIELD( pConfigFile, dir );
    }
    if (level == 3) { FIELD( pDefaultDataType, L"RAW" ); }
#undef FIELD
    total = head;
    for (i = 0; i < count; i++) total += (lstrlenW( strings[i] ) + 1) * sizeof(WCHAR);
    *needed = total;
    if (!buffer || size < total)
    {
        SetLastError( ERROR_INSUFFICIENT_BUFFER );
        return FALSE;
    }
    memset( buffer, 0, head );
    if (level > 1) info->cVersion = 3;
    p = (WCHAR *)(buffer + head);
    for (i = 0; i < count; i++)
    {
        len = lstrlenW( strings[i] ) + 1;
        memcpy( p, strings[i], len * sizeof(WCHAR) );
        *fields[i] = p;
        p += len;
    }
    return TRUE;
}

static void set_value( HKEY root, const WCHAR *path, const WCHAR *name, DWORD type, const void *data, DWORD size )
{
    HKEY key;

    if (RegCreateKeyExW( root, path, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL )) return;
    RegSetValueExW( key, name, 0, type, data, size );
    RegCloseKey( key );
}

static void set_string( HKEY root, const WCHAR *path, const WCHAR *name, const WCHAR *value )
{
    set_value( root, path, name, REG_SZ, value, (lstrlenW( value ) + 1) * sizeof(WCHAR) );
}

static void set_dword( HKEY root, const WCHAR *path, const WCHAR *name, DWORD value )
{
    set_value( root, path, name, REG_DWORD, &value, sizeof(value) );
}

void add_pdf_printer(void)
{
    static const WCHAR printer[] = L"System\\CurrentControlSet\\Control\\Print\\Printers\\" PDF_NAME;
    static const WCHAR * const environments[] = { L"Windows x64", L"Windows NT x86", L"Windows ARM64" };
    static const WCHAR windows_nt[] = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\";
    WCHAR path[256], name[64];
    DEVMODEW dm;
    DWORD size = ARRAY_SIZE(name), i;

    default_devmode( &dm );
    set_string( HKEY_LOCAL_MACHINE, printer, L"Name", PDF_NAME );
    set_string( HKEY_LOCAL_MACHINE, printer, L"Port", PDF_PORT );
    set_string( HKEY_LOCAL_MACHINE, printer, L"Printer Driver", PDF_NAME );
    set_string( HKEY_LOCAL_MACHINE, printer, L"Print Processor", L"winprint" );
    set_string( HKEY_LOCAL_MACHINE, printer, L"Datatype", L"RAW" );
    set_string( HKEY_LOCAL_MACHINE, printer, L"Description", L"Writes a PDF file to Documents" );
    set_string( HKEY_LOCAL_MACHINE, printer, L"Location", L"" );
    set_string( HKEY_LOCAL_MACHINE, printer, L"Parameters", L"" );
    set_string( HKEY_LOCAL_MACHINE, printer, L"Share Name", L"" );
    set_string( HKEY_LOCAL_MACHINE, printer, L"Separator File", L"" );
    set_dword( HKEY_LOCAL_MACHINE, printer, L"Attributes", PRINTER_ATTRIBUTE_LOCAL );
    set_dword( HKEY_LOCAL_MACHINE, printer, L"Status", 0 );
    set_value( HKEY_LOCAL_MACHINE, printer, L"Default DevMode", REG_BINARY, &dm, sizeof(dm) );

    for (i = 0; i < ARRAY_SIZE(environments); i++)
    {
        swprintf( path, ARRAY_SIZE(path),
                  L"System\\CurrentControlSet\\Control\\Print\\Environments\\%s\\Drivers\\Version-3\\%s",
                  environments[i], PDF_NAME );
        set_dword( HKEY_LOCAL_MACHINE, path, L"Version", 3 );
        set_string( HKEY_LOCAL_MACHINE, path, L"Driver", L"winspool.drv" );
        set_string( HKEY_LOCAL_MACHINE, path, L"Data File", L"winspool.drv" );
        set_string( HKEY_LOCAL_MACHINE, path, L"Configuration File", L"winspool.drv" );
    }

    swprintf( path, ARRAY_SIZE(path), L"%sDevices", windows_nt );
    set_string( HKEY_CURRENT_USER, path, PDF_NAME, L"winspool," PDF_PORT );
    swprintf( path, ARRAY_SIZE(path), L"%sPrinterPorts", windows_nt );
    set_string( HKEY_CURRENT_USER, path, PDF_NAME, L"winspool," PDF_PORT ",15,45" );
    if (!GetDefaultPrinterW( name, &size ) && GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        WriteProfileStringW( L"windows", L"device", PDF_NAME L",winspool," PDF_PORT );
}
