#!/bin/bash
# usage: [WARM=<cache dir>] [NET=off] [TESTDIR=<dir>] replay.sh <exe> <outdir> <proxy port> [--config.path value ...]
#  WARM: copy this tile cache folder into a fresh test folder (disk cache warm, memory cold)
#  NET=off: no network (requests fail immediately); NET=direct: live servers w/o netshape.py; TESTDIR: persistent test folder (e.g. to warm a cache)
#  TILES=<store.sqlite>: serve tiles from local tileserver.py (port+1) instead of live servers (through netshape.py;
#   NET is ignored); STALL_SECS (default 5): if a command (e.g. final `wait complete`) takes longer, save app state
#   (stalldump.sh: backtraces, UrlClient requests, sockets) to <outdir>/stall-<n>.txt; applies to every gesture
#   command (limit: its duration + STALL_SECS); TILES_RECORD=1: fetch tiles missing from store from live servers and add them
#  SEGMENTS="<name> ...": run only these segments (e.g. "lyon14")
#  SCENE_UPDATES="<path>=<value> ...": scene updates before the segments (e.g. tile URL; see below)
#  NODRAW=1: no GL drawing (LD_PRELOAD testing/labels/nodraw.c), much faster frames under Xvfb
#  NETSHAPE="<one-way latency ms> <down kbit/s> <up kbit/s>": netshape.py link (default "50 8000 2000")
# Recorded-gesture replay (wheel zoom ~7 levels/s, 0.23 s flings, 1-1.5 s pauses; from manual session input
#  log) in three segments; each segment: fresh view, wait complete, `blank start`, gestures, wait complete,
#  `blank stop`. Default: shaped network (netshape.py, 50 ms one-way, 8 Mbit/s down), cold cache.
# Results (base map blank screen-secs per segment, etc.) in <outdir>/results.txt; see README.md
set -u
EXE=$1; OUT=$2; PORT=$3; shift 3
S=$(dirname "$(readlink -f "$0")")
mkdir -p "$OUT"; rm -f "$OUT/results.txt"
cd "$S/../.."  # repo root
TD=${TESTDIR:-}
if [ -n "${WARM:-}" ]; then
  TD="$OUT/testdir"; rm -rf "$TD"; mkdir -p "$TD"; cp -r "$WARM" "$TD/cache"
fi
TDARG=(); [ -n "$TD" ] && TDARG=(--test-dir "$TD")
TSRV=""
if [ -n "${TILES:-}" ]; then
  TPORT=$((PORT + 1)); NET=""
  python3 -I "$S/tileserver.py" $TPORT "$TILES" ${TILES_RECORD:+--record} &
  TSRV=$!
fi
if [ "${NET:-}" = off ] && [ -z "$TSRV" ]; then
  PORT=9; PROXY=""  # closed port: requests fail immediately
elif [ "${NET:-}" = direct ] && [ -z "$TSRV" ]; then
  PROXY=""  # live servers, real network (no proxy)
else
  python3 -I "$S/netshape.py" $PORT ${NETSHAPE:-50 8000 2000} &
  PROXY=$!
fi
FIFO="$OUT/fifo"; rm -f "$FIFO"; mkfifo "$FIFO"
PROXYENV=(http_proxy=http://127.0.0.1:$PORT https_proxy=http://127.0.0.1:$PORT)
[ "${NET:-}" = direct ] && [ -z "$TSRV" ] && PROXYENV=()
# NODRAW=1: GL draw calls are no-ops (../labels/nodraw.c) - no llvmpipe rasterization, so frames are fast; tile
#  loading and the blank metric (tile coverage, not pixels) don't need drawing (but 3D terrain's depth pass does)
NODRAWENV=()
if [ -n "${NODRAW:-}" ]; then
  gcc -O2 -shared -fPIC -o build/nodraw.so testing/labels/nodraw.c && NODRAWENV=(LD_PRELOAD="$PWD/build/nodraw.so")
fi
env "${PROXYENV[@]}" "${NODRAWENV[@]}" ASCEND_URL_TIMING="$OUT/urltiming.txt" \
  xvfb-run -a -s "-screen 0 1600x1000x24" "$EXE" --automation "$FIFO" "${TDARG[@]}" --terrain_3d.enabled false "$@" \
  > "$OUT/app.log" 2>&1 &
APP=$!
U="testing/uidrive.sh $FIFO"
apppid() {  # the ascend process (not xvfb-run) started w/ our FIFO
  for p in $(pgrep -x ascend); do tr '\0' ' ' < /proc/$p/cmdline | grep -q -- "--automation $FIFO" && echo $p; done
}
$U set autodump off > /dev/null
if [ -n "$TSRV" ]; then
  $U scene sources.osm.url "http://127.0.0.1:$TPORT/osm/{z}/{x}/{y}" > /dev/null
  $U scene sources.elevation.url "http://127.0.0.1:$TPORT/elev/{z}/{y}/{x}" > /dev/null
fi
# SCENE_UPDATES="<path>=<value> ...", e.g. "sources.osm.url=https://tiles.styluslabs.com/v1/{z}/{x}/{y}"
for upd in ${SCENE_UPDATES:-}; do $U scene "${upd%%=*}" "${upd#*=}" > /dev/null; done
srvstats() { [ -n "$TSRV" ] && curl -s --noproxy '*' "http://127.0.0.1:$TPORT/_stats${1:-}"; }
C=400,450

nstalls=0
watched() {  # run uidrive command; if it takes STALL_SECS (default 5) longer than its duration (last arg, if a
  #  number), save app state (stalldump.sh) while it's still running
  local secs=${!#}; [[ $secs =~ ^[0-9.]+$ ]] || secs=0
  local limit ticks=0
  limit=$(awk -v d="$secs" -v s="${STALL_SECS:-5}" 'BEGIN { printf "%d", (d + s)*5 }')  # in 0.2 s ticks
  $U "$@" > /dev/null &
  local cpid=$!
  while kill -0 $cpid 2>/dev/null; do
    sleep 0.2; ticks=$((ticks + 1))
    if [ $ticks -eq $limit ]; then
      nstalls=$((nstalls + 1))
      echo "stall $nstalls: '$*' not done after $(awk -v t=$ticks 'BEGIN {print t/5}') s" >> "$OUT/results.txt"
      "$S/stalldump.sh" "$(apppid)" "$OUT/stall-$nstalls.txt" "${TPORT:-}"
    fi
  done
  wait $cpid
}

segment() {  # name, view, commands (';' separated)
  local name=$1 view=$2 cmds=$3
  [[ -n "${SEGMENTS:-}" && " $SEGMENTS " != *" $name "* ]] && return
  $U view $view > /dev/null
  $U wait complete > /dev/null
  $U blank start > /dev/null
  $U netstats reset > /dev/null
  # CPU accounting for segment: app (perf: task-clock, cycles, instructions) and VM idle (/proc/stat)
  local perfout="$OUT/perf-$name.csv" idle0
  perf stat -x, -e task-clock,cycles,instructions -p "$(apppid)" -o "$perfout" 2>/dev/null &
  local perfpid=$!
  idle0=$(awk '/^cpu /{print $5 + $6, $2+$3+$4+$5+$6+$7+$8+$9}' /proc/stat)
  srvstats "?reset" > /dev/null
  IFS=';' read -ra parts <<< "$cmds"
  for c in "${parts[@]}"; do
    watched $c
    case $c in wheel*|drag*) $U blank mark > /dev/null;; esac  # pause starts at end of gesture
  done
  watched wait complete
  echo "## $name" >> "$OUT/results.txt"
  $U blank stop | grep -E "^(elapsed|source|pause)" >> "$OUT/results.txt"
  $U netstats | grep -E '^[a-z_]+ [0-9]+$' | sed 's/^/net /' >> "$OUT/results.txt"
  srvstats | sed 's/^/srv /' >> "$OUT/results.txt"
  kill -INT $perfpid 2>/dev/null; wait $perfpid 2>/dev/null
  awk -v i0="$idle0" '/^cpu /{ split(i0, a, " "); idle = $5 + $6 - a[1]; tot = $2+$3+$4+$5+$6+$7+$8+$9 - a[2];
    printf "cpu vm_idle_frac %.3f\n", idle/tot }' /proc/stat >> "$OUT/results.txt"
  awk -F, '$3 == "task-clock" { tc = $1 } $3 == "cycles" { cyc = $1 } $3 == "instructions" { ins = $1 }
    END { printf "cpu app_cpu_secs %.2f app_ghz %.2f app_ginstr %.2f\n", tc/1000, cyc/(tc*1e6), ins/1e9 }' \
    "$perfout" >> "$OUT/results.txt"
}

GESTURES="wheel $C -41 0.4;sleep 1.5;wheel $C 41 0.6;sleep 1.5;wheel $C -41 0.4;sleep 1.5;\
drag 640,450 160,450 0.23;sleep 1.0;drag 160,450 640,450 0.23;sleep 1.0;drag 400,700 400,250 0.23;sleep 1.0;\
wheel $C -17 0.2;sleep 1.0;wheel $C -17 0.2;sleep 1.0;wheel $C 50 0.7;sleep 1.5;wheel $C -57 0.55;sleep 2"

segment lyon14      "4.8357 45.7640 14"  "$GESTURES"
segment grenoble10  "5.7245 45.1885 10"  "$GESTURES"
segment marseille15 "5.3698 43.2965 15"  "$GESTURES"

$U quit > /dev/null 2>&1
wait $APP
[ -n "$PROXY" ] && kill $PROXY
[ -n "$TSRV" ] && kill $TSRV
[ -n "${WARM:-}" ] && rm -rf "$TD"
exit 0
