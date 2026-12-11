#!/usr/bin/env python3
"""Copy official TiRTC archives into the component so it builds without a download.

The component looks for tirtc/lib/<IDF line>/<chip>/libTiRTC.a first (see
tirtc/cmake/tirtc_package.cmake). This tool fills that tree from official packages
you already have, unpacked or as .tgz, and checks every archive against its
contract. Packages are used as published: nothing is rebuilt or edited.

    python tools/stage_libs.py --from <folder>              # every package found there
    python tools/stage_libs.py --from <folder> --line 6.1   # one ESP-IDF line
    python tools/stage_libs.py --clean                      # remove tirtc/lib/

<folder> holds <package>/ directories (lib/libTiRTC.a inside) or <package>.tgz files.
"""

import argparse
import hashlib
import json
import shutil
import sys
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "tirtc"


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def find_package(folders, name, tgz_sha256, scratch):
    """Return the unpacked package directory, or None."""
    for folder in folders:
        unpacked = folder / name
        if (unpacked / "lib/libTiRTC.a").is_file():
            return unpacked
        archive = folder / f"{name}.tgz"
        if archive.is_file():
            if sha256(archive) != tgz_sha256:
                # Same name, another build: look in the other folders.
                print(f"skipped {archive}: SHA-256 differs from packages.json", file=sys.stderr)
                continue
            with tarfile.open(archive, "r:gz") as bundle:
                top = {member.name.split("/", 1)[0] for member in bundle.getmembers()}
                if top != {name}:
                    raise SystemExit(f"{archive}: unexpected top-level entries {sorted(top)}")
                bundle.extractall(scratch, filter="data")
            return Path(scratch) / name
    return None


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--from", dest="folders", action="append", default=[], type=Path,
                        help="folder with unpacked packages or .tgz files; repeatable")
    parser.add_argument("--line", action="append", help="ESP-IDF line to stage, e.g. 6.1; repeatable (default: all)")
    parser.add_argument("--clean", action="store_true", help="remove lib/ first")
    parser.add_argument("--require-all", action="store_true", help="fail when a package of a selected line is missing")
    args = parser.parse_args(argv)

    if args.clean:
        shutil.rmtree(ROOT / "lib", ignore_errors=True)
    if not args.folders:
        return 0

    catalogue = json.loads((ROOT / "packages.json").read_text(encoding="utf-8"))
    headers = ROOT / "include/tirtc"
    lines = args.line or list(catalogue["lines"])
    staged = missing = 0
    for line in lines:
        if line not in catalogue["lines"]:
            parser.error(f"unknown ESP-IDF line {line}")
        for target, entry in catalogue["lines"][line]["packages"].items():
            name = entry["path"].rsplit("/", 1)[-1]
            contract = json.loads((ROOT / entry["contract"]).read_text(encoding="utf-8"))
            with tempfile.TemporaryDirectory(prefix="tirtc-stage-") as scratch:
                package = find_package(args.folders, name, entry["sha256"], scratch)
                if package is None:
                    missing += 1
                    print(f"missing {line}/{target}: {name}", file=sys.stderr)
                    continue
                library = package / "lib/libTiRTC.a"
                if sha256(library) != contract["sha256"]:
                    raise SystemExit(f"{library}: not the archive of {entry['contract']}")
                for header, expected in contract.get("headers", {}).items():
                    if sha256(package / "include/tirtc" / header) != expected:
                        raise SystemExit(f"{name}: header {header} differs from its contract")
                    if sha256(headers / header) != expected:
                        raise SystemExit(f"include/tirtc/{header} differs from the {name} contract")
                out = ROOT / "lib" / line / target
                out.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(library, out / "libTiRTC.a")
                for info in ("build-info.env", "build-contract.env"):
                    if (package / "manifest" / info).is_file():
                        shutil.copyfile(package / "manifest" / info, out / info)
                staged += 1
                print(f"staged  {line}/{target}: {name}")
    if missing and args.require_all:
        return 1
    print(f"{staged} archive(s) in {ROOT / 'lib'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
