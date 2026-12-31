"""Keep the private AE headers and Rez resources out of the checkout and caches."""
import argparse
import base64
import hashlib
import io
import lzma
import os
from pathlib import Path
import subprocess
import tarfile


# AE SDK 27.0.0 for Mac. Pin the uncompressed archive so xz versions can differ.
DIGEST = "3d18500fb3104746fa944a78286cb61a626b7427dbd236e5d791061725c0ee23"
NAMES = [f"AE_MAC_SDK_{n}" for n in range(1, 6)]


def verify(data):
    digest = hashlib.sha256(data).hexdigest()
    if digest != DIGEST:
        raise ValueError(f"Unexpected AE SDK archive SHA-256 {digest}")


def pack(examples):
    data = io.BytesIO()
    with tarfile.open(fileobj=data, mode="w", format=tarfile.USTAR_FORMAT) as archive:
        for folder in ("Headers", "Resources", "Util"):
            paths = (examples / folder).rglob("*")
            for path in sorted(paths, key=lambda p: p.relative_to(examples).as_posix()):
                if path.suffix not in {".h", ".hpp", ".r"}:
                    continue
                content = path.read_bytes()
                # Keep the bytes and relative path, independent of user, mode and mtime.
                info = tarfile.TarInfo(path.relative_to(examples).as_posix())
                info.size = len(content)
                archive.addfile(info, io.BytesIO(content))
    raw = data.getvalue()
    verify(raw)
    encoded = base64.b64encode(lzma.compress(raw))
    size = (len(encoded) + len(NAMES) - 1) // len(NAMES)
    if size > 48 * 1024:
        raise ValueError("SDK exceeds the configured GitHub secret capacity")
    return dict(zip(NAMES, (encoded[i:i + size] for i in range(0, len(encoded), size)), strict=True))


def restore(destination):
    parts = [os.environ.get(name) for name in NAMES]
    if not all(parts):
        raise ValueError("Missing AE Mac SDK secrets. See the macOS build instructions.")
    raw = lzma.decompress(base64.b64decode("".join(parts), validate=True))
    verify(raw)
    with tarfile.open(fileobj=io.BytesIO(raw), mode="r:") as archive:
        for entry in archive:
            path = destination / entry.name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(archive.extractfile(entry).read())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    upload = commands.add_parser("upload", help="Set the repository secrets with an authenticated GitHub CLI")
    upload.add_argument("examples", type=Path)
    upload.add_argument("--repo", required=True)
    commands.add_parser("restore").add_argument("destination", type=Path)
    args = parser.parse_args()
    if args.command == "upload":
        for name, value in pack(args.examples).items():
            subprocess.run(["gh", "secret", "set", name, "--repo", args.repo], input=value, check=True)
    else:
        restore(args.destination)
