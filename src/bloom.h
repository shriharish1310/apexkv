#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace apexkv::internal {

// Hash stored implicitly in every filter on disk: do not change it.
uint64_t BloomHash(std::string_view key);

// Encoded as [number of probes u8][bit array].
std::string BuildBloomFilter(const std::vector<uint64_t>& key_hashes, int bits_per_key);

// false means the key is definitely absent.
bool BloomMayContain(std::string_view filter, std::string_view key);

}  // namespace apexkv::internal
