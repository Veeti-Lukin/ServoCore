#pragma once

#include <cstddef>
#include <cstdint>
#include <meta>
#include <string_view>
#include <type_traits>

#include "serial_communication_framework/payload_serialization.h"

/**
 * @file
 * @brief Build time hash of the structs of a command, used to notice that master and slave were built from
 *        different versions of them.
 *
 * The hash covers everything that decides how the payload bytes are read: the names, order, sizes and kinds of the
 * members, the capacities of lists and texts, nested structs, and the names and values of enumerators. Names are
 * included because swapping two members of the same type changes nothing else.
 *
 * Names of types are left out: the same type can have a different name on the firmware and on a PC (int32_t is a
 * long on one and an int on the other).
 */

namespace serial_communication_framework {

using CommandHash = uint16_t;

namespace internal {

/// FNV-1a, a simple hash that is fed one byte at a time
class HashBuilder {
public:
    consteval void addByte(uint8_t byte) {
        state_ ^= byte;
        state_ *= 16777619U;
    }

    consteval void addNumber(uint64_t number) {
        for (size_t i = 0; i < sizeof(number); i++) {
            addByte(static_cast<uint8_t>(number >> (8 * i)));
        }
    }

    consteval void addText(std::string_view text) {
        addNumber(text.size());
        for (const char c : text) {
            addByte(static_cast<uint8_t>(c));
        }
    }

    [[nodiscard]] consteval CommandHash result() const {
        // Both halves are mixed together, so that no part of the state is thrown away
        return static_cast<CommandHash>((state_ >> 16) ^ (state_ & 0xFFFF));
    }

private:
    uint32_t state_ = 2166136261U;
};

template <typename T>
consteval void addType(HashBuilder& hash) {
    static_assert(Serializable<T>, "This type cannot be sent in a payload, see payload_serialization.h");

    if constexpr (std::is_enum_v<T>) {
        hash.addText("enum");
        hash.addNumber(sizeof(T));
        template for (constexpr auto enumerator : std::define_static_array(std::meta::enumerators_of(^^T))) {
            hash.addText(std::meta::identifier_of(enumerator));
            hash.addNumber(static_cast<uint64_t>([:enumerator:]));
        }
    } else if constexpr (std::is_same_v<T, char>) {
        // On its own, because a char is signed on a PC and unsigned on ARM
        hash.addText("char");
    } else if constexpr (std::is_floating_point_v<T>) {
        hash.addText("floating point");
        hash.addNumber(sizeof(T));
    } else if constexpr (std::is_integral_v<T>) {
        hash.addText(std::is_signed_v<T> ? "signed" : "unsigned");
        hash.addNumber(sizeof(T));
    } else if constexpr (Text<T>) {
        hash.addText("text");
        hash.addNumber(std::extent_v<T>);
    } else if constexpr (List<T>) {
        hash.addText("list");
        hash.addNumber(ListTraits<T>::K_CAPACITY);
        addType<typename ListTraits<T>::Element>(hash);
    } else if constexpr (PlainStruct<T>) {
        hash.addText("struct");
        hash.addNumber(membersOf<T>().size());
        template for (constexpr auto member : membersOf<T>()) {
            hash.addText(std::meta::identifier_of(member));
            addType<typename[:std::meta::type_of(member):]>(hash);
        }
    }
}

}  // namespace internal

template <typename T_Request, typename T_Response>
consteval CommandHash calculateCommandHash() {
    internal::HashBuilder hash;
    internal::addType<T_Request>(hash);
    internal::addType<T_Response>(hash);
    return hash.result();
}

}  // namespace serial_communication_framework
