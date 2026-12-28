#include "control_api/Device.h"

#include "parameter_system/common.h"

namespace servo_core_control_api {
Device::~Device() {}

uint8_t Device::getId() { return device_id_; }

decltype(protocol::commands::GetRegisteredParamIdsData::ids) Device::fetchRegisteredParamIds() {
    using protocol::commands::GetRegisteredParamIds;

    const auto response =
        communication_handler_->sendCommandAndReceiveResponseBlocking<GetRegisteredParamIds>(device_id_, {});

    if (!response || response->result_code != protocol::ResultCode::ok) {
        // TODO throw
        return {};
    }

    return response->data.ids;
}

ParameterMetaData Device::fetchParameterMetaData(ParameterID id) {
    using protocol::commands::GetParamMetadata;

    const auto response = communication_handler_->sendCommandAndReceiveResponseBlocking<GetParamMetadata>(
        device_id_, {.parameter_id = id});

    if (!response || response->result_code != protocol::ResultCode::ok) {
        // TODO throw
        return {};
    }

    return response->data.meta_data;
}

Device::Device(uint8_t id, serial_communication_framework::MasterHandler& communication_handler)
    : device_id_(id), communication_handler_(&communication_handler) {}

}  // namespace servo_core_control_api