#ifndef IGAMECX_PAD_SHM_H
#define IGAMECX_PAD_SHM_H

#include <stdint.h>

#define IGX_PAD_SHM_NAME    "/com.igamecx.padstate"
#define IGX_PAD_SHM_LEAF    "igamecx-padstate"
#define IGX_PAD_SHM_MAGIC   0x69475850u
#define IGX_PAD_SHM_VERSION 2u
#define IGX_PAD_COUNT       4
#define IGX_PAD_SHM_SIZE    (IGX_PAD_COUNT * sizeof(struct igamecx_pad_state))

struct igamecx_pad_state
{
    volatile uint32_t magic;
    volatile uint32_t version;
    volatile uint32_t size;
    volatile uint32_t seq;

    volatile int32_t  lx, ly;
    volatile int32_t  rx, ry;
    volatile int32_t  lt, rt;
    volatile int32_t  hat_x, hat_y;

    volatile uint32_t buttons;
    volatile uint32_t vendor_buttons;

    volatile uint32_t writer_pid;
    volatile uint32_t connected;
    volatile uint32_t dinput;
    volatile uint32_t reserved[6];
};

#define IGX_PAD_BTN_A      0
#define IGX_PAD_BTN_B      1
#define IGX_PAD_BTN_X      2
#define IGX_PAD_BTN_Y      3
#define IGX_PAD_BTN_LB     4
#define IGX_PAD_BTN_RB     5
#define IGX_PAD_BTN_BACK   6
#define IGX_PAD_BTN_START  7
#define IGX_PAD_BTN_LS     8
#define IGX_PAD_BTN_RS     9

#endif
