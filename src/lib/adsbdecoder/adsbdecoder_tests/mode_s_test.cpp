#include <catch2/catch_test_macros.hpp>
#include "testhelpers.h"
#include "mockconfig.h"
#include "semphr.h"
#include "ace/coreutils.hpp"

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
    const auto modeSField = monitor.find(",\"modeS\":{");
    REQUIRE(modeSField != monitor.npos);
    REQUIRE(monitor.find(json.c_str(), modeSField) == modeSField + sizeof(",\"modeS\":") - 1);
    REQUIRE(monitor.back() == '}');
    REQUIRE(json.find("5da82aa0f1c9e7") != json.npos);
    REQUIRE(json.find("8da82aa0ea3ab8674b5c08bb9580") != json.npos);

}

TEST_CASE("Mode S checks Manchester flags up to the reply length and keeps DF17 repair possible")
{
    etl::message_bus<4> bus;
    MockConfig config{bus};
    GATAS::OwnshipState ownship;
    ADSBDecoder decoder{bus, config, ownship};
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(GATAS::PostConstruct::OK == decoder.postConstruct());
    decoder.start();
    auto &pool = BaseModule::getGlobalPool();
    auto send = [&](const char *capture, size_t errorByte, uint8_t headerMask = 0)
    {
        auto *frame = static_cast<uint8_t *>(pool.alloc(14));
        auto *errors = static_cast<uint8_t *>(pool.alloc(14));
        REQUIRE(frame);
        REQUIRE(errors);
        CoreUtils::hexStrToByteArray(capture, frame);
        etl::fill_n(errors, 14, 0);
        errors[0] = headerMask;
        errors[errorByte] = 1;
        bus.receive(GATAS::RadioRxManchesterMsg{
            pool, frame, errors, 14, 0, 1'090'000'000, GATAS::ConspicuityProtocol::ADSB, -65});
    };

    send("20001338dbd37bffffffffffffff", 7); // First byte after a short DF4.
    REQUIRE(1 == decoder.modeS.df[4]);
    REQUIRE(0 == decoder.modeS.manchesterErrors);
    send("20001338dbd37bffffffffffffff", 6); // Last byte inside DF4.
    send("a00013198b51213820b4d5edd98d", 13); // Last byte inside DF20.
    REQUIRE(1 == decoder.modeS.df[4]);
    REQUIRE(0 == decoder.modeS.df[20]);
    REQUIRE(2 == decoder.modeS.manchesterErrors);

    // Both the length bit and the last parity bit of a valid DF17 were flipped.
    send("0d502cd1589992ecbaf1a4140b64", 13, 0x80);
    REQUIRE(1 == decoder.modeS.corrected17);
    REQUIRE(1 == decoder.modeS.valid17);
    REQUIRE(3 == decoder.modeS.manchesterErrors);
}

TEST_CASE("DF17 early capture alignment is chosen only when CRC validates it")
{
    etl::message_bus<4> bus;
    MockConfig config{bus};
    GATAS::OwnshipState ownship;
    ADSBDecoder decoder{bus, config, ownship};
    xSemaphoreTakeValue = pdTRUE;
    REQUIRE(decoder.postConstruct() == GATAS::PostConstruct::OK);
    decoder.start();
    auto &pool = BaseModule::getGlobalPool();
    constexpr uint8_t original[]{0x8d, 0x50, 0x2c, 0xd1, 0x58, 0x99, 0x92,
                                 0xec, 0xba, 0xf1, 0xa4, 0x14, 0x0b, 0x65};
    auto *frame = static_cast<uint8_t *>(pool.alloc(14));
    auto *errors = static_cast<uint8_t *>(pool.alloc(14));
    REQUIRE(frame);
    REQUIRE(errors);
    // Normal reconstruction prepends 100, but the capture starts with the
    // last of those bits. The resulting frame has one extra zero at bit 2.
    frame[0] = static_cast<uint8_t>(0x80 | ((original[0] & 0x3f) >> 1));
    for (size_t i = 1; i < 14; ++i)
    {
        frame[i] = static_cast<uint8_t>((original[i - 1] << 7) | (original[i] >> 1));
    }
    etl::fill_n(errors, 14, 0);
    GATAS::RadioRxManchesterMsg message{pool, frame, errors, 14, 0, 1'090'000'000,
                                       GATAS::ConspicuityProtocol::ADSB, -65};
    message.df17PrefixRestored = true;
    message.df17EarlyLastBit = (original[13] & 1) != 0;
    bus.receive(message);
    REQUIRE(1 == decoder.modeS.valid17);
    REQUIRE(0 == decoder.statistics.crcErrors);
}
