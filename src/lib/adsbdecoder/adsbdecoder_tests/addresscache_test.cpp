#include <catch2/catch_test_macros.hpp>
#include "addresscache.hpp"

TEST_CASE("Adaptive address cache expires without extending on hits, including clock wrap")
{
    AddressCache<2> cache;
    constexpr uint32_t start = UINT32_MAX - 5'000'000;
    REQUIRE(cache.insert(1, start, 10'000'000));
    REQUIRE(cache.contains(1, start + 9'999'999));
    REQUIRE_FALSE(cache.contains(1, start + 10'000'000));
    REQUIRE(cache.size() == 0);
    REQUIRE(cache.insert(2, start, 10'000'000));
    cache.evictOldEntries(start + 9'999'999);
    REQUIRE(cache.size() == 1);
    cache.evictOldEntries(start + 10'000'000);
    REQUIRE(cache.size() == 0);
}

TEST_CASE("Zero duration does not cache, full cache rejects new entries")
{
    AddressCache<1> cache;
    REQUIRE(cache.insert(1, 0, 0));
    REQUIRE(cache.size() == 0);
    REQUIRE(cache.insert(1, 0, 1));
    REQUIRE_FALSE(cache.insert(2, 0, 1));
    cache.clear();
    REQUIRE(cache.size() == 0);
}
