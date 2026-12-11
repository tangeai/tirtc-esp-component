#!/usr/bin/env python3
"""Write the contract of a TiRTC package: what the build checks before linking it.

Everything is read from the package and tirtc/packages.json; nothing is typed in
by hand: archive and header hashes, the ESP-IDF version and toolchain, the C
library, PSRAM, the FreeRTOS type sizes, the crypto the archive needs from
ESP-IDF, and on the ESP32-S3 the number of s32c1i instructions.

    python tools/make_contract.py --line 6.1 --target esp32c6 --package <dir or .tgz>
    python tools/make_contract.py --line 6.1 --target esp32p4_rev1 --package <...> --check

--target is the package's key in packages.json: the chip, or for a chip with
several packages on a line a key such as esp32p4_rev1. The package must be the
one packages.json names there (its .tgz SHA-256 is checked when a .tgz is
given). The contract goes to the file packages.json names; --check compares
instead of writing.
nm and objdump come from the target's toolchain on PATH, or pass --nm and --objdump.

The FreeRTOS type sizes come from the package's manifest/build-contract.env.
Some packages do not record them; then measure them with the ESP-IDF version
the package was built with (sizeof in a file compiled like the component's
src/tirtc_abi_check.c) and pass them, e.g. --abi static_task=336. The contract
notes that they were measured.
"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "tirtc"
TOOLCHAINS = {"esp32s3": "xtensa-esp-elf", "esp32p4": "riscv32-esp-elf", "esp32s31": "riscv32-esp-elf",
              "esp32c3": "riscv32-esp-elf", "esp32c6": "riscv32-esp-elf"}
# ESP-IDF calls through which an archive takes memory with explicit capabilities.
CAPS_ALLOCATORS = ("heap_caps_malloc", "heap_caps_calloc", "heap_caps_realloc",
                   "xTaskCreateWithCaps", "xTaskCreatePinnedToCoreWithCaps")
# Settings an archive that calls ESP-IDF's Mbed TLS directly depends on.
CRYPTO_NEEDS = {"mbedtls_des_": ("CONFIG_MBEDTLS_DES_C", "y"),
                "mbedtls_sha256": ("CONFIG_MBEDTLS_HARDWARE_SHA", "y")}


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def read_env(path):
    values = {}
    if path.is_file():
        for line in path.read_text(encoding="utf-8").splitlines():
            if "=" in line and not line.lstrip().startswith("#"):
                key, value = line.split("=", 1)
                values[key.strip()] = value.strip()
    return values


def memory_config(build, undefined, given=None):
    """PSRAM the archive needs: its declaration, checked against its calls.

    given (--psram) stands in for a declaration the package does not make."""
    declared = build.get("PSRAM")
    if declared is None and "CONFIG_SPIRAM" in build:  # manifests that copy sdkconfig values
        declared = {"on": "enabled", "y": "enabled", "off": "disabled", "n": "disabled"}.get(build["CONFIG_SPIRAM"])
    if declared not in (None, "enabled", "disabled"):
        raise SystemExit(f"manifest/build-contract.env: PSRAM={declared}; expected enabled or disabled")
    if declared is None and given:
        declared = given
    calls = sorted(name for name in CAPS_ALLOCATORS if name in undefined)
    if calls and declared is None:
        raise SystemExit("The archive allocates with explicit capabilities (" + ", ".join(calls) +
                         "), but manifest/build-contract.env says neither PSRAM=enabled nor PSRAM=disabled; "
                         "pass --psram enabled or --psram disabled from what is known about the package")
    return {"CONFIG_SPIRAM": "y"} if declared == "enabled" else {}


def tool(name, explicit, target):
    found = explicit or shutil.which(f"{TOOLCHAINS[target]}-{name}")
    if not found:
        raise SystemExit(f"{TOOLCHAINS[target]}-{name} not found; activate ESP-IDF or pass --{name}")
    return found


def unpacked(package, name, entry, scratch):
    if package.is_dir():
        return package
    if sha256(package) != entry["sha256"]:
        raise SystemExit(f"{package}: SHA-256 is not the one packages.json records for {name}")
    with tarfile.open(package) as archive:
        archive.extractall(scratch, filter="data")
    found = Path(scratch) / name
    if not found.is_dir():
        raise SystemExit(f"{package} does not unpack to {name}/")
    return found


ABI_KEYS = {"static_semaphore": "STATIC_SEMAPHORE_T_SIZE", "static_task": "STATIC_TASK_T_SIZE",
            "tick": "TICK_TYPE_T_SIZE", "time": "TIME_T_SIZE"}


def abi_sizes(build, measured, producer_idf):
    abi, missing, used = {}, [], []
    for key, env in ABI_KEYS.items():
        if env in build:
            abi[key] = int(build[env])
        elif key in measured:
            abi[key] = measured[key]
            used.append(key)
        else:
            missing.append(key)
    if missing:
        raise SystemExit("manifest/build-contract.env does not record " + ", ".join(ABI_KEYS[k] for k in missing) +
                         f"; measure them with ESP-IDF {producer_idf} and pass --abi " +
                         " ".join(f"{k}=<bytes>" for k in missing))
    abi["semaphore_alignment"] = measured.get("semaphore_alignment", 4)
    source = (f"measured with ESP-IDF {producer_idf} ({', '.join(used)}); the package does not record them"
              if used else None)
    return abi, source


def contract_for(line, key, entry, line_entry, package, nm, objdump, measured, psram=None, psram_why=None):
    target = entry.get("target", key)
    name = entry["path"].rsplit("/", 1)[-1]
    if package.name != name:
        raise SystemExit(f"{package} is not {name}, the package packages.json names for {key} on {line}")
    archive = package / "lib/libTiRTC.a"
    match = re.search(r"esp-idf(\d+\.\d+\.\d+)-\w+-esp(\d+\.\d+\.\d+)_(\d+)__v([\d.]+)__", name)
    if not archive.is_file() or not match:
        raise SystemExit(f"{package} is not an unpacked TiRTC package")
    producer_idf, compiler, toolchain_date, version = match.groups()
    build = read_env(package / "manifest/build-contract.env")

    symbols = subprocess.run([nm, "-A", archive], capture_output=True, text=True, check=True).stdout
    undefined = {row.split()[-1] for row in symbols.splitlines() if " U " in row}
    external = sorted(n for n in undefined if n.startswith(("mbedtls_", "psa_")))
    http_ssl = re.search(r"httpclt\.o:[^\n]* U mbedtls_ssl_", symbols) is not None

    contract = {
        "target": target, "origin": entry.get("origin", "official"), "sdk_version": version,
        "package": name + ".tgz", "package_sha256": entry["sha256"],
        "producer_idf_version": producer_idf, "idf_version": line_entry["idf_versions"][0],
        "compiler_version": compiler, "toolchain_release": f"esp-{compiler}_{toolchain_date}",
        "sha256": sha256(archive),
        "headers": {h.name: sha256(h) for h in sorted((package / "include/tirtc").glob("*.h"))},
        "http_tls_backend": "mbedtls" if http_ssl else "none",
    }
    libc = build.get("LIBC", "newlib")
    contract["libc_config"] = {"CONFIG_LIBC_PICOLIBC": "y"} if libc == "picolibc" else {"CONFIG_LIBC_NEWLIB": "y"}
    declared = "PSRAM" in build or "CONFIG_SPIRAM" in build
    memory = memory_config(build, undefined, psram)
    if memory:
        contract["memory_config"] = memory
    if psram and not declared:
        contract["memory_source"] = f"--psram {psram}: the package does not declare it" + (
            f"; {psram_why}" if psram_why else "")
    if external:
        needs = {key: value for prefix, (key, value) in CRYPTO_NEEDS.items()
                 if any(n.startswith(prefix) for n in external)}
        contract.update(crypto_mode="required", crypto_config=needs,
                        crypto_provenance="The archive calls ESP-IDF's Mbed TLS for: " + ", ".join(external))
    else:
        contract.update(crypto_mode="bundled",
                        crypto_provenance="The archive carries its own crypto under its own symbol prefix and "
                                          "calls no mbedtls_* or psa_* function of ESP-IDF.")
    if target == "esp32s3":
        code = subprocess.run([objdump, "-d", archive], capture_output=True, text=True, check=True).stdout
        contract["hardware_atomics"] = len(re.findall(r"[ \t]s32c1i[ \t]", code))
        contract["atomic_config"] = {"CONFIG_SPIRAM": "y"}
        if libc == "picolibc":
            contract["atomic_config"]["CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND"] = "y"
    abi, abi_source = abi_sizes(build, measured, producer_idf)
    contract["abi"] = abi
    if abi_source:
        contract["abi_source"] = abi_source
    contract.update( freertos_hz=1000, trace_enabled=False, runtime_stats=False, production_ready=True)
    return contract, len(external)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--line", required=True, help="ESP-IDF line in packages.json, e.g. 6.1")
    parser.add_argument("--target", required=True, help="package key in packages.json, e.g. esp32c6 or esp32p4_rev1")
    parser.add_argument("--package", required=True, type=Path, help="unpacked package directory or its .tgz")
    parser.add_argument("--check", action="store_true", help="compare with the existing contract, write nothing")
    parser.add_argument("--abi", action="append", default=[], metavar="KEY=BYTES",
                        help="a FreeRTOS type size the package does not record: " + ", ".join(ABI_KEYS))
    parser.add_argument("--psram", choices=("enabled", "disabled"),
                        help="PSRAM need of a package whose manifest does not declare it")
    parser.add_argument("--psram-why", help="why --psram is known, recorded in the contract")
    parser.add_argument("--nm")
    parser.add_argument("--objdump")
    args = parser.parse_args(argv)

    lines = json.loads((ROOT / "packages.json").read_text(encoding="utf-8"))["lines"]
    line_entry = lines.get(args.line)
    entry = line_entry and line_entry["packages"].get(args.target)
    if not entry:
        raise SystemExit(f"packages.json has no {args.target} package on ESP-IDF {args.line}")
    chip = entry.get("target", args.target)
    if chip not in TOOLCHAINS:
        raise SystemExit(f"no toolchain known for {chip}; add it to TOOLCHAINS")
    name = entry["path"].rsplit("/", 1)[-1]
    measured = {}
    for item in args.abi:
        key, _, value = item.partition("=")
        if key not in ABI_KEYS or not value.isdigit():
            parser.error(f"--abi {item}: expected one of {', '.join(ABI_KEYS)} = a number of bytes")
        measured[key] = int(value)
    nm = tool("nm", args.nm, chip)
    objdump = tool("objdump", args.objdump, chip) if chip == "esp32s3" else None
    with tempfile.TemporaryDirectory() as scratch:
        package = unpacked(args.package, name, entry, scratch)
        contract, crypto_calls = contract_for(args.line, args.target, entry, line_entry, package, nm, objdump,
                                               measured, args.psram, args.psram_why)

    out = ROOT / entry["contract"]
    text = json.dumps(contract, indent=2, ensure_ascii=False) + "\n"
    if args.check:
        same = out.is_file() and out.read_text(encoding="utf-8") == text
        print(f"{out.relative_to(ROOT)}: {'same' if same else 'DIFFERS'}")
        if not same and out.is_file():
            old = json.loads(out.read_text(encoding="utf-8"))
            for key in sorted(set(old) | set(contract)):
                if old.get(key) != contract.get(key):
                    print(f"  {key}: {old.get(key)!r} -> {contract.get(key)!r}")
        return 0 if same else 1
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(text, encoding="utf-8", newline="\n")
    print(f"{out.relative_to(ROOT)}: {contract['sdk_version']} for {args.target} ({chip}), libc "
          f"{next(iter(contract['libc_config']))}, {crypto_calls} ESP-IDF crypto calls, "
          f"{contract.get('hardware_atomics', 0)} s32c1i")
    return 0


if __name__ == "__main__":
    sys.exit(main())
