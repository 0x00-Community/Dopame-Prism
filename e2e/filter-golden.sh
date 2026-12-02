#!/bin/sh
# Golden check of the filter preview (WGSL) against filter.apply (worker) at 100% zoom.
# Needs a running `acdev-next dev` with ?perf (HUD on) and its log file:
#   e2e/filter-golden.sh <dev log> <image>
set -eu
LOG=$1
IMAGE=$2
HERE=$(cd "$(dirname "$0")" && pwd)
CLI=${ACDEV_CLI:-$HERE/../../build/acdev-o22}
D="$HERE/drive.sh"
WEB=${ACDEV_WEB:-$(sed -n 's/.*"id"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "$HERE/../acde.config.jsonc" | head -1)}

click() {
  "$CLI" input "$WEB" "[{\"type\":\"move\",\"x\":$1,\"y\":$2},{\"type\":\"down\",\"x\":$1,\"y\":$2,\"button\":\"left\"},{\"type\":\"up\",\"x\":$1,\"y\":$2,\"button\":\"left\"}]" > /dev/null
  sleep 0.6
}

ref_of() {
  "$CLI" query "$1" 2> /dev/null | grep -F "\"$2\"" | grep -o 'w1\.[0-9]*' | head -1
}

menu() {
  "$CLI" act "$(ref_of .menu-title "$1")" click > /dev/null
  sleep 0.5
  shift
  for label in "$@"; do
    "$CLI" act "$(ref_of .menu-item "$label")" click > /dev/null
    sleep 0.5
  done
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
compared=0
run() {
  name=$1
  group=$2
  item=$3
  radius=$4
  start=$(grep -ac "" "$LOG")
  menu Filter "$group" "$item"
  set_radius "$radius"
  sleep 4
  "$D" keys Enter
  sleep 4
  line=$(tail -n +"$start" "$LOG" | grep -a '\[golden\]' | grep -a '"preview"' | tail -1 || true)
  max=$(printf '%s' "$line" | sed -n 's/.*"maxDiff":\([0-9]*\).*/\1/p')
  pixels=$(printf '%s' "$line" | sed -n 's/.*"pixels":\([0-9]*\).*/\1/p')
  echo "$name radius $radius: ${line#*\[golden\] }"
  if [ -z "$max" ] || [ "$max" -gt 1 ]; then fail=1; fi
  if [ -z "$pixels" ] || [ "$pixels" -eq 0 ]; then
    echo "$name radius $radius: compared 0 pixels"
    fail=1
  else
    compared=$((compared + pixels))
  fi
  "$D" keys z Meta
  sleep 2
}

run gaussian "Blur" "Gaussian Blur…" 0.8
run gaussian "Blur" "Gaussian Blur…" 1.5
run gaussian "Blur" "Gaussian Blur…" 3
run gaussian "Blur" "Gaussian Blur…" 7.5
run unsharp "Sharpen" "Unsharp Mask…" 1.2
run unsharp "Sharpen" "Unsharp Mask…" 4

if [ "$compared" -eq 0 ]; then
  echo "FAIL: compared 0 pixels"
  exit 1
fi
if [ "$fail" = 0 ]; then echo "PASS ($compared pixels)"; else echo FAIL; exit 1; fi
