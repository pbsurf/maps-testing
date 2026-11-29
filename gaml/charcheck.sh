#!/bin/bash
# Characters added and removed in yaml.cpp vs. git revision REV of tangram-es (default HEAD), from a per-character
#  diff of non-whitespace characters (so re-indenting or re-wrapping lines doesn't count)
# usage (from explore root): testing/gaml/charcheck.sh [REV]
rev=${1:-HEAD}
f=core/deps/gaml/src/yaml.cpp
git -C tangram-es diff --word-diff=porcelain --word-diff-regex='[^[:space:]]' -w $rev -- $f | \
  awk '/^\+\+\+|^---/ {next} /^\+/ {a += length($0)-1} /^-/ {r += length($0)-1}
       END {printf "chars added %d, removed %d\n", a, r}'
