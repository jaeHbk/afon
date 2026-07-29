#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <stdexcept>
#include <string>
#include <vector>

namespace taskstead {
class runtime;
}

namespace taskstead_dupes {

struct duplicate_group {
  std::uintmax_t file_size = 0;
  std::vector<std::filesystem::path> files;
};

struct scan_result {
  std::size_t files_discovered = 0;
  std::size_t files_hashed = 0;
  std::vector<duplicate_group> groups;
};

struct scan_progress {
  std::size_t files_discovered = 0;
  std::size_t files_hashed = 0;
  std::size_t files_verified = 0;
};

struct scan_options {
  std::stop_token stop_token;
  std::function<void(const scan_progress&)> progress_callback;
  std::chrono::milliseconds progress_interval{100};
};

class scan_error : public std::runtime_error {
 public:
  explicit scan_error(const std::string& message) : std::runtime_error(message) {}
};

class scan_cancelled : public std::runtime_error {
 public:
  scan_cancelled() : std::runtime_error("duplicate scan cancelled") {}
};

[[nodiscard]] auto find_duplicates(const std::filesystem::path& root,
                                   taskstead::runtime& runtime,
                                   scan_options options = {}) -> scan_result;

}  // namespace taskstead_dupes
