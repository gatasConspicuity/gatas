#pragma once

#include "ace/coreutils.hpp"
#include "ace/constants.hpp"
#include "ace/models.hpp"

#include "etl/unordered_map.h"
#include "etl/hash.h"
#include "etl/string_utilities.h"

#include "cpr.hpp"

// All decoded fields and update state for one ICAO address on one feed.
struct AdsbCombinedDataStatus
{
    uint32_t lastSeenSeconds; // Monotonic seconds since boot
    int32_t reportedAltitudeMetres;
    int32_t pressureAlt = GATAS::INVALID_BARO_ALTITUDE; // Standard pressure altitude in metres
    int32_t raw_even_latitude;  // Non decoded latitude  even
    int32_t raw_even_longitude; // Non decoded longitude even
    int32_t raw_odd_latitude;   // Non decoded latitude   odd
    int32_t raw_odd_longitude;  // Non decoded longitude  odd
    float lat;                  // lat
    float lon;                  // lon
    GATAS::CallSign callSign;
    etl::optional<int16_t> gnssMinusBaroMetres;
    uint16_t velocity;          // Ground speed in knots
    int16_t squawk;             // Mode A squawk, -1 when unknown
    int16_t heading;            // Heading in degrees
    int16_t verticalRateFpm;    // Last available signed rate in ft/min
    int16_t positionRssiDbm = INT16_MIN;
    uint8_t messageStatus; // How complete this message is
    GATAS::AircraftCategory category = GATAS::AircraftCategory::UNKNOWN;
    GATAS::TrafficIngress positionIngress = GATAS::TrafficIngress::Unknown;
    uint8_t pressureAltAgeSeconds = 0; // Whole second boundaries crossed as of lastSeenSeconds
    uint8_t flags = 0;

    static constexpr uint8_t ALTITUDE_IS_PRESSURE = 1 << 0;
    static constexpr uint8_t EVICT = 1 << 1;

    static constexpr uint32_t US_PER_SECOND = 1'000'000;
    static constexpr uint8_t MAX_PRESSURE_AGE_SECONDS = 5;

    AdsbCombinedDataStatus(uint32_t nowSeconds, GATAS::TrafficIngress ingress)
        : lastSeenSeconds(nowSeconds), reportedAltitudeMetres(0), raw_even_latitude(0),
          raw_even_longitude(0), raw_odd_latitude(0), raw_odd_longitude(0),
          lat(0.0f), lon(0.0f), callSign(""), velocity(0), squawk(-1), heading(0), verticalRateFpm(0),
          messageStatus(0), positionIngress(ingress)
    {
    }

    int32_t ellipseHeight() const
    {
        if ((flags & ALTITUDE_IS_PRESSURE) == 0)
        {
            return reportedAltitudeMetres;
        }
        if (gnssMinusBaroMetres)
        {
            return reportedAltitudeMetres + *gnssMinusBaroMetres;
        }
        // Without the reported difference, approximate MSL with pressure altitude.
        return reportedAltitudeMetres + CoreUtils::egmGeoidOffset(lat, lon);
    }

    bool shouldEvict() const
    {
        return (flags & EVICT) != 0;
    }

    void markForEviction()
    {
        flags |= EVICT;
    }

    void updateLastSeen(uint32_t nowSeconds)
    {
        const uint32_t elapsed = nowSeconds - lastSeenSeconds;
        pressureAltAgeSeconds += etl::min<uint32_t>(elapsed, UINT8_MAX - pressureAltAgeSeconds);
        lastSeenSeconds = nowSeconds;
    }

    // Check the age of the pressure sample independently of the most recent frame.
    int32_t pressureAltitudeAt(uint64_t nowUs) const
    {
        const uint64_t sampleSecond = lastSeenSeconds - pressureAltAgeSeconds;
        const uint64_t deadlineUs = (sampleSecond + MAX_PRESSURE_AGE_SECONDS) * US_PER_SECOND;
        return nowUs <= deadlineUs ? pressureAlt : GATAS::INVALID_BARO_ALTITUDE;
    }

    void updatePressureAltitude(int32_t metres)
    {
        pressureAlt = metres;
        pressureAltAgeSeconds = 0;
        messageStatus |= HAS_ALTITUDE;
        reportedAltitudeMetres = metres;
        flags |= ALTITUDE_IS_PRESSURE;
    }

    void updateGnssAltitude(int32_t metres)
    {
        messageStatus |= HAS_ALTITUDE;
        reportedAltitudeMetres = metres;
        flags &= static_cast<uint8_t>(~ALTITUDE_IS_PRESSURE);
    }

    void updateCallsign(const GATAS::IcaoAddress &flight, GATAS::AircraftCategory newCategory)
    {
        category = newCategory;
        if (!(messageStatus & HAS_CALLSIGN))
        {
            messageStatus |= HAS_CALLSIGN;
            callSign = flight;
            etl::trim_whitespace(callSign);
        }
    }

    void updateSquawk(uint16_t newSquawk)
    {
        squawk = static_cast<int16_t>(newSquawk);
    }

    bool updateRawOdd(uint32_t raw_latitude, uint32_t raw_longitude, int16_t rssiDbm)
    {
        messageStatus |= HAS_POSITION_ODD;
        raw_odd_latitude = raw_latitude;
        raw_odd_longitude = raw_longitude;
        return updatePosition(true, rssiDbm);
    }

    bool updateRawEven(uint32_t raw_latitude, uint32_t raw_longitude, int16_t rssiDbm)
    {
        messageStatus |= HAS_POSITION_EVEN;
        raw_even_latitude = raw_latitude;
        raw_even_longitude = raw_longitude;
        return updatePosition(false, rssiDbm);
    }

    void updateVelocityHeading(uint16_t speedKnots, int16_t headingDegrees)
    {
        messageStatus |= HAS_HEADING | HAS_VELOCITY;
        velocity = speedKnots;
        heading = headingDegrees;
    }

    // Consume a complete position once, even if a later velocity frame completed it.
    bool positionUpdatedAndValid()
    {
        if ((messageStatus & VALID_MASK) != VALID_MASK)
        {
            return false;
        }
        messageStatus &= static_cast<uint8_t>(~HAS_POSITION_UPDATED);
        return true;
    }

private:
    static constexpr uint8_t HAS_POSITION_ODD = 1 << 0;
    static constexpr uint8_t HAS_POSITION_EVEN = 1 << 1;
    static constexpr uint8_t HAS_HEADING = 1 << 2;
    static constexpr uint8_t HAS_VELOCITY = 1 << 3;
    static constexpr uint8_t HAS_ALTITUDE = 1 << 4;
    static constexpr uint8_t HAS_POSITION_UPDATED = 1 << 5;
    static constexpr uint8_t HAS_CALLSIGN = 1 << 6;
    static constexpr uint8_t VALID_MASK = HAS_POSITION_ODD | HAS_POSITION_EVEN | HAS_HEADING | HAS_VELOCITY | HAS_ALTITUDE | HAS_POSITION_UPDATED;

    // Decode the CPR pair using the most recently received half and its signal strength.
    bool updatePosition(bool fflag, int16_t rssiDbm)
    {
        constexpr uint8_t hasBothPositions = HAS_POSITION_ODD | HAS_POSITION_EVEN;
        if ((messageStatus & hasBothPositions) != hasBothPositions)
        {
            return false;
        }
        if (const auto position = decodeCPR(fflag, raw_even_latitude, raw_even_longitude,
                                           raw_odd_latitude, raw_odd_longitude))
        {
            lat = position->lat;
            lon = position->lon;
            positionRssiDbm = rssiDbm;
            messageStatus |= HAS_POSITION_UPDATED;
            return true;
        }
        return false;
    }
};

// Fixed-capacity storage for the per-aircraft records. EVICT_TIME_US should exceed two seconds.
template <size_t SIZE, int32_t EVICT_TIME_US>
class AdsbDataCollector
{
    static constexpr uint32_t CLEAR_UP_SIZE = (SIZE * 90) / 100;
    static constexpr uint32_t EVICT_SECONDS = EVICT_TIME_US / AdsbCombinedDataStatus::US_PER_SECOND;

private:
    etl::unordered_map<GATAS::AircraftAddress, AdsbCombinedDataStatus, SIZE, SIZE> cache;
    uint32_t fullCount = 0;

public:
    void clear()
    {
        cache.clear();
    }

    // Borrow the record only while holding the decoder mutex. Clearing or evicting
    // the entry invalidates the pointer. Reject competing feeds and new addresses
    // that cannot fit by returning nullptr.
    [[nodiscard]] AdsbCombinedDataStatus *start(GATAS::AircraftAddress address, GATAS::TrafficIngress ingress, uint64_t usTime)
    {
        const auto nowSeconds = static_cast<uint32_t>(usTime / AdsbCombinedDataStatus::US_PER_SECOND);
        const auto entry = cache.find(address);
        if (entry != cache.end())
        {
            auto &aircraft = entry->second;
            const bool otherFeed = aircraft.positionIngress != GATAS::TrafficIngress::Unknown &&
                                   aircraft.positionIngress != ingress;
            if (otherFeed && nowSeconds - aircraft.lastSeenSeconds <= EVICT_SECONDS)
            {
                return nullptr;
            }

            // After a feed switch, never combine CPR halves, velocity or RSSI across sources.
            if (otherFeed || aircraft.shouldEvict())
            {
                aircraft = AdsbCombinedDataStatus{nowSeconds, ingress};
            }
            else
            {
                aircraft.updateLastSeen(nowSeconds);
                aircraft.positionIngress = ingress;
            }
            return &aircraft;
        }

        if (!cache.full())
        {
            auto [it, inserted] = cache.insert({address, AdsbCombinedDataStatus{nowSeconds, ingress}});
            if (inserted)
            {
                return &it->second;
            }
        }

        ++fullCount;
        return nullptr;
    }

    // Cumulative capacity rejections for Monitor, excluding competing feeds.
    uint32_t fullRejections() const
    {
        return fullCount;
    }

    void evictOldEntries(uint64_t usTime)
    {
        constexpr int32_t EVICT_TIME_MINIMUM = 2'000'000; // Expected to have at least every second an update from ADSB
        int32_t evictTime = EVICT_TIME_US;
        while ((cache.size() > CLEAR_UP_SIZE) && evictTime > EVICT_TIME_MINIMUM)
        {
            for (auto it = cache.cbegin(); it != cache.cend();)
            {
                const auto lastSeenUs = uint64_t{it->second.lastSeenSeconds} * AdsbCombinedDataStatus::US_PER_SECOND;
                if (it->second.shouldEvict() || usTime - lastSeenUs > static_cast<uint32_t>(evictTime))
                {
              //      printf(".");
                    it = cache.erase(it);
                }
                else
                {
                    ++it;
                }
            }
            evictTime -= EVICT_TIME_US / 4;
             //       printf(" %ld ", evictTime);
        }
    }

    void dump()
    {
        const auto nowSeconds = CoreUtils::monotonic() / AdsbCombinedDataStatus::US_PER_SECOND;
        for (const auto &entry : cache)
        {
            const auto &data = entry.second;
            printf("icao:%06X status:%02X elapsedSeconds:%lu gnssAltitude: %ld\n",
                   static_cast<unsigned>(entry.first), static_cast<unsigned>(data.messageStatus),
                   static_cast<unsigned long>(nowSeconds - data.lastSeenSeconds), static_cast<long>(data.ellipseHeight()));
        }
    }

    size_t size() const
    {
        return cache.size();
    }
};
