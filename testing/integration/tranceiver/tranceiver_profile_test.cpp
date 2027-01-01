#include "radio_test_fixture.hpp"
#include "../../../src/lib/radiotuner/ace/countryregulations_v2.hpp"

TEST_CASE("Radio monitor names combined receive profiles")
{
    Fixture f;
    const auto &rf = CountryRegulations::Europe_m;
    const auto check = [&](const GATAS::LinkLayerConfig &link, etl::string_view expected)
    {
        f.radio.configure({&link, &rf, rf.baseFrequency, 0}, false, 0);
        REQUIRE_FALSE(f.radio.hasHalError());
        etl::string<1024> status;
        etl::string_stream stream(status);
        f.radio.getData(stream, {});
        REQUIRE(status.find(expected) != status.npos);
    };
    check(CountryRegulations::PROTOCOL_RX_ADSLFLARM, "\"protocol\":\"FLARM + ADS-L\"");
    check(CountryRegulations::PROTOCOL_RX_ADSLOGN, "\"protocol\":\"OGN + ADS-L\"");
    check(CountryRegulations::PROTOCOL_FLARM, "\"protocol\":\"Flarm\"");
}

TEST_CASE("Both GFSK radios use the shared FLARM and ADS-L sync and capture length")
{
    Fixture f;
    const auto &link = CountryRegulations::PROTOCOL_RX_ADSLFLARM;
    const auto &rf = CountryRegulations::Europe_m;
    const GATAS::RadioParameters profile{&link, &rf, rf.baseFrequency, 0};
    TestSx1262 sx(f.bus, f.spi);
    sx.configure(profile, false, 0);
    REQUIRE_FALSE(sx.hasHalError());
    REQUIRE(58 == sxCommand(0x8c).at(7));
    f.radio.configure(profile, false, 0);
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(std::vector<uint8_t>{2, 0x41, 0, 16, 8, 0, 0, 58, 0} == command(0x0241));
    REQUIRE(std::vector<uint8_t>{2, 0x44, 0, 0, 0, 0, 0, 0, 0x56, 0x66, 0x90} == command(0x0244));
}

TEST_CASE("LR2021 configures the 1090 MHz OOK detector for the Mode S preamble")
{
    Fixture f;
    const auto &slot = CountryRegulations::ADSB_RX_TIMESLOT;
    const GATAS::RadioParameters profile{&slot.radioConfig, &slot.rfConfig, slot.rfConfig.baseFrequency, 0};
    f.radio.configure(profile, false, 0);
    REQUIRE_FALSE(f.radio.hasHalError());
    CHECK(std::vector<uint8_t>{2, 1, 0, 0} == command(0x0201));
    REQUIRE(std::vector<uint8_t>{2, 0, 0x40, 0xf8, 0x14, 0x80} == command(0x0200));
    REQUIRE(command(0x0281) == std::vector<uint8_t>{2, 0x81, 0, 0x1e, 0x84, 0x80, 0, 0, 0});
    REQUIRE(command(0x0282) == std::vector<uint8_t>{2, 0x82, 0, 16, 0, 0, 14, 9});
    REQUIRE(command(0x0284) == std::vector<uint8_t>{2, 0x84, 0, 0, 0, 0, 0x80});
    REQUIRE(command(0x0288) == std::vector<uint8_t>{2, 0x88, 0x02, 0x85, 15, 0, 0});
    REQUIRE(std::vector<uint8_t>{2, 0x1a, 13} == command(0x021a));
    for (const auto &write : RadioTest::writes)
    {
        if (write.size() >= 5 && write[0] == 1 && write[1] == 5)
        {
            REQUIRE_FALSE((write[2] == 0xf3 && write[3] == 0x0e && write[4] == 0x14));
        }
    }
    RadioTest::writes.clear();
    f.radio.configure(profile, false, 0);
    REQUIRE(RadioTest::writes.empty());
    f.bus.subscribe(f.radio);
    for (const int gain : {1, 7, 0, 14})
    {
        f.config.values["Lr2021_0/ookGain"] = gain;
        const auto update = gain == 7 ? Configuration::NAME : etl::string_view("Lr2021_0");
        f.bus.receive(GATAS::ConfigUpdatedMsg{f.config, update});
        REQUIRE(RadioTest::writes.empty());
        f.radio.configure(profile, false, 0);
        const uint8_t expected = gain == 14 ? 13 : gain;
        REQUIRE(std::vector<uint8_t>{2, 0x1a, expected} == command(0x021a));
        RadioTest::writes.clear();
    }
    for (const int modeS : {0, 1})
    {
        f.config.values["Lr2021_0/modeS"] = modeS;
        f.bus.receive(GATAS::ConfigUpdatedMsg{f.config, Lr2021::NAMES[0]});
        REQUIRE(RadioTest::writes.empty());
        f.radio.configure(profile, false, 0);
        const auto expected = modeS
                                  ? std::vector<uint8_t>{2, 0x88, 0x02, 0x85, 15, 0, 0}
                                  : std::vector<uint8_t>{2, 0x88, 0x02, 0x85, 13, 0, 0x20};
        REQUIRE(expected == command(0x0288));
        RadioTest::writes.clear();
    }
    f.radio.configure(profile, true, 14);
    REQUIRE(f.radio.hasHalError());
    REQUIRE(RadioTest::writes.empty());
    f.radio.configure(parameters, false, 0);
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(std::find(RadioTest::writes.begin(), RadioTest::writes.end(),
                      std::vector<uint8_t>{1, 5, 0xf3, 1, 0x50, 0, 0, 0, 0xff, 0, 0, 0, 0}) != RadioTest::writes.end());
    REQUIRE(std::vector<uint8_t>{2, 0x1a, 0} == command(0x021a));
}

TEST_CASE("LR2021 programs the scheduled receive profiles")
{
    Fixture f;
    using R = CountryRegulations;
    const auto receive = [&](const GATAS::LinkLayerConfig &link, const GATAS::RfConfig &rf)
    {
        f.radio.configure({&link, &rf, rf.baseFrequency, 0}, false, 0);
        f.radio.listen();
        REQUIRE_FALSE(f.radio.hasHalError());
        REQUIRE(std::vector<uint8_t>{2, 0x0c, 0xff, 0xff, 0xff} == command(0x020c));
    };
    SECTION("FANET")
    {
        receive(R::PROTOCOL_FANET, R::Europe_lora);
        REQUIRE(std::vector<uint8_t>{2, 0x20, 0x75, 0x10} == command(0x0220));
        REQUIRE(std::vector<uint8_t>{2, 0x21, 0, 12, 200, 2} == command(0x0221));
        REQUIRE(std::vector<uint8_t>{2, 0x23, 0xf1} == command(0x0223));
        REQUIRE(1 == commandCount(0x020a));
        return;
    }
    SECTION("ADS-L O-band HDR")
    {
        receive(R::PROTOCOL_ADSLO_HDR, R::Europe_hdr);
        REQUIRE(std::vector<uint8_t>{2, 0x40, 0, 3, 0x0d, 0x40, 5, 0x52, 0, 0xc3, 0x50} == command(0x0240));
        REQUIRE(std::vector<uint8_t>{2, 0x41, 0, 16, 8, 1, 0, 202, 0} == command(0x0241));
        REQUIRE(std::vector<uint8_t>{2, 0x44, 0, 0, 0, 0, 0, 0, 0x2d, 0xd4, 0x90} == command(0x0244));
        REQUIRE(1 == commandCount(0x020a));
        return;
    }
    uint8_t length = 52;
    SECTION("FLARM")
    {
        receive(R::PROTOCOL_FLARM, R::Europe_m);
        REQUIRE(std::vector<uint8_t>{2, 0x44, 0, 0x99, 0xa5, 0xa9, 0x55, 0x66, 0x65, 0x96, 0xb8} == command(0x0244));
    }
    SECTION("OGN")
    {
        receive(R::PROTOCOL_OGN, R::Europe_m);
        REQUIRE(std::vector<uint8_t>{2, 0x44, 0, 0x66, 0x55, 0xa5, 0x96, 0x99, 0x96, 0x5a, 0xb8} == command(0x0244));
    }
    SECTION("ADS-L M-band")
    {
        receive(R::PROTOCOL_ADSL, R::Europe_m);
        length = 50;
        REQUIRE(std::vector<uint8_t>{2, 0x44, 0, 0, 0, 0x99, 0x95, 0xa6, 0x9a, 0x65, 0xa8} == command(0x0244));
    }
    REQUIRE(std::vector<uint8_t>{2, 0x40, 0, 1, 0x86, 0xa0, 5, 0x52, 0, 0xc3, 0x50} == command(0x0240));
    REQUIRE(std::vector<uint8_t>{2, 0x41, 0, 16, 8, 0, 0, length, 0} == command(0x0241));
    REQUIRE(0 == commandCount(0x020a));
}

TEST_CASE("Both GFSK drivers follow the configured HDR bandwidth")
{
    Fixture f;
    TestSx1262 sx(f.bus, f.spi);
    auto rf = CountryRegulations::Europe_hdr;
    uint8_t sxBandwidth = 0x0a;
    uint8_t lrBandwidth = 0x52;
    SECTION("Established 234.3 kHz profile")
    {
        REQUIRE(234300 == rf.channelBandwidth);
    }
    SECTION("Wider 312 kHz profile")
    {
        rf.channelBandwidth = 312000;
        sxBandwidth = 0x19;
        lrBandwidth = 0x99;
    }
    const GATAS::RadioParameters profile{&CountryRegulations::PROTOCOL_ADSLO_HDR, &rf, rf.baseFrequency, 0};
    sx.configure(profile, false, 0);
    REQUIRE_FALSE(sx.hasHalError());
    REQUIRE(sxBandwidth == sxCommand(0x8b).at(5));
    REQUIRE(202 == sxCommand(0x8c).at(7));
    f.radio.configure(profile, false, 0);
    REQUIRE_FALSE(f.radio.hasHalError());
    REQUIRE(lrBandwidth == command(0x0240).at(7));
}
