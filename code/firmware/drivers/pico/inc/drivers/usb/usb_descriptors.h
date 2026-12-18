#ifndef USBDESCRIPTORS_H
#define USBDESCRIPTORS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "drivers/usb/usb_protocol.h"

/**
 * @file usb_descriptors.h
 * @brief Fixed layout and descriptors of a device made of N CDC serial ports.
 *
 * Every port uses the same numbers, derived from its index. This file is the only place they are defined:
 *
 *   port i | interfaces   | endpoints                                   | name string
 *   -------+--------------+---------------------------------------------+------------
 *   0      | 0 (ctrl), 1  | 0x81 notification, 0x02 / 0x82 data out/in  | 4
 *   1      | 2 (ctrl), 3  | 0x83 notification, 0x04 / 0x84 data out/in  | 5
 *   i      | 2i, 2i+1     | 2i+1 notification, 2i+2 data out/in         | 4+i
 *
 * No hardware dependency: compiled unchanged in the host-side tests.
 */
namespace drivers::usb {

/// ------------------------------ Hardware facts of the RP2040 / RP2350 USB controller ------------------------------

/// Total size of the USB dual-port RAM shared with the controller.
constexpr uint16_t K_DPRAM_SIZE                = 4096;
/// First DPRAM byte available for endpoint data buffers (after setup packet, control registers and EP0 buffers).
constexpr uint16_t K_DPRAM_FIRST_BUFFER_OFFSET = 0x180;
/// Every non-control endpoint gets one single-buffered 64-byte packet buffer.
constexpr uint16_t K_ENDPOINT_BUFFER_SIZE      = 64;

/**
 * @brief Whether a GPIO can carry VBUS sense, or is -1 for "the board has none".
 *
 * Only every third GPIO (1, 4, 7, ...) can be routed to the controller's VBUS_DETECT input.
 */
constexpr bool isValidVbusDetectPin(int pin) { return pin == -1 || (pin >= 0 && pin % 3 == 1); }

/// ------------------------------ Device identity and power ------------------------------

/// Endpoint numbers 1..15 exist; each port takes two of them, so at most 7 ports. 4 is plenty and keeps the
/// configuration descriptor buffer small.
constexpr size_t K_MAX_CDC_PORTS = 4;

/** @brief What the device tells the host about itself. */
struct DeviceConfig {
    /// The host recognises the device by these two numbers.
    uint16_t vendor_id;
    uint16_t product_id;
    /// Names shown to people, e.g. in a device list. They must outlive the device; string literals do.
    const char* pretty_manufacturer_name = nullptr;
    const char* pretty_product_name = nullptr;
    /// One name per port, in port order.
    std::array<const char*, K_MAX_CDC_PORTS> pretty_port_names = {};
    /// Powered from the board's own supply rather than from VBUS.
    bool self_powered = true;
    /// Current drawn from VBUS, reported to the host in 2 mA units. Keep at 100 or below for a self-powered device.
    uint16_t max_power_ma = 100;
};

/** @brief Whether the config can be described to a host. Use in a static_assert next to the config. */
constexpr bool isValidConfig(const DeviceConfig& config) {
    return config.max_power_ma <= 500 && (!config.self_powered || config.max_power_ma <= 100);
}

/// ------------------------------ The per-port layout ------------------------------

/// String descriptor indices. 0 is the language table; port names follow the three device strings.
constexpr uint8_t K_STRING_INDEX_MANUFACTURER = 1;
constexpr uint8_t K_STRING_INDEX_PRODUCT      = 2;
constexpr uint8_t K_STRING_INDEX_SERIAL       = 3;
constexpr uint8_t K_STRING_INDEX_FIRST_PORT   = 4;

constexpr uint8_t controlInterface(size_t port) { return static_cast<uint8_t>(2 * port); }
constexpr uint8_t dataInterface(size_t port) { return static_cast<uint8_t>(2 * port + 1); }
constexpr uint8_t portOfInterface(uint8_t interface_number) { return interface_number / 2; }
constexpr uint8_t portNameString(size_t port) { return static_cast<uint8_t>(K_STRING_INDEX_FIRST_PORT + port); }

/// Endpoint numbers (without the direction bit). The data endpoint number is shared by data OUT and data IN.
constexpr uint8_t notificationEndpoint(size_t port) { return static_cast<uint8_t>(2 * port + 1); }
constexpr uint8_t dataEndpoint(size_t port) { return static_cast<uint8_t>(2 * port + 2); }

/// A port's three DPRAM packet buffers, in consecutive 64-byte slots.
enum class PortBuffer : uint8_t { notification = 0, data_out = 1, data_in = 2 };
constexpr uint16_t bufferOffset(size_t port, PortBuffer buffer) {
    return static_cast<uint16_t>(K_DPRAM_FIRST_BUFFER_OFFSET +
                                 (3 * port + static_cast<size_t>(buffer)) * K_ENDPOINT_BUFFER_SIZE);
}

constexpr uint16_t K_NOTIFICATION_PACKET_SIZE = 8;
constexpr uint8_t  K_NOTIFICATION_INTERVAL_MS = 16;

static_assert(dataEndpoint(K_MAX_CDC_PORTS - 1) <= 15, "Too many ports for the controller's endpoints");
static_assert(bufferOffset(K_MAX_CDC_PORTS, PortBuffer::notification) <= K_DPRAM_SIZE,
              "Port buffers do not fit in USB DPRAM");

/// ------------------------------ Descriptors ------------------------------

constexpr size_t K_DEVICE_DESCRIPTOR_SIZE          = 18;
constexpr size_t K_CONFIGURATION_HEADER_SIZE       = 9;
constexpr size_t K_CDC_PORT_DESCRIPTOR_SIZE        = 66;
constexpr size_t K_MAX_CONFIGURATION_DESCRIPTOR_SIZE =
    K_CONFIGURATION_HEADER_SIZE + K_MAX_CDC_PORTS * K_CDC_PORT_DESCRIPTOR_SIZE;

/// Device version (bcdDevice) shown to the host. In BCD the hex digits read as decimal: 0x0100 is 1.00.
constexpr uint16_t K_DEVICE_VERSION_BCD = 0x0100;

constexpr std::array<uint8_t, K_DEVICE_DESCRIPTOR_SIZE> makeDeviceDescriptor(const DeviceConfig& config) {
    return {
        K_DEVICE_DESCRIPTOR_SIZE,  // bLength
        K_DESCRIPTOR_TYPE_DEVICE,  // bDescriptorType
        0x00,
        0x02,                                                // bcdUSB = 2.00
        K_DEVICE_CLASS_MISCELLANEOUS,                        // bDeviceClass    } composite device described by
        K_DEVICE_SUBCLASS_COMMON,                            // bDeviceSubClass } Interface Association Descriptors
        K_DEVICE_PROTOCOL_IAD,                               // bDeviceProtocol }
        static_cast<uint8_t>(K_FULL_SPEED_MAX_PACKET_SIZE),  // bMaxPacketSize0
        static_cast<uint8_t>(config.vendor_id & 0xFF),
        static_cast<uint8_t>(config.vendor_id >> 8),
        static_cast<uint8_t>(config.product_id & 0xFF),
        static_cast<uint8_t>(config.product_id >> 8),
        static_cast<uint8_t>(K_DEVICE_VERSION_BCD & 0xFF),
        static_cast<uint8_t>(K_DEVICE_VERSION_BCD >> 8),
        K_STRING_INDEX_MANUFACTURER,
        K_STRING_INDEX_PRODUCT,
        K_STRING_INDEX_SERIAL,
        1,  // bNumConfigurations
    };
}

/** @brief The 66 descriptor bytes of CDC port `port`: IAD, communication interface, data interface. */
constexpr std::array<uint8_t, K_CDC_PORT_DESCRIPTOR_SIZE> makeCdcPortDescriptor(size_t port) {
    const uint8_t control_interface = controlInterface(port);
    const uint8_t data_interface    = dataInterface(port);
    const uint8_t name_string       = portNameString(port);
    const uint8_t notification_ep   = notificationEndpoint(port) | K_ENDPOINT_DIRECTION_IN;
    const uint8_t data_out_ep       = dataEndpoint(port) | K_ENDPOINT_DIRECTION_OUT;
    const uint8_t data_in_ep        = dataEndpoint(port) | K_ENDPOINT_DIRECTION_IN;
    constexpr uint8_t K_PACKET_LO   = K_FULL_SPEED_MAX_PACKET_SIZE & 0xFF;
    constexpr uint8_t K_PACKET_HI   = K_FULL_SPEED_MAX_PACKET_SIZE >> 8;

    return {
        // Interface Association Descriptor: groups the two interfaces into one function.
        8, K_DESCRIPTOR_TYPE_INTERFACE_ASSOCIATION,
        control_interface,  // bFirstInterface
        2,                  // bInterfaceCount
        cdc::K_CLASS_COMMUNICATIONS, cdc::K_SUBCLASS_ACM, cdc::K_PROTOCOL_AT_COMMANDS,
        name_string,  // iFunction

        // Communication interface.
        9, K_DESCRIPTOR_TYPE_INTERFACE,
        control_interface,  // bInterfaceNumber
        0,                  // bAlternateSetting
        1,                  // bNumEndpoints (notification)
        cdc::K_CLASS_COMMUNICATIONS, cdc::K_SUBCLASS_ACM, cdc::K_PROTOCOL_AT_COMMANDS,
        name_string,  // iInterface

        // Header functional descriptor: CDC specification 1.10.
        5, K_DESCRIPTOR_TYPE_CS_INTERFACE, cdc::K_FUNCTIONAL_HEADER, 0x10, 0x01,
        // Call management functional descriptor: no call management, data over the data interface.
        5, K_DESCRIPTOR_TYPE_CS_INTERFACE, cdc::K_FUNCTIONAL_CALL_MANAGEMENT, 0x00, data_interface,
        // Abstract control management functional descriptor: line coding and serial state supported.
        4, K_DESCRIPTOR_TYPE_CS_INTERFACE, cdc::K_FUNCTIONAL_ACM, 0x02,
        // Union functional descriptor: which data interface belongs to this control interface.
        5, K_DESCRIPTOR_TYPE_CS_INTERFACE, cdc::K_FUNCTIONAL_UNION, control_interface, data_interface,

        // Notification endpoint (interrupt IN).
        7, K_DESCRIPTOR_TYPE_ENDPOINT, notification_ep, K_TRANSFER_TYPE_INTERRUPT,
        static_cast<uint8_t>(K_NOTIFICATION_PACKET_SIZE & 0xFF), static_cast<uint8_t>(K_NOTIFICATION_PACKET_SIZE >> 8),
        K_NOTIFICATION_INTERVAL_MS,  // bInterval

        // Data interface.
        9, K_DESCRIPTOR_TYPE_INTERFACE,
        data_interface,  // bInterfaceNumber
        0,               // bAlternateSetting
        2,               // bNumEndpoints
        cdc::K_CLASS_DATA, 0x00, 0x00,
        0,  // iInterface

        // Data OUT and data IN endpoints (bulk; bInterval ignored).
        7, K_DESCRIPTOR_TYPE_ENDPOINT, data_out_ep, K_TRANSFER_TYPE_BULK, K_PACKET_LO, K_PACKET_HI, 0,
        7, K_DESCRIPTOR_TYPE_ENDPOINT, data_in_ep, K_TRANSFER_TYPE_BULK, K_PACKET_LO, K_PACKET_HI, 0,
    };
}

/**
 * @brief Writes the configuration descriptor for `num_ports` CDC ports into `out`.
 * @return Number of bytes written (its wTotalLength).
 */
constexpr size_t writeConfigurationDescriptor(const DeviceConfig& config, size_t num_ports, std::span<uint8_t> out) {
    const size_t total_length = K_CONFIGURATION_HEADER_SIZE + num_ports * K_CDC_PORT_DESCRIPTOR_SIZE;

    const std::array<uint8_t, K_CONFIGURATION_HEADER_SIZE> header{
        K_CONFIGURATION_HEADER_SIZE,
        K_DESCRIPTOR_TYPE_CONFIGURATION,
        static_cast<uint8_t>(total_length & 0xFF),
        static_cast<uint8_t>(total_length >> 8),
        static_cast<uint8_t>(2 * num_ports),                               // bNumInterfaces
        1,                                                                 // bConfigurationValue
        0,                                                                 // iConfiguration
        static_cast<uint8_t>(0x80 | (config.self_powered ? 0x40 : 0x00)),  // bmAttributes
        static_cast<uint8_t>(config.max_power_ma / 2),                     // bMaxPower
    };

    size_t position = 0;
    for (uint8_t byte : header) out[position++] = byte;
    for (size_t port = 0; port < num_ports; port++) {
        for (uint8_t byte : makeCdcPortDescriptor(port)) out[position++] = byte;
    }
    return position;
}

}  // namespace drivers::usb

#endif  // USBDESCRIPTORS_H
