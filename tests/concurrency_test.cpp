// Most useful under ThreadSanitizer: make test MODE=tsan

#include <atomic>
#include <chrono>
#include <thread>

#include "apexkv/db.h"
#include "test.h"

using namespace apexkv;

TEST(ReadersNeverSeeTimeGoBackwardsOrStarveTheWriter) {
  test::TempDir dir;
  Options options;
  options.memtable_bytes = 20000;  // flush often while readers run
  std::unique_ptr<DB> db;
  CHECK_OK(DB::Open(dir / "db", options, &db));
  CHECK_OK(db->Put("counter", "0"));

  std::atomic<bool> done = false;
  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i) {
    readers.emplace_back([&] {
      int last = 0;
      while (!done) {
        std::string value;
        CHECK_OK(db->Get("counter", &value));
        const int now = std::stoi(value);
        CHECK(now >= last);
        last = now;
      }
    });
  }
  const auto start = std::chrono::steady_clock::now();
  for (int i = 1; i <= 3000; ++i) {
    WriteBatch batch;
    batch.Put("counter", std::to_string(i));
    batch.Put("filler" + std::to_string(i), std::string(50, 'f'));
    CHECK_OK(db->Write(batch, {.sync = false}));
  }
  done = true;
  // Takes about a second. With a lock that favors readers it took minutes.
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(60));
  for (auto& reader : readers) reader.join();
  CHECK(db->GetStats().sstables > 5);
}

TEST(ConcurrentWritersLoseNothing) {
  test::TempDir dir;
  Options options;
  options.memtable_bytes = 20000;
  std::unique_ptr<DB> db;
  CHECK_OK(DB::Open(dir / "db", options, &db));
  std::vector<std::thread> writers;
  for (int w = 0; w < 4; ++w) {
    writers.emplace_back([&, w] {
      for (int i = 0; i < 500; ++i) {
        const std::string id = std::to_string(w) + "-" + std::to_string(i);
        CHECK_OK(db->Put(id, id, {.sync = false}));
      }
    });
  }
  for (auto& writer : writers) writer.join();
  db.reset();
  CHECK_OK(DB::Open(dir / "db", options, &db));
  CHECK(db->GetStats().last_sequence == 2000);
  for (int w = 0; w < 4; ++w) {
    for (int i = 0; i < 500; ++i) {
      const std::string id = std::to_string(w) + "-" + std::to_string(i);
      std::string value;
      CHECK_OK(db->Get(id, &value));
      CHECK(value == id);
    }
  }
}
