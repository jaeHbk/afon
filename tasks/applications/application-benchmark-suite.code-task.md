# Task: Add an Application Benchmark Suite

## Description
Measure how the reference applications scale across worker counts, queue sizes,
file counts, and file sizes. The suite should convert examples into actionable
runtime-sizing guidance.

## Background
Microbenchmarks describe scheduler overhead but not whole-application effects
such as storage contention, retained results, and candidate filtering. Practical
datasets are needed to explain when additional concurrency helps or hurts.

## Technical Requirements
1. Generate deterministic synthetic datasets for duplicate finding and log
   analysis.
2. Measure elapsed time, peak queued work, peak active work, and processed
   bytes.
3. Cover small-file, large-file, mostly-unique, and duplicate-heavy profiles.
4. Emit stable CSV suitable for comparison across configurations.
5. Document dataset generation, cache effects, and safe interpretation.

## Dependencies
- Completed reference applications.
- Runtime high-water statistics from the runtime improvement branch.

## Implementation Approach
1. Add a reproducible dataset generator with explicit seed and profile options.
2. Invoke application-level APIs directly to avoid process startup noise.
3. Record raw observations and system metadata without asserting universal
   performance thresholds.

## Acceptance Criteria

1. **Datasets Are Reproducible**
   - Given the same profile, size, and seed
   - When datasets are generated twice
   - Then their paths and contents are identical

2. **Configurations Are Comparable**
   - Given a dataset and a list of runtime dimensions
   - When the suite runs
   - Then each configuration emits a row with the same measurement fields

3. **Workload Profiles Differ**
   - Given all documented profiles
   - When their generated datasets are inspected
   - Then each has the specified file-size and duplication characteristics

4. **Measurements Are Validated**
   - Given a completed benchmark case
   - When its result is recorded
   - Then application output is checked for expected counts before timing is
     accepted

## Metadata
- **Complexity**: Medium
- **Labels**: benchmarks, applications, scaling, documentation
- **Required Skills**: Benchmark design, filesystem workloads, data analysis
