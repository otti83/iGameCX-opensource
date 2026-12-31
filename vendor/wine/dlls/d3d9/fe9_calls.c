#if 0
#pragma makedep unix
#endif

#define COBJMACROS
#define INITGUID
#ifndef WIDL_EXPLICIT_AGGREGATE_RETURNS
#define WIDL_EXPLICIT_AGGREGATE_RETURNS
#endif

#include <vkd3d_d3d9.h>

#include <dlfcn.h>
#include <mach/mach.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include <string.h>

#define FE9_WIRE_ONLY
#include "fe9_unixlib.h"
#include "igxmt_backend.h"
#include "wine/igx_presentation.h"
#include "wine/igx_slot_heap.h"
#include <pthread.h>
#include <unistd.h>

#define FE9_E_FAIL ((uint32_t)0x80004005)

static int fe9_trace_gated, fe9_trace_open;

static int igx_fe9_trace(void)
{
    static int t = -1;
    static long emitted, cap = -1;

    if (t < 0) t = getenv( "IGAMECX_D9THIN_TRACE" ) ? 1 : 0;
    if (!t) return 0;
    if (fe9_trace_gated && !fe9_trace_open) return 0;
    if (cap < 0)
    {
        const char *e = getenv( "IGAMECX_D9THIN_TRACE_MAX" );
        cap = (e && *e) ? atol( e ) : 200000;
    }
    if (!cap) return 1;
    if (++emitted <= cap) return 1;
    if (emitted == cap + 1)
        fprintf( stderr, "[fe9] trace capped at %ld lines — set IGAMECX_D9THIN_TRACE_MAX=0 "
                         "for unbounded, or use IGAMECX_D9THIN_CENSUS=1 for per-op counts\n", cap );
    return 0;
}
#define FE9_TRACE(...) do { if (igx_fe9_trace()) fprintf( stderr, __VA_ARGS__ ); } while (0)

#define FE9_CENSUS_OPS 512
static unsigned int fe9_census_count[FE9_CENSUS_OPS];
static unsigned int fe9_census_fail[FE9_CENSUS_OPS];
static uint32_t     fe9_census_first_hr[FE9_CENSUS_OPS];
static const char *fe9_op_name( uint32_t op );
static int  igx_fe9_redundant( void );
static void fe9_redundant_dump( void );
static int  igx_fe9_constcensus( void );
static void fe9_const_dump( unsigned int presents );
static void fe9_lock_stats( unsigned *live, unsigned *peak );
static void fe9_lock_rect_stats( unsigned *full, unsigned *partial );
static void fe9_lock_move_stats( unsigned *n, unsigned *discard, unsigned *readonly,
                                 unsigned long long *fetched, unsigned long long *stored );

static int igx_fe9_texcensus(void)
{
    static int c = -1;
    if (c < 0)
    {
        const char *e = getenv( "IGAMECX_D9THIN_TEXCENSUS" );
        c = (e && *e && *e != '0') ? 1 : 0;
    }
    return c;
}

static int igx_fe9_census(void)
{
    static int c = -1;
    if (c < 0)
    {
        const char *e = getenv( "IGAMECX_D9THIN_CENSUS" );
        c = (e && *e && *e != '0') ? 1 : 0;
    }
    return c;
}

static void fe9_census_dump( const char *why )
{
    unsigned int i, total = 0;
    static struct timeval t0;
    struct timeval now;
    double el;

    gettimeofday( &now, NULL );
    if (!t0.tv_sec) t0 = now;
    el = (now.tv_sec - t0.tv_sec) + (now.tv_usec - t0.tv_usec) / 1e6;
    fprintf( stderr, "[fe9 census] ==== %s ==== t=%.1fs\n", why, el );
    for (i = 0; i < FE9_CENSUS_OPS; i++)
    {
        if (!fe9_census_count[i]) continue;
        total += fe9_census_count[i];
        if (fe9_census_fail[i])
            fprintf( stderr, "[fe9 census] %-40s %10u  FAIL %u (first hr=%#x)\n",
                     fe9_op_name( i ), fe9_census_count[i], fe9_census_fail[i],
                     fe9_census_first_hr[i] );
        else
            fprintf( stderr, "[fe9 census] %-40s %10u\n", fe9_op_name( i ), fe9_census_count[i] );
    }
    {
        unsigned live, peak, rfull, rpart;
        fe9_lock_stats( &live, &peak );
        fprintf( stderr, "[fe9 census] live locks %u (peak %u)\n", live, peak );
        fe9_lock_rect_stats( &rfull, &rpart );
        fprintf( stderr, "[fe9 census] lock RECTs: %u whole-level, %u SUB-RECT\n", rfull, rpart );
        {
            unsigned ln, ldis, lro;
            unsigned long long lf, ls;
            fe9_lock_move_stats( &ln, &ldis, &lro, &lf, &ls );
            fprintf( stderr, "[fe9 census] locks %u (DISCARD %u, READONLY %u), "
                             "fetched %llu MB, stored %llu MB\n",
                     ln, ldis, lro, lf >> 20, ls >> 20 );
        }
    }
    fprintf( stderr, "[fe9 census] total calls %u\n", total );
    if (igx_fe9_redundant()) fe9_redundant_dump();
    if (igx_fe9_constcensus())
    {
        static unsigned int last_presents;
        unsigned int now_presents = fe9_census_count[FE9_OP_DEV_PRESENT];
        fe9_const_dump( now_presents - last_presents );
        last_presents = now_presents;
    }
    fflush( stderr );
}

#define FE9_RS_MAX   256
#define FE9_SS_MAX    20
#define FE9_SS_TYPES  16
#define FE9_TSS_STAGES 8
#define FE9_TSS_TYPES 34

static unsigned char fe9_rs_valid[FE9_RS_MAX];
static uint32_t      fe9_rs_shadow[FE9_RS_MAX];
static unsigned char fe9_ss_valid[FE9_SS_MAX][FE9_SS_TYPES];
static uint32_t      fe9_ss_shadow[FE9_SS_MAX][FE9_SS_TYPES];
static unsigned char fe9_tss_valid[FE9_TSS_STAGES][FE9_TSS_TYPES];
static uint32_t      fe9_tss_shadow[FE9_TSS_STAGES][FE9_TSS_TYPES];
static unsigned int  fe9_redun_same[3], fe9_redun_total[3], fe9_redun_unmapped[3];
static unsigned int  fe9_redun_stateblock_ops;

static int igx_fe9_redundant(void)
{
    static int c = -1;
    if (c < 0)
    {
        const char *e = getenv( "IGAMECX_D9THIN_REDUNDANT" );
        c = (e && *e && *e != '0') ? 1 : 0;
    }
    return c;
}

static int fe9_sampler_slot( uint64_t sampler )
{
    if (sampler < 16) return (int)sampler;
    if (sampler >= 257 && sampler <= 260) return 16 + (int)(sampler - 257);
    return -1;
}

static void fe9_redundant_record( uint32_t op, const uint64_t *a )
{
    int slot;

    switch (op)
    {
    case FE9_OP_DEV_SET_RENDER_STATE:
        if (a[0] >= FE9_RS_MAX) { fe9_redun_unmapped[0]++; return; }
        fe9_redun_total[0]++;
        if (fe9_rs_valid[a[0]] && fe9_rs_shadow[a[0]] == (uint32_t)a[1]) fe9_redun_same[0]++;
        fe9_rs_valid[a[0]] = 1;
        fe9_rs_shadow[a[0]] = (uint32_t)a[1];
        break;
    case FE9_OP_DEV_SET_SAMPLER_STATE:
        slot = fe9_sampler_slot( a[0] );
        if (slot < 0 || a[1] >= FE9_SS_TYPES) { fe9_redun_unmapped[1]++; return; }
        fe9_redun_total[1]++;
        if (fe9_ss_valid[slot][a[1]] && fe9_ss_shadow[slot][a[1]] == (uint32_t)a[2])
            fe9_redun_same[1]++;
        fe9_ss_valid[slot][a[1]] = 1;
        fe9_ss_shadow[slot][a[1]] = (uint32_t)a[2];
        break;
    case FE9_OP_DEV_SET_TEXTURE_STAGE_STATE:
        if (a[0] >= FE9_TSS_STAGES || a[1] >= FE9_TSS_TYPES) { fe9_redun_unmapped[2]++; return; }
        fe9_redun_total[2]++;
        if (fe9_tss_valid[a[0]][a[1]] && fe9_tss_shadow[a[0]][a[1]] == (uint32_t)a[2])
            fe9_redun_same[2]++;
        fe9_tss_valid[a[0]][a[1]] = 1;
        fe9_tss_shadow[a[0]][a[1]] = (uint32_t)a[2];
        break;
    case FE9_OP_DEV_BEGIN_STATE_BLOCK:
    case FE9_OP_DEV_END_STATE_BLOCK:
    case FE9_OP_SB_APPLY:
    case FE9_OP_SB_CAPTURE:
        fe9_redun_stateblock_ops++;
        break;
    default:
        break;
    }
}

static void fe9_redundant_dump( void )
{
    static const char *names[3] = { "SetRenderState", "SetSamplerState", "SetTextureStageState" };
    unsigned int i, same = 0, total = 0;

    for (i = 0; i < 3; i++)
    {
        if (!fe9_redun_total[i] && !fe9_redun_unmapped[i]) continue;
        same += fe9_redun_same[i];
        total += fe9_redun_total[i];
        fprintf( stderr, "[fe9 redundant] %-22s %10u of %10u already set (%.1f%%)",
                 names[i], fe9_redun_same[i], fe9_redun_total[i],
                 fe9_redun_total[i] ? 100.0 * fe9_redun_same[i] / fe9_redun_total[i] : 0.0 );
        if (fe9_redun_unmapped[i])
            fprintf( stderr, "  [%u out of table, NOT counted]", fe9_redun_unmapped[i] );
        fprintf( stderr, "\n" );
    }
    if (total)
        fprintf( stderr, "[fe9 redundant] combined %u of %u (%.1f%%) -- that fraction of these"
                 " crossings could be answered without leaving the guest\n",
                 same, total, 100.0 * same / total );
    if (fe9_redun_stateblock_ops)
        fprintf( stderr, "[fe9 redundant] 🔴 %u state-block ops were seen: they move state without"
                 " passing through here, so the shadow may be stale and these numbers OVERSTATE"
                 " redundancy. Do not build a filter on them.\n", fe9_redun_stateblock_ops );
    fflush( stderr );
}

#define FE9_CF_REGS 256
enum { FE9_CF_VS = 0, FE9_CF_PS = 1 };

struct fe9_const_stat
{
    unsigned int calls, same_calls, part_calls, first_calls, oversize_calls;
    unsigned long long regs, regs_changed, bytes;
    unsigned int count_hist[9];
    unsigned int start_hist[6];
};

static uint32_t      fe9_cf_shadow[2][FE9_CF_REGS][4];
static unsigned char fe9_cf_valid[2][FE9_CF_REGS];
static struct fe9_const_stat fe9_cf[2];
static unsigned int  fe9_cf_stateblock_ops;

static int igx_fe9_constcensus(void)
{
    static int c = -1;
    if (c < 0)
    {
        const char *e = getenv( "IGAMECX_D9THIN_CONSTCENSUS" );
        c = (e && *e && *e != '0') ? 1 : 0;
    }
    return c;
}

static unsigned int fe9_cf_count_bucket( unsigned int n )
{
    if (n <= 4) return n - 1;
    if (n <= 8) return 4;
    if (n <= 16) return 5;
    if (n <= 32) return 6;
    if (n <= 64) return 7;
    return 8;
}

static unsigned int fe9_cf_start_bucket( unsigned int r )
{
    if (r < 16) return 0;
    if (r < 32) return 1;
    if (r < 64) return 2;
    if (r < 128) return 3;
    if (r < 256) return 4;
    return 5;
}

static void fe9_const_record( int stage, const uint64_t *a, const void *payload,
                              uint32_t in_size )
{
    struct fe9_const_stat *s = &fe9_cf[stage];
    const uint32_t *src = (const uint32_t *)payload;
    unsigned int start = (unsigned int)a[0], count = (unsigned int)a[1], i;
    unsigned int changed = 0, unseen = 0;

    if (!count) return;
    s->calls++;
    s->count_hist[fe9_cf_count_bucket( count )]++;
    s->start_hist[fe9_cf_start_bucket( start )]++;
    s->regs += count;
    s->bytes += (unsigned long long)count * 16u;
    if (start >= FE9_CF_REGS || count > FE9_CF_REGS - start
        || in_size < count * 16u)
    {
        s->oversize_calls++;
        return;
    }
    for (i = 0; i < count; i++)
    {
        uint32_t *dst = fe9_cf_shadow[stage][start + i];
        const uint32_t *v = src + i * 4u;
        if (!fe9_cf_valid[stage][start + i]) { unseen++; }
        else if (dst[0] != v[0] || dst[1] != v[1] || dst[2] != v[2] || dst[3] != v[3])
            changed++;
        dst[0] = v[0]; dst[1] = v[1]; dst[2] = v[2]; dst[3] = v[3];
        fe9_cf_valid[stage][start + i] = 1;
    }
    s->regs_changed += changed + unseen;
    if (unseen) s->first_calls++;
    else if (!changed) s->same_calls++;
    else if (changed < count) s->part_calls++;
}

static void fe9_const_dump( unsigned int presents )
{
    static const char *stage_name[2] = { "SetVertexShaderConstantF",
                                         "SetPixelShaderConstantF" };
    static const char *count_label[9] = { "1", "2", "3", "4", "5-8", "9-16",
                                          "17-32", "33-64", "65+" };
    static const char *start_label[6] = { "0-15", "16-31", "32-63", "64-127",
                                          "128-255", "256+" };
    int st;
    unsigned int i;
    double f = presents ? (double)presents : 1.0;

    fprintf( stderr, "[fe9 const] ==== window of %u present(s) ====%s\n", presents,
             presents ? "" : "  🔴 ZERO presents: per-frame columns are meaningless" );
    for (st = 0; st < 2; st++)
    {
        struct fe9_const_stat *s = &fe9_cf[st];
        if (!s->calls) continue;
        fprintf( stderr, "[fe9 const] %-24s %8.1f calls/frame  %9.1f vec4/frame"
                 "  %9.1f KB/frame\n", stage_name[st], s->calls / f, s->regs / f,
                 s->bytes / f / 1024.0 );
        fprintf( stderr, "[fe9 const]   of those calls: %u identical bits over the whole"
                 " range (%.1f%%), %u partly changed, %u first sight\n",
                 s->same_calls, 100.0 * s->same_calls / s->calls, s->part_calls,
                 s->first_calls );
        fprintf( stderr, "[fe9 const]   registers: %.1f/frame set, %.1f/frame actually"
                 " CHANGED (%.1f%%) -- the rest is bytes moved for nothing\n",
                 s->regs / f, s->regs_changed / f,
                 s->regs ? 100.0 * (double)s->regs_changed / (double)s->regs : 0.0 );
        fprintf( stderr, "[fe9 const]   a filter would memcmp %.1f KB/frame to save"
                 " %.1f KB/frame of payload\n", s->bytes / f / 1024.0,
                 s->regs ? (s->bytes / f / 1024.0)
                           * (1.0 - (double)s->regs_changed / (double)s->regs) : 0.0 );
        fprintf( stderr, "[fe9 const]   count:" );
        for (i = 0; i < 9; i++)
            if (s->count_hist[i])
                fprintf( stderr, " %s=%u", count_label[i], s->count_hist[i] );
        fprintf( stderr, "\n[fe9 const]   start:" );
        for (i = 0; i < 6; i++)
            if (s->start_hist[i])
                fprintf( stderr, " %s=%u", start_label[i], s->start_hist[i] );
        fprintf( stderr, "\n" );
        if (s->oversize_calls)
            fprintf( stderr, "[fe9 const]   🔴 %u call(s) fell outside the shadow or"
                     " carried a short payload: counted, NOT compared\n", s->oversize_calls );
    }
    if (fe9_cf_stateblock_ops)
        fprintf( stderr, "[fe9 const] 🔴 %u state-block op(s) were seen: they move"
                 " constants without passing through here, so \"already there\""
                 " is OVERSTATED\n", fe9_cf_stateblock_ops );
    memset( fe9_cf, 0, sizeof(fe9_cf) );
    fe9_cf_stateblock_ops = 0;
    fflush( stderr );
}

static void fe9_census_record( uint32_t op, uint32_t hr )
{
    static unsigned int every;

    if (op >= FE9_CENSUS_OPS) return;
    if (!fe9_census_count[op]) fe9_census_first_hr[op] = 0;
    fe9_census_count[op]++;
    if (hr & 0x80000000u)
    {
        if (!fe9_census_fail[op]) fe9_census_first_hr[op] = hr;
        fe9_census_fail[op]++;
    }
    if (op != FE9_OP_DEV_PRESENT) return;
    if (!every)
    {
        const char *e = getenv( "IGAMECX_D9THIN_CENSUS_EVERY" );
        every = (e && atoi( e ) > 0) ? (unsigned int)atoi( e ) : 1000;
    }
    if (fe9_census_count[FE9_OP_DEV_PRESENT] % every == 0)
    {
        char buf[64];
        snprintf( buf, sizeof(buf), "after %u presents", fe9_census_count[FE9_OP_DEV_PRESENT] );
        fe9_census_dump( buf );
    }
}

static void *fe9_lib;
static IDirect3D9 * (WINAPI *p_Direct3DCreate9)( UINT sdk_version );

uint32_t igx_fe9_native_load( char *err, size_t errlen )
{
    if (fe9_lib && p_Direct3DCreate9) return 0;

    if (igxmt_backend_open( IGXMT_CORE_LEAF, "libd12mt9.dylib", "IGAMECX_D12MT9_PATH",
                            &fe9_lib, err, errlen ))
        return FE9_E_FAIL;

    *(void **)&p_Direct3DCreate9 = dlsym( fe9_lib, "Direct3DCreate9" );
    if (!p_Direct3DCreate9)
    {
        snprintf( err, errlen, "libd12mt9.dylib has no Direct3DCreate9" );
        return FE9_E_FAIL;
    }
    return 0;
}

void igx_fe9_op_create_d3d9( struct fe9_create_d3d9_params *p )
{
    IDirect3D9 *d3d9 = p_Direct3DCreate9 ? p_Direct3DCreate9( p->sdk_version ) : NULL;

    p->d3d9 = igx_slot_own( d3d9, IGX_SLOT_PARENT, NULL );
    p->hr = d3d9 ? 0 : FE9_E_FAIL;
    FE9_TRACE( "[fe9] Direct3DCreate9(%u) -> %p\n", p->sdk_version, (void *)d3d9 );
}

static const igx_host_presentation_v1 *fe9_present_svc( void )
{
    static const igx_host_presentation_v1 *svc;
    static int resolved;
    if (!resolved)
    {
        igx_host_presentation_get_v1_fn get = (igx_host_presentation_get_v1_fn)dlsym( RTLD_DEFAULT, "igx_host_presentation_get_v1" );
        const igx_host_presentation_v1 *t = get ? get() : NULL;
        if (t && t->version >= 1 && t->struct_size >= IGX_PRESENTATION_BASE_SIZE) svc = t;
        resolved = 1;
    }
    return svc;
}

static void fe9_state_present_target( IDirect3D9 *d3d9, void *layer, unsigned int client_w, unsigned int client_h );

#define FE9_SURFACE_MAX 32
static struct { void *device; uint64_t token; void *layer; } fe9_surfaces[FE9_SURFACE_MAX];
static pthread_mutex_t fe9_surfaces_mtx = PTHREAD_MUTEX_INITIALIZER;

static uint64_t fe9_surface_of( void *device, void **layer, int take )
{
    uint64_t token = 0;
    int i;
    if (!device) return 0;
    pthread_mutex_lock( &fe9_surfaces_mtx );
    for (i = 0; i < FE9_SURFACE_MAX; i++)
        if (fe9_surfaces[i].device == device)
        {
            token = fe9_surfaces[i].token;
            if (layer) *layer = fe9_surfaces[i].layer;
            if (take) memset( &fe9_surfaces[i], 0, sizeof(fe9_surfaces[i]) );
            break;
        }
    pthread_mutex_unlock( &fe9_surfaces_mtx );
    return token;
}

static int fe9_surface_add( void *device, uint64_t token, void *layer )
{
    int i, ok = 0;
    pthread_mutex_lock( &fe9_surfaces_mtx );
    for (i = 0; i < FE9_SURFACE_MAX && !ok; i++)
        if (!fe9_surfaces[i].device)
            fe9_surfaces[i].device = device, fe9_surfaces[i].token = token, fe9_surfaces[i].layer = layer, ok = 1;
    pthread_mutex_unlock( &fe9_surfaces_mtx );
    return ok;
}

static void fe9_set_frame( uint64_t token, const uint64_t *a )
{
    const igx_host_presentation_v1 *svc = fe9_present_svc();

    if (!(a[0] & FE9_HAS_FRAME) || !token || !svc || !IGX_PRESENTATION_HAS( svc, set_frame )) return;
    svc->set_frame( token, (int32_t)(uint32_t)a[1], (int32_t)(uint32_t)(a[1] >> 32), (uint32_t)a[2], (uint32_t)(a[2] >> 32),
                    (uint32_t)a[3], (uint32_t)(a[3] >> 32) );
}

static HRESULT fe9_create_chain( IDirect3DDevice9 *dev, const struct fe9_swapchain_desc *in, struct fe9_present_desc *out,
                                 IDirect3DSwapChain9 **chain )
{
    const igx_host_presentation_v1 *svc = fe9_present_svc();
    const int have_client = in->pp.client_width && in->pp.client_height;
    const unsigned int lw = have_client ? in->pp.client_width : in->pp.back_buffer_width;
    const unsigned int lh = have_client ? in->pp.client_height : in->pp.back_buffer_height;
    D3DPRESENT_PARAMETERS pp;
    IDirect3D9 *parent = NULL;
    void *layer = NULL;
    uint64_t token;
    HRESULT hr;

    *chain = NULL;
    if (!svc)
    {
        fprintf( stderr, "[fe9] CreateAdditionalSwapChain: the host has no presentation service, so there is one picture only\n" );
        return D3DERR_NOTAVAILABLE;
    }
    if (!(token = svc->prepare_surface( igx_self_slot(), in->pid, in->hwnd, in->root_hwnd, 9, lw, lh, &layer )) || !layer)
    {
        fprintf( stderr, "[fe9] CreateAdditionalSwapChain: the host refused a surface (%ux%u)\n", lw, lh );
        return D3DERR_NOTAVAILABLE;
    }
    if (SUCCEEDED(IDirect3DDevice9_GetDirect3D( dev, &parent )))
    {
        fe9_state_present_target( parent, layer, have_client ? lw : 0, have_client ? lh : 0 );
        IDirect3D9_Release( parent );
    }
    memset( &pp, 0, sizeof(pp) );
    pp.BackBufferWidth      = in->pp.back_buffer_width;
    pp.BackBufferHeight     = in->pp.back_buffer_height;
    pp.BackBufferFormat     = (D3DFORMAT)in->pp.back_buffer_format;
    pp.BackBufferCount      = in->pp.back_buffer_count;
    pp.SwapEffect           = (D3DSWAPEFFECT)in->pp.swap_effect;
    pp.hDeviceWindow        = (HWND)layer;
    pp.Windowed             = TRUE;
    pp.PresentationInterval = in->pp.presentation_interval;
    pp.Flags                = in->pp.flags;
    pp.MultiSampleType      = (D3DMULTISAMPLE_TYPE)in->pp.multisample_type;
    pp.MultiSampleQuality   = in->pp.multisample_quality;
    hr = IDirect3DDevice9_CreateAdditionalSwapChain( dev, &pp, chain );
    if (SUCCEEDED(hr) && *chain && !fe9_surface_add( *chain, token, layer ))
    {
        IDirect3DSwapChain9_Release( *chain );
        *chain = NULL;
        hr = D3DERR_NOTAVAILABLE;
    }
    if (FAILED(hr) || !*chain)
    {
        svc->cancel_surface( token );
        return FAILED(hr) ? hr : D3DERR_NOTAVAILABLE;
    }
    {
        const uint64_t place[4] = { FE9_HAS_FRAME, in->frame[0], in->frame[1], in->frame[2] };
        fe9_set_frame( token, place );
    }
    svc->commit_surface( token, *chain );
    out->back_buffer_width  = pp.BackBufferWidth;
    out->back_buffer_height = pp.BackBufferHeight;
    out->back_buffer_format = pp.BackBufferFormat;
    out->back_buffer_count  = pp.BackBufferCount;
    return D3D_OK;
}

void igx_fe9_op_release( struct fe9_release_params *p )
{
    IUnknown *unk = (IUnknown *)(uintptr_t)p->handle;
    igx_slot_disown( p->handle );
    if (unk && !IUnknown_Release( unk ) && fe9_present_svc())
    {
        uint64_t token = fe9_surface_of( unk, NULL, 1 );
        if (token) fe9_present_svc()->release_surface( token );
    }
}

static const GUID fe9_IID_ID9FEHostConfig =
    { 0x6a3d1c52, 0x90b7, 0x4f0e, { 0x9c, 0x41, 0x2b, 0x77, 0xd5, 0x13, 0xe8, 0x09 } };
struct fe9_host_config;
struct fe9_host_config_vtbl
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)( struct fe9_host_config *, REFIID, void ** );
    ULONG   (STDMETHODCALLTYPE *AddRef)( struct fe9_host_config * );
    ULONG   (STDMETHODCALLTYPE *Release)( struct fe9_host_config * );
    HRESULT (STDMETHODCALLTYPE *SetAdapterDisplayMode)( struct fe9_host_config *, UINT, UINT, UINT );
    HRESULT (STDMETHODCALLTYPE *SetPresentTargetSize)( struct fe9_host_config *, void *, UINT, UINT );
};
struct fe9_host_config { const struct fe9_host_config_vtbl *vtbl; };

static struct fe9_host_config *fe9_host_config( IDirect3D9 *d3d9 )
{
    struct fe9_host_config *cfg = NULL;
    static int said;

    if (!d3d9) return NULL;
    if (FAILED(IDirect3D9_QueryInterface( d3d9, &fe9_IID_ID9FEHostConfig, (void **)&cfg )) || !cfg)
    {
        if (!said++)
            fprintf( stderr, "[fe9] libd12mt9 has no ID9FEHostConfig: the display mode and the "
                             "window client size cannot be stated to it (stale front end?)\n" );
        return NULL;
    }
    return cfg;
}

static void fe9_state_present_target( IDirect3D9 *d3d9, void *layer, unsigned int client_w,
                                      unsigned int client_h )
{
    struct fe9_host_config *cfg = fe9_host_config( d3d9 );

    if (!cfg) return;
    cfg->vtbl->SetPresentTargetSize( cfg, layer, client_w, client_h );
    cfg->vtbl->Release( cfg );
}

void igx_fe9_op_get_adapter_display_mode( struct fe9_display_mode_params *p )
{
    IDirect3D9 *d3d9 = (IDirect3D9 *)(uintptr_t)p->d3d9;
    D3DDISPLAYMODE mode;
    HRESULT hr;

    if (p->desktop_width && p->desktop_height)
    {
        struct fe9_host_config *cfg = fe9_host_config( d3d9 );
        if (cfg)
        {
            cfg->vtbl->SetAdapterDisplayMode( cfg, p->desktop_width, p->desktop_height,
                                              p->desktop_refresh );
            cfg->vtbl->Release( cfg );
        }
    }
    memset( &mode, 0, sizeof(mode) );
    hr = d3d9 ? IDirect3D9_GetAdapterDisplayMode( d3d9, p->adapter, &mode ) : FE9_E_FAIL;
    p->hr = (uint32_t)hr;
    p->width = mode.Width;
    p->height = mode.Height;
    p->refresh_rate = mode.RefreshRate;
    p->format = mode.Format;
}

static void *fe9_host_layer( unsigned int w, unsigned int h, char *err, size_t errlen )
{
    static void *(*get_layer)(void);
    static int (*config_layer)( void *layer, unsigned int w, unsigned int h );
    static int resolved;
    void *layer;

    if (!resolved)
    {
        *(void **)&get_layer    = dlsym( RTLD_DEFAULT, "igamecx_ios_get_metal_layer" );
        *(void **)&config_layer = dlsym( RTLD_DEFAULT, "igamecx_ios_configure_metal_layer" );
        resolved = 1;
    }
    if (!get_layer)
    {
        snprintf( err, errlen, "host does not export igamecx_ios_get_metal_layer "
                               "(run with a display surface: IGAMECX_WOW64_DISPLAY=1 / --display)" );
        return NULL;
    }
    if (!(layer = get_layer()))
    {
        snprintf( err, errlen, "igamecx_ios_get_metal_layer returned NULL "
                               "(headless run has no layer to present to)" );
        return NULL;
    }
    if (config_layer && w && h && config_layer( layer, w, h ))
    {
        snprintf( err, errlen, "igamecx_ios_configure_metal_layer(%ux%u) failed", w, h );
        return NULL;
    }
    return layer;
}

void igx_fe9_op_create_device( struct fe9_create_device_params *p )
{
    IDirect3D9 *d3d9 = (IDirect3D9 *)(uintptr_t)p->d3d9;
    IDirect3DDevice9 *device = NULL;
    D3DPRESENT_PARAMETERS pp;
    void *layer;
    HRESULT hr;
    uint64_t token = 0;

    p->err[0] = 0;
    p->device = 0;

    if (!d3d9) { p->hr = FE9_E_FAIL; snprintf( p->err, sizeof(p->err), "no IDirect3D9" ); return; }

    {
        const int have_client = p->client_width && p->client_height;
        unsigned int lw = have_client ? p->client_width : p->back_buffer_width;
        unsigned int lh = have_client ? p->client_height : p->back_buffer_height;

        if (fe9_present_svc())
        {
            int known = p->owner_abi == FE9_DEVICE_OWNER_ABI;
            layer = NULL;
            token = fe9_present_svc()->prepare_surface( igx_self_slot(), known ? p->pid : 0, known ? p->hwnd : 0,
                                                        known ? p->root_hwnd : 0, 9, lw, lh, &layer );
            if (!token || !layer)
            {
                snprintf( p->err, sizeof(p->err), "the host refused a surface (%ux%u)", lw, lh );
                p->hr = FE9_E_FAIL;
                return;
            }
        }
        else if (!(layer = fe9_host_layer( lw, lh, p->err, sizeof(p->err) )))
        {
            p->hr = FE9_E_FAIL;
            return;
        }
        fe9_state_present_target( d3d9, layer, have_client ? lw : 0, have_client ? lh : 0 );
    }

    memset( &pp, 0, sizeof(pp) );
    pp.BackBufferWidth            = p->back_buffer_width;
    pp.BackBufferHeight           = p->back_buffer_height;
    pp.BackBufferFormat           = (D3DFORMAT)p->back_buffer_format;
    pp.BackBufferCount            = p->back_buffer_count;
    pp.SwapEffect                 = (D3DSWAPEFFECT)p->swap_effect;
    pp.hDeviceWindow              = (HWND)layer;
    pp.Windowed                   = p->windowed ? TRUE : FALSE;
    pp.EnableAutoDepthStencil     = p->enable_auto_depth ? TRUE : FALSE;
    pp.AutoDepthStencilFormat     = (D3DFORMAT)p->auto_depth_format;
    pp.PresentationInterval       = p->presentation_interval;
    pp.MultiSampleType            = (D3DMULTISAMPLE_TYPE)p->multisample_type;
    pp.MultiSampleQuality         = p->multisample_quality;
    pp.Flags                      = p->present_flags;

    hr = IDirect3D9_CreateDevice( d3d9, p->adapter, (D3DDEVTYPE)p->device_type,
                                  (HWND)layer, p->behavior_flags, &pp, &device );
    if (token)
    {
        if (SUCCEEDED(hr) && device && fe9_surface_add( device, token, layer ))
            fe9_present_svc()->commit_surface( token, device );
        else
        {
            fe9_present_svc()->cancel_surface( token );
            if (SUCCEEDED(hr) && device)
            {
                IDirect3DDevice9_Release( device );
                device = NULL;
                hr = FE9_E_FAIL;
                snprintf( p->err, sizeof(p->err), "surface table full" );
            }
        }
    }
    p->hr = (uint32_t)hr;
    p->device = igx_slot_own( device, IGX_SLOT_D3D9_DEVICE, NULL );
    p->got_width = pp.BackBufferWidth;
    p->got_height = pp.BackBufferHeight;
    if (FAILED(hr))
        snprintf( p->err, sizeof(p->err), "IDirect3D9::CreateDevice hr=%#x", (unsigned int)hr );
    FE9_TRACE( "[fe9] CreateDevice(%ux%u client=%ux%u fmt=%u layer=%p) -> hr=%#x dev=%p\n",
               p->back_buffer_width, p->back_buffer_height, p->client_width, p->client_height,
               p->back_buffer_format, layer, (unsigned int)hr, (void *)device );
}

void igx_fe9_op_clear( struct fe9_clear_params *p )
{
    IDirect3DDevice9 *dev = (IDirect3DDevice9 *)(uintptr_t)p->device;
    p->hr = dev ? (uint32_t)IDirect3DDevice9_Clear( dev, 0, NULL, p->flags,
                                                    (D3DCOLOR)p->color, p->z, p->stencil )
                : FE9_E_FAIL;
}

void igx_fe9_op_begin_scene( struct fe9_scene_params *p )
{
    IDirect3DDevice9 *dev = (IDirect3DDevice9 *)(uintptr_t)p->device;
    p->hr = dev ? (uint32_t)IDirect3DDevice9_BeginScene( dev ) : FE9_E_FAIL;
}

void igx_fe9_op_end_scene( struct fe9_scene_params *p )
{
    IDirect3DDevice9 *dev = (IDirect3DDevice9 *)(uintptr_t)p->device;
    p->hr = dev ? (uint32_t)IDirect3DDevice9_EndScene( dev ) : FE9_E_FAIL;
}

static unsigned long long fe9_indexed_draws;

static void fe9_frame_gate( unsigned long long n, unsigned long long frame_draws )
{
    static int inited, mine;
    static unsigned long long on_draws, frames = 2, opened_at;

    if (!inited)
    {
        const char *e;
        inited = 1;
        if ((e = getenv( "IGAMECX_D9THIN_TRACE_ON_DRAWS" )) && atoi( e ) > 0)
        {
            on_draws = (unsigned long long)atoll( e );
            mine = 1;
            fe9_trace_gated = 1;
        }
        if ((e = getenv( "IGAMECX_D9THIN_TRACE_FRAMES" )) && atoi( e ) > 0)
            frames = (unsigned long long)atoll( e );
    }
    if (!mine) return;
    if (!opened_at)
    {
        if (frame_draws < on_draws) return;
        opened_at = n;
        fe9_trace_open = 1;
        fprintf( stderr, "[fe9] trace: opened at present #%llu (%llu indexed draws in that "
                         "frame) for %llu frames\n", n, frame_draws, frames );
        fflush( stderr );
        return;
    }
    if (fe9_trace_open && n - opened_at >= frames)
    {
        fe9_trace_open = 0;
        fprintf( stderr, "[fe9] trace: closed at present #%llu\n", n );
        fflush( stderr );
    }
}

static float fe9_half_to_float( unsigned short h )
{
    unsigned int sign = (unsigned int)(h >> 15) << 31;
    unsigned int exp  = (h >> 10) & 0x1f;
    unsigned int man  = h & 0x3ff;
    unsigned int bits;
    float f;

    if (!exp)
    {
        if (!man) { bits = sign; }
        else
        {
            int e = -1;
            do { man <<= 1; e++; } while (!(man & 0x400));
            bits = sign | ((unsigned int)(127 - 15 - e) << 23) | ((man & 0x3ff) << 13);
        }
    }
    else if (exp == 31) bits = sign | 0x7f800000u | (man << 13);
    else bits = sign | ((exp - 15 + 127) << 23) | (man << 13);
    memcpy( &f, &bits, sizeof(f) );
    return f;
}

static int fe9_decode_px( unsigned int fmt, const unsigned char *p, float *rgb )
{
    const unsigned short *h = (const unsigned short *)p;
    const float *f = (const float *)p;

    switch (fmt)
    {
    case 21:
    case 22:
        rgb[0] = p[2] / 255.0f; rgb[1] = p[1] / 255.0f; rgb[2] = p[0] / 255.0f; return 1;
    case 32:
    case 31:
        rgb[0] = p[0] / 255.0f; rgb[1] = p[1] / 255.0f; rgb[2] = p[2] / 255.0f; return 1;
    case 23:
    {
        unsigned int v = h[0];
        rgb[0] = ((v >> 11) & 0x1f) / 31.0f; rgb[1] = ((v >> 5) & 0x3f) / 63.0f;
        rgb[2] = (v & 0x1f) / 31.0f; return 1;
    }
    case 35:
    case 36:
    {
        unsigned int v = *(const unsigned int *)p;
        float a = ((v >> 20) & 0x3ff) / 1023.0f, b = ((v >> 10) & 0x3ff) / 1023.0f,
              c = (v & 0x3ff) / 1023.0f;
        if (fmt == 35) { rgb[0] = a; rgb[1] = b; rgb[2] = c; }
        else           { rgb[0] = c; rgb[1] = b; rgb[2] = a; }
        return 1;
    }
    case 34:
        rgb[0] = h[0] / 65535.0f; rgb[1] = h[1] / 65535.0f; rgb[2] = 0.0f; return 1;
    case 111:
        rgb[0] = rgb[1] = rgb[2] = fe9_half_to_float( h[0] ); return 1;
    case 112:
        rgb[0] = fe9_half_to_float( h[0] ); rgb[1] = fe9_half_to_float( h[1] );
        rgb[2] = 0.0f; return 1;
    case 113:
        rgb[0] = fe9_half_to_float( h[0] ); rgb[1] = fe9_half_to_float( h[1] );
        rgb[2] = fe9_half_to_float( h[2] ); return 1;
    case 114:
        rgb[0] = rgb[1] = rgb[2] = f[0]; return 1;
    case 115:
        rgb[0] = f[0]; rgb[1] = f[1]; rgb[2] = 0.0f; return 1;
    case 116:
        rgb[0] = f[0]; rgb[1] = f[1]; rgb[2] = f[2]; return 1;
    case 28:
    case 50:
        rgb[0] = rgb[1] = rgb[2] = p[0] / 255.0f; return 1;
    default: return 0;
    }
}

static unsigned int fe9_fmt_bpp( unsigned int fmt )
{
    switch (fmt)
    {
    case 28: case 50:                                  return 1;
    case 23: case 111:                                 return 2;
    case 21: case 22: case 31: case 32: case 34:
    case 35: case 36: case 112: case 114:              return 4;
    case 113: case 115:                                return 8;
    case 116:                                          return 16;
    default:                                           return 0;
    }
}

static long fe9_rtdump_left = -1;

static const char *fe9_rtdump_prefix( void )
{
    static const char *p; static int inited;
    if (!inited)
    {
        const char *e;
        inited = 1;
        p = getenv( "IGAMECX_D9THIN_RTDUMP" ); if (p && !*p) p = NULL;
        e = getenv( "IGAMECX_D9THIN_RTDUMP_MAX" );
        fe9_rtdump_left = (e && *e) ? atol( e ) : 120;
    }
    if (!p || !fe9_rtdump_left) return NULL;
    return p;
}

static void fe9_dump_surface( IDirect3DDevice9 *dev, IDirect3DSurface9 *surf, const char *why )
{
    static unsigned int seq;
    const char *prefix = fe9_rtdump_prefix();
    IDirect3DSurface9 *sys = NULL;
    D3DSURFACE_DESC sd;
    D3DLOCKED_RECT lr;
    unsigned int bpp, y, x, readable;
    unsigned int nan_n = 0, nan_ch[3] = { 0, 0, 0 };
    unsigned int nan_x0 = 0, nan_x1 = 0, nan_y0 = 0, nan_y1 = 0;
    unsigned int mag_n = 0, mag_x0 = 0, mag_x1 = 0, mag_y0 = 0, mag_y1 = 0;
    double sum[3] = { 0, 0, 0 };
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    char path[512];
    HRESULT hr;
    FILE *f;

    if (!prefix || !surf) return;
    memset( &sd, 0, sizeof(sd) );
    if (FAILED(IDirect3DSurface9_GetDesc( surf, &sd ))) return;
    bpp = fe9_fmt_bpp( sd.Format );
    seq++;
    if (--fe9_rtdump_left == 0)
        fprintf( stderr, "[fe9 rtdump] budget spent after %u dumps — "
                         "raise IGAMECX_D9THIN_RTDUMP_MAX for more\n", seq );

    hr = IDirect3DDevice9_CreateOffscreenPlainSurface( dev, sd.Width, sd.Height, sd.Format,
                                                      D3DPOOL_SYSTEMMEM, &sys, NULL );
    if (FAILED(hr) || !sys)
    {
        fprintf( stderr, "[fe9 rtdump] %04u %s %p %ux%u fmt=%u: no sysmem surface hr=%#x\n",
                 seq, why, (void *)surf, sd.Width, sd.Height, (unsigned)sd.Format, (unsigned)hr );
        return;
    }
    hr = IDirect3DDevice9_GetRenderTargetData( dev, surf, sys );
    if (FAILED(hr))
    {
        fprintf( stderr, "[fe9 rtdump] %04u %s %p %ux%u fmt=%u: GetRenderTargetData hr=%#x\n",
                 seq, why, (void *)surf, sd.Width, sd.Height, (unsigned)sd.Format, (unsigned)hr );
        goto out;
    }
    memset( &lr, 0, sizeof(lr) );
    if (FAILED(IDirect3DSurface9_LockRect( sys, &lr, NULL, 0 )) || !lr.pBits)
    {
        fprintf( stderr, "[fe9 rtdump] %04u %s: LockRect failed\n", seq, why );
        goto out;
    }
    if (!bpp)
    {
        fprintf( stderr, "[fe9 rtdump] %04u %s %ux%u fmt=%u: format not decoded here\n",
                 seq, why, sd.Width, sd.Height, (unsigned)sd.Format );
        IDirect3DSurface9_UnlockRect( sys );
        goto out;
    }

    fprintf( stderr, "[fe9 rtdump] %04u %s %p %ux%u fmt=%u bpp=%u pitch=%d%s\n",
             seq, why, (void *)surf, sd.Width, sd.Height, (unsigned)sd.Format, bpp,
             lr.Pitch, lr.Pitch < (int)(sd.Width * bpp) ? "  ** PITCH < width*bpp **" : "" );
    fflush( stderr );
    readable = (lr.Pitch > 0) ? (unsigned)lr.Pitch / bpp : 0;
    if (readable > sd.Width) readable = sd.Width;

    snprintf( path, sizeof(path), "%s-%04u-%s-%ux%u-f%u.ppm", prefix, seq, why,
              sd.Width, sd.Height, (unsigned)sd.Format );
    f = fopen( path, "wb" );
    if (f) fprintf( f, "P6\n%u %u\n255\n", sd.Width, sd.Height );
    for (y = 0; y < sd.Height; y++)
    {
        const unsigned char *row = (const unsigned char *)lr.pBits + (size_t)y * lr.Pitch;
        for (x = 0; x < sd.Width; x++)
        {
            float rgb[3] = { 0, 0, 0 };
            unsigned char out[3] = { 0, 0, 0 };
            int i;

            int isnan_px = 0;

            if (x < readable) fe9_decode_px( sd.Format, row + (size_t)x * bpp, rgb );
            for (i = 0; i < 3; i++)
            {
                float v = rgb[i];
                if (v != v) { nan_ch[i]++; isnan_px = 1; }
                if (v < lo[i]) lo[i] = v;
                if (v > hi[i]) hi[i] = v;
                sum[i] += v;
                if (v < 0.0f) v = 0.0f;
                if (v > 1.0f) v = 1.0f;
                out[i] = (unsigned char)(v * 255.0f + 0.5f);
            }
            if (isnan_px)
            {
                if (!nan_n) { nan_x0 = nan_x1 = x; nan_y0 = nan_y1 = y; }
                else
                {
                    if (x < nan_x0) nan_x0 = x;
                    if (x > nan_x1) nan_x1 = x;
                    if (y < nan_y0) nan_y0 = y;
                    if (y > nan_y1) nan_y1 = y;
                }
                nan_n++;
            }
            if (rgb[0] > 0.9f && rgb[2] > 0.9f && rgb[1] < 0.5f)
            {
                if (!mag_n) { mag_x0 = mag_x1 = x; mag_y0 = mag_y1 = y; }
                else
                {
                    if (x < mag_x0) mag_x0 = x;
                    if (x > mag_x1) mag_x1 = x;
                    if (y < mag_y0) mag_y0 = y;
                    if (y > mag_y1) mag_y1 = y;
                }
                mag_n++;
            }
            if (f) fwrite( out, 1, 3, f );
        }
    }
    if (f) fclose( f );
    {
        double n = (double)sd.Width * sd.Height;
        fprintf( stderr, "[fe9 rtdump] %04u done mean=%.4f/%.4f/%.4f "
                         "min=%.3f/%.3f/%.3f max=%.3f/%.3f/%.3f -> %s\n",
                 seq, sum[0] / n, sum[1] / n, sum[2] / n, lo[0], lo[1], lo[2],
                 hi[0], hi[1], hi[2], f ? path : "(no file)" );
        if (nan_n)
        {
            fprintf( stderr, "[fe9 rtdump] %04u   NaN: %u px  x=%u..%u y=%u..%u  "
                             "(per channel r=%u g=%u b=%u)\n",
                     seq, nan_n, nan_x0, nan_x1, nan_y0, nan_y1,
                     nan_ch[0], nan_ch[1], nan_ch[2] );
            {
                unsigned int py = (nan_y0 + nan_y1) / 2;
                unsigned int px0 = nan_x0 > 3 ? nan_x0 - 3 : 0;
                unsigned int pxn = nan_x1 + 2 < readable ? nan_x1 + 2 : readable;
                const unsigned char *prow = (const unsigned char *)lr.pBits +
                                            (size_t)py * lr.Pitch;
                char line[512]; size_t at = 0;
                at += (size_t)snprintf( line + at, sizeof(line) - at, "y=%u ", py );
                for (x = px0; x < pxn && at + 32 < sizeof(line); x++)
                {
                    const unsigned char *q = prow + (size_t)x * bpp;
                    unsigned int k;
                    at += (size_t)snprintf( line + at, sizeof(line) - at, "[%u]", x );
                    for (k = 0; k < bpp && at + 4 < sizeof(line); k++)
                        at += (size_t)snprintf( line + at, sizeof(line) - at, "%02x", q[k] );
                    at += (size_t)snprintf( line + at, sizeof(line) - at, " " );
                }
                fprintf( stderr, "[fe9 rtdump] %04u   raw %s\n", seq, line );
            }
        }
        if (mag_n)
            fprintf( stderr, "[fe9 rtdump] %04u   magenta (r,b>0.9 g<0.5): %u px  "
                             "x=%u..%u y=%u..%u\n",
                     seq, mag_n, mag_x0, mag_x1, mag_y0, mag_y1 );
        fflush( stderr );
    }
    IDirect3DSurface9_UnlockRect( sys );
out:
    if (sys) IDirect3DSurface9_Release( sys );
}

static void fe9_dump_current_rt( IDirect3DDevice9 *dev, const char *why )
{
    IDirect3DSurface9 *cur = NULL;
    if (!fe9_rtdump_prefix()) return;
    if (!fe9_trace_open)
    {
        static int warned;
        if (!warned && !fe9_trace_gated)
        {
            warned = 1;
            fprintf( stderr, "[fe9 rtdump] IGAMECX_D9THIN_RTDUMP is set but the frame gate "
                             "is not armed — nothing will be dumped. Set "
                             "IGAMECX_D9THIN_TRACE_ON_DRAWS=<n> (and optionally "
                             "IGAMECX_D9THIN_TRACE_FRAMES=<k>) to choose the frames.\n" );
            fflush( stderr );
        }
        return;
    }
    if (FAILED(IDirect3DDevice9_GetRenderTarget( dev, 0, &cur )) || !cur) return;
    fe9_dump_surface( dev, cur, why );
    IDirect3DSurface9_Release( cur );
}

#define FE9_DARK_RING 9

static unsigned char *fe9_prev_luma;
static unsigned int fe9_prev_w, fe9_prev_h;
static double fe9_unchanged_frac = -1.0;

static double fe9_backbuffer_mean( IDirect3DDevice9 *dev )
{
    IDirect3DSurface9 *back = NULL, *sys = NULL;
    D3DSURFACE_DESC desc;
    D3DLOCKED_RECT lr;
    double out = -1.0;

    if (FAILED(IDirect3DDevice9_GetBackBuffer( dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back )) || !back)
        return -1.0;
    memset( &desc, 0, sizeof(desc) );
    if (SUCCEEDED(IDirect3DSurface9_GetDesc( back, &desc )) && desc.Width && desc.Height &&
        SUCCEEDED(IDirect3DDevice9_CreateOffscreenPlainSurface( dev, desc.Width, desc.Height,
                desc.Format, D3DPOOL_SYSTEMMEM, &sys, NULL )) && sys &&
        SUCCEEDED(IDirect3DDevice9_GetRenderTargetData( dev, back, sys )))
    {
        memset( &lr, 0, sizeof(lr) );
        if (SUCCEEDED(IDirect3DSurface9_LockRect( sys, &lr, NULL, 0 )) && lr.pBits)
        {
            const unsigned int y0 = desc.Height > 160u ? 75u : 0u;
            const unsigned int y1 = desc.Height > 160u ? desc.Height - 75u : desc.Height;
            double sum = 0.0;
            unsigned int y, x;
            unsigned long long lit = 0, same = 0;
            unsigned char *prev = NULL;

            if (fe9_prev_w != desc.Width || fe9_prev_h != desc.Height)
            {
                free( fe9_prev_luma );
                fe9_prev_luma = malloc( (size_t)desc.Width * desc.Height );
                fe9_prev_w = fe9_prev_luma ? desc.Width : 0;
                fe9_prev_h = fe9_prev_luma ? desc.Height : 0;
            }
            else prev = fe9_prev_luma;

            for (y = y0; y < y1; y++)
            {
                const unsigned char *row = (const unsigned char *)lr.pBits + (size_t)y * lr.Pitch;
                for (x = 0; x < desc.Width; x++)
                {
                    const double l = 0.2126 * row[x * 4 + 2] + 0.7152 * row[x * 4 + 1]
                                   + 0.0722 * row[x * 4 + 0];
                    sum += l;
                    if (prev)
                    {
                        const unsigned char p = prev[(size_t)y * desc.Width + x];
                        if (p > 20)
                        {
                            lit++;
                            if (l > 0.9 * p && l < 1.1 * p) same++;
                        }
                    }
                    if (fe9_prev_luma)
                        fe9_prev_luma[(size_t)y * desc.Width + x] =
                            (unsigned char)(l > 255.0 ? 255.0 : l);
                }
            }
            out = sum / ((double)(y1 - y0) * desc.Width * 255.0);
            fe9_unchanged_frac = lit ? (double)same / (double)lit : -1.0;
            IDirect3DSurface9_UnlockRect( sys );
        }
    }
    if (sys) IDirect3DSurface9_Release( sys );
    IDirect3DSurface9_Release( back );
    return out;
}

static void fe9_dark_gate( IDirect3DDevice9 *dev, unsigned long long n,
                           unsigned long long frame_draws )
{
    static int inited, pct, still_pct;
    static unsigned long long frames = 3, close_at, min_draws = 150, cooldown = 30,
                              rearm_at, windows;
    static double floor_med = 0.15;
    static double ring[FE9_DARK_RING];
    static unsigned int have;
    double mean, sorted[FE9_DARK_RING], med;
    unsigned int i, j;

    if (!inited)
    {
        const char *e;
        inited = 1;
        if ((e = getenv( "IGAMECX_D9THIN_RTDUMP_ON_DARK" )) && atoi( e ) > 0)
        {
            pct = atoi( e );
            fe9_trace_gated = 1;
        }
        if ((e = getenv( "IGAMECX_D9THIN_RTDUMP_ON_STILL" )) && atoi( e ) > 0)
        {
            still_pct = atoi( e );
            fe9_trace_gated = 1;
        }
        if ((e = getenv( "IGAMECX_D9THIN_TRACE_FRAMES" )) && atoi( e ) > 0)
            frames = (unsigned long long)atoll( e );
        if ((e = getenv( "IGAMECX_D9THIN_RTDUMP_DARK_DRAWS" )) && atoi( e ) >= 0)
            min_draws = (unsigned long long)atoll( e );
        if ((e = getenv( "IGAMECX_D9THIN_RTDUMP_DARK_COOLDOWN" )) && atoi( e ) >= 0)
            cooldown = (unsigned long long)atoll( e );
        if ((e = getenv( "IGAMECX_D9THIN_RTDUMP_DARK_FLOOR" )) && atof( e ) > 0.0)
            floor_med = atof( e );
        if (pct || still_pct)
        {
            fprintf( stderr, "[fe9] rtdump: arming on a frame below %d%% of the local median "
                             "band mean, with median > %.3f and >= %llu indexed draws; "
                             "%llu frames per window, %llu presents of cooldown; "
                             "ON_STILL threshold %d%% of pixels unchanged\n",
                     pct, floor_med, min_draws, frames, cooldown, still_pct );
            fflush( stderr );
        }
    }
    if (!pct && !still_pct) return;

    if ((mean = fe9_backbuffer_mean( dev )) < 0.0) return;

    if (fe9_trace_open)
    {
        fprintf( stderr, "[fe9] rtdump: present #%llu IN WINDOW %llu -- band mean %.4f, "
                         "%.1f%% unchanged (%llu indexed draws)\n",
                 n, windows, mean, fe9_unchanged_frac * 100.0, frame_draws );
        fflush( stderr );
        if (n >= close_at)
        {
            fe9_trace_open = 0;
            rearm_at = n + cooldown;
            fprintf( stderr, "[fe9] rtdump: closed at present #%llu, next arm allowed at "
                             "#%llu\n", n, rearm_at );
            fflush( stderr );
        }
        goto push;
    }

    if (have >= FE9_DARK_RING && n >= rearm_at && frame_draws >= min_draws)
    {
        memcpy( sorted, ring, sizeof(sorted) );
        for (i = 1; i < FE9_DARK_RING; i++)
        {
            const double v = sorted[i];
            for (j = i; j && sorted[j - 1] > v; j--) sorted[j] = sorted[j - 1];
            sorted[j] = v;
        }
        med = sorted[FE9_DARK_RING / 2];
        if (still_pct > 0 && fe9_unchanged_frac >= 0.0 &&
            fe9_unchanged_frac < (double)still_pct / 100.0)
        {
            fe9_trace_open = 1;
            close_at = n + frames;
            windows++;
            fprintf( stderr, "[fe9] rtdump: ARMED(still) at present #%llu -- only %.1f%% of lit "
                             "pixels unchanged from the previous frame (threshold %d%%), band "
                             "mean %.4f, %llu indexed draws -- dumping %llu frames (window %llu)\n",
                     n, fe9_unchanged_frac * 100.0, still_pct, mean, frame_draws, frames, windows );
            fflush( stderr );
            return;
        }
        if (med > floor_med && mean < med * (double)pct / 100.0)
        {
            fe9_trace_open = 1;
            close_at = n + frames;
            windows++;
            fprintf( stderr, "[fe9] rtdump: ARMED at present #%llu -- band mean %.4f vs "
                             "local median %.4f (%.2fx), %llu indexed draws -- dumping "
                             "%llu frames (window %llu)\n",
                     n, mean, med, mean / med, frame_draws, frames, windows );
            fflush( stderr );
            return;
        }
    }
push:
    for (i = FE9_DARK_RING - 1; i > 0; i--) ring[i] = ring[i - 1];
    ring[0] = mean;
    if (have < FE9_DARK_RING) have++;
}

static void igx_fe9_capture_backbuffer( IDirect3DDevice9 *dev, unsigned long long n )
{
    static const char *prefix; static int inited, every = 30, want = 8, done;
    static unsigned long long from, on_draws, trigger, prev_draws;
    unsigned long long frame_draws;
    IDirect3DSurface9 *back = NULL, *sys = NULL;
    D3DSURFACE_DESC desc;
    D3DLOCKED_RECT lr;
    char path[512];
    FILE *f;
    unsigned y, x;

    if (!inited)
    {
        const char *e;
        inited = 1;
        prefix = getenv( "IGAMECX_D9THIN_CAPTURE" );
        if ((e = getenv( "IGAMECX_D9THIN_CAPTURE_EVERY" )) && atoi( e ) > 0) every = atoi( e );
        if ((e = getenv( "IGAMECX_D9THIN_CAPTURE_N" )) && atoi( e ) > 0) want = atoi( e );
        if ((e = getenv( "IGAMECX_D9THIN_CAPTURE_FROM" )) && atoi( e ) > 0)
            from = (unsigned long long)atoll( e );
        if ((e = getenv( "IGAMECX_D9THIN_CAPTURE_ON_DRAWS" )) && atoi( e ) > 0)
            on_draws = (unsigned long long)atoll( e );
    }
    frame_draws = fe9_indexed_draws - prev_draws;
    prev_draws = fe9_indexed_draws;
    fe9_frame_gate( n, frame_draws );
    fe9_dark_gate( dev, n, frame_draws );

    if (!prefix || done >= want || n < from) return;
    if (on_draws)
    {
        if (!trigger)
        {
            if (frame_draws < on_draws) return;
            trigger = n;
            fprintf( stderr, "[fe9] capture: armed at present #%llu (%llu indexed draws in "
                             "this frame, %llu total)\n", n, frame_draws, fe9_indexed_draws );
        }
        if ((n - trigger) % (unsigned)every) return;
    }
    else if (n % (unsigned)every) return;

    if (FAILED(IDirect3DDevice9_GetBackBuffer( dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back )) || !back)
        return;
    memset( &desc, 0, sizeof(desc) );
    if (FAILED(IDirect3DSurface9_GetDesc( back, &desc )) ||
        FAILED(IDirect3DDevice9_CreateOffscreenPlainSurface( dev, desc.Width, desc.Height,
                                                             desc.Format, D3DPOOL_SYSTEMMEM,
                                                             &sys, NULL )) ||
        FAILED(IDirect3DDevice9_GetRenderTargetData( dev, back, sys )))
        goto out;
    memset( &lr, 0, sizeof(lr) );
    if (FAILED(IDirect3DSurface9_LockRect( sys, &lr, NULL, 0 )) || !lr.pBits)
        goto out;

    snprintf( path, sizeof(path), "%s-%03llu.ppm", prefix, n );
    if ((f = fopen( path, "wb" )))
    {
        fprintf( f, "P6\n%u %u\n255\n", desc.Width, desc.Height );
        for (y = 0; y < desc.Height; y++)
        {
            const unsigned char *row = (const unsigned char *)lr.pBits + (size_t)y * lr.Pitch;
            for (x = 0; x < desc.Width; x++)
            {
                unsigned char rgb[3] = { row[x * 4 + 2], row[x * 4 + 1], row[x * 4 + 0] };
                fwrite( rgb, 1, 3, f );
            }
        }
        fclose( f );
        done++;
        fprintf( stderr, "[fe9] capture: wrote %s (%ux%u fmt=%u) from present #%llu "
                         "(%llu indexed draws in this frame, %llu total)\n",
                 path, desc.Width, desc.Height, (unsigned)desc.Format, n,
                 frame_draws, fe9_indexed_draws );
    }
    IDirect3DSurface9_UnlockRect( sys );
out:
    if (sys) IDirect3DSurface9_Release( sys );
    if (back) IDirect3DSurface9_Release( back );
}

static void igx_fe9_paint_backbuffer( IDirect3DDevice9 *dev )
{
    static int inited; static unsigned int colour;
    IDirect3DSurface9 *back = NULL;

    if (!inited)
    {
        const char *e = getenv( "IGAMECX_D9THIN_FRAME_PAINT" );
        inited = 1;
        if (e && *e) colour = (unsigned int)strtoul( e, NULL, 0 );
    }
    if (!colour) return;
    if (FAILED(IDirect3DDevice9_GetBackBuffer( dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back )) || !back)
        return;
    IDirect3DDevice9_ColorFill( dev, back, NULL, (D3DCOLOR)colour );
    IDirect3DSurface9_Release( back );
}

void igx_fe9_op_present( struct fe9_present_params *p )
{
    IDirect3DDevice9 *dev = (IDirect3DDevice9 *)(uintptr_t)p->device;
    static unsigned long long n, failed;

    if (dev) igx_fe9_capture_backbuffer( dev, n + 1 );
    p->hr = dev ? (uint32_t)IDirect3DDevice9_Present( dev, NULL, NULL, NULL, NULL )
                : FE9_E_FAIL;
    n++;
    if (p->hr) failed++;
    if (dev) igx_fe9_paint_backbuffer( dev );
    if (igx_fe9_trace() && (n <= 3 || !(n % 300)))
        fprintf( stderr, "[fe9] present #%llu hr=%#x (failed so far: %llu)\n",
                 n, p->hr, failed );
}

#define FE9_IN(p)   ((const void *)((const unsigned char *)(p) + sizeof(struct fe9_call_params)))
#define FE9_OUT(p)  ((void *)((unsigned char *)(p) + sizeof(struct fe9_call_params) + (p)->in_size))

static int fe9_payload_ok( struct fe9_call_params *p, size_t in, size_t out, const char *name )
{
    if (p->in_size == in && p->out_size == out) return 1;
    fprintf( stderr, "[fe9] %s: WIRE PAYLOAD MISMATCH — guest sent in=%u out=%u, this build "
                     "needs in=%zu out=%zu (a shared struct layout differs between the guest "
                     "d3d9.h and libd12mt9)\n",
             name, p->in_size, p->out_size, in, out );
    p->hr = FE9_E_FAIL;
    return 0;
}

#define FE9_NEED(in, out) do { if (!fe9_payload_ok( p, (in), (out), fe9_op_name( p->op ) )) return; } while (0)

static int fe9_format_is_block( D3DFORMAT f )
{
    switch ((unsigned int)f)
    {
    case D3DFMT_DXT1: case D3DFMT_DXT2: case D3DFMT_DXT3:
    case D3DFMT_DXT4: case D3DFMT_DXT5:
        return 1;
    default:
        return 0;
    }
}

static unsigned int fe9_lock_rect_full, fe9_lock_rect_partial;

static unsigned int fe9_lock_n, fe9_lock_discard, fe9_lock_readonly;
static unsigned long long fe9_lock_fetch_bytes, fe9_lock_store_bytes;

static void fe9_note_lock_flags( DWORD flags )
{
    fe9_lock_n++;
    if (flags & 0x00002000) fe9_lock_discard++;
    if (flags & 0x00000010) fe9_lock_readonly++;
}

static void fe9_lock_move_stats( unsigned *n, unsigned *discard, unsigned *readonly,
                                 unsigned long long *fetched, unsigned long long *stored )
{
    *n = fe9_lock_n; *discard = fe9_lock_discard; *readonly = fe9_lock_readonly;
    *fetched = fe9_lock_fetch_bytes; *stored = fe9_lock_store_bytes;
}

static void fe9_note_lock_rect( const RECT *r, unsigned width, unsigned height )
{
    if (!r) return;
    if (!r->left && !r->top && (unsigned)r->right == width && (unsigned)r->bottom == height) fe9_lock_rect_full++;
    else fe9_lock_rect_partial++;
}

static unsigned fe9_format_bytes( D3DFORMAT f )
{
    switch ((unsigned)f)
    {
    case D3DFMT_A8: case D3DFMT_L8: case D3DFMT_P8: case D3DFMT_A4L4: case D3DFMT_R3G3B2:
    case MAKEFOURCC('A','T','I','1'): case MAKEFOURCC('A','T','I','2'):
    case MAKEFOURCC('N','V','1','2'):
        return 1;
    case D3DFMT_YUY2: case D3DFMT_UYVY:
    case D3DFMT_R5G6B5: case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5: case D3DFMT_A4R4G4B4: case D3DFMT_X4R4G4B4:
    case D3DFMT_A8R3G3B2: case D3DFMT_A8P8: case D3DFMT_A8L8: case D3DFMT_L16: case D3DFMT_V8U8: case D3DFMT_L6V5U5:
    case D3DFMT_CxV8U8: case D3DFMT_R16F: case D3DFMT_D16: case D3DFMT_D16_LOCKABLE: case D3DFMT_D15S1:
        return 2;
    case D3DFMT_R8G8B8:
        return 3;
    case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_A8B8G8R8: case D3DFMT_X8B8G8R8: case D3DFMT_A2R10G10B10:
    case D3DFMT_A2B10G10R10: case D3DFMT_G16R16: case D3DFMT_V16U16: case D3DFMT_Q8W8V8U8: case D3DFMT_X8L8V8U8:
    case D3DFMT_A2W10V10U10: case D3DFMT_G16R16F: case D3DFMT_R32F: case D3DFMT_D32: case D3DFMT_D24S8: case D3DFMT_D24X8:
    case D3DFMT_D24X4S4: case D3DFMT_D24FS8: case D3DFMT_D32F_LOCKABLE:
        return 4;
    case D3DFMT_A16B16G16R16: case D3DFMT_Q16W16V16U16: case D3DFMT_A16B16G16R16F: case D3DFMT_G32R32F:
    case D3DFMT_DXT1:
        return 8;
    case D3DFMT_A32B32G32R32F:
    case D3DFMT_DXT2: case D3DFMT_DXT3: case D3DFMT_DXT4: case D3DFMT_DXT5:
        return 16;
    default:
        return 0;
    }
}

static void fe9_lock_extent( struct fe9_lock_info *info, D3DFORMAT format, unsigned width, unsigned height,
                             const RECT *rect, int pitch )
{
    unsigned rows = rect ? rect->bottom - rect->top : height, columns = rect ? rect->right - rect->left : width;
    unsigned bytes = fe9_format_bytes( format );

    fe9_note_lock_rect( rect, width, height );
    if (fe9_format_is_block( format ))
    {
        rows = (rows + 3) / 4;
        columns = (columns + 3) / 4;
    }
    if (format == MAKEFOURCC('N','V','1','2') && !rect) rows += (height + 1) / 2;
    info->pitch = pitch;
    info->rows  = rows;
    info->bytes = (uint32_t)pitch * rows;
    if (format == MAKEFOURCC('A','T','I','1') || format == MAKEFOURCC('A','T','I','2'))
    {
        uint32_t packed = (width + 3) / 4 * ((height + 3) / 4) * (format == MAKEFOURCC('A','T','I','1') ? 8 : 16);
        if (info->bytes < packed) info->bytes = packed;
        return;
    }
    if (rect && rect->left && bytes) info->bytes = (uint32_t)pitch * (rows - 1) + columns * bytes;
}

static void fe9_lock_rect_stats( unsigned *full, unsigned *partial )
{
    *full = fe9_lock_rect_full;
    *partial = fe9_lock_rect_partial;
}

#define FE9_LOCK_CHUNK  128
#define FE9_LOCK_CHUNKS 64
struct fe9_lock_ent { uint64_t handle; uint32_t level; unsigned char *bits; uint32_t bytes; };
static struct fe9_lock_ent  fe9_locks0[FE9_LOCK_CHUNK];
static struct fe9_lock_ent *fe9_lock_chunk[FE9_LOCK_CHUNKS] = { fe9_locks0 };
static unsigned fe9_lock_nchunks = 1;
static unsigned fe9_lock_live, fe9_lock_peak;

static int fe9_lock_remember( uint64_t handle, uint32_t level, void *bits, uint32_t bytes )
{
    struct fe9_lock_ent *slot = NULL;
    unsigned c, i;

    for (c = 0; c < fe9_lock_nchunks; c++)
        for (i = 0; i < FE9_LOCK_CHUNK; i++)
        {
            struct fe9_lock_ent *e = &fe9_lock_chunk[c][i];
            if (e->handle == handle && e->level == level) { slot = e; goto found; }
            if (!e->handle && !slot) slot = e;
        }
    if (!slot)
    {
        if (fe9_lock_nchunks == FE9_LOCK_CHUNKS)
        {
            fprintf( stderr, "[fe9] %u resources locked at once -- refusing to grow further; "
                             "this is a Lock without a matching Unlock\n",
                     fe9_lock_nchunks * FE9_LOCK_CHUNK );
            return 0;
        }
        if (!(slot = calloc( FE9_LOCK_CHUNK, sizeof(*slot) )))
        {
            fprintf( stderr, "[fe9] out of memory growing the live-lock table\n" );
            return 0;
        }
        fe9_lock_chunk[fe9_lock_nchunks] = slot;
        fe9_lock_nchunks++;
    }
    fe9_lock_live++;
    if (fe9_lock_live > fe9_lock_peak)
    {
        fe9_lock_peak = fe9_lock_live;
        if (fe9_lock_peak == FE9_LOCK_CHUNK + 1)
            fprintf( stderr, "[fe9] more than %d resources locked at once -- table grown "
                             "(a streaming engine holds one lock per mip in flight)\n",
                     FE9_LOCK_CHUNK );
    }
found:
    slot->handle = handle;
    slot->level  = level;
    slot->bits   = bits;
    slot->bytes  = bytes;
    return 1;
}

static unsigned char *fe9_lock_find( uint64_t handle, uint32_t level, uint32_t offset, uint32_t len )
{
    unsigned c, i;

    for (c = 0; c < fe9_lock_nchunks; c++)
        for (i = 0; i < FE9_LOCK_CHUNK; i++)
        {
            struct fe9_lock_ent *e = &fe9_lock_chunk[c][i];
            if (e->handle != handle || e->level != level || !e->bits) continue;
            if (offset > e->bytes || len > e->bytes - offset) return NULL;
            return e->bits + offset;
        }
    return NULL;
}

static void fe9_lock_forget( uint64_t handle, uint32_t level )
{
    unsigned c, i;

    for (c = 0; c < fe9_lock_nchunks; c++)
        for (i = 0; i < FE9_LOCK_CHUNK; i++)
        {
            struct fe9_lock_ent *e = &fe9_lock_chunk[c][i];
            if (e->handle != handle || e->level != level) continue;
            memset( e, 0, sizeof(*e) );
            if (fe9_lock_live) fe9_lock_live--;
            return;
        }
}

static void fe9_lock_stats( unsigned *live, unsigned *peak )
{
    *live = fe9_lock_live;
    *peak = fe9_lock_peak;
}

static uint32_t fe9_native_unlock( uint32_t kind, uint64_t obj, uint32_t slot )
{
    HRESULT hr;

    switch ((enum fe9_res_kind)kind)
    {
    case FE9_RES_VERTEX_BUFFER:
        hr = IDirect3DVertexBuffer9_Unlock( (IDirect3DVertexBuffer9 *)(uintptr_t)obj );
        break;
    case FE9_RES_INDEX_BUFFER:
        hr = IDirect3DIndexBuffer9_Unlock( (IDirect3DIndexBuffer9 *)(uintptr_t)obj );
        break;
    case FE9_RES_SURFACE:
        hr = IDirect3DSurface9_UnlockRect( (IDirect3DSurface9 *)(uintptr_t)obj );
        break;
    case FE9_RES_TEXTURE:
        hr = IDirect3DTexture9_UnlockRect( (IDirect3DTexture9 *)(uintptr_t)obj,
                                           FE9_SLOT_LEVEL( slot ) );
        break;
    case FE9_RES_CUBE:
        hr = IDirect3DCubeTexture9_UnlockRect( (IDirect3DCubeTexture9 *)(uintptr_t)obj,
                                               (D3DCUBEMAP_FACES)FE9_SLOT_FACE( slot ),
                                               FE9_SLOT_LEVEL( slot ) );
        break;
    case FE9_RES_VOLUME:
        hr = IDirect3DVolumeTexture9_UnlockBox( (IDirect3DVolumeTexture9 *)(uintptr_t)obj, FE9_SLOT_LEVEL( slot ) );
        break;
    default:
        hr = FE9_E_FAIL;
        break;
    }
    fe9_lock_forget( obj, slot );
    return (uint32_t)hr;
}

static const char *fe9_op_name( uint32_t op )
{
    switch (op)
    {
#define C(x) case x: return #x;
    C(FE9_OP_DEV_SET_RENDER_STATE) C(FE9_OP_DEV_GET_RENDER_STATE)
    C(FE9_OP_DEV_SET_FVF) C(FE9_OP_DEV_GET_FVF)
    C(FE9_OP_DEV_SET_TEXTURE_STAGE_STATE) C(FE9_OP_DEV_GET_TEXTURE_STAGE_STATE)
    C(FE9_OP_DEV_SET_SAMPLER_STATE) C(FE9_OP_DEV_GET_SAMPLER_STATE)
    C(FE9_OP_DEV_DRAW_PRIMITIVE_UP)
    C(FE9_OP_DEV_SET_TRANSFORM) C(FE9_OP_DEV_GET_TRANSFORM) C(FE9_OP_DEV_MULTIPLY_TRANSFORM)
    C(FE9_OP_DEV_SET_VIEWPORT) C(FE9_OP_DEV_GET_VIEWPORT)
    C(FE9_OP_DEV_SET_MATERIAL) C(FE9_OP_DEV_GET_MATERIAL)
    C(FE9_OP_DEV_SET_PALETTE) C(FE9_OP_DEV_SET_CURRENT_PALETTE)
    C(FE9_OP_DEV_SET_LIGHT) C(FE9_OP_DEV_GET_LIGHT)
    C(FE9_OP_DEV_LIGHT_ENABLE) C(FE9_OP_DEV_GET_LIGHT_ENABLE)
    C(FE9_OP_DEV_SET_SCISSOR_RECT) C(FE9_OP_DEV_GET_SCISSOR_RECT)
    C(FE9_OP_DEV_SET_SOFTWARE_VP) C(FE9_OP_DEV_GET_SOFTWARE_VP)
    C(FE9_OP_DEV_GET_DEVICE_CAPS)
    C(FE9_OP_DEV_GET_DISPLAY_MODE) C(FE9_OP_DEV_VALIDATE_DEVICE)
    C(FE9_OP_DEV_SET_CLIP_PLANE) C(FE9_OP_DEV_GET_CLIP_PLANE)
    C(FE9_OP_DEV_SET_GAMMA_RAMP) C(FE9_OP_DEV_GET_GAMMA_RAMP)
    C(FE9_OP_DEV_GET_AVAILABLE_TEX_MEM) C(FE9_OP_DEV_SET_CURSOR_POSITION)
    C(FE9_OP_DEV_SHOW_CURSOR) C(FE9_OP_DEV_GET_NPATCH_MODE)
    C(FE9_OP_DEV_GET_STREAM_SOURCE_FREQ) C(FE9_OP_DEV_RESET)
    C(FE9_OP_DEV_CREATE_STATE_BLOCK) C(FE9_OP_DEV_BEGIN_STATE_BLOCK)
    C(FE9_OP_DEV_END_STATE_BLOCK) C(FE9_OP_SB_CAPTURE) C(FE9_OP_SB_APPLY)
    C(FE9_OP_DEV_UPDATE_SURFACE) C(FE9_OP_DEV_CLEAR) C(FE9_OP_DEV_PRESENT)
    C(FE9_OP_DEV_GET_VS_CONST_I) C(FE9_OP_DEV_GET_VS_CONST_B)
    C(FE9_OP_DEV_GET_PS_CONST_I) C(FE9_OP_DEV_GET_PS_CONST_B)
    C(FE9_OP_DEV_CREATE_VERTEX_BUFFER) C(FE9_OP_DEV_CREATE_INDEX_BUFFER)
    C(FE9_OP_DEV_CREATE_TEXTURE) C(FE9_OP_DEV_CREATE_CUBE_TEXTURE)
    C(FE9_OP_DEV_CREATE_RENDER_TARGET) C(FE9_OP_DEV_OPEN_SHARED)
    C(FE9_OP_DEV_CREATE_DEPTH_STENCIL) C(FE9_OP_DEV_CREATE_OFFSCREEN)
    C(FE9_OP_DEV_CREATE_VERTEX_DECL) C(FE9_OP_DEV_CREATE_VERTEX_SHADER)
    C(FE9_OP_DEV_CREATE_PIXEL_SHADER) C(FE9_OP_DEV_CREATE_QUERY)
    C(FE9_OP_DEV_SET_STREAM_SOURCE) C(FE9_OP_DEV_SET_STREAM_SOURCE_FREQ)
    C(FE9_OP_DEV_SET_INDICES) C(FE9_OP_DEV_SET_TEXTURE) C(FE9_OP_DEV_SET_VERTEX_DECL)
    C(FE9_OP_DEV_SET_VERTEX_SHADER) C(FE9_OP_DEV_SET_PIXEL_SHADER)
    C(FE9_OP_DEV_SET_RENDER_TARGET) C(FE9_OP_DEV_SET_DEPTH_STENCIL)
    C(FE9_OP_DEV_GET_RENDER_TARGET) C(FE9_OP_DEV_GET_DEPTH_STENCIL)
    C(FE9_OP_DEV_GET_BACK_BUFFER) C(FE9_OP_DEV_GET_RT_DATA)
    C(FE9_OP_DEV_STRETCH_RECT) C(FE9_OP_DEV_COLOR_FILL) C(FE9_OP_DEV_UPDATE_TEXTURE)
    C(FE9_OP_DEV_DRAW_PRIMITIVE) C(FE9_OP_DEV_DRAW_INDEXED_PRIMITIVE)
    C(FE9_OP_DEV_DRAW_INDEXED_PRIM_UP)
    C(FE9_OP_DEV_SET_VS_CONST_F) C(FE9_OP_DEV_SET_VS_CONST_I) C(FE9_OP_DEV_SET_VS_CONST_B)
    C(FE9_OP_DEV_SET_PS_CONST_F) C(FE9_OP_DEV_SET_PS_CONST_I) C(FE9_OP_DEV_SET_PS_CONST_B)
    C(FE9_OP_DEV_GET_VS_CONST_F) C(FE9_OP_DEV_GET_PS_CONST_F)
    C(FE9_OP_LOCK) C(FE9_OP_FETCH) C(FE9_OP_STORE) C(FE9_OP_UNLOCK)
    C(FE9_OP_BUF_GET_DESC) C(FE9_OP_TEX_GET_SURFACE_LEVEL) C(FE9_OP_TEX_GET_LEVEL_COUNT)
    C(FE9_OP_TEX_SET_LOD)
    C(FE9_OP_TEX_GENERATE_MIPS) C(FE9_OP_TEX_SET_AUTOGEN_FILTER) C(FE9_OP_TEX_GET_AUTOGEN_FILTER)
    C(FE9_OP_VOL_GET_LEVEL_DESC) C(FE9_OP_DEV_CREATE_VOLUME_TEXTURE) C(FE9_OP_DEV_GET_FRONT_BUFFER_DATA)
    C(FE9_OP_CUBE_GET_SURFACE)
    C(FE9_OP_DEV_CREATE_SWAPCHAIN) C(FE9_OP_SC_PRESENT) C(FE9_OP_SC_GET_BACK_BUFFER) C(FE9_OP_SC_GET_FRONT_BUFFER_DATA)
    C(FE9_OP_DEV_PROCESS_VERTICES)
    C(FE9_OP_SURF_GET_DESC)
    C(FE9_OP_QUERY_ISSUE) C(FE9_OP_QUERY_GET_DATA) C(FE9_OP_QUERY_GET_DATA_SIZE)
    C(FE9_OP_D3D9_GET_DEVICE_CAPS) C(FE9_OP_D3D9_GET_ADAPTER_IDENTIFIER)
    C(FE9_OP_D3D9_GET_ADAPTER_MODE_COUNT) C(FE9_OP_D3D9_ENUM_ADAPTER_MODES)
    C(FE9_OP_D3D9_CHECK_DEVICE_TYPE) C(FE9_OP_D3D9_CHECK_DEVICE_FORMAT)
    C(FE9_OP_D3D9_CHECK_DEVICE_MULTISAMPLE) C(FE9_OP_D3D9_CHECK_DEPTH_STENCIL_MATCH)
    C(FE9_OP_D3D9_CHECK_DEVICE_FORMAT_CONVERSION) C(FE9_OP_D3D9_GET_ADAPTER_LUID)
#undef C
    default: return "FE9_OP_<unknown>";
    }
}

void igx_fe9_op_call( struct fe9_call_params *p )
{
    IDirect3DDevice9 *dev = (IDirect3DDevice9 *)(uintptr_t)p->obj;
    IDirect3D9 *d3d9 = (IDirect3D9 *)(uintptr_t)p->obj;
    const uint64_t *a = p->args;
    DWORD dw = 0;
    WINBOOL wb = FALSE;

    p->ret = 0;
    if (!p->obj) { p->hr = FE9_E_FAIL; return; }

    switch (p->op)
    {
    case FE9_OP_DEV_SET_RENDER_STATE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetRenderState( dev, (D3DRENDERSTATETYPE)a[0], (DWORD)a[1] );
        break;
    case FE9_OP_DEV_GET_RENDER_STATE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_GetRenderState( dev, (D3DRENDERSTATETYPE)a[0], &dw );
        p->ret = dw;
        break;
    case FE9_OP_DEV_SET_FVF:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetFVF( dev, (DWORD)a[0] );
        break;
    case FE9_OP_DEV_GET_FVF:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_GetFVF( dev, &dw );
        p->ret = dw;
        break;
    case FE9_OP_DEV_SET_TEXTURE_STAGE_STATE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetTextureStageState( dev, (DWORD)a[0],
                    (D3DTEXTURESTAGESTATETYPE)a[1], (DWORD)a[2] );
        break;
    case FE9_OP_DEV_GET_TEXTURE_STAGE_STATE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_GetTextureStageState( dev, (DWORD)a[0],
                    (D3DTEXTURESTAGESTATETYPE)a[1], &dw );
        p->ret = dw;
        break;
    case FE9_OP_DEV_SET_SAMPLER_STATE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetSamplerState( dev, (DWORD)a[0], (D3DSAMPLERSTATETYPE)a[1],
                                                  (DWORD)a[2] );
        break;
    case FE9_OP_DEV_GET_SAMPLER_STATE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_GetSamplerState( dev, (DWORD)a[0], (D3DSAMPLERSTATETYPE)a[1], &dw );
        p->ret = dw;
        break;

    case FE9_OP_DEV_DRAW_PRIMITIVE_UP:
        if (!p->in_size || p->out_size)
        {
            fe9_payload_ok( p, p->in_size ? p->in_size : 1, 0, "FE9_OP_DEV_DRAW_PRIMITIVE_UP" );
            return;
        }
        p->hr = IDirect3DDevice9_DrawPrimitiveUP( dev, (D3DPRIMITIVETYPE)a[0], (UINT)a[1],
                                                  FE9_IN( p ), (UINT)a[2] );
        break;

    case FE9_OP_DEV_SET_TRANSFORM:
        FE9_NEED( sizeof(D3DMATRIX), 0 );
        p->hr = IDirect3DDevice9_SetTransform( dev, (D3DTRANSFORMSTATETYPE)a[0], FE9_IN( p ) );
        break;
    case FE9_OP_DEV_MULTIPLY_TRANSFORM:
        FE9_NEED( sizeof(D3DMATRIX), 0 );
        p->hr = IDirect3DDevice9_MultiplyTransform( dev, (D3DTRANSFORMSTATETYPE)a[0], FE9_IN( p ) );
        break;
    case FE9_OP_DEV_GET_TRANSFORM:
        FE9_NEED( 0, sizeof(D3DMATRIX) );
        p->hr = IDirect3DDevice9_GetTransform( dev, (D3DTRANSFORMSTATETYPE)a[0], FE9_OUT( p ) );
        break;
    case FE9_OP_DEV_SET_VIEWPORT:
    {
        const D3DVIEWPORT9 *vp = FE9_IN( p );
        FE9_NEED( sizeof(D3DVIEWPORT9), 0 );
        FE9_TRACE( "[fe9]   viewport %ux%u at %d,%d z=%f..%f\n",
                   vp->Width, vp->Height, (int)vp->X, (int)vp->Y, vp->MinZ, vp->MaxZ );
        p->hr = IDirect3DDevice9_SetViewport( dev, vp );
        break;
    }
    case FE9_OP_DEV_GET_VIEWPORT:
        FE9_NEED( 0, sizeof(D3DVIEWPORT9) );
        p->hr = IDirect3DDevice9_GetViewport( dev, FE9_OUT( p ) );
        break;
    case FE9_OP_DEV_SET_PALETTE:
        FE9_NEED( 256 * sizeof(PALETTEENTRY), 0 );
        p->hr = IDirect3DDevice9_SetPaletteEntries( dev, a[0], FE9_IN( p ) );
        break;
    case FE9_OP_DEV_SET_CURRENT_PALETTE:
        p->hr = IDirect3DDevice9_SetCurrentTexturePalette( dev, a[0] );
        break;
    case FE9_OP_DEV_SET_MATERIAL:
        FE9_NEED( sizeof(D3DMATERIAL9), 0 );
        p->hr = IDirect3DDevice9_SetMaterial( dev, FE9_IN( p ) );
        break;
    case FE9_OP_DEV_GET_MATERIAL:
        FE9_NEED( 0, sizeof(D3DMATERIAL9) );
        p->hr = IDirect3DDevice9_GetMaterial( dev, FE9_OUT( p ) );
        break;
    case FE9_OP_DEV_SET_LIGHT:
        FE9_NEED( sizeof(D3DLIGHT9), 0 );
        p->hr = IDirect3DDevice9_SetLight( dev, (DWORD)a[0], FE9_IN( p ) );
        break;
    case FE9_OP_DEV_GET_LIGHT:
        FE9_NEED( 0, sizeof(D3DLIGHT9) );
        p->hr = IDirect3DDevice9_GetLight( dev, (DWORD)a[0], FE9_OUT( p ) );
        break;
    case FE9_OP_DEV_LIGHT_ENABLE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_LightEnable( dev, (DWORD)a[0], a[1] ? TRUE : FALSE );
        break;
    case FE9_OP_DEV_GET_LIGHT_ENABLE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_GetLightEnable( dev, (DWORD)a[0], &wb );
        p->ret = wb ? 1 : 0;
        break;
    case FE9_OP_DEV_SET_SCISSOR_RECT:
    {
        const RECT *sr = FE9_IN( p );
        FE9_NEED( sizeof(RECT), 0 );
        FE9_TRACE( "[fe9]   scissor %ld,%ld-%ld,%ld\n",
                   (long)sr->left, (long)sr->top, (long)sr->right, (long)sr->bottom );
        p->hr = IDirect3DDevice9_SetScissorRect( dev, sr );
        break;
    }
    case FE9_OP_DEV_GET_SCISSOR_RECT:
        FE9_NEED( 0, sizeof(RECT) );
        p->hr = IDirect3DDevice9_GetScissorRect( dev, FE9_OUT( p ) );
        break;
    case FE9_OP_DEV_SET_SOFTWARE_VP:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetSoftwareVertexProcessing( dev, a[0] ? TRUE : FALSE );
        break;
    case FE9_OP_DEV_GET_SOFTWARE_VP:
        FE9_NEED( 0, 0 );
        p->ret = IDirect3DDevice9_GetSoftwareVertexProcessing( dev ) ? 1 : 0;
        p->hr = 0;
        break;
    case FE9_OP_DEV_GET_DEVICE_CAPS:
        FE9_NEED( 0, sizeof(D3DCAPS9) );
        p->hr = IDirect3DDevice9_GetDeviceCaps( dev, FE9_OUT( p ) );
        break;
    case FE9_OP_DEV_GET_DISPLAY_MODE:
        FE9_NEED( 0, sizeof(D3DDISPLAYMODE) );
        p->hr = IDirect3DDevice9_GetDisplayMode( dev, (UINT)a[0], FE9_OUT( p ) );
        break;
    case FE9_OP_DEV_SET_CLIP_PLANE:
        FE9_NEED( 4 * sizeof(float), 0 );
        p->hr = IDirect3DDevice9_SetClipPlane( dev, (DWORD)a[0], FE9_IN( p ) );
        break;
    case FE9_OP_DEV_GET_CLIP_PLANE:
        FE9_NEED( 0, 4 * sizeof(float) );
        p->hr = IDirect3DDevice9_GetClipPlane( dev, (DWORD)a[0], FE9_OUT( p ) );
        break;
    case FE9_OP_DEV_SET_GAMMA_RAMP:
        FE9_NEED( sizeof(D3DGAMMARAMP), 0 );
        IDirect3DDevice9_SetGammaRamp( dev, (UINT)a[0], (DWORD)a[1], FE9_IN( p ) );
        p->hr = 0;
        break;
    case FE9_OP_DEV_GET_GAMMA_RAMP:
        FE9_NEED( 0, sizeof(D3DGAMMARAMP) );
        IDirect3DDevice9_GetGammaRamp( dev, (UINT)a[0], FE9_OUT( p ) );
        p->hr = 0;
        break;
    case FE9_OP_DEV_GET_AVAILABLE_TEX_MEM:
        FE9_NEED( 0, 0 );
        p->ret = IDirect3DDevice9_GetAvailableTextureMem( dev );
        p->hr = 0;
        break;
    case FE9_OP_DEV_SET_CURSOR_POSITION:
        FE9_NEED( 0, 0 );
        IDirect3DDevice9_SetCursorPosition( dev, (int)(int32_t)a[0], (int)(int32_t)a[1], (DWORD)a[2] );
        p->hr = 0;
        break;
    case FE9_OP_DEV_SHOW_CURSOR:
        FE9_NEED( 0, 0 );
        p->ret = IDirect3DDevice9_ShowCursor( dev, a[0] ? TRUE : FALSE ) ? 1 : 0;
        p->hr = 0;
        break;
    case FE9_OP_DEV_GET_NPATCH_MODE:
    {
        float f = IDirect3DDevice9_GetNPatchMode( dev );
        uint32_t bits;
        FE9_NEED( 0, 0 );
        memcpy( &bits, &f, sizeof(bits) );
        p->ret = bits;
        p->hr = 0;
        break;
    }
    case FE9_OP_DEV_GET_STREAM_SOURCE_FREQ:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_GetStreamSourceFreq( dev, (UINT)a[0], &dw );
        p->ret = dw;
        break;
    case FE9_OP_DEV_RESET:
    {
        const struct fe9_present_desc *in = FE9_IN( p );
        struct fe9_present_desc *out = FE9_OUT( p );
        D3DPRESENT_PARAMETERS pp;

        FE9_NEED( sizeof(*in), sizeof(*out) );
        memset( &pp, 0, sizeof(pp) );
        pp.BackBufferWidth            = in->back_buffer_width;
        pp.BackBufferHeight           = in->back_buffer_height;
        pp.BackBufferFormat           = (D3DFORMAT)in->back_buffer_format;
        pp.BackBufferCount            = in->back_buffer_count;
        pp.SwapEffect                 = (D3DSWAPEFFECT)in->swap_effect;
        pp.Windowed                   = in->windowed ? TRUE : FALSE;
        pp.EnableAutoDepthStencil     = in->enable_auto_depth ? TRUE : FALSE;
        pp.AutoDepthStencilFormat     = (D3DFORMAT)in->auto_depth_format;
        pp.PresentationInterval       = in->presentation_interval;
        pp.Flags                      = in->flags;
        pp.MultiSampleType            = (D3DMULTISAMPLE_TYPE)in->multisample_type;
        pp.MultiSampleQuality         = in->multisample_quality;
        {
            const int have_client = in->client_width && in->client_height;
            unsigned int lw = have_client ? in->client_width : in->back_buffer_width;
            unsigned int lh = have_client ? in->client_height : in->back_buffer_height;
            IDirect3D9 *parent = NULL;
            char err[256];
            void *layer;

            err[0] = 0;
            layer = NULL;
            if (fe9_present_svc() && fe9_surface_of( dev, &layer, 0 ))
            {
                if (fe9_present_svc()->resize_surface( fe9_surface_of( dev, NULL, 0 ), lw, lh ))
                {
                    fprintf( stderr, "[fe9] Reset: the host refused to resize the surface to %ux%u\n", lw, lh );
                    p->hr = FE9_E_FAIL;
                    break;
                }
            }
            else if (!(layer = fe9_host_layer( lw, lh, err, sizeof(err) )))
            {
                fprintf( stderr, "[fe9] Reset: %s\n", err );
                p->hr = FE9_E_FAIL;
                break;
            }
            if (SUCCEEDED(IDirect3DDevice9_GetDirect3D( dev, &parent )) && parent)
            {
                fe9_state_present_target( parent, layer, have_client ? lw : 0,
                                          have_client ? lh : 0 );
                IDirect3D9_Release( parent );
            }
        }
        p->hr = a[0] ? IDirect3DDevice9Ex_ResetEx( (IDirect3DDevice9Ex *)dev, &pp, NULL )
                     : IDirect3DDevice9_Reset( dev, &pp );
        *out = *in;
        out->back_buffer_width  = pp.BackBufferWidth;
        out->back_buffer_height = pp.BackBufferHeight;
        out->back_buffer_format = pp.BackBufferFormat;
        break;
    }
    case FE9_OP_DEV_VALIDATE_DEVICE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_ValidateDevice( dev, &dw );
        p->ret = dw;
        break;

    case FE9_OP_D3D9_GET_DEVICE_CAPS:
        FE9_NEED( 0, sizeof(D3DCAPS9) );
        p->hr = IDirect3D9_GetDeviceCaps( d3d9, (UINT)a[0], (D3DDEVTYPE)a[1], FE9_OUT( p ) );
        break;
    case FE9_OP_D3D9_GET_ADAPTER_IDENTIFIER:
    {
        D3DADAPTER_IDENTIFIER9 nat;
        struct fe9_adapter_id *w = FE9_OUT( p );

        FE9_NEED( 0, sizeof(struct fe9_adapter_id) );
        memset( &nat, 0, sizeof(nat) );
        p->hr = IDirect3D9_GetAdapterIdentifier( d3d9, (UINT)a[0], (DWORD)a[1], &nat );
        if (p->hr) break;
        memset( w, 0, sizeof(*w) );
        w->driver_version = (uint64_t)nat.DriverVersion.QuadPart;
        w->vendor_id  = nat.VendorId;
        w->device_id  = nat.DeviceId;
        w->subsys_id  = nat.SubSysId;
        w->revision   = nat.Revision;
        w->whql_level = nat.WHQLLevel;
        memcpy( w->device_identifier, &nat.DeviceIdentifier, sizeof(w->device_identifier) );
        snprintf( w->driver, sizeof(w->driver), "%s", nat.Driver );
        snprintf( w->description, sizeof(w->description), "%s", nat.Description );
        snprintf( w->device_name, sizeof(w->device_name), "%s", nat.DeviceName );
        break;
    }
    case FE9_OP_D3D9_GET_ADAPTER_MODE_COUNT:
        FE9_NEED( 0, 0 );
        p->ret = IDirect3D9_GetAdapterModeCount( d3d9, (UINT)a[0], (D3DFORMAT)a[1] );
        p->hr = 0;
        break;
    case FE9_OP_D3D9_ENUM_ADAPTER_MODES:
        FE9_NEED( 0, sizeof(D3DDISPLAYMODE) );
        p->hr = IDirect3D9_EnumAdapterModes( d3d9, (UINT)a[0], (D3DFORMAT)a[1], (UINT)a[2],
                                             FE9_OUT( p ) );
        break;
    case FE9_OP_D3D9_CHECK_DEVICE_TYPE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3D9_CheckDeviceType( d3d9, (UINT)a[0], (D3DDEVTYPE)a[1], (D3DFORMAT)a[2],
                                            (D3DFORMAT)a[3], a[4] ? TRUE : FALSE );
        break;
    case FE9_OP_D3D9_CHECK_DEVICE_FORMAT:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3D9_CheckDeviceFormat( d3d9, (UINT)a[0], (D3DDEVTYPE)a[1], (D3DFORMAT)a[2],
                                              (DWORD)a[3], (D3DRESOURCETYPE)a[4], (D3DFORMAT)a[5] );
        break;
    case FE9_OP_D3D9_CHECK_DEVICE_MULTISAMPLE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3D9_CheckDeviceMultiSampleType( d3d9, (UINT)a[0], (D3DDEVTYPE)a[1],
                    (D3DFORMAT)a[2], a[3] ? TRUE : FALSE, (D3DMULTISAMPLE_TYPE)a[4], &dw );
        p->ret = dw;
        break;
    case FE9_OP_D3D9_CHECK_DEPTH_STENCIL_MATCH:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3D9_CheckDepthStencilMatch( d3d9, (UINT)a[0], (D3DDEVTYPE)a[1],
                    (D3DFORMAT)a[2], (D3DFORMAT)a[3], (D3DFORMAT)a[4] );
        break;
    case FE9_OP_D3D9_CHECK_DEVICE_FORMAT_CONVERSION:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3D9_CheckDeviceFormatConversion( d3d9, (UINT)a[0], (D3DDEVTYPE)a[1],
                    (D3DFORMAT)a[2], (D3DFORMAT)a[3] );
        break;
    case FE9_OP_D3D9_GET_ADAPTER_LUID:
        FE9_NEED( 0, sizeof(LUID) );
        p->hr = IDirect3D9Ex_GetAdapterLUID( (IDirect3D9Ex *)d3d9, (UINT)a[0], (LUID *)FE9_OUT( p ) );
        break;

#define FE9_MAKE( call )                                                        \
        do {                                                                    \
            p->hr = (uint32_t)(call);                                           \
            p->ret = SUCCEEDED((HRESULT)p->hr) ? igx_slot_own( obj, IGX_SLOT_OBJECT, NULL ) : 0;  \
        } while (0)

    case FE9_OP_DEV_CREATE_VERTEX_BUFFER:
    {
        IDirect3DVertexBuffer9 *obj = NULL;
        FE9_NEED( 0, 0 );
        FE9_MAKE( IDirect3DDevice9_CreateVertexBuffer( dev, (UINT)a[0], (DWORD)a[1], (DWORD)a[2],
                                                       (D3DPOOL)a[3], &obj, NULL ) );
        break;
    }
    case FE9_OP_DEV_CREATE_INDEX_BUFFER:
    {
        IDirect3DIndexBuffer9 *obj = NULL;
        FE9_NEED( 0, 0 );
        FE9_MAKE( IDirect3DDevice9_CreateIndexBuffer( dev, (UINT)a[0], (DWORD)a[1], (D3DFORMAT)a[2],
                                                      (D3DPOOL)a[3], &obj, NULL ) );
        break;
    }
    case FE9_OP_DEV_CREATE_TEXTURE:
    {
        IDirect3DTexture9 *obj = NULL;
        FE9_NEED( 0, 0 );
        if (igx_fe9_texcensus())
            fprintf( stderr, "[fe9 tex] %ux%u levels=%u usage=%#x fmt=%u pool=%u\n",
                     (unsigned)a[0], (unsigned)a[1], (unsigned)a[2], (unsigned)a[3],
                     (unsigned)a[4], (unsigned)a[5] );
        FE9_MAKE( IDirect3DDevice9_CreateTexture( dev, (UINT)a[0], (UINT)a[1], (UINT)a[2],
                                                  (DWORD)a[3], (D3DFORMAT)a[4], (D3DPOOL)a[5],
                                                  &obj, NULL ) );
        break;
    }
    case FE9_OP_DEV_CREATE_CUBE_TEXTURE:
    {
        IDirect3DCubeTexture9 *obj = NULL;
        FE9_NEED( 0, 0 );
        FE9_MAKE( IDirect3DDevice9_CreateCubeTexture( dev, (UINT)a[0], (UINT)a[1], (DWORD)a[2],
                                                      (D3DFORMAT)a[3], (D3DPOOL)a[4], &obj, NULL ) );
        break;
    }
    case FE9_OP_DEV_CREATE_VOLUME_TEXTURE:
    {
        IDirect3DVolumeTexture9 *obj = NULL;
        FE9_NEED( 0, 0 );
        FE9_MAKE( IDirect3DDevice9_CreateVolumeTexture( dev, (UINT)a[0], (UINT)a[1], (UINT)a[2], (UINT)a[3], (DWORD)a[4],
                                                        (D3DFORMAT)a[5], (D3DPOOL)a[6], &obj, NULL ) );
        break;
    }
    case FE9_OP_DEV_OPEN_SHARED:
    {
        HANDLE port = (HANDLE)(uintptr_t)a[3];
        IDirect3DTexture9 *texture = NULL;
        HRESULT hr;
        IDirect3DSurface9 *obj = NULL;

        FE9_NEED( 0, 0 );
        hr = IDirect3DDevice9_CreateTexture( dev, (UINT)a[0], (UINT)a[1], 1, (DWORD)a[4], (D3DFORMAT)a[2],
                D3DPOOL_DEFAULT, &texture, &port );
        mach_port_deallocate( mach_task_self(), (mach_port_t)a[3] );
        if (SUCCEEDED(hr) && a[5])
        {
            hr = IDirect3DTexture9_GetSurfaceLevel( texture, 0, &obj );
            IDirect3DTexture9_Release( texture );
            texture = NULL;
        }
        p->hr = (uint32_t)hr;
        p->ret = SUCCEEDED(hr) ? igx_slot_own( obj ? (void *)obj : (void *)texture, IGX_SLOT_OBJECT, NULL ) : 0;
        break;
    }
    case FE9_OP_DEV_CREATE_RENDER_TARGET:
    {
        IDirect3DSurface9 *obj = NULL;
        FE9_NEED( 0, 0 );
        FE9_MAKE( IDirect3DDevice9_CreateRenderTarget( dev, (UINT)a[0], (UINT)a[1], (D3DFORMAT)a[2],
                        (D3DMULTISAMPLE_TYPE)a[3], (DWORD)a[4], a[5] ? TRUE : FALSE, &obj, NULL ) );
        break;
    }
    case FE9_OP_DEV_CREATE_DEPTH_STENCIL:
    {
        IDirect3DSurface9 *obj = NULL;
        FE9_NEED( 0, 0 );
        FE9_MAKE( IDirect3DDevice9_CreateDepthStencilSurface( dev, (UINT)a[0], (UINT)a[1],
                        (D3DFORMAT)a[2], (D3DMULTISAMPLE_TYPE)a[3], (DWORD)a[4],
                        a[5] ? TRUE : FALSE, &obj, NULL ) );
        break;
    }
    case FE9_OP_DEV_CREATE_OFFSCREEN:
    {
        IDirect3DSurface9 *obj = NULL;
        FE9_NEED( 0, 0 );
        FE9_MAKE( IDirect3DDevice9_CreateOffscreenPlainSurface( dev, (UINT)a[0], (UINT)a[1],
                        (D3DFORMAT)a[2], (D3DPOOL)a[3], &obj, NULL ) );
        break;
    }
    case FE9_OP_DEV_CREATE_VERTEX_DECL:
    {
        IDirect3DVertexDeclaration9 *obj = NULL;
        if (!p->in_size || p->out_size) { fe9_payload_ok( p, 1, 0, fe9_op_name( p->op ) ); return; }
        FE9_MAKE( IDirect3DDevice9_CreateVertexDeclaration( dev, FE9_IN( p ), &obj ) );
        break;
    }
    case FE9_OP_DEV_CREATE_VERTEX_SHADER:
    {
        IDirect3DVertexShader9 *obj = NULL;
        if (!p->in_size || p->out_size) { fe9_payload_ok( p, 1, 0, fe9_op_name( p->op ) ); return; }
        FE9_MAKE( IDirect3DDevice9_CreateVertexShader( dev, FE9_IN( p ), &obj ) );
        break;
    }
    case FE9_OP_DEV_CREATE_PIXEL_SHADER:
    {
        IDirect3DPixelShader9 *obj = NULL;
        if (!p->in_size || p->out_size) { fe9_payload_ok( p, 1, 0, fe9_op_name( p->op ) ); return; }
        FE9_MAKE( IDirect3DDevice9_CreatePixelShader( dev, FE9_IN( p ), &obj ) );
        break;
    }
    case FE9_OP_DEV_CREATE_QUERY:
    {
        IDirect3DQuery9 *obj = NULL;
        FE9_NEED( 0, 0 );
        FE9_MAKE( IDirect3DDevice9_CreateQuery( dev, (D3DQUERYTYPE)a[0], &obj ) );
        break;
    }
    case FE9_OP_DEV_CREATE_STATE_BLOCK:
    {
        IDirect3DStateBlock9 *obj = NULL;
        FE9_NEED( 0, 0 );
        FE9_MAKE( IDirect3DDevice9_CreateStateBlock( dev, (D3DSTATEBLOCKTYPE)a[0], &obj ) );
        break;
    }
    case FE9_OP_DEV_END_STATE_BLOCK:
    {
        IDirect3DStateBlock9 *obj = NULL;
        FE9_NEED( 0, 0 );
        FE9_MAKE( IDirect3DDevice9_EndStateBlock( dev, &obj ) );
        break;
    }
#undef FE9_MAKE

    case FE9_OP_DEV_BEGIN_STATE_BLOCK:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_BeginStateBlock( dev );
        break;
    case FE9_OP_SB_CAPTURE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DStateBlock9_Capture( (IDirect3DStateBlock9 *)(uintptr_t)p->obj );
        break;
    case FE9_OP_SB_APPLY:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DStateBlock9_Apply( (IDirect3DStateBlock9 *)(uintptr_t)p->obj );
        break;

    case FE9_OP_DEV_SET_STREAM_SOURCE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetStreamSource( dev, (UINT)a[0],
                    (IDirect3DVertexBuffer9 *)(uintptr_t)a[1], (UINT)a[2], (UINT)a[3] );
        break;
    case FE9_OP_DEV_SET_STREAM_SOURCE_FREQ:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetStreamSourceFreq( dev, (UINT)a[0], (UINT)a[1] );
        break;
    case FE9_OP_DEV_SET_INDICES:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetIndices( dev, (IDirect3DIndexBuffer9 *)(uintptr_t)a[0] );
        break;
    case FE9_OP_DEV_SET_TEXTURE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetTexture( dev, (DWORD)a[0],
                    (IDirect3DBaseTexture9 *)(uintptr_t)a[1] );
        break;
    case FE9_OP_DEV_SET_VERTEX_DECL:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetVertexDeclaration( dev,
                    (IDirect3DVertexDeclaration9 *)(uintptr_t)a[0] );
        break;
    case FE9_OP_DEV_SET_VERTEX_SHADER:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetVertexShader( dev,
                    (IDirect3DVertexShader9 *)(uintptr_t)a[0] );
        break;
    case FE9_OP_DEV_SET_PIXEL_SHADER:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetPixelShader( dev,
                    (IDirect3DPixelShader9 *)(uintptr_t)a[0] );
        break;
    case FE9_OP_DEV_SET_RENDER_TARGET:
        if (igx_fe9_trace() && a[1])
        {
            D3DSURFACE_DESC sd;
            memset( &sd, 0, sizeof(sd) );
            if (SUCCEEDED(IDirect3DSurface9_GetDesc( (IDirect3DSurface9 *)(uintptr_t)a[1], &sd )))
                fprintf( stderr, "[fe9]   rt%u <- %p %ux%u fmt=%u ms=%u\n", (unsigned)a[0],
                         (void *)(uintptr_t)a[1], sd.Width, sd.Height, (unsigned)sd.Format,
                         (unsigned)sd.MultiSampleType );
        }
        if (!a[0]) fe9_dump_current_rt( dev, "pass-end" );
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetRenderTarget( dev, (DWORD)a[0],
                    (IDirect3DSurface9 *)(uintptr_t)a[1] );
        break;
    case FE9_OP_DEV_SET_DEPTH_STENCIL:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_SetDepthStencilSurface( dev,
                    (IDirect3DSurface9 *)(uintptr_t)a[0] );
        break;
    case FE9_OP_DEV_GET_RENDER_TARGET:
    {
        IDirect3DSurface9 *s = NULL;
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_GetRenderTarget( dev, (DWORD)a[0], &s );
        p->ret = igx_slot_own( s, IGX_SLOT_OBJECT, NULL );
        break;
    }
    case FE9_OP_DEV_GET_DEPTH_STENCIL:
    {
        IDirect3DSurface9 *s = NULL;
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_GetDepthStencilSurface( dev, &s );
        p->ret = igx_slot_own( s, IGX_SLOT_OBJECT, NULL );
        break;
    }
    case FE9_OP_DEV_GET_BACK_BUFFER:
    {
        IDirect3DSurface9 *s = NULL;
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_GetBackBuffer( dev, (UINT)a[0], (UINT)a[1],
                                                (D3DBACKBUFFER_TYPE)a[2], &s );
        p->ret = igx_slot_own( s, IGX_SLOT_OBJECT, NULL );
        break;
    }

    case FE9_OP_DEV_GET_RT_DATA:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_GetRenderTargetData( dev,
                    (IDirect3DSurface9 *)(uintptr_t)a[0], (IDirect3DSurface9 *)(uintptr_t)a[1] );
        break;
    case FE9_OP_DEV_PROCESS_VERTICES:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_ProcessVertices( dev, (UINT)a[0], (UINT)a[1], (UINT)a[2],
                    (IDirect3DVertexBuffer9 *)(uintptr_t)a[3], (IDirect3DVertexDeclaration9 *)(uintptr_t)a[4], (DWORD)a[5] );
        break;
    case FE9_OP_DEV_CREATE_SWAPCHAIN:
    {
        IDirect3DSwapChain9 *chain = NULL;
        FE9_NEED( sizeof(struct fe9_swapchain_desc), sizeof(struct fe9_present_desc) );
        memset( FE9_OUT( p ), 0, sizeof(struct fe9_present_desc) );
        p->hr = (uint32_t)fe9_create_chain( dev, FE9_IN( p ), FE9_OUT( p ), &chain );
        p->ret = igx_slot_own( chain, IGX_SLOT_OBJECT, NULL );
        break;
    }
    case FE9_OP_SC_GET_BACK_BUFFER:
    {
        IDirect3DSurface9 *s = NULL;
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DSwapChain9_GetBackBuffer( (IDirect3DSwapChain9 *)(uintptr_t)p->obj, (UINT)a[0],
                                                   D3DBACKBUFFER_TYPE_MONO, &s );
        p->ret = igx_slot_own( s, IGX_SLOT_OBJECT, NULL );
        break;
    }
    case FE9_OP_SC_GET_FRONT_BUFFER_DATA:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DSwapChain9_GetFrontBufferData( (IDirect3DSwapChain9 *)(uintptr_t)p->obj,
                                                        (IDirect3DSurface9 *)(uintptr_t)a[0] );
        break;
    case FE9_OP_DEV_GET_FRONT_BUFFER_DATA:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_GetFrontBufferData( dev, (UINT)a[0], (IDirect3DSurface9 *)(uintptr_t)a[1] );
        break;
    case FE9_OP_DEV_STRETCH_RECT:
    {
        const RECT *r = p->in_size ? (const RECT *)FE9_IN( p ) : NULL;
        if (p->in_size && p->in_size != 2 * 16)
        { fe9_payload_ok( p, 2 * 16, 0, "FE9_OP_DEV_STRETCH_RECT" ); return; }
        p->hr = IDirect3DDevice9_StretchRect( dev, (IDirect3DSurface9 *)(uintptr_t)a[0],
                    r ? r : NULL, (IDirect3DSurface9 *)(uintptr_t)a[1], r ? r + 1 : NULL,
                    (D3DTEXTUREFILTERTYPE)a[2] );
        break;
    }
    case FE9_OP_DEV_COLOR_FILL:
    {
        const RECT *r = p->in_size ? (const RECT *)FE9_IN( p ) : NULL;
        if (p->in_size && p->in_size != 16)
        { fe9_payload_ok( p, 16, 0, "FE9_OP_DEV_COLOR_FILL" ); return; }
        p->hr = IDirect3DDevice9_ColorFill( dev, (IDirect3DSurface9 *)(uintptr_t)a[0], r,
                                            (D3DCOLOR)a[1] );
        break;
    }
    case FE9_OP_DEV_UPDATE_TEXTURE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_UpdateTexture( dev,
                    (IDirect3DBaseTexture9 *)(uintptr_t)a[0],
                    (IDirect3DBaseTexture9 *)(uintptr_t)a[1] );
        break;
    case FE9_OP_DEV_UPDATE_SURFACE:
    {
        const unsigned char *tail = FE9_IN( p );
        const RECT  *src   = (a[2] & FE9_HAS_SRC_RECT)  ? (const RECT *)tail : NULL;
        const POINT *point = NULL;
        size_t need = ((a[2] & FE9_HAS_SRC_RECT) ? 16u : 0u) + ((a[2] & FE9_HAS_DST_POINT) ? 8u : 0u);

        if (p->in_size != need)
        { fe9_payload_ok( p, need, 0, "FE9_OP_DEV_UPDATE_SURFACE" ); return; }
        if (a[2] & FE9_HAS_DST_POINT)
            point = (const POINT *)(tail + ((a[2] & FE9_HAS_SRC_RECT) ? 16 : 0));
        p->hr = IDirect3DDevice9_UpdateSurface( dev, (IDirect3DSurface9 *)(uintptr_t)a[0], src,
                                                (IDirect3DSurface9 *)(uintptr_t)a[1], point );
        break;
    }
    case FE9_OP_DEV_CLEAR:
    {
        const D3DRECT *rects = a[0] ? (const D3DRECT *)FE9_IN( p ) : NULL;
        float z;
        uint32_t zbits = (uint32_t)a[3];

        if (p->in_size != (uint32_t)a[0] * 16u || p->out_size)
        { fe9_payload_ok( p, (size_t)a[0] * 16u, 0, "FE9_OP_DEV_CLEAR" ); return; }
        memcpy( &z, &zbits, sizeof(z) );
        p->hr = IDirect3DDevice9_Clear( dev, (DWORD)a[0], rects, (DWORD)a[1], (D3DCOLOR)a[2],
                                        z, (DWORD)a[4] );
        break;
    }
    case FE9_OP_DEV_SET_CLIENT_SIZE:
    {
        const igx_host_presentation_v1 *svc = fe9_present_svc();
        void *layer = NULL;
        uint64_t token = fe9_surface_of( dev, &layer, 0 );
        IDirect3D9 *parent = NULL;

        if (token && layer && svc && SUCCEEDED(IDirect3DDevice9_GetDirect3D( dev, &parent )) && parent)
        {
            fe9_state_present_target( parent, layer, (unsigned int)a[0], (unsigned int)a[1] );
            svc->resize_surface( token, (uint32_t)a[0], (uint32_t)a[1] );
            IDirect3D9_Release( parent );
        }
        p->hr = D3D_OK;
        break;
    }
    case FE9_OP_DEV_PRESENT:
    case FE9_OP_SC_PRESENT:
    {
        const unsigned char *tail = FE9_IN( p );
        const RECT *src = (a[0] & FE9_HAS_SRC_RECT) ? (const RECT *)tail : NULL;
        const RECT *dst = NULL;
        size_t need = ((a[0] & FE9_HAS_SRC_RECT) ? 16u : 0u) + ((a[0] & FE9_HAS_DST_RECT) ? 16u : 0u);
        static unsigned long long rect_presents;

        if (p->in_size != need)
        { fe9_payload_ok( p, need, 0, "FE9_OP_DEV_PRESENT" ); return; }
        if (a[0] & FE9_HAS_DST_RECT)
            dst = (const RECT *)(tail + ((a[0] & FE9_HAS_SRC_RECT) ? 16 : 0));
        fe9_set_frame( fe9_surface_of( (void *)(uintptr_t)p->obj, NULL, 0 ), a );
        if (p->op == FE9_OP_SC_PRESENT)
        {
            p->hr = IDirect3DSwapChain9_Present( (IDirect3DSwapChain9 *)(uintptr_t)p->obj, src, dst, NULL, NULL, 0 );
            break;
        }
        igx_fe9_capture_backbuffer( dev, ++rect_presents );
        p->hr = IDirect3DDevice9_Present( dev, src, dst, NULL, NULL );
        igx_fe9_paint_backbuffer( dev );
        break;
    }

    case FE9_OP_DEV_DRAW_PRIMITIVE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DDevice9_DrawPrimitive( dev, (D3DPRIMITIVETYPE)a[0], (UINT)a[1], (UINT)a[2] );
        break;
    case FE9_OP_DEV_DRAW_INDEXED_PRIMITIVE:
        FE9_NEED( 0, 0 );
        fe9_indexed_draws++;
        p->hr = IDirect3DDevice9_DrawIndexedPrimitive( dev, (D3DPRIMITIVETYPE)a[0], (INT)(int32_t)a[1],
                    (UINT)a[2], (UINT)a[3], (UINT)a[4], (UINT)a[5] );
        break;
    case FE9_OP_DEV_DRAW_INDEXED_PRIM_UP:
    {
        uint32_t index_bytes = (uint32_t)a[5];
        fe9_indexed_draws++;
        if (!p->in_size || p->out_size || index_bytes >= p->in_size)
        {
            fe9_payload_ok( p, index_bytes + 1, 0, "FE9_OP_DEV_DRAW_INDEXED_PRIM_UP" );
            return;
        }
        if (igx_fe9_trace() && (UINT)a[2] <= 8 && (UINT)(a[4] >> 32) >= 4)
        {
            const float *v = (const float *)((const unsigned char *)FE9_IN( p ) + index_bytes);
            unsigned stride = (unsigned)(a[4] >> 32), nf = stride / 4, i, j;
            if (nf > 8) nf = 8;
            for (i = 0; i < (UINT)a[2]; i++)
            {
                char line[256]; int pos = 0;
                for (j = 0; j < nf && pos < (int)sizeof(line) - 16; j++)
                    pos += snprintf( line + pos, sizeof(line) - pos, " %.3f",
                                     v[i * (stride / 4) + j] );
                fprintf( stderr, "[fe9]     v%u stride=%u:%s\n", i, stride, line );
            }
        }
        p->hr = IDirect3DDevice9_DrawIndexedPrimitiveUP( dev, (D3DPRIMITIVETYPE)a[0], (UINT)a[1],
                    (UINT)a[2], (UINT)a[3], FE9_IN( p ), (D3DFORMAT)(uint32_t)a[4],
                    (const unsigned char *)FE9_IN( p ) + index_bytes, (UINT)(a[4] >> 32) );
        break;
    }

    case FE9_OP_DEV_SET_VS_CONST_F:
        p->hr = IDirect3DDevice9_SetVertexShaderConstantF( dev, (UINT)a[0], FE9_IN( p ), (UINT)a[1] );
        break;
    case FE9_OP_DEV_SET_VS_CONST_I:
        p->hr = IDirect3DDevice9_SetVertexShaderConstantI( dev, (UINT)a[0], FE9_IN( p ), (UINT)a[1] );
        break;
    case FE9_OP_DEV_SET_VS_CONST_B:
        p->hr = IDirect3DDevice9_SetVertexShaderConstantB( dev, (UINT)a[0], FE9_IN( p ), (UINT)a[1] );
        break;
    case FE9_OP_DEV_SET_PS_CONST_F:
        p->hr = IDirect3DDevice9_SetPixelShaderConstantF( dev, (UINT)a[0], FE9_IN( p ), (UINT)a[1] );
        break;
    case FE9_OP_DEV_SET_PS_CONST_I:
        p->hr = IDirect3DDevice9_SetPixelShaderConstantI( dev, (UINT)a[0], FE9_IN( p ), (UINT)a[1] );
        break;
    case FE9_OP_DEV_SET_PS_CONST_B:
        p->hr = IDirect3DDevice9_SetPixelShaderConstantB( dev, (UINT)a[0], FE9_IN( p ), (UINT)a[1] );
        break;
    case FE9_OP_DEV_GET_VS_CONST_F:
        p->hr = IDirect3DDevice9_GetVertexShaderConstantF( dev, (UINT)a[0], FE9_OUT( p ), (UINT)a[1] );
        break;
    case FE9_OP_DEV_GET_PS_CONST_F:
        p->hr = IDirect3DDevice9_GetPixelShaderConstantF( dev, (UINT)a[0], FE9_OUT( p ), (UINT)a[1] );
        break;
    case FE9_OP_DEV_GET_VS_CONST_I:
        p->hr = IDirect3DDevice9_GetVertexShaderConstantI( dev, (UINT)a[0], FE9_OUT( p ), (UINT)a[1] );
        break;
    case FE9_OP_DEV_GET_VS_CONST_B:
        p->hr = IDirect3DDevice9_GetVertexShaderConstantB( dev, (UINT)a[0], FE9_OUT( p ), (UINT)a[1] );
        break;
    case FE9_OP_DEV_GET_PS_CONST_I:
        p->hr = IDirect3DDevice9_GetPixelShaderConstantI( dev, (UINT)a[0], FE9_OUT( p ), (UINT)a[1] );
        break;
    case FE9_OP_DEV_GET_PS_CONST_B:
        p->hr = IDirect3DDevice9_GetPixelShaderConstantB( dev, (UINT)a[0], FE9_OUT( p ), (UINT)a[1] );
        break;

    case FE9_OP_LOCK:
    {
        struct fe9_lock_info *info = FE9_OUT( p );
        D3DLOCKED_RECT lr;
        void *bits = NULL;
        HRESULT hr;

        if ((p->in_size && p->in_size != ((enum fe9_res_kind)a[0] == FE9_RES_VOLUME ? sizeof(D3DBOX) : 16)) ||
            p->out_size != sizeof(struct fe9_lock_info))
        {
            fe9_payload_ok( p, 0, sizeof(struct fe9_lock_info), "FE9_OP_LOCK" );
            return;
        }
        memset( info, 0, sizeof(*info) );
        fe9_note_lock_flags( (DWORD)a[3] );
        switch ((enum fe9_res_kind)a[0])
        {
        case FE9_RES_VERTEX_BUFFER:
            hr = IDirect3DVertexBuffer9_Lock( (IDirect3DVertexBuffer9 *)(uintptr_t)p->obj,
                                              (UINT)a[1], (UINT)a[2], &bits, (DWORD)a[3] );
            if (SUCCEEDED(hr)) { info->pitch = (uint32_t)a[2]; info->rows = 1; info->bytes = (uint32_t)a[2]; }
            break;
        case FE9_RES_INDEX_BUFFER:
            hr = IDirect3DIndexBuffer9_Lock( (IDirect3DIndexBuffer9 *)(uintptr_t)p->obj,
                                             (UINT)a[1], (UINT)a[2], &bits, (DWORD)a[3] );
            if (SUCCEEDED(hr)) { info->pitch = (uint32_t)a[2]; info->rows = 1; info->bytes = (uint32_t)a[2]; }
            break;
        case FE9_RES_SURFACE:
        {
            IDirect3DSurface9 *s = (IDirect3DSurface9 *)(uintptr_t)p->obj;
            D3DSURFACE_DESC sd;

            memset( &lr, 0, sizeof(lr) );
            hr = IDirect3DSurface9_LockRect( s, &lr, p->in_size ? (const RECT *)FE9_IN( p ) : NULL, (DWORD)a[3] );
            if (SUCCEEDED(hr) && SUCCEEDED(IDirect3DSurface9_GetDesc( s, &sd )))
            {
                bits = lr.pBits;
                fe9_lock_extent( info, sd.Format, sd.Width, sd.Height, p->in_size ? (const RECT *)FE9_IN( p ) : NULL, lr.Pitch );
            }
            break;
        }
        case FE9_RES_TEXTURE:
        {
            IDirect3DTexture9 *t = (IDirect3DTexture9 *)(uintptr_t)p->obj;
            D3DSURFACE_DESC sd;
            UINT level = FE9_SLOT_LEVEL( a[4] );

            memset( &lr, 0, sizeof(lr) );
            hr = IDirect3DTexture9_LockRect( t, level, &lr,
                                             p->in_size ? (const RECT *)FE9_IN( p ) : NULL,
                                             (DWORD)a[3] );
            if (SUCCEEDED(hr) && SUCCEEDED(IDirect3DTexture9_GetLevelDesc( t, level, &sd )))
            {
                bits = lr.pBits;
                fe9_lock_extent( info, sd.Format, sd.Width, sd.Height, p->in_size ? (const RECT *)FE9_IN( p ) : NULL, lr.Pitch );
            }
            break;
        }
        case FE9_RES_CUBE:
        {
            IDirect3DCubeTexture9 *t = (IDirect3DCubeTexture9 *)(uintptr_t)p->obj;
            D3DSURFACE_DESC sd;
            UINT level = FE9_SLOT_LEVEL( a[4] );
            D3DCUBEMAP_FACES face = (D3DCUBEMAP_FACES)FE9_SLOT_FACE( a[4] );

            memset( &lr, 0, sizeof(lr) );
            hr = IDirect3DCubeTexture9_LockRect( t, face, level, &lr,
                                                 p->in_size ? (const RECT *)FE9_IN( p ) : NULL,
                                                 (DWORD)a[3] );
            if (SUCCEEDED(hr) && SUCCEEDED(IDirect3DCubeTexture9_GetLevelDesc( t, level, &sd )))
            {
                bits = lr.pBits;
                fe9_lock_extent( info, sd.Format, sd.Width, sd.Height, p->in_size ? (const RECT *)FE9_IN( p ) : NULL, lr.Pitch );
            }
            break;
        }
        case FE9_RES_VOLUME:
        {
            IDirect3DVolumeTexture9 *t = (IDirect3DVolumeTexture9 *)(uintptr_t)p->obj;
            const D3DBOX *box = p->in_size ? (const D3DBOX *)FE9_IN( p ) : NULL;
            UINT level = FE9_SLOT_LEVEL( a[4] );
            D3DVOLUME_DESC vd;
            D3DLOCKED_BOX lb;

            memset( &lb, 0, sizeof(lb) );
            hr = IDirect3DVolumeTexture9_LockBox( t, level, &lb, box, (DWORD)a[3] );
            if (SUCCEEDED(hr) && SUCCEEDED(IDirect3DVolumeTexture9_GetLevelDesc( t, level, &vd )))
            {
                RECT r = { 0, 0, (LONG)vd.Width, (LONG)vd.Height };
                uint32_t depth = box ? box->Back - box->Front : vd.Depth;

                if (box) { r.left = box->Left; r.top = box->Top; r.right = box->Right; r.bottom = box->Bottom; }
                bits = lb.pBits;
                fe9_lock_extent( info, vd.Format, vd.Width, vd.Height, box ? &r : NULL, lb.RowPitch );
                info->slice = (uint32_t)lb.SlicePitch;
                info->bytes += (depth - 1) * info->slice;
            }
            break;
        }
        default:
            fprintf( stderr, "[fe9] LOCK: unknown resource kind %u\n", (unsigned)a[0] );
            p->hr = FE9_E_FAIL;
            return;
        }
        p->hr = (uint32_t)hr;
        if (SUCCEEDED(hr) && !fe9_lock_remember( p->obj, (uint32_t)a[4], bits, info->bytes ))
        {
            fe9_native_unlock( (uint32_t)a[0], p->obj, (uint32_t)a[4] );
            memset( info, 0, sizeof(*info) );
            p->hr = 0x8007000E;
        }
        break;
    }
    case FE9_OP_FETCH:
    {
        const unsigned char *src = fe9_lock_find( p->obj, (uint32_t)a[2], (uint32_t)a[0], (uint32_t)a[1] );
        if (!src || p->out_size != (uint32_t)a[1])
        {
            fprintf( stderr, "[fe9] FETCH: no live lock for %#llx at +%u len %u\n",
                     (unsigned long long)p->obj, (unsigned)a[0], (unsigned)a[1] );
            p->hr = FE9_E_FAIL;
            return;
        }
        memcpy( FE9_OUT( p ), src, (size_t)a[1] );
        fe9_lock_fetch_bytes += (unsigned long long)a[1];
        p->hr = 0;
        break;
    }
    case FE9_OP_STORE:
    {
        unsigned char *dst = fe9_lock_find( p->obj, (uint32_t)a[2], (uint32_t)a[0], (uint32_t)a[1] );
        if (!dst || p->in_size != (uint32_t)a[1])
        {
            fprintf( stderr, "[fe9] STORE: no live lock for %#llx at +%u len %u\n",
                     (unsigned long long)p->obj, (unsigned)a[0], (unsigned)a[1] );
            p->hr = FE9_E_FAIL;
            return;
        }
        memcpy( dst, FE9_IN( p ), (size_t)a[1] );
        fe9_lock_store_bytes += (unsigned long long)a[1];
        p->hr = 0;
        break;
    }
    case FE9_OP_UNLOCK:
        FE9_NEED( 0, 0 );
        p->hr = fe9_native_unlock( (uint32_t)a[0], p->obj, (uint32_t)a[1] );
        break;

    case FE9_OP_BUF_GET_DESC:
    {
        struct fe9_buffer_desc *d = FE9_OUT( p );
        FE9_NEED( 0, sizeof(struct fe9_buffer_desc) );
        memset( d, 0, sizeof(*d) );
        if ((enum fe9_res_kind)a[0] == FE9_RES_VERTEX_BUFFER)
        {
            D3DVERTEXBUFFER_DESC vd;
            memset( &vd, 0, sizeof(vd) );
            p->hr = IDirect3DVertexBuffer9_GetDesc( (IDirect3DVertexBuffer9 *)(uintptr_t)p->obj, &vd );
            d->format = vd.Format; d->type = vd.Type; d->usage = vd.Usage;
            d->pool = vd.Pool; d->size = vd.Size; d->fvf = vd.FVF;
        }
        else
        {
            D3DINDEXBUFFER_DESC id;
            memset( &id, 0, sizeof(id) );
            p->hr = IDirect3DIndexBuffer9_GetDesc( (IDirect3DIndexBuffer9 *)(uintptr_t)p->obj, &id );
            d->format = id.Format; d->type = id.Type; d->usage = id.Usage;
            d->pool = id.Pool; d->size = id.Size;
        }
        break;
    }
    case FE9_OP_TEX_GET_SURFACE_LEVEL:
    {
        IDirect3DSurface9 *s = NULL;
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DTexture9_GetSurfaceLevel( (IDirect3DTexture9 *)(uintptr_t)p->obj,
                                                   (UINT)a[0], &s );
        p->ret = igx_slot_own( s, IGX_SLOT_OBJECT, NULL );
        break;
    }
    case FE9_OP_TEX_GET_LEVEL_COUNT:
        FE9_NEED( 0, 0 );
        p->ret = IDirect3DBaseTexture9_GetLevelCount( (IDirect3DBaseTexture9 *)(uintptr_t)p->obj );
        p->hr = 0;
        break;
    case FE9_OP_TEX_SET_LOD:
        FE9_NEED( 0, 0 );
        p->ret = IDirect3DBaseTexture9_SetLOD( (IDirect3DBaseTexture9 *)(uintptr_t)p->obj,
                                               (DWORD)p->args[0] );
        p->hr = 0;
        break;
    case FE9_OP_TEX_GENERATE_MIPS:
        FE9_NEED( 0, 0 );
        IDirect3DBaseTexture9_GenerateMipSubLevels( (IDirect3DBaseTexture9 *)(uintptr_t)p->obj );
        p->hr = 0;
        break;
    case FE9_OP_TEX_SET_AUTOGEN_FILTER:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DBaseTexture9_SetAutoGenFilterType( (IDirect3DBaseTexture9 *)(uintptr_t)p->obj,
                                                            (D3DTEXTUREFILTERTYPE)a[0] );
        break;
    case FE9_OP_TEX_GET_AUTOGEN_FILTER:
        FE9_NEED( 0, 0 );
        p->ret = IDirect3DBaseTexture9_GetAutoGenFilterType( (IDirect3DBaseTexture9 *)(uintptr_t)p->obj );
        p->hr = 0;
        break;
    case FE9_OP_VOL_GET_LEVEL_DESC:
        FE9_NEED( 0, sizeof(D3DVOLUME_DESC) );
        p->hr = IDirect3DVolumeTexture9_GetLevelDesc( (IDirect3DVolumeTexture9 *)(uintptr_t)p->obj, (UINT)a[0],
                                                      (D3DVOLUME_DESC *)FE9_OUT( p ) );
        break;
    case FE9_OP_CUBE_GET_SURFACE:
    {
        IDirect3DSurface9 *s = NULL;
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DCubeTexture9_GetCubeMapSurface( (IDirect3DCubeTexture9 *)(uintptr_t)p->obj,
                                                         (D3DCUBEMAP_FACES)a[0], (UINT)a[1], &s );
        p->ret = igx_slot_own( s, IGX_SLOT_OBJECT, NULL );
        break;
    }
    case FE9_OP_SURF_GET_DESC:
    {
        struct fe9_surface_desc *d = FE9_OUT( p );
        D3DSURFACE_DESC sd;
        FE9_NEED( 0, sizeof(struct fe9_surface_desc) );
        memset( &sd, 0, sizeof(sd) );
        p->hr = IDirect3DSurface9_GetDesc( (IDirect3DSurface9 *)(uintptr_t)p->obj, &sd );
        d->format = sd.Format; d->type = sd.Type; d->usage = sd.Usage; d->pool = sd.Pool;
        d->multisample_type = sd.MultiSampleType; d->multisample_quality = sd.MultiSampleQuality;
        d->width = sd.Width; d->height = sd.Height;
        break;
    }
    case FE9_OP_QUERY_ISSUE:
        FE9_NEED( 0, 0 );
        p->hr = IDirect3DQuery9_Issue( (IDirect3DQuery9 *)(uintptr_t)p->obj, (DWORD)a[0] );
        break;
    case FE9_OP_QUERY_GET_DATA:
        p->hr = IDirect3DQuery9_GetData( (IDirect3DQuery9 *)(uintptr_t)p->obj,
                    p->out_size ? FE9_OUT( p ) : NULL, (DWORD)a[1], (DWORD)a[0] );
        break;
    case FE9_OP_QUERY_GET_DATA_SIZE:
        FE9_NEED( 0, 0 );
        p->ret = IDirect3DQuery9_GetDataSize( (IDirect3DQuery9 *)(uintptr_t)p->obj );
        p->hr = 0;
        break;

    default:
        fprintf( stderr, "[fe9] unix side has no handler for op %u (%s)\n",
                 p->op, fe9_op_name( p->op ) );
        p->hr = FE9_E_FAIL;
        return;
    }

    if (igx_fe9_census()) fe9_census_record( p->op, p->hr );
    if (igx_fe9_redundant()) fe9_redundant_record( p->op, a );
    if (igx_fe9_constcensus())
    {
        switch (p->op)
        {
        case FE9_OP_DEV_SET_VS_CONST_F:
            fe9_const_record( FE9_CF_VS, a, FE9_IN( p ), p->in_size ); break;
        case FE9_OP_DEV_SET_PS_CONST_F:
            fe9_const_record( FE9_CF_PS, a, FE9_IN( p ), p->in_size ); break;
        case FE9_OP_DEV_BEGIN_STATE_BLOCK:
        case FE9_OP_DEV_END_STATE_BLOCK:
        case FE9_OP_SB_APPLY:
        case FE9_OP_SB_CAPTURE:
            fe9_cf_stateblock_ops++; break;
        default: break;
        }
    }

    FE9_TRACE( "[fe9] %s obj=%p a=[%llu %llu %llu] in=%u out=%u -> hr=%#x ret=%llu\n",
               fe9_op_name( p->op ), (void *)(uintptr_t)p->obj,
               (unsigned long long)a[0], (unsigned long long)a[1], (unsigned long long)a[2],
               p->in_size, p->out_size, p->hr, (unsigned long long)p->ret );
}

__attribute__((visibility("default"))) int igx_slot_image_release( void )
{
    void *devices[16];
    unsigned int i, wait, busy = 0, n = igx_slot_owned( IGX_SLOT_D3D9_DEVICE, devices, 16 );

    for (i = 0; i < n; i++)
    {
        IDirect3DQuery9 *query = NULL;
        if (FAILED(IDirect3DDevice9_CreateQuery( (IDirect3DDevice9 *)devices[i], D3DQUERYTYPE_EVENT, &query )) || !query) continue;
        if (SUCCEEDED(IDirect3DQuery9_Issue( query, D3DISSUE_END )))
        {
            for (wait = 0; wait < 1000 && IDirect3DQuery9_GetData( query, NULL, 0, D3DGETDATA_FLUSH ) == S_FALSE; wait++) usleep( 1000 );
            if (wait == 1000) busy = 1;
        }
        IDirect3DQuery9_Release( query );
    }
    return busy;
}
