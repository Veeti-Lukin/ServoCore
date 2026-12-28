#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <meta>
#include <span>
#include <type_traits>

#include "assert/assert.h"
#include "utils/StaticList.h"

/**
 * @file
 * @brief Turns request and response structs into payload bytes and back, using C++26 static reflection.
 *
 * The members of a struct are sent in declaration order, without padding, so the struct definition is the only
 * place where the format of a payload is written down. Supported members:
 *
 * | Member                                | Bytes in the payload                                      |
 * |---------------------------------------|-----------------------------------------------------------|
 * | integer, floating point, enum         | the value itself, little-endian (locked in by packets.h)  |
 * | `char[N]`                             | the text up to and including its null terminator          |
 * | `utils::StaticList<T, N>`             | the number of elements in one byte, then the elements     |
 * | struct made of the above              | its members in declaration order                          |
 *
 * Any other member type is a build error.
 *
 * @note Use fixed width integers. The size of types such as size_t differs between the firmware and a PC, so a command
 *       that has one is always refused with protocol_mismatch.
 */

namespace serial_communication_framework {

enum class ParsingError {
    payload_missing_bytes,
    payload_has_extra_bytes,
    payload_does_not_fit,  // A list or a text is longer than the member that should hold it
    string_missing_null_termination,
};

/// Type of the element count that is sent before the elements of a list
using ListSizeType = uint8_t;

namespace internal {

template <typename T>
struct ListTraits : std::false_type {};

template <typename T, size_t N>
struct ListTraits<utils::StaticList<T, N>> : std::true_type {
    using Element                      = T;
    static constexpr size_t K_CAPACITY = N;
    static_assert(N <= std::numeric_limits<ListSizeType>::max(), "The element count does not fit in ListSizeType");
};

template <typename T>
concept Scalar = (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) || std::is_enum_v<T>;

template <typename T>
concept Text = std::is_bounded_array_v<T> && std::is_same_v<std::remove_extent_t<T>, char>;

template <typename T>
concept List = ListTraits<T>::value;

// Inherited members would be left out without a warning, so a struct with a base class is not accepted
template <typename T>
concept PlainStruct = std::is_class_v<T> && std::is_aggregate_v<T> &&
                      std::meta::bases_of(^^T, std::meta::access_context::unchecked()).empty();

template <typename T>
concept Serializable = Scalar<T> || Text<T> || List<T> || PlainStruct<T>;

// define_static_array is needed because the vector returned by nonstatic_data_members_of cannot outlive the
// compile time evaluation, and `template for` needs a range that does
template <PlainStruct T>
consteval auto membersOf() {
    return std::define_static_array(
        std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked()));
}

template <typename T>
void write(const T& value, std::span<uint8_t> target_buffer, size_t& index) {
    static_assert(Serializable<T>, "This type cannot be sent in a payload, see payload_serialization.h");

    if constexpr (Scalar<T>) {
        std::memcpy(&target_buffer[index], &value, sizeof(T));
        index += sizeof(T);
    } else if constexpr (Text<T>) {
        for (const char c : value) {
            target_buffer[index] = static_cast<uint8_t>(c);
            index++;
            if (c == '\0') return;
        }
        ASSERT_WITH_MESSAGE(false, "Text to send is missing its null terminator");
    } else if constexpr (List<T>) {
        write(static_cast<ListSizeType>(value.size()), target_buffer, index);
        for (const auto& element : value) {
            write(element, target_buffer, index);
        }
    } else if constexpr (PlainStruct<T>) {
        template for (constexpr auto member : membersOf<T>()) {
            write(value.[:member:], target_buffer, index);
        }
    }
}

/// Reads @p value from the start of @p bytes, and removes what it used from @p bytes
template <typename T>
std::expected<void, ParsingError> read(T& value, std::span<const uint8_t>& bytes) {
    static_assert(Serializable<T>, "This type cannot be sent in a payload, see payload_serialization.h");

    if constexpr (Scalar<T>) {
        if (bytes.size() < sizeof(T)) return std::unexpected(ParsingError::payload_missing_bytes);

        std::memcpy(&value, bytes.data(), sizeof(T));
        bytes = bytes.subspan(sizeof(T));
        return {};
    } else if constexpr (Text<T>) {
        for (char& c : value) {
            if (bytes.empty()) return std::unexpected(ParsingError::string_missing_null_termination);

            c     = static_cast<char>(bytes.front());
            bytes = bytes.subspan(1);
            if (c == '\0') return {};
        }
        return std::unexpected(ParsingError::payload_does_not_fit);
    } else if constexpr (List<T>) {
        ListSizeType size = 0;
        if (const auto result = read(size, bytes); !result) return result;
        if (size > ListTraits<T>::K_CAPACITY) return std::unexpected(ParsingError::payload_does_not_fit);

        value.clear();
        for (size_t i = 0; i < size; i++) {
            typename ListTraits<T>::Element element{};
            if (const auto result = read(element, bytes); !result) return result;
            value.pushBack(element);
        }
        return {};
    } else if constexpr (PlainStruct<T>) {
        template for (constexpr auto member : membersOf<T>()) {
            if (const auto result = read(value.[:member:], bytes); !result) return result;
        }
        return {};
    }
}

}  // namespace internal

/**
 * @brief The largest number of bytes a @p T can take in a payload.
 */
template <typename T>
consteval size_t maxSerializedSize() {
    static_assert(internal::Serializable<T>, "This type cannot be sent in a payload, see payload_serialization.h");

    if constexpr (internal::Scalar<T>) {
        return sizeof(T);
    } else if constexpr (internal::Text<T>) {
        return std::extent_v<T>;
    } else if constexpr (internal::List<T>) {
        using Traits = internal::ListTraits<T>;
        return sizeof(ListSizeType) + Traits::K_CAPACITY * maxSerializedSize<typename Traits::Element>();
    } else if constexpr (internal::PlainStruct<T>) {
        size_t size = 0;
        template for (constexpr auto member : internal::membersOf<T>()) {
            size += maxSerializedSize<typename[:std::meta::type_of(member):]>();
        }
        return size;
    }
}

/**
 * @brief Writes @p source to the start of @p target_buffer.
 * @param target_buffer Must have room for maxSerializedSize<T>() bytes.
 * @return The part of @p target_buffer that was written.
 */
template <typename T>
[[nodiscard]] std::span<uint8_t> serializePayload(const T& source, std::span<uint8_t> target_buffer) {
    ASSERT_WITH_MESSAGE(target_buffer.size() >= maxSerializedSize<T>(), "Target buffer is too small");

    size_t index = 0;
    internal::write(source, target_buffer, index);
    return target_buffer.subspan(0, index);
}

/**
 * @brief Reads a @p T from @p payload.
 * @return The value, or an error if @p payload is not exactly one @p T.
 */
template <typename T>
[[nodiscard]] std::expected<T, ParsingError> deserializePayload(std::span<const uint8_t> payload) {
    T value{};
    if (const auto result = internal::read(value, payload); !result) return std::unexpected(result.error());
    if (!payload.empty()) return std::unexpected(ParsingError::payload_has_extra_bytes);
    return value;
}

}  // namespace serial_communication_framework
