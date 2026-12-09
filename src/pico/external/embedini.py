#!/usr/bin/env python3
"""Embed a compact INI configuration with an optional local overlay."""

import argparse
from pathlib import Path


def read_ini(path):
    sections = {}
    fields = None
    for number, line in enumerate(path.read_text(encoding="utf-8").split("\n"), 1):
        line = line.strip(" \t\r")
        if not line or line.startswith(("#", ";")):
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1]
            if section and section not in sections:
                fields = sections.setdefault(section, {})
                continue
        elif fields is not None and "=" in line:
            key, value = (part.strip(" \t") for part in line.split("=", 1))
            if key and key not in fields:
                fields[key] = value
                continue
        raise ValueError(f"{path}:{number}: invalid or duplicate INI entry")
    return sections


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--overlay", type=Path)
    args = parser.parse_args()
    sections = read_ini(args.input)
    if args.overlay:
        for section, fields in read_ini(args.overlay).items():
            sections.setdefault(section, {}).update(fields)

    lines = []
    for section, fields in sections.items():
        lines.append(f"[{section}]\n")
        lines.extend(f"{key}={value}\n" for key, value in fields.items())
    data = "".join(lines).encode("utf-8") + b"\0"
    header = [
        "#pragma once\n#include <stdint.h>\n\n",
        f"static constexpr uint16_t DEFAULT_GATAS_CONFIG_SIZE = {len(data)};\n",
        "static constexpr uint8_t DEFAULT_GATAS_CONFIG[] = {\n",
    ]
    for offset in range(0, len(data), 20):
        header.append("    " + ",".join(f"0x{byte:02X}" for byte in data[offset:offset + 20]) + ",\n")
    header.append("};\n")
    args.output.write_text("".join(header), encoding="utf-8")


if __name__ == "__main__":
    main()
