#!/usr/bin/env bash
# Gate before shipping IPAs: FFI exports, link, sign. Builds four branded Hidden IPAs.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

if [[ ! -f KratiusProc/Accounts3.sqlite ]]; then
  echo "== Fetch Accounts3.sqlite for IPA bundle =="
  bash "$ROOT/scripts/fetch-accounts3-bundled.sh"
elif [[ "$(grep -c 'bundlesAccounts3SQLite = true' KratiusProc/BuildInfo.swift 2>/dev/null || true)" -gt 0 ]]; then
  echo "== Bundled Accounts3.sqlite present ($(wc -c < KratiusProc/Accounts3.sqlite) bytes) =="
fi

echo "== Check minimuxer #[no_mangle] =="
python3 << 'PY'
from pathlib import Path
lines = Path("minimuxer-master/src/lib.rs").read_text().splitlines()
bad = [
    (i + 1, line.strip())
    for i, line in enumerate(lines)
    if "pub extern \"C\" fn minimuxer_" in line
    and (i == 0 or "#[no_mangle]" not in lines[i - 1])
]
if bad:
    for ln, t in bad:
        print(f"MISSING no_mangle line {ln}: {t}")
    raise SystemExit(1)
print("OK: all minimuxer FFI exports have #[no_mangle]")
PY

echo "== Build libminimuxer.a (aarch64-apple-ios) =="
export SDKROOT
SDKROOT="$(xcrun --sdk iphoneos --show-sdk-path)"
(cd minimuxer-master
 cargo build --release --target aarch64-apple-ios \
   --target-dir "$ROOT/minimuxer-ios-target")
cp "$ROOT/minimuxer-ios-target/aarch64-apple-ios/release/libminimuxer.a" Minimuxer/libminimuxer.a

build_flavor() {
  local flavor="$1"
  local swift_flag display appicon ipa_name
  case "$flavor" in
    kratius)
      swift_flag="KRATIUS_FLAVOR"
      display="Kratius Hidden"
      appicon="AppIconKratius"
      ipa_name="KratiusHidden.ipa"
      ;;
    i3u)
      swift_flag="I3U_FLAVOR"
      display="i3U Tools Hidden"
      appicon="AppIconI3U"
      ipa_name="i3UToolsHidden.ipa"
      ;;
    ikeypro)
      swift_flag="IKEYPRO_FLAVOR"
      display="iKeypro Hidden"
      appicon="AppIconIKeypro"
      ipa_name="iKeyproHidden.ipa"
      ;;
    iactivator)
      swift_flag="IACTIVATOR_FLAVOR"
      display="i-Activator Hidden"
      appicon="AppIconIActivator"
      ipa_name="iActivatorHidden.ipa"
      ;;
    *)
      echo "Unknown flavor: $flavor" >&2
      return 1
      ;;
  esac

  echo "== Stage assets ($flavor) =="
  "$ROOT/scripts/stage-brand-assets.sh" "$flavor"

  local network_desc="${display} publishes an iOS wireless pairing service on the local network so this iPhone can pair with itself for Hide and backup restore."

  echo "== Xcode Release ($flavor) =="
  xcodebuild -project KratiusProc.xcodeproj -target KratiusProc \
    -configuration Release -sdk iphoneos \
    CONFIGURATION_BUILD_DIR="$ROOT/build-ci" ARCHS=arm64 CODE_SIGNING_ALLOWED=NO build \
    SWIFT_ACTIVE_COMPILATION_CONDITIONS="$swift_flag" \
    ASSETCATALOG_COMPILER_APPICON_NAME="$appicon" \
    INFOPLIST_KEY_CFBundleDisplayName="$display" \
    INFOPLIST_KEY_NSLocalNetworkUsageDescription="$network_desc"

  BIN="$ROOT/build-ci/KratiusProc.app/KratiusProc"
  echo "== Verify linked symbols ($flavor) =="
  for sym in minimuxer_set_rp_host_label minimuxer_pairable_pin minimuxer_pairable_phase minimuxer_preserve_lockdown_sidecar_from_main; do
    if ! nm "$BIN" 2>/dev/null | grep -E " T _${sym}\$" | grep -q .; then
      echo "MISSING in binary: $sym"
      exit 1
    fi
  done
  echo "OK: critical minimuxer symbols present ($flavor)"

  if grep -q 'bundlesPrebuiltHideBackup = true' KratiusProc/BuildInfo.swift 2>/dev/null; then
    if [[ -f KratiusProc/PrebuiltBackup.zip ]]; then
      echo "== Patch PrebuiltBackup FMI plists =="
      python3 scripts/patch-hide-backup-fmi.py KratiusProc/PrebuiltBackup.zip
    fi
  else
    echo "== Skip PrebuiltBackup (FMI-only / bundlesPrebuiltHideBackup=false) =="
  fi

  echo "== Package $ipa_name =="
  rm -rf dist-ci/Payload
  mkdir -p dist-ci/Payload
  cp -R build-ci/KratiusProc.app dist-ci/Payload/
  rm -f dist-ci/Payload/KratiusProc.app/PrebuiltBackup.zip
  "$ROOT/scripts/sign-ipa-entitlements.sh"
  ( cd dist-ci && rm -f "$ipa_name" && zip -qr "$ipa_name" Payload )
  ls -lh "dist-ci/$ipa_name"
  if grep -q 'bundlesAccounts3SQLite = true' KratiusProc/BuildInfo.swift 2>/dev/null; then
    if [[ -f dist-ci/Payload/KratiusProc.app/Accounts3.sqlite ]]; then
      echo "OK: Accounts3.sqlite embedded in $ipa_name"
    else
      echo "FAIL: Accounts3.sqlite missing inside $ipa_name"
      exit 1
    fi
  fi
  if unzip -l "dist-ci/$ipa_name" | grep -q PrebuiltBackup.zip; then
    echo "FAIL: PrebuiltBackup.zip still inside $ipa_name"
    exit 1
  fi
  echo "SHIP: $ROOT/dist-ci/$ipa_name"
}

build_flavor kratius
build_flavor i3u
build_flavor ikeypro
build_flavor iactivator

echo "Done — four IPAs in dist-ci/: KratiusHidden.ipa, i3UToolsHidden.ipa, iKeyproHidden.ipa, iActivatorHidden.ipa"