# Taskstead Development Guide

## Scope

Taskstead is a C++20 bounded task runtime. Keep the public interface focused on
task submission, structured scopes, bulk parallel operations, and lifecycle
control. Queueing and worker strategies are implementation details.

## Conventions

- Preserve C++20 compatibility.
- Keep public headers free of third-party dependencies.
- Do not add scheduling policies without at least two demonstrated uses.
- Cancellation is cooperative; never claim that running callables are forcibly
  stopped.
- Every accepted task must settle its future exactly once.

## Testing

Run the complete validation suite after behavioral changes:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --install build --prefix /tmp/taskstead-install
```

Concurrency changes must also pass the Debug test build. Run ThreadSanitizer
when the host compiler and runtime support it.
