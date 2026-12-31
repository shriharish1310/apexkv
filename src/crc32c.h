#pragma once

#include <cstdint>
#include <string_view>

namespace apexkv::internal {

// CRC-32C (Castagnoli), the checksum used on every on-disk structure.
uint32_t Crc32c(std::string_view data);

}  // namespace apexkv::internal
