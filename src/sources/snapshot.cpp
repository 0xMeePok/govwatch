#include "sources/snapshot.hpp"

#include <nlohmann/json.hpp>

#include "log.hpp"
#include "util.hpp"

namespace gw {
namespace {

constexpr const char* kEndpoint = "https://hub.snapshot.org/graphql";
constexpr const char* kQuery =
    "query($space: String!) { proposals(first: 10, skip: 0, where: {space: $space}, "
    "orderBy: \"created\", orderDirection: desc) { id title body author created } }";

}  // namespace

void SnapshotSource::start() { threads_.emplace_back([this] { run(); }); }

void SnapshotSource::run() {
  HttpClient http(ua_, &stop_);
  int64_t delay = cfg_.poll_interval_ms;
  do {
    delay = poll(http) ? cfg_.poll_interval_ms : std::min<int64_t>(delay * 2, 5 * 60 * 1000);
  } while (sleep_for_ms(jitter_ms(delay, 0.1), stop_));
}

bool SnapshotSource::poll(HttpClient& http) {
  const nlohmann::json req = {{"query", kQuery}, {"variables", {{"space", cfg_.space}}}};
  auto r = http.post(kEndpoint, req.dump(), {"Content-Type: application/json", "Accept: application/json"}, 10000);
  const auto detected_at = std::chrono::steady_clock::now();
  if (!r.ok()) {
    LOG_WARN("[", cfg_.name, "] snapshot poll failed: ",
             r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error);
    return false;
  }
  nlohmann::json j;
  try {
    j = nlohmann::json::parse(r.body);
  } catch (...) {
    LOG_WARN("[", cfg_.name, "] snapshot: invalid JSON");
    return false;
  }
  if (!j.contains("data") || !j["data"]["proposals"].is_array()) {
    LOG_WARN("[", cfg_.name, "] snapshot: unexpected response ", sanitize(r.body, 200));
    return false;
  }
  mark_ok();
  const auto& proposals = j["data"]["proposals"];

  if (!baselined()) {
    int64_t max_created = 0;
    for (const auto& p : proposals) max_created = std::max(max_created, p.value("created", int64_t{0}));
    set_baseline(max_created);
    return true;
  }
  const int64_t detected_ms = now_ms();
  for (const auto& p : proposals) {
    const int64_t created = p.value("created", int64_t{0});
    const std::string id = p.value("id", "");
    if (id.empty() || !claim(created, id)) continue;
    ProposalEvent ev;
    ev.id = id;
    ev.title = p.value("title", "");
    ev.body = p.value("body", "");
    ev.author = p.value("author", "");
    ev.created_ms = created * 1000;
    ev.url = "https://snapshot.org/#/" + cfg_.space + "/proposal/" + id;
    ev.via = "poll";
    ev.detected_at = detected_at;
    ev.detected_ms = detected_ms;
    publish(std::move(ev), created);
  }
  return true;
}

}  // namespace gw
