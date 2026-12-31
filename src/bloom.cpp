#include "bloom.h"

#include <algorithm>
#include <cmath>

namespace apexkv::internal {
namespace {

// Double hashing: probe i looks at bit h1 + i * h2.
template <typename Fn>
bool ForEachProbe(uint64_t hash, int probes, uint64_t bits, Fn&& fn) {
  const uint64_t h1 = hash & 0xffffffffu;
  const uint64_t h2 = (hash >> 32) | 1;
  for (int i = 0; i < probes; ++i) {
    if (!fn((h1 + static_cast<uint64_t>(i) * h2) % bits)) return false;
  }
  return true;
}

}  // namespace

uint64_t BloomHash(std::string_view key) {
  // FNV-1a, then the MurmurHash3 finalizer to spread the bits.
  uint64_t h = 0xcbf29ce484222325u;
  for (char c : key) h = (h ^ static_cast<uint8_t>(c)) * 0x100000001b3u;
  h ^= h >> 33;
  h *= 0xff51afd7ed558ccdu;
  h ^= h >> 33;
  h *= 0xc4ceb9fe1a85ec53u;
  h ^= h >> 33;
  return h;
}

std::string BuildBloomFilter(const std::vector<uint64_t>& key_hashes, int bits_per_key) {
  bits_per_key = std::max(bits_per_key, 1);
  // bits_per_key * ln(2) probes minimizes the false-positive rate.
  const int probes = std::clamp(static_cast<int>(std::lround(bits_per_key * 0.693)), 1, 30);
  const size_t bytes = std::max<size_t>(8, (key_hashes.size() * bits_per_key + 7) / 8);

  std::string filter(1 + bytes, '\0');
  filter[0] = static_cast<char>(probes);
  for (uint64_t hash : key_hashes) {
    ForEachProbe(hash, probes, bytes * 8, [&](uint64_t bit) {
      filter[1 + bit / 8] = static_cast<char>(filter[1 + bit / 8] | (1 << (bit % 8)));
      return true;
    });
  }
  return filter;
}

bool BloomMayContain(std::string_view filter, std::string_view key) {
  if (filter.size() < 2) return true;
  const int probes = static_cast<uint8_t>(filter[0]);
  return ForEachProbe(BloomHash(key), probes, (filter.size() - 1) * 8, [&](uint64_t bit) {
    return (static_cast<uint8_t>(filter[1 + bit / 8]) >> (bit % 8)) & 1;
  });
}

}  // namespace apexkv::internal
