#pragma once

#include <concepts>
#include <cstdint>

#include "serial_communication_framework/command_hash.h"
#include "serial_communication_framework/packets.h"
#include "serial_communication_framework/payload_serialization.h"

namespace serial_communication_framework::commands {

/// For a command that needs no data in its request
struct EmptyRequest {};

/// For a command whose answer already says everything
struct EmptyResponse {};

/**
 * @brief Ties together the operation code, the request and the response of a command.
 *
 * Requests and responses are plain structs. What they can hold is described in payload_serialization.h
 */
template <typename T_Request, typename T_Response, uint8_t OpCode>
struct Command {
    static_assert(maxSerializedSize<T_Request>() <= RequestPacket::K_PAYLOAD_MAX_SIZE,
                  "The largest possible request does not fit in a packet");
    static_assert(maxSerializedSize<T_Response>() <= ResponsePacket::K_PAYLOAD_MAX_SIZE,
                  "The largest possible response does not fit in a packet");

    using Request                          = T_Request;
    using Response                         = T_Response;

    static constexpr uint8_t     K_OP_CODE = OpCode;
    static constexpr CommandHash K_HASH    = calculateCommandHash<T_Request, T_Response>();

    // THIS STRUCT IS NOT MEANT TO BE INSTANTIATED
    // AND INSTEAD JUST SERVES AS A META TYPE FOR OPCODE, REQUEST AND RESPONSE TYPE
    Command()                              = delete;
};

template <typename T>
concept CommandType = requires {
    typename T::Request;
    typename T::Response;
    { T::K_OP_CODE } -> std::convertible_to<uint8_t>;
    { T::K_HASH } -> std::convertible_to<CommandHash>;
};

}  // namespace serial_communication_framework::commands
