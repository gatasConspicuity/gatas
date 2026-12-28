# Firmware configuration in INI

## Upgrading to 4.0.0

Version 4.0.0 requires manual reconfiguration when upgrading from JSON firmware. It cannot load or convert saved JSON profiles.

1. Before upgrading, save your current settings for reference.
2. After upgrading, open SystemGUI and configure the device again. The standard build starts with the `WAVESHARE_LITE` board and the sample aircraft `XX-XXX`.
3. Check the board, radio settings, aircraft identity, protocol modes and TX permissions before use.
4. Select **Flash** to save the settings permanently. Power-cycle the device and verify that the intended profile loads.

For existing INI profiles and build overlays that use the Waveshare GNSS receiver, rename the GPS module to `Quectel76` in the enabled modules list, the software section (`[Quectel76]`) and each board section (for example `[WAVESHARE_LITE.Quectel76]`). Keep only one entry in the enabled modules list.

The firmware stores UTF-8 INI text in retained RAM. Boot checks retained RAM first, then flash, then the compiled defaults. A warm restart can retain unsaved edits.

The [factory INI](../src/pico/gatas_default_config.ini) was derived from the previous factory JSON. The build embeds a compact copy without comments, leaving room within the 4 KiB store for device settings. Use `src/pico/gatas_local_config.ini` for local build settings. Overlay values replace matching keys in the factory INI.

## Format

Section and key names are case-sensitive. Each board-specific device has one section, such as `[WAVESHARE_LITE.Spi_0]` with a `clk` key. Each aircraft has a section named `aircraft.<id>`. Wi-Fi client records use `clients.0.ssid` and `clients.0.password`, with consecutive indices starting at zero. Aircraft protocol records use keys such as `protocols.0.OGN.mode`.

### Lists

Use square brackets for `modules`, `defaultPorts` and `capabilities`, even for one item. The firmware rejects unbracketed lists. Convert older development INI files and local overlays before uploading or building. A stored profile with the old syntax fails validation at boot, so the device tries the next configuration source.

```ini
[Modules]
modules = [Ogn1,Flarm,GDLoverUDP]

[GDLoverUDP]
defaultPorts = [4000]
ips = []

[PICO_2RADIO.Lr2021_0]
capabilities = [Gfsk868,Lora868,Gfsk915]
```

Spaces and tabs around each item are ignored. Empty items are skipped, so `[4000, , 4001]` has two ports. An empty list is `[]`. An explicit `defaultPorts = []` disables configured default ports. Omitting the key retains the fallback port 4000. An unknown or unsupported radio capability invalidates the entire capability list.

For collections of records, use `clients = []`, `ips = []` or `protocols = []` only when empty. Use indexed keys for populated records. Scalar strings such as `pilotname = "Smith, Jane"` retain their commas.

Split assignments at the first equals sign. Spaces and tabs around keys and values are formatting. Whole-line comments start with `#` or `;`. Double quotes around an entire value preserve leading or trailing spaces. Interior quotes are literal, and values containing line breaks are invalid. The scanner accepts LF and CRLF and rejects duplicate keys and sections.

## Hardware settings

The `type` in `[hardware]` selects the board profile. Each module reads its settings from that profile, for example:

```ini
[PICO_2RADIO.Spi_1]
clk = 26
mosi = 27
miso = 8
spiNum = 1

[PICO_2RADIO.Lr2021_0]
cs = 20
busy = 21
dio1 = 9
spiDevice = Spi_1

[PICO_2RADIO.UbloxM8N]
tx = 0
rx = 1
pps = 18

[PICO_2RADIO.port5]
ledPin = -1
```

Radios and the BMP280 require `spiDevice = Spi_0` or `spiDevice = Spi_1`. Each numbered SPI section requires `spiNum` to select Pico peripheral 0 or 1. The GPS pulse-per-second GPIO uses `pps`. Set `ledPin = -1` to disable the status LED. Before installing this firmware, update both the numbered SPI section names and their `spiDevice` references in saved profiles and local build overlays. Migrate any remaining `dev`, `spi`, GPS `busy` and `port5.O0` entries to the keys shown above.

## Parser and API

`IniDocument` borrows the text. `section("WAVESHARE_LITE").get("Spi_0").get<int>("clk")` returns an optional integer. Untyped `get` returns an `IniView` for chained lookup. Its `value()` returns an optional read-only ETL string view that expires when the backing text changes. Feature modules continue copying owned settings through the existing configuration interface during startup and reconfiguration.

The device serves `GET` and `POST` on `/api/Config.ini` for whole-document download and replacement. `/api/Config/<section>.ini` uses the same methods for one complete section, with the section header included. Requests use UTF-8 `text/plain`. Validate the body, section name, and final capacity before modifying the live text. Keep the existing save and reboot controls. ForeFlight discovery continues using the existing tiny-json implementation.

## Uploading from the command line

Use `python3 src/pico/external/upload_config.py http://DEVICE gatas_config.ini` for an atomic replacement. The tool compacts a whole file when comments or formatting push it over the upload limit. Add `--section WifiService` to upload only the Wi-Fi section. If you give several `--section` options, each section is applied independently in the listed order. Uploads are staged in retained RAM and can be saved using SystemGUI.

## Verification

- The factory INI matches all 174 configuration fields from the JSON at `a3303f1c` after the hardware key conversions above. All 30 board-device sections are present, including `WAVESHARE_LITE.Spi_1` and `WAVESHARE_LITE.Lr2021_0` for GATAS Pulse. RP2040 and RP2350 Release builds contain no ArduinoJson symbols.
- On the bench RP2040, the application-only upgrade preserved the legacy JSON sector byte for byte and booted with INI defaults. A section edit survived a watchdog reboot. SystemGUI exported and imported the complete file, malformed uploads were rejected, and an explicit save matched the physical flash readback. A reset after clearing retained RAM restored the saved INI from flash. ForeFlight discovery continued to produce GDL90 traffic.
- Against the JSON Release build from the same revision, the RP2040 application image fell from 1,731,484 to 1,715,104 bytes. The linker RAM allocation grew by 2,968 bytes, primarily for the larger HTTP receive buffer. After startup with equivalent bench settings, free FreeRTOS heap rose from 21,360 to 30,616 bytes. The JSON Wi-Fi section upload temporarily consumed 1,152 bytes of heap. The 3,069-byte INI upload left the FreeRTOS heap watermark unchanged. The JSON build has no whole-file upload endpoint.
