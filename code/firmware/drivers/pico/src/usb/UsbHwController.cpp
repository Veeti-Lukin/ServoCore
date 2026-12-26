#include "drivers/usb/internal/UsbHwController.h"

#include <hardware/address_mapped.h>
#include <hardware/gpio.h>
#include <hardware/regs/usb.h>
#include <hardware/resets.h>
#include <hardware/structs/usb.h>
#include <hardware/structs/usb_dpram.h>

#include <cstring>

#include "assert/assert.h"

namespace drivers::usb {

namespace {

// Writing a register through these sets / clears only the bits that are 1 in the value. The SDK does not define them
// for USB; its own low-level example does it the same way.
#define USB_HW_SET   (reinterpret_cast<usb_hw_t*>(hw_set_alias_untyped(usb_hw)))
#define USB_HW_CLEAR (reinterpret_cast<usb_hw_t*>(hw_clear_alias_untyped(usb_hw)))

uint8_t* dpramBase() { return reinterpret_cast<uint8_t*>(usb_dpram); }

bool isValidVbusDetectPin(uint8_t pin) { return pin % 3 == 1; }

}  // namespace

/// ------------------------------ Start-up ------------------------------

UsbHwController::UsbHwController(std::optional<uint8_t> vbus_detect_pin) : vbus_detect_pin_(vbus_detect_pin) {
    ASSERT_WITH_MESSAGE(!vbus_detect_pin_.has_value() || isValidVbusDetectPin(*vbus_detect_pin_),
                        "VBUS sense must be on GPIO 1, 4, 7, ...");
}

void UsbHwController::reset() {
    reset_block_mask(RESETS_RESET_USBCTRL_BITS);
    unreset_block_mask_wait_blocking(RESETS_RESET_USBCTRL_BITS);

    memset(dpramBase(), 0, sizeof(*usb_dpram));

    // Connect the controller to the USB pins, and let software decide when to show up on the bus.
    usb_hw->muxing = USB_USB_MUXING_TO_PHY_BITS | USB_USB_MUXING_SOFTCON_BITS;
    setUpVbusDetection();
    // Device mode, because the HOST_NDEVICE bit stays 0.
    usb_hw->main_ctrl = USB_MAIN_CTRL_CONTROLLER_EN_BITS;
    // Report every packet on endpoint 0. The pull-up stays off until announceToHost().
    usb_hw->sie_ctrl  = USB_SIE_CTRL_EP0_INT_1BUF_BITS;
}

void UsbHwController::announceToHost() {
    usb_hw->inte = USB_INTS_BUFF_STATUS_BITS | USB_INTS_BUS_RESET_BITS | USB_INTS_SETUP_REQ_BITS |
                   USB_INTS_DEV_SUSPEND_BITS | USB_INTS_DEV_RESUME_FROM_HOST_BITS;
    if (vbus_detect_pin_.has_value()) {
        // Without the pin a pulled cable cannot be told apart from a suspended bus.
        usb_hw->inte |= USB_INTS_DEV_CONN_DIS_BITS;
    }

    // A device says "I'm plugged in" with a pull-up resistor on D+. It may do so only while VBUS is present: with a
    // VBUS pin the controller takes care of that.
    USB_HW_SET->sie_ctrl = USB_SIE_CTRL_PULLUP_EN_BITS;
}

void UsbHwController::setAddress(uint8_t address) { usb_hw->dev_addr_ctrl = address; }

/// ------------------------------ Endpoints ------------------------------

UsbHwEndpoint UsbHwController::enableEndpoint(uint8_t address, uint8_t transfer_type) {
    const uint8_t number = address & 0x0F;
    const bool    is_in  = (address & K_ENDPOINT_DIRECTION_IN) != 0;
    ASSERT_WITH_MESSAGE(number != 0, "Endpoint 0 is always enabled: use controlEndpoint()");

    // The controller's memory has room for one packet per direction of all 15 endpoints, so each has a fixed place.
    static_assert(15 * 2 * K_MAX_PACKET_SIZE <= sizeof(usb_dpram->epx_data));
    uint8_t* const buffer  = usb_dpram->epx_data + ((number - 1) * 2 + (is_in ? 0 : 1)) * K_MAX_PACKET_SIZE;

    const uint32_t control = EP_CTRL_ENABLE_BITS | EP_CTRL_INTERRUPT_PER_BUFFER |
                             (static_cast<uint32_t>(transfer_type) << EP_CTRL_BUFFER_TYPE_LSB) |
                             static_cast<uint32_t>(buffer - dpramBase());

    // The control registers start at endpoint 1, the buffer controls at endpoint 0.
    if (is_in) {
        usb_dpram->ep_ctrl[number - 1].in = control;
        return {&usb_dpram->ep_buf_ctrl[number].in, buffer};
    }
    usb_dpram->ep_ctrl[number - 1].out = control;
    return {&usb_dpram->ep_buf_ctrl[number].out, buffer};
}

// Endpoint 0 has one fixed buffer, used for both directions.
UsbHwEndpoint UsbHwController::controlEndpoint(uint8_t direction) {
    auto& buffer_control = usb_dpram->ep_buf_ctrl[0];
    return {direction == K_ENDPOINT_DIRECTION_IN ? &buffer_control.in : &buffer_control.out, usb_dpram->ep0_buf_a};
}

/// ------------------------------ Events ------------------------------

UsbEvents UsbHwController::takeEvents() {
    const uint32_t status = usb_hw->ints;
    UsbEvents      events;

    if (status & USB_INTS_DEV_CONN_DIS_BITS) {
        // VBUS appeared or was lost; when lost, the controller has already released the pull-up.
        USB_HW_CLEAR->sie_status = USB_SIE_STATUS_CONNECTED_BITS;
        events.vbus_lost         = (usb_hw->sie_status & USB_SIE_STATUS_VBUS_DETECTED_BITS) == 0;
    }
    if (status & USB_INTS_BUS_RESET_BITS) {
        USB_HW_CLEAR->sie_status = USB_SIE_STATUS_BUS_RESET_BITS;
        events.bus_reset         = true;
    }
    if (status & USB_INTS_DEV_SUSPEND_BITS) {
        USB_HW_CLEAR->sie_status = USB_SIE_STATUS_SUSPENDED_BITS;
        events.suspended         = true;
    }
    if (status & USB_INTS_DEV_RESUME_FROM_HOST_BITS) {
        USB_HW_CLEAR->sie_status = USB_SIE_STATUS_RESUME_BITS;
        events.resumed           = true;
    }
    if (status & USB_INTS_BUFF_STATUS_BITS) {
        events.finished_packets  = usb_hw->buf_status;
        USB_HW_CLEAR->buf_status = events.finished_packets;
    }
    // Cleared in takeRequest(), right before the request is read, so that a newer one raises a new interrupt.
    events.new_request = (status & USB_INTS_SETUP_REQ_BITS) != 0;
    return events;
}

SetupPacket UsbHwController::takeRequest() {
    USB_HW_CLEAR->sie_status = USB_SIE_STATUS_SETUP_REC_BITS;

    SetupPacket request;
    memcpy(&request, const_cast<const uint8_t*>(usb_dpram->setup_packet), sizeof(request));
    return request;
}

void UsbHwController::stallControlEndpoint() {
    // UsbHwEndpoint also writes these two registers. UsbControlEndpoint resets both endpoints for the next request.
    usb_dpram->ep_buf_ctrl[0].in  = USB_BUF_CTRL_STALL;
    usb_dpram->ep_buf_ctrl[0].out = USB_BUF_CTRL_STALL;
    // Endpoint 0 needs this as well. The controller clears it when the next request arrives.
    USB_HW_SET->ep_stall_arm      = USB_EP_STALL_ARM_EP0_IN_BITS | USB_EP_STALL_ARM_EP0_OUT_BITS;
}

/// ------------------------------ Helpers ------------------------------

void UsbHwController::setUpVbusDetection() {
    if (vbus_detect_pin_.has_value()) {
        // The controller reads the pin itself. The pull-down makes a missing divider read as "no VBUS".
        gpio_set_function(*vbus_detect_pin_, GPIO_FUNC_USB);
        gpio_pull_down(*vbus_detect_pin_);
        usb_hw->pwr = 0;
    } else {
        // Tell the controller that VBUS is always there.
        usb_hw->pwr = USB_USB_PWR_VBUS_DETECT_BITS | USB_USB_PWR_VBUS_DETECT_OVERRIDE_EN_BITS;
    }
}

}  // namespace drivers::usb
