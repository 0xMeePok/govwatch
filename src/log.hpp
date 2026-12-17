#pragma once

#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <sstream>

namespace gw {

enum class Level { Debug, Info, Warn, Error };

inline std::mutex& log_mutex() {
  static std::mutex m;
  return m;
}

// One line per call, UTC millisecond timestamps, to stderr (journald picks it up).
// Never pass secrets or un-sanitized remote text here; use sanitize() from util.hpp.
template <typename... Args>
void log(Level lvl, const Args&... args) {
  std::ostringstream os;
  (os << ... << args);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::system_clock::now().time_since_epoch())
                      .count();
  const std::time_t secs = static_cast<std::time_t>(ms / 1000);
  std::tm tm{};
  gmtime_r(&secs, &tm);
  char ts[32];
  std::strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%S", &tm);
  static const char* const kNames[] = {"DEBUG", "INFO", "WARN", "ERROR"};
  std::lock_guard lk(log_mutex());
  std::fprintf(stderr, "%s.%03dZ %-5s %s\n", ts, static_cast<int>(ms % 1000),
               kNames[static_cast<int>(lvl)], os.str().c_str());
}

}  // namespace gw

#define LOG_DEBUG(...) ::gw::log(::gw::Level::Debug, __VA_ARGS__)
#define LOG_INFO(...) ::gw::log(::gw::Level::Info, __VA_ARGS__)
#define LOG_WARN(...) ::gw::log(::gw::Level::Warn, __VA_ARGS__)
#define LOG_ERROR(...) ::gw::log(::gw::Level::Error, __VA_ARGS__)
