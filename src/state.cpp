#include "state.hpp"

#include "log.hpp"
#include "util.hpp"

namespace gw {

StateStore::StateStore(std::string path) : path_(std::move(path)) {
  j_ = {{"sources", nlohmann::json::object()}, {"trades", nlohmann::json::array()}};
  if (auto text = read_file(path_)) {
    try {
      auto parsed = nlohmann::json::parse(*text);
      if (parsed.contains("sources")) j_["sources"] = parsed["sources"];
      if (parsed.contains("trades")) j_["trades"] = parsed["trades"];
      LOG_INFO("state loaded from ", path_);
    } catch (const std::exception& e) {
      // Refuse to silently reset: a blank state would re-baseline sources,
      // but it would also forget cooldowns. Make the operator decide.
      throw std::runtime_error("state file " + path_ + " is corrupt (" + e.what() +
                               "); fix or delete it");
    }
  }
}

std::optional<int64_t> StateStore::floor(const std::string& source) {
  std::lock_guard lk(mu_);
  const auto& s = j_["sources"];
  if (!s.contains(source) || !s[source].contains("floor")) return std::nullopt;
  return s[source]["floor"].get<int64_t>();
}

void StateStore::advance_floor(const std::string& source, int64_t value) {
  std::lock_guard lk(mu_);
  auto& s = j_["sources"][source];
  if (s.contains("floor") && s["floor"].get<int64_t>() >= value) return;
  s["floor"] = value;
  save_locked();
}

void StateStore::record_trade(const std::string& coin, const std::string& source,
                              const std::string& id, int64_t ts_ms) {
  std::lock_guard lk(mu_);
  auto& t = j_["trades"];
  t.push_back({{"coin", coin}, {"source", source}, {"id", id}, {"ts", ts_ms}});
  while (t.size() > 200) t.erase(t.begin());
  save_locked();
}

std::optional<int64_t> StateStore::last_trade_ms(const std::string& coin) {
  std::lock_guard lk(mu_);
  std::optional<int64_t> best;
  for (const auto& t : j_["trades"])
    if (t["coin"] == coin) best = std::max(best.value_or(0), t["ts"].get<int64_t>());
  return best;
}

int StateStore::trades_since(int64_t ts_ms) {
  std::lock_guard lk(mu_);
  int n = 0;
  for (const auto& t : j_["trades"])
    if (t["ts"].get<int64_t>() >= ts_ms) ++n;
  return n;
}

void StateStore::save_locked() {
  if (!write_file_atomic(path_, j_.dump(2))) LOG_ERROR("failed to write state file ", path_);
}

}  // namespace gw
