# Task: Add Linux Sanitizer CI

## Description
Run sanitizer builds in continuous integration and update pinned GitHub
Actions to their current major version. This catches memory defects and data
races before runtime changes are merged.

## Background
The existing CI matrix builds, tests, installs, and consumes Taskstead on three
operating systems, but it has no sanitizer coverage. Concurrency behavior is
especially vulnerable to regressions that ordinary tests may not expose.

## Technical Requirements
1. Upgrade `actions/checkout` from major version 4 to major version 5.
2. Add an Ubuntu AddressSanitizer and UndefinedBehaviorSanitizer job.
3. Add an Ubuntu ThreadSanitizer job.
4. Build and run tests in Debug mode with sanitizer instrumentation enabled.
5. Keep the existing cross-platform build and package-consumer matrix intact.

## Dependencies
- GitHub-hosted Ubuntu runners with GCC or Clang sanitizer support.
- Existing CMake test targets.

## Implementation Approach
1. Add separate sanitizer jobs so failures identify the affected runtime.
2. Pass compiler and linker sanitizer flags at configure time without changing
   installed target interfaces.
3. Use strict sanitizer environment options so detected defects fail the job.

## Acceptance Criteria

1. **Action Version Is Current**
   - Given the CI workflow
   - When action references are inspected
   - Then checkout uses `actions/checkout@v5`

2. **Memory Sanitizers Run**
   - Given a pull request on GitHub
   - When the sanitizer workflow executes
   - Then an Ubuntu Debug build runs all tests with address and undefined
     behavior sanitizers enabled

3. **Thread Sanitizer Runs**
   - Given a pull request on GitHub
   - When the sanitizer workflow executes
   - Then a separate Ubuntu Debug build runs all tests with ThreadSanitizer
     enabled

4. **Existing Coverage Remains**
   - Given any push or pull request
   - When CI executes
   - Then Release build, test, install, and package-consumer checks still run on
     Linux, macOS, and Windows

## Metadata
- **Complexity**: Low
- **Labels**: CI, GitHub-Actions, sanitizers, concurrency
- **Required Skills**: CMake, GitHub Actions, C++ sanitizers
