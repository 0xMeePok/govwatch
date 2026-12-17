#pragma once

#include <atomic>
#include <string>

#include "config.hpp"
#include "event.hpp"
#include "http.hpp"

namespace gw {

struct Alert {
  enum class Kind { Info, Alarm } kind = Kind::Info;
  std::string headline;  // short, built from config values only (goes into HTTP headers)
  std::string text;      // may contain sanitized remote text (goes into bodies only)
  std::string click_url;
};

// Delivery runs on its own thread so a slow Telegram/ntfy call can never
// delay the trade path. Alarm -> ntfy priority 5 (phone rings until you
// dismiss it) + Telegram. Info -> Telegram only.
class Notifier {
 public:
  explicit Notifier(const NotifyConfig& cfg, std::string user_agent);
  void push(Alert a) { q_.push(std::move(a)); }
  void run(const std::atomic<bool>& stop);  // drains the queue before returning
  bool telegram_enabled() const { return !tg_token_.empty() && !cfg_.telegram_chat_id.empty(); }
  bool ntfy_enabled() const { return !cfg_.ntfy_url.empty(); }

 private:
  bool send_telegram(HttpClient& http, const Alert& a);
  bool send_ntfy(HttpClient& http, const Alert& a);

  NotifyConfig cfg_;
  std::string ua_;
  std::string tg_token_;
  std::string ntfy_token_;
  BlockingQueue<Alert> q_;
};

}  // namespace gw
