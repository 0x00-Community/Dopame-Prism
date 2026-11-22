#!/bin/sh
# Golden check of the filter preview (WGSL) against filter.apply (worker) at 100% zoom.
# Needs a running `acdev dev` with ?perf (HUD on) and its log file:
#   e2e/filter-golden.sh <dev log> <image>
set -eu
LOG=$1
IMAGE=$2
CLI=/Users/guzhengcheng/work_space/dopame/build/acdev-os
HERE=$(cd "$(dirname "$0")" && pwd)
D="$HERE/drive.sh"
WEB=dopame-ps

click() {
  "$CLI" input "$WEB" "[{\"type\":\"move\",\"x\":$1,\"y\":$2},{\"type\":\"down\",\"x\":$1,\"y\":$2,\"button\":\"left\"},{\"type\":\"up\",\"x\":$1,\"y\":$2,\"button\":\"left\"}]" > /dev/null
  sleep 0.6
}

open_filter() {
  click 286 14
  "$CLI" input "$WEB" "[{\"type\":\"move\",\"x\":300,\"y\":$1}]" > /dev/null
  sleep 0.6
  "$CLI" input "$WEB" "[{\"type\":\"move\",\"x\":480,\"y\":$1}]" > /dev/null
  click 554 "$1"
}

set_radius() {
  field=$("$CLI" query input 2> /dev/null | grep 'Radius' | grep -o 'w1\.[0-9]*')
  "$CLI" act "$field" settext "$1" > /dev/null
}

"$CLI" choose open "$IMAGE" > /dev/null
"$D" keys o Meta
sleep 8
"$D" keys 1 Meta
sleep 3

fail=0
run() {
  name=$1
  menu_y=$2
  radius=$3
  start=$(grep -ac "" "$LOG")
  open_filter "$menu_y"
  set_radius "$radius"
  sleep 4
  "$D" keys Enter
  sleep 4
  line=$(tail -n +"$start" "$LOG" | grep -a '\[golden\]' | grep -a '"preview"' | tail -1 || true)
  max=$(printf '%s' "$line" | sed -n 's/.*"maxDiff":\([0-9]*\).*/\1/p')
  echo "$name radius $radius: ${line#*\[golden\] }"
  if [ -z "$max" ] || [ "$max" -gt 1 ]; then fail=1; fi
  "$D" keys z Meta
  sleep 2
}

run gaussian 44 0.8
run gaussian 44 1.5
run gaussian 44 3
run gaussian 44 7.5
run unsharp 68 1.2
run unsharp 68 4

if [ "$fail" = 0 ]; then echo PASS; else echo FAIL; exit 1; fi
