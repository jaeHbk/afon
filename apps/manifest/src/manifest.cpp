#include "afon_manifest/manifest.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "afon/runtime.hpp"
#include "sha256.hpp"

namespace {

namespace fs = std::filesystem;

constexpr std::string_view format_header = "AFON-MANIFEST\t1\tSHA-256";

struct file_source {
  fs::path absolute_path;
  fs::path relative_path;
  std::uintmax_t file_size = 0;
  std::string encoded_path;
};

struct discovery_result {
  std::vector<file_source> files;
  std::vector<fs::path> unreadable;
};

enum class hash_status {
  matches,
  changed,
  unreadable,
};

struct hash_check {
  fs::path relative_path;
  hash_status status = hash_status::matches;
};

[[nodiscard]] auto path_bytes(const fs::path& path) -> std::string {
  const auto utf8 = path.generic_u8string();
  return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}

[[nodiscard]] auto path_from_bytes(std::string_view bytes) -> fs::path {
  std::u8string utf8;
  utf8.reserve(bytes.size());
  for (const unsigned char byte : bytes) {
    utf8.push_back(static_cast<char8_t>(byte));
  }
  return fs::path(utf8);
}

[[nodiscard]] auto display_path(const fs::path& path) -> std::string {
  return path.generic_string();
}

[[noreturn]] void throw_path_error(std::string_view action,
                                   const fs::path& path) {
  throw afon_manifest::manifest_error(std::string(action) + ": " +
                                      display_path(path));
}

[[nodiscard]] constexpr auto is_unreserved(unsigned char byte) -> bool {
  return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
         (byte >= '0' && byte <= '9') || byte == '-' || byte == '_' ||
         byte == '.' || byte == '~' || byte == '/';
}

[[nodiscard]] auto encode_path_bytes(std::string_view input) -> std::string {
  constexpr char hexadecimal[] = "0123456789ABCDEF";
  std::string output;
  output.reserve(input.size());

  for (const unsigned char byte : input) {
    if (is_unreserved(byte)) {
      output.push_back(static_cast<char>(byte));
    } else {
      output.push_back('%');
      output.push_back(hexadecimal[byte >> 4U]);
      output.push_back(hexadecimal[byte & 0x0fU]);
    }
  }
  return output;
}

[[nodiscard]] constexpr auto hex_value(char character) -> int {
  if (character >= '0' && character <= '9') {
    return character - '0';
  }
  if (character >= 'A' && character <= 'F') {
    return character - 'A' + 10;
  }
  if (character >= 'a' && character <= 'f') {
    return character - 'a' + 10;
  }
  return -1;
}

[[nodiscard]] auto decode_path_bytes(std::string_view input) -> std::string {
  std::string output;
  output.reserve(input.size());

  for (std::size_t index = 0; index < input.size(); ++index) {
    if (input[index] != '%') {
      output.push_back(input[index]);
      continue;
    }

    if (index + 2 >= input.size()) {
      throw afon_manifest::manifest_error("truncated path escape");
    }
    const auto high = hex_value(input[index + 1]);
    const auto low = hex_value(input[index + 2]);
    if (high < 0 || low < 0) {
      throw afon_manifest::manifest_error("invalid path escape");
    }
    output.push_back(static_cast<char>((high << 4) | low));
    index += 2;
  }

  if (output.find('\0') != std::string::npos) {
    throw afon_manifest::manifest_error("manifest paths cannot contain NUL");
  }
  if (encode_path_bytes(output) != input) {
    throw afon_manifest::manifest_error("manifest path is not canonically encoded");
  }
  return output;
}

[[nodiscard]] auto is_valid_utf8(std::string_view input) -> bool {
  std::size_t index = 0;
  const auto continuation = [&](std::size_t offset) {
    return index + offset < input.size() &&
           (static_cast<unsigned char>(input[index + offset]) & 0xc0U) ==
               0x80U;
  };

  while (index < input.size()) {
    const auto first = static_cast<unsigned char>(input[index]);
    if (first <= 0x7fU) {
      ++index;
      continue;
    }
    if (first >= 0xc2U && first <= 0xdfU && continuation(1)) {
      index += 2;
      continue;
    }
    if (first == 0xe0U && index + 2 < input.size()) {
      const auto second = static_cast<unsigned char>(input[index + 1]);
      if (second >= 0xa0U && second <= 0xbfU && continuation(2)) {
        index += 3;
        continue;
      }
    }
    if (((first >= 0xe1U && first <= 0xecU) ||
         (first >= 0xeeU && first <= 0xefU)) &&
        continuation(1) && continuation(2)) {
      index += 3;
      continue;
    }
    if (first == 0xedU && index + 2 < input.size()) {
      const auto second = static_cast<unsigned char>(input[index + 1]);
      if (second >= 0x80U && second <= 0x9fU && continuation(2)) {
        index += 3;
        continue;
      }
    }
    if (first == 0xf0U && index + 3 < input.size()) {
      const auto second = static_cast<unsigned char>(input[index + 1]);
      if (second >= 0x90U && second <= 0xbfU && continuation(2) &&
          continuation(3)) {
        index += 4;
        continue;
      }
    }
    if (first >= 0xf1U && first <= 0xf3U && continuation(1) &&
        continuation(2) && continuation(3)) {
      index += 4;
      continue;
    }
    if (first == 0xf4U && index + 3 < input.size()) {
      const auto second = static_cast<unsigned char>(input[index + 1]);
      if (second >= 0x80U && second <= 0x8fU && continuation(2) &&
          continuation(3)) {
        index += 4;
        continue;
      }
    }
    return false;
  }
  return true;
}

[[nodiscard]] auto normalized_relative_path(std::string_view bytes)
    -> fs::path {
  if (bytes.empty()) {
    throw afon_manifest::manifest_error("manifest path cannot be empty");
  }
  if (!is_valid_utf8(bytes)) {
    throw afon_manifest::manifest_error("manifest path is not valid UTF-8");
  }

  const auto path = path_from_bytes(bytes);
  if (path.is_absolute() || path.has_root_path()) {
    throw afon_manifest::manifest_error("manifest path must be relative");
  }
  for (const auto& component : path) {
    if (component == "." || component == "..") {
      throw afon_manifest::manifest_error(
          "manifest path cannot contain dot components");
    }
  }

  const auto normalized = path.lexically_normal();
  if (path_bytes(normalized) != bytes) {
    throw afon_manifest::manifest_error("manifest path is not normalized");
  }
  return normalized;
}

[[nodiscard]] auto encoded_relative_path(const fs::path& path) -> std::string {
  const auto bytes = path_bytes(path);
  static_cast<void>(normalized_relative_path(bytes));
  return encode_path_bytes(bytes);
}

[[nodiscard]] auto decode_relative_path(std::string_view encoded) -> fs::path {
  return normalized_relative_path(decode_path_bytes(encoded));
}

[[nodiscard]] auto valid_digest(std::string_view digest) -> bool {
  return digest.size() == 64 &&
         std::all_of(digest.begin(), digest.end(), [](char character) {
           return (character >= '0' && character <= '9') ||
                  (character >= 'a' && character <= 'f');
         });
}

[[nodiscard]] auto normalize_root(const fs::path& requested_root) -> fs::path {
  std::error_code error;
  const auto root = fs::absolute(requested_root, error).lexically_normal();
  if (error) {
    throw_path_error("cannot resolve root", requested_root);
  }

  const auto status = fs::status(root, error);
  if (error || !fs::exists(status)) {
    throw_path_error("root does not exist", root);
  }
  if (!fs::is_directory(status)) {
    throw_path_error("root is not a directory", root);
  }
  return root;
}

[[nodiscard]] auto exclusion_set(
    const fs::path& root, const afon_manifest::scan_options& options)
    -> std::set<fs::path> {
  std::set<fs::path> output;
  for (const auto& requested : options.excluded_paths) {
    std::error_code error;
    const auto absolute =
        fs::absolute(requested.is_absolute() ? requested : root / requested,
                     error)
            .lexically_normal();
    if (error) {
      throw_path_error("cannot resolve excluded path", requested);
    }
    output.insert(absolute);
  }
  return output;
}

void append_unreadable(discovery_result& result, const fs::path& root,
                       const fs::path& affected) {
  const auto relative = affected.lexically_normal().lexically_relative(root);
  if (!relative.empty()) {
    result.unreadable.push_back(relative);
  }
}

[[nodiscard]] auto discover_files(const fs::path& root,
                                  const std::set<fs::path>& exclusions,
                                  bool strict) -> discovery_result {
  discovery_result result;
  std::error_code iteration_error;
  fs::recursive_directory_iterator iterator(
      root, fs::directory_options::skip_permission_denied, iteration_error);
  const fs::recursive_directory_iterator end;
  if (iteration_error) {
    throw_path_error("cannot scan root", root);
  }

  while (iterator != end) {
    const auto absolute = iterator->path().lexically_normal();
    std::error_code entry_error;
    const bool symlink = iterator->is_symlink(entry_error);
    if (entry_error) {
      if (strict) {
        throw_path_error("cannot inspect file", absolute);
      }
      append_unreadable(result, root, absolute);
    } else if (!symlink) {
      const bool regular = iterator->is_regular_file(entry_error);
      if (entry_error) {
        if (strict) {
          throw_path_error("cannot inspect file", absolute);
        }
        append_unreadable(result, root, absolute);
      } else if (regular && !exclusions.contains(absolute)) {
        const auto size = iterator->file_size(entry_error);
        if (entry_error) {
          if (strict) {
            throw_path_error("cannot read file size", absolute);
          }
          append_unreadable(result, root, absolute);
        } else {
          const auto relative = absolute.lexically_relative(root);
          result.files.push_back({
              .absolute_path = absolute,
              .relative_path = relative,
              .file_size = size,
              .encoded_path = encoded_relative_path(relative),
          });
        }
      }
    }

    iterator.increment(iteration_error);
    if (iteration_error) {
      if (strict) {
        throw_path_error("cannot continue directory scan", absolute);
      }
      append_unreadable(result, root, absolute);
      iteration_error.clear();
    }
  }

  std::sort(result.files.begin(), result.files.end(),
            [](const file_source& left, const file_source& right) {
              return left.encoded_path < right.encoded_path;
            });
  return result;
}

void sort_and_unique(std::vector<fs::path>& paths) {
  std::sort(paths.begin(), paths.end(), [](const fs::path& left,
                                          const fs::path& right) {
    return encoded_relative_path(left) < encoded_relative_path(right);
  });
  paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
}

void remove_unreadable_duplicates(afon_manifest::verification_result& result) {
  std::set<std::string> unreadable;
  for (const auto& path : result.unreadable) {
    unreadable.insert(encoded_relative_path(path));
  }

  const auto remove = [&](std::vector<fs::path>& paths) {
    paths.erase(std::remove_if(paths.begin(), paths.end(),
                               [&](const fs::path& path) {
                                 return unreadable.contains(
                                     encoded_relative_path(path));
                               }),
                paths.end());
  };
  remove(result.added);
  remove(result.removed);
  remove(result.changed);
}

}  // namespace

namespace afon_manifest {

auto create_manifest(const std::filesystem::path& requested_root,
                     afon::runtime& runtime, scan_options options)
    -> content_manifest {
  const auto root = normalize_root(requested_root);
  const auto exclusions = exclusion_set(root, options);
  const auto discovery = discover_files(root, exclusions, true);

  auto records = runtime.parallel_map(
      discovery.files, [](std::stop_token stop, file_source source) {
        return manifest_record{
            .relative_path = std::move(source.relative_path),
            .file_size = source.file_size,
            .sha256 = detail::sha256_file(source.absolute_path,
                                          source.file_size, stop),
        };
      });

  std::sort(records.begin(), records.end(),
            [](const manifest_record& left, const manifest_record& right) {
              return encoded_relative_path(left.relative_path) <
                     encoded_relative_path(right.relative_path);
            });
  return content_manifest{.records = std::move(records)};
}

auto verify_manifest(const std::filesystem::path& requested_root,
                     const content_manifest& requested_manifest,
                     afon::runtime& runtime, scan_options options)
    -> verification_result {
  const auto expected =
      parse_manifest(serialize_manifest(requested_manifest));
  const auto root = normalize_root(requested_root);
  const auto exclusions = exclusion_set(root, options);
  auto discovery = discover_files(root, exclusions, false);

  std::map<std::string, file_source> actual;
  for (auto& source : discovery.files) {
    actual.emplace(source.encoded_path, std::move(source));
  }

  verification_result result;
  result.unreadable = std::move(discovery.unreadable);
  std::vector<std::pair<file_source, std::string>> to_hash;

  for (const auto& record : expected.records) {
    const auto encoded = encoded_relative_path(record.relative_path);
    const auto absolute = (root / record.relative_path).lexically_normal();
    if (exclusions.contains(absolute)) {
      continue;
    }
    actual.erase(encoded);

    std::error_code error;
    const auto status = fs::symlink_status(absolute, error);
    if (error) {
      if (error == std::errc::no_such_file_or_directory ||
          error == std::errc::not_a_directory) {
        result.removed.push_back(record.relative_path);
      } else {
        result.unreadable.push_back(record.relative_path);
      }
      continue;
    }
    if (!fs::exists(status)) {
      result.removed.push_back(record.relative_path);
      continue;
    }
    if (!fs::is_regular_file(status)) {
      result.changed.push_back(record.relative_path);
      continue;
    }

    const auto size = fs::file_size(absolute, error);
    if (error) {
      result.unreadable.push_back(record.relative_path);
      continue;
    }
    if (size != record.file_size) {
      result.changed.push_back(record.relative_path);
      continue;
    }

    to_hash.push_back({
        {
            .absolute_path = absolute,
            .relative_path = record.relative_path,
            .file_size = size,
            .encoded_path = encoded,
        },
        record.sha256,
    });
  }

  for (const auto& [encoded, source] : actual) {
    static_cast<void>(encoded);
    result.added.push_back(source.relative_path);
  }

  const auto checks = runtime.parallel_map(
      to_hash,
      [](std::stop_token stop,
         std::pair<file_source, std::string> candidate) -> hash_check {
        try {
          const auto digest =
              detail::sha256_file(candidate.first.absolute_path,
                                  candidate.first.file_size, stop);
          return {
              .relative_path = std::move(candidate.first.relative_path),
              .status = digest == candidate.second ? hash_status::matches
                                                   : hash_status::changed,
          };
        } catch (const manifest_error&) {
          return {
              .relative_path = std::move(candidate.first.relative_path),
              .status = hash_status::unreadable,
          };
        }
      });

  for (const auto& check : checks) {
    if (check.status == hash_status::changed) {
      result.changed.push_back(check.relative_path);
    } else if (check.status == hash_status::unreadable) {
      result.unreadable.push_back(check.relative_path);
    }
  }

  sort_and_unique(result.added);
  sort_and_unique(result.removed);
  sort_and_unique(result.changed);
  sort_and_unique(result.unreadable);
  remove_unreadable_duplicates(result);
  return result;
}

auto serialize_manifest(const content_manifest& manifest) -> std::string {
  struct serialized_record {
    std::string encoded_path;
    std::uintmax_t file_size = 0;
    std::string digest;
  };

  std::vector<serialized_record> records;
  records.reserve(manifest.records.size());
  for (const auto& record : manifest.records) {
    if (!valid_digest(record.sha256)) {
      throw manifest_error("manifest contains an invalid SHA-256 digest");
    }
    records.push_back({
        .encoded_path = encoded_relative_path(record.relative_path),
        .file_size = record.file_size,
        .digest = record.sha256,
    });
  }

  std::sort(records.begin(), records.end(),
            [](const serialized_record& left,
               const serialized_record& right) {
              return left.encoded_path < right.encoded_path;
            });
  for (std::size_t index = 1; index < records.size(); ++index) {
    if (records[index - 1].encoded_path == records[index].encoded_path) {
      throw manifest_error("manifest contains a duplicate path");
    }
  }

  std::string output(format_header);
  output.push_back('\n');
  for (const auto& record : records) {
    output += record.digest;
    output.push_back('\t');
    output += std::to_string(record.file_size);
    output.push_back('\t');
    output += record.encoded_path;
    output.push_back('\n');
  }
  return output;
}

auto parse_manifest(std::string_view input) -> content_manifest {
  if (input.empty() || input.back() != '\n') {
    throw manifest_error("manifest is truncated");
  }

  std::size_t cursor = 0;
  const auto next_line = [&]() -> std::string_view {
    const auto end = input.find('\n', cursor);
    if (end == std::string_view::npos) {
      throw manifest_error("manifest is truncated");
    }
    const auto line = input.substr(cursor, end - cursor);
    cursor = end + 1;
    if (line.find('\r') != std::string_view::npos ||
        line.find('\0') != std::string_view::npos) {
      throw manifest_error("manifest contains an invalid control character");
    }
    return line;
  };

  if (next_line() != format_header) {
    throw manifest_error("unsupported manifest header");
  }

  content_manifest manifest;
  std::string previous_path;
  while (cursor < input.size()) {
    const auto line = next_line();
    const auto first_tab = line.find('\t');
    const auto second_tab =
        first_tab == std::string_view::npos
            ? std::string_view::npos
            : line.find('\t', first_tab + 1);
    if (first_tab == std::string_view::npos ||
        second_tab == std::string_view::npos ||
        line.find('\t', second_tab + 1) != std::string_view::npos) {
      throw manifest_error("malformed manifest record");
    }

    const auto digest = line.substr(0, first_tab);
    const auto size_text =
        line.substr(first_tab + 1, second_tab - first_tab - 1);
    const auto encoded = line.substr(second_tab + 1);
    if (!valid_digest(digest)) {
      throw manifest_error("manifest contains an invalid SHA-256 digest");
    }

    std::uintmax_t file_size = 0;
    const auto [position, error] =
        std::from_chars(size_text.data(),
                        size_text.data() + size_text.size(), file_size);
    if (size_text.empty() || error != std::errc{} ||
        position != size_text.data() + size_text.size()) {
      throw manifest_error("manifest contains an invalid file size");
    }

    const auto relative_path = decode_relative_path(encoded);
    if (!previous_path.empty() && previous_path >= encoded) {
      throw manifest_error("manifest records are not strictly ordered");
    }
    previous_path = std::string(encoded);
    manifest.records.push_back({
        .relative_path = relative_path,
        .file_size = file_size,
        .sha256 = std::string(digest),
    });
  }
  return manifest;
}

void write_manifest(const std::filesystem::path& path,
                    const content_manifest& manifest) {
  const auto serialized = serialize_manifest(manifest);
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    throw_path_error("cannot open manifest for writing", path);
  }
  output.write(serialized.data(),
               static_cast<std::streamsize>(serialized.size()));
  output.close();
  if (!output) {
    throw_path_error("cannot write manifest", path);
  }
}

auto read_manifest(const std::filesystem::path& path) -> content_manifest {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw_path_error("cannot open manifest", path);
  }

  const std::string contents((std::istreambuf_iterator<char>(input)),
                             std::istreambuf_iterator<char>());
  if (input.bad()) {
    throw_path_error("cannot read manifest", path);
  }
  return parse_manifest(contents);
}

}  // namespace afon_manifest
