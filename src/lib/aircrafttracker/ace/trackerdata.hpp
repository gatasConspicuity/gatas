#pragma once

#include "ace/coreutils.hpp"
#include "ace/constants.hpp"
#include "ace/models.hpp"
#include "ace/measure.hpp"

#ifndef GATAS_DDB
#define GATAS_DDB 1
#endif
#if GATAS_DDB
#include "ace/ddb.hpp"
#endif

#include "aircraftpathpredictor.hpp"

#include "etl/algorithm.h"
#include "etl/array.h"
#include "etl/unordered_map.h"

/**
 * A tracker data queue for all aircraft received
 * The more TIMESLICES the more this code will spread the positional information in a second
 * because the code will ensure only a maximum of  trackedAircraft.size() / TIMESLICES will be send per each interval
 **/
template <size_t SIZE, uint8_t TIMESLICES, size_t MAX_PREDICTED_AIRCRAFT = SIZE>
class TrackerData
{
private:
    static_assert(MAX_PREDICTED_AIRCRAFT <= SIZE, "MAX_PREDICTED_AIRCRAFT must not exceed SIZE");

    // When less than X persentage the buffers is full, start ioncreaing the adaptive radius
    static constexpr uint8_t ADAPTIVE_RADIUS_PERCENTAGE_INCREASE = 75;
    // Keep this percentage of tracks when full, leaving room for new aircraft.
    static constexpr uint8_t ADAPTIVE_RADIUS_PERCENTAGE_KEEP = 90;
    static constexpr uint32_t HEARTBEAT_TIME = 1'000'000;
    static constexpr uint32_t ADAPTIVE_RADIUS_INCREASE = 1'000;
    static constexpr int32_t SLICE_SIZE_MS = 1'000 / TIMESLICES;
    static constexpr int32_t MAX_POSITION_INTERPOLATIONS_USEC = 10'000'000;
    static constexpr int32_t TIME_SEND_HYSTERESIS = 100'000;
    // Prefer RADIO positions over others for this number of us
    static constexpr int32_t RADIO_PRIORITY_TIMEOUT_US = 4000000;
    static constexpr int32_t MAX_NEARBY_PRESSURE_VERTICAL_DISTANCE_METRES = 914;

    struct TrackerEntry
    {
        // Next scheduler deadline for emitting this aircraft to downstream consumers.
        uint32_t sendTime = 0;
        GATAS::AircraftPositionInfo position;
    };

    struct ByDistance
    {
        bool operator()(const GATAS::AircraftPositionInfo &a, const GATAS::AircraftPositionInfo &b) const
        {
            if (a.distanceFromOwn != b.distanceFromOwn)
            {
                return a.distanceFromOwn < b.distanceFromOwn;
            }
            return a.address < b.address;
        }
    };

    etl::unordered_map<GATAS::AircraftAddress, TrackerEntry, SIZE> trackedAircraft;
    // The predictor can be smaller than trackedAircraft and will keep the N closest tracks.
    AircraftPathPredictor<MAX_PREDICTED_AIRCRAFT> pathPredictor;
#if GATAS_DDB
    DDB ddb;
#endif
    uint32_t adaptiveRadius;
#if GATAS_DDB
    bool ddbLookupsEnabledFlag;
#endif
    bool prefixEnabledFlag;
    bool showSquawkFlag;

    const TrackerEntry *find(GATAS::AircraftAddress address) const
    {
        const auto it = trackedAircraft.find(address);
        return it == trackedAircraft.end() ? nullptr : &it->second;
    }

    static bool isExpired(const GATAS::AircraftPositionInfo &position, uint32_t currentTime)
    {
        return CoreUtils::usToReference(position.timestamp + MAX_POSITION_INTERPOLATIONS_USEC, currentTime) <= 0;
    }

    void predictPosition(GATAS::AircraftPositionInfo &position,
                         uint32_t currentTime,
                         const GATAS::OwnshipPositionInfo &ownship) const
    {
        position = pathPredictor.extrapolatedPos(currentTime, position);
        // Unpredicted positions retain their measured distance even if ownship moves.
        // Issue 4 is deferred: tracks without predictor slots are usually farther away.
        // Revisit if realistic traffic shows a meaningful nearest-ten selection error;
        // disabling prediction can also leave nearby aircraft with stale distances.
        if (position.distanceFromOwn == static_cast<uint32_t>(INT32_MIN))
        {
            auto fromOwn = CoreUtils::getDistanceRelNorthRelEastInt(ownship.lat, ownship.lon, position.lat, position.lon);
            position.distanceFromOwn = fromOwn.distance;
        }
    }

    // Called when full and no expired tracks can be reclaimed. Remove by count,
    // not radius: similar distances must not cause an entire cluster to be lost.
    void trimFarthestAircraft()
    {
        constexpr size_t keepCount = SIZE * ADAPTIVE_RADIUS_PERCENTAGE_KEEP / 100;
        // Keep the farthest entries in descending order. Only four pointers
        // are needed for 32 tracks. Erasing a map node preserves the others.
        etl::array<const GATAS::AircraftPositionInfo *, SIZE - keepCount> farthest;
        size_t count = 0;
        for (const auto &pair : trackedAircraft)
        {
            const auto &position = pair.second.position;
            if (count == farthest.size() && !ByDistance()(*farthest.back(), position))
            {
                continue;
            }
            if (count < farthest.size())
            {
                ++count;
            }
            size_t i = count - 1;
            while (i > 0 && ByDistance()(*farthest[i - 1], position))
            {
                farthest[i] = farthest[i - 1];
                --i;
            }
            farthest[i] = &position;
        }

        adaptiveRadius = farthest.back()->distanceFromOwn;
        for (const auto *position : farthest)
        {
            const auto address = position->address;
            pathPredictor.remove(address);
            trackedAircraft.erase(address);
        }
    }

    void increaseAdaptiveRadius()
    {
        if (trackedAircraft.size() < (SIZE * ADAPTIVE_RADIUS_PERCENTAGE_INCREASE) / 100)
        {
            adaptiveRadius = etl::min(adaptiveRadius + ADAPTIVE_RADIUS_INCREASE, GATAS::ADAPTIVE_RADIUS_MAX);
        }
    }

    bool removeExpired()
    {
        bool cleaned = false;
        uint32_t us = CoreUtils::timeUs32();

        for (auto it = trackedAircraft.begin(); it != trackedAircraft.end();)
        {
            if (isExpired(it->second.position, us))
            {
                pathPredictor.remove(it->first);
                it = trackedAircraft.erase(it);
                cleaned = true;
            }
            else
            {
                ++it;
            }
        }

        return cleaned;
    }

public:
    TrackerData()
        : adaptiveRadius(GATAS::ADAPTIVE_RADIUS_MAX * 0.75),
#if GATAS_DDB
          ddbLookupsEnabledFlag(false),
#endif
          prefixEnabledFlag(false),
          showSquawkFlag(false)
    {
        pathPredictor.enabled(false);
    }

    template <typename Callback>
    void forEachPosition(const Callback &callback) const
    {
        for (const auto &pair : trackedAircraft)
        {
            callback(pair.second.position);
        }
    }

    etl::optional<float> nearbyPressureOffset(const GATAS::OwnshipPositionInfo &ownship) const
    {
        // The decoder only records each aircraft's reported GNSS-to-baro offset. Applying it to ownship
        // needs current ownship and tracked-traffic context: require two fresh, nearby reports that agree
        // in implied pressure before deriving an ownship offset. Keep that selection policy in the tracker.
        const auto now = CoreUtils::timeUs32();
        if (ownship.timestamp == 0 || now - ownship.timestamp > GATAS::OwnshipState::OWNSHIP_POSITION_MAX_AGE_US)
        {
            return etl::nullopt;
        }

        struct Candidate
        {
            uint64_t distanceSquared = UINT64_MAX;
            const GATAS::AircraftPositionInfo *position = nullptr;
        };
        Candidate closest;
        Candidate second;
        forEachPosition([&](const GATAS::AircraftPositionInfo &position)
        {
            if (position.protocol != GATAS::ConspicuityProtocol::ADSB ||
                position.ingress != GATAS::TrafficIngress::Transceiver ||
                position.adsbPressureOffset == INT16_MAX || isExpired(position, now))
            {
                return;
            }

            // Whole metres within 3,000 ft (914.4 m).
            const int64_t vertical = int64_t{position.ellipseHeight} - ownship.ellipseHeight;
            if (vertical < -MAX_NEARBY_PRESSURE_VERTICAL_DISTANCE_METRES ||
                vertical > MAX_NEARBY_PRESSURE_VERTICAL_DISTANCE_METRES)
            {
                return;
            }
            const auto horizontal = position.relativeFromOwn(ownship.lat, ownship.lon).distance;
            if (horizontal > adaptiveRadius)
            {
                return;
            }

            const Candidate candidate{uint64_t{horizontal} * horizontal + static_cast<uint64_t>(vertical * vertical), &position};
            if (candidate.distanceSquared < closest.distanceSquared)
            {
                second = closest;
                closest = candidate;
            }
            else if (candidate.distanceSquared < second.distanceSquared)
            {
                second = candidate;
            }
        });
        if (!second.position)
        {
            return etl::nullopt;
        }

        const float firstOffset = closest.position->adsbPressureOffset;
        const float secondOffset = second.position->adsbPressureOffset;
        // Compare the implied pressures at the same ownship height using the inverse ISA conversion.
        const auto pressureAtOffset = [&](float offset)
        {
            return CoreUtils::pressureHpaAtAltitude(static_cast<float>(ownship.ellipseHeight) + offset);
        };
        if (std::abs(pressureAtOffset(firstOffset) - pressureAtOffset(secondOffset)) <= 2.0f)
        {
            return (firstOffset + secondOffset) * 0.5f;
        }
        return etl::nullopt;
    }

    void ddbEnabled(bool enabled)
    {
#if GATAS_DDB
        ddbLookupsEnabledFlag = enabled;
#else
        (void)enabled;
#endif
    }

    void prefixEnabled(bool enabled)
    {
        prefixEnabledFlag = enabled;
    }

    void showSquawk(bool enabled)
    {
        showSquawkFlag = enabled;
    }

    void pathPrediction(bool enabled)
    {
        pathPredictor.enabled(enabled);
    }

    bool full() const
    {
        return trackedAircraft.full();
    }

    uint16_t size() const
    {
        return static_cast<uint16_t>(trackedAircraft.size());
    }

    uint32_t radius() const
    {
        return adaptiveRadius;
    }

    void dump() const
    {
        int c = 0;
        for (const auto &pair : trackedAircraft)
        {
            const auto &it = pair.second;
            printf("%3d icao:%6lX sendTime:%8ld time:%8ld  dist:%ld lat:%.6f lon:%.6f\n",
                   c, it.position.address, it.sendTime, CoreUtils::timeUs32(),
                   it.position.distanceFromOwn, it.position.lat, it.position.lon);
            c += 1;
        }
    }

    bool insert(GATAS::AircraftPositionInfo &position)
    {
        GATAS_MEASURE("insert", 400);
        auto time = CoreUtils::timeUs32();
        auto it = trackedAircraft.find(position.address);
        if (it != trackedAircraft.end())
        {
            // Keep the stored measurement and predictor history on the same timeline;
            // older coordinates combined with newer history produce invalid extrapolation.
            const int32_t sampleOrderUs = static_cast<int32_t>(position.timestamp - it->second.position.timestamp);
            if (sampleOrderUs < 0)
            {
                return false;
            }

            // Prefer qualifying direct and relayed radio reports to ADS-B and MLAT for
            // RADIO_PRIORITY_TIMEOUT_US. Reject lower-priority reports before they
            // can delete a fresh radio track by placing it outside the radius.
            const auto &trackedPosition = it->second.position;
            const bool trackedIsRadio = GATAS::qualifiesForRadioTrafficPriority(trackedPosition.ingress, trackedPosition.protocol);
            const bool incomingIsAdsbOrMlat = position.protocol == GATAS::ConspicuityProtocol::ADSB ||
                                              position.protocol == GATAS::ConspicuityProtocol::MLAT;
            if (trackedIsRadio && incomingIsAdsbOrMlat &&
                !CoreUtils::isUsReached(trackedPosition.timestamp + RADIO_PRIORITY_TIMEOUT_US, time))
            {
                return false;
            }

            // An accepted position outside the active radius supersedes the old
            // in-range position; retaining it would predict an aircraft that has left.
            if (position.distanceFromOwn > adaptiveRadius)
            {
                pathPredictor.remove(position.address);
                trackedAircraft.erase(it);
                return false;
            }

            // Preserve the deadline so high-rate updates cannot starve other tracks.
            storePosition(it->second, position);
            return true;
        }

        if (position.distanceFromOwn > adaptiveRadius)
        {
            return false;
        }

        if (trackedAircraft.full())
        {
            if (!removeExpired())
            {
                trimFarthestAircraft();
            }
        }

        GATAS_VERIFY(!trackedAircraft.full(), "TrackerData: Should never be full");
        if (trackedAircraft.full())
        {
            return false;
        }

        // Full-storage cleanup may have reduced the radius since the first check.
        if (position.distanceFromOwn > adaptiveRadius)
        {
            return false;
        }

        auto &entry = trackedAircraft[position.address];
        entry.sendTime = time;
        storePosition(entry, position);
        return true;
    }

private:
    void storePosition(TrackerEntry &entry, GATAS::AircraftPositionInfo &position)
    {
        if (
#if GATAS_DDB
            ddbLookupsEnabledFlag ||
#endif
            showSquawkFlag || prefixEnabledFlag)
        {
#if GATAS_DDB
            assignCallsignFromDDB(position);
#endif
            assignSquawkCallsign(position);
            assignProtocolPrefix(position);
        }
        entry.position = position;

        pathPredictor.update(position);
    }

public:

    /**
     * Assign a callsign from DDB if the callsign field is empty
     * @param position
     */
#if GATAS_DDB
    void assignCallsignFromDDB(GATAS::AircraftPositionInfo &position)
    {
        if (ddbLookupsEnabledFlag && position.callSign.empty())
        {
            auto ddbEntry = ddb.lookup(position.address);
            if (ddbEntry)
            {
                position.callSign = ddbEntry->reg();
            }
        }
    }
#endif

    void assignProtocolPrefix(GATAS::AircraftPositionInfo &position)
    {
        if (prefixEnabledFlag)
        {
            GATAS::CallSign prefixedCallSign(GATAS::toShortString(position.protocol));
            position.callSign.insert(0, prefixedCallSign);
        }
    }

    void assignSquawkCallsign(GATAS::AircraftPositionInfo &position)
    {
        if (showSquawkFlag && position.squawk != -1)
        {
            const uint16_t squawk = static_cast<uint16_t>(position.squawk);
            position.callSign = "0000";
            position.callSign[0] = static_cast<char>('0' + (squawk / 1000U) % 10U);
            position.callSign[1] = static_cast<char>('0' + (squawk / 100U) % 10U);
            position.callSign[2] = static_cast<char>('0' + (squawk / 10U) % 10U);
            position.callSign[3] = static_cast<char>('0' + squawk % 10U);
        }
    }

    void sendScheduled(const etl::delegate<void(const GATAS::AircraftPositionInfo &)> &callback,
                       const GATAS::OwnshipPositionInfo &ownship)
    {
        auto currentTime = CoreUtils::timeUs32();
        size_t count = 0;
        size_t maxPerRound = (trackedAircraft.size() + TIMESLICES - 1) / TIMESLICES;
        for (auto &pair : trackedAircraft)
        {
            auto &it = pair.second;
            // Check the measurement age before prediction can advance its timestamp.
            // Expired tracks stay in storage until maintenance or insertion cleanup.
            if (isExpired(it.position, currentTime))
            {
                continue;
            }
            if (CoreUtils::isUsReached(it.sendTime, currentTime))
            {
                GATAS::AircraftPositionInfo position = it.position;
                predictPosition(position, currentTime, ownship);
                callback(position);
                count += 1;
                it.sendTime = currentTime + HEARTBEAT_TIME;
                if (count >= maxPerRound)
                {
                    return;
                }
            }
        }
    }

    void maintenance()
    {
        removeExpired();
        pathPredictor.maintenance(CoreUtils::timeUs32());
        increaseAdaptiveRadius();
    }

    // The output doubles as a max-heap once there are more tracks than slots.
    // The farthest selected aircraft is at the root. Output order is unspecified.
    void adslUplinkTrigger(const GATAS::OwnshipPositionInfo &ownship, etl::ivector<GATAS::AircraftPositionInfo> &result) const
    {
        GATAS_MEASURE("adslUplinkTrigger", 1200);
        result.clear();
        if (result.max_size() == 0)
        {
            return;
        }

        const auto currentTime = CoreUtils::timeUs32();
        for (const auto &pair : trackedAircraft)
        {
            if (isExpired(pair.second.position, currentTime))
            {
                continue;
            }

            auto candidate = pair.second.position;
            predictPosition(candidate, currentTime, ownship);
            if (!result.full())
            {
                result.push_back(candidate);
                if (result.full() && trackedAircraft.size() > result.size())
                {
                    etl::make_heap(result.begin(), result.end(), ByDistance());
                }
            }
            else if (ByDistance()(candidate, result.front()))
            {
                etl::pop_heap(result.begin(), result.end(), ByDistance());
                result.back() = candidate;
                etl::push_heap(result.begin(), result.end(), ByDistance());
            }
        }
    }
};
