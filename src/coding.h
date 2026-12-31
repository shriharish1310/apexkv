#pragma once

// Little-endian encoding, so that files do not depend on the host byte order.

#include <cstdint>
#include <string>
#include <string_view>

namespace apexkv::internal {

inline void PutU8(std::string* dst, uint8_t v) { dst->push_back(static_cast<char>(v)); }

inline void PutU32(std::string* dst, uint32_t v) {
  for (int i = 0; i < 4; ++i) dst->push_back(static_cast<char>((v >> (8 * i)) & 0xff));
}

inline void PutU64(std::string* dst, uint64_t v) {
  for (int i = 0; i < 8; ++i) dst->push_back(static_cast<char>((v >> (8 * i)) & 0xff));
}

inline void PutString(std::string* dst, std::string_view s) {
  PutU32(dst, static_cast<uint32_t>(s.size()));
  dst->append(s);
}

// Reads values off the front of a buffer. Every method returns false, without
// reading past the end, if the buffer is too short.
class Decoder {
 public:
  explicit Decoder(std::string_view data) : data_(data) {}

  bool GetU8(uint8_t* v) {
    if (data_.empty()) return false;
    *v = static_cast<uint8_t>(data_[0]);
    data_.remove_prefix(1);
    return true;
  }
  bool GetU32(uint32_t* v) { return GetFixed(v); }
  bool GetU64(uint64_t* v) { return GetFixed(v); }
  bool GetBytes(size_t n, std::string_view* v) {
    if (data_.size() < n) return false;
    *v = data_.substr(0, n);
    data_.remove_prefix(n);
    return true;
  }
  bool GetString(std::string_view* v) {
    uint32_t n;
    return GetU32(&n) && GetBytes(n, v);
  }
  bool empty() const { return data_.empty(); }
  size_t remaining() const { return data_.size(); }

 private:
  template <typename T>
  bool GetFixed(T* v) {
    if (data_.size() < sizeof(T)) return false;
    *v = 0;
    for (size_t i = 0; i < sizeof(T); ++i) {
      *v |= static_cast<T>(static_cast<uint8_t>(data_[i])) << (8 * i);
    }
    data_.remove_prefix(sizeof(T));
    return true;
  }

  std::string_view data_;
};

}  // namespace apexkv::internal
