#include <catch2/catch_test_macros.hpp>

#include "mockconfig.h"
#include "etl/message_bus.h"

#define private public
#include "../ace/radiotunerrx_v2.hpp"
#include "../ace/radiotunertx_v2.hpp"
#undef private

namespace
{
using GATAS::ConspicuityProtocol;
using GATAS::ProtocolMode;
using GATAS::RadioCapability;

class TestRadio : public Radio
{
    const uint8_t slot;
    const uint8_t rx;
    const RadioCapability tx;

public:
    bool txEnabled = true;

    TestRadio(etl::imessage_bus &bus, uint8_t slot, RadioCapability rx, RadioCapability tx, uint8_t additionalRx = 0)
        : Radio(bus, Radio::NAMES[slot]), slot(slot), rx(static_cast<uint8_t>(rx) | additionalRx), tx(tx) {}

    uint8_t radio() const override { return slot; }
    bool supportsRx(RadioCapability capability) const override { return (rx & static_cast<uint8_t>(capability)) != 0; }
    bool supportsTx(RadioCapability capability) const override { return txEnabled && tx == capability; }
    GATAS::PostConstruct postConstruct() override { return GATAS::PostConstruct::OK; }
    void start() override {}
};
}

TEST_CASE("RX assigns mixed radios and fills gaps only with compatible profiles")
{
    etl::message_bus<8> bus;
    MockConfig config(bus);
    GATAS::OwnshipState ownship;
    TestRadio lora(bus, 0, RadioCapability::Lora868, RadioCapability::Lora868);
    TestRadio gfsk(bus, 1, RadioCapability::Gfsk868, RadioCapability::Gfsk868);
    RadioTunerRx tuner(bus, config, ownship);
    tuner.radioCtxList.emplace_back(&tuner, lora);
    tuner.radioCtxList.emplace_back(&tuner, gfsk);
    tuner.currentZone.set(CountryRegulations::Zone::ZONE1);
    tuner.configuredProtocols = {
        {ConspicuityProtocol::FLARM, ProtocolMode::RX},
        {ConspicuityProtocol::FANET, ProtocolMode::RX}};

    etl::array<uint8_t, GATAS::RADIO_PROTOCOLS.size()> boost{};
    tuner.assignProtocolsImpl(boost);

    REQUIRE(tuner.radioCtxList[0].protocolTimings.size() == 1);
    REQUIRE(tuner.radioCtxList[0].protocolTimings[0].protocolTimeConfig->radioConfig.protocol() == ConspicuityProtocol::FANET);
    bool hasFlarm = false;
    bool hasGap = false;
    for (const auto &entry : tuner.radioCtxList[1].protocolTimings)
    {
        if (entry.protocolTimeConfig == nullptr)
        {
            hasGap = true;
        }
        else
        {
            REQUIRE(entry.protocolTimeConfig->radioConfig.protocol() == ConspicuityProtocol::FLARM);
            hasFlarm = true;
        }
    }
    REQUIRE(hasFlarm);
    REQUIRE(hasGap);

    tuner.radioCtxList.clear();
    tuner.radioCtxList.emplace_back(&tuner, lora);
    tuner.configuredProtocols = {{ConspicuityProtocol::FLARM, ProtocolMode::RX}};
    tuner.assignProtocolsImpl(boost);
    REQUIRE(tuner.radioCtxList[0].protocolTimings.empty());
}

TEST_CASE("Combined FLARM and ADS-L scheduling respects traffic from either protocol")
{
    etl::message_bus<8> bus;
    MockConfig config(bus);
    GATAS::OwnshipState ownship;
    TestRadio radio(bus, 0, RadioCapability::Gfsk868, RadioCapability::Gfsk868);
    RadioTunerRx tuner(bus, config, ownship);
    tuner.radioCtxList.emplace_back(&tuner, radio);
    tuner.currentZone.set(CountryRegulations::Zone::ZONE1);
    tuner.configuredProtocols = {{ConspicuityProtocol::FLARM, ProtocolMode::RX},
                                 {ConspicuityProtocol::ADSL_M_BAND, ProtocolMode::RX}};
    etl::array<uint8_t, GATAS::RADIO_PROTOCOLS.size()> boost{};
    for (const auto protocol : {ConspicuityProtocol::FLARM, ConspicuityProtocol::ADSL_M_BAND})
    {
        boost.fill(0);
        boost[GATAS::radioProtocolIndex(protocol)] = 1;
        tuner.assignProtocolsImpl(boost);
        const auto &ctx = tuner.radioCtxList[0];
        REQUIRE(2000 == ctx.maxTimeMs);
        bool combined = false;
        for (const auto &entry : ctx.protocolTimings)
        {
            if (entry.protocolTimeConfig)
            {
                REQUIRE(&CountryRegulations::EU_ADSLFLARM_RX == entry.protocolTimeConfig);
                combined = true;
            }
        }
        REQUIRE(combined);
    }
    etl::string<2048> status;
    etl::string_stream stream(status);
    tuner.getData(stream, "");
    REQUIRE(status.find("\"ds\":\"FLARM + ADS-L\"") != status.npos);

    const CountryRegulations::ProtocolRxTimeSlot combinedOgn{
        CountryRegulations::Zone::ZONE1, CountryRegulations::Europe_m,
        CountryRegulations::PROTOCOL_RX_ADSLOGN, etl::span(CountryRegulations::EU_OGNT)};
    tuner.radioCtxList[0].clear();
    tuner.radioCtxList[0].protocolTimings.push_back({&combinedOgn, CountryRegulations::Channel::CH00, 0, 200, 0});
    tuner.radioCtxList[0].protocolTimings.push_back({nullptr, CountryRegulations::Channel::NOOP, 200, 400, 0});
    status.clear();
    tuner.getData(stream, "");
    REQUIRE(status.find("\"ds\":\"OGN + ADS-L\"") != status.npos);
    REQUIRE(status.find("\"ds\":\"NOOP\"") != status.npos);
}

TEST_CASE("Three radios retain ADS-B while scheduling both combined profiles and HDR")
{
    etl::message_bus<8> bus;
    MockConfig config(bus);
    GATAS::OwnshipState ownship;
    TestRadio sx0(bus, 0, RadioCapability::Gfsk868, RadioCapability::Gfsk868);
    TestRadio lr(bus, 1, RadioCapability::Ook1090, RadioCapability::Gfsk868,
                 static_cast<uint8_t>(RadioCapability::Gfsk868));
    TestRadio sx1(bus, 2, RadioCapability::Gfsk868, RadioCapability::Gfsk868);
    RadioTunerRx tuner(bus, config, ownship);
    tuner.radioCtxList.emplace_back(&tuner, sx0);
    tuner.radioCtxList.emplace_back(&tuner, lr);
    tuner.radioCtxList.emplace_back(&tuner, sx1);
    tuner.currentZone.set(CountryRegulations::Zone::ZONE1);
    tuner.configuredProtocols = {{ConspicuityProtocol::FLARM, ProtocolMode::RX},
                                 {ConspicuityProtocol::OGN, ProtocolMode::RX},
                                 {ConspicuityProtocol::ADSL_M_BAND, ProtocolMode::RX},
                                 {ConspicuityProtocol::ADSL_O_BAND_HDR, ProtocolMode::RX},
                                 {ConspicuityProtocol::ADSB, ProtocolMode::RX}};
    etl::array<uint8_t, GATAS::RADIO_PROTOCOLS.size()> boost{};
    boost[GATAS::radioProtocolIndex(ConspicuityProtocol::OGN)] = 1;
    tuner.assignProtocolsImpl(boost);
    const auto &adsb = tuner.radioCtxList[1].protocolTimings;
    REQUIRE(1 == adsb.size());
    REQUIRE(&CountryRegulations::ADSB_RX_TIMESLOT == adsb[0].protocolTimeConfig);
    bool flarm = false, ogn = false, hdr = false;
    for (const size_t index : {size_t{0}, size_t{2}})
    {
        for (const auto &entry : tuner.radioCtxList[index].protocolTimings)
        {
            flarm |= entry.protocolTimeConfig == &CountryRegulations::EU_ADSLFLARM_RX;
            ogn |= entry.protocolTimeConfig == &CountryRegulations::EU_ADSLOGN_RX;
            hdr |= entry.protocolTimeConfig && entry.protocolTimeConfig->radioConfig.protocol() == ConspicuityProtocol::ADSL_O_BAND_HDR;
        }
    }
    REQUIRE(flarm);
    REQUIRE(ogn);
    REQUIRE(hdr);
}

TEST_CASE("Three mixed radios can schedule RX and select the third radio for TX")
{
    etl::message_bus<8> bus;
    MockConfig config(bus);
    GATAS::OwnshipState ownship;
    TestRadio lora(bus, 0, RadioCapability::Lora868, RadioCapability::Lora868);
    TestRadio ook(bus, 1, RadioCapability::Ook1090, RadioCapability::Ook1090);
    ook.txEnabled = false;
    TestRadio gfsk(bus, 2, RadioCapability::Gfsk868, RadioCapability::Gfsk868);
    RadioTunerRx rx(bus, config, ownship);
    rx.radioCtxList.emplace_back(&rx, lora);
    rx.radioCtxList.emplace_back(&rx, ook);
    rx.radioCtxList.emplace_back(&rx, gfsk);
    rx.currentZone.set(CountryRegulations::Zone::ZONE1);
    rx.configuredProtocols = {
        {ConspicuityProtocol::FANET, ProtocolMode::RX},
        {ConspicuityProtocol::ADSB, ProtocolMode::RX},
        {ConspicuityProtocol::FLARM, ProtocolMode::RX}};

    etl::array<uint8_t, GATAS::RADIO_PROTOCOLS.size()> boost{};
    rx.assignProtocolsImpl(boost);

    const etl::array<ConspicuityProtocol, 3> expected{ConspicuityProtocol::FANET, ConspicuityProtocol::ADSB, ConspicuityProtocol::FLARM};
    REQUIRE(3 == rx.radioCtxList.size());
    for (size_t i = 0; i < expected.size(); ++i)
    {
        bool assigned = false;
        for (const auto &entry : rx.radioCtxList[i].protocolTimings)
        {
            if (entry.protocolTimeConfig != nullptr)
            {
                REQUIRE(expected[i] == entry.protocolTimeConfig->radioConfig.protocol());
                assigned = true;
            }
        }
        REQUIRE(assigned);
    }

    RadioTunerTx tx(bus, config, ownship);
    tx.radios[0] = &lora;
    tx.radios[1] = &ook;
    tx.radios[2] = &gfsk;
    REQUIRE(2 == tx.selectRadio(ConspicuityProtocol::FLARM, RadioCapability::Gfsk868));
}

TEST_CASE("RX keeps ADS-B on the LR2021 and uses an available SX1262 for FLARM")
{
    etl::message_bus<8> bus;
    MockConfig config(bus);
    GATAS::OwnshipState ownship;
    TestRadio sx0(bus, 0, RadioCapability::Gfsk868, RadioCapability::Gfsk868, GATAS::LEGACY_RADIO_CAPABILITIES);
    TestRadio lr0(bus, 1, RadioCapability::Ook1090, RadioCapability::Gfsk868, GATAS::LEGACY_RADIO_CAPABILITIES);
    TestRadio sx1(bus, 2, RadioCapability::Gfsk868, RadioCapability::Gfsk868, GATAS::LEGACY_RADIO_CAPABILITIES);
    RadioTunerRx tuner(bus, config, ownship);
    tuner.radioCtxList.emplace_back(&tuner, sx0);
    tuner.radioCtxList.emplace_back(&tuner, lr0);
    tuner.radioCtxList.emplace_back(&tuner, sx1);
    tuner.currentZone.set(CountryRegulations::Zone::ZONE1);
    tuner.configuredProtocols = {
        {ConspicuityProtocol::FLARM, ProtocolMode::RX},
        {ConspicuityProtocol::ADSB, ProtocolMode::RX}};

    etl::array<uint8_t, GATAS::RADIO_PROTOCOLS.size()> boost{};
    tuner.assignProtocolsImpl(boost);

    REQUIRE(tuner.radioCtxList[0].protocolTimings.empty());
    const auto &adsb = tuner.radioCtxList[1].protocolTimings;
    REQUIRE(1 == adsb.size());
    REQUIRE(&CountryRegulations::ADSB_RX_TIMESLOT == adsb[0].protocolTimeConfig);
    REQUIRE(1000 == adsb[0].end());
    const auto &flarm = tuner.radioCtxList[2].protocolTimings;
    REQUIRE_FALSE(flarm.empty());
    for (const auto &entry : flarm)
    {
        if (entry.protocolTimeConfig)
        {
            REQUIRE(ConspicuityProtocol::FLARM == entry.protocolTimeConfig->radioConfig.protocol());
        }
    }
}

TEST_CASE("RX assigns the protocol with fewer capable receivers first")
{
    etl::message_bus<8> bus;
    MockConfig config(bus);
    GATAS::OwnshipState ownship;
    constexpr auto lora = static_cast<uint8_t>(RadioCapability::Lora868);
    TestRadio dual(bus, 0, RadioCapability::Gfsk868, RadioCapability::Lora868, lora);
    TestRadio gfsk(bus, 1, RadioCapability::Gfsk868, RadioCapability::Gfsk868);
    RadioTunerRx tuner(bus, config, ownship);
    tuner.radioCtxList.emplace_back(&tuner, dual);
    tuner.radioCtxList.emplace_back(&tuner, gfsk);
    tuner.currentZone.set(CountryRegulations::Zone::ZONE1);
    tuner.configuredProtocols = {
        {ConspicuityProtocol::FLARM, ProtocolMode::RX},
        {ConspicuityProtocol::FANET, ProtocolMode::RX}};

    etl::array<uint8_t, GATAS::RADIO_PROTOCOLS.size()> boost{};
    tuner.assignProtocolsImpl(boost);

    const auto &fanet = tuner.radioCtxList[0].protocolTimings;
    REQUIRE(1 == fanet.size());
    REQUIRE(ConspicuityProtocol::FANET == fanet[0].protocolTimeConfig->radioConfig.protocol());
    const auto &flarm = tuner.radioCtxList[1].protocolTimings;
    REQUIRE_FALSE(flarm.empty());
    REQUIRE(ConspicuityProtocol::FLARM == flarm[0].protocolTimeConfig->radioConfig.protocol());
}

TEST_CASE("RX balances airtime when all capable radios already have work")
{
    etl::message_bus<8> bus;
    MockConfig config(bus);
    GATAS::OwnshipState ownship;
    constexpr auto lora = static_cast<uint8_t>(RadioCapability::Lora868);
    TestRadio ook(bus, 0, RadioCapability::Ook1090, RadioCapability::Lora868, lora);
    TestRadio gfsk(bus, 1, RadioCapability::Gfsk868, RadioCapability::Lora868, lora);
    RadioTunerRx tuner(bus, config, ownship);
    tuner.radioCtxList.emplace_back(&tuner, ook);
    tuner.radioCtxList.emplace_back(&tuner, gfsk);
    tuner.currentZone.set(CountryRegulations::Zone::ZONE1);
    tuner.configuredProtocols = {
        {ConspicuityProtocol::FANET, ProtocolMode::RX},
        {ConspicuityProtocol::FLARM, ProtocolMode::RX},
        {ConspicuityProtocol::ADSB, ProtocolMode::RX}};

    const auto hasFullFanetSlot = [](const auto &ctx)
    {
        return etl::any_of(ctx.protocolTimings.begin(), ctx.protocolTimings.end(), [](const auto &entry)
        {
            return entry.protocolTimeConfig && entry.protocolTimeConfig->radioConfig.protocol() == ConspicuityProtocol::FANET &&
                   entry.end() - entry.start() == 1000;
        });
    };
    etl::array<uint8_t, GATAS::RADIO_PROTOCOLS.size()> boost{};
    tuner.assignProtocolsImpl(boost);
    // FLARM takes 800 ms and ADS-B takes 1000 ms, so the FLARM radio also gets FANET.
    REQUIRE_FALSE(hasFullFanetSlot(tuner.radioCtxList[0]));
    REQUIRE(hasFullFanetSlot(tuner.radioCtxList[1]));

    boost[GATAS::radioProtocolIndex(ConspicuityProtocol::FLARM)] = 1;
    tuner.assignProtocolsImpl(boost);
    // Two FLARM windows now take 1600 ms, making the ADS-B radio the lighter option.
    REQUIRE(hasFullFanetSlot(tuner.radioCtxList[0]));
    REQUIRE_FALSE(hasFullFanetSlot(tuner.radioCtxList[1]));
}

TEST_CASE("TX falls back when the RX assignment cannot transmit the requested profile")
{
    etl::message_bus<8> bus;
    MockConfig config(bus);
    GATAS::OwnshipState ownship;
    TestRadio rx(bus, 0, RadioCapability::Gfsk868, RadioCapability::Lora868);
    TestRadio tx(bus, 1, RadioCapability::Lora868, RadioCapability::Gfsk868);
    RadioTunerTx tuner(bus, config, ownship);
    tuner.radios[0] = &rx;
    tuner.radios[1] = &tx;

    REQUIRE(tuner.selectRadio(ConspicuityProtocol::FLARM, RadioCapability::Gfsk868) == 1);
    tuner.on_receive(GATAS::RadioControlMsg{
        {&CountryRegulations::PROTOCOL_FLARM, &CountryRegulations::Europe_m, 868'200'000, 0}, 0});
    REQUIRE(tuner.selectRadio(ConspicuityProtocol::FLARM, RadioCapability::Gfsk868) == 1);
    REQUIRE_FALSE(tuner.selectRadio(ConspicuityProtocol::FLARM, RadioCapability::Gfsk915));

    const auto timings = CountryRegulations::getProtocolTxTimings(CountryRegulations::Zone::ZONE1, ConspicuityProtocol::FLARM);
    REQUIRE_FALSE(timings.empty());
    tuner.protocolTxEvents.push_back({&timings.front(), 0});
    etl::string<512> status;
    etl::string_stream stream(status);
    tuner.getData(stream, "");
    REQUIRE(status.find("\"radio\":1") != status.npos);

    tx.txEnabled = false;
    REQUIRE_FALSE(tuner.selectRadio(ConspicuityProtocol::FLARM, RadioCapability::Gfsk868));
    status.clear();
    tuner.getData(stream, "");
    REQUIRE(status.find("\"radio\":null") != status.npos);
}

TEST_CASE("1090 MHz ADS-B is scheduled before GNSS on an OOK-capable receiver only")
{
    etl::message_bus<8> bus;
    MockConfig config(bus);
    GATAS::OwnshipState ownship;
    TestRadio legacy(bus, 0, RadioCapability::Gfsk868, RadioCapability::Gfsk868);
    TestRadio ook(bus, 1, RadioCapability::Ook1090, RadioCapability::Gfsk868);
    RadioTunerRx tuner(bus, config, ownship);
    tuner.radioCtxList.emplace_back(&tuner, legacy);
    tuner.radioCtxList.emplace_back(&tuner, ook);
    tuner.configuredProtocols = {{ConspicuityProtocol::ADSB, ProtocolMode::RX}};

    etl::array<uint8_t, GATAS::RADIO_PROTOCOLS.size()> boost{};
    tuner.assignProtocolsImpl(boost);
    REQUIRE(tuner.radioCtxList[0].protocolTimings.empty());
    const auto &schedule = tuner.radioCtxList[1].protocolTimings;
    REQUIRE(schedule.size() == 1);
    REQUIRE(schedule[0].protocolTimeConfig->rfConfig.baseFrequency == 1'090'000'000);
    REQUIRE(schedule[0].end() == 1000);
    REQUIRE(CountryRegulations::getProtocolTxTimings(CountryRegulations::Zone::ZONE1, ConspicuityProtocol::ADSB).empty());

    auto &ctx = tuner.radioCtxList[1];
    REQUIRE(ctx.selectSlot(0));
    for (uint8_t extra : {1, 2})
    {
        boost[GATAS::radioProtocolIndex(ConspicuityProtocol::ADSB)] = extra;
        tuner.assignProtocolsImpl(boost);
        REQUIRE(schedule.size() == size_t(extra + 1));
        REQUIRE_FALSE(ctx.selectSlot(0));
        for (size_t i = 1; i < schedule.size(); ++i)
        {
            REQUIRE_FALSE(ctx.selectSlot(i));
            REQUIRE(ctx.currentProtocolIdx == i);
        }
        REQUIRE_FALSE(ctx.selectSlot(0));
    }
    ctx.protocolTimings[1].channel = CountryRegulations::Channel::CH01;
    REQUIRE(ctx.selectSlot(1));
    REQUIRE(ctx.selectSlot(2));

    ctx.protocolTimings[2].channel = CountryRegulations::Channel::CH01;
    tuner.assignProtocolsImpl(boost);
    REQUIRE(ctx.selectSlot(0));

    tuner.configuredProtocols.clear();
    tuner.assignProtocolsImpl(boost);
    REQUIRE(schedule.empty());
    REQUIRE(tuner.radioCtxList[1].idlePending);
    tuner.configuredProtocols = {{ConspicuityProtocol::ADSB, ProtocolMode::RX}};
    tuner.assignProtocolsImpl(boost);
    REQUIRE(ctx.selectSlot(0));
}
