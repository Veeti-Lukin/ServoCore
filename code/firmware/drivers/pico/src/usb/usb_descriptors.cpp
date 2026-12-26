#include "drivers/usb/internal/usb_descriptors.h"

#include <algorithm>

namespace drivers::usb {

namespace {

/// Device version (bcdDevice) shown to the host. In BCD the hex digits read as decimal: 0x0100 is 1.00.
constexpr uint16_t K_DEVICE_VERSION_BCD       = 0x0100;

constexpr uint16_t K_NOTIFICATION_PACKET_SIZE = 8;
constexpr uint8_t  K_NOTIFICATION_INTERVAL_MS = 16;

}  // namespace

std::array<uint8_t, K_DEVICE_DESCRIPTOR_SIZE> makeDeviceDescriptor(const DeviceConfig& config) {
    return {
        K_DEVICE_DESCRIPTOR_SIZE,  // bLength
        K_DESCRIPTOR_TYPE_DEVICE,  // bDescriptorType
        0x00,
        0x02,                                     // bcdUSB = 2.00
        K_DEVICE_CLASS_MISCELLANEOUS,             // bDeviceClass: this and the next two together mean
        K_DEVICE_SUBCLASS_COMMON,                 // bDeviceSubClass: "several functions in one device"
        K_DEVICE_PROTOCOL_IAD,                    // bDeviceProtocol
        static_cast<uint8_t>(K_MAX_PACKET_SIZE),  // bMaxPacketSize0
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

std::array<uint8_t, K_CDC_PORT_DESCRIPTOR_SIZE> makeCdcPortDescriptor(size_t port) {
    const uint8_t     control_interface = controlInterface(port);
    const uint8_t     data_interface    = dataInterface(port);
    const uint8_t     name_string       = portNameString(port);
    const uint8_t     notification_ep   = notificationEndpoint(port) | K_ENDPOINT_DIRECTION_IN;
    const uint8_t     data_out_ep       = dataEndpoint(port) | K_ENDPOINT_DIRECTION_OUT;
    const uint8_t     data_in_ep        = dataEndpoint(port) | K_ENDPOINT_DIRECTION_IN;
    constexpr uint8_t K_PACKET_LO       = K_MAX_PACKET_SIZE & 0xFF;
    constexpr uint8_t K_PACKET_HI       = K_MAX_PACKET_SIZE >> 8;

    // Bytes that belong together share a line.
    // clang-format off
    return {
        // Interface Association Descriptor (IAD): the next two interfaces are one serial port.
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
        // Call management functional descriptor: none; this is for modems.
        5, K_DESCRIPTOR_TYPE_CS_INTERFACE, cdc::K_FUNCTIONAL_CALL_MANAGEMENT, 0x00, data_interface,
        // Abstract control management functional descriptor: line coding and DTR are supported.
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
    // clang-format on
}

std::span<const uint8_t> writeConfigurationDescriptor(const DeviceConfig& config, size_t num_ports,
                                                      std::span<uint8_t> out) {
    const size_t total_length = K_CONFIGURATION_HEADER_SIZE + num_ports * K_CDC_PORT_DESCRIPTOR_SIZE;

    const std::array<uint8_t, K_CONFIGURATION_HEADER_SIZE> header{
        K_CONFIGURATION_HEADER_SIZE,
        K_DESCRIPTOR_TYPE_CONFIGURATION,
        static_cast<uint8_t>(total_length & 0xFF),
        static_cast<uint8_t>(total_length >> 8),
        static_cast<uint8_t>(K_INTERFACES_PER_PORT * num_ports),           // bNumInterfaces
        K_CONFIGURATION_NUMBER,                                            // bConfigurationValue
        0,                                                                 // iConfiguration
        static_cast<uint8_t>(0x80 | (config.self_powered ? 0x40 : 0x00)),  // bmAttributes: 0x40 = self-powered
        static_cast<uint8_t>(config.max_power_ma / 2),                     // bMaxPower
    };

    auto position = std::ranges::copy(header, out.begin()).out;
    for (size_t port = 0; port < num_ports; port++) {
        position = std::ranges::copy(makeCdcPortDescriptor(port), position).out;
    }
    return out.first(total_length);
}

std::span<const uint8_t> writeLanguageDescriptor(std::span<uint8_t> out) {
    out[0] = 4;  // bLength
    out[1] = K_DESCRIPTOR_TYPE_STRING;
    out[2] = static_cast<uint8_t>(K_LANGUAGE_ID_ENGLISH_US & 0xFF);
    out[3] = static_cast<uint8_t>(K_LANGUAGE_ID_ENGLISH_US >> 8);
    return out.first(4);
}

std::span<const uint8_t> writeStringDescriptor(const char* text, std::span<uint8_t> out) {
    // USB text is UTF-16, so every ASCII character takes two bytes.
    size_t length = 2;
    while (*text != '\0' && length + 2 <= out.size()) {
        out[length++] = static_cast<uint8_t>(*text++);
        out[length++] = 0;
    }
    out[0] = static_cast<uint8_t>(length);  // bLength
    out[1] = K_DESCRIPTOR_TYPE_STRING;
    return out.first(length);
}

}  // namespace drivers::usb
