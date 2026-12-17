#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gw {

int64_t now_ms();  // wall clock, epoch milliseconds

// Sleeps up to `ms`, waking early (returning false) if `stop` becomes true.
bool sleep_for_ms(int64_t ms, const std::atomic<bool>& stop);

// Uniformly random value in [base*(1-frac), base*(1+frac)].
int64_t jitter_ms(int64_t base, double frac);

// Remote text is attacker-controlled: strip control chars / ANSI escapes and
// cap the length before it goes anywhere near logs or notifications.
std::string sanitize(std::string_view in, size_t max_len = 300);

// Discourse "cooked" HTML -> plain text (tags removed, common entities decoded).
std::string html_to_text(std::string_view html, size_t max_len = 256 * 1024);

// "2026-09-03T13:38:55.906Z" -> epoch ms. nullopt on malformed input.
std::optional<int64_t> parse_iso8601_ms(std::string_view s);

std::string random_hex(size_t n_bytes);
std::string to_hex(const uint8_t* p, size_t n);
std::optional<std::vector<uint8_t>> from_hex(std::string_view s);

// Zeroes memory in a way the optimizer may not elide.
void secure_zero(void* p, size_t n);

// Fixed-size secret buffer: locked in RAM (best effort, never swapped) and
// wiped on destruction. Non-copyable.
class SecretBytes {
 public:
  explicit SecretBytes(size_t n);
  ~SecretBytes();
  SecretBytes(const SecretBytes&) = delete;
  SecretBytes& operator=(const SecretBytes&) = delete;
  uint8_t* data() { return buf_.data(); }
  const uint8_t* data() const { return buf_.data(); }
  size_t size() const { return buf_.size(); }

 private:
  std::vector<uint8_t> buf_;
};

std::optional<std::string> read_file(const std::string& path, size_t max_bytes = 1 << 20);

// Writes atomically: temp file (mode 0600) + fsync + rename.
bool write_file_atomic(const std::string& path, std::string_view data);

}  // namespace gw
