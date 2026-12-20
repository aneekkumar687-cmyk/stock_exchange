#pragma once
// Append-only binary journal with magic header, version check, record-size
// validation, and per-record IEEE CRC-32 checksum.
//
// Binary layout:
//   [JournalHeader: 16 bytes]
//   [InboundOrder][uint32_t crc32]  (repeated)
//
// Note: Records are stored in host endianness and exact sizeof(InboundOrder),
// so a journal written on one architecture/ABI is intended to be replayed on
// the same build.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include "matching/request.h"

namespace exchange::matching {

inline constexpr std::array<char, 8> JOURNAL_MAGIC{'M', 'N', 'X', 'J', 'R', 'N', 'L', '1'};
inline constexpr std::uint32_t JOURNAL_VERSION = 1;

struct JournalHeader {
  std::array<char, 8> magic{JOURNAL_MAGIC};
  std::uint32_t version{JOURNAL_VERSION};
  std::uint32_t record_size{static_cast<std::uint32_t>(sizeof(InboundOrder))};
};
static_assert(sizeof(JournalHeader) == 16);

namespace detail {

constexpr std::array<std::uint32_t, 256> make_crc32_table() noexcept {
  std::array<std::uint32_t, 256> table{};
  for (std::uint32_t i = 0; i < 256; ++i) {
    std::uint32_t c = i;
    for (int k = 0; k < 8; ++k) {
      c = (c & 1U) ? (0xEDB88320U ^ (c >> 1U)) : (c >> 1U);
    }
    table[i] = c;
  }
  return table;
}

inline constexpr auto CRC32_TABLE = make_crc32_table();

inline std::uint32_t crc32_bytes(const void *data, std::size_t len) noexcept {
  const auto *bytes = static_cast<const std::uint8_t *>(data);
  std::uint32_t crc = 0xFFFFFFFFU;
  for (std::size_t i = 0; i < len; ++i) {
    crc = CRC32_TABLE[(crc ^ bytes[i]) & 0xFFU] ^ (crc >> 8U);
  }
  return crc ^ 0xFFFFFFFFU;
}

} // namespace detail

enum class JournalError : std::uint8_t {
  NONE = 0,
  OPEN_FAILED,
  BAD_HEADER,
  BAD_VERSION,
  RECORD_SIZE_MISMATCH,
  TRUNCATED_RECORD,
  CHECKSUM_MISMATCH,
};

struct JournalReadResult {
  bool ok{false};
  std::uint64_t records_read{0};
  JournalError error{JournalError::NONE};
};

class JournalWriter {
public:
  explicit JournalWriter(const char *path) : file_(std::fopen(path, "wb")) {
    if (!file_) {
      return;
    }
    const JournalHeader hdr{};
    if (std::fwrite(&hdr, sizeof(hdr), 1, file_) != 1) {
      std::fclose(file_);
      file_ = nullptr;
    }
  }

  ~JournalWriter() {
    if (file_) {
      std::fflush(file_);
      std::fclose(file_);
    }
  }

  JournalWriter(const JournalWriter &) = delete;
  JournalWriter &operator=(const JournalWriter &) = delete;

  [[nodiscard]] bool ok() const noexcept { return file_ != nullptr; }

  // Returns false on I/O failure or if the writer failed to open.
  bool append(const InboundOrder &order) noexcept {
    if (!file_) {
      return false;
    }
    const std::uint32_t crc = detail::crc32_bytes(&order, sizeof(order));
    return std::fwrite(&order, sizeof(order), 1, file_) == 1 &&
           std::fwrite(&crc, sizeof(crc), 1, file_) == 1;
  }

  bool flush() noexcept {
    if (!file_) {
      return false;
    }
    return std::fflush(file_) == 0;
  }

private:
  std::FILE *file_{nullptr};
};

// Detailed reader that validates header, version, record size, and CRC-32.
template <typename Fn>
[[nodiscard]] JournalReadResult read_journal_checked(const char *path, Fn &&fn) {
  std::FILE *file = std::fopen(path, "rb");
  if (!file) {
    return {false, 0, JournalError::OPEN_FAILED};
  }

  JournalHeader hdr{};
  if (std::fread(&hdr, sizeof(hdr), 1, file) != 1 || hdr.magic != JOURNAL_MAGIC) {
    std::fclose(file);
    return {false, 0, JournalError::BAD_HEADER};
  }
  if (hdr.version != JOURNAL_VERSION) {
    std::fclose(file);
    return {false, 0, JournalError::BAD_VERSION};
  }
  if (hdr.record_size != sizeof(InboundOrder)) {
    std::fclose(file);
    return {false, 0, JournalError::RECORD_SIZE_MISMATCH};
  }

  std::uint64_t count = 0;
  InboundOrder order{};
  std::uint32_t stored_crc = 0;

  while (true) {
    const std::size_t got_order = std::fread(&order, sizeof(order), 1, file);
    if (got_order == 0) {
      if (std::feof(file)) {
        std::fclose(file);
        return {true, count, JournalError::NONE};
      }
      std::fclose(file);
      return {false, count, JournalError::TRUNCATED_RECORD};
    }

    if (std::fread(&stored_crc, sizeof(stored_crc), 1, file) != 1) {
      std::fclose(file);
      return {false, count, JournalError::TRUNCATED_RECORD};
    }

    const std::uint32_t computed_crc = detail::crc32_bytes(&order, sizeof(order));
    if (computed_crc != stored_crc) {
      std::fclose(file);
      return {false, count, JournalError::CHECKSUM_MISMATCH};
    }

    fn(order);
    ++count;
  }
}

// Backward-compatible helper matching the original read_journal signature.
// Returns true only if the file opened, had a valid header, and every record
// passed CRC-32 validation.
template <typename Fn> bool read_journal(const char *path, Fn &&fn) {
  return read_journal_checked(path, std::forward<Fn>(fn)).ok;
}

} // namespace exchange::matching
