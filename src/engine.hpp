#pragma once

#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "classifier.hpp"
#include "config.hpp"
#include "event.hpp"
#include "hyperliquid.hpp"
#include "notifier.hpp"
#include "sources/source.hpp"
#include "state.hpp"

namespace gw {

// Single dispatcher thread: classify -> risk checks -> trade -> alerts.
// Being single-threaded makes trade decisions naturally serialized (no two
// events can race past the cooldown check). The alarm is queued *before* the
// order is sent; delivery happens on the notifier thread, so alerting adds
// zero latency to the trade.
class Engine {
 public:
  Engine(const Config& cfg, StateStore& state, Notifier& notifier, hl::Client* hl,
         const std::atomic<bool>& stop);

  void submit(ProposalEvent ev) { q_.push(std::move(ev)); }
  void watch(const Source* s) { sources_.push_back(s); }
  void run();  // returns when stop is set

 private:
  void handle(const ProposalEvent& ev);
  std::string trade_block_reason(const ProposalEvent& ev, const Classification& c) const;
  void housekeeping();

  const Config& cfg_;
  StateStore& state_;
  Notifier& notifier_;
  hl::Client* hl_;  // null when trading is disabled
  const std::atomic<bool>& stop_;
  Classifier classifier_;
  BlockingQueue<ProposalEvent> q_;
  std::vector<const Source*> sources_;
  std::map<std::string, bool> source_down_;
  int64_t started_ms_ = 0;
  int64_t last_keepalive_ = 0;
  int64_t last_leverage_refresh_ = 0;
  int64_t last_health_check_ = 0;
};

}  // namespace gw
