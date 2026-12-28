#pragma once

#include "protocol/commands.h"

namespace protocol_handlers {

protocol::commands::ReadParamValue::Response readParamValue(const protocol::commands::ReadParamValue::Request& request);
protocol::commands::WriteParamValue::Response writeParamValue(
    const protocol::commands::WriteParamValue::Request& request);
protocol::commands::GetParamMetadata::Response getParamMetaData(
    const protocol::commands::GetParamMetadata::Request& request);
protocol::commands::GetRegisteredParamIds::Response getParamIds(
    const protocol::commands::GetRegisteredParamIds::Request& request);
protocol::commands::Ping::Response ping(const protocol::commands::Ping::Request& request);

}  // namespace protocol_handlers
