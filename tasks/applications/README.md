# Practical Application Backlog

This backlog turns Taskstead's runtime guarantees into complete command-line
tools. Each application should demonstrate bounded admission, structured task
lifetimes, cancellation, and measurable behavior rather than acting as a toy
snippet.

| ID | Priority | Status | Task | Outcome |
| --- | --- | --- | --- | --- |
| APP-001 | P0 | Completed | [Duplicate finder engine](duplicate-finder-engine.code-task.md) | Discover and verify duplicate files through a bounded parallel pipeline. |
| APP-002 | P0 | Completed | [Duplicate finder CLI](duplicate-finder-cli.code-task.md) | Ship a usable, documented `taskstead-dupes` executable. |
| APP-003 | P1 | Completed | [Duplicate finder progress and cancellation](duplicate-finder-progress-cancellation.code-task.md) | Support long interactive scans and Ctrl-C. |
| APP-004 | P1 | Completed | [Parallel log analyzer](parallel-log-analyzer.code-task.md) | Aggregate large line-oriented logs with bounded work. |
| APP-005 | P2 | Planned | [Content verification manifests](content-verification-manifests.code-task.md) | Build and verify reproducible directory integrity manifests. |
| APP-006 | P2 | Planned | [Application benchmark suite](application-benchmark-suite.code-task.md) | Measure practical scaling, memory, and queue sizing. |

APP-001 and APP-002 form the first end-to-end reference application. Later
tasks build on the patterns and measurements established there.
