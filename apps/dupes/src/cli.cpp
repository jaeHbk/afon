#include "taskstead_dupes/cli.hpp"

#include <charconv>
#include <ostream>
#include <string>
#include <system_error>
#include <vector>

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
    throw taskstead_dupes::usage_error(std::string(option) +
                                       " requires a positive integer");
  }
  return value;
}

[[nodiscard]] auto escaped_path(const std::filesystem::path& path)
    -> std::string {
  const auto raw = path.generic_string();
  std::string escaped;
  escaped.reserve(raw.size());

  for (const char character : raw) {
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

namespace taskstead_dupes {

auto parse_arguments(std::span<const std::string_view> arguments)
    -> command_line {
  command_line parsed;
  bool options_finished = false;
  bool root_seen = false;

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
    if (!options_finished && argument == "--progress") {
      parsed.show_progress = true;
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
    if (root_seen) {
      throw usage_error("exactly one root directory is required");
    }

    parsed.root = std::filesystem::path(argument);
    root_seen = true;
  }

  if (!root_seen) {
    throw usage_error("a root directory is required");
  }
  return parsed;
}

auto usage() -> std::string {
  return "Usage: taskstead-dupes [options] <root>\n"
         "\n"
         "Options:\n"
         "  --workers <count>         Worker threads (default: hardware)\n"
         "  --queue-capacity <count>  Maximum queued tasks (default: 1024)\n"
         "  --progress                Report scan progress to standard error\n"
         "  -h, --help                Show this help\n";
}

void write_report(const scan_result& result, std::ostream& output) {
  std::size_t duplicate_files = 0;

  for (const auto& group : result.groups) {
    duplicate_files += group.files.size();
    output << "duplicate-set bytes=" << group.file_size
           << " files=" << group.files.size() << '\n';
    for (const auto& path : group.files) {
      output << "  \"" << escaped_path(path) << "\"\n";
    }
  }

  output << "summary files=" << result.files_discovered
         << " hashed=" << result.files_hashed
         << " duplicate_sets=" << result.groups.size()
         << " duplicate_files=" << duplicate_files << '\n';
}

auto run(std::span<const std::string_view> arguments, std::ostream& output,
         std::ostream& error, std::stop_token stop) -> int {
  try {
    const auto parsed = parse_arguments(arguments);
    if (parsed.show_help) {
      output << usage();
      return success_exit_code;
    }

    taskstead::runtime runtime({
        .workers = parsed.workers,
        .queue_capacity = parsed.queue_capacity,
    });
    scan_options options{.stop_token = stop};
    if (parsed.show_progress) {
      options.progress_callback = [&error](const scan_progress& progress) {
        error << "progress discovered=" << progress.files_discovered
              << " hashed=" << progress.files_hashed
              << " verified=" << progress.files_verified << '\n';
      };
    }

    const auto result = find_duplicates(parsed.root, runtime, std::move(options));
    runtime.shutdown(taskstead::shutdown_mode::drain);
    write_report(result, output);
    return success_exit_code;
  } catch (const usage_error& exception) {
    error << "error: " << exception.what() << "\n\n" << usage();
    return usage_error_exit_code;
  } catch (const scan_cancelled& exception) {
    error << "error: " << exception.what() << '\n';
    return cancelled_exit_code;
  } catch (const std::exception& exception) {
    error << "error: " << exception.what() << '\n';
    return scan_error_exit_code;
  }
}

}  // namespace taskstead_dupes
