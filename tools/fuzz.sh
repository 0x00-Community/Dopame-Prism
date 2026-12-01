#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
src="$root/native"
build="$src/build-fuzz"
work="${FUZZ_DIR:-$build/work}"
bin="$build/editor-fuzz"
export PATH="/opt/homebrew/bin:$PATH"
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0:handle_abort=1:max_allocation_size_mb=3072:hard_rss_limit_mb=6144:malloc_context_size=20}"
export UBSAN_OPTIONS="${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}"

usage() {
  cat >&2 <<'USAGE'
usage: tools/fuzz.sh build
       tools/fuzz.sh seeds [PSD-DIR]...
       tools/fuzz.sh list
       tools/fuzz.sh run <target> [seconds]
       tools/fuzz.sh minimize <target> <crash-file>
       tools/fuzz.sh replay <target> <file>...
USAGE
  exit 2
}

build_fuzzer() {
  cmake -S "$src" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DEDITOR_SANITIZE=ON -DEDITOR_FUZZ=ON
  nice -n 10 cmake --build "$build" --target editor-fuzz --parallel "${JOBS:-4}"
}

collect_samples() {
  local ext="$1" dest="$2" limit="$3"
  { find /System/Library /Library/User\ Pictures /Library/ColorSync -name "*.$ext" -size -48k 2>/dev/null || true; } |
    head -n "$limit" | while IFS= read -r f; do cp "$f" "$dest/sys-$(basename "$f" | tr ' ' '_')"; done || true
}

[ $# -ge 1 ] || usage
cmd="$1"
shift
case "$cmd" in
  build) build_fuzzer ;;
  list) "$bin" --list ;;
  seeds)
    rm -rf "$work/seeds"
    mkdir -p "$work/seeds"
    nice -n 10 "$bin" --seeds "$work/seeds" "$src/tests/fixtures" "$@"
    if [ "$(uname -s)" = Darwin ]; then
      for ext in png jpg gif bmp tif tiff; do collect_samples "$ext" "$work/seeds/image" 25; done
      collect_samples png "$work/seeds/png" 25
      collect_samples tiff "$work/seeds/tiff" 25
      collect_samples tif "$work/seeds/tiff" 25
      collect_samples icc "$work/seeds/icc" 40
      collect_samples icm "$work/seeds/icc" 40
    fi
    cp "$work"/seeds/icc/* "$work/seeds/icc-proof/"
    cp "$work"/seeds/image/* "$work/seeds/image-stb/"
    for d in "$work"/seeds/*; do echo "$(basename "$d"): $(ls "$d" | wc -l | tr -d ' ') seeds"; done
    ;;
  run)
    [ $# -ge 1 ] || usage
    target="$1"
    seconds="${2:-600}"
    mkdir -p "$work/$target/corpus" "$work/$target/crashes"
    end=$(($(date +%s) + seconds))
    while :; do
      left=$((end - $(date +%s)))
      [ "$left" -gt 0 ] || break
      nice -n 10 "$bin" "$target" "$work/$target/corpus" --seconds "$left" --crashes "$work/$target/crashes" \
        --extra "$work/seeds/$target" ${FUZZ_ARGS:-} >>"$work/$target/log.txt" 2>&1 || true
      sleep 1
    done
    tail -n 1 "$work/$target/log.txt"
    echo "crashes: $(ls "$work/$target/crashes" | wc -l | tr -d ' ') in $work/$target/crashes"
    ;;
  minimize)
    [ $# -ge 2 ] || usage
    "$bin" "$1" --minimize "$2" "$2.min"
    ;;
  replay)
    [ $# -ge 2 ] || usage
    target="$1"
    shift
    "$bin" "$target" --run "$@"
    ;;
  *) usage ;;
esac
