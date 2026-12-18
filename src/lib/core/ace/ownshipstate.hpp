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

        static constexpr uint64_t PRESSURE_MAX_AGE_US =
            3'600'000'000ULL;

        SynchronizedValue<Reading> pressure[std::size(priority)];

        void storePressureOffset(
            float offsetMetres,
            PressureSource source)
        {
            if (!std::isfinite(offsetMetres) ||
                offsetMetres == INVALID_BARO_ALTITUDE)
            {
                return;
            }

            for (std::size_t i = 0; i < std::size(priority); ++i)
            {
                if (priority[i] == source)
                {
                    pressure[i].store(Reading{
                        time_us_64(),
                        offsetMetres
                    });

                    return;
                }
            }
        }

    public:
        static constexpr uint32_t OWNSHIP_POSITION_MAX_AGE_US =    5'000'000;

        SynchronizedValue<OwnshipPositionInfo> location;

        void init(spin_lock_t* lock)
        {
            location.init(lock);
            location.store(OwnshipPositionInfo{});

            for (auto& reading : pressure)
            {
                reading.init(lock);
                reading.store(Reading{});
            }
        }

#ifdef UNIT_TESTING
        unsigned offsetCalls = 0;
        unsigned pressureCalls = 0;
        float lastOffset = 0;
        float lastPressure = 0;
        PressureSource lastSource = PressureSource::Unavailable;
#endif

        // Pressure altitude minus WGS84 ellipsoid height.
        void setPressureOffset(
            float offsetMetres,
            PressureSource source)
        {
            storePressureOffset(offsetMetres, source);
        }

        // Convert measured ambient pressure in hPa to
        // a pressure altitude offset at the current position.
        void updateBarometricPressure(
            float pressureHpa,
            PressureSource source)
        {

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
                44330.77f * (
                    1.0f - std::pow(
                        pressureHpa / 1013.25f,
                        0.190263f));

            const float offset =
                pressureAltitude -
                static_cast<float>(fix.ellipseHeight);

            storePressureOffset(offset, source);
        }

        // Return the highest-priority reading that has
        // not expired.
        etl::optional<PressureOffsetEstimate>
        bestPressureOffset() const
        {
            for (std::size_t i = 0; i < std::size(priority); ++i)
            {
                const auto reading = pressure[i].load();

                if (reading.observedUs == UINT64_MAX)
                {
                    continue;
                }

                const uint64_t ageUs =
                    time_us_64() - reading.observedUs;

                if (ageUs > PRESSURE_MAX_AGE_US)
                {
                    continue;
                }

                return PressureOffsetEstimate{
                    reading.offset,
                    priority[i],
                    static_cast<uint32_t>(
                        reading.observedUs / 1000ULL)
                };
            }

            return etl::nullopt;
        }
    };
}