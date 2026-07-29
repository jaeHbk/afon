#include "taskstead_logs/analyzer.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "taskstead/runtime.hpp"

namespace {

namespace fs = std::filesystem;

struct parsed_record {
  unsigned int status = 0;
  std::uint64_t bytes_sent = 0;
  std::string endpoint;
};

[[nodiscard]] auto display_path(const fs::path& path) -> std::string {
  return path.generic_string();
}

[[noreturn]] void throw_path_error(std::string_view action,
                                   const fs::path& path) {
  throw taskstead_logs::analysis_error(std::string(action) + ": " +
                                       display_path(path));
}

[[nodiscard]] auto path_less(const fs::path& left, const fs::path& right)
    -> bool {
  return left.generic_string() < right.generic_string();
}

template <class Integer>
[[nodiscard]] auto parse_integer(std::string_view text, Integer& output)
    -> bool {
  const auto* begin = text.data();
  const auto* end = begin + text.size();
  const auto [position, error] = std::from_chars(begin, end, output);
  return !text.empty() && error == std::errc{} && position == end;
}

[[nodiscard]] auto parse_record(std::string_view line)
    -> std::optional<parsed_record> {
  const auto request_start = line.find('"');
  if (request_start == std::string_view::npos) {
    return std::nullopt;
  }
  const auto request_end = line.find('"', request_start + 1);
  if (request_end == std::string_view::npos) {
    return std::nullopt;
  }

  const auto prefix = line.substr(0, request_start);
  const auto bracket_start = prefix.find('[');
  const auto bracket_end = prefix.rfind(']');
  if (bracket_start == std::string_view::npos ||
      bracket_end == std::string_view::npos || bracket_end <= bracket_start) {
    return std::nullopt;
  }

  std::istringstream identity_fields{
      std::string(prefix.substr(0, bracket_start))};
  std::string host;
  std::string identity;
  std::string user;
  std::string extra;
  if (!(identity_fields >> host >> identity >> user) ||
      (identity_fields >> extra)) {
    return std::nullopt;
  }

  const auto trailing_prefix = prefix.substr(bracket_end + 1);
  if (trailing_prefix.find_first_not_of(" \t") != std::string_view::npos) {
    return std::nullopt;
  }

  std::istringstream request_fields{
      std::string(line.substr(request_start + 1,
                              request_end - request_start - 1))};
  std::string method;
  std::string endpoint;
  std::string protocol;
  if (!(request_fields >> method >> endpoint >> protocol) ||
      (request_fields >> extra) || !protocol.starts_with("HTTP/")) {
    return std::nullopt;
  }

  std::istringstream response_fields{
      std::string(line.substr(request_end + 1))};
  std::string status_text;
  std::string bytes_text;
  if (!(response_fields >> status_text >> bytes_text) ||
      (response_fields >> extra)) {
    return std::nullopt;
  }

  parsed_record record{.endpoint = std::move(endpoint)};
  if (!parse_integer(status_text, record.status) || record.status < 100 ||
      record.status > 599) {
    return std::nullopt;
  }
  if (bytes_text != "-" &&
      !parse_integer(bytes_text, record.bytes_sent)) {
    return std::nullopt;
  }
  return record;
}

[[nodiscard]] auto analyze_file(const fs::path& path)
    -> taskstead_logs::analysis_result {
  std::ifstream input(path);
  if (!input) {
    throw_path_error("cannot open log file", path);
  }

  taskstead_logs::analysis_result result{.files_processed = 1};
  std::string line;
  while (std::getline(input, line)) {
    ++result.lines_total;
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }

    const auto record = parse_record(line);
    if (!record) {
      ++result.malformed_lines;
      continue;
    }

    ++result.valid_lines;
    result.bytes_sent += record->bytes_sent;
    ++result.status_counts[record->status];
    ++result.endpoint_counts[record->endpoint];
  }

  if (input.bad()) {
    throw_path_error("cannot read log file", path);
  }
  return result;
}

void merge(taskstead_logs::analysis_result& destination,
           const taskstead_logs::analysis_result& source) {
  destination.files_processed += source.files_processed;
  destination.lines_total += source.lines_total;
  destination.valid_lines += source.valid_lines;
  destination.malformed_lines += source.malformed_lines;
  destination.bytes_sent += source.bytes_sent;

  for (const auto& [status, count] : source.status_counts) {
    destination.status_counts[status] += count;
  }
  for (const auto& [endpoint, count] : source.endpoint_counts) {
    destination.endpoint_counts[endpoint] += count;
  }
}

[[nodiscard]] auto discover_inputs(const std::vector<fs::path>& requested)
    -> std::vector<fs::path> {
  std::vector<fs::path> files;

  for (const auto& requested_path : requested) {
    std::error_code error;
    const auto path = fs::absolute(requested_path, error).lexically_normal();
    if (error) {
      throw_path_error("cannot resolve input", requested_path);
    }
    if (!fs::exists(path, error) || error) {
      throw_path_error("input does not exist", path);
    }
    if (fs::is_symlink(path, error)) {
      throw_path_error("input symlinks are not supported", path);
    }
    if (error) {
      throw_path_error("cannot inspect input", path);
    }

    if (fs::is_regular_file(path, error)) {
      if (error) {
        throw_path_error("cannot inspect input", path);
      }
      files.push_back(path);
      continue;
    }

    if (!fs::is_directory(path, error) || error) {
      throw_path_error("input is not a regular file or directory", path);
    }

    try {
      for (const auto& entry : fs::recursive_directory_iterator(path)) {
        if (entry.is_symlink()) {
          continue;
        }
        if (entry.is_regular_file()) {
          files.push_back(entry.path().lexically_normal());
        }
      }
    } catch (const fs::filesystem_error& filesystem_error) {
      const auto affected_path =
          filesystem_error.path1().empty() ? path : filesystem_error.path1();
      throw taskstead_logs::analysis_error(
          std::string("cannot scan input: ") + display_path(affected_path) +
          ": " + filesystem_error.code().message());
    }
  }

  std::sort(files.begin(), files.end(), path_less);
  files.erase(std::unique(files.begin(), files.end()), files.end());
  return files;
}

}  // namespace

namespace taskstead_logs {

auto analyze_logs(const std::vector<std::filesystem::path>& inputs,
                  taskstead::runtime& runtime) -> analysis_result {
  if (inputs.empty()) {
    throw analysis_error("at least one log input is required");
  }

  const auto files = discover_inputs(inputs);
  const auto partial_results =
      runtime.parallel_map(files, [](std::filesystem::path path) {
        return analyze_file(path);
      });

  analysis_result result;
  for (const auto& partial : partial_results) {
    merge(result, partial);
  }
  return result;
}

}  // namespace taskstead_logs
