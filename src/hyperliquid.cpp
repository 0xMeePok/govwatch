#include "hyperliquid.hpp"

#include <secp256k1.h>
#include <secp256k1_recovery.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "log.hpp"

namespace gw::hl {
namespace {

constexpr const char* kMainnetApi = "https://api.hyperliquid.xyz";
constexpr const char* kTestnetApi = "https://api.hyperliquid-testnet.xyz";
const std::vector<std::string> kJsonHeaders = {"Content-Type: application/json"};

void append_be64(std::vector<uint8_t>& out, uint64_t v) {
  for (int i = 7; i >= 0; --i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
}

std::string hex0x(const uint8_t* p, size_t n) { return "0x" + to_hex(p, n); }

double num(const nlohmann::json& j) {  // Hyperliquid encodes decimals as strings
  return j.is_string() ? std::stod(j.get<std::string>()) : j.get<double>();
}

std::optional<Address> parse_address(const std::string& s) {
  auto b = from_hex(s);
  if (!b || b->size() != 20) return std::nullopt;
  Address a;
  std::copy(b->begin(), b->end(), a.begin());
  return a;
}

}  // namespace

// ============================================================================
// Signer
// ============================================================================

Signer::Signer(const std::string& hex_key) : ctx_(secp256k1_context_create(SECP256K1_CONTEXT_NONE)) {
  if (!ctx_) throw std::runtime_error("secp256k1_context_create failed");
  // Side-channel hardening recommended by libsecp256k1.
  auto seed = from_hex(random_hex(32));
  if (!secp256k1_context_randomize(ctx_, seed->data())) throw std::runtime_error("context randomize failed");
  secure_zero(seed->data(), seed->size());

  auto raw = from_hex(hex_key);
  if (!raw || raw->size() != 32) {
    if (raw) secure_zero(raw->data(), raw->size());
    throw std::runtime_error("agent key must be 32 bytes of hex");
  }
  std::memcpy(key_.data(), raw->data(), 32);
  secure_zero(raw->data(), raw->size());
  if (!secp256k1_ec_seckey_verify(ctx_, key_.data())) throw std::runtime_error("invalid secp256k1 key");

  secp256k1_pubkey pub;
  if (!secp256k1_ec_pubkey_create(ctx_, &pub, key_.data())) throw std::runtime_error("pubkey derivation failed");
  uint8_t ser[65];
  size_t len = sizeof ser;
  secp256k1_ec_pubkey_serialize(ctx_, ser, &len, &pub, SECP256K1_EC_UNCOMPRESSED);
  const Hash32 h = crypto::keccak256(ser + 1, 64);
  address_ = hex0x(h.data() + 12, 20);
}

Signer::~Signer() { secp256k1_context_destroy(ctx_); }

Signature Signer::sign(const Hash32& digest) const {
  secp256k1_ecdsa_recoverable_signature sig;
  if (!secp256k1_ecdsa_sign_recoverable(ctx_, &sig, digest.data(), key_.data(), nullptr, nullptr))
    throw std::runtime_error("signing failed");
  uint8_t compact[64];
  int recid = 0;
  secp256k1_ecdsa_recoverable_signature_serialize_compact(ctx_, compact, &recid, &sig);
  Signature out;
  std::memcpy(out.r.data(), compact, 32);
  std::memcpy(out.s.data(), compact + 32, 32);
  out.v = 27 + recid;
  return out;
}

// ============================================================================
// Wire format + L1 action signing
// ============================================================================

std::string float_to_wire(double x) {
  char buf[64];
  std::snprintf(buf, sizeof buf, "%.8f", x);
  if (std::fabs(std::strtod(buf, nullptr) - x) >= 1e-12)
    throw std::invalid_argument("float_to_wire causes rounding");
  std::string s(buf);
  if (s.find('.') != std::string::npos) {
    while (s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
  }
  if (s == "-0") s = "0";
  return s;
}

double round_price(double px, int sz_decimals) {
  if (px <= 0) return 0;
  char buf[64];
  std::snprintf(buf, sizeof buf, "%.5g", px);
  const double sig5 = std::strtod(buf, nullptr);
  const double p = std::pow(10.0, std::max(0, 6 - sz_decimals));
  return std::round(sig5 * p) / p;
}

double floor_size(double sz, int sz_decimals) {
  const double p = std::pow(10.0, sz_decimals);
  return std::floor(sz * p + 1e-9) / p;
}

ojson limit_order_wire(int asset, bool is_buy, double px, double sz, bool reduce_only,
                       const std::string& tif) {
  // Key order matters: it is msgpack-encoded for the signature hash.
  ojson w;
  w["a"] = asset;
  w["b"] = is_buy;
  w["p"] = float_to_wire(px);
  w["s"] = float_to_wire(sz);
  w["r"] = reduce_only;
  w["t"]["limit"]["tif"] = tif;
  return w;
}

ojson trigger_order_wire(int asset, bool is_buy, double px, double sz, bool reduce_only,
                         double trigger_px, bool is_market, const std::string& tpsl) {
  ojson w;
  w["a"] = asset;
  w["b"] = is_buy;
  w["p"] = float_to_wire(px);
  w["s"] = float_to_wire(sz);
  w["r"] = reduce_only;
  w["t"]["trigger"]["isMarket"] = is_market;
  w["t"]["trigger"]["triggerPx"] = float_to_wire(trigger_px);
  w["t"]["trigger"]["tpsl"] = tpsl;
  return w;
}

ojson order_action(ojson orders, const std::string& grouping) {
  ojson a;
  a["type"] = "order";
  a["orders"] = std::move(orders);
  a["grouping"] = grouping;
  return a;
}

Hash32 action_hash(const ojson& action, const std::optional<Address>& vault, uint64_t nonce,
                   std::optional<uint64_t> expires_after) {
  std::vector<uint8_t> data = ojson::to_msgpack(action);
  append_be64(data, nonce);
  if (vault) {
    data.push_back(0x01);
    data.insert(data.end(), vault->begin(), vault->end());
  } else {
    data.push_back(0x00);
  }
  if (expires_after) {
    data.push_back(0x00);
    append_be64(data, *expires_after);
  }
  return crypto::keccak256(data.data(), data.size());
}

Hash32 agent_digest(const Hash32& connection_id, bool mainnet) {
  // EIP-712: domain {name:"Exchange", version:"1", chainId:1337, verifyingContract:0x0},
  // primaryType Agent(string source, bytes32 connectionId).
  static const Hash32 domain_separator = [] {
    std::vector<uint8_t> buf;
    auto put = [&](const Hash32& h) { buf.insert(buf.end(), h.begin(), h.end()); };
    put(crypto::keccak256(
        "EIP712Domain(string name,string version,uint256 chainId,address verifyingContract)"));
    put(crypto::keccak256("Exchange"));
    put(crypto::keccak256("1"));
    Hash32 chain{};
    chain[30] = 0x05;  // 1337 = 0x0539
    chain[31] = 0x39;
    put(chain);
    put(Hash32{});  // verifyingContract = address(0)
    return crypto::keccak256(buf.data(), buf.size());
  }();
  static const Hash32 agent_typehash = crypto::keccak256("Agent(string source,bytes32 connectionId)");

  std::vector<uint8_t> s;
  s.insert(s.end(), agent_typehash.begin(), agent_typehash.end());
  const Hash32 src = crypto::keccak256(mainnet ? "a" : "b");
  s.insert(s.end(), src.begin(), src.end());
  s.insert(s.end(), connection_id.begin(), connection_id.end());
  const Hash32 struct_hash = crypto::keccak256(s.data(), s.size());

  std::vector<uint8_t> d = {0x19, 0x01};
  d.insert(d.end(), domain_separator.begin(), domain_separator.end());
  d.insert(d.end(), struct_hash.begin(), struct_hash.end());
  return crypto::keccak256(d.data(), d.size());
}

Signature sign_l1_action(const Signer& signer, const ojson& action,
                         const std::optional<Address>& vault, uint64_t nonce,
                         std::optional<uint64_t> expires_after, bool mainnet) {
  return signer.sign(agent_digest(action_hash(action, vault, nonce, expires_after), mainnet));
}

// ============================================================================
// Client
// ============================================================================

Client::Client(const TradingConfig& cfg, std::unique_ptr<Signer> signer, std::string user_agent,
               const std::atomic<bool>& stop)
    : cfg_(cfg),
      signer_(std::move(signer)),
      stop_(stop),
      ua_(std::move(user_agent)),
      api_(cfg.mainnet ? kMainnetApi : kTestnetApi),
      trade_http_(ua_) {  // no abort flag: never cut an order off mid-flight on shutdown
  if (!cfg_.vault_address.empty()) vault_ = parse_address(cfg_.vault_address);
  // Lowercase for the wire; checksum casing is irrelevant to the exchange.
  std::transform(cfg_.vault_address.begin(), cfg_.vault_address.end(), cfg_.vault_address.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
}

const std::string& Client::query_address() const {
  return cfg_.vault_address.empty() ? cfg_.account_address : cfg_.vault_address;
}

uint64_t Client::next_nonce() {
  // Nonces must be unique per signer; use ms time, strictly increasing.
  const auto now = static_cast<uint64_t>(now_ms());
  uint64_t prev = last_nonce_.load();
  uint64_t next;
  do {
    next = std::max(now, prev + 1);
  } while (!last_nonce_.compare_exchange_weak(prev, next));
  return next;
}

std::optional<nlohmann::json> Client::info(HttpClient& http, const nlohmann::json& req) {
  auto r = http.post(api_ + "/info", req.dump(), kJsonHeaders, 5000);
  if (!r.ok()) {
    if (!stop_.load())
      LOG_WARN("hl info ", req.value("type", "?"), " failed: ", r.error.empty() ? std::to_string(r.status) : r.error);
    return std::nullopt;
  }
  try {
    return nlohmann::json::parse(r.body);
  } catch (...) {
    LOG_WARN("hl info: unparsable response");
    return std::nullopt;
  }
}

std::optional<nlohmann::json> Client::exchange(const ojson& action, std::string& err, double* rtt_ms) {
  const uint64_t nonce = next_nonce();
  std::optional<uint64_t> expires;
  if (cfg_.expires_after_ms > 0) expires = nonce + static_cast<uint64_t>(cfg_.expires_after_ms);
  const Signature sig = sign_l1_action(*signer_, action, vault_, nonce, expires, cfg_.mainnet);

  ojson payload;
  payload["action"] = action;
  payload["nonce"] = nonce;
  payload["signature"]["r"] = hex0x(sig.r.data(), 32);
  payload["signature"]["s"] = hex0x(sig.s.data(), 32);
  payload["signature"]["v"] = sig.v;
  payload["vaultAddress"] = vault_ ? ojson(cfg_.vault_address) : ojson(nullptr);
  payload["expiresAfter"] = expires ? ojson(*expires) : ojson(nullptr);

  auto r = trade_http_.post(api_ + "/exchange", payload.dump(), kJsonHeaders, 5000);
  if (rtt_ms) *rtt_ms = r.total_ms;
  // No definitive answer from the exchange => the action may have executed.
  if (!r.error.empty()) {
    err = std::string(kUnknownOutcome) + "transport: " + r.error;
    return std::nullopt;
  }
  nlohmann::json j;
  try {
    j = nlohmann::json::parse(r.body);
  } catch (...) {
    err = std::string(kUnknownOutcome) + "HTTP " + std::to_string(r.status) + ": " + sanitize(r.body, 200);
    return std::nullopt;
  }
  if (j.value("status", "") != "ok") {
    err = "rejected: " + sanitize(j.contains("response") ? j["response"].dump() : r.body, 300);
    return std::nullopt;
  }
  return j;
}

bool Client::load_meta() {
  auto meta = info(trade_http_, {{"type", "meta"}});
  if (!meta || !meta->contains("universe")) return false;
  assets_.clear();
  int idx = 0;
  for (const auto& u : (*meta)["universe"]) {
    AssetInfo a;
    a.index = idx++;
    a.name = u.value("name", "");
    a.sz_decimals = u.value("szDecimals", 0);
    a.max_leverage = u.value("maxLeverage", 1);
    a.only_isolated = u.value("onlyIsolated", false);
    a.delisted = u.value("isDelisted", false);
    assets_[a.name] = a;
  }
  LOG_INFO("hyperliquid ", cfg_.mainnet ? "mainnet" : "testnet", ": loaded ", assets_.size(), " perps");
  return true;
}

const AssetInfo* Client::asset(const std::string& coin) const {
  auto it = assets_.find(coin);
  return it == assets_.end() ? nullptr : &it->second;
}

int Client::target_leverage(const AssetInfo& a) const {
  int lev = cfg_.leverage > 0 ? cfg_.leverage : a.max_leverage;
  return std::max(1, std::min({lev, a.max_leverage, cfg_.leverage_cap}));
}

bool Client::set_leverage(const std::string& coin) {
  const AssetInfo* a = asset(coin);
  if (!a) return false;
  ojson action;
  action["type"] = "updateLeverage";
  action["asset"] = a->index;
  action["isCross"] = cfg_.cross && !a->only_isolated;
  action["leverage"] = target_leverage(*a);
  std::string err;
  if (!exchange(action, err, nullptr)) {
    LOG_WARN("set leverage ", coin, " failed: ", err);
    leverage_ok_.erase(coin);
    return false;
  }
  leverage_ok_.insert(coin);
  LOG_INFO("leverage ", coin, " = ", target_leverage(*a), "x ", (cfg_.cross && !a->only_isolated) ? "cross" : "isolated");
  return true;
}

std::optional<Account> Client::fetch_account(HttpClient& http) {
  auto j = info(http, {{"type", "clearinghouseState"}, {"user", query_address()}});
  if (!j) return std::nullopt;
  try {
    Account a;
    a.withdrawable = num((*j)["withdrawable"]);
    a.account_value = num((*j)["marginSummary"]["accountValue"]);
    for (const auto& p : (*j)["assetPositions"]) {
      const auto& pos = p["position"];
      a.positions[pos["coin"].get<std::string>()] = num(pos["szi"]);
    }
    a.fetched_ms = now_ms();
    return a;
  } catch (const std::exception& e) {
    LOG_WARN("clearinghouseState parse error: ", e.what());
    return std::nullopt;
  }
}

std::optional<Account> Client::fetch_account() {
  auto a = fetch_account(trade_http_);
  if (a) {
    std::lock_guard lk(mu_);
    account_ = a;
  }
  return a;
}

void Client::keepalive() { fetch_account(); }

void Client::market_data_loop() {
  HttpClient http(ua_, &stop_);
  int64_t last_account = 0;
  while (!stop_.load()) {
    if (auto mids = info(http, {{"type", "allMids"}})) {
      const int64_t t = now_ms();
      std::lock_guard lk(mu_);
      for (const auto& coin : tracked_)
        if (mids->contains(coin)) mids_[coin] = {num((*mids)[coin]), t};
    }
    if (now_ms() - last_account >= 5000) {
      if (auto a = fetch_account(http)) {
        std::lock_guard lk(mu_);
        account_ = a;
      }
      last_account = now_ms();
    }
    sleep_for_ms(1000, stop_);
  }
}

std::optional<double> Client::mid(const std::string& coin) {
  {
    std::lock_guard lk(mu_);
    auto it = mids_.find(coin);
    if (it != mids_.end() && now_ms() - it->second.second <= 2500) return it->second.first;
  }
  // Cache stale: one synchronous round trip on the warm trade connection.
  auto mids = info(trade_http_, {{"type", "allMids"}});
  if (!mids || !mids->contains(coin)) return std::nullopt;
  return num((*mids)[coin]);
}

TradeResult Client::open_long(const std::string& coin) {
  TradeResult res;
  res.dry_run = cfg_.dry_run;
  const AssetInfo* a = asset(coin);
  if (!a) { res.error = "coin " + coin + " is not a Hyperliquid perp"; return res; }
  if (a->delisted) { res.error = coin + " is delisted"; return res; }
  res.leverage = target_leverage(*a);

  const auto px = mid(coin);
  if (!px) { res.error = "no mid price for " + coin; return res; }
  res.mid = *px;

  std::optional<Account> acct;
  {
    std::lock_guard lk(mu_);
    if (account_ && now_ms() - account_->fetched_ms <= 30000) acct = account_;
  }
  if (!acct) acct = fetch_account();
  if (!acct) { res.error = "cannot read account state"; return res; }
  if (auto it = acct->positions.find(coin); it != acct->positions.end() && it->second > 0) {
    res.error = "already long " + coin;
    return res;
  }

  const double margin = acct->withdrawable * cfg_.margin_fraction;
  const double notional = std::min(margin * res.leverage, cfg_.max_notional_usd);
  res.limit_px = round_price(res.mid * (1.0 + cfg_.slippage), a->sz_decimals);
  res.size = floor_size(notional / res.limit_px, a->sz_decimals);
  res.notional = res.size * res.mid;
  if (res.notional < 10.5) {
    res.error = "order below $10 minimum (withdrawable $" + std::to_string(acct->withdrawable) + ")";
    return res;
  }
  if (cfg_.dry_run) return res;

  // Leverage is normally pre-set at startup so this is a single round trip.
  if (!leverage_ok_.count(coin) && !set_leverage(coin)) {
    res.error = "could not set leverage";
    return res;
  }

  ojson orders = ojson::array();
  orders.push_back(limit_order_wire(a->index, true, res.limit_px, res.size, false, "Ioc"));
  std::string err;
  auto j = exchange(order_action(std::move(orders)), err, &res.order_rtt_ms);
  res.sent = true;
  {
    std::lock_guard lk(mu_);
    account_.reset();  // balance changed
  }
  if (!j) { res.error = err; return res; }

  try {
    const auto& st = (*j)["response"]["data"]["statuses"].at(0);
    if (st.contains("filled")) {
      res.filled = true;
      res.size = num(st["filled"]["totalSz"]);
      res.avg_px = num(st["filled"]["avgPx"]);
      res.oid = st["filled"]["oid"].get<long long>();
    } else if (st.contains("error")) {
      res.error = sanitize(st["error"].get<std::string>());
    } else {
      res.error = "unexpected status: " + sanitize(st.dump());
    }
  } catch (const std::exception& e) {
    res.error = std::string("unparsable order response: ") + e.what();
  }

  if (res.filled && cfg_.stop_loss_pct > 0) res.stop_loss = place_stop_loss(*a, res.size, res.avg_px);
  return res;
}

std::string Client::place_stop_loss(const AssetInfo& a, double size, double avg_px) {
  const double trigger = round_price(avg_px * (1.0 - cfg_.stop_loss_pct), a.sz_decimals);
  const double worst = round_price(trigger * (1.0 - cfg_.slippage), a.sz_decimals);
  ojson orders = ojson::array();
  orders.push_back(trigger_order_wire(a.index, false, worst, size, true, trigger, true, "sl"));
  std::string err;
  auto j = exchange(order_action(std::move(orders)), err, nullptr);
  if (!j) return "FAILED: " + err;
  try {
    const auto& st = (*j)["response"]["data"]["statuses"].at(0);
    if (st.contains("error")) return "FAILED: " + sanitize(st["error"].get<std::string>());
  } catch (...) {
  }
  return "stop @ " + float_to_wire(trigger);
}

}  // namespace gw::hl
