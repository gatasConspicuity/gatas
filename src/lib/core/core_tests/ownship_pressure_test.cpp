#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "binarymessages.hpp"
#include "coreutils.hpp"
#include "pico/time.h"

namespace
{
    void setOwnshipHeight(GATAS::OwnshipState &state)
    {
        GATAS::OwnshipPositionInfo position{};
        position.timestamp = CoreUtils::timeUs32();
        position.ellipseHeight = 0;
        state.location.store(position);
    }

}

TEST_CASE("Ownship upload uses the retained sensor offset and never uploads the calculated fallback", "[binarymessages][pressure]")
{
    CoreUtils::init();
    time_us_Value = 1'000'000;
    GATAS::OwnshipState state;
    state.init(CoreUtils::sharedSpinLock());
    setOwnshipHeight(state);
    state.updateBarometricPressure(1013.25f, GATAS::PressureSource::SensorInternal);
    GATAS::OwnshipPositionInfo ownship{};
    constexpr auto size = BinaryMessages::serializeOwnshipPositionSizeV3().items(1);
    uint8_t raw[size] = {};
    etl::bit_stream_writer fresh(raw, size, etl::endian::big);
    BinaryMessages::serializeOwnshipPositionV3(fresh, ownship, state.getPressureAltitude(true));
    REQUIRE(raw[26] == 0);
    REQUIRE(raw[27] == 0);

    state.updateBarometricPressure(900.0f, GATAS::PressureSource::CalculatedExternal);
    REQUIRE(state.bestPressureOffset()->source == GATAS::PressureSource::SensorInternal);
    etl::bit_stream_writer expired(raw, size, etl::endian::big);
    BinaryMessages::serializeOwnshipPositionV3(expired, ownship, state.getPressureAltitude(true));
    REQUIRE(raw[26] == 0);
    REQUIRE(raw[27] == 0);
}

TEST_CASE("Ownship pressure V1 matches server bytes and ignores QNH", "[binarymessages][pressure]")
{
    REQUIRE(BinaryMessages::DataType::OWNSHIP_PRESSURE_V1 == 11);
    struct Case { uint8_t raw[6]; float hpa; };
    // Literal decoded fixtures from gatasServer protocol/tests/cobs_messages.rs.
    const Case cases[] = {
        {{11, 0x27, 0x95, 0x27, 0x95, 1}, 1013.3f},
        {{11, 0x23, 0x28, 0x28, 0x3C, 1}, 900.0f},
        {{11, 0, 1, 255, 255, 1}, 0.1f},
        {{11, 255, 254, 255, 255, 1}, 6553.4f},
        {{11, 255, 255, 255, 255, 1}, GATAS::INVALID_PRESSSURE_HPA},
        {{11, 255, 255, 0x27, 0x10, 1}, GATAS::INVALID_PRESSSURE_HPA},
        {{11, 0x23, 0x29, 255, 255, 1}, 900.1f},
        // Zero pressure is invalid even if a malformed sender omits the sentinel.
        {{11, 0, 0, 0x27, 0x10, 1}, GATAS::INVALID_PRESSSURE_HPA},
        // The same pressure remains usable with missing or zero QNH.
        {{11, 0x27, 0x95, 255, 255, 1}, 1013.3f},
        {{11, 0x27, 0x95, 0, 0, 1}, 1013.3f},
    };
    for (const auto &test : cases)
    {
        etl::bit_stream_reader reader(test.raw, sizeof(test.raw), etl::endian::big);
        const auto result = BinaryMessages::deserializeOwnshipPressureV1(reader);
        REQUIRE(result.has_value());
        REQUIRE(result->pressurehPa == Catch::Approx(test.hpa));
        REQUIRE(result->source == GATAS::PressureSource::CalculatedExternal);
    }
}

TEST_CASE("Ownship pressure V1 requires exactly six bytes and known sources", "[binarymessages][pressure]")
{
    uint8_t raw[] = {11, 0x23, 0x28, 0x27, 0x95, 1, 0, 0};
    for (size_t size = 0; size <= sizeof(raw); ++size)
    {
        if (size == 6)
        {
            continue;
        }
        etl::bit_stream_reader reader(raw, size, etl::endian::big);
        REQUIRE_FALSE(BinaryMessages::deserializeOwnshipPressureV1(reader));
    }
    raw[0] = 1;
    etl::bit_stream_reader wrongType(raw, 6, etl::endian::big);
    REQUIRE_FALSE(BinaryMessages::deserializeOwnshipPressureV1(wrongType));
    raw[0] = 11;
    using Source = GATAS::PressureSource;
    const Source sources[] = {Source::Unavailable, Source::CalculatedExternal, Source::SensorExternal};
    for (uint8_t source = 0; source < 3; ++source)
    {
        raw[5] = source;
        etl::bit_stream_reader reader(raw, 6, etl::endian::big);
        const auto result = BinaryMessages::deserializeOwnshipPressureV1(reader);
        REQUIRE(result.has_value());
        REQUIRE(result->source == sources[source]);
    }
    for (const uint8_t source : {3, 4, 5, 255})
    {
        raw[5] = source;
        etl::bit_stream_reader reader(raw, 6, etl::endian::big);
        REQUIRE_FALSE(BinaryMessages::deserializeOwnshipPressureV1(reader));
    }
    const uint8_t legacy[] = {11, 0, 1, 0x8B, 0xCD, 0x27, 0x95, 1};
    etl::bit_stream_reader oldReader(legacy, sizeof(legacy), etl::endian::big);
    REQUIRE_FALSE(BinaryMessages::deserializeOwnshipPressureV1(oldReader));
}
