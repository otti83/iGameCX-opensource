/*
 * Copyright (C) 2026 iGameCX contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef __WINE_SERVER_SHARED_SURFACE_H
#define __WINE_SERVER_SHARED_SURFACE_H

#include <stdint.h>

struct process;
struct thread;
extern void init_shared_surface_broker(void);
extern uint64_t shared_surface_broker_id(void);

extern unsigned int shared_surface_receive_create_right( uint64_t lease, int audit_pid,
                                                          uint32_t right );
extern unsigned int shared_surface_checkout_open_right( uint64_t lease, int audit_pid,
                                                         uint32_t *right );
extern unsigned int shared_surface_report_open_delivery( uint64_t lease, int audit_pid,
                                                          int delivered );
extern void shared_surface_process_exit( struct process *process );
extern void shared_surface_thread_exit( struct thread *thread );

#endif
