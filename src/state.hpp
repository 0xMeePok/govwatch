#pragma once

#include <cstdint>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>

namespace gw {

// Small durable state: per-source high-water marks (so restarts don't replay
// old proposals) and trade history (for cooldown / daily caps).
// Thread-safe; every mutation is written atomically to disk (mode 0600).
class StateStore {
 public:
  explicit StateStore(std::string path);

  std::optional<int64_t> floor(const std::string& source);
  void advance_floor(const std::string& source, int64_t value);

  void record_trade(const std::string& coin, const std::string& source, const std::string& id,
                    int64_t ts_ms);
  std::optional<int64_t> last_trade_ms(const std::string& coin);
  int trades_since(int64_t ts_ms);

 private:
  void save_locked();

  std::mutex mu_;
  std::string path_;
  nlohmann::json j_;
};

}  // namespace gw
