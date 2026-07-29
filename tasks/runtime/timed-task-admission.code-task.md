# Task: Add Timed Task Admission

## Description
Allow producers to place a time bound on blocking queue admission. Timed
admission gives request-driven systems a way to preserve latency budgets
without switching all submissions to immediate rejection.

## Background
Taskstead currently offers only indefinite blocking or immediate rejection
when its bounded queue is full. Services and interactive applications often
need a middle option that waits briefly before shedding work.

## Technical Requirements
1. Add a submission API that accepts an absolute deadline or relative timeout.
2. Distinguish admission timeout from runtime shutdown and immediate overload.
3. Never accept the task after the requested admission deadline has expired.
4. Preserve inline nested-submission deadlock avoidance.
5. Cover admission success, timeout, shutdown races, and nested submission.

## Dependencies
- Existing queue capacity condition variable and lifecycle state.
- A reviewed public API design compatible with C++20 clocks and durations.

## Implementation Approach
1. Introduce one timeout-specific exception and a duration-based convenience
   API backed by an absolute steady-clock deadline.
2. Reuse the existing enqueue path with a deadline-aware wait strategy.
3. Make lifecycle transitions win promptly over further waiting.

## Acceptance Criteria

1. **Capacity Before Deadline**
   - Given a full queue and a future admission deadline
   - When capacity becomes available before the deadline
   - Then the task is accepted and its future settles normally

2. **Deadline Expires**
   - Given a full queue that remains full
   - When the admission deadline passes
   - Then submission throws the timeout-specific exception and no task runs

3. **Shutdown Interrupts Waiting**
   - Given a producer waiting for timed admission
   - When runtime shutdown starts
   - Then the producer wakes and receives `runtime_stopped`

4. **Nested Submission Remains Safe**
   - Given a runtime worker submitting to its own saturated runtime
   - When it uses timed admission
   - Then the nested task executes inline without waiting for queue capacity

## Metadata
- **Complexity**: Medium
- **Labels**: C++20, backpressure, API, latency
- **Required Skills**: C++ chrono, condition variables, API design
