#include "protocol_handlers.h"

#include <array>
#include <span>

#include "parameter_system/ParameterDatabase.h"
#include "parameter_system/common.h"

extern parameter_system::ParameterDatabase parameter_database;

namespace protocol_handlers {

using protocol::ParameterValueBytes;
using protocol::ResultCode;

protocol::commands::ReadParamValue::Response readParamValue(
    const protocol::commands::ReadParamValue::Request& request) {
    parameter_system::ParameterDefinition* param = parameter_database.getParameterDefinitionById(request.parameter_id);
    if (param == nullptr) return {.result_code = ResultCode::invalid_id};

    // Sanity check that type master and firmware has for the parameter is the same. Could drift if master has a stale
    // build of control_api for example
    if (param->getMetaData().value_type != request.expected_value_type) {
        return {.result_code = ResultCode::type_mismatch};
    }

    std::array<uint8_t, sizeof(uint64_t)> value{};
    size_t                                value_size = 0;
    if (param->getValueRaw(value, &value_size) != parameter_system::ReadWriteResult::ok) {
        // TODO, probably should handle these somehow
        return {.result_code = ResultCode::unexpected_local_error};
    }

    return {.result_code = ResultCode::ok,
            .data        = {.value = ParameterValueBytes(std::span<uint8_t>(value).first(value_size))}};
}

protocol::commands::WriteParamValue::Response writeParamValue(
    const protocol::commands::WriteParamValue::Request& request) {
    parameter_system::ParameterDefinition* param = parameter_database.getParameterDefinitionById(request.parameter_id);
    if (param == nullptr) return {.result_code = ResultCode::invalid_id};

    // Sanity check that type master and firmware has for the parameter is the same. Could drift if master has a stale
    // build of control_api for example
    if (param->getMetaData().value_type != request.expected_value_type) {
        return {.result_code = ResultCode::type_mismatch};
    }

    ParameterValueBytes value = request.value;
    switch (param->setValueRaw({value.data(), value.size()})) {
        case parameter_system::ReadWriteResult::ok:
            return {.result_code = ResultCode::ok};
        case parameter_system::ReadWriteResult::not_allowed:
            return {.result_code = ResultCode::forbidden};
        default:
            // TODO, probably should handle these somehow
            return {.result_code = ResultCode::unexpected_local_error};
    }
}

protocol::commands::GetParamMetadata::Response getParamMetaData(
    const protocol::commands::GetParamMetadata::Request& request) {
    parameter_system::ParameterDefinition* param = parameter_database.getParameterDefinitionById(request.parameter_id);
    if (param == nullptr) return {.result_code = ResultCode::invalid_id};

    return {.result_code = ResultCode::ok, .data = {.meta_data = param->getMetaData()}};
}

protocol::commands::GetRegisteredParamIds::Response getParamIds(
    const protocol::commands::GetRegisteredParamIds::Request& request) {
    (void)request;  // unused

    protocol::commands::GetRegisteredParamIds::Response response;

    for (size_t i = 0; i < parameter_database.getAmountOfRegisteredParameters(); i++) {
        ASSERT_WITH_MESSAGE(!response.data.ids.full(), "Too many registered parameters for response buffer");

        parameter_system::ParameterDefinition* param = parameter_database.getParameterDefinitionByIndex(i);
        response.data.ids.pushBack(param->getMetaData().id);
    }

    response.result_code = ResultCode::ok;
    return response;
}

protocol::commands::Ping::Response ping(const protocol::commands::Ping::Request& request) {
    (void)request;  // unused
    return {};
}

}  // namespace protocol_handlers
