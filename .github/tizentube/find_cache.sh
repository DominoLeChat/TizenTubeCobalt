#!/usr/bin/env bash
# Looks for the out/ directory saved by an earlier successful build of the same
# platform and build type (artifact "tt-cache-<platform>-<build_type>-<sha>"),
# so this build only recompiles what changed since then.
#
# Outputs (GITHUB_OUTPUT): run_id, name (empty when no usable cache).
# Writes ${TT_ROOT}/changed_files.txt: files changed since the cached commit;
# build.sh marks them as new so ninja rebuilds them.
set -euo pipefail
: "${TT_ROOT:?}" "${TT_PLATFORM:?}" "${TT_BUILD_TYPE:?}" "${TT_SHA:?}" "${GH_TOKEN:?}"
REPO="${GITHUB_REPOSITORY:?}"
REPO_ID="${GITHUB_REPOSITORY_ID:?}"
PREFIX="tt-cache-${TT_PLATFORM}-${TT_BUILD_TYPE}-"

none() {
  echo "No usable build cache: $1"
  { echo "run_id="; echo "name="; } >> "${GITHUB_OUTPUT}"
  exit 0
}

# Most recent non-expired cache artifact produced by this repository (never by
# a fork's pull request).
best=""
for page in 1 2 3 4 5; do
  chunk=$(gh api "repos/${REPO}/actions/artifacts?per_page=100&page=${page}" \
    --jq ".artifacts[]
      | select(.expired == false)
      | select(.name | startswith(\"${PREFIX}\"))
      | select(.workflow_run.head_repository_id == ${REPO_ID})
      | \"\(.created_at) \(.workflow_run.id) \(.name)\"" 2>/dev/null) || none "artifact listing failed"
  best=$(printf '%s\n%s\n' "${best}" "${chunk}" | sed '/^$/d' | sort -r | head -1)
  count=$(gh api "repos/${REPO}/actions/artifacts?per_page=100&page=${page}" --jq '.artifacts | length' 2>/dev/null || echo 0)
  (( count < 100 )) && break
done
[[ -z "${best}" ]] && none "no earlier build found"

run_id=$(echo "${best}" | awk '{print $2}')
name=$(echo "${best}" | awk '{print $3}')
cached_sha="${name#"${PREFIX}"}"
echo "Found ${name} from run ${run_id}"

if [[ "${cached_sha}" != "${TT_SHA}" ]]; then
  # The compare API lists at most 3000 files; DEPS changes mean third-party
  # code moved too, which mtimes cannot capture: rebuild from scratch then.
  compare=$(gh api "repos/${REPO}/compare/${cached_sha}...${TT_SHA}" 2>/dev/null) \
    || none "cannot compare ${cached_sha} with ${TT_SHA}"
  nfiles=$(echo "${compare}" | jq '.files | length')
  if (( nfiles >= 300 )); then
    # The compare endpoint truncates the file list at 300 entries per page.
    none "too many changed files (${nfiles}+)"
  fi
  echo "${compare}" | jq -r '.files[] | .filename, (.previous_filename // empty)' \
    | sort -u > "${TT_ROOT}/changed_files.txt"
  if grep -qx 'DEPS' "${TT_ROOT}/changed_files.txt"; then
    none "DEPS changed"
  fi
  echo "Files changed since the cached build:"
  cat "${TT_ROOT}/changed_files.txt"
else
  : > "${TT_ROOT}/changed_files.txt"
fi

{ echo "run_id=${run_id}"; echo "name=${name}"; } >> "${GITHUB_OUTPUT}"
