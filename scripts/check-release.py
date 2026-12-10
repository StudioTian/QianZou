"""Require a complete release before writing the checksums uploaded to GitHub."""
from hashlib import sha256
from pathlib import Path
import sys

version, directory = sys.argv[1:]
root = Path(directory)
formats = {"windows": ("portable.zip", "setup.exe"), "macos": ("portable.zip", "setup.dmg"),
           "linux": ("portable.AppImage", "setup.deb", "setup.rpm")}
expected = {f"QianZou-{version}-{os}-{arch}-{suffix}" for os, suffixes in formats.items()
            for arch in ("arm64", "x64") for suffix in suffixes}
actual = {p.name for p in root.iterdir()}
if actual != expected:
    sys.exit(f"Missing assets: {sorted(expected-actual)}; unexpected: {sorted(actual-expected)}")
with (root / "SHA256SUMS.txt").open("w", encoding="ascii", newline="\n") as output:
    for name in sorted(expected):
        if not (root / name).is_file() or not (root / name).stat().st_size:
            sys.exit(f"Empty or invalid asset: {name}")
        digest = sha256()
        with (root / name).open("rb") as asset:
            for block in iter(lambda: asset.read(1024 * 1024), b""):
                digest.update(block)
        output.write(f"{digest.hexdigest()}  {name}\n")
