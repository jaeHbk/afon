#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "afon/runtime.hpp"
#include "afon_dupes/finder.hpp"
#include "afon_logs/analyzer.hpp"

namespace {

namespace fs = std::filesystem;
using clock_type = std::chrono::steady_clock;

enum class profile {
  small_files,
  large_files,
  mostly_unique,
  duplicate_heavy,
};

struct benchmark_options {
  std::size_t files = 32;
  std::size_t small_bytes = 4 * 1024;
  std::size_t large_bytes = 1024 * 1024;
  std::size_t iterations = 3;
  std::uint64_t seed = 0xAF02026U;
  std::vector<std::size_t> workers = {1, 2, 4};
  std::vector<std::size_t> queue_capacities = {1, 64};
  std::vector<profile> profiles = {
      profile::small_files,
      profile::large_files,
      profile::mostly_unique,
      profile::duplicate_heavy,
  };
  fs::path dataset_root;
  bool show_help = false;
};

struct duplicate_dataset {
  fs::path root;
  profile selected_profile = profile::small_files;
  std::size_t files = 0;
  std::uintmax_t file_size = 0;
  std::uintmax_t processed_bytes = 0;
  std::size_t expected_groups = 0;
  std::size_t expected_duplicate_files = 0;
};

struct log_dataset {
  fs::path root;
  profile selected_profile = profile::small_files;
  std::uintmax_t processed_bytes = 0;
  afon_logs::analysis_result expected;
};

struct observation {
  std::uint64_t elapsed_ns = 0;
  std::uintmax_t processed_bytes = 0;
  std::size_t peak_queued = 0;
  std::size_t peak_active = 0;
  std::uint64_t result_count = 0;
  std::uint64_t checksum = 0;
};

class splitmix64 {
 public:
  explicit splitmix64(std::uint64_t seed) : state_(seed) {}

  [[nodiscard]] auto next() noexcept -> std::uint64_t {
    auto value = (state_ += 0x9e3779b97f4a7c15ULL);
    value = (value ^ (value >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27U)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31U);
  }

 private:
  std::uint64_t state_;
};

class dataset_workspace {
 public:
  explicit dataset_workspace(const fs::path& requested) {
    if (!requested.empty()) {
      root_ = fs::absolute(requested).lexically_normal();
      std::error_code error;
      if (!fs::create_directory(root_, error)) {
        throw std::runtime_error(
            error ? "cannot create dataset root: " + error.message()
                  : "dataset root already exists");
      }
      return;
    }

    remove_on_destroy_ = true;
    static std::atomic<std::uint64_t> sequence = 0;
    const auto timestamp =
        clock_type::now().time_since_epoch().count();
    for (std::size_t attempt = 0; attempt < 100; ++attempt) {
      root_ = fs::temp_directory_path() /
              ("afon-app-benchmark-" + std::to_string(timestamp) + "-" +
               std::to_string(sequence.fetch_add(1)));
      std::error_code error;
      if (fs::create_directory(root_, error)) {
        return;
      }
    }
    throw std::runtime_error("cannot create temporary dataset root");
  }

  ~dataset_workspace() {
    if (remove_on_destroy_) {
      std::error_code error;
      fs::remove_all(root_, error);
    }
  }

  dataset_workspace(const dataset_workspace&) = delete;
  auto operator=(const dataset_workspace&) -> dataset_workspace& = delete;

  [[nodiscard]] auto root() const -> const fs::path& { return root_; }

 private:
  fs::path root_;
  bool remove_on_destroy_ = false;
};

[[nodiscard]] auto parse_positive_size(std::string_view text,
                                       std::string_view option)
    -> std::size_t {
  std::size_t value = 0;
  const auto [position, error] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (text.empty() || error != std::errc{} ||
      position != text.data() + text.size() || value == 0) {
    throw std::invalid_argument(std::string(option) +
                                " requires a positive integer");
  }
  return value;
}

[[nodiscard]] auto parse_seed(std::string_view text) -> std::uint64_t {
  std::uint64_t value = 0;
  const auto [position, error] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (text.empty() || error != std::errc{} ||
      position != text.data() + text.size()) {
    throw std::invalid_argument("--seed requires an unsigned integer");
  }
  return value;
}

[[nodiscard]] auto parse_size_list(std::string_view text,
                                   std::string_view option)
    -> std::vector<std::size_t> {
  std::vector<std::size_t> values;
  std::size_t cursor = 0;
  while (cursor <= text.size()) {
    const auto comma = text.find(',', cursor);
    const auto item = text.substr(
        cursor, comma == std::string_view::npos ? text.size() - cursor
                                                : comma - cursor);
    values.push_back(parse_positive_size(item, option));
    if (comma == std::string_view::npos) {
      break;
    }
    cursor = comma + 1;
  }
  std::sort(values.begin(), values.end());
  values.erase(std::unique(values.begin(), values.end()), values.end());
  return values;
}

[[nodiscard]] auto profile_name(profile selected) -> std::string_view {
  switch (selected) {
    case profile::small_files:
      return "small-files";
    case profile::large_files:
      return "large-files";
    case profile::mostly_unique:
      return "mostly-unique";
    case profile::duplicate_heavy:
      return "duplicate-heavy";
  }
  return "unknown";
}

[[nodiscard]] auto parse_profile(std::string_view name) -> profile {
  if (name == "small-files") {
    return profile::small_files;
  }
  if (name == "large-files") {
    return profile::large_files;
  }
  if (name == "mostly-unique") {
    return profile::mostly_unique;
  }
  if (name == "duplicate-heavy") {
    return profile::duplicate_heavy;
  }
  throw std::invalid_argument("unknown profile: " + std::string(name));
}

[[nodiscard]] auto parse_profiles(std::string_view text)
    -> std::vector<profile> {
  std::vector<profile> profiles;
  std::size_t cursor = 0;
  while (cursor <= text.size()) {
    const auto comma = text.find(',', cursor);
    const auto item = text.substr(
        cursor, comma == std::string_view::npos ? text.size() - cursor
                                                : comma - cursor);
    profiles.push_back(parse_profile(item));
    if (comma == std::string_view::npos) {
      break;
    }
    cursor = comma + 1;
  }
  std::sort(profiles.begin(), profiles.end(),
            [](profile left, profile right) {
              return static_cast<int>(left) < static_cast<int>(right);
            });
  profiles.erase(std::unique(profiles.begin(), profiles.end()),
                 profiles.end());
  return profiles;
}

[[nodiscard]] auto parse_options(int argc, char* argv[])
    -> benchmark_options {
  benchmark_options options;
  for (int index = 1; index < argc; ++index) {
    const std::string_view argument(argv[index]);
    if (argument == "--help" || argument == "-h") {
      options.show_help = true;
      return options;
    }

    auto value_for = [&](std::string_view name)
        -> std::pair<bool, std::string_view> {
      if (argument == name) {
        if (index + 1 >= argc) {
          throw std::invalid_argument(std::string(name) + " requires a value");
        }
        return {true, argv[++index]};
      }
      const std::string prefix = std::string(name) + "=";
      if (argument.starts_with(prefix)) {
        return {true, argument.substr(prefix.size())};
      }
      return {false, {}};
    };

    if (const auto [matched, value] = value_for("--files"); matched) {
      options.files = parse_positive_size(value, "--files");
    } else if (const auto [matched, value] = value_for("--small-bytes");
               matched) {
      options.small_bytes = parse_positive_size(value, "--small-bytes");
    } else if (const auto [matched, value] = value_for("--large-bytes");
               matched) {
      options.large_bytes = parse_positive_size(value, "--large-bytes");
    } else if (const auto [matched, value] = value_for("--iterations");
               matched) {
      options.iterations = parse_positive_size(value, "--iterations");
    } else if (const auto [matched, value] = value_for("--seed"); matched) {
      options.seed = parse_seed(value);
    } else if (const auto [matched, value] = value_for("--workers"); matched) {
      options.workers = parse_size_list(value, "--workers");
    } else if (const auto [matched, value] =
                   value_for("--queue-capacities");
               matched) {
      options.queue_capacities =
          parse_size_list(value, "--queue-capacities");
    } else if (const auto [matched, value] = value_for("--profiles");
               matched) {
      options.profiles = parse_profiles(value);
    } else if (const auto [matched, value] = value_for("--dataset-root");
               matched) {
      options.dataset_root = fs::path(value);
    } else {
      throw std::invalid_argument("unknown option: " +
                                  std::string(argument));
    }
  }

  if (options.small_bytes < 8 || options.large_bytes < 8) {
    throw std::invalid_argument("dataset file sizes must be at least 8 bytes");
  }
  return options;
}

[[nodiscard]] auto usage() -> std::string_view {
  return "Usage: afon_application_benchmark [options]\n"
         "\n"
         "Options:\n"
         "  --files <count>               Files per dataset (default: 32)\n"
         "  --small-bytes <count>         Small file target (default: 4096)\n"
         "  --large-bytes <count>         Large file target (default: 1048576)\n"
         "  --iterations <count>          Measured runs (default: 3)\n"
         "  --seed <value>                Dataset seed (default: 183509030)\n"
         "  --workers <list>              Worker counts (default: 1,2,4)\n"
         "  --queue-capacities <list>     Queue sizes (default: 1,64)\n"
         "  --profiles <list>             Dataset profiles\n"
         "  --dataset-root <new-path>     Keep generated datasets at path\n"
         "  -h, --help                    Show this help\n";
}

[[nodiscard]] auto platform_name() -> std::string_view {
#if defined(_WIN32)
  return "windows";
#elif defined(__APPLE__)
  return "macos";
#elif defined(__linux__)
  return "linux";
#else
  return "unknown";
#endif
}

[[nodiscard]] auto compiler_name() -> std::string {
#if defined(__clang__)
  return "clang-" + std::to_string(__clang_major__) + "." +
         std::to_string(__clang_minor__);
#elif defined(__GNUC__)
  return "gcc-" + std::to_string(__GNUC__) + "." +
         std::to_string(__GNUC_MINOR__);
#elif defined(_MSC_VER)
  return "msvc-" + std::to_string(_MSC_VER);
#else
  return "unknown";
#endif
}

[[nodiscard]] auto numbered_name(std::size_t index,
                                 std::string_view extension) -> std::string {
  std::ostringstream output;
  output << "file-" << std::setw(6) << std::setfill('0') << index << extension;
  return output.str();
}

void write_binary_file(const fs::path& path, std::size_t size,
                       std::uint64_t seed, std::uint64_t identity) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    throw std::runtime_error("cannot create dataset file: " +
                             path.generic_string());
  }

  constexpr std::size_t chunk_size = 64 * 1024;
  std::array<char, chunk_size> buffer{};
  splitmix64 random(seed ^ (identity * 0xd6e8feb86659fd93ULL));
  std::size_t written = 0;
  while (written < size) {
    const auto count = std::min(buffer.size(), size - written);
    for (std::size_t offset = 0; offset < count; offset += 8) {
      const auto value = random.next();
      const auto block_size = std::min<std::size_t>(8, count - offset);
      for (std::size_t byte = 0; byte < block_size; ++byte) {
        buffer[offset + byte] =
            static_cast<char>(value >> (byte * 8U));
      }
    }
    output.write(buffer.data(), static_cast<std::streamsize>(count));
    written += count;
  }
  if (!output) {
    throw std::runtime_error("cannot write dataset file: " +
                             path.generic_string());
  }
}

[[nodiscard]] auto duplicate_identity(profile selected, std::size_t index,
                                      std::size_t files) -> std::uint64_t {
  if (selected == profile::mostly_unique && files > 1 &&
      index == files - 1) {
    return static_cast<std::uint64_t>(files - 2);
  }
  if (selected == profile::duplicate_heavy) {
    const auto identities =
        std::max<std::size_t>(1, std::min<std::size_t>(4, (files + 3) / 4));
    return static_cast<std::uint64_t>(index % identities);
  }
  return static_cast<std::uint64_t>(index);
}

[[nodiscard]] auto generate_duplicate_dataset(
    const fs::path& root, profile selected, const benchmark_options& options)
    -> duplicate_dataset {
  fs::create_directories(root);
  const auto size = selected == profile::large_files
                        ? options.large_bytes
                        : options.small_bytes;
  std::map<std::uint64_t, std::size_t> identity_counts;

  for (std::size_t index = 0; index < options.files; ++index) {
    const auto identity =
        duplicate_identity(selected, index, options.files);
    ++identity_counts[identity];
    write_binary_file(root / numbered_name(index, ".bin"), size,
                      options.seed, identity);
  }

  duplicate_dataset dataset{
      .root = root,
      .selected_profile = selected,
      .files = options.files,
      .file_size = size,
      .processed_bytes =
          static_cast<std::uintmax_t>(options.files) * size,
  };
  for (const auto& [identity, count] : identity_counts) {
    static_cast<void>(identity);
    if (count > 1) {
      ++dataset.expected_groups;
      dataset.expected_duplicate_files += count;
    }
  }
  return dataset;
}

[[nodiscard]] auto log_line(std::size_t file_index, std::size_t line_index,
                            splitmix64& random,
                            afon_logs::analysis_result& expected)
    -> std::string {
  constexpr std::array<unsigned int, 4> statuses = {200, 201, 404, 500};
  const auto status = statuses[(file_index + line_index) % statuses.size()];
  const auto endpoint =
      "/item/" + std::to_string((file_index * 7 + line_index) % 32);
  const auto bytes = random.next() % 4096U;

  ++expected.lines_total;
  ++expected.valid_lines;
  expected.bytes_sent += bytes;
  ++expected.status_counts[status];
  ++expected.endpoint_counts[endpoint];

  return "127.0.0.1 - user [10/Oct/2000:13:55:36 -0700] \"GET " +
         endpoint + " HTTP/1.0\" " + std::to_string(status) + " " +
         std::to_string(bytes) + "\n";
}

[[nodiscard]] auto generate_log_dataset(
    const fs::path& root, profile selected, const benchmark_options& options)
    -> log_dataset {
  fs::create_directories(root);
  const auto target_size = selected == profile::large_files
                               ? options.large_bytes
                               : options.small_bytes;
  log_dataset dataset{
      .root = root,
      .selected_profile = selected,
  };
  splitmix64 random(options.seed ^ 0x4c4f4753U);

  for (std::size_t file_index = 0; file_index < options.files; ++file_index) {
    const auto path = root / numbered_name(file_index, ".log");
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
      throw std::runtime_error("cannot create log dataset file");
    }

    std::size_t written = 0;
    std::size_t line_index = 0;
    while (written < target_size) {
      const auto line =
          log_line(file_index, line_index++, random, dataset.expected);
      output.write(line.data(), static_cast<std::streamsize>(line.size()));
      written += line.size();
    }
    if (!output) {
      throw std::runtime_error("cannot write log dataset file");
    }
    dataset.processed_bytes += written;
    ++dataset.expected.files_processed;
  }
  return dataset;
}

[[nodiscard]] auto regular_files(const fs::path& root)
    -> std::vector<fs::path> {
  std::vector<fs::path> files;
  for (const auto& entry : fs::recursive_directory_iterator(root)) {
    if (entry.is_regular_file()) {
      files.push_back(entry.path().lexically_relative(root));
    }
  }
  std::sort(files.begin(), files.end());
  return files;
}

[[nodiscard]] auto files_equal(const fs::path& left, const fs::path& right)
    -> bool {
  std::ifstream left_input(left, std::ios::binary);
  std::ifstream right_input(right, std::ios::binary);
  if (!left_input || !right_input) {
    throw std::runtime_error("cannot compare generated datasets");
  }

  constexpr std::size_t buffer_size = 64 * 1024;
  std::array<char, buffer_size> left_buffer{};
  std::array<char, buffer_size> right_buffer{};
  while (left_input || right_input) {
    left_input.read(left_buffer.data(),
                    static_cast<std::streamsize>(left_buffer.size()));
    right_input.read(right_buffer.data(),
                     static_cast<std::streamsize>(right_buffer.size()));
    const auto left_count = left_input.gcount();
    const auto right_count = right_input.gcount();
    if (left_count != right_count ||
        !std::equal(left_buffer.begin(),
                    left_buffer.begin() + left_count,
                    right_buffer.begin())) {
      return false;
    }
  }
  return left_input.eof() && right_input.eof();
}

[[nodiscard]] auto trees_equal(const fs::path& left, const fs::path& right)
    -> bool {
  const auto left_files = regular_files(left);
  const auto right_files = regular_files(right);
  if (left_files != right_files) {
    return false;
  }
  return std::all_of(left_files.begin(), left_files.end(),
                     [&](const fs::path& relative) {
                       return files_equal(left / relative, right / relative);
                     });
}

[[nodiscard]] auto duplicate_checksum(const afon_dupes::scan_result& result)
    -> std::uint64_t {
  std::uint64_t checksum =
      static_cast<std::uint64_t>(result.files_discovered) * 31U +
      static_cast<std::uint64_t>(result.files_hashed);
  for (const auto& group : result.groups) {
    checksum = checksum * 131U + group.file_size;
    checksum = checksum * 131U + group.files.size();
  }
  return checksum;
}

[[nodiscard]] auto log_checksum(const afon_logs::analysis_result& result)
    -> std::uint64_t {
  std::uint64_t checksum =
      result.lines_total * 31U + result.valid_lines * 17U +
      result.malformed_lines * 13U + result.bytes_sent;
  for (const auto& [status, count] : result.status_counts) {
    checksum = checksum * 131U + status;
    checksum = checksum * 131U + count;
  }
  for (const auto& [endpoint, count] : result.endpoint_counts) {
    for (const unsigned char character : endpoint) {
      checksum = checksum * 131U + character;
    }
    checksum = checksum * 131U + count;
  }
  return checksum;
}

[[nodiscard]] auto run_duplicate(const duplicate_dataset& dataset,
                                 std::size_t workers,
                                 std::size_t queue_capacity) -> observation {
  afon::runtime runtime({
      .workers = workers,
      .queue_capacity = queue_capacity,
  });
  const auto started = clock_type::now();
  const auto result = afon_dupes::find_duplicates(dataset.root, runtime);
  const auto elapsed = clock_type::now() - started;
  const auto stats = runtime.stats();
  runtime.shutdown(afon::shutdown_mode::drain);

  std::size_t duplicate_files = 0;
  for (const auto& group : result.groups) {
    duplicate_files += group.files.size();
    if (group.file_size != dataset.file_size) {
      throw std::runtime_error("duplicate benchmark file size mismatch");
    }
  }
  const auto expected_hashed = dataset.files > 1 ? dataset.files : 0;
  if (result.files_discovered != dataset.files ||
      result.files_hashed != expected_hashed ||
      result.groups.size() != dataset.expected_groups ||
      duplicate_files != dataset.expected_duplicate_files) {
    throw std::runtime_error("duplicate benchmark correctness check failed");
  }

  return {
      .elapsed_ns = static_cast<std::uint64_t>(
          std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count()),
      .processed_bytes = dataset.processed_bytes,
      .peak_queued = stats.peak_queued,
      .peak_active = stats.peak_active,
      .result_count = result.groups.size(),
      .checksum = duplicate_checksum(result),
  };
}

[[nodiscard]] auto run_logs(const log_dataset& dataset, std::size_t workers,
                            std::size_t queue_capacity) -> observation {
  afon::runtime runtime({
      .workers = workers,
      .queue_capacity = queue_capacity,
  });
  const auto started = clock_type::now();
  const auto result = afon_logs::analyze_logs({dataset.root}, runtime);
  const auto elapsed = clock_type::now() - started;
  const auto stats = runtime.stats();
  runtime.shutdown(afon::shutdown_mode::drain);

  if (result != dataset.expected) {
    throw std::runtime_error("log benchmark correctness check failed");
  }
  return {
      .elapsed_ns = static_cast<std::uint64_t>(
          std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count()),
      .processed_bytes = dataset.processed_bytes,
      .peak_queued = stats.peak_queued,
      .peak_active = stats.peak_active,
      .result_count = result.valid_lines,
      .checksum = log_checksum(result),
  };
}

void print_observation(std::string_view application, profile selected,
                       const benchmark_options& options,
                       std::size_t workers, std::size_t queue_capacity,
                       std::size_t iteration, const observation& measured) {
  const auto elapsed_seconds =
      static_cast<double>(std::max<std::uint64_t>(1, measured.elapsed_ns)) /
      1'000'000'000.0;
  const auto mib_per_second =
      static_cast<double>(measured.processed_bytes) /
      (1024.0 * 1024.0 * elapsed_seconds);

  std::cout << platform_name() << ',' << compiler_name() << ','
            << std::thread::hardware_concurrency() << ',' << application << ','
            << profile_name(selected) << ',' << options.seed << ','
            << options.files << ',' << workers << ',' << queue_capacity << ','
            << iteration << ',' << measured.elapsed_ns << ','
            << measured.processed_bytes << ',' << std::fixed
            << std::setprecision(3) << mib_per_second << ','
            << measured.peak_queued << ',' << measured.peak_active << ','
            << measured.result_count << ',' << measured.checksum << '\n';
}

void run_benchmarks(const benchmark_options& options) {
  dataset_workspace workspace(options.dataset_root);
  const auto primary = workspace.root() / "datasets";
  const auto replica = workspace.root() / "reproducibility-check";
  std::vector<duplicate_dataset> duplicate_datasets;
  std::vector<log_dataset> log_datasets;

  for (const auto selected : options.profiles) {
    const auto name = std::string(profile_name(selected));
    duplicate_datasets.push_back(generate_duplicate_dataset(
        primary / "dupes" / name, selected, options));
    static_cast<void>(generate_duplicate_dataset(
        replica / "dupes" / name, selected, options));

    if (selected == profile::small_files ||
        selected == profile::large_files) {
      log_datasets.push_back(generate_log_dataset(
          primary / "logs" / name, selected, options));
      static_cast<void>(generate_log_dataset(
          replica / "logs" / name, selected, options));
    }
  }

  if (!trees_equal(primary, replica)) {
    throw std::runtime_error("dataset reproducibility check failed");
  }
  std::error_code remove_error;
  fs::remove_all(replica, remove_error);
  if (remove_error) {
    throw std::runtime_error("cannot remove reproducibility dataset");
  }

  std::cout
      << "platform,compiler,hardware_concurrency,application,profile,seed,"
         "file_count,workers,queue_capacity,iteration,elapsed_ns,"
         "processed_bytes,mib_per_second,peak_queued,peak_active,"
         "result_count,checksum\n";

  for (const auto& dataset : duplicate_datasets) {
    for (const auto workers : options.workers) {
      for (const auto capacity : options.queue_capacities) {
        static_cast<void>(run_duplicate(dataset, workers, capacity));
        for (std::size_t iteration = 1; iteration <= options.iterations;
             ++iteration) {
          print_observation(
              "dupes", dataset.selected_profile, options, workers, capacity,
              iteration, run_duplicate(dataset, workers, capacity));
        }
      }
    }
  }

  for (const auto& dataset : log_datasets) {
    for (const auto workers : options.workers) {
      for (const auto capacity : options.queue_capacities) {
        static_cast<void>(run_logs(dataset, workers, capacity));
        for (std::size_t iteration = 1; iteration <= options.iterations;
             ++iteration) {
          print_observation(
              "logs", dataset.selected_profile, options, workers, capacity,
              iteration, run_logs(dataset, workers, capacity));
        }
      }
    }
  }
}

}  // namespace

int main(int argc, char* argv[]) {
  try {
    const auto options = parse_options(argc, argv);
    if (options.show_help) {
      std::cout << usage();
      return 0;
    }
    run_benchmarks(options);
    return 0;
  } catch (const std::exception& exception) {
    std::cerr << "error: " << exception.what() << '\n';
    return 1;
  }
}
