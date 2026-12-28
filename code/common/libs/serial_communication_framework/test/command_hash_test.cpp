#include <gtest/gtest.h>

#include <cstdint>

#include "serial_communication_framework/command_hash.h"
#include "utils/StaticList.h"

namespace {

using serial_communication_framework::calculateCommandHash;
using serial_communication_framework::CommandHash;

struct Empty {};

template <typename T>
constexpr CommandHash K_HASH_OF = calculateCommandHash<T, Empty>();

struct Limits {
    uint16_t max_speed;
    uint16_t max_current;
};

}  // namespace

// Every pair below is the same length in bytes, or can be, so only the hash can tell them apart

TEST(CommandHash, is_the_same_for_the_same_struct) {
    struct LimitsUnderAnotherName {
        uint16_t max_speed;
        uint16_t max_current;
    };
    EXPECT_EQ(K_HASH_OF<Limits>, K_HASH_OF<LimitsUnderAnotherName>);
}

TEST(CommandHash, notices_swapped_members) {
    struct Swapped {
        uint16_t max_current;
        uint16_t max_speed;
    };
    EXPECT_NE(K_HASH_OF<Limits>, K_HASH_OF<Swapped>);
}

TEST(CommandHash, notices_a_changed_type) {
    struct Unsigned {
        uint32_t value;
    };
    struct Signed {
        int32_t value;
    };
    struct Real {
        float value;
    };
    EXPECT_NE(K_HASH_OF<Unsigned>, K_HASH_OF<Signed>);
    EXPECT_NE(K_HASH_OF<Unsigned>, K_HASH_OF<Real>);
}

TEST(CommandHash, notices_an_added_member) {
    struct WithPower {
        uint16_t max_speed;
        uint16_t max_current;
        uint16_t max_power;
    };
    EXPECT_NE(K_HASH_OF<Limits>, K_HASH_OF<WithPower>);
}

namespace {
enum class Mode : uint8_t { off = 0, on = 1 };
enum class RenumberedMode : uint8_t { off = 1, on = 0 };
enum class ExtendedMode : uint8_t { off = 0, on = 1, automatic = 2 };

template <typename T>
struct Holder {
    T value;
};
}  // namespace

TEST(CommandHash, notices_changed_enumerators) {
    EXPECT_NE(K_HASH_OF<Holder<Mode>>, K_HASH_OF<Holder<RenumberedMode>>);
    EXPECT_NE(K_HASH_OF<Holder<Mode>>, K_HASH_OF<Holder<ExtendedMode>>);
}

TEST(CommandHash, notices_changed_capacities) {
    struct ShortText {
        char value[8];
    };
    struct LongText {
        char value[9];
    };
    EXPECT_NE(K_HASH_OF<ShortText>, K_HASH_OF<LongText>);
    EXPECT_NE((K_HASH_OF<Holder<utils::StaticList<uint8_t, 8>>>), (K_HASH_OF<Holder<utils::StaticList<uint8_t, 9>>>));
}

TEST(CommandHash, notices_a_change_inside_a_nested_struct) {
    EXPECT_NE(K_HASH_OF<Holder<Holder<uint32_t>>>, K_HASH_OF<Holder<Holder<float>>>);
}

TEST(CommandHash, covers_the_response_and_tells_it_from_the_request) {
    EXPECT_NE((calculateCommandHash<Empty, Limits>()), (calculateCommandHash<Empty, Empty>()));
    EXPECT_NE((calculateCommandHash<Empty, Limits>()), (calculateCommandHash<Limits, Empty>()));
}
