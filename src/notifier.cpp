#include "notifier.hpp"

#include <nlohmann/json.hpp>

#include "log.hpp"
#include "util.hpp"

namespace gw {
namespace {

// Header values must be single-line printable ASCII (prevents header injection).
std::string header_safe(const std::string& s, size_t max_len = 150) {
  std::string out;
  for (char ch : s) {
    const auto c = static_cast<unsigned char>(ch);
    if (c >= 0x20 && c < 0x7f) out.push_back(ch);
    if (out.size() >= max_len) break;
  }
  return out;
}

// Truncate without splitting a UTF-8 sequence.
std::string utf8_truncate(const std::string& s, size_t max_bytes) {
  if (s.size() <= max_bytes) return s;
  size_t n = max_bytes;
  while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
  return s.substr(0, n) + "…";
}

}  // namespace

Notifier::Notifier(const NotifyConfig& cfg, std::string user_agent) : cfg_(cfg), ua_(std::move(user_agent)) {
  if (!cfg_.telegram_chat_id.empty()) {
    if (auto t = read_secret(cfg_.telegram_token_file)) tg_token_ = *t;
    else LOG_WARN("Telegram chat id set but token file '", cfg_.telegram_token_file, "' not found; Telegram disabled");
  }
  if (!cfg_.ntfy_url.empty()) {
    if (auto t = read_secret(cfg_.ntfy_token_file)) ntfy_token_ = *t;
    else LOG_WARN("no ntfy token; publishing unauthenticated (only OK with an unguessable topic)");
  }
}

bool Notifier::send_ntfy(HttpClient& http, const Alert& a) {
  std::vector<std::string> h = {"Content-Type: text/plain; charset=utf-8"};
  if (!ntfy_token_.empty()) h.push_back("Authorization: Bearer " + ntfy_token_);
  h.push_back("X-Title: " + header_safe(a.headline));
  h.push_back(a.kind == Alert::Kind::Alarm ? "X-Priority: 5" : "X-Priority: 3");
  h.push_back(a.kind == Alert::Kind::Alarm ? "X-Tags: rotating_light" : "X-Tags: information_source");
  if (a.click_url.rfind("https://", 0) == 0) h.push_back("X-Click: " + header_safe(a.click_url, 500));
  auto r = http.post(cfg_.ntfy_url, utf8_truncate(a.text, 3500), h, 8000);
  if (!r.ok()) LOG_WARN("ntfy send failed: ", r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error);
  return r.ok();
}

bool Notifier::send_telegram(HttpClient& http, const Alert& a) {
  nlohmann::json body = {
      {"chat_id", cfg_.telegram_chat_id},
      {"text", utf8_truncate(a.headline + "\n\n" + a.text, 3900)},
      {"link_preview_options", {{"is_disabled", true}}},
  };
  // Plain text (no parse_mode): remote text can't inject formatting or links.
  const std::string payload = body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
  auto r = http.post("https://api.telegram.org/bot" + tg_token_ + "/sendMessage", payload,
                     {"Content-Type: application/json"}, 8000);
  if (!r.ok()) {
    // Never log the URL: it contains the bot token.
    LOG_WARN("telegram send failed: ", r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error,
             " ", sanitize(r.body, 200));
  }
  return r.ok();
}

void Notifier::run(const std::atomic<bool>& stop) {
  // No abort flag: alerts queued during shutdown should still go out.
  HttpClient http(ua_);
  const std::atomic<bool> never{false};
  while (true) {
    auto a = q_.pop_for(std::chrono::milliseconds(500));
    if (!a) {
      if (stop.load()) break;
      continue;
    }
    const bool alarm = a->kind == Alert::Kind::Alarm;
    for (int attempt = 0; attempt < 3; ++attempt) {
      // Alarm goes out first: it is the one that wakes you up.
      if (!alarm || !ntfy_enabled() || send_ntfy(http, *a)) break;
      sleep_for_ms(500 << attempt, never);
    }
    if (!alarm && ntfy_enabled() && !telegram_enabled()) send_ntfy(http, *a);
    for (int attempt = 0; telegram_enabled() && attempt < 3; ++attempt) {
      if (send_telegram(http, *a)) break;
      sleep_for_ms(1000 << attempt, never);
    }
  }
}

}  // namespace gw
