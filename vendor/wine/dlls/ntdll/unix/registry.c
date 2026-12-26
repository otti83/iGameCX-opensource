/*
 * Registry functions
 *
 * Copyright 1999 Juergen Schmied
 * Copyright 2000 Alexandre Julliard
 * Copyright 2005 Ivan Leo Puoti, Laurent Pinchart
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

#if 0
#pragma makedep unix
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ntstatus.h"
#include "winternl.h"
#include "unix_private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(reg);

/* maximum length of a value name in bytes (without terminating null) */
#define MAX_VALUE_LENGTH (16383 * sizeof(WCHAR))


NTSTATUS open_hkcu_key( const char *path, HANDLE *key )
{
    NTSTATUS status;
    char buffer[256];
    WCHAR bufferW[256];
    DWORD_PTR sid_data[(sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE) / sizeof(DWORD_PTR)];
    DWORD i, len = sizeof(sid_data);
    SID *sid;
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attr;

    status = NtQueryInformationToken( GetCurrentThreadEffectiveToken(), TokenUser, sid_data, len, &len );
    if (status) return status;

    sid = ((TOKEN_USER *)sid_data)->User.Sid;
    len = snprintf( buffer, sizeof(buffer), "\\Registry\\User\\S-%u-%u", sid->Revision,
                   MAKELONG( MAKEWORD( sid->IdentifierAuthority.Value[5], sid->IdentifierAuthority.Value[4] ),
                             MAKEWORD( sid->IdentifierAuthority.Value[3], sid->IdentifierAuthority.Value[2] )));
    for (i = 0; i < sid->SubAuthorityCount; i++)
        len += snprintf( buffer + len, sizeof(buffer) - len, "-%u", sid->SubAuthority[i] );
    len += snprintf( buffer + len, sizeof(buffer) - len, "\\%s", path );

    ascii_to_unicode( bufferW, buffer, len + 1 );
    init_unicode_string( &name, bufferW );
    InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, 0, NULL );
    return NtCreateKey( key, KEY_ALL_ACCESS, &attr, 0, NULL, 0, NULL );
}


static void igamecx_reg_set_sz( HANDLE key, const char *name, const char *val )
{
    WCHAR nameW[128], valW[544];
    UNICODE_STRING us;
    size_t vl = strlen( val );
    if (vl > 540) return;
    ascii_to_unicode( nameW, name, strlen( name ) + 1 );
    ascii_to_unicode( valW, val, vl + 1 );
    init_unicode_string( &us, nameW );
    NtSetValueKey( key, &us, 0, REG_SZ, valW, (vl + 1) * sizeof(WCHAR) );
}

static BOOL igamecx_reg_seed_sz( HANDLE key, const char *name, const char *val )
{
    WCHAR nameW[128], valW[544];
    UNICODE_STRING us;
    BYTE existing[32];
    ULONG length;
    size_t vl = strlen( val );
    NTSTATUS status;

    if (strlen( name ) >= ARRAY_SIZE(nameW) || vl > 540) return FALSE;
    ascii_to_unicode( nameW, name, strlen( name ) + 1 );
    init_unicode_string( &us, nameW );
    status = NtQueryValueKey( key, &us, KeyValuePartialInformation, existing, sizeof(existing), &length );
    if (status != STATUS_OBJECT_NAME_NOT_FOUND) return FALSE;
    ascii_to_unicode( valW, val, vl + 1 );
    return !NtSetValueKey( key, &us, 0, REG_SZ, valW, (vl + 1) * sizeof(WCHAR) );
}

static void igamecx_reg_set_dword( HANDLE key, const char *name, DWORD val )
{
    WCHAR nameW[128];
    UNICODE_STRING us;
    ascii_to_unicode( nameW, name, strlen( name ) + 1 );
    init_unicode_string( &us, nameW );
    NtSetValueKey( key, &us, 0, REG_DWORD, &val, sizeof(val) );
}

static NTSTATUS igamecx_hkcu_create( const char *path, HANDLE *key )
{
    NTSTATUS status = open_hkcu_key( path, key );
    if (status) *key = 0;
    return status;
}

static NTSTATUS igamecx_hklm_create( const char *subpath, HANDLE *key )
{
    char buffer[512];
    WCHAR bufferW[512];
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attr;
    NTSTATUS status;
    int len = snprintf( buffer, sizeof(buffer), "\\Registry\\Machine\\%s", subpath );

    *key = 0;
    if (len <= 0 || (size_t)len >= sizeof(buffer)) return STATUS_NAME_TOO_LONG;
    ascii_to_unicode( bufferW, buffer, len + 1 );
    init_unicode_string( &name, bufferW );
    InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, 0, NULL );
    status = NtCreateKey( key, KEY_ALL_ACCESS, &attr, 0, NULL, 0, NULL );
    if (status) *key = 0;
    return status;
}

static void igamecx_steam_fill_tree( NTSTATUS (*mk)( const char *, HANDLE * ),
                                     const char *base, DWORD pid,
                                     const char *spath, const char *cdll64,
                                     const char *cdll32, NTSTATUS *st_steam,
                                     NTSTATUS *st_active )
{
    char path[256];
    HANDLE key = 0;

    snprintf( path, sizeof(path), "%s\\Valve", base );
    if (!mk( path, &key )) NtClose( key );

    snprintf( path, sizeof(path), "%s\\Valve\\Steam", base );
    *st_steam = mk( path, &key );
    if (!*st_steam)
    {
        if (spath && spath[0])
        {
            char exe[560];
            igamecx_reg_set_sz( key, "SteamPath", spath );
            igamecx_reg_set_sz( key, "InstallPath", spath );
            snprintf( exe, sizeof(exe), "%s\\Steam.exe", spath );
            igamecx_reg_set_sz( key, "SteamExe", exe );
        }
        igamecx_reg_set_sz( key, "Language", "english" );
        igamecx_reg_set_dword( key, "SteamPID", pid );
        igamecx_reg_set_dword( key, "Universe", 1 );
        NtClose( key );
    }

    snprintf( path, sizeof(path), "%s\\Valve\\Steam\\ActiveProcess", base );
    *st_active = mk( path, &key );
    if (!*st_active)
    {
        igamecx_reg_set_dword( key, "pid", pid );
        igamecx_reg_set_dword( key, "ActiveUser", 1 );
        igamecx_reg_set_dword( key, "Universe", 1 );
        if (cdll64 && cdll64[0]) igamecx_reg_set_sz( key, "SteamClientDll64", cdll64 );
        if (cdll32 && cdll32[0]) igamecx_reg_set_sz( key, "SteamClientDll", cdll32 );
        NtClose( key );
    }
}

void igamecx_crypto_provider_seed(void)
{
    static const struct { const char *name; DWORD type; } providers[] =
    {
        { "Microsoft Base Cryptographic Provider v1.0",                      1 },
        { "Microsoft Enhanced Cryptographic Provider v1.0",                  1 },
        { "Microsoft Enhanced RSA and AES Cryptographic Provider",          24 },
        { "Microsoft Enhanced RSA and AES Cryptographic Provider (Prototype)", 24 },
        { "Microsoft RSA SChannel Cryptographic Provider",                  12 },
        { "Microsoft Strong Cryptographic Provider",                         1 },
    };
    static const struct { const char *key; const char *name; const char *type_name; } types[] =
    {
        { "Type 001", "Microsoft Enhanced Cryptographic Provider v1.0",
                      "RSA Full (Signature and Key Exchange)" },
        { "Type 012", "Microsoft RSA SChannel Cryptographic Provider", "RSA SChannel" },
        { "Type 024", "Microsoft Enhanced RSA and AES Cryptographic Provider", "RSA Full and AES" },
    };
    static const char *const levels[] =
    {
        "Software",
        "Software\\Microsoft",
        "Software\\Microsoft\\Cryptography",
        "Software\\Microsoft\\Cryptography\\Defaults",
        "Software\\Microsoft\\Cryptography\\Defaults\\Provider",
        "Software\\Microsoft\\Cryptography\\Defaults\\Provider Types",
    };
    const char *disable = getenv( "IGAMECX_CRYPTO_PROVIDER_SEED" );
    unsigned int i, ok = 0, failed = 0;
    char path[320];
    HANDLE key = 0;

    if (disable && disable[0] == '0') return;

    for (i = 0; i < ARRAY_SIZE(levels); i++)
        if (!igamecx_hklm_create( levels[i], &key )) NtClose( key );

    for (i = 0; i < ARRAY_SIZE(providers); i++)
    {
        snprintf( path, sizeof(path),
                  "Software\\Microsoft\\Cryptography\\Defaults\\Provider\\%s", providers[i].name );
        if (!igamecx_hklm_create( path, &key ))
        {
            igamecx_reg_set_sz( key, "Image Path", "rsaenh.dll" );
            igamecx_reg_set_dword( key, "Type", providers[i].type );
            NtClose( key );
            ok++;
        }
        else failed++;
    }

    for (i = 0; i < ARRAY_SIZE(types); i++)
    {
        snprintf( path, sizeof(path),
                  "Software\\Microsoft\\Cryptography\\Defaults\\Provider Types\\%s", types[i].key );
        if (!igamecx_hklm_create( path, &key ))
        {
            igamecx_reg_set_sz( key, "Name", types[i].name );
            igamecx_reg_set_sz( key, "TypeName", types[i].type_name );
            NtClose( key );
            ok++;
        }
        else failed++;
    }

    fprintf( stderr, "[iGameCX CRYPTO-SEED] CryptoAPI provider registry provisioned: "
             "%u keys ok, %u failed (wineboot/regsvr32 never runs here)\n", ok, failed );
}

void igamecx_audio_com_seed(void)
{
    static const char *const levels[] =
    {
        "Software",
        "Software\\Classes",
        "Software\\Classes\\CLSID",
    };
    static const char clsid[] = "Software\\Classes\\CLSID\\{BCDE0395-E52F-467C-8E3D-C4579291692E}";
    const char *disable = getenv( "IGAMECX_AUDIO_COM_SEED" );
    unsigned int i, ok = 0, failed = 0;
    char path[320];
    HANDLE key = 0;

    if (disable && disable[0] == '0') return;

    for (i = 0; i < ARRAY_SIZE(levels); i++)
        if (!igamecx_hklm_create( levels[i], &key )) NtClose( key );

    if (!igamecx_hklm_create( clsid, &key ))
    {
        igamecx_reg_set_sz( key, "", "MMDeviceEnumerator class" );
        NtClose( key );
        ok++;
    }
    else failed++;

    snprintf( path, sizeof(path), "%s\\InprocServer32", clsid );
    if (!igamecx_hklm_create( path, &key ))
    {
        igamecx_reg_set_sz( key, "", "C:\\windows\\system32\\mmdevapi.dll" );
        igamecx_reg_set_sz( key, "ThreadingModel", "Both" );
        NtClose( key );
        ok++;
    }
    else failed++;

    fprintf( stderr, "[iGameCX AUDIO-SEED] MMDeviceEnumerator COM class registered: "
             "%u keys ok, %u failed (wineboot/regsvr32 never runs here)\n", ok, failed );
}

void igamecx_msxml_com_seed(void)
{
    static const struct
    {
        const char *progid, *clsid, *module, *curver;
    } classes[] =
    {
        { "Msxml2.DOMDocument", "{F5078F1B-C551-11D3-89B9-0000F81FE221}",
          "msxml2.dll", "Msxml2.DOMDocument.2.6" },
        { "MSXML.DOMDocument", "{2933BF90-7B36-11D2-B20E-00C04F983E60}",
          "msxml.dll", "Microsoft.XMLDOM.1.0" },
    };
    static const char *const roots[] = { "Software\\Classes", "Software\\Wow6432Node\\Classes" };
    static const char *const parents[] = { "Software", "Software\\Classes", "Software\\Classes\\CLSID",
                                          "Software\\Wow6432Node", "Software\\Wow6432Node\\Classes",
                                          "Software\\Wow6432Node\\Classes\\CLSID" };
    const char *disable = getenv( "IGAMECX_MSXML_COM_SEED" );
    unsigned int i, j, seeded = 0;
    char path[320];
    HANDLE key;

    if (disable && disable[0] == '0') return;
    for (i = 0; i < ARRAY_SIZE(parents); i++)
        if (!igamecx_hklm_create( parents[i], &key )) NtClose( key );

    for (i = 0; i < ARRAY_SIZE(roots); i++)
        for (j = 0; j < ARRAY_SIZE(classes); j++)
        {
            snprintf( path, sizeof(path), "%s\\%s", roots[i], classes[j].progid );
            if (!igamecx_hklm_create( path, &key ))
            {
                seeded += igamecx_reg_seed_sz( key, "", classes[j].progid );
                seeded += igamecx_reg_seed_sz( key, "CurVer", classes[j].curver );
                NtClose( key );
            }
            snprintf( path, sizeof(path), "%s\\%s\\CLSID", roots[i], classes[j].progid );
            if (!igamecx_hklm_create( path, &key ))
            {
                seeded += igamecx_reg_seed_sz( key, "", classes[j].clsid );
                NtClose( key );
            }
            snprintf( path, sizeof(path), "%s\\CLSID\\%s", roots[i], classes[j].clsid );
            if (!igamecx_hklm_create( path, &key )) NtClose( key );
            snprintf( path, sizeof(path), "%s\\CLSID\\%s\\InprocServer32", roots[i], classes[j].clsid );
            if (!igamecx_hklm_create( path, &key ))
            {
                char module_path[80];
                snprintf( module_path, sizeof(module_path), "C:\\windows\\system32\\%s", classes[j].module );
                seeded += igamecx_reg_seed_sz( key, "", module_path );
                seeded += igamecx_reg_seed_sz( key, "ThreadingModel", "Both" );
                NtClose( key );
            }
        }
    if (seeded) fprintf( stderr, "[iGameCX MSXML-SEED] provisioned %u missing COM values\n", seeded );
}

void igamecx_steam_client_emu_seed(void)
{
    const char *appid  = getenv( "IGAMECX_STEAM_EMU" );
    const char *cdll64 = getenv( "IGAMECX_STEAM_CLIENTDLL64" );
    const char *cdll32 = getenv( "IGAMECX_STEAM_CLIENTDLL" );
    const char *spath  = getenv( "IGAMECX_STEAM_PATH" );
    HANDLE key = 0;
    NTSTATUS st_steam = STATUS_SUCCESS, st_active = STATUS_SUCCESS;
    NTSTATUS st_steam32 = STATUS_SUCCESS, st_active32 = STATUS_SUCCESS;
    NTSTATUS st_lm = STATUS_SUCCESS, st_lm32 = STATUS_SUCCESS;
    NTSTATUS st_lm_active = STATUS_SUCCESS, st_lm_active32 = STATUS_SUCCESS;
    DWORD pid;

    {
        const char *p = appid;
        unsigned long long v = 0;
        int digits = 0, bad = 0;

        if (!p || !*p) bad = 1;
        for (; !bad && *p; p++)
        {
            if (*p < '0' || *p > '9') { bad = 1; break; }
            v = v * 10 + (unsigned)(*p - '0');
            if (++digits > 10 || v > 0xffffffffull) { bad = 1; break; }
        }
        if (!bad && (digits == 0 || v == 0)) bad = 1;

        if (bad)
        {
            if (!appid || !appid[0])
                fprintf( stderr, "[iGameCX STEAM-EMU] disabled (IGAMECX_STEAM_EMU unset)\n" );
            else
                fprintf( stderr, "[iGameCX STEAM-EMU] disabled — IGAMECX_STEAM_EMU=\"%s\" is not a "
                         "positive 32-bit appid, so it is treated exactly like unset "
                         "(rules/env-change-policy.md R2). Nothing was seeded.\n", appid );
            return;
        }
    }

    if (!(cdll64 && cdll64[0]) && !(cdll32 && cdll32[0]))
    {
        fprintf( stderr, "[iGameCX STEAM-EMU] ERR( appid=%s but no IGAMECX_STEAM_CLIENTDLL64 / "
                 "IGAMECX_STEAM_CLIENTDLL — refusing to seed a running-Steam registry with no "
                 "client to load )\n", appid );
        return;
    }

    if (main_wargv && main_wargv[0])
    {
        const WCHAR *leaf = main_wargv[0], *p;
        static const WCHAR shellW[] = {'i','g','x','s','h','e','l','l','.','e','x','e',0};
        for (p = main_wargv[0]; *p; p++) if (*p == '\\' || *p == '/') leaf = p + 1;
        if (!wcsicmp( leaf, shellW ))
        {
            fprintf( stderr, "[iGameCX STEAM-EMU] not seeded by the session shell (appid=%s is the next game's)\n", appid );
            return;
        }
    }

    pid = HandleToULong( NtCurrentTeb()->ClientId.UniqueProcess );

    if (!igamecx_hkcu_create( "Software\\Valve\\Steam\\ActiveProcess", &key ))
    {
        char buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(DWORD)];
        KEY_VALUE_PARTIAL_INFORMATION *info = (KEY_VALUE_PARTIAL_INFORMATION *)buf;
        WCHAR nameW[] = {'p','i','d',0};
        UNICODE_STRING us;
        ULONG len;
        DWORD old = 0;
        init_unicode_string( &us, nameW );
        if (!NtQueryValueKey( key, &us, KeyValuePartialInformation, buf, sizeof(buf), &len ) &&
            info->Type == REG_DWORD && info->DataLength == sizeof(DWORD))
            memcpy( &old, info->Data, sizeof(old) );
        NtClose( key );
        if (old && old != pid)
        {
            OBJECT_ATTRIBUTES attr;
            CLIENT_ID cid;
            HANDLE process;
            InitializeObjectAttributes( &attr, NULL, 0, 0, NULL );
            cid.UniqueProcess = ULongToHandle( old );
            cid.UniqueThread = 0;
            if (!NtOpenProcess( &process, PROCESS_QUERY_LIMITED_INFORMATION, &attr, &cid ))
            {
                PROCESS_BASIC_INFORMATION pbi;
                NTSTATUS code = 0;
                if (!NtQueryInformationProcess( process, ProcessBasicInformation, &pbi, sizeof(pbi), NULL ))
                    code = pbi.ExitStatus;
                NtClose( process );
                if (code == STATUS_PENDING)
                {
                    fprintf( stderr, "[iGameCX STEAM-EMU] pid=%u keeps the seed of live pid=%u\n",
                             (unsigned)pid, (unsigned)old );
                    return;
                }
            }
        }
    }

    if (!igamecx_hkcu_create( "Software", &key )) NtClose( key );
    igamecx_steam_fill_tree( igamecx_hkcu_create, "Software", pid, spath,
                             cdll64, cdll32, &st_steam, &st_active );
    if (!igamecx_hkcu_create( "Software\\Wow6432Node", &key )) NtClose( key );
    igamecx_steam_fill_tree( igamecx_hkcu_create, "Software\\Wow6432Node", pid, spath,
                             cdll64, cdll32, &st_steam32, &st_active32 );

    if (!igamecx_hklm_create( "Software", &key )) NtClose( key );
    igamecx_steam_fill_tree( igamecx_hklm_create, "Software", pid, spath,
                             cdll64, cdll32, &st_lm, &st_lm_active );
    if (!igamecx_hklm_create( "Software\\Wow6432Node", &key )) NtClose( key );
    igamecx_steam_fill_tree( igamecx_hklm_create, "Software\\Wow6432Node", pid, spath,
                             cdll64, cdll32, &st_lm32, &st_lm_active32 );

    fprintf( stderr, "[iGameCX STEAM-EMU] seed pid=%u appid=%s clientdll64=%s "
             "(hkcu=%08x/%08x wow=%08x/%08x hklm=%08x/%08x hklm-wow=%08x/%08x)\n",
             (unsigned)pid, appid, cdll64 ? cdll64 : "(none)",
             (unsigned)st_steam, (unsigned)st_active,
             (unsigned)st_steam32, (unsigned)st_active32,
             (unsigned)st_lm, (unsigned)st_lm_active,
             (unsigned)st_lm32, (unsigned)st_lm_active32 );
}


/******************************************************************************
 *              NtCreateKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtCreateKey( HANDLE *key, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attr,
                             ULONG index, const UNICODE_STRING *class, ULONG options, ULONG *dispos )
{
    unsigned int ret;
    data_size_t len;
    struct object_attributes *objattr;

    *key = 0;
    if (attr->Length != sizeof(OBJECT_ATTRIBUTES)) return STATUS_INVALID_PARAMETER;
    if (!attr->ObjectName->Length && !attr->RootDirectory) return STATUS_OBJECT_PATH_SYNTAX_BAD;
    if ((ret = wine_server_alloc_object_attributes( attr, &objattr, &len ))) return ret;
    objattr->attributes |= OBJ_OPENIF | OBJ_CASE_INSENSITIVE;

    TRACE( "(%p,%s,%s,%x,%x,%p)\n", attr->RootDirectory, debugstr_us(attr->ObjectName),
           debugstr_us(class), options, access, key );

    SERVER_START_REQ( create_key )
    {
        req->access     = access;
        req->options    = options;
        wine_server_add_data( req, objattr, len );
        if (class) wine_server_add_data( req, class->Buffer, class->Length );
        ret = wine_server_call( req );
        *key = wine_server_ptr_handle( reply->hkey );
    }
    SERVER_END_REQ;

    if (ret == STATUS_OBJECT_NAME_EXISTS)
    {
        if (dispos) *dispos = REG_OPENED_EXISTING_KEY;
        ret = STATUS_SUCCESS;
    }
    else if (ret == STATUS_SUCCESS)
    {
        if (dispos) *dispos = REG_CREATED_NEW_KEY;
    }

    TRACE( "<- %p\n", *key );
    free( objattr );
    return ret;
}


/******************************************************************************
 *              NtCreateKeyTransacted  (NTDLL.@)
 */
NTSTATUS WINAPI NtCreateKeyTransacted( HANDLE *key, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attr,
                                       ULONG index, const UNICODE_STRING *class, ULONG options,
                                       HANDLE transacted, ULONG *dispos )
{
    FIXME( "(%p,%s,%s,%x,%x,%p,%p)\n", attr->RootDirectory, debugstr_us(attr->ObjectName),
           debugstr_us(class), options, access, transacted, key );
    return STATUS_NOT_IMPLEMENTED;
}


/******************************************************************************
 *              NtOpenKeyEx  (NTDLL.@)
 */
NTSTATUS WINAPI NtOpenKeyEx( HANDLE *key, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attr, ULONG options )
{
    unsigned int ret;
    ULONG attributes;

    *key = 0;
    if (attr->Length != sizeof(*attr)) return STATUS_INVALID_PARAMETER;
    if (attr->ObjectName->Length & 1) return STATUS_OBJECT_NAME_INVALID;

    TRACE( "(%p,%s,%x,%p)\n", attr->RootDirectory, debugstr_us(attr->ObjectName), access, key );

    if (options & ~REG_OPTION_OPEN_LINK) FIXME( "options %x not implemented\n", options );

    attributes = attr->Attributes | OBJ_CASE_INSENSITIVE;

    SERVER_START_REQ( open_key )
    {
        req->parent     = wine_server_obj_handle( attr->RootDirectory );
        req->access     = access;
        req->attributes = attributes;
        wine_server_add_data( req, attr->ObjectName->Buffer, attr->ObjectName->Length );
        ret = wine_server_call( req );
        *key = wine_server_ptr_handle( reply->hkey );
    }
    SERVER_END_REQ;
    TRACE("<- %p\n", *key);
    return ret;
}


/******************************************************************************
 *              NtOpenKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtOpenKey( HANDLE *key, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attr )
{
    return NtOpenKeyEx( key, access, attr, 0 );
}


/******************************************************************************
 *              NtOpenKeyTransactedEx  (NTDLL.@)
 */
NTSTATUS WINAPI NtOpenKeyTransactedEx( HANDLE *key, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attr,
                                       ULONG options, HANDLE transaction )
{
    FIXME( "(%p %x %p %x %p) semi-stub\n", key, access, attr, options, transaction );
    return NtOpenKeyEx( key, access, attr, options );
}


/******************************************************************************
 *              NtOpenKeyTransacted  (NTDLL.@)
 */
NTSTATUS WINAPI NtOpenKeyTransacted( HANDLE *key, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attr,
                                     HANDLE transaction )
{
    return NtOpenKeyTransactedEx( key, access, attr, 0, transaction );
}


/******************************************************************************
 *              NtDeleteKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtDeleteKey( HANDLE key )
{
    unsigned int ret;

    TRACE( "(%p)\n", key );

    SERVER_START_REQ( delete_key )
    {
        req->hkey = wine_server_obj_handle( key );
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *              NtRenameKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtRenameKey( HANDLE key, UNICODE_STRING *name )
{
    unsigned int ret;

    TRACE( "(%p %s)\n", key, debugstr_us(name) );

    if (!name) return STATUS_ACCESS_VIOLATION;
    if (!name->Buffer || !name->Length) return STATUS_INVALID_PARAMETER;

    SERVER_START_REQ( rename_key )
    {
        req->hkey = wine_server_obj_handle( key );
        wine_server_add_data( req, name->Buffer, name->Length );
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *     enumerate_key
 *
 * Implementation of NtQueryKey and NtEnumerateKey
 */
static NTSTATUS enumerate_key( HANDLE handle, int index, KEY_INFORMATION_CLASS info_class,
                               void *info, DWORD length, DWORD *result_len )

{
    unsigned int ret;
    void *data_ptr;
    size_t fixed_size;

    switch (info_class)
    {
    case KeyBasicInformation:  data_ptr = ((KEY_BASIC_INFORMATION *)info)->Name; break;
    case KeyFullInformation:   data_ptr = ((KEY_FULL_INFORMATION *)info)->Class; break;
    case KeyNodeInformation:   data_ptr = ((KEY_NODE_INFORMATION *)info)->Name;  break;
    case KeyNameInformation:   data_ptr = ((KEY_NAME_INFORMATION *)info)->Name;  break;
    case KeyCachedInformation: data_ptr = ((KEY_CACHED_INFORMATION *)info)+1;    break;
    default:
        FIXME( "Information class %d not implemented\n", info_class );
        return STATUS_INVALID_PARAMETER;
    }
    fixed_size = (char *)data_ptr - (char *)info;

    SERVER_START_REQ( enum_key )
    {
        req->hkey       = wine_server_obj_handle( handle );
        req->index      = index;
        req->info_class = info_class;
        if (length > fixed_size) wine_server_set_reply( req, data_ptr, length - fixed_size );
        if (!(ret = wine_server_call( req )))
        {
            switch (info_class)
            {
            case KeyBasicInformation:
            {
                KEY_BASIC_INFORMATION keyinfo;
                keyinfo.LastWriteTime.QuadPart = reply->modif;
                keyinfo.TitleIndex = 0;
                keyinfo.NameLength = reply->namelen;
                memcpy( info, &keyinfo, min( length, fixed_size ) );
            break;
            }

            case KeyFullInformation:
            {
                KEY_FULL_INFORMATION keyinfo;
                keyinfo.LastWriteTime.QuadPart = reply->modif;
                keyinfo.TitleIndex = 0;
                keyinfo.ClassLength = wine_server_reply_size(reply);
                keyinfo.ClassOffset = keyinfo.ClassLength ? fixed_size : -1;
                keyinfo.SubKeys = reply->subkeys;
                keyinfo.MaxNameLen = reply->max_subkey;
                keyinfo.MaxClassLen = reply->max_class;
                keyinfo.Values = reply->values;
                keyinfo.MaxValueNameLen = reply->max_value;
                keyinfo.MaxValueDataLen = reply->max_data;
                memcpy( info, &keyinfo, min( length, fixed_size ) );
                break;
            }

            case KeyNodeInformation:
            {
                KEY_NODE_INFORMATION keyinfo;
                keyinfo.LastWriteTime.QuadPart = reply->modif;
                keyinfo.TitleIndex = 0;
                if (reply->namelen < wine_server_reply_size(reply))
                {
                    keyinfo.ClassLength = wine_server_reply_size(reply) - reply->namelen;
                    keyinfo.ClassOffset = fixed_size + reply->namelen;
                }
                else
                {
                    keyinfo.ClassLength = 0;
                    keyinfo.ClassOffset = -1;
                }
                keyinfo.NameLength = reply->namelen;
                memcpy( info, &keyinfo, min( length, fixed_size ) );
                break;
            }

            case KeyNameInformation:
            {
                KEY_NAME_INFORMATION keyinfo;
                keyinfo.NameLength = reply->namelen;
                memcpy( info, &keyinfo, min( length, fixed_size ) );
                break;
            }

            case KeyCachedInformation:
            {
                KEY_CACHED_INFORMATION keyinfo;
                keyinfo.LastWriteTime.QuadPart = reply->modif;
                keyinfo.TitleIndex = 0;
                keyinfo.SubKeys = reply->subkeys;
                keyinfo.MaxNameLen = reply->max_subkey;
                keyinfo.Values = reply->values;
                keyinfo.MaxValueNameLen = reply->max_value;
                keyinfo.MaxValueDataLen = reply->max_data;
                keyinfo.NameLength = reply->namelen;
                memcpy( info, &keyinfo, min( length, fixed_size ) );
                break;
            }

            default:
                break;
            }
            *result_len = fixed_size + reply->total;
            if (length < fixed_size) ret = STATUS_BUFFER_TOO_SMALL;
            else if (length < *result_len) ret = STATUS_BUFFER_OVERFLOW;
        }
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *              NtEnumerateKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtEnumerateKey( HANDLE handle, ULONG index, KEY_INFORMATION_CLASS info_class,
                                void *info, DWORD length, DWORD *result_len )
{
    /* -1 means query key, so avoid it here */
    if (index == (ULONG)-1) return STATUS_NO_MORE_ENTRIES;
    return enumerate_key( handle, index, info_class, info, length, result_len );
}


/******************************************************************************
 *              NtQueryKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtQueryKey( HANDLE handle, KEY_INFORMATION_CLASS info_class,
                            void *info, DWORD length, DWORD *result_len )
{
    return enumerate_key( handle, -1, info_class, info, length, result_len );
}


/******************************************************************************
 *              NtSetInformationKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtSetInformationKey( HANDLE key, int class, void *info, ULONG length )
{
    FIXME( "(%p,0x%08x,%p,0x%08x) stub\n", key, class, info, length );
    return STATUS_SUCCESS;
}


/* fill the key value info structure for a specific info class */
static void copy_key_value_info( KEY_VALUE_INFORMATION_CLASS info_class, void *info,
                                 DWORD length, int type, int name_len, int data_len )
{
    switch (info_class)
    {
    case KeyValueBasicInformation:
    {
        KEY_VALUE_BASIC_INFORMATION keyinfo;
        keyinfo.TitleIndex = 0;
        keyinfo.Type       = type;
        keyinfo.NameLength = name_len;
        length = min( length, (char *)keyinfo.Name - (char *)&keyinfo );
        memcpy( info, &keyinfo, length );
        break;
    }

    case KeyValueFullInformation:
    {
        KEY_VALUE_FULL_INFORMATION keyinfo;
        keyinfo.TitleIndex = 0;
        keyinfo.Type       = type;
        keyinfo.DataOffset = (char *)keyinfo.Name - (char *)&keyinfo + name_len;
        keyinfo.DataLength = data_len;
        keyinfo.NameLength = name_len;
        length = min( length, (char *)keyinfo.Name - (char *)&keyinfo );
        memcpy( info, &keyinfo, length );
        break;
    }

    case KeyValuePartialInformation:
    {
        KEY_VALUE_PARTIAL_INFORMATION keyinfo;
        keyinfo.TitleIndex = 0;
        keyinfo.Type       = type;
        keyinfo.DataLength = data_len;
        length = min( length, (char *)keyinfo.Data - (char *)&keyinfo );
        memcpy( info, &keyinfo, length );
        break;
    }

    case KeyValuePartialInformationAlign64:
    {
        KEY_VALUE_PARTIAL_INFORMATION_ALIGN64 keyinfo;
        keyinfo.Type       = type;
        keyinfo.DataLength = data_len;
        length = min( length, (char *)keyinfo.Data - (char *)&keyinfo );
        memcpy( info, &keyinfo, length );
        break;
    }

    default:
        break;
    }
}


/******************************************************************************
 *              NtEnumerateValueKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtEnumerateValueKey( HANDLE handle, ULONG index, KEY_VALUE_INFORMATION_CLASS info_class,
                                     void *info, DWORD length, DWORD *result_len )
{
    unsigned int ret;
    void *ptr;
    size_t fixed_size;

    TRACE( "(%p,%u,%d,%p,%d)\n", handle, index, info_class, info, length );

    /* compute the length we want to retrieve */
    switch (info_class)
    {
    case KeyValueBasicInformation:   ptr = ((KEY_VALUE_BASIC_INFORMATION *)info)->Name; break;
    case KeyValueFullInformation:    ptr = ((KEY_VALUE_FULL_INFORMATION *)info)->Name; break;
    case KeyValuePartialInformation: ptr = ((KEY_VALUE_PARTIAL_INFORMATION *)info)->Data; break;
    default:
        FIXME( "Information class %d not implemented\n", info_class );
        return STATUS_INVALID_PARAMETER;
    }
    fixed_size = (char *)ptr - (char *)info;

    SERVER_START_REQ( enum_key_value )
    {
        req->hkey       = wine_server_obj_handle( handle );
        req->index      = index;
        req->info_class = info_class;
        if (length > fixed_size) wine_server_set_reply( req, ptr, length - fixed_size );
        if (!(ret = wine_server_call( req )))
        {
            copy_key_value_info( info_class, info, length, reply->type, reply->namelen,
                                 wine_server_reply_size(reply) - reply->namelen );
            *result_len = fixed_size + reply->total;
            if (length < *result_len) ret = STATUS_BUFFER_OVERFLOW;
        }
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *              NtQueryValueKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtQueryValueKey( HANDLE handle, const UNICODE_STRING *name,
                                 KEY_VALUE_INFORMATION_CLASS info_class,
                                 void *info, DWORD length, DWORD *result_len )
{
    unsigned int ret;
    UCHAR *data_ptr;
    unsigned int fixed_size, min_size;

    TRACE( "(%p,%s,%d,%p,%d)\n", handle, debugstr_us(name), info_class, info, length );

    if (name->Length > MAX_VALUE_LENGTH) return STATUS_OBJECT_NAME_NOT_FOUND;

    /* compute the length we want to retrieve */
    switch(info_class)
    {
    case KeyValueBasicInformation:
    {
        KEY_VALUE_BASIC_INFORMATION *basic_info = info;
        min_size = FIELD_OFFSET(KEY_VALUE_BASIC_INFORMATION, Name);
        fixed_size = min_size + name->Length;
        if (min_size < length)
            memcpy(basic_info->Name, name->Buffer, min(length - min_size, name->Length));
        data_ptr = NULL;
        break;
    }

    case KeyValueFullInformation:
    {
        KEY_VALUE_FULL_INFORMATION *full_info = info;
        min_size = FIELD_OFFSET(KEY_VALUE_FULL_INFORMATION, Name);
        fixed_size = min_size + name->Length;
        if (min_size < length)
            memcpy(full_info->Name, name->Buffer, min(length - min_size, name->Length));
        data_ptr = (UCHAR *)full_info->Name + name->Length;
        break;
    }

    case KeyValuePartialInformation:
        min_size = fixed_size = FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data);
        data_ptr = ((KEY_VALUE_PARTIAL_INFORMATION *)info)->Data;
        break;

    case KeyValuePartialInformationAlign64:
        min_size = fixed_size = FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION_ALIGN64, Data);
        data_ptr = ((KEY_VALUE_PARTIAL_INFORMATION_ALIGN64 *)info)->Data;
        break;

    default:
        FIXME( "Information class %d not implemented\n", info_class );
        return STATUS_INVALID_PARAMETER;
    }

    SERVER_START_REQ( get_key_value )
    {
        req->hkey = wine_server_obj_handle( handle );
        wine_server_add_data( req, name->Buffer, name->Length );
        if (length > fixed_size && data_ptr) wine_server_set_reply( req, data_ptr, length - fixed_size );
        if (!(ret = wine_server_call( req )))
        {
            copy_key_value_info( info_class, info, length, reply->type,
                                 name->Length, reply->total );
            *result_len = fixed_size + (info_class == KeyValueBasicInformation ? 0 : reply->total);
            if (length < min_size) ret = STATUS_BUFFER_TOO_SMALL;
            else if (length < *result_len) ret = STATUS_BUFFER_OVERFLOW;
        }
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *              NtQueryMultipleValueKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtQueryMultipleValueKey( HANDLE key, KEY_MULTIPLE_VALUE_INFORMATION *info,
                                         ULONG count, void *buffer, ULONG length, ULONG *retlen )
{
    FIXME( "(%p,%p,0x%08x,%p,0x%08x,%p) stub!\n", key, info, count, buffer, length, retlen );
    return STATUS_SUCCESS;
}


/******************************************************************************
 *              NtSetValueKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtSetValueKey( HANDLE key, const UNICODE_STRING *name, ULONG index,
                               ULONG type, const void *data, ULONG count )
{
    unsigned int ret;

    TRACE( "(%p,%s,%d,%p,%d)\n", key, debugstr_us(name), type, data, count );

    if (name->Length > MAX_VALUE_LENGTH) return STATUS_INVALID_PARAMETER;

    SERVER_START_REQ( set_key_value )
    {
        req->hkey    = wine_server_obj_handle( key );
        req->type    = type;
        req->namelen = name->Length;
        wine_server_add_data( req, name->Buffer, name->Length );
        wine_server_add_data( req, data, count );
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *              NtDeleteValueKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtDeleteValueKey( HANDLE key, const UNICODE_STRING *name )
{
    unsigned int ret;

    TRACE( "(%p,%s)\n", key, debugstr_us(name) );

    if (name->Length > MAX_VALUE_LENGTH) return STATUS_OBJECT_NAME_NOT_FOUND;

    SERVER_START_REQ( delete_key_value )
    {
        req->hkey = wine_server_obj_handle( key );
        wine_server_add_data( req, name->Buffer, name->Length );
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *              NtNotifyChangeMultipleKeys  (NTDLL.@)
 */
NTSTATUS WINAPI NtNotifyChangeMultipleKeys( HANDLE key, ULONG count, OBJECT_ATTRIBUTES *attr,
                                            HANDLE event, PIO_APC_ROUTINE apc, void *apc_context,
                                            IO_STATUS_BLOCK *io, ULONG filter, BOOLEAN subtree,
                                            void *buffer, ULONG length, BOOLEAN async )
{
    unsigned int ret;

    TRACE( "(%p,%u,%p,%p,%p,%p,%p,0x%08x, 0x%08x,%p,0x%08x,0x%08x)\n",
           key, count, attr, event, apc, apc_context, io,
           filter, async, buffer, length, subtree );

    if (count || attr || apc || apc_context || buffer || length)
        FIXME( "Unimplemented optional parameter\n" );

    if (!async)
    {
        OBJECT_ATTRIBUTES attr;
        InitializeObjectAttributes( &attr, NULL, 0, NULL, NULL );
        ret = NtCreateEvent( &event, EVENT_ALL_ACCESS, &attr, SynchronizationEvent, FALSE );
        if (ret) return ret;
    }

    SERVER_START_REQ( set_registry_notification )
    {
        req->hkey    = wine_server_obj_handle( key );
        req->event   = wine_server_obj_handle( event );
        req->subtree = subtree;
        req->filter  = filter;
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;

    if (!async)
    {
        if (ret == STATUS_PENDING) ret = NtWaitForSingleObject( event, FALSE, NULL );
        NtClose( event );
    }
    return ret;
}


/******************************************************************************
 *              NtNotifyChangeKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtNotifyChangeKey( HANDLE key, HANDLE event, PIO_APC_ROUTINE apc, void *apc_context,
                                   IO_STATUS_BLOCK *io, ULONG filter, BOOLEAN subtree,
                                   void *buffer, ULONG length, BOOLEAN async )
{
    return NtNotifyChangeMultipleKeys( key, 0, NULL, event, apc, apc_context,
                                       io, filter, subtree, buffer, length, async );
}


/******************************************************************************
 *              NtFlushKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtFlushKey( HANDLE key )
{
    unsigned int ret;

    TRACE( "key=%p\n", key );

    SERVER_START_REQ( flush_key )
    {
	req->hkey = wine_server_obj_handle( key );
	ret = wine_server_call( req );
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *              NtLoadKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtLoadKey( const OBJECT_ATTRIBUTES *attr, OBJECT_ATTRIBUTES *file )
{
    TRACE( "(%p,%p)\n", attr, file );
    return NtLoadKeyEx( attr, file, 0, 0, 0, 0, NULL, NULL );
}

/******************************************************************************
 *              NtLoadKey2  (NTDLL.@)
 */
NTSTATUS WINAPI NtLoadKey2( const OBJECT_ATTRIBUTES *attr, OBJECT_ATTRIBUTES *file, ULONG flags )
{
    return NtLoadKeyEx( attr, file, flags, 0, 0, 0, NULL, NULL );
}

/******************************************************************************
 *              NtLoadKeyEx  (NTDLL.@)
 */
NTSTATUS WINAPI NtLoadKeyEx( const OBJECT_ATTRIBUTES *attr, OBJECT_ATTRIBUTES *file, ULONG flags, HANDLE trustkey,
                             HANDLE event, ACCESS_MASK access, HANDLE *roothandle, IO_STATUS_BLOCK *iostatus )
{
    unsigned int ret;
    HANDLE key;
    data_size_t len;
    struct object_attributes *objattr;
    char *unix_name;
    UNICODE_STRING nt_name;
    OBJECT_ATTRIBUTES new_attr = *file;

    TRACE( "(%p,%p,0x%x,%p,%p,0x%x,%p,%p)\n",
           attr, file, flags, trustkey, event, access, roothandle, iostatus );

    if (flags) FIXME( "flags %x not handled\n", flags );
    if (trustkey) FIXME("trustkey parameter not supported\n");
    if (event) FIXME("event parameter not supported\n");
    if (access) FIXME("access parameter not supported\n");
    if (roothandle) FIXME("roothandle is not filled\n");
    if (iostatus) FIXME("iostatus is not filled\n");

    if (!(ret = get_nt_and_unix_names( &new_attr, &nt_name, &unix_name, FILE_OPEN, FALSE )))
    {
        ret = open_unix_file( &key, unix_name, GENERIC_READ | SYNCHRONIZE,
                              &new_attr, 0, 0, FILE_OPEN, 0, NULL, 0 );
    }
    free( unix_name );
    free( nt_name.Buffer );

    if (ret) return ret;

    if ((ret = wine_server_alloc_object_attributes( attr, &objattr, &len ))) return ret;
    objattr->attributes |= OBJ_OPENIF | OBJ_CASE_INSENSITIVE;

    SERVER_START_REQ( load_registry )
    {
        req->file = wine_server_obj_handle( key );
        wine_server_add_data( req, objattr, len );
        ret = wine_server_call( req );
        if (ret == STATUS_OBJECT_NAME_EXISTS) ret = STATUS_SUCCESS;
    }
    SERVER_END_REQ;

    NtClose( key );
    free( objattr );
    return ret;
}

/******************************************************************************
 *              NtUnloadKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtUnloadKey( OBJECT_ATTRIBUTES *attr )
{
    unsigned int ret;

    TRACE( "(%p)\n", attr );

    if (!attr || !attr->ObjectName) return STATUS_ACCESS_VIOLATION;
    if (attr->Length != sizeof(*attr)) return STATUS_INVALID_PARAMETER;
    if (attr->ObjectName->Length & 1) return STATUS_OBJECT_NAME_INVALID;

    SERVER_START_REQ( unload_registry )
    {
        req->parent     = wine_server_obj_handle( attr->RootDirectory );
        req->attributes = attr->Attributes;
        wine_server_add_data( req, attr->ObjectName->Buffer, attr->ObjectName->Length );
        ret = wine_server_call(req);
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *              NtSaveKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtSaveKey( HANDLE key, HANDLE file )
{
    unsigned int ret;

    TRACE( "(%p,%p)\n", key, file );

    SERVER_START_REQ( save_registry )
    {
        req->hkey = wine_server_obj_handle( key );
        req->file = wine_server_obj_handle( file );
        ret = wine_server_call( req );
    }
    SERVER_END_REQ;
    return ret;
}


/******************************************************************************
 *              NtRestoreKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtRestoreKey( HANDLE key, HANDLE file, ULONG flags )
{
    FIXME( "(%p,%p,0x%08x) stub\n", key, file, flags );
    return STATUS_SUCCESS;
}


/******************************************************************************
 *              NtReplaceKey  (NTDLL.@)
 */
NTSTATUS WINAPI NtReplaceKey( OBJECT_ATTRIBUTES *attr, HANDLE key, OBJECT_ATTRIBUTES *replace )
{
    FIXME( "(%s,%p,%s),stub!\n", debugstr_us(attr->ObjectName), key, debugstr_us(replace->ObjectName) );
    return STATUS_SUCCESS;
}

/******************************************************************************
 *              NtQueryLicenseValue  (NTDLL.@)
 *
 * NOTES
 *  On Windows all license properties are stored in a single key, but
 *  unless there is some app which explicitly depends on that, there is
 *  no good reason to reproduce that.
 */
NTSTATUS WINAPI NtQueryLicenseValue( const UNICODE_STRING *name, ULONG *type,
                                     void *data, ULONG length, ULONG *retlen )
{
    static const WCHAR nameW[] = {'\\','R','e','g','i','s','t','r','y','\\',
                                  'M','a','c','h','i','n','e','\\',
                                  'S','o','f','t','w','a','r','e','\\',
                                  'W','i','n','e','\\','L','i','c','e','n','s','e',
                                  'I','n','f','o','r','m','a','t','i','o','n',0};
    UNICODE_STRING keyW = RTL_CONSTANT_STRING( nameW );
    KEY_VALUE_PARTIAL_INFORMATION *info;
    NTSTATUS status = STATUS_OBJECT_NAME_NOT_FOUND;
    DWORD info_length, count;
    OBJECT_ATTRIBUTES attr;
    HANDLE key;

    if (!name || !name->Buffer || !name->Length || !retlen) return STATUS_INVALID_PARAMETER;

    info_length = FIELD_OFFSET( KEY_VALUE_PARTIAL_INFORMATION, Data ) + length;
    if (!(info = malloc( info_length ))) return STATUS_NO_MEMORY;

    InitializeObjectAttributes( &attr, &keyW, 0, 0, NULL );

    /* @@ Wine registry key: HKLM\Software\Wine\LicenseInformation */
    if (!NtOpenKey( &key, KEY_READ, &attr ))
    {
        status = NtQueryValueKey( key, name, KeyValuePartialInformation, info, info_length, &count );
        if (!status || status == STATUS_BUFFER_OVERFLOW)
        {
            if (type) *type = info->Type;
            *retlen = info->DataLength;
            if (status == STATUS_BUFFER_OVERFLOW)
                status = STATUS_BUFFER_TOO_SMALL;
            else
                memcpy( data, info->Data, info->DataLength );
        }
        NtClose( key );
    }

    if (status == STATUS_OBJECT_NAME_NOT_FOUND)
        FIXME( "License key %s not found\n", debugstr_w(name->Buffer) );

    free( info );
    return status;
}
