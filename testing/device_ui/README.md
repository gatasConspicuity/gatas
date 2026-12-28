# OpenAce device UI tests

These tests drive the web interface of a physical OpenAce device and verify every
write through its HTTP API.

## Install

```bash
cd testing/device_ui
python3 -m venv .venv
.venv/bin/pip install -e .
.venv/bin/playwright install chromium
```

For the optional Bluetooth COBS test, also install `.venv/bin/pip install -e '.[ble]'`.

## Run

Reversible UI and API tests:

```bash
OPENACE_DEVICE_URL=http://192.168.178.227 .venv/bin/pytest
```

To run only the transceiver test, use the
[two-board plan](board_plans/gatas_two_boards.json), which tests FLARM, ADS-L,
OGN and FANET over both radio slots on each board, then checks ADS-B reception
on the 1090 MHz-capable LR2021_1 on board 143:

```bash
cd /Volumes/ext/GATAS/firmware/testing/device_ui

.venv/bin/pytest -s --run-radio-traffic \
  --board-plan board_plans/gatas_two_boards.json tests/test_protocol_transceiver.py
```

Each board has an `id`, device `type`, `url` and `radios`. Set `radios` to
`"auto"` or a list such as `["Sx1262_0", "Sx1262_1"]`. An explicitly selected
radio may be inactive in the current module list; its hardware profile must
define it, and the test temporarily enables it. A `protocol_transceiver` test
names two board IDs, protocols and directions. `1-to-2` transmits from the
first board to the second; `2-to-1` reverses them. An `adsb_receive` test names
one board and one radio. Plans support OpenAce `protocol_transceiver` and
`adsb_receive` checks. The plan is validated before it contacts either device.
Environment-based selection remains available when no plan is supplied: use
`OPENACE_DEVICE_URL`, `OPENACE_DEVICE_2_URL`,
and optionally `OPENACE_DEVICE_1_RADIOS`, `OPENACE_DEVICE_2_RADIOS`,
`OPENACE_PROTOCOLS` and `OPENACE_DIRECTIONS`.

Both devices must run **debug firmware**, have distinct aircraft addresses,
clean configurations and matching RAM and flash. Configure `StaticGPS`
latitude and longitude on both boards and ensure their configured NTP servers
are reachable.
They must enable the FLARM, ADS-L and OGN protocol modules, both radio tuners
and GpsDecoder. FANET is enabled by the test when each board's firmware includes
the `Fanet` module. The protocol test selects radios that advertise Gfsk868 in
their hardware profiles; plans containing FANET also require Lora868. This
includes configured slots that are currently inactive. The
capability list does not establish what antenna is connected;
ensure the selected radios' RF paths and antennas support sub-GHz TX and RX.
The ADS-B receive test requires Ook1090 and ADSBDecoder on its selected board.
It configures ADS-B RX only on that radio and requires at least three radio
packets plus one CRC-valid DF17 decode within 180 seconds. This check depends on
live 1090 MHz traffic reaching the antenna; without it, the case fails with the
observed packet and decoder counters.

For each radio pairing, the test temporarily enables `StaticGPS` and disables
the Quectel76 and UbloxM8N hardware GNSS modules, isolates one radio on each board,
saves the temporary configuration and restarts the devices. Each protocol case
restarts both boards so the receiver starts from a clean radio configuration.
Before each case, it waits up to 120 seconds for the configured board(s) to
report StaticGPS fix quality 1 and at least one successful NTP update before
the observation begins. The
original module configuration is restored afterward. Fix quality and NTP
success do not measure the actual timing difference between the boards.

The test includes radios whose `txEnabled` setting was false: each selected
radio is enabled for transmission when it is the sender and is set to
receive-only when it is the receiver. The original `txEnabled` settings are
restored after the test. It pairs radios round-robin so every selected radio is
tested in both directions for each protocol; it does not test every possible
combination of radios. Each radio case requires at least three transmitted,
received, encoded and decoded packets and a tracker entry for the transmitting
board and protocol. FANET encoded and decoded counts come from its protocol
frame counters; the other protocols use aircraft position counters. ADS-B
requires three received radio packets and one
CRC-valid DF17 frame; the report records that decoded frame count and uses
`DF17` as its source. Counters are not per-aircraft,
so other traffic on the same protocol can contribute to the receive count;
the tracker entry confirms the peer was seen but does not prove all three
decoded packets came from it. ADS-L reception can alternate between M-band
(`ADSL`) and HDR (`ADSL Hdr`); either source is accepted for the peer, and the
packet counts do not have to match. The test restores and restarts both devices in
cleanup; an interruption or loss of connectivity can prevent restoration.
At the end, a table is printed and saved in this directory as a timestamped
`transceiver-results-*.md` file. It records radio packets sent and received,
protocol positions encoded and decoded, whether the peer was seen, and the
result of each planned case. A dash means no count was observed. The file is
updated during the run, so an interrupted run retains its last observations.
Before changing either board, the test writes a private recovery file containing
only the affected module list, aircraft protocols and radio TX settings. Its
path is printed before testing, and the file is deleted after a verified
restore. If cleanup cannot reach a board, reconnect or power-cycle it and run:

```bash
.venv/bin/python -m tests.test_protocol_transceiver --restore RECOVERY_FILE
```

Recovery checks the device identity, restores and saves those settings, then
restarts the board and verifies the restored values. It does not store Wi-Fi
credentials or a complete configuration snapshot.
It prints each case and can take several minutes. Debug mode is required, but
the current firmware's debug-specific faster transmission scheduling is
commented out, so the test uses the device's reported transmission interval.

Run one area:

```bash
OPENACE_DEVICE_URL=http://192.168.178.227 .venv/bin/pytest tests/test_gatas_connect.py
OPENACE_DEVICE_URL=http://192.168.178.227 .venv/bin/pytest tests/test_foreflight_discovery.py
OPENACE_DEVICE_URL=http://192.168.178.227 .venv/bin/pytest tests/test_flash_persistence.py
OPENACE_DEVICE_URL=http://192.168.178.227 .venv/bin/pytest tests/test_config_read_slowdown.py
```

The configuration slowdown test is read-only. It starts synchronized bursts of
full configuration reads, checks that the responses remain intact, verifies
HTTP 429 with `Retry-After: 1` for overlapping reads, then confirms a later
read succeeds.

Inspect the device's outgoing Bluetooth COBS stream (use the device's Bluetooth
address, or its CoreBluetooth UUID on macOS):

```bash
.venv/bin/pytest -s --cobs-ble-address DEVICE_ADDRESS tests/test_cobs_ble.py
```

The test listens for 15 seconds on characteristic FFE2, checks complete COBS
frames and rejects consecutive zero delimiters, and prints counts by decoded
message type. It requires a configuration broadcast (type 5), so GatasConnect
must have an active output and Bluetooth must be enabled. It observes outbound
BLE only; absent types may simply not have been emitted during the observation.
It does not send commands, validate every message's contents, or inspect UDP.
UDP currently uses zero padding for an Android hotspot workaround, so the BLE
single-delimiter assertion must not be applied directly to UDP datagrams.

To inspect GatasConnect UDP instead:

```bash
OPENACE_DEVICE_URL=http://192.168.178.227 .venv/bin/pytest -s -rs tests/test_cobs_udp.py
```

The test needs GatasConnect and GatasConnectUDP enabled, and binds UDP port 3000
on the local interface used to reach the device. It temporarily sets the
GatasConnectUDP server IP to that interface, then restores the original setting
without saving to flash. Configuration writes may mark the device dirty. The
test checks each datagram's COBS frame and permits its trailing zero padding;
it cannot distinguish extra delimiters from this padding. A skipped test prints
which modules must be enabled when run with `-rs`.

The protocol type byte is the first byte after COBS decoding. The following is
the protocol inventory, not a promise that every type appears on the BLE stream:

| Type | Message | Role in OpenAce |
| --- | --- | --- |
| 1 | Aircraft position V1 | Incoming traffic; deprecated |
| 2 | Ownship position request V1 | Legacy outgoing position request |
| 3 | Aircraft configuration V1 | Deprecated, no longer defined |
| 4 | Select aircraft | Incoming selection command |
| 5 | Aircraft configuration V2 | Outgoing configuration broadcast |
| 6 | GDL90 | Outgoing Bluetooth bridge payload |
| 7 | Set WiFi mode | Incoming command |
| 8 | Aircraft position V2 | Incoming traffic |
| 9 | Aircraft position V3 | Incoming traffic with pressure altitude and QNH |
| 10 | Ownship position request V2 | Outgoing position request |
| 11 | Ownship pressure V1 | Incoming pressure and QNH |
| 12 | Device action V1 | Incoming Bluetooth action with boot ID |

Traffic requests depend on GPS fix and configuration; ground stations also
require recent radio traffic. These conditions do not guarantee nearby traffic.

Validate direct radio traffic with a second transmitting GATAS:

```bash
OPENACE_DEVICE_URL=http://192.168.178.227 .venv/bin/pytest \
  --run-radio-traffic tests/test_aircraft_tracker_radio.py
```

Use `--headed` to watch the browser. Playwright traces and screenshots are
retained for failures under `test-results/`.

The suite creates unique temporary aircraft and removes them afterward.
The ForeFlight discovery test listens on an unused local UDP port, verifies the
device does not send to it before discovery, advertises it to the device, and
then requires several GDL90 packets including a heartbeat.
It skips if this computer is already registered or all device port slots are
occupied, because the device cannot register a new port in those conditions.
The flash persistence test temporarily changes the active aircraft category,
calls `SaveBr`, and uses the `GATAS_DEBUG`-only `CompareBr` endpoint to verify
the flash contents immediately. It restores and saves the original aircraft
record before completing; no device restart is required.
