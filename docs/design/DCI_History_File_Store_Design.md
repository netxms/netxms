# DCI History File Store — Design

Status: design only, implementation is not scheduled. Sizes were measured on synthetic data; a test on a real
`idata` export is required before the file format is fixed.

## Goal

Less disk space per sample first, then faster graphs, at about 10,000 samples per second on one server
(500,000 DCIs with 60 second interval).

## Measurements

2.88 million synthetic samples (1,000 DCIs, 2 days, 60 second interval, millisecond jitter):

| Layout | Bytes per sample |
|---|---|
| Current TimescaleDB schema, no compression | 148.5 |
| Typed columns, no compression | 138.5 |
| Current TimescaleDB schema, compression enabled by administrator | 11.5 |
| Typed columns, compression | 8.7 |
| Fixed 8-byte columns, used directly from mapped file | 17.6 |
| Delta + varint + zstd, block of one DCI and one day | 3.31 |
| **Bit-packed integers, no compressor, same block** | **3.32** |
| Bit-packed integers + zstd | 2.98 |

Decoding one DCI-day (1,440 samples) takes 3.0 us for bit-packed blocks and 13.6 us with varint and zstd. One zstd
frame for 64 DCIs saves 2% more space and takes 269 us. Block sizes do not include index, block header and padding.

Hot part, 500,000 DCIs, 10,000 samples per commit, each commit forced to disk (macOS, SSD):

| | Own journal | SQLite, row per batch | SQLite, row per sample |
|---|---|---|---|
| Bytes written per sample | 22 | 46 | 3,811 |
| Commit p50 / p99, ms | 5 / 22 | 6 / 36 | 63 / 125 |

## Rejected alternatives

- **SQLite files as containers for blocks**: about 15% page overhead, and write peaks when a day is closed.
- **SQLite for the hot part**: atomic replace by key needs a row per sample, which writes 170 times more data. With a
  row per batch it is only a container for the journal.
- **Blobs in the main database**: needs a binary type in all database drivers.
- **Separate storage daemon**: one more service to install, protect and make redundant.
- **One file per DCI or per node**: too many files and random disk access.
- **Files split by retention class**: retention changes would move data between classes.

## Decisions

1. Local files in the server data directory. No separate daemon, no blobs in SQL.
2. Closed periods: own write-once files, bit-packed blocks, mmap, no general compressor.
3. Hot part: own append-only journal plus samples in memory. No SQLite.
4. Collected samples are append-only: no replace, no delete of one sample, no recalculation of old data with this store.
5. DCIs with origin "computed" stay in SQL with dci_sample_attributes.
6. HA: a standby with incomplete history takes over; the gap is filled when the old server returns.
7. Reports that need the SQL data view stay on SQL storage. With the file store they stop with a clear error, for interactive and scheduled runs.

## 1. Storage interface

- Operations: append, read range, read last N, read aggregated buckets, count in range, clear one DCI, drop DCI/node.
- Results are typed rows from a streaming cursor, not DB_STATEMENT / DB_RESULT.
- Contract: millisecond bounds, half-open [from, to); order ascending or descending; projection raw, processed or both as exact text; packed payload for table DCIs. Callers with inclusive ends (anomaly profile, data export) convert.
- Aggregated buckets return sum, count, min, max with one bucket origin. Average is calculated by the caller. Scalar SUM/AVG/MIN/MAX for NXSL with defined empty result.
- Every range read also returns completeness: known gaps in the range (damage, disk full, missing HA batches).
- Last-value shortcuts in session_dc_data.cpp and webapi/datacoll.cpp apply the same visibility rules (clear, retention, stored or not) or use the cursor.
- Object delete captures live and pending DCI IDs before metadata is removed.
- Implementations: SQL (all current variants) and file store. One server setting selects the store for collected DCIs. Computed DCIs are always written to SQL.
- A read merges both stores wherever both have data for the DCI. Same (DCI, timestamp): SQL sample wins. This covers the switch and late samples from before the switch. Clear applies to both.
- While the origin of a DCI is "computed", only SQL is read. Otherwise a file sample could come back when the KPI engine deletes the SQL sample with the same timestamp.
- A bucket for which both stores have data is calculated from the merged raw samples, before any of them expires, and stored in the file aggregates. This result replaces the SQL aggregate of that bucket; the two are never added. If raw samples have already expired, the bucket is reported as incomplete.
- Functions that the file store does not have (delete one sample, recalculate) return an explicit "not supported" result before anything in SQL is changed.
- All readers and writers of idata/tdata in core, webapi and aitools go through it.
- Released first with SQL only, no change for users.
- PerfDataStorageDriver stays as it is: write-only fan-out to external systems.

## 2. Files

### Journal

- Batches: magic, format version, length, CRC, HA term, sequence. Forced to disk once per second. A new segment for each window. A window closes after 2 h or at a size limit, whichever is first.
- Admission checks HACheckFence(). A fenced server writes nothing.
- Replay stops at a torn tail of the last segment. Damage anywhere else is an error: log it, keep the segment, use records before the damage, and record a gap. Contiguous coverage never moves past the damage.

### Memory head

- Samples since the last published file, per DCI, in small chunks with 4-byte time offsets. Measured with a full window of 72M samples: 1.0 GB and 2.7 s replay. A plain vector per DCI needs 3.1 GB and 4.1 s.
- Large values (tables, long text) stay in the journal; memory keeps the offset. Window length and size limit are settings.

### Block

- One DCI, at most one day. Header: codec version, count, first timestamp, nominal interval, decimal scale, flags, length.
- Timestamps: deviation from the nominal interval, bit-packed in groups of 120.
- Values: scaled int64, plain or delta, bit-packed in groups of 120. Raw values only if they differ from transformed values.
- A value that does not format back to the identical text makes the block (or the exceptions in it) use a text encoding.
- Table DCI: same files, payload is the packed form used today.
- Decoder never reads past the block; the file has padding at the end.

### File

- Header (format version, store ID, period, byte order little-endian), blocks, index sorted by (DCI, first timestamp) with 64-bit offsets, footer. CRC on header, index and each block.
- Small file for every 2 h window. Nightly merge makes one file per day. Late samples for a closed day go to an extra small file, merged the next night.
- Publish: temporary file, fsync, rename, fsync directory, manifest update. Journal segments are deleted only after the manifest covers every record in them, including late records for older days.
- Readers pin files; a replaced file is unlinked after the last reader leaves.
- Duplicate (DCI, timestamp): first stored sample stays. The manifest keeps the admission order of files, a merge takes consecutive files oldest first and keeps that order. Reads, counts and aggregates use the same rule after removal of duplicates.
- A new sample is acknowledged as duplicate only if it is in the stored history, not only because its timestamp equals the last one in memory or in raw_dci_values.

### Retention, clear, delete

- Exact cutoff per DCI at read time, from its retention settings.
- New column per DCI "history starts at" (SQL): set only at clear, no limit by default. It applies only to samples in files, which are hidden if older and not merged. SQL rows are deleted at clear as now, so the KPI engine can clear a DCI and write past days again.
- When retention is extended, the old cutoff is stored as the expired-through time, so old samples do not come back from files that were not rewritten yet. It is kept for each tier (raw, hourly, daily) and never moves back: the new value is the later one of the stored value and the old cutoff. For a retention policy it is stored in the same transaction as the change or deletion of the policy.
- Nightly job copies live blocks to a new file when more than 25% of a file is expired or belongs to deleted DCIs. No storage classes.

### Aggregates

- Hourly and daily min/max/avg/count are calculated in the merge and stored in own files with own retention. Recent buckets are calculated from raw samples at read time.
- A late sample or an HA import marks its hour and day as dirty. Dirty buckets are calculated again from complete raw data. When raw data of a day expires, its aggregates are final and never replaced.

## 3. HA

- Separate connection for journal batches. Standby writes its journal first, then feeds the DCI cache from it. This replaces HAChannelFeedDataValue for collected DCIs when the file store is active, so the cache cannot be ahead of stored data. Values that are not stored (skipped by interval, changes only, no retention) still go to the standby as state-only records, because delta calculation needs them.
- Asynchronous. The active never waits for the standby.
- Catch-up: from the last contiguous (term, sequence) if the journal still has it, else compare manifests, copy files, continue with the journal. Coverage is tracked per term.
- After a failover both histories are joined. The returning server sends batches it still has in the journal. Batches already in files cannot be extracted, so files that differ between the servers are merged by (DCI, timestamp). The promoted server is an identified input and its sample wins. The result is published before the returning server replaces its files. New samples are not blocked during this.
- Known inaccuracy: a delta DCI can count one interval twice per failover if the last sample was not replicated.
- KPI days are not settled while a history gap is known for the input window including margins.
- Lease and term stay in the shared SQL database.

## 4. Operation

- Switch to the file store: new samples go to files, older history is read from SQL until it expires (see the merge rule in section 1). No conversion.
- Switch back is possible. The server then reads only SQL, so samples in files are not visible; the server warns.
- Damaged block or file: other data is returned, error is logged, an HA pair copies the file from the peer.
- Disk full: history writes stop, event is posted, monitoring continues. A free-space limit posts an event earlier.
- Backup of files is documented for administrators. The store ID is also in SQL and is checked at start, so files of another database are not attached. nxdbmgr export, migrate and clear warn that file history is not included.

## 5. Tests

- One read test suite for both stores with equal results.
- Crash at every step of publish and merge. Damaged header, index, block, journal interior, torn tail.
- Codec round trip: uint64 counters, trailing zeros, exponent, -0, text.
- HA: standby down for a day, failover with gap, return of the old server, second failover during the join.
- Reads across the switch: last N, buckets, cache load, late samples, duplicates. A bucket with SQL (t, 10) and files (t, 20), (u, 30) has count 2 and average 20.
- Retention extended twice, clear and resync of KPI DCIs.
- Restart and memory with a full window that includes 1% table DCIs.
- Size test on a real idata export before the format is fixed.

## Phases

1. Storage interface with SQL only. No change for users.
2. File store for one server.
3. HA replication. The file store cannot be enabled on an HA cluster before this phase.

## Deferred

- History data source for reports. Recalculation. Delete of one sample.
