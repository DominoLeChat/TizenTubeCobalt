#!/usr/bin/env bash
# Builds the universal TizenTube Cobalt APK (32-bit + 64-bit ARM) from the two
# APKs of a CI build, signs it with the release key and checks it.
#
# Usage: make_universal_apk.sh <dir with TizenTubeCobalt-arm64-v8a.apk and
#        TizenTubeCobalt-armeabi-v7a.apk> <output.apk>
#
# Optional TT_KEYSTORE_BASE64: the TIZENTUBE_KEYSTORE_BASE64 secret (alias
# androiddebugkey, password android), the key of every published APK. Without
# it the APK is signed with a throwaway key, like the per-architecture builds.
#
# Needs python3 and the Android SDK build tools (preinstalled on GitHub's
# ubuntu runners, found through ANDROID_HOME or ANDROID_SDK_ROOT).
set -euo pipefail

DIST="${1:?directory with the two APKs}"
OUT="${2:?output APK}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APK64="${DIST}/TizenTubeCobalt-arm64-v8a.apk"
APK32="${DIST}/TizenTubeCobalt-armeabi-v7a.apk"
test -f "${APK64}" && test -f "${APK32}"

SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
BUILD_TOOLS="$(ls -d "${SDK}"/build-tools/* 2>/dev/null | sort -V | tail -n1 || true)"
if [[ -z "${BUILD_TOOLS}" || ! -x "${BUILD_TOOLS}/apksigner" ]]; then
  echo "::error::Android build tools (apksigner) not found under '${SDK}'."
  exit 1
fi
echo "Using ${BUILD_TOOLS}"

WORK="$(mktemp -d)"
trap 'rm -rf "${WORK}"' EXIT

python3 -I "${HERE}/merge_apks.py" --base "${APK64}" --extra "${APK32}" \
  --output "${WORK}/unsigned.apk"

KEYSTORE="${WORK}/release.keystore"
if [[ -n "${TT_KEYSTORE_BASE64:-}" ]]; then
  echo "${TT_KEYSTORE_BASE64}" | base64 -d > "${KEYSTORE}"
  same_key=true
else
  keytool -genkeypair -noprompt -keystore "${KEYSTORE}" -storepass android \
    -keypass android -alias androiddebugkey -keyalg RSA -keysize 2048 \
    -validity 10000 -dname "CN=Android Debug,O=Android,C=US" >/dev/null
  echo "::warning::TIZENTUBE_KEYSTORE_BASE64 is not set: the universal APK is signed with a throwaway key."
  same_key=false
fi

# --alignment-preserved keeps the 16 KiB alignment of the native libraries
# that merge_apks.py made.
"${BUILD_TOOLS}/apksigner" sign --ks "${KEYSTORE}" --ks-key-alias androiddebugkey \
  --ks-pass pass:android --key-pass pass:android --alignment-preserved \
  --v4-signing-enabled false --out "${OUT}" "${WORK}/unsigned.apk"

"${BUILD_TOOLS}/apksigner" verify --verbose "${OUT}"
if "${BUILD_TOOLS}/zipalign" -c -P 16 4 "${OUT}" 2>/dev/null; then
  echo "zipalign: aligned (16 KiB pages)"
elif "${BUILD_TOOLS}/zipalign" -c -p 4 "${OUT}"; then
  echo "zipalign: aligned (this zipalign has no 16 KiB check; merge_apks.py checked it)"
else
  echo "::error::The universal APK is not aligned."
  exit 1
fi

# SHA-256 of the signing certificate(s), as apksigner prints them (the label
# of the line changes between build tools versions).
cert() {
  "${BUILD_TOOLS}/apksigner" verify --print-certs "$1" 2>/dev/null \
    | grep -i 'certificate SHA-256 digest:' | sed 's/.*: *//' | sort -u
}
if [[ "${same_key}" == "true" ]]; then
  # Android only installs an update signed with the key of the installed app.
  universal_cert="$(cert "${OUT}")"
  base_cert="$(cert "${APK64}")"
  if [[ -z "${universal_cert}" || "${universal_cert}" != "${base_cert}" ]]; then
    echo "::error::The universal APK is not signed with the key of the 64-bit APK ('${universal_cert}' vs '${base_cert}')."
    exit 1
  fi
  echo "Signed with the release key: ${universal_cert}"
fi

# The two architectures must be inside.
unzip -l "${OUT}" > "${WORK}/files.txt"
for abi in arm64-v8a armeabi-v7a; do
  if ! grep -q " lib/${abi}/libchrobalt.so\$" "${WORK}/files.txt"; then
    echo "::error::lib/${abi}/libchrobalt.so is missing from the universal APK."
    exit 1
  fi
done
ls -la "${OUT}"
