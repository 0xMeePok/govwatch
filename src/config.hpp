#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace gw {

struct SourceConfig {
  std::string name;  // unique, used as the state key
  std::string type;  // "discourse" | "snapshot"
  std::string coin;  // Hyperliquid perp to long when this source fires

  // discourse: the category page URL, e.g. https://forum.arbitrum.foundation/c/proposals/7
  std::string url;
  std::string base_url;       // derived: https://forum.arbitrum.foundation
  std::string category_path;  // derived: /c/proposals/7 (empty = whole forum)
  std::set<int64_t> category_ids;  // derived from URL + optional extra ids
  bool messagebus = true;          // real-time push channel
  int64_t reconcile_interval_ms = 20000;

  // snapshot
  std::string space;  // e.g. arbitrumfoundation.eth
  int64_t poll_interval_ms = 5000;
};

struct ClassifierConfig {
  std::vector<std::pair<std::string, double>> terms;  // phrase -> weight; "foo*" = prefix
  std::vector<std::string> ignore_phrases;            // masked before matching ("burn rate")
  std::vector<std::string> negators;                  // "pause", "stop*", ...
  int negation_window = 3;                            // words before a hit
  int max_hits_per_term = 3;
  double title_weight = 3.0;
  double body_weight = 1.0;
  double alert_threshold = 6.0;  // alarm + Telegram
  double trade_threshold = 9.0;  // eligible to trade
  bool trade_requires_title_match = true;
};

struct TradingConfig {
  bool enabled = false;
  bool dry_run = true;
  bool mainnet = false;
  std::string account_address;  // master account (funds live here)
  std::string vault_address;    // sub-account / vault to trade for; empty = master
  std::string agent_key_file;   // API-wallet private key (cannot withdraw)
  int leverage = 0;             // 0 = asset maximum
  int leverage_cap = 50;
  bool cross = true;
  double margin_fraction = 0.5;  // share of withdrawable balance used as margin
  double max_notional_usd = 1000;
  double slippage = 0.02;        // IOC limit = mid * (1 + slippage)
  double stop_loss_pct = 0.0;    // 0 = no stop
  int64_t expires_after_ms = 10000;
  int64_t max_event_age_s = 600;
  int64_t coin_cooldown_s = 86400;
  int max_trades_per_day = 2;
};

struct NotifyConfig {
  std::string telegram_chat_id;
  std::string telegram_token_file;
  std::string ntfy_url;  // full topic URL
  std::string ntfy_token_file;
  bool notify_all_new = false;  // Telegram for every new proposal, not only matches
};

struct Config {
  std::string user_agent = "govwatch/1.0";
  std::string state_file = "govwatch-state.json";
  std::string kill_switch_file = "HALT";
  int64_t source_stale_alert_s = 300;
  std::vector<SourceConfig> sources;
  ClassifierConfig classifier;
  TradingConfig trading;
  NotifyConfig notify;
};

// Throws std::runtime_error with a readable message on invalid config.
Config load_config(const std::string& path);

// Resolves a secret file (absolute path, or name inside $CREDENTIALS_DIRECTORY
// as provided by systemd LoadCredential=, else relative to cwd), reads it and
// trims whitespace. Warns if the file is group/world readable.
std::optional<std::string> read_secret(const std::string& name_or_path);

}  // namespace gw
