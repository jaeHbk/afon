# Runtime Improvement Backlog

This backlog improves Taskstead's observability, memory behavior, resilience,
and performance evidence without exposing its queue or worker implementation.

| ID | Priority | Status | Task | Outcome |
| --- | --- | --- | --- | --- |
| RUN-001 | P0 | Completed | [Runtime high-water statistics](runtime-high-water-statistics.code-task.md) | Report peak queued and active work. |
| RUN-002 | P0 | Completed | [Bound bulk-operation state](bounded-bulk-operation-state.code-task.md) | Keep bulk helper memory proportional to runtime capacity. |
| RUN-003 | P0 | Completed | [Linux sanitizer CI](linux-sanitizer-ci.code-task.md) | Continuously check memory and concurrency safety. |
| RUN-004 | P1 | Completed | [Timed task admission](timed-task-admission.code-task.md) | Bound how long producers wait for queue capacity. |
| RUN-005 | P1 | Completed | [Comparative runtime benchmarks](comparative-runtime-benchmarks.code-task.md) | Quantify overhead and saturation behavior. |
| RUN-006 | P2 | Planned | [Structured scope deadlines](structured-scope-deadlines.code-task.md) | Add cooperative time budgets to task groups. |

Tasks are ordered by dependency and user value. A task is complete only when
its acceptance criteria and validation commands pass.
