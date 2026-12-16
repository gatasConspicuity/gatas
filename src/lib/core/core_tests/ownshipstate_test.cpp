#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <limits>

#include "ace/ownshipstate.hpp"
#include "ace/coreutils.hpp"

using Source = GATAS::PressureSource;
using Origin = GATAS::BarometricSource;

TEST_CASE("Pressure selection prefers method then origin", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    const auto currentOrigin = GENERATE(Origin::Internal, Origin::External);
    const auto incomingOrigin = GENERATE(Origin::Internal, Origin::External);
    const auto currentMethod = GENERATE(Source::PressureSensor, Source::Calculated, Source::Unavailable);
    const auto incomingMethod = GENERATE(Source::PressureSensor, Source::Calculated, Source::Unavailable);
    state.updateBarometricPressure(currentOrigin, {1013.25f, currentMethod}, 1000);
    const auto snapshot = state.loadPressureState();
    state.updateBarometricPressure(incomingOrigin, {898.7628f, incomingMethod}, 2000);
    const bool incomingPreferred = currentMethod != incomingMethod
        ? static_cast<uint8_t>(incomingMethod) > static_cast<uint8_t>(currentMethod)
        : incomingOrigin == Origin::Internal || currentOrigin == Origin::External;
    REQUIRE(state.calculatePressureAltitude(2000).value() ==
            Catch::Approx(incomingPreferred ? 1000.0f : 0.0f).margin(0.1f));
    REQUIRE(snapshot.sample(currentOrigin, currentMethod).value.pressurehPa == 1013.25f);
    REQUIRE(state.loadPressureState().sample(incomingOrigin, incomingMethod).value.pressurehPa == 898.7628f);
    if (currentOrigin != incomingOrigin || currentMethod != incomingMethod)
    {
        REQUIRE(state.loadPressureState().sample(currentOrigin, currentMethod).value.pressurehPa == 1013.25f);
    }
}

TEST_CASE("Fresh backup pressure takes over immediately when the preferred sample expires", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    constexpr uint64_t now = 1'800'000'000'000;
    state.updateBarometricPressure(Origin::Internal, {1013.25f, Source::PressureSensor}, now);
    state.updateBarometricPressure(Origin::External, {898.7628f, Source::PressureSensor}, now + 1000);
    state.updateBarometricPressure(Origin::External, {1025.0f, Source::Calculated}, now + 2000);
    REQUIRE(state.calculatePressureAltitude(now + 5000).value() == Catch::Approx(0.0f).margin(0.1f));
    REQUIRE(state.selectedPressureAltitude(now + 5000)->origin == Origin::Internal);
    REQUIRE(state.selectedPressureAltitude(now + 5000)->method == Source::PressureSensor);
    REQUIRE(state.calculatePressureAltitude(now + 5001).value() == Catch::Approx(1000.0f).margin(0.1f));
    REQUIRE(state.selectedPressureAltitude(now + 5001)->origin == Origin::External);
    REQUIRE(state.selectedPressureAltitude(now + 5001)->method == Source::PressureSensor);
    REQUIRE(state.calculatePressureAltitude(now + 6001).value() == Catch::Approx(-97.4f).margin(0.1f));
    REQUIRE(state.selectedPressureAltitude(now + 6001)->origin == Origin::External);
    REQUIRE(state.selectedPressureAltitude(now + 6001)->method == Source::Calculated);
    REQUIRE_FALSE(state.calculatePressureAltitude(now + 7001));
    REQUIRE_FALSE(state.selectedPressureAltitude(now + 7001));
}

TEST_CASE("Invalidating one source immediately selects another fresh source", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    const auto origin = GENERATE(Origin::Internal, Origin::External);
    const auto other = origin == Origin::Internal ? Origin::External : Origin::Internal;
    state.updateBarometricPressure(origin, {1013.25f, Source::PressureSensor}, 1000);
    state.updateBarometricPressure(origin, {898.7628f, Source::Calculated}, 1000);
    state.updateBarometricPressure(other, {GATAS::INVALID_PRESSSURE_HPA, Source::PressureSensor}, 2000);
    REQUIRE(state.calculatePressureAltitude(2000).value() == Catch::Approx(0.0f).margin(0.1f));
    state.updateBarometricPressure(origin, {GATAS::INVALID_PRESSSURE_HPA, Source::PressureSensor}, 2000);
    REQUIRE(state.calculatePressureAltitude(2000).value() == Catch::Approx(1000.0f).margin(0.1f));
    state.updateBarometricPressure(origin, {GATAS::INVALID_PRESSSURE_HPA, Source::Calculated}, 2000);
    REQUIRE_FALSE(state.calculatePressureAltitude(2000));
}

TEST_CASE("Pressure altitude uses ambient pressure without QNH or GPS", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    REQUIRE_FALSE(state.calculatePressureAltitude(100));
    const auto source = GENERATE(Source::PressureSensor, Source::Calculated, Source::Unavailable);
    struct Case { float hpa; float metres; };
    const Case cases[] = {{1013.25f, 0.0f}, {898.7628f, 1000.0f}, {1025.0f, -97.4f}};
    for (const auto &test : cases)
    {
        state.updateBarometricPressure(Origin::Internal, {test.hpa, source}, 100);
        REQUIRE(state.calculatePressureAltitude(100).value() == Catch::Approx(test.metres).margin(0.1f));
    }
}

TEST_CASE("Pressure updates cache altitude together with each sample", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    state.updateBarometricPressure(Origin::External, {898.7628f, Source::PressureSensor}, 100);
    const auto before = state.loadPressureState();
    REQUIRE(before.sample(Origin::External, Source::PressureSensor).pressureAltitudeMetres == Catch::Approx(1000.0f).margin(0.1f));
    REQUIRE(state.calculatePressureAltitude(100).value() == Catch::Approx(1000.0f).margin(0.1f));

    state.updateBarometricPressure(Origin::External, {1025.0f, Source::PressureSensor}, 101);
    const auto after = state.loadPressureState();
    REQUIRE(before.sample(Origin::External, Source::PressureSensor).pressureAltitudeMetres == Catch::Approx(1000.0f).margin(0.1f));
    REQUIRE(after.sample(Origin::External, Source::PressureSensor).pressureAltitudeMetres == Catch::Approx(-97.4f).margin(0.1f));
    REQUIRE(state.calculatePressureAltitude(101).value() == Catch::Approx(-97.4f).margin(0.1f));

    state.updateBarometricPressure(Origin::External, {GATAS::INVALID_PRESSSURE_HPA, Source::PressureSensor}, 102);
    REQUIRE_FALSE(state.loadPressureState().sample(Origin::External, Source::PressureSensor).valid);
    REQUIRE_FALSE(state.calculatePressureAltitude(102));
}

TEST_CASE("Pressure validation includes the specified endpoints and rejects values outside them", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    GATAS::OwnshipPositionInfo location{};
    location.ellipseHeight = 450;
    state.location.store(location);
    for (const float valid : {1.0f, 1100.0f})
    {
        state.updateBarometricPressure(Origin::Internal, {valid, Source::PressureSensor}, 100);
        REQUIRE(state.calculatePressureAltitude(100).has_value());
    }
    for (const float invalid : {GATAS::INVALID_PRESSSURE_HPA, 0.0f, 0.999f, 1100.001f,
                                std::numeric_limits<float>::quiet_NaN(),
                                std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity()})
    {
        state.updateBarometricPressure(Origin::Internal, {invalid, Source::PressureSensor}, 100);
        REQUIRE_FALSE(state.calculatePressureAltitude(100));
        REQUIRE(state.location.load().ellipseHeight == 450);
    }
}

TEST_CASE("Out-of-range preferred pressure falls back to a valid source", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    state.updateBarometricPressure(Origin::Internal, {1013.25f, Source::PressureSensor}, 100);
    state.updateBarometricPressure(Origin::External, {898.7628f, Source::PressureSensor}, 100);
    state.updateBarometricPressure(Origin::Internal, {1100.1f, Source::PressureSensor}, 101);
    REQUIRE(state.calculatePressureAltitude(101).value() == Catch::Approx(1000.0f).margin(0.1f));
    state.updateBarometricPressure(Origin::Internal, {1013.25f, Source::PressureSensor}, 102);
    REQUIRE(state.calculatePressureAltitude(102).value() == Catch::Approx(0.0f).margin(0.1f));
}

TEST_CASE("Pressure rejects future and expired monotonic timestamps", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    constexpr uint64_t now = 1'800'000'000'000;
    state.updateBarometricPressure(Origin::Internal, {1013.25f, Source::PressureSensor}, now);
    REQUIRE_FALSE(state.calculatePressureAltitude(now - 1));
    REQUIRE_FALSE(state.calculatePressureAltitude(now + 1'000'000));
    state.updateBarometricPressure(Origin::External, {898.7628f, Source::Calculated}, now - 100'000);
    REQUIRE(state.calculatePressureAltitude(now - 100'000).value() == Catch::Approx(1000.0f).margin(0.1f));
}

TEST_CASE("ADS-B pressure fallback requires two nearby aircraft with agreeing offsets", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    GATAS::OwnshipPositionInfo own{};
    own.timestamp = CoreUtils::timeUs32() - 1;
    own.ellipseHeight = 800;
    state.location.store(own);
    const auto selectedAt = [&](uint64_t nowMs)
    {
        time_us_Value = nowMs * 1000;
        own.timestamp = CoreUtils::timeUs32();
        state.location.store(own);
        return state.selectedPressureAltitude(nowMs);
    };
    state.updateAdsbAltitudeDifference(1, 60, 0, 0, 1);
    REQUIRE_FALSE(selectedAt(1000));
    state.updateAdsbAltitudeDifference(2, 50, 0, 0, 6);
    REQUIRE(745 == selectedAt(6000)->metres);
    state.updateAdsbAltitudeDifference(1, 0, 0, 0, 6);
    REQUIRE_FALSE(selectedAt(6000));
    state.updateBarometricPressure(Origin::External, {1013.25f, Source::Calculated}, 6000);
    REQUIRE(Source::Calculated == selectedAt(6000)->method);
    state.updateBarometricPressure(Origin::External, {1013.25f, Source::PressureSensor}, 6000);
    REQUIRE(Source::PressureSensor == selectedAt(6000)->method);
    state.updateBarometricPressure(Origin::External, {GATAS::INVALID_PRESSSURE_HPA, Source::PressureSensor}, 6000);
    REQUIRE(Source::Calculated == selectedAt(6000)->method);
    state.updateAdsbAltitudeDifference(1, 60, 0, 0, 10);
    state.updateAdsbAltitudeDifference(2, 50, 0, 0, 10);
    REQUIRE(Source::ADSBDerived == selectedAt(12'000)->method);
    REQUIRE(745 == selectedAt(12'000)->metres);
    REQUIRE_FALSE(selectedAt(41'000));
    state.updateAdsbAltitudeDifference(2, 50, 10'000, 0, 42);
    REQUIRE_FALSE(selectedAt(42'000));

    // A later position reuses the original offset timestamp, even after a newer aircraft report.
    state.updateAdsbAltitudeDifference(2, 30, 0, 0, 65);
    state.updateAdsbAltitudeDifference(1, 60, 0, 0, 50);
    REQUIRE(755 == selectedAt(80'000)->metres);
    REQUIRE_FALSE(selectedAt(81'000));
}

TEST_CASE("Clock corrections cannot expire or revive pressure samples", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    const auto start = time_us_64();
    const auto epoch = CoreUtils::msSinceEpoch();
    state.updateBarometricPressure(Origin::Internal, {1013.25f, Source::PressureSensor});
    time_us_64_SET(start + 5'000'000);
    CoreUtils::setOffsetMsSinceEpoch(epoch + 60'000);
    const auto fresh = state.sensorPressureAltitude();
    time_us_64_SET(start + 5'001'000);
    CoreUtils::setOffsetMsSinceEpoch(epoch + 2'000);
    const auto expired = state.selectedPressureAltitude();
    time_us_64_SET(start);
    CoreUtils::setOffsetMsSinceEpoch(epoch);
    REQUIRE(fresh);
    REQUIRE_FALSE(expired);
}

TEST_CASE("Full ADS-B cache keeps the newest agreeing aircraft", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    const auto start = time_us_64();
    time_us_64_SET(7'000'000);
    GATAS::OwnshipPositionInfo own{};
    own.timestamp = CoreUtils::timeUs32();
    own.ellipseHeight = 800;
    state.location.store(own);
    for (int i = 1; i <= 6; ++i)
    {
        state.updateAdsbAltitudeDifference(i, 40 * i - 180, 0, 0, i);
    }
    const auto before = state.selectedPressureAltitude();
    state.updateAdsbAltitudeDifference(7, 65, 0, 0, 7);
    state.updateAdsbAltitudeDifference(6, -100, 0, 0, 5);
    const auto selected = state.selectedPressureAltitude();
    time_us_64_SET(start);
    REQUIRE_FALSE(before);
    REQUIRE(selected);
    REQUIRE(selected->method == Source::ADSBDerived);
    REQUIRE(selected->metres == 737.5f);
    for (const auto &candidate : state.loadPressureState().adsbOffsets)
    {
        REQUIRE(candidate);
        REQUIRE(candidate->icao != 1);
    }
}
