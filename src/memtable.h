#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>

#include "entry.h"

namespace apexkv::internal {

// The most recent writes, sorted by key. Holds only the newest entry per key.
// Not synchronized: the DB's lock protects it.
class MemTable {
 public:
  using Map = std::map<std::string, Entry, std::less<>>;

  void Add(std::string_view key, Entry entry) {
    auto it = map_.find(key);
    if (it == map_.end()) {
      bytes_ += key.size() + entry.value.size() + kNodeOverhead;
      map_.emplace(std::string(key), std::move(entry));
    } else {
      bytes_ += entry.value.size();
      bytes_ -= it->second.value.size();
      it->second = std::move(entry);
    }
  }

  const Entry* Find(std::string_view key) const {
    auto it = map_.find(key);
    return it == map_.end() ? nullptr : &it->second;
  }

  void Clear() {
    map_.clear();
    bytes_ = 0;
  }

  const Map& entries() const { return map_; }
  bool empty() const { return map_.empty(); }
  size_t bytes() const { return bytes_; }

 private:
  // Rough cost of a tree node beyond the key and value bytes.
  static constexpr size_t kNodeOverhead = 96;

  Map map_;
  size_t bytes_ = 0;
};

}  // namespace apexkv::internal
