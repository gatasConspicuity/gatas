#pragma once

#include <cstdint>
#include <cstddef>
#include "ace/constants.hpp"
#include "ace/coreutils.hpp"
#include "etl/flat_set.h"

// Fixed-capacity cache of aircraft temporarily rejected by the position filters.
template <size_t SIZE>
class AddressCache
{
    struct Entry
    {
        GATAS::AircraftAddress icao;
        uint32_t expiresUs;
    };

    struct Less
    {
        bool operator()(const Entry &a, const Entry &b) const { return a.icao < b.icao; }
    };

    etl::flat_set<Entry, SIZE, Less> cache;

public:
    void clear() { cache.clear(); }
    size_t size() const { return cache.size(); }

    bool contains(GATAS::AircraftAddress icao, uint32_t nowUs)
    {
        auto it = cache.find(Entry{icao, 0});
        if (it == cache.end())
        {
            return false;
        }
        if (CoreUtils::isUsReachedRaw(it->expiresUs, nowUs))
        {
            cache.erase(it);
            return false;
        }
        return true;
    }

    bool insert(GATAS::AircraftAddress icao, uint32_t nowUs, uint32_t durationUs)
    {
        if (durationUs == 0)
        {
            return true;
        }
        if (cache.full())
        {
            return false;
        }
        cache.insert(Entry{icao, nowUs + durationUs});
        return true;
    }

    void evictOldEntries(uint32_t nowUs)
    {
        for (auto it = cache.begin(); it != cache.end();)
        {
            if (CoreUtils::isUsReachedRaw(it->expiresUs, nowUs))
            {
                it = cache.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
};
