#pragma once

// Sorted string table: an immutable file of entries in key order.
//
//   data block 0 .. data block N-1
//   filter block   Bloom filter over every key
//   index block    smallest key, then the last key and location of each block
//   footer         location of the filter and index, entry count, magic
//
// Every block ends in a CRC-32C of its contents, checked on every read.

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "apexkv/status.h"
#include "entry.h"
#include "file.h"

namespace apexkv::internal {

class SSTableBuilder {
 public:
  SSTableBuilder(WritableFile* file, size_t block_bytes, int bloom_bits_per_key)
      : file_(file), block_bytes_(block_bytes), bloom_bits_per_key_(bloom_bits_per_key) {}

  // Keys must be added in strictly increasing order.
  Status Add(std::string_view key, const Entry& entry);
  // Writes everything after the data blocks. Does not sync the file.
  Status Finish();

 private:
  Status FlushBlock();
  Status WriteBlock(std::string* block, uint64_t* offset, uint64_t* size);

  WritableFile* file_;
  size_t block_bytes_;
  int bloom_bits_per_key_;
  std::string block_;
  std::string index_;
  std::string last_key_;
  std::vector<uint64_t> key_hashes_;
};

class SSTable {
 public:
  static Status Open(const fs::path& path, std::unique_ptr<SSTable>* out);

  // Returns NotFound if this table has no entry for the key. A tombstone is an
  // entry. Safe to call from many threads.
  Status Get(std::string_view key, Entry* entry) const;

  uint64_t entry_count() const { return entry_count_; }
  uint64_t file_bytes() const { return file_->size(); }
  const std::string& smallest_key() const { return smallest_key_; }
  const std::string& largest_key() const { return index_.back().last_key; }

 private:
  struct BlockHandle {
    std::string last_key;
    uint64_t offset;
    uint64_t size;
  };

  SSTable() = default;
  Status Load();
  Status ReadBlock(uint64_t offset, uint64_t size, std::string* out) const;
  Status Damaged(const char* what) const;

  fs::path path_;
  std::unique_ptr<RandomAccessFile> file_;
  std::vector<BlockHandle> index_;
  std::string filter_;
  std::string smallest_key_;
  uint64_t entry_count_ = 0;
};

}  // namespace apexkv::internal
