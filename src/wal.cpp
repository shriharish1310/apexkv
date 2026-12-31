#include "wal.h"

#include <string>

#include "coding.h"
#include "crc32c.h"

namespace apexkv::internal {

Status WalWriter::Append(std::string_view payload, bool sync) {
  std::string record;
  record.reserve(kWalHeaderBytes + payload.size());
  PutU32(&record, static_cast<uint32_t>(payload.size()));
  PutU32(&record, Crc32c(payload));
  PutU32(&record, Crc32c(record));
  record.append(payload);
  if (Status s = file_->Append(record); !s.ok()) return s;
  return sync ? file_->Sync() : Status::Ok();
}

Status ReplayWal(const fs::path& path, const std::function<Status(std::string_view)>& apply,
                 uint64_t* valid_bytes) {
  *valid_bytes = 0;
  std::string data;
  if (Status s = ReadFile(path, &data); !s.ok()) return s;

  std::string_view rest = data;
  auto damaged = [&](const char* what) {
    return Status::Corruption(path.string() + ": " + what + " at offset " +
                              std::to_string(data.size() - rest.size()));
  };

  while (rest.size() >= kWalHeaderBytes) {
    Decoder header(rest.substr(0, kWalHeaderBytes));
    uint32_t length = 0, payload_crc = 0, header_crc = 0;
    header.GetU32(&length);
    header.GetU32(&payload_crc);
    header.GetU32(&header_crc);

    if (Crc32c(rest.substr(0, kWalHeaderBytes - 4)) != header_crc) {
      // After a power failure a file can have grown without its data arriving,
      // which leaves zeros at the end.
      if (rest.find_first_not_of('\0') == std::string_view::npos) break;
      return damaged("bad record header");
    }
    if (rest.size() - kWalHeaderBytes < length) break;  // cut short
    std::string_view payload = rest.substr(kWalHeaderBytes, length);
    if (Crc32c(payload) != payload_crc) {
      if (rest.size() == kWalHeaderBytes + length) break;  // last record, incomplete
      return damaged("bad record payload");
    }
    if (Status s = apply(payload); !s.ok()) return s;
    rest.remove_prefix(kWalHeaderBytes + length);
  }
  *valid_bytes = data.size() - rest.size();
  return Status::Ok();
}

}  // namespace apexkv::internal
