# LR2021 review against develop

Reviewed LR2021 at `7086c33ebd73d3c23ab18e6a74bb410443f5f787` against develop at `ff199940bcd5648a7b3c29743d5e279c313033bd`. Git reports two best merge bases, `fd90d69ecf9a619c1e73cc2e12d78b33294197c4` and `f224830d72ba120c63de5da67227e8de81526f58`. Their trees differ only in README and CHANGELOG. The implementation review used the full `fd90d69..7086c33` tree diff and checked the alternate base for those two files.

## Prior findings

| Severity | Finding | Current status |
|---|---|---|
| — | JSON-to-INI upgrade findings | **Withdrawn.** Current configuration storage is INI. Migration from older JSON firmware intentionally requires users to convert to INI and reconfigure before use; preservation of old JSON settings is not a compatibility requirement. The missing-capabilities and sample-identity upgrade scenarios are not open defects under this agreed migration policy. |

## New confirmed findings

### BMP580 soft-reset NACK — fixed and tested on hardware

**Location** `src/lib/bmp580/ace/src/bmp580.cpp:83`.

**Scenario.** Start the GATAS dual-LR2021 board with a BMP580 on I²C. The chip ID read succeeds, and the sensor executes the soft reset while withholding the final ACK.

**Evidence.** The generic register writer requires precisely two acknowledged bytes (`:52`). The installed Pico SDK returns a short write for a data NACK (`hardware_i2c/i2c.c:229`). Startup therefore returns HARDWARE_ERROR before checking RESET_COMPLETE and NVM readiness (`bmp580.cpp:83`, `:89`), and the module never starts delivering sensor pressure. Bosch documents the soft-reset command's I²C response in section 7.36. [Bosch BMP580 datasheet](https://cdn-shop.adafruit.com/product-files/6411/BMP580.pdf#page=66)

**Repair.** Give the reset command its own write path. Accept the expected final-byte NACK as a provisional reset result after a successful chip ID read. Wait the specified reset time and use reset-complete and NVM status as the success criteria. Keep exact-length checks on ordinary configuration writes and fail on timeout, address failure or absent reset status. Test with an I²C fake returning a short write for reset, then valid status, and with an absent or unresponsive device. Verify startup and pressure updates on the board.

**Status.** Implemented the reset-specific write and status checks. The focused host test covers the short write, missing reset-complete status and a write error; the RP2040/pico_w build passed. Installed that build on the RP2040 at 192.168.178.143 via its RPI-RP2 boot drive. After reboot BMP580 reported poststatus 1 and pressure readings changed between 1012.3 and 1012.4 hPa. The physical I²C reset acknowledgement was not captured.

### BMP580 periodic conversion wait — fixed in source, hardware check pending

The callback now leaves the sensor in its configured 2 Hz NORMAL mode, checks data-ready once and reads a ready pressure sample without forcing a conversion or sleeping. Pressure conversion, compensation and source priority are unchanged. The focused host test covers no-ready, fresh-ready, consumed-ready and failed-read cases and asserts no configuration writes or sleeps. The RP2040/pico_w build was installed on 192.168.178.143; BMP580 initialized and pressure readings changed between 1012.3 and 1012.4 hPa. Callback timing was not measured on hardware.

### ADS-B height offset freshness — accepted behavior

**Location** `src/lib/adsbdecoder/ace/src/adsbdecoder.cpp:445`.

**Scenario.** Two nearby aircraft report agreeing GNSS-minus-baro differences, then continue sending fresh position frames while their TC19 updates stop reaching the receiver. The unit lacks a higher-priority ownship pressure source.

**Evidence.** The decoder sets or clears the cached offset only when a TC19 is handled (`adsbdecoder.cpp:379`). It subsequently attaches that offset to fresh radio positions, and `adsbdatacollector.hpp:44` uses it for ellipsoid altitude. The tracker checks the age of the position (`src/lib/aircrafttracker/ace/trackerdata.hpp:187`, `:243`) and can use those two offsets to renew the traffic pressure estimate (`src/lib/aircrafttracker/ace/src/aircrafttracker.cpp:238`). The pressure candidate lifetime in `src/lib/core/ace/ownshipstate.hpp:51` does not limit the age of the repeatedly reused TC19 input.

**Disposition.** Accepted by Ries as no issue; no independent TC19 expiry will be added for this review item. The tracker performs the two-aircraft estimate and expires old positions. The decoder can still attach a cached offset to fresh positions when TC19 messages stop; this behavior is accepted, not claimed to be prevented by cache pruning or position expiry.

### Periodic RX reassignment clears the continuously listening ADS-B FIFO — fixed, hardware check pending

**Location** `src/lib/radiotuner/ace/src/radiotunerrx_v2.cpp:287`.

**Scenario.** A dedicated LR2021 listens continuously on the same OOK profile and frequency across a periodic traffic-bias reassignment.

**Evidence.** Reassessment runs every ten seconds (`radiotunerrx_v2.cpp:89`). Rebuilding the schedule resets the selected slot index, so the task republishes the same control selection (`:129`, `src/lib/radiotuner/ace/radiotunerrx_v2.hpp:95`). The transceiver enters standby and calls listen (`src/lib/tranceiver/ace/src/abstracttransceiver.cpp:287`, `:336`). Even when LR2021 reuses its cached radio settings, listen clears the receive FIFO and restarts RX (`src/lib/tranceiver/ace/src/lr2021.cpp:193`, `:424`). An in-progress capture across that restart is lost. No packet loss rate was measured.

**Repair.** Preserve the last published effective profile and channel across schedule rebuilds and suppress duplicate controls for unchanged continuous OOK assignments. Keep real tuning changes, idle and re-enable, initialization, and driver recovery effective. Extend `radio_capabilities_test.cpp:180` to cover equal assignments across two rebuilds and verify that changed frequency or disable/re-enable still triggers a control message.

**Status.** The tuner preserves the selected ADS-B profile and channel across schedule rebuilds, avoiding redundant control when the selected assignment remains unchanged. Focused scheduler tests cover repeated rebuilds, channel changes and disable/re-enable; the RP2040/pico_w Debug build passed. Driver recovery remains separate. Live reception and throughput have not been tested.

## PR review follow-up: correction search limit

Addressed the errorCorrect.hpp performance thread: maximum flagged bits reduced from six to four, bounding correction to 15 non-empty candidates instead of 63. Invalid frames with more flags are rejected without mutation; already-valid frames still pass. New boundary coverage and existing adsb_test (18 cases) and mode_s_test (2 cases) passed. Recording replay counts remain 17/4901. Pico timing and live reception effects are not measured; frames needing five/six flagged-bit searches are intentionally no longer repaired.

## PR review follow-up: ADS-B test configuration dependency

Addressed the mode_s_test CMake thread: removed Config/IniDocument production sources from the unit target. Moved the unchanged live aircraft-selection and INI-update case to testing/integration/adsb_config_integration_test.cpp, retaining real configuration coverage there. No new parser abstraction is needed; unit tests already use MockConfig. Both mode_s_test and adsb_config_integration_test passed via CTest.

## Accepted module behavior

Dump1090Client publishes received frames independently of whether a decoder subscribes. Its received-input counter does not imply decoding or downstream delivery. A decoder startup dependency is not required; the earlier missing-listener finding is withdrawn.
