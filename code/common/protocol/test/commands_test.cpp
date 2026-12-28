#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "protocol/commands.h"
#include "protocol/parameter_value.h"
#include "serial_communication_framework/payload_serialization.h"

namespace {

using protocol::parameterValueFromBytes;
using protocol::parameterValueToBytes;
using protocol::ResultCode;
using serial_communication_framework::deserializePayload;
using serial_communication_framework::maxSerializedSize;
using serial_communication_framework::serializePayload;

template <typename T>
std::vector<uint8_t> toBytes(const T& value) {
    uint8_t                  buffer[maxSerializedSize<T>() + 1] = {};
    const std::span<uint8_t> written                            = serializePayload(value, buffer);
    return {written.begin(), written.end()};
}

}  // namespace

TEST(ParameterValue, survives_a_round_trip) {
    EXPECT_EQ(parameterValueFromBytes<uint8_t>(parameterValueToBytes<uint8_t>(200)), 200);
    EXPECT_EQ(parameterValueFromBytes<float>(parameterValueToBytes(3.5f)), 3.5f);
    EXPECT_EQ(parameterValueFromBytes<double>(parameterValueToBytes(-1.25)), -1.25);
    EXPECT_EQ(parameterValueFromBytes<uint64_t>(parameterValueToBytes(UINT64_MAX)), UINT64_MAX);
    EXPECT_EQ(parameterValueFromBytes<bool>(parameterValueToBytes(true)), true);
}

TEST(ParameterValue, of_the_wrong_size_is_not_returned) {
    EXPECT_EQ(parameterValueFromBytes<uint32_t>(parameterValueToBytes<uint16_t>(1)), std::nullopt);
    EXPECT_EQ(parameterValueFromBytes<uint16_t>(parameterValueToBytes<uint32_t>(1)), std::nullopt);
}

TEST(Response, starts_with_the_result_code) {
    const protocol::commands::ReadParamValue::Response response{
        .result_code = ResultCode::ok, .data = {.value = parameterValueToBytes<uint16_t>(0x0102)}};
    EXPECT_EQ(toBytes(response), (std::vector<uint8_t>{static_cast<uint8_t>(ResultCode::ok), 2, 0x02, 0x01}));
}

TEST(Response, without_data_is_only_the_result_code) {
    const protocol::commands::WriteParamValue::Response response{.result_code = ResultCode::forbidden};
    EXPECT_EQ(toBytes(response), std::vector<uint8_t>{static_cast<uint8_t>(ResultCode::forbidden)});
}

TEST(Response, whose_result_was_forgotten_is_not_ok) {
    EXPECT_NE(protocol::commands::WriteParamValue::Response{}.result_code, ResultCode::ok);
}

TEST(GetParamMetadata, meta_data_survives_a_round_trip) {
    using parameter_system::ParameterCategory;
    using parameter_system::ParameterValueType;
    using parameter_system::ReadWriteAccess;
    using Response = protocol::commands::GetParamMetadata::Response;

    const Response sent{.result_code = ResultCode::ok,
                        .data        = {.meta_data = {.id                = 7,
                                                      .category          = ParameterCategory::signal,
                                                      .value_type        = ParameterValueType::floating_point,
                                                      .read_write_access = ReadWriteAccess::read_only,
                                                      .name              = "Motor speed"}}};

    const auto received = deserializePayload<Response>(toBytes(sent));
    ASSERT_TRUE(received.has_value());
    EXPECT_EQ(received->result_code, ResultCode::ok);
    EXPECT_EQ(received->data.meta_data.id, 7);
    EXPECT_EQ(received->data.meta_data.category, ParameterCategory::signal);
    EXPECT_EQ(received->data.meta_data.value_type, ParameterValueType::floating_point);
    EXPECT_EQ(received->data.meta_data.read_write_access, ReadWriteAccess::read_only);
    EXPECT_STREQ(received->data.meta_data.name, "Motor speed");
}

// A device with outdated commands can still be found only as long as this never changes
TEST(Ping, hash_stays_the_same) { EXPECT_EQ(protocol::commands::Ping::K_HASH, 23854); }
