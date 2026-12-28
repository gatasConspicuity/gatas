#!/usr/bin/env python3
"""Embed a compact INI configuration with an optional local overlay."""

import argparse
from pathlib import Path


RECORD_FIELDS = {"clients", "ips", "protocols"}
LIST_FIELDS = {"modules", "defaultPorts", "capabilities"} | RECORD_FIELDS


def valid_name(name):
    return 0 < len(name.encode("utf-8")) <= 127 and all(
        char > " " and char not in "[]=/\\" for char in name
    )


def read_ini(path):
    sections = {}
    fields = None
    for number, line in enumerate(path.read_text(encoding="utf-8").split("\n"), 1):
        line = line.strip(" \t\r")
        if not line or line.startswith(("#", ";")):
            continue
        if any(char < " " and char != "\t" for char in line):
            raise ValueError(f"{path}:{number}: invalid control character")
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1]
            if valid_name(section) and section not in sections:
                fields = sections.setdefault(section, {})
                continue
        elif fields is not None and "=" in line:
            key, value = (part.strip(" \t") for part in line.split("=", 1))
            if key in LIST_FIELDS:
                if not (value.startswith("[") and value.endswith("]")) or any(c in value[1:-1] for c in "[]"):
                    raise ValueError(f"{path}:{number}: expected a bracketed list for {key}")
                if key in RECORD_FIELDS and value[1:-1].strip(" \t"):
                    raise ValueError(f"{path}:{number}: use indexed records for {key}")
            if valid_name(key) and key not in fields:
                fields[key] = value
                continue
        raise ValueError(f"{path}:{number}: invalid or duplicate INI entry")
    return sections


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--overlay", type=Path)
    parser.add_argument("--signature", required=True)
    args = parser.parse_args()
    sections = read_ini(args.input)
    if args.overlay:
        for section, fields in read_ini(args.overlay).items():
            target = sections.setdefault(section, {})
            for name in RECORD_FIELDS:
                # An explicit [] clears records. Indexed entries replace the empty marker.
                if name in fields:
                    for key in list(target):
                        if key.startswith(name + "."):
                            del target[key]
                elif any(key.startswith(name + ".") for key in fields):
                    target.pop(name, None)
            target.update(fields)

    if sections.get("General", {}).get("signature") != args.signature:
        parser.error(f"Embedded INI must contain [General] signature={args.signature}")

    lines = []
    for section, fields in sections.items():
        lines.append(f"[{section}]\n")
        lines.extend(f"{key}={value}\n" for key, value in fields.items())
    data = "".join(lines).encode("utf-8") + b"\0"
    header = [
        "#pragma once\n#include <stdint.h>\n\n",
        "static constexpr uint8_t DEFAULT_GATAS_CONFIG[] = {\n",
    ]
    for offset in range(0, len(data), 20):
        header.append("    " + ",".join(f"0x{byte:02X}" for byte in data[offset:offset + 20]) + ",\n")
    header.append("};\n")
    header.append("static constexpr auto DEFAULT_GATAS_CONFIG_SIZE = sizeof(DEFAULT_GATAS_CONFIG);\n")
    args.output.write_text("".join(header), encoding="utf-8")


if __name__ == "__main__":
    main()
