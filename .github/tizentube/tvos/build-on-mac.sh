#!/bin/bash
# Builds TizenTube for Apple TV on your Mac (instead of waiting for GitHub).
#
#   bash build-on-mac.sh
#
# Put this script on an external SSD: everything is downloaded and built next
# to it (about 100 GB). The first time, expect a few hours of downloading, then
# a night of compiling. Keep the Mac plugged in; it won't go to sleep while the
# script runs.
#
# If you stop it (Ctrl+C) or an error occurs, run it again: it picks up where
# it left off. When it's done, run install-apple-tv.sh (same folder): it finds
# the app by itself.
set -euo pipefail

BRANCH="${TT_BRANCH:-main}"
REPO_URL="https://github.com/DominoLeChat/TizenTubeCobalt.git"
PLATFORM="tvos-arm64-device"
BUILD_TYPE="${TT_BUILD_TYPE:-qa}"
# The Mac has only 8 GB of memory: few compile jobs in parallel.
JOBS="${TT_JOBS:-4}"

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$HERE/tizentube-cobalt"
SRC="$ROOT/src"
OUT_REL="out/${PLATFORM}_${BUILD_TYPE}"
DEPOT_TOOLS_REF=4a978d8f1f3567d5bd729aec018bfc345a14e1cd

step() { printf '\n\033[1;34m==> %s\033[0m\n' "$*"; }
stop() { printf '\n\033[1;31mProblem: %s\033[0m\n' "$*"; exit 1; }

step "1/5 Checks"
xcodebuild -version >/dev/null 2>&1 || stop "Xcode is not ready. Run install-apple-tv.sh once first."
xcodebuild -version | head -1
free_gb=$(( $(df -k "$HERE" | awk 'NR==2{print $4}') / 1024 / 1024 ))
echo "Free space here: ${free_gb} GB"
if [ ! -d "$SRC/out" ] && [ "$free_gb" -lt 110 ]; then
  stop "about 110 GB of free space is needed on this disk (put this script on an external SSD)."
fi
mkdir -p "$ROOT"
cd "$ROOT"

step "2/5 Chromium tools (depot_tools)"
export DEPOT_TOOLS_UPDATE=0 DEPOT_TOOLS_REPORT_BUILD=0 \
  DEPOT_TOOLS_COLLECT_METRICS=0 DEPOT_TOOLS_METRICS=0
if [ ! -d depot_tools ]; then
  git clone --quiet https://chromium.googlesource.com/chromium/tools/depot_tools.git depot_tools
  git -C depot_tools checkout --quiet "$DEPOT_TOOLS_REF"
fi
export PATH="$ROOT/depot_tools:$PATH"
# shellcheck disable=SC1091
source depot_tools/bootstrap_python3 && bootstrap_python3
build_telemetry opt-out >/dev/null 2>&1 || true

step "3/5 Downloading the sources (long the first time)"
SHA="$(git ls-remote "$REPO_URL" "refs/heads/$BRANCH" | cut -f1)"
[ -n "$SHA" ] || stop "branch $BRANCH not found."
echo "Version: $BRANCH ($SHA)"
if [ ! -f .gclient ]; then
  gclient config --name=src "$REPO_URL"
  echo "target_os = ['ios']" >> .gclient
fi
if [ "$(cat .synced_sha 2>/dev/null || true)" != "$SHA" ]; then
  caffeinate -ims gclient sync --shallow --no-history --nohooks --force --revision "src@$SHA"
  caffeinate -ims gclient runhooks
  echo "$SHA" > .synced_sha
else
  echo "Sources already up to date."
fi

step "4/5 Configuration"
mkdir -p "$SRC/$OUT_REL"
ARGS_TMP="$(mktemp)"
{
  echo "build_type = \"$BUILD_TYPE\""
  case "$BUILD_TYPE" in
    devel) echo "is_debug = false" ;;
    qa) echo "is_official_build = true"; echo "exclude_unwind_tables = false" ;;
    gold) echo "is_official_build = true"; echo "cobalt_is_release_build = true" ;;
  esac
  echo "symbol_level = 0"
  echo "enable_stripping = false"
  # Free Apple accounts cannot get the extended virtual addressing entitlement:
  # keep V8 and Oilpan away from multi-GB address space cages.
  echo "v8_enable_pointer_compression = false"
  echo "v8_enable_sandbox = false"
  echo "cppgc_enable_caged_heap = false"
  # The jitless Wasm interpreter (DrumBrake) needs pointer compression.
  echo "v8_enable_webassembly = false"
  echo "v8_enable_drumbrake = false"
  echo "ios_enable_code_signing = false"
  echo "import(\"//cobalt/build/configs/$PLATFORM/args.gn\")"
} > "$ARGS_TMP"
if ! cmp -s "$ARGS_TMP" "$SRC/$OUT_REL/args.gn"; then
  mv "$ARGS_TMP" "$SRC/$OUT_REL/args.gn"
else
  rm -f "$ARGS_TMP"
fi
(cd "$SRC" && buildtools/mac/gn gen "$OUT_REL")

step "5/5 Building (several hours the first time; Ctrl+C then run again = resume)"
LOG="$ROOT/build.log"
set +e
caffeinate -ims "$SRC/third_party/ninja/ninja" -C "$SRC/$OUT_REL" -j "$JOBS" cobalt 2>&1 | tee "$LOG"
rc=${PIPESTATUS[0]}
set -e
if [ "$rc" -ne 0 ]; then
  echo "----- errors -----"
  grep -E 'error:|FAILED:' "$LOG" | head -20 || true
  stop "the build failed. Send a screenshot of the lines above (or the file $LOG) to Claude."
fi

APP="$(find "$SRC/$OUT_REL" -maxdepth 1 -name '*.app' -type d | head -1)"
[ -n "$APP" ] || stop "app not found in $SRC/$OUT_REL."
mkdir -p "$HERE/tizentube-tvos"
rm -rf "$HERE/tizentube-tvos/cobalt.app"
ditto "$APP" "$HERE/tizentube-tvos/cobalt.app"
# Unsigned IPA for ATVLoadly / Sideloadly (which sign it with your account).
IPA_TMP="$(mktemp -d)"
mkdir -p "$IPA_TMP/Payload"
ditto "$HERE/tizentube-tvos/cobalt.app" "$IPA_TMP/Payload/$(basename "$APP")"
rm -f "$HERE/TizenTube-Cobalt-tvOS.ipa"
(cd "$IPA_TMP" && zip -qry -X "$HERE/TizenTube-Cobalt-tvOS.ipa" Payload)
rm -rf "$IPA_TMP"
echo "IPA: $HERE/TizenTube-Cobalt-tvOS.ipa"
printf "\n\033[1;32mTizenTube is built. Now run: bash install-apple-tv.sh\033[0m\n"
