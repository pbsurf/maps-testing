#!/bin/bash
# usage: stalldump.sh <app pid> <out file> [tileserver port] - state of a stalled app (replay.sh calls this when
#  `wait complete` takes too long): all thread backtraces and UrlClient state (active/queued requests) via gdb,
#  app TCP sockets w/ queue sizes, tile server stats (cumulative for current segment)
PID=$1; OUT=$2; TPORT=${3:-}
{
  echo "### $(date +%T.%N) stall dump for pid $PID"
  echo "### sockets (ss -tnpi)"
  ss -tnpi 2>/dev/null | grep -A1 "pid=$PID," | grep -v '^--'
  if [ -n "$TPORT" ]; then
    echo "### tile server stats"
    curl -s --noproxy '*' --max-time 2 "http://127.0.0.1:$TPORT/_stats"
  fi
  echo "### gdb"
  # UrlClient requests (stalldump.py), then backtraces
  timeout 60 gdb -p "$PID" -batch -nx \
    -ex "set pagination off" -ex "set language c++" -ex "source $(dirname "$0")/stalldump.py" \
    -ex "thread apply all bt" 2>&1
} > "$OUT" 2>&1
