from types import SimpleNamespace

import pytest

from tests.test_protocol_transceiver import configure


@pytest.mark.parametrize(("transmit", "mode", "enable_protocol"),
                         [(True, "TX", True), (False, "RX", True), (True, None, False)])
def test_configuration_sets_tx_for_selected_radio_and_preserves_its_other_settings(
        monkeypatch, transmit, mode, enable_protocol):
    class Api:
        def __init__(self):
            self.sections = {"Lr2021_0": {"txEnabled": False, "offset": 123}}
            self.aircraft = None
            self.saved = False

        def set_section(self, name, fields):
            self.sections[name] = fields

        def get_section(self, name):
            return self.sections[name]

        def set_aircraft(self, name, aircraft):
            self.aircraft = aircraft

        def get_aircraft(self, name):
            return self.aircraft

        def save(self):
            self.saved = True

        def get(self, path):
            return {"txEnabled:b": self.sections["Lr2021_0"]["txEnabled"], "schedulerOnly:b": False}

    api = Api()
    board = SimpleNamespace(api=api, modules=["WifiClient", "Quectel76", "UbloxM8N", "Lr2021_0", "Lr2021_1"],
                            aircraft_id="TEST", aircraft={"callSign": "TEST", "protocols": []})
    rebooted = []
    monkeypatch.setattr("tests.test_protocol_transceiver.reboot", lambda device: rebooted.append(device))

    configure(board, "Lr2021_0", "OGN", transmit, enable_protocol=enable_protocol)

    assert api.sections["Modules"]["modules"] == ["WifiClient", "StaticGPS", "Lr2021_0"]
    assert api.sections["Lr2021_0"] == {"txEnabled": transmit, "offset": 123}
    assert api.aircraft["protocols"] == ([{"OGN": {"mode": mode}}] if enable_protocol else [])
    assert api.saved and rebooted == [board]


def test_discovery_includes_a_radio_with_transmission_disabled(monkeypatch):
    from tests.test_protocol_transceiver import read_board

    class Api:
        def __init__(self, url):
            pass

        def wait_ready(self, timeout):
            return {"debug": True, "dirty": False, "gatasId": 123}

        def persistent_matches_volatile(self):
            return True

        def get_section(self, name):
            return {
                "config": {"aircraftId": "TEST"},
                "hardware": {"type": "BOARD"},
                "StaticGPS": {"latitude": 52.0, "longitude": 4.0},
                "Modules": {"modules": ["Ogn1", "Flarm", "ADSL", "RadioTunerRx", "RadioTunerTx",
                                         "GpsDecoder", "Lr2021_0"]},
                "BOARD.Lr2021_0": {"capabilities": ["Gfsk868"]},
                "Lr2021_0": {"txEnabled": False, "offset": 123},
            }[name]

        def get_aircraft(self, name):
            return {"address": 123, "protocols": []}

        def get(self, path):
            if path == "/api/Config.ini":
                return "original configuration"
            return {"txEnabled:b": False, "schedulerOnly:b": False}

    monkeypatch.setattr("tests.test_protocol_transceiver.DeviceApi", Api)
    board = read_board("http://device", None)
    assert board.radios == ["Lr2021_0"]
    assert board.tx_enabled == {"Lr2021_0": False}


def test_plan_can_select_configured_radio_that_is_not_currently_enabled(monkeypatch):
    from pages.api_client import DeviceApiError
    from tests.test_protocol_transceiver import read_board

    class Api:
        def __init__(self, url):
            pass

        def wait_ready(self, timeout):
            return {"debug": True, "dirty": False, "gatasId": 123}

        def persistent_matches_volatile(self):
            return True

        def get_section(self, name):
            return {
                "config": {"aircraftId": "TEST"},
                "hardware": {"type": "BOARD"},
                "StaticGPS": {"latitude": 52.0, "longitude": 4.0},
                "Modules": {"modules": ["Ogn1", "Flarm", "ADSL", "RadioTunerRx", "RadioTunerTx", "GpsDecoder"]},
                "BOARD.Sx1262_0": {"capabilities": ["Gfsk868"]},
                "Sx1262_0": {"txEnabled": True, "offset": 0},
            }[name]

        def get_aircraft(self, name):
            return {"address": 123, "protocols": []}

        def get(self, path):
            if path == "/api/Sx1262_0.json":
                raise DeviceApiError(404, "inactive module", path)
            return "original configuration"

    monkeypatch.setattr("tests.test_protocol_transceiver.DeviceApi", Api)
    board = read_board("http://device", ["Sx1262_0"])
    assert board.radios == ["Sx1262_0"]
    assert board.tx_enabled == {"Sx1262_0": True}


def test_wait_requires_fix_and_ntp_on_both_boards(monkeypatch):
    from tests.test_protocol_transceiver import wait_for_static_fixes

    class Api:
        def __init__(self, gps, ntp):
            self.gps = iter(gps)
            self.ntp = iter(ntp)
            self.reads = 0

        def get(self, path):
            if path == "/api/GpsDecoder.json":
                self.reads += 1
                return {"fixQuality": next(self.gps)}
            return {"status": "Configured", "ntpSyncs:k": next(self.ntp)}

    first = SimpleNamespace(url="first", api=Api([1, 1, 1], [1, 1, 1]))
    second = SimpleNamespace(url="second", api=Api([0, 1, 1], [0, 0, 1]))
    monkeypatch.setattr("tests.test_protocol_transceiver.time.sleep", lambda _: None)
    wait_for_static_fixes([first, second])
    assert first.api.reads == second.api.reads == 3


def test_wait_reports_missing_fix_on_timeout(monkeypatch):
    from tests.test_protocol_transceiver import wait_for_static_fixes

    class Api:
        def get(self, path):
            if path == "/api/GpsDecoder.json":
                return {"fixQuality": 0}
            return {"status": "Waiting NTP", "ntpSyncs:k": 0}

    board = SimpleNamespace(url="board", api=Api())
    clock = iter((0, 0, 2))
    with monkeypatch.context() as patch:
        patch.setattr("tests.test_protocol_transceiver.time.monotonic", lambda: next(clock, 2))
        patch.setattr("tests.test_protocol_transceiver.time.sleep", lambda _: None)
        with pytest.raises(AssertionError, match="fixQuality.*0"):
            wait_for_static_fixes([board], timeout=1)


def test_radio_case_does_not_enable_protocol_tx_before_both_fixes(tmp_path, monkeypatch):
    from tests.test_protocol_transceiver import run_protocol_test
    from transceiver_report import TransceiverReport

    class Api:
        def set_aircraft(self, *args):
            pytest.fail("TX must not be enabled without both StaticGPS fixes")

    boards = [
        SimpleNamespace(url="http://one", gatas_id=1, aircraft={"address": 1}, aircraft_id="ONE",
                        radios=["Sx1262_0"], api=Api(), recovery=None),
        SimpleNamespace(url="http://two", gatas_id=2, aircraft={"address": 2}, aircraft_id="TWO",
                        radios=["Lr2021_0"], api=Api(), recovery=None),
    ]
    configurations = []

    def save_recovery(board):
        directory = tmp_path / board.aircraft_id
        directory.mkdir()
        path = directory / "recovery.json"
        path.touch()
        return path

    def configure_board(board, radio, protocol, transmit, *, enable_protocol=True):
        configurations.append((board.url, transmit, enable_protocol))

    def no_fix(_boards):
        raise AssertionError("StaticGPS fix unavailable")

    monkeypatch.setattr("tests.test_protocol_transceiver.read_board", lambda url, _: boards[0 if url.endswith("one") else 1])
    monkeypatch.setattr("tests.test_protocol_transceiver.save_recovery", save_recovery)
    monkeypatch.setattr("tests.test_protocol_transceiver.configure", configure_board)
    monkeypatch.setattr("tests.test_protocol_transceiver.wait_for_static_fixes", no_fix)
    monkeypatch.setattr("tests.test_protocol_transceiver.restore", lambda board: None)
    report = TransceiverReport.create(tmp_path)

    with pytest.raises(AssertionError, match="StaticGPS fix unavailable"):
        run_protocol_test("http://one", "http://two", None, None, ["OGN"], ["1-TO-2"], report)
    assert configurations == [("http://one", True, False), ("http://two", False, True)]
    assert report.cases[0].status == "ERROR"


def test_each_protocol_restarts_the_pair_and_waits_for_both_fixes(tmp_path, monkeypatch):
    from tests.test_protocol_transceiver import run_protocol_test
    from transceiver_report import TransceiverReport

    events = []

    class Api:
        def __init__(self, name):
            self.name = name
            self.aircraft = {"protocols": []}

        def set_aircraft(self, name, data):
            self.aircraft = data
            events.append(("protocols", self.name, data["protocols"]))

        def get_aircraft(self, name):
            return self.aircraft

    boards = [
        SimpleNamespace(url="http://one", gatas_id=1, aircraft={"address": 1}, aircraft_id="ONE",
                        radios=["Sx1262_0"], api=Api("one"), recovery=None),
        SimpleNamespace(url="http://two", gatas_id=2, aircraft={"address": 2}, aircraft_id="TWO",
                        radios=["Lr2021_0"], api=Api("two"), recovery=None),
    ]

    def save_recovery(board):
        directory = tmp_path / board.aircraft_id
        directory.mkdir()
        path = directory / "recovery.json"
        path.touch()
        return path

    def configure_board(board, radio, protocol, transmit, *, enable_protocol=True):
        events.append(("configure", board.url, protocol, transmit, enable_protocol))

    def wait(boards):
        events.append(("ready",))

    def measure(receiver, sender, case, report):
        events.append(("measure", case.protocol))
        return "PASS simulated observation"

    monkeypatch.setattr("tests.test_protocol_transceiver.read_board", lambda url, _: boards[0 if url.endswith("one") else 1])
    monkeypatch.setattr("tests.test_protocol_transceiver.save_recovery", save_recovery)
    monkeypatch.setattr("tests.test_protocol_transceiver.configure", configure_board)
    monkeypatch.setattr("tests.test_protocol_transceiver.wait_for_static_fixes", wait)
    monkeypatch.setattr("tests.test_protocol_transceiver.measure", measure)
    monkeypatch.setattr("tests.test_protocol_transceiver.restore", lambda board: None)
    report = TransceiverReport.create(tmp_path)

    run_protocol_test("http://one", "http://two", None, None, ["FLARM", "ADSL", "OGN"], ["1-TO-2"], report)

    assert [event for event in events if event[0] == "configure"] == [
        ("configure", "http://one", "FLARM", True, False),
        ("configure", "http://two", "FLARM", False, True),
        ("configure", "http://one", "ADSL", True, False),
        ("configure", "http://two", "ADSL", False, True),
        ("configure", "http://one", "OGN", True, False),
        ("configure", "http://two", "OGN", False, True),
    ]
    assert [event for event in events if event[0] in ("ready", "measure")] == [
        ("ready",), ("measure", "FLARM"), ("ready",), ("measure", "ADSL"), ("ready",), ("measure", "OGN"),
    ]
    assert [event[2] for event in events if event[:2] == ("protocols", "one")] == [
        [{"FLARM": {"mode": "TX"}}], [{"ADSL": {"mode": "TX"}}], [{"OGN": {"mode": "TX"}}],
    ]
