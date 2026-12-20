#pragma once
#include <type_traits>
#include "core/types.h"

namespace exchange::matching {

enum class RequestAction : std::uint8_t { ADD, CANCEL, MODIFY };

// What the gateway hands to the engine (and what the journal stores).
struct InboundOrder {
  RequestAction action{RequestAction::ADD};
  core::Symbol symbol{};
  core::OrderId order_id{0};
  core::ParticipantId participant_id{0};
  core::Side side{core::Side::BUY};
  core::OrderType type{core::OrderType::LIMIT};
  core::TimeInForce tif{core::TimeInForce::GTC};
  core::Price price{0};     // MODIFY: new price
  core::Quantity qty{0};    // MODIFY: new quantity
  core::Timestamp timestamp{0};
};
static_assert(std::is_trivially_copyable_v<InboundOrder>);

} // namespace exchange::matching
