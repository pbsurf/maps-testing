#!/bin/sh
# Send a command to Ascend running w/ --automation <fifo> (see explore/app/src/automation.cpp) and print the
#  reply (copy of Write's scribbletest/uidrive.sh), e.g.
#   mkfifo /tmp/a; xvfb-run -a -s "-screen 0 1600x1000x24" build/Debug/ascend --automation /tmp/a &
#   uidrive.sh /tmp/a view 2.3448 48.8840 19.5
#   uidrive.sh /tmp/a wait complete
#   uidrive.sh /tmp/a screenshot /tmp/a.png
#   uidrive.sh /tmp/a quit
# reply ends w/ an empty line; see `uidrive.sh <fifo> help` for commands; UIDRIVE_TIMEOUT: secs to wait for reply
fifo=$1
shift
out="$fifo.out"
[ -p "$fifo" ] || { echo "uidrive.sh: $fifo is not a FIFO" >&2; exit 2; }
start=$(wc -c < "$out")
printf '%s\n' "$*" > "$fifo"
# wait (up to $UIDRIVE_TIMEOUT s, default 60) for reply to be complete, i.e. for empty line after start
i=0
while [ $i -lt $((${UIDRIVE_TIMEOUT:-60} * 20)) ]; do
  if tail -c +$((start + 1)) "$out" | grep -q '^$'; then
    tail -c +$((start + 1)) "$out" | sed '/^$/q'
    exit 0
  fi
  sleep 0.05
  i=$((i + 1))
done
echo "uidrive.sh: no reply" >&2
exit 1
