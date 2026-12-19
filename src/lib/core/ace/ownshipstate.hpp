#pragma once

#include <cmath>
#include <cstdint>
#include <iterator>

#include "etl/optional.h"
#include "models.hpp"
#include "spinlockguard.hpp"
#include "pico/time.h"

namespace CoreUtils
{
    uint32_t timeUs32();
}

namespace GATAS
{
    struct PressureOffsetEstimate
    {
        float metres;
        PressureSource source;
        uint32_t observedMs;
    };

    class OwnshipState
    {
    private:
        struct Reading
        {
            uint64_t observedUs = UINT64_MAX;
            float offset = INVALID_BARO_ALTITUDE;
        };

        static constexpr PressureSource priority[] = {
            PressureSource::SensorInternal,
            PressureSource::ADSBOwnship,
            PressureSource::SensorExternal,
            PressureSource::ADSBDerived,
            PressureSource::CalculatedInternal,
            PressureSource::CalculatedExternal,
        };

        static constexpr uint64_t pressureMaxAgeUs(PressureSource source)
        {
            switch (source)
            {
            case PressureSource::ADSBOwnship:
                return 30'000'000ULL;
            case PressureSource::ADSBDerived:
                return 1'800'000'000ULL;
            default:
                return 3'600'000'000ULL;
            }
        }

        SynchronizedValue<Reading> pressure[std::size(priority)];

        void storePressureOffset(
            float offsetMetres,
            PressureSource source)
        {
            for (std::size_t i = 0; i < std::size(priority); ++i)
            {
                if (priority[i] == source)
                {
                    pressure[i].store(offsetMetres == INVALID_BARO_ALTITUDE
                                          ? Reading{}
                                          : Reading{time_us_64(), offsetMetres});

                    return;
                }
            }
        }

    public:
        static constexpr uint32_t OWNSHIP_POSITION_MAX_AGE_US = 5'000'000;

        SynchronizedValue<OwnshipPositionInfo> location;

        void init(spin_lock_t *lock)
        {
            location.init(lock);
            location.store(OwnshipPositionInfo{});

            for (auto &reading : pressure)
            {
                reading.init(lock);
                reading.store(Reading{});
            }
        }

        // Pressure altitude minus WGS84 ellipsoid height.
        void setPressureOffset(float offsetMetres, PressureSource source)
        {
            if (std::isfinite(offsetMetres) && offsetMetres != INVALID_BARO_ALTITUDE)
            {
                storePressureOffset(offsetMetres, source);
            }
        }

        // Convert measured ambient pressure in hPa to
        // a pressure altitude offset at the current position.
        void updateBarometricPressure(
            float pressureHpa,
            PressureSource source)
        {

            if (pressureHpa == INVALID_PRESSSURE_HPA)
            {
                storePressureOffset(INVALID_BARO_ALTITUDE, source);
                return;
            }

            if (!std::isfinite(pressureHpa) ||
                pressureHpa <= 0.0f)
            {
                return;
            }

            const auto fix = location.load();

            const uint32_t ageUs =
                CoreUtils::timeUs32() - fix.timestamp;

            if (fix.timestamp == 0 ||
                ageUs > OWNSHIP_POSITION_MAX_AGE_US)
            {
                return;
            }

            // ISA pressure altitude in metres.
            const float pressureAltitude =
                44330.77f * (1.0f - std::pow(
                                        pressureHpa / 1013.25f,
                                        0.190263f));

            const float offset =
                pressureAltitude -
                static_cast<float>(fix.ellipseHeight);

            setPressureOffset(offset, source);
        }

        // Pressure altitude in metres at the current ownship fix.
        etl::optional<float> getPressureAltitude(bool measuredOnly = false) const
        {
            const auto fix = location.load();
            if (fix.timestamp == 0 || CoreUtils::timeUs32() - fix.timestamp > OWNSHIP_POSITION_MAX_AGE_US)
            {
                return etl::nullopt;
            }
            if (const auto offset = bestPressureOffset(measuredOnly))
            {
                return static_cast<float>(fix.ellipseHeight) + offset->metres;
            }
            return etl::nullopt;
        }

        // Return the highest-priority reading that has
        // not expired.
        etl::optional<PressureOffsetEstimate>
        bestPressureOffset(bool measuredOnly = false) const
        {
            const auto nowUs = time_us_64();
            for (std::size_t i = 0; i < std::size(priority); ++i)
            {
                if (measuredOnly && priority[i] != PressureSource::SensorInternal &&
                    priority[i] != PressureSource::SensorExternal)
                {
                    continue;
                }
                const auto reading = pressure[i].load();

                if (reading.observedUs == UINT64_MAX)
                {
                    continue;
                }

                if (nowUs > reading.observedUs && nowUs - reading.observedUs > pressureMaxAgeUs(priority[i]))
                {
                    continue;
                }

                return PressureOffsetEstimate{
                    reading.offset,
                    priority[i],
                    static_cast<uint32_t>(
                        reading.observedUs / 1000ULL)};
            }

            return etl::nullopt;
        }
    };
}
