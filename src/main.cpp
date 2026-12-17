#include <curl/curl.h>

#include <csignal>
#include <cstring>
#include <set>
#include <thread>

#include "config.hpp"
#include "engine.hpp"
#include "hyperliquid.hpp"
#include "log.hpp"
#include "notifier.hpp"
#include "sources/source.hpp"
#include "state.hpp"
#include "util.hpp"

namespace {

std::atomic<bool> g_stop{false};
static_assert(std::atomic<bool>::is_always_lock_free, "signal handler needs lock-free atomic");

extern "C" void on_signal(int) { g_stop.store(true); }

int usage() {
  std::fprintf(stderr,
               "usage: govwatch [--config config.json] [--check | --test-alert]\n"
               "  --check       validate config + secrets, show agent address, balance, leverage; no side effects\n"
               "  --test-alert  send one test alarm (ntfy) + Telegram message and exit\n");
  return 2;
}

}  // namespace

int main(int argc, char** argv) {
  using namespace gw;
  std::string config_path = "config.json";
  bool check = false, test_alert = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--config" && i + 1 < argc) config_path = argv[++i];
    else if (a == "--check") check = true;
    else if (a == "--test-alert") test_alert = true;
    else return usage();
  }

  struct sigaction sa{};
  sa.sa_handler = on_signal;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGINT, &sa, nullptr);
  sigaction(SIGTERM, &sa, nullptr);
  std::signal(SIGPIPE, SIG_IGN);
  curl_global_init(CURL_GLOBAL_DEFAULT);

  int rc = 0;
  try {
    const Config cfg = load_config(config_path);
    Notifier notifier(cfg.notify, cfg.user_agent);

    if (test_alert) {
      notifier.push({Alert::Kind::Alarm, "GOVWATCH TEST",
                     "Test alarm from govwatch. If your phone is ringing, alarms work - dismiss it.", ""});
      const std::atomic<bool> done{true};
      notifier.run(done);  // drains the queue, then returns
      curl_global_cleanup();
      return 0;
    }

    std::set<std::string> coins;
    for (const auto& s : cfg.sources) coins.insert(s.coin);

    // ---- Hyperliquid (all fallible setup happens before any thread starts)
    std::unique_ptr<hl::Client> hl;
    if (cfg.trading.enabled) {
      auto key = read_secret(cfg.trading.agent_key_file);
      if (!key) throw std::runtime_error("agent key file '" + cfg.trading.agent_key_file + "' not found");
      auto signer = std::make_unique<hl::Signer>(*key);
      secure_zero(key->data(), key->size());
      hl = std::make_unique<hl::Client>(cfg.trading, std::move(signer), cfg.user_agent, g_stop);
      LOG_INFO("API wallet (agent) ", hl->agent_address(), " trades for ", hl->query_address(),
               " on ", hl->mainnet() ? "MAINNET" : "testnet");
      if (!hl->load_meta()) throw std::runtime_error("cannot load Hyperliquid meta");
      for (const auto& coin : coins) {
        const auto* a = hl->asset(coin);
        if (!a) throw std::runtime_error("coin '" + coin + "' is not a Hyperliquid perp (names are case-sensitive)");
        const int lev = hl->target_leverage(*a);
        LOG_INFO("  ", coin, ": asset ", a->index, ", max ", a->max_leverage, "x, using ", lev, "x",
                 a->only_isolated ? " (isolated only)" : "");
        if (cfg.trading.stop_loss_pct > 0 && cfg.trading.stop_loss_pct >= 0.9 / lev)
          LOG_WARN("  ", coin, ": stop_loss_pct ", cfg.trading.stop_loss_pct,
                   " is near/after the liquidation distance at ", lev, "x; the stop may never fire");
        hl->track(coin);
      }
      if (auto acct = hl->fetch_account())
        LOG_INFO("account value $", acct->account_value, ", withdrawable $", acct->withdrawable);
      else
        LOG_WARN("could not read account state for ", hl->query_address());
      if (!check && !cfg.trading.dry_run) {
        LOG_WARN("LIVE TRADING ENABLED", hl->mainnet() ? " ON MAINNET" : " (testnet)");
        for (const auto& coin : coins) hl->set_leverage(coin);  // pre-set: trade path = 1 round trip
      }
    } else {
      LOG_INFO("trading disabled (alerts only)");
    }

    if (check) {
      for (const auto& s : cfg.sources)
        LOG_INFO("source ", s.name, " (", s.type, ") -> ", s.coin, " ",
                 s.type == "discourse" ? s.base_url + s.category_path : s.space);
      LOG_INFO("telegram: ", notifier.telegram_enabled() ? "on" : "off", ", ntfy: ", notifier.ntfy_enabled() ? "on" : "off");
      LOG_INFO("config OK");
      curl_global_cleanup();
      return 0;
    }

    StateStore state(cfg.state_file);
    Engine engine(cfg, state, notifier, hl.get(), g_stop);
    std::vector<std::unique_ptr<Source>> sources;
    for (const auto& sc : cfg.sources) {
      sources.push_back(make_source(sc, cfg.user_agent, state,
                                    [&engine](ProposalEvent ev) { engine.submit(std::move(ev)); }, g_stop));
      engine.watch(sources.back().get());
    }

    // ---- threads
    std::atomic<bool> notifier_stop{false};
    std::thread notifier_thread([&] { notifier.run(notifier_stop); });
    std::thread market_thread;
    if (hl) market_thread = std::thread([&] { hl->market_data_loop(); });
    for (auto& s : sources) s->start();

    const std::string mode = !hl ? "alerts only" : cfg.trading.dry_run ? "DRY RUN" : "LIVE";
    notifier.push({Alert::Kind::Info, "govwatch started",
                   std::to_string(sources.size()) + " sources, trading: " + mode +
                       (hl ? std::string(hl->mainnet() ? " (mainnet)" : " (testnet)") : ""),
                   ""});

    engine.run();  // until SIGINT / SIGTERM

    LOG_INFO("shutting down");
    for (auto& s : sources) s->join();
    if (market_thread.joinable()) market_thread.join();
    notifier.push({Alert::Kind::Info, "govwatch stopped", "Service stopped - proposals are NOT being monitored.", ""});
    notifier_stop.store(true);
    notifier_thread.join();
  } catch (const std::exception& e) {
    LOG_ERROR("fatal: ", e.what());
    rc = 1;
  }
  curl_global_cleanup();
  return rc;
}
