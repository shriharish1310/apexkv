#include "bloom.h"
#include "coding.h"
#include "crc32c.h"
#include "test.h"

using namespace apexkv::internal;

TEST(Crc32cMatchesPublishedVectors) {
  CHECK(Crc32c("") == 0u);
  CHECK(Crc32c("123456789") == 0xe3069283u);
  CHECK(Crc32c(std::string(32, '\0')) == 0x8a9136aau);     // RFC 3720 B.4
  CHECK(Crc32c(std::string(32, '\xff')) == 0x62a8ab43u);  // RFC 3720 B.4
}

TEST(CodingRoundTripsAndIsLittleEndian) {
  std::string buffer;
  PutU8(&buffer, 0xab);
  PutU32(&buffer, 0x01020304u);
  PutU64(&buffer, 0xfffffffffffffffeu);
  PutString(&buffer, std::string("a\0b", 3));
  CHECK(buffer.substr(1, 4) == "\x04\x03\x02\x01");

  Decoder in(buffer);
  uint8_t u8;
  uint32_t u32;
  uint64_t u64;
  std::string_view s;
  CHECK(in.GetU8(&u8) && u8 == 0xab);
  CHECK(in.GetU32(&u32) && u32 == 0x01020304u);
  CHECK(in.GetU64(&u64) && u64 == 0xfffffffffffffffeu);
  CHECK(in.GetString(&s) && s == std::string_view("a\0b", 3));
  CHECK(in.empty());
}

TEST(DecoderRejectsShortInput) {
  std::string buffer;
  PutString(&buffer, "hello");
  for (size_t n = 0; n < buffer.size(); ++n) {
    Decoder in(std::string_view(buffer).substr(0, n));
    std::string_view s;
    CHECK(!in.GetString(&s));
  }
}

TEST(BloomHasNoFalseNegativesAndFewFalsePositives) {
  std::vector<uint64_t> hashes;
  for (int i = 0; i < 10000; ++i) hashes.push_back(BloomHash("key" + std::to_string(i)));
  const std::string filter = BuildBloomFilter(hashes, 10);

  for (int i = 0; i < 10000; ++i) CHECK(BloomMayContain(filter, "key" + std::to_string(i)));
  int false_positives = 0;
  for (int i = 0; i < 10000; ++i) {
    false_positives += BloomMayContain(filter, "absent" + std::to_string(i));
  }
  CHECK(false_positives < 200);  // theory says about 0.8%
}
