#pragma once

#include <cstddef>
#include <filesystem>
#include <iosfwd>
#include <span>
#include <stop_token>
#include <stdexcept>
#include <string>
#include <string_view>

#include "taskstead_dupes/finder.hpp"

namespace taskstead_dupes {

inline constexpr int success_exit_code = 0;
inline constexpr int scan_error_exit_code = 1;
inline constexpr int usage_error_exit_code = 2;
inline constexpr int cancelled_exit_code = 130;

struct command_line {
  bool show_help = false;
  bool show_progress = false;
  std::filesystem::path root;
  std::size_t workers = 0;
  std::size_t queue_capacity = 1024;
};

class usage_error : public std::runtime_error {
 public:
  explicit usage_error(const std::string& message) : std::runtime_error(message) {}
};

[[nodiscard]] auto parse_arguments(std::span<const std::string_view> arguments)
    -> command_line;
[[nodiscard]] auto usage() -> std::string;
void write_report(const scan_result& result, std::ostream& output);
auto run(std::span<const std::string_view> arguments, std::ostream& output,
         std::ostream& error, std::stop_token stop = {}) -> int;

}  // namespace taskstead_dupes
