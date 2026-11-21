#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
src="$root/native"
build="$src/build"
build_type="${BUILD_TYPE:-Release}"

case "$(uname -s)" in
  Darwin) os=darwin ;;
  Linux) os=linux ;;
  *) os="$(uname -s | tr '[:upper:]' '[:lower:]')" ;;
esac
case "$(uname -m)" in
  arm64 | aarch64) arch=arm64 ;;
  x86_64 | amd64) arch=x64 ;;
  *) arch="$(uname -m)" ;;
esac

export PATH="/opt/homebrew/bin:$PATH"
jobs="$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)"

cmake -S "$src" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE="$build_type"
cmake --build "$build" --parallel "$jobs"
ctest --test-dir "$build" --output-on-failure --timeout 300

dest="$root/public/bin/$os-$arch"
mkdir -p "$dest"
cp "$build/editor-worker" "$dest/editor-worker.tmp"
chmod 755 "$dest/editor-worker.tmp"
mv -f "$dest/editor-worker.tmp" "$dest/editor-worker"
echo "editor-worker -> $dest/editor-worker"
