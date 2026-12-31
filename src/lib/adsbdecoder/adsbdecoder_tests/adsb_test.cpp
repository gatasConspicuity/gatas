
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cmath>
#include <fstream>
#include <filesystem>
#include <cstdio>
#include "testhelpers.h"
#include "mockconfig.h"
#include "semphr.h"
#include "ace/coreutils.hpp"
#include "errorCorrect.hpp"

TEST_CASE("Manchester correction bounds damaged frames without rejecting valid flagged frames")
{
    const uint8_t original[]{0x8d, 0x40, 0x62, 0x1d, 0x58, 0xc3, 0x82, 0xd6, 0x90, 0xc8, 0xac, 0x28, 0x63, 0xa7};
    uint8_t frame[14];
    uint8_t errors[14]{};
    std::memcpy(frame, original, sizeof(frame));
    SECTION("four flagged corrupt bits are repaired")
    {
        errors[5] = 0x0f;
        frame[5] ^= errors[5];
        REQUIRE(4 == ADSB::Correct(frame, errors));
        REQUIRE(0 == std::memcmp(frame, original, sizeof(frame)));
    }
    SECTION("five flagged bits reject a damaged frame without modifying it")
    {
        errors[5] = 0x1f;
        frame[5] ^= errors[5];
        uint8_t damaged[14];
        std::memcpy(damaged, frame, sizeof(frame));
        REQUIRE(-1 == ADSB::Correct(frame, errors));
        REQUIRE(0 == std::memcmp(frame, damaged, sizeof(frame)));
    }
    SECTION("valid frames still pass with more than four error flags")
    {
        errors[5] = 0xff;
        REQUIRE(0 == ADSB::Correct(frame, errors));
        REQUIRE(0 == std::memcmp(frame, original, sizeof(frame)));
    }
}

#define private public

#include "adsbdecoder.hpp"

TEST_CASE("Mode S CRC matches every single-bit syndrome and ignores received parity")
{
    for (int bits : {56, 112})
    {
        for (int bit = 0; bit < bits; ++bit)
        {
            uint8_t frame[14]{};
            frame[bit / 8] = 0x80u >> (bit % 8);
            REQUIRE(mode_s_checksum_table[112 - bits + bit] == mode_s_checksum(frame, bits));
        }
    }
}

TEST_CASE("Phase one verifies CRC by default and accepts a previously verified frame")
{
    mode_s_t state{};
    mode_s_msg message{};
    uint8_t frame[]{0x8d, 0x40, 0x62, 0x1d, 0x58, 0xc3, 0x82, 0xd6, 0x90, 0xc8, 0xac, 0x28, 0x63, 0xa7};
    mode_s_decode_phase1(&state, &message, frame);
    REQUIRE(message.crcok);
    mode_s_decode_phase1(&state, &message, frame, false);
    REQUIRE(message.crcok);
    REQUIRE(0x40621du == message.aa);
    REQUIRE(0x2863a7u == message.crc);
    REQUIRE(-1 == message.errorbit);
    frame[13] ^= 1;
    mode_s_decode_phase1(&state, &message, frame);
    REQUIRE_FALSE(message.crcok);
}

TEST_CASE("Only DF5 and DF21 decode the identity field")
{
    mode_s_t state{};
    for (int df : {4, 5, 17, 20, 21})
    {
        mode_s_msg message{};
        message.msgtype = df;
        message.msg[2] = 0x1f;
        message.msg[3] = 0xbf;
        mode_s_decode_phase2(&state, &message);
        const int expected = (df == 5 || df == 21) ? 7777 : 0;
        REQUIRE(expected == message.identity);
    }
}

class Test : public etl::message_router<Test, GATAS::IngressAircraftPositionMsg>
{

public:
    GATAS::AircraftPositionInfo position;
    etl::imessage_bus &bus;
    bool received = false;
    int16_t rssiDbm = INT16_MIN;
    Test(etl::imessage_bus &bus_) : bus(bus_)
    {
        bus.subscribe(*this);
    }
    ~Test()
    {
        bus.unsubscribe(*this);
    }

    void on_receive(const GATAS::IngressAircraftPositionMsg &msg)
    {
//        printf("AircraftPosition Received\n");
        received = true;
        position = msg.position;
        rssiDbm = msg.rssidBm;
    }
    void on_receive_unknown(const etl::imessage &msg)
    {
        (void)msg;
    }
};

etl::message_bus<4> bus;
MockConfig mockConfig{bus};
GATAS::OwnshipState ownshipState;

static void sendFrame(etl::imessage_bus &bus, const uint8_t *frame, GATAS::TrafficIngress ingress,
                      GATAS::ConspicuityProtocol protocol = GATAS::ConspicuityProtocol::ADSB)
{
    constexpr auto length = GATAS::MAX_MODE_S_MESSAGE_LENGTH;
    auto &pool = BaseModule::getGlobalPool();
    auto *copy = static_cast<uint8_t *>(pool.alloc(length));
    REQUIRE(copy != nullptr);
    auto *error = static_cast<uint8_t *>(pool.alloc(length));
    REQUIRE(error != nullptr);
    etl::copy_n(frame, length, copy);
    etl::fill_n(error, length, 0);
    bus.receive(GATAS::RadioRxManchesterMsg{
        pool,
        copy,
        error,
        length,
        0,
        1'090'000'000,
        protocol,
        INT8_MIN,
        ingress});
}

static void sendDump1090Frame(etl::imessage_bus &bus, const uint8_t *frame)
{
    sendFrame(bus, frame, GATAS::TrafficIngress::Dump1090);
}

TEST_CASE("ADSBDecoder loads and refreshes the configured altitude filters")
{
    etl::message_bus<4> bus;
    struct FilterConfig : MockConfig
    {
        using MockConfig::MockConfig;
        int above = 1'200;
        int below = 800;
        mutable unsigned reads = 0;

        int32_t valueByPath(int32_t fallback, etl::string_view section, etl::string_view key) const override
        {
            if (section == ADSBDecoder::NAME && key == "filterAbove")
            {
                ++reads;
                return above;
            }
            if (section == ADSBDecoder::NAME && key == "filterBelow")
            {
                ++reads;
                return below;
            }
            return fallback;
        }
    } config{bus};
    GATAS::OwnshipState state;
    ADSBDecoder decoder{bus, config, state};
    REQUIRE(2 == config.reads);
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(GATAS::PostConstruct::OK == decoder.postConstruct());
    decoder.start();

    GATAS::OwnshipPositionInfo fix{};
    fix.ellipseHeight = 1'000;
    CHECK_FALSE(decoder.outOfAltitudeRange(fix, 2'200));
    CHECK(decoder.outOfAltitudeRange(fix, 2'201));
    CHECK_FALSE(decoder.outOfAltitudeRange(fix, 85));
    CHECK(decoder.outOfAltitudeRange(fix, 84));

    config.above = 2'000;
    config.below = 400;
    bus.receive(GATAS::ConfigUpdatedMsg{config, ADSBDecoder::NAME});
    REQUIRE(4 == config.reads);
    CHECK_FALSE(decoder.outOfAltitudeRange(fix, 3'000));
    CHECK(decoder.outOfAltitudeRange(fix, 3'001));
    CHECK_FALSE(decoder.outOfAltitudeRange(fix, 85));
    CHECK(decoder.outOfAltitudeRange(fix, 84));
}

TEST_CASE("Ownship DF17 uses only clean local barometric altitude with a fresh fix", "[ownship]")
{
    etl::message_bus<4> localBus;
    MockConfig config{localBus};
    config.ownIcao = 0x502cd1;
    GATAS::OwnshipState state;
    state.init(CoreUtils::sharedSpinLock());
    ADSBDecoder decoder{localBus, config, state};
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(GATAS::PostConstruct::OK == decoder.postConstruct());
    decoder.start();
    Test observer{localBus};
    const auto before = time_us_64();
    time_us_64_SET(10'000'000);
    uint8_t frame[14];
    CoreUtils::hexStrToByteArray("8d502cd1589992ecbaf1a4140b65", frame);
    sendFrame(localBus, frame, GATAS::TrafficIngress::Transceiver);
    REQUIRE_FALSE(state.bestPressureOffset());

    GATAS::OwnshipPositionInfo fix{};
    fix.timestamp = CoreUtils::timeUs32();
    fix.ellipseHeight = 1000;
    state.location.store(fix);
    sendDump1090Frame(localBus, frame);
    CHECK_FALSE(state.bestPressureOffset());

    frame[13] ^= 1;
    sendFrame(localBus, frame, GATAS::TrafficIngress::Transceiver);
    CHECK_FALSE(state.bestPressureOffset());
    frame[13] ^= 1;

    // Generate CRC-valid variants with GNSS height and unavailable barometric altitude.
    for (const bool gnss : {true, false})
    {
        uint8_t variant[sizeof(frame)];
        std::memcpy(variant, frame, sizeof(variant));
        if (gnss)
        {
            variant[4] = 20 << 3;
        }
        else
        {
            variant[5] = 0;
            variant[6] &= 0x0f;
        }
        const auto crc = mode_s_checksum(variant, 112);
        variant[11] = crc >> 16;
        variant[12] = crc >> 8;
        variant[13] = crc;
        sendFrame(localBus, variant, GATAS::TrafficIngress::Transceiver);
        CHECK_FALSE(state.bestPressureOffset());
    }

    sendFrame(localBus, frame, GATAS::TrafficIngress::Transceiver);
    REQUIRE(state.bestPressureOffset());
    CHECK(GATAS::PressureSource::ADSBOwnship == state.bestPressureOffset()->source);
    CHECK(Catch::Approx(29625 * FT_TO_M - 1000) == state.bestPressureOffset()->metres);
    CHECK(0 == decoder.adsbDataCollector.size());
    CHECK_FALSE(observer.received);
    time_us_64_SET(before);
}

TEST_CASE("GNSS position type codes use the Q-bit altitude encoding")
{
    mode_s_t state{};
    mode_s_init(&state);
    const uint8_t frames[][14] = {
        {0x8d, 0x40, 0x7a, 0x05, 0xa0, 0x17, 0x83, 0x12, 0xd6, 0xee, 0xfa, 0xbe, 0xb3, 0x86},
        {0x8d, 0x40, 0x7a, 0x05, 0xa8, 0x17, 0x83, 0x12, 0xd6, 0xee, 0xfa, 0x5d, 0x40, 0x13},
        {0x8d, 0x40, 0x7a, 0x05, 0xb0, 0x17, 0x83, 0x12, 0xd6, 0xee, 0xfa, 0x86, 0xa0, 0xa5},
    };
    const uint8_t typeCodes[]{20, 21, 22};

    for (size_t i = 0; i < 3; ++i)
    {
        mode_s_msg message{};
        mode_s_decode_phase1(&state, &message, frames[i]);
        REQUIRE(message.crcok);
        mode_s_decode_phase2(&state, &message);
        CHECK(message.metype == typeCodes[i]);
        CHECK(message.altitude == 3'600);
        CHECK(message.unit == MODE_S_UNIT_FEET);
    }
}

auto ownship = []()
{
    GATAS::OwnshipPositionInfo position{};
    position.timestamp = CoreUtils::timeUs32();
    position.lat = 52.2f;
    position.lon = 4.2f;
    position.ellipseHeight = 1500; // Altitude above WGS84 ellipsoid in meters
    position.groundSpeed = 50.0f;
    position.geoidSeparation = 20; // Height of geoid above WGS84 ellipsoid
    position.airborne = true;
    position.conspicuity = {0x123456, GATAS::AircraftCategory::LIGHT, GATAS::AddressType::ICAO, false, false};
    return position;
}();


TEST_CASE("Test filter below and above", "[single-file]")
{
    etl::message_bus<4> bus;
    MockConfig mockConfig{bus};
    xSemaphoreTakeValue = pdTRUE;
    ADSBDecoder adsbDecoder{bus, mockConfig, ownshipState};
    adsbDecoder.on_receive(GATAS::AdapativeRadiusMsg{10'000'000});
    adsbDecoder.postConstruct();
    adsbDecoder.start();
    uint8_t data[24];
    Test test{bus};

    namespace fs = std::filesystem;
    std::string filename = "adsb.txt";
    auto path = fs::current_path();
    printf("->-> Path: %s\n", path.c_str());
    std::ifstream infile(filename);

    REQUIRE (infile.is_open());

    int higestPlane = 0;
    int lowestPlane = 50000;

    std::string line;
    ownship.ellipseHeight = 10000;
    ownshipState.location.store(ownship);
    adsbDecoder.filterAbove = 50000;
    adsbDecoder.filterBelow = 50000;
    while (std::getline(infile, line))
    {
        test.received = false;
        get_absolute_timeValue += 1;
        CoreUtils::hexStrToByteArray(line.c_str() + 1, data);
        sendDump1090Frame(bus, data);

        if (test.received)
        {
            REQUIRE(test.position.address != 0);

            if (test.position.ellipseHeight > higestPlane)
            {
                higestPlane = test.position.ellipseHeight;
            }
            if (test.position.ellipseHeight < lowestPlane)
            {
                lowestPlane = test.position.ellipseHeight;
            }
        }
    }
    printf("Highest Plane: %dm lowestPlane: %dm\n", higestPlane, lowestPlane);

    int totalPlanes = 0;
    // Test Filtering planes above me
    infile.clear();                 // clear fail and eof bits
    infile.seekg(0, std::ios::beg); // back to the start!
    adsbDecoder.postConstruct();    // Start both filtered replays with an empty cache.
    adsbDecoder.filterAbove = 1000;
    adsbDecoder.filterBelow = 1000;
    ownship.ellipseHeight = lowestPlane - adsbDecoder.filterAbove + 1000;
    ownshipState.location.store(ownship);

    get_absolute_timeValue += 10000000;
    while (std::getline(infile, line))
    {
        test.received = false;
        get_absolute_timeValue += 1;
        CoreUtils::hexStrToByteArray(line.c_str() + 1, data);
        sendDump1090Frame(bus, data);
        if (test.received)
        {
            REQUIRE(test.position.ellipseHeight >= ownship.ellipseHeight - adsbDecoder.filterBelow);
            REQUIRE(test.position.ellipseHeight <= ownship.ellipseHeight + adsbDecoder.filterAbove);
            totalPlanes += 1;
        }
        adsbDecoder.on_receive(GATAS::Every5SecMsg());
    }
    printf("Total Planes above: %d\n", totalPlanes);
    REQUIRE(totalPlanes == 17);
    const int lowOwnshipCount = totalPlanes;

    // Test Filtering planes below me
    infile.clear();                 // clear fail and eof bits
    infile.seekg(0, std::ios::beg); // back to the start!
    adsbDecoder.postConstruct();    // Also clears current internal status
    adsbDecoder.filterAbove = 1000;
    adsbDecoder.filterBelow = 1000;
    ownship.ellipseHeight = higestPlane;
    ownshipState.location.store(ownship);

    get_absolute_timeValue += 100'000'000;
    totalPlanes = 0;
    while (std::getline(infile, line))
    {
        test.received = false;
        get_absolute_timeValue += 10000;
        time_us_Value += 10000;
        CoreUtils::hexStrToByteArray(line.c_str() + 1, data);
        sendDump1090Frame(bus, data);
        if (test.received)
        {
            REQUIRE(test.position.ellipseHeight >= ownship.ellipseHeight - adsbDecoder.filterBelow);
            REQUIRE(test.position.ellipseHeight <= ownship.ellipseHeight + adsbDecoder.filterAbove);
            totalPlanes += 1;
        }
        adsbDecoder.on_receive(GATAS::Every5SecMsg());
    }
    printf("Total Planes below: %d\n", totalPlanes);
    REQUIRE(totalPlanes > lowOwnshipCount);
    infile.close();
}

TEST_CASE("Test heading and direction received aircraft", "[single-file]")
{
    etl::message_bus<4> bus;
    MockConfig mockConfig{bus};
    xSemaphoreTakeValue = pdTRUE;
    ADSBDecoder adsbDecoder(bus, mockConfig, ownshipState);
    adsbDecoder.on_receive(GATAS::AdapativeRadiusMsg{1'000'000});
    adsbDecoder.postConstruct();
    adsbDecoder.start();
    Test test(bus);
    adsbDecoder.filterAbove = 50000;
    adsbDecoder.filterBelow = 50000;

    test.received = false;
    ownship.lat = 52.1;
    ownship.lon = 4.8;
    ownship.ellipseHeight = 10000;
    ownshipState.location.store(ownship);

    const auto ingress = GENERATE(GATAS::TrafficIngress::Dump1090, GATAS::TrafficIngress::Transceiver);
    uint8_t data[14];
    CoreUtils::hexStrToByteArray("8d502cd1589992ecbaf1a4140b65", data);
    sendFrame(bus, data, ingress);
    CoreUtils::hexStrToByteArray("8d502cd15899965802eb001f31d8", data);
    sendFrame(bus, data, ingress);
    CoreUtils::hexStrToByteArray("8d502cd19908c532903c9cced691", data);
    sendFrame(bus, data, ingress);

    REQUIRE(test.received == true);
    REQUIRE(test.position.address == 0x502CD1);
    REQUIRE(test.position.addressType == GATAS::AddressType::ICAO);
    REQUIRE(test.position.protocol == GATAS::ConspicuityProtocol::ADSB);
    REQUIRE(test.position.aircraftType == GATAS::AircraftCategory::UNKNOWN);
    // Velocity arrives last and reports GNSS height 675 ft below pressure altitude.
    REQUIRE(9029 - 205 == test.position.ellipseHeight);
    REQUIRE(test.position.groundSpeed == Catch::Approx(230.47f).margin(0.01f)); // in m/s
    REQUIRE(test.position.track == 25);                                     // ADSB data shows 25.94.. Should we use floats instead of int?
    REQUIRE(test.position.lat == Catch::Approx(52.3888).margin(0.005));
    REQUIRE(test.position.lon == Catch::Approx(4.7209).margin(0.005));
    REQUIRE(test.position.verticalSpeed == Catch::Approx(4.552).margin(0.001));

    REQUIRE(test.position.distanceFromOwn == Catch::Approx(32551).margin(1));
    REQUIRE(test.position.relNorthFromOwn(ownship) == Catch::Approx(32099).margin(1));
    REQUIRE(test.position.relEastFromOwn(ownship) == Catch::Approx(-5402).margin(1));
    const int16_t expectedOffset = ingress == GATAS::TrafficIngress::Transceiver ? 205 : INT16_MAX;
    CHECK(expectedOffset == test.position.adsbPressureOffset);
}

TEST_CASE("Test descending aircraft", "[single-file]")
{
    etl::message_bus<4> bus;
    MockConfig mockConfig{bus};
    xSemaphoreTakeValue = pdTRUE;
    ADSBDecoder adsbDecoder{bus, mockConfig, ownshipState};
    adsbDecoder.on_receive(GATAS::AdapativeRadiusMsg{1'000'000});
    adsbDecoder.postConstruct();
    adsbDecoder.start();
    Test test{bus};
    adsbDecoder.filterAbove = 50000;
    adsbDecoder.filterBelow = 50000;

    test.received = false;
    ownship.lat = 52.1;
    ownship.lon = 4.8;
    ownship.ellipseHeight = 10000;
    ownshipState.location.store(ownship);


    uint8_t data[14];
    CoreUtils::hexStrToByteArray("8d407a055817867d1ce5ecbe8fdd", data); // odd
    sendDump1090Frame(bus, data);
    CoreUtils::hexStrToByteArray("8d407a0558178312d6eefaca54eb", data); // event
    sendDump1090Frame(bus, data);
    CoreUtils::hexStrToByteArray("8d407a059908e102980c93715499", data);
    sendDump1090Frame(bus, data);

    REQUIRE(test.position.verticalSpeed == Catch::Approx(-0.65024f).margin(0.001f));
}

TEST_CASE("TC19 velocity reports update available measurements independently")
{
    etl::message_bus<4> bus;
    MockConfig config{bus};
    GATAS::OwnshipState state;
    state.location.store(ownship);
    ADSBDecoder decoder{bus, config, state};
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(GATAS::PostConstruct::OK == decoder.postConstruct());
    decoder.start();
    decoder.on_receive(GATAS::AdapativeRadiusMsg{10'000'000});
    decoder.filterAbove = 50'000;
    decoder.filterBelow = 50'000;
    Test receiver{bus};
    const auto send = [&](const char *hex)
    {
        uint8_t data[14];
        CoreUtils::hexStrToByteArray(hex, data);
        receiver.received = false;
        sendDump1090Frame(bus, data);
    };

    send("8d4850205817867d1ce5ec0fc283");
    send("8d48502058178312d6eefa7b19b5");
    send("8D485020994409940838175B284F"); // Sun, chapter 7, message A
    REQUIRE(receiver.received);
    CHECK(Catch::Approx(159.f * KN_TO_MS) == receiver.position.groundSpeed);
    CHECK(182 == receiver.position.track);
    CHECK(Catch::Approx(-4.22656f).margin(0.001f) == receiver.position.verticalSpeed);

    // Subtype 2: (4-1)*4 east and (5-1)*4 north = 20 kt. Rate unavailable.
    send("8d4850209a000400a00000caee41");
    send("8d48502058178312d6eefa7b19b5");
    REQUIRE(receiver.received);
    CHECK(Catch::Approx(20.f * KN_TO_MS) == receiver.position.groundSpeed);
    CHECK(36 == receiver.position.track);
    CHECK(Catch::Approx(-4.22656f).margin(0.001f) == receiver.position.verticalSpeed);

    // Both airspeed subtypes report heading and a descent of 2304 ft/min.
    for (const char *airspeed : {"8d4850209b06b6af189400ca40dc", "8d4850209c06b6af189400df3802"})
    {
        send(airspeed);
        send("8d48502058178312d6eefa7b19b5");
        REQUIRE(receiver.received);
        CHECK(36 == receiver.position.track);
        CHECK(Catch::Approx(20.f * KN_TO_MS) == receiver.position.groundSpeed);
        CHECK(Catch::Approx(-11.70432f).margin(0.001f) == receiver.position.verticalSpeed);
    }

    // Either missing component leaves the last ground vector intact. Rate code 1 is level.
    const char *partial = GENERATE("8d485020990000002004008f8cc4", "8d48502099000100000400c9fa23");
    send(partial);
    send("8d48502058178312d6eefa7b19b5");
    REQUIRE(receiver.received);
    CHECK(Catch::Approx(20.f * KN_TO_MS) == receiver.position.groundSpeed);
    CHECK(36 == receiver.position.track);
    CHECK(0.f == receiver.position.verticalSpeed);

    send("8d485020990001002004008c860a"); // Both components present and zero knots
    send("8d48502058178312d6eefa7b19b5");
    REQUIRE(receiver.received);
    CHECK(0.f == receiver.position.groundSpeed);
}

TEST_CASE("failed ADSB decoder can be deleted without leaving a registered module", "[lifecycle]")
{
    static constexpr etl::array<BaseModule::ModuleDefinition, 1> modules{{{ADSBDecoder::NAME, false}}};
    BaseModule::registerModules(modules);
    BaseModule *module = new ADSBDecoder(bus, mockConfig, ownshipState);
    const auto previousMutex = xSemaphoreCreateMutexValue;
    xSemaphoreCreateMutexValue = nullptr;
    const auto result = module->postConstruct();
    xSemaphoreCreateMutexValue = previousMutex;

    REQUIRE(result == GATAS::PostConstruct::MUTEX_ERROR);
    BaseModule::setModuleStatus(ADSBDecoder::NAME, result);
    delete module;

    const auto &status = BaseModule::moduleStatus(0);
    REQUIRE(status.module == nullptr);
    REQUIRE(status.result == GATAS::PostConstruct::MUTEX_ERROR);
    // Failure must not leave a subscriber referring to the deleted decoder.
    bus.receive(GATAS::AdapativeRadiusMsg{10'000'000});
}

TEST_CASE("ADSB decoder accepts complete DF17 frames from the radio bus")
{
    etl::message_bus<4> radioBus;
    MockConfig config{radioBus};
    ADSBDecoder decoder{radioBus, config, ownshipState};
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(decoder.postConstruct() == GATAS::PostConstruct::OK);
    decoder.start();

    const uint8_t sample[]{0x8d, 0x40, 0x62, 0x1d, 0x58, 0xc3, 0x82, 0xd6, 0x90, 0xc8, 0xac, 0x28, 0x63, 0xa7};
    auto &pool = BaseModule::getGlobalPool();
    auto send = [&](GATAS::ConspicuityProtocol source, size_t length)
    {
        auto *frame = static_cast<uint8_t *>(pool.alloc(length));
        REQUIRE(frame != nullptr);
        etl::copy_n(sample, length, frame);
        radioBus.receive(GATAS::RadioRxMsg{pool, frame, length, 0, 1'090'000'000, source, -65});
    };

    send(GATAS::ConspicuityProtocol::FANET, sizeof(sample));
    sendFrame(radioBus, sample, GATAS::TrafficIngress::Transceiver, GATAS::ConspicuityProtocol::OGN);
    CHECK(0 == decoder.statistics.framesReceived);
    CHECK(0 == decoder.statistics.framesDropped);
    send(GATAS::ConspicuityProtocol::ADSB, sizeof(sample) - 1);
    auto *shortFrame = static_cast<uint8_t *>(pool.alloc(sizeof(sample) - 1));
    REQUIRE(shortFrame != nullptr);
    etl::copy_n(sample, sizeof(sample) - 1, shortFrame);
    auto *shortError = static_cast<uint8_t *>(pool.alloc(sizeof(sample) - 1));
    REQUIRE(shortError != nullptr);
    etl::fill_n(shortError, sizeof(sample) - 1, 0);
    radioBus.receive(GATAS::RadioRxManchesterMsg{
        pool,
        shortFrame,
        shortError,
        sizeof(sample) - 1,
        0,
        1'090'000'000,
        GATAS::ConspicuityProtocol::ADSB,
        INT8_MIN,
        GATAS::TrafficIngress::Dump1090});
    REQUIRE(decoder.adsbDataCollector.size() == 0);
    send(GATAS::ConspicuityProtocol::ADSB, sizeof(sample));
    REQUIRE(decoder.adsbDataCollector.size() == 1);
}

TEST_CASE("Adaptive filter cache uses closing speed and reception margin")
{
    // At 500 kt, 258 m/s rounds the assumed closing speed upward.
    CHECK(0 == ADSBDecoder::filterCacheDurationUs(3'870, 258, 120));
    CHECK(1'000'000 == ADSBDecoder::filterCacheDurationUs(4'128, 258, 120));
    CHECK(120'000'000 == ADSBDecoder::filterCacheDurationUs(50'000, 258, 120));
    // At 4,000 ft/min, 21 m/s rounds the assumed vertical rate upward.
    CHECK(0 == ADSBDecoder::filterCacheDurationUs(315, 21, 60));
    CHECK(1'000'000 == ADSBDecoder::filterCacheDurationUs(336, 21, 60));
    CHECK(60'000'000 == ADSBDecoder::filterCacheDurationUs(2'000, 21, 60));
}

TEST_CASE("ADS-B cache waits for the limiting filter and accounts for both speeds")
{
    etl::message_bus<4> bus;
    MockConfig config{bus};
    GATAS::OwnshipState state;
    state.init(CoreUtils::sharedSpinLock());
    ADSBDecoder decoder{bus, config, state};
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(GATAS::PostConstruct::OK == decoder.postConstruct());
    decoder.start();
    Test observer{bus};
    auto fix = ownship;
    fix.groundSpeed = 200.0f;
    fix.verticalSpeed = 20.0f;
    state.location.store(fix);
    decoder.filterAbove = decoder.filterBelow = 50'000;
    decoder.filterRadius = 1'000'000;
    const auto send = [&](const char *hex)
    {
        uint8_t data[14];
        CoreUtils::hexStrToByteArray(hex, data);
        sendDump1090Frame(bus, data);
    };
    send("8D485020994409940838175B284F"); // 159 kt, descending at 832 ft/min
    send("8d4850205817867d1ce5ec0fc283");
    send("8d48502058178312d6eefa7b19b5");
    REQUIRE(observer.received);
    REQUIRE(observer.position.distanceFromOwn > 15'400);
    decoder.filterRadius = observer.position.distanceFromOwn - 15'400;
    decoder.filterAbove = 1'000;
    const bool altitudeLimits = GENERATE(true, false);
    fix.ellipseHeight = observer.position.ellipseHeight - 1'000 - (altitudeLimits ? 1'800 : 300);
    state.location.store(fix);
    observer.received = false;
    send("8d48502058178312d6eefa7b19b5");
    REQUIRE_FALSE(observer.received);
    const auto now = CoreUtils::timeUs32Raw();
    // Horizontal closure rounds up to 308 m/s, vertical to 30 m/s.
    // 15,400 / 308 - 15 = 35 s. 1,800 / 30 - 15 = 45 s.
    const uint32_t waitUs = altitudeLimits ? 45'000'000 : 35'000'000;
    REQUIRE(decoder.ignoredAirplanes.contains(0x485020, now + waitUs - 1));
    CHECK_FALSE(decoder.ignoredAirplanes.contains(0x485020, now + waitUs));
}

TEST_CASE("Filtered aircraft use the updated radius after cache expiry")
{
    const int scenario = GENERATE(0, 1, 2);
    const bool altitudeFilter = scenario == 1;
    etl::message_bus<4> localBus;
    MockConfig config{localBus};
    GATAS::OwnshipState state;
    state.init(CoreUtils::sharedSpinLock());
    ADSBDecoder decoder{localBus, config, state};
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(decoder.postConstruct() == GATAS::PostConstruct::OK);
    decoder.start();
    Test observer{localBus};
    auto location = ownship;
    location.lat = scenario == 2 ? 0.0f : 52.1f;
    location.lon = scenario == 2 ? 0.0f : 4.8f;
    location.ellipseHeight = altitudeFilter ? 0 : 1'097;
    state.location.store(location);
    decoder.filterAbove = altitudeFilter ? 100 : 50'000;
    decoder.filterBelow = 50'000;
    decoder.on_receive(GATAS::AdapativeRadiusMsg{scenario == 0 ? 1U : 1'000'000U});

    uint8_t odd[14], even[14], velocity[14];
    CoreUtils::hexStrToByteArray("8d407a055817867d1ce5ecbe8fdd", odd);
    CoreUtils::hexStrToByteArray("8d407a0558178312d6eefaca54eb", even);
    CoreUtils::hexStrToByteArray("8d407a059908e102980c93715499", velocity);
    const auto previousTime = time_us_64();
    time_us_64_SET(100'000'000);
    sendDump1090Frame(localBus, velocity);
    sendDump1090Frame(localBus, odd);
    sendDump1090Frame(localBus, even);
    REQUIRE_FALSE(observer.received);
    REQUIRE(decoder.ignoredAirplanes.size() == 1);

    decoder.filterAbove = 50'000;
    decoder.on_receive(GATAS::AdapativeRadiusMsg{1'000'000});
    if (scenario == 2)
    {
        location.lat = 52.1f;
        location.lon = 4.8f;
        state.location.store(location);
    }
    time_us_64_SET(101'000'000);
    const auto crcErrors = decoder.statistics.crcErrors;
    const auto ignored = decoder.statistics.totalMsgIgnored;
    odd[13] ^= 1;
    sendDump1090Frame(localBus, odd);
    odd[13] ^= 1;
    CHECK(decoder.statistics.crcErrors == crcErrors + 1);
    CHECK(decoder.statistics.totalMsgIgnored == ignored);
    sendDump1090Frame(localBus, velocity);
    sendDump1090Frame(localBus, odd);
    sendDump1090Frame(localBus, even);
    CHECK_FALSE(observer.received);
    CHECK(decoder.ignoredAirplanes.size() == 1);

    time_us_64_SET(220'000'000);
    sendDump1090Frame(localBus, velocity);
    sendDump1090Frame(localBus, odd);
    sendDump1090Frame(localBus, even);
    CHECK(observer.received);
    CHECK(decoder.ignoredAirplanes.size() == 0);
    time_us_64_SET(previousTime);
}

TEST_CASE("Old CPR position remains usable after unrelated updates")
{
    const bool oddFirst = GENERATE(false, true);
    etl::message_bus<4> localBus;
    MockConfig config{localBus};
    GATAS::OwnshipState state;
    state.init(CoreUtils::sharedSpinLock());
    ADSBDecoder decoder{localBus, config, state};
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(decoder.postConstruct() == GATAS::PostConstruct::OK);
    decoder.start();
    Test observer{localBus};
    auto location = ownship;
    location.lat = 52.1f;
    location.lon = 4.8f;
    location.ellipseHeight = 1'097;
    state.location.store(location);
    decoder.filterAbove = 50'000;
    decoder.filterBelow = 50'000;
    decoder.on_receive(GATAS::AdapativeRadiusMsg{1'000'000});

    uint8_t odd[14], even[14], velocity[14];
    CoreUtils::hexStrToByteArray("8d407a055817867d1ce5ecbe8fdd", odd);
    CoreUtils::hexStrToByteArray("8d407a0558178312d6eefaca54eb", even);
    CoreUtils::hexStrToByteArray("8d407a059908e102980c93715499", velocity);
    const auto previousTime = time_us_64();
    time_us_64_SET(100'000'000);
    sendDump1090Frame(localBus, oddFirst ? odd : even);
    for (uint32_t seconds = 5; seconds <= 60; seconds += 5)
    {
        time_us_64_SET(100'000'000 + seconds * 1'000'000);
        sendDump1090Frame(localBus, velocity);
        decoder.on_receive(GATAS::Every5SecMsg{});
    }
    REQUIRE_FALSE(observer.received);
    sendDump1090Frame(localBus, oddFirst ? even : odd);
    CHECK(observer.received);
    time_us_64_SET(previousTime);
}

TEST_CASE("ADSB decoder separates other formats from DF17 CRC failures after correction")
{
    etl::message_bus<4> radioBus;
    MockConfig config{radioBus};
    ADSBDecoder decoder{radioBus, config, ownshipState};
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(GATAS::PostConstruct::OK == decoder.postConstruct());
    decoder.start();

    auto &pool = BaseModule::getGlobalPool();
    auto send = [&](uint8_t first, uint8_t mask, size_t length = 14)
    {
        const uint8_t sample[]{first, 0x40, 0x62, 0x1d, 0x58, 0xc3, 0x82, 0xd6, 0x90, 0xc8, 0xac, 0x28, 0x63, 0xa7};
        auto *frame = static_cast<uint8_t *>(pool.alloc(length));
        auto *errors = static_cast<uint8_t *>(pool.alloc(length));
        REQUIRE(nullptr != frame);
        REQUIRE(nullptr != errors);
        etl::copy_n(sample, length, frame);
        etl::fill_n(errors, length, 0);
        errors[0] = mask;
        radioBus.receive(GATAS::RadioRxManchesterMsg{
            pool, frame, errors, length, 0, 1'090'000'000, GATAS::ConspicuityProtocol::ADSB, -65});
    };

    send(0xad, 0); // DF21
    send(0x2d, 0, 7); // DF5
    send(0xac, 0x20); // The flagged DF bit alone cannot restore a valid DF17.
    REQUIRE(1 == decoder.modeS.manchesterErrors);
    send(0x8d, 0, 7); // Truncated DF17
    REQUIRE(1 == decoder.modeS.truncated);
    REQUIRE(2 == decoder.statistics.nonDf17);
    REQUIRE(0 == decoder.statistics.crcErrors);
    REQUIRE(0 == decoder.adsbDataCollector.size());

    send(0x8c, 0); // DF17 with an unflagged corrupted bit
    REQUIRE(1 == decoder.statistics.crcErrors);
    send(0xad, 0x20); // DF17 misread as DF21
    REQUIRE(1 == decoder.statistics.correctedFrames);
    REQUIRE(1 == decoder.adsbDataCollector.size());
    etl::string<512> status;
    etl::string_stream stream(status);
    decoder.getData(stream, "");
    REQUIRE(status.find("\"nonDf17\":2") != status.npos);
    REQUIRE(status.find("\"crcErrors\":1") != status.npos);
}

TEST_CASE("ADS-B ingress and RSSI come from the position pair")
{
    using GATAS::TrafficIngress;
    const auto expected = GENERATE(TrafficIngress::Transceiver, TrafficIngress::Dump1090);
    etl::message_bus<4> radioBus;
    MockConfig config{radioBus};
    ADSBDecoder decoder{radioBus, config, ownshipState};
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(GATAS::PostConstruct::OK == decoder.postConstruct());
    decoder.start();
    decoder.on_receive(GATAS::AdapativeRadiusMsg{1'000'000});
    decoder.filterAbove = 50'000;
    decoder.filterBelow = 50'000;
    auto location = ownship;
    location.lat = 52.1f;
    location.lon = 4.8f;
    location.ellipseHeight = 10'000;
    ownshipState.location.store(location);
    Test receiver{radioBus};

    auto send = [&](bool onboard, const char *hex, int8_t rssiDbm = -80)
    {
        constexpr size_t length = 14;
        if (onboard)
        {
            auto &pool = BaseModule::getGlobalPool();
            auto *frame = static_cast<uint8_t *>(pool.alloc(length));
            REQUIRE(frame != nullptr);
            CoreUtils::hexStrToByteArray(hex, frame);
            radioBus.receive(GATAS::RadioRxMsg{pool, frame, length, 0, 1'090'000'000, GATAS::ConspicuityProtocol::ADSB, rssiDbm});
        }
        else
        {
            uint8_t frame[length];
            CoreUtils::hexStrToByteArray(hex, frame);
            sendDump1090Frame(radioBus, frame);
        }
    };

    send(expected == TrafficIngress::Transceiver, "8d407a05202cc371c32ce08133fc"); // A0, category unavailable
    send(expected == TrafficIngress::Transceiver, "8d407a05272cc371c32ce0944b22"); // A7, same callsign
    send(expected == TrafficIngress::Transceiver, "8d407a055817867d1ce5ecbe8fdd"); // Odd
    send(expected != TrafficIngress::Transceiver, "8d407a0558178312d6eefaca54eb"); // Rejected even frame
    auto expectedIngress = expected;
    auto expectedCategory = GATAS::AircraftCategory::ROTORCRAFT;
    SECTION("A silent feed releases a single cached aircraft without sharing partial reports")
    {
        const auto before = time_us_64();
        const bool onboard = expected != TrafficIngress::Transceiver;
        time_us_64_SET(before + 5'000'000);
        send(onboard, "8d407a0558178312d6eefaca54eb", -75);
        REQUIRE(expected == decoder.adsbDataCollector.cache.at(0x407a05).positionIngress);

        time_us_64_SET(before + 6'000'000);
        send(onboard, "8d407a059908e102980c93715499", -40);
        send(onboard, "8d407a0558178312d6eefaca54eb", -75);
        REQUIRE_FALSE(receiver.received); // The previous feed's odd frame must be discarded.
        send(onboard, "8d407a055817867d1ce5ecbe8fdd", -65);
        time_us_64_SET(before);
        expectedIngress = onboard ? TrafficIngress::Transceiver : TrafficIngress::Dump1090;
        expectedCategory = GATAS::AircraftCategory::UNKNOWN;
    }
    SECTION("A velocity report cannot complete a mixed-ingress position pair")
    {
        send(expected == TrafficIngress::Transceiver, "8d407a059908e102980c93715499", -40);
        REQUIRE_FALSE(receiver.received);
        send(expected == TrafficIngress::Transceiver, "8d407a0558178312d6eefaca54eb", -65);
    }
    SECTION("A later velocity report publishes the position pair's RSSI")
    {
        send(expected == TrafficIngress::Transceiver, "8d407a0558178312d6eefaca54eb", -65);
        REQUIRE_FALSE(receiver.received);
        send(expected == TrafficIngress::Transceiver, "8d407a059908e102980c93715499", -40);
    }
    REQUIRE(receiver.received);
    REQUIRE(expectedCategory == receiver.position.aircraftType);
    REQUIRE(1097 == receiver.position.pressureAlt); // 3,600 ft
    REQUIRE(expectedIngress == receiver.position.ingress);
    REQUIRE(GATAS::ConspicuityProtocol::ADSB == receiver.position.protocol);
    REQUIRE((expectedIngress == TrafficIngress::Dump1090 ? INT16_MIN : -65) == receiver.rssiDbm);
}

TEST_CASE("ADS-B pressure altitude expires five seconds after the last valid barometric frame")
{
    etl::message_bus<4> bus;
    MockConfig config{bus};
    GATAS::OwnshipState state;
    state.location.store(ownship);
    ADSBDecoder decoder{bus, config, state};
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(GATAS::PostConstruct::OK == decoder.postConstruct());
    decoder.start();
    decoder.on_receive(GATAS::AdapativeRadiusMsg{10'000'000});
    decoder.filterAbove = 50'000;
    decoder.filterBelow = 50'000;
    Test receiver{bus};
    auto send = [&](const char *hex)
    {
        receiver.received = false;
        uint8_t frame[14];
        CoreUtils::hexStrToByteArray(hex, frame);
        sendDump1090Frame(bus, frame);
    };

    time_us_Value = 10'000'000;
    send("8d407a059908e102980c93715499"); // Velocity
    send("8d407a055817867d1ce5ecbe8fdd"); // Odd, 3,600 ft
    send("8d407a0558058312d6eefa722dae"); // Even, valid zero feet
    REQUIRE(receiver.received);
    CHECK(0 == receiver.position.pressureAlt);

    SECTION("Reported height difference replaces the geoid estimate, including zero")
    {
        const auto geoid = CoreUtils::egmGeoidOffset(receiver.position.lat, receiver.position.lon);
        REQUIRE(0 != geoid);
        const auto checkHeight = [&](const char *velocity, int32_t expected)
        {
            send(velocity);
            send("8d407a0558058312d6eefa722dae"); // Pressure altitude 0 ft
            REQUIRE(receiver.received);
            CHECK(0 == receiver.position.pressureAlt);
            CHECK(expected == receiver.position.ellipseHeight);
        };
        checkHeight("8d407a059908e102980c0376b281", 15);  // +50 ft
        checkHeight("8d407a059908e102980c8371b441", -15); // -50 ft
        checkHeight("8d407a059908e102980c7e8bacda", 952);  // +3125 ft
        checkHeight("8d407a059908e102980c7f7458d3", geoid); // Positive saturation
        CHECK_FALSE(decoder.adsbDataCollector.cache.at(0x407a05).gnssMinusBaroMetres.has_value());
        checkHeight("8d407a059908e102980cfe8caa1a", -952); // -3125 ft
        checkHeight("8d407a059908e102980cff735e13", geoid); // Negative saturation
        CHECK_FALSE(decoder.adsbDataCollector.cache.at(0x407a05).gnssMinusBaroMetres.has_value());
        checkHeight("8d407a059908e102980c0176ae9a", 0);   // Reported zero
        checkHeight("8d407a059908e102980c00895a93", geoid);
        checkHeight("8d407a059908e102980c808e5c53", geoid); // Sign bit only
    }

    time_us_Value += 5'000'000;
    for (const auto *frame : {
             "8d407a05a0178312d6eefabeb386", // TC20, GNSS height 3,600 ft
             "8d407a05a8178312d6eefa5d4013", // TC21, GNSS height 3,600 ft
             "8d407a05b0178312d6eefa86a0a5"}) // TC22, GNSS height 3,600 ft
    {
        send(frame);
        REQUIRE(receiver.received);
        CHECK(1097 == receiver.position.ellipseHeight);
        CHECK(0 == receiver.position.pressureAlt);
    }

    ++time_us_Value;
    send("8d407a0558000312d6eefad6e8ef"); // Unavailable barometric altitude
    REQUIRE(receiver.received);
    CHECK(GATAS::INVALID_BARO_ALTITUDE == receiver.position.pressureAlt);

    send("8d407a0558080312d6eefa80085b"); // Gillham, -1,200 ft
    REQUIRE(receiver.received);
    CHECK(-365 == receiver.position.pressureAlt);

    send("8d407a0558084312d6eefa42bbdb"); // Gillham, 126,700 ft
    REQUIRE(receiver.received);
    CHECK(38618 == receiver.position.pressureAlt);

    send("8d407a050017800000000067c0e7"); // Type 0, pressure altitude only
    CHECK_FALSE(receiver.received);
    send("8d407a05a0178312d6eefabeb386");
    REQUIRE(receiver.received);
    CHECK(1097 == receiver.position.pressureAlt);
    time_us_Value += uint64_t{1} << 32;
    decoder.on_receive(GATAS::Every5SecMsg{});
    send("8d407a059908e102980c93715499"); // Velocity
    CHECK(1097 == decoder.adsbDataCollector.cache.at(0x407a05).pressureAlt);
    send("8d407a05a017867d1ce5ecca68b0"); // Odd GNSS position
    REQUIRE(receiver.received);
    CHECK(GATAS::INVALID_BARO_ALTITUDE == decoder.adsbDataCollector.cache.at(0x407a05).pressureAlt);
    CHECK(GATAS::INVALID_BARO_ALTITUDE == receiver.position.pressureAlt);

}
