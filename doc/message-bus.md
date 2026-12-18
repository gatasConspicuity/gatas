# OpenAce Message Bus

This document maps every message type to its sender(s) and receiver(s).

ADSBDecoder reads the selected aircraft at startup and on ConfigUpdatedMsg
for Config or ADSBDecoder. An ICAO change clears pending and confirmed
transponder altitude, nearby offsets and Local QNH votes. Only an active ICAO
aircraft profile can use its own directly received transponder altitude.
OwnshipState uses one correction in metres per source. Add the correction
to WGS84 ellipsoid height to obtain standard pressure altitude. The sensor,
phone and server supply ambient pressure. A confirmed DF4 or DF17 reply
supplies pressure altitude directly. DF20 can corroborate an earlier reply.
A direct reading can be used without GPS, but learning a correction requires
a fix no more than five seconds old.

Live sources take priority in this order.

1. Confirmed own transponder (30 seconds).
2. Onboard pressure sensor, then phone sensor (five seconds).
3. Nearby ADS-B consensus (30 seconds). The decoder negates the mean of two
   independent GNSS-minus-baro reports within 30 m of one another, each at
   most 30 seconds old and within 10 km horizontally and 750 m vertically.
4. Calculated pressure, then pressure with an unspecified source (five seconds).

When these sources go quiet, the newest learned correction can be applied
to a fresh fix for up to one hour from observation. It is an estimate.
Changing altitude, geography or weather can affect its accuracy. A missing
fix never extends the lifetime of an absolute altitude. Selected altimeter
settings remain diagnostic only.

GatasConnect sends ownship V3 (COBS type 14) through its existing UDP/Bluetooth
routes. It queries physical sensors independently of the local transponder
selection and only uploads `PressureSource::PressureSensor`. The absolute pressure altitude is a
signed big-endian 16-bit number of metres at 1013.25 hPa in bytes 26–27; `0x8000`
means unavailable (including calculated, stale or out-of-range pressure). The
29-byte body ends with traffic response version 3 at byte 28. Zero and negative
altitudes are valid. GPS height retains the V2 encoding and is independent of
pressure altitude. No new message-bus subscription is needed. Deploy V3 server
support first; the legacy V1/V2 ownship serializers are deprecated and disabled.

> **Maintenance note**: Keep this document split into separate flow diagrams. When updating it, change only the affected flow sections and do not collapse everything into one large combined flow unless explicitly asked.

> **How this was generated**: Senders were found by grepping `getBus().receive(` across all `.cpp` files. Receivers were found by grepping `void on_receive(const GATAS::` across all `.hpp` files. The class name was inferred from the enclosing file/class context.

> **Direct handoff note**: The diagrams also show the internal queue from `Sx1262 / Lr2021` to `RxDataFrameQueue`.

Both radios inherit `AbstractTransceiver`. Successfully loaded radios receive consecutive
`_Radio_N` identities starting at zero, independently of their configuration suffix.
`Sx1262_0` and `Lr2021_0` can coexist with distinct wiring; failed loads consume no slot.
Loading checks SX1262 then LR2021 for each configuration index and stops assigning
slots at `GATAS_MAX_RADIOS`. The common base
handles radio control, TX frames, GPS gating and configuration updates; each chip
implements the hardware operations. See [LR2021 setup](lr2021.md).

Both chips listen continuously within each receive slot. Packet completion hands
frames to `RxDataFrameQueue` without restarting RX. A new `RadioControlMsg`
assignment or queued TX stops RX and drains pending completions using the old
profile before changing settings. LR2021 drains complete fixed-size FIFO captures;
ambiguous variable-length packet metadata or FIFO overflow triggers recovery.

Decoded aircraft positions carry independent address type, ingress, and protocol
fields. Direct radio reports use `Transceiver`. Targets reported by an ADS-L
uplink station use `RadioRelay`. ADSBDecoder also accepts
`Dump1090` frames. Each cached aircraft accepts frames from its first ingress until
the entry is evicted. Dump1090 is intended for development and testing. GatasConnect translates the existing COBS
traffic byte to `ConspicuityProtocol` and publishes `Connect` positions for both BLE
and UDP. AircraftTracker consumes both single positions and batches. Its Monitor
counts tracks and processed positions across all inputs. Antenna plots use only
observations from `Transceiver`.

## Bus Semantics

- The firmware uses `GATAS::ThreadSafeBus<24>` from `src/lib/core/ace/messagerouter.hpp`.
- Dispatch is synchronous: publishers call `getBus().receive(...)` and the ETL bus delivers directly to subscribers.
- The bus itself does not queue or copy messages.
- `etl::shared_message` is technically supported but explicitly warned against.
- Some important data paths are not bus messages at all; those are called out below.

## Module Topology

```plantuml
' =====================================================================
' SYSTEM OVERVIEW
' =====================================================================
@startuml
title System Overview

left to right direction

rectangle "GPS Subsystem" {
    [AbstractGnss]
    [StaticGPS]
    [GpsDecoder]
}

rectangle "Radio Subsystem" {
    [Sx1262 / Lr2021]
    [RxDataFrameQueue]
    [RadioTunerRx]
    [RadioTunerTx]
}

rectangle "ADSB Input" {
    [Dump1090Client]
}

rectangle "Protocols" {
    [Ogn1]
    [Flarm2024]
    [ADSLAce]
    [FanetAce]
    [ADSBDecoder]
}

rectangle "Tracking" {
    [AircraftTracker]
}

rectangle "Outputs" {
    [Gdl90Service]
    [GDLoverUDP]
    [DataPort]
    [GatasConnect]
    [GatasConnectUDP]
    [Bluetooth]
    [AirConnect]
}

rectangle "Infrastructure" {
    [Idle]
    [Config]
    [WifiService]
    [Bmp280]
    [Bmp580]
    [PicoRtc]
}

[AbstractGnss] --> [GpsDecoder] : GPSSentenceMsg
[StaticGPS] --> [GpsDecoder] : GPSSentenceMsg
[Config] --> [StaticGPS] : ConfigUpdatedMsg
[StaticGPS] ..> [PicoRtc] : ppsEvent (NTP phase)\n(direct call)
[GpsDecoder] --> [Ogn1] : OwnshipPositionMsg
[GpsDecoder] --> [Flarm2024] : OwnshipPositionMsg
[GpsDecoder] --> [ADSLAce] : OwnshipPositionMsg
[GpsDecoder] --> [FanetAce] : OwnshipPositionMsg
[GpsDecoder] --> [ADSBDecoder] : OwnshipPositionMsg
[GpsDecoder] --> [AircraftTracker] : OwnshipPositionMsg
[GpsDecoder] --> [RadioTunerRx] : OwnshipPositionMsg
[GpsDecoder] --> [RadioTunerTx] : OwnshipPositionMsg
[GpsDecoder] --> [DataPort] : OwnshipPositionMsg\nGpsStatsMsg
[GpsDecoder] --> [GatasConnect] : OwnshipPositionMsg\nGpsStatsMsg
[GpsDecoder] --> [PicoRtc] : UtcTimeMsg
[Sx1262 / Lr2021] --> [RxDataFrameQueue]
[RxDataFrameQueue] --> [Ogn1] : RadioRxManchesterMsg
[RxDataFrameQueue] --> [Flarm2024] : RadioRxManchesterMsg
[RxDataFrameQueue] --> [ADSLAce] : RadioRxManchesterMsg\nRadioRxMsg
[RxDataFrameQueue] --> [FanetAce] : RadioRxMsg
[RxDataFrameQueue] --> [ADSBDecoder] : RadioRxManchesterMsg (1090 MHz ADS-B)
[Dump1090Client] --> [ADSBDecoder] : RadioRxManchesterMsg (zero error mask, Dump1090 ingress)
[Ogn1] --> [AircraftTracker] : IngressAircraftPositionMsg
[Flarm2024] --> [AircraftTracker] : IngressAircraftPositionMsg
[ADSLAce] --> [AircraftTracker] : IngressAircraftPositionMsg\nIngressAircraftPositionsMsg
[FanetAce] --> [AircraftTracker] : IngressAircraftPositionMsg
[ADSBDecoder] --> [AircraftTracker] : IngressAircraftPositionMsg
[AircraftTracker] --> [Gdl90Service] : EgressAircraftPositionMsg
[AircraftTracker] --> [DataPort] : EgressAircraftPositionMsg\nTrackerStatsMsg
[AircraftTracker] --> [ADSLAce] : EgressAircraftPositionsMsg
[AircraftTracker] --> [ADSBDecoder] : AdapativeRadiusMsg
[RadioTunerRx] --> [Sx1262 / Lr2021] : RadioControlMsg
[RadioTunerRx] --> [RadioTunerTx] : RadioControlMsg
[RadioTunerTx] --> [Ogn1] : RadioTxPositionRequestMsg
[RadioTunerTx] --> [Flarm2024] : RadioTxPositionRequestMsg
[RadioTunerTx] --> [ADSLAce] : RadioTxPositionRequestMsg
[RadioTunerTx] --> [FanetAce] : RadioTxPositionRequestMsg
[RadioTunerTx] --> [AircraftTracker] : RadioTxPositionRequestMsg
[Gdl90Service] --> [GDLoverUDP] : GdlMsg
[Gdl90Service] --> [GatasConnect] : GdlMsg
[GatasConnect] --> [GatasConnectUDP] : GatasConnectTx
[GatasConnect] --> [Bluetooth] : GatasConnectTx
[GatasConnectUDP] --> [GatasConnect] : GatasConnectRx
[DataPort] --> [Bluetooth] : DataPortMsg
[DataPort] --> [AirConnect] : DataPortMsg
[Idle] --> [DataPort] : Every1SecMsg
[Bmp280] --> [Ogn1] : BarometricPressureMsg
[Bmp580] --> [Ogn1] : BarometricPressureMsg
[GatasConnect] --> [Ogn1] : BarometricPressureMsg\nOwnship pressure altitude / QNH

@enduml
```

```plantuml
' =====================================================================
' GPS DATA FLOW
' =====================================================================
@startuml
title GPS Data Flow

left to right direction

package "GPS" {
    [AbstractGnss]
    [StaticGPS]
    [GpsDecoder]
    [PicoRtc]
}

package "Consumers" {
    package "Protocols" {
        [Ogn1]
        [Flarm2024]
        [ADSLAce]
        [FanetAce]
        [ADSBDecoder]
    }
    [RadioTunerRx]
    [RadioTunerTx]
    [Gdl90Service]
    [DataPort]
    [GatasConnect]
    [Bluetooth]
    [Sx1262 / Lr2021]
    [Idle]
}

[AbstractGnss] --> [GpsDecoder] : GPSSentenceMsg
[StaticGPS] --> [GpsDecoder] : GPSSentenceMsg
[Config] --> [StaticGPS] : ConfigUpdatedMsg
[StaticGPS] ..> [PicoRtc] : ppsEvent (NTP phase)\n(direct call)
[GpsDecoder] --> [Ogn1] : OwnshipPositionMsg\nGpsStatsMsg
[GpsDecoder] --> [Flarm2024] : OwnshipPositionMsg
[GpsDecoder] --> [ADSLAce] : OwnshipPositionMsg\nGpsStatsMsg
[GpsDecoder] --> [FanetAce] : OwnshipPositionMsg
[GpsDecoder] --> [ADSBDecoder] : OwnshipPositionMsg
[GpsDecoder] --> [AircraftTracker] : OwnshipPositionMsg
[GpsDecoder] --> [RadioTunerRx] : OwnshipPositionMsg
[GpsDecoder] --> [RadioTunerTx] : OwnshipPositionMsg
[GpsDecoder] --> [Gdl90Service] : OwnshipPositionMsg\nGpsStatsMsg
[GpsDecoder] --> [DataPort] : OwnshipPositionMsg\nGpsStatsMsg
[GpsDecoder] --> [GatasConnect] : OwnshipPositionMsg\nGpsStatsMsg
[GpsDecoder] --> [Bluetooth] : OwnshipPositionMsg
[GpsDecoder] --> [Sx1262 / Lr2021] : GpsStatsMsg
[GpsDecoder] --> [Idle] : GpsStatsMsg

[GpsDecoder] --> [PicoRtc] : UtcTimeMsg

[AbstractGnss] --> [DataPort] : GPSSentenceMsg
[StaticGPS] --> [DataPort] : GPSSentenceMsg

@enduml
```

```plantuml

' =====================================================================
' RADIO RX FLOW
' =====================================================================
@startuml
title Radio RX Flow

left to right direction

package "Radio" {
    [Sx1262 / Lr2021]
    [RxDataFrameQueue]
    [RadioTunerRx]
}

package "ADSB Input" {
    [Dump1090Client]
}

package "Protocol Decoders" {
    [Ogn1]
    [Flarm2024]
    [ADSLAce]
    [FanetAce]
    [ADSBDecoder]
}

package "Tracking" {
    [AircraftTracker]
    [RadioTunerRx] as RTRx2
}

package "Monitoring" {
    [GatasConnect]
}

[RadioTunerRx] --> [Sx1262 / Lr2021] : RadioControlMsg
[Sx1262 / Lr2021] --> [RxDataFrameQueue]
[RxDataFrameQueue] --> [Ogn1] : RadioRxManchesterMsg
[RxDataFrameQueue] --> [Flarm2024] : RadioRxManchesterMsg
[RxDataFrameQueue] --> [ADSLAce] : RadioRxManchesterMsg\nRadioRxMsg
[RxDataFrameQueue] --> [FanetAce] : RadioRxMsg
[RxDataFrameQueue] --> [ADSBDecoder] : RadioRxManchesterMsg (1090 MHz ADS-B)
[Dump1090Client] --> [ADSBDecoder] : RadioRxManchesterMsg (zero error mask, Dump1090 ingress)

[Ogn1] --> [AircraftTracker] : IngressAircraftPositionMsg
[Flarm2024] --> [AircraftTracker] : IngressAircraftPositionMsg
[ADSLAce] --> [AircraftTracker] : IngressAircraftPositionMsg\nIngressAircraftPositionsMsg
[FanetAce] --> [AircraftTracker] : IngressAircraftPositionMsg
[ADSBDecoder] --> [AircraftTracker] : IngressAircraftPositionMsg
[GpsDecoder] --> [AircraftTracker] : OwnshipPositionMsg

note bottom of GatasConnect : GatasConnect also receives\nIngressAircraftPositionMsg\nfor radio-traffic awareness

note bottom of RTRx2 : RadioTunerRx also receives\nIngressAircraftPositionMsg\nfor traffic-biased scheduling

@enduml
```


```plantuml
' =====================================================================
' TRACKING AND OUTPUT
' =====================================================================
@startuml
title Aircraft Tracking and Output

left to right direction

[AircraftTracker]

package "Protocol Feedback" {
    [ADSLAce]
    [ADSBDecoder]
}

package "Output Services" {
    [Gdl90Service]
    [GDLoverUDP]
    [DataPort]
    [GatasConnect]
    [GatasConnectUDP]
    [Bluetooth]
    [AirConnect]
}

[AircraftTracker] --> [Gdl90Service] : EgressAircraftPositionMsg
[AircraftTracker] --> [DataPort] : EgressAircraftPositionMsg\nTrackerStatsMsg
[AircraftTracker] --> [ADSLAce] : EgressAircraftPositionsMsg
[AircraftTracker] --> [ADSBDecoder] : AdapativeRadiusMsg

[Gdl90Service] --> [GDLoverUDP] : GdlMsg
[Gdl90Service] --> [GatasConnect] : GdlMsg

[GatasConnect] --> [GatasConnectUDP] : GatasConnectTx
[GatasConnect] --> [Bluetooth] : GatasConnectTx
[GatasConnectUDP] --> [GatasConnect] : GatasConnectRx
[DataPort] --> [Bluetooth] : DataPortMsg
[Bluetooth] --> [GatasConnect] : GatasConnectRx
[Bluetooth] --> [GatasConnect] : GatasConnectBluetoothStateMsg
[Bluetooth] --> [AirConnect] : DataPortMsg
[DataPort] --> [AirConnect] : DataPortMsg

@enduml
```

```plantuml
' =====================================================================
' RADIO TX FLOW
' =====================================================================
@startuml
title Radio TX Flow

left to right direction

package "Radio Control" {
    [RadioTunerTx]
    [RadioTunerRx]
}

package "Protocols" {
    [Ogn1]
    [Flarm2024]
    [ADSLAce]
    [FanetAce]
}

package "Tracking" {
    [AircraftTracker]
}

package "Radio Hardware" {
    [Sx1262 / Lr2021]
}

[RadioTunerRx] --> [Sx1262 / Lr2021] : RadioControlMsg
[RadioTunerRx] --> [RadioTunerTx] : RadioControlMsg
[RadioTunerTx] --> [Ogn1] : RadioTxPositionRequestMsg
[RadioTunerTx] --> [Flarm2024] : RadioTxPositionRequestMsg
[RadioTunerTx] --> [ADSLAce] : RadioTxPositionRequestMsg
[RadioTunerTx] --> [FanetAce] : RadioTxPositionRequestMsg
[RadioTunerTx] --> [AircraftTracker] : RadioTxPositionRequestMsg

[Ogn1] --> [Sx1262 / Lr2021] : RadioTxFrameMsg
[Flarm2024] --> [Sx1262 / Lr2021] : RadioTxFrameMsg
[ADSLAce] --> [Sx1262 / Lr2021] : RadioTxFrameMsg
[FanetAce] --> [Sx1262 / Lr2021] : RadioTxFrameMsg

@enduml
```

```plantuml
' =====================================================================
' SENSOR FLOW
' =====================================================================
@startuml
title Sensor Data Flow

left to right direction

[Bmp280] --> [Ogn1] : BarometricPressureMsg
[Bmp580] --> [Ogn1] : BarometricPressureMsg
[GatasConnect] --> [Ogn1] : BarometricPressureMsg\nOwnship pressure altitude / QNH

@enduml
```

```plantuml
' =====================================================================
' TIMER / CONFIG / WIFI
' =====================================================================
@startuml
title Infrastructure Messages

left to right direction

package "Timers" {
    [Idle]
}

package "Configuration" {
    [Config]
}

package "Network" {
    [WifiService]
    [GatasConnect] as GC4
}

package "Timer Consumers" {
    [ADSBDecoder]
    [WifiService] as WS2
    [AirConnect]
    [AircraftTracker]
    [Bmp280]
    [Bmp580]
    [DataPort]
}

package "Config Consumers" {
    [Sx1262 / Lr2021]
    [GDLoverUDP]
    [Ogn1]
    [ADSLAce]
    [FanetAce]
    [ADSBDecoder] as AD2
    [GpsDecoder]
    [GatasConnect] as GC2
    [GatasConnectUDP]
    [RadioTunerRx]
    [RadioTunerTx]
    [AircraftTracker] as AT2
    [Gdl90Service]
    [Bmp280] as BMP2
}

package "Wifi Consumers" {
    [GatasConnect] as GC3
    [GatasConnectUDP] as GU2
    [GDLoverUDP] as GO2
    [DataPort] as DP2
    [Dump1090Client]
    [AirConnect] as AC2
    [Idle] as I2
}

[Idle] --> [ADSBDecoder] : Every5SecMsg
[Idle] --> [WS2] : Every5SecMsg
[Idle] --> [AirConnect] : Every5SecMsg
[Idle] --> [AircraftTracker] : Every5SecMsg
[Idle] --> [DataPort] : Every1SecMsg\nEvery30SecMsg
[Idle] --> [Bmp280] : Every1SecMsg
[Idle] --> [Bmp580] : Every1SecMsg
[Idle] --> [Config] : IdleMsg\nDispatch pending device action

[Config] --> [Sx1262 / Lr2021] : ConfigUpdatedMsg
[Config] --> [GDLoverUDP] : ConfigUpdatedMsg
[Config] --> [Ogn1] : ConfigUpdatedMsg
[Config] --> [ADSLAce] : ConfigUpdatedMsg
[Config] --> [FanetAce] : ConfigUpdatedMsg
[Config] --> [AD2] : ConfigUpdatedMsg
[Config] --> [GpsDecoder] : ConfigUpdatedMsg
[Config] --> [StaticGPS] : ConfigUpdatedMsg
[Config] --> [GC2] : ConfigUpdatedMsg
[Config] --> [GatasConnectUDP] : ConfigUpdatedMsg
[Config] --> [RadioTunerRx] : ConfigUpdatedMsg
[Config] --> [RadioTunerTx] : ConfigUpdatedMsg
[Config] --> [AT2] : ConfigUpdatedMsg
[Config] --> [Gdl90Service] : ConfigUpdatedMsg
[Config] --> [BMP2] : ConfigUpdatedMsg
[Config] --> [DP2] : ConfigUpdatedMsg

[GC4] --> [WifiService] : WifiModeRequestMsg
[GC4] --> [Config] : SelectAircraftRequestMsg
[GC4] --> [Config] : DeviceActionRequestMsg\nValidated Bluetooth type 12
[Config] --> [I2] : SystemActionMsg
[WifiService] --> [GC3] : WifiConnectionStateMsg
[WifiService] --> [GU2] : WifiConnectionStateMsg
[WifiService] --> [GO2] : WifiConnectionStateMsg\nAccessPointClientsMsg
[WifiService] --> [DP2] : WifiConnectionStateMsg
[WifiService] --> [Dump1090Client] : WifiConnectionStateMsg
[WifiService] --> [AC2] : WifiConnectionStateMsg
[WifiService] --> [I2] : WifiConnectionStateMsg

@enduml
```

## Active Message Map

| Message | Publisher(s) | Subscriber(s) | Notes |
| --- | --- | --- | --- |
| `GPSSentenceMsg` | `AbstractGnss`, `StaticGPS` | `GpsDecoder`, `DataPort` | Raw or generated NMEA ingress. |
| `OwnshipPositionMsg` | `GpsDecoder` | `Ogn1`, `Flarm2024`, `ADSLAce`, `FanetAce`, `ADSBDecoder`, `AircraftTracker`, `RadioTunerRx`, `RadioTunerTx`, `Gdl90Service`, `DataPort`, `GatasConnect` | Empty notification after `GpsDecoder` atomically replaces `OwnshipState::location`; subscribers load their own snapshot. On each position update, `Gdl90Service` selects fresh pressure samples through `OwnshipState::calculatePressureAltitude()` for report 10; geometric report 11 retains ellipsoid height. |
| `UtcTimeMsg` | `GpsDecoder` | `PicoRtc` | RTC synchronization. |
| `GpsStatsMsg` | `GpsDecoder` | `Ogn1`, `ADSLAce`, `Sx1262` / `Lr2021`, `Gdl90Service`, `DataPort`, `GatasConnect`, `Idle` | GPS fix and DOP status. |
| `BarometricPressureMsg` | `Bmp280`, `Bmp580`, `GatasConnect` | `Ogn1` | Empty notification after updating a timestamped ambient-pressure sample in `OwnshipState` and releasing its lock. COBS type 11 is exactly 6 bytes: type u8, pressure u16 in 0.1 hPa (0xffff unavailable), QNH u16 in 0.1 hPa (consumed but ignored), source u8; multi-byte fields are big endian. Sources: Unavailable/Unknown=0, Calculated=1, PressureSensor=2. The existing map retains the accepted sample keyed by measured/calculated method, with 5-second expiry. The update function takes an internal/external parameter (not a model or wire field). BMP280 and BMP580 are internal and COBS is external. It rejects external updates while internal data is fresh; for the same origin it prefers measured over calculated, then unknown-method data. Equal-priority updates replace the sample; stale data may be replaced by the next lower-priority update. Rejected updates are not cached and do not refresh the accepted timestamp. Missing data may invalidate its own accepted origin/method; malformed frames do not update or notify. Pressure altitude is calculated locally using 1013.25 hPa, without QNH or a GPS/QNH fallback. |
| `RadioRxManchesterMsg` | `RxDataFrameQueue`, `Dump1090Client` | `Ogn1`, `Flarm2024`, `ADSLAce`, `ADSBDecoder` | Carries decoded bytes and a per-bit error mask. Radio frames are Manchester-decoded by `RxDataFrameQueue`; ADS-B corrects marked errors against the Mode S CRC. Dump1090 sends the same message with a zero error mask and `Dump1090` ingress. |
| `RadioRxMsg` | `RxDataFrameQueue` | `ADSLAce`, `FanetAce`, `ADSBDecoder` | Non-Manchester radio frames. |
| `IngressAircraftPositionMsg` | `Ogn1`, `Flarm2024`, `ADSLAce`, `FanetAce`, `ADSBDecoder` | `AircraftTracker`, `RadioTunerRx`, `GatasConnect` | Single aircraft decoded from any protocol. |
| `IngressAircraftPositionsMsg` | `ADSLAce` | `AircraftTracker` | Batched ADS-L uplink traffic. |
| `EgressAircraftPositionMsg` | `AircraftTracker` | `Gdl90Service`, `DataPort` | Tracker-selected traffic for outputs. `Gdl90Service` uses `AircraftPositionInfo::pressureAlt` for report 20. Both ownship and traffic pressure-altitude fields use `0xFFF` when unavailable or outside the encoding range; no MSL/ellipsoid fallback is used. |
| `EgressAircraftPositionsMsg` | `AircraftTracker` | `ADSLAce` | Read-only view of up to ten pooled positions for ADS-L transmit. Consume during synchronous dispatch. The tracker skips this request if both large blocks are busy. |
| `TrackerStatsMsg` | `AircraftTracker` | `DataPort` | Current number of tracked aircraft after tracker maintenance. |
| `AdapativeRadiusMsg` | `AircraftTracker` | `ADSBDecoder` | Decoder radius feedback. |
| `RadioControlMsg` | `RadioTunerRx` | `Sx1262` / `Lr2021`, `RadioTunerTx` | Current receive slot on an RX-capable radio. TX uses this assignment as a preference. |
| `RadioTxPositionRequestMsg` | `RadioTunerTx` | `Ogn1`, `Flarm2024`, `ADSLAce`, `FanetAce`, `AircraftTracker` | Triggers per-protocol transmit preparation when a loaded radio supports the TX profile and has transmission enabled. |
| `RadioTxFrameMsg` | `Ogn1`, `Flarm2024`, `ADSLAce`, `FanetAce` | `Sx1262` / `Lr2021` | Final frame sent to RF hardware. |
| `DataPortMsg` | `DataPort`, `Bluetooth` | `AirConnect`, `Bluetooth` | NMEA-compatible egress and BLE NMEA ingress. |
| `GdlMsg` | `Gdl90Service` | `GDLoverUDP`, `GatasConnect` | Packed GDL90 bytes fan out independently to Wi-Fi and Bluetooth. GatasConnect allocates type-6 COBS frames only while at least one binary BLE subscriber is present; the Wi-Fi path is unaffected. No hardware bridge setting or app control request is required. |
| `GatasConnectBluetoothStateMsg` | `Bluetooth` | `GatasConnect` | Current number of active connections subscribed to FFE2 notifications. Bluetooth counts its existing connections and publishes directly after FFE2 CCCD writes and disconnects, outside the buffer mutex. One startup callback reads and publishes the current count on the Bluetooth task after all modules have started. The last unsubscribe/disconnect stops bridge allocation; remaining subscribers keep their output. |
| `DeviceActionRequestMsg` | `GatasConnect` COBS parser | `Config` | Bluetooth type-12 action, accepted only for the current 8-bit boot ID; Config stores the latest action in an optional for dispatch on `IdleMsg`. No flash write or reset occurs in the request handler. |
| `GatasConnectTx` | `GatasConnect` | `GatasConnectUDP`, `Bluetooth` | Framed binary output; each configuration broadcast is one type-5 COBS frame carrying the boot ID and dirty flag, without session targeting, including Bluetooth. The frame length and field offsets are unchanged. Bluetooth queues COBS only for current binary subscribers; subscription changes clear old buffered data. |
| `GatasConnectRx` | `GatasConnectUDP`, `Bluetooth` | `GatasConnect` | Framed binary input with source transport only. Bluetooth assembles complete frames per connection; the shared parser clears partial frames on transport changes. Type 12 accepts exactly three decoded bytes (type, action, boot ID), only over Bluetooth with a matching boot ID, and bypasses the legacy startup holdback. |
| `SelectAircraftRequestMsg` | `GatasConnect` | `Config` | Typed aircraft selection updates dirty state and retained RAM under the same mutex before ConfigUpdatedMsg. |
| `SystemActionMsg` | `Config` (web handlers and pending device actions dispatched on `IdleMsg`) | `Idle` | Requests watchdog restart or USB boot; Idle owns the platform reset calls. These actions do not implicitly save flash. |
| `WifiModeRequestMsg` | `GatasConnect` | `WifiService` | Companion-originated WiFi mode switch request derived from framed binary control traffic. |
| `WifiConnectionStateMsg` | `WifiService` | `Dump1090Client`, `GDLoverUDP`, `GatasConnect`, `GatasConnectUDP`, `DataPort`, `AirConnect`, `StaticGPS`, `Idle` | Shared network state. |
| `AccessPointClientsMsg` | `WifiService` | `GDLoverUDP` | AP client list for UDP output policy. |
| `IdleMsg` | `Idle` | `Config` | Dispatches the pending device action. Save attempts `configMutex` without waiting and calls `saveToFlash()` if acquired; Restart/USB boot publish `SystemActionMsg`. After execution, clears the optional if it still matches the executed action. A different action queued during execution remains pending; Save also remains pending if the configuration mutex is busy. |
| `Every1SecMsg` | `Idle` | `DataPort`, `Bmp280`, `Bmp580` | PFLAU heartbeat and internal pressure sampling. |
| `ConfigUpdatedMsg` | `Config` | `GpsDecoder`, `StaticGPS`, `Bmp280`, `Sx1262` / `Lr2021`, `Ogn1`, `ADSLAce`, `FanetAce`, `ADSBDecoder`, `AircraftTracker`, `RadioTunerRx`, `RadioTunerTx`, `Gdl90Service`, `GDLoverUDP`, `GatasConnect`, `GatasConnectUDP` | Section changes identify their module. Full INI replacement and Flash publish `Config`. Radios reload TX permission, offset and LR2021 OOK gain. GDLoverUDP replaces configured destinations and BMP280 reloads compensation. Wiring changes require restart. GatasConnect refreshes its cached dirty flag through `Configuration::isDirty()` for subsequent type-5 broadcasts. |
| `Every5SecMsg` | `Idle` | `WifiService`, `AirConnect`, `ADSBDecoder`, `AircraftTracker` | Periodic maintenance. |
| `Every30SecMsg` | `Idle` | `DataPort` | Slow periodic maintenance. |

## Messages Currently Defined But Not Active In The Main Flow

| Message | Current status |
| --- | --- |
| `Every15SecMsg` | Emitted by `Idle`, but there are no current subscribers. |
| `Every300SecMsg` | Emitted by `Idle`, but there are no current subscribers. |

## Important Non-Bus Paths

- `Sx1262 / Lr2021 -> RxDataFrameQueue` uses an internal queue/task handoff before frames become `RadioRxManchesterMsg` or `RadioRxMsg`.
- `Bluetooth` can inject `DataPortMsg` and `GatasConnectRx` into the bus from BLE characteristics.
- `Webserver`, `AceSpi`, and `SerialADSB` are loaded modules, but they are not meaningful bus routers in the current topology.

## Updating This Document

When the topology changes, verify all three of these:

1. Publishers: `rg -n "getBus\\(\\)\\.receive\\(|sendToBus\\(" src/lib src/pico`
2. Subscribers: `rg -n "void on_receive\\(const GATAS::" src/lib`
3. Router declarations: `rg -n "message_router<" src/lib`

Also check direct module-to-module calls and queue handoffs to capture flows outside the bus.
