# Task: Add Duplicate Finder Progress and Cancellation

## Description
Make long duplicate scans observable and cooperatively cancellable from the
terminal. Users should be able to interrupt work promptly while the application
still joins accepted tasks and exits cleanly.

## Background
The first duplicate finder version is batch-oriented. Large trees need progress
feedback, and Ctrl-C should exercise Taskstead's stop-token contract instead of
terminating during active filesystem work.

## Technical Requirements
1. Report discovered, hashed, and verified file counts at a bounded refresh
   rate.
2. Translate Ctrl-C into a cooperative stop request without unsafe signal
   handler behavior.
3. Check cancellation between filesystem reads and during large-file hashing.
4. Join all accepted tasks before returning a cancellation exit code.
5. Add deterministic tests using programmatic stop requests.

## Dependencies
- Duplicate finder engine and CLI.
- Existing Taskstead stop-token and structured scope behavior.

## Implementation Approach
1. Introduce an engine progress callback and caller-provided stop token.
2. Let the signal handler set only a signal-safe flag; poll it from normal
   execution before requesting Taskstead cancellation.
3. Keep progress rendering separate from counters and scan logic.

## Acceptance Criteria

1. **Progress Advances**
   - Given a scan with multiple candidate files
   - When discovery, hashing, and verification proceed
   - Then progress snapshots expose monotonic stage counts

2. **Cancellation Stops New Work**
   - Given a scan with queued candidates
   - When cancellation is requested
   - Then no further candidates are admitted and running hashes observe stop

3. **Accepted Work Is Joined**
   - Given tasks are active when cancellation occurs
   - When the scan function returns
   - Then every accepted task has settled

4. **Ctrl-C Has Stable Exit Behavior**
   - Given the CLI is scanning
   - When the user sends one interrupt
   - Then the application exits through its documented cancellation code

## Metadata
- **Complexity**: High
- **Labels**: C++20, cancellation, signals, CLI
- **Required Skills**: Stop tokens, POSIX and Windows signal behavior, concurrency testing
