# Task: Add Structured Scope Deadlines

## Description
Add cooperative deadlines to structured scopes so related child tasks share a
time budget and remain joined before control returns. This enables bounded
workflows without weakening Taskstead's lifetime guarantees.

## Background
Scopes already propagate explicit stop requests and sibling failure. Callers
must currently arrange their own timer to request that stop when an operation
has a deadline.

## Technical Requirements
1. Add a scoped execution API that accepts an absolute steady-clock deadline.
2. Request the scope stop token when the deadline expires.
3. Continue joining all accepted children before returning or throwing.
4. Define deterministic precedence among body errors, child errors, and
   deadline expiration.
5. Avoid creating one permanent timer thread per runtime or task.

## Dependencies
- Existing `scope_state`, stop propagation, and `runtime::run` behavior.
- Completion of a public API and error-precedence design review.

## Implementation Approach
1. Represent deadline expiration as another cooperative scope stop source.
2. Use a bounded timer mechanism whose ownership cannot outlive the scope
   state.
3. Test with synchronization gates rather than sleep-only timing assumptions.

## Acceptance Criteria

1. **Deadline Requests Stop**
   - Given a child that observes its scope stop token
   - When the scope deadline expires
   - Then the child observes a stop request and the scoped operation reports
     deadline expiration

2. **Fast Work Completes**
   - Given all scoped work finishes before its deadline
   - When the body returns
   - Then results and exception behavior match ordinary `runtime::run`

3. **Children Are Joined**
   - Given a child takes time to finish cleanup after observing cancellation
   - When the deadline expires
   - Then the deadline API does not return until that child settles

4. **Error Precedence Is Stable**
   - Given deadline expiration races with a task failure
   - When the scope completes
   - Then the documented precedence rule determines the reported exception

## Metadata
- **Complexity**: High
- **Labels**: C++20, structured-concurrency, deadlines, cancellation
- **Required Skills**: Concurrent API design, stop tokens, deterministic testing
