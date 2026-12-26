#ifndef USB_DEVICECONFIG_H
#define USB_DEVICECONFIG_H

#include <cstdint>

namespace drivers::usb {

/** @brief What the device tells the host about itself. */
struct DeviceConfig {
    /// The host recognises the device by these two numbers.
    uint16_t vendor_id;
    uint16_t product_id;
    /// Names shown to people, e.g. in a device list. ASCII only, and the host sees the first 31 characters.
    /// They must outlive the device; string literals do.
    const char* pretty_manufacturer_name = nullptr;
    const char* pretty_product_name      = nullptr;
    /// Powered from the board's own supply rather than from VBUS, the 5 V from the host.
    bool self_powered                    = true;
    /// Current drawn from VBUS, reported to the host in 2 mA units. At most 500, or 100 when self-powered.
    uint16_t max_power_ma                = 100;
};

}  // namespace drivers::usb

#endif  // USB_DEVICECONFIG_H
