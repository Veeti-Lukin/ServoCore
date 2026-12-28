#pragma once

#include "parameter_system/common.h"
#include "protocol/commands/internal/app_command.h"

namespace protocol::commands {

struct GetParamMetadataRequest {
    parameter_system::ParameterID parameter_id;
};

struct GetParamMetadataData {
    parameter_system::ParameterMetaData meta_data;
};

using GetParamMetadata = internal::AppCommand<GetParamMetadataRequest, GetParamMetadataData,
                                              internal::OperationCodes::get_parameter_metadata>;

}  // namespace protocol::commands
