#include <chrono>
#include <cstddef>
#include <iostream>
#include <vector>

#include "taskstead/runtime.hpp"

int main() {
  constexpr std::size_t task_count = 100'000;
  taskstead::runtime runtime({
      .workers = 0,
      .queue_capacity = 4096,
  });

  const auto started = std::chrono::steady_clock::now();

  std::vector<std::future<std::size_t>> results;
  results.reserve(task_count);
  for (std::size_t index = 0; index < task_count; ++index) {
    results.push_back(runtime.submit([index] { return index + 1; }));
  }

  std::size_t checksum = 0;
  for (auto& result : results) {
    checksum += result.get();
  }

  runtime.shutdown(taskstead::shutdown_mode::drain);
  const auto elapsed = std::chrono::steady_clock::now() - started;
  const auto seconds = std::chrono::duration<double>(elapsed).count();

  std::cout << "tasks: " << task_count << '\n'
            << "workers: " << runtime.worker_count() << '\n'
            << "tasks/second: " << static_cast<double>(task_count) / seconds << '\n'
            << "checksum: " << checksum << '\n';
}
