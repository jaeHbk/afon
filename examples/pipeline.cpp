#include <cstdint>
#include <iostream>
#include <numeric>
#include <stop_token>
#include <vector>

#include "taskstead/runtime.hpp"

int main() {
  taskstead::runtime runtime({
      .workers = 4,
      .queue_capacity = 16,
  });

  std::vector<std::uint64_t> input(20);
  std::iota(input.begin(), input.end(), 1);

  const auto squares =
      runtime.parallel_map(input, [](std::stop_token stop, std::uint64_t value) {
        if (stop.stop_requested()) {
          throw taskstead::task_cancelled{};
        }
        return value * value;
      });

  for (const auto value : squares) {
    std::cout << value << '\n';
  }

  runtime.shutdown(taskstead::shutdown_mode::drain);
}
