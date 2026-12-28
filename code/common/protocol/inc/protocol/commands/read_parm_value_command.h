#pragma once

#include "parameter_system/common.h"
#include "protocol/commands/internal/app_command.h"
#include "protocol/parameter_value.h"

namespace protocol::commands {

struct ReadParamValueRequest {
    parameter_system::ParameterID parameter_id;
    // slave returns ResultCode::type_mismatch if it doesn't
    // match the registered parameter, preventing the master from misinterpreting bytes. This could happen IE. if
    // control api compilation with protocol is stale compared to firmware
    parameter_system::ParameterValueType expected_value_type;
};

struct ReadParamValueData {
    ParameterValueBytes value;
};

using ReadParamValue = internal::AppCommand<ReadParamValueRequest, ReadParamValueData,
                                            internal::OperationCodes::read_parameter_value>;

}  // namespace protocol::commands
