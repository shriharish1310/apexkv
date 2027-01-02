# Roadmap

Items are done from the top. Each is meant to be a day's work with its own
tests. A change that is meant to be faster records benchmark results from before
and after it, on the same machine.

## Done

- [x] Storage engine: log, memtable, SSTables, Bloom filters, flush, recovery (2026-12-31)
- [x] SSTable iterator: walk one table in key order, and seek to a key (2027-01-02)

## 1. A complete storage engine

- [ ] Merging iterator over the memtable and all tables, newest entry wins
- [ ] `DB::Scan(start, end, limit)`, added to the model test
- [ ] Full compaction: merge all tables into one, with crash points at each step
- [ ] Drop tombstones when compacting into the oldest data
- [ ] Leveled compaction: pick overlapping tables, track levels in the manifest
- [ ] Trigger compaction automatically; report write amplification in `Stats`
- [ ] Immutable memtable and background flush, so that writes do not wait for it
- [ ] Background compaction thread, with write stalls when it falls behind
- [ ] Group commit: concurrent synced writes share one fsync
- [ ] Block cache with LRU eviction and hit-rate statistics
- [ ] Prefix-compressed keys in blocks, with restart points for binary search
- [ ] Hardware CRC-32C, chosen at run time, checked against the table version
- [ ] Recovery mode that keeps the intact prefix of a damaged log
- [ ] Simulated power failure: drop or reorder unsynced writes in the tests
- [ ] Snapshots: consistent reads at a sequence number

## 2. Raft on a simulated network

- [ ] Deterministic simulator: virtual clock, seeded network with delay, loss and partitions
- [ ] Raft leader election, with tests for split votes and stale terms
- [ ] Raft log replication and commit rules
- [ ] Persist Raft state and recover it after a restart
- [ ] Safety checks after every simulated step: election safety, log matching
- [ ] Apply committed entries to the storage engine
- [ ] Linearizability checker for recorded client histories
- [ ] Fault campaign: many seeds with partitions, crashes and clock skew
- [ ] Log compaction and snapshot transfer
- [ ] Membership changes

## 3. A real cluster

- [ ] RPC framing and a TCP transport
- [ ] Server and client programs; three nodes on one machine
- [ ] Client retries that are safe to repeat
- [ ] Linearizable reads without a log write (read index)
- [ ] Many Raft groups in one process, with a range-based shard map
- [ ] Split a shard while it is serving traffic
- [ ] Cluster benchmark, with the method and hardware written down
