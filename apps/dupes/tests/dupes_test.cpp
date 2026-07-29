#include "taskstead_dupes/cli.hpp"
#include "taskstead_dupes/finder.hpp"

#include <atomic>
#include <chrono>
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
using namespace std::chrono_literals;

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
              ("taskstead-dupes-test-" + std::to_string(timestamp) + "-" +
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

[[nodiscard]] auto filenames(const taskstead_dupes::duplicate_group& group)
    -> std::vector<std::string> {
  std::vector<std::string> output;
  for (const auto& path : group.files) {
    output.push_back(path.filename().string());
  }
  return output;
}

void finds_nested_duplicates_and_empty_files() {
  temporary_directory directory;
  write_file(directory.path() / "alpha.txt", "same-content");
  write_file(directory.path() / "nested" / "beta.txt", "same-content");
  write_file(directory.path() / "different.txt", "other-content");
  write_file(directory.path() / "empty-a", "");
  write_file(directory.path() / "nested" / "empty-b", "");

  taskstead::runtime runtime({.workers = 2, .queue_capacity = 2});
  const auto result =
      taskstead_dupes::find_duplicates(directory.path(), runtime);
  runtime.shutdown(taskstead::shutdown_mode::drain);

  REQUIRE(result.files_discovered == 5);
  REQUIRE(result.files_hashed == 4);
  REQUIRE(result.groups.size() == 2);
  REQUIRE(filenames(result.groups[0]) ==
          std::vector<std::string>({"alpha.txt", "beta.txt"}));
  REQUIRE(filenames(result.groups[1]) ==
          std::vector<std::string>({"empty-a", "empty-b"}));
  REQUIRE(runtime.stats().accepted == result.files_hashed);
}

void excludes_same_size_files_with_different_content() {
  temporary_directory directory;
  write_file(directory.path() / "one.bin", "abcd");
  write_file(directory.path() / "two.bin", "wxyz");

  taskstead::runtime runtime({.workers = 2, .queue_capacity = 1});
  const auto result =
      taskstead_dupes::find_duplicates(directory.path(), runtime);
  runtime.shutdown(taskstead::shutdown_mode::drain);

  REQUIRE(result.files_discovered == 2);
  REQUIRE(result.files_hashed == 2);
  REQUIRE(result.groups.empty());
}

void reports_missing_roots() {
  temporary_directory directory;
  const auto missing = directory.path() / "missing";
  taskstead::runtime runtime({.workers = 1, .queue_capacity = 1});

  require_throws<taskstead_dupes::scan_error>(
      [&] { static_cast<void>(taskstead_dupes::find_duplicates(missing, runtime)); });
  runtime.shutdown(taskstead::shutdown_mode::drain);
}

void parses_runtime_options_and_rejects_invalid_input() {
  const std::vector<std::string_view> valid = {
      "--workers=3",
      "--queue-capacity",
      "7",
      "--progress",
      "/data",
  };
  const auto parsed = taskstead_dupes::parse_arguments(valid);
  REQUIRE(parsed.workers == 3);
  REQUIRE(parsed.queue_capacity == 7);
  REQUIRE(parsed.show_progress);
  REQUIRE(parsed.root == fs::path("/data"));

  const std::vector<std::string_view> help = {"--help"};
  REQUIRE(taskstead_dupes::parse_arguments(help).show_help);

  const std::vector<std::string_view> zero_workers = {"--workers", "0", "."};
  require_throws<taskstead_dupes::usage_error>(
      [&] { static_cast<void>(taskstead_dupes::parse_arguments(zero_workers)); });

  const std::vector<std::string_view> unknown = {"--unknown", "."};
  require_throws<taskstead_dupes::usage_error>(
      [&] { static_cast<void>(taskstead_dupes::parse_arguments(unknown)); });

  const std::vector<std::string_view> two_roots = {"one", "two"};
  require_throws<taskstead_dupes::usage_error>(
      [&] { static_cast<void>(taskstead_dupes::parse_arguments(two_roots)); });

  const std::vector<std::string_view> missing_root;
  require_throws<taskstead_dupes::usage_error>(
      [&] { static_cast<void>(taskstead_dupes::parse_arguments(missing_root)); });
}

void writes_stable_machine_friendly_reports() {
  taskstead_dupes::scan_result result{
      .files_discovered = 4,
      .files_hashed = 3,
      .groups = {{
          .file_size = 12,
          .files = {"/data/a file", "/data/b\nfile"},
      }},
  };
  std::ostringstream output;

  taskstead_dupes::write_report(result, output);

  REQUIRE(output.str() ==
          "duplicate-set bytes=12 files=2\n"
          "  \"/data/a file\"\n"
          "  \"/data/b\\nfile\"\n"
          "summary files=4 hashed=3 duplicate_sets=1 duplicate_files=2\n");
}

void cli_returns_distinct_exit_codes() {
  std::ostringstream output;
  std::ostringstream error;
  const std::vector<std::string_view> invalid = {"--workers", "bad", "."};

  REQUIRE(taskstead_dupes::run(invalid, output, error) ==
          taskstead_dupes::usage_error_exit_code);
  REQUIRE(error.str().find("positive integer") != std::string::npos);

  output.str("");
  error.str("");
  temporary_directory directory;
  const auto missing = (directory.path() / "missing").string();
  const std::vector<std::string_view> scan_failure = {missing};
  REQUIRE(taskstead_dupes::run(scan_failure, output, error) ==
          taskstead_dupes::scan_error_exit_code);
  REQUIRE(error.str().find("root does not exist") != std::string::npos);
}

void cli_scans_with_explicit_runtime_dimensions() {
  temporary_directory directory;
  write_file(directory.path() / "first", "duplicate");
  write_file(directory.path() / "nested" / "second", "duplicate");

  const auto root = directory.path().string();
  const std::vector<std::string_view> arguments = {
      "--workers",
      "2",
      "--queue-capacity=1",
      root,
  };
  std::ostringstream output;
  std::ostringstream error;

  REQUIRE(taskstead_dupes::run(arguments, output, error) ==
          taskstead_dupes::success_exit_code);
  REQUIRE(error.str().empty());
  REQUIRE(output.str().find("duplicate-set bytes=9 files=2") !=
          std::string::npos);
  REQUIRE(output.str().find(
              "summary files=2 hashed=2 duplicate_sets=1 duplicate_files=2") !=
          std::string::npos);
}

void cli_treats_no_duplicates_as_success() {
  temporary_directory directory;
  write_file(directory.path() / "short", "a");
  write_file(directory.path() / "long", "different");

  const auto root = directory.path().string();
  const std::vector<std::string_view> arguments = {root};
  std::ostringstream output;
  std::ostringstream error;

  REQUIRE(taskstead_dupes::run(arguments, output, error) ==
          taskstead_dupes::success_exit_code);
  REQUIRE(error.str().empty());
  REQUIRE(output.str() ==
          "summary files=2 hashed=0 duplicate_sets=0 duplicate_files=0\n");
}

void reports_monotonic_progress() {
  temporary_directory directory;
  write_file(directory.path() / "first", "duplicate");
  write_file(directory.path() / "nested" / "second", "duplicate");
  write_file(directory.path() / "unique", "different");

  std::vector<taskstead_dupes::scan_progress> snapshots;
  taskstead::runtime runtime({.workers = 2, .queue_capacity = 2});
  const auto result = taskstead_dupes::find_duplicates(
      directory.path(), runtime,
      {
          .progress_callback =
              [&](const taskstead_dupes::scan_progress& progress) {
                snapshots.push_back(progress);
              },
          .progress_interval = 0ms,
      });
  runtime.shutdown(taskstead::shutdown_mode::drain);

  REQUIRE(result.groups.size() == 1);
  REQUIRE(!snapshots.empty());
  for (std::size_t index = 1; index < snapshots.size(); ++index) {
    REQUIRE(snapshots[index].files_discovered >=
            snapshots[index - 1].files_discovered);
    REQUIRE(snapshots[index].files_hashed >=
            snapshots[index - 1].files_hashed);
    REQUIRE(snapshots[index].files_verified >=
            snapshots[index - 1].files_verified);
  }
  REQUIRE(snapshots.back().files_discovered == 3);
  REQUIRE(snapshots.back().files_hashed == 3);
  REQUIRE(snapshots.back().files_verified == 2);
}

void cancellation_stops_admission_and_joins_accepted_work() {
  constexpr std::size_t file_count = 20;
  temporary_directory directory;
  for (std::size_t index = 0; index < file_count; ++index) {
    write_file(directory.path() / ("file-" + std::to_string(index)),
               std::string(256 * 1024, static_cast<char>('A' + index)));
  }

  std::stop_source stop_source;
  taskstead::runtime runtime({.workers = 2, .queue_capacity = 2});
  bool cancelled = false;
  try {
    static_cast<void>(taskstead_dupes::find_duplicates(
        directory.path(), runtime,
        {
            .stop_token = stop_source.get_token(),
            .progress_callback =
                [&](const taskstead_dupes::scan_progress& progress) {
                  if (progress.files_hashed >= 1) {
                    stop_source.request_stop();
                  }
                },
            .progress_interval = 0ms,
        }));
  } catch (const taskstead_dupes::scan_cancelled&) {
    cancelled = true;
  }

  const auto settled = runtime.stats();
  runtime.shutdown(taskstead::shutdown_mode::drain);

  REQUIRE(cancelled);
  REQUIRE(settled.accepted < file_count);
  REQUIRE(settled.queued == 0);
  REQUIRE(settled.active == 0);
  REQUIRE(settled.accepted ==
          settled.completed + settled.failed + settled.cancelled);
}

void cli_reports_progress_and_cancellation() {
  temporary_directory directory;
  write_file(directory.path() / "first", "duplicate");
  write_file(directory.path() / "second", "duplicate");
  const auto root = directory.path().string();

  const std::vector<std::string_view> progress_arguments = {
      "--progress",
      root,
  };
  std::ostringstream output;
  std::ostringstream error;
  REQUIRE(taskstead_dupes::run(progress_arguments, output, error) ==
          taskstead_dupes::success_exit_code);
  REQUIRE(error.str().find("progress discovered=2 hashed=2 verified=2") !=
          std::string::npos);

  std::stop_source stop_source;
  stop_source.request_stop();
  output.str("");
  error.str("");
  const std::vector<std::string_view> cancelled_arguments = {root};
  REQUIRE(taskstead_dupes::run(cancelled_arguments, output, error,
                               stop_source.get_token()) ==
          taskstead_dupes::cancelled_exit_code);
  REQUIRE(output.str().empty());
  REQUIRE(error.str().find("duplicate scan cancelled") != std::string::npos);
}

struct test_case {
  const char* name;
  void (*function)();
};

}  // namespace

int main() {
  const std::vector<test_case> tests = {
      {"finds nested duplicates and empty files",
       finds_nested_duplicates_and_empty_files},
      {"excludes same-size files with different content",
       excludes_same_size_files_with_different_content},
      {"reports missing roots", reports_missing_roots},
      {"parses runtime options and rejects invalid input",
       parses_runtime_options_and_rejects_invalid_input},
      {"writes stable machine-friendly reports",
       writes_stable_machine_friendly_reports},
      {"CLI returns distinct exit codes", cli_returns_distinct_exit_codes},
      {"CLI scans with explicit runtime dimensions",
       cli_scans_with_explicit_runtime_dimensions},
      {"CLI treats no duplicates as success",
       cli_treats_no_duplicates_as_success},
      {"reports monotonic progress", reports_monotonic_progress},
      {"cancellation stops admission and joins accepted work",
       cancellation_stops_admission_and_joins_accepted_work},
      {"CLI reports progress and cancellation",
       cli_reports_progress_and_cancellation},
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
