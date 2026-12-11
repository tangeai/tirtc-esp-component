#!/usr/bin/env python3
"""Print the sdkconfig lines a TiRTC package needs, read from its contract.

    python tools/contract_sdkconfig.py --line 6.0 --target esp32c3 > sdkconfig.contract
    idf.py -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.contract" set-target esp32c3
    python tools/contract_sdkconfig.py --table      # every line and chip, as Markdown

These are the settings the component's build check compares; it stops and
lists the same lines when a project does not have them.
"""

import argparse
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1] / "tirtc"
FIXED = ["CONFIG_FREERTOS_HZ=1000",
         "# CONFIG_FREERTOS_USE_TRACE_FACILITY is not set",
         "# CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS is not set"]


def settings(contract, entry):
    # The values that pick this package among several for one chip come first.
    found = dict(entry.get("when", {}))
    for table in ("libc_config", "memory_config", "atomic_config", "crypto_config"):
        found.update(contract.get(table, {}))
    return [f"# {key} is not set" if value == "n" else f"{key}={value}" for key, value in found.items()]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--line", help="ESP-IDF line, e.g. 6.1")
    parser.add_argument("--target", help="package key in packages.json: the chip, or e.g. esp32p4_rev1")
    parser.add_argument("--table", action="store_true", help="print a Markdown table of every package")
    args = parser.parse_args(argv)
    lines = json.loads((ROOT / "packages.json").read_text(encoding="utf-8"))["lines"]

    if args.table:
        print("| ESP-IDF | Package | Settings besides `CONFIG_FREERTOS_HZ=1000` |")
        print("| --- | --- | --- |")
        for line, line_entry in lines.items():
            for key, entry in line_entry["packages"].items():
                contract = json.loads((ROOT / entry["contract"]).read_text(encoding="utf-8"))
                print(f"| {line} | {key} | " + "<br>".join(f"`{s}`" for s in settings(contract, entry)) + " |")
        return 0

    if not args.line or not args.target:
        parser.error("--line and --target, or --table")
    entry = lines.get(args.line, {}).get("packages", {}).get(args.target)
    if not entry:
        raise SystemExit(f"no TiRTC package for {args.target} on ESP-IDF {args.line}")
    contract = json.loads((ROOT / entry["contract"]).read_text(encoding="utf-8"))
    print(f"# TiRTC {contract['sdk_version']}, {args.target}, ESP-IDF {args.line}")
    print("\n".join(settings(contract, entry) + FIXED))
    return 0


if __name__ == "__main__":
    sys.exit(main())
