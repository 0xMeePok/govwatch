#include "sources/source.hpp"

#include "log.hpp"
#include "sources/discourse.hpp"
#include "sources/snapshot.hpp"
#include "util.hpp"

namespace gw {

Source::Source(const SourceConfig& cfg, std::string user_agent, StateStore& state, EmitFn emit,
               const std::atomic<bool>& stop)
    : cfg_(cfg), ua_(std::move(user_agent)), state_(state), emit_(std::move(emit)), stop_(stop) {
  floor_ = state_.floor(cfg_.name);
  if (floor_) LOG_INFO("[", cfg_.name, "] resuming above ", *floor_);
}

Source::~Source() { join(); }

void Source::join() {
  for (auto& t : threads_)
    if (t.joinable()) t.join();
}

bool Source::claim(int64_t key, const std::string& id) {
  if (!floor_ || key <= *floor_) return false;
  std::lock_guard lk(mu_);
  return claimed_.insert(id).second;
}

void Source::unclaim(const std::string& id) {
  std::lock_guard lk(mu_);
  claimed_.erase(id);
}

void Source::set_baseline(int64_t max_key) {
  floor_ = max_key;
  state_.advance_floor(cfg_.name, max_key);
  LOG_INFO("[", cfg_.name, "] baselined at ", max_key, " (existing items ignored)");
}

void Source::publish(ProposalEvent ev, int64_t key) {
  ev.source = cfg_.name;
  ev.coin = cfg_.coin;
  state_.advance_floor(cfg_.name, key);
  emit_(std::move(ev));
}

std::unique_ptr<Source> make_source(const SourceConfig& cfg, std::string user_agent,
                                    StateStore& state, EmitFn emit, const std::atomic<bool>& stop) {
  if (cfg.type == "discourse")
    return std::make_unique<DiscourseSource>(cfg, std::move(user_agent), state, std::move(emit), stop);
  if (cfg.type == "snapshot")
    return std::make_unique<SnapshotSource>(cfg, std::move(user_agent), state, std::move(emit), stop);
  throw std::runtime_error("unknown source type " + cfg.type);
}

}  // namespace gw
