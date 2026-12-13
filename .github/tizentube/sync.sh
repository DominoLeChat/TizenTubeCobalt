#!/usr/bin/env bash
# Fetches depot_tools and syncs the Cobalt checkout (with all DEPS) at TT_SHA.
set -euo pipefail
: "${TT_ROOT:?}" "${TT_SHA:?}" "${TT_REPO_URL:?}"

# Same pin as .github/actions/depot_tools (upstream CI).
DEPOT_TOOLS_REF=4a978d8f1f3567d5bd729aec018bfc345a14e1cd

export DEPOT_TOOLS_UPDATE=0 DEPOT_TOOLS_REPORT_BUILD=0 \
  DEPOT_TOOLS_COLLECT_METRICS=0 DEPOT_TOOLS_METRICS=0

mkdir -p "${TT_ROOT}/cobalt"
cd "${TT_ROOT}/cobalt"

if [[ ! -d depot_tools ]]; then
  git clone --quiet https://chromium.googlesource.com/chromium/tools/depot_tools.git depot_tools
  git -C depot_tools checkout --quiet "${DEPOT_TOOLS_REF}"
fi
export PATH="${PWD}/depot_tools:${PATH}"
if [[ -n "${GITHUB_PATH:-}" ]]; then
  echo "${PWD}/depot_tools" >> "${GITHUB_PATH}"
fi

# DEPOT_TOOLS_UPDATE=0 skips the bootstrap, so run it by hand (as upstream CI does).
# shellcheck disable=SC1091
source depot_tools/bootstrap_python3 && bootstrap_python3
build_telemetry opt-out || true

if [[ ! -f .gclient ]]; then
  gclient config --name=src "${TT_REPO_URL}"
  echo "target_os = ['${TT_TARGET_OS:-android}']" >> .gclient
fi
cat .gclient

gclient sync \
  --shallow \
  --no-history \
  --nohooks \
  --force \
  --revision "src@${TT_SHA}"
gclient runhooks

du -sh "${TT_ROOT}/cobalt/src" || true
df -h "${TT_ROOT}"
