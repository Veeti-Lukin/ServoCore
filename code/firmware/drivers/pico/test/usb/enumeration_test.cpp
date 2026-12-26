// Enumeration tests: the device driven by a simulated host through the full control-transfer sequence.
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "drivers/usb/UsbSerialPort.h"
#include "drivers/usb/UsbDevice.h"
#include "fake_hardware.h"
#include "fake_host.h"
#include "hardware/gpio.h"
#include "hardware/structs/usb.h"
#include "hardware/structs/usb_dpram.h"

using namespace drivers::usb;

namespace {

// The host sees at most 31 characters: a string descriptor of 2 + 62 = 64 bytes, exactly one full packet.
constexpr const char* K_LONG_PRODUCT         = "0123456789012345678901234567890 this part does not fit";
constexpr const char* K_LONG_PRODUCT_AS_SEEN = "0123456789012345678901234567890";

constexpr DeviceConfig K_CONFIG{
    .vendor_id                = 0x2E8A,
    .product_id               = 0x000A,
    .pretty_manufacturer_name = "Veeti Lukin",
    .pretty_product_name      = K_LONG_PRODUCT,
};

using Ports = std::array<UsbSerialPort, 2>;

std::string utf16leToAscii(const std::vector<uint8_t>& descriptor) {
    std::string out;
    for (size_t i = 2; i + 1 < descriptor.size(); i += 2) out += static_cast<char>(descriptor[i]);
    return out;
}

class Enumeration : public ::testing::Test {
protected:
    Enumeration() {
        fake_hardware::reset();
        device.init();
    }

    Ports     ports{UsbSerialPort("Protocol"), UsbSerialPort("Debug")};
    UsbDevice device{K_CONFIG, {&ports[0], &ports[1]}};
    FakeHost  host{device};
};

}  // namespace

TEST_F(Enumeration, initBringsUpControllerAndConnectsWithoutVbusSense) {
    EXPECT_TRUE(usb_hw->main_ctrl & USB_MAIN_CTRL_CONTROLLER_EN_BITS);
    EXPECT_TRUE(usb_hw->sie_ctrl & USB_SIE_CTRL_PULLUP_EN_BITS) << "no VBUS pin: must connect unconditionally";
    std::set<uint32_t> buffers;
    for (size_t port = 0; port < 2; port++) {
        struct Expected {
            uint32_t control;
            uint8_t  type;
        };
        const Expected expected[] = {
            {usb_dpram->ep_ctrl[notificationEndpoint(port) - 1].in, K_TRANSFER_TYPE_INTERRUPT},
            {usb_dpram->ep_ctrl[dataEndpoint(port) - 1].out, K_TRANSFER_TYPE_BULK},
            {usb_dpram->ep_ctrl[dataEndpoint(port) - 1].in, K_TRANSFER_TYPE_BULK},
        };
        for (const Expected& e : expected) {
            EXPECT_TRUE(e.control & EP_CTRL_ENABLE_BITS) << "port " << port;
            EXPECT_TRUE(e.control & EP_CTRL_INTERRUPT_PER_BUFFER) << "port " << port;
            EXPECT_EQ((e.control >> EP_CTRL_BUFFER_TYPE_LSB) & 0x3, e.type);

            const uint32_t buffer = e.control & 0xFFFF;
            EXPECT_GE(buffer, offsetof(usb_device_dpram_t, epx_data)) << "would overwrite the controller's own data";
            EXPECT_EQ(buffer % K_MAX_PACKET_SIZE, 0u);
            buffers.insert(buffer);
        }
    }
    EXPECT_EQ(buffers.size(), 6u) << "every endpoint needs a buffer of its own";
}

TEST_F(Enumeration, deviceDescriptorIsServed) {
    const std::vector<uint8_t> d = host.getDescriptor(K_DESCRIPTOR_TYPE_DEVICE, 0, 64);
    ASSERT_EQ(d.size(), 18u);
    const auto expected = makeDeviceDescriptor(K_CONFIG);
    EXPECT_EQ(std::vector<uint8_t>(expected.begin(), expected.end()), d);
}

TEST_F(Enumeration, setAddressTakesEffectOnlyAfterStatusStage) {
    host.sendSetup(FakeHost::K_OUT_DEVICE, K_REQUEST_SET_ADDRESS, 7, 0, 0);
    EXPECT_EQ(usb_hw->dev_addr_ctrl, 0u) << "address applied before the status stage";
    host.collectIn(0);
    EXPECT_TRUE(host.in_pids[0].back()) << "status stage must be DATA1";
    EXPECT_EQ(usb_hw->dev_addr_ctrl, 7u);
}

TEST_F(Enumeration, abandonedSetAddressIsNotAppliedByALaterRequest) {
    host.sendSetup(FakeHost::K_OUT_DEVICE, K_REQUEST_SET_ADDRESS, 7, 0, 0);  // no status stage follows
    host.setConfiguration(1);
    EXPECT_EQ(usb_hw->dev_addr_ctrl, 0u);
}

TEST_F(Enumeration, busResetDuringSetAddressWinsOverItsStatusStage) {
    host.sendSetup(FakeHost::K_OUT_DEVICE, K_REQUEST_SET_ADDRESS, 7, 0, 0);
    usb_hw->buf_status = 1u << 0;  // the status packet was collected, and the reset came before the interrupt ran
    host.fireInterrupt(USB_INTS_BUS_RESET_BITS | USB_INTS_BUFF_STATUS_BITS);
    EXPECT_EQ(usb_hw->dev_addr_ctrl, 0u);
}

// The lowest bit means "self-powered" for the device but "halted" for an endpoint.
TEST_F(Enumeration, onlyTheDeviceReportsItselfAsSelfPowered) {
    host.enumerate();
    const auto getStatus = [this](uint8_t request_type, uint16_t index) {
        return host.controlTransferIn(request_type, K_REQUEST_GET_STATUS, 0, index, 2);
    };
    EXPECT_EQ(getStatus(FakeHost::K_IN_DEVICE, 0), (std::vector<uint8_t>{1, 0}));
    EXPECT_EQ(getStatus(0x82, dataEndpoint(0)), (std::vector<uint8_t>{0, 0}));
}

TEST_F(Enumeration, configurationDescriptorIsSentInFullOverSeveralPackets) {
    std::vector<int>           sizes;
    const std::vector<uint8_t> d = host.getDescriptor(K_DESCRIPTOR_TYPE_CONFIGURATION, 0, 255, 0, &sizes);
    std::array<uint8_t, K_MAX_CONFIGURATION_DESCRIPTOR_SIZE> buffer{};
    const auto expected = writeConfigurationDescriptor(K_CONFIG, 2, buffer);
    ASSERT_EQ(d.size(), 9u + 2 * 66);
    EXPECT_EQ(std::vector<uint8_t>(expected.begin(), expected.end()), d);
    EXPECT_EQ(sizes, (std::vector<int>{64, 64, 13}));
    // Data starts with DATA1 and alternates; the host ignores a packet with the wrong one as a repeat.
    EXPECT_EQ(host.in_pids[0], (std::vector<bool>{true, false, true}));
}

TEST_F(Enumeration, controlOutDataStageExpectsData1) {
    host.enumerate();
    host.sendSetup(FakeHost::K_OUT_CLASS_ITF, cdc::K_REQUEST_SET_LINE_CODING, 0, 0, 7);
    ASSERT_TRUE(FakeHost::outArmed(0));
    EXPECT_TRUE(FakeHost::outExpectsData1(0)) << "first packet after SETUP is always DATA1";
    // Status stage after an IN data stage is a DATA1 OUT as well.
    host.sendSetup(FakeHost::K_IN_DEVICE, K_REQUEST_GET_DESCRIPTOR, K_DESCRIPTOR_TYPE_DEVICE << 8, 0, 18);
    host.collectIn(0);
    ASSERT_TRUE(FakeHost::outArmed(0));
    EXPECT_TRUE(FakeHost::outExpectsData1(0));
}

// The host may send its next request before the interrupt has handled the end of the previous one.
TEST_F(Enumeration, requestArrivingWithTheEndOfThePreviousOneIsServedInFull) {
    host.sendSetup(FakeHost::K_IN_DEVICE, K_REQUEST_GET_DESCRIPTOR, K_DESCRIPTOR_TYPE_DEVICE << 8, 0, 18);
    host.collectIn(0);
    ASSERT_TRUE(FakeHost::outArmed(0)) << "waiting for the status stage";

    usb_dpram->ep_buf_ctrl[0].out = 0;  // the controller has taken the zero-length status packet...
    usb_hw->buf_status            = 1u << 1;
    host.pending_interrupts      = USB_INTS_BUFF_STATUS_BITS;  // ...and raises it together with the next SETUP
    const std::vector<uint8_t> d  = host.getDescriptor(K_DESCRIPTOR_TYPE_CONFIGURATION, 0, 255);
    EXPECT_EQ(d.size(), K_CONFIGURATION_HEADER_SIZE + 2 * K_CDC_PORT_DESCRIPTOR_SIZE);
}

// The host may give up on a request before it has collected the answer. It must not get that old answer later, in place
// of the confirmation of its next request.
TEST_F(Enumeration, answerToAnAbandonedRequestIsNotSentToTheNextOne) {
    host.enumerate();
    host.sendSetup(FakeHost::K_IN_DEVICE, K_REQUEST_GET_DESCRIPTOR, K_DESCRIPTOR_TYPE_DEVICE << 8, 0, 18);
    ASSERT_TRUE(FakeHost::inArmed(0)) << "the answer is waiting, and the host never collects it";

    host.sendSetup(FakeHost::K_OUT_CLASS_ITF, cdc::K_REQUEST_SET_LINE_CODING, 0, 0, 7);
    EXPECT_FALSE(FakeHost::inArmed(0)) << "nothing to send until the line coding has arrived";
    EXPECT_TRUE(FakeHost::outArmed(0));
}

TEST_F(Enumeration, hostAskingForOnlyNineBytesGetsExactlyNine) {
    std::vector<int>           sizes;
    const std::vector<uint8_t> d = host.getDescriptor(K_DESCRIPTOR_TYPE_CONFIGURATION, 0, 9, 0, &sizes);
    EXPECT_EQ(d.size(), 9u);
    EXPECT_EQ(sizes, (std::vector<int>{9}));
}

TEST_F(Enumeration, longNameIsCutToOneFullPacketFollowedByAnEmptyOne) {
    std::vector<int>           sizes;
    const std::vector<uint8_t> d = host.getDescriptor(K_DESCRIPTOR_TYPE_STRING, K_STRING_INDEX_PRODUCT,
                                                       255, K_LANGUAGE_ID_ENGLISH_US, &sizes);
    EXPECT_EQ(d.size(), 64u);
    EXPECT_EQ(sizes, (std::vector<int>{64, 0})) << "64 of the 255 bytes asked for: an empty packet must mark the end";
    EXPECT_EQ(utf16leToAscii(d), K_LONG_PRODUCT_AS_SEEN);
}

TEST_F(Enumeration, zeroLengthRequestEndsWithDeviceToHostStatus) {
    std::vector<int> sizes;
    host.getDescriptor(K_DESCRIPTOR_TYPE_DEVICE, 0, 0, 0, &sizes);
    EXPECT_EQ(sizes, (std::vector<int>{0})) << "asked for 0 bytes: only the empty confirmation packet follows";
}

TEST_F(Enumeration, stringDescriptorsIncludeLanguageNamesAndUniqueIdSerial) {
    const std::vector<uint8_t> lang = host.getDescriptor(K_DESCRIPTOR_TYPE_STRING, 0, 255);
    EXPECT_EQ(lang, (std::vector<uint8_t>{0x04, 0x03, 0x09, 0x04}));

    EXPECT_EQ(utf16leToAscii(host.getDescriptor(K_DESCRIPTOR_TYPE_STRING, 1, 255, 0x0409)), "Veeti Lukin");
    EXPECT_EQ(utf16leToAscii(host.getDescriptor(K_DESCRIPTOR_TYPE_STRING, 3, 255, 0x0409)), "E66138528B123456")
        << "serial must come from the chip unique ID";
    EXPECT_EQ(utf16leToAscii(host.getDescriptor(K_DESCRIPTOR_TYPE_STRING, 4, 255, 0x0409)), "Protocol");
    EXPECT_EQ(utf16leToAscii(host.getDescriptor(K_DESCRIPTOR_TYPE_STRING, 5, 255, 0x0409)), "Debug");

    host.getDescriptor(K_DESCRIPTOR_TYPE_STRING, 6, 255, 0x0409);
    EXPECT_TRUE(host.controlIsStalled()) << "unknown string index must stall";
}

TEST_F(Enumeration, setConfigurationConfiguresDeviceAndArmsBothPortsForReception) {
    host.enumerate();
    EXPECT_TRUE(device.isConfigured());
    EXPECT_TRUE(FakeHost::outArmed(dataEndpoint(0))) << "port 0 data OUT not armed";
    EXPECT_TRUE(FakeHost::outArmed(dataEndpoint(1))) << "port 1 data OUT not armed";
    EXPECT_FALSE(FakeHost::inArmed(dataEndpoint(0))) << "nothing to send yet";
}

TEST_F(Enumeration, unsupportedRequestsStall) {
    host.sendSetup(FakeHost::K_IN_DEVICE, 0x7F, 0, 0, 8);
    EXPECT_TRUE(host.controlIsStalled());

    host.getDescriptor(K_DESCRIPTOR_TYPE_DEVICE_QUALIFIER, 0, 10);
    EXPECT_TRUE(host.controlIsStalled()) << "full-speed-only device stalls the device qualifier";

    // Class requests for an interface nobody owns.
    host.sendSetup(FakeHost::K_IN_CLASS_ITF, cdc::K_REQUEST_GET_LINE_CODING, 0, 9, 7);
    EXPECT_TRUE(host.controlIsStalled());
    host.setControlLineState(9, true);
    EXPECT_TRUE(host.controlIsStalled());
    host.setLineCoding(9, 9600);
    EXPECT_TRUE(host.controlIsStalled());
}

TEST_F(Enumeration, busResetClearsAddressAndConfiguration) {
    host.enumerate();
    ASSERT_TRUE(device.isConfigured());
    host.busReset();
    EXPECT_EQ(usb_hw->dev_addr_ctrl, 0u);
    EXPECT_FALSE(device.isConfigured());
    // The device must enumerate again cleanly afterwards.
    host.enumerate();
    EXPECT_TRUE(device.isConfigured());
}

TEST_F(Enumeration, suspendAndResumeAreTracked) {
    host.enumerate();
    host.suspend();
    EXPECT_TRUE(device.isSuspended());
    EXPECT_TRUE(device.isConfigured()) << "suspend does not unconfigure";
    host.resume();
    EXPECT_FALSE(device.isSuspended());
    host.suspend();
    host.getDescriptor(K_DESCRIPTOR_TYPE_DEVICE, 0, 18);
    EXPECT_FALSE(device.isSuspended()) << "any SETUP traffic means the bus is active again";
}

// The controller reads the VBUS pin itself and applies the pull-up only while VBUS is there.
class EnumerationWithVbusPin : public ::testing::Test {
protected:
    EnumerationWithVbusPin() {
        fake_hardware::reset();
        device.init();
    }

    static constexpr uint8_t K_VBUS_PIN = 22;
    Ports                    ports{UsbSerialPort("Protocol"), UsbSerialPort("Debug")};
    UsbDevice                device{K_CONFIG, {&ports[0], &ports[1]}, K_VBUS_PIN};
    FakeHost                 host{device};
};

TEST_F(EnumerationWithVbusPin, theControllerGetsThePin) {
    EXPECT_EQ(fake_hardware::gpioFunction(K_VBUS_PIN), GPIO_FUNC_USB) << "pin must be muxed to the controller";
    EXPECT_EQ(usb_hw->pwr & USB_USB_PWR_VBUS_DETECT_OVERRIDE_EN_BITS, 0u) << "override would defeat the pin";
    EXPECT_TRUE(usb_hw->sie_ctrl & USB_SIE_CTRL_PULLUP_EN_BITS)
        << "pull-up is requested up front; the controller only applies it while VBUS_DETECTED";
    EXPECT_FALSE(usb_hw->inte & USB_INTS_VBUS_DETECT_BITS)
        << "VBUS_DETECT stays set while VBUS is present, so its interrupt would never stop firing";
}

TEST_F(EnumerationWithVbusPin, pullingTheCableEndsTheSession) {
    host.plugIn();
    host.enumerate();
    host.openPort(0);
    EXPECT_TRUE(ports[0].isConnected());

    host.unplug();
    EXPECT_FALSE(device.isConfigured());
    EXPECT_FALSE(ports[0].isConnected());
    EXPECT_EQ(usb_hw->dev_addr_ctrl, 0u);
    EXPECT_TRUE(usb_hw->sie_ctrl & USB_SIE_CTRL_PULLUP_EN_BITS) << "software must not touch the pull-up: the controller gates it";

    host.plugIn();
    host.enumerate();
    EXPECT_TRUE(device.isConfigured());
}

/// ------------------------------ constructor input checks ------------------------------

TEST(UsbDeviceInputs, onlyControllerReadablePinsCanSenseVbus) {
    Ports ports{UsbSerialPort("Protocol"), UsbSerialPort("Debug")};
    EXPECT_NO_THROW(UsbDevice(K_CONFIG, {&ports[0], &ports[1]}, std::nullopt));
    for (uint8_t pin : {1, 4, 7, 22, 25, 28}) {
        EXPECT_NO_THROW(UsbDevice(K_CONFIG, {&ports[0], &ports[1]}, pin)) << "GPIO " << int{pin};
    }
    for (uint8_t pin : {0, 2, 3, 24, 26}) {
        EXPECT_THROW(UsbDevice(K_CONFIG, {&ports[0], &ports[1]}, pin), std::logic_error) << "GPIO " << int{pin};
    }
}

TEST(UsbDeviceInputs, portsMustNotBeNull) {
    UsbSerialPort port("Protocol");
    EXPECT_THROW(UsbDevice(K_CONFIG, {&port, nullptr}), std::logic_error);
}

TEST(UsbDeviceInputs, powerIsLimited) {
    Ports      ports{UsbSerialPort("Protocol"), UsbSerialPort("Debug")};
    const auto make = [&ports](bool self_powered, uint16_t max_power_ma) {
        UsbDevice({.vendor_id = 1, .product_id = 1, .self_powered = self_powered, .max_power_ma = max_power_ma},
                  {&ports[0], &ports[1]});
    };
    EXPECT_NO_THROW(make(true, 100));
    EXPECT_THROW(make(true, 102), std::logic_error);
    EXPECT_NO_THROW(make(false, 500));
    EXPECT_THROW(make(false, 502), std::logic_error);
}

/// ------------------------------ requests for things that do not exist ------------------------------

TEST_F(Enumeration, unknownConfigurationIsRejectedAndChangesNothing) {
    host.enumerate();
    host.setConfiguration(2);
    EXPECT_TRUE(host.controlIsStalled());
    EXPECT_TRUE(device.isConfigured());
    host.getDescriptor(K_DESCRIPTOR_TYPE_CONFIGURATION, 1, 9);
    EXPECT_TRUE(host.controlIsStalled());
}

TEST_F(Enumeration, requestsForMissingInterfacesAreRejected) {
    host.enumerate();
    EXPECT_EQ(host.controlTransferIn(0x81, K_REQUEST_GET_INTERFACE, 0, 3, 1), std::vector<uint8_t>{0});
    EXPECT_EQ(host.controlTransferIn(0x81, K_REQUEST_GET_STATUS, 0, 3, 2), (std::vector<uint8_t>{0, 0}));
    host.controlTransferIn(0x81, K_REQUEST_GET_INTERFACE, 0, 4, 1);
    EXPECT_TRUE(host.controlIsStalled());
    host.controlTransferIn(0x81, K_REQUEST_GET_STATUS, 0, 4, 2);
    EXPECT_TRUE(host.controlIsStalled());
    host.controlTransferOut(0x01, K_REQUEST_SET_INTERFACE, 0, 4);
    EXPECT_TRUE(host.controlIsStalled());
    host.controlTransferOut(0x01, K_REQUEST_SET_INTERFACE, 1, 1);
    EXPECT_TRUE(host.controlIsStalled()) << "interfaces have only variant 0";
}

TEST_F(Enumeration, requestsForMissingEndpointsAndFeaturesAreRejected) {
    host.enumerate();
    EXPECT_FALSE(host.endpointReportsHalt(0x00));
    host.controlTransferIn(0x82, K_REQUEST_GET_STATUS, 0, 0x05, 2);
    EXPECT_TRUE(host.controlIsStalled());
    host.haltEndpoint(0x01);
    EXPECT_TRUE(host.controlIsStalled()) << "endpoint 1 only exists as IN";
    host.clearEndpointHalt(0x05);
    EXPECT_TRUE(host.controlIsStalled());
    host.controlTransferOut(FakeHost::K_OUT_DEVICE, K_REQUEST_SET_FEATURE, 1, 0);
    EXPECT_TRUE(host.controlIsStalled()) << "the device cannot wake up the host";
}

TEST_F(Enumeration, portsDoNotExistBeforeTheDeviceIsConfigured) {
    host.setAddress(5);
    host.setControlLineState(0, true);
    EXPECT_TRUE(host.controlIsStalled());
    host.haltEndpoint(dataEndpoint(0));
    EXPECT_TRUE(host.controlIsStalled());
    EXPECT_FALSE(host.endpointReportsHalt(0x00)) << "endpoint 0 always exists";
}
