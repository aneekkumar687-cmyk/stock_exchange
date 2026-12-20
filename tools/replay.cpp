// Re-runs a journal through a fresh engine and prints the same checksum the
// live server printed on shutdown. Same checksum == the engine is deterministic.
#include <cstdio>
#include "matching/journal.h"
#include "matching/matching_engine.h"

using namespace exchange;

int main(int argc, char **argv) {
  const char *path = argc > 1 ? argv[1] : "journal.bin";
  const core::Symbol symbols[] = {core::make_symbol("AAPL"), core::make_symbol("TSLA"),
                                  core::make_symbol("GOOG"), core::make_symbol("MSFT")};
  matching::MatchingEngine<> engine(symbols);
  std::uint64_t requests = 0, events = 0, hash = matching::HASH_SEED;

  const bool ok = matching::read_journal(path, [&](const matching::InboundOrder &order) {
    ++requests;
    for (const auto &e : engine.process(order)) { matching::fold_event(hash, e); ++events; }
  });
  if (!ok) { std::fprintf(stderr, "cannot open %s\n", path); return 1; }
  std::printf("replay:   %llu requests -> %llu events, checksum %016llx\n",
              static_cast<unsigned long long>(requests), static_cast<unsigned long long>(events),
              static_cast<unsigned long long>(hash));
  return 0;
}
