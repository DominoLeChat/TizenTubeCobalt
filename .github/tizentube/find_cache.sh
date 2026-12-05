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

# Most recent non-expired artifact produced by this repository (never by a
# fork's pull request): preferably a finished build's cache, otherwise the
# out/ dir saved between stages by a run that did not finish (cancelled or
# failed), so its progress is not lost.
STAGE_PREFIX="tt-out-${TT_PLATFORM}-"
list_artifacts() {
  local prefix="$1" page chunk count all=""
  for page in 1 2 3 4 5; do
    chunk=$(gh api "repos/${REPO}/actions/artifacts?per_page=100&page=${page}" \
      --jq ".artifacts[]
        | select(.expired == false)
        | select(.name | startswith(\"${prefix}\"))
        | select(.workflow_run.head_repository_id == ${REPO_ID})
        | \"\(.created_at) \(.workflow_run.id) \(.workflow_run.head_sha) \(.name)\"") || return 1
    all=$(printf '%s\n%s\n' "${all}" "${chunk}")
    count=$(gh api "repos/${REPO}/actions/artifacts?per_page=100&page=${page}" --jq '.artifacts | length') || return 1
    (( count < 100 )) && break
  done
  printf '%s\n' "${all}" | sed '/^$/d' | sort -r | head -1
}

best=$(list_artifacts "${PREFIX}") || none "artifact listing failed"
if [[ -z "${best}" ]]; then
  best=$(list_artifacts "${STAGE_PREFIX}") || none "artifact listing failed"
fi
[[ -z "${best}" ]] && none "no earlier build found"

run_id=$(echo "${best}" | awk '{print $2}')
cached_sha=$(echo "${best}" | awk '{print $3}')
name=$(echo "${best}" | awk '{print $4}')
echo "Found ${name} from run ${run_id} (commit ${cached_sha})"

if [[ "${cached_sha}" != "${TT_SHA}" ]]; then
  # The cached build may come from another branch. A three-dot compare only
  # lists the changes on its head side since the merge base, so compare both
  # ways: every file that differs between the two commits is then listed,
  # including files only the other branch added or modified (otherwise their
  # stale objects would be linked in, or ninja would look for missing files).
  # The compare API lists at most 300 files; DEPS changes mean third-party
  # code moved too, which mtimes cannot capture: rebuild from scratch then.
  : > "${TT_ROOT}/changed_files.txt"
  for range in "${cached_sha}...${TT_SHA}" "${TT_SHA}...${cached_sha}"; do
    compare=$(gh api "repos/${REPO}/compare/${range}" 2>/dev/null) \
      || none "cannot compare ${range}"
    nfiles=$(echo "${compare}" | jq '.files | length')
    if (( nfiles >= 300 )); then
      none "too many changed files in ${range} (${nfiles}+)"
    fi
    echo "${compare}" | jq -r '.files[] | .filename, (.previous_filename // empty)' \
      >> "${TT_ROOT}/changed_files.txt"
  done
  sort -u -o "${TT_ROOT}/changed_files.txt" "${TT_ROOT}/changed_files.txt"
  if grep -qx 'DEPS' "${TT_ROOT}/changed_files.txt"; then
    none "DEPS changed"
  fi
  echo "Files changed since the cached build:"
  cat "${TT_ROOT}/changed_files.txt"
else
  : > "${TT_ROOT}/changed_files.txt"
fi

{ echo "run_id=${run_id}"; echo "name=${name}"; } >> "${GITHUB_OUTPUT}"
