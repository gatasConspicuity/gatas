# LR2021 review against develop

Reviewed branch changes from merge base `f224830` through `b87bf6f`, focusing on normal firmware upgrades, startup and traffic reception.

## P1 — Upgrading can silently disable an existing SX1262

A device running develop can retain a perfectly valid board profile containing the SX1262 pins but no `capabilities` field. Both branches use flash signature 250801. On upgrade, Config accepts that saved document as a whole. The SX1262 constructor calls `readCapabilities()`, which returns a zero mask for a missing field. Hardware initialization can succeed, but the RX and TX tuners then find no supported capability. The device can lose both conspicuity reception and transmission immediately after the upgrade.

Preserve the legacy SX1262 capability mask when the field is absent. Test a reboot with a saved develop profile and verify that an enabled SX1262 receives RX and TX assignments.

Code locations — `src/lib/config/ace/src/config.cpp:65`, `src/lib/tranceiver/ace/sx1262.hpp:164`, `src/lib/tranceiver/ace/src/abstracttransceiver.cpp:422`.

## P2 — The status LED uses the LR2021 clock pin on PICO_2RADIO

The supplied PICO_2RADIO profile sets its status LED to -1 because GP26 carries SPI1 SCK. Startup reads the top-level path `port5/O0`. The actual setting is under `PICO_2RADIO/port5/O0`, so the lookup returns its fallback, GP26. Startup drives the clock pin as a GPIO until AceSpi initializes it. Once SPI owns the pin, the Idle module still attempts to blink it and the configured LED-disable setting has no effect. The demonstrated fault is the wrong pin ownership during boot. Packet corruption after SPI initialization is unverified.

Resolve the LED setting through the selected hardware profile and preserve the signed -1 value. Verify a PICO_2RADIO startup skips LED initialization and the blink timer.

Code locations — `src/pico/main.cpp:366`, `src/pico/gatas_default_config.json:170`, `src/lib/idle/ace/src/idle.cpp:87`.

## P2 — Dump1090 can report receiving traffic with its decoder disabled

SystemGUI exposes Dump1090Client and ADSBDecoder as independent switches. On develop the client reported a missing dependency when the decoder was unavailable. On LR2021 its startup checks only the TCP client. With only Dump1090Client enabled, valid input increments its received counter, but the decoder never subscribes and no aircraft reach the tracker through that feed. The same symptom occurs if decoder initialization fails.

Keep message-bus delivery and restore a dependency check at startup. The decoder already loads first. Verify that disabling it produces an actionable module status.

Code locations — `src/lib/dump1090Client/ace/src/dump1090client.cpp:7` and line 45, `src/pico/main.cpp:447`, `src/SystemGUI/src/components/modules.js:76`.

## Verification

All 37 tests in the existing desktop build passed. The findings come from tracing the code and configuration. Hardware behavior was not exercised.
