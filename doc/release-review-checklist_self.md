# LR2021 Release Work Plan

This document is the active work plan for resolving the LR2021 review findings. Review baseline: 16 December 2026, `LR2021` at `52daf60a` against `master` at `fd90d69e`. Earlier build measurements and review claims are historical unless the status below says they were rechecked.

## Working instructions

- Start with the highest-priority open item, unless the user selects another item. Inspect the owning source and current Git state before changing it.
- For a failing test, establish whether its expectation matches the requirements and source behavior before changing either. Fix the source when the test is correct; change the test only with evidence that its expectation is wrong or obsolete.
- Record focused test/build evidence and distinguish desktop, hardware, and deployed-system results. Do not mark an item done from source inspection alone when its closure needs runtime evidence.
- When an item is completed, remove it from active work or move it to **Completed decisions** with its status and evidence. Keep this document current in the same task.
- Items marked **Needs hardware/deployment** require the named board, traffic setup, or deployed service. Continue independent source and desktop work without claiming the external check is complete.

## Completed decisions

- **M01 · Timer service stack headroom — accepted.** The timer stack changed from 1,024 to 128 words, freeing 3,584 bytes of static storage. The user had accepted this slight increase on 15 December. A later RP2040 Debug/Pico Probe measurement showed a 59-word high-water mark (236 bytes minimum free) out of 128 under the current profile. This is minimum free since task start, not current free space. RP2350 and combined-load stress were not measured; those extra measurements are outside the accepted closure for M01. Configure with `-DGENERATE_RUN_TIME_STATS=ON` for future checks.
- **M03 · Account for packet loss before the RX queue — complete.** SX1262 now records valid RX frames lost when receive-frame pool allocation fails. Desktop coverage verifies SX1262 allocation-failure accounting, RX queue-full accounting, and delivery of all nine complete LR2021 FIFO captures with the restored DF17 prefix. The focused transceiver suite passes (54 cases, 495 assertions), and the RP2040 firmware build passes. The available-device snapshot showed no queue drops during normal operation but did not include combined radio and BLE/UDP stress; that hardware run remains unverified.
- **V03 · TC20–22 altitude interpretation — complete against dump1090/readsb behavior.** FlightAware dump1090 and readsb decode the 12-bit AC altitude with the Q-bit/Gillham rule, returning feet for airborne positions; rs1090 likewise decodes the ALT field as AC12 and marks TC20–22 as GNSS source. GATAS follows the same interpretation and converts the returned feet to metres. CRC-valid unit and integration fixtures cover TC20, TC21 and TC22. The pyModeS implementation differs by treating TC20–22 ALT as a raw metre count; the Riddle's example output is not evidence for that path because its sample frame is TC11. No TC20–22 frame was seen in a 60-second capture from the local PiAware feed. The implementation is accepted based on the dump1090/readsb decoder behavior selected by the user; no real TC20–22 capture was available.
- **V01 · Shipping profiles on RP2040 and RP2350 — accepted by user.** The user reports both boards and the shipping combinations have been tested many times. No repeat run was made during this review. The previous RP2040 captures and current Release artifacts remain supporting context, not a new matched traffic comparison. P01 reception and C09 watchdog fault injection are accepted with this item and were not separately repeated.

## Active work

### M02 · Bound configuration-read memory

Dynamic API reads and POST uploads share two 1 KiB blocks and one 4 KiB
block. Full configuration reads use the large block. Smaller API reads start
with 1 KiB and retry with 4 KiB if the output exceeds the small block.
Reads return HTTP 503 when a suitable response cannot be buffered. TCP copies
pooled response data before httpd releases the file. Three POST contexts track
bodies by connection and release their blocks after completion or disconnect.
DELETE requests count their body bytes without allocating a body buffer.

The Pico W Debug firmware build passed. A host callback check with mocked
lwIP and the real allocator covered overlapping reads and writes, pool
exhaustion, response size limits, and buffer reuse after interrupted uploads.
On-device verification remains open. Run the
[concurrent-read device test](../testing/device_ui/tests/test_config_concurrent_reads.py)
against the updated firmware to check one full read and two parallel section
reads for byte-for-byte correctness.

### V02 · Deployed end-to-end paths

**Current evidence:** Firmware and Companion source serialize ownship V3 type 14; the server UDP handler recognizes and routes it. The focused server test `ownship_v3_pressure_is_stored_and_delivered_without_receiver_correction` passes. Firmware `gatasconnect_test` and `ownship_pressure_test` pass. Companion `CobsMessagesTest` passes all 11 cases in Android Debug and Release. The aggregate Companion `allTests` task cannot complete its iOS simulator target because the required Xcode simulator SDK is unavailable.

On RP2040 `.227`, the user-approved module-list update was saved (`dirty=false`) and the device restarted. The saved size is now 3,416 bytes, and the modules remained initialized after restart. GatasConnect reports `UDP + BlueTooth` and one BLE COBS subscriber. GatasConnectUDP reports a connection, 318 sent and 316 received packets, and zero buffer-allocation or send errors. Gdl90Service reports 332 ownship and 485 traffic updates, with zero encoding or tracking failures; GPS fix is present. These are cumulative live counters observed after restart. They establish active paths, but do not prove deployed V3 pressure acceptance or altitude agreement. The public server web root responds, but that does not verify its UDP service.

**Next action:** Establish deployed type 14 acceptance with server-side evidence and verify pressure-present/expired payloads. Then check subscription/disconnect, profile changes, GDL90 ownship/traffic altitude agreement, save failure, and cold boot. A saved configuration surviving the warm restart is now confirmed; no cold power cycle was performed.

**Close when:** The scenarios pass against the deployed server and the installed firmware, including type 14 acceptance.

## Deferred work

These are not release criteria. Revisit only when the user asks or evidence makes them release-relevant.

- **C05 · Airborne CPR pair age:** Desktop regression passes (62 assertions) for both parity orders after 60 seconds with intervening velocity updates and maintenance. No coordinate error was established, and the collector has no per-frame CPR age check. Define the acceptable age boundary and timer-wrap behavior before changing the [pair assembly](../src/lib/adsbdecoder/ace/adsbdatacollector.hpp#L124).
- **C06 · Range filter reconsideration:** The fixed 30-second ignore interval and repeated-hit expiry pass desktop regression coverage (312 assertions), including filter widening and ownship position update. Moving-target replay and an actual GNSS first-fix transition remain unverified; filter changes do not clear existing entries immediately.
- **C10 · Raw INI identity validation:** Current source defaults invalid addresses to zero and leaves defaults when the selected profile is missing. Define the intended invalid-identity behavior while preserving unconfigured and ground-station states before changing [config.cpp](../src/lib/config/ace/src/config.cpp#L388).

## Known desktop findings

Validation recorded 22 December 2026. CTest reported 36/38 passing. `adsb_test` fails `Test filter below and above`: expected 4,577 reports, observed 4,901. Causation is unestablished; investigate before changing the expectation or source.

The focused transceiver suite now passes all 54 cases and 495 assertions after current decoder, detector, and preamble behavior were confirmed against source and the stale test setups were corrected.

Focused C05 and C06 tests pass. The CRC-valid synthetic V03 unit and ADS-B integration tests pass. Focused TX-disable queue-drain and desktop watchdog tests pass.
