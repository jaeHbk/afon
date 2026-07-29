# Task: Add Comparative Runtime Benchmarks

## Description
Expand benchmarks to quantify Taskstead's scheduling overhead, saturation
behavior, and memory characteristics against simple baselines. The results
should guide runtime changes and help users choose appropriate workloads.

## Background
The current throughput benchmark reports a single Taskstead path. Without
baselines, workload variation, or machine-readable output, performance changes
cannot be interpreted reliably.

## Technical Requirements
1. Benchmark direct execution, Taskstead submission, and a standard-library
   baseline over identical workloads.
2. Include no-op, CPU-bound, and short blocking workload profiles.
3. Measure throughput and wall-clock latency at multiple worker and queue sizes.
4. Emit stable CSV output with environment and configuration metadata.
5. Document a repeatable local benchmark procedure and interpretation limits.

## Dependencies
- Existing optional benchmark target.
- C++20 standard library only; no dependency may leak into public headers.

## Implementation Approach
1. Build a small benchmark harness around repeatable warm-up and measured
   iterations.
2. Separate workload generation from executor adapters.
3. Report raw observations instead of embedding platform-specific thresholds in
   correctness tests.

## Acceptance Criteria

1. **Executor Comparison**
   - Given one benchmark workload and configuration
   - When the benchmark runs
   - Then it reports comparable observations for direct, standard-library, and
     Taskstead execution where each is applicable

2. **Workload Coverage**
   - Given the benchmark binary
   - When all profiles are selected
   - Then no-op, CPU-bound, and short blocking cases execute

3. **Machine-Readable Results**
   - Given a completed benchmark run
   - When its CSV output is parsed
   - Then every row has stable columns identifying environment, workload,
     executor, configuration, and measurements

4. **Correctness Guard**
   - Given any benchmark executor
   - When a measured iteration finishes
   - Then the harness verifies that the expected amount of work completed

## Metadata
- **Complexity**: Medium
- **Labels**: C++20, benchmarks, performance, documentation
- **Required Skills**: Performance measurement, CMake, statistical reasoning
