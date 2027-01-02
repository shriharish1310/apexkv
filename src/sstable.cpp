#include "sstable.h"

#include <algorithm>

#include "bloom.h"
#include "coding.h"
#include "crc32c.h"

namespace apexkv::internal {
namespace {

constexpr uint64_t kMagic = 0x3154535356585041u;  // "APXVSST1"
constexpr size_t kFooterBytes = 5 * 8 + 4 + 8;
constexpr size_t kBlockTrailerBytes = 4;

}  // namespace

Status SSTableBuilder::Add(std::string_view key, const Entry& entry) {
  if (key_hashes_.empty()) {
    PutString(&index_, key);
  } else if (key <= last_key_) {
    return Status::InvalidArgument("SSTable keys must be added in increasing order");
  }
  PutString(&block_, key);
  PutU64(&block_, entry.sequence);
  PutU8(&block_, static_cast<uint8_t>(entry.type));
  PutString(&block_, entry.value);
  last_key_ = key;
  key_hashes_.push_back(BloomHash(key));
  return block_.size() >= block_bytes_ ? FlushBlock() : Status::Ok();
}

Status SSTableBuilder::Finish() {
  if (key_hashes_.empty()) return Status::InvalidArgument("an SSTable cannot be empty");
  if (!block_.empty()) {
    if (Status s = FlushBlock(); !s.ok()) return s;
  }
  uint64_t filter_offset, filter_size, index_offset, index_size;
  std::string filter = BuildBloomFilter(key_hashes_, bloom_bits_per_key_);
  if (Status s = WriteBlock(&filter, &filter_offset, &filter_size); !s.ok()) return s;
  if (Status s = WriteBlock(&index_, &index_offset, &index_size); !s.ok()) return s;

  std::string footer;
  PutU64(&footer, filter_offset);
  PutU64(&footer, filter_size);
  PutU64(&footer, index_offset);
  PutU64(&footer, index_size);
  PutU64(&footer, key_hashes_.size());
  PutU32(&footer, Crc32c(footer));
  PutU64(&footer, kMagic);
  return file_->Append(footer);
}

Status SSTableBuilder::FlushBlock() {
  uint64_t offset, size;
  if (Status s = WriteBlock(&block_, &offset, &size); !s.ok()) return s;
  PutString(&index_, last_key_);
  PutU64(&index_, offset);
  PutU64(&index_, size);
  block_.clear();
  return Status::Ok();
}

Status SSTableBuilder::WriteBlock(std::string* block, uint64_t* offset, uint64_t* size) {
  PutU32(block, Crc32c(*block));
  *offset = file_->size();
  *size = block->size();
  return file_->Append(*block);
}

Status SSTable::Open(const fs::path& path, std::unique_ptr<SSTable>* out) {
  std::unique_ptr<SSTable> table(new SSTable());
  table->path_ = path;
  if (Status s = RandomAccessFile::Open(path, &table->file_); !s.ok()) return s;
  if (Status s = table->Load(); !s.ok()) return s;
  *out = std::move(table);
  return Status::Ok();
}

Status SSTable::Load() {
  if (file_->size() < kFooterBytes) return Damaged("file is too short");
  std::string footer;
  if (Status s = file_->Read(file_->size() - kFooterBytes, kFooterBytes, &footer); !s.ok()) {
    return s;
  }
  Decoder in(footer);
  uint64_t filter_offset = 0, filter_size = 0, index_offset = 0, index_size = 0, magic = 0;
  uint32_t crc = 0;
  in.GetU64(&filter_offset);
  in.GetU64(&filter_size);
  in.GetU64(&index_offset);
  in.GetU64(&index_size);
  in.GetU64(&entry_count_);
  in.GetU32(&crc);
  in.GetU64(&magic);
  if (magic != kMagic) return Damaged("bad magic number");
  if (Crc32c(std::string_view(footer).substr(0, 5 * 8)) != crc) return Damaged("bad footer");

  if (Status s = ReadBlock(filter_offset, filter_size, &filter_); !s.ok()) return s;
  std::string index;
  if (Status s = ReadBlock(index_offset, index_size, &index); !s.ok()) return s;

  Decoder blocks(index);
  std::string_view key;
  if (!blocks.GetString(&key)) return Damaged("bad index");
  smallest_key_ = key;
  while (!blocks.empty()) {
    BlockHandle handle{};
    if (!blocks.GetString(&key) || !blocks.GetU64(&handle.offset) ||
        !blocks.GetU64(&handle.size)) {
      return Damaged("bad index");
    }
    handle.last_key = key;
    index_.push_back(std::move(handle));
  }
  return index_.empty() ? Damaged("empty index") : Status::Ok();
}

Status SSTable::Get(std::string_view key, Entry* entry) const {
  if (key < smallest_key_ || key > largest_key()) return Status::NotFound();
  if (!BloomMayContain(filter_, key)) return Status::NotFound();

  Iterator it(this);
  it.Seek(key);
  if (!it.status().ok()) return it.status();
  if (!it.Valid() || it.key() != key) return Status::NotFound();
  entry->sequence = it.sequence();
  entry->type = it.type();
  entry->value = it.value();
  return Status::Ok();
}

// Returns the block's contents with the checksum verified and removed.
Status SSTable::ReadBlock(uint64_t offset, uint64_t size, std::string* out) const {
  if (size < kBlockTrailerBytes || size > file_->size() || offset > file_->size() - size) {
    return Damaged("block is out of range");
  }
  if (Status s = file_->Read(offset, static_cast<size_t>(size), out); !s.ok()) return s;
  const size_t content_bytes = out->size() - kBlockTrailerBytes;
  uint32_t crc = 0;
  Decoder(std::string_view(*out).substr(content_bytes)).GetU32(&crc);
  out->resize(content_bytes);
  return Crc32c(*out) == crc ? Status::Ok() : Damaged("bad block checksum");
}

Status SSTable::Damaged(const char* what) const {
  return Status::Corruption(path_.string() + ": " + what);
}

void SSTable::Iterator::SeekToFirst() { StartAtBlock(0); }

void SSTable::Iterator::Seek(std::string_view target) {
  // The first block whose last key is >= target holds the entry, if there is one.
  const auto& index = table_->index_;
  auto handle = std::lower_bound(
      index.begin(), index.end(), target,
      [](const BlockHandle& h, std::string_view k) { return h.last_key < k; });
  StartAtBlock(static_cast<size_t>(handle - index.begin()));
  while (valid_ && key_ < target) Next();
}

void SSTable::Iterator::Next() {
  if (rest_.empty()) {
    if (next_block_ == table_->index_.size()) return Stop(Status::Ok());
    const BlockHandle& handle = table_->index_[next_block_++];
    if (Status s = table_->ReadBlock(handle.offset, handle.size, &block_); !s.ok()) {
      return Stop(std::move(s));
    }
    rest_ = Decoder(block_);
  }
  uint8_t type;
  if (!rest_.GetString(&key_) || !rest_.GetU64(&sequence_) || !rest_.GetU8(&type) ||
      !rest_.GetString(&value_)) {
    return Stop(table_->Damaged("bad entry"));
  }
  type_ = static_cast<EntryType>(type);
  valid_ = true;
}

void SSTable::Iterator::StartAtBlock(size_t block) {
  next_block_ = block;
  rest_ = Decoder(std::string_view());
  status_ = Status::Ok();
  Next();
}

void SSTable::Iterator::Stop(Status status) {
  valid_ = false;
  status_ = std::move(status);
}

}  // namespace apexkv::internal
