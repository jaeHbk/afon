#include "taskstead_logs/cli.hpp"

#include <charconv>
#include <ostream>
#include <string>
#include <system_error>
#include <utility>

#include "taskstead/runtime.hpp"

namespace {

[[nodiscard]] auto parse_positive_size(std::string_view text,
                                       std::string_view option)
    -> std::size_t {
  std::size_t value = 0;
  const auto* begin = text.data();
  const auto* end = begin + text.size();
  const auto [position, error] = std::from_chars(begin, end, value);
  if (text.empty() || error != std::errc{} || position != end || value == 0) {
    throw taskstead_logs::usage_error(std::string(option) +
                                      " requires a positive integer");
  }
  return value;
}

[[nodiscard]] auto escaped_text(std::string_view input) -> std::string {
  std::string escaped;
  escaped.reserve(input.size());
  for (const char character : input) {
    switch (character) {
      case '\\':
        escaped += "\\\\";
        break;
      case '"':
        escaped += "\\\"";
        break;
      case '\n':
        escaped += "\\n";
        break;
      case '\r':
        escaped += "\\r";
        break;
      case '\t':
        escaped += "\\t";
        break;
      default:
        escaped += character;
        break;
    }
  }
  return escaped;
}

}  // namespace

namespace taskstead_logs {

auto parse_arguments(std::span<const std::string_view> arguments)
    -> command_line {
  command_line parsed;
  bool options_finished = false;

  for (std::size_t index = 0; index < arguments.size(); ++index) {
    const auto argument = arguments[index];
    if (!options_finished && (argument == "--help" || argument == "-h")) {
      parsed.show_help = true;
      return parsed;
    }
    if (!options_finished && argument == "--") {
      options_finished = true;
      continue;
    }

    auto parse_option = [&](std::string_view option,
                            std::size_t& destination) -> bool {
      if (argument == option) {
        if (index + 1 >= arguments.size()) {
          throw usage_error(std::string(option) + " requires a value");
        }
        destination = parse_positive_size(arguments[++index], option);
        return true;
      }

      const std::string prefix = std::string(option) + "=";
      if (argument.starts_with(prefix)) {
        destination =
            parse_positive_size(argument.substr(prefix.size()), option);
        return true;
      }
      return false;
    };

    if (!options_finished && parse_option("--workers", parsed.workers)) {
      continue;
    }
    if (!options_finished &&
        parse_option("--queue-capacity", parsed.queue_capacity)) {
      continue;
    }
    if (!options_finished && argument.starts_with("-")) {
      throw usage_error("unknown option: " + std::string(argument));
    }
    parsed.inputs.emplace_back(argument);
  }

  if (parsed.inputs.empty()) {
    throw usage_error("at least one log input is required");
  }
  return parsed;
}

auto usage() -> std::string {
  return "Usage: taskstead-logs [options] <file-or-directory>...\n"
         "\n"
         "Options:\n"
         "  --workers <count>         Worker threads (default: hardware)\n"
         "  --queue-capacity <count>  Maximum queued tasks (default: 1024)\n"
         "  -h, --help                Show this help\n";
}

void write_report(const analysis_result& result, std::ostream& output) {
  output << "summary files=" << result.files_processed
         << " lines=" << result.lines_total << " valid=" << result.valid_lines
         << " malformed=" << result.malformed_lines
         << " bytes=" << result.bytes_sent << '\n';

  for (const auto& [status, count] : result.status_counts) {
    output << "status code=" << status << " requests=" << count << '\n';
  }
  for (const auto& [endpoint, count] : result.endpoint_counts) {
    output << "endpoint requests=" << count << " path=\""
           << escaped_text(endpoint) << "\"\n";
  }
}

auto run(std::span<const std::string_view> arguments, std::ostream& output,
         std::ostream& error) -> int {
  try {
    auto parsed = parse_arguments(arguments);
    if (parsed.show_help) {
      output << usage();
      return success_exit_code;
    }

    taskstead::runtime runtime({
        .workers = parsed.workers,
        .queue_capacity = parsed.queue_capacity,
    });
    const auto result = analyze_logs(parsed.inputs, runtime);
    runtime.shutdown(taskstead::shutdown_mode::drain);
    write_report(result, output);
    return success_exit_code;
  } catch (const usage_error& exception) {
    error << "error: " << exception.what() << "\n\n" << usage();
    return usage_error_exit_code;
  } catch (const std::exception& exception) {
    error << "error: " << exception.what() << '\n';
    return analysis_error_exit_code;
  }
}

}  // namespace taskstead_logs
