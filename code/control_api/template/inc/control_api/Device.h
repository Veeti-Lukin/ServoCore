#pragma once

#include <concepts>
#include <cstdint>
#include <expected>
#include <limits>

#include "parameter_system/ParameterDeclaration.h"
#include "parameter_system/common.h"
#include "parameter_system/parameter_type_mappings.h"
#include "protocol/commands.h"
#include "protocol/parameter_value.h"
#include "protocol/result_code.h"
#include "serial_communication_framework/MasterHandler.h"

namespace servo_core_control_api {

using ParameterMetaData = parameter_system::ParameterMetaData;

using ParameterID       = parameter_system::ParameterID;

template <typename T>
concept ParameterDeclaration = requires(T t) {
    { T::param_type };  // The param_type static member must exist
    {
        t.id
    };  //-> std::same_as<ParameterID>;  // Non-static member id of type ParameterID //TODO Type checking does nto work
};

// TODO RENAME EVERY METHOD THAT SENDS SOMETHING TO DEVICE AND WAITS FOR RESULT TO FETCH OR TRYGET INSTEAD OF GET AND
// SET

// Forward declaration
class Context;

class Device {
    friend Context;

public:
    ~Device();

    uint8_t getId();

    decltype(protocol::commands::GetRegisteredParamIdsData::ids) fetchRegisteredParamIds();

    ParameterMetaData fetchParameterMetaData(ParameterID id);

    // TODO Tell the caller about a failure, instead of returning zero
    template <parameter_system::ParameterValueType T_ValueType>
    auto readParameterValue(const parameter_system::ParameterDeclaration<T_ValueType>& declaration) {
        using CppType = parameter_system::MapParameterValueTypeToCppType<T_ValueType>::type;
        using protocol::commands::ReadParamValue;

        const auto response = communication_handler_->sendCommandAndReceiveResponseBlocking<ReadParamValue>(
            device_id_, {.parameter_id = declaration.id, .expected_value_type = T_ValueType});

        if (!response || response->result_code != protocol::ResultCode::ok) return CppType{};
        return protocol::parameterValueFromBytes<CppType>(response->data.value).value_or(CppType{});
    }

    /**
     * @return What the device answered, or the reason why there is no answer. The value was written only if the device
     *         answered with ResultCode::ok.
     */
    template <parameter_system::ParameterValueType T_ValueType>
    [[nodiscard]] std::expected<protocol::ResultCode, serial_communication_framework::CommunicationError>
    writeParameterValue(const parameter_system::ParameterDeclaration<T_ValueType>&                   declaration,
                        typename parameter_system::MapParameterValueTypeToCppType<T_ValueType>::type value) {
        using protocol::commands::WriteParamValue;

        const auto response = communication_handler_->sendCommandAndReceiveResponseBlocking<WriteParamValue>(
            device_id_, {.parameter_id        = declaration.id,
                         .expected_value_type = T_ValueType,
                         .value               = protocol::parameterValueToBytes(value)});

        if (!response) return std::unexpected(response.error());
        return response->result_code;
    }

    static constexpr size_t K_MAX_DEVICE_ID = std::numeric_limits<uint8_t>::max();

private:
    explicit Device(uint8_t id, serial_communication_framework::MasterHandler& communication_handler);

    uint8_t                                        device_id_;
    serial_communication_framework::MasterHandler* communication_handler_;

    /*
    template <typename T_Command>
    typename T_Command::Response executeBlockingCommand(typename T_Command::Request) {
        // TODO create
        // VOis ottaa jonmkun "kartan" responseista mitä master puoli olettaa tulevan laittaista ja error messaget
    niistä
        // Sit jos tuleekin joku muu niin throwais exceptionin että unexpected
    }*/
};

}  // namespace servo_core_control_api
