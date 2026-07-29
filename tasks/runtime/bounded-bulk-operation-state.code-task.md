# Task: Bound Bulk-Operation State

## Description
Prevent `parallel_map` and `parallel_for_each` from retaining one future for
every input element. Bulk operations should remain usable for very large or
single-pass ranges while preserving their current result and failure contracts.

## Background
The bounded runtime queue applies backpressure to submitted tasks, but the bulk
helpers currently append every accepted future to a vector. As tasks finish,
their ready futures remain retained until all input has been submitted.

## Technical Requirements
1. Limit unsettled or retained future handles to a window derived from the
   runtime's worker count and queue capacity.
2. Preserve ordered output from `parallel_map`.
3. Preserve joined completion and exception propagation for both helpers.
4. Support input ranges whose size is not known in advance.
5. Add tests that prove the retained handle count stays bounded under load.

## Dependencies
- Existing structured `scope`, submission backpressure, and bulk helper APIs.
- Runtime dimension accessors `worker_count()` and `queue_capacity()`.

## Implementation Approach
1. Submit work in bounded batches through the existing structured scope.
2. Consume each batch before admitting another batch, moving mapped values into
   their final ordered result as futures settle.
3. Instrument test-only value lifetimes or task gates to verify the bound
   without exposing scheduler internals.

## Acceptance Criteria

1. **Map Order Is Preserved**
   - Given tasks that complete in a different order from their input
   - When `parallel_map` processes the range in multiple windows
   - Then the returned values remain in input order

2. **Retained State Is Bounded**
   - Given an input much larger than the runtime queue and worker counts
   - When either bulk helper processes it
   - Then retained per-task result state never grows with the full input size

3. **Single-Pass Input Works**
   - Given a valid C++20 input range with no precomputed size
   - When a bulk helper consumes that range
   - Then each element is processed exactly once

4. **Failures Still Join**
   - Given one bulk task that throws while sibling tasks are in flight
   - When the helper exits
   - Then it waits for accepted siblings to settle and rethrows the task error

## Metadata
- **Complexity**: Medium
- **Labels**: C++20, concurrency, memory, bulk-operations
- **Required Skills**: C++ ranges, futures, structured concurrency testing
