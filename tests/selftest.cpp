// Offline self-test. Signing vectors come from hyperliquid-python-sdk
// tests/signing_test.py, so passing here means our orders hash and sign
// byte-for-byte like the official SDK.
#include <cstdio>
#include <string>

#include "classifier.hpp"
#include "config.hpp"
#include "crypto/keccak.hpp"
#include "hyperliquid.hpp"
#include "util.hpp"

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::printf("FAIL  %s\n", what.c_str());
  }
}

void check_eq(const std::string& got, const std::string& want, const std::string& what) {
  check(got == want, what + (got == want ? "" : "\n      got:  " + got + "\n      want: " + want));
}

std::string hx(const gw::crypto::Hash32& h) { return gw::to_hex(h.data(), h.size()); }

// The Python SDK prints r/s via to_hex(int), which drops leading zeros.
std::string pad64(std::string h) {
  if (h.rfind("0x", 0) == 0) h = h.substr(2);
  return std::string(64 - h.size(), '0') + h;
}

void check_sig(const gw::hl::Signature& sig, const char* r, const char* s, int v, const std::string& what) {
  check_eq(hx(sig.r), pad64(r), what + " r");
  check_eq(hx(sig.s), pad64(s), what + " s");
  check(sig.v == v, what + " v");
}

void test_keccak() {
  using gw::crypto::keccak256;
  check_eq(hx(keccak256("")), "c5d2460186f7233c927e7db2dcc703c0e500b653ca82273b7bfad8045d85a470", "keccak256('')");
  check_eq(hx(keccak256("abc")), "4e03657aea45a94fc7d47ba826c8d667c0d1e6e33a64a036ec44f58fa12d6c45", "keccak256('abc')");
  // Multi-block absorb checked against NIST SHA3-256 (same permutation, pad 0x06).
  const std::pair<size_t, const char*> sha3[] = {
      {135, "8094bb53c44cfb1e67b7c30447f9a1c33696d2463ecc1d9c92538913392843c9"},
      {136, "3fc5559f14db8e453a0a3091edbd2bc25e11528d81c66fa570a4efdcc2695ee1"},
      {137, "f8d6846cedd2ccfadf15c5879ef95af724d799eed7391fb1c91f95344e738614"},
      {300, "8a5720b2ca0cae7b89ad399c5daab22c29f5c72bcf30ab81e807d9bda95b4580"}};
  for (const auto& [n, want] : sha3) {
    const std::string in(n, 'a');
    check_eq(hx(gw::crypto::keccak256_pad(reinterpret_cast<const uint8_t*>(in.data()), n, 0x06)), want,
             "sha3-256('a' x " + std::to_string(n) + ")");
  }
}

void test_hyperliquid_signing() {
  using namespace gw::hl;
  const Signer w("0x0123456789012345678901234567890123456789012345678901234567890123");

  {  // test_phantom_agent_creation_matches_production
    ojson orders = ojson::array();
    orders.push_back(limit_order_wire(4, true, 1670.1, 0.0147, false, "Ioc"));
    check_eq(hx(action_hash(order_action(orders), std::nullopt, 1677777606040ULL, std::nullopt)),
             "0fcbeda5ae3c4950a548021552a4fea2226858c4453571bf3f24ba017eac2908", "phantom agent connectionId");
  }
  ojson dummy;
  dummy["type"] = "dummy";
  dummy["num"] = 100000000000LL;  // float_to_int_for_hashing(1000)
  check_sig(sign_l1_action(w, dummy, std::nullopt, 0, std::nullopt, true),
            "0x53749d5b30552aeb2fca34b530185976545bb22d0b3ce6f62e31be961a59298",
            "0x755c40ba9bf05223521753995abb2f73ab3229be8ec921f350cb447e384d8ed8", 27, "dummy mainnet");
  check_sig(sign_l1_action(w, dummy, std::nullopt, 0, std::nullopt, false),
            "0x542af61ef1f429707e3c76c5293c80d01f74ef853e34b76efffcb57e574f9510",
            "0x17b8b32f086e8cdede991f1e2c529f5dd5297cbe8128500e00cbaf766204a613", 28, "dummy testnet");

  {  // test_l1_action_signing_order_matches
    ojson orders = ojson::array();
    orders.push_back(limit_order_wire(1, true, 100, 100, false, "Gtc"));
    const ojson a = order_action(orders);
    check_sig(sign_l1_action(w, a, std::nullopt, 0, std::nullopt, true),
              "0xd65369825a9df5d80099e513cce430311d7d26ddf477f5b3a33d2806b100d78e",
              "0x2b54116ff64054968aa237c20ca9ff68000f977c93289157748a3162b6ea940e", 28, "order mainnet");
    check_sig(sign_l1_action(w, a, std::nullopt, 0, std::nullopt, false),
              "0x82b2ba28e76b3d761093aaded1b1cdad4960b3af30212b343fb2e6cdfa4e3d54",
              "0x6b53878fc99d26047f4d7e8c90eb98955a109f44209163f52d8dc4278cbbd9f5", 27, "order testnet");
  }
  {  // test_l1_action_signing_order_with_cloid_matches
    ojson o = limit_order_wire(1, true, 100, 100, false, "Gtc");
    o["c"] = "0x00000000000000000000000000000001";
    ojson orders = ojson::array();
    orders.push_back(o);
    const ojson a = order_action(orders);
    check_sig(sign_l1_action(w, a, std::nullopt, 0, std::nullopt, true),
              "0x41ae18e8239a56cacbc5dad94d45d0b747e5da11ad564077fcac71277a946e3",
              "0x3c61f667e747404fe7eea8f90ab0e76cc12ce60270438b2058324681a00116da", 27, "cloid mainnet");
    check_sig(sign_l1_action(w, a, std::nullopt, 0, std::nullopt, false),
              "0xeba0664bed2676fc4e5a743bf89e5c7501aa6d870bdb9446e122c9466c5cd16d",
              "0x7f3e74825c9114bc59086f1eebea2928c190fdfbfde144827cb02b85bbe90988", 28, "cloid testnet");
  }
  {  // test_l1_action_signing_matches_with_vault
    Address vault{};
    const auto b = gw::from_hex("0x1719884eb866cb12b2287399b15f7db5e7d775ea");
    std::copy(b->begin(), b->end(), vault.begin());
    check_sig(sign_l1_action(w, dummy, vault, 0, std::nullopt, true),
              "0x3c548db75e479f8012acf3000ca3a6b05606bc2ec0c29c50c515066a326239",
              "0x4d402be7396ce74fbba3795769cda45aec00dc3125a984f2a9f23177b190da2c", 28, "vault mainnet");
    check_sig(sign_l1_action(w, dummy, vault, 0, std::nullopt, false),
              "0xe281d2fb5c6e25ca01601f878e4d69c965bb598b88fac58e475dd1f5e56c362b",
              "0x7ddad27e9a238d045c035bc606349d075d5c5cd00a6cd1da23ab5c39d4ef0f60", 27, "vault testnet");
  }
  {  // test_l1_action_signing_tpsl_order_matches (the stop-loss wire format)
    ojson orders = ojson::array();
    orders.push_back(trigger_order_wire(1, true, 100, 100, false, 103, true, "sl"));
    const ojson a = order_action(orders);
    check_sig(sign_l1_action(w, a, std::nullopt, 0, std::nullopt, true),
              "0x98343f2b5ae8e26bb2587daad3863bc70d8792b09af1841b6fdd530a2065a3f9",
              "0x6b5bb6bb0633b710aa22b721dd9dee6d083646a5f8e581a20b545be6c1feb405", 27, "tpsl mainnet");
    check_sig(sign_l1_action(w, a, std::nullopt, 0, std::nullopt, false),
              "0x971c554d917c44e0e1b6cc45d8f9404f32172a9d3b3566262347d0302896a2e4",
              "0x206257b104788f80450f8e786c329daa589aa0b32ba96948201ae556d5637eac", 28, "tpsl testnet");
  }
}

void test_wire_numbers() {
  using namespace gw::hl;
  check_eq(float_to_wire(1670.1), "1670.1", "float_to_wire 1670.1");
  check_eq(float_to_wire(0.0147), "0.0147", "float_to_wire 0.0147");
  check_eq(float_to_wire(100), "100", "float_to_wire 100");
  check_eq(float_to_wire(-0.0), "0", "float_to_wire -0");
  check_eq(float_to_wire(round_price(0.41236789, 1)), "0.41237", "px 5 sig figs");
  check_eq(float_to_wire(round_price(1.23456789, 1)), "1.2346", "px 5 sig figs >1");
  check_eq(float_to_wire(round_price(0.000123456, 0)), "0.000123", "px capped at 6-szDecimals dp");
  check_eq(float_to_wire(round_price(123456.7, 5)), "123460", "px large");
  check_eq(float_to_wire(floor_size(1234.5678, 1)), "1234.5", "size floors");
  check_eq(float_to_wire(floor_size(0.3, 1)), "0.3", "size floor exact");
}

void test_classifier() {
  gw::ClassifierConfig cfg;
  // Use the shipped defaults.
  const auto path = std::string(SELFTEST_EXAMPLE_CONFIG);
  const auto full = gw::load_config(path);
  cfg = full.classifier;
  const gw::Classifier c(cfg);

  auto tradeable = [&](const gw::Classification& r) {
    return r.score >= cfg.trade_threshold && !r.title_negated && r.title_hit;
  };
  auto r1 = c.classify("[Non-Constitutional] AIP: ARB Buyback Program", "");
  check(tradeable(r1), "buyback title trades");
  auto r2 = c.classify("Proposal to Pause the ARB buyback program", "");
  check(r2.title_negated && !tradeable(r2), "negated title does not trade");
  auto r3 = c.classify("Treasury report: Q3 burn rate and runway", "Our monthly burn is 2M; burn-rate falling.");
  check(r3.score == 0, "'burn rate' / 'monthly burn' are ignored");
  auto r4 = c.classify("Temperature Check: Token Burn Mechanism", "");
  check(tradeable(r4), "token burn title trades");
  auto r5 = c.classify("Tokenomics v2", "We propose a buyback. The buyback uses fees. Buybacks run weekly.");
  check(r5.score >= cfg.alert_threshold && !tradeable(r5), "body-only match alerts but does not trade");
  auto r6 = c.classify("Arbitrum Security Program", "Security council elections and the burnout of delegates.");
  check(r6.score == 0, "unrelated proposal scores 0");
  auto r7 = c.classify("Stop buy-backs until audit completes", "");
  check(r7.title_negated, "hyphenated 'buy-backs' + negator detected");
}

void test_text() {
  check_eq(gw::html_to_text("<p>Hello &amp; <b>world</b></p>\n<p>x&#39;y &#x41;</p>"), "Hello & world x'y A", "html_to_text");
  auto t = gw::parse_iso8601_ms("2026-09-03T13:38:55.906Z");
  check(t && *t == 1788442735906LL, "parse_iso8601_ms");
  check_eq(gw::sanitize("a\x1b[31mb\nc"), "a[31mb c", "sanitize strips ESC/newlines");
}

}  // namespace

int main() {
  test_keccak();
  test_hyperliquid_signing();
  test_wire_numbers();
  test_classifier();
  test_text();
  std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
