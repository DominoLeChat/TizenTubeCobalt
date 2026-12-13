#!/bin/bash
# Compile TizenTube pour Apple TV sur ton Mac (au lieu d'attendre GitHub).
#
#   bash compiler-sur-mac.sh
#
# Mets ce script sur le SSD externe : tout est téléchargé et compilé à côté
# (environ 100 Go). La première fois, compte quelques heures de
# téléchargement, puis une nuit de compilation. Le Mac doit rester branché ;
# il ne se mettra pas en veille pendant le script.
#
# Si tu l'arrêtes (Ctrl+C) ou si une erreur survient, relance-le : il reprend
# où il en était. À la fin, lance installer-apple-tv.sh (même dossier) : il
# trouvera l'app tout seul.
set -euo pipefail

BRANCH="${TT_BRANCH:-main}"
REPO_URL="https://github.com/DominoLeChat/TizenTubeCobalt.git"
PLATFORM="tvos-arm64-device"
BUILD_TYPE="${TT_BUILD_TYPE:-qa}"
# Le Mac n'a que 8 Go de mémoire : peu de compilations en parallèle.
JOBS="${TT_JOBS:-4}"

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$HERE/tizentube-cobalt"
SRC="$ROOT/src"
OUT_REL="out/${PLATFORM}_${BUILD_TYPE}"
DEPOT_TOOLS_REF=4a978d8f1f3567d5bd729aec018bfc345a14e1cd

etape() { printf '\n\033[1;34m==> %s\033[0m\n' "$*"; }
stop() { printf '\n\033[1;31mProblème : %s\033[0m\n' "$*"; exit 1; }

etape "1/5 Vérifications"
xcodebuild -version >/dev/null 2>&1 || stop "Xcode n'est pas prêt. Lance d'abord installer-apple-tv.sh ou lancer-test-vp9.sh une fois."
xcodebuild -version | head -1
free_gb=$(( $(df -k "$HERE" | awk 'NR==2{print $4}') / 1024 / 1024 ))
echo "Espace libre ici : ${free_gb} Go"
if [ ! -d "$SRC/out" ] && [ "$free_gb" -lt 110 ]; then
  stop "il faut environ 110 Go libres sur ce disque (mets ce script sur le SSD externe)."
fi
mkdir -p "$ROOT"
cd "$ROOT"

etape "2/5 Outils Chromium (depot_tools)"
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

etape "3/5 Téléchargement des sources (long la première fois)"
SHA="$(git ls-remote "$REPO_URL" "refs/heads/$BRANCH" | cut -f1)"
[ -n "$SHA" ] || stop "branche $BRANCH introuvable."
echo "Version : $BRANCH ($SHA)"
if [ ! -f .gclient ]; then
  gclient config --name=src "$REPO_URL"
  echo "target_os = ['ios']" >> .gclient
fi
if [ "$(cat .synced_sha 2>/dev/null || true)" != "$SHA" ]; then
  caffeinate -ims gclient sync --shallow --no-history --nohooks --force --revision "src@$SHA"
  caffeinate -ims gclient runhooks
  echo "$SHA" > .synced_sha
else
  echo "Sources déjà à jour."
fi

etape "4/5 Configuration"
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

etape "5/5 Compilation (plusieurs heures la première fois ; Ctrl+C puis relance = reprise)"
LOG="$ROOT/compilation.log"
set +e
caffeinate -ims "$SRC/third_party/ninja/ninja" -C "$SRC/$OUT_REL" -j "$JOBS" cobalt 2>&1 | tee "$LOG"
rc=${PIPESTATUS[0]}
set -e
if [ "$rc" -ne 0 ]; then
  echo "----- erreurs -----"
  grep -E 'error:|FAILED:' "$LOG" | head -20 || true
  stop "la compilation a échoué. Envoie à Claude une capture des lignes ci-dessus (ou le fichier $LOG)."
fi

APP="$(find "$SRC/$OUT_REL" -maxdepth 1 -name '*.app' -type d | head -1)"
[ -n "$APP" ] || stop "app introuvable dans $SRC/$OUT_REL."
mkdir -p "$HERE/tizentube-tvos"
rm -rf "$HERE/tizentube-tvos/cobalt.app"
ditto "$APP" "$HERE/tizentube-tvos/cobalt.app"
# Extension Top Shelf (carrousel de recommandations sur l'écran d'accueil).
echo "Extension Top Shelf..."
bash "$SRC/.github/tizentube/tvos/topshelf/build_topshelf.sh" "$HERE/tizentube-tvos/cobalt.app" \
  || echo "(extension Top Shelf non compilée : l'app marchera sans le carrousel)"
# IPA non signé pour ATVLoadly / Sideloadly (qui le signent avec ton compte).
IPA_TMP="$(mktemp -d)"
mkdir -p "$IPA_TMP/Payload"
ditto "$HERE/tizentube-tvos/cobalt.app" "$IPA_TMP/Payload/$(basename "$APP")"
rm -f "$HERE/TizenTube-Cobalt-tvOS.ipa"
(cd "$IPA_TMP" && zip -qry -X "$HERE/TizenTube-Cobalt-tvOS.ipa" Payload)
rm -rf "$IPA_TMP"
echo "IPA : $HERE/TizenTube-Cobalt-tvOS.ipa"
printf "\n\033[1;32mTizenTube est compilé. Lance maintenant : bash installer-apple-tv.sh\033[0m\n"
