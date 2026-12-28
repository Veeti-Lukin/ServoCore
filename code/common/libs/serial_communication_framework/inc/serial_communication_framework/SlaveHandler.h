#pragma once

#include <array>
#include <cstdint>
#include <limits>
#include <span>

#include "debug_print/debug_print.h"
#include "drivers/interfaces/BufferedSerialCommunicationInterface.h"
#include "drivers/interfaces/ClockInterface.h"
#include "serial_communication_framework/command_interface.h"
#include "serial_communication_framework/common.h"
#include "serial_communication_framework/packets.h"
#include "serial_communication_framework/payload_serialization.h"

namespace serial_communication_framework {

class SlaveHandler {
public:
    explicit SlaveHandler(drivers::interfaces::BufferedSerialCommunicationInterface& communication_interface,
                          drivers::interfaces::ClockInterface& clock_interface, uint8_t device_id);
    ~SlaveHandler() = default;

    void init();

    template <commands::CommandType T_Command,
              typename T_Command::Response (*T_HandlerFunc)(const typename T_Command::Request&)>
    void registerCommandHandler() {
        ASSERT_WITH_MESSAGE(command_handlers_[T_Command::K_OP_CODE] == nullptr, "Op code already registered");

        // Adapter — static lambda (no captures, convertible to function pointer)
        auto adapter_func = +[](SlaveHandler* self, const RequestPacket& packet) -> AdapterFuncResponse {
            // Checked before the payload is looked at, because its bytes could mean something else than they do here
            if (packet.header.command_hash != T_Command::K_HASH) return {ResponseStatus::protocol_mismatch, {}};

            const auto request = deserializePayload<typename T_Command::Request>(packet.payload);
            if (!request) {
                DEBUG_PRINT("[SlaveHandler] deserialize failed: op_code=%h payload_size=% parse_error=%\n",
                            T_Command::K_OP_CODE, packet.payload.size_bytes(), static_cast<uint8_t>(request.error()));
                return {ResponseStatus::malformed_request, {}};
            }

            const typename T_Command::Response response = T_HandlerFunc(*request);
            return {ResponseStatus::ok, serializePayload(response, self->command_staging_buffer_)};
        };

        command_handlers_[T_Command::K_OP_CODE] = adapter_func;
    }

    void run();

    [[nodiscard]] const SlaveCommunicationStatistics& getCommunicationStatistics() const;

private:
    uint8_t tx_buffer_[ResponsePacket::K_PACKET_MAX_SIZE]               = {};
    uint8_t rx_buffer_[RequestPacket::K_PACKET_MAX_SIZE]                = {};
    uint8_t command_staging_buffer_[ResponsePacket::K_PAYLOAD_MAX_SIZE] = {};

    // Progress of the packet that is being received
    size_t rx_index_                                                    = 0;
    size_t expected_packet_size_                                        = RequestPacket::K_PACKET_MAX_SIZE;

    drivers::interfaces::BufferedSerialCommunicationInterface& communication_interface_;
    SlaveCommunicationStatistics                               communication_statistics_;
    uint8_t                                                    device_id_;

    drivers::interfaces::ClockInterface& timeout_clock_;
    uint64_t                             response_timout_start_time_point_;

    struct AdapterFuncResponse {
        ResponseStatus     status;
        std::span<uint8_t> payload;
    };

    using AdapterFunc = AdapterFuncResponse (*)(SlaveHandler*, const RequestPacket&);

    static constexpr size_t K_COMMAND_HANDLER_TABLE_SIZE =
        static_cast<size_t>(std::numeric_limits<decltype(RequestPacket::Header::operation_code)>::max()) + 1;

    std::array<AdapterFunc, K_COMMAND_HANDLER_TABLE_SIZE> command_handlers_ = {};

private:
    void startResponseTimeout();
    bool responseHasTimedout();
};

}  // namespace serial_communication_framework
