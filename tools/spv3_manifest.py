#!/usr/bin/env python3
"""SPV3.4 signed content manifest generator & verifier (stdlib only).

Subcommands:
    python tools/spv3_manifest.py keygen --out spv3_content.key
    python tools/spv3_manifest.py build --source-dir staging/ --revision r1 --key spv3_content.key --out-dir release/ [--compress]
    python tools/spv3_manifest.py verify --manifest release/manifest.json --sig release/manifest.json.sig --pubkey ed25519:<hex>
"""

import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import sys
import zlib

MAX_FILE_BYTES = 2 * 1024 * 1024 * 1024  # GitHub Releases 2 GiB per-asset limit
MAX_MANIFEST_FILES = 256
SAFE_PATH_RE = re.compile(r"^[A-Za-z0-9._+\-/]+$")
SAFE_ASSET_RE = re.compile(r"^[A-Za-z0-9._+\-]+$")
SAFE_REV_RE = re.compile(r"^[A-Za-z0-9._+\-]+$")
RESERVED_NAMES = frozenset({
    "spv34_hashes.txt",
    "spv34_installed.txt",
    "spv34_content_rev.txt",
})

# ---------- Pure-Python RFC 8032 Ed25519 (matches monocypher-ed25519.c)

_P = 2**255 - 19
_L = 2**252 + 27742317777372353535851937790883648493
_D = (-121665 * pow(121666, _P - 2, _P)) % _P
_I = pow(2, (_P - 1) // 4, _P)
_ZERO = (0, 1, 1, 0)


def _ed_recover_x(y: int, sign: int):
    if y >= _P:
        return None
    x2 = (y * y - 1) * pow(_D * y * y + 1, _P - 2, _P) % _P
    if x2 == 0:
        return None if sign else 0
    x = pow(x2, (_P + 3) // 8, _P)
    if (x * x - x2) % _P != 0:
        x = (x * _I) % _P
    if (x * x - x2) % _P != 0:
        return None
    if (x & 1) != sign:
        x = _P - x
    return x


_BY = (4 * pow(5, _P - 2, _P)) % _P
_BX = _ed_recover_x(_BY, 0)
_BASE = (_BX, _BY, 1, (_BX * _BY) % _P)


def _ed_add(p1, p2):
    x1, y1, z1, t1 = p1
    x2, y2, z2, t2 = p2
    a = ((y1 - x1) * (y2 - x2)) % _P
    b = ((y1 + x1) * (y2 + x2)) % _P
    c = (t1 * 2 * _D * t2) % _P
    d = (z1 * 2 * z2) % _P
    e = (b - a) % _P
    f = (d - c) % _P
    g = (d + c) % _P
    h = (b + a) % _P
    return ((e * f) % _P, (g * h) % _P, (f * g) % _P, (e * h) % _P)


def _ed_mul(pt, scalar: int):
    acc = _ZERO
    cur = pt
    k = scalar
    while k > 0:
        if k & 1:
            acc = _ed_add(acc, cur)
        cur = _ed_add(cur, cur)
        k >>= 1
    return acc


def _ed_encode(pt) -> bytes:
    x, y, z, _ = pt
    zi = pow(z, _P - 2, _P)
    ax = (x * zi) % _P
    ay = (y * zi) % _P
    return (ay | ((ax & 1) << 255)).to_bytes(32, "little")


def _ed_decode(data: bytes):
    if len(data) != 32:
        return None
    val = int.from_bytes(data, "little")
    y = val & ((1 << 255) - 1)
    sign = (val >> 255) & 1
    x = _ed_recover_x(y, sign)
    if x is None:
        return None
    return (x, y, 1, (x * y) % _P)


def _clamp_scalar(digest_low: bytes) -> int:
    a = bytearray(digest_low)
    a[0] &= 248
    a[31] &= 127
    a[31] |= 64
    return int.from_bytes(a, "little")


def ed25519_public_from_seed(seed: bytes) -> bytes:
    if len(seed) != 32:
        raise ValueError("Ed25519 seed must be 32 bytes")
    h = hashlib.sha512(seed).digest()
    return _ed_encode(_ed_mul(_BASE, _clamp_scalar(h[:32])))


def ed25519_sign(seed: bytes, message: bytes) -> bytes:
    if len(seed) != 32:
        raise ValueError("Ed25519 seed must be 32 bytes")
    h = hashlib.sha512(seed).digest()
    a = _clamp_scalar(h[:32])
    prefix = h[32:]
    pub = _ed_encode(_ed_mul(_BASE, a))
    r = int.from_bytes(hashlib.sha512(prefix + message).digest(), "little") % _L
    r_enc = _ed_encode(_ed_mul(_BASE, r))
    k = int.from_bytes(hashlib.sha512(r_enc + pub + message).digest(), "little") % _L
    s = (r + k * a) % _L
    return r_enc + s.to_bytes(32, "little")


def ed25519_verify(pub: bytes, message: bytes, sig: bytes) -> bool:
    if len(pub) != 32 or len(sig) != 64:
        return False
    r_enc = sig[:32]
    s = int.from_bytes(sig[32:], "little")
    if s >= _L:
        return False
    a_pt = _ed_decode(pub)
    r_pt = _ed_decode(r_enc)
    if a_pt is None or r_pt is None:
        return False
    k = int.from_bytes(hashlib.sha512(r_enc + pub + message).digest(), "little") % _L
    lhs = _ed_encode(_ed_mul(_BASE, s))
    rhs = _ed_encode(_ed_add(r_pt, _ed_mul(a_pt, k)))
    return lhs == rhs


# ---------- Helpers

def parse_pubkey_text(text: str) -> bytes:
    clean = text.strip()
    if not clean.startswith("ed25519:") or len(clean) != 8 + 64:
        raise ValueError("Public key must be formatted as ed25519:<64 hex chars>")
    return bytes.fromhex(clean[8:])


def parse_sig_text(text: str) -> bytes:
    clean = text.strip()
    if not clean.startswith("ed25519="):
        raise ValueError("Signature must start with ed25519=")
    raw = base64.b64decode(clean[8:], validate=True)
    if len(raw) != 64:
        raise ValueError("Signature must decode to 64 bytes")
    return raw


def format_sig(sig: bytes) -> str:
    return "ed25519=" + base64.b64encode(sig).decode("ascii") + "\n"


def validate_rel_path(rel: str) -> None:
    if not rel or len(rel) >= 160 or rel.startswith("/") or rel.endswith("/"):
        raise ValueError(f"Unsafe manifest path: {rel!r}")
    if not SAFE_PATH_RE.fullmatch(rel):
        raise ValueError(f"Disallowed characters in manifest path: {rel!r}")
    parts = rel.split("/")
    for part in parts:
        if not part or part in (".", ".."):
            raise ValueError(f"Invalid path segment in manifest path: {rel!r}")
    lower = rel.lower()
    if lower in RESERVED_NAMES or lower.endswith(".part") or parts[-1].startswith(".spv3_update_"):
        raise ValueError(f"Reserved filename in manifest path: {rel!r}")


def sha256_file(path: Path) -> tuple[str, int]:
    h = hashlib.sha256()
    total = 0
    with path.open("rb") as f:
        while True:
            chunk = f.read(1 << 20)
            if not chunk:
                break
            total += len(chunk)
            if total > MAX_FILE_BYTES:
                raise ValueError(f"File exceeds 2 GiB GitHub asset limit: {path}")
            h.update(chunk)
    return h.hexdigest(), total


def write_deflated_raw(src: Path, dst: Path) -> int:
    comp = zlib.compressobj(level=9, method=zlib.DEFLATED, wbits=-15)
    total = 0
    with src.open("rb") as fin, dst.open("wb") as fout:
        while True:
            chunk = fin.read(1 << 20)
            if not chunk:
                break
            out = comp.compress(chunk)
            if out:
                fout.write(out)
                total += len(out)
        tail = comp.flush()
        if tail:
            fout.write(tail)
            total += len(tail)
    if total > MAX_FILE_BYTES:
        raise ValueError(f"Compressed asset exceeds 2 GiB limit: {dst}")
    return total


def cmd_keygen(args: argparse.Namespace) -> int:
    out_path = Path(args.out)
    if out_path.exists() and not args.force:
        raise SystemExit(f"Refusing to overwrite existing key file: {out_path} (pass --force)")
    seed = secrets.token_bytes(32)
    pub = ed25519_public_from_seed(seed)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(seed.hex() + "\n", encoding="utf-8", newline="\n")
    try:
        os.chmod(out_path, 0o600)
    except OSError:
        pass
    print(f"ed25519:{pub.hex()}")
    return 0


def cmd_build(args: argparse.Namespace) -> int:
    src_dir = Path(args.source_dir).resolve()
    out_dir = Path(args.out_dir).resolve()
    key_path = Path(args.key)
    rev = args.revision.strip()

    if not src_dir.is_dir():
        raise SystemExit(f"Source directory not found: {src_dir}")
    if not rev or len(rev) >= 64 or not SAFE_REV_RE.fullmatch(rev):
        raise SystemExit(f"Invalid revision tag: {rev!r}")
    seed = bytes.fromhex(key_path.read_text(encoding="utf-8").strip())
    if len(seed) != 32:
        raise SystemExit("Private key file must contain 32-byte hex seed")
    pub = ed25519_public_from_seed(seed)

    out_dir.mkdir(parents=True, exist_ok=True)
    entries = []
    seen_assets = set()
    files = sorted(p for p in src_dir.rglob("*") if p.is_file())
    if not files:
        raise SystemExit(f"No files found in {src_dir}")
    if len(files) > MAX_MANIFEST_FILES:
        raise SystemExit(f"Too many files ({len(files)} > {MAX_MANIFEST_FILES})")

    for file_path in files:
        rel = file_path.relative_to(src_dir).as_posix()
        validate_rel_path(rel)
        digest, size = sha256_file(file_path)
        asset_base = rel.replace("/", "__")
        encoding = "deflate" if args.compress else "raw"
        asset = asset_base + (".zraw" if args.compress else "")
        if len(asset) >= 160 or not SAFE_ASSET_RE.fullmatch(asset):
            raise SystemExit(f"Invalid generated asset name: {asset!r}")
        if asset in seen_assets or asset in ("manifest.json", "manifest.json.sig"):
            raise SystemExit(f"Asset name collision: {asset!r}")
        seen_assets.add(asset)

        dst_asset = out_dir / asset
        if args.compress:
            write_deflated_raw(file_path, dst_asset)
        else:
            shutil.copy2(file_path, dst_asset)

        entries.append({
            "path": rel,
            "asset": asset,
            "size": size,
            "sha256": digest,
            "encoding": encoding,
        })

    manifest_obj = {
        "schema": 1,
        "revision": rev,
        "files": entries,
    }
    manifest_bytes = (json.dumps(manifest_obj, indent=2) + "\n").encode("utf-8")
    sig = ed25519_sign(seed, manifest_bytes)
    if not ed25519_verify(pub, manifest_bytes, sig):
        raise SystemExit("Internal error: generated signature failed self-verification")

    (out_dir / "manifest.json").write_bytes(manifest_bytes)
    (out_dir / "manifest.json.sig").write_text(format_sig(sig), encoding="utf-8", newline="\n")
    print(f"Built {len(entries)} file(s) for revision {rev} -> {out_dir}")
    print(f"Public key: ed25519:{pub.hex()}")
    return 0


def cmd_verify(args: argparse.Namespace) -> int:
    manifest_bytes = Path(args.manifest).read_bytes()
    sig_text = Path(args.sig).read_text(encoding="utf-8")
    pub = parse_pubkey_text(args.pubkey)
    sig = parse_sig_text(sig_text)
    if not ed25519_verify(pub, manifest_bytes, sig):
        print("INVALID signature", file=sys.stderr)
        return 1
    obj = json.loads(manifest_bytes.decode("utf-8"))
    if obj.get("schema") != 1 or not isinstance(obj.get("files"), list):
        print("INVALID manifest schema", file=sys.stderr)
        return 1
    for entry in obj["files"]:
        validate_rel_path(entry["path"])
        if not SAFE_ASSET_RE.fullmatch(entry["asset"]):
            raise SystemExit(f"Unsafe asset name: {entry['asset']!r}")
        if entry.get("encoding", "raw") not in ("raw", "deflate"):
            raise SystemExit(f"Unsupported encoding: {entry.get('encoding')!r}")
    print(f"OK revision={obj.get('revision')} files={len(obj['files'])}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="SPV3.4 signed content manifest tool")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_key = sub.add_parser("keygen", help="Generate an Ed25519 signing keypair")
    p_key.add_argument("--out", required=True, help="Output private key seed file")
    p_key.add_argument("--force", action="store_true", help="Overwrite existing key file")
    p_key.set_defaults(func=cmd_keygen)

    p_build = sub.add_parser("build", help="Build and sign manifest.json + release assets")
    p_build.add_argument("--source-dir", required=True, help="Directory of files to package")
    p_build.add_argument("--revision", required=True, help="Revision / release tag string")
    p_build.add_argument("--key", required=True, help="Private key seed file from keygen")
    p_build.add_argument("--out-dir", required=True, help="Output directory for GitHub release assets")
    p_build.add_argument("--compress", action="store_true", help="Store assets as raw deflate (.zraw)")
    p_build.set_defaults(func=cmd_build)

    p_ver = sub.add_parser("verify", help="Verify manifest.json signature and schema")
    p_ver.add_argument("--manifest", required=True)
    p_ver.add_argument("--sig", required=True)
    p_ver.add_argument("--pubkey", required=True)
    p_ver.set_defaults(func=cmd_verify)

    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
