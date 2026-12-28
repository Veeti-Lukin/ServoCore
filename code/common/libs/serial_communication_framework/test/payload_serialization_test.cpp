#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

#include "serial_communication_framework/payload_serialization.h"
#include "utils/StaticList.h"

namespace {

using serial_communication_framework::deserializePayload;
using serial_communication_framework::maxSerializedSize;
using serial_communication_framework::ParsingError;
using serial_communication_framework::serializePayload;

enum class Mode : uint8_t { off = 0, on = 7 };

struct Numbers {
    uint8_t  small;
    uint32_t big;  // Has padding before it in memory, which must not be sent
    int16_t  negative;
    float    real;
    Mode     mode;
};

struct WithText {
    char    name[5];
    uint8_t after;
};

struct WithList {
    utils::StaticList<uint16_t, 3> items;
    uint8_t                        after;
};

struct Nested {
    uint8_t  before;
    WithText inner;
};

struct Empty {};

template <typename T>
std::vector<uint8_t> toBytes(const T& value) {
    uint8_t                  buffer[maxSerializedSize<T>() + 1] = {};
    const std::span<uint8_t> written                            = serializePayload(value, buffer);
    return {written.begin(), written.end()};
}

template <typename T>
ParsingError errorOf(const std::vector<uint8_t>& bytes) {
    const auto result = deserializePayload<T>(bytes);
    EXPECT_FALSE(result.has_value());
    return result.error();
}

}  // namespace

static_assert(maxSerializedSize<Numbers>() == 1 + 4 + 2 + 4 + 1);
static_assert(maxSerializedSize<WithText>() == 5 + 1);
static_assert(maxSerializedSize<WithList>() == 1 + 3 * 2 + 1);
static_assert(maxSerializedSize<Nested>() == 1 + maxSerializedSize<WithText>());
static_assert(maxSerializedSize<Empty>() == 0);

// ################################## FORMAT ########################################
TEST(PayloadSerialization, numbers_are_little_endian_without_padding) {
    const std::vector<uint8_t> expected{0x01, 0x78, 0x56, 0x34, 0x12, 0xFE, 0xFF, 0x00, 0x00, 0x80, 0x3F, 0x07};
    ASSERT_EQ(toBytes(Numbers{0x01, 0x12345678, -2, 1.0f, Mode::on}), expected);
}

TEST(PayloadSerialization, text_ends_at_its_null_terminator) {
    ASSERT_EQ(toBytes(WithText{"ab", 9}), (std::vector<uint8_t>{'a', 'b', 0, 9}));
}

TEST(PayloadSerialization, list_starts_with_its_element_count) {
    ASSERT_EQ(toBytes(WithList{{0x0102, 0x0304}, 9}), (std::vector<uint8_t>{2, 0x02, 0x01, 0x04, 0x03, 9}));
}

TEST(PayloadSerialization, empty_struct_has_no_bytes) { ASSERT_TRUE(toBytes(Empty{}).empty()); }

// ################################## ROUND TRIP ####################################
TEST(PayloadSerialization, numbers_survive_a_round_trip) {
    const auto result = deserializePayload<Numbers>(toBytes(Numbers{200, 4000000000, -300, 3.5f, Mode::on}));
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->small, 200);
    EXPECT_EQ(result->big, 4000000000);
    EXPECT_EQ(result->negative, -300);
    EXPECT_EQ(result->real, 3.5f);
    EXPECT_EQ(result->mode, Mode::on);
}

TEST(PayloadSerialization, nested_struct_survives_a_round_trip) {
    const auto result = deserializePayload<Nested>(toBytes(Nested{1, {"abcd", 2}}));
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->before, 1);
    EXPECT_STREQ(result->inner.name, "abcd");
    EXPECT_EQ(result->inner.after, 2);
}

TEST(PayloadSerialization, full_and_empty_lists_survive_a_round_trip) {
    const auto full = deserializePayload<WithList>(toBytes(WithList{{1, 2, 3}, 9}));
    ASSERT_TRUE(full.has_value());
    EXPECT_TRUE(std::ranges::equal(full->items, std::vector<uint16_t>{1, 2, 3}));
    EXPECT_EQ(full->after, 9);

    const auto empty = deserializePayload<WithList>(toBytes(WithList{{}, 9}));
    ASSERT_TRUE(empty.has_value());
    EXPECT_TRUE(empty->items.empty());
}

// ################################## BAD PAYLOADS ##################################
TEST(PayloadSerialization, every_shortened_payload_is_refused) {
    const std::vector<uint8_t> whole = toBytes(Numbers{1, 2, 3, 4.0f, Mode::on});
    for (size_t size = 0; size < whole.size(); size++) {
        EXPECT_EQ(errorOf<Numbers>({whole.begin(), whole.begin() + size}), ParsingError::payload_missing_bytes);
    }
}

TEST(PayloadSerialization, extra_bytes_are_refused) {
    EXPECT_EQ(errorOf<WithText>({'a', 0, 9, 1}), ParsingError::payload_has_extra_bytes);
    EXPECT_EQ(errorOf<Empty>({1}), ParsingError::payload_has_extra_bytes);
}

TEST(PayloadSerialization, text_longer_than_its_member_is_refused) {
    EXPECT_EQ(errorOf<WithText>({'a', 'b', 'c', 'd', 'e', 0, 9}), ParsingError::payload_does_not_fit);
}

TEST(PayloadSerialization, text_without_null_terminator_is_refused) {
    EXPECT_EQ(errorOf<WithText>({'a', 'b'}), ParsingError::string_missing_null_termination);
}

TEST(PayloadSerialization, list_longer_than_its_member_is_refused) {
    EXPECT_EQ(errorOf<WithList>({4, 1, 0, 2, 0, 3, 0, 4, 0, 9}), ParsingError::payload_does_not_fit);
}
