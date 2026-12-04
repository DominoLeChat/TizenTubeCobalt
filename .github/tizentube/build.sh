#!/usr/bin/env bash
# Runs one stage of a resumable Cobalt Android build.
#
# A full build does not fit in the 6 hour limit of a GitHub-hosted runner, so
# the build is split into stages: each stage builds until its time budget is
# spent, then packs out/ so the next stage can continue where it stopped.
# Sources are re-synced at every stage and their mtimes are reset to a fixed
# old date, so ninja only rebuilds what is really missing.
#
# Writes "done=true|false" to $GITHUB_OUTPUT.
set -euo pipefail
: "${TT_ROOT:?}" "${TT_PLATFORM:?}" "${TT_BUILD_TYPE:?}" "${TT_STAGE:?}"
: "${TT_LAST_STAGE:?}" "${TT_JOB_START:?}" "${TT_JOB_BUDGET_MIN:?}"

SRC="${TT_ROOT}/cobalt/src"
OUT_REL="out/${TT_PLATFORM}_${TT_BUILD_TYPE}"
OUT="${SRC}/${OUT_REL}"
GN="${SRC}/buildtools/linux64/gn"
NINJA="${SRC}/third_party/ninja/ninja"
TARGET="cobalt/android:cobalt_apk"
DIST="${TT_ROOT}/dist"
PREV_ARCHIVE="${TT_ROOT}/prev/out.tar.zst"
NEXT_ARCHIVE="${TT_ROOT}/next/out.tar.zst"

case "${TT_PLATFORM}" in
  android-arm) ABI="armeabi-v7a" ;;
  android-arm64) ABI="arm64-v8a" ;;
  android-x86) ABI="x86" ;;
  *) echo "::error::Unsupported platform ${TT_PLATFORM}"; exit 1 ;;
esac

output() { [[ -n "${GITHUB_OUTPUT:-}" ]] && echo "$1" >> "${GITHUB_OUTPUT}"; echo "$1"; }

# --- Signing key -------------------------------------------------------------
# cobalt/android/BUILD.gn signs with ../../../../.android/debug.keystore
# (alias androiddebugkey, password android), i.e. ${TT_ROOT}/.android.
KEYSTORE="${TT_ROOT}/.android/debug.keystore"
mkdir -p "$(dirname "${KEYSTORE}")"
if [[ -n "${TT_KEYSTORE_BASE64:-}" ]]; then
  echo "${TT_KEYSTORE_BASE64}" | base64 -d > "${KEYSTORE}"
  echo "Using the signing key from the TIZENTUBE_KEYSTORE_BASE64 secret."
else
  rm -f "${KEYSTORE}"
  keytool -genkeypair -noprompt -keystore "${KEYSTORE}" -storepass android \
    -keypass android -alias androiddebugkey -keyalg RSA -keysize 2048 \
    -validity 10000 -dname "CN=Android Debug,O=Android,C=US" >/dev/null
  echo "::warning::TIZENTUBE_KEYSTORE_BASE64 is not set: the APK is signed with a throwaway key and cannot be installed over a previous build without uninstalling it first."
fi

# --- Restore the previous stage ----------------------------------------------
if [[ -f "${PREV_ARCHIVE}" ]]; then
  echo "Restoring out/ from the previous stage"
  zstd -dc "${PREV_ARCHIVE}" | tar -C "${SRC}" -xf -
  rm -f "${PREV_ARCHIVE}"
fi

# Files changed since the restored out/ was built (cross-run cache, see
# find_cache.sh). The list travels with out/ so later stages of this run still
# rebuild them.
CHANGED_LIST="${OUT}/tt_changed_files.txt"
if [[ -f "${TT_ROOT}/changed_files.txt" ]]; then
  mkdir -p "${OUT}"
  cp "${TT_ROOT}/changed_files.txt" "${CHANGED_LIST}"
fi

# Reset every source mtime to the same old date so freshly synced sources are
# never newer than restored build outputs.
echo "Resetting source timestamps"
find "${SRC}" -path "${SRC}/out" -prune -o -print0 \
  | xargs -0 -r -P "$(nproc)" -n 2000 touch -h -c -d '2000-01-01 00:00:00'

# ...except files changed since the cached build, which must look newer than
# their outputs so ninja rebuilds them.
if [[ -s "${CHANGED_LIST}" ]]; then
  echo "Marking $(wc -l < "${CHANGED_LIST}") changed file(s) as modified"
  while IFS= read -r f; do
    if [[ -e "${SRC}/${f}" ]]; then touch -h "${SRC}/${f}"; fi
  done < "${CHANGED_LIST}"
fi

# --- GN ---------------------------------------------------------------------------
# args.gn is rewritten at every stage (a restored cache may come from another
# version); when it changes, ninja re-runs gn by itself.
mkdir -p "${OUT}"
ARGS_TMP="$(mktemp)"
{
  echo "build_type = \"${TT_BUILD_TYPE}\""
  case "${TT_BUILD_TYPE}" in
    devel) echo "is_debug = false" ;;
    qa) echo "is_official_build = true"; echo "exclude_unwind_tables = false" ;;
    gold) echo "is_official_build = true"; echo "cobalt_is_release_build = true" ;;
    *) echo "::error::Unsupported build type ${TT_BUILD_TYPE}" >&2; exit 1 ;;
  esac
  # No debug info: keeps out/ (and the artifact passed between stages) small.
  echo "symbol_level = 0"
  if [[ -n "${TT_VERSION_NAME:-}" && -n "${TT_VERSION_CODE:-}" ]]; then
    echo "tizentube_version_name = \"${TT_VERSION_NAME}\""
    echo "tizentube_version_code = \"${TT_VERSION_CODE}\""
  fi
  echo "import(\"//cobalt/build/configs/${TT_PLATFORM}/args.gn\")"
} > "${ARGS_TMP}"
if ! cmp -s "${ARGS_TMP}" "${OUT}/args.gn"; then
  mv "${ARGS_TMP}" "${OUT}/args.gn"
else
  rm -f "${ARGS_TMP}"
fi
cat "${OUT}/args.gn"
if [[ ! -f "${OUT}/build.ninja" ]]; then
  (cd "${SRC}" && "${GN}" gen "${OUT_REL}")
fi

# --- Build -----------------------------------------------------------------------
now=$(date +%s)
elapsed_min=$(( (now - TT_JOB_START) / 60 ))
# Keep ~35 minutes to pack and upload out/ for the next stage.
budget_min=$(( TT_JOB_BUDGET_MIN - elapsed_min - 35 ))
if (( budget_min < 20 )); then budget_min=20; fi
echo "Stage ${TT_STAGE}: building for at most ${budget_min} minutes"

set +e
timeout --signal=INT --kill-after=300 "${budget_min}m" \
  "${NINJA}" -C "${OUT}" -j "$(( $(nproc) + 1 ))" "${TARGET}"
rc=$?
set -e

if (( rc == 0 )); then
  mkdir -p "${DIST}"
  cp "${OUT}/apks/Cobalt.apk" "${DIST}/TizenTubeCobalt-${ABI}.apk"
  ls -la "${DIST}"
  if [[ "${TT_SAVE_CACHE:-false}" == "true" ]]; then
    # Saved as an artifact so the next build only recompiles what changed.
    echo "Packing out/ as a cache for future builds"
    rm -f "${CHANGED_LIST}"
    mkdir -p "${TT_ROOT}/cache"
    tar -C "${SRC}" -cf - "${OUT_REL}" | zstd -q -T0 -3 -o "${TT_ROOT}/cache/out.tar.zst"
    ls -la "${TT_ROOT}/cache"
  fi
  output "done=true"
  exit 0
fi

if (( rc != 124 )); then
  echo "::error::Build failed (exit code ${rc})"
  exit "${rc}"
fi

if [[ "${TT_LAST_STAGE}" == "true" ]]; then
  echo "::error::Build did not finish within the last stage"
  exit 1
fi

echo "Time budget reached; packing out/ for the next stage"
"${NINJA}" -C "${OUT}" -t recompact || true
mkdir -p "$(dirname "${NEXT_ARCHIVE}")"
tar -C "${SRC}" -cf - "${OUT_REL}" | zstd -q -T0 -3 -o "${NEXT_ARCHIVE}"
ls -la "${NEXT_ARCHIVE}"
output "done=false"
