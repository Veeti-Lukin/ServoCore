// Tests for the descriptor builders. They compare whole descriptors byte by byte: a change there
// makes the device look different to every host, so it must be made on purpose.
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "drivers/usb/internal/usb_descriptors.h"

using namespace drivers::usb;

namespace {

constexpr DeviceConfig K_CONFIG{.vendor_id = 0x1234, .product_id = 0x5678};

std::vector<uint8_t> configurationDescriptor(const DeviceConfig& config, size_t num_ports) {
    std::array<uint8_t, K_MAX_CONFIGURATION_DESCRIPTOR_SIZE> buffer{};
    const std::span<const uint8_t> written = writeConfigurationDescriptor(config, num_ports, buffer);
    return std::vector<uint8_t>(written.begin(), written.end());
}

}  // namespace

TEST(UsbDescriptors, deviceDescriptorBytes) {
    const auto                 descriptor = makeDeviceDescriptor(K_CONFIG);
    const std::vector<uint8_t> expected   = {
        0x12, 0x01, 0x00, 0x02,  // length, type, USB 2.0
        0xEF, 0x02, 0x01,        // several functions in one device
        0x40,                    // packet size of endpoint 0
        0x34, 0x12, 0x78, 0x56,  // vendor and product ID
        0x00, 0x01,              // device version
        0x01, 0x02, 0x03,        // manufacturer, product and serial number strings
        0x01,                    // one configuration
    };
    EXPECT_EQ(std::vector<uint8_t>(descriptor.begin(), descriptor.end()), expected);
}

TEST(UsbDescriptors, powerAttributesFollowConfig) {
    const std::vector<uint8_t> bus_powered = configurationDescriptor(
        {.vendor_id = 1, .product_id = 1, .self_powered = false, .max_power_ma = 250}, 1);
    EXPECT_EQ(bus_powered[7], 0x80);  // bmAttributes: bus powered
    EXPECT_EQ(bus_powered[8], 125);   // bMaxPower in 2 mA units
    const std::vector<uint8_t> self_powered = configurationDescriptor(K_CONFIG, 1);
    EXPECT_EQ(self_powered[7], 0xC0);
    EXPECT_EQ(self_powered[8], 50);
}

// Port 1, because in port 0 a number that ignores the port index would still look right.
TEST(UsbDescriptors, portDescriptorBytes) {
    const auto                 block  = makeCdcPortDescriptor(1);
    const std::vector<uint8_t> golden = {
        0x08, 0x0B, 0x02, 0x02, 0x02, 0x02, 0x01, 0x05,        // IAD
        0x09, 0x04, 0x02, 0x00, 0x01, 0x02, 0x02, 0x01, 0x05,  // communication interface
        0x05, 0x24, 0x00, 0x10, 0x01,                          // header functional
        0x05, 0x24, 0x01, 0x00, 0x03,                          // call management functional
        0x04, 0x24, 0x02, 0x02,                                // ACM functional
        0x05, 0x24, 0x06, 0x02, 0x03,                          // union functional
        0x07, 0x05, 0x83, 0x03, 0x08, 0x00, 0x10,              // notification endpoint
        0x09, 0x04, 0x03, 0x00, 0x02, 0x0A, 0x00, 0x00, 0x00,  // data interface
        0x07, 0x05, 0x04, 0x02, 0x40, 0x00, 0x00,              // data OUT endpoint
        0x07, 0x05, 0x84, 0x02, 0x40, 0x00, 0x00,              // data IN endpoint
    };
    EXPECT_EQ(std::vector<uint8_t>(block.begin(), block.end()), golden);
}

TEST(UsbDescriptors, configurationHoldsAHeaderAndOneBlockPerPort) {
    const std::vector<uint8_t> d             = configurationDescriptor(K_CONFIG, 2);
    const std::vector<uint8_t> golden_header = {0x09, 0x02, 0x8D, 0x00, 0x04, 0x01, 0x00, 0xC0, 0x32};
    EXPECT_EQ(d.size(), 9u + 2 * 66);
    EXPECT_EQ(std::vector<uint8_t>(d.begin(), d.begin() + 9), golden_header);
    // Second port's IAD starts right after the first port's 66 bytes and names interface 2 and string 5.
    EXPECT_EQ(d[9 + 66 + 0], 0x08);
    EXPECT_EQ(d[9 + 66 + 1], K_DESCRIPTOR_TYPE_INTERFACE_ASSOCIATION);
    EXPECT_EQ(d[9 + 66 + 2], 2);
    EXPECT_EQ(d[9 + 66 + 7], 5);
}
