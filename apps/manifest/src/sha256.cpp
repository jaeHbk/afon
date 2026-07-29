#include "sha256.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>

#include "afon/runtime.hpp"
#include "afon_manifest/manifest.hpp"

namespace {

constexpr std::array<std::uint32_t, 64> round_constants = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};

[[nodiscard]] constexpr auto rotate_right(std::uint32_t value,
                                          unsigned int amount)
    -> std::uint32_t {
  return (value >> amount) | (value << (32U - amount));
}

[[nodiscard]] auto display_path(const std::filesystem::path& path)
    -> std::string {
  return path.generic_string();
}

}  // namespace

namespace afon_manifest::detail {

void sha256::update(const std::uint8_t* data, std::size_t size) {
  if (finished_) {
    throw std::logic_error("cannot update a finished SHA-256 digest");
  }
  if (size > 0 && data == nullptr) {
    throw std::invalid_argument("SHA-256 input cannot be null");
  }

  total_size_ += static_cast<std::uint64_t>(size);
  while (size > 0) {
    const auto count = std::min(size, buffer_.size() - buffer_size_);
    std::copy_n(data, count, buffer_.begin() +
                                 static_cast<std::ptrdiff_t>(buffer_size_));
    buffer_size_ += count;
    data += count;
    size -= count;

    if (buffer_size_ == buffer_.size()) {
      transform(buffer_.data());
      buffer_size_ = 0;
    }
  }
}

auto sha256::finish() -> std::string {
  if (finished_) {
    throw std::logic_error("SHA-256 digest was already finished");
  }
  finished_ = true;

  const auto bit_length = total_size_ * 8U;
  buffer_[buffer_size_++] = 0x80U;
  if (buffer_size_ > 56) {
    std::fill(buffer_.begin() + static_cast<std::ptrdiff_t>(buffer_size_),
              buffer_.end(), 0U);
    transform(buffer_.data());
    buffer_size_ = 0;
  }

  std::fill(buffer_.begin() + static_cast<std::ptrdiff_t>(buffer_size_),
            buffer_.begin() + 56, 0U);
  for (std::size_t index = 0; index < 8; ++index) {
    buffer_[63 - index] =
        static_cast<std::uint8_t>(bit_length >> (index * 8U));
  }
  transform(buffer_.data());
  buffer_size_ = 0;

  constexpr char hexadecimal[] = "0123456789abcdef";
  std::string output;
  output.reserve(64);
  for (const auto word : state_) {
    for (int shift = 24; shift >= 0; shift -= 8) {
      const auto byte = static_cast<std::uint8_t>(word >> shift);
      output.push_back(hexadecimal[byte >> 4U]);
      output.push_back(hexadecimal[byte & 0x0fU]);
    }
  }
  return output;
}

void sha256::transform(const std::uint8_t* block) {
  std::array<std::uint32_t, 64> words{};
  for (std::size_t index = 0; index < 16; ++index) {
    const auto offset = index * 4;
    words[index] = (static_cast<std::uint32_t>(block[offset]) << 24U) |
                   (static_cast<std::uint32_t>(block[offset + 1]) << 16U) |
                   (static_cast<std::uint32_t>(block[offset + 2]) << 8U) |
                   static_cast<std::uint32_t>(block[offset + 3]);
  }

  for (std::size_t index = 16; index < words.size(); ++index) {
    const auto value_15 = words[index - 15];
    const auto value_2 = words[index - 2];
    const auto sigma_0 = rotate_right(value_15, 7) ^
                         rotate_right(value_15, 18) ^ (value_15 >> 3U);
    const auto sigma_1 = rotate_right(value_2, 17) ^
                         rotate_right(value_2, 19) ^ (value_2 >> 10U);
    words[index] =
        words[index - 16] + sigma_0 + words[index - 7] + sigma_1;
  }

  auto a = state_[0];
  auto b = state_[1];
  auto c = state_[2];
  auto d = state_[3];
  auto e = state_[4];
  auto f = state_[5];
  auto g = state_[6];
  auto h = state_[7];

  for (std::size_t index = 0; index < words.size(); ++index) {
    const auto sum_1 =
        rotate_right(e, 6) ^ rotate_right(e, 11) ^ rotate_right(e, 25);
    const auto choice = (e & f) ^ ((~e) & g);
    const auto temporary_1 =
        h + sum_1 + choice + round_constants[index] + words[index];
    const auto sum_0 =
        rotate_right(a, 2) ^ rotate_right(a, 13) ^ rotate_right(a, 22);
    const auto majority = (a & b) ^ (a & c) ^ (b & c);
    const auto temporary_2 = sum_0 + majority;

    h = g;
    g = f;
    f = e;
    e = d + temporary_1;
    d = c;
    c = b;
    b = a;
    a = temporary_1 + temporary_2;
  }

  state_[0] += a;
  state_[1] += b;
  state_[2] += c;
  state_[3] += d;
  state_[4] += e;
  state_[5] += f;
  state_[6] += g;
  state_[7] += h;
}

auto sha256_file(const std::filesystem::path& path,
                 std::uintmax_t expected_size, std::stop_token stop)
    -> std::string {
  if (stop.stop_requested()) {
    throw afon::task_cancelled{};
  }

  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw manifest_error("cannot open file: " + display_path(path));
  }

  constexpr std::size_t buffer_size = 64 * 1024;
  std::array<std::uint8_t, buffer_size> buffer{};
  std::uintmax_t bytes_read = 0;
  sha256 digest;

  while (input) {
    if (stop.stop_requested()) {
      throw afon::task_cancelled{};
    }

    input.read(reinterpret_cast<char*>(buffer.data()),
               static_cast<std::streamsize>(buffer.size()));
    const auto count = input.gcount();
    if (count > 0) {
      digest.update(buffer.data(), static_cast<std::size_t>(count));
      bytes_read += static_cast<std::uintmax_t>(count);
    }
  }

  if (!input.eof()) {
    throw manifest_error("cannot read file: " + display_path(path));
  }
  if (bytes_read != expected_size) {
    throw manifest_error("file size changed while reading: " +
                         display_path(path));
  }

  return digest.finish();
}

}  // namespace afon_manifest::detail
