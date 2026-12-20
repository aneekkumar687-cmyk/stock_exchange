#pragma once
#include "core/types.h"

namespace exchange::matching {

struct Level;

// Exactly one cache line. Orders at the same price form a doubly linked list
// (prev/next) so cancel is O(1) and FIFO order is the list order.
struct alignas(64) Order {
  core::OrderId id{0};
  core::Price price{0};
  core::Timestamp timestamp{0};
  Order *prev{nullptr};
  Order *next{nullptr};
  Level *level{nullptr};
  core::Quantity qty{0}; // remaining quantity
  core::ParticipantId participant{0};
  core::Side side{core::Side::BUY};
  core::OrderType type{core::OrderType::LIMIT};
  core::TimeInForce tif{core::TimeInForce::GTC};
};
static_assert(sizeof(Order) == 64, "Order must stay one cache line");

} // namespace exchange::matching
