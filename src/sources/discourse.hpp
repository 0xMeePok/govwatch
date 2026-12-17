#pragma once

#include <chrono>
#include <mutex>
#include <set>

#include "http.hpp"
#include "sources/source.hpp"

namespace gw {

// Discourse forum category (e.g. forum.arbitrum.foundation/c/proposals/7).
//
// Two paths feed the same de-duplicated pipeline:
//  1. MessageBus push: long-polls /message-bus/<id>/poll on the public
//     "/latest" channel — the same real-time feed the forum's own web UI uses.
//     Discourse publishes it ~30 ms after a topic is created, so detection
//     latency is one network round trip instead of half a polling interval.
//  2. Reconcile poll: fetches the category's latest.json every
//     `reconcile_interval_ms` as a safety net (missed pushes, restarts,
//     topics in newly created sub-categories).
class DiscourseSource : public Source {
 public:
  using Source::Source;
  ~DiscourseSource() override { join(); }
  void start() override;
  void join() override;

 private:
  void run();
  void push_loop();
  bool reconcile(HttpClient& http);
  void fetch_and_publish(HttpClient& http, int64_t topic_id, const char* via,
                         std::chrono::steady_clock::time_point detected_at, int64_t detected_ms);
  bool category_allowed(int64_t category_id);

  std::thread push_thread_;  // started by run(); joined after it
  std::mutex cat_mu_;
  std::set<int64_t> allowed_categories_;
  bool warned_anon_cache_ = false;
};

}  // namespace gw
