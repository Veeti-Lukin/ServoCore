// Serial port tests: the ports seen through BufferedSerialCommunicationInterface.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <vector>

#include "drivers/interfaces/BufferedSerialCommunicationInterface.h"
#include "drivers/usb/UsbDevice.h"
#include "drivers/usb/UsbSerialPort.h"
#include "fake_hardware.h"
#include "fake_host.h"
#include "hardware/irq.h"
#include "hardware/structs/usb.h"
#include "hardware/structs/usb_dpram.h"
#include "pico/time.h"

using namespace drivers::usb;

namespace {

constexpr size_t       K_RING_CAPACITY = UsbSerialPort::K_BUFFER_SIZE - 1;
constexpr DeviceConfig K_CONFIG{.vendor_id = 0x2E8A, .product_id = 0x000A};
// Port 0 and 1 data endpoints and control interfaces, from the fixed layout in usb_descriptors.h.
constexpr uint8_t K_PORT0_OUT = dataEndpoint(0), K_PORT0_IN = dataEndpoint(0);
constexpr uint8_t K_PORT1_OUT = dataEndpoint(1), K_PORT1_IN = dataEndpoint(1);
constexpr uint8_t K_PORT0_CONTROL_INTERFACE = controlInterface(0), K_PORT1_CONTROL_INTERFACE = controlInterface(1);

std::string toString(const std::vector<uint8_t>& v) { return std::string(v.begin(), v.end()); }

class SerialPort : public ::testing::Test {
protected:
    SerialPort() {
        fake_hardware::reset();
        device.init();
        host.enumerate();
    }

    // Collect everything the device has queued on an IN endpoint, packet by packet.
    std::vector<uint8_t> drainIn(uint8_t endpoint, std::vector<int>* sizes = nullptr) {
        std::vector<uint8_t> all;
        for (int guard = 0; guard < 64 && FakeHost::inArmed(endpoint); guard++) {
            std::vector<uint8_t> packet = host.collectIn(endpoint);
            if (sizes) sizes->push_back(static_cast<int>(packet.size()));
            all.insert(all.end(), packet.begin(), packet.end());
        }
        return all;
    }

    static void transmitText(drivers::interfaces::BufferedSerialCommunicationInterface* port, std::string text) {
        port->transmitBytes(std::span<uint8_t>(reinterpret_cast<uint8_t*>(text.data()), text.size()));
    }

    std::array<UsbSerialPort, 2> ports{UsbSerialPort("Protocol"),
                                       UsbSerialPort("Debug", WhenNotConnected::queue_latest)};
    UsbDevice                    device{K_CONFIG, {&ports[0], &ports[1]}};
    FakeHost                     host{device};
    // The ports as the rest of the firmware sees them.
    drivers::interfaces::BufferedSerialCommunicationInterface* port0 = &ports[0];
    drivers::interfaces::BufferedSerialCommunicationInterface* port1 = &ports[1];
};

}  // namespace

/// ------------------------------ class requests ------------------------------

TEST_F(SerialPort, lineCodingRoundTrips) {
    const auto readLineCoding = [this](uint8_t control_interface) {
        const std::vector<uint8_t> bytes = host.controlTransferIn(
            FakeHost::K_IN_CLASS_ITF, cdc::K_REQUEST_GET_LINE_CODING, 0, control_interface, sizeof(cdc::LineCoding));
        cdc::LineCoding line_coding{};
        EXPECT_EQ(bytes.size(), sizeof(line_coding));
        memcpy(&line_coding, bytes.data(), std::min(bytes.size(), sizeof(line_coding)));
        return line_coding;
    };

    host.setLineCoding(K_PORT0_CONTROL_INTERFACE, 9600, 7);
    EXPECT_FALSE(host.controlIsStalled());

    const cdc::LineCoding port0_coding = readLineCoding(K_PORT0_CONTROL_INTERFACE);
    EXPECT_EQ(uint32_t{port0_coding.baud_rate}, 9600u);
    EXPECT_EQ(port0_coding.data_bits, 7);
    EXPECT_EQ(uint32_t{readLineCoding(K_PORT1_CONTROL_INTERFACE).baud_rate}, 115200u)
        << "must not leak to the other port";
}

TEST_F(SerialPort, controlLineStateIsRoutedToTheRightPort) {
    EXPECT_FALSE(ports[1].isConnected()) << "nobody has opened it yet";
    host.setControlLineState(K_PORT1_CONTROL_INTERFACE, true, false);
    EXPECT_TRUE(ports[1].isConnected());
    EXPECT_FALSE(ports[0].isConnected());
}

TEST_F(SerialPort, sendBreakIsAccepted) {
    host.controlTransferOut(FakeHost::K_OUT_CLASS_ITF, cdc::K_REQUEST_SEND_BREAK, 0xFFFF, K_PORT0_CONTROL_INTERFACE);
    EXPECT_FALSE(host.controlIsStalled());
}

/// ------------------------------ connection state and transmit policy ------------------------------

TEST_F(SerialPort, transmitWhileNobodyIsListeningDropsInsteadOfBlocking) {
    // The port is not open. A UART would wait forever once its ring was full.
    for (int i = 0; i < 1000; i++) port0->transmitByte('x');
    EXPECT_FALSE(FakeHost::inArmed(K_PORT0_IN)) << "nothing may be queued for a host that is not reading";

    host.openPort(K_PORT0_CONTROL_INTERFACE);
    port0->transmitByte('y');
    EXPECT_EQ(toString(drainIn(K_PORT0_IN)), "y") << "bytes from before the port was opened must be gone";
}

TEST_F(SerialPort, suspendedBusCountsAsDisconnected) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    ASSERT_TRUE(ports[0].isConnected());
    host.suspend();
    EXPECT_FALSE(ports[0].isConnected());
    port0->transmitByte('x');
    EXPECT_FALSE(FakeHost::inArmed(K_PORT0_IN));
}

TEST_F(SerialPort, answerCutOffByClosingThePortIsNotSentToTheNextProgram) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    std::vector<uint8_t> answer(150, 'a');
    port0->transmitBytes(answer);
    host.setControlLineState(K_PORT0_CONTROL_INTERFACE, false);
    drainIn(K_PORT0_IN);  // the packet that was already with the controller

    host.openPort(K_PORT0_CONTROL_INTERFACE);
    EXPECT_EQ(toString(drainIn(K_PORT0_IN)), "");
}

TEST_F(SerialPort, answerCutOffByABusResetIsNotSentToTheNextProgram) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    std::vector<uint8_t> answer(150, 'a');
    port0->transmitBytes(answer);
    host.busReset();
    host.enumerate();

    host.openPort(K_PORT0_CONTROL_INTERFACE);
    EXPECT_EQ(toString(drainIn(K_PORT0_IN)), "");
}

/// ------------------------------ WhenNotConnected::queue_latest ------------------------------

TEST_F(SerialPort, textFromBeforeThePortWasOpenedIsSentOnceItIsOpened) {
    transmitText(port1, "Starting up!\n");
    EXPECT_FALSE(FakeHost::inArmed(K_PORT1_IN)) << "no packet may go to the controller before the port is opened";

    host.openPort(K_PORT1_CONTROL_INTERFACE);
    EXPECT_EQ(toString(drainIn(K_PORT1_IN)), "Starting up!\n");
}

TEST_F(SerialPort, onlyTheNewestTextIsKeptWhileNobodyListens) {
    std::string text;
    for (int i = 0; i < 1000; i++) text += static_cast<char>('a' + i % 26);
    const uint32_t started_at = time_us_32();
    for (char c : text) port1->transmitByte(static_cast<uint8_t>(c));
    EXPECT_LT(time_us_32() - started_at, UsbSerialPort::K_TX_TIMEOUT_US) << "must not wait for anybody";

    host.openPort(K_PORT1_CONTROL_INTERFACE);
    EXPECT_EQ(toString(drainIn(K_PORT1_IN)), text.substr(text.size() - (UsbSerialPort::K_BUFFER_SIZE - 1)));
}

// The text is written before the device is even initialised, and enumeration resets the port several times.
TEST(SerialPortBeforeInit, textIsKeptUntilTheHostHasEnumeratedTheDeviceAndOpenedThePort) {
    fake_hardware::reset();
    UsbSerialPort protocol_port("Protocol");
    UsbSerialPort debug_port("Debug", WhenNotConnected::queue_latest);
    UsbDevice     device{K_CONFIG, {&protocol_port, &debug_port}};
    FakeHost      host{device};

    protocol_port.transmitByte('p');
    debug_port.transmitByte('d');
    device.init();
    host.enumerate();
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    host.openPort(K_PORT1_CONTROL_INTERFACE);

    EXPECT_FALSE(FakeHost::inArmed(K_PORT0_IN));
    ASSERT_TRUE(FakeHost::inArmed(K_PORT1_IN));
    EXPECT_EQ(toString(host.collectIn(K_PORT1_IN)), "d");
}

TEST_F(SerialPort, textWrittenWhileTheBusIsSuspendedIsSentOnResume) {
    host.openPort(K_PORT1_CONTROL_INTERFACE);
    host.suspend();
    transmitText(port1, "asleep");
    EXPECT_FALSE(FakeHost::inArmed(K_PORT1_IN));
    host.resume();
    EXPECT_EQ(toString(drainIn(K_PORT1_IN)), "asleep");
}

TEST_F(SerialPort, aRequestFromTheHostAlsoWakesThePort) {
    host.openPort(K_PORT1_CONTROL_INTERFACE);
    host.suspend();
    transmitText(port1, "asleep");
    host.getDescriptor(K_DESCRIPTOR_TYPE_DEVICE, 0, 18);
    EXPECT_EQ(toString(drainIn(K_PORT1_IN)), "asleep");
}

TEST_F(SerialPort, textLeftWhenThePortIsClosedWaitsForTheNextProgram) {
    host.openPort(K_PORT1_CONTROL_INTERFACE);
    transmitText(port1, std::string(64, 'a') + "rest");
    host.setControlLineState(K_PORT1_CONTROL_INTERFACE, false);
    EXPECT_EQ(host.collectIn(K_PORT1_IN).size(), 64u) << "this packet was already with the controller";
    EXPECT_FALSE(FakeHost::inArmed(K_PORT1_IN));

    host.openPort(K_PORT1_CONTROL_INTERFACE);
    EXPECT_EQ(toString(drainIn(K_PORT1_IN)), "rest");
}

TEST_F(SerialPort, listeningHostGetsTimeToMakeRoomBeforeOldTextIsOverwritten) {
    host.openPort(K_PORT1_CONTROL_INTERFACE);
    transmitText(port1, std::string(64, 'p'));  // goes to the controller; the host does not collect it
    transmitText(port1, "o" + std::string(UsbSerialPort::K_BUFFER_SIZE - 2, 'a'));

    const uint32_t started_at = time_us_32();
    port1->transmitByte('n');
    EXPECT_GE(time_us_32() - started_at, UsbSerialPort::K_TX_TIMEOUT_US / 2) << "must have waited for the host";

    const std::string received = toString(drainIn(K_PORT1_IN));
    EXPECT_EQ(received, std::string(64, 'p') + std::string(UsbSerialPort::K_BUFFER_SIZE - 2, 'a') + "n")
        << "the host never made room, so the oldest byte 'o' gives way to the newest";
}

/// ------------------------------ device -> host ------------------------------

TEST_F(SerialPort, transmitBytesArriveAtTheHost) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    const std::string message = "hello host\r\n";
    transmitText(port0, message);
    EXPECT_TRUE(FakeHost::inArmed(K_PORT0_IN));
    EXPECT_EQ(toString(drainIn(K_PORT0_IN)), message);
    EXPECT_FALSE(FakeHost::inArmed(K_PORT0_IN)) << "must not re-arm with an empty ring";
}

TEST_F(SerialPort, largeTransmitIsChunkedIntoFullPackets) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    std::vector<uint8_t> payload(200);
    for (size_t i = 0; i < payload.size(); i++) payload[i] = static_cast<uint8_t>(i);
    port0->transmitBytes(payload);
    std::vector<int>           sizes;
    const std::vector<uint8_t> received = drainIn(K_PORT0_IN, &sizes);
    EXPECT_EQ(received, payload);
    EXPECT_EQ(sizes, (std::vector<int>{64, 64, 64, 8}));
    // Bulk endpoints start at DATA0 after SET_CONFIGURATION and toggle per packet.
    EXPECT_EQ(host.in_pids[K_PORT0_IN], (std::vector<bool>{false, true, false, true}));
}

TEST_F(SerialPort, transmitEndingInAFullPacketIsFollowedByAnEmptyOne) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    std::vector<uint8_t> payload(128, 'x');
    port0->transmitBytes(payload);
    std::vector<int> sizes;
    drainIn(K_PORT0_IN, &sizes);
    EXPECT_EQ(sizes, (std::vector<int>{64, 64, 0}));
}

TEST_F(SerialPort, byteThatDoesNotFitIsDroppedAndLaterOnesStillArrive) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    // One full packet goes straight to the endpoint; the host never collects it. Then the
    // ring is filled as well.
    std::vector<uint8_t> first_packet(64, 'a');
    port0->transmitBytes(first_packet);
    ASSERT_TRUE(FakeHost::inArmed(K_PORT0_IN));
    for (size_t i = 0; i < K_RING_CAPACITY; i++) port0->transmitByte('a');

    port0->transmitByte('b');

    // Once the host starts reading again, transmit flows.
    EXPECT_EQ(host.collectIn(K_PORT0_IN).size(), 64u);
    port0->transmitByte('c');
    const std::vector<uint8_t> rest = drainIn(K_PORT0_IN);
    EXPECT_EQ(rest.size(), K_RING_CAPACITY + 1) << "the full ring plus 'c'";
    EXPECT_EQ(std::count(rest.begin(), rest.end(), 'b'), 0) << "'b' did not fit and must have been dropped";
    EXPECT_EQ(rest.back(), 'c');
}

TEST_F(SerialPort, stuckHostHoldsUpManySingleByteWritesOnlyOnce) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    const uint32_t started_at = time_us_32();
    for (int i = 0; i < 1000; i++) port0->transmitByte('a');  // like a debug print; the host never collects any of it
    EXPECT_LT(time_us_32() - started_at, 2 * UsbSerialPort::K_TX_TIMEOUT_US);
    EXPECT_LT(drainIn(K_PORT0_IN).size(), 1000u) << "what did not fit must have been dropped";
}

// A packet from before the interruption may still be waiting. Its age must not count against the host.
TEST_F(SerialPort, hostGetsTheFullTimeAgainAfterResumeOrReopening) {
    const auto timeSpentWaitingForRoom = [this] {
        const uint32_t started_at = time_us_32();
        for (size_t i = 0; i < K_RING_CAPACITY + 1; i++) port0->transmitByte('b');  // one more than fits
        return time_us_32() - started_at;
    };
    host.openPort(K_PORT0_CONTROL_INTERFACE);

    port0->transmitByte('a');
    host.suspend();
    fake_hardware::advanceClockUs(2 * UsbSerialPort::K_TX_TIMEOUT_US);
    host.resume();
    EXPECT_GE(timeSpentWaitingForRoom(), UsbSerialPort::K_TX_TIMEOUT_US / 2) << "after resume";

    host.setControlLineState(K_PORT0_CONTROL_INTERFACE, false);
    fake_hardware::advanceClockUs(2 * UsbSerialPort::K_TX_TIMEOUT_US);
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    EXPECT_GE(timeSpentWaitingForRoom(), UsbSerialPort::K_TX_TIMEOUT_US / 2) << "after reopening";
}

TEST_F(SerialPort, nothingIsLostWhenTheHostReadsWhileTransmitWaitsForRoom) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    std::vector<uint8_t> received;
    // A slow host: it collects a packet only on every 200th occasion the interrupt gets to run.
    fake_hardware::on_interrupt_enabled = [&, occasions = 0]() mutable {
        if (++occasions % 200 != 0 || !FakeHost::inArmed(K_PORT0_IN)) return;
        const std::vector<uint8_t> packet = host.collectIn(K_PORT0_IN);
        received.insert(received.end(), packet.begin(), packet.end());
    };
    irq_set_enabled(UsbDevice::K_NVIC_INTERRUPT_NUMBER, true);

    std::vector<uint8_t> answer(1000);
    for (size_t i = 0; i < answer.size(); i++) answer[i] = static_cast<uint8_t>(i % 251);
    port0->transmitBytes(answer);
    EXPECT_TRUE(ports[0].flushTx());
    EXPECT_EQ(received, answer);
}

TEST_F(SerialPort, flushTxWaitsForTheHostButNotForever) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    port0->transmitByte('z');
    uint32_t started_at = time_us_32();
    EXPECT_FALSE(ports[0].flushTx()) << "the host has not collected the byte";
    EXPECT_GE(time_us_32() - started_at, UsbSerialPort::K_TX_TIMEOUT_US);

    drainIn(K_PORT0_IN);
    started_at = time_us_32();
    EXPECT_TRUE(ports[0].flushTx()) << "nothing left to wait for";
    EXPECT_LT(time_us_32() - started_at, UsbSerialPort::K_TX_TIMEOUT_US / 2);
}

TEST_F(SerialPort, flushTxFailsAtOnceWhenNotConnected) {
    const uint32_t started_at = time_us_32();
    EXPECT_FALSE(ports[0].flushTx());
    EXPECT_LT(time_us_32() - started_at, UsbSerialPort::K_TX_TIMEOUT_US / 2);
}

TEST_F(SerialPort, flushTxFailsWhenTheConnectionIsLostMeanwhile) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    port0->transmitByte('z');
    irq_set_enabled(UsbDevice::K_NVIC_INTERRUPT_NUMBER, true);
    bool was_reset                      = false;
    fake_hardware::on_interrupt_enabled = [&] {
        if (was_reset) return;
        was_reset = true;
        host.busReset();  // empties the port, but the host never got the byte
    };
    EXPECT_FALSE(ports[0].flushTx());
    EXPECT_TRUE(was_reset);
}

/// ------------------------------ host -> device ------------------------------

TEST_F(SerialPort, receivedBytesAreReadableThroughTheInterface) {
    host.sendOut(K_PORT0_OUT, "ping");
    EXPECT_EQ(port0->getReceivedBytesAvailableAmount(), 4u);
    EXPECT_EQ(port0->readReceivedByte(), 'p');
    std::array<uint8_t, 8> buffer{};
    EXPECT_EQ(port0->readReceivedBytes(buffer), 3u);
    EXPECT_EQ(std::string(buffer.begin(), buffer.begin() + 3), "ing");
    EXPECT_EQ(port0->getReceivedBytesAvailableAmount(), 0u);
    EXPECT_TRUE(FakeHost::outArmed(K_PORT0_OUT)) << "must re-arm after delivering a packet";
}

TEST_F(SerialPort, portsHaveIndependentReceiveBuffers) {
    host.sendOut(K_PORT0_OUT, "zero");
    host.sendOut(K_PORT1_OUT, "one");
    EXPECT_EQ(port0->getReceivedBytesAvailableAmount(), 4u);
    EXPECT_EQ(port1->getReceivedBytesAvailableAmount(), 3u);
    std::array<uint8_t, 8> b{};
    port1->readReceivedBytes(b);
    EXPECT_EQ(std::string(b.begin(), b.begin() + 3), "one");
}

TEST_F(SerialPort, receiveIsFlowControlledNotLossy) {
    // A 256-byte ring holds 255 bytes. Deliver full packets until the driver stops arming.
    std::vector<uint8_t> packet(64, 'r');
    int                  delivered = 0;
    while (FakeHost::outArmed(K_PORT1_OUT) && delivered < 10) {
        host.sendOut(K_PORT1_OUT, packet.data(), 64);
        delivered++;
    }
    EXPECT_EQ(delivered, 3) << "255 usable bytes: after three 64-byte packets there is no room for a fourth";
    EXPECT_FALSE(FakeHost::outArmed(K_PORT1_OUT)) << "must NAK the host rather than accept data it cannot store";
    EXPECT_EQ(port1->getReceivedBytesAvailableAmount(), 192u);

    // 63 bytes are free, so reading a single one makes room for a full packet again.
    port1->readReceivedByte();
    EXPECT_TRUE(FakeHost::outArmed(K_PORT1_OUT));
}

/// ------------------------------ lifecycle ------------------------------

TEST_F(SerialPort, busResetForgetsBufferedDataAndConnectionState) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    host.sendOut(K_PORT0_OUT, "stale");
    port0->transmitByte('q');
    host.busReset();
    EXPECT_FALSE(ports[0].isConnected());
    EXPECT_EQ(port0->getReceivedBytesAvailableAmount(), 0u);
    host.enumerate();
    EXPECT_TRUE(FakeHost::outArmed(K_PORT0_OUT)) << "re-armed after re-enumeration";
    EXPECT_FALSE(FakeHost::inArmed(K_PORT0_IN)) << "old queued byte must not be sent to the new session";
}

TEST_F(SerialPort, unconfiguringDisconnectsThePorts) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    host.sendOut(K_PORT0_OUT, "stale");
    host.setConfiguration(0);
    EXPECT_FALSE(ports[0].isConnected());
    EXPECT_EQ(port0->getReceivedBytesAvailableAmount(), 0u);
    EXPECT_FALSE(FakeHost::outArmed(K_PORT0_OUT));

    host.setConfiguration(1);
    EXPECT_FALSE(ports[0].isConnected()) << "the host has to open the port again";
    EXPECT_TRUE(FakeHost::outArmed(K_PORT0_OUT));
}

TEST_F(SerialPort, configuringAgainRestartsAtData0) {
    const auto sendOnePacket = [this] {
        host.openPort(K_PORT0_CONTROL_INTERFACE);
        port0->transmitByte('x');
        drainIn(K_PORT0_IN);
    };
    sendOnePacket();
    host.setConfiguration(1);
    sendOnePacket();
    EXPECT_EQ(host.in_pids[K_PORT0_IN], (std::vector<bool>{false, false}));
}

TEST_F(SerialPort, clearingAnEndpointHaltRestartsThatEndpointAtData0) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    host.sendOut(K_PORT0_OUT, "a");
    port0->transmitByte('a');
    drainIn(K_PORT0_IN);

    host.clearEndpointHalt(K_PORT0_OUT);
    EXPECT_TRUE(FakeHost::outArmed(K_PORT0_OUT));
    EXPECT_FALSE(FakeHost::outExpectsData1(K_PORT0_OUT));
    host.sendOut(K_PORT0_OUT, "b");
    EXPECT_TRUE(FakeHost::outExpectsData1(K_PORT0_OUT));

    host.clearEndpointHalt(K_PORT0_IN | K_ENDPOINT_DIRECTION_IN);
    port0->transmitByte('b');
    drainIn(K_PORT0_IN);
    EXPECT_EQ(host.in_pids[K_PORT0_IN], (std::vector<bool>{false, false}));
}

TEST_F(SerialPort, selectingTheDataInterfaceRestartsItsEndpointsAtData0) {
    host.sendOut(K_PORT0_OUT, "a");
    host.sendOut(K_PORT1_OUT, "a");
    host.controlTransferOut(0x01, K_REQUEST_SET_INTERFACE, 0, dataInterface(0));
    EXPECT_FALSE(FakeHost::outExpectsData1(K_PORT0_OUT));
    EXPECT_TRUE(FakeHost::outExpectsData1(K_PORT1_OUT)) << "the other port must not be touched";
}

TEST_F(SerialPort, packetStillWaitingWhenItsEndpointRestartsIsSentAsData0) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    transmitText(port0, "a");
    drainIn(K_PORT0_IN);
    transmitText(port0, "b");

    host.clearEndpointHalt(K_PORT0_IN | K_ENDPOINT_DIRECTION_IN);
    EXPECT_EQ(toString(drainIn(K_PORT0_IN)), "b");
    transmitText(port0, "c");
    drainIn(K_PORT0_IN);
    EXPECT_EQ(host.in_pids[K_PORT0_IN], (std::vector<bool>{false, false, true}));
}

TEST_F(SerialPort, packetCollectedJustBeforeItsEndpointRestartsIsNotSentTwice) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    transmitText(port0, "a");
    drainIn(K_PORT0_IN);
    transmitText(port0, "b");

    fake_hardware::on_abort = [] {
        usb_dpram->ep_buf_ctrl[K_PORT0_IN].in &= ~(USB_BUF_CTRL_AVAIL | USB_BUF_CTRL_FULL);
    };
    host.clearEndpointHalt(K_PORT0_IN | K_ENDPOINT_DIRECTION_IN);
    EXPECT_FALSE(FakeHost::inArmed(K_PORT0_IN)) << "the host already has it";

    usb_hw->buf_status = 1u << (K_PORT0_IN * 2);
    host.fireInterrupt(USB_INTS_BUFF_STATUS_BITS);
    transmitText(port0, "c");
    EXPECT_EQ(toString(drainIn(K_PORT0_IN)), "c");
    EXPECT_EQ(host.in_pids[K_PORT0_IN], (std::vector<bool>{false, false}));
}

TEST_F(SerialPort, packetArrivingJustBeforeConfiguringAgainIsForgotten) {
    fake_hardware::on_abort = [] {
        usb_dpram->ep_buf_ctrl[K_PORT0_OUT].out &= ~USB_BUF_CTRL_AVAIL;
        usb_hw->buf_status      = 1u << (K_PORT0_OUT * 2 + 1);
        fake_hardware::on_abort = nullptr;
    };
    host.setConfiguration(1);
    EXPECT_EQ(port0->getReceivedBytesAvailableAmount(), 0u);
    host.sendOut(K_PORT0_OUT, "new");
    EXPECT_EQ(port0->getReceivedBytesAvailableAmount(), 3u);
}

TEST_F(SerialPort, controllerThatNeverLetsGoOfAPacketDoesNotHangTheInterrupt) {
    fake_hardware::abort_finishes = false;
    host.clearEndpointHalt(K_PORT0_OUT);
    EXPECT_TRUE(FakeHost::outArmed(K_PORT0_OUT));
    host.sendOut(K_PORT0_OUT, "a");
    EXPECT_EQ(port0->getReceivedBytesAvailableAmount(), 1u);
}

TEST_F(SerialPort, haltedEndpointsStallUntilTheHaltIsCleared) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    host.haltEndpoint(K_PORT0_IN | K_ENDPOINT_DIRECTION_IN);
    host.haltEndpoint(K_PORT0_OUT);
    EXPECT_TRUE(usb_dpram->ep_buf_ctrl[K_PORT0_IN].in & USB_BUF_CTRL_STALL);
    EXPECT_TRUE(usb_dpram->ep_buf_ctrl[K_PORT0_OUT].out & USB_BUF_CTRL_STALL);
    EXPECT_TRUE(host.endpointReportsHalt(K_PORT0_IN | K_ENDPOINT_DIRECTION_IN));
    EXPECT_TRUE(host.endpointReportsHalt(K_PORT0_OUT));
    EXPECT_FALSE(host.endpointReportsHalt(K_PORT1_OUT));

    transmitText(port0, "a");
    port0->readReceivedByte();
    EXPECT_FALSE(FakeHost::inArmed(K_PORT0_IN));
    EXPECT_FALSE(FakeHost::outArmed(K_PORT0_OUT));

    host.clearEndpointHalt(K_PORT0_IN | K_ENDPOINT_DIRECTION_IN);
    host.clearEndpointHalt(K_PORT0_OUT);
    EXPECT_FALSE(host.endpointReportsHalt(K_PORT0_IN | K_ENDPOINT_DIRECTION_IN));
    EXPECT_FALSE(usb_dpram->ep_buf_ctrl[K_PORT0_IN].in & USB_BUF_CTRL_STALL);
    EXPECT_EQ(toString(drainIn(K_PORT0_IN)), "a") << "sent without waiting for the next write";
    host.sendOut(K_PORT0_OUT, "b");
    EXPECT_EQ(port0->readReceivedByte(), 'b');
}

TEST_F(SerialPort, packetWaitingWhenItsEndpointIsHaltedIsSentAfterwards) {
    host.openPort(K_PORT0_CONTROL_INTERFACE);
    transmitText(port0, "a");
    drainIn(K_PORT0_IN);
    transmitText(port0, "b");

    host.haltEndpoint(K_PORT0_IN | K_ENDPOINT_DIRECTION_IN);
    EXPECT_FALSE(FakeHost::inArmed(K_PORT0_IN));
    host.clearEndpointHalt(K_PORT0_IN | K_ENDPOINT_DIRECTION_IN);
    EXPECT_EQ(toString(drainIn(K_PORT0_IN)), "b");
    EXPECT_EQ(host.in_pids[K_PORT0_IN], (std::vector<bool>{false, false}));
}

TEST_F(SerialPort, packetThatArrivedJustBeforeTheHaltIsNotLost) {
    fake_hardware::on_abort = [] {
        const char text[] = "ab";
        memcpy(reinterpret_cast<uint8_t*>(usb_dpram) + FakeHost::bufferOffset(K_PORT0_OUT, false), text, 2);
        auto& control = usb_dpram->ep_buf_ctrl[K_PORT0_OUT].out;
        control       = (control & ~(USB_BUF_CTRL_LEN_MASK | USB_BUF_CTRL_AVAIL)) | 2;
    };
    host.haltEndpoint(K_PORT0_OUT);
    fake_hardware::on_abort = nullptr;
    usb_hw->buf_status      = 1u << (K_PORT0_OUT * 2 + 1);
    host.fireInterrupt(USB_INTS_BUFF_STATUS_BITS);
    EXPECT_EQ(port0->getReceivedBytesAvailableAmount(), 2u);
    EXPECT_FALSE(FakeHost::outArmed(K_PORT0_OUT)) << "still halted";

    host.clearEndpointHalt(K_PORT0_OUT);
    host.sendOut(K_PORT0_OUT, "c");
    EXPECT_EQ(port0->getReceivedBytesAvailableAmount(), 3u);
}

TEST_F(SerialPort, configuringAgainEndsAHalt) {
    const uint8_t notification_in = notificationEndpoint(0) | K_ENDPOINT_DIRECTION_IN;
    host.haltEndpoint(K_PORT0_OUT);
    host.haltEndpoint(notification_in);
    EXPECT_TRUE(host.endpointReportsHalt(notification_in));
    host.setConfiguration(1);
    EXPECT_FALSE(host.endpointReportsHalt(notification_in));
    EXPECT_TRUE(FakeHost::outArmed(K_PORT0_OUT));
}

TEST_F(SerialPort, lineCodingOfTheWrongSizeIsRejected) {
    const uint8_t too_short[3] = {};
    host.controlTransferOut(FakeHost::K_OUT_CLASS_ITF, cdc::K_REQUEST_SET_LINE_CODING, 0, K_PORT0_CONTROL_INTERFACE,
                            too_short, sizeof(too_short));
    EXPECT_TRUE(host.controlIsStalled());
}
