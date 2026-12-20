// Interactive terminal: live order book (built from LEVEL updates), trade tape,
// and your own order reports. Commands (price in dollars):
//   b 150.25 10      limit buy        s 150.30 5     limit sell
//   mb 10            market buy       ms 10          market sell
//   c <id>           cancel your order id             q  quit
// usage: trader_terminal [SYMBOL] [port]
#include <cstdlib>
#include <deque>
#include <functional>
#include <map>
#include <string>

#include "client_common.h"

using namespace exchange;
namespace proto = client::proto;

static const char *reason_text(unsigned r) {
  static const char *names[] = {"none", "zero qty", "bad price", "bad tif", "bad side", "bad type",
      "duplicate id", "order not found", "not owner", "unknown symbol", "book empty",
      "FOK: not enough liquidity", "post-only would cross", "invalid modify", "pool exhausted",
      "queue full", "IOC remainder", "replaced"};
  return r < sizeof(names) / sizeof(names[0]) ? names[r] : "?";
}

int main(int argc, char **argv) {
  const char *symbol = argc > 1 ? argv[1] : "AAPL";
  const auto port = static_cast<std::uint16_t>(argc > 2 ? std::atoi(argv[2]) : 9000);

  client::Client c;
  if (!c.connect_to("127.0.0.1", port)) { std::perror("connect"); return 1; }

  std::map<core::Price, std::uint32_t, std::greater<core::Price>> bids;
  std::map<core::Price, std::uint32_t> asks;
  std::deque<std::string> tape, log;
  auto remember = [](std::deque<std::string> &d, std::string s) { d.push_back(std::move(s)); if (d.size() > 8) d.pop_front(); };
  bool dirty = true;
  const std::string sym(symbol);

  auto on_msg = [&](std::uint8_t type, const std::uint8_t *msg) {
    char line[160];
    if (type == proto::MSG_MD_LEVEL) {
      const auto m = proto::decode<proto::MdLevelMsg>(msg);
      if (sym != std::string(m.symbol, strnlen(m.symbol, 8))) return;
      auto upd = [&](auto &book) { if (m.quantity == 0) book.erase(m.price); else book[m.price] = m.quantity; };
      if (m.side == proto::SIDE_BUY) upd(bids); else upd(asks);
    } else if (type == proto::MSG_MD_TRADE) {
      const auto m = proto::decode<proto::MdTradeMsg>(msg);
      if (sym != std::string(m.symbol, strnlen(m.symbol, 8))) return;
      std::snprintf(line, sizeof(line), "%s %5u @ %.2f", m.taker_side == proto::SIDE_BUY ? "BUY " : "SELL", m.quantity, core::to_double(m.price));
      remember(tape, line);
    } else if (type == proto::MSG_EXEC_REPORT) {
      const auto r = proto::decode<proto::ExecReportMsg>(msg);
      static const char *names[] = {"", "ACK", "REJECT", "CANCELED", "REDUCED", "FILL"};
      std::snprintf(line, sizeof(line), "#%u %s qty=%u rem=%u px=%.2f%s%s", r.client_order_id,
                    names[r.exec_type < 6 ? r.exec_type : 0], r.quantity, r.remaining, core::to_double(r.price),
                    r.reason ? " reason: " : "", r.reason ? reason_text(r.reason) : "");
      remember(log, line);
    }
    dirty = true;
  };

  auto render = [&] {
    std::printf("\033[2J\033[H=== %s ===   (b/s price qty | mb/ms qty | c id | q)\n\n", symbol);
    std::printf("  %-10s %8s\n", "ASK", "QTY");
    int n = 0; std::deque<std::pair<core::Price, std::uint32_t>> top;
    for (auto &[p, q] : asks) { if (n++ == 5) break; top.push_front({p, q}); }
    for (auto &[p, q] : top) std::printf("  \033[31m%-10.2f %8u\033[0m\n", core::to_double(p), q);
    std::printf("  ----------------------\n");
    n = 0;
    for (auto &[p, q] : bids) { if (n++ == 5) break; std::printf("  \033[32m%-10.2f %8u\033[0m\n", core::to_double(p), q); }
    std::printf("  %-10s %8s\n\n  -- tape --\n", "BID", "QTY");
    for (auto &t : tape) std::printf("  %s\n", t.c_str());
    std::printf("\n  -- my orders --\n");
    for (auto &l : log) std::printf("  %s\n", l.c_str());
    std::printf("\n> "); std::fflush(stdout);
  };

  bool stdin_open = true;
  for (;;) {
    if (!c.poll_messages(50, on_msg)) { std::puts("\nserver closed connection"); break; }
    if (dirty) { render(); dirty = false; }

    pollfd in{0, POLLIN, 0};
    if (stdin_open && ::poll(&in, 1, 0) > 0 && (in.revents & (POLLIN | POLLHUP))) {
      char buf[128];
      if (!std::fgets(buf, sizeof(buf), stdin)) { stdin_open = false; continue; }
      char cmd[8] = {}; double price = 0; unsigned qty = 0;
      if (std::sscanf(buf, "%7s", cmd) != 1) continue;
      const std::string k(cmd);
      if (k == "q") break;
      else if (k == "b" || k == "s") {
        if (std::sscanf(buf, "%*s %lf %u", &price, &qty) == 2) c.new_order(symbol, k == "b", false, proto::TIF_GTC, core::to_price(price), qty);
      } else if (k == "mb" || k == "ms") {
        if (std::sscanf(buf, "%*s %u", &qty) == 1) c.new_order(symbol, k == "mb", true, proto::TIF_IOC, 0, qty);
      } else if (k == "c") {
        if (std::sscanf(buf, "%*s %u", &qty) == 1) c.cancel(symbol, qty);
      }
    }
  }
  return 0;
}
