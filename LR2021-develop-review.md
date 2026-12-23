# LR2021 review against develop

Reviewed LR2021 at `7086c33ebd73d3c23ab18e6a74bb410443f5f787` against develop at `ff199940bcd5648a7b3c29743d5e279c313033bd`. Git reports two best merge bases, `fd90d69ecf9a619c1e73cc2e12d78b33294197c4` and `f224830d72ba120c63de5da67227e8de81526f58`. Their trees differ only in README and CHANGELOG. The implementation review used the full `fd90d69..7086c33` tree diff and checked the alternate base for those two files.

## Prior findings

| Severity | Finding | Current status |
|---|---|---|
| P1 | Upgrade can silently disable an SX1262 with a saved JSON profile missing capabilities | **Stale as originally stated; superseded by the confirmed upgrade finding below.** The old JSON profile is rejected and compiled INI defaults are selected; the SX1262 profile in those defaults supplies capabilities. The upgrade consequence is instead that defaults enable TX for the sample aircraft identity. |
| P2 | Status LED uses the LR2021 SPI clock pin on PICO_2RADIO | **Fixed in source.** Startup reads the selected board's signed `port5.ledPin` and validates it before configuring GPIO. The PICO_2RADIO value is -1, which also suppresses the timer. See `src/pico/main.cpp:364`, `src/pico/gatas_default_config.ini:158`, and `src/lib/idle/ace/src/idle.cpp:88`. |
| P2 | Dump1090 reports input with the ADS-B decoder disabled | **Open.** `Dump1090Client::postConstruct()` checks only TCP, and `processNewSentence()` increments `totalReceived` after publishing a bus message even if no decoder subscribed. Since the modules are independently enabled and load failure is possible, Dump1090 can accept input and report it as received without decoding/forwarding it. See `src/lib/dump1090Client/ace/src/dump1090client.cpp:6`, `:55`, `:65`, `src/pico/main.cpp:441`, `:448`, and `src/SystemGUI/src/components/modules.js:77`. Restore a startup dependency check for a successfully registered `ADSBDecoder`, so TCP is not started when the consumer is absent; test absent, failed, and initialized decoder startup cases. |

## New confirmed findings

### P1 — JSON upgrade can activate RF transmission under a sample aircraft identity

**Location** `src/pico/gatas_default_config.ini:16` and `src/lib/config/ace/src/config.cpp:74`.

**Scenario.** Upgrade a receive-only Waveshare Lite running develop with saved JSON settings to a stock LR2021 image. At first boot after the upgrade, before manual configuration, the unit obtains a GPS fix in a supported European TX zone.

**Evidence.** The INI validity check at `config.cpp:43` rejects the JSON and the boot path selects the compiled defaults. The default board is WAVESHARE_LITE and its SX1262 has the needed capabilities (`gatas_default_config.ini:7`, `:222`). The selected XX-XXX sample aircraft uses address 11329536 and sets OGN, FLARM and ADS-L to RX_TX (`:11`, `:16`). `Config::gaTasConfig()` reads these values (`config.cpp:395`), and the ownship position handler triggers regional TX scheduling (`src/lib/radiotuner/ace/src/radiotunertx_v2.cpp:194`, `:285`). The FLARM encoder uses the active aircraft address (`src/lib/flarmgatas/ace/src/flarm2024.cpp:113`) and the transceiver queues the frame once it has a fix (`src/lib/tranceiver/ace/src/abstracttransceiver.cpp:524`). This establishes the TX path in code. Over-air transmission was not tested.

**Repair.** Make the compiled sample aircraft receive-only. Preserve explicitly configured TX for valid INI profiles and the documented manual migration. In the config/device integration tests, seed develop-era JSON, start with the actual shipping defaults, simulate a valid fix in a European zone with a TX-capable radio, and assert that RX is scheduled and no TX request is emitted until an explicit aircraft profile enables it.

### P1 — BMP580 initialization treats its soft-reset NACK as a hardware failure

**Location** `src/lib/bmp580/ace/src/bmp580.cpp:83`.

**Scenario.** Start the GATAS dual-LR2021 board with a BMP580 on I²C. The chip ID read succeeds, and the sensor executes the soft reset while withholding the final ACK.

**Evidence.** The generic register writer requires precisely two acknowledged bytes (`:52`). The installed Pico SDK returns a short write for a data NACK (`hardware_i2c/i2c.c:229`). Startup therefore returns HARDWARE_ERROR before checking RESET_COMPLETE and NVM readiness (`bmp580.cpp:83`, `:89`), and the module never starts delivering sensor pressure. Bosch documents the soft-reset command's I²C response in section 7.36. [Bosch BMP580 datasheet](https://cdn-shop.adafruit.com/product-files/6411/BMP580.pdf#page=66)

**Repair.** Give the reset command its own write path. Accept the expected final-byte NACK as a provisional reset result after a successful chip ID read. Wait the specified reset time and use reset-complete and NVM status as the success criteria. Keep exact-length checks on ordinary configuration writes and fail on timeout, address failure or absent reset status. Test with an I²C fake returning a short write for reset, then valid status, and with an absent or unresponsive device. Verify startup and pressure updates on the board.

### P2 — BMP580 waits for conversion inside the shared periodic dispatch

**Location** `src/lib/bmp580/ace/src/bmp580.cpp:150`.

**Scenario.** After BMP580 startup succeeds, a configured sensor responds to I²C but takes tens of milliseconds to finish a high-oversampling conversion or fails to raise data-ready.

**Evidence.** The sensor callback waits up to 100 one-millisecond sleeps plus I²C transactions before returning (`:158`). ETL dispatch is synchronous. The same Idle task publishes the one-second event and subsequently dispatches its other periodic work (`src/lib/idle/ace/src/idle.cpp:130`). Even a healthy forced conversion at 128× pressure and 8× temperature oversampling takes about 82 ms before I²C overhead. The resulting delay affects work on this task, with RF scheduling impact unmeasured. [Bosch BMP580 datasheet, conversion timing](https://cdn-shop.adafruit.com/product-files/6411/BMP580.pdf#page=12)

**Repair.** Use consistent normal-mode sampling at the existing 2 Hz setting and read/publish only when a fresh data-ready flag is present. If forced mode is required, split trigger and completion across bounded work outside the shared dispatch. Preserve pressure units, compensation and the pressure-source priority. With an I²C fake, verify that a missing data-ready flag returns promptly and produces no update, then verify delivery of a later ready sample and measure periodic callback duration on-device.

### P2 — Old ADS-B height offsets can keep renewing ownship pressure

**Location** `src/lib/adsbdecoder/ace/src/adsbdecoder.cpp:445`.

**Scenario.** Two nearby aircraft report agreeing GNSS-minus-baro differences, then continue sending fresh position frames while their TC19 updates stop reaching the receiver. The unit lacks a higher-priority ownship pressure source.

**Evidence.** The decoder sets or clears the cached offset only when a TC19 is handled (`adsbdecoder.cpp:379`). It subsequently attaches that offset to fresh radio positions, and `adsbdatacollector.hpp:44` uses it for ellipsoid altitude. The tracker checks the age of the position (`src/lib/aircrafttracker/ace/trackerdata.hpp:187`, `:243`) and can use those two offsets to renew the traffic pressure estimate (`src/lib/aircrafttracker/ace/src/aircrafttracker.cpp:238`). The pressure candidate lifetime in `src/lib/core/ace/ownshipstate.hpp:51` does not limit the age of the repeatedly reused TC19 input.

**Repair.** Track time of the last clean, valid TC19 offset independently of position or general cache age. Apply an explicit freshness limit to both ellipsoid derivation and forwarding for pressure estimation. Preserve the existing radius, agreement threshold and pressure priority. Consider the documented 30-second input age when choosing the limit. Test fresh CPR frames with expired TC19 offsets, then fresh TC19 on both aircraft and confirm only the latter renews the estimate. No wire schema change is required.

### P2 — Periodic RX reassignment clears the continuously listening ADS-B FIFO

**Location** `src/lib/radiotuner/ace/src/radiotunerrx_v2.cpp:287`.

**Scenario.** A dedicated LR2021 listens continuously on the same OOK profile and frequency across a periodic traffic-bias reassignment.

**Evidence.** Reassessment runs every ten seconds (`radiotunerrx_v2.cpp:89`). Rebuilding the schedule resets the selected slot index, so the task republishes the same control selection (`:129`, `src/lib/radiotuner/ace/radiotunerrx_v2.hpp:95`). The transceiver enters standby and calls listen (`src/lib/tranceiver/ace/src/abstracttransceiver.cpp:287`, `:336`). Even when LR2021 reuses its cached radio settings, listen clears the receive FIFO and restarts RX (`src/lib/tranceiver/ace/src/lr2021.cpp:193`, `:424`). An in-progress capture across that restart is lost. No packet loss rate was measured.

**Repair.** Preserve the last published effective profile and channel across schedule rebuilds and suppress duplicate controls for unchanged continuous OOK assignments. Keep real tuning changes, idle and re-enable, initialization, and driver recovery effective. Extend `radio_capabilities_test.cpp:180` to cover equal assignments across two rebuilds and verify that changed frequency or disable/re-enable still triggers a control message.

## PR review follow-up: correction search limit

Addressed the errorCorrect.hpp performance thread: maximum flagged bits reduced from six to four, bounding correction to 15 non-empty candidates instead of 63. Invalid frames with more flags are rejected without mutation; already-valid frames still pass. New boundary coverage and existing adsb_test (18 cases) and mode_s_test (2 cases) passed. Recording replay counts remain 17/4901. Pico timing and live reception effects are not measured; frames needing five/six flagged-bit searches are intentionally no longer repaired.

## PR review follow-up: ADS-B test configuration dependency

Addressed the mode_s_test CMake thread: removed Config/IniDocument production sources from the unit target. Moved the unchanged live aircraft-selection and INI-update case to testing/integration/adsb_config_integration_test.cpp, retaining real configuration coverage there. No new parser abstraction is needed; unit tests already use MockConfig. Both mode_s_test and adsb_config_integration_test passed via CTest.
