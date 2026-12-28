#pragma once

#include "parameter_system/common.h"
#include "protocol/commands/internal/app_command.h"
#include "serial_communication_framework/packets.h"
#include "serial_communication_framework/payload_serialization.h"
#include "utils/StaticList.h"

namespace protocol::commands {

struct GetRegisteredParamIdsData {
    // As many as fit in one response after the result code and the size of the list
    static constexpr size_t K_MAX_IDS = serial_communication_framework::ResponsePacket::K_PAYLOAD_MAX_SIZE -
                                        sizeof(ResultCode) - sizeof(serial_communication_framework::ListSizeType);

    utils::StaticList<parameter_system::ParameterID, K_MAX_IDS> ids;
};

using GetRegisteredParamIds =
    internal::AppCommand<serial_communication_framework::commands::EmptyRequest, GetRegisteredParamIdsData,
                         internal::OperationCodes::get_all_registered_parameter_ids>;

}  // namespace protocol::commands
