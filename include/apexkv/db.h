#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "apexkv/status.h"

namespace apexkv {

struct Options {
  // The memtable is written out as an SSTable once it holds about this much.
  size_t memtable_bytes = 4 * 1024 * 1024;
  // Target size of an SSTable data block, the unit of disk reads.
  size_t block_bytes = 4096;
  // Bloom filter size. 10 bits per key gives roughly a 1% false-positive rate.
  int bloom_bits_per_key = 10;
  bool create_if_missing = true;

  // Called at named steps of the write and flush paths so that tests can
  // capture the on-disk state a crash at that step would leave behind.
  std::function<void(std::string_view)> crash_point_for_testing;
};

struct WriteOptions {
  // true: the write has been fsynced when the call returns.
  // false: it survives a process crash, but not necessarily a power failure.
  bool sync = true;
};

// A group of updates that is applied atomically: after a crash, either all of
// them are visible or none are. Later operations win over earlier ones.
class WriteBatch {
 public:
  struct Op {
    bool is_delete;
    std::string key;
    std::string value;
  };

  void Put(std::string_view key, std::string_view value) {
    ops_.push_back({false, std::string(key), std::string(value)});
  }
  void Delete(std::string_view key) { ops_.push_back({true, std::string(key), {}}); }
  void Clear() { ops_.clear(); }
  size_t Count() const { return ops_.size(); }
  const std::vector<Op>& ops() const { return ops_; }

 private:
  std::vector<Op> ops_;
};

struct Stats {
  uint64_t last_sequence = 0;
  size_t memtable_entries = 0;
  size_t memtable_bytes = 0;
  size_t sstables = 0;
  uint64_t sstable_bytes = 0;
};

// An embedded, ordered key-value store. Safe to use from many threads; one
// directory can be open in only one DB at a time.
class DB {
 public:
  static Status Open(const std::filesystem::path& dir, const Options& options,
                     std::unique_ptr<DB>* db);
  ~DB();
  DB(const DB&) = delete;
  DB& operator=(const DB&) = delete;

  Status Put(std::string_view key, std::string_view value, WriteOptions options = {});
  Status Delete(std::string_view key, WriteOptions options = {});
  Status Write(const WriteBatch& batch, WriteOptions options = {});

  // Returns NotFound if the key is absent or deleted.
  Status Get(std::string_view key, std::string* value) const;

  // Writes the memtable to an SSTable now. Does nothing if it is empty.
  Status Flush();

  Stats GetStats() const;

 private:
  class Impl;
  explicit DB(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace apexkv
