// Market maker bot: keeps quotes on both sides of a drifting mid price and
// sometimes crosses the spread so the book actually trades.
// usage: liquidity_bot [SYMBOL] [mid_price] [seconds] [port]
#include <cstdlib>
#include <deque>
#include <random>
#include <thread>
#include <chrono>

#include "client_common.h"

using namespace exchange;

int main(int argc, char **argv) {
  const char *symbol = argc > 1 ? argv[1] : "AAPL";
  double mid_d = argc > 2 ? std::atof(argv[2]) : 150.0;
  const int seconds = argc > 3 ? std::atoi(argv[3]) : 0; // 0 = run forever
  const auto port = static_cast<std::uint16_t>(argc > 4 ? std::atoi(argv[4]) : 9000);

  client::Client c;
  if (!c.connect_to("127.0.0.1", port)) { std::perror("connect"); return 1; }

  std::mt19937 rng(std::random_device{}());
  const core::Price tick = core::to_price(0.01);
  core::Price mid = core::to_price(mid_d);
  std::deque<std::uint32_t> live;
  std::uint64_t sent = 0, fills = 0, rejects = 0;
  const auto start = std::chrono::steady_clock::now();
  auto last_print = start;

  auto on_msg = [&](std::uint8_t type, const std::uint8_t *msg) {
    if (type != client::proto::MSG_EXEC_REPORT) return;
    const auto r = client::proto::decode<client::proto::ExecReportMsg>(msg);
    if (r.exec_type == client::proto::EXEC_FILL) ++fills;
    if (r.exec_type == client::proto::EXEC_REJECT) ++rejects;
  };

  for (;;) {
    const auto now = std::chrono::steady_clock::now();
    if (seconds > 0 && now - start > std::chrono::seconds(seconds)) break;

    mid += (static_cast<int>(rng() % 3) - 1) * tick;              // random walk
    const core::Price offset = static_cast<core::Price>(1 + rng() % 4) * tick;
    live.push_back(c.new_order(symbol, true, false, client::proto::TIF_GTC, mid - offset, 1 + rng() % 20));
    live.push_back(c.new_order(symbol, false, false, client::proto::TIF_GTC, mid + offset, 1 + rng() % 20));
    sent += 2;
    if (rng() % 4 == 0) { // aggressive order -> creates trades
      c.new_order(symbol, rng() % 2, true, client::proto::TIF_IOC, 0, 1 + rng() % 10);
      ++sent;
    }
    while (live.size() > 40) { c.cancel(symbol, live.front()); live.pop_front(); ++sent; }

    if (!c.poll_messages(20, on_msg)) { std::puts("server closed connection"); break; }

    if (now - last_print > std::chrono::seconds(1)) {
      std::printf("bot: mid=%.2f sent=%llu fills=%llu rejects(cancel-of-filled etc.)=%llu\n",
                  core::to_double(mid), (unsigned long long)sent, (unsigned long long)fills,
                  (unsigned long long)rejects);
      last_print = now;
    }
  }
  std::printf("bot done: sent=%llu fills=%llu\n", (unsigned long long)sent, (unsigned long long)fills);
  return 0;
}
