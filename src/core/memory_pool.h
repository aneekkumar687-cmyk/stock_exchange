#pragma once
// Fixed-capacity object pool. No heap allocation on the hot path: free slots
// form an intrusive singly-linked list (each free slot stores the next pointer
// in its own storage). All pages are eagerly faulted and linked in the
// constructor so first-order latency does not pay page-fault stalls.

#include <cassert>
#include <cstddef>
#include <memory>
#include <new>
#include <utility>

namespace exchange::core {

template <typename T, std::size_t N> class MemoryPool {
  static_assert(N > 0, "capacity must be positive");
  static_assert(sizeof(T) >= sizeof(void *), "slot must fit a free-list pointer");
  static_assert(alignof(T) <= alignof(std::max_align_t) || alignof(T) >= 64,
                "over-aligned types above max_align_t must be at least 64-byte aligned");

  // One cache line per slot prevents false sharing if pointers are ever inspected
  // across threads and keeps hot fields cleanly aligned.
  struct alignas(alignof(T) > 64 ? alignof(T) : 64) Slot {
    std::byte raw[sizeof(T)];
  };
  struct FreeNode {
    FreeNode *next;
  };

public:
  // Eagerly allocates and links all N slots so pages are faulted up front
  // rather than on the hot path.
  MemoryPool() : slots_(new Slot[N]) {
    for (std::size_t i = N; i-- > 0;) {
      head_ = ::new (static_cast<void *>(&slots_[i])) FreeNode{head_};
    }
  }

  MemoryPool(const MemoryPool &) = delete;
  MemoryPool &operator=(const MemoryPool &) = delete;
  MemoryPool(MemoryPool &&) = delete;
  MemoryPool &operator=(MemoryPool &&) = delete;

  // Returns nullptr when the pool is exhausted (caller must handle it).
  template <typename... Args> [[nodiscard]] T *create(Args &&...args) noexcept(
      noexcept(T(std::forward<Args>(args)...))) {
    if (head_ == nullptr) [[unlikely]] {
      return nullptr;
    }
    FreeNode *node = head_;
    head_ = node->next;
    ++in_use_;
    return ::new (static_cast<void *>(node)) T(std::forward<Args>(args)...);
  }

  void destroy(T *object) noexcept {
    if (object == nullptr) [[unlikely]] {
      return;
    }
    assert(owns(object) && "pointer does not belong to this pool");
    object->~T();
    head_ = ::new (static_cast<void *>(object)) FreeNode{head_};
    --in_use_;
  }

  [[nodiscard]] std::size_t in_use() const noexcept { return in_use_; }
  [[nodiscard]] std::size_t available() const noexcept { return N - in_use_; }
  [[nodiscard]] static constexpr std::size_t capacity() noexcept { return N; }

private:
  [[nodiscard]] bool owns(const T *object) const noexcept {
    const auto *p = reinterpret_cast<const std::byte *>(object);
    const auto *base = reinterpret_cast<const std::byte *>(slots_.get());
    const std::size_t offset = static_cast<std::size_t>(p - base);
    return p >= base && p < base + N * sizeof(Slot) && (offset % sizeof(Slot) == 0);
  }

  std::unique_ptr<Slot[]> slots_;
  FreeNode *head_{nullptr};
  std::size_t in_use_{0};
};

} // namespace exchange::core
