#pragma once

#include <array>
#include <cstdint>
#include <type_traits>

namespace exchange {

using Price    = std::int64_t;  // Fixed-point integer price (avoids float non-determinism)
using Quantity = std::uint64_t;
using OrderId  = std::uint64_t;
using SeqNum   = std::uint64_t;

enum class Side : std::uint8_t {
    Buy = 0,
    Sell = 1
};

enum class OrderType : std::uint8_t {
    Limit = 0,
    Market,
    IOC,
    FOK,
    PostOnly
};

enum class OrderStatus : std::uint8_t {
    New = 0,
    PartiallyFilled,
    Filled,
    Cancelled,
    Rejected
};

struct Symbol {
    std::array<char, 8> data{};

    constexpr Symbol() = default;
    constexpr Symbol(const char* s) {
        for (std::size_t i = 0; i < data.size() && s[i] != '\0'; ++i) {
            data[i] = s[i];
        }
    }
};

static_assert(std::is_trivially_copyable_v<Symbol>);

}  // namespace exchange
