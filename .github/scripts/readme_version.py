#!/usr/bin/env python3
"""Set or validate the version badge in the repository README."""

import argparse
import re
from pathlib import Path

VERSION = re.compile(r"v[0-9]+\.[0-9]+\.[0-9]+(?:-rc[0-9]+|-prerelease)?\Z")
BADGE = re.compile(r"^!\[version\]\(https://img\.shields\.io/badge/[^\n]+\)$", re.MULTILINE)


def badge(version):
    if version != "unreleased" and not VERSION.fullmatch(version):
        raise ValueError(f"Invalid release version: {version}")
    return f"![version](https://img.shields.io/badge/version-{version.replace('-', '--')}-blue)"


def updated_readme(content, version):
    result, count = BADGE.subn(lambda _: badge(version), content)
    if count != 1:
        raise ValueError(f"Expected exactly one version badge, found {count}")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("set", "check"))
    parser.add_argument("version")
    parser.add_argument("--readme", type=Path, default=Path("README.md"))
    args = parser.parse_args()
    try:
        original = args.readme.read_text(encoding="utf-8")
        updated = updated_readme(original, args.version)
        if args.action == "check" and updated != original:
            parser.exit(1, f"README version badge does not match {args.version}\n")
        if args.action == "set" and updated != original:
            args.readme.write_text(updated, encoding="utf-8")
    except ValueError as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
