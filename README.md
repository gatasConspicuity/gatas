# GATAS Conspicuity Device

[![Build GATAS](https://github.com/gatasConspicuity/gatas/actions/workflows/ci.yml/badge.svg)](https://github.com/gatasConspicuity/gatas/actions/workflows/ci.yml)
![version](https://img.shields.io/badge/version-v4.0.0--rc8-blue)

[<img src="doc/img/Discord-Logo-Blurple.png" height="45px">](https://discord.gg/J6mXTcWndS)

[📋 Changelog](./CHANGELOG.md) | [🎯 Wiki](https://gatasconspicuity.github.io/gatasDoc/) | [Testing](testing/README.md)

**Upgrading to 4.0.0 requires [manual reconfiguration](doc/ini-configuration.md).** Save your current settings for reference before upgrading. Legacy JSON profiles cannot be imported.

GATAS is an experimental conspicuity device for general aviation. It transmits and receives OGN,
FLARM, ADS-L, and FANET. It can also receive ADS-B traffic from a compatible 1090 MHz LR2021
receiver, GATAS Connect, or a Dump1090 TCP feed. ADS-B is receive-only: GATAS does not transmit
ADS-B.

GATAS runs on Raspberry Pi RP2040 and RP2350 microcontrollers. It supports a custom PCB with two
transceivers or single-transceiver setups using Waveshare modules. Supported radio protocols share
airtime on each transceiver. You can store profiles for multiple aircraft and select the active
aircraft through the built-in web interface or GATAS Server. Traffic can be forwarded to electronic
flight bags (EFBs) over GDL90 on Wi-Fi or Bluetooth, or NMEA over Bluetooth or TCP on Wi-Fi,
depending on the selected service and EFB.

## Current capabilities

### Radio protocols

| Protocol | Transmit | Receive | Notes |
| --- | :---: | :---: | --- |
| OGN | Yes | Yes | Shares radio airtime with other enabled protocols. |
| FLARM | Yes | Yes | FLARM 2024 protocol support. |
| ADS-L | Yes | Yes | Includes ADS-L Issue 2 groundstation uplink. |
| FANET | Yes | Yes | Transmission and reception depend on aircraft and radio configuration. |
| ADS-B | No | Yes | Direct 1090 MHz reception with a compatible LR2021, or via GATAS Connect or Dump1090; see [ADS-B reception](#ads-b-reception). |

Enabled protocols share radio airtime. The adaptive scheduler can give more receive slots to
protocols that are currently seeing traffic. Actual radio support depends on the fitted transceiver,
antenna path, and board configuration.

### ADS-B reception

The ADS-B decoder accepts traffic through these inputs:

- **LR2021 radio:** direct 1090 MHz OOK reception is supported by configured LR2021 hardware
  profiles. Enable the `ADSBDecoder` module and include `Ook1090` in the radio capabilities. See
  [LR2021 setup](doc/lr2021.md) for hardware and profile details. A standard 868 MHz SX1262-only
  radio cannot receive ADS-B.
- **GATAS Connect:** receives internet-sourced traffic over the configured Wi-Fi or Bluetooth path.
- **Dump1090:** accepts a TCP feed (port `30002` by default); this input is intended for development
  and testing.

GATAS receives ADS-B only; it does not transmit ADS-B. Received traffic can be passed to supported
EFB output services. See the [GATAS wiki](https://gatasconspicuity.github.io/gatasDoc/) for setup
guides.

### Barometric pressure and altitude

GATAS can obtain ownship pressure altitude from a BMP280 or BMP580 pressure sensor. It can also use
an estimate derived from nearby ADS-B reports when suitable recent reports are available. The
onboard pressure sensor has priority. The GPS fix must be recent so pressure altitude can be matched
to the current position.

Pressure altitude is used in ownship and traffic reports where the receiving protocol supports it.
GATAS Connect sends measured sensor pressure altitude in ownship V3 reports when the server supports
that message version. If pressure altitude is unavailable, the GDL90 service can use GPS-derived
mean sea level (MSL) altitude as a configurable fallback. MSL altitude is not pressure altitude and
must not be used for vertical separation or flight decisions. See the [BMP280 setup guide](https://gatasconspicuity.github.io/gatasDoc/bmp280/).

## ADS-L groundstation mode

When groundstation mode is enabled, GATAS can transmit its groundstation position and relay up to
10 nearby aircraft as ADS-L Issue 2 uplink frames. Eligible traffic may come from radio reception or
GATAS Connect. Configure the stationary site's height above GATAS in metres; this is not the field's
elevation above sea level.

## EFB and device connections

GATAS provides several ways to send traffic and position data to other devices:

| Service | Connection | Data |
| --- | --- | --- |
| GDL90 service with GDLoverUDP | UDP over Wi-Fi | GDL90 traffic and ownship reports; pressure altitude when available, with configurable MSL fallback |
| GATAS Connect | Bluetooth or UDP over Wi-Fi | GATAS traffic stream; Bluetooth clients can also subscribe to GDL90 when enabled |
| DataPort with Bluetooth or AirConnect | Bluetooth or TCP over Wi-Fi | NMEA navigation and traffic sentences supported by the selected configuration |

Wi-Fi GDL90 and GATAS Connect Bluetooth output can operate at the same time. Bluetooth GDL90 is
carried in the GATAS COBS stream for subscribed clients; it is not a raw serial GDL90 connection.
No separate GDL90 bridge setting is needed. See the
[GATAS Connect app guide](https://gatasconspicuity.github.io/gatasDoc/gatas-connect-app/) and
[first-time setup](https://gatasconspicuity.github.io/gatasDoc/first-time-setup/).

## GATAS Connect and GATAS Server

GATAS Connect is currently free and available for Android and iPhone. Android downloads are
published as APK releases on GitHub; iPhone users can join the public TestFlight beta. The Android
app requires Android 7 or later, and the iPhone app requires iOS 18 or later.

- [Download GATAS Connect for Android](https://github.com/gatasConspicuity/gatasConnectApp/releases)
- [Join the GATAS Connect iPhone beta on TestFlight](https://testflight.apple.com/join/W2fBwwsR)
- [App setup guide](https://gatasconspicuity.github.io/gatasDoc/gatas-connect-app/)

The app connects directly to GATAS over Bluetooth. It can also use the phone's internet connection
to deliver additional traffic to GATAS and connected EFBs. For the Wi-Fi route, configure Wi-Fi
client access and the GATAS Connect module in the web interface.

### App screenshots

These iPhone and Android screenshots use synthetic demonstration data; they do not show live traffic
or weather.

| Device overview | Traffic radar |
| --- | --- |
| ![GATAS Connect iPhone device overview](https://raw.githubusercontent.com/gatasConspicuity/gatasConnectApp/17c33b8f08065738cf5a46ae8bf12f31f016a801/docs/gallery/images/iphone/overview.png) | ![GATAS Connect iPhone traffic radar](https://raw.githubusercontent.com/gatasConspicuity/gatasConnectApp/17c33b8f08065738cf5a46ae8bf12f31f016a801/docs/gallery/images/iphone/radar.png) |

See the [full screenshot gallery](https://github.com/gatasConspicuity/gatasConnectApp/blob/main/docs/SCREENSHOTS.md).

> [!TIP]
> GATAS Connect can deliver internet-sourced traffic, including ADS-B and MLAT-derived positions.
> Coverage depends on available upstream data and network access.
>

## Firmware clock selection

Firmware builds use 266 MHz by default on both RP2040 and RP2350, with matching
wireless clock dividers. The SDK board clock (`Default`) and 200 MHz remain
selectable. See [Firmware clock selection](doc/build-clock.md).

## Build and development

See [For developers](https://gatasconspicuity.github.io/gatasDoc/for-developers/) for Docker build
instructions. Firmware clock options are documented in [Firmware clock selection](doc/build-clock.md).

For all changes, see the [changelog](./CHANGELOG.md). Upgrading to 4.0.0 requires manual
reconfiguration because legacy JSON profiles cannot be imported. Follow the
[INI migration guide](doc/ini-configuration.md) before upgrading.

## Preparing a release

Run the **Build GaTas** release workflow from the branch to release and enter a tag such as
`v4.0.6` or `v4.0.6-rc1`. For a stable release, first add its section to `CHANGELOG.md`.
The workflow updates the version badge, commits the README, creates the tag, and builds and
publishes that exact commit. A manually pushed tag must already match the README badge or the
release workflow fails. The workflow needs permission to push the selected branch and tag.

On non-`master` branches, a push to an untagged commit updates a versioned badge to `unreleased`.
The automation pushes a README-only commit, so branch protection must allow the workflow to push.
The `master` branch is expected to remain at a released, tagged commit.

## Tested electronic flight bags

The following connection combinations have been checked by the project. Compatibility can depend
on the EFB version and its device connection settings.

| EFB | GDL90 over Wi-Fi | Bluetooth | NMEA over Wi-Fi | Notes |
| --- | :---: | :---: | :---: | --- |
| SkyDemon | Yes | Yes | Yes | Regularly tested in flight. |
| EasyVFR 4 | Yes | — | — | GDL90 connection tested. |
| ForeFlight | Yes | — | — | Uses the supported extended GDL90 specification and auto-discovery. |
| XTrack | — | Yes | — | Bluetooth connectivity tested. |
| Air Navigation | Yes | — | — | Connectivity tested. |
| SeeYou Navigator | — | Yes | — | GPS and traffic targets shown. |

## External libraries and frameworks

GATAS is built on these libraries and frameworks. Some upstream components have local changes for
performance or compatibility.

- [Raspberry Pi Pico SDK](https://github.com/raspberrypi/pico-sdk)
- [FreeRTOS](https://www.freertos.org/)
- [lwIP](https://savannah.nongnu.org/projects/lwip/)
- [Embedded Template Library (ETL)](https://www.etlcpp.com/)
- [libcrc](https://github.com/lammertb/libcrc)
- [minmea](https://github.com/kosma/minmea/), for NMEA sentence parsing
- [Catch2](https://github.com/catchorg/Catch2), for desktop tests
- [FANET C++ library](https://github.com/rvt/FANET)

# GATAS Disclaimer

> [!IMPORTANT] > **Important Notice: Use at Your Own Risk**
>
> The GATAS Conspicuity Device is provided "as is," without any guarantees or warranties of any
> kind. By using this device, you acknowledge and agree that:
>
> 1. **No Warranty**: The creators of GATAS make no claims or guarantees regarding the accuracy,
     reliability, or fitness for a specific purpose of the device or its associated software. This
     includes, but is not limited to, communication with OGN, Flarm, ADS-L, or any other protocols.
> 2. **Assumption of Risk**: You assume full responsibility for any and all risks associated with
     the use of GATAS. This includes, but is not limited to, risks related to hardware
     malfunctions, software issues, or incorrect transmission/interpretation of data.
> 3. **Limitation of Liability**: Under no circumstances shall the creators, contributors, or
     affiliates of GATAS be held liable for any direct, indirect, incidental, or consequential
     damages resulting from the use, misuse, or inability to use the device or its software.
> 4. **General Aviation Use**: GATAS is intended for use in General Aviation environments where
     multiple protocols such as OGN, Flarm, and ADS-L are used. It is **not certified** for
     professional or commercial aviation use and should not be relied upon as the sole source of
     traffic or navigation information.
> 5. **Compliance**: Users are responsible for ensuring that the use of GATAS complies with local
     aviation regulations and requirements. It is your responsibility to ensure that the device
     operates within the legal limits and safety standards for your jurisdiction.
> 6. **IFR Use**: GATAS is not intended for usage during an IFR flight.
>
> By using GATAS, you agree to the terms of this disclaimer and acknowledge that you are using the
> device and its software at your own risk.
