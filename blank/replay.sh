#!/bin/bash
# usage: [WARM=<cache dir>] [NET=off] [TESTDIR=<dir>] replay.sh <exe> <outdir> <proxy port> [--config.path value ...]
#  WARM: copy this tile cache folder into a fresh test folder (disk cache warm, memory cold)
#  NET=off: no network (requests fail immediately); TESTDIR: persistent test folder (e.g. to warm a cache)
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
if [ "${NET:-}" = off ]; then
  PORT=9; PROXY=""  # closed port: requests fail immediately
else
  python3 -I "$S/netshape.py" $PORT 50 8000 2000 &
  PROXY=$!
fi
FIFO="$OUT/fifo"; rm -f "$FIFO"; mkfifo "$FIFO"
http_proxy=http://127.0.0.1:$PORT https_proxy=http://127.0.0.1:$PORT \
  xvfb-run -a -s "-screen 0 1600x1000x24" "$EXE" --automation "$FIFO" "${TDARG[@]}" --terrain_3d.enabled false "$@" \
  > "$OUT/app.log" 2>&1 &
APP=$!
U="testing/uidrive.sh $FIFO"
$U set autodump off > /dev/null
C=400,450

segment() {  # name, view, commands (';' separated)
  local name=$1 view=$2 cmds=$3
  $U view $view > /dev/null
  $U wait complete > /dev/null
  $U blank start > /dev/null
  IFS=';' read -ra parts <<< "$cmds"
  for c in "${parts[@]}"; do $U $c > /dev/null; done
  $U wait complete > /dev/null
  echo "## $name" >> "$OUT/results.txt"
  $U blank stop | grep -E "^(elapsed|source)" >> "$OUT/results.txt"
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
[ -n "${WARM:-}" ] && rm -rf "$TD"
exit 0
