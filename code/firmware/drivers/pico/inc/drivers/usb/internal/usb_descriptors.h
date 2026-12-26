#ifndef USBDESCRIPTORS_H
#define USBDESCRIPTORS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "drivers/usb/DeviceConfig.h"
#include "drivers/usb/internal/usb_protocol.h"

/**
 * @file usb_descriptors.h
 * @brief The descriptors: tables that tell the host what the device is, here a number of serial ports.
 *
 * Every port's numbers follow from its place in the list given to UsbDevice. They are defined only here:
 *
 *   port i | interfaces   | endpoints                                   | name string
 *   -------+--------------+---------------------------------------------+------------
 *   0      | 0 (ctrl), 1  | 0x81 notification, 0x02 / 0x82 data out/in  | 4
 *   1      | 2 (ctrl), 3  | 0x83 notification, 0x04 / 0x84 data out/in  | 5
 *   i      | 2i, 2i+1     | 2i+1 notification, 2i+2 data out/in         | 4+i
 */
namespace drivers::usb {

/// ------------------------------ The per-port layout ------------------------------

/// A port takes two of the endpoint numbers 1..15, so 7 would be possible. 4 keeps the descriptor buffer small.
constexpr size_t K_MAX_PORTS                  = 4;

/// String descriptor indices. 0 is the language table; port names follow the three device strings.
constexpr uint8_t K_STRING_INDEX_MANUFACTURER = 1;
constexpr uint8_t K_STRING_INDEX_PRODUCT      = 2;
constexpr uint8_t K_STRING_INDEX_SERIAL       = 3;
constexpr uint8_t K_STRING_INDEX_FIRST_PORT   = 4;

constexpr uint8_t K_INTERFACES_PER_PORT       = 2;
constexpr uint8_t controlInterface(size_t port) { return static_cast<uint8_t>(K_INTERFACES_PER_PORT * port); }
constexpr uint8_t dataInterface(size_t port) { return static_cast<uint8_t>(K_INTERFACES_PER_PORT * port + 1); }
constexpr bool    isControlInterface(uint8_t interface_number) { return interface_number % K_INTERFACES_PER_PORT == 0; }
constexpr uint8_t portOfInterface(uint8_t interface_number) { return interface_number / K_INTERFACES_PER_PORT; }
constexpr uint8_t portNameString(size_t port) { return static_cast<uint8_t>(K_STRING_INDEX_FIRST_PORT + port); }

/// Endpoint numbers (without the direction bit). The data endpoint number is shared by data OUT and data IN.
constexpr uint8_t notificationEndpoint(size_t port) { return static_cast<uint8_t>(2 * port + 1); }
constexpr uint8_t dataEndpoint(size_t port) { return static_cast<uint8_t>(2 * port + 2); }
constexpr uint8_t portOfEndpoint(uint8_t endpoint_number) { return static_cast<uint8_t>((endpoint_number - 1) / 2); }

static_assert(dataEndpoint(K_MAX_PORTS - 1) <= 15, "Too many ports for the controller's endpoints");

/// The number the host selects our only configuration with. 0 would mean "not configured".
constexpr uint8_t K_CONFIGURATION_NUMBER     = 1;

/// ------------------------------ Descriptors ------------------------------

constexpr size_t K_DEVICE_DESCRIPTOR_SIZE    = 18;
constexpr size_t K_CONFIGURATION_HEADER_SIZE = 9;
constexpr size_t K_CDC_PORT_DESCRIPTOR_SIZE  = 66;
constexpr size_t K_MAX_CONFIGURATION_DESCRIPTOR_SIZE =
    K_CONFIGURATION_HEADER_SIZE + K_MAX_PORTS * K_CDC_PORT_DESCRIPTOR_SIZE;

std::array<uint8_t, K_DEVICE_DESCRIPTOR_SIZE> makeDeviceDescriptor(const DeviceConfig& config);

/** @brief The part of the configuration descriptor that describes one port: its two interfaces and three endpoints. */
std::array<uint8_t, K_CDC_PORT_DESCRIPTOR_SIZE> makeCdcPortDescriptor(size_t port);

/** @brief Writes the configuration descriptor for `num_ports` ports into `out`. @return The part that was written. */
std::span<const uint8_t> writeConfigurationDescriptor(const DeviceConfig& config, size_t num_ports,
                                                      std::span<uint8_t> out);

/** @brief Writes string descriptor 0 into `out`: not a text but the list of languages. @return The written part. */
std::span<const uint8_t> writeLanguageDescriptor(std::span<uint8_t> out);

/** @brief Writes a string descriptor into `out`, with as much of the ASCII `text` as fits. @return The written part. */
std::span<const uint8_t> writeStringDescriptor(const char* text, std::span<uint8_t> out);

}  // namespace drivers::usb

#endif  // USBDESCRIPTORS_H
