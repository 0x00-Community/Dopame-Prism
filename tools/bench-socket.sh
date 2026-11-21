#!/bin/sh
# Times layer.read frames sent straight to the backend's unix socket (bypassing the runtime's fetch forwarding):
#   tools/bench-socket.sh <socket> <document_id> <layer_id> [count] [lanes] [side]
# Prints the median, min and max per-request time in ms and the aggregate MB/s.
set -eu
SOCK=$1
DOC=$2
LAYER=$3
COUNT=${4:-30}
LANES=${5:-1}
SIDE=${6:-1024}
TMP=$(mktemp -d)
python3 -I -c "
import json, struct, sys
j = json.dumps({'protocol_version': '1.0', 'request_id': 'c', 'method': 'layer.read', 'trace_id': 't',
                'payload': {'document_id': sys.argv[1], 'layer_id': sys.argv[2], 'rect': {'x': 0, 'y': 0, 'w': int(sys.argv[3]), 'h': int(sys.argv[3])}}}).encode()
open(sys.argv[4], 'wb').write(struct.pack('<I', len(j)) + j)
" "$DOC" "$LAYER" "$SIDE" "$TMP/req.bin"
one() {
  curl -s --unix-socket "$SOCK" -X POST --data-binary @"$TMP/req.bin" http://localhost/rpc -o /dev/null -w '%{time_total} %{size_download}\n'
}
START=$(python3 -c 'import time; print(time.time())')
for lane in $(seq 1 "$LANES"); do
  ( for _ in $(seq 1 "$COUNT"); do one; done > "$TMP/lane$lane.txt" ) &
done
wait
END=$(python3 -c 'import time; print(time.time())')
cat "$TMP"/lane*.txt | python3 -I -c "
import sys, statistics
rows = [l.split() for l in sys.stdin if l.strip()]
ms = [float(r[0]) * 1000 for r in rows]
size = int(rows[0][1])
wall = float(sys.argv[1]) - float(sys.argv[2])
print(f'requests {len(ms)} lanes {sys.argv[3]} bytes/request {size}')
print(f'per request ms: median {statistics.median(ms):.2f} min {min(ms):.2f} max {max(ms):.2f}')
print(f'aggregate {size * len(ms) / wall / 1e6:.0f} MB/s over {wall * 1000:.0f} ms')
" "$END" "$START" "$LANES"
rm -rf "$TMP"
