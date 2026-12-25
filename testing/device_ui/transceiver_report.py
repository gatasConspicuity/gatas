"""Results for physical transceiver checks, including partial observations."""
from __future__ import annotations

from dataclasses import dataclass, field
from datetime import datetime, timezone
import os
from pathlib import Path
import tempfile
from urllib.parse import urlparse


@dataclass
class CaseResult:
    protocol: str
    sender: str
    tx_radio: str
    receiver: str
    rx_radio: str
    status: str = "NOT RUN"
    sent: int | None = None
    received: int | None = None
    encoded: int | None = None
    decoded: int | None = None
    peer_seen: bool | None = None
    peer_source: str | None = None
    detail: str = ""


def cell(value: object) -> str:
    if value is None:
        return "-"
    return str(value).replace("|", "\\|").replace("\n", " ")


def endpoint(url: str, radio: str) -> str:
    if url == "-":
        return "-"
    return f"{urlparse(url).hostname or url}/{radio}"


@dataclass
class TransceiverReport:
    path: Path
    cases: list[CaseResult] = field(default_factory=list)
    notes: list[str] = field(default_factory=list)

    @classmethod
    def create(cls, directory: Path) -> TransceiverReport:
        timestamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ")
        path = directory / f"transceiver-results-{timestamp}.md"
        path.touch(exist_ok=False)
        return cls(path)

    def render(self) -> str:
        lines = [
            "# Transceiver test results",
            "",
            "| Protocol | Transmitter | Receiver | Sent | Received | Encoded | Decoded | Peer seen | Peer source | Result |",
            "| --- | --- | --- | ---: | ---: | ---: | ---: | --- | --- | --- |",
        ]
        for case in self.cases:
            peer = None if case.peer_seen is None else ("yes" if case.peer_seen else "no")
            values = (case.protocol, endpoint(case.sender, case.tx_radio), endpoint(case.receiver, case.rx_radio),
                      case.sent, case.received, case.encoded, case.decoded, peer, case.peer_source, case.status)
            lines.append("| " + " | ".join(cell(value) for value in values) + " |")
        if not self.cases:
            lines.append("| - | - | - | - | - | - | - | - | - | No cases started |")
        lines.extend([
            "",
            "Sent and received are radio packet counter changes during observation. Encoded and decoded are",
            "protocol position counter changes for FLARM, ADS-L and OGN; FANET uses its protocol frame",
            "send and receive counters. ADS-B RX uses decoded for CRC-valid DF17 frames.",
            "Peer seen indicates the requested peer for FLARM, ADS-L, OGN and FANET, or a valid DF17 for ADS-B.",
            "Radio counters are not per aircraft, so received packets cannot all be attributed to the peer.",
            "A dash means no value was observed. Partial counts are the last successful readings.",
        ])
        details = [(case, case.detail) for case in self.cases if case.detail]
        if details or self.notes:
            lines.extend(["", "## Details", ""])
            for case, detail in details:
                lines.append(f"- {cell(case.protocol)} {cell(endpoint(case.sender, case.tx_radio))} → "
                             f"{cell(endpoint(case.receiver, case.rx_radio))}: {cell(detail)}")
            for note in self.notes:
                lines.append(f"- {cell(note)}")
        return "\n".join(lines) + "\n"

    def write(self) -> None:
        descriptor, name = tempfile.mkstemp(prefix=".transceiver-report-", dir=self.path.parent)
        try:
            with os.fdopen(descriptor, "w", encoding="utf-8") as output:
                output.write(self.render())
            os.replace(name, self.path)
        finally:
            if os.path.exists(name):
                os.unlink(name)
