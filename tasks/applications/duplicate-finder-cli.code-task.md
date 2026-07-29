# Task: Ship the Duplicate Finder CLI

## Description
Package the duplicate finder engine as `taskstead-dupes` with predictable
configuration, output, and exit behavior. The executable should be useful
directly and serve as a clear Taskstead integration example.

## Background
A library pipeline alone does not demonstrate argument validation, runtime
sizing, user-facing errors, or packaging. A stable command contract also makes
the application suitable for shell automation.

## Technical Requirements
1. Accept one root path plus `--workers` and `--queue-capacity` options.
2. Provide `--help`, reject unknown or malformed arguments, and reject zero
   numeric values.
3. Print duplicate groups and summary counts in deterministic plain text.
4. Return distinct success, usage-error, and scan-error exit codes.
5. Add the application and its tests behind a top-level CMake option.
6. Document build, invocation, output, limitations, and runtime tuning.

## Dependencies
- Completion of the duplicate finder engine task.
- Existing Taskstead CMake target and README.

## Implementation Approach
1. Keep argument parsing and report formatting independent from `main` so they
   can be tested without spawning subprocesses.
2. Use explicit numeric parsing with complete-input validation.
3. Add an application README and a short root README link to the practical
   example.

## Acceptance Criteria

1. **Configured Scan Works**
   - Given a directory with known duplicate groups
   - When `taskstead-dupes --workers 2 --queue-capacity 8 <root>` runs
   - Then it prints stable groups and exits successfully

2. **No Duplicates Is Successful**
   - Given a directory containing only unique files
   - When the CLI scans it
   - Then the summary reports zero groups and the process exits successfully

3. **Invalid Arguments Are Rejected**
   - Given an unknown option, missing root, extra root, or invalid numeric value
   - When arguments are parsed
   - Then usage text is shown and the usage-error exit code is returned

4. **Scan Errors Are Distinct**
   - Given a root that cannot be scanned
   - When the CLI runs
   - Then the path-specific error is written to standard error and the
     scan-error exit code is returned

5. **CMake Integration Is Optional**
   - Given a default top-level build and a build with applications disabled
   - When each build is configured
   - Then the first includes the CLI and its tests while the second builds the
     core library without application targets

## Metadata
- **Complexity**: Medium
- **Labels**: C++20, CLI, CMake, documentation
- **Required Skills**: Command-line UX, CMake, integration testing
