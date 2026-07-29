#include <cstdint>
#include <iostream>
#include <numeric>
#include <stop_token>
#include <vector>

#include "afon/runtime.hpp"

int main() {
  afon::runtime runtime({
      .workers = 4,
      .queue_capacity = 16,
  });

  std::vector<std::uint64_t> input(20);
  std::iota(input.begin(), input.end(), 1);

  const auto squares =
      runtime.parallel_map(input, [](std::stop_token stop, std::uint64_t value) {
        if (stop.stop_requested()) {
          throw afon::task_cancelled{};
        }
        return value * value;
      });

  for (const auto value : squares) {
    std::cout << value << '\n';
  }

  runtime.shutdown(afon::shutdown_mode::drain);
}
