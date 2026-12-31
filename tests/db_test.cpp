#include "apexkv/db.h"
#include "test.h"

using namespace apexkv;

namespace {

std::unique_ptr<DB> OpenDb(const std::filesystem::path& dir, const Options& options = {}) {
  std::unique_ptr<DB> db;
  CHECK_OK(DB::Open(dir, options, &db));
  return db;
}

std::string GetOr(const DB& db, const std::string& key, const std::string& missing = "<none>") {
  std::string value;
  Status s = db.Get(key, &value);
  if (s.IsNotFound()) return missing;
  CHECK_OK(s);
  return value;
}

}  // namespace

TEST(PutGetOverwriteDelete) {
  test::TempDir dir;
  auto db = OpenDb(dir / "db");
  CHECK(GetOr(*db, "k") == "<none>");
  CHECK_OK(db->Put("k", "one"));
  CHECK(GetOr(*db, "k") == "one");
  CHECK_OK(db->Put("k", "two"));
  CHECK(GetOr(*db, "k") == "two");
  CHECK_OK(db->Delete("k"));
  CHECK(GetOr(*db, "k") == "<none>");
  CHECK_OK(db->Delete("never existed"));
}

TEST(KeysAndValuesAreArbitraryBytes) {
  test::TempDir dir;
  const std::string key("\0\xff\n", 3), value("v\0v", 3);
  {
    auto db = OpenDb(dir / "db");
    CHECK_OK(db->Put(key, value));
    CHECK_OK(db->Put("", "empty key"));
    CHECK_OK(db->Put("empty value", ""));
    CHECK_OK(db->Flush());
  }
  auto db = OpenDb(dir / "db");
  CHECK(GetOr(*db, key) == value);
  CHECK(GetOr(*db, "") == "empty key");
  CHECK(GetOr(*db, "empty value") == "");
}

TEST(DataSurvivesReopenFromWalAndFromSSTables) {
  test::TempDir dir;
  {
    auto db = OpenDb(dir / "db");
    CHECK_OK(db->Put("flushed", "1"));
    CHECK_OK(db->Flush());
    CHECK_OK(db->Put("logged", "2", {.sync = false}));
  }
  auto db = OpenDb(dir / "db");
  CHECK(GetOr(*db, "flushed") == "1");
  CHECK(GetOr(*db, "logged") == "2");
  CHECK(db->GetStats().sstables == 1);
  CHECK(db->GetStats().last_sequence == 2);
}

TEST(NewerTablesAndTombstonesHideOlderValues) {
  test::TempDir dir;
  {
    auto db = OpenDb(dir / "db");
    CHECK_OK(db->Put("a", "old"));
    CHECK_OK(db->Put("b", "old"));
    CHECK_OK(db->Flush());
    CHECK_OK(db->Put("a", "new"));
    CHECK_OK(db->Delete("b"));
    CHECK_OK(db->Flush());
    CHECK(GetOr(*db, "a") == "new");
    CHECK(GetOr(*db, "b") == "<none>");
  }
  auto db = OpenDb(dir / "db");
  CHECK(db->GetStats().sstables == 2);
  CHECK(GetOr(*db, "a") == "new");
  CHECK(GetOr(*db, "b") == "<none>");
}

TEST(BatchAppliesInOrder) {
  test::TempDir dir;
  auto db = OpenDb(dir / "db");
  WriteBatch batch;
  batch.Put("a", "1");
  batch.Put("b", "1");
  batch.Delete("a");
  batch.Put("b", "2");
  CHECK_OK(db->Write(batch));
  CHECK(GetOr(*db, "a") == "<none>");
  CHECK(GetOr(*db, "b") == "2");
  CHECK_OK(db->Write(WriteBatch{}));
  CHECK(db->GetStats().last_sequence == 4);
}

TEST(FullMemtableIsFlushedAutomatically) {
  test::TempDir dir;
  Options options;
  options.memtable_bytes = 10000;
  auto db = OpenDb(dir / "db", options);
  for (int i = 0; i < 500; ++i) {
    CHECK_OK(db->Put("key" + std::to_string(i), std::string(100, 'v'), {.sync = false}));
  }
  CHECK(db->GetStats().sstables > 3);
  CHECK(db->GetStats().memtable_bytes < 10000);
  for (int i = 0; i < 500; ++i) {
    CHECK(GetOr(*db, "key" + std::to_string(i)) == std::string(100, 'v'));
  }
  CHECK(test::FilesWithExtension(dir / "db", ".wal").size() == 1);
}

TEST(FlushOfEmptyMemtableDoesNothing) {
  test::TempDir dir;
  auto db = OpenDb(dir / "db");
  CHECK_OK(db->Flush());
  CHECK(db->GetStats().sstables == 0);
}

TEST(SecondOpenOfTheSameDirectoryFails) {
  test::TempDir dir;
  auto db = OpenDb(dir / "db");
  std::unique_ptr<DB> second;
  CHECK(DB::Open(dir / "db", {}, &second).IsIoError());
  db.reset();
  CHECK_OK(DB::Open(dir / "db", {}, &second));
}

TEST(MissingDirectoryIsAnErrorWhenNotCreating) {
  test::TempDir dir;
  Options options;
  options.create_if_missing = false;
  std::unique_ptr<DB> db;
  CHECK(DB::Open(dir / "none", options, &db).IsInvalidArgument());
  CHECK(!std::filesystem::exists(dir / "none"));
}

TEST(LostManifestIsReportedAndDeletesNothing) {
  test::TempDir dir;
  {
    auto db = OpenDb(dir / "db");
    CHECK_OK(db->Put("k", "v"));
    CHECK_OK(db->Flush());
  }
  std::filesystem::remove(dir / "db" / "MANIFEST");
  std::unique_ptr<DB> db;
  CHECK(DB::Open(dir / "db", {}, &db).IsCorruption());
  CHECK(test::FilesWithExtension(dir / "db", ".sst").size() == 1);
}

TEST(DamagedManifestIsReported) {
  test::TempDir dir;
  {
    auto db = OpenDb(dir / "db");
    CHECK_OK(db->Put("k", "v"));
    CHECK_OK(db->Flush());
  }
  const std::string intact = test::ReadAll(dir / "db" / "MANIFEST");
  for (size_t at = 0; at < intact.size(); ++at) {
    std::string damaged = intact;
    damaged[at] = static_cast<char>(damaged[at] ^ 0x10);
    test::WriteAll(dir / "db" / "MANIFEST", damaged);
    std::unique_ptr<DB> db;
    CHECK(DB::Open(dir / "db", {}, &db).IsCorruption());
  }
}
