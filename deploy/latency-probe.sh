#!/usr/bin/env bash
# Run on a candidate VM (e.g. AWS ap-northeast-1 vs us-west-1) to pick a region.
# The critical path is: forum push arrives -> 1 forum round trip (fetch topic)
# -> 1 Hyperliquid round trip (order). So compare  forum_rtt + hl_rtt.
# Usage: deploy/latency-probe.sh https://forum.arbitrum.foundation [https://gov.uniswap.org ...]
set -euo pipefail
[ $# -ge 1 ] || { echo "usage: $0 <forum base url>..." >&2; exit 2; }

warm() {  # time of the 2nd request on a reused connection (= one real round trip)
  curl -sS "$@" -o /dev/null -o /dev/null -w '%{time_total}\n' | tail -1
}
median() { sort -n | awk '{a[NR]=$1} END {print a[int((NR+1)/2)]}'; }

hl=$(for _ in 1 2 3 4 5; do
  warm -H 'Content-Type: application/json' -d '{"type":"allMids"}' \
    https://api.hyperliquid.xyz/info https://api.hyperliquid.xyz/info
done | median)
printf 'hyperliquid order-path RTT  %6.1f ms\n' "$(echo "$hl * 1000" | bc)"

for forum in "$@"; do
  f=$(for _ in 1 2 3 4 5; do warm "$forum/about.json" "$forum/about.json"; done | median)
  printf '%-40s RTT %6.1f ms   critical path ~%6.1f ms\n' "$forum" \
    "$(echo "$f * 1000" | bc)" "$(echo "($f + $hl) * 1000" | bc)"
done
