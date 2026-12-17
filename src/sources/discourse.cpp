#include "sources/discourse.hpp"

#include <nlohmann/json.hpp>

#include "log.hpp"
#include "util.hpp"

namespace gw {
namespace {

using nlohmann::json;
const std::vector<std::string> kAcceptJson = {"Accept: application/json"};

int64_t retry_after_ms(const HttpResponse& r, int64_t fallback) {
  const std::string ra = r.header("retry-after");
  if (ra.empty()) return fallback;
  try {
    return std::clamp<int64_t>(std::stoll(ra) * 1000, 1000, 600000);
  } catch (...) {
    return fallback;
  }
}

std::string describe(const HttpResponse& r) {
  return r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error;
}

}  // namespace

void DiscourseSource::start() {
  allowed_categories_ = cfg_.category_ids;
  threads_.emplace_back([this] { run(); });
}

void DiscourseSource::join() {
  Source::join();  // run() first: it is the thread that creates push_thread_
  if (push_thread_.joinable()) push_thread_.join();
}

bool DiscourseSource::category_allowed(int64_t category_id) {
  if (cfg_.category_path.empty()) return true;  // whole-forum mode
  std::lock_guard lk(cat_mu_);
  return allowed_categories_.count(category_id) > 0;
}

void DiscourseSource::run() {
  HttpClient http(ua_, &stop_);
  // Baseline / catch-up first, so the push loop starts with a known floor.
  while (!stop_.load() && !reconcile(http)) sleep_for_ms(jitter_ms(5000, 0.2), stop_);
  if (stop_.load()) return;
  if (cfg_.messagebus) push_thread_ = std::thread([this] { push_loop(); });

  int64_t delay = cfg_.reconcile_interval_ms;
  while (sleep_for_ms(jitter_ms(delay, 0.2), stop_)) {
    delay = reconcile(http) ? cfg_.reconcile_interval_ms
                            : std::min<int64_t>(delay * 2, 5 * 60 * 1000);
  }
}

bool DiscourseSource::reconcile(HttpClient& http) {
  const std::string url = cfg_.base_url + (cfg_.category_path.empty()
                                               ? "/latest.json?order=created"
                                               : cfg_.category_path + "/l/latest.json?order=created");
  auto r = http.get(url, 10000, kAcceptJson);
  const auto detected_at = std::chrono::steady_clock::now();
  if (!r.ok()) {
    LOG_WARN("[", cfg_.name, "] list failed: ", describe(r));
    if (r.status == 429) sleep_for_ms(retry_after_ms(r, 30000), stop_);
    return false;
  }
  if (r.header("x-discourse-cached") == "true" && !warned_anon_cache_) {
    warned_anon_cache_ = true;
    LOG_WARN("[", cfg_.name, "] listing served from Discourse anonymous cache (may be stale); "
             "MessageBus push is unaffected");
  }

  json j;
  try {
    j = json::parse(r.body);
  } catch (...) {
    LOG_WARN("[", cfg_.name, "] list: invalid JSON");
    return false;
  }
  const auto& topics = j["topic_list"]["topics"];
  if (!topics.is_array()) return false;
  mark_ok();

  int64_t max_id = 0;
  {
    std::lock_guard lk(cat_mu_);
    for (const auto& t : topics) {
      max_id = std::max(max_id, t.value("id", int64_t{0}));
      // Learn sub-category ids so the push filter accepts them too.
      if (!cfg_.category_path.empty() && t.contains("category_id"))
        allowed_categories_.insert(t["category_id"].get<int64_t>());
    }
  }
  if (!baselined()) {
    set_baseline(max_id);
    return true;
  }
  const int64_t detected_ms = now_ms();
  for (const auto& t : topics) {
    const int64_t id = t.value("id", int64_t{0});
    if (id > 0) fetch_and_publish(http, id, "poll", detected_at, detected_ms);
  }
  return true;
}

void DiscourseSource::push_loop() {
  HttpClient http(ua_, &stop_);
  const std::vector<std::string> headers = {"Content-Type: application/x-www-form-urlencoded",
                                            "Dont-Chunk: true", "Accept: application/json"};
  std::string client_id = random_hex(16);
  int64_t last_id = -1;
  int64_t backoff = 1000;
  LOG_INFO("[", cfg_.name, "] MessageBus push subscribed");

  while (!stop_.load()) {
    const bool status_only = last_id < 0;  // first call: just learn the channel position
    const std::string url = cfg_.base_url + "/message-bus/" + client_id + "/poll" + (status_only ? "?dlp=t" : "");
    auto r = http.post(url, "/latest=" + std::to_string(last_id), headers, 60000);
    const auto detected_at = std::chrono::steady_clock::now();
    const int64_t detected_ms = now_ms();
    if (stop_.load()) break;

    if (!r.ok()) {
      LOG_WARN("[", cfg_.name, "] MessageBus: ", describe(r), "; retry in ", backoff, "ms");
      const int64_t wait = r.status == 429 ? retry_after_ms(r, backoff) : backoff;
      sleep_for_ms(jitter_ms(wait, 0.2), stop_);
      backoff = std::min<int64_t>(backoff * 2, 60000);
      if (r.status == 404 || r.status == 410) {  // server forgot us: re-subscribe
        client_id = random_hex(16);
        last_id = -1;
      }
      continue;
    }
    backoff = 1000;
    mark_ok();

    json msgs;
    try {
      msgs = json::parse(r.body);
    } catch (...) {
      LOG_WARN("[", cfg_.name, "] MessageBus: invalid JSON");
      sleep_for_ms(1000, stop_);
      continue;
    }
    if (!msgs.is_array()) continue;
    for (const auto& m : msgs) {
      const std::string channel = m.value("channel", "");
      if (channel == "/__status") {
        if (m["data"].contains("/latest")) last_id = m["data"]["/latest"].get<int64_t>();
      } else if (channel == "/latest") {
        last_id = m.value("message_id", last_id);
        const auto& d = m["data"];
        const int64_t topic_id = d.value("topic_id", int64_t{-1});
        const int64_t cat = d.contains("payload") ? d["payload"].value("category_id", int64_t{-1}) : -1;
        // Fires for every bump (new replies too); claim() keeps only topics above the floor.
        if (topic_id > 0 && category_allowed(cat))
          fetch_and_publish(http, topic_id, "messagebus", detected_at, detected_ms);
      }
    }
  }
}

void DiscourseSource::fetch_and_publish(HttpClient& http, int64_t topic_id, const char* via,
                                        std::chrono::steady_clock::time_point detected_at,
                                        int64_t detected_ms) {
  const std::string id = std::to_string(topic_id);
  if (!claim(topic_id, id)) return;

  auto r = http.get(cfg_.base_url + "/t/" + id + ".json", 10000, kAcceptJson);
  if (!r.ok()) {
    if (r.status == 403 || r.status == 404) {
      LOG_INFO("[", cfg_.name, "] topic ", id, " not publicly visible (", r.status, "); skipping");
      return;  // stays claimed: retrying won't help
    }
    LOG_WARN("[", cfg_.name, "] topic ", id, " fetch failed: ", describe(r), " (will retry)");
    unclaim(id);
    return;
  }

  ProposalEvent ev;
  try {
    const json j = json::parse(r.body);
    ev.title = j.value("title", "");
    if (auto t = parse_iso8601_ms(j.value("created_at", ""))) ev.created_ms = *t;
    if (j.contains("post_stream") && !j["post_stream"]["posts"].empty()) {
      const auto& first = j["post_stream"]["posts"][0];
      ev.body = html_to_text(first.value("cooked", ""));
      ev.author = first.value("username", "");
    }
  } catch (const std::exception& e) {
    LOG_WARN("[", cfg_.name, "] topic ", id, ": bad JSON (", e.what(), ")");
    unclaim(id);
    return;
  }
  ev.id = id;
  ev.url = cfg_.base_url + "/t/" + id;
  ev.via = via;
  ev.detected_at = detected_at;
  ev.detected_ms = detected_ms;
  publish(std::move(ev), topic_id);
}

}  // namespace gw
