#!/usr/bin/env bash
# Embed KratiusProc.entitlements into the sideloaded binary (required for UniqueDeviceID / loopback).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
APP="$ROOT/dist-ci/Payload/KratiusProc.app"
ENT="$ROOT/KratiusProc/KratiusProc.entitlements"
BIN="$APP/KratiusProc"

if [[ ! -f "$BIN" ]]; then
  echo "Missing $BIN — build IPA first." >&2
  exit 1
fi

ldid_runs() {
  command -v ldid >/dev/null 2>&1 && ldid 2>&1 | grep -qi usage
}

entitlements_contain_udid() {
  local blob="$1"
  grep -q UniqueDeviceID <<<"$blob"
}

read_signed_entitlements() {
  if ldid_runs && ldid -e "$BIN" 2>/dev/null | grep -q .; then
    ldid -e "$BIN" 2>/dev/null
    return 0
  fi
  if command -v codesign >/dev/null 2>&1; then
    codesign -d --entitlements :- "$BIN" 2>/dev/null || true
    return 0
  fi
  return 1
}

sign_with_ldid() {
  ldid -S"$ENT" "$BIN"
}

sign_with_codesign() {
  codesign -f -s - --entitlements "$ENT" "$BIN"
}

signed=false
if ldid_runs; then
  if sign_with_ldid; then
    echo "Signed $BIN with $ENT (ldid)."
    signed=true
  else
    echo "WARNING: ldid failed — trying codesign ad-hoc." >&2
  fi
fi

if [[ "$signed" == false ]]; then
  if command -v codesign >/dev/null 2>&1; then
    sign_with_codesign
    echo "Signed $BIN with $ENT (codesign ad-hoc)."
    signed=true
  else
    echo "Install ldid (brew install ldid) or codesign, then re-run." >&2
    exit 1
  fi
fi

ENT_BLOB="$(read_signed_entitlements || true)"
if entitlements_contain_udid "$ENT_BLOB"; then
  echo "OK: UniqueDeviceID entitlement embedded in binary."
else
  echo "FAIL: UniqueDeviceID not present after signing — UDID will not show on device." >&2
  echo "Fix: brew reinstall libplist ldid, then rebuild." >&2
  if ldid_runs; then
    echo "ldid -e output (first 20 lines):" >&2
    ldid -e "$BIN" 2>&1 | head -20 >&2 || true
  fi
  exit 1
fi