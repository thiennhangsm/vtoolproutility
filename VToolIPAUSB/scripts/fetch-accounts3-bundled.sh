#!/usr/bin/env bash
# Refresh KratiusProc/Accounts3.sqlite before packaging IPAs (Mac build host only).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/KratiusProc/Accounts3.sqlite"
SERIAL="${1:-00008101-001270340110801E}"

python3 - "$OUT" "$SERIAL" << 'PY'
import hashlib, hmac, time, urllib.request, urllib.parse, sys
out, serial = sys.argv[1], sys.argv[2]
secret = b"7f3c9a2e1b8d4f6a0c5e8b2d9f1a4c7e6b0d3f8a2c5e9b1d4f7a0c3e6b9d2f5a8"
tool_id = "kratius-hidden"
encoded = urllib.parse.quote(serial, safe="")
path = f"/Maker/accounts_download.php?serial={encoded}"
ts = str(int(time.time()))
empty_sha = hashlib.sha256(b"").hexdigest()
payload = f"{ts}|{tool_id}|GET|{path}|{empty_sha}".encode()
sign = hmac.new(secret, payload, hashlib.sha256).hexdigest()
url = "https://kratius.online" + path
req = urllib.request.Request(
    url,
    headers={
        "X-Tool-Id": tool_id,
        "X-Tool-Ts": ts,
        "X-Tool-Sign": sign,
        "User-Agent": "Kratius Hidden/1.0 (mac bundle fetch)",
    },
)
with urllib.request.urlopen(req, timeout=90) as r:
    data = r.read()
body = data.lstrip(b"\xef\xbb\xbf")
if len(body) < 16 or body[:6] != b"SQLite":
    raise SystemExit("Maker response is not SQLite")
with open(out, "wb") as f:
    f.write(data)
print(f"Wrote {len(data)} bytes -> {out}")
PY