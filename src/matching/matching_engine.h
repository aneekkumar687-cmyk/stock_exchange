#pragma once
#include <map>
#include <memory>
#include <span>
#include <vector>

#include "matching/order_book.h"

namespace exchange::matching {

// Routes each request to the right symbol's book. Pure function of its inputs:
// same requests in => same events out (this is what makes replay work).
template <std::size_t Capacity = (1U << 18)> class MatchingEngine {
public:
  using Book = OrderBook<Capacity>;

  explicit MatchingEngine(std::span<const core::Symbol> symbols) {
    for (const auto &symbol : symbols) books_.emplace(symbol, std::make_unique<Book>(symbol));
    events_.reserve(4096);
  }

  // The returned span stays valid until the next call to process().
  std::span<const Event> process(const InboundOrder &in) {
    events_.clear();
    const auto it = books_.find(in.symbol);
    if (it == books_.end()) {
      Event e{};
      e.type = EventType::REJECTED; e.timestamp = in.timestamp; e.symbol = in.symbol;
      e.order_id = in.order_id; e.participant = in.participant_id;
      e.reason = ReasonCode::UNKNOWN_SYMBOL;
      events_.push_back(e);
      return events_;
    }
    Book &book = *it->second;
    switch (in.action) {
    case RequestAction::ADD: book.add(in, events_); break;
    case RequestAction::CANCEL: book.cancel(in, events_); break;
    case RequestAction::MODIFY: book.modify(in, events_); break;
    }
    return events_;
  }

  [[nodiscard]] const Book *book(const core::Symbol &symbol) const {
    const auto it = books_.find(symbol);
    return it == books_.end() ? nullptr : it->second.get();
  }

private:
  std::map<core::Symbol, std::unique_ptr<Book>> books_;
  std::vector<Event> events_;
};

} // namespace exchange::matching
