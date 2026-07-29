#include "taskstead_dupes/finder.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <future>
#include <limits>
#include <map>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>

#include "taskstead/runtime.hpp"

namespace {

namespace fs = std::filesystem;

constexpr std::size_t read_buffer_size = 64 * 1024;
constexpr std::uint64_t fnv_offset_basis = 14695981039346656037ULL;
constexpr std::uint64_t fnv_prime = 1099511628211ULL;

struct file_candidate {
  fs::path path;
  std::uintmax_t expected_size = 0;
};

struct fingerprinted_file {
  fs::path path;
  std::uintmax_t file_size = 0;
  std::uint64_t fingerprint = 0;
};

class progress_tracker {
 public:
  explicit progress_tracker(taskstead_dupes::scan_options options)
      : callback_(std::move(options.progress_callback)),
        interval_(std::max(options.progress_interval,
                           std::chrono::milliseconds::zero())),
        last_report_(std::chrono::steady_clock::now()) {}

  void discovered() {
    ++files_discovered_;
    report(false);
  }

  void hashed() {
    ++files_hashed_;
    report(false);
  }

  void verified() {
    ++files_verified_;
    report(false);
  }

  void finish() { report(true); }

  void finish_noexcept() noexcept {
    try {
      finish();
    } catch (...) {
    }
  }

 private:
  void report(bool force) {
    if (!callback_) {
      return;
    }

    std::lock_guard lock(callback_mutex_);
    const auto now = std::chrono::steady_clock::now();
    if (!force && interval_ > std::chrono::milliseconds::zero() &&
        now - last_report_ < interval_) {
      return;
    }

    callback_({
        .files_discovered = files_discovered_.load(),
        .files_hashed = files_hashed_.load(),
        .files_verified = files_verified_.load(),
    });
    last_report_ = now;
  }

  std::function<void(const taskstead_dupes::scan_progress&)> callback_;
  std::chrono::milliseconds interval_;
  std::chrono::steady_clock::time_point last_report_;
  std::atomic<std::size_t> files_discovered_ = 0;
  std::atomic<std::size_t> files_hashed_ = 0;
  std::atomic<std::size_t> files_verified_ = 0;
  std::mutex callback_mutex_;
};

[[nodiscard]] auto display_path(const fs::path& path) -> std::string {
  return path.generic_string();
}

[[noreturn]] void throw_path_error(std::string_view action,
                                   const fs::path& path) {
  throw taskstead_dupes::scan_error(std::string(action) + ": " +
                                    display_path(path));
}

[[nodiscard]] auto path_less(const fs::path& left, const fs::path& right)
    -> bool {
  return left.generic_string() < right.generic_string();
}

void check_cancelled(std::stop_token stop) {
  if (stop.stop_requested()) {
    throw taskstead_dupes::scan_cancelled{};
  }
}

void check_hash_cancelled(std::stop_token scope_stop,
                          std::stop_token scan_stop) {
  if (scope_stop.stop_requested() || scan_stop.stop_requested()) {
    throw taskstead::task_cancelled{};
  }
}

[[nodiscard]] auto fingerprint_file(const file_candidate& candidate,
                                    std::stop_token scope_stop,
                                    std::stop_token scan_stop)
    -> fingerprinted_file {
  check_hash_cancelled(scope_stop, scan_stop);
  std::ifstream input(candidate.path, std::ios::binary);
  if (!input) {
    throw_path_error("cannot open file", candidate.path);
  }

  std::array<char, read_buffer_size> buffer{};
  std::uint64_t fingerprint = fnv_offset_basis;
  std::uintmax_t bytes_read = 0;

  while (input) {
    check_hash_cancelled(scope_stop, scan_stop);
    input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    const auto count = input.gcount();
    bytes_read += static_cast<std::uintmax_t>(count);

    for (std::streamsize index = 0; index < count; ++index) {
      fingerprint ^=
          static_cast<std::uint8_t>(buffer[static_cast<std::size_t>(index)]);
      fingerprint *= fnv_prime;
    }
  }

  if (!input.eof()) {
    throw_path_error("cannot read file", candidate.path);
  }
  if (bytes_read != candidate.expected_size) {
    throw_path_error("file size changed while reading", candidate.path);
  }

  return fingerprinted_file{
      .path = candidate.path,
      .file_size = candidate.expected_size,
      .fingerprint = fingerprint,
  };
}

[[nodiscard]] auto files_are_equal(const fs::path& left_path,
                                   const fs::path& right_path,
                                   std::stop_token stop) -> bool {
  check_cancelled(stop);
  std::ifstream left(left_path, std::ios::binary);
  if (!left) {
    throw_path_error("cannot open file", left_path);
  }

  std::ifstream right(right_path, std::ios::binary);
  if (!right) {
    throw_path_error("cannot open file", right_path);
  }

  std::array<char, read_buffer_size> left_buffer{};
  std::array<char, read_buffer_size> right_buffer{};

  while (true) {
    check_cancelled(stop);
    left.read(left_buffer.data(),
              static_cast<std::streamsize>(left_buffer.size()));
    right.read(right_buffer.data(),
               static_cast<std::streamsize>(right_buffer.size()));

    const auto left_count = left.gcount();
    const auto right_count = right.gcount();
    if (left.bad() || (left.fail() && !left.eof())) {
      throw_path_error("cannot read file", left_path);
    }
    if (right.bad() || (right.fail() && !right.eof())) {
      throw_path_error("cannot read file", right_path);
    }
    if (left_count != right_count) {
      return false;
    }

    if (left_count == 0) {
      if (!left.eof()) {
        throw_path_error("cannot read file", left_path);
      }
      if (!right.eof()) {
        throw_path_error("cannot read file", right_path);
      }
      return true;
    }

    if (std::memcmp(left_buffer.data(), right_buffer.data(),
                    static_cast<std::size_t>(left_count)) != 0) {
      return false;
    }
  }
}

[[nodiscard]] auto discover_by_size(const fs::path& requested_root,
                                    std::size_t& files_discovered,
                                    std::stop_token stop,
                                    progress_tracker& progress)
    -> std::map<std::uintmax_t, std::vector<fs::path>> {
  check_cancelled(stop);
  std::error_code error;
  const auto root = fs::absolute(requested_root, error).lexically_normal();
  if (error) {
    throw_path_error("cannot resolve root", requested_root);
  }

  const bool exists = fs::exists(root, error);
  if (error || !exists) {
    throw_path_error("root does not exist", root);
  }
  const bool is_directory = fs::is_directory(root, error);
  if (error || !is_directory) {
    throw_path_error("root is not a directory", root);
  }

  std::map<std::uintmax_t, std::vector<fs::path>> files_by_size;

  try {
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
      check_cancelled(stop);
      if (entry.is_symlink()) {
        continue;
      }
      if (!entry.is_regular_file()) {
        continue;
      }

      files_by_size[entry.file_size()].push_back(
          entry.path().lexically_normal());
      ++files_discovered;
      progress.discovered();
    }
  } catch (const fs::filesystem_error& filesystem_error) {
    const auto affected_path =
        filesystem_error.path1().empty() ? root : filesystem_error.path1();
    throw taskstead_dupes::scan_error(std::string("cannot scan path: ") +
                                      display_path(affected_path) + ": " +
                                      filesystem_error.code().message());
  }

  return files_by_size;
}

void append_verified_groups(
    const std::vector<fs::path>& candidates, std::uintmax_t file_size,
    std::vector<taskstead_dupes::duplicate_group>& output,
    std::stop_token stop, progress_tracker& progress) {
  std::vector<std::vector<fs::path>> equivalence_classes;

  for (const auto& candidate : candidates) {
    check_cancelled(stop);
    bool matched = false;
    for (auto& equivalence_class : equivalence_classes) {
      if (files_are_equal(equivalence_class.front(), candidate, stop)) {
        equivalence_class.push_back(candidate);
        matched = true;
        break;
      }
    }

    if (!matched) {
      equivalence_classes.push_back({candidate});
    }
    progress.verified();
  }

  for (auto& equivalence_class : equivalence_classes) {
    if (equivalence_class.size() < 2) {
      continue;
    }
    std::sort(equivalence_class.begin(), equivalence_class.end(), path_less);
    output.push_back({
        .file_size = file_size,
        .files = std::move(equivalence_class),
    });
  }
}

[[nodiscard]] auto hash_candidates(
    const std::vector<file_candidate>& candidates, taskstead::runtime& runtime,
    std::stop_token scan_stop, progress_tracker& progress)
    -> std::vector<fingerprinted_file> {
  const auto workers = runtime.worker_count();
  const auto capacity = runtime.queue_capacity();
  const auto window_size =
      capacity > std::numeric_limits<std::size_t>::max() - workers
          ? std::numeric_limits<std::size_t>::max()
          : workers + capacity;

  return runtime.run([&](taskstead::scope& work) {
    std::vector<std::future<fingerprinted_file>> futures;
    futures.reserve(std::min(window_size, candidates.size()));
    std::vector<fingerprinted_file> output;
    output.reserve(candidates.size());

    auto collect_batch = [&] {
      for (auto& future : futures) {
        output.push_back(future.get());
      }
      futures.clear();
    };

    for (const auto& candidate : candidates) {
      check_cancelled(scan_stop);
      futures.push_back(work.spawn(
          [candidate, scan_stop, &progress](std::stop_token scope_stop) {
            auto result =
                fingerprint_file(candidate, scope_stop, scan_stop);
            progress.hashed();
            return result;
          }));

      if (futures.size() == window_size) {
        collect_batch();
      }
    }

    collect_batch();
    return output;
  });
}

}  // namespace

namespace taskstead_dupes {

auto find_duplicates(const std::filesystem::path& root,
                     taskstead::runtime& runtime,
                     scan_options options) -> scan_result {
  progress_tracker progress(options);

  try {
    scan_result result;
    auto files_by_size =
        discover_by_size(root, result.files_discovered, options.stop_token,
                         progress);

    std::vector<file_candidate> candidates;
    for (auto& [file_size, files] : files_by_size) {
      check_cancelled(options.stop_token);
      if (files.size() < 2) {
        continue;
      }

      std::sort(files.begin(), files.end(), path_less);
      for (auto& path : files) {
        candidates.push_back({
            .path = std::move(path),
            .expected_size = file_size,
        });
      }
    }
    result.files_hashed = candidates.size();

    std::vector<fingerprinted_file> fingerprinted;
    try {
      fingerprinted =
          hash_candidates(candidates, runtime, options.stop_token, progress);
    } catch (const taskstead::task_cancelled&) {
      throw scan_cancelled{};
    }

    using fingerprint_key = std::pair<std::uintmax_t, std::uint64_t>;
    std::map<fingerprint_key, std::vector<std::filesystem::path>>
        files_by_fingerprint;
    for (const auto& file : fingerprinted) {
      check_cancelled(options.stop_token);
      files_by_fingerprint[{file.file_size, file.fingerprint}].push_back(
          file.path);
    }

    for (auto& [key, files] : files_by_fingerprint) {
      check_cancelled(options.stop_token);
      if (files.size() < 2) {
        continue;
      }
      std::sort(files.begin(), files.end(), path_less);
      append_verified_groups(files, key.first, result.groups,
                             options.stop_token, progress);
    }

    std::sort(result.groups.begin(), result.groups.end(),
              [](const duplicate_group& left, const duplicate_group& right) {
                return path_less(left.files.front(), right.files.front());
              });
    progress.finish();
    return result;
  } catch (...) {
    progress.finish_noexcept();
    throw;
  }
}

}  // namespace taskstead_dupes
