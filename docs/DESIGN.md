# Design

## Files

| File | Contents |
| --- | --- |
| `MANIFEST` | Which SSTables and which log make up the database |
| `000123.wal` | Write-ahead log: every write not yet in an SSTable |
| `000124.sst` | An immutable sorted table |
| `LOCK` | Locked while the database is open |

Integers are little-endian. Every structure carries a CRC-32C, which is checked
each time it is read. The record layouts are described at the top of
[`wal.h`](../src/wal.h) and [`sstable.h`](../src/sstable.h).

## Write path

1. The batch becomes one log record, tagged with its first sequence number.
2. The record is appended and, unless `sync = false`, fsynced.
3. The operations are applied to the memtable, a sorted map.
4. If the memtable is over its limit, it is flushed.

A batch is atomic because it is a single checksummed record: recovery sees all
of it or none of it.

## Read path

The memtable is checked first, then the SSTables from newest to oldest. The
first entry found is the current one. A deletion is stored as a tombstone, which
ends the search with "not found". Each table is skipped if the key is outside
its range or its Bloom filter rules the key out; otherwise one block is read.

Inside a table, an iterator does the reading. To seek, it binary-searches the
index for the first block whose last key is not before the target, then scans
that block. From there it can step forward through the rest of the table,
holding one block in memory at a time. A lookup is a seek followed by a
comparison. Stepping through a table is not used by the database yet; range
scans and compaction will be built on it.

Reaching the end and hitting a damaged block both leave the iterator with no
current entry, so the caller must check its status to tell them apart. It never
steps over a damaged block, since that would hide the entries inside.

## Flush

1. Write the new SSTable and fsync it.
2. Create a new, empty log.
3. Fsync the directory.
4. Replace `MANIFEST`: write a temporary file, fsync it, rename it over the old
   one, fsync the directory. **The rename is the commit point.**
5. Delete the old log.

A crash before step 4 leaves the old manifest pointing at the old log, which
still holds every write. A crash after it leaves an old log that nothing refers
to. In both cases the next open deletes the files that the manifest does not
list.

## Recovery

The log named in the manifest is replayed into a new memtable. The rule for bad
records depends on where they are:

- **At the end of the log**, a bad record is a write that never finished. It was
  never acknowledged as synced, so it is dropped and the file is cut there.
- **Anywhere else**, it means the file was damaged. Opening fails. Skipping the
  record would silently lose a write, and stopping there would lose every write
  behind it.

The record header has its own checksum to make this distinction reliable.
Without it, a damaged length field could look like a record that runs past the
end of the file, and everything after it would be dropped without a word.

Two more cases stop the open and leave the files alone: sequence numbers that
skip, and data files with no manifest.

## Errors

After a failed write or fsync, the database refuses further writes until it is
reopened. Retrying an fsync is not safe: the operating system may have dropped
the unwritten data, and the second call can then report success.

## Known limitations

- **No compaction.** Tables pile up, so reads slow down and overwritten data is
  never reclaimed.
- **One lock.** Writes and flushes block readers, including during fsync. The
  lock is fair, so constant reads cannot hold up a write forever.
- **Strict recovery with `sync = false`.** A power failure can persist unsynced
  records out of order. That looks like damage in the middle of the log, so the
  open fails even though only unsynced writes were affected.
- **Memory.** The index and filter of every table stay loaded.
