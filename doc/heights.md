# Heights and altitude references

GATAS tracks aircraft positions using height above the WGS-84 ellipsoid. Protocols and connected
applications may use different references, including mean sea level (MSL) and pressure altitude.
These values are related, but they are not interchangeable.

## Height references

- **Ellipsoid height (HAE)** is height above the WGS-84 reference ellipsoid. GATAS uses this value
  internally for positions and relative-height calculations.
- **MSL height** is height above the geoid, an approximation of mean sea level. GATAS calculates it
  from ellipsoid height and geoid separation:

  `MSL height = ellipsoid height − geoid separation`

- **Pressure altitude** is altitude calculated from atmospheric pressure using the standard
  sea-level pressure of 1013.25 hPa. It does not use local QNH.

An NMEA GGA sentence reports MSL height in field 9 and geoid separation in field 11. The ellipsoid
height is their sum:

`ellipsoid height = MSL height + geoid separation`

## Pressure altitude in GATAS

GATAS can calculate ownship pressure altitude from a BMP280 or BMP580 sensor, or receive pressure
data from GATAS Connect. It can also estimate a pressure reference from nearby ADS-B aircraft
received directly by the radio when their reports include both GNSS and pressure altitude. An
onboard sensor reading takes priority while it remains valid. Pressure altitude is available only
while the GPS position is recent enough to match the reading to the aircraft's current location.

GATAS Connect ownship V3 reports include pressure altitude when a measured sensor reading is
available and the server supports that report version.

## GDL90 altitude selection

The `Gdl90Service` setting `mslAltFallback` controls whether GDL90 may use MSL height when pressure
altitude is unavailable. It defaults to `true`.

| Report | Available data | Altitude sent |
| --- | --- | --- |
| Ownship (report 10) | Pressure altitude available | Pressure altitude |
| Ownship (report 10) | No pressure altitude; fallback enabled | Ownship MSL height |
| Ownship (report 10) | No pressure altitude; fallback disabled | Unavailable |
| Traffic (report 20) | Ownship pressure reference and target pressure altitude available | Target-reported pressure altitude |
| Traffic (report 20) | Ownship pressure reference, target pressure altitude unavailable | Estimated pressure altitude using the target's ellipsoid height relative to ownship |
| Traffic (report 20) | No ownship pressure reference; fallback enabled | Target MSL height, estimated using ownship geoid separation |
| Traffic (report 20) | No ownship pressure reference; fallback disabled; target pressure altitude available | Target-reported pressure altitude |
| Traffic (report 20) | No usable altitude under the selected rules | Unavailable |

MSL fallback is a geographic height estimate, not pressure altitude. When pressure and MSL values
are mixed, nearby aircraft can appear at different altitudes because atmospheric pressure varies
with location and weather.

See [`resolveTrafficAltitude()`](../src/lib/core/ace/coreutils.hpp) and the
[GDL90 service](../src/lib/gdl90service/ace/src/gdl90service.cpp) for the implementation.
