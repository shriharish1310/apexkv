#pragma once

// Write-ahead log. Each record is
//
//   [payload length u32][payload CRC u32][header CRC u32][payload]
//
// The header has its own CRC so that a damaged length can be told apart from a
// record that was cut short.

#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>

#include "apexkv/status.h"
#include "file.h"

namespace apexkv::internal {

constexpr size_t kWalHeaderBytes = 12;

class WalWriter {
 public:
  explicit WalWriter(std::unique_ptr<WritableFile> file) : file_(std::move(file)) {}

  Status Append(std::string_view payload, bool sync);
  Status Sync() { return file_->Sync(); }

 private:
  std::unique_ptr<WritableFile> file_;
};

// Calls `apply` for each intact record in order and sets *valid_bytes to the
// length of the intact prefix.
//
// A crash can only cut short the end of the log, so a bad final record is
// treated as a write that never completed, and dropped. A bad record with more
// data after it means the file was damaged: that is reported as corruption
// rather than silently losing the records behind it.
Status ReplayWal(const fs::path& path, const std::function<Status(std::string_view)>& apply,
                 uint64_t* valid_bytes);

}  // namespace apexkv::internal
