#!/usr/bin/env bash
# Repeated-auth eval for the molly IR unlock. Run from the worktree root, inside
# the dev toolbox, with the user present:  ./auth/test/eval-molly.sh 20
set -u
N="${1:-20}"
BIN="${2:-auth/build/pam/biopass-helper}"
pass=0
times=()
for i in $(seq 1 "$N"); do
  start=$(date +%s.%N)
  if "$BIN" auth -u "$USER" -s eval-molly >/dev/null 2>&1; then
    pass=$((pass + 1)); verdict=OK
  else
    verdict=FAIL
  fi
  end=$(date +%s.%N)
  dt=$(echo "$end - $start" | bc)
  times+=("$dt")
  echo "run $i/$N: $verdict (${dt}s)"
done
echo "----"
echo "passed: $pass/$N"
printf '%s\n' "${times[@]}" | sort -n |
  awk '{a[NR]=$1} END {printf "min=%.2fs median=%.2fs max=%.2fs\n", a[1], a[int((NR+1)/2)], a[NR]}'
