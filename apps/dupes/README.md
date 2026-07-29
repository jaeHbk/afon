# taskstead-dupes

`taskstead-dupes` finds byte-identical regular files below one directory. It is
a practical Taskstead pipeline:

1. Discover regular files recursively without following symlinks.
2. Discard file-size groups that cannot contain duplicates.
3. Hash remaining candidates in parallel through a bounded Taskstead runtime.
4. Byte-compare matching fingerprints before reporting a duplicate.

The FNV-1a fingerprint is only a fast candidate filter. Exact comparison is the
source of truth, so a fingerprint collision cannot create a false duplicate.

## Build

From the Taskstead repository root:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target taskstead_dupes_cli --parallel
```

The executable is `build/apps/dupes/taskstead-dupes` on single-configuration
generators. Reference applications can be disabled with
`-DTASKSTEAD_BUILD_APPLICATIONS=OFF`.

## Use

```sh
taskstead-dupes [options] <root>

Options:
  --workers <count>         Worker threads (default: hardware)
  --queue-capacity <count>  Maximum queued tasks (default: 1024)
  --progress                Report scan progress to standard error
  -h, --help                Show help
```

Example output:

```text
duplicate-set bytes=1048576 files=2
  "/data/archive/report.bin"
  "/data/current/report.bin"
summary files=82 hashed=17 duplicate_sets=1 duplicate_files=2
```

Groups and paths are lexically ordered. Paths are quoted, and backslashes,
quotes, tabs, carriage returns, and newlines are escaped.

Progress lines contain monotonic discovered, hashed, and byte-verified file
counts and are rate-limited to ten updates per second plus a final snapshot.

Pressing Ctrl-C requests cooperative cancellation. Hashing checks the request
between file chunks, no new batch is admitted after the request is observed,
and all accepted work is joined before exit. Exit codes are `0` for a completed
scan, `1` for a scan/runtime error, `2` for invalid command-line use, and `130`
for cancellation.

## Runtime Tuning

Hashing regular files mixes storage reads and CPU work. Start with the default
worker count, then reduce `--workers` on rotational or remote storage if
concurrent reads reduce throughput. `--queue-capacity` controls waiting work,
not active workers; a value from one to four times the worker count is a useful
starting range for this application.

The scan is a point-in-time best effort. It reports an error if a candidate's
size changes while being hashed, but concurrent filesystem mutation can still
change results after a file has been read.
