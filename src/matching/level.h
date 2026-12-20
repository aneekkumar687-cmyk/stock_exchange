#pragma once
#include "matching/order.h"

namespace exchange::matching {

// All resting orders at one price, oldest first (price-TIME priority).
struct Level {
  core::Price price{0};
  core::Quantity total_qty{0};
  std::uint32_t count{0};
  Order *head{nullptr};
  Order *tail{nullptr};

  void push_back(Order *order) noexcept {
    order->prev = tail;
    order->next = nullptr;
    order->level = this;
    if (tail != nullptr) tail->next = order; else head = order;
    tail = order;
    total_qty += order->qty;
    ++count;
  }

  // Subtracts the order's CURRENT qty, so reduce total_qty first when filling.
  void unlink(Order *order) noexcept {
    if (order->prev != nullptr) order->prev->next = order->next; else head = order->next;
    if (order->next != nullptr) order->next->prev = order->prev; else tail = order->prev;
    total_qty -= order->qty;
    --count;
    order->prev = order->next = nullptr;
    order->level = nullptr;
  }

  [[nodiscard]] bool empty() const noexcept { return head == nullptr; }
};

} // namespace exchange::matching
