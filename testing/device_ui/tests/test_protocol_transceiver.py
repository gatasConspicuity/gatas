from __future__ import annotations

import os
import re
import json
import sys
import tempfile
import time
from dataclasses import dataclass
from itertools import product
from pathlib import Path
from urllib.parse import urlparse

import pytest

from board_plan import AdsbReceiveTest, load_plan
from pages.api_client import DeviceApi, DeviceApiError
from transceiver_report import CaseResult, TransceiverReport


PROTOCOLS = {"FLARM": ("Flarm", ("Flarm",)), "ADSL": ("ADSL", ("ADSL", "ADSL Hdr")),
             "OGN": ("Ogn1", ("OGN",)), "FANET": ("Fanet", ("Fanet",))}
PROTOCOL_MODULES = {"FANET": ("Fanet",)}
RADIO_NAME = re.compile(r"(?:Sx1262|Lr2021)_\d+")
MIN_PACKETS = 3
MIN_ADSB_VALID_FRAMES = 1
STATIC_FIX_TIMEOUT_SECONDS = 120
ADSB_OBSERVATION_SECONDS = 180


@dataclass
class Board:
    api: DeviceApi
    url: str
    radios: list[str]
    original: str
    modules: list[str]
    aircraft_id: str
    aircraft: dict
    gatas_id: int
    tx_enabled: dict[str, bool | int]
    recovery: Path | None = None


def selected_radios(variable: str) -> list[str] | None:
    value = os.environ.get(variable, "")
    if not value:
        return None
    radios = [item.strip() for item in value.split(",") if item.strip()]
    if not radios or len(radios) != len(set(radios)) or any(not RADIO_NAME.fullmatch(r) for r in radios):
        pytest.fail(f"Set {variable} to the comma-separated radios with a suitable sub-GHz antenna and RF path")
    return radios


def selected_values(variable: str, available: tuple[str, ...]) -> list[str]:
    value = os.environ.get(variable)
    values = [item.strip().upper() for item in value.split(",")] if value else list(available)
    if not values or len(values) != len(set(values)) or any(item not in available for item in values):
        pytest.fail(f"{variable} must be a comma-separated selection from {', '.join(available)}")
    return values


def read_board(url: str, radios: list[str] | None,
               required_capabilities: tuple[str, ...] = ("Gfsk868",)) -> Board:
    api = DeviceApi(url)
    status = api.wait_ready(timeout=15)
    assert status.get("debug") is True, f"{url}: debug firmware is required"
    assert status.get("dirty") is False, f"{url}: save or discard configuration changes before this test"
    assert api.persistent_matches_volatile(), f"{url}: flash and current configuration must match"
    config = api.get_section("config")
    hardware = api.get_section("hardware")
    modules = api.get_section("Modules")["modules"]
    assert isinstance(config, dict) and isinstance(hardware, dict) and isinstance(modules, list)
    aircraft_id = config["aircraftId"]
    aircraft = api.get_aircraft(aircraft_id)
    assert isinstance(aircraft, dict) and isinstance(aircraft.get("address"), int)
    assert {"Ogn1", "Flarm", "ADSL", "RadioTunerRx", "RadioTunerTx", "GpsDecoder"} <= set(modules), (
        f"{url}: enable Ogn1, Flarm, ADSL, RadioTunerRx, RadioTunerTx and GpsDecoder first"
    )
    static_config = api.get_section("StaticGPS")
    assert isinstance(static_config, dict) and all(key in static_config for key in ("latitude", "longitude")), (
        f"{url}: configure StaticGPS latitude and longitude before this test"
    )
    if radios is None:
        radios = []
        for name in modules:
            if RADIO_NAME.fullmatch(name):
                profile = api.get_section(f"{hardware['type']}.{name}")
                if isinstance(profile, dict) and all(capability in profile.get("capabilities", [])
                                                     for capability in required_capabilities):
                    try:
                        api.get(f"/api/{name}.json")
                    except DeviceApiError as error:
                        if error.status == 404:
                            continue
                        raise
                    radios.append(name)
        assert radios, (f"{url}: no active radio advertising {', '.join(required_capabilities)} "
                        "found in the hardware profile")
    tx_enabled = {}
    for radio in radios:
        assert RADIO_NAME.fullmatch(radio), f"{url}: unsupported radio name {radio!r}"
        profile = api.get_section(f"{hardware['type']}.{radio}")
        assert isinstance(profile, dict), f"{url}: {radio} is not defined in the active hardware profile"
        profile_capabilities = profile.get("capabilities", [])
        for capability in required_capabilities:
            assert capability in profile_capabilities, f"{url}: {radio} does not advertise {capability}"
        if radio in modules:
            monitor = api.get(f"/api/{radio}.json")
            assert not monitor.get("schedulerOnly:b"), f"{url}: {radio} is in scheduler-only mode"
        else:
            try:
                api.get(f"/api/{radio}.json")
            except DeviceApiError as error:
                assert error.status == 404, f"{url}: unexpected {radio} monitor error: {error}"
            else:
                pytest.fail(f"{url}: {radio} monitor exists but the module list omits the radio")
        settings = api.get_section(radio)
        assert isinstance(settings, dict) and "txEnabled" in settings, f"{url}: {radio} needs a txEnabled setting"
        tx_enabled[radio] = settings["txEnabled"]
    return Board(api, url, radios, api.get("/api/Config.ini"), modules, aircraft_id, aircraft,
                 status["gatasId"], tx_enabled)


def save_recovery(board: Board) -> Path:
    # Keep only values changed by this test, never the full configuration or Wi-Fi credentials.
    directory = Path(tempfile.mkdtemp(prefix="openace-radio-recovery-"))
    path = directory / "recovery.json"
    values = {"url": board.url, "gatas_id": board.gatas_id, "modules": board.modules,
              "aircraft_id": board.aircraft_id, "protocols": board.aircraft.get("protocols", []),
              "tx_enabled": board.tx_enabled}
    descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(descriptor, "w") as output:
        json.dump(values, output, indent=2)
    print(f"{board.url}: recovery settings saved to {path}", flush=True)
    return path


def recover(path: Path) -> None:
    values = json.loads(path.read_text())
    api = DeviceApi(values["url"])
    status = api.wait_ready(timeout=60)
    assert status["gatasId"] == values["gatas_id"], "recovery file belongs to a different device"
    assert api.get_section("config")["aircraftId"] == values["aircraft_id"], "active aircraft changed"
    aircraft = api.get_aircraft(values["aircraft_id"])
    assert isinstance(aircraft, dict)
    api.set_aircraft(values["aircraft_id"], {**aircraft, "protocols": values["protocols"]})
    for radio, enabled in values["tx_enabled"].items():
        settings = api.get_section(radio)
        assert isinstance(settings, dict), f"missing radio settings: {radio}"
        api.set_section(radio, {**settings, "txEnabled": enabled})
    api.set_section("Modules", {"modules": values["modules"]})
    api.save()
    assert api.persistent_matches_volatile()
    # Use the same observed-restart check as the test.
    board = Board(api, values["url"], [], "", values["modules"], values["aircraft_id"], aircraft,
                  values["gatas_id"], values["tx_enabled"])
    reboot(board)
    assert api.get_section("Modules")["modules"] == values["modules"]
    assert api.get_aircraft(values["aircraft_id"])["protocols"] == values["protocols"]
    for radio, enabled in values["tx_enabled"].items():
        assert api.get_section(radio)["txEnabled"] == enabled
    assert api.get_section("status")["dirty"] is False
    path.unlink()
    path.parent.rmdir()
    print(f"{values['url']}: original radio and aircraft settings restored", flush=True)


def reboot(board: Board) -> None:
    # Wait until uptime has a meaningful value so a successful reboot is observable.
    deadline = time.monotonic() + 30
    uptime = 0
    while uptime < 5 and time.monotonic() < deadline:
        uptime = board.api.get("/api/GpsDecoder.json")["upTime:el"]
        if uptime < 5:
            time.sleep(1)
    assert uptime >= 5, f"{board.url}: could not establish uptime before restart"
    started = time.monotonic()
    board.api.restart()
    deadline = time.monotonic() + 90
    last_error: Exception | None = None
    while time.monotonic() < deadline:
        try:
            current = board.api.get("/api/GpsDecoder.json")["upTime:el"]
            if current + 2 < uptime + (time.monotonic() - started):
                assert board.api.get_section("status")["debug"] is True
                return
        except (DeviceApiError, KeyError) as error:
            last_error = error
        time.sleep(1)
    raise AssertionError(f"{board.url}: restart not observed (previous uptime {uptime}, last error {last_error})")


def configure(board: Board, radio: str, protocol: str, transmit: bool, *, enable_protocol: bool = True,
              required_modules: tuple[str, ...] = ()) -> None:
    # Module selection only takes effect after a restart. Keep all non-radio modules.
    # StaticGPS must be the only GNSS provider during the test.
    modules = [name for name in board.modules if not RADIO_NAME.fullmatch(name) and name not in ("Quectel76", "UbloxM8N")]
    if "StaticGPS" not in modules:
        modules.append("StaticGPS")
    for required in required_modules:
        if required not in modules:
            modules.append(required)
    modules.append(radio)
    protocols = [{protocol: {"mode": "TX" if transmit else "RX"}}] if enable_protocol else []
    board.api.set_section("Modules", {"modules": modules})
    board.api.set_aircraft(board.aircraft_id, {
        **board.aircraft, "protocols": protocols,
    })
    settings = board.api.get_section(radio) or {}
    board.api.set_section(radio, {**settings, "txEnabled": transmit})
    board.api.save()
    reboot(board)
    assert board.api.get_section("Modules")["modules"] == modules
    assert board.api.get_aircraft(board.aircraft_id)["protocols"] == protocols
    monitor = board.api.get(f"/api/{radio}.json")
    assert bool(monitor["txEnabled:b"]) == transmit
    assert not monitor.get("schedulerOnly:b")


def wait_for_static_fixes(boards: list[Board], timeout: float = STATIC_FIX_TIMEOUT_SECONDS) -> None:
    deadline = time.monotonic() + timeout
    last: dict[str, object] = {}
    while time.monotonic() < deadline:
        ready = True
        for board in boards:
            try:
                gps = board.api.get("/api/GpsDecoder.json")
                static = board.api.get("/api/StaticGPS.json")
                ntp_syncs = static.get("ntpSyncs:k")
                last[board.url] = {"fixQuality": gps.get("fixQuality"), "status": static.get("status"),
                                   "ntpSyncs": ntp_syncs}
                if (gps.get("fixQuality") != 1 or static.get("status") != "Configured"
                        or not isinstance(ntp_syncs, int) or isinstance(ntp_syncs, bool) or ntp_syncs < 1):
                    ready = False
            except (DeviceApiError, TimeoutError) as error:
                last[board.url] = str(error)
                ready = False
        if ready:
            print("Configured board(s) report StaticGPS fix quality 1 and a successful NTP update", flush=True)
            return
        time.sleep(1)
    raise AssertionError(f"StaticGPS fix quality 1 and a successful NTP update not reached: {last!r}")


def tracker_peer_source(tracker: list, address: str, sources: tuple[str, ...]) -> str | None:
    for row in tracker:
        if isinstance(row, str):
            fields = row.split(",")
            if len(fields) >= 2 and fields[0] == address and fields[1] in sources:
                return fields[1]
    return None


def pps_phase_difference(sender: Board, receiver: Board) -> str:
    samples = []
    for board in (sender, receiver):
        started = time.monotonic_ns() // 1000
        rtc = board.api.get("/api/PicoRtc.json")
        finished = time.monotonic_ns() // 1000
        samples.append(((rtc["timeUs32"] - (started + finished) // 2) % 1_000_000, finished - started))
    difference = (samples[0][0] - samples[1][0] + 500_000) % 1_000_000 - 500_000
    uncertainty = (samples[0][1] + samples[1][1]) / 2_000
    return f"{difference / 1000:.1f} ms (HTTP midpoint uncertainty up to {uncertainty:.1f} ms)"


def measure(receiver: Board, sender: Board, case: CaseResult, report: TransceiverReport) -> str:
    module, sources = PROTOCOLS[case.protocol]
    decoded_key = "received:k" if case.protocol == "FANET" else "receivedAircraftPositions:k"
    encoded_key = "send:k" if case.protocol == "FANET" else "transmittedAircraftPositions:k"
    rx_radio, tx_radio = case.rx_radio, case.tx_radio
    rx_path = f"/api/{rx_radio}.json"
    tx_path = f"/api/{tx_radio}.json"
    protocol_path = f"/api/{module}.json"
    initial_rx = receiver.api.get(rx_path)
    rx0 = initial_rx["receivedPackets:k"]
    tx0 = sender.api.get(tx_path)["transmittedPackets:k"]
    decoded0 = receiver.api.get(protocol_path)[decoded_key]
    encoded0 = sender.api.get(protocol_path)[encoded_key]
    address = f"{sender.aircraft['address']:06X}"

    def observe() -> str:
        case.received = receiver.api.get(rx_path)["receivedPackets:k"] - rx0
        case.sent = sender.api.get(tx_path)["transmittedPackets:k"] - tx0
        case.decoded = receiver.api.get(protocol_path)[decoded_key] - decoded0
        case.encoded = sender.api.get(protocol_path)[encoded_key] - encoded0
        tracker = receiver.api.get("/api/AircraftTracker.json").get("aircraft:aoa", [])
        peer_source = tracker_peer_source(tracker, address, sources)
        if peer_source is not None:
            case.peer_seen = True
            case.peer_source = peer_source
        if case.peer_seen is None:
            case.peer_seen = False
        report.write()
        return (f"radio TX={case.sent}, encoded={case.encoded}, radio RX={case.received}, "
                f"decoded={case.decoded}, peer {address} seen={case.peer_seen}"
                f" (source={case.peer_source or 'none'})")

    # Use the actual TX schedule: debug builds do not necessarily use a faster interval.
    deadline = time.monotonic() + 30
    schedule = []
    while time.monotonic() < deadline:
        schedule = sender.api.get("/api/RadioTunerTx.json").get("schedule:rtx", [])
        matching = [item for item in schedule if item.get("ds") in sources and item.get("radio") is not None]
        if matching:
            break
        time.sleep(1)
    else:
        radio = sender.api.get(tx_path)
        diagnostics = {key: radio.get(key) for key in ("radio", "txEnabled:b", "hasGpsFix:b", "schedulerOnly:b")}
        return (f"no {case.protocol} TX schedule with an assigned radio: {schedule!r}; "
                f"radio status={diagnostics!r}; {observe()}")
    max_interval = max(item["max"] for item in matching) / 1000
    # ADS-L shares RX time between M-band and HDR, so allow longer for multiple receptions.
    minimum_observation = 120 if case.protocol == "ADSL" else 60
    deadline = time.monotonic() + max(minimum_observation, max_interval * (MIN_PACKETS + 3) + 15)
    last = "no observations"
    while time.monotonic() < deadline:
        last = observe()
        if min(case.sent, case.encoded, case.received, case.decoded) >= MIN_PACKETS and case.peer_seen:
            return "PASS " + last
        time.sleep(1)
    radio = receiver.api.get(rx_path)
    diagnostics = {key: radio.get(key) for key in (
        "radio", "mode", "protocol", "frequency:hz", "txEnabled:b", "hasGpsFix:b",
        "rxDoneIrqs", "fifoOverruns", "partialFifo", "rearmFailures", "rxFrameAllocFailures:err", "rxTimeout:k",
        "rxDoneOutsideRx", "rxEmptyFifo", "rxDiscardedIrq", "lastRxErrorIrq:bin",
        "unexpectedTimeout:err", "spiLockTimeouts:err", "halSpiErrors:err",
    )}
    for counter in ("rxDoneIrqs", "fifoOverruns", "partialFifo", "rearmFailures", "rxFrameAllocFailures:err",
                    "rxDoneOutsideRx", "rxEmptyFifo", "rxDiscardedIrq"):
        if isinstance(initial_rx.get(counter), int) and isinstance(radio.get(counter), int):
            diagnostics[f"{counter}Delta"] = radio[counter] - initial_rx[counter]
    schedule = receiver.api.get("/api/RadioTunerRx.json")
    tx_radio = sender.api.get(tx_path)
    tx_diagnostics = {key: tx_radio.get(key) for key in ("mode", "protocol", "frequency:hz", "txEnabled:b")}
    try:
        pps_phase = pps_phase_difference(sender, receiver)
    except (DeviceApiError, TimeoutError, KeyError) as error:
        pps_phase = f"unavailable: {error}"
    return (f"FAIL {last}; receiver radio={diagnostics!r}; RX schedule={schedule!r}; "
            f"transmitter radio={tx_diagnostics!r}; PPS phase difference={pps_phase}")


def restore(board: Board) -> None:
    board.api.wait_ready(timeout=60)
    board.api.post("/api/Config.ini", board.original)
    board.api.save()
    assert board.api.persistent_matches_volatile(), f"{board.url}: restored flash does not match RAM"
    reboot(board)
    assert board.api.get("/api/Config.ini") == board.original, f"{board.url}: restored configuration differs after restart"
    assert board.api.get_section("status")["dirty"] is False


def run_adsb_receive_test(test: AdsbReceiveTest, report: TransceiverReport) -> None:
    board = read_board(test.board.url, [test.radio], required_capabilities=("Ook1090",))
    assert "ADSBDecoder" in board.modules, f"{board.url}: ADSBDecoder must be enabled"
    assert board.gatas_id != 0, f"{board.url}: invalid device identity"
    case = CaseResult("ADSB RX", "-", "-", board.url, test.radio)
    report.cases.append(case)
    report.write()
    board.recovery = save_recovery(board)
    print(f"\n{test.name}: {board.url}/{test.radio} receive-only", flush=True)
    try:
        case.status = "RUNNING"
        report.write()
        configure(board, test.radio, "ADSB", False, required_modules=("ADSBDecoder",))
        monitor = board.api.get(f"/api/{test.radio}.json")
        assert str(monitor.get("mode", "")).casefold() == "ook" and monitor.get("frequency:hz") == 1_090_000_000, (
            f"{board.url}/{test.radio}: ADS-B must schedule OOK at 1090 MHz; monitor={monitor!r}"
        )
        wait_for_static_fixes([board])
        monitor = board.api.get(f"/api/{test.radio}.json")
        packet_start = monitor["receivedPackets:k"]
        decoder_start = board.api.get("/api/ADSBDecoder/modes.json")["valid17"]
        deadline = time.monotonic() + ADSB_OBSERVATION_SECONDS
        last_decoder: dict[str, object] = {}
        last_radio: dict[str, object] = monitor
        last_print = 0.0
        while time.monotonic() < deadline:
            monitor = board.api.get(f"/api/{test.radio}.json")
            decoder = board.api.get("/api/ADSBDecoder/modes.json")
            last_radio = monitor
            case.received = monitor["receivedPackets:k"] - packet_start
            case.decoded = decoder["valid17"] - decoder_start
            case.peer_seen = case.decoded >= MIN_ADSB_VALID_FRAMES
            case.peer_source = "DF17" if case.peer_seen else None
            last_decoder = decoder
            report.write()
            if time.monotonic() - last_print >= 10:
                print(f"{test.name}: OOK RX={case.received}, valid DF17={case.decoded}", flush=True)
                last_print = time.monotonic()
            if case.received >= MIN_PACKETS and case.decoded >= MIN_ADSB_VALID_FRAMES:
                case.status = "PASS"
                break
            time.sleep(1)
        else:
            case.status = "FAIL"
            rx_schedule = board.api.get("/api/RadioTunerRx.json")
            radio_diagnostics = {key: last_radio.get(key) for key in (
                "mode", "protocol", "frequency:hz", "txEnabled:b", "hasGpsFix:b", "receivedPackets:k",
                "rxDoneIrqs", "rxTimeout:k", "rxEmptyFifo", "rxDiscardedIrq", "halSpiErrors:err",
                "spiLockTimeouts:err", "schedulerOnly:b",
            )}
            case.detail = (f"expected at least {MIN_PACKETS} 1090 MHz packets and "
                           f"{MIN_ADSB_VALID_FRAMES} CRC-valid DF17; got RX={case.received}, "
                           f"valid DF17={case.decoded}, radio={radio_diagnostics!r}, "
                           f"RX schedule={rx_schedule!r}, decoder={last_decoder!r}")
        print(f"{test.name}: {case.status} OOK RX={case.received}, valid DF17={case.decoded}", flush=True)
    finally:
        try:
            restore(board)
            board.recovery.unlink()
            board.recovery.parent.rmdir()
            print(f"{board.url}: original configuration restored", flush=True)
        except Exception as error:
            report.notes.append(f"Restoration failed: {board.url}: {error!r}; recovery file: {board.recovery}")
            report.write()
            raise
        finally:
            report.write()


def run_protocol_test(url1: str, url2: str, radios1: list[str] | None, radios2: list[str] | None,
                      protocols: list[str] | tuple[str, ...], directions: list[str] | tuple[str, ...],
                      report: TransceiverReport) -> None:
    assert urlparse(url1).hostname != urlparse(url2).hostname, "the two device URLs must identify different boards"
    capabilities = ("Gfsk868", "Lora868") if "FANET" in protocols else ("Gfsk868",)
    if "FANET" in protocols:
        boards = [read_board(url1, radios1, capabilities), read_board(url2, radios2, capabilities)]
    else:
        boards = [read_board(url1, radios1), read_board(url2, radios2)]
    assert boards[0].gatas_id != boards[1].gatas_id, "the two URLs refer to the same GATAS device"
    assert boards[0].aircraft["address"] != boards[1].aircraft["address"], "boards need distinct aircraft addresses"
    for board in boards:
        print(f"\n{board.url}: selected radios {', '.join(board.radios)}", flush=True)
    for board in boards:
        board.recovery = save_recovery(board)
    cases = []
    for direction in directions:
        receiver, sender = boards[::-1] if direction == "1-TO-2" else boards
        pairs = [
            (receiver.radios[i % len(receiver.radios)], sender.radios[i % len(sender.radios)])
            for i in range(max(len(receiver.radios), len(sender.radios)))
        ]
        for (rx_radio, tx_radio), protocol in product(pairs, protocols):
            cases.append((receiver, sender, CaseResult(protocol, sender.url, tx_radio, receiver.url, rx_radio)))
    report.cases.extend(case for _, _, case in cases)
    report.write()
    failures: list[str] = []
    restore_errors: list[str] = []
    changed: list[Board] = []
    try:
        for receiver, sender, case in cases:
            label = f"{sender.url}/{case.tx_radio} -> {receiver.url}/{case.rx_radio} {case.protocol}"
            print(f"\n{label}: configuring", flush=True)
            case.status = "RUNNING"
            report.write()
            try:
                for board in (receiver, sender):
                    if board not in changed:
                        changed.append(board)
                # Restart both radios for each protocol. Reusing the live tuner
                # across HDR and fixed-length protocols can leave the LR2021
                # rejecting OGN frames even though an OGN-only startup works.
                required_modules = PROTOCOL_MODULES.get(case.protocol, ())
                if required_modules:
                    configure(sender, case.tx_radio, case.protocol, True, enable_protocol=False,
                              required_modules=required_modules)
                    configure(receiver, case.rx_radio, case.protocol, False, required_modules=required_modules)
                else:
                    configure(sender, case.tx_radio, case.protocol, True, enable_protocol=False)
                    configure(receiver, case.rx_radio, case.protocol, False)
                wait_for_static_fixes([sender, receiver])
                protocols_tx = [{case.protocol: {"mode": "TX"}}]
                sender.api.set_aircraft(sender.aircraft_id, {**sender.aircraft, "protocols": protocols_tx})
                assert sender.api.get_aircraft(sender.aircraft_id)["protocols"] == protocols_tx
                result = measure(receiver, sender, case, report)
                case.status = "PASS" if result.startswith("PASS ") else "FAIL"
                if case.status == "FAIL":
                    case.detail = result
                print(f"{label}: {result}", flush=True)
                if case.status == "FAIL":
                    failures.append(f"{label}: {result}")
            except BaseException as error:
                case.status = "INTERRUPTED" if isinstance(error, KeyboardInterrupt) else "ERROR"
                case.detail = f"{type(error).__name__}: {error}"
                raise
            finally:
                report.write()
    finally:
        for board in reversed(changed):
            try:
                restore(board)
                print(f"\n{board.url}: original configuration restored", flush=True)
                board.recovery.unlink()
                board.recovery.parent.rmdir()
            except Exception as error:
                restore_errors.append(f"{board.url}: {error!r}; recovery file: {board.recovery}")
        if restore_errors:
            report.notes.extend(f"Restoration failed: {error}" for error in restore_errors)
            report.write()
            original_error = sys.exception()
            pytest.fail(f"Could not restore configuration; original error: {original_error!r}\n" +
                        "\n".join(restore_errors))
    assert not failures, "Radio scenarios failed:\n" + "\n".join(failures)


def execute_protocol_tests(pytestconfig: pytest.Config, report: TransceiverReport) -> None:
    plan_path = pytestconfig.getoption("--board-plan")
    if plan_path:
        try:
            tests = load_plan(Path(plan_path))
        except ValueError as error:
            pytest.fail(str(error))
        for test in tests:
            if isinstance(test, AdsbReceiveTest):
                print(f"\nBoard plan test: {test.name} ({test.board.name}/{test.radio})", flush=True)
                run_adsb_receive_test(test, report)
            else:
                first, second = test.boards
                print(f"\nBoard plan test: {test.name} ({first.name}, {second.name})", flush=True)
                run_protocol_test(first.url, second.url, list(first.radios) if first.radios else None,
                                  list(second.radios) if second.radios else None, test.protocols, test.directions, report)
        return
    url1 = os.environ.get("OPENACE_DEVICE_URL")
    url2 = os.environ.get("OPENACE_DEVICE_2_URL")
    if not url1 or not url2:
        pytest.skip("provide --board-plan or set OPENACE_DEVICE_URL and OPENACE_DEVICE_2_URL")
    run_protocol_test(url1, url2, selected_radios("OPENACE_DEVICE_1_RADIOS"),
                      selected_radios("OPENACE_DEVICE_2_RADIOS"),
                      selected_values("OPENACE_PROTOCOLS", tuple(PROTOCOLS)),
                      selected_values("OPENACE_DIRECTIONS", ("1-TO-2", "2-TO-1")), report)


@pytest.mark.radio_traffic
@pytest.mark.persistence
def test_protocol_transceivers(pytestconfig: pytest.Config) -> None:
    report = TransceiverReport.create(Path(__file__).resolve().parents[1])
    report.write()
    try:
        execute_protocol_tests(pytestconfig, report)
    finally:
        error = sys.exception()
        if error is not None:
            report.notes.append(f"Run ended: {type(error).__name__}: {error}")
        report.write()
        terminal = pytestconfig.pluginmanager.get_plugin("terminalreporter")
        if terminal is not None:
            terminal.write_sep("=", "Transceiver results")
            terminal.write_line(report.render())
            terminal.write_line(f"Saved results: {report.path}")
        else:
            print(report.render(), f"Saved results: {report.path}", flush=True)


if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.argv[1] != "--restore":
        raise SystemExit("Usage: python -m tests.test_protocol_transceiver --restore RECOVERY_FILE")
    recover(Path(sys.argv[2]))
