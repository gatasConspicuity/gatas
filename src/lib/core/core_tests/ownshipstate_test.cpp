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

    state.setBarometricPressure({898.7628f, Source::SensorInternal});

    const auto offset = state.bestPressureOffset();
    REQUIRE(offset);
    REQUIRE(Source::SensorInternal == offset->source);
    REQUIRE(500.0f == Catch::Approx(offset->metres).margin(0.5f));
    REQUIRE(1000.0f == Catch::Approx(CoreUtils::calculatePressureAltitude(state).value()).margin(0.5f));
    time_us_64_SET(0);
}

TEST_CASE("Pressure offset priority and one-hour retention", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    const auto start = time_us_64();
    state.setPressureOffset(25.0f, Source::CalculatedExternal, start);
    state.setPressureOffset(10.0f, Source::ADSBDerived, start);
    state.setPressureOffset(5.0f, Source::SensorInternal, start);

    REQUIRE(5.0f == state.bestPressureOffset()->metres);
    time_us_64_SET(start + 3599ULL * 1'000'000);
    REQUIRE(5.0f == state.bestPressureOffset()->metres);
    time_us_64_SET(start + 3601ULL * 1'000'000);
    REQUIRE_FALSE(state.bestPressureOffset());
    time_us_64_SET(start);
}

TEST_CASE("Estimated QNH comes from the chosen offset and current height", "[ownshipstate]")
{
    GATAS::OwnshipState state;
    state.init(spin_lock_instance(0));
    time_us_64_SET(1'000'000);
    setOwnshipHeight(state, 500);
    state.setPressureOffset(0.0f, Source::SensorInternal);

    REQUIRE(1013.25f == Catch::Approx(CoreUtils::estimatedQnhHpa(state).value()).margin(0.01f));
    time_us_64_SET(0);
}
