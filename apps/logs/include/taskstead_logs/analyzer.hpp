#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace taskstead {
class runtime;
}

namespace taskstead_logs {

struct analysis_result {
  std::size_t files_processed = 0;
  std::uint64_t lines_total = 0;
  std::uint64_t valid_lines = 0;
  std::uint64_t malformed_lines = 0;
  std::uint64_t bytes_sent = 0;
  std::map<unsigned int, std::uint64_t> status_counts;
  std::map<std::string, std::uint64_t> endpoint_counts;

  [[nodiscard]] auto operator==(const analysis_result&) const -> bool = default;
};

class analysis_error : public std::runtime_error {
 public:
  explicit analysis_error(const std::string& message)
      : std::runtime_error(message) {}
};

[[nodiscard]] auto analyze_logs(
    const std::vector<std::filesystem::path>& inputs,
    taskstead::runtime& runtime) -> analysis_result;

}  // namespace taskstead_logs
