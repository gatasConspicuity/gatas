#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "ace/ownshipstate.hpp"
#include "ace/coreutils.hpp"

using Source = GATAS::PressureSource;

namespace
{
    void setOwnshipHeight(GATAS::OwnshipState &state, int32_t metres)
    {
        GATAS::OwnshipPositionInfo position{};
        position.timestamp = CoreUtils::timeUs32();
        position.ellipseHeight = metres;
        state.location.store(position);
    }
}

TEST_CASE("Barometric pressure is stored as an offset from WGS84 height", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    time_us_64_SET(1'000'000);
    setOwnshipHeight(state, 500);

    state.updateBarometricPressure(898.7628f, Source::SensorInternal);

    const auto offset = state.bestPressureOffset();
    REQUIRE(offset);
    REQUIRE(Source::SensorInternal == offset->source);
    REQUIRE(500.0f == Catch::Approx(offset->metres).margin(0.5f));
    REQUIRE(1000.0f == Catch::Approx(state.getPressureAltitude().value()).margin(0.5f));
    time_us_64_SET(0);
}

TEST_CASE("Ownship and nearby ADS-B offsets expire independently", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    constexpr uint64_t start = 1'000'000;
    time_us_64_SET(start);
    state.setPressureOffset(25.0f, Source::CalculatedExternal);
    state.setPressureOffset(10.0f, Source::ADSBDerived);
    state.setPressureOffset(5.0f, Source::ADSBOwnship);
    state.setPressureOffset(15.0f, Source::SensorExternal);

    REQUIRE(Source::ADSBOwnship == state.bestPressureOffset()->source);
    time_us_64_SET(start + 30'000'000);
    REQUIRE(Source::ADSBOwnship == state.bestPressureOffset()->source);
    time_us_64_SET(start + 30'000'001);
    REQUIRE(Source::SensorExternal == state.bestPressureOffset()->source);
    state.updateBarometricPressure(GATAS::INVALID_PRESSSURE_HPA, Source::SensorExternal);
    REQUIRE(Source::ADSBDerived == state.bestPressureOffset()->source);
    time_us_64_SET(start + 1'800'000'000);
    REQUIRE(Source::ADSBDerived == state.bestPressureOffset()->source);
    time_us_64_SET(start + 1'800'000'001);
    REQUIRE(Source::CalculatedExternal == state.bestPressureOffset()->source);
    time_us_64_SET(start + 3'600'000'001);
    REQUIRE_FALSE(state.bestPressureOffset());
    time_us_64_SET(0);
}
