#pragma once
#include <cstdio>
#include "matching/request.h"

namespace exchange::matching {

class JournalWriter {
public:
  explicit JournalWriter(const char *path) : file_(std::fopen(path, "wb")) {}
  ~JournalWriter() { if (file_) std::fclose(file_); }
  JournalWriter(const JournalWriter &) = delete;
  JournalWriter &operator=(const JournalWriter &) = delete;

  [[nodiscard]] bool ok() const noexcept { return file_ != nullptr; }
  void append(const InboundOrder &order) noexcept {
    if (file_) std::fwrite(&order, sizeof(order), 1, file_); // buffered by libc
  }

private:
  std::FILE *file_;
};

// Calls fn(order) for each record. Returns false if the file can't be opened.
template <typename Fn> bool read_journal(const char *path, Fn &&fn) {
  std::FILE *file = std::fopen(path, "rb");
  if (!file) return false;
  InboundOrder order;
  while (std::fread(&order, sizeof(order), 1, file) == 1) fn(order);
  std::fclose(file);
  return true;
}

} // namespace exchange::matching
