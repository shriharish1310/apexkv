#include <cstdio>
#include <map>

#include "sstable.h"
#include "test.h"

using namespace apexkv;
using namespace apexkv::internal;

namespace {

std::string Key(int i) {
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "key%06d", i);
  return buffer;
}

// Even-numbered keys only, so that odd ones are misses inside the key range.
std::map<std::string, Entry> SampleEntries(int n) {
  std::map<std::string, Entry> entries;
  for (int i = 0; i < n; ++i) {
    const auto type = i % 7 == 0 ? EntryType::kTombstone : EntryType::kPut;
    const std::string value =
        type == EntryType::kPut ? std::string(static_cast<size_t>(i % 200), 'v') : "";
    entries[Key(2 * i)] = {static_cast<uint64_t>(i + 1), type, value};
  }
  return entries;
}

void WriteTable(const fs::path& path, const std::map<std::string, Entry>& entries) {
  std::unique_ptr<WritableFile> file;
  CHECK_OK(WritableFile::Create(path, &file));
  SSTableBuilder builder(file.get(), 512, 10);
  for (const auto& [key, entry] : entries) CHECK_OK(builder.Add(key, entry));
  CHECK_OK(builder.Finish());
  CHECK_OK(file->Close());
}

bool Matches(const SSTable::Iterator& it, const std::string& key, const Entry& entry) {
  return it.key() == key && it.sequence() == entry.sequence && it.type() == entry.type &&
         it.value() == entry.value;
}

}  // namespace

TEST(FindsEveryEntryAndNothingElse) {
  test::TempDir dir;
  const auto entries = SampleEntries(1000);
  WriteTable(dir / "t", entries);
  std::unique_ptr<SSTable> table;
  CHECK_OK(SSTable::Open(dir / "t", &table));
  CHECK(table->entry_count() == 1000);
  CHECK(table->smallest_key() == Key(0));
  CHECK(table->largest_key() == Key(1998));

  Entry found;
  for (const auto& [key, entry] : entries) {
    CHECK_OK(table->Get(key, &found));
    CHECK(found.sequence == entry.sequence && found.type == entry.type &&
          found.value == entry.value);
  }
  for (int i = 0; i < 1000; ++i) CHECK(table->Get(Key(2 * i + 1), &found).IsNotFound());
  CHECK(table->Get("", &found).IsNotFound());
  CHECK(table->Get("zzz", &found).IsNotFound());
}

TEST(IteratorVisitsEveryEntryInOrder) {
  test::TempDir dir;
  const auto entries = SampleEntries(1000);
  WriteTable(dir / "t", entries);
  std::unique_ptr<SSTable> table;
  CHECK_OK(SSTable::Open(dir / "t", &table));

  SSTable::Iterator it(table.get());
  CHECK(!it.Valid());
  for (int pass = 0; pass < 2; ++pass) {  // the second pass restarts a finished iterator
    it.SeekToFirst();
    for (const auto& [key, entry] : entries) {
      CHECK(it.Valid());
      CHECK(Matches(it, key, entry));
      it.Next();
    }
    CHECK(!it.Valid());
    CHECK_OK(it.status());
  }
}

// Seeks to every key and every gap, which covers both sides of every block
// boundary, and then steps once to check that the walk goes on from there.
TEST(IteratorSeeksToTheFirstKeyAtOrAfterTheTarget) {
  test::TempDir dir;
  const auto entries = SampleEntries(1000);
  WriteTable(dir / "t", entries);
  std::unique_ptr<SSTable> table;
  CHECK_OK(SSTable::Open(dir / "t", &table));

  std::vector<std::string> targets = {"", "zzz"};
  for (int i = 0; i < 2000; ++i) targets.push_back(Key(i));
  SSTable::Iterator it(table.get());
  for (const std::string& target : targets) {
    it.Seek(target);
    auto expected = entries.lower_bound(target);
    for (int step = 0; step < 2 && expected != entries.end(); ++step, ++expected) {
      CHECK(it.Valid());
      CHECK(Matches(it, expected->first, expected->second));
      it.Next();
    }
    if (expected == entries.end()) CHECK(!it.Valid());
    CHECK_OK(it.status());
  }
}

// A damaged block must end the walk with an error. Skipping the block, or
// stopping as if the table ended there, would lose entries without a word.
TEST(IteratorStopsAtADamagedBlock) {
  test::TempDir dir;
  const auto entries = SampleEntries(1000);
  WriteTable(dir / "t", entries);
  std::string data = test::ReadAll(dir / "t");
  data[data.size() / 2] = static_cast<char>(data[data.size() / 2] ^ 0x01);
  test::WriteAll(dir / "t", data);
  std::unique_ptr<SSTable> table;
  CHECK_OK(SSTable::Open(dir / "t", &table));

  SSTable::Iterator it(table.get());
  auto expected = entries.begin();
  for (it.SeekToFirst(); it.Valid(); it.Next(), ++expected) {
    CHECK(expected != entries.end());
    CHECK(Matches(it, expected->first, expected->second));
  }
  CHECK(it.status().IsCorruption());
  CHECK(expected != entries.begin() && expected != entries.end());

  it.Seek(expected->first);
  CHECK(!it.Valid() && it.status().IsCorruption());
  // The blocks on either side can still be read, and the old error is cleared.
  for (const std::string& key : {table->smallest_key(), table->largest_key()}) {
    it.Seek(key);
    CHECK(it.Valid());
    CHECK_OK(it.status());
    CHECK(Matches(it, key, entries.at(key)));
  }
}

TEST(EntryLargerThanABlock) {
  test::TempDir dir;
  const std::string big(100000, 'b');
  WriteTable(dir / "t", {{"a", {1, EntryType::kPut, "small"}},
                         {"b", {2, EntryType::kPut, big}},
                         {"c", {3, EntryType::kPut, "small"}}});
  std::unique_ptr<SSTable> table;
  CHECK_OK(SSTable::Open(dir / "t", &table));
  Entry found;
  CHECK_OK(table->Get("b", &found));
  CHECK(found.value == big);
  CHECK_OK(table->Get("c", &found));
  CHECK(found.value == "small");
}

TEST(BuilderRejectsUnsortedKeysAndEmptyTables) {
  test::TempDir dir;
  std::unique_ptr<WritableFile> file;
  CHECK_OK(WritableFile::Create(dir / "t", &file));
  SSTableBuilder builder(file.get(), 512, 10);
  CHECK(builder.Finish().IsInvalidArgument());
  CHECK_OK(builder.Add("b", {}));
  CHECK(builder.Add("b", {}).IsInvalidArgument());
  CHECK(builder.Add("a", {}).IsInvalidArgument());
}

// Flips one bit in every byte of the file in turn. A read may fail, but it must
// never return a wrong answer.
TEST(DamagedBytesNeverProduceAWrongAnswer) {
  test::TempDir dir;
  const auto entries = SampleEntries(40);
  WriteTable(dir / "t", entries);
  const std::string intact = test::ReadAll(dir / "t");
  for (size_t at = 0; at < intact.size(); ++at) {
    std::string damaged = intact;
    damaged[at] = static_cast<char>(damaged[at] ^ 0x01);
    test::WriteAll(dir / "d", damaged);

    bool detected = false;
    std::unique_ptr<SSTable> table;
    Status s = SSTable::Open(dir / "d", &table);
    if (!s.ok()) {
      CHECK(s.IsCorruption());
      continue;
    }
    for (const auto& [key, entry] : entries) {
      Entry found;
      s = table->Get(key, &found);
      if (s.ok()) {
        CHECK(found.sequence == entry.sequence && found.type == entry.type &&
              found.value == entry.value);
      } else {
        CHECK(s.IsCorruption());
        detected = true;
      }
    }
    CHECK(detected);

    SSTable::Iterator it(table.get());
    auto expected = entries.begin();
    for (it.SeekToFirst(); it.Valid(); it.Next(), ++expected) {
      CHECK(expected != entries.end());
      CHECK(Matches(it, expected->first, expected->second));
    }
    CHECK(it.status().IsCorruption());
  }
}

TEST(TruncatedFileIsRejected) {
  test::TempDir dir;
  WriteTable(dir / "t", SampleEntries(40));
  const std::string intact = test::ReadAll(dir / "t");
  for (size_t size = 0; size < intact.size(); size += 7) {
    test::WriteAll(dir / "d", intact.substr(0, size));
    std::unique_ptr<SSTable> table;
    CHECK(SSTable::Open(dir / "d", &table).IsCorruption());
  }
}
