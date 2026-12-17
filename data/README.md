# DAO governance venues: CoinGecko top 300 × Hyperliquid perps

Where each tokenized DAO in the CoinGecko top 300 publishes proposals, how to
read that venue through its API, and whether the token has a Hyperliquid perp.
It is the source list for govwatch's watchers. The workbook is the original.
The CSVs are exports of its data sheets, so changes show up in git diffs.

**Snapshot taken 2026-09-27 15:15 UTC.** Market caps, prices, ranks and
Hyperliquid listings move. Treat the numbers as a point-in-time snapshot.

| File | Rows | Contents |
|---|---:|---|
| `Top300_DAO_Governance_Hyperliquid.xlsx` | | Original workbook: cover page (methodology), summary charts, and every sheet below |
| `eligible_daos.csv` | 86 | One row per eligible DAO token: type, confidence, platforms, governance and forum URLs, Snapshot space, primary API, Hyperliquid perp and leverage, notes |
| `gov_surfaces.csv` | 138 | One row per (token, governance platform) with page URL, API URL, API docs and how to query it. `tools/gen_sources.py` reads this one |
| `platform_catalog.csv` | 36 | How to poll each kind of venue: Snapshot, Agora, Governor, Discourse, Commonwealth, Cosmos x/gov, OpenGov, Realms, Sky and others |
| `top300_universe.csv` | 300 | Every coin reviewed, DAO or not, with classification and Hyperliquid flags |
| `hl_perps.csv` | 234 | The Hyperliquid perp universe, matched to CoinGecko where possible |
| `surface_overrides.csv` | | Corrections found by checking venues live (redirects, dead hosts, removed Snapshot spaces). Applied on top of the workbook data |

## Headline counts

| | |
|---|---:|
| Coins reviewed | 300 |
| DAO-run with a public proposal venue (eligible) | 86 |
| Eligible **and** a live Hyperliquid perp | 54 |
| Eligible tokens with a known Snapshot space / Discourse forum | 31 / 31 |
| Generated govwatch sources (live-checked 2026-12-17) | 35 (18 Discourse, 17 Snapshot), 26 coins |

Platforms that govwatch doesn't read yet are still catalogued, with API
endpoints, for future source types: Agora, Governor contracts, Cosmos x/gov,
Polkadot OpenGov, Realms, Sky and others.

## What counts as eligible

A token is **eligible** if its holders, or an equally open group (stakers,
DReps, NNS neurons), can publish and decide proposals on a public venue.

- **In:** governance tokens with a Snapshot space, Agora/Governor, Cosmos x/gov, OpenGov, NNS, Realms, Sky, Curve DAO, Jupiter vote, Helium vote, Politeia and similar venues.
- **In, flagged `hybrid`:** L1s with a public proposal feed that is partly foundation- or validator-run (ATOM, DOT, TIA, INJ, SEI, ICP, XTZ, ADA via DReps, and APT/AVAX/NEAR through AIP-style forums).
- **Out:** proof-of-work coins, exchange tokens, fiat-backed stablecoins, tokenized stocks and T-bill funds, and memecoins without a verified venue.
- **Out unless verified:** Snapshot spaces that squat a ticker (e.g. `asterdao.eth`, `pinetwork.eth`).
- **Confidence** `high` means the venue was verified in the pull (Snapshot follower and proposal counts, or the official URL). `med`/`low` means the venue exists but is thin or foundation-controlled.

The Hyperliquid match uses the live perp list, including k-prefix aliases for
1000-unit contracts (e.g. `kPEPE`). Delisted contracts are flagged. A live
perp means the contract exists. It does not mean the market is liquid. Check
`hl_day_notional_usd` before sizing.

## Refreshing

None of these steps needs an API key.

1. CoinGecko: `GET https://api.coingecko.com/api/v3/coins/markets?vs_currency=usd&order=market_cap_desc&per_page=250&page=1`, then `page=2`. The free tier is rate-limited, so wait 20–30 s between requests.
2. Hyperliquid: `POST https://api.hyperliquid.xyz/info` with body `{"type":"metaAndAssetCtxs"}`.
3. Snapshot: `POST https://hub.snapshot.org/graphql` with `spaces(where:{id_in:[...]}) { id name followersCount proposalsCount verified }`.
4. Discourse: `GET {forum}/latest.json`, then `{forum}/t/{id}.json`. `created_at` has millisecond precision and is the time the proposal first became public.
5. Cosmos: `GET https://rest.cosmos.directory/{chain}/cosmos/gov/v1/proposals`.

After updating the workbook:

```bash
pip install openpyxl
python3 tools/xlsx_to_csv.py     # workbook -> data/*.csv
python3 tools/gen_sources.py     # data/*.csv + overrides -> config.daos.example.json
./build/govwatch --config config.daos.example.json --check
```

## Caveats

- Classification was curated against the 2026-09-27 top 300. It is not a crawl of every Snapshot space.
- Tally shut down in March 2026. Several DAOs now vote through Agora or directly on Governor contracts.
- Forums move. When a host redirects or disappears, record it in `surface_overrides.csv` and leave the exported CSVs as they are.

Market data from [CoinGecko](https://www.coingecko.com/) and the
[Hyperliquid](https://hyperliquid.xyz/) public API.
