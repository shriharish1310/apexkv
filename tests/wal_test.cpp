#include "coding.h"
#include "test.h"
#include "wal.h"

using namespace apexkv;
using namespace apexkv::internal;

namespace {

const std::vector<std::string> kRecords = {"first", "", std::string(1000, 'x'),
                                           std::string("nul\0inside", 10), "last"};

std::string WriteLog(const fs::path& path) {
  std::unique_ptr<WritableFile> file;
  CHECK_OK(WritableFile::Create(path, &file));
  WalWriter wal(std::move(file));
  for (const auto& record : kRecords) CHECK_OK(wal.Append(record, false));
  CHECK_OK(wal.Sync());
  return test::ReadAll(path);
}

Status Replay(const fs::path& path, std::vector<std::string>* records, uint64_t* valid_bytes) {
  records->clear();
  return ReplayWal(
      path,
      [&](std::string_view payload) {
        records->emplace_back(payload);
        return Status::Ok();
      },
      valid_bytes);
}

// Offsets at which each record ends.
std::vector<size_t> RecordEnds() {
  std::vector<size_t> ends;
  size_t end = 0;
  for (const auto& record : kRecords) ends.push_back(end += kWalHeaderBytes + record.size());
  return ends;
}

}  // namespace

TEST(ReplaysEveryRecordInOrder) {
  test::TempDir dir;
  const std::string log = WriteLog(dir / "log");
  std::vector<std::string> records;
  uint64_t valid_bytes;
  CHECK_OK(Replay(dir / "log", &records, &valid_bytes));
  CHECK(records == kRecords);
  CHECK(valid_bytes == log.size());
}

TEST(CutAtAnyByteKeepsExactlyTheCompleteRecords) {
  test::TempDir dir;
  const std::string log = WriteLog(dir / "log");
  const auto ends = RecordEnds();
  for (size_t cut = 0; cut <= log.size(); ++cut) {
    test::WriteAll(dir / "cut", log.substr(0, cut));
    size_t complete = 0;
    while (complete < ends.size() && ends[complete] <= cut) ++complete;

    std::vector<std::string> records;
    uint64_t valid_bytes;
    CHECK_OK(Replay(dir / "cut", &records, &valid_bytes));
    CHECK(records == std::vector<std::string>(kRecords.begin(), kRecords.begin() + complete));
    CHECK(valid_bytes == (complete == 0 ? 0 : ends[complete - 1]));
  }
}

TEST(DamageBeforeTheLastRecordIsReported) {
  test::TempDir dir;
  const std::string log = WriteLog(dir / "log");
  const auto ends = RecordEnds();
  const size_t last_record = ends[ends.size() - 2];
  for (size_t at = 0; at < last_record; ++at) {
    std::string damaged = log;
    damaged[at] = static_cast<char>(damaged[at] ^ 0x40);
    test::WriteAll(dir / "damaged", damaged);
    std::vector<std::string> records;
    uint64_t valid_bytes;
    CHECK(Replay(dir / "damaged", &records, &valid_bytes).IsCorruption());
  }
}

TEST(ZerosAfterTheLastRecordAreIgnored) {
  test::TempDir dir;
  const std::string log = WriteLog(dir / "log");
  test::WriteAll(dir / "zeros", log + std::string(500, '\0'));
  std::vector<std::string> records;
  uint64_t valid_bytes;
  CHECK_OK(Replay(dir / "zeros", &records, &valid_bytes));
  CHECK(records == kRecords);
  CHECK(valid_bytes == log.size());
}
