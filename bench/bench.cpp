// Single-threaded benchmark: 16-byte keys, 100-byte values.
//
//   bench [entries] [directory]
//
// The directory must not exist yet; it is deleted afterwards.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "apexkv/db.h"

namespace {

using Clock = std::chrono::steady_clock;

std::string Key(uint64_t i) {
  char buffer[24];
  std::snprintf(buffer, sizeof(buffer), "%016llu", static_cast<unsigned long long>(i));
  return buffer;
}

void Require(const apexkv::Status& s) {
  if (s.ok()) return;
  std::fprintf(stderr, "%s\n", s.ToString().c_str());
  std::exit(1);
}

void Run(const char* name, int operations, const std::function<void(int)>& operation) {
  std::vector<double> micros(static_cast<size_t>(operations));
  const auto start = Clock::now();
  for (int i = 0; i < operations; ++i) {
    const auto before = Clock::now();
    operation(i);
    micros[static_cast<size_t>(i)] =
        std::chrono::duration<double, std::micro>(Clock::now() - before).count();
  }
  const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
  std::sort(micros.begin(), micros.end());
  auto percentile = [&](double p) {
    return micros[static_cast<size_t>(p * static_cast<double>(micros.size() - 1))];
  };
  std::printf("%-22s %8d ops  %10.0f ops/s  p50 %8.1f us  p99 %8.1f us  max %9.1f us\n", name,
              operations, operations / seconds, percentile(0.50), percentile(0.99),
              micros.back());
  std::fflush(stdout);
}

}  // namespace

int main(int argc, char** argv) {
  const int n = argc > 1 ? std::atoi(argv[1]) : 500000;
  const std::filesystem::path dir =
      argc > 2 ? argv[2] : std::filesystem::temp_directory_path() / "apexkv-bench";
  if (n <= 0) {
    std::fprintf(stderr, "usage: bench [entries] [directory]\n");
    return 2;
  }
  if (std::filesystem::exists(dir)) {
    std::fprintf(stderr, "%s already exists\n", dir.string().c_str());
    return 1;
  }

  const std::string value(100, 'v');
  std::mt19937_64 rng(42);
  std::string out;
  {
    std::unique_ptr<apexkv::DB> db;
    Require(apexkv::DB::Open(dir, {}, &db));
    Run("write, fsync each", std::min(n, 2000),
        [&](int) { Require(db->Put(Key(2 * (rng() % n)), value)); });
    Run("write, no fsync", n,
        [&](int i) { Require(db->Put(Key(2 * static_cast<uint64_t>(i)), value, {.sync = false})); });
    Run("overwrite, no fsync", n,
        [&](int) { Require(db->Put(Key(2 * (rng() % n)), value, {.sync = false})); });
    Require(db->Flush());
    std::printf("%zu SSTables, %.1f MB\n", db->GetStats().sstables,
                static_cast<double>(db->GetStats().sstable_bytes) / 1e6);
    Run("read, key exists", std::min(n, 200000),
        [&](int) { Require(db->Get(Key(2 * (rng() % n)), &out)); });
    Run("read, key missing", std::min(n, 200000), [&](int) {
      if (!db->Get(Key(2 * (rng() % n) + 1), &out).IsNotFound()) std::exit(1);
    });
  }
  std::filesystem::remove_all(dir);
  return 0;
}
