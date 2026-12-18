// Tests for the fixed CDC port layout and the descriptor builders. The runtime tests pin the produced bytes as
// golden vectors so that any change to the descriptor layout is a deliberate one.
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "drivers/usb/usb_descriptors.h"

using namespace drivers::usb;

namespace {

constexpr DeviceConfig K_CONFIG{.vendor_id = 0x1234, .product_id = 0x5678};

std::vector<uint8_t> configurationDescriptor(const DeviceConfig& config, size_t num_ports) {
    std::array<uint8_t, K_MAX_CONFIGURATION_DESCRIPTOR_SIZE> buffer{};
    const size_t length = writeConfigurationDescriptor(config, num_ports, buffer);
    return std::vector<uint8_t>(buffer.begin(), buffer.begin() + static_cast<long>(length));
}

// Walk a configuration descriptor and check that its sub-descriptors tile it exactly.
bool descriptorChainTiles(std::span<const uint8_t> d, int* count = nullptr) {
    size_t offset = 0;
    int    n      = 0;
    while (offset < d.size()) {
        if (d[offset] < 2) return false;
        offset += d[offset];
        n++;
    }
    if (count) *count = n;
    return offset == d.size();
}

std::vector<uint8_t> endpointAddresses(std::span<const uint8_t> d) {
    std::vector<uint8_t> out;
    for (size_t offset = 0; offset + 2 < d.size(); offset += d[offset]) {
        if (d[offset + 1] == K_DESCRIPTOR_TYPE_ENDPOINT) out.push_back(d[offset + 2]);
    }
    return out;
}

}  // namespace

/// ------------------------------ layout ------------------------------

TEST(UsbLayout, portNumbersFollowFromTheIndex) {
    EXPECT_EQ(controlInterface(0), 0);
    EXPECT_EQ(dataInterface(0), 1);
    EXPECT_EQ(controlInterface(1), 2);
    EXPECT_EQ(dataInterface(1), 3);
    EXPECT_EQ(portOfInterface(2), 1);
    EXPECT_EQ(portOfInterface(3), 1);

    EXPECT_EQ(notificationEndpoint(0), 1);
    EXPECT_EQ(dataEndpoint(0), 2);
    EXPECT_EQ(notificationEndpoint(1), 3);
    EXPECT_EQ(dataEndpoint(1), 4);

    EXPECT_EQ(portNameString(0), 4);
    EXPECT_EQ(portNameString(1), 5);
}

TEST(UsbLayout, portBuffersAreConsecutiveSlotsAfterTheControllerArea) {
    EXPECT_EQ(bufferOffset(0, PortBuffer::notification), 0x180);
    EXPECT_EQ(bufferOffset(0, PortBuffer::data_out), 0x180 + 64);
    EXPECT_EQ(bufferOffset(0, PortBuffer::data_in), 0x180 + 128);
    EXPECT_EQ(bufferOffset(1, PortBuffer::notification), 0x180 + 192);
}

TEST(UsbLayout, onlyControllerReadablePinsCanSenseVbus) {
    EXPECT_TRUE(isValidVbusDetectPin(-1)) << "no VBUS sense";
    for (int pin : {1, 4, 7, 22, 25, 28}) EXPECT_TRUE(isValidVbusDetectPin(pin)) << "GPIO " << pin;
    for (int pin : {0, 2, 3, 24, 26, -2}) EXPECT_FALSE(isValidVbusDetectPin(pin)) << "GPIO " << pin;
}

TEST(UsbLayout, powerConfigIsChecked) {
    EXPECT_TRUE(isValidConfig(K_CONFIG));
    EXPECT_FALSE(isValidConfig({.vendor_id = 1, .product_id = 1, .self_powered = true, .max_power_ma = 200}));
    EXPECT_TRUE(isValidConfig({.vendor_id = 1, .product_id = 1, .self_powered = false, .max_power_ma = 500}));
    EXPECT_FALSE(isValidConfig({.vendor_id = 1, .product_id = 1, .self_powered = false, .max_power_ma = 502}));
}

/// ------------------------------ descriptors ------------------------------

TEST(UsbDescriptors, deviceDescriptorCarriesConfig) {
    const auto d = makeDeviceDescriptor(K_CONFIG);
    EXPECT_EQ(d[0], 18);
    EXPECT_EQ(d[8], 0x34);
    EXPECT_EQ(d[9], 0x12);  // idVendor
    EXPECT_EQ(d[10], 0x78);
    EXPECT_EQ(d[11], 0x56);  // idProduct
    EXPECT_EQ(d[12], K_DEVICE_VERSION_BCD & 0xFF);
    EXPECT_EQ(d[13], K_DEVICE_VERSION_BCD >> 8);  // bcdDevice
    EXPECT_EQ(d[4], 0xEF);
    EXPECT_EQ(d[5], 0x02);
    EXPECT_EQ(d[6], 0x01);  // IAD composite
    EXPECT_EQ(d[14], K_STRING_INDEX_MANUFACTURER);
    EXPECT_EQ(d[15], K_STRING_INDEX_PRODUCT);
    EXPECT_EQ(d[16], K_STRING_INDEX_SERIAL);
}

TEST(UsbDescriptors, configurationDescriptorChainTilesExactly) {
    int count = 0;
    EXPECT_TRUE(descriptorChainTiles(configurationDescriptor(K_CONFIG, 1), &count));
    EXPECT_EQ(count, 11);  // config + IAD + 2 interfaces + 4 functional + 3 endpoints
    EXPECT_TRUE(descriptorChainTiles(configurationDescriptor(K_CONFIG, 2), &count));
    EXPECT_EQ(count, 21);
    EXPECT_TRUE(descriptorChainTiles(configurationDescriptor(K_CONFIG, K_MAX_CDC_PORTS)));
}

TEST(UsbDescriptors, endpointAddressesFollowTheLayoutAndAreUnique) {
    const std::vector<uint8_t> addresses = endpointAddresses(configurationDescriptor(K_CONFIG, 2));
    EXPECT_EQ(addresses, (std::vector<uint8_t>{0x81, 0x02, 0x82, 0x83, 0x04, 0x84}));
}

TEST(UsbDescriptors, interfaceNumbersAreConsecutive) {
    const std::vector<uint8_t> d        = configurationDescriptor(K_CONFIG, 2);
    uint8_t                    expected = 0;
    for (size_t offset = 0; offset + 2 < d.size(); offset += d[offset]) {
        if (d[offset + 1] == K_DESCRIPTOR_TYPE_INTERFACE) {
            EXPECT_EQ(d[offset + 2], expected++);
        }
    }
    EXPECT_EQ(expected, 4);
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

// Golden vector for port 0. If this changes, the device will look different to every host: change it on purpose.
TEST(UsbDescriptors, cdcPortGoldenBytes) {
    const auto                 block  = makeCdcPortDescriptor(0);
    const std::vector<uint8_t> golden = {
        0x08, 0x0B, 0x00, 0x02, 0x02, 0x02, 0x01, 0x04,        // IAD
        0x09, 0x04, 0x00, 0x00, 0x01, 0x02, 0x02, 0x01, 0x04,  // communication interface
        0x05, 0x24, 0x00, 0x10, 0x01,                          // header functional
        0x05, 0x24, 0x01, 0x00, 0x01,                          // call management functional
        0x04, 0x24, 0x02, 0x02,                                // ACM functional
        0x05, 0x24, 0x06, 0x00, 0x01,                          // union functional
        0x07, 0x05, 0x81, 0x03, 0x08, 0x00, 0x10,              // notification endpoint
        0x09, 0x04, 0x01, 0x00, 0x02, 0x0A, 0x00, 0x00, 0x00,  // data interface
        0x07, 0x05, 0x02, 0x02, 0x40, 0x00, 0x00,              // data OUT endpoint
        0x07, 0x05, 0x82, 0x02, 0x40, 0x00, 0x00,              // data IN endpoint
    };
    EXPECT_EQ(std::vector<uint8_t>(block.begin(), block.end()), golden);
}

TEST(UsbDescriptors, twoPortConfigurationHeaderGoldenBytes) {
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
