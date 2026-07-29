#include <chrono>
#include <csignal>
#include <iostream>
#include <stop_token>
#include <string_view>
#include <thread>
#include <vector>

#include "taskstead_dupes/cli.hpp"

namespace {

using namespace std::chrono_literals;

volatile std::sig_atomic_t interrupt_requested = 0;

void handle_interrupt(int) { interrupt_requested = 1; }

}  // namespace

int main(int argc, char* argv[]) {
  std::vector<std::string_view> arguments;
  arguments.reserve(static_cast<std::size_t>(argc > 0 ? argc - 1 : 0));
  for (int index = 1; index < argc; ++index) {
    arguments.emplace_back(argv[index]);
  }

  interrupt_requested = 0;
  const auto previous_handler = std::signal(SIGINT, handle_interrupt);
  std::stop_source stop_source;
  std::jthread interrupt_monitor([&](std::stop_token monitor_stop) {
    while (!monitor_stop.stop_requested()) {
      if (interrupt_requested != 0) {
        stop_source.request_stop();
        return;
      }
      std::this_thread::sleep_for(10ms);
    }
  });

  const auto exit_code = taskstead_dupes::run(
      arguments, std::cout, std::cerr, stop_source.get_token());
  interrupt_monitor.request_stop();
  interrupt_monitor.join();
  if (previous_handler != SIG_ERR) {
    std::signal(SIGINT, previous_handler);
  }
  return exit_code;
}
