#include "taskstead_logs/analyzer.hpp"
#include "taskstead_logs/cli.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "taskstead/runtime.hpp"

namespace {

namespace fs = std::filesystem;

class test_failure : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

void require(bool condition, const char* expression, const char* file, int line) {
  if (!condition) {
    throw test_failure(std::string(file) + ":" + std::to_string(line) +
                       ": requirement failed: " + expression);
  }
}

#define REQUIRE(expression) require((expression), #expression, __FILE__, __LINE__)

template <class Exception, class Function>
void require_throws(Function&& function) {
  try {
    std::forward<Function>(function)();
  } catch (const Exception&) {
    return;
  } catch (const std::exception& exception) {
    throw test_failure(std::string("unexpected exception: ") + exception.what());
  }
  throw test_failure("expected exception was not thrown");
}

class temporary_directory {
 public:
  temporary_directory() {
    static std::atomic<std::uint64_t> sequence = 0;
    const auto timestamp = std::chrono::steady_clock::now()
                               .time_since_epoch()
                               .count();

    for (std::uint64_t attempt = 0; attempt < 100; ++attempt) {
      path_ = fs::temp_directory_path() /
              ("taskstead-logs-test-" + std::to_string(timestamp) + "-" +
               std::to_string(sequence.fetch_add(1)));
      std::error_code error;
      if (fs::create_directory(path_, error)) {
        return;
      }
    }
    throw test_failure("could not create a temporary test directory");
  }

  ~temporary_directory() {
    std::error_code error;
    fs::remove_all(path_, error);
  }

  temporary_directory(const temporary_directory&) = delete;
  auto operator=(const temporary_directory&) -> temporary_directory& = delete;

  [[nodiscard]] auto path() const -> const fs::path& { return path_; }

 private:
  fs::path path_;
};

void write_file(const fs::path& path, std::string_view contents) {
  fs::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary);
  if (!output) {
    throw test_failure("could not create test file");
  }
  output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
  if (!output) {
    throw test_failure("could not write test file");
  }
}

[[nodiscard]] auto record(std::string_view method, std::string_view endpoint,
                          unsigned int status, std::string_view bytes)
    -> std::string {
  return "127.0.0.1 - user [10/Oct/2000:13:55:36 -0700] \"" +
         std::string(method) + " " + std::string(endpoint) +
         " HTTP/1.0\" " + std::to_string(status) + " " +
         std::string(bytes) + "\n";
}

void aggregates_valid_and_malformed_logs() {
  temporary_directory directory;
  write_file(directory.path() / "one.log",
             record("GET", "/health", 200, "10") +
                 record("POST", "/orders", 404, "-") + "not a log line\n");
  write_file(directory.path() / "nested" / "two.log",
             record("GET", "/health", 200, "5"));

  taskstead::runtime runtime({.workers = 2, .queue_capacity = 2});
  const auto result =
      taskstead_logs::analyze_logs({directory.path()}, runtime);
  runtime.shutdown(taskstead::shutdown_mode::drain);

  REQUIRE(result.files_processed == 2);
  REQUIRE(result.lines_total == 4);
  REQUIRE(result.valid_lines == 3);
  REQUIRE(result.malformed_lines == 1);
  REQUIRE(result.bytes_sent == 15);
  REQUIRE(result.status_counts.at(200) == 2);
  REQUIRE(result.status_counts.at(404) == 1);
  REQUIRE(result.endpoint_counts.at("/health") == 2);
  REQUIRE(result.endpoint_counts.at("/orders") == 1);
}

void results_are_deterministic_across_worker_counts() {
  temporary_directory directory;
  write_file(directory.path() / "empty.log", "");
  write_file(directory.path() / "one.log",
             record("GET", "/z", 201, "12") +
                 record("GET", "/a", 200, "3"));
  write_file(directory.path() / "nested" / "two.log",
             record("DELETE", "/z", 204, "-"));

  taskstead::runtime serial({.workers = 1, .queue_capacity = 1});
  const auto serial_result =
      taskstead_logs::analyze_logs({directory.path()}, serial);
  serial.shutdown(taskstead::shutdown_mode::drain);

  taskstead::runtime parallel({.workers = 4, .queue_capacity = 8});
  const auto parallel_result =
      taskstead_logs::analyze_logs({directory.path()}, parallel);
  parallel.shutdown(taskstead::shutdown_mode::drain);

  REQUIRE(serial_result == parallel_result);
  REQUIRE(serial_result.files_processed == 3);
  REQUIRE(serial_result.lines_total == 3);
}

void recursive_and_explicit_inputs_are_deduplicated() {
  temporary_directory directory;
  const auto log = directory.path() / "nested" / "access.log";
  write_file(log, record("GET", "/", 200, "1"));

  taskstead::runtime runtime({.workers = 2, .queue_capacity = 2});
  const auto result =
      taskstead_logs::analyze_logs({directory.path(), log}, runtime);
  runtime.shutdown(taskstead::shutdown_mode::drain);

  REQUIRE(result.files_processed == 1);
  REQUIRE(result.lines_total == 1);
  REQUIRE(result.valid_lines == 1);
}

void missing_inputs_are_reported() {
  temporary_directory directory;
  const auto missing = directory.path() / "missing.log";
  taskstead::runtime runtime({.workers = 1, .queue_capacity = 1});

  require_throws<taskstead_logs::analysis_error>([&] {
    static_cast<void>(taskstead_logs::analyze_logs({missing}, runtime));
  });
  runtime.shutdown(taskstead::shutdown_mode::drain);
}

void parses_options_and_rejects_invalid_arguments() {
  const std::vector<std::string_view> valid = {
      "--workers=3",
      "--queue-capacity",
      "7",
      "one.log",
      "logs",
  };
  const auto parsed = taskstead_logs::parse_arguments(valid);
  REQUIRE(parsed.workers == 3);
  REQUIRE(parsed.queue_capacity == 7);
  REQUIRE(parsed.inputs.size() == 2);

  const std::vector<std::string_view> help = {"--help"};
  REQUIRE(taskstead_logs::parse_arguments(help).show_help);

  const std::vector<std::string_view> invalid_workers = {
      "--workers",
      "0",
      "one.log",
  };
  require_throws<taskstead_logs::usage_error>([&] {
    static_cast<void>(taskstead_logs::parse_arguments(invalid_workers));
  });

  const std::vector<std::string_view> no_inputs;
  require_throws<taskstead_logs::usage_error>(
      [&] { static_cast<void>(taskstead_logs::parse_arguments(no_inputs)); });
}

void report_is_stable_and_lexically_ordered() {
  taskstead_logs::analysis_result result{
      .files_processed = 2,
      .lines_total = 4,
      .valid_lines = 3,
      .malformed_lines = 1,
      .bytes_sent = 15,
      .status_counts = {{404, 1}, {200, 2}},
      .endpoint_counts = {{"/z", 1}, {"/a\npath", 2}},
  };
  std::ostringstream output;

  taskstead_logs::write_report(result, output);

  REQUIRE(output.str() ==
          "summary files=2 lines=4 valid=3 malformed=1 bytes=15\n"
          "status code=200 requests=2\n"
          "status code=404 requests=1\n"
          "endpoint requests=2 path=\"/a\\npath\"\n"
          "endpoint requests=1 path=\"/z\"\n");
}

void cli_runs_and_uses_distinct_error_codes() {
  temporary_directory directory;
  write_file(directory.path() / "access.log",
             record("GET", "/health", 200, "10"));
  const auto root = directory.path().string();
  const std::vector<std::string_view> arguments = {
      "--workers",
      "2",
      root,
  };
  std::ostringstream output;
  std::ostringstream error;

  REQUIRE(taskstead_logs::run(arguments, output, error) ==
          taskstead_logs::success_exit_code);
  REQUIRE(error.str().empty());
  REQUIRE(output.str().find(
              "summary files=1 lines=1 valid=1 malformed=0 bytes=10") !=
          std::string::npos);

  output.str("");
  error.str("");
  const std::vector<std::string_view> invalid = {"--bad"};
  REQUIRE(taskstead_logs::run(invalid, output, error) ==
          taskstead_logs::usage_error_exit_code);

  output.str("");
  error.str("");
  const auto missing = (directory.path() / "missing").string();
  const std::vector<std::string_view> missing_arguments = {missing};
  REQUIRE(taskstead_logs::run(missing_arguments, output, error) ==
          taskstead_logs::analysis_error_exit_code);
  REQUIRE(error.str().find("input does not exist") != std::string::npos);
}

struct test_case {
  const char* name;
  void (*function)();
};

}  // namespace

int main() {
  const std::vector<test_case> tests = {
      {"aggregates valid and malformed logs",
       aggregates_valid_and_malformed_logs},
      {"results are deterministic across worker counts",
       results_are_deterministic_across_worker_counts},
      {"recursive and explicit inputs are deduplicated",
       recursive_and_explicit_inputs_are_deduplicated},
      {"missing inputs are reported", missing_inputs_are_reported},
      {"parses options and rejects invalid arguments",
       parses_options_and_rejects_invalid_arguments},
      {"report is stable and lexically ordered",
       report_is_stable_and_lexically_ordered},
      {"CLI runs and uses distinct error codes",
       cli_runs_and_uses_distinct_error_codes},
  };

  std::size_t failures = 0;
  for (const auto& test : tests) {
    try {
      test.function();
      std::cout << "[PASS] " << test.name << '\n';
    } catch (const std::exception& exception) {
      ++failures;
      std::cerr << "[FAIL] " << test.name << ": " << exception.what() << '\n';
    } catch (...) {
      ++failures;
      std::cerr << "[FAIL] " << test.name << ": unknown exception\n";
    }
  }

  std::cout << tests.size() - failures << "/" << tests.size() << " tests passed\n";
  return failures == 0 ? 0 : 1;
}
