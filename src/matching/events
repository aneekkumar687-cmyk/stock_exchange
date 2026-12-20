#pragma once
#include <cstdint>
#include <type_traits>
#include "core/types.h"

namespace exchange::matching {

using core::OrderId;
using core::ParticipantId;
using core::Price;
using core::Quantity;
using core::SequenceNumber;
using core::Side;
using core::Symbol;
using core::Timestamp;

enum class ReasonCode : std::uint16_t {
  NONE = 0,
  ZERO_QUANTITY,
  INVALID_PRICE,
  INVALID_TIF,
  INVALID_SIDE,
  INVALID_ORDER_TYPE,
  DUPLICATE_ORDER_ID,
  ORDER_NOT_FOUND,
  NOT_OWNER,
  UNKNOWN_SYMBOL,
  BOOK_EMPTY,
  FOK_INSUFFICIENT_LIQUIDITY,
  POST_ONLY_WOULD_CROSS,
  INVALID_MODIFICATION,
  POOL_EXHAUSTED,
  QUEUE_FULL,        
  IOC_REMAINDER,     
  REPLACED,          
};

enum class EventType : std::uint8_t {
  ACCEPTED,     
  REJECTED,     
  TRADE,        
  CANCELED,     
  REDUCED,      
  LEVEL_UPDATE, 
};

struct Event {
  SequenceNumber sequence{0};
  Timestamp timestamp{0};
  OrderId order_id{0};
  OrderId counter_order_id{0};
  Price price{0};
  Symbol symbol{};
  ParticipantId participant{0};
  ParticipantId counter_participant{0};
  Quantity qty{0};
  Quantity remaining{0};
  Quantity counter_remaining{0};
  EventType type{EventType::REJECTED};
  Side side{Side::BUY};
  ReasonCode reason{ReasonCode::NONE};
};
static_assert(std::is_trivially_copyable_v<Event>);

inline constexpr std::uint64_t HASH_SEED = 0xcbf29ce484222325ULL;

// Order-sensitive checksum of an event stream. Hashes field by field (never raw
// bytes) so struct padding cannot make two identical runs look different.
inline void fold_event(std::uint64_t &h, const Event &e) noexcept {
  auto mix = [&h](std::uint64_t v) { h = (h ^ v) * 0x100000001b3ULL; };
  mix(e.sequence); mix(e.timestamp); mix(e.order_id); mix(e.counter_order_id);
  mix(static_cast<std::uint64_t>(e.price));
  mix(e.participant); mix(e.counter_participant);
  mix(e.qty); mix(e.remaining); mix(e.counter_remaining);
  mix(static_cast<std::uint64_t>(e.type));
  mix(static_cast<std::uint64_t>(e.side));
  mix(static_cast<std::uint64_t>(e.reason));
  for (char c : e.symbol) mix(static_cast<unsigned char>(c));
}

} // namespace exchange::matching
