#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "config.hpp"
#include "event.hpp"
#include "state.hpp"
#include "util.hpp"

namespace gw {

using EmitFn = std::function<void(ProposalEvent)>;

// A listener for one governance feed. Each source runs on its own thread(s)
// with its own HTTP connection(s), so a slow forum never blocks the others.
//
// New-item detection: every item has a monotonically increasing key (topic id
// for Discourse, creation time for Snapshot). On first ever start the source
// "baselines" (records the current max key, emits nothing) so existing
// proposals are never mistaken for new ones. After that, anything above the
// persisted floor is new.
class Source {
 public:
  Source(const SourceConfig& cfg, std::string user_agent, StateStore& state, EmitFn emit,
         const std::atomic<bool>& stop);
  virtual ~Source();
  Source(const Source&) = delete;
  Source& operator=(const Source&) = delete;

  virtual void start() = 0;
  virtual void join();

  const SourceConfig& config() const { return cfg_; }
  int64_t last_ok_ms() const { return last_ok_.load(); }

 protected:
  bool claim(int64_t key, const std::string& id);  // true exactly once per new item
  void unclaim(const std::string& id);             // after a transient fetch failure
  void mark_ok() { last_ok_.store(now_ms()); }
  void publish(ProposalEvent ev, int64_t key);
  void set_baseline(int64_t max_key);
  bool baselined() const { return floor_.has_value(); }

  SourceConfig cfg_;
  std::string ua_;
  StateStore& state_;
  EmitFn emit_;
  const std::atomic<bool>& stop_;
  std::vector<std::thread> threads_;

 private:
  std::optional<int64_t> floor_;  // written before worker threads read it
  std::mutex mu_;
  std::set<std::string> claimed_;
  std::atomic<int64_t> last_ok_{0};
};

std::unique_ptr<Source> make_source(const SourceConfig& cfg, std::string user_agent,
                                    StateStore& state, EmitFn emit, const std::atomic<bool>& stop);

}  // namespace gw
