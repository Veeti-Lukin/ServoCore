#pragma once

#include <cstdint>

namespace protocol {

/**
 * @brief What a command resulted in, once the device has run it.
 *
 * Problems in reaching the device or running the command at all are not here, they are
 * serial_communication_framework::CommunicationError.
 */
enum class ResultCode : uint8_t {
    not_set                = 0x00,  // The command handler forgot to set the result. Never a success
    ok                     = 0x01,

    // Something weird happened on the device side, not directly in any way responsible to what was requested
    unexpected_local_error = 0x02,

    invalid_id             = 0x03,
    out_of_bounds          = 0x04,
    type_mismatch          = 0x05,
    forbidden              = 0x06,
};

}  // namespace protocol
