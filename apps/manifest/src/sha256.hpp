#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <stop_token>
#include <string>

namespace afon_manifest::detail {

class sha256 {
 public:
  void update(const std::uint8_t* data, std::size_t size);
  [[nodiscard]] auto finish() -> std::string;

 private:
  void transform(const std::uint8_t* block);

  std::array<std::uint32_t, 8> state_ = {
      0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
      0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
  };
  std::array<std::uint8_t, 64> buffer_{};
  std::size_t buffer_size_ = 0;
  std::uint64_t total_size_ = 0;
  bool finished_ = false;
};

[[nodiscard]] auto sha256_file(const std::filesystem::path& path,
                               std::uintmax_t expected_size,
                               std::stop_token stop) -> std::string;

}  // namespace afon_manifest::detail
