# Task: Build the Duplicate Finder Engine

## Description
Create a dependency-free library pipeline that finds byte-identical files
under a directory using Taskstead for bounded parallel hashing. It provides a
practical example of parallel CPU and filesystem work without trusting hashes
as final proof of equality.

## Background
Duplicate-file discovery naturally separates into recursive discovery,
size-based filtering, content hashing, and exact comparison. Only candidates
sharing a size need hashing, and matching hashes must still be byte-compared to
avoid collision-based false positives.

## Technical Requirements
1. Recursively discover regular files without following directory symlinks.
2. Group files by byte size and hash only groups containing at least two files.
3. Hash candidate files through `taskstead::runtime` and propagate read errors
   with the affected path.
4. Byte-compare matching hash candidates before reporting duplicates.
5. Return duplicate groups and paths in deterministic lexical order.
6. Add filesystem tests for unique files, exact duplicates, empty files,
   same-size differences, nested directories, and unreadable or missing input.

## Dependencies
- Taskstead's C++20 runtime and standard filesystem library.
- A temporary-directory test fixture using only the standard library.

## Implementation Approach
1. Keep discovery, hashing, equality verification, and result normalization as
   separate internal operations.
2. Use a stable non-cryptographic content fingerprint only as a candidate
   filter; exact byte comparison remains authoritative.
3. Expose a small application-level API so the CLI and future tests do not
   depend on command output parsing.

## Acceptance Criteria

1. **Duplicates Are Found**
   - Given identical files in separate nested directories
   - When the engine scans their common root
   - Then it returns one lexically ordered group containing both paths

2. **False Positives Are Excluded**
   - Given different files with the same byte size
   - When the engine scans them
   - Then it reports no duplicate group unless exact bytes match

3. **Empty Files Are Supported**
   - Given two empty regular files
   - When the engine scans their root
   - Then it reports them as duplicates

4. **Failures Are Actionable**
   - Given a missing root or a candidate that cannot be read
   - When the engine scans
   - Then it throws an error that identifies the affected path

5. **Tests Are Dependency-Free**
   - Given a normal Taskstead test build
   - When CTest runs
   - Then duplicate finder filesystem tests pass without network or
     third-party test libraries

## Metadata
- **Complexity**: Medium
- **Labels**: C++20, filesystem, hashing, reference-application
- **Required Skills**: C++ filesystem, parallel pipelines, integration testing
