#pragma once

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>

#include "config.hpp"
#include "crypto/keccak.hpp"
#include "http.hpp"
#include "util.hpp"

struct secp256k1_context_struct;

namespace gw::hl {

using crypto::Hash32;
using Address = std::array<uint8_t, 20>;
using ojson = nlohmann::ordered_json;

struct Signature {
  Hash32 r{}, s{};
  int v = 27;
};

// Holds the API-wallet ("agent") private key in locked, wiped-on-exit memory
// and signs with libsecp256k1 (constant-time, RFC6979 deterministic nonces).
class Signer {
 public:
  explicit Signer(const std::string& hex_key);  // throws on invalid key
  ~Signer();
  Signer(const Signer&) = delete;
  Signer& operator=(const Signer&) = delete;

  const std::string& address() const { return address_; }
  Signature sign(const Hash32& digest) const;

 private:
  secp256k1_context_struct* ctx_;
  SecretBytes key_{32};
  std::string address_;
};

// ---- Wire format + signing (mirrors hyperliquid-python-sdk utils/signing.py) ----
std::string float_to_wire(double x);
double round_price(double px, int sz_decimals);  // 5 significant figures, <= 6-szDecimals dp
double floor_size(double sz, int sz_decimals);
ojson limit_order_wire(int asset, bool is_buy, double px, double sz, bool reduce_only,
                       const std::string& tif);
ojson trigger_order_wire(int asset, bool is_buy, double px, double sz, bool reduce_only,
                         double trigger_px, bool is_market, const std::string& tpsl);
ojson order_action(ojson orders, const std::string& grouping = "na");
Hash32 action_hash(const ojson& action, const std::optional<Address>& vault, uint64_t nonce,
                   std::optional<uint64_t> expires_after);
Hash32 agent_digest(const Hash32& connection_id, bool mainnet);
Signature sign_l1_action(const Signer& signer, const ojson& action,
                         const std::optional<Address>& vault, uint64_t nonce,
                         std::optional<uint64_t> expires_after, bool mainnet);

struct AssetInfo {
  int index = -1;
  std::string name;
  int sz_decimals = 0;
  int max_leverage = 1;
  bool only_isolated = false;
  bool delisted = false;
};

struct Account {
  double withdrawable = 0;
  double account_value = 0;
  std::map<std::string, double> positions;  // coin -> signed size
  int64_t fetched_ms = 0;
};

// Prefix of TradeResult::error when the order was sent but no definitive
// response came back (timeout, 5xx, garbage): it may have filled.
inline constexpr const char* kUnknownOutcome = "unknown outcome: ";

struct TradeResult {
  bool dry_run = false;
  bool sent = false;
  bool filled = false;
  int leverage = 0;
  double mid = 0, limit_px = 0, size = 0, notional = 0, avg_px = 0;
  long long oid = 0;
  std::string error;      // why nothing (or not everything) happened
  std::string stop_loss;  // stop-loss placement outcome
  double order_rtt_ms = 0;
};

class Client {
 public:
  Client(const TradingConfig& cfg, std::unique_ptr<Signer> signer, std::string user_agent,
         const std::atomic<bool>& stop);

  // Startup, before any thread uses the client.
  bool load_meta();
  void track(const std::string& coin) { tracked_.insert(coin); }
  const AssetInfo* asset(const std::string& coin) const;
  int target_leverage(const AssetInfo& a) const;
  bool set_leverage(const std::string& coin);  // signed exchange action

  // Background thread: keeps mids + account cached so the trade path does
  // zero extra round trips.
  void market_data_loop();

  // Trading thread only.
  void keepalive();  // keeps the trade connection's TLS session warm (<= 5 s)
  TradeResult open_long(const std::string& coin);
  std::optional<Account> fetch_account();  // on the trade connection

  const std::string& agent_address() const { return signer_->address(); }
  const std::string& query_address() const;
  bool mainnet() const { return cfg_.mainnet; }

 private:
  std::optional<nlohmann::json> info(HttpClient& http, const nlohmann::json& req);
  std::optional<nlohmann::json> exchange(const ojson& action, std::string& err, double* rtt_ms);
  std::optional<Account> fetch_account(HttpClient& http);
  std::optional<double> mid(const std::string& coin);
  std::string place_stop_loss(const AssetInfo& a, double size, double avg_px);
  uint64_t next_nonce();

  TradingConfig cfg_;
  std::unique_ptr<Signer> signer_;
  const std::atomic<bool>& stop_;
  std::string ua_;
  std::string api_;
  std::optional<Address> vault_;
  HttpClient trade_http_;

  std::map<std::string, AssetInfo> assets_;  // immutable after load_meta()
  std::set<std::string> tracked_;            // immutable after startup
  std::set<std::string> leverage_ok_;        // trading thread only

  std::mutex mu_;  // guards mids_, account_
  std::map<std::string, std::pair<double, int64_t>> mids_;
  std::optional<Account> account_;

  std::atomic<uint64_t> last_nonce_{0};
};

}  // namespace gw::hl
