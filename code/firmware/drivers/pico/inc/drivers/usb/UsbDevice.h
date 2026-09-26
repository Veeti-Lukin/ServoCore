#ifndef USBDEVICE_H
#define USBDEVICE_H

#include <array>
#include <cstddef>
#include <cstdint>

#include "drivers/usb/UsbDeviceBase.h"
#include "drivers/usb/usb_descriptor_plan.h"

namespace drivers::usb {

/**
 * @brief A USB device composed from a struct of function objects.
 *
 * The device's structure (interfaces, endpoints, DPRAM layout, device and configuration descriptors) is derived
 * from the struct's members by DevicePlan and lives in flash. Only the human-readable strings are supplied at
 * runtime. Member declaration order is interface order, and each member is that port's runtime object.
 *
 * Usage (from hw_mappings.h and main.cpp):
 * @code
 *   constexpr drivers::usb::DeviceConfig K_USB_CONFIG{.vendor_id = 0x1234, .product_id = 0x0001};
 *
 *   struct UsbPorts {
 *       drivers::usb::UsbCdcChannel<256, 256> protocol;
 *       drivers::usb::UsbCdcChannel<256, 256> debug;
 *   };
 *   using UsbDevice = drivers::usb::UsbDevice<K_USB_CONFIG, UsbPorts>;
 *
 *   UsbDevice usb_device({.manufacturer = "Veeti Lukin", .product = "ServoCore",
 *                         .function_names = {"ServoCore Protocol", "ServoCore Debug"}});
 *
 *   auto& usb_protocol = usb_device.ports().protocol;   // a BufferedSerialCommunicationInterface
 *   auto& usb_debug    = usb_device.ports().debug;
 *
 *   // in initHW(): install usb_device.handleInterrupt() on UsbDevice::K_NVIC_INTERRUPT_NUMBER, then usb_device.init()
 *   // in the main loop: usb_device.run()
 * @endcode
 *
 * @tparam config Board facts baked into the descriptors.
 * @tparam Ports  Struct whose non-static data members are the device's functions, in interface order.
 */
template <DeviceConfig config, typename Ports>
class UsbDevice final : public UsbDeviceBase {
public:
    using Plan = DevicePlan<config, Ports>;

    /** @brief Human-readable strings. Everything else about the device is compile time. */
    struct Strings {
        const char* manufacturer;
        const char* product;
        /// nullptr requests the chip's unique ID, so several boards can be told apart on one host.
        const char* serial = nullptr;
        /// One name per function string, in member order (a UsbCdcChannel has exactly one: the port name).
        std::array<const char*, Plan::K_NUM_FUNCTION_STRINGS> function_names;
    };

    /**
     * @param strings         Device and function names.
     * @param vbus_detect_pin GPIO wired to a VBUS divider, or -1 if the board has no VBUS sense.
     */
    explicit UsbDevice(const Strings& strings, int vbus_detect_pin = -1);

    UsbDevice(const UsbDevice&)            = delete;
    UsbDevice& operator=(const UsbDevice&) = delete;

    /** @brief The device's functions. Address a port by the name it was given in the struct. */
    [[nodiscard]] Ports& ports() { return ports_; }

private:
    Ports                                               ports_{};
    std::array<EndpointState, Plan::K_NUM_ENDPOINTS>    endpoint_states_{};
    std::array<UsbFunctionBase*, Plan::K_NUM_FUNCTIONS> function_pointers_{};
    std::array<const char*, Plan::K_NUM_STRINGS>        strings_{};
};

/// ------------------------ DEFINITIONS --------------------------------------

template <DeviceConfig config, typename Ports>
UsbDevice<config, Ports>::UsbDevice(const Strings& strings, int vbus_detect_pin) : UsbDeviceBase(vbus_detect_pin) {
    // Function pointers for the core's dispatch, in member order.
    size_t index = 0;
    template for (constexpr auto member : detail::K_PORT_MEMBERS<Ports>) {
        function_pointers_[index] = &ports_.[:member:];
        index++;
    }

    // String table: index 0 is the language table (built on demand), 1..3 device strings, then functions.
    strings_[Plan::K_STRING_INDEX_MANUFACTURER] = strings.manufacturer;
    strings_[Plan::K_STRING_INDEX_PRODUCT]      = strings.product;
    strings_[Plan::K_STRING_INDEX_SERIAL]       = strings.serial;
    for (size_t i = 0; i < Plan::K_NUM_FUNCTION_STRINGS; i++) {
        strings_[Plan::K_FIRST_FUNCTION_STRING_INDEX + i] = strings.function_names[i];
    }

    attachTables(Tables{
        .endpoint_plans           = Plan::K_ENDPOINTS,
        .endpoint_states          = endpoint_states_,
        .functions                = function_pointers_,
        .device_descriptor        = Plan::K_DEVICE_DESCRIPTOR,
        .configuration_descriptor = Plan::K_CONFIGURATION_DESCRIPTOR,
        .strings                  = strings_,
        .self_powered             = config.self_powered,
        .bootloader_touch_enabled = config.bootloader_touch_enabled,
        .tx_block_timeout_us      = config.tx_block_timeout_us,
    });

    // Give every function its numbers from the plan.
    index = 0;
    template for (constexpr auto member : detail::K_PORT_MEMBERS<Ports>) {
        ports_.[:member:].bind(*this, static_cast<uint8_t>(index), Plan::K_LAYOUTS[index].first_interface);
        index++;
    }
}

}  // namespace drivers::usb

#endif  // USBDEVICE_H
