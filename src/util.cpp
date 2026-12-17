#include "util.hpp"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <random>
#include <stdexcept>
#include <thread>

namespace gw {

int64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

bool sleep_for_ms(int64_t ms, const std::atomic<bool>& stop) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (!stop.load(std::memory_order_relaxed)) {
    const auto left = deadline - std::chrono::steady_clock::now();
    if (left <= std::chrono::milliseconds(0)) return true;
    std::this_thread::sleep_for(std::min<std::chrono::steady_clock::duration>(
        left, std::chrono::milliseconds(100)));
  }
  return false;
}

int64_t jitter_ms(int64_t base, double frac) {
  thread_local std::mt19937_64 rng{std::random_device{}()};
  std::uniform_real_distribution<double> d(1.0 - frac, 1.0 + frac);
  return static_cast<int64_t>(static_cast<double>(base) * d(rng));
}

std::string sanitize(std::string_view in, size_t max_len) {
  std::string out;
  out.reserve(std::min(in.size(), max_len));
  for (size_t i = 0; i < in.size() && out.size() < max_len; ++i) {
    const auto c = static_cast<unsigned char>(in[i]);
    if (c == 0x1b) continue;                           // ESC: drop terminal escapes
    if (c < 0x20 || c == 0x7f) { out.push_back(' '); continue; }
    out.push_back(static_cast<char>(c));               // keep UTF-8 bytes as-is
  }
  if (in.size() > max_len) out += "...";
  return out;
}

namespace {

void append_codepoint_ascii(std::string& out, long cp) {
  if (cp >= 0x20 && cp < 0x7f) out.push_back(static_cast<char>(cp));
  else out.push_back(' ');
}

}  // namespace

std::string html_to_text(std::string_view html, size_t max_len) {
  std::string out;
  out.reserve(std::min(html.size(), max_len));
  bool last_space = true;
  auto put = [&](char c) {
    const bool sp = (c == ' ' || c == '\n' || c == '\t' || c == '\r');
    if (sp) {
      if (!last_space) out.push_back(' ');
      last_space = true;
    } else {
      out.push_back(c);
      last_space = false;
    }
  };
  for (size_t i = 0; i < html.size() && out.size() < max_len; ++i) {
    const char c = html[i];
    if (c == '<') {
      const size_t end = html.find('>', i);
      if (end == std::string_view::npos) break;
      i = end;
      put(' ');
    } else if (c == '&') {
      const size_t end = html.find(';', i);
      if (end == std::string_view::npos || end - i > 10) { put('&'); continue; }
      const std::string_view ent = html.substr(i + 1, end - i - 1);
      std::string decoded;
      if (ent == "amp") decoded = "&";
      else if (ent == "lt") decoded = "<";
      else if (ent == "gt") decoded = ">";
      else if (ent == "quot") decoded = "\"";
      else if (ent == "apos" || ent == "#39") decoded = "'";
      else if (ent == "nbsp") decoded = " ";
      else if (!ent.empty() && ent[0] == '#') {
        const bool hex = ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X');
        const std::string num(ent.substr(hex ? 2 : 1));
        char* endp = nullptr;
        const long cp = std::strtol(num.c_str(), &endp, hex ? 16 : 10);
        if (endp && *endp == '\0') append_codepoint_ascii(decoded, cp);
      }
      if (decoded.empty()) { put('&'); continue; }
      for (char d : decoded) put(d);
      i = end;
    } else {
      put(c);
    }
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

std::optional<int64_t> parse_iso8601_ms(std::string_view s) {
  int y, mo, d, h, mi, sec;
  const std::string str(s.substr(0, 40));
  int consumed = 0;
  if (std::sscanf(str.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d%n", &y, &mo, &d, &h, &mi, &sec,
                  &consumed) != 6)
    return std::nullopt;
  int millis = 0;
  if (static_cast<size_t>(consumed) < str.size() && str[static_cast<size_t>(consumed)] == '.') {
    int digits = 0;
    for (size_t i = static_cast<size_t>(consumed) + 1; i < str.size() && std::isdigit(static_cast<unsigned char>(str[i])); ++i) {
      if (digits < 3) millis = millis * 10 + (str[i] - '0');
      ++digits;
    }
    while (digits > 0 && digits < 3) { millis *= 10; ++digits; }
  }
  std::tm tm{};
  tm.tm_year = y - 1900;
  tm.tm_mon = mo - 1;
  tm.tm_mday = d;
  tm.tm_hour = h;
  tm.tm_min = mi;
  tm.tm_sec = sec;
  const std::time_t t = timegm(&tm);
  if (t == static_cast<std::time_t>(-1)) return std::nullopt;
  return static_cast<int64_t>(t) * 1000 + millis;
}

std::string to_hex(const uint8_t* p, size_t n) {
  static const char* const kDigits = "0123456789abcdef";
  std::string s(n * 2, '0');
  for (size_t i = 0; i < n; ++i) {
    s[2 * i] = kDigits[p[i] >> 4];
    s[2 * i + 1] = kDigits[p[i] & 0xf];
  }
  return s;
}

std::optional<std::vector<uint8_t>> from_hex(std::string_view s) {
  if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s.remove_prefix(2);
  if (s.size() % 2 != 0) return std::nullopt;
  auto nib = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  std::vector<uint8_t> out(s.size() / 2);
  for (size_t i = 0; i < out.size(); ++i) {
    const int hi = nib(s[2 * i]), lo = nib(s[2 * i + 1]);
    if (hi < 0 || lo < 0) return std::nullopt;
    out[i] = static_cast<uint8_t>((hi << 4) | lo);
  }
  return out;
}

std::string random_hex(size_t n_bytes) {
  std::vector<uint8_t> buf(n_bytes);
  std::ifstream f("/dev/urandom", std::ios::binary);
  if (!f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(n_bytes)))
    throw std::runtime_error("cannot read /dev/urandom");
  return to_hex(buf.data(), buf.size());
}

void secure_zero(void* p, size_t n) {
  volatile auto* v = static_cast<volatile uint8_t*>(p);
  while (n--) *v++ = 0;
}

SecretBytes::SecretBytes(size_t n) : buf_(n, 0) {
  if (n) ::mlock(buf_.data(), n);  // best effort; failure is non-fatal
}

SecretBytes::~SecretBytes() {
  if (!buf_.empty()) {
    secure_zero(buf_.data(), buf_.size());
    ::munlock(buf_.data(), buf_.size());
  }
}

std::optional<std::string> read_file(const std::string& path, size_t max_bytes) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return std::nullopt;
  std::string s;
  s.resize(max_bytes);
  f.read(s.data(), static_cast<std::streamsize>(max_bytes));
  s.resize(static_cast<size_t>(f.gcount()));
  return s;
}

bool write_file_atomic(const std::string& path, std::string_view data) {
  const std::string tmp = path + ".tmp";
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return false;
  size_t off = 0;
  while (off < data.size()) {
    const ssize_t w = ::write(fd, data.data() + off, data.size() - off);
    if (w <= 0) { ::close(fd); return false; }
    off += static_cast<size_t>(w);
  }
  if (::fsync(fd) != 0) { ::close(fd); return false; }
  ::close(fd);
  return ::rename(tmp.c_str(), path.c_str()) == 0;
}

}  // namespace gw
