#ifndef USBDEVICE_H
#define USBDEVICE_H

#include <hardware/irq.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <span>

#include "drivers/usb/UsbCdcPort.h"
#include "drivers/usb/usb_descriptors.h"
#include "drivers/usb/usb_protocol.h"

namespace drivers::usb {

/** @brief Counters and flags, meant to be exposed as signal parameters. */
struct UsbStats {
    uint32_t bus_resets     = 0;
    uint32_t setup_packets  = 0;
    uint32_t control_stalls = 0;
    uint32_t rx_overruns    = 0;  // received bytes that did not fit a port's RX ring
    uint32_t tx_drops       = 0;  // bytes dropped by a port because the host was not reading
    bool     vbus_present   = false;
    bool     configured     = false;
    bool     suspended      = false;
};

/**
 * @brief USB device for the RP2040 / RP2350 controller that presents one or more CDC serial ports.
 *
 * Owns the controller registers and DPRAM, answers the host's control requests on endpoint 0 and moves data
 * between the controller and the ports. Interface and endpoint numbers follow from each port's index (see
 * usb_descriptors.h); the descriptors are built once in the constructor.
 *
 * Usage:
 * @code
 *   drivers::usb::UsbCdcPort usb_protocol_port("ServoCore Protocol");
 *   drivers::usb::UsbCdcPort usb_debug_port("ServoCore Debug");
 *   drivers::usb::UsbDevice  usb_device(K_USB_CONFIG, {usb_protocol_port, usb_debug_port});
 *   // install usb_device.handleInterrupt() on UsbDevice::K_NVIC_INTERRUPT_NUMBER, then usb_device.init()
 *   // in the main loop: usb_device.run()
 * @endcode
 *
 * Interrupt model: anything touched from both the interrupt and the main loop is protected with drivers::InterruptGuard.
 */
class UsbDevice {
public:
    static constexpr unsigned int K_NVIC_INTERRUPT_NUMBER = USBCTRL_IRQ;

    /**
     * @param config          Identity, names and power.
     * @param ports           The ports, in interface order. Owned by the caller; must outlive the device. Add new
     *                        ones at the end: a PC remembers COM ports by interface number.
     * @param vbus_detect_pin GPIO wired to a VBUS divider, or -1 if the board has none. Only GPIO 1, 4, 7, ...
     *                        can be routed to the controller's VBUS_DETECT input.
     *                        With a pin, the controller itself applies the D+ pull-up only while VBUS is present.
     *                        With -1 VBUS is assumed present and the pull-up is always on: fine for a board powered
     *                        from USB, but a self-powered board needs the pin.
     */
    UsbDevice(const DeviceConfig& config, std::initializer_list<std::reference_wrapper<UsbCdcPort>> ports,
              int vbus_detect_pin = -1);

    UsbDevice(const UsbDevice&)            = delete;
    UsbDevice& operator=(const UsbDevice&) = delete;

    /** @brief Reset and configure the controller, program endpoints, and connect (when VBUS is present). */
    void init();
    /** @brief Disconnect from the bus and hold the controller in reset. */
    void deInit();
    /** @brief Main-loop housekeeping. Polls the VBUS pin when one is configured. Cheap; call every iteration. */
    void run();
    /** @brief Handle a USB controller interrupt. Install on K_NVIC_INTERRUPT_NUMBER. */
    void handleInterrupt();

    [[nodiscard]] bool            isConfigured() const { return stats_.configured; }
    [[nodiscard]] bool            isSuspended() const { return stats_.suspended; }
    [[nodiscard]] bool            isVbusPresent() const { return stats_.vbus_present; }
    [[nodiscard]] const UsbStats& getStats() const { return stats_; }
    /** @brief Mutable access so the counters can be bound to (read-only) signal parameters. */
    [[nodiscard]] UsbStats&       getStats() { return stats_; }

    [[nodiscard]] std::span<const uint8_t> getDeviceDescriptor() const { return device_descriptor_; }
    [[nodiscard]] std::span<const uint8_t> getConfigurationDescriptor() const {
        return std::span<const uint8_t>(configuration_descriptor_.data(), configuration_descriptor_length_);
    }

private:
    friend class UsbCdcPort;

    /// ------------------------------ Services for the ports ------------------------------
    /** @brief Make an OUT endpoint ready to receive one packet. */
    static void armOut(Endpoint& endpoint);
    /** @brief Hand one packet (at most 64 bytes) to the controller to send. */
    static void startIn(Endpoint& endpoint, std::span<const uint8_t> data);

    /// Stage of the current endpoint-0 control transfer.
    enum class ControlStage : uint8_t {
        idle,
        data_in,     // sending packets of a device-to-host data stage
        status_out,  // waiting for the host's zero-length OUT that ends an IN transfer
        data_out,    // waiting for the host's data packet of a host-to-device data stage
        status_in,   // sending the zero-length IN that ends an OUT or no-data transfer
    };

    // Hardware.
    void resetController();
    void programEndpoints();
    void onVbusChanged(bool present);
    [[nodiscard]] bool hasVbusPin() const { return vbus_detect_pin_ >= 0; }

    // A device tells the host "I'm plugged in" with a pull-up resistor from D+ to 3.3 V: the host sees D+ rise
    // and starts enumeration. The board has its own supply, so it may be running with no host on the cable;
    // the USB spec allows the pull-up only while VBUS (the host's 5 V) is present. With a VBUS pin the
    // controller enforces that in hardware: connect() only asks for the pull-up, and it is applied while VBUS is
    // there.

    /** @brief Switch the D+ pull-up on: the host sees the device appear and starts enumerating it. */
    void connect();
    /** @brief Switch the D+ pull-up off: the host sees the device unplugged. Also forgets address and state. */
    void disconnect();
    static void      writeBufferControl(volatile uint32_t* buffer_control, uint32_t value);

    // Endpoint 0.
    void     handleSetupPacket();
    void     handleStandardRequest(const SetupPacket& setup);
    void     handleGetDescriptor(const SetupPacket& setup);
    void     handleClassRequest(const SetupPacket& setup);
    void     sendControlData(std::span<const uint8_t> data, uint16_t requested_length);
    void     pumpControlIn();
    void     sendControlStatus();
    void     armControlOut(uint16_t length);
    void     stallControl();
    void     onControlInComplete();
    void     onControlOutComplete(uint16_t length);
    uint16_t buildStringDescriptor(uint8_t index, std::span<uint8_t> out);
    /** @brief The port that owns the interface a class request is addressed to, or nullptr. */
    UsbCdcPort* portForInterface(uint16_t setup_index);

    // Data endpoints and bus events.
    void handleDataEndpoints(uint32_t buffer_status);
    void onBusReset();
    void resetTransferState();

    /// The ports in use, in interface order.
    [[nodiscard]] std::span<UsbCdcPort* const> ports() const { return std::span(ports_).first(num_ports_); }

    DeviceConfig                             config_;
    std::array<UsbCdcPort*, K_MAX_CDC_PORTS> ports_{};  // the first num_ports_ are set; use ports()
    size_t                                   num_ports_ = 0;
    int                                      vbus_detect_pin_;
    UsbStats                                 stats_;
    bool                                     pullup_enabled_ = false;

    // Descriptors, built once in the constructor.
    std::array<uint8_t, K_DEVICE_DESCRIPTOR_SIZE>            device_descriptor_{};
    std::array<uint8_t, K_MAX_CONFIGURATION_DESCRIPTOR_SIZE> configuration_descriptor_{};
    size_t                                                   configuration_descriptor_length_ = 0;
    /// Indexed by string descriptor index. Slot 0 (language table) is built on demand.
    std::array<const char*, K_STRING_INDEX_FIRST_PORT + K_MAX_CDC_PORTS> strings_{};

    // Endpoint-0 control transfer state.
    ControlStage   control_stage_ = ControlStage::idle;
    SetupPacket    current_setup_{};
    const uint8_t* control_in_pointer_                            = nullptr;
    uint16_t       control_in_remaining_                          = 0;
    bool           control_in_needs_zlp_                          = false;
    bool           control_in_data1_                              = true;
    bool           control_out_data1_                             = true;
    bool           address_pending_                               = false;
    uint8_t        pending_address_                               = 0;
    uint8_t        control_scratch_[K_FULL_SPEED_MAX_PACKET_SIZE] = {};

    // Serial number string, read from the chip's unique ID in init().
    static constexpr size_t K_UNIQUE_SERIAL_LENGTH                     = 16;
    char                    unique_serial_[K_UNIQUE_SERIAL_LENGTH + 1] = {};
};

}  // namespace drivers::usb

#endif  // USBDEVICE_H
