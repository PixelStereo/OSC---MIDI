#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
build="${BUILD_DIR:-build/release}"
version="${RELEASE_TAG:-$(cat VERSION)}"
version="${version#v}"
if [[ ! -f third_party/pxs-qt/third_party/pxs-core/third_party/rtmidi/RtMidi.h ]]; then
  git submodule update --init --recursive
fi
cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DDRUMBRIDGE_VERSION="$version"
cmake --build "$build" --target DrumBridge --parallel "${JOBS:-4}"
ctest --test-dir "$build" --output-on-failure
if [[ $(uname -s) == Darwin ]]; then
  app="$build/Midi-Osc.app"
  plugins="$(qmake -query QT_INSTALL_PLUGINS)"
  mkdir -p "$app/Contents/PlugIns/platforms"
  cocoa="$app/Contents/PlugIns/platforms/libqcocoa.dylib"
  cp "$plugins/platforms/libqcocoa.dylib" "$cocoa"
  macdeployqt "$app" -no-plugins -executable="$cocoa" -always-overwrite
  plutil -replace CFBundleName -string 'Midi<->Osc' "$app/Contents/Info.plist"
  plutil -replace CFBundleDisplayName -string 'Midi<->Osc' "$app/Contents/Info.plist"
  codesign --force --deep --sign - "$app"
  codesign --verify --deep --strict "$app"
  ditto "$app" "$build/Midi<->Osc.app"
  echo "$build/Midi<->Osc.app"
else
  echo "$build/Midi-Osc"
fi
