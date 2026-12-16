#pragma once

#include <cmath>

#include "etl/array.h"
#include "etl/optional.h"

#include "models.hpp"
#include "spinlockguard.hpp"
#include "pico/time.h"

// Forward declaration avoids the coreutils/messages/ownshipstate include cycle.
namespace CoreUtils
{
    uint32_t timeUs32();
    bool isUsReached(uint32_t referenceUs, uint32_t us);
}

namespace GATAS
{
    struct BarometricPressureSample
    {
        BarometricPressure value{};
        uint64_t observedMs = 0; // Monotonic milliseconds since boot
        bool valid = false;
        float pressureAltitudeMetres = 0.0f;
    };

    // Local update metadata only; never part of the pressure model or wire format.
    enum class BarometricSource : uint8_t
    {
        Internal,
        External
    };

    struct SelectedPressureAltitude
    {
        float metres;
        BarometricSource origin;
        PressureSource method;
    };

    struct OwnshipPressureState
    {
        struct AdsbOffset
        {
            uint32_t observedSeconds;
            uint32_t icao;
            int16_t gnssMinusBaroMetres;
        };
        static constexpr size_t ADSB_OFFSET_SOURCE_COUNT = 6;
        etl::array<etl::optional<AdsbOffset>, ADSB_OFFSET_SOURCE_COUNT> adsbOffsets{};
        static constexpr size_t METHOD_COUNT =
            static_cast<size_t>(PressureSource::ADSBDerived);
        static constexpr size_t ORIGIN_COUNT = 2;

        etl::array<etl::array<BarometricPressureSample, METHOD_COUNT>, ORIGIN_COUNT> samples{};

        BarometricPressureSample &sample(BarometricSource origin, PressureSource method)
        {
            return samples[static_cast<size_t>(origin)][static_cast<size_t>(method)];
        }

        const BarometricPressureSample &sample(BarometricSource origin, PressureSource method) const
        {
            return samples[static_cast<size_t>(origin)][static_cast<size_t>(method)];
        }
    };

    /**
     * Inject one instance into producers and consumers. Initialize before use.
     * Retain the latest sample per origin and method. Selection uses one coherent
     * pressure snapshot; location is a separate snapshot.
     */
    class OwnshipState
    {
        SynchronizedValue<OwnshipPressureState> pressure;

        struct Transponder
        {
            uint64_t observedUs = 0;
            uint32_t icao = 0;
            int32_t feet = 0;
            bool pending = false;
            bool confirmed = false;
        };
        SynchronizedValue<Transponder> transponder;
        static constexpr uint64_t OWN_TRANSPONDER_CONFIRMATION_WINDOW_US = 5'000'000;
        static constexpr uint64_t OWN_TRANSPONDER_ALTITUDE_MAX_AGE_US = 30'000'000;
        static bool validPressure(float value)
        {
            return std::isfinite(value) && value >= 1.0f && value <= 1100.0f;
        }

        static constexpr uint64_t PRESSURE_MAX_AGE_MS = 5'000;

        static bool fresh(const BarometricPressureSample &sample, uint64_t nowMs)
        {
            return sample.valid && sample.observedMs <= nowMs &&
                   nowMs - sample.observedMs <= PRESSURE_MAX_AGE_MS;
        }

        static constexpr BarometricSource origins[] = {BarometricSource::Internal, BarometricSource::External};

        static etl::optional<SelectedPressureAltitude> sensorPressureAltitude(
            const OwnshipPressureState &snapshot, uint64_t nowMs)
        {
            for (const auto origin : origins)
            {
                const auto &sample = snapshot.sample(origin, PressureSource::PressureSensor);
                if (fresh(sample, nowMs))
                {
                    return SelectedPressureAltitude{sample.pressureAltitudeMetres, origin, PressureSource::PressureSensor};
                }
            }
            return etl::nullopt;
        }

        static etl::optional<float> agreedAdsbOffset(const OwnshipPressureState &snapshot, uint32_t monotonicSeconds)
        {
            for (size_t i = 0; i < snapshot.adsbOffsets.size(); ++i)
            {
                const auto &candidate = snapshot.adsbOffsets[i];
                if (!candidate || monotonicSeconds - candidate->observedSeconds > ADSB_OFFSET_REPORT_MAX_AGE_SECONDS)
                {
                    continue;
                }
                for (size_t j = i + 1; j < snapshot.adsbOffsets.size(); ++j)
                {
                    const auto &other = snapshot.adsbOffsets[j];
                    if (other && monotonicSeconds - other->observedSeconds <= ADSB_OFFSET_REPORT_MAX_AGE_SECONDS &&
                        other->icao != candidate->icao &&
                        std::abs(static_cast<int32_t>(candidate->gnssMinusBaroMetres) - other->gnssMinusBaroMetres) <= ADSB_OFFSET_AGREEMENT_METRES)
                    {
                        return (candidate->gnssMinusBaroMetres + other->gnssMinusBaroMetres) * 0.5f;
                    }
                }
            }
            return etl::nullopt;
        }

    public:
        SynchronizedValue<OwnshipPositionInfo> location;

        uint32_t transponderAddress() const
        {
            return transponder.load().icao;
        }

        void selectTransponder(uint32_t icao)
        {
            transponder.update([&](Transponder &sample)
            {
                if (sample.icao != icao)
                {
                    sample = {};
                    sample.icao = icao;
                }
            });
            pressure.update([](OwnshipPressureState &state)
            {
                state.adsbOffsets = {};
            });
        }

        // Recheck identity under the same lock as publication. A selection
        // change may have happened while the decoder was validating the frame.
        void reportTransponderAltitude(uint32_t icao, int32_t feet, bool commB)
        {
            const auto now = time_us_64();
            transponder.update([&](Transponder &sample)
            {
                if (!icao || sample.icao != icao)
                {
                    return;
                }
                const auto age = now - sample.observedUs;
                // Two receivers may deliver the same transmission.
                if (sample.pending && age < 100'000)
                {
                    return;
                }
                const auto maxAge = sample.confirmed ? OWN_TRANSPONDER_ALTITUDE_MAX_AGE_US
                                                     : OWN_TRANSPONDER_CONFIRMATION_WINDOW_US;
                const bool agrees = sample.pending && age <= maxAge &&
                                    std::abs(feet - sample.feet) <= 100;
                // DF20 can have overlaid data parity. It can corroborate an
                // independent DF4/17 sample but cannot start or renew one.
                if (commB)
                {
                    if (agrees)
                    {
                        sample.confirmed = true;
                    }
                    return;
                }
                sample = {now, icao, feet, true, agrees};
            });
        }

        // Keep the existing 150-second window for the separate local QNH report.
        static constexpr uint32_t OWNSHIP_POSITION_MAX_AGE_US = 5'000'000;
        static constexpr uint32_t ADSB_MAX_HORIZONTAL_DISTANCE_METRES = 10'000;
        static constexpr int32_t ADSB_MAX_VERTICAL_DISTANCE_METRES = 750;
        // Whole seconds retain the offset for at least 150 seconds.
        static constexpr uint32_t ADSB_OFFSET_MAX_AGE_SECONDS = 150;
        static constexpr uint32_t ADSB_OFFSET_REPORT_MAX_AGE_SECONDS = 30;
        static constexpr int32_t ADSB_OFFSET_AGREEMENT_METRES = 30;

        static bool withinAdsbReferenceRange(uint32_t horizontalMetres, int64_t verticalMetres)
        {
            return horizontalMetres < ADSB_MAX_HORIZONTAL_DISTANCE_METRES &&
                   verticalMetres > -ADSB_MAX_VERTICAL_DISTANCE_METRES && verticalMetres < ADSB_MAX_VERTICAL_DISTANCE_METRES;
        }

        void updateAdsbAltitudeDifference(uint32_t icao, int16_t differenceMetres, uint32_t horizontalMetres,
                                          int64_t verticalMetres, uint32_t observedSeconds)
        {
            if (withinAdsbReferenceRange(horizontalMetres, verticalMetres))
            {
                pressure.update([&](OwnshipPressureState &state)
                {
                    const OwnshipPressureState::AdsbOffset report{observedSeconds, icao, differenceMetres};
                    size_t replacement = 0;
                    int32_t oldestAge = -1;
                    for (size_t i = 0; i < state.adsbOffsets.size(); ++i)
                    {
                        auto &candidate = state.adsbOffsets[i];
                        // Cached observations can arrive out of order. Negative ages are newer reports.
                        const auto age = candidate ? static_cast<int32_t>(observedSeconds - candidate->observedSeconds) : INT32_MAX;
                        if (candidate && candidate->icao == icao)
                        {
                            if (age >= 0)
                            {
                                candidate = report;
                            }
                            return;
                        }
                        // Prefer an empty slot, then the oldest (including expired) report.
                        if (age >= oldestAge)
                        {
                            oldestAge = age;
                            replacement = i;
                        }
                    }
                    if (oldestAge >= 0)
                    {
                        state.adsbOffsets[replacement] = report;
                    }
                });
            }
        }

        // Optional explicit timestamps for pressure updates and reads use monotonic milliseconds since boot.
        void updateBarometricPressure(
            BarometricSource origin,
            const BarometricPressure &value,
            uint64_t observedMs = time_us_64() / 1'000)
        {
            GATAS_ASSERT(origin == BarometricSource::Internal || origin == BarometricSource::External,
                         "Invalid pressure origin");
            GATAS_ASSERT(static_cast<uint8_t>(value.source) <
                             static_cast<uint8_t>(PressureSource::ADSBDerived),
                         "Invalid pressure source");
            const bool valid = validPressure(value.pressurehPa);
            // Standard-pressure altitude, referenced to 1013.25 hPa. The tropospheric
            // approximation applies below approximately 11 km; QNH is not required.
            // Calculate outside the spinlock and only for valid pressure samples.
            const float altitudeMetres = valid
                ? 44330.0f * (1.0f - powf(value.pressurehPa / 1013.25f, 0.190295f))
                : 0.0f;
            const BarometricPressureSample sample{value, observedMs, valid, altitudeMetres};
            pressure.update(
                [&](OwnshipPressureState &state)
                {
                    state.sample(origin, value.source) = sample;
                });
        }

        OwnshipPressureState loadPressureState() const
        {
            return pressure.load();
        }

        // V3 only carries measured sensor pressure, even with a local transponder fix.
        etl::optional<SelectedPressureAltitude> sensorPressureAltitude(
            uint64_t nowMs = time_us_64() / 1'000) const
        {
            return pressure.load([nowMs](const OwnshipPressureState &snapshot)
            {
                return sensorPressureAltitude(snapshot, nowMs);
            });
        }

        etl::optional<SelectedPressureAltitude> selectedPressureAltitude(
            uint64_t nowMs = time_us_64() / 1'000) const
        {
            const auto own = transponder.load();
            if (own.confirmed && time_us_64() - own.observedUs <= OWN_TRANSPONDER_ALTITUDE_MAX_AGE_US)
            {
                return SelectedPressureAltitude{own.feet * FT_TO_M, BarometricSource::Internal, PressureSource::OwnTransponder};
            }
            const auto snapshot = pressure.load();
            if (const auto measured = sensorPressureAltitude(snapshot, nowMs))
            {
                return measured;
            }

            if (const auto offset = agreedAdsbOffset(snapshot, static_cast<uint32_t>(time_us_64() / 1'000'000)))
            {
                const auto own = location.load();
                if (own.timestamp && CoreUtils::isUsReached(own.timestamp, CoreUtils::timeUs32()) &&
                    !CoreUtils::isUsReached(own.timestamp + OWNSHIP_POSITION_MAX_AGE_US + 1, CoreUtils::timeUs32()))
                {
                    return SelectedPressureAltitude{static_cast<float>(own.ellipseHeight) - *offset,
                                                    BarometricSource::Internal, PressureSource::ADSBDerived};
                }
            }
            constexpr PressureSource methods[] = {PressureSource::Calculated, PressureSource::Unavailable};
            for (const auto method : methods)
            {
                for (const auto origin : origins)
                {
                    const auto &sample = snapshot.sample(origin, method);
                    if (fresh(sample, nowMs))
                    {
                        return SelectedPressureAltitude{sample.pressureAltitudeMetres, origin, method};
                    }
                }
            }
            return etl::nullopt;
        }

        // Returns pressure altitude in metres from the highest-priority fresh source.
        etl::optional<float> calculatePressureAltitude(
            uint64_t nowMs = time_us_64() / 1'000) const
        {
            if (const auto selected = selectedPressureAltitude(nowMs))
            {
                return selected->metres;
            }
            return etl::nullopt;
        }

        void init(spin_lock_t *lock)
        {
            location.init(lock);
            pressure.init(lock);
            transponder.init(lock);
        }
    };
}
