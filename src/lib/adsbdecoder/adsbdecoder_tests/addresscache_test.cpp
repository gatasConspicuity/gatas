#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "math.h"
#include <stdio.h>
#include "testhelpers.h"
#include "mockconfig.h"
#include "ace/coreutils.hpp"

#define private public

#include "addresscache.hpp"

// This test needs a bit more validation
TEST_CASE("Address Cache", "[single-file]")
{
    AddressCache<100, 30'000'000> cache;
    REQUIRE(cache.size() == 0);
}

TEST_CASE("Address Cache entry", "[single-file]")
{
    AddressCache<100, 30'000'000> cache;
    REQUIRE(cache.insert(0x123456, 10'000'000) == true);
    REQUIRE(cache.size() == 1);

    REQUIRE(cache.contains(0x123456, 35'000'000) == true);
    REQUIRE(cache.contains(0x123456, 40'000'000) == false);

    REQUIRE(cache.insert(0x123456, 40'000'000) == true);
    REQUIRE(cache.size() == 1);
}

TEST_CASE("Repeated cache hits do not extend the ignore interval")
{
    AddressCache<100, 30'000'000> cache;
    constexpr uint32_t address = 0x123456;
    constexpr uint32_t start = UINT32_MAX - 10'000'000;
    REQUIRE(cache.insert(address, start));

    for (uint32_t seconds = 1; seconds < 30; ++seconds)
    {
        REQUIRE(cache.contains(address, start + seconds * 1'000'000));
    }

    REQUIRE_FALSE(cache.contains(address, start + 30'000'000));
    REQUIRE(cache.size() == 0);
}

TEST_CASE("Address Cache entry and evict", "[single-file]")
{
    auto offset = 100'000'000;
    auto spread = 90'000;
    AddressCache<100, 30'000'000> cache;
    for (int i = 0; i < 100; i++)
    {
        REQUIRE(cache.insert(i, 00'000'000) == true);
    }
    REQUIRE(cache.size() == 100);
    // THis add's about 10 seconds of data
    int i = 0;
    for (i = 0; i < 100; i++)
    {
        REQUIRE(cache.contains(i, offset + spread * i) == false);
    }

    // So during cache evict, we end up with 50%
    cache.evictOldEntries(offset + spread * i);    
    REQUIRE(cache.insert(200, offset + spread * 101) == true);
    REQUIRE(cache.contains(200, offset + spread * 101) == true);
    REQUIRE(cache.size() == 1);
}
