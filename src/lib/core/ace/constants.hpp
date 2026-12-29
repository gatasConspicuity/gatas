#pragma once

#include <cmath>
#include "etl/flat_map.h"
#include "etl/string.h"
#include "etl/vector.h"
#include "etl/string_stream.h"
#include "poolallocator.hpp"

constexpr float M_PIF = (float)M_PI;
constexpr float M_TWOPIF = 2.0f * M_PIF; // 2 x PI
constexpr float KN_TO_MS = 0.514444444f;            // knots to meter/sec
constexpr float MS_TO_KN = 1.0f / KN_TO_MS;         // meter/sec to knots
constexpr float MS_TO_FTPMIN = 196.850394f;         // meter/sec to feet/min
constexpr float FTPMIN_TO_MS = 1.0f / MS_TO_FTPMIN; // feet/min to meter/sec
constexpr float MS_TO_KPH = 3.6f;                   // meter/sec to km/h
constexpr float KPH_TO_MS = 1.f / MS_TO_KPH;        //  km/hto meter/sec
constexpr float MS_TO_MPH = 2.23693629f;            // meter/sec to miles/h
constexpr float MS_TO_DMPS = 10.f;                  // meter/sec to decmeter/sec
constexpr float DPMS_TO_MS = 1.f / MS_TO_DMPS;      // decmeter/sec to meter/sec
constexpr float FT_TO_M = 0.3048f;                  // feet to meter
constexpr float M_TO_FT = 1.0f / FT_TO_M;           // feet to meter
constexpr float DEG_TO_RADS = M_PIF / 180.f;         // degrees to radians
constexpr float RADS_TO_DEG = 180.f / M_PIF;         // degrees to radians
constexpr float DIAMETER_EARTH_M = 6371640.f;         // Radius of the earth in km

namespace GATAS
{
    // Derived from the build's Git tag; prerelease labels are omitted on the wire.
    constexpr uint8_t VERSION_MAJOR = BUILD_VERSION_MAJOR;
    constexpr uint8_t VERSION_MINOR = BUILD_VERSION_MINOR;
    constexpr uint8_t VERSION_BUGFIX = BUILD_VERSION_BUGFIX;

    constexpr uint8_t MODULE_NAME_LENGTH = 16;
    constexpr uint8_t MANCHESTER = 2;
    constexpr uint8_t NMEA_MAX_LENGTH = 84;
    constexpr uint8_t MAX_CALLSIGN_LENGTH = 12;
    constexpr uint8_t RADIO_MAX_TX_GFSK_FRAME_LENGTH = 32; // Maximum length in bytes for a GFSK frame we expect to send
    constexpr uint8_t MAX_AIRCRAFT_CONFIG = 10;            // See also session.js line 58
    constexpr uint8_t MAX_LENGTH_ADSB = 33;
    constexpr float GROUNDSPEED_CONSIDERING_AIRBORN = 3.f; // groundspeed 3m/s == 5.8kt is considered beeing airborn
    constexpr uint32_t ADAPTIVE_RADIUS_MAX = 1000'000; // Maximum distance whe aircrafts will be tracked

    using NMEAString = etl::string<NMEA_MAX_LENGTH>;   // NMEA sentence
    using IcaoAddress = etl::string<8>;                // ICAO Address as hex string
    using CallSign = etl::string<MAX_CALLSIGN_LENGTH>; // ICAO Address as hex string
    using ADSBString = etl::string<MAX_LENGTH_ADSB>;   // ADSB message, similar as from dump1090
    using ConfigString = etl::string<64>;              // Maximum length of value from the configuration
    using Modulename = etl::string<17>;
    constexpr size_t CONFIG_TEXT_CAPACITY = 4096; // Includes the terminating NUL.
    using ConfigPathString = etl::string<65>; // Maximum path length of value from the configuration including api name and module name
    using GDLData = etl::vector<uint8_t, 52>; // GDLXX Message
    using AircraftAddress = uint32_t;         // ICAO code, FLARM ID or OGN ID
    using SsidOrPasswdStr = etl::string<32>;

    class AircraftPositionInfo;
    using AdslObandUplinkAircraft = etl::vector<GATAS::AircraftPositionInfo, 10>;

    // One LR2021 FIFO snapshot holds nine complete 28-byte ADS-B captures.
    constexpr size_t RX_FRAME_QUEUE_SIZE = 9;

    // Desktop aircraft records have wider pointers than the firmware records.
    constexpr size_t LARGE_POOL_BLOCK_SIZE = sizeof(void *) == 4 ? 864 : 1040;

    using GlobalPoolConfiguration = MultiPoolAllocator<
        PoolSpec<32, RX_FRAME_QUEUE_SIZE + 1>, // Extra block for Manchester errors
        PoolSpec<64, 6>,                      // Manchester frames
        PoolSpec<0xD0 + 4, 6>,                // ADS-L frames
        PoolSpec<LARGE_POOL_BLOCK_SIZE, 4>>;  // GatasConnect and tracker batches

    constexpr etl::format_spec ICAO_HEX_FORMAT = etl::format_spec{}.hex().width(6).upper_case(true);
    constexpr etl::format_spec RESET_FORMAT = etl::format_spec{};
}
