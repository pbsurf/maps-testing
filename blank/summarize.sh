#!/bin/bash
# usage: summarize.sh <run dir> ... - base map (osm) blank screen-secs per segment and total for each run
for d in "$@"; do
  printf "%-24s %s  misses %s\n" "$(basename "$d")" \
    "$(grep 'source osm' "$d/results.txt" | awk '{s+=$4; printf "%6.2f ", $4} END {printf "total %6.2f", s}')" \
    "$(grep -c 'for URL' "$d/app.log")"
done
