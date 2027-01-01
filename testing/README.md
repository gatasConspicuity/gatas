# Firmware testing

Start here for physical-device checks, traffic simulators, diagnostics, and
monitoring tools. Run commands from the firmware repository root unless a guide
says otherwise. Keep automated tests, API observations, and hardware results
distinct; a passing build does not verify radio or device behavior.

| What do you want to check? | Where to start | What you need |
|---|---|---|
| Device status, aircraft settings, protocol modes, or persistence | [Device UI and API suite](device_ui/README.md) | A reachable device; some tests change settings or write flash |
| Bluetooth and UDP framing | [COBS tests](device_ui/README.md#run) | An active output and a BLE adapter or network connection |
| ForeFlight discovery and GDL90 output | [Automated test](device_ui/tests/test_foreflight_discovery.py) or [ForeFlight simulator](testdata/foreflightsim.py) | A device on the local network |
| ADS-B replay through Dump1090Client | [Replay server and sample data](testdata/adsb/README.md) | Node.js and a network connection to the device |
| UDP and aircraft-tracker counters over time | [CSV monitor](tools/monitor_aircraft_tracker.py) | The device IP address |
| Runtime stability and recovery | [Runtime review and bench checklist](runtime-review-checklist.md) | The listed board, workload, and measurements |
| LR2021 Mode S / DF17 reception on RP2040 | [Live antenna test report](lr2021-mode-s.md) | RP2040 with LR2021 and a 1090 MHz antenna; transmit disabled |
| Upstream minmea unit tests | Run `./run-tests.sh` from `src/vendor/minmea` | CMake, C compiler, Git and network access on first build |

## Desktop tests

Module tests under `src/lib` can use their own module and the shared
`core`, `utils`, and `config` modules. Use test doubles for other firmware
modules. Tests that exercise real interactions between feature modules live
under [`testing/integration`](integration). The normal desktop CMake build
includes both, and CTest runs them without a device.

[ADS-B configuration integration](integration/adsb_config_integration_test.cpp)
checks live aircraft selection and INI updates against the real Config and
ADSBDecoder modules. The decoder unit tests use `MockConfig`.

## Radio bench coverage

The [protocol-mode test](device_ui/tests/test_protocol_modes.py) checks OGN
configuration readback. The [radio-traffic test](device_ui/tests/test_aircraft_tracker_radio.py)
still expects an older AircraftTracker response format. Neither automated test
compares individual transmitted and received frames between two devices. The
[diagnostic-tool plan](diagnostic-tool-plan.md) describes the proposed support
capture; its automated two-device comparison and matching rules are still open.

## Diagnostic capture plan

The proposed **Capture diagnostics** action collects module status and raw
monitoring data in three samples, then offers a versioned JSON evidence package.
It should preserve module and radio identity, timestamps, unavailable modules,
request failures, and complete raw values. Counter deltas and diagnostic hints
are derived data and should stay separate from the snapshots.

This report is evidence about device-reported software state, not a verdict on
RF coverage: accepted-packet counters do not include every rejected frame, and
transmit counters alone do not prove that RF reached another receiver. Hints
should cite the fields they use and avoid claims about antennas or remote
reception.

The capture timing still needs a decision: three samples at 0/10/20 seconds
span 20 seconds, while a 30-second observation at 10-second intervals requires
four samples. Other open decisions include which modules to capture, sequential
requests versus a coherent device-side snapshot, report size, and the privacy
review before sharing. Remote GATAS station observations for FANET/ADS-L are a
possible later extension; aircraft identity lookups are enrichment only. The
first version should not reconfigure radios or transmit a special test packet.

## Runtime review and bench coverage

The [runtime review](runtime-review-checklist.md) focuses on flight operation
under concurrent RF, GNSS, Bluetooth, and network load. Interactive HTTP
monitoring and configuration are ground-setup activity; keep them separate from
normal-operation measurements. The review marks implementation or local checks
complete for R2–R5, R8, and R9, but explicitly leaves hardware acceptance open.
R1 remains a ground-setup follow-up. R6/R7 code fixes are in place but need
hardware contention checks; R10/R11 still have implementation and validation
work. R12–R15 cover latency, stack, pool/queue/heap, and watchdog measurements.
Check the detailed checklist for acceptance steps and status. It is dated
29 October 2026 against `acdd043`, so revalidate checked items against the
current branch before treating them as current.

For every bench run, record the firmware revision and local changes, board,
configuration, workload, duration/repetitions, measurements, logs, and result.
Measure stack high-water marks and resource margins rather than treating a
successful build or absence of a visible crash as proof. Keep setup-only HTTP
and flash-save effects separate from flight-workload results.

## Inspect tools without connecting to a device

After [installing the device suite](device_ui/README.md#install), list the tests
and view the tool options with:

```sh
testing/device_ui/.venv/bin/pytest testing/device_ui --collect-only -q
python3 testing/tools/monitor_aircraft_tracker.py --help
python3 testing/testdata/foreflightsim.py --help
```

An optional [GDL90 monitor](https://github.com/etdey/gdl90) lives in a separate
local checkout at `testing/tools/gdl90monitor/`. It is ignored by firmware Git.

## Procedures and unit tests

- [Physical device testing and configuration restoration](skills/openace-device-testing/SKILL.md) documents safe API changes, flash saves, reboots, and restoration.
- [Firmware development and testing](skills/firmware-development-testing/SKILL.md) is an optional build/flash workflow; repository-wide build rules remain in [AGENTS.md](../AGENTS.md).
- [Desktop test commands](../AGENTS.md#desktop-tests) cover the module tests in [src/lib](../src/lib/) and the [version resolver](../src/tests/).
- Run `npm test` from `src/SystemGUI/` for the [frontend unit tests](../src/SystemGUI/test/).
