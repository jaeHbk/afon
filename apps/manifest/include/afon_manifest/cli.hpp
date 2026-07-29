#pragma once

#include <cstddef>
#include <filesystem>
#include <iosfwd>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace afon_manifest {

inline constexpr int success_exit_code = 0;
inline constexpr int manifest_error_exit_code = 1;
inline constexpr int usage_error_exit_code = 2;
inline constexpr int differences_exit_code = 3;

enum class command {
  create,
  verify,
};

struct command_line {
  bool show_help = false;
  command action = command::create;
  std::filesystem::path root;
  std::filesystem::path manifest_path;
  std::size_t workers = 0;
  std::size_t queue_capacity = 1024;
};

class usage_error : public std::runtime_error {
 public:
  explicit usage_error(const std::string& message)
      : std::runtime_error(message) {}
};

[[nodiscard]] auto parse_arguments(std::span<const std::string_view> arguments)
    -> command_line;
[[nodiscard]] auto usage() -> std::string;
auto run(std::span<const std::string_view> arguments, std::ostream& output,
         std::ostream& error) -> int;

}  // namespace afon_manifest
