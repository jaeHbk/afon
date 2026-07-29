# Task: Build Content Verification Manifests

## Description
Add a tool that creates and verifies deterministic content manifests for a
directory tree. This applies Taskstead to backup validation, artifact transfer,
and reproducible integrity checks.

## Background
The duplicate finder already needs parallel file hashing and deterministic path
handling. A manifest workflow can reuse those application patterns while
requiring a durable, safely parsed output format.

## Technical Requirements
1. Create a manifest containing normalized relative paths, sizes, and strong
   content digests for regular files.
2. Verify added, removed, changed, and unreadable files against a manifest.
3. Define unambiguous escaping or structured encoding for unusual path names.
4. Produce byte-for-byte deterministic manifests for unchanged trees.
5. Add tests for spaces, non-ASCII paths, empty files, modifications, and
   malformed manifests.

## Dependencies
- A reviewed strong-digest implementation or dependency policy.
- Duplicate finder filesystem pipeline patterns.

## Implementation Approach
1. Share only mature discovery and read utilities instead of coupling the two
   CLIs.
2. Sort normalized records before serialization.
3. Parse manifests into validated records before starting verification work.

## Acceptance Criteria

1. **Manifest Is Reproducible**
   - Given an unchanged directory tree
   - When manifests are generated with different worker counts
   - Then their bytes are identical

2. **Changes Are Classified**
   - Given files that were added, removed, and modified after generation
   - When verification runs
   - Then each path appears under the correct classification

3. **Path Encoding Round-Trips**
   - Given supported unusual path names
   - When a manifest is written and read
   - Then every relative path is recovered without ambiguity

4. **Malformed Input Is Rejected**
   - Given a truncated or invalid manifest
   - When verification begins
   - Then it fails before reporting a successful integrity check

## Metadata
- **Complexity**: High
- **Labels**: C++20, integrity, hashing, serialization
- **Required Skills**: Secure hashing, file formats, cross-platform filesystem behavior
