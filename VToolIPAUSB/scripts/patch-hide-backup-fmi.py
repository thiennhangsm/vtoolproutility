#!/usr/bin/env python3
"""Ensure hide MobileBackup2 tree has local FMI-off plists before restore."""
from __future__ import annotations

import hashlib
import plistlib
import sqlite3
import sys
from pathlib import Path

FMI_DOMAIN = "SysSharedContainerDomain-systemgroup.com.apple.icloud.findmydevice.managed"
FMIP_REL = "Library/Preferences/FMIPStateInfo.plist"
FMI_STATUS_REL = "Library/Preferences/fmi.status.device.plist"


def file_id(domain: str, relative_path: str) -> str:
    return hashlib.sha1(f"{domain}-{relative_path}".encode()).hexdigest()


def backup_file_path(root: Path, fid: str) -> Path:
    flat = root / fid
    if flat.is_file():
        return flat
    return root / fid[:2] / fid


def write_plist(path: Path, data: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("wb") as f:
        plistlib.dump(data, f, fmt=plistlib.FMT_BINARY)


def patch_fmip_state(path: Path) -> bool:
    if not path.is_file():
        return False
    with path.open("rb") as f:
        data = plistlib.load(f)
    data["fmipActive"] = 0
    data["fmipLostModeType"] = 0
    with path.open("wb") as f:
        plistlib.dump(data, f, fmt=plistlib.FMT_BINARY)
    return True


def upsert_manifest_file(
    conn: sqlite3.Connection,
    domain: str,
    relative_path: str,
    flags: int,
    template_row: tuple,
) -> str:
    fid = file_id(domain, relative_path)
    _template_fid, _d, _r, _f, template_blob = template_row
    conn.execute(
        """
        INSERT OR REPLACE INTO Files (fileID, domain, relativePath, flags, file)
        VALUES (?, ?, ?, ?, ?)
        """,
        (fid, domain, relative_path, flags, bytes(template_blob)),
    )
    return fid


def patch_backup_root(root: Path) -> int:
    db_path = root / "Manifest.db"
    if not db_path.is_file():
        print(f"Missing Manifest.db under {root}", file=sys.stderr)
        return 1

    conn = sqlite3.connect(db_path)
    template = conn.execute(
        "SELECT fileID, domain, relativePath, flags, file FROM Files WHERE relativePath = ? LIMIT 1",
        (FMIP_REL,),
    ).fetchone()
    if not template:
        print(f"Backup has no {FMIP_REL} — cannot patch FMI", file=sys.stderr)
        return 2

    fmip_path = backup_file_path(root, template[0])
    if not fmip_path.is_file():
        write_plist(
            fmip_path,
            {"fmipActive": 0, "fmipLostModeType": 0},
        )
        print(f"Created missing {FMIP_REL} (fmipActive=0)")
    elif patch_fmip_state(fmip_path):
        print(f"Patched {FMIP_REL} (fmipActive=0)")
    else:
        print(f"Warning: could not patch {FMIP_REL} at {fmip_path}", file=sys.stderr)

    fmi_status = {
        "status": "off",
        "fmi.status": "off",
        "deviceFindMyEnabled": False,
        "fmipActive": 0,
    }
    status_bytes_path = root / "_fmi_status_device.plist.tmp"
    write_plist(status_bytes_path, fmi_status)
    size = status_bytes_path.stat().st_size
    fid = upsert_manifest_file(conn, FMI_DOMAIN, FMI_STATUS_REL, template[3], template)
    dest = root / fid[:2] / fid
    dest.parent.mkdir(parents=True, exist_ok=True)
    status_bytes_path.replace(dest)
    conn.commit()
    conn.close()
    print(f"Wrote {FMI_STATUS_REL} → {dest} (fileID {fid[:12]}…)")
    return 0


def main() -> int:
    if len(sys.argv) != 2:
        print(f"Usage: {sys.argv[0]} <PrebuiltBackup-dir-or-zip>", file=sys.stderr)
        return 64
    target = Path(sys.argv[1]).resolve()
    if target.suffix.lower() == ".zip":
        import shutil
        import tempfile
        import zipfile

        tmp = Path(tempfile.mkdtemp(prefix="hide-backup-fmi-"))
        try:
            with zipfile.ZipFile(target) as zf:
                zf.extractall(tmp)
            rc = patch_backup_root(tmp)
            if rc != 0:
                return rc
            out = target.with_suffix(".fmi-patched.zip")
            shutil.make_archive(str(out.with_suffix("")), "zip", tmp)
            # make_archive adds .zip
            patched = Path(str(out.with_suffix("")) + ".zip")
            patched.replace(target)
            print(f"Repacked {target}")
            return 0
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
    if target.is_dir():
        return patch_backup_root(target)
    print(f"Not found: {target}", file=sys.stderr)
    return 66


if __name__ == "__main__":
    raise SystemExit(main())