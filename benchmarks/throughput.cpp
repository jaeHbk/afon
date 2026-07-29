#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "taskstead/runtime.hpp"

namespace {

using clock_type = std::chrono::steady_clock;
using namespace std::chrono_literals;

enum class workload {
  noop,
  cpu,
  blocking,
};

struct benchmark_options {
  std::size_t tasks = 256;
  std::size_t iterations = 3;
  bool show_help = false;
};

struct measurement {
  std::uint64_t checksum = 0;
  std::uint64_t elapsed_ns = 0;
  std::size_t peak_queued = 0;
  std::size_t peak_active = 0;
};

[[nodiscard]] auto parse_positive_size(std::string_view text,
                                       std::string_view option)
    -> std::size_t {
  std::size_t value = 0;
  const auto* begin = text.data();
  const auto* end = begin + text.size();
  const auto [position, error] = std::from_chars(begin, end, value);
  if (text.empty() || error != std::errc{} || position != end || value == 0) {
    throw std::invalid_argument(std::string(option) +
                                " requires a positive integer");
  }
  return value;
}

[[nodiscard]] auto parse_options(int argc, char* argv[]) -> benchmark_options {
  benchmark_options options;

  for (int index = 1; index < argc; ++index) {
    const std::string_view argument(argv[index]);
    if (argument == "--help" || argument == "-h") {
      options.show_help = true;
      return options;
    }

    auto parse_option = [&](std::string_view name,
                            std::size_t& destination) -> bool {
      if (argument == name) {
        if (index + 1 >= argc) {
          throw std::invalid_argument(std::string(name) + " requires a value");
        }
        destination = parse_positive_size(argv[++index], name);
        return true;
      }

      const std::string prefix = std::string(name) + "=";
      if (argument.starts_with(prefix)) {
        destination =
            parse_positive_size(argument.substr(prefix.size()), name);
        return true;
      }
      return false;
    };

    if (parse_option("--tasks", options.tasks) ||
        parse_option("--iterations", options.iterations)) {
      continue;
    }
    throw std::invalid_argument("unknown option: " + std::string(argument));
  }

  return options;
}

[[nodiscard]] auto usage() -> std::string_view {
  return "Usage: taskstead_throughput_benchmark [options]\n"
         "\n"
         "Options:\n"
         "  --tasks <count>       Tasks per observation (default: 256)\n"
         "  --iterations <count>  Measured observations (default: 3)\n"
         "  -h, --help            Show this help\n";
}

[[nodiscard]] auto workload_name(workload selected) -> std::string_view {
  switch (selected) {
    case workload::noop:
      return "noop";
    case workload::cpu:
      return "cpu";
    case workload::blocking:
      return "blocking";
  }
  return "unknown";
}

[[nodiscard]] auto platform_name() -> std::string_view {
#if defined(_WIN32)
  return "windows";
#elif defined(__APPLE__)
  return "macos";
#elif defined(__linux__)
  return "linux";
#else
  return "unknown";
#endif
}

[[nodiscard]] auto compiler_name() -> std::string {
#if defined(__clang__)
  return "clang-" + std::to_string(__clang_major__) + "." +
         std::to_string(__clang_minor__);
#elif defined(__GNUC__)
  return "gcc-" + std::to_string(__GNUC__) + "." +
         std::to_string(__GNUC_MINOR__);
#elif defined(_MSC_VER)
  return "msvc-" + std::to_string(_MSC_VER);
#else
  return "unknown";
#endif
}

[[nodiscard]] auto expected_value(workload selected, std::size_t index)
    -> std::uint64_t {
  std::uint64_t value = static_cast<std::uint64_t>(index) + 1;
  if (selected != workload::cpu) {
    return value;
  }

  for (std::uint64_t round = 0; round < 256; ++round) {
    value ^= value << 13;
    value ^= value >> 7;
    value ^= value << 17;
    value += round + 0x9e3779b97f4a7c15ULL;
  }
  return value;
}

[[nodiscard]] auto perform_work(workload selected, std::size_t index)
    -> std::uint64_t {
  if (selected == workload::blocking) {
    std::this_thread::sleep_for(100us);
  } else if (selected == workload::noop) {
    std::atomic_signal_fence(std::memory_order_seq_cst);
  }
  return expected_value(selected, index);
}

[[nodiscard]] auto expected_checksum(workload selected, std::size_t tasks)
    -> std::uint64_t {
  std::uint64_t checksum = 0;
  for (std::size_t index = 0; index < tasks; ++index) {
    checksum += expected_value(selected, index);
  }
  return checksum;
}

template <class Function>
[[nodiscard]] auto measure(Function&& function) -> measurement {
  const auto started = clock_type::now();
  measurement result = std::forward<Function>(function)();
  const auto elapsed = clock_type::now() - started;
  result.elapsed_ns = static_cast<std::uint64_t>(
      std::max<std::int64_t>(
          1, std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed)
                 .count()));
  return result;
}

[[nodiscard]] auto run_direct(workload selected, std::size_t tasks)
    -> measurement {
  return measure([&] {
    measurement result;
    for (std::size_t index = 0; index < tasks; ++index) {
      result.checksum += perform_work(selected, index);
    }
    return result;
  });
}

[[nodiscard]] auto run_std_async(workload selected, std::size_t tasks)
    -> measurement {
  return measure([&] {
    std::vector<std::future<std::uint64_t>> futures;
    futures.reserve(tasks);
    for (std::size_t index = 0; index < tasks; ++index) {
      futures.push_back(std::async(std::launch::async, [selected, index] {
        return perform_work(selected, index);
      }));
    }

    measurement result;
    for (auto& future : futures) {
      result.checksum += future.get();
    }
    return result;
  });
}

[[nodiscard]] auto run_taskstead(workload selected, std::size_t tasks,
                                 std::size_t workers,
                                 std::size_t queue_capacity) -> measurement {
  taskstead::runtime runtime({
      .workers = workers,
      .queue_capacity = queue_capacity,
  });

  auto result = measure([&] {
    std::vector<std::future<std::uint64_t>> futures;
    futures.reserve(tasks);
    for (std::size_t index = 0; index < tasks; ++index) {
      futures.push_back(runtime.submit([selected, index] {
        return perform_work(selected, index);
      }));
    }

    measurement observed;
    for (auto& future : futures) {
      observed.checksum += future.get();
    }
    return observed;
  });

  runtime.shutdown(taskstead::shutdown_mode::drain);
  const auto stats = runtime.stats();
  result.peak_queued = stats.peak_queued;
  result.peak_active = stats.peak_active;
  return result;
}

void validate(const measurement& observed, std::uint64_t expected) {
  if (observed.checksum != expected) {
    throw std::runtime_error("benchmark correctness check failed");
  }
}

void write_header() {
  std::cout
      << "platform,compiler,hardware_threads,workload,executor,workers,"
         "queue_capacity,tasks,iteration,elapsed_ns,tasks_per_second,"
         "checksum,peak_queued,peak_active\n";
}

void write_row(std::string_view compiler, std::size_t hardware_threads,
               workload selected, std::string_view executor,
               std::size_t workers, std::size_t queue_capacity,
               std::size_t tasks, std::size_t iteration,
               const measurement& observed) {
  const auto tasks_per_second =
      static_cast<double>(tasks) * 1'000'000'000.0 /
      static_cast<double>(observed.elapsed_ns);

  std::cout << platform_name() << ',' << compiler << ',' << hardware_threads
            << ',' << workload_name(selected) << ',' << executor << ','
            << workers << ',' << queue_capacity << ',' << tasks << ','
            << iteration << ',' << observed.elapsed_ns << ',' << std::fixed
            << std::setprecision(3) << tasks_per_second << ','
            << observed.checksum << ',' << observed.peak_queued << ','
            << observed.peak_active << '\n';
}

template <class Runner>
void run_configuration(std::string_view compiler, std::size_t hardware_threads,
                       workload selected, std::string_view executor,
                       std::size_t workers, std::size_t queue_capacity,
                       const benchmark_options& options, Runner&& runner) {
  const auto expected = expected_checksum(selected, options.tasks);
  validate(runner(), expected);

  for (std::size_t iteration = 1; iteration <= options.iterations; ++iteration) {
    const auto observed = runner();
    validate(observed, expected);
    write_row(compiler, hardware_threads, selected, executor, workers,
              queue_capacity, options.tasks, iteration, observed);
  }
}

void run_benchmarks(const benchmark_options& options) {
  const auto compiler = compiler_name();
  const auto hardware_threads =
      std::max<std::size_t>(1, std::thread::hardware_concurrency());
  constexpr workload workloads[] = {
      workload::noop,
      workload::cpu,
      workload::blocking,
  };
  constexpr std::size_t worker_counts[] = {1, 2, 4};
  constexpr std::size_t queue_capacities[] = {1, 64};

  write_header();
  for (const auto selected : workloads) {
    run_configuration(compiler, hardware_threads, selected, "direct", 1, 0,
                      options,
                      [&] { return run_direct(selected, options.tasks); });
    run_configuration(compiler, hardware_threads, selected, "std_async", 0, 0,
                      options,
                      [&] { return run_std_async(selected, options.tasks); });

    for (const auto workers : worker_counts) {
      for (const auto queue_capacity : queue_capacities) {
        run_configuration(
            compiler, hardware_threads, selected, "taskstead", workers,
            queue_capacity, options, [&] {
              return run_taskstead(selected, options.tasks, workers,
                                   queue_capacity);
            });
      }
    }
  }
}

}  // namespace

int main(int argc, char* argv[]) {
  try {
    const auto options = parse_options(argc, argv);
    if (options.show_help) {
      std::cout << usage();
      return 0;
    }

    run_benchmarks(options);
    return 0;
  } catch (const std::exception& exception) {
    std::cerr << "error: " << exception.what() << '\n';
    return 2;
  }
}
