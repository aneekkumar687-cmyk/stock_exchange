#pragma once
#include <chrono>
#include "core/types.h"

namespace exchange::core {

// Deterministic clock: the matching engine NEVER reads wall-clock time. The
// gateway stamps every request with this counter, so replaying a journal gives
// bit-identical results.
class LogicalClock {
public:
  [[nodiscard]] Timestamp next() noexcept { return ++current_; }
  [[nodiscard]] Timestamp current() const noexcept { return current_; }
  void reset() noexcept { current_ = 0; }

private:
  Timestamp current_{0};
};

// Real time, only for measuring things (benchmarks, heartbeats).
[[nodiscard]] inline Timestamp now_ns() noexcept {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<Timestamp>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

} // namespace exchange::core
