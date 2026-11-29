#!/bin/bash
# Parses real YAML files w/ the current yaml.cpp and w/ yaml.cpp from git revision REV of tangram-es (default HEAD),
#  and compares the output: the re-written YAML (standalone main() in yaml.cpp) or the parse error message
# usage (from explore root): testing/gaml/realcheck.sh [REV [DIR...]]   default DIRs: assets ../styles (~/maps/styles)
# - prints a short diff for each file that differs, then counts (incl. files that fail to parse w/ current yaml.cpp)
rev=${1:-HEAD}
shift
dirs=("$@")
[ ${#dirs[@]} -eq 0 ] && dirs=(assets ../styles)
B=build/Gaml
mkdir -p $B/ref
git -C tangram-es show $rev:core/deps/gaml/src/yaml.cpp > $B/ref/yaml.cpp || exit 1
git -C tangram-es show $rev:core/deps/gaml/src/yaml.h > $B/ref/yaml.h || exit 1
g++ -std=c++14 -O1 -w -o $B/gamlmain-ref $B/ref/yaml.cpp || exit 1
g++ -std=c++14 -O1 -w -o $B/gamlmain tangram-es/core/deps/gaml/src/yaml.cpp || exit 1
n=0; ndiff=0; nerr=0
while read -r f; do
  n=$((n+1))
  out=$($B/gamlmain "$f" 2>&1)
  ref=$($B/gamlmain-ref "$f" 2>&1)
  echo "$out" | grep -q "YAML parse error" && nerr=$((nerr+1))
  if [ "$out" != "$ref" ]; then
    ndiff=$((ndiff+1))
    echo "DIFF $f"
    diff <(echo "$ref") <(echo "$out") | head -6
  fi
done < <(find "${dirs[@]}" -name "*.yaml" 2>/dev/null | sort)
echo "$ndiff of $n files differ from $rev; $nerr fail to parse"
