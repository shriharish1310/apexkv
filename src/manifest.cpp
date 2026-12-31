#include "manifest.h"

#include <string>

#include "coding.h"
#include "crc32c.h"

namespace apexkv::internal {
namespace {

constexpr uint64_t kMagic = 0x3146494e414d5041u;  // "APMANIF1"

}  // namespace

Status ReadManifest(const fs::path& dir, Manifest* manifest) {
  const fs::path path = dir / "MANIFEST";
  std::string data;
  if (Status s = ReadFile(path, &data); !s.ok()) return s;
  const Status damaged = Status::Corruption(path.string() + " is damaged");
  if (data.size() < 4) return damaged;

  const std::string_view body = std::string_view(data).substr(0, data.size() - 4);
  uint32_t crc = 0;
  Decoder(std::string_view(data).substr(body.size())).GetU32(&crc);
  if (Crc32c(body) != crc) return damaged;

  Decoder in(body);
  uint64_t magic, count;
  if (!in.GetU64(&magic) || magic != kMagic || !in.GetU64(&manifest->next_file_number) ||
      !in.GetU64(&manifest->wal_number) || !in.GetU64(&manifest->flushed_sequence) ||
      !in.GetU64(&count) || in.remaining() / 8 != count) {
    return damaged;
  }
  manifest->sstables.resize(static_cast<size_t>(count));
  for (uint64_t& number : manifest->sstables) in.GetU64(&number);
  return Status::Ok();
}

Status WriteManifest(const fs::path& dir, const Manifest& manifest) {
  std::string data;
  PutU64(&data, kMagic);
  PutU64(&data, manifest.next_file_number);
  PutU64(&data, manifest.wal_number);
  PutU64(&data, manifest.flushed_sequence);
  PutU64(&data, manifest.sstables.size());
  for (uint64_t number : manifest.sstables) PutU64(&data, number);
  PutU32(&data, Crc32c(data));

  const fs::path tmp = dir / "MANIFEST.tmp";
  std::unique_ptr<WritableFile> file;
  if (Status s = WritableFile::Create(tmp, &file); !s.ok()) return s;
  if (Status s = file->Append(data); !s.ok()) return s;
  if (Status s = file->Sync(); !s.ok()) return s;
  if (Status s = file->Close(); !s.ok()) return s;
  if (Status s = RenameFile(tmp, dir / "MANIFEST"); !s.ok()) return s;
  return SyncDir(dir);
}

}  // namespace apexkv::internal
