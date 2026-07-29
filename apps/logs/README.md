# taskstead-logs

`taskstead-logs` recursively discovers log files, parses each file in an
independent Taskstead task, and deterministically merges local aggregates. It
reports response statuses, request endpoints, response bytes, and malformed
line counts without shared mutation in the parsing hot path.

## Input Format

The initial format is the Common Log Format:

```text
host ident user [day/month/year:time zone] "METHOD /path HTTP/version" status bytes
```

Example:

```text
127.0.0.1 - frank [10/Oct/2000:13:55:36 -0700] "GET /index.html HTTP/1.0" 200 2326
```

The byte field may be `-`, which is counted as zero. Lines with missing fields,
an invalid HTTP request, a status outside 100-599, invalid bytes, or additional
fields are counted as malformed.

## Build

From the Taskstead repository root:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target taskstead_logs_cli --parallel
```

## Use

```sh
taskstead-logs [options] <file-or-directory>...

Options:
  --workers <count>         Worker threads (default: hardware)
  --queue-capacity <count>  Maximum queued tasks (default: 1024)
  -h, --help                Show help
```

Directories are traversed recursively without following symlinks. Inputs are
normalized, lexically sorted, and deduplicated before processing.

Example output:

```text
summary files=2 lines=1500 valid=1492 malformed=8 bytes=948201
status code=200 requests=1400
status code=404 requests=92
endpoint requests=1200 path="/health"
endpoint requests=292 path="/orders"
```

Status codes and endpoints are sorted, so output does not depend on worker
count or task completion order. Exit codes are `0` for success, `1` for an
analysis/read error, and `2` for invalid command-line use. A read failure aborts
the report rather than emitting partial aggregates.
