#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "binarymessages.hpp"
#include "coreutils.hpp"
#include "mockconfig.h"
#include "../ace/cobsstreamhandler.hpp"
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

    class PressureReceiver : public etl::message_router<PressureReceiver, GATAS::BarometricPressureMsg, GATAS::IngressAircraftPositionsMsg>
    {
        const GATAS::OwnshipState &ownshipState;
    public:
        explicit PressureReceiver(const GATAS::OwnshipState &state) : ownshipState(state) {}
        etl::vector<etl::optional<GATAS::PressureOffsetEstimate>, 8> samples;
        size_t trafficBatches = 0;
        void on_receive(const GATAS::BarometricPressureMsg &)
        {
            samples.push_back(ownshipState.bestPressureOffset());
        }
        void on_receive(const GATAS::IngressAircraftPositionsMsg &)
        {
            ++trafficBatches;
        }
        void on_receive_unknown(const etl::imessage &) {}
    };
}

TEST_CASE("COBS pressure updates source state before notifying and recovers after bad frames", "[binarymessages][pressure]")
{
    CoreUtils::init();
    time_us_Value = 12'345'678;
    GATAS::OwnshipState state;
    state.init(CoreUtils::sharedSpinLock());
    setOwnshipHeight(state);
    etl::message_bus<2> bus;
    MockConfig config{bus};
    PressureReceiver receiver{state};
    bus.subscribe(receiver);
    CobsStreamHandler handler{bus, state};

    // COBS encoding of [11, 0x27, 0x95, 0x27, 0x95, 1], split mid-frame.
    uint8_t first[] = {7, 11, 0x27};
    handler.handle(0.0f, 0.0f, first);
    REQUIRE(receiver.samples.empty());
    uint8_t rest[] = {0x95, 0x27, 0x95, 1, 0,
                      7, 11, 255, 255, 255, 255, 1, 0};
    handler.handle(0.0f, 0.0f, rest);
    REQUIRE(receiver.samples.size() == 2);
    REQUIRE(receiver.samples[0]);
    REQUIRE(receiver.samples[0]->source == GATAS::PressureSource::CalculatedExternal);
    REQUIRE(receiver.samples[0]->metres == Catch::Approx(-0.416f).margin(0.1f));
    REQUIRE_FALSE(receiver.samples[1]);
    REQUIRE_FALSE(state.getPressureAltitude());

    // Invalid COBS and superseded eight-byte payload, then a valid pressure frame.
    uint8_t recovery[] = {8, 11, 1, 0, 2, 11, 7, 1, 0x8B, 0xCD, 0x27, 0x95, 1, 0,
                          7, 11, 0x27, 0x95, 0x27, 0x95, 1, 0};
    handler.handle(0.0f, 0.0f, recovery);
    REQUIRE(receiver.samples.size() == 3);
    REQUIRE(receiver.samples.back());
    REQUIRE(receiver.samples.back()->metres == Catch::Approx(-0.416f).margin(0.1f));
    uint8_t unknownSource[] = {7, 11, 0x27, 0x95, 0x27, 0x95, 255, 0};
    handler.handle(0.0f, 0.0f, unknownSource);
    REQUIRE(receiver.samples.size() == 3);
    time_us_Value += 3'600'000'000ULL;
    setOwnshipHeight(state);
    REQUIRE(state.getPressureAltitude());
    ++time_us_Value;
    REQUIRE_FALSE(state.getPressureAltitude());
    REQUIRE(receiver.trafficBatches == 0);
    bus.unsubscribe(receiver);
}

TEST_CASE("COBS partial frames cannot cross transports", "[binarymessages][pressure]")
{
    CoreUtils::init();
    time_us_Value = 1'000'000;
    GATAS::OwnshipState state;
    state.init(CoreUtils::sharedSpinLock());
    setOwnshipHeight(state);
    etl::message_bus<2> bus;
    PressureReceiver receiver{state};
    bus.subscribe(receiver);
    CobsStreamHandler handler{bus, state};
    using Transport = GATAS::GatasConnectTransport;

    uint8_t first[] = {7, 11, 0x27};
    uint8_t rest[] = {0x95, 0x27, 0x95, 1, 0};
    handler.handle(0.0f, 0.0f, first, Transport::UDP);
    handler.handle(0.0f, 0.0f, rest, Transport::Bluetooth);
    REQUIRE(receiver.samples.empty());

    uint8_t complete[] = {7, 11, 0x27, 0x95, 0x27, 0x95, 1, 0};
    handler.handle(0.0f, 0.0f, complete, Transport::Bluetooth);
    REQUIRE(receiver.samples.size() == 1);
    REQUIRE(receiver.samples.back()->metres == Catch::Approx(-0.416f).margin(0.1f));

    uint8_t nextFirst[] = {7, 11, 0x27};
    uint8_t nextRest[] = {0x95, 0x27, 0x95, 1, 0};
    handler.handle(0.0f, 0.0f, nextFirst, Transport::Bluetooth);
    handler.handle(0.0f, 0.0f, nextRest, Transport::UDP);
    REQUIRE(receiver.samples.size() == 1);

    uint8_t recovered[] = {7, 11, 0x27, 0x95, 0x27, 0x95, 1, 0};
    handler.handle(0.0f, 0.0f, recovered, Transport::UDP);
    REQUIRE(receiver.samples.size() == 2);
}

TEST_CASE("External COBS pressure cannot overwrite fresh internal pressure", "[binarymessages][pressure]")
{
    CoreUtils::init();
    time_us_Value = 12'345'678;
    GATAS::OwnshipState state;
    state.init(CoreUtils::sharedSpinLock());
    setOwnshipHeight(state);
    state.updateBarometricPressure(898.7628f, GATAS::PressureSource::SensorInternal);
    etl::message_bus<2> bus;
    MockConfig config{bus};
    CobsStreamHandler handler{bus, state};
    // External measured pressure uses the same method key as the BMP280.
    uint8_t measured[] = {7, 11, 0x27, 0x95, 0x27, 0x95, 2, 0};
    handler.handle(0.0f, 0.0f, measured);
    uint8_t calculated[] = {7, 11, 0x27, 0x95, 0x27, 0x95, 1, 0};
    handler.handle(0.0f, 0.0f, calculated);
    REQUIRE(GATAS::PressureSource::SensorInternal == state.bestPressureOffset(true)->source);
    REQUIRE(state.getPressureAltitude().value() == Catch::Approx(1000.0f).margin(0.5f));
    time_us_Value += 3'601'000'000ULL;
    setOwnshipHeight(state);
    // A new COBS update may take over when the internal reading has expired.
    uint8_t next[] = {7, 11, 0x27, 0x95, 0x27, 0x95, 1, 0};
    handler.handle(0.0f, 0.0f, next);
    REQUIRE(GATAS::PressureSource::CalculatedExternal == state.bestPressureOffset()->source);
    REQUIRE(state.getPressureAltitude().value() == Catch::Approx(-0.416f).margin(0.1f));
}

TEST_CASE("COBS phone invalidation immediately falls back to the cached server estimate", "[binarymessages][pressure]")
{
    CoreUtils::init();
    time_us_Value = 1'000'000;
    GATAS::OwnshipState state;
    state.init(CoreUtils::sharedSpinLock());
    setOwnshipHeight(state);
    etl::message_bus<2> bus;
    CobsStreamHandler handler{bus, state};

    // Phone: 1013.3 hPa measured; server: 900.0 hPa calculated.
    uint8_t phone[] = {7, 11, 0x27, 0x95, 255, 255, 2, 0};
    uint8_t server[] = {7, 11, 0x23, 0x28, 255, 255, 1, 0};
    handler.handle(0.0f, 0.0f, phone);
    handler.handle(0.0f, 0.0f, server);
    REQUIRE(state.getPressureAltitude().value() == Catch::Approx(-0.416f).margin(0.1f));

    uint8_t phoneUnavailable[] = {7, 11, 255, 255, 255, 255, 2, 0};
    handler.handle(0.0f, 0.0f, phoneUnavailable);
    REQUIRE(state.getPressureAltitude().value() == Catch::Approx(988.5f).margin(1.0f));
}
