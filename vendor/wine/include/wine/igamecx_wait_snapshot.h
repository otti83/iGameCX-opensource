#ifndef __WINE_IGAMECX_WAIT_SNAPSHOT_H
#define __WINE_IGAMECX_WAIT_SNAPSHOT_H
#include <stdint.h>

#define IGX_WAIT_MAGIC UINT64_C(0x4947585741495401)
enum igx_wait_api { IGX_WAIT_SINGLE = 1, IGX_WAIT_MULTIPLE, IGX_WAIT_COMPLETION,
                    IGX_WAIT_COMPLETION_EX, IGX_WAIT_ADDRESS };
struct igx_wait_snapshot
{
    uint64_t magic, host_pid, main_tid;
    uint64_t generation, call_id, value;
};
struct igx_wait_scope
{
    uint64_t previous_value, previous_call, value, call_id;
};
_Static_assert(sizeof(struct igx_wait_snapshot) == 48, "wait snapshot ABI");
_Static_assert(__atomic_always_lock_free(8, 0), "snapshot needs lock-free 64-bit atomics");

static inline void igx_wait_publish(struct igx_wait_snapshot *s, uint64_t call, uint64_t value)
{
    uint64_t generation = __atomic_load_n(&s->generation, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s->generation, generation + 1, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s->call_id, call, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s->value, value, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s->generation, generation + 2, __ATOMIC_SEQ_CST);
}

static inline int igx_wait_read(const struct igx_wait_snapshot *s, uint64_t *generation,
                                uint64_t *call, uint64_t *value)
{
    unsigned int attempt;
    for (attempt = 0; attempt < 16; ++attempt)
    {
        uint64_t before = __atomic_load_n(&s->generation, __ATOMIC_SEQ_CST);
        uint64_t c, v, after;
        if (before & 1) continue;
        c = __atomic_load_n(&s->call_id, __ATOMIC_SEQ_CST);
        v = __atomic_load_n(&s->value, __ATOMIC_SEQ_CST);
        after = __atomic_load_n(&s->generation, __ATOMIC_SEQ_CST);
        if (before != after) continue;
        *generation = after;
        *call = c;
        *value = v;
        return 1;
    }
    return 0;
}
#endif
