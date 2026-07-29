# Task: Build a Parallel Log Analyzer

## Description
Create a second reference CLI that parses large line-oriented log sets and
merges per-file aggregates. It should demonstrate Taskstead with independent
I/O-heavy units and deterministic reduction.

## Background
The duplicate finder emphasizes a staged content pipeline. Log analysis adds a
different practical pattern: many independent inputs produce local summaries
that can be merged without shared hot-path mutation.

## Technical Requirements
1. Accept multiple files or recursively discover files under a directory.
2. Parse a documented common log format into status, byte, and endpoint
   aggregates.
3. Process files as bounded Taskstead tasks with local aggregation.
4. Merge results deterministically and report malformed-line counts.
5. Add fixtures covering valid input, malformed lines, empty files, and read
   failures.

## Dependencies
- Taskstead runtime and standard C++20 library.
- A documented initial log format selected before implementation.

## Implementation Approach
1. Parse each file into a local value object to avoid lock contention.
2. Merge completed summaries in stable input order.
3. Keep parsing independent of filesystem traversal and presentation.

## Acceptance Criteria

1. **Valid Logs Aggregate**
   - Given multiple valid log files
   - When the analyzer processes them
   - Then status, byte, and endpoint totals match the combined input

2. **Malformed Lines Are Counted**
   - Given a mix of valid and invalid records
   - When parsing completes
   - Then valid records contribute to totals and invalid records increment a
     reported malformed count

3. **Output Is Deterministic**
   - Given the same files and options
   - When scans run with different worker counts
   - Then their report ordering and aggregate values are identical

4. **Tests Cover Filesystem Errors**
   - Given an unreadable or missing input
   - When the analyzer runs in tests
   - Then it reports the affected path and does not silently emit partial data

## Metadata
- **Complexity**: Medium
- **Labels**: C++20, logs, aggregation, reference-application
- **Required Skills**: Text parsing, parallel reduction, filesystem testing
