#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "core/memory_pool.h"
#include "core/spsc_queue.h"
#include "matching/journal.h"

using namespace exchange;
using namespace exchange::core;
using namespace exchange::matching;

static int g_failed = 0;
#define CHECK(cond)                                                               \
  do {                                                                            \
    if (!(cond)) {                                                                \
      std::printf("  FAIL line %d: %s\n", __LINE__, #cond);                       \
      ++g_failed;                                                                 \
    }                                                                             \
  } while (0)

struct Tracked {
  std::uint64_t value{0};
  int *dtor_count{nullptr};
  Tracked(std::uint64_t v, int *dc) noexcept : value(v), dtor_count(dc) {}
  ~Tracked() {
    if (dtor_count) ++(*dtor_count);
  }
};

static void test_memory_pool() {
  std::puts("memory pool: exhaustion, reuse, destroy(nullptr), dtors");
  int dtors = 0;
  MemoryPool<Tracked, 4> pool;
  CHECK(pool.capacity() == 4);
  CHECK(pool.in_use() == 0);
  CHECK(pool.available() == 4);

  Tracked *ptrs[4]{};
  for (int i = 0; i < 4; ++i) {
    ptrs[i] = pool.create(static_cast<std::uint64_t>(i + 1), &dtors);
    CHECK(ptrs[i] != nullptr);
  }
  CHECK(pool.in_use() == 4);
  CHECK(pool.available() == 0);
  CHECK(pool.create(99ULL, &dtors) == nullptr);

  pool.destroy(nullptr); // safe no-op
  CHECK(pool.in_use() == 4);

  for (int i = 0; i < 4; ++i) {
    CHECK(ptrs[i]->value == static_cast<std::uint64_t>(i + 1));
    pool.destroy(ptrs[i]);
  }
  CHECK(dtors == 4);
  CHECK(pool.in_use() == 0);
  CHECK(pool.available() == 4);
}

static void test_spsc_single_thread() {
  std::puts("spsc queue: full/empty boundaries + wrap-around");
  SPSCQueue<std::uint64_t, 4> q;
  CHECK(q.empty());
  std::uint64_t out = 0;
  CHECK(!q.pop(out));

  for (std::uint64_t round = 0; round < 10; ++round) {
    for (std::uint64_t i = 0; i < 4; ++i) CHECK(q.push(round * 100 + i));
    CHECK(!q.push(9999)); // full
    for (std::uint64_t i = 0; i < 4; ++i) {
      CHECK(q.pop(out));
      CHECK(out == round * 100 + i);
    }
    CHECK(q.empty());
    CHECK(!q.pop(out));
  }
}

static void test_spsc_multithreaded_fifo() {
  std::puts("spsc queue: multi-threaded strict FIFO (1M items)");
  constexpr std::uint64_t kCount = 1'000'000;
  SPSCQueue<std::uint64_t, 1024> q;

  std::thread producer([&] {
    for (std::uint64_t i = 1; i <= kCount; ++i) {
      while (!q.push(i)) std::this_thread::yield();
    }
  });

  std::uint64_t expected = 1;
  bool in_order = true;
  while (expected <= kCount) {
    std::uint64_t v = 0;
    if (q.pop(v)) {
      if (v != expected) {
        in_order = false;
        break;
      }
      ++expected;
    } else {
      std::this_thread::yield();
    }
  }
  producer.join();
  CHECK(in_order);
  CHECK(expected == kCount + 1);
  CHECK(q.empty());
}

static void test_journal_roundtrip_and_corruption() {
  std::puts("journal: roundtrip, missing file, CRC corruption, truncation");
  const char *path = "minix_test_journal.bin";

  // Missing file check.
  auto missing = read_journal_checked("definitely_missing_journal_xyz.bin", [](const InboundOrder &) {});
  CHECK(!missing.ok && missing.error == JournalError::OPEN_FAILED);

  // Round-trip 3 records.
  {
    JournalWriter w(path);
    CHECK(w.ok());
    for (std::uint64_t i = 1; i <= 3; ++i) {
      InboundOrder o{};
      o.action = RequestAction::ADD;
      o.order_id = i;
      o.participant_id = static_cast<ParticipantId>(i + 10);
      o.price = static_cast<Price>(1000000 + i);
      o.qty = i * 5;
      o.timestamp = i * 100;
      CHECK(w.append(o));
    }
    CHECK(w.flush());
  }

  std::vector<InboundOrder> read_back;
  auto ok_res = read_journal_checked(path, [&](const InboundOrder &o) { read_back.push_back(o); });
  CHECK(ok_res.ok && ok_res.records_read == 3 && ok_res.error == JournalError::NONE);
  CHECK(read_back.size() == 3);
  CHECK(read_back[0].order_id == 1 && read_back[2].qty == 15);

  // Flip a byte inside the first record payload and confirm CRC catches it.
  {
    std::FILE *f = std::fopen(path, "r+b");
    CHECK(f != nullptr);
    if (f) {
      std::fseek(f, static_cast<long>(sizeof(JournalHeader) + 2), SEEK_SET);
      unsigned char b = 0;
      CHECK(std::fread(&b, 1, 1, f) == 1);
      b ^= 0xFFU;
      std::fseek(f, static_cast<long>(sizeof(JournalHeader) + 2), SEEK_SET);
      CHECK(std::fwrite(&b, 1, 1, f) == 1);
      std::fclose(f);
    }
  }
  auto corrupt = read_journal_checked(path, [](const InboundOrder &) {});
  CHECK(!corrupt.ok && corrupt.error == JournalError::CHECKSUM_MISMATCH);

  // Bad magic header detection.
  {
    std::FILE *f = std::fopen(path, "wb");
    const char garbage[16] = "NOT_A_JOURNAL!!";
    CHECK(std::fwrite(garbage, 1, sizeof(garbage), f) == sizeof(garbage));
    std::fclose(f);
  }
  auto bad_hdr = read_journal_checked(path, [](const InboundOrder &) {});
  CHECK(!bad_hdr.ok && bad_hdr.error == JournalError::BAD_HEADER);

  std::remove(path);
}

int main() {
  test_memory_pool();
  test_spsc_single_thread();
  test_spsc_multithreaded_fifo();
  test_journal_roundtrip_and_corruption();
  std::puts(g_failed ? "SOME TESTS FAILED" : "ALL TESTS PASSED");
  return g_failed ? 1 : 0;
}
