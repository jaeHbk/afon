#pragma once

#include <cstddef>
#include <filesystem>
#include <iosfwd>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "taskstead_logs/analyzer.hpp"

namespace taskstead_logs {

inline constexpr int success_exit_code = 0;
inline constexpr int analysis_error_exit_code = 1;
inline constexpr int usage_error_exit_code = 2;

struct command_line {
  bool show_help = false;
  std::size_t workers = 0;
  std::size_t queue_capacity = 1024;
  std::vector<std::filesystem::path> inputs;
};

class usage_error : public std::runtime_error {
 public:
  explicit usage_error(const std::string& message) : std::runtime_error(message) {}
};

[[nodiscard]] auto parse_arguments(std::span<const std::string_view> arguments)
    -> command_line;
[[nodiscard]] auto usage() -> std::string;
void write_report(const analysis_result& result, std::ostream& output);
auto run(std::span<const std::string_view> arguments, std::ostream& output,
         std::ostream& error) -> int;

}  // namespace taskstead_logs
