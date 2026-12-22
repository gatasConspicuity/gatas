# LR2021 Release Work Plan

This document is the active work plan for resolving the LR2021 review findings. Review baseline: 16 December 2026, `LR2021` at `52daf60a` against `master` at `fd90d69e`. Earlier build measurements and review claims are historical unless the status below says they were rechecked.

## Working instructions

- Start with the highest-priority open item, unless the user selects another item. Inspect the owning source and current Git state before changing it.
- For a failing test, establish whether its expectation matches the requirements and source behavior before changing either. Fix the source when the test is correct; change the test only with evidence that its expectation is wrong or obsolete.
- Record focused test/build evidence and distinguish desktop, hardware, and deployed-system results. Do not mark an item done from source inspection alone when its closure needs runtime evidence.
- When an item is completed, remove it from active work or move it to **Completed decisions** with its status and evidence. Keep this document current in the same task.
- Items marked **Needs hardware/deployment** require the named board, traffic setup, or deployed service. Continue independent source and desktop work without claiming the external check is complete.

## Completed decisions

- **M01 · Timer service stack headroom — accepted.** The timer stack changed from 1,024 to 128 words, freeing 3,584 bytes of static storage. The user had accepted this slight increase on 15 December. A later RP2040 Debug/Pico Probe measurement showed a 59-word high-water mark (236 bytes minimum free) out of 128 under the current profile. This is minimum free since task start, not current free space. RP2350 and combined-load stress were not measured; those extra measurements are outside the accepted closure for M01. `GATAS_FREERTOS_DIAGNOSTICS` remains available for future checks.
- **M02 · Bound configuration-read memory — complete.** INI configuration responses use one 4,201-byte static buffer; overlapping reads receive HTTP 429 with `Retry-After: 1`. The RP2040 Pico W Debug firmware built and was verified after flashing. `testing/device_ui/tests/test_config_read_slowdown.py` passed on `192.168.178.227` with 32 bursts of four simultaneous full-config reads, confirming intact 200 responses, valid slowdown replies, and recovery on the next read. A 16-client burst reset connections, above the tested concurrency. JSON responses remain unchanged.
- **M03 · Account for packet loss before the RX queue — complete.** SX1262 now records valid RX frames lost when receive-frame pool allocation fails. Desktop coverage verifies SX1262 allocation-failure accounting, RX queue-full accounting, and delivery of all nine complete LR2021 FIFO captures with the restored DF17 prefix. The focused transceiver suite passes (54 cases, 495 assertions), and the RP2040 firmware build passes. The available-device snapshot showed no queue drops during normal operation but did not include combined radio and BLE/UDP stress; that hardware run remains unverified.

## Active work

### Tagged version bytes · Needs release tag

**Current status:** HEAD `85981b5e` has no exact Git tag, so the tagged artifact has not been checked.

**Next action:** When the release tag exists, build that exact source and inspect serialized version bytes against the tag/build constants.

**Close when:** The artifact built from the exact release tag reports matching version bytes.

### V03 · Confirm TC20–22 altitude interpretation

**Current evidence:** DO-260C section 2.2.3.2.3.4.2–.3 specifies the same Q-bit encoding for geometric altitude; the synthetic Q=1 test passes for TC20, TC21 and TC22. `libmodes` uses AC12 and firmware converts feet to metres. Independent decoded captures remain outstanding.

**Next action:** Compare captured or independently generated TC20–22 vectors with an independent decoder and the applicable specification. Resolve whether the source vectors support the current feet-to-metres path before changing production code.

**Close when:** Independent vectors confirm the decoded altitude and units for all three type codes, or a source fix and regression test are in place.

### V01 · Verify the shipping combination on hardware

**Next action:** On RP2040 and RP2350, test the release clock/network setup with mixed-radio and dual-LR2021 profiles. Replay identical traffic with Monitor off and on; record accepted frames/s, CRC results, FIFO/queue losses, watchdog resets and stack/heap minima. Use the [receiver procedure](../testing/lr2021-mode-s.md#L125).

**Needs hardware:** Both boards, the shipping radios and repeatable traffic are required. Existing RP2040 captures cover earlier configurations only.

**Close when:** The same traffic and measurements are recorded for the shipping combination on both boards.

#### P01 · ADS-B reception

Compare identical boosted-slot runs. Record valid DF17/s, queue drops and FIFO overruns. Earlier RP2040 A/B observations used variable traffic and do not close this item.

#### C09 · TX watchdog

Inject backward PPS correction and missing TX_DONE on hardware; verify recovery. The focused desktop test passes (12 assertions), but the requested fault checks remain hardware-only.

### V02 · Deployed end-to-end paths

**Current evidence:** Local server source recognizes and routes V3 type 14. Local source paths and selected INI persistence operations were checked; deployed acceptance is unknown.

**Next action:** With the deployed server and device available, verify UDP/BLE relay, subscription/disconnect, pressure present/expired, profile changes, GDL90 ownship/traffic altitude agreement, save failure, retained reboot and cold boot.

**Close when:** The scenarios pass against the deployed server and the installed firmware, including type 14 acceptance.

## Deferred work

These are not release criteria. Revisit only when the user asks or evidence makes them release-relevant.

- **C05 · Airborne CPR pair age:** Desktop regression passes (62 assertions) for both parity orders after 60 seconds with intervening velocity updates and maintenance. No coordinate error was established, and the collector has no per-frame CPR age check. Define the acceptable age boundary and timer-wrap behavior before changing the [pair assembly](../src/lib/adsbdecoder/ace/adsbdatacollector.hpp#L124).
- **C06 · Range filter reconsideration:** The fixed 30-second ignore interval and repeated-hit expiry pass desktop regression coverage (312 assertions), including filter widening and ownship position update. Moving-target replay and an actual GNSS first-fix transition remain unverified; filter changes do not clear existing entries immediately.
- **C10 · Raw INI identity validation:** Current source defaults invalid addresses to zero and leaves defaults when the selected profile is missing. Define the intended invalid-identity behavior while preserving unconfigured and ground-station states before changing [config.cpp](../src/lib/config/ace/src/config.cpp#L388).

## Known desktop findings

Validation recorded 22 December 2026. CTest reported 36/38 passing. `adsb_test` fails `Test filter below and above`: expected 4,577 reports, observed 4,901. Causation is unestablished; investigate before changing the expectation or source.

The focused transceiver suite now passes all 54 cases and 495 assertions after current decoder, detector, and preamble behavior were confirmed against source and the stale test setups were corrected.

Focused C05, C06 and synthetic V03 tests pass. Focused TX-disable queue-drain and desktop watchdog tests pass.
