#pragma once

#include "protocol/commands/internal/op_codes.h"
#include "serial_communication_framework/command_interface.h"

namespace protocol::commands {

// Has no result code, because getting an answer already says everything
using Ping = serial_communication_framework::commands::Command<serial_communication_framework::commands::EmptyRequest,
                                                               serial_communication_framework::commands::EmptyResponse,
                                                               static_cast<uint8_t>(internal::OperationCodes::ping)>;

}  // namespace protocol::commands
