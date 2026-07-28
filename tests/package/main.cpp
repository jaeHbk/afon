#include <taskstead/runtime.hpp>

int main() {
  taskstead::runtime runtime({.workers = 2, .queue_capacity = 4});
  auto result = runtime.submit([] { return 42; });
  runtime.shutdown(taskstead::shutdown_mode::drain);
  return result.get() == 42 ? 0 : 1;
}
