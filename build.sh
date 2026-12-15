#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
build="${BUILD_DIR:-build/release}"
output="$build"
source_dir="$PWD"
# CMake rejects angle brackets in file(CONFIGURE OUTPUT). Keep both paths
# passed to the generators free of them, even after renaming the checkout.
if [[ "$PWD/$build" == *'<'* || "$PWD/$build" == *'>'* ]]; then
  cache="${XDG_CACHE_HOME:-$HOME/.cache}"
  if [[ $(uname -s) == Darwin ]]; then cache="$HOME/Library/Caches"; fi
  key=$(printf '%s\0%s' "$PWD" "$output" | cksum | cut -d' ' -f1)
  base="$cache/Midi-Osc/$key"
  mkdir -p "$base"
  source_dir="$base/source"
  if [[ ! -L "$source_dir" ]]; then ln -s "$PWD" "$source_dir"; fi
  [[ "$source_dir" -ef "$PWD" ]] || { echo "Cache conflict: $base" >&2; exit 1; }
  build="$base/build"
  mkdir -p "$output"
fi
version="${RELEASE_TAG:-$(cat VERSION)}"
version="${version#v}"
if [[ ! -f third_party/pxs-qt/third_party/pxs-core/third_party/rtmidi/RtMidi.h ]]; then
  git submodule update --init --recursive
fi
opts=()
if [[ $(uname -s) == Darwin ]]; then
  mkdir -p "$build"
  opts+=("-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=$(cd "$build" && pwd)/test-bin")
fi
cmake -S "$source_dir" -B "$build" -G Ninja "${opts[@]}" -DCMAKE_BUILD_TYPE=Release -DDRUMBRIDGE_VERSION="$version"
cmake --build "$build" --target DrumBridge --parallel "${JOBS:-4}"
ctest --test-dir "$build" --output-on-failure
if [[ $(uname -s) == Darwin ]]; then
  # Deploy a fresh copy. macdeployqt rewrites plugin lookup and would
  # otherwise hide the Qt offscreen plugin on the next CTest run.
  stage=$(mktemp -d "$build/deploy.XXXXXXXX")
  trap 'rm -rf -- "$stage"' EXIT
  app="$stage/Midi-Osc.app"
  ditto "$build/test-bin/Midi-Osc.app" "$app"
  plugins="$(qmake -query QT_INSTALL_PLUGINS)"
  mkdir -p "$app/Contents/PlugIns/platforms"
  cocoa="$app/Contents/PlugIns/platforms/libqcocoa.dylib"
  cp "$plugins/platforms/libqcocoa.dylib" "$cocoa"
  macdeployqt "$app" -no-plugins -executable="$cocoa" -always-overwrite
  plutil -replace CFBundleName -string 'Midi<->Osc' "$app/Contents/Info.plist"
  plutil -replace CFBundleDisplayName -string 'Midi<->Osc' "$app/Contents/Info.plist"
  codesign --force --deep --sign - "$app"
  codesign --verify --deep --strict "$app"
  ditto "$app" "$output/Midi<->Osc.app"
  echo "$output/Midi<->Osc.app"
else
  if [[ "$output" != "$build" ]]; then cp "$build/Midi-Osc" "$output/"; fi
  echo "$output/Midi-Osc"
fi
