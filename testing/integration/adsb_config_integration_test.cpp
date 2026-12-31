#include <catch2/catch_test_macros.hpp>
#include "testhelpers.h"
#include "mockconfig.h"
#include "semphr.h"
#include "ace/coreutils.hpp"
#include "ace/messagerouter.hpp"
#include "config/ace/config.hpp"
#include <catch2/catch_approx.hpp>

#define private public
#include "adsbdecoder.hpp"
#undef private

TEST_CASE("Own transponder follows live aircraft selection and INI changes", "[ownship]")
{
    static constexpr uint8_t defaults[] = R"ini([General]
signature=250801
[config]
aircraftId=A
[aircraft.A]
address=11020960
addressType=ICAO
[aircraft.B]
address=5254353
addressType=ICAO
)ini";
    CoreUtils::init();
    xSemaphoreTakeValue = pdTRUE;
    GATAS::ThreadSafeBus<8> bus;
    uint8_t ram[4096]{}, flash[4096]{}, binary[4096]{};
    InMemoryStore ramStore{4096, ram}, flashStore{4096, flash}, binaryStore{4096, binary};
    Config config{bus, ramStore, flashStore, binaryStore, defaults};
    REQUIRE(GATAS::PostConstruct::OK == config.postConstruct());
    config.start();
    GATAS::OwnshipState state;
    state.init(CoreUtils::sharedSpinLock());
    ADSBDecoder decoder{bus, config, state};
    REQUIRE(GATAS::PostConstruct::OK == decoder.postConstruct());
    decoder.start();

    struct PressureObserver : etl::message_router<PressureObserver, GATAS::BarometricPressureMsg>
    {
        const GATAS::OwnshipState &state;
        etl::optional<GATAS::PressureOffsetEstimate> observed;
        unsigned notifications = 0;
        explicit PressureObserver(const GATAS::OwnshipState &ownship) : state(ownship) {}
        void on_receive(const GATAS::BarometricPressureMsg &)
        {
            observed = state.bestPressureOffset();
            ++notifications;
        }
        void on_receive_unknown(const etl::imessage &) {}
    } observer{state};
    bus.subscribe(observer);

    auto &pool = BaseModule::getGlobalPool();
    uint64_t now = 1'000'000;
    const auto send = [&](const char *capture, uint8_t mask = 0,
                          GATAS::TrafficIngress ingress = GATAS::TrafficIngress::Transceiver)
    {
        now += 250'000;
        time_us_64_SET(now);
        auto *frame = static_cast<uint8_t *>(pool.alloc(14));
        auto *errors = static_cast<uint8_t *>(pool.alloc(14));
        REQUIRE(frame);
        REQUIRE(errors);
        CoreUtils::hexStrToByteArray(capture, frame);
        etl::fill_n(errors, 14, 0);
        errors[0] = mask;
        errors[13] = frame[0] < 128 ? 0xff : 0;
        bus.receive(GATAS::RadioRxManchesterMsg{pool, frame, errors, 14, 0, 1'090'000'000,
                    GATAS::ConspicuityProtocol::ADSB, -65, ingress});
    };
    // adsb.txt: DF4 with AP A82AA0 and DF17/DF20 for 502CD1.
    constexpr auto a = "20001338dbd37bffffffffffffff";
    constexpr auto b = "8d502cd1589992ecbaf1a4140b65";
    constexpr auto commB = "a00013198b51213820b4d5edd98d";
    send(a);
    REQUIRE_FALSE(state.bestPressureOffset());
    GATAS::OwnshipPositionInfo fix{};
    fix.timestamp = CoreUtils::timeUs32();
    fix.ellipseHeight = 1000;
    state.location.store(fix);
    send(a, 1);
    send("20001338dbd37affffffffffffff");
    REQUIRE_FALSE(state.bestPressureOffset());
    send(a);
    REQUIRE(state.bestPressureOffset());
    CHECK(GATAS::PressureSource::ADSBOwnship == state.bestPressureOffset()->source);
    CHECK(Catch::Approx(30000 * FT_TO_M - 1000) == state.bestPressureOffset()->metres);
    CHECK(1 == observer.notifications);
    REQUIRE(observer.observed);
    CHECK(GATAS::PressureSource::ADSBOwnship == observer.observed->source);
    const auto firstObservation = state.bestPressureOffset()->observedMs;
    send("8da82aa0ea3ab8674b5c08bb9580");
    CHECK(firstObservation == state.bestPressureOffset()->observedMs);
    bus.receive(GATAS::SelectAircraftRequestMsg{0x502cd1});
    send(a);
    send(b, 0, GATAS::TrafficIngress::Dump1090);
    send(b, 1); // CRC-valid, with a flagged Manchester bit.
    send("8c502cd1589992ecbaf1a4140b65", 1); // Repaired DF17.
    send("8d502cd19908c532903c9cced691");
    CHECK(firstObservation == state.bestPressureOffset()->observedMs);
    send(b);
    REQUIRE(state.bestPressureOffset());
    CHECK(GATAS::PressureSource::ADSBOwnship == state.bestPressureOffset()->source);
    CHECK(Catch::Approx(29625 * FT_TO_M - 1000) == state.bestPressureOffset()->metres);
    CHECK(firstObservation < state.bestPressureOffset()->observedMs);
    CHECK(2 == observer.notifications);
    CHECK(0 == decoder.adsbDataCollector.size());
    now += 31'000'000;
    send(commB);
    CHECK_FALSE(state.bestPressureOffset()); // No recent fix for a new direct offset.
    fix.timestamp = CoreUtils::timeUs32();
    state.location.store(fix);
    send(commB);
    REQUIRE(state.bestPressureOffset());
    CHECK(GATAS::PressureSource::ADSBOwnship == state.bestPressureOffset()->source);
    CHECK(Catch::Approx(29625 * FT_TO_M - 1000) == state.bestPressureOffset()->metres);
    REQUIRE(0 == decoder.adsbDataCollector.size());
    CHECK(3 == observer.notifications);
    bus.unsubscribe(observer);
    REQUIRE(config.setData("[config]\naircraftId=A\n", "/api/Config/config.ini"));
    REQUIRE(decoder.ownIcao == 0xa82aa0);
    REQUIRE(config.setData("[aircraft.A]\naddress=5254353\naddressType=FLARM\n", "/api/Config/aircraft.A.ini"));
    REQUIRE_FALSE(decoder.ownIcao);
    time_us_64_SET(0);
}
