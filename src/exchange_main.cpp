// Server: main thread = gateway (network), second thread = matching engine.
// Ctrl-C prints a checksum of every event produced; `replay` must reproduce it.
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "gateway/gateway.h"
#include "matching/journal.h"
#include "matching/matching_engine.h"

using namespace exchange;

static std::atomic<bool> g_stop{false};
static void on_signal(int) { g_stop.store(true); }

struct EngineStats { std::uint64_t requests{0}, events{0}, hash{matching::HASH_SEED}; };

static void engine_loop(gateway::InboundQueue &in, gateway::OutboundQueue &out,
                        matching::JournalWriter &journal, const std::atomic<bool> &stop,
                        EngineStats &stats) {
  const core::Symbol symbols[] = {core::make_symbol("AAPL"), core::make_symbol("TSLA"),
                                  core::make_symbol("GOOG"), core::make_symbol("MSFT")};
  matching::MatchingEngine<> engine(symbols);

  matching::InboundOrder order;
  for (;;) {
    if (!in.pop(order)) {
      if (stop.load(std::memory_order_acquire) && in.empty()) break;
      std::this_thread::yield();
      continue;
    }
    journal.append(order); // write-ahead: log first, then act
    ++stats.requests;
    for (const matching::Event &e : engine.process(order)) {
      matching::fold_event(stats.hash, e);
      ++stats.events;
      while (!out.push(e) && !stop.load(std::memory_order_acquire)) std::this_thread::yield();
    }
  }
}

int main(int argc, char **argv) {
  const auto port = static_cast<std::uint16_t>(argc > 1 ? std::atoi(argv[1]) : 9000);
  const char *journal_path = argc > 2 ? argv[2] : "journal.bin";

  gateway::InboundQueue inbound;
  gateway::OutboundQueue outbound;
  gateway::Gateway gateway(inbound, outbound);
  matching::JournalWriter journal(journal_path);
  if (!journal.ok()) { std::fprintf(stderr, "cannot open journal %s\n", journal_path); return 1; }
  if (!gateway.start(port)) { std::perror("gateway.start"); return 1; }

  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);

  std::atomic<bool> engine_stop{false};
  EngineStats stats;
  std::thread engine([&] { engine_loop(inbound, outbound, journal, engine_stop, stats); });

  std::printf("exchange listening on 127.0.0.1:%u  (symbols: AAPL TSLA GOOG MSFT)\n", gateway.port());
  gateway.run(g_stop);

  engine_stop.store(true, std::memory_order_release);
  engine.join();
  std::printf("\nshutdown: %llu requests -> %llu events, checksum %016llx\n",
              static_cast<unsigned long long>(stats.requests),
              static_cast<unsigned long long>(stats.events),
              static_cast<unsigned long long>(stats.hash));
  return 0;
}
