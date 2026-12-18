#include <catch2/catch_test_macros.hpp>
#include "testhelpers.h"
#include "mockconfig.h"
#include "semphr.h"
#include "ace/coreutils.hpp"
#include "ace/messagerouter.hpp"
#include "../../config/ace/config.hpp"
#include <catch2/catch_approx.hpp>

#define private public
#include "adsbdecoder.hpp"
#undef private

TEST_CASE("Mode S classifies the nominal payload and keeps parity overlays out of tracking")
{
    etl::message_bus<4> bus;
    MockConfig config{bus};
    GATAS::OwnshipState ownship;
    ADSBDecoder decoder{bus, config, ownship};
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(decoder.postConstruct() == GATAS::PostConstruct::OK);
    decoder.start();
    auto &pool = BaseModule::getGlobalPool();
    auto send = [&](const char *capture, uint8_t mask = 0, size_t length = 14)
    {
        auto *frame = static_cast<uint8_t *>(pool.alloc(14));
        auto *errors = static_cast<uint8_t *>(pool.alloc(14));
        REQUIRE(frame);
        REQUIRE(errors);
        CoreUtils::hexStrToByteArray(capture, frame);
        etl::fill_n(errors, 14, 0);
        errors[0] = mask;
        errors[13] = frame[0] < 128 ? 0xff : 0;
        bus.receive(GATAS::RadioRxManchesterMsg{
            pool, frame, errors, length, 0, 1'090'000'000, GATAS::ConspicuityProtocol::ADSB, -65});
    };

    // Recorded replies in adsb.txt. Short captures include arbitrary trailing chips.
    send("20001338dbd37bffffffffffffff");
    send("a00013198b51213820b4d5edd98d");
    send("5da82aa0f1c9e700000000000000");
    send("5d502cd1bed40b00000000000000");
    send("a8000fb18b51293820bcd5d0fe9c");
    auto &stats = decoder.modeS;
    REQUIRE(stats.shortFrames == 3);
    REQUIRE(stats.longFrames == 2);
    REQUIRE(stats.df[4] == 1);
    REQUIRE(stats.df[11] == 2);
    REQUIRE(stats.df[20] == 1);
    REQUIRE(stats.df[21] == 1);
    REQUIRE(stats.zeroParity11 == 1);
    REQUIRE(stats.unverified == 5);
    REQUIRE(stats.manchesterErrors == 0);

    send("a00013198b51213820b4d5edd98d", 0x80);
    send("20001338dbd37bffffffffffffff", 1);
    send("38001338dbd37bffffffffffffff");
    send("90502cd1589992ecbaf1a4140b65"); // DF18 stays diagnostic only
    send("8d502cd1589992ecbaf1a4140b65", 0, 7);
    REQUIRE(stats.manchesterErrors == 2);
    REQUIRE(stats.truncated == 1);
    REQUIRE(stats.unsupported == 1);
    REQUIRE(stats.df[18] == 1);
    REQUIRE(stats.df[20] == 1);
    REQUIRE(decoder.statistics.crcErrors == 0);
    REQUIRE(decoder.adsbDataCollector.size() == 0);

    send("8d502cd1589992ecbaf1a4140b64");
    send("8d502cd1589992ecbaf1a4140b65");
    send("ad502cd1589992ecbaf1a4140b65", 0x20);
    send("8d502cd1589992ecbaf1a4140b65", 0x80); // Already CRC-valid despite a flagged chip.
    REQUIRE(stats.invalid17 == 1);
    REQUIRE(stats.valid17 == 3);
    REQUIRE(stats.corrected17 == 1);
    REQUIRE(decoder.adsbDataCollector.size() == 1);
    // More captured frames from adsb.txt. These are selected settings,
    // never a measurement of pressure at the receiving antenna.
    send("a000131ac4600030aa00003db15d");
    REQUIRE(stats.commB.count == 1);
    REQUIRE(stats.commB.tenthsHpa == 10133);
    send("a000131ac4600010aa00003db15d"); // status unset
    send("a000131ac4600030aa02003db15d"); // reserved bit
    send("a000131ac4600030aa00003db15d", 1);
    REQUIRE(stats.commB.count == 1);
    send("8da82aa0ea3ab8674b5c08bb9580");
    REQUIRE(stats.targetState.tenthsHpa == 10136);
    send("8da82aa0ea3ab8674b5c08bb9581"); // bad CRC
    REQUIRE(stats.targetState.count == 1);
    etl::string<1024> monitor;
    etl::string_stream output(monitor);
    decoder.getData(output, "");
    REQUIRE(monitor.find("Nearby ") == monitor.npos);
    etl::string<1024> json;
    etl::string_stream stream(json);
    decoder.getData(stream, "/api/ADSBDecoder/modes.json");
    REQUIRE(json.find("5da82aa0f1c9e7") != json.npos);
    REQUIRE(json.find("8da82aa0ea3ab8674b5c08bb9580") != json.npos);

    time_us_64_SET(20'000'000);
    GATAS::OwnshipPositionInfo location{};
    location.timestamp = CoreUtils::timeUs32();
    ownship.location.store(location);
    // Two independent recorded TC29 reports at 992.0 hPa. Inject just the
    // proximity decisions here; reception alone does not establish locality.
    send("8d406445ea04078cf33c080bfebb");
    send("8d48415eea05f78d013c0864e103");
    REQUIRE_FALSE(ownship.pressureCalls);
    decoder.updateNearby(0x406445, 100, 0, etl::nullopt, false);
    decoder.updateNearby(0x48415e, 200, 0, etl::nullopt, false);
    send("8d406445ea04078cf33c080bfebb");
    send("8d406445ea04078cf33c080bfebb");
    REQUIRE_FALSE(ownship.pressureCalls);
    send("8d48415eea05f78d013c0864e103");
    REQUIRE(ownship.pressureCalls);
    REQUIRE(ownship.lastPressure == 992.f);
    REQUIRE(ownship.lastSource == GATAS::PressureSource::CalculatedInternal);
    monitor.clear();
    decoder.getData(output, "");
    REQUIRE(monitor.find("Nearby 406445\":\"QNH 992.0 hPa, offset no") != monitor.npos);
    REQUIRE(monitor.find("Nearby 48415E\":\"QNH 992.0 hPa, offset no") != monitor.npos);
    REQUIRE(monitor.find("Local QNH estimate") == monitor.npos);
    xSemaphoreTakeValue = pdFALSE;
    monitor.clear();
    decoder.getData(output, "");
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(xSemaphoreTakeWait == 0);
    REQUIRE(monitor.find("Nearby ") == monitor.npos);
    REQUIRE(monitor.back() == '}');
    REQUIRE_FALSE(ownship.offsetCalls);
    time_us_64_SET(60'000'000);
    monitor.clear();
    decoder.getData(output, "");
    REQUIRE(monitor.find("QNH 992.0 hPa") != monitor.npos);
}

TEST_CASE("A different local setting does not veto an agreeing pair")
{
    etl::message_bus<4> bus;
    MockConfig config{bus};
    GATAS::OwnshipState state;
    ADSBDecoder decoder{bus, config, state};
    time_us_64_SET(1'000'000);
    GATAS::OwnshipPositionInfo fix{};
    fix.timestamp = CoreUtils::timeUs32();
    state.location.store(fix);
    for (unsigned i = 1; i <= 3; ++i)
    {
        decoder.updateNearby(i, 100, 0, etl::nullopt, false);
    }
    decoder.updateSetting(1, 9920);
    decoder.updateSetting(2, 9928);
    REQUIRE_FALSE(state.pressureCalls);
    decoder.updateSetting(3, 9920);
    REQUIRE(state.pressureCalls == 1);
    time_us_64_SET(0);
}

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
    REQUIRE_FALSE(state.offsetCalls);
    GATAS::OwnshipPositionInfo fix{};
    fix.timestamp = CoreUtils::timeUs32();
    fix.ellipseHeight = 1000;
    state.location.store(fix);
    send(a, 1);
    send("20001338dbd37affffffffffffff");
    REQUIRE_FALSE(state.offsetCalls);
    send(a);
    REQUIRE(state.offsetCalls == 1);
    CHECK(Catch::Approx(30000 * FT_TO_M - 1000) == state.lastOffset);
    send("8da82aa0ea3ab8674b5c08bb9580");
    REQUIRE(state.pressureCalls == 1);
    CHECK(Catch::Approx(1013.6f) == state.lastPressure);
    decoder.updateNearby(1, 100, 0, 10, true);
    bus.receive(GATAS::SelectAircraftRequestMsg{0x502cd1});
    for (const auto &entry : decoder.nearby)
    {
        REQUIRE_FALSE(entry.icao);
    }
    state.offsetCalls = 0;
    send(a);
    send(b, 0, GATAS::TrafficIngress::Dump1090);
    send(b, 0x80);
    send("ad502cd1589992ecbaf1a4140b65", 0x20);
    REQUIRE_FALSE(state.offsetCalls);
    send(b);
    REQUIRE(state.offsetCalls == 1);
    send(commB);
    REQUIRE(state.offsetCalls == 2);
    CHECK(Catch::Approx(29625 * FT_TO_M - 1000) == state.lastOffset);
    REQUIRE(0 == decoder.adsbDataCollector.size());
    now += 6'000'000;
    send(b);
    REQUIRE(state.offsetCalls == 2);
    send("8d502cd19908c532903c9cced691");
    REQUIRE(state.offsetCalls == 3);
    REQUIRE(state.lastSource == GATAS::PressureSource::ADSBDerived);
    REQUIRE(config.setData("[config]\naircraftId=A\n", "/api/Config/config.ini"));
    REQUIRE(decoder.ownIcao == 0xa82aa0);
    REQUIRE(config.setData("[aircraft.A]\naddress=5254353\naddressType=FLARM\n", "/api/Config/aircraft.A.ini"));
    REQUIRE_FALSE(decoder.ownIcao);
    time_us_64_SET(0);
}
