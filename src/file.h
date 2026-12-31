#pragma once

// The only code that talks to the operating system's file API.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#include "apexkv/status.h"

namespace apexkv::internal {

namespace fs = std::filesystem;

class WritableFile {
 public:
  // Creates the file, or empties it if it exists.
  static Status Create(const fs::path& path, std::unique_ptr<WritableFile>* out);
  // Opens an existing file, cuts it to `size` bytes and appends from there.
  static Status OpenAt(const fs::path& path, uint64_t size, std::unique_ptr<WritableFile>* out);
  ~WritableFile();
  WritableFile(const WritableFile&) = delete;
  WritableFile& operator=(const WritableFile&) = delete;

  Status Append(std::string_view data);
  // Returns once the data is on stable storage.
  Status Sync();
  Status Close();
  uint64_t size() const { return size_; }

 private:
  WritableFile(int fd, fs::path path, uint64_t size)
      : fd_(fd), path_(std::move(path)), size_(size) {}

  int fd_;
  fs::path path_;
  uint64_t size_;
};

class RandomAccessFile {
 public:
  static Status Open(const fs::path& path, std::unique_ptr<RandomAccessFile>* out);
  ~RandomAccessFile();
  RandomAccessFile(const RandomAccessFile&) = delete;
  RandomAccessFile& operator=(const RandomAccessFile&) = delete;

  // Reads exactly n bytes, or fails. Safe to call from many threads.
  Status Read(uint64_t offset, size_t n, std::string* out) const;
  uint64_t size() const { return size_; }

 private:
  RandomAccessFile(int fd, fs::path path, uint64_t size)
      : fd_(fd), path_(std::move(path)), size_(size) {}

  int fd_;
  fs::path path_;
  uint64_t size_;
};

// Held for as long as a DB is open, to keep other DBs out of the directory.
// The OS drops it if the process dies.
class FileLock {
 public:
  static Status Acquire(const fs::path& path, std::unique_ptr<FileLock>* out);
  ~FileLock();
  FileLock(const FileLock&) = delete;
  FileLock& operator=(const FileLock&) = delete;

 private:
  explicit FileLock(intptr_t handle) : handle_(handle) {}
  intptr_t handle_;
};

Status ReadFile(const fs::path& path, std::string* out);
// Replaces `to` atomically if it exists.
Status RenameFile(const fs::path& from, const fs::path& to);
Status RemoveFile(const fs::path& path);
// Makes creations, renames and removals inside `dir` durable.
Status SyncDir(const fs::path& dir);

}  // namespace apexkv::internal
