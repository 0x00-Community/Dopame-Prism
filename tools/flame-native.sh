#!/bin/sh
# Native flame graph of a running process with macOS `sample`, tools/sample-folded.ts and inferno-flamegraph.
#   tools/flame-native.sh <pid> <seconds> <out-prefix> [thread-filter-regex]
# Writes <out-prefix>.sample.txt, .folded, .svg (and .png when Chrome is present).
set -eu
PID=$1
SECONDS_=$2
OUT=$3
FILTER=${4:-}
BIN=${CARGO_BIN:-$(cd "$(dirname "$0")/../.." && pwd)/build/tools/cargo/bin}
sample "$PID" "$SECONDS_" 1 -mayDie -file "$OUT.sample.txt" > /dev/null
bun "$(dirname "$0")/sample-folded.ts" "$OUT.sample.txt" "$OUT.all.folded" > /dev/null
if [ -n "$FILTER" ]; then grep -E "$FILTER" "$OUT.all.folded" > "$OUT.folded" || true; else cp "$OUT.all.folded" "$OUT.folded"; fi
"$BIN/inferno-flamegraph" --title "$(basename "$OUT") pid $PID ${SECONDS_}s ${FILTER}" --width 1600 < "$OUT.folded" > "$OUT.svg"
CHROME="/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"
if [ -x "$CHROME" ]; then
  "$CHROME" --headless=new --disable-gpu --hide-scrollbars --window-size=1600,1100 --screenshot="$OUT.png" "file://$OUT.svg" > /dev/null 2>&1 || true
fi
echo "$OUT.svg"
