// In-process benchmarks (no network, no threads in the engine test):
//  1. matching engine latency per request (p50/p99/p99.9) + throughput
//  2. SPSC queue throughput between two threads
// usage: bench [num_orders]
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include <vector>

#include "core/clock.h"
#include "core/spsc_queue.h"
#include "matching/matching_engine.h"

using namespace exchange;

static void bench_engine(std::size_t n) {
  const core::Symbol symbols[] = {core::make_symbol("BENCH")};
  matching::MatchingEngine<(1U << 20)> engine(symbols);
  std::mt19937_64 rng(12345);
  core::LogicalClock clock;
  std::vector<core::OrderId> live;
  live.reserve(1U << 20);
  std::vector<std::uint32_t> lat;
  lat.reserve(n);
  const core::Price mid = core::to_price(100.0), tick = core::to_price(0.01);
  std::uint64_t trades = 0, rejects = 0;
  core::OrderId next_id = 1;

  const auto t0 = core::now_ns();
  for (std::size_t i = 0; i < n; ++i) {
    matching::InboundOrder o{};
    o.symbol = symbols[0]; o.participant_id = 1; o.timestamp = clock.next();
    const auto dice = rng() % 100;
    if (dice < 25 && !live.empty()) { // cancel a random older order
      const auto idx = rng() % live.size();
      o.action = matching::RequestAction::CANCEL;
      o.order_id = live[idx];
      live[idx] = live.back(); live.pop_back();
    } else {
      o.action = matching::RequestAction::ADD;
      o.order_id = next_id++;
      o.side = (rng() & 1) ? core::Side::BUY : core::Side::SELL;
      o.qty = 1 + static_cast<core::Quantity>(rng() % 100);
      if (dice < 33) { o.type = core::OrderType::MARKET; o.tif = core::TimeInForce::IOC; }
      else {
        const auto d = static_cast<core::Price>(rng() % 50) * tick;
        o.price = o.side == core::Side::BUY ? mid - d + 5 * tick : mid + d - 5 * tick;
        live.push_back(o.order_id);
      }
    }
    const auto a = core::now_ns();
    const auto events = engine.process(o);
    const auto b = core::now_ns();
    lat.push_back(static_cast<std::uint32_t>(b - a));
    for (const auto &e : events) {
      trades += e.type == matching::EventType::TRADE;
      rejects += e.type == matching::EventType::REJECTED;
    }
  }
  const auto total_ns = core::now_ns() - t0;
  std::sort(lat.begin(), lat.end());
  auto pct = [&](double p) { return lat[static_cast<std::size_t>(p * (lat.size() - 1))]; };
  std::printf("== matching engine, %zu requests ==\n", n);
  std::printf("throughput : %.2f M req/s   (trades=%llu, rejects=%llu)\n", n / (total_ns / 1e3),
              (unsigned long long)trades, (unsigned long long)rejects);
  std::printf("latency ns : p50=%u p90=%u p99=%u p99.9=%u max=%u\n", pct(0.5), pct(0.9), pct(0.99), pct(0.999), lat.back());
  std::printf("(each sample includes ~20-30 ns of clock-read overhead)\n\n");
}

static void bench_spsc(std::uint64_t n) {
  auto queue = std::make_unique<core::SPSCQueue<std::uint64_t, 1U << 16>>();
  const auto t0 = core::now_ns();
  std::thread producer([&] { for (std::uint64_t i = 0; i < n; ++i) while (!queue->push(i)) {} });
  std::uint64_t expect = 0, v = 0;
  bool ordered = true;
  while (expect < n) { if (queue->pop(v)) { ordered &= (v == expect); ++expect; } }
  producer.join();
  const auto ns = core::now_ns() - t0;
  std::printf("== SPSC queue, %llu items, 2 threads ==\n", (unsigned long long)n);
  std::printf("throughput : %.1f M msg/s   in-order: %s\n", n / (ns / 1e3), ordered ? "yes" : "NO");
}

int main(int argc, char **argv) {
  const std::size_t n = argc > 1 ? static_cast<std::size_t>(std::atoll(argv[1])) : 2'000'000;
  bench_engine(n);
  bench_spsc(20'000'000);
  return 0;
}
