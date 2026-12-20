#pragma once
// lock-free single-producer / single-consumer ring buffer.
//
// two tricks make it fast:
//  1. head and tail live on different cache lines (no false sharing).
//  2. each side keeps a *cached copy* of the other side's index and only
//     re-reads the real atomic when the queue looks full/empty.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>

namespace exchange::core {

template <typename T, std::size_t N> class SPSCQueue {
  static_assert(N > 1 && (N & (N - 1)) == 0, "capacity must be a power of two");
  static_assert(std::is_trivially_copyable_v<T>, "payload must be trivially copyable");
  static constexpr std::size_t MASK = N - 1;
  static constexpr std::size_t LINE = 128; // covers 64B x86 and 128B Apple lines

public:
  SPSCQueue() : buffer_(new T[N]()) {}

  // producer thread only.
  bool push(const T &value) noexcept {
    const std::uint64_t tail = tail_.load(std::memory_order_relaxed);
    if (tail - head_cache_ == N) {
      head_cache_ = head_.load(std::memory_order_acquire);
      if (tail - head_cache_ == N) return false; // really full
    }
    buffer_[tail & MASK] = value;
    tail_.store(tail + 1, std::memory_order_release);
    return true;
  }

  // consumer thread only.
  bool pop(T &value) noexcept {
    const std::uint64_t head = head_.load(std::memory_order_relaxed);
    if (head == tail_cache_) {
      tail_cache_ = tail_.load(std::memory_order_acquire);
      if (head == tail_cache_) return false; // really empty
    }
    value = buffer_[head & MASK];
    head_.store(head + 1, std::memory_order_release);
    return true;
  }

  [[nodiscard]] bool empty() const noexcept {
    return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire);
  }

private:
  std::unique_ptr<T[]> buffer_;
  // producer-owned line
  alignas(LINE) std::atomic<std::uint64_t> tail_{0};
  std::uint64_t head_cache_{0};
  // consumer-owned line
  alignas(LINE) std::atomic<std::uint64_t> head_{0};
  std::uint64_t tail_cache_{0};
};

} // namespace exchange::core

