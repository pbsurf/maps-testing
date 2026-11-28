#!/bin/bash
# usage: summarize.sh <run dir> ... - base map (osm) blank screen-secs per segment and total for each run, total
#  segment elapsed secs (fixed gesture time + final `wait complete`, i.e. time to complete final view); w/
#  network counters (`netstats`, tileserver.py stats) if present: total requests, connections opened, MB received,
#  requests aborted after being sent, tile store misses
for d in "$@"; do
  printf "%-24s %s  misses %s" "$(basename "$d")" \
    "$(grep '^source osm' "$d/results.txt" | awk '{s+=$4; printf "%6.2f ", $4} END {printf "total %6.2f", s}')" \
    "$(grep -c 'for URL' "$d/app.log")"
  awk '$1 == "elapsed" { e += $2 } END { printf "  elapsed %6.2f", e }' "$d/results.txt"
  if grep -q '^net ' "$d/results.txt"; then
    awk '$1 == "net" { n[$2] += $3 } $1 == "srv" { s[$2] += $3 }
      END { printf "  req %d conn %d MB %.1f aborted %d", n["requests"], n["connections"],
        (n["completed_bytes"] + n["canceled_active_bytes"])/1e6, n["canceled_active"];
        if ("misses" in s) { printf " store_misses %d", s["misses"] } }' "$d/results.txt"
  fi
  echo
done
