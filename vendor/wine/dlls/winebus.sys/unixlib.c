/*
 * Copyright 2021 Rémi Bernon for CodeWeavers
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

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdarg.h>
#include <stdlib.h>

#include "ntstatus.h"
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "ddk/hidtypes.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(hid);
#include "wine/list.h"
#include "wine/unixlib.h"

#include "unix_private.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <stdlib.h>
#include <sys/mman.h>
#include "igamecx_pad_shm.h"
#include "wine/igamecx_shared_map.h"

struct mouse_device
{
    struct unix_device unix_device;
};

static void mouse_destroy(struct unix_device *iface)
{
}

static NTSTATUS mouse_start(struct unix_device *iface)
{
    return STATUS_SUCCESS;
}

static void mouse_stop(struct unix_device *iface)
{
}

static NTSTATUS mouse_haptics_start(struct unix_device *iface, UINT duration,
                                    USHORT rumble_intensity, USHORT buzz_intensity,
                                    USHORT left_intensity, USHORT right_intensity)
{
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS mouse_haptics_stop(struct unix_device *iface)
{
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS mouse_physical_device_control(struct unix_device *iface, USAGE control)
{
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS mouse_physical_device_set_gain(struct unix_device *iface, BYTE percent)
{
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS mouse_physical_effect_control(struct unix_device *iface, BYTE index,
                                              USAGE control, BYTE iterations)
{
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS mouse_physical_effect_update(struct unix_device *iface, BYTE index,
                                             struct effect_params *params)
{
    return STATUS_NOT_SUPPORTED;
}

static const struct hid_device_vtbl mouse_vtbl =
{
    mouse_destroy,
    mouse_start,
    mouse_stop,
    mouse_haptics_start,
    mouse_haptics_stop,
    mouse_physical_device_control,
    mouse_physical_device_set_gain,
    mouse_physical_effect_control,
    mouse_physical_effect_update,
};

static const struct device_desc mouse_device_desc =
{
    .vid = 0x845e,
    .pid = 0x0001,
    .interface = -1,
    .bus_id = -1,
    .parent = {'/','b','u','s','/','w','i','n','e',0},
    .index = 0,
    .manufacturer = {'T','h','e',' ','W','i','n','e',' ','P','r','o','j','e','c','t',0},
    .product = {'W','i','n','e',' ','H','I','D',' ','m','o','u','s','e',0},
    .serialnumber = {'0','0','0','0',0},
};

struct gamepad_effect
{
    BOOL running;
    ULONGLONG start_ms;
    ULONGLONG end_ms;
};

struct gamepad_device
{
    struct unix_device unix_device;
    unsigned int slot;
    BOOL physical;
    BOOL actuators_off;
    BOOL paused;
    BYTE gain;
    unsigned int sent;
    struct gamepad_effect effects[128];
};

static inline struct gamepad_device *gamepad_from_unix_device(struct unix_device *iface)
{
    return CONTAINING_RECORD(iface, struct gamepad_device, unix_device);
}

static void gamepad_destroy(struct unix_device *iface)
{
}

static NTSTATUS gamepad_start(struct unix_device *iface)
{
    return STATUS_SUCCESS;
}

static NTSTATUS gamepad_rumble(struct gamepad_device *impl, UINT duration_ms, USHORT low, USHORT high)
{
    int (*rumble)(unsigned int, unsigned int, unsigned short, unsigned short);

    rumble = (int (*)(unsigned int, unsigned int, unsigned short, unsigned short))dlsym(RTLD_DEFAULT, "igamecx_ios_rumble_pad");
    if (!rumble || !rumble(impl->slot, duration_ms, low, high)) return STATUS_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

static void gamepad_stop(struct unix_device *iface)
{
    struct gamepad_device *impl = gamepad_from_unix_device(iface);

    if (impl->sent) gamepad_rumble(impl, 0, 0, 0);
    impl->sent = 0;
}

static NTSTATUS gamepad_haptics_start(struct unix_device *iface, UINT duration_ms,
                                      USHORT rumble_intensity, USHORT buzz_intensity,
                                      USHORT left_intensity, USHORT right_intensity)
{
    return gamepad_rumble(gamepad_from_unix_device(iface), duration_ms,
                          max(rumble_intensity, left_intensity), max(buzz_intensity, right_intensity));
}

static NTSTATUS gamepad_haptics_stop(struct unix_device *iface)
{
    return gamepad_rumble(gamepad_from_unix_device(iface), 0, 0, 0);
}

static ULONGLONG gamepad_now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (ULONGLONG)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static unsigned int gamepad_effect_strength(const struct effect_params *params)
{
    unsigned int level;

    switch (params->effect_type)
    {
    case PID_USAGE_ET_SINE:
    case PID_USAGE_ET_SQUARE:
    case PID_USAGE_ET_TRIANGLE:
    case PID_USAGE_ET_SAWTOOTH_UP:
    case PID_USAGE_ET_SAWTOOTH_DOWN:
        level = abs((int)(INT16)params->periodic.magnitude);
        break;
    case PID_USAGE_ET_CONSTANT_FORCE:
        level = abs(params->constant_force.magnitude);
        break;
    case PID_USAGE_ET_RAMP:
        level = max(abs(params->ramp_force.ramp_start), abs(params->ramp_force.ramp_end));
        break;
    default:
        return 0;
    }
    level = min(level, 0x7fff) * 2;
    return level * min(params->gain_percent, 100) / 100;
}

static void gamepad_update_effects(struct gamepad_device *impl)
{
    struct hid_physical *physical = &impl->unix_device.hid_physical;
    ULONGLONG now = gamepad_now_ms();
    unsigned int i, level = 0;

    for (i = 0; i < ARRAY_SIZE(impl->effects); i++)
    {
        struct gamepad_effect *effect = impl->effects + i;

        if (!effect->running) continue;
        if (effect->end_ms <= now) effect->running = FALSE;
        else if (effect->start_ms <= now) level = max(level, gamepad_effect_strength(physical->effect_params + i));
    }
    level = level * impl->gain / 100;
    if (impl->actuators_off || impl->paused) level = 0;
    if (level == impl->sent) return;
    impl->sent = level;
    gamepad_rumble(impl, 0, level, level);
}

static void gamepad_stop_effects(struct gamepad_device *impl)
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(impl->effects); i++) impl->effects[i].running = FALSE;
}

static NTSTATUS gamepad_physical_device_control(struct unix_device *iface, USAGE control)
{
    struct gamepad_device *impl = gamepad_from_unix_device(iface);

    if (!impl->physical) return STATUS_NOT_SUPPORTED;
    switch (control)
    {
    case PID_USAGE_DC_ENABLE_ACTUATORS: impl->actuators_off = FALSE; break;
    case PID_USAGE_DC_DISABLE_ACTUATORS: impl->actuators_off = TRUE; break;
    case PID_USAGE_DC_STOP_ALL_EFFECTS:
    case PID_USAGE_DC_DEVICE_RESET:
        gamepad_stop_effects(impl);
        impl->paused = FALSE;
        break;
    case PID_USAGE_DC_DEVICE_PAUSE: impl->paused = TRUE; break;
    case PID_USAGE_DC_DEVICE_CONTINUE: impl->paused = FALSE; break;
    default: return STATUS_NOT_SUPPORTED;
    }
    gamepad_update_effects(impl);
    return STATUS_SUCCESS;
}

static NTSTATUS gamepad_physical_device_set_gain(struct unix_device *iface, BYTE percent)
{
    struct gamepad_device *impl = gamepad_from_unix_device(iface);

    if (!impl->physical) return STATUS_NOT_SUPPORTED;
    impl->gain = min(percent, 100);
    gamepad_update_effects(impl);
    return STATUS_SUCCESS;
}

static NTSTATUS gamepad_physical_effect_control(struct unix_device *iface, BYTE index,
                                                USAGE control, BYTE iterations)
{
    struct gamepad_device *impl = gamepad_from_unix_device(iface);
    const struct effect_params *params;
    struct gamepad_effect *effect;

    if (!impl->physical) return STATUS_NOT_SUPPORTED;
    if (index >= ARRAY_SIZE(impl->effects)) return STATUS_INVALID_PARAMETER;
    effect = impl->effects + index;
    params = iface->hid_physical.effect_params + index;

    switch (control)
    {
    case PID_USAGE_OP_EFFECT_START_SOLO:
        gamepad_stop_effects(impl);
    case PID_USAGE_OP_EFFECT_START:
        effect->running = TRUE;
        effect->start_ms = gamepad_now_ms() + params->start_delay;
        if (params->duration == 0xffff || !params->duration || iterations == 0xff) effect->end_ms = ~(ULONGLONG)0;
        else effect->end_ms = effect->start_ms + (ULONGLONG)params->duration * max(iterations, 1);
        break;
    case PID_USAGE_OP_EFFECT_STOP:
        effect->running = FALSE;
        break;
    default:
        return STATUS_NOT_SUPPORTED;
    }
    gamepad_update_effects(impl);
    return STATUS_SUCCESS;
}

static NTSTATUS gamepad_physical_effect_update(struct unix_device *iface, BYTE index,
                                               struct effect_params *params)
{
    struct gamepad_device *impl = gamepad_from_unix_device(iface);

    if (!impl->physical) return STATUS_NOT_SUPPORTED;
    if (params->effect_type == PID_USAGE_UNDEFINED) return STATUS_SUCCESS;
    gamepad_update_effects(impl);
    return STATUS_SUCCESS;
}

static const struct hid_device_vtbl gamepad_vtbl =
{
    gamepad_destroy,
    gamepad_start,
    gamepad_stop,
    gamepad_haptics_start,
    gamepad_haptics_stop,
    gamepad_physical_device_control,
    gamepad_physical_device_set_gain,
    gamepad_physical_effect_control,
    gamepad_physical_effect_update,
};

static const struct device_desc gamepad_device_desc =
{
    .vid = 0x845e,
    .pid = 0x0003,
    .interface = -1,
    .bus_id = -1,
    .is_gamepad = TRUE,
    .manufacturer = {'T','h','e',' ','W','i','n','e',' ','P','r','o','j','e','c','t',0},
    .product = {'i','G','a','m','e','C','X',' ','v','i','r','t','u','a','l',' ','p','a','d',0},
    .serialnumber = {'0','0','0','0',0},
};

static NTSTATUS gamepad_device_create(void *args)
{
    static USAGE effects[] = {PID_USAGE_ET_SINE, PID_USAGE_ET_SQUARE, PID_USAGE_ET_TRIANGLE,
                              PID_USAGE_ET_SAWTOOTH_UP, PID_USAGE_ET_SAWTOOTH_DOWN,
                              PID_USAGE_ET_CONSTANT_FORCE, PID_USAGE_ET_RAMP};
    const USAGE_AND_PAGE device_usage = {.UsagePage = HID_USAGE_PAGE_GENERIC, .Usage = HID_USAGE_GENERIC_GAMEPAD};
    struct device_create_params *params = args;
    unsigned int slot = params->desc.index;
    struct gamepad_device *impl;
    struct unix_device *iface;

    if (slot >= IGX_PAD_COUNT) return STATUS_INVALID_PARAMETER;
    if (!(iface = hid_device_create(&gamepad_vtbl, sizeof(struct gamepad_device))))
        return STATUS_NO_MEMORY;
    impl = gamepad_from_unix_device(iface);
    impl->slot = slot;
    impl->gain = 100;
    impl->physical = !params->desc.is_gamepad;
    if (!hid_device_begin_report_descriptor(iface, &device_usage))
        return STATUS_NO_MEMORY;
    if (!hid_device_add_gamepad(iface))
        return STATUS_NO_MEMORY;
    if (!hid_device_add_haptics(iface))
        return STATUS_NO_MEMORY;
    if (impl->physical && !hid_device_add_physical(iface, effects, ARRAY_SIZE(effects), 2))
        return STATUS_NO_MEMORY;
    if (!hid_device_end_report_descriptor(iface))
        return STATUS_NO_MEMORY;

    params->desc = gamepad_device_desc;
    params->desc.is_gamepad = !impl->physical;
    params->desc.index = slot;
    params->desc.serialnumber[3] = '0' + slot;
    params->device = (UINT_PTR)iface;
    return STATUS_SUCCESS;
}

static NTSTATUS mouse_device_create(void *args)
{
    const USAGE_AND_PAGE device_usage = {.UsagePage = HID_USAGE_PAGE_GENERIC, .Usage = HID_USAGE_GENERIC_MOUSE};
    struct device_create_params *params = args;
    struct unix_device *iface;

    if (!(iface = hid_device_create(&mouse_vtbl, sizeof(struct mouse_device))))
        return STATUS_NO_MEMORY;
    if (!hid_device_begin_report_descriptor(iface, &device_usage))
        return STATUS_NO_MEMORY;
    if (!hid_device_add_buttons(iface, HID_USAGE_PAGE_BUTTON, 1, 3))
        return STATUS_NO_MEMORY;
    if (!hid_device_end_report_descriptor(iface))
        return STATUS_NO_MEMORY;

    params->desc = mouse_device_desc;
    params->device = (UINT_PTR)iface;
    return STATUS_SUCCESS;
}

struct keyboard_device
{
    struct unix_device unix_device;
};

static void keyboard_destroy(struct unix_device *iface)
{
}

static NTSTATUS keyboard_start(struct unix_device *iface)
{
    return STATUS_SUCCESS;
}

static void keyboard_stop(struct unix_device *iface)
{
}

static NTSTATUS keyboard_haptics_start(struct unix_device *iface, UINT duration,
                                       USHORT rumble_intensity, USHORT buzz_intensity,
                                       USHORT left_intensity, USHORT right_intensity)
{
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS keyboard_haptics_stop(struct unix_device *iface)
{
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS keyboard_physical_device_control(struct unix_device *iface, USAGE control)
{
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS keyboard_physical_device_set_gain(struct unix_device *iface, BYTE percent)
{
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS keyboard_physical_effect_control(struct unix_device *iface, BYTE index,
                                                 USAGE control, BYTE iterations)
{
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS keyboard_physical_effect_update(struct unix_device *iface, BYTE index,
                                                struct effect_params *params)
{
    return STATUS_NOT_SUPPORTED;
}

static const struct hid_device_vtbl keyboard_vtbl =
{
    keyboard_destroy,
    keyboard_start,
    keyboard_stop,
    keyboard_haptics_start,
    keyboard_haptics_stop,
    keyboard_physical_device_control,
    keyboard_physical_device_set_gain,
    keyboard_physical_effect_control,
    keyboard_physical_effect_update,
};

static const struct device_desc keyboard_device_desc =
{
    .vid = 0x845e,
    .pid = 0x0002,
    .interface = -1,
    .bus_id = -1,
    .parent = {'/','b','u','s','/','w','i','n','e',0},
    .index = 1,
    .manufacturer = {'T','h','e',' ','W','i','n','e',' ','P','r','o','j','e','c','t',0},
    .product = {'W','i','n','e',' ','H','I','D',' ','k','e','y','b','o','a','r','d',0},
    .serialnumber = {'0','0','0','0',0},
};

static NTSTATUS keyboard_device_create(void *args)
{
    const USAGE_AND_PAGE device_usage = {.UsagePage = HID_USAGE_PAGE_GENERIC, .Usage = HID_USAGE_GENERIC_KEYBOARD};
    struct device_create_params *params = args;
    struct unix_device *iface;

    if (!(iface = hid_device_create(&keyboard_vtbl, sizeof(struct keyboard_device))))
        return STATUS_NO_MEMORY;
    if (!hid_device_begin_report_descriptor(iface, &device_usage))
        return STATUS_NO_MEMORY;
    if (!hid_device_add_buttons(iface, HID_USAGE_PAGE_KEYBOARD, 0, 101))
        return STATUS_NO_MEMORY;
    if (!hid_device_end_report_descriptor(iface))
        return STATUS_NO_MEMORY;

    params->desc = keyboard_device_desc;
    params->device = (UINT_PTR)iface;
    return STATUS_SUCCESS;
}

void *raw_device_create(const struct raw_device_vtbl *vtbl, SIZE_T size)
{
    struct unix_device *iface;

    if (!(iface = calloc(1, size))) return NULL;
    iface->vtbl = vtbl;
    iface->ref = 1;

    return iface;
}

static void unix_device_decref(struct unix_device *iface)
{
    if (!InterlockedDecrement(&iface->ref))
    {
        iface->vtbl->destroy(iface);
        free(iface);
    }
}

static ULONG unix_device_incref(struct unix_device *iface)
{
    return InterlockedIncrement(&iface->ref);
}

static NTSTATUS unix_device_remove(void *args)
{
    struct device_remove_params *params = args;
    struct unix_device *iface = (struct unix_device *)(UINT_PTR)params->device;
    iface->vtbl->stop(iface);
    unix_device_decref(iface);
    return STATUS_SUCCESS;
}

static NTSTATUS unix_device_start(void *args)
{
    struct device_start_params *params = args;
    struct unix_device *iface = (struct unix_device *)(UINT_PTR)params->device;
    return iface->vtbl->start(iface);
}

static NTSTATUS unix_device_get_report_descriptor(void *args)
{
    struct device_descriptor_params *params = args;
    struct unix_device *iface = (struct unix_device *)(UINT_PTR)params->device;
    return iface->vtbl->get_report_descriptor(iface, params->buffer, params->length, params->out_length);
}

static NTSTATUS unix_device_set_output_report(void *args)
{
    struct device_report_params *params = args;
    struct unix_device *iface = (struct unix_device *)(UINT_PTR)params->device;
    iface->vtbl->set_output_report(iface, params->packet, params->io);
    return STATUS_SUCCESS;
}

static NTSTATUS unix_device_get_feature_report(void *args)
{
    struct device_report_params *params = args;
    struct unix_device *iface = (struct unix_device *)(UINT_PTR)params->device;
    iface->vtbl->get_feature_report(iface, params->packet, params->io);
    return STATUS_SUCCESS;
}

static NTSTATUS unix_device_set_feature_report(void *args)
{
    struct device_report_params *params = args;
    struct unix_device *iface = (struct unix_device *)(UINT_PTR)params->device;
    iface->vtbl->set_feature_report(iface, params->packet, params->io);
    return STATUS_SUCCESS;
}


static struct igamecx_pad_state *igx_pad_shm;
static UINT32 igx_pad_last_seq[IGX_PAD_COUNT];
static int igx_pad_attach_failed;

static void igx_pad_shm_attach(void)
{
    void *p;

    if (igx_pad_shm || igx_pad_attach_failed) return;
    p = igamecx_shared_map_impl(IGX_PAD_SHM_NAME, IGX_PAD_SHM_LEAF,
                               IGX_PAD_SHM_SIZE, NULL);

    if (p == MAP_FAILED || !p)
    {
        igx_pad_attach_failed = 1;
        ERR( "iGameCX virtual pad: could not map the pad state -- the device is "
             "created but WILL NEVER REPORT. This is a failure, not a quiet default.\n" );
        return;
    }
    igx_pad_shm = p;
}

static void igx_pad_apply( struct unix_device *iface, const struct igamecx_pad_state *st )
{
    unsigned i;

    hid_device_set_abs_axis( iface, 0, st->lx );
    hid_device_set_abs_axis( iface, 1, st->ly );
    hid_device_set_abs_axis( iface, 2, st->rx );
    hid_device_set_abs_axis( iface, 3, st->ry );
    hid_device_set_abs_axis( iface, 4, st->lt );
    hid_device_set_abs_axis( iface, 5, st->rt );

    hid_device_set_hatswitch_x( iface, 0, st->hat_x );
    hid_device_set_hatswitch_y( iface, 0, st->hat_y );

    for (i = 0; i < 14; i++)
        hid_device_set_button( iface, i, (st->buttons >> i) & 1 );
    for (i = 0; i < 8; i++)
        hid_device_set_button( iface, 14 + i, (st->vendor_buttons >> i) & 1 );
}

static BOOL gamepad_wants_dinput(void)
{
    static int forced = -1;

    if (forced < 0)
    {
        const char *api = getenv("IGAMECX_PAD_API");
        forced = api && !strcmp(api, "dinput");
    }
    if (forced) return TRUE;
    igx_pad_shm_attach();
    return igx_pad_shm && igx_pad_shm->magic == IGX_PAD_SHM_MAGIC && igx_pad_shm->dinput;
}

static NTSTATUS gamepad_poll_state(void *args)
{
    struct gamepad_poll_params *params = args;
    struct unix_device *iface = (struct unix_device *)(UINT_PTR)params->device;
    const struct igamecx_pad_state *shared;
    struct igamecx_pad_state snapshot;
    unsigned int slot = params->slot;
    UINT32 seq;

    params->changed = 0;
    params->report_len = 0;
    params->connected = !slot;
    params->dinput = gamepad_wants_dinput();

    if (slot >= IGX_PAD_COUNT) return STATUS_INVALID_PARAMETER;
    if (iface && gamepad_from_unix_device(iface)->physical) gamepad_update_effects(gamepad_from_unix_device(iface));

    igx_pad_shm_attach();
    if (!igx_pad_shm) return STATUS_DEVICE_NOT_READY;
    shared = igx_pad_shm + slot;

    if (shared->magic != IGX_PAD_SHM_MAGIC) return STATUS_SUCCESS;
    if (shared->version != IGX_PAD_SHM_VERSION || shared->size != sizeof(*shared))
    {
        static int warned;
        if (!warned)
        {
            warned = 1;
            ERR( "iGameCX virtual pad: shared state layout mismatch -- writer says "
                 "version %u size %u, this build expects version %u size %u. REFUSING to "
                 "read it; a guess here shows up as the wrong axis moving.\n",
                 (unsigned)shared->version, (unsigned)shared->size,
                 (unsigned)IGX_PAD_SHM_VERSION, (unsigned)sizeof(*shared) );
        }
        return STATUS_REVISION_MISMATCH;
    }
    if (slot) params->connected = shared->connected != 0;
    if (!iface) return STATUS_SUCCESS;

    seq = shared->seq;
    if (seq == igx_pad_last_seq[slot]) return STATUS_SUCCESS;

    memcpy( &snapshot, (const void *)shared, sizeof(snapshot) );
    if (shared->seq != seq) return STATUS_SUCCESS;

    if (!iface->hid_device_state.report_buf || !iface->hid_device_state.report_len)
    {
        static int said;
        if (!said)
        {
            said = 1;
            ERR( "iGameCX virtual pad: refusing to apply a snapshot -- iface %p has "
                 "report_buf %p report_len %u. The device is not the one the feed "
                 "thread thinks it is, or it has been torn down.\n",
                 iface, iface->hid_device_state.report_buf,
                 (unsigned)iface->hid_device_state.report_len );
        }
        return STATUS_DEVICE_NOT_READY;
    }

    igx_pad_last_seq[slot] = seq;
    igx_pad_apply( iface, &snapshot );

    if (iface->hid_device_state.report_len > sizeof(params->report))
    {
        ERR( "iGameCX virtual pad: report_len %u exceeds the %u-byte transfer buffer\n",
             (unsigned)iface->hid_device_state.report_len, (unsigned)sizeof(params->report) );
        return STATUS_BUFFER_TOO_SMALL;
    }

    memcpy( params->report, iface->hid_device_state.report_buf,
            iface->hid_device_state.report_len );
    params->report_len = iface->hid_device_state.report_len;
    params->changed = 1;
    return STATUS_SUCCESS;
}

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    sdl_bus_init,
    sdl_bus_wait,
    sdl_bus_stop,
    udev_bus_init,
    udev_bus_wait,
    udev_bus_stop,
    iohid_bus_init,
    iohid_bus_wait,
    iohid_bus_stop,
    mouse_device_create,
    keyboard_device_create,
    gamepad_device_create,
    gamepad_poll_state,
    unix_device_remove,
    unix_device_start,
    unix_device_get_report_descriptor,
    unix_device_set_output_report,
    unix_device_get_feature_report,
    unix_device_set_feature_report,
};

C_ASSERT(ARRAYSIZE(__wine_unix_call_funcs) == unix_funcs_count);

void bus_event_cleanup(struct bus_event *event)
{
    struct unix_device *iface = (struct unix_device *)(UINT_PTR)event->device;
    if (event->type == BUS_EVENT_TYPE_NONE) return;
    unix_device_decref(iface);
}

struct bus_event_entry
{
    struct list entry;
    struct bus_event event;
};

void bus_event_queue_destroy(struct list *queue)
{
    struct bus_event_entry *entry, *next;

    LIST_FOR_EACH_ENTRY_SAFE(entry, next, queue, struct bus_event_entry, entry)
    {
        bus_event_cleanup(&entry->event);
        list_remove(&entry->entry);
        free(entry);
    }
}

BOOL bus_event_queue_device_removed(struct list *queue, struct unix_device *device)
{
    ULONG size = sizeof(struct bus_event_entry);
    struct bus_event_entry *entry = malloc(size);
    if (!entry) return FALSE;

    if (unix_device_incref(device) == 1) /* being destroyed */
    {
        free(entry);
        return FALSE;
    }

    entry->event.type = BUS_EVENT_TYPE_DEVICE_REMOVED;
    entry->event.device = (UINT_PTR)device;
    list_add_tail(queue, &entry->entry);

    return TRUE;
}

BOOL bus_event_queue_device_created(struct list *queue, struct unix_device *device, struct device_desc *desc)
{
    ULONG size = sizeof(struct bus_event_entry);
    struct bus_event_entry *entry = malloc(size);
    if (!entry) return FALSE;

    if (unix_device_incref(device) == 1) /* being destroyed */
    {
        free(entry);
        return FALSE;
    }

    entry->event.type = BUS_EVENT_TYPE_DEVICE_CREATED;
    entry->event.device = (UINT_PTR)device;
    entry->event.device_created.desc = *desc;
    list_add_tail(queue, &entry->entry);

    return TRUE;
}

BOOL bus_event_queue_input_report(struct list *queue, struct unix_device *device, BYTE *report, USHORT length)
{
    ULONG size = offsetof(struct bus_event_entry, event.input_report.buffer[length]);
    struct bus_event_entry *entry = malloc(size);
    if (!entry) return FALSE;

    if (unix_device_incref(device) == 1) /* being destroyed */
    {
        free(entry);
        return FALSE;
    }

    entry->event.type = BUS_EVENT_TYPE_INPUT_REPORT;
    entry->event.device = (UINT_PTR)device;
    entry->event.input_report.length = length;
    memcpy(entry->event.input_report.buffer, report, length);
    list_add_tail(queue, &entry->entry);

    return TRUE;
}

BOOL bus_event_queue_pop(struct list *queue, struct bus_event *event)
{
    struct list *head = list_head(queue);
    struct bus_event_entry *entry;
    ULONG size;

    if (!head) return FALSE;

    entry = LIST_ENTRY(head, struct bus_event_entry, entry);
    list_remove(&entry->entry);

    if (entry->event.type != BUS_EVENT_TYPE_INPUT_REPORT) size = sizeof(entry->event);
    else size = offsetof(struct bus_event, input_report.buffer[entry->event.input_report.length]);

    memcpy(event, &entry->event, size);
    free(entry);

    return TRUE;
}
