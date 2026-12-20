#pragma once
// fixed capacity object pool. no malloc on the hot path: free slots form an
// intrusive linked list (a free slot stores the "next" pointer inside itself).

#include <cassert>
#include <cstddef>
#include <memory>
#include <new>
#include <utility>

namespace exchange::core {

template <typename T, std::size_t N> class MemoryPool {
  static_assert(N > 0, "capacity must be positive");
  static_assert(sizeof(T) >= sizeof(void *), "slot must fit a free-list pointer");

  struct alignas(alignof(T) > 64 ? alignof(T) : 64) Slot {
    std::byte raw[sizeof(T)];
  };
  struct FreeNode {
    FreeNode *next;
  };

public:
  MemoryPool() : slots_(new Slot[N]) { // uninitialised: pages are touched lazily
    for (std::size_t i = N; i-- > 0;) {
      head_ = ::new (static_cast<void *>(&slots_[i])) FreeNode{head_};
    }
  }
  MemoryPool(const MemoryPool &) = delete;
  MemoryPool &operator=(const MemoryPool &) = delete;

  // returns nullptr when the pool is exhausted (caller must handle it).
  template <typename... Args> [[nodiscard]] T *create(Args &&...args) {
    if (head_ == nullptr) [[unlikely]] return nullptr;
    FreeNode *node = head_;
    head_ = node->next;
    ++in_use_;
    return ::new (static_cast<void *>(node)) T(std::forward<Args>(args)...);
  }

  void destroy(T *object) noexcept {
    if (object == nullptr) [[unlikely]] return;
    assert(owns(object) && "pointer does not belong to this pool");
    object->~T();
    head_ = ::new (static_cast<void *>(object)) FreeNode{head_};
    --in_use_;
  }

  [[nodiscard]] std::size_t in_use() const noexcept { return in_use_; }
  [[nodiscard]] static constexpr std::size_t capacity() noexcept { return N; }

private:
  [[nodiscard]] bool owns(const T *object) const noexcept {
    const auto *p = reinterpret_cast<const std::byte *>(object);
    const auto *base = reinterpret_cast<const std::byte *>(slots_.get());
    return p >= base && p < base + N * sizeof(Slot) &&
           static_cast<std::size_t>(p - base) % sizeof(Slot) == 0;
  }

  std::unique_ptr<Slot[]> slots_;
  FreeNode *head_{nullptr};
  std::size_t in_use_{0};
};

} // namespace exchange::core
