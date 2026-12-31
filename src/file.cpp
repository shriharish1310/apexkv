#include "file.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <system_error>

#include <fcntl.h>
#include <sys/stat.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h defines these as macros, which would rename our functions.
#undef ReadFile
#undef CreateFile
#include <io.h>
#else
#include <sys/file.h>
#include <unistd.h>
#endif

namespace apexkv::internal {
namespace {

Status ErrnoError(const char* op, const fs::path& path) {
  return Status::IoError(std::string(op) + " " + path.string() + ": " + std::strerror(errno));
}

// Thin wrappers so that the classes below read the same on both platforms.
#ifdef _WIN32

int OpenFd(const fs::path& path, int flags) {
  return ::_wopen(path.c_str(), flags | _O_BINARY | _O_NOINHERIT, _S_IREAD | _S_IWRITE);
}
int CloseFd(int fd) { return ::_close(fd); }
int SyncFd(int fd) { return ::_commit(fd); }
int64_t WriteFd(int fd, const char* data, size_t n) {
  return ::_write(fd, data, static_cast<unsigned>(n));
}
bool TruncateFd(int fd, uint64_t size) {
  return ::_chsize_s(fd, static_cast<int64_t>(size)) == 0 &&
         ::_lseeki64(fd, 0, SEEK_END) == static_cast<int64_t>(size);
}
int64_t SizeOfFd(int fd) { return ::_filelengthi64(fd); }
int64_t PreadFd(int fd, char* buf, size_t n, uint64_t offset) {
  OVERLAPPED at{};
  at.Offset = static_cast<DWORD>(offset);
  at.OffsetHigh = static_cast<DWORD>(offset >> 32);
  DWORD got = 0;
  auto handle = reinterpret_cast<HANDLE>(::_get_osfhandle(fd));
  if (!::ReadFile(handle, buf, static_cast<DWORD>(n), &got, &at)) {
    if (::GetLastError() == ERROR_HANDLE_EOF) return 0;
    errno = EIO;
    return -1;
  }
  return got;
}

#else

int OpenFd(const fs::path& path, int flags) {
  return ::open(path.c_str(), flags | O_CLOEXEC, 0644);
}
int CloseFd(int fd) { return ::close(fd); }
int SyncFd(int fd) { return ::fsync(fd); }
int64_t WriteFd(int fd, const char* data, size_t n) { return ::write(fd, data, n); }
bool TruncateFd(int fd, uint64_t size) {
  return ::ftruncate(fd, static_cast<off_t>(size)) == 0 &&
         ::lseek(fd, 0, SEEK_END) == static_cast<off_t>(size);
}
int64_t SizeOfFd(int fd) {
  struct stat st;
  return ::fstat(fd, &st) == 0 ? static_cast<int64_t>(st.st_size) : -1;
}
int64_t PreadFd(int fd, char* buf, size_t n, uint64_t offset) {
  return ::pread(fd, buf, n, static_cast<off_t>(offset));
}

#endif

constexpr size_t kMaxIoChunk = size_t{1} << 30;

}  // namespace

Status WritableFile::Create(const fs::path& path, std::unique_ptr<WritableFile>* out) {
  int fd = OpenFd(path, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0) return ErrnoError("create", path);
  out->reset(new WritableFile(fd, path, 0));
  return Status::Ok();
}

Status WritableFile::OpenAt(const fs::path& path, uint64_t size,
                            std::unique_ptr<WritableFile>* out) {
  int fd = OpenFd(path, O_WRONLY);
  if (fd < 0) return ErrnoError("open", path);
  std::unique_ptr<WritableFile> file(new WritableFile(fd, path, size));
  if (!TruncateFd(fd, size)) return ErrnoError("truncate", path);
  *out = std::move(file);
  return Status::Ok();
}

WritableFile::~WritableFile() {
  if (fd_ >= 0) CloseFd(fd_);
}

Status WritableFile::Append(std::string_view data) {
  while (!data.empty()) {
    int64_t n = WriteFd(fd_, data.data(), std::min(data.size(), kMaxIoChunk));
    if (n < 0) {
      if (errno == EINTR) continue;
      return ErrnoError("write", path_);
    }
    data.remove_prefix(static_cast<size_t>(n));
    size_ += static_cast<uint64_t>(n);
  }
  return Status::Ok();
}

Status WritableFile::Sync() {
  return SyncFd(fd_) == 0 ? Status::Ok() : ErrnoError("fsync", path_);
}

Status WritableFile::Close() {
  int fd = fd_;
  fd_ = -1;
  return CloseFd(fd) == 0 ? Status::Ok() : ErrnoError("close", path_);
}

Status RandomAccessFile::Open(const fs::path& path, std::unique_ptr<RandomAccessFile>* out) {
  int fd = OpenFd(path, O_RDONLY);
  if (fd < 0) return ErrnoError("open", path);
  int64_t size = SizeOfFd(fd);
  if (size < 0) {
    Status s = ErrnoError("stat", path);
    CloseFd(fd);
    return s;
  }
  out->reset(new RandomAccessFile(fd, path, static_cast<uint64_t>(size)));
  return Status::Ok();
}

RandomAccessFile::~RandomAccessFile() { CloseFd(fd_); }

Status RandomAccessFile::Read(uint64_t offset, size_t n, std::string* out) const {
  out->resize(n);
  size_t done = 0;
  while (done < n) {
    int64_t got =
        PreadFd(fd_, out->data() + done, std::min(n - done, kMaxIoChunk), offset + done);
    if (got < 0) {
      if (errno == EINTR) continue;
      return ErrnoError("read", path_);
    }
    if (got == 0) return Status::Corruption("unexpected end of file: " + path_.string());
    done += static_cast<size_t>(got);
  }
  return Status::Ok();
}

#ifdef _WIN32

Status FileLock::Acquire(const fs::path& path, std::unique_ptr<FileLock>* out) {
  // A share mode of 0 makes any second open fail until this handle is closed.
  HANDLE handle = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    return Status::IoError("database is already open, or cannot be locked: " + path.string());
  }
  out->reset(new FileLock(reinterpret_cast<intptr_t>(handle)));
  return Status::Ok();
}

FileLock::~FileLock() { ::CloseHandle(reinterpret_cast<HANDLE>(handle_)); }

// Windows has no way to fsync a directory; NTFS journals its metadata itself.
Status SyncDir(const fs::path&) { return Status::Ok(); }

#else

Status FileLock::Acquire(const fs::path& path, std::unique_ptr<FileLock>* out) {
  int fd = OpenFd(path, O_RDWR | O_CREAT);
  if (fd < 0) return ErrnoError("open", path);
  if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
    Status s = errno == EWOULDBLOCK
                   ? Status::IoError("database is already open: " + path.string())
                   : ErrnoError("lock", path);
    CloseFd(fd);
    return s;
  }
  out->reset(new FileLock(fd));
  return Status::Ok();
}

FileLock::~FileLock() { CloseFd(static_cast<int>(handle_)); }

Status SyncDir(const fs::path& dir) {
  int fd = OpenFd(dir, O_RDONLY | O_DIRECTORY);
  if (fd < 0) return ErrnoError("open directory", dir);
  Status s = SyncFd(fd) == 0 ? Status::Ok() : ErrnoError("fsync directory", dir);
  CloseFd(fd);
  return s;
}

#endif

Status ReadFile(const fs::path& path, std::string* out) {
  std::unique_ptr<RandomAccessFile> file;
  if (Status s = RandomAccessFile::Open(path, &file); !s.ok()) return s;
  return file->Read(0, static_cast<size_t>(file->size()), out);
}

Status RenameFile(const fs::path& from, const fs::path& to) {
  std::error_code ec;
  fs::rename(from, to, ec);
  if (ec) return Status::IoError("rename " + from.string() + ": " + ec.message());
  return Status::Ok();
}

Status RemoveFile(const fs::path& path) {
  std::error_code ec;
  fs::remove(path, ec);
  if (ec) return Status::IoError("remove " + path.string() + ": " + ec.message());
  return Status::Ok();
}

}  // namespace apexkv::internal
