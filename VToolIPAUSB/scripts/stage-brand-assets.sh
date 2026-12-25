#!/usr/bin/env bash
# Copy per-product icons into Assets.xcassets before xcodebuild.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
FLAVOR="${1:-}"
ASSETS="$ROOT/KratiusProc/Assets.xcassets"
SRC="$ROOT/KratiusProc/Branding"

case "$FLAVOR" in
  kratius)
    LOGO_SET="BrandLogoKratius.imageset"
    ICON_SET="AppIconKratius.appiconset"
    SRC_DIR="$SRC/KratiusHidden"
    ;;
  i3u)
    LOGO_SET="BrandLogoI3U.imageset"
    ICON_SET="AppIconI3U.appiconset"
    SRC_DIR="$SRC/I3UToolsHidden"
    ;;
  ikeypro)
    LOGO_SET="BrandLogoIKeypro.imageset"
    ICON_SET="AppIconIKeypro.appiconset"
    SRC_DIR="$SRC/IKeyproHidden"
    ;;
  iactivator)
    LOGO_SET="BrandLogoIActivator.imageset"
    ICON_SET="AppIconIActivator.appiconset"
    SRC_DIR="$SRC/IActivatorHidden"
    ;;
  *)
    echo "Usage: $0 kratius|i3u|ikeypro|iactivator" >&2
    exit 1
    ;;
esac

mkdir -p "$ASSETS/$LOGO_SET" "$ASSETS/$ICON_SET" "$SRC_DIR"

LOGO_DST="$ASSETS/$LOGO_SET/BrandLogo.png"
ICON_DST="$ASSETS/$ICON_SET/AppIcon-1024.png"

if [[ -f "$SRC_DIR/BrandLogo.png" ]]; then
  cp -f "$SRC_DIR/BrandLogo.png" "$LOGO_DST"
elif [[ -f "$ASSETS/BrandLogo.imageset/BrandLogo.png" && "$FLAVOR" == "i3u" ]]; then
  cp -f "$ASSETS/BrandLogo.imageset/BrandLogo.png" "$LOGO_DST"
fi

if [[ -f "$SRC_DIR/AppIcon-1024.png" ]]; then
  cp -f "$SRC_DIR/AppIcon-1024.png" "$ICON_DST"
elif [[ -f "$ASSETS/AppIcon.appiconset/AppIcon-1024.png" && "$FLAVOR" == "i3u" ]]; then
  cp -f "$ASSETS/AppIcon.appiconset/AppIcon-1024.png" "$ICON_DST"
fi

if [[ ! -f "$LOGO_DST" ]]; then
  echo "Missing logo for $FLAVOR — add $SRC_DIR/BrandLogo.png" >&2
  exit 1
fi
if [[ ! -f "$ICON_DST" ]]; then
  echo "Missing app icon for $FLAVOR — add $SRC_DIR/AppIcon-1024.png" >&2
  exit 1
fi

echo "Staged $FLAVOR → $LOGO_SET, $ICON_SET"