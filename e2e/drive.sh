#!/bin/sh
# Drives the running editor (acdev-next dev) with keyboard and pointer input only:
#   e2e/drive.sh newdoc | closeall | stroke <shape> [x y w h steps] | keys <key> [mods...] | tool <letter> | shot <file>
set -eu
HERE=$(cd "$(dirname "$0")/.." && pwd)
CLI=${ACDEV_CLI:-$HERE/../build/acdev-o22}
BUN=${BUN:-$HERE/../build/tools/bun/node_modules/.bin/bun}
WEB=${ACDEV_WEB:-$(sed -n 's/.*"id"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "$HERE/acde.config.jsonc" | head -1)}

press() {
  key=$1
  shift
  down=""
  up=""
  for mod in "$@"; do
    down="$down{\"type\":\"keydown\",\"key\":\"$mod\"},"
    up=",{\"type\":\"keyup\",\"key\":\"$mod\"}$up"
  done
  "$CLI" input "$WEB" "[$down{\"type\":\"keydown\",\"key\":\"$key\"},{\"type\":\"keyup\",\"key\":\"$key\"}$up]" > /dev/null
}

case "$1" in
  newdoc)
    press n Meta
    sleep 0.8
    press Enter
    sleep 2
    ;;
  closeall)
    for _ in 1 2 3 4 5; do press w Meta; sleep 0.2; done
    ;;
  stroke)
    shift
    "$BUN" "$HERE/e2e/stroke.ts" "$@" | "$CLI" input "$WEB" - > /dev/null
    sleep 0.8
    ;;
  keys)
    shift
    press "$@"
    sleep 0.4
    ;;
  tool)
    press "$2"
    sleep 0.2
    ;;
  shot)
    "$CLI" shot "$WEB" -o "$2" > /dev/null
    ;;
esac
