#include <cstdio>
#include <cstddef>
#include <vector>
#include "matching/matching_engine.h"

using namespace exchange;
using namespace exchange::matching;
using core::Side;
using core::OrderType;
using core::TimeInForce;

static int g_failed = 0;
#define CHECK(cond)                                                               \
  do {                                                                            \
    if (!(cond)) {                                                                \
      std::printf("  FAIL line %d: %s\n", __LINE__, #cond);                       \
      ++g_failed;                                                                 \
    }                                                                             \
  } while (0)

using Engine = MatchingEngine<1024>;
static const core::Symbol SYM = core::make_symbol("TEST");
static core::Timestamp g_ts = 0;
static core::Price P(double v) { return core::to_price(v); }

static InboundOrder add(core::OrderId id, core::ParticipantId who, Side side, double price,
                        core::Quantity qty, OrderType type = OrderType::LIMIT,
                        TimeInForce tif = TimeInForce::GTC) {
  InboundOrder o{};
  o.action = RequestAction::ADD;
  o.symbol = SYM;
  o.order_id = id;
  o.participant_id = who;
  o.side = side;
  o.type = type;
  o.tif = tif;
  o.price = P(price);
  o.qty = qty;
  o.timestamp = ++g_ts;
  return o;
}

static InboundOrder cancel(core::OrderId id, core::ParticipantId who) {
  InboundOrder o{};
  o.action = RequestAction::CANCEL;
  o.symbol = SYM;
  o.order_id = id;
  o.participant_id = who;
  o.timestamp = ++g_ts;
  return o;
}

static InboundOrder modify(core::OrderId id, core::ParticipantId who, double price,
                           core::Quantity qty) {
  InboundOrder o{};
  o.action = RequestAction::MODIFY;
  o.symbol = SYM;
  o.order_id = id;
  o.participant_id = who;
  o.price = P(price);
  o.qty = qty;
  o.timestamp = ++g_ts;
  return o;
}

struct Result {
  std::vector<Event> events;
};

template <std::size_t Cap> static Result run(MatchingEngine<Cap> &e, const InboundOrder &o) {
  auto s = e.process(o);
  return {std::vector<Event>(s.begin(), s.end())};
}

static int count(const Result &r, EventType t) {
  int n = 0;
  for (auto &e : r.events) n += (e.type == t);
  return n;
}

static const Event *first(const Result &r, EventType t) {
  for (auto &e : r.events) {
    if (e.type == t) return &e;
  }
  return nullptr;
}

static ReasonCode reason_of(const Result &r) {
  auto *e = first(r, EventType::REJECTED);
  return e ? e->reason : ReasonCode::NONE;
}

static void test_basic_cross() {
  std::puts("basic cross + partial fill");
  core::Symbol arr[] = {SYM};
  Engine eng(arr);
  run(eng, add(1, 1, Side::SELL, 100.0, 10));
  auto r = run(eng, add(2, 2, Side::BUY, 100.0, 4));
  CHECK(count(r, EventType::TRADE) == 1);
  CHECK(first(r, EventType::TRADE)->qty == 4);
  CHECK(first(r, EventType::TRADE)->counter_remaining == 6);
  CHECK(eng.book(SYM)->qty_at(Side::SELL, P(100)) == 6);
  CHECK(!eng.book(SYM)->best_bid().has_value());
}

static void test_price_time_priority() {
  std::puts("price-time priority");
  core::Symbol arr[] = {SYM};
  Engine eng(arr);
  run(eng, add(1, 1, Side::SELL, 100.0, 5)); // A, first in queue
  run(eng, add(2, 2, Side::SELL, 100.0, 5)); // B, second
  run(eng, add(3, 3, Side::SELL, 99.0, 5));  // C, better price
  auto r = run(eng, add(4, 4, Side::BUY, 100.0, 12));
  std::vector<core::OrderId> makers;
  for (auto &ev : r.events) {
    if (ev.type == EventType::TRADE) makers.push_back(ev.counter_order_id);
  }
  CHECK(makers.size() == 3);
  CHECK(makers[0] == 3 && makers[1] == 1 && makers[2] == 2); // C, then A, then B
  CHECK(first(r, EventType::TRADE)->price == P(99));
}

static void test_price_improvement() {
  std::puts("trade happens at the maker's price");
  core::Symbol arr[] = {SYM};
  Engine eng(arr);
  run(eng, add(1, 1, Side::SELL, 100.0, 5));
  auto r = run(eng, add(2, 2, Side::BUY, 105.0, 5));
  CHECK(first(r, EventType::TRADE)->price == P(100));
}

static void test_ioc_and_market() {
  std::puts("IOC / market leftovers are cancelled");
  core::Symbol arr[] = {SYM};
  Engine eng(arr);
  run(eng, add(1, 1, Side::SELL, 100.0, 5));
  auto r = run(eng, add(2, 2, Side::BUY, 100.0, 8, OrderType::LIMIT, TimeInForce::IOC));
  CHECK(count(r, EventType::TRADE) == 1);
  CHECK(first(r, EventType::CANCELED)->qty == 3);
  CHECK(eng.book(SYM)->resting_orders() == 0);
  auto empty = run(eng, add(3, 2, Side::BUY, 0, 5, OrderType::MARKET, TimeInForce::IOC));
  CHECK(reason_of(empty) == ReasonCode::BOOK_EMPTY);
}

static void test_fok() {
  std::puts("fill-or-kill");
  core::Symbol arr[] = {SYM};
  Engine eng(arr);
  run(eng, add(1, 1, Side::SELL, 100.0, 5));
  auto bad = run(eng, add(2, 2, Side::BUY, 100.0, 8, OrderType::LIMIT, TimeInForce::FOK));
  CHECK(reason_of(bad) == ReasonCode::FOK_INSUFFICIENT_LIQUIDITY);
  CHECK(count(bad, EventType::TRADE) == 0);
  CHECK(eng.book(SYM)->qty_at(Side::SELL, P(100)) == 5); // untouched
  auto ok = run(eng, add(3, 2, Side::BUY, 100.0, 5, OrderType::LIMIT, TimeInForce::FOK));
  CHECK(count(ok, EventType::TRADE) == 1);
}

static void test_post_only() {
  std::puts("post-only");
  core::Symbol arr[] = {SYM};
  Engine eng(arr);
  run(eng, add(1, 1, Side::SELL, 100.0, 5));
  auto bad = run(eng, add(2, 2, Side::BUY, 100.0, 5, OrderType::LIMIT, TimeInForce::POST_ONLY));
  CHECK(reason_of(bad) == ReasonCode::POST_ONLY_WOULD_CROSS);
  auto ok = run(eng, add(3, 2, Side::BUY, 99.0, 5, OrderType::LIMIT, TimeInForce::POST_ONLY));
  CHECK(count(ok, EventType::ACCEPTED) == 1 && eng.book(SYM)->best_bid() == P(99));
}

static void test_cancel() {
  std::puts("cancel");
  core::Symbol arr[] = {SYM};
  Engine eng(arr);
  run(eng, add(1, 1, Side::BUY, 100.0, 5));
  CHECK(reason_of(run(eng, cancel(1, 2))) == ReasonCode::NOT_OWNER);
  CHECK(reason_of(run(eng, cancel(99, 1))) == ReasonCode::ORDER_NOT_FOUND);
  auto r = run(eng, cancel(1, 1));
  CHECK(first(r, EventType::CANCELED)->qty == 5);
  CHECK(!eng.book(SYM)->best_bid().has_value()); // empty level was erased
  CHECK(reason_of(run(eng, cancel(1, 1))) == ReasonCode::ORDER_NOT_FOUND);
}

static void test_modify() {
  std::puts("modify keeps/loses priority");
  core::Symbol arr[] = {SYM};
  Engine eng(arr);
  run(eng, add(1, 1, Side::SELL, 100.0, 10));
  run(eng, add(2, 2, Side::SELL, 100.0, 10));
  auto red = run(eng, modify(1, 1, 100.0, 6)); // reduce: keeps spot
  CHECK(count(red, EventType::REDUCED) == 1);
  auto r1 = run(eng, add(3, 3, Side::BUY, 100.0, 1));
  CHECK(first(r1, EventType::TRADE)->counter_order_id == 1);
  run(eng, modify(1, 1, 100.0, 20)); // increase: goes to back
  auto r2 = run(eng, add(4, 4, Side::BUY, 100.0, 1));
  CHECK(first(r2, EventType::TRADE)->counter_order_id == 2);
  auto bad = run(eng, modify(2, 2, 100.0, 0));
  CHECK(reason_of(bad) == ReasonCode::ZERO_QUANTITY);
}

static void test_validation_and_symbols() {
  std::puts("validation");
  core::Symbol arr[] = {SYM};
  Engine eng(arr);
  CHECK(reason_of(run(eng, add(1, 1, Side::BUY, 100.0, 0))) == ReasonCode::ZERO_QUANTITY);
  run(eng, add(2, 1, Side::BUY, 100.0, 5));
  CHECK(reason_of(run(eng, add(2, 1, Side::BUY, 100.0, 5))) == ReasonCode::DUPLICATE_ORDER_ID);
  InboundOrder o = add(3, 1, Side::BUY, 100.0, 5);
  o.symbol = core::make_symbol("NOPE");
  CHECK(reason_of(run(eng, o)) == ReasonCode::UNKNOWN_SYMBOL);
}

static void test_pool_reuse() {
  std::puts("pool slots are recycled");
  core::Symbol arr[] = {SYM};
  Engine eng(arr);
  for (core::OrderId i = 1; i <= 5000; ++i) { // capacity is only 1024
    run(eng, add(i, 1, Side::SELL, 100.0, 1));
    run(eng, add(i + 100000, 2, Side::BUY, 100.0, 1));
  }
  CHECK(eng.book(SYM)->resting_orders() == 0);
}

static void test_pool_exhausted() {
  std::puts("pool exhaustion rejects cleanly");
  core::Symbol arr[] = {SYM};
  MatchingEngine<4> small(arr);
  for (core::OrderId i = 1; i <= 4; ++i) {
    auto r = run(small, add(i, 1, Side::BUY, 100.0 - static_cast<double>(i), 1));
    CHECK(count(r, EventType::ACCEPTED) == 1);
  }
  auto overflow = run(small, add(5, 1, Side::BUY, 90.0, 1));
  CHECK(reason_of(overflow) == ReasonCode::POOL_EXHAUSTED);
  CHECK(small.book(SYM)->resting_orders() == 4);
}

static void test_replay_determinism() {
  std::puts("replay produces identical event checksum");
  core::Symbol arr[] = {SYM};
  const std::vector<InboundOrder> flow = {
      add(1, 1, Side::SELL, 100.0, 10),
      add(2, 2, Side::SELL, 101.0, 5),
      add(3, 3, Side::BUY, 100.5, 4),
      modify(1, 1, 100.0, 3),
      add(4, 4, Side::BUY, 101.0, 10),
      cancel(2, 2),
  };

  Engine e1(arr);
  Engine e2(arr);
  std::uint64_t h1 = HASH_SEED;
  std::uint64_t h2 = HASH_SEED;
  for (const auto &o : flow) {
    for (const auto &ev : e1.process(o)) fold_event(h1, ev);
    for (const auto &ev : e2.process(o)) fold_event(h2, ev);
  }
  CHECK(h1 == h2);
  CHECK(h1 != HASH_SEED);
}

int main() {
  test_basic_cross();
  test_price_time_priority();
  test_price_improvement();
  test_ioc_and_market();
  test_fok();
  test_post_only();
  test_cancel();
  test_modify();
  test_validation_and_symbols();
  test_pool_reuse();
  test_pool_exhausted();
  test_replay_determinism();
  std::puts(g_failed ? "SOME TESTS FAILED" : "ALL TESTS PASSED");
  return g_failed ? 1 : 0;
}
