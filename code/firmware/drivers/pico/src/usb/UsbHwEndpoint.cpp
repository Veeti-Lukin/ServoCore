#include "drivers/usb/internal/UsbHwEndpoint.h"

#include <hardware/address_mapped.h>
#include <hardware/structs/usb.h>
#include <hardware/structs/usb_dpram.h>
#include <pico/platform.h>
#include <pico/time.h>

#include <cstring>

#include "assert/assert.h"
#include "drivers/usb/internal/usb_protocol.h"

namespace drivers::usb {

namespace {

/// Longer than one packet takes on the bus (about 50 us), so the controller must have let go of a buffer by then.
constexpr uint32_t K_TAKE_BUFFER_TIMEOUT_US = 100;

}  // namespace

void UsbHwEndpoint::send(std::span<const uint8_t> packet) {
    ASSERT_WITH_MESSAGE(packet.size() <= K_MAX_PACKET_SIZE, "IN packet larger than max packet size");
    if (!packet.empty()) {
        memcpy(buffer_, packet.data(), packet.size());
    }
    giveBufferToController(static_cast<uint32_t>(packet.size()) | USB_BUF_CTRL_FULL);
}

void UsbHwEndpoint::receive(uint16_t max_length) { giveBufferToController(max_length); }

std::span<const uint8_t> UsbHwEndpoint::receivedPacket() const {
    return {buffer_, *buffer_control_ & USB_BUF_CTRL_LEN_MASK};
}

// The controller keeps a waiting packet through a bus reset, and it must not reach the next session.
void UsbHwEndpoint::reset() {
    takeBufferFromController();
    *buffer_control_ = 0;
    hw_clear_bits(&usb_hw->buf_status, endpointBit());  // it may have finished just now
    next_packet_is_data1_ = false;
    busy_                 = false;
    halted_               = false;
}

void UsbHwEndpoint::restartAtData0() {
    const uint32_t old_control = takeBufferFromController();
    // halt() has already taken the buffer back, and by now a packet that had just finished is no longer busy.
    const bool still_waiting   = halted_ ? busy_ : (old_control & USB_BUF_CTRL_AVAIL) != 0;

    *buffer_control_           = old_control & ~(USB_BUF_CTRL_AVAIL | USB_BUF_CTRL_STALL);
    next_packet_is_data1_      = false;
    halted_                    = false;
    if (still_waiting) {
        // The packet is still waiting, so it becomes the DATA0 one.
        giveBufferToController(old_control & (USB_BUF_CTRL_LEN_MASK | USB_BUF_CTRL_FULL));
    }
}

void UsbHwEndpoint::halt() {
    takeBufferFromController();
    *buffer_control_ = *buffer_control_ | USB_BUF_CTRL_STALL;
    halted_          = true;
}

// AVAIL hands the buffer to the controller, so the length and flags must be there first. The controller runs on a
// slower clock and needs the delay to see the first write; 12 cycles is what TinyUSB uses.
void UsbHwEndpoint::giveBufferToController(uint32_t length_and_flags) {
    if (next_packet_is_data1_) {
        length_and_flags |= USB_BUF_CTRL_DATA1_PID;
    }
    next_packet_is_data1_ = !next_packet_is_data1_;
    busy_                 = true;

    *buffer_control_      = length_and_flags;
    busy_wait_at_least_cycles(12);
    *buffer_control_ = length_and_flags | USB_BUF_CTRL_AVAIL;
}

uint32_t UsbHwEndpoint::takeBufferFromController() {
    if ((*buffer_control_ & USB_BUF_CTRL_AVAIL) == 0) {
        return *buffer_control_;  // the controller does not have it
    }
    // Abort makes the controller finish what it is doing and then turn the host away. The oldest RP2040s (B0 and B1)
    // cannot do this, erratum E2, so there the packet can still go out while it is taken back.
    const bool can_abort = rp2040_chip_version() >= 2;
    if (can_abort) {
        hw_set_bits(&usb_hw->abort, endpointBit());
        const uint32_t started_at = time_us_32();
        while ((usb_hw->abort_done & endpointBit()) == 0 && time_us_32() - started_at < K_TAKE_BUFFER_TIMEOUT_US) {
        }
    }
    const uint32_t old_control = *buffer_control_;
    *buffer_control_           = old_control & ~USB_BUF_CTRL_AVAIL;
    if (can_abort) {
        hw_clear_bits(&usb_hw->abort, endpointBit());
        hw_clear_bits(&usb_hw->abort_done, endpointBit());
    }
    return old_control;
}

// The bits are in the same order as the buffer control registers: endpoint 0 IN, 0 OUT, 1 IN, 1 OUT, ...
uint32_t UsbHwEndpoint::endpointBit() const { return 1u << (buffer_control_ - &usb_dpram->ep_buf_ctrl[0].in); }

}  // namespace drivers::usb
