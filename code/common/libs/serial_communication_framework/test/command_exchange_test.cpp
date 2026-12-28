#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <vector>

#include "drivers/interfaces/BufferedSerialCommunicationInterface.h"
#include "drivers/interfaces/ClockInterface.h"
#include "serial_communication_framework/MasterHandler.h"
#include "serial_communication_framework/SlaveHandler.h"
#include "serial_communication_framework/command_interface.h"
#include "serial_communication_framework/common.h"
#include "serial_communication_framework/serialize_deserialize.h"

namespace {

using serial_communication_framework::CommunicationError;
using serial_communication_framework::MasterHandler;
using serial_communication_framework::RequestPacket;
using serial_communication_framework::ResponsePacket;
using serial_communication_framework::ResponseStatus;
using serial_communication_framework::SlaveHandler;
using serial_communication_framework::commands::Command;
using serial_communication_framework::commands::EmptyRequest;
using serial_communication_framework::commands::EmptyResponse;

/** @brief One end of a serial link. What is sent here is received at the other end. */
class FakePort final : public drivers::interfaces::BufferedSerialCommunicationInterface {
public:
    void transmitByte(uint8_t byte) override { other_end->received.push_back(byte); }

    void transmitBytes(std::span<uint8_t> bytes) override {
        for (const uint8_t byte : bytes) transmitByte(byte);
    }

    size_t getReceivedBytesAvailableAmount() override { return received.size(); }

    uint8_t readReceivedByte() override {
        const uint8_t byte = received.front();
        received.pop_front();
        return byte;
    }

    size_t readReceivedBytes(std::span<uint8_t> buffer) override {
        const size_t count = std::min(buffer.size(), received.size());
        for (size_t i = 0; i < count; i++) buffer[i] = readReceivedByte();
        return count;
    }

    FakePort*           other_end = nullptr;
    std::deque<uint8_t> received;
};

/** @brief Time moves only when somebody asks for it. The master does that all the time while it waits. */
class FakeClock final : public drivers::interfaces::ClockInterface {
public:
    uint64_t uptimeMicroseconds() override { return uptimeMilliseconds() * 1000; }
    uint64_t uptimeMilliseconds() override {
        if (on_time_asked) on_time_asked();
        return now_ms;
    }
    uint64_t uptimeSeconds() override { return uptimeMilliseconds() / 1000; }

    uint64_t              now_ms = 0;
    std::function<void()> on_time_asked;
};

constexpr uint8_t K_DEVICE_ID = 3;
constexpr uint8_t K_OP_CODE   = 0x10;

struct DoubleRequest {
    uint16_t number;
};
struct DoubleResponse {
    uint32_t doubled;
};
using Double = Command<DoubleRequest, DoubleResponse, K_OP_CODE>;

int            handler_calls = 0;
DoubleResponse doubleHandler(const DoubleRequest& request) {
    handler_calls++;
    return {.doubled = request.number * 2U};
}

class CommandExchange : public testing::Test {
protected:
    CommandExchange() {
        handler_calls         = 0;
        master_port.other_end = &slave_port;
        slave_port.other_end  = &master_port;

        slave.registerCommandHandler<Double, doubleHandler>();

        // The slave gets to work while the master waits
        master_clock.on_time_asked = [this] {
            for (size_t i = 0; slave_is_running && i < RequestPacket::K_PACKET_MAX_SIZE; i++) slave.run();
            master_clock.now_ms++;
        };
    }

    auto sendDouble(uint16_t number) {
        return master.sendCommandAndReceiveResponseBlocking<Double>(K_DEVICE_ID, {.number = number});
    }

    void putInMasterRxBuffer(ResponseStatus status, std::vector<uint8_t> payload) {
        uint8_t buffer[ResponsePacket::K_PACKET_MAX_SIZE] = {};
        for (const uint8_t byte : serializeResponse(ResponsePacket(status, payload), buffer)) {
            master_port.received.push_back(byte);
        }
    }

    FakePort      master_port, slave_port;
    FakeClock     master_clock, slave_clock;
    MasterHandler master{master_port, master_clock};
    SlaveHandler  slave{slave_port, slave_clock, K_DEVICE_ID};
    bool          slave_is_running = true;
};

}  // namespace

// ################################## SUCCESS #######################################
TEST_F(CommandExchange, response_reaches_the_master) {
    for (const uint16_t number : {0, 1, 1234, 65535}) {
        const auto response = sendDouble(number);
        ASSERT_TRUE(response.has_value());
        EXPECT_EQ(response->doubled, number * 2U);
    }
    EXPECT_EQ(master.getStatistics().responses.valid, 4);
    EXPECT_EQ(slave.getCommunicationStatistics().requests_for_this_device.valid, 4);
}

// ################################## SLAVE REFUSES #################################
TEST_F(CommandExchange, unknown_operation_code_is_reported) {
    using Unknown       = Command<EmptyRequest, EmptyResponse, K_OP_CODE + 1>;
    const auto response = master.sendCommandAndReceiveResponseBlocking<Unknown>(K_DEVICE_ID, {});
    ASSERT_FALSE(response.has_value());
    EXPECT_EQ(response.error(), CommunicationError::unknown_operation_code);
}

TEST_F(CommandExchange, command_with_different_structs_is_not_run) {
    // The same bytes as in Double, but they mean something else
    struct OtherRequest {
        int16_t number;
    };
    using OtherVersion  = Command<OtherRequest, DoubleResponse, K_OP_CODE>;

    const auto response = master.sendCommandAndReceiveResponseBlocking<OtherVersion>(K_DEVICE_ID, {.number = 1});
    ASSERT_FALSE(response.has_value());
    EXPECT_EQ(response.error(), CommunicationError::protocol_mismatch);
    EXPECT_EQ(handler_calls, 0);
}

TEST_F(CommandExchange, request_with_a_missing_byte_is_not_run) {
    uint8_t             payload[]                                = {1};  // A DoubleRequest has two bytes
    uint8_t             buffer[RequestPacket::K_PACKET_MAX_SIZE] = {};
    const RequestPacket request(K_DEVICE_ID, K_OP_CODE, Double::K_HASH, payload);
    master_port.transmitBytes(serializeRequest(request, buffer));
    for (size_t i = 0; i < RequestPacket::K_PACKET_MAX_SIZE; i++) slave.run();

    ASSERT_FALSE(master_port.received.empty());
    EXPECT_EQ(master_port.received.front(), static_cast<uint8_t>(ResponseStatus::malformed_request));
    EXPECT_EQ(handler_calls, 0);
}

// ################################## NO USABLE RESPONSE ############################
TEST_F(CommandExchange, silent_slave_times_out) {
    slave_is_running    = false;
    const auto response = sendDouble(1);
    ASSERT_FALSE(response.has_value());
    EXPECT_EQ(response.error(), CommunicationError::timed_out);
    EXPECT_EQ(master.getStatistics().timed_out_requests, 1);
}

TEST_F(CommandExchange, request_for_another_device_is_not_answered) {
    const auto response = master.sendCommandAndReceiveResponseBlocking<Double>(K_DEVICE_ID + 1, {.number = 1});
    ASSERT_FALSE(response.has_value());
    EXPECT_EQ(response.error(), CommunicationError::timed_out);
    EXPECT_EQ(handler_calls, 0);
}

TEST_F(CommandExchange, corrupted_response_is_reported) {
    slave_is_running = false;
    // Every byte of the response in turn: the header, the payload crc and the payload
    for (size_t i = 0; i < ResponsePacket::K_PACKET_MIN_SIZE + sizeof(uint32_t); i++) {
        master_clock.on_time_asked = [this, i, sent = false]() mutable {
            master_clock.now_ms++;
            if (sent) return;
            sent = true;
            putInMasterRxBuffer(ResponseStatus::ok, {1, 2, 3, 4});
            master_port.received[i] ^= 0x10;
        };
        const auto response = sendDouble(1);
        ASSERT_FALSE(response.has_value());
        EXPECT_EQ(response.error(), CommunicationError::corrupted_response) << "byte " << i;
    }
}

TEST_F(CommandExchange, response_of_the_wrong_length_or_status_is_malformed) {
    slave_is_running = false;
    struct Case {
        ResponseStatus       status;
        std::vector<uint8_t> payload;
    };
    for (const Case& bad : {Case{ResponseStatus::ok, {1, 2, 3}}, Case{ResponseStatus::ok, {1, 2, 3, 4, 5}},
                            Case{static_cast<ResponseStatus>(0x77), {1, 2, 3, 4}}}) {
        master_clock.on_time_asked = [this, &bad, sent = false]() mutable {
            master_clock.now_ms++;
            if (!sent) putInMasterRxBuffer(bad.status, bad.payload);
            sent = true;
        };
        const auto response = sendDouble(1);
        ASSERT_FALSE(response.has_value());
        EXPECT_EQ(response.error(), CommunicationError::malformed_response);
    }
}

// The PC was paused for so long that the master gave up although the response had already arrived. That response must
// not be taken as the response to the next request.
TEST_F(CommandExchange, late_response_is_not_given_to_the_next_request) {
    bool       paused          = false;
    const auto normal_waiting  = master_clock.on_time_asked;
    master_clock.on_time_asked = [&] {
        normal_waiting();
        if (paused) master_clock.now_ms += 150;
    };

    paused             = true;
    const auto delayed = sendDouble(100);
    ASSERT_FALSE(delayed.has_value());
    EXPECT_EQ(delayed.error(), CommunicationError::timed_out);
    // The slave did answer
    for (size_t i = 0; i < RequestPacket::K_PACKET_MAX_SIZE; i++) slave.run();
    ASSERT_FALSE(master_port.received.empty());

    paused = false;
    for (const uint16_t number : {1, 2, 3}) {
        const auto response = sendDouble(number);
        ASSERT_TRUE(response.has_value());
        EXPECT_EQ(response->doubled, number * 2U);
    }
}
