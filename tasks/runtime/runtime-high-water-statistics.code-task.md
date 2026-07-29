# Task: Add Runtime High-Water Statistics

## Description
Expose peak queue depth and peak active worker counts in runtime snapshots.
These values let operators size runtimes from observed demand instead of only
seeing a transient current state.

## Background
`runtime_stats` currently reports cumulative outcomes plus current queued and
active counts. Those instantaneous values cannot show whether a queue was
previously saturated or how much concurrency a workload reached.

## Technical Requirements
1. Add `peak_queued` and `peak_active` fields to `taskstead::runtime_stats`.
2. Update each high-water value while holding the runtime state mutex.
3. Count inline nested execution as active work.
4. Keep high-water values monotonic for the lifetime of a runtime.
5. Add deterministic tests for queued, worker-active, and inline-active peaks.

## Dependencies
- Existing `runtime_stats`, queue admission, and worker bookkeeping.
- C++20 standard library only.

## Implementation Approach
1. Extend the public snapshot type without changing existing field semantics.
2. Update peaks at the same state transitions that change queue depth or active
   count, then expose them through `runtime::stats()`.
3. Use synchronization gates in tests so expected peaks do not depend on
   scheduler timing.

## Acceptance Criteria

1. **Queue Peak Is Recorded**
   - Given a runtime whose only worker is blocked
   - When multiple accepted tasks wait in its queue
   - Then `peak_queued` equals the greatest observed queue depth

2. **Active Peak Is Recorded**
   - Given a runtime with multiple workers
   - When enough tasks execute concurrently to occupy them
   - Then `peak_active` reports that concurrent active count

3. **Peaks Do Not Decrease**
   - Given a runtime that has drained previously queued and active tasks
   - When a later statistics snapshot is taken
   - Then both peak values retain their earlier high-water marks

4. **Nested Work Is Included**
   - Given a worker that submits a nested task to the same runtime
   - When the nested task executes inline
   - Then the active high-water mark includes both outer and nested execution

## Metadata
- **Complexity**: Low
- **Labels**: C++20, observability, runtime, tests
- **Required Skills**: C++ concurrency, deterministic concurrency testing
