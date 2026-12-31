// Runs random operations against the database and a std::map side by side, with
// random flushes, clean restarts and crashes, and compares the two.

#include <map>

#include "apexkv/db.h"
#include "test.h"

using namespace apexkv;

namespace {

void RunSeed(uint32_t seed) {
  test::TempDir dir;
  std::mt19937 rng(seed);
  Options options;
  options.memtable_bytes = 2000 + rng() % 20000;
  options.block_bytes = 64 + rng() % 1000;

  int generation = 0;
  auto path = [&] { return dir / ("db" + std::to_string(generation)); };
  std::unique_ptr<DB> db;
  CHECK_OK(DB::Open(path(), options, &db));
  std::map<std::string, std::string> model;

  auto check_key = [&](const std::string& key) {
    std::string value;
    Status s = db->Get(key, &value);
    auto it = model.find(key);
    if (it == model.end()) {
      CHECK(s.IsNotFound());
    } else {
      CHECK_OK(s);
      CHECK(value == it->second);
    }
  };
  auto random_key = [&] { return "k" + std::to_string(rng() % 300); };

  for (int step = 0; step < 4000; ++step) {
    const uint32_t action = rng() % 1000;
    if (action < 450) {
      const std::string key = random_key();
      const std::string value(rng() % 120, static_cast<char>('a' + rng() % 26));
      CHECK_OK(db->Put(key, value, {.sync = false}));
      model[key] = value;
    } else if (action < 600) {
      const std::string key = random_key();
      CHECK_OK(db->Delete(key, {.sync = false}));
      model.erase(key);
    } else if (action < 990) {
      check_key(random_key());
    } else if (action < 995) {
      CHECK_OK(db->Flush());
    } else if (action < 998) {
      db.reset();
      CHECK_OK(DB::Open(path(), options, &db));
    } else {
      // Crash: carry on from a copy of the files of the running database.
      const auto from = path();
      ++generation;
      test::CopyDb(from, path());
      db.reset();
      CHECK_OK(DB::Open(path(), options, &db));
    }
  }
  for (int i = 0; i < 300; ++i) check_key("k" + std::to_string(i));
}

}  // namespace

TEST(MatchesAMapUnderRandomOperations) {
  for (uint32_t seed = 1; seed <= 10; ++seed) RunSeed(seed);
}
