#!/bin/bash
# usage: analyze.sh <run dir> ... - per run: osm blank and nonfinal secs, elapsed, per-pause aggregates (needs
#  patches/explore-measurement.patch: `blank mark`, nonfinal), net counters and drop stats (`netstats`)
# per run: osm totals and per-pause aggregates (30 pauses = 3 segments x 10)
for d in "$@"; do
  awk -v d="$(basename "$d")" '
    $1 == "elapsed" { el += $2 }
    $1 == "source" && $2 == "osm" { bl += $4; nf += $12 }
    $1 == "pause" && $3 == "at" { np++; if ($8 >= 0) { ns++; st += $8 } }
    $1 == "pause" && $4 == "osm" {
      if ($6 >= 0) { nc++; ct += $6 }
      if ($8 >= 0) { nfin++; ft += $8 }
      pnf += $12; enf += $16
      if ($2 == 9) { lastfin += ($8 >= 0 ? $8 : 99) }  # final pause of segment ends after wait complete
    }
    $1 == "net" && $2 ~ /^drop_/ { dr[$2] += $3 }
    $1 == "net" && $2 == "requests" { req += $3 }
    $1 == "net" && $2 == "connections" { conn += $3 }
    END {
      printf "%-8s blank %5.2f nonfinal %6.2f elapsed %6.2f | clear %2d/%d avg %.2f | final %2d/%d avg %.2f | settled %2d avg %.2f | end_nonfinal sum %.2f | last-pause final %.2f | req %d conn %d",
        d, bl, nf, el, nc, np, nc ? ct/nc : 0, nfin, np, nfin ? ft/nfin : 0, ns, ns ? st/ns : 0, enf, lastfin, req, conn
      if (dr["drop_loaded"] > 0) printf " | drop %d (%.1f MB) reused_task %d reused_later %d (%.1f MB)", dr["drop_loaded"],
        dr["drop_loaded_bytes"]/1e6, dr["drop_reused_task"], dr["drop_reused_later"], dr["drop_reused_later_bytes"]/1e6
      printf "\n"
    }' "$d/results.txt"
done
