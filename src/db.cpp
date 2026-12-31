#include "apexkv/db.h"

#include <cstdio>
#include <mutex>
#include <shared_mutex>
#include <system_error>

#include "coding.h"
#include "fair_shared_mutex.h"
#include "file.h"
#include "manifest.h"
#include "memtable.h"
#include "sstable.h"
#include "wal.h"

namespace apexkv {

using namespace internal;

namespace {

constexpr size_t kMaxBatchBytes = 256 * 1024 * 1024;

fs::path NumberedFile(const fs::path& dir, uint64_t number, const char* extension) {
  char name[32];
  std::snprintf(name, sizeof(name), "%06llu", static_cast<unsigned long long>(number));
  return dir / (std::string(name) + extension);
}
fs::path WalPath(const fs::path& dir, uint64_t number) {
  return NumberedFile(dir, number, ".wal");
}
fs::path SstPath(const fs::path& dir, uint64_t number) {
  return NumberedFile(dir, number, ".sst");
}

// WAL payload: [first sequence u64][count u32] then per operation
// [type u8][key][value]. One record per batch is what makes a batch atomic.
std::string EncodeBatch(uint64_t first_sequence, const WriteBatch& batch) {
  std::string out;
  PutU64(&out, first_sequence);
  PutU32(&out, static_cast<uint32_t>(batch.Count()));
  for (const auto& op : batch.ops()) {
    PutU8(&out, static_cast<uint8_t>(op.is_delete ? EntryType::kTombstone : EntryType::kPut));
    PutString(&out, op.key);
    PutString(&out, op.value);
  }
  return out;
}

}  // namespace

class DB::Impl {
 public:
  Impl(fs::path dir, Options options) : dir_(std::move(dir)), options_(std::move(options)) {}

  ~Impl() {
    // Make writes that did not ask for a sync durable on a clean shutdown.
    if (wal_ && write_error_.ok()) (void)wal_->Sync();
  }

  Status Open() {
    std::error_code ec;
    if (!fs::exists(dir_, ec)) {
      if (!options_.create_if_missing) {
        return Status::InvalidArgument(dir_.string() + " does not exist");
      }
      fs::create_directories(dir_, ec);
      if (ec) return Status::IoError("create " + dir_.string() + ": " + ec.message());
      if (Status s = SyncDir(fs::absolute(dir_).parent_path()); !s.ok()) return s;
    }
    if (Status s = FileLock::Acquire(dir_ / "LOCK", &lock_); !s.ok()) return s;

    const bool exists = fs::exists(dir_ / "MANIFEST", ec);
    if (ec) return Status::IoError("stat MANIFEST: " + ec.message());
    if (Status s = exists ? ReadManifest(dir_, &manifest_) : CreateNew(); !s.ok()) return s;

    for (uint64_t number : manifest_.sstables) {
      std::unique_ptr<SSTable> table;
      if (Status s = SSTable::Open(SstPath(dir_, number), &table); !s.ok()) return s;
      sstables_.push_back(std::move(table));
    }
    if (Status s = RecoverWal(); !s.ok()) return s;
    return RemoveLeftovers();
  }

  Status Write(const WriteBatch& batch, WriteOptions options) {
    if (batch.Count() == 0) return Status::Ok();
    size_t bytes = 0;
    for (const auto& op : batch.ops()) {
      bytes += op.key.size() + op.value.size();
      if (bytes > kMaxBatchBytes) return Status::InvalidArgument("batch is too large");
    }

    std::unique_lock lock(mutex_);
    if (!write_error_.ok()) return write_error_;
    Status s = wal_->Append(EncodeBatch(last_sequence_ + 1, batch), options.sync);
    if (!s.ok()) return FailWrites(s);
    CrashPoint("wal-appended");
    for (const auto& op : batch.ops()) {
      memtable_.Add(op.key, {++last_sequence_,
                             op.is_delete ? EntryType::kTombstone : EntryType::kPut, op.value});
    }
    // This write is already safe in the WAL, so it succeeds even if the flush
    // does not. The error stops the next write.
    if (memtable_.bytes() >= options_.memtable_bytes) (void)FlushLocked();
    return Status::Ok();
  }

  Status Get(std::string_view key, std::string* value) const {
    std::shared_lock lock(mutex_);
    if (const Entry* entry = memtable_.Find(key)) {
      if (entry->type == EntryType::kTombstone) return Status::NotFound();
      *value = entry->value;
      return Status::Ok();
    }
    // Newest table first: the first entry found is the current one.
    for (auto it = sstables_.rbegin(); it != sstables_.rend(); ++it) {
      Entry entry;
      Status s = (*it)->Get(key, &entry);
      if (s.IsNotFound()) continue;
      if (!s.ok()) return s;
      if (entry.type == EntryType::kTombstone) return Status::NotFound();
      *value = std::move(entry.value);
      return Status::Ok();
    }
    return Status::NotFound();
  }

  Status Flush() {
    std::unique_lock lock(mutex_);
    if (!write_error_.ok()) return write_error_;
    return FlushLocked();
  }

  Stats GetStats() const {
    std::shared_lock lock(mutex_);
    Stats stats;
    stats.last_sequence = last_sequence_;
    stats.memtable_entries = memtable_.entries().size();
    stats.memtable_bytes = memtable_.bytes();
    stats.sstables = sstables_.size();
    for (const auto& table : sstables_) stats.sstable_bytes += table->file_bytes();
    return stats;
  }

 private:
  Status CreateNew() {
    // Data files without a manifest mean that the manifest was lost. Starting
    // fresh would delete them, so refuse.
    std::error_code ec;
    for (const auto& file : fs::directory_iterator(dir_, ec)) {
      const auto extension = file.path().extension();
      std::error_code size_error;
      if (extension == ".sst" ||
          (extension == ".wal" && fs::file_size(file.path(), size_error) > 0)) {
        return Status::Corruption(dir_.string() + " has data files but no MANIFEST");
      }
    }
    if (ec) return Status::IoError("list " + dir_.string() + ": " + ec.message());

    manifest_.wal_number = manifest_.next_file_number++;
    std::unique_ptr<WritableFile> wal;
    if (Status s = WritableFile::Create(WalPath(dir_, manifest_.wal_number), &wal); !s.ok()) {
      return s;
    }
    if (Status s = SyncDir(dir_); !s.ok()) return s;
    return WriteManifest(dir_, manifest_);
  }

  Status RecoverWal() {
    last_sequence_ = manifest_.flushed_sequence;
    const fs::path path = WalPath(dir_, manifest_.wal_number);
    uint64_t valid_bytes = 0;
    Status s = ReplayWal(
        path, [this](std::string_view payload) { return ApplyRecord(payload); }, &valid_bytes);
    if (!s.ok()) return s;
    // Cut off an incomplete last record so that new records follow intact ones.
    std::unique_ptr<WritableFile> file;
    if (s = WritableFile::OpenAt(path, valid_bytes, &file); !s.ok()) return s;
    wal_ = std::make_unique<WalWriter>(std::move(file));
    return wal_->Sync();
  }

  Status ApplyRecord(std::string_view payload) {
    const Status damaged = Status::Corruption("WAL record cannot be decoded");
    Decoder in(payload);
    uint64_t first_sequence;
    uint32_t count;
    if (!in.GetU64(&first_sequence) || !in.GetU32(&count)) return damaged;
    if (first_sequence != last_sequence_ + 1) {
      return Status::Corruption("WAL skips from sequence " + std::to_string(last_sequence_) +
                                " to " + std::to_string(first_sequence));
    }
    for (uint32_t i = 0; i < count; ++i) {
      uint8_t type;
      std::string_view key, value;
      if (!in.GetU8(&type) || !in.GetString(&key) || !in.GetString(&value)) return damaged;
      memtable_.Add(key,
                    {++last_sequence_, static_cast<EntryType>(type), std::string(value)});
    }
    return in.empty() ? Status::Ok() : damaged;
  }

  // Deletes files that a crash during a flush left behind. The manifest does
  // not list them, so nothing in them is needed.
  Status RemoveLeftovers() {
    std::vector<fs::path> leftovers;
    std::error_code ec;
    for (const auto& file : fs::directory_iterator(dir_, ec)) {
      const std::string name = file.path().filename().string();
      const auto extension = file.path().extension();
      bool live = true;
      if (extension == ".tmp") {
        live = false;
      } else if (extension == ".wal") {
        live = name == WalPath(dir_, manifest_.wal_number).filename().string();
      } else if (extension == ".sst") {
        live = false;
        for (uint64_t number : manifest_.sstables) {
          live = live || name == SstPath(dir_, number).filename().string();
        }
      }
      if (!live) leftovers.push_back(file.path());
    }
    if (ec) return Status::IoError("list " + dir_.string() + ": " + ec.message());
    for (const auto& path : leftovers) {
      if (Status s = RemoveFile(path); !s.ok()) return s;
    }
    return Status::Ok();
  }

  Status FlushLocked() {
    if (memtable_.empty()) return Status::Ok();
    Status s = DoFlush();
    return s.ok() ? s : FailWrites(s);
  }

  // Order matters. Until the manifest is replaced, a crash leaves the old
  // manifest pointing at the old WAL, which still has everything.
  Status DoFlush() {
    Manifest next = manifest_;
    const uint64_t sst_number = next.next_file_number++;
    next.wal_number = next.next_file_number++;
    next.flushed_sequence = last_sequence_;
    next.sstables.push_back(sst_number);

    const fs::path sst_path = SstPath(dir_, sst_number);
    std::unique_ptr<WritableFile> file;
    if (Status s = WritableFile::Create(sst_path, &file); !s.ok()) return s;
    SSTableBuilder builder(file.get(), options_.block_bytes, options_.bloom_bits_per_key);
    for (const auto& [key, entry] : memtable_.entries()) {
      if (Status s = builder.Add(key, entry); !s.ok()) return s;
    }
    if (Status s = builder.Finish(); !s.ok()) return s;
    if (Status s = file->Sync(); !s.ok()) return s;
    if (Status s = file->Close(); !s.ok()) return s;
    std::unique_ptr<SSTable> table;
    if (Status s = SSTable::Open(sst_path, &table); !s.ok()) return s;
    CrashPoint("sstable-written");

    std::unique_ptr<WritableFile> wal_file;
    if (Status s = WritableFile::Create(WalPath(dir_, next.wal_number), &wal_file); !s.ok()) {
      return s;
    }
    if (Status s = SyncDir(dir_); !s.ok()) return s;
    CrashPoint("new-wal-created");

    if (Status s = WriteManifest(dir_, next); !s.ok()) return s;
    CrashPoint("manifest-committed");

    const uint64_t old_wal = manifest_.wal_number;
    manifest_ = std::move(next);
    sstables_.push_back(std::move(table));
    memtable_.Clear();
    wal_ = std::make_unique<WalWriter>(std::move(wal_file));
    // If this fails, the next Open removes the file.
    (void)RemoveFile(WalPath(dir_, old_wal));
    CrashPoint("old-wal-removed");
    return Status::Ok();
  }

  // After a failed write or fsync the state of the file is unknown, and
  // retrying an fsync can report success for data that was lost. So stop
  // accepting writes; reopening recovers from what is really on disk.
  Status FailWrites(const Status& error) {
    write_error_ = Status::IoError("writes are disabled until reopen: " + error.ToString());
    return error;
  }

  void CrashPoint(std::string_view name) const {
    if (options_.crash_point_for_testing) options_.crash_point_for_testing(name);
  }

  const fs::path dir_;
  const Options options_;
  std::unique_ptr<FileLock> lock_;

  // Guards everything below. Readers share it; a write or flush excludes them.
  mutable FairSharedMutex mutex_;
  Manifest manifest_;
  std::vector<std::unique_ptr<SSTable>> sstables_;  // oldest first
  MemTable memtable_;
  std::unique_ptr<WalWriter> wal_;
  uint64_t last_sequence_ = 0;
  Status write_error_;
};

DB::DB(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
DB::~DB() = default;

Status DB::Open(const std::filesystem::path& dir, const Options& options,
                std::unique_ptr<DB>* db) {
  auto impl = std::make_unique<Impl>(dir, options);
  if (Status s = impl->Open(); !s.ok()) return s;
  db->reset(new DB(std::move(impl)));
  return Status::Ok();
}

Status DB::Put(std::string_view key, std::string_view value, WriteOptions options) {
  WriteBatch batch;
  batch.Put(key, value);
  return impl_->Write(batch, options);
}

Status DB::Delete(std::string_view key, WriteOptions options) {
  WriteBatch batch;
  batch.Delete(key);
  return impl_->Write(batch, options);
}

Status DB::Write(const WriteBatch& batch, WriteOptions options) {
  return impl_->Write(batch, options);
}

Status DB::Get(std::string_view key, std::string* value) const { return impl_->Get(key, value); }

Status DB::Flush() { return impl_->Flush(); }

Stats DB::GetStats() const { return impl_->GetStats(); }

}  // namespace apexkv
