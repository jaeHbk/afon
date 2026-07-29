#pragma once

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace afon {
class runtime;
}

namespace afon_manifest {

struct manifest_record {
  std::filesystem::path relative_path;
  std::uintmax_t file_size = 0;
  std::string sha256;

  [[nodiscard]] auto operator==(const manifest_record&) const -> bool = default;
};

struct content_manifest {
  std::vector<manifest_record> records;

  [[nodiscard]] auto operator==(const content_manifest&) const -> bool = default;
};

struct scan_options {
  std::vector<std::filesystem::path> excluded_paths;
};

struct verification_result {
  std::vector<std::filesystem::path> added;
  std::vector<std::filesystem::path> removed;
  std::vector<std::filesystem::path> changed;
  std::vector<std::filesystem::path> unreadable;

  [[nodiscard]] auto ok() const noexcept -> bool {
    return added.empty() && removed.empty() && changed.empty() &&
           unreadable.empty();
  }
};

class manifest_error : public std::runtime_error {
 public:
  explicit manifest_error(const std::string& message)
      : std::runtime_error(message) {}
};

[[nodiscard]] auto create_manifest(const std::filesystem::path& root,
                                   afon::runtime& runtime,
                                   scan_options options = {})
    -> content_manifest;

[[nodiscard]] auto verify_manifest(const std::filesystem::path& root,
                                   const content_manifest& expected,
                                   afon::runtime& runtime,
                                   scan_options options = {})
    -> verification_result;

[[nodiscard]] auto serialize_manifest(const content_manifest& manifest)
    -> std::string;
[[nodiscard]] auto parse_manifest(std::string_view input) -> content_manifest;

void write_manifest(const std::filesystem::path& path,
                    const content_manifest& manifest);
[[nodiscard]] auto read_manifest(const std::filesystem::path& path)
    -> content_manifest;

}  // namespace afon_manifest
