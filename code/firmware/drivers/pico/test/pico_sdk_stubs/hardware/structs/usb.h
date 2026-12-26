#ifndef HARDWARE_STRUCTS_USB_H
#define HARDWARE_STRUCTS_USB_H
// HOST TEST STUB. Only the registers that the driver uses, so the offsets are not those of the chip.
#include "hardware/address_mapped.h"
#include "hardware/regs/usb.h"

typedef struct {
    io_rw_32 dev_addr_ctrl;
    io_rw_32 main_ctrl;
    io_rw_32 sie_ctrl;
    io_rw_32 sie_status;
    io_rw_32 buf_status;
    io_rw_32 abort;
    io_rw_32 abort_done;
    io_rw_32 ep_stall_arm;
    io_rw_32 muxing;
    io_rw_32 pwr;
    io_rw_32 inte;
    io_rw_32 ints;
} usb_hw_t;

extern usb_hw_t* const usb_hw;
#endif
