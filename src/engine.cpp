#include "engine.hpp"

#include <unistd.h>

#include <iomanip>
#include <set>
#include <sstream>

#include "log.hpp"
#include "util.hpp"

namespace gw {
namespace {

std::string fixed(double v, int prec) {
  std::ostringstream os;
  os << std::fixed << std::setprecision(prec) << v;
  return os.str();
}

std::string join(const std::vector<std::string>& v) {
  std::string out;
  for (const auto& s : v) out += (out.empty() ? "" : ", ") + s;
  return out;
}

double ms_since(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

}  // namespace

Engine::Engine(const Config& cfg, StateStore& state, Notifier& notifier, hl::Client* hl,
               const std::atomic<bool>& stop)
    : cfg_(cfg), state_(state), notifier_(notifier), hl_(hl), stop_(stop), classifier_(cfg.classifier) {
  last_leverage_refresh_ = last_health_check_ = now_ms();
}

void Engine::run() {
  started_ms_ = now_ms();
  for (const auto* s : sources_) source_down_[s->config().name] = false;
  last_health_check_ = started_ms_;
  while (!stop_.load()) {
    if (auto ev = q_.pop_for(std::chrono::milliseconds(250))) handle(*ev);
    housekeeping();
  }
}

std::string Engine::trade_block_reason(const ProposalEvent& ev, const Classification&) const {
  if (!hl_) return "trading disabled";
  if (::access(cfg_.kill_switch_file.c_str(), F_OK) == 0) return "kill switch file present";
  const int64_t now = now_ms();
  if (ev.created_ms > 0 && now - ev.created_ms > cfg_.trading.max_event_age_s * 1000)
    return "stale event (" + std::to_string((now - ev.created_ms) / 1000) + "s old) — likely caught up after downtime";
  if (auto last = state_.last_trade_ms(ev.coin); last && now - *last < cfg_.trading.coin_cooldown_s * 1000)
    return "cooldown active for " + ev.coin;
  if (state_.trades_since(now - 24LL * 3600 * 1000) >= cfg_.trading.max_trades_per_day)
    return "daily trade cap reached";
  return "";
}

void Engine::handle(const ProposalEvent& ev) {
  const auto t0 = std::chrono::steady_clock::now();
  const Classification c = classifier_.classify(ev.title, ev.body);
  const double classify_ms = ms_since(t0);
  const auto& k = cfg_.classifier;
  const std::string title = sanitize(ev.title, 200);

  LOG_INFO("[", ev.source, "] NEW #", ev.id, " via ", ev.via, " score=", fixed(c.score, 1),
           " \"", title, "\" publish->detect=", ev.created_ms ? ev.detected_ms - ev.created_ms : -1,
           "ms classify=", fixed(classify_ms, 3), "ms hits=[", join(c.hits), "]");

  const bool alert = c.score >= k.alert_threshold;
  if (!alert && c.score <= 0 && !cfg_.notify.notify_all_new) return;

  const std::string summary = ev.coin + " | " + ev.source + "\n" + title + "\nscore " +
                              fixed(c.score, 1) + (c.hits.empty() ? "" : " [" + join(c.hits) + "]") +
                              "\n" + ev.url;
  if (!alert) {
    notifier_.push({Alert::Kind::Info, "govwatch: new " + ev.coin + " proposal", summary, ev.url});
    return;
  }

  const bool signal = c.score >= k.trade_threshold && !c.title_negated &&
                      (!k.trade_requires_title_match || c.title_hit);
  std::string block;
  if (!signal) {
    block = c.title_negated ? "title negates the mechanism (possibly bearish)"
                            : "below trade threshold or no title match — review manually";
  } else {
    block = trade_block_reason(ev, c);
  }
  const bool trade = block.empty();
  const bool dry = cfg_.trading.dry_run;

  // Queue the alarm first; the notifier thread delivers it while we trade.
  notifier_.push({Alert::Kind::Alarm,
                  "GOVWATCH " + ev.coin + (trade ? (dry ? " DRY-RUN LONG" : " LONG") : " ALERT"),
                  summary + "\n" + (trade ? (dry ? "Dry run: simulating long…" : "Opening long…") : "No trade: " + block),
                  ev.url});
  if (!trade) {
    LOG_INFO("[", ev.source, "] no trade: ", block);
    return;
  }

  const hl::TradeResult r = hl_->open_long(ev.coin);
  const double total_ms = ms_since(ev.detected_at);
  std::string msg;
  if (r.dry_run && r.error.empty()) {
    msg = "DRY RUN " + ev.coin + ": would buy " + fixed(r.size, 6) + " @ <= " + fixed(r.limit_px, 6) +
          " (mid " + fixed(r.mid, 6) + ", " + std::to_string(r.leverage) + "x, notional $" + fixed(r.notional, 2) + ")";
  } else if (r.filled) {
    msg = "FILLED " + ev.coin + " long " + fixed(r.size, 6) + " @ " + fixed(r.avg_px, 6) + " (" +
          std::to_string(r.leverage) + "x, notional $" + fixed(r.size * r.avg_px, 2) + ", oid " +
          std::to_string(r.oid) + ")" + (r.stop_loss.empty() ? "" : "\nSL: " + r.stop_loss);
  } else if (r.error.rfind(hl::kUnknownOutcome, 0) == 0) {
    msg = "ORDER OUTCOME UNKNOWN " + ev.coin + " - check Hyperliquid positions now: " + r.error;
  } else {
    msg = "ORDER NOT FILLED " + ev.coin + ": " + r.error;
  }
  msg += "\ndetect->done " + fixed(total_ms, 1) + "ms" +
         (r.sent ? " (order RTT " + fixed(r.order_rtt_ms, 1) + "ms)" : "");
  LOG_INFO("[", ev.source, "] ", msg);

  // No definitive response means the order *may* have executed: count it so
  // the cooldown prevents blindly doubling up.
  if (r.filled || (r.sent && r.error.rfind(hl::kUnknownOutcome, 0) == 0))
    state_.record_trade(ev.coin, ev.source, ev.id, now_ms());
  notifier_.push({r.filled || r.dry_run ? Alert::Kind::Info : Alert::Kind::Alarm,
                  "govwatch: " + ev.coin + (r.filled ? " filled" : r.dry_run ? " dry run" : " order failed"),
                  msg, ev.url});
}

void Engine::housekeeping() {
  const int64_t now = now_ms();
  if (hl_ && now - last_keepalive_ >= 15000) {
    hl_->keepalive();
    last_keepalive_ = now;
  }
  if (hl_ && !cfg_.trading.dry_run && now - last_leverage_refresh_ >= 30LL * 60 * 1000) {
    // Re-assert in case leverage was changed manually in the UI.
    std::set<std::string> coins;
    for (const auto& s : cfg_.sources) coins.insert(s.coin);
    for (const auto& coin : coins) hl_->set_leverage(coin);
    last_leverage_refresh_ = now;
  }
  if (now - last_health_check_ >= 30000) {
    last_health_check_ = now;
    for (const auto* s : sources_) {
      const auto& name = s->config().name;
      const int64_t ok = s->last_ok_ms();
      const bool down = ok == 0 || now - ok > cfg_.source_stale_alert_s * 1000;
      if (down == source_down_[name]) continue;
      if (down && ok == 0 && now - started_ms_ < cfg_.source_stale_alert_s * 1000) continue;  // still starting
      source_down_[name] = down;
      const std::string text = down ? "Source " + name + " has not responded for " +
                                          std::to_string(cfg_.source_stale_alert_s) + "s — you may be blind"
                                    : "Source " + name + " recovered";
      LOG_WARN(text);
      notifier_.push({Alert::Kind::Info, "govwatch health", text, ""});
    }
  }
}

}  // namespace gw
