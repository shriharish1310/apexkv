// Crash recovery. A crash is simulated by copying the files of a running
// database, or by cutting its log short, and opening the result.

#include <map>
#include <set>

#include "apexkv/db.h"
#include "test.h"

using namespace apexkv;

namespace {

using Model = std::map<std::string, std::string>;

void CheckContents(const std::filesystem::path& dir, const Model& expected,
                   const std::set<std::string>& all_keys) {
  std::unique_ptr<DB> db;
  CHECK_OK(DB::Open(dir, {}, &db));
  for (const auto& key : all_keys) {
    std::string value;
    Status s = db->Get(key, &value);
    auto it = expected.find(key);
    if (it == expected.end()) {
      CHECK(s.IsNotFound());
    } else {
      CHECK_OK(s);
      CHECK(value == it->second);
    }
  }
}

}  // namespace

TEST(EveryStepOfAFlushCanCrash) {
  test::TempDir dir;
  std::vector<std::pair<std::string, std::filesystem::path>> snapshots;
  bool capturing = false;
  Options options;
  options.crash_point_for_testing = [&](std::string_view point) {
    if (!capturing) return;
    const auto copy = dir / ("crash" + std::to_string(snapshots.size()));
    test::CopyDb(dir / "db", copy);
    snapshots.emplace_back(point, copy);
  };

  std::unique_ptr<DB> db;
  CHECK_OK(DB::Open(dir / "db", options, &db));
  CHECK_OK(db->Put("a", "1"));
  CHECK_OK(db->Put("b", "1"));
  CHECK_OK(db->Flush());
  CHECK_OK(db->Put("a", "2"));
  CHECK_OK(db->Delete("b"));
  CHECK_OK(db->Put("c", "3"));
  capturing = true;
  CHECK_OK(db->Flush());

  CHECK(snapshots.size() == 4);
  for (const auto& [point, copy] : snapshots) {
    CheckContents(copy, {{"a", "2"}, {"c", "3"}}, {"a", "b", "c"});
    // Recovery also cleans up: one live log, no temporary or orphaned files.
    CHECK(test::FilesWithExtension(copy, ".wal").size() == 1);
    CHECK(test::FilesWithExtension(copy, ".tmp").empty());
    const bool committed = point == "manifest-committed" || point == "old-wal-removed";
    CHECK(test::FilesWithExtension(copy, ".sst").size() == (committed ? 2u : 1u));
  }
}

TEST(LogCutAtAnyByteRecoversAPrefixOfWholeBatches) {
  test::TempDir dir;
  std::vector<Model> history = {{}};  // contents after each batch
  std::vector<size_t> log_sizes = {0};
  std::set<std::string> keys;
  std::string log;
  {
    std::unique_ptr<DB> db;
    CHECK_OK(DB::Open(dir / "db", {}, &db));
    std::mt19937 rng(1);
    for (int i = 0; i < 12; ++i) {
      WriteBatch batch;
      Model model = history.back();
      for (int j = 0; j < 3; ++j) {
        const std::string key = "k" + std::to_string(rng() % 6);
        keys.insert(key);
        if (rng() % 4 == 0) {
          batch.Delete(key);
          model.erase(key);
        } else {
          model[key] = "v" + std::to_string(rng() % 1000);
          batch.Put(key, model[key]);
        }
      }
      CHECK_OK(db->Write(batch, {.sync = false}));
      history.push_back(model);
      log_sizes.push_back(test::ReadAll(test::FilesWithExtension(dir / "db", ".wal")[0]).size());
    }
    test::CopyDb(dir / "db", dir / "copy");
  }

  const auto log_path = test::FilesWithExtension(dir / "copy", ".wal")[0];
  log = test::ReadAll(log_path);
  CHECK(log.size() == log_sizes.back());
  for (size_t cut = 0; cut <= log.size(); ++cut) {
    test::WriteAll(log_path, log.substr(0, cut));
    size_t batches = 0;
    while (batches + 1 < log_sizes.size() && log_sizes[batches + 1] <= cut) ++batches;
    CheckContents(dir / "copy", history[batches], keys);
  }
}

TEST(WritesAfterRecoveringACutLogAreKept) {
  test::TempDir dir;
  {
    std::unique_ptr<DB> db;
    CHECK_OK(DB::Open(dir / "db", {}, &db));
    CHECK_OK(db->Put("a", "1"));
    CHECK_OK(db->Put("b", "lost"));
  }
  const auto log_path = test::FilesWithExtension(dir / "db", ".wal")[0];
  const std::string log = test::ReadAll(log_path);
  test::WriteAll(log_path, log.substr(0, log.size() - 1));
  {
    std::unique_ptr<DB> db;
    CHECK_OK(DB::Open(dir / "db", {}, &db));
    CHECK_OK(db->Put("c", "3"));
  }
  CheckContents(dir / "db", {{"a", "1"}, {"c", "3"}}, {"a", "b", "c"});
}

TEST(DamageInsideTheLogIsReportedAndDeletesNothing) {
  test::TempDir dir;
  {
    std::unique_ptr<DB> db;
    CHECK_OK(DB::Open(dir / "db", {}, &db));
    for (int i = 0; i < 10; ++i) CHECK_OK(db->Put("k" + std::to_string(i), "v"));
  }
  const auto log_path = test::FilesWithExtension(dir / "db", ".wal")[0];
  std::string log = test::ReadAll(log_path);
  log[log.size() / 2] = static_cast<char>(log[log.size() / 2] ^ 1);
  test::WriteAll(log_path, log);
  std::unique_ptr<DB> db;
  CHECK(DB::Open(dir / "db", {}, &db).IsCorruption());
  CHECK(test::ReadAll(log_path) == log);
}
