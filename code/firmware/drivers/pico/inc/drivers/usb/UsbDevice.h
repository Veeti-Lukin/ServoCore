#ifndef USBDEVICE_H
#define USBDEVICE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>

#include "drivers/usb/DeviceConfig.h"
#include "drivers/usb/UsbSerialPort.h"
#include "drivers/usb/internal/UsbControlEndpoint.h"
#include "drivers/usb/internal/UsbHwController.h"
#include "drivers/usb/internal/usb_descriptors.h"
#include "drivers/usb/internal/usb_protocol.h"

namespace drivers::usb {

/**
 * @brief A USB device with one or more serial ports.
 *
 * Usage:
 * @code
 *   drivers::usb::UsbSerialPort usb_protocol_port("ServoCore Protocol");
 *   drivers::usb::UsbSerialPort usb_debug_port("ServoCore Debug");
 *   drivers::usb::UsbDevice     usb_device(K_USB_CONFIG, {&usb_protocol_port, &usb_debug_port});
 *   // install usb_device.handleInterrupt() on UsbDevice::K_NVIC_INTERRUPT_NUMBER, then usb_device.init()
 * @endcode
 *
 * How USB works, as far as this driver needs it:
 *  - The host (the PC) starts everything. The device only prepares packets and waits until the host collects them.
 *  - An endpoint is one end of a numbered channel for packets. Directions are named from the host's side: IN is
 *    device -> host (our transmit), OUT is host -> device (our receive).
 *  - A packet holds at most 64 bytes. A shorter one, which may be empty, tells the receiver that the data ends there.
 *  - Endpoint 0 is for requests, such as "who are you?". There are standard requests that every device answers, and
 *    class requests, here those of a serial port. The other endpoints carry the ports' data.
 *  - An interface is a group of endpoints that does one job. A serial port is two of them, one for control and one for
 *    data.
 *
 * What happens when the cable is plugged in:
 *  1. The host notices the device by a pull-up resistor. The controller turns it on by itself, because init() has
 *     already told it to: UsbHwController::announceToHost().
 *  2. The host resets the bus, gives the device an address and reads its descriptors, tables that say what it is.
 *  3. The host configures the device, which makes the ports appear on the PC. Now they can receive.
 *  4. A program on the PC opens a port: UsbSerialPort::setOpen(). Now that port is connected and can also transmit.
 * The PC can suspend the bus, for example when it goes to sleep. Nothing moves until it resumes the bus.
 *
 * This class reacts to those events, answers the requests and tells the ports about their packets. Almost all of it
 * runs in the USB interrupt. The main loop masks that interrupt (InterruptGuard) while it uses anything the interrupt
 * also uses; only single volatile flags are read without that. Masking works on one core only, so call init() and use
 * the ports on the same core.
 */
class UsbDevice {
public:
    static constexpr unsigned int K_NVIC_INTERRUPT_NUMBER = UsbHwController::K_NVIC_INTERRUPT_NUMBER;

    /**
     * @param config          Identity, names and power.
     * @param ports           The ports, in interface order. Owned by the caller; must outlive the device. Add new
     *                        ones at the end: a PC remembers COM ports by interface number.
     * @param vbus_detect_pin GPIO that senses VBUS, the 5 V from the host, through a divider, or std::nullopt without.
     *                        Only GPIO 1, 4, 7, ... can do this. With a pin, the device connects only while VBUS is
     *                        present. Without a pin it always does: fine for a board powered from USB, but a
     *                        self-powered board needs the pin.
     */
    UsbDevice(const DeviceConfig& config, std::initializer_list<UsbSerialPort*> ports,
              std::optional<uint8_t> vbus_detect_pin = std::nullopt);

    UsbDevice(const UsbDevice&)            = delete;
    UsbDevice& operator=(const UsbDevice&) = delete;

    /** @brief Set up the controller and show the host that we are here. Interrupts start right away. */
    void init();
    /** @brief Call this from the interrupt handler for K_NVIC_INTERRUPT_NUMBER. */
    void handleInterrupt();

    [[nodiscard]] bool isConfigured() const { return configured_; }
    [[nodiscard]] bool isSuspended() const { return suspended_; }

private:
    void enablePortEndpoints();
    /** @brief Back to the state right after plugging in: no address, not configured, no packets waiting. */
    void resetSession();

    // Requests from the host.
    void handleRequest();
    void handleStandardRequest(const SetupPacket& request);
    void handleGetStatus(const SetupPacket& request);
    void handleSetInterface(const SetupPacket& request);
    /** @brief SET_FEATURE and CLEAR_FEATURE. The only feature we have is halting an endpoint. */
    void handleFeature(const SetupPacket& request);
    void handleGetDescriptor(const SetupPacket& request);
    void handleGetStringDescriptor(uint8_t index);
    /** @brief The text of string descriptor `index`, or nullptr if there is none. */
    [[nodiscard]] const char* findString(uint8_t index) const;
    void                      handleClassRequest(const SetupPacket& request);
    /** @brief Carry out a class request that wants no data back. `data` is what came with it, empty if nothing. */
    void finishClassRequest(const SetupPacket& request, std::span<const uint8_t> data);
    /** @brief The port that a request for an interface is about, or nullptr if there is none or not configured yet. */
    UsbSerialPort* portForRequest(const SetupPacket& request);
    /** @brief The port's endpoint with this address, or nullptr if there is none or not configured yet. */
    UsbHwEndpoint* findPortEndpoint(uint8_t address);
    /** @brief The host has collected our confirmation of `request`. */
    void onRequestConfirmed(const SetupPacket& request);

    /// The ports in use, in interface order.
    [[nodiscard]] std::span<UsbSerialPort* const> ports() const { return std::span(ports_).first(num_ports_); }

    DeviceConfig                            config_;
    std::array<UsbSerialPort*, K_MAX_PORTS> ports_{};  // the first num_ports_ are set; use ports()
    size_t                                  num_ports_ = 0;

    // Written by the interrupt, read by the main loop through the ports.
    volatile bool configured_                          = false;
    volatile bool suspended_                           = false;

    // Descriptors, built once in the constructor.
    std::array<uint8_t, K_DEVICE_DESCRIPTOR_SIZE>            device_descriptor_{};
    std::array<uint8_t, K_MAX_CONFIGURATION_DESCRIPTOR_SIZE> configuration_descriptor_buffer_{};
    std::span<const uint8_t>                                 configuration_descriptor_;  // the part in use

    UsbHwController hw_;

    UsbControlEndpoint control_{hw_};
    uint8_t            reply_buffer_[K_MAX_PACKET_SIZE] = {};  // for replies that are not stored elsewhere

    static constexpr size_t K_UNIQUE_SERIAL_LENGTH      = 16;
    char                    unique_serial_[K_UNIQUE_SERIAL_LENGTH + 1] = {};
};

}  // namespace drivers::usb

#endif  // USBDEVICE_H
