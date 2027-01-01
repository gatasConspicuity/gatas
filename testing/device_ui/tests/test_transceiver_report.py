from pathlib import Path

from transceiver_report import CaseResult, TransceiverReport


def test_report_records_observed_counts_and_unrun_cases(tmp_path: Path) -> None:
    report = TransceiverReport.create(tmp_path)
    observed = CaseResult("OGN", "http://192.168.1.1", "Sx1262_0", "http://192.168.1.2", "Lr2021_0",
                          status="PASS", sent=5, received=3, encoded=5, decoded=3, peer_seen=True, peer_source="OGN")
    pending = CaseResult("FLARM", "http://192.168.1.2", "Lr2021_0", "http://192.168.1.1", "Sx1262_0")
    report.cases.extend([observed, pending])
    report.write()

    saved = report.path.read_text()
    assert "| OGN | 192.168.1.1/Sx1262_0 | 192.168.1.2/Lr2021_0 | 5 | 3 | 5 | 3 | yes | OGN | PASS |" in saved
    assert "| FLARM | 192.168.1.2/Lr2021_0 | 192.168.1.1/Sx1262_0 | - | - | - | - | - | - | NOT RUN |" in saved
    assert "not per aircraft" in saved


def test_report_preserves_partial_counts_and_error_details(tmp_path: Path) -> None:
    report = TransceiverReport.create(tmp_path)
    case = CaseResult("ADSL", "http://sender", "Sx1262_0", "http://receiver", "Lr2021_0",
                      status="RUNNING", sent=4, received=2, decoded=1, peer_seen=False)
    report.cases.append(case)
    report.write()
    case.status = "ERROR"
    case.detail = "TimeoutError: receiver unavailable"
    report.write()

    saved = report.path.read_text()
    assert "| ADSL | sender/Sx1262_0 | receiver/Lr2021_0 | 4 | 2 | - | 1 | no | - | ERROR |" in saved
    assert "TimeoutError: receiver unavailable" in saved
    assert len(list(tmp_path.glob("transceiver-results-*.md"))) == 1


def test_missing_schedule_still_records_packet_counts(tmp_path: Path, monkeypatch) -> None:
    from types import SimpleNamespace
    from tests.test_protocol_transceiver import measure

    class Api:
        def __init__(self, responses):
            self.responses = {path: iter(items) for path, items in responses.items()}

        def get(self, path):
            return next(self.responses[path])

    receiver = SimpleNamespace(api=Api({
        "/api/Lr2021_0.json": [{"receivedPackets:k": 10}, {"receivedPackets:k": 12}],
        "/api/Ogn1.json": [{"receivedAircraftPositions:k": 4}, {"receivedAircraftPositions:k": 5}],
        "/api/AircraftTracker.json": [{"aircraft:aoa": ["000123,OGN,1,1"]}],
    }))
    sender = SimpleNamespace(aircraft={"address": 0x123}, api=Api({
        "/api/Sx1262_0.json": [{"transmittedPackets:k": 20}, {"txEnabled:b": True},
                                {"transmittedPackets:k": 23}],
        "/api/Ogn1.json": [{"transmittedAircraftPositions:k": 8}, {"transmittedAircraftPositions:k": 11}],
    }))
    case = CaseResult("OGN", "http://sender", "Sx1262_0", "http://receiver", "Lr2021_0")
    report = TransceiverReport.create(tmp_path)
    report.cases.append(case)
    clock = iter((0, 31))
    with monkeypatch.context() as patch:
        patch.setattr("tests.test_protocol_transceiver.time.monotonic", lambda: next(clock, 31))
        result = measure(receiver, sender, case, report)

    assert "no OGN TX schedule" in result
    assert (case.sent, case.received, case.encoded, case.decoded, case.peer_seen) == (3, 2, 3, 1, True)
    assert "| 3 | 2 | 3 | 1 | yes | OGN |" in report.path.read_text()


def test_adsl_hdr_peer_with_unequal_packet_counts_passes(tmp_path: Path, monkeypatch) -> None:
    from types import SimpleNamespace
    from tests.test_protocol_transceiver import measure

    class Api:
        def __init__(self, responses):
            self.responses = {path: iter(items) for path, items in responses.items()}

        def get(self, path):
            return next(self.responses[path])

    receiver = SimpleNamespace(api=Api({
        "/api/Lr2021_0.json": [{"receivedPackets:k": 10}, {"receivedPackets:k": 13}],
        "/api/ADSL.json": [{"receivedAircraftPositions:k": 4}, {"receivedAircraftPositions:k": 7}],
        "/api/AircraftTracker.json": [{"aircraft:aoa": ["000123,ADSL Hdr,1,1"]}],
    }))
    sender = SimpleNamespace(aircraft={"address": 0x123}, api=Api({
        "/api/Sx1262_0.json": [{"transmittedPackets:k": 20}, {"transmittedPackets:k": 27}],
        "/api/ADSL.json": [{"transmittedAircraftPositions:k": 8}, {"transmittedAircraftPositions:k": 14}],
        "/api/RadioTunerTx.json": [{"schedule:rtx": [{"ds": "ADSL Hdr", "radio": 0, "max": 6000}]}],
    }))
    case = CaseResult("ADSL", "http://sender", "Sx1262_0", "http://receiver", "Lr2021_0")
    report = TransceiverReport.create(tmp_path)
    report.cases.append(case)
    with monkeypatch.context() as patch:
        patch.setattr("tests.test_protocol_transceiver.time.monotonic", lambda: 0)
        result = measure(receiver, sender, case, report)

    assert result.startswith("PASS")
    assert (case.sent, case.received, case.encoded, case.decoded) == (7, 3, 6, 3)
    assert case.peer_source == "ADSL Hdr"
    assert "| 7 | 3 | 6 | 3 | yes | ADSL Hdr |" in report.path.read_text()


def test_adsl_peer_requires_the_correct_address_and_source() -> None:
    from tests.test_protocol_transceiver import tracker_peer_source

    sources = ("ADSL", "ADSL Hdr")
    assert tracker_peer_source(["000123,ADSL,1,1"], "000123", sources) == "ADSL"
    assert tracker_peer_source(["000123,ADSL Hdr,1,1"], "000123", sources) == "ADSL Hdr"
    assert tracker_peer_source(["000124,ADSL Hdr,1,1", "000123,OGN,1,1"], "000123", sources) is None
