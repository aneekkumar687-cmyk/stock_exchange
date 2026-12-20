#pragma once
// One order book = one symbol. Single-threaded by design: the engine thread is
// the only one that ever touches it, so there are no locks anywhere.

#include <algorithm>
#include <cstddef>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include "core/memory_pool.h"
#include "matching/events.h"
#include "matching/level.h"
#include "matching/request.h"

namespace exchange::matching {

template <std::size_t Capacity> class OrderBook {
  using BidLevels = std::map<Price, Level, std::greater<Price>>; // best = begin()
  using AskLevels = std::map<Price, Level, std::less<Price>>;    // best = begin()

public:
  explicit OrderBook(Symbol symbol) : symbol_(symbol) { orders_.reserve(1U << 14); }
  OrderBook(const OrderBook &) = delete;
  OrderBook &operator=(const OrderBook &) = delete;

  // ------------------------------------------------------------------ ADD --
  void add(const InboundOrder &in, std::vector<Event> &out) {
    out_ = &out;
    if (const auto reason = validate(in, /*check_duplicate=*/true)) {
      reject(in, *reason);
      return;
    }
    Order *order = make_order(in);
    if (order == nullptr) [[unlikely]] {
      reject(in, ReasonCode::POOL_EXHAUSTED);
      return;
    }
    emit_accepted(*order);
    run(*order);
  }

  // --------------------------------------------------------------- CANCEL --
  void cancel(const InboundOrder &in, std::vector<Event> &out) {
    out_ = &out;
    Order *order = find_owned(in);
    if (order == nullptr) return; // reject already emitted
    emit_canceled(*order, order->qty, ReasonCode::NONE, in.timestamp);
    detach(*order, in.timestamp);
    pool_.destroy(order);
  }

  // --------------------------------------------------------------- MODIFY --
  // Same price + smaller qty  -> reduce in place (keeps queue position).
  // Anything else             -> cancel/replace (goes to the back of the queue).
  void modify(const InboundOrder &in, std::vector<Event> &out) {
    out_ = &out;
    Order *order = find_owned(in);
    if (order == nullptr) return;
    if (in.qty == 0) { reject(in, ReasonCode::ZERO_QUANTITY); return; }
    if (in.price <= 0) { reject(in, ReasonCode::INVALID_PRICE); return; }

    if (in.price == order->price) {
      if (in.qty == order->qty) { reject(in, ReasonCode::INVALID_MODIFICATION); return; }
      if (in.qty < order->qty) {
        order->level->total_qty -= order->qty - in.qty;
        order->qty = in.qty;
        Event e = base(EventType::REDUCED, in.timestamp);
        e.order_id = order->id; e.participant = order->participant; e.remaining = order->qty;
        push(e);
        emit_level(order->side, order->price, order->level->total_qty, in.timestamp);
        return;
      }
    }

    InboundOrder replacement{};
    replacement.symbol = symbol_;
    replacement.order_id = order->id;
    replacement.participant_id = order->participant;
    replacement.side = order->side;
    replacement.type = core::OrderType::LIMIT;
    replacement.tif = order->tif;
    replacement.price = in.price;
    replacement.qty = in.qty;
    replacement.timestamp = in.timestamp;

    // Validate BEFORE touching the old order: a bad modify must not lose it.
    if (const auto reason = validate(replacement, /*check_duplicate=*/false)) {
      reject(in, *reason);
      return;
    }
    emit_canceled(*order, order->qty, ReasonCode::REPLACED, in.timestamp);
    detach(*order, in.timestamp);
    pool_.destroy(order);

    Order *fresh = make_order(replacement); // we just freed a slot, cannot fail
    emit_accepted(*fresh);
    run(*fresh);
  }

  // ------------------------------------------------------------ read-only --
  [[nodiscard]] std::optional<Price> best_bid() const noexcept {
    return bids_.empty() ? std::nullopt : std::optional<Price>(bids_.begin()->first);
  }
  [[nodiscard]] std::optional<Price> best_ask() const noexcept {
    return asks_.empty() ? std::nullopt : std::optional<Price>(asks_.begin()->first);
  }
  [[nodiscard]] std::size_t resting_orders() const noexcept { return orders_.size(); }
  [[nodiscard]] Quantity qty_at(Side side, Price price) const noexcept {
    if (side == Side::BUY) { auto it = bids_.find(price); return it == bids_.end() ? 0 : it->second.total_qty; }
    auto it = asks_.find(price); return it == asks_.end() ? 0 : it->second.total_qty;
  }

private:
  // ------------------------------------------------------------ matching --
  // Core idea: while the best opposite level is marketable, eat orders from the
  // front of that level (oldest first) at the MAKER's price.
  template <typename Levels> void sweep(Order &taker, Levels &opposite, Side maker_side) {
    while (taker.qty > 0 && !opposite.empty()) {
      auto it = opposite.begin();
      Level &level = it->second;
      if (!marketable(taker, level.price)) break;

      while (taker.qty > 0 && level.head != nullptr) {
        Order &maker = *level.head;
        const Quantity fill = std::min(taker.qty, maker.qty);
        taker.qty -= fill;
        maker.qty -= fill;
        level.total_qty -= fill;
        emit_trade(taker, maker, fill);
        if (maker.qty == 0) {
          level.unlink(&maker);
          orders_.erase(maker.id);
          pool_.destroy(&maker);
        }
      }

      const Price price = level.price;
      const Quantity total = level.total_qty;
      const bool gone = level.empty();
      if (gone) opposite.erase(it);
      emit_level(maker_side, price, gone ? 0 : total, taker.timestamp);
    }
  }

  // Shared tail of ADD and MODIFY(replace): match, then rest or cancel leftover.
  void run(Order &order) {
    if (order.side == Side::BUY) sweep(order, asks_, Side::SELL);
    else sweep(order, bids_, Side::BUY);

    if (order.qty == 0) { pool_.destroy(&order); return; }

    const bool may_rest = order.type == core::OrderType::LIMIT &&
                          (order.tif == core::TimeInForce::GTC ||
                           order.tif == core::TimeInForce::POST_ONLY);
    if (may_rest) { rest(order); return; }

    emit_canceled(order, order.qty, ReasonCode::IOC_REMAINDER, order.timestamp);
    pool_.destroy(&order);
  }

  void rest(Order &order) {
    Level &level = order.side == Side::BUY ? level_at(bids_, order.price)
                                           : level_at(asks_, order.price);
    level.push_back(&order);
    orders_[order.id] = &order;
    emit_level(order.side, order.price, level.total_qty, order.timestamp);
  }

  // Remove a RESTING order from its level (and the index); caller frees it.
  void detach(Order &order, Timestamp ts) {
    Level *level = order.level;
    const Price price = level->price;
    level->unlink(&order);
    const Quantity total = level->total_qty;
    const bool gone = level->empty();
    if (gone) { // erase empty levels so the map never grows without bound
      if (order.side == Side::BUY) bids_.erase(price); else asks_.erase(price);
    }
    orders_.erase(order.id);
    emit_level(order.side, price, gone ? 0 : total, ts);
  }

  template <typename Levels> static Level &level_at(Levels &levels, Price price) {
    auto [it, inserted] = levels.try_emplace(price);
    if (inserted) it->second.price = price;
    return it->second;
  }

  [[nodiscard]] static bool marketable(const Order &taker, Price resting) noexcept {
    if (taker.type == core::OrderType::MARKET) return true;
    return taker.side == Side::BUY ? taker.price >= resting : taker.price <= resting;
  }

  // ---------------------------------------------------------- validation --
  [[nodiscard]] std::optional<ReasonCode> validate(const InboundOrder &in,
                                                   bool check_duplicate) const {
    using core::OrderType; using core::TimeInForce;
    if (in.qty == 0) return ReasonCode::ZERO_QUANTITY;
    if (check_duplicate && orders_.contains(in.order_id)) return ReasonCode::DUPLICATE_ORDER_ID;
    if (in.type == OrderType::LIMIT && in.price <= 0) return ReasonCode::INVALID_PRICE;
    if (in.type == OrderType::MARKET) {
      if (in.tif == TimeInForce::POST_ONLY) return ReasonCode::INVALID_TIF;
      if (opposite_empty(in.side)) return ReasonCode::BOOK_EMPTY;
    }
    if (in.tif == TimeInForce::POST_ONLY && crosses(in.side, in.price))
      return ReasonCode::POST_ONLY_WOULD_CROSS;
    if (in.tif == TimeInForce::FOK && liquidity(in) < in.qty)
      return ReasonCode::FOK_INSUFFICIENT_LIQUIDITY;
    return std::nullopt;
  }

  [[nodiscard]] bool opposite_empty(Side side) const noexcept {
    return side == Side::BUY ? asks_.empty() : bids_.empty();
  }

  [[nodiscard]] bool crosses(Side side, Price price) const noexcept {
    if (side == Side::BUY) return !asks_.empty() && asks_.begin()->first <= price;
    return !bids_.empty() && bids_.begin()->first >= price;
  }

  // How much could this order fill right now? (used by Fill-Or-Kill)
  [[nodiscard]] Quantity liquidity(const InboundOrder &in) const {
    std::uint64_t total = 0;
    auto scan = [&](const auto &levels) {
      for (const auto &[price, level] : levels) {
        if (in.type == core::OrderType::LIMIT &&
            !(in.side == Side::BUY ? price <= in.price : price >= in.price)) break;
        total += level.total_qty;
        if (total >= in.qty) break;
      }
    };
    if (in.side == Side::BUY) scan(asks_); else scan(bids_);
    return static_cast<Quantity>(std::min<std::uint64_t>(total, std::numeric_limits<Quantity>::max()));
  }

  Order *make_order(const InboundOrder &in) {
    Order *order = pool_.create();
    if (order == nullptr) return nullptr;
    order->id = in.order_id;
    order->price = in.type == core::OrderType::MARKET ? 0 : in.price;
    order->timestamp = in.timestamp;
    order->qty = in.qty;
    order->participant = in.participant_id;
    order->side = in.side;
    order->type = in.type;
    order->tif = in.tif;
    return order;
  }

  // Look up an order for CANCEL/MODIFY and check ownership (emits the reject).
  Order *find_owned(const InboundOrder &in) {
    const auto it = orders_.find(in.order_id);
    if (it == orders_.end()) { reject(in, ReasonCode::ORDER_NOT_FOUND); return nullptr; }
    if (it->second->participant != in.participant_id) { reject(in, ReasonCode::NOT_OWNER); return nullptr; }
    return it->second;
  }

  // -------------------------------------------------------------- events --
  [[nodiscard]] Event base(EventType type, Timestamp ts) {
    Event e{};
    e.type = type; e.sequence = ++sequence_; e.timestamp = ts; e.symbol = symbol_;
    return e;
  }
  void push(const Event &e) { out_->push_back(e); }

  void reject(const InboundOrder &in, ReasonCode reason) {
    Event e = base(EventType::REJECTED, in.timestamp);
    e.order_id = in.order_id; e.participant = in.participant_id; e.reason = reason;
    push(e);
  }
  void emit_accepted(const Order &o) {
    Event e = base(EventType::ACCEPTED, o.timestamp);
    e.order_id = o.id; e.participant = o.participant; e.side = o.side;
    e.price = o.price; e.qty = o.qty;
    push(e);
  }
  void emit_canceled(const Order &o, Quantity qty, ReasonCode reason, Timestamp ts) {
    Event e = base(EventType::CANCELED, ts);
    e.order_id = o.id; e.participant = o.participant; e.side = o.side;
    e.price = o.price; e.qty = qty; e.reason = reason;
    push(e);
  }
  void emit_trade(const Order &taker, const Order &maker, Quantity fill) {
    Event e = base(EventType::TRADE, taker.timestamp);
    e.order_id = taker.id; e.participant = taker.participant;
    e.counter_order_id = maker.id; e.counter_participant = maker.participant;
    e.side = taker.side; e.price = maker.price; e.qty = fill;
    e.remaining = taker.qty; e.counter_remaining = maker.qty;
    push(e);
  }
  void emit_level(Side side, Price price, Quantity total, Timestamp ts) {
    Event e = base(EventType::LEVEL_UPDATE, ts);
    e.side = side; e.price = price; e.qty = total;
    push(e);
  }

  Symbol symbol_;
  BidLevels bids_;
  AskLevels asks_;
  std::unordered_map<OrderId, Order *> orders_; // only RESTING orders live here
  core::MemoryPool<Order, Capacity> pool_;
  std::vector<Event> *out_{nullptr};
  SequenceNumber sequence_{0};
};

} // namespace exchange::matching
