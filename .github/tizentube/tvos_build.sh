#!/usr/bin/env bash
# Runs one stage of a resumable TizenTube Cobalt tvOS build on a GitHub-hosted
# macOS runner (same scheme as build.sh for Android: each stage builds until
# its time budget is spent, then packs out/ for the next stage).
#
# The app is built unsigned (ios_enable_code_signing = false): a free Apple
# account can only sign on the user's own Mac, see
# .github/tizentube/tvos/installer-apple-tv.sh.
#
# Writes "done=true|false" to $GITHUB_OUTPUT.
set -euo pipefail
: "${TT_ROOT:?}" "${TT_PLATFORM:?}" "${TT_BUILD_TYPE:?}" "${TT_STAGE:?}"
: "${TT_LAST_STAGE:?}" "${TT_JOB_START:?}" "${TT_JOB_BUDGET_MIN:?}"

SRC="${TT_ROOT}/cobalt/src"
OUT_REL="out/${TT_PLATFORM}_${TT_BUILD_TYPE}"
OUT="${SRC}/${OUT_REL}"
GN="${SRC}/buildtools/mac/gn"
NINJA="${SRC}/third_party/ninja/ninja"
TARGET="cobalt"
DIST="${TT_ROOT}/dist"
PREV_ARCHIVE="${TT_ROOT}/prev/out.tar.zst"
NEXT_ARCHIVE="${TT_ROOT}/next/out.tar.zst"
NCPU="$(sysctl -n hw.ncpu)"

output() { [[ -n "${GITHUB_OUTPUT:-}" ]] && echo "$1" >> "${GITHUB_OUTPUT}"; echo "$1"; }

# --- Restore the previous stage ----------------------------------------------
if [[ -f "${PREV_ARCHIVE}" ]]; then
  echo "Restoring out/ from the previous stage"
  zstd -dc "${PREV_ARCHIVE}" | tar -C "${SRC}" -xf -
  rm -f "${PREV_ARCHIVE}"
fi

CHANGED_LIST="${OUT}/tt_changed_files.txt"
if [[ -f "${TT_ROOT}/changed_files.txt" ]]; then
  mkdir -p "${OUT}"
  cp "${TT_ROOT}/changed_files.txt" "${CHANGED_LIST}"
fi

# Same old mtime for every synced source, so restored outputs look up to date.
echo "Resetting source timestamps"
find "${SRC}" -path "${SRC}/out" -prune -o -exec touch -h -t 200001010000 {} +
if [[ -s "${CHANGED_LIST}" ]]; then
  echo "Marking $(wc -l < "${CHANGED_LIST}") changed file(s) as modified"
  while IFS= read -r f; do
    if [[ -e "${SRC}/${f}" ]]; then touch -h "${SRC}/${f}"; fi
  done < "${CHANGED_LIST}"
fi

# --- GN ---------------------------------------------------------------------------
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
  # Signed later on the user's Mac with their own (free) Apple account.
  echo "ios_enable_code_signing = false"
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
budget_min=$(( TT_JOB_BUDGET_MIN - elapsed_min - 35 ))
if (( budget_min < 20 )); then budget_min=20; fi
echo "Stage ${TT_STAGE}: building for at most ${budget_min} minutes on ${NCPU} CPUs"

set +e
gtimeout --signal=INT --kill-after=300 "${budget_min}m" \
  "${NINJA}" -C "${OUT}" -j "$(( NCPU + 1 ))" "${TARGET}"
rc=$?
set -e

if (( rc == 0 )); then
  mkdir -p "${DIST}"
  app="$(find "${OUT}" -maxdepth 1 -name '*.app' -type d | head -1)"
  [[ -n "${app}" ]] || { echo "::error::No .app in ${OUT}"; ls "${OUT}"; exit 1; }
  echo "Built ${app}"
  # Top Shelf extension (launcher recommendations). Optional: the app works
  # without it, so a failure here only costs the carousel.
  bash "${SRC}/.github/tizentube/tvos/topshelf/build_topshelf.sh" "${app}" \
    || echo "::warning::Top Shelf extension not built; the app ships without it"
  (cd "$(dirname "${app}")" && ditto -c -k --keepParent "$(basename "${app}")" \
    "${DIST}/TizenTube-tvOS-unsigned.zip")
  # Unsigned .ipa for sideloading tools (ATVLoadly, Sideloadly...), which
  # re-sign it with the user's own Apple account.
  rm -rf "${DIST}/ipa" && mkdir -p "${DIST}/ipa/Payload"
  ditto "${app}" "${DIST}/ipa/Payload/$(basename "${app}")"
  (cd "${DIST}/ipa" && zip -qry -X "${DIST}/TizenTube-Cobalt-tvOS.ipa" Payload)
  rm -rf "${DIST}/ipa"
  ls -la "${DIST}"
  if [[ "${TT_SAVE_CACHE:-false}" == "true" ]]; then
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
