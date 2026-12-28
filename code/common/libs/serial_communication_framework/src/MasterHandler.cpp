#include "serial_communication_framework/MasterHandler.h"

#include <expected>
#include <span>

#include "assert/assert.h"
#include "serial_communication_framework/packets.h"
#include "serial_communication_framework/serialize_deserialize.h"

namespace serial_communication_framework {

MasterHandler::MasterHandler(drivers::interfaces::BufferedSerialCommunicationInterface& communication_interface,
                             drivers::interfaces::ClockInterface&                       clock_interface)
    : timeout_clock_(clock_interface), communication_interface_(communication_interface) {
    ASSERT_WITH_MESSAGE(std::span<uint8_t>(tx_buffer_).size_bytes() >= RequestPacket::K_PACKET_MAX_SIZE,
                        "Too small tx_buffer");
    ASSERT_WITH_MESSAGE(std::span<uint8_t>(rx_buffer_).size_bytes() >= ResponsePacket::K_PACKET_MAX_SIZE,
                        "Too small rx_buffer");
}

void MasterHandler::init() { /* TODO SET THE SERIAL COMMUNICATION SETTINGS */
}

std::expected<std::span<uint8_t>, CommunicationError> MasterHandler::exchangePacketsBlocking(
    const RequestPacket& request) {
    // A response that came after its request had already timed out would be taken as the response to this request
    clearReceivedBytes();

    communication_interface_.transmitBytes(serializeRequest(request, tx_buffer_));

    startResponseTimeout();

    size_t rx_index             = 0;
    size_t expected_packet_size = ResponsePacket::K_PACKET_MAX_SIZE;

    while (rx_index < expected_packet_size) {
        if (responseHasTimedout()) {
            communication_statistics_.timed_out_requests++;
            return std::unexpected(CommunicationError::timed_out);
        }

        if (communication_interface_.getReceivedBytesAvailableAmount() == 0) continue;

        rx_buffer_[rx_index] = communication_interface_.readReceivedByte();
        rx_index++;

        if (rx_index == ResponsePacket::K_HEADER_SIZE) {
            const ResponsePacket::Header header = deSerializeResponseHeader(rx_buffer_);
            expected_packet_size                = header.payload_size + ResponsePacket::K_HEADER_WITH_PAYLOAD_CRC_SIZE;

            if (!responseHeaderHasValidCrc(header)) {
                communication_statistics_.responses.received++;
                communication_statistics_.responses.corrupted++;
                return std::unexpected(CommunicationError::corrupted_response);
            }
        }
    }

    const ResponsePacket response = deSerializeResponse(rx_buffer_);
    communication_statistics_.responses.received++;

    if (!responsePayloadHasValidCrc(response)) {
        communication_statistics_.responses.corrupted++;
        return std::unexpected(CommunicationError::corrupted_response);
    }

    communication_statistics_.responses.valid++;

    switch (static_cast<ResponseStatus>(response.header.status)) {
        case ResponseStatus::ok:
            return response.payload;
        case ResponseStatus::unknown_operation_code:
            return std::unexpected(CommunicationError::unknown_operation_code);
        case ResponseStatus::protocol_mismatch:
            return std::unexpected(CommunicationError::protocol_mismatch);
        case ResponseStatus::malformed_request:
            return std::unexpected(CommunicationError::malformed_request);
    }
    // The slave sent a status that this version does not know
    return std::unexpected(CommunicationError::malformed_response);
}

/*
void MasterHandler::sendRequestAndReceiveResponseASync(uint8_t receiver_id, uint8_t operation_code,
                                                       std::span<uint8_t> payload, void(*cb)) {
    // TODO implement
}*/

void MasterHandler::run() {
    // TODO implement
}

const MasterCommunicationStatistics& MasterHandler::getStatistics() const { return communication_statistics_; }

void MasterHandler::clearReceivedBytes() {
    while (communication_interface_.getReceivedBytesAvailableAmount() > 0) {
        (void)communication_interface_.readReceivedBytes(rx_buffer_);
    }
}

void MasterHandler::startResponseTimeout() { response_timout_start_time_point_ = timeout_clock_.uptimeMilliseconds(); }

bool MasterHandler::responseHasTimedout() {
#ifdef SERVO_CORE_DISABLE_SERIAL_COMMUNICATION_FRAMEWORK_TIMEOUTS
    return false;
#endif

    const uint64_t now = timeout_clock_.uptimeMilliseconds();
    return (now - response_timout_start_time_point_) > K_MASTER_TIMEOUT_MS;
}

}  // namespace serial_communication_framework
