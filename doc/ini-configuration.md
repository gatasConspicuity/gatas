# Firmware configuration in INI

The firmware stores UTF-8 configuration text in retained RAM and writes it to flash on explicit save. Boot tries retained RAM, flash, then the compiled default. It checks the signature and the bounded document before selecting a source. Firmware upgrades from JSON start with INI defaults. Keep the existing firmware and configuration backup for the upgrade test.

The [factory INI](../src/pico/gatas_default_config.ini) was derived from the previous factory JSON. The build embeds a compact copy without comments, leaving room within the 4 KiB store for device settings. Use `src/pico/gatas_local_config.ini` for local build settings. Overlay values replace matching keys in the factory INI.

## Format

Section and key names are case-sensitive. Each board-specific device has one section, such as `[WAVESHARE_LITE.AceSpi_0]` with a `clk` key. Each aircraft has a section named `aircraft.<id>`. Wi-Fi client records use `clients.0.ssid` and `clients.0.password`, with consecutive indices starting at zero. Aircraft protocol records use keys such as `protocols.0.OGN.mode`. Empty collections use a bare assignment such as `clients =`. Module names and default ports use comma-separated scalar lists.

Split assignments at the first equals sign. Spaces and tabs around keys and values are formatting. Whole-line comments start with `#` or `;`. Double quotes around an entire value preserve leading or trailing spaces. Interior quotes are literal, and values containing line breaks are invalid. The scanner accepts LF and CRLF and rejects duplicate keys and sections.

## Hardware settings

The `type` in `[hardware]` selects the board profile. Each module reads its settings from that profile, for example:

```ini
[PICO_2RADIO.AceSpi_1]
clk = 26
mosi = 27
miso = 8
spiNum = 1

[PICO_2RADIO.Lr2021_0]
cs = 20
busy = 21
dio1 = 9
spiDevice = AceSpi_1

[PICO_2RADIO.UbloxM8N]
tx = 0
rx = 1
pps = 18

[PICO_2RADIO.port5]
ledPin = -1
```

Radios and the BMP280 require `spiDevice = AceSpi_0` or `spiDevice = AceSpi_1`. Each numbered SPI section requires `spiNum` to select Pico peripheral 0 or 1. The GPS pulse-per-second GPIO uses `pps`. Set `ledPin = -1` to disable the status LED. Update saved profiles and local overlays before upgrading. The firmware ignores the former `dev`, `spi`, GPS `busy` and `port5.O0` keys.

## Parser and API

`IniDocument` borrows the text. `section("WAVESHARE_LITE").get("AceSpi_0").get<int>("clk")` returns an optional integer. Untyped `get` returns an `IniView` for chained lookup. Its `value()` returns an optional read-only ETL string view that expires when the backing text changes. Feature modules continue copying owned settings through the existing configuration interface during startup and reconfiguration.

The device serves `GET` and `POST` on `/api/Config.ini` for whole-document download and replacement. `/api/Config/<section>.ini` uses the same methods for one complete section, with the section header included. Requests use UTF-8 `text/plain`. Validate the body, section name, and final capacity before modifying the live text. Keep the existing save and reboot controls. ForeFlight discovery continues using the existing tiny-json implementation.

## Uploading from the command line

Use `python3 src/pico/external/upload_config.py http://DEVICE gatas_config.ini` for an atomic replacement. The tool compacts a whole file when comments or formatting push it over the upload limit. Add `--section WifiService` to upload only the Wi-Fi section. If you give several `--section` options, each section is applied independently in the listed order. Uploads are staged in retained RAM and can be saved using SystemGUI.

## Verification

- The factory INI matches all 174 configuration fields from the JSON at `a3303f1c` after the hardware key conversions above. All 30 board-device sections are present, including `WAVESHARE_LITE.AceSpi_1` and `WAVESHARE_LITE.Lr2021_0` for GATAS Pulse. RP2040 and RP2350 Release builds contain no ArduinoJson symbols.
- On the bench RP2040, the application-only upgrade preserved the legacy JSON sector byte for byte and booted with INI defaults. A section edit survived a watchdog reboot. SystemGUI exported and imported the complete file, malformed uploads were rejected, and an explicit save matched the physical flash readback. A reset after clearing retained RAM restored the saved INI from flash. ForeFlight discovery continued to produce GDL90 traffic.
- Against the JSON Release build from the same revision, the RP2040 application image fell from 1,731,484 to 1,715,104 bytes. The linker RAM allocation grew by 2,968 bytes, primarily for the larger HTTP receive buffer. After startup with equivalent bench settings, free FreeRTOS heap rose from 21,360 to 30,616 bytes. The JSON Wi-Fi section upload temporarily consumed 1,152 bytes of heap. The 3,069-byte INI upload left the FreeRTOS heap watermark unchanged. The JSON build has no whole-file upload endpoint.
