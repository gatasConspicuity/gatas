# LR2021 Mode S reception on RP2040

## Implementation and scope

Start from firmware `a3303f1c981a4011ab1db3c178b5171614f04674` on LR2021 with
the working-tree changes described below. Keep the existing RF profile, verify
the register setting in B, classify raw Manchester captures, and pass only
CRC-valid DF17 to the existing CPR and tracking code. Compare the two images on
one antenna. This is a ground experiment. New builds default to B (Mode S).
Use `-DGATAS_MODE_S=OFF` for A. Existing CMake caches retain their selection
until explicitly changed with `-DGATAS_MODE_S=ON` or `OFF`.

The assignment assumed a header-specific DF17 sync pattern in GATAS. The actual
`CountryRegulations::PROTOCOL_ADSB` already detects the entire preamble. A
means the original DF17 decoder policy, **not** ADSBee's 0xA902 detector.
B adds strict nominal-length classification to this same RF capture. Neither
image prepends DF bits. The comparison measures decoder behavior with an
unchanged front end. It cannot establish a sensitivity improvement.

## Upstream comparison

Inspected [ADSBee at c9d173b](https://github.com/PantsForBirds/adsbee/tree/c9d173bdcb58b3a36ec3d95ed9075fb6a611989f/firmware/adsbee_1421/ti/lr2021)
including `lr2021_ook_adsb.hh`, `lr2021.cpp`, `lr2021.hh` and
[the detector tests](https://github.com/PantsForBirds/adsbee/blob/c9d173bdcb58b3a36ec3d95ed9075fb6a611989f/firmware/adsbee_1421/ti/host_test/test_lr2021_ook_adsb.cc).
The root [license](https://github.com/PantsForBirds/adsbee/blob/c9d173bdcb58b3a36ec3d95ed9075fb6a611989f/LICENSE) is GPLv3.
No upstream code or patch was imported. [PR 266](https://github.com/PantsForBirds/adsbee/pull/266)
landed as 81484c3, present in [1421 0.3.11-rc5](https://github.com/PantsForBirds/adsbee/releases/tag/adsbee_1421-0.3.11-rc5).
Subsequent changes address completed reads (eb7ed01), drain handoff (ed3781e),
4 ms sweeps (f616822), six drain slots (05b2bff), bus ownership (b21b84d)
and an 11-packet watermark (88c6e01). [PR 512](https://github.com/PantsForBirds/adsbee/pull/512)
concerns RSSI and is out of scope.

| Setting | ADSBee MODE_S | GATAS A and B |
| --- | --- | --- |
| RF | 1090 MHz OOK, 2 Mchips/s, 3.076 MHz bandwidth | Same, shaping off, full modulation depth |
| Detector | Preamble chips 0–15 | Same. Chronological 1010000101000000, first chip in bit 0. SPI command 02 88 02 85 0f 00 00, length minus one, no repeat, falling edge, SFD length zero |
| Sync | Zero length | Zero length. Order flag irrelevant without sync bits |
| Gain | Fixed 13 unless overridden | Existing ookGain default 13. No override in bench configuration |
| Frame | Fixed 14 decoded bytes, inverted hardware Manchester, hardware CRC off | Fixed 28 packed bytes, chip pairs 10 → 1 and 01 → 0 after software inversion. No hardware encoding, address filter or CRC |
| FIFO | 256 bytes, high 154, low 0, DIO6 FIFO IRQ with periodic sweep | 256 bytes, RX_DONE plus overflow IRQ on configured DIO, no threshold IRQ. At most nine whole captures per level snapshot |
| Receive | Continuous 0xffffff | Same. Clear on slot start or recovery only. Leave incomplete tail for next RX_DONE |

The existing driver reads 0xF30150 before OOK, masks only bits 7–0 to
0x18 after setting gain and restores the saved low byte and automatic gain
on leaving OOK. B checks low-byte readback before listening. Failure sets the
HAL error and uses existing bounded radio recovery. The vendor PRAM loader is
unchanged. Upstream describes the byte as disabling saturation blanking.
No independent silicon compatibility matrix or public register semantics were
established. Only the existing GATAS setting on the observed revision is tested.
Do not infer support on other silicon. ADSBee also clears a bit in 0xF30844 for
its hardware decoding path. GATAS keeps software Manchester and does not add
this undocumented write. No change to SPI ownership or scheduling.

A capture starts after the 8 µs preamble and occupies 112 µs even for a
56 µs reply. After a short frame the remaining 56 µs may hide another
preamble. A second transmission starting less than 120 µs after the first
preamble can overlap the capture. The queue test verifies two *delivered*
captures, including garbage after bit 56. Airborne misses during this interval
cannot be counted from a single receiver. A conducted test would need a
shielded source with known short/long spacing. No RF test transmission was made.
The queued timestamp is assigned at FIFO service with whole-second resolution.
It is unsuitable for MLAT.

## Reported pressure settings

B exposes two age-labelled readings and a separate Local QNH estimate in
ADSBDecoder Monitor. The `modeS` object in `/api/ADSBDecoder.json` counts
reports and is also available at `/api/ADSBDecoder/modes.json`. These settings
never feed ownship pressure altitude.

- **ADSB setting** is the latest CRC-accepted DF17 type 29 subtype 1
  report. ME bits 21–29 encode 800 + (raw − 1) × 0.8 hPa, with zero
  unavailable. See [FlightAware's target-state decoder](https://github.com/flightaware/dump1090/blob/master/mode_s.c).
- **Comm-B setting candidate** is inferred for clean DF20/21 replies
  consistent with BDS 4,0. Require status bit 27, MB bits 28–39 carrying
  tenths of hPa above 800, a 900–1100 hPa plausibility range, consistent
  status fields and zero reserved bits. The BDS register and address
  parity are unverified. Other registers can resemble this pattern.
  See [BDS 4,0](https://mode-s.org/1090mhz/content/mode-s/7-ehs.html)
  and [Comm-B inference](https://github.com/flightaware/dump1090/blob/master/comm_b.c).

Reports expire after 150 seconds in Monitor. Each is the most recent
setting for that format, potentially from a different aircraft. This
setting could be QNH, QFE or standard pressure. Neither field measures
ambient pressure at ownship. Use an authoritative local setting for
flight. The estimate is for diagnostics only. It never replaces measured pressure
or changes the altitude sent to other systems.

**Local QNH estimate** uses at most six distinct ICAO addresses with
fresh, radio-derived positions. A source must be within 10 km horizontally
and 750 m vertically at the last position, no more than 10 s ago. Own
position must be fresh within 5 s. A clean uncorrected type 29 setting
must follow a qualifying position and be at most 30 s old. A repeated
address replaces its vote. Exclude values outside 900–1100 hPa, unavailable
values, Comm-B inferences and the two bins flanking 1013.25 hPa (1012.8
and 1013.6). This deliberately withholds genuine QNH near standard pressure.
Two or more eligible aircraft must agree within one 0.8 hPa bin across
the entire set. Show their arithmetic mean to 0.1 hPa and the count, or
Unavailable. Resolution is not accuracy. The filters and sample count are
engineering choices. Multiple pilots may have selected the same QFE or
another setting inappropriate for this site.

## Own transponder pressure altitude

Both builds accept clean, uncorrected DF17 TC9–18 from the onboard receiver.
B also checks DF4 and DF20 address parity against the selected aircraft’s
24-bit ICAO. Only AC13 feet with M=0 and Q=1 are supported. DF20 can
corroborate a DF4 or DF17 report but cannot establish or refresh it alone.
An address match is not authentication. Ground stations, other address
types, zero and all-ones addresses are excluded.

For initial confirmation, two reports separated by 100 ms to 5 s must agree within 100 ft.
Monitor shows **Own transponder** until 30 seconds after the last qualifying
DF4 or DF17. On a profile change, check that the previous ICAO immediately
loses eligibility, including when switching back. Confirm on the aircraft
that the receiver can decode the nearby transponder and compare against
the encoder. The desktop tests replay frames and do not verify RF reception.

A fresh physical sensor takes priority over the two-aircraft fallback.
With fresh own GNSS, the fallback subtracts the mean of two GNSS-minus-baro
differences agreeing within 30 m and at most 30 s old. References must be
within 10 km horizontally and 750 m vertically when admitted.

## Build and flash

Run from `firmware/src/pico` with the project Pico SDK and FreeRTOS environment.
For B set `GATAS_MODE_S=ON`. For instrumented comparisons set
`GENERATE_RUN_TIME_STATS=ON` in both builds. This enables the FreeRTOS microsecond
runtime counter and the task diagnostics report. CMake caches both settings.

```sh
rtk proxy cmake -S . -B Release_build_2040 -G Ninja -DCMAKE_BUILD_TYPE=Release -DPICO_PLATFORM=rp2040 -DPICO_BOARD=pico_w -DGATAS_UART_OVER_USB=1 -DGATAS_MODE_S=OFF -DGENERATE_RUN_TIME_STATS=OFF
rtk proxy ninja -C Release_build_2040
```

For Pico 2 W use Release_build_2350, rp2350-arm-s and pico2_w.
With only the intended Pico W attached, use the device's USB boot action,
verify RPI-RP2/INFO_UF2.TXT and run `rtk proxy sh rp2040.sh Release` from
the configured source folder. For an archived image copy that exact UF2 to
the mounted RPI-RP2 instead. Verify mode after reconnecting. Never flash
a Pico 2 image on RP2040. No config save is needed.

## Daytime test sheet

Record site, antenna and feed, board, version, gain, configuration digest,
UF2 digest, UTC start/end and traffic reference for each window. Keep TX
disabled. Use identical RF conditions, allow startup to settle, and sample
the following endpoints at both boundaries and every 30 s. Prefer matched
receivers and a calibrated splitter. Otherwise alternate A/B/A/B in equal
10–15 minute windows. Discard reset or changed-configuration intervals.

```sh
rtk proxy curl -fsS http://192.168.178.227/api/ADSBDecoder/modes.json
rtk proxy curl -fsS http://192.168.178.227/api/ADSBDecoder.json
rtk proxy curl -fsS http://192.168.178.227/api/Lr2021_0.json
rtk proxy curl -fsS http://192.168.178.227/api/RxDataFrameQueue.json
rtk proxy curl -fsS http://192.168.178.227/api/Sx1262_0.json
rtk proxy curl -fsS http://192.168.178.227/api/Sx1262_1.json
```

Use unsigned 32-bit deltas per elapsed second. CPU busy percentage is
100 × (1 − ΔidleUs / (2 × ΔuptimeUs)) on the dual-core board. decodeUs is
elapsed handler time including preemption. Record maximum maxDecodeUs, minimum
heapFree and maximum observed pool32Used (out of ten). Sampled pool occupancy
can miss transient peaks. Include RX_DONE, queue drops, partial snapshots,
overflows, timeouts, rearm failures, resets, SPI errors and other protocol
counts. Detector-only IRQ and precise arrival times are unavailable.

valid17 includes corrected17. last17 is the latest uncorrected CRC-valid frame.
last11 is a clean DF11 with zero syndrome. An all-zero placeholder means none.
DF11 with interrogator overlay and address-parity replies are never treated
as DF17 CRC errors. DF4 and DF20 can contribute to ownship as described above. No non-DF17 reply creates a traffic track. df indexes
0–31, short and long are available in B. They include clean supported
non-DF17 replies and DF17 candidates with reliable or CRC-recovered headers.
Manchester defects may overlap DF17 counters. Invalid header chips alone
cannot select a length. truncated counts a decoded payload too short for
its reliable DF. partialFifo is a remainder, not proof of truncation.
Record unique CRC-valid ICAOs from a complete independent frame log if
available. Polling last17 gives a lower bound only.

The proposed 95% valid DF17 rate threshold requires comparable traffic.
Independent reference traffic or conducted coverage is needed before
drawing conclusions about losses. Leave B experimental. Restore A on
instability, FIFO faults, tracking regressions or other radio degradation.

## Live RP2040 observation

Five ten-minute windows were sampled on the RP2040 connected to the
operational antenna at `.227`, with TX disabled. Their profile-enabled images
were built before the user's later `main.cpp` change that disabled GDL90,
GDLoverUDP and AirConnect. Therefore these windows prove live reception by the
Mode S decoder, but do **not** verify behavior with the reduced service set.
The configuration digest remained
`514809070d6d0f7e3ec8db16b21cd8f359f2f8bc267cd553c611bb4552a9698d`. Each row
is a ten-minute capture; counters are deltas. Traffic varied substantially,
so counts are evidence of reception, not a controlled sensitivity comparison.

| Window | Decoder | DF17 valid (corrected) | Clean DF11 | Short / long classified | RX packets | CPU busy | Minimum heap | FIFO / rearm / timeout faults |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| A01 | DF17 policy | 588 (107) | — | — | 9,048 | 1.18% | 992 B | 0 / 0 / 0 |
| B01 | Mode S | 43 (22) | 9 | 211 / 117 | 1,800 | 0.97% | 992 B | 0 / 0 / 0 |
| B02 | Mode S | 1,194 (276) | 273 | 2,897 / 2,861 | 18,170 | 1.61% | 872 B | 0 / 0 / 0 |
| A02 | DF17 policy | 151 (49) | — | — | 3,481 | 1.14% | 872 B | 0 / 0 / 0 |
| B03 | Mode S | 569 (162) | 112 | 1,960 / 1,792 | 12,418 | 1.49% | 872 B | 0 / 0 / 0 |

The final B03 sample at `2026-12-15T08:50:27Z` reported last valid DF17
`8f40643c9909d48e3804219aeb07` and last clean zero-syndrome DF11
`5f40643cc276cf`. In that window the Monitor displayed an ADS-B selected
pressure report and an inferred Comm-B candidate, but **Local QNH estimate
remained Unavailable** because the live aircraft did not satisfy the nearby
consensus rule. No local QNH value was established.

After the user disabled GDL90, GDLoverUDP and AirConnect in `src/pico/main.cpp`,
the RP2040 A and B images were rebuilt in Release. The 09:28 local build outputs
are [A](../src/pico/Release_build_2040/mode-s/A/GATAS_rp2040.uf2) and
[B](../src/pico/Release_build_2040/mode-s/B/GATAS_rp2040.uf2); both use
`GATAS_MODE_S_PROFILE=OFF`, and B uses `GATAS_MODE_S=ON`. Their SHA-256 values
are `e96cd7b81c83aaea16aa5c8d71286a73eb7e56f3aaaf4eaf4335ab2c45a69ded` (A)
and `00b96287d5b8fae127fb00caeadc4e1968fe1c80e5605e159c39bf2d73fca234` (B).
Linker RAM is 225,368 bytes for both; linked flash is 1,737,192 bytes for A
and 1,741,480 bytes for B. These post-edit builds were not flashed or verified
over the antenna at that point.

Current-source RP2350 A/B Release images were also built for `pico2_w` with
`rp2350-arm-s`; they were compile/link checked only and were not flashed. Their
SHA-256 values are `792f4415d90cb56a8838cffe5d391ba9ad78638585053a802949829c74fb4c58`
(A) and `1ac63a1643f922b1c20af85ebe844f3c5d0b41223cbee7deb696ef039f6ae7a4` (B).
The B build uses `GATAS_MODE_S=ON` and `GATAS_MODE_S_PROFILE=OFF`.

The final planned A03 window could not be collected after B03 because the
device became unreachable. The post-edit B image was later built and copied
using `rp2040.sh`. Its CMake cache had `GATAS_MODE_S=ON` and
`GATAS_MODE_S_PROFILE=OFF`; its UF2 SHA-256 is
`9a63169dada96380e67f26f233e116683b180840148e80328fc6a99cab5040dc`, and the
running firmware reports build timestamp `2026-12-15 09:12:17Z`. The device
returned to the network with `mode=MODE_S`; the disabled GDL90, GDLoverUDP and
AirConnect endpoints returned 404.

A ten-minute live sample of that reduced-service B image ran from
`2026-12-15T09:13:59Z` to `2026-12-15T09:23:59Z` over the same antenna. It
recorded 291 valid DF17 frames (87 corrected), 201 invalid DF17 frames, 39
clean DF11 replies, 1,280 unverified Mode S frames, 971 short and 801 long
classifications, and 6,472 LR2021 receive packets. The final sampled valid DF17 was
`8d89635458b5066cb6f0a25e112a`; the final clean DF11 was `5d896354be14e3`.
The minimum sampled free heap was 904 bytes and sampled pool32 usage stayed at
zero. FIFO overruns, rearm failures, RX timeouts, unexpected timeouts, SPI
errors and queue-full count remained zero. Twenty partial FIFO snapshots were
counted; a remainder is not evidence that a complete frame was lost. CPU
profiling was off in this build. The device remained reachable at the end of
the sample. The configuration digest reported at the end was
`514809070d6d0f7e3ec8db16b21cd8f359f2f8bc267cd553c611bb4552a9698d`.
The 904-byte free-heap minimum is a narrow sampled reserve; this run did not
measure task stack high-water marks or transient heap lows.

This verifies DF17 and clean DF11 reception with the reduced service set on
the current B image. It does not provide a matched post-edit A window, a
comparative sensitivity result, or a live local QNH estimate. The estimate
was unavailable in the final sample because eligible aircraft did not
converge on an in-range selected setting.
