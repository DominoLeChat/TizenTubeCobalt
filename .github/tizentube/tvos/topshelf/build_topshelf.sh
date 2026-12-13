#!/usr/bin/env bash
# Builds the Top Shelf extension (ContentProvider.swift) and puts it, unsigned,
# in <app>/PlugIns/TizenTubeTopShelf.appex. Needs Xcode (macOS).
#
#   bash build_topshelf.sh path/to/cobalt.app
#
# Its bundle identifier is the app's followed by ".topshelf"; the App Group
# both use is "group.<app bundle identifier>" (see topshelf.entitlements).
# The installer (installer-apple-tv.sh) signs both with the user's account;
# sign_adhoc below gives sideloading tools (ATVLoadly, Sideloadly...) the
# entitlements to request.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
APP="${1:?usage: build_topshelf.sh path/to/app.app}"
APP="$(cd "$APP" && pwd)"
APP_ID="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$APP/Info.plist")"
APP_EXE="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$APP/Info.plist")"
APPEX="$APP/PlugIns/TizenTubeTopShelf.appex"
SDK="$(xcrun --sdk appletvos --show-sdk-path)"

echo "Top Shelf extension for $APP_ID"
rm -rf "$APPEX" && mkdir -p "$APPEX"
xcrun --sdk appletvos swiftc \
  -target arm64-apple-tvos17.0 -sdk "$SDK" \
  -swift-version 5 -O -whole-module-optimization \
  -module-name TizenTubeTopShelf -parse-as-library -application-extension \
  -Xlinker -e -Xlinker _NSExtensionMain \
  -Xlinker -rpath -Xlinker /usr/lib/swift \
  -Xlinker -rpath -Xlinker @executable_path/../../Frameworks \
  -framework TVServices \
  -o "$APPEX/TizenTubeTopShelf" "$HERE/ContentProvider.swift"
cp "$HERE/Info.plist" "$APPEX/Info.plist"
# Full-screen background (3840x2160) shown when there are no recommendations.
cp "$HERE/Background.jpg" "$APPEX/Background.jpg"
/usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier $APP_ID.topshelf" "$APPEX/Info.plist"
# Same version numbers as the app.
for key in CFBundleShortVersionString CFBundleVersion; do
  v="$(/usr/libexec/PlistBuddy -c "Print :$key" "$APP/Info.plist" 2>/dev/null || true)"
  [ -n "$v" ] && /usr/libexec/PlistBuddy -c "Set :$key $v" "$APPEX/Info.plist"
done
plutil -convert binary1 "$APPEX/Info.plist"

# Ad-hoc signature carrying the App Group entitlement, for sideloading tools
# (they re-sign with the user's account and keep the requested entitlements).
ENT="$(mktemp -d)"
sed "s/__APP_ID__/$APP_ID/" "$HERE/topshelf.entitlements" > "$ENT/ext.entitlements"
sed "s/__APP_ID__/$APP_ID/" "$HERE/topshelf.entitlements" > "$ENT/app.entitlements"
codesign --force --sign - --timestamp=none --entitlements "$ENT/ext.entitlements" "$APPEX"
if [ "${TT_SIGN_APP_ADHOC:-1}" = "1" ]; then
  # Nested code first (outside PlugIns), then the app itself.
  find "$APP" -path "$APP/PlugIns" -prune -o \( -name '*.framework' -o -name '*.dylib' \) -prune -print0 |
    while IFS= read -r -d '' item; do
      codesign --force --sign - --timestamp=none "$item"
    done
  codesign --force --sign - --timestamp=none --entitlements "$ENT/app.entitlements" "$APP"
  codesign --verify --deep --strict "$APP"
fi
rm -rf "$ENT"
echo "OK: $APPEX ($(du -sh "$APPEX" | cut -f1)), app executable $APP_EXE"
