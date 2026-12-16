#pragma once

#include <cstdint>
#include <etl/optional.h>

namespace ADSB
{
    // Diagnostic consensus of selected altimeter settings, never a pressure
    // sensor. The caller supplies nearby positions and serializes access.
    class LocalQnh
    {
        static constexpr uint32_t POSITION_AGE_S = 10;
        static constexpr uint32_t SETTING_AGE_S = 30;
        struct Observation
        {
            uint32_t address;
            uint32_t positionSeconds;
            uint32_t settingSeconds;
            uint16_t tenthsHpa;
        };
        Observation reports[6]{};

    public:
        struct Estimate
        {
            uint16_t tenthsHpa;
            uint8_t aircraft;
        };

        void position(uint32_t address, bool nearby, uint32_t now)
        {
            if (address == 0 || address >= 0xffffff)
            {
                return;
            }
            Observation *freeSlot = nullptr;
            for (auto &report : reports)
            {
                const bool expired = now - report.positionSeconds > POSITION_AGE_S;
                if (report.address == address)
                {
                    if (nearby && !expired)
                    {
                        report.positionSeconds = now;
                        return;
                    }
                    report = {};
                    freeSlot = &report;
                    break;
                }
                if (!report.address || expired)
                {
                    freeSlot = &report;
                }
            }
            if (nearby && freeSlot)
            {
                *freeSlot = {address, now, 0, 0};
            }
        }

        void setting(uint32_t address, uint16_t tenthsHpa, uint32_t now)
        {
            for (auto &report : reports)
            {
                if (report.address == address && now - report.positionSeconds <= POSITION_AGE_S)
                {
                    // TC29 has 0.8 hPa resolution. Exclude both bins adjacent
                    // to standard pressure, even if actual local QNH is close.
                    const bool usable = tenthsHpa >= 9000 && tenthsHpa <= 11000 &&
                                        tenthsHpa != 10128 && tenthsHpa != 10136;
                    report.tenthsHpa = usable ? tenthsHpa : 0;
                    report.settingSeconds = now;
                    return;
                }
            }
        }

        etl::optional<Estimate> estimate(uint32_t now) const
        {
            uint16_t low = UINT16_MAX;
            uint16_t high = 0;
            uint32_t sum = 0;
            uint8_t count = 0;
            for (const auto &report : reports)
            {
                if (!report.address || !report.tenthsHpa || now - report.positionSeconds > POSITION_AGE_S ||
                    now - report.settingSeconds > SETTING_AGE_S)
                {
                    continue;
                }
                low = report.tenthsHpa < low ? report.tenthsHpa : low;
                high = report.tenthsHpa > high ? report.tenthsHpa : high;
                sum += report.tenthsHpa;
                ++count;
            }
            // One vote per ICAO. All fresh reports must agree within one bin.
            if (count < 2 || high - low > 8)
            {
                return etl::nullopt;
            }
            return Estimate{static_cast<uint16_t>((sum + count / 2) / count), count};
        }
    };
}
