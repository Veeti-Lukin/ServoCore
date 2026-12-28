#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <span>

#include "utils/StaticList.h"

namespace protocol {

/// Value of a parameter as bytes, because its type is known only at runtime. Has room for the largest parameter types
using ParameterValueBytes = utils::StaticList<uint8_t, sizeof(uint64_t)>;

template <typename T>
[[nodiscard]] ParameterValueBytes parameterValueToBytes(const T& value) {
    static_assert(sizeof(T) <= sizeof(uint64_t), "Type does not fit in ParameterValueBytes");

    auto bytes = std::bit_cast<std::array<uint8_t, sizeof(T)>>(value);
    return ParameterValueBytes(std::span<uint8_t>(bytes));
}

/**
 * @return The value, or nothing if @p bytes does not hold exactly as many bytes as a @p T takes.
 */
template <typename T>
[[nodiscard]] std::optional<T> parameterValueFromBytes(const ParameterValueBytes& bytes) {
    std::array<uint8_t, sizeof(T)> value_bytes{};
    if (bytes.size() != value_bytes.size()) return std::nullopt;

    std::ranges::copy(bytes, value_bytes.begin());
    return std::bit_cast<T>(value_bytes);
}

}  // namespace protocol
