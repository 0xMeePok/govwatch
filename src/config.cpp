#include "config.hpp"

#include <sys/stat.h>

#include <cstdlib>
#include <nlohmann/json.hpp>
#include <regex>
#include <stdexcept>

#include "log.hpp"
#include "util.hpp"

namespace gw {
namespace {

using nlohmann::json;

[[noreturn]] void fail(const std::string& msg) { throw std::runtime_error("config: " + msg); }

template <typename T>
T get_or(const json& j, const char* key, T def) {
  if (!j.contains(key) || j.at(key).is_null()) return def;
  return j.at(key).get<T>();
}

bool is_address(const std::string& s) {
  static const std::regex re("^0x[0-9a-fA-F]{40}$");
  return std::regex_match(s, re);
}

void default_classifier(ClassifierConfig& c) {
  c.terms = {{"buyback*", 3},        {"buy back*", 3},     {"buying back", 3},
             {"repurchase*", 2},     {"token burn*", 3},   {"burn mechanism*", 3},
             {"burn", 2},            {"burns", 2},         {"burned", 2},
             {"burning", 2},         {"burnt", 2},         {"fee switch", 2},
             {"supply reduction", 1.5}, {"deflationary", 1}};
  c.ignore_phrases = {"burn rate*", "burnout*", "burn out", "burner*",  "burndown*",
                      "burn down",  "cash burn", "monthly burn", "net burn", "operational burn"};
  c.negators = {"end",       "ends",     "ending",      "stop*",        "paus*",
                "halt*",     "suspend*", "terminat*",   "cancel*",      "discontinu*",
                "sunset*",   "reject*",  "against",     "no",           "not",
                "without",   "remov*",   "revok*",      "repeal*",      "unwind*",
                "wind down", "winding down"};
}

void parse_discourse_url(SourceConfig& s) {
  // https://host[/c/slug/.../<id>]
  static const std::regex re(R"(^(https://[A-Za-z0-9.\-]+(?::\d+)?)(/c(?:/[A-Za-z0-9_\-]+)*/(\d+))?/?$)");
  std::smatch m;
  if (!std::regex_match(s.url, m, re))
    fail("source '" + s.name + "': url must look like https://forum.example.org/c/<slug>/<id>");
  s.base_url = m[1];
  if (m[2].matched) {
    s.category_path = m[2];
    s.category_ids.insert(std::stoll(m[3]));
  }
}

}  // namespace

Config load_config(const std::string& path) {
  auto text = read_file(path);
  if (!text) fail("cannot read " + path);
  json j;
  try {
    j = json::parse(*text, nullptr, true, /*ignore_comments=*/true);
  } catch (const std::exception& e) {
    fail(std::string("invalid JSON: ") + e.what());
  }

  Config c;
  c.user_agent = get_or<std::string>(j, "user_agent", c.user_agent);
  c.state_file = get_or<std::string>(j, "state_file", c.state_file);
  c.kill_switch_file = get_or<std::string>(j, "kill_switch_file", c.kill_switch_file);
  c.source_stale_alert_s = get_or<int64_t>(j, "source_stale_alert_s", c.source_stale_alert_s);

  // ---- sources
  if (!j.contains("sources") || !j["sources"].is_array() || j["sources"].empty())
    fail("'sources' must be a non-empty array");
  std::set<std::string> names;
  for (const auto& js : j["sources"]) {
    SourceConfig s;
    s.name = get_or<std::string>(js, "name", "");
    s.type = get_or<std::string>(js, "type", "");
    s.coin = get_or<std::string>(js, "coin", "");
    if (s.name.empty() || !names.insert(s.name).second) fail("each source needs a unique 'name'");
    if (s.coin.empty()) fail("source '" + s.name + "' needs 'coin'");
    if (s.type == "discourse") {
      s.url = get_or<std::string>(js, "url", "");
      parse_discourse_url(s);
      for (auto id : get_or<std::vector<int64_t>>(js, "extra_category_ids", {})) s.category_ids.insert(id);
      s.messagebus = get_or<bool>(js, "messagebus", true);
      s.reconcile_interval_ms = get_or<int64_t>(js, "reconcile_interval_ms", s.reconcile_interval_ms);
      if (s.reconcile_interval_ms < 2000) fail("reconcile_interval_ms must be >= 2000 (be polite)");
    } else if (s.type == "snapshot") {
      s.space = get_or<std::string>(js, "space", "");
      if (s.space.empty()) fail("snapshot source '" + s.name + "' needs 'space'");
      s.poll_interval_ms = get_or<int64_t>(js, "poll_interval_ms", s.poll_interval_ms);
      if (s.poll_interval_ms < 1500) fail("poll_interval_ms must be >= 1500 (Snapshot rate limit)");
    } else {
      fail("source '" + s.name + "': type must be 'discourse' or 'snapshot'");
    }
    c.sources.push_back(std::move(s));
  }

  // ---- classifier
  default_classifier(c.classifier);
  if (j.contains("classifier")) {
    const auto& jc = j["classifier"];
    auto& k = c.classifier;
    if (jc.contains("terms")) {
      k.terms.clear();
      for (auto& [phrase, w] : jc["terms"].items()) k.terms.emplace_back(phrase, w.get<double>());
    }
    k.ignore_phrases = get_or(jc, "ignore_phrases", k.ignore_phrases);
    k.negators = get_or(jc, "negators", k.negators);
    k.negation_window = get_or(jc, "negation_window", k.negation_window);
    k.max_hits_per_term = get_or(jc, "max_hits_per_term", k.max_hits_per_term);
    k.title_weight = get_or(jc, "title_weight", k.title_weight);
    k.body_weight = get_or(jc, "body_weight", k.body_weight);
    k.alert_threshold = get_or(jc, "alert_threshold", k.alert_threshold);
    k.trade_threshold = get_or(jc, "trade_threshold", k.trade_threshold);
    k.trade_requires_title_match = get_or(jc, "trade_requires_title_match", k.trade_requires_title_match);
  }

  // ---- trading
  if (j.contains("trading")) {
    const auto& jt = j["trading"];
    auto& t = c.trading;
    t.enabled = get_or(jt, "enabled", t.enabled);
    t.dry_run = get_or(jt, "dry_run", t.dry_run);
    const auto network = get_or<std::string>(jt, "network", "testnet");
    if (network != "mainnet" && network != "testnet") fail("trading.network must be mainnet|testnet");
    t.mainnet = network == "mainnet";
    t.account_address = get_or<std::string>(jt, "account_address", "");
    t.vault_address = get_or<std::string>(jt, "vault_address", "");
    t.agent_key_file = get_or<std::string>(jt, "agent_key_file", "hl_agent_key");
    t.leverage = get_or(jt, "leverage", t.leverage);
    t.leverage_cap = get_or(jt, "leverage_cap", t.leverage_cap);
    t.cross = get_or(jt, "cross", t.cross);
    t.margin_fraction = get_or(jt, "margin_fraction", t.margin_fraction);
    t.max_notional_usd = get_or(jt, "max_notional_usd", t.max_notional_usd);
    t.slippage = get_or(jt, "slippage", t.slippage);
    t.stop_loss_pct = get_or(jt, "stop_loss_pct", t.stop_loss_pct);
    t.expires_after_ms = get_or(jt, "expires_after_ms", t.expires_after_ms);
    t.max_event_age_s = get_or(jt, "max_event_age_s", t.max_event_age_s);
    t.coin_cooldown_s = get_or(jt, "coin_cooldown_s", t.coin_cooldown_s);
    t.max_trades_per_day = get_or(jt, "max_trades_per_day", t.max_trades_per_day);

    if (t.enabled) {
      if (!is_address(t.account_address)) fail("trading.account_address must be a 0x… address");
      if (!t.vault_address.empty() && !is_address(t.vault_address))
        fail("trading.vault_address must be empty or a 0x… address");
    }
    if (t.margin_fraction <= 0 || t.margin_fraction > 1) fail("trading.margin_fraction must be in (0, 1]");
    if (t.slippage <= 0 || t.slippage > 0.2) fail("trading.slippage must be in (0, 0.2]");
    if (t.stop_loss_pct < 0 || t.stop_loss_pct >= 0.5) fail("trading.stop_loss_pct must be in [0, 0.5)");
    if (t.leverage < 0 || t.leverage_cap < 1) fail("trading.leverage must be >= 0, leverage_cap >= 1");
    if (t.max_notional_usd <= 0) fail("trading.max_notional_usd must be > 0");
  }

  // ---- notify
  if (j.contains("notify")) {
    const auto& jn = j["notify"];
    auto& n = c.notify;
    n.telegram_chat_id = get_or<std::string>(jn, "telegram_chat_id", "");
    n.telegram_token_file = get_or<std::string>(jn, "telegram_token_file", "telegram_bot_token");
    n.ntfy_url = get_or<std::string>(jn, "ntfy_url", "");
    n.ntfy_token_file = get_or<std::string>(jn, "ntfy_token_file", "ntfy_token");
    n.notify_all_new = get_or(jn, "notify_all_new", n.notify_all_new);
    if (!n.ntfy_url.empty() && n.ntfy_url.rfind("https://", 0) != 0) fail("notify.ntfy_url must be https://");
  }
  return c;
}

std::optional<std::string> read_secret(const std::string& name_or_path) {
  std::string path = name_or_path;
  if (!path.empty() && path[0] != '/') {
    if (const char* dir = std::getenv("CREDENTIALS_DIRECTORY"); dir && *dir) path = std::string(dir) + "/" + path;
  }
  struct stat st{};
  if (::stat(path.c_str(), &st) != 0) return std::nullopt;
  if (st.st_mode & 077)
    LOG_WARN("secret file ", path, " is readable by group/others; chmod 600 it");
  auto s = read_file(path, 4096);
  if (!s) return std::nullopt;
  const auto b = s->find_first_not_of(" \t\r\n");
  const auto e = s->find_last_not_of(" \t\r\n");
  std::string out = b == std::string::npos ? std::string() : s->substr(b, e - b + 1);
  secure_zero(s->data(), s->size());
  return out;
}

}  // namespace gw
