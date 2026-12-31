#pragma once

#include <cstdint>
#include <vector>

#include "apexkv/status.h"
#include "file.h"

namespace apexkv::internal {

// Says which files make up the database. Replacing it is the single atomic
// step that commits a flush.
struct Manifest {
  uint64_t next_file_number = 1;
  uint64_t wal_number = 0;
  // Everything up to this sequence number is in the SSTables; the WAL starts
  // right after it.
  uint64_t flushed_sequence = 0;
  std::vector<uint64_t> sstables;  // oldest first
};

Status ReadManifest(const fs::path& dir, Manifest* manifest);
// Durable when it returns.
Status WriteManifest(const fs::path& dir, const Manifest& manifest);

}  // namespace apexkv::internal
