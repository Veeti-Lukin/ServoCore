#pragma once

#include <cstdint>

#include "protocol/commands/internal/op_codes.h"
#include "protocol/result_code.h"
#include "serial_communication_framework/command_interface.h"

namespace protocol::commands {

/// For a command that answers with nothing but its result
struct NoData {};

/// What every app command answers with. @p data means something only when @p result_code is ok
template <typename T_Data>
struct Response {
    ResultCode result_code = ResultCode::not_set;
    T_Data     data        = {};
};

namespace internal {

/// A command only describes its request and the data it answers with, the result code is added here to all of them
template <typename T_Request, typename T_Data, OperationCodes T_OpCode>
using AppCommand =
    serial_communication_framework::commands::Command<T_Request, Response<T_Data>, static_cast<uint8_t>(T_OpCode)>;

}  // namespace internal

}  // namespace protocol::commands
