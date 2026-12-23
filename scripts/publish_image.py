#!/usr/bin/env python3
"""Publish one boot image, keeping the latest three distinct builds per variant."""

import argparse
import hashlib
from pathlib import Path
import re
import shutil
from tempfile import TemporaryDirectory


KEEP = 3
ARCHIVE = re.compile(r"build-(\d{8,})-([0-9a-f]{64})\.img")


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def publish_image(source: Path, current: Path) -> None:
    history = current.parent / "history"
    if current.is_symlink() or history.is_symlink():
        raise ValueError("Refusing to replace a linked image or rotate a linked history")
    if not source.is_file() or not source.stat().st_size:
        raise ValueError(f"Missing or empty boot image: {source}")

    history.mkdir(exist_ok=True)
    versions = []
    for path in history.iterdir():
        match = ARCHIVE.fullmatch(path.name)
        if match and not path.is_symlink() and path.is_file():
            if digest(path) != match[2]:
                raise ValueError(f"History checksum mismatch: {path}")
            versions.append((int(match[1]), match[2], path))
    versions.sort(reverse=True)

    # Stage on the destination filesystem so each replacement is atomic across WSL mounts.
    with TemporaryDirectory(dir=current.parent, prefix=".publish-") as tmp:
        staged = Path(tmp) / "new.img"
        shutil.copyfile(source, staged)
        new_hash = digest(staged)
        if current.is_file() and current.stat().st_size:
            old_hash = digest(current)
            if old_hash != new_hash:
                number = versions[0][0] + 1 if versions else 1
                archived = history / f"build-{number:08d}-{old_hash}.img"
                previous = Path(tmp) / "previous.img"
                shutil.copy2(current, previous)
                previous.replace(archived)
                versions.insert(0, (number, old_hash, archived))
        staged.replace(current)

    # A rebuild of an older version promotes it back to current, freeing its slot.
    kept = {new_hash}
    for _, checksum, path in versions:
        if checksum in kept or len(kept) >= KEEP:
            path.unlink()
            print(f"Removed archived image: {path.name}")
        else:
            kept.add(checksum)
    print(f"Boot images retained: {len(kept)}/{KEEP} (including current)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("current", type=Path)
    args = parser.parse_args()
    publish_image(args.source, args.current)
