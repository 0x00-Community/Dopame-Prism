#!/bin/sh
# Idle memory of the editor on a given runtime binary:
#   tools/measure-idle-memory.sh <runtime-binary> <label> [idle-seconds]
# Starts acdev-next dev, creates a 1920x1080 document, draws one stroke, idles, then records
# footprint and the vmmap summary of the runtime process into docs/measurements/memory-<label>.txt.
# Everything is written outside the project while acdev-next dev runs (a write inside it would rebuild and
# reload the app, dropping the document), and copied in after the session stops.
set -eu
BIN=$1
LABEL=$2
IDLE=${3:-35}
HERE=$(cd "$(dirname "$0")/.." && pwd)
CLI=/Users/guzhengcheng/work_space/dopame/build/acdev-o22
BUN=/Users/guzhengcheng/work_space/dopame/build/tools/bun/node_modules/.bin/bun
DEST="$HERE/docs/measurements"
OUT=$(mktemp -d)
mkdir -p "$DEST"
cd "$HERE"
"$CLI" stop > /dev/null 2>&1 || true
ACDEV_RUNTIME="$BIN" "$CLI" dev > "$OUT/dev-$LABEL.log" 2>&1 &
for _ in $(seq 1 90); do
  if "$CLI" inspect 2>/dev/null | grep -q 'New file'; then break; fi
  sleep 1
done
sleep 2
ref() { "$CLI" inspect 2>/dev/null | grep "$1" | grep -o 'w1\.[0-9]*' | head -1; }
"$CLI" act "$(ref 'New file')" click > /dev/null
sleep 1
"$CLI" input dopame-prism '[{"type":"keydown","key":"Enter"},{"type":"keyup","key":"Enter"}]' > /dev/null
sleep 3
"$BUN" e2e/stroke.ts sine 250 330 600 220 90 | "$CLI" input dopame-prism - > /dev/null
sleep "$IDLE"
PID=$(pgrep -f "$(basename "$BIN") app dopame-prism" | head -1)
{
  echo "label $LABEL"
  echo "binary $BIN sha256 $(shasum -a 256 "$BIN" | cut -c1-16)"
  echo "date $(date '+%Y-%m-%d %H:%M:%S') loadavg $(sysctl -n vm.loadavg)"
  echo "pid $PID idle ${IDLE}s after one stroke on a 1920x1080 document"
  footprint --swapped "$PID" 2>/dev/null | head -40
  vmmap --summary "$PID" 2>/dev/null | grep -E 'owned unmapped \(graphics\)|^IOSurface|^MALLOC_SMALL |Memory Tag 255 |Physical footprint'
} > "$OUT/memory-$LABEL.txt"
"$CLI" shot dopame-prism -o "$OUT/memory-$LABEL.png" > /dev/null
"$CLI" stop > /dev/null 2>&1 || true
cp "$OUT/memory-$LABEL.txt" "$OUT/memory-$LABEL.png" "$DEST/"
grep -c 'rebuilt (' "$OUT/dev-$LABEL.log" | sed 's/^/rebuilds during the run: /' >> "$DEST/memory-$LABEL.txt"
cat "$DEST/memory-$LABEL.txt"
rm -rf "$OUT"
