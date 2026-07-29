#include "afon_manifest/cli.hpp"
#include "afon_manifest/manifest.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "afon/runtime.hpp"

namespace {

namespace fs = std::filesystem;

class test_failure : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

void require(bool condition, const char* expression, const char* file, int line) {
  if (!condition) {
    throw test_failure(std::string(file) + ":" + std::to_string(line) +
                       ": requirement failed: " + expression);
  }
}

#define REQUIRE(expression) require((expression), #expression, __FILE__, __LINE__)

template <class Exception, class Function>
void require_throws(Function&& function) {
  try {
    std::forward<Function>(function)();
  } catch (const Exception&) {
    return;
  } catch (const std::exception& exception) {
    throw test_failure(std::string("unexpected exception: ") + exception.what());
  }
  throw test_failure("expected exception was not thrown");
}

class temporary_directory {
 public:
  temporary_directory() {
    static std::atomic<std::uint64_t> sequence = 0;
    const auto timestamp = std::chrono::steady_clock::now()
                               .time_since_epoch()
                               .count();

    for (std::uint64_t attempt = 0; attempt < 100; ++attempt) {
      path_ = fs::temp_directory_path() /
              ("afon-manifest-test-" + std::to_string(timestamp) + "-" +
               std::to_string(sequence.fetch_add(1)));
      std::error_code error;
      if (fs::create_directory(path_, error)) {
        return;
      }
    }
    throw test_failure("could not create a temporary test directory");
  }

  ~temporary_directory() {
    std::error_code error;
    fs::permissions(path_, fs::perms::owner_all, fs::perm_options::add, error);
    fs::remove_all(path_, error);
  }

  temporary_directory(const temporary_directory&) = delete;
  auto operator=(const temporary_directory&) -> temporary_directory& = delete;

  [[nodiscard]] auto path() const -> const fs::path& { return path_; }

 private:
  fs::path path_;
};

void write_file(const fs::path& path, std::string_view contents) {
  fs::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    throw test_failure("could not create test file");
  }
  output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
  if (!output) {
    throw test_failure("could not write test file");
  }
}

[[nodiscard]] auto find_record(
    const afon_manifest::content_manifest& manifest,
    const fs::path& relative_path) -> const afon_manifest::manifest_record& {
  const auto iterator =
      std::find_if(manifest.records.begin(), manifest.records.end(),
                   [&](const afon_manifest::manifest_record& record) {
                     return record.relative_path == relative_path;
                   });
  if (iterator == manifest.records.end()) {
    throw test_failure("manifest record was not found");
  }
  return *iterator;
}

void manifests_are_reproducible_and_use_sha256() {
  temporary_directory directory;
  const auto unicode_name =
      fs::path(std::u8string(u8"caf\u00e9.txt"));
  write_file(directory.path() / "empty.bin", "");
  write_file(directory.path() / "space name.txt", "abc");
  write_file(directory.path() / "nested" / unicode_name, "content");
  write_file(directory.path() / "million-a.bin", std::string(1'000'000, 'a'));

  afon::runtime serial({.workers = 1, .queue_capacity = 1});
  const auto first =
      afon_manifest::create_manifest(directory.path(), serial);
  serial.shutdown(afon::shutdown_mode::drain);

  afon::runtime parallel({.workers = 4, .queue_capacity = 8});
  const auto second =
      afon_manifest::create_manifest(directory.path(), parallel);
  parallel.shutdown(afon::shutdown_mode::drain);

  const auto first_bytes = afon_manifest::serialize_manifest(first);
  const auto second_bytes = afon_manifest::serialize_manifest(second);
  REQUIRE(first_bytes == second_bytes);
  REQUIRE(afon_manifest::parse_manifest(first_bytes) == first);
  REQUIRE(first_bytes.find("space%20name.txt") != std::string::npos);
  REQUIRE(first_bytes.find("caf%C3%A9.txt") != std::string::npos);
  REQUIRE(find_record(first, "empty.bin").sha256 ==
          "e3b0c44298fc1c149afbf4c8996fb924"
          "27ae41e4649b934ca495991b7852b855");
  REQUIRE(find_record(first, "space name.txt").sha256 ==
          "ba7816bf8f01cfea414140de5dae2223"
          "b00361a396177a9cb410ff61f20015ad");
  REQUIRE(find_record(first, "million-a.bin").sha256 ==
          "cdc76e5c9914fb9281a1c7e284d73e67"
          "f1809a48a497200e046d39ccc7112cd0");
}

void verification_classifies_tree_changes() {
  temporary_directory directory;
  write_file(directory.path() / "removed.txt", "remove");
  write_file(directory.path() / "changed.txt", "before");
  write_file(directory.path() / "stable.txt", "stable");

  afon::runtime creator({.workers = 2, .queue_capacity = 2});
  const auto manifest =
      afon_manifest::create_manifest(directory.path(), creator);
  creator.shutdown(afon::shutdown_mode::drain);

  fs::remove(directory.path() / "removed.txt");
  write_file(directory.path() / "changed.txt", "after!");
  write_file(directory.path() / "added.txt", "added");

  afon::runtime verifier({.workers = 3, .queue_capacity = 2});
  const auto result =
      afon_manifest::verify_manifest(directory.path(), manifest, verifier);
  verifier.shutdown(afon::shutdown_mode::drain);

  REQUIRE(result.added == std::vector<fs::path>({"added.txt"}));
  REQUIRE(result.removed == std::vector<fs::path>({"removed.txt"}));
  REQUIRE(result.changed == std::vector<fs::path>({"changed.txt"}));
  REQUIRE(result.unreadable.empty());
  REQUIRE(!result.ok());
}

void verification_reports_unreadable_files_when_permissions_apply() {
  temporary_directory directory;
  const auto protected_file = directory.path() / "protected.txt";
  write_file(protected_file, "protected");

  afon::runtime creator({.workers = 1, .queue_capacity = 1});
  const auto manifest =
      afon_manifest::create_manifest(directory.path(), creator);
  creator.shutdown(afon::shutdown_mode::drain);

  std::error_code error;
  fs::permissions(protected_file, fs::perms::none, fs::perm_options::replace,
                  error);
  REQUIRE(!error);
  std::ifstream probe(protected_file, std::ios::binary);
  const bool permissions_enforced = !probe;
  probe.close();

  afon::runtime verifier({.workers = 1, .queue_capacity = 1});
  const auto result =
      afon_manifest::verify_manifest(directory.path(), manifest, verifier);
  verifier.shutdown(afon::shutdown_mode::drain);

  fs::permissions(protected_file, fs::perms::owner_all,
                  fs::perm_options::replace, error);
  REQUIRE(!error);
  if (permissions_enforced) {
    REQUIRE(result.unreadable ==
            std::vector<fs::path>({"protected.txt"}));
  }
}

void malformed_manifests_are_rejected() {
  constexpr std::string_view digest =
      "e3b0c44298fc1c149afbf4c8996fb924"
      "27ae41e4649b934ca495991b7852b855";

  require_throws<afon_manifest::manifest_error>([] {
    static_cast<void>(
        afon_manifest::parse_manifest("AFON-MANIFEST\t1\tSHA-256"));
  });
  require_throws<afon_manifest::manifest_error>([] {
    static_cast<void>(
        afon_manifest::parse_manifest("AFON-MANIFEST\t2\tSHA-256\n"));
  });
  require_throws<afon_manifest::manifest_error>([&] {
    static_cast<void>(afon_manifest::parse_manifest(
        "AFON-MANIFEST\t1\tSHA-256\n" + std::string(63, '0') +
        "\t0\tfile\n"));
  });
  require_throws<afon_manifest::manifest_error>([&] {
    static_cast<void>(afon_manifest::parse_manifest(
        "AFON-MANIFEST\t1\tSHA-256\n" + std::string(digest) +
        "\t0\t../escape\n"));
  });
  require_throws<afon_manifest::manifest_error>([&] {
    static_cast<void>(afon_manifest::parse_manifest(
        "AFON-MANIFEST\t1\tSHA-256\n" + std::string(digest) +
        "\t0\tfile%2Etxt\n"));
  });
  require_throws<afon_manifest::manifest_error>([&] {
    static_cast<void>(afon_manifest::parse_manifest(
        "AFON-MANIFEST\t1\tSHA-256\n" + std::string(digest) +
        "\t0\tz\n" + std::string(digest) + "\t0\ta\n"));
  });
}

void cli_creates_and_verifies_an_internal_manifest() {
  temporary_directory directory;
  write_file(directory.path() / "data.txt", "data");
  const auto manifest_path = directory.path() / "tree.afon";
  const auto root = directory.path().string();
  const auto output_path = manifest_path.string();
  const std::vector<std::string_view> create = {
      "create", "--workers=2", root, output_path};

  std::ostringstream output;
  std::ostringstream error;
  REQUIRE(afon_manifest::run(create, output, error) ==
          afon_manifest::success_exit_code);
  REQUIRE(error.str().empty());
  const auto first_manifest = afon_manifest::read_manifest(manifest_path);
  REQUIRE(first_manifest.records.size() == 1);

  output.str("");
  REQUIRE(afon_manifest::run(create, output, error) ==
          afon_manifest::success_exit_code);
  REQUIRE(afon_manifest::read_manifest(manifest_path) == first_manifest);

  const std::vector<std::string_view> verify = {
      "verify", root, output_path};
  output.str("");
  REQUIRE(afon_manifest::run(verify, output, error) ==
          afon_manifest::success_exit_code);
  REQUIRE(output.str() ==
          "summary added=0 removed=0 changed=0 unreadable=0\n");

  write_file(directory.path() / "data.txt", "changed");
  output.str("");
  REQUIRE(afon_manifest::run(verify, output, error) ==
          afon_manifest::differences_exit_code);
  REQUIRE(output.str().find("changed \"data.txt\"") != std::string::npos);
}

void cli_rejects_invalid_arguments_and_manifests() {
  const std::vector<std::string_view> valid = {
      "verify", "--workers", "3", "--queue-capacity=7", "/data", "tree.afon"};
  const auto parsed = afon_manifest::parse_arguments(valid);
  REQUIRE(parsed.action == afon_manifest::command::verify);
  REQUIRE(parsed.workers == 3);
  REQUIRE(parsed.queue_capacity == 7);

  const std::vector<std::string_view> missing;
  require_throws<afon_manifest::usage_error>(
      [&] { static_cast<void>(afon_manifest::parse_arguments(missing)); });

  const std::vector<std::string_view> invalid = {
      "create", "--workers=0", ".", "tree.afon"};
  std::ostringstream output;
  std::ostringstream error;
  REQUIRE(afon_manifest::run(invalid, output, error) ==
          afon_manifest::usage_error_exit_code);

  temporary_directory directory;
  const auto malformed = directory.path() / "bad.afon";
  write_file(malformed, "not a manifest\n");
  const auto root = directory.path().string();
  const auto manifest_path = malformed.string();
  const std::vector<std::string_view> verify = {
      "verify", root, manifest_path};
  output.str("");
  error.str("");
  REQUIRE(afon_manifest::run(verify, output, error) ==
          afon_manifest::manifest_error_exit_code);
  REQUIRE(error.str().find("unsupported manifest header") != std::string::npos);
}

struct test_case {
  const char* name;
  void (*function)();
};

}  // namespace

int main() {
  const std::vector<test_case> tests = {
      {"manifests are reproducible and use SHA-256",
       manifests_are_reproducible_and_use_sha256},
      {"verification classifies tree changes",
       verification_classifies_tree_changes},
      {"verification reports unreadable files",
       verification_reports_unreadable_files_when_permissions_apply},
      {"malformed manifests are rejected", malformed_manifests_are_rejected},
      {"CLI creates and verifies an internal manifest",
       cli_creates_and_verifies_an_internal_manifest},
      {"CLI rejects invalid arguments and manifests",
       cli_rejects_invalid_arguments_and_manifests},
  };

  std::size_t failures = 0;
  for (const auto& test : tests) {
    try {
      test.function();
      std::cout << "[PASS] " << test.name << '\n';
    } catch (const std::exception& exception) {
      ++failures;
      std::cerr << "[FAIL] " << test.name << ": " << exception.what() << '\n';
    } catch (...) {
      ++failures;
      std::cerr << "[FAIL] " << test.name << ": unknown exception\n";
    }
  }

  std::cout << tests.size() - failures << "/" << tests.size()
            << " tests passed\n";
  return failures == 0 ? 0 : 1;
}
