#pragma once

#include "parameter_system/common.h"
#include "protocol/commands/internal/app_command.h"
#include "protocol/parameter_value.h"

namespace protocol::commands {

struct WriteParamValueRequest {
    parameter_system::ParameterID parameter_id;
    // slave returns ResultCode::type_mismatch if it doesn't
    // match the registered parameter, preventing the slave from misinterpreting bytes. This could happen IE. if
    // control api compilation with protocol is stale compared to firmware
    parameter_system::ParameterValueType expected_value_type;
    ParameterValueBytes                  value;
};

using WriteParamValue =
    internal::AppCommand<WriteParamValueRequest, NoData, internal::OperationCodes::write_parameter_value>;

}  // namespace protocol::commands
