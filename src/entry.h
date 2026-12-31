#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace apexkv::internal {

// Stored on disk: do not renumber.
enum class EntryType : uint8_t {
  kPut = 1,
  // Hides older values of the key in older SSTables.
  kTombstone = 2,
};

struct Entry {
  uint64_t sequence = 0;
  EntryType type = EntryType::kPut;
  std::string value;
};

}  // namespace apexkv::internal
