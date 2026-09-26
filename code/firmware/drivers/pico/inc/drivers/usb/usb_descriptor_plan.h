#ifndef USBDESCRIPTORPLAN_H
#define USBDESCRIPTORPLAN_H

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <meta>
#include <span>
#include <vector>

#include "drivers/usb/usb_protocol.h"

/**
 * @file usb_descriptor_plan.h
 * @brief Compile-time composition of a USB device from a struct of function objects.
 *
 * Given a DeviceConfig and a struct whose non-static data members are the device's functions (for example two
 * UsbCdcChannels), DevicePlan computes at compile time:
 *   - interface numbers, string indices and endpoint addresses for every function,
 *   - the endpoint table with each endpoint's DPRAM buffer offset,
 *   - the complete device descriptor and configuration descriptor as byte arrays in flash.
 *
 * Member declaration order is interface order, and the member name is the port name at the call site. Nothing in
 * the descriptors is written by hand: declaring another member is the only change needed to add a function.
 * Structural invariants (endpoint counts, DPRAM budget, descriptor chain consistency, power limits) are checked
 * with static_assert.
 *
 * The members are walked with C++26 static reflection, so every builder below is an ordinary loop.
 *
 * This header has no hardware dependency and is compiled unchanged in the host-side tests.
 */
namespace drivers::usb {

/// ------------------------------ Hardware facts of the RP2040 / RP2350 USB controller ------------------------------

/// Total size of the USB dual-port RAM shared with the controller.
constexpr uint16_t K_DPRAM_SIZE                 = 4096;
/// First DPRAM byte available for endpoint data buffers (after setup packet, control registers and EP0 buffers).
constexpr uint16_t K_DPRAM_FIRST_BUFFER_OFFSET  = 0x180;
/// Every non-control endpoint gets one single-buffered 64-byte packet buffer.
constexpr uint16_t K_ENDPOINT_BUFFER_SIZE       = 64;
/// Endpoint numbers 1..15 are available per direction; endpoint 0 is the control endpoint.
constexpr uint8_t K_MAX_ENDPOINTS_PER_DIRECTION = 15;

/// ------------------------------ Types shared between plan and functions ------------------------------

/**
 * @brief Board-level facts baked into the descriptors. Passed as a non-type template parameter, so it must stay a
 *        structural type (public integral/bool members only).
 */
struct DeviceConfig {
    uint16_t vendor_id;
    uint16_t product_id;
    uint16_t device_version_bcd   = 0x0100;
    /// Powered from the board's own supply rather than from VBUS.
    bool self_powered             = true;
    /// Current drawn from VBUS, reported to the host in 2 mA units. Keep at 100 or below for a self-powered device.
    uint16_t max_power_ma         = 100;
    /// Reboot into the ROM bootloader when a host sets 1200 baud and then drops DTR (the Arduino convention).
    bool bootloader_touch_enabled = true;
    /// How long transmit may wait for space in a full TX ring while the host is connected, before dropping.
    uint32_t tx_block_timeout_us  = 5000;
};

/** @brief One endpoint a function needs, before numbers are assigned. */
struct EndpointSpec {
    uint8_t  direction;      // K_ENDPOINT_DIRECTION_IN / _OUT
    uint8_t  transfer_type;  // K_TRANSFER_TYPE_*
    uint16_t max_packet_size;
};

/** @brief One endpoint after the plan has assigned it a number and a DPRAM buffer. */
struct EndpointPlan {
    uint8_t  address;  // endpoint number with the direction bit
    uint8_t  transfer_type;
    uint16_t max_packet_size;
    uint16_t dpram_offset;       // offset of this endpoint's 64-byte buffer inside DPRAM
    uint8_t  function_index;     // which function in the ports struct owns it
    uint8_t  index_in_function;  // position in that function's K_ENDPOINTS

    [[nodiscard]] constexpr bool    isIn() const { return (address & K_ENDPOINT_DIRECTION_IN) != 0; }
    [[nodiscard]] constexpr uint8_t number() const { return address & 0x0F; }
};

constexpr size_t K_MAX_ENDPOINTS_PER_FUNCTION = 4;

/** @brief What the plan hands to a function so it can write its own slice of the configuration descriptor. */
struct FunctionLayout {
    uint8_t first_interface;
    uint8_t first_string_index;
    /// Resolved addresses, in the same order as the function's K_ENDPOINTS.
    std::array<uint8_t, K_MAX_ENDPOINTS_PER_FUNCTION> endpoint_addresses;
};

/**
 * @brief Requirements on a function type so it can be a member of a device's ports struct.
 *
 * A function declares its footprint as constants and emits its own descriptor bytes. The same type is the runtime
 * object the device owns, so the ports struct is both the composition and the storage.
 */
template <typename F>
concept UsbFunction = requires(FunctionLayout layout) {
    { F::K_NUM_INTERFACES } -> std::convertible_to<uint8_t>;
    { F::K_NUM_STRINGS } -> std::convertible_to<uint8_t>;
    { F::K_ENDPOINTS.size() } -> std::convertible_to<size_t>;
    { F::buildDescriptor(layout) } -> std::same_as<std::vector<uint8_t>>;
};

/// ------------------------------ Builders ------------------------------
namespace detail {

/// The device's functions: the non-static data members of the ports struct, in declaration order.
template <typename Ports>
constexpr auto K_PORT_MEMBERS =
    std::define_static_array(std::meta::nonstatic_data_members_of(^^Ports, std::meta::access_context::current()));

/**
 * @brief Assigns endpoint numbers and DPRAM buffers.
 *
 * IN and OUT numbers are independent counters starting at 1, assigned in member order and, within a function, in
 * the order of its K_ENDPOINTS. Buffers are consecutive 64-byte slots from K_DPRAM_FIRST_BUFFER_OFFSET.
 */
template <typename Ports>
consteval std::vector<EndpointPlan> computeEndpoints() {
    std::vector<EndpointPlan> out;
    uint8_t                   next_in        = 1;
    uint8_t                   next_out       = 1;
    uint16_t                  next_offset    = K_DPRAM_FIRST_BUFFER_OFFSET;
    uint8_t                   function_index = 0;

    template for (constexpr auto member : K_PORT_MEMBERS<Ports>) {
        using Function = [:std::meta::type_of(member):];

        for (size_t k = 0; k < Function::K_ENDPOINTS.size(); k++) {
            const EndpointSpec& spec   = Function::K_ENDPOINTS[k];
            const bool          is_in  = spec.direction == K_ENDPOINT_DIRECTION_IN;
            const uint8_t       number = is_in ? next_in++ : next_out++;

            out.push_back(EndpointPlan{
                .address           = static_cast<uint8_t>(number | spec.direction),
                .transfer_type     = spec.transfer_type,
                .max_packet_size   = spec.max_packet_size,
                .dpram_offset      = next_offset,
                .function_index    = function_index,
                .index_in_function = static_cast<uint8_t>(k),
            });
            next_offset = static_cast<uint16_t>(next_offset + K_ENDPOINT_BUFFER_SIZE);
        }
        function_index++;
    }
    return out;
}

/** @brief Interface numbers and string indices run consecutively in member order. */
template <typename Ports>
consteval std::vector<FunctionLayout> computeLayouts(std::span<const EndpointPlan> endpoints,
                                                     uint8_t                       first_function_string_index) {
    std::vector<FunctionLayout> out;
    uint8_t                     interface      = 0;
    uint8_t                     string         = first_function_string_index;
    uint8_t                     function_index = 0;

    template for (constexpr auto member : K_PORT_MEMBERS<Ports>) {
        using Function = [:std::meta::type_of(member):];

        FunctionLayout layout{};
        layout.first_interface    = interface;
        layout.first_string_index = string;
        for (const EndpointPlan& endpoint : endpoints) {
            if (endpoint.function_index == function_index) {
                layout.endpoint_addresses[endpoint.index_in_function] = endpoint.address;
            }
        }
        out.push_back(layout);

        interface = static_cast<uint8_t>(interface + Function::K_NUM_INTERFACES);
        string    = static_cast<uint8_t>(string + Function::K_NUM_STRINGS);
        function_index++;
    }
    return out;
}

template <DeviceConfig config, typename Ports>
consteval std::vector<uint8_t> buildConfigurationDescriptor(std::span<const FunctionLayout> layouts) {
    std::vector<uint8_t> functions;
    uint8_t              num_interfaces = 0;
    size_t               function_index = 0;

    template for (constexpr auto member : K_PORT_MEMBERS<Ports>) {
        using Function = [:std::meta::type_of(member):];

        const std::vector<uint8_t> slice = Function::buildDescriptor(layouts[function_index]);
        functions.insert(functions.end(), slice.begin(), slice.end());
        num_interfaces = static_cast<uint8_t>(num_interfaces + Function::K_NUM_INTERFACES);
        function_index++;
    }

    constexpr uint8_t K_HEADER_SIZE = 9;
    const uint16_t    total_length  = static_cast<uint16_t>(K_HEADER_SIZE + functions.size());

    std::vector<uint8_t> out{
        K_HEADER_SIZE,
        K_DESCRIPTOR_TYPE_CONFIGURATION,
        static_cast<uint8_t>(total_length & 0xFF),
        static_cast<uint8_t>(total_length >> 8),
        num_interfaces,
        1,                                                                 // bConfigurationValue
        0,                                                                 // iConfiguration
        static_cast<uint8_t>(0x80 | (config.self_powered ? 0x40 : 0x00)),  // bmAttributes
        static_cast<uint8_t>(config.max_power_ma / 2),                     // bMaxPower
    };
    out.insert(out.end(), functions.begin(), functions.end());
    return out;
}

template <DeviceConfig config>
consteval std::array<uint8_t, 18> buildDeviceDescriptor(uint8_t manufacturer_string, uint8_t product_string,
                                                        uint8_t serial_string) {
    return {
        18,                        // bLength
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
        static_cast<uint8_t>(config.device_version_bcd & 0xFF),
        static_cast<uint8_t>(config.device_version_bcd >> 8),
        manufacturer_string,
        product_string,
        serial_string,
        1,  // bNumConfigurations
    };
}

/// ------------------------------ Consistency helpers ------------------------------

/**
 * @brief Walks a descriptor chain and returns the total length its bLength bytes describe.
 *
 * Returns 0 for a malformed chain: a bLength that is impossible, or one that runs past the end. Comparing the
 * result against the real size proves every individual bLength is right, which the wTotalLength field alone
 * cannot, because that field is derived from the very bytes it would be checked against.
 */
consteval size_t descriptorChainLength(std::span<const uint8_t> descriptor) {
    size_t position = 0;
    while (position < descriptor.size()) {
        const uint8_t length = descriptor[position];
        if (length < 2) return 0;                             // every descriptor has at least bLength + bType
        if (position + length > descriptor.size()) return 0;  // runs past the end of the chain
        position += length;
    }
    return position;
}

template <typename Ports>
consteval uint8_t totalInterfaces() {
    uint8_t out = 0;
    template for (constexpr auto member : K_PORT_MEMBERS<Ports>) {
        using Function = [:std::meta::type_of(member):];
        out            = static_cast<uint8_t>(out + Function::K_NUM_INTERFACES);
    }
    return out;
}

template <typename Ports>
consteval size_t totalFunctionStrings() {
    size_t out = 0;
    template for (constexpr auto member : K_PORT_MEMBERS<Ports>) {
        using Function = [:std::meta::type_of(member):];
        out += Function::K_NUM_STRINGS;
    }
    return out;
}

template <typename Ports>
consteval bool everyMemberIsAUsbFunction() {
    bool out = true;
    template for (constexpr auto member : K_PORT_MEMBERS<Ports>) {
        using Function = [:std::meta::type_of(member):];
        if (!UsbFunction<Function>) out = false;
    }
    return out;
}

template <typename Ports>
consteval bool everyFunctionFitsTheLayout() {
    bool out = true;
    template for (constexpr auto member : K_PORT_MEMBERS<Ports>) {
        using Function = [:std::meta::type_of(member):];
        if (Function::K_ENDPOINTS.size() > K_MAX_ENDPOINTS_PER_FUNCTION) out = false;
    }
    return out;
}

}  // namespace detail

/// ------------------------------ The plan ------------------------------

/**
 * @brief Everything about the device's structure that is known at compile time.
 * @tparam config Board facts (VID/PID, power).
 * @tparam Ports  Struct whose non-static data members are the device's functions, in interface order.
 */
template <DeviceConfig config, typename Ports>
struct DevicePlan {
    static_assert(detail::everyMemberIsAUsbFunction<Ports>(),
                  "Every member of the ports struct must satisfy the UsbFunction concept");

    static constexpr DeviceConfig K_CONFIG = config;

    static constexpr size_t  K_NUM_FUNCTIONS        = detail::K_PORT_MEMBERS<Ports>.size();
    static constexpr uint8_t K_NUM_INTERFACES       = detail::totalInterfaces<Ports>();
    static constexpr size_t  K_NUM_FUNCTION_STRINGS = detail::totalFunctionStrings<Ports>();

    /// String descriptor indices. 0 is the language table; 1..3 are the device strings; functions follow.
    static constexpr uint8_t K_STRING_INDEX_MANUFACTURER   = 1;
    static constexpr uint8_t K_STRING_INDEX_PRODUCT        = 2;
    static constexpr uint8_t K_STRING_INDEX_SERIAL         = 3;
    static constexpr uint8_t K_FIRST_FUNCTION_STRING_INDEX = 4;
    static constexpr size_t  K_NUM_STRINGS                 = K_FIRST_FUNCTION_STRING_INDEX + K_NUM_FUNCTION_STRINGS;

    static constexpr std::span<const EndpointPlan> K_ENDPOINTS =
        std::define_static_array(detail::computeEndpoints<Ports>());
    static constexpr size_t K_NUM_ENDPOINTS = K_ENDPOINTS.size();

    static constexpr std::span<const FunctionLayout> K_LAYOUTS =
        std::define_static_array(detail::computeLayouts<Ports>(K_ENDPOINTS, K_FIRST_FUNCTION_STRING_INDEX));

    static constexpr std::span<const uint8_t> K_CONFIGURATION_DESCRIPTOR =
        std::define_static_array(detail::buildConfigurationDescriptor<config, Ports>(K_LAYOUTS));
    static constexpr std::array<uint8_t, 18> K_DEVICE_DESCRIPTOR = detail::buildDeviceDescriptor<config>(
        K_STRING_INDEX_MANUFACTURER, K_STRING_INDEX_PRODUCT, K_STRING_INDEX_SERIAL);

    /// Number of endpoints in each direction, for the static checks below and for runtime bookkeeping.
    static constexpr uint8_t K_NUM_IN_ENDPOINTS = [] {
        uint8_t n = 0;
        for (const EndpointPlan& ep : K_ENDPOINTS) n = static_cast<uint8_t>(n + (ep.isIn() ? 1 : 0));
        return n;
    }();
    static constexpr uint8_t K_NUM_OUT_ENDPOINTS = static_cast<uint8_t>(K_NUM_ENDPOINTS - K_NUM_IN_ENDPOINTS);

    /// ------------------------------ Structural checks ------------------------------
    static_assert(K_NUM_FUNCTIONS > 0, "A USB device needs at least one function");
    static_assert(K_NUM_IN_ENDPOINTS <= K_MAX_ENDPOINTS_PER_DIRECTION, "Too many IN endpoints for the controller");
    static_assert(K_NUM_OUT_ENDPOINTS <= K_MAX_ENDPOINTS_PER_DIRECTION, "Too many OUT endpoints for the controller");
    static_assert(K_DPRAM_FIRST_BUFFER_OFFSET + K_NUM_ENDPOINTS * K_ENDPOINT_BUFFER_SIZE <= K_DPRAM_SIZE,
                  "Endpoint buffers do not fit in USB DPRAM");
    static_assert(K_NUM_STRINGS <= 255, "Too many string descriptors");
    static_assert(detail::everyFunctionFitsTheLayout<Ports>(),
                  "A function declares more endpoints than FunctionLayout can carry");
    static_assert(detail::descriptorChainLength(K_CONFIGURATION_DESCRIPTOR) == K_CONFIGURATION_DESCRIPTOR.size(),
                  "Configuration descriptor chain is malformed: its bLength bytes do not tile it exactly");
    static_assert(K_CONFIGURATION_DESCRIPTOR[2] == (K_CONFIGURATION_DESCRIPTOR.size() & 0xFF) &&
                      K_CONFIGURATION_DESCRIPTOR[3] == (K_CONFIGURATION_DESCRIPTOR.size() >> 8),
                  "wTotalLength does not match the built configuration descriptor");
    static_assert(K_CONFIGURATION_DESCRIPTOR[4] == K_NUM_INTERFACES, "bNumInterfaces does not match the ports struct");
    static_assert(config.max_power_ma <= 500, "bMaxPower cannot represent more than 500 mA");
    static_assert(!config.self_powered || config.max_power_ma <= 100,
                  "A self-powered device should declare at most 100 mA from VBUS");
};

}  // namespace drivers::usb

#endif  // USBDESCRIPTORPLAN_H
