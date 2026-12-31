#include <catch2/catch_test_macros.hpp>
#include "adsbdatacollector.hpp"

using GATAS::TrafficIngress;

TEST_CASE("ADS-B updates belong to the aircraft returned by start")
{
    AdsbDataCollector<2, 5'000'000> collector;
    REQUIRE(0 == collector.size());

    auto *first = collector.start(0x0000ff, TrafficIngress::Transceiver, 0);
    REQUIRE(nullptr != first);
    REQUIRE(1 == collector.size());
    auto *second = collector.start(0x000fff, TrafficIngress::Transceiver, 0);
    REQUIRE(nullptr != second);
    REQUIRE(2 == collector.size());

    // Updating the first record after looking up the second must still update the first.
    first->updateVelocityHeading(90, 270);
    second->updatePressureAltitude(1234);
    CHECK(90 == first->velocity);
    CHECK(270 == first->heading);
    CHECK(GATAS::INVALID_BARO_ALTITUDE == first->pressureAlt);
    CHECK(0 == second->velocity);
    CHECK(1234 == second->pressureAlt);

    REQUIRE(nullptr == collector.start(0x00ffff, TrafficIngress::Transceiver, 1'000'000));
    CHECK(1 == collector.fullRejections());
    REQUIRE(first == collector.start(0x0000ff, TrafficIngress::Transceiver, 1'000'000));
    REQUIRE(second == collector.start(0x000fff, TrafficIngress::Transceiver, 1'000'000));
    CHECK(90 == first->velocity);
    CHECK(1234 == second->pressureAlt);
    CHECK(2 == collector.size());
}

TEST_CASE("An active ADS-B feed rejects a second feed without refreshing the aircraft")
{
    AdsbDataCollector<1, 5'000'000> collector;
    auto *aircraft = collector.start(42, TrafficIngress::Transceiver, 0);
    REQUIRE(nullptr != aircraft);
    aircraft->updateVelocityHeading(90, 270);
    aircraft->updatePressureAltitude(1234);

    REQUIRE(nullptr == collector.start(42, TrafficIngress::Dump1090, 5'000'000));
    CHECK(0 == collector.fullRejections());
    CHECK(0 == aircraft->lastSeenSeconds);
    CHECK(TrafficIngress::Transceiver == aircraft->positionIngress);

    aircraft = collector.start(42, TrafficIngress::Dump1090, 6'000'000);
    REQUIRE(nullptr != aircraft);
    CHECK(TrafficIngress::Dump1090 == aircraft->positionIngress);
    CHECK(0 == aircraft->velocity);
    CHECK(GATAS::INVALID_BARO_ALTITUDE == aircraft->pressureAlt);
    CHECK(1 == collector.size());
}

TEST_CASE("ADS-B records start fresh after rejection, eviction or clearing")
{
    AdsbDataCollector<1, 5'000'000> collector;
    auto *aircraft = collector.start(42, TrafficIngress::Transceiver, 0);
    REQUIRE(nullptr != aircraft);
    aircraft->updateVelocityHeading(90, 270);
    aircraft->markForEviction();

    SECTION("The same address returns before the next cleanup")
    {
        aircraft = collector.start(42, TrafficIngress::Transceiver, 1'000'000);
        REQUIRE(nullptr != aircraft);
        CHECK_FALSE(aircraft->shouldEvict());
        CHECK(0 == aircraft->velocity);
    }
    SECTION("A new address takes the freed slot")
    {
        collector.evictOldEntries(1'000'000);
        REQUIRE(0 == collector.size());
        aircraft = collector.start(43, TrafficIngress::Transceiver, 1'000'000);
        REQUIRE(nullptr != aircraft);
        CHECK(0 == aircraft->velocity);
    }
    SECTION("Clearing the collector drops all fields")
    {
        collector.clear();
        REQUIRE(0 == collector.size());
        aircraft = collector.start(42, TrafficIngress::Transceiver, 1'000'000);
        REQUIRE(nullptr != aircraft);
        CHECK(0 == aircraft->velocity);
    }
}

TEST_CASE("ADS-B pressure altitude expires across the raw timer wrap")
{
    AdsbDataCollector<4, 5'000'000> collector;
    constexpr uint32_t receivedUs = UINT32_MAX - 1'000'000;
    auto *aircraft = collector.start(42, TrafficIngress::Transceiver, receivedUs);
    REQUIRE(nullptr != aircraft);
    aircraft->updatePressureAltitude(1234);

    const uint64_t returnUs = (uint64_t{1} << 32) + receivedUs;
    collector.evictOldEntries(returnUs);
    REQUIRE(1 == collector.size());
    aircraft = collector.start(42, TrafficIngress::Transceiver, returnUs);
    REQUIRE(nullptr != aircraft);
    CHECK(1234 == aircraft->pressureAlt);
    CHECK(GATAS::INVALID_BARO_ALTITUDE == aircraft->pressureAltitudeAt(returnUs));
}

TEST_CASE("Frequent ADS-B frames advance the pressure age across the raw clock wrap")
{
    AdsbDataCollector<4, 5'000'000> collector;
    constexpr uint64_t startUs = 4'293'000'000ULL;
    auto *aircraft = collector.start(42, TrafficIngress::Transceiver, startUs + 400'000);
    REQUIRE(nullptr != aircraft);
    aircraft->updatePressureAltitude(1234);
    for (uint32_t offsetUs = 500'000; offsetUs <= 5'000'000; offsetUs += 100'000)
    {
        aircraft = collector.start(42, TrafficIngress::Transceiver, startUs + offsetUs);
        REQUIRE(nullptr != aircraft);
        CHECK(1234 == aircraft->pressureAltitudeAt(startUs + offsetUs));
    }
    aircraft = collector.start(42, TrafficIngress::Transceiver, startUs + 5'000'001);
    REQUIRE(nullptr != aircraft);
    CHECK(GATAS::INVALID_BARO_ALTITUDE == aircraft->pressureAltitudeAt(startUs + 5'000'001));
}
