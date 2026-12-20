#pragma once
// Basic vocabulary types. Everything is a small trivially-copyable value so it
// can travel through lock-free queues and be written to disk as raw bytes.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace exchange::core {

using Price = std::int64_t; // fixed point: real price = Price / PRICE_SCALE
using Quantity = std::uint32_t;
using OrderId = std::uint64_t;
using SequenceNumber = std::uint64_t;
using Timestamp = std::uint64_t;
using ParticipantId = std::uint32_t;

inline constexpr Price PRICE_SCALE = 10'000; // 4 decimal places

enum class Side : std::uint8_t { BUY, SELL };

// What the order IS (LIMIT/MARKET) is kept separate from HOW LONG it lives
// (TimeInForce). Mixing them in one enum is a common design smell.
enum class OrderType : std::uint8_t { LIMIT, MARKET };
enum class TimeInForce : std::uint8_t { GTC, IOC, FOK, POST_ONLY };

[[nodiscard]] constexpr Side opposite(Side side) noexcept {
  return side == Side::BUY ? Side::SELL : Side::BUY;
}

[[nodiscard]] constexpr Price to_price(double value) noexcept {
  return static_cast<Price>(value * PRICE_SCALE + (value >= 0 ? 0.5 : -0.5));
}

[[nodiscard]] constexpr double to_double(Price price) noexcept {
  return static_cast<double>(price) / PRICE_SCALE;
}

// ---- Symbol: fixed 8 bytes, no heap, comparable (std::array has <=>) -------
using Symbol = std::array<char, 8>;

[[nodiscard]] constexpr Symbol make_symbol(std::string_view text) noexcept {
  Symbol symbol{};
  const auto length = std::min(symbol.size(), text.size());
  for (std::size_t i = 0; i < length; ++i) symbol[i] = text[i];
  return symbol;
}

[[nodiscard]] constexpr std::string_view symbol_view(const Symbol &symbol) noexcept {
  std::size_t length = 0;
  while (length < symbol.size() && symbol[length] != '\0') ++length;
  return std::string_view(symbol.data(), length);
}

// ---- Order id = (participant << 32) | client_order_id ---------------------
// Clients only ever send a 32-bit id. The gateway glues the participant on, so
// ids are globally unique and nobody can touch another participant's order.
[[nodiscard]] constexpr OrderId make_order_id(ParticipantId participant,
                                              std::uint32_t client_id) noexcept {
  return (static_cast<OrderId>(participant) << 32) | client_id;
}
[[nodiscard]] constexpr std::uint32_t client_part(OrderId id) noexcept {
  return static_cast<std::uint32_t>(id & 0xFFFFFFFFULL);
}

static_assert(std::is_trivially_copyable_v<Symbol>);

} // namespace exchange::core
