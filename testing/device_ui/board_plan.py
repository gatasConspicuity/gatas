"""Load an explicit list of board checks without connecting to any device."""
from __future__ import annotations

import json
import re
from dataclasses import dataclass
from pathlib import Path
from urllib.parse import urlparse


@dataclass(frozen=True)
class BoardSpec:
    name: str
    url: str
    radios: tuple[str, ...] | None


@dataclass(frozen=True)
class ProtocolTest:
    name: str
    boards: tuple[BoardSpec, BoardSpec]
    protocols: tuple[str, ...]
    directions: tuple[str, ...]


@dataclass(frozen=True)
class AdsbReceiveTest:
    name: str
    board: BoardSpec
    radio: str


def choices(value: object, valid: set[str], label: str) -> tuple[str, ...]:
    if not isinstance(value, list) or not value or any(not isinstance(item, str) for item in value):
        raise ValueError(f"{label} must be a non-empty list")
    normalized = tuple(item.upper() for item in value)
    if len(set(normalized)) != len(normalized) or any(item not in valid for item in normalized):
        raise ValueError(f"{label} must contain distinct values from {', '.join(sorted(valid))}")
    return normalized


def load_plan(path: Path) -> list[ProtocolTest | AdsbReceiveTest]:
    try:
        plan = json.loads(path.read_text())
    except (OSError, ValueError) as error:
        raise ValueError(f"cannot read board plan {path}: {error}") from error
    if not isinstance(plan, dict) or plan.get("version") != 1:
        raise ValueError("board plan must be an object with version 1")
    entries = plan.get("boards")
    if not isinstance(entries, list) or not entries:
        raise ValueError("boards must be a non-empty list")
    boards: dict[str, BoardSpec] = {}
    for entry in entries:
        if not isinstance(entry, dict):
            raise ValueError("each board must be an object")
        name, url, kind = entry.get("id"), entry.get("url"), entry.get("type")
        if not isinstance(name, str) or not name or name in boards:
            raise ValueError("each board needs a unique non-empty id")
        if kind != "openace":
            raise ValueError(f"board {name}: unsupported device type {kind!r}")
        if not isinstance(url, str) or urlparse(url).scheme not in ("http", "https") or not urlparse(url).hostname:
            raise ValueError(f"board {name}: url must be an HTTP(S) URL")
        radios = entry.get("radios", "auto")
        if radios == "auto":
            selected = None
        elif isinstance(radios, list) and radios and all(isinstance(item, str) and item for item in radios):
            if len(set(radios)) != len(radios):
                raise ValueError(f"board {name}: radio names must be distinct")
            selected = tuple(radios)
        else:
            raise ValueError(f"board {name}: radios must be auto or a non-empty list")
        boards[name] = BoardSpec(name, url.rstrip("/"), selected)
    checks = plan.get("tests")
    if not isinstance(checks, list) or not checks:
        raise ValueError("tests must be a non-empty list")
    result = []
    names = set()
    for entry in checks:
        if not isinstance(entry, dict) or entry.get("type") not in ("protocol_transceiver", "adsb_receive"):
            raise ValueError(f"unsupported test type: {entry!r}")
        name = entry.get("name")
        if not isinstance(name, str) or not name or name in names:
            raise ValueError("each test needs a unique non-empty name")
        names.add(name)
        if entry["type"] == "protocol_transceiver":
            pair = entry.get("boards")
            if (not isinstance(pair, list) or len(pair) != 2 or any(not isinstance(x, str) for x in pair)
                    or pair[0] == pair[1] or any(x not in boards for x in pair)):
                raise ValueError(f"test {name}: boards must name two different configured boards")
            protocols = choices(entry.get("protocols"), {"FLARM", "ADSL", "OGN", "FANET"}, f"test {name}: protocols")
            directions = choices(entry.get("directions"), {"1-TO-2", "2-TO-1"}, f"test {name}: directions")
            result.append(ProtocolTest(name, (boards[pair[0]], boards[pair[1]]), protocols, directions))
        else:
            board = entry.get("board")
            radio = entry.get("radio")
            if not isinstance(board, str) or board not in boards:
                raise ValueError(f"test {name}: board must name a configured board")
            if not isinstance(radio, str) or not re.fullmatch(r"(?:Lr2021|Sx1262)_\d+", radio):
                raise ValueError(f"test {name}: radio must name a supported radio")
            spec = boards[board]
            if spec.radios is not None and radio not in spec.radios:
                raise ValueError(f"test {name}: radio {radio} is not selected by board {board}")
            result.append(AdsbReceiveTest(name, spec, radio))
    return result
