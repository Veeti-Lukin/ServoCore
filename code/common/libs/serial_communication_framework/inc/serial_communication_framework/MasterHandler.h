#pragma once

#include <cstdint>
#include <expected>
#include <span>

#include "debug_print/debug_print.h"
#include "drivers/interfaces/BufferedSerialCommunicationInterface.h"
#include "drivers/interfaces/ClockInterface.h"
#include "serial_communication_framework/command_interface.h"
#include "serial_communication_framework/common.h"
#include "serial_communication_framework/packets.h"
#include "serial_communication_framework/payload_serialization.h"

namespace serial_communication_framework {

class MasterHandler {
public:
     MasterHandler(drivers::interfaces::BufferedSerialCommunicationInterface& communication_interface,
                   drivers::interfaces::ClockInterface&                       clock_interface);
    ~MasterHandler() = default;

    void init();

    /**
     * @brief Sends a command and waits for its response.
     * @return The response, or the reason why there is none. A response only tells that the slave ran the command:
     *         what the command resulted in is part of the response itself.
     */
    template <commands::CommandType T_Command>
    [[nodiscard]] std::expected<typename T_Command::Response, CommunicationError> sendCommandAndReceiveResponseBlocking(
        uint8_t receiver_id, const typename T_Command::Request& command_request) {
        const RequestPacket request(receiver_id, T_Command::K_OP_CODE, T_Command::K_HASH,
                                    serializePayload(command_request, command_staging_buffer));

        const std::expected<std::span<uint8_t>, CommunicationError> payload = exchangePacketsBlocking(request);
        if (!payload) return std::unexpected(payload.error());

        const auto response = deserializePayload<typename T_Command::Response>(*payload);
        if (!response) {
            DEBUG_PRINT("[MasterHandler] deserialize failed: op_code=%h payload_size=% parse_error=%\n",
                        T_Command::K_OP_CODE, payload->size_bytes(), static_cast<uint8_t>(response.error()));
            return std::unexpected(CommunicationError::malformed_response);
        }
        return *response;
    }

    /*void sendCommandAndReceiveResponseASync(uint8_t receiver_id, uint8_t operation_code, std::span<uint8_t> payload,
                                            void(*cb));*/

    void run();

    [[nodiscard]] const MasterCommunicationStatistics& getStatistics() const;

private:
    uint8_t tx_buffer_[RequestPacket::K_PACKET_MAX_SIZE]              = {};
    uint8_t rx_buffer_[ResponsePacket::K_PACKET_MAX_SIZE]             = {};
    uint8_t command_staging_buffer[RequestPacket::K_PAYLOAD_MAX_SIZE] = {};

    drivers::interfaces::BufferedSerialCommunicationInterface& communication_interface_;
    MasterCommunicationStatistics                              communication_statistics_;

    drivers::interfaces::ClockInterface& timeout_clock_;
    uint64_t                             response_timout_start_time_point_;

    // TODO: queue for requests and callbacks
    // AsyncCallBack next_response_cb_ = nullptr;

private:
    /// Sends the request and returns the payload of the response, which stays valid until the next request
    [[nodiscard]] std::expected<std::span<uint8_t>, CommunicationError> exchangePacketsBlocking(
        const RequestPacket& request);

    void clearReceivedBytes();
    void startResponseTimeout();
    bool responseHasTimedout();
};

}  // namespace serial_communication_framework
