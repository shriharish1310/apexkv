# ApexKV

A key-value store written from scratch in C++20, built as a log-structured
merge (LSM) tree. The aim is a sharded store replicated with Raft. What exists
today is the storage engine that each replica will run on.

**Working now**

- Durable writes through a checksummed write-ahead log
- Atomic multi-key batches
- Sorted tables (SSTables) with a block index and Bloom filters
- Crash recovery, including crashes in the middle of a flush
- Many reader and writer threads in one process
- Linux and Windows, with no dependencies beyond the standard library

**Not built yet:** compaction, range scans, networking, replication, sharding.
[ROADMAP.md](ROADMAP.md) has the order they are planned in.

## Try it

Needs GNU Make and a C++20 compiler (GCC 13+ or Clang 18+).

```sh
make -j
make -j test
./build/release/apexkv ./mydb put language C++
./build/release/apexkv ./mydb get language
```

On Windows, use MSYS2 GCC and run `mingw32-make` from Git Bash.

As a library:

```cpp
#include "apexkv/db.h"

std::unique_ptr<apexkv::DB> db;
apexkv::Status s = apexkv::DB::Open("./mydb", {}, &db);

apexkv::WriteBatch batch;           // all or nothing, even across a crash
batch.Put("user:1", "Ada");
batch.Delete("user:2");
if (s.ok()) s = db->Write(batch);   // fsynced when it returns

std::string value;
if (s.ok()) s = db->Get("user:1", &value);
```

## How it is tested

| Program | What it checks |
| --- | --- |
| `crash_test` | Copies the files at every step of a flush and recovers from each copy; cuts the log at every byte and expects exactly the complete batches back |
| `model_test` | Random operations, restarts and crashes, compared against a `std::map` |
| `wal_test`, `sstable_test` | Flips a bit in every byte in turn: damage may cause an error, never a wrong answer |
| `concurrency_test` | Readers and writers racing with flushes; busy readers must not hold up a writer |
| `db_test`, `format_test` | The public API; encoding, CRC-32C and Bloom filter behavior |

CI runs all of them on Linux with GCC and Clang, again under AddressSanitizer
with UndefinedBehaviorSanitizer, again under ThreadSanitizer, and on Windows.

These tests simulate a process crash. Losing power, where the disk may also
drop or reorder writes, is not simulated yet.

## Benchmark

`make bench`, or `./build/release/bench 300000` for the run below. One thread,
16-byte keys, 100-byte values, 30 SSTables (80 MB), default options. The figures
are the median of three runs on a laptop: Core i5-13500HX, Windows 11, GCC 15.1,
2026-12-31.

| Operation | ops/s | p50 | p99 |
| --- | ---: | ---: | ---: |
| Write, fsync each | 12,276 | 54.9 µs | 316.7 µs |
| Write, no fsync | 149,292 | 3.9 µs | 16.5 µs |
| Overwrite, no fsync | 155,271 | 3.8 µs | 15.0 µs |
| Read, key exists | 57,760 | 14.5 µs | 52.4 µs |
| Read, key missing | 291,571 | 1.2 µs | 30.0 µs |

How to read these:

- The data fits in the operating system's file cache, so reads measure the
  engine and not the disk.
- An fsync of about 50 µs is fast enough that the drive may be answering from
  its own cache.
- The slowest unsynced writes took 37 to 45 ms. Those are the writes that
  trigger a flush, which currently runs while everyone waits.

## Design

[docs/DESIGN.md](docs/DESIGN.md) covers the file formats, the flush protocol,
the recovery rules, and the known limitations.
