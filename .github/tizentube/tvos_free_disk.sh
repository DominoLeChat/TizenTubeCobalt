#!/usr/bin/env bash
# Frees disk on a GitHub-hosted macOS runner for the tvOS build: removes the
# Xcode versions that are not selected, simulator runtimes and toolchains that
# Cobalt does not use. A Chromium/Cobalt checkout plus out/ needs a lot of space.
set -uo pipefail

echo "::group::Disk before cleanup"
df -h /
echo "::endgroup::"

selected="$(xcode-select -p | sed 's#/Contents/Developer##')"
echo "Keeping ${selected}"
for xc in /Applications/Xcode*.app; do
  [[ "${xc}" == "${selected}" ]] && continue
  [[ -L "${xc}" ]] && continue
  sudo rm -rf "${xc}" &
done
# Simulator runtimes (device builds do not need them).
xcrun simctl delete all >/dev/null 2>&1 || true
sudo rm -rf /Library/Developer/CoreSimulator/Profiles/Runtimes/* \
  "${HOME}/Library/Developer/CoreSimulator" &
sudo rm -rf "${HOME}/Library/Android" /usr/local/share/android-sdk \
  "${HOME}/hostedtoolcache" /Users/runner/hostedtoolcache \
  /usr/local/lib/node_modules /usr/local/share/powershell \
  "${HOME}/.dotnet" /usr/local/share/dotnet "${HOME}/.rustup" "${HOME}/.cargo" \
  "${HOME}/.ghcup" "${HOME}/Library/Caches/Homebrew" &
wait

echo "::group::Disk after cleanup"
df -h /
echo "::endgroup::"
