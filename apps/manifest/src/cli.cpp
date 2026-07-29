#include "afon_manifest/cli.hpp"

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <ostream>
#include <string>
#include <system_error>
#include <vector>

#include "afon/runtime.hpp"
#include "afon_manifest/manifest.hpp"

namespace {

[[nodiscard]] auto parse_positive_size(std::string_view text,
                                       std::string_view option)
    -> std::size_t {
  std::size_t value = 0;
  const auto* begin = text.data();
  const auto* end = begin + text.size();
  const auto [position, error] = std::from_chars(begin, end, value);
  if (text.empty() || error != std::errc{} || position != end || value == 0) {
    throw afon_manifest::usage_error(std::string(option) +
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

void write_paths(std::string_view classification,
                 const std::vector<std::filesystem::path>& paths,
                 std::ostream& output) {
  for (const auto& path : paths) {
    output << classification << " \"" << escaped_path(path) << "\"\n";
  }
}

}  // namespace

namespace afon_manifest {

auto parse_arguments(std::span<const std::string_view> arguments)
    -> command_line {
  command_line parsed;
  std::vector<std::string_view> positional;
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
    positional.push_back(argument);
  }

  if (positional.empty()) {
    throw usage_error("a command is required");
  }
  if (positional[0] == "create") {
    parsed.action = command::create;
  } else if (positional[0] == "verify") {
    parsed.action = command::verify;
  } else {
    throw usage_error("unknown command: " + std::string(positional[0]));
  }
  if (positional.size() != 3) {
    throw usage_error("the command requires a root and manifest path");
  }

  parsed.root = std::filesystem::path(positional[1]);
  parsed.manifest_path = std::filesystem::path(positional[2]);
  return parsed;
}

auto usage() -> std::string {
  return "Usage:\n"
         "  afon-manifest create [options] <root> <manifest>\n"
         "  afon-manifest verify [options] <root> <manifest>\n"
         "\n"
         "Options:\n"
         "  --workers <count>         Worker threads (default: hardware)\n"
         "  --queue-capacity <count>  Maximum queued tasks (default: 1024)\n"
         "  -h, --help                Show this help\n";
}

auto run(std::span<const std::string_view> arguments, std::ostream& output,
         std::ostream& error) -> int {
  try {
    const auto parsed = parse_arguments(arguments);
    if (parsed.show_help) {
      output << usage();
      return success_exit_code;
    }

    std::error_code path_error;
    const auto excluded_manifest =
        std::filesystem::absolute(parsed.manifest_path, path_error)
            .lexically_normal();
    if (path_error) {
      throw manifest_error("cannot resolve manifest path: " +
                           parsed.manifest_path.generic_string());
    }
    scan_options options{
        .excluded_paths = {excluded_manifest},
    };
    if (parsed.action == command::create) {
      afon::runtime runtime({
          .workers = parsed.workers,
          .queue_capacity = parsed.queue_capacity,
      });
      const auto manifest =
          create_manifest(parsed.root, runtime, std::move(options));
      runtime.shutdown(afon::shutdown_mode::drain);
      write_manifest(parsed.manifest_path, manifest);

      std::uintmax_t bytes = 0;
      for (const auto& record : manifest.records) {
        bytes += record.file_size;
      }
      output << "created files=" << manifest.records.size()
             << " bytes=" << bytes << " manifest=\""
             << escaped_path(parsed.manifest_path) << "\"\n";
      return success_exit_code;
    }

    const auto manifest = read_manifest(parsed.manifest_path);
    afon::runtime runtime({
        .workers = parsed.workers,
        .queue_capacity = parsed.queue_capacity,
    });
    const auto verification =
        verify_manifest(parsed.root, manifest, runtime, std::move(options));
    runtime.shutdown(afon::shutdown_mode::drain);

    write_paths("added", verification.added, output);
    write_paths("removed", verification.removed, output);
    write_paths("changed", verification.changed, output);
    write_paths("unreadable", verification.unreadable, output);
    output << "summary added=" << verification.added.size()
           << " removed=" << verification.removed.size()
           << " changed=" << verification.changed.size()
           << " unreadable=" << verification.unreadable.size() << '\n';
    return verification.ok() ? success_exit_code : differences_exit_code;
  } catch (const usage_error& exception) {
    error << "error: " << exception.what() << "\n\n" << usage();
    return usage_error_exit_code;
  } catch (const std::exception& exception) {
    error << "error: " << exception.what() << '\n';
    return manifest_error_exit_code;
  }
}

}  // namespace afon_manifest
