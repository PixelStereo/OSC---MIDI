#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
launch=1
for arg in "$@"; do
  case "$arg" in
    --no-open|--no-run) launch=0 ;;
    --help|-h) echo "Usage: ./build.sh [--no-open | --no-run]"; exit 0 ;;
    *) echo "Option inconnue : $arg" >&2; exit 2 ;;
  esac
done
if [[ -n "${CI:-}" ]]; then launch=0; fi
step=0
build_step() {
  step=$((step + 1))
  printf '\n[%d/5] %s\n' "$step" "$1"
}
trap 'printf "\nÉchec à l’étape %d, ligne %d. Voir le message ci-dessus.\n" "$step" "$LINENO" >&2' ERR
printf '\nMidi<->Osc · %s · Release\n' "$(uname -s)"
build_step "Vérification des dépendances et du dossier de compilation"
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
build_step "Configuration CMake · $version"
cmake -S "$source_dir" -B "$build" -G Ninja "${opts[@]}" -DCMAKE_BUILD_TYPE=Release -DDRUMBRIDGE_VERSION="$version"
build_step "Compilation · ${JOBS:-4} tâches en parallèle"
cmake --build "$build" --target DrumBridge --parallel "${JOBS:-4}"
build_step "Tests de routage et d’enregistrement"
ctest --test-dir "$build" --output-on-failure
if [[ $(uname -s) == Darwin ]]; then
  build_step "Assemblage, signature et vérification de l’application"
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
  result="$output/Midi<->Osc.app"
  codesign --verify --deep --strict "$result"
else
  build_step "Préparation de l’exécutable"
  if [[ "$output" != "$build" ]]; then cp "$build/Midi-Osc" "$output/"; fi
  result="$output/Midi-Osc"
fi
printf '\nCompilation réussie · %s\n' "$result"
if [[ "$launch" == 1 ]]; then
  printf 'Ouverture de Midi<->Osc…\n'
  if [[ $(uname -s) == Darwin ]]; then
    /usr/bin/open -n "$result"
  else
    "$result" &
  fi
fi
