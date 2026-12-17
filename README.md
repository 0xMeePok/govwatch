# govwatch

Watches DAO governance feeds for new proposals about **buybacks / token burns**,
opens a long on Hyperliquid when one matches, rings your Android phone until you
dismiss it, and messages you on Telegram.

```
                ┌──────────────── cloud VM · outbound-only, no open ports ────────────────┐
 Discourse ─push (MessageBus)─► DiscourseSource ─┐                                         │
 forum     ─poll every 20s───►  (safety net)     │                                         │
 Snapshot  ─poll every 5s────►  SnapshotSource ──┼─► Engine ─► classify (<0.3 ms)          │
                                                 │     │  └─► risk checks ─► Hyperliquid: IOC long
                                                 │     │                     (leverage pre-set, stop-loss)
                                                 │     └─► Notifier thread ─► ntfy  ──► phone rings until dismissed
                                                 │                         └► Telegram
                └─────────────────────────────────────────────────────────────────────────┘
```

## Which DAOs it covers

[`data/`](data/) maps the **CoinGecko top 300** (snapshot 2026-09-27) to their
governance venues: 86 DAO tokens with a public proposal venue, 54 of them with
a live Hyperliquid perp. It lists each token's Discourse forum, Snapshot space,
on-chain governor or other venue, the API to read it, and its Hyperliquid
contract and leverage. See [`data/README.md`](data/README.md) for methodology
and caveats.

[`config.daos.example.json`](config.daos.example.json) is generated from that
data. It watches every DAO token with a live perp that has a Discourse forum or
Snapshot space that answered when checked on 2026-12-17: **36 sources, 26
coins** (ARB, UNI, OP, ENS, LDO, ENA, MNT, STRK, COMP, JUP, SKY, EIGEN and
more). Venues that have moved or gone are listed in
[`data/surface_overrides.csv`](data/surface_overrides.csv). Regenerate it with
`python3 tools/gen_sources.py`.

## Repository layout

```
src/              C++ service: sources (Discourse, Snapshot), classifier, engine, Hyperliquid client, notifier
tests/            self-test, including Hyperliquid SDK signing vectors
deploy/           systemd unit, Ubuntu installer, latency probe
data/             DAO governance venue dataset (workbook + CSV exports + live-check overrides)
tools/            xlsx_to_csv.py (workbook -> CSV), gen_sources.py (CSV -> config.daos.example.json)
config.example.json        commented config with one DAO (Arbitrum)
config.daos.example.json   generated config covering every DAO with a live Hyperliquid perp
```

## Design choices

| Naive approach | What's built | Why |
|---|---|---|
| Poll the forum page | **Subscribe to Discourse MessageBus** (the push feed the forum's own UI uses), plus a 20 s safety-net poll | Discourse publishes a new topic on the public `/latest` channel ~30 ms after creation (verified on the Arbitrum forum). Polling adds half a poll interval on average. The listing endpoint was also served from Discourse's anonymous cache during testing (`x-discourse-cached: true`), so it can be stale. |
| Emit to phone → then trade | **Trade in the same process** that detects. The phone is notification-only | Removes a network hop from the critical path. The alarm is queued before the order and delivered on another thread, so it adds 0 ms. The server never accepts inbound commands, so a compromised phone or Telegram account can't trigger trades. |
| C++ listener on Android | **ntfy app** (open source) with "Keep alerting for highest priority" | Android kills background sockets in Doze mode, and alarms need Java/Kotlin APIs (notification channels, DND override). ntfy already handles delivery in Doze, rings until dismissed and overrides DND. The server just POSTs to it. |
| C++ for lowest latency | C++ (done), but the gains are elsewhere | Measured: classify 0.03–0.3 ms, signing ~50 µs. Network round trips are 5–300 ms. What matters: push instead of polling, warm TLS connections, leverage set in advance (the trade is a **single** HTTP request), cached mid price and balance, hosting region. |
| Keyword match → max long | Scored classifier + guardrails | "burn rate" appears in most treasury proposals. "Pause the buyback" is bearish. Body-only mentions are noisy. So: title match required to trade, negation detection, ignore list, stale-event guard, caps, stop-loss, kill switch. |
| Forum only | Forum + **Snapshot** (same pipeline) | Some DAOs go straight to Snapshot, and it confirms forum signals. Add more sources in config. |

## Build and test

Needs CMake ≥ 3.24, a C++20 compiler and libcurl ≥ 7.85. libsecp256k1 and
nlohmann/json are fetched at pinned versions with SHA-256 verification.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
./build/govwatch_selftest     # 57 checks, incl. Hyperliquid SDK signing vectors
```

The self-test signs the same orders as the official `hyperliquid-python-sdk`
test suite (mainnet, testnet, sub-account, cloid, stop-loss) and checks for
byte-identical signatures. A live testnet request also returned the exact
agent address that `--check` derives, so the exchange recovers the right signer.

## Setup

**1. Hyperliquid, limiting what can be lost**
- Create a **sub-account** holding only what this bot may risk, and set `vault_address` to it.
- Generate an **API wallet** at app.hyperliquid.xyz → API, and authorize it. It can place orders but **cannot withdraw**. Its private key is the only key on the server. Your main wallet key never leaves you.
- Testnet: do the same on app.hyperliquid-testnet.xyz. API wallets are per network.

**2. Phone alarm (ntfy)**
- Server: self-host ntfy with `auth-default-access: deny-all` and an access token, or use a reserved ntfy.sh topic with a token. Without a token, the topic name is the only secret.
- Android: install ntfy (F-Droid or Play) and subscribe to the topic. In settings, turn on **"Keep alerting for highest priority"**. Under Channel settings, enable **DND override** for the max-priority channel. Enable instant delivery, and exempt ntfy from battery optimization.

**3. Telegram**: create a bot with @BotFather and message it once. Get your chat id from `https://api.telegram.org/bot<TOKEN>/getUpdates`.

**4. Config**: copy `config.example.json` (one DAO, every field commented) or `config.daos.example.json` (every DAO token with a live Hyperliquid perp) to `config.json`, and edit it. Delete the sources you don't want. Secrets go in files, never in the config. Check it with `./build/govwatch --config config.json --check`.

**5. Roll out in stages** (each is one config change):
1. `trading.enabled=false`: alerts only. Run `--test-alert` and make sure the phone rings.
2. `enabled=true, network=testnet, dry_run=true`: logs the exact order it *would* place.
3. `dry_run=false` on testnet: real fills with play money.
4. `network=mainnet` with a small sub-account balance.

## Deploy

```bash
sudo deploy/install-ubuntu.sh          # build, self-test, create user, install systemd unit
deploy/latency-probe.sh https://forum.arbitrum.foundation   # run on each candidate region
```

- **Region**: critical path ≈ forum round trip + Hyperliquid round trip. Hyperliquid's API origin is widely reported to be in Tokyo (AWS ap-northeast-1). The Arbitrum forum is on Discourse's US hosting (~435 ms TCP connect in one test from Asia). Run the probe in ap-northeast-1 and us-west-1 and pick the lower total. The answer can differ per forum.
- **Network**: security group with **zero inbound rules**. Administer through AWS SSM Session Manager (or GCP IAP), not SSH on the internet.
- **Time**: nonces are millisecond timestamps, so keep chrony running (the installer adds it; AWS provides a local time source).
- **Sandbox**: the unit runs as an unprivileged user with a read-only OS, no new privileges, syscall filtering and IP-only sockets. Secrets arrive via `LoadCredential=` and are readable only by this service.
- One instance per API wallet. Two would double-trade. For redundancy, run a second instance with `trading.enabled=false` as an alert-only watchdog.

## Operating

| Action | How |
|---|---|
| Stop all trading now | `sudo touch /var/lib/govwatch/HALT` (alerts continue) |
| Resume | `sudo rm /var/lib/govwatch/HALT` |
| Logs | `journalctl -u govwatch -f` (every event logs publish→detect and detect→fill latency) |
| Validate config/secrets | `--check` (read-only: agent address, balance, leverage per coin) |
| Health | Telegram warning if any source is silent for `source_stale_alert_s` |

Guardrails applied before every order: kill switch, `max_event_age_s` (never
trade on proposals found after downtime), per-coin cooldown, daily trade cap,
already-long check, `max_notional_usd`, `leverage_cap`, IOC limit at
mid × (1 + slippage) so it never chases, and `expiresAfter` (the exchange
rejects the order if delayed). A reduce-only stop-loss is placed after the fill.
The first ever run baselines each source, so existing proposals are never
traded.

## Security model

- Server key = API wallet only: it can trade, it cannot withdraw. Exposure = sub-account balance.
- Key kept in `mlock`ed memory and wiped on exit. Secret files must be `chmod 600` (warns otherwise). Tokens never logged.
- HTTPS only, certificate verification on, no redirects, 8 MB response cap.
- Forum text is untrusted input. Matching is regex-free and linear time. Text is sanitized before logs. Telegram is sent as plain text. Remote text never goes into HTTP headers.
- Dependencies pinned by hash. Hardened compiler/linker flags.

## Worth considering next

- **LLM confirmation** for body-only matches (Claude Haiku 4.5 adds roughly a second). Better precision on proposals like "Tokenomics v2" whose buyback is only in the body.
- **On-chain `ProposalCreated`** via a WebSocket RPC for DAOs that skip the forum.
- **Hyperliquid WebSocket** for prices instead of the 1 s cache (small gain; the IOC limit already bounds price).
- **One Snapshot query for all spaces** (`space_in: [...]`). Each space is polled separately today, so the generated config slows every space to 14 s to stay under Snapshot's 100 req/min. A single batched query could poll all of them every 2 s.
- **More source types** from [`data/platform_catalog.csv`](data/platform_catalog.csv): Agora REST, Cosmos x/gov and Polkadot OpenGov cover most of the eligible DAOs that aren't on Discourse or Snapshot.

## Honest caveats

Forum proposals are often early discussions that never pass, and other bots
watch the same feeds. At 10x, a ~10% adverse move liquidates. Nothing here
shows that this edge exists, and nothing here is financial advice. What the
code can do is keep a false positive from being catastrophic. Size the
sub-account accordingly, and use at your own risk.
