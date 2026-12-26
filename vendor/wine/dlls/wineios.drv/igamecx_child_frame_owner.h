#ifndef __IGAMECX_CHILD_FRAME_OWNER_H
#define __IGAMECX_CHILD_FRAME_OWNER_H

#include <stddef.h>
#include <stdint.h>

enum igx_cf_owner_result
{
    IGX_CF_OWNER_UNCHANGED,
    IGX_CF_OWNER_ACCEPTED,
    IGX_CF_OWNER_CLAIMED,
    IGX_CF_OWNER_REFUSED_DRAWABLE,
    IGX_CF_OWNER_REFUSED_THREAD,
    IGX_CF_OWNER_UNRELATED_DESTROY,
    IGX_CF_OWNER_ENDED_OWNER,
    IGX_CF_OWNER_ENDED_UNSELECTED,
    IGX_CF_OWNER_EVICTED_OWNER,
    IGX_CF_OWNER_TERMINAL,
};

struct igx_cf_owner_state
{
    const void *drawable;
    uint32_t thread_id;
    unsigned int terminal;
};

static inline enum igx_cf_owner_result igx_cf_owner_capture(
    const struct igx_cf_owner_state *state, const void *drawable, uint32_t thread_id)
{
    if (state->terminal) return IGX_CF_OWNER_TERMINAL;
    if (!state->drawable) return IGX_CF_OWNER_ACCEPTED;
    if (state->drawable != drawable) return IGX_CF_OWNER_REFUSED_DRAWABLE;
    if (state->thread_id != thread_id) return IGX_CF_OWNER_REFUSED_THREAD;
    return IGX_CF_OWNER_ACCEPTED;
}

static inline enum igx_cf_owner_result igx_cf_owner_commit(
    struct igx_cf_owner_state *state, const void *drawable, uint32_t thread_id,
    int swap_succeeded)
{
    if (!swap_succeeded) return IGX_CF_OWNER_UNCHANGED;
    if (state->terminal) return IGX_CF_OWNER_TERMINAL;
    if (!state->drawable)
    {
        state->drawable = drawable;
        state->thread_id = thread_id;
        return IGX_CF_OWNER_CLAIMED;
    }
    if (state->drawable != drawable) return IGX_CF_OWNER_REFUSED_DRAWABLE;
    if (state->thread_id != thread_id) return IGX_CF_OWNER_REFUSED_THREAD;
    return IGX_CF_OWNER_ACCEPTED;
}

static inline enum igx_cf_owner_result igx_cf_owner_destroy(
    struct igx_cf_owner_state *state, const void *drawable)
{
    int selected;

    if (state->terminal) return IGX_CF_OWNER_TERMINAL;
    if (state->drawable && state->drawable != drawable)
        return IGX_CF_OWNER_UNRELATED_DESTROY;
    selected = state->drawable == drawable;
    state->drawable = NULL;
    state->thread_id = 0;
    state->terminal = 1;
    return selected ? IGX_CF_OWNER_ENDED_OWNER : IGX_CF_OWNER_ENDED_UNSELECTED;
}

static inline enum igx_cf_owner_result igx_cf_owner_evict(
    struct igx_cf_owner_state *state, const void *drawable)
{
    if (state->terminal) return IGX_CF_OWNER_TERMINAL;
    if (state->drawable != drawable) return IGX_CF_OWNER_UNCHANGED;
    state->drawable = NULL;
    state->thread_id = 0;
    state->terminal = 1;
    return IGX_CF_OWNER_EVICTED_OWNER;
}

#endif
