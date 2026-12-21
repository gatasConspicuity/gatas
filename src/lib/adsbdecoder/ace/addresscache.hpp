#pragma once

#include "iaddresscache.hpp"

#include "ace/coreutils.hpp"
#include "ace/constants.hpp"
#include "ace/models.hpp"

#include "etl/flat_set.h"

template <size_t SIZE, int32_t EVICT_TIME_US>
class AddressCache : public IAddressCache
{
private:
    // 80% means that when the cache is full, eviction will happen till the cache is 80% full
    static constexpr int32_t CLEAR_UP_SIZE = (SIZE * 90) / 100;
    static constexpr int32_t EVICT_STEP_US = 5'000'000;

    struct CacheEntry
    {
        GATAS::AircraftAddress icao;
        uint32_t lastSeen;

        CacheEntry() = delete;

        CacheEntry(GATAS::AircraftAddress icao_, uint32_t lastSeen_)
            : icao(icao_), lastSeen(lastSeen_) {}
    };

    struct CacheEntryLess
    {
        constexpr bool operator()(const CacheEntry &lhs, const CacheEntry &rhs) const
        {
            return lhs.icao < rhs.icao;
        }
    };

    etl::flat_set<CacheEntry, SIZE, CacheEntryLess> cache;

public:
    void clear()
    {
        cache.clear();
    }

    size_t size() const
    {
        return cache.size();
    }

    /**
     * Return true while the entry is inside its fixed ignore interval.
     */
    bool contains(uint32_t icao, uint32_t usTime)
    {
        auto it = cache.find(CacheEntry{icao, usTime});
        if (it == cache.end())
        {
            return false;
        }

        if (CoreUtils::usToReferenceRaw(it->lastSeen, usTime) <= -EVICT_TIME_US)
        {
            cache.erase(it);
            return false;
        }

        return true;
    }

    bool insert(uint32_t address, uint32_t usTime)
    {
        if (cache.full())
        {
            return false;
        }
        cache.insert(CacheEntry{address, usTime});

        return true;
    }

    /**
     * This method remove all older entries trying to find entries on a best efford.
     * It assumes that there is some form of distribution of airplanes coming in.
     * 100 planes per second in a cache of 100 is never going to work nice
     * THis could be done better to only evict olders entries.
     */
    void evictOldEntries(uint32_t usTime)
    {
        constexpr int32_t EVICT_TIME_MINIMUM = 2'000'000;

        for (auto it = cache.begin(); it != cache.end();)
        {
            if (CoreUtils::usToReferenceRaw(it->lastSeen, usTime) <= -EVICT_TIME_US)
            {
                it = cache.erase(it);
            }
            else
            {
                ++it;
            }
        }

        // Always ensure there is room for new cache entries be reducing evictTime untill there is room again
        auto evictTime = EVICT_TIME_US;
        while ((cache.size() > CLEAR_UP_SIZE) && evictTime > EVICT_TIME_MINIMUM)
        {
            for (auto it = cache.begin(); it != cache.end();)
            {
                if (CoreUtils::usToReferenceRaw(it->lastSeen, usTime) < -evictTime)
                {
                    it = cache.erase(it);
                }
                else
                {
                    ++it;
                }
            }

            evictTime -= EVICT_STEP_US;
        }
    }
};
