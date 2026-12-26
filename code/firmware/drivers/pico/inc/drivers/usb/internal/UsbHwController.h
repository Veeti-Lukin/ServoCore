#ifndef USBHWCONTROLLER_H
#define USBHWCONTROLLER_H

#include <hardware/irq.h>

#include <cstdint>
#include <optional>

#include "drivers/usb/internal/UsbHwEndpoint.h"
#include "drivers/usb/internal/usb_protocol.h"

namespace drivers::usb {

/** @brief What happened on the bus since the last interrupt. Several things can happen at once. */
struct UsbEvents {
    bool vbus_lost    = false;  // the 5 V from the host is gone: a pulled cable; only noticed with a VBUS pin
    bool bus_reset    = false;  // the host starts over: forget the address and configuration
    bool suspended    = false;  // the host stopped all traffic on the bus
    bool resumed      = false;
    bool new_request  = false;  // read it with UsbHwController::takeRequest()

    /** @brief Whether the host collected the packet waiting on this IN endpoint. */
    [[nodiscard]] bool packetSent(uint8_t endpoint_number) const {
        return (finished_packets & (1u << (endpoint_number * 2))) != 0;
    }
    /** @brief Whether a packet arrived on this OUT endpoint. */
    [[nodiscard]] bool packetReceived(uint8_t endpoint_number) const {
        return (finished_packets & (1u << (endpoint_number * 2 + 1))) != 0;
    }

    uint32_t finished_packets = 0;  // as the controller reports it: two bits per endpoint, IN then OUT
};

/**
 * @brief The one USB controller of the RP2040 / RP2350: start-up, bus events, the address, and what is special about
 * endpoint 0. Internal to UsbDevice, which decides what to do and when.
 *
 * It also sets up the endpoints and hands them out. Each UsbHwEndpoint then moves its own packets.
 *
 * Known problem: an RP2040 plugged into a Raspberry Pi 4 or 400 can hang until the controller is reset, erratum E15 in
 * its datasheet. TinyUSB has a workaround. We do not: the final board has an RP2350, where TinyUSB says it is fixed.
 */
class UsbHwController {
public:
    static constexpr unsigned int K_NVIC_INTERRUPT_NUMBER = USBCTRL_IRQ;

    /** @param vbus_detect_pin See UsbDevice. */
    explicit UsbHwController(std::optional<uint8_t> vbus_detect_pin);

    /** @brief Reset the controller and start it in device mode. The host does not see it yet. */
    void reset();
    /** @brief Tell the host "I'm plugged in". Interrupts start right away, so do this last. */
    void announceToHost();
    void setAddress(uint8_t address);

    /**
     * @brief Enable an endpoint other than 0.
     * @param address       Endpoint number and direction, e.g. 0x82 for endpoint 2 IN.
     * @param transfer_type One of K_TRANSFER_TYPE_*.
     */
    UsbHwEndpoint enableEndpoint(uint8_t address, uint8_t transfer_type);
    /** @brief Endpoint 0 in one direction (K_ENDPOINT_DIRECTION_*). It is always enabled. */
    [[nodiscard]] UsbHwEndpoint controlEndpoint(uint8_t direction);

    /** @brief What happened since the last call. Call it once per interrupt. */
    [[nodiscard]] UsbEvents   takeEvents();
    /** @brief The request that UsbEvents::new_request announced. */
    [[nodiscard]] SetupPacket takeRequest();
    /** @brief Answer the current request with a STALL, which means "not supported". Lasts until the next request. */
    void                      stallControlEndpoint();

private:
    void setUpVbusDetection();

    std::optional<uint8_t> vbus_detect_pin_;
};

}  // namespace drivers::usb

#endif  // USBHWCONTROLLER_H
