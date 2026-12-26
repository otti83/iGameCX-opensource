#ifndef __WINE_IGAMECX_ROLE_CENSUS_H
#define __WINE_IGAMECX_ROLE_CENSUS_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static inline const char *igx_role_native_module( const char *path )
{
    const char *leaf;
    if (!path) return "unknown";
    leaf = strrchr( path, '/' );
    leaf = leaf ? leaf + 1 : path;
    if (!strcmp( leaf, "ntdll.so" )) return "ntdll";
    if (!strcmp( leaf, "wow64cpu.so" )) return "wow64cpu";
    if (!strcmp( leaf, "libFEXCore.dylib" )) return "fex-core";
    if (!strcmp( leaf, "libigamecx-fex.dylib" )) return "fex-bridge";
    if (!strcmp( leaf, "libigamecx-box64.dylib" )) return "box64-bridge";
    if (!strcmp( leaf, "libigamecx-box64-32.dylib" )) return "box64-bridge";
    if (!strcmp( leaf, "win32u.so" )) return "win32u";
    if (!strcmp( leaf, "wineios.drv.so" )) return "wineios";
    return "unknown";
}

enum igx_role_image
{
    IGX_ROLE_IMAGE_STEAM,
    IGX_ROLE_IMAGE_WEBHELPER,
    IGX_ROLE_IMAGE_CRASH_HANDLER,
    IGX_ROLE_IMAGE_DRIVER_QUERY,
    IGX_ROLE_IMAGE_OTHER,
    IGX_ROLE_IMAGE_3DMARK,
    IGX_ROLE_IMAGE_JAVA,
    IGX_ROLE_IMAGE_INSTALLER,
    IGX_ROLE_IMAGE_STEAM_SERVICE,
    IGX_ROLE_IMAGE_TIMESPY,
    IGX_ROLE_IMAGE_SYSTEMINFO,
    IGX_ROLE_IMAGE_ADAPTERINFO,
    IGX_ROLE_IMAGE_DXINFO,
    IGX_ROLE_IMAGE_DXRINFO,
    IGX_ROLE_IMAGE_STORAGECOLLECTOR,
    IGX_ROLE_IMAGE_STORAGEREADER,
    IGX_ROLE_IMAGE_ARCHDETECT,
    IGX_ROLE_IMAGE_WINEDEBUGGER,
    IGX_ROLE_IMAGE_SYSTEMINFO_SETUP,
    IGX_ROLE_IMAGE_SERVICES,
    IGX_ROLE_IMAGE_RPCSS,
    IGX_ROLE_IMAGE_PLUGPLAY,
    IGX_ROLE_IMAGE_STEAM_OVERLAY,
    IGX_ROLE_IMAGE_SLINFO,
    IGX_ROLE_IMAGE_CMD,
    IGX_ROLE_IMAGE_ARCH_LAUNCHER,
    IGX_ROLE_IMAGE_WILDS_DEMO
};

enum igx_role_kind
{
    IGX_ROLE_NOT_CEF,
    IGX_ROLE_TYPE_ABSENT,
    IGX_ROLE_GPU_PROCESS,
    IGX_ROLE_RENDERER,
    IGX_ROLE_UTILITY,
    IGX_ROLE_CRASHPAD,
    IGX_ROLE_UNKNOWN,
    IGX_ROLE_AMBIGUOUS,
    IGX_ROLE_INVALID
};

enum igx_role_parse
{
    IGX_ROLE_PARSE_OK,
    IGX_ROLE_PARSE_AMBIGUOUS,
    IGX_ROLE_PARSE_INVALID
};

enum igx_role_stdin_completion
{
    IGX_ROLE_STDIN_SYNC,
    IGX_ROLE_STDIN_ASYNC
};

enum igx_role_stdin_status
{
    IGX_ROLE_STDIN_SUCCESS,
    IGX_ROLE_STDIN_EOF,
    IGX_ROLE_STDIN_PIPE_BROKEN,
    IGX_ROLE_STDIN_OTHER
};

enum igx_role_stdin_identification
{
    IGX_ROLE_STDIN_NO_INPUT_COPY,
    IGX_ROLE_STDIN_MISMATCH,
    IGX_ROLE_STDIN_MATCH
};

enum igx_role_surface_outcome
{
    IGX_ROLE_SURFACE_CREATED,
    IGX_ROLE_SURFACE_REUSED,
    IGX_ROLE_SURFACE_NO_HOST_LAYER,
    IGX_ROLE_SURFACE_EGL_BAD_ALLOC,
    IGX_ROLE_SURFACE_EGL_OTHER,
    IGX_ROLE_SURFACE_CLIENT_LAYER_REFUSED,
    IGX_ROLE_SURFACE_NOT_ATTEMPTED
};

struct igx_role_metadata
{
    enum igx_role_image image;
    enum igx_role_kind role;
    enum igx_role_parse parse;
    unsigned int disable_gpu;
    unsigned int in_process_gpu;
    unsigned int topology_unsafe;
};

static inline uint16_t igx_role_ascii_lower( uint16_t ch )
{
    return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch;
}

static inline int igx_role_ascii_equal( const uint16_t *value, size_t length, const char *ascii,
                                        int insensitive )
{
    size_t i;
    for (i = 0; ascii[i]; ++i)
    {
        uint16_t ch;
        if (i >= length) return 0;
        ch = insensitive ? igx_role_ascii_lower( value[i] ) : value[i];
        if (ch != (unsigned char)ascii[i]) return 0;
    }
    return i == length;
}

static inline int igx_role_switch_key( const uint16_t *value, size_t length, const char *key )
{
    size_t start, i;
    if (!length || (value[0] != '-' && value[0] != '/')) return 0;
    start = length > 1 && value[0] == '-' && value[1] == '-' ? 2 : 1;
    for (i = 0; key[i]; ++i)
        if (start + i >= length || igx_role_ascii_lower( value[start + i] ) != key[i]) return 0;
    return start + i == length || value[start + i] == '=';
}

static inline enum igx_role_image igx_role_classify_image( const uint16_t *value, size_t length )
{
    size_t start = 0, i;
    if (!value) return IGX_ROLE_IMAGE_OTHER;
    for (i = 0; i < length; ++i)
    {
        if (!value[i]) return IGX_ROLE_IMAGE_OTHER;
        if (value[i] == '/' || value[i] == '\\') start = i + 1;
    }
    value += start;
    length -= start;
    if (igx_role_ascii_equal( value, length, "steam.exe", 1 ))
        return IGX_ROLE_IMAGE_STEAM;
    if (igx_role_ascii_equal( value, length, "steamwebhelper.exe", 1 ))
        return IGX_ROLE_IMAGE_WEBHELPER;
    if (igx_role_ascii_equal( value, length, "crashhandler.exe", 1 ) ||
        igx_role_ascii_equal( value, length, "steamerrorreporter64.exe", 1 ) ||
        igx_role_ascii_equal( value, length, "steamerrorreporter.exe", 1 ))
        return IGX_ROLE_IMAGE_CRASH_HANDLER;
    if (igx_role_ascii_equal( value, length, "gldriverquery.exe", 1 ) ||
        igx_role_ascii_equal( value, length, "gldriverquery64.exe", 1 ) ||
        igx_role_ascii_equal( value, length, "vulkandriverquery.exe", 1 ) ||
        igx_role_ascii_equal( value, length, "vulkandriverquery64.exe", 1 ))
        return IGX_ROLE_IMAGE_DRIVER_QUERY;
    if (igx_role_ascii_equal( value, length, "3dmark.exe", 1 )) return IGX_ROLE_IMAGE_3DMARK;
    if (igx_role_ascii_equal( value, length, "javaw.exe", 1 ) ||
        igx_role_ascii_equal( value, length, "java.exe", 1 )) return IGX_ROLE_IMAGE_JAVA;
    if (igx_role_ascii_equal( value, length, "msiexec.exe", 1 ) ||
        igx_role_ascii_equal( value, length, "vcredist_x86.exe", 1 ) ||
        igx_role_ascii_equal( value, length, "vcredist_x64.exe", 1 )) return IGX_ROLE_IMAGE_INSTALLER;
    if (igx_role_ascii_equal( value, length, "steamservice.exe", 1 ) ||
        igx_role_ascii_equal( value, length, "steamservice64.exe", 1 )) return IGX_ROLE_IMAGE_STEAM_SERVICE;
    if (igx_role_ascii_equal( value, length, "3dmarktimespy.exe", 1 )) return IGX_ROLE_IMAGE_TIMESPY;
    if (igx_role_ascii_equal( value, length, "systeminfohelper.exe", 1 )) return IGX_ROLE_IMAGE_SYSTEMINFO;
    if (igx_role_ascii_equal( value, length, "adapter_info.exe", 1 )) return IGX_ROLE_IMAGE_ADAPTERINFO;
    if (igx_role_ascii_equal( value, length, "dxinfo.exe", 1 )) return IGX_ROLE_IMAGE_DXINFO;
    if (igx_role_ascii_equal( value, length, "dxr_info.exe", 1 )) return IGX_ROLE_IMAGE_DXRINFO;
    if (igx_role_ascii_equal( value, length, "directstoragecollector.exe", 1 )) return IGX_ROLE_IMAGE_STORAGECOLLECTOR;
    if (igx_role_ascii_equal( value, length, "storagereader.exe", 1 )) return IGX_ROLE_IMAGE_STORAGEREADER;
    if (igx_role_ascii_equal( value, length, "detectarchitecture.exe", 1 )) return IGX_ROLE_IMAGE_ARCHDETECT;
    if (igx_role_ascii_equal( value, length, "winedbg.exe", 1 )) return IGX_ROLE_IMAGE_WINEDEBUGGER;
    if (igx_role_ascii_equal( value, length, "systeminfosetupassistant.exe", 1 )) return IGX_ROLE_IMAGE_SYSTEMINFO_SETUP;
    if (igx_role_ascii_equal( value, length, "services.exe", 1 )) return IGX_ROLE_IMAGE_SERVICES;
    if (igx_role_ascii_equal( value, length, "rpcss.exe", 1 )) return IGX_ROLE_IMAGE_RPCSS;
    if (igx_role_ascii_equal( value, length, "plugplay.exe", 1 )) return IGX_ROLE_IMAGE_PLUGPLAY;
    if (igx_role_ascii_equal( value, length, "gameoverlayui.exe", 1 ) ||
        igx_role_ascii_equal( value, length, "gameoverlayui64.exe", 1 )) return IGX_ROLE_IMAGE_STEAM_OVERLAY;
    if (igx_role_ascii_equal( value, length, "slinfo.exe", 1 )) return IGX_ROLE_IMAGE_SLINFO;
    if (igx_role_ascii_equal( value, length, "cmd.exe", 1 )) return IGX_ROLE_IMAGE_CMD;
    if (igx_role_ascii_equal( value, length, "monsterhunterwilds.exe", 1 )) return IGX_ROLE_IMAGE_WILDS_DEMO;
    if (igx_role_ascii_equal( value, length, "x86launcher.exe", 1 ) ||
        igx_role_ascii_equal( value, length, "x64launcher.exe", 1 )) return IGX_ROLE_IMAGE_ARCH_LAUNCHER;
    return IGX_ROLE_IMAGE_OTHER;
}

static const char *const igx_role_dependency_names[] = {
    "mf.dll", "mfplat.dll", "mfreadwrite.dll", "propsys.dll", "uiautomationcore.dll",
    "oleacc.dll", "pdh.dll", "powrprof.dll", "fontsub.dll", "urlmon.dll", "ndfapi.dll",
    "bthprops.cpl", "wevtapi.dll", "cryptui.dll", "winusb.dll", "credui.dll", "esent.dll",
    "api-ms-win-power-setting-l1-1-0.dll", "wldap32.dll"
};

static inline int igx_role_dependency_index( const uint16_t *value, size_t bytes )
{
    size_t i, start = 0, length;
    if (!value || (bytes & 1) || bytes > UINT16_MAX) return -1;
    length = bytes / 2;
    for (i = 0; i < length; ++i)
    {
        if (!value[i]) return -1;
        if (value[i] == '/' || value[i] == '\\') start = i + 1;
    }
    for (i = 0; i < sizeof(igx_role_dependency_names) / sizeof(*igx_role_dependency_names); ++i)
        if (igx_role_ascii_equal( value + start, length - start, igx_role_dependency_names[i], 1 ))
            return i;
    return -1;
}

static inline struct igx_role_metadata igx_role_classify( const uint16_t *image,
                                                          size_t image_bytes,
                                                          const uint16_t *command,
                                                          size_t command_bytes )
{
    struct igx_role_metadata out = { IGX_ROLE_IMAGE_OTHER, IGX_ROLE_NOT_CEF,
                                     IGX_ROLE_PARSE_OK, 0, 0, 0 };
    size_t image_len, command_len, pos = 0, token_index = 0;
    int found_type = 0, ambiguous = 0;
    enum igx_role_kind found_role = IGX_ROLE_TYPE_ABSENT;

    if (image_bytes > UINT16_MAX || command_bytes > UINT16_MAX ||
        (image_bytes & 1) || (command_bytes & 1) || (!image && image_bytes) ||
        (!command && command_bytes)) goto invalid;
    image_len = image_bytes / 2;
    command_len = command_bytes / 2;
    for (pos = 0; pos < image_len; ++pos) if (!image[pos]) goto invalid;
    pos = 0;
    out.image = igx_role_classify_image( image, image_len );
    if (out.image != IGX_ROLE_IMAGE_WEBHELPER)
    {
        out.role = IGX_ROLE_NOT_CEF;
        return out;
    }

    while (pos < command_len)
    {
        uint16_t token[64];
        size_t token_len = 0, backslashes = 0;
        int in_quotes = 0;

        while (pos < command_len && (command[pos] == ' ' || command[pos] == '\t')) pos++;
        if (pos == command_len) break;
        while (pos < command_len)
        {
            uint16_t ch = command[pos];
            if (!ch) goto invalid;
            if ((ch == ' ' || ch == '\t') && !in_quotes) break;
            if (ch == '\\')
            {
                if (token_len < sizeof(token) / sizeof(token[0])) token[token_len] = ch;
                token_len++;
                backslashes++;
                pos++;
                continue;
            }
            if (ch == '"')
            {
                size_t remove;
                if (!(backslashes & 1))
                {
                    remove = backslashes / 2;
                    token_len = token_len >= remove ? token_len - remove : 0;
                    if (in_quotes && pos + 1 < command_len && command[pos + 1] == '"')
                    {
                        if (token_len < sizeof(token) / sizeof(token[0])) token[token_len] = '"';
                        token_len++;
                        pos++;
                    }
                    else in_quotes = !in_quotes;
                }
                else
                {
                    remove = backslashes / 2 + 1;
                    token_len = token_len >= remove ? token_len - remove : 0;
                    if (token_len < sizeof(token) / sizeof(token[0])) token[token_len] = '"';
                    token_len++;
                }
                backslashes = 0;
                pos++;
                continue;
            }
            if (token_len < sizeof(token) / sizeof(token[0])) token[token_len] = ch;
            token_len++;
            backslashes = 0;
            pos++;
        }
        if (in_quotes) goto invalid;
        if (token_index++)
        {
            if (igx_role_ascii_equal( token, token_len, "--disable-gpu", 0 )) out.disable_gpu = 1;
            if (igx_role_switch_key( token, token_len, "in-process-gpu" )) out.in_process_gpu = 1;
            if (igx_role_switch_key( token, token_len, "type" ) ||
                igx_role_ascii_equal( token, token_len, "--", 0 )) out.topology_unsafe = 1;
            static const char prefix[] = "--type=";
            size_t i;
            int is_type = token_len >= sizeof(prefix) - 1;
            for (i = 0; is_type && i < sizeof(prefix) - 1; ++i)
                if (token[i] != (unsigned char)prefix[i]) is_type = 0;
            if (is_type)
            {
                enum igx_role_kind role = IGX_ROLE_UNKNOWN;
                const uint16_t *value = token + sizeof(prefix) - 1;
                size_t value_len = token_len - (sizeof(prefix) - 1);
                if (igx_role_ascii_equal( value, value_len, "gpu-process", 0 )) role = IGX_ROLE_GPU_PROCESS;
                else if (igx_role_ascii_equal( value, value_len, "renderer", 0 )) role = IGX_ROLE_RENDERER;
                else if (igx_role_ascii_equal( value, value_len, "utility", 0 )) role = IGX_ROLE_UTILITY;
                else if (igx_role_ascii_equal( value, value_len, "crashpad-handler", 0 )) role = IGX_ROLE_CRASHPAD;
                if (found_type) ambiguous = 1;
                found_type = 1;
                found_role = role;
            }
        }
        while (pos < command_len && (command[pos] == ' ' || command[pos] == '\t')) pos++;
    }
    if (!token_index) goto invalid;
    if (ambiguous)
    {
        out.role = IGX_ROLE_AMBIGUOUS;
        out.parse = IGX_ROLE_PARSE_AMBIGUOUS;
    }
    else out.role = found_type ? found_role : IGX_ROLE_TYPE_ABSENT;
    return out;

invalid:
    out.role = IGX_ROLE_INVALID;
    out.parse = IGX_ROLE_PARSE_INVALID;
    return out;
}

static inline int igx_role_inline_gpu_candidate( struct igx_role_metadata value )
{
    return value.image == IGX_ROLE_IMAGE_WEBHELPER && value.parse == IGX_ROLE_PARSE_OK &&
           value.role == IGX_ROLE_TYPE_ABSENT && value.disable_gpu && !value.in_process_gpu &&
           !value.topology_unsafe;
}

static inline const char *igx_role_image_name( enum igx_role_image value )
{
    static const char *const names[] = { "steam", "steamwebhelper", "steam-crash-handler",
        "steam-driver-query", "other-image", "3dmark-launcher", "java-runtime",
        "installer", "steam-service", "timespy-workload", "system-info-helper", "adapter-info",
        "dx-info", "dxr-info", "storage-collector", "storage-reader", "architecture-detector", "wine-debugger",
        "system-info-setup", "wine-services", "wine-rpcss", "wine-plugplay", "steam-overlay",
        "sl-info", "command-shell", "architecture-launcher", "wilds-demo" };
    return (unsigned int)value < sizeof(names) / sizeof(*names) ? names[value] : "other-image";
}

static inline const char *igx_role_kind_name( enum igx_role_kind value )
{
    static const char *const names[] = { "not-cef", "type-absent", "gpu-process", "renderer",
                                         "utility", "crashpad", "unknown", "ambiguous", "invalid" };
    return value <= IGX_ROLE_INVALID ? names[value] : "invalid";
}

static inline const char *igx_role_parse_name( enum igx_role_parse value )
{
    static const char *const names[] = { "ok", "ambiguous", "invalid" };
    return value <= IGX_ROLE_PARSE_INVALID ? names[value] : "invalid";
}

static inline void igx_role_write_stdin_read( FILE *stream, unsigned int host_pid,
                                               unsigned int wine_pid,
                                               enum igx_role_stdin_completion completion,
                                               enum igx_role_stdin_status status,
                                               uint32_t bytes )
{
    static const char *const completion_names[] = { "sync", "async" };
    static const char *const status_names[] = { "success", "eof", "pipe-broken", "other" };

    if ((unsigned int)completion >= sizeof(completion_names) / sizeof(*completion_names) ||
        (unsigned int)status >= sizeof(status_names) / sizeof(*status_names)) return;
    fprintf( stream, "[igx-role-v1] phase=stdin-read host-pid=%u wine-pid=%u "
             "image=java-runtime stdin=yes completion=%s status=%s bytes=%u\n",
             host_pid, wine_pid, completion_names[completion], status_names[status], bytes );
}

static inline void igx_role_write_stdin_identification( FILE *stream, unsigned int host_pid,
                                                         unsigned int wine_pid,
                                                         enum igx_role_stdin_identification result )
{
    static const char *const result_names[] = { "no-input-copy", "mismatch", "match" };

    if ((unsigned int)result >= sizeof(result_names) / sizeof(*result_names)) return;
    fprintf( stream, "[igx-role-v1] phase=stdin-identification host-pid=%u wine-pid=%u "
             "image=java-runtime result=%s\n", host_pid, wine_pid, result_names[result] );
}

static inline const char *igx_role_surface_name( enum igx_role_surface_outcome value )
{
    static const char *const names[] = { "created", "reused", "no-host-layer", "egl-bad-alloc",
                                         "egl-other", "client-layer-refused", "not-attempted" };
    return value <= IGX_ROLE_SURFACE_NOT_ATTEMPTED ? names[value] : "not-attempted";
}

static inline void igx_role_write_root( FILE *stream, int fixture, int accepted )
{
    if (!accepted)
        fputs( "[igx-role-v1] phase=root-refused reason=image-or-args\n", stream );
    else if (fixture)
        fputs( "[igx-role-v1] phase=root-validated image=fixture args=0\n", stream );
    else
        fputs( "[igx-role-v1] phase=root-validated image=steam args=0\n", stream );
}

static inline void igx_role_write_spawn( FILE *stream, unsigned int host_pid,
                                         unsigned int host_ppid, unsigned int caller_wine_pid,
                                         unsigned int child_wine_pid,
                                         const struct igx_role_metadata *metadata )
{
    fprintf( stream, "[igx-role-v1] phase=spawn-allocated host-pid=%u host-ppid=%u "
             "caller-wine-pid=%u child-wine-pid=%u image=%s role=%s parse=%s\n",
             host_pid, host_ppid, caller_wine_pid, child_wine_pid,
             igx_role_image_name( metadata->image ), igx_role_kind_name( metadata->role ),
             igx_role_parse_name( metadata->parse ) );
}

static inline void igx_role_write_started( FILE *stream, unsigned int host_pid,
                                           unsigned int host_ppid, unsigned int wine_pid,
                                           const struct igx_role_metadata *metadata )
{
    fprintf( stream, "[igx-role-v1] phase=child-started host-pid=%u host-ppid=%u "
             "wine-pid=%u image=%s role=%s parse=%s\n", host_pid, host_ppid, wine_pid,
             igx_role_image_name( metadata->image ), igx_role_kind_name( metadata->role ),
             igx_role_parse_name( metadata->parse ) );
}

static inline void igx_role_write_surface( FILE *stream, unsigned int host_pid,
                                           unsigned int host_ppid, unsigned int wine_pid,
                                           const struct igx_role_metadata *metadata,
                                           enum igx_role_surface_outcome outcome )
{
    fprintf( stream, "[igx-role-v1] phase=surface-request host-pid=%u host-ppid=%u "
             "wine-pid=%u image=%s role=%s parse=%s outcome=%s\n", host_pid, host_ppid,
             wine_pid, igx_role_image_name( metadata->image ),
             igx_role_kind_name( metadata->role ), igx_role_parse_name( metadata->parse ),
             igx_role_surface_name( outcome ) );
}

#endif
