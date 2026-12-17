#ifndef USBDEVICE_H
#define USBDEVICE_H

#include <hardware/irq.h>

#include <array>
#include <cstddef>
#include <cstdint>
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
 *   std::array<drivers::usb::UsbCdcPort, 2> usb_ports;     // [0] protocol, [1] debug
 *   drivers::usb::UsbDevice usb_device(K_USB_CONFIG,
 *                                      {.manufacturer = "Veeti Lukin", .product = "ServoCore",
 *                                       .port_names = {"ServoCore Protocol", "ServoCore Debug"}},
 *                                      usb_ports);
 *   // install usb_device.handleInterrupt() on UsbDevice::K_NVIC_INTERRUPT_NUMBER, then usb_device.init()
 *   // in the main loop: usb_device.run()
 * @endcode
 *
 * Interrupt model: anything touched from both the interrupt and the main loop is protected with InterruptGuard.
 */
class UsbDevice {
public:
    static constexpr unsigned int K_NVIC_INTERRUPT_NUMBER = USBCTRL_IRQ;

    /**
     * @brief Human-readable strings shown by the host.
     *
     * There is no serial number here: it is always the chip's unique ID, so every board reports a different one
     * and a host can tell several boards apart (and keep each one's COM port number).
     */
    struct Strings {
        const char* manufacturer;
        const char* product;
        /// One name per port, in port order.
        std::array<const char*, K_MAX_CDC_PORTS> port_names = {};
    };

    /**
     * @brief How the device learns whether a host's VBUS is present. Chosen from the pin number in the constructor.
     *
     * A self-powered device must only present its D+ pull-up while VBUS is present (USB 2.0 §7.1.5), otherwise
     * it back-feeds an unpowered host and never notices a pulled cable.
     */
    enum class VbusSense : uint8_t {
        /// No VBUS sense on the board: the controller is told VBUS is always present and the pull-up is always on.
        none,
        /// The pin is one the controller can read directly (GPIO 1, 4, 7, ... 28: number = 1 mod 3). The pin is
        /// muxed to the controller's VBUS_DETECT input and the controller applies the pull-up only while VBUS is
        /// present, without any software involved. run() only mirrors the status bit into state and stats.
        controller_pin,
        /// Any other GPIO: read from run(), which enables and disables the pull-up accordingly.
        polled_gpio,
    };

    /**
     * @param config          VID/PID, power and behaviour.
     * @param strings         Device and port names.
     * @param ports           The ports, in interface order. Owned by the caller; must outlive the device.
     * @param vbus_detect_pin GPIO wired to a VBUS divider, or -1 if the board has no VBUS sense.
     */
    UsbDevice(const DeviceConfig& config, const Strings& strings, std::span<UsbCdcPort> ports,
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

    [[nodiscard]] VbusSense       getVbusSenseMode() const { return vbus_sense_; }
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

    /** @brief Masks the USB interrupt for its lifetime. */
    class InterruptGuard {
    public:
        InterruptGuard();
        ~InterruptGuard();
        InterruptGuard(const InterruptGuard&)            = delete;
        InterruptGuard& operator=(const InterruptGuard&) = delete;

    private:
        bool was_enabled_;
    };

private:
    friend class UsbCdcPort;

    /// ------------------------------ Services for the ports ------------------------------
    /** @brief Make an OUT endpoint ready to receive one packet. */
    static void armOut(Endpoint& endpoint);
    /** @brief Hand one packet (at most 64 bytes) to the controller to send. */
    static void startIn(Endpoint& endpoint, std::span<const uint8_t> data);
    /** @brief Reboot into the ROM USB bootloader. Does not return. */
    [[noreturn]] static void rebootToBootloader();

    /// Stage of the current endpoint-0 control transfer.
    enum class ControlStage : uint8_t {
        idle,
        data_in,     // sending packets of a device-to-host data stage
        status_out,  // waiting for the host's zero-length OUT that ends an IN transfer
        data_out,    // waiting for the host's data packet of a host-to-device data stage
        status_in,   // sending the zero-length IN that ends an OUT or no-data transfer
    };

    // Hardware.
    static VbusSense vbusSenseModeForPin(int pin);
    void             resetController();
    void             programEndpoints();
    void             configureVbusSense();
    void             onVbusChanged(bool present);
    void             connect();
    void             disconnect();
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

    DeviceConfig          config_;
    std::span<UsbCdcPort> ports_;
    int                   vbus_detect_pin_;
    VbusSense             vbus_sense_;
    UsbStats              stats_;
    bool                  pullup_enabled_ = false;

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
