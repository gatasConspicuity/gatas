#!/usr/bin/env python3
"""Upload a complete INI configuration or selected sections to a GATAS device."""

import argparse
from pathlib import Path
from urllib.parse import quote
from urllib.request import Request, urlopen

from embedini import read_ini

MAX_TEXT_BYTES = 4095


def compact(sections):
    return "".join(
        f"[{name}]\n" + "".join(f"{key}={value}\n" for key, value in fields.items())
        for name, fields in sections.items()
    ).encode("utf-8")


def post(device, path, body):
    request = Request(device.rstrip("/") + path, body, {"Content-Type": "text/plain; charset=utf-8"})
    with urlopen(request, timeout=10) as response:
        response.read()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="Device URL, for example http://192.168.4.1")
    parser.add_argument("file", type=Path)
    parser.add_argument("--section", action="append", default=[], help="Upload one complete section. Repeat as needed.")
    args = parser.parse_args()
    sections = read_ini(args.file)
    if args.section:
        missing = [section for section in args.section if section not in sections]
        if missing:
            parser.error("Unknown section in input file: " + ", ".join(missing))
        uploads = [
            (f"/api/Config/{quote(section, safe='')}.ini", compact({section: sections[section]}))
            for section in args.section
        ]
    else:
        body = args.file.read_bytes()
        uploads = [("/api/Config.ini", body if len(body) <= MAX_TEXT_BYTES else compact(sections))]

    if any(len(body) > MAX_TEXT_BYTES for _, body in uploads):
        parser.error(f"One or more uploads exceed {MAX_TEXT_BYTES} bytes")
    for path, body in uploads:
        post(args.device, path, body)
        print(f"Uploaded {path}")
    print("Configuration updated in RAM. Use Save in SystemGUI to write it to flash.")


if __name__ == "__main__":
    main()
