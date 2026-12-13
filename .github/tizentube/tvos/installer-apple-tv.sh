#!/bin/bash
# Installe TizenTube sur l'Apple TV depuis un Mac, avec un compte Apple gratuit.
#
#   bash installer-apple-tv.sh [chemin/vers/tizentube-tvos-unsigned.zip]
#
# 1. Télécharge l'artefact « tizentube-tvos-unsigned » du dernier build
#    « TizenTube tvOS » réussi (onglet Actions du dépôt TizenTubeCobalt) et
#    mets-le à côté de ce script (ou dans Téléchargements).
# 2. Lance ce script. Il signe l'app avec ton compte, l'installe sur l'Apple
#    TV et la lance, en passant par Xcode (Apple ne permet pas d'installer sur
#    une Apple TV en ligne de commande).
# Avec un compte gratuit, l'app expire au bout de 7 jours : relance le script.
set -euo pipefail

BUNDLE_ID="io.github.dominolechat.tizentube"
SCRIPT="$(cd "$(dirname "$0")" && pwd)/$(basename "$0")"
DIR="$(dirname "$SCRIPT")/tizentube-tvos"
mkdir -p "$DIR"
cd "$DIR"

etape() { printf '\n\033[1;34m==> %s\033[0m\n' "$*"; }
attendre() { printf '\033[1;33m%s\033[0m\n' "$*"; read -r -p "Appuie sur Entrée quand c'est fait... " _; }
stop() { printf '\n\033[1;31mProblème : %s\033[0m\n' "$*"; exit 1; }

# 1. Xcode ------------------------------------------------------------------
etape "1/6 Vérification de Xcode"
if ! xcodebuild -version >/dev/null 2>&1; then
  XC=$(ls -d /Applications/Xcode*.app /Volumes/*/Xcode*.app 2>/dev/null | head -1 || true)
  if [ -n "$XC" ]; then
    echo "Xcode trouvé dans $XC, je le sélectionne (mot de passe du Mac demandé)."
    sudo xcode-select -s "$XC/Contents/Developer"
  else
    cat <<'TXT'
Xcode n'est pas installé. Deux possibilités :
 A) Assez de place (25 Go libres) : installe-le depuis l'App Store
    (la page va s'ouvrir), puis relance ce script.
 B) Peu de place : télécharge le fichier .xip de Xcode sur
    https://developer.apple.com/download/applications/ (connexion Apple ID),
    copie-le sur ton SSD externe et double-clique dessus pour l'extraire
    LÀ-BAS. Relance ensuite ce script : il trouvera Xcode sur le SSD.
TXT
    open "macappstore://apps.apple.com/app/id497799835" || true
    exit 1
  fi
fi
xcodebuild -version | head -1
if ! xcodebuild -checkFirstLaunchStatus >/dev/null 2>&1; then
  echo "Premier lancement de Xcode : licence et composants (mot de passe du Mac demandé)."
  sudo xcodebuild -license accept
  sudo xcodebuild -runFirstLaunch
fi
if [ ! -f .tvos_ok ]; then
  echo "Vérification / téléchargement de la plateforme tvOS (quelques Go la première fois)..."
  xcodebuild -downloadPlatform tvOS || echo "(plateforme tvOS sans doute déjà présente, on continue)"
  touch .tvos_ok
fi

# 2. Compte Apple -----------------------------------------------------------
etape "2/6 Compte Apple pour signer l'app"
# L'identifiant d'équipe (10 caractères) n'est plus affiché par Xcode : on le
# cherche dans les réglages de Xcode, puis dans le certificat de développement
# (champ OU), puis dans les profils déjà téléchargés.
team_from_prefs() {
  defaults read com.apple.dt.Xcode 2>/dev/null \
    | grep -Eo '[Tt]eam(ID|Identifier) = "?[A-Z0-9]{10}' | head -1 | grep -Eo '[A-Z0-9]{10}$' || true
}
team_from_certs() {
  local tmp; tmp="$(mktemp -d)"
  security find-certificate -a -c "Apple Development" -p 2>/dev/null \
    | awk -v d="$tmp" '/BEGIN CERTIFICATE/{n++} n{print > (d "/c" n ".pem")}' || true
  for f in "$tmp"/c*.pem; do
    [ -f "$f" ] && openssl x509 -in "$f" -noout -subject 2>/dev/null || true
  done | grep -Eo 'OU ?= ?[A-Z0-9]{10}' | head -1 | grep -Eo '[A-Z0-9]{10}$' || true
  rm -rf "$tmp"
}
team_from_profiles() {
  for f in "$HOME/Library/Developer/Xcode/UserData/Provisioning Profiles/"* \
           "$HOME/Library/MobileDevice/Provisioning Profiles/"*; do
    [ -f "$f" ] || continue
    security cms -D -i "$f" 2>/dev/null | plutil -extract TeamIdentifier.0 raw - 2>/dev/null && break
  done | head -1 || true
}
team_id() {
  local t
  t="$(team_from_certs)"; [ -z "$t" ] && t="$(team_from_prefs)"
  [ -z "$t" ] && t="$(team_from_profiles)"
  echo "$t"
}
TEAM="$(cat .team 2>/dev/null || true)"
[ -z "$TEAM" ] && TEAM="$(team_id)"
if [ -z "$TEAM" ]; then
  open -a "$(xcode-select -p)/../.." || true
  attendre "Dans Xcode (qui vient de s'ouvrir) :
  1) menu Xcode > Settings (Réglages) > Apple Accounts. Si ton compte n'y est pas : bouton + (ou Sign In...) et connecte-toi avec ton Apple ID (un compte gratuit suffit).
  2) Clique sur « Personal Team », puis sur « Manage Certificates... ».
  3) Clique sur le + en bas à gauche, choisis « Apple Development », puis « Done ».
  4) Quitte Xcode."
  TEAM="$(team_id)"
fi
if [ -z "$TEAM" ]; then
  echo "Je n'ai toujours pas trouvé l'identifiant d'équipe. Voici les certificats vus par le Mac :"
  security find-identity -v -p codesigning || true
  echo "Si tu ne sais pas lequel prendre, envoie une capture de ce Terminal à Claude."
  read -r -p "Tape ce code (ou envoie une capture à Claude) : " TEAM
fi
[ -z "$TEAM" ] && stop "pas d'identifiant d'équipe, impossible de signer."
echo "$TEAM" > .team
echo "Équipe : $TEAM"

# 3. App non signée -----------------------------------------------------------
etape "3/6 Récupération de l'app compilée par GitHub"
ZIP="${1:-}"
if [ -z "$ZIP" ]; then
  ZIP="$(ls -t "$(dirname "$SCRIPT")"/tizentube-tvos-unsigned*.zip "$(dirname "$SCRIPT")"/TizenTube-tvOS-unsigned*.zip \
    "$HOME"/Downloads/tizentube-tvos-unsigned*.zip "$HOME"/Downloads/TizenTube-tvOS-unsigned*.zip 2>/dev/null | head -1 || true)"
fi
if [ -n "$ZIP" ] && [ -f "$ZIP" ]; then
  echo "Archive : $ZIP"
  rm -rf unpack && mkdir unpack
  ditto -x -k "$ZIP" unpack
  # L'artefact GitHub contient lui-même un zip.
  for inner in unpack/*.zip; do [ -f "$inner" ] && ditto -x -k "$inner" unpack && rm -f "$inner"; done
  SRC_APP="$(find unpack -maxdepth 2 -name '*.app' -type d | head -1)"
  [ -n "$SRC_APP" ] || stop "pas d'app (.app) dans $ZIP."
  rm -rf cobalt.app && ditto "$SRC_APP" cobalt.app
elif [ ! -d cobalt.app ]; then
  open "https://github.com/DominoLeChat/TizenTubeCobalt/actions/workflows/tizentube_tvos.yaml" || true
  stop "télécharge l'artefact « tizentube-tvos-unsigned » du dernier build réussi (la page vient de s'ouvrir), mets-le dans Téléchargements, puis relance le script."
fi
EXE="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' cobalt.app/Info.plist)"
echo "App : cobalt.app (exécutable $EXE)"

# tvOS n'active le décodeur VP9 qu'aux apps compilées avec un SDK récent : si
# GitHub a utilisé un SDK plus ancien, on annonce le SDK 26.2 dans le binaire.
SDK_LINE="$(xcrun vtool -show-build "cobalt.app/$EXE" 2>/dev/null | awk '/sdk/{print $2; exit}')"
MINOS="$(xcrun vtool -show-build "cobalt.app/$EXE" 2>/dev/null | awk '/minos/{print $2; exit}')"
echo "SDK du binaire : ${SDK_LINE:-?}  (tvOS minimum ${MINOS:-?})"
if [ -n "$SDK_LINE" ] && [ -n "$MINOS" ] && [ "${SDK_LINE%%.*}" -lt 26 ]; then
  xcrun vtool -set-build-version tvos "$MINOS" 26.2 -replace -output "cobalt.app/$EXE.new" "cobalt.app/$EXE"
  mv "cobalt.app/$EXE.new" "cobalt.app/$EXE"
  echo "SDK annoncé : 26.2"
fi

# 4. Projet Xcode « enveloppe » ------------------------------------------------
# Xcode signe et installe une app vide du même identifiant ; juste avant la
# signature, une étape remplace son contenu par TizenTube.
etape "4/6 Préparation du projet Xcode"
mkdir -p Sources
cat > Sources/main.swift <<'SWIFT'
// Remplacé par l'app TizenTube avant la signature.
print("TizenTube")
SWIFT
cat > replace.sh <<'SH'
#!/bin/bash
set -euo pipefail
APP="$TARGET_BUILD_DIR/$WRAPPER_NAME"
SRC="$PROJECT_DIR/cobalt.app"
# PlugIns : l'extension Top Shelf, compilée et signée par Xcode (cible TopShelf).
rsync -a --delete --exclude embedded.mobileprovision --exclude _CodeSignature --exclude PlugIns "$SRC/" "$APP/"
# Installation sans l'extension : retire celle d'un essai précédent.
if [ "$(cat "$PROJECT_DIR/topshelf.flag" 2>/dev/null || echo 0)" = "0" ]; then
  rm -rf "$APP/PlugIns"
fi
/usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier $PRODUCT_BUNDLE_IDENTIFIER" "$APP/Info.plist"
# Code imbriqué (frameworks, bibliothèques) : signé ici, l'app elle-même est
# signée ensuite par Xcode.
find "$APP" -mindepth 1 \( -name '*.framework' -o -name '*.dylib' \) -prune -print0 |
  while IFS= read -r -d '' item; do
    /usr/bin/codesign --force --sign "$EXPANDED_CODE_SIGN_IDENTITY" --timestamp=none "$item"
  done
SH
chmod +x replace.sh
# Extension Top Shelf (carrousel de recommandations au-dessus de l'icône) :
# compilée par GitHub dans cobalt.app/PlugIns. Xcode signe une extension vide
# du même nom, puis une étape y copie la vraie avant la signature. L'app et
# l'extension partagent un « App Group » (dossier commun) : group.<identifiant>.
# TT_SANS_TOPSHELF=1 pour installer sans.
TOPSHELF_SRC="cobalt.app/PlugIns/TizenTubeTopShelf.appex"
TOPSHELF=0
if [ -d "$TOPSHELF_SRC" ] && [ "${TT_SANS_TOPSHELF:-0}" != "1" ]; then
  TOPSHELF=2
fi
mkdir -p TopShelfStub
cat > TopShelfStub/ContentProvider.swift <<'SWIFT'
// Remplacé par l'extension Top Shelf de TizenTube avant la signature.
import TVServices
class ContentProvider: TVTopShelfContentProvider {}
SWIFT
if [ "$TOPSHELF" != "0" ]; then
  plutil -convert xml1 -o TopShelf-Info.plist "$TOPSHELF_SRC/Info.plist"
fi
cat > replace_topshelf.sh <<'SH'
#!/bin/bash
set -euo pipefail
EXT="$TARGET_BUILD_DIR/$WRAPPER_NAME"
SRC="$PROJECT_DIR/cobalt.app/PlugIns/TizenTubeTopShelf.appex"
rsync -a --exclude embedded.mobileprovision --exclude _CodeSignature "$SRC/" "$EXT/"
[ "$EXECUTABLE_NAME" = TizenTubeTopShelf ] || mv "$EXT/TizenTubeTopShelf" "$EXT/$EXECUTABLE_NAME"
/usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier $PRODUCT_BUNDLE_IDENTIFIER" "$EXT/Info.plist"
/usr/libexec/PlistBuddy -c "Set :CFBundleExecutable $EXECUTABLE_NAME" "$EXT/Info.plist"
SH
chmod +x replace_topshelf.sh

# Autorisations (entitlements) de l'app.
# Le moteur (Blink, V8) réserve de grandes plages d'adresses mémoire virtuelles.
# Ces autorisations exigent un compte développeur payant : TT_AVEC_EVA=1 pour les demander.
write_project_yml() {
  local with_topshelf="$1" ent_props="" ent_yml="" deps_yml="" ext_yml="" caps_yml=""
  if [ "${TT_AVEC_EVA:-0}" = "1" ]; then
    ent_props="        com.apple.developer.kernel.extended-virtual-addressing: true
        com.apple.developer.kernel.increased-memory-limit: true
"
  fi
  # with_topshelf : 2 = extension + dossier partagé (recommandations),
  # 1 = extension seule (fond plein écran), 0 = sans extension.
  local ext_ent_yml=""
  if [ "$with_topshelf" = "2" ]; then
    ent_props="$ent_props        com.apple.security.application-groups: [group.$BUNDLE_ID]
"
    caps_yml="    attributes:
      SystemCapabilities:
        com.apple.ApplicationGroups.iOS:
          enabled: 1"
    ext_ent_yml="    entitlements:
      path: TopShelf.entitlements
      properties:
        com.apple.security.application-groups: [group.$BUNDLE_ID]
$caps_yml"
  fi
  if [ "$with_topshelf" != "0" ]; then
    deps_yml="    dependencies:
      - target: TopShelf
        embed: true"
    ext_yml="  TopShelf:
    type: tv-app-extension
    platform: tvOS
    deploymentTarget: \"17.0\"
    sources: [TopShelfStub]
$ext_ent_yml
    postBuildScripts:
      - name: Remplacer par l'extension Top Shelf de TizenTube
        path: replace_topshelf.sh
        basedOnDependencyAnalysis: false
    settings:
      base:
        PRODUCT_NAME: TizenTubeTopShelf
        PRODUCT_BUNDLE_IDENTIFIER: $BUNDLE_ID.topshelf
        DEVELOPMENT_TEAM: $TEAM
        CODE_SIGN_STYLE: Automatic
        INFOPLIST_FILE: TopShelf-Info.plist
        GENERATE_INFOPLIST_FILE: NO
        ENABLE_USER_SCRIPT_SANDBOXING: NO
        ENABLE_DEBUG_DYLIB: NO
        ENABLE_PREVIEWS: NO
        SWIFT_VERSION: \"5.0\"
        APPLICATION_EXTENSION_API_ONLY: YES"
  fi
  if [ -n "$ent_props" ]; then
    ent_yml="    entitlements:
      path: TizenTube.entitlements
      properties:
$ent_props$caps_yml"
  fi
  cat > project.yml <<YML
name: TizenTubeTV
options:
  bundleIdPrefix: io.github.dominolechat
targets:
  TizenTube:
    type: application
    platform: tvOS
    deploymentTarget: "17.0"
$SCHEME_YML
    sources: [Sources]
$ent_yml
$deps_yml
    postBuildScripts:
      - name: Remplacer par TizenTube
        path: replace.sh
        basedOnDependencyAnalysis: false
    settings:
      base:
        PRODUCT_NAME: $EXE
        PRODUCT_BUNDLE_IDENTIFIER: $BUNDLE_ID
        DEVELOPMENT_TEAM: $TEAM
        CODE_SIGN_STYLE: Automatic
        GENERATE_INFOPLIST_FILE: YES
        INFOPLIST_KEY_CFBundleDisplayName: TizenTube Cobalt
        ENABLE_USER_SCRIPT_SANDBOXING: NO
        ENABLE_DEBUG_DYLIB: NO
        ENABLE_PREVIEWS: NO
        MARKETING_VERSION: "1.0"
        CURRENT_PROJECT_VERSION: "1"
$ext_yml
YML
  echo "$with_topshelf" > topshelf.flag
  rm -rf TizenTubeTV.xcodeproj
  tools/xcodegen/bin/xcodegen generate --quiet
}
# Options de lancement pour les essais (appliquées seulement quand Xcode lance
# l'app), ex. : TT_ARGS="--disable-quic" bash installer-apple-tv.sh
SCHEME_YML="    scheme: {}"
if [ -n "${TT_ARGS:-}" ]; then
  SCHEME_YML="    scheme:
      commandLineArguments:"
  for arg in $TT_ARGS; do
    SCHEME_YML="$SCHEME_YML
        \"$arg\": true"
  done
  echo "Options de lancement : $TT_ARGS"
fi
    postBuildScripts:
      - name: Remplacer par TizenTube
        path: replace.sh
        basedOnDependencyAnalysis: false
    settings:
      base:
        PRODUCT_NAME: $EXE
        PRODUCT_BUNDLE_IDENTIFIER: $BUNDLE_ID
        DEVELOPMENT_TEAM: $TEAM
        CODE_SIGN_STYLE: Automatic
        GENERATE_INFOPLIST_FILE: YES
        INFOPLIST_KEY_CFBundleDisplayName: TizenTube Cobalt
        ENABLE_USER_SCRIPT_SANDBOXING: NO
        ENABLE_DEBUG_DYLIB: NO
        ENABLE_PREVIEWS: NO
        MARKETING_VERSION: "1.0"
        CURRENT_PROJECT_VERSION: "1"
YML
if [ ! -x tools/xcodegen/bin/xcodegen ]; then
  echo "Téléchargement de XcodeGen..."
  mkdir -p tools
  curl -fsSL -o tools/xcodegen.zip https://github.com/yonaskolb/XcodeGen/releases/latest/download/xcodegen.zip
  (cd tools && unzip -q -o xcodegen.zip)
fi
write_project_yml "$TOPSHELF"
if [ "$TOPSHELF" != "0" ]; then
  echo "Avec l'extension Top Shelf (recommandations et fond plein écran sur l'écran d'accueil)."
fi

# 5. Apple TV ---------------------------------------------------------------
etape "5/6 Recherche de l'Apple TV"
find_tv() {
  xcrun devicectl list devices --json-output "$DIR/devices.json" >/dev/null 2>&1 || true
  xcrun python3 - "$DIR/devices.json" <<'PY'
import json, sys
try:
    devices = json.load(open(sys.argv[1]))["result"]["devices"]
except Exception:
    sys.exit(0)
for d in devices:
    hw = d.get("hardwareProperties", {})
    conn = d.get("connectionProperties", {})
    if hw.get("platform") == "tvOS" and conn.get("pairingState") == "paired":
        print(d["identifier"], hw.get("udid", ""), d.get("deviceProperties", {}).get("name", "Apple TV"), sep="|")
        break
PY
}
TV="$(find_tv)"
if [ -z "$TV" ]; then
  open -a "$(xcode-select -p)/../.." || true
  attendre "Jumelage (une seule fois) :
  1) Apple TV et Mac sur le même réseau.
  2) Sur l'Apple TV : Réglages > Télécommandes et appareils > App Remote et appareils (reste sur cet écran).
  3) Dans Xcode : menu Window > Devices and Simulators. Clique sur ton Apple TV puis « Pair », et tape le code affiché sur la TV.
  4) Attends que l'Apple TV apparaisse sans erreur, puis quitte Xcode."
  TV="$(find_tv)"
fi
[ -z "$TV" ] && stop "aucune Apple TV jumelée trouvée. Vérifie le jumelage et relance le script."
DEVICE_ID="${TV%%|*}"; REST="${TV#*|}"; UDID="${REST%%|*}"; TV_NAME="${REST#*|}"
echo "Apple TV : $TV_NAME"

# 6. Signature, installation et lancement par Xcode -----------------------------
etape "6/6 Signature, installation et lancement (Xcode s'ouvre, ne touche à rien)"
DEST_ID="$(xcodebuild -project TizenTubeTV.xcodeproj -scheme TizenTube -showdestinations 2>/dev/null \
  | grep 'platform:tvOS,' | grep -v -i 'simulator\|placeholder\|Any tvOS' \
  | grep -Eo 'id:[^,}]+' | head -1 | cut -d: -f2 | tr -d ' ' || true)"
[ -z "$DEST_ID" ] && DEST_ID="$UDID"
# Signatures d'essai : si le compte refuse le dossier partagé (App Group),
# on garde l'extension pour le fond plein écran ; s'il refuse l'extension,
# on installe sans elle plutôt que d'échouer.
try_build() {
  xcodebuild -project TizenTubeTV.xcodeproj -scheme TizenTube \
    -destination "id=$DEST_ID" -allowProvisioningUpdates build >topshelf-build.log 2>&1
}
if [ "$TOPSHELF" = "2" ]; then
  echo "Vérification de la signature de l'extension Top Shelf (1 à 3 minutes)..."
  if ! try_build; then
    grep -E 'error:' topshelf-build.log | head -5 || true
    printf '\033[1;33m%s\033[0m\n' "Le compte refuse le dossier partagé (App Group) : l'extension affichera seulement le fond TizenTube, sans recommandations."
    TOPSHELF=1
    write_project_yml 1
  fi
fi
if [ "$TOPSHELF" = "1" ]; then
  if ! try_build; then
    grep -E 'error:' topshelf-build.log | head -5 || true
    printf '\033[1;33m%s\033[0m\n' "Xcode n'a pas pu signer l'extension Top Shelf : installation sans elle (image d'accueil fixe)."
    TOPSHELF=0
    write_project_yml 0
  fi
fi
  RESULT="$(osascript - "$DIR/TizenTubeTV.xcodeproj" "$DEST_ID" "$TV_NAME" 2>&1 <<'APPLESCRIPT'
on run argv
  set projPath to item 1 of argv
  set destId to item 2 of argv
  set tvName to item 3 of argv
  tell application "Xcode"
    activate
    set ws to open projPath
    repeat 120 times
      if loaded of ws is true then exit repeat
      delay 1
    end repeat
    delay 3
    set chosen to missing value
    repeat with d in (run destinations of ws)
      try
        if (device identifier of device of d) is destId then set chosen to d
      end try
    end repeat
    if chosen is missing value then
      repeat with d in (run destinations of ws)
        try
          if (name of device of d) is tvName then set chosen to d
        end try
      end repeat
    end if
    if chosen is missing value then return "NO_DESTINATION"
    set active run destination of ws to chosen
    set r to run ws
    repeat 600 times
      if completed of r is true then exit repeat
      delay 1
      try
        if (status of r as text) is "running" then exit repeat
      end try
    end repeat
    return "STATUS " & (status of r as text)
  end tell
end run
APPLESCRIPT
)" || true
  echo "Xcode : $RESULT"
  case "$RESULT" in
    *running*|*succeeded*) ;;
    *)
      printf '\033[1;33m%s\033[0m\n' "Si l'app ne s'est pas lancée : dans la fenêtre Xcode ouverte, choisis ton Apple TV en haut au centre, puis appuie sur ⌘R (ou le bouton ▶︎)."
      echo "Si macOS demande d'autoriser le Terminal à contrôler Xcode, accepte puis relance le script."
      ;;
  esac
  echo "Xcode : $RESULT"
case "$RESULT" in
  *running*|*succeeded*)
    printf "\n\033[1;32mTizenTube est installé et lancé sur l'Apple TV.\033[0m\n"
    echo "Il expirera dans 7 jours : relance alors ce script.";;
  *)
    printf '\033[1;33m%s\033[0m\n' "Si l'app ne s'est pas lancée : dans Xcode, choisis ton Apple TV en haut au centre, puis ⌘R."
    echo "En cas d'erreur, envoie une capture de la fenêtre Xcode à Claude.";;
esac
